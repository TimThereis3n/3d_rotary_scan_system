#pragma once

#include "capture_completion.h"

#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace capture_retry {
namespace fs = std::filesystem;
enum class Outcome { Success, Retry, Exhausted, Abort, Cancelled };

inline void validateImages(const fs::path& folder, const std::vector<std::string>& names) {
    unsigned width = 0, height = 0;
    for (const auto& name : names) {
        const auto file = folder / name;
        std::array<unsigned char, 54> header{};
        std::ifstream input(file, std::ios::binary);
        input.read(reinterpret_cast<char*>(header.data()), header.size());
        const auto read32 = [&](int offset) {
            return static_cast<unsigned>(header[offset]) |
                (static_cast<unsigned>(header[offset+1]) << 8) |
                (static_cast<unsigned>(header[offset+2]) << 16) |
                (static_cast<unsigned>(header[offset+3]) << 24);
        };
        const auto w = read32(18), h = read32(22);
        if (!input || header[0] != 'B' || header[1] != 'M' || header[28] != 8 || header[29] != 0 ||
            !w || !h || w > 65535 || h > 65535 ||
            read32(10) + ((static_cast<std::uint64_t>(w)+3)/4*4)*h > fs::file_size(file) ||
            (width && (w != width || h != height)))
            throw std::runtime_error("Invalid/incomplete capture image: " + file.u8string());
        width = w; height = h;
    }
}

inline void replaceFile(const fs::path& source, const fs::path& destination) {
    const auto status = fs::symlink_status(destination);
    if (fs::exists(status)) {
        if (!fs::is_regular_file(status))
            throw std::runtime_error("Cannot replace non-regular capture file: " + destination.u8string());
        fs::remove(destination);
    }
    fs::rename(source, destination);
}

// A fresh directory per attempt prevents old/new patterns from being mixed.
// Motion is deliberately outside this function: every retry uses the same pose.
template<class Cancel, class Attempt, class Publish>
Outcome run(const fs::path& folder, const std::vector<std::string>& names,
            Cancel cancel, Attempt attempt, Publish publish, int maxAttempts = 3) {
    if (cancel()) return Outcome::Cancelled;
    if (fs::is_symlink(fs::symlink_status(folder)))
        throw std::runtime_error("Capture group must not be a symlink.");
    fs::create_directories(folder);
    for (const auto* name : {"capture.ready", "capture.ready.tmp", "capture.skipped", "capture.skipped.tmp"}) {
        const auto file = folder / name;
        const auto status = fs::symlink_status(file);
        if (fs::exists(status) && !fs::is_regular_file(status))
            throw std::runtime_error("Non-regular completion marker.");
        fs::remove(file);
    }
    for (int index = 1; index <= maxAttempts; ++index) {
        if (cancel()) return Outcome::Cancelled;
        fs::path staging;
        for (int suffix = 1;; ++suffix) {
            staging = folder / (".capture_attempt_" + std::to_string(suffix));
            if (fs::create_directory(staging)) break;
        }
        std::cout << "[CaptureAttempt] " << folder.filename().u8string() << ' '
                  << index << '/' << maxAttempts << std::endl;
        auto outcome = attempt(staging, index);
        if (cancel()) outcome = Outcome::Cancelled;
        if (outcome == Outcome::Success) {
            validateImages(staging, names);
            publish(staging);
            if (cancel()) outcome = Outcome::Cancelled;
            else {
                for (const auto& name : names) replaceFile(staging/name, folder/name);
                for (const auto* name : {"capture_info.txt", "capture_diagnostics.csv"})
                    if (fs::exists(staging/name)) replaceFile(staging/name, folder/name);
                // The pipeline can see this group only after all moves complete.
                replaceFile(staging/"capture.ready", folder/"capture.ready");
                fs::remove(staging);
                return Outcome::Success;
            }
        }
        // Delete only images created by this attempt; keep the small diagnostics.
        for (const auto& name : names) fs::remove(staging/name);
        fs::remove(staging/"capture.ready");
        fs::remove(staging/"capture.ready.tmp");
        fs::remove(staging/"capture_info.txt");
        std::error_code ignored;
        fs::remove(staging, ignored); // Nonempty diagnostic directories are retained.
        if (outcome != Outcome::Retry) return outcome;
        if (index < maxAttempts)
            std::cerr << "[CaptureRetry] Keeping current pose; restarting complete pattern sequence.\n";
    }
    return Outcome::Exhausted;
}
} // namespace capture_retry
