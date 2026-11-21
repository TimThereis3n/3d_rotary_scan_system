#include "cloud_cleanup.h"
#include "led_current_dialog.h"
#include "main_window.h"
#include "mesh_page.h"
#include "measurement_page.h"
#include "point_cloud_data.h"
#include "point_cloud_preview.h"
#include "point_cloud_viewer.h"
#include "task_paths.h"
#include <QAbstractItemView>
#include <QApplication>
#include <QAction>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QDir>
#include <QDoubleSpinBox>
#include <QElapsedTimer>
#include <QFile>
#include <QFontDatabase>
#include <QFrame>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QIcon>
#include <QLabel>
#include <QKeyEvent>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPushButton>
#include <QRect>
#include <QSettings>
#include <QSpinBox>
#include <QTabWidget>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QThread>
#include <QToolButton>
#include <iostream>
#include <stdexcept>
#include <utility>
#include <cmath>
namespace {
void check(bool value, const char *reason) {
    if (!value)
        throw std::runtime_error(reason);
}
template <typename Predicate> bool waitFor(Predicate ready) {
    QElapsedTimer timer;
    timer.start();
    while (!ready() && timer.elapsed() < 15000) {
        QCoreApplication::processEvents();
        QThread::msleep(10);
    }
    return ready();
}
#ifdef _WIN32
void writeMockCleanupScene(const QString& path) {
    check(QDir().mkpath(QFileInfo(path).absolutePath()), "mock cleanup output directory");
    QFile file(path);
    check(file.open(QIODevice::WriteOnly), "mock cleanup cloud");
    QByteArray contents("ply\nformat ascii 1.0\nelement vertex 1802\n"
                        "property float x\nproperty float y\nproperty float z\nend_header\n");
    for (int x = -20; x <= 20; ++x)
        for (int z = 360; z <= 400; ++z)
            contents += QByteArray::number(x)+" 40 "+QByteArray::number(z)+'\n';
    for (int x = -5; x <= 5; ++x)
        for (int z = 375; z <= 385; ++z)
            contents += QByteArray::number(x)+" 15 "+QByteArray::number(z)+'\n';
    check(file.write(contents) == contents.size(), "write mock cleanup points");
}

// Runs only in an explicitly intercepted test child, never in a scan executable.
int simulateStorageBackend() {
    const QStringList arguments = QCoreApplication::arguments();
    const auto value = [&](const QString& option) {
        const int index = arguments.indexOf(option);
        check(index >= 0 && index + 1 < arguments.size(), "mock backend option");
        return arguments[index + 1];
    };
    const bool reconstruct = arguments.contains(QStringLiteral("--single-frame"));
    const QString output = value(QStringLiteral("--output"));
    if(!reconstruct && arguments.contains(QStringLiteral("--calibration"))) {
        QFile record(QDir(qEnvironmentVariable("RECON_GUI_STORAGE_TEST")).filePath(QStringLiteral("multiview.json")));
        check(record.open(QIODevice::WriteOnly),"mock multiview record");
        check(record.write(QJsonDocument(QJsonObject{{QStringLiteral("arguments"),QJsonArray::fromStringList(arguments)}}).toJson())>0,"mock multiview arguments");
        if (qEnvironmentVariableIsSet("RECON_GUI_PARTIAL_TEST")) {
            const QString partial = QDir(output).filePath(QStringLiteral("rotary_icp_partial.ply"));
            writeMockCleanupScene(partial);
            QFile report(QDir(output).filePath(QStringLiteral("scan_run.json")));
            check(report.open(QIODevice::WriteOnly), "mock partial scan report");
            const QJsonObject data{{QStringLiteral("finalized"),1}, {QStringLiteral("outputWritten"),1},
                {QStringLiteral("registeredCount"),1}, {QStringLiteral("unresolvedCount"),1},
                {QStringLiteral("finalPoints"),1802}, {QStringLiteral("finalPly"),partial}};
            check(report.write(QJsonDocument(data).toJson()) > 0, "write partial scan report");
            return 2;
        }
        writeMockCleanupScene(QDir(output).filePath(QStringLiteral("rotary_icp_merged.ply")));
        if (arguments.contains(QStringLiteral("--t16-visibility")))
            writeMockCleanupScene(QDir(output).filePath(QStringLiteral("rotary_icp_merged_cleaned.ply")));
        return 0;
    }
    const QString stage = reconstruct ? QStringLiteral("reconstruct") : QStringLiteral("capture");
    const QString input = reconstruct ? value(QStringLiteral("--input")) : output;
    const QString group = reconstruct ? value(QStringLiteral("--group")) : QStringLiteral("group_1");
    const QString directory = QDir(reconstruct ? input : output).filePath(group);
    if(reconstruct) {
        check(value(QStringLiteral("--pattern-set"))==QStringLiteral("t16-gc5"),"single reconstruction selects T16");
    } else if(!arguments.contains(QStringLiteral("--mode")) && !arguments.contains(QStringLiteral("--demo"))) {
        check(value(QStringLiteral("--gray-bits"))==QStringLiteral("5") &&
              value(QStringLiteral("--frame-order"))==QStringLiteral("grouped") &&
              value(QStringLiteral("--start-index"))==QStringLiteral("1") &&
              arguments.contains(QStringLiteral("--gui-group-names")),"single capture selects 16-frame grouped group_1");
    }
    if (!reconstruct) {
        check(QDir().mkpath(directory), "mock capture directory");
        for (const auto& name : gui_task_paths::requiredCaptureImageNames()) {
            QFile image(QDir(directory).filePath(name));
            check(image.open(QIODevice::WriteOnly) && image.write("capture fixture") > 0,
                  "mock capture image");
        }
    } else {
        check(gui_task_paths::containsCompleteCapture(directory), "mock reconstruction reads captured images");
        if (qEnvironmentVariable("RECON_GUI_STORAGE_TEST_FAIL") != QStringLiteral("reconstruct"))
            writeMockCleanupScene(QDir(output).filePath(
                QStringLiteral("group_pointclouds/%1_single_frame_postprocessed.ply").arg(group)));
        if (arguments.contains(QStringLiteral("--save-group-images"))) {
            const QString saved = QDir(output).filePath(QStringLiteral("group_images/") + group);
            check(QDir().mkpath(saved), "mock saved images directory");
            for (const auto& name : gui_task_paths::requiredCaptureImageNames())
                check(QFile::copy(QDir(directory).filePath(name), QDir(saved).filePath(name)),
                      "mock copy cannot overwrite or copy onto itself");
        }
    }
    QFile record(QDir(qEnvironmentVariable("RECON_GUI_STORAGE_TEST")).filePath(stage + QStringLiteral(".json")));
    check(record.open(QIODevice::WriteOnly), "mock process record");
    const QJsonObject details{{QStringLiteral("input"), input}, {QStringLiteral("output"), output},
                             {QStringLiteral("arguments"), QJsonArray::fromStringList(arguments)}};
    check(record.write(QJsonDocument(details).toJson()) > 0, "mock process record data");
    return qEnvironmentVariable("RECON_GUI_STORAGE_TEST_FAIL") == stage ? 1 : 0;
}

void checkSingleViewStorage() {
    QTemporaryDir fixture;
    check(fixture.isValid(), "single-view task storage fixture");
    qputenv("RECON_GUI_STORAGE_TEST", fixture.path().toUtf8());
    MainWindow window;
    auto* process = window.findChild<QProcess*>();
    check(process, "task backend process");
    const QString testProgram = QCoreApplication::applicationFilePath();
    process->setCreateProcessArgumentsModifier([testProgram](QProcess::CreateProcessArguments* arguments) {
        arguments->applicationName = reinterpret_cast<const wchar_t*>(testProgram.utf16());
        arguments->flags |= 0x08000000; // CREATE_NO_WINDOW; no hardware executable runs.
    });
    auto* retain = window.findChild<QCheckBox*>("retainCaptureImagesCheck");
    auto* captureOutput = window.findChild<QLineEdit*>("singleCaptureOutputEdit");
    auto* capture = window.findChild<QPushButton*>("singleCaptureReconstructButton");
    auto* rebuildInput = window.findChild<QLineEdit*>("rebuildGroupInputEdit");
    auto* rebuildOutput = window.findChild<QLineEdit*>("rebuildGroupOutputEdit");
    auto* rebuild = window.findChild<QPushButton*>("rebuildGroupButton");
    auto* cleanup = window.findChild<QCheckBox*>("parameterAutoCleanupCheck");
    auto* reference = window.findChild<QLineEdit*>("parameterEmptyReferenceEdit");
    auto* preview = window.findChild<PointCloudPreviewDialog*>("pointCloudPreviewPage");
    auto* previewPath = preview ? preview->findChild<QLineEdit*>("filePathEdit") : nullptr;
    auto* measurementLatest = window.findChild<QPushButton*>("measurementLatestButton");
    check(retain && captureOutput && capture && rebuildInput && rebuildOutput && rebuild,
          "single-view storage controls");
    check(cleanup && cleanup->isChecked() && reference && previewPath,
          "automatic cleanup is on by default");
    check(measurementLatest && !measurementLatest->isEnabled(),
          "measurement waits for the first reconstruction");
    const auto readRecord = [&](const QString& stage) {
        QFile file(fixture.filePath(stage + QStringLiteral(".json")));
        check(file.open(QIODevice::ReadOnly), "read intercepted backend record");
        return QJsonDocument::fromJson(file.readAll()).object();
    };
    for (const QString failure : {QString(), QStringLiteral("capture"), QStringLiteral("reconstruct")}) {
        qputenv("RECON_GUI_STORAGE_TEST_FAIL", failure.toUtf8());
        for (bool keep : {false, true}) {
            QFile::remove(fixture.filePath(QStringLiteral("capture.json")));
            QFile::remove(fixture.filePath(QStringLiteral("reconstruct.json")));
            const QString output = fixture.filePath(QStringLiteral("result_%1_%2").arg(failure).arg(keep));
            retain->setChecked(keep);
            captureOutput->setText(output);
            capture->click();
            check(waitFor([&] { return capture->isEnabled() && process->state() == QProcess::NotRunning; }),
                  "intercepted single-view task finishes");
            const auto recordedCapture = readRecord(QStringLiteral("capture"));
            const QString input = recordedCapture.value(QStringLiteral("input")).toString();
            const QString saved = QDir(output).filePath(QStringLiteral("group_images"));
            const auto cloud = QDir(output).filePath(QStringLiteral("group_pointclouds/group_1_single_frame_postprocessed"));
            check(QFileInfo::exists(cloud+QStringLiteral("_cleaned.ply")) == failure.isEmpty(),
                  "only successful reconstructions produce a cleaned cloud");
            if (failure.isEmpty()) {
                check(QFileInfo::exists(cloud+QStringLiteral(".ply")) &&
                      previewPath->text() == cloud+QStringLiteral("_cleaned.ply"),
                      "default cleanup previews the derivative and retains the original");
                check(measurementLatest->isEnabled(), "measurement can load the latest reconstruction");
                measurementLatest->click();
                check(waitFor([&] { return preview->viewer()->visiblePointCount() == 121; }) &&
                      previewPath->text() == cloud+QStringLiteral("_cleaned.ply"),
                      "measurement opens the latest cleaned reconstruction");
            }
            if (keep) {
                check(QDir::cleanPath(input) == QDir::cleanPath(saved) &&
                          gui_task_paths::containsCompleteCapture(QDir(saved).filePath(QStringLiteral("group_1"))),
                      "retained live capture has its sole source copy inside chosen output, including failure");
            } else {
                check(!QFileInfo::exists(input) && !QFileInfo::exists(saved),
                      "unretained live capture removes only owned temporary images on success or failure");
            }
            if (failure != QStringLiteral("capture")) {
                const auto record = readRecord(QStringLiteral("reconstruct"));
                const auto arguments = record.value(QStringLiteral("arguments")).toArray();
                check(arguments.contains(QStringLiteral("--no-save-group-images")) &&
                          !arguments.contains(QStringLiteral("--save-group-images")),
                      "live reconstruction never makes a second image copy");
            }
        }
    }
    qunsetenv("RECON_GUI_STORAGE_TEST_FAIL");
    const QString original = fixture.filePath(QStringLiteral("result__1/group_images/group_1"));
    for (bool keep : {false, true}) {
        const QString output = fixture.filePath(QStringLiteral("rebuild_%1").arg(keep));
        retain->setChecked(keep);
        cleanup->setChecked(keep);
        rebuildInput->setText(original);
        rebuildOutput->setText(output);
        rebuild->click();
        check(waitFor([&] { return rebuild->isEnabled() && process->state() == QProcess::NotRunning; }),
              "intercepted existing-image reconstruction finishes");
        const auto arguments = readRecord(QStringLiteral("reconstruct")).value(QStringLiteral("arguments")).toArray();
        int groupOption = -1;
        for (int i = 0; i+1 < arguments.size(); ++i)
            if (arguments[i].toString() == QStringLiteral("--group")) groupOption = i;
        check(groupOption >= 0, "mock reconstruction group name");
        const auto cloud = QDir(output).filePath(QStringLiteral("group_pointclouds/%1_single_frame_postprocessed")
            .arg(arguments.at(groupOption+1).toString()));
        check(QFileInfo::exists(cloud+QStringLiteral(".ply")) &&
              QFileInfo::exists(cloud+QStringLiteral("_cleaned.ply")) == keep,
              "cleanup switch controls derivative export");
        check(arguments.contains(QStringLiteral("--no-save-group-images")) &&
                  !arguments.contains(QStringLiteral("--save-group-images")),
              "existing-image reconstruction never copies source images for either checkbox state");
        check(!QFileInfo::exists(QDir(output).filePath(QStringLiteral("group_images"))) &&
                  gui_task_paths::containsCompleteCapture(original),
              "existing source remains intact without any duplicate in reconstruction output");
    }
    auto* port=window.findChild<QComboBox*>("serialPortCombo");
    port->addItem(QStringLiteral("COM_TEST"));port->setCurrentText(QStringLiteral("COM_TEST"));
    const auto waitTask=[&](QPushButton* button){button->click();check(waitFor([&]{return button->isEnabled() && process->state()==QProcess::NotRunning;}),"intercepted multiview task finishes");};
    const auto checkT16=[&](const QJsonArray& args){
        int index=-1;for(int i=0;i<args.size();++i)if(args.at(i).toString()==QStringLiteral("--pattern-set")){index=i;break;}
        check(index>=0 && args.at(index+1).toString()==QStringLiteral("t16-gc5"),"multiview selects T16");
        check(args.contains(QStringLiteral("--no-multiview-filter")),"ordinary merge is default");
    };
    reference->setText(fixture.filePath(QStringLiteral("missing_empty_reference.ply")));
    const auto fallbackOutput = fixture.filePath(QStringLiteral("cleanup_fallback"));
    rebuildOutput->setText(fallbackOutput);
    waitTask(rebuild);
    const auto fallbackCloud = QDir(fallbackOutput).filePath(
        QStringLiteral("group_pointclouds/group_1_single_frame_postprocessed"));
    check(QFileInfo::exists(fallbackCloud+QStringLiteral(".ply")) &&
          !QFileInfo::exists(fallbackCloud+QStringLiteral("_cleaned.ply")) &&
          previewPath->text() == fallbackCloud+QStringLiteral(".ply"),
          "invalid empty reference keeps the original reconstruction available in preview");
    for(const auto& buttonName:{"rotaryCaptureButton","demoScanButton"}) {
        window.findChild<QLineEdit*>("rotaryCaptureOutputEdit")->setText(fixture.filePath(QString::fromLatin1(buttonName)));
        waitTask(window.findChild<QPushButton*>(buttonName));
        const auto args=readRecord(QStringLiteral("capture")).value(QStringLiteral("arguments")).toArray();
        int index=-1;for(int i=0;i<args.size();++i)if(args.at(i).toString()==QStringLiteral("--frames")){index=i;break;}
        check(index>=0 && args.at(index+1).toString()==QStringLiteral("16") &&
              args.contains(QStringLiteral("t16-gc5")) && args.contains(QStringLiteral("grouped")),"capture and demo select 16 grouped frames");
    }
    const auto multiInput=fixture.filePath(QStringLiteral("multi_input"));
    check(QDir().mkpath(multiInput+QStringLiteral("/group_001")) && QDir().mkpath(multiInput+QStringLiteral("/group_002")),"mock rotary input");
    window.findChild<QLineEdit*>("rotaryRebuildInputEdit")->setText(multiInput);
    auto* visibility=window.findChild<QCheckBox*>("parameterT16VisibilityCheck");
    check(visibility && !visibility->isChecked(),"visibility filtering is optional and off by default");
    for(bool enabled:{false,true}) {
        visibility->setChecked(enabled);
        const auto output = fixture.filePath(QStringLiteral("multi_output_%1").arg(enabled));
        window.findChild<QLineEdit*>("rotaryRebuildOutputEdit")->setText(output);
        waitTask(window.findChild<QPushButton*>("rotaryRebuildButton"));
        const auto mergedCleaned = QDir(output).filePath(enabled ?
            QStringLiteral("rotary_icp_merged_cleaned_2.ply") :
            QStringLiteral("rotary_icp_merged_cleaned.ply"));
        check(QFileInfo::exists(mergedCleaned) && previewPath->text() == mergedCleaned,
              "merged cleanup ignores the single-view reference and preserves existing cleaned outputs");
        auto args=readRecord(QStringLiteral("multiview")).value(QStringLiteral("arguments")).toArray();checkT16(args);
        check(args.contains(QStringLiteral("--t16-visibility"))==enabled,"offline visibility selection is forwarded");
        window.findChild<QLineEdit*>("rotaryCaptureReconstructOutputEdit")->setText(fixture.filePath(QStringLiteral("online_%1").arg(enabled)));
        waitTask(window.findChild<QPushButton*>("rotaryCaptureReconstructButton"));
        args=readRecord(QStringLiteral("multiview")).value(QStringLiteral("arguments")).toArray();checkT16(args);
        check(args.contains(QStringLiteral("--t16-visibility"))==enabled,"online visibility selection is forwarded");
    }
    qputenv("RECON_GUI_PARTIAL_TEST", "1");
    for (bool online : {false, true}) {
        const auto output = fixture.filePath(online ? QStringLiteral("partial_online") : QStringLiteral("partial_offline"));
        window.findChild<QLineEdit*>(online ? "rotaryCaptureReconstructOutputEdit" : "rotaryRebuildOutputEdit")->setText(output);
        waitTask(window.findChild<QPushButton*>(online ? "rotaryCaptureReconstructButton" : "rotaryRebuildButton"));
        const auto cleaned = QDir(output).filePath(QStringLiteral("rotary_icp_partial_cleaned.ply"));
        check(QFileInfo::exists(cleaned) && previewPath->text() == cleaned,
              "partial registration is available for preview and cleanup");
    }
    qunsetenv("RECON_GUI_PARTIAL_TEST");
    qunsetenv("RECON_GUI_STORAGE_TEST");
}
#endif
} // namespace
int main(int argc, char *argv[]) {
    try {
#ifdef _WIN32
        if (qEnvironmentVariableIsSet("RECON_GUI_STORAGE_TEST")) {
            QCoreApplication app(argc, argv);
            return simulateStorageBackend();
        }
#endif
        QApplication app(argc, argv);
#ifdef _WIN32
        QFontDatabase::addApplicationFont(qEnvironmentVariable("WINDIR") + QStringLiteral("/Fonts/msyh.ttc"));
        QFontDatabase::addApplicationFont(qEnvironmentVariable("WINDIR") + QStringLiteral("/Fonts/segoeui.ttf"));
#endif
        QTemporaryDir settings;
        check(settings.isValid(), "temporary settings directory");
        QTemporaryDir taskInputs;
        check(taskInputs.isValid(), "temporary task input directory");
        const auto writeCompleteCapture = [](const QString &directory) {
            if (!QDir().mkpath(directory))
                return false;
            for (const auto &name : gui_task_paths::requiredCaptureImageNames()) {
                QFile file(QDir(directory).filePath(name));
                if (!file.open(QIODevice::WriteOnly) || file.write("stub") <= 0)
                    return false;
            }
            return true;
        };
        check(writeCompleteCapture(taskInputs.filePath(QStringLiteral("named_capture"))),
              "create a named nested capture folder with all 18 expected images");
        const auto resolvedInput = gui_task_paths::resolveSingleGroupInput(taskInputs.path());
        check(resolvedInput.name == QStringLiteral("named_capture") &&
                  QDir(resolvedInput.root).filePath(resolvedInput.name) ==
                      QDir(taskInputs.path()).filePath(QStringLiteral("named_capture")),
              "single-view selection resolves one nested image folder without group_NNN naming");
        QTemporaryDir directCapture;
        check(directCapture.isValid() && writeCompleteCapture(directCapture.path()),
              "create a direct arbitrary-name capture folder with all required images");
        const auto directInput = gui_task_paths::resolveSingleGroupInput(directCapture.path());
        check(QDir(directInput.root).filePath(directInput.name) == QDir(directCapture.path()).absolutePath(),
              "single-view selection accepts any folder containing the exact 18-image set");
        QTemporaryDir incompleteCapture;
        check(incompleteCapture.isValid(), "temporary incomplete capture directory");
        QFile oneImage(incompleteCapture.filePath(QStringLiteral("black.bmp")));
        check(oneImage.open(QIODevice::WriteOnly) && oneImage.write("stub") > 0, "create an incomplete image set");
        bool incompleteInputRejected = false;
        try {
            (void)gui_task_paths::resolveSingleGroupInput(incompleteCapture.path());
        } catch (const std::runtime_error &) {
            incompleteInputRejected = true;
        }
        check(incompleteInputRejected, "single-view input requires all 18 expected images");
        check(writeCompleteCapture(taskInputs.filePath(QStringLiteral("second_capture"))),
              "create a second nested capture folder");
        bool ambiguousInputRejected = false;
        try {
            (void)gui_task_paths::resolveSingleGroupInput(taskInputs.path());
        } catch (const std::runtime_error &) {
            ambiguousInputRejected = true;
        }
        check(ambiguousInputRejected, "multiple complete nested image folders require an explicit selection");
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.path());
        QDir().mkpath(QDir(settings.path()).filePath(QStringLiteral("3D Rotate Reconstruction")));
        {
            QSettings previous(QSettings::IniFormat,QSettings::UserScope,
                QStringLiteral("3D Rotate Reconstruction"),QStringLiteral("Scanner GUI"));
            previous.setValue(QStringLiteral("controls/cameraTriggerModeCombo"), QStringLiteral("触发开启"));
#ifdef Q_OS_WIN
            previous.setValue(QStringLiteral("controls/calibrationEdit"),QStringLiteral("old_T40.mat"));
            previous.setValue(QStringLiteral("controls/cameraCalibrationEdit"),QStringLiteral("old_camera.yml"));
#endif
            previous.sync();
        }
        MainWindow window;
        check(window.findChild<QComboBox *>("cameraTriggerModeCombo")->currentIndex() == 0,
              "startup disables trigger even when the previous session saved it enabled");
#ifdef Q_OS_WIN
        {
            auto* depth=window.findChild<QLineEdit*>("calibrationEdit");
            auto* runtime=window.findChild<QLineEdit*>("cameraCalibrationEdit");
            const auto expectedDepth=depth->text(),expectedRuntime=runtime->text();
            check(expectedDepth.endsWith(QStringLiteral("depth_calibration_t16_cyclic.mat")) &&
                  expectedRuntime.endsWith(QStringLiteral("native_runtime.yml")),"old T40 calibration preferences migrate to matching T16 files");
            QSettings migrated(QSettings::IniFormat,QSettings::UserScope,
                QStringLiteral("3D Rotate Reconstruction"),QStringLiteral("Scanner GUI"));
            check(migrated.value(QStringLiteral("controls/calibrationEdit")).toString()==expectedDepth &&
                  migrated.value(QStringLiteral("controls/cameraCalibrationEdit")).toString()==expectedRuntime,
                  "initial migration persists nonempty calibration paths");
            migrated.setValue(QStringLiteral("controls/calibrationEdit"),QString());
            migrated.setValue(QStringLiteral("controls/cameraCalibrationEdit"),QString());migrated.sync();
            window.findChild<QAction*>("actionLoadSettings")->trigger();
            check(depth->text()==expectedDepth && runtime->text()==expectedRuntime,"loading empty saved paths restores the T16 pair");
        }
#endif
#ifdef Q_OS_LINUX
        auto *defaultPort = window.findChild<QComboBox *>("serialPortCombo");
        auto *defaultBackend = window.findChild<HardwareBackend *>();
        check(defaultPort->currentText() == QStringLiteral("ttyUSB1"), "Linux rotary port defaults to ttyUSB1");
        emit defaultBackend->portList({QStringLiteral("ttyTHS1"), QStringLiteral("ttyUSB0"), QStringLiteral("ttyUSB1")});
        check(defaultPort->currentText() == QStringLiteral("ttyUSB1"), "enumeration preserves ttyUSB1 preference");
        defaultPort->setCurrentText(QStringLiteral("ttyUSB0"));
        emit defaultBackend->portList({QStringLiteral("ttyUSB1"), QStringLiteral("ttyUSB0")});
        check(defaultPort->currentText() == QStringLiteral("ttyUSB0"), "refresh preserves a manual serial selection");
        emit defaultBackend->portList({});
        emit defaultBackend->portList({QStringLiteral("ttyTHS1"), QStringLiteral("ttyUSB1")});
        check(defaultPort->currentText() == QStringLiteral("ttyUSB1"), "reappearing rotary port is preferred");
#endif
        auto *pages = window.findChild<QTabWidget *>("mainPages");
        auto *resultsLayout = window.findChild<QHBoxLayout *>("reconstructionResultsLayout");
        auto *singleExposure = window.findChild<QSpinBox *>("parameterSingleExposureSpin");
        auto *multiExposure = window.findChild<QSpinBox *>("parameterMultiExposureSpin");
        auto *triggerSourceSetting = window.findChild<QComboBox *>("parameterTriggerSourceCombo");
        auto *ledCurrentSetting = window.findChild<QSpinBox *>("parameterLedCurrentSpin");
        auto *panSpeedSetting = window.findChild<QSpinBox *>("parameterPanSpeedSpin");
        auto *panDurationSetting = window.findChild<QSpinBox *>("parameterPanDurationSpin");
        auto *tiltOffsetSetting = window.findChild<QSpinBox *>("parameterArmTiltOffsetSpin");
        auto *singleDepthMin = window.findChild<QDoubleSpinBox *>("parameterSingleDepthMinSpin");
        auto *singleDepthMax = window.findChild<QDoubleSpinBox *>("parameterSingleDepthMaxSpin");
        auto *writeSingleExposure = window.findChild<QPushButton *>("writeSingleExposureButton");
        auto *writeMultiExposure = window.findChild<QPushButton *>("writeMultiExposureButton");
        auto *writeTriggerSource = window.findChild<QPushButton *>("writeTriggerSourceButton");
        auto *writeLedCurrent = window.findChild<QPushButton *>("writeLedCurrentButton");
        auto *writeServo = window.findChild<QPushButton *>("writeServoParametersButton");
        auto *writeReconstruction = window.findChild<QPushButton *>("writeReconstructionParametersButton");
        auto *writeIcp = window.findChild<QPushButton *>("writeIcpParametersButton");
        auto *cameraWriteStatus = window.findChild<QLabel *>("cameraWriteStatus");
        auto *projectorWriteStatus = window.findChild<QLabel *>("projectorWriteStatus");
        auto *servoWriteStatus = window.findChild<QLabel *>("servoWriteStatus");
        auto *reconstructionWriteStatus = window.findChild<QLabel *>("reconstructionWriteStatus");
        auto *icpWriteStatus = window.findChild<QLabel *>("icpWriteStatus");
        const int expectedPageCount = 7;
        check(pages && pages->tabText(5) == QStringLiteral("手动特征对齐"), "manual feature alignment page");
        check(pages && pages->tabText(6) == QStringLiteral("数据发布"), "data publication is a separate page");
        check(pages && pages->count() == expectedPageCount && pages->tabText(2) == QStringLiteral("参数配置") &&
                  pages->tabText(3) == QStringLiteral("点云预览") && pages->tabText(4) == QStringLiteral("网格化&&填充"),
              "parameter and point cloud pages follow the existing hardware and reconstruction pages");
        auto *previewPage = window.findChild<PointCloudPreviewDialog *>("pointCloudPreviewPage");
        auto *viewer = previewPage ? previewPage->findChild<PointCloudViewer *>("pointCloudViewer") : nullptr;
        auto *previewInfo = previewPage ? previewPage->findChild<QLabel *>("fileInfoLabel") : nullptr;
        check(previewPage && viewer && previewInfo && pages->widget(3) == previewPage && !previewPage->isWindow(),
              "point cloud preview is embedded in the main tab widget");
        auto* measurement = previewPage->findChild<QWidget*>("measurementPanel");
        auto* previewTools = previewPage->findChild<QToolButton*>("pointCloudToolsToggle");
        check(measurement && previewTools && measurement->isHidden(), "preview tools start collapsed");
        check(previewPage->findChild<QPushButton *>("closeButton")->isHidden(),
              "embedded preview has no dialog close action");
        check(resultsLayout && resultsLayout->stretch(1) == resultsLayout->stretch(0),
              "reconstruction results use two equally sized columns");
        bool duplicateReconstructionParameters = false;
        for (auto *group : window.findChildren<QGroupBox *>())
            duplicateReconstructionParameters |= group->title() == QStringLiteral("重建与融合参数");
        check(!duplicateReconstructionParameters, "reconstruction page no longer duplicates parameter settings");
        const int expectedExposure=
            60000;
        check(singleExposure && singleExposure->value() == expectedExposure && multiExposure && multiExposure->value() == expectedExposure &&
                  singleExposure->minimum() == 1 && singleExposure->maximum() == 1000000 &&
                  multiExposure->minimum() == 1 && multiExposure->maximum() == 1000000,
              "single- and multi-view exposure defaults and writable ranges");
        check(triggerSourceSetting && triggerSourceSetting->currentText() == QStringLiteral("Line 3") &&
                  triggerSourceSetting->count() == 3,
              "trigger source defaults and choices");
        check(ledCurrentSetting && ledCurrentSetting->minimum() == 305 && ledCurrentSetting->maximum() == 2500 &&
                  panSpeedSetting && panSpeedSetting->value() == 75 && panDurationSetting &&
                  panDurationSetting->value() == 400 && tiltOffsetSetting && tiltOffsetSetting->value() == 15 &&
                  singleDepthMin && singleDepthMax,
              "projector, servo, and reconstruction defaults");
        check(writeSingleExposure && writeMultiExposure && writeTriggerSource && writeLedCurrent && writeServo &&
                  writeReconstruction && writeIcp && cameraWriteStatus && projectorWriteStatus && servoWriteStatus &&
                  reconstructionWriteStatus && icpWriteStatus,
              "each parameter section has a write action and feedback");
        // Disconnected hardware writes save the requested setting and explain
        // that it will take effect on the next device/task connection.
        singleExposure->setValue(72000);
        writeSingleExposure->click();

        check(cameraWriteStatus->text().contains(QStringLiteral("配置已写入")) &&
                  window.findChild<QLabel *>("singleExposureCurrentLabel")->text().contains(QStringLiteral("72000 μs")),
              qPrintable(QStringLiteral("single-view exposure write: %1; %2")
                  .arg(cameraWriteStatus->text(), window.findChild<QLabel *>("singleExposureCurrentLabel")->text())));
        multiExposure->setValue(90000);
        writeMultiExposure->click();
        check(window.findChild<QLabel *>("multiExposureCurrentLabel")->text().contains(QStringLiteral("90000 μs")),
              "multi-view exposure has its own persistent value");
        triggerSourceSetting->setCurrentIndex(2);
        writeTriggerSource->click();
        check(cameraWriteStatus->text().contains(QStringLiteral("配置已写入")) &&
                  window.findChild<QLabel *>("triggerSourceCurrentLabel")->text().contains(QStringLiteral("Line 4")),
              "trigger source write feedback");
        ledCurrentSetting->setValue(450);
        writeLedCurrent->click();
        check(projectorWriteStatus->text().contains(QStringLiteral("配置已写入")) &&
                  window.findChild<QLabel *>("ledCurrentCurrentLabel")->text().contains(QStringLiteral("450 mA")),
              "LED current write feedback while disconnected");
        panSpeedSetting->setValue(0);
        writeServo->click();
        check(servoWriteStatus->text().contains(QStringLiteral("不能为 0")),
              "zero PAN speed is rejected with a reason");
        panSpeedSetting->setValue(80);
        writeServo->click();
        check(servoWriteStatus->text().contains(QStringLiteral("写入成功")),
              "servo parameters save without moving the hardware");
        singleDepthMin->setValue(singleDepthMax->value());
        writeReconstruction->click();
        check(reconstructionWriteStatus->text().contains(QStringLiteral("下限")),
              "invalid depth range is rejected with a reason");
        singleDepthMin->setValue(220.0);
        writeReconstruction->click();
        writeIcp->click();
        check(reconstructionWriteStatus->text().contains(QStringLiteral("写入成功")) &&
                  icpWriteStatus->text().contains(QStringLiteral("写入成功")),
              "reconstruction and ICP parameters report successful writes");
        QSettings savedSettings(QSettings::IniFormat, QSettings::UserScope, QStringLiteral("3D Rotate Reconstruction"),
                                QStringLiteral("Scanner GUI"));
        savedSettings.sync();
        check(savedSettings.value(QStringLiteral("controls/parameterSingleExposureSpin")).toInt() == 72000 &&
                  savedSettings.value(QStringLiteral("controls/parameterMultiExposureSpin")).toInt() == 90000 &&
                  savedSettings.value(QStringLiteral("controls/parameterLedCurrentSpin")).toInt() == 450,
              "parameter writes persist independently in user settings");
        auto *source = window.findChild<QComboBox *>("cameraTriggerSourceCombo");
        auto *mode = window.findChild<QComboBox *>("cameraTriggerModeCombo");
        auto *trigger = window.findChild<QPushButton *>("softwareTriggerButton");
        auto *ledEntry = window.findChild<QPushButton *>("ledCurrentDialogButton");
        auto *retainCaptureImages = window.findChild<QCheckBox *>("retainCaptureImagesCheck");
        auto *saveSingleMaps = window.findChild<QCheckBox *>("saveSingleDepthMapsCheck");
        auto *exportGroup = window.findChild<QGroupBox *>("artifactSettingsGroup");
        auto *exportLayout = exportGroup ? qobject_cast<QGridLayout *>(exportGroup->layout()) : nullptr;
        auto *saveMultiImages = window.findChild<QCheckBox *>("saveOriginalImagesCheck");
        auto *saveMultiMaps = window.findChild<QCheckBox *>("saveDepthMapsCheck");
        auto *saveMultiClouds = window.findChild<QCheckBox *>("saveLocalPointCloudsCheck");
        auto *saveMultiDiagnostics = window.findChild<QCheckBox *>("saveRegistrationDiagnosticsCheck");
        auto *backend = window.findChild<HardwareBackend *>();
        check(source && mode && trigger && ledEntry && retainCaptureImages && saveSingleMaps && exportLayout && saveMultiImages &&
                  saveMultiMaps && saveMultiClouds && saveMultiDiagnostics && backend,
              "hardware controls and data export configuration exist");
        check(retainCaptureImages->isChecked(), "one-click capture retains source images by default");
        check(!saveSingleMaps->isChecked(), "single-view map export is opt-in");
        check(retainCaptureImages->text() == QStringLiteral("保留单视角采集原图") &&
                  saveSingleMaps->text() == QStringLiteral("保留单视角相位、深度和有效掩膜") &&
                  saveMultiImages->text() == QStringLiteral("保存多视角原始图像") &&
                  saveMultiMaps->text() == QStringLiteral("保存多视角相位、深度和有效掩膜") &&
                  saveMultiClouds->text() == QStringLiteral("保存多视角粗配准点云") &&
                  saveMultiDiagnostics->text() == QStringLiteral("保存多视角配准诊断与变换"),
              "data export options use distinct single-view and multi-view labels");
        check(
            exportLayout->itemAtPosition(0, 0) && exportLayout->itemAtPosition(0, 0)->widget() == retainCaptureImages &&
                exportLayout->itemAtPosition(0, 1) && exportLayout->itemAtPosition(0, 1)->widget() == saveSingleMaps &&
                exportLayout->itemAtPosition(1, 0) && exportLayout->itemAtPosition(1, 0)->widget() == saveMultiImages &&
                exportLayout->itemAtPosition(1, 1) && exportLayout->itemAtPosition(1, 1)->widget() == saveMultiMaps &&
                exportLayout->itemAtPosition(2, 0) && exportLayout->itemAtPosition(2, 0)->widget() == saveMultiClouds &&
                exportLayout->itemAtPosition(2, 1) &&
                exportLayout->itemAtPosition(2, 1)->widget() == saveMultiDiagnostics,
            "data export configuration uses the requested 3x2 layout");
        const bool multiMapsBefore = saveMultiMaps->isChecked();
        saveSingleMaps->setChecked(true);
        writeReconstruction->click();
        savedSettings.sync();
        check(savedSettings.value(QStringLiteral("controls/saveSingleDepthMapsCheck")).toBool() &&
                  saveMultiMaps->isChecked() == multiMapsBefore && retainCaptureImages->isChecked(),
              "single-view maps persist without changing multi-view or capture-image retention");
        saveSingleMaps->setChecked(false);
        writeReconstruction->click();
        savedSettings.sync();
        check(!savedSettings.value(QStringLiteral("controls/saveSingleDepthMapsCheck")).toBool(),
              "disabling single-view map export also persists");
        check(window.findChild<QLabel *>("saveImagesNote") == nullptr, "disk usage note has been removed");
        check(!trigger->isEnabled(), "trigger unavailable without a camera");
        check(!ledEntry->isEnabled(), "LED current dialog unavailable without projector connection");
        source->setCurrentIndex(0);
        mode->setCurrentIndex(0);
        source->setCurrentText(QStringLiteral("Software"));
        check(mode->currentIndex() == 1, "selecting Software enables trigger mode");
        check(!trigger->isEnabled(),
              "software selection must not bypass camera connection"); // Inject SDK readback/state signals only; never
                                                                       // click a hardware button or
        // process an actual connect request. This tests the UI's acceptance gating.
        CameraConfiguration actual;
        actual.triggerEnabled = true;
        actual.triggerSource = QStringLiteral("Software");
        actual.triggerDelayWritable = true;
        actual.triggerDelayMaxUs = 1000;
        emit backend->cameraSettings(actual);
        emit backend->cameraState(true, false, false);
        check(trigger->isEnabled(), "software trigger available after connected readback");
        check(window.findChild<QLabel *>("singleExposureCurrentLabel")->text().contains(QStringLiteral("10000 μs")) &&
                  window.findChild<QLabel *>("multiExposureCurrentLabel")->text().contains(QStringLiteral("90000 μs")),
              "device exposure readback updates only its matching view-mode value");
        auto *delay = window.findChild<QSpinBox *>("triggerDelaySpin");
        check(delay && delay->maximum() == 1000 && delay->isEnabled(), "delay range uses camera capability");
        actual.triggerDelayWritable = false;
        emit backend->cameraSettings(actual);
        emit backend->cameraState(true, false, false);
        check(!delay->isEnabled(), "read-only delay is disabled");
        emit backend->cameraBusy(true);
        check(!trigger->isEnabled(), "trigger unavailable while configuring");
        emit backend->cameraBusy(false);
        check(trigger->isEnabled(), "trigger restored after configuration");
        actual.triggerEnabled = false;
        emit backend->cameraSettings(actual);
        emit backend->cameraState(true, false, false);
        check(!trigger->isEnabled(), "explicit TriggerMode Off is respected");
        actual.triggerEnabled = true;
        actual.triggerSource = QStringLiteral("Line1");
        emit backend->cameraSettings(actual);
        emit backend->cameraState(true, false, false);
        check(!trigger->isEnabled(), "hardware trigger source cannot send software trigger");
        emit backend->cameraState(false, false, false);
        emit backend->projectorState(true, false);
        emit backend->projectorProjectionState(false);
        auto *ledDialog = window.findChild<LedCurrentDialog *>();
        check(ledEntry->isEnabled() && ledDialog, "LED current dialog opens for a connected projector");
        ledEntry->click();
        app.processEvents();
        check(ledDialog->isVisible(), "LED current dialog is shown");
        auto *readCurrent = ledDialog->findChild<QPushButton *>("readCurrentButton");
        auto *redCurrent = ledDialog->findChild<QSpinBox *>("redCurrentSpin");
        auto *greenCurrent = ledDialog->findChild<QSpinBox *>("greenCurrentSpin");
        auto *blueCurrent = ledDialog->findChild<QSpinBox *>("blueCurrentSpin");
        auto *redReadback = ledDialog->findChild<QLabel *>("redReadbackLabel");
        auto *greenReadback = ledDialog->findChild<QLabel *>("greenReadbackLabel");
        auto *redSet = ledDialog->findChild<QPushButton *>("redSetButton");
        auto *greenSet = ledDialog->findChild<QPushButton *>("greenSetButton");
        check(readCurrent && redCurrent && greenCurrent && blueCurrent && redReadback && greenReadback && redSet &&
                  greenSet,
              "RGB LED read and per-channel write controls exist");
        check(redCurrent->minimum() == 305 && greenCurrent->minimum() == 305 && blueCurrent->minimum() == 305 &&
                  redCurrent->maximum() == 2500 && greenCurrent->maximum() == 2500 && blueCurrent->maximum() == 2500,
              "RGB LED targets enforce the 305 mA hardware minimum");
        auto *description = ledDialog->findChild<QLabel *>("descriptionLabel");
        check(description && description->text().contains(QStringLiteral("305")),
              "RGB LED dialog explains the minimum effective current");
        check(readCurrent->isEnabled() && !redSet->isEnabled(), "reading is available before channel write controls");
        emit backend->projectorLedCurrentReadback(true, 999, 1250, 750, QStringLiteral("readback test"));
        app.processEvents();
        check(redCurrent->isEnabled() && redCurrent->value() == 999 && greenCurrent->value() == 999 &&
                  greenReadback->text() == QStringLiteral("1250 mA"),
              "RGB readback is separate from independently editable target values");
        emit backend->projectorLedCurrentWriteback(false, true, 2, 305, 305, 305, 305,
                                                   QStringLiteral("最低有效电流为 305 mA；保留连接。"));
        app.processEvents();
        check(redReadback->text() == QStringLiteral("305 mA") && greenReadback->text() == QStringLiteral("305 mA") &&
                  ledEntry->isEnabled(),
              "failed current verification displays actual values without dropping projector state");
        emit backend->projectorProjectionState(true);
        app.processEvents();
        check(readCurrent->isEnabled() && !redSet->isEnabled() && !greenSet->isEnabled(),
              "channel writes are disabled while projection is active");
        emit backend->projectorProjectionState(false);
        ledDialog->hide();
        const auto previewPath = taskInputs.filePath(QStringLiteral("预览点云.ply"));
        {
            QFile cloud(previewPath);
            check(cloud.open(QIODevice::WriteOnly) && cloud.write(
                "ply\nformat ascii 1.0\nelement vertex 3\nproperty float x\nproperty float y\n"
                "property float z\nend_header\n0 0 0\n3 4 0\n-4 3 12\n") > 0,
                "create point cloud page fixture");
        }
        window.showPointCloudPreview(previewPath);
        check(pages->currentWidget() == previewPage && waitFor([&] { return viewer->pointCount() == 3; }),
              "opening a point cloud selects the preview page and loads it asynchronously");
        previewPage->reject();
        check(!previewPage->isHidden() && pages->currentWidget() == previewPage,
              "Escape cannot dismiss the embedded preview page");
        const auto missingPreview = taskInputs.filePath(QStringLiteral("missing.ply"));
        window.showPointCloudPreview(missingPreview);
        check(viewer->pointCount() == 0 && previewInfo->text().contains(QStringLiteral("文件不存在")),
              "a missing file clears the previous cloud and explains the error");
        auto *previewPathEdit = previewPage->findChild<QLineEdit *>("filePathEdit");
        check(previewPathEdit && !previewPathEdit->isReadOnly(), "point cloud path can be entered manually");
        previewPathEdit->setText(previewPath);
        QKeyEvent openFromPath(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
        QCoreApplication::sendEvent(previewPathEdit, &openFromPath);
        check(waitFor([&] { return viewer->pointCount() == 3; }), "Return loads the entered point cloud path");
        pages->setCurrentIndex(0);
        previewPage->refreshPointCloud(previewPath);
        previewPage->refreshPointCloud(missingPreview);
        previewPage->refreshPointCloud(previewPath);
        check(waitFor([&] { return viewer->pointCount() == 3; }) && pages->currentIndex() == 0 &&
                  previewPage->isHidden(),
              "live refresh keeps the latest request without showing or selecting a hidden page");
        pages->setCurrentWidget(previewPage);
        check(viewer->pointCount() == 3 && !previewPage->isHidden(),
              "switching back to the preview retains the loaded cloud");
        auto* measureMode = measurement->findChild<QComboBox*>("measurementModeCombo");
        auto* measureResult = measurement->findChild<QLabel*>("measurementResultLabel");
        auto* measureBounds = measurement->findChild<QLabel*>("measurementBoundsLabel");
        auto* measureCoordinates = measurement->findChild<QLabel*>("measurementCoordinatesLabel");
        auto* measureUndo = measurement->findChild<QPushButton*>("measurementUndoButton");
        auto* measureCopy = measurement->findChild<QPushButton*>("measurementCopyButton");
        auto* measureFit = measurement->findChild<QPushButton*>("measurementFitButton");
        auto* measureExport = measurement->findChild<QPushButton*>("measurementExportButton");
        auto* showGeometry = measurement->findChild<QCheckBox*>("measurementShowGeometryCheck");
        auto* recordsButton = measurement->findChild<QPushButton*>("measurementRecordsButton");
        auto* measurementColors = previewPage->findChild<QComboBox*>("colorModeCombo");
        auto* saveEdited = measurement->findChild<QPushButton*>("pointCloudSaveEditedButton");
        check(measureMode && measureResult && measureBounds && measureCoordinates &&
              measureUndo && measureCopy && measureFit && measureExport && showGeometry && recordsButton && saveEdited && measurementColors,
              "preview measurement and editing controls");
        previewTools->click();
        check(!measurement->isHidden(), "preview tools expand without switching tabs");
        auto* measureViewer = viewer;
        check(waitFor([&] { return measureViewer->pointCount() == 3; }) &&
              measureBounds->text().contains(QStringLiteral("X 7.00000   Y 4.00000   Z 12.00000 mm")),
              "measurement bounds use all visible points");
        measureViewer->resize(640, 480);
        measureViewer->resetView();
        const auto pick = [&](const QVector3D& point) {
            bool visible = false;
            const auto pixel = measureViewer->projectPoint(point, &visible);
            check(visible, "measurement test point is visible");
            QMouseEvent click(QEvent::MouseButtonPress, pixel, pixel, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
            QMouseEvent release(QEvent::MouseButtonRelease, pixel, pixel, Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
            QApplication::sendEvent(measureViewer, &click);
            QApplication::sendEvent(measureViewer, &release);
        };
        const auto deleteSelection = [&] {
            QKeyEvent key(QEvent::KeyPress, Qt::Key_Delete, Qt::NoModifier);
            QApplication::sendEvent(measureViewer, &key);
        };
        const auto undoDeletion = [&] {
            QKeyEvent key(QEvent::KeyPress, Qt::Key_Z, Qt::ControlModifier);
            QApplication::sendEvent(measureViewer, &key);
        };
        const QVector3D a(3, 4, 0), b(0, 0, 0), c(-4, 3, 12);
        pick(b);
        pick(b);
        check(measureViewer->landmarkCount() == 1 && !measureCopy->isEnabled(), "duplicate picks do not advance");
        pick(a);
        check(measureViewer->landmarkCount() == 2 && measureCopy->isEnabled() &&
              measureResult->text().contains(QStringLiteral("5.00000 mm")), "left-click distance uses 3D coordinates");
        measureCopy->click();
        check(QApplication::clipboard()->text().contains(QStringLiteral("5.00000 mm")), "copy includes measured distance");
        measureUndo->click();
        check(measureViewer->landmarkCount() == 1 && !measureCopy->isEnabled(), "undo clears the completed result");
        measureMode->setCurrentIndex(measureMode->findData(3));
        pick(a);
        pick(b);
        pick(c);
        check(measureViewer->landmarkCount() == 3 &&
              measureResult->text().contains(QStringLiteral("90.00000°")), "angle uses the second point as vertex");
        measureMode->setCurrentIndex(measureMode->findData(1));
        pick(c);
        check(measureCopy->isEnabled() && measureCoordinates->text().contains(QStringLiteral("X -4.00000   Y 3.00000   Z 12.00000 mm")),
              "point coordinate mode shows the selected vertex");
        previewPage->openPointCloud(missingPreview);
        check(measureViewer->landmarkCount() == 0 && measureViewer->pointCount() == 0 && !measureCopy->isEnabled(),
              "changing files clears selections and results");

        measureMode->setCurrentIndex(measureMode->findText(QStringLiteral("平面拟合")));
        check(!measureFit->isEnabled(), "fitting requires a loaded cloud");
        PointCloudGroupData plane;
        for (float x : {-10.0f, 10.0f}) {
            for (float y : {-8.0f, 8.0f}) {
                for (float residual : {-0.125f, 0.125f}) {
                    plane.points.append({x, 0.8f*y + 0.6f*residual, 500.0f - 0.6f*y + 0.8f*residual});
                }
            }
        }
        PointCloudGroupData hidden;
        hidden.points.append({50, 50, 1000});
        measureViewer->setGroups({plane, hidden});
        measureFit->click();
        check(waitFor([&] { return measureCopy->isEnabled(); }) &&
              measureResult->text().contains(QStringLiteral("8 点")) &&
              measureResult->text().contains(QStringLiteral("RMSE：0.12500 mm")) &&
              measureResult->text().contains(QStringLiteral("0.60000, 0.80000")),
              "plane fit uses orthogonal residuals from visible groups only");
        check(measureViewer->colorMode() == 4 && measureExport->isEnabled() &&
              measurementColors->currentText() == QStringLiteral("拟合偏差") &&
              std::abs(measureViewer->surfaceFit().rmse - 0.125) < 1e-4 &&
              measureViewer->surfaceFit().minimumResidual < -0.124 &&
              measureViewer->surfaceFit().maximumResidual > 0.124,
              "plane fit enables signed deviation coloring and CSV export");
        const auto& planeModel = measureViewer->surfaceFit();
        const QVector3D planeNormal(float(planeModel.normal[0]),float(planeModel.normal[1]),float(planeModel.normal[2]));
        const QVector3D planeU(float(planeModel.tangentU[0]),float(planeModel.tangentU[1]),float(planeModel.tangentU[2]));
        const QVector3D planeV(float(planeModel.tangentV[0]),float(planeModel.tangentV[1]),float(planeModel.tangentV[2]));
        check(measureViewer->fitGeometryVertexCount() == 20 && showGeometry->isChecked() &&
              std::abs(QVector3D::dotProduct(planeNormal,planeU)) < 1e-6 &&
              std::abs(QVector3D::dotProduct(planeNormal,planeV)) < 1e-6 &&
              std::abs(planeModel.planeBounds[1]-planeModel.planeBounds[0]-20) < 1e-4 &&
              std::abs(planeModel.planeBounds[3]-planeModel.planeBounds[2]-16) < 1e-4,
              "plane patch covers fitted points in an orthogonal tangent basis");
        showGeometry->setChecked(false);
        check(!measureViewer->fitGeometryVisible() && measureViewer->surfaceFit().count == 8,
              "geometry visibility preserves the fit");
        showGeometry->setChecked(true);
        const auto planeCsv = taskInputs.filePath(QStringLiteral("plane_fit.csv"));
        static_cast<MeasurementPage*>(measurement)->exportFitCsv(planeCsv);
        QFile planeCsvFile(planeCsv);
        check(planeCsvFile.open(QIODevice::ReadOnly) &&
              planeCsvFile.readAll().contains("normal_x,normal_y,normal_z,plane_offset_mm"),
              "plane CSV records its oriented model");

        measureMode->setCurrentIndex(measureMode->findText(QStringLiteral("球面拟合")));
        check(!measureCopy->isEnabled() && !measureExport->isEnabled() && measureViewer->surfaceFit().count == 0 &&
              measureViewer->colorMode() == 0, "changing fit mode clears the result and deviation colors");
        PointCloudGroupData sphere;
        const QVector3D center(12, -7, 550);
        for (const auto& axis : {QVector3D(1, 0, 0), QVector3D(0, 1, 0), QVector3D(0, 0, 1)}) {
            for (float radius : {-10.5f, -10.0f, 10.0f, 10.5f}) {
                sphere.points.append(center + radius * axis);
            }
        }
        measureViewer->setGroups({sphere});
        measureFit->click();
        check(waitFor([&] { return measureCopy->isEnabled(); }) &&
              measureResult->text().contains(QStringLiteral("RMSE：0.25000 mm")) &&
              measureResult->text().contains(QStringLiteral("直径：20.50000 mm")) &&
              measureResult->text().contains(QStringLiteral("X 12.00000   Y -7.00000   Z 550.00000 mm")),
              "sphere fit reports geometric RMSE, diameter and center");
        measureCopy->click();
        check(QApplication::clipboard()->text() == measureResult->text(), "copy includes the full fit result");
        const auto sphereCsvSource = taskInputs.filePath(QStringLiteral("sphere,测量.ply"));
        saveCleanedPointCloud(sphereCsvSource, sphere);
        previewPage->openPointCloud(sphereCsvSource);
        check(waitFor([&] { return measureViewer->pointCount() == sphere.points.size(); }), "load named CSV source");
        measureFit->click();
        check(waitFor([&] { return measureExport->isEnabled(); }) &&
              std::abs(measureViewer->surfaceFit().radius - 10.25) < 1e-8 &&
              std::abs(measureViewer->surfaceFit().minimumResidual + 0.25) < 1e-8 &&
              std::abs(measureViewer->surfaceFit().maximumResidual - 0.25) < 1e-8,
              "sphere residuals are radial and positive outside");
        const auto sphereCsv = taskInputs.filePath(QStringLiteral("sphere_fit.csv"));
        previewPathEdit->setText(QStringLiteral("unloaded_path.ply"));
        static_cast<MeasurementPage*>(measurement)->exportFitCsv(sphereCsv);
        QFile sphereCsvFile(sphereCsv);
        check(sphereCsvFile.open(QIODevice::ReadOnly), "open exported sphere CSV");
        const auto csvContents = QString::fromUtf8(sphereCsvFile.readAll());
        check(csvContents.contains(QLatin1Char('"') + QFileInfo(sphereCsvSource).absoluteFilePath() + QLatin1Char('"')) &&
              csvContents.contains(QStringLiteral("\"sphere\",\"visible\",\"12\"")) &&
              csvContents.contains(QStringLiteral("radial_outward_positive")),
              "CSV quotes comma and Unicode paths and records the loaded source");
        bool refusedPlyExport = false;
        try { static_cast<MeasurementPage*>(measurement)->exportFitCsv(sphereCsvSource); }
        catch (const std::exception&) { refusedPlyExport = true; }
        check(refusedPlyExport && loadPlyPointCloud(sphereCsvSource).points == sphere.points,
              "CSV export cannot overwrite a PLY source");
        previewPathEdit->setText(sphereCsvSource);

        recordsButton->click();
        auto* recordsTable = measurement->findChild<QTableWidget*>("measurementRecordsTable");
        auto* comparison = measurement->findChild<QLabel*>("measurementComparisonLabel");
        check(recordsTable && recordsTable->rowCount() == 3 && comparison &&
              recordsTable->item(0,1)->text() == QStringLiteral("平面") &&
              recordsTable->item(2,4)->text() == QStringLiteral("20.50000"),
              "successful fits append independent records across file changes");
        const auto renamed = QStringLiteral("球, \"A\"\n复测");
        recordsTable->item(2,0)->setText(renamed);
        recordsTable->item(2,0)->setText(QStringLiteral("   "));
        check(recordsTable->item(2,0)->text() == renamed, "empty record names retain the previous name");
        recordsTable->selectRow(1);
        recordsTable->selectionModel()->select(recordsTable->model()->index(2,0),QItemSelectionModel::Select|QItemSelectionModel::Rows);
        check(comparison->text().contains(QStringLiteral("2 个球面")) && comparison->text().contains(QStringLiteral("差值 0.00000 mm")),
              "multiple records compare stored diameters and RMSE");
        const auto recordsCsv = taskInputs.filePath(QStringLiteral("measurement_records.csv"));
        static_cast<MeasurementPage*>(measurement)->exportRecordsCsv(recordsCsv);
        QFile recordsCsvFile(recordsCsv);
        check(recordsCsvFile.open(QIODevice::ReadOnly), "open exported measurement records");
        const auto recordContents = QString::fromUtf8(recordsCsvFile.readAll());
        check(recordContents.contains(QStringLiteral("record_name,measured_at,source_file")) &&
              recordContents.contains(QStringLiteral("\"球, \"\"A\"\"\n复测\"")) &&
              recordContents.count(QStringLiteral("radial_outward_positive")) == 2 &&
              recordContents.count(QStringLiteral("oriented_plane_normal")) == 1,
              "batch CSV preserves all models and quotes record names containing commas, quotes and newlines");
        const auto selectedCsv = taskInputs.filePath(QStringLiteral("selected_records.csv"));
        static_cast<MeasurementPage*>(measurement)->exportRecordsCsv(selectedCsv,{2});
        QFile selectedCsvFile(selectedCsv);
        check(selectedCsvFile.open(QIODevice::ReadOnly) &&
              QString::fromUtf8(selectedCsvFile.readAll()).count(QStringLiteral("radial_outward_positive")) == 1,
              "selected-record CSV excludes unselected measurements");
        bool refusedRecordPly = false;
        try { static_cast<MeasurementPage*>(measurement)->exportRecordsCsv(sphereCsvSource); }
        catch (const std::exception&) { refusedRecordPly = true; }
        check(refusedRecordPly && loadPlyPointCloud(sphereCsvSource).points == sphere.points,
              "record export protects the PLY source");
        measurement->findChild<QDialog*>("measurementRecordsDialog")->hide();

        measureFit->click();
        PointCloudGroupData coplanar;
        coplanar.points = {{-10, -10, 500}, {-10, 10, 500}, {10, -10, 500}, {10, 10, 500}};
        measureViewer->setGroups({coplanar});
        check(waitFor([&] { return measureFit->isEnabled(); }) && !measureCopy->isEnabled() &&
              !measureResult->text().contains(QStringLiteral("20.50000 mm")) && !measureExport->isEnabled() &&
              measureViewer->surfaceFit().count == 0 && measureViewer->fitGeometryVertexCount() == 0,
              "a fit that finishes after a cloud change is discarded");
        measureFit->click();
        check(waitFor([&] { return measureFit->isEnabled(); }) && !measureCopy->isEnabled() &&
              measureResult->text().contains(QStringLiteral("无法稳定拟合球面")),
              "coplanar points cannot determine a sphere");
        check(recordsTable->rowCount() == 3, "failed and stale fits do not create records");
        recordsTable->selectRow(0);
        measurement->findChild<QPushButton*>("measurementRemoveRecordsButton")->click();
        check(recordsTable->rowCount() == 2 && measureViewer->pointCount() == coplanar.points.size(),
              "removing a measurement record preserves point cloud data");

        measureMode->setCurrentIndex(measureMode->findText(QStringLiteral("删除点")));
        const auto editSource = taskInputs.filePath(QStringLiteral("edit_source.ply"));
        PointCloudGroupData editCloud;
        editCloud.points = {a, b, c};
        editCloud.colors = {qRgb(240, 40, 30), qRgb(50, 190, 40), qRgb(20, 80, 240)};
        editCloud.hasColor = true;
        saveCleanedPointCloud(editSource, editCloud);
        previewPage->openPointCloud(editSource);
        check(waitFor([&] { return measureViewer->pointCount() == 3; }), "load editable RGB PLY");
        previewTools->click();
        pick(b);
        check(measureViewer->pointCount() == 3, "collapsed tools do not delete points");
        previewTools->click();
        pick(b);
        check(measureViewer->pointCount() == 3 && measureViewer->selectedPointCount() == 1,
              "left click selects a point before deletion");
        deleteSelection();
        const auto edited = measureViewer->editedVisibleCloud();
        check(measureViewer->pointCount() == 2 && edited.points == QVector<QVector3D>{a, c} &&
              edited.colors == QVector<quint32>{editCloud.colors[0], editCloud.colors[2]} &&
              measureViewer->canUndoPointRemoval() && saveEdited->isEnabled(), "delete targets one point and preserves other RGB values");
        const auto editOutput = taskInputs.filePath(QStringLiteral("edit_output.ply"));
        saveEditedPointCloud(editOutput, edited);
        const auto reloadedEdit = loadPlyPointCloud(editOutput);
        check(reloadedEdit.points == edited.points && reloadedEdit.colors == edited.colors,
              "edited PLY preserves point coordinates, order and color");
        bool refusedOverwrite = false;
        try { saveEditedPointCloud(editSource, edited); }
        catch (const std::exception&) { refusedOverwrite = true; }
        check(refusedOverwrite && loadPlyPointCloud(editSource).points == editCloud.points,
              "edited PLY cannot overwrite the source");
        undoDeletion();
        check(measureViewer->pointCount() == 3 && !measureViewer->canUndoPointRemoval() && !saveEdited->isEnabled(),
              "undo restores the deleted point and clears the edit");
        pick(b);
        deleteSelection();
        previewPage->openPointCloud(editSource);
        check(waitFor([&] { return measureViewer->pointCount() == 3; }) && !measureViewer->canUndoPointRemoval(),
              "opening a cloud clears its previous edit history");

        auto* fitScope = measurement->findChild<QComboBox*>("measurementFitScopeCombo");
        auto* selectRegion = measurement->findChild<QPushButton*>("measurementSelectRegionButton");
        auto* clearRegion = measurement->findChild<QPushButton*>("measurementClearRegionButton");
        auto* deleteRegion = measurement->findChild<QPushButton*>("pointCloudDeleteRegionButton");
        auto* selectedInfo = measurement->findChild<QLabel*>("measurementSelectionLabel");
        check(fitScope && selectRegion && clearRegion && deleteRegion && selectedInfo, "region selection controls");
        const auto dragRegion = [&](const QRect& rectangle, Qt::KeyboardModifiers modifiers = Qt::NoModifier) {
            const QPointF start(rectangle.topLeft()), end(rectangle.bottomRight());
            QMouseEvent press(QEvent::MouseButtonPress, start, start, Qt::LeftButton, Qt::LeftButton, modifiers);
            QMouseEvent move(QEvent::MouseMove, end, end, Qt::NoButton, Qt::LeftButton, modifiers);
            QMouseEvent release(QEvent::MouseButtonRelease, end, end, Qt::LeftButton, Qt::NoButton, modifiers);
            QApplication::sendEvent(measureViewer, &press);
            QApplication::sendEvent(measureViewer, &move);
            QApplication::sendEvent(measureViewer, &release);
        };
        measureMode->setCurrentIndex(measureMode->findText(QStringLiteral("平面拟合")));
        PointCloudGroupData planeWithBackground = plane;
        planeWithBackground.points.append({100, 80, 530});
        measureViewer->setGroups({planeWithBackground, hidden});
        measureViewer->resetView();
        selectRegion->setChecked(true);
        fitScope->setCurrentIndex(1);
        check(fitScope->currentData().toBool() && !measureFit->isEnabled(), "selected scope requires a nonempty region");
        QRect planeRectangle;
        for (const auto& point : plane.points) planeRectangle |= QRect(measureViewer->projectPoint(point).toPoint(), QSize(1, 1));
        dragRegion(planeRectangle.adjusted(-2, -2, 2, 2));
        check(measureViewer->selectedPointCount() == 8 && selectedInfo->text().contains(QStringLiteral("已选 8 点")) &&
              measureFit->isEnabled(), "marquee selects both depths and excludes background and hidden groups");
        measureFit->click();
        check(waitFor([&] { return measureCopy->isEnabled(); }) &&
              measureResult->text().contains(QStringLiteral("框选区域")) &&
              measureResult->text().contains(QStringLiteral("RMSE：0.12500 mm")), "plane fit uses the selected surface");
        measureFit->click();
        clearRegion->click();
        fitScope->setCurrentIndex(0);
        check(waitFor([&] { return measureFit->isEnabled(); }) && !measureCopy->isEnabled(),
              "clearing a region discards an in-flight fit");
        fitScope->setCurrentIndex(1);
        check(!measureFit->isEnabled(), "cleared selected scope stays disabled");

        measureMode->setCurrentIndex(measureMode->findText(QStringLiteral("球面拟合")));
        PointCloudGroupData sphereWithBackground = sphere;
        sphereWithBackground.points.append({100, 80, 600});
        measureViewer->setGroups({sphereWithBackground});
        measureViewer->resetView();
        QRect sphereRectangle;
        for (const auto& point : sphere.points) sphereRectangle |= QRect(measureViewer->projectPoint(point).toPoint(), QSize(1, 1));
        dragRegion(sphereRectangle.adjusted(-2, -2, 2, 2));
        check(measureViewer->selectedPointCount() == sphere.points.size(), "sphere region excludes background");
        measureFit->click();
        check(waitFor([&] { return measureCopy->isEnabled(); }) &&
              measureResult->text().contains(QStringLiteral("直径：20.50000 mm")) &&
              measureResult->text().contains(QStringLiteral("RMSE：0.25000 mm")), "sphere fit uses the selected surface");

        PointCloudGroupData layered;
        layered.points = {{-30, -30, 500}, {0, 0, 480}, {1, 1, 500}, {0, 0, 520}, {30, 30, 500}};
        layered.hasColor = true;
        layered.colors = {qRgb(1, 2, 3), qRgb(4, 5, 6), qRgb(7, 8, 9), qRgb(10, 11, 12), qRgb(13, 14, 15)};
        measureViewer->setGroups({layered, hidden});
        measureViewer->resetView();
        const auto middle = measureViewer->projectPoint(layered.points[1]).toPoint();
        dragRegion(QRect(middle-QPoint(12, 12), middle+QPoint(12, 12)));
        check(measureViewer->selectedPointCount() == 3, "region includes overlapping front and back points");
        dragRegion(measureViewer->rect());
        check(measureViewer->selectedPointCount() == 5, "left marquee adds to the current selection without duplicates");
        dragRegion(QRect(middle-QPoint(12, 12), middle+QPoint(12, 12)), Qt::ControlModifier);
        check(measureViewer->selectedPointCount() == 2, "Ctrl marquee subtracts front and back points");
        dragRegion(measureViewer->rect(), Qt::ControlModifier);
        check(measureViewer->selectedPointCount() == 0, "Ctrl marquee can cancel the entire selection");
        dragRegion(QRect(middle-QPoint(12, 12), middle+QPoint(12, 12)));
        deleteSelection();
        check(measureViewer->visiblePointCount() == 2 && measureViewer->canUndoPointRemoval(),
              "Del edits a selected fit region that Ctrl+Z can restore");
        undoDeletion();
        dragRegion(QRect(middle-QPoint(12, 12), middle+QPoint(12, 12)));
        measureMode->setCurrentIndex(measureMode->findText(QStringLiteral("删除点")));
        check(measureViewer->selectedPointCount() == 3 && deleteRegion->isEnabled(), "region survives a tool change");
        deleteSelection();
        const auto batchEdit = measureViewer->editedVisibleCloud();
        check(batchEdit.points == QVector<QVector3D>{layered.points[0], layered.points[4]} &&
              batchEdit.colors == QVector<quint32>{layered.colors[0], layered.colors[4]} &&
              measureViewer->selectedPointCount() == 0, "batch deletion preserves remaining coordinates and RGB");
        const auto batchOutput = taskInputs.filePath(QStringLiteral("batch_edit.ply"));
        saveEditedPointCloud(batchOutput, batchEdit);
        check(loadPlyPointCloud(batchOutput).points == batchEdit.points, "batch edit exports the retained points");
        undoDeletion();
        check(measureViewer->visiblePointGroups()[0] == layered.points &&
              !measureViewer->canUndoPointRemoval(), "one undo restores the entire batch");
        selectRegion->setChecked(false);
        pick(layered.points[0]);
        deleteSelection();
        check(measureViewer->visiblePointCount() == 4, "single deletion remains available");
        selectRegion->setChecked(true);
        dragRegion(measureViewer->rect());
        check(measureViewer->selectedPointCount() == 4, "full viewport selects all retained points");
        deleteRegion->click();
        check(measureViewer->pointCount() == 1 && measureViewer->visiblePointCount() == 0 &&
              measureViewer->canUndoPointRemoval() && !saveEdited->isEnabled(), "deleting the whole visible group can be undone");
        undoDeletion();
        check(measureViewer->visiblePointCount() == 4 && measureViewer->canUndoPointRemoval() &&
              measureViewer->editedVisibleCloud().colors == layered.colors.mid(1), "batch undo restores RGB and retains earlier history");
        undoDeletion();
        check(measureViewer->visiblePointGroups()[0] == layered.points, "mixed single and batch undo restores original order");
        const auto dragView = [&](Qt::MouseButton button, Qt::KeyboardModifiers modifiers, const QPoint& delta) {
            const QPointF start(measureViewer->rect().center());
            const QPointF end = start + QPointF(delta);
            QMouseEvent press(QEvent::MouseButtonPress, start, start, button, button, modifiers);
            QMouseEvent move(QEvent::MouseMove, end, end, Qt::NoButton, button, modifiers);
            QMouseEvent release(QEvent::MouseButtonRelease, end, end, button, Qt::NoButton, modifiers);
            QApplication::sendEvent(measureViewer, &press);
            QApplication::sendEvent(measureViewer, &move);
            QApplication::sendEvent(measureViewer, &release);
        };
        measureViewer->resetView();
        const auto beforeNavigation = measureViewer->projectPoint(layered.points[0]);
        dragView(Qt::MiddleButton, Qt::NoModifier, {35, 15});
        check(measureViewer->projectPoint(layered.points[0]) != beforeNavigation, "middle button rotates the view");
        measureViewer->resetView();
        dragView(Qt::MiddleButton, Qt::AltModifier, {35, 15});
        check(measureViewer->projectPoint(layered.points[0]) != beforeNavigation, "Alt and middle button pan the view");
        measureViewer->resetView();
        dragView(Qt::RightButton, Qt::ShiftModifier, {0, -25});
        check(measureViewer->projectPoint(layered.points[0]) != beforeNavigation, "Shift and right button zoom the view");
        measureViewer->resetView();
        dragView(Qt::RightButton, Qt::NoModifier, {35, 15});
        check(measureViewer->projectPoint(layered.points[0]) == beforeNavigation, "plain right drag keeps the view fixed");
        dragRegion(measureViewer->rect());
        measureViewer->setVisibleGroups({1});
        check(measureViewer->selectedPointCount() == 0 && !deleteRegion->isEnabled(), "changing visible groups clears the region");
        PointCloudGroupData dense;
        dense.points.fill(QVector3D(0, 0, 500), 2000003);
        dense.points.front() = {-30, -30, 500};
        dense.points.back() = {30, 30, 500};
        measureViewer->setGroups({std::move(dense)});
        measureViewer->resetView();
        dragRegion(measureViewer->rect());
        check(measureViewer->selectedPointCount() == 2000003 &&
              measureViewer->selectedPointCount() > measureViewer->displayedPointCount(),
              "region selection includes full-resolution points beyond the render budget");
        measureViewer->setGroups({});
        selectRegion->setChecked(false);
        fitScope->setCurrentIndex(0);
        previewTools->click();
        pages->setCurrentIndex(0);
        if (argc >= 4 && QString::fromLocal8Bit(argv[1]) == QStringLiteral("--point-cloud-screenshot")) {
            recordsButton->click();
            auto* oldRecords = measurement->findChild<QTableWidget*>("measurementRecordsTable");
            oldRecords->selectAll();
            measurement->findChild<QPushButton*>("measurementRemoveRecordsButton")->click();
            measurement->findChild<QDialog*>("measurementRecordsDialog")->hide();
            emit backend->projectorState(false, false);
            window.resize(argc >= 5 ? QString::fromLocal8Bit(argv[4]).toInt() : 1360,
                          argc >= 6 ? QString::fromLocal8Bit(argv[5]).toInt() : 900);
            window.showPointCloudPreview(QString::fromLocal8Bit(argv[3]));
            window.show();
            check(waitFor([&] { return viewer->pointCount() > 0 && viewer->renderingReady(); }),
                  "embedded point cloud loads and initializes OpenGL in the main window");
            const QString tool = argc >= 7 ? QString::fromLocal8Bit(argv[6]) : QString();
            if (!tool.isEmpty()) {
                check(tool == QStringLiteral("plane") || tool == QStringLiteral("sphere"),
                      "screenshot fit mode is plane or sphere");
                const int modeIndex = measureMode->findText(tool == QStringLiteral("sphere")
                    ? QStringLiteral("球面拟合") : QStringLiteral("平面拟合"));
                check(modeIndex >= 0, "requested screenshot tool exists");
                previewTools->click();
                check(waitFor([&] { return measureMode->view()->isVisible(); }), "clicking measurement opens the dropdown");
                measureMode->hidePopup();
                measureMode->setCurrentIndex(modeIndex);
            }
            if (argc >= 8 && QString::fromLocal8Bit(argv[7]) == QStringLiteral("region")) {
                fitScope->setCurrentIndex(0);
                measureFit->click();
                check(waitFor([&] { return measureCopy->isEnabled(); }), "real PLY full-cloud fit is retained before selecting a region");
                selectRegion->setChecked(true);
                const auto size = viewer->size();
                dragRegion(viewer->rect().adjusted(size.width()*4/10, size.height()*3/10,
                                                  -size.width()*4/10, -size.height()*3/10));
                check(viewer->selectedPointCount() >= 4, "real PLY region contains enough points to fit");
                PointCloudGroupData selected;
                for (const auto& group : viewer->selectedPointGroups()) selected.points += group;
                saveCleanedPointCloud(QFileInfo(QString::fromLocal8Bit(argv[2])).absolutePath() +
                                     QStringLiteral("/selected_surface.ply"), selected);
            }
            if (measureFit->isVisible()) {
                check(measurement->mapTo(previewPage, QPoint()).x() >=
                          viewer->mapTo(previewPage, QPoint(viewer->width(), 0)).x() &&
                          measureMode->isVisible(),
                      "measurement dropdown sits to the right of the cloud view");
                measureFit->click();
                check(waitFor([&] { return measureCopy->isEnabled(); }), "real PLY fit produces a result");
                check(waitFor([&] { return measureResult->height() >= measureResult->heightForWidth(measureResult->width()) &&
                                          measureBounds->height() >= measureBounds->heightForWidth(measureBounds->width()); }),
                      "sidebar shows all wrapped measurement lines");
                std::cout << measureResult->text().toUtf8().constData() << '\n';
                check(viewer->findChild<QFrame*>("fitDeviationLegend") &&
                      viewer->findChild<QFrame*>("fitDeviationLegend")->isVisible() &&
                      viewer->findChild<QLabel*>("deviationMaximum")->text() ==
                          QLatin1Char('+')+QString::number(viewer->surfaceFit().colorLimit(),'f',5) &&
                      viewer->findChild<QLabel*>("deviationZero")->text() == QStringLiteral("0.00000"),
                      "millimetre deviation legend is visible in the native view");
                static_cast<MeasurementPage*>(measurement)->exportFitCsv(
                    QFileInfo(QString::fromLocal8Bit(argv[2])).absolutePath() + QStringLiteral("/fit_result.csv"));
                const auto& fitted = viewer->surfaceFit();
                check(viewer->fitGeometryVertexCount() > 0 && showGeometry->isChecked(), "real PLY has fitted geometry");
                if (!fitted.sphere) {
                    for (const auto& group : (fitScope->currentData().toBool() ? viewer->selectedPointGroups() : viewer->visiblePointGroups()))
                        for (const auto& p : group) {
                            double u=0,v=0;
                            for (int axis=0;axis<3;++axis) { u+=(double(p[axis])-fitted.center[axis])*fitted.tangentU[axis];
                                                          v+=(double(p[axis])-fitted.center[axis])*fitted.tangentV[axis]; }
                            check(u>=fitted.planeBounds[0]-1e-6 && u<=fitted.planeBounds[1]+1e-6 &&
                                  v>=fitted.planeBounds[2]-1e-6 && v<=fitted.planeBounds[3]+1e-6,
                                  "plane patch bounds cover every full-resolution fitted point");
                        }
                }
            }
            check(viewer->isVisible() && !viewer->grabFramebuffer().isNull(),
                  "embedded preview produces an OpenGL framebuffer");
            app.processEvents();
            check(window.grab().save(QString::fromLocal8Bit(argv[2])), "point cloud page screenshot");
            if (!tool.isEmpty()) {
                check(viewer->findChild<QLabel*>("fitGeometryAnnotation") &&
                      viewer->findChild<QLabel*>("fitGeometryAnnotation")->isVisible(), "native fit annotation is visible");
                recordsButton->click();
                app.processEvents();
                auto* dialog = measurement->findChild<QDialog*>("measurementRecordsDialog");
                auto* table = dialog->findChild<QTableWidget*>("measurementRecordsTable");
                table->selectAll();
                app.processEvents();
                check(dialog->grab().save(QFileInfo(QString::fromLocal8Bit(argv[2])).absolutePath()+QStringLiteral("/records.png")),
                      "measurement records screenshot");
                static_cast<MeasurementPage*>(measurement)->exportRecordsCsv(
                    QFileInfo(QString::fromLocal8Bit(argv[2])).absolutePath()+QStringLiteral("/measurement_records.csv"));
                dialog->hide();
            }
            std::cout << "Embedded preview points: " << viewer->pointCount() << '\n';
        }
        if (argc >= 3 && QString::fromLocal8Bit(argv[1]) == QStringLiteral("--reconstruction-screenshot")) {
            emit backend->projectorState(false, false);
            window.resize(argc >= 4 ? QString::fromLocal8Bit(argv[3]).toInt() : 1360,
                          argc >= 5 ? QString::fromLocal8Bit(argv[4]).toInt() : 900);
            pages->setCurrentIndex(1);
            window.show();
            app.processEvents();
            auto *logGroup = window.findChild<QGroupBox *>("logGroup");
            auto *statusGroup = window.findChild<QGroupBox *>("groupStatusGroup");
            auto *subtitle = window.findChild<QLabel *>("subtitleLabel");
            check(logGroup && statusGroup && subtitle, "reconstruction layout controls exist");
            const QRect exports(exportGroup->mapTo(&window, QPoint()), exportGroup->size());
            const QRect logs(logGroup->mapTo(&window, QPoint()), logGroup->size());
            const QRect status(statusGroup->mapTo(&window, QPoint()), statusGroup->size());
            check(exports.bottom() < logs.top() && exports.left() == logs.left(),
                  "export settings appear above the terminal in the left column");
            check(status.left() > exports.right() && status.top() == exports.top() && status.bottom() == logs.bottom(),
                  "group status fills the right column across both left panels");
            check(subtitle->isHidden() && subtitle->text().isEmpty(), "Chinese header subtitle is removed");
            check(!window.windowIcon().pixmap(40, 40).isNull(), "application icon is decodable on the target platform");
            check(window.grab().save(QString::fromLocal8Bit(argv[2])), "reconstruction layout screenshot");
        }
        if (argc >= 3 && QString::fromLocal8Bit(argv[1]) == QStringLiteral("--screenshot")) {
            const int width = argc >= 5 ? QString::fromLocal8Bit(argv[4]).toInt() : 1360;
            const int height = argc >= 6 ? QString::fromLocal8Bit(argv[5]).toInt() : 900;
            window.resize(width, height);
            if (argc >= 4) {
                const auto style = window.styleSheet().replace(
                    QStringLiteral("font-size: 13px;"),
                    QStringLiteral("font-size: %1px;").arg(QString::fromLocal8Bit(argv[3])));
                window.setStyleSheet(style);
            }
            window.show();
            app.processEvents();
            auto *captureGroup = window.findChild<QGroupBox *>("captureGroup");
            auto *capturePath = window.findChild<QLineEdit *>("captureGroupOutputEdit");
            auto *captureAction = window.findChild<QPushButton *>("captureGroupButton");
            auto *serialConfig = window.findChild<QGroupBox *>("serialConfigGroup");
            auto *serialConnect = window.findChild<QPushButton *>("connectStageButton");
            auto *scanPlan = window.findChild<QGroupBox *>("scanPlanSettingsGroup");
            auto *demoAction = window.findChild<QPushButton *>("demoScanButton");
            auto *captureBrowse = window.findChild<QPushButton *>("browseCaptureGroupOutputButton");
            auto *serialPort = window.findChild<QComboBox *>("serialPortCombo");
            auto *serialParity = window.findChild<QComboBox *>("serialParityCombo");
            auto *scanTilt = window.findChild<QSpinBox *>("armTiltOffsetSpin");
            auto *scanSummary = window.findChild<QLabel *>("scanScheduleLabel");
            check(captureGroup && capturePath && captureAction && captureBrowse && serialConfig && serialConnect &&
                      serialPort && serialParity && scanPlan && scanTilt && scanSummary && demoAction,
                  "layout controls exist");
            check(window.grab().save(QString::fromLocal8Bit(argv[2])), "layout screenshot");
            check(captureGroup->rect().contains(captureAction->geometry()),
                  "single-group action stays inside its card");
            check(!capturePath->geometry().intersects(captureBrowse->geometry()),
                  "single-group path and browse button do not overlap");
            check(!capturePath->geometry().intersects(captureAction->geometry()),
                  "single-group path and action do not overlap");
            check(serialConfig->rect().contains(serialConnect->geometry()),
                  "serial connect button stays inside its panel");
            check(serialPort->geometry().bottom() < serialConnect->geometry().top(),
                  "serial rows do not collide with the connect button");
            check(serialParity->geometry().bottom() < serialConnect->geometry().top(),
                  "serial parity row stays above the connect button");
            check(scanPlan->rect().contains(demoAction->geometry()), "scan-plan actions stay inside their panel");
            check(scanTilt->geometry().bottom() < scanSummary->geometry().top(),
                  "scan summary stays below the tilt control");
            check(scanSummary->geometry().bottom() < demoAction->geometry().top(),
                  "demo action stays below the scan summary");
        }
        if (argc >= 3 && QString::fromLocal8Bit(argv[1]) == QStringLiteral("--led-dialog-screenshot")) {
            emit backend->projectorState(true, false);
            emit backend->projectorProjectionState(false);
            app.processEvents();
            ledEntry->click();
            app.processEvents();
            emit backend->projectorLedCurrentReadback(true, 999, 1250, 750, QStringLiteral("RGB 电流读取完成"));
            app.processEvents();
            check(ledDialog->grab().save(QString::fromLocal8Bit(argv[2])), "LED current dialog screenshot");
        }
        auto* meshPage=window.findChild<MeshPage*>(QStringLiteral("meshPage"));
        auto* meshInput=window.findChild<QLineEdit*>(QStringLiteral("meshInputEdit"));
        auto* meshStart=window.findChild<QPushButton*>(QStringLiteral("meshStartButton"));
        auto* meshExport=window.findChild<QPushButton*>(QStringLiteral("meshExportButton"));
        check(meshPage && meshInput && meshStart && meshExport,"mesh page controls exist");
        meshPage->startMeshing();
        check(!meshPage->isProcessing() && !meshExport->isEnabled(),"empty mesh input does not start processing");
        QTemporaryDir meshFixture;
        const auto meshInputPath=meshFixture.filePath(QStringLiteral("surface.ply"));
        {
            QFile file(meshInputPath); check(file.open(QIODevice::WriteOnly),"mesh UI fixture");
            QByteArray text="ply\nformat ascii 1.0\nelement vertex 625\nproperty float x\nproperty float y\nproperty float z\nend_header\n";
            for(int y=0;y<25;++y) for(int x=0;x<25;++x) {
                const double theta=x*6.283185307179586/25,phi=(y+.5)*3.141592653589793/25;
                text+=QByteArray::number(3*std::sin(phi)*std::cos(theta))+' '+
                    QByteArray::number(3*std::sin(phi)*std::sin(theta))+' '+QByteArray::number(400+3*std::cos(phi))+'\n';
            }
            check(file.write(text)==text.size(),"write mesh fixture");
        }
        meshPage->setFusedPointCloud(meshInputPath);
        check(meshInput->text()==meshInputPath,"latest fused result supplies initial mesh input");
        meshStart->click();
        check(!meshStart->isEnabled() && !meshExport->isEnabled(),"mesh UI disables conflicting actions during worker");
        QElapsedTimer meshTimer; meshTimer.start();
        while(meshTimer.elapsed()<15000 && meshPage->result().triangles.isEmpty() && meshPage->result().error.isEmpty()) {
            app.processEvents(); QThread::msleep(5);
        }
        app.processEvents();
        check(!meshPage->result().triangles.isEmpty() && meshStart->isEnabled() && meshExport->isEnabled(),"background mesh result updates preview and export controls");
        if(argc>=4 && QString::fromLocal8Bit(argv[1])==QStringLiteral("--mesh-screenshot")) {
            meshInput->setText(QString::fromLocal8Bit(argv[3]));
            pages->setCurrentWidget(meshPage); window.resize(1360,900); window.show();
            meshPage->startMeshing(); meshTimer.restart();
            while(meshTimer.elapsed()<90000 && meshPage->result().triangles.isEmpty() && meshPage->result().error.isEmpty()) {
                app.processEvents(); QThread::msleep(10);
            }
            check(!meshPage->result().triangles.isEmpty(),"real fused mesh UI result");
            auto* meshViewer=meshPage->findChild<PointCloudViewer*>(QStringLiteral("meshViewer"));
            meshTimer.restart();
            while(meshTimer.elapsed()<5000 && !meshViewer->renderingReady()) { app.processEvents(); QThread::msleep(10); }
            check(meshViewer->renderingReady(),"mesh page native OpenGL rendering");
            meshViewer->grabFramebuffer(); app.processEvents();
            check(window.grab().save(QString::fromLocal8Bit(argv[2])),"mesh page screenshot");
        }
        meshInput->setText(meshFixture.filePath(QStringLiteral("other.ply")));
        check(meshPage->result().triangles.isEmpty() && !meshExport->isEnabled(),"changing mesh input invalidates old result");
        backend->shutdown();
#ifdef _WIN32
        checkSingleViewStorage();
#endif
        return 0;
    } catch (const std::exception &error) {
        std::cerr << error.what() << std::endl;
        return 1;
    }
}
