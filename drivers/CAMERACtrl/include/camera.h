/**
 * @file    camera.h
 * @brief   Basler相机控制类
 */

#pragma once

#include <string>
#include <atomic>
#include <functional>
#include <opencv2/opencv.hpp>
#include "pylon_camera_compat.h"
#include "capture_sequence.h"

#ifndef IMAGE_SAVED_PATH
    #define IMAGE_SAVED_PATH "./"
#endif

//=============================================================================
// 触发源枚举（便于用户选择）
//=============================================================================
enum TriggerSource
{
    TRIGGER_LINE1 = 0,
    TRIGGER_LINE2 = 1,
    TRIGGER_LINE3 = 2,
    TRIGGER_LINE4 = 3,
    TRIGGER_SOFTWARE = 4
};

//=============================================================================
// 图像命名回调
//   index = 帧序号（从 startIndex 起递增）
//   返回 = 文件名（如 "black.bmp"）或完整路径；返回空串表示"用驱动层默认名"
// 说明：驱动层只负责"怎么存"，不关心"叫什么"。
//       图案语义名（black/white/gray_vertical_*）属于应用层约定，
//       因此由应用层通过该回调注入，驱动层不再硬编码任何图案名。
//=============================================================================
using ImageNameFn = std::function<std::string(int index)>;

//=============================================================================
// 相机参数结构体
//=============================================================================
struct CameraParams
{
    TriggerSource triggerSource = TRIGGER_LINE1;
    double exposureTimeUs = 40000.0;
    double gain = 0.0;
    // 采集图像尺寸（非最大值），配置时会按相机实际 Min/Max 做边界钳制
    int width = 4096;
    int height = 3000;
    size_t imagesPerBatch = 17;  // 固定投影一轮 17 张
    int startIndex = 0;
    // 可选：自定义文件名回调。不设置时使用驱动层默认命名 image_0000.bmp。
    ImageNameFn imageNameFn;
    // 手动强制丢弃批采集开头的前 N 帧（>0 时优先生效，用于人为调试）。
    int skipFrames = 0;
    // 首帧对齐观测（推荐开启）：仅记录前两帧亮度并告警，不自动丢帧。
    // Splash -> Internal Pattern 必须在相机 armed 前完成；不能按亮度猜测后
    // 固定丢 1 帧，否则正常批次会误丢真实图案，导致文件名和图案整体错位。
    bool autoAlignPattern = true;
    // 判定"暗帧"的平均亮度阈值(0~255)，用于区分全黑/全白图案。
    double autoAlignDarkThreshold = 40.0;
    std::string savePath = "";
    // A short polling wait keeps cancellation responsive without slowing triggers.
    std::function<bool()> cancelRequested;
    capture_sequence::Options captureTimeouts;
};

//=============================================================================
// 首帧对齐检测结果（供上层（如 static_scan/main）打印/记录）
//=============================================================================
struct PatternAlignInfo
{
    int    mode = 0;            // 0=未启用, 1=手动 skipFrames, 2=自适应
    bool   dropped = false;     // 手动丢帧或疑似首帧错位；实际丢帧数量见 droppedFrames
    int    droppedFrames = 0;   // 实际丢弃的帧数
    double meanFirst = -1.0;    // 第 1 帧平均亮度（0~255，-1 表示未测）
    double meanSecond = -1.0;   // 第 2 帧平均亮度（-1 表示未测）
    double threshold = 0.0;     // 判定暗帧的阈值
    std::string note;           // 判定说明
};

//=============================================================================
// Basler相机控制类
//=============================================================================
class BaslerCamera
{
public:
    BaslerCamera();
    ~BaslerCamera();

    bool init(const CameraParams& params);
    // alignInfo 可选：传入时回填首帧对齐检测结果，便于上层打印/记录
    bool captureBatch(const std::string& folderPath = "", size_t imageCount = 0,
                      PatternAlignInfo* alignInfo = nullptr);
    // 自由运行模式拍摄一张；frameIndex用于避免连续拍摄时覆盖文件。
    bool captureSingleShot(const std::string& folderPath = "", int frameIndex = -1);
    // 自由运行模式连续拍摄任意数量的图像，不依赖外部触发。
    bool captureFreeRunBatch(const std::string& folderPath = "", size_t imageCount = 0,
                             int startIndex = 0);
    bool enableTriggerMode(TriggerSource source = TRIGGER_LINE1);
    void stopTriggerMode();
    void stop();
    bool isGrabbing() const;
    bool isTriggerReady() const;
    const capture_sequence::Report& lastCaptureReport() const { return m_captureReport; }

    // 生成保存路径：优先用 CameraParams::imageNameFn（应用层自定义语义名），
    // 回调未设置或返回空串时回退到驱动层默认命名。
    std::string makeFileName(const std::string& folderPath, int index) const;
    // 驱动层默认命名规则，与具体图案无关：image_0000.bmp（4 位补零，.bmp）
    static std::string defaultImageName(int index);

private:
    bool configureCamera();
    // 把抓取结果转成独立的单通道 cv::Mat（内部 clone，脱离 pylon 缓冲生命周期）
    bool frameToMat(const pylon_compat::GrabResultPtr& grabResult, cv::Mat& out);
    bool saveImage(const pylon_compat::GrabResultPtr& grabResult, const std::string& filePath);
    void printDeviceInfo();
    pylon_compat::CameraParams::TriggerSourceEnums mapTriggerSource(TriggerSource source);

    pylon_compat::InstantCamera* m_camera;
    CameraParams m_params;
    std::atomic_bool m_isGrabbing;
    std::atomic_bool m_isTriggerReady;
    int m_savedCount;
    capture_sequence::Report m_captureReport;
};

extern std::atomic_bool gCamTriggerReady;
