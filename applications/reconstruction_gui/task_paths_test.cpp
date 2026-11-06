#include "task_paths.h"

#include <QCoreApplication>
#include <QFile>
#include <QTemporaryDir>

#include <iostream>
#include <stdexcept>

namespace {
void check(bool value, const char* reason) {
    if (!value) throw std::runtime_error(reason);
}

void writeCompleteCapture(const QString& directory) {
    check(QDir().mkpath(directory), "create capture directory");
    for (const auto& name : gui_task_paths::requiredCaptureImageNames()) {
        QFile file(QDir(directory).filePath(name));
        if (!file.open(QIODevice::WriteOnly) || file.write("fixture") != 7)
            throw std::runtime_error((QStringLiteral("Cannot write capture fixture %1: %2")
                .arg(file.fileName(), file.errorString())).toStdString());
    }
}

void expectRejected(const QString& path) {
    bool rejected = false;
    try { gui_task_paths::resolveSingleGroupInput(path); }
    catch (const std::runtime_error&) { rejected = true; }
    check(rejected, "invalid or ambiguous capture input must be rejected");
}

void expectResolved(const QString& selected, const QString& expected) {
    const auto result = gui_task_paths::resolveSingleGroupInput(selected);
    check(QDir(result.root).filePath(result.name) == QDir(expected).absolutePath(),
          "resolve capture directory without changing its path");
}
} // namespace

int main(int argc, char* argv[]) {
    try {
        QCoreApplication app(argc, argv);
        QTemporaryDir temp;
        check(temp.isValid(), "temporary capture directory");
        check(gui_task_paths::requiredCaptureImageNames().size() == 16, "16 required T16 patterns");
        const auto result = temp.filePath(QStringLiteral("selected_output"));
        QString transientPath;
        {
            gui_task_paths::SingleCaptureStorage capture(result, false);
            transientPath = capture.inputRoot;
            check(capture.temporaryDirectory && QFileInfo(transientPath).isDir(),
                  "unretained capture owns a temporary directory");
            writeCompleteCapture(QDir(transientPath).filePath(QStringLiteral("group_1")));
            check(!QFileInfo::exists(result), "temporary capture creates no permanent source copy");
        }
        check(!QFileInfo::exists(transientPath), "owned temporary capture is cleaned at task end");
        {
            gui_task_paths::SingleCaptureStorage capture(result, true);
            check(!capture.temporaryDirectory &&
                      capture.inputRoot == QDir(result).filePath(QStringLiteral("group_images")),
                  "retained capture writes directly into selected result");
            writeCompleteCapture(QDir(capture.inputRoot).filePath(QStringLiteral("group_1")));
        }
        check(gui_task_paths::containsCompleteCapture(QDir(result).filePath(QStringLiteral("group_images/group_1"))),
              "retained images outlive task storage ownership");
        // Keep retention fixtures separate from the input-resolution checks below.
        QTemporaryDir inputs;
        check(inputs.isValid(), "independent input-resolution fixture");
        expectRejected(temp.filePath(QStringLiteral("missing")));
        expectRejected(inputs.path());

        const auto named = inputs.filePath(QStringLiteral("named_capture"));
        writeCompleteCapture(named);
        expectResolved(named, named);
        expectResolved(inputs.path(), named);
        check(gui_task_paths::missingCaptureImages(named).isEmpty(), "complete capture");

        const auto whiteName=gui_task_paths::requiredCaptureImageNames().at(1);
        const auto white = QDir(named).filePath(whiteName);
        check(QFile::remove(white), "remove fixture image");
        check(gui_task_paths::missingCaptureImages(named) == QStringList{whiteName},
              "report the missing image");
        expectRejected(named);
        QFile empty(white);
        check(empty.open(QIODevice::WriteOnly), "create empty fixture image");
        empty.close();
        expectRejected(named);
        check(QFile::remove(white) && QDir().mkdir(white), "create directory named as an image");
        expectRejected(named);
        check(QDir().rmdir(white), "remove fixture directory");
        writeCompleteCapture(named);
        { QFile legacy(QDir(named).filePath(QStringLiteral("GC6.bmp")));
          check(legacy.open(QIODevice::WriteOnly) && legacy.write("legacy")>0,"legacy marker fixture"); }
        expectRejected(named);
        check(QFile::remove(QDir(named).filePath(QStringLiteral("GC6.bmp"))),"remove legacy marker");

        const auto second = inputs.filePath(QStringLiteral("other/group_001"));
        writeCompleteCapture(second);
        expectRejected(inputs.path());
        expectResolved(second, second);
        expectResolved(inputs.filePath(QStringLiteral("other")), second);

        QTemporaryDir unicodeRoot;
        check(unicodeRoot.isValid(), "temporary Unicode capture directory");
        const auto unicode = unicodeRoot.filePath(QString::fromUtf8("单视角 数据"));
        writeCompleteCapture(unicode);
        expectResolved(unicode, unicode);
        expectResolved(unicodeRoot.path(), unicode);

        QTemporaryDir deepRoot;
        check(deepRoot.isValid(), "temporary deep capture directory");
        const auto deep = deepRoot.filePath(QStringLiteral("a/b/c"));
        writeCompleteCapture(deep);
        expectRejected(deepRoot.path());
        expectResolved(deepRoot.filePath(QStringLiteral("a")), deep);
        std::cout << "Capture input path checks passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
