#include "icp_registration.h"

#include <Eigen/LU>
#include <Eigen/Eigenvalues>
#include <flann/flann.hpp>
#include <algorithm>
#include <cmath>
#include <iostream>
#include <memory>
#include <numeric>
#include <stdexcept>
#include <future>
#include <atomic>
#include <thread>
#include <chrono>

namespace recon {
namespace {
constexpr double kPi = 3.1415926535897932384626433832795;
constexpr double kDegrees = 180.0 / kPi;

Eigen::Vector3d normalizedAxis(const Eigen::Vector3d& axis) {
    const double norm = axis.norm();
    if (!axis.allFinite() || norm <= std::numeric_limits<double>::epsilon()) {
        throw std::runtime_error("rotationAxis must be finite and non-zero.");
    }
    return axis / norm;
}

Eigen::Matrix3d skewMatrix(const Eigen::Vector3d& a) {
    Eigen::Matrix3d K;
    K << 0.0, -a.z(), a.y(), a.z(), 0.0, -a.x(), -a.y(), a.x(), 0.0;
    return K;
}

struct Neighbors {
    std::vector<int> indices;
    std::vector<double> squaredDistances;
};

// PCL's FLANN dependency supports a double-precision exact KD tree. Use it
// here because MATLAB knnsearch evaluates moved double coordinates; converting
// each query to pcl::PointXYZ (float32) can change ICP correspondences.
class ExactSearch {
public:
    explicit ExactSearch(const Points& points, CancellationCheck cancelled = {}) : points_(points),
        cancelled_(std::move(cancelled)),
        matrix_(points_.data(), static_cast<std::size_t>(points_.rows()), 3) {
        checkRegistrationCancellation(cancelled_);
        if (points_.rows() == 0 || !points_.allFinite()) {
            throw std::runtime_error("Exact search requires a non-empty finite cloud.");
        }
        index_ = std::make_unique<flann::Index<flann::L2<double>>>(
            matrix_, flann::KDTreeSingleIndexParams(10));
        index_->buildIndex();
        checkRegistrationCancellation(cancelled_);
    }

    Neighbors query(const Points& points) const {
        checkRegistrationCancellation(cancelled_);
        if (!points.allFinite()) throw std::runtime_error("Non-finite nearest-neighbor query.");
        Neighbors result;
        result.indices.resize(static_cast<std::size_t>(points.rows()));
        result.squaredDistances.resize(static_cast<std::size_t>(points.rows()));
        const auto size=static_cast<std::size_t>(points.rows());
        const auto block=cancelled_?std::size_t(2048):std::max<std::size_t>(1,size);
        for(std::size_t first=0;first<size;first+=block) {
            checkRegistrationCancellation(cancelled_);
            const auto count=std::min(block,size-first);
            flann::Matrix<double> queries(const_cast<double*>(points.data())+3*first,count,3);
            flann::Matrix<int> indices(result.indices.data()+first,count,1);
            flann::Matrix<double> distances(result.squaredDistances.data()+first,count,1);
            index_->knnSearch(queries,indices,distances,1,flann::SearchParams(-1,0.0f,true));
        }
        for (Eigen::Index i = 0; i < points.rows(); ++i) {
            if(i%2048==0) checkRegistrationCancellation(cancelled_);
            const int match = result.indices[static_cast<std::size_t>(i)];
            if (match < 0 || match >= points_.rows()) throw std::runtime_error("Invalid exact nearest neighbor.");
            // Recompute in double using the same Euclidean definition as knnsearch.
            result.squaredDistances[static_cast<std::size_t>(i)] = (points.row(i) - points_.row(match)).squaredNorm();
        }
        return result;
    }

    Points normals(int neighborCount) const {
        checkRegistrationCancellation(cancelled_);
        const std::size_t k = std::min<std::size_t>(static_cast<std::size_t>(neighborCount),
                                                   static_cast<std::size_t>(points_.rows()));
        if (k < 6) throw std::runtime_error("At least six neighbors are needed for surface normals");
        std::vector<int> neighbors(static_cast<std::size_t>(points_.rows()) * k);
        std::vector<double> distances(neighbors.size());
        const auto size=static_cast<std::size_t>(points_.rows());
        const auto block=cancelled_?std::size_t(2048):size;
        for(std::size_t first=0;first<size;first+=block) {
            checkRegistrationCancellation(cancelled_);
            const auto count=std::min(block,size-first);
            flann::Matrix<double> queries(const_cast<double*>(points_.data())+3*first,count,3);
            flann::Matrix<int> indices(neighbors.data()+first*k,count,k);
            flann::Matrix<double> squared(distances.data()+first*k,count,k);
            index_->knnSearch(queries,indices,squared,static_cast<int>(k),flann::SearchParams(-1,0.0f,true));
        }
        Points result(points_.rows(), 3);
        for (Eigen::Index i = 0; i < points_.rows(); ++i) {
            if(i%256==0) checkRegistrationCancellation(cancelled_);
            Eigen::Vector3d center = Eigen::Vector3d::Zero();
            for (std::size_t j = 0; j < k; ++j) center += points_.row(neighbors[static_cast<std::size_t>(i)*k+j]).transpose();
            center /= static_cast<double>(k);
            Eigen::Matrix3d covariance = Eigen::Matrix3d::Zero();
            for (std::size_t j = 0; j < k; ++j) {
                const Eigen::Vector3d delta = points_.row(neighbors[static_cast<std::size_t>(i)*k+j]).transpose()-center;
                covariance.noalias() += delta*delta.transpose();
            }
            Eigen::SelfAdjointEigenSolver<Eigen::Matrix3d> eigen(covariance);
            if (eigen.info() != Eigen::Success || eigen.eigenvalues()(1) <= 1e-12)
                result.row(i).setZero();
            else result.row(i) = eigen.eigenvectors().col(0).transpose();
        }
        return result;
    }
private:
    Points points_;
    CancellationCheck cancelled_;
    flann::Matrix<double> matrix_;
    std::unique_ptr<flann::Index<flann::L2<double>>> index_;
};

struct Fit {
    double angleDeg = 0.0;
    RowTransform transform;
    double rmse = std::numeric_limits<double>::infinity();
    int iterations = 0;
    bool converged = false;
};

Fit pointToPlaneIcp(const Points& source, const Points& target, const ExactSearch& search,
                   const Points& normals, const Eigen::Vector3d& axis, double seed,
                   double lower, double upper, const RegistrationOptions& options, bool freeRotation) {
    Fit fit;
    fit.angleDeg = seed;
    fit.transform.R = axisAngleMatrix(axis, seed);
    fit.transform.t = target.colwise().mean() - source.colwise().mean()*fit.transform.R;
    const int dimensions = freeRotation ? 6 : 4;
    for (int iteration = 0; iteration < options.maxIterations; ++iteration) {
        checkRegistrationCancellation(options.cancellationRequested);
        const Points moved = transformPoints(source, fit.transform);
        const auto matches = search.query(moved);
        std::vector<std::size_t> selected;
        for (std::size_t i = 0; i < matches.indices.size(); ++i)
            if (normals.row(matches.indices[i]).squaredNorm() > 0.5 && std::isfinite(matches.squaredDistances[i]))
                selected.push_back(i);
        if (selected.size() < 12) throw std::runtime_error("Insufficient valid surface-normal correspondences");
        const auto keep = std::min(selected.size(), std::max<std::size_t>(12,
            static_cast<std::size_t>(std::ceil(options.inlierRatio*static_cast<double>(selected.size())))));
        // Same ordered inliers as a stable full sort, including equal-distance ties.
        const auto less = [&](std::size_t a, std::size_t b) {
                return matches.squaredDistances[a] < matches.squaredDistances[b] ||
                    (matches.squaredDistances[a] == matches.squaredDistances[b] && a < b);
            };
        if (keep < selected.size())
            std::nth_element(selected.begin(), selected.begin()+static_cast<std::ptrdiff_t>(keep), selected.end(), less);
        selected.resize(keep);
        std::sort(selected.begin(), selected.end(), less);
        Eigen::Vector3d center = Eigen::Vector3d::Zero();
        for (const auto i : selected) center += moved.row(static_cast<Eigen::Index>(i)).transpose();
        center /= static_cast<double>(selected.size());
        Eigen::Matrix<double,6,6> normalMatrix = Eigen::Matrix<double,6,6>::Zero();
        Eigen::Matrix<double,6,1> rhs = Eigen::Matrix<double,6,1>::Zero();
        double radiusSquared = 0.0;
        for (const auto i : selected) radiusSquared += (moved.row(static_cast<Eigen::Index>(i)).transpose()-center).squaredNorm();
        const double radius = std::max(1.0,std::sqrt(radiusSquared/static_cast<double>(selected.size())));
        for (const auto i : selected) {
            const Eigen::Vector3d p = moved.row(static_cast<Eigen::Index>(i)).transpose();
            const Eigen::Vector3d n = normals.row(matches.indices[i]).transpose();
            const Eigen::Vector3d rotational = n.cross(p-center)/radius;
            Eigen::Matrix<double,6,1> J = Eigen::Matrix<double,6,1>::Zero();
            if (freeRotation) { J.head<3>() = rotational; J.tail<3>() = n; }
            else { J(0) = rotational.dot(axis); J.segment<3>(1) = n; }
            const double residual = n.dot(p-target.row(matches.indices[i]).transpose());
            normalMatrix.noalias() += J*J.transpose(); rhs.noalias() -= J*residual;
        }
        // Solve only observable motion components. Planar/degenerate clouds do
        // not provide reliable rotation-axis probes and must not seed a scan.
        for (int d = dimensions; d < 6; ++d) normalMatrix(d,d) = 1.0;
        Eigen::SelfAdjointEigenSolver<Eigen::Matrix<double,6,6>> eigen(normalMatrix);
        if (eigen.info() != Eigen::Success) throw std::runtime_error("Point-to-plane normal system failed");
        const double largest = eigen.eigenvalues().maxCoeff();
        if (eigen.eigenvalues().minCoeff() < std::max(1e-10,largest*1e-8))
            throw std::runtime_error("Point-to-plane motion is underconstrained by the overlap geometry");
        Eigen::Matrix<double,6,1> update = normalMatrix.ldlt().solve(rhs);
        if (!update.allFinite()) throw std::runtime_error("Non-finite point-to-plane update");
        Eigen::Vector3d omega = freeRotation ? Eigen::Vector3d(update.head<3>()/radius) : Eigen::Vector3d(axis*(update(0)/radius));
        Eigen::RowVector3d translation = freeRotation ? Eigen::RowVector3d(update.tail<3>().transpose()) : Eigen::RowVector3d(update.segment<3>(1).transpose());
        const double stepScale = std::max({1.0,omega.norm()/0.1,translation.norm()/5.0});
        omega /= stepScale; translation /= stepScale;
        const RowTransform previous = fit.transform;
        Eigen::Matrix3d deltaR = Eigen::Matrix3d::Identity();
        if (freeRotation) {
            if (omega.norm()>1e-14) deltaR = axisAngleMatrix(omega.normalized(),omega.norm()*kDegrees);
            fit.transform.R *= deltaR;
        } else {
            const double nextAngle = std::clamp(fit.angleDeg+omega.dot(axis)*kDegrees,lower,upper);
            deltaR = axisAngleMatrix(axis,nextAngle-fit.angleDeg);
            fit.angleDeg = nextAngle;
            fit.transform.R = axisAngleMatrix(axis,nextAngle);
        }
        fit.transform.t = (previous.t-center.transpose())*deltaR+center.transpose()+translation;
        double residualSquared = 0.0;
        for (const auto i : selected) {
            const Eigen::RowVector3d residual = source.row(static_cast<Eigen::Index>(i))*fit.transform.R+
                fit.transform.t-target.row(matches.indices[i]);
            residualSquared += residual.squaredNorm();
        }
        fit.rmse = std::sqrt(residualSquared/static_cast<double>(selected.size()));
        fit.iterations = iteration+1;
        if ((fit.transform.R-previous.R).norm()<1e-5 && (fit.transform.t-previous.t).norm()<1e-3) {
            fit.converged = true; break;
        }
    }
    return fit;
}

Fit fitAxisConstrainedTransform(const Points& source, const Points& target,
                                const Eigen::Vector3d& axis, double lowerBound,
                                double upperBound, double fallbackAngle) {
    const Eigen::RowVector3d sourceCenter = source.colwise().mean();
    const Eigen::RowVector3d targetCenter = target.colwise().mean();
    const Points centeredSource = source.rowwise() - sourceCenter;
    const Points centeredTarget = target.rowwise() - targetCenter;
    const Eigen::Matrix3d correlation = centeredSource.transpose() * centeredTarget;
    const Eigen::Matrix3d projection = axis * axis.transpose();
    const double cosine = (correlation.array() * (Eigen::Matrix3d::Identity()-projection).array()).sum();
    const double sine = (correlation.array() * skewMatrix(axis).array()).sum();
    Fit fit;
    fit.angleDeg = std::hypot(cosine, sine) > std::numeric_limits<double>::epsilon() ?
        std::atan2(sine, cosine) * kDegrees : fallbackAngle;
    fit.angleDeg = std::clamp(fit.angleDeg, lowerBound, upperBound);
    fit.transform.R = axisAngleMatrix(axis, fit.angleDeg);
    fit.transform.t = targetCenter - sourceCenter * fit.transform.R;
    return fit;
}

Fit axisConstrainedIcp(const Points& source, const Points& target, const ExactSearch& targetSearch,
                       const Eigen::Vector3d& axis, double initialAngle, double lowerBound,
                       double upperBound, double inlierRatio, int maxIterations, const CancellationCheck& cancelled) {
    Fit fit;
    fit.angleDeg = std::clamp(initialAngle, lowerBound, upperBound);
    fit.transform.R = axisAngleMatrix(axis, fit.angleDeg);
    fit.transform.t = target.colwise().mean() - source.colwise().mean() * fit.transform.R;
    for (int iteration = 0; iteration < maxIterations; ++iteration) {
        checkRegistrationCancellation(cancelled);
        const Points moved = transformPoints(source, fit.transform);
        const Neighbors matches = targetSearch.query(moved);
        std::vector<std::size_t> selected;
        for (std::size_t i = 0; i < matches.indices.size(); ++i) {
            if (std::isfinite(matches.squaredDistances[i]) && matches.indices[i] >= 0) selected.push_back(i);
        }
        if (selected.size() < 6) break;
        // MATLAB sort is stable: preserve original source order for equal distances.
        std::stable_sort(selected.begin(), selected.end(), [&](std::size_t a, std::size_t b) {
            return matches.squaredDistances[a] < matches.squaredDistances[b];
        });
        const std::size_t keep = std::min(selected.size(), std::max<std::size_t>(6,
            static_cast<std::size_t>(std::ceil(inlierRatio * static_cast<double>(selected.size())))));
        Points matchedSource(static_cast<Eigen::Index>(keep), 3);
        Points matchedTarget(static_cast<Eigen::Index>(keep), 3);
        for (std::size_t i = 0; i < keep; ++i) {
            matchedSource.row(static_cast<Eigen::Index>(i)) = source.row(static_cast<Eigen::Index>(selected[i]));
            matchedTarget.row(static_cast<Eigen::Index>(i)) = target.row(matches.indices[selected[i]]);
        }
        const double previousAngle = fit.angleDeg;
        const Eigen::RowVector3d previousTranslation = fit.transform.t;
        fit = fitAxisConstrainedTransform(matchedSource, matchedTarget, axis, lowerBound, upperBound, fit.angleDeg);
        const Points residual = transformPoints(matchedSource, fit.transform) - matchedTarget;
        fit.rmse = std::sqrt(residual.squaredNorm() / static_cast<double>(keep));
        fit.iterations = iteration + 1;
        if (std::abs(fit.angleDeg - previousAngle) < 1e-3 &&
            (fit.transform.t - previousTranslation).norm() < 1e-3) {
            fit.converged = true;
            break;
        }
    }
    return fit;
}

Validation validateWithSearch(const Points& source, const Points& target, const ExactSearch* targetSearch,
                              const RowTransform& transform, const QualityOptions& quality,
                              const CancellationCheck& cancelled = {}) {
    checkRegistrationCancellation(cancelled);
    Validation result;
    if (!transform.R.allFinite() || !transform.t.allFinite() ||
        (transform.R.transpose()*transform.R-Eigen::Matrix3d::Identity()).norm() > 1e-5 ||
        std::abs(transform.R.determinant()-1.0) > 1e-5) {
        result.rejection = "Non-finite or non-rigid transform";
        return result;
    }
    if (transform.t.norm() > quality.maxTranslationMM) {
        result.rejection = "Translation exceeds physical bound";
        return result;
    }
    const Points moved = transformPoints(source, transform);
    if (moved.rows() == 0 || target.rows() == 0 || !moved.allFinite() || !target.allFinite()) {
        result.rejection = "Empty or invalid transformed cloud";
        return result;
    }
    std::unique_ptr<ExactSearch> ownedSearch;
    if (!targetSearch) { ownedSearch = std::make_unique<ExactSearch>(target,cancelled); targetSearch = ownedSearch.get(); }
    Neighbors forward = targetSearch->query(moved);
    const ExactSearch movedSearch(moved,cancelled);
    Neighbors backward = movedSearch.query(target);
    const double distanceSquared = quality.distanceMM * quality.distanceMM;
    const auto overlap = [&](const std::vector<double>& values) {
        return static_cast<double>(std::count_if(values.begin(), values.end(), [&](double d){return d <= distanceSquared;})) /
               static_cast<double>(values.size());
    };
    result.forwardOverlap = overlap(forward.squaredDistances);
    result.backwardOverlap = overlap(backward.squaredDistances);
    result.overlap = std::min(result.forwardOverlap, result.backwardOverlap);
    if (result.overlap < quality.minOverlap) {
        result.rejection = "Insufficient bidirectional overlap";
        return result;
    }
    const auto trimmedMeanSquared = [&](std::vector<double>& values) {
        const auto count = std::max<std::size_t>(1, static_cast<std::size_t>(std::ceil(quality.minOverlap * static_cast<double>(values.size()))));
        if (count < values.size())
            std::nth_element(values.begin(), values.begin()+static_cast<std::ptrdiff_t>(count), values.end());
        std::sort(values.begin(), values.begin()+static_cast<std::ptrdiff_t>(count));
        return std::accumulate(values.begin(), values.begin() + static_cast<std::ptrdiff_t>(count), 0.0) /
               static_cast<double>(count);
    };
    result.rmse = std::sqrt((trimmedMeanSquared(forward.squaredDistances) + trimmedMeanSquared(backward.squaredDistances)) / 2.0);
    if (!std::isfinite(result.rmse) || result.rmse > quality.maxRMSE) {
        result.rejection = "Independent Euclidean RMSE exceeds limit";
    } else if (result.overlap < quality.minimumAcceptanceOverlap) {
        result.rejection = "Bidirectional overlap below requested acceptance threshold";
    }
    return result;
}
} // namespace

Eigen::Matrix3d axisAngleMatrix(const Eigen::Vector3d& axis, double angleDeg) {
    const Eigen::Vector3d a = normalizedAxis(axis);
    const double angle = angleDeg / kDegrees;
    return Eigen::Matrix3d::Identity()*std::cos(angle) + (1.0-std::cos(angle))*(a*a.transpose()) +
           std::sin(angle)*skewMatrix(a);
}

Points transformPoints(const Points& source, const RowTransform& transform) {
    return (source * transform.R).rowwise() + transform.t;
}

RowTransform composeRowTransforms(const RowTransform& relative, const RowTransform& reference) {
    RowTransform global;
    global.R = relative.R * reference.R;
    global.t = relative.t * reference.R + reference.t;
    return global;
}

Eigen::Matrix4d columnHomogeneousMatrix(const RowTransform& transform) {
    Eigen::Matrix4d matrix = Eigen::Matrix4d::Identity();
    matrix.topLeftCorner<3,3>() = transform.R.transpose();
    matrix.topRightCorner<3,1>() = transform.t.transpose();
    return matrix;
}

bool coordinatesWithinBounds(const Points& points, double maxCoordinateMM) {
    return points.rows() > 0 && points.allFinite() && points.cwiseAbs().maxCoeff() <= maxCoordinateMM;
}

Validation validateIcpCandidate(const Points& source, const Points& target,
                                const RowTransform& transform, const QualityOptions& quality) {
    return validateWithSearch(source, target, nullptr, transform, quality);
}

std::vector<double> nearestSquaredDistances(const Points& queries,const Points& reference) {
    return ExactSearch(reference).query(queries).squaredDistances;
}

RegistrationResult markerFreeIcp(const Points& source, const Points& target, const RegistrationOptions& options) {
    checkRegistrationCancellation(options.cancellationRequested);
    const Eigen::Vector3d axis = normalizedAxis(options.axis);
    if (options.direction != 1 && options.direction != -1) throw std::runtime_error("rotationDirection must be +1 or -1.");
    if (!std::isfinite(options.nominalStepDeg) || !std::isfinite(options.halfRangeDeg) || options.halfRangeDeg < 0.0 ||
        !std::isfinite(options.searchStepDeg) || options.searchStepDeg <= 0.0 || options.maxIterations < 1 ||
        !std::isfinite(options.inlierRatio) || options.inlierRatio <= 0.0 || options.inlierRatio > 1.0 ||
        options.normalNeighbors<6 || options.candidateThreads<1 || options.candidateThreads>8 ||
        !std::isfinite(options.maxAxisDeviationDeg) || options.maxAxisDeviationDeg<0.0)
        throw std::runtime_error("Invalid angle-search or ICP options.");
    if (options.mode == RegistrationMode::Hybrid) {
        RegistrationOptions constrained = options;
        constrained.mode = RegistrationMode::AxisPointToPlane;
        auto result = markerFreeIcp(source, target, constrained);
        if (result.accepted) {
            result.method = "estimated-axis-constrained";
            return result;
        }
        const std::string axisFailure = result.failureReason;
        RegistrationOptions fallback = options;
        fallback.mode = RegistrationMode::FreePointToPlane;
        auto freeResult = markerFreeIcp(source, target, fallback);
        freeResult.candidates.insert(freeResult.candidates.begin(), result.candidates.begin(), result.candidates.end());
        freeResult.usedFallback = true;
        freeResult.fallbackReason = axisFailure;
        freeResult.method = freeResult.accepted ? "free-fallback" : "hybrid-failed";
        return freeResult;
    }
    RegistrationResult result;
    const bool freeMode = options.mode == RegistrationMode::FreePointToPlane;
    const bool planeMode = options.mode != RegistrationMode::LegacyAxis;
    std::unique_ptr<ExactSearch> targetSearch;
    if (target.rows() > 0 && target.allFinite()) targetSearch = std::make_unique<ExactSearch>(target,options.cancellationRequested);
    Points normals;
    std::string normalError;
    if (planeMode && targetSearch) {
        try { normals = targetSearch->normals(options.normalNeighbors); }
        catch (const RegistrationCancelled&) { throw; }
        catch (const std::exception& error) { normalError = error.what(); }
    }
    const double nominalSigned = options.direction * options.nominalStepDeg;
    const double lowerBound = nominalSigned - options.halfRangeDeg;
    const double upperBound = nominalSigned + options.halfRangeDeg;
    const int count = static_cast<int>(std::floor(2.0*options.halfRangeDeg/options.searchStepDeg + 1e-10)) + 1;
    result.candidates.resize(static_cast<std::size_t>(count));
    const auto evaluate = [&](int i) {
        checkRegistrationCancellation(options.cancellationRequested);
        Candidate candidate;
        candidate.method = registrationModeName(options.mode);
        candidate.seedDeg = options.direction * (options.nominalStepDeg - options.halfRangeDeg + i*options.searchStepDeg);
        try {
            if (source.rows() == 0 || !source.allFinite() || !targetSearch) throw std::runtime_error("Empty or invalid input cloud");
            if (!normalError.empty()) throw std::runtime_error(normalError);
            const Fit fit = planeMode ?
                pointToPlaneIcp(source, target, *targetSearch, normals, axis, candidate.seedDeg,
                    lowerBound, upperBound, options, freeMode) :
                axisConstrainedIcp(source, target, *targetSearch, axis, candidate.seedDeg,
                    lowerBound, upperBound, options.inlierRatio, options.maxIterations,options.cancellationRequested);
            candidate.transform = fit.transform;
            candidate.rmseMM = fit.rmse;
            candidate.iterations = fit.iterations;
            candidate.converged = fit.converged;
            candidate.translationMM = fit.transform.t.norm();
            candidate.validation = validateWithSearch(source, target, targetSearch.get(), fit.transform, options.quality,options.cancellationRequested);
            if (!candidate.validation.rejection.empty()) {
                candidate.errorMessage = candidate.validation.rejection;
            } else {
                const double cosine = (fit.transform.R.trace()-1.0)/2.0;
                candidate.fittedRotationDeg = std::acos(std::clamp(cosine,-1.0,1.0))*kDegrees;
                const Eigen::Vector3d skewVector(fit.transform.R(2,1)-fit.transform.R(1,2),
                    fit.transform.R(0,2)-fit.transform.R(2,0), fit.transform.R(1,0)-fit.transform.R(0,1));
                candidate.axisProjectedDeg = std::atan2(0.5*skewVector.dot(axis), cosine)*kDegrees;
                const Eigen::Vector3d fittedAxis = rotationAxisOf(fit.transform.R);
                const double signedAngle = freeMode ? std::copysign(candidate.fittedRotationDeg, fittedAxis.dot(axis)) :
                    candidate.axisProjectedDeg;
                double wrappedError = std::fmod(signedAngle-nominalSigned+180.0,360.0);
                if (wrappedError < 0.0) wrappedError += 360.0;
                candidate.angleErrorDeg = std::abs(wrappedError-180.0);
                candidate.axisDeviationDeg = fittedAxis.norm()>1e-10 ?
                    std::acos(std::clamp(std::abs(fittedAxis.dot(axis)),0.0,1.0))*kDegrees : 180.0;
                const double allowedAngleError = options.halfRangeDeg+1e-3;
                if (candidate.angleErrorDeg > allowedAngleError) {
                    candidate.errorMessage = "Fitted angle outside cumulative prior bounds";
                } else if (freeMode && options.enforceAxisConsistency && candidate.axisDeviationDeg>options.maxAxisDeviationDeg) {
                    candidate.errorMessage = "Free rotation axis differs from the calibrated scan axis";
                } else {
                    candidate.score = candidate.validation.rmse + options.priorWeight*candidate.angleErrorDeg;
                }
            }
        } catch (const RegistrationCancelled&) { throw; }
        catch (const std::exception& error) { candidate.errorMessage = error.what(); }
        result.candidates[static_cast<std::size_t>(i)] = std::move(candidate);
    };
    // Each worker owns its matches, moved cloud and validation tree. The target
    // index/normals are read-only. Ranking remains in original seed order.
    const int workers = std::min(count, options.candidateThreads);
    std::vector<std::future<void>> tasks;
    for (int worker=1;worker<workers;++worker)
        tasks.push_back(std::async(std::launch::async,[&,worker] {
            for (int i=worker;i<count;i+=workers) evaluate(i);
        }));
    for (int i=0;i<count;i+=workers) evaluate(i);
    for (auto& task:tasks) task.get();
    checkRegistrationCancellation(options.cancellationRequested);
    double bestScore = std::numeric_limits<double>::infinity();
    for (const auto& candidate:result.candidates) {
        if (std::isfinite(candidate.score) && candidate.score < bestScore) {
            bestScore = candidate.score;
            result.accepted = true;
            result.transform = candidate.transform;
            result.verifiedRMSE = candidate.validation.rmse;
            result.selectedStepDeg = candidate.seedDeg;
            result.fittedAngleDeg = std::copysign(candidate.fittedRotationDeg, candidate.axisProjectedDeg);
            if (!freeMode) result.fittedAngleDeg = candidate.axisProjectedDeg;
            result.validation = candidate.validation;
        }
    }
    result.method = registrationModeName(options.mode);
    if (!result.accepted) result.failureReason = "No candidate passed the registration quality checks";
    return result;
}

const char* registrationModeName(RegistrationMode mode) {
    switch (mode) {
    case RegistrationMode::LegacyAxis: return "legacy-axis";
    case RegistrationMode::AxisPointToPlane: return "axis-point-to-plane";
    case RegistrationMode::FreePointToPlane: return "free-point-to-plane";
    case RegistrationMode::Hybrid: return "hybrid";
    }
    return "unknown";
}

Eigen::Vector3d rotationAxisOf(const Eigen::Matrix3d& rotation) {
    const double angle = std::acos(std::clamp((rotation.trace()-1.0)/2.0, -1.0, 1.0));
    Eigen::Vector3d axis(rotation(2,1)-rotation(1,2), rotation(0,2)-rotation(2,0),
                         rotation(1,0)-rotation(0,1));
    if (axis.norm() <= 1e-10 || angle <= 1e-10) return Eigen::Vector3d::Zero();
    return axis.normalized();
}

bool estimateAxisConsensus(const std::vector<Eigen::Vector3d>& axes,
                           const Eigen::Vector3d& nominalAxis, double toleranceDeg,
                           int minimumPairs, Eigen::Vector3d& estimate,
                           std::vector<std::size_t>& inliers) {
    inliers.clear();
    const Eigen::Vector3d reference = normalizedAxis(nominalAxis);
    if (minimumPairs < 2 || !std::isfinite(toleranceDeg) || toleranceDeg<=0.0) return false;
    std::vector<Eigen::Vector3d> aligned(axes.size(), Eigen::Vector3d::Zero());
    for (std::size_t i=0; i<axes.size(); ++i) {
        if (!axes[i].allFinite() || axes[i].norm()<=1e-10) continue;
        aligned[i]=axes[i].normalized();
        if (aligned[i].dot(reference)<0.0) aligned[i]=-aligned[i];
    }
    // Maximum-consensus medoid tolerates bad probes without biasing the mean.
    double bestError=std::numeric_limits<double>::infinity();
    for (const auto& seed:aligned) {
        if (seed.norm()<0.5) continue;
        std::vector<std::size_t> cluster;
        double error=0.0;
        for (std::size_t i=0; i<aligned.size(); ++i) {
            if (aligned[i].norm()<0.5) continue;
            const double angle=std::acos(std::clamp(seed.dot(aligned[i]),-1.0,1.0))*kDegrees;
            if (angle<=toleranceDeg) { cluster.push_back(i); error+=angle; }
        }
        if (cluster.size()>inliers.size() || (cluster.size()==inliers.size() && error<bestError)) {
            inliers=cluster; bestError=error;
        }
    }
    if (static_cast<int>(inliers.size())<minimumPairs || inliers.size()*2<=axes.size()) return false;
    estimate=Eigen::Vector3d::Zero();
    for (const auto i:inliers) estimate+=aligned[i];
    estimate.normalize();
    for (const auto i:inliers)
        if (std::acos(std::clamp(estimate.dot(aligned[i]),-1.0,1.0))*kDegrees>toleranceDeg) return false;
    return true;
}

void runRegistrationSelfTests() {
    const auto require = [](bool test, const char* message) { if (!test) throw std::runtime_error(message); };
    Points source(120,3);
    for (Eigen::Index i=0;i<source.rows();++i) {
        source.row(i) << 0.19*i+2.0*std::sin(0.7*i), 3.0*std::cos(0.3*i), 370.0+0.07*i+std::sin(0.2*i);
    }
    RowTransform truth;
    truth.R = axisAngleMatrix(Eigen::Vector3d::UnitY(),-18.0);
    truth.t << -112.0,0.8,15.0;
    const Points target = transformPoints(source,truth);
    RegistrationOptions options;
    options.halfRangeDeg=0.0;
    const auto forward = markerFreeIcp(source,target,options);
    require(forward.accepted && (forward.transform.R-truth.R).norm()<1e-10 &&
        (forward.transform.t-truth.t).norm()<1e-9, "Known row-transform registration failed");
    options.nominalStepDeg=-18.0;
    const auto backward = markerFreeIcp(target,source,options);
    require(backward.accepted, "Reverse-reference registration failed");
    const auto composed = composeRowTransforms(backward.transform,truth);
    require((transformPoints(target,composed)-target).norm()<1e-8,"Reverse reference transform accumulation failed");
    const Eigen::Matrix4d H=columnHomogeneousMatrix(truth);
    const Eigen::Vector4d p(source(0,0),source(0,1),source(0,2),1.0);
    require(((H*p).head<3>()-target.row(0).transpose()).norm()<1e-10,"Column homogeneous conversion failed");
    // Exercise fitted angles between seeds, rather than only a fixed-angle fit.
    Points scattered(120,3);
    for (Eigen::Index i=0;i<scattered.rows();++i)
        scattered.row(i) << 20.0*std::sin(0.7*i)+0.4*i, 80.0*std::cos(0.3*i), 370.0+40.0*std::sin(0.2*i);
    RowTransform betweenSeeds=truth;
    betweenSeeds.R=axisAngleMatrix(Eigen::Vector3d::UnitY(),-17.2);
    RegistrationOptions searchOptions;
    const auto searched=markerFreeIcp(scattered,transformPoints(scattered,betweenSeeds),searchOptions);
    require(searched.accepted && searched.candidates.size()==11 &&
        (searched.transform.R-betweenSeeds.R).norm()<1e-10 &&
        (searched.transform.t-betweenSeeds.t).norm()<1e-9,"Candidate angle search and iterative fit failed");
    Points batchedSource(4099,3);
    for(Eigen::Index i=0;i<batchedSource.rows();++i) {
        batchedSource.row(i)=scattered.row(i%scattered.rows());
        batchedSource(i,0)+=.007*(i/scattered.rows());
    }
    RegistrationOptions batchedOptions;batchedOptions.halfRangeDeg=0;
    const Points batchedTarget=transformPoints(batchedSource,truth);
    const auto originalBatch=markerFreeIcp(batchedSource,batchedTarget,batchedOptions);
    batchedOptions.cancellationRequested=[]{return false;};
    const auto cancellableBatch=markerFreeIcp(batchedSource,batchedTarget,batchedOptions);
    require(originalBatch.accepted && cancellableBatch.accepted &&
        (originalBatch.transform.R-cancellableBatch.transform.R).norm()==0 &&
        (originalBatch.transform.t-cancellableBatch.transform.t).norm()==0 &&
        originalBatch.verifiedRMSE==cancellableBatch.verifiedRMSE &&
        originalBatch.candidates[0].iterations==cancellableBatch.candidates[0].iterations,
        "Cancellation polling changed exact nearest-neighbor registration results");
    searchOptions.nominalStepDeg=36.0;
    RowTransform twoSteps=truth; twoSteps.R=axisAngleMatrix(Eigen::Vector3d::UnitY(),-36.0);
    const auto skipped=markerFreeIcp(scattered,transformPoints(scattered,twoSteps),searchOptions);
    require(skipped.accepted && std::abs(skipped.fittedAngleDeg+36.0)<1e-8 &&
        skipped.candidates.front().seedDeg==-26.0 && skipped.candidates.back().seedDeg==-46.0,
        "Two-step signed nominal search failed");
    RowTransform reflected; reflected.R(0,0)=-1.0;
    require(validateIcpCandidate(source,target,reflected,options.quality).rejection=="Non-finite or non-rigid transform", "Reflection accepted");
    RowTransform excessive; excessive.t.x()=2001.0;
    require(validateIcpCandidate(source,target,excessive,options.quality).rejection=="Translation exceeds physical bound", "Excessive translation accepted");
    Points far=source; far.col(0).array()+=100.0;
    require(validateIcpCandidate(source,far,RowTransform{},options.quality).rejection=="Insufficient bidirectional overlap", "Non-overlapping clouds accepted");
    QualityOptions strictQuality; strictQuality.maxRMSE=0.01;
    Points shifted=source; shifted.col(1).array()+=0.6;
    require(validateIcpCandidate(source,shifted,RowTransform{},strictQuality).rejection=="Independent Euclidean RMSE exceeds limit",
        "Solver-independent RMSE limit ignored");
    // Acceptance thresholds must not change the MATLAB trimmed RMSE.
    Points coverageTarget(10,3);
    for (Eigen::Index i=0;i<10;++i) coverageTarget.row(i)<<10.0*i,0.0,400.0;
    Points coverageSource=coverageTarget.topRows(6);
    coverageSource.col(1).array()+=0.1;
    QualityOptions coverageQuality; coverageQuality.distanceMM=0.5;
    const auto permissive=validateIcpCandidate(coverageSource,coverageTarget,RowTransform{},coverageQuality);
    coverageQuality.minimumAcceptanceOverlap=0.65;
    const auto guarded=validateIcpCandidate(coverageSource,coverageTarget,RowTransform{},coverageQuality);
    require(permissive.rejection.empty() && permissive.forwardOverlap==1.0 &&
        std::abs(permissive.backwardOverlap-0.6)<1e-12 &&
        guarded.rejection=="Bidirectional overlap below requested acceptance threshold" &&
        std::abs(guarded.rmse-permissive.rmse)<1e-12,
        "Overlap acceptance gate changed trimmed RMSE or accepted asymmetric coverage");
    Points outside=source; outside(0,0)=5001.0;
    require(!coordinatesWithinBounds(outside,5000.0),"Global coordinate bound ignored");
    options.nominalStepDeg=18.0;
    Points empty(0,3);
    const auto rejected=markerFreeIcp(empty,target,options);
    require(!rejected.accepted && !rejected.candidates.empty(),"Empty input did not retain diagnostics");
    // A tilted, asymmetric surface checks the point-to-plane twist sign and
    // centered translation update independently of the legacy point fit.
    Points surface(1800,3);
    for (Eigen::Index i=0;i<surface.rows();++i) {
        const double z=1.0-2.0*(static_cast<double>(i)+0.5)/surface.rows();
        const double phi=2.399963229728653*i;
        const double radial=std::sqrt(1.0-z*z)*(1.0+0.08*std::sin(3.0*phi+z));
        surface.row(i)<<23.0*radial*std::cos(phi),37.0*radial*std::sin(phi),400.0+51.0*z;
    }
    const Eigen::Vector3d tilted=Eigen::Vector3d(0.08644,0.97474,0.20588).normalized();
    RowTransform tiltedTruth;
    tiltedTruth.R=axisAngleMatrix(tilted,-18.0);
    tiltedTruth.t=Eigen::RowVector3d(0,0,400)-Eigen::RowVector3d(0,0,400)*tiltedTruth.R;
    const Points tiltedTarget=transformPoints(surface,tiltedTruth);
    for(const auto mode:{RegistrationMode::LegacyAxis,RegistrationMode::AxisPointToPlane,
                         RegistrationMode::FreePointToPlane,RegistrationMode::Hybrid}) {
        RegistrationOptions stoppedOptions;stoppedOptions.mode=mode;
        std::atomic<int> polls{0};
        stoppedOptions.cancellationRequested=[&]{return ++polls>32;};
        bool cancelled=false;
        try { (void)markerFreeIcp(surface,tiltedTarget,stoppedOptions); }
        catch(const RegistrationCancelled&) {cancelled=true;}
        require(cancelled,"ICP swallowed cancellation as a rejected candidate or fallback");
        const int joined=polls.load();std::this_thread::sleep_for(std::chrono::milliseconds(10));
        require(polls.load()==joined,"Candidate worker survived cancelled registration");
    }
    RegistrationOptions plane;
    plane.mode=RegistrationMode::FreePointToPlane;
    plane.halfRangeDeg=0.0;
    plane.enforceAxisConsistency=false;
    const auto freeFit=markerFreeIcp(surface,tiltedTarget,plane);
    require(freeFit.accepted && (freeFit.transform.R-tiltedTruth.R).norm()<1e-4 &&
        (freeFit.transform.t-tiltedTruth.t).norm()<0.03,"Tilted-axis free point-to-plane fit failed");
    plane.enforceAxisConsistency=true;
    const auto inconsistent=markerFreeIcp(surface,tiltedTarget,plane);
    require(!inconsistent.accepted,"Free fallback accepted an inconsistent axis");
    plane.mode=RegistrationMode::Hybrid;
    plane.quality.maxRMSE=0.00001;
    plane.maxAxisDeviationDeg=15.0;
    const auto fallback=markerFreeIcp(surface,tiltedTarget,plane);
    require(fallback.accepted && fallback.usedFallback && !fallback.fallbackReason.empty() &&
        fallback.candidates.size()==2 && (fallback.transform.R-tiltedTruth.R).norm()<1e-4,
        "Hybrid did not preserve rejected constrained candidates and accepted checked free fallback");
    plane.quality=QualityOptions{}; plane.maxAxisDeviationDeg=3.0;
    plane.axis=tilted; plane.mode=RegistrationMode::AxisPointToPlane;
    const auto axisFit=markerFreeIcp(surface,tiltedTarget,plane);
    require(axisFit.accepted && (axisFit.transform.R-tiltedTruth.R).norm()<1e-10 &&
        (axisFit.transform.t-tiltedTruth.t).norm()<1e-6,"Calibrated-axis point-to-plane fit failed");
    plane.mode=RegistrationMode::FreePointToPlane; plane.nominalStepDeg=-18.0;
    const auto reversePlane=markerFreeIcp(tiltedTarget,surface,plane);
    require(reversePlane.accepted &&
        (composeRowTransforms(reversePlane.transform,tiltedTruth).R-Eigen::Matrix3d::Identity()).norm()<1e-4,
        "Reverse point-to-plane transform failed");
    std::vector<Eigen::Vector3d> probes={Eigen::Vector3d::Zero(),tilted,-tilted,tilted,Eigen::Vector3d::UnitX()};
    Eigen::Vector3d consensus; std::vector<std::size_t> consensusInliers;
    require(estimateAxisConsensus(probes,Eigen::Vector3d::UnitY(),3.0,3,consensus,consensusInliers) &&
        (consensus-tilted).norm()<1e-12 && consensusInliers==std::vector<std::size_t>({1,2,3}),
        "Axis consensus failed to reject an outlier or preserve probe indices");
    Points flat=surface; flat.col(2).setConstant(400.0);
    require(!markerFreeIcp(flat,flat,plane).accepted,"Planar free motion incorrectly declared observable");
    std::cout << "Hybrid self-tests passed: tilted-axis recovery, constrained plane fit, reverse fit, axis-inconsistent rejection, robust consensus and degenerate geometry.\n";
    std::cout << "Registration self-tests passed: signed axis rotation, reverse reference, row accumulation, homogeneous conversion, rigid/translation/overlap/global bounds and failed candidates.\n";
}
} // namespace recon
