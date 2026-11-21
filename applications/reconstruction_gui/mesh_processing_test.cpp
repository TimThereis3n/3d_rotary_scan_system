#include "mesh_processing.h"
#include <QCoreApplication>
#include <QDataStream>
#include <QFile>
#include <QMatrix4x4>
#include <QTemporaryDir>
#include <QTextStream>
#include <pcl/io/ply_io.h>
#include <pcl/PolygonMesh.h>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <map>

namespace {
void check(bool ok, const char* what) { if (!ok) throw std::runtime_error(what); }
MeshResult openBox() {
    MeshResult mesh;
    mesh.vertices={{0,0,0},{1,0,0},{1,1,0},{0,1,0},{0,0,1},{1,0,1},{1,1,1},{0,1,1}};
    mesh.triangles={0,2,1,0,3,2,0,1,5,0,5,4,1,2,6,1,6,5,2,3,7,2,7,6,3,0,4,3,4,7};
    return mesh;
}
void checkClosedWinding(const MeshResult& mesh) {
    std::map<quint64,std::pair<int,int>> edges;
    for(qsizetype i=0;i<mesh.triangles.size();i+=3) for(int j=0;j<3;++j) {
        const auto a=mesh.triangles[i+j],b=mesh.triangles[i+(j+1)%3];
        auto& edge=edges[(quint64(std::min(a,b))<<32)|std::max(a,b)];
        ++edge.first; edge.second+=a<b?1:-1;
    }
    for(const auto& edge:edges) check(edge.second.first==2 && edge.second.second==0,"closed mesh edges have exactly two opposite directed faces");
}
}
int main(int argc, char** argv) {
    QCoreApplication app(argc,argv);
    try {
        QTemporaryDir temp; check(temp.isValid(),"temporary directory");
        auto small=openBox(); check(meshBoundaryEdges(small)==4,"open box has four boundary edges");
        fillMeshHoles(small,.2); check(small.triangles.size()==30 && meshBoundaryEdges(small)==4,"small radius preserves large opening");
        fillMeshHoles(small,1.0); check(small.triangles.size()==36 && meshBoundaryEdges(small)==0,"fill square opening with two triangles");
        for(qsizetype i=30;i<small.triangles.size();i+=3) {
            const auto a=small.vertices[small.triangles[i]],b=small.vertices[small.triangles[i+1]],c=small.vertices[small.triangles[i+2]];
            check(QVector3D::crossProduct(b-a,c-a).z()>0,"filled triangles match boundary winding");
        }
        auto rotated=openBox(); QMatrix4x4 rotation; rotation.rotate(63,1,2,3);
        for(auto& p:rotated.vertices) p=rotation.map(p);
        fillMeshHoles(rotated,1.0);
        check(rotated.triangles.size()==36 && meshBoundaryEdges(rotated)==0,"fill arbitrary 3D plane, not only XY holes");
        auto warped=openBox(); warped.vertices[6].setZ(2);
        fillMeshHoles(warped,3);
        check(warped.triangles.size()==30,"strongly non-planar opening remains unchanged");
        auto capped=small;
        for(auto& p:capped.vertices) p*=100;
        clipAndCapMesh(capped,2,true,50);
        check(capped.baseFaces>0 && meshBoundaryEdges(capped)==0,"large base closes independently of small-hole radius");
        for(const auto& p:capped.vertices) check(p.z()<=50.0001f,"base clipping keeps chosen half-space");
        auto minimumCap=small;
        clipAndCapMesh(minimumCap,0,false,.5);
        check(minimumCap.baseFaces>0 && meshBoundaryEdges(minimumCap)==0,"minimum-axis base direction closes");
        checkClosedWinding(minimumCap);
        auto tilted=small;
        clipAndCapMesh(tilted,QVector3D(.2f,.1f,1.f),.7);
        check(tilted.baseFaces>0,"tilted plane produces a cap"); checkClosedWinding(tilted);
        for(const auto& p:tilted.vertices) check(.2*p.x()+.1*p.y()+p.z()<=.70001,"tilted cut retains intended half-space");
        // Concave L contour with an extra collinear boundary vertex. Check
        // covered area, not just zero boundary edges: overlapping caps can
        // also appear closed to an edge-count-only validator.
        MeshResult concave;
        const QVector<QVector3D> contour={{0,0,0},{2,0,0},{4,0,0},{4,1,0},{1,1,0},{1,4,0},{0,4,0}};
        for(int z=0;z<2;++z) for(auto p:contour) { p.setZ(float(z)); concave.vertices<<p; }
        const auto n=quint32(contour.size());
        for(quint32 a=0;a<n;++a) {
            const auto b=(a+1)%n; concave.triangles<<a<<b<<b+n<<a<<b+n<<a+n;
        }
        const auto sidesOnly=concave.triangles.size();
        fillMeshHoles(concave,10); checkClosedWinding(concave);
        double capArea=0;
        for(qsizetype i=sidesOnly;i<concave.triangles.size();i+=3) {
            const auto a=concave.vertices[concave.triangles[i]],b=concave.vertices[concave.triangles[i+1]],c=concave.vertices[concave.triangles[i+2]];
            const auto center=(a+b+c)/3;
            check(center.x()<=1.00001f || center.y()<=1.00001f,"cap does not bridge concave notch");
            const double area=QVector3D::crossProduct(b-a,c-a).length()/2.;
            check(area>1e-10,"cap has no degenerate triangles"); capArea+=area;
        }
        check(std::abs(capArea-14)<1e-6,"two concave caps exactly cover their polygon areas");
        clipAndCapMesh(concave,2,true,.5); checkClosedWinding(concave);
        MeshResult tube;
        constexpr quint32 tubeSides=32;
        for(int z=0;z<2;++z) for(int ring=0;ring<2;++ring) for(quint32 i=0;i<tubeSides;++i) {
            const double angle=i*6.283185307179586/tubeSides,radius=ring?1:2;
            tube.vertices<<QVector3D(float(radius*std::cos(angle)),float(radius*std::sin(angle)),float(z));
        }
        for(quint32 a=0;a<tubeSides;++a) {
            const auto b=(a+1)%tubeSides,c=a+tubeSides,d=b+tubeSides;
            const auto e=a+2*tubeSides,f=b+2*tubeSides,g=a+3*tubeSides,h=b+3*tubeSides;
            tube.triangles<<a<<b<<f<<a<<f<<e<<c<<g<<h<<c<<h<<d; // Outer and inner walls.
            tube.triangles<<a<<c<<d<<a<<d<<b<<e<<f<<h<<e<<h<<g; // Bottom and top annuli.
        }
        checkClosedWinding(tube);
        const auto tubeBefore=tube.triangles;
        bool nestedRejected=false;
        try { clipAndCapMesh(tube,2,true,.5); } catch(const std::exception&) { nestedRejected=true; }
        check(nestedRejected && tube.triangles==tubeBefore,"nested contours refuse overlapping disk caps without changing input mesh");
        MeshResult cylinder;
        constexpr int sides=300;
        for(int z=0;z<2;++z) for(int i=0;i<sides;++i) {
            const double angle=i*6.283185307179586/sides;
            cylinder.vertices.push_back(QVector3D(float(30*std::cos(angle)),float(30*std::sin(angle)),float(z*20)));
        }
        cylinder.vertices << QVector3D(0,0,0) << QVector3D(0,0,20);
        for(int i=0;i<sides;++i) {
            const quint32 a=quint32(i),b=quint32((i+1)%sides),c=a+sides,d=b+sides;
            cylinder.triangles << quint32(2*sides) << b << a << quint32(2*sides+1) << c << d << a << b << d << a << d << c;
        }
        clipAndCapMesh(cylinder,2,true,10);
        check(cylinder.baseFaces>256 && meshBoundaryEdges(cylinder)==0,"base fill handles a large contour beyond small-hole loop limit");
        const auto ply=temp.filePath("box.ply"),stl=temp.filePath(QStringLiteral("补洞网格.stl"));
        saveMesh(ply,small); saveMesh(stl,small);
        pcl::PolygonMesh saved;
        check(pcl::io::loadPLYFile(ply.toLocal8Bit().toStdString(),saved)==0,"read exported mesh PLY");
        check(saved.polygons.size()==12 && saved.cloud.width*saved.cloud.height==8,"PLY preserves vertex and face counts");
        QFile text(stl); check(text.open(QIODevice::ReadOnly),"Unicode STL path");
        check(text.readAll().count("facet normal")==12,"STL exports every triangle");
        const auto imported=loadStlMesh(stl);
        check(imported.error.isEmpty() && imported.triangles.size()==small.triangles.size(),"Unicode ASCII STL import preserves every face");
        for(qsizetype i=0;i<small.triangles.size();++i)
            check(imported.vertices[imported.triangles[i]]==small.vertices[small.triangles[i]],"STL round trip preserves coordinates and winding");
        const auto binaryPath=temp.filePath("solid-header.stl");
        { QFile file(binaryPath); check(file.open(QIODevice::WriteOnly),"write binary STL fixture");
          QByteArray header(80,' '); header.replace(0,5,"solid"); file.write(header);
          QDataStream stream(&file); stream.setByteOrder(QDataStream::LittleEndian); stream.setFloatingPointPrecision(QDataStream::SinglePrecision);
          stream<<quint32(1)<<float(0)<<float(0)<<float(1);
          for(const auto& p:{QVector3D(1,2,3),QVector3D(4,2,3),QVector3D(1,5,3)}) stream<<p.x()<<p.y()<<p.z();
          stream<<quint16(0); }
        const auto binaryMesh=loadStlMesh(binaryPath);
        check(binaryMesh.error.isEmpty() && binaryMesh.triangles.size()==3 && binaryMesh.vertices[1]==QVector3D(4,2,3),"binary STL solid header is not mistaken for ASCII");
        { QFile file(binaryPath); check(file.open(QIODevice::ReadWrite) && file.resize(133),"truncate binary fixture"); }
        check(!loadStlMesh(binaryPath).error.isEmpty(),"truncated binary STL is rejected");
        const auto invalidStl=temp.filePath("invalid.stl");
        { QFile file(invalidStl); check(file.open(QIODevice::WriteOnly),"write invalid STL fixture");
          file.write("solid invalid\nfacet normal 0 0 1\nouter loop\nvertex nan 0 0\nvertex 1 0 0\nvertex 0 1 0\nendloop\nendfacet\nendsolid invalid\n"); }
        check(!loadStlMesh(invalidStl).error.isEmpty(),"non-finite STL coordinates are rejected");
        bool rejected=false;
        try { saveMesh(temp.filePath("bad.obj"),small); } catch (const std::exception&) { rejected=true; }
        check(rejected && !QFile::exists(temp.filePath("bad.obj")),"unsupported suffix creates no file");
        auto broken=small; broken.triangles[0]=500;
        rejected=false; try { saveMesh(temp.filePath("bad.ply"),broken); } catch (const std::exception&) { rejected=true; }
        check(rejected,"invalid triangle rejected before export");
        const auto input=temp.filePath("surface.ply");
        { QFile file(input); check(file.open(QIODevice::WriteOnly),"write sampled surface"); QTextStream stream(&file);
          stream << "ply\nformat ascii 1.0\nelement vertex 625\nproperty float x\nproperty float y\nproperty float z\nend_header\n";
          for(int y=0;y<25;++y) for(int x=0;x<25;++x) stream << x*.25 << ' ' << y*.25 << ' ' << 400+x*x*.0005 << '\n'; }
        MeshOptions options; options.closedSurface=false; options.voxelMM=.2; options.maximumEdgeMM=.8; options.fillHoles=false;
        const auto result=reconstructMesh(input,options);
        check(result.error.isEmpty() && result.inputPoints==625 && result.triangles.size()/3>200,"triangulate curved sampled surface");
        check(result.boundaryEdges>0,"open measured surface retains boundaries without fill");
        options.maximumEdgeMM=std::numeric_limits<double>::quiet_NaN();
        check(!reconstructMesh(input,options).error.isEmpty(),"non-finite parameter rejected");
        options=MeshOptions{}; options.voxelMM=100;
        check(!reconstructMesh(input,options).error.isEmpty(),"too few sampled points rejected");
        check(!reconstructMesh(temp.filePath("missing.ply"),MeshOptions{}).error.isEmpty(),"missing input reported");
        const auto rimInput=temp.filePath("tilted-cylinder.ply");
        { QFile file(rimInput); check(file.open(QIODevice::WriteOnly),"write tilted rim surface"); QTextStream stream(&file); stream.setRealNumberPrecision(10);
          stream<<"ply\nformat ascii 1.0\nelement vertex 9600\nproperty float x\nproperty float y\nproperty float z\nend_header\n";
          // Outward bottom normal is (sin(15deg),cos(15deg),0).
          for(int y=0;y<=60;++y) for(int i=0;i<120;++i) {
              const double a=i*6.283185307179586/120,x=10*std::cos(a),h=y*.5;
              stream<<.965925826*x+.258819045*h<<' '<<-.258819045*x+.965925826*h<<' '<<400+10*std::sin(a)<<'\n';
          }
          // The measured top is present; only the bottom is unobserved.
          // A two-open-end cylinder at depth 6 exposes Poisson side seams,
          // which should continue to fail the closed-surface safety check.
          for(int radius=1;radius<=19;++radius) for(int i=0;i<120;++i) {
              const double a=i*6.283185307179586/120,x=radius*.5*std::cos(a);
              stream<<.965925826*x<<' '<<-.258819045*x<<' '<<400+radius*.5*std::sin(a)<<'\n';
          } }
        MeshOptions rimOptions; rimOptions.voxelMM=.4; rimOptions.closedDepth=7;
        const auto fitted=reconstructMesh(rimInput,rimOptions);
        check(fitted.error.isEmpty(),qPrintable(QStringLiteral("Tilted rim reconstruction: ")+fitted.error));
        check(fitted.basePlaneFitted && fitted.baseFitRMSE<.15,"tilted measured rim fit remains within voxel sampling error");
        check(QVector3D::dotProduct(fitted.baseNormal,QVector3D(.258819045f,.965925826f,0))>.999,"fitted normal follows physical base instead of Y axis");
        check(std::abs(fitted.basePlaneMM-29)<.1,"inset is measured along fitted base normal"); checkClosedWinding(fitted);
        if (argc>1) {
            MeshOptions actualOptions;
            if(argc>3 && QString::fromLocal8Bit(argv[3])==QStringLiteral("--no-base")) actualOptions.flatBase=false;
            const auto actual=reconstructMesh(QString::fromLocal8Bit(argv[1]),actualOptions);
            check(actual.error.isEmpty(),qPrintable(actual.error));
            check(actual.triangles.size()>300,"representative fused scan produces a mesh");
            if(argc>2) saveMesh(QString::fromLocal8Bit(argv[2]),actual);
            std::cout << "Actual mesh: " << actual.inputPoints << " input points, " << actual.vertices.size()
                      << " mesh vertices, " << actual.triangles.size()/3 << " faces, " << actual.baseFaces << " base faces, " << actual.boundaryEdges << " boundary edges\n";
        }
        std::cout << "Mesh processing tests passed\n"; return 0;
    } catch(const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}
