#pragma once
#include <memory>
namespace gui_task_paths { struct SingleCaptureStorage; }

#include <QMainWindow>
#include <QHash>
#include <QImage>
#include <QProcess>
#include <QSet>
#include <QString>
#include "hardware_backend.h"
#include "hardware_protocol.h"
#include "host_progress.h"

class PointCloudPreviewDialog;
struct CleanupExport;
template<class T> class QFutureWatcher;
class MeshPage;
class MeasurementPage;
class LedCurrentDialog;
class MobileConnectionDialog;

namespace Ui {
class MainWindow;
}

class QCloseEvent;
class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QSpinBox;
class QWidget;

class MainWindow final : public QMainWindow {
    Q_OBJECT

public:
    explicit MainWindow(QWidget* parent = nullptr);
    ~MainWindow() override;

    // Connect the successful reconstruction signal to this method to open its PLY automatically.
    void showPointCloudPreview(const QString& filePath);
    void setGroupPointCloudPath(int groupNumber, const QString& filePath);
    void setCameraPreviewImage(const QImage& image);

private:
    enum class TaskKind {
        None, CaptureSingleGroup, CaptureRotary, Demo, RebuildSingleGroup,
        RebuildRotary, CaptureAndRebuildSingle, CaptureAndRebuildRotary
    };
    enum class TaskPhase { None, Running, Capturing, Reconstructing };

    void appendLog(const QString& message);
    void connectTaskBackend();
    void startTask(TaskKind task);
    void launchTaskProcess(const QString& program, const QStringList& arguments,
                           TaskPhase phase);
    void consumeTaskOutput(bool standardError);
    void handleTaskFinished(int exitCode, QProcess::ExitStatus exitStatus);
    void requestStopTask();
    void waitForHardwareRelease(int attemptsLeft);
    void updateTaskControls();
    void publishTaskOutputs(bool complete);
    void previewCompletedCloud(const QString& path, bool merged);
    void updateMobilePublication();
    void updateMobileProgress();
    void resetStageProgressTracking();
    int registeredEffectiveCount() const;
    void refreshLivePointCloud(const QString& path);
    void updateGroupStatus(int groupNumber, int column, const QString& status);
    void chooseDirectory(const QString& title, class QLineEdit* target);
void saveSettings();
    bool persistCurrentSettings(QString* error = nullptr);
    void loadSettings();
    void rebuildGroupStatusTable();
    void openGroupPointCloud(int groupNumber);
void updateScanSchedule();
    void buildParameterPage();
    void applyCameraParameter(int exposureKind);
    void applyLedCurrentParameter();
    void applyServoParameters();
    void applyReconstructionParameters();
    void applyIcpParameters();
    void syncParameterControlsToHardwarePage();
    void setParameterCurrent(const QString& key, const QString& value);
    void setParameterFeedback(const QString& section, const QString& message, bool success);
    void appendReconstructionOptions(QStringList& result, bool singleFrame) const;
    void updateCameraPreviewImage();
    void connectHardwareBackend();
    void updateHardwareControls();
    CameraConfiguration cameraConfiguration() const;
    bool eventFilter(QObject* watched, QEvent* event) override;
    void closeEvent(QCloseEvent* event) override;

    Ui::MainWindow* ui_ = nullptr;
    PointCloudPreviewDialog* pointCloudPreview_ = nullptr;
    QFutureWatcher<CleanupExport>* cleanupWatcher_ = nullptr;
    bool cleanupPending_ = false;
    MeshPage* meshPage_ = nullptr;
    MobileConnectionDialog* mobileDialog_ = nullptr;
    QString latestPublishCloud_;
    qint64 latestPublishStarted_ = 0;
    MeasurementPage* measurementPage_ = nullptr;
LedCurrentDialog* ledCurrentDialog_ = nullptr;
    QWidget* parameterPage_ = nullptr;
    QSpinBox* parameterSingleExposureSpin_ = nullptr;
    QSpinBox* parameterMultiExposureSpin_ = nullptr;
    QComboBox* parameterTriggerSourceCombo_ = nullptr;
    QSpinBox* parameterLedCurrentSpin_ = nullptr;
    QSpinBox* parameterPanSpeedSpin_ = nullptr;
    QSpinBox* parameterPanDurationSpin_ = nullptr;
    QSpinBox* parameterArmTiltOffsetSpin_ = nullptr;
    QDoubleSpinBox* parameterSingleDepthMinSpin_ = nullptr;
    QDoubleSpinBox* parameterSingleDepthMaxSpin_ = nullptr;
    QDoubleSpinBox* parameterMultiDepthMinSpin_ = nullptr;
    QDoubleSpinBox* parameterMultiDepthMaxSpin_ = nullptr;
    QDoubleSpinBox* parameterPointVoxelSpin_ = nullptr;
    QCheckBox* parameterStatisticalFilterCheck_ = nullptr;
    QSpinBox* parameterStatisticalNeighborsSpin_ = nullptr;
    QDoubleSpinBox* parameterStatisticalStdSpin_ = nullptr;
    QDoubleSpinBox* parameterIcpVoxelSpin_ = nullptr;
    QDoubleSpinBox* parameterMinimumOverlapSpin_ = nullptr;
    QDoubleSpinBox* parameterMaximumRmseSpin_ = nullptr;
    QSpinBox* parameterCandidateThreadsSpin_ = nullptr;
    QDoubleSpinBox* parameterFusionVoxelSpin_ = nullptr;
    QComboBox* parameterRegistrationModeCombo_ = nullptr;
    QCheckBox* parameterFusionStatisticalFilterCheck_ = nullptr;
    QCheckBox* parameterT16VisibilityCheck_ = nullptr;
    QCheckBox* parameterAutoCleanupCheck_ = nullptr;
    class QLineEdit* parameterEmptyReferenceEdit_ = nullptr;
    QHash<QString, class QLabel*> parameterCurrentLabels_;
    QHash<QString, class QLabel*> parameterFeedbackLabels_;
    QHash<int, QString> groupPointCloudPaths_;
    QHash<int, qint64> groupStartTimes_;
    QImage cameraPreviewImage_;
    HardwareBackend* hardware_ = nullptr;
    QProcess* taskProcess_ = nullptr;
    TaskKind taskKind_ = TaskKind::None;
    TaskPhase taskPhase_ = TaskPhase::None;
    QString taskName_;
    HostProgress hostProgress_;
    QString taskProgram_;
    QStringList taskArguments_;
    QString postCaptureProgram_;
    QStringList postCaptureArguments_;
    QString taskInputDirectory_;
    std::unique_ptr<gui_task_paths::SingleCaptureStorage> taskSingleCaptureStorage_;
    QString taskGroupName_;
    QString taskOutputDirectory_;
    QString taskCancelFile_;
    QString processStdoutBuffer_, processStderrBuffer_;
    bool taskUsesHardware_ = false;
    bool taskDiscardCaptureImages_ = false;
    bool pendingTaskStart_ = false;
    bool stopRequested_ = false;
    int currentProgressGroup_ = 0;
    int currentProgressTotal_ = 0;
    int reconstructedCount_ = 0;
    int taskExpectedGroupCount_ = 0;
    QSet<int> capturedDoneGroups_, reconstructedDoneGroups_, registeredDoneGroups_, skippedStageGroups_;
    int captureTotal_ = 0, reconstructTotal_ = 0, registerTotal_ = 0;
    int captureCurrentGroup_ = 0, reconstructCurrentGroup_ = 0, registerCurrentGroup_ = 0;
    bool captureStageDone_ = false, reconstructStageDone_ = false, registerStageDone_ = false;
    int hardwareReleaseAttempts_ = 0;
    SerialReceiveDecoder serialDecoder_;
    bool cameraConnected_ = false, previewRunning_ = false, capturingImage_ = false;
    bool triggerDelayWritable_ = false;
    bool cameraBusy_ = false, projectorConnected_ = false, projectorBusy_ = false;
    bool projectorProjectionActive_ = false;
bool stageConnected_ = false, panMoving_ = false, loadingSettings_ = false;
    int pendingCameraParameter_ = 0;
    int pendingLedParameterChannel_ = 0;
    bool applyingParameterLed_ = false;
};
