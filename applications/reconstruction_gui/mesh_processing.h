#pragma once

#include <QString>
#include <QVector>
#include <QVector3D>

struct MeshOptions {
    double voxelMM = 0.3;
    int normalNeighbors = 20;
    double maximumEdgeMM = 1.5;
    bool fillHoles = true;
    double maximumHoleRadiusMM = 2.0;
    bool closedSurface = true;
    int closedDepth = 8;
    bool flatBase = true;
    bool fitBasePlane = true;
    int bottomAxis = 1; // Camera Y points down by default; selectable in the GUI.
    bool bottomMaximum = true;
    double bottomInsetMM = 1.0;
};

struct MeshResult {
    QVector<QVector3D> vertices;
    QVector<quint32> triangles; // Three vertex indices per face.
    qsizetype inputPoints = 0;
    qsizetype facesBeforeFill = 0;
    qsizetype boundaryEdges = 0;
    qsizetype baseFaces = 0;
    qsizetype holeFaces = 0;
    qsizetype sampledPoints = 0;
    double elapsedSeconds = 0;
    bool basePlaneFitted = false;
    QVector3D baseNormal;
    double basePlaneMM = 0;
    double baseFitRMSE = 0;
    qsizetype baseFitPoints = 0;
    QString error;
};

MeshResult reconstructMesh(const QString& path, const MeshOptions& options);
MeshResult loadStlMesh(const QString& path);
void fillMeshHoles(MeshResult& mesh, double maximumRadiusMM, int maximumLoopVertices = 256);
void clipAndCapMesh(MeshResult& mesh, int axis, bool maximumSide, double planeMM);
void clipAndCapMesh(MeshResult& mesh, const QVector3D& normal, double planeMM);
qsizetype meshBoundaryEdges(const MeshResult& mesh);
void saveMesh(const QString& path, const MeshResult& mesh);
