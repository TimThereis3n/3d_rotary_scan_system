#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace recon {

struct PhaseParameters {
    float minModulation = 8.0f;
    float minContrast = 20.0f;
    float grayConfidence = 0.05f;
    bool recoverGrayBoundary = true;
    float recoveryPhaseGuard = 0.05f;
    bool removeSaturated = true;
    int saturationValue = 245;
    bool opticalQuality = true;
};

struct CudaPhaseResult {
    std::vector<float> phase;
    // Optional planes: amplitude, four-step closure, white-minus-black contrast.
    std::vector<float> metrics;
    std::vector<std::uint8_t> rejectionBits;
    std::size_t validCount = 0, opticalRejected = 0;
    double uploadSeconds = 0, kernelSeconds = 0, downloadSeconds = 0;
};

bool cudaPhaseAvailable(std::string& reason);

class CudaPhaseDecoder {
public:
    CudaPhaseDecoder();
    ~CudaPhaseDecoder();
    CudaPhaseDecoder(const CudaPhaseDecoder&) = delete;
    CudaPhaseDecoder& operator=(const CudaPhaseDecoder&) = delete;
    // 18 contiguous Mono8 planes: PS1..4, black, white, GC1/GC1_inv..GC6/GC6_inv.
    // Immutable lookup planes: wrapped angle, amplitude, then 64 absolute phases;
    // each plane contains 511*511 signed-difference combinations.
    CudaPhaseResult decode(const std::vector<std::uint8_t>& images, std::size_t pixels,
                           const PhaseParameters& parameters, bool saveMetrics,
                           const std::vector<float>& phaseLookup);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace recon
