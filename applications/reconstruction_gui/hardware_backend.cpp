#include "hardware_backend.h"
#include "hardware_protocol.h"
#include "camera_parameters.h"

#include <pylon/PylonIncludes.h>
#include <pylon/usb/BaslerUsbInstantCamera.h>
#include "dlp_control.h"
#include "dlpc34xx.h"
#include "cypress_i2c.h"

#include <QElapsedTimer>
#include <QDir>
#include <QFileInfo>
#include <QSaveFile>
#include <QSerialPort>
#include <QSerialPortInfo>
#include <QTimer>
#include <QtMath>
#include <cmath>
#include <functional>
#include <memory>
#include <stdexcept>

namespace {
void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

void setEnum(GenApi::INodeMap& nodes, const char* name, const char* value) {
    GenApi::CEnumerationPtr node(nodes.GetNode(name));
    require(GenApi::IsWritable(node), name);
    node->FromString(value);
}

void setFloat(GenApi::INodeMap& nodes, const char* name, double value) {
    GenApi::CFloatPtr node(nodes.GetNode(name));
    if (!GenApi::IsWritable(node))
        throw std::runtime_error(std::string(name) + ": node is unavailable or not writable in the current mode.");
    if (!std::isfinite(value) || value < node->GetMin() || value > node->GetMax())
        throw std::runtime_error(std::string(name) + ": requested=" + std::to_string(value) +
            ", allowed=[" + std::to_string(node->GetMin()) + ", " + std::to_string(node->GetMax()) + "]");
    node->SetValue(value);
}

void setImageDimension(GenApi::INodeMap& nodes, const char* name, int requested) {
    GenApi::CIntegerPtr node(nodes.GetNode(name));
    require(GenApi::IsWritable(node), name);
    require(requested >= node->GetMin() && requested <= node->GetMax(), name);
    require((requested - node->GetMin()) % qMax<int64_t>(1, node->GetInc()) == 0, name);
    node->SetValue(requested);
}

void checkDlp(uint32_t status, const char* operation) {
    if (status != 0) throw std::runtime_error(std::string(operation) +
        " failed, status=" + std::to_string(status) + "; " + CYPRESS_I2C_LastError());
}

void checkI2c(bool success, const char* operation) {
    if (!success) throw std::runtime_error(std::string(operation) + "; " + CYPRESS_I2C_LastError());
}
} // namespace

class CameraWorker final : public QObject {
    Q_OBJECT
public:
    void enumerate() {
        run([this] {
            initialize();
            Pylon::DeviceInfoList_t devices;
            Pylon::CTlFactory::GetInstance().EnumerateDevices(devices);
            QStringList names, serials;
            for (const auto& device : devices) {
                if (device.GetDeviceClass() != Pylon::CBaslerUsbInstantCamera::DeviceClass()) continue;
                const auto serial = QString::fromUtf8(device.GetSerialNumber().c_str());
                serials << serial;
                names << QString::fromUtf8(device.GetModelName().c_str()) + QStringLiteral(" / ") + serial;
            }
            emit cameraList(names, serials);
            emit logMessage(QStringLiteral("发现 %1 台 Basler USB 相机。").arg(names.size()));
        });
    }

    void connectDevice(const QString& serial, const CameraConfiguration& config) {
        run([&] {
            require(!serial.isEmpty(), "Select an enumerated camera first.");
            close();
            initialize();
            Pylon::CDeviceInfo device;
            device.SetDeviceClass(Pylon::CBaslerUsbInstantCamera::DeviceClass());
            device.SetSerialNumber(serial.toUtf8().constData());
            camera_ = std::make_unique<Pylon::CBaslerUsbInstantCamera>(
                Pylon::CTlFactory::GetInstance().CreateFirstDevice(device));
            camera_->Open();
            auto& nodes = camera_->GetNodeMap();
            setEnum(nodes, "TriggerMode", "Off");
            setEnum(nodes, "PixelFormat", "Mono8");
            for (const auto* name : {"OffsetX", "OffsetY"}) {
                GenApi::CIntegerPtr offset(nodes.GetNode(name));
                if (GenApi::IsWritable(offset)) offset->SetValue(offset->GetMin());
            }
            // Keep the calibrated image geometry identical to the acquisition driver.
            setImageDimension(nodes, "Width", 4096);
            setImageDimension(nodes, "Height", 3000);
            setEnum(nodes, "GainAuto", "Off");
            setFloat(nodes, "Gain", 0);
            camera_->MaxNumBuffer = 3;
            apply(config);
            emit logMessage(QStringLiteral("相机已连接：%1；4096×3000 Mono8。").arg(serial));
        });
    }

    void configure(const CameraConfiguration& config) {
        run([&] {
            connected();
            require(pendingPath_.isEmpty(), "Wait for the pending frame or stop preview first.");
            if (camera_->IsGrabbing()) camera_->StopGrabbing();
            const auto previous = config_;
            try { apply(config); }
            catch (const Pylon::GenericException& error) {
                const QString message = QString::fromUtf8(error.GetDescription());
                emit cameraConfigurationWriteback(false, previous, message);
                restoreConfiguration(previous, message);
                return;
            } catch (const std::exception& error) {
                const QString message = QString::fromUtf8(error.what());
                emit cameraConfigurationWriteback(false, previous, message);
                restoreConfiguration(previous, message);
                return;
            }
            if (preview_) startGrabbing();
            emit cameraConfigurationWriteback(true, config_, QStringLiteral("参数已应用并完成设备回读。"));
            emit logMessage(QStringLiteral("相机参数已应用并回读。"));
        });
    }

    void preview(bool enabled) {
        run([&] {
            connected();
            preview_ = enabled;
            if (enabled) {
                startGrabbing();
                emit logMessage(config_.triggerEnabled
                    ? QStringLiteral("预览已启动，等待所选触发源；触发模式保持不变。")
                    : QStringLiteral("实时预览已启动。"));
            } else {
                if (!pendingPath_.isEmpty()) emit logMessage(QStringLiteral("已取消等待中的单帧采集。"));
                pendingPath_.clear();
                timer_->stop();
                camera_->StopGrabbing();
                emit logMessage(QStringLiteral("实时预览已停止。"));
            }
        });
    }

    void capture(const QString& path) {
        run([&] {
            connected();
            require(pendingPath_.isEmpty(), "A single frame is already pending.");
            require(!path.isEmpty() && QFileInfo(path).dir().exists(), "Image output directory does not exist.");
            // Drain frames queued before this request; never save a stale preview frame.
            if (camera_->IsGrabbing()) camera_->StopGrabbing();
            startGrabbing();
            pendingPath_ = path;
            captureWait_.start();
            if (config_.triggerEnabled && config_.triggerSource == QStringLiteral("Software"))
                executeSoftwareTrigger();
            emit logMessage(QStringLiteral("单帧采集等待新图像，超时 5 秒：") + path);
        });
    }

    void trigger() {
        run([this] {
            connected();
            require(config_.triggerEnabled && config_.triggerSource == QStringLiteral("Software"),
                "Software trigger requires TriggerMode=On and TriggerSource=Software.");
            preview_ = true;
            startGrabbing();
            executeSoftwareTrigger();
            emit logMessage(QStringLiteral("已发送一次相机软件触发，等待图像。"));
        });
    }

    void releasePreview() { frameQueued_ = false; }
    void disconnectDevice() { run([this] { close(); emit logMessage(QStringLiteral("相机已断开。")); }); }
    void shutdown() {
        close();
        delete timer_;
        timer_ = nullptr;
        if (initialized_) { Pylon::PylonTerminate(); initialized_ = false; }
    }

signals:
    void logMessage(const QString&);
    void cameraList(const QStringList&, const QStringList&);
    void cameraState(bool connected, bool preview, bool capturing);
void cameraSettings(const CameraConfiguration&);
    void cameraConfigurationWriteback(bool, const CameraConfiguration&, const QString&);
    void cameraBusy(bool);
    void previewImage(const QImage&);
    void imageSaved(const QString&);

private:
    void initialize() {
        if (initialized_) return;
        Pylon::PylonInitialize();
        initialized_ = true;
        timer_ = new QTimer(this);
        timer_->setInterval(30);
        connect(timer_, &QTimer::timeout, this, &CameraWorker::poll);
        displayClock_.start();
    }

    void connected() { require(camera_ && camera_->IsOpen(), "Camera is not connected."); }

    void apply(const CameraConfiguration& config) {
        auto& nodes = camera_->GetNodeMap();
        setEnum(nodes, "TriggerSelector", "FrameStart");
        setEnum(nodes, "TriggerMode", "Off");
        GenApi::CEnumerationPtr exposureAuto(nodes.GetNode("ExposureAuto"));
        if (GenApi::IsWritable(exposureAuto)) exposureAuto->FromString("Off");
        setFloat(nodes, "ExposureTime", config.exposureUs);
        if (config.triggerEnabled) {
            setEnum(nodes, "TriggerSource", config.triggerSource.toLatin1().constData());
            if (config.triggerSource != QStringLiteral("Software"))
                setEnum(nodes, "TriggerActivation", config.fallingEdge ? "FallingEdge" : "RisingEdge");
            GenApi::CFloatPtr debounce(nodes.GetNode("LineDebouncerTime"));
            if (config.triggerSource != QStringLiteral("Software") && GenApi::IsWritable(debounce))
                debounce->SetValue(10.0);
            setEnum(nodes, "TriggerMode", "On");
        }
        // The existing acquisition driver also writes delay after TriggerMode On.
        const auto delay = cameraTriggerDelay(nodes, config.triggerDelayUs, config.triggerEnabled);
        if (config.triggerEnabled && (!delay.writable || std::abs(delay.actual - config.triggerDelayUs) > 0.01))
            emit logMessage(QStringLiteral("触发延时请求 %1 μs，实际 %2 μs；可写=%3，设备范围 %4–%5 μs。")
                .arg(config.triggerDelayUs).arg(delay.actual).arg(delay.writable)
                .arg(delay.minimum).arg(delay.maximum));
        config_ = config;
        config_.triggerDelayUs = delay.actual;
        config_.triggerDelayWritable = delay.writable;
        config_.triggerDelayMinUs = delay.minimum;
        config_.triggerDelayMaxUs = delay.maximum;
        config_.exposureUs = GenApi::CFloatPtr(nodes.GetNode("ExposureTime"))->GetValue();
        config_.triggerEnabled = GenApi::CEnumerationPtr(nodes.GetNode("TriggerMode"))->ToString() == "On";
        if (config_.triggerEnabled) {
            config_.triggerSource = QString::fromUtf8(
                GenApi::CEnumerationPtr(nodes.GetNode("TriggerSource"))->ToString().c_str());
            if (config_.triggerSource != QStringLiteral("Software"))
                config_.fallingEdge = GenApi::CEnumerationPtr(nodes.GetNode("TriggerActivation"))->ToString() == "FallingEdge";
        }
        emit cameraSettings(config_);
    }

    void restoreConfiguration(const CameraConfiguration& previous, const QString& error) {
        // If rollback itself fails, run() still closes the camera rather than
        // reporting partially written settings as ready.
        apply(previous);
        if (preview_) startGrabbing();
        emit logMessage(QStringLiteral("相机参数未应用，已恢复上次参数并保留连接：") + error);
    }

    void startGrabbing() {
        if (!camera_->IsGrabbing())
            camera_->StartGrabbing(Pylon::GrabStrategy_LatestImageOnly, Pylon::GrabLoop_ProvidedByUser);
        timer_->start();
    }

    void executeSoftwareTrigger() {
        require(camera_->WaitForFrameTriggerReady(200, Pylon::TimeoutHandling_Return), "Camera not ready for software trigger.");
        camera_->ExecuteSoftwareTrigger();
    }

    void close() noexcept {
        if (timer_) timer_->stop();
        pendingPath_.clear();
        preview_ = false;
        try {
            if (camera_) { camera_->StopGrabbing(); camera_->Close(); }
        } catch (...) { /* SDK cleanup is best effort after disconnection. */ }
        camera_.reset();
    }

    void run(const std::function<void()>& action) {
        emit cameraBusy(true);
        try { action(); }
        catch (const Pylon::GenericException& error) { fail(QString::fromUtf8(error.GetDescription())); }
        catch (const std::exception& error) { fail(QString::fromUtf8(error.what())); }
        emit cameraState(camera_ && camera_->IsOpen(), preview_, !pendingPath_.isEmpty());
        emit cameraBusy(false);
    }

    void fail(const QString& error) {
        // Partial parameter writes must not leave a camera reported as ready.
        close();
        emit logMessage(QStringLiteral("相机操作失败，已释放连接：") + error);
    }

    void poll() {
        try {
            connected();
            require(!camera_->IsCameraDeviceRemoved(), "Camera was disconnected.");
            Pylon::CGrabResultPtr result;
            if (camera_->RetrieveResult(0, result, Pylon::TimeoutHandling_Return)) {
                require(result && result->GrabSucceeded(), "Camera grab failed.");
                require(result->GetPixelType() == Pylon::PixelType_Mono8, "Expected Mono8 image.");
                const QImage view(static_cast<const uchar*>(result->GetBuffer()),
                    static_cast<int>(result->GetWidth()), static_cast<int>(result->GetHeight()),
                    static_cast<qsizetype>(result->GetWidth() + result->GetPaddingX()), QImage::Format_Grayscale8);
                if (!pendingPath_.isEmpty()) {
                    const auto path = pendingPath_;
                    QSaveFile file(path);
                    require(file.open(QIODevice::WriteOnly), "Cannot open image output file.");
                    require(view.save(&file, "BMP") && file.commit(), "Failed to save BMP atomically.");
                    pendingPath_.clear();
                    emit imageSaved(path);
                    emit logMessage(QStringLiteral("已保存原始单帧图像：") + path);
                    emit cameraState(true, preview_, false);
                }
                if (!frameQueued_ && displayClock_.elapsed() >= 100) {
                    // Bound the GUI frame queue and copy out of the SDK buffer.
                    frameQueued_ = true;
                    displayClock_.restart();
                    emit previewImage(view.scaled(1024, 750, Qt::KeepAspectRatio, Qt::FastTransformation).copy());
                }
            }
            if (!pendingPath_.isEmpty() && captureWait_.elapsed() > 5000) {
                pendingPath_.clear();
                emit logMessage(QStringLiteral("单帧采集超时：5 秒内无新图像。请检查触发源及投影输出。"));
                emit cameraState(true, preview_, false);
            }
            if (!preview_ && pendingPath_.isEmpty()) { camera_->StopGrabbing(); timer_->stop(); }
        } catch (const Pylon::GenericException& error) {
            fail(QString::fromUtf8(error.GetDescription()));
            emit cameraState(false, false, false);
        } catch (const std::exception& error) {
            fail(QString::fromUtf8(error.what()));
            emit cameraState(false, false, false);
        }
    }

    std::unique_ptr<Pylon::CBaslerUsbInstantCamera> camera_;
    QTimer* timer_ = nullptr;
    CameraConfiguration config_;
    bool initialized_ = false, preview_ = false, frameQueued_ = false;
    QString pendingPath_;
    QElapsedTimer displayClock_, captureWait_;
};

class ProjectorWorker final : public QObject {
    Q_OBJECT
public:
    void connectDevice(bool trigger) {
        run([&] {
            require(!connected_, "Projector is already connected.");
            emit logMessage(QStringLiteral("投影仪连接 1/5：打开 Cypress USB-I2C；请先退出官方 GUI。"));
            InitConnectionAndCommandLayer();
            checkI2c(CYPRESS_I2C_IsConnected(), "Cannot connect to projector USB-I2C bridge");
            emit logMessage(QStringLiteral("投影仪连接 2/5：申请 I2C 总线，等待 GPIO6 授权。"));
            checkI2c(CYPRESS_I2C_RequestI2CBusAccess(), "Cannot acquire projector I2C bus");
            busOwned_ = true;
            emit logMessage(QStringLiteral("投影仪连接 3/5：验证 DLPC3478 编号及 I2C 回读时序。"));
            require(ConfigureDlpReadTiming([](const char* message, void* context) {
                auto* worker = static_cast<ProjectorWorker*>(context);
                emit worker->logMessage(QString::fromUtf8(message));
            }, this), "No verified I2C read timing; see preceding probe logs.");
            connected_ = true;
            emit logMessage(QStringLiteral("投影仪连接 4/5：停止旧序列并加载闪存图案表。"));
            stop();
            DLPC34XX_PatternOrderTableEntry_s entry{};
            checkDlp(DLPC34XX_WritePatternOrderTableEntry(DLPC34XX_WC_RELOAD_FROM_FLASH, &entry), "Load flash pattern table");
            emit logMessage(QStringLiteral("投影仪连接 5/5：设置并回读 Trigger Out 2。"));
            triggerOutput(trigger);
            emit logMessage(QStringLiteral("投影仪已连接：DLP3010 / DLPC3478，已加载现有闪存图案表。"));
        });
    }

    void disconnectDevice() { run([this] { close(); emit logMessage(QStringLiteral("投影仪已释放。")); }); }
    void triggerOutput(bool enabled) {
        require(connected_, "Projector is not connected.");
        checkDlp(DLPC34XX_WriteTriggerOutConfiguration(DLPC34XX_TT_TRIGGER2,
            enabled ? DLPC34XX_TE_ENABLE : DLPC34XX_TE_DISABLE, DLPC34XX_TI_NOT_INVERTED, 0), "Set Trigger Out 2");
        DLPC34XX_TriggerEnable_e actual{};
        DLPC34XX_TriggerInversion_e inversion{};
        int32_t delay = 0;
        checkDlp(DLPC34XX_ReadTriggerOutConfiguration(DLPC34XX_TT_TRIGGER2, &actual, &inversion, &delay), "Read Trigger Out 2");
        require((actual == DLPC34XX_TE_ENABLE) == enabled, "Trigger Out 2 readback differs.");
        trigger_ = enabled;
    }
    void configureTrigger(bool enabled) { run([&] { triggerOutput(enabled); }); }

    void project(bool repeat) {
        run([&] {
            require(connected_, "Projector is not connected.");
            checkDlp(DLPC34XX_WriteInternalPatternControl(DLPC34XX_PC_STOP, 0), "Stop old pattern sequence");
            PreparePatternProjection();
            DLPC34XX_OperatingMode_e mode{};
            checkDlp(DLPC34XX_ReadOperatingModeSelect(&mode), "Read pattern mode");
            require(mode == DLPC34XX_OM_SENS_INTERNAL_PATTERN, "Projector pattern mode readback differs.");
            checkDlp(DLPC34XX_WriteInternalPatternControl(DLPC34XX_PC_START, repeat ? 0xff : 0), "Start pattern sequence");
            projecting_ = true;
            emit projectorProjectionState(true);
            emit logMessage(repeat ? QStringLiteral("连续投影启动命令已发送。") : QStringLiteral("单次投影启动命令已发送。"));
        });
    }
    void stopProjection() { run([this] { require(connected_, "Projector is not connected."); stop(); }); }
    void readLedCurrents() {
        if (!connected_) {
            emit projectorLedCurrentReadback(false, 0, 0, 0, QStringLiteral("请先连接投影仪。"));
            return;
        }
        uint16_t red = 0, green = 0, blue = 0;
        QString error;
        const bool success = run([&] {
            checkDlp(DLPC34XX_ReadRgbLedCurrent(&red, &green, &blue), "Read RGB LED currents");
        }, &error);
        emit projectorLedCurrentReadback(success,
            qRound(LedCurrentIdacToMilliAmps(red)),
            qRound(LedCurrentIdacToMilliAmps(green)),
            qRound(LedCurrentIdacToMilliAmps(blue)),
            success ? QStringLiteral("已读取 RGB 电流回读值。") : error);
    }
    void setLedCurrent(int channel, int milliAmps) {
        if (!connected_) {
            emit projectorLedCurrentWriteback(false, false, channel, milliAmps, 0, 0, 0,
                                               QStringLiteral("请先连接投影仪。"));
            return;
        }
        if (projecting_) {
            emit projectorLedCurrentWriteback(false, false, channel, milliAmps, 0, 0, 0,
                QStringLiteral("投影已启动，请先停止投影再写入 LED 电流。"));
            return;
        }
        if (channel < 0 || channel > 2 || milliAmps < 305 || milliAmps > 2500) {
            emit projectorLedCurrentWriteback(false, false, channel, milliAmps, 0, 0, 0,
                QStringLiteral("通道或电流值无效；LED 每路电流范围为 305–2500 mA，最低有效值为 305 mA。"));
            return;
        }

        uint16_t red = 0, green = 0, blue = 0;
        QString error;
        bool success = true;
        bool haveCurrentReadback = false;
        emit projectorBusy(true);
        try {
            const uint16_t requestedCode = LedCurrentMilliAmpsToIdac(static_cast<float>(milliAmps));
            checkDlp(ApplyLedCurrentChannelMilliAmps(static_cast<uint8_t>(channel),
                                                      static_cast<float>(milliAmps)),
                     "Apply RGB LED channel current");
            uint16_t actualCode = 0;
            for (int attempt = 0; attempt < 5; ++attempt) {
                if (attempt > 0) QThread::msleep(20);
                checkDlp(DLPC34XX_ReadRgbLedCurrent(&red, &green, &blue),
                         "Verify RGB LED currents");
                haveCurrentReadback = true;
                actualCode = channel == 0 ? red : channel == 1 ? green : blue;
                if (qAbs(static_cast<int>(actualCode) - static_cast<int>(requestedCode)) <= 1)
                    break;
            }
            if (qAbs(static_cast<int>(actualCode) - static_cast<int>(requestedCode)) > 1) {
                success = false;
                error = QStringLiteral("请求 %1 mA（IDAC=%2），回读 %3 mA（IDAC=%4）；未通过验证。")
                    .arg(milliAmps).arg(requestedCode)
                    .arg(qRound(LedCurrentIdacToMilliAmps(actualCode))).arg(actualCode);
            }
        } catch (const std::exception& exception) {
            success = false;
            error = QString::fromUtf8(exception.what());
        }

        if (!success) {
            emit logMessage(QStringLiteral("LED 电流设置未通过：") + error);
            if (!haveCurrentReadback) {
                DLPC34XX_ControllerDeviceId_e id = static_cast<DLPC34XX_ControllerDeviceId_e>(0);
                if (DLPC34XX_ReadControllerDeviceId(&id) != 0 ||
                    id != DLPC34XX_CDI_DLPC3478) {
                    emit logMessage(QStringLiteral("控制器回读也失败，释放投影仪连接。"));
                    close();
                } else {
                    emit logMessage(QStringLiteral("控制器仍可响应，保留投影仪连接。"));
                    uint16_t probeRed = 0, probeGreen = 0, probeBlue = 0;
                    if (DLPC34XX_ReadRgbLedCurrent(&probeRed, &probeGreen, &probeBlue) == 0) {
                        red = probeRed;
                        green = probeGreen;
                        blue = probeBlue;
                        haveCurrentReadback = true;
                    }
                }
            } else {
                emit logMessage(QStringLiteral("控制器回读正常，保留投影仪连接。"));
            }
        }
        emit projectorState(connected_, trigger_);
        emit projectorBusy(false);
        emit projectorLedCurrentWriteback(success, haveCurrentReadback, channel, milliAmps,
            qRound(LedCurrentIdacToMilliAmps(red)),
            qRound(LedCurrentIdacToMilliAmps(green)),
            qRound(LedCurrentIdacToMilliAmps(blue)),
            success ? QStringLiteral("设置完成，已回读确认。") : error);
    }
    void shutdown() { close(); }

signals:
    void logMessage(const QString&);
    void projectorState(bool connected, bool triggerOut2);
    void projectorBusy(bool);
    void projectorProjectionState(bool active);
    void projectorLedCurrentReadback(bool success, int redMa, int greenMa, int blueMa,
                                     const QString& message);
    void projectorLedCurrentWriteback(bool success, bool readbackAvailable,
                                      int channel, int requestedMa,
                                      int redMa, int greenMa, int blueMa,
                                      const QString& message);

private:
    void stop() {
        checkDlp(DLPC34XX_WriteInternalPatternControl(DLPC34XX_PC_STOP, 0), "Stop patterns");
        checkDlp(DLPC34XX_WriteOperatingModeSelect(DLPC34XX_OM_SPLASH_SCREEN), "Select splash mode");
        checkDlp(DLPC34XX_WriteRgbLedCurrent(0, 0, 0), "Disable LEDs");
        checkDlp(DLPC34XX_WriteRgbLedEnable(false, false, false), "Disable RGB LED outputs");
        projecting_ = false;
        emit projectorProjectionState(false);
        emit logMessage(QStringLiteral("停止投影及关闭 LED 命令已发送。"));
    }

    void close() noexcept {
        if (busOwned_) {
            // Try all cleanup commands even when an earlier command failed.
            DLPC34XX_WriteInternalPatternControl(DLPC34XX_PC_STOP, 0);
            DLPC34XX_WriteRgbLedCurrent(0, 0, 0);
            DLPC34XX_WriteRgbLedEnable(false, false, false);
            DLPC34XX_WriteTriggerOutConfiguration(DLPC34XX_TT_TRIGGER2, DLPC34XX_TE_DISABLE, DLPC34XX_TI_NOT_INVERTED, 0);
        }
        if (!CYPRESS_I2C_Disconnect()) emit logMessage(QStringLiteral("投影仪清理失败，请检查设备连接和投影状态。"));
        connected_ = busOwned_ = trigger_ = false;
        if (projecting_) emit projectorProjectionState(false);
        projecting_ = false;
    }

    bool run(const std::function<void()>& action, QString* failure = nullptr) {
        emit projectorBusy(true);
        bool success = true;
        try { action(); }
        catch (const std::exception& error) {
            success = false;
            const QString message = QString::fromUtf8(error.what());
            if (failure) *failure = message;
            emit logMessage(QStringLiteral("投影仪操作失败：") + message);
            close();
        }
        emit projectorState(connected_, trigger_);
        emit projectorBusy(false);
        return success;
    }
    bool connected_ = false, busOwned_ = false, trigger_ = false, projecting_ = false;
};

class PlatformWorker final : public QObject {
    Q_OBJECT
public:
    void enumerate() {
        QStringList ports;
        for (const auto& info : QSerialPortInfo::availablePorts()) ports << info.portName();
        emit portList(ports);
    }

    void open(const SerialConfiguration& config) {
        initialize();
        if (serial_->isOpen()) { emit logMessage(QStringLiteral("串口已打开。")); return; }
        if (config.port.isEmpty()) { emit logMessage(QStringLiteral("请选择串口。")); return; }
        serial_->setPortName(config.port);
        const auto stops = config.stopBitsIndex == 2 ? QSerialPort::TwoStop :
            config.stopBitsIndex == 1 ? QSerialPort::OneAndHalfStop : QSerialPort::OneStop;
        const auto parity = config.parityIndex == 1 ? QSerialPort::OddParity :
            config.parityIndex == 2 ? QSerialPort::EvenParity : QSerialPort::NoParity;
        const bool configured = serial_->setBaudRate(config.baud) &&
            serial_->setDataBits(static_cast<QSerialPort::DataBits>(config.dataBits)) &&
            serial_->setStopBits(stops) && serial_->setParity(parity) &&
            serial_->setFlowControl(QSerialPort::NoFlowControl);
        if (!configured || !serial_->open(QIODevice::ReadWrite)) {
            emit logMessage(QStringLiteral("打开串口失败：") + serial_->errorString());
        } else {
            serial_->setDataTerminalReady(false);
            serial_->setRequestToSend(false);
            emit logMessage(QStringLiteral("串口已打开：%1，%2 baud；尚未发送运动指令。").arg(config.port).arg(config.baud));
        }
        emit serialState(serial_->isOpen(), moving_);
    }

    void movePan(int speed, int durationMs) {
        if (!ready()) return;
        if (moving_) { emit logMessage(QStringLiteral("云台正在运动，请先停止。")); return; }
        if (speed == 0 || durationMs < 1 || durationMs > 60000) {
            emit logMessage(QStringLiteral("云台运动参数无效。")); return;
        }
        if (send(speed, tilt_)) {
            moving_ = true;
            timer_->start(durationMs);
            emit serialState(true, true);
            emit logMessage(QStringLiteral("云台速度 %1，持续 %2 ms；到时自动发送停止指令。").arg(speed).arg(durationMs));
        }
    }

    void moveTilt(int angle) {
        if (!ready()) return;
        if (moving_) { emit logMessage(QStringLiteral("请先停止云台，再修改摇臂角度。")); return; }
        if (send(0, angle)) { tilt_ = angle; emit tiltCommanded(angle); }
    }

    void stopPan() {
        if (!ready()) return;
        timer_->stop();
        const bool stopped = send(0, tilt_);
        moving_ = false;
        emit serialState(serial_->isOpen(), false);
        if (stopped) emit logMessage(QStringLiteral("云台停止指令已发送；摇臂保持最后下发角度。"));
    }

    void close() {
        if (closing_) return;
        closing_ = true;
        if (timer_) timer_->stop();
        if (serial_ && serial_->isOpen()) {
            // No movement is sent merely by opening a port. If the user has sent
            // a command, stop PAN before releasing it; never reset the tilt arm.
            if (commanded_) {
                const auto frame = platformCommandFrame(0, tilt_);
                if (serial_->write(frame) != frame.size() ||
                    (serial_->bytesToWrite() && !serial_->waitForBytesWritten(300)))
                    emit logMessage(QStringLiteral("关闭前停止指令发送失败，请检查平台。"));
            }
            serial_->close();
        }
        commanded_ = moving_ = false;
        closing_ = false;
        emit serialState(false, false);
    }

    void shutdown() {
        close();
        delete timer_;
        timer_ = nullptr;
        delete serial_;
        serial_ = nullptr;
    }

signals:
    void logMessage(const QString&);
    void portList(const QStringList&);
    void serialState(bool connected, bool moving);
    void serialReceived(const QByteArray&);
    void tiltCommanded(int angle);

private:
    void initialize() {
        if (serial_) return;
        serial_ = new QSerialPort(this);
        serial_->setReadBufferSize(65536);
        timer_ = new QTimer(this);
        timer_->setTimerType(Qt::PreciseTimer);
        timer_->setSingleShot(true);
        connect(timer_, &QTimer::timeout, this, &PlatformWorker::stopPan);
        connect(serial_, &QSerialPort::readyRead, this, [this] { emit serialReceived(serial_->readAll()); });
        connect(serial_, &QSerialPort::errorOccurred, this, [this](QSerialPort::SerialPortError error) {
            if (closing_ || error == QSerialPort::NoError || !serial_->isOpen()) return;
            emit logMessage(QStringLiteral("串口错误：") + serial_->errorString());
            if (error == QSerialPort::ResourceError || error == QSerialPort::WriteError || error == QSerialPort::ReadError) {
                close();
            }
        }, Qt::QueuedConnection);
    }

    bool ready() {
        if (serial_ && serial_->isOpen()) return true;
        emit logMessage(QStringLiteral("串口未打开，未发送运动指令。"));
        emit serialState(false, false);
        return false;
    }

    bool send(int speed, int angle) {
        try {
            const auto frame = platformCommandFrame(speed, angle);
            commanded_ = true;
            if (serial_->write(frame) != frame.size()) {
                emit logMessage(QStringLiteral("平台指令发送失败：") + serial_->errorString());
                close();
                return false;
            }
            emit logMessage(QStringLiteral("平台 TX：") + QString::fromLatin1(frame.toHex(' ').toUpper()));
            return true;
        } catch (const std::exception& error) {
            emit logMessage(QString::fromUtf8(error.what()));
            return false;
        }
    }
    QSerialPort* serial_ = nullptr;
    QTimer* timer_ = nullptr;
    int tilt_ = 90;
    bool moving_ = false, commanded_ = false, closing_ = false;
};

HardwareBackend::HardwareBackend(QObject* parent) : QObject(parent) {
    qRegisterMetaType<CameraConfiguration>();
    camera_ = new CameraWorker;
    projector_ = new ProjectorWorker;
    platform_ = new PlatformWorker;
    camera_->moveToThread(&cameraThread_);
    projector_->moveToThread(&projectorThread_);
    platform_->moveToThread(&platformThread_);
    connect(camera_, &CameraWorker::logMessage, this, &HardwareBackend::logMessage);
    connect(camera_, &CameraWorker::cameraList, this, &HardwareBackend::cameraList);
    connect(camera_, &CameraWorker::cameraState, this, &HardwareBackend::cameraState);
connect(camera_, &CameraWorker::cameraSettings, this, &HardwareBackend::cameraSettings);
    connect(camera_, &CameraWorker::cameraConfigurationWriteback, this,
        &HardwareBackend::cameraConfigurationWriteback);
    connect(camera_, &CameraWorker::cameraBusy, this, &HardwareBackend::cameraBusy);
    connect(camera_, &CameraWorker::imageSaved, this, &HardwareBackend::imageSaved);
    connect(camera_, &CameraWorker::previewImage, this, [this](const QImage& image) {
        emit previewImage(image);
        if (!stopped_) QMetaObject::invokeMethod(camera_, [this] { camera_->releasePreview(); });
    });
    connect(projector_, &ProjectorWorker::logMessage, this, &HardwareBackend::logMessage);
    connect(projector_, &ProjectorWorker::projectorState, this, &HardwareBackend::projectorState);
    connect(projector_, &ProjectorWorker::projectorBusy, this, &HardwareBackend::projectorBusy);
    connect(projector_, &ProjectorWorker::projectorProjectionState, this, &HardwareBackend::projectorProjectionState);
    connect(projector_, &ProjectorWorker::projectorLedCurrentReadback, this,
            &HardwareBackend::projectorLedCurrentReadback);
    connect(projector_, &ProjectorWorker::projectorLedCurrentWriteback, this,
            &HardwareBackend::projectorLedCurrentWriteback);
    connect(platform_, &PlatformWorker::logMessage, this, &HardwareBackend::logMessage);
    connect(platform_, &PlatformWorker::portList, this, &HardwareBackend::portList);
    connect(platform_, &PlatformWorker::serialState, this, &HardwareBackend::serialState);
    connect(platform_, &PlatformWorker::serialReceived, this, &HardwareBackend::serialReceived);
    connect(platform_, &PlatformWorker::tiltCommanded, this, &HardwareBackend::tiltCommanded);
    cameraThread_.setObjectName(QStringLiteral("camera-sdk"));
    projectorThread_.setObjectName(QStringLiteral("projector-i2c"));
    platformThread_.setObjectName(QStringLiteral("platform-serial"));
    cameraThread_.start(); projectorThread_.start(); platformThread_.start();
}

HardwareBackend::~HardwareBackend() { shutdown(); }

void HardwareBackend::shutdown() {
    if (stopped_) return;
    stopped_ = true;
    // Queue all cleanup in parallel so camera/I2C delays cannot delay PAN stop.
    auto* platform = platform_;
    auto* camera = camera_;
    auto* projector = projector_;
    QMetaObject::invokeMethod(platform, [this, platform] {
        platform->shutdown();
        delete platform;
        platform_ = nullptr;
        platformThread_.quit();
    });
    QMetaObject::invokeMethod(camera, [this, camera] {
        camera->shutdown();
        delete camera;
        camera_ = nullptr;
        cameraThread_.quit();
    });
    QMetaObject::invokeMethod(projector, [this, projector] {
        projector->shutdown();
        delete projector;
        projector_ = nullptr;
        projectorThread_.quit();
    });
    platformThread_.wait(); cameraThread_.wait(); projectorThread_.wait();
}

void HardwareBackend::refreshCameras() { if (!stopped_) QMetaObject::invokeMethod(camera_, [this] { camera_->enumerate(); }); }
void HardwareBackend::connectCamera(const QString& serial, const CameraConfiguration& config) {
    if (!stopped_) QMetaObject::invokeMethod(camera_, [this, serial, config] { camera_->connectDevice(serial, config); });
}
void HardwareBackend::disconnectCamera() { if (!stopped_) QMetaObject::invokeMethod(camera_, [this] { camera_->disconnectDevice(); }); }
void HardwareBackend::configureCamera(const CameraConfiguration& config) {
    if (!stopped_) QMetaObject::invokeMethod(camera_, [this, config] { camera_->configure(config); });
}
void HardwareBackend::setPreview(bool enabled) { if (!stopped_) QMetaObject::invokeMethod(camera_, [this, enabled] { camera_->preview(enabled); }); }
void HardwareBackend::captureImage(const QString& path) { if (!stopped_) QMetaObject::invokeMethod(camera_, [this, path] { camera_->capture(path); }); }
void HardwareBackend::softwareTrigger() { if (!stopped_) QMetaObject::invokeMethod(camera_, [this] { camera_->trigger(); }); }
void HardwareBackend::connectProjector(bool trigger) { if (!stopped_) QMetaObject::invokeMethod(projector_, [this, trigger] { projector_->connectDevice(trigger); }); }
void HardwareBackend::disconnectProjector() { if (!stopped_) QMetaObject::invokeMethod(projector_, [this] { projector_->disconnectDevice(); }); }
void HardwareBackend::setProjectorTrigger(bool enabled) { if (!stopped_) QMetaObject::invokeMethod(projector_, [this, enabled] { projector_->configureTrigger(enabled); }); }
void HardwareBackend::project(bool repeat) { if (!stopped_) QMetaObject::invokeMethod(projector_, [this, repeat] { projector_->project(repeat); }); }
void HardwareBackend::stopProjection() { if (!stopped_) QMetaObject::invokeMethod(projector_, [this] { projector_->stopProjection(); }); }
void HardwareBackend::readProjectorLedCurrents() {
    if (!stopped_) QMetaObject::invokeMethod(projector_, [this] { projector_->readLedCurrents(); });
}
void HardwareBackend::setProjectorLedCurrent(int channel, int milliAmps) {
    if (!stopped_) QMetaObject::invokeMethod(projector_, [this, channel, milliAmps] {
        projector_->setLedCurrent(channel, milliAmps);
    });
}
void HardwareBackend::refreshPorts() { if (!stopped_) QMetaObject::invokeMethod(platform_, [this] { platform_->enumerate(); }); }
void HardwareBackend::openSerial(const SerialConfiguration& config) { if (!stopped_) QMetaObject::invokeMethod(platform_, [this, config] { platform_->open(config); }); }
void HardwareBackend::closeSerial() { if (!stopped_) QMetaObject::invokeMethod(platform_, [this] { platform_->close(); }); }
void HardwareBackend::movePan(int speed, int durationMs) { if (!stopped_) QMetaObject::invokeMethod(platform_, [this, speed, durationMs] { platform_->movePan(speed, durationMs); }); }
void HardwareBackend::moveTilt(int angle) { if (!stopped_) QMetaObject::invokeMethod(platform_, [this, angle] { platform_->moveTilt(angle); }); }
void HardwareBackend::stopPan() { if (!stopped_) QMetaObject::invokeMethod(platform_, [this] { platform_->stopPan(); }); }

#include "hardware_backend.moc"
