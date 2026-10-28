#pragma once

#include "icp_registration.h"
#include <functional>

namespace recon {

enum class GroupStatus { Pending, Registered, Failed };
const char* statusName(GroupStatus status);

struct ScanGroup {
    int id = 0;
    std::string name;
    std::string localFile;
    Points localPoints;
    Points icpPoints;
    GroupStatus status = GroupStatus::Pending;
    RowTransform global;
    RowTransform relative;
    int referenceId = 0; // zero only for the first group, the fixed global anchor.
    RegistrationResult registration;
    bool recovered = false;
    std::string failureReason;
    std::vector<std::size_t> attemptIndices;
    // Optional capture-pose metadata. When present, registration uses the
    // measured schedule (eight ~45-degree pan positions and 75/90/105-degree
    // arm poses in the current sweep) instead of inferring a legacy 18-degree
    // step from the group number.
    bool poseValid = false;
    int panPosition = 0;
    double tiltNominalDeg = 0.0;
    Eigen::Matrix3d nominalPoseR = Eigen::Matrix3d::Identity();
};

struct ScanAttempt {
    int sourceId = 0;
    int referenceId = 0;
    bool backtracking = false;
    std::string trigger;
    RegistrationOptions options;
    RegistrationResult result;
    RowTransform global;
    bool selected = false;
    bool poseConstraintUsed = false;
    double poseResidualBeforeMM = 0.0;
    double poseResidualAfterMM = 0.0;
    double poseGeometryRMSEBeforeMM = 0.0;
    double poseGeometryRMSEAfterMM = 0.0;
    double poseOverlapBefore = 0.0;
    double poseOverlapAfter = 0.0;
    double elapsedSeconds = 0.0;
};

struct ScanEvent {
    int groupId = 0;
    GroupStatus from = GroupStatus::Pending;
    GroupStatus to = GroupStatus::Pending;
    std::string reason;
};

struct ScanOptions {
    // Legacy fallback for rotary_scan inputs without capture_schedule.csv.
    // Scheduled inputs replace this per attempt with their measured pose angle.
    double nominalStepDeg = 18.0;
    int preferredReferenceGap = 4;
    bool nearestAcceptedReference = true;
    RegistrationOptions registration;
    ScanOptions() { registration.mode = RegistrationMode::Hybrid; }
    int axisEstimationPairs = 6;
    int axisMinimumPairs = 3;
    double axisConsensusToleranceDeg = 3.0;
    bool estimateRotationAxis = true;
    bool usePoseMetadata = false;
    bool optimizePoses = false; // Explicit post-registration stage; pair ICP is unchanged.
};

struct AxisProbe {
    int sourceId = 0;
    int referenceId = 0;
    RegistrationResult registration;
    Eigen::Vector3d axis = Eigen::Vector3d::Zero();
    bool inlier = false;
};

struct AxisEstimation {
    bool attempted = false;
    bool reliable = false;
    Eigen::Vector3d axis = Eigen::Vector3d::UnitY();
    std::string reason;
    std::vector<AxisProbe> probes;
};

struct PoseRefinementReport {
    bool applied = false;
    int iterations = 0;
    std::size_t constraints = 0;
    double maxTranslationShiftMM = 0.0;
    double maxRotationShiftDeg = 0.0;
    double costBefore = 0.0;
    double costAfter = 0.0;
    double residualBeforeMM = 0.0;
    double residualAfterMM = 0.0;
    double geometryRMSEBeforeMM = 0.0;
    double geometryRMSEAfterMM = 0.0;
    double minimumOverlapBefore = 0.0;
    double minimumOverlapAfter = 0.0;
    double minimumOverlap = 0.65;
    double maximumRMSE = 0.75;
    double huberMM = 1.0;
    std::vector<RowTransform> originalPoses;
    std::string reason;
};

struct ScanResult {
    RegistrationOptions effectiveRegistration;
    AxisEstimation axisEstimation;
    std::vector<ScanGroup> groups;
    std::vector<ScanAttempt> attempts;
    std::vector<ScanEvent> events;
    bool finalized = false;
    bool complete = false;
    std::size_t registeredCount = 0;
    std::size_t recoveredCount = 0;
    PoseRefinementReport poseRefinement;
};

using ScanSolver = std::function<RegistrationResult(const ScanGroup&, const ScanGroup&, const RegistrationOptions&)>;
using ScanObserver = std::function<void(const ScanResult&)>;

// Export-only initial pose into anchor-local camera coordinates. Never updates
// ScanGroup::localPoints/global or applies an ICP result.
RowTransform initialCoarsePose(const ScanGroup& source, const ScanGroup& anchor,
                              const RegistrationOptions& options);

// Only immutable Registered poses can be references. Pending groups have no
// dependent registered poses, so recovery never invalidates an existing pose.
ScanResult registerScan(std::vector<ScanGroup> groups, const ScanOptions& options,
                        ScanSolver solver = {}, ScanObserver observer = {});
// Append one newly reconstructed group to an active scan without finalizing
// unresolved groups. Registered poses remain immutable; a new reference may
// backtrack and recover earlier Pending groups.
void registerScanGroup(ScanResult& scan, ScanGroup group, const ScanOptions& options,
                       ScanSolver solver = {}, ScanObserver observer = {});
void finalizeIncrementalScan(ScanResult& scan, const ScanOptions& options,
                             ScanObserver observer = {});
void checkScanDependencies(const ScanResult& result, const QualityOptions& quality);
PoseRefinementReport refineGlobalPoses(ScanResult& result, int maxIterations = 30,
                                       double minimumOverlap = 0.65,
                                       double maximumRMSE = 0.75);
std::vector<int> fusionGroupIds(const ScanResult& result);
std::vector<ScanResult> runScanSelfTests();
void runPoseGraphSelfTests();

} // namespace recon
