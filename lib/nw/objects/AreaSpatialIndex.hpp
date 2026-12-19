#pragma once

#include "ObjectHandle.hpp"

#include <absl/container/flat_hash_map.h>
#include <glm/vec3.hpp>

#include <cstddef>
#include <cstdint>
#include <span>
#include <type_traits>
#include <vector>

namespace nw {

struct ObjectComponentSystem;

constexpr uint32_t spatial_type_mask_all = 0xFFFFFFFFu;

constexpr uint32_t spatial_type_bit(ObjectType type) noexcept
{
    const uint32_t raw = static_cast<uint32_t>(type);
    return raw < 32u ? (1u << raw) : 0u;
}

constexpr uint32_t spatial_type_mask_creatures = spatial_type_bit(ObjectType::creature)
    | spatial_type_bit(ObjectType::player);

// Compact 24-byte spatial sweep entry, sorted deterministically by
// (x, object.to_ull()) during per-area spatial reindex. Derived state only;
// never serialized.
struct SpatialEntry {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    uint32_t type_bit = 0;
    ObjectHandle object{};
};
static_assert(sizeof(SpatialEntry) == 24);
static_assert(std::is_trivially_copyable_v<SpatialEntry>);

struct SpatialRadiusQuery {
    ObjectID area = object_invalid;
    glm::vec3 center{0.0f};
    float radius = 0.0f;
    uint32_t type_mask = spatial_type_mask_creatures;
};

struct SpatialQueryRange {
    uint32_t offset = 0;
    uint32_t count = 0;
    bool valid = false;
};

struct AreaSpatialBucket {
    std::vector<SpatialEntry> entries;
    absl::flat_hash_map<uint64_t, uint32_t> index_by_handle;
    uint64_t generation = 0;
    uint32_t churn_count = 0;
    // Conservative horizontal bound for scale-aware radius queries.
    float max_creature_scale = 1.0f;
    bool dirty = false;
    bool needs_sync = false;
};

// Per-area sorted-X sweep-and-prune index owned by ObjectComponentSystem.
// Driven by set_position / set_area / set_location / remove_spatial and
// publish_area_memberships choke points. Mutations mark areas dirty without
// sorting eagerly; reindex_area_spatials resorts dirty areas once per tick.
// Read-only queries take const references and never mutate or create rows.
struct AreaSpatialIndex {
    absl::flat_hash_map<ObjectID, AreaSpatialBucket> buckets;

    void on_position_changed(ObjectID area, ObjectHandle obj, glm::vec3 position);
    void on_area_changed(ObjectID old_area, ObjectID new_area, ObjectHandle obj, glm::vec3 position);
    void on_removed(ObjectID area, ObjectHandle obj) noexcept;

    // Noexcept hook for already-prepared AreaMembership publication. Marks an
    // existing bucket for resync on the next reindex without allocating.
    void notify_membership_changed(ObjectID area) noexcept;

    void clear() noexcept;

    [[nodiscard]] const AreaSpatialBucket* find_area(ObjectID area) const noexcept;
    [[nodiscard]] AreaSpatialBucket* find_area(ObjectID area) noexcept;
};

// Reindexes dirty areas in place (or all dirty areas when `areas` is empty).
// Syncs any membership-dirty buckets from ObjectComponentSystem::spatial_
// without creating rows, then restores total order (x, object.to_ull()) via
// insertion sort for low churn (<=25% moved) or std::sort for high churn.
// Returns the number of areas reindexed.
size_t reindex_area_spatials(ObjectComponentSystem& components,
    std::span<const ObjectID> areas = {});

// Rebuilds the specified areas from scratch from ObjectComponentSystem::spatial_
// (useful after area load or checkpoint restore). Empty span rebuilds every
// area present in ObjectComponentSystem::spatial_.
size_t rebuild_area_spatials(ObjectComponentSystem& components,
    std::span<const ObjectID> areas = {});

// Batch radius query against the per-area sorted-X index (Phase 1).
// Clears out_handles on entry. Mismatched queries/out_ranges returns false
// without mutating outputs. Invalid/non-finite centers, negative radii, or
// invalid areas produce valid=false and count=0 for that query row.
// Clean buckets run O(log N + K) binary search on X with |dy|/|dz| rejection
// and squared-distance check; dirty/unsynced buckets fall back to a read-only
// scan so queries never return stale garbage or mutate the index.
bool query_spatial_radius_batch(const AreaSpatialIndex& index,
    std::span<const SpatialRadiusQuery> queries,
    std::vector<ObjectHandle>& out_handles,
    std::span<SpatialQueryRange> out_ranges);

// Singular thin wrapper over query_spatial_radius_batch (count = 1).
bool query_spatial_radius(const AreaSpatialIndex& index,
    const SpatialRadiusQuery& query,
    std::vector<ObjectHandle>& out_handles);

// Phase 0 linear-scan reference oracle over ObjectComponentSystem::spatial_.
// Kept permanently as differential-test oracle and benchmark control.
// Read-only: never calls get_or_create_spatial(). Output handles per query are
// sorted by (x, object.to_ull()) for exact order parity with the sorted index.
bool query_spatial_radius_linear_oracle(const ObjectComponentSystem& components,
    std::span<const SpatialRadiusQuery> queries,
    std::vector<ObjectHandle>& out_handles,
    std::span<SpatialQueryRange> out_ranges);

} // namespace nw
