#include "cuda_phase.h"

#include <cuda_runtime.h>

#include <chrono>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace recon {
namespace {

void check(cudaError_t status, const char* operation) {
    if (status != cudaSuccess)
        throw std::runtime_error(std::string(operation) + ": " + cudaGetErrorString(status));
}

struct DeviceBuffer {
    void* data = nullptr;
    std::size_t capacity = 0;
    ~DeviceBuffer() { if (data) cudaFree(data); }
    void reserve(std::size_t bytes) {
        if (bytes <= capacity) return;
        void* replacement = nullptr;
        check(cudaMalloc(&replacement, bytes), "CUDA phase allocation");
        if (data) cudaFree(data);
        data = replacement;
        capacity = bytes;
    }
};

__global__ void decodePhase(const std::uint8_t* images, std::size_t pixels,
                            PhaseParameters options, float* phase, float* metrics,
                            std::uint8_t* rejection, const float* lookup) {
    const std::size_t i = static_cast<std::size_t>(blockIdx.x) * blockDim.x + threadIdx.x;
    if (i >= pixels) return;
    constexpr float twoPi = 6.28318530717958647692f;
    const float p1 = images[i], p2 = images[pixels + i];
    const float p3 = images[2 * pixels + i], p4 = images[3 * pixels + i];
    const float black = images[4 * pixels + i], white = images[5 * pixels + i];
    const float numerator = p4 - p2, denominator = p1 - p3;
    constexpr std::size_t pairs = 511u * 511u;
    const auto pair = static_cast<std::size_t>(static_cast<int>(numerator) + 255) * 511u +
                      static_cast<std::size_t>(static_cast<int>(denominator) + 255);
    const float wrapped = lookup[pair];
    const float fraction = wrapped / twoPi;
    const float amplitude = lookup[pairs + pair];
    const float closure = fabsf((p1 + p3) - (p2 + p4)) / fmaxf(4.0f * amplitude, 1.0f);
    const float contrast = white - black;
    bool baseValid = amplitude >= options.minModulation && amplitude > 0.0f && contrast >= options.minContrast;
    if (options.removeSaturated)
        baseValid = baseValid && p1 < options.saturationValue && p2 < options.saturationValue &&
            p3 < options.saturationValue && p4 < options.saturationValue &&
            black < options.saturationValue && white < options.saturationValue;
    unsigned int binary = 0, index = 0, failures = 0;
    for (int bit = 1; bit <= 6; ++bit) {
        const int a = images[static_cast<std::size_t>(6 + 2 * (bit - 1)) * pixels + i];
        const int b = images[static_cast<std::size_t>(7 + 2 * (bit - 1)) * pixels + i];
        const int difference = a - b;
        if (!(0.5f * fabsf(static_cast<float>(difference)) > fmaxf(options.grayConfidence * contrast, 0.0f)))
            failures |= 1u << (bit - 1);
        binary ^= static_cast<unsigned int>(difference > 0);
        index = (index << 1u) + binary;
        if (options.removeSaturated && (a >= options.saturationValue || b >= options.saturationValue))
            baseValid = false;
    }
    bool accepted = baseValid && failures == 0;
    if (!accepted && options.recoverGrayBoundary && baseValid) {
        for (int bit = 1; bit <= 6 && !accepted; ++bit) {
            if (failures != (1u << (bit - 1))) continue;
            const unsigned int alternative = index ^ ((1u << (6 - bit + 1)) - 1u);
            // Match MATLAB/CPU double promotion in the boundary-recovery branch.
            const double c1 = (static_cast<double>(index) + 0.5) * 0.5 - static_cast<double>(fraction);
            const double c2 = (static_cast<double>(alternative) + 0.5) * 0.5 - static_cast<double>(fraction);
            const int k1 = static_cast<int>(round(c1)), k2 = static_cast<int>(round(c2));
            constexpr double doubleTwoPi = 6.28318530717958647692;
            const bool stable = (0.5 - fabs(c1 - k1)) * doubleTwoPi > options.recoveryPhaseGuard &&
                                (0.5 - fabs(c2 - k2)) * doubleTwoPi > options.recoveryPhaseGuard;
            accepted = k1 == k2 && stable;
        }
    }
    const float normalizedModulation = 2.0f * amplitude / fmaxf(contrast, 1.0f);
    std::uint8_t rejected = 0;
    if (accepted && options.opticalQuality && !(normalizedModulation >= 0.20f && closure <= 0.20f)) {
        rejected = static_cast<std::uint8_t>((normalizedModulation < 0.20f ? 1 : 0) | (closure > 0.20f ? 2 : 0));
        accepted = false;
    }
    phase[i] = accepted ? lookup[(2u + index) * pairs + pair] : nanf("");
    rejection[i] = rejected;
    if (metrics) {
        metrics[i] = amplitude;
        metrics[pixels + i] = closure;
        metrics[2 * pixels + i] = contrast;
    }
}

} // namespace

struct CudaPhaseDecoder::Impl {
    DeviceBuffer images, phase, metrics, rejection, lookup;
    bool lookupUploaded = false;
};

bool cudaPhaseAvailable(std::string& reason) {
    int count = 0;
    const auto status = cudaGetDeviceCount(&count);
    if (status != cudaSuccess || count == 0) {
        reason = status == cudaSuccess ? "no CUDA device" : cudaGetErrorString(status);
        cudaGetLastError();
        return false;
    }
    reason.clear();
    return true;
}

CudaPhaseDecoder::CudaPhaseDecoder() : impl_(std::make_unique<Impl>()) {}
CudaPhaseDecoder::~CudaPhaseDecoder() = default;

CudaPhaseResult CudaPhaseDecoder::decode(const std::vector<std::uint8_t>& images, std::size_t pixels,
                                       const PhaseParameters& parameters, bool saveMetrics,
                                       const std::vector<float>& phaseLookup) {
    if (!pixels || pixels > std::numeric_limits<std::size_t>::max() / 18 || images.size() != pixels * 18)
        throw std::runtime_error("CUDA phase expects exactly 18 equal Mono8 images");
    if (phaseLookup.size() != 66u * 511u * 511u)
        throw std::runtime_error("Invalid Mono8 phase lookup table");
    CudaPhaseResult result;
    result.phase.resize(pixels);
    result.rejectionBits.resize(pixels);
    if (saveMetrics) result.metrics.resize(3 * pixels);
    const auto now = [] { return std::chrono::steady_clock::now(); };
    const auto seconds = [](auto from, auto to) { return std::chrono::duration<double>(to - from).count(); };
    const auto start = now();
    if (!impl_->lookupUploaded) {
        const auto bytes = phaseLookup.size() * sizeof(float);
        impl_->lookup.reserve(bytes);
        check(cudaMemcpy(impl_->lookup.data, phaseLookup.data(), bytes, cudaMemcpyHostToDevice), "CUDA phase lookup upload");
        impl_->lookupUploaded = true;
    }
    impl_->images.reserve(images.size());
    impl_->phase.reserve(pixels * sizeof(float));
    impl_->rejection.reserve(pixels);
    if (saveMetrics) impl_->metrics.reserve(3 * pixels * sizeof(float));
    check(cudaMemcpy(impl_->images.data, images.data(), images.size(), cudaMemcpyHostToDevice), "CUDA phase upload");
    const auto uploaded = now();
    decodePhase<<<static_cast<unsigned int>((pixels + 255) / 256), 256>>>(
        static_cast<const std::uint8_t*>(impl_->images.data), pixels, parameters,
        static_cast<float*>(impl_->phase.data), saveMetrics ? static_cast<float*>(impl_->metrics.data) : nullptr,
        static_cast<std::uint8_t*>(impl_->rejection.data), static_cast<const float*>(impl_->lookup.data));
    check(cudaGetLastError(), "CUDA phase launch");
    check(cudaDeviceSynchronize(), "CUDA phase execution");
    const auto computed = now();
    check(cudaMemcpy(result.phase.data(), impl_->phase.data, pixels * sizeof(float), cudaMemcpyDeviceToHost), "CUDA phase download");
    check(cudaMemcpy(result.rejectionBits.data(), impl_->rejection.data, pixels, cudaMemcpyDeviceToHost), "CUDA rejection download");
    if (saveMetrics)
        check(cudaMemcpy(result.metrics.data(), impl_->metrics.data, 3 * pixels * sizeof(float), cudaMemcpyDeviceToHost), "CUDA metrics download");
    const auto downloaded = now();
    result.uploadSeconds = seconds(start, uploaded);
    result.kernelSeconds = seconds(uploaded, computed);
    result.downloadSeconds = seconds(computed, downloaded);
    for (std::size_t i = 0; i < pixels; ++i) {
        result.validCount += std::isfinite(result.phase[i]);
        result.opticalRejected += result.rejectionBits[i] != 0;
    }
    return result;
}

} // namespace recon
