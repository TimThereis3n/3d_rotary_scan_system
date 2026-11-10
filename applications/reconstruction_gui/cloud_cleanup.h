#pragma once

#include "point_cloud_viewer.h"

struct CloudCleanupOptions {
    bool removeSupport = true;
    int bottomDirection = 3; // axis * 2 + (maximum side ? 1 : 0)
    double planeToleranceMM = 0.8;
    double referenceDistanceMM = 1.2;
    double componentCellMM = 2.0;
};

struct CloudCleanupResult {
    PointCloudGroupData kept;
    qsizetype inputPoints = 0;
    qsizetype referenceRemoved = 0;
    qsizetype supportRemoved = 0;
    qsizetype disconnectedRemoved = 0;
};

CloudCleanupResult cleanPointCloud(const PointCloudGroupData& cloud, const PointCloudGroupData& reference,
                                   const CloudCleanupOptions& options);
void saveCleanedPointCloud(const QString& path, const PointCloudGroupData& cloud);
void saveEditedPointCloud(const QString& path, const PointCloudGroupData& cloud);
