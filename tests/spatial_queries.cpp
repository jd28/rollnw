#include <gtest/gtest.h>

#include <nw/kernel/Kernel.hpp>
#include <nw/objects/Area.hpp>
#include <nw/objects/AreaMembership.hpp>
#include <nw/objects/AreaSpatialIndex.hpp>
#include <nw/objects/Creature.hpp>
#include <nw/objects/Door.hpp>
#include <nw/objects/ObjectComponentSystem.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/objects/ObjectSpatialEdits.hpp>
#include <nw/objects/Placeable.hpp>
#include <nw/rules/Dice.hpp>
#include <nw/smalls/Smalls.hpp>
#include <nw/smalls/runtime.hpp>

#include <absl/container/flat_hash_set.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <span>
#include <vector>

namespace {

enum class SpatialDistribution : uint8_t {
    uniform = 0,
    clustered = 1,
    collinear = 2,
};

struct ScopedObjects {
    std::vector<nw::ObjectHandle> handles;

    nw::ObjectHandle spawn(nw::ObjectType type)
    {
        auto& objects = nw::kernel::objects();
        nw::ObjectHandle h{};
        switch (type) {
        case nw::ObjectType::area:
            h = objects.make<nw::Area>()->handle();
            break;
        case nw::ObjectType::creature:
            h = objects.make<nw::Creature>()->handle();
            break;
        case nw::ObjectType::placeable:
            h = objects.make<nw::Placeable>()->handle();
            break;
        case nw::ObjectType::door:
            h = objects.make<nw::Door>()->handle();
            break;
        default:
            return nw::ObjectHandle{};
        }
        handles.push_back(h);
        return h;
    }

    ~ScopedObjects()
    {
        auto& objects = nw::kernel::objects();
        for (auto it = handles.rbegin(); it != handles.rend(); ++it) {
            if (objects.valid(*it)) {
                objects.destroy(*it);
            }
        }
    }
};

nw::Location make_location(nw::ObjectID area, glm::vec3 pos) noexcept
{
    nw::Location loc;
    loc.area = area;
    loc.position = pos;
    loc.orientation = {1.0f, 0.0f, 0.0f};
    return loc;
}

float random_unit(nw::DiceRng& rng) noexcept
{
    return static_cast<float>(rng.next_u64() & 0xFFFFFFULL) / static_cast<float>(0x1000000ULL);
}

glm::vec3 sample_position(nw::DiceRng& rng, SpatialDistribution dist, float extent) noexcept
{
    switch (dist) {
    case SpatialDistribution::uniform:
        return {
            random_unit(rng) * extent,
            random_unit(rng) * extent,
            (random_unit(rng) - 0.5f) * 2.0f,
        };
    case SpatialDistribution::clustered: {
        // 80% inside one 10m melee tile centered near [75, 85], 20% spread across area.
        if (rng.next_bounded(5u) != 0u) {
            return {
                75.0f + random_unit(rng) * 10.0f,
                75.0f + random_unit(rng) * 10.0f,
                (random_unit(rng) - 0.5f) * 1.0f,
            };
        }
        return {
            random_unit(rng) * extent,
            random_unit(rng) * extent,
            (random_unit(rng) - 0.5f) * 2.0f,
        };
    }
    case SpatialDistribution::collinear:
        return {
            80.0f,
            random_unit(rng) * extent,
            0.0f,
        };
    }
    return {0.0f, 0.0f, 0.0f};
}

void assert_bucket_invariants(const nw::ObjectComponentSystem& components, nw::ObjectID area_id)
{
    size_t expected_count = 0;
    absl::flat_hash_set<uint64_t> expected_handles;
    for (const auto& row : components.spatial_rows()) {
        if (row.area == area_id && row.owner != nw::ObjectHandle{}) {
            ++expected_count;
            expected_handles.insert(row.owner.to_ull());
        }
    }

    const auto* bucket = components.spatial_index().find_area(area_id);
    if (expected_count == 0) {
        if (bucket) {
            EXPECT_TRUE(bucket->entries.empty());
            EXPECT_TRUE(bucket->index_by_handle.empty());
        }
        return;
    }

    ASSERT_NE(bucket, nullptr);
    EXPECT_FALSE(bucket->dirty);
    EXPECT_FALSE(bucket->needs_sync);
    EXPECT_EQ(bucket->entries.size(), expected_count);
    EXPECT_EQ(bucket->index_by_handle.size(), expected_count);

    absl::flat_hash_set<uint64_t> seen;
    seen.reserve(bucket->entries.size());
    for (size_t i = 0; i < bucket->entries.size(); ++i) {
        const auto& e = bucket->entries[i];
        const uint64_t key = e.object.to_ull();
        EXPECT_TRUE(seen.insert(key).second) << "duplicate handle in spatial bucket";
        EXPECT_TRUE(expected_handles.contains(key)) << "unexpected handle in spatial bucket";

        const auto it = bucket->index_by_handle.find(key);
        ASSERT_NE(it, bucket->index_by_handle.end());
        EXPECT_EQ(it->second, static_cast<uint32_t>(i));

        if (i > 0) {
            const auto& prev = bucket->entries[i - 1];
            const bool ordered = (prev.x < e.x)
                || (prev.x == e.x && prev.object.to_ull() < e.object.to_ull());
            EXPECT_TRUE(ordered) << "bucket not strictly ordered by (x, handle)";
        }
    }
}

void assert_oracle_parity(const nw::ObjectComponentSystem& components,
    std::span<const nw::SpatialRadiusQuery> queries)
{
    const size_t spatial_count_before = components.spatial_count();

    std::vector<nw::ObjectHandle> index_handles;
    std::vector<nw::SpatialQueryRange> index_ranges(queries.size());
    ASSERT_TRUE(nw::query_spatial_radius_batch(
        components.spatial_index(), queries, index_handles, index_ranges));

    std::vector<nw::ObjectHandle> oracle_handles;
    std::vector<nw::SpatialQueryRange> oracle_ranges(queries.size());
    ASSERT_TRUE(nw::query_spatial_radius_linear_oracle(
        components, queries, oracle_handles, oracle_ranges));

    // Read-only queries must never create spatial rows.
    EXPECT_EQ(components.spatial_count(), spatial_count_before);

    ASSERT_EQ(index_ranges.size(), oracle_ranges.size());
    for (size_t i = 0; i < queries.size(); ++i) {
        EXPECT_EQ(index_ranges[i].valid, oracle_ranges[i].valid) << "query " << i;
        EXPECT_EQ(index_ranges[i].count, oracle_ranges[i].count) << "query " << i;
        if (!index_ranges[i].valid) {
            continue;
        }
        const auto idx_slice = std::span{index_handles}.subspan(
            index_ranges[i].offset, index_ranges[i].count);
        const auto orc_slice = std::span{oracle_handles}.subspan(
            oracle_ranges[i].offset, oracle_ranges[i].count);
        ASSERT_EQ(idx_slice.size(), orc_slice.size()) << "query " << i;
        for (size_t j = 0; j < idx_slice.size(); ++j) {
            EXPECT_EQ(idx_slice[j], orc_slice[j]) << "query " << i << " result " << j;
        }
    }
}

TEST(SpatialQuery, DifferentialOracleAcrossAllPopulationsAndDistributions)
{
    constexpr std::array<uint32_t, 4> populations{16u, 64u, 256u, 1024u};
    constexpr std::array<SpatialDistribution, 3> distributions{
        SpatialDistribution::uniform,
        SpatialDistribution::clustered,
        SpatialDistribution::collinear,
    };
    constexpr std::array<float, 5> radii{0.0f, 2.0f, 5.0f, 12.0f, 40.0f};
    constexpr float extent = 160.0f;

    auto& components = nw::kernel::objects().components();
    uint64_t seed = 0x5A11A700ULL;

    for (const uint32_t pop : populations) {
        for (const auto dist : distributions) {
            ScopedObjects scope;
            const auto area_id = scope.spawn(nw::ObjectType::area).id;
            nw::DiceRng rng = nw::DiceRng::from_seed(++seed);

            for (uint32_t i = 0; i < pop; ++i) {
                const auto type = (i % 5u == 0u) ? nw::ObjectType::placeable
                    : (i % 7u == 0u)             ? nw::ObjectType::door
                                                 : nw::ObjectType::creature;
                const auto handle = scope.spawn(type);
                const auto pos = sample_position(rng, dist, extent);
                ASSERT_TRUE(components.set_location(handle, make_location(area_id, pos)));
            }

            EXPECT_EQ(nw::reindex_area_spatials(components, std::span{&area_id, 1}), 1u);
            assert_bucket_invariants(components, area_id);

            std::vector<nw::SpatialRadiusQuery> queries;
            queries.reserve(64);
            for (size_t q = 0; q < 64; ++q) {
                const uint32_t mask = (q % 3u == 0u) ? nw::spatial_type_mask_creatures
                    : (q % 3u == 1u)                 ? nw::spatial_type_mask_all
                                                     : nw::spatial_type_bit(nw::ObjectType::placeable);
                queries.push_back(nw::SpatialRadiusQuery{
                    .area = area_id,
                    .center = sample_position(rng, dist, extent),
                    .radius = radii[q % radii.size()],
                    .type_mask = mask,
                });
            }

            assert_oracle_parity(components, queries);
        }
    }
}

TEST(SpatialQuery, ChurnStressInterleavedMutationsAndQueries)
{
    constexpr float extent = 160.0f;
    auto& objects = nw::kernel::objects();
    auto& components = objects.components();

    ScopedObjects scope;
    const auto area_a = scope.spawn(nw::ObjectType::area).id;
    const auto area_b = scope.spawn(nw::ObjectType::area).id;
    const std::array<nw::ObjectID, 2> both_areas{area_a, area_b};

    nw::DiceRng rng = nw::DiceRng::from_seed(0xC4050001ULL);
    std::vector<nw::ObjectHandle> live_handles;

    // Seed initial population across both areas.
    for (uint32_t i = 0; i < 128; ++i) {
        const auto type = (i % 4u == 0u) ? nw::ObjectType::placeable : nw::ObjectType::creature;
        const auto h = scope.spawn(type);
        const auto area = (i % 2u == 0u) ? area_a : area_b;
        ASSERT_TRUE(components.set_location(
            h, make_location(area, sample_position(rng, SpatialDistribution::uniform, extent))));
        live_handles.push_back(h);
    }
    EXPECT_EQ(nw::reindex_area_spatials(components, both_areas), 2u);
    assert_bucket_invariants(components, area_a);
    assert_bucket_invariants(components, area_b);

    for (uint32_t iter = 0; iter < 120; ++iter) {
        // 1. Move a random subset of live actors.
        for (uint32_t m = 0; m < 12 && !live_handles.empty(); ++m) {
            const auto h = live_handles[rng.next_bounded(static_cast<uint32_t>(live_handles.size()))];
            ASSERT_TRUE(components.set_position(h, sample_position(rng, SpatialDistribution::clustered, extent)));
        }

        // 2. Transfer a couple of handles between areas.
        for (uint32_t t = 0; t < 3 && !live_handles.empty(); ++t) {
            const auto h = live_handles[rng.next_bounded(static_cast<uint32_t>(live_handles.size()))];
            const auto target_area = (rng.next_bounded(2u) == 0u) ? area_a : area_b;
            ASSERT_TRUE(components.set_area(h, target_area));
        }

        // 3. Destroy a couple of handles.
        for (uint32_t d = 0; d < 2 && live_handles.size() > 32; ++d) {
            const size_t idx = rng.next_bounded(static_cast<uint32_t>(live_handles.size()));
            const auto victim = live_handles[idx];
            objects.destroy(victim);
            live_handles[idx] = live_handles.back();
            live_handles.pop_back();
        }

        // 4. Spawn a couple of new handles.
        for (uint32_t s = 0; s < 2; ++s) {
            const auto type = (rng.next_bounded(3u) == 0u)
                ? nw::ObjectType::door
                : nw::ObjectType::creature;
            const auto h = scope.spawn(type);
            const auto area = (rng.next_bounded(2u) == 0u) ? area_a : area_b;
            ASSERT_TRUE(components.set_location(
                h, make_location(area, sample_position(rng, SpatialDistribution::uniform, extent))));
            live_handles.push_back(h);
        }

        // Build queries for both areas.
        std::array<nw::SpatialRadiusQuery, 8> queries{};
        for (size_t q = 0; q < queries.size(); ++q) {
            queries[q] = nw::SpatialRadiusQuery{
                .area = (q % 2u == 0u) ? area_a : area_b,
                .center = sample_position(rng, SpatialDistribution::clustered, extent),
                .radius = 12.0f,
                .type_mask = nw::spatial_type_mask_all,
            };
        }

        // Dirty-bucket read-only query BEFORE reindex must still match the oracle
        // without mutating the index or creating rows.
        assert_oracle_parity(components, queries);

        // Reindex dirty areas and re-verify invariants + clean fast-path parity.
        nw::reindex_area_spatials(components, both_areas);
        assert_bucket_invariants(components, area_a);
        assert_bucket_invariants(components, area_b);
        assert_oracle_parity(components, queries);
    }

    // Verify rebuild_area_spatials produces identical sorted buckets from scratch.
    EXPECT_EQ(nw::rebuild_area_spatials(components, both_areas), 2u);
    assert_bucket_invariants(components, area_a);
    assert_bucket_invariants(components, area_b);
}

TEST(SpatialQuery, AdversarialGeometryAndOutOfRangeBoundaries)
{
    auto& components = nw::kernel::objects().components();
    ScopedObjects scope;
    const auto area_id = scope.spawn(nw::ObjectType::area).id;

    // 1. All objects stacked at the exact same point (order must break ties by handle id).
    std::vector<nw::ObjectHandle> stacked;
    stacked.reserve(10);
    for (uint32_t i = 0; i < 10; ++i) {
        stacked.push_back(scope.spawn(nw::ObjectType::creature));
    }
    // Insert in reverse order so sort must restore ascending handle order.
    for (auto it = stacked.rbegin(); it != stacked.rend(); ++it) {
        ASSERT_TRUE(components.set_location(*it, make_location(area_id, {5.0f, 5.0f, 0.0f})));
    }
    std::vector<nw::ObjectHandle> expected_stacked = stacked;
    std::sort(expected_stacked.begin(), expected_stacked.end(),
        [](nw::ObjectHandle a, nw::ObjectHandle b) noexcept {
            return a.to_ull() < b.to_ull();
        });

    // 2. Extreme finite coordinates (float squared distance would overflow float32,
    // double math in AreaSpatialIndex must remain exact without overflow).
    const auto far_pos = scope.spawn(nw::ObjectType::creature);
    const auto far_neg = scope.spawn(nw::ObjectType::creature);
    ASSERT_TRUE(components.set_location(far_pos, make_location(area_id, {1.0e20f, 1.0e20f, 0.0f})));
    ASSERT_TRUE(components.set_location(far_neg, make_location(area_id, {-1.0e20f, -1.0e20f, 0.0f})));

    // 3. NaN / Inf positions rejected at set_position boundary.
    const float nan_val = std::numeric_limits<float>::quiet_NaN();
    const float inf_val = std::numeric_limits<float>::infinity();
    const auto guarded = stacked.front();
    EXPECT_FALSE(components.set_position(guarded, {nan_val, 0.0f, 0.0f}));
    EXPECT_FALSE(components.set_position(guarded, {0.0f, inf_val, 0.0f}));
    EXPECT_FALSE(components.set_position(guarded, {0.0f, 0.0f, -inf_val}));
    const auto* guarded_spatial = components.find_spatial(guarded);
    ASSERT_NE(guarded_spatial, nullptr);
    EXPECT_EQ(guarded_spatial->position, glm::vec3(5.0f, 5.0f, 0.0f));

    ASSERT_EQ(nw::reindex_area_spatials(components, std::span{&area_id, 1}), 1u);
    assert_bucket_invariants(components, area_id);

    // Zero radius at exact stacked point returns all 10 stacked handles in deterministic handle order.
    std::vector<nw::ObjectHandle> out;
    ASSERT_TRUE(nw::query_spatial_radius(components.spatial_index(),
        nw::SpatialRadiusQuery{
            .area = area_id,
            .center = {5.0f, 5.0f, 0.0f},
            .radius = 0.0f,
            .type_mask = nw::spatial_type_mask_creatures,
        },
        out));
    ASSERT_EQ(out.size(), 10u);
    for (size_t i = 0; i < 10u; ++i) {
        EXPECT_EQ(out[i], expected_stacked[i]);
    }

    // Extreme coordinate query matches only far_pos.
    ASSERT_TRUE(nw::query_spatial_radius(components.spatial_index(),
        nw::SpatialRadiusQuery{
            .area = area_id,
            .center = {1.0e20f, 1.0e20f, 0.0f},
            .radius = 10.0f,
            .type_mask = nw::spatial_type_mask_creatures,
        },
        out));
    ASSERT_EQ(out.size(), 1u);
    EXPECT_EQ(out[0], far_pos);

    // Radius larger than the stacked cluster returns all 10 stacked handles.
    ASSERT_TRUE(nw::query_spatial_radius(components.spatial_index(),
        nw::SpatialRadiusQuery{
            .area = area_id,
            .center = {5.0f, 5.0f, 0.0f},
            .radius = 10000.0f,
            .type_mask = nw::spatial_type_mask_creatures,
        },
        out));
    EXPECT_EQ(out.size(), 10u);

    // Out-of-range queries: negative radius, NaN/Inf center, Inf radius, invalid area.
    const std::array<nw::SpatialRadiusQuery, 6> bad_queries{{
        {.area = area_id, .center = {5.0f, 5.0f, 0.0f}, .radius = -0.01f},
        {.area = area_id, .center = {nan_val, 5.0f, 0.0f}, .radius = 5.0f},
        {.area = area_id, .center = {5.0f, inf_val, 0.0f}, .radius = 5.0f},
        {.area = area_id, .center = {5.0f, 5.0f, 0.0f}, .radius = inf_val},
        {.area = nw::object_invalid, .center = {5.0f, 5.0f, 0.0f}, .radius = 5.0f},
        {.area = static_cast<nw::ObjectID>(999999), .center = {5.0f, 5.0f, 0.0f}, .radius = 5.0f},
    }};
    std::array<nw::SpatialQueryRange, 6> ranges{};
    ASSERT_TRUE(nw::query_spatial_radius_batch(
        components.spatial_index(), bad_queries, out, ranges));
    EXPECT_TRUE(out.empty());
    for (size_t i = 0; i < 5; ++i) {
        EXPECT_FALSE(ranges[i].valid) << "bad query " << i;
        EXPECT_EQ(ranges[i].count, 0u);
    }
    // Non-existent (empty) area is a valid empty query.
    EXPECT_TRUE(ranges[5].valid);
    EXPECT_EQ(ranges[5].count, 0u);

    // Shape mismatch returns false without mutating out.
    std::array<nw::SpatialQueryRange, 2> short_ranges{};
    EXPECT_FALSE(nw::query_spatial_radius_batch(
        components.spatial_index(), bad_queries, out, short_ranges));
    EXPECT_FALSE(nw::query_spatial_radius_linear_oracle(
        components, bad_queries, out, short_ranges));
}

TEST(SpatialQuery, AreaMembershipAndSpatialEditPublicationResyncsIndex)
{
    auto& objects = nw::kernel::objects();
    auto& components = objects.components();

    auto* area = objects.make<nw::Area>();
    ASSERT_NE(area, nullptr);
    auto* c1 = objects.make<nw::Creature>();
    auto* c2 = objects.make<nw::Creature>();
    ASSERT_NE(c1, nullptr);
    ASSERT_NE(c2, nullptr);

    const auto area_id = area->handle().id;
    const auto h1 = c1->handle();
    const auto h2 = c2->handle();

    components.set_location(h1, make_location(area_id, {10.0f, 10.0f, 0.0f}));
    components.set_location(h2, make_location(area_id, {50.0f, 10.0f, 0.0f}));

    // Attach both creatures to area via prepared AreaMembership publication.
    std::string error;
    const std::array<nw::AreaMembershipRow, 2> attach_rows{{
        nw::AreaMembershipRow{.object = h1, .index = 0},
        nw::AreaMembershipRow{.object = h2, .index = 1},
    }};
    nw::PreparedAreaMemberships prepared_attach;
    ASSERT_TRUE(nw::prepare_area_memberships(objects, *area, attach_rows, true, prepared_attach, error)) << error;
    nw::publish_area_memberships(std::move(prepared_attach));
    EXPECT_GE(nw::reindex_area_spatials(components, std::span{&area_id, 1}), 1u);
    assert_bucket_invariants(components, area_id);

    // Move c2 next to c1 via the prepared ObjectSpatialFields publication path.
    const std::array<nw::ObjectSpatialAssignment, 1> edits{{
        nw::ObjectSpatialAssignment{
            .target = nw::ObjectSpatialTarget{h2, nw::ObjectSpatialField::position},
            .expected = {50.0f, 10.0f, 0.0f},
            .desired = {11.0f, 10.0f, 0.0f},
        },
    }};
    nw::PreparedObjectSpatialFields prepared_spatial;
    ASSERT_TRUE(nw::prepare_object_spatial_fields(
        edits, nw::kernel::services().generation(), prepared_spatial, error))
        << error;
    ASSERT_TRUE(nw::publish_object_spatial_fields(std::move(prepared_spatial)));

    const auto* bucket = components.spatial_index().find_area(area_id);
    ASSERT_NE(bucket, nullptr);
    EXPECT_TRUE(bucket->needs_sync);
    EXPECT_TRUE(bucket->dirty);

    EXPECT_EQ(nw::reindex_area_spatials(components, std::span{&area_id, 1}), 1u);
    assert_bucket_invariants(components, area_id);

    std::vector<nw::ObjectHandle> matched;
    ASSERT_TRUE(nw::query_spatial_radius(components.spatial_index(),
        nw::SpatialRadiusQuery{
            .area = area_id,
            .center = {10.5f, 10.0f, 0.0f},
            .radius = 2.0f,
            .type_mask = nw::spatial_type_mask_creatures,
        },
        matched));
    ASSERT_EQ(matched.size(), 2u);

    // Detach c2 via prepared AreaMembership publication and verify resync drops it.
    const std::array<nw::AreaMembershipRow, 1> detach_rows{{
        nw::AreaMembershipRow{.object = h2, .index = 1},
    }};
    nw::PreparedAreaMemberships prepared_detach;
    ASSERT_TRUE(nw::prepare_area_memberships(objects, *area, detach_rows, false, prepared_detach, error)) << error;
    nw::publish_area_memberships(std::move(prepared_detach));

    EXPECT_EQ(nw::reindex_area_spatials(components, std::span{&area_id, 1}), 1u);
    assert_bucket_invariants(components, area_id);

    ASSERT_TRUE(nw::query_spatial_radius(components.spatial_index(),
        nw::SpatialRadiusQuery{
            .area = area_id,
            .center = {10.5f, 10.0f, 0.0f},
            .radius = 2.0f,
            .type_mask = nw::spatial_type_mask_creatures,
        },
        matched));
    ASSERT_EQ(matched.size(), 1u);
    EXPECT_EQ(matched[0], h1);

    objects.destroy(h2);
    objects.destroy(h1);
    objects.destroy(area->handle());
}

TEST(SpatialQuery, SmallsCoreAreaExposesReadOnlyNeighborQueries)
{
    auto& objects = nw::kernel::objects();
    auto& components = objects.components();
    auto& rt = nw::kernel::runtime();

    auto* area = objects.make<nw::Area>();
    auto* near_creature = objects.make<nw::Creature>();
    auto* far_creature = objects.make<nw::Creature>();
    auto* near_placeable = objects.make<nw::Placeable>();
    ASSERT_NE(area, nullptr);
    ASSERT_NE(near_creature, nullptr);
    ASSERT_NE(far_creature, nullptr);
    ASSERT_NE(near_placeable, nullptr);

    const auto area_id = area->handle().id;
    components.set_location(near_creature->handle(), make_location(area_id, {20.0f, 20.0f, 0.0f}));
    components.set_location(far_creature->handle(), make_location(area_id, {90.0f, 90.0f, 0.0f}));
    components.set_location(near_placeable->handle(), make_location(area_id, {21.0f, 20.0f, 0.0f}));
    nw::reindex_area_spatials(components, std::span{&area_id, 1});

    const size_t spatial_count_before = components.spatial_count();

    const char* script_src = R"(
        import core.area as A;
        import core.array as Arr;

        fn test_creatures_count(area: Area): int {
            var hits = A.creatures_within(area, 20.0, 20.0, 0.0, 5.0);
            return Arr.len(hits);
        }

        fn test_all_objects_count(area: Area, mask: int): int {
            var hits = A.objects_within(area, 20.0, 20.0, 0.0, 5.0, mask);
            return Arr.len(hits);
        }

        fn test_invalid_radius_count(area: Area): int {
            var hits = A.creatures_within(area, 20.0, 20.0, 0.0, -1.0);
            return Arr.len(hits);
        }
    )";

    auto* script = rt.load_module_from_source("test.spatial_queries_smalls", script_src);
    ASSERT_NE(script, nullptr);
    ASSERT_EQ(script->errors(), 0u);

    auto area_val = nw::smalls::Value::make_object(area->handle());
    area_val.type_id = rt.object_subtype_for_tag(area->handle().type);

    const nw::Vector<nw::smalls::Value> area_args{area_val};
    auto r1 = rt.execute_script(script, "test_creatures_count", area_args);
    ASSERT_TRUE(r1.ok()) << r1.error_message;
    EXPECT_EQ(r1.value.data.ival, 1);

    const int32_t all_mask = static_cast<int32_t>(
        nw::spatial_type_mask_creatures | nw::spatial_type_bit(nw::ObjectType::placeable));
    const nw::Vector<nw::smalls::Value> all_args{area_val, nw::smalls::Value::make_int(all_mask)};
    auto r2 = rt.execute_script(script, "test_all_objects_count", all_args);
    ASSERT_TRUE(r2.ok()) << r2.error_message;
    EXPECT_EQ(r2.value.data.ival, 2);

    auto r3 = rt.execute_script(script, "test_invalid_radius_count", area_args);
    ASSERT_TRUE(r3.ok()) << r3.error_message;
    EXPECT_EQ(r3.value.data.ival, 0);

    // Smalls queries must never create spatial rows.
    EXPECT_EQ(components.spatial_count(), spatial_count_before);

    objects.destroy(near_placeable->handle());
    objects.destroy(far_creature->handle());
    objects.destroy(near_creature->handle());
    objects.destroy(area->handle());
}

} // namespace
