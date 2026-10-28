#include "mesh_processing.h"
#include <QCoreApplication>
#include <QFile>
#include <QMatrix4x4>
#include <QTemporaryDir>
#include <QTextStream>
#include <pcl/io/ply_io.h>
#include <pcl/PolygonMesh.h>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace {
void check(bool ok, const char* what) { if (!ok) throw std::runtime_error(what); }
MeshResult openBox() {
    MeshResult mesh;
    mesh.vertices={{0,0,0},{1,0,0},{1,1,0},{0,1,0},{0,0,1},{1,0,1},{1,1,1},{0,1,1}};
    mesh.triangles={0,2,1,0,3,2,0,1,5,0,5,4,1,2,6,1,6,5,2,3,7,2,7,6,3,0,4,3,4,7};
    return mesh;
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
