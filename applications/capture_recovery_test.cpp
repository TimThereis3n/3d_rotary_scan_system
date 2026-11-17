#include "capture_retry.h"
#include "../drivers/CAMERACtrl/include/capture_sequence.h"

#include <chrono>
#include <functional>
#include <limits>
#include <vector>

namespace fs = std::filesystem;
namespace {
void check(bool value, const char* message) {
    if (!value) throw std::runtime_error(message);
}

struct Burst {
    long long time = 0;
    int delivered = 0, available = 16, badAt = -1, gapAt = -1, cancelAt = -1;
    bool metadata = true;
    capture_sequence::Report report;
    std::vector<int> frames;
    bool run() {
        capture_sequence::Options options;
        options.pollMs = 10;
        options.firstFrameTimeoutMs = 50;
        options.interFrameTimeoutMs = 30;
        options.batchTimeoutMs = 200;
        return capture_sequence::collect(16, 0, options,
            [&](int wait, int& frame, capture_sequence::FrameInfo& info, std::string& error) {
                if (delivered >= available) { time += wait; return capture_sequence::ReadStatus::NoFrame; }
                if (delivered == badAt) { error="injected failed buffer"; return capture_sequence::ReadStatus::Failed; }
                frame = delivered;
                if (metadata) {
                    info.blockId = static_cast<std::uint64_t>(delivered + (delivered >= gapAt && gapAt >= 0 ? 1 : 0));
                    info.timestamp = static_cast<std::uint64_t>(delivered+1);
                }
                ++delivered; ++time;
                return capture_sequence::ReadStatus::Frame;
            }, [&]() { return cancelAt >= 0 && delivered >= cancelAt; },
            [&]() { return time; }, frames, report);
    }
};

void image(const fs::path& file, int width=2) {
    std::vector<unsigned char> bmp(1086, 0);
    const auto put = [&](int offset, unsigned value) {
        for (int i=0;i<4;++i) bmp[offset+i]=static_cast<unsigned char>(value>>(8*i));
    };
    bmp[0]='B'; bmp[1]='M'; put(2,1086); put(10,1078); put(14,40);
    put(18,static_cast<unsigned>(width)); put(22,2); bmp[26]=1; bmp[28]=8;
    std::ofstream out(file,std::ios::binary);
    out.write(reinterpret_cast<const char*>(bmp.data()),bmp.size());
    check(static_cast<bool>(out),"fixture write");
}
void publish(const fs::path& folder) {
    std::ofstream(folder/"capture.ready") << "complete";
}
const std::vector<std::string> names{"Black.bmp","White.bmp"};
void images(const fs::path& folder) { for (const auto& name : names) image(folder/name); }
} // namespace

int main() try {
    Burst good;
    check(good.run() && good.frames.size()==16 && good.frames.back()==15,"complete burst");
    check(good.time==16,"normal path adds no polling sleep");
    Burst missing; missing.available=14;
    check(!missing.run() && missing.report.received==14 && missing.time==44,"14/16 must time out promptly");
    Burst empty; empty.available=0;
    check(!empty.run() && empty.time==50,"first-trigger timeout bounded");
    Burst bad; bad.badAt=7;
    check(!bad.run() && bad.delivered==7,"bad frame must not shift subsequent pattern names");
    Burst gap; gap.gapAt=5;
    check(!gap.run() && gap.report.error=="non-contiguous camera block IDs","block ID gap");
    Burst cancelled; cancelled.cancelAt=4;
    check(!cancelled.run() && cancelled.report.cancelled && cancelled.time==4,"cancel between frames");
    Burst unsupported; unsupported.metadata=false;
    check(unsupported.run(),"unsupported camera metadata allowed");

    namespace fs=std::filesystem;
    const auto parent=fs::temp_directory_path();
    const auto root=parent/("capture-recovery-test-"+std::to_string(
        std::chrono::steady_clock::now().time_since_epoch().count()));
    check(fs::create_directory(root),"unique test directory");
    int attempts=0, publications=0;
    const auto outcome=capture_retry::run(root/"group_015",names,[](){return false;},
        [&](const fs::path& folder,int index) {
            ++attempts;
            check(!fs::exists(root/"group_015/capture.ready"),"failed/unpublished group must stay hidden");
            image(folder/names[0]);
            if(index==1) return capture_retry::Outcome::Retry;
            image(folder/names[1]); return capture_retry::Outcome::Success;
        },[&](const fs::path& folder){++publications;publish(folder);});
    check(outcome==capture_retry::Outcome::Success && attempts==2 && publications==1,"original group recaptured once");
    check(fs::exists(root/"group_015/capture.ready") && !fs::exists(root/"group_016"),"group/pose numbering preserved");
    check(!fs::exists(root/"group_015/.capture_attempt_1/Black.bmp"),"failed images removed");

    // An old partial attempt must never supply a missing image to a new one.
    fs::create_directories(root/"stale/.capture_attempt_1");
    image(root/"stale/.capture_attempt_1/White.bmp");
    attempts=0;
    auto failed=capture_retry::run(root/"stale",names,[](){return false;},
        [&](const fs::path& folder,int){++attempts; image(folder/names[0]);return capture_retry::Outcome::Retry;},publish);
    check(failed==capture_retry::Outcome::Exhausted && attempts==3 && !fs::exists(root/"stale/capture.ready"),"bounded retries; no stale mixing");
    check(fs::exists(root/"stale/.capture_attempt_1/White.bmp"),"preexisting attempt preserved");

    bool stop=false; attempts=0;
    auto stopped=capture_retry::run(root/"cancel",names,[&](){return stop;},
        [&](const fs::path&,int){++attempts;stop=true;return capture_retry::Outcome::Retry;},publish);
    check(stopped==capture_retry::Outcome::Cancelled && attempts==1,"cancel prevents recovery restart");
    auto aborted=capture_retry::run(root/"disk",names,[](){return false;},
        [](const fs::path&,int){return capture_retry::Outcome::Abort;},publish);
    check(aborted==capture_retry::Outcome::Abort && !fs::exists(root/"disk/capture.ready"),"disk failure not published");

    // Validate every dimension and BMP payload before publication.
    fs::create_directory(root/"invalid"); images(root/"invalid"); image(root/"invalid/White.bmp",1);
    bool rejected=false;
    try { capture_retry::validateImages(root/"invalid",names); } catch(const std::exception&) { rejected=true; }
    check(rejected,"mixed dimensions rejected");

    std::vector<std::string> fullNames;
    for(int i=0;i<16;++i) fullNames.push_back("pattern_"+std::to_string(i)+".bmp");
    attempts=0;
    auto recovered=capture_retry::run(root/"full16",fullNames,[](){return false;},
        [&](const fs::path& folder,int index) {
            ++attempts;
            Burst burst; burst.available=index==1 ? 14 : 16;
            if(!burst.run())return capture_retry::Outcome::Retry;
            for(const auto& name:fullNames) image(folder/name);
            return capture_retry::Outcome::Success;
        },publish);
    check(recovered==capture_retry::Outcome::Success && attempts==2,"14/16 reception recovers as a complete new 16-frame burst");

    // Exhaustion is skippable; storage errors and cancellation remain distinct.
    capture_completion::publishSkipped(root/"stale","Capture failed after 3 attempts");
    std::string skipReason;
    check(capture_completion::skipped(root/"stale",&skipReason) && !skipReason.empty(),"skip marker published atomically");
    check(!fs::exists(root/"stale/capture.ready"),"skipped group cannot be reconstructed");
    capture_completion::beginCapture(root/"stale");
    check(!capture_completion::skipped(root/"stale"),"new acquisition clears stale skip marker");
    fs::create_directory(root/"conflict");
    capture_completion::publishSkipped(root/"conflict","failed");publish(root/"conflict");
    rejected=false;
    try {capture_completion::skipped(root/"conflict");}catch(const std::exception&){rejected=true;}
    check(rejected,"ready/skip conflict rejected");

    // Recursive cleanup is limited to this freshly created, resolved test root.
    const auto resolved=fs::canonical(root);
    check(resolved.parent_path()==fs::canonical(parent) &&
          resolved.filename().string().find("capture-recovery-test-")==0 && !fs::is_symlink(root),"safe fixture cleanup root");
    fs::remove_all(resolved);
    std::cout << "Capture recovery: burst/timeout/bad-frame/sequence/cancel/staging/retry/publication checks passed.\n";
    return 0;
} catch(const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
