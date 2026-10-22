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

inline std::vector<std::string> patternNames() {
    std::vector<std::string> names{"black.bmp", "white.bmp"};
    for (int bit = 1; bit <= 6; ++bit) names.push_back("GC" + std::to_string(bit) + ".bmp");
    for (int bit = 1; bit <= 6; ++bit) names.push_back("GC" + std::to_string(bit) + "_inv.bmp");
    for (int step = 1; step <= 4; ++step) names.push_back("PS" + std::to_string(step) + ".bmp");
    return names;
}

inline void beginCapture(const fs::path& folder) {
    fs::remove(folder / "capture.ready");
    fs::remove(folder / "capture.ready.tmp");
}

inline Snapshot snapshot(const fs::path& folder) {
    Snapshot result;
    for (const auto& name : patternNames()) {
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

inline void publish(const fs::path& folder) {
    const auto names = patternNames();
    const auto sizes = snapshot(folder);
    if (sizes.size() != names.size() * 2) throw std::runtime_error("Incomplete structured-light capture: " + folder.string());
    const auto temporary = folder / "capture.ready.tmp";
    std::ofstream output(temporary, std::ios::trunc);
    output << "structured_light_capture_v1\n";
    for (std::size_t i = 0; i < names.size(); ++i) output << names[i] << ' ' << sizes[2 * i] << '\n';
    output.close();
    if (!output) throw std::runtime_error("Cannot write capture completion manifest: " + temporary.string());
    fs::rename(temporary, folder / "capture.ready");
}

inline bool ready(const fs::path& folder, const Snapshot& files) {
    const auto names = patternNames();
    if (files.size() != names.size() * 2) return false;
    std::ifstream input(folder / "capture.ready");
    std::string header;
    if (!std::getline(input, header)) return false;
    if (!header.empty() && header.back() == '\r') header.pop_back();
    if (header != "structured_light_capture_v1") return false;
    for (std::size_t i = 0; i < names.size(); ++i) {
        std::string name;
        std::uintmax_t bytes = 0;
        if (!(input >> name >> bytes) || name != names[i] || bytes != files[2 * i]) return false;
    }
    std::string extra;
    return !(input >> extra);
}
} // namespace capture_completion
