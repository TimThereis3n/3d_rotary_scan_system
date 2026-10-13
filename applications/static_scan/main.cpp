#include <camera.h>
#include <dlp_control.h>
#include <cypress_i2c.h>

#include <string>
#include <vector>
#include <iostream>
#include <cstdlib>
#include <cerrno>
#include <sys/stat.h>
#ifdef _WIN32
#include <direct.h>
#endif

// ============================================================================
// 参数
// ============================================================================
#define EXPOSURE_TIME_US   80000.0          // 相机曝光时间 (µs)
#define CAMERA_GAIN        0.0              // 相机增益 (dB)
#define LED_MA             600.0f          // LED 目标电流 (mA)
#define CAPTURE_WIDTH      4096             // 采集图像宽度
#define CAPTURE_HEIGHT     3000             // 采集图像高度
#define TRIGGER_SOURCE     TRIGGER_LINE3    // 相机触发源：3 号线（接投影仪 Trigger Out 2）
#define IMAGES_PER_BATCH   18               // 每组拍摄张数（black/white + GC1~6 + PS1~4 = 12）
// 首帧对齐由相机内部自适应完成（CameraParams::autoAlignPattern）：
// 图案 0 固定全黑、图案 1 固定全白，用前两帧"是否都为暗"判断开头是否多出过渡黑帧。
#define SKIP_FRAMES        0                // 手动强制丢弃开头帧数（1 = 使用;0 = 交给内部自适应）
#define GROUP_COUNT        1                // 拍摄组数（每组 = 投影一轮 + 采集一轮）
#define SAVE_ROOT          IMAGE_SAVED_PATH // 保存根目录，默认 image_saved
// ============================================================================

// ----------------------------------------------------------------------------
// 图案文件名（应用层约定）
//   驱动层 CAMERACtrl 只提供与图案无关的默认名 image_0000.bmp；
//   结构光图案的语义命名属于应用语义，因此定义在这里，并通过 CameraParams::imageNameFn 注入给驱动层。
//   注：自然光棋盘格照片（18.bmp）不参与投影触发，由 Pylon 软件手动拍摄，不在此处采集，故不列入本命名表。
// ----------------------------------------------------------------------------
static const std::vector<std::string> kPatternNames = {
    "black.bmp",                    // 全黑
    "white.bmp",                    //  全白

    // 格雷码（6 位）
    "GC1.bmp",                      // 
    "GC2.bmp",                      // 
    "GC3.bmp",                      // 
    "GC4.bmp",                      // 
    "GC5.bmp",                      // 
    "GC6.bmp",                      // 

    // 互补格雷码（6 位）
    "GC1_inv.bmp",                      // 
    "GC2_inv.bmp",                      // 
    "GC3_inv.bmp",                      // 
    "GC4_inv.bmp",                      // 
    "GC5_inv.bmp",                      // 
    "GC6_inv.bmp",                      // 

    // 相移条纹（4 步）
    "PS1.bmp",                      //
    "PS2.bmp",                      //
    "PS3.bmp",                      //
    "PS4.bmp",                      //
};

// 命名回调：返回空串时驱动层会自动回退到默认命名 image_XXXX.bmp
static std::string patternFileName(int index)
{
    if (index >= 0 && index < static_cast<int>(kPatternNames.size())) {
        return kPatternNames[index];
    }
    std::cerr << "[Naming] pattern index " << index << " out of range (0~"
              << kPatternNames.size() - 1
              << "), fallback to driver default name." << std::endl;
    return std::string();
}

// 创建目录
static bool ensureDir(const std::string& path)
{
#ifdef _WIN32
    if (_mkdir(path.c_str()) == 0) return true;
    return errno == EEXIST;
#else
    if (mkdir(path.c_str(), 0755) == 0) return true;
    return errno == EEXIST;
#endif
}

int runcapture(){
        // ---- 1. 初始化投影仪（I2C 通信）与相机 ----
    InitConnectionAndCommandLayer();
    if (!CYPRESS_I2C_RequestI2CBusAccess()) {
        std::cerr << "[Init] failed to connect I2C " << std::endl;
        return -1;
    }
    SetLedCurrentMilliAmps(LED_MA,LED_MA,LED_MA);//RGB

    // Read-only diagnostic after acquiring the controller bus.
    PrintDeviceInfo();

    CameraParams params;
    params.exposureTimeUs = EXPOSURE_TIME_US;
    params.gain = CAMERA_GAIN;
    params.width = CAPTURE_WIDTH;      // 采集宽度
    params.height = CAPTURE_HEIGHT;    // 采集高度
    params.imagesPerBatch = IMAGES_PER_BATCH;
    params.triggerSource = TRIGGER_SOURCE;
    params.skipFrames = SKIP_FRAMES;   // 0 = 使用相机内部自适应首帧对齐
    params.imageNameFn = patternFileName;  // (默认 image_XXXX.bmp)

    BaslerCamera camera;
    if (!camera.init(params)) {
        std::cerr << "[Init] Camera initialization failed." << std::endl;
        CYPRESS_I2C_RelinquishI2CBusAccess();
        return -1;
    }

    // ---- 2. 停止投影仪当前播放 ----
    // 必须先读：StopProjection 会清零 LED 电流。
    const auto ledBefore = ReadLedCurrent("Before StopProjection");
    if (!ledBefore.valid)
        std::cerr << "[LED] Readback unavailable; continue capture." << std::endl;
    StopProjection();

    // ---- 3. 加载图案顺序表，并提前切到内部图案模式（不启动序列）----
    // 关键：必须在相机 armed 之前完成 Splash -> InternalPattern 的模式切换。
    // 否则 splash 的 VSYNC 会在相机 armed 之后触发一次多余的过渡曝光，
    // 表现为多出一张黑帧、整批图案错位。
    LoadPatternOrderTableEntryfromFlash();
    PreparePatternProjection();
    const auto ledAfter = ReadLedCurrent("After PreparePatternProjection");
    PrintLedCurrentComparison(ledBefore, ledAfter);

    // ---- 4. 使能 Trigger Out 2（相机曝光同步） ----
    EnableTriggerOut2();

    // ---- 5. 相机进入触发模式，触发源设为 3 号线 ----
    if (!camera.enableTriggerMode(TRIGGER_SOURCE)) {
        std::cerr << "[Trigger] failed to enable camera trigger mode" << std::endl;
        camera.stop();
        DisableTriggerOut2();
        CYPRESS_I2C_RelinquishI2CBusAccess();
        return -1;
    }

    ensureDir(SAVE_ROOT);
    for (int group = 1; group <= GROUP_COUNT; ++group) {
        std::string saveFolder =
            std::string(SAVE_ROOT) + "/group_" + std::to_string(group);
        ensureDir(saveFolder);

        std::cout << "\n=====  group" << group << " / " << GROUP_COUNT
                  << "  =====" << std::endl;

        // 6. 启动图案序列（模式已就绪，无需再次切换，避免多余触发）
        StartPatternSequence();

        // 7. 相机采图（同时回传首帧对齐检测结果）
        PatternAlignInfo align;
        if (!camera.captureBatch(saveFolder, IMAGES_PER_BATCH, &align)) {
            std::cerr << "[Capture] group " << group << " capture failed!" << std::endl;
        }

        // Print this group's alignment check result (warning only; no auto-drop,
        // the actual saved count is authoritative).
        const char* modeStr = (align.mode == 2) ? "detect"
                            : (align.mode == 1) ? "manual-skip" : "disabled";
        std::cout << "[Align] group " << group
                  << " | mode=" << modeStr
                  << " | verdict=" << (align.dropped ? "possible-misalignment(no-drop)"
                                                     : "aligned")
                  << " | droppedFrames=" << align.droppedFrames
                  << " | meanFirst=" << align.meanFirst
                  << " meanSecond=" << align.meanSecond
                  << " threshold=" << align.threshold
                  << " | " << align.note
                  << std::endl;
        if (align.dropped) {
            std::cerr << "[Align] group " << group
                      << " possible misalignment detected: a leading transition "
                      << "dark frame may exist. All " << IMAGES_PER_BATCH
                      << " frames were saved in order (no drop). Please verify the "
                      << "first frame is black and the last is a phase-shift frame."
                      << std::endl;
        }
    }

    // ---- 8. 相机退出触发模式并释放相机资源 ----
    camera.stopTriggerMode();
    camera.stop();

    // ---- 9. 结束采集 ----
    // ---- 停止投影、释放 I2C 总线 ----
    StopProjection();
    CYPRESS_I2C_RelinquishI2CBusAccess();

    std::cout << "\n[Done] capture finished" << std::endl;
    return 0;
}

int main(int argc, char* argv[])
{
    if (argc == 2 && std::string(argv[1]) == "--diagnose-i2c")
        return DiagnoseDlpReads() ? 0 : 1;
    return runcapture();
}
