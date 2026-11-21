#pragma once
#include <QFileInfo>
#include <QStringList>

inline QStringList pointCloudFormats() {
    return {QStringLiteral("ply"),QStringLiteral("asc"),QStringLiteral("xyz"),QStringLiteral("pcd"),QStringLiteral("txt")};
}
inline QString pointCloudOpenFilter() {
    return QStringLiteral("点云文件 (*.ply *.asc *.xyz *.pcd *.txt);;PLY 点云 (*.ply);;ASC 点云 (*.asc);;XYZ 点云 (*.xyz);;PCD 点云 (*.pcd);;TXT 点云 (*.txt)");
}
inline QString pointCloudSaveFilter() {
    return QStringLiteral("PLY 点云 (*.ply);;ASC 点云 (*.asc);;XYZ 点云 (*.xyz);;PCD 点云 (*.pcd);;TXT 点云 (*.txt)");
}
inline QString pointCloudExportPath(QString path, const QString& selectedFilter) {
    if(QFileInfo(path).suffix().isEmpty()) {
        QString extension=QStringLiteral("ply");
        for(const auto& format:pointCloudFormats()) if(selectedFilter.contains(QStringLiteral("(*.%1)").arg(format))) extension=format;
        path+=QLatin1Char('.')+extension;
    }
    return path;
}
