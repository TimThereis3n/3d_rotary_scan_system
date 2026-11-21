#include "main_window.h"
#include "ui_main_window.h"
#include "point_cloud_preview.h"
#include "cloud_cleanup.h"
#include "point_cloud_data.h"
#include "mesh_page.h"
#include "measurement_page.h"
#include "manual_alignment_page.h"
#include "led_current_dialog.h"
#include "task_paths.h"
#include "mobile_connection_dialog.h"

#include <QAbstractItemView>
#include <QAbstractSpinBox>
#include <QCoreApplication>
#include <QCheckBox>
#include <QCloseEvent>
#include <QComboBox>
#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QDoubleSpinBox>
#include <QEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QFutureWatcher>
#include <QtConcurrent/QtConcurrentRun>
#include <QFrame>
#include <QHeaderView>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QScrollArea>
#include <QVBoxLayout>
#include <QIcon>
#include <QLineEdit>
#include <QLabel>
#include <QLayout>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QPixmap>
#include <QList>
#include <QProcessEnvironment>
#include <QRegularExpression>
#include <QSignalBlocker>
#include <QScreen>
#include <QSettings>
#include <QSpinBox>
#include <QStatusBar>
#include <QTableWidget>
#include <QTableWidgetItem>
#include <QTimer>
#include <QToolButton>
#include <QTextCursor>
#include <QUrl>
#include <QUuid>
#include <QtMath>
#include <stdexcept>

#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#endif

struct CleanupExport {
    QString path;
    QString error;
    qsizetype inputPoints = 0;
    qsizetype keptPoints = 0;
    qsizetype referenceRemoved = 0;
    qsizetype supportRemoved = 0;
};

namespace {
// Save GUI preferences only; loading preferences must not start hardware actions.
const char* settingProperty(QWidget* widget) {
    if (widget->objectName().isEmpty() || widget->objectName().startsWith(QStringLiteral("qt_"))) return nullptr;
    if (qobject_cast<QSpinBox*>(widget) || qobject_cast<QDoubleSpinBox*>(widget)) return "value";
    if (qobject_cast<QCheckBox*>(widget)) return "checked";
    if (qobject_cast<QComboBox*>(widget)) return "currentText";
    if (qobject_cast<QLineEdit*>(widget) &&
        !qobject_cast<QAbstractSpinBox*>(widget->parentWidget())) return "text";
    return nullptr;
}

QString preferredPointCloudDirectory(const Ui::MainWindow* ui) {
    const QStringList paths = {ui->rotaryRebuildOutputEdit->text(),
        ui->rotaryCaptureReconstructOutputEdit->text(), ui->singleCaptureOutputEdit->text(),
        ui->rebuildGroupOutputEdit->text()};
    for (const auto& path : paths) if (!path.trimmed().isEmpty()) return path;
    return QDir::homePath();
}

QDir projectRoot() {
    QDir directory(QCoreApplication::applicationDirPath());
    for (int level = 0; level < 8; ++level) {
        if (directory.exists(QStringLiteral("applications/reconstruction_cpp")) &&
            directory.exists(QStringLiteral("applications/reconstruction_gui"))) return directory;
        if (!directory.cdUp()) break;
    }
    return QDir(QCoreApplication::applicationDirPath());
}

void setDefaultPath(QLineEdit* edit, const QDir& root, const QString& relativePath) {
    if (edit->text().trimmed().isEmpty()) edit->setText(root.filePath(relativePath));
}

QString executablePath(const QDir& root, const QStringList& relativeCandidates) {
    for (const auto& relative : relativeCandidates) {
        const QString path = QDir::cleanPath(root.filePath(relative));
        if (QFileInfo(path).isFile()) return path;
    }
    throw std::runtime_error("Required backend executable was not found in its build directory.");
}

bool directoryIsEmptyOrMissing(const QString& path) {
    const QFileInfo info(path);
    if (!info.exists()) return true;
    if (!info.isDir()) return false;
    return QDir(path).entryList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System).isEmpty();
}

QString newCancelFilePath() {
    return QDir(QDir::tempPath()).filePath(QStringLiteral("3d_rotate_cancel_%1.flag")
        .arg(QUuid::createUuid().toString(QUuid::WithoutBraces)));
}

int sequentialGroupCount(const QString& path) {
    const QFileInfo info(path);
    if (!info.isDir()) throw std::runtime_error("The selected rotary image directory does not exist.");
    const QRegularExpression groupPattern(QStringLiteral("^group_(\\d+)$"));
    QDir root(info.absoluteFilePath());
    const QStringList names = root.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name).filter(groupPattern);
    if (names.size() < 2) throw std::runtime_error("Rotary reconstruction requires at least two group_NNN folders.");
    for (int group = 1; group <= names.size(); ++group) {
        const QString expected = QStringLiteral("group_%1").arg(group, 3, 10, QLatin1Char('0'));
        if (!names.contains(expected))
            throw std::runtime_error("Rotary image folders must be numbered continuously from group_001.");
    }
    return names.size();
}

QString outputPathForTimestamp(const QString& parent, const QString& prefix) {
    return QDir(parent).filePath(prefix + QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd_HHmmss_zzz")));
}
}

MainWindow::MainWindow(QWidget* parent)
    : QMainWindow(parent), ui_(new Ui::MainWindow) {
ui_->setupUi(this);
    buildParameterPage();
    pointCloudPreview_ = new PointCloudPreviewDialog(ui_->mainPages, true);
    pointCloudPreview_->setObjectName(QStringLiteral("pointCloudPreviewPage"));
    ui_->mainPages->addTab(pointCloudPreview_, QStringLiteral("点云预览"));
    meshPage_ = new MeshPage(ui_->mainPages);
    connect(meshPage_, &MeshPage::publicationStateChanged, this, &MainWindow::updateMobilePublication);
    // Escape Qt's mnemonic marker so the tab displays one literal ampersand.
    ui_->mainPages->addTab(meshPage_, QStringLiteral("网格化&&填充"));
    ui_->mainPages->addTab(new ManualAlignmentPage(ui_->mainPages), QStringLiteral("手动特征对齐"));
    mobileDialog_ = new MobileConnectionDialog(ui_->mainPages);
    mobileDialog_->setCloudConverter([](const QString& source,const QString& destination) {
        savePointCloud(destination,loadPointCloud(source));
    });
    ui_->mainPages->addTab(mobileDialog_, QStringLiteral("数据发布"));
    updateMobilePublication();
    measurementPage_ = new MeasurementPage(pointCloudPreview_);
    pointCloudPreview_->setToolPanel(measurementPage_);
    ledCurrentDialog_ = new LedCurrentDialog(this);
    ui_->hardwarePageLayout->setColumnStretch(0, 39);
    ui_->hardwarePageLayout->setColumnStretch(1, 23);
    ui_->hardwarePageLayout->setColumnStretch(2, 38);
    ui_->hardwarePageLayout->setRowStretch(0, 1);
    ui_->hardwarePageLayout->setRowStretch(1, 1);
    ui_->reconstructionPageLayout->setStretch(2, 1);
    ui_->reconstructionResultsLayout->setStretch(0, 1);
    ui_->reconstructionResultsLayout->setStretch(1, 1);
    ui_->scanParametersLayout->setStretch(0, 1);
    ui_->scanParametersLayout->setStretch(1, 1);
    setWindowIcon(QIcon(QStringLiteral(":/icons/GUI.png")));
    ui_->appIconLabel->setPixmap(windowIcon().pixmap(40, 40));
    ui_->groupStatusTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    ui_->groupStatusTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    ui_->groupStatusTable->verticalHeader()->hide();
    ui_->groupStatusTable->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    ui_->groupStatusTable->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    ui_->groupStatusTable->horizontalHeader()->setSectionResizeMode(5, QHeaderView::ResizeToContents);
    ui_->cameraPreviewViewport->installEventFilter(this);
    setStyleSheet("QMainWindow { background: #f4f9fc; }"
                  "QWidget { color: #202a33; font-size: 13px; }"
                  "QGroupBox { background: #ffffff; border: 1px solid #c8e3f2; border-radius: 6px; margin-top: 6px; padding-top: 4px; }"
                  "QGroupBox::title { color: #1677b8; font-weight: 600; subcontrol-origin: margin; left: 10px; padding: 0 4px; }"
                  "QLineEdit, QComboBox, QSpinBox, QDoubleSpinBox, QPlainTextEdit, QTableWidget { background: #ffffff; border: 1px solid #c4d8e4; padding: 2px; }"
                  "QPushButton { background: #ffffff; border: 1px solid #9bcbe3; border-radius: 4px; padding: 4px 8px; }"
                  "QPushButton:enabled:hover { background: #e8f6fd; border-color: #43a9d7; }"
                  "QPushButton:enabled:pressed { background: #d2edf9; }"
                  "QPushButton:disabled { background: #edf0f2; color: #a0a8b0; border-color: #d4dbe0; }");

    loadSettings();
    // Start in free run even when a previous session saved TriggerMode=On.
    ui_->cameraTriggerModeCombo->setCurrentIndex(0);
#ifdef Q_OS_LINUX
    ui_->serialPortCombo->clear();
    ui_->serialPortCombo->addItem(QStringLiteral("ttyUSB1"));
#endif
    syncParameterControlsToHardwarePage();
    // Qt uses logical pixels here; do not size the window from physical monitor pixels.
    if (const auto* display = screen()) {
        const QSize available = display->availableGeometry().size();
        resize(qMin(width(), qRound(available.width() * 0.96)),
               qMin(height(), qRound(available.height() * 0.94)));
    }
    ui_->rootLayout->setSpacing(6);
    ui_->rootLayout->setContentsMargins(8, 6, 8, 6);
    ui_->headerLayout->setSpacing(8);
    ui_->calibrationLayout->setVerticalSpacing(4);
    ui_->calibrationLayout->setContentsMargins(8, 4, 8, 6);
    ui_->cameraLayout->setAlignment(Qt::AlignTop);
    ui_->projectorLayout->setAlignment(Qt::AlignTop);
    ui_->serialConfigLayout->setAlignment(Qt::AlignTop);
    ui_->cameraDeviceRow->setStretch(1, 1);
    ui_->stageLayout->setColumnStretch(0, 2);
    ui_->stageLayout->setColumnStretch(1, 1);
    // Keep controls legible on both pages; only data views scroll internally.
    for (auto* widget : ui_->centralwidget->findChildren<QWidget*>()) {
        if (qobject_cast<QPushButton*>(widget) || qobject_cast<QLineEdit*>(widget) ||
            qobject_cast<QComboBox*>(widget) || qobject_cast<QAbstractSpinBox*>(widget))
            widget->setMinimumHeight(qMax(28, widget->sizeHint().height()));
    }
    const auto root = projectRoot();
    ui_->retainCaptureImagesCheck->setToolTip(QStringLiteral(
        "仅控制单视角采集与重建中新拍摄的原图。勾选后保存在所选输出目录的 group_images/group_1；"
        "不勾选则在任务结束后清理临时原图。已有图片重建只读取输入原图，不复制。"));
    setDefaultPath(ui_->cameraCalibrationEdit, root, QStringLiteral("applications/PST16_CyclicGC/matlab/depth_results/calibration_measured_20261105/continuous_mapping/native_runtime.yml"));
    setDefaultPath(ui_->calibrationEdit, root, QStringLiteral("applications/PST16_CyclicGC/matlab/depth_results/calibration_measured_20261105/depth_calibration_t16_cyclic.mat"));
    ui_->calibrationGroup->setTitle(QStringLiteral("T16 标定（16像素周期，16帧）"));
    ui_->cameraCalibrationLabel->setText(QStringLiteral("相机与连续映射"));
    ui_->cameraCalibrationEdit->setToolTip(QStringLiteral("与深度标定配套导出的T16运行参数；程序会核对标定文件SHA256，拒绝混用。"));
    setDefaultPath(ui_->captureGroupOutputEdit, root, QStringLiteral("applications/image_saved/gui_single_group"));
    setDefaultPath(ui_->rebuildGroupInputEdit, root, QStringLiteral("applications/image_saved/group_1"));
    setDefaultPath(ui_->rebuildGroupOutputEdit, root, QStringLiteral("applications/reconstruction_cpp/results/current/single_group"));
    setDefaultPath(ui_->singleCaptureOutputEdit, root, QStringLiteral("applications/reconstruction_cpp/results/current/single_view"));
    setDefaultPath(ui_->rotaryCaptureOutputEdit, root, QStringLiteral("applications/image_saved/gui_rotary_scan"));
    setDefaultPath(ui_->rotaryRebuildInputEdit, root, QStringLiteral("applications/image_saved/rotary_scan"));
    setDefaultPath(ui_->rotaryRebuildOutputEdit, root, QStringLiteral("applications/reconstruction_cpp/results/current/gui_full_rebuild"));
    setDefaultPath(ui_->rotaryCaptureReconstructOutputEdit, root, QStringLiteral("applications/reconstruction_cpp/results/current/gui_online_scan"));
    rebuildGroupStatusTable();
    updateScanSchedule();
    appendLog(QStringLiteral("扫描工作台已就绪；设备控制后端可用，启动时不连接或移动设备。"));
    connect(ui_->clearSerialReceiveButton, &QPushButton::clicked,
        ui_->serialReceiveOutput, &QPlainTextEdit::clear);
    // Text codecs preserve incomplete multibyte characters between serial reads.
    const auto updateReceiveMode = [this] {
        ui_->serialTextEncodingCombo->setEnabled(ui_->serialReceiveModeCombo->currentIndex() == 1);
    };
    connect(ui_->serialReceiveModeCombo, &QComboBox::currentIndexChanged, this,
        [updateReceiveMode](int) { updateReceiveMode(); });
    updateReceiveMode();

    connect(ui_->browseCalibrationButton, &QPushButton::clicked, this, [this] {
        const auto file = QFileDialog::getOpenFileName(this, QStringLiteral("选择深度标定文件"),
            ui_->calibrationEdit->text(), QStringLiteral("标定文件 (*.mat *.yml *.yaml);;所有文件 (*.*)"));
        if (!file.isEmpty()) ui_->calibrationEdit->setText(file);
    });
    connect(ui_->browseCameraCalibrationButton, &QPushButton::clicked, this, [this] {
        const auto file = QFileDialog::getOpenFileName(this, QStringLiteral("选择相机标定 YAML"),
            ui_->cameraCalibrationEdit->text(), QStringLiteral("相机标定 (*.yml *.yaml);;所有文件 (*.*)"));
        if (!file.isEmpty()) ui_->cameraCalibrationEdit->setText(file);
    });
    const QList<QPair<QPushButton*, QLineEdit*>> directoryButtons = {
        {ui_->browseCaptureGroupOutputButton, ui_->captureGroupOutputEdit},
        {ui_->browseRebuildGroupInputButton, ui_->rebuildGroupInputEdit},
        {ui_->browseRebuildGroupOutputButton, ui_->rebuildGroupOutputEdit},
        {ui_->browseSingleCaptureOutputButton, ui_->singleCaptureOutputEdit},
        {ui_->browseRotaryCaptureOutputButton, ui_->rotaryCaptureOutputEdit},
        {ui_->browseRotaryRebuildInputButton, ui_->rotaryRebuildInputEdit},
        {ui_->browseRotaryRebuildOutputButton, ui_->rotaryRebuildOutputEdit},
        {ui_->browseRotaryCaptureReconstructOutputButton, ui_->rotaryCaptureReconstructOutputEdit}
    };
    for (const auto& pair : directoryButtons) {
        connect(pair.first, &QPushButton::clicked, this, [this, pair] {
            chooseDirectory(QStringLiteral("选择目录"), pair.second);
        });
    }

    connectTaskBackend();
    auto* mobileProgressTimer=new QTimer(this);
    connect(mobileProgressTimer,&QTimer::timeout,this,&MainWindow::updateMobileProgress);
    mobileProgressTimer->start(1000); updateMobileProgress();
    connect(ui_->captureGroupButton, &QPushButton::clicked, this,
        [this] { startTask(TaskKind::CaptureSingleGroup); });
    connect(ui_->rotaryCaptureButton, &QPushButton::clicked, this,
        [this] { startTask(TaskKind::CaptureRotary); });
    connect(ui_->demoScanButton, &QPushButton::clicked, this,
        [this] { startTask(TaskKind::Demo); });
    connect(ui_->rebuildGroupButton, &QPushButton::clicked, this,
        [this] { startTask(TaskKind::RebuildSingleGroup); });
    connect(ui_->rotaryRebuildButton, &QPushButton::clicked, this,
        [this] { startTask(TaskKind::RebuildRotary); });
    connect(ui_->singleCaptureReconstructButton, &QPushButton::clicked, this,
        [this] { startTask(TaskKind::CaptureAndRebuildSingle); });
    connect(ui_->rotaryCaptureReconstructButton, &QPushButton::clicked, this,
        [this] { startTask(TaskKind::CaptureAndRebuildRotary); });
    connect(ui_->stopTaskButton, &QPushButton::clicked, this, &MainWindow::requestStopTask);
    ui_->stopTaskButton->setToolTip(QStringLiteral(
        "停止当前采集、重建或投影与运动任务。采集会在当前组结束后安全停止。"));
    ui_->stopCaptureButton->setToolTip(QStringLiteral(
        "停止硬件页当前实时预览、单帧等待、云台运动和投影。"));
    ui_->demoScanButton->setToolTip(QStringLiteral(
        "按扫描计划演示投影和运动，不连接相机、不采集图像。"));
    connectHardwareBackend();
    connect(ui_->actionSaveSettings, &QAction::triggered, this, &MainWindow::saveSettings);
    connect(ui_->actionLoadSettings, &QAction::triggered, this, [this, updateReceiveMode] {
        loadSettings();
        updateReceiveMode();
        updateScanSchedule();
        updateHardwareControls();
    });
    connect(ui_->actionExit, &QAction::triggered, this, &QWidget::close);
    connect(ui_->actionClearLog, &QAction::triggered, ui_->terminalOutput, &QPlainTextEdit::clear);
    auto* mobileAction = ui_->menuTools->addAction(QStringLiteral("连接手机"));
    connect(mobileAction, &QAction::triggered, this, [this] {
        updateMobilePublication();
        ui_->mainPages->setCurrentWidget(mobileDialog_);
    });
    auto* mobileButton = new QToolButton(ui_->menubar);
    mobileButton->setObjectName(QStringLiteral("mobileConnectionButton"));
    mobileButton->setDefaultAction(mobileAction);
    ui_->menubar->setCornerWidget(mobileButton, Qt::TopRightCorner);
    connect(ui_->actionAbout, &QAction::triggered, this, [this] {
        QMessageBox::information(this, QStringLiteral("关于"),
            QStringLiteral("Structured Light 3D Scanner\n结构光三维扫描工作台\nQt Widgets 界面初稿"));
    });
    connect(ui_->actionOpenPointCloud, &QAction::triggered, this, [this] {
        const auto file = QFileDialog::getOpenFileName(this, QStringLiteral("打开点云"),
            preferredPointCloudDirectory(ui_), pointCloudOpenFilter());
        if (!file.isEmpty()) showPointCloudPreview(file);
    });
    connect(ui_->armTiltOffsetSpin, &QSpinBox::valueChanged, this,
        [this] { updateScanSchedule(); });
    connect(ui_->actionOpenResults, &QAction::triggered, this, [this] {
        const auto path = preferredPointCloudDirectory(ui_);
        if (!QDir(path).exists()) appendLog(QStringLiteral("结果目录不存在：") + path);
        else if (!QDesktopServices::openUrl(QUrl::fromLocalFile(QDir(path).absolutePath())))
            appendLog(QStringLiteral("无法打开结果目录。"));
    });
}

MainWindow::~MainWindow() {
    if (cleanupWatcher_) {
        disconnect(cleanupWatcher_, nullptr, this, nullptr);
        cleanupWatcher_->waitForFinished();
    }
    if (hardware_) hardware_->shutdown();
    delete ui_;
}

void MainWindow::appendLog(const QString& message) {
    ui_->terminalOutput->appendPlainText(
        QDateTime::currentDateTime().toString(QStringLiteral("[hh:mm:ss] ")) + message);
    statusBar()->showMessage(message);
}

void MainWindow::buildParameterPage() {
    parameterPage_ = new QWidget(ui_->mainPages);
    parameterPage_->setObjectName(QStringLiteral("parameterConfigurationPage"));
    auto* pageLayout = new QVBoxLayout(parameterPage_);
    pageLayout->setContentsMargins(8, 8, 8, 8);
    pageLayout->setSpacing(8);

    auto* intro = new QLabel(QStringLiteral(
        "默认值用于展示；写入后参数会保存到本机设置，并供后续采集或重建任务使用。"
        "只有设备已连接时，设备参数才会显示真实回读值。"), parameterPage_);
    intro->setWordWrap(true);
    intro->setStyleSheet(QStringLiteral("color: #526b7a; padding: 4px;"));
    pageLayout->addWidget(intro);

    auto* scroll = new QScrollArea(parameterPage_);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    auto* content = new QWidget(scroll);
    auto* sections = new QGridLayout(content);
    sections->setContentsMargins(4, 4, 4, 4);
    sections->setSpacing(8);
    sections->setColumnStretch(0, 1);
    sections->setColumnStretch(1, 1);

    const auto makeSection = [content](const QString& title, const QString& name,
                                       QGridLayout*& grid) {
        auto* section = new QGroupBox(title, content);
        section->setObjectName(name);
        grid = new QGridLayout(section);
        grid->setHorizontalSpacing(8);
        grid->setVerticalSpacing(6);
        grid->setContentsMargins(10, 16, 10, 10);
        const QStringList headings = {QStringLiteral("参数"), QStringLiteral("默认值"),
                                      QStringLiteral("写入值"), QStringLiteral("当前值"), QStringLiteral("操作")};
        for (int column = 0; column < headings.size(); ++column) {
            auto* heading = new QLabel(headings[column], section);
            heading->setStyleSheet(QStringLiteral("color: #587181; font-weight: 600;"));
            grid->addWidget(heading, 0, column);
        }
        grid->setColumnStretch(0, 1);
        grid->setColumnStretch(2, 1);
        grid->setColumnStretch(3, 1);
        return section;
    };
    const auto addRow = [this](QGridLayout* grid, int row, const QString& title,
                               const QString& defaultValue, QWidget* editor,
                               const QString& key, QPushButton* writeButton) {
        auto* label = new QLabel(title, grid->parentWidget());
        label->setWordWrap(true);
        grid->addWidget(label, row, 0);
        grid->addWidget(new QLabel(defaultValue, grid->parentWidget()), row, 1);
        grid->addWidget(editor, row, 2);
        auto* current = new QLabel(QStringLiteral("当前值：") + defaultValue, grid->parentWidget());
        current->setObjectName(key + QStringLiteral("CurrentLabel"));
        current->setWordWrap(true);
        current->setMinimumWidth(150);
        grid->addWidget(current, row, 3);
        if (writeButton) grid->addWidget(writeButton, row, 4);
        parameterCurrentLabels_.insert(key, current);
    };
    const auto makeWriteButton = [content](const QString& name) {
        auto* button = new QPushButton(QStringLiteral("写入"), content);
        button->setObjectName(name);
        return button;
    };
    const auto makeFeedback = [this](QGridLayout* grid, int row, const QString& section) {
        auto* feedback = new QLabel(QStringLiteral("尚未写入"), grid->parentWidget());
        feedback->setObjectName(section + QStringLiteral("WriteStatus"));
        feedback->setWordWrap(true);
        feedback->setStyleSheet(QStringLiteral("color: #647887;"));
        grid->addWidget(feedback, row, 0, 1, 5);
        parameterFeedbackLabels_.insert(section, feedback);
    };
    const auto integerInput = [content](const QString& name, int minimum, int maximum,
                                        int value, const QString& suffix = QString()) {
        auto* input = new QSpinBox(content);
        input->setObjectName(name);
        input->setRange(minimum, maximum);
        input->setValue(value);
        input->setSuffix(suffix);
        input->setKeyboardTracking(false);
        return input;
    };
    const auto doubleInput = [content](const QString& name, double minimum, double maximum,
                                       double value, int decimals, const QString& suffix,
                                       double step = 0.1) {
        auto* input = new QDoubleSpinBox(content);
        input->setObjectName(name);
        input->setRange(minimum, maximum);
        input->setDecimals(decimals);
        input->setSingleStep(step);
        input->setValue(value);
        input->setSuffix(suffix);
        input->setKeyboardTracking(false);
        return input;
    };

    QGridLayout* cameraGrid = nullptr;
    auto* cameraSection = makeSection(QStringLiteral("相机参数"), QStringLiteral("cameraParameterSection"), cameraGrid);
    parameterSingleExposureSpin_ = integerInput(QStringLiteral("parameterSingleExposureSpin"), 1, 1000000, 80000,
                                                 QStringLiteral(" μs"));
    parameterMultiExposureSpin_ = integerInput(QStringLiteral("parameterMultiExposureSpin"), 1, 1000000, 80000,
                                                QStringLiteral(" μs"));
    parameterTriggerSourceCombo_ = new QComboBox(content);
    parameterTriggerSourceCombo_->setObjectName(QStringLiteral("parameterTriggerSourceCombo"));
    parameterTriggerSourceCombo_->addItems({QStringLiteral("Line 1"), QStringLiteral("Line 3"), QStringLiteral("Line 4")});
    parameterTriggerSourceCombo_->setCurrentIndex(1);
    auto* singleExposureButton = makeWriteButton(QStringLiteral("writeSingleExposureButton"));
    auto* multiExposureButton = makeWriteButton(QStringLiteral("writeMultiExposureButton"));
    auto* triggerSourceButton = makeWriteButton(QStringLiteral("writeTriggerSourceButton"));
    addRow(cameraGrid, 1, QStringLiteral("单视角采集曝光时间"), QStringLiteral("80000 μs（1..1,000,000）"),
           parameterSingleExposureSpin_, QStringLiteral("singleExposure"), singleExposureButton);
    addRow(cameraGrid, 2, QStringLiteral("多视角采集曝光时间"), QStringLiteral("80000 μs（1..1,000,000）"),
           parameterMultiExposureSpin_, QStringLiteral("multiExposure"), multiExposureButton);
    addRow(cameraGrid, 3, QStringLiteral("相机硬件触发源"), QStringLiteral("Line 3（Line 1 / 3 / 4）"),
           parameterTriggerSourceCombo_, QStringLiteral("triggerSource"), triggerSourceButton);
    makeFeedback(cameraGrid, 4, QStringLiteral("camera"));
    sections->addWidget(cameraSection, 0, 0);
    connect(singleExposureButton, &QPushButton::clicked, this, [this] { applyCameraParameter(1); });
    connect(multiExposureButton, &QPushButton::clicked, this, [this] { applyCameraParameter(2); });
    connect(triggerSourceButton, &QPushButton::clicked, this, [this] { applyCameraParameter(3); });

    QGridLayout* projectorGrid = nullptr;
    auto* projectorSection = makeSection(QStringLiteral("投影仪参数"), QStringLiteral("projectorParameterSection"), projectorGrid);
    parameterLedCurrentSpin_ = integerInput(QStringLiteral("parameterLedCurrentSpin"), 305, 2500, 305,
                                             QStringLiteral(" mA"));
    auto* ledWriteButton = makeWriteButton(QStringLiteral("writeLedCurrentButton"));
    addRow(projectorGrid, 1, QStringLiteral("RGB LED 每路电流"), QStringLiteral("305 mA（305..2500）"),
           parameterLedCurrentSpin_, QStringLiteral("ledCurrent"), ledWriteButton);
    makeFeedback(projectorGrid, 2, QStringLiteral("projector"));
    sections->addWidget(projectorSection, 0, 1);
    connect(ledWriteButton, &QPushButton::clicked, this, &MainWindow::applyLedCurrentParameter);

    QGridLayout* servoGrid = nullptr;
    auto* servoSection = makeSection(QStringLiteral("舵机参数"), QStringLiteral("servoParameterSection"), servoGrid);
    parameterPanSpeedSpin_ = integerInput(QStringLiteral("parameterPanSpeedSpin"), -127, 127, 75);
    parameterPanSpeedSpin_->setToolTip(QStringLiteral("有效范围 -127..-1 或 1..127；0 表示停止，不可作为运行速度。"));
    parameterPanDurationSpin_ = integerInput(QStringLiteral("parameterPanDurationSpin"), 1, 60000, 400,
                                              QStringLiteral(" ms"));
    parameterArmTiltOffsetSpin_ = integerInput(QStringLiteral("parameterArmTiltOffsetSpin"), 0, 35, 15,
                                                QStringLiteral("°"));
    addRow(servoGrid, 1, QStringLiteral("云台 PAN 速度"), QStringLiteral("75（范围 ±1..127）"),
           parameterPanSpeedSpin_, QStringLiteral("panSpeed"), nullptr);
    addRow(servoGrid, 2, QStringLiteral("云台单次转动时间"), QStringLiteral("400 ms（1..60000）"),
           parameterPanDurationSpin_, QStringLiteral("panDuration"), nullptr);
    addRow(servoGrid, 3, QStringLiteral("摇臂俯仰偏移"), QStringLiteral("15°（0..35）"),
           parameterArmTiltOffsetSpin_, QStringLiteral("armTiltOffset"), nullptr);
    auto* servoWriteButton = new QPushButton(QStringLiteral("写入舵机参数"), content);
    servoWriteButton->setObjectName(QStringLiteral("writeServoParametersButton"));
    servoGrid->addWidget(servoWriteButton, 4, 0, 1, 5);
    makeFeedback(servoGrid, 5, QStringLiteral("servo"));
    sections->addWidget(servoSection, 1, 0);
    connect(servoWriteButton, &QPushButton::clicked, this, &MainWindow::applyServoParameters);

    QGridLayout* reconstructionGrid = nullptr;
    auto* reconstructionSection = makeSection(QStringLiteral("重建参数"), QStringLiteral("reconstructionParameterSection"),
                                               reconstructionGrid);
    parameterSingleDepthMinSpin_ = doubleInput(QStringLiteral("parameterSingleDepthMinSpin"), 1, 2000, 200, 1,
                                                QStringLiteral(" mm"), 1);
    parameterSingleDepthMaxSpin_ = doubleInput(QStringLiteral("parameterSingleDepthMaxSpin"), 1, 2000, 500, 1,
                                                QStringLiteral(" mm"), 1);
    parameterMultiDepthMinSpin_ = doubleInput(QStringLiteral("parameterMultiDepthMinSpin"), 1, 2000, 300, 1,
                                               QStringLiteral(" mm"), 1);
    parameterMultiDepthMaxSpin_ = doubleInput(QStringLiteral("parameterMultiDepthMaxSpin"), 1, 2000, 500, 1,
                                               QStringLiteral(" mm"), 1);
    parameterPointVoxelSpin_ = doubleInput(QStringLiteral("parameterPointVoxelSpin"), 0.01, 10, 0.2, 3,
                                           QStringLiteral(" mm"), 0.05);
    parameterStatisticalFilterCheck_ = new QCheckBox(QStringLiteral("启用统计离群点滤波"), content);
    parameterStatisticalFilterCheck_->setObjectName(QStringLiteral("parameterStatisticalFilterCheck"));
    parameterStatisticalFilterCheck_->setChecked(true);
    parameterStatisticalNeighborsSpin_ = integerInput(QStringLiteral("parameterStatisticalNeighborsSpin"), 1, 256, 24);
    parameterStatisticalStdSpin_ = doubleInput(QStringLiteral("parameterStatisticalStdSpin"), 0.1, 10, 1.5, 2,
                                                QString(), 0.1);
    addRow(reconstructionGrid, 1, QStringLiteral("单视角深度下限"), QStringLiteral("200 mm（1..2000）"), parameterSingleDepthMinSpin_,
           QStringLiteral("singleDepthMin"), nullptr);
    addRow(reconstructionGrid, 2, QStringLiteral("单视角深度上限"), QStringLiteral("500 mm（1..2000）"), parameterSingleDepthMaxSpin_,
           QStringLiteral("singleDepthMax"), nullptr);
    addRow(reconstructionGrid, 3, QStringLiteral("多视角深度下限"), QStringLiteral("300 mm（1..2000）"), parameterMultiDepthMinSpin_,
           QStringLiteral("multiDepthMin"), nullptr);
    addRow(reconstructionGrid, 4, QStringLiteral("多视角深度上限"), QStringLiteral("500 mm（1..2000）"), parameterMultiDepthMaxSpin_,
           QStringLiteral("multiDepthMax"), nullptr);
    addRow(reconstructionGrid, 5, QStringLiteral("点云体素尺寸"), QStringLiteral("0.2 mm（0.01..10）"),
           parameterPointVoxelSpin_, QStringLiteral("pointVoxel"), nullptr);
    addRow(reconstructionGrid, 6, QStringLiteral("统计滤波邻居数"), QStringLiteral("24（1..256）"),
           parameterStatisticalNeighborsSpin_, QStringLiteral("statisticalNeighbors"), nullptr);
    addRow(reconstructionGrid, 7, QStringLiteral("统计滤波标准差系数"), QStringLiteral("1.5（0.1..10）"),
           parameterStatisticalStdSpin_, QStringLiteral("statisticalStd"), nullptr);
    auto* reconstructionFilterCurrent = new QLabel(QStringLiteral("当前值：启用"), content);
    reconstructionFilterCurrent->setObjectName(QStringLiteral("statisticalFilterCurrentLabel"));
    parameterCurrentLabels_.insert(QStringLiteral("statisticalFilter"), reconstructionFilterCurrent);
    reconstructionGrid->addWidget(new QLabel(QStringLiteral("统计离群点滤波"), content), 8, 0);
    reconstructionGrid->addWidget(new QLabel(QStringLiteral("默认：启用"), content), 8, 1);
    reconstructionGrid->addWidget(parameterStatisticalFilterCheck_, 8, 2);
    reconstructionGrid->addWidget(reconstructionFilterCurrent, 8, 3);
    auto* reconstructionWriteButton = new QPushButton(QStringLiteral("写入重建参数"), content);
    reconstructionWriteButton->setObjectName(QStringLiteral("writeReconstructionParametersButton"));
    parameterAutoCleanupCheck_ = new QCheckBox(QStringLiteral("重建后自动去背景与转台"), content);
    parameterAutoCleanupCheck_->setObjectName(QStringLiteral("parameterAutoCleanupCheck"));
    parameterAutoCleanupCheck_->setChecked(true);
    parameterAutoCleanupCheck_->setToolTip(QStringLiteral("自动另存 _cleaned.ply，并在点云预览中打开。原始 PLY 可在结果目录中查看。"));
    reconstructionGrid->addWidget(parameterAutoCleanupCheck_, 9, 0, 1, 5);
    parameterEmptyReferenceEdit_ = new QLineEdit(content);
    parameterEmptyReferenceEdit_->setObjectName(QStringLiteral("parameterEmptyReferenceEdit"));
    parameterEmptyReferenceEdit_->setPlaceholderText(QStringLiteral("可选，同坐标与转台姿态的点云"));
    auto* chooseReference = new QPushButton(QStringLiteral("选择点云"), content);
    reconstructionGrid->addWidget(new QLabel(QStringLiteral("单视角空台参考"), content), 10, 0);
    reconstructionGrid->addWidget(parameterEmptyReferenceEdit_, 10, 1, 1, 3);
    reconstructionGrid->addWidget(chooseReference, 10, 4);
    connect(chooseReference, &QPushButton::clicked, this, [this] {
        const auto path = QFileDialog::getOpenFileName(this, QStringLiteral("选择单视角空台参考"),
            parameterEmptyReferenceEdit_->text(), pointCloudOpenFilter());
        if (!path.isEmpty()) parameterEmptyReferenceEdit_->setText(path);
    });
    reconstructionGrid->addWidget(reconstructionWriteButton, 11, 0, 1, 5);
    makeFeedback(reconstructionGrid, 12, QStringLiteral("reconstruction"));
    sections->addWidget(reconstructionSection, 1, 1);
    connect(reconstructionWriteButton, &QPushButton::clicked, this, &MainWindow::applyReconstructionParameters);

    QGridLayout* icpGrid = nullptr;
    auto* icpSection = makeSection(QStringLiteral("ICP 配准与融合参数"), QStringLiteral("icpParameterSection"), icpGrid);
    parameterIcpVoxelSpin_ = doubleInput(QStringLiteral("parameterIcpVoxelSpin"), 0.01, 10, 1.0, 3,
                                         QStringLiteral(" mm"), 0.1);
    parameterMinimumOverlapSpin_ = doubleInput(QStringLiteral("parameterMinimumOverlapSpin"), 0.30, 0.999, 0.65, 3,
                                                QString(), 0.01);
    parameterMaximumRmseSpin_ = doubleInput(QStringLiteral("parameterMaximumRmseSpin"), 0.001, 100, 0.50, 3,
                                              QStringLiteral(" mm"), 0.05);
    parameterCandidateThreadsSpin_ = integerInput(QStringLiteral("parameterCandidateThreadsSpin"), 1, 8, 2);
    parameterFusionVoxelSpin_ = doubleInput(QStringLiteral("parameterFusionVoxelSpin"), 0.001, 5, 0.2, 3,
                                             QStringLiteral(" mm"), 0.05);
    parameterRegistrationModeCombo_ = new QComboBox(content);
    parameterRegistrationModeCombo_->setObjectName(QStringLiteral("parameterRegistrationModeCombo"));
    parameterRegistrationModeCombo_->addItem(QStringLiteral("扫描元数据自动选择"), QStringLiteral("auto"));
    parameterRegistrationModeCombo_->addItem(QStringLiteral("约束旋转轴"), QStringLiteral("axis-plane"));
    parameterRegistrationModeCombo_->addItem(QStringLiteral("自由旋转配准"), QStringLiteral("free"));
    parameterFusionStatisticalFilterCheck_ = new QCheckBox(QStringLiteral("最终融合后执行统计滤波"), content);
    parameterFusionStatisticalFilterCheck_->setObjectName(QStringLiteral("parameterFusionStatisticalFilterCheck"));
    parameterFusionStatisticalFilterCheck_->setChecked(false);
    addRow(icpGrid, 1, QStringLiteral("ICP 配准体素尺寸"), QStringLiteral("1.0 mm（0.01..10）"),
           parameterIcpVoxelSpin_, QStringLiteral("icpVoxel"), nullptr);
    addRow(icpGrid, 2, QStringLiteral("最小双向重叠率"), QStringLiteral("0.65（0.30..0.999）"),
           parameterMinimumOverlapSpin_, QStringLiteral("minimumOverlap"), nullptr);
    addRow(icpGrid, 3, QStringLiteral("最大双向 RMSE"), QStringLiteral("0.50 mm（0.001..100）"),
           parameterMaximumRmseSpin_, QStringLiteral("maximumRmse"), nullptr);
    addRow(icpGrid, 4, QStringLiteral("候选配准线程数"), QStringLiteral("2（1..8）"),
           parameterCandidateThreadsSpin_, QStringLiteral("candidateThreads"), nullptr);
    addRow(icpGrid, 5, QStringLiteral("最终融合体素尺寸"), QStringLiteral("0.2 mm（0.001..5）"),
           parameterFusionVoxelSpin_, QStringLiteral("fusionVoxel"), nullptr);
    addRow(icpGrid, 6, QStringLiteral("配准模式"), QStringLiteral("自动选择"),
           parameterRegistrationModeCombo_, QStringLiteral("registrationMode"), nullptr);
    auto* fusionFilterCurrent = new QLabel(QStringLiteral("当前值：关闭"), content);
    fusionFilterCurrent->setObjectName(QStringLiteral("fusionFilterCurrentLabel"));
    parameterCurrentLabels_.insert(QStringLiteral("fusionStatisticalFilter"), fusionFilterCurrent);
    icpGrid->addWidget(new QLabel(QStringLiteral("融合统计滤波"), content), 7, 0);
    icpGrid->addWidget(new QLabel(QStringLiteral("默认：关闭"), content), 7, 1);
    icpGrid->addWidget(parameterFusionStatisticalFilterCheck_, 7, 2);
    icpGrid->addWidget(fusionFilterCurrent, 7, 3);
    auto* icpWriteButton = new QPushButton(QStringLiteral("写入 ICP 与融合参数"), content);
    icpWriteButton->setObjectName(QStringLiteral("writeIcpParametersButton"));
    icpGrid->addWidget(icpWriteButton, 8, 0, 1, 5);
    makeFeedback(icpGrid, 9, QStringLiteral("icp"));
    sections->addWidget(icpSection, 2, 0, 1, 2);
    connect(icpWriteButton, &QPushButton::clicked, this, &MainWindow::applyIcpParameters);

    parameterSingleExposureSpin_->setValue(60000);
    parameterMultiExposureSpin_->setValue(60000);
    parameterLedCurrentSpin_->setValue(390);
    parameterPointVoxelSpin_->setMinimum(0);
    parameterPointVoxelSpin_->setValue(0);
    parameterStatisticalFilterCheck_->setChecked(false);
    parameterIcpVoxelSpin_->setValue(0.75);
    // Update the defaults displayed beside the controls, not only their values.
    for(auto* label:content->findChildren<QLabel*>()) {
        const auto text=label->text();
        if(text.startsWith(QStringLiteral("80000 μs"))) label->setText(QStringLiteral("60000 μs（1..1,000,000）"));
        else if(text.startsWith(QStringLiteral("305 mA（"))) label->setText(QStringLiteral("390 mA（305..2500）"));
        else if(text==QStringLiteral("0.2 mm（0.01..10）")) label->setText(QStringLiteral("0 mm（关闭降采样；0..10）"));
        else if(text==QStringLiteral("1.0 mm（0.01..10）")) label->setText(QStringLiteral("0.75 mm（0.01..10）"));
    }
    reconstructionGrid->itemAtPosition(8,1)->widget()->setProperty("text",QStringLiteral("默认：关闭"));
    parameterT16VisibilityCheck_=new QCheckBox(QStringLiteral("额外导出多视角一致性筛选点云"),content);
    parameterT16VisibilityCheck_->setObjectName(QStringLiteral("parameterT16VisibilityCheck"));
    parameterT16VisibilityCheck_->setToolTip(QStringLiteral("默认关闭。保留普通merged结果，额外生成supported/未验证/冲突点云；筛选可能产生缺失。"));
    icpGrid->addWidget(parameterT16VisibilityCheck_,10,0,1,5);
    scroll->setWidget(content);
    pageLayout->addWidget(scroll);
    ui_->mainPages->addTab(parameterPage_, QStringLiteral("参数配置"));
}

void MainWindow::setParameterCurrent(const QString& key, const QString& value) {
    if (auto* label = parameterCurrentLabels_.value(key, nullptr))
        label->setText(QStringLiteral("当前值：") + value);
}

void MainWindow::setParameterFeedback(const QString& section, const QString& message, bool success) {
    if (auto* label = parameterFeedbackLabels_.value(section, nullptr)) {
        label->setText(message);
        label->setStyleSheet(success
            ? QStringLiteral("color: #16803c; font-weight: 600;")
            : QStringLiteral("color: #bd3030; font-weight: 600;"));
    }
}

void MainWindow::syncParameterControlsToHardwarePage() {
    if (!parameterSingleExposureSpin_ || !parameterTriggerSourceCombo_) return;
    const QSignalBlocker exposureBlock(ui_->exposureSpin);
    const QSignalBlocker sourceBlock(ui_->cameraTriggerSourceCombo);
    const QSignalBlocker panSpeedBlock(ui_->panForwardSpeedSpin);
    const QSignalBlocker panDurationBlock(ui_->panForwardMsSpin);
    const QSignalBlocker armOffsetBlock(ui_->armTiltOffsetSpin);
    ui_->exposureSpin->setValue(parameterSingleExposureSpin_->value());
    const QString source = parameterTriggerSourceCombo_->currentText();
    for (int i = 0; i < ui_->cameraTriggerSourceCombo->count(); ++i) {
        if (ui_->cameraTriggerSourceCombo->itemText(i) == source) {
            ui_->cameraTriggerSourceCombo->setCurrentIndex(i);
            break;
        }
    }
    if (parameterPanSpeedSpin_) ui_->panForwardSpeedSpin->setValue(parameterPanSpeedSpin_->value());
    if (parameterPanDurationSpin_) ui_->panForwardMsSpin->setValue(parameterPanDurationSpin_->value());
    if (parameterArmTiltOffsetSpin_) ui_->armTiltOffsetSpin->setValue(parameterArmTiltOffsetSpin_->value());
    updateScanSchedule();

    setParameterCurrent(QStringLiteral("singleExposure"),
        QStringLiteral("%1 μs（配置值）").arg(parameterSingleExposureSpin_->value()));
    setParameterCurrent(QStringLiteral("multiExposure"),
        QStringLiteral("%1 μs（配置值）").arg(parameterMultiExposureSpin_->value()));
    setParameterCurrent(QStringLiteral("triggerSource"), parameterTriggerSourceCombo_->currentText());
    setParameterCurrent(QStringLiteral("ledCurrent"),
        QStringLiteral("%1 mA（配置值）").arg(parameterLedCurrentSpin_->value()));
    setParameterCurrent(QStringLiteral("panSpeed"), QString::number(parameterPanSpeedSpin_->value()));
    setParameterCurrent(QStringLiteral("panDuration"),
        QStringLiteral("%1 ms").arg(parameterPanDurationSpin_->value()));
    setParameterCurrent(QStringLiteral("armTiltOffset"),
        QStringLiteral("%1°").arg(parameterArmTiltOffsetSpin_->value()));
    setParameterCurrent(QStringLiteral("singleDepthMin"), QStringLiteral("%1 mm").arg(parameterSingleDepthMinSpin_->value()));
    setParameterCurrent(QStringLiteral("singleDepthMax"), QStringLiteral("%1 mm").arg(parameterSingleDepthMaxSpin_->value()));
    setParameterCurrent(QStringLiteral("multiDepthMin"), QStringLiteral("%1 mm").arg(parameterMultiDepthMinSpin_->value()));
    setParameterCurrent(QStringLiteral("multiDepthMax"), QStringLiteral("%1 mm").arg(parameterMultiDepthMaxSpin_->value()));
    setParameterCurrent(QStringLiteral("pointVoxel"),
        QStringLiteral("%1 mm").arg(parameterPointVoxelSpin_->value(), 0, 'f', 3));
    setParameterCurrent(QStringLiteral("statisticalFilter"),
        parameterStatisticalFilterCheck_->isChecked() ? QStringLiteral("启用") : QStringLiteral("关闭"));
    setParameterCurrent(QStringLiteral("statisticalNeighbors"), QString::number(parameterStatisticalNeighborsSpin_->value()));
    setParameterCurrent(QStringLiteral("statisticalStd"),
        QString::number(parameterStatisticalStdSpin_->value(), 'f', 2));
    setParameterCurrent(QStringLiteral("icpVoxel"),
        QStringLiteral("%1 mm").arg(parameterIcpVoxelSpin_->value(), 0, 'f', 3));
    setParameterCurrent(QStringLiteral("minimumOverlap"),
        QString::number(parameterMinimumOverlapSpin_->value(), 'f', 3));
    setParameterCurrent(QStringLiteral("maximumRmse"),
        QStringLiteral("%1 mm").arg(parameterMaximumRmseSpin_->value(), 0, 'f', 3));
    setParameterCurrent(QStringLiteral("candidateThreads"), QString::number(parameterCandidateThreadsSpin_->value()));
    setParameterCurrent(QStringLiteral("fusionVoxel"),
        QStringLiteral("%1 mm").arg(parameterFusionVoxelSpin_->value(), 0, 'f', 3));
    setParameterCurrent(QStringLiteral("registrationMode"), parameterRegistrationModeCombo_->currentText());
    setParameterCurrent(QStringLiteral("fusionStatisticalFilter"),
        parameterFusionStatisticalFilterCheck_->isChecked() ? QStringLiteral("启用") : QStringLiteral("关闭"));
}

void MainWindow::applyCameraParameter(int exposureKind) {
    if (cameraBusy_ || capturingImage_) {
        setParameterFeedback(QStringLiteral("camera"), QStringLiteral("写入失败：相机正忙，请等待当前操作完成。"), false);
        return;
    }
    const QString oldExposure = QString::number(ui_->exposureSpin->value()) + QStringLiteral(" μs");
    const QString oldSource = ui_->cameraTriggerSourceCombo->currentText();
    const int exposure = exposureKind == 1 ? parameterSingleExposureSpin_->value() :
        exposureKind == 2 ? parameterMultiExposureSpin_->value() : ui_->exposureSpin->value();
    const QString source = parameterTriggerSourceCombo_->currentText();

    setParameterFeedback(QStringLiteral("camera"),
        QStringLiteral("写入前：设备当前曝光 %1，触发源 %2。").arg(oldExposure, oldSource), true);
    {
        const QSignalBlocker exposureBlock(ui_->exposureSpin);
        const QSignalBlocker sourceBlock(ui_->cameraTriggerSourceCombo);
        ui_->exposureSpin->setValue(exposure);
        const int sourceIndex = ui_->cameraTriggerSourceCombo->findText(source, Qt::MatchFixedString);
        if (sourceIndex >= 0) ui_->cameraTriggerSourceCombo->setCurrentIndex(sourceIndex);
    }
    QString settingsError;
    if (!persistCurrentSettings(&settingsError)) {
        setParameterFeedback(QStringLiteral("camera"), QStringLiteral("写入失败：") + settingsError, false);
        return;
    }
    if (!cameraConnected_) {
        if (exposureKind == 1) setParameterCurrent(QStringLiteral("singleExposure"),
            QStringLiteral("%1 μs（已保存；设备未连接）").arg(exposure));
        else if (exposureKind == 2) setParameterCurrent(QStringLiteral("multiExposure"),
            QStringLiteral("%1 μs（已保存；设备未连接）").arg(exposure));
        else setParameterCurrent(QStringLiteral("triggerSource"), source + QStringLiteral("（已保存；设备未连接）"));
        setParameterFeedback(QStringLiteral("camera"),
            QStringLiteral("配置已写入本机设置；相机未连接，采集任务将在下次启动时使用此曝光和触发源。"), true);
        appendLog(QStringLiteral("相机参数已保存，设备未连接；下次相机连接或采集任务启动时生效。"));
        return;
    }
    if (!hardware_) {
        setParameterFeedback(QStringLiteral("camera"), QStringLiteral("写入失败：相机后端尚未就绪。"), false);
        return;
    }
    pendingCameraParameter_ = exposureKind;
    setParameterFeedback(QStringLiteral("camera"), QStringLiteral("正在写入相机并等待设备回读…"), true);
    hardware_->configureCamera(cameraConfiguration());
}

void MainWindow::applyLedCurrentParameter() {
    if (projectorBusy_) {
        setParameterFeedback(QStringLiteral("projector"), QStringLiteral("写入失败：投影仪正忙，请先停止当前操作。"), false);
        return;
    }
    const int milliAmps = parameterLedCurrentSpin_->value();
    QString settingsError;
    if (!persistCurrentSettings(&settingsError)) {
        setParameterFeedback(QStringLiteral("projector"), QStringLiteral("写入失败：") + settingsError, false);
        return;
    }
    if (!projectorConnected_) {
        setParameterCurrent(QStringLiteral("ledCurrent"),
            QStringLiteral("%1 mA（已保存；投影仪未连接）").arg(milliAmps));
        setParameterFeedback(QStringLiteral("projector"),
            QStringLiteral("配置已写入本机设置；投影仪未连接，后续采集会将 %1 mA 应用于 RGB 三路。").arg(milliAmps), true);
        appendLog(QStringLiteral("LED 电流配置已保存；投影仪未连接，下次静态或旋转采集使用该值。"));
        return;
    }
    if (projectorProjectionActive_) {
        setParameterFeedback(QStringLiteral("projector"), QStringLiteral("写入失败：请先停止投影，再写入 LED 电流。"), false);
        return;
    }
    applyingParameterLed_ = true;
    pendingLedParameterChannel_ = -1;
    setParameterCurrent(QStringLiteral("ledCurrent"), QStringLiteral("写入前：正在读取 RGB LED 当前值…"));
    setParameterFeedback(QStringLiteral("projector"), QStringLiteral("写入前：读取 RGB 回读值，随后逐路写入并验证。"), true);
    hardware_->readProjectorLedCurrents();
}

void MainWindow::applyServoParameters() {
    if (parameterPanSpeedSpin_->value() == 0) {
        setParameterFeedback(QStringLiteral("servo"), QStringLiteral("写入失败：云台速度不能为 0；有效范围为 -127..-1 或 1..127。"), false);
        return;
    }
    QString settingsError;
    if (!persistCurrentSettings(&settingsError)) {
        setParameterFeedback(QStringLiteral("servo"), QStringLiteral("写入失败：") + settingsError, false);
        return;
    }
    syncParameterControlsToHardwarePage();
    const int speed = parameterPanSpeedSpin_->value();
    const int duration = parameterPanDurationSpin_->value();
    const int offset = parameterArmTiltOffsetSpin_->value();
    setParameterCurrent(QStringLiteral("panSpeed"), QStringLiteral("%1（配置值；无速度回读）").arg(speed));
    setParameterCurrent(QStringLiteral("panDuration"), QStringLiteral("%1 ms（配置值）").arg(duration));
    setParameterCurrent(QStringLiteral("armTiltOffset"), QStringLiteral("%1°（配置偏移；无角度传感器回读）").arg(offset));
    setParameterFeedback(QStringLiteral("servo"),
        QStringLiteral("写入成功：已保存速度 %1、时间 %2 ms、俯仰偏移 %3°；参数用于后续扫描命令，不会立即驱动云台。")
            .arg(speed).arg(duration).arg(offset), true);
}

void MainWindow::applyReconstructionParameters() {
    if (parameterSingleDepthMinSpin_->value() >= parameterSingleDepthMaxSpin_->value() ||
        parameterMultiDepthMinSpin_->value() >= parameterMultiDepthMaxSpin_->value()) {
        setParameterFeedback(QStringLiteral("reconstruction"),
            QStringLiteral("写入失败：单视角和多视角深度下限都必须小于各自上限。"), false);
        return;
    }
    QString settingsError;
    if (!persistCurrentSettings(&settingsError)) {
        setParameterFeedback(QStringLiteral("reconstruction"), QStringLiteral("写入失败：") + settingsError, false);
        return;
    }
    setParameterCurrent(QStringLiteral("singleDepthMin"), QStringLiteral("%1 mm").arg(parameterSingleDepthMinSpin_->value()));
    setParameterCurrent(QStringLiteral("singleDepthMax"), QStringLiteral("%1 mm").arg(parameterSingleDepthMaxSpin_->value()));
    setParameterCurrent(QStringLiteral("multiDepthMin"), QStringLiteral("%1 mm").arg(parameterMultiDepthMinSpin_->value()));
    setParameterCurrent(QStringLiteral("multiDepthMax"), QStringLiteral("%1 mm").arg(parameterMultiDepthMaxSpin_->value()));
    setParameterCurrent(QStringLiteral("pointVoxel"), QStringLiteral("%1 mm").arg(parameterPointVoxelSpin_->value(), 0, 'f', 3));
    setParameterCurrent(QStringLiteral("statisticalFilter"),
        parameterStatisticalFilterCheck_->isChecked() ? QStringLiteral("启用") : QStringLiteral("关闭"));
    setParameterCurrent(QStringLiteral("statisticalNeighbors"), QString::number(parameterStatisticalNeighborsSpin_->value()));
    setParameterCurrent(QStringLiteral("statisticalStd"), QString::number(parameterStatisticalStdSpin_->value(), 'f', 2));
    setParameterFeedback(QStringLiteral("reconstruction"),
        QStringLiteral("写入成功：重建深度范围、点云后处理与统计滤波参数已保存，后续单视角或多视角任务生效。"), true);
}

void MainWindow::applyIcpParameters() {
    QString settingsError;
    if (!persistCurrentSettings(&settingsError)) {
        setParameterFeedback(QStringLiteral("icp"), QStringLiteral("写入失败：") + settingsError, false);
        return;
    }
    setParameterCurrent(QStringLiteral("icpVoxel"), QStringLiteral("%1 mm").arg(parameterIcpVoxelSpin_->value(), 0, 'f', 3));
    setParameterCurrent(QStringLiteral("minimumOverlap"), QString::number(parameterMinimumOverlapSpin_->value(), 'f', 3));
    setParameterCurrent(QStringLiteral("maximumRmse"), QStringLiteral("%1 mm").arg(parameterMaximumRmseSpin_->value(), 0, 'f', 3));
    setParameterCurrent(QStringLiteral("candidateThreads"), QString::number(parameterCandidateThreadsSpin_->value()));
    setParameterCurrent(QStringLiteral("fusionVoxel"), QStringLiteral("%1 mm").arg(parameterFusionVoxelSpin_->value(), 0, 'f', 3));
    setParameterCurrent(QStringLiteral("registrationMode"), parameterRegistrationModeCombo_->currentText());
    setParameterCurrent(QStringLiteral("fusionStatisticalFilter"),
        parameterFusionStatisticalFilterCheck_->isChecked() ? QStringLiteral("启用") : QStringLiteral("关闭"));
    setParameterFeedback(QStringLiteral("icp"),
        QStringLiteral("写入成功：ICP 配准、候选线程和融合参数已保存，后续多视角重建生效。"), true);
}

void MainWindow::appendReconstructionOptions(QStringList& result, bool singleFrame) const {
    if (singleFrame)
        result << (ui_->saveSingleDepthMapsCheck->isChecked() ?
            QStringLiteral("--save-group-maps") : QStringLiteral("--no-save-group-maps"));
    result << QStringLiteral("--single-depth-min-mm")
           << QString::number(parameterSingleDepthMinSpin_->value(), 'f', 1)
           << QStringLiteral("--single-depth-max-mm")
           << QString::number(parameterSingleDepthMaxSpin_->value(), 'f', 1)
           << QStringLiteral("--multiview-depth-min-mm")
           << QString::number(parameterMultiDepthMinSpin_->value(), 'f', 1)
           << QStringLiteral("--multiview-depth-max-mm")
           << QString::number(parameterMultiDepthMaxSpin_->value(), 'f', 1)
           << QStringLiteral("--postprocess-voxel-mm")
           << QString::number(parameterPointVoxelSpin_->value(), 'f', 3)
           << QStringLiteral("--statistical-neighbors")
           << QString::number(parameterStatisticalNeighborsSpin_->value())
           << QStringLiteral("--statistical-std-multiplier")
           << QString::number(parameterStatisticalStdSpin_->value(), 'f', 2);
    if (!parameterStatisticalFilterCheck_->isChecked())
        result << QStringLiteral("--no-statistical-filter");
}
void MainWindow::connectTaskBackend() {
    taskProcess_ = new QProcess(this);
    taskProcess_->setProcessChannelMode(QProcess::SeparateChannels);
    connect(taskProcess_, &QProcess::readyReadStandardOutput, this,
        [this] { consumeTaskOutput(false); });
    connect(taskProcess_, &QProcess::readyReadStandardError, this,
        [this] { consumeTaskOutput(true); });
    connect(taskProcess_, qOverload<int, QProcess::ExitStatus>(&QProcess::finished),
            this, &MainWindow::handleTaskFinished);
    connect(taskProcess_, &QProcess::started, this, [this] {
        appendLog(QStringLiteral("任务进程已启动：") + taskName_);
        updateTaskControls();
    });
    connect(taskProcess_, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error != QProcess::FailedToStart) return;
        appendLog(QStringLiteral("无法启动任务后端：") + taskProcess_->errorString());
        handleTaskFinished(-1, QProcess::CrashExit);
    });
#ifdef _WIN32
    taskProcess_->setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments* arguments) {
        arguments->flags |= CREATE_NO_WINDOW;
    });
#endif
    updateTaskControls();
}

void MainWindow::startTask(TaskKind task) {
    if (task == TaskKind::None || taskKind_ != TaskKind::None || pendingTaskStart_ || cleanupPending_ ||
        !taskProcess_ || taskProcess_->state() != QProcess::NotRunning) {
        if (task != TaskKind::None) appendLog(QStringLiteral("已有任务运行中，请等待或先停止当前任务。"));
        return;
    }

    const QDir root = projectRoot();
    QString staticExe, rotaryExe, onlineExe, reconstructionExe;
    const QString calibration = ui_->calibrationEdit->text().trimmed();
    const QString cameraCalibration = ui_->cameraCalibrationEdit->text().trimmed();
    const QString port = ui_->serialPortCombo->currentText().trimmed();
const QString tiltOffset = QString::number(parameterArmTiltOffsetSpin_->value());
    const QString triggerSource = parameterTriggerSourceCombo_->currentText().remove(QLatin1Char(' ')).toLower();
    const QString ledCurrent = QString::number(parameterLedCurrentSpin_->value());
    const QString panSpeed = QString::number(parameterPanSpeedSpin_->value());
    const QString panDuration = QString::number(parameterPanDurationSpin_->value());
    const auto selectHardwareExposure = [this](int exposure) {
        const QSignalBlocker blocker(ui_->exposureSpin);
        ui_->exposureSpin->setValue(exposure);
    };
    const auto requireCalibration = [&] {
        if (!QFileInfo(calibration).isFile()) throw std::runtime_error("Select an existing depth calibration MAT file.");
        if (!QFileInfo(cameraCalibration).isFile()) throw std::runtime_error("Select an existing camera calibration YAML file.");
    };
    const auto requireOutput = [](const QString& path) {
        if (path.trimmed().isEmpty()) throw std::runtime_error("Select an output directory.");
        if (!directoryIsEmptyOrMissing(path))
            throw std::runtime_error("Output directory is not empty; choose a new or empty directory to preserve previous results.");
    };
    const auto requirePort = [&] {
        if (port.isEmpty() || port.contains(QStringLiteral("未发现")))
            throw std::runtime_error("Choose the platform serial port first.");
    };
    const auto selectedPath = [](const QString& text) {
        if (text.trimmed().isEmpty()) throw std::runtime_error("Select a directory path first.");
        return QDir::cleanPath(QFileInfo(text.trimmed()).absoluteFilePath());
    };
    const auto reconstructionArguments = [&](const QString& input, const QString& group,
                                               const QString& output, const QString& cancellation) {
        QStringList result{QStringLiteral("--single-frame"), QStringLiteral("--group"), group,
            QStringLiteral("--input"), input, QStringLiteral("--output"), output,
            QStringLiteral("--calibration"), calibration, QStringLiteral("--camera"), cameraCalibration};
        if (!cancellation.isEmpty()) result << QStringLiteral("--cancel-file") << cancellation;
        // Existing images stay at their source; retained live capture is already in output.
        result << QStringLiteral("--no-save-group-images");
        appendReconstructionOptions(result, true);
        result << QStringLiteral("--pattern-set") << QStringLiteral("t16-gc5");
        return result;
    };
    const auto appendCaptureOptions = [&](QStringList& result, bool singleView) {
        result << QStringLiteral("--exposure-us")
               << QString::number(singleView ? parameterSingleExposureSpin_->value() :
                                                   parameterMultiExposureSpin_->value())
               << QStringLiteral("--trigger-source") << triggerSource
               << QStringLiteral("--led-ma") << ledCurrent;
        if(singleView) result << QStringLiteral("--gray-bits") << QStringLiteral("5")
            << QStringLiteral("--gui-group-names") << QStringLiteral("--start-index") << QStringLiteral("1")
            << QStringLiteral("--no-wait");
        else result << QStringLiteral("--pattern-set") << QStringLiteral("t16-gc5");
        result << QStringLiteral("--frame-order") << QStringLiteral("grouped");
    };
    const auto appendMultiviewExportOptions = [&](QStringList& result) {
        result << (ui_->saveOriginalImagesCheck->isChecked() ? QStringLiteral("--save-group-images") : QStringLiteral("--no-save-group-images"))
               << (ui_->saveDepthMapsCheck->isChecked() ? QStringLiteral("--save-group-maps") : QStringLiteral("--no-save-group-maps"))
               << QStringLiteral("--no-save-group-pointclouds")
               << (ui_->saveLocalPointCloudsCheck->isChecked() ? QStringLiteral("--save-coarse-pointclouds") : QStringLiteral("--no-save-coarse-pointclouds"));
        if (!ui_->saveRegistrationDiagnosticsCheck->isChecked())
            result << QStringLiteral("--no-registration-diagnostics");
    };
    const auto appendFusionOptions = [&](QStringList& result) {
        result << QStringLiteral("--pattern-set") << QStringLiteral("t16-gc5") << QStringLiteral("--no-multiview-filter");
        if(parameterT16VisibilityCheck_->isChecked()) result << QStringLiteral("--t16-visibility");
        result << QStringLiteral("--icp-voxel-mm")
               << QString::number(parameterIcpVoxelSpin_->value(), 'f', 3)
               << QStringLiteral("--min-overlap")
               << QString::number(parameterMinimumOverlapSpin_->value(), 'f', 3)
               << QStringLiteral("--max-rmse")
               << QString::number(parameterMaximumRmseSpin_->value(), 'f', 3)
               << QStringLiteral("--candidate-threads")
               << QString::number(parameterCandidateThreadsSpin_->value())
               << QStringLiteral("--final-fusion-voxel-mm")
               << QString::number(parameterFusionVoxelSpin_->value(), 'f', 3);
        const QString registrationMode = parameterRegistrationModeCombo_->currentData().toString();
        if (registrationMode != QStringLiteral("auto"))
            result << QStringLiteral("--registration-mode") << registrationMode;
        else result << QStringLiteral("--registration-mode") << QStringLiteral("free");
        if (parameterFusionStatisticalFilterCheck_->isChecked())
            result << QStringLiteral("--final-statistical-filter");
    };

    QString program, output, input, groupName, cancelFile, label;
    QStringList arguments, afterCaptureArguments;
    QString afterCaptureProgram;
    std::unique_ptr<gui_task_paths::SingleCaptureStorage> singleCaptureStorage;
    int groupCount = 0;
    bool usesHardware = false;
    TaskPhase phase = TaskPhase::Running;

    try {
        const QString executableSuffix =
#ifdef Q_OS_WIN
            QStringLiteral(".exe");
#else
            QString();
#endif
        staticExe = executablePath(root, {
            QStringLiteral("applications/PST16_CyclicGC/cpp/build/Release/capture_once") + executableSuffix,
            QStringLiteral("applications/PST16_CyclicGC/cpp/build/capture_once") + executableSuffix});
        rotaryExe = executablePath(root, {
            QStringLiteral("applications/rotary_scan/build/Release/rotary_scan") + executableSuffix,
            QStringLiteral("applications/rotary_scan/build/rotary_scan") + executableSuffix});
        onlineExe = executablePath(root, {
            QStringLiteral("applications/rotary_scan/build/Release/online_scan") + executableSuffix,
            QStringLiteral("applications/rotary_scan/build/online_scan") + executableSuffix});
        reconstructionExe = executablePath(root, {
            QStringLiteral("applications/reconstruction_cpp/build/Release/ICP_reconstruction") + executableSuffix,
            QStringLiteral("applications/reconstruction_cpp/build/ICP_reconstruction") + executableSuffix});
        switch (task) {
        case TaskKind::CaptureSingleGroup: {
            label = QStringLiteral("单组结构光采集");
            output = selectedPath(ui_->captureGroupOutputEdit->text());
            requireOutput(output);
            const QString groupPath = QDir(output).filePath(QStringLiteral("group_1"));
            if (QFileInfo(groupPath).exists() && (!QFileInfo(groupPath).isDir() || !QDir(groupPath).isEmpty()))
                throw std::runtime_error("group_1 already contains data; choose another output directory.");
            cancelFile = newCancelFilePath();
            program = staticExe;
            arguments = {QStringLiteral("--output"), output, QStringLiteral("--cancel-file"), cancelFile};
            appendCaptureOptions(arguments, true);
            selectHardwareExposure(parameterSingleExposureSpin_->value());
            usesHardware = true;
            groupCount = 1;
            break;
        }
        case TaskKind::CaptureRotary: {
            label = QStringLiteral("24 组旋转扫描采集");
            output = selectedPath(ui_->rotaryCaptureOutputEdit->text());
            requireOutput(output);
            const QStringList existingGroups = QDir(output).entryList(QStringList{QStringLiteral("group_*")},
                QDir::Dirs | QDir::NoDotAndDotDot);
            if (!existingGroups.isEmpty()) throw std::runtime_error("The selected directory already contains group folders; choose a fresh scan directory.");
            requirePort();
            cancelFile = newCancelFilePath();
            program = rotaryExe;
            arguments = {QStringLiteral("--mode"), QStringLiteral("trigger"), QStringLiteral("--frames"),
                QStringLiteral("16"),
                QStringLiteral("--groups"), QStringLiteral("24"), QStringLiteral("--port"), port,
                QStringLiteral("--tilt-offset"), tiltOffset, QStringLiteral("--pan-speed"), panSpeed,
                QStringLiteral("--pan-ms"), panDuration, QStringLiteral("--output"), output,
                QStringLiteral("--cancel-file"), cancelFile};
            appendCaptureOptions(arguments, false);
            selectHardwareExposure(parameterMultiExposureSpin_->value());
            usesHardware = true;
            groupCount = 24;
            break;
        }
        case TaskKind::Demo: {
            label = QStringLiteral("投影与运动演示");
            const QString outputRoot = selectedPath(ui_->rotaryCaptureOutputEdit->text());
            output = outputPathForTimestamp(outputRoot, QStringLiteral("demo_"));
            requirePort();
            cancelFile = newCancelFilePath();
            program = rotaryExe;
            arguments = {QStringLiteral("--demo"), QStringLiteral("--port"), port,
                QStringLiteral("--tilt-offset"), tiltOffset, QStringLiteral("--pan-speed"), panSpeed,
                QStringLiteral("--pan-ms"), panDuration, QStringLiteral("--led-ma"), ledCurrent,
                QStringLiteral("--output"), output, QStringLiteral("--cancel-file"), cancelFile};
            arguments << QStringLiteral("--pattern-set") << QStringLiteral("t16-gc5")
                << QStringLiteral("--frames") << QStringLiteral("16") << QStringLiteral("--frame-order") << QStringLiteral("grouped");
            selectHardwareExposure(parameterMultiExposureSpin_->value());
            usesHardware = true;
            groupCount = 24;
            break;
        }
        case TaskKind::RebuildSingleGroup: {
            label = QStringLiteral("单组图像重建");
            requireCalibration();
            const auto selected = gui_task_paths::resolveSingleGroupInput(
                ui_->rebuildGroupInputEdit->text().trimmed());
            input = selected.root;
            groupName = selected.name;
            appendLog(QStringLiteral("单视角重建输入组：") + QDir(input).filePath(groupName));
            output = selectedPath(ui_->rebuildGroupOutputEdit->text());
            requireOutput(output);
            cancelFile = newCancelFilePath();
            program = reconstructionExe;
            arguments = reconstructionArguments(input, groupName, output, cancelFile);
            phase = TaskPhase::Reconstructing;
            groupCount = 1;
            break;
        }
        case TaskKind::RebuildRotary: {
            label = QStringLiteral("已有多视角重建与融合");
            requireCalibration();
            input = selectedPath(ui_->rotaryRebuildInputEdit->text());
            groupCount = sequentialGroupCount(input);
            output = selectedPath(ui_->rotaryRebuildOutputEdit->text());
            requireOutput(output);
            cancelFile = newCancelFilePath();
            program = reconstructionExe;
            arguments = {QStringLiteral("--full-scan"), QStringLiteral("--expected-groups"), QString::number(groupCount),
                QStringLiteral("--input"), input, QStringLiteral("--output"), output,
                QStringLiteral("--calibration"), calibration, QStringLiteral("--camera"), cameraCalibration,
                QStringLiteral("--cancel-file"), cancelFile};
            appendMultiviewExportOptions(arguments);
            appendReconstructionOptions(arguments, false);
            appendFusionOptions(arguments);
            phase = TaskPhase::Reconstructing;
            break;
        }
        case TaskKind::CaptureAndRebuildSingle: {
            label = QStringLiteral("单视角采集与重建");
            requireCalibration();
            output = selectedPath(ui_->singleCaptureOutputEdit->text());
            requireOutput(output);
            singleCaptureStorage = std::make_unique<gui_task_paths::SingleCaptureStorage>(
                output, ui_->retainCaptureImagesCheck->isChecked());
            input = singleCaptureStorage->inputRoot;
            cancelFile = newCancelFilePath();
            program = staticExe;
            arguments = {QStringLiteral("--output"), input, QStringLiteral("--cancel-file"), cancelFile};
            appendCaptureOptions(arguments, true);
            selectHardwareExposure(parameterSingleExposureSpin_->value());
            groupName = QStringLiteral("group_1");
            afterCaptureProgram = reconstructionExe;
            afterCaptureArguments = reconstructionArguments(input, groupName, output, cancelFile);
            usesHardware = true;
            phase = TaskPhase::Capturing;
            groupCount = 1;
            break;
        }
        case TaskKind::CaptureAndRebuildRotary: {
            label = QStringLiteral("360°并行采集、重建与配准");
            requireCalibration();
            requirePort();
            output = selectedPath(ui_->rotaryCaptureReconstructOutputEdit->text());
            requireOutput(output);
            input = outputPathForTimestamp(root.filePath(QStringLiteral("applications/image_saved/rotary_objects")),
                                           QStringLiteral("gui_online_"));
            if (QFileInfo(input).exists()) throw std::runtime_error("Generated scan input directory already exists; start a new session.");
            cancelFile = newCancelFilePath();
            program = onlineExe;
            arguments = {QStringLiteral("--input"), input, QStringLiteral("--output"), output,
                QStringLiteral("--port"), port, QStringLiteral("--tilt-offset"), tiltOffset,
                QStringLiteral("--pan-speed"), panSpeed, QStringLiteral("--pan-ms"), panDuration,
                QStringLiteral("--exposure-us"), QString::number(parameterMultiExposureSpin_->value()),
                QStringLiteral("--trigger-source"), triggerSource, QStringLiteral("--led-ma"), ledCurrent,
                QStringLiteral("--calibration"), calibration, QStringLiteral("--camera"), cameraCalibration,
                QStringLiteral("--cancel-file"), cancelFile};
            appendMultiviewExportOptions(arguments);
            appendReconstructionOptions(arguments, false);
            appendFusionOptions(arguments);
            selectHardwareExposure(parameterMultiExposureSpin_->value());
            usesHardware = true;
            groupCount = 24;
            break;
        }
        case TaskKind::None:
            return;
        }
    } catch (const std::exception& error) {
        const QString message = QString::fromUtf8(error.what());
        appendLog(QStringLiteral("任务未启动：") + message);
        QMessageBox::warning(this, QStringLiteral("无法启动任务"), message);
        return;
    }

    const bool guiOwnsDevice = cameraConnected_ || capturingImage_ || cameraBusy_ ||
        projectorConnected_ || projectorBusy_ || stageConnected_ || panMoving_;
    if (usesHardware && guiOwnsDevice) {
        const auto answer = QMessageBox::question(this, QStringLiteral("释放设备连接"),
            QStringLiteral("相机、投影仪或平台当前由本界面连接。继续后将停止预览/投影并断开这些连接，\n"
                           "再由扫描程序独占设备。是否继续？"),
            QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
        if (answer != QMessageBox::Yes) return;
    }

    taskKind_ = task;
    if (task != TaskKind::Demo) {
        latestPublishCloud_.clear();
        latestPublishStarted_ = QDateTime::currentMSecsSinceEpoch();
        meshPage_->invalidateLatestPublication();
        updateMobilePublication();
    }
    taskPhase_ = phase;
    taskName_ = label;
    hostProgress_.begin(label,phase==TaskPhase::Capturing || usesHardware ? QStringLiteral("capturing") : QStringLiteral("reconstructing"));
    resetStageProgressTracking();
    switch (task) {
    case TaskKind::CaptureSingleGroup:
        captureTotal_ = 1;
        break;
    case TaskKind::CaptureRotary:
    case TaskKind::Demo:
        captureTotal_ = groupCount;
        break;
    case TaskKind::RebuildSingleGroup:
        reconstructTotal_ = 1;
        break;
    case TaskKind::RebuildRotary:
        reconstructTotal_ = groupCount;
        registerTotal_ = groupCount;
        break;
    case TaskKind::CaptureAndRebuildSingle:
        captureTotal_ = 1;
        reconstructTotal_ = 1;
        break;
    case TaskKind::CaptureAndRebuildRotary:
        captureTotal_ = groupCount;
        reconstructTotal_ = groupCount;
        registerTotal_ = groupCount;
        break;
    case TaskKind::None:
        break;
    }
    hostProgress_.configureStages(captureTotal_, reconstructTotal_, registerTotal_);
    if (task == TaskKind::CaptureSingleGroup || task == TaskKind::CaptureAndRebuildSingle) {
        captureCurrentGroup_ = 1;
        hostProgress_.updateStage(HostProgress::Stage::Capturing, QStringLiteral("running"), 0, 1, 1);
    } else if (task == TaskKind::RebuildSingleGroup) {
        reconstructCurrentGroup_ = 1;
        hostProgress_.updateStage(HostProgress::Stage::Reconstructing, QStringLiteral("running"), 0, 1, 1);
    }
    taskProgram_ = program;
    taskArguments_ = arguments;
    taskInputDirectory_ = input;
    taskSingleCaptureStorage_ = std::move(singleCaptureStorage);
    taskGroupName_ = groupName;
    taskOutputDirectory_ = output;
    taskDiscardCaptureImages_ =
        (task == TaskKind::CaptureAndRebuildRotary && !ui_->saveOriginalImagesCheck->isChecked());
    taskCancelFile_ = cancelFile;
    postCaptureProgram_ = afterCaptureProgram;
    postCaptureArguments_ = afterCaptureArguments;
    taskUsesHardware_ = usesHardware;
    taskExpectedGroupCount_ = groupCount;
    groupStartTimes_.clear();
    stopRequested_ = false;
    currentProgressGroup_ = 0;
    currentProgressTotal_ = groupCount;
    reconstructedCount_ = 0;
    ui_->taskProgressBar->setRange(0, groupCount > 0 ? groupCount : 0);
    hostProgress_.updateCounts(0,groupCount,0);
    updateMobileProgress();
    ui_->taskProgressBar->setValue(0);
    ui_->taskProgressBar->setFormat(groupCount > 0 ? QStringLiteral("0 / %1").arg(groupCount)
                                                   : QStringLiteral("运行中"));
    ui_->queueStatusLabel->setText(QStringLiteral("队列：正在执行 | 已完成 0 / %1 组").arg(groupCount));
    ui_->captureStatusLabel->setText(usesHardware ? QStringLiteral("采集状态：外部扫描程序准备中")
                                                  : QStringLiteral("采集状态：未参与"));
    appendLog(QStringLiteral("开始任务：") + taskName_);
    if (task == TaskKind::CaptureAndRebuildRotary) {
        const QString liveCloud = QDir(taskOutputDirectory_).filePath(QStringLiteral("rotary_icp_live.ply"));
        showPointCloudPreview(liveCloud);
        appendLog(QStringLiteral("已打开实时拼接预览，等待首组配准结果。"));
    }

    if (usesHardware && guiOwnsDevice) {
        pendingTaskStart_ = true;
        hardwareReleaseAttempts_ = 100;
        if (previewRunning_ || capturingImage_) hardware_->setPreview(false);
        if (projectorConnected_) hardware_->stopProjection();
        if (panMoving_) hardware_->stopPan();
        if (cameraConnected_ || cameraBusy_) hardware_->disconnectCamera();
        if (projectorConnected_ || projectorBusy_) hardware_->disconnectProjector();
        if (stageConnected_) hardware_->closeSerial();
        appendLog(QStringLiteral("正在停止界面后端并释放设备，完成后启动扫描程序。"));
        updateTaskControls();
        updateHardwareControls();
        QTimer::singleShot(100, this, [this] { waitForHardwareRelease(hardwareReleaseAttempts_); });
        return;
    }
    launchTaskProcess(taskProgram_, taskArguments_, taskPhase_);
}

void MainWindow::waitForHardwareRelease(int attemptsLeft) {
    if (!pendingTaskStart_) return;
    const bool released = !cameraConnected_ && !capturingImage_ && !cameraBusy_ &&
        !projectorConnected_ && !projectorBusy_ && !stageConnected_ && !panMoving_;
    if (released) {
        pendingTaskStart_ = false;
        appendLog(QStringLiteral("界面设备连接已释放，启动外部扫描程序。"));
        launchTaskProcess(taskProgram_, taskArguments_, taskPhase_);
        return;
    }
    if (attemptsLeft <= 0) {
        pendingTaskStart_ = false;
        taskSingleCaptureStorage_.reset();
        appendLog(QStringLiteral("等待设备断开超时，任务未启动。请检查设备操作状态。"));
        hostProgress_.finish(QStringLiteral("failed"),QStringLiteral("设备释放超时，任务未启动")); updateMobileProgress();
        resetStageProgressTracking();
        taskKind_ = TaskKind::None;
        taskPhase_ = TaskPhase::None;
        taskUsesHardware_ = false;
        updateTaskControls();
        updateHardwareControls();
        return;
    }
    hardwareReleaseAttempts_ = attemptsLeft - 1;
    QTimer::singleShot(100, this, [this, attemptsLeft] { waitForHardwareRelease(attemptsLeft - 1); });
}

void MainWindow::launchTaskProcess(const QString& program, const QStringList& arguments,
                                   TaskPhase phase) {
    if (!taskProcess_) return;
    taskPhase_ = phase;
    processStdoutBuffer_.clear();
    if(phase==TaskPhase::Reconstructing) hostProgress_.setStage(QStringLiteral("reconstructing"));
    processStderrBuffer_.clear();
    taskProcess_->setProgram(program);
    taskProcess_->setArguments(arguments);
    taskProcess_->setWorkingDirectory(QFileInfo(program).absolutePath());

    QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
    const QString runtimeFilePath = projectRoot().filePath(QStringLiteral("applications/reconstruction_cpp/build/runtime_directories.txt"));
    QFile runtimeFile(runtimeFilePath);
    if (runtimeFile.open(QIODevice::ReadOnly | QIODevice::Text)) {
        const QStringList directories = QString::fromUtf8(runtimeFile.readLine()).trimmed()
            .split(QLatin1Char(';'), Qt::SkipEmptyParts);
        QStringList pathEntries;
        for (const auto& directory : directories)
            if (QFileInfo(directory).isDir()) pathEntries.push_back(directory);
        const QString currentPath = environment.value(QStringLiteral("PATH"));
        if (!currentPath.isEmpty()) pathEntries.push_back(currentPath);
        if (!pathEntries.isEmpty()) environment.insert(QStringLiteral("PATH"), pathEntries.join(QDir::listSeparator()));
    }
    taskProcess_->setProcessEnvironment(environment);
    appendLog(QStringLiteral("启动后端：") + program);
    taskProcess_->start();
    updateTaskControls();
    updateHardwareControls();
}

void MainWindow::consumeTaskOutput(bool standardError) {
    if (!taskProcess_) return;
    const QByteArray bytes = standardError ? taskProcess_->readAllStandardError()
                                          : taskProcess_->readAllStandardOutput();
    QString& buffer = standardError ? processStderrBuffer_ : processStdoutBuffer_;
    // The capture/reconstruction targets are built with MSVC /utf-8, so keep
    // their UTF-8 diagnostics intact when forwarding them into the GUI log.
    buffer += QString::fromUtf8(bytes);
    const auto finishGroupTiming = [this](int group) {
        const auto started = groupStartTimes_.take(group);
        if (started > 0) updateGroupStatus(group, 4, QStringLiteral("%1 s").arg(
            (QDateTime::currentMSecsSinceEpoch() - started) / 1000.0, 0, 'f', 1));
    };
    int newline = -1;
    while ((newline = buffer.indexOf(QLatin1Char('\n'))) >= 0) {
        QString line = buffer.left(newline);
        buffer.remove(0, newline + 1);
        if (line.endsWith(QLatin1Char('\r'))) line.chop(1);
        if (line.trimmed().isEmpty()) continue;
        appendLog(standardError ? QStringLiteral("stderr: ") + line : line);

        const QString normalized = line.trimmed();
        static const QRegularExpression progressPattern(
            QStringLiteral("^\\[(\\d+)\\s*/\\s*(\\d+)\\]\\s+(?:Loading\\s+)?(group_\\d+)"));
        auto match = progressPattern.match(normalized);
        if (match.hasMatch()) {
            if (currentProgressGroup_ > 0 && currentProgressGroup_ != match.captured(1).toInt())
                finishGroupTiming(currentProgressGroup_);
            currentProgressGroup_ = match.captured(1).toInt();
            currentProgressTotal_ = match.captured(2).toInt();
            hostProgress_.setStage(QStringLiteral("reconstructing"));
            const QRegularExpression idPattern(QStringLiteral("group_(\\d+)"));
            const auto idMatch = idPattern.match(match.captured(3));
            int groupNumber = currentProgressGroup_;
            if (idMatch.hasMatch()) {
                groupNumber = idMatch.captured(1).toInt();
                updateGroupStatus(groupNumber, 2, QStringLiteral("重建中"));
                if (!groupStartTimes_.contains(groupNumber)) groupStartTimes_.insert(groupNumber, QDateTime::currentMSecsSinceEpoch());
            }
            if (reconstructTotal_ > 0) {
                reconstructTotal_ = currentProgressTotal_;
                reconstructCurrentGroup_ = groupNumber;
                hostProgress_.updateStage(HostProgress::Stage::Reconstructing, QStringLiteral("running"),
                    int(reconstructedDoneGroups_.size()), reconstructTotal_, reconstructCurrentGroup_);
            }
            ui_->taskProgressBar->setRange(0, currentProgressTotal_);
            ui_->taskProgressBar->setValue(currentProgressGroup_ - 1);
            ui_->taskProgressBar->setFormat(QStringLiteral("%1 / %2 组")
                .arg(currentProgressGroup_ - 1).arg(currentProgressTotal_));
            ui_->queueStatusLabel->setText(QStringLiteral("队列：处理中 | 正在处理 %1 / %2 组")
                .arg(currentProgressGroup_).arg(currentProgressTotal_));
        }
        static const QRegularExpression fullScanSkipPattern(
            QStringLiteral("^\\[Scan\\]\\s+group_(\\d+):\\s+Skipped;"));
        match = fullScanSkipPattern.match(normalized);
        if (match.hasMatch()) {
            const int group = match.captured(1).toInt();
            skippedStageGroups_.insert(group);
            if (reconstructTotal_ > 0) {
                reconstructedDoneGroups_.insert(group);
                hostProgress_.updateStage(HostProgress::Stage::Reconstructing, QStringLiteral("running"),
                    int(reconstructedDoneGroups_.size()), reconstructTotal_, reconstructCurrentGroup_);
            }
        }
        static const QRegularExpression singleFrameDonePattern(
            QStringLiteral("^Single-frame reconstruction complete:"));
        if (singleFrameDonePattern.match(normalized).hasMatch() && reconstructTotal_ > 0) {
            reconstructedDoneGroups_.insert(1);
            reconstructStageDone_ = true;
            reconstructCurrentGroup_ = 1;
            hostProgress_.updateStage(HostProgress::Stage::Reconstructing, QStringLiteral("completed"), 1, 1, 1);
        }

        static const QRegularExpression incrementalRegistrationPattern(
            QStringLiteral("Incremental state group_(\\d+): .* -> (Registered|Failed|Pending)"));
        match = incrementalRegistrationPattern.match(normalized);
        if (match.hasMatch()) {
            const int group = match.captured(1).toInt();
            const QString state = match.captured(2);
            updateGroupStatus(group, 3,
                state == QStringLiteral("Registered") ? QStringLiteral("增量已配准") :
                state == QStringLiteral("Pending") ? QStringLiteral("待回溯") : QStringLiteral("增量失败"));
            if (registerTotal_ > 0) {
                registerCurrentGroup_ = group;
                if (state == QStringLiteral("Registered")) registeredDoneGroups_.insert(group);
                hostProgress_.updateStage(HostProgress::Stage::Registering, QStringLiteral("running"),
                    registeredEffectiveCount(), registerTotal_, registerCurrentGroup_);
            }
        }
        if (normalized.contains(QStringLiteral("[Incremental ICP] enabled after"))) {
            ui_->queueStatusLabel->setText(QStringLiteral("队列：采集、重建和增量配准并行运行"));
            if (registerTotal_ > 0) {
                hostProgress_.updateStage(HostProgress::Stage::Registering, QStringLiteral("running"),
                    registeredEffectiveCount(), registerTotal_, registerCurrentGroup_);
            }
        }
        static const QRegularExpression incrementalAttemptPattern(
            QStringLiteral("^\\[Incremental ICP\\]\\s+(?:Register|Backtrack)\\s+(\\d+)\\s*->\\s*(\\d+):"));
        match = incrementalAttemptPattern.match(normalized);
        if (match.hasMatch() && registerTotal_ > 0) {
            registerCurrentGroup_ = match.captured(1).toInt();
            hostProgress_.updateStage(HostProgress::Stage::Registering, QStringLiteral("running"),
                registeredEffectiveCount(), registerTotal_, registerCurrentGroup_);
        }
        static const QRegularExpression incrementalSkipPattern(
            QStringLiteral("^\\[Incremental ICP\\]\\s+group_(\\d+)\\s+skipped;"));
        match = incrementalSkipPattern.match(normalized);
        if (match.hasMatch() && registerTotal_ > 0) {
            skippedStageGroups_.insert(match.captured(1).toInt());
            hostProgress_.updateStage(HostProgress::Stage::Registering, QStringLiteral("running"),
                registeredEffectiveCount(), registerTotal_, registerCurrentGroup_);
        }
        static const QRegularExpression incrementalProgressPattern(
            QStringLiteral("\\[Incremental ICP\\] processed (\\d+)/(\\d+), registered (\\d+), pending (\\d+)"));
        match = incrementalProgressPattern.match(normalized);
        if (match.hasMatch()) {
            hostProgress_.setStage(QStringLiteral("registering"));
            ui_->queueStatusLabel->setText(QStringLiteral("队列：增量配准 | 已处理 %1 / %2 组，已配准 %3，待回溯 %4")
                .arg(match.captured(1), match.captured(2), match.captured(3), match.captured(4)));
            if (registerTotal_ > 0) {
                const int total = match.captured(2).toInt();
                const int registered = match.captured(3).toInt();
                if (total > 0) registerTotal_ = total;
                const int count = qMin(registerTotal_, qMax(registeredEffectiveCount(), registered + int(skippedStageGroups_.size())));
                hostProgress_.updateStage(HostProgress::Stage::Registering, QStringLiteral("running"),
                    count, registerTotal_, registerCurrentGroup_);
            }
        }
        if (normalized.contains(QStringLiteral("incremental ICP was unavailable"))) {
            hostProgress_.setStage(QStringLiteral("registering"));
            ui_->queueStatusLabel->setText(QStringLiteral("队列：采集与重建已结束 | 正在配准融合"));
            if (reconstructTotal_ > 0 && !reconstructStageDone_) {
                reconstructStageDone_ = true;
                hostProgress_.updateStage(HostProgress::Stage::Reconstructing, QStringLiteral("completed"),
                    int(reconstructedDoneGroups_.size()), reconstructTotal_, reconstructCurrentGroup_);
            }
            if (registerTotal_ > 0) {
                hostProgress_.updateStage(HostProgress::Stage::Registering, QStringLiteral("running"),
                    registeredEffectiveCount(), registerTotal_, registerCurrentGroup_);
            }
        }
        if (normalized.startsWith(QStringLiteral("[Pipeline] queue drained;"))) {
            if (reconstructTotal_ > 0 && !reconstructStageDone_) {
                reconstructStageDone_ = true;
                hostProgress_.updateStage(HostProgress::Stage::Reconstructing, QStringLiteral("completed"),
                    int(reconstructedDoneGroups_.size()), reconstructTotal_, reconstructCurrentGroup_);
            }
            if (registerTotal_ > 0 && !registerStageDone_) {
                registerStageDone_ = true;
                hostProgress_.updateStage(HostProgress::Stage::Registering, QStringLiteral("completed"),
                    registeredEffectiveCount(), registerTotal_, registerCurrentGroup_);
            }
            hostProgress_.setStage(QStringLiteral("fusing"));
            ui_->queueStatusLabel->setText(QStringLiteral("队列：采集与重建已结束 | 正在最终融合"));
        }

        static const QRegularExpression offlineAttemptPattern(
            QStringLiteral("^(?:Register|Backtrack)\\s+(\\d+)\\s*->\\s*(\\d+):"));
        match = offlineAttemptPattern.match(normalized);
        if (match.hasMatch()) {
            if (reconstructTotal_ > 0 && !reconstructStageDone_) {
                reconstructStageDone_ = true;
                hostProgress_.updateStage(HostProgress::Stage::Reconstructing, QStringLiteral("completed"),
                    int(reconstructedDoneGroups_.size()), reconstructTotal_, reconstructCurrentGroup_);
            }
            if (registerTotal_ > 0) {
                registerCurrentGroup_ = match.captured(1).toInt();
                hostProgress_.updateStage(HostProgress::Stage::Registering, QStringLiteral("running"),
                    registeredEffectiveCount(), registerTotal_, registerCurrentGroup_);
            }
        }
        static const QRegularExpression registrationPattern(
            QStringLiteral("State group_(\\d+): .* -> (Registered|Failed|Pending)"));
        match = registrationPattern.match(normalized);
        if (match.hasMatch()) {
            const int group = match.captured(1).toInt();
            const QString state = match.captured(2);
            if (reconstructTotal_ > 0 && !reconstructStageDone_) {
                reconstructStageDone_ = true;
                hostProgress_.updateStage(HostProgress::Stage::Reconstructing, QStringLiteral("completed"),
                    int(reconstructedDoneGroups_.size()), reconstructTotal_, reconstructCurrentGroup_);
            }
            if (state == QStringLiteral("Registered") || state == QStringLiteral("Failed")) {
                const bool registered = state == QStringLiteral("Registered");
                hostProgress_.setStage(QStringLiteral("registering"));
                updateGroupStatus(group, 3, registered ? QStringLiteral("已配准") : QStringLiteral("失败"));
                finishGroupTiming(group);
            }
            if (registerTotal_ > 0) {
                registerCurrentGroup_ = group;
                if (state == QStringLiteral("Registered")) registeredDoneGroups_.insert(group);
                hostProgress_.updateStage(HostProgress::Stage::Registering, QStringLiteral("running"),
                    registeredEffectiveCount(), registerTotal_, registerCurrentGroup_);
            }
        }
        if (normalized.contains(QStringLiteral("local/ICP points:")) && currentProgressGroup_ > 0) {
            finishGroupTiming(currentProgressGroup_);
            if (reconstructTotal_ > 0 && reconstructCurrentGroup_ > 0 && !reconstructStageDone_) {
                reconstructedDoneGroups_.insert(reconstructCurrentGroup_);
                hostProgress_.updateStage(HostProgress::Stage::Reconstructing, QStringLiteral("running"),
                    int(reconstructedDoneGroups_.size()), reconstructTotal_, reconstructCurrentGroup_);
            }
        }
        if (normalized.startsWith(QStringLiteral("[Incremental ICP] global pose refinement:")) ||
            normalized.startsWith(QStringLiteral("Global pose refinement:")) ||
            normalized.startsWith(QStringLiteral("Axis:")) ||
            normalized.startsWith(QStringLiteral("Fusion input/final points:"))) {
            if (registerTotal_ > 0 && !registerStageDone_) {
                registerStageDone_ = true;
                hostProgress_.updateStage(HostProgress::Stage::Registering, QStringLiteral("completed"),
                    registeredEffectiveCount(), registerTotal_, registerCurrentGroup_);
            }
            hostProgress_.setStage(QStringLiteral("fusing"));
        }

        static const QRegularExpression pipelinePattern(
            QStringLiteral("^\\[Pipeline\\]\\s+(group_(\\d+)):\\s+(Queued|Reconstructing|Reconstructed|Failed|TimedOut|Cancelled|Skipped)(?:;\\s*(.*))?$"));
        match = pipelinePattern.match(normalized);
        if (match.hasMatch()) {
            const int group = match.captured(2).toInt();
            const QString state = match.captured(3);
            if ((state == QStringLiteral("Queued") || state == QStringLiteral("Skipped")) &&
                captureTotal_ > 0 && !captureStageDone_) {
                capturedDoneGroups_.insert(group);
                if (int(capturedDoneGroups_.size()) >= captureTotal_) captureStageDone_ = true;
                hostProgress_.updateStage(HostProgress::Stage::Capturing,
                    captureStageDone_ ? QStringLiteral("completed") : QStringLiteral("running"),
                    int(capturedDoneGroups_.size()), captureTotal_, captureCurrentGroup_);
            }
            if (state == QStringLiteral("Skipped")) {
                skippedStageGroups_.insert(group);
                if (reconstructTotal_ > 0) {
                    reconstructedDoneGroups_.insert(group);
                    if (int(reconstructedDoneGroups_.size()) >= reconstructTotal_) reconstructStageDone_ = true;
                    hostProgress_.updateStage(HostProgress::Stage::Reconstructing,
                        reconstructStageDone_ ? QStringLiteral("completed") : QStringLiteral("running"),
                        int(reconstructedDoneGroups_.size()), reconstructTotal_, reconstructCurrentGroup_);
                }
            } else if (state == QStringLiteral("Reconstructed")) {
                updateGroupStatus(group, 2, QStringLiteral("已重建"));
                finishGroupTiming(group);
                if (reconstructTotal_ > 0) {
                    reconstructedDoneGroups_.insert(group);
                    if (int(reconstructedDoneGroups_.size()) >= reconstructTotal_) reconstructStageDone_ = true;
                    hostProgress_.updateStage(HostProgress::Stage::Reconstructing,
                        reconstructStageDone_ ? QStringLiteral("completed") : QStringLiteral("running"),
                        int(reconstructedDoneGroups_.size()), reconstructTotal_, reconstructCurrentGroup_);
                }
            } else if (state == QStringLiteral("Failed") || state == QStringLiteral("TimedOut") || state == QStringLiteral("Cancelled")) {
                updateGroupStatus(group, 2, QStringLiteral("失败"));
                finishGroupTiming(group);
            } else if (state == QStringLiteral("Reconstructing")) {
                hostProgress_.setStage(QStringLiteral("reconstructing"));
                updateGroupStatus(group, 2, QStringLiteral("重建中"));
                if (reconstructTotal_ > 0) {
                    reconstructCurrentGroup_ = group;
                    hostProgress_.updateStage(HostProgress::Stage::Reconstructing, QStringLiteral("running"),
                        int(reconstructedDoneGroups_.size()), reconstructTotal_, reconstructCurrentGroup_);
                }
            }
            if (taskExpectedGroupCount_ > 0 && state == QStringLiteral("Reconstructed")) {
                reconstructedCount_ = qMin(taskExpectedGroupCount_, reconstructedCount_ + 1);
                ui_->taskProgressBar->setRange(0, taskExpectedGroupCount_);
                ui_->taskProgressBar->setValue(reconstructedCount_);
                ui_->taskProgressBar->setFormat(QStringLiteral("%1 / %2 组").arg(reconstructedCount_).arg(taskExpectedGroupCount_));
                ui_->queueStatusLabel->setText(QStringLiteral("队列：重建中 | 已完成 %1 / %2 组")
                    .arg(reconstructedCount_).arg(taskExpectedGroupCount_));
            }
        }

        static const QRegularExpression capturePattern(QStringLiteral("===== group (\\d+) / (\\d+)"));
        match = capturePattern.match(normalized);
        if (match.hasMatch()) {
            hostProgress_.setStage(QStringLiteral("capturing"));
            const int group = match.captured(1).toInt();
            const int count = match.captured(2).toInt();
            if (currentProgressGroup_ > 0 && currentProgressGroup_ != group)
                finishGroupTiming(currentProgressGroup_);
            updateGroupStatus(group, 1, QStringLiteral("采集中"));
            if (!groupStartTimes_.contains(group)) groupStartTimes_.insert(group, QDateTime::currentMSecsSinceEpoch());
            currentProgressGroup_ = group;
            currentProgressTotal_ = count;
            if (captureTotal_ > 0) {
                if (taskKind_ == TaskKind::Demo && group > 1)
                    capturedDoneGroups_.insert(group - 1);
                captureCurrentGroup_ = group;
                captureTotal_ = count;
                hostProgress_.updateStage(HostProgress::Stage::Capturing, QStringLiteral("running"),
                    int(capturedDoneGroups_.size()), captureTotal_, captureCurrentGroup_);
            }
            ui_->taskProgressBar->setRange(0, count);
            ui_->taskProgressBar->setValue(group - 1);
            ui_->taskProgressBar->setFormat(QStringLiteral("%1 / %2 组").arg(group - 1).arg(count));
            ui_->queueStatusLabel->setText(QStringLiteral("队列：采集中 | 正在采集 %1 / %2 组").arg(group).arg(count));
        }
        if (normalized.contains(QStringLiteral("published capture.ready"))) {
            const QRegularExpression idPattern(QStringLiteral("(?:\\[Group\\s+(\\d+)\\]|group_(\\d+))"));
            match = idPattern.match(normalized);
            if (match.hasMatch()) {
                const int group = !match.captured(1).isEmpty() ? match.captured(1).toInt() : match.captured(2).toInt();
                updateGroupStatus(group, 1, QStringLiteral("已采集"));
                if (taskKind_ == TaskKind::CaptureRotary) finishGroupTiming(group);
                if (captureTotal_ > 0) {
                    capturedDoneGroups_.insert(group);
                    if (int(capturedDoneGroups_.size()) >= captureTotal_) captureStageDone_ = true;
                    hostProgress_.updateStage(HostProgress::Stage::Capturing,
                        captureStageDone_ ? QStringLiteral("completed") : QStringLiteral("running"),
                        int(capturedDoneGroups_.size()), captureTotal_, captureCurrentGroup_);
                }
            }
        }
        static const QRegularExpression captureSkippedPattern(QStringLiteral("^\\[GroupSkipped\\]\\s+(\\d+)\\s*/\\s*(\\d+)"));
        match = captureSkippedPattern.match(normalized);
        if (match.hasMatch() && captureTotal_ > 0) {
            const int group = match.captured(1).toInt();
            skippedStageGroups_.insert(group);
            capturedDoneGroups_.insert(group);
            if (int(capturedDoneGroups_.size()) >= captureTotal_) captureStageDone_ = true;
            hostProgress_.updateStage(HostProgress::Stage::Capturing,
                captureStageDone_ ? QStringLiteral("completed") : QStringLiteral("running"),
                int(capturedDoneGroups_.size()), captureTotal_, captureCurrentGroup_);
        }
        static const QRegularExpression replayPattern(QStringLiteral("^\\[Replay\\]\\s+(published|skipped)\\s+group_(\\d+)"));
        match = replayPattern.match(normalized);
        if (match.hasMatch() && captureTotal_ > 0) {
            const int group = match.captured(2).toInt();
            if (match.captured(1) == QStringLiteral("skipped")) skippedStageGroups_.insert(group);
            capturedDoneGroups_.insert(group);
            if (int(capturedDoneGroups_.size()) >= captureTotal_) captureStageDone_ = true;
            hostProgress_.updateStage(HostProgress::Stage::Capturing,
                captureStageDone_ ? QStringLiteral("completed") : QStringLiteral("running"),
                int(capturedDoneGroups_.size()), captureTotal_, captureCurrentGroup_);
        }
        static const QRegularExpression captureExitPattern(QStringLiteral("^\\[Online\\]\\s+Capture exit=(\\d+)"));
        match = captureExitPattern.match(normalized);
        if (match.hasMatch() && captureTotal_ > 0) {
            const int code = match.captured(1).toInt();
            if (code == 0) {
                captureStageDone_ = true;
                hostProgress_.updateStage(HostProgress::Stage::Capturing, QStringLiteral("completed"),
                    captureTotal_, captureTotal_, captureTotal_);
            } else {
                hostProgress_.updateStage(HostProgress::Stage::Capturing,
                    stopRequested_ ? QStringLiteral("stopped") : QStringLiteral("failed"),
                    int(capturedDoneGroups_.size()), captureTotal_, captureCurrentGroup_);
            }
        }
        static const QRegularExpression rotaryDonePattern(QStringLiteral("^\\[Done\\]\\s+rotary scan finished(?! with errors)"));
        if (rotaryDonePattern.match(normalized).hasMatch() && captureTotal_ > 0) {
            captureStageDone_ = true;
            hostProgress_.updateStage(HostProgress::Stage::Capturing, QStringLiteral("completed"),
                captureTotal_, captureTotal_, captureTotal_);
        }
        static const QRegularExpression livePreviewPattern(
            QStringLiteral("^Live preview:\\s+(.+);\\s*registered=\\d+$"));
        match = livePreviewPattern.match(normalized);
        if (match.hasMatch()) refreshLivePointCloud(match.captured(1).trimmed());
        static const QRegularExpression incrementalPreviewPattern(
            QStringLiteral("^\\[Incremental ICP\\] processed .*output=(.+)$"));
        match = incrementalPreviewPattern.match(normalized);
        if (match.hasMatch()) refreshLivePointCloud(match.captured(1).trimmed());
    }
}

void MainWindow::handleTaskFinished(int exitCode, QProcess::ExitStatus exitStatus) {
    if (!taskProcess_ || taskKind_ == TaskKind::None) return;
    consumeTaskOutput(false);
    consumeTaskOutput(true);
    const auto flush = [this](QString& buffer, const QString& prefix) {
        const QString line = buffer.trimmed();
        if (!line.isEmpty()) appendLog(prefix + line);
        buffer.clear();
    };
    flush(processStdoutBuffer_, QString());
    flush(processStderrBuffer_, QStringLiteral("stderr: "));
    const bool success = exitStatus == QProcess::NormalExit && exitCode == 0;
    QString partialCloud;
    int partialRegistered = 0;
    int partialUnresolved = 0;
    if (!stopRequested_ && exitStatus == QProcess::NormalExit && exitCode == 2 &&
        (taskKind_ == TaskKind::RebuildRotary || taskKind_ == TaskKind::CaptureAndRebuildRotary)) {
        QFile report(QDir(taskOutputDirectory_).filePath(QStringLiteral("scan_run.json")));
        if (report.open(QIODevice::ReadOnly)) {
            const auto data = QJsonDocument::fromJson(report.readAll()).object();
            const QString candidate = QDir(taskOutputDirectory_).filePath(QStringLiteral("rotary_icp_partial.ply"));
            partialRegistered = data.value(QStringLiteral("registeredCount")).toInt();
            partialUnresolved = data.value(QStringLiteral("unresolvedCount")).toInt();
            if (data.value(QStringLiteral("finalized")).toInt() == 1 &&
                data.value(QStringLiteral("outputWritten")).toInt() == 1 && partialRegistered > 0 &&
                data.value(QStringLiteral("finalPoints")).toDouble() > 0 && QFileInfo(candidate).isFile() &&
                QDir::cleanPath(QFileInfo(data.value(QStringLiteral("finalPly")).toString()).absoluteFilePath()) ==
                    QDir::cleanPath(QFileInfo(candidate).absoluteFilePath())) partialCloud = candidate;
        }
    }

    if (taskKind_ == TaskKind::CaptureAndRebuildSingle && taskPhase_ == TaskPhase::Capturing && success) {
        updateGroupStatus(1, 1, QStringLiteral("已采集"));
        if (captureTotal_ > 0) {
            capturedDoneGroups_.insert(1);
            captureStageDone_ = true;
            hostProgress_.updateStage(HostProgress::Stage::Capturing, QStringLiteral("completed"), 1, 1, 1);
        }
        hostProgress_.setStage(QStringLiteral("reconstructing"));
        if (reconstructTotal_ > 0) {
            reconstructCurrentGroup_ = 1;
            hostProgress_.updateStage(HostProgress::Stage::Reconstructing, QStringLiteral("running"), 0, 1, 1);
        }
        updateMobileProgress();
        taskUsesHardware_ = false;
        currentProgressGroup_ = 0;
        reconstructedCount_ = 0;
        ui_->taskProgressBar->setRange(0, 1);
        ui_->taskProgressBar->setValue(0);
        ui_->taskProgressBar->setFormat(QStringLiteral("重建 0 / 1 组"));
        appendLog(QStringLiteral("单组图像采集完成，开始单帧深度重建。"));
        launchTaskProcess(postCaptureProgram_, postCaptureArguments_, TaskPhase::Reconstructing);
        return;
    }

    if (success) {
        publishTaskOutputs(true);
        appendLog(QStringLiteral("任务完成：") + taskName_);
    } else if (!partialCloud.isEmpty()) {
        publishTaskOutputs(false);
        appendLog(QStringLiteral("部分配准完成：成功 %1 组，未配准 %2 组；已输出成功组的融合点云。")
            .arg(partialRegistered).arg(partialUnresolved));
        previewCompletedCloud(partialCloud, true);
    } else {
        publishTaskOutputs(false);
        if (stopRequested_)
            appendLog(QStringLiteral("任务已停止或未完整结束；保留已生成文件和诊断信息。"));
        else
            appendLog(QStringLiteral("任务失败，退出码 %1；请查看上方日志。").arg(exitCode));
    }

    hostProgress_.updateCounts(ui_->taskProgressBar->value(),ui_->taskProgressBar->maximum(),currentProgressGroup_);
    if (!partialCloud.isEmpty() && registerTotal_ > 0) {
        const int partialRegCount = qMin(registerTotal_, partialRegistered + int(skippedStageGroups_.size()));
        registerStageDone_ = true;
        hostProgress_.updateStage(HostProgress::Stage::Registering, QStringLiteral("completed"),
            partialRegCount, registerTotal_, registerCurrentGroup_);
    }
    if(stopRequested_) hostProgress_.finish(QStringLiteral("stopped"),QStringLiteral("主机已停止任务"));
    else if(!success && partialCloud.isEmpty()) hostProgress_.finish(QStringLiteral("failed"),QStringLiteral("任务未完成，请在主机查看日志"));
    else if(cleanupPending_) hostProgress_.setStage(QStringLiteral("cleaning"));
    else if(!partialCloud.isEmpty()) hostProgress_.finish(QStringLiteral("completed"),QStringLiteral("部分配准完成，已保留成功组"),true,QDateTime::currentMSecsSinceEpoch(),false);
    else hostProgress_.finish(QStringLiteral("completed"));
    updateMobileProgress();
    if (taskDiscardCaptureImages_ && !taskInputDirectory_.isEmpty()) {
        const QString capturePath = QDir::cleanPath(QFileInfo(taskInputDirectory_).absoluteFilePath());
        const QFileInfo captureInfo(capturePath);
        const QString captureParent = QDir::cleanPath(captureInfo.absolutePath());
        const QString staticParent = QDir::cleanPath(projectRoot().filePath(
            QStringLiteral("applications/image_saved/static_objects")));
        const QString rotaryParent = QDir::cleanPath(projectRoot().filePath(
            QStringLiteral("applications/image_saved/rotary_objects")));
        const bool generatedCapture = captureInfo.isDir() &&
            ((captureParent.compare(staticParent, Qt::CaseInsensitive) == 0 &&
              captureInfo.fileName().startsWith(QStringLiteral("gui_single_"))) ||
             (captureParent.compare(rotaryParent, Qt::CaseInsensitive) == 0 &&
              captureInfo.fileName().startsWith(QStringLiteral("gui_online_"))));
        if (generatedCapture) {
            QDir captureDirectory(capturePath);
            if (captureDirectory.removeRecursively())
                appendLog(QStringLiteral("已按设置删除本次采集图像目录：") + capturePath);
            else
                appendLog(QStringLiteral("无法删除本次采集图像目录：") + capturePath);
        }
    }

    if (taskSingleCaptureStorage_ && taskSingleCaptureStorage_->temporaryDirectory) {
        const QString temporaryPath = taskSingleCaptureStorage_->inputRoot;
        if (taskSingleCaptureStorage_->temporaryDirectory->remove())
            appendLog(QStringLiteral("未选择保留单视角原图，已清理本次临时采集图像。"));
        else
            appendLog(QStringLiteral("无法清理本次临时采集图像：") + temporaryPath);
    }
    taskSingleCaptureStorage_.reset();
    if (!taskCancelFile_.isEmpty()) QFile::remove(taskCancelFile_);
    taskKind_ = TaskKind::None;
    taskPhase_ = TaskPhase::None;
    taskName_.clear();
    taskProgram_.clear();
    taskArguments_.clear();
    postCaptureProgram_.clear();
    postCaptureArguments_.clear();
    taskInputDirectory_.clear();
    taskGroupName_.clear();
    taskOutputDirectory_.clear();
    taskCancelFile_.clear();
    taskUsesHardware_ = false;
    taskDiscardCaptureImages_ = false;
    pendingTaskStart_ = false;
    stopRequested_ = false;
    taskExpectedGroupCount_ = 0;
    currentProgressGroup_ = 0;
    currentProgressTotal_ = 0;
    reconstructedCount_ = 0;
    resetStageProgressTracking();
    ui_->taskProgressBar->setRange(0, 100);
    ui_->taskProgressBar->setValue(success || !partialCloud.isEmpty() ? 100 : 0);
    ui_->taskProgressBar->setFormat(cleanupPending_ ? QStringLiteral("正在清理点云") :
        success ? QStringLiteral("完成") : !partialCloud.isEmpty() ? QStringLiteral("部分配准完成") : QStringLiteral("已停止/失败"));
    ui_->queueStatusLabel->setText(cleanupPending_ ? QStringLiteral("队列：自动去背景与转台") :
                                   success ? QStringLiteral("队列：空闲  |  已完成")
                                           : !partialCloud.isEmpty() ? QStringLiteral("队列：空闲  |  部分配准完成")
                                                                     : QStringLiteral("队列：空闲  |  任务未完整完成"));
    ui_->captureStatusLabel->setText(QStringLiteral("采集状态：空闲"));
    updateTaskControls();
    updateHardwareControls();
}

void MainWindow::requestStopTask() {
    if (taskKind_ == TaskKind::None) {
        appendLog(QStringLiteral("当前没有外部采集或重建任务。"));
        return;
    }
    if (pendingTaskStart_) {
        pendingTaskStart_ = false;
        hostProgress_.finish(QStringLiteral("stopped"),QStringLiteral("主机已取消启动")); updateMobileProgress();
        resetStageProgressTracking();
        taskSingleCaptureStorage_.reset();
        taskKind_ = TaskKind::None;
        taskPhase_ = TaskPhase::None;
        taskUsesHardware_ = false;
        QFile::remove(taskCancelFile_);
        appendLog(QStringLiteral("已取消启动请求；已断开的设备需要手动重新连接。"));
        updateTaskControls();
        updateHardwareControls();
        return;
    }
    if (!taskProcess_ || taskProcess_->state() == QProcess::NotRunning) return;
    if (!taskCancelFile_.isEmpty()) {
        QFile marker(taskCancelFile_);
        if (!marker.open(QIODevice::WriteOnly | QIODevice::Text)) {
            appendLog(QStringLiteral("无法写入停止标记；为保护设备，未强制结束扫描程序。"));
            return;
        }
        marker.write("stop after current group\n");
        marker.close();
        stopRequested_ = true;
        hostProgress_.stopping(); updateMobileProgress();
        appendLog(taskUsesHardware_
            ? QStringLiteral("已请求停止；采集完成当前组后安全释放设备，不执行扫描回程；后台重建/ICP中断并取消排队任务。")
            : QStringLiteral("已请求停止；正在中断重建/ICP并取消排队任务，不继续最终融合。"));
        ui_->stopTaskButton->setEnabled(false);
        ui_->stopCaptureButton->setEnabled(false);
        return;
    }

    stopRequested_ = true;
    hostProgress_.stopping(); updateMobileProgress();
    appendLog(QStringLiteral("正在等待当前操作结束；重建结果不会标记为成功。"));
}

void MainWindow::updateTaskControls() {
    const bool active = taskKind_ != TaskKind::None || pendingTaskStart_;
    for (auto* button : {ui_->captureGroupButton, ui_->rebuildGroupButton,
                         ui_->rotaryCaptureButton, ui_->rotaryRebuildButton,
                         ui_->singleCaptureReconstructButton, ui_->rotaryCaptureReconstructButton,
                         ui_->demoScanButton})
        button->setEnabled(!active && !cleanupPending_);
    ui_->stopTaskButton->setEnabled(active && !stopRequested_);
    ui_->stopCaptureButton->setEnabled((taskUsesHardware_ && active && !stopRequested_) ||
        previewRunning_ || capturingImage_ || panMoving_ || projectorProjectionActive_);
}

void MainWindow::publishTaskOutputs(bool complete) {
    if (taskKind_ == TaskKind::CaptureSingleGroup || taskKind_ == TaskKind::CaptureAndRebuildSingle) {
        if (complete) updateGroupStatus(1, 1, QStringLiteral("已采集"));
    }
    if (taskKind_ == TaskKind::CaptureRotary || taskKind_ == TaskKind::CaptureAndRebuildRotary) {
        if (complete)
            for (int group = 1; group <= taskExpectedGroupCount_; ++group)
                updateGroupStatus(group, 1, QStringLiteral("已采集"));
    }

    if (taskKind_ == TaskKind::RebuildSingleGroup || taskKind_ == TaskKind::CaptureAndRebuildSingle) {
        const QRegularExpression idPattern(QStringLiteral("group_(\\d+)"));
        const auto match = idPattern.match(taskGroupName_);
        const int groupId = match.hasMatch() ? match.captured(1).toInt() : 1;
        const QString cloud = QDir(taskOutputDirectory_).filePath(
            QStringLiteral("group_pointclouds/%1_single_frame_postprocessed.ply").arg(taskGroupName_));
        if (QFileInfo(cloud).isFile()) {
            setGroupPointCloudPath(groupId, cloud);
            updateGroupStatus(groupId, 2, QStringLiteral("已重建"));
            if (complete) previewCompletedCloud(cloud, false);
        }
        return;
    }

    if (taskKind_ == TaskKind::RebuildRotary || taskKind_ == TaskKind::CaptureAndRebuildRotary) {
        for (int group = 1; group <= taskExpectedGroupCount_; ++group) {
            const QString name = QStringLiteral("group_%1").arg(group, 3, 10, QLatin1Char('0'));
            const QString cloud = QDir(taskOutputDirectory_).filePath(
                QStringLiteral("group_pointclouds/%1_coarse_aligned.ply").arg(name));
            if (QFileInfo(cloud).isFile()) {
                setGroupPointCloudPath(group, cloud);
                updateGroupStatus(group, 2, QStringLiteral("已重建"));
            }
        }
        if (complete) {
            const QString merged = QDir(taskOutputDirectory_).filePath(QStringLiteral("rotary_icp_merged.ply"));
            if (QFileInfo(merged).isFile()) previewCompletedCloud(merged, true);
        } else {
            const QString partial = QDir(taskOutputDirectory_).filePath(QStringLiteral("rotary_icp_partial.ply"));
            if (QFileInfo(partial).isFile()) appendLog(QStringLiteral("检测到部分融合点云：") + partial);
        }
    }
}

void MainWindow::updateGroupStatus(int groupNumber, int column, const QString& status) {
    if (groupNumber < 1 || groupNumber > ui_->groupStatusTable->rowCount() ||
        column < 1 || column > 4) return;
    auto* item = ui_->groupStatusTable->item(groupNumber - 1, column);
    if (item) item->setText(status);
}

void MainWindow::closeEvent(QCloseEvent* event) {
    if (mobileDialog_ && mobileDialog_->isPublishing()) {
        QMessageBox::information(this, QStringLiteral("模型发布中"), QStringLiteral("请等待模型发布或服务准备完成后再退出。"));
        event->ignore();
        return;
    }
    if (cleanupPending_) {
        statusBar()->showMessage(QStringLiteral("正在保存清理结果，请稍候。"));
        event->ignore();
        return;
    }
    if (taskKind_ != TaskKind::None || pendingTaskStart_) {
        QMessageBox::information(this, QStringLiteral("任务仍在运行"),
            QStringLiteral("请等待任务结束，或先请求停止后再关闭工作台，以免中断设备收尾。"));
        event->ignore();
        return;
    }
    QMainWindow::closeEvent(event);
}

CameraConfiguration MainWindow::cameraConfiguration() const {
    CameraConfiguration config;
    config.exposureUs = ui_->exposureSpin->value();
    config.triggerEnabled = ui_->cameraTriggerModeCombo->currentIndex() == 1;
    config.triggerSource = ui_->cameraTriggerSourceCombo->currentText().remove(QLatin1Char(' '));
    config.fallingEdge = ui_->cameraTriggerEdgeCombo->currentIndex() == 1;
    config.triggerDelayUs = ui_->triggerDelaySpin->value();
    return config;
}

void MainWindow::connectHardwareBackend() {
    hardware_ = new HardwareBackend(this);
    connect(hardware_, &HardwareBackend::logMessage, this, &MainWindow::appendLog);
    connect(hardware_, &HardwareBackend::cameraList, this,
        [this](const QStringList& names, const QStringList& serials) {
            ui_->cameraDeviceCombo->clear();
            for (qsizetype i = 0; i < names.size(); ++i)
                ui_->cameraDeviceCombo->addItem(names[i], serials[i]);
            if (names.isEmpty()) ui_->cameraDeviceCombo->addItem(QStringLiteral("未发现 Basler USB 相机"));
            updateHardwareControls();
        });
    connect(hardware_, &HardwareBackend::cameraState, this,
        [this](bool connected, bool preview, bool capturing) {
            cameraConnected_ = connected;
            previewRunning_ = preview;
            capturingImage_ = capturing;
            updateHardwareControls();
        });
    connect(hardware_, &HardwareBackend::cameraSettings, this,
        [this](const CameraConfiguration& config) {
            const QSignalBlocker exposureBlock(ui_->exposureSpin);
            const QSignalBlocker triggerBlock(ui_->cameraTriggerModeCombo);
            const QSignalBlocker sourceBlock(ui_->cameraTriggerSourceCombo);
            const QSignalBlocker edgeBlock(ui_->cameraTriggerEdgeCombo);
            const QSignalBlocker delayBlock(ui_->triggerDelaySpin);
            ui_->exposureSpin->setValue(qRound(config.exposureUs));
            ui_->cameraTriggerModeCombo->setCurrentIndex(config.triggerEnabled ? 1 : 0);
            for (int i = 0; i < ui_->cameraTriggerSourceCombo->count(); ++i) {
                if (ui_->cameraTriggerSourceCombo->itemText(i).remove(QLatin1Char(' ')) == config.triggerSource) {
                    ui_->cameraTriggerSourceCombo->setCurrentIndex(i);
                    break;
                }
            }
            ui_->cameraTriggerEdgeCombo->setCurrentIndex(config.fallingEdge ? 1 : 0);
            triggerDelayWritable_ = config.triggerDelayWritable;
            ui_->triggerDelaySpin->setRange(qCeil(config.triggerDelayMinUs), qFloor(config.triggerDelayMaxUs));
            ui_->triggerDelaySpin->setValue(qRound(config.triggerDelayUs));
            ui_->triggerDelaySpin->setToolTip(config.triggerDelayWritable
                ? QStringLiteral("设备允许 %1–%2 μs，显示值来自相机回读。")
                    .arg(config.triggerDelayMinUs).arg(config.triggerDelayMaxUs)
                : QStringLiteral("当前触发模式下延时不可写，保持设备值。"));
            const QString exposureReadback =
                QStringLiteral("%1 μs（设备回读）").arg(qRound(config.exposureUs));
            if (pendingCameraParameter_ == 2)
                setParameterCurrent(QStringLiteral("multiExposure"), exposureReadback);
            else
                setParameterCurrent(QStringLiteral("singleExposure"), exposureReadback);
            setParameterCurrent(QStringLiteral("triggerSource"), config.triggerSource);
        });
    connect(hardware_, &HardwareBackend::cameraConfigurationWriteback, this,
        [this](bool success, const CameraConfiguration& actual, const QString& message) {
            if (pendingCameraParameter_ == 0) return;
            const int requestedKind = pendingCameraParameter_;
            pendingCameraParameter_ = 0;
            const QString exposureReadback =
                QStringLiteral("%1 μs（设备回读）").arg(qRound(actual.exposureUs));
            if (requestedKind == 2)
                setParameterCurrent(QStringLiteral("multiExposure"), exposureReadback);
            else if (requestedKind == 1)
                setParameterCurrent(QStringLiteral("singleExposure"), exposureReadback);
            setParameterCurrent(QStringLiteral("triggerSource"), actual.triggerSource);
            if (success) {
                setParameterFeedback(QStringLiteral("camera"),
                    QStringLiteral("写入成功：设备回读曝光 %1 μs、触发源 %2。")
                        .arg(qRound(actual.exposureUs)).arg(actual.triggerSource), true);
                return;
            }
            const QString parameterName = requestedKind == 1 ? QStringLiteral("单视角曝光") :
                requestedKind == 2 ? QStringLiteral("多视角曝光") : QStringLiteral("触发源");
            setParameterFeedback(QStringLiteral("camera"),
                QStringLiteral("写入失败（%1）：%2").arg(parameterName, message), false);
        });
    connect(hardware_, &HardwareBackend::cameraBusy, this, [this](bool busy) {
        cameraBusy_ = busy;
        updateHardwareControls();
    });
    connect(hardware_, &HardwareBackend::previewImage, this, &MainWindow::setCameraPreviewImage);
    connect(hardware_, &HardwareBackend::projectorState, this,
        [this](bool connected, bool trigger) {
            projectorConnected_ = connected;
            if (!connected) projectorProjectionActive_ = false;
            if (connected) {
                const QSignalBlocker blocker(ui_->projectorTriggerOut2Check);
                ui_->projectorTriggerOut2Check->setChecked(trigger);
            }
            updateHardwareControls();
        });
    connect(hardware_, &HardwareBackend::projectorBusy, this, [this](bool busy) {
        projectorBusy_ = busy;
        updateHardwareControls();
    });
    connect(hardware_, &HardwareBackend::projectorProjectionState, this, [this](bool active) {
        projectorProjectionActive_ = active;
        updateHardwareControls();
    });
    connect(hardware_, &HardwareBackend::projectorLedCurrentReadback,
            ledCurrentDialog_, &LedCurrentDialog::showReadback);
    connect(hardware_, &HardwareBackend::projectorLedCurrentReadback, this,
        [this](bool success, int redMa, int greenMa, int blueMa, const QString& message) {
            if (!applyingParameterLed_ || pendingLedParameterChannel_ != -1) return;
            if (!success) {
                applyingParameterLed_ = false;
                setParameterCurrent(QStringLiteral("ledCurrent"), QStringLiteral("寫入前回讀失敗"));
                setParameterFeedback(QStringLiteral("projector"),
                    QStringLiteral("写入失败：无法读取写入前 RGB LED 电流：") + message, false);
                return;
            }
            setParameterCurrent(QStringLiteral("ledCurrent"),
                QStringLiteral("写入前 RGB：%1 / %2 / %3 mA").arg(redMa).arg(greenMa).arg(blueMa));
            pendingLedParameterChannel_ = 0;
            hardware_->setProjectorLedCurrent(0, parameterLedCurrentSpin_->value());
        });
    connect(hardware_, &HardwareBackend::projectorLedCurrentWriteback,
            ledCurrentDialog_, &LedCurrentDialog::showWriteback);
    connect(hardware_, &HardwareBackend::projectorLedCurrentWriteback, this,
        [this](bool success, bool readbackAvailable, int channel, int requestedMa,
               int redMa, int greenMa, int blueMa, const QString& message) {
            if (!applyingParameterLed_) return;
            if (!success) {
                applyingParameterLed_ = false;
                pendingLedParameterChannel_ = -1;
                if (readbackAvailable) {
                    setParameterCurrent(QStringLiteral("ledCurrent"),
                        QStringLiteral("当前 RGB 回读：%1 / %2 / %3 mA").arg(redMa).arg(greenMa).arg(blueMa));
                }
                setParameterFeedback(QStringLiteral("projector"),
                    QStringLiteral("写入失败：") + message, false);
                return;
            }
            if (channel != pendingLedParameterChannel_) return;
            if (channel < 2) {
                pendingLedParameterChannel_ = channel + 1;
                hardware_->setProjectorLedCurrent(channel + 1, requestedMa);
                return;
            }
            applyingParameterLed_ = false;
            pendingLedParameterChannel_ = -1;
            setParameterCurrent(QStringLiteral("ledCurrent"),
                QStringLiteral("当前 RGB 回读：%1 / %2 / %3 mA").arg(redMa).arg(greenMa).arg(blueMa));
            setParameterFeedback(QStringLiteral("projector"),
                QStringLiteral("写入成功：RGB 三路均设置为 %1 mA，设备回读 %2 / %3 / %4 mA。")
                    .arg(requestedMa).arg(redMa).arg(greenMa).arg(blueMa), true);
        });
    connect(ledCurrentDialog_, &LedCurrentDialog::readRequested,
            hardware_, &HardwareBackend::readProjectorLedCurrents);
    connect(ledCurrentDialog_, &LedCurrentDialog::writeRequested,
            hardware_, &HardwareBackend::setProjectorLedCurrent);
    connect(hardware_, &HardwareBackend::portList, this, [this](const QStringList& ports) {
        const auto selected = ui_->serialPortCombo->currentText();
        ui_->serialPortCombo->clear();
        ui_->serialPortCombo->addItems(ports);
        const int previous = ui_->serialPortCombo->findText(selected, Qt::MatchFixedString);
        if (previous >= 0) ui_->serialPortCombo->setCurrentIndex(previous);
#ifdef Q_OS_LINUX
        else {
            const int preferred = ui_->serialPortCombo->findText(QStringLiteral("ttyUSB1"), Qt::MatchFixedString);
            if (preferred >= 0) ui_->serialPortCombo->setCurrentIndex(preferred);
        }
#endif
        if (ports.isEmpty()) ui_->serialPortCombo->addItem(QStringLiteral("未发现串口"));
    });
    connect(hardware_, &HardwareBackend::serialState, this,
        [this](bool connected, bool moving) {
            if (stageConnected_ != connected) serialDecoder_.reset();
            stageConnected_ = connected;
            panMoving_ = moving;
            updateHardwareControls();
        });
    connect(hardware_, &HardwareBackend::serialReceived, this, [this](const QByteArray& bytes) {
        try {
            serialDecoder_.configure(ui_->serialReceiveModeCombo->currentIndex() == 0,
                                     ui_->serialTextEncodingCombo->currentText());
            ui_->serialReceiveOutput->moveCursor(QTextCursor::End);
            ui_->serialReceiveOutput->insertPlainText(serialDecoder_.decode(bytes));
        } catch (const std::exception& error) {
            appendLog(QStringLiteral("串口数据显示失败：") + QString::fromUtf8(error.what()));
        }
    });
    connect(hardware_, &HardwareBackend::tiltCommanded, this, [this](int angle) {
        const QSignalBlocker blocker(ui_->armAngleSpin);
        ui_->armAngleSpin->setValue(angle);
    });

    connect(ui_->refreshCameraButton, &QPushButton::clicked, hardware_, &HardwareBackend::refreshCameras);
    connect(ui_->connectCameraButton, &QPushButton::clicked, this, [this] {
        hardware_->connectCamera(ui_->cameraDeviceCombo->currentData().toString(), cameraConfiguration());
    });
    connect(ui_->disconnectCameraButton, &QPushButton::clicked, hardware_, &HardwareBackend::disconnectCamera);
    connect(ui_->liveViewButton, &QPushButton::clicked, this,
        [this] { hardware_->setPreview(!previewRunning_); });
    connect(ui_->captureImageButton, &QPushButton::clicked, this, [this] {
        const auto directory = QFileDialog::getExistingDirectory(this, QStringLiteral("选择单帧图像保存目录"),
            ui_->captureGroupOutputEdit->text());
        if (!directory.isEmpty()) {
            QDir output(directory);
            QString path;
            for (int index = 0; index < 100000; ++index) {
                const auto candidate = output.filePath(QStringLiteral("image_%1.bmp")
                    .arg(index, 4, 10, QLatin1Char('0')));
                if (!QFileInfo::exists(candidate)) { path = candidate; break; }
            }
            if (path.isEmpty()) appendLog(QStringLiteral("单帧保存失败：目录中的编号文件已达到上限。"));
            else hardware_->captureImage(path);
        }
    });
    connect(ui_->softwareTriggerButton, &QPushButton::clicked, hardware_, &HardwareBackend::softwareTrigger);
    const auto applyCamera = [this] {
        updateHardwareControls();
        if (cameraConnected_ && !loadingSettings_ && !cameraBusy_)
            hardware_->configureCamera(cameraConfiguration());
    };
    connect(ui_->exposureSpin, &QSpinBox::editingFinished, this, applyCamera);
    connect(ui_->cameraTriggerModeCombo, &QComboBox::currentIndexChanged, this, [applyCamera](int) { applyCamera(); });
    connect(ui_->cameraTriggerSourceCombo, &QComboBox::currentIndexChanged, this, [this, applyCamera](int) {
        if (loadingSettings_) return;
        if (ui_->cameraTriggerSourceCombo->currentText() == QStringLiteral("Software")) {
            // One SDK configuration request, including TriggerMode=On. Merely
            // changing the source used to leave the software button disabled.
            const QSignalBlocker blocker(ui_->cameraTriggerModeCombo);
            ui_->cameraTriggerModeCombo->setCurrentIndex(1);
        }
        updateHardwareControls();
        applyCamera();
    });
    connect(ui_->cameraTriggerEdgeCombo, &QComboBox::currentIndexChanged, this, [applyCamera](int) { applyCamera(); });
    connect(ui_->triggerDelaySpin, &QSpinBox::editingFinished, this, applyCamera);

    connect(ui_->connectProjectorButton, &QPushButton::clicked, this,
        [this] { hardware_->connectProjector(ui_->projectorTriggerOut2Check->isChecked()); });
    connect(ui_->disconnectProjectorButton, &QPushButton::clicked, hardware_, &HardwareBackend::disconnectProjector);
    connect(ui_->projectorTriggerOut2Check, &QCheckBox::clicked, this, [this](bool enabled) {
        if (projectorConnected_) hardware_->setProjectorTrigger(enabled);
    });
    connect(ui_->projectOnceButton, &QPushButton::clicked, this, [this] { hardware_->project(false); });
    connect(ui_->projectStartButton, &QPushButton::clicked, this, [this] { hardware_->project(true); });
    connect(ui_->projectStopButton, &QPushButton::clicked, hardware_, &HardwareBackend::stopProjection);
    connect(ui_->ledCurrentDialogButton, &QPushButton::clicked, this, [this] {
        ledCurrentDialog_->setProjectorState(projectorConnected_, projectorBusy_, projectorProjectionActive_);
        ledCurrentDialog_->show();
        ledCurrentDialog_->raise();
        ledCurrentDialog_->activateWindow();
    });
    connect(ui_->refreshPortsButton, &QPushButton::clicked, hardware_, &HardwareBackend::refreshPorts);
    connect(ui_->connectStageButton, &QPushButton::clicked, this, [this] {
        SerialConfiguration config;
        config.port = ui_->serialPortCombo->currentText();
        config.baud = ui_->serialBaudCombo->currentText().toInt();
        config.dataBits = ui_->serialDataBitsCombo->currentText().toInt();
        config.stopBitsIndex = ui_->serialStopBitsCombo->currentIndex();
        config.parityIndex = ui_->serialParityCombo->currentIndex();
        if (stageConnected_) hardware_->closeSerial();
        else hardware_->openSerial(config);
    });
    connect(ui_->panTestButton, &QPushButton::clicked, this,
        [this] { hardware_->movePan(ui_->panForwardSpeedSpin->value(), ui_->panForwardMsSpin->value()); });
    connect(ui_->panReturnTestButton, &QPushButton::clicked, this,
        [this] { hardware_->movePan(ui_->panReturnSpeedSpin->value(), ui_->panReturnMsSpin->value()); });
    connect(ui_->armSendButton, &QPushButton::clicked, this,
        [this] { hardware_->moveTilt(ui_->armAngleSpin->value()); });
    connect(ui_->panStopButton, &QPushButton::clicked, hardware_, &HardwareBackend::stopPan);
    connect(ui_->stopCaptureButton, &QPushButton::clicked, this, [this] {
        if (taskUsesHardware_ && taskKind_ != TaskKind::None) requestStopTask();
        if (previewRunning_ || capturingImage_) hardware_->setPreview(false);
        if (panMoving_) hardware_->stopPan();
        if (projectorConnected_) hardware_->stopProjection();
        if (!taskUsesHardware_)
            appendLog(QStringLiteral("已请求停止硬件页当前预览、采集等待、运动和投影。"));
    });
    connect(ui_->serialReceiveModeCombo, &QComboBox::currentIndexChanged, this,
        [this](int) { serialDecoder_.configure(ui_->serialReceiveModeCombo->currentIndex() == 0,
                                                ui_->serialTextEncodingCombo->currentText()); });
    connect(ui_->serialTextEncodingCombo, &QComboBox::currentIndexChanged, this,
        [this](int) { serialDecoder_.configure(ui_->serialReceiveModeCombo->currentIndex() == 0,
                                                ui_->serialTextEncodingCombo->currentText()); });
    hardware_->refreshCameras();
    hardware_->refreshPorts();
    updateHardwareControls();
}

void MainWindow::updateHardwareControls() {
    const QString cameraState = !cameraConnected_ ? QStringLiteral("相机：未连接") :
        capturingImage_ ? QStringLiteral("相机：正在采集") :
        previewRunning_ ? QStringLiteral("相机：预览中") : QStringLiteral("相机：已连接");
    const QString projectorState = !projectorConnected_ ? QStringLiteral("投影仪：未连接") :
        projectorProjectionActive_ ? QStringLiteral("投影仪：投影中") : QStringLiteral("投影仪：已连接");
    const QString stageState = !stageConnected_ ? QStringLiteral("平台：串口未打开") :
        panMoving_ ? QStringLiteral("平台：云台运动中") : QStringLiteral("平台：已连接");
    ui_->hardwareStatusLabel->setText(cameraState + QStringLiteral("  |  ") + projectorState +
        QStringLiteral("  |  ") + stageState);
    ui_->refreshCameraButton->setEnabled(!cameraBusy_ && !capturingImage_);
    ui_->cameraDeviceCombo->setEnabled(!cameraConnected_ && !cameraBusy_);
    ui_->connectCameraButton->setEnabled(!cameraConnected_ && !cameraBusy_ &&
                                         ui_->cameraDeviceCombo->currentData().isValid());
    ui_->disconnectCameraButton->setEnabled(cameraConnected_ && !cameraBusy_);
    ui_->liveViewButton->setEnabled(cameraConnected_ && !cameraBusy_ && !capturingImage_);
    ui_->liveViewButton->setText(previewRunning_ ? QStringLiteral("停止预览") : QStringLiteral("实时预览"));
    ui_->captureImageButton->setEnabled(cameraConnected_ && !cameraBusy_ && !capturingImage_);
    ui_->softwareTriggerButton->setEnabled(cameraConnected_ && !cameraBusy_ &&
        ui_->cameraTriggerModeCombo->currentIndex() == 1 &&
        ui_->cameraTriggerSourceCombo->currentText().remove(QLatin1Char(' ')) == QStringLiteral("Software"));
    ui_->softwareTriggerButton->setToolTip(!cameraConnected_ ? QStringLiteral("请先连接相机。") :
        cameraBusy_ ? QStringLiteral("正在应用相机参数，请稍候。") :
        ui_->cameraTriggerSourceCombo->currentText() != QStringLiteral("Software")
            ? QStringLiteral("请将触发源设为 Software。") :
        ui_->cameraTriggerModeCombo->currentIndex() != 1
            ? QStringLiteral("请开启触发模式。") : QStringLiteral("发送一次软件触发，并显示新图像。"));
    const QList<QWidget*> cameraSettingsWidgets = {
        ui_->exposureSpin, ui_->cameraTriggerModeCombo, ui_->cameraTriggerSourceCombo,
        ui_->cameraTriggerEdgeCombo, ui_->triggerDelaySpin};
    for (auto* widget : cameraSettingsWidgets)
        widget->setEnabled(!cameraBusy_ && !capturingImage_);
    ui_->triggerDelaySpin->setEnabled(cameraConnected_ && !cameraBusy_ && !capturingImage_ &&
        ui_->cameraTriggerModeCombo->currentIndex() == 1 && triggerDelayWritable_);
    ui_->connectProjectorButton->setEnabled(!projectorConnected_ && !projectorBusy_);
    ui_->disconnectProjectorButton->setEnabled(projectorConnected_ && !projectorBusy_);
    ui_->projectOnceButton->setEnabled(projectorConnected_ && !projectorBusy_);
    ui_->projectStartButton->setEnabled(projectorConnected_ && !projectorBusy_);
    ui_->projectStopButton->setEnabled(projectorConnected_ && !projectorBusy_);
    ui_->ledCurrentDialogButton->setEnabled(projectorConnected_ && !projectorBusy_);
    ui_->projectorTriggerOut2Check->setEnabled(!projectorBusy_);
    if (ledCurrentDialog_)
        ledCurrentDialog_->setProjectorState(projectorConnected_, projectorBusy_, projectorProjectionActive_);
    ui_->actionLoadSettings->setEnabled(!cameraConnected_ && !projectorConnected_ &&
        !stageConnected_ && !cameraBusy_ && !projectorBusy_);
    ui_->refreshPortsButton->setEnabled(!stageConnected_);
    ui_->serialPortCombo->setEnabled(!stageConnected_);
    ui_->serialBaudCombo->setEnabled(!stageConnected_);
    ui_->serialDataBitsCombo->setEnabled(!stageConnected_);
    ui_->serialStopBitsCombo->setEnabled(!stageConnected_);
    ui_->serialParityCombo->setEnabled(!stageConnected_);
    ui_->connectStageButton->setText(stageConnected_ ? QStringLiteral("关闭串口") : QStringLiteral("打开串口"));
    ui_->panTestButton->setEnabled(stageConnected_ && !panMoving_);
    ui_->panReturnTestButton->setEnabled(stageConnected_ && !panMoving_);
    ui_->armSendButton->setEnabled(stageConnected_ && !panMoving_);
    ui_->panStopButton->setEnabled(stageConnected_);
}

void MainWindow::chooseDirectory(const QString& title, QLineEdit* target) {
    const QString selected = QFileDialog::getExistingDirectory(this, title, target->text());
    if (!selected.isEmpty()) {
        target->setText(selected);
        appendLog(title + QStringLiteral("：") + selected);
    }
}

void MainWindow::rebuildGroupStatusTable() {
    constexpr int kPlannedGroupCount = 24;
    ui_->groupStatusTable->setRowCount(kPlannedGroupCount);
    for (int row = 0; row < kPlannedGroupCount; ++row) {
        const int group = row + 1;
        ui_->groupStatusTable->setItem(row, 0, new QTableWidgetItem(
            QStringLiteral("%1").arg(group, 3, 10, QLatin1Char('0'))));
        for (int column = 1; column < 5; ++column)
            ui_->groupStatusTable->setItem(row, column, new QTableWidgetItem(QStringLiteral("—")));
        auto* button = new QPushButton(QStringLiteral("查看"), ui_->groupStatusTable);
        button->setMinimumHeight(qMax(28, button->sizeHint().height()));
        ui_->groupStatusTable->setRowHeight(row, button->minimumHeight() + 4);
        button->setEnabled(false);
        button->setToolTip(QStringLiteral("该组尚无点云文件"));
        connect(button, &QPushButton::clicked, this, [this, group] {
            openGroupPointCloud(group);
        });
        ui_->groupStatusTable->setCellWidget(row, 5, button);
    }
}

void MainWindow::setGroupPointCloudPath(int groupNumber, const QString& filePath) {
    if (groupNumber < 1 || groupNumber > ui_->groupStatusTable->rowCount()) return;
    auto* button = qobject_cast<QPushButton*>(ui_->groupStatusTable->cellWidget(groupNumber - 1, 5));
    if (!button) return;
    if (filePath.isEmpty()) groupPointCloudPaths_.remove(groupNumber);
    else groupPointCloudPaths_.insert(groupNumber, filePath);
    button->setEnabled(QFileInfo::exists(filePath));
    button->setToolTip(button->isEnabled() ? filePath : QStringLiteral("该组尚无点云文件"));
}

void MainWindow::openGroupPointCloud(int groupNumber) {
    const auto path = groupPointCloudPaths_.value(groupNumber);
    if (!path.isEmpty()) showPointCloudPreview(path);
}

void MainWindow::showPointCloudPreview(const QString& filePath) {
    ui_->mainPages->setCurrentWidget(pointCloudPreview_);
    pointCloudPreview_->openPointCloud(filePath);
    appendLog(QStringLiteral("已打开点云预览：") + filePath);
}

void MainWindow::previewCompletedCloud(const QString& path, bool merged) {
    const bool publishable = !stopRequested_ && latestPublishStarted_ > 0 &&
        QFileInfo(path).lastModified().toMSecsSinceEpoch() >= latestPublishStarted_;
    if (!parameterAutoCleanupCheck_->isChecked()) {
        latestPublishCloud_ = publishable ? path : QString();
        updateMobilePublication();
        if (merged) meshPage_->setFusedPointCloud(path);
        measurementPage_->setLatestPointCloud(path);
        showPointCloudPreview(path);
        return;
    }
    // A single empty-platform scan represents one pose. Use geometric cleanup
    // on merged scans, which can contain the platform from several poses.
    const auto reference = merged ? QString() : parameterEmptyReferenceEdit_->text().trimmed();
    cleanupPending_ = true;
    appendLog(QStringLiteral("正在自动去背景与转台。"));
    cleanupWatcher_ = new QFutureWatcher<CleanupExport>(this);
    connect(cleanupWatcher_, &QFutureWatcher<CleanupExport>::finished, this, [this, path, merged, publishable] {
        const auto result = cleanupWatcher_->result();
        cleanupWatcher_->deleteLater();
        cleanupWatcher_ = nullptr;
        cleanupPending_ = false;
        const auto display = result.path.isEmpty() ? path : result.path;
        latestPublishCloud_ = publishable ? display : QString();
        updateMobilePublication();
        if (merged) meshPage_->setFusedPointCloud(display);
        measurementPage_->setLatestPointCloud(display);
        showPointCloudPreview(display);
        if (result.error.isEmpty()) {
            appendLog(QStringLiteral("自动清理完成，%1 点中保留 %2 点（空台 %3 点，底面及下方 %4 点已去除）。")
                .arg(result.inputPoints).arg(result.keptPoints).arg(result.referenceRemoved).arg(result.supportRemoved));
        } else {
            appendLog(QStringLiteral("自动清理未完成，已显示原始点云：") + result.error);
        }
        const bool partial = QFileInfo(path).fileName() == QStringLiteral("rotary_icp_partial.ply");
        ui_->taskProgressBar->setFormat(partial ? QStringLiteral("部分配准完成") : QStringLiteral("完成"));
        const QString completionMessage = partial ? QStringLiteral("部分配准完成，已保留成功组") :
            result.error.isEmpty() ? QString() : QStringLiteral("重建完成；自动清理未完成，已保留原始点云");
        hostProgress_.finish(QStringLiteral("completed"),completionMessage,partial || !result.error.isEmpty(),
            QDateTime::currentMSecsSinceEpoch(),!partial);
        updateMobileProgress();
        ui_->queueStatusLabel->setText(partial ? QStringLiteral("队列：空闲  |  部分配准完成") : QStringLiteral("队列：空闲  |  已完成"));
        updateTaskControls();
    });
    cleanupWatcher_->setFuture(QtConcurrent::run([path, reference] {
        CleanupExport output;
        try {
            const QFileInfo source(path);
            const QFileInfo emptyFile(reference);
            if (!reference.isEmpty() && source.canonicalFilePath() == emptyFile.canonicalFilePath())
                throw std::runtime_error("The input cloud and empty reference must be different files.");
            const auto empty = reference.isEmpty() ? PointCloudGroupData{} : loadPlyPointCloud(reference);
            const auto cleaned = cleanPointCloud(loadPlyPointCloud(path), empty, {});
            const QDir folder(source.absolutePath());
            const QString prefix = source.completeBaseName() + QStringLiteral("_cleaned");
            QString destination = folder.filePath(prefix + QStringLiteral(".ply"));
            for (int suffix = 2; QFileInfo::exists(destination) || QFileInfo(destination).isSymLink(); ++suffix)
                destination = folder.filePath(prefix + QStringLiteral("_%1.ply").arg(suffix));
            saveCleanedPointCloud(destination, cleaned.kept);
            output.path = destination;
            output.inputPoints = cleaned.inputPoints;
            output.keptPoints = cleaned.kept.points.size();
            output.referenceRemoved = cleaned.referenceRemoved;
            output.supportRemoved = cleaned.supportRemoved;
        } catch (const std::exception& error) {
            output.error = QString::fromUtf8(error.what());
        } catch (...) {
            output.error = QStringLiteral("点云清理失败");
        }
        return output;
    }));
}

void MainWindow::updateMobilePublication() {
    if (!mobileDialog_) return;
    mobileDialog_->setLatestResults(latestPublishCloud_, meshPage_->hasLatestPublication(), meshPage_->latestPublicationName(),
        [this] { return meshPage_->saveLatestForPublishing(); });
}

void MainWindow::updateMobileProgress() {
    if(!mobileDialog_) return;
    if(taskKind_!=TaskKind::None && hostProgress_.active())
        hostProgress_.updateCounts(ui_->taskProgressBar->value(),ui_->taskProgressBar->maximum(),currentProgressGroup_);
    mobileDialog_->setHostProgress(hostProgress_.snapshot());
}

void MainWindow::resetStageProgressTracking() {
    capturedDoneGroups_.clear();
    reconstructedDoneGroups_.clear();
    registeredDoneGroups_.clear();
    skippedStageGroups_.clear();
    captureTotal_ = reconstructTotal_ = registerTotal_ = 0;
    captureCurrentGroup_ = reconstructCurrentGroup_ = registerCurrentGroup_ = 0;
    captureStageDone_ = reconstructStageDone_ = registerStageDone_ = false;
}

int MainWindow::registeredEffectiveCount() const {
    QSet<int> combined = registeredDoneGroups_;
    combined.unite(skippedStageGroups_);
    return qMin(registerTotal_, int(combined.size()));
}

void MainWindow::refreshLivePointCloud(const QString& path) {
    pointCloudPreview_->refreshPointCloud(path);
}

void MainWindow::setCameraPreviewImage(const QImage& image) {
    cameraPreviewImage_ = image;
    updateCameraPreviewImage();
}

void MainWindow::updateCameraPreviewImage() {
    if (cameraPreviewImage_.isNull()) {
        ui_->cameraPreviewLabel->setPixmap(QPixmap());
        ui_->cameraPreviewLabel->setText(QStringLiteral("连接相机后显示实时画面"));
        return;
    }
    ui_->cameraPreviewLabel->setText(QString());
    ui_->cameraPreviewLabel->setPixmap(QPixmap::fromImage(cameraPreviewImage_).scaled(
        ui_->cameraPreviewLabel->size(), Qt::KeepAspectRatio, Qt::SmoothTransformation));
}

bool MainWindow::eventFilter(QObject* watched, QEvent* event) {
    if (watched == ui_->cameraPreviewViewport && event->type() == QEvent::Resize) {
        constexpr double kCameraAspect = 4096.0 / 3000.0;
        const QSize available = ui_->cameraPreviewViewport->size();
        int width = qMax(1, qMin(available.width(), qRound(available.height() * kCameraAspect)));
        int height = qMax(1, qRound(width / kCameraAspect));
        ui_->cameraPreviewLabel->setGeometry((available.width() - width) / 2,
            (available.height() - height) / 2, width, height);
        updateCameraPreviewImage();
    }
    return QMainWindow::eventFilter(watched, event);
}

void MainWindow::updateScanSchedule() {
    const int offset = ui_->armTiltOffsetSpin->value();
    ui_->scanScheduleLabel->setText(QStringLiteral(
        "共 24 组；摇臂 90° / %1° / %2°。")
        .arg(90 + offset).arg(90 - offset));
}

bool MainWindow::persistCurrentSettings(QString* error) {
#ifdef RECONSTRUCTION_GUI_TESTING
    QSettings settings(QSettings::IniFormat, QSettings::UserScope,
        QStringLiteral("3D Rotate Reconstruction"), QStringLiteral("Scanner GUI"));
#else
    QSettings settings(QStringLiteral("3D Rotate Reconstruction"), QStringLiteral("Scanner GUI"));
#endif
    for (auto* widget : ui_->centralwidget->findChildren<QWidget*>()) {
        if (const auto* property = settingProperty(widget))
            settings.setValue(QStringLiteral("controls/") + widget->objectName(), widget->property(property));
    }
    settings.setValue(QStringLiteral("windowGeometry"), saveGeometry());
    settings.sync();
    if (settings.status() == QSettings::NoError) return true;
    if (error) *error = QStringLiteral("QSettings 写入失败，状态码 %1。")
        .arg(static_cast<int>(settings.status())) + QStringLiteral("（%1）").arg(settings.fileName());
    return false;
}

void MainWindow::saveSettings() {
    QString error;
    appendLog(persistCurrentSettings(&error)
        ? QStringLiteral("界面设置已保存；不包含设备连接状态或重建结果。")
        : QStringLiteral("保存界面设置失败：") + error);
}

void MainWindow::loadSettings() {
    if (hardware_ && (cameraConnected_ || projectorConnected_ || stageConnected_ || cameraBusy_ || projectorBusy_)) {
        appendLog(QStringLiteral("请先断开设备再加载界面设置，避免界面参数与设备实际参数不一致。"));
        return;
    }
    loadingSettings_ = true;
#ifdef RECONSTRUCTION_GUI_TESTING
    QSettings settings(QSettings::IniFormat,QSettings::UserScope,
        QStringLiteral("3D Rotate Reconstruction"),QStringLiteral("Scanner GUI"));
#else
    QSettings settings(QStringLiteral("3D Rotate Reconstruction"), QStringLiteral("Scanner GUI"));
#endif
#ifdef Q_OS_WIN
    const auto migrationKey=QStringLiteral("t16WindowsSettingsVersion");
#else
    const auto migrationKey=QStringLiteral("t16LinuxSettingsVersion");
#endif
    const bool migrateT16=settings.value(migrationKey,0).toInt()<1;
    const QStringList migratedNames={QStringLiteral("cameraCalibrationEdit"),QStringLiteral("calibrationEdit"),
        QStringLiteral("parameterSingleExposureSpin"),QStringLiteral("parameterMultiExposureSpin"),
        QStringLiteral("parameterLedCurrentSpin"),QStringLiteral("parameterPointVoxelSpin"),
        QStringLiteral("parameterStatisticalFilterCheck"),QStringLiteral("parameterIcpVoxelSpin")};
    for (auto* widget : ui_->centralwidget->findChildren<QWidget*>()) {
        if (const auto* property = settingProperty(widget)) {
            const auto pathKey=QStringLiteral("controls/")+widget->objectName();
            const bool cameraPath=widget==ui_->cameraCalibrationEdit;
            const bool depthPath=widget==ui_->calibrationEdit;
            if((cameraPath || depthPath) && (migrateT16 || settings.value(pathKey).toString().trimmed().isEmpty())) {
                const auto relative=cameraPath ?
                    QStringLiteral("applications/PST16_CyclicGC/matlab/depth_results/calibration_measured_20261105/continuous_mapping/native_runtime.yml") :
                    QStringLiteral("applications/PST16_CyclicGC/matlab/depth_results/calibration_measured_20261105/depth_calibration_t16_cyclic.mat");
                widget->setProperty(property,projectRoot().filePath(relative));
                settings.setValue(pathKey,widget->property(property));
                continue;
            }
            if(migrateT16 && migratedNames.contains(widget->objectName())) {
                settings.setValue(QStringLiteral("controls/")+widget->objectName(),widget->property(property));
                continue;
            }
            const auto key = QStringLiteral("controls/") + widget->objectName();
            if (settings.contains(key)) widget->setProperty(property, settings.value(key));
        }
    }
    if (settings.contains(QStringLiteral("windowGeometry")))
        restoreGeometry(settings.value(QStringLiteral("windowGeometry")).toByteArray());
    loadingSettings_ = false;
    settings.setValue(migrationKey,1);
}
