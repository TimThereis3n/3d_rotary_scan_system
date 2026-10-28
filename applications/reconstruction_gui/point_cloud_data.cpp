#include "point_cloud_data.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QTemporaryDir>

#include <pcl/PCLPointCloud2.h>
#include <pcl/common/io.h>
#include <pcl/conversions.h>
#include <pcl/io/ply_io.h>
#include <pcl/point_types.h>

#include <cmath>
#include <cstring>
#include <limits>
#include <stdexcept>

namespace {
QVector<double> flatten(const QJsonValue& value) {
    QVector<double> result;
    if (!value.isArray()) return result;
    for (const auto& item : value.toArray()) {
        if (item.isArray()) {
            for (const auto& cell : item.toArray())
                result.push_back(cell.toDouble(std::numeric_limits<double>::quiet_NaN()));
        } else result.push_back(item.toDouble(std::numeric_limits<double>::quiet_NaN()));
    }
    return result;
}

void transformToGlobal(PointCloudGroupData& cloud, const QJsonObject& pose) {
    const auto r = flatten(pose.value(QStringLiteral("Rrow")));
    const auto t = flatten(pose.value(QStringLiteral("trow")));
    if (r.size() != 9 || t.size() != 3)
        throw std::runtime_error("scan_run.json: invalid global pose dimensions");
    for (double value : r) if (!std::isfinite(value)) throw std::runtime_error("Non-finite global rotation");
    for (double value : t) if (!std::isfinite(value)) throw std::runtime_error("Non-finite global translation");
    double determinant = r[0] * (r[4] * r[8] - r[5] * r[7]) -
        r[1] * (r[3] * r[8] - r[5] * r[6]) + r[2] * (r[3] * r[7] - r[4] * r[6]);
    if (std::abs(determinant - 1.0) > 1e-3) throw std::runtime_error("Invalid global rotation determinant");
    for (int a = 0; a < 3; ++a) for (int b = 0; b < 3; ++b) {
        double dot = 0.0;
        for (int k = 0; k < 3; ++k) dot += r[a * 3 + k] * r[b * 3 + k];
        if (std::abs(dot - (a == b ? 1.0 : 0.0)) > 1e-3)
            throw std::runtime_error("Non-orthonormal global rotation");
    }
    // Reconstruction reports use row vectors: Pglobal = Plocal * Rrow + trow.
    for (auto& point : cloud.points) {
        const double x = point.x(), y = point.y(), z = point.z();
        point = QVector3D(float(x * r[0] + y * r[3] + z * r[6] + t[0]),
                          float(x * r[1] + y * r[4] + z * r[7] + t[1]),
                          float(x * r[2] + y * r[5] + z * r[8] + t[2]));
        if (!std::isfinite(point.x()) || !std::isfinite(point.y()) || !std::isfinite(point.z()))
            throw std::runtime_error("Global point coordinates overflowed");
    }
}

QString resolveCloudPath(const QString& recorded, const QDir& resultDirectory) {
    if (recorded.isEmpty()) return {};
    if (QFileInfo(recorded).isFile()) return recorded;
    if (QFileInfo(resultDirectory.filePath(recorded)).isFile()) return resultDirectory.filePath(recorded);
    const auto parent = QFileInfo(recorded).dir().dirName();
    const auto moved = resultDirectory.filePath(parent + QLatin1Char('/') + QFileInfo(recorded).fileName());
    return QFileInfo(moved).isFile() ? moved : QString();
}
} // namespace

PointCloudGroupData loadPlyPointCloud(const QString& path) {
    if (!QFileInfo(path).isFile()) throw std::runtime_error("Point cloud file does not exist");
    // PCL's Windows narrow-path API cannot open every Unicode filename. Stage
    // only those files under a temporary ASCII name; never change the original.
    QString readablePath = path;
    QTemporaryDir temporary(QDir::tempPath() + QStringLiteral("/point_cloud_preview_XXXXXX"));
    if (QString::fromLocal8Bit(path.toLocal8Bit()) != path) {
        if (!temporary.isValid()) throw std::runtime_error("Cannot create temporary PLY directory");
        readablePath = temporary.filePath(QStringLiteral("preview.ply"));
        if (!QFile::copy(path, readablePath)) throw std::runtime_error("Cannot stage Unicode PLY filename");
    }
    pcl::PCLPointCloud2 blob;
    if (pcl::io::loadPLYFile(readablePath.toLocal8Bit().toStdString(), blob) < 0)
        throw std::runtime_error("PCL could not read the PLY file");
    for (const char* field : {"x", "y", "z"})
        if (pcl::getFieldIndex(blob, field) < 0) throw std::runtime_error("PLY is missing x/y/z fields");
    const quint64 count = quint64(blob.width) * quint64(blob.height);
    if (!count || count > quint64(std::numeric_limits<int>::max() / 32))
        throw std::runtime_error("Point cloud is empty or exceeds preview capacity");
    pcl::PointCloud<pcl::PointXYZ> xyz;
    pcl::fromPCLPointCloud2(blob, xyz);
    int rgbIndex = pcl::getFieldIndex(blob, "rgba");
    if (rgbIndex < 0) rgbIndex = pcl::getFieldIndex(blob, "rgb");
    PointCloudGroupData cloud;
    cloud.name = QFileInfo(path).completeBaseName();
    cloud.hasColor = rgbIndex >= 0;
    cloud.points.reserve(qsizetype(count));
    if (cloud.hasColor) cloud.colors.reserve(qsizetype(count));
    for (size_t i = 0; i < xyz.size(); ++i) {
        const auto& p = xyz[i];
        if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) continue;
        cloud.points.push_back(QVector3D(p.x, p.y, p.z));
        if (cloud.hasColor) {
            const auto& field = blob.fields[size_t(rgbIndex)];
            const size_t offset = (i / blob.width) * blob.row_step + (i % blob.width) * blob.point_step + field.offset;
            if (offset + 4 > blob.data.size()) throw std::runtime_error("Invalid PLY RGB data layout");
            quint32 rgb = 0;
            std::memcpy(&rgb, blob.data.data() + offset, sizeof(rgb));
            cloud.colors.push_back(qRgb(int((rgb >> 16) & 255), int((rgb >> 8) & 255), int(rgb & 255)));
        }
    }
    if (cloud.points.isEmpty()) throw std::runtime_error("Point cloud has no finite coordinates");
    return cloud;
}

PointCloudLoadResult loadPointCloudPreview(const QString& path) {
    PointCloudLoadResult result;
    auto merged = loadPlyPointCloud(path);
    const QFileInfo file(path);
    const bool isScan = file.fileName() == QStringLiteral("rotary_icp_merged.ply") ||
        file.fileName() == QStringLiteral("rotary_icp_partial.ply");
    const QDir directory(file.absolutePath());
    result.message = QStringLiteral("已加载点云");
    if (isScan) {
        merged.name = QStringLiteral("最终融合点云");
        QFile report(directory.filePath(QStringLiteral("scan_run.json")));
        if (report.open(QIODevice::ReadOnly)) {
            QJsonParseError error;
            const auto document = QJsonDocument::fromJson(report.readAll(), &error);
            if (error.error == QJsonParseError::NoError && document.isObject()) {
                const auto groups = document.object().value(QStringLiteral("groups")).toArray();
                int registered = 0, missing = 0;
                QStringList warnings;
                for (const auto& item : groups) {
                    const auto object = item.toObject();
                    if (object.value(QStringLiteral("status")).toString() != QStringLiteral("Registered")) continue;
                    ++registered;
                    QString pointPath = resolveCloudPath(object.value(QStringLiteral("fusionFile")).toString(), directory);
                    if (pointPath.isEmpty()) pointPath = resolveCloudPath(object.value(QStringLiteral("localFile")).toString(), directory);
                    bool coarse = false;
                    if (pointPath.isEmpty()) {
                        pointPath = resolveCloudPath(object.value(QStringLiteral("coarseFile")).toString(), directory);
                        coarse = !pointPath.isEmpty();
                    }
                    const auto pose = object.value(QStringLiteral("globalPose")).toObject();
                    if (pointPath.isEmpty() || (!coarse && pose.isEmpty())) { ++missing; continue; }
                    try {
                        auto group = loadPlyPointCloud(pointPath);
                        if (!coarse) transformToGlobal(group, pose);
                        group.name = object.value(QStringLiteral("name")).toString(QStringLiteral("group_%1").arg(object.value(QStringLiteral("id")).toInt()));
                        if (coarse) group.name += QStringLiteral("（粗配准）");
                        result.groups.push_back(std::move(group));
                    } catch (const std::exception& e) {
                        ++missing;
                        warnings.push_back(QString::fromUtf8(e.what()));
                    }
                }
                result.grouped = !result.groups.isEmpty();
                result.message = QStringLiteral("已载入 %1/%2 个已注册组；粗配准组已在公共参考坐标系，其余组应用精配准位姿").arg(result.groups.size()).arg(registered);
                if (missing) result.message += QStringLiteral("；%1 组缺少点云或位姿").arg(missing);
                if (!warnings.isEmpty()) result.message += QStringLiteral("；") + warnings.first();
            } else result.message = QStringLiteral("scan_run.json 无效，仅显示融合结果");
        } else result.message = QStringLiteral("未保存逐组点云或位姿，仅显示融合结果");
    }
    result.groups.prepend(std::move(merged));
    result.initiallyVisible = {result.groups.first().name};
    return result;
}
