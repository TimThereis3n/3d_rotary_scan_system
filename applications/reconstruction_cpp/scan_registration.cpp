#include "scan_registration.h"

#include <Eigen/LU>
#include <Eigen/Geometry>
#include <algorithm>
#include <cmath>
#include <chrono>
#include <optional>
#include <set>
#include <stdexcept>

namespace recon {
namespace {

AxisEstimation estimateScanAxis(const std::vector<ScanGroup>& groups,
                                const ScanOptions& options) {
    AxisEstimation estimation;
    estimation.axis = options.registration.axis.normalized();
    estimation.attempted = options.estimateRotationAxis;
    if (!options.estimateRotationAxis) {
        estimation.reliable = true;
        estimation.reason = "Using explicitly supplied rotation axis; automatic estimation disabled";
        return estimation;
    }
    const int pairCount = std::min<int>(options.axisEstimationPairs,
        static_cast<int>(groups.size()) - 1);
    if (pairCount < options.axisMinimumPairs) {
        estimation.reason = "Not enough adjacent point-cloud pairs for axis estimation";
        return estimation;
    }
    RegistrationOptions probeOptions = options.registration;
    probeOptions.mode = RegistrationMode::FreePointToPlane;
    probeOptions.enforceAxisConsistency = false;
    std::vector<Eigen::Vector3d> axes;
    std::vector<std::size_t> probeIndices;
    for (int i = 0; i < pairCount; ++i) {
        if (groups[static_cast<std::size_t>(i)].status == GroupStatus::Failed ||
            groups[static_cast<std::size_t>(i+1)].status == GroupStatus::Failed) continue;
        AxisProbe probe;
        probe.sourceId = groups[static_cast<std::size_t>(i+1)].id;
        probe.referenceId = groups[static_cast<std::size_t>(i)].id;
        probeOptions.nominalStepDeg = options.nominalStepDeg*(probe.sourceId-probe.referenceId);
        probe.registration = markerFreeIcp(groups[static_cast<std::size_t>(i+1)].icpPoints,
            groups[static_cast<std::size_t>(i)].icpPoints, probeOptions);
        if (probe.registration.accepted) {
            probe.axis = rotationAxisOf(probe.registration.transform.R);
            if (probe.axis.norm() > 1e-10) { axes.push_back(probe.axis); probeIndices.push_back(estimation.probes.size()); }
        }
        estimation.probes.push_back(std::move(probe));
    }
    std::vector<std::size_t> inliers;
    Eigen::Vector3d estimate = Eigen::Vector3d::UnitY();
    estimation.reliable = estimateAxisConsensus(axes, options.registration.axis,
        options.axisConsensusToleranceDeg, options.axisMinimumPairs, estimate, inliers);
    if (estimation.reliable) {
        estimation.axis = estimate;
        for (const auto i:inliers) estimation.probes[probeIndices[i]].inlier=true;
        estimation.reason = "Robust consensus from accepted adjacent free-ICP probes";
        return estimation;
    }
    estimation.reason = "Adjacent free-ICP axes did not reach a majority consensus; using free registration";
    return estimation;
}

bool rigid(const RowTransform& pose) {
    return pose.R.allFinite() && pose.t.allFinite() &&
        (pose.R.transpose()*pose.R-Eigen::Matrix3d::Identity()).norm()<=1e-5 &&
        std::abs(pose.R.determinant()-1.0)<=1e-5;
}

// Return the unsigned angular distance between two measured capture poses.
// Scheduled scans interleave three arm tilts at each pan position, so the
// group-number difference is unrelated to the mechanical rotation.  The
// relative axis is retained separately by applyPosePrior(); this value is
// used only for the candidate search centre and diagnostics.
double scheduledPoseAngleDeg(const ScanGroup& source, const ScanGroup& reference) {
    if (!source.poseValid || !reference.poseValid) return std::numeric_limits<double>::quiet_NaN();
    const Eigen::Matrix3d relative = source.nominalPoseR * reference.nominalPoseR.transpose();
    const double cosine = std::clamp((relative.trace() - 1.0) * 0.5, -1.0, 1.0);
    constexpr double kRadToDeg = 57.2957795130823208768;
    return std::acos(cosine) * kRadToDeg;
}

bool alreadyTried(const ScanResult& scan, const ScanGroup& group, int referenceId) {
    return std::any_of(group.attemptIndices.begin(), group.attemptIndices.end(), [&](std::size_t index) {
        return scan.attempts.at(index).referenceId==referenceId;
    });
}

void applyPosePrior(const ScanGroup& source, const ScanGroup& reference,
                    const ScanOptions& options, RegistrationOptions& registration) {
    if (!options.usePoseMetadata || !source.poseValid || !reference.poseValid) return;

    // Row convention: R_relative maps source-local coordinates into
    // reference-local coordinates.  If R_s and R_r map each local frame into
    // the common nominal frame, then R_relative = R_s * R_r^T.
    const Eigen::Matrix3d relative = source.nominalPoseR * reference.nominalPoseR.transpose();
    Eigen::AngleAxisd angleAxis(relative);
    constexpr double kRadToDeg = 57.2957795130823208768;
    double angleDeg = angleAxis.angle() * kRadToDeg;
    Eigen::Vector3d axis = angleAxis.axis();
    if (!std::isfinite(angleDeg) || !axis.allFinite() || axis.norm() < 1e-10) {
        registration.axis = Eigen::Vector3d::UnitY();
        registration.nominalStepDeg = 0.0;
        registration.direction = 1;
        return;
    }
    // The capture schedule supplies a nominal relative pose; the configured
    // solver mode still decides whether the fitted transform is constrained.
    registration.axis = axis.normalized();
    registration.direction = 1;
    registration.nominalStepDeg = std::max(0.1, angleDeg);
    registration.halfRangeDeg = std::max(options.registration.halfRangeDeg, 10.0);
    registration.priorWeight = std::max(registration.priorWeight, 0.5);
}

void event(ScanResult& scan, ScanGroup& group, GroupStatus status, const std::string& reason) {
    scan.events.push_back({group.id,group.status,status,reason});
    group.status=status;
}

bool tryReferences(ScanResult& scan, std::size_t index, bool backtracking,
                   const std::string& trigger, const ScanOptions& options,
                   const ScanSolver& solver, const ScanObserver& observer) {
    checkRegistrationCancellation(options.registration.cancellationRequested);
    auto& group=scan.groups[index];
    if (group.status!=GroupStatus::Pending) return false;
    std::vector<std::size_t> references;
    for (std::size_t i=0;i<scan.groups.size();++i) {
        if (i!=index && scan.groups[i].status==GroupStatus::Registered &&
            !alreadyTried(scan,group,scan.groups[i].id)) references.push_back(i);
    }
    const bool scheduledMetadata = options.usePoseMetadata && group.poseValid;
    std::stable_sort(references.begin(),references.end(),[&](std::size_t a,std::size_t b) {
        if (!options.nearestAcceptedReference && scheduledMetadata &&
            scan.groups[a].poseValid && scan.groups[b].poseValid) {
            // Same arm tilt is a useful tie-breaker for exhaustive search,
            // because the relative motion is then dominated by the rotary
            // stage.  The final choice is still made from the measured ICP
            // quality, preserving the validated fallback behavior.
            constexpr double tiltToleranceDeg = 1.5;
            const bool sameTiltA = std::abs(group.tiltNominalDeg-scan.groups[a].tiltNominalDeg) <= tiltToleranceDeg;
            const bool sameTiltB = std::abs(group.tiltNominalDeg-scan.groups[b].tiltNominalDeg) <= tiltToleranceDeg;
            if (sameTiltA != sameTiltB) return sameTiltA;
            if (sameTiltA && sameTiltB) {
                const int panA=std::abs(group.panPosition-scan.groups[a].panPosition);
                const int panB=std::abs(group.panPosition-scan.groups[b].panPosition);
                if (panA!=panB) return panA<panB;
            }
        }
        const int da=std::abs(group.id-scan.groups[a].id), db=std::abs(group.id-scan.groups[b].id);
        if (da!=db) return da<db;
        return scan.groups[a].id<scan.groups[b].id;
    });
    std::optional<std::size_t> best;
    double bestRMSE=std::numeric_limits<double>::infinity();
    const auto attemptReference=[&](std::size_t referenceIndex) {
        checkRegistrationCancellation(options.registration.cancellationRequested);
        const auto& reference=scan.groups[referenceIndex];
        ScanAttempt attempt;
        attempt.sourceId=group.id; attempt.referenceId=reference.id;
        attempt.backtracking=backtracking; attempt.trigger=trigger;
        attempt.options=options.registration;
        const int signedGap=group.id-reference.id;
        const int gap=std::abs(signedGap);
        const double poseAngle = scheduledMetadata ? scheduledPoseAngleDeg(group, reference) :
            std::numeric_limits<double>::quiet_NaN();
        // A scheduled capture has three arm poses per pan position.  Its
        // nominal motion is therefore obtained from the recorded poses
        // (15°, 30°, or 45° in the current 24-group schedule), never from the
        // difference between group IDs.  The legacy 18° rule is retained
        // only for inputs without capture_schedule.csv.
        attempt.options.nominalStepDeg = std::isfinite(poseAngle) ? std::max(0.1, poseAngle) :
            options.nominalStepDeg*signedGap;
        // For a scheduled tilted scan, the measured pose supplies the actual
        // scheduled pan or 15-degree tilt motion. The old 5*group-gap rule
        // belongs to the legacy 20-view/18-degree scan and must not widen the
        // search window for the interleaved 24-group schedule.
        attempt.options.halfRangeDeg = scheduledMetadata && reference.poseValid ?
            options.registration.halfRangeDeg : std::max(options.registration.halfRangeDeg,5.0*gap);
        if (!scheduledMetadata && gap>1) attempt.options.priorWeight=2.0;
        applyPosePrior(group, reference, options, attempt.options);
        const auto started=std::chrono::steady_clock::now();
        try {
            attempt.result=solver(group,reference,attempt.options);
            checkRegistrationCancellation(options.registration.cancellationRequested);
            if (attempt.result.accepted) {
                attempt.global=composeRowTransforms(attempt.result.transform,reference.global);
                if (!rigid(attempt.result.transform) || !rigid(attempt.global) ||
                    !std::isfinite(attempt.result.verifiedRMSE) ||
                    attempt.result.verifiedRMSE>attempt.options.quality.maxRMSE ||
                    attempt.result.validation.overlap<attempt.options.quality.minOverlap ||
                    attempt.result.validation.overlap<attempt.options.quality.minimumAcceptanceOverlap ||
                    !coordinatesWithinBounds(transformPoints(group.localPoints,attempt.global),
                                               attempt.options.quality.maxGlobalCoordinateMM)) {
                    attempt.result.accepted=false;
                    attempt.result.failureReason="Relative/global pose or full-resolution global geometry failed numerical checks";
                }
            }
        } catch (const RegistrationCancelled&) { throw; }
        catch (const std::exception& error) {
            attempt.result.accepted=false; attempt.result.failureReason=error.what();
        }
        attempt.elapsedSeconds=std::chrono::duration<double>(std::chrono::steady_clock::now()-started).count();
        group.attemptIndices.push_back(scan.attempts.size());
        scan.attempts.push_back(std::move(attempt));
        const auto attemptIndex=scan.attempts.size()-1;
        const auto& recorded=scan.attempts.back();
        if (recorded.result.accepted && recorded.result.verifiedRMSE<bestRMSE) {
            bestRMSE=recorded.result.verifiedRMSE; best=attemptIndex;
        }
        if (observer) observer(scan);
    };
    // Exhaustive mode preserves MATLAB's minimum verified-RMSE choice among
    // the nearest four groups. Fast mode stops at the nearest accepted group.
    // If that window fails, both modes extend to other Registered references.
    for (const auto ref:references) {
        if (std::abs(group.id-scan.groups[ref].id)>options.preferredReferenceGap) continue;
        attemptReference(ref);
        if (best && options.nearestAcceptedReference) break;
    }
    if (!best) {
        for (const auto ref:references) {
            if (std::abs(group.id-scan.groups[ref].id)<=options.preferredReferenceGap) continue;
            attemptReference(ref);
            if (best) break;
        }
    }
    if (!best) {
        group.failureReason="No accepted reference yet; retain local cloud and wait for a new Registered reference";
        if (!references.empty()) event(scan,group,GroupStatus::Pending,trigger+": reference attempts rejected");
        if (observer) observer(scan);
        return false;
    }
    checkRegistrationCancellation(options.registration.cancellationRequested);
    auto& selected=scan.attempts[*best]; selected.selected=true;
    group.global=selected.global; group.relative=selected.result.transform;
    group.referenceId=selected.referenceId; group.registration=selected.result;
    group.recovered=backtracking; group.failureReason.clear();
    event(scan,group,GroupStatus::Registered,trigger+": accepted reference "+std::to_string(group.referenceId));
    ++scan.registeredCount;
    if (backtracking) ++scan.recoveredCount;
    // Check every dependency after recovery. Registered poses are immutable;
    // no descendants can depend on a previously Pending group.
    checkScanDependencies(scan,options.registration.quality);
    if (observer) observer(scan);
    return true;
}

} // namespace

const char* statusName(GroupStatus status) {
    switch(status) {
    case GroupStatus::Pending:return "Pending";
    case GroupStatus::Registered:return "Registered";
    case GroupStatus::Failed:return "Failed";
    }
    throw std::runtime_error("Invalid scan group state");
}

void checkScanDependencies(const ScanResult& scan,const QualityOptions& quality) {
    std::set<int> ids;
    int anchors = 0;
    for (const auto& group:scan.groups) {
        if (!ids.insert(group.id).second) throw std::runtime_error("Duplicate scan group ID");
        if (group.status!=GroupStatus::Registered) continue;
        if (!rigid(group.global) || !coordinatesWithinBounds(transformPoints(group.localPoints,group.global),quality.maxGlobalCoordinateMM))
            throw std::runtime_error("Registered group has invalid global geometry");
        if (group.referenceId==0) {
            if (++anchors != 1 || (group.global.R-Eigen::Matrix3d::Identity()).norm()>1e-12 || group.global.t.norm()>1e-12)
                throw std::runtime_error("Invalid global anchor");
            continue;
        }
        const auto parent=std::find_if(scan.groups.begin(),scan.groups.end(),[&](const ScanGroup& g){return g.id==group.referenceId;});
        if (parent==scan.groups.end() || parent->status!=GroupStatus::Registered)
            throw std::runtime_error("Registered group depends on an unreliable reference");
        const auto expected=composeRowTransforms(group.relative,parent->global);
        if ((expected.R-group.global.R).norm()>1e-10 || (expected.t-group.global.t).norm()>1e-8)
            throw std::runtime_error("Global pose does not match its relative/reference composition");
        std::set<int> ancestors{group.id};
        const ScanGroup* current=&group;
        while (current->referenceId!=0) {
            if (!ancestors.insert(current->referenceId).second) throw std::runtime_error("Cyclic scan reference graph");
            const auto found=std::find_if(scan.groups.begin(),scan.groups.end(),[&](const ScanGroup& g){return g.id==current->referenceId;});
            if (found==scan.groups.end()) throw std::runtime_error("Missing scan reference");
            current=&*found;
        }
    }
}

std::vector<int> fusionGroupIds(const ScanResult& scan) {
    std::vector<int> ids; std::set<int> unique;
    for (const auto& group:scan.groups) {
        if (group.status!=GroupStatus::Registered) continue;
        if (!unique.insert(group.id).second) throw std::runtime_error("Duplicate group in fusion");
        ids.push_back(group.id);
    }
    return ids;
}

ScanResult registerScan(std::vector<ScanGroup> groups,const ScanOptions& options,ScanSolver solver,ScanObserver observer) {
    checkRegistrationCancellation(options.registration.cancellationRequested);
    if (groups.empty()) throw std::runtime_error("No scan groups supplied");
    if (!std::isfinite(options.nominalStepDeg) || options.nominalStepDeg<=0.0 || options.preferredReferenceGap<1)
        throw std::runtime_error("Invalid scan spacing/reference options");
    std::sort(groups.begin(),groups.end(),[](const ScanGroup& a,const ScanGroup& b){return a.id<b.id;});
    std::set<int> ids;
    for (auto& group:groups) {
        if (group.id<=0 || !ids.insert(group.id).second || group.status==GroupStatus::Registered)
            throw std::runtime_error("Input group IDs must be unique and unregistered");
        if (group.localPoints.rows()==0 || group.icpPoints.rows()<6 || !group.localPoints.allFinite() || !group.icpPoints.allFinite()) {
            group.status=GroupStatus::Failed;
            if (group.failureReason.empty()) group.failureReason="Missing/invalid local cloud or fewer than six ICP points";
        }
    }
    const bool useDefaultSolver = !solver;
    if (!solver) solver=[](const ScanGroup& source,const ScanGroup& target,const RegistrationOptions& opt) {
        return markerFreeIcp(source.icpPoints,target.icpPoints,opt);
    };
    ScanOptions runtimeOptions = options;
    if (options.registration.mode == RegistrationMode::FreePointToPlane && options.estimateRotationAxis)
        runtimeOptions.registration.enforceAxisConsistency = false;
    AxisEstimation axisEstimation;
    if (useDefaultSolver && options.registration.mode == RegistrationMode::Hybrid) {
        axisEstimation = estimateScanAxis(groups, options);
        if (axisEstimation.reliable) {
            runtimeOptions.registration.axis = axisEstimation.axis;
        }
    } else {
        axisEstimation.attempted = false;
        axisEstimation.reason = "Axis estimation skipped for custom scan solver or non-hybrid mode";
    }
    ScanResult scan; scan.groups=std::move(groups);
    scan.effectiveRegistration = runtimeOptions.registration;
    scan.axisEstimation = axisEstimation;
    if (axisEstimation.attempted && !axisEstimation.reliable) {
        runtimeOptions.registration.mode = RegistrationMode::FreePointToPlane;
        runtimeOptions.registration.enforceAxisConsistency = false;
        scan.effectiveRegistration = runtimeOptions.registration;
    }
    for (std::size_t i=0;i<scan.groups.size();++i) {
        if (scan.groups[i].status!=GroupStatus::Pending) continue;
        if (scan.registeredCount==0) {
            auto& anchor=scan.groups[i];
            if (coordinatesWithinBounds(anchor.localPoints,runtimeOptions.registration.quality.maxGlobalCoordinateMM)) {
                anchor.global=RowTransform{};
                event(scan,anchor,GroupStatus::Registered,"First valid group fixes the global camera frame");
                scan.registeredCount=1;
            } else {
                anchor.failureReason="Global anchor outside coordinate bounds";
                event(scan,anchor,GroupStatus::Failed,anchor.failureReason);
            }
            if (observer) observer(scan);
            continue;
        }
        if (!tryReferences(scan,i,false,"Scan-order registration",runtimeOptions,solver,observer)) continue;
        // Each new reliable reference may rescue multiple earlier Pending groups.
        // Each ordered pair is tried once; local clouds and reliable poses never change.
        bool progress=true;
        while (progress) {
            progress=false;
            for (std::size_t pending=1;pending<i;++pending) {
                if (scan.groups[pending].status==GroupStatus::Pending &&
                    tryReferences(scan,pending,true,"New Registered reference after group "+std::to_string(scan.groups[i].id),runtimeOptions,solver,observer))
                    progress=true;
            }
        }
    }
    for (auto& group:scan.groups) {
        if (group.status==GroupStatus::Pending) {
            group.failureReason="All available Registered references exhausted; unresolved local cloud retained";
            event(scan,group,GroupStatus::Failed,group.failureReason);
        }
    }
    scan.finalized=true; scan.complete=scan.registeredCount==scan.groups.size();
    checkScanDependencies(scan,runtimeOptions.registration.quality);
    if (fusionGroupIds(scan).size()!=scan.registeredCount) throw std::runtime_error("Fusion count differs from state count");
    if (observer) observer(scan);
    return scan;
}

void registerScanGroup(ScanResult& scan, ScanGroup group, const ScanOptions& options,
                       ScanSolver solver, ScanObserver observer) {
    checkRegistrationCancellation(options.registration.cancellationRequested);
    if (scan.finalized) throw std::runtime_error("Cannot append a group to a finalized scan");
    if (!std::isfinite(options.nominalStepDeg) || options.nominalStepDeg <= 0.0 ||
        options.preferredReferenceGap < 1 || group.id <= 0)
        throw std::runtime_error("Invalid incremental scan options or group ID");
    if (!scan.groups.empty() && group.id <= scan.groups.back().id)
        throw std::runtime_error("Incremental groups must be appended in strictly increasing ID order");
    if (std::any_of(scan.groups.begin(), scan.groups.end(), [&](const ScanGroup& existing) {
            return existing.id == group.id;
        })) throw std::runtime_error("Duplicate incremental scan group ID");
    if (group.status == GroupStatus::Registered)
        throw std::runtime_error("New incremental group cannot already be Registered");
    if (group.localPoints.rows() == 0 || group.icpPoints.rows() < 6 ||
        !group.localPoints.allFinite() || !group.icpPoints.allFinite()) {
        group.status = GroupStatus::Failed;
        if (group.failureReason.empty())
            group.failureReason = "Missing/invalid local cloud or fewer than six ICP points";
    }
    if (!solver) solver = [](const ScanGroup& source, const ScanGroup& target, const RegistrationOptions& registration) {
        return markerFreeIcp(source.icpPoints, target.icpPoints, registration);
    };

    if (scan.groups.empty()) {
        scan.effectiveRegistration = options.registration;
        scan.axisEstimation.attempted = options.estimateRotationAxis;
        scan.axisEstimation.reliable = !options.estimateRotationAxis || options.usePoseMetadata;
        scan.axisEstimation.axis = options.registration.axis.normalized();
        scan.axisEstimation.reason = options.usePoseMetadata ?
            "Incremental registration uses capture-pose metadata" :
            "Incremental registration uses configured rotation axis";
    }
    scan.groups.push_back(std::move(group));
    const std::size_t index = scan.groups.size() - 1;
    auto& added = scan.groups[index];
    if (added.status == GroupStatus::Failed) {
        event(scan, added, GroupStatus::Failed, added.failureReason);
        if (observer) observer(scan);
    } else if (scan.registeredCount == 0) {
        if (coordinatesWithinBounds(added.localPoints, options.registration.quality.maxGlobalCoordinateMM)) {
            added.global = RowTransform{};
            event(scan, added, GroupStatus::Registered, "First valid group fixes the global camera frame");
            ++scan.registeredCount;
        } else {
            added.failureReason = "Global anchor outside coordinate bounds";
            event(scan, added, GroupStatus::Failed, added.failureReason);
        }
        if (observer) observer(scan);
    } else {
        if (!tryReferences(scan, index, false, "Incremental scan-order registration", options, solver, observer)) {
            // Pending groups are deliberately retained. A later accepted group
            // can provide another reference and trigger the same backtracking path.
        }
        bool progress = true;
        while (progress) {
            progress = false;
            for (std::size_t pending = 1; pending < index; ++pending) {
                if (scan.groups[pending].status == GroupStatus::Pending &&
                    tryReferences(scan, pending, true,
                        "Incremental recovery after group " + std::to_string(added.id),
                        options, solver, observer)) progress = true;
            }
        }
    }
    scan.complete = false;
    scan.finalized = false;
    checkScanDependencies(scan, options.registration.quality);
}

void finalizeIncrementalScan(ScanResult& scan, const ScanOptions& options, ScanObserver observer) {
    checkRegistrationCancellation(options.registration.cancellationRequested);
    if (scan.finalized || scan.groups.empty())
        throw std::runtime_error("Incremental scan has already finished or contains no groups");
    for (auto& group : scan.groups) {
        if (group.status != GroupStatus::Pending) continue;
        group.failureReason = "All available Registered references exhausted; unresolved local cloud retained";
        event(scan, group, GroupStatus::Failed, group.failureReason);
    }
    scan.finalized = true;
    scan.complete = scan.registeredCount == scan.groups.size();
    checkScanDependencies(scan, options.registration.quality);
    if (fusionGroupIds(scan).size() != scan.registeredCount)
        throw std::runtime_error("Incremental fusion count differs from registered group count");
    if (observer) observer(scan);
}

RowTransform initialCoarsePose(const ScanGroup& source, const ScanGroup& anchor,
                              const RegistrationOptions& options) {
    const auto& s = source.icpPoints.rows() ? source.icpPoints : source.localPoints;
    const auto& a = anchor.icpPoints.rows() ? anchor.icpPoints : anchor.localPoints;
    if (!s.rows() || !a.rows() || !s.allFinite() || !a.allFinite())
        throw std::runtime_error("Initial coarse export requires finite nonempty source and anchor clouds");
    RowTransform result;
    if (source.poseValid && anchor.poseValid)
        result.R = source.nominalPoseR * anchor.nominalPoseR.transpose();
    else
        result.R = axisAngleMatrix(options.axis, options.direction * options.nominalStepDeg * (source.id-anchor.id));
    // Match the solver's initial centroid translation, evaluated directly
    // against the common anchor; no adjacent-pose accumulation or ICP correction.
    result.t = a.colwise().mean() - s.colwise().mean() * result.R;
    if (!rigid(result)) throw std::runtime_error("Initial coarse export produced an invalid rigid pose");
    return result;
}

std::vector<ScanResult> runScanSelfTests() {
    const auto require=[](bool value,const char* message){if(!value) throw std::runtime_error(message);};
    Points world(120,3);
    for(Eigen::Index i=0;i<world.rows();++i)
        world.row(i)<<20.0*std::sin(0.7*i)+0.4*i,80.0*std::cos(0.3*i),370.0+40.0*std::sin(0.2*i);
    std::vector<ScanGroup> groups;
    const Eigen::RowVector3d center(0.0,0.0,370.0);
    for(int id=18;id<=20;++id) {
        ScanGroup group; group.id=id; group.name="group_0"+std::to_string(id);
        RowTransform global; global.R=axisAngleMatrix(Eigen::Vector3d::UnitY(),-18.0*(id-18));
        global.t=center-center*global.R;
        RowTransform inverse; inverse.R=global.R.transpose(); inverse.t=-global.t*inverse.R;
        group.localPoints=transformPoints(world,inverse); group.icpPoints=group.localPoints;
        groups.push_back(std::move(group));
    }
    const auto scenarioSolver=[](bool neverRecover) {
        return [neverRecover](const ScanGroup& source,const ScanGroup& target,const RegistrationOptions& opt) {
            if(source.id==19 && (neverRecover || target.id<19)) {
                RegistrationResult rejection;
                rejection.failureReason="Reproducible test: temporarily unavailable overlap with preceding reference; \"quoted diagnostic\"\npath=C:\\scan";
                return rejection;
            }
            return markerFreeIcp(source.icpPoints,target.icpPoints,opt);
        };
    };
    ScanOptions options; options.registration.mode=RegistrationMode::LegacyAxis;
    auto recovered=registerScan(groups,options,scenarioSolver(false));
    require(recovered.complete && recovered.registeredCount==3 && recovered.recoveredCount==1,"Pending group did not recover");
    require(recovered.groups[1].referenceId==20 && recovered.groups[1].recovered && recovered.groups[2].referenceId==18,
            "Skip/backtracking reference direction incorrect");
    for(const auto& group:recovered.groups)
        require((transformPoints(group.localPoints,group.global)-world).cwiseAbs().maxCoeff()<1e-8,"Recovered global pose is incorrect");
    require(fusionGroupIds(recovered)==std::vector<int>({18,19,20}),"Recovery duplicated or omitted a fusion group");
    bool saw36=false,sawReverse=false,sawPending=false;
    for(const auto& a:recovered.attempts) {
        if(a.sourceId==20 && a.referenceId==18) saw36=a.options.nominalStepDeg==36.0 && a.options.halfRangeDeg==10.0;
        if(a.sourceId==19 && a.referenceId==20) sawReverse=a.options.nominalStepDeg==-18.0 && a.result.accepted && a.backtracking;
    }
    for(const auto& e:recovered.events) if(e.groupId==19 && e.to==GroupStatus::Pending) sawPending=true;
    require(saw36 && sawReverse && sawPending,"Required 19/20 transition/search trace missing");
    ScanResult incremental;
    registerScanGroup(incremental, groups[0], options, scenarioSolver(false));
    registerScanGroup(incremental, groups[1], options, scenarioSolver(false));
    require(incremental.groups[1].status == GroupStatus::Pending,
        "Incremental registration did not retain a temporarily rejected group as Pending");
    registerScanGroup(incremental, groups[2], options, scenarioSolver(false));
    require(!incremental.finalized && incremental.complete == false && incremental.registeredCount == 3 &&
        incremental.recoveredCount == 1 && incremental.groups[1].referenceId == 20 &&
        fusionGroupIds(incremental) == std::vector<int>({18,19,20}),
        "Incremental registration/backtracking did not preserve unique valid global poses");
    finalizeIncrementalScan(incremental, options);
    require(incremental.finalized && incremental.complete,
        "Incremental scan did not finalize after all valid groups were registered");
    ScanResult stoppedScan;
    ScanOptions stoppedOptions=options;
    bool stop=false;int attempted=0;
    stoppedOptions.registration.cancellationRequested=[&]{return stop;};
    registerScanGroup(stoppedScan,groups[0],stoppedOptions);
    registerScanGroup(stoppedScan,groups[1],stoppedOptions);
    const auto firstPose=stoppedScan.groups[1].global;
    const auto beforeAttempts=stoppedScan.attempts.size();
    bool cancelled=false;
    try {
        registerScanGroup(stoppedScan,groups[2],stoppedOptions,
            [&](const ScanGroup&,const ScanGroup&,const RegistrationOptions&) {
                ++attempted;stop=true;return RegistrationResult{};
            });
    } catch(const RegistrationCancelled&) {cancelled=true;}
    require(cancelled && attempted==1 && stoppedScan.attempts.size()==beforeAttempts &&
        stoppedScan.registeredCount==2 && !stoppedScan.finalized &&
        (stoppedScan.groups[1].global.R-firstPose.R).norm()==0 &&
        (stoppedScan.groups[1].global.t-firstPose.t).norm()==0,
        "Stop continued to another reference/backtrack or changed an accepted pose");
    cancelled=false;
    try {finalizeIncrementalScan(stoppedScan,stoppedOptions);}
    catch(const RegistrationCancelled&) {cancelled=true;}
    require(cancelled && !stoppedScan.finalized,"Stopped incremental scan finalized or enabled fusion");
    auto unresolvedIncremental = ScanResult{};
    registerScanGroup(unresolvedIncremental, groups[0], options, scenarioSolver(true));
    registerScanGroup(unresolvedIncremental, groups[1], options, scenarioSolver(true));
    registerScanGroup(unresolvedIncremental, groups[2], options, scenarioSolver(true));
    finalizeIncrementalScan(unresolvedIncremental, options);
    require(!unresolvedIncremental.complete && unresolvedIncremental.registeredCount == 2 &&
        unresolvedIncremental.groups[1].status == GroupStatus::Failed &&
        fusionGroupIds(unresolvedIncremental) == std::vector<int>({18,20}),
        "Incremental finalization misreported or merged a rejected group");
    auto unresolved=registerScan(groups,options,scenarioSolver(true));
    require(!unresolved.complete && unresolved.registeredCount==2 && unresolved.groups[1].status==GroupStatus::Failed &&
        unresolved.groups[1].localPoints.rows()==world.rows() && unresolved.groups[1].attemptIndices.size()==2 &&
        fusionGroupIds(unresolved)==std::vector<int>({18,20}),"Failed group was discarded, merged or misreported");
    const auto savedLocal = groups[1].localPoints;
    const auto coarse = initialCoarsePose(groups[1],groups[0],options.registration);
    require((transformPoints(groups[1].localPoints,coarse)-world).cwiseAbs().maxCoeff()<1e-8,
            "Initial coarse export has wrong legacy direction or centroid translation");
    auto scheduledAnchor=groups[0],scheduledSource=groups[1];
    scheduledAnchor.poseValid=scheduledSource.poseValid=true;
    scheduledAnchor.nominalPoseR=axisAngleMatrix(Eigen::Vector3d::UnitX(),15.0);
    scheduledSource.nominalPoseR=coarse.R*scheduledAnchor.nominalPoseR;
    const auto scheduled=initialCoarsePose(scheduledSource,scheduledAnchor,options.registration);
    require((scheduled.R-coarse.R).norm()<1e-10 && (scheduled.t-coarse.t).norm()<1e-10,
            "Initial coarse export repeats anchor rotation or reverses scheduled pose order");
    const auto anchorPose=initialCoarsePose(scheduledAnchor,scheduledAnchor,options.registration);
    require((anchorPose.R-Eigen::Matrix3d::Identity()).norm()<1e-10 && anchorPose.t.norm()<1e-10 &&
            (groups[1].localPoints-savedLocal).norm()==0,
            "Initial coarse export changes anchor or source local coordinates");
    auto invalidGroups=groups; invalidGroups[0].localPoints(0,0)=5001.0;
    auto invalid=registerScan(invalidGroups,options);
    require(!invalid.complete && invalid.registeredCount==2 && invalid.groups[1].referenceId==0 &&
        fusionGroupIds(invalid)==std::vector<int>({19,20}),"Failed first group prevented a later valid anchor");
    ScanResult invalidIncremental;
    for (const auto& group:invalidGroups) registerScanGroup(invalidIncremental,group,options);
    finalizeIncrementalScan(invalidIncremental,options);
    require(!invalidIncremental.complete && invalidIncremental.registeredCount==2 &&
        invalidIncremental.groups[1].referenceId==0 && fusionGroupIds(invalidIncremental)==std::vector<int>({19,20}),
        "Incremental scan could not recover from an invalid first group");
    return {std::move(recovered),std::move(unresolved),std::move(invalid)};
}

} // namespace recon
