#pragma once

#include <QVector>
#include <QVector3D>
#include <QWidget>
#include "point_cloud_viewer.h"

class PointCloudPreviewDialog;
class QComboBox;
class QCheckBox;
class QDialog;
class QTableWidget;
template <typename T> class QFutureWatcher;
class QLabel;
class QPushButton;
struct PointCloudSurfaceFit;

class MeasurementPage final : public QWidget {
public:
    explicit MeasurementPage(PointCloudPreviewDialog* preview);
    void setLatestPointCloud(const QString& path);
    void exportFitCsv(const QString& path) const;
    void exportRecordsCsv(const QString& path, const QVector<int>& rows = {}) const;

private:
    void addPoint(const QVector3D& point);
    void clearPoints();
    void fitCloud();
    void saveEditedCloud();
    void chooseFitCsv();
    void updateResult();
    void showRecords();
    void updateRecords();
    void updateComparison();
    void chooseRecordsCsv(bool selectedOnly);

    struct FitRecord {
        QString name, source, scope, time;
        PointCloudSurfaceFit fit;
    };
    QVector<FitRecord> records_;
    quint64 recordNumber_ = 0;
    QDialog* recordsDialog_ = nullptr;
    QTableWidget* recordsTable_ = nullptr;
    QLabel* comparison_ = nullptr;
    QPushButton* recordsButton_ = nullptr;
    QCheckBox* showGeometry_ = nullptr;

    PointCloudPreviewDialog* preview_ = nullptr;
    QComboBox* mode_ = nullptr;
    QComboBox* fitScope_ = nullptr;
    QLabel* bounds_ = nullptr;
    QLabel* result_ = nullptr;
    QLabel* coordinates_ = nullptr;
    QPushButton* latest_ = nullptr;
    QPushButton* undo_ = nullptr;
    QPushButton* clear_ = nullptr;
    QPushButton* copy_ = nullptr;
    QPushButton* fit_ = nullptr;
    QPushButton* saveEdited_ = nullptr;
    QPushButton* selectRegion_ = nullptr;
    QPushButton* clearRegion_ = nullptr;
    QPushButton* deleteRegion_ = nullptr;
    QPushButton* export_ = nullptr;
    QLabel* selectionInfo_ = nullptr;
    bool expanded_ = false;
    QFutureWatcher<PointCloudSurfaceFit>* fitWatcher_ = nullptr;
    quint64 cloudRevision_ = 0;
    QString latestPath_;
    QVector<QVector3D> points_;
};
