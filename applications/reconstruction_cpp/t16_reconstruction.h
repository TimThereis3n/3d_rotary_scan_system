#pragma once

#include <opencv2/core.hpp>
#include <filesystem>
#include <memory>
#include <string>

// Shared Windows/Jetson implementation of the validated 16-pixel cyclic
// pattern. The existing T40/CUDA path remains separately selectable.
namespace t16 {
struct Result {
    cv::Mat phase, depth, evidence;
    cv::Mat points; // Nx3 float32, MATLAB column-major valid-pixel order.
};
class Reconstruction {
public:
    Reconstruction(const std::filesystem::path& calibration,
                   const std::filesystem::path& runtime,const std::string& backend = "cpu");
    ~Reconstruction();
    Result reconstruct(const std::filesystem::path& folder,
                       const std::filesystem::path& cancelFile = {}) const;
private:
    struct Impl;
    std::unique_ptr<Impl> data_;
};
void runCudaSelfTests();
} // namespace t16
