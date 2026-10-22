#pragma once

#include <QObject>
#include <QImage>
#include <QStringList>
#include <QThread>

struct CameraConfiguration {
    double exposureUs = 10000;
    bool triggerEnabled = false;
    QString triggerSource = QStringLiteral("Line1");
    bool fallingEdge = false;
    double triggerDelayUs = 0;
    // SDK readback only; never trust UI preferences for camera capabilities.
    bool triggerDelayWritable = false;
    double triggerDelayMinUs = 0, triggerDelayMaxUs = 0;
};
Q_DECLARE_METATYPE(CameraConfiguration)

struct SerialConfiguration {
    QString port;
    int baud = 115200;
    int dataBits = 8;
    int stopBitsIndex = 0;
    int parityIndex = 0;
};

class CameraWorker;
class ProjectorWorker;
class PlatformWorker;

// Workers own their SDK objects and timers. No device is opened or moved by
// construction; every hardware operation originates from an explicit UI action.
class HardwareBackend final : public QObject {
    Q_OBJECT
public:
    explicit HardwareBackend(QObject* parent = nullptr);
    ~HardwareBackend() override;
    void refreshCameras();
    void connectCamera(const QString& serial, const CameraConfiguration& config);
    void disconnectCamera();
    void configureCamera(const CameraConfiguration& config);
    void setPreview(bool enabled);
    void captureImage(const QString& path);
    void softwareTrigger();
    void connectProjector(bool triggerOut2);
    void disconnectProjector();
    void setProjectorTrigger(bool enabled);
    void project(bool repeat);
    void stopProjection();
    void readProjectorLedCurrents();
    void setProjectorLedCurrent(int channel, int milliAmps);
    void refreshPorts();
    void openSerial(const SerialConfiguration& config);
    void closeSerial();
    void movePan(int speed, int durationMs);
    void moveTilt(int angle);
    void stopPan();
    void shutdown();

signals:
    void logMessage(const QString& text);
    void cameraList(const QStringList& names, const QStringList& serials);
    void cameraState(bool connected, bool preview, bool capturing);
void cameraSettings(const CameraConfiguration& actual);
    void cameraConfigurationWriteback(bool success, const CameraConfiguration& actual,
                                      const QString& message);
    void cameraBusy(bool busy);
    void previewImage(const QImage& image);
    void imageSaved(const QString& path);
    void projectorState(bool connected, bool triggerOut2);
    void projectorBusy(bool busy);
    void projectorProjectionState(bool active);
    void projectorLedCurrentReadback(bool success, int redMa, int greenMa, int blueMa,
                                     const QString& message);
    void projectorLedCurrentWriteback(bool success, bool readbackAvailable,
                                      int channel, int requestedMa,
                                      int redMa, int greenMa, int blueMa,
                                      const QString& message);
    void portList(const QStringList& ports);
    void serialState(bool connected, bool moving);
    void serialReceived(const QByteArray& bytes);
    void tiltCommanded(int angle);

private:
    QThread cameraThread_, projectorThread_, platformThread_;
    CameraWorker* camera_ = nullptr;
    ProjectorWorker* projector_ = nullptr;
    PlatformWorker* platform_ = nullptr;
    bool stopped_ = false;
};
