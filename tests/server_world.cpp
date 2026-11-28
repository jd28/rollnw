#include <gtest/gtest.h>
#include <nw/kernel/Kernel.hpp>
#include <nw/server/world.hpp>

#include <array>

namespace {
using namespace nw::server;

TEST(ServerWorld, LifecycleIsBoundedAndDoesNotReplaceExistingEpochs)
{
    World world;
    EXPECT_FALSE(initialize_world(world, 0, 1));
    EXPECT_FALSE(initialize_world(world, 1, 0));
    EXPECT_FALSE(initialize_world(world, 1, world_session_limit + 1));
    ASSERT_TRUE(initialize_world(world, UINT64_MAX, world_session_limit));
    EXPECT_EQ(world.sessions.size(), world_session_limit);
    world.sessions[0].generation = 17;
    EXPECT_FALSE(initialize_world(world, 1, 1));
    EXPECT_EQ(world.incarnation, UINT64_MAX);
    EXPECT_EQ(world.sessions[0].generation, 17u);
}

TEST(ServerWorld, RenewalUsesIndependentIndexedRowsAndNeverWraps)
{
    World world;
    ASSERT_TRUE(initialize_world(world, 123, 3));
    world.sessions[2].generation = UINT64_MAX;
    const std::array<uint32_t, 6> input{0, 1, 0, 3, UINT32_MAX, 2};
    std::array<Status, 6> results;
    ASSERT_TRUE(advance_session_generations(world, input, results));
    EXPECT_EQ(results, (std::array{Status::ok, Status::ok, Status::ok, Status::invalid_session, Status::invalid_session, Status::capacity}));
    EXPECT_EQ(world.sessions[0].generation, 2u);
    EXPECT_EQ(world.sessions[1].generation, 1u);
    EXPECT_EQ(world.sessions[2].generation, UINT64_MAX);
}

TEST(ServerWorld, BatchCapacityRejectsBeforeChangingEpochsOrOutputs)
{
    World world;
    ASSERT_TRUE(initialize_world(world, 123, 1));
    std::vector<uint32_t> input(world_session_limit, 0);
    std::vector<Status> results(world_session_limit, Status::unavailable);
    EXPECT_FALSE(advance_session_generations(world, input, std::span{results}.first(1)));
    EXPECT_EQ(world.sessions[0].generation, 0u);
    EXPECT_EQ(results[0], Status::unavailable);
    ASSERT_TRUE(advance_session_generations(world, input, results));
    EXPECT_EQ(world.sessions[0].generation, world_session_limit);
    input.push_back(0);
    results.push_back(Status::unavailable);
    EXPECT_FALSE(advance_session_generations(world, input, results));
    EXPECT_EQ(world.sessions[0].generation, world_session_limit);
    EXPECT_EQ(results.back(), Status::unavailable);
    EXPECT_TRUE(advance_session_generations(world, {}, {}));
}

TEST(ServerWorld, ServiceRestartInvalidatesAllSessionRows)
{
    World world;
    ASSERT_TRUE(initialize_world(world, 123, 2));
    nw::kernel::services().shutdown();
    nw::kernel::services().start();
    const std::array<uint32_t, 2> input{0, 1};
    std::array<Status, 2> results;
    ASSERT_TRUE(advance_session_generations(world, input, results));
    EXPECT_EQ(results, (std::array{Status::wrong_world, Status::wrong_world}));
    EXPECT_EQ(world.sessions[0].generation, 0u);
    EXPECT_EQ(world.sessions[1].generation, 0u);
}
} // namespace
