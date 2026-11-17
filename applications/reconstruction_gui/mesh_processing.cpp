#include "mesh_processing.h"
#include "mesh_limits.h"
#include "point_cloud_data.h"

#include <QDataStream>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QLocale>
#include <QSaveFile>
#include <QTextStream>
#include <pcl/common/io.h>
#include <pcl/conversions.h>
#include <pcl/features/normal_3d.h>
#include <pcl/filters/voxel_grid.h>
#include <pcl/search/kdtree.h>
#include <pcl/surface/gp3.h>
#include <pcl/surface/ear_clipping.h>
#include <pcl/surface/poisson.h>
#include <Eigen/Eigenvalues>

#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <map>
#include <set>
#include <unordered_map>
#include <numeric>
#include <queue>
#include <limits>
#include <array>

namespace {
void validateMesh(const MeshResult& mesh) {
    if (mesh.vertices.isEmpty() || mesh.triangles.isEmpty() || mesh.triangles.size() % 3)
        throw std::runtime_error("Mesh has no valid triangles");
    for (const auto& p : mesh.vertices)
        if (!std::isfinite(p.x()) || !std::isfinite(p.y()) || !std::isfinite(p.z()))
            throw std::runtime_error("Mesh contains non-finite vertices");
    for (auto i : mesh.triangles)
        if (i >= quint64(mesh.vertices.size())) throw std::runtime_error("Mesh vertex index is out of range");
}
}

qsizetype meshBoundaryEdges(const MeshResult& mesh) {
    validateMesh(mesh);
    std::unordered_map<quint64, unsigned> counts;
    for (qsizetype i = 0; i < mesh.triangles.size(); i += 3) {
        for (int edge = 0; edge < 3; ++edge) {
            const auto a = mesh.triangles[i + edge], b = mesh.triangles[i + (edge + 1) % 3];
            ++counts[(quint64(std::min(a, b)) << 32) | std::max(a, b)];
        }
    }
    return qsizetype(std::count_if(counts.begin(), counts.end(), [](const auto& edge) { return edge.second == 1; }));
}

void fillMeshHoles(MeshResult& mesh, double maximumRadiusMM, int maximumLoopVertices) {
    validateMesh(mesh);
    if (!std::isfinite(maximumRadiusMM) || maximumRadiusMM <= 0 || maximumLoopVertices < 3 || maximumLoopVertices > 16384)
        throw std::runtime_error("Hole radius must be positive and finite");
    struct Edge { unsigned count = 0; quint32 a = 0, b = 0; };
    const auto key=[](quint32 a,quint32 b) { return (quint64(std::min(a,b))<<32)|std::max(a,b); };
    std::map<quint64,Edge> edges;
    for (qsizetype i = 0; i < mesh.triangles.size(); i += 3) {
        for(int j=0;j<3;++j) {
            const auto a=mesh.triangles[i+j],b=mesh.triangles[i+(j+1)%3];
            auto& e=edges[key(a,b)]; ++e.count; e.a=a; e.b=b;
        }
    }
    std::map<quint32,std::vector<quint32>> neighbors;
    for(const auto& item:edges) if(item.second.count==1) {
        neighbors[item.second.a].push_back(item.second.b);
        neighbors[item.second.b].push_back(item.second.a);
    }
    std::set<quint32> visited;
    QVector<quint32> added;
    for(const auto& item:edges) {
        const auto& edge=item.second;
        if(edge.count!=1 || visited.count(edge.a) || visited.count(edge.b)) continue;
        // Follow the loop opposite the existing boundary-face winding.
        std::vector<quint32> loop{edge.b,edge.a};
        visited.insert(edge.b); visited.insert(edge.a);
        bool closed=false;
        while(loop.size()<=size_t(maximumLoopVertices)) {
            const auto current=loop.back(),previous=loop[loop.size()-2];
            const auto& n=neighbors[current]; if(n.size()!=2) break;
            const auto next=n[0]==previous?n[1]:n[0];
            if(next==loop.front()) { closed=true; break; }
            if(!visited.insert(next).second) break;
            loop.push_back(next);
        }
        if(!closed || loop.size()<3 || loop.size()>size_t(maximumLoopVertices)) continue;
        bool consistent=true;
        Eigen::Vector3d center=Eigen::Vector3d::Zero();
        for(size_t i=0;i<loop.size();++i) {
            const auto a=loop[i],b=loop[(i+1)%loop.size()];
            const auto& e=edges.at(key(a,b));
            if(e.count!=1 || e.a!=b || e.b!=a || neighbors[a].size()!=2) consistent=false;
            const auto& p=mesh.vertices[a]; center+=Eigen::Vector3d(p.x(),p.y(),p.z());
        }
        if(!consistent) continue;
        center/=double(loop.size());
        Eigen::Matrix3d covariance=Eigen::Matrix3d::Zero();
        double radius=0;
        for(auto index:loop) {
            const auto& p=mesh.vertices[index]; const Eigen::Vector3d d=Eigen::Vector3d(p.x(),p.y(),p.z())-center;
            covariance+=d*d.transpose(); radius=std::max(radius,d.norm());
        }
        // Radius is the furthest boundary vertex from the boundary centroid.
        if(radius>maximumRadiusMM) continue;
        Eigen::SelfAdjointEigenSolver<Eigen::Matrix3d> eig(covariance);
        if(eig.info()!=Eigen::Success) continue;
        const Eigen::Vector3d normal=eig.eigenvectors().col(0),u=eig.eigenvectors().col(2),v=eig.eigenvectors().col(1);
        auto projected=pcl::make_shared<pcl::PointCloud<pcl::PointXYZ>>();
        pcl::Vertices polygon;
        bool planar=true;
        for(auto index:loop) {
            const auto& p=mesh.vertices[index]; const Eigen::Vector3d d=Eigen::Vector3d(p.x(),p.y(),p.z())-center;
            if(std::abs(d.dot(normal))>std::max(.05,.1*radius)) planar=false;
            polygon.vertices.push_back(static_cast<quint32>(projected->size()));
            projected->push_back(pcl::PointXYZ(float(d.dot(u)),float(d.dot(v)),0));
        }
        if(!planar) continue;
        auto input=pcl::make_shared<pcl::PolygonMesh>(); pcl::toPCLPointCloud2(*projected,input->cloud); input->polygons.push_back(polygon);
        pcl::EarClipping clip; clip.setInputMesh(input); pcl::PolygonMesh filled; clip.process(filled);
        if(filled.polygons.size()!=loop.size()-2) continue;
        double area=0;
        for(size_t i=0;i<loop.size();++i) {
            const auto& a=(*projected)[i]; const auto& b=(*projected)[(i+1)%loop.size()]; area+=double(a.x)*b.y-double(b.x)*a.y;
        }
        if(std::abs(area)<1e-12) continue;
        QVector<quint32> triangles;
        for(const auto& face:filled.polygons) {
            if(face.vertices.size()!=3) { triangles.clear(); break; }
            auto a=face.vertices[0],b=face.vertices[1],c=face.vertices[2];
            if(a>=loop.size() || b>=loop.size() || c>=loop.size()) { triangles.clear(); break; }
            const auto& pa=(*projected)[a]; const auto& pb=(*projected)[b]; const auto& pc=(*projected)[c];
            const double direction=double(pb.x-pa.x)*(pc.y-pa.y)-double(pb.y-pa.y)*(pc.x-pa.x);
            if(direction*area<0) std::swap(b,c);
            triangles << loop[a] << loop[b] << loop[c];
        }
        if(triangles.size()==qsizetype((loop.size()-2)*3)) added+=triangles;
    }
    MeshResult candidate = mesh;
    candidate.triangles += added;
    validateMesh(candidate);
    mesh = std::move(candidate);
    mesh.boundaryEdges = meshBoundaryEdges(mesh);
}

namespace {
pcl::PointCloud<pcl::PointNormal>::Ptr closedSurfaceSamples(
        const pcl::PointCloud<pcl::PointNormal>::Ptr& input, double spacing) {
    // Disconnected dust must not create a bridge through a missing base. Keep
    // the largest connected measured component for the closed-surface mode.
    pcl::search::KdTree<pcl::PointNormal> search; search.setInputCloud(input);
    std::vector<int> parent(input->size()), sizes(input->size(),1);
    std::iota(parent.begin(),parent.end(),0);
    auto root=[&](int i) { while(parent[i]!=i) { parent[i]=parent[parent[i]]; i=parent[i]; } return i; };
    std::vector<int> ids; std::vector<float> distances;
    const float limit=float(std::max(.75,spacing*3)*std::max(.75,spacing*3));
    for(int i=0;i<int(input->size());++i) {
        search.nearestKSearch(i,10,ids,distances);
        for(size_t j=0;j<ids.size();++j) if(distances[j]<=limit) {
            int a=root(i),b=root(ids[j]);
            if(a!=b) { if(sizes[a]<sizes[b]) std::swap(a,b); parent[b]=a; sizes[a]+=sizes[b]; }
        }
    }
    int largest=0;
    for(int i=0;i<int(input->size());++i) if(sizes[root(i)]>sizes[root(largest)]) largest=i;
    const int component=root(largest);
    auto cloud=pcl::make_shared<pcl::PointCloud<pcl::PointNormal>>();
    for(int i=0;i<int(input->size());++i) if(root(i)==component) cloud->push_back((*input)[i]);
    if(cloud->size()<30) throw std::runtime_error("Too few connected surface points for closed reconstruction");
    search.setInputCloud(cloud);
    Eigen::Vector3f center=Eigen::Vector3f::Zero();
    for(const auto& p:*cloud) center+=p.getVector3fMap();
    center/=float(cloud->size());
    std::vector<int> order(cloud->size()); std::iota(order.begin(),order.end(),0);
    std::sort(order.begin(),order.end(),[&](int a,int b) {
        return ((*cloud)[a].getVector3fMap()-center).squaredNorm()>((*cloud)[b].getVector3fMap()-center).squaredNorm();
    });
    struct Edge { float weight; int from,to; bool operator<(const Edge& b) const { return weight<b.weight; } };
    std::priority_queue<Edge> queue;
    std::vector<bool> visited(cloud->size(),false);
    auto neighbors=[&](int i) {
        search.nearestKSearch(i,10,ids,distances);
        for(size_t j=0;j<ids.size();++j) if(!visited[ids[j]] && distances[j]<=limit)
            queue.push({std::abs((*cloud)[i].getNormalVector3fMap().dot((*cloud)[ids[j]].getNormalVector3fMap())),i,ids[j]});
    };
    for(int seed:order) if(!visited[seed]) {
        auto& p=(*cloud)[seed];
        if(p.getNormalVector3fMap().dot(p.getVector3fMap()-center)<0) p.getNormalVector3fMap()*=-1;
        visited[seed]=true; neighbors(seed);
        while(!queue.empty()) {
            const auto e=queue.top(); queue.pop(); if(visited[e.to]) continue;
            auto& next=(*cloud)[e.to];
            if((*cloud)[e.from].getNormalVector3fMap().dot(next.getNormalVector3fMap())<0) next.getNormalVector3fMap()*=-1;
            visited[e.to]=true; neighbors(e.to);
        }
    }
    return cloud;
}

void compactVertices(MeshResult& mesh) {
    QVector<quint32> remap(mesh.vertices.size(),std::numeric_limits<quint32>::max());
    QVector<QVector3D> vertices;
    for(auto& index:mesh.triangles) {
        if(remap[index]==std::numeric_limits<quint32>::max()) {
            remap[index]=quint32(vertices.size()); vertices.push_back(mesh.vertices[index]);
        }
        index=remap[index];
    }
    mesh.vertices=std::move(vertices);
}

void weldGeneratedVertices(MeshResult& mesh) {
    // Marching-cubes extraction may emit coincident vertices with different
    // IDs. Merge only sub-micron duplicates in the generated mesh, never the
    // measured point cloud, before interpreting these seams as physical holes.
    std::map<std::array<qint64,3>,quint32> unique;
    QVector<quint32> remap;
    QVector<QVector3D> vertices;
    for(const auto& p:mesh.vertices) {
        const std::array<qint64,3> key={qint64(std::llround(p.x()*10000.)),qint64(std::llround(p.y()*10000.)),qint64(std::llround(p.z()*10000.))};
        const auto inserted=unique.emplace(key,quint32(vertices.size()));
        if(inserted.second) vertices.push_back(p);
        remap.push_back(inserted.first->second);
    }
    QVector<quint32> triangles;
    std::set<std::array<quint32,3>> seen;
    for(qsizetype i=0;i<mesh.triangles.size();i+=3) {
        const auto a=remap[mesh.triangles[i]],b=remap[mesh.triangles[i+1]],c=remap[mesh.triangles[i+2]];
        if(a==b || a==c || b==c) continue;
        std::array<quint32,3> key={a,b,c}; std::sort(key.begin(),key.end());
        if(!seen.insert(key).second) continue;
        if(QVector3D::crossProduct(vertices[b]-vertices[a],vertices[c]-vertices[a]).lengthSquared()<1e-18f) continue;
        triangles << a << b << c;
    }
    mesh.vertices=std::move(vertices); mesh.triangles=std::move(triangles);
}
}

void clipAndCapMesh(MeshResult& mesh, int axis, bool maximumSide, double planeMM) {
    validateMesh(mesh);
    if(axis<0 || axis>2 || !std::isfinite(planeMM)) throw std::runtime_error("Invalid base plane");
    MeshResult cut=mesh; cut.triangles.clear();
    const float plane=float(planeMM);
    std::unordered_map<quint64,quint32> intersections;
    auto distance=[&](quint32 i) { return double(cut.vertices[i][axis]-plane)*(maximumSide?1:-1); };
    auto crossing=[&](quint32 a,quint32 b) {
        const auto key=(quint64(std::min(a,b))<<32)|std::max(a,b);
        const auto found=intersections.find(key); if(found!=intersections.end()) return found->second;
        const auto da=distance(a),db=distance(b);
        if(std::abs(da)<1e-6) return a;
        if(std::abs(db)<1e-6) return b;
        auto p=cut.vertices[a]+float(da/(da-db))*(cut.vertices[b]-cut.vertices[a]); p[axis]=plane;
        const auto index=quint32(cut.vertices.size()); cut.vertices.push_back(p); intersections.emplace(key,index); return index;
    };
    for(qsizetype i=0;i<mesh.triangles.size();i+=3) {
        std::vector<quint32> polygon;
        for(int j=0;j<3;++j) {
            const auto a=mesh.triangles[i+j],b=mesh.triangles[i+(j+1)%3];
            const bool insideA=distance(a)<=0,insideB=distance(b)<=0;
            if(insideA) polygon.push_back(a);
            if(insideA!=insideB) polygon.push_back(crossing(a,b));
        }
        polygon.erase(std::unique(polygon.begin(),polygon.end()),polygon.end());
        if(polygon.size()>1 && polygon.front()==polygon.back()) polygon.pop_back();
        for(size_t j=1;j+1<polygon.size();++j) cut.triangles << polygon[0] << polygon[j] << polygon[j+1];
    }
    validateMesh(cut);
    // A closed reconstruction must expose only the chosen cut plane. Never
    // close unrelated side boundaries with the unrestricted base-hole size.
    std::unordered_map<quint64,unsigned> counts;
    for(qsizetype i=0;i<cut.triangles.size();i+=3) for(int j=0;j<3;++j) {
        const auto a=cut.triangles[i+j],b=cut.triangles[i+(j+1)%3];
        ++counts[(quint64(std::min(a,b))<<32)|std::max(a,b)];
    }
    for(const auto& edge:counts) if(edge.second==1) {
        const auto a=quint32(edge.first>>32),b=quint32(edge.first);
        if(std::abs(cut.vertices[a][axis]-plane)>1e-4 || std::abs(cut.vertices[b][axis]-plane)>1e-4)
            throw std::runtime_error("Closed reconstruction still has side openings; adjust sampling or closed detail");
    }
    const auto before=cut.triangles.size()/3;
    fillMeshHoles(cut,std::numeric_limits<double>::max(),16384);
    cut.baseFaces=cut.triangles.size()/3-before;
    if(meshBoundaryEdges(cut)!=0) throw std::runtime_error("Base boundary could not be closed; adjust base direction or inset");
    compactVertices(cut); mesh=std::move(cut);
}

MeshResult reconstructMesh(const QString& path, const MeshOptions& options) {
    MeshResult result;
    QElapsedTimer timer; timer.start();
    try {
        if (!std::isfinite(options.voxelMM) || options.voxelMM < 0 ||
            !std::isfinite(options.maximumEdgeMM) || options.maximumEdgeMM <= 0 ||
            options.normalNeighbors < 3 || options.normalNeighbors > 200 ||
            (options.fillHoles && (!std::isfinite(options.maximumHoleRadiusMM) || options.maximumHoleRadiusMM <= 0)) ||
            options.closedDepth<mesh_limits::minimumClosedDepth || options.closedDepth>mesh_limits::maximumClosedDepth || options.bottomAxis<0 || options.bottomAxis>2 ||
            !std::isfinite(options.bottomInsetMM) || options.bottomInsetMM<0)
            throw std::runtime_error("Invalid meshing parameters");
        auto loaded = loadPlyPointCloud(path);
        result.inputPoints = loaded.points.size();
        auto cloud = pcl::make_shared<pcl::PointCloud<pcl::PointXYZ>>();
        cloud->reserve(size_t(loaded.points.size()));
        for (const auto& p : loaded.points) cloud->push_back(pcl::PointXYZ(p.x(), p.y(), p.z()));
        loaded.points.clear(); loaded.colors.clear();
        if (options.voxelMM > 0) {
            auto sampled = pcl::make_shared<pcl::PointCloud<pcl::PointXYZ>>();
            pcl::VoxelGrid<pcl::PointXYZ> voxel;
            const float leaf = float(options.voxelMM);
            voxel.setLeafSize(leaf, leaf, leaf); voxel.setInputCloud(cloud); voxel.filter(*sampled);
            cloud = std::move(sampled);
        }
        if (cloud->size() < size_t(options.normalNeighbors + 1))
            throw std::runtime_error("Too few points after sampling; reduce voxel size or normal neighbors");
        if (cloud->size() > mesh_limits::maximumSampledPoints)
            throw std::runtime_error("More than " + std::to_string(mesh_limits::maximumSampledPoints) + " sampled points; increase voxel size before meshing");
        auto normals = pcl::make_shared<pcl::PointCloud<pcl::Normal>>();
        pcl::NormalEstimation<pcl::PointXYZ, pcl::Normal> estimator;
        auto search = pcl::make_shared<pcl::search::KdTree<pcl::PointXYZ>>();
        estimator.setInputCloud(cloud); estimator.setSearchMethod(search);
        estimator.setKSearch(options.normalNeighbors); estimator.compute(*normals);
        auto oriented = pcl::make_shared<pcl::PointCloud<pcl::PointNormal>>();
        pcl::concatenateFields(*cloud, *normals, *oriented);
        auto valid = pcl::make_shared<pcl::PointCloud<pcl::PointNormal>>();
        for (const auto& p : *oriented)
            if (std::isfinite(p.normal_x) && std::isfinite(p.normal_y) && std::isfinite(p.normal_z) &&
                p.normal_x*p.normal_x + p.normal_y*p.normal_y + p.normal_z*p.normal_z > 0.5f)
                valid->push_back(p);
        if (valid->size() < 4) throw std::runtime_error("Cannot estimate usable surface normals");
        pcl::PolygonMesh mesh;
        double basePlane=0;
        if(options.closedSurface) {
            valid=closedSurfaceSamples(valid,options.voxelMM);
            float lo=(*valid)[0].getVector3fMap()[options.bottomAxis],hi=lo;
            for(const auto& p:*valid) { lo=std::min(lo,p.getVector3fMap()[options.bottomAxis]); hi=std::max(hi,p.getVector3fMap()[options.bottomAxis]); }
            if(options.flatBase && options.bottomInsetMM>=hi-lo) throw std::runtime_error("Base inset must be smaller than model height");
            basePlane=options.bottomMaximum?hi-options.bottomInsetMM:lo+options.bottomInsetMM;
            pcl::Poisson<pcl::PointNormal> poisson;
            poisson.setDepth(options.closedDepth); poisson.setScale(1.2f); poisson.setSamplesPerNode(1.5f);
            poisson.setPointWeight(4); poisson.setManifold(true); poisson.setOutputPolygons(false);
            poisson.setInputCloud(valid); poisson.reconstruct(mesh);
        } else {
            pcl::GreedyProjectionTriangulation<pcl::PointNormal> gp3;
            gp3.setSearchRadius(options.maximumEdgeMM); gp3.setMu(2.5); gp3.setMaximumNearestNeighbors(100);
            gp3.setMaximumSurfaceAngle(0.7853981633974483);
            gp3.setMinimumAngle(0.17453292519943295); gp3.setMaximumAngle(2.0943951023931953);
            gp3.setNormalConsistency(false); gp3.setInputCloud(valid);
            gp3.setSearchMethod(pcl::make_shared<pcl::search::KdTree<pcl::PointNormal>>()); gp3.reconstruct(mesh);
        }
        result.sampledPoints=qsizetype(valid->size());
        pcl::PointCloud<pcl::PointXYZ> vertices;
        pcl::fromPCLPointCloud2(mesh.cloud, vertices);
        result.vertices.reserve(qsizetype(vertices.size()));
        for (const auto& p : vertices) result.vertices.push_back(QVector3D(p.x, p.y, p.z));
        for (const auto& face : mesh.polygons) {
            if (face.vertices.size() != 3) continue;
            const auto a = face.vertices[0], b = face.vertices[1], c = face.vertices[2];
            if (a == b || a == c || b == c) continue;
            if (QVector3D::crossProduct(result.vertices[a]-result.vertices[b], result.vertices[c]-result.vertices[b]).lengthSquared() < 1e-16f) continue;
            result.triangles << a << b << c;
        }
        validateMesh(result);
        if(options.closedSurface) weldGeneratedVertices(result);
        result.facesBeforeFill = result.triangles.size() / 3;
        if(options.closedSurface && options.fillHoles) {
            fillMeshHoles(result,options.maximumHoleRadiusMM);
            result.holeFaces=result.triangles.size()/3-result.facesBeforeFill;
        }
        if(options.closedSurface && options.flatBase) clipAndCapMesh(result,options.bottomAxis,options.bottomMaximum,basePlane);
        const auto beforeHoles=result.triangles.size()/3;
        if (options.fillHoles) fillMeshHoles(result, options.maximumHoleRadiusMM);
        result.holeFaces+=result.triangles.size()/3-beforeHoles;
        result.boundaryEdges = meshBoundaryEdges(result);
    } catch (const std::exception& error) {
        result.vertices.clear(); result.triangles.clear();
        result.error = QString::fromLocal8Bit(error.what());
    }
    result.elapsedSeconds = timer.elapsed() / 1000.0;
    return result;
}

void saveMesh(const QString& path, const MeshResult& mesh) {
    validateMesh(mesh);
    const auto extension = QFileInfo(path).suffix().toLower();
    if (extension != QStringLiteral("ply") && extension != QStringLiteral("stl"))
        throw std::runtime_error("Choose a PLY or STL output filename");
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) throw std::runtime_error(file.errorString().toStdString());
    if (extension == QStringLiteral("ply")) {
        const auto header = QStringLiteral("ply\nformat binary_little_endian 1.0\ncomment units millimetres\nelement vertex %1\nproperty float x\nproperty float y\nproperty float z\nelement face %2\nproperty list uchar uint vertex_indices\nend_header\n")
            .arg(mesh.vertices.size()).arg(mesh.triangles.size()/3).toLatin1();
        if (file.write(header) != header.size()) throw std::runtime_error("Failed writing mesh header");
        QDataStream stream(&file); stream.setByteOrder(QDataStream::LittleEndian); stream.setFloatingPointPrecision(QDataStream::SinglePrecision);
        for (const auto& p : mesh.vertices) stream << p.x() << p.y() << p.z();
        for (qsizetype i = 0; i < mesh.triangles.size(); i += 3)
            stream << quint8(3) << mesh.triangles[i] << mesh.triangles[i+1] << mesh.triangles[i+2];
        if (stream.status() != QDataStream::Ok) throw std::runtime_error("Failed writing binary mesh");
    } else {
        QTextStream stream(&file); stream.setLocale(QLocale::c()); stream.setRealNumberPrecision(9);
        stream << "solid reconstruction\n";
        for (qsizetype i = 0; i < mesh.triangles.size(); i += 3) {
            const auto a = mesh.vertices[mesh.triangles[i]], b = mesh.vertices[mesh.triangles[i+1]], c = mesh.vertices[mesh.triangles[i+2]];
            const auto n = QVector3D::crossProduct(b-a,c-a).normalized();
            stream << " facet normal " << n.x() << ' ' << n.y() << ' ' << n.z() << "\n  outer loop\n";
            for (const auto& p : {a,b,c}) stream << "   vertex " << p.x() << ' ' << p.y() << ' ' << p.z() << '\n';
            stream << "  endloop\n endfacet\n";
        }
        stream << "endsolid reconstruction\n"; stream.flush();
        if (stream.status() != QTextStream::Ok) throw std::runtime_error("Failed writing STL mesh");
    }
    if (!file.commit()) throw std::runtime_error(file.errorString().toStdString());
}
