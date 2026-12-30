#include "ThreadPool.h"
#include "../platform/Platform.h"
#include <algorithm>
#include <memory>

namespace apex {

ThreadPool::~ThreadPool() {
    stop();
}

void ThreadPool::start(uint32_t requestedThreads) {
    if (running_.load(std::memory_order_acquire)) return;
    uint32_t hw = std::thread::hardware_concurrency();
    if (hw == 0) hw = 2;
    uint32_t n = requestedThreads > 0 ? requestedThreads : std::clamp(hw > 1 ? hw - 1 : 1u, 1u, 6u);
    running_.store(true, std::memory_order_release);
    workers_.reserve(n);
    for (uint32_t i = 0; i < n; ++i) {
        workers_.emplace_back([this]() { workerLoop(); });
    }
    APEX_LOGI("ThreadPool started with %u worker threads (hw_concurrency=%u)", n, hw);
}

void ThreadPool::stop() {
    bool expected = true;
    if (!running_.compare_exchange_strong(expected, false, std::memory_order_acq_rel)) return;
    {
        std::lock_guard<std::mutex> lk(mtx_);
        cv_.notify_all();
    }
    for (auto& t : workers_) {
        if (t.joinable()) t.join();
    }
    workers_.clear();
    std::queue<std::function<void()>> empty;
    std::lock_guard<std::mutex> lk(mtx_);
    queue_.swap(empty);
}

void ThreadPool::workerLoop() {
    while (true) {
        std::function<void()> job;
        {
            std::unique_lock<std::mutex> lk(mtx_);
            cv_.wait(lk, [this]() { return !running_.load(std::memory_order_acquire) || !queue_.empty(); });
            if (!running_.load(std::memory_order_acquire) && queue_.empty()) return;
            job = std::move(queue_.front());
            queue_.pop();
        }
        if (job) job();
    }
}

void ThreadPool::enqueue(std::function<void()> task) {
    if (!running_.load(std::memory_order_acquire)) {
        if (task) task();
        return;
    }
    {
        std::lock_guard<std::mutex> lk(mtx_);
        queue_.push(std::move(task));
    }
    cv_.notify_one();
}

void ThreadPool::parallelFor(size_t count, size_t minGrain, const std::function<void(size_t, size_t)>& fn) {
    if (count == 0) return;
    if (minGrain == 0) minGrain = 1;
    uint32_t nw = (uint32_t)workers_.size();
    if (!running_.load(std::memory_order_acquire) || nw == 0 || count <= minGrain) {
        fn(0, count);
        return;
    }
    size_t maxChunks = std::min<size_t>((size_t)nw + 1, (count + minGrain - 1) / minGrain);
    if (maxChunks <= 1) {
        fn(0, count);
        return;
    }
    size_t chunk = (count + maxChunks - 1) / maxChunks;
    struct ParallelSync {
        std::mutex mtx;
        std::condition_variable cv;
        size_t remaining = 0;
    };
    auto sync = std::make_shared<ParallelSync>();
    sync->remaining = maxChunks - 1;

    for (size_t c = 1; c < maxChunks; ++c) {
        size_t begin = c * chunk;
        size_t end = std::min(begin + chunk, count);
        if (begin >= end) {
            std::lock_guard<std::mutex> lk(sync->mtx);
            if (sync->remaining > 0) --sync->remaining;
            continue;
        }
        enqueue([begin, end, &fn, sync]() {
            fn(begin, end);
            bool done = false;
            {
                std::lock_guard<std::mutex> lk(sync->mtx);
                if (sync->remaining > 0) --sync->remaining;
                done = (sync->remaining == 0);
            }
            if (done) sync->cv.notify_one();
        });
    }
    fn(0, std::min(chunk, count));
    {
        std::unique_lock<std::mutex> lk(sync->mtx);
        sync->cv.wait(lk, [&sync]() { return sync->remaining == 0; });
    }
}

ThreadPool& ThreadPool::global() {
    static ThreadPool sPool;
    if (!sPool.running()) sPool.start();
    return sPool;
}

} // namespace apex
