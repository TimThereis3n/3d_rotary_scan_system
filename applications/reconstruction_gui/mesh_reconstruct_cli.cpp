#include "mesh_processing.h"
#include <QCommandLineParser>
#include <QCoreApplication>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QTextStream>
#include <stdexcept>

// Offline inspection uses the exact GUI meshing implementation, never a second
// reconstruction algorithm. Inputs are read-only; output is chosen explicitly.
int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    QCommandLineParser parser;
    parser.addHelpOption();
    parser.addPositionalArgument(QStringLiteral("input"), QStringLiteral("Completed PLY point cloud"));
    parser.addPositionalArgument(QStringLiteral("output"), QStringLiteral("New mesh PLY/STL path"));
    parser.addOptions({
        {QStringLiteral("no-base"), QStringLiteral("Keep the reconstructed base without clipping")},
        {QStringLiteral("axis-base"), QStringLiteral("Disable rim fitting and cut perpendicular to the selected axis")},
        {QStringLiteral("no-holes"), QStringLiteral("Disable small-hole filling")},
        {QStringLiteral("local"), QStringLiteral("Use local triangulation instead of closed reconstruction")},
        {QStringLiteral("minimum"), QStringLiteral("Use minimum side of the selected base axis")},
        {QStringLiteral("inset"), QStringLiteral("Base inset in mm"), QStringLiteral("mm"), QStringLiteral("1")},
        {QStringLiteral("axis"), QStringLiteral("Base axis: 0=X, 1=Y, 2=Z"), QStringLiteral("axis"), QStringLiteral("1")},
        {QStringLiteral("voxel"), QStringLiteral("Sampling interval in mm"), QStringLiteral("mm"), QStringLiteral("0.3")},
        {QStringLiteral("depth"), QStringLiteral("Closed reconstruction depth"), QStringLiteral("depth"), QStringLiteral("8")}
    });
    parser.process(app);
    const auto paths = parser.positionalArguments();
    if (paths.size() != 2) parser.showHelp(2);
    try {
        if(QFileInfo(paths[0]).isFile() && QFileInfo(paths[0]).canonicalFilePath()==QFileInfo(paths[1]).canonicalFilePath())
            throw std::runtime_error("Choose a new mesh output path; the input point cloud must be preserved");
        MeshOptions options;
        const auto number = [&](const QString& key) {
            bool ok = false; const double value = parser.value(key).toDouble(&ok);
            if (!ok) throw std::runtime_error("Invalid numeric meshing option");
            return value;
        };
        options.flatBase = !parser.isSet(QStringLiteral("no-base"));
        options.fitBasePlane = !parser.isSet(QStringLiteral("axis-base"));
        options.fillHoles = !parser.isSet(QStringLiteral("no-holes"));
        options.closedSurface = !parser.isSet(QStringLiteral("local"));
        options.bottomMaximum = !parser.isSet(QStringLiteral("minimum"));
        options.bottomInsetMM = number(QStringLiteral("inset"));
        options.bottomAxis = int(number(QStringLiteral("axis")));
        options.voxelMM = number(QStringLiteral("voxel"));
        options.closedDepth = int(number(QStringLiteral("depth")));
        const auto result = reconstructMesh(paths[0], options);
        if (!result.error.isEmpty()) { QTextStream(stderr) << result.error << Qt::endl; return 1; }
        saveMesh(paths[1], result);
        const QJsonObject report{{QStringLiteral("input_points"), double(result.inputPoints)},
            {QStringLiteral("sampled_points"), double(result.sampledPoints)},
            {QStringLiteral("vertices"), double(result.vertices.size())},
            {QStringLiteral("faces"), double(result.triangles.size()/3)},
            {QStringLiteral("base_faces"), double(result.baseFaces)},
            {QStringLiteral("boundary_edges"), double(result.boundaryEdges)},
            {QStringLiteral("base_fitted"), result.basePlaneFitted},
            {QStringLiteral("base_normal"), QJsonArray{result.baseNormal.x(),result.baseNormal.y(),result.baseNormal.z()}},
            {QStringLiteral("base_plane_mm"), result.basePlaneMM},
            {QStringLiteral("base_fit_rmse_mm"), result.baseFitRMSE},
            {QStringLiteral("base_fit_points"), double(result.baseFitPoints)},
            {QStringLiteral("seconds"), result.elapsedSeconds}};
        QTextStream(stdout) << QJsonDocument(report).toJson(QJsonDocument::Compact) << Qt::endl;
    } catch (const std::exception& error) { QTextStream(stderr) << error.what() << Qt::endl; return 1; }
    return 0;
}
