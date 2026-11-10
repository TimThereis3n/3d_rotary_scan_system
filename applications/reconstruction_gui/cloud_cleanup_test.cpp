#include "cloud_cleanup.h"
#include "point_cloud_data.h"

#include <QCoreApplication>
#include <QTemporaryDir>
#include <iostream>
#include <stdexcept>

namespace {
void check(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

PointCloudGroupData makeObject() {
    PointCloudGroupData object;
    object.hasColor = true;
    for (int x = -9; x <= 9; ++x)
        for (int z = 370; z <= 389; ++z)
            for (int y = 4; y <= 23; ++y) {
                if (x != -9 && x != 9 && y != 4 && y != 23 && z != 370 && z != 389) continue;
                object.points.push_back({float(x),float(y),float(z)});
                object.colors.push_back(qRgb(x+9, y, z-370));
            }
    return object;
}

void append(PointCloudGroupData& cloud, const QVector3D& point) {
    cloud.points.push_back(point);
    if (cloud.hasColor) cloud.colors.push_back(qRgb(100, 100, 100));
}

void printResult(const CloudCleanupResult& result) {
    std::cout << "input=" << result.inputPoints
              << " kept=" << result.kept.points.size()
              << " empty_reference=" << result.referenceRemoved
              << " support=" << result.supportRemoved
              << " disconnected=" << result.disconnectedRemoved << '\n';
}
}

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    try {
        const auto arguments = app.arguments();
        if (arguments.size() >= 4 && arguments[1] == QStringLiteral("--clean")) {
            const auto reference = arguments.size() > 4 ? loadPlyPointCloud(arguments[4]) : PointCloudGroupData{};
            const auto result = cleanPointCloud(loadPlyPointCloud(arguments[2]), reference, {});
            saveCleanedPointCloud(arguments[3], result.kept);
            printResult(result);
            return 0;
        }
        const auto object = makeObject();
        PointCloudGroupData scene = object, empty;
        for (int x = -36; x <= 36; ++x)
            for (int z = 345; z <= 415; ++z) {
                const float y = 40.f+.12f*float(x)-.2f*float(z-380);
                append(scene, {float(x), y, float(z)});
                append(empty, {float(x), y+.15f, float(z)});
            }
        for (int y = 4; y < 20; ++y)
            for (int x = -35; x <= 35; ++x) {
                append(scene, {float(x), float(y), 440});
                append(empty, {float(x), float(y), 440});
            }
        append(scene, {70, -30, 370});
        auto result = cleanPointCloud(scene, {}, {});
        check(result.supportRemoved > 5000, "tilted support plane recognized");
        check(result.kept.points == object.points && result.kept.colors == object.colors,
              "support and separate backdrop removed while foreground XYZ/RGB remain exact");
        check(result.inputPoints-result.kept.points.size() == result.supportRemoved+result.disconnectedRemoved,
              "all removed points counted");
        CloudCleanupOptions referenceOptions;
        referenceOptions.removeSupport = false;
        result = cleanPointCloud(scene, empty, referenceOptions);
        check(result.referenceRemoved == empty.points.size() && result.disconnectedRemoved == 1 &&
              result.kept.points == object.points, "aligned empty reference removes matched table and wall");

        PointCloudGroupData translated = empty;
        for (auto& p : translated.points) p += QVector3D(400, 0, 0);
        bool rejected = false;
        try { cleanPointCloud(scene, translated, referenceOptions); }
        catch (const std::exception&) { rejected = true; }
        check(rejected, "unaligned reference rejected");

        PointCloudGroupData singlePlane;
        for (int x = -30; x <= 30; ++x)
            for (int z = 350; z < 410; ++z) append(singlePlane, {float(x), 40, float(z)});
        result = cleanPointCloud(singlePlane, {}, {});
        check(result.kept.points == singlePlane.points && result.supportRemoved == 0,
              "flat standalone object not erased as a support plane");

        QTemporaryDir temp;
        check(temp.isValid(), "temporary directory");
        const auto saved = temp.filePath(QStringLiteral("清理结果.ply"));
        saveCleanedPointCloud(saved, cleanPointCloud(scene, empty, referenceOptions).kept);
        const auto reloaded = loadPlyPointCloud(saved);
        check(reloaded.points == object.points && reloaded.colors == object.colors, "binary PLY round trip");
        std::cout << "Cloud cleanup checks passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
