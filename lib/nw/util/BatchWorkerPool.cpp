#include "BatchWorkerPool.hpp"

#include "../log.hpp"

#include <algorithm>
#include <cstdio>

#if defined(__linux__) || defined(__APPLE__)
#include <pthread.h>
#endif

namespace nw {

BatchWorkerPool::BatchWorkerPool(size_t total_threads, std::string_view thread_name_prefix)
    : name_prefix_(thread_name_prefix)
{
    const size_t clamped = std::clamp(total_threads, size_t{1}, max_threads);
    const size_t background = clamped - 1;
    workers_.reserve(background);
    for (size_t i = 0; i < background; ++i) {
        workers_.emplace_back(&BatchWorkerPool::worker_loop, this, i + 1);
    }
}

BatchWorkerPool::~BatchWorkerPool()
{
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stop_ = true;
    }
    work_cv_.notify_all();
    for (auto& worker : workers_) {
        if (worker.joinable()) {
            worker.join();
        }
    }
}

void BatchWorkerPool::run_batches(size_t batch_count, BatchFn fn, void* context) noexcept
{
    if (batch_count == 0 || !fn) { return; }

    if (workers_.empty() || batch_count == 1) {
        for (size_t i = 0; i < batch_count; ++i) {
            fn(context, i);
        }
        return;
    }

    {
        std::lock_guard<std::mutex> lock(mutex_);
        batch_count_ = batch_count;
        fn_ = fn;
        context_ = context;
        next_batch_.store(0, std::memory_order_relaxed);
        active_workers_ = workers_.size();
        ++epoch_;
    }
    work_cv_.notify_all();

    while (true) {
        const size_t idx = next_batch_.fetch_add(1, std::memory_order_relaxed);
        if (idx >= batch_count) { break; }
        fn(context, idx);
    }

    std::unique_lock<std::mutex> lock(mutex_);
    done_cv_.wait(lock, [this]() { return active_workers_ == 0; });
    fn_ = nullptr;
    context_ = nullptr;
}

void BatchWorkerPool::worker_loop(size_t worker_index)
{
    if (!name_prefix_.empty()) {
        char name[16]{};
        std::snprintf(name, sizeof(name), "%.13s%zu", name_prefix_.c_str(), worker_index);
        loguru::set_thread_name(name);
#if defined(__linux__)
        pthread_setname_np(pthread_self(), name);
#elif defined(__APPLE__)
        pthread_setname_np(name);
#endif
    }

    uint64_t seen_epoch = 0;
    while (true) {
        size_t count = 0;
        BatchFn fn = nullptr;
        void* ctx = nullptr;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            work_cv_.wait(lock, [this, seen_epoch]() { return stop_ || epoch_ != seen_epoch; });
            if (stop_) { return; }
            seen_epoch = epoch_;
            count = batch_count_;
            fn = fn_;
            ctx = context_;
        }

        while (true) {
            const size_t idx = next_batch_.fetch_add(1, std::memory_order_relaxed);
            if (idx >= count) { break; }
            fn(ctx, idx);
        }

        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (--active_workers_ == 0) {
                done_cv_.notify_one();
            }
        }
    }
}

} // namespace nw
