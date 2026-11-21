#pragma once

#include "point_cloud_data.h"
#include <Eigen/Core>
#include <QJsonObject>

struct ManualLandmarkPair {
    QVector3D source, target; // Source local coordinates; target in the fixed base frame.
    bool hasSource = false, hasTarget = false;
};

struct ManualAlignmentFit {
    // Column convention, target = R * source + t. No scale or ICP correction.
    Eigen::Matrix4d sourceToBase = Eigen::Matrix4d::Identity();
    QVector<double> residuals;
    double rms = 0, maximum = 0;
};

struct ManualAlignmentCloud {
    QString path;
    QByteArray sha256;
    PointCloudGroupData data;
    Eigen::Matrix4d sourceToBase = Eigen::Matrix4d::Identity();
    bool aligned = false;
};

struct ManualAlignmentStep {
    int source = -1, reference = -1; // -1 reference: the accumulated aligned set.
    QVector<ManualLandmarkPair> pairs;
    ManualAlignmentFit fit;
};

struct ManualAlignmentSession {
    QVector<ManualAlignmentCloud> clouds;
    QVector<ManualAlignmentStep> steps;
    int alignedCount() const;
    void accept(int source, int reference, const QVector<ManualLandmarkPair>& pairs);
    int undo();
};

ManualAlignmentFit solveManualAlignment(const QVector<ManualLandmarkPair>& pairs);
ManualAlignmentCloud loadManualAlignmentCloud(const QString& path);
PointCloudGroupData transformedManualCloud(const ManualAlignmentCloud& cloud,
                                         const Eigen::Matrix4d& sourceToBase);
QJsonObject manualAlignmentProject(const ManualAlignmentSession& session, const QString& directory);
ManualAlignmentSession loadManualAlignmentProject(const QString& path);
void saveManualAlignmentProject(const ManualAlignmentSession& session, const QString& path);
QString exportManualAlignmentSession(const ManualAlignmentSession& session, const QString& parent, const QString& format = QStringLiteral("ply"));
