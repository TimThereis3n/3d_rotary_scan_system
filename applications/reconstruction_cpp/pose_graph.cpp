#include "scan_registration.h"

#include <Eigen/Cholesky>
#include <Eigen/Geometry>
#include <algorithm>
#include <cmath>
#include <map>
#include <stdexcept>

namespace recon {
namespace {
constexpr double degrees = 57.2957795130823208768;
using Residual = Eigen::Matrix<double,18,1>;
using Jacobian = Eigen::Matrix<double,18,6>;

struct Edge {
    std::size_t attempt, source, reference;
    Points probes;
    double weight;
};

RowTransform relativePose(const RowTransform& source, const RowTransform& reference) {
    RowTransform result;
    result.R = source.R * reference.R.transpose();
    result.t = (source.t-reference.t) * reference.R.transpose();
    return result;
}

// Increment in the global frame, rotating about the object rather than the
// camera origin (~400 mm away). Translation increments are mm, rotations rad.
RowTransform increment(const RowTransform& pose, const Eigen::Matrix<double,6,1>& delta,
                       const Eigen::RowVector3d& center) {
    const Eigen::Vector3d rotation = delta.tail<3>();
    const double angle = rotation.norm();
    const Eigen::Matrix3d R = angle > 1e-15 ?
        axisAngleMatrix(rotation/angle,angle*degrees) : Eigen::Matrix3d::Identity();
    RowTransform result;
    result.R = pose.R*R;
    result.t = (pose.t-center)*R+center+delta.head<3>().transpose();
    return result;
}

Residual residual(const Edge& edge, const ScanResult& scan,
                  const RowTransform& source, const RowTransform& reference) {
    const auto predicted = composeRowTransforms(scan.attempts[edge.attempt].result.transform,reference);
    const Points differences = (transformPoints(edge.probes,source)-transformPoints(edge.probes,predicted))/std::sqrt(6.0);
    Residual r;
    for (int i=0;i<6;++i) r.segment<3>(3*i)=differences.row(i).transpose();
    return r;
}

double robustCost(double norm, double huber) {
    return norm<=huber ? 0.5*norm*norm : huber*(norm-0.5*huber);
}

double cost(const std::vector<Edge>& edges,const ScanResult& scan,
            const std::vector<RowTransform>& poses,double huber) {
    double result=0;
    for (const auto& e:edges)
        result+=e.weight*robustCost(residual(e,scan,poses[e.source],poses[e.reference]).norm(),huber);
    return result;
}

double rotationDistance(const RowTransform& a,const RowTransform& b) {
    return std::acos(std::clamp(((a.R*b.R.transpose()).trace()-1.0)*0.5,-1.0,1.0))*degrees;
}
} // namespace

PoseRefinementReport refineGlobalPoses(ScanResult& scan,int maxIterations,
                                       double minimumOverlap,double maximumRMSE) {
    if (maxIterations<1 || !std::isfinite(minimumOverlap) || minimumOverlap<0 || minimumOverlap>1 ||
        !std::isfinite(maximumRMSE) || maximumRMSE<=0)
        throw std::runtime_error("Invalid pose graph options");
    checkScanDependencies(scan,scan.effectiveRegistration.quality);
    PoseRefinementReport report;
    report.minimumOverlap=minimumOverlap; report.maximumRMSE=maximumRMSE;
    std::map<int,std::size_t> indices;
    std::vector<RowTransform> poses;
    std::vector<int> variables(scan.groups.size(),-1);
    int count=0;
    for (std::size_t i=0;i<scan.groups.size();++i) {
        poses.push_back(scan.groups[i].global);
        if (scan.groups[i].status!=GroupStatus::Registered) continue;
        indices.emplace(scan.groups[i].id,i);
        if (i>0) variables[i]=count++;
    }
    report.originalPoses=poses;
    std::vector<Edge> edges;
    for (std::size_t k=0;k<scan.attempts.size();++k) {
        auto& a=scan.attempts[k];
        a.poseConstraintUsed=false;
        if (!a.result.accepted || !indices.count(a.sourceId) || !indices.count(a.referenceId) ||
            !std::isfinite(a.result.verifiedRMSE) || !std::isfinite(a.result.validation.overlap)) continue;
        // Always retain selected tree edges to avoid disconnecting a weakly
        // observed group. Additional constraints need stronger quality than
        // the original ICP acceptance gate. Neither changes ICP thresholds.
        if (!a.selected && (a.result.validation.overlap<minimumOverlap || a.result.verifiedRMSE>maximumRMSE)) continue;
        const auto i=indices.at(a.sourceId), j=indices.at(a.referenceId);
        const auto& cloud=scan.groups[i].icpPoints;
        if (cloud.rows()<6) continue;
        const Eigen::RowVector3d center=cloud.colwise().mean();
        const double radius=std::clamp(std::sqrt((cloud.rowwise()-center).squaredNorm()/cloud.rows()),10.0,80.0);
        Edge e{k,i,j,Points(6,3),0};
        for (int axis=0;axis<3;++axis) {
            e.probes.row(2*axis)=center; e.probes(2*axis,axis)+=radius;
            e.probes.row(2*axis+1)=center; e.probes(2*axis+1,axis)-=radius;
        }
        e.weight=std::pow(a.result.validation.overlap/std::max(0.2,a.result.verifiedRMSE),2);
        a.poseConstraintUsed=true;
        a.poseResidualBeforeMM=residual(e,scan,poses[i],poses[j]).norm();
        a.poseResidualAfterMM=a.poseResidualBeforeMM;
        report.residualBeforeMM+=a.poseResidualBeforeMM;
        edges.push_back(std::move(e));
    }
    report.constraints=edges.size();
    if (!edges.empty()) report.residualBeforeMM/=edges.size();
    report.residualAfterMM=report.residualBeforeMM;
    report.costBefore=cost(edges,scan,poses,report.huberMM); report.costAfter=report.costBefore;
    if (count<1 || edges.size()<=static_cast<std::size_t>(count)) {
        report.reason="No redundant accepted constraints; preserve the original registration tree";
        return report;
    }
    const Eigen::RowVector3d pivot=scan.groups.front().icpPoints.colwise().mean();
    double damping=1e-3;
    for (int iteration=0;iteration<maxIterations;++iteration) {
        const int dimension=6*count;
        Eigen::MatrixXd H=Eigen::MatrixXd::Zero(dimension,dimension);
        Eigen::VectorXd gradient=Eigen::VectorXd::Zero(dimension);
        for (const auto& e:edges) {
            const Residual r=residual(e,scan,poses[e.source],poses[e.reference]);
            const double weight=e.weight*std::min(1.0,report.huberMM/std::max(1e-12,r.norm()));
            Jacobian Js=Jacobian::Zero(),Jr=Jacobian::Zero();
            for (int c=0;c<6;++c) {
                const double epsilon=c<3 ? 1e-4 : 1e-6;
                Eigen::Matrix<double,6,1> delta=Eigen::Matrix<double,6,1>::Zero(); delta(c)=epsilon;
                if (variables[e.source]>=0)
                    Js.col(c)=(residual(e,scan,increment(poses[e.source],delta,pivot),poses[e.reference])-r)/epsilon;
                if (variables[e.reference]>=0)
                    Jr.col(c)=(residual(e,scan,poses[e.source],increment(poses[e.reference],delta,pivot))-r)/epsilon;
            }
            const int s=variables[e.source]*6,t=variables[e.reference]*6;
            if (s>=0) { H.block<6,6>(s,s).noalias()+=weight*Js.transpose()*Js; gradient.segment<6>(s).noalias()+=weight*Js.transpose()*r; }
            if (t>=0) { H.block<6,6>(t,t).noalias()+=weight*Jr.transpose()*Jr; gradient.segment<6>(t).noalias()+=weight*Jr.transpose()*r; }
            if (s>=0 && t>=0) {
                const Eigen::Matrix<double,6,6> cross=weight*Js.transpose()*Jr;
                H.block<6,6>(s,t)+=cross; H.block<6,6>(t,s)+=cross.transpose();
            }
        }
        for (int d=0;d<dimension;++d) H(d,d)+=damping*std::max(1.0,H(d,d));
        const Eigen::LDLT<Eigen::MatrixXd> factor(H);
        if (factor.info()!=Eigen::Success) break;
        const Eigen::VectorXd delta=factor.solve(-gradient);
        if (!delta.allFinite()) break;
        auto trial=poses;
        for (std::size_t i=1;i<trial.size();++i) if (variables[i]>=0)
            trial[i]=increment(poses[i],delta.segment<6>(6*variables[i]),pivot);
        const double next=cost(edges,scan,trial,report.huberMM);
        ++report.iterations;
        if (std::isfinite(next) && next<report.costAfter) {
            const double improvement=report.costAfter-next;
            poses=std::move(trial); report.costAfter=next; damping=std::max(1e-9,damping*0.3);
            if (improvement<1e-10 || delta.norm()<1e-7) break;
        } else { damping*=10; if (damping>1e10) break; }
    }
    // Validate the actual geometry, independently of the graph objective.
    // A lower graph residual alone cannot prove an ICP edge remains correct.
    bool valid=report.costAfter+1e-10<report.costBefore;
    double geometryBefore=0,geometryAfter=0,totalWeight=0;
    double minimumOverlapBefore=1.0,minimumOverlapAfter=1.0;
    bool selectedEdgeDegraded=false;
    for (const auto& e:edges) {
        const auto& source=scan.groups[e.source]; const auto& target=scan.groups[e.reference];
        const auto& q=scan.attempts[e.attempt].options.quality;
        const auto before=validateIcpCandidate(source.icpPoints,target.icpPoints,
            relativePose(report.originalPoses[e.source],report.originalPoses[e.reference]),q);
        const auto after=validateIcpCandidate(source.icpPoints,target.icpPoints,relativePose(poses[e.source],poses[e.reference]),q);
        if (!after.rejection.empty() || !std::isfinite(after.rmse)) valid=false;
        auto& attempt=scan.attempts[e.attempt];
        attempt.poseGeometryRMSEBeforeMM=before.rmse;
        attempt.poseGeometryRMSEAfterMM=after.rmse;
        attempt.poseOverlapBefore=before.overlap;
        attempt.poseOverlapAfter=after.overlap;
        geometryBefore+=e.weight*before.rmse; geometryAfter+=e.weight*after.rmse; totalWeight+=e.weight;
        minimumOverlapBefore=std::min(minimumOverlapBefore,before.overlap);
        minimumOverlapAfter=std::min(minimumOverlapAfter,after.overlap);
        // The selected tree edges originally made each group usable. They
        // must not be materially degraded by the redundant solve.
        if (attempt.selected &&
            (after.rmse>before.rmse*1.02+0.01 || after.overlap+0.01<before.overlap))
            selectedEdgeDegraded=true;
    }
    if (totalWeight>0) {
        report.geometryRMSEBeforeMM=geometryBefore/totalWeight;
        report.geometryRMSEAfterMM=geometryAfter/totalWeight;
        report.minimumOverlapBefore=minimumOverlapBefore;
        report.minimumOverlapAfter=minimumOverlapAfter;
        // Probe-point cost is only an approximate graph objective. Require
        // the independent point-cloud metrics to stay at least as good.
        if (geometryAfter>geometryBefore+1e-6 ||
            minimumOverlapAfter+0.01<minimumOverlapBefore || selectedEdgeDegraded)
            valid=false;
    }
    for (std::size_t i=0;i<scan.groups.size();++i) {
        if (scan.groups[i].status!=GroupStatus::Registered) continue;
        if (!poses[i].R.allFinite() || !poses[i].t.allFinite() ||
            !coordinatesWithinBounds(transformPoints(scan.groups[i].localPoints,poses[i]),scan.effectiveRegistration.quality.maxGlobalCoordinateMM)) valid=false;
    }
    if (!valid) {
        report.costAfter=report.costBefore;
        report.reason="Retained original poses: graph or independent ICP geometry checks failed";
        return report;
    }
    report.applied=true; report.residualAfterMM=0;
    for (const auto& e:edges) {
        auto& a=scan.attempts[e.attempt];
        a.poseResidualAfterMM=residual(e,scan,poses[e.source],poses[e.reference]).norm();
        report.residualAfterMM+=a.poseResidualAfterMM;
    }
    report.residualAfterMM/=edges.size();
    for (std::size_t i=0;i<scan.groups.size();++i) {
        auto& group=scan.groups[i]; if (group.status!=GroupStatus::Registered) continue;
        report.maxTranslationShiftMM=std::max(report.maxTranslationShiftMM,(poses[i].t-group.global.t).norm());
        report.maxRotationShiftDeg=std::max(report.maxRotationShiftDeg,rotationDistance(poses[i],group.global));
        group.global=poses[i];
        if (group.referenceId) group.relative=relativePose(group.global,poses[indices.at(group.referenceId)]);
    }
    // attempt.result.transform and group.registration retain the original ICP
    // measurements. group.relative is now the derived, optimized tree edge.
    report.reason="Fixed first group; robust redundant-edge optimization passed pose and geometry checks";
    checkScanDependencies(scan,scan.effectiveRegistration.quality);
    return report;
}

void runPoseGraphSelfTests() {
    const auto require=[](bool value,const char* message) { if(!value) throw std::runtime_error(message); };
    ScanResult scan; scan.registeredCount=3;
    Points world(120,3);
    for (int i=0;i<120;++i) world.row(i)<<20*std::sin(i*0.7),30*std::cos(i*0.3),400+15*std::sin(i*0.2);
    const Eigen::RowVector3d center(0,0,400);
    std::vector<RowTransform> truth(3);
    for (int i=0;i<3;++i) {
        truth[i].R=axisAngleMatrix(Eigen::Vector3d::UnitY(),-20.0*i);
        truth[i].t=center-center*truth[i].R;
        ScanGroup group; group.id=i+1; group.status=GroupStatus::Registered; group.referenceId=i;
        RowTransform inverse; inverse.R=truth[i].R.transpose(); inverse.t=-truth[i].t*inverse.R;
        group.localPoints=transformPoints(world,inverse); group.icpPoints=group.localPoints;
        group.global=truth[i]; group.global.t.x()+=0.8*i;
        if (i) group.relative=relativePose(group.global,scan.groups.back().global);
        scan.groups.push_back(group);
    }
    for (int s=1;s<3;++s) for (int r=0;r<s;++r) {
        ScanAttempt a; a.sourceId=s+1; a.referenceId=r+1; a.selected=r==s-1;
        a.result.accepted=true; a.result.verifiedRMSE=0.2; a.result.validation.overlap=1;
        a.result.transform=relativePose(truth[s],truth[r]); scan.attempts.push_back(a);
    }
    const auto report=refineGlobalPoses(scan);
    require(report.applied && report.residualAfterMM<1e-5,"Pose graph did not remove synthetic accumulated drift");
    require(scan.groups[0].global.R.isIdentity(0) && scan.groups[0].global.t.isZero(0),"Pose graph moved anchor");
    for (int i=0;i<3;++i)
        require((transformPoints(scan.groups[i].localPoints,scan.groups[i].global)-world).cwiseAbs().maxCoeff()<1e-4,
            "Pose graph transform direction or update is wrong");
    require((scan.attempts[0].result.transform.R-relativePose(truth[1],truth[0]).R).norm()==0,
        "Pose graph overwrote ICP measurement");
    require(fusionGroupIds(scan)==std::vector<int>({1,2,3}),"Pose graph duplicated fusion groups");
    ScanAttempt bad=scan.attempts.back(); bad.result.accepted=false; bad.result.transform.t.x()=100;
    scan.attempts.push_back(bad); const auto unchanged=refineGlobalPoses(scan);
    require(!scan.attempts.back().poseConstraintUsed && !unchanged.applied,"Rejected edge entered graph or exact solution drifted");
    scan.attempts.erase(scan.attempts.begin()+1);
    const auto tree=refineGlobalPoses(scan);
    require(!tree.applied,"Unconstrained tree incorrectly optimized");
}
} // namespace recon
