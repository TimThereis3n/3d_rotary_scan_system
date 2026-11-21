#pragma once

#include <QOpenGLBuffer>
#include <QOpenGLFunctions>
#include <QOpenGLShaderProgram>
#include <QOpenGLWidget>
#include <QHash>
#include <QPoint>
#include <QSet>
#include <QString>
#include <QVector3D>
#include <QVector>
#include <QColor>
#include <QMatrix4x4>
#include <array>

class QMouseEvent;
class QKeyEvent;
class QWheelEvent;
class QRubberBand;

struct PointCloudGroupData {
    QString name;
    QVector<QVector3D> points;
    QVector<quint32> colors;
    bool hasColor = false;
};

struct PointCloudSurfaceFit {
    qsizetype count = 0;
    bool sphere = false;
    std::array<double, 3> center{};
    std::array<double, 3> normal{};
    double radius = 0.0;
    double rmse = 0.0;
    double minimumResidual = 0.0;
    double maximumResidual = 0.0;
    // Plane patch coordinates in its tangent basis, covering the fitted points.
    std::array<double, 3> tangentU{}, tangentV{};
    std::array<double, 4> planeBounds{}; // min U, max U, min V, max V

    double residual(const QVector3D& point) const;
    double colorLimit() const;
};

class PointCloudViewer final : public QOpenGLWidget, protected QOpenGLFunctions {
    Q_OBJECT
public:
    explicit PointCloudViewer(QWidget* parent = nullptr);
    ~PointCloudViewer() override;

    void setGroups(QVector<PointCloudGroupData> groups);
    void setMesh(QVector<QVector3D> vertices, QVector<quint32> triangles);
    qsizetype triangleCount() const;
    void setVisibleGroups(const QSet<int>& indices);
    void setColorMode(int mode);
    int colorMode() const;
    void setSurfaceFit(const PointCloudSurfaceFit& fit, bool selectedOnly);
    void clearSurfaceFit();
    const PointCloudSurfaceFit& surfaceFit() const { return surfaceFit_; }
    void setFitGeometryVisible(bool visible);
    bool fitGeometryVisible() const { return fitGeometryVisible_; }
    qsizetype fitGeometryVertexCount() const { return fitGeometry_.size(); }
    void setPointSize(int size);
    void setAxesVisible(bool visible);
    void setDarkBackground(bool dark);
    void resetView();
    void setPresetView(int view);
    qsizetype pointCount() const;
    qsizetype visiblePointCount() const;
    QVector<QVector<QVector3D>> visiblePointGroups() const;
    QVector<QVector<QVector3D>> selectedPointGroups() const;
    qsizetype selectedPointCount() const;
    void setRegionSelectionEnabled(bool enabled);
    void clearRegionSelection();
    void removeSelectedPoints();
    qsizetype displayedPointCount() const;
    QString renderingError() const;
    bool renderingReady() const;
    QVector3D minimum() const;
    QVector3D maximum() const;
    void setPickingEnabled(bool enabled);
    static QString navigationHelp();
    void setPointRemovalEnabled(bool enabled);
    bool hasSingleVisibleGroup() const;
    bool canUndoPointRemoval() const;
    void undoPointRemoval();
    PointCloudGroupData editedVisibleCloud() const;
    PointCloudGroupData visibleCloud() const;
    void setLandmarks(const QVector<QVector3D>& points, const QVector<int>& numbers, bool connectPoints = false);
    qsizetype landmarkCount() const { return landmarks_.size(); }
    bool pickPoint(const QPointF& pixel, QVector3D& point) const;
    QPointF projectPoint(const QVector3D& point, bool* visible = nullptr) const;

signals:
    void viewChanged();
    void visibleCloudChanged();
    void pointPicked(QVector3D point);
    void selectionChanged();
    void surfaceFitChanged();

protected:
    void initializeGL() override;
    void resizeGL(int width, int height) override;
    void paintGL() override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;

private:
    struct Vertex { float x, y, z, r, g, b, a; };
    struct Range { int first = 0; int count = 0; };
    struct RemovedPoint { qsizetype index; QVector3D point; quint32 color; };
    qsizetype pickVertex(const QPointF& pixel) const;
    void selectPointAt(const QPointF& pixel, bool subtract);
    void removePoints(const QVector<qsizetype>& indices);
    void selectRegion(const QRect& rectangle, bool subtract);
    bool resetSurfaceFit();
    void refreshEditedCloud();
    void rebuildVertices();
    void rebuildFitGeometry();
    void updateFitAnnotation();
    void cleanupGL();
    void updateBounds();
    QMatrix4x4 viewProjection() const;

    QVector<PointCloudGroupData> groups_;
    QVector<quint32> triangles_;
    QVector<Vertex> vertices_;
    QVector<Range> ranges_;
    QSet<int> visibleGroups_;
    QOpenGLShaderProgram program_;
    QOpenGLBuffer vertexBuffer_{QOpenGLBuffer::VertexBuffer};
    QOpenGLBuffer axesBuffer_{QOpenGLBuffer::VertexBuffer};
    QOpenGLBuffer fitBuffer_{QOpenGLBuffer::VertexBuffer};
    QVector<Vertex> fitGeometry_;
    int fitTriangleVertices_ = 0;
    bool fitGeometryDirty_ = true;
    bool fitGeometryVisible_ = true;
    QVector3D minimum_, maximum_, center_;
    QPoint lastMouse_;
    float yaw_ = 25.0f;
    float pitch_ = 18.0f;
    float distance_ = 300.0f;
    float pointSize_ = 2.0f;
    bool axesVisible_ = true;
    bool darkBackground_ = false;
    bool initialized_ = false;
    bool verticesDirty_ = true;
    QString renderingError_;
    int colorMode_ = 0;
    bool pickingEnabled_ = false;
    bool pointRemovalEnabled_ = false;
    QHash<int, QVector<QVector<RemovedPoint>>> removedPoints_;
    QHash<int, QVector<qsizetype>> selectedPoints_;
    QRubberBand* selectionBand_ = nullptr;
    QPoint selectionStart_;
    bool regionSelectionEnabled_ = false;
    bool selectingRegion_ = false;
    bool subtractingRegion_ = false;
    PointCloudSurfaceFit surfaceFit_;
    bool fitSelectedOnly_ = false;
    QVector<QVector3D> landmarks_;
    QVector<int> landmarkNumbers_;
    bool connectLandmarks_ = false;
};
