#include "point_cloud_viewer.h"

#include <QMouseEvent>
#include <QOpenGLContext>
#include <QPainter>
#include <QSurfaceFormat>
#include <QWheelEvent>
#include <QtMath>

#include <algorithm>
#include <cmath>
#include <cstddef>

namespace {
constexpr qsizetype kDisplayBudget = 2000000;
}

PointCloudViewer::PointCloudViewer(QWidget* parent) : QOpenGLWidget(parent) {
    setMinimumSize(360, 280);
    setFocusPolicy(Qt::StrongFocus);
    QSurfaceFormat format;
    const bool es = QOpenGLContext::openGLModuleType() == QOpenGLContext::LibGLES;
    format.setRenderableType(es ? QSurfaceFormat::OpenGLES : QSurfaceFormat::OpenGL);
    format.setVersion(2, es ? 0 : 1);
    format.setProfile(QSurfaceFormat::NoProfile);
    format.setDepthBufferSize(24);
    setFormat(format);
}

PointCloudViewer::~PointCloudViewer() {
    if (context()) disconnect(context(), nullptr, this, nullptr);
    cleanupGL();
}

void PointCloudViewer::cleanupGL() {
    if (!context()) return;
    makeCurrent();
    vertexBuffer_.destroy();
    axesBuffer_.destroy();
    program_.removeAllShaders();
    initialized_ = false;
    verticesDirty_ = true;
    doneCurrent();
}

void PointCloudViewer::initializeGL() {
    initializeOpenGLFunctions();
    connect(context(), &QOpenGLContext::aboutToBeDestroyed, this,
            &PointCloudViewer::cleanupGL, Qt::DirectConnection);
    glEnable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    if (!context()->isOpenGLES()) glEnable(0x8642); // GL_PROGRAM_POINT_SIZE
    const QByteArray prefix = context()->isOpenGLES() ? QByteArray() : QByteArray("#version 120\n");
    const QByteArray vertexShader = prefix +
        "attribute vec3 position; attribute vec4 color; uniform mat4 mvp; uniform float pointSize;\n"
        "varying vec4 vColor; void main(){ gl_Position=mvp*vec4(position,1.0); gl_PointSize=pointSize; vColor=color; }\n";
    const QByteArray fragmentShader = prefix + (context()->isOpenGLES() ? "precision mediump float;\n" : "") +
        "varying vec4 vColor; void main(){ gl_FragColor=vColor; }\n";
    if (!program_.addShaderFromSourceCode(QOpenGLShader::Vertex, vertexShader) ||
        !program_.addShaderFromSourceCode(QOpenGLShader::Fragment, fragmentShader) || !program_.link()) {
        renderingError_ = program_.log();
    } else if (!vertexBuffer_.create() || !axesBuffer_.create()) {
        renderingError_ = QStringLiteral("Cannot create OpenGL vertex buffers");
    } else {
        initialized_ = true;
        verticesDirty_ = true;
        renderingError_.clear();
    }
    emit viewChanged();
}

void PointCloudViewer::resizeGL(int width, int height) { glViewport(0, 0, width, height); }

void PointCloudViewer::paintGL() {
    const QColor background = darkBackground_ ? QColor(24, 31, 39) : QColor(247, 251, 254);
    glClearColor(float(background.redF()), float(background.greenF()), float(background.blueF()), 1.0f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    if (!initialized_) {
        QPainter painter(this);
        painter.setPen(Qt::red);
        painter.drawText(rect().adjusted(16, 16, -16, -16), Qt::AlignCenter | Qt::TextWordWrap,
                         QStringLiteral("OpenGL 初始化失败\n") + renderingError_);
        return;
    }
    if (vertices_.isEmpty()) return;

    program_.bind();
    program_.setUniformValue("mvp", viewProjection());
    program_.setUniformValue("pointSize", pointSize_ * float(devicePixelRatioF()));
    vertexBuffer_.bind();
    if (verticesDirty_) {
        vertexBuffer_.allocate(vertices_.constData(), int(vertices_.size() * sizeof(Vertex)));
        verticesDirty_ = false;
    }
    program_.enableAttributeArray("position");
    program_.setAttributeBuffer("position", GL_FLOAT, offsetof(Vertex, x), 3, sizeof(Vertex));
    program_.enableAttributeArray("color");
    program_.setAttributeBuffer("color", GL_FLOAT, offsetof(Vertex, r), 4, sizeof(Vertex));
    glDrawArrays(triangles_.isEmpty() ? GL_POINTS : GL_TRIANGLES, 0, int(vertices_.size()));
    vertexBuffer_.release();

    if (axesVisible_) {
        const float length = qMax(1.0f, (maximum_ - minimum_).length() * 0.15f);
        const QVector3D origin = minimum_;
        const Vertex axes[] = {
            {origin.x(), origin.y(), origin.z(), 0.86f, 0.25f, 0.25f, 1}, {origin.x()+length, origin.y(), origin.z(), 0.86f, 0.25f, 0.25f, 1},
            {origin.x(), origin.y(), origin.z(), 0.22f, 0.61f, 0.33f, 1}, {origin.x(), origin.y()+length, origin.z(), 0.22f, 0.61f, 0.33f, 1},
            {origin.x(), origin.y(), origin.z(), 0.24f, 0.47f, 0.86f, 1}, {origin.x(), origin.y(), origin.z()+length, 0.24f, 0.47f, 0.86f, 1}};
        axesBuffer_.bind();
        axesBuffer_.allocate(axes, int(sizeof(axes)));
        program_.setAttributeBuffer("position", GL_FLOAT, offsetof(Vertex, x), 3, sizeof(Vertex));
        program_.setAttributeBuffer("color", GL_FLOAT, offsetof(Vertex, r), 4, sizeof(Vertex));
        glDrawArrays(GL_LINES, 0, 6);
        axesBuffer_.release();
    }
    program_.disableAttributeArray("position");
    program_.disableAttributeArray("color");
    program_.release();
    if (!landmarks_.isEmpty()) {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        QFont font = painter.font(); font.setBold(true); painter.setFont(font);
        if (connectLandmarks_) {
            painter.setPen(QPen(QColor(255, 172, 36), 2));
            for (qsizetype i = 1; i < landmarks_.size(); ++i) {
                bool startVisible = false, endVisible = false;
                const auto start = projectPoint(landmarks_[i-1], &startVisible);
                const auto end = projectPoint(landmarks_[i], &endVisible);
                if (startVisible && endVisible) painter.drawLine(start, end);
            }
        }
        for (qsizetype i = 0; i < landmarks_.size(); ++i) {
            bool visible = false;
            const auto pixel = projectPoint(landmarks_[i], &visible);
            if (!visible) continue;
            painter.setPen(QPen(QColor(255, 172, 36), 2));
            painter.setBrush(QColor(255, 172, 36, 75));
            painter.drawEllipse(pixel, 7, 7);
            painter.setPen(darkBackground_ ? Qt::white : Qt::black);
            painter.drawText(pixel + QPointF(10, -8), QString::number(landmarkNumbers_.value(i, int(i+1))));
        }
    }
}

QMatrix4x4 PointCloudViewer::viewProjection() const {
    QMatrix4x4 projection;
    projection.perspective(42.0f, height() > 0 ? float(width()) / float(height()) : 1.0f,
                           qMax(0.01f, distance_ / 10000.0f), distance_ * 100.0f);
    QMatrix4x4 view;
    view.translate(0, 0, -distance_);
    view.rotate(pitch_, 1, 0, 0); view.rotate(yaw_, 0, 1, 0);
    // Camera coordinates are X right, Y down, Z forward (millimetres).
    view.rotate(180, 1, 0, 0); view.translate(-center_);
    return projection * view;
}

QPointF PointCloudViewer::projectPoint(const QVector3D& point, bool* visible) const {
    const auto clip = viewProjection() * QVector4D(point, 1);
    const bool inFront = clip.w() > 0 && std::abs(clip.x()) <= clip.w() &&
        std::abs(clip.y()) <= clip.w() && std::abs(clip.z()) <= clip.w();
    if (visible) *visible = inFront;
    if (!inFront) return {};
    return {(clip.x()/clip.w()+1)*width()/2.0, (1-clip.y()/clip.w())*height()/2.0};
}

void PointCloudViewer::setPickingEnabled(bool enabled) {
    pickingEnabled_ = enabled;
    setToolTip(!enabled ? QString() : pointRemovalEnabled_
        ? QStringLiteral("Shift + 左键删除单点，可在工具区撤销。")
        : QStringLiteral("Shift + 左键选点；左键拖动旋转，右键拖动平移，滚轮缩放。编号标记可透视显示。"));
}
void PointCloudViewer::setPointRemovalEnabled(bool enabled) { pointRemovalEnabled_ = enabled; }

bool PointCloudViewer::hasSingleVisibleGroup() const {
    return triangles_.isEmpty() && visibleGroups_.size() == 1;
}

bool PointCloudViewer::canUndoPointRemoval() const {
    return hasSingleVisibleGroup() && removedPoints_.contains(*visibleGroups_.cbegin());
}

PointCloudGroupData PointCloudViewer::editedVisibleCloud() const {
    return canUndoPointRemoval() ? groups_[*visibleGroups_.cbegin()] : PointCloudGroupData{};
}

void PointCloudViewer::undoPointRemoval() {
    if (!canUndoPointRemoval()) return;
    const int groupIndex = *visibleGroups_.cbegin();
    auto& history = removedPoints_[groupIndex];
    const RemovedPoint removed = history.takeLast();
    auto& group = groups_[groupIndex];
    group.points.insert(removed.index, removed.point);
    if (group.hasColor) group.colors.insert(removed.index, removed.color);
    if (history.isEmpty()) removedPoints_.remove(groupIndex);
    refreshEditedCloud();
}

void PointCloudViewer::removePointAt(const QPointF& pixel) {
    if (!hasSingleVisibleGroup()) return;
    const qsizetype vertex = pickVertex(pixel);
    if (vertex < 0) return;
    const int groupIndex = *visibleGroups_.cbegin();
    auto& group = groups_[groupIndex];
    if (group.hasColor && group.colors.size() != group.points.size()) return;
    // Match rebuildVertices' deterministic sampling for the single visible group.
    const qsizetype index = vertex * group.points.size() / vertices_.size();
    removedPoints_[groupIndex].append({index, group.points[index], group.hasColor ? group.colors[index] : 0});
    group.points.removeAt(index);
    if (group.hasColor) group.colors.removeAt(index);
    refreshEditedCloud();
}

void PointCloudViewer::refreshEditedCloud() {
    updateBounds();
    rebuildVertices();
    update();
    emit visibleCloudChanged();
    emit viewChanged();
}

void PointCloudViewer::setLandmarks(const QVector<QVector3D>& points, const QVector<int>& numbers, bool connectPoints) {
    landmarks_ = points; landmarkNumbers_ = numbers; connectLandmarks_ = connectPoints; update();
}

bool PointCloudViewer::pickPoint(const QPointF& pixel, QVector3D& point) const {
    const qsizetype vertex = pickVertex(pixel);
    if (vertex < 0) return false;
    const auto& v = vertices_[vertex];
    point = QVector3D(v.x, v.y, v.z);
    return true;
}

qsizetype PointCloudViewer::pickVertex(const QPointF& pixel) const {
    if (!triangles_.isEmpty() || !rect().contains(pixel.toPoint())) return -1;
    // Pick only actually displayed points. First find a nearby occupied screen
    // pixel, then use its frontmost point so a hidden back face is not selected.
    const auto mvp = viewProjection();
    double nearest = 10.0*10.0;
    QPointF occupied;
    bool found = false;
    for (const auto& v : vertices_) {
        const auto c = mvp * QVector4D(v.x, v.y, v.z, 1);
        if (c.w() <= 0 || std::abs(c.x()) > c.w() || std::abs(c.y()) > c.w() || std::abs(c.z()) > c.w()) continue;
        const QPointF p((c.x()/c.w()+1)*width()/2.0, (1-c.y()/c.w())*height()/2.0);
        const auto d = p-pixel;
        const double squared = d.x()*d.x()+d.y()*d.y();
        if (squared <= nearest) { nearest = squared; occupied = p; found = true; }
    }
    if (!found) return -1;
    float depth = 2;
    qsizetype index = -1;
    const double half = qMax(0.75, double(pointSize_)/2.0);
    for (qsizetype i = 0; i < vertices_.size(); ++i) {
        const auto& v = vertices_[i];
        const auto c = mvp * QVector4D(v.x, v.y, v.z, 1);
        if (c.w() <= 0 || std::abs(c.z()) > c.w()) continue;
        const QPointF p((c.x()/c.w()+1)*width()/2.0, (1-c.y()/c.w())*height()/2.0);
        if (std::abs(p.x()-occupied.x()) <= half && std::abs(p.y()-occupied.y()) <= half && c.z()/c.w() < depth) {
            depth = c.z()/c.w();
            index = i;
        }
    }
    return index;
}

void PointCloudViewer::setGroups(QVector<PointCloudGroupData> groups) {
    triangles_.clear();
    groups_ = std::move(groups);
    removedPoints_.clear();
    landmarks_.clear(); landmarkNumbers_.clear();
    visibleGroups_.clear();
    if (!groups_.isEmpty()) visibleGroups_.insert(0);
    updateBounds();
    rebuildVertices();
    resetView();
    emit visibleCloudChanged();
    emit viewChanged();
}

void PointCloudViewer::setMesh(QVector<QVector3D> points, QVector<quint32> triangles) {
    PointCloudGroupData group; group.name = QStringLiteral("Mesh"); group.points = std::move(points);
    setGroups({std::move(group)});
    triangles_ = std::move(triangles);
    rebuildVertices(); update(); emit viewChanged();
}
qsizetype PointCloudViewer::triangleCount() const { return triangles_.size() / 3; }

void PointCloudViewer::setVisibleGroups(const QSet<int>& indices) {
    visibleGroups_.clear();
    for (int i : indices) if (i >= 0 && i < groups_.size()) visibleGroups_.insert(i);
    updateBounds();
    rebuildVertices();
    update();
    emit visibleCloudChanged();
    emit viewChanged();
}

void PointCloudViewer::setColorMode(int mode) {
    colorMode_ = qBound(0, mode, 3);
    rebuildVertices();
    update();
}
int PointCloudViewer::colorMode() const { return colorMode_; }
void PointCloudViewer::setPointSize(int size) { pointSize_ = float(qBound(1, size, 10)); update(); }
void PointCloudViewer::setAxesVisible(bool visible) { axesVisible_ = visible; update(); }
void PointCloudViewer::setDarkBackground(bool dark) { darkBackground_ = dark; update(); }

void PointCloudViewer::resetView() {
    center_ = (minimum_ + maximum_) * 0.5f;
    yaw_ = 0.0f;
    pitch_ = 0.0f;
    const float aspect = float(qMax(1, width())) / float(qMax(1, height()));
    distance_ = qMax(2.0f, (maximum_ - minimum_).length() * 1.6f / qMin(1.0f, aspect));
    update();
}
void PointCloudViewer::setPresetView(int view) {
    resetView();
    if (view == 1) yaw_ = 90.0f;
    if (view == 2) pitch_ = 90.0f;
    update();
}
qsizetype PointCloudViewer::pointCount() const {
    qsizetype total = 0;
    for (const auto& group : groups_) total += group.points.size();
    return total;
}
qsizetype PointCloudViewer::visiblePointCount() const {
    qsizetype total = 0;
    for (int i : visibleGroups_) total += groups_[i].points.size();
    return total;
}
QVector<QVector<QVector3D>> PointCloudViewer::visiblePointGroups() const {
    QVector<QVector<QVector3D>> points;
    for (int i = 0; i < groups_.size(); ++i) {
        if (visibleGroups_.contains(i)) points.append(groups_[i].points);
    }
    return points;
}
qsizetype PointCloudViewer::displayedPointCount() const { return vertices_.size(); }
QString PointCloudViewer::renderingError() const { return renderingError_; }
bool PointCloudViewer::renderingReady() const { return initialized_; }
QVector3D PointCloudViewer::minimum() const { return minimum_; }
QVector3D PointCloudViewer::maximum() const { return maximum_; }

void PointCloudViewer::rebuildVertices() {
    vertices_.clear();
    if (!triangles_.isEmpty() && !groups_.isEmpty()) {
        const auto& points = groups_.front().points;
        const qsizetype faces = triangles_.size() / 3;
        const qsizetype shown = qMin(faces, qsizetype(300000));
        vertices_.reserve(shown * 3);
        const auto light = QVector3D(.3f, -.5f, -.8f).normalized();
        for (qsizetype j = 0; j < shown; ++j) {
            const auto i = (j * faces / shown) * 3;
            const auto a = triangles_[i], b = triangles_[i+1], c = triangles_[i+2];
            if (a >= points.size() || b >= points.size() || c >= points.size()) continue;
            const auto normal = QVector3D::crossProduct(points[b]-points[a], points[c]-points[a]).normalized();
            const float shade = .35f + .65f * std::abs(QVector3D::dotProduct(normal, light));
            for (auto index : {a,b,c}) {
                const auto& p = points[index];
                vertices_.push_back({p.x(),p.y(),p.z(),.48f*shade,.75f*shade,.91f*shade,1});
            }
        }
        verticesDirty_ = true;
        return;
    }
    const qsizetype total = visiblePointCount();
    vertices_.reserve(qMin(total, kDisplayBudget));
    for (int g = 0; g < groups_.size(); ++g) {
        if (!visibleGroups_.contains(g)) continue;
        const auto& group = groups_[g];
        const qsizetype count = group.points.size();
        const qsizetype shown = total > kDisplayBudget ? count * kDisplayBudget / total : count;
        for (qsizetype j = 0; j < shown; ++j) {
            const qsizetype i = j * count / shown;
            const auto& p = group.points[i];
            QColor color;
            if (colorMode_ == 1) color = QColor::fromHsv((g * 137 + 18) % 360, 195, 230);
            else if (colorMode_ == 2 && group.hasColor && i < group.colors.size()) color = QColor::fromRgba(group.colors[i]);
            else if (colorMode_ >= 2) color = QColor(115, 156, 181);
            else {
                const float span = maximum_.z() - minimum_.z();
                const float t = span > 0 ? qBound(0.0f, (p.z()-minimum_.z())/span, 1.0f) : 0.5f;
                color = QColor::fromHsvF(0.68f * (1.0f-t), 0.78f, 0.92f);
            }
            vertices_.push_back({p.x(), p.y(), p.z(), float(color.redF()), float(color.greenF()), float(color.blueF()), 1.0f});
        }
    }
    verticesDirty_ = true;
}

void PointCloudViewer::updateBounds() {
    bool first = true;
    for (int i : visibleGroups_) for (const auto& p : groups_[i].points) {
        if (first) { minimum_ = maximum_ = p; first = false; }
        minimum_.setX(qMin(minimum_.x(), p.x())); minimum_.setY(qMin(minimum_.y(), p.y())); minimum_.setZ(qMin(minimum_.z(), p.z()));
        maximum_.setX(qMax(maximum_.x(), p.x())); maximum_.setY(qMax(maximum_.y(), p.y())); maximum_.setZ(qMax(maximum_.z(), p.z()));
    }
    if (first) minimum_ = maximum_ = {};
}

void PointCloudViewer::mousePressEvent(QMouseEvent* event) {
    lastMouse_ = event->pos();
    if (pickingEnabled_ && event->button() == Qt::LeftButton && (event->modifiers() & Qt::ShiftModifier)) {
        if (pointRemovalEnabled_) {
            removePointAt(event->position());
        } else {
            QVector3D point;
            if (pickPoint(event->position(), point)) emit pointPicked(point);
        }
        event->accept(); return;
    }
    event->accept();
}
void PointCloudViewer::mouseMoveEvent(QMouseEvent* event) {
    const QPoint delta = event->pos() - lastMouse_;
    lastMouse_ = event->pos();
    if (pickingEnabled_ && (event->modifiers() & Qt::ShiftModifier)) { event->accept(); return; }
    if (event->buttons() & Qt::LeftButton) {
        yaw_ += delta.x() * 0.5f;
        pitch_ = qBound(-90.0f, pitch_ + delta.y() * 0.5f, 90.0f);
    } else if (event->buttons() & Qt::RightButton) {
        QMatrix4x4 orientation;
        orientation.rotate(pitch_, 1, 0, 0);
        orientation.rotate(yaw_, 0, 1, 0);
        orientation.rotate(180, 1, 0, 0);
        const float scale = distance_ * 0.77f / qMax(1, height());
        center_ += orientation.inverted().mapVector(QVector3D(-delta.x()*scale, delta.y()*scale, 0));
    }
    update();
    event->accept();
}
void PointCloudViewer::wheelEvent(QWheelEvent* event) {
    distance_ *= std::pow(0.88f, event->angleDelta().y() / 120.0f);
    distance_ = qBound(0.1f, distance_, 100000.0f);
    update();
    event->accept();
}
