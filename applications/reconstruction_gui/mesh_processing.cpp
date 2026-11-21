#include "mesh_processing.h"
#include "mesh_limits.h"
#include "point_cloud_data.h"

#include <QDataStream>
#include <QElapsedTimer>
#include <QFile>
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
#include <random>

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

// Preserve every boundary vertex and the boundary winding. A reflex corner
// cannot be an ear: accepting it folds a concave cap back across its boundary.
bool triangulateBoundary(const std::vector<Eigen::Vector2d>& points,
                         const std::vector<quint32>& loop, QVector<quint32>& triangles) {
    const auto cross=[](const Eigen::Vector2d& a,const Eigen::Vector2d& b,const Eigen::Vector2d& c) {
        const Eigen::Vector2d ab=b-a,ac=c-a; return ab.x()*ac.y()-ab.y()*ac.x();
    };
    double area=0,scale=0;
    for(size_t i=0;i<points.size();++i) {
        const auto& a=points[i]; const auto& b=points[(i+1)%points.size()];
        area+=a.x()*b.y()-a.y()*b.x(); scale=std::max(scale,a.squaredNorm());
    }
    const double epsilon=std::max(1e-16,scale*1e-13);
    if(std::abs(area)<=epsilon) return false;
    const double direction=area>0?1:-1;
    std::vector<size_t> remaining(points.size()); std::iota(remaining.begin(),remaining.end(),0);
    QVector<quint32> added;
    while(remaining.size()>3) {
        bool found=false;
        for(size_t i=0;i<remaining.size();++i) {
            const auto a=remaining[(i+remaining.size()-1)%remaining.size()],b=remaining[i],c=remaining[(i+1)%remaining.size()];
            if(direction*cross(points[a],points[b],points[c])<=epsilon) continue;
            bool contains=false;
            for(auto p:remaining) {
                if(p==a || p==b || p==c) continue;
                // Include points on the diagonal; dropping these makes a
                // T-junction between the cap and the measured side wall.
                if(direction*cross(points[a],points[b],points[p])>=-epsilon &&
                   direction*cross(points[b],points[c],points[p])>=-epsilon &&
                   direction*cross(points[c],points[a],points[p])>=-epsilon) { contains=true; break; }
            }
            if(contains) continue;
            added << loop[a] << loop[b] << loop[c];
            remaining.erase(remaining.begin()+i); found=true; break;
        }
        if(!found) return false;
    }
    if(direction*cross(points[remaining[0]],points[remaining[1]],points[remaining[2]])<=epsilon) return false;
    added << loop[remaining[0]] << loop[remaining[1]] << loop[remaining[2]];
    triangles=std::move(added); return true;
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
        std::vector<Eigen::Vector2d> projected;
        bool planar=true;
        for(auto index:loop) {
            const auto& p=mesh.vertices[index]; const Eigen::Vector3d d=Eigen::Vector3d(p.x(),p.y(),p.z())-center;
            if(std::abs(d.dot(normal))>std::max(.05,.1*radius)) planar=false;
            projected.emplace_back(d.dot(u),d.dot(v));
        }
        if(!planar) continue;
        QVector<quint32> triangles;
        if(triangulateBoundary(projected,loop,triangles)) added+=triangles;
    }
    MeshResult candidate = mesh;
    candidate.triangles += added;
    validateMesh(candidate);
    mesh = std::move(candidate);
    mesh.boundaryEdges = meshBoundaryEdges(mesh);
}

namespace {
void fitMeasuredBase(const pcl::PointCloud<pcl::PointNormal>& cloud,
                     const MeshOptions& options, MeshResult& result) {
    const int axis=options.bottomAxis,u=(axis+1)%3,v=(axis+2)%3;
    const double sign=options.bottomMaximum?1:-1;
    const double cell=std::max(.6,options.voxelMM*2), tolerance=std::clamp(options.voxelMM*1.5,.2,.6);
    std::map<std::array<qint64,2>,Eigen::Vector3d> envelope;
    double lo=std::numeric_limits<double>::max(),hi=-lo;
    for(const auto& p:cloud) {
        const Eigen::Vector3d point(p.x,p.y,p.z);
        lo=std::min(lo,sign*point[axis]); hi=std::max(hi,sign*point[axis]);
        const std::array<qint64,2> key={qint64(std::floor(point[u]/cell)),qint64(std::floor(point[v]/cell))};
        auto inserted=envelope.emplace(key,point);
        if(!inserted.second && sign*point[axis]>sign*inserted.first->second[axis]) inserted.first->second=point;
    }
    // One lowest observation per lateral cell gives the sparse rim a vote
    // independent of the much denser vertical side walls.
    const double band=std::clamp((hi-lo)*.2,4.,25.);
    std::vector<Eigen::Vector3d> candidates;
    Eigen::Vector2d lower=Eigen::Vector2d::Constant(std::numeric_limits<double>::max()),upper=-lower;
    for(const auto& item:envelope) if(sign*item.second[axis]>=hi-band) {
        candidates.push_back(item.second);
        const Eigen::Vector2d p(item.second[u],item.second[v]); lower=lower.cwiseMin(p); upper=upper.cwiseMax(p);
    }
    const auto failure=[] { throw std::runtime_error("Cannot reliably fit a flat base rim; check bottom direction, or disable rim fitting for an axis-aligned cut"); };
    if(candidates.size()<30) failure();
    std::mt19937 random(42); std::uniform_int_distribution<size_t> choose(0,candidates.size()-1);
    Eigen::Vector3d normal=Eigen::Vector3d::Zero(); double plane=0; size_t best=0;
    constexpr double minimumAlignment=.8660254037844386; // Within 30 degrees of the selected bottom direction.
    for(int iteration=0;iteration<4000;++iteration) {
        const auto a=choose(random),b=choose(random),c=choose(random);
        if(a==b || a==c || b==c) continue;
        Eigen::Vector3d n=(candidates[b]-candidates[a]).cross(candidates[c]-candidates[a]);
        if(n.squaredNorm()<1e-12) continue;
        n.normalize(); if(sign*n[axis]<0) n=-n;
        if(sign*n[axis]<minimumAlignment) continue;
        const double d=n.dot(candidates[a]); size_t count=0;
        for(const auto& p:candidates) if(std::abs(n.dot(p)-d)<=tolerance) ++count;
        if(count>best) { best=count; normal=n; plane=d; }
    }
    if(best<30 || best<candidates.size()*.25) failure();
    for(int pass=0;pass<2;++pass) {
        Eigen::Vector3d center=Eigen::Vector3d::Zero(); size_t count=0;
        for(const auto& p:candidates) if(std::abs(normal.dot(p)-plane)<=tolerance) { center+=p; ++count; }
        if(count<30) failure();
        center/=double(count); Eigen::Matrix3d covariance=Eigen::Matrix3d::Zero();
        for(const auto& p:candidates) if(std::abs(normal.dot(p)-plane)<=tolerance) {
            const Eigen::Vector3d d=p-center; covariance+=d*d.transpose();
        }
        Eigen::SelfAdjointEigenSolver<Eigen::Matrix3d> eig(covariance/double(count));
        if(eig.info()!=Eigen::Success || eig.eigenvalues()[1]<cell*cell) failure();
        normal=eig.eigenvectors().col(0); if(sign*normal[axis]<0) normal=-normal;
        plane=normal.dot(center);
    }
    Eigen::Vector2d inlierLo=upper,inlierHi=lower; double squared=0; size_t count=0;
    for(const auto& p:candidates) {
        const double distance=normal.dot(p)-plane;
        if(std::abs(distance)>tolerance) continue;
        const Eigen::Vector2d lateral(p[u],p[v]); inlierLo=inlierLo.cwiseMin(lateral); inlierHi=inlierHi.cwiseMax(lateral);
        squared+=distance*distance; ++count;
    }
    if(count<30 || count<candidates.size()*.25 || sign*normal[axis]<minimumAlignment ||
       ((inlierHi-inlierLo).array()<.55*(upper-lower).array()).any()) failure();
    double minimumProjection=std::numeric_limits<double>::max();
    for(const auto& p:cloud) minimumProjection=std::min(minimumProjection,normal.dot(Eigen::Vector3d(p.x,p.y,p.z)));
    if(plane-options.bottomInsetMM<=minimumProjection) throw std::runtime_error("Base inset must be smaller than model height");
    result.basePlaneFitted=true; result.baseNormal=QVector3D(float(normal.x()),float(normal.y()),float(normal.z()));
    result.basePlaneMM=plane-options.bottomInsetMM;
    result.baseFitPoints=qsizetype(count); result.baseFitRMSE=std::sqrt(squared/count);
}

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
    if(axis<0 || axis>2 || !std::isfinite(planeMM)) throw std::runtime_error("Invalid base plane");
    QVector3D normal; normal[axis]=maximumSide?1.f:-1.f;
    clipAndCapMesh(mesh,normal,planeMM*(maximumSide?1:-1));
}

void clipAndCapMesh(MeshResult& mesh, const QVector3D& normal, double planeMM) {
    validateMesh(mesh);
    Eigen::Vector3d n(normal.x(),normal.y(),normal.z());
    if(!n.allFinite() || n.norm()<1e-8 || !std::isfinite(planeMM)) throw std::runtime_error("Invalid base plane");
    const double plane=planeMM/n.norm(); n.normalize();
    MeshResult cut=mesh; cut.triangles.clear();
    std::unordered_map<quint64,quint32> intersections;
    auto distance=[&](quint32 i) { const auto& p=cut.vertices[i]; return n.dot(Eigen::Vector3d(p.x(),p.y(),p.z()))-plane; };
    auto crossing=[&](quint32 a,quint32 b) {
        const auto key=(quint64(std::min(a,b))<<32)|std::max(a,b);
        const auto found=intersections.find(key); if(found!=intersections.end()) return found->second;
        const auto da=distance(a),db=distance(b);
        if(da==0) return a;
        if(db==0) return b;
        const auto& pa=cut.vertices[a]; const auto& pb=cut.vertices[b];
        Eigen::Vector3d p=Eigen::Vector3d(pa.x(),pa.y(),pa.z())+da/(da-db)*Eigen::Vector3d(pb.x()-double(pa.x()),pb.y()-double(pa.y()),pb.z()-double(pa.z()));
        p-=n*(n.dot(p)-plane);
        const auto index=quint32(cut.vertices.size()); cut.vertices.push_back(QVector3D(float(p.x()),float(p.y()),float(p.z()))); intersections.emplace(key,index); return index;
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
        if(std::abs(distance(a))>1e-4 || std::abs(distance(b))>1e-4)
            throw std::runtime_error("Closed reconstruction still has side openings; adjust sampling or closed detail");
    }
    const auto before=cut.triangles.size()/3;
    fillMeshHoles(cut,std::numeric_limits<double>::max(),16384);
    cut.baseFaces=cut.triangles.size()/3-before;
    if(meshBoundaryEdges(cut)!=0) throw std::runtime_error("Base boundary could not be closed; adjust base direction or inset");
    // A nested inner loop requires a cap with a hole, rather than overlapping
    // independent disks. Refuse such a cut instead of reporting it as closed.
    for(qsizetype i=before*3;i<cut.triangles.size();i+=3) {
        const auto& a=cut.vertices[cut.triangles[i]]; const auto& b=cut.vertices[cut.triangles[i+1]]; const auto& c=cut.vertices[cut.triangles[i+2]];
        if(n.dot(Eigen::Vector3d(b.x()-double(a.x()),b.y()-double(a.y()),b.z()-double(a.z())).cross(
                 Eigen::Vector3d(c.x()-double(a.x()),c.y()-double(a.y()),c.z()-double(a.z()))))<=0)
            throw std::runtime_error("Base has nested or inverted contours; choose another inset or retain the opening");
    }
    struct Incidence { unsigned count=0; int direction=0; };
    std::unordered_map<quint64,Incidence> incidence;
    for(qsizetype i=0;i<cut.triangles.size();i+=3) for(int j=0;j<3;++j) {
        const auto a=cut.triangles[i+j],b=cut.triangles[i+(j+1)%3];
        auto& edge=incidence[(quint64(std::min(a,b))<<32)|std::max(a,b)]; ++edge.count; edge.direction+=a<b?1:-1;
    }
    for(const auto& edge:incidence) if(edge.second.count!=2 || edge.second.direction!=0)
        throw std::runtime_error("Closed mesh has inconsistent face winding or non-manifold edges; adjust reconstruction settings");
    cut.baseNormal=normal.normalized(); cut.basePlaneMM=plane;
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
        auto loaded = loadPointCloud(path);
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
        if(options.closedSurface) {
            valid=closedSurfaceSamples(valid,options.voxelMM);
            float lo=(*valid)[0].getVector3fMap()[options.bottomAxis],hi=lo;
            for(const auto& p:*valid) { lo=std::min(lo,p.getVector3fMap()[options.bottomAxis]); hi=std::max(hi,p.getVector3fMap()[options.bottomAxis]); }
            if(options.flatBase && options.bottomInsetMM>=hi-lo) throw std::runtime_error("Base inset must be smaller than model height");
            result.baseNormal[options.bottomAxis]=options.bottomMaximum?1.f:-1.f;
            result.basePlaneMM=options.bottomMaximum?hi-options.bottomInsetMM:-lo-options.bottomInsetMM;
            if(options.flatBase && options.fitBasePlane) fitMeasuredBase(*valid,options,result);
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
        if(options.closedSurface && options.flatBase) clipAndCapMesh(result,result.baseNormal,result.basePlaneMM);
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

MeshResult loadStlMesh(const QString& path) {
    MeshResult result;
    QElapsedTimer timer; timer.start();
    try {
        if(QFileInfo(path).suffix().compare(QStringLiteral("stl"),Qt::CaseInsensitive)!=0)
            throw std::runtime_error("Choose an STL model file");
        QFile file(path);
        if(!file.open(QIODevice::ReadOnly)) throw std::runtime_error(file.errorString().toStdString());
        constexpr qsizetype maximumFaces=2000000;
        if(file.size()>512LL*1024*1024) throw std::runtime_error("STL is larger than 512 MB; simplify the model before importing");
        auto append=[&](const std::array<QVector3D,3>& triangle) {
            if(result.triangles.size()/3>=maximumFaces) throw std::runtime_error("STL has more than 2000000 triangles; simplify the model before importing");
            for(const auto& p:triangle) {
                if(!std::isfinite(p.x()) || !std::isfinite(p.y()) || !std::isfinite(p.z()))
                    throw std::runtime_error("STL contains non-finite coordinates");
                result.triangles.push_back(quint32(result.vertices.size())); result.vertices.push_back(p);
            }
        };
        QDataStream binary(&file); binary.setByteOrder(QDataStream::LittleEndian);
        binary.setFloatingPointPrecision(QDataStream::SinglePrecision);
        quint32 faces=0;
        if(file.size()>=84) { file.seek(80); binary>>faces; }
        // Binary headers may also start with 'solid'. Use the record count
        // and exact file length instead of interpreting those as ASCII.
        if(file.size()>=84 && file.size()==84+qint64(faces)*50) {
            if(faces>maximumFaces) throw std::runtime_error("STL has more than 2000000 triangles; simplify the model before importing");
            result.vertices.reserve(qsizetype(faces)*3); result.triangles.reserve(qsizetype(faces)*3);
            for(quint32 i=0;i<faces;++i) {
                float ignoredNormal=0; for(int j=0;j<3;++j) binary>>ignoredNormal;
                std::array<QVector3D,3> triangle;
                for(auto& p:triangle) { float x=0,y=0,z=0; binary>>x>>y>>z; p=QVector3D(x,y,z); }
                quint16 attribute=0; binary>>attribute;
                if(binary.status()!=QDataStream::Ok) throw std::runtime_error("Incomplete binary STL triangle");
                append(triangle);
            }
        } else {
            file.seek(0); QTextStream stream(&file); stream.setLocale(QLocale::c());
            int state=0,vertex=0; std::array<QVector3D,3> triangle;
            while(!stream.atEnd()) {
                const auto line=stream.readLine(4096).simplified(); if(line.isEmpty()) continue;
                const auto words=line.split(QLatin1Char(' ')); const auto& command=words[0];
                if(state==0 && command==QStringLiteral("solid")) state=1;
                else if(state==1 && command==QStringLiteral("endsolid")) state=0;
                else if(state==1 && words.size()==5 && command==QStringLiteral("facet") && words[1]==QStringLiteral("normal")) state=2;
                else if(state==2 && line==QStringLiteral("outer loop")) { state=3; vertex=0; }
                else if(state==3 && words.size()==4 && command==QStringLiteral("vertex")) {
                    bool xok=false,yok=false,zok=false;
                    const float x=words[1].toFloat(&xok),y=words[2].toFloat(&yok),z=words[3].toFloat(&zok);
                    if(!xok || !yok || !zok) throw std::runtime_error("Invalid STL vertex coordinates");
                    triangle[size_t(vertex++)]=QVector3D(x,y,z); if(vertex==3) state=4;
                } else if(state==4 && line==QStringLiteral("endloop")) state=5;
                else if(state==5 && line==QStringLiteral("endfacet")) { append(triangle); state=1; }
                else throw std::runtime_error("Invalid ASCII STL triangle data");
            }
            if(state!=0 || stream.status()!=QTextStream::Ok) throw std::runtime_error("Incomplete ASCII STL model");
        }
        validateMesh(result);
    } catch(const std::exception& error) {
        result.vertices.clear(); result.triangles.clear(); result.error=QString::fromLocal8Bit(error.what());
    }
    result.elapsedSeconds=timer.elapsed()/1000.; return result;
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
