#pragma once

#include <chrono>
#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <stdexcept>
#include <utility>

// Bounds pending jobs, not image buffers. Normal close drains; abort cancels.
template<class T> class PipelineQueue {
public:
    explicit PipelineQueue(std::size_t capacity) : capacity_(capacity) {
        if (capacity == 0) throw std::invalid_argument("Queue capacity must be positive.");
    }
    bool push(T item, const std::function<bool()>& cancelled = {}) {
        std::unique_lock<std::mutex> lock(mutex_);
        if (cancelled) {
            while (!closed_ && items_.size() >= capacity_ && !cancelled())
                changed_.wait_for(lock,std::chrono::milliseconds(50));
        } else changed_.wait(lock, [&] { return closed_ || items_.size() < capacity_; });
        if (closed_ || (cancelled && cancelled())) return false;
        items_.push_back(std::move(item));
        changed_.notify_all();
        return true;
    }
    bool pop(T& item) {
        std::unique_lock<std::mutex> lock(mutex_);
        changed_.wait(lock, [&] { return closed_ || !items_.empty(); });
        if (items_.empty()) return false;
        item = std::move(items_.front());
        items_.pop_front();
        changed_.notify_all();
        return true;
    }
    void close(bool abort = false) {
        std::lock_guard<std::mutex> lock(mutex_);
        closed_ = true;
        if (abort) items_.clear();
        changed_.notify_all();
    }
    bool waitClosed(std::chrono::milliseconds duration) {
        std::unique_lock<std::mutex> lock(mutex_);
        return changed_.wait_for(lock, duration, [&] { return closed_; });
    }
private:
    std::size_t capacity_;
    std::mutex mutex_;
    std::condition_variable changed_;
    std::deque<T> items_;
    bool closed_ = false;
};
