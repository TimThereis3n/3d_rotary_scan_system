#pragma once

#include "scan_registration.h"
#include <array>
#include <cstdint>
#include <functional>

namespace recon {

struct VisibilityCamera {
    int width = 0, height = 0;
    Eigen::Matrix3d K = Eigen::Matrix3d::Identity();
    std::array<double,3> radial{};
    std::array<double,2> tangential{};
};

struct VisibilityOptions {
    int pixelBlock = 4;
    int maximumReferenceGap = 4;
    double toleranceMM = 1.0;
    int minimumContradictions = 2;
    // Optional majority voting; the default preserves the original policy.
    bool strictVoting = false;
    double maximumInterpolationSpreadMM = 1.0;
    int sourceGroup = 0; // zero: all Registered groups; references remain unchanged.
    // Experimental, opt-in policy. These are confidence heuristics, not
    // replacements for the validated phase/ICP parameters.
    bool trustedViews = false;
    double reliableNormalizedModulation = 0.60;
    double strongerSignalRatio = 1.50;
    double reliableClosureMaximum = 0.10;
    double minimumViewCosine = 0.50;
    int normalPixelRadius = 4;
    double maximumNormalDepthSpanMM = 3.0;
    double reprojectionUncertaintyPixels = 1.0;
};

struct VisibilityVotes {
    int supports = 0, contradictions = 0, occlusions = 0;
    int qualitySkipped = 0, geometrySkipped = 0;
    double sourceAmplitude = 0, sourceContrast = 0, sourceNormalizedModulation = 0;
    bool eligible = false;
};

struct VisibilityGroup {
    int id = 0;
    std::vector<std::size_t> keptIndices, rejectedIndices;
    std::size_t supported = 0, occluded = 0, unknown = 0;
    std::vector<VisibilityVotes> votes;
};

// One full-resolution Z map (row-major mm, NaN for invalid depth) is loaded at
// a time. Strict filtering must use measured depth, never an interpolated hole.
using VisibilityDepthLoader = std::function<std::vector<float>(const ScanGroup&)>;

// Quantized saved quality maps keep peak memory bounded to one reference
// image set (~135 MB for 4096x3000), rather than all twenty views.
struct VisibilityMeasurements {
    std::vector<float> depth;
    std::vector<std::uint16_t> amplitudeX100, normalizedX10000, closureX10000;
    std::vector<std::uint8_t> contrast;
};
using VisibilityMeasurementLoader = std::function<VisibilityMeasurements(const ScanGroup&)>;

// Unknown/missing/silhouette evidence never removes a point. A surface behind
// another view's measured surface is occluded, not a free-space contradiction.
std::vector<VisibilityGroup> checkMultiviewConsistency(const ScanResult& scan,
    const VisibilityCamera& camera, const VisibilityOptions& options = {},
    const VisibilityDepthLoader& depthLoader = {},
    const VisibilityMeasurementLoader& measurementLoader = {});
void runVisibilitySelfTests();

} // namespace recon
