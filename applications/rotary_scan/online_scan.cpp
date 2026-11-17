#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include "../capture_completion.h"

#include <chrono>
#include <cmath>
#include <cwchar>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;
namespace {
fs::path executablePath() {
    std::wstring buffer(512,L'\0');
    for (;;) {
        const DWORD size=GetModuleFileNameW(nullptr,buffer.data(),static_cast<DWORD>(buffer.size()));
        if (!size) throw std::runtime_error("Cannot locate executable.");
        if (size+1<buffer.size()) { buffer.resize(size); return fs::path(buffer); }
        buffer.resize(buffer.size()*2);
    }
}

// Windows command-line quoting, including trailing backslashes. No shell.
std::wstring quote(const std::wstring& value) {
    std::wstring result=L"\"";
    std::size_t slashes=0;
    for (const wchar_t ch:value) {
        if (ch==L'\\') { ++slashes; continue; }
        result.append(ch==L'"'?2*slashes+1:slashes,L'\\');
        slashes=0; result+=ch;
    }
    result.append(2*slashes,L'\\'); return result+L'"';
}

struct Child {
    HANDLE handle=nullptr;
    Child()=default;
    Child(const Child&)=delete;
    Child& operator=(const Child&)=delete;
    Child(Child&& other) noexcept:handle(other.handle) { other.handle=nullptr; }
    ~Child() { if (handle) CloseHandle(handle); }
    bool finished() const {
        const DWORD state=WaitForSingleObject(handle,0);
        if (state==WAIT_FAILED) throw std::runtime_error("Cannot query child process.");
        return state==WAIT_OBJECT_0;
    }
    DWORD wait() const {
        if (WaitForSingleObject(handle,INFINITE)!=WAIT_OBJECT_0)
            throw std::runtime_error("Cannot wait for child process.");
        DWORD result=1;
        if (!GetExitCodeProcess(handle,&result)) throw std::runtime_error("Cannot read child exit status.");
        return result;
    }
};

Child start(const fs::path& executable,const std::vector<std::wstring>& args) {
    std::wstring command=quote(executable.wstring());
    for (const auto& arg:args) command+=L" "+quote(arg);
    STARTUPINFOW startup{}; startup.cb=sizeof(startup);
    startup.dwFlags=STARTF_USESTDHANDLES;
    startup.hStdInput=GetStdHandle(STD_INPUT_HANDLE);
    startup.hStdOutput=GetStdHandle(STD_OUTPUT_HANDLE);
    startup.hStdError=GetStdHandle(STD_ERROR_HANDLE);
    PROCESS_INFORMATION process{};
    // Inherit the GUI-provided output pipes and suppress a child console window.
    if (!CreateProcessW(executable.c_str(),command.data(),nullptr,nullptr,TRUE,CREATE_NO_WINDOW,nullptr,
                        executable.parent_path().c_str(),&startup,&process))
        throw std::runtime_error("Cannot start child process; Win32 error "+std::to_string(GetLastError()));
    CloseHandle(process.hThread);
    Child result; result.handle=process.hProcess; return result;
}

struct RuntimePath {
    std::wstring old;
    explicit RuntimePath(const fs::path& file) {
        const DWORD count=GetEnvironmentVariableW(L"PATH",nullptr,0);
        std::wstring buffer(count,L'\0');
        if (count) { GetEnvironmentVariableW(L"PATH",buffer.data(),count); buffer.resize(count-1); }
        old=buffer;
        std::ifstream input(file);
        if (!input) throw std::runtime_error("Missing runtime_directories.txt; configure reconstruction first.");
        std::string line; std::getline(input,line);
        if (!line.empty() && line.back()=='\r') line.pop_back();
        std::stringstream fields(line); std::string field; std::wstring prefix;
        while (std::getline(fields,field,';')) {
            if (field.empty()) continue;
            const fs::path directory=fs::u8path(field);
            if (!fs::is_directory(directory)) throw std::runtime_error("Configured DLL directory is unavailable.");
            prefix+=directory.wstring()+L';';
        }
        if (prefix.empty()) throw std::runtime_error("Runtime DLL directories are empty.");
        if (!SetEnvironmentVariableW(L"PATH",(prefix+old).c_str())) throw std::runtime_error("Cannot set child runtime PATH.");
    }
    ~RuntimePath() { SetEnvironmentVariableW(L"PATH",old.c_str()); }
};

void writeStatus(const fs::path& file,DWORD code) {
    const auto temp=fs::path(file.wstring()+L".tmp");
    std::ofstream out(temp); out << code << '\n'; out.close();
    if (!out) throw std::runtime_error("Cannot write capture exit status.");
    fs::rename(temp,file);
}

// Exceptions before/during capture notify the consumer; it drains jobs and
// writes failure diagnostics. Never forcibly terminate a hardware process.
struct ConsumerGuard {
    Child& process;
    fs::path output;
    bool joined=false;
    ~ConsumerGuard() {
        if (!joined) {
            try {
                fs::create_directories(output);
                std::ofstream(output/"pipeline.cancel") << "Launcher stopped\n";
                process.wait();
            } catch (...) {}
        }
    }
};

std::string groupName(int id) {
    std::ostringstream out; out << "group_" << std::setw(3) << std::setfill('0') << id; return out.str();
}

int number(const std::wstring& value,int low,int high) {
    std::size_t used=0; const int result=std::stoi(value,&used);
    if (used!=value.size() || result<low || result>high) throw std::runtime_error("Invalid integer option.");
    return result;
}

double real(const std::wstring& value,double low,double high) {
    wchar_t* end=nullptr;
    const double result=std::wcstod(value.c_str(),&end);
    if (end!=value.c_str()+value.size() || !std::isfinite(result) || result<low || result>high)
        throw std::runtime_error("Invalid numeric option.");
    return result;
}

bool inside(const fs::path& child,const fs::path& parent) {
    const auto c=fs::weakly_canonical(child),p=fs::weakly_canonical(parent);
    auto a=c.begin(),b=p.begin();
    for (;b!=p.end();++a,++b) {
        if (a==c.end() || _wcsicmp(a->c_str(),b->c_str())!=0) return false;
    }
    return true;
}

void usage() {
    std::cout << "online_scan [--input NEW_IMAGE_DIR] [--output NEW_RESULT_DIR] [--port COM3]\n"
        "  Capture + reconstruction + incremental ICP concurrently (starts after 3 reconstructed groups); final fusion after drain.\n"
        "  --dry-run                 Validate paths and print plan; no hardware/files created\n"
        "  --replay-input DIR        Replay saved images instead of hardware (verification)\n"
        "  --groups N                Replay count; real rotary sweep is always 24\n"
        "  --replay-delay-ms N        Interval between replay groups (default 1200)\n"
        "  --tilt-offset DEG         Arm angle offset from horizontal (default 15)\n"
        "  --registration-mode MODE  hybrid|legacy-axis|axis-plane|free; auto when omitted\n"
        "  --final-fusion-voxel-mm MM  Final fusion voxel size (default 0.2)\n"
        "  --save-group-images|--no-save-group-images\n"
        "  --save-group-maps|--no-save-group-maps\n"
        "  --save-group-pointclouds|--no-save-group-pointclouds\n"
        "  --save-coarse-pointclouds|--no-save-coarse-pointclouds\n"
        "  --no-registration-diagnostics\n"
        "  --cancel-file FILE        Stop the producer after the current group\n"
        "  --reconstruction-exe FILE Override reconstruction executable location\n";
}
} // namespace

int wmain(int argc,wchar_t** argv) try {
    const fs::path self=executablePath(),root=fs::path(ONLINE_PROJECT_ROOT);
    const auto stamp=std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
    const std::string session="online_"+std::to_string(stamp);
    fs::path images=root/"applications/image_saved/rotary_objects"/session;
    fs::path output=root/"applications/reconstruction_cpp/results/current"/session;
    const fs::path reconstructionBuild=root/"applications/reconstruction_cpp/build";
    fs::path reconstruct=reconstructionBuild/"Release/ICP_reconstruction.exe";
    if (!fs::is_regular_file(reconstruct)) reconstruct=reconstructionBuild/"ICP_reconstruction.exe";
    fs::path calibration=root/"applications/reconstruction_matlab/depth_results/depth_calibration.mat";
    fs::path camera=root/"applications/reconstruction_cpp/camera_calibration.yml";
    fs::path replay;
    fs::path cancelFile;
    std::wstring port=L"COM3";
    std::wstring registrationMode;
    std::wstring patternSet=L"legacy18";
    bool t16Visibility=false,noMultiviewFilter=false;
    double finalFusionVoxelMM=0.2;
    double exposureUs=80000.0,ledMa=305.0,icpVoxelMM=1.0,minOverlap=0.65,maxRmse=0.50;
    double singleDepthMinMM=200.0,singleDepthMaxMM=500.0,multiviewDepthMinMM=300.0,multiviewDepthMaxMM=500.0;
    double postprocessVoxelMM=0.2,statisticalStdMultiplier=1.5;
    std::wstring triggerSource=L"line3";
    bool saveGroupImages=true,saveGroupMaps=false,saveGroupPointClouds=true,saveRegistrationDiagnostics=true;
    bool saveCoarsePointClouds=false;
    bool statisticalFilter=true,finalStatisticalFilter=false;
    bool dry=false,producerOnly=false;
    int groups=24,delay=1200,failAfter=0,tiltOffset=15,panSpeed=75,panMs=400;
    int candidateThreads=2,statisticalNeighbors=24;
    for (int i=1;i<argc;++i) {
        const std::wstring arg=argv[i];
        const auto value=[&] { if (++i>=argc) throw std::runtime_error("Missing option value."); return std::wstring(argv[i]); };
        if (arg==L"--help" || arg==L"-h") { usage(); return 0; }
        if (arg==L"--input") images=value();
        else if (arg==L"--output") output=value();
        else if (arg==L"--port") port=value();
        else if (arg==L"--tilt-offset") tiltOffset=number(value(),0,35);
        else if (arg==L"--pan-speed") {
            panSpeed=number(value(),-127,127);
            if (panSpeed==0) throw std::runtime_error("--pan-speed must not be zero.");
        } else if (arg==L"--pan-ms") panMs=number(value(),1,60000);
        else if (arg==L"--exposure-us") exposureUs=real(value(),1.0,1000000.0);
        else if (arg==L"--led-ma") ledMa=real(value(),305.0,2500.0);
        else if (arg==L"--trigger-source") {
            triggerSource=value();
            if (triggerSource!=L"line1" && triggerSource!=L"line3" && triggerSource!=L"line4")
                throw std::runtime_error("--trigger-source must be line1, line3, or line4.");
        }
        else if (arg==L"--cancel-file") cancelFile=value();
        else if (arg==L"--replay-input") replay=value();
        else if (arg==L"--groups") groups=number(value(),1,999);
        else if (arg==L"--replay-delay-ms") delay=number(value(),0,60000);
        else if (arg==L"--reconstruction-exe") reconstruct=value();
        else if (arg==L"--pattern-set") {
            patternSet=value();
            if(patternSet!=L"legacy18" && patternSet!=L"t16-gc5") throw std::runtime_error("Invalid Windows pattern set.");
        }
        else if (arg==L"--t16-visibility") t16Visibility=true;
        else if (arg==L"--no-multiview-filter") noMultiviewFilter=true;
        else if (arg==L"--calibration") calibration=value();
        else if (arg==L"--camera") camera=value();
        else if (arg==L"--registration-mode") {
            registrationMode=value();
            if (registrationMode!=L"hybrid" && registrationMode!=L"legacy-axis" &&
                registrationMode!=L"axis-plane" && registrationMode!=L"free")
                throw std::runtime_error("Invalid --registration-mode.");
        } else if (arg==L"--final-fusion-voxel-mm") {
            const auto text=value(); wchar_t* end=nullptr;
            finalFusionVoxelMM=std::wcstod(text.c_str(),&end);
            if (end!=text.c_str()+text.size() || !std::isfinite(finalFusionVoxelMM) ||
                finalFusionVoxelMM<=0.0 || finalFusionVoxelMM>5.0)
                throw std::runtime_error("--final-fusion-voxel-mm must be finite and in (0,5].");
        } else if (arg==L"--icp-voxel-mm") icpVoxelMM=real(value(),0.01,10.0);
        else if (arg==L"--min-overlap") minOverlap=real(value(),0.30,0.999);
        else if (arg==L"--max-rmse") maxRmse=real(value(),0.001,100.0);
        else if (arg==L"--candidate-threads") candidateThreads=number(value(),1,8);
        else if (arg==L"--single-depth-min-mm") singleDepthMinMM=real(value(),1.0,2000.0);
        else if (arg==L"--single-depth-max-mm") singleDepthMaxMM=real(value(),1.0,2000.0);
        else if (arg==L"--multiview-depth-min-mm") multiviewDepthMinMM=real(value(),1.0,2000.0);
        else if (arg==L"--multiview-depth-max-mm") multiviewDepthMaxMM=real(value(),1.0,2000.0);
        else if (arg==L"--postprocess-voxel-mm") postprocessVoxelMM=real(value(),0.0,10.0);
        else if (arg==L"--statistical-neighbors") statisticalNeighbors=number(value(),1,256);
        else if (arg==L"--statistical-std-multiplier") statisticalStdMultiplier=real(value(),0.1,10.0);
        else if (arg==L"--no-statistical-filter") statisticalFilter=false;
        else if (arg==L"--final-statistical-filter") finalStatisticalFilter=true;
        else if (arg==L"--save-group-images") saveGroupImages=true;
        else if (arg==L"--no-save-group-images") saveGroupImages=false;
        else if (arg==L"--save-group-maps") saveGroupMaps=true;
        else if (arg==L"--no-save-group-maps") saveGroupMaps=false;
        else if (arg==L"--save-group-pointclouds") saveGroupPointClouds=true;
        else if (arg==L"--no-save-group-pointclouds") saveGroupPointClouds=false;
        else if (arg==L"--save-coarse-pointclouds") saveCoarsePointClouds=true;
        else if (arg==L"--no-save-coarse-pointclouds") saveCoarsePointClouds=false;
        else if (arg==L"--no-registration-diagnostics") saveRegistrationDiagnostics=false;
        else if (arg==L"--dry-run") dry=true;
        else if (arg==L"--replay-producer") producerOnly=true;
        else if (arg==L"--replay-fail-after") failAfter=number(value(),1,999);
        else throw std::runtime_error("Unknown online_scan option.");
    }
    const int frames=patternSet==L"t16-gc5"?16:18;
    if(t16Visibility && frames!=16) throw std::runtime_error("--t16-visibility requires t16-gc5.");
    if (singleDepthMinMM>=singleDepthMaxMM || multiviewDepthMinMM>=multiviewDepthMaxMM)
        throw std::runtime_error("Depth minimum must be lower than maximum for each scan mode.");
    images=fs::absolute(images).lexically_normal(); output=fs::absolute(output).lexically_normal();
    reconstruct=fs::absolute(reconstruct).lexically_normal();
    calibration=fs::absolute(calibration).lexically_normal();
    camera=fs::absolute(camera).lexically_normal();
    if (!cancelFile.empty()) cancelFile=fs::absolute(cancelFile).lexically_normal();
    if (!replay.empty()) replay=fs::absolute(replay).lexically_normal();
    if (producerOnly) {
        if (replay.empty()) throw std::runtime_error("Replay producer requires --replay-input.");
        if (fs::is_regular_file(replay/"capture_schedule.csv"))
            fs::copy_file(replay/"capture_schedule.csv",images/"capture_schedule.csv");
        for (int id=1;id<=groups;++id) {
            if (!cancelFile.empty() && fs::exists(cancelFile)) {
                std::cout << "[Replay] cancelled; remaining groups skipped." << std::endl;
                return 1;
            }
            const auto folder=images/groupName(id);
            fs::create_directories(folder);
            // Replay preserves explicit skipped groups and their original IDs.
            std::string skipReason;
            if (capture_completion::skipped(replay/groupName(id),&skipReason)) {
                capture_completion::publishSkipped(folder,skipReason);
                std::cout << "[Replay] skipped " << groupName(id) << std::endl;
            } else {
                // The replay writes complete files before publishing exactly the same
                // manifest as rotary_scan; no original image or result is modified.
                for (const auto& name:capture_completion::patternNames(frames))
                    fs::copy_file(replay/groupName(id)/name,folder/name);
                capture_completion::publish(folder,frames);
                std::cout << "[Replay] published " << groupName(id) << std::endl;
            }
            if (failAfter==id) return 23;
            if (id<groups) {
                const auto next=std::chrono::steady_clock::now()+std::chrono::milliseconds(delay);
                while (std::chrono::steady_clock::now()<next) {
                    if (!cancelFile.empty() && fs::exists(cancelFile)) return 1;
                    std::this_thread::sleep_for(std::chrono::milliseconds(50));
                }
            }
        }
        return 0;
    }
    const auto rotary=self.parent_path()/"rotary_scan.exe";
    if (replay.empty() && groups!=24) throw std::runtime_error("Hardware tilt sweep requires exactly 24 groups.");
    if (!replay.empty()) {
        if (inside(images,replay) || inside(replay,images) || inside(output,replay) || inside(replay,output))
            throw std::runtime_error("Replay source must be separate from new input/output directories.");
        for (int id=1;id<=groups;++id)
            if (!capture_completion::skipped(replay/groupName(id)) &&
                capture_completion::snapshot(replay/groupName(id),frames).empty())
                throw std::runtime_error("Replay source has incomplete group "+groupName(id));
    }
    if (inside(images,output) || inside(output,images)) throw std::runtime_error("Image and result directories must be separate.");
    if (!cancelFile.empty() && fs::exists(cancelFile))
        throw std::runtime_error("Cancellation marker already exists; choose a new session path.");
    for (const auto& folder:{images,output})
        if (fs::exists(folder) && (!fs::is_directory(folder) || !fs::is_empty(folder)))
            throw std::runtime_error("Choose new or empty image/result directories; existing data are preserved.");
    if (!fs::is_regular_file(reconstruct)) throw std::runtime_error("Reconstruction executable is missing; build reconstruction_cpp first.");
    if (!fs::is_regular_file(calibration)) throw std::runtime_error("Depth calibration file is missing.");
    if (!fs::is_regular_file(camera)) throw std::runtime_error("Camera calibration YAML is missing.");
    if (replay.empty() && !fs::is_regular_file(rotary)) throw std::runtime_error("rotary_scan.exe is missing.");
    std::wcout << L"[Online] Images: " << images << L"\n[Online] Results: " << output << std::endl;
    if (dry) {
        std::cout << "[Online] DRY RUN: calibrate consumer -> " << (replay.empty()?"24-view hardware capture":"image replay")
            << " + reconstruction + incremental ICP (after 3 reconstructed groups) -> drain -> final fusion. No hardware opened.\n";
        const char* modeName=registrationMode.empty()?"auto":registrationMode==L"hybrid"?"hybrid":
            registrationMode==L"legacy-axis"?"legacy-axis":registrationMode==L"axis-plane"?"axis-plane":"free";
        std::cout << "[Online] Settings: registration=" << modeName
            << ", finalVoxelMM=" << finalFusionVoxelMM
            << ", saveImages=" << saveGroupImages << ", saveMaps=" << saveGroupMaps
            << ", saveLocalClouds=" << saveGroupPointClouds
            << ", saveRegistrationDiagnostics=" << saveRegistrationDiagnostics
            << ", icpVoxelMM=" << icpVoxelMM << ", minOverlap=" << minOverlap << ", maxRMSE=" << maxRmse
            << ", candidateThreads=" << candidateThreads
            << ", singleDepthMM=" << singleDepthMinMM << ".." << singleDepthMaxMM
            << ", multiviewDepthMM=" << multiviewDepthMinMM << ".." << multiviewDepthMaxMM
            << ", postprocessVoxelMM=" << postprocessVoxelMM
            << ", statisticalFilter=" << statisticalFilter << ", statisticalNeighbors=" << statisticalNeighbors
            << ", statisticalStdMultiplier=" << statisticalStdMultiplier
            << ", finalStatisticalFilter=" << finalStatisticalFilter << '\n';
        std::wcout << L"[Online] Capture settings: port=" << port << L", exposureUs=" << exposureUs
            << L", patternSet=" << patternSet << L", frames=" << frames
            << L", triggerSource=" << triggerSource << L", ledMA=" << ledMa
            << L", tiltOffset=" << tiltOffset << L", panSpeed=" << panSpeed << L", panMs=" << panMs
            << L"\n[Online] Calibration: " << calibration << L"\n[Online] Camera: " << camera << '\n';
        return 0;
    }
    fs::create_directories(images);
    const auto statusFile=images/"capture_process.status";
    std::vector<std::wstring> consumerArgs={L"--pipeline-full-scan",L"--expected-groups",std::to_wstring(groups),
        L"--input",images.wstring(),L"--output",output.wstring(),L"--poll-ms",L"200",L"--timeout-sec",L"7200",
        L"--calibration",calibration.wstring(),L"--camera",camera.wstring(),
        L"--capture-status-file",statusFile.wstring(),
        // Evaluate every registered reference candidate before selecting a
        // pose.  The interleaved 75/90/105-degree schedule has several
        // plausible nearby frames; stopping at the first accepted one can
        // lock in a poor transform and carry the error through the scan.
        L"--reference-policy",L"exhaustive"};
    consumerArgs.push_back(L"--pattern-set");consumerArgs.push_back(patternSet);
    if(noMultiviewFilter || frames==16)consumerArgs.push_back(L"--no-multiview-filter");
    if(t16Visibility)consumerArgs.push_back(L"--t16-visibility");
    consumerArgs.push_back(saveGroupImages?L"--save-group-images":L"--no-save-group-images");
    consumerArgs.push_back(saveGroupMaps?L"--save-group-maps":L"--no-save-group-maps");
    consumerArgs.push_back(saveGroupPointClouds?L"--save-group-pointclouds":L"--no-save-group-pointclouds");
    consumerArgs.push_back(saveCoarsePointClouds?L"--save-coarse-pointclouds":L"--no-save-coarse-pointclouds");
    if (!saveRegistrationDiagnostics) consumerArgs.push_back(L"--no-registration-diagnostics");
    consumerArgs.push_back(L"--final-fusion-voxel-mm");
    consumerArgs.push_back(std::to_wstring(finalFusionVoxelMM));
    if (!registrationMode.empty()) {
        consumerArgs.push_back(L"--registration-mode");
        consumerArgs.push_back(registrationMode);
    }
    consumerArgs.push_back(L"--icp-voxel-mm"); consumerArgs.push_back(std::to_wstring(icpVoxelMM));
    consumerArgs.push_back(L"--min-overlap"); consumerArgs.push_back(std::to_wstring(minOverlap));
    consumerArgs.push_back(L"--max-rmse"); consumerArgs.push_back(std::to_wstring(maxRmse));
    consumerArgs.push_back(L"--candidate-threads"); consumerArgs.push_back(std::to_wstring(candidateThreads));
    consumerArgs.push_back(L"--single-depth-min-mm"); consumerArgs.push_back(std::to_wstring(singleDepthMinMM));
    consumerArgs.push_back(L"--single-depth-max-mm"); consumerArgs.push_back(std::to_wstring(singleDepthMaxMM));
    consumerArgs.push_back(L"--multiview-depth-min-mm"); consumerArgs.push_back(std::to_wstring(multiviewDepthMinMM));
    consumerArgs.push_back(L"--multiview-depth-max-mm"); consumerArgs.push_back(std::to_wstring(multiviewDepthMaxMM));
    consumerArgs.push_back(L"--postprocess-voxel-mm"); consumerArgs.push_back(std::to_wstring(postprocessVoxelMM));
    consumerArgs.push_back(L"--statistical-neighbors"); consumerArgs.push_back(std::to_wstring(statisticalNeighbors));
    consumerArgs.push_back(L"--statistical-std-multiplier"); consumerArgs.push_back(std::to_wstring(statisticalStdMultiplier));
    if (!statisticalFilter) consumerArgs.push_back(L"--no-statistical-filter");
    if (finalStatisticalFilter) consumerArgs.push_back(L"--final-statistical-filter");
    if (!cancelFile.empty()) {
        consumerArgs.push_back(L"--cancel-file");
        consumerArgs.push_back(cancelFile.wstring());
    }
    std::cout << "[Online] Starting reconstruction; waiting for calibration readiness." << std::endl;
    Child consumer;
    {
        fs::path runtimeFile=reconstruct.parent_path()/"runtime_directories.txt";
        if (!fs::is_regular_file(runtimeFile)) runtimeFile=reconstruct.parent_path().parent_path()/"runtime_directories.txt";
        RuntimePath runtime(runtimeFile);
        Child started=start(reconstruct,consumerArgs);
        consumer.handle=started.handle; started.handle=nullptr;
    }
    ConsumerGuard guard{consumer,output};
    const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(30);
    while (!fs::is_regular_file(output/"pipeline.ready")) {
        if (!cancelFile.empty() && fs::exists(cancelFile))
            throw std::runtime_error("Online run cancelled before capture startup; hardware was not opened.");
        if (consumer.finished()) {
            guard.joined=true; consumer.wait();
            throw std::runtime_error("Reconstruction failed before capture startup; hardware was not opened.");
        }
        if (std::chrono::steady_clock::now()>deadline) throw std::runtime_error("Timed out loading reconstruction calibration; hardware was not opened.");
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    if (consumer.finished()) throw std::runtime_error("Consumer exited before capture startup.");
    if (!cancelFile.empty() && fs::exists(cancelFile))
        throw std::runtime_error("Online run cancelled before capture startup; hardware was not opened.");
    std::vector<std::wstring> args;
    fs::path producerExecutable;
    if (replay.empty()) {
        producerExecutable=rotary;
        args={L"--mode",L"trigger",L"--groups",L"24",L"--frames",std::to_wstring(frames),
              L"--pattern-set",patternSet,L"--frame-order",L"grouped",
              L"--pan-speed",std::to_wstring(panSpeed),L"--pan-ms",std::to_wstring(panMs),
              L"--tilt-offset",std::to_wstring(tiltOffset),L"--exposure-us",std::to_wstring(exposureUs),
              L"--trigger-source",triggerSource,L"--led-ma",std::to_wstring(ledMa),L"--port",port,
              L"--output",images.wstring()};
        if (!cancelFile.empty()) {
            args.push_back(L"--cancel-file");
            args.push_back(cancelFile.wstring());
        }
    } else {
        producerExecutable=self;
        args={L"--replay-producer",L"--replay-input",replay.wstring(),L"--input",images.wstring(),
            L"--groups",std::to_wstring(groups),L"--replay-delay-ms",std::to_wstring(delay),L"--pattern-set",patternSet};
        if (!cancelFile.empty()) { args.push_back(L"--cancel-file"); args.push_back(cancelFile.wstring()); }
        if (failAfter) { args.push_back(L"--replay-fail-after"); args.push_back(std::to_wstring(failAfter)); }
    }
    std::cout << "[Online] Calibration ready; starting " << (replay.empty()?"hardware capture":"offline replay") << '.' << std::endl;
    Child producer=start(producerExecutable,args);
    const DWORD producerExit=producer.wait();
    writeStatus(statusFile,producerExit);
    std::cout << "[Online] Capture exit=" << producerExit << "; waiting for reconstruction/ICP." << std::endl;
    const DWORD consumerExit=consumer.wait(); guard.joined=true;
    std::ofstream sessionLog(images/"online_session.txt");
    sessionLog << "captureExit=" << producerExit << "\nreconstructionExit=" << consumerExit
        << "\nmode=" << (replay.empty()?"hardware":"offline_replay") << '\n';
    sessionLog.close();
    if (!sessionLog) throw std::runtime_error("Cannot write online session status.");
    std::cout << "[Online] Finished: capture=" << producerExit << ", reconstruction/ICP=" << consumerExit << std::endl;
    return static_cast<int>(producerExit?producerExit:consumerExit);
} catch (const std::exception& error) {
    std::cerr << "[Online] " << error.what() << std::endl;
    return 1;
}
