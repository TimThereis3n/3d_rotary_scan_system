/**
 * @file    camera.cpp
 * @brief   Basler相机控制类实现
 */

#include "camera.h"
#include <iostream>
#include <iomanip>
#include <sstream>
#include <chrono>
#include <thread>
#include <vector>
#include <fstream>
#include <algorithm>

#ifndef IMAGE_SAVED_PATH
    #define IMAGE_SAVED_PATH "./"
#endif

std::atomic_bool gCamTriggerReady{false};

//=============================================================================
// 构造 / 析构
//=============================================================================
BaslerCamera::BaslerCamera()
    : m_camera(nullptr)
    , m_isGrabbing(false)
    , m_isTriggerReady(false)
    , m_savedCount(0)
{
    Pylon::PylonInitialize();

    Pylon::TlInfoList_t tls;
    Pylon::CTlFactory::GetInstance().EnumerateTls(tls);
}

BaslerCamera::~BaslerCamera()
{
    stop();
    if (m_camera) {
        if (m_camera->IsOpen()) {
            m_camera->Close();
        }
        delete m_camera;
        m_camera = nullptr;
    }
    Pylon::PylonTerminate();
}

//=============================================================================
// 映射触发源枚举到 Basler 枚举
//=============================================================================
pylon_compat::CameraParams::TriggerSourceEnums BaslerCamera::mapTriggerSource(TriggerSource source)
{
    switch (source) {
        case TRIGGER_LINE1:
            return pylon_compat::CameraParams::TriggerSourceEnums::TriggerSource_Line1;
        case TRIGGER_LINE2:
            return pylon_compat::CameraParams::TriggerSourceEnums::TriggerSource_Line2;
        case TRIGGER_LINE3:
            return pylon_compat::CameraParams::TriggerSourceEnums::TriggerSource_Line3;
        case TRIGGER_LINE4:
            return pylon_compat::CameraParams::TriggerSourceEnums::TriggerSource_Line4;
        case TRIGGER_SOFTWARE:
            return pylon_compat::CameraParams::TriggerSourceEnums::TriggerSource_Software;
        default://默认line3
            return pylon_compat::CameraParams::TriggerSourceEnums::TriggerSource_Line3;
    }
}

//=============================================================================
// 打印设备信息
//=============================================================================
void BaslerCamera::printDeviceInfo()
{
    std::cout << "\n========================================" << std::endl;
    std::cout << "[Camera] Enumerating Transport Layers..." << std::endl;

    Pylon::TlInfoList_t tls;
    Pylon::CTlFactory::GetInstance().EnumerateTls(tls);
    std::cout << "[Camera] Found " << tls.size() << " Transport Layer(s):" << std::endl;
    for (const auto& tl : tls) {
        std::cout << "  - " << tl.GetFriendlyName() << " (" << tl.GetFullName() << ")" << std::endl;
    }

    Pylon::DeviceInfoList_t devices;
    Pylon::CTlFactory::GetInstance().EnumerateDevices(devices);
    std::cout << "[Camera] Found " << devices.size() << " device(s):" << std::endl;
    for (size_t i = 0; i < devices.size(); ++i) {
        std::cout << "  [" << i << "] "
                  << devices[i].GetFriendlyName() << "  ("
                  << devices[i].GetModelName() << ")"
                  << "  SN: " << devices[i].GetSerialNumber()
                  << std::endl;
    }
    std::cout << "========================================" << std::endl;
}

//=============================================================================
// 初始化
//=============================================================================
bool BaslerCamera::init(const CameraParams& params)
{
    m_params = params;

    try {
        printDeviceInfo();

        Pylon::CDeviceInfo deviceInfo;
        deviceInfo.SetDeviceClass(pylon_compat::usbDeviceClass());

        Pylon::DeviceInfoList_t devices;
        Pylon::CTlFactory::GetInstance().EnumerateDevices(devices);

        if (devices.empty()) {
            std::cerr << "[Camera] No Basler camera found!" << std::endl;
            return false;
        }

        m_camera = new pylon_compat::InstantCamera(
            Pylon::CTlFactory::GetInstance().CreateFirstDevice(deviceInfo)
        );

        if (!m_camera) {
            std::cerr << "[Camera] Failed to create camera object!" << std::endl;
            return false;
        }

        m_camera->Open();
        std::cout << "[Camera] Opened: " << m_camera->GetDeviceInfo().GetModelName() << std::endl;

        if (!configureCamera()) {
            std::cerr << "[Camera] Configuration failed!" << std::endl;
            return false;
        }

        m_camera->MaxNumBuffer = std::max<size_t>(20, std::min<size_t>(64, m_params.imagesPerBatch + 4));
        std::cout << "[Camera] Initialization complete." << std::endl;
        return true;

    } catch (const Pylon::GenericException& e) {
        std::cerr << "[Camera] Init exception: " << e.GetDescription() << std::endl;
        return false;
    }
}

//=============================================================================
// 配置相机
//=============================================================================
bool BaslerCamera::configureCamera()
{
    try {
        GenApi::INodeMap& nodemap = m_camera->GetNodeMap();

        GenApi::CEnumerationPtr pixelFormat(nodemap.GetNode("PixelFormat"));
        if (GenApi::IsAvailable(pixelFormat)) {
            if (GenApi::IsAvailable(pixelFormat->GetEntryByName("Mono8"))) {
                pixelFormat->FromString("Mono8");
            }
        }

        GenApi::CIntegerPtr width(nodemap.GetNode("Width"));
        GenApi::CIntegerPtr height(nodemap.GetNode("Height"));
        GenApi::CIntegerPtr offsetX(nodemap.GetNode("OffsetX"));
        GenApi::CIntegerPtr offsetY(nodemap.GetNode("OffsetY"));

        if (GenApi::IsAvailable(offsetX)) offsetX->SetValue(offsetX->GetMin());
        if (GenApi::IsAvailable(offsetY)) offsetY->SetValue(offsetY->GetMin());

        // 采集尺寸使用配置值（默认 4096x3000），不再取最大值；
        // 若超出相机支持范围则钳制到 Min/Max，并按增量(Inc)向下对齐，
        // 避免 SetValue 因不满足 Min/Max/Inc 约束而抛异常。
        if (GenApi::IsAvailable(width)) {
            int64_t inc = width->GetInc();
            if (inc <= 0) inc = 1;
            int64_t w = m_params.width;
            if (w > width->GetMax()) w = width->GetMax();
            if (w < width->GetMin()) w = width->GetMin();
            w = width->GetMin() + ((w - width->GetMin()) / inc) * inc;
            width->SetValue(w);
        }
        if (GenApi::IsAvailable(height)) {
            int64_t inc = height->GetInc();
            if (inc <= 0) inc = 1;
            int64_t h = m_params.height;
            if (h > height->GetMax()) h = height->GetMax();
            if (h < height->GetMin()) h = height->GetMin();
            h = height->GetMin() + ((h - height->GetMin()) / inc) * inc;
            height->SetValue(h);
        }

        // 默认不配置触发模式，等用户调用 enableTriggerMode 再配置
        // 先设置为 Off（自由运行模式）
        m_camera->TriggerMode.SetValue(pylon_compat::CameraParams::TriggerMode_Off);

        m_camera->ExposureTime.SetValue(m_params.exposureTimeUs);

        m_camera->GainAuto.SetValue(pylon_compat::CameraParams::GainAuto_Off);
        m_camera->Gain.SetValue(m_params.gain);

        return true;

    } catch (const Pylon::GenericException& e) {
        std::cerr << "[Camera] Configure exception: " << e.GetDescription() << std::endl;
        return false;
    }
}

//=============================================================================
// 单次拍照（自由运行模式）
//=============================================================================
bool BaslerCamera::captureSingleShot(const std::string& folderPath, int frameIndex)
{
    if (!m_camera || !m_camera->IsOpen()) {
        std::cerr << "[Camera] Camera not initialized!" << std::endl;
        return false;
    }

    std::string savePath = folderPath;
    if (savePath.empty()) {
        savePath = IMAGE_SAVED_PATH;
    }

    std::cout << "\n[Single Shot] Capturing one image..." << std::endl;
    std::cout << "[Single Shot] Save path: " << savePath << std::endl;

    try {
        // 保存当前触发模式
        bool wasTriggerOn = (m_camera->TriggerMode.GetValue() == pylon_compat::CameraParams::TriggerMode_On);

        // TriggerMode 属于采集参数。先停止抓取再切换到自由运行，
        // 避免相机在外触发抓取期间拒绝写入该节点。
        if (m_isGrabbing) {
            m_camera->StopGrabbing();
            m_isGrabbing = false;
        }
        if (wasTriggerOn) {
            m_camera->TriggerMode.SetValue(pylon_compat::CameraParams::TriggerMode_Off);
        }

        m_camera->StartGrabbing(Pylon::GrabStrategy_OneByOne, Pylon::GrabLoop_ProvidedByUser);
        m_isGrabbing = true;

        pylon_compat::GrabResultPtr grabResult;
        bool got = m_camera->RetrieveResult(5000, grabResult, Pylon::TimeoutHandling_ThrowException);
        bool saved = false;

        if (got && grabResult->GrabSucceeded()) {
            const int saveIndex = (frameIndex >= 0) ? frameIndex : m_params.startIndex;
            std::string filePath = makeFileName(savePath, saveIndex);
            if (saveImage(grabResult, filePath)) {
                std::cout << "[Single Shot] Saved: " << filePath << std::endl;
                saved = true;
            }
        } else {
            std::cerr << "[Single Shot] Grab failed!" << std::endl;
        }

        m_camera->StopGrabbing();
        m_isGrabbing = false;

        // 恢复触发模式
        if (wasTriggerOn) {
            m_camera->TriggerMode.SetValue(pylon_compat::CameraParams::TriggerMode_On);
        }

        return got && saved;

    } catch (const Pylon::GenericException& e) {
        std::cerr << "[Single Shot] Exception: " << e.GetDescription() << std::endl;
        return false;
    }
}

//=============================================================================
// 自由运行批量抓图（不依赖外部触发）
//=============================================================================
bool BaslerCamera::captureFreeRunBatch(const std::string& folderPath,
                                       size_t imageCount, int startIndex)
{
    if (!m_camera || !m_camera->IsOpen()) {
        std::cerr << "[Camera] Camera not initialized!" << std::endl;
        return false;
    }
    if (imageCount == 0) {
        std::cerr << "[Free Run] imageCount must be greater than zero." << std::endl;
        return false;
    }

    std::string savePath = folderPath;
    if (savePath.empty()) {
        savePath = IMAGE_SAVED_PATH;
    }

    std::cout << "\n========================================" << std::endl;
    std::cout << "[Free Run] Starting batch capture" << std::endl;
    std::cout << "[Free Run] Target: " << imageCount << " images" << std::endl;
    std::cout << "[Free Run] Save path: " << savePath << std::endl;
    std::cout << "========================================" << std::endl;

    try {
        // 自由运行采集不能保留触发模式，否则相机可能一直等待Line3。
        if (m_isGrabbing) {
            m_camera->StopGrabbing();
            m_isGrabbing = false;
        }
        if (m_camera->TriggerMode.GetValue() !=
            pylon_compat::CameraParams::TriggerMode_Off) {
            m_camera->TriggerMode.SetValue(pylon_compat::CameraParams::TriggerMode_Off);
        }
        m_isTriggerReady = false;
        gCamTriggerReady.store(false);

        m_camera->StartGrabbing(Pylon::GrabStrategy_OneByOne,
                                Pylon::GrabLoop_ProvidedByUser);
        m_isGrabbing = true;

        size_t saved = 0;
        pylon_compat::GrabResultPtr grabResult;
        while (m_isGrabbing && saved < imageCount) {
            bool got = m_camera->RetrieveResult(5000, grabResult,
                                                Pylon::TimeoutHandling_Return);
            if (!got) {
                std::cerr << "[Free Run] Capture timeout at frame " << saved
                          << "." << std::endl;
                break;
            }
            if (!grabResult->GrabSucceeded()) {
                std::cerr << "[Free Run] Grab failed: "
                          << grabResult->GetErrorDescription() << std::endl;
                continue;
            }

            cv::Mat frame;
            if (!frameToMat(grabResult, frame)) {
                continue;
            }

            const int saveIndex = startIndex + static_cast<int>(saved);
            const std::string filePath = makeFileName(savePath, saveIndex);
            if (!cv::imwrite(filePath, frame)) {
                std::cerr << "[Free Run] Failed to save: " << filePath << std::endl;
                break;
            }

            ++saved;
            std::cout << "  [" << saved << "/" << imageCount
                      << "] Saved: " << filePath << std::endl;
        }

        if (m_isGrabbing) {
            m_camera->StopGrabbing();
            m_isGrabbing = false;
        }

        std::cout << "========================================" << std::endl;
        std::cout << "[Free Run] Batch complete. Saved " << saved
                  << " images." << std::endl;
        std::cout << "========================================" << std::endl;
        return saved == imageCount;

    } catch (const Pylon::GenericException& e) {
        std::cerr << "[Free Run] Capture exception: " << e.GetDescription()
                  << std::endl;
        if (m_isGrabbing) {
            try {
                m_camera->StopGrabbing();
            } catch (...) {
            }
            m_isGrabbing = false;
        }
        m_isTriggerReady = false;
        gCamTriggerReady.store(false);
        return false;
    }
}

//=============================================================================
// 启用触发模式
//=============================================================================
bool BaslerCamera::enableTriggerMode(TriggerSource source)
{
    if (!m_camera || !m_camera->IsOpen()) {
        std::cerr << "[Camera] Camera not initialized!" << std::endl;
        return false;
    }

    try {
        // 如果已经在抓取，先停止
        if (m_isGrabbing) {
            m_camera->StopGrabbing();
            m_isGrabbing = false;
        }

        // 配置触发模式
        m_camera->TriggerSelector.SetValue(pylon_compat::CameraParams::TriggerSelector_FrameStart);
        m_camera->TriggerActivation.SetValue(pylon_compat::CameraParams::TriggerActivation_RisingEdge);
        m_camera->TriggerSource.SetValue(mapTriggerSource(source));
        m_camera->TriggerMode.SetValue(pylon_compat::CameraParams::TriggerMode_On);

        m_camera->TriggerDelay.SetValue(0.0);
        m_camera->LineDebouncerTime.SetValue(10.0);

        // 开始抓取
        m_camera->StartGrabbing(Pylon::GrabStrategy_OneByOne, Pylon::GrabLoop_ProvidedByUser);
        m_isGrabbing = true;
        m_isTriggerReady = false;
        gCamTriggerReady.store(false);
        // Query real trigger readiness when supported; no fixed sleep on success.
        if (m_camera->CanWaitForFrameTriggerReady()) {
            const auto started = std::chrono::steady_clock::now();
            while (!m_camera->WaitForFrameTriggerReady(100, Pylon::TimeoutHandling_Return)) {
                if ((m_params.cancelRequested && m_params.cancelRequested()) ||
                    std::chrono::duration_cast<std::chrono::milliseconds>(
                        std::chrono::steady_clock::now()-started).count() >= m_params.captureTimeouts.firstFrameTimeoutMs) {
                    stopTriggerMode();
                    return false;
                }
            }
        } else {
            std::cout << "[Trigger Mode] Hardware readiness query unavailable on this camera.\n";
        }
        if (m_params.cancelRequested && m_params.cancelRequested()) {
            stopTriggerMode();
            return false;
        }
        m_isTriggerReady = true;
        gCamTriggerReady.store(true);

        const char* sourceStr = "Line1";
        switch (source) {
            case TRIGGER_LINE1: sourceStr = "Line1"; break;
            case TRIGGER_LINE2: sourceStr = "Line2"; break;
            case TRIGGER_LINE3: sourceStr = "Line3"; break;
            case TRIGGER_LINE4: sourceStr = "Line4"; break;
            case TRIGGER_SOFTWARE: sourceStr = "Software"; break;
        }
        std::cout << "[Trigger Mode] Enabled. Trigger source: " << sourceStr << std::endl;
        std::cout << "[Trigger Mode] Waiting for external trigger signal..." << std::endl;

        return true;

    } catch (const Pylon::GenericException& e) {
        std::cerr << "[Trigger Mode] Exception: " << e.GetDescription() << std::endl;
        return false;
    }
}

//=============================================================================
// 停止触发模式
//=============================================================================
void BaslerCamera::stopTriggerMode()
{
    if (!m_camera || !m_camera->IsOpen()) {
        m_isTriggerReady = false;
        gCamTriggerReady.store(false);
        return;
    }

    try {
        // 1) 先停止抓取：TriggerMode 属于采集参数，抓取进行中通常不可写，
        //    必须先 StopGrabbing 再写，否则可能抛 AccessException。
        if (m_isGrabbing) {
            m_camera->StopGrabbing();
            m_isGrabbing = false;
            std::cout << "[Trigger Mode] Grabbing stopped." << std::endl;
        }

        // 2) 关键修复：把 TriggerMode 真正写回 Off。
        //    原实现只做 StopGrabbing，并未修改 TriggerMode 节点，相机内部
        //    仍是 TriggerMode=On。程序退出后（或被其它程序再次打开时）相机
        //    仍会等待外部触发信号，表现为"关闭触发模式没有生效"。
        m_camera->TriggerMode.SetValue(pylon_compat::CameraParams::TriggerMode_Off);

        // 3) 回读校验，确认节点确实已切回自由运行模式
        const auto mode = m_camera->TriggerMode.GetValue();
        const bool isOff = (mode == pylon_compat::CameraParams::TriggerMode_Off);
        std::cout << "[Trigger Mode] Disabled. TriggerMode="
                  << (isOff ? "Off" : "On(FAILED!)")
                  << " (readback verify)" << std::endl;

        m_isTriggerReady = false;
        gCamTriggerReady.store(false);

    } catch (const Pylon::GenericException& e) {
        m_isTriggerReady = false;
        gCamTriggerReady.store(false);
        std::cerr << "[Trigger Mode] Stop exception: " << e.GetDescription() << std::endl;
    }
}

//=============================================================================
// 批量抓图（用于触发模式）
//=============================================================================
bool BaslerCamera::captureBatch(const std::string& folderPath, size_t imageCount,
                               PatternAlignInfo* alignInfo)
{
    PatternAlignInfo align;
    align.threshold = m_params.autoAlignDarkThreshold;
    m_captureReport = capture_sequence::Report();
    const auto cancel = [&]() { return m_params.cancelRequested && m_params.cancelRequested(); };
    const auto now = []() {
        return std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count();
    };
    if (!m_camera || !m_camera->IsOpen()) {
        m_captureReport.error = "Camera not initialized";
        return false;
    }
    if (!imageCount) imageCount = m_params.imagesPerBatch;
    const std::string savePath = folderPath.empty() ? IMAGE_SAVED_PATH : folderPath;
    bool captured = false;
    bool saving = false;
    try {
        if (!m_isGrabbing) {
            m_camera->StartGrabbing(Pylon::GrabStrategy_OneByOne, Pylon::GrabLoop_ProvidedByUser);
            m_isGrabbing = true;
        }
        std::vector<cv::Mat> frames;
        cv::Size actualSize;
        auto receive = [&](int waitMs, cv::Mat& out, capture_sequence::FrameInfo& info,
                           std::string& error) {
            if (!m_isGrabbing) {
                error = "Grabbing stopped";
                return capture_sequence::ReadStatus::Failed;
            }
            pylon_compat::GrabResultPtr result;
            if (!m_camera->RetrieveResult(waitMs, result, Pylon::TimeoutHandling_Return))
                return capture_sequence::ReadStatus::NoFrame;
            if (!result->GrabSucceeded()) {
                error = std::string("Grab failed: ") + result->GetErrorDescription().c_str();
                return capture_sequence::ReadStatus::Failed;
            }
            info.blockId = result->GetBlockID();
            info.timestamp = result->GetTimeStamp();
            if (result->GetNumberOfSkippedImages() != 0 || !frameToMat(result, out)) {
                error = "Skipped frame or image conversion failed";
                return capture_sequence::ReadStatus::Failed;
            }
            if (out.empty() || out.type() != CV_8UC1 ||
                (actualSize.area() && out.size() != actualSize)) {
                error = "Invalid frame dimensions or pixel format";
                return capture_sequence::ReadStatus::Failed;
            }
            actualSize = out.size();
            return capture_sequence::ReadStatus::Frame;
        };
        // Receive the entire burst into owned Mats before any image encoding/I/O.
        const auto captureStarted = now();
        captured = capture_sequence::collect(imageCount,
            static_cast<size_t>((std::max)(0, m_params.skipFrames)), m_params.captureTimeouts,
            receive, cancel, now, frames, m_captureReport);
        m_captureReport.acquisitionMs = static_cast<double>(now()-captureStarted);
        if (captured) {
            // 前导帧检测仅记录/告警，不按亮度自动丢弃帧，避免图案整体错位。
            align.mode = m_params.skipFrames > 0 ? 1 : m_params.autoAlignPattern ? 2 : 0;
            align.droppedFrames = (std::max)(0, m_params.skipFrames);
            align.dropped = align.droppedFrames > 0;
            if (m_params.autoAlignPattern && frames.size() >= 2) {
                align.meanFirst = cv::mean(frames[0])[0];
                align.meanSecond = cv::mean(frames[1])[0];
                if (align.meanSecond < align.threshold) {
                    align.dropped = true;
                    align.note = "WARN leading frame looks dark (possible misalignment); no automatic drop";
                }
            }
            saving = true;
            const auto saveStarted = now();
            for (size_t index = 0; index < frames.size(); ++index) {
                if (cancel()) {
                    m_captureReport.cancelled = true;
                    m_captureReport.error = "cancelled";
                    captured = false;
                    break;
                }
                const auto file = makeFileName(savePath, m_params.startIndex + static_cast<int>(index));
                if (!cv::imwrite(file, frames[index])) {
                    m_captureReport.retryable = false;
                    m_captureReport.error = "Image save failed: " + file;
                    captured = false;
                    break;
                }
                ++m_captureReport.saved;
            }
            m_captureReport.saveMs = static_cast<double>(now()-saveStarted);
        }
    } catch (const Pylon::GenericException& error) {
        // GenICam exceptions do not derive from std::exception.
        m_captureReport.error = error.GetDescription();
        m_captureReport.retryable = !saving;
        captured = false;
    } catch (const std::exception& error) {
        m_captureReport.error = error.what();
        m_captureReport.retryable = !saving;
        captured = false;
    }
    // 注意：不在这里停止抓取，让外部控制停止并决定是否原位重拍。
    if (alignInfo) *alignInfo = align;
    // Small diagnostic file, written only after burst reception has finished.
    const auto separator = savePath.empty() || savePath.back() == '/' || savePath.back() == '\\' ? "" : "/";
    std::ofstream report(savePath + separator + "capture_diagnostics.csv");
    report << "frame,block_id,camera_timestamp\n";
    for (size_t i = 0; i < m_captureReport.frames.size(); ++i)
        report << i+1 << ',' << m_captureReport.frames[i].blockId << ',' << m_captureReport.frames[i].timestamp << '\n';
    report << "received," << m_captureReport.received << "\nsaved," << m_captureReport.saved
           << "\nacquisition_ms," << m_captureReport.acquisitionMs << "\nsave_ms," << m_captureReport.saveMs
           << "\nerror," << m_captureReport.error << '\n';
    report.close();
    if (!report) {
        captured = false;
        m_captureReport.retryable = false;
        m_captureReport.error = "Cannot save capture diagnostics";
    }
    std::cout << "[Camera] Batch " << (captured ? "complete" : "failed")
              << ": received=" << m_captureReport.received << ", saved=" << m_captureReport.saved
              << '/' << imageCount << ", capture_ms=" << m_captureReport.acquisitionMs
              << ", save_ms=" << m_captureReport.saveMs << ", reason=" << m_captureReport.error << std::endl;
    return captured;
}

//=============================================================================
// 保存图片
//=============================================================================
bool BaslerCamera::frameToMat(const pylon_compat::GrabResultPtr& grabResult,
                              cv::Mat& out)
{
    try {
        Pylon::CImageFormatConverter formatConverter;
        Pylon::CPylonImage pylonImage;
        formatConverter.Convert(pylonImage, grabResult);

        // 必须 clone：pylonImage 是局部对象，其缓冲区在函数返回后即失效
        out = cv::Mat(grabResult->GetHeight(), grabResult->GetWidth(),
                      CV_8UC1, (uint8_t*)pylonImage.GetBuffer()).clone();
        return true;

    } catch (const Pylon::GenericException& e) {
        std::cerr << "[Camera] Frame convert exception: "
                  << e.GetDescription() << std::endl;
        return false;
    }
}

bool BaslerCamera::saveImage(const pylon_compat::GrabResultPtr& grabResult,
                             const std::string& filePath)
{
    try {
        cv::Mat image;
        if (!frameToMat(grabResult, image)) {
            return false;
        }
        return cv::imwrite(filePath, image);

    } catch (const Pylon::GenericException& e) {
        std::cerr << "[Camera] Save exception: " << e.GetDescription() << std::endl;
        return false;
    }
}


//=============================================================================
// 驱动层默认命名（与具体图案无关）：image_0000.bmp
//   驱动层不应内置任何图案语义（black / gray_vertical_* 等属于应用层约定）。
//   需要自定义名字时，由应用层通过 CameraParams::imageNameFn 注入。
//=============================================================================
std::string BaslerCamera::defaultImageName(int index)
{
    std::ostringstream oss;
    oss << "image_" << std::setw(4) << std::setfill('0') << index << ".bmp";
    return oss.str();
}

//=============================================================================
// 生成保存路径
//   1) 若应用层设置了 imageNameFn 且返回非空 -> 采用其返回值
//      返回值若已是完整路径（含 '/' 或 '\\'）则原样使用，否则拼到 folderPath 下
//   2) 否则回退到驱动层默认命名 defaultImageName()
//=============================================================================
std::string BaslerCamera::makeFileName(const std::string& folderPath, int index) const
{
    std::string name;
    if (m_params.imageNameFn) {
        name = m_params.imageNameFn(index);
    }
    if (name.empty()) {
        name = defaultImageName(index);
    }

    // 回调已返回完整路径时不再拼接目录
    if (name.find('/') != std::string::npos || name.find('\\') != std::string::npos) {
        return name;
    }
    return folderPath + "/" + name;
}

//=============================================================================
// 停止
//=============================================================================
void BaslerCamera::stop()
{
    if (m_camera && m_isGrabbing) {
        m_camera->StopGrabbing();
        m_isGrabbing = false;
        m_isTriggerReady = false;
        gCamTriggerReady.store(false);
        std::cout << "[Camera] Stopped." << std::endl;
    }

    // 兜底：即使上层未调用 stopTriggerMode()，也在关闭相机前把触发模式复位，
    // 避免相机退出后仍停留在"等待外部触发"的状态。
    if (m_camera && m_camera->IsOpen()) {
        try {
            if (m_camera->TriggerMode.GetValue() != pylon_compat::CameraParams::TriggerMode_Off) {
                m_camera->TriggerMode.SetValue(pylon_compat::CameraParams::TriggerMode_Off);
                std::cout << "[Camera] TriggerMode reset to Off." << std::endl;
            }
        } catch (const Pylon::GenericException& e) {
            std::cerr << "[Camera] Reset TriggerMode exception: "
                      << e.GetDescription() << std::endl;
        }
    }
}

//=============================================================================
// 状态查询
//=============================================================================
bool BaslerCamera::isGrabbing() const
{
    return m_isGrabbing.load();
}

bool BaslerCamera::isTriggerReady() const
{
    return m_isTriggerReady.load();
}
