#include "../capture_completion.h"

#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <sys/types.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <vector>

namespace fs = std::filesystem;

namespace {

struct Options {
    fs::path images;
    fs::path output;
    fs::path reconstruction;
    fs::path calibration;
    fs::path camera;
    fs::path cancellation;
    fs::path replay;
    std::string port = "/dev/ttyUSB1";
    std::string triggerSource = "line3";
    std::string registrationMode;
    std::string patternSet = "legacy18";
    bool t16Visibility = false;
    bool noMultiviewFilter = false;
    int frames() const { return patternSet=="t16-gc5"?16:18; }
    double exposureUs = 80000.0;
    double ledMa = 305.0;
    double finalFusionVoxelMM = 0.2;
    double icpVoxelMM = 1.0;
    double minOverlap = 0.65;
    double maxRmse = 0.50;
    double singleDepthMinMM = 200.0;
    double singleDepthMaxMM = 500.0;
    double multiviewDepthMinMM = 300.0;
    double multiviewDepthMaxMM = 500.0;
    double postprocessVoxelMM = 0.2;
    double statisticalStdMultiplier = 1.5;
    int groups = 24;
    int replayDelayMs = 1200;
    int tiltOffset = 15;
    int panSpeed = 75;
    int panMs = 400;
    int candidateThreads = 2;
    int statisticalNeighbors = 24;
    int replayFailAfter = 0;
    bool saveGroupImages = true;
    bool saveGroupMaps = false;
    bool saveGroupPointClouds = true;
    bool saveCoarsePointClouds = false;
    bool saveRegistrationDiagnostics = true;
    bool statisticalFilter = true;
    bool finalStatisticalFilter = false;
    bool dryRun = false;
    bool replayProducer = false;
};

class ChildProcess {
public:
    explicit ChildProcess(pid_t pid) : pid_(pid) {}
    ChildProcess(const ChildProcess&) = delete;
    ChildProcess& operator=(const ChildProcess&) = delete;
    ChildProcess(ChildProcess&& other) noexcept : pid_(other.pid_) { other.pid_ = -1; }
    ChildProcess& operator=(ChildProcess&& other) noexcept {
        if (this != &other) {
            pid_ = other.pid_;
            other.pid_ = -1;
        }
        return *this;
    }

    int wait() {
        if (pid_ < 0) throw std::runtime_error("Child process was already joined.");
        int status = 0;
        pid_t result;
        do { result = waitpid(pid_, &status, 0); } while (result < 0 && errno == EINTR);
        if (result < 0) throw std::runtime_error("Cannot wait for child process.");
        pid_ = -1;
        if (WIFEXITED(status)) return WEXITSTATUS(status);
        if (WIFSIGNALED(status)) return 128 + WTERMSIG(status);
        return 1;
    }

    bool tryWait(int& exitCode) {
        if (pid_ < 0) return true;
        int status = 0;
        const pid_t result = waitpid(pid_, &status, WNOHANG);
        if (result == 0) return false;
        if (result < 0 && errno == EINTR) return false;
        if (result < 0) throw std::runtime_error("Cannot query child process.");
        pid_ = -1;
        if (WIFEXITED(status)) exitCode = WEXITSTATUS(status);
        else if (WIFSIGNALED(status)) exitCode = 128 + WTERMSIG(status);
        else exitCode = 1;
        return true;
    }

private:
    pid_t pid_ = -1;
};

class ConsumerGuard {
public:
    ConsumerGuard(ChildProcess& child, fs::path output, fs::path cancellation)
        : child_(child), output_(std::move(output)), cancellation_(std::move(cancellation)) {}
    ~ConsumerGuard() {
        if (!joined_) {
            std::error_code ignored;
            fs::create_directories(output_, ignored);
            std::ofstream(output_ / "pipeline.cancel") << "Launcher stopped\n";
            if (!cancellation_.empty()) std::ofstream(cancellation_) << "Launcher stopped\n";
            try { child_.wait(); } catch (...) {}
        }
    }
    void joined() { joined_ = true; }

private:
    ChildProcess& child_;
    fs::path output_;
    fs::path cancellation_;
    bool joined_ = false;
};

std::string groupName(int id) {
    std::ostringstream name;
    name << "group_" << (id < 100 ? (id < 10 ? "00" : "0") : "") << id;
    return name.str();
}

int integer(const std::string& text, int minimum, int maximum, const char* option) {
    std::size_t used = 0;
    const int value = std::stoi(text, &used);
    if (used != text.size() || value < minimum || value > maximum)
        throw std::runtime_error(std::string("Invalid value for ") + option + ".");
    return value;
}

double real(const std::string& text, double minimum, double maximum, const char* option) {
    std::size_t used = 0;
    const double value = std::stod(text, &used);
    if (used != text.size() || !std::isfinite(value) || value < minimum || value > maximum)
        throw std::runtime_error(std::string("Invalid value for ") + option + ".");
    return value;
}

ChildProcess start(const fs::path& executable, const std::vector<std::string>& arguments) {
    const pid_t pid = fork();
    if (pid < 0) throw std::runtime_error("Cannot create child process.");
    if (pid == 0) {
        std::vector<std::string> storage;
        storage.reserve(arguments.size() + 1);
        storage.push_back(executable.string());
        storage.insert(storage.end(), arguments.begin(), arguments.end());
        std::vector<char*> argv;
        argv.reserve(storage.size() + 1);
        for (auto& value : storage) argv.push_back(value.data());
        argv.push_back(nullptr);
        execv(executable.c_str(), argv.data());
        std::cerr << "[Online] Cannot start " << executable << ": " << std::strerror(errno) << std::endl;
        _exit(127);
    }
    return ChildProcess(pid);
}

fs::path projectRoot(const char* executable) {
    const fs::path path = fs::weakly_canonical(fs::absolute(executable));
    return path.parent_path().parent_path().parent_path().parent_path();
}

bool inside(const fs::path& child, const fs::path& parent) {
    const fs::path c = fs::weakly_canonical(child);
    const fs::path p = fs::weakly_canonical(parent);
    auto a = c.begin();
    for (auto b = p.begin(); b != p.end(); ++a, ++b)
        if (a == c.end() || *a != *b) return false;
    return true;
}

bool availableOrEmpty(const fs::path& path) {
    return !fs::exists(path) || (fs::is_directory(path) && fs::is_empty(path));
}

void writeStatus(const fs::path& file, int exitCode) {
    const fs::path temporary = file.string() + ".tmp";
    std::ofstream output(temporary, std::ios::trunc);
    output << exitCode << '\n';
    output.close();
    if (!output) throw std::runtime_error("Cannot write capture process status.");
    std::error_code error;
    fs::rename(temporary, file, error);
    if (error) throw std::runtime_error("Cannot publish capture process status: " + error.message());
}

void usage() {
    std::cout << "online_scan --input DIR --output DIR --port DEVICE --calibration FILE --camera YAML\n"
                 "  Capture and reconstruct concurrently, then register after 3 groups and finish fusion.\n"
                 "  --dry-run --replay-input DIR --groups N --replay-delay-ms N\n"
                 "  --save-coarse-pointclouds|--no-save-coarse-pointclouds\n";
}

Options parse(int argc, char** argv) {
    Options o;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        auto value = [&]() -> std::string {
            if (++i >= argc) throw std::runtime_error("Missing option value for " + arg + ".");
            return argv[i];
        };
        if (arg == "--help" || arg == "-h") { usage(); std::exit(0); }
        else if (arg == "--input") o.images = value();
        else if (arg == "--output") o.output = value();
        else if (arg == "--port") o.port = value();
        else if (arg == "--tilt-offset") o.tiltOffset = integer(value(), 0, 35, "--tilt-offset");
        else if (arg == "--pan-speed") {
            o.panSpeed = integer(value(), -127, 127, "--pan-speed");
            if (o.panSpeed == 0) throw std::runtime_error("--pan-speed must not be zero.");
        } else if (arg == "--pan-ms") o.panMs = integer(value(), 1, 60000, "--pan-ms");
        else if (arg == "--exposure-us") o.exposureUs = real(value(), 1.0, 1000000.0, "--exposure-us");
        else if (arg == "--led-ma") o.ledMa = real(value(), 305.0, 2500.0, "--led-ma");
        else if (arg == "--trigger-source") {
            o.triggerSource = value();
            if (o.triggerSource != "line1" && o.triggerSource != "line3" && o.triggerSource != "line4")
                throw std::runtime_error("--trigger-source must be line1, line3, or line4.");
        } else if (arg == "--cancel-file") o.cancellation = value();
        else if (arg == "--replay-input") o.replay = value();
        else if (arg == "--groups") o.groups = integer(value(), 1, 999, "--groups");
        else if (arg == "--replay-delay-ms") o.replayDelayMs = integer(value(), 0, 60000, "--replay-delay-ms");
        else if (arg == "--reconstruction-exe") o.reconstruction = value();
        else if (arg == "--pattern-set") {
            o.patternSet=value();
            if(o.patternSet!="legacy18" && o.patternSet!="t16-gc5") throw std::runtime_error("Invalid --pattern-set.");
        }
        else if (arg == "--t16-visibility") o.t16Visibility=true;
        else if (arg == "--no-multiview-filter") o.noMultiviewFilter=true;
        else if (arg == "--calibration") o.calibration = value();
        else if (arg == "--camera") o.camera = value();
        else if (arg == "--registration-mode") {
            o.registrationMode = value();
            if (o.registrationMode != "hybrid" && o.registrationMode != "legacy-axis" &&
                o.registrationMode != "axis-plane" && o.registrationMode != "free")
                throw std::runtime_error("Invalid --registration-mode.");
        } else if (arg == "--final-fusion-voxel-mm") o.finalFusionVoxelMM = real(value(), 0.001, 5.0, "--final-fusion-voxel-mm");
        else if (arg == "--icp-voxel-mm") o.icpVoxelMM = real(value(), 0.01, 10.0, "--icp-voxel-mm");
        else if (arg == "--min-overlap") o.minOverlap = real(value(), 0.30, 0.999, "--min-overlap");
        else if (arg == "--max-rmse") o.maxRmse = real(value(), 0.001, 100.0, "--max-rmse");
        else if (arg == "--candidate-threads") o.candidateThreads = integer(value(), 1, 8, "--candidate-threads");
        else if (arg == "--single-depth-min-mm") o.singleDepthMinMM = real(value(), 1.0, 2000.0, "--single-depth-min-mm");
        else if (arg == "--single-depth-max-mm") o.singleDepthMaxMM = real(value(), 1.0, 2000.0, "--single-depth-max-mm");
        else if (arg == "--multiview-depth-min-mm") o.multiviewDepthMinMM = real(value(), 1.0, 2000.0, "--multiview-depth-min-mm");
        else if (arg == "--multiview-depth-max-mm") o.multiviewDepthMaxMM = real(value(), 1.0, 2000.0, "--multiview-depth-max-mm");
        else if (arg == "--postprocess-voxel-mm") o.postprocessVoxelMM = real(value(), 0.0, 10.0, "--postprocess-voxel-mm");
        else if (arg == "--statistical-neighbors") o.statisticalNeighbors = integer(value(), 1, 256, "--statistical-neighbors");
        else if (arg == "--statistical-std-multiplier") o.statisticalStdMultiplier = real(value(), 0.1, 10.0, "--statistical-std-multiplier");
        else if (arg == "--no-statistical-filter") o.statisticalFilter = false;
        else if (arg == "--final-statistical-filter") o.finalStatisticalFilter = true;
        else if (arg == "--save-group-images") o.saveGroupImages = true;
        else if (arg == "--no-save-group-images") o.saveGroupImages = false;
        else if (arg == "--save-group-maps") o.saveGroupMaps = true;
        else if (arg == "--no-save-group-maps") o.saveGroupMaps = false;
        else if (arg == "--save-group-pointclouds") o.saveGroupPointClouds = true;
        else if (arg == "--no-save-group-pointclouds") o.saveGroupPointClouds = false;
        else if (arg == "--save-coarse-pointclouds") o.saveCoarsePointClouds = true;
        else if (arg == "--no-save-coarse-pointclouds") o.saveCoarsePointClouds = false;
        else if (arg == "--no-registration-diagnostics") o.saveRegistrationDiagnostics = false;
        else if (arg == "--dry-run") o.dryRun = true;
        else if (arg == "--replay-producer") o.replayProducer = true;
        else if (arg == "--replay-fail-after") o.replayFailAfter = integer(value(), 1, 999, "--replay-fail-after");
        else throw std::runtime_error("Unknown online_scan option: " + arg);
    }
    if(o.t16Visibility && o.frames()!=16)throw std::runtime_error("--t16-visibility requires t16-gc5.");
    return o;
}

std::vector<std::string> consumerArguments(const Options& o, int groups,
                                           const fs::path& statusFile) {
    std::vector<std::string> args{
        "--pipeline-full-scan", "--expected-groups", std::to_string(groups),
        "--input", o.images.string(), "--output", o.output.string(),
        "--poll-ms", "200", "--timeout-sec", "7200",
        "--calibration", o.calibration.string(), "--camera", o.camera.string(),
        "--capture-status-file", statusFile.string(), "--reference-policy", "exhaustive",
        "--final-fusion-voxel-mm", std::to_string(o.finalFusionVoxelMM),
        "--icp-voxel-mm", std::to_string(o.icpVoxelMM),
        "--min-overlap", std::to_string(o.minOverlap), "--max-rmse", std::to_string(o.maxRmse),
        "--candidate-threads", std::to_string(o.candidateThreads),
        "--single-depth-min-mm", std::to_string(o.singleDepthMinMM),
        "--single-depth-max-mm", std::to_string(o.singleDepthMaxMM),
        "--multiview-depth-min-mm", std::to_string(o.multiviewDepthMinMM),
        "--multiview-depth-max-mm", std::to_string(o.multiviewDepthMaxMM),
        "--postprocess-voxel-mm", std::to_string(o.postprocessVoxelMM),
        "--statistical-neighbors", std::to_string(o.statisticalNeighbors),
        "--statistical-std-multiplier", std::to_string(o.statisticalStdMultiplier)};
    args.push_back("--pattern-set");args.push_back(o.patternSet);
    if(o.noMultiviewFilter || o.frames()==16)args.push_back("--no-multiview-filter");
    if(o.t16Visibility)args.push_back("--t16-visibility");
    args.push_back(o.saveGroupImages ? "--save-group-images" : "--no-save-group-images");
    args.push_back(o.saveGroupMaps ? "--save-group-maps" : "--no-save-group-maps");
    args.push_back(o.saveGroupPointClouds ? "--save-group-pointclouds" : "--no-save-group-pointclouds");
    args.push_back(o.saveCoarsePointClouds ? "--save-coarse-pointclouds" : "--no-save-coarse-pointclouds");
    if (!o.saveRegistrationDiagnostics) args.push_back("--no-registration-diagnostics");
    if (!o.registrationMode.empty()) { args.push_back("--registration-mode"); args.push_back(o.registrationMode); }
    if (!o.statisticalFilter) args.push_back("--no-statistical-filter");
    if (o.finalStatisticalFilter) args.push_back("--final-statistical-filter");
    if (!o.cancellation.empty()) { args.push_back("--cancel-file"); args.push_back(o.cancellation.string()); }
    return args;
}

int replayProducer(const Options& o) {
    if (o.replay.empty()) throw std::runtime_error("Replay producer requires --replay-input.");
    if (!fs::is_directory(o.replay)) throw std::runtime_error("Replay source directory is missing.");
    if (fs::is_regular_file(o.replay / "capture_schedule.csv")) {
        fs::create_directories(o.images);
        fs::copy_file(o.replay / "capture_schedule.csv", o.images / "capture_schedule.csv");
    }
    for (int id = 1; id <= o.groups; ++id) {
        if (!o.cancellation.empty() && fs::exists(o.cancellation)) {
            std::cout << "[Replay] cancelled; remaining groups skipped." << std::endl;
            return 1;
        }
        const fs::path source = o.replay / groupName(id);
        const fs::path destination = o.images / groupName(id);
        std::string skipReason;
        fs::create_directories(destination);
        if (capture_completion::skipped(source,&skipReason)) {
            capture_completion::publishSkipped(destination,skipReason);
            std::cout << "[Replay] skipped " << groupName(id) << std::endl;
        } else {
            if (capture_completion::snapshot(source,o.frames()).empty())
                throw std::runtime_error("Replay source has incomplete group " + groupName(id));
            for (const auto& name : capture_completion::patternNames(o.frames()))
                fs::copy_file(source / name, destination / name);
            capture_completion::publish(destination,o.frames());
            std::cout << "[Replay] published " << groupName(id) << std::endl;
        }
        if (o.replayFailAfter == id) return 23;
        if (id < o.groups) {
            const auto next=std::chrono::steady_clock::now()+std::chrono::milliseconds(o.replayDelayMs);
            while (std::chrono::steady_clock::now()<next) {
                if (!o.cancellation.empty() && fs::exists(o.cancellation)) return 1;
                std::this_thread::sleep_for(std::chrono::milliseconds(50));
            }
        }
    }
    return 0;
}

} // namespace

int main(int argc, char** argv) try {
    Options o = parse(argc, argv);
    const fs::path root = projectRoot(argv[0]);
    if (o.images.empty()) o.images = root / "applications/image_saved/rotary_objects" /
        ("online_" + std::to_string(std::chrono::system_clock::now().time_since_epoch().count()));
    if (o.output.empty()) o.output = root / "applications/reconstruction_cpp/results/current" /
        ("online_" + std::to_string(std::chrono::system_clock::now().time_since_epoch().count()));
    if (o.reconstruction.empty()) o.reconstruction = root / "applications/reconstruction_cpp/build/ICP_reconstruction";
    if (o.calibration.empty()) o.calibration = root / "applications/reconstruction_matlab/depth_results/depth_calibration.mat";
    if (o.camera.empty()) o.camera = root / "applications/reconstruction_cpp/camera_calibration.yml";

    o.images = fs::absolute(o.images).lexically_normal();
    o.output = fs::absolute(o.output).lexically_normal();
    o.reconstruction = fs::absolute(o.reconstruction).lexically_normal();
    o.calibration = fs::absolute(o.calibration).lexically_normal();
    o.camera = fs::absolute(o.camera).lexically_normal();
    if (!o.cancellation.empty()) o.cancellation = fs::absolute(o.cancellation).lexically_normal();
    else o.cancellation = o.output / "online.cancel";
    if (!o.replay.empty()) o.replay = fs::absolute(o.replay).lexically_normal();

    if (o.replayProducer) return replayProducer(o);
    if (o.singleDepthMinMM >= o.singleDepthMaxMM || o.multiviewDepthMinMM >= o.multiviewDepthMaxMM)
        throw std::runtime_error("Depth minimum must be lower than maximum for each scan mode.");
    if (o.port.empty()) throw std::runtime_error("Select the rotary platform serial port.");
    if (o.replay.empty() && o.groups != 24)
        throw std::runtime_error("Hardware tilt sweep requires exactly 24 groups.");
    if (!o.replay.empty() && (inside(o.images, o.replay) || inside(o.replay, o.images) ||
        inside(o.output, o.replay) || inside(o.replay, o.output)))
        throw std::runtime_error("Replay source must be separate from new image/result directories.");
    if (inside(o.images, o.output) || inside(o.output, o.images))
        throw std::runtime_error("Image and result directories must be separate.");
    if ((!o.cancellation.empty() && fs::exists(o.cancellation)) ||
        !availableOrEmpty(o.images) || !availableOrEmpty(o.output))
        throw std::runtime_error("Choose new or empty input/output directories and a new cancellation path.");
    if (!fs::is_regular_file(o.reconstruction))
        throw std::runtime_error("Reconstruction executable is missing; build reconstruction_cpp first.");
    if (!fs::is_regular_file(o.calibration)) throw std::runtime_error("Depth calibration file is missing.");
    if (!fs::is_regular_file(o.camera)) throw std::runtime_error("Camera calibration YAML is missing.");
    const fs::path rotary = root / "applications/rotary_scan/build/rotary_scan";
    if (o.replay.empty() && !fs::is_regular_file(rotary))
        throw std::runtime_error("rotary_scan executable is missing.");
    if (!o.replay.empty()) {
        for (int id = 1; id <= o.groups; ++id)
            if (!capture_completion::skipped(o.replay / groupName(id)) &&
                capture_completion::snapshot(o.replay / groupName(id),o.frames()).empty())
                throw std::runtime_error("Replay source has incomplete group " + groupName(id));
    }
    if (o.dryRun) {
        std::cout << "[Online] DRY RUN: " << (o.replay.empty() ? "24-view hardware capture" : "saved-image replay")
                  << " + concurrent reconstruction + incremental ICP after 3 groups + final fusion.\n"
                  << "[Online] input=" << o.images << "\n[Online] output=" << o.output
                  << "\n[Online] port=" << o.port << " registration="
                  << (o.registrationMode.empty() ? "auto" : o.registrationMode) << '\n';
        return 0;
    }

    fs::create_directories(o.images);
    const fs::path statusFile = o.images / "capture_process.status";
    ChildProcess consumer = start(o.reconstruction,
        consumerArguments(o, o.replay.empty() ? 24 : o.groups, statusFile));
    ConsumerGuard consumerGuard(consumer, o.output, o.cancellation);
    const auto startupDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
    while (!fs::is_regular_file(o.output / "pipeline.ready")) {
        if (fs::exists(o.cancellation))
            throw std::runtime_error("Online run cancelled before capture startup; hardware was not opened.");
        int exitCode = 0;
        if (consumer.tryWait(exitCode)) {
            consumerGuard.joined();
            throw std::runtime_error("Reconstruction did not become ready; capture was not started (exit=" +
                                     std::to_string(exitCode) + ").");
        }
        if (std::chrono::steady_clock::now() > startupDeadline)
            throw std::runtime_error("Timed out waiting for reconstruction calibration; capture was not started.");
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }

    if (fs::exists(o.cancellation))
        throw std::runtime_error("Online run cancelled before capture startup; hardware was not opened.");
    const int captureGroups = o.replay.empty() ? 24 : o.groups;
    const fs::path producerExecutable = o.replay.empty() ? rotary : fs::absolute(argv[0]);
    std::vector<std::string> producerArgs;
    if (o.replay.empty()) {
        producerArgs = {"--mode", "trigger", "--groups", "24", "--frames", std::to_string(o.frames()),
            "--pattern-set",o.patternSet,"--frame-order","grouped",
            "--pan-speed", std::to_string(o.panSpeed), "--pan-ms", std::to_string(o.panMs),
            "--tilt-offset", std::to_string(o.tiltOffset), "--exposure-us", std::to_string(o.exposureUs),
            "--trigger-source", o.triggerSource, "--led-ma", std::to_string(o.ledMa),
            "--port", o.port, "--output", o.images.string()};
    } else {
        producerArgs = {"--replay-producer", "--replay-input", o.replay.string(),
            "--input", o.images.string(), "--groups", std::to_string(captureGroups),
            "--replay-delay-ms", std::to_string(o.replayDelayMs),"--pattern-set",o.patternSet};
        if (o.replayFailAfter) {
            producerArgs.push_back("--replay-fail-after");
            producerArgs.push_back(std::to_string(o.replayFailAfter));
        }
    }
    if (!o.cancellation.empty()) { producerArgs.push_back("--cancel-file"); producerArgs.push_back(o.cancellation.string()); }

    std::cout << "[Online] Reconstruction ready; starting "
              << (o.replay.empty() ? "hardware capture" : "offline replay") << '.' << std::endl;
    ChildProcess producer = start(producerExecutable, producerArgs);
    int producerExit = 0;
    while (!producer.tryWait(producerExit)) {
        int consumerExit = 0;
        if (consumer.tryWait(consumerExit)) {
            if (!o.cancellation.empty()) std::ofstream(o.cancellation) << "Reconstruction exited\n";
            producerExit = producer.wait();
            writeStatus(statusFile, producerExit);
            consumerGuard.joined();
            std::cout << "[Online] Reconstruction exited before capture completed (exit="
                      << consumerExit << ").\n";
            return consumerExit == 0 ? producerExit : consumerExit;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    writeStatus(statusFile, producerExit);
    std::cout << "[Online] Capture exit=" << producerExit << "; waiting for reconstruction and registration.\n";
    const int reconstructionExit = consumer.wait();
    consumerGuard.joined();
    std::ofstream sessionLog(o.images / "online_session.txt");
    sessionLog << "captureExit=" << producerExit << "\nreconstructionExit=" << reconstructionExit
               << "\nmode=" << (o.replay.empty() ? "hardware" : "offline_replay") << '\n';
    if (!sessionLog) throw std::runtime_error("Cannot write online session status.");
    std::cout << "[Online] Finished: capture=" << producerExit
              << ", reconstruction/ICP=" << reconstructionExit << std::endl;
    return producerExit ? producerExit : reconstructionExit;
} catch (const std::exception& error) {
    std::cerr << "[Online] " << error.what() << std::endl;
    return 1;
}
