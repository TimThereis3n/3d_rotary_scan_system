#include "point_cloud_data.h"
#include "point_cloud_preview.h"
#include "point_cloud_viewer.h"

#include <QApplication>
#include <QCoreApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDataStream>
#include <QElapsedTimer>
#include <QFile>
#include <QFileDialog>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QPushButton>
#include <QSlider>
#include <QTemporaryDir>
#include <QThread>
#include <QTimer>

#include <cmath>
#include <functional>
#include <iostream>
#include <memory>
#include <stdexcept>

namespace {
void check(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}
void writeFile(const QString& path, const QByteArray& data) {
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(data) != data.size())
        throw std::runtime_error((QStringLiteral("Cannot write fixture %1: %2")
            .arg(path, file.errorString())).toStdString());
}
void waitFor(const std::function<bool()>& condition) {
    QElapsedTimer timer;
    timer.start();
    while (!condition() && timer.elapsed() < 15000) {
        QApplication::processEvents();
        QThread::msleep(5);
    }
    check(condition(), "preview timed out");
}
void expectFailure(const QString& path) {
    bool failed = false;
    try { loadPlyPointCloud(path); } catch (const std::exception&) { failed = true; }
    check(failed, "invalid point cloud must fail");
}
}

int main(int argc, char* argv[]) {
    try {
        const bool render = argc > 1 && QByteArray(argv[1]) == "--render";
        std::unique_ptr<QCoreApplication> app;
        if (render) app = std::make_unique<QApplication>(argc, argv);
        else app = std::make_unique<QCoreApplication>(argc, argv);
        QTemporaryDir temp;
        check(temp.isValid(), "temporary directory");
        const QByteArray ascii =
            "ply\nformat ascii 1.0\nelement vertex 3\n"
            "property float x\nproperty float y\nproperty float z\n"
            "property uchar red\nproperty uchar green\nproperty uchar blue\nend_header\n"
            "-10 -10 100 255 0 0\n10 -10 100 0 255 0\n0 10 110 0 0 255\n";
        const auto ply = temp.filePath(QStringLiteral("cloud.ply"));
        writeFile(ply, ascii);
        const auto cloud = loadPlyPointCloud(ply);
        check(cloud.points.size() == 3 && cloud.hasColor && cloud.colors.size() == 3, "ASCII XYZ/RGB");
        check(cloud.points[0] == QVector3D(-10, -10, 100), "ASCII coordinates");
        check(qRed(cloud.colors[0]) == 255 && qGreen(cloud.colors[1]) == 255 && qBlue(cloud.colors[2]) == 255,
              "RGB channel order");
        const auto unicode = temp.filePath(QString::fromUtf8("点云_测试.ply"));
        writeFile(unicode, ascii);
        check(loadPlyPointCloud(unicode).points == cloud.points, "Unicode filename");

        const auto binary = temp.filePath(QStringLiteral("binary.ply"));
        {
            QFile file(binary);
            check(file.open(QIODevice::WriteOnly), "binary fixture");
            file.write("ply\nformat binary_little_endian 1.0\nelement vertex 2\n"
                       "property float x\nproperty float y\nproperty float z\nend_header\n");
            QDataStream stream(&file);
            stream.setByteOrder(QDataStream::LittleEndian);
            stream.setFloatingPointPrecision(QDataStream::SinglePrecision);
            stream << 1.25f << 2.5f << 3.75f << -4.5f << 5.25f << 6.0f;
        }
        const auto binaryCloud = loadPlyPointCloud(binary);
        check(binaryCloud.points.size() == 2 && !binaryCloud.hasColor &&
              binaryCloud.points[0] == QVector3D(1.25f, 2.5f, 3.75f), "binary PLY");
        const auto invalid = temp.filePath(QStringLiteral("invalid.ply"));
        writeFile(invalid, "not a ply\n");
        expectFailure(invalid);
        expectFailure(temp.filePath(QStringLiteral("missing.ply")));
        const auto missingFields = temp.filePath(QStringLiteral("missing_fields.ply"));
        writeFile(missingFields, "ply\nformat ascii 1.0\nelement vertex 1\nproperty float x\nend_header\n1\n");
        expectFailure(missingFields);

        // The GUI must apply the report's row-vector pose exactly once.
        const auto mergedPath = temp.filePath(QStringLiteral("rotary_icp_merged.ply"));
        writeFile(mergedPath, ascii);
        const QJsonObject pose{{"Rrow", QJsonArray{0, 1, 0, -1, 0, 0, 0, 0, 1}},
                               {"trow", QJsonArray{100, 200, 300}}};
        const QJsonObject group{{"status", "Registered"}, {"name", "group_001"},
                                {"localFile", "cloud.ply"}, {"globalPose", pose}};
        writeFile(temp.filePath(QStringLiteral("scan_run.json")),
                  QJsonDocument(QJsonObject{{"groups", QJsonArray{group}}}).toJson());
        const auto grouped = loadPointCloudPreview(mergedPath);
        check(grouped.grouped && grouped.groups.size() == 2, "registered groups");
        check(grouped.groups[1].points[0] == QVector3D(110, 190, 400), "row-vector global pose");
        check(grouped.groups[0].points[0] == cloud.points[0], "merged cloud must not be transformed");

        const QJsonObject coarseGroup{{"status","Registered"},{"name","group_001"},
            {"coarseFile","cloud.ply"},{"coarseStage","initial_coarse_before_icp"}};
        writeFile(temp.filePath(QStringLiteral("scan_run.json")),
            QJsonDocument(QJsonObject{{"groups",QJsonArray{coarseGroup}}}).toJson());
        const auto coarsePreview=loadPointCloudPreview(mergedPath);
        check(coarsePreview.grouped && coarsePreview.groups[1].points[0]==cloud.points[0] &&
            coarsePreview.groups[1].name.contains(QStringLiteral("粗配准")),"coarse cloud is already in anchor frame; never apply final pose twice");
        writeFile(temp.filePath(QStringLiteral("scan_run.json")),
            QJsonDocument(QJsonObject{{"groups",QJsonArray{group}}}).toJson());

        if (render) {
            QApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
            PointCloudPreviewDialog dialog;
            dialog.setAttribute(Qt::WA_DontShowOnScreen);
            auto* viewer = dialog.findChild<PointCloudViewer*>(QStringLiteral("pointCloudViewer"));
            auto* open = dialog.findChild<QPushButton*>(QStringLiteral("openFileButton"));
            auto* colors = dialog.findChild<QComboBox*>(QStringLiteral("colorModeCombo"));
            auto* groups = dialog.findChild<QComboBox*>(QStringLiteral("pointCloudGroupCombo"));
            auto* axes = dialog.findChild<QCheckBox*>(QStringLiteral("showAxesCheck"));
            auto* size = dialog.findChild<QSlider*>(QStringLiteral("pointSizeSlider"));
            auto* reset = dialog.findChild<QPushButton*>(QStringLiteral("resetViewButton"));
            auto* info = dialog.findChild<QLabel*>(QStringLiteral("fileInfoLabel"));
            check(viewer && open && colors && groups && axes && size && reset && info, "preview controls");
            dialog.openPointCloud(mergedPath);
            waitFor([&] { return open->isEnabled() && viewer->visiblePointCount() == 3; });
            check(viewer->pointCount() == 6 && groups->count() == 3, "dialog receives grouped PCL result");
            groups->setCurrentIndex(1);
            check(viewer->minimum() == QVector3D(90, 190, 400), "group selection applies global bounds");
            groups->setCurrentIndex(2);
            check(viewer->visiblePointCount() == 3, "all groups excludes merged duplicate");
            groups->setCurrentIndex(0);
            const auto exported=temp.filePath(QStringLiteral("visible.xyz"));
            QTimer::singleShot(0,[&] {
                auto* picker=qobject_cast<QFileDialog*>(QApplication::activeModalWidget());
                check(picker!=nullptr,"point cloud export opens a file picker");
                picker->selectNameFilter(QStringLiteral("XYZ 点云 (*.xyz)")); picker->selectFile(exported);
                QMetaObject::invokeMethod(picker,"accept",Qt::QueuedConnection);
            });
            auto* exportCloud=dialog.findChild<QPushButton*>(QStringLiteral("exportPointCloudButton"));
            check(exportCloud && exportCloud->isEnabled(),"unedited point cloud can be exported");
            exportCloud->click(); waitFor([&] { return QFileInfo::exists(exported) && exportCloud->isEnabled(); });
            const auto roundTrip=loadPointCloud(exported);
            check(roundTrip.points==cloud.points && roundTrip.colors==cloud.colors,"GUI XYZ export preserves full visible original data and excludes hidden groups");
            colors->setCurrentIndex(1);
            check(viewer->colorMode() == 2, "original RGB control mapping");
            axes->setChecked(false);
            size->setValue(10);
            waitFor([&] { return viewer->renderingReady() || !viewer->renderingError().isEmpty(); });
            check(viewer->renderingReady(), "OpenGL context and shaders");
            const auto frame = viewer->grabFramebuffer();
            check(!frame.isNull(), "OpenGL framebuffer");
            int coloredPixels = 0;
            for (int y = 0; y < frame.height(); ++y) for (int x = 0; x < frame.width(); ++x) {
                const QColor color = frame.pixelColor(x, y);
                if (qMax(color.red(), qMax(color.green(), color.blue())) -
                    qMin(color.red(), qMin(color.green(), color.blue())) > 100) ++coloredPixels;
            }
            check(coloredPixels > 30, "framebuffer contains rendered RGB points");
            const auto screenshot = argc > 2 ? QString::fromLocal8Bit(argv[2]) : temp.filePath("preview.png");
            check(frame.save(screenshot), "save rendered framebuffer");
            check(dialog.grab().save(QFileInfo(screenshot).absolutePath()+QStringLiteral("/point-cloud-formats-layout.png")),"save point cloud toolbar layout");
            PointCloudGroupData deviationCloud;
            deviationCloud.points = {{-5, 0, -0.1f}, {0, 0, 0}, {5, 0, 0.1f}};
            viewer->setGroups({deviationCloud});
            PointCloudSurfaceFit fit;
            fit.count = 3;
            fit.normal = {0, 0, 1};
            fit.minimumResidual = -0.1;
            fit.maximumResidual = 0.1;
            viewer->setFitGeometryVisible(false);
            viewer->setSurfaceFit(fit, false);
            const auto deviationFrame = viewer->grabFramebuffer();
            QVector<QColor> deviationPixels;
            for (const auto& point : deviationCloud.points) {
                const auto pixel = viewer->projectPoint(point);
                deviationPixels.append(deviationFrame.pixelColor(
                    qRound(pixel.x()*deviationFrame.width()/viewer->width()),
                    qRound(pixel.y()*deviationFrame.height()/viewer->height())));
            }
            check(deviationPixels[0].blue() > deviationPixels[0].red()+100 &&
                  deviationPixels[2].red() > deviationPixels[2].blue()+100 &&
                  std::abs(deviationPixels[1].red()-deviationPixels[1].blue()) < 5,
                  "OpenGL deviation colors are blue, neutral, red for negative, zero, positive distances");
            fit.sphere = true;
            fit.radius = 3;
            viewer->setSurfaceFit(fit, false);
            const auto withoutGeometry = viewer->grabFramebuffer();
            viewer->setFitGeometryVisible(true);
            const auto withGeometry = viewer->grabFramebuffer();
            int geometryPixels = 0;
            int translucentTealPixels = 0;
            for (int y = 0; y < withGeometry.height(); ++y) for (int x = 0; x < withGeometry.width(); ++x)
                if (withGeometry.pixel(x,y) != withoutGeometry.pixel(x,y)) {
                    ++geometryPixels;
                    const auto color = withGeometry.pixelColor(x,y);
                    if (color.red() > 100 && color.green() > color.red()+5 && color.blue() > color.red()+5 && color.alpha() == 255)
                        ++translucentTealPixels;
                }
            check(geometryPixels > 1000 && translucentTealPixels > 1000 && viewer->fitGeometryVertexCount() > 6000,
                  "sphere surface and construction lines render in the OpenGL framebuffer");
            viewer->setFitGeometryVisible(false);
            check(viewer->grabFramebuffer() == withoutGeometry && viewer->surfaceFit().radius == 3,
                  "hiding geometry restores deviation colors without changing the model");
            reset->click();
            check(viewer->colorMode() == 0 && axes->isChecked() && size->value() == 2, "reset controls");
            dialog.openPointCloud(invalid);
            waitFor([&] { return open->isEnabled(); });
            check(viewer->pointCount() == 0 && info->text().contains(QStringLiteral("失败")), "load failure clears old cloud");
            dialog.openPointCloud(ply);
            dialog.openPointCloud(temp.filePath(QStringLiteral("missing.ply")));
            waitFor([&] { return open->isEnabled(); });
            check(viewer->pointCount() == 0 && info->text().contains(QStringLiteral("不存在")), "latest request wins");
            dialog.openPointCloud(binary);
            waitFor([&] { return open->isEnabled() && viewer->pointCount() == 2; });
            viewer->setMesh({QVector3D(-1,-1,5),QVector3D(1,-1,5),QVector3D(0,1,5)},{0,1,2});
            check(viewer->triangleCount()==1,"viewer accepts triangle mesh");
            const auto meshFrame=viewer->grabFramebuffer();
            int meshPixels=0;
            for(int y=0;y<meshFrame.height();++y) for(int x=0;x<meshFrame.width();++x) {
                const auto c=meshFrame.pixelColor(x,y);
                if(c.blue()>c.red()+20 && c.green()>c.red()+15) ++meshPixels;
            }
            check(meshPixels>1000,"mesh renders a filled triangle, not only vertices");
            viewer->setGroups({});
            check(viewer->triangleCount()==0,"loading points clears previous mesh topology");
            dialog.close();
            std::cout << "OpenGL framebuffer pixels: " << coloredPixels << '\n';
        }
        std::cout << "Point cloud preview checks passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
