#include "point_cloud_data.h"
#include <QCoreApplication>
#include <QFile>
#include <QDataStream>
#include <QTemporaryDir>
#include <pcl/io/pcd_io.h>
#include <pcl/point_types.h>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace {
void check(bool condition,const char* message) { if(!condition) throw std::runtime_error(message); }
void write(const QString& path,const QByteArray& bytes) {
    QFile file(path); check(file.open(QIODevice::WriteOnly) && file.write(bytes)==bytes.size(),"write fixture");
}
void same(const PointCloudGroupData& a,const PointCloudGroupData& b) {
    check(a.points==b.points,"point coordinates/count/order preserved");
    check(a.hasColor==b.hasColor && a.colors==b.colors,"RGB preserved");
}
}
int main(int argc,char** argv) {
    QCoreApplication app(argc,argv);
    try {
        QTemporaryDir temp; check(temp.isValid(),"temporary directory");
        PointCloudGroupData cloud; cloud.hasColor=true;
        cloud.points={{-.123456791f,2.34567881f,400.125f},{-12.5f,0,1e-5f},{0,255,1000.75f}};
        cloud.colors={qRgb(0,255,127),qRgb(255,0,1),qRgb(12,34,56)};
        for(bool color:{false,true}) {
            auto input=cloud; input.hasColor=color; if(!color) input.colors.clear();
            for(const auto& format:pointCloudFormats()) {
                const auto path=temp.filePath(QStringLiteral("点云_%1.%2").arg(color).arg(format.toUpper()));
                savePointCloudNewFile(path,input); same(input,loadPointCloud(path));
                bool refused=false;
                try { savePointCloudNewFile(path,cloud); } catch(const std::exception&) { refused=true; }
                check(refused,"new-file export cannot overwrite an existing file"); same(input,loadPointCloud(path));
            }
        }
        const auto text=temp.filePath("input.asc");
        write(text,QByteArray::fromHex("efbbbf")+"# mm\nX Y Z R G B\n-1.25,2e-3,3,12,34,56\n\n// ignored\n4\t5\t6\t255\t0\t128\n");
        const auto loaded=loadPointCloud(text);
        check(loaded.points==QVector<QVector3D>{{-1.25f,.002f,3},{4,5,6}} && loaded.colors==QVector<QRgb>{qRgb(12,34,56),qRgb(255,0,128)},"text BOM/comments/header/scientific/tab/comma parsing");
        for(const auto& bytes:{QByteArray("1 2\n"),QByteArray("1 2 3\n4 5 6 7 8 9\n"),QByteArray("nan 2 3\n"),QByteArray("1 2 3 256 0 0\n"),QByteArray("1 2 3 .5 0 0\n"),QByteArray("# empty\n")}) {
            write(text,bytes); bool refused=false;
            try { loadPointCloud(text); } catch(const std::exception&) { refused=true; }
            check(refused,"malformed text rejected instead of changing/misaligning points");
        }
        const auto doubles=temp.filePath("double.pcd");
        write(doubles,"VERSION 0.7\nFIELDS x y z\nSIZE 8 8 8\nTYPE F F F\nCOUNT 1 1 1\nWIDTH 2\nHEIGHT 1\nPOINTS 2\nDATA ascii\n1.25 -2.5 3.75\n4 5 6\n");
        check(loadPointCloud(doubles).points==QVector<QVector3D>{{1.25f,-2.5f,3.75f},{4,5,6}},"double-precision PCD coordinates are read rather than replaced with zeros");
        for(bool big:{false,true}) {
            const auto path=temp.filePath(big ? "big.ply" : "double.ply");
            { QFile file(path); check(file.open(QIODevice::WriteOnly),"open double PLY fixture");
              file.write(big ? "ply\nformat binary_big_endian 1.0\nelement vertex 1\nproperty double x\nproperty double y\nproperty double z\nend_header\n" :
                  "ply\nformat binary_little_endian 1.0\nelement vertex 1\nproperty double x\nproperty double y\nproperty double z\nend_header\n");
              QDataStream stream(&file); stream.setByteOrder(big ? QDataStream::BigEndian : QDataStream::LittleEndian);
              stream<<double(1.25)<<double(-2.5)<<double(3.75); }
            check(loadPointCloud(path).points==QVector<QVector3D>{{1.25f,-2.5f,3.75f}},"double precision binary PLY and endianness");
        }
        pcl::PointCloud<pcl::PointXYZRGB> native;
        for(qsizetype i=0;i<cloud.points.size();++i) {
            pcl::PointXYZRGB point; point.x=cloud.points[i].x(); point.y=cloud.points[i].y(); point.z=cloud.points[i].z();
            point.r=quint8(qRed(cloud.colors[i])); point.g=quint8(qGreen(cloud.colors[i])); point.b=quint8(qBlue(cloud.colors[i])); native.push_back(point);
        }
        const auto interoperable=temp.filePath("interop.pcd"); savePointCloud(interoperable,cloud);
        pcl::PointCloud<pcl::PointXYZRGB> decoded;
        check(pcl::io::loadPCDFile(interoperable.toStdString(),decoded)==0 && decoded.size()==native.size(),"exported PCD is readable by PCL's typed loader");
        for(size_t i=0;i<decoded.size();++i) check(decoded[i].x==native[i].x && decoded[i].r==native[i].r && decoded[i].g==native[i].g && decoded[i].b==native[i].b,"PCD interoperable RGB packing");
        for(bool compressed:{false,true}) {
            const auto path=temp.filePath(compressed ? "compressed.pcd" : "ascii.pcd");
            check((compressed ? pcl::io::savePCDFileBinaryCompressed(path.toStdString(),native) : pcl::io::savePCDFileASCII(path.toStdString(),native))==0,"PCL PCD fixture");
            same(cloud,loadPointCloud(path));
        }
        auto invalid=cloud; invalid.points[0].setX(std::numeric_limits<float>::quiet_NaN());
        const auto preserved=temp.filePath("preserved.ply"); savePointCloud(preserved,cloud);
        bool refused=false; try { savePointCloud(preserved,invalid); } catch(const std::exception&) { refused=true; }
        check(refused,"invalid export rejected"); same(cloud,loadPointCloud(preserved));
        check(pointCloudExportPath("model",QStringLiteral("XYZ 点云 (*.xyz)"))==QStringLiteral("model.xyz"),"selected save format determines missing suffix");
        check(pointCloudExportPath("model.ASC",QStringLiteral("PLY 点云 (*.ply)"))==QStringLiteral("model.ASC"),"explicit supported suffix preserved");
        if(argc>1) {
            const auto actual=loadPointCloud(QString::fromLocal8Bit(argv[1]));
            for(const auto& format:{QStringLiteral("xyz"),QStringLiteral("pcd")}) {
                const auto path=temp.filePath(QStringLiteral("actual.")+format); savePointCloudNewFile(path,actual); same(actual,loadPointCloud(path));
            }
            std::cout<<"Representative scan round trip passed: "<<actual.points.size()<<" points.\n";
        }
        std::cout<<"Point cloud PLY/ASC/XYZ/PCD/TXT format checks passed.\n"; return 0;
    } catch(const std::exception& error) { std::cerr<<error.what()<<'\n'; return 1; }
}
