#pragma once

#include "pipeline_queue.h"
#include "../capture_completion.h"
#include <future>
#include <atomic>
#include <iostream>
#include <thread>

inline int runPipelineSelfTests(const std::filesystem::path& outputRoot) {
    const auto require = [](bool passed, const char* message) {
        if (!passed) throw std::runtime_error(message);
    };
    PipelineQueue<int> fifo(2);
    auto drained = std::async(std::launch::async, [&] {
        std::vector<int> values;
        int value = 0;
        while (fifo.pop(value)) values.push_back(value);
        return values;
    });
    for (int i = 0; i < 200; ++i) fifo.push(i);
    fifo.close();
    const auto values = drained.get();
    require(values.size() == 200, "Queue lost jobs on normal close.");
    for (int i = 0; i < 200; ++i) require(values[i] == i, "Queue reordered or duplicated jobs.");
    require(!fifo.push(201), "Closed queue accepted a job.");

    PipelineQueue<int> full(1);
    full.push(1);
    auto blockedProducer = std::async(std::launch::async, [&] { return full.push(2); });
    const bool producerBlocked = blockedProducer.wait_for(std::chrono::milliseconds(50)) == std::future_status::timeout;
    full.close(true);
    require(!blockedProducer.get() && producerBlocked, "Abort failed to wake a blocked producer.");
    int value = 0;
    require(!full.pop(value), "Abort did not discard pending jobs.");

    PipelineQueue<int> stoppedQueue(1);
    stoppedQueue.push(1);
    std::atomic<bool> stop{false};
    auto stoppedProducer=std::async(std::launch::async,[&] {
        return stoppedQueue.push(2,[&]{return stop.load();});
    });
    const bool waiting=stoppedProducer.wait_for(std::chrono::milliseconds(50))==std::future_status::timeout;
    stop=true;
    const bool stopped=stoppedProducer.wait_for(std::chrono::seconds(1))==std::future_status::ready;
    stoppedQueue.close(true);
    require(waiting && stopped && !stoppedProducer.get(),"Stop marker did not interrupt bounded-queue backpressure.");
    require(!stoppedQueue.pop(value),"Stopped queue drained a pending job.");

    PipelineQueue<int> empty(1);
    auto blockedConsumer = std::async(std::launch::async, [&] { int item = 0; return empty.pop(item); });
    empty.close();
    require(!blockedConsumer.get(), "Close failed to wake empty consumer.");

    const auto fixture = outputRoot / ("completion_" + std::to_string(
        std::chrono::steady_clock::now().time_since_epoch().count()));
    std::filesystem::create_directories(fixture);
    const auto names = capture_completion::patternNames();
    for (std::size_t i = 0; i + 1 < names.size(); ++i) std::ofstream(fixture / names[i]) << "fixture";
    require(capture_completion::snapshot(fixture).empty(), "Incomplete group was considered complete.");
    bool rejected = false;
    try { capture_completion::publish(fixture); } catch (const std::exception&) { rejected = true; }
    require(rejected, "Producer published incomplete group.");
    std::ofstream(fixture / names.back()) << "fixture";
    auto snapshot = capture_completion::snapshot(fixture);
    require(!capture_completion::ready(fixture, snapshot), "Unpublished group accepted as ready.");
    capture_completion::publish(fixture);
    require(capture_completion::ready(fixture, snapshot), "Valid manifest rejected.");
    std::ofstream(fixture / names.back(), std::ios::app) << "changed";
    require(!capture_completion::ready(fixture, capture_completion::snapshot(fixture)), "Stale size manifest accepted.");
    capture_completion::beginCapture(fixture);
    require(!std::filesystem::exists(fixture / "capture.ready"), "Old marker survived beginCapture.");
    capture_completion::publishSkipped(fixture, "Capture failed after 3 attempts");
    std::string reason;
    require(capture_completion::skipped(fixture, &reason) && !reason.empty(), "Explicit skipped capture was not recognized.");
    rejected=false;
    try { capture_completion::publish(fixture); } catch (const std::exception&) { rejected=true; }
    require(rejected,"Skipped group was published for reconstruction.");
    capture_completion::beginCapture(fixture);
    require(!capture_completion::skipped(fixture),"New acquisition retained an old skip marker.");
    std::cout << "Pipeline tests passed: FIFO, drain, bounded backpressure, abort/wakeup, incomplete and stale manifests.\n";
    return 0;
}
