#include "point_cloud_preview.h"
#include "point_cloud_data.h"
#include "point_cloud_viewer.h"
#include "ui_point_cloud_preview.h"

#include <QCheckBox>
#include <QComboBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QHBoxLayout>
#include <QLineEdit>
#include <QPushButton>
#include <QPixmap>
#include <QScrollArea>
#include <QShortcut>
#include <QSlider>
#include <QStyle>
#include <QStandardItemModel>
#include <QToolButton>
#include <QtConcurrent/QtConcurrentRun>

#include <exception>
#include <stdexcept>
#include <QSignalBlocker>
#include <utility>

PointCloudPreviewDialog::PointCloudPreviewDialog(QWidget* parent, bool embedded)
    : QDialog(parent), embedded_(embedded), ui_(new Ui::PointCloudPreviewDialog) {
    ui_->setupUi(this);
    ui_->viewerHelpLabel->setWordWrap(true);
    ui_->bottomLayout->setStretch(0, 1);
    ui_->filePathEdit->setReadOnly(false);
    ui_->colorModeCombo->addItem(QStringLiteral("拟合偏差"));
    auto* colorItems = qobject_cast<QStandardItemModel*>(ui_->colorModeCombo->model());
    colorItems->item(3)->setEnabled(false);
    for (auto* button : findChildren<QPushButton*>()) button->setAutoDefault(false);
    if (embedded_) {
        setWindowFlags(Qt::Widget);
        ui_->closeButton->hide();
    }

    ui_->viewerLayout->removeWidget(ui_->viewerPlaceholder);
    delete ui_->viewerPlaceholder;
    ui_->viewerPlaceholder = nullptr;
    viewer_ = new PointCloudViewer(ui_->viewerFrame);
    viewer_->setObjectName(QStringLiteral("pointCloudViewer"));
    ui_->viewerLayout->addWidget(viewer_, 1);
    groupCombo_ = new QComboBox(this);
    groupCombo_->setObjectName(QStringLiteral("pointCloudGroupCombo"));
    groupCombo_->hide();
    ui_->rootLayout->insertWidget(1, groupCombo_);
    loadWatcher_ = new QFutureWatcher<PointCloudLoadResult>(this);
    exportWatcher_=new QFutureWatcher<QString>(this);
    connect(ui_->exportPointCloudButton,&QPushButton::clicked,this,&PointCloudPreviewDialog::exportPointCloud);
    connect(exportWatcher_,&QFutureWatcher<QString>::finished,this,[this] {
        loadMessage_=exportWatcher_->result(); updateControlSummary();
    });
    connect(groupCombo_, &QComboBox::currentIndexChanged, this, [this] {
        QSet<int> visible;
        const int group = groupCombo_->currentData().toInt();
        if (group < 0) {
            // Index zero is the merged cloud; do not overlay it a second time.
            for (int i = 1; i < groupCombo_->count() - 1; ++i) visible.insert(i);
        } else visible.insert(group);
        viewer_->setVisibleGroups(visible);
        viewer_->resetView();
        updateControlSummary();
    });
    connect(viewer_, &PointCloudViewer::viewChanged, this, &PointCloudPreviewDialog::updateControlSummary);
    connect(viewer_, &PointCloudViewer::surfaceFitChanged, this, [this, colorItems] {
        const bool valid = viewer_->surfaceFit().count > 0;
        const QSignalBlocker blocker(ui_->colorModeCombo);
        colorItems->item(3)->setEnabled(valid);
        if (valid && viewer_->colorMode() == 4) ui_->colorModeCombo->setCurrentIndex(3);
        else if (ui_->colorModeCombo->currentIndex() == 3) ui_->colorModeCombo->setCurrentIndex(0);
        updateControlSummary();
    });

    connect(loadWatcher_, &QFutureWatcher<PointCloudLoadResult>::finished,
            this, &PointCloudPreviewDialog::finishPointCloudLoad);
    connect(ui_->openFileButton, &QPushButton::clicked, this, &PointCloudPreviewDialog::choosePointCloud);
    connect(ui_->filePathEdit, &QLineEdit::returnPressed, this, [this] {
        openPointCloud(ui_->filePathEdit->text().trimmed());
    });
    connect(ui_->closeButton, &QPushButton::clicked, this, &QDialog::close);
    connect(ui_->resetViewButton, &QPushButton::clicked, this, [this] {
        ui_->showAxesCheck->setChecked(true);
        ui_->colorModeCombo->setCurrentIndex(0);
        ui_->pointSizeSlider->setValue(2);
        applyViewerControls();
        viewer_->resetView();
        updateControlSummary();
    });
    connect(ui_->showAxesCheck, &QCheckBox::toggled, this, [this] {
        applyViewerControls();
        updateControlSummary();
    });
    connect(ui_->colorModeCombo, &QComboBox::currentIndexChanged, this, [this] {
        applyViewerControls();
        updateControlSummary();
    });
    connect(ui_->pointSizeSlider, &QSlider::valueChanged, this, [this] {
        applyViewerControls();
        updateControlSummary();
    });
    connect(ui_->saveScreenshotButton, &QPushButton::clicked, this, &PointCloudPreviewDialog::saveScreenshot);
    applyViewerControls();
    updateControlSummary();
}

PointCloudPreviewDialog::~PointCloudPreviewDialog() {
    delete ui_;
}

void PointCloudPreviewDialog::setToolPanel(QWidget* panel) {
    auto* undo = new QShortcut(QKeySequence::Undo, this);
    undo->setContext(Qt::WidgetWithChildrenShortcut);
    undo->setEnabled(viewer_->canUndoPointRemoval());
    connect(undo, &QShortcut::activated, viewer_, &PointCloudViewer::undoPointRemoval);
    connect(viewer_, &PointCloudViewer::visibleCloudChanged, undo, [this, undo] {
        undo->setEnabled(viewer_->canUndoPointRemoval());
    });
    auto* toggle = new QToolButton(this);
    toggle->setObjectName(QStringLiteral("pointCloudToolsToggle"));
    toggle->setText(QStringLiteral("测量 / 编辑"));
    toggle->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    toggle->setArrowType(Qt::RightArrow);
    toggle->setCheckable(true);
    ui_->fileLayout->addWidget(toggle);
    const int viewerIndex = ui_->rootLayout->indexOf(ui_->viewerFrame);
    delete ui_->rootLayout->takeAt(viewerIndex);
    auto* viewerRow = new QHBoxLayout;
    auto* toolsScroll = new QScrollArea(this);
    toolsScroll->setObjectName(QStringLiteral("pointCloudToolsScroll"));
    toolsScroll->setWidget(panel);
    toolsScroll->setWidgetResizable(true);
    toolsScroll->setFrameShape(QFrame::NoFrame);
    toolsScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    toolsScroll->setFixedWidth(panel->width() + style()->pixelMetric(QStyle::PM_ScrollBarExtent));
    viewerRow->addWidget(ui_->viewerFrame, 1);
    viewerRow->addWidget(toolsScroll);
    ui_->rootLayout->insertLayout(viewerIndex, viewerRow, 1);
    ui_->viewerFrame->setMinimumHeight(320);
    panel->hide();
    toolsScroll->hide();
    connect(toggle, &QToolButton::toggled, this, [this, toggle, panel, toolsScroll](bool expanded) {
        toggle->setArrowType(expanded ? Qt::DownArrow : Qt::RightArrow);
        toolsScroll->setVisible(expanded);
        panel->setVisible(expanded);
        ui_->rootLayout->activate();
        emit toolPanelToggled(expanded);
    });
}

void PointCloudPreviewDialog::reject() {
    // Escape closes a standalone preview, but must not hide a tab page.
    if (!embedded_) QDialog::reject();
}

void PointCloudPreviewDialog::openPointCloud(const QString& path) {
    if (path.trimmed().isEmpty()) {
        choosePointCloud();
        return;
    }
    ui_->filePathEdit->setText(path);
    updateFileInfo(path);
    if (!embedded_) {
        show();
        raise();
        activateWindow();
    }
}

void PointCloudPreviewDialog::refreshPointCloud(const QString& path) {
    if (path.trimmed().isEmpty()) return;
    openPointCloud(path);
}

void PointCloudPreviewDialog::choosePointCloud() {
    const auto path = QFileDialog::getOpenFileName(this, QStringLiteral("打开点云文件"),
        ui_->filePathEdit->text(), pointCloudOpenFilter());
    if (!path.isEmpty()) openPointCloud(path);
}

void PointCloudPreviewDialog::updateFileInfo(const QString& path) {
    if (!loadingPath_.isEmpty()) {
        queuedPath_ = path;
        ui_->fileInfoLabel->setText(QStringLiteral("当前点云加载完成后将打开：%1").arg(QFileInfo(path).fileName()));
        return;
    }
    const QFileInfo info(path);
    loadedPath_.clear();
    groupCombo_->hide();
    if (!info.isFile()) {
        ui_->openFileButton->setEnabled(true);
        viewer_->setGroups({});
        loadMessage_ = QStringLiteral("无法加载点云文件");
        ui_->fileInfoLabel->setText(QStringLiteral("文件不存在：%1").arg(path));
        updateControlSummary();
        return;
    }
    loadingPath_ = path;
    queuedPath_.clear();
    ui_->openFileButton->setEnabled(false);
    ui_->fileInfoLabel->setText(QStringLiteral("正在加载点云：%1").arg(info.fileName()));
    loadMessage_ = QStringLiteral("正在加载点云文件");
    viewer_->setGroups({});
    updateControlSummary();
    loadWatcher_->setFuture(QtConcurrent::run([path] {
        PointCloudLoadResult result;
        try { result = loadPointCloudPreview(path); }
        catch (const std::exception& error) { result.error = QString::fromUtf8(error.what()); }
        catch (...) { result.error = QStringLiteral("Unknown point cloud loading error"); }
        return result;
    }));
}

void PointCloudPreviewDialog::finishPointCloudLoad() {
    const auto path = loadingPath_;
    loadingPath_.clear();
    if (!queuedPath_.isEmpty()) {
        const auto nextPath = queuedPath_;
        queuedPath_.clear();
        updateFileInfo(nextPath);
        return;
    }

    ui_->openFileButton->setEnabled(true);
    const QFileInfo info(path);
    try {
        auto result = loadWatcher_->result();
        if (!result.error.isEmpty()) throw std::runtime_error(result.error.toUtf8().constData());
        {
            const QSignalBlocker blocker(groupCombo_);
            groupCombo_->clear();
            for (qsizetype i = 0; i < result.groups.size(); ++i)
                groupCombo_->addItem(QStringLiteral("显示：") + result.groups[i].name, int(i));
            if (result.grouped) groupCombo_->addItem(QStringLiteral("显示：全部已注册组"), -1);
            groupCombo_->setCurrentIndex(0);
        }
        groupCombo_->setVisible(result.grouped);
        viewer_->setGroups(std::move(result.groups));
        loadedPath_ = info.absoluteFilePath();
        loadMessage_ = result.message;
        ui_->fileInfoLabel->setText(QStringLiteral("文件：%1    有效点数：%2    大小：%3 KB")
            .arg(info.fileName()).arg(viewer_->visiblePointCount())
            .arg(info.size() / 1024.0, 0, 'f', 1));
    } catch (const std::exception& error) {
        viewer_->setGroups({});
        loadMessage_ = QStringLiteral("点云加载失败");
        ui_->fileInfoLabel->setText(QStringLiteral("点云加载失败：%1")
            .arg(QString::fromUtf8(error.what())));
    }
    applyViewerControls();
    updateControlSummary();
}

void PointCloudPreviewDialog::applyViewerControls() {
    if (!viewer_) return;
    const int comboIndex = ui_->colorModeCombo->currentIndex();
    const int colorMode = comboIndex == 0 ? 0 : comboIndex == 1 ? 2 : comboIndex == 2 ? 3 : 4;
    viewer_->setAxesVisible(ui_->showAxesCheck->isChecked());
    viewer_->setColorMode(colorMode);
    viewer_->setPointSize(ui_->pointSizeSlider->value());
}

void PointCloudPreviewDialog::updateControlSummary() {
    const auto mode = ui_->colorModeCombo->currentText();
    const auto axes = ui_->showAxesCheck->isChecked() ? QStringLiteral("坐标轴开") : QStringLiteral("坐标轴关");
    const auto points = viewer_ ? viewer_->visiblePointCount() : 0;
    ui_->saveScreenshotButton->setEnabled(points > 0 && viewer_->renderingReady());
    ui_->exportPointCloudButton->setEnabled(points>0 && !loadWatcher_->isRunning() && !exportWatcher_->isRunning());
    const auto renderError = viewer_->renderingError();
    if (!renderError.isEmpty()) {
        ui_->viewerHelpLabel->setText(QStringLiteral("OpenGL 初始化失败：%1").arg(renderError));
        return;
    }
    ui_->viewerHelpLabel->setText(QStringLiteral(
        "%1  |  点数：%2  |  %3  |  着色：%4  |  点大小：%5\n左键：选择区域 | Ctrl + 左键：取消选择 | Del：删除选区 | %6")
        .arg(loadMessage_).arg(points).arg(axes).arg(mode)
        .arg(ui_->pointSizeSlider->value()).arg(PointCloudViewer::navigationHelp()));
}

void PointCloudPreviewDialog::exportPointCloud() {
    if(exportWatcher_->isRunning()) return;
    QString selected;
    auto path=QFileDialog::getSaveFileName(this,QStringLiteral("导出当前可见点云"),QStringLiteral("point_cloud_export"),pointCloudSaveFilter(),&selected,QFileDialog::DontConfirmOverwrite);
    if(path.isEmpty()) return;
    path=pointCloudExportPath(path,selected);
    if(QFileInfo::exists(path)) { loadMessage_=QStringLiteral("文件已存在，请选择新的文件名。"); updateControlSummary(); return; }
    const auto cloud=viewer_->visibleCloud();
    loadMessage_=QStringLiteral("正在导出点云…");
    exportWatcher_->setFuture(QtConcurrent::run([path,cloud] {
        try { savePointCloudNewFile(path,cloud); return QStringLiteral("已导出点云：")+path; }
        catch(const std::exception& error) { return QStringLiteral("点云导出失败：")+QString::fromUtf8(error.what()); }
    }));
    updateControlSummary();
}

void PointCloudPreviewDialog::saveScreenshot() {
    const auto path = QFileDialog::getSaveFileName(this, QStringLiteral("保存点云视图截图"),
        QStringLiteral("point_cloud_preview.png"), QStringLiteral("PNG 图像 (*.png);;JPEG 图像 (*.jpg *.jpeg)"));
    if (path.isEmpty()) return;
    const auto image = viewer_->grab();
    if (image.isNull() || !image.save(path)) {
        ui_->fileInfoLabel->setText(QStringLiteral("截图保存失败：%1").arg(path));
    } else {
        ui_->fileInfoLabel->setText(QStringLiteral("点云视图截图已保存：%1").arg(path));
    }
}
