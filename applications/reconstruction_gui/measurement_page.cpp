#include "measurement_page.h"
#include "point_cloud_preview.h"
#include "point_cloud_viewer.h"

#include <Eigen/Geometry>
#include <QApplication>
#include <QClipboard>
#include <QComboBox>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QStringList>
#include <QVBoxLayout>
#include <QtMath>
#include <cmath>

namespace {
QString dimensions(double x, double y, double z) {
    return QStringLiteral("X %1   Y %2   Z %3 mm").arg(x, 0, 'f', 3).arg(y, 0, 'f', 3).arg(z, 0, 'f', 3);
}

Eigen::Vector3d position(const QVector3D& point) {
    return {point.x(), point.y(), point.z()};
}
}

MeasurementPage::MeasurementPage(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("measurementPage"));
    auto* layout = new QVBoxLayout(this);
    auto* tools = new QHBoxLayout;
    latest_ = new QPushButton(QStringLiteral("使用最新重建"), this);
    latest_->setObjectName(QStringLiteral("measurementLatestButton"));
    latest_->setEnabled(false);
    mode_ = new QComboBox(this);
    mode_->setObjectName(QStringLiteral("measurementModeCombo"));
    mode_->addItem(QStringLiteral("两点距离"), 2);
    mode_->addItem(QStringLiteral("三点夹角"), 3);
    mode_->addItem(QStringLiteral("点坐标"), 1);
    undo_ = new QPushButton(QStringLiteral("撤销选点"), this);
    undo_->setObjectName(QStringLiteral("measurementUndoButton"));
    clear_ = new QPushButton(QStringLiteral("清空选点"), this);
    copy_ = new QPushButton(QStringLiteral("复制结果"), this);
    copy_->setObjectName(QStringLiteral("measurementCopyButton"));
    tools->addWidget(latest_);
    tools->addWidget(mode_);
    tools->addWidget(undo_);
    tools->addWidget(clear_);
    tools->addWidget(copy_);
    tools->addStretch();
    layout->addLayout(tools);

    bounds_ = new QLabel(this);
    bounds_->setObjectName(QStringLiteral("measurementBoundsLabel"));
    result_ = new QLabel(this);
    result_->setObjectName(QStringLiteral("measurementResultLabel"));
    coordinates_ = new QLabel(this);
    coordinates_->setObjectName(QStringLiteral("measurementCoordinatesLabel"));
    for (auto* label : {bounds_, result_, coordinates_}) {
        label->setTextInteractionFlags(Qt::TextSelectableByMouse);
        label->setWordWrap(true);
        layout->addWidget(label);
    }

    preview_ = new PointCloudPreviewDialog(this, true);
    preview_->setObjectName(QStringLiteral("measurementPreview"));
    layout->addWidget(preview_, 1);
    auto* viewer = preview_->viewer();
    viewer->setPickingEnabled(true);
    connect(viewer, &PointCloudViewer::pointPicked, this, &MeasurementPage::addPoint);
    connect(viewer, &PointCloudViewer::visibleCloudChanged, this, &MeasurementPage::clearPoints);
    connect(mode_, &QComboBox::currentIndexChanged, this, &MeasurementPage::clearPoints);
    connect(clear_, &QPushButton::clicked, this, &MeasurementPage::clearPoints);
    connect(undo_, &QPushButton::clicked, this, [this] {
        if (points_.isEmpty()) return;
        points_.removeLast();
        updateResult();
    });
    connect(copy_, &QPushButton::clicked, this, [this] {
        QApplication::clipboard()->setText(result_->text() + QLatin1Char('\n') + coordinates_->text());
    });
    connect(latest_, &QPushButton::clicked, this, [this] {
        if (!latestPath_.isEmpty()) preview_->openPointCloud(latestPath_);
    });
    updateResult();
}

void MeasurementPage::setLatestPointCloud(const QString& path) {
    latestPath_ = path;
    latest_->setEnabled(!path.isEmpty());
    latest_->setToolTip(QFileInfo(path).fileName());
}

void MeasurementPage::addPoint(const QVector3D& point) {
    if (points_.size() == mode_->currentData().toInt()) points_.clear();
    if (points_.isEmpty() || points_.last() != point) points_.append(point);
    updateResult();
}

void MeasurementPage::clearPoints() {
    points_.clear();
    updateResult();
}

void MeasurementPage::updateResult() {
    auto* viewer = preview_->viewer();
    const auto count = viewer->visiblePointCount();
    if (count) {
        const Eigen::Vector3d size = position(viewer->maximum()) - position(viewer->minimum());
        bounds_->setText(QStringLiteral("轴向尺寸（%1 点）：%2").arg(count).arg(dimensions(size.x(), size.y(), size.z())));
    } else {
        bounds_->setText(QStringLiteral("轴向尺寸：打开点云后显示"));
    }

    const int required = mode_->currentData().toInt();
    const bool complete = points_.size() == required;
    if (complete && required == 2) {
        const Eigen::Vector3d delta = position(points_[1]) - position(points_[0]);
        result_->setText(QStringLiteral("距离：%1 mm    坐标差：%2")
            .arg(delta.norm(), 0, 'f', 3).arg(dimensions(delta.x(), delta.y(), delta.z())));
    } else if (complete && required == 3) {
        const Eigen::Vector3d ba = position(points_[0]) - position(points_[1]);
        const Eigen::Vector3d bc = position(points_[2]) - position(points_[1]);
        const double angle = qRadiansToDegrees(std::atan2(ba.cross(bc).norm(), ba.dot(bc)));
        result_->setText(QStringLiteral("夹角 ∠123：%1°").arg(angle, 0, 'f', 3));
    } else if (complete) {
        result_->setText(QStringLiteral("点坐标"));
    } else {
        result_->setText(QStringLiteral("按住 Shift 并左键选点（%1/%2）%3").arg(points_.size()).arg(required)
            .arg(required == 3 ? QStringLiteral("，第 2 点为角顶点") : QString()));
    }

    QStringList coordinates;
    for (qsizetype i = 0; i < points_.size(); ++i) {
        const auto& p = points_[i];
        coordinates.append(QStringLiteral("%1 · %2").arg(i+1).arg(dimensions(p.x(), p.y(), p.z())));
    }
    coordinates_->setText(coordinates.join(QStringLiteral("    |    ")));
    viewer->setLandmarks(points_, {}, true);
    undo_->setEnabled(!points_.isEmpty());
    clear_->setEnabled(!points_.isEmpty());
    copy_->setEnabled(complete);
}
