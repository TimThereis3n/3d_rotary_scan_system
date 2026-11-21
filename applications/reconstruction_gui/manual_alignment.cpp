#include "manual_alignment.h"

#include <Eigen/SVD>
#include <Eigen/LU>
#include <QCryptographicHash>
#include <QDataStream>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSaveFile>
#include <QUuid>
#include <cmath>
#include <stdexcept>

namespace {
[[noreturn]] void fail(const QString& message) { throw std::runtime_error(message.toUtf8().constData()); }
Eigen::Vector3d vector(const QVector3D& p) { return {p.x(), p.y(), p.z()}; }
bool finite(const QVector3D& p) { return std::isfinite(p.x()) && std::isfinite(p.y()) && std::isfinite(p.z()); }
QJsonArray jsonPoint(const QVector3D& p) { return {p.x(), p.y(), p.z()}; }
QVector3D readPoint(const QJsonValue& value) {
    const auto a = value.toArray();
    if (a.size()!=3) fail(QStringLiteral("工程中的特征点格式无效"));
    for (const auto& v : a) if (!v.isDouble() || !std::isfinite(v.toDouble())) fail(QStringLiteral("工程中存在无效坐标"));
    QVector3D p(float(a[0].toDouble()), float(a[1].toDouble()), float(a[2].toDouble()));
    if (!finite(p)) fail(QStringLiteral("特征点坐标超出范围"));
    return p;
}
void writeJson(const QJsonObject& object, const QString& path) {
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) fail(file.errorString());
    const auto bytes = QJsonDocument(object).toJson(QJsonDocument::Indented);
    if (file.write(bytes)!=bytes.size() || !file.commit()) fail(file.errorString());
}
void ensureOutput(const ManualAlignmentSession& session, const QString& path) {
    const auto canonical = QFileInfo(path).canonicalFilePath();
    for (const auto& cloud : session.clouds)
        if (!canonical.isEmpty() && canonical.compare(cloud.path, Qt::CaseInsensitive)==0)
            fail(QStringLiteral("不能覆盖输入点云"));
}
void writePly(const QVector<PointCloudGroupData>& clouds, const QString& path) {
    qint64 count = 0; bool color = false;
    for (const auto& cloud : clouds) { count += cloud.points.size(); color |= cloud.hasColor; }
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) fail(file.errorString());
    QByteArray header = "ply\nformat binary_little_endian 1.0\ncomment manual rigid alignment; no voxel fusion\nelement vertex "+QByteArray::number(count)+
        "\nproperty float x\nproperty float y\nproperty float z\n";
    if (color) header += "property uchar red\nproperty uchar green\nproperty uchar blue\n";
    header += "end_header\n";
    if (file.write(header)!=header.size()) fail(file.errorString());
    QDataStream stream(&file); stream.setByteOrder(QDataStream::LittleEndian);
    stream.setFloatingPointPrecision(QDataStream::SinglePrecision);
    for (const auto& cloud : clouds) for (qsizetype i=0; i<cloud.points.size(); ++i) {
        const auto& p = cloud.points[i]; stream << p.x() << p.y() << p.z();
        if (color) {
            const auto rgb = cloud.hasColor ? cloud.colors.value(i, qRgb(180,190,200)) : qRgb(180,190,200);
            stream << quint8(qRed(rgb)) << quint8(qGreen(rgb)) << quint8(qBlue(rgb));
        }
    }
    if (stream.status()!=QDataStream::Ok || !file.commit()) fail(QStringLiteral("点云写入失败：")+file.errorString());
}
}

ManualAlignmentFit solveManualAlignment(const QVector<ManualLandmarkPair>& pairs) {
    if (pairs.size()<3) fail(QStringLiteral("至少需要 3 对不共线的对应点；建议选择分散的 4～6 对"));
    Eigen::MatrixXd source(pairs.size(),3), target(pairs.size(),3);
    for (qsizetype i=0; i<pairs.size(); ++i) {
        if (!pairs[i].hasSource || !pairs[i].hasTarget || !finite(pairs[i].source) || !finite(pairs[i].target))
            fail(QStringLiteral("请补齐每一行的两个对应点，或删除未完成的行"));
        source.row(i)=vector(pairs[i].source).transpose(); target.row(i)=vector(pairs[i].target).transpose();
    }
    const Eigen::RowVector3d cs=source.colwise().mean(), ct=target.colwise().mean();
    const Eigen::MatrixXd s=source.rowwise()-cs, t=target.rowwise()-ct;
    for (const auto* points : {&s, &t}) {
        const Eigen::JacobiSVD<Eigen::MatrixXd> svd(*points);
        const auto values=svd.singularValues();
        if (values[0]<1e-6 || values[1]<values[0]*1e-3)
            fail(QStringLiteral("特征点重合或接近共线，请选择分布更广的角点"));
    }
    for (qsizetype i=0; i<pairs.size(); ++i) for (qsizetype j=0; j<i; ++j)
        if ((source.row(i)-source.row(j)).norm()<1e-5 || (target.row(i)-target.row(j)).norm()<1e-5)
            fail(QStringLiteral("重复选择了同一个特征点，请删除重复点对"));
    const Eigen::Matrix3d covariance=s.transpose()*t;
    const Eigen::JacobiSVD<Eigen::Matrix3d> svd(covariance, Eigen::ComputeFullU|Eigen::ComputeFullV);
    Eigen::Matrix3d sign=Eigen::Matrix3d::Identity();
    sign(2,2)=(svd.matrixV()*svd.matrixU().transpose()).determinant()<0 ? -1 : 1;
    const Eigen::Matrix3d rotation=svd.matrixV()*sign*svd.matrixU().transpose();
    ManualAlignmentFit result;
    result.sourceToBase.topLeftCorner<3,3>()=rotation;
    result.sourceToBase.topRightCorner<3,1>()=ct.transpose()-rotation*cs.transpose();
    double squared=0;
    for (qsizetype i=0; i<pairs.size(); ++i) {
        const double residual=(rotation*source.row(i).transpose()+result.sourceToBase.topRightCorner<3,1>()-target.row(i).transpose()).norm();
        result.residuals.push_back(residual); squared+=residual*residual;
        result.maximum=qMax(result.maximum,residual);
    }
    result.rms=std::sqrt(squared/pairs.size());
    if (!result.sourceToBase.allFinite()) fail(QStringLiteral("无法得到有限的刚性变换"));
    return result;
}

ManualAlignmentCloud loadManualAlignmentCloud(const QString& path) {
    ManualAlignmentCloud cloud; cloud.path=QFileInfo(path).canonicalFilePath();
    if (cloud.path.isEmpty()) fail(QStringLiteral("点云文件不存在：")+path);
    QFile file(cloud.path);
    if (!file.open(QIODevice::ReadOnly)) fail(file.errorString());
    QCryptographicHash hash(QCryptographicHash::Sha256);
    if (!hash.addData(&file)) fail(QStringLiteral("无法校验输入点云"));
    cloud.sha256=hash.result().toHex(); cloud.data=loadPointCloud(cloud.path);
    return cloud;
}

PointCloudGroupData transformedManualCloud(const ManualAlignmentCloud& cloud, const Eigen::Matrix4d& pose) {
    auto data=cloud.data; data.points.detach();
    for (auto& p : data.points) {
        const Eigen::Vector3d moved=pose.topLeftCorner<3,3>()*vector(p)+pose.topRightCorner<3,1>();
        p=QVector3D(float(moved.x()),float(moved.y()),float(moved.z()));
        if (!finite(p)) fail(QStringLiteral("变换后的点坐标超出范围"));
    }
    return data;
}
int ManualAlignmentSession::alignedCount() const {
    int n=0; for (const auto& cloud : clouds) if (cloud.aligned) ++n; return n;
}
void ManualAlignmentSession::accept(int source, int reference, const QVector<ManualLandmarkPair>& pairs) {
    if (source<=0 || source>=clouds.size() || clouds[source].aligned || reference < -1 || reference>=clouds.size() ||
        (reference>=0 && !clouds[reference].aligned) || !clouds[0].aligned)
        fail(QStringLiteral("对齐组或参考组状态无效"));
    ManualAlignmentStep step; step.source=source; step.reference=reference; step.pairs=pairs;
    step.fit=solveManualAlignment(pairs);
    // Points in the reference pane already use the base frame. Apply this
    // absolute source->base transform exactly once, never compose it again.
    clouds[source].sourceToBase=step.fit.sourceToBase; clouds[source].aligned=true;
    steps.push_back(std::move(step));
}
int ManualAlignmentSession::undo() {
    if (steps.isEmpty()) return -1;
    const int index=steps.back().source; steps.pop_back();
    clouds[index].aligned=false; clouds[index].sourceToBase=Eigen::Matrix4d::Identity(); return index;
}

QJsonObject manualAlignmentProject(const ManualAlignmentSession& session, const QString& directory) {
    QJsonArray clouds, steps;
    for (const auto& cloud : session.clouds) clouds.append(QJsonObject{
        {"path",QDir(directory).relativeFilePath(cloud.path)}, {"sha256",QString::fromLatin1(cloud.sha256)}});
    for (const auto& step : session.steps) {
        QJsonArray pairs, matrix;
        for (const auto& pair : step.pairs) pairs.append(QJsonObject{{"source",jsonPoint(pair.source)},{"targetBase",jsonPoint(pair.target)}});
        for (int i=0;i<4;++i) { QJsonArray row; for (int j=0;j<4;++j) row.append(step.fit.sourceToBase(i,j)); matrix.append(row); }
        steps.append(QJsonObject{{"source",step.source},{"reference",step.reference},{"pairs",pairs},
            {"sourceToBaseColumn",matrix},{"rms",step.fit.rms}});
    }
    return {{"format","3drr-manual-alignment"},{"version",1},{"coordinateUnits","mm"},
        {"convention","column: p_base = R * p_source + t; rigid, no scale, no ICP"},
        {"baseIndex",0},{"clouds",clouds},{"steps",steps}};
}
void saveManualAlignmentProject(const ManualAlignmentSession& session, const QString& path) {
    if (session.clouds.isEmpty()) fail(QStringLiteral("请先导入点云"));
    ensureOutput(session,path); writeJson(manualAlignmentProject(session,QFileInfo(path).absolutePath()),path);
}
ManualAlignmentSession loadManualAlignmentProject(const QString& path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) fail(file.errorString());
    QJsonParseError error;
    const auto document=QJsonDocument::fromJson(file.readAll(),&error);
    const auto root=document.object();
    if (error.error!=QJsonParseError::NoError || root["format"]!="3drr-manual-alignment" || root["version"].toInt()!=1 ||
        root["baseIndex"].toInt(-1)!=0 || !root["clouds"].isArray() || !root["steps"].isArray())
        fail(QStringLiteral("不是受支持的手动对齐工程"));
    ManualAlignmentSession session;
    for (const auto& entry : root["clouds"].toArray()) {
        const auto object=entry.toObject();
        auto cloud=loadManualAlignmentCloud(QDir(QFileInfo(path).absolutePath()).absoluteFilePath(object["path"].toString()));
        if (QString::fromLatin1(cloud.sha256)!=object["sha256"].toString())
            fail(QStringLiteral("输入点云已发生变化，停止恢复工程：")+cloud.path);
        for (const auto& prior : session.clouds) if (prior.path.compare(cloud.path,Qt::CaseInsensitive)==0)
            fail(QStringLiteral("工程中存在重复输入点云"));
        session.clouds.push_back(std::move(cloud));
    }
    if (session.clouds.isEmpty()) fail(QStringLiteral("工程没有点云"));
    session.clouds[0].aligned=true;
    for (const auto& entry : root["steps"].toArray()) {
        const auto object=entry.toObject(); QVector<ManualLandmarkPair> pairs;
        for (const auto& point : object["pairs"].toArray()) {
            const auto pair=point.toObject(); pairs.push_back({readPoint(pair["source"]),readPoint(pair["targetBase"]),true,true});
        }
        session.accept(object["source"].toInt(-1),object["reference"].toInt(-2),pairs);
        // Recompute from the saved correspondences rather than trusting a
        // serialized matrix, and verify both representations agree.
        const auto matrix=object["sourceToBaseColumn"].toArray();
        if (matrix.size()!=4) fail(QStringLiteral("工程中的变换矩阵无效"));
        for (int i=0;i<4;++i) {
            const auto row=matrix[i].toArray(); if (row.size()!=4) fail(QStringLiteral("工程中的变换矩阵无效"));
            for (int j=0;j<4;++j) if (!row[j].isDouble() || !std::isfinite(row[j].toDouble()) ||
                std::abs(row[j].toDouble()-session.steps.back().fit.sourceToBase(i,j))>1e-6)
                fail(QStringLiteral("工程的变换与对应点不一致"));
        }
    }
    return session;
}
QString exportManualAlignmentSession(const ManualAlignmentSession& session, const QString& parent, const QString& format) {
    if (session.alignedCount()<2) fail(QStringLiteral("请至少确认一组对齐结果"));
    if(!pointCloudFormats().contains(format)) fail(QStringLiteral("不支持的点云导出格式"));
    const auto writeClouds=[&](const QVector<PointCloudGroupData>& clouds,const QString& path) {
        if(format==QStringLiteral("ply")) { writePly(clouds,path); return; }
        PointCloudGroupData combined;
        for(const auto& cloud:clouds) combined.hasColor|=cloud.hasColor;
        for(const auto& cloud:clouds) {
            combined.points+=cloud.points;
            if(combined.hasColor) for(qsizetype i=0;i<cloud.points.size();++i)
                combined.colors.push_back(cloud.hasColor ? cloud.colors[i] : qRgb(180,190,200));
        }
        savePointCloud(path,combined);
    };
    QDir directory(parent);
    const QString name=QStringLiteral("manual_alignment_%1_%2").arg(QDateTime::currentDateTime().toString("yyyyMMdd_HHmmss"),
        QUuid::createUuid().toString(QUuid::WithoutBraces).left(8));
    if (!directory.mkdir(name) || !directory.cd(name) || !directory.mkdir("aligned_clouds")) fail(QStringLiteral("无法创建新的导出目录"));
    try {
        QVector<PointCloudGroupData> aligned;
        for (qsizetype i=0;i<session.clouds.size();++i) if (session.clouds[i].aligned) {
            auto data=transformedManualCloud(session.clouds[i],session.clouds[i].sourceToBase);
            const auto filename=QStringLiteral("aligned_clouds/%1_%2_aligned.%3").arg(i+1,3,10,QChar('0'))
                .arg(QFileInfo(session.clouds[i].path).completeBaseName(),format);
            writeClouds({data},directory.filePath(filename)); aligned.push_back(std::move(data));
        }
        writeClouds(aligned,directory.filePath(QStringLiteral("manual_merged.")+format));
        saveManualAlignmentProject(session,directory.filePath("alignment_project.json"));
    } catch (const std::exception& e) {
        fail(QStringLiteral("导出未完成，部分文件位于 %1；%2").arg(directory.path(),QString::fromUtf8(e.what())));
    }
    return directory.absolutePath();
}
