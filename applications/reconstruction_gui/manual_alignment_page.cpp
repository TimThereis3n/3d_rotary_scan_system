#include "manual_alignment_page.h"

#include <QCheckBox>
#include <QCollator>
#include <QComboBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QGroupBox>
#include <QHeaderView>
#include <QLabel>
#include <QListWidget>
#include <QMessageBox>
#include <QPushButton>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QSplitter>
#include <QTableWidget>
#include <QTabWidget>
#include <QVBoxLayout>
#include <QtConcurrent/QtConcurrentRun>
#include <algorithm>
#include <exception>

namespace {
QString coordinates(const QVector3D& p) {
    return QStringLiteral("%1, %2, %3").arg(p.x(),0,'f',2).arg(p.y(),0,'f',2).arg(p.z(),0,'f',2);
}
QPushButton* button(const QString& text, const char* name, QBoxLayout* layout) {
    auto* b=new QPushButton(text); b->setObjectName(QString::fromLatin1(name)); layout->addWidget(b); return b;
}
}

ManualAlignmentPage::ManualAlignmentPage(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("manualAlignmentPage"));
    auto* root=new QVBoxLayout(this);
    auto* instructions=new QLabel(QStringLiteral(
        "规则物体手动对齐：导入多组点云 → 选择参考和待对齐组 → 按同一编号选择对应点 → 计算并预览 → 确认本组。\n"
        "左键选点；%1。至少 3 对不共线点，建议分散选择 4～6 对。参考固定，待对齐组移动。").arg(PointCloudViewer::navigationHelp()));
    instructions->setWordWrap(true); root->addWidget(instructions);
    auto* toolbar=new QHBoxLayout;
    import_=button(QStringLiteral("添加多组点云…"),"manualImportButton",toolbar);
    restore_=button(QStringLiteral("打开对齐工程…"),"manualRestoreButton",toolbar);
    save_=button(QStringLiteral("保存对齐工程…"),"manualSaveButton",toolbar);
    exportFormat_=new QComboBox(this); exportFormat_->setObjectName(QStringLiteral("manualExportFormat"));
    exportFormat_->setToolTip(QStringLiteral("导出点云格式"));
    for(const auto& format:pointCloudFormats()) exportFormat_->addItem(format.toUpper(),format);
    toolbar->addWidget(exportFormat_);
    export_=button(QStringLiteral("导出已确认点云…"),"manualExportButton",toolbar);
    toolbar->addStretch(); root->addLayout(toolbar);
    progress_=new QLabel; progress_->setObjectName("manualProgress"); root->addWidget(progress_);

    auto* splitter=new QSplitter; root->addWidget(splitter,1);
    auto* controls=new QWidget; auto* left=new QVBoxLayout(controls); left->setContentsMargins(0,0,0,0);
    auto* scroll=new QScrollArea; scroll->setWidgetResizable(true); scroll->setMinimumWidth(300);
    scroll->setWidget(controls); splitter->addWidget(scroll);
    left->addWidget(new QLabel(QStringLiteral("点云组与完成状态（第一组默认为基准）")));
    clouds_=new QListWidget; clouds_->setObjectName("manualCloudList"); clouds_->setMinimumHeight(120); left->addWidget(clouds_,1);
    auto* cloudActions=new QHBoxLayout;
    base_=button(QStringLiteral("设为基准"),"manualSetBaseButton",cloudActions);
    undo_=button(QStringLiteral("撤销最近一组"),"manualUndoButton",cloudActions);
    clearSession_=button(QStringLiteral("清空工程"),"manualClearSessionButton",cloudActions); left->addLayout(cloudActions);
    left->addWidget(new QLabel(QStringLiteral("参考组（固定）")));
    referenceCombo_=new QComboBox; referenceCombo_->setObjectName("manualReferenceCombo"); left->addWidget(referenceCombo_);
    left->addWidget(new QLabel(QStringLiteral("待对齐组（移动）")));
    movingCombo_=new QComboBox; movingCombo_->setObjectName("manualMovingCombo"); left->addWidget(movingCombo_);
    left->addWidget(new QLabel(QStringLiteral("对应点：选中一行可重选；两侧补齐后自动进入下一行")));
    pairsTable_=new QTableWidget(0,4); pairsTable_->setObjectName("manualPairsTable");
    pairsTable_->setHorizontalHeaderLabels({QStringLiteral("编号"),QStringLiteral("参考"),QStringLiteral("待对齐"),QStringLiteral("残差 mm")});
    pairsTable_->setSelectionBehavior(QAbstractItemView::SelectRows);
    pairsTable_->setSelectionMode(QAbstractItemView::SingleSelection);
    pairsTable_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    pairsTable_->verticalHeader()->hide(); pairsTable_->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    pairsTable_->setMinimumHeight(150); left->addWidget(pairsTable_,1);
    auto* pairActions=new QHBoxLayout;
    addPair_=button(QStringLiteral("增加点对"),"manualAddPairButton",pairActions);
    deletePair_=button(QStringLiteral("删除选中点对"),"manualDeletePairButton",pairActions);
    clearPairs_=button(QStringLiteral("清空点对"),"manualClearPairsButton",pairActions); left->addLayout(pairActions);
    fitInfo_=new QLabel(QStringLiteral("尚未计算")); fitInfo_->setObjectName("manualFitInfo"); fitInfo_->setWordWrap(true); left->addWidget(fitInfo_);
    auto* warning=new QLabel(QStringLiteral("立方体请对应同一个角及相同面，可借助纹理或临时标记辨认；选错对称角也可能得到很小的残差。完全无特征的球无法仅凭几何确定旋转。"));
    warning->setWordWrap(true); left->addWidget(warning);
    // Keep the primary actions visible even if the control panel must scroll.
    auto* right=new QWidget; auto* main=new QVBoxLayout(right); main->setContentsMargins(0,0,0,0); splitter->addWidget(right);
    auto* displayActions=new QHBoxLayout;
    auto* reset=button(QStringLiteral("重置视图"),"manualResetViewButton",displayActions);
    auto* front=button(QStringLiteral("正视"),"manualFrontButton",displayActions);
    auto* side=button(QStringLiteral("侧视"),"manualSideButton",displayActions);
    auto* top=button(QStringLiteral("俯视"),"manualTopButton",displayActions);
    auto* colors=new QComboBox;
    colors->addItems({QStringLiteral("深度着色"),QStringLiteral("原始 RGB"),QStringLiteral("单色")});
    colors->setToolTip(QStringLiteral("深度着色便于辨认表面起伏；有颜色的点云可选择原始 RGB"));
    displayActions->addWidget(colors);
    displayActions->addStretch();
    main->addLayout(displayActions);
    views_=new QTabWidget; views_->setObjectName("manualViews"); main->addWidget(views_,1);
    auto* picking=new QWidget; auto* pickingLayout=new QHBoxLayout(picking); pickingLayout->setContentsMargins(0,0,0,0);
    auto* panes=new QSplitter; pickingLayout->addWidget(panes);
    auto makePane=[&](const QString& title, const char* name, PointCloudViewer*& viewer) {
        auto* pane=new QGroupBox(title); auto* layout=new QVBoxLayout(pane);
        viewer=new PointCloudViewer; viewer->setObjectName(QString::fromLatin1(name));
        viewer->setMinimumSize(220,240); viewer->setPickingEnabled(true); viewer->setColorMode(0);
        viewer->setPointSize(1);
        layout->addWidget(viewer); panes->addWidget(pane);
    };
    makePane(QStringLiteral("参考（固定／统一基准坐标）"),"manualReferenceViewer",referenceView_);
    makePane(QStringLiteral("待对齐组（原始坐标）"),"manualSourceViewer",sourceView_);
    views_->addTab(picking,QStringLiteral("选择对应点"));
    resultView_=new PointCloudViewer; resultView_->setObjectName("manualResultViewer"); resultView_->setColorMode(1);
    resultView_->setPointSize(1);
    views_->addTab(resultView_,QStringLiteral("叠加预览"));
    auto* results=new QHBoxLayout;
    calculate_=button(QStringLiteral("计算对齐并预览"),"manualCalculateButton",results);
    confirm_=button(QStringLiteral("确认本组并继续下一组"),"manualConfirmButton",results);
    auto* overview=button(QStringLiteral("查看全部已确认组"),"manualOverviewButton",results);
    main->addLayout(results);
    status_=new QLabel; status_->setObjectName("manualStatus"); status_->setWordWrap(true); main->addWidget(status_);
    splitter->setStretchFactor(0,0); splitter->setStretchFactor(1,1); splitter->setSizes({340,950});
    watcher_=new QFutureWatcher<ManualAlignmentWork>(this);
    connect(watcher_,&QFutureWatcher<ManualAlignmentWork>::finished,this,&ManualAlignmentPage::finishWork);
    connect(import_,&QPushButton::clicked,this,&ManualAlignmentPage::chooseClouds);
    connect(restore_,&QPushButton::clicked,this,[this] {
        const auto path=QFileDialog::getOpenFileName(this,QStringLiteral("打开手动对齐工程"),{},QStringLiteral("对齐工程 (*.json)"));
        if (!path.isEmpty() && (session_.clouds.isEmpty() || QMessageBox::question(this,QStringLiteral("替换当前工程"),
            QStringLiteral("打开的工程将替换当前工作区，请先保存需要保留的进度。继续？"))==QMessageBox::Yes)) openProject(path);
    });
    connect(save_,&QPushButton::clicked,this,[this] {
        const auto path=QFileDialog::getSaveFileName(this,QStringLiteral("保存已确认对齐进度"),"alignment_project.json",QStringLiteral("对齐工程 (*.json)"));
        if (!path.isEmpty()) saveProject(path);
    });
    connect(export_,&QPushButton::clicked,this,[this] {
        const auto path=QFileDialog::getExistingDirectory(this,QStringLiteral("选择导出父目录（将创建新的结果子目录）"));
        if (!path.isEmpty()) exportAligned(path);
    });
    connect(movingCombo_,&QComboBox::currentIndexChanged,this,[this] { updateMoving(); });
    connect(referenceCombo_,&QComboBox::currentIndexChanged,this,[this] { updateReference(); });
    connect(clouds_,&QListWidget::itemDoubleClicked,this,[this](QListWidgetItem* item) {
        const int index=clouds_->row(item);
        if (session_.clouds[index].aligned) referenceCombo_->setCurrentIndex(referenceCombo_->findData(index));
        else movingCombo_->setCurrentIndex(movingCombo_->findData(index));
    });
    connect(base_,&QPushButton::clicked,this,[this] {
        const int index=clouds_->currentRow();
        if (busy_ || !session_.steps.isEmpty() || index<0 || index>=session_.clouds.size()) return;
        session_.clouds[0].aligned=false; session_.clouds.swapItemsAt(0,index); session_.clouds[0].aligned=true;
        rebuildCloudControls(); setMessage(QStringLiteral("基准已修改；整个工程使用该组的原始坐标系"));
    });
    connect(undo_,&QPushButton::clicked,this,[this] {
        const int index=session_.undo(); rebuildCloudControls(index); showAligned();
        setMessage(QStringLiteral("已撤销最近确认的一组，其原始点云保持不变"));
    });
    connect(clearSession_,&QPushButton::clicked,this,[this] {
        if (QMessageBox::question(this,QStringLiteral("清空当前对齐工程"),QStringLiteral("仅清空工作区，不删除文件。请先保存需要保留的进度。继续？"))!=QMessageBox::Yes) return;
        session_={}; rebuildCloudControls(); showAligned(); setMessage(QStringLiteral("工作区已清空"));
    });
    connect(addPair_,&QPushButton::clicked,this,[this] {
        pairs_.push_back({}); invalidateFit(); updatePairTable(); pairsTable_->selectRow(int(pairs_.size()-1));
    });
    connect(deletePair_,&QPushButton::clicked,this,[this] {
        const int row=pairsTable_->currentRow(); if (row<0 || row>=pairs_.size()) return;
        pairs_.removeAt(row); invalidateFit(); updatePairTable(); updateMarkers();
    });
    connect(clearPairs_,&QPushButton::clicked,this,[this] { pairs_.clear(); invalidateFit(); updatePairTable(); updateMarkers(); });
    connect(sourceView_,&PointCloudViewer::pointPicked,this,[this](QVector3D p) { pickLandmark(true,p); });
    connect(referenceView_,&PointCloudViewer::pointPicked,this,[this](QVector3D p) { pickLandmark(false,p); });
    connect(calculate_,&QPushButton::clicked,this,&ManualAlignmentPage::calculate);
    connect(confirm_,&QPushButton::clicked,this,&ManualAlignmentPage::confirm);
    connect(overview,&QPushButton::clicked,this,&ManualAlignmentPage::showAligned);
    connect(reset,&QPushButton::clicked,this,[this] { for (auto* v : {sourceView_,referenceView_,resultView_}) v->resetView(); });
    for (auto entry : {qMakePair(front,0),qMakePair(side,1),qMakePair(top,2)})
        connect(entry.first,&QPushButton::clicked,this,[this,view=entry.second] {
            for (auto* v : {sourceView_,referenceView_,resultView_}) v->setPresetView(view);
        });
    connect(colors,&QComboBox::currentIndexChanged,this,[this](int index) {
        for (auto* v : {sourceView_,referenceView_}) v->setColorMode(index==0 ? 0 : index==1 ? 2 : 3);
    });
    rebuildCloudControls(); setMessage(QStringLiteral("可一次选择 24 组或更多点云；建议使用逐组粗配准点云或局部后处理点云。保存工程记录已确认组，未确认点对不保存。"));
}

ManualAlignmentPage::~ManualAlignmentPage() { watcher_->waitForFinished(); }
void ManualAlignmentPage::setMessage(const QString& message, bool error) {
    status_->setText(message); status_->setStyleSheet(error ? QStringLiteral("color:#b3261e") : QString());
}
void ManualAlignmentPage::chooseClouds() {
    auto paths=QFileDialog::getOpenFileNames(this,QStringLiteral("选择多组点云（Ctrl / Shift 多选）"),{},pointCloudOpenFilter());
    if (!paths.isEmpty()) {
        QCollator collator; collator.setNumericMode(true);
        std::sort(paths.begin(),paths.end(),[&](const QString& a,const QString& b) { return collator.compare(a,b)<0; });
        importClouds(paths);
    }
}
void ManualAlignmentPage::importClouds(const QStringList& paths) {
    if (busy_ || paths.isEmpty()) return;
    busy_=true; updateButtons(); setMessage(QStringLiteral("正在后台加载并校验点云…"));
    const auto current=session_;
    watcher_->setFuture(QtConcurrent::run([current,paths] {
        ManualAlignmentWork work; work.session=current;
        try {
            int added=0;
            for (const auto& path : paths) {
                const auto canonical=QFileInfo(path).canonicalFilePath();
                bool exists=false;
                for (const auto& cloud : work.session.clouds) if (cloud.path.compare(canonical,Qt::CaseInsensitive)==0) exists=true;
                if (exists) continue;
                auto cloud=loadManualAlignmentCloud(path); cloud.aligned=work.session.clouds.isEmpty();
                work.session.clouds.push_back(std::move(cloud)); ++added;
            }
            work.replaceSession=added>0;
            work.message=QStringLiteral("已添加 %1 组；重复文件已跳过。请为同一角点选择对应编号。导入保持文件原始坐标，不读取 scan_run 的 ICP 位姿。").arg(added);
        } catch (const std::exception& e) { work.error=QString::fromUtf8(e.what()); work.replaceSession=false; }
        return work;
    }));
}
void ManualAlignmentPage::openProject(const QString& path) {
    if (busy_) return;
    busy_=true; updateButtons(); setMessage(QStringLiteral("正在校验原始点云并恢复工程…"));
    watcher_->setFuture(QtConcurrent::run([path] {
        ManualAlignmentWork work;
        try { work.session=loadManualAlignmentProject(path); work.replaceSession=true; work.message=QStringLiteral("已恢复已确认的对齐进度，可继续剩余组"); }
        catch (const std::exception& e) { work.error=QString::fromUtf8(e.what()); }
        return work;
    }));
}
void ManualAlignmentPage::saveProject(const QString& path) {
    if (busy_) return;
    try { saveManualAlignmentProject(session_,path); setMessage(QStringLiteral("已保存 %1/%2 组进度：%3；未确认的点对不保存，请保留原始点云。")
        .arg(session_.alignedCount()).arg(session_.clouds.size()).arg(path)); }
    catch (const std::exception& e) { setMessage(QString::fromUtf8(e.what()),true); }
}
void ManualAlignmentPage::exportAligned(const QString& parent) {
    if (busy_ || session_.alignedCount()<2) return;
    busy_=true; updateButtons(); setMessage(QStringLiteral("正在导出已确认组、合并点云和对齐工程…"));
    const auto current=session_;
    const auto format=exportFormat_->currentData().toString();
    watcher_->setFuture(QtConcurrent::run([current,parent,format] {
        ManualAlignmentWork work;
        try { work.message=QStringLiteral("已导出 %1/%2 组：%3。合并文件仅叠加已确认点云，未做体素融合或网格化。")
            .arg(current.alignedCount()).arg(current.clouds.size()).arg(exportManualAlignmentSession(current,parent,format)); }
        catch (const std::exception& e) { work.error=QString::fromUtf8(e.what()); }
        return work;
    }));
}
void ManualAlignmentPage::finishWork() {
    const auto work=watcher_->result(); busy_=false;
    if (work.error.isEmpty() && work.replaceSession) { session_=work.session; rebuildCloudControls(); showAligned(); views_->setCurrentIndex(0); }
    updateButtons(); setMessage(work.error.isEmpty() ? work.message : work.error,!work.error.isEmpty());
}
void ManualAlignmentPage::rebuildCloudControls(int preferredSource) {
    const QSignalBlocker a(movingCombo_), b(referenceCombo_);
    clouds_->clear(); movingCombo_->clear(); referenceCombo_->clear();
    referenceCombo_->addItem(QStringLiteral("全部已对齐组（统一基准）"),-1);
    for (qsizetype i=0;i<session_.clouds.size();++i) {
        const auto& cloud=session_.clouds[i];
        const auto name=QStringLiteral("%1 · %2").arg(i+1,3,10,QChar('0')).arg(QFileInfo(cloud.path).fileName());
        const auto state=i==0 ? QStringLiteral("基准") : cloud.aligned ? QStringLiteral("已确认") : QStringLiteral("待对齐");
        auto* item=new QListWidgetItem(QStringLiteral("[%1] %2").arg(state,name),clouds_); item->setToolTip(cloud.path);
        if (cloud.aligned) referenceCombo_->addItem(name,int(i)); else movingCombo_->addItem(name,int(i));
    }
    const int selected=movingCombo_->findData(preferredSource);
    if (selected>=0) movingCombo_->setCurrentIndex(selected);
    moving_=-1; reference_=-1; pairs_.clear(); invalidateFit(); updatePairTable();
    updateMoving(); updateReference(); updateButtons();
}
void ManualAlignmentPage::updateMoving() {
    moving_=movingCombo_->currentIndex()<0 ? -1 : movingCombo_->currentData().toInt();
    pairs_.clear(); invalidateFit(); updatePairTable(); updateMarkers();
    if (moving_>=0) sourceView_->setGroups({session_.clouds[moving_].data}); else sourceView_->setGroups({});
    views_->setCurrentIndex(0); updateButtons();
}
void ManualAlignmentPage::updateReference() {
    reference_=referenceCombo_->currentData().toInt();
    // Every confirmed reference is already in the same base frame. Keep
    // selected correspondences when viewing a different confirmed group.
    invalidateFit(); updatePairTable();
    QVector<PointCloudGroupData> groups; QSet<int> visible;
    for (qsizetype i=0;i<session_.clouds.size();++i) if (session_.clouds[i].aligned && (reference_<0 || i==reference_)) {
        visible.insert(int(groups.size())); groups.push_back(transformedManualCloud(session_.clouds[i],session_.clouds[i].sourceToBase));
    }
    referenceView_->setGroups(groups); referenceView_->setVisibleGroups(visible); referenceView_->resetView();
    updateMarkers(); views_->setCurrentIndex(0); updateButtons();
}
void ManualAlignmentPage::updateButtons() {
    const bool loaded=!session_.clouds.isEmpty();
    import_->setEnabled(!busy_); restore_->setEnabled(!busy_); save_->setEnabled(!busy_ && loaded);
    export_->setEnabled(!busy_ && session_.alignedCount()>1); clearSession_->setEnabled(!busy_ && loaded);
    base_->setEnabled(!busy_ && loaded && session_.steps.isEmpty()); undo_->setEnabled(!busy_ && !session_.steps.isEmpty());
    movingCombo_->setEnabled(!busy_); referenceCombo_->setEnabled(!busy_); clouds_->setEnabled(!busy_);
    const bool canPick=!busy_ && moving_>=0;
    for (auto* b : {addPair_,deletePair_,clearPairs_}) b->setEnabled(canPick);
    pairsTable_->setEnabled(canPick); sourceView_->setPickingEnabled(canPick); referenceView_->setPickingEnabled(canPick);
    calculate_->setEnabled(canPick && pairs_.size()>=3); confirm_->setEnabled(canPick && fitted_);
    progress_->setText(QStringLiteral("已确认（含基准） %1 / %2 组　｜　剩余 %3 组　｜　源文件保持不变")
        .arg(session_.alignedCount()).arg(session_.clouds.size()).arg(session_.clouds.size()-session_.alignedCount()));
}
void ManualAlignmentPage::invalidateFit() {
    fitted_=false; fit_={}; fitInfo_->setText(QStringLiteral("尚未计算；选点或切换点云后需重新计算"));
    resultView_->setGroups({}); updateButtons();
}
void ManualAlignmentPage::updatePairTable() {
    const int selected=pairsTable_->currentRow();
    pairsTable_->setRowCount(int(pairs_.size()));
    for (qsizetype i=0;i<pairs_.size();++i) {
        const auto& p=pairs_[i];
        const QStringList cells={QString::number(i+1),p.hasTarget ? QStringLiteral("已选") : QStringLiteral("待选"),
            p.hasSource ? QStringLiteral("已选") : QStringLiteral("待选"),
            fitted_ ? QString::number(fit_.residuals.value(i), 'f',3) : QStringLiteral("—")};
        for (int j=0;j<4;++j) {
            auto* item=new QTableWidgetItem(cells[j]); item->setTextAlignment(Qt::AlignCenter);
            if (j==1 && p.hasTarget) item->setToolTip(coordinates(p.target));
            if (j==2 && p.hasSource) item->setToolTip(coordinates(p.source));
            pairsTable_->setItem(int(i),j,item);
        }
    }
    if (selected>=0 && selected<pairs_.size()) pairsTable_->selectRow(selected);
    updateButtons();
}
void ManualAlignmentPage::updateMarkers() {
    QVector<QVector3D> source,target; QVector<int> sourceNumbers,targetNumbers;
    for (qsizetype i=0;i<pairs_.size();++i) {
        if (pairs_[i].hasSource) { source.push_back(pairs_[i].source); sourceNumbers.push_back(int(i+1)); }
        if (pairs_[i].hasTarget) { target.push_back(pairs_[i].target); targetNumbers.push_back(int(i+1)); }
    }
    sourceView_->setLandmarks(source,sourceNumbers); referenceView_->setLandmarks(target,targetNumbers);
}
void ManualAlignmentPage::pickLandmark(bool source, const QVector3D& point) {
    if (busy_ || moving_<0) return;
    int row=pairsTable_->currentRow();
    if (row<0 || row>=pairs_.size()) { pairs_.push_back({}); row=int(pairs_.size()-1); }
    auto& pair=pairs_[row];
    if (source) { pair.source=point; pair.hasSource=true; } else { pair.target=point; pair.hasTarget=true; }
    const bool complete=pair.hasSource && pair.hasTarget;
    invalidateFit(); updatePairTable(); updateMarkers();
    if (complete) {
        // No trailing empty row: clear selection and create the next pair only
        // when the user actually picks its first point.
        pairsTable_->clearSelection(); pairsTable_->setCurrentCell(-1,-1);
        setMessage(QStringLiteral("第 %1 对已补齐。继续选下一对，或选中已有行重选；至少 3 对后可计算。").arg(row+1));
    } else { pairsTable_->selectRow(row); setMessage(QStringLiteral("请在另一侧选择第 %1 个相同特征点").arg(row+1)); }
}
void ManualAlignmentPage::calculate() {
    if (busy_ || moving_<0) return;
    try {
        fit_=solveManualAlignment(pairs_); fitted_=true;
        QVector<PointCloudGroupData> groups;
        for (qsizetype i=0;i<session_.clouds.size();++i) if (session_.clouds[i].aligned && (reference_<0 || i==reference_)) {
            auto cloud=transformedManualCloud(session_.clouds[i],session_.clouds[i].sourceToBase);
            cloud.colors.fill(qRgb(70,169,226),cloud.points.size()); cloud.hasColor=true; groups.push_back(std::move(cloud));
        }
        auto source=transformedManualCloud(session_.clouds[moving_],fit_.sourceToBase);
        source.colors.fill(qRgb(244,151,48),source.points.size()); source.hasColor=true; groups.push_back(std::move(source));
        QSet<int> visible; for (qsizetype i=0;i<groups.size();++i) visible.insert(int(i));
        resultView_->setColorMode(2); resultView_->setGroups(groups); resultView_->setVisibleGroups(visible); resultView_->resetView();
        fitInfo_->setText(QStringLiteral("%1 对点　RMS %2 mm　最大残差 %3 mm\n仅旋转和平移，不改变尺度。残差只反映所选点对，需检查整体叠加。")
            .arg(pairs_.size()).arg(fit_.rms,0,'f',3).arg(fit_.maximum,0,'f',3));
        updatePairTable(); views_->setCurrentIndex(1); updateButtons();
        setMessage(QStringLiteral("蓝色：参考；橙色：待对齐组。检查角、棱和面的对应关系；满意后点击“确认本组并继续下一组”。"));
    } catch (const std::exception& e) { invalidateFit(); updatePairTable(); setMessage(QString::fromUtf8(e.what()),true); }
}
void ManualAlignmentPage::confirm() {
    if (busy_ || !fitted_ || moving_<0) return;
    try {
        session_.accept(moving_,reference_,pairs_); rebuildCloudControls(); showAligned();
        if (moving_>=0) { views_->setCurrentIndex(0); setMessage(QStringLiteral("本组已加入参考集合。下一组已选中，可继续选点；请按需保存工程。")); }
        else setMessage(QStringLiteral("全部组已确认。可保存工程，或导出逐组对齐点云和合并点云。"));
    } catch (const std::exception& e) { setMessage(QString::fromUtf8(e.what()),true); }
}
void ManualAlignmentPage::showAligned() {
    if (busy_) return;
    if (fitted_) {
        invalidateFit(); updatePairTable();
        setMessage(QStringLiteral("当前仅显示已确认组；待对齐组需重新计算后确认。"));
    }
    QVector<PointCloudGroupData> groups; QSet<int> visible;
    for (const auto& cloud : session_.clouds) if (cloud.aligned) {
        visible.insert(int(groups.size())); groups.push_back(transformedManualCloud(cloud,cloud.sourceToBase));
    }
    resultView_->setColorMode(1); resultView_->setGroups(groups); resultView_->setVisibleGroups(visible); resultView_->resetView();
    views_->setCurrentIndex(1);
}
