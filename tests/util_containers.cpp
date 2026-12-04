#include <gtest/gtest.h>

#include "nw/util/memory.hpp"
#include <nw/util/BatchWorkerPool.hpp>
#include <nw/util/ByteArray.hpp>
#include <nw/util/ChunkVector.hpp>
#include <nw/util/FixedVector.hpp>

#include <atomic>
#include <limits>
#include <vector>

using namespace std::literals;

TEST(ChunkVector, Basics)
{
    nw::MemoryArena ma{4096};
    nw::ChunkVector<std::string> cv(3, &ma);

    cv.push_back("1");
    cv.push_back("2");
    cv.push_back("3");
    cv.push_back("4");
    cv.push_back("5");
    EXPECT_EQ(cv[3], "4");

    cv.emplace_back("6");

    EXPECT_EQ(cv.back(), "6");

    cv.clear();
    EXPECT_TRUE(cv.empty());
    EXPECT_EQ(cv.capacity(), 6);

    cv.resize(10);
    EXPECT_EQ(cv[9], "");
    cv.resize(0);
    EXPECT_EQ(cv.size(), 0);
}

TEST(ChunkVector, ReserveAllocatesCapacity)
{
    nw::MemoryArena ma{4096};
    nw::ChunkVector<std::string> cv(3, &ma);

    cv.reserve(7);
    EXPECT_EQ(cv.size(), 0u);
    EXPECT_GE(cv.capacity(), 7u);
}

TEST(FixedVector, InsertEraseAndResizeWithinCapacity)
{
    nw::FixedVector<std::string, std::allocator<std::string>> values{5};

    values.push_back("a");
    values.push_back("c");
    values.insert(values.begin() + 1, std::string{"b"});
    ASSERT_EQ(values.size(), 3u);
    EXPECT_EQ(values[0], "a");
    EXPECT_EQ(values[1], "b");
    EXPECT_EQ(values[2], "c");

    values.erase(values.begin() + 1);
    ASSERT_EQ(values.size(), 2u);
    EXPECT_EQ(values[0], "a");
    EXPECT_EQ(values[1], "c");

    values.resize(4, "x");
    ASSERT_EQ(values.size(), 4u);
    EXPECT_EQ(values[2], "x");
    EXPECT_EQ(values[3], "x");

    values.resize(1);
    ASSERT_EQ(values.size(), 1u);
    EXPECT_EQ(values[0], "a");
}

TEST(ByteArray, ReadAtAllowsEndBoundary)
{
    nw::ByteArray bytes;
    const uint8_t input[] = {1, 2, 3};
    bytes.append(input, sizeof(input));

    uint8_t value = 0;
    EXPECT_TRUE(bytes.read_at(2, &value, 1));
    EXPECT_EQ(value, 3);
    EXPECT_TRUE(bytes.read_at(3, &value, 0));
    EXPECT_FALSE(bytes.read_at(3, &value, 1));
    EXPECT_FALSE(bytes.read_at(std::numeric_limits<size_t>::max(), &value, 1));
}

TEST(BatchWorkerPool, RunsEveryBatchExactlyOnceAcrossEpochs)
{
    nw::BatchWorkerPool clamped_low{0};
    EXPECT_EQ(clamped_low.thread_count(), 1u);

    nw::BatchWorkerPool clamped_high{nw::BatchWorkerPool::max_threads + 8};
    EXPECT_EQ(clamped_high.thread_count(), nw::BatchWorkerPool::max_threads);

    nw::BatchWorkerPool pool{4, "testpool"};
    EXPECT_EQ(pool.thread_count(), 4u);

    struct State {
        std::vector<std::atomic<uint32_t>> hits;
        explicit State(size_t n)
            : hits(n)
        {
            for (auto& h : hits) {
                h.store(0, std::memory_order_relaxed);
            }
        }
    };

    State state{257};
    auto fn = [](void* ctx, size_t batch) noexcept {
        auto& s = *static_cast<State*>(ctx);
        s.hits[batch].fetch_add(1, std::memory_order_relaxed);
    };

    // Empty and null dispatches are safe no-ops.
    pool.run_batches(0, fn, &state);
    pool.run_batches(16, nullptr, &state);

    for (uint32_t epoch = 1; epoch <= 4; ++epoch) {
        pool.run_batches(state.hits.size(), fn, &state);
        for (size_t i = 0; i < state.hits.size(); ++i) {
            EXPECT_EQ(state.hits[i].load(std::memory_order_relaxed), epoch);
        }
    }

    // Single-batch fast path runs cleanly too.
    pool.run_batches(1, fn, &state);
    EXPECT_EQ(state.hits[0].load(std::memory_order_relaxed), 5u);
    EXPECT_EQ(state.hits[1].load(std::memory_order_relaxed), 4u);
}
