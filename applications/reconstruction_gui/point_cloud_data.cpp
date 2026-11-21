#include "point_cloud_data.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QTemporaryDir>
#include <QSaveFile>
#include <QTemporaryFile>
#include <QTextStream>
#include <QLocale>
#include <QtEndian>

#include <pcl/PCLPointCloud2.h>
#include <pcl/common/io.h>
#include <pcl/conversions.h>
#include <pcl/io/ply_io.h>
#include <pcl/io/pcd_io.h>
#include <pcl/point_types.h>

#include <cmath>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <algorithm>

namespace {
double coordinate(const pcl::PCLPointCloud2& blob, const pcl::PCLPointField& field, size_t record) {
    const auto offset=record+field.offset;
    const auto read16=[&] { if(offset+2>blob.data.size()) throw std::runtime_error("Invalid coordinate layout"); return blob.is_bigendian ? qFromBigEndian<quint16>(blob.data.data()+offset) : qFromLittleEndian<quint16>(blob.data.data()+offset); };
    const auto read32=[&] { if(offset+4>blob.data.size()) throw std::runtime_error("Invalid coordinate layout"); return blob.is_bigendian ? qFromBigEndian<quint32>(blob.data.data()+offset) : qFromLittleEndian<quint32>(blob.data.data()+offset); };
    if(offset>=blob.data.size() || field.count<1) throw std::runtime_error("Invalid coordinate layout");
    switch(field.datatype) {
    case pcl::PCLPointField::INT8: return qint8(blob.data[offset]);
    case pcl::PCLPointField::UINT8: return blob.data[offset];
    case pcl::PCLPointField::INT16: return qint16(read16());
    case pcl::PCLPointField::UINT16: return read16();
    case pcl::PCLPointField::INT32: return qint32(read32());
    case pcl::PCLPointField::UINT32: return read32();
    case pcl::PCLPointField::FLOAT32: { const auto bits=read32(); float value; std::memcpy(&value,&bits,4); return value; }
    case pcl::PCLPointField::FLOAT64: {
        if(offset+8>blob.data.size()) throw std::runtime_error("Invalid coordinate layout");
        const auto bits=blob.is_bigendian ? qFromBigEndian<quint64>(blob.data.data()+offset) : qFromLittleEndian<quint64>(blob.data.data()+offset);
        double value; std::memcpy(&value,&bits,8); return value;
    }
    default: throw std::runtime_error("Unsupported coordinate data type");
    }
}
PointCloudGroupData loadTextPointCloud(const QString& path) {
    QFile file(path);
    if(!file.open(QIODevice::ReadOnly)) throw std::runtime_error(file.errorString().toStdString());
    PointCloudGroupData cloud; cloud.name=QFileInfo(path).completeBaseName();
    QTextStream text(&file); text.setLocale(QLocale::c());
    qint64 lineNumber=0; int columns=0;
    const auto fail=[&](const char* reason) {
        throw std::runtime_error(QStringLiteral("Line %1: %2; expected X Y Z or X Y Z R G B (RGB 0..255)").arg(lineNumber).arg(QString::fromLatin1(reason)).toStdString());
    };
    while(!text.atEnd()) {
        auto line=text.readLine(16384).trimmed(); ++lineNumber;
        if(line.isEmpty() || line.startsWith(QLatin1Char('#')) || line.startsWith(QStringLiteral("//")) || line.startsWith(QLatin1Char(';'))) continue;
        line.replace(QLatin1Char(','),QLatin1Char(' ')); line.replace(QLatin1Char(';'),QLatin1Char(' '));
        const auto cells=line.simplified().split(QLatin1Char(' '));
        if(cloud.points.isEmpty() && (line.simplified().compare(QStringLiteral("x y z"),Qt::CaseInsensitive)==0 ||
            line.simplified().compare(QStringLiteral("x y z r g b"),Qt::CaseInsensitive)==0)) continue;
        if(cells.size()!=3 && cells.size()!=6) fail("Invalid column count");
        if(!columns) { columns=int(cells.size()); cloud.hasColor=columns==6; }
        if(cells.size()!=columns) fail("Inconsistent column count");
        QVector3D point;
        for(int i=0;i<3;++i) {
            bool ok=false; const double value=QLocale::c().toDouble(cells[i],&ok);
            if(!ok || !std::isfinite(value) || std::abs(value)>std::numeric_limits<float>::max()) fail("Invalid coordinate");
            point[i]=float(value);
        }
        if(cloud.points.size()>=std::numeric_limits<int>::max()/32) fail("Point cloud exceeds preview capacity");
        cloud.points.push_back(point);
        if(cloud.hasColor) {
            int rgb[3];
            for(int i=0;i<3;++i) {
                bool ok=false; const double value=QLocale::c().toDouble(cells[i+3],&ok);
                if(!ok || !std::isfinite(value) || value<0 || value>255 || value!=std::floor(value)) fail("Invalid RGB channel");
                rgb[i]=int(value);
            }
            cloud.colors.push_back(qRgb(rgb[0],rgb[1],rgb[2]));
        }
    }
    if(text.status()!=QTextStream::Ok || cloud.points.isEmpty()) throw std::runtime_error("Empty or unreadable text point cloud");
    return cloud;
}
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

PointCloudGroupData loadPointCloud(const QString& path) {
    if (!QFileInfo(path).isFile()) throw std::runtime_error("Point cloud file does not exist");
    const auto format=QFileInfo(path).suffix().toLower();
    if(!pointCloudFormats().contains(format)) throw std::runtime_error("Unsupported point cloud format (PLY/ASC/XYZ/PCD/TXT)");
    if(format!=QStringLiteral("ply") && format!=QStringLiteral("pcd")) return loadTextPointCloud(path);
    // PCL's Windows narrow-path API cannot open every Unicode filename. Stage
    // only those files under a temporary ASCII name; never change the original.
    QString readablePath = path;
    QTemporaryDir temporary(QDir::tempPath() + QStringLiteral("/point_cloud_preview_XXXXXX"));
    if (QString::fromLocal8Bit(path.toLocal8Bit()) != path) {
        if (!temporary.isValid()) throw std::runtime_error("Cannot create temporary point cloud directory");
        readablePath = temporary.filePath(QStringLiteral("preview.")+format);
        if (!QFile::copy(path, readablePath)) throw std::runtime_error("Cannot stage Unicode point cloud filename");
    }
    pcl::PCLPointCloud2 blob;
    const auto nativePath=readablePath.toLocal8Bit().toStdString();
    if ((format==QStringLiteral("pcd") ? pcl::io::loadPCDFile(nativePath,blob) : pcl::io::loadPLYFile(nativePath,blob)) < 0)
        throw std::runtime_error("PCL could not read the point cloud file");
    for (const char* field : {"x", "y", "z"})
        if (pcl::getFieldIndex(blob, field) < 0) throw std::runtime_error("Point cloud is missing x/y/z fields");
    const quint64 count = quint64(blob.width) * quint64(blob.height);
    if (!count || count > quint64(std::numeric_limits<int>::max() / 32))
        throw std::runtime_error("Point cloud is empty or exceeds preview capacity");
    const auto& xField=blob.fields[size_t(pcl::getFieldIndex(blob,"x"))];
    const auto& yField=blob.fields[size_t(pcl::getFieldIndex(blob,"y"))];
    const auto& zField=blob.fields[size_t(pcl::getFieldIndex(blob,"z"))];
    int rgbIndex = pcl::getFieldIndex(blob, "rgba");
    if (rgbIndex < 0) rgbIndex = pcl::getFieldIndex(blob, "rgb");
    PointCloudGroupData cloud;
    cloud.name = QFileInfo(path).completeBaseName();
    cloud.hasColor = rgbIndex >= 0;
    cloud.points.reserve(qsizetype(count));
    if (cloud.hasColor) cloud.colors.reserve(qsizetype(count));
    for (size_t i = 0; i < size_t(count); ++i) {
        const size_t record=(i/blob.width)*blob.row_step+(i%blob.width)*blob.point_step;
        const QVector3D p(float(coordinate(blob,xField,record)),float(coordinate(blob,yField,record)),float(coordinate(blob,zField,record)));
        if (!std::isfinite(p.x()) || !std::isfinite(p.y()) || !std::isfinite(p.z())) continue;
        cloud.points.push_back(p);
        if (cloud.hasColor) {
            const auto& field = blob.fields[size_t(rgbIndex)];
            const size_t offset = (i / blob.width) * blob.row_step + (i % blob.width) * blob.point_step + field.offset;
            if (offset + 4 > blob.data.size()) throw std::runtime_error("Invalid point cloud RGB data layout");
            const quint32 rgb=blob.is_bigendian ? qFromBigEndian<quint32>(blob.data.data()+offset) : qFromLittleEndian<quint32>(blob.data.data()+offset);
            cloud.colors.push_back(qRgb(int((rgb >> 16) & 255), int((rgb >> 8) & 255), int(rgb & 255)));
        }
    }
    if (cloud.points.isEmpty()) throw std::runtime_error("Point cloud has no finite coordinates");
    return cloud;
}

PointCloudGroupData loadPlyPointCloud(const QString& path) {
    return loadPointCloud(path); // Keep the existing entry point for callers outside the GUI.
}

void writePointCloudData(QFileDevice& file, const PointCloudGroupData& cloud, const QString& format) {
    if(!pointCloudFormats().contains(format)) throw std::runtime_error("Unsupported point cloud output format");
    if(cloud.points.isEmpty() || (cloud.hasColor && cloud.colors.size()!=cloud.points.size())) throw std::runtime_error("Empty or invalid point cloud");
    for(const auto& p:cloud.points) if(!std::isfinite(p.x()) || !std::isfinite(p.y()) || !std::isfinite(p.z())) throw std::runtime_error("Non-finite output coordinate");
    const auto write=[&](const QByteArray& data) { if(file.write(data)!=data.size()) throw std::runtime_error(file.errorString().toStdString()); };
    if(format!=QStringLiteral("ply") && format!=QStringLiteral("pcd")) {
        QTextStream text(&file); text.setLocale(QLocale::c()); text.setRealNumberPrecision(std::numeric_limits<float>::max_digits10);
        text<<"# X Y Z"<<(cloud.hasColor ? " R G B" : "")<<"; units millimetres\n";
        for(qsizetype i=0;i<cloud.points.size();++i) {
            const auto& p=cloud.points[i]; text<<p.x()<<' '<<p.y()<<' '<<p.z();
            if(cloud.hasColor) { const auto rgb=cloud.colors[i]; text<<' '<<qRed(rgb)<<' '<<qGreen(rgb)<<' '<<qBlue(rgb); }
            text<<'\n';
        }
        text.flush(); if(text.status()!=QTextStream::Ok) throw std::runtime_error("Text point cloud write failed");
        return;
    }
    const bool pcd=format==QStringLiteral("pcd");
    QByteArray header;
    if(pcd) {
        header="# .PCD v0.7 - Point Cloud Data file format\nVERSION 0.7\nFIELDS x y z";
        if(cloud.hasColor) header+=" rgb";
        header+="\nSIZE 4 4 4"; if(cloud.hasColor) header+=" 4";
        header+="\nTYPE F F F"; if(cloud.hasColor) header+=" U";
        header+="\nCOUNT 1 1 1"; if(cloud.hasColor) header+=" 1";
        header+="\nWIDTH "+QByteArray::number(cloud.points.size())+"\nHEIGHT 1\nVIEWPOINT 0 0 0 1 0 0 0\nPOINTS "+QByteArray::number(cloud.points.size())+"\nDATA binary\n";
    } else {
        header="ply\nformat binary_little_endian 1.0\ncomment units millimetres\nelement vertex "+QByteArray::number(cloud.points.size())+"\nproperty float x\nproperty float y\nproperty float z\n";
        if(cloud.hasColor) header+="property uchar red\nproperty uchar green\nproperty uchar blue\n";
        header+="end_header\n";
    }
    write(header);
    const qsizetype stride=cloud.hasColor ? (pcd ? 16 : 15) : 12;
    QByteArray data;
    for(qsizetype first=0;first<cloud.points.size();first+=8192) {
        const qsizetype count=std::min<qsizetype>(8192,cloud.points.size()-first); data.resize(count*stride);
        char* bytes=data.data();
        for(qsizetype i=0;i<count;++i,bytes+=stride) {
            const auto& p=cloud.points[first+i];
            for(int axis=0;axis<3;++axis) { const float value=p[axis]; quint32 bits; std::memcpy(&bits,&value,4); qToLittleEndian(bits,bytes+4*axis); }
            if(cloud.hasColor) {
                const auto rgb=cloud.colors[first+i];
                if(pcd) qToLittleEndian(quint32(rgb)&0xffffffu,bytes+12);
                else { bytes[12]=char(qRed(rgb)); bytes[13]=char(qGreen(rgb)); bytes[14]=char(qBlue(rgb)); }
            }
        }
        write(data);
    }
}

void savePointCloud(const QString& path, const PointCloudGroupData& cloud) {
    QSaveFile file(path);
    if(!file.open(QIODevice::WriteOnly)) throw std::runtime_error(file.errorString().toStdString());
    writePointCloudData(file,cloud,QFileInfo(path).suffix().toLower());
    if(!file.commit()) throw std::runtime_error(file.errorString().toStdString());
}

void savePointCloudNewFile(const QString& path, const PointCloudGroupData& cloud) {
    QTemporaryFile file(QFileInfo(path).absolutePath()+QStringLiteral("/.point-cloud-XXXXXX"));
    if(!file.open()) throw std::runtime_error(file.errorString().toStdString());
    writePointCloudData(file,cloud,QFileInfo(path).suffix().toLower());
    if(!file.flush() || !file.rename(path)) throw std::runtime_error(file.errorString().toStdString());
    file.setAutoRemove(false);
}

PointCloudLoadResult loadPointCloudPreview(const QString& path) {
    PointCloudLoadResult result;
    auto merged = loadPointCloud(path);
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
                        auto group = loadPointCloud(pointPath);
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
