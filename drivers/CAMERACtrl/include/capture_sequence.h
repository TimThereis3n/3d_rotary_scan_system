#pragma once

#include <algorithm>
#include <cstdint>
#include <limits>
#include <string>
#include <vector>

// Hardware-independent burst validation; receive() owns the short SDK wait.
namespace capture_sequence {
enum class ReadStatus { Frame, NoFrame, Failed };
struct FrameInfo {
    std::uint64_t blockId = (std::numeric_limits<std::uint64_t>::max)();
    std::uint64_t timestamp = 0;
};
struct Options {
    int pollMs = 100;
    int firstFrameTimeoutMs = 5000;
    int interFrameTimeoutMs = 3000;
    int batchTimeoutMs = 30000;
};
struct Report {
    std::size_t received = 0;
    std::size_t saved = 0;
    bool cancelled = false;
    bool retryable = true;
    double acquisitionMs = 0;
    double saveMs = 0;
    std::string error;
    std::vector<FrameInfo> frames;
};

template<class Frame, class Receive, class Cancel, class Clock>
bool collect(std::size_t count, std::size_t skip, const Options& options,
             Receive receive, Cancel cancel, Clock now,
             std::vector<Frame>& frames, Report& report) {
    frames.clear();
    report = Report();
    frames.reserve(count);
    const auto started = now();
    auto lastFrame = started;
    while (frames.size() < count) {
        if (cancel()) {
            report.cancelled = true;
            report.error = "cancelled";
            return false;
        }
        const auto current = now();
        const auto idleLimit = report.received ? options.interFrameTimeoutMs : options.firstFrameTimeoutMs;
        const auto remaining = std::min<long long>(idleLimit - (current - lastFrame),
                                                  options.batchTimeoutMs - (current - started));
        if (remaining <= 0) {
            report.error = report.received ? "incomplete burst / frame timeout" : "first trigger timeout";
            return false;
        }
        Frame frame;
        FrameInfo info;
        std::string error;
        const auto status = receive(static_cast<int>(std::min<long long>(options.pollMs, remaining)),
                                    frame, info, error);
        if (status == ReadStatus::NoFrame) continue;
        if (status == ReadStatus::Failed) {
            report.error = error.empty() ? "grab failed" : error;
            return false; // Never renumber later patterns after a bad frame.
        }
        ++report.received;
        if (!report.frames.empty()) {
            const auto previous = report.frames.back();
            const auto invalid = (std::numeric_limits<std::uint64_t>::max)();
            if (previous.blockId != invalid && info.blockId != invalid &&
                info.blockId != previous.blockId + 1) {
                report.error = "non-contiguous camera block IDs";
                report.frames.push_back(info);
                return false;
            }
            if (previous.timestamp && info.timestamp && info.timestamp <= previous.timestamp) {
                report.error = "non-increasing camera timestamps";
                report.frames.push_back(info);
                return false;
            }
        }
        report.frames.push_back(info);
        lastFrame = now();
        if (report.received > skip) frames.push_back(frame);
    }
    report.acquisitionMs = static_cast<double>(now() - started);
    return true;
}
} // namespace capture_sequence
