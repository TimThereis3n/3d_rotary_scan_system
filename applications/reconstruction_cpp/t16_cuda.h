#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

namespace t16 {

struct PhaseParameters {
    double minModulation=0,minContrast=0,grayConfidence=0,saturation=0,minNormalized=0,maxClosure=0;
    bool opticalQuality=true;
};

// Host-computed powers retain the CPU libm rounding for the fixed pixel model.
// No calibration, gate, cycle, depth or coordinate convention changes on device.
struct ContinuousModel {
    int width=0,height=0,terms=0,planes=0,radialTerms=0;
    double reference=0,inverseScale=0;
    std::array<double,2> bounds{};
    std::array<double,4> roi{};
    std::array<double,5> intrinsics{}; // fx, fy, cx, cy, skew
    std::array<double,3> radial{};
    std::array<double,2> tangent{};
    std::vector<double> coefficients,xPowers,yPowers,normals,distances;
    std::vector<int> depthPowers;
};

class CudaReconstruction {
public:
    CudaReconstruction(int width,int height);
    ~CudaReconstruction();
    CudaReconstruction(const CudaReconstruction&)=delete;
    CudaReconstruction& operator=(const CudaReconstruction&)=delete;
    // PS1..4, Black, White, GC1/GC1_inv..GC5/GC5_inv; contiguous Mono8 planes.
    void decode(const std::array<const std::uint8_t*,16>& images,const PhaseParameters& parameters,
                float* wrapped,float* candidate,float* phase,std::uint8_t* optical,
                const std::function<void()>& checkCancelled);
    void setModel(const ContinuousModel& model);
    void continuous(const float* phase,const float* prior,float* depth,
                    const std::function<void()>& checkCancelled);
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace t16
