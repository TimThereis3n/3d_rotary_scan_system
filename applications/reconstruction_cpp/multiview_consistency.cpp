#include "multiview_consistency.h"
#include <Eigen/Geometry>
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace recon {
namespace {
struct DepthCell {
    double minimum = std::numeric_limits<double>::infinity();
    double maximum = -std::numeric_limits<double>::infinity();
};
struct View {
    const ScanGroup* group = nullptr;
    int width = 0, height = 0;
    std::vector<DepthCell> cells;
};

bool projectPixel(const Eigen::RowVector3d& p, const VisibilityCamera& c,
                  double& u, double& v) {
    if (!p.allFinite() || p.z() <= 0.0) return false;
    const double x=p.x()/p.z(), y=p.y()/p.z(), r2=x*x+y*y;
    const double radial=1.0+r2*(c.radial[0]+r2*(c.radial[1]+r2*c.radial[2]));
    const double xd=x*radial+2.0*c.tangential[0]*x*y+c.tangential[1]*(r2+2.0*x*x);
    const double yd=y*radial+c.tangential[0]*(r2+2.0*y*y)+2.0*c.tangential[1]*x*y;
    // Camera YAML retains MATLAB's 1-based principal point.
    u=c.K(0,0)*xd+c.K(0,1)*yd+c.K(0,2)-1.0;
    v=c.K(1,1)*yd+c.K(1,2)-1.0;
    if (!std::isfinite(u) || !std::isfinite(v) || u<0 || v<0 || u>=c.width || v>=c.height) return false;
    return true;
}
bool project(const Eigen::RowVector3d& p, const VisibilityCamera& c, int block,
             int& col, int& row) {
    double u=0,v=0;
    if (!projectPixel(p,c,u,v)) return false;
    col=static_cast<int>(u)/block; row=static_cast<int>(v)/block;
    return true;
}

enum class Evidence { Unknown, Support, Occluded, Contradiction };
Evidence evidence(const View& view, int col, int row, double z, double tolerance) {
    if (col<1 || row<1 || col>=view.width-1 || row>=view.height-1) return Evidence::Unknown;
    double low=std::numeric_limits<double>::infinity(), high=-low;
    // A complete stable 3x3 neighborhood avoids voting across holes, depth
    // discontinuities and silhouettes. Sparse views contribute no vote.
    for (int dy=-1;dy<=1;++dy) for (int dx=-1;dx<=1;++dx) {
        const auto& cell=view.cells[static_cast<std::size_t>((row+dy)*view.width+col+dx)];
        if (!std::isfinite(cell.minimum)) return Evidence::Unknown;
        low=std::min(low,cell.minimum); high=std::max(high,cell.maximum);
    }
    if (high-low>tolerance) return Evidence::Unknown;
    if (z<low-tolerance) return Evidence::Contradiction;
    if (z>high+tolerance) return Evidence::Occluded;
    return Evidence::Support;
}
bool reject(int contradictions, int supports, const VisibilityOptions& options) {
    return contradictions>=options.minimumContradictions &&
           (options.strictVoting ? contradictions >= 2 * supports : supports == 0);
}

Evidence denseEvidence(const std::vector<float>& depths, int width, int height,
                       double u, double v, double z, const VisibilityOptions& options) {
    if (u<0 || v<0 || u>=width-1 || v>=height-1) return Evidence::Unknown;
    const int x=static_cast<int>(u), y=static_cast<int>(v);
    const std::size_t index=static_cast<std::size_t>(y)*width+x;
    const std::array<float,4> d{{depths[index],depths[index+1],depths[index+width],depths[index+width+1]}};
    for (const auto value:d) if (!std::isfinite(value) || value<=0) return Evidence::Unknown;
    const auto range=std::minmax_element(d.begin(),d.end());
    if (*range.second-*range.first>options.maximumInterpolationSpreadMM) return Evidence::Unknown;
    const double dx=u-x, dy=v-y;
    const double measured=(1-dy)*((1-dx)*d[0]+dx*d[1])+dy*((1-dx)*d[2]+dx*d[3]);
    if (z<measured-options.toleranceMM) return Evidence::Contradiction;
    if (z>measured+options.toleranceMM) return Evidence::Occluded;
    return Evidence::Support;
}

struct OpticalSample {
    double amplitude=0, contrast=0, normalized=0, closure=0;
};

bool sampleOptical(const VisibilityMeasurements& measurements, const VisibilityCamera& camera,
                   double u, double v, OpticalSample& sample) {
    if (!std::isfinite(u) || !std::isfinite(v) || u<0 || v<0 ||
        u>=camera.width-1 || v>=camera.height-1) return false;
    const int x=static_cast<int>(u), y=static_cast<int>(v);
    const std::size_t index=static_cast<std::size_t>(y)*camera.width+x;
    const std::array<std::size_t,4> indices{{index,index+1,index+camera.width,index+camera.width+1}};
    const double dx=u-x, dy=v-y;
    const std::array<double,4> weights{{(1-dx)*(1-dy),dx*(1-dy),(1-dx)*dy,dx*dy}};
    for (std::size_t i=0;i<4;++i) {
        const auto j=indices[i];
        if (!std::isfinite(measurements.depth[j]) || measurements.depth[j]<=0 ||
            !measurements.contrast[j] || !measurements.amplitudeX100[j] || !measurements.normalizedX10000[j]) return false;
        sample.amplitude+=weights[i]*measurements.amplitudeX100[j]/100.0;
        sample.contrast+=weights[i]*measurements.contrast[j];
        sample.normalized+=weights[i]*measurements.normalizedX10000[j]/10000.0;
        sample.closure=std::max(sample.closure,measurements.closureX10000[j]/10000.0);
    }
    return true;
}

Eigen::Vector3d unprojectDepth(double u, double v, double depth, const VisibilityCamera& camera) {
    const double yd=(v+1-camera.K(1,2))/camera.K(1,1);
    const double xd=(u+1-camera.K(0,2)-camera.K(0,1)*yd)/camera.K(0,0);
    double x=xd,y=yd;
    for (int iteration=0;iteration<10;++iteration) {
        const double r2=x*x+y*y;
        const double radial=1+r2*(camera.radial[0]+r2*(camera.radial[1]+r2*camera.radial[2]));
        const double tx=2*camera.tangential[0]*x*y+camera.tangential[1]*(r2+2*x*x);
        const double ty=camera.tangential[0]*(r2+2*y*y)+2*camera.tangential[1]*x*y;
        x=(xd-tx)/radial; y=(yd-ty)/radial;
    }
    return Eigen::Vector3d(x*depth,y*depth,depth);
}

// A local tangent plane makes grazing views and depth boundaries abstain.
// The projected-point depth tolerance also includes one pixel of local slope
// uncertainty, preventing a fixed Z threshold from attacking slanted surfaces.
bool reliableGeometry(const VisibilityMeasurements& measurements, const VisibilityCamera& camera,
                      double u, double v, const VisibilityOptions& options, double& tolerance) {
    const int x=static_cast<int>(u), y=static_cast<int>(v), r=options.normalPixelRadius;
    if (x<r || y<r || x+r>=camera.width || y+r>=camera.height) return false;
    const auto depth=[&](int col,int row) { return measurements.depth[static_cast<std::size_t>(row)*camera.width+col]; };
    const double left=depth(x-r,y), right=depth(x+r,y), top=depth(x,y-r), bottom=depth(x,y+r), center=depth(x,y);
    const std::array<double,5> depths{{left,right,top,bottom,center}};
    for (const auto z:depths) if (!std::isfinite(z) || z<=0) return false;
    const auto range=std::minmax_element(depths.begin(),depths.end());
    if (*range.second-*range.first>options.maximumNormalDepthSpanMM) return false;
    const Eigen::Vector3d horizontal=unprojectDepth(x+r,y,right,camera)-unprojectDepth(x-r,y,left,camera);
    const Eigen::Vector3d vertical=unprojectDepth(x,y+r,bottom,camera)-unprojectDepth(x,y-r,top,camera);
    const Eigen::Vector3d normal=horizontal.cross(vertical), point=unprojectDepth(x,y,center,camera);
    if (!normal.allFinite() || !point.allFinite() || normal.norm()<1e-12 || point.norm()<1e-12) return false;
    const double cosine=std::abs(normal.dot(point))/(normal.norm()*point.norm());
    if (cosine<options.minimumViewCosine) return false;
    tolerance=options.toleranceMM+options.reprojectionUncertaintyPixels*
        (std::abs(right-left)+std::abs(bottom-top))/(2*r);
    return true;
}

bool rejectTrusted(const VisibilityVotes& vote, const VisibilityOptions& options) {
    // A reliable support vetoes deletion. Occlusion is always ambiguous.
    return vote.eligible && vote.supports==0 && vote.contradictions>=options.minimumContradictions;
}

std::vector<VisibilityGroup> checkTrustedConsistency(const ScanResult& scan,
    const VisibilityCamera& camera, const VisibilityOptions& options,
    const VisibilityMeasurementLoader& loader) {
    if (!loader) throw std::runtime_error("Trusted multiview requires depth, optical maps and original white/black images");
    const auto load=[&](const ScanGroup& group) {
        auto measurements=loader(group);
        const std::size_t count=static_cast<std::size_t>(camera.width)*camera.height;
        if (measurements.depth.size()!=count || measurements.amplitudeX100.size()!=count ||
            measurements.normalizedX10000.size()!=count || measurements.closureX10000.size()!=count ||
            measurements.contrast.size()!=count) throw std::runtime_error("Trusted view measurement dimensions mismatch");
        return measurements;
    };
    std::vector<const ScanGroup*> sources;
    std::vector<VisibilityGroup> results;
    for (const auto& group:scan.groups) {
        if (group.status!=GroupStatus::Registered || (options.sourceGroup && group.id!=options.sourceGroup)) continue;
        sources.push_back(&group);
        VisibilityGroup result; result.id=group.id;
        result.votes.resize(static_cast<std::size_t>(group.localPoints.rows()));
        // Store only per-point source metrics, release the dense maps before
        // loading any reference. Original local points are never overwritten.
        const auto measurements=load(group);
        for (Eigen::Index i=0;i<group.localPoints.rows();++i) {
            double u=0,v=0;
            if (!projectPixel(group.localPoints.row(i),camera,u,v)) continue;
            OpticalSample sample;
            if (!sampleOptical(measurements,camera,u,v,sample)) continue;
            auto& vote=result.votes[static_cast<std::size_t>(i)];
            vote.sourceAmplitude=sample.amplitude; vote.sourceContrast=sample.contrast;
            vote.sourceNormalizedModulation=sample.normalized;
            vote.eligible=sample.normalized<options.reliableNormalizedModulation || sample.closure>options.reliableClosureMaximum;
        }
        results.push_back(std::move(result));
    }
    if (sources.empty()) throw std::runtime_error("No Registered source group for trusted multiview");
    for (const auto& target:scan.groups) {
        if (target.status!=GroupStatus::Registered) continue;
        const auto relevant=[&](const ScanGroup* source) {
            return source->id!=target.id && std::abs(source->id-target.id)<=options.maximumReferenceGap;
        };
        if (std::none_of(sources.begin(),sources.end(),relevant)) continue;
        const auto measurements=load(target);
        for (std::size_t s=0;s<sources.size();++s) {
            const auto& source=*sources[s];
            if (!relevant(&source)) continue;
            // Row-vector convention: source local -> global -> target local.
            const Eigen::Matrix3d R=source.global.R*target.global.R.transpose();
            const Eigen::RowVector3d t=(source.global.t-target.global.t)*target.global.R.transpose();
            for (Eigen::Index i=0;i<source.localPoints.rows();++i) {
                auto& vote=results[s].votes[static_cast<std::size_t>(i)];
                if (!vote.eligible) continue;
                const Eigen::RowVector3d moved=source.localPoints.row(i)*R+t;
                double u=0,v=0;
                if (!projectPixel(moved,camera,u,v)) continue;
                OpticalSample optical;
                if (!sampleOptical(measurements,camera,u,v,optical) ||
                    optical.normalized<options.reliableNormalizedModulation || optical.closure>options.reliableClosureMaximum ||
                    optical.amplitude<vote.sourceAmplitude*options.strongerSignalRatio ||
                    optical.contrast<vote.sourceContrast*options.strongerSignalRatio) { ++vote.qualitySkipped; continue; }
                double tolerance=options.toleranceMM;
                if (!reliableGeometry(measurements,camera,u,v,options,tolerance)) { ++vote.geometrySkipped; continue; }
                auto adjusted=options; adjusted.toleranceMM=tolerance;
                switch (denseEvidence(measurements.depth,camera.width,camera.height,u,v,moved.z(),adjusted)) {
                case Evidence::Support: ++vote.supports; break;
                case Evidence::Contradiction: ++vote.contradictions; break;
                case Evidence::Occluded: ++vote.occlusions; break;
                default: ++vote.geometrySkipped; break;
                }
            }
        }
    }
    for (auto& result:results) {
        for (std::size_t i=0;i<result.votes.size();++i) {
            const auto& vote=result.votes[i];
            if (rejectTrusted(vote,options)) result.rejectedIndices.push_back(i);
            else result.keptIndices.push_back(i);
            if (vote.supports) ++result.supported;
            else if (vote.occlusions) ++result.occluded;
            else ++result.unknown;
        }
    }
    return results;
}

std::vector<VisibilityGroup> checkDenseConsistency(const ScanResult& scan,
    const VisibilityCamera& camera, const VisibilityOptions& options,
    const VisibilityDepthLoader& depthLoader) {
    if (!depthLoader) throw std::runtime_error("Strict multiview requires measured depth maps");
    std::vector<const ScanGroup*> sources;
    std::vector<VisibilityGroup> results;
    for (const auto& group:scan.groups) {
        if (group.status!=GroupStatus::Registered || (options.sourceGroup && group.id!=options.sourceGroup)) continue;
        sources.push_back(&group);
        VisibilityGroup result; result.id=group.id;
        result.votes.resize(static_cast<std::size_t>(group.localPoints.rows()));
        results.push_back(std::move(result));
    }
    if (sources.empty()) throw std::runtime_error("No Registered source group for multiview filtering");
    for (const auto& target:scan.groups) {
        if (target.status!=GroupStatus::Registered) continue;
        const auto relevant=[&](const ScanGroup* source) {
            return source->id!=target.id && std::abs(source->id-target.id)<=options.maximumReferenceGap;
        };
        if (std::none_of(sources.begin(),sources.end(),relevant)) continue;
        // References are immutable original measurements; rejected points in
        // one group never change the evidence used for another group.
        const auto depths=depthLoader(target);
        if (depths.size()!=static_cast<std::size_t>(camera.width)*camera.height)
            throw std::runtime_error("Multiview reference depth dimensions do not match camera");
        for (std::size_t s=0;s<sources.size();++s) {
            const auto& source=*sources[s];
            if (!relevant(&source)) continue;
            const Eigen::Matrix3d R=source.global.R*target.global.R.transpose();
            const Eigen::RowVector3d t=(source.global.t-target.global.t)*target.global.R.transpose();
            for (Eigen::Index i=0;i<source.localPoints.rows();++i) {
                const Eigen::RowVector3d moved=source.localPoints.row(i)*R+t;
                double u=0,v=0;
                if (!projectPixel(moved,camera,u,v)) continue;
                auto& votes=results[s].votes[static_cast<std::size_t>(i)];
                switch (denseEvidence(depths,camera.width,camera.height,u,v,moved.z(),options)) {
                case Evidence::Support: ++votes.supports; break;
                case Evidence::Contradiction: ++votes.contradictions; break;
                case Evidence::Occluded: ++votes.occlusions; break;
                default: break;
                }
            }
        }
    }
    for (auto& result:results) {
        for (std::size_t i=0;i<result.votes.size();++i) {
            const auto& vote=result.votes[i];
            if (reject(vote.contradictions,vote.supports,options)) result.rejectedIndices.push_back(i);
            else result.keptIndices.push_back(i);
            if (vote.supports) ++result.supported;
            else if (vote.occlusions) ++result.occluded;
            else ++result.unknown;
        }
    }
    return results;
}
} // namespace

std::vector<VisibilityGroup> checkMultiviewConsistency(const ScanResult& scan,
    const VisibilityCamera& camera, const VisibilityOptions& options,
    const VisibilityDepthLoader& depthLoader, const VisibilityMeasurementLoader& measurementLoader) {
    if (camera.width<1 || camera.height<1 || !camera.K.allFinite() ||
        camera.K(0,0)<=0 || camera.K(1,1)<=0 || options.pixelBlock<1 ||
        options.maximumReferenceGap<1 || options.minimumContradictions<2 ||
        !std::isfinite(options.toleranceMM) || options.toleranceMM<=0 ||
        options.sourceGroup<0 || !std::isfinite(options.maximumInterpolationSpreadMM) ||
        options.maximumInterpolationSpreadMM<=0)
        throw std::runtime_error("Invalid multiview camera/options");
    if (options.trustedViews) {
        if (!std::isfinite(options.reliableNormalizedModulation) || options.reliableNormalizedModulation<=0 ||
            !std::isfinite(options.strongerSignalRatio) || options.strongerSignalRatio<=1 ||
            !std::isfinite(options.reliableClosureMaximum) || options.reliableClosureMaximum<=0 ||
            !std::isfinite(options.minimumViewCosine) || options.minimumViewCosine<0 || options.minimumViewCosine>1 ||
            options.normalPixelRadius<1 ||
            !std::isfinite(options.maximumNormalDepthSpanMM) || options.maximumNormalDepthSpanMM<=0 ||
            !std::isfinite(options.reprojectionUncertaintyPixels) || options.reprojectionUncertaintyPixels<0)
            throw std::runtime_error("Invalid trusted multiview options");
        return checkTrustedConsistency(scan,camera,options,measurementLoader);
    }
    if (options.strictVoting) return checkDenseConsistency(scan,camera,options,depthLoader);
    std::vector<View> views;
    for (const auto& group:scan.groups) {
        if (group.status!=GroupStatus::Registered) continue;
        View view; view.group=&group;
        view.width=(camera.width+options.pixelBlock-1)/options.pixelBlock;
        view.height=(camera.height+options.pixelBlock-1)/options.pixelBlock;
        view.cells.resize(static_cast<std::size_t>(view.width)*view.height);
        for (Eigen::Index i=0;i<group.localPoints.rows();++i) {
            int col=0,row=0; const Eigen::RowVector3d p=group.localPoints.row(i);
            if (!project(p,camera,options.pixelBlock,col,row)) continue;
            auto& cell=view.cells[static_cast<std::size_t>(row*view.width+col)];
            cell.minimum=std::min(cell.minimum,p.z()); cell.maximum=std::max(cell.maximum,p.z());
        }
        views.push_back(std::move(view));
    }
    std::vector<VisibilityGroup> results;
    for (const auto& source:views) {
        if (options.sourceGroup && source.group->id!=options.sourceGroup) continue;
        VisibilityGroup result; result.id=source.group->id;
        struct Reference { const View* view; RowTransform pose; };
        std::vector<Reference> references;
        for (const auto& target:views) {
            if (target.group==source.group || std::abs(target.group->id-source.group->id)>options.maximumReferenceGap) continue;
            RowTransform relative;
            relative.R=source.group->global.R*target.group->global.R.transpose();
            relative.t=(source.group->global.t-target.group->global.t)*target.group->global.R.transpose();
            references.push_back({&target,relative});
        }
        result.keptIndices.reserve(static_cast<std::size_t>(source.group->localPoints.rows()));
        for (Eigen::Index i=0;i<source.group->localPoints.rows();++i) {
            int supports=0, contradictions=0, occlusions=0;
            for (const auto& reference:references) {
                const Eigen::RowVector3d p=source.group->localPoints.row(i)*reference.pose.R+reference.pose.t;
                int col=0,row=0;
                if (!project(p,camera,options.pixelBlock,col,row)) continue;
                switch (evidence(*reference.view,col,row,p.z(),options.toleranceMM)) {
                case Evidence::Support: ++supports; break;
                case Evidence::Contradiction: ++contradictions; break;
                case Evidence::Occluded: ++occlusions; break;
                default: break;
                }
            }
            if (reject(contradictions,supports,options)) result.rejectedIndices.push_back(static_cast<std::size_t>(i));
            else result.keptIndices.push_back(static_cast<std::size_t>(i));
            if (supports) ++result.supported;
            else if (occlusions) ++result.occluded;
            else ++result.unknown;
        }
        results.push_back(std::move(result));
    }
    return results;
}

void runVisibilitySelfTests() {
    const auto require=[](bool ok) { if (!ok) throw std::runtime_error("Multiview visibility regression failed"); };
    View view; view.width=5; view.height=5; view.cells.resize(25);
    for (auto& cell:view.cells) { cell.minimum=400; cell.maximum=400; }
    require(evidence(view,2,2,400,1)==Evidence::Support);
    require(evidence(view,2,2,405,1)==Evidence::Occluded);
    require(evidence(view,2,2,395,1)==Evidence::Contradiction);
    view.cells[6].minimum=std::numeric_limits<double>::infinity();
    require(evidence(view,2,2,395,1)==Evidence::Unknown);
    view.cells[6].minimum=398;
    require(evidence(view,2,2,395,1)==Evidence::Unknown);
    VisibilityOptions options;
    require(!reject(1,0,options) && !reject(2,1,options) && reject(2,0,options));
    options.strictVoting=true;
    require(reject(2,1,options) && !reject(2,2,options) && !reject(0,0,options));
    VisibilityCamera camera; camera.width=100; camera.height=100;
    camera.K << 100,0,51,0,100,51,0,0,1;
    int col=0,row=0;
    require(project(Eigen::RowVector3d(0,0,400),camera,1,col,row) && col==50 && row==50);
    require(!project(Eigen::RowVector3d(0,0,-1),camera,1,col,row));
    // Three identical cameras: a foreground artifact contradicted by two
    // complete background views is rejected; a single view cannot reject it.
    ScanResult scan;
    for (int id=1;id<=3;++id) {
        ScanGroup group; group.id=id; group.status=GroupStatus::Registered;
        group.localPoints.resize(81,3);
        for (int y=0;y<9;++y) for (int x=0;x<9;++x)
            group.localPoints.row(y*9+x)<< (34.0+4*x-50)*4, (34.0+4*y-50)*4,400;
        if (id==1) group.localPoints.row(40)<<0,0,395;
        scan.groups.push_back(std::move(group));
    }
    auto result=checkMultiviewConsistency(scan,camera);
    require(std::find(result[0].rejectedIndices.begin(),result[0].rejectedIndices.end(),40)!=result[0].rejectedIndices.end());
    scan.groups[2].status=GroupStatus::Failed;
    result=checkMultiviewConsistency(scan,camera);
    require(result[0].rejectedIndices.empty());
    // A nontrivial immutable global pose must cancel correctly when projected
    // into another group with the same camera pose.
    scan.groups[2].status=GroupStatus::Registered;
    for (auto& group:scan.groups) {
        group.global.R=axisAngleMatrix(Eigen::Vector3d::UnitY(),-36);
        group.global.t<<120,4,20;
    }
    result=checkMultiviewConsistency(scan,camera);
    require(std::find(result[0].rejectedIndices.begin(),result[0].rejectedIndices.end(),40)!=result[0].rejectedIndices.end());

    // Dense mode: distinct row-vector poses (rotation + translation), measured
    // plane z=400, foreground artifact, supported point, occlusion and behind-camera.
    ScanResult denseScan;
    for (int id=1;id<=3;++id) {
        ScanGroup group; group.id=id; group.status=GroupStatus::Registered;
        group.global.R=axisAngleMatrix(Eigen::Vector3d::UnitZ(),7.0*id);
        group.global.t<<2.0*id,3.0*id,0;
        group.localPoints.resize(4,3);
        group.localPoints<<0,0,395, 0,0,400, 0,0,405, 0,0,-1;
        denseScan.groups.push_back(std::move(group));
    }
    options.strictVoting=true; options.sourceGroup=1; options.toleranceMM=0.5;
    const auto plane=[&](const ScanGroup&) { return std::vector<float>(100*100,400.0f); };
    auto denseResult=checkMultiviewConsistency(denseScan,camera,options,plane);
    require(denseResult.size()==1 && denseResult[0].id==1 && denseResult[0].rejectedIndices==std::vector<std::size_t>{0});
    require(denseResult[0].votes[0].contradictions==2 && denseResult[0].votes[1].supports==2 &&
            denseResult[0].votes[2].occlusions==2 && denseResult[0].votes[3].contradictions==0);
    require(denseResult[0].keptIndices.size()+denseResult[0].rejectedIndices.size()==4);
    denseScan.groups[2].status=GroupStatus::Failed;
    denseResult=checkMultiviewConsistency(denseScan,camera,options,plane);
    require(denseResult[0].rejectedIndices.empty() && denseResult[0].votes[0].contradictions==1);
    auto depths=plane(denseScan.groups[0]);
    require(denseEvidence(depths,100,100,50.25,50.75,395,options)==Evidence::Contradiction);
    require(denseEvidence(depths,100,100,99,50,395,options)==Evidence::Unknown);
    depths[5050]=std::numeric_limits<float>::quiet_NaN();
    require(denseEvidence(depths,100,100,50.25,50.75,395,options)==Evidence::Unknown);
    depths[5050]=402;
    require(denseEvidence(depths,100,100,50.25,50.75,395,options)==Evidence::Unknown);

    // Trusted mode: protect strong source measurements, require two stronger
    // reliable references, and retain supported, occluded or unknown points.
    denseScan.groups[2].status=GroupStatus::Registered;
    options.trustedViews=true;
    VisibilityVotes trustedVote;
    trustedVote.eligible=true; trustedVote.contradictions=3; trustedVote.supports=1;
    require(!rejectTrusted(trustedVote,options));
    trustedVote.supports=0;
    require(rejectTrusted(trustedVote,options));
    trustedVote.eligible=false;
    require(!rejectTrusted(trustedVote,options));
    bool strongSource=false, weakReferences=false, supportReference=false, edgeReference=false;
    const auto opticalPlane=[&](const ScanGroup& group) {
        VisibilityMeasurements measurements;
        const bool source=group.id==1;
        measurements.depth.assign(10000,supportReference && group.id==3 ? 395.0f : 400.0f);
        measurements.amplitudeX100.assign(10000,source ? 1000 : 5000);
        measurements.contrast.assign(10000,source ? 50 : 200);
        measurements.normalizedX10000.assign(10000,source ? (strongSource ? 8000 : 4000) : (weakReferences ? 4000 : 9000));
        measurements.closureX10000.assign(10000,100);
        if (edgeReference && !source)
            std::fill(measurements.depth.begin(),measurements.depth.end(),std::numeric_limits<float>::quiet_NaN());
        return measurements;
    };
    auto trustedResult=checkMultiviewConsistency(denseScan,camera,options,{},opticalPlane);
    require(trustedResult[0].rejectedIndices==std::vector<std::size_t>{0});
    require(trustedResult[0].votes[0].contradictions==2 && trustedResult[0].votes[1].supports==2 &&
        trustedResult[0].votes[2].occlusions==2 && !trustedResult[0].votes[3].eligible);
    strongSource=true;
    trustedResult=checkMultiviewConsistency(denseScan,camera,options,{},opticalPlane);
    require(trustedResult[0].rejectedIndices.empty() && !trustedResult[0].votes[0].eligible);
    strongSource=false; weakReferences=true;
    trustedResult=checkMultiviewConsistency(denseScan,camera,options,{},opticalPlane);
    require(trustedResult[0].rejectedIndices.empty() && trustedResult[0].votes[0].qualitySkipped==2);
    weakReferences=false; supportReference=true;
    trustedResult=checkMultiviewConsistency(denseScan,camera,options,{},opticalPlane);
    require(trustedResult[0].rejectedIndices.empty() && trustedResult[0].votes[0].supports==1);
    supportReference=false; edgeReference=true;
    trustedResult=checkMultiviewConsistency(denseScan,camera,options,{},opticalPlane);
    require(trustedResult[0].rejectedIndices.empty());
    edgeReference=false; denseScan.groups[2].status=GroupStatus::Failed;
    trustedResult=checkMultiviewConsistency(denseScan,camera,options,{},opticalPlane);
    require(trustedResult[0].rejectedIndices.empty() && trustedResult[0].votes[0].contradictions==1);

    auto geometry=opticalPlane(denseScan.groups[1]);
    double tolerance=0;
    require(reliableGeometry(geometry,camera,50,50,options,tolerance) && std::abs(tolerance-0.5)<1e-12);
    geometry.depth[50*100+46]=std::numeric_limits<float>::quiet_NaN();
    require(!reliableGeometry(geometry,camera,50,50,options,tolerance));
    geometry=opticalPlane(denseScan.groups[1]);
    for (int y=0;y<100;++y) for (int x=0;x<100;++x)
        geometry.depth[static_cast<std::size_t>(y)*100+x]=400.0f+0.2f*(x-50);
    require(reliableGeometry(geometry,camera,50,50,options,tolerance) && std::abs(tolerance-0.7)<1e-5);
    options.minimumViewCosine=0.9999;
    require(!reliableGeometry(geometry,camera,50,50,options,tolerance));

    // Forward distortion and inverse rays agree in pixel coordinates, including
    // skew, tangential distortion and MATLAB's one-based principal point.
    auto distorted=camera;
    distorted.K(0,1)=0.4; distorted.radial={0.1,-0.02,0.001}; distorted.tangential={0.003,-0.002};
    const auto restored=unprojectDepth(65.25,35.75,400,distorted);
    double u=0,v=0;
    require(projectPixel(restored.transpose(),distorted,u,v) && std::abs(u-65.25)<1e-8 && std::abs(v-35.75)<1e-8);
}

} // namespace recon
