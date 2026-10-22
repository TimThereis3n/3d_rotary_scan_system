#pragma once

#include "point_cloud_viewer.h"

#include <QString>
#include <QVector>

struct PointCloudLoadResult {
    QVector<PointCloudGroupData> groups;
    QStringList initiallyVisible;
    bool grouped = false;
    QString message;
    QString error;
};

PointCloudGroupData loadPlyPointCloud(const QString& path);
PointCloudLoadResult loadPointCloudPreview(const QString& path);
