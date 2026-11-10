#pragma once

#include <QVector>
#include <QVector3D>
#include <QWidget>

class PointCloudPreviewDialog;
class QComboBox;
class QLabel;
class QPushButton;

class MeasurementPage final : public QWidget {
public:
    explicit MeasurementPage(QWidget* parent = nullptr);
    void setLatestPointCloud(const QString& path);

private:
    void addPoint(const QVector3D& point);
    void clearPoints();
    void updateResult();

    PointCloudPreviewDialog* preview_ = nullptr;
    QComboBox* mode_ = nullptr;
    QLabel* bounds_ = nullptr;
    QLabel* result_ = nullptr;
    QLabel* coordinates_ = nullptr;
    QPushButton* latest_ = nullptr;
    QPushButton* undo_ = nullptr;
    QPushButton* clear_ = nullptr;
    QPushButton* copy_ = nullptr;
    QString latestPath_;
    QVector<QVector3D> points_;
};
