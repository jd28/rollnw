#pragma once

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace nw {

/// Minimal fixed-size worker pool for flat homogeneous batch dispatches.
/// Zero per-dispatch heap allocation: the owner thread dispatches a batch
/// count, a noexcept function pointer, and an opaque context, participates in
/// draining chunks alongside the background workers, and joins before returning.
class BatchWorkerPool {
public:
    using BatchFn = void (*)(void* context, size_t batch_index) noexcept;

    static constexpr size_t max_threads = 16;

    /// Clamps total_threads to [1, max_threads]. Spawns total_threads - 1
    /// background workers (the caller thread acts as worker 0 during dispatch).
    explicit BatchWorkerPool(size_t total_threads, std::string_view thread_name_prefix = {});
    ~BatchWorkerPool();

    BatchWorkerPool(const BatchWorkerPool&) = delete;
    BatchWorkerPool& operator=(const BatchWorkerPool&) = delete;

    size_t thread_count() const noexcept { return workers_.size() + 1; }

    /// Runs fn(context, i) for every i in [0, batch_count) across the pool.
    /// Out-of-range / empty inputs (batch_count == 0 or fn == nullptr) no-op.
    void run_batches(size_t batch_count, BatchFn fn, void* context) noexcept;

private:
    void worker_loop(size_t worker_index);

    std::string name_prefix_;
    std::vector<std::thread> workers_;
    std::mutex mutex_;
    std::condition_variable work_cv_;
    std::condition_variable done_cv_;
    std::atomic<size_t> next_batch_{0};
    uint64_t epoch_ = 0;
    size_t active_workers_ = 0;
    size_t batch_count_ = 0;
    BatchFn fn_ = nullptr;
    void* context_ = nullptr;
    bool stop_ = false;
};

} // namespace nw
