#pragma once

#include <QVector>
#include <QVector3D>
#include <QWidget>

class PointCloudPreviewDialog;
class QComboBox;
template <typename T> class QFutureWatcher;
class QLabel;
class QPushButton;
struct PointCloudSurfaceFit;

class MeasurementPage final : public QWidget {
public:
    explicit MeasurementPage(PointCloudPreviewDialog* preview);
    void setLatestPointCloud(const QString& path);
    void exportFitCsv(const QString& path) const;

private:
    void addPoint(const QVector3D& point);
    void clearPoints();
    void fitCloud();
    void saveEditedCloud();
    void chooseFitCsv();
    void updateResult();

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
