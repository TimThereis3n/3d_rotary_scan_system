#include "mesh_page.h"
#include "mesh_limits.h"
#include "point_cloud_viewer.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QFutureWatcher>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSpinBox>
#include <QScrollArea>
#include <QVBoxLayout>
#include <QtConcurrent/QtConcurrentRun>
#include <stdexcept>

MeshPage::MeshPage(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("meshPage"));
    auto* layout = new QVBoxLayout(this);
    auto* pathRow = new QHBoxLayout;
    pathRow->addWidget(new QLabel(QStringLiteral("输入点云："), this));
    input_ = new QLineEdit(this); input_->setObjectName(QStringLiteral("meshInputEdit"));
    input_->setPlaceholderText(QStringLiteral("选择拼接完成的 PLY 点云（单位 mm）"));
    pathRow->addWidget(input_, 1);
    browse_ = new QPushButton(QStringLiteral("选择 PLY"), this);
    useFused_ = new QPushButton(QStringLiteral("使用最新融合结果"), this); useFused_->setEnabled(false);
    pathRow->addWidget(browse_); pathRow->addWidget(useFused_); layout->addLayout(pathRow);
    auto* body = new QHBoxLayout;
    auto* parameters = new QGroupBox(QStringLiteral("网格与填充参数"), this);
    parameters->setMaximumWidth(350);
    auto* form = new QFormLayout(parameters);
    method_=new QComboBox(parameters); method_->setObjectName(QStringLiteral("meshMethodCombo"));
    method_->addItems({QStringLiteral("封闭网格（含大开口）"),QStringLiteral("局部网格（保留开口）")});
    closedDepth_=new QSpinBox(parameters); closedDepth_->setObjectName(QStringLiteral("meshClosedDepthSpin"));
    closedDepth_->setRange(mesh_limits::minimumClosedDepth,mesh_limits::maximumClosedDepth); closedDepth_->setValue(8);
    closedDepth_->setToolTip(QStringLiteral("越高细节越丰富，计算时间和内存开销也越大"));
    form->addRow(QStringLiteral("网格方式"),method_);
    form->addRow(QStringLiteral("闭合网格精细度"),closedDepth_);
    auto spin = [&](const QString& name, double lo, double hi, double value) {
        auto* s = new QDoubleSpinBox(parameters); s->setObjectName(name);
        s->setRange(lo,hi); s->setDecimals(2); s->setSingleStep(.1); s->setValue(value); s->setSuffix(QStringLiteral(" mm")); return s;
    };
    voxel_ = spin(QStringLiteral("meshVoxelSpin"),0,20,.3);
    voxel_->setSingleStep(.01);
    voxel_->setToolTip(QStringLiteral("0 表示不降采样；采样后最多处理 %1 点").arg(qulonglong(mesh_limits::maximumSampledPoints)));
    normals_ = new QSpinBox(parameters); normals_->setObjectName(QStringLiteral("meshNormalNeighborsSpin")); normals_->setRange(3,200); normals_->setValue(20);
    edge_ = spin(QStringLiteral("meshMaximumEdgeSpin"),.01,100,1.5);
    fill_ = new QCheckBox(QStringLiteral("填充小孔洞"), parameters); fill_->setObjectName(QStringLiteral("meshFillHolesCheck")); fill_->setChecked(true);
    hole_ = spin(QStringLiteral("meshHoleRadiusSpin"),.01,100,2);
    hole_->setToolTip(QStringLiteral("孔洞边界顶点到边界中心的最大距离；只填充小型、近似平面的闭合边界"));
    form->addRow(QStringLiteral("采样间距"),voxel_);
    form->addRow(QStringLiteral("法线邻居数"),normals_);
    form->addRow(QStringLiteral("三角形最大边长"),edge_);
    form->addRow(fill_);
    form->addRow(QStringLiteral("最大填充半径"),hole_);
    bottom_=new QCheckBox(QStringLiteral("底部填充"),parameters); bottom_->setObjectName(QStringLiteral("meshBottomFillCheck")); bottom_->setChecked(true);
    bottomDirection_=new QComboBox(parameters); bottomDirection_->setObjectName(QStringLiteral("meshBottomDirectionCombo"));
    bottomDirection_->addItem(QStringLiteral("Y 正向（相机坐标向下）"),3);
    bottomDirection_->addItem(QStringLiteral("Y 负向"),2);
    bottomDirection_->addItem(QStringLiteral("X 正向"),1); bottomDirection_->addItem(QStringLiteral("X 负向"),0);
    bottomDirection_->addItem(QStringLiteral("Z 正向"),5); bottomDirection_->addItem(QStringLiteral("Z 负向"),4);
    bottomInset_=spin(QStringLiteral("meshBottomInsetSpin"),0,20,1);
    bottomInset_->setToolTip(QStringLiteral("从主体最底端向内移动封底平面的距离；只影响生成的网格，原始点云不变"));
    form->addRow(bottom_); form->addRow(QStringLiteral("底部方向"),bottomDirection_);
    form->addRow(QStringLiteral("底面内缩"),bottomInset_);
    auto* note = new QLabel(QStringLiteral("封闭网格仅保留最大连通主体，并估计包含底面在内的缺测表面；底部填充再裁切并封成平面，不受小孔半径限制。局部网格用于保留原有开口。"),parameters);
    note->setWordWrap(true); form->addRow(note);
    start_ = new QPushButton(QStringLiteral("生成网格"),parameters); start_->setObjectName(QStringLiteral("meshStartButton"));
    export_ = new QPushButton(QStringLiteral("导出网格 PLY / STL"),parameters); export_->setObjectName(QStringLiteral("meshExportButton")); export_->setEnabled(false);
    auto* reset = new QPushButton(QStringLiteral("重置视角"),parameters);
    auto* parameterScroll=new QScrollArea(this); parameterScroll->setWidgetResizable(true);
    parameterScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    parameterScroll->setWidget(parameters);
    auto* sidebar=new QWidget(this); sidebar->setMaximumWidth(375);
    auto* sidebarLayout=new QVBoxLayout(sidebar); sidebarLayout->setContentsMargins(0,0,0,0);
    sidebarLayout->addWidget(parameterScroll,1);
    sidebarLayout->addWidget(start_); sidebarLayout->addWidget(export_); sidebarLayout->addWidget(reset);
    body->addWidget(sidebar);
    viewer_ = new PointCloudViewer(this); viewer_->setObjectName(QStringLiteral("meshViewer"));
    body->addWidget(viewer_,1); layout->addLayout(body,1);
    status_ = new QLabel(QStringLiteral("选择点云后生成网格。") + PointCloudViewer::navigationHelp(),this);
    status_->setObjectName(QStringLiteral("meshStatusLabel")); status_->setWordWrap(true); layout->addWidget(status_);
    watcher_ = new QFutureWatcher<MeshResult>(this);
    connect(browse_, &QPushButton::clicked, this, [this] {
        const auto path = QFileDialog::getOpenFileName(this,QStringLiteral("选择融合点云"),input_->text(),QStringLiteral("点云 (*.ply)"));
        if (!path.isEmpty()) input_->setText(path);
    });
    connect(useFused_, &QPushButton::clicked, this, [this] { input_->setText(fusedPath_); });
    connect(start_, &QPushButton::clicked, this, &MeshPage::startMeshing);
    connect(export_, &QPushButton::clicked, this, &MeshPage::exportMesh);
    connect(reset, &QPushButton::clicked, viewer_, &PointCloudViewer::resetView);
    connect(fill_, &QCheckBox::toggled, hole_, &QDoubleSpinBox::setEnabled);
    connect(method_,&QComboBox::currentIndexChanged,this,[this] { setBusy(isProcessing()); });
    connect(bottom_,&QCheckBox::toggled,this,[this] { setBusy(isProcessing()); });
    connect(input_, &QLineEdit::textChanged, this, [this] {
        mesh_ = {}; viewer_->setGroups({}); export_->setEnabled(false);
    });
    connect(watcher_, &QFutureWatcher<MeshResult>::finished, this, [this] {
        mesh_ = watcher_->result(); setBusy(false);
        if (!mesh_.error.isEmpty()) { status_->setText(QStringLiteral("网格生成失败：")+mesh_.error); return; }
        viewer_->setMesh(mesh_.vertices,mesh_.triangles);
        status_->setText(QStringLiteral("输入 %1 点 → 网格 %2 顶点；%3 个三角形（小孔新增 %4，底部新增 %7）；剩余 %5 条边界边；耗时 %6 秒。")
            .arg(mesh_.inputPoints).arg(mesh_.vertices.size()).arg(mesh_.triangles.size()/3)
            .arg(mesh_.holeFaces).arg(mesh_.boundaryEdges).arg(mesh_.elapsedSeconds,0,'f',2).arg(mesh_.baseFaces));
    });
    setBusy(false);
}

MeshPage::~MeshPage() {
    disconnect(watcher_,nullptr,this,nullptr);
    watcher_->waitForFinished();
}
bool MeshPage::isProcessing() const { return watcher_->isRunning(); }
const MeshResult& MeshPage::result() const { return mesh_; }
void MeshPage::setFusedPointCloud(const QString& path) {
    fusedPath_ = path;
    useFused_->setEnabled(!isProcessing() && QFileInfo(path).isFile());
    if (input_->text().isEmpty() && !isProcessing()) input_->setText(path);
}
void MeshPage::setBusy(bool busy) {
    for (auto* w : std::initializer_list<QWidget*>{input_,browse_,useFused_,start_,voxel_,edge_,normals_,fill_,hole_,method_,closedDepth_,bottom_,bottomDirection_,bottomInset_}) w->setEnabled(!busy);
    useFused_->setEnabled(!busy && QFileInfo(fusedPath_).isFile());
    hole_->setEnabled(!busy && fill_->isChecked());
    const bool closed=method_->currentIndex()==0;
    edge_->setEnabled(!busy && !closed); closedDepth_->setEnabled(!busy && closed);
    bottom_->setEnabled(!busy && closed);
    bottomDirection_->setEnabled(!busy && closed && bottom_->isChecked());
    bottomInset_->setEnabled(!busy && closed && bottom_->isChecked());
    export_->setEnabled(!busy && mesh_.error.isEmpty() && !mesh_.triangles.isEmpty());
}
void MeshPage::startMeshing() {
    if (isProcessing()) return;
    const auto path = QFileInfo(input_->text().trimmed()).absoluteFilePath();
    if (!QFileInfo(path).isFile()) { status_->setText(QStringLiteral("请选择存在的 PLY 点云文件。")); return; }
    MeshOptions options; options.voxelMM=voxel_->value(); options.normalNeighbors=normals_->value();
    options.maximumEdgeMM=edge_->value(); options.fillHoles=fill_->isChecked(); options.maximumHoleRadiusMM=hole_->value();
    options.closedSurface=method_->currentIndex()==0; options.closedDepth=closedDepth_->value();
    options.flatBase=bottom_->isChecked(); options.bottomAxis=bottomDirection_->currentData().toInt()/2;
    options.bottomMaximum=bottomDirection_->currentData().toInt()%2!=0; options.bottomInsetMM=bottomInset_->value();
    processedPath_=path; mesh_={}; viewer_->setGroups({}); setBusy(true);
    status_->setText(QStringLiteral("正在后台计算法线、生成网格和处理孔洞……"));
    watcher_->setFuture(QtConcurrent::run([path,options] { return reconstructMesh(path,options); }));
}
void MeshPage::exportMesh() {
    if (isProcessing() || mesh_.triangles.isEmpty()) return;
    const auto suggested = QFileInfo(processedPath_).absolutePath()+QLatin1Char('/')+QFileInfo(processedPath_).completeBaseName()+QStringLiteral("_mesh.ply");
    auto path=QFileDialog::getSaveFileName(this,QStringLiteral("导出三角网格"),suggested,QStringLiteral("PLY 网格 (*.ply);;STL 网格 (*.stl)"));
    if (path.isEmpty()) return;
    if (QFileInfo(path).canonicalFilePath()==QFileInfo(processedPath_).canonicalFilePath()) {
        status_->setText(QStringLiteral("请使用新的网格文件名，保留输入点云。")); return;
    }
    try { saveMesh(path,mesh_); status_->setText(QStringLiteral("网格已导出：")+path); }
    catch (const std::exception& e) { status_->setText(QStringLiteral("导出失败：")+QString::fromLocal8Bit(e.what())); }
}
