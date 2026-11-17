#include <camera.h>
#include "../capture_completion.h"
#include "../capture_retry.h"
#include <dlp_control.h>
#include <cypress_i2c.h>
#include <platform.h>

#include <cerrno>
#include <cstdlib>
#include <iomanip>
#include <fstream>
#include <filesystem>
#include <iostream>
#include <memory>
#include <sstream>
#include <string>
#include <thread>
#include <chrono>
#include <cmath>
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
constexpr float kLedMa = 305.0f;            // Hardware minimum effective LED current.

/** @brief 相机采集宽度/高度，单位为像素*/
constexpr int kCaptureWidth = 4096;
constexpr int kCaptureHeight = 3000;

/**
 * @brief 当前 DLP 图案表一轮输出的图像数。
 * @details 当前顺序为 black、white、6 位格雷码、6 位互补格雷码和 4 步相移。
 *          外触发模式必须保持该数量，否则会造成图案与图像错位。
 */
constexpr int kExternalPatternFrames = 18;
constexpr int kDemoPatternWaitMs = 2500;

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

/** @brief 八个方位、每个方位三个俯仰角，共 24 组。 */
constexpr int kDefaultGroupCount = 24;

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
// Current acquisition trial: seven forward moves cover eight positions.
// 不要把它们当作闭环角度反馈；每次采集都会记录实际发送的值，便于回滚。
constexpr int kPanSpeed = 75;
constexpr int kWaitMs = 400;
// Return uses one long reverse command followed by one forward correction.
constexpr int kReturnPanSpeed = -100;
constexpr int kReturnWaitMs = 3000;
constexpr int kReturnForwardPanSpeed = 50;
constexpr int kReturnForwardWaitMs = 240;
// Eight azimuth positions require seven forward moves during acquisition.
constexpr int kReturnStepCount = 1;
constexpr int kReturnStepIntervalMs = 30;
constexpr int kReturnForwardDelayMs = 100;
// The controller reports the actual horizontal arm position as 90 degrees.
// With this installation, increasing B from 90 moves toward the depression
// direction: -15 deg = 75, +15 deg = 105.
constexpr int kTiltHomeMechanicalDeg = 90;
constexpr int kTiltSettleMs = 800;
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
#ifdef _WIN32
const char* const kDefaultPlatformPort = "COM3";
#else
const char* const kDefaultPlatformPort = "/dev/ttyUSB1";
#endif

struct ScanConfig {
    std::string patternSet = "legacy18"; // legacy18、t16-gc4、t16-gc5
    std::string frameOrder = "grouped"; // T16五位码按5正码、5反码、4相移；append兼容旧烧录顺序
    /** @brief 当前采集模式。 */
    CaptureMode mode = kDefaultMode;
    /** @brief 每组图像数量；自由运行可自定义，外触发由pattern-set确定。 */
    int framesPerGroup =
        (kDefaultMode == CaptureMode::Trigger) ? kExternalPatternFrames
                                               : kDefaultFreeRunFrames;
    /** @brief 总采集组数；新蛇形流程固定为 24 组。 */
    int groupCount = kDefaultGroupCount;
    /** @brief PAN 有符号速度；负值会反向旋转。 */
    int panSpeed = kPanSpeed;
    double exposureUs = kExposureUs;
    float ledMa = kLedMa;
    TriggerSource triggerSource = TRIGGER_LINE3;
    /** @brief 每个 PAN 步进的开环运行时间。 */
    int panWaitMs = kWaitMs;
    int returnPanSpeed = kReturnPanSpeed;
    int returnPanWaitMs = kReturnWaitMs;
    int returnForwardPanSpeed = kReturnForwardPanSpeed;
    int returnForwardPanWaitMs = kReturnForwardWaitMs;
    /** @brief 扫描完成后反向回退的步数。 */
    int returnStepCount = kReturnStepCount;
    /** @brief 平台运动后的稳定等待时间，单位为毫秒。 */
    int settleMs = kDefaultSettleMs;
    int tiltOffsetDeg = 15;
    /** @brief 平台控制器使用的串口号。 */
    std::string port = kDefaultPlatformPort;
    /** @brief 所有旋转组的输出根目录。 */
    std::string outputRoot = std::string(IMAGE_SAVED_PATH) + "/rotary_scan";
    std::string cancelFile;
    /** @brief 自由运行模式下是否启动投影序列。 */
    bool projectInFreeRun = kDefaultProjectInFreeRun;
    /** @brief 是否启用旋转平台控制。 */
    bool usePlatform = kDefaultUsePlatform;
    /** @brief 是否要求启动前收到平台 USART 反馈。 */
    bool verifyPlatformUsart = kDefaultVerifyPlatformUsart;
    /** @brief 只打印并校验 24 组动作计划，不连接相机或平台。 */
    bool dryRun = false;
    /** @brief 只连接 DLP 和平台，逐组投影但不连接相机或保存图像。 */
    bool demo = false;
};

struct CapturePose {
    int position = 0;
    int mechanicalTiltDeg = kTiltHomeMechanicalDeg;
};

int tiltPwmForMechanicalDeg(int mechanicalDeg)
{
    // 仅用于日志：B 字节直接发送角度，记录固件 PWM 的整数部分。
    return 250 + mechanicalDeg * 1000 / 180;
}

CapturePose poseForGroup(int group, int tiltOffsetDeg)
{
    const int position = (group - 1) / 3;
    const int inPosition = (group - 1) % 3;
    // 第一个方位从水平起拍；后续方位第一组保持前一方位的最后俯仰角。
    if (position == 0) {
        const int firstOffsets[3] = {0, tiltOffsetDeg, -tiltOffsetDeg};
        return {position, kTiltHomeMechanicalDeg + firstOffsets[inPosition]};
    }
    const int direction[2][3] = {{1, 0, -1}, {-1, 0, 1}};
    return {position, kTiltHomeMechanicalDeg + direction[position % 2][inPosition] * tiltOffsetDeg};
}

const std::vector<std::string> kPatternNames = {
    "black.bmp", "white.bmp",
    "GC1.bmp", "GC2.bmp", "GC3.bmp", "GC4.bmp", "GC5.bmp", "GC6.bmp",
    "GC1_inv.bmp", "GC2_inv.bmp", "GC3_inv.bmp", "GC4_inv.bmp",
    "GC5_inv.bmp", "GC6_inv.bmp", "PS1.bmp", "PS2.bmp", "PS3.bmp", "PS4.bmp"
};

std::vector<std::string> selectedPatternNames(const ScanConfig& config)
{
    if (config.patternSet == "legacy18") return kPatternNames;
    std::vector<std::string> names{"Black.bmp", "White.bmp"};
    for (int i=1;i<=4;++i) names.push_back("GC"+std::to_string(i)+".bmp");
    if (config.patternSet=="t16-gc5" && config.frameOrder=="grouped") names.push_back("GC5.bmp");
    for (int i=1;i<=4;++i) names.push_back("GC"+std::to_string(i)+"_inv.bmp");
    if (config.patternSet=="t16-gc5" && config.frameOrder=="grouped") names.push_back("GC5_inv.bmp");
    for (int i=1;i<=4;++i) names.push_back("PS"+std::to_string(i)+".bmp");
    if (config.patternSet == "t16-gc5" && config.frameOrder=="append") {
        names.push_back("GC5.bmp"); names.push_back("GC5_inv.bmp");
    }
    return names;
}

void publishT16Group(const std::filesystem::path& folder,const ScanConfig& config)
{
    const auto names=selectedPatternNames(config);
    const int bits=config.patternSet=="t16-gc5" ? 5 : 4;
    std::ofstream ready(folder/"capture.ready.tmp");
    ready << "pst16_cyclic_gc" << bits << "_capture_v1\n";
    for (const auto& name:names) {
        const auto file=folder/name;
        if (!std::filesystem::is_regular_file(file) || std::filesystem::file_size(file)==0)
            throw std::runtime_error("Incomplete T16 capture: "+file.string());
        ready << name << ' ' << std::filesystem::file_size(file) << '\n';
    }
    std::ofstream info(folder/"capture_info.txt");
    info << "format=pst16_cyclic_gc" << bits << "\nframes=" << names.size()
         << "\nperiod=16\ngray_bits=" << bits << "\nexposure_us=" << config.exposureUs
         << "\nframe_order=" << config.frameOrder
         << "\nled_ma=" << config.ledMa << '\n';
    info.close(); ready.close();
    if (!info || !ready) throw std::runtime_error("Cannot publish T16 capture metadata.");
    std::filesystem::rename(folder/"capture.ready.tmp",folder/"capture.ready");
}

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

bool parseFiniteDouble(const std::string& text, double& value)
{
    if (text.empty()) return false;
    char* end = nullptr;
    const double parsed = std::strtod(text.c_str(), &end);
    if (end != text.c_str() + text.size() || !std::isfinite(parsed)) return false;
    value = parsed;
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
        << "  --pattern-set NAME        legacy18 (default), t16-gc4 (14), t16-gc5 (16)\n"
        << "  --frame-order NAME        grouped (default) or append for T16 16 frames\n"
         << "  --frames N                Images per group (trigger: selected 18/14/16 patterns)\n"
        << "  --groups N                Number of groups (new sweep requires 24)\n"
        << "  --pan-speed S             Signed PAN speed (-127..127, default 75)\n"
        << "  --pan-ms MS               PAN run time per step (default 400)\n"
        << "  --exposure-us US          Camera exposure in [1,1000000] microseconds\n"
        << "  --trigger-source LINE     Camera hardware trigger source: line1|line3|line4\n"
        << "  --led-ma MA               RGB LED current in [305,2500] mA per channel\n"
        << "  --return-steps N          Reverse commands then one forward correction (default 1)\n"
         << "  --settle-ms MS            Wait after each fixed step (default 1500)\n"
        << "  --port DEVICE             Platform serial port (default " << kDefaultPlatformPort << ")\n"
        << "  --tilt-offset DEG         Arm angle offset from horizontal (default 15)\n"
        << "  --output PATH             Root output directory\n"
        << "  --cancel-file FILE        Stop after the current group and release hardware\n"
        << "  --dry-run                 Print the 24-group motion plan only\n"
        << "  --demo                    Project one pattern cycle per pose without opening the camera\n"
        << "  --project-in-free-run     Play DLP while free-running (not synchronized)\n"
        << "  --no-platform             Do not move the rotary platform\n"
        << "  --help                    Show this help\n\n"
        << "Examples:\n"
        << "  rotary_scan --mode trigger --frames 18\n"
        << "  rotary_scan --mode free --frames 1\n";
}

bool parseArgs(int argc, char* argv[], ScanConfig& config)
{
    bool framesSpecified = false;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--help" || arg == "-h") {
            printHelp();
            return false;
        }

        std::string value;
        int parsed = 0;
        if (parseOptionValue(argc, argv, i, "--frame-order", value)) {
            if (value!="grouped" && value!="append") { std::cerr << "[Args] invalid --frame-order.\n"; return false; }
            config.frameOrder=value;
        } else if (parseOptionValue(argc, argv, i, "--pattern-set", value)) {
            if (value!="legacy18" && value!="t16-gc4" && value!="t16-gc5") {
                std::cerr << "[Args] invalid --pattern-set.\n"; return false;
            }
            config.patternSet=value;
        } else if (parseOptionValue(argc, argv, i, "--mode", value)) {
            if (value == "trigger") config.mode = CaptureMode::Trigger;
            else if (value == "free") config.mode = CaptureMode::FreeRun;
            else { std::cerr << "[Args] --mode must be trigger or free.\n"; return false; }
        } else if (parseOptionValue(argc, argv, i, "--frames", value)) {
            if (!parseInt(value.c_str(), parsed)) { std::cerr << "[Args] invalid --frames.\n"; return false; }
            config.framesPerGroup = parsed;
            framesSpecified = true;
        } else if (parseOptionValue(argc, argv, i, "--groups", value)) {
            if (!parseInt(value.c_str(), parsed)) { std::cerr << "[Args] invalid --groups.\n"; return false; }
            config.groupCount = parsed;
        } else if (parseOptionValue(argc, argv, i, "--pan-speed", value)) {
            if (!parseInt(value.c_str(), parsed)) { std::cerr << "[Args] invalid --pan-speed.\n"; return false; }
            config.panSpeed = parsed;
        } else if (parseOptionValue(argc, argv, i, "--pan-ms", value)) {
            if (!parseInt(value.c_str(), parsed)) { std::cerr << "[Args] invalid --pan-ms.\n"; return false; }
            config.panWaitMs = parsed;
        } else if (parseOptionValue(argc, argv, i, "--exposure-us", value)) {
            if (!parseFiniteDouble(value, config.exposureUs) ||
                config.exposureUs < 1.0 || config.exposureUs > 1000000.0) {
                std::cerr << "[Args] --exposure-us must be finite and in [1,1000000].\n";
                return false;
            }
        } else if (parseOptionValue(argc, argv, i, "--trigger-source", value)) {
            if (value == "line1") config.triggerSource = TRIGGER_LINE1;
            else if (value == "line3") config.triggerSource = TRIGGER_LINE3;
            else if (value == "line4") config.triggerSource = TRIGGER_LINE4;
            else { std::cerr << "[Args] --trigger-source must be line1, line3, or line4.\n"; return false; }
        } else if (parseOptionValue(argc, argv, i, "--led-ma", value)) {
            double current = 0.0;
            if (!parseFiniteDouble(value, current) || current < 305.0 || current > 2500.0) {
                std::cerr << "[Args] --led-ma must be finite and in [305,2500].\n";
                return false;
            }
            config.ledMa = static_cast<float>(current);
        } else if (parseOptionValue(argc, argv, i, "--return-steps", value)) {
            if (!parseInt(value.c_str(), parsed)) { std::cerr << "[Args] invalid --return-steps.\n"; return false; }
            config.returnStepCount = parsed;
        } else if (parseOptionValue(argc, argv, i, "--settle-ms", value)) {
            if (!parseInt(value.c_str(), parsed)) { std::cerr << "[Args] invalid --settle-ms.\n"; return false; }
            config.settleMs = parsed;
        } else if (parseOptionValue(argc, argv, i, "--tilt-offset", value)) {
            if (!parseInt(value.c_str(), parsed)) { std::cerr << "[Args] invalid --tilt-offset.\n"; return false; }
            config.tiltOffsetDeg = parsed;
        } else if (parseOptionValue(argc, argv, i, "--cancel-file", config.cancelFile)) {
        } else if (parseOptionValue(argc, argv, i, "--port", config.port)) {
        } else if (parseOptionValue(argc, argv, i, "--output", config.outputRoot)) {
        } else if (arg == "--project-in-free-run") {
            config.projectInFreeRun = true;
        } else if (arg == "--no-platform") {
            config.usePlatform = false;
        } else if (arg == "--dry-run") {
            config.dryRun = true;
        } else if (arg == "--demo") {
            config.demo = true;
        } else {
            std::cerr << "[Args] Unknown option: " << arg << "\n";
            return false;
        }
    }

    const int triggerFrames=static_cast<int>(selectedPatternNames(config).size());
    if (!framesSpecified) config.framesPerGroup = config.mode == CaptureMode::Trigger
        ? triggerFrames : kDefaultFreeRunFrames;
    if (config.patternSet!="legacy18" && config.mode!=CaptureMode::Trigger) {
        std::cerr << "[Args] T16 pattern sets require trigger mode.\n"; return false;
    }
    if (config.groupCount != 24) {
        std::cerr << "[Args] the multi-tilt sweep requires exactly 24 groups.\n";
        return false;
    }
    if (config.framesPerGroup <= 0 || config.settleMs < 0 ||
        config.tiltOffsetDeg < 0 || config.tiltOffsetDeg > 35 ||
        config.panWaitMs <= 0 || config.returnPanWaitMs <= 0 ||
        config.returnStepCount < 0 || config.returnStepCount > 1 ||
        config.panSpeed < PAN_SPEED_MIN || config.panSpeed > PAN_SPEED_MAX ||
        config.panSpeed == PAN_STOP_SPEED ||
        config.returnPanSpeed < PAN_SPEED_MIN || config.returnPanSpeed > PAN_SPEED_MAX ||
        config.returnPanSpeed == PAN_STOP_SPEED) {
        std::cerr << "[Args] invalid frames, settle, pan speed/time, or return steps.\n";
        return false;
    }
    if (config.mode == CaptureMode::Trigger && config.framesPerGroup != triggerFrames) {
        std::cerr << "[Args] frame count differs from the selected DLP pattern set.\n";
        return false;
    }
    for (const int mechanicalDeg : {kTiltHomeMechanicalDeg - config.tiltOffsetDeg,
                                    kTiltHomeMechanicalDeg,
                                    kTiltHomeMechanicalDeg + config.tiltOffsetDeg}) {
        if (!isValidAngle(mechanicalDeg, TILT_MIN, TILT_MAX)) {
            std::cerr << "[Args] tilt angle is outside firmware limits.\n";
            return false;
        }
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

bool initializeDlp(float ledMa)
{
    InitConnectionAndCommandLayer();
    if (!CYPRESS_I2C_RequestI2CBusAccess()) {
        std::cerr << "[DLP] Failed to acquire I2C bus.\n";
        return false;
    }
    SetLedCurrentMilliAmps(ledMa, ledMa, ledMa);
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

bool writeSchedule(const ScanConfig& config)
{
    std::ofstream out(config.outputRoot + "/capture_schedule.csv", std::ios::trunc);
    if (!out) return false;
    out << "group,position,tilt_nominal_deg,"
           "tilt_command_byte,tilt_pwm_firmware,pan_steps_before_capture,"
           "pan_speed,pan_duration_ms,platform_enabled,notes,pause_after_ms\n";
    for (int group = 1; group <= config.groupCount; ++group) {
        const CapturePose pose = poseForGroup(group, config.tiltOffsetDeg);
        const int steps = group > 1 && pose.position != poseForGroup(group - 1, config.tiltOffsetDeg).position ? 1 : 0;
        const int pwm = tiltPwmForMechanicalDeg(pose.mechanicalTiltDeg);
        const int command = pose.mechanicalTiltDeg;
        out << group << ',' << pose.position << ',' << pose.mechanicalTiltDeg << ','
            << command << ',' << pwm << ','
            << steps << ',' << config.panSpeed << ',' << config.panWaitMs << ','
            << config.usePlatform << ",planned_capture,0\n";
    }
    if (config.returnStepCount > 0) {
        out << "pre_return_forward,-1," << kTiltHomeMechanicalDeg << ','
            << kTiltHomeMechanicalDeg << ',' << tiltPwmForMechanicalDeg(kTiltHomeMechanicalDeg)
            << ",1," << config.panSpeed << ',' << config.panWaitMs << ','
            << config.usePlatform << ",planned_full_turn_completion,0\n";
        for (int step = 1; step <= config.returnStepCount; ++step) {
            out << "return_" << step << ",-1," << kTiltHomeMechanicalDeg << ','
                << kTiltHomeMechanicalDeg << ',' << tiltPwmForMechanicalDeg(kTiltHomeMechanicalDeg)
                << ",1," << config.returnPanSpeed << ',' << config.returnPanWaitMs << ','
                << config.usePlatform << ",planned_reverse_return,"
                << (step < config.returnStepCount ? kReturnStepIntervalMs : kReturnForwardDelayMs)
                << '\n';
        }
        out << "return_forward,-1," << kTiltHomeMechanicalDeg << ','
            << kTiltHomeMechanicalDeg << ',' << tiltPwmForMechanicalDeg(kTiltHomeMechanicalDeg)
            << ",1," << config.returnForwardPanSpeed << ',' << config.returnForwardPanWaitMs << ','
            << config.usePlatform << ",planned_forward_correction,0\n";
    }
    out.flush();
    return out.good();
}

bool writeParameterRecord(const ScanConfig& config)
{
    std::ofstream out(config.outputRoot + "/capture_parameters.txt", std::ios::trunc);
    if (!out) return false;
    out << "scan_layout=8 azimuth positions x 3 tilt views = 24 groups\n"
        << "pattern_set=" << config.patternSet << "\nframes_per_group=" << config.framesPerGroup << '\n'
        << "frame_order=" << config.frameOrder << '\n'
        << "tilt_sequence=90,105,75;75,90,105;105,90,75;"
           "75,90,105;105,90,75;75,90,105;105,90,75;75,90,105\n"
        << "current_pan_speed=" << config.panSpeed << "\n"
        << "current_pan_duration_ms=" << config.panWaitMs << "\n"
        << "current_forward_transitions=7\n"
        << "pre_return_forward_steps=" << (config.returnStepCount > 0 ? 1 : 0) << "\n"
        << "pre_return_forward_pan_speed=" << config.panSpeed << "\n"
        << "pre_return_forward_pan_duration_ms=" << config.panWaitMs << "\n"
        << "return_pan_speed=" << config.returnPanSpeed << "\n"
        << "return_pan_duration_ms=" << config.returnPanWaitMs << "\n"
        << "return_steps=" << config.returnStepCount << "\n"
        << "return_step_interval_ms=" << kReturnStepIntervalMs << "\n"
        << "return_forward_delay_ms=" << kReturnForwardDelayMs << "\n"
        << "return_forward_steps=" << (config.returnStepCount > 0 ? 1 : 0) << "\n"
        << "return_forward_pan_speed=" << config.returnForwardPanSpeed << "\n"
        << "return_forward_pan_duration_ms=" << config.returnForwardPanWaitMs << "\n"
        << "demo_mode=" << (config.demo ? 1 : 0) << "\n"
        << "demo_pattern_wait_ms=" << kDemoPatternWaitMs << "\n"
        << "previous_20_group_pan_speed=50\n"
        << "previous_20_group_pan_duration_ms=250\n"
        << "previous_20_group_parameter_source=tracked 20-group source, not a new measurement\n"
        << "legacy_home_pwm=750 (corresponds to the current 90-degree horizontal position)\n"
        << "new_tilt_commands=75,90,105 (B byte, degrees)\n"
        << "note=PAN is open-loop; values are commands, not measured angles.\n";
    return out.good();
}

void moveTilt(PlatformCtrl* platform, int mechanicalDeg)
{
    if (!platform) return;
    const int pwm = tiltPwmForMechanicalDeg(mechanicalDeg);
    std::cout << "[Platform] tilt mechanical=" << mechanicalDeg
              << " deg, PWM=" << pwm << std::endl;
    platform->setPanSpeed(PAN_STOP_SPEED, static_cast<uint8_t>(mechanicalDeg));
    std::this_thread::sleep_for(std::chrono::milliseconds(kTiltSettleMs));
}

// Declared after the controller so an exception also sends stop/home before
// closing the serial port. These are commands, not measured position feedback.
struct PlatformHomeGuard {
    PlatformCtrl& platform;
    explicit PlatformHomeGuard(PlatformCtrl& controller) : platform(controller) {}
    ~PlatformHomeGuard()
    {
        if (!platform.isConnected()) return;
        for (int i = 0; i < kStopFrameCount; ++i) {
            platform.setPanSpeed(PAN_STOP_SPEED,
                                 static_cast<uint8_t>(kTiltHomeMechanicalDeg));
            std::this_thread::sleep_for(std::chrono::milliseconds(kStopFrameIntervalMs));
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(kTiltSettleMs));
    }
};

bool validateSchedule(int tiltOffsetDeg)
{
    // Independent expected itinerary from the requested acquisition sequence.
    static constexpr int expectedOffsetSign[] = {
        0, 1, -1, -1, 0, 1, 1, 0, -1,
        -1, 0, 1, 1, 0, -1, -1, 0, 1,
        1, 0, -1, -1, 0, 1
    };
    if (tiltOffsetDeg < 0 || tiltOffsetDeg > 35) return false;
    int panSteps = 0;
    for (int group = 1; group <= kDefaultGroupCount; ++group) {
        const CapturePose pose = poseForGroup(group, tiltOffsetDeg);
        if (pose.mechanicalTiltDeg != kTiltHomeMechanicalDeg +
                                      expectedOffsetSign[group - 1] * tiltOffsetDeg ||
            pose.position != (group - 1) / 3) return false;
        if (!isValidAngle(pose.mechanicalTiltDeg, TILT_MIN, TILT_MAX)) return false;
        if (group > 1 && pose.position != poseForGroup(group - 1, tiltOffsetDeg).position) {
            ++panSteps;
            if (pose.mechanicalTiltDeg != poseForGroup(group - 1, tiltOffsetDeg).mechanicalTiltDeg)
                return false;
        }
    }
    return panSteps == 7 && tiltPwmForMechanicalDeg(90) == 750;
}

bool rotateOneFixedStep(PlatformCtrl* platform, const ScanConfig& config,
                        int tiltAngle, int stepIndex, int speed, int durationMs,
                        bool fastReturn = false)
{
    if (!platform) return true;

    std::cout << "[Platform] PAN step " << stepIndex
              << ": speed=" << speed
              << " for " << durationMs << " ms, hold tilt angle=" << tiltAngle
              << std::endl;

    platform->setPanSpeed(speed, static_cast<uint8_t>(tiltAngle));
    std::this_thread::sleep_for(std::chrono::milliseconds(durationMs));

    // Repeat the stop frame so the final command is not lost in the UART buffer.
    for (int i = 0; i < kStopFrameCount; ++i) {
        platform->setPanSpeed(PAN_STOP_SPEED, static_cast<uint8_t>(tiltAngle));
        // Return timing is managed by its caller: send stop frames without
        // the capture path's 6 x 50 ms wait or its stabilization delay.
        if (!fastReturn) {
            std::this_thread::sleep_for(
                std::chrono::milliseconds(kStopFrameIntervalMs));
        }
    }

    if (!fastReturn && config.settleMs > 0) {
        std::this_thread::sleep_for(
            std::chrono::milliseconds(config.settleMs));
    }
    return true;
}

bool verifyPlatformUsart(PlatformCtrl& platform)
{
    // 主程序已发送一次停止/水平帧，这里读取 USART 格式反馈（非角度传感器）。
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

int main(int argc, char* argv[]) try
{
    ScanConfig config;
    if (!parseArgs(argc, argv, config)) {
        return (argc > 1 && (std::string(argv[1]) == "--help" ||
                             std::string(argv[1]) == "-h")) ? 0 : 1;
    }
    if (!validateSchedule(config.tiltOffsetDeg)) {
        std::cerr << "[Schedule] Invalid capture itinerary; no hardware was opened.\n";
        return 1;
    }

    std::cout << "[Config] mode="
              << (config.mode == CaptureMode::Trigger ? "trigger" : "free")
              << ", groups=" << config.groupCount
              << ", pan moves between positions=7"
              << ", frames/group=" << config.framesPerGroup
              << ", exposure=" << config.exposureUs << " us, trigger source=" << static_cast<int>(config.triggerSource)
              << ", LED=" << config.ledMa << " mA, pan speed=" << config.panSpeed
              << ", move time=" << config.panWaitMs << " ms"
              << ", tilt sweep=" << kTiltHomeMechanicalDeg - config.tiltOffsetDeg << '/'
              << kTiltHomeMechanicalDeg << '/' << kTiltHomeMechanicalDeg + config.tiltOffsetDeg
              << " mechanical deg"
              << ", camera=" << (config.demo ? "disabled (demo)" : "enabled")
              << ", output=" << config.outputRoot << std::endl;
    if (config.mode == CaptureMode::FreeRun && config.projectInFreeRun) {
        std::cerr << "[Config] WARNING: free-run projection is not synchronized to DLP patterns; "
                     "these frames are for acquisition/testing, not phase decoding.\n";
    }

    std::cout << "[Schedule] 24 captures, 8 positions, 7 PAN transitions verified.\n";
    for (int group = 1; group <= config.groupCount; ++group) {
        const CapturePose pose = poseForGroup(group, config.tiltOffsetDeg);
        std::cout << "[Schedule] group " << std::setw(2) << group
                  << ": position=" << pose.position
                  << ", tilt=" << pose.mechanicalTiltDeg << " deg"
                  << " (PWM " << tiltPwmForMechanicalDeg(pose.mechanicalTiltDeg) << ")\n";
    }
    std::cout << "[Schedule] After capture: tilt=90 deg, reverse commands="
              << config.returnStepCount << ", speed=" << config.returnPanSpeed
              << ", duration=" << config.returnPanWaitMs << " ms/step"
              << ", interval=" << kReturnStepIntervalMs << " ms\n";
    if (config.returnStepCount > 0) {
        std::cout << "[Schedule] Before reverse: hold tilt=90 deg, extra forward commands=1, speed="
                  << config.panSpeed << ", duration=" << config.panWaitMs << " ms\n";
        std::cout << "[Schedule] After reverse: wait=" << kReturnForwardDelayMs
                  << " ms, forward commands=1, speed=" << config.returnForwardPanSpeed
                  << ", duration=" << config.returnForwardPanWaitMs << " ms\n";
    }
    if (config.patternSet!="legacy18") {
        const auto names=selectedPatternNames(config);
        for (size_t i=0;i<names.size();++i) std::cout << "[Pattern] " << i+1 << ' ' << names[i] << '\n';
    }
    if (config.dryRun) return 0;

    // Do not mix this 24-view layout with an earlier acquisition.
    for (const auto& entry : std::filesystem::directory_iterator(
             std::filesystem::exists(config.outputRoot) ? config.outputRoot :
             std::filesystem::current_path().string())) {
        if (std::filesystem::exists(config.outputRoot) &&
            entry.path().filename().string().compare(0, 6, "group_") == 0) {
            std::cerr << "[Init] Existing group output: " << entry.path()
                      << ". Choose a new --output directory.\n";
            return 1;
        }
    }
    if (!ensureDirectory(config.outputRoot) || !writeSchedule(config) ||
        !writeParameterRecord(config)) {
        std::cerr << "[Init] Cannot create output directory or capture schedule.\n";
        return 1;
    }
    std::ofstream runLog(config.outputRoot + "/capture_events.csv");
    if (!runLog) { std::cerr << "[Init] Cannot write capture log.\n"; return 1; }
    runLog << "event,group,position,tilt_nominal_deg,pan_speed,pan_ms,platform_enabled,status\n";
    runLog << "run_start,0,0,90," << config.panSpeed << ',' << config.panWaitMs
           << ',' << config.usePlatform << ",started\n" << std::flush;

    PlatformCtrl platform;
    PlatformHomeGuard homeGuard(platform);
    PlatformCtrl* platformPtr = nullptr;
    if (config.usePlatform) {
        // Do not use PlatformCtrl's default absolute-angle reset. The current
        // firmware interprets the A byte as a signed speed command.
        if (!platform.init(config.port, 115200, false)) {
            std::cerr << "[Init] Platform initialization failed. Use --port or --no-platform.\n";
            return 1;
        }
        platform.setPanSpeed(PAN_STOP_SPEED,
                             static_cast<uint8_t>(kTiltHomeMechanicalDeg));
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        if (config.verifyPlatformUsart && !verifyPlatformUsart(platform)) {
            platform.close();
            return 1;
        }
        platformPtr = &platform;
    }

    const bool useDlp = config.demo ||
        config.mode == CaptureMode::Trigger || config.projectInFreeRun;
    bool dlpReady = false;
    if (useDlp) {
        dlpReady = initializeDlp(config.ledMa);
        if (!dlpReady) {
            return 1;
        }
    }

    std::unique_ptr<BaslerCamera> camera;
    bool cameraReady = false;
    CameraParams cameraParams;
    const auto cancelled = [&]() {
        return !config.cancelFile.empty() && std::filesystem::exists(config.cancelFile);
    };
    cameraParams.cancelRequested = cancelled;
    if (!config.demo) {
        camera = std::make_unique<BaslerCamera>();
        cameraParams.exposureTimeUs = config.exposureUs;
        cameraParams.gain = kGain;
        cameraParams.width = kCaptureWidth;
        cameraParams.height = kCaptureHeight;
        cameraParams.imagesPerBatch = static_cast<size_t>(config.framesPerGroup);
        cameraParams.triggerSource = config.triggerSource;
        if (config.patternSet=="legacy18") cameraParams.imageNameFn = imageName;
        else {
            const auto names=selectedPatternNames(config);
            cameraParams.imageNameFn = [names](int index) { return names.at(static_cast<size_t>(index)); };
        }

        cameraReady = camera->init(cameraParams);
        if (!cameraReady) {
            if (dlpReady) releaseDlp();
            return 1;
        }
    } else {
        std::cout << "[Demo] Camera disabled; only DLP projection and platform motion are active.\n";
    }

    bool allGroupsSucceeded = true;
    bool stopRequested = false;
    int capturedGroups = 0, skippedGroups = 0;
    for (int group = 1; group <= config.groupCount; ++group) {
        if (!config.cancelFile.empty() && std::filesystem::exists(config.cancelFile)) {
            std::cout << "[Capture] stop requested before group " << group
                      << "; releasing hardware safely.\n";
            allGroupsSucceeded = false;
            stopRequested = true;
            break;
        }
        const std::string folder = groupPath(config, group);
        if (!config.demo && !ensureDirectory(folder)) {
            std::cerr << "[Group " << group << "] Cannot create " << folder << std::endl;
            allGroupsSucceeded = false;
            break;
        }
        if (!config.demo) capture_completion::beginCapture(folder);

        std::cout << "\n===== group " << group << " / " << config.groupCount
                  << " | position=" << poseForGroup(group, config.tiltOffsetDeg).position
                  << " =====" << std::endl;

        const CapturePose pose = poseForGroup(group, config.tiltOffsetDeg);
        runLog << "capture_begin," << group << ',' << pose.position << ','
               << pose.mechanicalTiltDeg << ',' << config.panSpeed << ','
               << config.panWaitMs << ',' << config.usePlatform << ",attempted\n" << std::flush;
        if (!runLog) { allGroupsSucceeded = false; break; }
        if (group > 1) {
            const CapturePose previous = poseForGroup(group - 1, config.tiltOffsetDeg);
            if (pose.position != previous.position) {
                if (!rotateOneFixedStep(platformPtr, config,
                    previous.mechanicalTiltDeg, pose.position,
                    config.panSpeed, config.panWaitMs)) {
                    std::cerr << "[Group " << group << "] platform step failed.\n";
                    allGroupsSucceeded = false;
                    break;
                }
            }
        }
        if (group == 1 || pose.mechanicalTiltDeg != poseForGroup(group - 1, config.tiltOffsetDeg).mechanicalTiltDeg)
            moveTilt(platformPtr, pose.mechanicalTiltDeg);

        bool captured = false;
        bool skipped = false;
        if (config.demo) {
            // The DLP runs one complete pattern sequence at the current pose.
            // No camera is opened and no image directory is created in demo mode.
            PreparePatternProjection();
            StartPatternSequence();
            std::this_thread::sleep_for(std::chrono::milliseconds(kDemoPatternWaitMs));
            StopProjection();
            captured = true;
        } else if (config.mode == CaptureMode::Trigger) {
            try {
                const auto outcome = capture_retry::run(folder, selectedPatternNames(config), cancelled,
                    [&](const std::filesystem::path& staging, int attempt) {
                        if (attempt > 1) {
                            if (!ResetPatternSequence()) return capture_retry::Outcome::Retry;
                            if (attempt == 3) {
                                camera.reset();
                                camera=std::make_unique<BaslerCamera>();
                                if (!camera->init(cameraParams)) return capture_retry::Outcome::Retry;
                                PreparePatternProjection();
                            }
                        }
                        bool complete=false;
                        if (EnableTriggerOut2() && camera->enableTriggerMode(config.triggerSource)) {
                            PatternAlignInfo align;
                            if (StartPatternSequence())
                                complete=camera->captureBatch(staging.string(),
                                    static_cast<size_t>(config.framesPerGroup), &align);
                            std::cout << "[Group " << group << "] alignment: "
                                      << (align.dropped ? "possible-misalignment" : "aligned")
                                      << ", first=" << align.meanFirst << ", second=" << align.meanSecond << std::endl;
                        }
                        camera->stopTriggerMode();
                        DisableTriggerOut2();
                        if (cancelled()) return capture_retry::Outcome::Cancelled;
                        if (complete) return capture_retry::Outcome::Success;
                        return camera->lastCaptureReport().retryable ?
                            capture_retry::Outcome::Retry : capture_retry::Outcome::Abort;
                    },
                    [&](const std::filesystem::path& staging) {
                        if (config.patternSet=="legacy18") capture_completion::publish(staging);
                        else publishT16Group(staging,config);
                    });
                captured = outcome == capture_retry::Outcome::Success;
                if (outcome == capture_retry::Outcome::Cancelled) stopRequested = true;
                if (outcome == capture_retry::Outcome::Exhausted && !cancelled()) {
                    capture_completion::publishSkipped(folder, "Capture failed after 3 attempts");
                    skipped = true;
                    std::cout << "[GroupSkipped] " << group << '/' << config.groupCount
                              << "; continuing with the original next pose.\n";
                    StopProjection();
                    PreparePatternProjection();
                }
                if (captured) std::cout << "[Group " << group << "] published capture.ready\n";
            } catch (const std::exception& error) {
                std::cerr << "[Group " << group << "] capture recovery failed: " << error.what() << '\n';
                camera->stopTriggerMode();
                DisableTriggerOut2();
                captured = false;
                if (cancelled()) stopRequested = true;
                // Continue through the common cleanup, including releaseDlp().
            }
        } else {
            if (dlpReady) {
                PreparePatternProjection();
                StartPatternSequence();
            }
            captured = camera->captureFreeRunBatch(
                folder, static_cast<size_t>(config.framesPerGroup),
                kFreeFrameStartIndex);
        }

        runLog << "capture_end," << group << ',' << pose.position << ','
               << pose.mechanicalTiltDeg << ',' << config.panSpeed << ','
               << config.panWaitMs << ',' << config.usePlatform << ','
               << (skipped ? "skipped_after_retries" : captured ?
                   (config.demo ? "demo_projection_completed" : "images_saved") : "failed")
               << '\n' << std::flush;
        if ((!captured && !skipped) || !runLog) {
            std::cerr << "[Group " << group << "] image capture failed.\n";
            allGroupsSucceeded = false;
            break;
        }
        capturedGroups += captured;
        skippedGroups += skipped;
        if (!config.cancelFile.empty() && std::filesystem::exists(config.cancelFile)) {
            std::cout << "[Capture] stop requested; group " << group
                      << " completed, stopping before the next pose.\n";
            allGroupsSucceeded = false;
            stopRequested = true;
            break;
        }
    }

    if (!config.demo && capturedGroups == 0) allGroupsSucceeded = false;

    // Return to the horizontal arm angle, complete the missing eighth
    // forward azimuth step, then issue the measured reverse command and
    // shorter forward correction. PAN remains open-loop.
    if (allGroupsSucceeded && platformPtr) {
        const int homeAngle = kTiltHomeMechanicalDeg;
        moveTilt(platformPtr, homeAngle);
        if (config.returnStepCount > 0) {
            runLog << "pre_return_forward_begin,0,-1," << homeAngle << ','
                   << config.panSpeed << ',' << config.panWaitMs << ','
                   << config.usePlatform << ",attempted\n" << std::flush;
            if (!runLog || !rotateOneFixedStep(platformPtr, config, homeAngle,
                                               config.groupCount / 3,
                                               config.panSpeed, config.panWaitMs)) {
                allGroupsSucceeded = false;
            } else {
                runLog << "pre_return_forward_end,0,-1," << homeAngle << ','
                       << config.panSpeed << ',' << config.panWaitMs << ','
                       << config.usePlatform << ",command_completed\n" << std::flush;
                if (!runLog) allGroupsSucceeded = false;
            }
        }
        if (allGroupsSucceeded && config.returnStepCount > 0) {
            for (int step = 1; step <= config.returnStepCount; ++step) {
                runLog << "return_step_begin," << step << ",-1," << homeAngle << ','
                       << config.returnPanSpeed << ',' << config.returnPanWaitMs << ','
                       << config.usePlatform << ",attempted\n" << std::flush;
                if (!runLog) { allGroupsSucceeded = false; break; }
                if (!rotateOneFixedStep(platformPtr, config, homeAngle,
                                        step, config.returnPanSpeed,
                                        config.returnPanWaitMs, true)) {
                    allGroupsSucceeded = false;
                    break;
                }
                runLog << "return_step_end," << step << ",-1," << homeAngle << ','
                       << config.returnPanSpeed << ',' << config.returnPanWaitMs << ','
                       << config.usePlatform << ",command_completed\n" << std::flush;
                if (!runLog) { allGroupsSucceeded = false; break; }
                if (step < config.returnStepCount) {
                    std::this_thread::sleep_for(
                        std::chrono::milliseconds(kReturnStepIntervalMs));
                }
            }
        }
        if (allGroupsSucceeded && config.returnStepCount > 0) {
            std::this_thread::sleep_for(
                std::chrono::milliseconds(kReturnForwardDelayMs));
            runLog << "return_forward_begin,1,-1," << homeAngle << ','
                   << config.returnForwardPanSpeed << ',' << config.returnForwardPanWaitMs << ','
                   << config.usePlatform << ",attempted\n" << std::flush;
            if (!runLog || !rotateOneFixedStep(platformPtr, config, homeAngle,
                                               1, config.returnForwardPanSpeed,
                                               config.returnForwardPanWaitMs, true)) {
                allGroupsSucceeded = false;
            } else {
                runLog << "return_forward_end,1,-1," << homeAngle << ','
                       << config.returnForwardPanSpeed << ',' << config.returnForwardPanWaitMs << ','
                       << config.usePlatform << ",command_completed\n" << std::flush;
                if (!runLog) allGroupsSucceeded = false;
            }
        }
        moveTilt(platformPtr, kTiltHomeMechanicalDeg);
    }

    if (cameraReady) {
        camera->stopTriggerMode();
        camera->stop();
    }
    if (dlpReady) releaseDlp();
    runLog << "run_end,0,0,90," << config.panSpeed << ',' << config.panWaitMs
           << ',' << config.usePlatform << ','
           << (allGroupsSucceeded ? (skippedGroups ? "finished_with_skips" : "finished") : "failed") << '\n' << std::flush;
    if (!runLog) allGroupsSucceeded = false;

    std::cout << "\n[Done] rotary scan "
              << (allGroupsSucceeded ? "finished" : "finished with errors")
              << "; captured=" << capturedGroups << ", skipped=" << skippedGroups
              << std::endl;
    return stopRequested ? 130 : allGroupsSucceeded ? 0 : 1;
}
catch (const std::exception& error) {
    std::cerr << "[Fatal] " << error.what() << '\n';
    return 1;
}
