#include "point_cloud_viewer.h"

#include <QMouseEvent>
#include <QKeyEvent>
#include <QKeySequence>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QOpenGLContext>
#include <QPainter>
#include <QRubberBand>
#include <QSurfaceFormat>
#include <QWheelEvent>
#include <QVBoxLayout>
#include <QtMath>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <iterator>

namespace {
constexpr qsizetype kDisplayBudget = 2000000;

QColor deviationColor(double residual, double limit) {
    const double amount = qBound(-1.0, residual / limit, 1.0);
    const QColor end = amount < 0 ? QColor(48, 92, 210) : QColor(210, 48, 48);
    const double weight = std::abs(amount);
    return QColor(qRound(245 + weight*(end.red()-245)),
                  qRound(245 + weight*(end.green()-245)),
                  qRound(245 + weight*(end.blue()-245)));
}

void updateDeviationLegend(PointCloudViewer* viewer, bool selectedOnly) {
    auto* legend = viewer->findChild<QFrame*>(QStringLiteral("fitDeviationLegend"));
    const auto& fit = viewer->surfaceFit();
    if (viewer->colorMode() != 4 || fit.count == 0) {
        if (legend) legend->hide();
        return;
    }
    if (!legend) {
        legend = new QFrame(viewer);
        legend->setObjectName(QStringLiteral("fitDeviationLegend"));
        legend->setAttribute(Qt::WA_TransparentForMouseEvents);
        legend->setFixedWidth(260);
        legend->setStyleSheet(QStringLiteral(
            "QFrame#fitDeviationLegend { background: rgba(255,255,255,240); border: 1px solid #aab4be; border-radius: 4px; }"
            "QLabel { color: black; border: none; background: transparent; }"));
        auto* layout = new QVBoxLayout(legend);
        layout->setContentsMargins(8, 6, 8, 6);
        layout->setSpacing(2);
        layout->addWidget(new QLabel(QStringLiteral("拟合偏差 / mm"), legend));
        auto* bar = new QFrame(legend);
        bar->setFixedHeight(12);
        bar->setStyleSheet(QStringLiteral("border: none; background: qlineargradient(x1:0,y1:0,x2:1,y2:0,"
            "stop:0 #305cd2, stop:0.5 #f5f5f5, stop:1 #d23030);"));
        layout->addWidget(bar);
        auto* ticks = new QHBoxLayout;
        for (const auto& name : {QStringLiteral("deviationMinimum"), QStringLiteral("deviationZero"), QStringLiteral("deviationMaximum")}) {
            auto* label = new QLabel(legend);
            label->setObjectName(name);
            ticks->addWidget(label, 1);
        }
        layout->addLayout(ticks);
        auto* outside = new QLabel(QStringLiteral("灰色：拟合范围外"), legend);
        outside->setObjectName(QStringLiteral("deviationOutside"));
        layout->addWidget(outside);
    }
    const auto limit = QString::number(fit.colorLimit(), 'f', 5);
    auto* minimum = legend->findChild<QLabel*>(QStringLiteral("deviationMinimum"));
    auto* zero = legend->findChild<QLabel*>(QStringLiteral("deviationZero"));
    auto* maximum = legend->findChild<QLabel*>(QStringLiteral("deviationMaximum"));
    minimum->setText(QLatin1Char('-') + limit);
    zero->setText(QStringLiteral("0.00000"));
    zero->setAlignment(Qt::AlignHCenter);
    maximum->setText(QLatin1Char('+') + limit);
    maximum->setAlignment(Qt::AlignRight);
    legend->findChild<QLabel*>(QStringLiteral("deviationOutside"))->setVisible(selectedOnly);
    legend->adjustSize();
    legend->move(14, qMax(0, viewer->height()-legend->height()-14));
    legend->show();
    legend->raise();
}
}

double PointCloudSurfaceFit::residual(const QVector3D& point) const {
    const double x = double(point.x())-center[0];
    const double y = double(point.y())-center[1];
    const double z = double(point.z())-center[2];
    return sphere ? std::sqrt(x*x+y*y+z*z)-radius : x*normal[0]+y*normal[1]+z*normal[2];
}

double PointCloudSurfaceFit::colorLimit() const {
    return qMax(1e-6, qMax(std::abs(minimumResidual), std::abs(maximumResidual)));
}

PointCloudViewer::PointCloudViewer(QWidget* parent) : QOpenGLWidget(parent) {
    setMinimumSize(360, 280);
    setFocusPolicy(Qt::StrongFocus);
    selectionBand_ = new QRubberBand(QRubberBand::Rectangle, this);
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
    fitBuffer_.destroy();
    fitGeometryDirty_ = true;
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
    } else if (!vertexBuffer_.create() || !axesBuffer_.create() || !fitBuffer_.create()) {
        renderingError_ = QStringLiteral("Cannot create OpenGL vertex buffers");
    } else {
        initialized_ = true;
        verticesDirty_ = true;
        fitGeometryDirty_ = true;
        renderingError_.clear();
    }
    emit viewChanged();
}

void PointCloudViewer::resizeGL(int width, int height) {
    glViewport(0, 0, width, height);
    updateDeviationLegend(this, fitSelectedOnly_);
}

void PointCloudViewer::paintGL() {
    const QColor background = darkBackground_ ? QColor(24, 31, 39) : QColor(247, 251, 254);
    glClearColor(float(background.redF()), float(background.greenF()), float(background.blueF()), 1.0f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    updateFitAnnotation();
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
    if (fitGeometryVisible_ && !fitGeometry_.isEmpty()) {
        fitBuffer_.bind();
        if (fitGeometryDirty_) {
            fitBuffer_.allocate(fitGeometry_.constData(), int(fitGeometry_.size()*sizeof(Vertex)));
            fitGeometryDirty_ = false;
        }
        program_.setAttributeBuffer("position", GL_FLOAT, offsetof(Vertex, x), 3, sizeof(Vertex));
        program_.setAttributeBuffer("color", GL_FLOAT, offsetof(Vertex, r), 4, sizeof(Vertex));
        glEnable(GL_BLEND);
        glBlendEquation(GL_FUNC_ADD);
        // Keep the widget framebuffer opaque for Qt's window composition.
        glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE);
        glDepthMask(GL_FALSE);
        glDrawArrays(GL_TRIANGLES, 0, fitTriangleVertices_);
        // Construction lines are visible through the cloud, like measurement landmarks.
        glDisable(GL_DEPTH_TEST);
        glDrawArrays(GL_LINES, fitTriangleVertices_, int(fitGeometry_.size())-fitTriangleVertices_);
        glEnable(GL_DEPTH_TEST);
        glDepthMask(GL_TRUE);
        glDisable(GL_BLEND);
        fitBuffer_.release();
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

QString PointCloudViewer::navigationHelp() {
    return QStringLiteral("中键：旋转 | Alt + 中键：平移 | Shift + 右键：缩放 | 滚轮：缩放");
}

void PointCloudViewer::setPickingEnabled(bool enabled) {
    pickingEnabled_ = enabled;
    const auto selection = regionSelectionEnabled_
        ? QStringLiteral("左键：框选 | Ctrl + 左键：取消框内选择 | Del：删除选区。包含前后表面。\n")
        : !enabled ? QString() : pointRemovalEnabled_
        ? QStringLiteral("左键选择单点，Ctrl + 左键取消选择，Del 删除选中点。\n")
        : QStringLiteral("左键拾取表面点。编号标记可透视显示。\n");
    setToolTip(selection + navigationHelp());
}

void PointCloudViewer::setSurfaceFit(const PointCloudSurfaceFit& fit, bool selectedOnly) {
    surfaceFit_ = fit;
    fitSelectedOnly_ = selectedOnly;
    rebuildFitGeometry();
    setColorMode(fit.count > 0 ? 4 : 0);
    emit surfaceFitChanged();
}

bool PointCloudViewer::resetSurfaceFit() {
    if (surfaceFit_.count == 0) return false;
    surfaceFit_ = {};
    fitGeometry_.clear();
    updateFitAnnotation();
    if (colorMode_ == 4) colorMode_ = 0;
    updateDeviationLegend(this, false);
    emit surfaceFitChanged();
    return true;
}

void PointCloudViewer::setFitGeometryVisible(bool visible) {
    fitGeometryVisible_ = visible;
    updateFitAnnotation();
    update();
}

void PointCloudViewer::rebuildFitGeometry() {
    fitGeometry_.clear();
    fitTriangleVertices_ = 0;
    fitGeometryDirty_ = true;
    if (surfaceFit_.count == 0) return;
    const auto& fit = surfaceFit_;
    const QVector3D c(float(fit.center[0]), float(fit.center[1]), float(fit.center[2]));
    const auto append = [this](const QVector3D& p, float alpha) {
        fitGeometry_.append({p.x(), p.y(), p.z(), 0.05f, 0.65f, 0.55f, alpha});
    };
    const auto line = [&](const QVector3D& a, const QVector3D& b) { append(a, 1); append(b, 1); };
    if (fit.sphere) {
        constexpr int slices = 48, stacks = 24;
        const auto point = [&](int i, int j) {
            const double latitude = M_PI*i/stacks, longitude = 2*M_PI*j/slices;
            return c + float(fit.radius)*QVector3D(float(std::sin(latitude)*std::cos(longitude)),
                float(std::sin(latitude)*std::sin(longitude)), float(std::cos(latitude)));
        };
        for (int i = 0; i < stacks; ++i) for (int j = 0; j < slices; ++j) {
            for (const auto& p : {point(i,j), point(i+1,j), point(i+1,j+1),
                                  point(i,j), point(i+1,j+1), point(i,j+1)}) append(p, 0.10f);
        }
        fitTriangleVertices_ = int(fitGeometry_.size());
        for (int i = 0; i < slices; ++i) {
            const float a = float(2*M_PI*i/slices), b = float(2*M_PI*(i+1)/slices);
            const float r = float(fit.radius);
            line(c+r*QVector3D(std::cos(a),std::sin(a),0), c+r*QVector3D(std::cos(b),std::sin(b),0));
            line(c+r*QVector3D(std::cos(a),0,std::sin(a)), c+r*QVector3D(std::cos(b),0,std::sin(b)));
            line(c+r*QVector3D(0,std::cos(a),std::sin(a)), c+r*QVector3D(0,std::cos(b),std::sin(b)));
        }
        line(c-QVector3D(float(fit.radius),0,0), c+QVector3D(float(fit.radius),0,0));
        const float cross = float(fit.radius)*0.06f;
        line(c-QVector3D(0,cross,0), c+QVector3D(0,cross,0));
        line(c-QVector3D(0,0,cross), c+QVector3D(0,0,cross));
    } else {
        const QVector3D u(float(fit.tangentU[0]),float(fit.tangentU[1]),float(fit.tangentU[2]));
        const QVector3D v(float(fit.tangentV[0]),float(fit.tangentV[1]),float(fit.tangentV[2]));
        const auto& b = fit.planeBounds;
        const QVector3D corners[] = {c+float(b[0])*u+float(b[2])*v, c+float(b[1])*u+float(b[2])*v,
                                    c+float(b[1])*u+float(b[3])*v, c+float(b[0])*u+float(b[3])*v};
        for (int i : {0,1,2,0,2,3}) append(corners[i], 0.18f);
        fitTriangleVertices_ = int(fitGeometry_.size());
        for (int i = 0; i < 4; ++i) line(corners[i],corners[(i+1)%4]);
        const QVector3D n(float(fit.normal[0]),float(fit.normal[1]),float(fit.normal[2]));
        const float length = float(qMax(b[1]-b[0],b[3]-b[2]))*0.18f;
        const auto tip = c+length*n;
        line(c,tip);
        line(tip,tip-length*0.2f*n+length*0.08f*u);
        line(tip,tip-length*0.2f*n-length*0.08f*u);
    }
}

void PointCloudViewer::updateFitAnnotation() {
    auto* label = findChild<QLabel*>(QStringLiteral("fitGeometryAnnotation"));
    if (!fitGeometryVisible_ || surfaceFit_.count == 0 || vertices_.isEmpty()) {
        if (label) label->hide();
        return;
    }
    if (!label) {
        label = new QLabel(this);
        label->setObjectName(QStringLiteral("fitGeometryAnnotation"));
        label->setAttribute(Qt::WA_TransparentForMouseEvents);
        label->setStyleSheet(QStringLiteral("color: #006b59; background: rgba(255,255,255,225); padding: 4px; border-radius: 3px;"));
    }
    const auto& c = surfaceFit_.center;
    bool visible = false;
    const auto pixel = projectPoint(QVector3D(float(c[0]),float(c[1]),float(c[2])), &visible);
    if (!visible) { label->hide(); return; }
    label->setText(surfaceFit_.sphere
        ? QStringLiteral("球心 (%1, %2, %3) mm\n直径 %4 mm").arg(c[0],0,'f',5).arg(c[1],0,'f',5).arg(c[2],0,'f',5).arg(2*surfaceFit_.radius,0,'f',5)
        : QStringLiteral("拟合平面 · 箭头为正法向"));
    label->adjustSize();
    label->move(qBound(0,qRound(pixel.x())+12,qMax(0,width()-label->width())),
                qBound(0,qRound(pixel.y())+12,qMax(0,height()-label->height())));
    label->show();
    label->raise();
}

void PointCloudViewer::clearSurfaceFit() {
    if (!resetSurfaceFit()) return;
    rebuildVertices();
    update();
}
void PointCloudViewer::setPointRemovalEnabled(bool enabled) { pointRemovalEnabled_ = enabled; }

void PointCloudViewer::setRegionSelectionEnabled(bool enabled) {
    regionSelectionEnabled_ = enabled;
    if (!enabled) {
        selectingRegion_ = false;
        selectionBand_->hide();
    }
}

qsizetype PointCloudViewer::selectedPointCount() const {
    qsizetype count = 0;
    for (const auto& indices : selectedPoints_) count += indices.size();
    return count;
}

QVector<QVector<QVector3D>> PointCloudViewer::selectedPointGroups() const {
    QVector<QVector<QVector3D>> groups;
    for (int g = 0; g < groups_.size(); ++g) {
        const auto selection = selectedPoints_.constFind(g);
        if (selection == selectedPoints_.cend()) continue;
        QVector<QVector3D> points;
        points.reserve(selection->size());
        for (auto index : *selection) points.append(groups_[g].points[index]);
        groups.append(std::move(points));
    }
    return groups;
}

void PointCloudViewer::clearRegionSelection() {
    resetSurfaceFit();
    selectingRegion_ = false;
    selectionBand_->hide();
    selectedPoints_.clear();
    rebuildVertices();
    update();
    emit selectionChanged();
}

void PointCloudViewer::selectRegion(const QRect& rectangle, bool subtract) {
    resetSurfaceFit();
    const auto mvp = viewProjection();
    for (int g = 0; g < groups_.size(); ++g) {
        if (!visibleGroups_.contains(g)) continue;
        QVector<qsizetype> selected;
        const auto& points = groups_[g].points;
        for (qsizetype i = 0; i < points.size(); ++i) {
            const auto clip = mvp * QVector4D(points[i], 1);
            if (clip.w() <= 0 || std::abs(clip.x()) > clip.w() ||
                std::abs(clip.y()) > clip.w() || std::abs(clip.z()) > clip.w()) continue;
            const QPointF pixel((clip.x()/clip.w()+1)*width()/2.0, (1-clip.y()/clip.w())*height()/2.0);
            if (QRectF(rectangle).contains(pixel)) selected.append(i);
        }
        const auto previous = selectedPoints_.value(g);
        QVector<qsizetype> combined;
        combined.reserve(subtract ? previous.size() : qMin(points.size(), previous.size()+selected.size()));
        if (subtract) {
            std::set_difference(previous.cbegin(), previous.cend(), selected.cbegin(), selected.cend(), std::back_inserter(combined));
        } else {
            std::set_union(previous.cbegin(), previous.cend(), selected.cbegin(), selected.cend(), std::back_inserter(combined));
        }
        if (combined.isEmpty()) selectedPoints_.remove(g);
        else selectedPoints_.insert(g, std::move(combined));
    }
    rebuildVertices();
    update();
    emit selectionChanged();
}

void PointCloudViewer::removeSelectedPoints() {
    if (!hasSingleVisibleGroup()) return;
    removePoints(selectedPoints_.value(*visibleGroups_.cbegin()));
}

bool PointCloudViewer::hasSingleVisibleGroup() const {
    return triangles_.isEmpty() && visibleGroups_.size() == 1;
}

bool PointCloudViewer::canUndoPointRemoval() const {
    return hasSingleVisibleGroup() && removedPoints_.contains(*visibleGroups_.cbegin());
}

PointCloudGroupData PointCloudViewer::editedVisibleCloud() const {
    return canUndoPointRemoval() ? groups_[*visibleGroups_.cbegin()] : PointCloudGroupData{};
}

PointCloudGroupData PointCloudViewer::visibleCloud() const {
    PointCloudGroupData cloud; cloud.name=QStringLiteral("可见点云");
    for(int i=0;i<groups_.size();++i) if(visibleGroups_.contains(i)) cloud.hasColor|=groups_[i].hasColor;
    cloud.points.reserve(visiblePointCount());
    if(cloud.hasColor) cloud.colors.reserve(visiblePointCount());
    for(int i=0;i<groups_.size();++i) if(visibleGroups_.contains(i)) {
        const auto& group=groups_[i]; cloud.points+=group.points;
        if(cloud.hasColor) for(qsizetype j=0;j<group.points.size();++j)
            cloud.colors.push_back(group.hasColor ? group.colors[j] : qRgb(180,190,200));
    }
    return cloud;
}

void PointCloudViewer::undoPointRemoval() {
    if (!canUndoPointRemoval()) return;
    const int groupIndex = *visibleGroups_.cbegin();
    auto& history = removedPoints_[groupIndex];
    const auto removed = history.takeLast();
    auto& group = groups_[groupIndex];
    PointCloudGroupData restored;
    restored.name = group.name;
    restored.hasColor = group.hasColor;
    const qsizetype count = group.points.size() + removed.size();
    restored.points.reserve(count);
    if (restored.hasColor) restored.colors.reserve(count);
    qsizetype removedIndex = 0, keptIndex = 0;
    for (qsizetype i = 0; i < count; ++i) {
        if (removedIndex < removed.size() && removed[removedIndex].index == i) {
            restored.points.append(removed[removedIndex].point);
            if (restored.hasColor) restored.colors.append(removed[removedIndex].color);
            ++removedIndex;
        } else {
            restored.points.append(group.points[keptIndex]);
            if (restored.hasColor) restored.colors.append(group.colors[keptIndex]);
            ++keptIndex;
        }
    }
    group = std::move(restored);
    if (history.isEmpty()) removedPoints_.remove(groupIndex);
    refreshEditedCloud();
}

void PointCloudViewer::selectPointAt(const QPointF& pixel, bool subtract) {
    if (!hasSingleVisibleGroup()) return;
    const qsizetype vertex = pickVertex(pixel);
    if (vertex < 0) return;
    resetSurfaceFit();
    const int groupIndex = *visibleGroups_.cbegin();
    const auto& group = groups_[groupIndex];
    if (group.hasColor && group.colors.size() != group.points.size()) return;
    // Match rebuildVertices' deterministic sampling for the single visible group.
    const qsizetype index = vertex * group.points.size() / vertices_.size();
    auto& selected = selectedPoints_[groupIndex];
    const auto found = std::lower_bound(selected.begin(), selected.end(), index);
    if (subtract) {
        if (found != selected.end() && *found == index) selected.erase(found);
    } else if (found == selected.end() || *found != index) {
        selected.insert(found, index);
    }
    if (selected.isEmpty()) selectedPoints_.remove(groupIndex);
    rebuildVertices();
    update();
    emit selectionChanged();
}

void PointCloudViewer::removePoints(const QVector<qsizetype>& indices) {
    if (indices.isEmpty() || !hasSingleVisibleGroup()) return;
    const int groupIndex = *visibleGroups_.cbegin();
    auto& group = groups_[groupIndex];
    if (group.hasColor && group.colors.size() != group.points.size()) return;
    PointCloudGroupData kept;
    kept.name = group.name;
    kept.hasColor = group.hasColor;
    kept.points.reserve(group.points.size() - indices.size());
    if (kept.hasColor) kept.colors.reserve(group.points.size() - indices.size());
    QVector<RemovedPoint> removed;
    removed.reserve(indices.size());
    qsizetype selectedIndex = 0;
    for (qsizetype i = 0; i < group.points.size(); ++i) {
        if (selectedIndex < indices.size() && indices[selectedIndex] == i) {
            removed.append({i, group.points[i], group.hasColor ? group.colors[i] : 0});
            ++selectedIndex;
        } else {
            kept.points.append(group.points[i]);
            if (kept.hasColor) kept.colors.append(group.colors[i]);
        }
    }
    removedPoints_[groupIndex].append(std::move(removed));
    group = std::move(kept);
    refreshEditedCloud();
}

void PointCloudViewer::refreshEditedCloud() {
    resetSurfaceFit();
    selectedPoints_.clear();
    selectingRegion_ = false;
    selectionBand_->hide();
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
    resetSurfaceFit();
    triangles_.clear();
    groups_ = std::move(groups);
    removedPoints_.clear();
    selectedPoints_.clear();
    selectingRegion_ = false;
    selectionBand_->hide();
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
    resetSurfaceFit();
    selectedPoints_.clear();
    selectingRegion_ = false;
    selectionBand_->hide();
    visibleGroups_.clear();
    for (int i : indices) if (i >= 0 && i < groups_.size()) visibleGroups_.insert(i);
    updateBounds();
    rebuildVertices();
    update();
    emit visibleCloudChanged();
    emit viewChanged();
}

void PointCloudViewer::setColorMode(int mode) {
    colorMode_ = qBound(0, mode, 4);
    if (colorMode_ == 4 && surfaceFit_.count == 0) colorMode_ = 0;
    updateDeviationLegend(this, fitSelectedOnly_);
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
        const auto selected = selectedPoints_.constFind(g);
        qsizetype selectedIndex = 0;
        for (qsizetype j = 0; j < shown; ++j) {
            const qsizetype i = j * count / shown;
            const auto& p = group.points[i];
            bool marked = false;
            if (selected != selectedPoints_.cend()) {
                while (selectedIndex < selected->size() && (*selected)[selectedIndex] < i) ++selectedIndex;
                marked = selectedIndex < selected->size() && (*selected)[selectedIndex] == i;
            }
            QColor color;
            if (colorMode_ == 4) {
                color = !fitSelectedOnly_ || marked
                    ? deviationColor(surfaceFit_.residual(p), surfaceFit_.colorLimit())
                    : QColor(150, 156, 163);
            } else if (colorMode_ == 1) color = QColor::fromHsv((g * 137 + 18) % 360, 195, 230);
            else if (colorMode_ == 2 && group.hasColor && i < group.colors.size()) color = QColor::fromRgba(group.colors[i]);
            else if (colorMode_ >= 2) color = QColor(115, 156, 181);
            else {
                const float span = maximum_.z() - minimum_.z();
                const float t = span > 0 ? qBound(0.0f, (p.z()-minimum_.z())/span, 1.0f) : 0.5f;
                color = QColor::fromHsvF(0.68f * (1.0f-t), 0.78f, 0.92f);
            }
            if (marked && colorMode_ != 4) color = QColor(255, 176, 32);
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
    setFocus(Qt::MouseFocusReason);
    if (regionSelectionEnabled_ && triangles_.isEmpty() && event->button() == Qt::LeftButton &&
        (event->modifiers() == Qt::NoModifier || event->modifiers() == Qt::ControlModifier)) {
        selectingRegion_ = true;
        subtractingRegion_ = event->modifiers().testFlag(Qt::ControlModifier);
        selectionStart_ = event->pos();
        selectionBand_->setGeometry(QRect(selectionStart_, QSize()));
        selectionBand_->show();
        event->accept();
        return;
    }
    if (pickingEnabled_ && event->button() == Qt::LeftButton &&
        (event->modifiers() == Qt::NoModifier || event->modifiers() == Qt::ControlModifier)) {
        if (pointRemovalEnabled_) {
            selectPointAt(event->position(), event->modifiers().testFlag(Qt::ControlModifier));
        } else if (event->modifiers() == Qt::NoModifier) {
            QVector3D point;
            if (pickPoint(event->position(), point)) emit pointPicked(point);
        }
        event->accept(); return;
    }
    event->accept();
}
void PointCloudViewer::mouseMoveEvent(QMouseEvent* event) {
    if (selectingRegion_) {
        selectionBand_->setGeometry(QRect(selectionStart_, event->pos()).normalized().intersected(rect()));
        event->accept();
        return;
    }
    const QPoint delta = event->pos() - lastMouse_;
    lastMouse_ = event->pos();
    if ((event->buttons() & Qt::MiddleButton) && event->modifiers() == Qt::NoModifier) {
        yaw_ += delta.x() * 0.5f;
        pitch_ = qBound(-90.0f, pitch_ + delta.y() * 0.5f, 90.0f);
    } else if ((event->buttons() & Qt::MiddleButton) && event->modifiers() == Qt::AltModifier) {
        QMatrix4x4 orientation;
        orientation.rotate(pitch_, 1, 0, 0);
        orientation.rotate(yaw_, 0, 1, 0);
        orientation.rotate(180, 1, 0, 0);
        const float scale = distance_ * 0.77f / qMax(1, height());
        center_ += orientation.inverted().mapVector(QVector3D(-delta.x()*scale, delta.y()*scale, 0));
    } else if ((event->buttons() & Qt::RightButton) && event->modifiers() == Qt::ShiftModifier) {
        distance_ = qBound(0.1f, distance_ * float(std::exp(double(delta.y()) * 0.01)), 100000.0f);
    }
    update();
    event->accept();
}
void PointCloudViewer::mouseReleaseEvent(QMouseEvent* event) {
    if (selectingRegion_ && event->button() == Qt::LeftButton) {
        selectingRegion_ = false;
        selectionBand_->hide();
        const auto rectangle = QRect(selectionStart_, event->pos()).normalized().intersected(rect());
        if (rectangle.width() >= 3 && rectangle.height() >= 3) selectRegion(rectangle, subtractingRegion_);
        else selectPointAt(event->position(), subtractingRegion_);
        event->accept();
        return;
    }
    QOpenGLWidget::mouseReleaseEvent(event);
}
void PointCloudViewer::keyPressEvent(QKeyEvent* event) {
    if (event->matches(QKeySequence::Undo) && !event->isAutoRepeat()) {
        undoPointRemoval();
        event->accept();
        return;
    }
    if (event->key() == Qt::Key_Delete && event->modifiers() == Qt::NoModifier && !event->isAutoRepeat()) {
        removeSelectedPoints();
        event->accept();
        return;
    }
    if (event->key() == Qt::Key_Escape && selectingRegion_) {
        selectingRegion_ = false;
        selectionBand_->hide();
        event->accept();
        return;
    }
    QOpenGLWidget::keyPressEvent(event);
}
void PointCloudViewer::wheelEvent(QWheelEvent* event) {
    distance_ *= std::pow(0.88f, event->angleDelta().y() / 120.0f);
    distance_ = qBound(0.1f, distance_, 100000.0f);
    update();
    event->accept();
}
