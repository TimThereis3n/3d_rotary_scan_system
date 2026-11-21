#include "manual_alignment.h"
#include "manual_alignment_page.h"

#include <Eigen/Geometry>
#include <QApplication>
#include <QComboBox>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QMouseEvent>
#include <QPushButton>
#include <QTableWidget>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QThread>
#include <QTextStream>
#include <functional>
#include <iostream>
#include <stdexcept>

namespace {
void check(bool condition,const char* message) { if (!condition) throw std::runtime_error(message); }
void fails(const std::function<void()>& operation) {
    bool rejected=false; try { operation(); } catch (const std::exception&) { rejected=true; }
    check(rejected,"invalid operation must be rejected");
}
void waitFor(const std::function<bool()>& condition) {
    QElapsedTimer timer; timer.start();
    while (!condition() && timer.elapsed()<30000) { QApplication::processEvents(); QThread::msleep(5); }
    check(condition(),"asynchronous UI timeout");
}
QVector3D moved(const QVector3D& point,const Eigen::Matrix4d& pose) {
    const Eigen::Vector3d p=pose.topLeftCorner<3,3>()*Eigen::Vector3d(point.x(),point.y(),point.z())+pose.topRightCorner<3,1>();
    return {float(p.x()),float(p.y()),float(p.z())};
}
void writeCloud(const QString& path,const QVector<QVector3D>& points) {
    QFile file(path); check(file.open(QIODevice::WriteOnly|QIODevice::Text),"write fixture");
    QTextStream out(&file); out.setRealNumberPrecision(9);
    out<<"ply\nformat ascii 1.0\nelement vertex "<<points.size()<<"\nproperty float x\nproperty float y\nproperty float z\n"
        "property uchar red\nproperty uchar green\nproperty uchar blue\nend_header\n";
    for (const auto& p : points) out<<p.x()<<' '<<p.y()<<' '<<p.z()<<" 40 180 220\n";
}
QVector<ManualLandmarkPair> correspondences(const PointCloudGroupData& source,const PointCloudGroupData& target) {
    QVector<ManualLandmarkPair> pairs;
    for (int i : {0,1,2,4}) pairs.push_back({source.points[i],target.points[i],true,true});
    return pairs;
}
void verifyMeasuredCloud(const QString& path,const QString& screenshot) {
    QTemporaryDir temporary; check(temporary.isValid(),"measured-cloud temporary directory");
    const auto measured=loadManualAlignmentCloud(path);
    Eigen::Matrix4d pose=Eigen::Matrix4d::Identity();
    pose.topLeftCorner<3,3>()=Eigen::AngleAxisd(.38,Eigen::Vector3d(1,2,3).normalized()).toRotationMatrix();
    pose.topRightCorner<3,1>()=Eigen::Vector3d(13,-7,21);
    const auto displaced=transformedManualCloud(measured,pose);
    const auto displacedPath=temporary.filePath("moving_measured_cloud.ply");
    writeCloud(displacedPath,displaced.points);
    ManualAlignmentPage page; page.resize(1450,850); page.show();
    auto* import=page.findChild<QPushButton*>("manualImportButton");
    page.importClouds({path,displacedPath}); waitFor([&] { return import->isEnabled(); });
    check(page.session().clouds.size()==2,"load full measured clouds into page");
    const auto& points=measured.data.points;
    // Select widely separated actual measured vertices for a known-transform
    // regression. This does not claim physical correspondence validation.
    QVector<qsizetype> indices{0};
    auto farthest=[&](const std::function<double(qsizetype)>& score) {
        double best=-1; qsizetype index=0;
        for (qsizetype i=0;i<points.size();++i) { const double value=score(i); if (value>best) { best=value; index=i; } }
        return index;
    };
    indices.push_back(farthest([&](qsizetype i) { return double((points[i]-points[0]).lengthSquared()); }));
    const auto line=points[indices[1]]-points[0];
    indices.push_back(farthest([&](qsizetype i) { return double(QVector3D::crossProduct(line,points[i]-points[0]).lengthSquared()); }));
    const auto normal=QVector3D::crossProduct(line,points[indices[2]]-points[0]).normalized();
    indices.push_back(farthest([&](qsizetype i) { return std::abs(double(QVector3D::dotProduct(normal,points[i]-points[0]))); }));
    auto* source=page.findChild<PointCloudViewer*>("manualSourceViewer");
    auto* reference=page.findChild<PointCloudViewer*>("manualReferenceViewer");
    waitFor([&] { return source->renderingReady() && reference->renderingReady(); });
    for (auto index : indices) {
        source->pointPicked(page.session().clouds[1].data.points[index]); reference->pointPicked(points[index]);
    }
    check(source->landmarkCount()==4 && reference->landmarkCount()==4,"measured landmark state survives pair advancement");
    source->grabFramebuffer().save(screenshot+"-source.png"); reference->grabFramebuffer();
    QApplication::processEvents(); check(page.grab().save(screenshot+"-picking.png"),"measured selection screenshot");
    page.findChild<QPushButton*>("manualCalculateButton")->click();
    auto* confirm=page.findChild<QPushButton*>("manualConfirmButton"); check(confirm->isEnabled(),"measured fit preview");
    QApplication::processEvents(); check(page.grab().save(screenshot+"-overlay.png"),"measured overlay screenshot");
    confirm->click();
    check(page.session().alignedCount()==2,"measured confirmation");
    const auto transformed=transformedManualCloud(page.session().clouds[1],page.session().clouds[1].sourceToBase);
    double maximum=0;
    for (qsizetype i=0;i<points.size();++i) maximum=qMax(maximum,double((transformed.points[i]-points[i]).length()));
    check(maximum<.001,"full measured cloud transforms exactly once");
    const auto output=exportManualAlignmentSession(page.session(),temporary.path());
    check(loadPlyPointCloud(output+"/manual_merged.ply").points.size()==points.size()*2,"full measured export count");
    std::cout<<"Measured cloud known-transform regression passed: "<<points.size()<<" points, maximum error "<<maximum<<" mm.\n";
}
}

int main(int argc,char* argv[]) {
    try {
        QApplication app(argc,argv);
        if (argc>3 && QByteArray(argv[1])=="--real-cloud") {
            verifyMeasuredCloud(QString::fromLocal8Bit(argv[2]),QString::fromLocal8Bit(argv[3])); return 0;
        }
        const bool render=argc>1 && QByteArray(argv[1])=="--render";
        QTemporaryDir temporary; check(temporary.isValid(),"temporary directory");
        QVector<QVector3D> cube;
        for (int i=0;i<8;++i) cube.push_back({i&1 ? 10.f:-10.f,i&2 ? 10.f:-10.f,i&4 ? 10.f:-10.f});
        QStringList paths; QVector<Eigen::Matrix4d> expected;
        ManualAlignmentSession session;
        for (int i=0;i<24;++i) {
            Eigen::Matrix4d pose=Eigen::Matrix4d::Identity();
            pose.topLeftCorner<3,3>()=(Eigen::AngleAxisd(i*.17,Eigen::Vector3d(1,2,3).normalized())*
                Eigen::AngleAxisd(i*.03,Eigen::Vector3d::UnitX())).toRotationMatrix();
            pose.topRightCorner<3,1>()=Eigen::Vector3d(i*3.1,-i*2.2,i*1.7);
            expected.push_back(pose.inverse());
            QVector<QVector3D> local; for (const auto& p : cube) local.push_back(moved(p,pose));
            const auto path=temporary.filePath(QStringLiteral("group_%1.ply").arg(i+1,3,10,QChar('0')));
            writeCloud(path,local); paths.push_back(path); session.clouds.push_back(loadManualAlignmentCloud(path));
        }
        session.clouds[0].aligned=true;
        for (int i=1;i<24;++i) {
            // Use the preceding confirmed cloud as reference, in the base
            // frame. This catches accidental repeated initial transforms.
            const auto reference=transformedManualCloud(session.clouds[i-1],session.clouds[i-1].sourceToBase);
            const auto original=session.clouds[i].data.points;
            session.accept(i,i-1,correspondences(session.clouds[i].data,reference));
            check((session.clouds[i].sourceToBase-expected[i]).cwiseAbs().maxCoeff()<2e-4,"24-group absolute transform direction/accumulation");
            check(session.clouds[i].data.points==original,"source data must not be modified");
            check(session.steps.back().fit.rms<1e-4,"cube landmark residual");
            const auto transformed=transformedManualCloud(session.clouds[i],session.clouds[i].sourceToBase);
            for (int j=0;j<8;++j) check((transformed.points[j]-cube[j]).length()<2e-4,"all cube corners align");
        }
        check(session.alignedCount()==24 && session.steps.size()==23,"all groups confirmed");
        const auto pairs=correspondences(session.clouds[1].data,session.clouds[0].data);
        fails([&] { auto p=pairs; p.resize(2); solveManualAlignment(p); });
        fails([&] { auto p=pairs; p[0].hasTarget=false; solveManualAlignment(p); });
        fails([&] { auto p=pairs; p[1]=p[0]; solveManualAlignment(p); });
        fails([&] { QVector<ManualLandmarkPair> p;
            for (int i=0;i<4;++i) p.push_back({QVector3D(float(i),0,0),QVector3D(0,float(i),0),true,true}); solveManualAlignment(p); });
        auto planar=pairs; planar[3]={session.clouds[1].data.points[3],cube[3],true,true};
        check(solveManualAlignment(planar).rms<1e-4,"noncollinear coplanar features are valid");
        auto reflected=pairs; for (auto& p : reflected) p.target.setX(-p.target.x());
        const auto reflectionFit=solveManualAlignment(reflected);
        check(std::abs(reflectionFit.sourceToBase.topLeftCorner<3,3>().determinant()-1)<1e-10 && reflectionFit.rms>1,
            "reflection must not be accepted as a perfect rigid fit");
        fails([&] { session.accept(1,0,pairs); });
        const auto project=temporary.filePath(QString::fromUtf8("对齐工程.json"));
        saveManualAlignmentProject(session,project);
        auto restored=loadManualAlignmentProject(project);
        check(restored.alignedCount()==24 && restored.steps.size()==23,"resume 24-group session");
        check(restored.undo()==23 && restored.alignedCount()==23 && !restored.clouds[23].aligned,"undo latest group only");
        fails([&] { restored.accept(23,23,pairs); });
        fails([&] { saveManualAlignmentProject(session,paths[0]); });
        const auto exported=exportManualAlignmentSession(session,temporary.path());
        const auto merged=loadPlyPointCloud(exported+"/manual_merged.ply");
        check(merged.points.size()==24*8 && merged.hasColor && qGreen(merged.colors[0])==180,"full-resolution export and RGB");
        check(loadManualAlignmentProject(exported+"/alignment_project.json").alignedCount()==24,"exported engineering file");
        for(const auto& format:{QStringLiteral("asc"),QStringLiteral("xyz"),QStringLiteral("pcd"),QStringLiteral("txt")}) {
            const auto converted=exportManualAlignmentSession(session,temporary.path(),format);
            const auto result=loadPointCloud(converted+QStringLiteral("/manual_merged.")+format);
            check(result.points==merged.points && result.colors==merged.colors,"manual export format preserves aligned coordinates and colors");
        }
        for (const auto& p : merged.points) {
            double nearest=1e9; for (const auto& c : cube) nearest=qMin(nearest,double((p-c).length()));
            check(nearest<2e-4,"merged result shares a single frame");
        }
        { QFile input(paths.back()); check(input.open(QIODevice::Append),"change fixture"); input.write("\n"); }
        fails([&] { loadManualAlignmentProject(project); });
        // Recreate unchanged inputs before exercising the actual page.
        { QFile input(paths.back()); check(input.open(QIODevice::ReadWrite),"restore fixture"); input.resize(input.size()-1); }

        ManualAlignmentPage page;
        page.resize(1450,850);
        auto* import=page.findChild<QPushButton*>("manualImportButton");
        auto* calculate=page.findChild<QPushButton*>("manualCalculateButton");
        auto* confirm=page.findChild<QPushButton*>("manualConfirmButton");
        auto* source=page.findChild<PointCloudViewer*>("manualSourceViewer");
        auto* reference=page.findChild<PointCloudViewer*>("manualReferenceViewer");
        auto* table=page.findChild<QTableWidget*>("manualPairsTable");
        auto* views=page.findChild<QTabWidget*>("manualViews");
        check(import && calculate && confirm && source && reference && table && views,"manual UI controls");
        page.importClouds(paths); check(!import->isEnabled(),"async import disables changes");
        waitFor([&] { return import->isEnabled(); });
        check(page.session().clouds.size()==24 && page.session().alignedCount()==1,"multi-import baseline only");
        page.importClouds({paths[0]}); waitFor([&] { return import->isEnabled(); });
        check(page.session().clouds.size()==24,"duplicate import ignored");
        if (render) {
            page.show(); waitFor([&] { return reference->renderingReady() && source->renderingReady(); });
            check(reference->renderingError().isEmpty(),"reference OpenGL ready");
            // A hidden back vertex shares its screen location with a front
            // vertex: the picker must return the visible surface.
            PointCloudViewer picking; picking.resize(500,500); picking.show();
            PointCloudGroupData overlap; overlap.points={{0,0,0},{0,0,10},{10,10,5}};
            picking.setGroups({overlap}); picking.setPickingEnabled(true);
            waitFor([&] { return picking.renderingReady(); });
            picking.resetView(); bool visible=false;
            const auto pixel=picking.projectPoint({0,0,0},&visible); QVector3D point;
            check(visible && picking.pickPoint(pixel,point) && point==QVector3D(0,0,0),"frontmost pick avoids hidden back points");
            check(!picking.pickPoint(QPointF(-20,-20),point),"empty/outside picking");
            bool emitted=false; QObject::connect(&picking,&PointCloudViewer::pointPicked,[&](QVector3D p) { emitted=p==QVector3D(0,0,0); });
            QMouseEvent press(QEvent::MouseButtonPress,pixel,pixel,Qt::LeftButton,Qt::LeftButton,Qt::NoModifier);
            QApplication::sendEvent(&picking,&press); check(emitted,"left-click invokes picking signal");
            picking.setLandmarks({QVector3D(0,0,0)},{1});
            const auto annotated=picking.grabFramebuffer(); int orange=0;
            for (int y=0;y<annotated.height();++y) for (int x=0;x<annotated.width();++x) {
                const auto color=annotated.pixelColor(x,y);
                if (color.red()>200 && color.green()>90 && color.green()<210 && color.blue()<90) ++orange;
            }
            check(orange>20,"selected landmark marker is visible in actual OpenGL framebuffer");
            picking.close();
        }
        for (int i : {0,1,2,4}) {
            source->pointPicked(page.session().clouds[1].data.points[i]);
            reference->pointPicked(page.session().clouds[0].data.points[i]);
        }
        check(table->rowCount()==4 && calculate->isEnabled(),"point pairs advance without empty trailing rows");
        check(source->landmarkCount()==4 && reference->landmarkCount()==4,"pair markers retained on both views");
        auto* referenceCombo=page.findChild<QComboBox*>("manualReferenceCombo");
        referenceCombo->setCurrentIndex(referenceCombo->findData(0));
        check(table->rowCount()==4,"switching confirmed reference preserves common-frame pairs");
        if (render && argc>2) {
            QApplication::processEvents();
            check(page.grab().save(QString::fromLocal8Bit(argv[2])+"-picking.png"),"save picking screenshot");
        }
        calculate->click(); check(confirm->isEnabled() && views->currentIndex()==1,"fit enables explicit confirmation");
        if (render) {
            QApplication::processEvents();
            const auto screenshot=argc>2 ? QString::fromLocal8Bit(argv[2]) : temporary.filePath("manual_alignment.png");
            check(page.grab().save(screenshot),"save native manual alignment screenshot");
        }
        confirm->click();
        check(page.session().alignedCount()==2 && !confirm->isEnabled() && table->rowCount()==0,"confirm advances and invalidates old fit");
        auto* moving=page.findChild<QComboBox*>("manualMovingCombo");
        check(moving->currentData().toInt()==2,"next unaligned group selected");
        page.findChild<QPushButton*>("manualUndoButton")->click();
        check(page.session().alignedCount()==1 && moving->currentData().toInt()==1,"UI undo returns to undone group");
        page.openProject(project); waitFor([&] { return import->isEnabled(); });
        check(page.session().alignedCount()==24 && moving->count()==0,"restore all confirmed UI groups");
        page.openProject(temporary.filePath("missing.json")); waitFor([&] { return import->isEnabled(); });
        check(page.session().alignedCount()==24,"failed restore preserves current progress");
        std::cout<<"Manual alignment tests passed: 24 groups, rigid poses, degeneracies, export, resume, undo, UI"<<(render ? ", native picking/render":"")<<".\n";
        return 0;
    } catch (const std::exception& e) { std::cerr<<e.what()<<'\n'; return 1; }
}
