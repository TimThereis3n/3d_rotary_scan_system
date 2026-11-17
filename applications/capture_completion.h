#pragma once

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <vector>

// The producer publishes this manifest only after captureBatch has closed all
// image files. Published groups are immutable until the next beginCapture.
namespace capture_completion {
namespace fs = std::filesystem;
using Snapshot = std::vector<std::uintmax_t>;

inline std::vector<std::string> patternNames(int frames = 18) {
    if (frames != 18 && frames != 16) throw std::runtime_error("Unsupported capture frame count.");
    const int bits = frames == 16 ? 5 : 6;
    std::vector<std::string> names = frames == 16 ?
        std::vector<std::string>{"Black.bmp", "White.bmp"} :
        std::vector<std::string>{"black.bmp", "white.bmp"};
    for (int bit = 1; bit <= bits; ++bit) names.push_back("GC" + std::to_string(bit) + ".bmp");
    for (int bit = 1; bit <= bits; ++bit) names.push_back("GC" + std::to_string(bit) + "_inv.bmp");
    for (int step = 1; step <= 4; ++step) names.push_back("PS" + std::to_string(step) + ".bmp");
    return names;
}

inline void beginCapture(const fs::path& folder) {
    fs::remove(folder / "capture.ready");
    fs::remove(folder / "capture.ready.tmp");
    fs::remove(folder / "capture.skipped");
    fs::remove(folder / "capture.skipped.tmp");
}

inline bool skipped(const fs::path& folder, std::string* reason = nullptr) {
    const auto file = folder / "capture.skipped";
    if (!fs::exists(file)) return false;
    if (!fs::is_regular_file(file) || fs::file_size(file) > 4096 || fs::exists(folder / "capture.ready"))
        throw std::runtime_error("Invalid/conflicting capture skip marker: " + folder.string());
    std::ifstream input(file);
    std::string header, detail;
    std::getline(input, header);
    std::getline(input, detail);
    if (!header.empty() && header.back() == '\r') header.pop_back();
    if (!detail.empty() && detail.back() == '\r') detail.pop_back();
    if (!input || header != "structured_light_capture_skipped_v1" || detail.empty())
        throw std::runtime_error("Invalid capture skip marker: " + file.string());
    if (reason) *reason = detail;
    return true;
}

inline void publishSkipped(const fs::path& folder, const std::string& reason) {
    if (reason.empty() || reason.size() > 3000 || reason.find_first_of("\r\n") != std::string::npos)
        throw std::runtime_error("Invalid capture skip reason.");
    fs::create_directories(folder);
    if (fs::exists(folder / "capture.ready"))
        throw std::runtime_error("Cannot skip an already published capture.");
    const auto temporary = folder / "capture.skipped.tmp";
    std::ofstream output(temporary, std::ios::trunc);
    output << "structured_light_capture_skipped_v1\n" << reason << '\n';
    output.close();
    if (!output) throw std::runtime_error("Cannot write capture skip marker.");
    fs::rename(temporary, folder / "capture.skipped");
}

inline Snapshot snapshot(const fs::path& folder, int frames = 18) {
    Snapshot result;
    for (const auto& name : patternNames(frames)) {
        std::error_code error;
        const auto file = folder / name;
        if (!fs::is_regular_file(file, error) || error) return {};
        const auto bytes = fs::file_size(file, error);
        if (error || bytes == 0) return {};
        result.push_back(bytes);
        const auto time = fs::last_write_time(file, error);
        if (error) return {};
        result.push_back(static_cast<std::uintmax_t>(time.time_since_epoch().count()));
    }
    return result;
}

inline void publish(const fs::path& folder, int frames = 18) {
    if (fs::exists(folder / "capture.skipped"))
        throw std::runtime_error("Cannot publish a skipped capture; begin a new capture first.");
    const auto names = patternNames(frames);
    const auto sizes = snapshot(folder, frames);
    if (sizes.size() != names.size() * 2) throw std::runtime_error("Incomplete structured-light capture: " + folder.string());
    const auto temporary = folder / "capture.ready.tmp";
    std::ofstream output(temporary, std::ios::trunc);
    output << (frames == 16 ? "pst16_cyclic_gc5_capture_v1\n" : "structured_light_capture_v1\n");
    for (std::size_t i = 0; i < names.size(); ++i) output << names[i] << ' ' << sizes[2 * i] << '\n';
    output.close();
    if (!output) throw std::runtime_error("Cannot write capture completion manifest: " + temporary.string());
    fs::rename(temporary, folder / "capture.ready");
}

inline bool ready(const fs::path& folder, const Snapshot& files, int frames = 18) {
    const auto names = patternNames(frames);
    if (files.size() != names.size() * 2) return false;
    std::ifstream input(folder / "capture.ready");
    std::string header;
    if (!std::getline(input, header)) return false;
    if (!header.empty() && header.back() == '\r') header.pop_back();
    if (header != (frames == 16 ? "pst16_cyclic_gc5_capture_v1" : "structured_light_capture_v1")) return false;
    for (std::size_t i = 0; i < names.size(); ++i) {
        std::string name;
        std::uintmax_t bytes = 0;
        if (!(input >> name >> bytes) || name != names[i] || bytes != files[2 * i]) return false;
    }
    std::string extra;
    return !(input >> extra);
}
} // namespace capture_completion
