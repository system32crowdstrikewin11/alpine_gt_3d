#pragma once
#include <cstddef>
#include <cstdint>
#include <functional>
#include <future>
#include <mutex>
#include <condition_variable>
#include <queue>
#include <thread>
#include <vector>
#include <atomic>

namespace apex {

// Lightweight C++20 worker thread pool for real parallel engine workloads:
//   - Parallel procedural texture generation (cold boot speedup)
//   - Async custom 3D model parsing (.obj / .stl / .glb / .gltf)
//   - Async PNG screenshot encoding + disk/MediaStore save
//   - Parallel AI traffic / off-road particle & debris simulation
//   - Parallel frustum chunk culling
class ThreadPool {
public:
    ThreadPool() = default;
    ~ThreadPool();

    ThreadPool(const ThreadPool&) = delete;
    ThreadPool& operator=(const ThreadPool&) = delete;

    void start(uint32_t requestedThreads = 0);
    void stop();

    uint32_t workerCount() const { return (uint32_t)workers_.size(); }
    bool running() const { return running_.load(std::memory_order_acquire); }

    void enqueue(std::function<void()> task);

    template <typename Fn>
    auto submit(Fn&& fn) -> std::future<decltype(fn())> {
        using R = decltype(fn());
        auto pkg = std::make_shared<std::packaged_task<R()>>(std::forward<Fn>(fn));
        auto fut = pkg->get_future();
        enqueue([pkg]() { (*pkg)(); });
        return fut;
    }

    // Synchronous parallel loop over [0, count) across workers + calling thread.
    void parallelFor(size_t count, size_t minGrain, const std::function<void(size_t begin, size_t end)>& fn);

    static ThreadPool& global();

private:
    void workerLoop();

    std::vector<std::thread> workers_;
    std::queue<std::function<void()>> queue_;
    std::mutex mtx_;
    std::condition_variable cv_;
    std::atomic<bool> running_{false};
};

} // namespace apex
