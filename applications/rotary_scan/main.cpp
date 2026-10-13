#include <camera.h>
#include <dlp_control.h>
#include <cypress_i2c.h>
#include <platform.h>

#include <cerrno>
#include <cstdlib>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <string>
#include <thread>
#include <chrono>
#include <vector>

#ifdef _WIN32
#include <direct.h>
#else
#include <sys/stat.h>
#endif

namespace {

/**
 * @brief 相机曝光时间，单位为微秒。
 * @details 该值用于自由运行图像；外触发结构光时应与投影仪的有效曝光窗口匹配。
 */
//constexpr double kExposureUs = 200000.0;  //自然光下采图，识别AprilTag
constexpr double kExposureUs = 80000.0;     //暗场下采结构光图

/** @brief 相机模拟增益，单位为 dB。建议保持 0，优先通过曝光和投影亮度调节。 */
constexpr double kGain = 0.0;

/** @brief DLP3010 红、绿、蓝 LED 目标电流，单位为 mA。 */
constexpr float kLedMa = 600.0f;

/** @brief 相机采集宽度/高度，单位为像素*/
constexpr int kCaptureWidth = 4096;
constexpr int kCaptureHeight = 3000;

/**
 * @brief 当前 DLP 图案表一轮输出的图像数。
 * @details 当前顺序为 black、white、6 位格雷码、6 位互补格雷码和 4 步相移。
 *          外触发模式必须保持该数量，否则会造成图案与图像错位。
 */
constexpr int kExternalPatternFrames = 18;

/**
 * @brief 自由运行图像的起始文件名索引。
 * @details 从该索引开始会映射为 free_0000.bmp、free_0001.bmp 等文件名。
 */
constexpr int kFreeFrameStartIndex = 1000;

enum class CaptureMode { Trigger, FreeRun };

// ============================================================================
// Trigger 需要 DLP3010 的 Line3 外触发和当前 18 帧图案表；
// ============================================================================
/** @brief 默认采集模式：Trigger 为投影同步模式，FreeRun 为相机无触发模式。 */
//constexpr CaptureMode kDefaultMode = CaptureMode::FreeRun;
constexpr CaptureMode kDefaultMode = CaptureMode::Trigger;

/** @brief 手动设置总采集组数；第一组原地拍摄，之后每组移动一次。 */
constexpr int kDefaultGroupCount = 20;

/**
 * @brief 自由运行模式下每组采集的图像数。
 * @note 切换到 Trigger 模式后，该值不生效，每组必须采集 18 张。
 */
constexpr int kDefaultFreeRunFrames = 1;


/** @brief 平台转动后等待稳定的时间，单位为毫秒。 */
constexpr int kDefaultSettleMs = 1500;

/**
 * @brief 开环旋转步进参数。
 * @details A 舵机以速度命令运行固定时间，再重复发送停止帧。
 *          这组参数来自当前实测配置，不能视为精确角度反馈。
 */
constexpr int kPanSpeed = 50;
constexpr int kTiltPwm = TILT_HOME_PWM;
constexpr int kWaitMs = 250;
constexpr int kStopFrameCount = 6;
constexpr int kStopFrameIntervalMs = 50;

/**
 * @brief 自由运行模式下是否同时启动 DLP 投影。
 * @warning 自由运行图像没有与投影图案同步，不能直接用于相位解算。
 */
constexpr bool kDefaultProjectInFreeRun = false;

/** @brief 是否控制旋转平台；设为 false 可在固定平台或调试相机时使用。 */
constexpr bool kDefaultUsePlatform = true;

/**
 * @brief 是否在采集前验证平台已经处于 USART 模式。
 * @details 厂家控制板上电后可能默认处于 PS2 模式；该模式不会返回本项目
 *          所需的 USART 反馈，验证失败时程序会停止，避免平台不动却继续采集。
 */
constexpr bool kDefaultVerifyPlatformUsart = true;

/** @brief 旋转平台串口号，以设备管理器中的实际端口为准。 */
const char* const kDefaultPlatformPort = "COM3";

struct ScanConfig {
    /** @brief 当前采集模式。 */
    CaptureMode mode = kDefaultMode;
    /** @brief 每组图像数量；自由运行可自定义，外触发固定为 18。 */
    int framesPerGroup =
        (kDefaultMode == CaptureMode::Trigger) ? kExternalPatternFrames
                                               : kDefaultFreeRunFrames;
    /** @brief 总采集组数；实际移动次数为 groupCount-1。 */
    int groupCount = kDefaultGroupCount;
    /** @brief 所有组使用的 Tilt 绝对角度，单位为度。 */
    int tilt = TILT_CENTER;
    /** @brief 平台运动后的稳定等待时间，单位为毫秒。 */
    int settleMs = kDefaultSettleMs;
    /** @brief 平台控制器使用的串口号。 */
    std::string port = kDefaultPlatformPort;
    /** @brief 所有旋转组的输出根目录。 */
    std::string outputRoot = std::string(IMAGE_SAVED_PATH) + "/rotary_scan";
    /** @brief 自由运行模式下是否启动投影序列。 */
    bool projectInFreeRun = kDefaultProjectInFreeRun;
    /** @brief 是否启用旋转平台控制。 */
    bool usePlatform = kDefaultUsePlatform;
    /** @brief 是否要求启动前收到平台 USART 反馈。 */
    bool verifyPlatformUsart = kDefaultVerifyPlatformUsart;
};

const std::vector<std::string> kPatternNames = {
    "black.bmp", "white.bmp",
    "GC1.bmp", "GC2.bmp", "GC3.bmp", "GC4.bmp", "GC5.bmp", "GC6.bmp",
    "GC1_inv.bmp", "GC2_inv.bmp", "GC3_inv.bmp", "GC4_inv.bmp",
    "GC5_inv.bmp", "GC6_inv.bmp", "PS1.bmp", "PS2.bmp", "PS3.bmp", "PS4.bmp"
};

std::string imageName(int index)
{
    if (index >= 0 && index < static_cast<int>(kPatternNames.size()))
        return kPatternNames[static_cast<size_t>(index)];

    std::ostringstream name;
    name << "free_" << std::setw(4) << std::setfill('0')
         << (index - kFreeFrameStartIndex) << ".bmp";
    return name.str();
}

bool ensureDirectory(const std::string& path)
{
    if (path.empty()) return false;
    std::string normalized = path;
    for (char& ch : normalized) {
        if (ch == '\\') ch = '/';
    }

    // Create each component so both the default output path and a custom
    // drive-qualified path such as D:/scan/output work on Windows.
    size_t firstComponent = 0;
#ifdef _WIN32
    if (normalized.size() >= 2 && normalized[1] == ':') firstComponent = 2;
#endif
    for (size_t pos = firstComponent; pos <= normalized.size(); ++pos) {
        if (pos != normalized.size() && normalized[pos] != '/') continue;
        if (pos <= firstComponent) continue;
        std::string component = normalized.substr(0, pos);
        while (component.size() > firstComponent && component.back() == '/')
            component.pop_back();
        if (component.size() <= firstComponent) continue;
#ifdef _WIN32
        if (_mkdir(component.c_str()) != 0 && errno != EEXIST) return false;
#else
        if (mkdir(component.c_str(), 0755) != 0 && errno != EEXIST) return false;
#endif
    }
    return true;
}

bool parseInt(const char* text, int& value)
{
    if (!text || *text == '\0') return false;
    char* end = nullptr;
    const long parsed = std::strtol(text, &end, 10);
    if (*end != '\0' || parsed < -1000000L || parsed > 1000000L) return false;
    value = static_cast<int>(parsed);
    return true;
}

bool parseOptionValue(int argc, char* argv[], int& i,
                      const char* option, std::string& value)
{
    if (std::string(argv[i]) != option || i + 1 >= argc) return false;
    value = argv[++i];
    return true;
}

void printHelp()
{
    std::cout
        << "rotary_scan - rotary structured-light acquisition\n\n"
        << "Usage:\n  rotary_scan [options]\n\n"
        << "  --mode trigger|free       External-trigger patterns or free-run camera\n"
         << "  --frames N                Images per group (free: any N; trigger: 18)\n"
         << "  --tilt DEG                Legacy option; fixed B command remains 750 PWM\n"
         << "  --settle-ms MS            Wait after each fixed step (default 1500)\n"
        << "  --port COMx               Platform serial port (default COM3)\n"
        << "  --output PATH             Root output directory\n"
        << "  --project-in-free-run     Play DLP while free-running (not synchronized)\n"
        << "  --no-platform             Do not move the rotary platform\n"
        << "  --help                    Show this help\n\n"
        << "Examples:\n"
        << "  rotary_scan --mode trigger --frames 18\n"
        << "  rotary_scan --mode free --frames 1\n";
}

bool parseArgs(int argc, char* argv[], ScanConfig& config)
{
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--help" || arg == "-h") {
            printHelp();
            return false;
        }

        std::string value;
        int parsed = 0;
        if (parseOptionValue(argc, argv, i, "--mode", value)) {
            if (value == "trigger") config.mode = CaptureMode::Trigger;
            else if (value == "free") config.mode = CaptureMode::FreeRun;
            else { std::cerr << "[Args] --mode must be trigger or free.\n"; return false; }
        } else if (parseOptionValue(argc, argv, i, "--frames", value)) {
            if (!parseInt(value.c_str(), parsed)) { std::cerr << "[Args] invalid --frames.\n"; return false; }
            config.framesPerGroup = parsed;
        } else if (parseOptionValue(argc, argv, i, "--tilt", value)) {
            if (!parseInt(value.c_str(), parsed)) { std::cerr << "[Args] invalid --tilt.\n"; return false; }
            config.tilt = parsed;
        } else if (parseOptionValue(argc, argv, i, "--settle-ms", value)) {
            if (!parseInt(value.c_str(), parsed)) { std::cerr << "[Args] invalid --settle-ms.\n"; return false; }
            config.settleMs = parsed;
        } else if (parseOptionValue(argc, argv, i, "--port", config.port)) {
        } else if (parseOptionValue(argc, argv, i, "--output", config.outputRoot)) {
        } else if (arg == "--project-in-free-run") {
            config.projectInFreeRun = true;
        } else if (arg == "--no-platform") {
            config.usePlatform = false;
        } else {
            std::cerr << "[Args] Unknown option: " << arg << "\n";
            return false;
        }
    }

    if (config.groupCount <= 0 || config.framesPerGroup <= 0 || config.settleMs < 0) {
        std::cerr << "[Args] groups/frames must be positive and settle-ms non-negative.\n";
        return false;
    }
    if (config.mode == CaptureMode::Trigger && config.framesPerGroup != kExternalPatternFrames) {
        std::cerr << "[Args] external-trigger mode requires --frames 18 for the current DLP pattern table.\n";
        return false;
    }
    if (!isValidAngle(config.tilt, TILT_MIN, TILT_MAX)) {
        std::cerr << "[Args] tilt angle " << config.tilt << " is outside ["
                  << TILT_MIN << ", " << TILT_MAX << "].\n";
        return false;
    }
    return true;
}

std::string groupPath(const ScanConfig& config, int group)
{
    std::ostringstream name;
    name << config.outputRoot << "/group_"
         << std::setw(3) << std::setfill('0') << group;
    return name.str();
}

bool initializeDlp()
{
    InitConnectionAndCommandLayer();
    if (!CYPRESS_I2C_RequestI2CBusAccess()) {
        std::cerr << "[DLP] Failed to acquire I2C bus.\n";
        return false;
    }
    SetLedCurrentMilliAmps(kLedMa, kLedMa, kLedMa);
    PrintDeviceInfo();
    StopProjection();
    LoadPatternOrderTableEntryfromFlash();
    PreparePatternProjection();
    return true;
}

void releaseDlp()
{
    StopProjection();
    DisableTriggerOut2();
    CYPRESS_I2C_RelinquishI2CBusAccess();
}

void movePlatform(PlatformCtrl* platform, const ScanConfig& config,
                  int group, int pan)
{
    if (!platform) return;
    std::cout << "[Platform] group " << group << ": pan=" << pan
              << ", tilt=" << config.tilt << std::endl;
    // PAN is a continuous-rotation speed axis. A nominal angle label must
    // never be sent as a position command to the 360-degree firmware.
    platform->stopPan(kTiltPwm);
}

bool rotateOneFixedStep(PlatformCtrl* platform, const ScanConfig& config,
                        int group)
{
    if (!platform) return true;

    std::cout << "[Platform] group " << group
              << ": rotate speed=" << kPanSpeed
              << " for " << kWaitMs << " ms, tilt PWM=" << kTiltPwm
              << std::endl;

    platform->setPanSpeedPwm(kPanSpeed, kTiltPwm);
    std::this_thread::sleep_for(std::chrono::milliseconds(kWaitMs));

    // Repeat the stop frame so the final command is not lost in the UART buffer.
    for (int i = 0; i < kStopFrameCount; ++i) {
        platform->stopPan(kTiltPwm);
        std::this_thread::sleep_for(
            std::chrono::milliseconds(kStopFrameIntervalMs));
    }

    if (config.settleMs > 0) {
        std::this_thread::sleep_for(
            std::chrono::milliseconds(config.settleMs));
    }
    return true;
}

bool verifyPlatformUsart(PlatformCtrl& platform)
{
    // init() 已经发送过一次复位帧，这里给控制板一点时间并读取反馈。
    // PS2 模式通常仍能打开串口，但不会返回 A<pan>B<tilt> 格式的数据。
    for (int attempt = 1; attempt <= 3; ++attempt) {
        int pan = 0;
        int tilt = 0;
        if (platform.readFeedback(pan, tilt, 500)) {
            std::cout << "[Platform] USART feedback verified: pan=" << pan
                      << ", tilt=" << tilt << std::endl;
            return true;
        }
        if (attempt < 3)
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }

    std::cerr << "[Platform] No USART feedback received.\n"
              << "[Platform] The controller may still be in PS2 mode.\n"
              << "[Platform] Press the board's mode button to switch to USART, "
                 "then restart rotary_scan.exe.\n";
    return false;
}

} // namespace

int main(int argc, char* argv[])
{
    ScanConfig config;
    if (!parseArgs(argc, argv, config)) {
        return (argc > 1 && (std::string(argv[1]) == "--help" ||
                             std::string(argv[1]) == "-h")) ? 0 : 1;
    }

    std::cout << "[Config] mode="
              << (config.mode == CaptureMode::Trigger ? "trigger" : "free")
              << ", groups=" << config.groupCount
              << ", moves=" << (config.groupCount - 1)
              << ", frames/group=" << config.framesPerGroup
              << ", pan speed=" << kPanSpeed
              << ", move time=" << kWaitMs << " ms"
              << ", tilt PWM=" << kTiltPwm
              << ", output=" << config.outputRoot << std::endl;
    if (config.mode == CaptureMode::FreeRun && config.projectInFreeRun) {
        std::cerr << "[Config] WARNING: free-run projection is not synchronized to DLP patterns; "
                     "these frames are for acquisition/testing, not phase decoding.\n";
    }

    if (!ensureDirectory(config.outputRoot)) {
        std::cerr << "[Init] Cannot create output directory: " << config.outputRoot << std::endl;
        return 1;
    }

    PlatformCtrl platform;
    PlatformCtrl* platformPtr = nullptr;
    if (config.usePlatform) {
        // Do not use PlatformCtrl's default absolute-angle reset. The current
        // firmware interprets the A byte as a signed speed command.
        if (!platform.init(config.port, 115200, false)) {
            std::cerr << "[Init] Platform initialization failed. Use --port or --no-platform.\n";
            return 1;
        }
        platform.stopPan(kTiltPwm);
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        if (config.verifyPlatformUsart && !verifyPlatformUsart(platform)) {
            platform.close();
            return 1;
        }
        platformPtr = &platform;
    }

    const bool useDlp = config.mode == CaptureMode::Trigger || config.projectInFreeRun;
    bool dlpReady = false;
    if (useDlp) {
        dlpReady = initializeDlp();
        if (!dlpReady) {
            if (platformPtr) platform.close();
            return 1;
        }
    }

    CameraParams cameraParams;
    cameraParams.exposureTimeUs = kExposureUs;
    cameraParams.gain = kGain;
    cameraParams.width = kCaptureWidth;
    cameraParams.height = kCaptureHeight;
    cameraParams.imagesPerBatch = static_cast<size_t>(config.framesPerGroup);
    cameraParams.triggerSource = TRIGGER_LINE3;
    cameraParams.imageNameFn = imageName;

    BaslerCamera camera;
    if (!camera.init(cameraParams)) {
        if (dlpReady) releaseDlp();
        if (platformPtr) platform.close();
        return 1;
    }

    bool allGroupsSucceeded = true;
    for (int group = 1; group <= config.groupCount; ++group) {
        const std::string folder = groupPath(config, group);
        if (!ensureDirectory(folder)) {
            std::cerr << "[Group " << group << "] Cannot create " << folder << std::endl;
            allGroupsSucceeded = false;
            break;
        }

        std::cout << "\n===== group " << group << " / " << config.groupCount
                  << " | move count before capture=" << (group - 1)
                  << " =====" << std::endl;

        // Capture the current position first. Move only between two captures.
        if (group > 1 && !rotateOneFixedStep(platformPtr, config, group)) {
            std::cerr << "[Group " << group << "] platform step failed.\n";
            allGroupsSucceeded = false;
            break;
        }

        bool captured = false;
        if (config.mode == CaptureMode::Trigger) {
            EnableTriggerOut2();
            if (!camera.enableTriggerMode(TRIGGER_LINE3)) {
                std::cerr << "[Group " << group << "] failed to enable Line3 trigger.\n";
                DisableTriggerOut2();
            } else {
                StartPatternSequence();
                PatternAlignInfo align;
                captured = camera.captureBatch(folder,
                                               static_cast<size_t>(config.framesPerGroup),
                                               &align);
                std::cout << "[Group " << group << "] alignment: "
                          << (align.dropped ? "possible-misalignment" : "aligned")
                          << ", first=" << align.meanFirst
                          << ", second=" << align.meanSecond << std::endl;
                camera.stopTriggerMode();
                DisableTriggerOut2();
            }
        } else {
            if (dlpReady) {
                PreparePatternProjection();
                StartPatternSequence();
            }
            captured = camera.captureFreeRunBatch(
                folder, static_cast<size_t>(config.framesPerGroup),
                kFreeFrameStartIndex);
        }

        if (!captured) {
            std::cerr << "[Group " << group << "] image capture failed.\n";
            allGroupsSucceeded = false;
        }
    }

    camera.stopTriggerMode();
    camera.stop();
    if (dlpReady) releaseDlp();
    if (platformPtr) platform.close();

    std::cout << "\n[Done] rotary scan "
              << (allGroupsSucceeded ? "finished" : "finished with errors")
              << std::endl;
    return allGroupsSucceeded ? 0 : 1;
}
