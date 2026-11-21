#include <Eigen/Core>
#include "../capture_completion.h"
#include "pipeline_queue.h"
#include "pipeline_tests.h"
#include "t16_reconstruction.h"
#if RECONSTRUCTION_HAS_CUDA
#include "cuda_phase.h"
#endif

#include <hdf5.h>

#include <opencv2/core.hpp>
#include <opencv2/flann.hpp>
#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>

#if RECONSTRUCTION_HAS_PCL
#include "icp_registration.h"
#include "scan_registration.h"
#include "multiview_consistency.h"
#include <pcl/filters/statistical_outlier_removal.h>
#include <pcl/filters/voxel_grid.h>
#include <pcl/kdtree/kdtree_flann.h>
#include <pcl/point_cloud.h>
#include <pcl/point_types.h>
#endif

#include <algorithm>
#include <atomic>
#include <array>
#include <cmath>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <numeric>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace fs = std::filesystem;

namespace {

constexpr float kPi = 3.14159265358979323846f;
constexpr int kExpectedBits = 6;

// Selected once before workers start; the original CPU path remains an oracle.
std::string reconstructionBackend = "auto";
bool reconstructionCache = true;
int reconstructionFrames = 18;
std::unique_ptr<t16::Reconstruction> t16Reconstruction;
fs::path t16CancellationFile;
fs::path reconstructionTimingDirectory;
struct PhaseTiming {
    double readSeconds = 0, kernelSeconds = 0;
    std::string backend = "cpu";
};
thread_local PhaseTiming phaseTiming;
using ReconstructionClock = std::chrono::steady_clock;
double elapsedSeconds(ReconstructionClock::time_point start) {
    return std::chrono::duration<double>(ReconstructionClock::now() - start).count();
}

// Per-group artifact export switches. These are independent: set any one to
// false to stop exporting that artifact type without changing reconstruction.
// Depth-map export includes phase, depth, validity, and optical-quality maps.
constexpr bool kSaveOriginalImages = true;
constexpr bool kSaveDepthMaps = false;
constexpr bool kSavePostprocessedPointClouds = true;

struct Point3f {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
};

struct CameraCalibration {
    int width = 0;
    int height = 0;
    Eigen::Matrix3f K = Eigen::Matrix3f::Identity();
    std::array<float, 3> radial{{0.0f, 0.0f, 0.0f}};
    std::array<float, 2> tangential{{0.0f, 0.0f}};
};

std::array<float, 2> normalizedRay(int matlabRow, int matlabColumn, const CameraCalibration& camera);

struct DepthOptions {
    bool enabled = true;
    int maskErosionRadius = 1;
    bool outlierFilter = true;
    float outlierThresholdMM = 3.0f;
    float outlierMADMultiplier = 4.0f;
    int outlierMinNeighbors = 4;
    bool medianFilter = false;
    int medianKernel = 3;
    bool bilateralFilter = false;
    float bilateralDegreeOfSmoothingMM = 2.0f;
    float bilateralSpatialSigma = 2.0f;
    bool gradientFilter = false;
    float gradientThresholdMM = 15.0f;
};

struct PointCloudOptions {
    bool enabled = true;
    double voxelSizeMM = 0.2;
    bool statisticalFilter = true;
    int numNeighbors = 24;
    float stdMultiplier = 1.5f;
};

struct FilterStats {
    std::size_t inputPoints = 0;
    std::size_t outputPoints = 0;
    std::size_t removedByVoxel = 0;
    std::size_t removedByStatisticalFilter = 0;
};

struct DepthStats {
    std::size_t inputPixels = 0;
    std::size_t removedByErosion = 0;
    std::size_t removedBySupport = 0;
    std::size_t removedByOutlier = 0;
    std::size_t removedByGradient = 0;
    std::size_t outputPixels = 0;
};

class HidHandle {
public:
    using Closer = herr_t (*)(hid_t);

    HidHandle() = default;
    HidHandle(hid_t id, Closer closer) : id_(id), closer_(closer) {
        if (id_ < 0) {
            throw std::runtime_error("HDF5 operation failed.");
        }
    }
    ~HidHandle() {
        if (id_ >= 0 && closer_ != nullptr) {
            closer_(id_);
        }
    }
    HidHandle(const HidHandle&) = delete;
    HidHandle& operator=(const HidHandle&) = delete;
    HidHandle(HidHandle&& other) noexcept : id_(other.id_), closer_(other.closer_) {
        other.id_ = -1;
    }
    HidHandle& operator=(HidHandle&& other) noexcept {
        if (this != &other) {
            if (id_ >= 0 && closer_ != nullptr) {
                closer_(id_);
            }
            id_ = other.id_;
            closer_ = other.closer_;
            other.id_ = -1;
        }
        return *this;
    }
    hid_t get() const { return id_; }

private:
    hid_t id_ = -1;
    Closer closer_ = nullptr;
};

std::vector<hsize_t> datasetDimensions(hid_t dataset) {
    HidHandle space(H5Dget_space(dataset), H5Sclose);
    const int rank = H5Sget_simple_extent_ndims(space.get());
    if (rank <= 0) {
        throw std::runtime_error("HDF5 dataset has invalid dimensions.");
    }
    std::vector<hsize_t> dims(static_cast<std::size_t>(rank));
    if (H5Sget_simple_extent_dims(space.get(), dims.data(), nullptr) < 0) {
        throw std::runtime_error("Could not read HDF5 dataset dimensions.");
    }
    return dims;
}

class DepthCalibrationReader {
public:
    explicit DepthCalibrationReader(const fs::path& fileName) : fileName_(fileName) {
        if (!fs::is_regular_file(fileName_)) {
            throw std::runtime_error("Depth calibration file does not exist: " + fileName_.string());
        }
        file_ = HidHandle(H5Fopen(fileName_.string().c_str(), H5F_ACC_RDONLY, H5P_DEFAULT), H5Fclose);
        validateCompletion();
        readImageSize();
        validateDatasets();
    }

    int width() const { return width_; }
    int height() const { return height_; }

    struct Block {
        int firstColumn = 0;
        int columns = 0;
        std::vector<float> phaseCenter;
        std::vector<float> phaseScale;
        std::vector<float> coefficients;
        std::vector<std::uint8_t> validMask;

        std::size_t pixelIndex(int columnOffset, int row, int rows) const {
            return static_cast<std::size_t>(columnOffset) * static_cast<std::size_t>(rows) +
                   static_cast<std::size_t>(row);
        }
        float coefficient(int order, int columnOffset, int row, int rows) const {
            const std::size_t pixels = static_cast<std::size_t>(columns) * static_cast<std::size_t>(rows);
            return coefficients[static_cast<std::size_t>(order) * pixels + pixelIndex(columnOffset, row, rows)];
        }
    };

    Block readColumns(int firstColumn, int columns) const {
        if (firstColumn < 0 || columns <= 0 || firstColumn + columns > width_) {
            throw std::out_of_range("Calibration column block is outside image dimensions.");
        }
        Block block;
        block.firstColumn = firstColumn;
        block.columns = columns;
        const std::vector<hsize_t> start2{static_cast<hsize_t>(firstColumn), 0};
        const std::vector<hsize_t> count2{static_cast<hsize_t>(columns), static_cast<hsize_t>(height_)};
        block.phaseCenter = read2DFloat("/phase_center", start2, count2,
                                        static_cast<std::size_t>(columns) * height_);
        block.phaseScale = read2DFloat("/phase_scale", start2, count2,
                                       static_cast<std::size_t>(columns) * height_);
        block.validMask = read2DU8("/valid_mask", start2, count2,
                                   static_cast<std::size_t>(columns) * height_);

        const std::vector<hsize_t> start3{0, static_cast<hsize_t>(firstColumn), 0};
        const std::vector<hsize_t> count3{3, static_cast<hsize_t>(columns), static_cast<hsize_t>(height_)};
        block.coefficients = read3DFloat("/coeffs_map", start3, count3,
                                          3u * static_cast<std::size_t>(columns) * height_);
        return block;
    }

    const Block& cachedColumns() {
        if (!cachedColumns_) cachedColumns_ = readColumns(0, width_);
        return *cachedColumns_;
    }

    void prepareRays(const CameraCalibration& camera) {
        if (!rayCamera_ || rayCamera_->K != camera.K || rayCamera_->radial != camera.radial ||
            rayCamera_->tangential != camera.tangential) {
            rayCamera_ = camera;
            cameraRays_.assign(static_cast<std::size_t>(height_) * width_,
                {{std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::quiet_NaN()}});
        }
    }

    std::array<float, 2> cachedRay(int row, int col, const CameraCalibration& camera) {
        auto& ray = cameraRays_[static_cast<std::size_t>(row) * width_ + col];
        if (!std::isfinite(ray[0])) ray = normalizedRay(row + 1, col + 1, camera);
        return ray;
    }

private:
    std::optional<Block> cachedColumns_;
    std::optional<CameraCalibration> rayCamera_;
    std::vector<std::array<float, 2>> cameraRays_;
    void validateCompletion() {
        HidHandle dataset(H5Dopen2(file_.get(), "/info/completed", H5P_DEFAULT), H5Dclose);
        std::uint8_t completed = 0;
        if (H5Dread(dataset.get(), H5T_NATIVE_UINT8, H5S_ALL, H5S_ALL, H5P_DEFAULT, &completed) < 0 || completed == 0) {
            throw std::runtime_error("Depth calibration is not marked completed.");
        }
    }

    void readImageSize() {
        HidHandle dataset(H5Dopen2(file_.get(), "/info/imageSize", H5P_DEFAULT), H5Dclose);
        const auto dims = datasetDimensions(dataset.get());
        if (dims.size() != 2 || dims[0] != 2 || dims[1] != 1) {
            throw std::runtime_error("Unexpected /info/imageSize layout in depth calibration.");
        }
        double imageSize[2] = {0.0, 0.0};
        if (H5Dread(dataset.get(), H5T_NATIVE_DOUBLE, H5S_ALL, H5S_ALL, H5P_DEFAULT, imageSize) < 0) {
            throw std::runtime_error("Could not read /info/imageSize from depth calibration.");
        }
        height_ = static_cast<int>(imageSize[0]);
        width_ = static_cast<int>(imageSize[1]);
        if (height_ <= 0 || width_ <= 0 || imageSize[0] != height_ || imageSize[1] != width_) {
            throw std::runtime_error("Invalid image size in depth calibration.");
        }
    }

    void validateDatasets() {
        const auto coeffDims = dimsFor("/coeffs_map");
        const auto centerDims = dimsFor("/phase_center");
        const auto scaleDims = dimsFor("/phase_scale");
        const auto maskDims = dimsFor("/valid_mask");
        const std::vector<hsize_t> expected2{static_cast<hsize_t>(width_), static_cast<hsize_t>(height_)};
        const std::vector<hsize_t> expected3{3, static_cast<hsize_t>(width_), static_cast<hsize_t>(height_)};
        if (coeffDims != expected3 || centerDims != expected2 || scaleDims != expected2 || maskDims != expected2) {
            std::ostringstream message;
            message << "Unexpected MATLAB v7.3 HDF5 dimensions: coeffs_map=" << dimensionsText(coeffDims)
                    << ", phase_center=" << dimensionsText(centerDims)
                    << ", phase_scale=" << dimensionsText(scaleDims)
                    << ", valid_mask=" << dimensionsText(maskDims)
                    << ". Expected HDF5 order [3,W,H] and [W,H].";
            throw std::runtime_error(message.str());
        }
    }

    std::vector<hsize_t> dimsFor(const char* path) const {
        HidHandle dataset(H5Dopen2(file_.get(), path, H5P_DEFAULT), H5Dclose);
        return datasetDimensions(dataset.get());
    }

    static std::string dimensionsText(const std::vector<hsize_t>& dims) {
        std::ostringstream s;
        s << '[';
        for (std::size_t i = 0; i < dims.size(); ++i) {
            if (i != 0) s << ',';
            s << dims[i];
        }
        s << ']';
        return s.str();
    }

    std::vector<float> read2DFloat(const char* path, const std::vector<hsize_t>& start,
                                   const std::vector<hsize_t>& count, std::size_t size) const {
        std::vector<float> values(size);
        readHyperslab(path, start, count, H5T_NATIVE_FLOAT, values.data());
        return values;
    }

    std::vector<std::uint8_t> read2DU8(const char* path, const std::vector<hsize_t>& start,
                                       const std::vector<hsize_t>& count, std::size_t size) const {
        std::vector<std::uint8_t> values(size);
        readHyperslab(path, start, count, H5T_NATIVE_UINT8, values.data());
        return values;
    }

    std::vector<float> read3DFloat(const char* path, const std::vector<hsize_t>& start,
                                   const std::vector<hsize_t>& count, std::size_t size) const {
        std::vector<float> values(size);
        readHyperslab(path, start, count, H5T_NATIVE_FLOAT, values.data());
        return values;
    }

    void readHyperslab(const char* path, const std::vector<hsize_t>& start,
                       const std::vector<hsize_t>& count, hid_t nativeType, void* output) const {
        HidHandle dataset(H5Dopen2(file_.get(), path, H5P_DEFAULT), H5Dclose);
        HidHandle fileSpace(H5Dget_space(dataset.get()), H5Sclose);
        if (H5Sselect_hyperslab(fileSpace.get(), H5S_SELECT_SET, start.data(), nullptr,
                                count.data(), nullptr) < 0) {
            throw std::runtime_error(std::string("Could not select HDF5 block from ") + path);
        }
        HidHandle memorySpace(H5Screate_simple(static_cast<int>(count.size()), count.data(), nullptr), H5Sclose);
        if (H5Dread(dataset.get(), nativeType, memorySpace.get(), fileSpace.get(), H5P_DEFAULT, output) < 0) {
            throw std::runtime_error(std::string("Could not read HDF5 block from ") + path);
        }
    }

    fs::path fileName_;
    HidHandle file_;
    int width_ = 0;
    int height_ = 0;
};

CameraCalibration loadCameraCalibration(const fs::path& fileName, int expectedWidth, int expectedHeight) {
    if (!fs::is_regular_file(fileName)) {
        throw std::runtime_error("Camera YAML is missing. Run export_camera_calibration.m first: " + fileName.string());
    }
    cv::FileStorage storage(fileName.string(), cv::FileStorage::READ);
    if (!storage.isOpened()) {
        throw std::runtime_error("Could not open camera calibration YAML: " + fileName.string());
    }

    CameraCalibration camera;
    storage["image_width"] >> camera.width;
    storage["image_height"] >> camera.height;
    cv::Mat intrinsic;
    storage["intrinsic_matrix"] >> intrinsic;
    cv::Mat radial;
    cv::Mat tangential;
    storage["radial_distortion"] >> radial;
    storage["tangential_distortion"] >> tangential;
    if (reconstructionFrames==16) {
        storage["K"] >> intrinsic;
        storage["radial"] >> radial;
        storage["tangential"] >> tangential;
    }
    if (camera.width<1 || camera.height<1 ||
        (expectedWidth>0 && camera.width != expectedWidth) ||
        (expectedHeight>0 && camera.height != expectedHeight) || intrinsic.rows != 3 || intrinsic.cols != 3) {
        throw std::runtime_error("Camera calibration image size or intrinsic matrix dimensions are invalid.");
    }
    if (intrinsic.type() != CV_64F) intrinsic.convertTo(intrinsic, CV_64F);
    for (int row = 0; row < 3; ++row) {
        for (int col = 0; col < 3; ++col) {
            camera.K(row, col) = static_cast<float>(intrinsic.at<double>(row, col));
        }
    }
    if (!std::isfinite(camera.K(0, 0)) || !std::isfinite(camera.K(1, 1)) ||
        camera.K(0, 0) <= 0.0f || camera.K(1, 1) <= 0.0f) {
        throw std::runtime_error("Camera focal lengths in YAML must be finite and positive.");
    }
    radial = radial.reshape(1, 1);
    tangential = tangential.reshape(1, 1);
    if (radial.type() != CV_64F) radial.convertTo(radial, CV_64F);
    if (tangential.type() != CV_64F) tangential.convertTo(tangential, CV_64F);
    for (int i = 0; i < std::min(3, static_cast<int>(radial.total())); ++i) {
        camera.radial[static_cast<std::size_t>(i)] = static_cast<float>(radial.at<double>(0, i));
    }
    for (int i = 0; i < std::min(2, static_cast<int>(tangential.total())); ++i) {
        camera.tangential[static_cast<std::size_t>(i)] = static_cast<float>(tangential.at<double>(0, i));
    }
    return camera;
}

cv::Mat readGrayImage(const fs::path& folder, const std::string& name, int height, int width) {
    const auto readStarted = ReconstructionClock::now();
    const fs::path fileName = folder / name;
    if (!fs::is_regular_file(fileName)) {
        throw std::runtime_error("Missing image: " + fileName.string());
    }
    cv::Mat image = cv::imread(fileName.string(), cv::IMREAD_GRAYSCALE);
    if (image.empty()) {
        throw std::runtime_error("Could not decode image: " + fileName.string());
    }
    if (image.rows != height || image.cols != width || image.type() != CV_8UC1) {
        throw std::runtime_error("Image dimensions/type do not match calibration: " + fileName.string());
    }
    phaseTiming.readSeconds += elapsedSeconds(readStarted);
    return image;
}

void includeUnsaturated(const cv::Mat& image, cv::Mat& saturationMask, int threshold) {
    for (int row = 0; row < image.rows; ++row) {
        const auto* src = image.ptr<std::uint8_t>(row);
        auto* keep = saturationMask.ptr<std::uint8_t>(row);
        for (int col = 0; col < image.cols; ++col) {
            if (src[col] >= threshold) keep[col] = 0;
        }
    }
}

cv::Mat decodeGroupPhaseCpu(const fs::path& folder, int height, int width,
                         float minModulation = 8.0f, float minContrast = 20.0f,
                         float grayConfidence = 0.05f, bool recoverGrayBoundary = true,
                         float recoveryPhaseGuard = 0.05f, bool removeSaturated = true,
                         int saturationValue = 245, bool opticalQuality = true,
                         const fs::path& qualityDirectory = {}) {
    const std::size_t pixelCount = static_cast<std::size_t>(height) * static_cast<std::size_t>(width);
    const float twoPi = 2.0f * kPi;
    const bool trackQuality = opticalQuality || !qualityDirectory.empty();
    cv::Mat saturationMask(height, width, CV_8U, cv::Scalar(255));
    cv::Mat denominator(height, width, CV_32F);
    cv::Mat sum13;
    if (trackQuality) sum13.create(height, width, CV_32F);
    {
        cv::Mat i1 = readGrayImage(folder, "PS1.bmp", height, width);
        cv::Mat i3 = readGrayImage(folder, "PS3.bmp", height, width);
        if (removeSaturated) {
            includeUnsaturated(i1, saturationMask, saturationValue);
            includeUnsaturated(i3, saturationMask, saturationValue);
        }
        for (int row = 0; row < height; ++row) {
            const auto* a = i1.ptr<std::uint8_t>(row);
            const auto* b = i3.ptr<std::uint8_t>(row);
            auto* dst = denominator.ptr<float>(row);
            auto* sum = trackQuality ? sum13.ptr<float>(row) : nullptr;
            for (int col = 0; col < width; ++col) {
                dst[col] = static_cast<float>(a[col]) - static_cast<float>(b[col]);
                if (sum) sum[col] = static_cast<float>(a[col]) + static_cast<float>(b[col]);
            }
        }
    }

    cv::Mat phaseFraction(height, width, CV_32F);
    cv::Mat phase(height, width, CV_32F);
    cv::Mat phaseAmplitude, phaseClosure;
    if (trackQuality) {
        phaseAmplitude.create(height,width,CV_32F);
        phaseClosure.create(height,width,CV_32F);
    }
    cv::Mat modulationMask(height, width, CV_8U, cv::Scalar(0));
    {
        cv::Mat i2 = readGrayImage(folder, "PS2.bmp", height, width);
        cv::Mat i4 = readGrayImage(folder, "PS4.bmp", height, width);
        if (removeSaturated) {
            includeUnsaturated(i2, saturationMask, saturationValue);
            includeUnsaturated(i4, saturationMask, saturationValue);
        }
        cv::Mat numerator(height, width, CV_32F);
        for (int row = 0; row < height; ++row) {
            const auto* a = i2.ptr<std::uint8_t>(row);
            const auto* b = i4.ptr<std::uint8_t>(row);
            auto* dst = numerator.ptr<float>(row);
            for (int col = 0; col < width; ++col) {
                dst[col] = static_cast<float>(b[col]) - static_cast<float>(a[col]);
            }
        }
        for (int row = 0; row < height; ++row) {
            const auto* num = numerator.ptr<float>(row);
            const auto* den = denominator.ptr<float>(row);
            auto* fractions = phaseFraction.ptr<float>(row);
            auto* wrappedRow = phase.ptr<float>(row);
            auto* modulation = modulationMask.ptr<std::uint8_t>(row);
            const auto* sumA = trackQuality ? sum13.ptr<float>(row) : nullptr;
            const auto* i2Row = i2.ptr<std::uint8_t>(row);
            const auto* i4Row = i4.ptr<std::uint8_t>(row);
            auto* amplitudeRow = trackQuality ? phaseAmplitude.ptr<float>(row) : nullptr;
            auto* closureRow = trackQuality ? phaseClosure.ptr<float>(row) : nullptr;
            for (int col = 0; col < width; ++col) {
                float wrapped = std::atan2(num[col], den[col]);
                if (wrapped < 0.0f) wrapped += twoPi;
                if (wrapped >= twoPi) wrapped -= twoPi;
                fractions[col] = wrapped / twoPi;
                wrappedRow[col] = wrapped;
                const float amplitude = 0.5f * std::hypot(num[col], den[col]);
                if (trackQuality) {
                    amplitudeRow[col] = amplitude;
                    closureRow[col] = std::abs(sumA[col] - (static_cast<float>(i2Row[col])+static_cast<float>(i4Row[col]))) /
                        std::max(4.0f * amplitude, 1.0f);
                }
                modulation[col] = (amplitude >= minModulation && amplitude > 0.0f) ? 255 : 0;
            }
        }
    }
    denominator.release();
    sum13.release();

    cv::Mat contrast(height, width, CV_32F);
    cv::Mat contrastMask(height, width, CV_8U, cv::Scalar(0));
    cv::Mat referenceSaturationMask(height, width, CV_8U, cv::Scalar(255));
    {
        cv::Mat black = readGrayImage(folder, "black.bmp", height, width);
        cv::Mat white = readGrayImage(folder, "white.bmp", height, width);
        if (removeSaturated) {
            includeUnsaturated(black, referenceSaturationMask, saturationValue);
            includeUnsaturated(white, referenceSaturationMask, saturationValue);
        }
        for (int row = 0; row < height; ++row) {
            const auto* b = black.ptr<std::uint8_t>(row);
            const auto* w = white.ptr<std::uint8_t>(row);
            auto* c = contrast.ptr<float>(row);
            auto* valid = contrastMask.ptr<std::uint8_t>(row);
            for (int col = 0; col < width; ++col) {
                c[col] = static_cast<float>(w[col]) - static_cast<float>(b[col]);
                valid[col] = c[col] >= minContrast ? 255 : 0;
            }
        }
    }

    cv::Mat halfIndex(height, width, CV_16U, cv::Scalar(0));
    cv::Mat binaryBit(height, width, CV_8U, cv::Scalar(0));
    cv::Mat grayConfidenceMask(height, width, CV_8U, cv::Scalar(255));
    cv::Mat graySaturationMask(height, width, CV_8U, cv::Scalar(255));
    cv::Mat grayFailureBits(height, width, CV_8U, cv::Scalar(0));
    for (int bitIndex = 1; bitIndex <= kExpectedBits; ++bitIndex) {
        std::ostringstream imageName;
        imageName << "GC" << bitIndex << ".bmp";
        std::ostringstream inverseName;
        inverseName << "GC" << bitIndex << "_inv.bmp";
        cv::Mat image = readGrayImage(folder, imageName.str(), height, width);
        cv::Mat inverse = readGrayImage(folder, inverseName.str(), height, width);
        if (removeSaturated) {
            includeUnsaturated(image, graySaturationMask, saturationValue);
            includeUnsaturated(inverse, graySaturationMask, saturationValue);
        }
        const std::uint8_t failureBit = static_cast<std::uint8_t>(1u << (bitIndex - 1));
        const std::uint8_t remainingMask = static_cast<std::uint8_t>((1u << (kExpectedBits - bitIndex + 1)) - 1u);
        for (int row = 0; row < height; ++row) {
            const auto* a = image.ptr<std::uint8_t>(row);
            const auto* b = inverse.ptr<std::uint8_t>(row);
            const auto* c = contrast.ptr<float>(row);
            auto* confident = grayConfidenceMask.ptr<std::uint8_t>(row);
            auto* failures = grayFailureBits.ptr<std::uint8_t>(row);
            auto* binary = binaryBit.ptr<std::uint8_t>(row);
            auto* indices = halfIndex.ptr<std::uint16_t>(row);
            for (int col = 0; col < width; ++col) {
                const int difference = static_cast<int>(a[col]) - static_cast<int>(b[col]);
                const float margin = 0.5f * static_cast<float>(std::abs(difference));
                const float threshold = std::max(grayConfidence * c[col], 0.0f);
                const bool pairValid = margin > threshold;
                if (!pairValid) {
                    confident[col] = 0;
                    failures[col] = static_cast<std::uint8_t>(failures[col] | failureBit);
                }
                binary[col] = static_cast<std::uint8_t>(binary[col] ^ static_cast<std::uint8_t>(difference > 0));
                indices[col] = static_cast<std::uint16_t>((indices[col] << 1u) + binary[col]);
            }
        }
        (void)remainingMask;
    }

    std::size_t validCount = 0, opticalRejected = 0;
    cv::Mat qualityRejections(height, width, CV_8U, cv::Scalar(0));
    for (int row = 0; row < height; ++row) {
        const auto* fraction = phaseFraction.ptr<float>(row);
        const auto* modulation = modulationMask.ptr<std::uint8_t>(row);
        const auto* contrastValid = contrastMask.ptr<std::uint8_t>(row);
        const auto* saturation = saturationMask.ptr<std::uint8_t>(row);
        const auto* referenceSaturation = referenceSaturationMask.ptr<std::uint8_t>(row);
        const auto* graySaturation = graySaturationMask.ptr<std::uint8_t>(row);
        const auto* grayConfidenceValid = grayConfidenceMask.ptr<std::uint8_t>(row);
        const auto* failures = grayFailureBits.ptr<std::uint8_t>(row);
        const auto* indices = halfIndex.ptr<std::uint16_t>(row);
        auto* output = phase.ptr<float>(row);
        for (int col = 0; col < width; ++col) {
            const float normalizedModulation = trackQuality ? 2.0f * phaseAmplitude.at<float>(row, col) /
                std::max(contrast.at<float>(row, col), 1.0f) : 1.0f;
            const bool qualityValid = !opticalQuality || (normalizedModulation >= 0.20f && phaseClosure.at<float>(row, col) <= 0.20f);
            const bool baseValid = modulation[col] != 0 && saturation[col] != 0 && contrastValid[col] != 0 &&
                                   referenceSaturation[col] != 0 && graySaturation[col] != 0;
            bool accepted = baseValid && grayConfidenceValid[col] != 0;
            if (!accepted && recoverGrayBoundary && baseValid) {
                const std::uint8_t failureCode = failures[col];
                for (int bitIndex = 1; bitIndex <= kExpectedBits && !accepted; ++bitIndex) {
                    const std::uint8_t failureBit = static_cast<std::uint8_t>(1u << (bitIndex - 1));
                    if (failureCode != failureBit) continue;
                    const std::uint16_t q1 = indices[col];
                    const std::uint16_t q2 = static_cast<std::uint16_t>(q1 ^ ((1u << (kExpectedBits - bitIndex + 1)) - 1u));
                    // MATLAB promotes candidates and fractions to double in
                    // the ambiguous Gray-boundary recovery branch.
                    const double c1 = (static_cast<double>(q1) + 0.5) * 0.5 - static_cast<double>(fraction[col]);
                    const double c2 = (static_cast<double>(q2) + 0.5) * 0.5 - static_cast<double>(fraction[col]);
                    const int k1 = static_cast<int>(std::round(c1));
                    const int k2 = static_cast<int>(std::round(c2));
                    constexpr double doubleTwoPi = 6.28318530717958647692;
                    const bool stable = (0.5 - std::abs(c1 - k1)) * doubleTwoPi > recoveryPhaseGuard &&
                                        (0.5 - std::abs(c2 - k2)) * doubleTwoPi > recoveryPhaseGuard;
                    accepted = k1 == k2 && stable;
                }
            }
            if (accepted && !qualityValid) {
                ++opticalRejected;
                qualityRejections.at<std::uint8_t>(row, col) = static_cast<std::uint8_t>(
                    (normalizedModulation < 0.20f ? 1 : 0) |
                    (phaseClosure.at<float>(row, col) > 0.20f ? 2 : 0));
                accepted = false;
            }
            if (accepted) {
                const float halfCenter = (static_cast<float>(indices[col]) + 0.5f) * 0.5f;
                const int period = static_cast<int>(std::round(halfCenter - fraction[col]));
                output[col] = output[col] + twoPi * static_cast<float>(period);
                ++validCount;
            } else {
                output[col] = std::numeric_limits<float>::quiet_NaN();
            }
        }
    }
    std::cout << "  phase valid: " << validCount << " / " << pixelCount
              << "; optical gate rejected=" << opticalRejected << "\n";
    if (!qualityDirectory.empty()) {
        fs::create_directories(qualityDirectory);
        const auto saveMetric = [&](const char* name, const cv::Mat& metric, double scale) {
            cv::Mat encoded; metric.convertTo(encoded, CV_16U, scale);
            if (!cv::imwrite((qualityDirectory / name).string(), encoded))
                throw std::runtime_error("Failed writing optical quality map");
        };
        saveMetric("modulation_x100.png", phaseAmplitude, 100.0);
        cv::Mat ratio; cv::max(contrast, 1.0, ratio); cv::divide(2.0*phaseAmplitude, ratio, ratio);
        saveMetric("normalized_modulation_x10000.png", ratio, 10000.0);
        saveMetric("four_step_closure_x10000.png", phaseClosure, 10000.0);
        if (!cv::imwrite((qualityDirectory / "optical_rejection_bits.png").string(), qualityRejections))
            throw std::runtime_error("Failed writing optical rejection map");
        std::ofstream report(qualityDirectory / "optical_quality.json");
        report << "{\"enabled\":" << (opticalQuality ? "true" : "false")
               << ",\"minNormalizedModulation\":0.2,\"maxFourStepClosure\":0.2,\"rejectedPreviouslyValidPixels\":"
               << opticalRejected << ",\"phaseValidPixels\":" << validCount << "}\n";
        if (!report) throw std::runtime_error("Failed writing optical quality report");
    }
    return phase;
}

#if RECONSTRUCTION_HAS_CUDA
const std::vector<float>& cudaPhaseLookup() {
    // Mono8 differences have only 511*511 possibilities. Evaluate all 64
    // unwrapped phases with the CPU oracle's math/rounding once, then reuse on
    // GPU. This avoids tiny libm/CUDA differences changing voxel membership.
    static const auto table = [] {
        constexpr std::size_t pairs = 511u * 511u;
        const float twoPi = 2.0f * kPi;
        std::vector<float> values(66u * pairs);
        for (int numerator = -255; numerator <= 255; ++numerator) {
            for (int denominator = -255; denominator <= 255; ++denominator) {
                const auto i = static_cast<std::size_t>(numerator + 255) * 511u + denominator + 255;
                float wrapped = std::atan2(static_cast<float>(numerator), static_cast<float>(denominator));
                if (wrapped < 0.0f) wrapped += twoPi;
                if (wrapped >= twoPi) wrapped -= twoPi;
                values[i] = wrapped;
                values[pairs + i] = 0.5f * std::hypot(static_cast<float>(numerator), static_cast<float>(denominator));
            }
        }
        for (int index = 0; index < 64; ++index) {
            const float halfCenter = (static_cast<float>(index) + 0.5f) * 0.5f;
            for (std::size_t i = 0; i < pairs; ++i) {
                const float fraction = values[i] / twoPi;
                const int period = static_cast<int>(std::round(halfCenter - fraction));
                values[(2u + index) * pairs + i] = values[i] + twoPi * static_cast<float>(period);
            }
        }
        return values;
    }();
    return table;
}
#endif

cv::Mat decodeGroupPhase(const fs::path& folder, int height, int width,
                         float minModulation = 8.0f, float minContrast = 20.0f,
                         float grayConfidence = 0.05f, bool recoverGrayBoundary = true,
                         float recoveryPhaseGuard = 0.05f, bool removeSaturated = true,
                         int saturationValue = 245, bool opticalQuality = true,
                         const fs::path& qualityDirectory = {}) {
    phaseTiming = PhaseTiming{};
#if RECONSTRUCTION_HAS_CUDA
    thread_local std::optional<std::pair<bool, std::string>> availability;
    if (reconstructionBackend != "cpu" && !availability) {
        std::string reason;
        const bool available = recon::cudaPhaseAvailable(reason);
        availability = std::make_pair(available, reason);
    }
    if (reconstructionBackend == "cuda" && !availability->first)
        throw std::runtime_error("CUDA phase requested but unavailable: " + availability->second);
    if (reconstructionBackend != "cpu" && availability->first) {
        const auto pixels = static_cast<std::size_t>(height) * width;
        if (height <= 0 || width <= 0 || pixels > std::numeric_limits<std::size_t>::max() / 18)
            throw std::runtime_error("Invalid CUDA image dimensions");
        std::vector<std::uint8_t> images(18 * pixels);
        std::vector<std::string> names{"PS1.bmp", "PS2.bmp", "PS3.bmp", "PS4.bmp", "black.bmp", "white.bmp"};
        for (int bit = 1; bit <= kExpectedBits; ++bit) {
            names.push_back("GC" + std::to_string(bit) + ".bmp");
            names.push_back("GC" + std::to_string(bit) + "_inv.bmp");
        }
        for (std::size_t i = 0; i < names.size(); ++i) {
            const auto image = readGrayImage(folder, names[i], height, width);
            for (int row = 0; row < height; ++row)
                std::copy_n(image.ptr<std::uint8_t>(row), width,
                    images.data() + i * pixels + static_cast<std::size_t>(row) * width);
        }
        recon::PhaseParameters parameters;
        parameters.minModulation = minModulation; parameters.minContrast = minContrast;
        parameters.grayConfidence = grayConfidence; parameters.recoverGrayBoundary = recoverGrayBoundary;
        parameters.recoveryPhaseGuard = recoveryPhaseGuard; parameters.removeSaturated = removeSaturated;
        parameters.saturationValue = saturationValue; parameters.opticalQuality = opticalQuality;
        thread_local recon::CudaPhaseDecoder decoder;
        auto decoded = decoder.decode(images, pixels, parameters, !qualityDirectory.empty(), cudaPhaseLookup());
        phaseTiming.backend = "cuda";
        phaseTiming.kernelSeconds = decoded.kernelSeconds;
        cv::Mat phase = cv::Mat(height, width, CV_32F, decoded.phase.data()).clone();
        std::cout << "  phase valid: " << decoded.validCount << " / " << pixels
                  << "; optical gate rejected=" << decoded.opticalRejected << "\n"
                  << "  CUDA phase: upload=" << decoded.uploadSeconds << ", kernel=" << decoded.kernelSeconds
                  << ", download=" << decoded.downloadSeconds << " s\n";
        if (!qualityDirectory.empty()) {
            fs::create_directories(qualityDirectory);
            cv::Mat amplitude(height, width, CV_32F, decoded.metrics.data());
            cv::Mat closure(height, width, CV_32F, decoded.metrics.data() + pixels);
            cv::Mat contrast(height, width, CV_32F, decoded.metrics.data() + 2 * pixels);
            const auto saveMetric = [&](const char* name, const cv::Mat& metric, double scale) {
                cv::Mat encoded; metric.convertTo(encoded, CV_16U, scale);
                if (!cv::imwrite((qualityDirectory / name).string(), encoded))
                    throw std::runtime_error("Failed writing CUDA optical quality map");
            };
            saveMetric("modulation_x100.png", amplitude, 100.0);
            cv::Mat ratio; cv::max(contrast, 1.0, ratio); cv::divide(2.0 * amplitude, ratio, ratio);
            saveMetric("normalized_modulation_x10000.png", ratio, 10000.0);
            saveMetric("four_step_closure_x10000.png", closure, 10000.0);
            if (!cv::imwrite((qualityDirectory / "optical_rejection_bits.png").string(),
                cv::Mat(height, width, CV_8U, decoded.rejectionBits.data())))
                throw std::runtime_error("Failed writing CUDA optical rejection map");
            std::ofstream report(qualityDirectory / "optical_quality.json");
            report << "{\"enabled\":" << (opticalQuality ? "true" : "false")
                   << ",\"minNormalizedModulation\":0.2,\"maxFourStepClosure\":0.2,\"rejectedPreviouslyValidPixels\":"
                   << decoded.opticalRejected << ",\"phaseValidPixels\":" << decoded.validCount << "}\n";
            if (!report) throw std::runtime_error("Failed writing CUDA optical quality report");
        }
        return phase;
    }
#else
    if (reconstructionBackend == "cuda") throw std::runtime_error("CUDA phase support was not built");
#endif
    return decodeGroupPhaseCpu(folder, height, width, minModulation, minContrast, grayConfidence,
        recoverGrayBoundary, recoveryPhaseGuard, removeSaturated, saturationValue, opticalQuality, qualityDirectory);
}

void runOpticalQualitySelfTest(const fs::path& directory) {
    fs::create_directories(directory);
    const auto image=[&](const std::string& name, std::array<std::uint8_t,3> values) {
        cv::Mat pixels(1,3,CV_8U,values.data());
        if (!cv::imwrite((directory/name).string(),pixels)) throw std::runtime_error("Optical fixture write failed");
    };
    image("PS1.bmp",{140,180,110}); image("PS2.bmp",{100,100,100});
    image("PS3.bmp",{60,100,90}); image("PS4.bmp",{100,100,100});
    image("white.bmp",{210,210,210}); image("black.bmp",{10,10,10});
    for (int bit=1;bit<=6;++bit) {
        image("GC"+std::to_string(bit)+".bmp",{190,190,190});
        image("GC"+std::to_string(bit)+"_inv.bmp",{30,30,30});
    }
    const auto legacy=decodeGroupPhase(directory,1,3,8,20,0.05f,true,0.05f,true,245,false);
    const auto quality=decodeGroupPhase(directory,1,3,8,20,0.05f,true,0.05f,true,245,true);
    for (int col=0;col<3;++col)
        if (!std::isfinite(legacy.at<float>(0,col))) throw std::runtime_error("Legacy optical fixture failed");
    if (quality.at<float>(0,0)!=legacy.at<float>(0,0) ||
        std::isfinite(quality.at<float>(0,1)) || std::isfinite(quality.at<float>(0,2)))
        throw std::runtime_error("Optical gate failed valid sinusoid, closure or normalized-modulation regression");
    // One ambiguous low Gray bit is recoverable at phase pi; two ambiguous
    // bits must remain rejected. Quality gating must not recreate stripe gaps.
    image("PS1.bmp",{60,60,60}); image("PS3.bmp",{140,140,140});
    for (int bit=1;bit<=6;++bit) {
        image("GC"+std::to_string(bit)+".bmp",{30,30,30});
        image("GC"+std::to_string(bit)+"_inv.bmp",{190,190,190});
    }
    image("GC6.bmp",{100,100,30}); image("GC6_inv.bmp",{100,100,190});
    image("GC5.bmp",{30,100,30}); image("GC5_inv.bmp",{190,100,190});
    const auto recovery=decodeGroupPhase(directory,1,3,8,20,0.05f,true,0.05f,true,245,true);
    if (!std::isfinite(recovery.at<float>(0,0)) || std::isfinite(recovery.at<float>(0,1)) ||
        !std::isfinite(recovery.at<float>(0,2)))
        throw std::runtime_error("Optical gate changed Gray-boundary recovery");
    std::cout << "Optical-quality self-tests passed: sinusoid, low modulation, inconsistent phase steps, Gray recovery.\n";
}

void runPhaseBackendSelfTest(const fs::path& directory) {
#if RECONSTRUCTION_HAS_CUDA
    std::string reason;
    if (!recon::cudaPhaseAvailable(reason)) throw std::runtime_error("CUDA phase self-test requires a GPU: " + reason);
    for (const auto* backend : {"cpu", "cuda"}) {
        reconstructionBackend = backend;
        runOpticalQualitySelfTest(directory / backend);
    }
    constexpr int rows = 17, cols = 263; // Includes a partial CUDA block and row boundary.
    const auto fixture = directory / "differential";
    fs::create_directories(fixture);
    std::vector<cv::Mat> images;
    for (int frame = 0; frame < 18; ++frame) images.emplace_back(rows, cols, CV_8U);
    std::uint32_t random = 123456789;
    for (int i = 0; i < rows * cols; ++i) {
        for (auto& image : images) {
            random = random * 1664525u + 1013904223u;
            image.ptr<std::uint8_t>()[i] = static_cast<std::uint8_t>(random >> 24);
        }
        if (i % 3 == 0) continue; // Random invalid/saturated/low-quality inputs.
        const double angle = (i % 1024) * 6.28318530717958647692 / 1024;
        const auto c = static_cast<int>(std::round(65 * std::cos(angle)));
        const auto s = static_cast<int>(std::round(65 * std::sin(angle)));
        images[0].ptr<std::uint8_t>()[i] = static_cast<std::uint8_t>(128 + c);
        images[1].ptr<std::uint8_t>()[i] = static_cast<std::uint8_t>(128 - s);
        images[2].ptr<std::uint8_t>()[i] = static_cast<std::uint8_t>(128 - c);
        images[3].ptr<std::uint8_t>()[i] = static_cast<std::uint8_t>(128 + s);
        images[4].ptr<std::uint8_t>()[i] = 10; images[5].ptr<std::uint8_t>()[i] = 220;
        const int binary = i % 64, gray = binary ^ (binary >> 1);
        for (int bit = 0; bit < 6; ++bit) {
            const bool on = (gray & (1 << (5 - bit))) != 0;
            images[6 + 2 * bit].ptr<std::uint8_t>()[i] = on ? 190 : 30;
            images[7 + 2 * bit].ptr<std::uint8_t>()[i] = on ? 30 : 190;
        }
        // Exercise one/two ambiguous Gray bits, saturation and threshold boundaries.
        if (i % 11 == 0) images[16].ptr<std::uint8_t>()[i] = images[17].ptr<std::uint8_t>()[i] = 100;
        if (i % 23 == 0) images[14].ptr<std::uint8_t>()[i] = images[15].ptr<std::uint8_t>()[i] = 100;
        if (i % 31 == 0) images[0].ptr<std::uint8_t>()[i] = 245;
    }
    std::vector<std::string> names{"PS1.bmp", "PS2.bmp", "PS3.bmp", "PS4.bmp", "black.bmp", "white.bmp"};
    for (int bit = 1; bit <= 6; ++bit) {
        names.push_back("GC" + std::to_string(bit) + ".bmp");
        names.push_back("GC" + std::to_string(bit) + "_inv.bmp");
    }
    for (std::size_t i = 0; i < images.size(); ++i)
        if (!cv::imwrite((fixture / names[i]).string(), images[i])) throw std::runtime_error("Phase differential fixture write failed");
    double maxError = 0;
    for (int mode = 0; mode < 8; ++mode) {
        reconstructionBackend = "cpu";
        const auto cpu = decodeGroupPhase(fixture, rows, cols, 8, 20, 0.05f, (mode & 1) != 0,
            0.05f, (mode & 2) != 0, 245, (mode & 4) != 0, directory / "cpu_metrics");
        reconstructionBackend = "cuda";
        const auto gpu = decodeGroupPhase(fixture, rows, cols, 8, 20, 0.05f, (mode & 1) != 0,
            0.05f, (mode & 2) != 0, 245, (mode & 4) != 0, directory / "cuda_metrics");
        for (int i = 0; i < rows * cols; ++i) {
            const float a = cpu.ptr<float>()[i], b = gpu.ptr<float>()[i];
            if (std::isfinite(a) != std::isfinite(b)) throw std::runtime_error("CPU/CUDA phase validity mismatch");
            if (std::isfinite(a)) maxError = std::max(maxError, static_cast<double>(std::abs(a - b)));
        }
        const auto a = cv::imread((directory / "cpu_metrics/optical_rejection_bits.png").string(), cv::IMREAD_UNCHANGED);
        const auto b = cv::imread((directory / "cuda_metrics/optical_rejection_bits.png").string(), cv::IMREAD_UNCHANGED);
        if (cv::countNonZero(a != b)) throw std::runtime_error("CPU/CUDA optical rejection mismatch");
    }
    if (maxError != 0.0) throw std::runtime_error("CPU/CUDA phase numeric mismatch");
    t16::runCudaSelfTests();
    std::cout << "CPU/CUDA phase differential tests passed; max error=" << maxError << " rad\n";
#else
    (void)directory;
    throw std::runtime_error("CUDA phase self-test requires RECONSTRUCTION_ENABLE_CUDA");
#endif
}

float medianOf(std::vector<float>& values) {
    if (values.empty()) return std::numeric_limits<float>::quiet_NaN();
    const std::size_t middle = values.size() / 2;
    std::nth_element(values.begin(), values.begin() + static_cast<std::ptrdiff_t>(middle), values.end());
    const float upper = values[middle];
    if ((values.size() & 1u) != 0u) return upper;
    const float lower = *std::max_element(values.begin(), values.begin() + static_cast<std::ptrdiff_t>(middle));
    return 0.5f * (lower + upper);
}

DepthStats postprocessDepth(cv::Mat& depth, cv::Mat& valid, const DepthOptions& options) {
    DepthStats stats;
    if (!options.enabled) {
        stats.outputPixels = static_cast<std::size_t>(cv::countNonZero(valid));
        return stats;
    }
    stats.inputPixels = static_cast<std::size_t>(cv::countNonZero(valid));
    if (options.maskErosionRadius > 0) {
        cv::Mat kernel = (cv::Mat_<std::uint8_t>(3, 3) << 0, 1, 0, 1, 1, 1, 0, 1, 0);
        cv::Mat eroded;
        cv::erode(valid, eroded, kernel, cv::Point(-1, -1), options.maskErosionRadius,
                  cv::BORDER_CONSTANT, cv::Scalar(255));
        stats.removedByErosion = static_cast<std::size_t>(cv::countNonZero(valid)) -
                                 static_cast<std::size_t>(cv::countNonZero(eroded));
        valid = eroded;
    }

    if (options.outlierFilter && cv::countNonZero(valid) > 0) {
        cv::Mat source = depth.clone();
        source.setTo(std::numeric_limits<float>::quiet_NaN(), valid == 0);
        cv::Mat unsupported(depth.size(), CV_8U, cv::Scalar(0));
        cv::Mat outliers(depth.size(), CV_8U, cv::Scalar(0));
        std::array<float, 8> neighbors{};
        std::vector<float> values;
        values.reserve(8);
        for (int row = 0; row < depth.rows; ++row) {
            const auto* validRow = valid.ptr<std::uint8_t>(row);
            for (int col = 0; col < depth.cols; ++col) {
                if (validRow[col] == 0) continue;
                values.clear();
                int count = 0;
                for (int dy = -1; dy <= 1; ++dy) {
                    for (int dx = -1; dx <= 1; ++dx) {
                        if (dx == 0 && dy == 0) continue;
                        const int y = row + dy;
                        const int x = col + dx;
                        if (x < 0 || y < 0 || x >= depth.cols || y >= depth.rows) continue;
                        if (valid.at<std::uint8_t>(y, x) == 0) continue;
                        const float neighbor = source.at<float>(y, x);
                        if (std::isfinite(neighbor)) {
                            values.push_back(neighbor);
                            neighbors[static_cast<std::size_t>(count++)] = neighbor;
                        }
                    }
                }
                if (count < options.outlierMinNeighbors) {
                    unsupported.at<std::uint8_t>(row, col) = 255;
                    continue;
                }
                std::vector<float> medianValues = values;
                const float center = medianOf(medianValues);
                for (float& value : values) value = std::abs(value - center);
                const float mad = medianOf(values);
                const float threshold = std::max(options.outlierThresholdMM,
                                                 options.outlierMADMultiplier * 1.4826f * mad);
                if (std::abs(source.at<float>(row, col) - center) > threshold) {
                    outliers.at<std::uint8_t>(row, col) = 255;
                }
            }
        }
        cv::Mat removed;
        cv::bitwise_or(unsupported, outliers, removed);
        stats.removedBySupport = static_cast<std::size_t>(cv::countNonZero(unsupported));
        stats.removedByOutlier = static_cast<std::size_t>(cv::countNonZero(outliers));
        valid.setTo(0, removed);
    }

    if (cv::countNonZero(valid) == 0) {
        depth.setTo(std::numeric_limits<float>::quiet_NaN());
        stats.outputPixels = 0;
        return stats;
    }
    std::vector<float> validValues;
    validValues.reserve(static_cast<std::size_t>(cv::countNonZero(valid)));
    for (int row = 0; row < depth.rows; ++row) {
        const auto* d = depth.ptr<float>(row);
        const auto* v = valid.ptr<std::uint8_t>(row);
        for (int col = 0; col < depth.cols; ++col) if (v[col] != 0 && std::isfinite(d[col])) validValues.push_back(d[col]);
    }
    const float fillValue = medianOf(validValues);
    cv::Mat work = depth.clone();
    work.setTo(fillValue, valid == 0);

    if (options.medianFilter) {
        if (options.medianKernel < 3 || (options.medianKernel & 1) == 0) {
            throw std::runtime_error("depthMedianKernel must be odd and >= 3.");
        }
        cv::Mat padded;
        const int radius = options.medianKernel / 2;
        cv::copyMakeBorder(work, padded, radius, radius, radius, radius, cv::BORDER_REFLECT);
        cv::Mat filtered;
        cv::medianBlur(padded, filtered, options.medianKernel);
        work = filtered(cv::Rect(radius, radius, depth.cols, depth.rows)).clone();
    }
    if (options.bilateralFilter) {
        // The MATLAB defaults disable this branch. Fail explicitly rather than
        // silently substituting OpenCV's different range-sigma convention.
        throw std::runtime_error("MATLAB imbilatfilt is enabled but has no verified C++ equivalent yet.");
    }
    if (options.gradientFilter) {
        cv::Mat edge(depth.size(), CV_8U, cv::Scalar(0));
        for (int row = 0; row < depth.rows; ++row) {
            auto* edgeRow = edge.ptr<std::uint8_t>(row);
            for (int col = 0; col < depth.cols; ++col) {
                const int x0 = std::max(0, col - 1);
                const int x1 = std::min(depth.cols - 1, col + 1);
                const int y0 = std::max(0, row - 1);
                const int y1 = std::min(depth.rows - 1, row + 1);
                const float gx = (work.at<float>(row, x1) - work.at<float>(row, x0)) /
                                 static_cast<float>(x1 - x0);
                const float gy = (work.at<float>(y1, col) - work.at<float>(y0, col)) /
                                 static_cast<float>(y1 - y0);
                if (std::hypot(gx, gy) > options.gradientThresholdMM) edgeRow[col] = 255;
            }
        }
        stats.removedByGradient = static_cast<std::size_t>(cv::countNonZero(valid & edge));
        valid.setTo(0, edge);
    }
    depth = work;
    depth.setTo(std::numeric_limits<float>::quiet_NaN(), valid == 0);
    stats.outputPixels = static_cast<std::size_t>(cv::countNonZero(valid));
    return stats;
}

std::array<float, 2> normalizedRay(int matlabRow, int matlabColumn, const CameraCalibration& camera) {
    const float fx = camera.K(0, 0);
    const float fy = camera.K(1, 1);
    const float skew = camera.K(0, 1);
    const float cx = camera.K(0, 2);
    const float cy = camera.K(1, 2);
    const float yd = (static_cast<float>(matlabRow) - cy) / fy;
    const float xd = (static_cast<float>(matlabColumn) - cx - skew * yd) / fx;
    float x = xd;
    float y = yd;
    for (int iter = 0; iter < 8; ++iter) {
        const float r2 = x * x + y * y;
        const float r4 = r2 * r2;
        const float radialScale = 1.0f + camera.radial[0] * r2 + camera.radial[1] * r4 +
                                  camera.radial[2] * r4 * r2;
        const float dx = 2.0f * camera.tangential[0] * x * y + camera.tangential[1] * (r2 + 2.0f * x * x);
        const float dy = camera.tangential[0] * (r2 + 2.0f * y * y) + 2.0f * camera.tangential[1] * x * y;
        x = (xd - dx) / radialScale;
        y = (yd - dy) / radialScale;
    }
    return {{x, y}};
}

struct ReconstructedGroup {
    cv::Mat phase;
    cv::Mat phaseValid;
    cv::Mat depth;
    cv::Mat depthValid;
    cv::Mat directEvidence;
    std::vector<Point3f> points;
    DepthStats depthStats;
    FilterStats pointStats;
};

void writeBinaryPly(const fs::path& fileName, const std::vector<Point3f>& points);

// Validation dumps preserve float32 values, including NaNs, without PNG
// quantization. Matrices are H-by-W in row-major, little-endian storage.
void writeFloatMatrix(const fs::path& fileName, const cv::Mat& values) {
    if (values.type() != CV_32F) throw std::runtime_error("Expected a float32 validation matrix.");
    fs::create_directories(fileName.parent_path());
    std::ofstream output(fileName, std::ios::binary);
    if (!output) throw std::runtime_error("Could not create validation matrix: " + fileName.string());
    for (int row = 0; row < values.rows; ++row) {
        output.write(reinterpret_cast<const char*>(values.ptr<float>(row)),
                     static_cast<std::streamsize>(values.cols) * sizeof(float));
    }
    if (!output) throw std::runtime_error("Failed writing validation matrix: " + fileName.string());
}

std::vector<Point3f> voxelAverage(const std::vector<Point3f>& points, double leafSize) {
    if (leafSize <= 0.0 || points.empty()) return points;
    struct Accumulator {
        double x = 0.0;
        double y = 0.0;
        double z = 0.0;
        std::size_t count = 0;
    };
    using Key = std::array<std::int64_t, 3>;
    std::map<Key, Accumulator> voxels;
    Point3f origin{std::numeric_limits<float>::infinity(),
                   std::numeric_limits<float>::infinity(),
                   std::numeric_limits<float>::infinity()};
    for (const auto& p : points) {
        if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) continue;
        origin.x = std::min(origin.x, p.x);
        origin.y = std::min(origin.y, p.y);
        origin.z = std::min(origin.z, p.z);
    }
    const double inverseLeafSize = 1.0 / leafSize;
    for (const auto& p : points) {
        if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) continue;
        // MATLAB gridAverage anchors at XYZ minima, with a double-precision
        // inverse step. PCL VoxelGrid anchors at zero and changes voxel membership.
        // Order keys Z,Y,X to match MATLAB's X-fastest linear voxel ordering.
        const Key key{{static_cast<std::int64_t>(std::floor(static_cast<double>(p.z - origin.z) * inverseLeafSize)),
                       static_cast<std::int64_t>(std::floor(static_cast<double>(p.y - origin.y) * inverseLeafSize)),
                       static_cast<std::int64_t>(std::floor(static_cast<double>(p.x - origin.x) * inverseLeafSize))}};
        auto& sum = voxels[key];
        sum.x += p.x;
        sum.y += p.y;
        sum.z += p.z;
        ++sum.count;
    }
    std::vector<Point3f> output;
    output.reserve(voxels.size());
    for (const auto& entry : voxels) {
        const auto& a = entry.second;
        const double count = static_cast<double>(a.count);
        output.push_back({static_cast<float>(a.x / count), static_cast<float>(a.y / count), static_cast<float>(a.z / count)});
    }
    return output;
}

std::vector<Point3f> statisticalFilterFlann(const std::vector<Point3f>& points, int neighbors, float stdMultiplier) {
    if (points.size() <= static_cast<std::size_t>(std::max(3, neighbors))) return points;
    cv::Mat samples(static_cast<int>(points.size()), 3, CV_32F);
    for (int i = 0; i < samples.rows; ++i) {
        samples.at<float>(i, 0) = points[static_cast<std::size_t>(i)].x;
        samples.at<float>(i, 1) = points[static_cast<std::size_t>(i)].y;
        samples.at<float>(i, 2) = points[static_cast<std::size_t>(i)].z;
    }
    cv::flann::Index index(samples, cv::flann::KDTreeIndexParams(1));
    const int k = std::min(neighbors + 1, samples.rows);
    std::vector<double> averageDistances(points.size(), 0.0);
    constexpr int batchSize = 4096;
    for (int first = 0; first < samples.rows; first += batchSize) {
        const int count = std::min(batchSize, samples.rows - first);
        cv::Mat indices(count, k, CV_32S);
        cv::Mat squaredDistances(count, k, CV_32F);
        index.knnSearch(samples.rowRange(first, first + count), indices, squaredDistances, k,
                        cv::flann::SearchParams(-1, 0.0f, true));
        for (int local = 0; local < count; ++local) {
            double sum = 0.0;
            int used = 0;
            for (int j = 0; j < k && used < neighbors; ++j) {
                if (indices.at<int>(local, j) == first + local) continue;
                sum += std::max(0.0f, squaredDistances.at<float>(local, j));
                ++used;
            }
            averageDistances[static_cast<std::size_t>(first + local)] = used == 0 ? 0.0 : sum / used;
        }
    }
    const double mean = std::accumulate(averageDistances.begin(), averageDistances.end(), 0.0) /
                        static_cast<double>(averageDistances.size());
    double squared = 0.0;
    for (double distance : averageDistances) squared += (distance - mean) * (distance - mean);
    const double standardDeviation = std::sqrt(squared / static_cast<double>(averageDistances.size() - 1));
    const double threshold = mean + static_cast<double>(stdMultiplier) * standardDeviation;
    std::vector<Point3f> output;
    output.reserve(points.size());
    for (std::size_t i = 0; i < points.size(); ++i) {
        if (averageDistances[i] <= threshold) output.push_back(points[i]);
    }
    return output;
}

std::vector<Point3f> postprocessPointCloud(const std::vector<Point3f>& points,
                                            const PointCloudOptions& options, FilterStats& stats,
                                            const fs::path& validationDirectory = {}) {
    stats.inputPoints = points.size();
    if (!options.enabled || points.empty()) {
        stats.outputPoints = points.size();
        return points;
    }
#if RECONSTRUCTION_HAS_PCL
    using Cloud = pcl::PointCloud<pcl::PointXYZ>;
    Cloud::Ptr cloud(new Cloud);
    const auto sampled = voxelAverage(points, options.voxelSizeMM);
    cloud->reserve(sampled.size());
    for (const auto& p : sampled) cloud->push_back(pcl::PointXYZ(p.x, p.y, p.z));
    stats.removedByVoxel = points.size() - cloud->size();
    if (!validationDirectory.empty()) {
        std::vector<Point3f> voxelPoints;
        voxelPoints.reserve(cloud->size());
        for (const auto& p : cloud->points) voxelPoints.push_back({p.x, p.y, p.z});
        writeBinaryPly(validationDirectory / "voxel_points.ply", voxelPoints);
    }
    if (options.statisticalFilter && cloud->size() > static_cast<std::size_t>(std::max(3, options.numNeighbors))) {
        const std::size_t before = cloud->size();
        // pcdenoise in the reference MATLAB installation consumes squared KNN
        // distances. PCL SOR takes square roots, so implement the reference
        // statistic using PCL's exact search instead of changing its threshold.
        pcl::KdTreeFLANN<pcl::PointXYZ> search;
        search.setInputCloud(cloud);
        search.setEpsilon(0.0f);
        const int k = std::min(options.numNeighbors + 1, static_cast<int>(cloud->size()));
        std::vector<int> indices(static_cast<std::size_t>(k));
        std::vector<float> distances(static_cast<std::size_t>(k));
        std::vector<float> means(cloud->size());
        for (std::size_t i = 0; i < cloud->size(); ++i) {
            if (search.nearestKSearch((*cloud)[i], k, indices, distances) != k) {
                throw std::runtime_error("Incomplete exact KNN result during statistical filtering.");
            }
            float sum = 0.0f;
            for (int j = 1; j < k; ++j) sum += distances[static_cast<std::size_t>(j)];
            means[i] = sum / static_cast<float>(k - 1);
        }
        const float mean = static_cast<float>(std::accumulate(means.begin(), means.end(), 0.0) /
                                               static_cast<double>(means.size()));
        double squared = 0.0;
        for (float value : means) {
            const double delta = static_cast<double>(value) - mean;
            squared += delta * delta;
        }
        const float standardDeviation = static_cast<float>(std::sqrt(squared / static_cast<double>(means.size() - 1)));
        const float threshold = mean + options.stdMultiplier * standardDeviation;
        Cloud filtered;
        filtered.reserve(cloud->size());
        for (std::size_t i = 0; i < cloud->size(); ++i) {
            if (means[i] <= threshold) filtered.push_back((*cloud)[i]);
        }
        cloud.reset(new Cloud(std::move(filtered)));
        stats.removedByStatisticalFilter = before - cloud->size();
    }
    std::vector<Point3f> output;
    output.reserve(cloud->size());
    for (const auto& p : cloud->points) output.push_back({p.x, p.y, p.z});
#else
    std::vector<Point3f> output = voxelAverage(points, options.voxelSizeMM);
    stats.removedByVoxel = points.size() - output.size();
    if (!validationDirectory.empty()) writeBinaryPly(validationDirectory / "voxel_points.ply", output);
    if (options.statisticalFilter) {
        const std::size_t before = output.size();
        output = statisticalFilterFlann(output, options.numNeighbors, options.stdMultiplier);
        stats.removedByStatisticalFilter = before - output.size();
    }
#endif
    stats.outputPoints = output.size();
    return output;
}

ReconstructedGroup reconstructGroup(const fs::path& groupPath, DepthCalibrationReader& calibration,
                                    const CameraCalibration& camera, float minDepthMM = 300.0f,
                                    float maxDepthMM = 500.0f, const fs::path& validationDirectory = {},
                                    bool opticalQuality = true, const fs::path& qualityDirectory = {},
                                    const DepthOptions& depthOptions = DepthOptions{},
                                    const PointCloudOptions& pointOptions = PointCloudOptions{}) {
    if (t16Reconstruction) {
        auto native = t16Reconstruction->reconstruct(groupPath, t16CancellationFile);
        ReconstructedGroup output;
        output.phase = native.phase; output.depth = native.depth;
        output.directEvidence = native.evidence;
        output.phaseValid = cv::Mat::zeros(output.phase.size(), CV_8U);
        output.depthValid = cv::Mat::zeros(output.depth.size(), CV_8U);
        for (int row=0;row<output.depth.rows;++row) for(int col=0;col<output.depth.cols;++col) {
            if(std::isfinite(output.phase.at<float>(row,col))) output.phaseValid.at<std::uint8_t>(row,col)=255;
            const float z=output.depth.at<float>(row,col);
            if(std::isfinite(z) && z>=minDepthMM && z<=maxDepthMM) output.depthValid.at<std::uint8_t>(row,col)=255;
            else { output.depth.at<float>(row,col)=std::numeric_limits<float>::quiet_NaN(); output.directEvidence.at<std::uint8_t>(row,col)=0; }
        }
        for(int i=0;i<native.points.rows;++i) {
            const float* p=native.points.ptr<float>(i);
            if(p[2]>=minDepthMM && p[2]<=maxDepthMM) output.points.push_back({p[0],p[1],p[2]});
        }
        output.depthStats.inputPixels=output.depthStats.outputPixels=output.points.size();
        if(!validationDirectory.empty()) {
            writeFloatMatrix(validationDirectory/"phase_f32.bin",output.phase);
            writeFloatMatrix(validationDirectory/"depth_f32.bin",output.depth);
            writeBinaryPly(validationDirectory/"raw_points.ply",output.points);
            cv::imwrite((validationDirectory/"direct_evidence.png").string(),output.directEvidence);
        }
        output.points=postprocessPointCloud(output.points,pointOptions,output.pointStats,validationDirectory);
        if(output.points.empty()) throw std::runtime_error("No T16 points remain after the configured limits/filter.");
        return output;
    }
    const auto reconstructionStarted = ReconstructionClock::now();
    ReconstructedGroup result;
    result.phase = decodeGroupPhase(groupPath, calibration.height(), calibration.width(),
        8.0f, 20.0f, 0.05f, true, 0.05f, true, 245, opticalQuality, qualityDirectory);
    const double phaseSeconds = elapsedSeconds(reconstructionStarted);
    const auto depthStarted = ReconstructionClock::now();
    result.phaseValid = cv::Mat(result.phase.size(), CV_8U, cv::Scalar(0));
    for (int row = 0; row < result.phase.rows; ++row) {
        const auto* phase = result.phase.ptr<float>(row);
        auto* valid = result.phaseValid.ptr<std::uint8_t>(row);
        for (int col = 0; col < result.phase.cols; ++col) valid[col] = std::isfinite(phase[col]) ? 255 : 0;
    }
    result.depth = cv::Mat(result.phase.size(), CV_32F,
                           cv::Scalar(std::numeric_limits<float>::quiet_NaN()));
    result.depthValid = cv::Mat(result.phase.size(), CV_8U, cv::Scalar(0));

    constexpr int calibrationColumnBlock = 16;
    const int height = calibration.height();
    const auto* cached = reconstructionCache ? &calibration.cachedColumns() : nullptr;
    for (int columnStart = 0; columnStart < calibration.width(); columnStart += calibrationColumnBlock) {
        const int columns = std::min(calibrationColumnBlock, calibration.width() - columnStart);
        const auto streamed = cached ? DepthCalibrationReader::Block{} : calibration.readColumns(columnStart, columns);
        const auto& block = cached ? *cached : streamed;
        for (int columnOffset = 0; columnOffset < columns; ++columnOffset) {
            const int col = columnStart + columnOffset;
            for (int row = 0; row < height; ++row) {
                const int calibrationColumn = cached ? col : columnOffset;
                const std::size_t index = block.pixelIndex(calibrationColumn, row, height);
                if (block.validMask[index] == 0 || result.phaseValid.at<std::uint8_t>(row, col) == 0) continue;
                const float phase = result.phase.at<float>(row, col);
                const float center = block.phaseCenter[index];
                float scale = block.phaseScale[index];
                if (!std::isfinite(scale) || std::abs(scale) < std::numeric_limits<float>::epsilon()) scale = 1.0f;
                const float normalized = (phase - center) / scale;
                const float depth = (block.coefficient(0, calibrationColumn, row, height) * normalized +
                                     block.coefficient(1, calibrationColumn, row, height)) * normalized +
                                     block.coefficient(2, calibrationColumn, row, height);
                if (std::isfinite(depth) && depth >= minDepthMM && depth <= maxDepthMM) {
                    result.depth.at<float>(row, col) = depth;
                    result.depthValid.at<std::uint8_t>(row, col) = 255;
                }
            }
        }
        if (columnStart + columns == calibration.width() || (columnStart / calibrationColumnBlock) % 32 == 0) {
            std::cout << "  calibration columns: " << columnStart + columns << '/' << calibration.width() << "\n";
        }
    }
    const double depthSeconds = elapsedSeconds(depthStarted);
    const auto filterStarted = ReconstructionClock::now();
    result.depthStats = postprocessDepth(result.depth, result.depthValid, depthOptions);
    const double filterSeconds = elapsedSeconds(filterStarted);
    std::cout << "  depth filter: boundary=" << result.depthStats.removedByErosion
              << ", unsupported=" << result.depthStats.removedBySupport
              << ", outliers=" << result.depthStats.removedByOutlier
              << ", remaining=" << result.depthStats.outputPixels << "\n";

    result.points.reserve(result.depthStats.outputPixels);
    const auto projectionStarted = ReconstructionClock::now();
    if (reconstructionCache) calibration.prepareRays(camera);
    for (int row = 0; row < result.depth.rows; ++row) {
        const auto* valid = result.depthValid.ptr<std::uint8_t>(row);
        const auto* depth = result.depth.ptr<float>(row);
        for (int col = 0; col < result.depth.cols; ++col) {
            if (valid[col] == 0 || !std::isfinite(depth[col])) continue;
            const auto ray = reconstructionCache ? calibration.cachedRay(row, col, camera) :
                normalizedRay(row + 1, col + 1, camera);
            result.points.push_back({depth[col] * ray[0], depth[col] * ray[1], depth[col]});
        }
    }
    const double projectionSeconds = elapsedSeconds(projectionStarted);
    const auto validationStarted = ReconstructionClock::now();
    if (!validationDirectory.empty()) {
        writeFloatMatrix(validationDirectory / "phase_f32.bin", result.phase);
        writeFloatMatrix(validationDirectory / "depth_f32.bin", result.depth);
        writeBinaryPly(validationDirectory / "raw_points.ply", result.points);
    }
    const double validationSeconds = elapsedSeconds(validationStarted);
    const auto pointFilterStarted = ReconstructionClock::now();
    result.points = postprocessPointCloud(result.points, pointOptions, result.pointStats, validationDirectory);
    const double pointFilterSeconds = elapsedSeconds(pointFilterStarted);
    if (result.points.empty()) throw std::runtime_error("No points remain after point-cloud filtering.");
    std::cout << "  local points: " << result.points.size()
              << " (voxel removed " << result.pointStats.removedByVoxel
              << ", statistical removed " << result.pointStats.removedByStatisticalFilter << ")\n";
    const double totalSeconds = elapsedSeconds(reconstructionStarted);
    std::cout << "[Timing] " << groupPath.filename().string() << ": backend=" << phaseTiming.backend
              << ", image_read=" << phaseTiming.readSeconds << ", phase_other=" << phaseSeconds - phaseTiming.readSeconds
              << ", calibration_depth=" << depthSeconds << ", depth_filter=" << filterSeconds
              << ", projection=" << projectionSeconds << ", point_filter=" << pointFilterSeconds
              << ", total=" << totalSeconds << " s\n";
    if (!reconstructionTimingDirectory.empty()) {
        fs::create_directories(reconstructionTimingDirectory);
        const auto file = reconstructionTimingDirectory / "reconstruction_timings.csv";
        const bool header = !fs::exists(file) || fs::file_size(file) == 0;
        std::ofstream timing(file, std::ios::app);
        if (header) timing << "group,backend,cache,image_read_seconds,phase_other_seconds,cuda_kernel_seconds,calibration_depth_seconds,depth_filter_seconds,projection_seconds,validation_export_seconds,point_filter_seconds,total_seconds\n";
        // CSV quote the group name; user-selected folders may contain commas/quotes.
        std::string name = groupPath.filename().string(), quoted;
        for (char c : name) { if (c == '"') quoted += '"'; quoted += c; }
        timing << std::setprecision(12) << '"' << quoted << "\"," << phaseTiming.backend << ',' << reconstructionCache
               << ',' << phaseTiming.readSeconds << ',' << phaseSeconds - phaseTiming.readSeconds << ',' << phaseTiming.kernelSeconds
               << ',' << depthSeconds << ',' << filterSeconds << ',' << projectionSeconds << ',' << validationSeconds
               << ',' << pointFilterSeconds << ',' << totalSeconds << '\n';
        if (!timing) throw std::runtime_error("Failed writing reconstruction timings");
    }
    return result;
}

void writeBinaryPly(const fs::path& fileName, const std::vector<Point3f>& points) {
    fs::create_directories(fileName.parent_path());
    std::ofstream output(fileName, std::ios::binary);
    if (!output) throw std::runtime_error("Could not create PLY file: " + fileName.string());
    output << "ply\nformat binary_little_endian 1.0\nelement vertex " << points.size()
           << "\nproperty float x\nproperty float y\nproperty float z\nend_header\n";
    for (const auto& point : points) {
        const float values[3] = {point.x, point.y, point.z};
        output.write(reinterpret_cast<const char*>(values), sizeof(values));
    }
    if (!output) throw std::runtime_error("Failed while writing PLY file: " + fileName.string());
}

void writeScaled16(const fs::path& fileName, const cv::Mat& data, const cv::Mat& valid, float scale) {
    cv::Mat encoded(data.size(), CV_16U, cv::Scalar(0));
    for (int row = 0; row < data.rows; ++row) {
        const auto* values = data.ptr<float>(row);
        const auto* mask = valid.ptr<std::uint8_t>(row);
        auto* output = encoded.ptr<std::uint16_t>(row);
        for (int col = 0; col < data.cols; ++col) {
            if (mask[col] == 0 || !std::isfinite(values[col])) continue;
            const long rounded = std::lround(static_cast<double>(values[col]) * scale) + 1;
            output[col] = static_cast<std::uint16_t>(std::clamp<long>(rounded, 1, 65535));
        }
    }
    fs::create_directories(fileName.parent_path());
    if (!cv::imwrite(fileName.string(), encoded)) throw std::runtime_error("Could not write PNG: " + fileName.string());
}

void saveGroupMaps(const fs::path& outputRoot, const std::string& groupName,
                   const ReconstructedGroup& group) {
    const fs::path directory = outputRoot / "group_maps" / groupName;
    fs::create_directories(directory);
    writeScaled16(directory / "absolute_phase_raw16.png", group.phase, group.phaseValid, 100.0f);
    writeScaled16(directory / "depth_raw16.png", group.depth, group.depthValid, 100.0f);
    if(reconstructionFrames==16) {
        writeFloatMatrix(directory/"continuous_depth_f32.bin",group.depth);
        if(!cv::imwrite((directory/"direct_evidence.png").string(),group.directEvidence))
            throw std::runtime_error("Cannot save T16 direct evidence.");
    }
    if (!cv::imwrite((directory / "valid_mask.png").string(), group.depthValid)) {
        throw std::runtime_error("Could not save valid mask for " + groupName);
    }
}

void saveGroupImages(const fs::path& outputRoot, const std::string& groupName,
                     const fs::path& inputDirectory) {
    const fs::path outputDirectory = outputRoot / "group_images" / groupName;
    fs::create_directories(outputDirectory);
    for (const auto& name : capture_completion::patternNames(reconstructionFrames)) {
        const fs::path source = inputDirectory / name;
        if (!fs::is_regular_file(source)) {
            throw std::runtime_error("Missing source image for " + groupName + ": " + source.string());
        }
        fs::copy_file(source, outputDirectory / name, fs::copy_options::overwrite_existing);
    }
}

struct ProgramOptions {
    int patternFrames = 18;
    bool t16Visibility = false;
    fs::path projectDirectory;
    fs::path inputRoot;
    fs::path calibrationFile;
    fs::path cameraFile;
    fs::path outputDirectory;
    std::optional<std::string> oneGroup;
    bool inspectCalibration = false;
    bool phaseAOnly = false;
    bool phaseBackendSelfTest = false;
    std::string reconstructionBackend = "auto";
    bool reconstructionCache = true;
    bool singleFrame = false;
    bool pipeline = false;
    bool pipelineFullScan = false;
    bool pipelineSelfTest = false;
    bool pipelineExisting = false;
    int pipelinePollMs = 500;
    int pipelineTimeoutSec = 3600;
    fs::path captureStatusFile; // Optional producer exit status for a managed online run.
    fs::path cancellationFile; // Cooperative stop marker for GUI/online sessions.
    bool saveGroupMaps = kSaveDepthMaps;
    bool saveGroupPointClouds = kSavePostprocessedPointClouds;
    bool saveCoarsePointClouds = false;
    bool saveGroupImages = kSaveOriginalImages;
    bool saveRegistrationDiagnostics = true;
    bool saveValidationData = false;
    bool registerPair = false;
    bool registrationSelfTest = false;
    fs::path sourceCloud;
    fs::path targetCloud;
    double nominalStepDeg = 18.0;
    bool fullScan = false;
    bool scanSelfTest = false;
    fs::path localCloudDirectory;
    fs::path reportInputDirectory;
    std::string reportInputMode;
    int expectedGroups = 20;
    std::string registrationMode; // Empty: hybrid scan, legacy pair regression.
    std::optional<Eigen::Vector3d> rotationAxis;
    bool exhaustiveReferences = true;
    int candidateThreads = 2;
    double icpVoxelMM = 1.0;
    double minRegistrationOverlap = 0.65;
    double maxRegistrationRMSE = 0.50;
    bool opticalQuality = true;
    bool multiviewFilter = true;
    bool strictMultiviewFilter = false;
    bool trustedMultiviewFilter = false;
    bool finalStatisticalFilter = false;
    double finalFusionVoxelMM = 0.2;
    double singleDepthMinMM = 200.0;
    double singleDepthMaxMM = 500.0;
    double multiviewDepthMinMM = 300.0;
    double multiviewDepthMaxMM = 500.0;
    double postprocessVoxelMM = 0.2;
    bool statisticalFilter = true;
    int statisticalNeighbors = 24;
    double statisticalStdMultiplier = 1.5;
    bool inputSpecified = false;
    fs::path mapsDirectory;
    int multiviewGroup = 0;
    double multiviewToleranceMM = 1.0;
    fs::path scanReport;
    bool multiviewOnly = false;
};

PointCloudOptions configuredPointCloudOptions(const ProgramOptions& options) {
    PointCloudOptions pointOptions;
    pointOptions.voxelSizeMM = options.postprocessVoxelMM;
    pointOptions.statisticalFilter = options.statisticalFilter;
    pointOptions.numNeighbors = options.statisticalNeighbors;
    pointOptions.stdMultiplier = static_cast<float>(options.statisticalStdMultiplier);
    return pointOptions;
}

ProgramOptions defaultOptions() {
    ProgramOptions options;
    options.projectDirectory = fs::absolute(fs::path(__FILE__)).parent_path();
    const fs::path applicationsDirectory = options.projectDirectory.parent_path();
    options.inputRoot = applicationsDirectory / "image_saved" / "rotary_scan";
    options.calibrationFile = applicationsDirectory / "reconstruction_matlab" / "depth_results" / "depth_calibration.mat";
    options.cameraFile = options.projectDirectory / "camera_calibration.yml";
    options.outputDirectory = options.projectDirectory / "results" / "latest_scan";
    return options;
}

struct CapturePoseMetadata {
    int panPosition = 0;
    double tiltNominalDeg = 0.0;
};

std::map<int, CapturePoseMetadata> loadCaptureSchedule(const fs::path& inputRoot) {
    std::map<int, CapturePoseMetadata> result;
    const fs::path file = inputRoot / "capture_schedule.csv";
    std::ifstream input(file);
    if (!input) return result; // Legacy rotary_scan inputs have no schedule.
    std::string line;
    bool header = true;
    while (std::getline(input, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) continue;
        if (header) { header = false; continue; }
        std::vector<std::string> fields;
        std::stringstream row(line);
        std::string field;
        while (std::getline(row, field, ',')) fields.push_back(field);
        // group,position,tilt_nominal_deg are the first three columns.  The
        // return rows use a non-numeric group name and are intentionally
        // ignored.
        if (fields.size() < 3) continue;
        try {
            std::size_t used = 0;
            const int group = std::stoi(fields[0], &used);
            if (used != fields[0].size() || group <= 0) continue;
            const int pan = std::stoi(fields[1], &used);
            if (used != fields[1].size()) continue;
            const double tilt = std::stod(fields[2], &used);
            if (used != fields[2].size() || !std::isfinite(tilt)) continue;
            result[group] = {pan, tilt};
        } catch (const std::exception&) {
            continue;
        }
    }
    return result;
}

double capturePanStepDeg(const std::map<int, CapturePoseMetadata>& schedule) {
    int positionCount = 0;
    for (const auto& entry : schedule)
        positionCount = std::max(positionCount, entry.second.panPosition + 1);
    return positionCount > 1 ? 360.0 / static_cast<double>(positionCount) : 60.0;
}

void applyCapturePoseMetadata(recon::ScanGroup& group, const CapturePoseMetadata& metadata,
                              double panStepDeg) {
    group.poseValid = true;
    group.panPosition = metadata.panPosition;
    group.tiltNominalDeg = metadata.tiltNominalDeg;
    // The rotary stage is the calibrated Y-axis motion.  The arm tilt is a
    // separate X-axis motion around the horizontal camera axis.  These are
    // nominal poses used only to seed free ICP; the fitted translation and
    // rotation remain entirely data-driven.
    const Eigen::Matrix3d pan = recon::axisAngleMatrix(Eigen::Vector3d::UnitY(),
                                                        -panStepDeg * metadata.panPosition);
    const Eigen::Matrix3d tilt = recon::axisAngleMatrix(Eigen::Vector3d::UnitX(),
                                                          metadata.tiltNominalDeg - 90.0);
    group.nominalPoseR = pan * tilt;
}

void printUsage() {
    std::cout << "Native T16: --pattern-set t16-gc5 --calibration measured.mat --camera native_runtime.yml\n"
                 "  --t16-visibility adds separate supported/unknown/conflicting clouds; ordinary merged remains the default.\n";
    std::cout << "Reconstruction acceleration: --reconstruction-backend auto|cpu|cuda (default auto)\n"
                 "  --no-reconstruction-cache disables calibration/ray reuse for regression comparison\n"
                 "  --phase-backend-self-test --output DIR compares CPU/CUDA phase and optical gates\n";
    std::cout << "ICP_reconstruction [--inspect-calibration] [--phase-a-only] [--group group_001]"
                 " [--input DIR] [--calibration FILE] [--camera YAML] [--output DIR]"
                 " [--save-validation-data]\n";
    std::cout << "Single MATLAB-style frame: --single-frame --group group_001 [--input DIR] --output DIR\n";
    std::cout << "Online producer/consumer: --pipeline [--single-frame] [--expected-groups N]"
                 " [--poll-ms MS] [--timeout-sec SEC] [--pipeline-full-scan]\n";
    std::cout << "  Cooperative cancellation: [--cancel-file FILE] (checked between groups and registration events)\n";
    std::cout << "  Live groups require capture.ready; --pipeline-existing replays immutable captured images.\n"
                 "  Queue/completion tests: --pipeline-self-test --output DIR\n";
    std::cout << "Pair registration: --register-pair --source-cloud PLY --target-cloud PLY"
                 " [--nominal-step DEG] --output DIR\n"
                 "Self-tests: --registration-self-test\n";
    std::cout << "Full scan: --full-scan [--local-cloud-dir DIR] [--expected-groups N] --output DIR\n"
                 "Maps: --maps-dir DIR (saved group_maps root for local-cloud runs)\n"
                 "Visibility trial: --multiview-only --scan-report JSON --multiview-group ID --strict-multiview\n"
                 "                  [--multiview-tolerance MM] [--maps-dir DIR] --output DIR\n"
                 "Trusted-view trial: replace --strict-multiview with --trusted-multiview;\n"
                 "                    requires saved quality maps and original white/black images.\n"
                 "Final fusion trial: --final-statistical-filter [--final-fusion-voxel-mm MM]\n"
                 "Registration: --registration-mode hybrid|legacy-axis|axis-plane|free [--rotation-axis X,Y,Z]\n"
                 "Per-group exports: [--save-group-images|--no-save-group-images] [--save-group-maps|--no-save-group-maps]\n"
                 "                 [--save-group-pointclouds|--no-save-group-pointclouds] [--no-registration-diagnostics]\n"
                 "                 [--save-coarse-pointclouds|--no-save-coarse-pointclouds] (full scan: initial pose, before ICP)\n"
                 "Speed: --reference-policy nearest-accepted|exhaustive [--candidate-threads 1..8]\n"
                 "ICP density: --icp-voxel-mm MM (default 1.0; try 0.5 for finer alignment)\n"
                 "Registration quality: --min-overlap FRACTION (default 0.65; symmetric bidirectional overlap)\n"
                 "                   --max-rmse MM (default 0.50; independent bidirectional RMSE)\n"
                 "Reconstruction: --single-depth-min-mm MM --single-depth-max-mm MM\n"
                 "               --multiview-depth-min-mm MM --multiview-depth-max-mm MM\n"
                 "               --postprocess-voxel-mm MM --statistical-neighbors 1..256\n"
                 "               --statistical-std-multiplier 0.1..10 [--no-statistical-filter]\n"
                 "Quality: --legacy-phase-quality --no-multiview-filter --strict-multiview (comparison switches)\n"
                 "Recovery tests: --scan-self-test --output DIR\n";
}

ProgramOptions parseArguments(int argc, char** argv) {
    ProgramOptions options = defaultOptions();
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        auto nextValue = [&](const char* name) -> std::string {
            if (i + 1 >= argc) throw std::runtime_error(std::string("Missing value for ") + name);
            return argv[++i];
        };
        if (arg == "--help" || arg == "-h") {
            printUsage();
            std::exit(0);
        } else if (arg == "--pattern-set") {
            const auto value=nextValue("--pattern-set");
            if(value!="legacy18" && value!="t16-gc5") throw std::runtime_error("Invalid --pattern-set.");
            options.patternFrames=value=="t16-gc5"?16:18;
        } else if (arg == "--t16-visibility") {
            options.t16Visibility=true;
        } else if (arg == "--inspect-calibration") {
            options.inspectCalibration = true;
        } else if (arg == "--phase-a-only") {
            options.phaseAOnly = true;
        } else if (arg == "--phase-backend-self-test") {
            options.phaseBackendSelfTest = true;
        } else if (arg == "--reconstruction-backend") {
            options.reconstructionBackend = nextValue("--reconstruction-backend");
            if (options.reconstructionBackend != "auto" && options.reconstructionBackend != "cpu" &&
                options.reconstructionBackend != "cuda")
                throw std::runtime_error("--reconstruction-backend must be auto, cpu or cuda");
        } else if (arg == "--no-reconstruction-cache") {
            options.reconstructionCache = false;
        } else if (arg == "--single-frame") {
            options.singleFrame = true;
        } else if (arg == "--pipeline") {
            options.pipeline = true;
        } else if (arg == "--pipeline-full-scan") {
            options.pipeline = true;
            options.pipelineFullScan = true;
        } else if (arg == "--pipeline-self-test") {
            options.pipelineSelfTest = true;
        } else if (arg == "--pipeline-existing") {
            options.pipelineExisting = true;
        } else if (arg == "--capture-status-file") {
            options.captureStatusFile = nextValue("--capture-status-file");
        } else if (arg == "--cancel-file") {
            options.cancellationFile = fs::path(nextValue("--cancel-file"));
        } else if (arg == "--poll-ms") {
            const auto value = nextValue("--poll-ms");
            std::size_t consumed = 0;
            options.pipelinePollMs = std::stoi(value, &consumed);
            if (consumed != value.size() || options.pipelinePollMs < 50 || options.pipelinePollMs > 60000)
                throw std::runtime_error("--poll-ms must be an integer in [50,60000].");
        } else if (arg == "--timeout-sec") {
            const auto value = nextValue("--timeout-sec");
            std::size_t consumed = 0;
            options.pipelineTimeoutSec = std::stoi(value, &consumed);
            if (consumed != value.size() || options.pipelineTimeoutSec <= 0 || options.pipelineTimeoutSec > 86400)
                throw std::runtime_error("--timeout-sec must be an integer in [1,86400].");
        } else if (arg == "--register-pair") {
            options.registerPair = true;
        } else if (arg == "--full-scan") {
            options.fullScan = true;
        } else if (arg == "--scan-self-test") {
            options.scanSelfTest = true;
        } else if (arg == "--local-cloud-dir") {
            options.localCloudDirectory = nextValue("--local-cloud-dir");
        } else if (arg == "--maps-dir") {
            options.mapsDirectory = fs::path(nextValue("--maps-dir"));
        } else if (arg == "--scan-report") {
            options.scanReport = fs::path(nextValue("--scan-report"));
        } else if (arg == "--multiview-only") {
            options.multiviewOnly = true;
        } else if (arg == "--multiview-group") {
            const auto value = nextValue("--multiview-group");
            std::size_t consumed = 0;
            options.multiviewGroup = std::stoi(value, &consumed);
            if (consumed != value.size() || options.multiviewGroup < 1 || options.multiviewGroup > 999)
                throw std::runtime_error("--multiview-group must be in [1,999].");
        } else if (arg == "--multiview-tolerance") {
            const auto value = nextValue("--multiview-tolerance");
            std::size_t consumed = 0;
            options.multiviewToleranceMM = std::stod(value, &consumed);
            if (consumed != value.size() || !std::isfinite(options.multiviewToleranceMM) || options.multiviewToleranceMM <= 0)
                throw std::runtime_error("--multiview-tolerance must be finite and positive (mm).");
        } else if (arg == "--expected-groups") {
            const auto value = nextValue("--expected-groups");
            std::size_t consumed = 0;
            options.expectedGroups = std::stoi(value, &consumed);
            if (consumed != value.size() || options.expectedGroups < 1 || options.expectedGroups > 999)
                throw std::runtime_error("--expected-groups must be an integer in [1,999].");
        } else if (arg == "--registration-self-test") {
            options.registrationSelfTest = true;
        } else if (arg == "--source-cloud") {
            options.sourceCloud = nextValue("--source-cloud");
        } else if (arg == "--target-cloud") {
            options.targetCloud = nextValue("--target-cloud");
        } else if (arg == "--nominal-step") {
            const std::string value = nextValue("--nominal-step");
            std::size_t consumed = 0;
            options.nominalStepDeg = std::stod(value, &consumed);
            if (consumed != value.size() || !std::isfinite(options.nominalStepDeg))
                throw std::runtime_error("--nominal-step must be a finite signed angle.");
        } else if (arg == "--registration-mode") {
            options.registrationMode = nextValue("--registration-mode");
            if (options.registrationMode != "hybrid" && options.registrationMode != "legacy-axis" &&
                options.registrationMode != "axis-plane" && options.registrationMode != "free")
                throw std::runtime_error("Invalid --registration-mode.");
        } else if (arg == "--legacy-phase-quality") {
            options.opticalQuality = false;
        } else if (arg == "--no-multiview-filter") {
            options.multiviewFilter = false;
        } else if (arg == "--strict-multiview") {
            options.strictMultiviewFilter = true;
        } else if (arg == "--trusted-multiview") {
            options.trustedMultiviewFilter = true;
        } else if (arg == "--final-statistical-filter") {
            options.finalStatisticalFilter = true;
        } else if (arg == "--final-fusion-voxel-mm") {
            const auto value = nextValue("--final-fusion-voxel-mm");
            std::size_t consumed = 0;
            options.finalFusionVoxelMM = std::stod(value, &consumed);
            if (consumed != value.size() || !std::isfinite(options.finalFusionVoxelMM) ||
                options.finalFusionVoxelMM <= 0.0 || options.finalFusionVoxelMM > 5.0)
                throw std::runtime_error("--final-fusion-voxel-mm must be finite and in (0,5].");
        } else if (arg == "--single-depth-min-mm") {
            const auto value = nextValue("--single-depth-min-mm");
            std::size_t consumed = 0;
            options.singleDepthMinMM = std::stod(value, &consumed);
            if (consumed != value.size() || !std::isfinite(options.singleDepthMinMM) ||
                options.singleDepthMinMM < 1.0 || options.singleDepthMinMM > 2000.0)
                throw std::runtime_error("--single-depth-min-mm must be finite and in [1,2000].");
        } else if (arg == "--single-depth-max-mm") {
            const auto value = nextValue("--single-depth-max-mm");
            std::size_t consumed = 0;
            options.singleDepthMaxMM = std::stod(value, &consumed);
            if (consumed != value.size() || !std::isfinite(options.singleDepthMaxMM) ||
                options.singleDepthMaxMM < 1.0 || options.singleDepthMaxMM > 2000.0)
                throw std::runtime_error("--single-depth-max-mm must be finite and in [1,2000].");
        } else if (arg == "--multiview-depth-min-mm") {
            const auto value = nextValue("--multiview-depth-min-mm");
            std::size_t consumed = 0;
            options.multiviewDepthMinMM = std::stod(value, &consumed);
            if (consumed != value.size() || !std::isfinite(options.multiviewDepthMinMM) ||
                options.multiviewDepthMinMM < 1.0 || options.multiviewDepthMinMM > 2000.0)
                throw std::runtime_error("--multiview-depth-min-mm must be finite and in [1,2000].");
        } else if (arg == "--multiview-depth-max-mm") {
            const auto value = nextValue("--multiview-depth-max-mm");
            std::size_t consumed = 0;
            options.multiviewDepthMaxMM = std::stod(value, &consumed);
            if (consumed != value.size() || !std::isfinite(options.multiviewDepthMaxMM) ||
                options.multiviewDepthMaxMM < 1.0 || options.multiviewDepthMaxMM > 2000.0)
                throw std::runtime_error("--multiview-depth-max-mm must be finite and in [1,2000].");
        } else if (arg == "--postprocess-voxel-mm") {
            const auto value = nextValue("--postprocess-voxel-mm");
            std::size_t consumed = 0;
            options.postprocessVoxelMM = std::stod(value, &consumed);
            if (consumed != value.size() || !std::isfinite(options.postprocessVoxelMM) ||
                options.postprocessVoxelMM < 0.0 || options.postprocessVoxelMM > 10.0)
                throw std::runtime_error("--postprocess-voxel-mm must be finite and in [0,10].");
        } else if (arg == "--statistical-neighbors") {
            const auto value = nextValue("--statistical-neighbors");
            std::size_t consumed = 0;
            options.statisticalNeighbors = std::stoi(value, &consumed);
            if (consumed != value.size() || options.statisticalNeighbors < 1 || options.statisticalNeighbors > 256)
                throw std::runtime_error("--statistical-neighbors must be an integer in [1,256].");
        } else if (arg == "--statistical-std-multiplier") {
            const auto value = nextValue("--statistical-std-multiplier");
            std::size_t consumed = 0;
            options.statisticalStdMultiplier = std::stod(value, &consumed);
            if (consumed != value.size() || !std::isfinite(options.statisticalStdMultiplier) ||
                options.statisticalStdMultiplier < 0.1 || options.statisticalStdMultiplier > 10.0)
                throw std::runtime_error("--statistical-std-multiplier must be finite and in [0.1,10].");
        } else if (arg == "--no-statistical-filter") {
            options.statisticalFilter = false;
        } else if (arg == "--reference-policy") {
            const auto value = nextValue("--reference-policy");
            if (value != "nearest-accepted" && value != "exhaustive")
                throw std::runtime_error("Invalid --reference-policy.");
            options.exhaustiveReferences = value == "exhaustive";
        } else if (arg == "--candidate-threads") {
            const auto value = nextValue("--candidate-threads");
            std::size_t consumed = 0;
            options.candidateThreads = std::stoi(value, &consumed);
            if (consumed != value.size() || options.candidateThreads<1 || options.candidateThreads>8)
                throw std::runtime_error("--candidate-threads must be in [1,8].");
        } else if (arg == "--icp-voxel-mm") {
            const auto value = nextValue("--icp-voxel-mm");
            std::size_t consumed = 0;
            options.icpVoxelMM = std::stod(value, &consumed);
            if (consumed != value.size() || !std::isfinite(options.icpVoxelMM) ||
                options.icpVoxelMM <= 0.0 || options.icpVoxelMM > 10.0)
                throw std::runtime_error("--icp-voxel-mm must be finite and in (0,10].");
        } else if (arg == "--min-overlap") {
            const auto value = nextValue("--min-overlap");
            std::size_t consumed = 0;
            options.minRegistrationOverlap = std::stod(value, &consumed);
            if (consumed != value.size() || !std::isfinite(options.minRegistrationOverlap) ||
                options.minRegistrationOverlap < 0.30 || options.minRegistrationOverlap >= 1.0)
                throw std::runtime_error("--min-overlap must be finite and in [0.30,1.0).");
        } else if (arg == "--max-rmse") {
            const auto value = nextValue("--max-rmse");
            std::size_t consumed = 0;
            options.maxRegistrationRMSE = std::stod(value, &consumed);
            if (consumed != value.size() || !std::isfinite(options.maxRegistrationRMSE) ||
                options.maxRegistrationRMSE <= 0.0 || options.maxRegistrationRMSE > 100.0)
                throw std::runtime_error("--max-rmse must be finite and in (0,100] mm.");
        } else if (arg == "--rotation-axis") {
            std::string value = nextValue("--rotation-axis");
            std::replace(value.begin(), value.end(), ',', ' ');
            std::istringstream input(value);
            Eigen::Vector3d axis;
            std::string extra;
            if (!(input >> axis.x() >> axis.y() >> axis.z()) || (input >> extra) ||
                !axis.allFinite() || axis.norm()<1e-10)
                throw std::runtime_error("--rotation-axis expects three finite nonzero components X,Y,Z.");
            options.rotationAxis = axis.normalized();
        } else if (arg == "--group") {
            options.oneGroup = nextValue("--group");
        } else if (arg == "--input") {
            options.inputRoot = fs::path(nextValue("--input"));
            options.inputSpecified = true;
        } else if (arg == "--calibration") {
            options.calibrationFile = fs::path(nextValue("--calibration"));
        } else if (arg == "--camera") {
            options.cameraFile = fs::path(nextValue("--camera"));
        } else if (arg == "--output") {
            options.outputDirectory = fs::path(nextValue("--output"));
        } else if (arg == "--save-validation-data") {
            options.saveValidationData = true;
        } else if (arg == "--save-group-images") {
            options.saveGroupImages = true;
        } else if (arg == "--no-save-group-images") {
            options.saveGroupImages = false;
        } else if (arg == "--save-group-maps") {
            options.saveGroupMaps = true;
        } else if (arg == "--no-save-group-maps") {
            options.saveGroupMaps = false;
        } else if (arg == "--save-group-pointclouds") {
            options.saveGroupPointClouds = true;
        } else if (arg == "--no-save-group-pointclouds") {
            options.saveGroupPointClouds = false;
        } else if (arg == "--save-coarse-pointclouds") {
            options.saveCoarsePointClouds = true;
        } else if (arg == "--no-save-coarse-pointclouds") {
            options.saveCoarsePointClouds = false;
        } else if (arg == "--no-registration-diagnostics") {
            options.saveRegistrationDiagnostics = false;
        } else {
            throw std::runtime_error("Unknown argument: " + arg);
        }
    }
    if (options.singleDepthMinMM >= options.singleDepthMaxMM ||
        options.multiviewDepthMinMM >= options.multiviewDepthMaxMM)
        throw std::runtime_error("Depth minimum must be lower than the corresponding maximum.");    if (options.multiviewGroup && !options.multiviewOnly)
        throw std::runtime_error("--multiview-group is for --multiview-only; full scans filter all Registered groups.");
    if ((options.strictMultiviewFilter || options.trustedMultiviewFilter) && !options.multiviewFilter)
        throw std::runtime_error("Multiview voting mode conflicts with --no-multiview-filter.");
    if (options.strictMultiviewFilter && options.trustedMultiviewFilter)
        throw std::runtime_error("Select either --strict-multiview or --trusted-multiview.");
    if (options.pipelineExisting && !options.pipeline)
        throw std::runtime_error("--pipeline-existing requires --pipeline (immutable, already captured data only).");
    if (!options.captureStatusFile.empty() && !options.pipeline)
        throw std::runtime_error("--capture-status-file requires --pipeline.");
    if (options.pipeline && (options.fullScan || options.phaseAOnly || options.registerPair ||
        options.inspectCalibration || options.multiviewOnly || options.scanSelfTest || options.registrationSelfTest))
        throw std::runtime_error("--pipeline cannot be combined with another execution mode.");
    if (options.pipelineFullScan && (options.singleFrame || options.oneGroup || !options.localCloudDirectory.empty()))
        throw std::runtime_error("--pipeline-full-scan requires all groups and rotary reconstruction settings.");
    if (options.saveCoarsePointClouds && !options.fullScan && !options.pipelineFullScan)
        throw std::runtime_error("--save-coarse-pointclouds requires --full-scan or --pipeline-full-scan.");
    if(options.t16Visibility && (options.patternFrames!=16 || (!options.fullScan && !options.pipelineFullScan)))
        throw std::runtime_error("--t16-visibility requires a T16 full scan.");
    if(options.patternFrames==16) {
        if(!options.opticalQuality || options.strictMultiviewFilter || options.trustedMultiviewFilter || options.multiviewOnly)
            throw std::runtime_error("T16 uses its calibrated optical gates and optional --t16-visibility; legacy T40 quality/voting switches cannot be mixed.");
        options.multiviewFilter=false;
    }
    return options;
}

std::string jsonString(const std::string& text) {
    std::ostringstream encoded;
    encoded << '"';
    for (const unsigned char ch : text) {
        switch (ch) {
        case '"': encoded << "\\\""; break;
        case '\\': encoded << "\\\\"; break;
        case '\n': encoded << "\\n"; break;
        case '\r': encoded << "\\r"; break;
        case '\t': encoded << "\\t"; break;
        default:
            if (ch < 0x20) encoded << "\\u" << std::hex << std::setw(4)
                << std::setfill('0') << static_cast<unsigned int>(ch) << std::dec;
            else encoded << static_cast<char>(ch);
        }
    }
    encoded << '"';
    return encoded.str();
}

std::string pipelineCsvQuote(const std::string& value) {
    std::string result = "\"";
    for (const char ch : value) { result += ch; if (ch == '"') result += '"'; }
    return result + '"';
}

#if RECONSTRUCTION_HAS_PCL
recon::RegistrationMode selectedMode(const ProgramOptions& options, bool scan) {
    if (options.registrationMode.empty()) return scan ? recon::RegistrationMode::Hybrid : recon::RegistrationMode::LegacyAxis;
    if (options.registrationMode == "hybrid") return recon::RegistrationMode::Hybrid;
    if (options.registrationMode == "free") return recon::RegistrationMode::FreePointToPlane;
    if (options.registrationMode == "axis-plane") return recon::RegistrationMode::AxisPointToPlane;
    return recon::RegistrationMode::LegacyAxis;
}
// MATLAB pcwrite may append RGB bytes to float32 XYZ; reject other layouts.
std::vector<Point3f> readLocalPly(const fs::path& fileName) {
    std::ifstream input(fileName, std::ios::binary);
    if (!input) throw std::runtime_error("Cannot open input cloud: " + fileName.string());
    std::string line;
    std::vector<std::string> properties;
    std::size_t count = 0;
    bool binary = false, end = false, vertex = false;
    if (!std::getline(input, line) || (line != "ply" && line != "ply\r"))
        throw std::runtime_error("Input is not PLY: " + fileName.string());
    while (std::getline(input, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line == "end_header") { end = true; break; }
        if (line == "format binary_little_endian 1.0") binary = true;
        if (line.rfind("element ", 0) == 0) {
            if (line.rfind("element vertex ", 0) != 0)
                throw std::runtime_error("Only XYZ vertex PLY with optional RGB is supported.");
            count = std::stoull(line.substr(15)); vertex = true;
        }
        if (line.rfind("property ", 0) == 0) properties.push_back(line);
    }
    const std::vector<std::string> expected{"property float x", "property float y", "property float z"};
    auto colored = expected;
    colored.insert(colored.end(), {"property uchar red", "property uchar green", "property uchar blue"});
    const bool hasColor = properties == colored;
    if (!end || !binary || !vertex || (properties != expected && !hasColor) || count == 0)
        throw std::runtime_error("Expected non-empty binary little-endian float XYZ PLY with optional RGB: " + fileName.string());
    const std::uint64_t stride = hasColor ? 15 : 12;
    const auto payload = input.tellg();
    input.seekg(0, std::ios::end);
    if (static_cast<std::uint64_t>(input.tellg() - payload) != static_cast<std::uint64_t>(count) * stride)
        throw std::runtime_error("PLY payload size does not match header.");
    input.seekg(payload);
    std::vector<Point3f> points(count);
    for (auto& point : points) {
        float values[3];
        input.read(reinterpret_cast<char*>(values), sizeof(values));
        if (hasColor) input.ignore(3);
        point = {values[0], values[1], values[2]};
        if (!std::isfinite(point.x) || !std::isfinite(point.y) || !std::isfinite(point.z))
            throw std::runtime_error("Input PLY contains non-finite coordinates.");
    }
    if (!input) throw std::runtime_error("Could not read PLY payload.");
    return points;
}

recon::Points registrationPoints(const std::vector<Point3f>& cloud) {
    recon::Points points(static_cast<Eigen::Index>(cloud.size()), 3);
    for (std::size_t i = 0; i < cloud.size(); ++i)
        points.row(static_cast<Eigen::Index>(i)) << cloud[i].x, cloud[i].y, cloud[i].z;
    return points;
}

std::vector<Point3f> floatPoints(const recon::Points& points) {
    std::vector<Point3f> output(static_cast<std::size_t>(points.rows()));
    for (Eigen::Index i = 0; i < points.rows(); ++i)
        output[static_cast<std::size_t>(i)] = {static_cast<float>(points(i,0)),
            static_cast<float>(points(i,1)), static_cast<float>(points(i,2))};
    return output;
}

void saveRegistrationDiagnostics(const fs::path& directory, const recon::RegistrationResult& result) {
    fs::create_directories(directory);
    std::ofstream csv(directory / "candidates.csv");
    csv << std::setprecision(17)
        << "seedDeg,rmseMM,fittedRotationDeg,axisProjectedDeg,angleErrorDeg,score,translationMM,overlap,verifiedRMSE,errorMessage,forwardOverlap,backwardOverlap,iterations,converged,rank,method,axisDeviationDeg\n";
    std::vector<std::size_t> ranked(result.candidates.size());
    std::iota(ranked.begin(), ranked.end(), 0);
    std::stable_sort(ranked.begin(), ranked.end(), [&](std::size_t a, std::size_t b) {
        return result.candidates[a].score < result.candidates[b].score;
    });
    std::vector<std::size_t> ranks(ranked.size());
    for (std::size_t i = 0; i < ranked.size(); ++i) ranks[ranked[i]] = i + 1;
    for (std::size_t i = 0; i < result.candidates.size(); ++i) {
        const auto& c = result.candidates[i];
        std::string escaped;
        for (const char ch : c.errorMessage) { escaped += ch; if (ch == '"') escaped += '"'; }
        csv << c.seedDeg << ',' << c.rmseMM << ',' << c.fittedRotationDeg << ',' << c.axisProjectedDeg
            << ',' << c.angleErrorDeg << ',' << c.score << ',' << c.translationMM << ',' << c.validation.overlap
            << ',' << c.validation.rmse << ",\"" << escaped << "\"," << c.validation.forwardOverlap
            << ',' << c.validation.backwardOverlap << ',' << c.iterations << ',' << c.converged << ',' << ranks[i]
            << ',' << c.method << ',' << c.axisDeviationDeg << '\n';
    }
    if (!csv) throw std::runtime_error("Failed writing candidate diagnostics.");
    // JSON has no Inf/NaN: rejected numerical results are explicitly null.
    std::ofstream report(directory / "registration_result.json");
    report << std::setprecision(17);
    const auto number = [&](double v) { if (std::isfinite(v)) report << v; else report << "null"; };
    report << "{\n\"accepted\":" << (result.accepted ? "true" : "false")
        << ",\n\"method\":" << jsonString(result.method)
        << ",\n\"usedFallback\":" << (result.usedFallback ? "true" : "false")
        << ",\n\"fallbackReason\":" << jsonString(result.fallbackReason)
        << ",\n\"coordinateUnits\":\"mm\",\n\"convention\":\"target = source * Rrow + trow\",\n\"selectedSeedDeg\":";
    number(result.selectedStepDeg); report << ",\n\"fittedAngleDeg\":"; number(result.fittedAngleDeg);
    report << ",\n\"verifiedRMSE\":"; number(result.verifiedRMSE);
    report << ",\n\"forwardOverlap\":"; number(result.validation.forwardOverlap);
    report << ",\n\"backwardOverlap\":"; number(result.validation.backwardOverlap);
    report << ",\n\"failureReason\":" << jsonString(result.failureReason);
    const auto matrix = [&](const char* name, const auto& m) {
        report << ",\n\"" << name << "\":[";
        for (Eigen::Index r = 0; r < m.rows(); ++r) {
            if (r) report << ',';
            report << '[';
            for (Eigen::Index c = 0; c < m.cols(); ++c) { if (c) report << ','; number(m(r,c)); }
            report << ']';
        }
        report << ']';
    };
    // Failed results retain diagnostics but deliberately expose no usable pose.
    if (result.accepted) {
        matrix("Rrow", result.transform.R); matrix("trow", result.transform.t);
        matrix("columnHomogeneous", recon::columnHomogeneousMatrix(result.transform));
    }
    report << "\n}\n";
    if (!report) throw std::runtime_error("Failed writing registration result.");
}

struct ScanOutput {
    std::size_t fusionInputPoints = 0;
    std::size_t finalPoints = 0;
    fs::path finalPly;
    Eigen::RowVector3d minimum = Eigen::RowVector3d::Zero();
    Eigen::RowVector3d maximum = Eigen::RowVector3d::Zero();
    bool written = false;
    double elapsedSeconds = 0.0;
    double visibilitySeconds = 0.0;
    std::map<int, std::pair<fs::path, std::size_t>> fusionGroups;
};

std::string csvQuote(const std::string& value) {
    std::string result = "\"";
    for (const char ch : value) { result += ch; if (ch == '"') result += '"'; }
    return result + '"';
}

void jsonNumber(cv::FileStorage& json, const char* key, double value) {
    // OpenCV emits non-standard .Inf/.Nan tokens; omit unavailable measurements.
    // Status, acceptance and failure reasons explicitly identify such records.
    if (std::isfinite(value)) json << key << value;
}

template<class Matrix> void jsonMatrix(cv::FileStorage& json, const char* key, const Matrix& m) {
    json << key << "[";
    for (Eigen::Index r = 0; r < m.rows(); ++r) {
        json << "[";
        for (Eigen::Index c = 0; c < m.cols(); ++c) json << m(r,c);
        json << "]";
    }
    json << "]";
}

void jsonPose(cv::FileStorage& json, const char* key, const recon::RowTransform& pose) {
    json << key << "{";
    jsonMatrix(json, "Rrow", pose.R);
    jsonMatrix(json, "trow", pose.t);
    jsonMatrix(json, "columnHomogeneous", recon::columnHomogeneousMatrix(pose));
    json << "}";
}

recon::RegistrationOptions coarseExportOptions(const ProgramOptions& options) {
    recon::RegistrationOptions result;
    result.nominalStepDeg = options.nominalStepDeg;
    if (options.rotationAxis) result.axis = *options.rotationAxis;
    return result;
}

fs::path coarseCloudFile(const ProgramOptions& options, const recon::ScanGroup& group) {
    return options.outputDirectory / "group_pointclouds" / (group.name+"_coarse_aligned.ply");
}

void saveCoarseCloud(const recon::ScanGroup& group, const recon::ScanGroup& anchor,
                     const ProgramOptions& options) {
    if (!options.saveCoarsePointClouds || !group.localPoints.rows()) return;
    const auto pose = recon::initialCoarsePose(group,anchor,coarseExportOptions(options));
    const auto file = coarseCloudFile(options,group);
    writeBinaryPly(file,floatPoints(recon::transformPoints(group.localPoints,pose)));
    cv::FileStorage json("",cv::FileStorage::WRITE|cv::FileStorage::MEMORY|cv::FileStorage::FORMAT_JSON);
    json << "stage" << "initial_coarse_before_icp" << "coordinateUnits" << "mm"
         << "frame" << "Anchor local camera frame" << "anchorGroup" << anchor.name
         << "group" << group.name << "pointCount" << static_cast<double>(group.localPoints.rows())
         << "translationRule" << "anchor ICP centroid minus source ICP centroid times initial rotation";
    jsonPose(json,"localToCoarsePose",pose);
    auto metadata=file; metadata.replace_extension(".json");
    std::ofstream stream(metadata); stream << json.releaseAndGetString();
    if(!stream) throw std::runtime_error("Cannot write coarse point-cloud coordinate metadata");
}

void saveScanReports(const recon::ScanResult& scan, const ProgramOptions& options,
                     const ScanOutput& output, const fs::path& directory) {
    fs::create_directories(directory);
    std::ofstream csv(directory / "registration_summary.csv");
    csv << std::setprecision(17)
        << "group,id,status,referenceGroup,nominalStepDeg,selectedSeedDeg,fittedAngleDeg,txMM,tyMM,tzMM,forwardOverlap,backwardOverlap,overlap,verifiedRMSE,localPoints,icpPoints,recovered,attemptCount,posePanPosition,poseTiltNominalDeg,failureReason\n";
    for (const auto& g : scan.groups) {
        csv << csvQuote(g.name) << ',' << g.id << ',' << recon::statusName(g.status) << ',' << g.referenceId << ',';
        if (g.status == recon::GroupStatus::Registered) {
            double reportedNominal = g.referenceId ? options.nominalStepDeg * (g.id-g.referenceId) : 0.0;
            for (const auto attemptIndex : g.attemptIndices) {
                if (attemptIndex < scan.attempts.size() && scan.attempts[attemptIndex].selected) {
                    reportedNominal = scan.attempts[attemptIndex].options.nominalStepDeg;
                    break;
                }
            }
            csv << reportedNominal << ',';
            if (g.referenceId) csv << g.registration.selectedStepDeg << ',' << g.registration.fittedAngleDeg;
            else csv << "0,0";
            csv << ',' << g.relative.t.x() << ',' << g.relative.t.y() << ',' << g.relative.t.z() << ',';
            if (g.referenceId)
                csv << g.registration.validation.forwardOverlap << ',' << g.registration.validation.backwardOverlap
                    << ',' << g.registration.validation.overlap << ',' << g.registration.verifiedRMSE;
            else csv << "1,1,1,0";
        } else csv << ",,,,,,,,,";
        csv << ',' << g.localPoints.rows() << ',' << g.icpPoints.rows() << ',' << g.recovered << ','
            << g.attemptIndices.size() << ',' << (g.poseValid ? std::to_string(g.panPosition) : std::string{})
            << ',' << (g.poseValid ? std::to_string(g.tiltNominalDeg) : std::string{})
            << ',' << csvQuote(g.failureReason) << '\n';
    }
    if (options.saveRegistrationDiagnostics) {
        std::ofstream attempts(directory / "registration_attempts.csv");
        attempts << std::setprecision(17)
            << "attempt,source,reference,backtracking,trigger,nominalStepDeg,halfRangeDeg,priorWeight,accepted,selected,seedDeg,fittedAngleDeg,forwardOverlap,backwardOverlap,verifiedRMSE,failureReason,elapsedSeconds,poseConstraintUsed,poseResidualBeforeMM,poseResidualAfterMM,poseGeometryRMSEBeforeMM,poseGeometryRMSEAfterMM,poseOverlapBefore,poseOverlapAfter\n";
        for (std::size_t i = 0; i < scan.attempts.size(); ++i) {
            const auto& a = scan.attempts[i];
            attempts << i << ',' << a.sourceId << ',' << a.referenceId << ',' << a.backtracking << ','
                << csvQuote(a.trigger) << ',' << a.options.nominalStepDeg << ',' << a.options.halfRangeDeg << ','
                << a.options.priorWeight << ',' << a.result.accepted << ',' << a.selected << ','
                << a.result.selectedStepDeg << ',' << a.result.fittedAngleDeg << ','
                << a.result.validation.forwardOverlap << ',' << a.result.validation.backwardOverlap << ','
                << a.result.verifiedRMSE << ',' << csvQuote(a.result.failureReason) << ',' << a.elapsedSeconds << ','
                << a.poseConstraintUsed << ',' << a.poseResidualBeforeMM << ',' << a.poseResidualAfterMM << ','
                << a.poseGeometryRMSEBeforeMM << ',' << a.poseGeometryRMSEAfterMM << ','
                << a.poseOverlapBefore << ',' << a.poseOverlapAfter << '\n';
        }
        if (!attempts) throw std::runtime_error("Failed writing registration attempt diagnostics.");
    }
    if (!csv) throw std::runtime_error("Failed writing scan summary CSV report.");
    cv::FileStorage json("scan_run.json",
                         cv::FileStorage::WRITE | cv::FileStorage::FORMAT_JSON | cv::FileStorage::MEMORY);
    if (!json.isOpened()) throw std::runtime_error("Cannot create scan JSON.");
    const auto& parameters = scan.effectiveRegistration;
    const auto& q = parameters.quality;
    const bool scheduledPoses = !scan.groups.empty() && std::all_of(scan.groups.begin(), scan.groups.end(),
        [](const recon::ScanGroup& group) { return group.poseValid; });
    int scheduledPanPositionCount = 0;
    if (scheduledPoses) {
        for (const auto& group : scan.groups)
            scheduledPanPositionCount = std::max(scheduledPanPositionCount, group.panPosition + 1);
        // Live snapshots may contain only the first pan position. Report the
        // full capture plan's step rather than inferring it from that prefix.
        for (const auto& item : loadCaptureSchedule(options.inputRoot))
            scheduledPanPositionCount = std::max(scheduledPanPositionCount, item.second.panPosition + 1);
    }
    const double reportNominalStep = scheduledPoses && scheduledPanPositionCount > 1 ?
        360.0 / static_cast<double>(scheduledPanPositionCount) : options.nominalStepDeg;
    std::ostringstream scheduledPoseRule;
    if (scheduledPoses) {
        scheduledPoseRule << "capture_schedule.csv: relative pose angle from pan/tilt metadata; "
                          << scheduledPanPositionCount << " pan positions at "
                          << reportNominalStep << " degrees, arm tilt from schedule";
    } else {
        scheduledPoseRule << "legacy group-number step; default 18 degrees";
    }
    const std::string reportInputMode = !options.reportInputMode.empty() ? options.reportInputMode :
        options.scanSelfTest ? "synthetic_recovery_test" :
        options.localCloudDirectory.empty() ? "images" : "postprocessed_local_ply";
    const fs::path reportInputDirectory = !options.reportInputDirectory.empty() ? options.reportInputDirectory :
        options.localCloudDirectory.empty() ? options.inputRoot : options.localCloudDirectory;
    json << "inputMode" << reportInputMode
        << "inputDirectory" << fs::absolute(reportInputDirectory).string()
        << "calibrationFile" << fs::absolute(options.calibrationFile).string()
        << "cameraFile" << fs::absolute(options.cameraFile).string()
        << "outputDirectory" << fs::absolute(directory).string()
        << "coordinateUnits" << "mm" << "globalFrame" << "First registered group's local camera frame"
        << "convention" << "Ptarget=Psource*Rrow+trow; Rglobal=Rrelative*Rreference; tglobal=trelative*Rreference+treference"
        << "parameters" << "{"
        << "expectedGroups" << options.expectedGroups << "nominalStepDeg" << reportNominalStep
        << "preferredReferenceGap" << 4 << "halfRangeRule" << (scheduledPoses ?
            "10 degrees for scheduled pose pairs" : "max(10,5*abs(groupID-referenceID))")
        << "referencePolicy" << (options.exhaustiveReferences ? "exhaustive" : "nearest-accepted")
        << "patternFrames" << options.patternFrames << "t16Visibility" << static_cast<int>(options.t16Visibility)
        << "candidateThreads" << options.candidateThreads
        << "opticalQualityEnabled" << static_cast<int>(options.opticalQuality)
        << "normalizedModulationMinimum" << 0.20 << "fourStepClosureMaximum" << 0.20
        << "multiviewFilterEnabled" << static_cast<int>(options.multiviewFilter)
        << "visibilityPixelBlock" << 4 << "visibilityReferenceGap" << 4
        << "visibilityToleranceMM" << options.multiviewToleranceMM << "visibilityMinimumContradictions" << 2
        << "visibilityStrictVoting" << static_cast<int>(options.strictMultiviewFilter)
        << "visibilityTrustedViews" << static_cast<int>(options.trustedMultiviewFilter)
        << "scheduledPoseRule" << scheduledPoseRule.str()
        << "visibilityTrustedParameters" << "{"
        << "reliableNormalizedModulation" << recon::VisibilityOptions{}.reliableNormalizedModulation
        << "strongerSignalRatio" << recon::VisibilityOptions{}.strongerSignalRatio
        << "reliableClosureMaximum" << recon::VisibilityOptions{}.reliableClosureMaximum
        << "minimumViewCosine" << recon::VisibilityOptions{}.minimumViewCosine
        << "normalPixelRadius" << recon::VisibilityOptions{}.normalPixelRadius
        << "maximumNormalDepthSpanMM" << recon::VisibilityOptions{}.maximumNormalDepthSpanMM
        << "reprojectionUncertaintyPixels" << recon::VisibilityOptions{}.reprojectionUncertaintyPixels << "}"
        << "visibilityDepthSource" << ((options.strictMultiviewFilter || options.trustedMultiviewFilter) ? "measured_depth_raw16" : "projected_local_cloud")
        << "visibilityMapsDirectory" << (options.mapsDirectory.empty() ? "inferred" : fs::absolute(options.mapsDirectory).string())
        << "halfRangeDeg" << parameters.halfRangeDeg << "searchStepDeg" << parameters.searchStepDeg
        << "direction" << parameters.direction << "priorWeight" << parameters.priorWeight
        << "registrationMode" << recon::registrationModeName(parameters.mode)
        << "poseMetadataEnabled" << static_cast<int>(
            !scan.groups.empty() && std::all_of(scan.groups.begin(), scan.groups.end(),
                [](const recon::ScanGroup& g) { return g.poseValid; }))
        << "normalNeighbors" << parameters.normalNeighbors << "maxAxisDeviationDeg" << parameters.maxAxisDeviationDeg
        << "multiStepPriorWeight" << 2.0 << "inlierRatio" << parameters.inlierRatio
        << "maxIterations" << parameters.maxIterations << "icpVoxelMM" << options.icpVoxelMM << "outputVoxelMM" << options.finalFusionVoxelMM
        << "finalStatisticalFilter" << static_cast<int>(options.finalStatisticalFilter)
        << "finalFusionVoxelMM" << options.finalFusionVoxelMM
        << "maxTranslationMM" << q.maxTranslationMM << "distanceMM" << q.distanceMM
        << "minOverlap" << q.minimumAcceptanceOverlap << "rmseTrimFraction" << q.minOverlap
        << "maxRMSE" << q.maxRMSE << "maxGlobalCoordinateMM" << q.maxGlobalCoordinateMM;
    jsonMatrix(json, "axis", parameters.axis.transpose());
    json << "axisEstimation" << "{" << "attempted" << static_cast<int>(scan.axisEstimation.attempted)
        << "reliable" << static_cast<int>(scan.axisEstimation.reliable)
        << "reason" << scan.axisEstimation.reason;
    jsonMatrix(json, "estimatedAxis", scan.axisEstimation.axis.transpose());
    json << "probeCount" << static_cast<int>(options.saveRegistrationDiagnostics ? scan.axisEstimation.probes.size() : 0) << "probes" << "[";
    for (std::size_t i = 0; options.saveRegistrationDiagnostics && i < scan.axisEstimation.probes.size(); ++i) {
        const auto& probe = scan.axisEstimation.probes[i];
        json << "{" << "sourceId" << probe.sourceId << "referenceId" << probe.referenceId
            << "accepted" << static_cast<int>(probe.registration.accepted) << "inlier" << static_cast<int>(probe.inlier)
            << "failureReason" << probe.registration.failureReason;
        jsonNumber(json,"verifiedRMSE",probe.registration.verifiedRMSE);
        jsonMatrix(json,"axis",probe.axis.transpose());
        json << "}";
    }
    json << "]" << "}";
    json << "depthRangeMM" << "[" << options.multiviewDepthMinMM << options.multiviewDepthMaxMM << "]"
        << "modulationThreshold" << 8 << "contrastThreshold" << 20 << "grayConfidence" << 0.05
        << "depthOutlierMM" << 3.0 << "depthMADMultiplier" << 4.0
        << "postprocessVoxelMM" << options.postprocessVoxelMM
        << "statisticalFilterEnabled" << static_cast<int>(options.statisticalFilter)
        << "statisticalNeighbors" << options.statisticalNeighbors
        << "statisticalStdMultiplier" << options.statisticalStdMultiplier
        << "saveGroupMaps" << static_cast<int>(options.saveGroupMaps)
        << "saveGroupPointClouds" << static_cast<int>(options.saveGroupPointClouds)
        << "saveGroupImages" << static_cast<int>(options.saveGroupImages)
        << "saveRegistrationDiagnostics" << static_cast<int>(options.saveRegistrationDiagnostics)
        << "groupImagesDirectory" << (options.saveGroupImages ? fs::absolute(directory / "group_images").string() : "")
        << "saveValidationData" << static_cast<int>(options.saveValidationData) << "}";
    json << "finalized" << static_cast<int>(scan.finalized) << "complete" << static_cast<int>(scan.complete)
        << "registeredCount" << static_cast<int>(scan.registeredCount)
        << "recoveredCount" << static_cast<int>(scan.recoveredCount)
        << "poseRefinement" << "{" << "applied" << static_cast<int>(scan.poseRefinement.applied)
        << "iterations" << scan.poseRefinement.iterations
        << "constraints" << static_cast<int>(scan.poseRefinement.constraints)
        << "maxTranslationShiftMM" << scan.poseRefinement.maxTranslationShiftMM
        << "maxRotationShiftDeg" << scan.poseRefinement.maxRotationShiftDeg
        << "costBefore" << scan.poseRefinement.costBefore
        << "costAfter" << scan.poseRefinement.costAfter
        << "residualBeforeMM" << scan.poseRefinement.residualBeforeMM
        << "residualAfterMM" << scan.poseRefinement.residualAfterMM
        << "geometryRMSEBeforeMM" << scan.poseRefinement.geometryRMSEBeforeMM
        << "geometryRMSEAfterMM" << scan.poseRefinement.geometryRMSEAfterMM
        << "minimumOverlapBefore" << scan.poseRefinement.minimumOverlapBefore
        << "minimumOverlapAfter" << scan.poseRefinement.minimumOverlapAfter
        << "minimumOverlap" << scan.poseRefinement.minimumOverlap
        << "maximumRMSE" << scan.poseRefinement.maximumRMSE
        << "reason" << scan.poseRefinement.reason << "}"
        << "unresolvedCount" << static_cast<int>(scan.groups.size()-scan.registeredCount)
        << "registrationRate" << static_cast<double>(scan.registeredCount) / static_cast<double>(scan.groups.size())
        << "elapsedSeconds" << output.elapsedSeconds << "outputWritten" << static_cast<int>(output.written)
        << "visibilitySeconds" << output.visibilitySeconds
        << "fusionInputPoints" << static_cast<double>(output.fusionInputPoints)
        << "finalPoints" << static_cast<double>(output.finalPoints);
    if (output.written) {
        json << "finalPly" << fs::absolute(output.finalPly).string();
        jsonMatrix(json, "minimumMM", output.minimum); jsonMatrix(json, "maximumMM", output.maximum);
    }
    for (const auto& key : {"registeredGroups", "recoveredGroups", "unresolvedGroups"}) {
        json << key << "[";
        for (const auto& g : scan.groups) {
            const bool include = std::string(key) == "registeredGroups" ? g.status == recon::GroupStatus::Registered :
                std::string(key) == "recoveredGroups" ? g.recovered : g.status != recon::GroupStatus::Registered;
            if (include) json << g.id;
        }
        json << "]";
    }
    json << "groups" << "[";
    for (const auto& g : scan.groups) {
        json << "{" << "id" << g.id << "name" << g.name << "localFile" << g.localFile
            << "status" << recon::statusName(g.status) << "referenceId" << g.referenceId
            << "localPoints" << static_cast<double>(g.localPoints.rows()) << "icpPoints" << static_cast<double>(g.icpPoints.rows())
            << "recovered" << static_cast<int>(g.recovered) << "failureReason" << g.failureReason;
        const auto coarseFile=coarseCloudFile(options,g);
        if(options.saveCoarsePointClouds && fs::is_regular_file(coarseFile))
            json << "coarseFile" << fs::absolute(coarseFile).string() << "coarseStage" << "initial_coarse_before_icp";
        const auto fusion = output.fusionGroups.find(g.id);
        if (fusion != output.fusionGroups.end()) {
            json << "fusionPoints" << static_cast<double>(fusion->second.second)
                 << "visibilityRejectedPoints" << static_cast<double>(g.localPoints.rows()-fusion->second.second);
            if (!fusion->second.first.empty())
                json << "fusionFile" << fs::absolute(fusion->second.first).string()
                     << "visibilityRejectedFile" << fs::absolute(directory / "rejected_pointclouds" /
                        (g.name+"_visibility_rejected_local.ply")).string();
        }
        // Fusion needs the accepted poses even when bulky pair diagnostics are disabled.
        if (g.status == recon::GroupStatus::Registered) {
            jsonPose(json, "globalPose", g.global); jsonPose(json, "relativePose", g.relative);
        }
        json << "attemptIndices" << "[";
        for (const auto index : g.attemptIndices) json << static_cast<int>(index);
        json << "]" << "}";
    }
    json << "]" << "attempts" << "[";
    for (std::size_t i = 0; options.saveRegistrationDiagnostics && i < scan.attempts.size(); ++i) {
        const auto& a = scan.attempts[i];
        json << "{" << "index" << static_cast<int>(i) << "sourceId" << a.sourceId << "referenceId" << a.referenceId
            << "backtracking" << static_cast<int>(a.backtracking) << "trigger" << a.trigger
            << "nominalStepDeg" << a.options.nominalStepDeg << "halfRangeDeg" << a.options.halfRangeDeg
            << "priorWeight" << a.options.priorWeight << "mode" << recon::registrationModeName(a.options.mode)
            << "method" << a.result.method << "usedFallback" << static_cast<int>(a.result.usedFallback)
            << "fallbackReason" << a.result.fallbackReason
            << "accepted" << static_cast<int>(a.result.accepted)
            << "selected" << static_cast<int>(a.selected) << "failureReason" << a.result.failureReason;
        json << "elapsedSeconds" << a.elapsedSeconds
            << "poseConstraintUsed" << static_cast<int>(a.poseConstraintUsed)
            << "poseResidualBeforeMM" << a.poseResidualBeforeMM
            << "poseResidualAfterMM" << a.poseResidualAfterMM
            << "poseGeometryRMSEBeforeMM" << a.poseGeometryRMSEBeforeMM
            << "poseGeometryRMSEAfterMM" << a.poseGeometryRMSEAfterMM
            << "poseOverlapBefore" << a.poseOverlapBefore
            << "poseOverlapAfter" << a.poseOverlapAfter;
        jsonNumber(json, "selectedSeedDeg", a.result.selectedStepDeg);
        jsonNumber(json, "fittedAngleDeg", a.result.fittedAngleDeg);
        jsonNumber(json, "verifiedRMSE", a.result.verifiedRMSE);
        json << "forwardOverlap" << a.result.validation.forwardOverlap
            << "backwardOverlap" << a.result.validation.backwardOverlap;
        if (a.result.accepted) {
            jsonPose(json, "relativePose", a.result.transform); jsonPose(json, "globalPose", a.global);
        }
        json << "candidates" << "[";
        for (const auto& c : a.result.candidates) {
            json << "{" << "seedDeg" << c.seedDeg << "method" << c.method;
            jsonNumber(json, "solverRMSE", c.rmseMM); jsonNumber(json, "score", c.score);
            jsonNumber(json, "fittedRotationDeg", c.fittedRotationDeg);
            jsonNumber(json, "axisProjectedDeg", c.axisProjectedDeg);
            jsonNumber(json, "angleErrorDeg", c.angleErrorDeg);
            jsonNumber(json, "axisDeviationDeg", c.axisDeviationDeg);
            jsonNumber(json, "translationMM", c.translationMM);
            jsonNumber(json, "verifiedRMSE", c.validation.rmse);
            json << "forwardOverlap" << c.validation.forwardOverlap << "backwardOverlap" << c.validation.backwardOverlap
                << "overlap" << c.validation.overlap << "errorMessage" << c.errorMessage
                << "iterations" << c.iterations << "converged" << static_cast<int>(c.converged);
            jsonPose(json, "relativePose", c.transform);
            json << "}";
        }
        json << "]" << "}";
    }
    json << "]" << "events" << "[";
    for (const auto& e : scan.events)
        json << "{" << "groupId" << e.groupId << "from" << recon::statusName(e.from)
            << "to" << recon::statusName(e.to) << "reason" << e.reason << "}";
    json << "]";
    // OpenCV 4.5 emits \' in JSON strings; that escape is illegal in JSON.
    // Normalize only that escape, preserving escaped backslashes and quotes.
    const std::string encoded = json.releaseAndGetString();
    std::ofstream report(directory / "scan_run.json");
    for (std::size_t i = 0; i < encoded.size(); ++i) {
        if (encoded[i] == '\\' && i+1 < encoded.size()) {
            if (encoded[i+1] == '\'') report << '\'';
            else report << encoded[i] << encoded[i+1];
            ++i;
        } else report << encoded[i];
    }
    if (!report) throw std::runtime_error("Failed writing scan JSON.");
}

std::vector<Point3f> mergeRegisteredGroups(const recon::ScanResult& scan) {
    const auto ids = recon::fusionGroupIds(scan);
    std::size_t count = 0;
    for (const auto& group : scan.groups)
        if (group.status == recon::GroupStatus::Registered) count += static_cast<std::size_t>(group.localPoints.rows());
    std::vector<Point3f> merged; merged.reserve(count);
    for (const auto& group : scan.groups) {
        if (group.status != recon::GroupStatus::Registered) continue;
        auto moved = floatPoints(recon::transformPoints(group.localPoints, group.global));
        merged.insert(merged.end(), moved.begin(), moved.end());
    }
    if (merged.size() != count || ids.size() != scan.registeredCount)
        throw std::runtime_error("Fusion lost or duplicated a group.");
    return merged;
}

// Same final-pose checks and direct-depth visibility rules as the validated
// MATLAB T16 workflow. Never changes poses or replaces the ordinary merge.
void finishT16Scan(const recon::ScanResult& scan,const ProgramOptions& options,const fs::path& mapsRoot) {
    if(options.patternFrames!=16 || !scan.complete)return;
    int first=std::numeric_limits<int>::max(),last=-1;
    for(const auto& g:scan.groups){if(!g.poseValid)throw std::runtime_error("T16 scan requires matching capture_schedule.csv.");first=std::min(first,g.panPosition);last=std::max(last,g.panPosition);}
    if(first<last){
        std::map<int,recon::Points> clouds;
        for(const auto& g:scan.groups)if(g.panPosition==first || g.panPosition==last)
            clouds[g.id]=recon::transformPoints(registrationPoints(voxelAverage(floatPoints(g.localPoints),.75)),g.global);
        std::ofstream csv(options.outputDirectory/"loop_quality.csv");csv<<std::setprecision(17)<<"sourceId,targetId,overlap,rmseMM\n";int passed=0,pairs=0;
        for(const auto& a:scan.groups)if(a.panPosition==last)for(const auto& b:scan.groups)if(b.panPosition==first){
            auto forward=recon::nearestSquaredDistances(clouds.at(a.id),clouds.at(b.id)),backward=recon::nearestSquaredDistances(clouds.at(b.id),clouds.at(a.id));
            auto overlap=[](const std::vector<double>& d){return double(std::count_if(d.begin(),d.end(),[](double z){return z<=4.;}))/d.size();};
            const double fraction=std::min(overlap(forward),overlap(backward));
            std::sort(forward.begin(),forward.end());std::sort(backward.begin(),backward.end());
            const auto nf=std::max<std::size_t>(1,static_cast<std::size_t>(std::ceil(forward.size()*.35))),nb=std::max<std::size_t>(1,static_cast<std::size_t>(std::ceil(backward.size()*.35)));
            const double rmse=std::sqrt((std::accumulate(forward.begin(),forward.begin()+nf,0.)+std::accumulate(backward.begin(),backward.begin()+nb,0.))/(nf+nb));
            csv<<a.id<<','<<b.id<<','<<fraction<<','<<rmse<<'\n';passed+=fraction>=.3 && rmse<=1.;++pairs;
        }
        if(!csv)throw std::runtime_error("Cannot write T16 loop quality.");
        std::cout<<"[Loop] accepted "<<passed<<'/'<<pairs<<" first/last azimuth pairs."<<std::endl;
        if(!passed)throw std::runtime_error("T16 first/last geometry check failed; final fusion withheld.");
    }else std::cout<<"[Loop] skipped: replay contains only one azimuth position."<<std::endl;
    if(!options.t16Visibility)return;
    if(first==last || last-first>=63)throw std::runtime_error("T16 visibility requires multiple independent azimuths.");
    CameraCalibration camera=loadCameraCalibration(options.cameraFile,0,0);
    cv::FileStorage runtime(options.cameraFile.string(),cv::FileStorage::READ);cv::Mat K,radial,tangent;
    runtime["K"]>>K;runtime["radial"]>>radial;runtime["tangential"]>>tangent;
    auto project=[&](const Eigen::RowVector3d& point)->Eigen::Vector2d{const double z=point.z();if(z<=0 || !std::isfinite(z))return Eigen::Vector2d::Constant(std::numeric_limits<double>::quiet_NaN());
        const double x=point.x()/z,y=point.y()/z,r2=x*x+y*y;
        double factor=1+radial.at<double>(0)*r2+radial.at<double>(1)*r2*r2;if(radial.total()>2)factor+=radial.at<double>(2)*r2*r2*r2;
        const double xd=x*factor+2*tangent.at<double>(0)*x*y+tangent.at<double>(1)*(r2+2*x*x),yd=y*factor+tangent.at<double>(0)*(r2+2*y*y)+2*tangent.at<double>(1)*x*y;
        return Eigen::Vector2d(K.at<double>(0,0)*xd+K.at<double>(0,1)*yd+K.at<double>(0,2),K.at<double>(1,1)*yd+K.at<double>(1,2));};
    std::vector<cv::Mat> maps,evidence;
    for(const auto& g:scan.groups){const auto folder=mapsRoot/g.name;cv::Mat map(camera.height,camera.width,CV_32F);
        std::ifstream input(folder/"continuous_depth_f32.bin",std::ios::binary);input.read(reinterpret_cast<char*>(map.data),static_cast<std::streamsize>(map.total()*sizeof(float)));
        if(!input || input.peek()!=std::char_traits<char>::eof())throw std::runtime_error("Missing/invalid T16 floating depth map: "+folder.string());
        auto mask=cv::imread((folder/"direct_evidence.png").string(),cv::IMREAD_GRAYSCALE);
        if(mask.empty() || mask.size()!=map.size())throw std::runtime_error("Missing T16 direct measurement evidence.");
        map.setTo(std::numeric_limits<float>::quiet_NaN(),mask==0);maps.push_back(map);evidence.push_back(mask);
    }
    const auto output=options.outputDirectory/"fusion";fs::create_directories(output);
    std::ofstream csv(output/"fusion_quality.csv");csv<<"group,total,supported,uncertain,conflicting\n";
    std::vector<Point3f> supported,uncertain,conflicting;
    auto bits=[](std::uint64_t word){int n=0;while(word){word&=word-1;++n;}return n;};
    auto sample=[](const cv::Mat& map,const Eigen::Vector2d& uv){if(!uv.allFinite())return std::numeric_limits<double>::quiet_NaN();
        const int c=static_cast<int>(std::floor(uv.x()))-1,r=static_cast<int>(std::floor(uv.y()))-1;if(c<0 || r<0 || c+1>=map.cols || r+1>=map.rows)return std::numeric_limits<double>::quiet_NaN();
        const double a=map.at<float>(r,c),b=map.at<float>(r,c+1),d=map.at<float>(r+1,c),e=map.at<float>(r+1,c+1);
        if(!std::isfinite(a) || !std::isfinite(b) || !std::isfinite(d) || !std::isfinite(e) || std::max({a,b,d,e})-std::min({a,b,d,e})>2.)return std::numeric_limits<double>::quiet_NaN();
        const double u=uv.x()-(c+1),v=uv.y()-(r+1);return a*(1-u)*(1-v)+b*u*(1-v)+d*(1-u)*v+e*u*v;};
    for(std::size_t i=0;i<scan.groups.size();++i){const auto& g=scan.groups[i];std::size_t good=0,unknown=0,bad=0;
        std::vector<std::uint8_t> classes(static_cast<std::size_t>(g.localPoints.rows()));
        for(Eigen::Index n=0;n<g.localPoints.rows();++n){if(n%60000==0 && !options.cancellationFile.empty() && fs::exists(options.cancellationFile))throw std::runtime_error("T16 visibility cancelled.");
            const Eigen::RowVector3d local=g.localPoints.row(n),global=local*g.global.R+g.global.t;std::uint64_t support=0,conflict=0;
            const auto own=project(local);if(own.allFinite()){const int c=static_cast<int>(std::round(own.x()))-1,r=static_cast<int>(std::round(own.y()))-1;
                if(c>=0 && r>=0 && c<camera.width && r<camera.height && evidence[i].at<std::uint8_t>(r,c))support|=std::uint64_t(1)<<(g.panPosition-first);}
            for(std::size_t j=0;j<scan.groups.size();++j){if(i==j)continue;const auto& target=scan.groups[j];
                const Eigen::RowVector3d point=(global-target.global.t)*target.global.R.transpose();const double observed=sample(maps[j],project(point));
                if(!std::isfinite(observed) || observed<=0 || point.z()<=0)continue;const double delta=point.z()-observed;
                if(std::abs(delta)<=1.)support|=std::uint64_t(1)<<(target.panPosition-first);
                else if(delta< -1.)conflict|=std::uint64_t(1)<<(target.panPosition-first);
            }
            const Point3f p{static_cast<float>(global.x()),static_cast<float>(global.y()),static_cast<float>(global.z())};
            if(bits(conflict)>=2){conflicting.push_back(p);++bad;classes[static_cast<std::size_t>(n)]=2;}
            else if(bits(support)>=2){supported.push_back(p);++good;classes[static_cast<std::size_t>(n)]=1;}
            else{uncertain.push_back(p);++unknown;}
        }
        csv<<g.name<<','<<g.localPoints.rows()<<','<<good<<','<<unknown<<','<<bad<<'\n';
        std::ofstream mask(output/(g.name+"_classification_u8.bin"),std::ios::binary);mask.write(reinterpret_cast<const char*>(classes.data()),classes.size());
        if(!mask)throw std::runtime_error("Cannot write T16 visibility classes.");
        std::cout<<"[Fusion] "<<g.name<<": supported="<<good<<" uncertain="<<unknown<<" conflicting="<<bad<<std::endl;
    }
    if(!csv || supported.empty())throw std::runtime_error("No supported T16 visibility points, or report write failed.");
    writeBinaryPly(output/"fusion_supported.ply",voxelAverage(supported,options.finalFusionVoxelMM));
    if(!uncertain.empty())writeBinaryPly(output/"fusion_unverified.ply",voxelAverage(uncertain,options.finalFusionVoxelMM));
    if(!conflicting.empty())writeBinaryPly(output/"fusion_conflicting.ply",voxelAverage(conflicting,options.finalFusionVoxelMM));
}

void writeLivePreview(const recon::ScanResult& scan, const ProgramOptions& options) {
    if (scan.registeredCount == 0) return;
    const auto merged = mergeRegisteredGroups(scan);
    // Keep the interactive preview bounded while preserving the same global
    // poses and group membership used by the final fusion.
    const double previewVoxel = std::max(0.5, options.finalFusionVoxelMM);
    const auto preview = voxelAverage(merged, previewVoxel);
    const fs::path temporary = options.outputDirectory / "rotary_icp_live.ply.tmp";
    const fs::path target = options.outputDirectory / "rotary_icp_live.ply";
    writeBinaryPly(temporary, preview);
    std::error_code error;
    fs::remove(target, error);
    error.clear();
    fs::rename(temporary, target, error);
    if (error) {
        fs::remove(temporary);
        throw std::runtime_error("Failed to publish live preview PLY: " + error.message());
    }
}

recon::VisibilityMeasurements loadVisibilityMeasurements(const recon::ScanGroup& reference,
    const CameraCalibration& camera, const fs::path& mapsDirectory, const fs::path& imageRoot,
    const recon::VisibilityDepthLoader& depthLoader) {
    recon::VisibilityMeasurements measurements;
    const auto read16 = [&](const char* name, std::vector<std::uint16_t>& destination) {
        const cv::Mat image=cv::imread((mapsDirectory/reference.name/name).string(),cv::IMREAD_UNCHANGED);
        if (image.empty() || image.type()!=CV_16U || image.rows!=camera.height || image.cols!=camera.width)
            throw std::runtime_error(std::string("Trusted multiview quality map unavailable: ") +
                (mapsDirectory/reference.name/name).string());
        destination.resize(static_cast<std::size_t>(image.rows)*image.cols);
        for (int row=0;row<image.rows;++row) {
            const auto* source=image.ptr<std::uint16_t>(row);
            std::copy(source,source+image.cols,destination.begin()+static_cast<std::size_t>(row)*image.cols);
        }
    };
    measurements.depth=depthLoader(reference);
    read16("modulation_x100.png",measurements.amplitudeX100);
    read16("normalized_modulation_x10000.png",measurements.normalizedX10000);
    read16("four_step_closure_x10000.png",measurements.closureX10000);
    const auto white=readGrayImage(imageRoot/reference.name,"white.bmp",camera.height,camera.width);
    const auto black=readGrayImage(imageRoot/reference.name,"black.bmp",camera.height,camera.width);
    measurements.contrast.resize(static_cast<std::size_t>(camera.height)*camera.width);
    for (int row=0;row<camera.height;++row) for (int col=0;col<camera.width;++col) {
        const int value=std::max(0,static_cast<int>(white.at<std::uint8_t>(row,col))-
            static_cast<int>(black.at<std::uint8_t>(row,col)));
        measurements.contrast[static_cast<std::size_t>(row)*camera.width+col]=static_cast<std::uint8_t>(value);
    }
    return measurements;
}

std::vector<Point3f> mergeVisibleGroups(const recon::ScanResult& scan, const CameraCalibration& camera,
    const fs::path& directory, ScanOutput& output, const ProgramOptions& options) {
    const auto started=std::chrono::steady_clock::now();
    recon::VisibilityCamera calibrated;
    calibrated.width=camera.width; calibrated.height=camera.height; calibrated.K=camera.K.cast<double>();
    std::copy(camera.radial.begin(),camera.radial.end(),calibrated.radial.begin());
    std::copy(camera.tangential.begin(),camera.tangential.end(),calibrated.tangential.begin());
    recon::VisibilityOptions visibilityOptions;
    visibilityOptions.strictVoting = options.strictMultiviewFilter;
    visibilityOptions.trustedViews = options.trustedMultiviewFilter;
    visibilityOptions.toleranceMM = options.multiviewToleranceMM;
    const fs::path mapsDirectory = !options.mapsDirectory.empty() ? options.mapsDirectory :
        (!options.localCloudDirectory.empty() ? options.localCloudDirectory.parent_path() / "group_maps" : directory / "group_maps");
    const auto depthLoader = [&](const recon::ScanGroup& reference) {
        const auto file = mapsDirectory / reference.name / "depth_raw16.png";
        cv::Mat encoded = cv::imread(file.string(), cv::IMREAD_UNCHANGED);
        if (encoded.empty() || encoded.type()!=CV_16U || encoded.rows!=camera.height || encoded.cols!=camera.width)
            throw std::runtime_error("Strict multiview depth map unavailable: " + file.string());
        std::vector<float> depth(static_cast<std::size_t>(encoded.rows)*encoded.cols,
                                 std::numeric_limits<float>::quiet_NaN());
        for (int row=0; row<encoded.rows; ++row) {
            const auto* src=encoded.ptr<std::uint16_t>(row);
            for (int col=0; col<encoded.cols; ++col)
                if (src[col]!=0) depth[static_cast<std::size_t>(row)*encoded.cols+col] =
                    (static_cast<float>(src[col])-1.0f)/100.0f;
        }
        return depth;
    };
    const auto measurementLoader = [&](const recon::ScanGroup& reference) {
        return loadVisibilityMeasurements(reference,camera,mapsDirectory,options.inputRoot,depthLoader);
    };
    const auto visibility=recon::checkMultiviewConsistency(scan,calibrated,visibilityOptions,
        (options.strictMultiviewFilter || options.trustedMultiviewFilter) ? recon::VisibilityDepthLoader(depthLoader) : recon::VisibilityDepthLoader{},
        options.trustedMultiviewFilter ? recon::VisibilityMeasurementLoader(measurementLoader) : recon::VisibilityMeasurementLoader{});
    std::ofstream csv(directory / "multiview_consistency.csv");
    csv << "group,inputPoints,keptPoints,rejectedPoints,supportedPoints,occludedWithoutSupport,otherWithoutSupport,eligiblePoints,qualitySkipped,geometrySkipped\n";
    std::vector<Point3f> merged;
    for (const auto& result:visibility) {
        const auto found=std::find_if(scan.groups.begin(),scan.groups.end(),[&](const recon::ScanGroup& g){return g.id==result.id;});
        if (found==scan.groups.end() || found->status!=recon::GroupStatus::Registered ||
            result.keptIndices.size()+result.rejectedIndices.size()!=static_cast<std::size_t>(found->localPoints.rows()))
            throw std::runtime_error("Invalid visibility group/count");
        const auto& group=*found;
        const auto collect=[&](const std::vector<std::size_t>& indices) {
            recon::Points points(static_cast<Eigen::Index>(indices.size()),3);
            for (std::size_t i=0;i<indices.size();++i) points.row(static_cast<Eigen::Index>(i))=group.localPoints.row(static_cast<Eigen::Index>(indices[i]));
            return points;
        };
        const auto kept=collect(result.keptIndices);
        fs::path file;
        if (options.saveGroupPointClouds) {
            file=directory / "fusion_pointclouds" / (group.name+"_visible_local.ply");
            writeBinaryPly(file,floatPoints(kept));
            writeBinaryPly(directory / "rejected_pointclouds" / (group.name+"_visibility_rejected_local.ply"),floatPoints(collect(result.rejectedIndices)));
        }
        auto moved=floatPoints(recon::transformPoints(kept,group.global));
        merged.insert(merged.end(),moved.begin(),moved.end());
        output.fusionGroups.emplace(group.id,std::make_pair(file,result.keptIndices.size()));
        std::size_t eligible=0, qualitySkipped=0, geometrySkipped=0;
        for (const auto& vote:result.votes) {
            eligible += vote.eligible ? 1u : 0u;
            qualitySkipped += static_cast<std::size_t>(vote.qualitySkipped);
            geometrySkipped += static_cast<std::size_t>(vote.geometrySkipped);
        }
        csv << group.id << ',' << group.localPoints.rows() << ',' << result.keptIndices.size() << ','
            << result.rejectedIndices.size() << ',' << result.supported << ',' << result.occluded << ','
            << result.unknown << ',' << eligible << ',' << qualitySkipped << ',' << geometrySkipped << '\n';
        std::cout << "Visibility group_" << group.id << ": rejected=" << result.rejectedIndices.size()
                  << ", kept=" << result.keptIndices.size() << std::endl;
    }
    if (!csv || output.fusionGroups.size()!=scan.registeredCount)
        throw std::runtime_error("Failed writing visibility report or duplicate/missing fusion group");
    output.visibilitySeconds=std::chrono::duration<double>(std::chrono::steady_clock::now()-started).count();
    return merged;
}

int writeFinalFusionFromScan(recon::ScanResult& scan, ProgramOptions options,
                             const fs::path& inputRoot, const fs::path& mapsRoot,
                             const fs::path& outputDirectory, double elapsedSeconds) {
    options.inputRoot = inputRoot;
    options.outputDirectory = outputDirectory;
    options.mapsDirectory = mapsRoot / "group_maps";
    finishT16Scan(scan,options,options.mapsDirectory);
    ScanOutput output;
    output.elapsedSeconds = elapsedSeconds;
    CameraCalibration camera;
    if (options.multiviewFilter) camera = loadCameraCalibration(options.cameraFile, 0, 0);
    auto merged = options.multiviewFilter ?
        mergeVisibleGroups(scan, camera, outputDirectory, output, options) : mergeRegisteredGroups(scan);
    output.fusionInputPoints = merged.size();
    if (!merged.empty()) {
        std::vector<Point3f> finalCloud;
        if (options.finalStatisticalFilter) {
            PointCloudOptions finalOptions;
            finalOptions.enabled = true;
            finalOptions.voxelSizeMM = options.finalFusionVoxelMM;
            finalOptions.statisticalFilter = true;
            finalOptions.numNeighbors = options.statisticalNeighbors;
            finalOptions.stdMultiplier = static_cast<float>(options.statisticalStdMultiplier);
            FilterStats finalStats;
            finalCloud = postprocessPointCloud(merged, finalOptions, finalStats);
            std::cout << "Final fusion statistical filter: voxel=" << options.finalFusionVoxelMM
                << " mm, removed voxel=" << finalStats.removedByVoxel
                << ", removed statistical=" << finalStats.removedByStatisticalFilter << std::endl;
        } else {
            finalCloud = voxelAverage(merged, options.finalFusionVoxelMM);
        }
        output.finalPly = outputDirectory /
            (scan.complete ? "rotary_icp_merged.ply" : "rotary_icp_partial.ply");
        writeBinaryPly(output.finalPly, finalCloud);
        output.written = true;
        output.finalPoints = finalCloud.size();
        const auto points = registrationPoints(finalCloud);
        output.minimum = points.colwise().minCoeff();
        output.maximum = points.colwise().maxCoeff();
    }
    saveScanReports(scan, options, output, outputDirectory);
    std::cout << (scan.complete ? "Complete scan" : "INCOMPLETE scan") << ": registered "
        << scan.registeredCount << '/' << scan.groups.size() << " ("
        << (scan.groups.empty() ? 0.0 : 100.0 * scan.registeredCount / scan.groups.size())
        << "%), recovered " << scan.recoveredCount
        << ", unresolved " << scan.groups.size() - scan.registeredCount << std::endl;
    for (const auto& group : scan.groups)
        if (group.status != recon::GroupStatus::Registered)
            std::cerr << "Unresolved " << group.name << ": " << group.failureReason << std::endl;
    if (output.written)
        std::cout << "Fusion input/final points: " << output.fusionInputPoints << '/' << output.finalPoints
            << "\nBounds mm: min " << output.minimum << "; max " << output.maximum
            << "\nPLY: " << fs::absolute(output.finalPly).string() << std::endl;
    return scan.complete ? 0 : 2;
}

cv::Mat readReportMatrix(const cv::FileNode& node) {
    // scan_run.json stores ordinary nested JSON arrays, not OpenCV matrix maps.
    if (!node.isSeq() || node.empty() || !node[0].isSeq() || node[0].empty())
        throw std::runtime_error("Missing nested matrix in saved scan report.");
    const int rows=static_cast<int>(node.size()), cols=static_cast<int>(node[0].size());
    cv::Mat value(rows,cols,CV_64F);
    for (int row=0;row<rows;++row) {
        const auto items=node[row];
        if (!items.isSeq() || static_cast<int>(items.size())!=cols)
            throw std::runtime_error("Ragged matrix in saved scan report.");
        for (int col=0;col<cols;++col) {
            if (!items[col].isReal() && !items[col].isInt())
                throw std::runtime_error("Non-numeric saved pose element.");
            value.at<double>(row,col)=static_cast<double>(items[col]);
        }
    }
    return value;
}

int runMultiviewTrial(const ProgramOptions& options) {
    const auto started=std::chrono::steady_clock::now();
    if ((!options.strictMultiviewFilter && !options.trustedMultiviewFilter) || options.multiviewGroup < 1 || options.scanReport.empty())
        throw std::runtime_error("Multiview-only requires --strict-multiview or --trusted-multiview, --multiview-group ID, and --scan-report JSON.");
    if (options.mapsDirectory.empty()) throw std::runtime_error("Multiview-only requires --maps-dir DIR.");
    fs::create_directories(options.outputDirectory);
    cv::FileStorage report(options.scanReport.string(), cv::FileStorage::READ);
    if (!report.isOpened()) throw std::runtime_error("Cannot open scan report: " + options.scanReport.string());
    if (static_cast<int>(report["finalized"]) != 1 || static_cast<std::string>(report["coordinateUnits"]) != "mm")
        throw std::runtime_error("Multiview trial requires a finalized scan report in mm.");
    const auto groupsNode = report["groups"];
    recon::ScanResult scan;
    for (const auto& item : groupsNode) {
        if (static_cast<std::string>(item["status"]) != "Registered") continue;
        recon::ScanGroup group;
        group.id = static_cast<int>(item["id"]);
        group.name = static_cast<std::string>(item["name"]);
        group.localFile = static_cast<std::string>(item["localFile"]);
        group.status = recon::GroupStatus::Registered;
        if (group.id == options.multiviewGroup) {
            group.localPoints = registrationPoints(readLocalPly(group.localFile));
            if (group.localPoints.rows()==0 || !group.localPoints.allFinite())
                throw std::runtime_error("Empty or nonfinite source cloud.");
        }
        const cv::FileNode pose = item["globalPose"];
        if (pose.empty() || !pose.isMap()) throw std::runtime_error("Invalid globalPose map for " + group.name);
        const cv::FileNode rotationNode = pose["Rrow"];
        const cv::FileNode translationNode = pose["trow"];
        if (rotationNode.empty() || translationNode.empty()) throw std::runtime_error("Missing globalPose matrices for " + group.name);
        const cv::Mat rotation = readReportMatrix(rotationNode);
        const cv::Mat translation = readReportMatrix(translationNode);
        if (rotation.rows != 3 || rotation.cols != 3 || translation.rows != 1 || translation.cols != 3)
            throw std::runtime_error("Invalid saved pose dimensions for " + group.name);
        for (int r = 0; r < 3; ++r) {
            for (int c = 0; c < 3; ++c) group.global.R(r,c) = rotation.at<double>(r,c);
            group.global.t(r) = translation.at<double>(0,r);
        }
        if (!group.global.R.allFinite() || !group.global.t.allFinite() ||
            (group.global.R*group.global.R.transpose()-Eigen::Matrix3d::Identity()).norm()>1e-6 ||
            std::abs(group.global.R.determinant()-1.0)>1e-6)
            throw std::runtime_error("Saved pose is not a finite rigid transform for " + group.name);
        if (std::any_of(scan.groups.begin(),scan.groups.end(),[&](const auto& previous){return previous.id==group.id;}))
            throw std::runtime_error("Duplicate group ID in saved scan report.");
        scan.groups.push_back(std::move(group));
    }
    if (scan.groups.empty()) throw std::runtime_error("Saved scan report has no registered groups.");
    const auto source = std::find_if(scan.groups.begin(),scan.groups.end(),[&](const auto& group) {
        return group.id == options.multiviewGroup;
    });
    if (source == scan.groups.end()) throw std::runtime_error("Requested source group is not Registered in saved report.");
    // Use the exact camera that produced the saved scan poses and depth maps.
    const fs::path cameraFile=static_cast<std::string>(report["cameraFile"]);
    if (cameraFile.empty()) throw std::runtime_error("Missing cameraFile in saved scan report.");
    const auto camera = loadCameraCalibration(cameraFile,0,0);
    recon::VisibilityCamera calibrated;
    calibrated.width=camera.width; calibrated.height=camera.height; calibrated.K=camera.K.cast<double>();
    std::copy(camera.radial.begin(),camera.radial.end(),calibrated.radial.begin());
    std::copy(camera.tangential.begin(),camera.tangential.end(),calibrated.tangential.begin());
    recon::VisibilityOptions visibilityOptions;
    visibilityOptions.strictVoting=options.strictMultiviewFilter;
    visibilityOptions.trustedViews=options.trustedMultiviewFilter;
    visibilityOptions.sourceGroup=options.multiviewGroup;
    visibilityOptions.toleranceMM=options.multiviewToleranceMM;
    const auto depthLoader=[&](const recon::ScanGroup& reference) {
        const auto file=options.mapsDirectory/reference.name/"depth_raw16.png";
        const cv::Mat encoded=cv::imread(file.string(),cv::IMREAD_UNCHANGED);
        if (encoded.empty() || encoded.type()!=CV_16U || encoded.rows!=camera.height || encoded.cols!=camera.width)
            throw std::runtime_error("Strict multiview depth map unavailable or incompatible: "+file.string());
        std::vector<float> depth(static_cast<std::size_t>(encoded.rows)*encoded.cols,std::numeric_limits<float>::quiet_NaN());
        for (int row=0;row<encoded.rows;++row) {
            const auto* values=encoded.ptr<std::uint16_t>(row);
            for (int col=0;col<encoded.cols;++col) if (values[col])
                depth[static_cast<std::size_t>(row)*encoded.cols+col]=(static_cast<float>(values[col])-1.0f)/100.0f;
        }
        return depth;
    };
    // Use the image directory recorded alongside these immutable saved poses.
    // --input can override it when the original acquisition directory moved.
    fs::path imageRoot=static_cast<std::string>(report["inputDirectory"]);
    if (options.inputSpecified) imageRoot=options.inputRoot;
    if (options.trustedMultiviewFilter && !fs::is_directory(imageRoot))
        throw std::runtime_error("Trusted multiview requires original image directory; specify --input DIR.");
    const auto measurementLoader=[&](const recon::ScanGroup& reference) {
        return loadVisibilityMeasurements(reference,camera,options.mapsDirectory,imageRoot,depthLoader);
    };
    const auto results=recon::checkMultiviewConsistency(scan,calibrated,visibilityOptions,depthLoader,
        options.trustedMultiviewFilter ? recon::VisibilityMeasurementLoader(measurementLoader) : recon::VisibilityMeasurementLoader{});
    if (results.size()!=1 || results.front().id!=options.multiviewGroup)
        throw std::runtime_error("Multiview trial returned an unexpected group set.");
    const auto& result=results.front();
    const auto collect=[&](const std::vector<std::size_t>& indices) {
        std::vector<Point3f> points; points.reserve(indices.size());
        for (auto index:indices) {
            const auto row=source->localPoints.row(static_cast<Eigen::Index>(index));
            points.push_back({static_cast<float>(row.x()),static_cast<float>(row.y()),static_cast<float>(row.z())});
        }
        return points;
    };
    const auto keptFile=options.outputDirectory/(source->name+"_multiview_kept_local.ply");
    const auto rejectedFile=options.outputDirectory/(source->name+"_multiview_rejected_local.ply");
    writeBinaryPly(keptFile,collect(result.keptIndices));
    writeBinaryPly(rejectedFile,collect(result.rejectedIndices));
    std::ofstream votes(options.outputDirectory/(source->name+"_multiview_votes.csv"));
    votes << "pointIndex,xMM,yMM,zMM,supports,contradictions,occlusions,rejected,eligible,sourceAmplitude,sourceContrast,sourceNormalizedModulation,qualitySkipped,geometrySkipped\n" << std::setprecision(9);
    for (std::size_t i=0;i<result.votes.size();++i) {
        const auto p=source->localPoints.row(static_cast<Eigen::Index>(i));
        const auto& v=result.votes[i];
        votes << i << ',' << p.x() << ',' << p.y() << ',' << p.z() << ',' << v.supports << ','
              << v.contradictions << ',' << v.occlusions << ','
              << std::binary_search(result.rejectedIndices.begin(),result.rejectedIndices.end(),i) << ','
              << v.eligible << ',' << v.sourceAmplitude << ',' << v.sourceContrast << ','
              << v.sourceNormalizedModulation << ',' << v.qualitySkipped << ',' << v.geometrySkipped << '\n';
    }
    if (!votes) throw std::runtime_error("Could not write per-point multiview votes.");
    cv::FileStorage summary((options.outputDirectory/(source->name+"_multiview_trial.json")).string(),
        cv::FileStorage::WRITE|cv::FileStorage::FORMAT_JSON);
    summary << "group" << options.multiviewGroup << "toleranceMM" << options.multiviewToleranceMM
        << "policy" << (options.trustedMultiviewFilter ? "trusted_views" : "strict_majority")
        << "scanReport" << fs::absolute(options.scanReport).string()
        << "cameraFile" << fs::absolute(cameraFile).string()
        << "mapsDirectory" << fs::absolute(options.mapsDirectory).string()
        << "localFile" << source->localFile << "coordinateUnits" << "mm"
        << "referenceGap" << visibilityOptions.maximumReferenceGap
        << "minimumContradictions" << visibilityOptions.minimumContradictions
        << "contradictionToSupportRatio" << (options.trustedMultiviewFilter ? 0 : 2)
        << "supportVeto" << static_cast<int>(options.trustedMultiviewFilter)
        << "imageDirectory" << fs::absolute(imageRoot).string()
        << "trustedParameters" << "{"
        << "reliableNormalizedModulation" << visibilityOptions.reliableNormalizedModulation
        << "strongerSignalRatio" << visibilityOptions.strongerSignalRatio
        << "reliableClosureMaximum" << visibilityOptions.reliableClosureMaximum
        << "minimumViewCosine" << visibilityOptions.minimumViewCosine
        << "normalPixelRadius" << visibilityOptions.normalPixelRadius
        << "maximumNormalDepthSpanMM" << visibilityOptions.maximumNormalDepthSpanMM
        << "reprojectionUncertaintyPixels" << visibilityOptions.reprojectionUncertaintyPixels << "}"
        << "maximumInterpolationSpreadMM" << visibilityOptions.maximumInterpolationSpreadMM
        << "elapsedSeconds" << std::chrono::duration<double>(std::chrono::steady_clock::now()-started).count()
        << "inputPoints" << static_cast<double>(source->localPoints.rows())
        << "keptPoints" << static_cast<double>(result.keptIndices.size())
        << "rejectedPoints" << static_cast<double>(result.rejectedIndices.size())
        << "supportedPoints" << static_cast<double>(result.supported)
        << "occludedWithoutSupport" << static_cast<double>(result.occluded)
        << "unknownOrUnsupported" << static_cast<double>(result.unknown)
        << "keptPly" << fs::absolute(keptFile).string()
        << "rejectedPly" << fs::absolute(rejectedFile).string()
        << "votesCsv" << fs::absolute(options.outputDirectory/(source->name+"_multiview_votes.csv")).string();
    std::cout << source->name << ": input=" << source->localPoints.rows() << ", kept=" << result.keptIndices.size()
        << ", rejected=" << result.rejectedIndices.size() << ", tolerance=" << options.multiviewToleranceMM
        << " mm\nKept: " << fs::absolute(keptFile).string() << "\nRejected: "
        << fs::absolute(rejectedFile).string() << "\nVotes: "
        << fs::absolute(options.outputDirectory/(source->name+"_multiview_votes.csv")).string() << std::endl;
    return 0;
}

int runScanSelfTests(const ProgramOptions& options) {
    // Check MATLAB's interleaved XYZ/RGB layout, including the second vertex stride.
    {
        fs::create_directories(options.outputDirectory);
        const auto file = options.outputDirectory / "matlab_rgb.ply";
        {
            std::ofstream stream(file, std::ios::binary);
            stream << "ply\nformat binary_little_endian 1.0\nelement vertex 2\n"
                   << "property float x\nproperty float y\nproperty float z\n"
                   << "property uchar red\nproperty uchar green\nproperty uchar blue\nend_header\n";
            for (const auto& values : {std::array<float,3>{1.25f,-2.5f,375.0f},
                                      std::array<float,3>{3.5f,4.75f,401.0f}}) {
                const unsigned char color[3] = {7,128,255};
                stream.write(reinterpret_cast<const char*>(values.data()), 12);
                stream.write(reinterpret_cast<const char*>(color), 3);
            }
        }
        const auto points = readLocalPly(file);
        if (points.size()!=2 || points[0].x!=1.25f || points[0].y!=-2.5f ||
            points[1].x!=3.5f || points[1].y!=4.75f || points[1].z!=401.0f)
            throw std::runtime_error("MATLAB colored PLY stride regression.");
        fs::resize_file(file, fs::file_size(file)-1);
        bool rejected = false;
        try { readLocalPly(file); } catch (const std::runtime_error&) { rejected = true; }
        if (!rejected) throw std::runtime_error("Truncated colored PLY was accepted.");
    }
    // Exercise the real CSV reader, including the non-capture return rows.
    for (const int positions : {6, 8}) {
        const auto directory = options.outputDirectory / ("schedule_" + std::to_string(positions));
        fs::create_directories(directory);
        {
            std::ofstream csv(directory / "capture_schedule.csv");
            csv << "group,position,tilt_nominal_deg\n";
            for (int position = 0; position < positions; ++position)
                for (int view = 0; view < 3; ++view)
                    csv << position * 3 + view + 1 << ',' << position << ','
                        << 90 + (view - 1) * (positions == 8 ? 15 : 25) << '\n';
            csv << "pre_return_forward,-1,90\nreturn_1,-1,90\nreturn_forward,-1,90\n";
            if (!csv) throw std::runtime_error("Cannot write capture schedule test fixture.");
        }
        const auto schedule = loadCaptureSchedule(directory);
        const double step = capturePanStepDeg(schedule);
        if (schedule.size() != static_cast<std::size_t>(positions * 3) ||
            std::abs(step - (positions == 8 ? 45.0 : 60.0)) > 1e-12)
            throw std::runtime_error("Capture schedule pan spacing regression.");
        recon::ScanGroup horizontal;
        applyCapturePoseMetadata(horizontal, schedule.at(5), step);
        const double angle = (positions == 8 ? -45.0 : -60.0) * std::acos(-1.0) / 180.0;
        Eigen::Matrix3d expected;
        expected << std::cos(angle), 0, std::sin(angle), 0, 1, 0,
                    -std::sin(angle), 0, std::cos(angle);
        if (!horizontal.poseValid || !horizontal.nominalPoseR.isApprox(expected, 1e-12))
            throw std::runtime_error("Capture schedule pose direction regression.");
    }
    auto results = recon::runScanSelfTests();
    ProgramOptions testOptions = options; testOptions.expectedGroups = 3;
    for (std::size_t i = 0; i < results.size(); ++i) {
        const auto merged = mergeRegisteredGroups(results[i]);
        if (merged.size() != results[i].registeredCount * 120)
            throw std::runtime_error("Recovery fusion point count regression.");
        ScanOutput output; output.fusionInputPoints = merged.size();
        const fs::path directory = options.outputDirectory / ("scenario_" + std::to_string(i));
        output.finalPly = directory / "registered_groups.ply";
        if (!merged.empty()) {
            writeBinaryPly(output.finalPly, merged); output.written = true; output.finalPoints = merged.size();
            const auto points = registrationPoints(merged);
            output.minimum = points.colwise().minCoeff(); output.maximum = points.colwise().maxCoeff();
        }
        saveScanReports(results[i], testOptions, output, directory);
        for (std::size_t a = 0; a < results[i].attempts.size(); ++a)
            saveRegistrationDiagnostics(directory / "attempts" / std::to_string(a), results[i].attempts[a].result);
    }
    // The compact report is also the downstream MATLAB fusion input.
    {
        auto compactOptions = testOptions;
        compactOptions.saveRegistrationDiagnostics = false;
        const auto directory = options.outputDirectory / "compact_report";
        saveScanReports(results.front(), compactOptions, ScanOutput{}, directory);
        cv::FileStorage report((directory / "scan_run.json").string(), cv::FileStorage::READ);
        if (!report.isOpened() || report["attempts"].size() != 0)
            throw std::runtime_error("Compact registration report diagnostics regression.");
        int poses = 0;
        for (const auto& group : report["groups"]) {
            if (static_cast<std::string>(group["status"]) != "Registered") continue;
            if (group["globalPose"]["Rrow"].size() != 3 ||
                group["globalPose"]["trow"].size() != 1 || group["relativePose"].empty())
                throw std::runtime_error("Compact report lost a pose required for fusion.");
            ++poses;
        }
        if (poses != static_cast<int>(results.front().registeredCount))
            throw std::runtime_error("Compact report registered pose count regression.");
    }
    std::cout << "Scan recovery tests passed: 19 Pending -> 20 via 18 at -36 deg -> 19 via 20 at +18 deg; "
                 "global poses, dependency graph, unique fusion, unresolved and invalid-anchor diagnostics.\n";
    return 0;
}

int runFullScan(const ProgramOptions& options) {
    const auto start = std::chrono::steady_clock::now();
    const auto cancellationRequested = [&] {
        return !options.cancellationFile.empty() && fs::exists(options.cancellationFile);
    };
    if (cancellationRequested()) throw std::runtime_error("Scan cancelled before reconstruction started.");
    if (options.oneGroup) throw std::runtime_error("--group is for stage A; full scan uses all expected group IDs.");
    if (options.nominalStepDeg <= 0.0) throw std::runtime_error("Full scan nominal step must be positive; group ID difference sets its sign.");
    fs::create_directories(options.outputDirectory);
    // Save an in-progress run immediately so an old PLY cannot be mistaken for
    // this run's result if image loading, reconstruction, or registration fails.
    recon::ScanResult loading;
    auto& groups = loading.groups;
    for (int id = 1; id <= options.expectedGroups; ++id) {
        recon::ScanGroup group; group.id = id;
        std::ostringstream name; name << "group_" << std::setw(3) << std::setfill('0') << id;
        group.name = name.str();
        std::string skipReason;
        if (capture_completion::skipped(options.inputRoot/group.name, &skipReason)) {
            std::cout << "[Scan] " << group.name << ": Skipped; " << skipReason << std::endl;
            continue;
        }
        groups.push_back(std::move(group));
    }
    if (groups.empty()) throw std::runtime_error("No captured groups available for reconstruction/registration.");
    const auto schedule = loadCaptureSchedule(options.inputRoot);
    const bool scheduledPoses = schedule.size() >= static_cast<std::size_t>(options.expectedGroups);
    const double scheduledPanStepDeg = capturePanStepDeg(schedule);
    if (scheduledPoses) {
        for (auto& group : groups) {
            const auto found = schedule.find(group.id);
            if (found == schedule.end()) {
                throw std::runtime_error("Capture schedule is missing " + group.name);
            }
            applyCapturePoseMetadata(group, found->second, scheduledPanStepDeg);
        }
        std::cout << "Capture schedule loaded: " << schedule.size()
                  << " groups (pan positions and tilt angles will seed free ICP)." << std::endl;
    }
    ScanOutput output;
    saveScanReports(loading, options, output, options.outputDirectory);
    std::unique_ptr<DepthCalibrationReader> calibration;
    CameraCalibration camera;
    if (options.localCloudDirectory.empty()) {
        calibration = std::make_unique<DepthCalibrationReader>(options.calibrationFile);
        camera = loadCameraCalibration(options.cameraFile, calibration->width(), calibration->height());
    } else if (options.multiviewFilter) {
        camera = loadCameraCalibration(options.cameraFile, 0, 0);
    }
    const auto t16MapsRoot=options.saveGroupMaps?options.outputDirectory:options.outputDirectory/".t16_cache";
    for (auto& group : groups) {
        if (cancellationRequested()) throw std::runtime_error("Scan cancelled between reconstruction groups.");
        std::cout << "[" << group.id << '/' << options.expectedGroups << "] Loading " << group.name << std::endl;
        try {
            std::vector<Point3f> cloud;
            if (!options.localCloudDirectory.empty()) {
                const auto file = options.localCloudDirectory / (group.name + "_postprocessed_local.ply");
                group.localFile = fs::absolute(file).string(); cloud = readLocalPly(file);
                if (!options.saveGroupPointClouds) group.localFile.clear();
            } else {
                const auto validation = options.saveValidationData ?
                    options.outputDirectory / "validation_data" / group.name : fs::path{};
                if (options.saveGroupImages)
                    saveGroupImages(options.outputDirectory, group.name, options.inputRoot / group.name);
                DepthOptions depthOptions;
                auto reconstructed = reconstructGroup(options.inputRoot / group.name, *calibration, camera,
                    static_cast<float>(options.multiviewDepthMinMM), static_cast<float>(options.multiviewDepthMaxMM),
                    validation, options.opticalQuality,
                    options.saveGroupMaps ? options.outputDirectory / "group_maps" / group.name : fs::path{},
                    depthOptions, configuredPointCloudOptions(options));
                if (options.saveGroupMaps || options.t16Visibility) saveGroupMaps(t16MapsRoot, group.name, reconstructed);
                cloud = std::move(reconstructed.points);
            }
            const auto localOutput = options.outputDirectory / "group_pointclouds" / (group.name + "_postprocessed_local.ply");
            if (options.saveGroupPointClouds) {
                if (group.localFile.empty() || fs::absolute(localOutput).lexically_normal() != fs::path(group.localFile).lexically_normal())
                    writeBinaryPly(localOutput, cloud);
                group.localFile = fs::absolute(localOutput).string();
            }
            group.localPoints = registrationPoints(cloud);
            group.icpPoints = registrationPoints(voxelAverage(cloud, options.icpVoxelMM));
            std::cout << "  local/ICP points: " << cloud.size() << '/' << group.icpPoints.rows() << std::endl;
        } catch (const std::exception& error) {
            group.status = recon::GroupStatus::Failed; group.failureReason = std::string("Local cloud unavailable: ") + error.what();
            std::cerr << "  " << group.failureReason << std::endl;
        }
        output.elapsedSeconds = std::chrono::duration<double>(std::chrono::steady_clock::now()-start).count();
        saveScanReports(loading, options, output, options.outputDirectory);
    }
    calibration.reset();
    if (options.saveCoarsePointClouds) {
        const auto anchor=std::find_if(groups.begin(),groups.end(),[](const recon::ScanGroup& g){return g.localPoints.rows()>0;});
        if(anchor!=groups.end()) for(const auto& group:groups) saveCoarseCloud(group,*anchor,options);
    }
    // Scheduled scans derive the pan step from the number of positions in the
    // capture plan (45 degrees for the current eight-position sweep). Keep
    // the legacy 18-degree value only for old inputs without pose metadata.
    recon::ScanOptions scanOptions;
    scanOptions.nominalStepDeg = scheduledPoses ? scheduledPanStepDeg : options.nominalStepDeg;
    scanOptions.nearestAcceptedReference = !options.exhaustiveReferences;
    scanOptions.usePoseMetadata = scheduledPoses;
    scanOptions.registration.mode = scheduledPoses && options.registrationMode.empty() ?
        recon::RegistrationMode::FreePointToPlane : selectedMode(options, true);
    scanOptions.estimateRotationAxis = !scanOptions.usePoseMetadata;
    if (scheduledPoses && (options.registrationMode.empty() || options.registrationMode == "free")) {
        scanOptions.registration.enforceAxisConsistency = false;
    }
    scanOptions.registration.candidateThreads = options.candidateThreads;
    if (!options.cancellationFile.empty()) scanOptions.registration.cancellationRequested = cancellationRequested;
    scanOptions.registration.quality.minimumAcceptanceOverlap = options.minRegistrationOverlap;
    scanOptions.registration.quality.maxRMSE = options.maxRegistrationRMSE;
    if (options.rotationAxis) {
        scanOptions.registration.axis = *options.rotationAxis;
        scanOptions.estimateRotationAxis = false;
    }
    std::size_t writtenAttempts = 0, printedEvents = 0, liveRegisteredCount = 0;
    const auto observer = [&](const recon::ScanResult& scan) {
        if (cancellationRequested()) throw std::runtime_error("Scan cancelled between registration events.");
        while (writtenAttempts < scan.attempts.size()) {
            const auto& a = scan.attempts[writtenAttempts];
            std::ostringstream attemptName;
            attemptName << std::setw(4) << std::setfill('0') << writtenAttempts << "_group_" << a.sourceId << "_vs_" << a.referenceId;
            if (options.saveRegistrationDiagnostics)
                saveRegistrationDiagnostics(options.outputDirectory / "attempts" / attemptName.str(), a.result);
            std::cout << (a.backtracking ? "Backtrack " : "Register ") << a.sourceId << " -> " << a.referenceId
                << ": nominal=" << a.options.nominalStepDeg << ", halfRange=" << a.options.halfRangeDeg
                << ", accepted=" << a.result.accepted;
            if (a.result.accepted)
                std::cout << ", seed=" << a.result.selectedStepDeg << ", angle=" << a.result.fittedAngleDeg
                    << ", RMSE=" << a.result.verifiedRMSE << ", overlap=" << a.result.validation.overlap;
            else std::cout << ", reason=" << a.result.failureReason;
            std::cout << ", seconds=" << a.elapsedSeconds << std::endl; ++writtenAttempts;
        }
        while (printedEvents < scan.events.size()) {
            const auto& e = scan.events[printedEvents++];
            std::cout << "State group_" << e.groupId << ": " << recon::statusName(e.from) << " -> "
                << recon::statusName(e.to) << "; " << e.reason << std::endl;
        }
        if (scan.registeredCount > liveRegisteredCount) {
            writeLivePreview(scan, options);
            liveRegisteredCount = scan.registeredCount;
            std::cout << "Live preview: "
                      << fs::absolute(options.outputDirectory / "rotary_icp_live.ply").string()
                      << "; registered=" << liveRegisteredCount << std::endl;
        }
        output.elapsedSeconds = std::chrono::duration<double>(std::chrono::steady_clock::now()-start).count();
        saveScanReports(scan, options, output, options.outputDirectory);
    };
    auto scan = recon::registerScan(std::move(groups), scanOptions, {}, observer);
    if (options.exhaustiveReferences && scan.complete) {
        scan.poseRefinement = recon::refineGlobalPoses(scan);
        std::cout << "Global pose refinement: " << (scan.poseRefinement.applied ? "applied" : "preserved")
            << ", constraints=" << scan.poseRefinement.constraints
            << ", residual=" << scan.poseRefinement.residualBeforeMM << " -> "
            << scan.poseRefinement.residualAfterMM << " mm"
            << ", max shift=" << scan.poseRefinement.maxTranslationShiftMM << " mm / "
            << scan.poseRefinement.maxRotationShiftDeg << " deg"
            << "; " << scan.poseRefinement.reason << std::endl;
    }
    if (options.saveRegistrationDiagnostics) {
        for (const auto& probe:scan.axisEstimation.probes)
            saveRegistrationDiagnostics(options.outputDirectory / "axis_probes" /
                ("group_"+std::to_string(probe.sourceId)+"_vs_"+std::to_string(probe.referenceId)), probe.registration);
    }
    std::cout << "Axis: " << scan.effectiveRegistration.axis.transpose()
        << "; " << scan.axisEstimation.reason << std::endl;
    finishT16Scan(scan,options,options.mapsDirectory.empty()?t16MapsRoot/"group_maps":options.mapsDirectory);
    if(options.t16Visibility && !options.saveGroupMaps && options.mapsDirectory.empty())
        fs::remove_all(options.outputDirectory/".t16_cache");
    auto merged = options.multiviewFilter ? mergeVisibleGroups(scan,camera,options.outputDirectory,output,options) : mergeRegisteredGroups(scan);
    output.fusionInputPoints = merged.size();
    if (!merged.empty()) {
        std::vector<Point3f> finalCloud;
        if (options.finalStatisticalFilter) {
            PointCloudOptions finalOptions;
            finalOptions.enabled = true;
            finalOptions.voxelSizeMM = options.finalFusionVoxelMM;
            finalOptions.statisticalFilter = true;
            finalOptions.numNeighbors = options.statisticalNeighbors;
            finalOptions.stdMultiplier = static_cast<float>(options.statisticalStdMultiplier);
            FilterStats finalStats;
            finalCloud = postprocessPointCloud(merged, finalOptions, finalStats);
            std::cout << "Final fusion statistical filter: voxel=" << options.finalFusionVoxelMM
                      << " mm, removed voxel=" << finalStats.removedByVoxel
                      << ", removed statistical=" << finalStats.removedByStatisticalFilter << std::endl;
        } else {
            finalCloud = voxelAverage(merged, options.finalFusionVoxelMM);
        }
        output.finalPly = options.outputDirectory / (scan.complete ? "rotary_icp_merged.ply" : "rotary_icp_partial.ply");
        writeBinaryPly(output.finalPly, finalCloud);
        output.written = true; output.finalPoints = finalCloud.size();
        const auto points = registrationPoints(finalCloud);
        output.minimum = points.colwise().minCoeff(); output.maximum = points.colwise().maxCoeff();
    }
    output.elapsedSeconds = std::chrono::duration<double>(std::chrono::steady_clock::now()-start).count();
    saveScanReports(scan, options, output, options.outputDirectory);
    std::cout << (scan.complete ? "Complete scan" : "INCOMPLETE scan") << ": registered " << scan.registeredCount
        << '/' << scan.groups.size() << " (" << 100.0*scan.registeredCount/scan.groups.size() << "%), recovered "
        << scan.recoveredCount << ", unresolved " << scan.groups.size()-scan.registeredCount << std::endl;
    for (const auto& g : scan.groups)
        if (g.status != recon::GroupStatus::Registered) std::cerr << "Unresolved " << g.name << ": " << g.failureReason << std::endl;
    if (output.written)
        std::cout << "Fusion input/final points: " << output.fusionInputPoints << '/' << output.finalPoints
            << "\nBounds mm: min " << output.minimum << "; max " << output.maximum
            << "\nPLY: " << fs::absolute(output.finalPly).string() << std::endl;
    return scan.complete ? 0 : 2;
}

int runPairRegistration(const ProgramOptions& options) {
    if (options.sourceCloud.empty() || options.targetCloud.empty())
        throw std::runtime_error("Pair registration requires --source-cloud and --target-cloud.");
    const auto sourceCloud = readLocalPly(options.sourceCloud);
    const auto targetCloud = readLocalPly(options.targetCloud);
    const auto sourceIcp = voxelAverage(sourceCloud, options.icpVoxelMM);
    const auto targetIcp = voxelAverage(targetCloud, options.icpVoxelMM);
    writeBinaryPly(options.outputDirectory / "source_icp.ply", sourceIcp);
    writeBinaryPly(options.outputDirectory / "target_icp.ply", targetIcp);
    recon::RegistrationOptions registration;
    registration.mode = selectedMode(options, false);
    registration.candidateThreads = options.candidateThreads;
    if (!options.cancellationFile.empty()) registration.cancellationRequested = [&] {
        return fs::exists(options.cancellationFile);
    };
    registration.quality.minimumAcceptanceOverlap = options.minRegistrationOverlap;
    registration.quality.maxRMSE = options.maxRegistrationRMSE;
    if (options.rotationAxis) registration.axis = *options.rotationAxis;
    // An explicit free run is a diagnostic experiment; hybrid fallback always
    // retains the calibrated-axis consistency check.
    if (registration.mode == recon::RegistrationMode::FreePointToPlane && !options.rotationAxis)
        registration.enforceAxisConsistency = false;
    registration.nominalStepDeg = options.nominalStepDeg;
    if (std::abs(options.nominalStepDeg) > 18.0) registration.priorWeight = 2.0;
    auto result = recon::markerFreeIcp(registrationPoints(sourceIcp), registrationPoints(targetIcp), registration);
    recon::Points moved;
    if (result.accepted) {
        moved = recon::transformPoints(registrationPoints(sourceCloud), result.transform);
        if (!recon::coordinatesWithinBounds(moved, registration.quality.maxGlobalCoordinateMM)) {
            result.accepted = false;
            result.failureReason = "Transformed cloud exceeds global coordinate bound";
        }
    }
    saveRegistrationDiagnostics(options.outputDirectory, result);
    std::cout << "Source fusion/ICP points: " << sourceCloud.size() << '/' << sourceIcp.size()
              << "; target: " << targetCloud.size() << '/' << targetIcp.size() << '\n';
    for (const auto& c : result.candidates)
        std::cout << "  seed=" << c.seedDeg << ", angle=" << c.axisProjectedDeg << ", score=" << c.score
                  << ", RMSE=" << c.validation.rmse << ", overlap=" << c.validation.overlap
                  << (c.errorMessage.empty() ? "" : ", rejected: " + c.errorMessage) << '\n';
    if (!result.accepted) {
        std::cerr << "Pair registration rejected: " << result.failureReason << '\n'; return 2;
    }
    writeBinaryPly(options.outputDirectory / "source_registered.ply", floatPoints(moved));
    auto merged = floatPoints(moved);
    merged.insert(merged.end(), targetCloud.begin(), targetCloud.end());
    writeBinaryPly(options.outputDirectory / "pair_merged.ply", voxelAverage(merged, 0.2));
    std::cout << std::setprecision(15) << "Accepted seed=" << result.selectedStepDeg
        << ", signed angle=" << result.fittedAngleDeg << " deg, t(mm)=" << result.transform.t
        << ", RMSE=" << result.verifiedRMSE << " mm, forward/backward overlap="
        << result.validation.forwardOverlap << '/' << result.validation.backwardOverlap
        << "\nR (row convention):\n" << result.transform.R
        << "\nColumn homogeneous transform:\n" << recon::columnHomogeneousMatrix(result.transform)
        << "\nOutput: " << options.outputDirectory.string() << '\n';
    return 0;
}
#endif

int runPhaseA(const ProgramOptions& options) {
    if (!fs::is_directory(options.inputRoot)) {
        throw std::runtime_error("Rotary input directory does not exist: " + options.inputRoot.string());
    }
    DepthCalibrationReader calibration(options.calibrationFile);
    const CameraCalibration camera = loadCameraCalibration(options.cameraFile, calibration.width(), calibration.height());
    std::vector<fs::path> groups;
    for (const auto& entry : fs::directory_iterator(options.inputRoot)) {
        if (!entry.is_directory()) continue;
        const std::string name = entry.path().filename().string();
        if (name.rfind("group_", 0) == 0 && !capture_completion::skipped(entry.path())) groups.push_back(entry.path());
    }
    std::sort(groups.begin(), groups.end(), [](const fs::path& a, const fs::path& b) {
        return a.filename().string() < b.filename().string();
    });
    if (options.oneGroup) {
        groups.erase(std::remove_if(groups.begin(), groups.end(), [&](const fs::path& path) {
            return path.filename().string() != *options.oneGroup;
        }), groups.end());
    }
    if (groups.empty()) throw std::runtime_error("No matching group_* directory found.");

    std::cout << "Rotary input: " << options.inputRoot.string() << "\n"
              << "Groups: " << groups.size() << ", image size: " << calibration.width() << " x " << calibration.height() << "\n"
              << "Depth range: " << options.multiviewDepthMinMM << " .. " << options.multiviewDepthMaxMM << " mm\n";
#if RECONSTRUCTION_HAS_PCL
    std::cout << "Point-cloud backend: PCL\n";
#else
    std::cout << "Point-cloud backend: OpenCV FLANN fallback (PCL unavailable)\n";
#endif
    for (std::size_t i = 0; i < groups.size(); ++i) {
        const std::string groupName = groups[i].filename().string();
        std::cout << "[" << (i + 1) << '/' << groups.size() << "] " << groupName << "\n";
        const fs::path validationDirectory = options.saveValidationData ?
            options.outputDirectory / "validation_data" / groupName : fs::path{};
        if (options.saveGroupImages) saveGroupImages(options.outputDirectory, groupName, groups[i]);
        DepthOptions depthOptions;
        ReconstructedGroup group = reconstructGroup(groups[i], calibration, camera,
            static_cast<float>(options.multiviewDepthMinMM), static_cast<float>(options.multiviewDepthMaxMM),
            validationDirectory, options.opticalQuality,
            options.saveGroupMaps ? options.outputDirectory / "group_maps" / groupName : fs::path{},
            depthOptions, configuredPointCloudOptions(options));
        if (options.saveGroupMaps) saveGroupMaps(options.outputDirectory, groupName, group);
        if (options.saveGroupPointClouds) {
            writeBinaryPly(options.outputDirectory / "group_pointclouds" /
                               (groupName + "_postprocessed_local.ply"), group.points);
        }
        std::cout << "  saved points: " << group.points.size() << "\n";
    }
    std::cout << "Stage A reconstruction complete. Output: " << options.outputDirectory.string() << "\n";
    return 0;
}

int runSingleFrame(const ProgramOptions& options) {
    if (!options.cancellationFile.empty() && fs::exists(options.cancellationFile))
        throw std::runtime_error("Single-frame reconstruction cancelled before start.");
    if (!options.oneGroup) {
        throw std::runtime_error("--single-frame requires --group group_001.");
    }
    const fs::path groupPath = options.inputRoot / *options.oneGroup;
    if (!fs::is_directory(groupPath)) {
        throw std::runtime_error("Single-frame input group does not exist: " + groupPath.string());
    }
    fs::create_directories(options.outputDirectory);
    DepthCalibrationReader calibration(options.calibrationFile);
    const CameraCalibration camera = loadCameraCalibration(options.cameraFile,
                                                            calibration.width(), calibration.height());

    // Single-frame mode uses its own camera-Z limits and shared point-cloud
    // postprocessing settings; only the depth-map stage remains disabled.
    DepthOptions depthOptions;
    depthOptions.enabled = false;
    PointCloudOptions pointOptions = configuredPointCloudOptions(options);
    const fs::path validationDirectory = options.saveValidationData
        ? options.outputDirectory / "validation_data" / *options.oneGroup : fs::path{};
    const auto started = std::chrono::steady_clock::now();
    if (options.saveGroupImages) saveGroupImages(options.outputDirectory, *options.oneGroup, groupPath);
    std::cout << "Single-frame input: " << fs::absolute(groupPath).string() << "\n"
              << "Image size: " << calibration.width() << " x " << calibration.height()
              << "; depth range: " << options.singleDepthMinMM << " .. " << options.singleDepthMaxMM << " mm\n"
              << "Depth-map postprocessing: disabled; optical-quality gate: "
              << (options.patternFrames==16?"T16 calibration rules":"disabled") << '\n';

    ReconstructedGroup group = reconstructGroup(groupPath, calibration, camera,
        static_cast<float>(options.singleDepthMinMM), static_cast<float>(options.singleDepthMaxMM),
        validationDirectory, false, {}, depthOptions, pointOptions);
    if (!options.cancellationFile.empty() && fs::exists(options.cancellationFile))
        throw std::runtime_error("Single-frame reconstruction cancelled after the current group; no PLY was written.");
    if (options.saveGroupMaps) saveGroupMaps(options.outputDirectory, *options.oneGroup, group);
    fs::path cloudFile;
    if (options.saveGroupPointClouds) {
        cloudFile = options.outputDirectory / "group_pointclouds" /
            (*options.oneGroup + "_single_frame_postprocessed.ply");
        writeBinaryPly(cloudFile, group.points);
    }

    double minDepth = std::numeric_limits<double>::infinity();
    double maxDepth = -std::numeric_limits<double>::infinity();
    for (int row = 0; row < group.depth.rows; ++row) {
        const auto* valid = group.depthValid.ptr<std::uint8_t>(row);
        const auto* depth = group.depth.ptr<float>(row);
        for (int col = 0; col < group.depth.cols; ++col) {
            if (valid[col] == 0 || !std::isfinite(depth[col])) continue;
            minDepth = std::min(minDepth, static_cast<double>(depth[col]));
            maxDepth = std::max(maxDepth, static_cast<double>(depth[col]));
        }
    }
    Eigen::Vector3d minimum = Eigen::Vector3d::Constant(std::numeric_limits<double>::infinity());
    Eigen::Vector3d maximum = Eigen::Vector3d::Constant(-std::numeric_limits<double>::infinity());
    for (const auto& point : group.points) {
        minimum = minimum.cwiseMin(Eigen::Vector3d(point.x, point.y, point.z));
        maximum = maximum.cwiseMax(Eigen::Vector3d(point.x, point.y, point.z));
    }

    const fs::path summaryFile = options.outputDirectory / "single_frame_summary.json";
    std::ofstream summary(summaryFile);
    if (!summary) throw std::runtime_error("Could not create single-frame summary: " + summaryFile.string());
    summary << std::setprecision(12)
        << "{\n"
        << "  \"mode\": \"single_frame\",\n"
        << "  \"group\": " << jsonString(*options.oneGroup) << ",\n"
        << "  \"inputDirectory\": " << jsonString(fs::absolute(groupPath).string()) << ",\n"
        << "  \"coordinateUnits\": \"mm\",\n"
        << "  \"coordinateSystem\": \"camera XYZ; Z is optical-axis depth\",\n"
        << "  \"imageSizeWH\": [" << calibration.width() << ", " << calibration.height() << "],\n"
        << "  \"phaseValidPixels\": " << cv::countNonZero(group.phaseValid) << ",\n"
        << "  \"depthValidPixels\": " << cv::countNonZero(group.depthValid) << ",\n"
        << "  \"depthRangeMM\": [" << minDepth << ", " << maxDepth << "],\n"
        << "  \"rawPointCount\": " << group.pointStats.inputPoints << ",\n"
        << "  \"voxelPointCount\": " << group.pointStats.outputPoints +
               group.pointStats.removedByStatisticalFilter << ",\n"
        << "  \"finalPointCount\": " << group.points.size() << ",\n"
        << "  \"pointBoundsMM\": {\"min\": [" << minimum.x() << ", " << minimum.y() << ", " << minimum.z()
        << "], \"max\": [" << maximum.x() << ", " << maximum.y() << ", " << maximum.z() << "]},\n"
        << "  \"parameters\": {\"minModulation\": 8, \"minContrast\": 20, \"grayConfidence\": 0.05,"
        << " \"grayBoundaryRecovery\": true, \"recoveryPhaseGuardRad\": 0.05, \"removeSaturated\": true,"
        << " \"saturationValue\": 245, \"minDepthMM\": " << options.singleDepthMinMM
        << ", \"maxDepthMM\": " << options.singleDepthMaxMM
        << ", \"depthPostprocess\": false, \"voxelSizeMM\": " << options.postprocessVoxelMM
        << ", \"statisticalFilter\": " << (options.statisticalFilter ? "true" : "false")
        << ", \"statisticalNeighbors\": " << options.statisticalNeighbors
        << ", \"statisticalStdMultiplier\": " << options.statisticalStdMultiplier
        << ", \"opticalQualityGate\": " << (options.patternFrames==16?"true":"false")
        << ", \"patternFrames\": " << options.patternFrames << "},\n"
        << "  \"elapsedSeconds\": "
        << std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count() << ",\n"
        << "  \"pointCloudFile\": " << jsonString(cloudFile.empty() ? std::string{} : fs::absolute(cloudFile).string())
        << ",\n  \"summaryFile\": " << jsonString(fs::absolute(summaryFile).string()) << "\n}\n";
    if (!summary) throw std::runtime_error("Failed writing single-frame summary.");

    std::cout << "Single-frame reconstruction complete: phase=" << cv::countNonZero(group.phaseValid)
              << ", depth=" << cv::countNonZero(group.depthValid)
              << ", points=" << group.pointStats.inputPoints << " -> " << group.points.size()
              << ", depth range=" << minDepth << ".." << maxDepth << " mm\n"
              << "Summary: " << fs::absolute(summaryFile).string() << "\n";
    if (!cloudFile.empty()) std::cout << "Point cloud: " << fs::absolute(cloudFile).string() << "\n";
    return 0;
}

struct PipelineJob { int id = 0; fs::path folder; };

int pipelineGroupId(const fs::path& folder) {
    const std::string name = folder.filename().string();
    if (name.rfind("group_", 0) != 0) return 0;
    try {
        std::size_t used = 0;
        const int id = std::stoi(name.substr(6), &used);
        return used == name.size() - 6 && id > 0 ? id : 0;
    } catch (...) { return 0; }
}

struct PipelineRecord {
    fs::path folder;
    std::string state = "Waiting", reason, cloudFile;
    std::size_t phasePixels = 0, depthPixels = 0, rawPoints = 0, points = 0;
    double queuedSeconds = -1, startSeconds = -1, endSeconds = -1;
    double registrationStartSeconds = -1, registrationEndSeconds = -1;
};

int runPipeline(const ProgramOptions& options) {
    if (options.singleFrame && !options.oneGroup)
        throw std::runtime_error("Pipeline single-frame mode requires --group group_XXX.");
    if (options.oneGroup && pipelineGroupId(fs::path(*options.oneGroup)) <= 0)
        throw std::runtime_error("Pipeline --group must be a group_<positive integer> folder name.");
    if (options.oneGroup && fs::path(*options.oneGroup).filename().string() != *options.oneGroup)
        throw std::runtime_error("Pipeline --group must be a folder name, not a path.");
#if !RECONSTRUCTION_HAS_PCL
    if (options.pipelineFullScan) throw std::runtime_error("Pipeline full scan requires PCL.");
#endif
    if (fs::exists(options.outputDirectory) && (!fs::is_directory(options.outputDirectory) ||
        !fs::is_empty(options.outputDirectory)))
        throw std::runtime_error("Pipeline requires a new or empty output directory; previous results are preserved.");
    fs::create_directories(options.outputDirectory);
    const fs::path internalCacheRoot = options.outputDirectory / ".pipeline_cache";
    const bool depthMapsNeededForFusion = options.pipelineFullScan &&
        (options.strictMultiviewFilter || options.trustedMultiviewFilter || options.t16Visibility);
    const bool saveDepthMapsForPipeline = options.saveGroupMaps || depthMapsNeededForFusion;
    const fs::path pipelineMapsRoot = options.saveGroupMaps ? options.outputDirectory : internalCacheRoot;
    const fs::path pipelineCloudDirectory = options.saveGroupPointClouds ?
        options.outputDirectory / "group_pointclouds" :
        options.pipelineFullScan ? internalCacheRoot / "group_pointclouds" :
                                   options.outputDirectory / "group_pointclouds";
    std::vector<PipelineRecord> records;
    const int count = options.oneGroup ? 1 : options.expectedGroups;
    for (int id = 1; id <= count; ++id) {
        std::ostringstream name;
        if (options.oneGroup) name << *options.oneGroup;
        else name << "group_" << std::setw(3) << std::setfill('0') << id;
        PipelineRecord record; record.folder = options.inputRoot / name.str();
        records.push_back(std::move(record));
    }
    const auto started = std::chrono::steady_clock::now();
    const auto seconds = [&] { return std::chrono::duration<double>(std::chrono::steady_clock::now()-started).count(); };
    std::ofstream events(options.outputDirectory / "pipeline_events.csv");
    if (!events) throw std::runtime_error("Cannot create pipeline_events.csv.");
    events << "seconds,group,status,reason\n" << std::flush;
    std::mutex recordsMutex;
    std::condition_variable registrationReady;
    bool registrationInputClosed = false;
    bool incrementalRegistrationEnabled = false;
    double incrementalStartSeconds = -1, incrementalEndSeconds = -1;
    std::size_t reconstructedAtRegistrationStart = 0;
    std::vector<int> incrementalSnapshots;
    std::string incrementalFailure;
#if RECONSTRUCTION_HAS_PCL
    std::unique_ptr<recon::ScanResult> incrementalScanResult;
#endif
    std::string workerFailure, producerFailure;
    const auto logEvent = [&](const PipelineRecord& record, const char* state, const std::string& reason = std::string{}) {
        // Caller holds recordsMutex; one writer at a time, immediate flush.
        events << std::setprecision(12) << seconds() << ',' << pipelineCsvQuote(record.folder.filename().string())
            << ',' << state << ',' << pipelineCsvQuote(reason) << '\n' << std::flush;
        if (!events) throw std::runtime_error("Failed writing pipeline event log.");
        std::cout << "[Pipeline] " << record.folder.filename().string() << ": " << state
            << (reason.empty() ? "" : "; " + reason) << std::endl;
    };
    const auto transition = [&](PipelineRecord& record, const char* state, const std::string& reason = std::string{}) {
        record.state = state; record.reason = reason;
        logEvent(record, state, reason);
    };
    const auto report = [&](bool finalized, int exitCode, int fusionExit) {
        // Called before worker startup or after joining, so records are stable.
        std::size_t succeeded = 0, skipped = 0;
        for (const auto& r : records) {
            succeeded += r.state == "Reconstructed";
            skipped += r.state == "Skipped";
        }
        std::ofstream csv(options.outputDirectory / "pipeline_status.csv");
        std::ofstream json(options.outputDirectory / "pipeline_run.json");
        if (!csv || !json) throw std::runtime_error("Cannot create pipeline reports.");
        csv << std::setprecision(12) << "group,status,reason,phase_pixels,depth_pixels,raw_points,points,queued_seconds,start_seconds,end_seconds,cloud_file\n";
        json << std::setprecision(12) << "{\n  \"finalized\": " << (finalized ? "true" : "false")
            << ",\n  \"complete\": " << (finalized && exitCode == 0 ? "true" : "false")
            << ",\n  \"exitCode\": " << exitCode << ",\n  \"fusionExitCode\": " << fusionExit
            << ",\n  \"failureReason\": " << jsonString(!workerFailure.empty()?workerFailure:producerFailure)
            << ",\n  \"captureStatusFile\": " << jsonString(options.captureStatusFile.empty()?"":fs::absolute(options.captureStatusFile).string())
            << ",\n  \"input\": " << jsonString(fs::absolute(options.inputRoot).string())
            << ",\n  \"calibration\": " << jsonString(fs::absolute(options.calibrationFile).string())
            << ",\n  \"camera\": " << jsonString(fs::absolute(options.cameraFile).string())
            << ",\n  \"parameters\": {\"singleFrame\": " << (options.singleFrame ? "true" : "false")
            << ", \"immutableReplay\": " << (options.pipelineExisting ? "true" : "false")
            << ", \"fuseAfterDrain\": " << (options.pipelineFullScan ? "true" : "false")
            << ", \"queueCapacity\": 2, \"workers\": 1, \"pollMs\": " << options.pipelinePollMs
            << ", \"timeoutSec\": " << options.pipelineTimeoutSec << ", \"depthRangeMM\": ["
            << (options.singleFrame ? options.singleDepthMinMM : options.multiviewDepthMinMM) << ','
            << (options.singleFrame ? options.singleDepthMaxMM : options.multiviewDepthMaxMM) << "], \"opticalQuality\": "
            << (options.patternFrames==16 || (!options.singleFrame && options.opticalQuality) ? "true" : "false")
            << ", \"saveGroupImages\": " << (options.saveGroupImages ? "true" : "false")
            << ", \"saveGroupMaps\": " << (options.saveGroupMaps ? "true" : "false")
            << ", \"saveGroupPointClouds\": " << (options.saveGroupPointClouds ? "true" : "false")
            << ", \"groupImagesDirectory\": " << jsonString(options.saveGroupImages ?
                fs::absolute(options.outputDirectory / "group_images").string() : "")
            << ", \"depthPostprocess\": " << (!options.singleFrame && options.patternFrames!=16 ? "true" : "false")
            << ", \"patternFrames\": " << options.patternFrames
            << ", \"postprocessVoxelMM\": " << options.postprocessVoxelMM
            << ", \"statisticalFilter\": " << (options.statisticalFilter ? "true" : "false")
            << ", \"statisticalNeighbors\": " << options.statisticalNeighbors
            << ", \"statisticalStdMultiplier\": " << options.statisticalStdMultiplier
            << ", \"icpVoxelMM\": " << options.icpVoxelMM
            << ", \"minOverlap\": " << options.minRegistrationOverlap
            << ", \"maxRMSE\": " << options.maxRegistrationRMSE
            << ", \"candidateThreads\": " << options.candidateThreads
            << ", \"registrationMode\": " << jsonString(options.registrationMode.empty() ? "auto" : options.registrationMode)
            << ", \"finalFusionVoxelMM\": " << options.finalFusionVoxelMM
            << ", \"finalStatisticalFilter\": " << (options.finalStatisticalFilter ? "true" : "false")
            << ", \"saveRegistrationDiagnostics\": " << (options.saveRegistrationDiagnostics ? "true" : "false") << "},"
            << "\n  \"incrementalRegistration\": {\"enabled\": "
            << (incrementalRegistrationEnabled ? "true" : "false")
            << ", \"triggerAfterGroups\": 3, \"startSeconds\": " << incrementalStartSeconds
            << ", \"endSeconds\": " << incrementalEndSeconds
            << ", \"reconstructedAtStart\": " << reconstructedAtRegistrationStart
            << ", \"failureReason\": " << jsonString(incrementalFailure)
            << ", \"snapshots\": [";
        for (std::size_t i = 0; i < incrementalSnapshots.size(); ++i) {
            if (i) json << ',';
            json << incrementalSnapshots[i];
        }
        json << "]},"
            << "\n  \"expected\": " << records.size() << ", \"reconstructed\": " << succeeded
            << ", \"skipped\": " << skipped
            << ", \"captureComplete\": " << (succeeded == records.size() ? "true" : "false")
            << ", \"elapsedSeconds\": " << seconds() << ",\n  \"groups\": [";
        for (std::size_t i=0;i<records.size();++i) {
            const auto& r=records[i];
            csv << pipelineCsvQuote(r.folder.filename().string()) << ',' << r.state << ',' << pipelineCsvQuote(r.reason)
                << ',' << r.phasePixels << ',' << r.depthPixels << ',' << r.rawPoints << ',' << r.points
                << ',' << r.queuedSeconds << ',' << r.startSeconds << ',' << r.endSeconds << ',' << pipelineCsvQuote(r.cloudFile) << '\n';
            if (i) json << ',';
            json << "\n    {\"group\": " << jsonString(r.folder.filename().string()) << ", \"status\": " << jsonString(r.state)
                << ", \"reason\": " << jsonString(r.reason) << ", \"points\": " << r.points
                << ", \"phasePixels\": " << r.phasePixels << ", \"depthPixels\": " << r.depthPixels
                << ", \"rawPoints\": " << r.rawPoints << ", \"queuedSeconds\": " << r.queuedSeconds
                << ", \"startSeconds\": " << r.startSeconds << ", \"endSeconds\": " << r.endSeconds
                << ", \"registrationStartSeconds\": " << r.registrationStartSeconds
                << ", \"registrationEndSeconds\": " << r.registrationEndSeconds
                << ", \"cloudFile\": " << jsonString(r.cloudFile) << '}';
        }
        json << "\n  ]\n}\n";
        if (!csv || !json) throw std::runtime_error("Failed writing pipeline reports.");
    };
    report(false, -1, -1);
    PipelineQueue<std::size_t> queue(2);
    std::atomic<bool> workerFailed{false};
    std::atomic<bool> stopRequested{false};
    const auto cancellationRequested = [&] {
        if (stopRequested.load(std::memory_order_relaxed)) return true;
        if (fs::exists(options.outputDirectory/"pipeline.cancel") ||
            (!options.cancellationFile.empty() && fs::exists(options.cancellationFile))) {
            stopRequested.store(true,std::memory_order_relaxed);
            return true;
        }
        return false;
    };
    std::thread worker([&] {
        try {
            // Only this worker accesses HDF5: no thread-safe HDF5 build required.
            DepthCalibrationReader calibration(options.calibrationFile);
            const CameraCalibration camera = loadCameraCalibration(options.cameraFile, calibration.width(), calibration.height());
            {
                std::ofstream ready(options.outputDirectory / "pipeline.ready");
                ready << "calibration_loaded\n";
                ready.close();
                if (!ready) throw std::runtime_error("Cannot publish pipeline readiness.");
            }
            std::size_t index = 0;
            while (queue.pop(index)) {
                if (cancellationRequested()) { queue.close(true); break; }
                auto& record = records[index];
                try {
                    {
                        std::lock_guard<std::mutex> lock(recordsMutex);
                        record.startSeconds=seconds(); transition(record,"Reconstructing");
                    }
                    const auto before=capture_completion::snapshot(record.folder, reconstructionFrames);
                    if (before.empty() || (!options.pipelineExisting && !capture_completion::ready(record.folder,before, reconstructionFrames)))
                        throw std::runtime_error("Input completion manifest changed after enqueue.");
                    const auto name=record.folder.filename().string();
                    if (options.saveGroupImages) saveGroupImages(options.outputDirectory,name,record.folder);
                    const auto validation=options.saveValidationData ? options.outputDirectory/"validation_data"/name : fs::path{};
                    const auto quality=saveDepthMapsForPipeline && !options.singleFrame ?
                        pipelineMapsRoot/"group_maps"/name : fs::path{};
                    DepthOptions depthOptions; depthOptions.enabled=!options.singleFrame;
                    const double minDepthMM = options.singleFrame ? options.singleDepthMinMM : options.multiviewDepthMinMM;
                    const double maxDepthMM = options.singleFrame ? options.singleDepthMaxMM : options.multiviewDepthMaxMM;
                    auto group=reconstructGroup(record.folder,calibration,camera,static_cast<float>(minDepthMM),
                        static_cast<float>(maxDepthMM),validation,!options.singleFrame && options.opticalQuality,
                        quality,depthOptions,configuredPointCloudOptions(options));
                    if (cancellationRequested()) throw std::runtime_error("Reconstruction cancelled by stop request");
                    if (capture_completion::snapshot(record.folder, reconstructionFrames)!=before)
                        throw std::runtime_error("Input images changed during reconstruction; published groups must be immutable.");
                    if (group.points.empty()) throw std::runtime_error("Reconstruction produced no valid points.");
                    if (saveDepthMapsForPipeline) saveGroupMaps(pipelineMapsRoot,name,group);
                    fs::path cloud;
                    if (options.saveGroupPointClouds || options.pipelineFullScan) {
                        cloud=pipelineCloudDirectory/(name+(options.singleFrame?
                            "_single_frame_postprocessed.ply":"_postprocessed_local.ply"));
                        writeBinaryPly(cloud,group.points);
                    }
                    std::lock_guard<std::mutex> lock(recordsMutex);
                    record.phasePixels=static_cast<std::size_t>(cv::countNonZero(group.phaseValid));
                    record.depthPixels=static_cast<std::size_t>(cv::countNonZero(group.depthValid));
                    record.rawPoints=group.pointStats.inputPoints; record.points=group.points.size();
                    record.cloudFile=!options.saveGroupPointClouds || cloud.empty()?"":fs::absolute(cloud).string();
                    record.endSeconds=seconds(); transition(record,"Reconstructed");
                    registrationReady.notify_all();
                } catch (const std::exception& error) {
                    std::lock_guard<std::mutex> lock(recordsMutex);
                    const bool stopped=cancellationRequested();
                    record.endSeconds=seconds(); transition(record,stopped?"Cancelled":"Failed",error.what());
                    if (stopped) queue.close(true);
                    registrationReady.notify_all();
                }
            }
        } catch (const std::exception& error) {
            workerFailure=error.what(); workerFailed=true; queue.close(true);
        } catch (...) {
            workerFailure="Unknown worker exception"; workerFailed=true; queue.close(true);
        }
    });

#if RECONSTRUCTION_HAS_PCL
    std::thread incrementalRegistrationWorker;
    if (options.pipelineFullScan) {
        incrementalRegistrationWorker = std::thread([&] {
            int activeRegistrationId = 0;
            try {
                std::size_t nextGroup = 0;
                std::map<int, CapturePoseMetadata> schedule;
                recon::ScanOptions registrationOptions;
                registrationOptions.registration.cancellationRequested = cancellationRequested;
                recon::ScanResult scan;
                const fs::path liveDirectory = options.outputDirectory / "incremental_registration";
                bool initialized = false;
                const auto reportIncrementalState = [&](const recon::ScanResult& current,
                                                         std::size_t firstEvent,
                                                         std::size_t firstAttempt) {
                    for (std::size_t i = firstAttempt; i < current.attempts.size(); ++i) {
                        const auto& attempt = current.attempts[i];
                        if (options.saveRegistrationDiagnostics) {
                            std::ostringstream file;
                            file << std::setw(4) << std::setfill('0') << i << "_group_"
                                << attempt.sourceId << "_vs_" << attempt.referenceId;
                            saveRegistrationDiagnostics(liveDirectory / "attempts" / file.str(), attempt.result);
                        }
                        std::cout << "[Incremental ICP] " << (attempt.backtracking ? "Backtrack " : "Register ")
                            << attempt.sourceId << " -> " << attempt.referenceId
                            << ": accepted=" << attempt.result.accepted;
                        if (attempt.result.accepted)
                            std::cout << ", angle=" << attempt.result.fittedAngleDeg
                                << ", RMSE=" << attempt.result.verifiedRMSE
                                << ", overlap=" << attempt.result.validation.overlap;
                        else std::cout << ", reason=" << attempt.result.failureReason;
                        std::cout << ", seconds=" << attempt.elapsedSeconds << std::endl;
                    }
                    for (std::size_t i = firstEvent; i < current.events.size(); ++i) {
                        const auto& event = current.events[i];
                        std::cout << "Incremental state group_" << event.groupId << ": "
                            << recon::statusName(event.from) << " -> " << recon::statusName(event.to)
                            << "; " << event.reason << std::endl;
                    }
                };
                const auto saveIncrementalSnapshot = [&](const recon::ScanResult& current) {
                    recon::checkRegistrationCancellation(cancellationRequested);
                    ScanOutput snapshot;
                    snapshot.elapsedSeconds = seconds();
                    auto merged = mergeRegisteredGroups(current);
                    if (!merged.empty()) {
                        const double previewVoxel = std::max(0.5, options.finalFusionVoxelMM);
                        auto cloud = voxelAverage(merged, previewVoxel);
                        snapshot.finalPly = liveDirectory / "rotary_icp_live.ply";
                        const fs::path temporary = liveDirectory / "rotary_icp_live.ply.tmp";
                        writeBinaryPly(temporary, cloud);
                        std::error_code publishError;
                        fs::remove(snapshot.finalPly, publishError);
                        publishError.clear();
                        fs::rename(temporary, snapshot.finalPly, publishError);
                        if (publishError) {
                            fs::remove(temporary);
                            throw std::runtime_error("Failed to publish incremental live preview: " + publishError.message());
                        }
                        snapshot.written = true;
                        snapshot.fusionInputPoints = merged.size();
                        snapshot.finalPoints = cloud.size();
                        const auto points = registrationPoints(cloud);
                        snapshot.minimum = points.colwise().minCoeff();
                        snapshot.maximum = points.colwise().maxCoeff();
                    }
                    fs::create_directories(liveDirectory);
                    saveScanReports(current, options, snapshot, liveDirectory);
                    if (incrementalSnapshots.empty() || incrementalSnapshots.back() != static_cast<int>(current.groups.size()))
                        incrementalSnapshots.push_back(static_cast<int>(current.groups.size()));
                    std::cout << "[Incremental ICP] processed " << current.groups.size() << '/'
                        << records.size() << ", registered " << current.registeredCount
                        << ", pending " << std::count_if(current.groups.begin(), current.groups.end(),
                            [](const recon::ScanGroup& group) { return group.status == recon::GroupStatus::Pending; })
                        << ", output=" << fs::absolute(liveDirectory / "rotary_icp_live.ply").string()
                        << std::endl;
                };

                for (;;) {
                    std::string state, reason;
                    fs::path localCloud;
                    int id = 0;
                    bool closed = false;
                    std::size_t reconstructedReady = 0;
                    {
                        std::unique_lock<std::mutex> lock(recordsMutex);
                        if (!registrationReady.wait_for(lock,std::chrono::milliseconds(100), [&] {
                            if (cancellationRequested()) return true;
                            if (!initialized) {
                                const auto readyCount = std::count_if(records.begin(), records.end(),
                                    [](const PipelineRecord& record) { return record.state == "Reconstructed"; });
                                return readyCount >= 3 || registrationInputClosed;
                            }
                            if (nextGroup >= records.size()) return registrationInputClosed;
                            const auto& candidate = records[nextGroup].state;
                            return candidate == "Reconstructed" || candidate == "Failed" ||
                                candidate == "Cancelled" || candidate == "TimedOut" || candidate == "Skipped" || registrationInputClosed;
                        })) continue;
                        recon::checkRegistrationCancellation(cancellationRequested);
                        closed = registrationInputClosed;
                        reconstructedReady = static_cast<std::size_t>(std::count_if(records.begin(), records.end(),
                            [](const PipelineRecord& record) { return record.state == "Reconstructed"; }));
                        if (nextGroup >= records.size()) {
                            if (closed) break;
                            continue;
                        }
                        const auto& record = records[nextGroup];
                        if (record.state != "Reconstructed" && record.state != "Failed" &&
                            record.state != "Cancelled" && record.state != "TimedOut" && record.state != "Skipped") {
                            if (closed) {
                                state = record.state;
                                reason = "Group did not reach a reconstruction terminal state";
                            } else continue;
                        } else {
                            state = record.state;
                            reason = record.reason;
                        }
                        id = static_cast<int>(nextGroup + 1);
                        localCloud = pipelineCloudDirectory /
                            (record.folder.filename().string() + "_postprocessed_local.ply");
                        ++nextGroup;
                    }

                    if (state == "Skipped") {
                        std::cout << "[Incremental ICP] group_" << id << " skipped; " << reason << std::endl;
                        continue; // Preserve original IDs/poses; do not create an empty failed scan group.
                    }

                    if (!initialized) {
                        if (reconstructedReady < 3) {
                            std::cout << "[Incremental ICP] skipped: only " << reconstructedReady
                                << " groups reconstructed before the queue ended; final ICP remains enabled."
                                << std::endl;
                            return;
                        }
                        schedule = loadCaptureSchedule(options.inputRoot);
                        if (schedule.size() < records.size()) {
                            incrementalFailure = "Live ICP requires a complete capture_schedule.csv; final ICP will run after queue drain";
                            std::cerr << "[Incremental ICP] disabled: " << incrementalFailure << std::endl;
                            return;
                        }
                        registrationOptions.nominalStepDeg = capturePanStepDeg(schedule);
                        registrationOptions.nearestAcceptedReference = !options.exhaustiveReferences;
                        registrationOptions.usePoseMetadata = true;
                        registrationOptions.estimateRotationAxis = false;
                        registrationOptions.registration.mode = options.registrationMode.empty() ?
                            recon::RegistrationMode::FreePointToPlane : selectedMode(options, true);
                        if (options.registrationMode.empty() || options.registrationMode == "free")
                            registrationOptions.registration.enforceAxisConsistency = false;
                        registrationOptions.registration.candidateThreads = options.candidateThreads;
                        registrationOptions.registration.quality.minimumAcceptanceOverlap = options.minRegistrationOverlap;
                        registrationOptions.registration.quality.maxRMSE = options.maxRegistrationRMSE;
                        if (options.rotationAxis) registrationOptions.registration.axis = *options.rotationAxis;
                        initialized = true;
                        incrementalRegistrationEnabled = true;
                        incrementalStartSeconds = seconds();
                        reconstructedAtRegistrationStart = reconstructedReady;
                        std::cout << "[Incremental ICP] enabled after 3 groups are reconstructed; registrations run while acquisition/reconstruction continues."
                            << std::endl;
                    }

                    recon::ScanGroup group;
                    group.id = id;
                    group.name = std::string("group_") + (id < 100 ? id < 10 ? "00" : "0" : "") + std::to_string(id);
                    if (state == "Reconstructed") {
                        try {
                            if (options.saveGroupPointClouds)
                                group.localFile = fs::absolute(localCloud).string();
                            const auto cloud = readLocalPly(localCloud);
                            group.localPoints = registrationPoints(cloud);
                            group.icpPoints = registrationPoints(voxelAverage(cloud, options.icpVoxelMM));
                        } catch (const std::exception& error) {
                            group.status = recon::GroupStatus::Failed;
                            group.failureReason = std::string("Incremental local-cloud load failed: ") + error.what();
                        }
                    } else {
                        group.status = recon::GroupStatus::Failed;
                        group.failureReason = reason.empty() ? "Local reconstruction did not succeed" : reason;
                    }
                    const auto pose = schedule.find(id);
                    if (pose != schedule.end()) applyCapturePoseMetadata(group, pose->second, registrationOptions.nominalStepDeg);
                    if (options.saveCoarsePointClouds && group.localPoints.rows()) {
                        const auto anchor=std::find_if(scan.groups.begin(),scan.groups.end(),
                            [](const recon::ScanGroup& g){return g.localPoints.rows()>0;});
                        saveCoarseCloud(group,anchor==scan.groups.end()?group:*anchor,options);
                        std::lock_guard<std::mutex> lock(recordsMutex);
                        records[id-1].cloudFile=fs::absolute(coarseCloudFile(options,group)).string();
                    }
                    const std::size_t firstEvent = scan.events.size();
                    const std::size_t firstAttempt = scan.attempts.size();
                    {
                        std::lock_guard<std::mutex> lock(recordsMutex);
                        recon::checkRegistrationCancellation(cancellationRequested);
                        activeRegistrationId = id;
                        records[id - 1].registrationStartSeconds = seconds();
                        logEvent(records[id - 1], "ICPStarted");
                    }
                    recon::registerScanGroup(scan, std::move(group), registrationOptions);
                    recon::checkRegistrationCancellation(cancellationRequested);
                    {
                        std::lock_guard<std::mutex> lock(recordsMutex);
                        records[id - 1].registrationEndSeconds = seconds();
                        logEvent(records[id - 1], "ICPFinished");
                        activeRegistrationId = 0;
                    }
                    reportIncrementalState(scan, firstEvent, firstAttempt);
                    recon::checkRegistrationCancellation(cancellationRequested);
                    saveIncrementalSnapshot(scan);
                }

                if (initialized && !scan.groups.empty()) {
                    recon::checkRegistrationCancellation(cancellationRequested);
                    const std::size_t firstEvent = scan.events.size();
                    recon::finalizeIncrementalScan(scan, registrationOptions);
                    reportIncrementalState(scan, firstEvent, scan.attempts.size());
                    if (options.exhaustiveReferences && scan.complete) {
                        scan.poseRefinement = recon::refineGlobalPoses(scan);
                        std::cout << "[Incremental ICP] global pose refinement: "
                            << (scan.poseRefinement.applied ? "applied" : "preserved")
                            << "; " << scan.poseRefinement.reason << std::endl;
                    }
                    saveIncrementalSnapshot(scan);
                    incrementalScanResult = std::make_unique<recon::ScanResult>(std::move(scan));
                    incrementalEndSeconds = seconds();
                }
            } catch (const recon::RegistrationCancelled& error) {
                incrementalFailure = error.what();
                std::lock_guard<std::mutex> lock(recordsMutex);
                incrementalEndSeconds = seconds();
                if (activeRegistrationId > 0) {
                    records[activeRegistrationId-1].registrationEndSeconds = incrementalEndSeconds;
                    logEvent(records[activeRegistrationId-1],"ICPCancelled",incrementalFailure);
                }
                std::cout << "[Incremental ICP] cancelled; remaining groups and final fusion skipped." << std::endl;
            } catch (const std::exception& error) {
                incrementalFailure = error.what();
                std::cerr << "[Incremental ICP] failed: " << incrementalFailure
                    << "; final ICP will run after queue drain" << std::endl;
            } catch (...) {
                incrementalFailure = "Unknown incremental registration failure";
                std::cerr << "[Incremental ICP] failed: " << incrementalFailure
                    << "; final ICP will run after queue drain" << std::endl;
            }
        });
    }
#endif
    std::vector<bool> enqueued(records.size(),false);
    std::vector<capture_completion::Snapshot> previous(records.size());
    std::size_t published=0;
    bool producerExitObserved=false;
    try {
        while (!workerFailed) {
            if (cancellationRequested()) { producerFailure="Online run cancelled by cooperative stop request"; break; }
            for (std::size_t i=0;i<records.size() && !workerFailed;++i) {
                if (cancellationRequested()) break;
                if (enqueued[i]) continue;
                std::string skipReason;
                if (capture_completion::skipped(records[i].folder, &skipReason)) {
                    {
                        std::lock_guard<std::mutex> lock(recordsMutex);
                        transition(records[i],"Skipped",skipReason);
                    }
                    enqueued[i]=true; ++published;
                    registrationReady.notify_all();
                    continue;
                }
                const auto current=capture_completion::snapshot(records[i].folder, reconstructionFrames);
                const bool ready=!current.empty() && (options.pipelineExisting ? current==previous[i] :
                    capture_completion::ready(records[i].folder,current, reconstructionFrames));
                previous[i]=current;
                if (!ready) continue;
                {
                    std::lock_guard<std::mutex> lock(recordsMutex);
                    records[i].queuedSeconds=seconds(); transition(records[i],"Queued");
                }
                if (!queue.push(i,cancellationRequested)) break;
                enqueued[i]=true; ++published;
            }
            if (cancellationRequested()) {
                producerFailure="Online run cancelled by cooperative stop request";
                break;
            }
            if (!options.captureStatusFile.empty()) {
                std::ifstream producer(options.captureStatusFile);
                int code=0;
                if (producer >> code) {
                    if (code!=0) producerFailure="Capture process failed with exit code "+std::to_string(code);
                    if (code!=0 || published==records.size()) break;
                    // Rescan once: the last manifest may have appeared after
                    // this iteration's snapshot and before reading exit status.
                    if (producerExitObserved) {
                        producerFailure="Capture ended before all expected groups were published";
                        break;
                    }
                    producerExitObserved=true;
                    continue;
                }
            } else if (published==records.size()) break;
            if (workerFailed) break;
            if (seconds()>=options.pipelineTimeoutSec) {
                if (!options.captureStatusFile.empty()) producerFailure="Acquisition deadline exceeded while waiting for capture completion";
                break;
            }
            queue.waitClosed(std::chrono::milliseconds(options.pipelinePollMs));
        }
        // A timeout still drains completed work; an explicit stop discards it.
        queue.close(cancellationRequested());
    } catch (const std::exception& error) {
        producerFailure=error.what(); queue.close(true);
    } catch (...) {
        producerFailure="Unknown producer exception"; queue.close(true);
    }
    worker.join(); // Every path joins before touching final reports or starting ICP.
    if (cancellationRequested() && producerFailure.empty())
        producerFailure="Online run cancelled";
    std::size_t succeeded=0, skipped=0;
    {
        std::lock_guard<std::mutex> lock(recordsMutex);
        for (auto& record:records) {
            if (record.state=="Waiting" || record.state=="Queued") {
                const std::string reason=workerFailed?workerFailure:!producerFailure.empty()?producerFailure:
                    "Acquisition deadline exceeded: missing images or valid capture.ready manifest";
                transition(record,workerFailed || !producerFailure.empty()?"Cancelled":"TimedOut",reason);
            }
            succeeded+=record.state=="Reconstructed";
            skipped+=record.state=="Skipped";
        }
    }
#if RECONSTRUCTION_HAS_PCL
    if (options.pipelineFullScan) {
        {
            std::lock_guard<std::mutex> lock(recordsMutex);
            registrationInputClosed = true;
        }
        registrationReady.notify_all();
        if (incrementalRegistrationWorker.joinable()) incrementalRegistrationWorker.join();
    }
#endif
    int result=workerFailed || !producerFailure.empty()?1:
        succeeded>0 && succeeded+skipped==records.size()?0:2;
    int fusionExit=-1;
    report(false,result,fusionExit);
    if (cancellationRequested()) { producerFailure="Online run cancelled"; result=1; }
    if (!workerFailed && producerFailure.empty() && succeeded>0 && options.pipelineFullScan) {
#if RECONSTRUCTION_HAS_PCL
        if (incrementalScanResult) {
            ProgramOptions merge = options;
            merge.pipeline = false;
            merge.fullScan = true;
            merge.reportInputDirectory = options.inputRoot;
            merge.reportInputMode = "online_incremental_registration";
            std::cout << "[Pipeline] queue drained; final fusion reuses the already accepted incremental ICP poses." << std::endl;
            try {
                fusionExit = writeFinalFusionFromScan(*incrementalScanResult, merge, options.inputRoot,
                    pipelineMapsRoot, options.outputDirectory, seconds());
                result = fusionExit;
            } catch (const std::exception& error) {
                producerFailure = std::string("Fusion failed: ") + error.what();
                result = 1;
                fusionExit = 1;
            }
        } else {
            ProgramOptions merge=options; merge.pipeline=false; merge.fullScan=true;
            merge.localCloudDirectory=pipelineCloudDirectory;
            merge.mapsDirectory=pipelineMapsRoot/"group_maps";
            merge.reportInputDirectory=options.inputRoot;
            merge.reportInputMode="online_pipeline_images";
            std::cout << "[Pipeline] incremental ICP was unavailable; running the normal post-queue registration." << std::endl;
            try { fusionExit=runFullScan(merge); result=fusionExit; }
            catch (const std::exception& error) {
                producerFailure=std::string("Fusion failed: ")+error.what(); result=1; fusionExit=1;
            }
        }
#endif
    }
    if (result==0 && succeeded+skipped<records.size()) result=2;
    if (fs::exists(internalCacheRoot)) {
        std::error_code cleanupError;
        fs::remove_all(internalCacheRoot, cleanupError);
        if (cleanupError) {
            std::cerr << "[Pipeline] Could not remove temporary artifact cache "
                      << internalCacheRoot.string() << ": " << cleanupError.message() << std::endl;
        }
    }
    report(true,result,fusionExit);
    if (!workerFailure.empty()) std::cerr << "Pipeline worker failed: " << workerFailure << std::endl;
    if (!producerFailure.empty()) std::cerr << producerFailure << std::endl;
    std::cout << "[Pipeline] reconstructed " << succeeded << '/' << records.size()
        << "; skipped=" << skipped
        << "; exit=" << result << "; report=" << fs::absolute(options.outputDirectory/"pipeline_run.json").string() << std::endl;
    return result;
}

}  // namespace

int main(int argc, char** argv) {
    try {
        const ProgramOptions options = parseArguments(argc, argv);
        reconstructionFrames = options.patternFrames;
        if(options.patternFrames==16) {
            t16CancellationFile=options.cancellationFile;
            t16Reconstruction=std::make_unique<t16::Reconstruction>(options.calibrationFile,options.cameraFile,options.reconstructionBackend);
        }
        reconstructionBackend = options.reconstructionBackend;
        reconstructionCache = options.reconstructionCache;
        reconstructionTimingDirectory = options.outputDirectory;
        const int selectedModes = static_cast<int>(options.fullScan) + static_cast<int>(options.scanSelfTest) +
            static_cast<int>(options.registrationSelfTest) + static_cast<int>(options.registerPair) +
            static_cast<int>(options.singleFrame && !options.pipeline) + static_cast<int>(options.pipelineSelfTest) +
            static_cast<int>(options.phaseAOnly) + static_cast<int>(options.inspectCalibration) +
            static_cast<int>(options.multiviewOnly) + static_cast<int>(options.pipeline) + static_cast<int>(options.phaseBackendSelfTest);
        if (selectedModes > 1) throw std::runtime_error("Select one execution mode.");
        if (options.phaseBackendSelfTest) { runPhaseBackendSelfTest(options.outputDirectory); return 0; }
        if (options.pipelineSelfTest) return runPipelineSelfTests(options.outputDirectory);
        if (options.fullScan || options.scanSelfTest) {
#if RECONSTRUCTION_HAS_PCL
            if (options.scanSelfTest) return runScanSelfTests(options);
            return runFullScan(options);
#else
            throw std::runtime_error("Full scan requires PCL/FLANN.");
#endif
        }
        if (options.multiviewOnly) {
#if RECONSTRUCTION_HAS_PCL
            return runMultiviewTrial(options);
#else
            throw std::runtime_error("Multiview trial requires a build with PCL/FLANN.");
#endif
        }
        if (options.pipeline) return runPipeline(options);
        if (options.registrationSelfTest || options.registerPair) {
#if RECONSTRUCTION_HAS_PCL
            if (options.registrationSelfTest) {
                recon::runRegistrationSelfTests(); recon::runVisibilitySelfTests(); recon::runPoseGraphSelfTests();
                std::cout << "Pose graph self-tests passed: fixed anchor, row composition, drift recovery, rejected edges and unique fusion.\n";
                runOpticalQualitySelfTest(options.projectDirectory / "reports" / "optical_test_fixture");
                return 0;
            }
            return runPairRegistration(options);
#else
            throw std::runtime_error("Registration requires a build with PCL/FLANN.");
#endif
        }
        if (options.inspectCalibration) {
            DepthCalibrationReader calibration(options.calibrationFile);
            std::cout << "Calibration accepted: " << calibration.width() << 'x' << calibration.height()
                      << "; info.completed=true; streaming HDF5 columns in [W,H] and [3,W,H] storage order.\n";
            return 0;
        }
        if (options.singleFrame) return runSingleFrame(options);
        if (!options.phaseAOnly) {
            printUsage();
            throw std::runtime_error("Select --phase-a-only, --register-pair or --full-scan.");
        }
        return runPhaseA(options);
    } catch (const cv::Exception& error) {
        std::cerr << "OpenCV error: " << error.what() << '\n';
    } catch (const std::exception& error) {
        std::cerr << "Error: " << error.what() << '\n';
    }
    return 1;
}
