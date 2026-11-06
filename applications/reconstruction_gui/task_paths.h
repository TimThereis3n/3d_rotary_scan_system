#pragma once

#include "../capture_completion.h"

#include <QDir>
#include <QDirIterator>
#include <QFileInfo>
#include <QStringList>
#include <QTemporaryDir>
#include <memory>

#include <stdexcept>
#include <string>

namespace gui_task_paths {

struct SingleGroupInput {
    QString root;
    QString name;
};

// A retained capture is written directly into the selected result directory.
// Otherwise only this task's uniquely owned temporary directory is removed.
struct SingleCaptureStorage {
    QString inputRoot;
    std::unique_ptr<QTemporaryDir> temporaryDirectory;

    SingleCaptureStorage(const QString& output, bool retainImages) {
        if (retainImages) {
            inputRoot = QDir(output).filePath(QStringLiteral("group_images"));
        } else {
            temporaryDirectory = std::make_unique<QTemporaryDir>(
                QDir(QDir::tempPath()).filePath(QStringLiteral("3drr-single-capture-XXXXXX")));
            if (!temporaryDirectory->isValid())
                throw std::runtime_error("Cannot create a temporary single-view capture directory.");
            inputRoot = temporaryDirectory->path();
        }
    }
};

inline QStringList requiredCaptureImageNames() {
    QStringList names;
    for (const auto& name : capture_completion::patternNames(
        16
        ))
        names.push_back(QString::fromStdString(name));
    return names;
}

inline QStringList missingCaptureImages(const QString& directoryPath) {
    const QDir directory(directoryPath);
    QStringList missing;
    for (const auto& name : requiredCaptureImageNames()) {
        const QFileInfo image(directory.filePath(name));
        if (!image.isFile() || !image.isReadable() || image.size() <= 0)
            missing.push_back(name);
    }
    return missing;
}

inline bool containsCompleteCapture(const QString& directoryPath) {
    if(QFileInfo::exists(QDir(directoryPath).filePath(QStringLiteral("GC6.bmp"))) ||
       QFileInfo::exists(QDir(directoryPath).filePath(QStringLiteral("GC6_inv.bmp")))) return false;
    return missingCaptureImages(directoryPath).isEmpty();
}

inline SingleGroupInput resolveSingleGroupInput(const QString& path) {
    const QFileInfo info(path);
    if (!info.isDir())
        throw std::runtime_error("所选重建输入目录不存在。");

    // The capture folder may have any name. What identifies a single-view
    // dataset is the complete set of files consumed by the platform decoder.
    if (containsCompleteCapture(info.absoluteFilePath()))
        return {info.absolutePath(), info.fileName()};

    // Also allow selecting a parent folder when it contains exactly one
    // complete capture directory (including group_NNN and named folders).
    QStringList candidates;
    QDirIterator iterator(info.absoluteFilePath(), QDir::Dirs | QDir::NoDotAndDotDot,
                          QDirIterator::Subdirectories);
    while (iterator.hasNext()) {
        iterator.next();
        const QFileInfo candidateInfo = iterator.fileInfo();
        const QString relative = QDir(info.absoluteFilePath()).relativeFilePath(
            candidateInfo.absoluteFilePath());
        const int depth = relative.count(QLatin1Char('/')) +
                          relative.count(QLatin1Char('\\')) + 1;
        if (depth > 2) continue;
        if (containsCompleteCapture(candidateInfo.absoluteFilePath()))
            candidates.push_back(candidateInfo.absoluteFilePath());
    }

    if (candidates.size() == 1) {
        const QFileInfo candidate(candidates.first());
        return {candidate.absolutePath(), candidate.fileName()};
    }
    if (candidates.size() > 1)
        throw std::runtime_error(
            "所选目录下有多个包含完整16帧T16图像的文件夹，请直接选择要重建的那个文件夹。");

    throw std::runtime_error(
        "未找到完整的16帧T16图像组。必须包含Black.bmp、White.bmp、GC1.bmp至GC5.bmp、"
        "GC1_inv.bmp至GC5_inv.bmp和PS1.bmp至PS4.bmp。旧T40图像不能使用新标定重建。");
}

} // namespace gui_task_paths
