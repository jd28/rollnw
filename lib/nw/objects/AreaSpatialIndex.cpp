#include "AreaSpatialIndex.hpp"
#include "scale.hpp"

#include "ObjectComponentSystem.hpp"

#include <algorithm>
#include <cmath>

namespace nw {
namespace {

bool is_finite_vec3(glm::vec3 v) noexcept
{
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

bool valid_query(const SpatialRadiusQuery& q) noexcept
{
    return q.area != object_invalid
        && is_finite_vec3(q.center)
        && std::isfinite(q.radius)
        && q.radius >= 0.0f;
}

bool entry_less(const SpatialEntry& a, const SpatialEntry& b) noexcept
{
    if (a.x != b.x) {
        return a.x < b.x;
    }
    return a.object.to_ull() < b.object.to_ull();
}

void insertion_sort_entries(std::vector<SpatialEntry>& entries) noexcept
{
    const size_t n = entries.size();
    for (size_t i = 1; i < n; ++i) {
        const SpatialEntry key = entries[i];
        size_t j = i;
        while (j > 0 && entry_less(key, entries[j - 1])) {
            entries[j] = entries[j - 1];
            --j;
        }
        entries[j] = key;
    }
}

void rebuild_bucket_index_map(AreaSpatialBucket& bucket)
{
    bucket.index_by_handle.clear();
    bucket.index_by_handle.reserve(bucket.entries.size());
    for (size_t i = 0; i < bucket.entries.size(); ++i) {
        bucket.index_by_handle.emplace(bucket.entries[i].object.to_ull(), static_cast<uint32_t>(i));
    }
}

void sort_bucket_entries(AreaSpatialBucket& bucket)
{
    const size_t n = bucket.entries.size();
    if (n > 1) {
        if (static_cast<size_t>(bucket.churn_count) * 4u <= n) {
            insertion_sort_entries(bucket.entries);
        } else {
            std::sort(bucket.entries.begin(), bucket.entries.end(), entry_less);
        }
    }
    rebuild_bucket_index_map(bucket);
    bucket.dirty = false;
    bucket.needs_sync = false;
    bucket.churn_count = 0;
    ++bucket.generation;
}

void sync_bucket_from_components(const ObjectComponentSystem& components, ObjectID area_id,
    AreaSpatialBucket& bucket)
{
    bucket.entries.clear();
    bucket.max_creature_scale = 1.0f;
    for (const auto& row : components.spatial_rows()) {
        if (row.area != area_id || row.owner == ObjectHandle{} || !is_finite_vec3(row.position)) {
            continue;
        }
        if (spatial_type_bit(row.owner.type) & spatial_type_mask_creatures) {
            bucket.max_creature_scale = std::max(bucket.max_creature_scale, horizontal_scale(row.scale));
        }
        bucket.entries.push_back(SpatialEntry{
            .x = row.position.x,
            .y = row.position.y,
            .z = row.position.z,
            .type_bit = spatial_type_bit(row.owner.type),
            .object = row.owner,
        });
    }
    bucket.churn_count = static_cast<uint32_t>(bucket.entries.size());
    bucket.dirty = true;
    bucket.needs_sync = false;
}

void upsert_entry(AreaSpatialBucket& bucket, ObjectHandle obj, glm::vec3 position)
{
    if (obj == ObjectHandle{} || !is_finite_vec3(position)) {
        return;
    }
    const uint64_t key = obj.to_ull();
    const auto it = bucket.index_by_handle.find(key);
    if (it != bucket.index_by_handle.end() && it->second < bucket.entries.size()) {
        auto& entry = bucket.entries[it->second];
        if (entry.x != position.x || entry.y != position.y || entry.z != position.z) {
            const bool x_changed = entry.x != position.x;
            entry.x = position.x;
            entry.y = position.y;
            entry.z = position.z;
            if (x_changed) {
                bucket.dirty = true;
                if (bucket.churn_count < UINT32_MAX) {
                    ++bucket.churn_count;
                }
            }
        }
        return;
    }

    const uint32_t idx = static_cast<uint32_t>(bucket.entries.size());
    bucket.entries.push_back(SpatialEntry{
        .x = position.x,
        .y = position.y,
        .z = position.z,
        .type_bit = spatial_type_bit(obj.type),
        .object = obj,
    });
    bucket.index_by_handle.emplace(key, idx);
    bucket.dirty = true;
    if (bucket.churn_count < UINT32_MAX) {
        ++bucket.churn_count;
    }
}

void remove_entry(AreaSpatialBucket& bucket, ObjectHandle obj) noexcept
{
    const auto it = bucket.index_by_handle.find(obj.to_ull());
    if (it == bucket.index_by_handle.end()) {
        return;
    }
    const uint32_t idx = it->second;
    bucket.index_by_handle.erase(it);
    if (idx >= bucket.entries.size()) {
        return;
    }
    const uint32_t last = static_cast<uint32_t>(bucket.entries.size() - 1);
    if (idx != last) {
        bucket.entries[idx] = bucket.entries[last];
        auto moved = bucket.index_by_handle.find(bucket.entries[idx].object.to_ull());
        if (moved != bucket.index_by_handle.end()) {
            moved->second = idx;
        }
        bucket.dirty = true;
        if (bucket.churn_count < UINT32_MAX) {
            ++bucket.churn_count;
        }
    }
    bucket.entries.pop_back();
}

} // namespace

void AreaSpatialIndex::on_position_changed(ObjectID area, ObjectHandle obj, glm::vec3 position)
{
    if (area == object_invalid || obj == ObjectHandle{} || !is_finite_vec3(position)) {
        return;
    }
    upsert_entry(buckets[area], obj, position);
}

void AreaSpatialIndex::on_area_changed(ObjectID old_area, ObjectID new_area, ObjectHandle obj, glm::vec3 position)
{
    if (obj == ObjectHandle{}) {
        return;
    }
    if (old_area != object_invalid && old_area != new_area) {
        if (auto* old_bucket = find_area(old_area)) {
            remove_entry(*old_bucket, obj);
        }
    }
    if (new_area != object_invalid && is_finite_vec3(position)) {
        upsert_entry(buckets[new_area], obj, position);
    }
}

void AreaSpatialIndex::on_removed(ObjectID area, ObjectHandle obj) noexcept
{
    if (area == object_invalid || obj == ObjectHandle{}) {
        return;
    }
    if (auto* bucket = find_area(area)) {
        remove_entry(*bucket, obj);
    }
}

void AreaSpatialIndex::notify_membership_changed(ObjectID area) noexcept
{
    if (area == object_invalid) {
        return;
    }
    if (auto* bucket = find_area(area)) {
        bucket->needs_sync = true;
        bucket->dirty = true;
    }
}

void AreaSpatialIndex::clear() noexcept
{
    buckets.clear();
}

const AreaSpatialBucket* AreaSpatialIndex::find_area(ObjectID area) const noexcept
{
    const auto it = buckets.find(area);
    return it != buckets.end() ? &it->second : nullptr;
}

AreaSpatialBucket* AreaSpatialIndex::find_area(ObjectID area) noexcept
{
    const auto it = buckets.find(area);
    return it != buckets.end() ? &it->second : nullptr;
}

size_t reindex_area_spatials(ObjectComponentSystem& components, std::span<const ObjectID> areas)
{
    auto& index = components.spatial_index();
    size_t reindexed = 0;

    if (areas.empty()) {
        for (auto& [area_id, bucket] : index.buckets) {
            if (!bucket.dirty && !bucket.needs_sync) {
                continue;
            }
            if (bucket.needs_sync) {
                sync_bucket_from_components(components, area_id, bucket);
            }
            sort_bucket_entries(bucket);
            ++reindexed;
        }
        return reindexed;
    }

    for (const ObjectID area_id : areas) {
        if (area_id == object_invalid) {
            continue;
        }
        auto* bucket = index.find_area(area_id);
        if (!bucket) {
            auto& created = index.buckets[area_id];
            sync_bucket_from_components(components, area_id, created);
            sort_bucket_entries(created);
            ++reindexed;
            continue;
        }
        if (!bucket->dirty && !bucket->needs_sync) {
            continue;
        }
        if (bucket->needs_sync) {
            sync_bucket_from_components(components, area_id, *bucket);
        }
        sort_bucket_entries(*bucket);
        ++reindexed;
    }
    return reindexed;
}

size_t rebuild_area_spatials(ObjectComponentSystem& components, std::span<const ObjectID> areas)
{
    auto& index = components.spatial_index();
    if (areas.empty()) {
        index.clear();
        for (const auto& row : components.spatial_rows()) {
            if (row.area == object_invalid || row.owner == ObjectHandle{} || !is_finite_vec3(row.position)) {
                continue;
            }
            auto& bucket = index.buckets[row.area];
            if (spatial_type_bit(row.owner.type) & spatial_type_mask_creatures) {
                bucket.max_creature_scale = std::max(bucket.max_creature_scale, horizontal_scale(row.scale));
            }
            bucket.entries.push_back(SpatialEntry{
                .x = row.position.x,
                .y = row.position.y,
                .z = row.position.z,
                .type_bit = spatial_type_bit(row.owner.type),
                .object = row.owner,
            });
        }
        size_t rebuilt = 0;
        for (auto& [area_id, bucket] : index.buckets) {
            (void)area_id;
            bucket.churn_count = static_cast<uint32_t>(bucket.entries.size());
            sort_bucket_entries(bucket);
            ++rebuilt;
        }
        return rebuilt;
    }

    size_t rebuilt = 0;
    for (const ObjectID area_id : areas) {
        if (area_id == object_invalid) {
            continue;
        }
        auto& bucket = index.buckets[area_id];
        sync_bucket_from_components(components, area_id, bucket);
        sort_bucket_entries(bucket);
        ++rebuilt;
    }
    return rebuilt;
}

bool query_spatial_radius_batch(const AreaSpatialIndex& index,
    std::span<const SpatialRadiusQuery> queries,
    std::vector<ObjectHandle>& out_handles,
    std::span<SpatialQueryRange> out_ranges)
{
    if (queries.size() != out_ranges.size()) {
        return false;
    }
    out_handles.clear();

    for (size_t qi = 0; qi < queries.size(); ++qi) {
        const auto& q = queries[qi];
        const uint32_t start_offset = static_cast<uint32_t>(out_handles.size());
        if (!valid_query(q)) {
            out_ranges[qi] = SpatialQueryRange{.offset = start_offset, .count = 0, .valid = false};
            continue;
        }

        const auto* bucket = index.find_area(q.area);
        if (!bucket || bucket->entries.empty() || q.type_mask == 0) {
            out_ranges[qi] = SpatialQueryRange{.offset = start_offset, .count = 0, .valid = true};
            continue;
        }

        const double cx = static_cast<double>(q.center.x);
        const double cy = static_cast<double>(q.center.y);
        const double cz = static_cast<double>(q.center.z);
        const double r = static_cast<double>(q.radius);
        const double r2 = r * r;
        const double min_x = cx - r;
        const double max_x = cx + r;

        if (!bucket->dirty) {
            // Fast path: binary search lower bound on X, walk forward while x <= cx + r.
            const auto& entries = bucket->entries;
            auto it = std::lower_bound(entries.begin(), entries.end(), min_x,
                [](const SpatialEntry& entry, double bound) noexcept {
                    return static_cast<double>(entry.x) < bound;
                });
            for (; it != entries.end() && static_cast<double>(it->x) <= max_x; ++it) {
                if ((it->type_bit & q.type_mask) == 0) {
                    continue;
                }
                const double dy = static_cast<double>(it->y) - cy;
                if (std::abs(dy) > r) {
                    continue;
                }
                const double dz = static_cast<double>(it->z) - cz;
                if (std::abs(dz) > r) {
                    continue;
                }
                const double dx = static_cast<double>(it->x) - cx;
                if (dx * dx + dy * dy + dz * dz <= r2) {
                    out_handles.push_back(it->object);
                }
            }
        } else {
            // Read-only fallback when queried before reindex: scan without mutating,
            // and sort the matched slice deterministically by (x, handle).
            std::vector<SpatialEntry> matched;
            for (const auto& entry : bucket->entries) {
                if ((entry.type_bit & q.type_mask) == 0) {
                    continue;
                }
                const double ex = static_cast<double>(entry.x);
                if (ex < min_x || ex > max_x) {
                    continue;
                }
                const double dy = static_cast<double>(entry.y) - cy;
                if (std::abs(dy) > r) {
                    continue;
                }
                const double dz = static_cast<double>(entry.z) - cz;
                if (std::abs(dz) > r) {
                    continue;
                }
                const double dx = ex - cx;
                if (dx * dx + dy * dy + dz * dz <= r2) {
                    matched.push_back(entry);
                }
            }
            std::sort(matched.begin(), matched.end(), entry_less);
            for (const auto& entry : matched) {
                out_handles.push_back(entry.object);
            }
        }

        out_ranges[qi] = SpatialQueryRange{
            .offset = start_offset,
            .count = static_cast<uint32_t>(out_handles.size()) - start_offset,
            .valid = true,
        };
    }

    return true;
}

bool query_spatial_radius(const AreaSpatialIndex& index,
    const SpatialRadiusQuery& query,
    std::vector<ObjectHandle>& out_handles)
{
    SpatialQueryRange range{};
    return query_spatial_radius_batch(index, std::span{&query, 1}, out_handles, std::span{&range, 1})
        && range.valid;
}

bool query_spatial_radius_linear_oracle(const ObjectComponentSystem& components,
    std::span<const SpatialRadiusQuery> queries,
    std::vector<ObjectHandle>& out_handles,
    std::span<SpatialQueryRange> out_ranges)
{
    if (queries.size() != out_ranges.size()) {
        return false;
    }
    out_handles.clear();

    std::vector<SpatialEntry> matched;
    const auto rows = components.spatial_rows();

    for (size_t qi = 0; qi < queries.size(); ++qi) {
        const auto& q = queries[qi];
        const uint32_t start_offset = static_cast<uint32_t>(out_handles.size());
        if (!valid_query(q)) {
            out_ranges[qi] = SpatialQueryRange{.offset = start_offset, .count = 0, .valid = false};
            continue;
        }
        if (q.type_mask == 0) {
            out_ranges[qi] = SpatialQueryRange{.offset = start_offset, .count = 0, .valid = true};
            continue;
        }

        matched.clear();
        const double cx = static_cast<double>(q.center.x);
        const double cy = static_cast<double>(q.center.y);
        const double cz = static_cast<double>(q.center.z);
        const double r = static_cast<double>(q.radius);
        const double r2 = r * r;

        for (const auto& row : rows) {
            if (row.area != q.area || row.owner == ObjectHandle{} || !is_finite_vec3(row.position)) {
                continue;
            }
            const uint32_t type_bit = spatial_type_bit(row.owner.type);
            if ((type_bit & q.type_mask) == 0) {
                continue;
            }
            const double dx = static_cast<double>(row.position.x) - cx;
            const double dy = static_cast<double>(row.position.y) - cy;
            const double dz = static_cast<double>(row.position.z) - cz;
            if (dx * dx + dy * dy + dz * dz <= r2) {
                matched.push_back(SpatialEntry{
                    .x = row.position.x,
                    .y = row.position.y,
                    .z = row.position.z,
                    .type_bit = type_bit,
                    .object = row.owner,
                });
            }
        }

        std::sort(matched.begin(), matched.end(), entry_less);
        out_handles.reserve(out_handles.size() + matched.size());
        for (const auto& entry : matched) {
            out_handles.push_back(entry.object);
        }
        out_ranges[qi] = SpatialQueryRange{
            .offset = start_offset,
            .count = static_cast<uint32_t>(out_handles.size()) - start_offset,
            .valid = true,
        };
    }

    return true;
}

} // namespace nw
