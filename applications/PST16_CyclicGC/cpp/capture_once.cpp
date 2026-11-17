#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <camera.h>
#include "../../capture_retry.h"
#include <cypress_i2c.h>
#include <dlp_control.h>

#include <array>
#include <cerrno>
#include <charconv>
#include <cmath>
#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#endif

namespace fs = std::filesystem;
namespace {

// ==================== 默认参数 ====================
struct CaptureOptions {
    fs::path outputRoot = fs::path("applications")/"PST16_CyclicGC"/"image_saved";  // 采集根目录
    int groupCount = 1;                  // 采集组数
    int startIndex = 0;                  // 采集组起始编号
    bool guiGroupNames = false;          // GUI兼容group_1；独立采集默认group0不变
    int grayBits = 4;                    // 4为原14帧，5为半周期补充码的16帧
    std::string frameOrder = "grouped"; // 16帧默认5正码、5反码、4相移；append兼容旧追加顺序
    double exposureUs = 60000.0;         // 相机曝光，us
    double gain = 0.0;                   // 相机增益，dB
    int width = 4096;
    int height = 3000;
    float ledMa = 350.0f;                // RGB三路电流，mA
    TriggerSource triggerSource = TRIGGER_LINE3;
    bool waitBetweenGroups = true;       // 从第二组开始等待回车
    fs::path cancelFile;                 // GUI可通过创建此文件请求停止
    bool dryRun = false;                 // 只检查计划，不连接硬件
};
constexpr int kSkipFrames = 0;           // 首帧检测
constexpr bool kAutoAlignPattern = true;
constexpr double kDarkThreshold = 40.0;
constexpr std::array<const char*,14> kPatternNames{{
    "Black.bmp", "White.bmp",
    "GC1.bmp", "GC2.bmp", "GC3.bmp", "GC4.bmp",
    "GC1_inv.bmp", "GC2_inv.bmp", "GC3_inv.bmp", "GC4_inv.bmp",
    "PS1.bmp", "PS2.bmp", "PS3.bmp", "PS4.bmp"
}};

std::vector<const char*> patternNames(const CaptureOptions& options) {
    std::vector<const char*> names(kPatternNames.begin(),kPatternNames.end());
    if (options.grayBits==5) {
        if (options.frameOrder=="grouped") {
            names.insert(names.begin()+6,"GC5.bmp");
            names.insert(names.begin()+11,"GC5_inv.bmp");
        } else {
            names.push_back("GC5.bmp"); names.push_back("GC5_inv.bmp");
        }
    }
    return names;
}

volatile std::sig_atomic_t stopRequested = 0;
void requestStop(int) { stopRequested = 1; }

bool cancelled(const CaptureOptions& options) {
    return stopRequested || (!options.cancelFile.empty() && fs::exists(options.cancelFile));
}

fs::path groupPath(const CaptureOptions& options,int offset) {
    return options.outputRoot/ ((options.guiGroupNames ? "group_" : "group")+std::to_string(options.startIndex+offset));
}

const char* triggerName(TriggerSource source) {
    return source==TRIGGER_LINE1 ? "line1" : source==TRIGGER_LINE4 ? "line4" : "line3";
}

// 旧驱动用窄字符路径保存；独立采集进程切换目录后只传ASCII相对文件名。
class CaptureDirectory {
    fs::path previous_ = fs::current_path();
public:
    explicit CaptureDirectory(const fs::path& folder) { fs::current_path(folder); }
    ~CaptureDirectory() { std::error_code error; fs::current_path(previous_,error); }
};

// 异常、取消和正常退出共用清理路径。
struct HardwareSession {
    bool busOwned = false;
    std::unique_ptr<BaslerCamera> camera;
    ~HardwareSession() {
        if (camera) {
            try { camera->stopTriggerMode(); camera->stop(); }
            catch (...) { std::cerr << "[Cleanup] Camera stop failed.\n"; }
        }
        if (busOwned) {
            DisableTriggerOut2();
            StopProjection();
            CYPRESS_I2C_RelinquishI2CBusAccess();
        }
    }
};

struct ImageInfo {
    std::uintmax_t bytes = 0;
    unsigned width = 0, height = 0;
};

ImageInfo checkImage(const fs::path& path) {
    std::ifstream input(path,std::ios::binary);
    std::array<unsigned char,54> header{};
    input.read(reinterpret_cast<char*>(header.data()),header.size());
    if (!input || header[0]!='B' || header[1]!='M' || header[28]!=8 || header[29]!=0)
        throw std::runtime_error("Missing or invalid Mono8 BMP: "+path.u8string());
    const auto read32 = [&](int offset) {
        return static_cast<unsigned>(header[offset]) |
            (static_cast<unsigned>(header[offset+1])<<8) |
            (static_cast<unsigned>(header[offset+2])<<16) |
            (static_cast<unsigned>(header[offset+3])<<24);
    };
    const auto bytes = fs::file_size(path);
    const unsigned width=read32(18), height=read32(22);
    const std::uint64_t stride=(static_cast<std::uint64_t>(width)+3)/4*4;
    if (!width || !height || width>65535 || height>65535 ||
        static_cast<std::uint64_t>(read32(10))+stride*height>bytes)
        throw std::runtime_error("Incomplete BMP: "+path.u8string());
    return {bytes,width,height};
}

// 独立14/16帧完成标记，不能复用旧18帧协议。
void publishGroup(const fs::path& folder,const CaptureOptions& options,const PatternAlignInfo& align) {
    const auto names=patternNames(options);
    std::vector<ImageInfo> images(names.size());
    for (std::size_t i=0;i<images.size();++i) {
        images[i]=checkImage(folder/names[i]);
        if (images[i].width!=images[0].width || images[i].height!=images[0].height)
            throw std::runtime_error("Captured image dimensions differ.");
    }
    std::ofstream info(folder/"capture_info.txt");
    info << "format=pst16_cyclic_gc" << options.grayBits << "\nframes=" << names.size()
         << "\nperiod=16\ngray_bits=" << options.grayBits << '\n'
         << "frame_order=" << options.frameOrder << '\n'
         << "width=" << images[0].width << "\nheight=" << images[0].height
         << "\nexposure_us=" << options.exposureUs << "\ngain_db=" << options.gain
         << "\nled_ma=" << options.ledMa << "\ntrigger_source=" << triggerName(options.triggerSource)
         << "\nalignment_warning=" << (align.dropped ? 1 : 0)
         << "\nfirst_frame_mean=" << align.meanFirst << "\nsecond_frame_mean=" << align.meanSecond << '\n';
    info.close();
    if (!info) throw std::runtime_error("Cannot write capture_info.txt.");
    const auto temporary=folder/"capture.ready.tmp";
    std::ofstream ready(temporary);
    ready << "pst16_cyclic_gc" << options.grayBits << "_capture_v1\n";
    for (std::size_t i=0;i<images.size();++i) ready << names[i] << ' ' << images[i].bytes << '\n';
    ready.close();
    if (!ready) throw std::runtime_error("Cannot write capture completion marker.");
    fs::rename(temporary,folder/"capture.ready");
}

void validateGroupPath(const fs::path& folder,const CaptureOptions& options) {
    const auto status=fs::symlink_status(folder);
    if (fs::exists(status) && !fs::is_directory(status))
        throw std::runtime_error("Group path is not a regular directory: "+folder.u8string());

    const auto checkFile = [&](const char* name) {
        const auto path=folder/name;
        const auto fileStatus=fs::symlink_status(path);
        if (fs::exists(fileStatus) && !fs::is_regular_file(fileStatus))
            throw std::runtime_error("Cannot overwrite a non-regular capture file: "+path.u8string());
    };
    for (const char* name : patternNames(options)) checkFile(name);
    for (const char* name : {"capture_info.txt", "capture.ready", "capture.ready.tmp", "capture.skipped", "capture.skipped.tmp"}) checkFile(name);
}

void validatePlan(const CaptureOptions& options) {
    if (options.grayBits!=4 && options.grayBits!=5)
        throw std::runtime_error("Gray bits must be 4 (14 frames) or 5 (16 frames).");
    if (options.frameOrder!="grouped" && options.frameOrder!="append")
        throw std::runtime_error("Frame order must be grouped or append.");
    if (options.groupCount<1 || options.groupCount>10000 || options.startIndex<0 ||
        options.startIndex>std::numeric_limits<int>::max()-options.groupCount)
        throw std::runtime_error("Invalid group count or start index.");
    if (!std::isfinite(options.exposureUs) || options.exposureUs<1 || options.exposureUs>1000000 ||
        !std::isfinite(options.gain) || options.gain<0 || !std::isfinite(options.ledMa) ||
        options.ledMa<305 || options.ledMa>2500 || options.width<1 || options.width>65535 ||
        options.height<1 || options.height>65535)
        throw std::runtime_error("Invalid camera dimensions, exposure, gain or LED current.");
    if (fs::exists(options.outputRoot) && !fs::is_directory(options.outputRoot))
        throw std::runtime_error("Output root is not a directory.");
    for (int i=0;i<options.groupCount;++i) validateGroupPath(groupPath(options,i),options);
}

int capture(const CaptureOptions& options) {
    if (cancelled(options)) return 130;
    validatePlan(options);
    const auto names=patternNames(options);
    std::cout << "[Plan] frames=" << names.size() << " groups=" << options.groupCount << " exposure_us=" << options.exposureUs
              << " gain_db=" << options.gain << " size=" << options.width << 'x' << options.height
              << " led_ma=" << options.ledMa << " trigger=" << triggerName(options.triggerSource) << '\n';
    for (int i=0;i<options.groupCount;++i)
        std::cout << "[Plan] " << groupPath(options,i).u8string() << '\n';
    for (std::size_t i=0;i<names.size();++i)
        std::cout << "[Pattern] " << i+1 << ' ' << names[i] << '\n';
    if (options.dryRun) { std::cout << "[DryRun] No hardware or output files opened.\n"; return 0; }

    fs::create_directories(options.outputRoot);
    HardwareSession session;
    InitConnectionAndCommandLayer();
    if (!CYPRESS_I2C_RequestI2CBusAccess()) throw std::runtime_error("Cannot acquire projector I2C bus.");
    session.busOwned=true;
    SetLedCurrentMilliAmps(options.ledMa,options.ledMa,options.ledMa);
    PrintDeviceInfo();
    CameraParams params;
    params.exposureTimeUs=options.exposureUs; params.gain=options.gain;
    params.width=options.width; params.height=options.height;
    params.triggerSource=options.triggerSource; params.imagesPerBatch=static_cast<int>(names.size());
    params.cancelRequested=[&options]() { return cancelled(options); };
    params.startIndex=0; params.skipFrames=kSkipFrames;
    params.autoAlignPattern=kAutoAlignPattern; params.autoAlignDarkThreshold=kDarkThreshold;
    params.imageNameFn=[names](int index) { return std::string(names.at(static_cast<std::size_t>(index))); };
    session.camera=std::make_unique<BaslerCamera>();
    if (!session.camera->init(params)) throw std::runtime_error("Camera initialization failed.");
    const auto ledBefore=ReadLedCurrent("Before StopProjection");
    StopProjection();
    LoadPatternOrderTableEntryfromFlash();
    std::cout << "[Capture] Flash must contain the listed " << names.size() << " patterns in order.\n";

    int capturedGroups=0, skippedGroups=0;
    for (int group=0;group<options.groupCount;++group) {
        if (cancelled(options)) return 130;
        const auto folder=groupPath(options,group);
        if (group>0 && options.waitBetweenGroups) {
            std::cout << "[Wait] Position the board for " << folder.filename().u8string()
                      << "; press Enter to capture, or q then Enter to stop." << std::endl;
            std::string answer;
            if (!std::getline(std::cin,answer) || answer=="q" || answer=="Q") return 130;
        }
        if (cancelled(options)) return 130;
        validateGroupPath(folder,options);
        fs::create_directory(folder);
        std::cout << "[GroupStarted] " << group+1 << '/' << options.groupCount << ' ' << folder.u8string() << std::endl;

        std::vector<std::string> files;
        for (const auto* name : names) files.emplace_back(name);
        PatternAlignInfo align;
        const auto outcome = capture_retry::run(folder, files,
            [&]() { return cancelled(options); },
            [&](const fs::path& staging, int attempt) {
                if (attempt > 1 && !ResetPatternSequence()) return capture_retry::Outcome::Retry;
                if (attempt == 3) {
                    session.camera.reset();
                    session.camera=std::make_unique<BaslerCamera>();
                    if (!session.camera->init(params)) return capture_retry::Outcome::Retry;
                }
                // 模式切换先完成，再armed相机，最后启动一轮投影。
                PreparePatternProjection();
                if (group==0 && attempt==1)
                    PrintLedCurrentComparison(ledBefore,ReadLedCurrent("After PreparePatternProjection"));
                if (cancelled(options)) return capture_retry::Outcome::Cancelled;
                bool captured=false;
                if (EnableTriggerOut2() && session.camera->enableTriggerMode(options.triggerSource)) {
                    CaptureDirectory directory(staging);
                    if (StartPatternSequence())
                        captured=session.camera->captureBatch(".",names.size(),&align);
                }
                session.camera->stopTriggerMode();
                DisableTriggerOut2();
                StopProjection();
                if (cancelled(options)) return capture_retry::Outcome::Cancelled;
                if (captured) return capture_retry::Outcome::Success;
                return session.camera->lastCaptureReport().retryable ?
                    capture_retry::Outcome::Retry : capture_retry::Outcome::Abort;
            },
            [&](const fs::path& staging) { publishGroup(staging,options,align); });
        if (outcome==capture_retry::Outcome::Cancelled) return 130;
        if (outcome==capture_retry::Outcome::Exhausted) {
            capture_completion::publishSkipped(folder,"Capture failed after 3 attempts");
            ++skippedGroups;
            std::cout << "[GroupSkipped] " << group+1 << '/' << options.groupCount << ' ' << folder.u8string() << std::endl;
            continue;
        }
        if (outcome!=capture_retry::Outcome::Success)
            throw std::runtime_error("Incomplete group after recovery; completed groups retained: "+folder.u8string());
        ++capturedGroups;
        if (align.dropped)
            std::cerr << "[AlignmentWarning] Possible leading dark frame; inspect Black/White and PS4. No frame was dropped.\n";
        std::cout << "[GroupCompleted] " << group+1 << '/' << options.groupCount << ' ' << folder.u8string() << std::endl;
    }
    if (cancelled(options)) return 130;
    std::cout << "[Done] captured=" << capturedGroups << ", skipped=" << skippedGroups << '\n';
    return capturedGroups ? 0 : 1;
}

int integer(const std::string& text) {
    int value=0;
    const auto parsed=std::from_chars(text.data(),text.data()+text.size(),value);
    if (parsed.ec!=std::errc() || parsed.ptr!=text.data()+text.size())
        throw std::runtime_error("Invalid integer: "+text);
    return value;
}

double real(const std::string& text) {
    char* end=nullptr;
    errno=0;
    const double value=std::strtod(text.c_str(),&end);
    if (text.empty() || end!=text.c_str()+text.size() || errno==ERANGE || !std::isfinite(value))
        throw std::runtime_error("Invalid number: "+text);
    return value;
}

int run(const std::vector<std::string>& args) {
    CaptureOptions options;
    for (std::size_t i=1;i<args.size();++i) {
        const auto& arg=args[i];
        if (arg=="--help" || arg=="-h") {
            std::cout << "capture_once [--output DIR] [--groups N] [--start-index N]\n"
                "  --exposure-us US --gain DB --width PX --height PX --led-ma MA\n"
                "  --gray-bits 4|5          14 frames or 16 half-period Gray frames\n"
                "  --frame-order grouped|append  16-frame flash order (default grouped)\n"
                "  --trigger-source line1|line3|line4 --cancel-file FILE\n"
                "  --wait | --no-wait       Wait between groups (default: wait)\n"
                "  --dry-run                Print plan without hardware or file writes\n"
                "Existing groups: overwrite capture images in place.\n"
                "Default: group0, 1 group, 60000 us, gain 0, 4096x3000, 350 mA, 14 frames, Line3 rising edge.\n"
                "Exit: 0 success, 1 capture failure, 2 invalid plan/arguments, 130 cancelled.\n";
            return 0;
        }
        if (arg=="--dry-run") { options.dryRun=true; continue; }
        if (arg=="--no-wait") { options.waitBetweenGroups=false; continue; }
        if (arg=="--gui-group-names") { options.guiGroupNames=true; continue; }
        if (arg=="--wait") { options.waitBetweenGroups=true; continue; }
        if (i+1>=args.size()) throw std::runtime_error("Missing value for "+arg);
        const auto& value=args[++i];
        if (value.rfind("--",0)==0) throw std::runtime_error("Missing value for "+arg);
        if (arg=="--output") { if (value.empty()) throw std::runtime_error("Empty output path."); options.outputRoot=fs::u8path(value); }
        else if (arg=="--groups") options.groupCount=integer(value);
        else if (arg=="--start-index") options.startIndex=integer(value);
        else if (arg=="--gray-bits") options.grayBits=integer(value);
        else if (arg=="--frame-order") options.frameOrder=value;
        else if (arg=="--exposure-us") options.exposureUs=real(value);
        else if (arg=="--gain") options.gain=real(value);
        else if (arg=="--width") options.width=integer(value);
        else if (arg=="--height") options.height=integer(value);
        else if (arg=="--led-ma") options.ledMa=static_cast<float>(real(value));
        else if (arg=="--cancel-file") { if (value.empty()) throw std::runtime_error("Empty cancel path."); options.cancelFile=fs::u8path(value); }
        else if (arg=="--trigger-source") {
            if (value=="line1") options.triggerSource=TRIGGER_LINE1;
            else if (value=="line3") options.triggerSource=TRIGGER_LINE3;
            else if (value=="line4") options.triggerSource=TRIGGER_LINE4;
            else throw std::runtime_error("Trigger source must be line1, line3 or line4.");
        } else throw std::runtime_error("Unknown option: "+arg);
    }
    options.outputRoot=fs::absolute(options.outputRoot).lexically_normal();
    if (!options.cancelFile.empty()) options.cancelFile=fs::absolute(options.cancelFile).lexically_normal();
    if (cancelled(options)) return 130;
    validatePlan(options);
    std::signal(SIGINT,requestStop);
    std::signal(SIGTERM,requestStop);
    try { return capture(options); }
    catch (const std::exception& error) {
        std::cerr << "[CaptureError] " << error.what() << '\n';
        return cancelled(options) ? 130 : 1;
    }
}

int entry(const std::vector<std::string>& args) {
    try { return run(args); }
    catch (const std::exception& error) { std::cerr << "[Args] " << error.what() << '\n'; return 2; }
}
} // namespace

#ifdef _WIN32
int wmain(int argc,wchar_t* argv[]) {
    std::vector<std::string> args;
    for (int i=0;i<argc;++i) {
        const int length=WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,argv[i],-1,nullptr,0,nullptr,nullptr);
        if (!length) { std::cerr << "[Args] Invalid Unicode argument.\n"; return 2; }
        std::string value(static_cast<std::size_t>(length),'\0');
        WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,argv[i],-1,value.data(),length,nullptr,nullptr);
        value.pop_back(); args.push_back(std::move(value));
    }
    return entry(args);
}
#else
int main(int argc,char* argv[]) { return entry(std::vector<std::string>(argv,argv+argc)); }
#endif
