#include "measurement_page.h"
#include "cloud_cleanup.h"
#include "point_cloud_preview.h"
#include "point_cloud_viewer.h"

#include <Eigen/Cholesky>
#include <Eigen/Eigenvalues>
#include <Eigen/Geometry>
#include <QApplication>
#include <QClipboard>
#include <QComboBox>
#include <QCheckBox>
#include <QDateTime>
#include <QDialog>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QLabel>
#include <QHeaderView>
#include <QHBoxLayout>
#include <QPushButton>
#include <QSaveFile>
#include <QSignalBlocker>
#include <QStringList>
#include <QTimer>
#include <QTableWidget>
#include <QVBoxLayout>
#include <QtConcurrentRun>
#include <QtMath>
#include <cmath>
#include <exception>
#include <limits>
#include <stdexcept>
#include <algorithm>

namespace {
constexpr int kPlaneFit = 4;
constexpr int kSphereFit = 5;
constexpr int kDeletePoint = 6;
constexpr double kRankTolerance = 1e-12;

QString dimensions(double x, double y, double z) {
    return QStringLiteral("X %1   Y %2   Z %3 mm").arg(x, 0, 'f', 5).arg(y, 0, 'f', 5).arg(z, 0, 'f', 5);
}

QString fitCsvHeader() {
    return QStringLiteral("source_file,fit_type,scope,point_count,rmse_mm,min_residual_mm,max_residual_mm,"
        "center_x_mm,center_y_mm,center_z_mm,normal_x,normal_y,normal_z,plane_offset_mm,radius_mm,diameter_mm,"
        "color_limit_mm,residual_definition");
}

QStringList fitCsvValues(const PointCloudSurfaceFit& fit, const QString& source, const QString& scope) {
    const auto number = [](double value) { return QString::number(value, 'g', 17); };
    const auto& c = fit.center;
    const auto& n = fit.normal;
    const double offset = -(n[0]*c[0]+n[1]*c[1]+n[2]*c[2]);
    return {source, fit.sphere ? QStringLiteral("sphere") : QStringLiteral("plane"), scope,
        QString::number(fit.count), number(fit.rmse), number(fit.minimumResidual), number(fit.maximumResidual),
        number(c[0]), number(c[1]), number(c[2]),
        fit.sphere ? QString() : number(n[0]), fit.sphere ? QString() : number(n[1]),
        fit.sphere ? QString() : number(n[2]), fit.sphere ? QString() : number(offset),
        fit.sphere ? number(fit.radius) : QString(), fit.sphere ? number(2*fit.radius) : QString(),
        number(fit.colorLimit()), fit.sphere ? QStringLiteral("radial_outward_positive") : QStringLiteral("oriented_plane_normal")};
}

QString csvRow(QStringList values) {
    for (auto& value : values) {
        value.replace(QLatin1Char('"'), QStringLiteral("\"\""));
        value = QLatin1Char('"') + value + QLatin1Char('"');
    }
    return values.join(QLatin1Char(',')) + QStringLiteral("\r\n");
}

void writeCsv(const QString& path, const QString& text) {
    if (!path.endsWith(QStringLiteral(".csv"), Qt::CaseInsensitive))
        throw std::runtime_error("Choose a CSV filename");
    const QByteArray contents = QByteArray::fromHex("efbbbf") + text.toUtf8();
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(contents) != contents.size() || !file.commit())
        throw std::runtime_error(file.errorString().toStdString());
}

Eigen::Vector3d position(const QVector3D& point) {
    return {point.x(), point.y(), point.z()};
}

PointCloudSurfaceFit finishSurfaceFit(PointCloudSurfaceFit fit, const QVector<QVector<QVector3D>>& groups) {
    fit.minimumResidual = std::numeric_limits<double>::max();
    fit.maximumResidual = -fit.minimumResidual;
    double sum = 0.0;
    fit.planeBounds = {std::numeric_limits<double>::max(), -std::numeric_limits<double>::max(),
                      std::numeric_limits<double>::max(), -std::numeric_limits<double>::max()};
    for (const auto& group : groups) {
        for (const auto& point : group) {
            const double residual = fit.residual(point);
            if (!std::isfinite(residual)) return {};
            fit.minimumResidual = qMin(fit.minimumResidual, residual);
            fit.maximumResidual = qMax(fit.maximumResidual, residual);
            sum += residual*residual;
            if (!fit.sphere) {
                const Eigen::Vector3d delta = position(point)-Eigen::Vector3d(fit.center[0],fit.center[1],fit.center[2]);
                const double u = delta.dot(Eigen::Vector3d(fit.tangentU[0],fit.tangentU[1],fit.tangentU[2]));
                const double v = delta.dot(Eigen::Vector3d(fit.tangentV[0],fit.tangentV[1],fit.tangentV[2]));
                fit.planeBounds[0] = qMin(fit.planeBounds[0],u);
                fit.planeBounds[1] = qMax(fit.planeBounds[1],u);
                fit.planeBounds[2] = qMin(fit.planeBounds[2],v);
                fit.planeBounds[3] = qMax(fit.planeBounds[3],v);
            }
        }
    }
    fit.rmse = std::sqrt(sum / double(fit.count));
    return fit;
}

QString fitDescription(const PointCloudSurfaceFit& fit) {
    const auto& center = fit.center;
    const auto& normal = fit.normal;
    QString result = fit.sphere
        ? QStringLiteral("球面拟合（%1 点）\nRMSE：%2 mm\n直径：%3 mm\n半径：%4 mm\n球心：%5")
            .arg(fit.count).arg(fit.rmse, 0, 'f', 5).arg(2*fit.radius, 0, 'f', 5)
            .arg(fit.radius, 0, 'f', 5).arg(dimensions(center[0], center[1], center[2]))
        : QStringLiteral("平面拟合（%1 点）\nRMSE：%2 mm\n法向量：(%3, %4, %5)")
            .arg(fit.count).arg(fit.rmse, 0, 'f', 5).arg(normal[0], 0, 'f', 5)
            .arg(normal[1], 0, 'f', 5).arg(normal[2], 0, 'f', 5);
    return result + QStringLiteral("\n偏差：%1 ～ %2 mm").arg(fit.minimumResidual, 0, 'f', 5).arg(fit.maximumResidual, 0, 'f', 5);
}

PointCloudSurfaceFit fitSurface(const QVector<QVector<QVector3D>>& groups, bool sphere) {
    Eigen::Vector3d mean = Eigen::Vector3d::Zero();
    qsizetype count = 0;
    for (const auto& group : groups) {
        count += group.size();
        for (const auto& point : group) mean += position(point);
    }
    if (count < (sphere ? 4 : 3)) return {};
    mean /= double(count);

    Eigen::Matrix3d covariance = Eigen::Matrix3d::Zero();
    Eigen::Vector3d sphereMoment = Eigen::Vector3d::Zero();
    for (const auto& group : groups) {
        for (const auto& point : group) {
            const Eigen::Vector3d delta = position(point) - mean;
            covariance += delta * delta.transpose();
            if (sphere) sphereMoment += delta.squaredNorm() * delta;
        }
    }
    covariance /= double(count);
    const Eigen::SelfAdjointEigenSolver<Eigen::Matrix3d> axes(covariance);
    if (axes.info() != Eigen::Success) return {};
    const auto& variance = axes.eigenvalues();
    if (variance[sphere ? 0 : 1] <= kRankTolerance * variance[2]) return {};
    if (!sphere) {
        Eigen::Vector3d normal = axes.eigenvectors().col(0);
        Eigen::Index dominant = 0;
        normal.cwiseAbs().maxCoeff(&dominant);
        if (normal[dominant] < 0) normal = -normal;
        PointCloudSurfaceFit result;
        result.count = count;
        result.center = {mean.x(), mean.y(), mean.z()};
        result.normal = {normal.x(), normal.y(), normal.z()};
        const Eigen::Vector3d u = axes.eigenvectors().col(2);
        const Eigen::Vector3d v = normal.cross(u);
        result.tangentU = {u.x(),u.y(),u.z()};
        result.tangentV = {v.x(),v.y(),v.z()};
        return finishSurfaceFit(result, groups);
    }

    // Solve the centered algebraic fit, then minimize radial residuals in scaled coordinates.
    const double scale = std::sqrt(covariance.trace());
    Eigen::Vector4d model;
    model.head<3>() = covariance.ldlt().solve(sphereMoment / (2.0 * double(count) * scale));
    model[3] = std::sqrt(1.0 + model.head<3>().squaredNorm());
    const auto radialError = [&](const Eigen::Vector4d& candidate) {
        double sum = 0.0;
        for (const auto& group : groups) {
            for (const auto& point : group) {
                const double residual = ((position(point) - mean) / scale - candidate.head<3>()).norm()
                    - candidate[3];
                sum += residual * residual;
            }
        }
        return sum / double(count);
    };
    double error = radialError(model);
    bool converged = false;
    for (int iteration = 0; iteration < 25; ++iteration) {
        Eigen::Matrix4d hessian = Eigen::Matrix4d::Zero();
        Eigen::Vector4d gradient = Eigen::Vector4d::Zero();
        for (const auto& group : groups) {
            for (const auto& point : group) {
                const Eigen::Vector3d delta = model.head<3>() - (position(point) - mean) / scale;
                const double distance = delta.norm();
                Eigen::Vector4d jacobian;
                jacobian.head<3>() = delta;
                if (distance > 0.0) jacobian.head<3>() /= distance;
                jacobian[3] = -1.0;
                hessian += jacobian * jacobian.transpose();
                gradient += jacobian * (distance - model[3]);
            }
        }
        const auto solve = hessian.ldlt();
        if (solve.info() != Eigen::Success || solve.rcond() < kRankTolerance) return {};
        const Eigen::Vector4d step = solve.solve(-gradient);
        if (!step.allFinite()) return {};
        if (step.norm() <= 1e-9) {
            converged = true;
            break;
        }
        double fraction = 1.0;
        for (; fraction >= 1.0 / 128.0; fraction *= 0.5) {
            const Eigen::Vector4d candidate = model + fraction * step;
            if (candidate[3] <= 0.0) continue;
            const double candidateError = radialError(candidate);
            if (candidateError < error) {
                model = candidate;
                converged = error - candidateError <= 1e-14 * qMax(1.0, error);
                error = candidateError;
                break;
            }
        }
        if (converged) break;
        if (fraction < 1.0 / 128.0) return {};
    }
    if (!converged) return {};

    const Eigen::Vector3d center = mean + scale * model.head<3>();
    const double radius = scale * model[3];
    PointCloudSurfaceFit result;
    result.count = count;
    result.sphere = true;
    result.center = {center.x(), center.y(), center.z()};
    result.radius = radius;
    return finishSurfaceFit(result, groups);
}
}

MeasurementPage::MeasurementPage(PointCloudPreviewDialog* preview) : QWidget(preview), preview_(preview) {
    setObjectName(QStringLiteral("measurementPanel"));
    setFixedWidth(220);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(6, 0, 0, 0);
    layout->setSpacing(6);
    latest_ = new QPushButton(QStringLiteral("使用最新重建"), this);
    latest_->setObjectName(QStringLiteral("measurementLatestButton"));
    latest_->setEnabled(false);
    mode_ = new QComboBox(this);
    mode_->setObjectName(QStringLiteral("measurementModeCombo"));
    mode_->addItem(QStringLiteral("两点距离"), 2);
    mode_->addItem(QStringLiteral("三点夹角"), 3);
    mode_->addItem(QStringLiteral("点坐标"), 1);
    mode_->addItem(QStringLiteral("平面拟合"), kPlaneFit);
    mode_->addItem(QStringLiteral("球面拟合"), kSphereFit);
    mode_->addItem(QStringLiteral("删除点"), kDeletePoint);
    fitScope_ = new QComboBox(this);
    fitScope_->setObjectName(QStringLiteral("measurementFitScopeCombo"));
    fitScope_->addItem(QStringLiteral("拟合范围：当前显示点云"), false);
    fitScope_->addItem(QStringLiteral("拟合范围：框选区域"), true);
    selectRegion_ = new QPushButton(QStringLiteral("框选区域"), this);
    selectRegion_->setObjectName(QStringLiteral("measurementSelectRegionButton"));
    selectRegion_->setCheckable(true);
    selectRegion_->setChecked(true);
    clearRegion_ = new QPushButton(QStringLiteral("清空选区"), this);
    clearRegion_->setObjectName(QStringLiteral("measurementClearRegionButton"));
    deleteRegion_ = new QPushButton(QStringLiteral("删除选中点"), this);
    deleteRegion_->setObjectName(QStringLiteral("pointCloudDeleteRegionButton"));
    selectionInfo_ = new QLabel(this);
    selectionInfo_->setObjectName(QStringLiteral("measurementSelectionLabel"));
    selectionInfo_->setWordWrap(true);
    fit_ = new QPushButton(QStringLiteral("拟合当前点云"), this);
    fit_->setObjectName(QStringLiteral("measurementFitButton"));
    undo_ = new QPushButton(QStringLiteral("撤销选点"), this);
    undo_->setObjectName(QStringLiteral("measurementUndoButton"));
    clear_ = new QPushButton(QStringLiteral("清空选点"), this);
    copy_ = new QPushButton(QStringLiteral("复制结果"), this);
    copy_->setObjectName(QStringLiteral("measurementCopyButton"));
    saveEdited_ = new QPushButton(QStringLiteral("另存编辑后 PLY…"), this);
    saveEdited_->setObjectName(QStringLiteral("pointCloudSaveEditedButton"));
    export_ = new QPushButton(QStringLiteral("导出拟合 CSV…"), this);
    export_->setObjectName(QStringLiteral("measurementExportButton"));
    showGeometry_ = new QCheckBox(QStringLiteral("显示拟合几何体"), this);
    showGeometry_->setObjectName(QStringLiteral("measurementShowGeometryCheck"));
    showGeometry_->setChecked(true);
    recordsButton_ = new QPushButton(QStringLiteral("测量记录 (0)…"), this);
    recordsButton_->setObjectName(QStringLiteral("measurementRecordsButton"));
    recordsButton_->setAutoDefault(false);
    for (auto* button : {latest_, fit_, undo_, clear_, copy_, saveEdited_,
                         selectRegion_, clearRegion_, deleteRegion_, export_}) button->setAutoDefault(false);
    layout->addWidget(mode_);
    layout->addWidget(fitScope_);
    layout->addWidget(selectRegion_);
    layout->addWidget(clearRegion_);
    layout->addWidget(selectionInfo_);
    for (auto* button : {fit_, undo_, clear_, copy_, export_, deleteRegion_, saveEdited_, latest_}) layout->addWidget(button);
    layout->insertWidget(layout->indexOf(export_), showGeometry_);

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
    layout->insertWidget(layout->indexOf(export_)+1, recordsButton_);
    layout->addStretch(1);

    auto* viewer = preview_->viewer();
    connect(showGeometry_, &QCheckBox::toggled, viewer, &PointCloudViewer::setFitGeometryVisible);
    connect(recordsButton_, &QPushButton::clicked, this, &MeasurementPage::showRecords);
    connect(preview_, &PointCloudPreviewDialog::toolPanelToggled, this, [this](bool expanded) {
        expanded_ = expanded;
        updateResult();
        if (expanded) QTimer::singleShot(0, this, [this] {
            if (expanded_ && isVisible()) mode_->showPopup();
        });
    });
    connect(viewer, &PointCloudViewer::pointPicked, this, &MeasurementPage::addPoint);
    connect(viewer, &PointCloudViewer::visibleCloudChanged, this, &MeasurementPage::clearPoints);
    connect(viewer, &PointCloudViewer::selectionChanged, this, [this, viewer] {
        if (viewer->selectedPointCount() > 0) fitScope_->setCurrentIndex(1);
        clearPoints();
    });
    connect(mode_, &QComboBox::currentIndexChanged, this, &MeasurementPage::clearPoints);
    connect(fitScope_, &QComboBox::currentIndexChanged, this, &MeasurementPage::clearPoints);
    connect(selectRegion_, &QPushButton::toggled, this, [this](bool enabled) {
        if (enabled) fitScope_->setCurrentIndex(1);
        updateResult();
    });
    connect(clearRegion_, &QPushButton::clicked, viewer, &PointCloudViewer::clearRegionSelection);
    connect(deleteRegion_, &QPushButton::clicked, viewer, &PointCloudViewer::removeSelectedPoints);
    connect(clear_, &QPushButton::clicked, this, &MeasurementPage::clearPoints);
    connect(fit_, &QPushButton::clicked, this, &MeasurementPage::fitCloud);
    connect(saveEdited_, &QPushButton::clicked, this, &MeasurementPage::saveEditedCloud);
    connect(export_, &QPushButton::clicked, this, &MeasurementPage::chooseFitCsv);
    connect(undo_, &QPushButton::clicked, this, [this] {
        if (points_.isEmpty()) return;
        points_.removeLast();
        updateResult();
    });
    connect(copy_, &QPushButton::clicked, this, [this] {
        QString result = result_->text();
        if (!coordinates_->text().isEmpty()) result += QLatin1Char('\n') + coordinates_->text();
        QApplication::clipboard()->setText(result);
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
    ++cloudRevision_;
    points_.clear();
    result_->clear();
    copy_->setEnabled(false);
    preview_->viewer()->clearSurfaceFit();
    updateResult();
}

void MeasurementPage::fitCloud() {
    auto* watcher = new QFutureWatcher<PointCloudSurfaceFit>(this);
    fitWatcher_ = watcher;
    const auto revision = cloudRevision_;
    const bool sphere = mode_->currentData().toInt() == kSphereFit;
    const bool selected = fitScope_->currentData().toBool();
    connect(watcher, &QFutureWatcher<PointCloudSurfaceFit>::finished, this, [this, watcher, revision, sphere, selected] {
        const auto result = watcher->result();
        watcher->deleteLater();
        fitWatcher_ = nullptr;
        if (revision == cloudRevision_) {
            preview_->viewer()->setSurfaceFit(result, selected);
            result_->setText(result.count == 0
                ? (sphere ? QStringLiteral("无法稳定拟合球面，请使用覆盖较广的非共面球面点。")
                          : QStringLiteral("无法拟合平面，请使用非共线的平面点。"))
                : (selected ? QStringLiteral("拟合范围：框选区域\n") : QStringLiteral("拟合范围：当前显示点云\n")) + fitDescription(result));
            copy_->setEnabled(result.count > 0);
            if (result.count > 0) {
                records_.append({QStringLiteral("%1 %2").arg(sphere ? QStringLiteral("球面") : QStringLiteral("平面"))
                    .arg(++recordNumber_), preview_->pointCloudPath(), selected ? QStringLiteral("selected") : QStringLiteral("visible"),
                    QDateTime::currentDateTime().toString(Qt::ISODateWithMs), result});
                updateRecords();
            }
        }
        updateResult();
    });
    const auto groups = selected ? preview_->viewer()->selectedPointGroups() : preview_->viewer()->visiblePointGroups();
    result_->setText(selected ? QStringLiteral("正在拟合选区…") : QStringLiteral("正在拟合当前点云…"));
    preview_->viewer()->clearSurfaceFit();
    copy_->setEnabled(false);
    updateResult();
    watcher->setFuture(QtConcurrent::run([groups, sphere] { return fitSurface(groups, sphere); }));
}

void MeasurementPage::saveEditedCloud() {
    const auto cloud = preview_->viewer()->editedVisibleCloud();
    if (cloud.points.isEmpty()) return;
    auto path = QFileDialog::getSaveFileName(this, QStringLiteral("另存编辑后点云"),
        QStringLiteral("point_cloud_edited.ply"), QStringLiteral("PLY 点云 (*.ply)"),
        nullptr, QFileDialog::DontConfirmOverwrite);
    if (path.isEmpty()) return;
    if (!path.endsWith(QStringLiteral(".ply"), Qt::CaseInsensitive)) path += QStringLiteral(".ply");
    if (QFileInfo::exists(path)) {
        result_->setText(QStringLiteral("文件已存在，请选择新的文件名。"));
        return;
    }
    try {
        saveEditedPointCloud(path, cloud);
        result_->setText(QStringLiteral("已另存编辑后点云：%1").arg(QDir::toNativeSeparators(path)));
    } catch (const std::exception& error) {
        result_->setText(QStringLiteral("保存失败：%1").arg(QString::fromUtf8(error.what())));
    }
}

void MeasurementPage::exportFitCsv(const QString& path) const {
    const auto& fit = preview_->viewer()->surfaceFit();
    if (fit.count == 0) throw std::runtime_error("No current fit to export");
    writeCsv(path, fitCsvHeader() + QStringLiteral("\r\n") + csvRow(fitCsvValues(fit,preview_->pointCloudPath(),
        fitScope_->currentData().toBool() ? QStringLiteral("selected") : QStringLiteral("visible"))));
}

void MeasurementPage::exportRecordsCsv(const QString& path, const QVector<int>& rows) const {
    if (records_.isEmpty()) throw std::runtime_error("No measurement records to export");
    QVector<int> indices = rows;
    if (indices.isEmpty()) for (int i = 0; i < records_.size(); ++i) indices.append(i);
    QString contents = QStringLiteral("record_name,measured_at,") + fitCsvHeader() + QStringLiteral("\r\n");
    for (int index : indices) {
        if (index < 0 || index >= records_.size()) throw std::runtime_error("Invalid measurement record");
        const auto& record = records_[index];
        contents += csvRow(QStringList{record.name,record.time} + fitCsvValues(record.fit,record.source,record.scope));
    }
    writeCsv(path, contents);
}

void MeasurementPage::showRecords() {
    if (!recordsDialog_) {
        recordsDialog_ = new QDialog(this);
        recordsDialog_->setObjectName(QStringLiteral("measurementRecordsDialog"));
        recordsDialog_->setWindowTitle(QStringLiteral("测量记录与对比"));
        recordsDialog_->resize(1100,520);
        auto* layout = new QVBoxLayout(recordsDialog_);
        auto* help = new QLabel(QStringLiteral("本次会话的拟合记录；双击名称可重命名，Ctrl / Shift 多选对比。关闭程序前可导出 CSV 保存。\n"
            "记录保留拟合时的数值，切换记录不改变当前点云或选区。"), recordsDialog_);
        help->setWordWrap(true);
        layout->addWidget(help);
        recordsTable_ = new QTableWidget(recordsDialog_);
        recordsTable_->setObjectName(QStringLiteral("measurementRecordsTable"));
        recordsTable_->setColumnCount(10);
        recordsTable_->setHorizontalHeaderLabels({QStringLiteral("名称"),QStringLiteral("类型"),QStringLiteral("点数"),
            QStringLiteral("RMSE / mm"),QStringLiteral("直径 / mm"),QStringLiteral("最小偏差 / mm"),
            QStringLiteral("最大偏差 / mm"),QStringLiteral("范围"),QStringLiteral("源文件"),QStringLiteral("时间")});
        recordsTable_->setSelectionBehavior(QAbstractItemView::SelectRows);
        recordsTable_->setSelectionMode(QAbstractItemView::ExtendedSelection);
        recordsTable_->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
        layout->addWidget(recordsTable_,1);
        comparison_ = new QLabel(recordsDialog_);
        comparison_->setObjectName(QStringLiteral("measurementComparisonLabel"));
        comparison_->setWordWrap(true);
        comparison_->setTextFormat(Qt::PlainText);
        comparison_->setTextInteractionFlags(Qt::TextSelectableByMouse);
        layout->addWidget(comparison_);
        auto* buttons = new QHBoxLayout;
        auto* all = new QPushButton(QStringLiteral("导出全部 CSV…"),recordsDialog_);
        auto* selected = new QPushButton(QStringLiteral("导出选中 CSV…"),recordsDialog_);
        auto* remove = new QPushButton(QStringLiteral("移除选中记录"),recordsDialog_);
        remove->setObjectName(QStringLiteral("measurementRemoveRecordsButton"));
        selected->setObjectName(QStringLiteral("measurementExportSelectedRecordsButton"));
        for (auto* button : {all,selected,remove}) { button->setAutoDefault(false); buttons->addWidget(button); }
        layout->addLayout(buttons);
        connect(all,&QPushButton::clicked,this,[this] { chooseRecordsCsv(false); });
        connect(selected,&QPushButton::clicked,this,[this] { chooseRecordsCsv(true); });
        connect(remove,&QPushButton::clicked,this,[this] {
            auto rows = recordsTable_->selectionModel()->selectedRows();
            std::sort(rows.begin(),rows.end(),[](const QModelIndex& a,const QModelIndex& b) { return a.row()>b.row(); });
            for (const auto& row : rows) records_.removeAt(row.row());
            updateRecords();
        });
        connect(recordsTable_,&QTableWidget::itemChanged,this,[this](QTableWidgetItem* item) {
            if (item->column() != 0) return;
            auto& name = records_[item->row()].name;
            const auto text = item->text().trimmed();
            if (text.isEmpty()) { const QSignalBlocker blocker(recordsTable_); item->setText(name); }
            else name = text;
            updateComparison();
        });
        connect(recordsTable_,&QTableWidget::itemSelectionChanged,this,&MeasurementPage::updateComparison);
    }
    updateRecords();
    recordsDialog_->show();
    recordsDialog_->raise();
    recordsDialog_->activateWindow();
}

void MeasurementPage::updateRecords() {
    recordsButton_->setText(QStringLiteral("测量记录 (%1)…").arg(records_.size()));
    if (!recordsTable_) return;
    const QSignalBlocker blocker(recordsTable_);
    recordsTable_->setRowCount(0);
    for (const auto& record : records_) {
        const auto& fit = record.fit;
        const QStringList cells{record.name,fit.sphere ? QStringLiteral("球面") : QStringLiteral("平面"),
            QString::number(fit.count),QString::number(fit.rmse,'f',5),fit.sphere ? QString::number(2*fit.radius,'f',5) : QString(),
            QString::number(fit.minimumResidual,'f',5),QString::number(fit.maximumResidual,'f',5),
            record.scope == QStringLiteral("selected") ? QStringLiteral("选区") : QStringLiteral("显示点云"),
            QFileInfo(record.source).fileName(),record.time};
        const int row = recordsTable_->rowCount();
        recordsTable_->insertRow(row);
        for (int column = 0; column < cells.size(); ++column) {
            auto* item = new QTableWidgetItem(cells[column]);
            if (column != 0) item->setFlags(item->flags() & ~Qt::ItemIsEditable);
            item->setToolTip(column == 8 ? record.source : cells[column]);
            recordsTable_->setItem(row,column,item);
        }
    }
    updateComparison();
}

void MeasurementPage::updateComparison() {
    const auto rows = recordsTable_->selectionModel()->selectedRows();
    recordsDialog_->findChild<QPushButton*>(QStringLiteral("measurementExportSelectedRecordsButton"))->setEnabled(!rows.isEmpty());
    recordsDialog_->findChild<QPushButton*>(QStringLiteral("measurementRemoveRecordsButton"))->setEnabled(!rows.isEmpty());
    if (rows.isEmpty()) { comparison_->setText(QStringLiteral("请选择记录查看模型参数，或多选比较 RMSE 与球直径。")); return; }
    if (rows.size() == 1) {
        const auto& record = records_[rows[0].row()];
        comparison_->setText(record.name + QLatin1Char('\n') + fitDescription(record.fit));
        return;
    }
    double minimum = std::numeric_limits<double>::max(),maximum = -minimum;
    double minimumDiameter = minimum,maximumDiameter = -minimum;
    int spheres = 0;
    for (const auto& row : rows) {
        const auto& fit = records_[row.row()].fit;
        minimum = qMin(minimum,fit.rmse); maximum = qMax(maximum,fit.rmse);
        if (fit.sphere) { ++spheres; minimumDiameter = qMin(minimumDiameter,2*fit.radius); maximumDiameter = qMax(maximumDiameter,2*fit.radius); }
    }
    QString text = QStringLiteral("选中 %1 条记录 · RMSE 范围 %2 ～ %3 mm，差值 %4 mm")
        .arg(rows.size()).arg(minimum,0,'f',5).arg(maximum,0,'f',5).arg(maximum-minimum,0,'f',5);
    if (spheres >= 2) text += QStringLiteral("\n其中 %1 个球面：直径 %2 ～ %3 mm，差值 %4 mm")
        .arg(spheres).arg(minimumDiameter,0,'f',5).arg(maximumDiameter,0,'f',5).arg(maximumDiameter-minimumDiameter,0,'f',5);
    comparison_->setText(text);
}

void MeasurementPage::chooseRecordsCsv(bool selectedOnly) {
    QVector<int> rows;
    if (selectedOnly) {
        for (const auto& row : recordsTable_->selectionModel()->selectedRows()) rows.append(row.row());
        if (rows.isEmpty()) return;
        std::sort(rows.begin(),rows.end());
    }
    if (records_.isEmpty()) return;
    QFileDialog dialog(recordsDialog_,QStringLiteral("导出测量记录"));
    dialog.setAcceptMode(QFileDialog::AcceptSave);
    dialog.setNameFilter(QStringLiteral("CSV 表格 (*.csv)"));
    dialog.setDefaultSuffix(QStringLiteral("csv"));
    dialog.selectFile(QStringLiteral("measurement_records.csv"));
    if (dialog.exec() != QDialog::Accepted) return;
    try {
        exportRecordsCsv(dialog.selectedFiles().constFirst(),rows);
        comparison_->setText(QStringLiteral("已导出 %1 条测量记录。").arg(selectedOnly ? rows.size() : records_.size()));
    } catch (const std::exception& error) {
        comparison_->setText(QStringLiteral("导出失败：%1").arg(QString::fromUtf8(error.what())));
    }
}

void MeasurementPage::chooseFitCsv() {
    QFileDialog dialog(this, QStringLiteral("导出拟合结果"));
    dialog.setAcceptMode(QFileDialog::AcceptSave);
    dialog.setNameFilter(QStringLiteral("CSV 表格 (*.csv)"));
    dialog.setDefaultSuffix(QStringLiteral("csv"));
    dialog.selectFile(QStringLiteral("fit_result.csv"));
    if (dialog.exec() != QDialog::Accepted) return;
    const auto path = dialog.selectedFiles().constFirst();
    try {
        exportFitCsv(path);
        result_->setText(fitDescription(preview_->viewer()->surfaceFit()) + QStringLiteral("\nCSV 已导出：%1").arg(QFileInfo(path).fileName()));
    } catch (const std::exception& error) {
        result_->setText(QStringLiteral("CSV 导出失败：%1").arg(QString::fromUtf8(error.what())));
    }
}

void MeasurementPage::updateResult() {
    auto* viewer = preview_->viewer();
    const auto count = viewer->visiblePointCount();
    if (count) {
        const Eigen::Vector3d size = position(viewer->maximum()) - position(viewer->minimum());
        bounds_->setText(QStringLiteral("轴向尺寸（%1 点）\n%2").arg(count).arg(dimensions(size.x(), size.y(), size.z())));
    } else {
        bounds_->setText(QStringLiteral("轴向尺寸：打开点云后显示"));
    }

    const int required = mode_->currentData().toInt();
    const bool fitting = required == kPlaneFit || required == kSphereFit;
    const bool deleting = required == kDeletePoint;
    const bool measuring = !fitting && !deleting;
    const bool selectedScope = fitScope_->currentData().toBool();
    const auto selectedCount = viewer->selectedPointCount();
    const auto fitCount = selectedScope ? selectedCount : count;
    const bool edited = viewer->canUndoPointRemoval();
    const int minimumFitPoints = required == kSphereFit ? 4 : 3;
    fitScope_->setVisible(fitting);
    selectRegion_->setVisible(!measuring);
    selectRegion_->setEnabled(count > 0 && viewer->triangleCount() == 0);
    clearRegion_->setVisible(!measuring);
    clearRegion_->setEnabled(selectedCount > 0);
    selectionInfo_->setVisible(!measuring);
    selectionInfo_->setText(QStringLiteral("已选 %1 点\n左键框选，Ctrl + 左键取消框内选择，Del 删除选区。包含前后表面。").arg(selectedCount));
    deleteRegion_->setVisible(deleting);
    deleteRegion_->setEnabled(selectedCount > 0 && viewer->hasSingleVisibleGroup());
    undo_->setVisible(measuring);
    clear_->setVisible(measuring);
    copy_->setVisible(!deleting);
    saveEdited_->setVisible(deleting || edited);
    saveEdited_->setEnabled(edited && count > 0);
    fit_->setVisible(fitting);
    export_->setVisible(fitting);
    export_->setEnabled(viewer->surfaceFit().count > 0);
    showGeometry_->setVisible(fitting);
    showGeometry_->setEnabled(viewer->surfaceFit().count > 0);
    fit_->setText(selectedScope ? QStringLiteral("拟合选区") : QStringLiteral("拟合当前点云"));
    fit_->setEnabled(fitting && fitCount >= minimumFitPoints && !fitWatcher_);
    viewer->setRegionSelectionEnabled(expanded_ && !measuring && selectRegion_->isChecked());
    viewer->setPointRemovalEnabled(expanded_ && deleting && viewer->hasSingleVisibleGroup());
    viewer->setPickingEnabled(expanded_ && (measuring || (deleting && viewer->hasSingleVisibleGroup())));
    if (!measuring) {
        if (result_->text().isEmpty()) {
            if (deleting) {
                result_->setText(viewer->hasSingleVisibleGroup()
                    ? QStringLiteral("选点后按 Del 删除。关闭“框选区域”后，左键选择单点。")
                    : QStringLiteral("请打开 PLY 或切换到单个点云组后删点。"));
            } else {
                result_->setText(fitCount >= minimumFitPoints
                    ? (selectedScope ? QStringLiteral("拟合当前选中的全部点。") : QStringLiteral("拟合当前显示点云组中的全部点。"))
                    : QStringLiteral("请载入或框选点云，拟合至少需要 %1 个点。").arg(minimumFitPoints));
            }
        }
        coordinates_->clear();
        coordinates_->hide();
        viewer->setLandmarks({}, {});
        return;
    }
    const bool complete = points_.size() == required;
    if (complete && required == 2) {
        const Eigen::Vector3d delta = position(points_[1]) - position(points_[0]);
        result_->setText(QStringLiteral("距离：%1 mm    坐标差：%2")
            .arg(delta.norm(), 0, 'f', 5).arg(dimensions(delta.x(), delta.y(), delta.z())));
    } else if (complete && required == 3) {
        const Eigen::Vector3d ba = position(points_[0]) - position(points_[1]);
        const Eigen::Vector3d bc = position(points_[2]) - position(points_[1]);
        const double angle = qRadiansToDegrees(std::atan2(ba.cross(bc).norm(), ba.dot(bc)));
        result_->setText(QStringLiteral("夹角 ∠123：%1°").arg(angle, 0, 'f', 5));
    } else if (complete) {
        result_->setText(QStringLiteral("点坐标"));
    } else {
        result_->setText(QStringLiteral("左键选点（%1/%2）%3").arg(points_.size()).arg(required)
            .arg(required == 3 ? QStringLiteral("，第 2 点为角顶点") : QString()));
    }

    QStringList coordinates;
    for (qsizetype i = 0; i < points_.size(); ++i) {
        const auto& p = points_[i];
        coordinates.append(QStringLiteral("%1 · %2").arg(i+1).arg(dimensions(p.x(), p.y(), p.z())));
    }
    coordinates_->setText(coordinates.join(QLatin1Char('\n')));
    coordinates_->setVisible(!points_.isEmpty());
    viewer->setLandmarks(points_, {}, true);
    undo_->setEnabled(!points_.isEmpty());
    clear_->setEnabled(!points_.isEmpty());
    copy_->setEnabled(complete);
}
