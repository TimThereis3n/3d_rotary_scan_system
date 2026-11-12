#pragma once

#include <Eigen/Core>
#include <functional>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

namespace recon {

using CancellationCheck = std::function<bool()>;
class RegistrationCancelled : public std::runtime_error {
public:
    RegistrationCancelled() : std::runtime_error("Registration cancelled by stop request") {}
};
inline void checkRegistrationCancellation(const CancellationCheck& requested) {
    if (requested && requested()) throw RegistrationCancelled();
}

using Points = Eigen::Matrix<double, Eigen::Dynamic, 3, Eigen::RowMajor>;

// MATLAB row convention: P_target = P_source * R + t.
struct RowTransform {
    Eigen::Matrix3d R = Eigen::Matrix3d::Identity();
    Eigen::RowVector3d t = Eigen::RowVector3d::Zero();
};

struct QualityOptions {
    double maxTranslationMM = 2000.0;
    double distanceMM = 5.0;
    double minOverlap = 0.30;
    double maxRMSE = 5.0;
    double maxGlobalCoordinateMM = 5000.0;
    // Acceptance only. Keep minOverlap's MATLAB RMSE trimming fraction intact.
    double minimumAcceptanceOverlap = 0.30;
};

enum class RegistrationMode { LegacyAxis, AxisPointToPlane, FreePointToPlane, Hybrid };
const char* registrationModeName(RegistrationMode mode);

struct RegistrationOptions {
    RegistrationMode mode = RegistrationMode::LegacyAxis;
    double nominalStepDeg = 18.0; // Signed group difference before direction is applied.
    double halfRangeDeg = 10.0;
    double searchStepDeg = 2.0;
    Eigen::Vector3d axis = Eigen::Vector3d(0.0, 1.0, 0.0);
    int direction = -1;
    double priorWeight = 0.20;
    double inlierRatio = 0.35;
    int maxIterations = 40;
    int normalNeighbors = 12;
    double maxAxisDeviationDeg = 3.0;
    bool enforceAxisConsistency = true;
    int candidateThreads = 2; // Bounded parallelism; deterministic serial candidate ranking.
    CancellationCheck cancellationRequested; // Also called by candidate workers; must be thread-safe.
    QualityOptions quality;
};

struct Validation {
    double rmse = std::numeric_limits<double>::infinity();
    double forwardOverlap = 0.0;
    double backwardOverlap = 0.0;
    double overlap = 0.0;
    std::string rejection;
};

struct Candidate {
    std::string method;
    double axisDeviationDeg = std::numeric_limits<double>::quiet_NaN();
    double seedDeg = 0.0;
    double rmseMM = std::numeric_limits<double>::quiet_NaN();
    double fittedRotationDeg = std::numeric_limits<double>::quiet_NaN();
    double axisProjectedDeg = std::numeric_limits<double>::quiet_NaN();
    double angleErrorDeg = std::numeric_limits<double>::quiet_NaN();
    double score = std::numeric_limits<double>::infinity();
    double translationMM = std::numeric_limits<double>::quiet_NaN();
    Validation validation;
    std::string errorMessage;
    int iterations = 0;
    bool converged = false;
    RowTransform transform;
};

struct RegistrationResult {
    std::string method;
    bool usedFallback = false;
    std::string fallbackReason;
    bool accepted = false;
    RowTransform transform;
    double verifiedRMSE = std::numeric_limits<double>::infinity();
    double selectedStepDeg = std::numeric_limits<double>::quiet_NaN();
    double fittedAngleDeg = std::numeric_limits<double>::quiet_NaN();
    Validation validation;
    std::vector<Candidate> candidates;
    std::string failureReason;
};

Eigen::Matrix3d axisAngleMatrix(const Eigen::Vector3d& axis, double angleDeg);
Points transformPoints(const Points& source, const RowTransform& transform);
RowTransform composeRowTransforms(const RowTransform& relative, const RowTransform& reference);
Eigen::Matrix4d columnHomogeneousMatrix(const RowTransform& transform);
bool coordinatesWithinBounds(const Points& points, double maxCoordinateMM);
Validation validateIcpCandidate(const Points& source, const Points& target,
                                const RowTransform& transform, const QualityOptions& quality);
// Reuse the existing double-precision exact search for final-pose loop checks.
std::vector<double> nearestSquaredDistances(const Points& queries,const Points& reference);
RegistrationResult markerFreeIcp(const Points& source, const Points& target,
                                 const RegistrationOptions& options);
Eigen::Vector3d rotationAxisOf(const Eigen::Matrix3d& rotation);
// Robust consensus of signed axes, with identical row-vector conventions.
bool estimateAxisConsensus(const std::vector<Eigen::Vector3d>& axes,
                           const Eigen::Vector3d& nominalAxis, double toleranceDeg,
                           int minimumPairs, Eigen::Vector3d& estimate,
                           std::vector<std::size_t>& inliers);
void runRegistrationSelfTests();

} // namespace recon
