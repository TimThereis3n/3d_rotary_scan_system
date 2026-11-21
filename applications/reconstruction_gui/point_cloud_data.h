#pragma once

#include "point_cloud_viewer.h"
#include "point_cloud_formats.h"

#include <QString>
#include <QVector>

class QFileDevice;

struct PointCloudLoadResult {
    QVector<PointCloudGroupData> groups;
    QStringList initiallyVisible;
    bool grouped = false;
    QString message;
    QString error;
};

PointCloudGroupData loadPlyPointCloud(const QString& path);
PointCloudGroupData loadPointCloud(const QString& path);
void writePointCloudData(QFileDevice& file, const PointCloudGroupData& cloud, const QString& format);
void savePointCloud(const QString& path, const PointCloudGroupData& cloud);
void savePointCloudNewFile(const QString& path, const PointCloudGroupData& cloud);
PointCloudLoadResult loadPointCloudPreview(const QString& path);
