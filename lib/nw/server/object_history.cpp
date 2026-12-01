#include "object_history.hpp"

#include "../kernel/Kernel.hpp"
#include "../objects/ObjectManager.hpp"
#include "../smalls/runtime.hpp"
#include "../util/error_context.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <numeric>
#include <tuple>
#include <type_traits>
#include <utility>

namespace nw::server {
namespace {

void charge(size_t& bytes, size_t count, size_t width, size_t limit)
{
    require_with_context(bytes <= limit && count <= (limit - bytes) / width, "Object history owned storage exceeds its bound");
    bytes += count * width;
}

void initialized(const ObjectHistory& history)
{
    require_with_context(history.world() && history.generation() && history.runtime_generation() && history.mutation_serial(),
        "Object history is not bound");
    require_with_context(history.mutation_serial() < UINT64_MAX, "Object history mutation serial exhausted");
}

size_t stream_index(std::span<const ObjectHistoryStream> streams, int64_t stream)
{
    const auto found = std::ranges::lower_bound(streams, stream, {}, &ObjectHistoryStream::stream);
    return found != streams.end() && found->stream == stream ? static_cast<size_t>(found - streams.begin()) : streams.size();
}

size_t entry_index(std::span<const ObjectHistoryEntry> entries, int64_t operation)
{
    const auto found = std::ranges::lower_bound(entries, operation, {}, &ObjectHistoryEntry::operation);
    return found != entries.end() && found->operation == operation ? static_cast<size_t>(found - entries.begin()) : entries.size();
}

auto variable_key(const VariableAssignmentEffect& row)
{
    return std::tuple{row.owner, std::string_view(row.values.expected.name), row.values.expected.type};
}

bool changed(const ObjectAssignmentEffects& effects) noexcept
{
    return !effects.records.fields.empty() || !effects.arrays.fields.empty() || !effects.propsets.fields.empty() || !effects.localized.empty() || !effects.strrefs.empty() || !effects.strings.empty() || !effects.spatial.empty() || !effects.spawns.empty() || !effects.variables.empty() || !effects.placements.empty() || !effects.tiles.fields.empty();
}

size_t entry_bytes(const ObjectHistoryEntry& entry, const ObjectAssignmentEffects& effects)
{
    size_t bytes = 0;
    const auto add = [&](size_t count, size_t width) { charge(bytes, count, width, object_history_stream_bytes_limit); };
    add(effects.dependencies.fields.capacity(), sizeof(PropsetBaselineField));
    add(effects.dependencies.versions.capacity(), sizeof(uint64_t));
    add(effects.dependencies.elements.capacity(), sizeof(uint32_t));
    add(effects.dependencies.expected.integers.capacity(), sizeof(int32_t));
    add(effects.dependencies.expected.reals.capacity(), sizeof(float));
    add(effects.dependencies.expected.booleans.capacity(), sizeof(uint8_t));
    add(effects.propsets.fields.capacity(), sizeof(PropsetAssignmentEffect));
    for (const auto* side : {&effects.propsets.before, &effects.propsets.after}) {
        add(side->integers.capacity(), sizeof(int32_t));
        add(side->reals.capacity(), sizeof(float));
        add(side->booleans.capacity(), sizeof(uint8_t));
    }
    add(effects.arrays.fields.capacity(), sizeof(PropsetArrayAssignmentField));
    for (const auto* side : {&effects.arrays.expected, &effects.arrays.desired}) {
        add(side->integers.capacity(), sizeof(int32_t));
        add(side->reals.capacity(), sizeof(float));
        add(side->booleans.capacity(), sizeof(uint8_t));
        add(side->resources.capacity(), sizeof(std::string));
        for (const auto& value : side->resources) {
            add(value.capacity() + 1, 1);
        }
    }
    add(effects.records.fields.capacity(), sizeof(PropsetRecordAssignmentField));
    for (const auto& row : effects.records.fields) {
        for (const auto* page : {&row.expected, &row.desired}) {
            add(page->schema.capacity() + 1, 1);
            add(page->columns.capacity(), sizeof(smalls::RecordColumn));
            for (const auto& column : page->columns) {
                add(column.name.capacity() + column.declared_type.capacity() + column.element_type.capacity() + 3, 1);
            }
            add(page->integers.capacity(), sizeof(int32_t));
            add(page->reals.capacity(), sizeof(float));
            add(page->booleans.capacity(), sizeof(uint8_t));
            add(page->strings.capacity(), sizeof(std::string));
            for (const auto& value : page->strings) {
                add(value.capacity() + 1, 1);
            }
            add(page->objects.capacity(), sizeof(ObjectHandle));
        }
    }
    add(entry.record_guards.capacity(), sizeof(uint64_t));
    add(entry.record_order.capacity(), sizeof(uint32_t));
    add(entry.array_guards.capacity(), sizeof(uint64_t));
    add(entry.array_order.capacity(), sizeof(uint32_t));
    add(effects.localized.capacity(), sizeof(LocalizedTextAssignmentEffect));
    add(effects.strrefs.capacity(), sizeof(StrrefAssignmentEffect));
    add(effects.strings.capacity(), sizeof(StringAssignmentEffect));
    add(effects.spatial.capacity(), sizeof(SpatialAssignmentEffect));
    add(effects.spawns.capacity(), sizeof(SpawnAssignmentEffect));
    add(effects.variables.capacity(), sizeof(VariableAssignmentEffect));
    add(effects.placements.capacity(), sizeof(PlacementAssignmentEffect));
    add(effects.tiles.fields.capacity(), sizeof(TileAssignmentEffect));
    add(effects.tiles.grids.capacity(), sizeof(TileGridIdentity));
    for (const auto& row : effects.variables) {
        add(row.values.expected.name.capacity() + row.values.expected.string.capacity() + 2, 1);
        add(row.values.desired.name.capacity() + row.values.desired.string.capacity() + 2, 1);
    }
    for (const auto& row : effects.spawns) {
        add(row.expected.capacity(), sizeof(ObjectSpawnPoint));
        add(row.desired.capacity(), sizeof(ObjectSpawnPoint));
    }
    for (const auto& row : effects.localized) {
        add(row.expected.capacity(), 1);
        add(1, 1);
        add(row.desired.capacity(), 1);
        add(1, 1);
    }
    for (const auto& row : effects.strings) {
        add(row.expected.capacity() + 1, 1);
        add(row.desired.capacity() + 1, 1);
    }
    add(entry.primitive_guards.capacity(), sizeof(uint64_t));
    add(entry.localized_guards.capacity(), sizeof(uint64_t));
    add(entry.strref_guards.capacity(), sizeof(uint64_t));
    add(entry.string_guards.capacity(), sizeof(uint64_t));
    add(entry.spatial_guards.capacity(), sizeof(uint64_t));
    add(entry.spawn_guards.capacity(), sizeof(uint64_t));
    add(entry.variable_guards.capacity(), sizeof(uint64_t));
    add(entry.placement_guards.capacity(), sizeof(uint64_t));
    add(entry.tile_guards.capacity(), sizeof(uint64_t));
    add(entry.primitive_order.capacity(), sizeof(uint32_t));
    add(entry.localized_order.capacity(), sizeof(uint32_t));
    add(entry.strref_order.capacity(), sizeof(uint32_t));
    add(entry.string_order.capacity(), sizeof(uint32_t));
    add(entry.spatial_order.capacity(), sizeof(uint32_t));
    add(entry.spawn_order.capacity(), sizeof(uint32_t));
    add(entry.variable_order.capacity(), sizeof(uint32_t));
    add(entry.placement_order.capacity(), sizeof(uint32_t));
    add(entry.tile_order.capacity(), sizeof(uint32_t));
    add(entry.owners.capacity(), sizeof(ObjectHandle));
    add(entry.memberships.members.capacity(), sizeof(ObjectMembershipEffect));
    add(entry.memberships.collections.capacity(), sizeof(ObjectMembershipVersion));
    add(entry.membership_guards.capacity(), sizeof(uint64_t));
    for (const auto& row : entry.memberships.members) {
        add(row.archive.capacity() + 1, 1);
    }
    return bytes;
}

auto primitive_key(const PropsetAssignmentEffect& row) noexcept { return std::tie(row.target, row.element); }

bool restored_primitive(const PropsetAssignmentEffects& other, const PropsetAssignmentEffect& a,
    const PropsetAssignmentEffects& selected, const PropsetAssignmentEffect& b) noexcept
{
    if (a.primitive != b.primitive) { return false; }
    switch (a.primitive) {
    case smalls::PropsetPrimitive::integer:
        return other.after.integers[a.offset] == selected.before.integers[b.offset];
    case smalls::PropsetPrimitive::real:
        return std::bit_cast<uint32_t>(other.after.reals[a.offset]) == std::bit_cast<uint32_t>(selected.before.reals[b.offset]);
    case smalls::PropsetPrimitive::boolean:
        return other.after.booleans[a.offset] == selected.before.booleans[b.offset];
    case smalls::PropsetPrimitive::resref:
        return false;
    }
    return false;
}

uint64_t before_version(const PropsetRecordAssignmentField& row) { return row.version; }
uint64_t after_version(const PropsetRecordAssignmentField& row) { return row.version + 1; }

bool restored_records(const PropsetRecordAssignmentField& a, const PropsetRecordAssignmentField& b)
{
    return a.desired == b.expected && std::ranges::equal(std::as_bytes(std::span{a.desired.reals}), std::as_bytes(std::span{b.expected.reals}));
}

// Array effects retain the pre-commit revision; other partitions store both.
uint64_t before_version(const PropsetArrayAssignmentField& row) { return row.version; }
uint64_t after_version(const PropsetArrayAssignmentField& row) { return row.version + 1; }
template <typename T>
uint64_t before_version(const T& row) { return row.before_version; }
template <typename T>
uint64_t after_version(const T& row) { return row.after_version; }

bool restored_array(const PropsetArrayAssignmentBatch& other, const PropsetArrayAssignmentField& a,
    const PropsetArrayAssignmentBatch& selected, const PropsetArrayAssignmentField& b) noexcept
{
    if (a.primitive != b.primitive || a.after_count != b.before_count) { return false; }
    const auto equal = [&](const auto& left, const auto& right) {
        for (size_t i = 0; i < a.after_count; ++i) {
            if (left[a.after_offset + i] != right[b.before_offset + i]) { return false; }
        }
        return true;
    };
    switch (a.primitive) {
    case smalls::PropsetPrimitive::integer:
        return equal(other.desired.integers, selected.expected.integers);
    case smalls::PropsetPrimitive::boolean:
        return equal(other.desired.booleans, selected.expected.booleans);
    case smalls::PropsetPrimitive::resref:
        return equal(other.desired.resources, selected.expected.resources);
    case smalls::PropsetPrimitive::real:
        for (size_t i = 0; i < a.after_count; ++i) {
            if (std::bit_cast<uint32_t>(other.desired.reals[a.after_offset + i])
                != std::bit_cast<uint32_t>(selected.expected.reals[b.before_offset + i])) { return false; }
        }
        return true;
    }
    return false;
}

std::vector<uint32_t> discarded_entries(const ObjectHistoryStream& stream, std::span<const ObjectHistoryReference> input)
{
    require_with_context(input.size() <= object_history_entries_limit, "Object history discard batch exceeds 128 references");
    std::vector<int64_t> operations;
    operations.reserve(input.size());
    std::vector<uint32_t> result;
    result.reserve(input.size());
    for (const auto& row : input) {
        ERRARE("[server/history] discard stream={} operation={}", row.stream, row.operation);
        require_with_context(row.stream == stream.stream && row.operation > 0 && row.operation <= stream.accepted_sequence,
            "Object history discard is foreign, invalid or not a past operation");
        operations.push_back(row.operation);
        const auto index = entry_index(stream.entries, row.operation);
        if (index == stream.entries.size()) { continue; }
        require_with_context(stream.entries[index].phase == ObjectHistoryPhase::undone, "Object history discard requires an undone entry");
        result.push_back(static_cast<uint32_t>(index));
    }
    std::ranges::sort(operations);
    require_with_context(std::ranges::adjacent_find(operations) == operations.end(), "Repeated object history discard reference");
    std::ranges::sort(result);
    return result;
}

} // namespace

bool detail::plan_object_history_retention(std::span<const size_t> entry_bytes, std::span<const uint32_t> discarded,
    uint32_t replacement, size_t candidate_bytes, size_t stream_header_bytes, size_t other_bytes,
    ObjectHistoryRetention& output, std::string& error)
{
    ERRARE("[server/history] plan retention entries={} discards={} replacement={} candidate_bytes={} headers={} other_bytes={}",
        entry_bytes.size(), discarded.size(), replacement, candidate_bytes, stream_header_bytes, other_bytes);
    try {
        require_with_context(entry_bytes.size() <= object_history_entries_limit && discarded.size() <= entry_bytes.size(),
            "Object history retention rows exceed 128 entries");
        require_with_context(replacement == UINT32_MAX || replacement < entry_bytes.size(), "Object history replacement index is invalid");
        require_with_context(stream_header_bytes <= object_history_stream_bytes_limit && other_bytes <= object_history_bytes_limit,
            "Object history retention base accounting is invalid");
        std::array<bool, object_history_entries_limit> removed{};
        for (const auto index : discarded) {
            require_with_context(index < entry_bytes.size() && index != replacement && !removed[index],
                "Object history discard indices are invalid, repeated or protected");
            removed[index] = true;
        }
        size_t original = stream_header_bytes;
        for (const auto bytes : entry_bytes) {
            charge(original, bytes, 1, object_history_stream_bytes_limit);
        }
        require_with_context(original <= object_history_bytes_limit - other_bytes, "Object history original global accounting exceeds 512 MiB");
        ObjectHistoryRetention staged;
        staged.entry_count = 1;
        staged.payload_bytes = candidate_bytes;
        require_with_context(candidate_bytes <= object_history_stream_bytes_limit - stream_header_bytes,
            "Object history candidate cannot fit within 32 MiB");
        // Existing storage is bounded, so this temporary sum is at most 64 MiB.
        for (size_t i = 0; i < entry_bytes.size(); ++i) {
            if (i == replacement || removed[i]) { continue; }
            staged.payload_bytes += entry_bytes[i];
            ++staged.entry_count;
        }
        for (size_t i = 0; i < entry_bytes.size()
            && (staged.entry_count > object_history_entries_limit
                || staged.payload_bytes > object_history_stream_bytes_limit - stream_header_bytes);
            ++i) {
            if (i == replacement || removed[i]) { continue; }
            removed[i] = true;
            staged.payload_bytes -= entry_bytes[i];
            --staged.entry_count;
        }
        require_with_context(staged.entry_count <= object_history_entries_limit
                && staged.payload_bytes <= object_history_stream_bytes_limit - stream_header_bytes,
            "Object history retained entries cannot fit within stream limits");
        staged.stream_bytes = stream_header_bytes + staged.payload_bytes;
        require_with_context(staged.stream_bytes <= object_history_bytes_limit - other_bytes,
            "Object history global retained storage exceeds 512 MiB");
        staged.total_bytes = other_bytes + staged.stream_bytes;
        staged.expired.reserve(entry_bytes.size() + 1 - staged.entry_count - (replacement != UINT32_MAX));
        for (size_t i = 0; i < entry_bytes.size(); ++i) {
            if (removed[i]) { staged.expired.push_back(static_cast<uint32_t>(i)); }
        }
        output = std::move(staged);
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

ObjectHistory::ObjectHistory(ObjectHistory&& other) noexcept
{
    *this = std::move(other);
}

ObjectHistory& ObjectHistory::operator=(ObjectHistory&& other) noexcept
{
    if (this != &other) {
        world_ = std::exchange(other.world_, 0);
        generation_ = std::exchange(other.generation_, 0);
        runtime_generation_ = std::exchange(other.runtime_generation_, 0);
        mutation_serial_ = std::exchange(other.mutation_serial_, 0);
        bytes_ = std::exchange(other.bytes_, 0);
        streams_ = std::move(other.streams_);
    }
    return *this;
}

const ObjectHistoryEntry* ObjectHistory::find(ObjectHistoryReference reference) const noexcept
{
    const auto stream = stream_index(streams_, reference.stream);
    if (stream == streams_.size()) { return nullptr; }
    const auto& entries = streams_[stream].entries;
    const auto entry = entry_index(entries, reference.operation);
    return entry == entries.size() ? nullptr : &entries[entry];
}

bool bind_object_history(const PropsetBindings& propsets, const TextBindings& texts, ObjectHistory& output,
    std::vector<ObjectHistoryReference>& expired, std::string& error)
{
    ERRARE("[server/history] bind world={} generation={}", propsets.manifest().world, propsets.manifest().generation);
    try {
        require_with_context(texts.world() && texts.generation() && texts.runtime_generation()
                && propsets.manifest().world == texts.world() && propsets.manifest().generation == texts.generation()
                && propsets.runtime_generation() == texts.runtime_generation(),
            "Object history requires matching primitive and text declaration epochs");
        require_with_context(!output.world_ || output.world_ != texts.world() || output.generation_ < texts.generation(),
            "Object history reset requires a new world or greater schema generation");
        ObjectHistory staged;
        staged.streams_.reserve(object_history_streams_limit);
        charge(staged.bytes_, staged.streams_.capacity(), sizeof(ObjectHistoryStream), object_history_bytes_limit);
        staged.world_ = texts.world();
        staged.generation_ = texts.generation();
        staged.runtime_generation_ = texts.runtime_generation();
        staged.mutation_serial_ = 1;
        std::vector<ObjectHistoryReference> removed;
        for (const auto& stream : output.streams_) {
            for (const auto& entry : stream.entries) {
                removed.push_back({stream.stream, entry.operation});
            }
        }
        output = std::move(staged);
        expired = std::move(removed);
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool register_object_history_streams(ObjectHistory& history, std::span<const ObjectHistoryStreamRegistration> input, std::string& error)
{
    ERRARE("[server/history] register streams={}", input.size());
    try {
        initialized(history);
        require_with_context(input.size() <= object_history_streams_limit - history.streams_.size(), "Object history exceeds 256 registered streams");
        std::vector<ObjectHistoryStreamRegistration> registrations(input.begin(), input.end());
        std::ranges::sort(registrations, {}, &ObjectHistoryStreamRegistration::stream);
        std::vector<ObjectHistoryStream> staged;
        staged.reserve(registrations.size());
        size_t total_bytes = history.bytes_;
        for (size_t i = 0; i < registrations.size(); ++i) {
            const auto& row = registrations[i];
            ERRARE("[server/history] register stream={} accepted_floor={}", row.stream, row.accepted_floor);
            require_with_context(row.stream > 0 && row.accepted_floor >= 0, "Invalid trusted object history stream or accepted floor");
            require_with_context(!i || registrations[i - 1].stream != row.stream, "Repeated object history stream registration");
            require_with_context(stream_index(history.streams_, row.stream) == history.streams_.size(), "Object history stream is already registered");
            ObjectHistoryStream stream;
            stream.stream = row.stream;
            stream.accepted_sequence = row.accepted_floor;
            stream.entries.reserve(object_history_entries_limit);
            charge(stream.bytes, stream.entries.capacity(), sizeof(ObjectHistoryEntry), object_history_stream_bytes_limit);
            charge(total_bytes, stream.bytes, 1, object_history_bytes_limit);
            staged.push_back(std::move(stream));
        }
        if (!staged.empty()) {
            static_assert(std::is_nothrow_default_constructible_v<ObjectHistoryStream>);
            static_assert(std::is_nothrow_move_assignable_v<ObjectHistoryStream>);
            size_t old = history.streams_.size(), added = staged.size(), destination = old + added;
            require_with_context(destination <= history.streams_.capacity(), "Object history stream header reservation changed");
            history.streams_.resize(destination);
            while (added) {
                if (old && staged[added - 1].stream < history.streams_[old - 1].stream) {
                    history.streams_[--destination] = std::move(history.streams_[--old]);
                } else {
                    history.streams_[--destination] = std::move(staged[--added]);
                }
            }
            history.bytes_ = total_bytes;
            ++history.mutation_serial_;
        }
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool retire_object_history_streams(ObjectHistory& history, std::span<const int64_t> input,
    std::vector<ObjectHistoryReference>& expired, std::string& error)
{
    ERRARE("[server/history] retire streams={}", input.size());
    try {
        initialized(history);
        require_with_context(input.size() <= object_history_streams_limit, "Object history retirement exceeds 256 streams");
        std::array<bool, object_history_streams_limit> removed{};
        for (const auto stream : input) {
            ERRARE("[server/history] retire stream={}", stream);
            const auto index = stream_index(history.streams_, stream);
            require_with_context(stream > 0 && index < history.streams_.size() && !removed[index],
                "Object history retirement requires unique registered streams");
            removed[index] = true;
        }
        size_t next_bytes = history.bytes_;
        std::vector<ObjectHistoryReference> references;
        for (size_t i = 0; i < history.streams_.size(); ++i) {
            if (!removed[i]) { continue; }
            const auto& stream = history.streams_[i];
            next_bytes -= stream.bytes;
            for (const auto& entry : stream.entries) {
                references.push_back({stream.stream, entry.operation});
            }
        }
        if (!input.empty()) {
            size_t destination = 0;
            for (size_t i = 0; i < history.streams_.size(); ++i) {
                if (removed[i]) { continue; }
                if (destination != i) { history.streams_[destination] = std::move(history.streams_[i]); }
                ++destination;
            }
            history.streams_.resize(destination);
            history.bytes_ = next_bytes;
            ++history.mutation_serial_;
        }
        expired = std::move(references);
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool expire_object_history_owners(ObjectHistory& history, std::span<const ObjectHandle> input,
    std::vector<ObjectHistoryReference>& expired, std::string& error)
{
    ERRARE("[server/history] expire owners={}", input.size());
    try {
        initialized(history);
        require_with_context(input.size() <= object_history_owners_limit, "Object history expiry exceeds 100000 owners");
        std::vector<ObjectHandle> owners(input.begin(), input.end());
        for (const auto owner : owners) {
            require_with_context(owner.id != object_invalid && owner.version != ObjectHandle::max_version
                    && owner.type > ObjectType::invalid && owner.type <= ObjectType::player,
                "Invalid object history expiry owner");
        }
        std::ranges::sort(owners);
        require_with_context(std::ranges::adjacent_find(owners) == owners.end(), "Repeated object history expiry owner");
        struct Removal {
            uint32_t stream = 0, entry = 0;
        };
        std::vector<Removal> removed;
        std::vector<ObjectHistoryReference> references;
        for (size_t s = 0; s < history.streams_.size(); ++s) {
            const auto& stream = history.streams_[s];
            for (size_t e = 0; e < stream.entries.size(); ++e) {
                if (!std::ranges::any_of(stream.entries[e].owners, [&](ObjectHandle owner) { return std::ranges::binary_search(owners, owner); })) { continue; }
                removed.push_back({static_cast<uint32_t>(s), static_cast<uint32_t>(e)});
                references.push_back({stream.stream, stream.entries[e].operation});
            }
        }
        if (!removed.empty()) {
            size_t next = 0;
            for (size_t s = 0; s < history.streams_.size(); ++s) {
                auto& stream = history.streams_[s];
                size_t destination = 0;
                for (size_t e = 0; e < stream.entries.size(); ++e) {
                    if (next < removed.size() && removed[next].stream == s && removed[next].entry == e) {
                        stream.bytes -= stream.entries[e].bytes;
                        history.bytes_ -= stream.entries[e].bytes;
                        ++next;
                        continue;
                    }
                    if (destination != e) { stream.entries[destination] = std::move(stream.entries[e]); }
                    ++destination;
                }
                stream.entries.resize(destination);
            }
            ++history.mutation_serial_;
        }
        expired = std::move(references);
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

PreparedObjectHistory& PreparedObjectHistory::operator=(PreparedObjectHistory&& other) noexcept
{
    if (this != &other) {
        native_ = std::move(other.native_);
        membership_native_ = std::move(other.membership_native_);
        container_native_ = std::move(other.container_native_);
        entry_ = std::move(other.entry_);
        receipt_ = std::move(other.receipt_);
        patches_ = std::move(other.patches_);
        removed_ = std::move(other.removed_);
        history_ = std::exchange(other.history_, nullptr);
        request_ = other.request_;
        world_ = other.world_;
        generation_ = other.generation_;
        runtime_generation_ = other.runtime_generation_;
        mutation_serial_ = other.mutation_serial_;
        stream_index_ = other.stream_index_;
        stream_count_ = other.stream_count_;
        entry_count_ = other.entry_count_;
        entry_capacity_ = other.entry_capacity_;
        next_stream_bytes_ = other.next_stream_bytes_;
        next_total_bytes_ = other.next_total_bytes_;
        selected_ = other.selected_;
    }
    return *this;
}

void PreparedObjectHistory::begin(const PropsetBindings& propsets, const TextBindings& texts,
    ObjectHistory& history, ObjectHistoryRequest request)
{
    initialized(history);
    require_with_context(history.world_ == propsets.manifest().world && history.world_ == texts.world()
            && history.generation_ == propsets.manifest().generation && history.generation_ == texts.generation()
            && history.runtime_generation_ == propsets.runtime_generation() && history.runtime_generation_ == texts.runtime_generation(),
        "Object history declaration epoch changed");
    require_with_context(request.stream > 0 && request.sequence > 0, "Invalid object history request identity");
    stream_index_ = stream_index(history.streams_, request.stream);
    require_with_context(stream_index_ < history.streams_.size(), "Object history stream is not registered");
    const auto& stream = history.streams_[stream_index_];
    require_with_context(request.sequence > stream.accepted_sequence, "Object history request sequence is not newer than its accepted watermark");
    history_ = &history;
    request_ = request;
    world_ = history.world_;
    generation_ = history.generation_;
    runtime_generation_ = history.runtime_generation_;
    mutation_serial_ = history.mutation_serial_;
    stream_count_ = history.streams_.size();
    entry_count_ = stream.entries.size();
    entry_capacity_ = stream.entries.capacity();
    next_stream_bytes_ = stream.bytes;
    next_total_bytes_ = history.bytes_;
    receipt_.transition = request.sequence;
}

void PreparedObjectHistory::stage_entry(int64_t operation, ObjectHistoryPhase phase)
{
    const auto& effects = native_.effects();
    require_with_context(changed(effects) || !entry_.memberships.members.empty(), "Object history entries require changed effects");
    entry_.operation = operation;
    entry_.transition = request_.sequence;
    entry_.phase = phase;
    const auto initialize_rows = [](const auto& rows, auto& guards, auto& order, auto key) {
        guards.reserve(rows.size());
        order.resize(rows.size());
        std::iota(order.begin(), order.end(), uint32_t{0});
        for (const auto& row : rows) {
            guards.push_back(after_version(row));
        }
        std::ranges::sort(order, {}, [&](uint32_t index) { return key(rows[index]); });
    };
    initialize_rows(effects.records.fields, entry_.record_guards, entry_.record_order, [](const auto& row) { return row.target; });
    initialize_rows(effects.arrays.fields, entry_.array_guards, entry_.array_order, [](const auto& row) { return row.target; });
    initialize_rows(effects.propsets.fields, entry_.primitive_guards, entry_.primitive_order, primitive_key);
    initialize_rows(effects.localized, entry_.localized_guards, entry_.localized_order, [](const auto& row) { return row.target; });
    initialize_rows(effects.strrefs, entry_.strref_guards, entry_.strref_order, [](const auto& row) { return row.target; });
    initialize_rows(effects.strings, entry_.string_guards, entry_.string_order, [](const auto& row) { return row.target; });
    initialize_rows(effects.spatial, entry_.spatial_guards, entry_.spatial_order, [](const auto& row) { return row.target; });
    initialize_rows(effects.spawns, entry_.spawn_guards, entry_.spawn_order, [](const auto& row) { return row.target; });
    initialize_rows(effects.variables, entry_.variable_guards, entry_.variable_order, variable_key);
    initialize_rows(effects.placements, entry_.placement_guards, entry_.placement_order, [](const auto& row) { return row.target; });
    initialize_rows(effects.tiles.fields, entry_.tile_guards, entry_.tile_order, [](const auto& row) { return row.target; });
    std::array<ObjectHandle, smalls::propset_snapshot_objects_limit + inventory_placement_rows_limit> owners{};
    size_t count = 0;
    const auto add_owner = [&](ObjectHandle owner) {
        const auto used = std::span{owners}.first(count);
        if (std::ranges::find(used, owner) != used.end()) { return; }
        require_with_context(count < owners.size(), "Object history dependencies exceed 16 owners plus 128 inventory items");
        owners[count++] = owner;
    };
    for (const auto& row : effects.dependencies.fields) {
        add_owner(row.target.owner);
    }
    for (const auto& row : effects.records.fields) {
        add_owner(row.target.owner);
    }
    for (const auto& row : effects.arrays.fields) {
        add_owner(row.target.owner);
    }
    for (const auto& row : effects.propsets.fields) {
        add_owner(row.target.owner);
    }
    for (const auto& row : effects.localized) {
        add_owner(row.target.owner);
    }
    for (const auto& row : effects.strrefs) {
        add_owner(row.target.owner);
    }
    for (const auto& row : effects.strings) {
        add_owner(row.target.owner);
    }
    for (const auto& row : effects.spatial) {
        add_owner(row.target.owner);
    }
    for (const auto& row : effects.spawns) {
        add_owner(row.target);
    }
    for (const auto& row : effects.variables) {
        add_owner(row.owner);
    }
    for (const auto& row : effects.placements) {
        add_owner(row.target.owner);
        add_owner(row.target.item);
    }
    for (const auto& row : effects.tiles.fields) {
        add_owner(row.target.owner);
    }
    for (const auto& row : entry_.memberships.members) {
        add_owner(row.area);
        add_owner(row.object);
    }
    for (const auto& row : entry_.memberships.collections) {
        entry_.membership_guards.push_back(after_version(row));
    }
    std::ranges::sort(std::span{owners}.first(count));
    entry_.owners.assign(owners.begin(), owners.begin() + count);
    entry_.bytes = entry_bytes(entry_, effects);
    receipt_.reference = {request_.stream, operation};
    receipt_.phase = phase;
    receipt_.changed = true;
}

void PreparedObjectHistory::stage_retention(ObjectHistory& history, std::span<const uint32_t> discards)
{
    const auto& stream = history.streams_[stream_index_];
    std::array<size_t, object_history_entries_limit> sizes{};
    for (size_t i = 0; i < stream.entries.size(); ++i) {
        sizes[i] = stream.entries[i].bytes;
    }
    detail::ObjectHistoryRetention retained;
    std::string error;
    const auto headers = stream.entries.capacity() * sizeof(ObjectHistoryEntry);
    const bool planned = detail::plan_object_history_retention(std::span{sizes}.first(stream.entries.size()),
        discards, selected_, entry_.bytes, headers, history.bytes_ - stream.bytes, retained, error);
    require_with_context(planned, error);
    require_with_context(retained.entry_count <= stream.entries.capacity(), "Object history entry header reservation changed");
    removed_ = std::move(retained.expired);
    receipt_.expired.reserve(removed_.size());
    for (const auto index : removed_) {
        receipt_.expired.push_back({stream.stream, stream.entries[index].operation});
    }
    next_stream_bytes_ = retained.stream_bytes;
    next_total_bytes_ = retained.total_bytes;
}

void PreparedObjectHistory::stage_rebases(const ObjectHistoryStream& stream, const ObjectHistoryEntry& selected)
{
    const auto& accepted = native_.effects();
    const auto matching_slots = [](const auto& before, const auto& before_order, const auto& after, const auto& after_order, auto key) {
        require_with_context(before_order.size() == after_order.size(), "Object history compensation omitted recorded slots");
        for (size_t i = 0; i < before_order.size(); ++i) {
            require_with_context(key(before[before_order[i]]) == key(after[after_order[i]]), "Object history compensation changed recorded slots");
        }
    };
    matching_slots(selected.effects.records.fields, selected.record_order, accepted.records.fields, entry_.record_order, [](const auto& row) { return row.target; });
    matching_slots(selected.effects.arrays.fields, selected.array_order, accepted.arrays.fields, entry_.array_order, [](const auto& row) { return row.target; });
    matching_slots(selected.effects.propsets.fields, selected.primitive_order, accepted.propsets.fields, entry_.primitive_order, primitive_key);
    matching_slots(selected.effects.localized, selected.localized_order, accepted.localized, entry_.localized_order, [](const auto& row) { return row.target; });
    matching_slots(selected.effects.strrefs, selected.strref_order, accepted.strrefs, entry_.strref_order, [](const auto& row) { return row.target; });
    matching_slots(selected.effects.strings, selected.string_order, accepted.strings, entry_.string_order, [](const auto& row) { return row.target; });
    matching_slots(selected.effects.spatial, selected.spatial_order, accepted.spatial, entry_.spatial_order, [](const auto& row) { return row.target; });
    matching_slots(selected.effects.spawns, selected.spawn_order, accepted.spawns, entry_.spawn_order, [](const auto& row) { return row.target; });
    matching_slots(selected.effects.variables, selected.variable_order, accepted.variables, entry_.variable_order, variable_key);
    matching_slots(selected.effects.placements, selected.placement_order, accepted.placements, entry_.placement_order, [](const auto& row) { return row.target; });
    matching_slots(selected.effects.tiles.fields, selected.tile_order, accepted.tiles.fields, entry_.tile_order, [](const auto& row) { return row.target; });
    size_t capacity = 0;
    for (size_t i = 0; i < stream.entries.size(); ++i) {
        if (i == selected_ || std::ranges::binary_search(removed_, static_cast<uint32_t>(i))) { continue; }
        const auto& other = stream.entries[i];
        capacity += std::min(other.record_order.size(), selected.record_order.size());
        capacity += std::min(other.array_order.size(), selected.array_order.size());
        capacity += std::min(other.primitive_order.size(), selected.primitive_order.size());
        capacity += std::min(other.effects.dependencies.versions.size(), selected.primitive_order.size());
        capacity += std::min(other.localized_order.size(), selected.localized_order.size());
        capacity += std::min(other.strref_order.size(), selected.strref_order.size());
        capacity += std::min(other.string_order.size(), selected.string_order.size());
        capacity += std::min(other.spatial_order.size(), selected.spatial_order.size());
        capacity += std::min(other.spawn_order.size(), selected.spawn_order.size());
        capacity += std::min(other.variable_order.size(), selected.variable_order.size());
        capacity += std::min(other.placement_order.size(), selected.placement_order.size());
        capacity += std::min(other.tile_order.size(), selected.tile_order.size());
    }
    patches_.reserve(capacity);
    const auto merge = [&](size_t entry_index, ObjectHistoryPartition partition, const auto& others, const auto& other_order, const auto& guards,
                           const auto& sources, const auto& source_order, const auto& destinations, const auto& destination_order,
                           auto key, auto restored_value) {
        size_t a = 0, b = 0;
        while (a < other_order.size() && b < source_order.size()) {
            const auto other_index = other_order[a], source_index = source_order[b];
            const auto& other = others[other_index];
            const auto& source = sources[source_index];
            if (key(other) < key(source)) {
                ++a;
            } else if (key(source) < key(other)) {
                ++b;
            } else {
                if (guards[other_index] == before_version(source) && restored_value(other, source)) {
                    patches_.push_back({static_cast<uint16_t>(other_index), static_cast<uint8_t>(entry_index), partition,
                        after_version(destinations[destination_order[b]])});
                }
                ++a;
                ++b;
            }
        }
    };
    for (size_t i = 0; i < stream.entries.size(); ++i) {
        if (i == selected_ || std::ranges::binary_search(removed_, static_cast<uint32_t>(i))) { continue; }
        const auto& other = stream.entries[i];
        const auto& dependencies = other.effects.dependencies;
        size_t guard = 0;
        for (const auto& field : dependencies.fields) {
            for (uint32_t element_index = 0; element_index < field.count; ++element_index, ++guard) {
                const auto element = dependencies.elements.empty() ? field.first + element_index : dependencies.elements[guard];
                const auto key = std::tie(field.target, element);
                const auto found = std::ranges::lower_bound(selected.primitive_order, key, {},
                    [&](uint32_t index) { return primitive_key(selected.effects.propsets.fields[index]); });
                if (found == selected.primitive_order.end()) { continue; }
                const auto& source = selected.effects.propsets.fields[*found];
                if (primitive_key(source) != key || source.primitive != field.primitive
                    || dependencies.versions[guard] != source.before_version) { continue; }
                const auto offset = field.offset + element_index;
                bool restored = false;
                switch (field.primitive) {
                case smalls::PropsetPrimitive::integer:
                    restored = dependencies.expected.integers[offset] == selected.effects.propsets.before.integers[source.offset];
                    break;
                case smalls::PropsetPrimitive::real:
                    restored = std::bit_cast<uint32_t>(dependencies.expected.reals[offset]) == std::bit_cast<uint32_t>(selected.effects.propsets.before.reals[source.offset]);
                    break;
                case smalls::PropsetPrimitive::boolean:
                    restored = dependencies.expected.booleans[offset] == selected.effects.propsets.before.booleans[source.offset];
                    break;
                case smalls::PropsetPrimitive::resref:
                    break;
                }
                if (restored) {
                    const auto position = static_cast<size_t>(found - selected.primitive_order.begin());
                    patches_.push_back({static_cast<uint16_t>(guard), static_cast<uint8_t>(i), ObjectHistoryPartition::dependency,
                        accepted.propsets.fields[entry_.primitive_order[position]].after_version});
                }
            }
        }
        merge(i, ObjectHistoryPartition::record, other.effects.records.fields, other.record_order, other.record_guards, selected.effects.records.fields, selected.record_order, accepted.records.fields, entry_.record_order, [](const auto& row) { return row.target; }, restored_records);
        merge(i, ObjectHistoryPartition::array, other.effects.arrays.fields, other.array_order, other.array_guards, selected.effects.arrays.fields, selected.array_order, accepted.arrays.fields, entry_.array_order, [](const auto& row) { return row.target; }, [&](const auto& a, const auto& b) { return restored_array(other.effects.arrays, a, selected.effects.arrays, b); });
        merge(i, ObjectHistoryPartition::primitive, other.effects.propsets.fields, other.primitive_order, other.primitive_guards,
            selected.effects.propsets.fields, selected.primitive_order, accepted.propsets.fields, entry_.primitive_order, primitive_key,
            [&](const auto& a, const auto& b) { return restored_primitive(other.effects.propsets, a, selected.effects.propsets, b); });
        merge(i, ObjectHistoryPartition::localized, other.effects.localized, other.localized_order, other.localized_guards, selected.effects.localized, selected.localized_order, accepted.localized, entry_.localized_order, [](const auto& row) { return row.target; }, [](const auto& a, const auto& b) { return a.desired_present == b.expected_present && a.desired == b.expected; });
        merge(i, ObjectHistoryPartition::strref, other.effects.strrefs, other.strref_order, other.strref_guards, selected.effects.strrefs, selected.strref_order, accepted.strrefs, entry_.strref_order, [](const auto& row) { return row.target; }, [](const auto& a, const auto& b) { return a.desired == b.expected; });
        merge(i, ObjectHistoryPartition::string, other.effects.strings, other.string_order, other.string_guards, selected.effects.strings, selected.string_order, accepted.strings, entry_.string_order, [](const auto& row) { return row.target; }, [](const auto& a, const auto& b) { return a.desired == b.expected; });
        merge(i, ObjectHistoryPartition::spatial, other.effects.spatial, other.spatial_order, other.spatial_guards, selected.effects.spatial, selected.spatial_order, accepted.spatial, entry_.spatial_order, [](const auto& row) { return row.target; }, [](const auto& a, const auto& b) {
                for (int component = 0; component < 3; ++component) {
                    if (std::bit_cast<uint32_t>(a.desired[component]) != std::bit_cast<uint32_t>(b.expected[component])) { return false; }
                }
                return true; });
        merge(i, ObjectHistoryPartition::placement, other.effects.placements, other.placement_order, other.placement_guards, selected.effects.placements, selected.placement_order, accepted.placements, entry_.placement_order, [](const auto& row) { return row.target; }, [](const auto& a, const auto& b) { return a.desired == b.expected; });
        merge(i, ObjectHistoryPartition::tile, other.effects.tiles.fields, other.tile_order, other.tile_guards, selected.effects.tiles.fields, selected.tile_order, accepted.tiles.fields, entry_.tile_order, [](const auto& row) { return row.target; }, [](const auto& a, const auto& b) { return a.desired == b.expected; });
        merge(i, ObjectHistoryPartition::variable, other.effects.variables, other.variable_order, other.variable_guards,
            selected.effects.variables, selected.variable_order, accepted.variables, entry_.variable_order, variable_key,
            [](const auto& a, const auto& b) { return a.values.desired_present == b.values.expected_present && a.values.desired == b.values.expected; });
        merge(i, ObjectHistoryPartition::spawn, other.effects.spawns, other.spawn_order, other.spawn_guards, selected.effects.spawns, selected.spawn_order, accepted.spawns, entry_.spawn_order, [](const auto& row) { return row.target; }, [](const auto& a, const auto& b) {
                if (a.desired.size() != b.expected.size()) { return false; }
                for (size_t point = 0; point < a.desired.size(); ++point) {
                    for (int component = 0; component < 3; ++component) {
                        if (std::bit_cast<uint32_t>(a.desired[point].position[component]) != std::bit_cast<uint32_t>(b.expected[point].position[component])) { return false; }
                    }
                    if (std::bit_cast<uint32_t>(a.desired[point].orientation) != std::bit_cast<uint32_t>(b.expected[point].orientation)) { return false; }
                }
                return true; });
    }
}

bool PreparedObjectHistory::can_publish(const ObjectHistory& history) const noexcept
{
    if (!ready() || history_ != &history || world_ != history.world_ || generation_ != history.generation_
        || runtime_generation_ != history.runtime_generation_ || mutation_serial_ != history.mutation_serial_
        || stream_count_ != history.streams_.size() || stream_index_ >= history.streams_.size()) { return false; }
    const auto& stream = history.streams_[stream_index_];
    const auto count = entry_count_ - removed_.size() + (receipt_.changed && selected_ == UINT32_MAX);
    return stream.stream == request_.stream && request_.sequence > stream.accepted_sequence
        && entry_count_ == stream.entries.size() && entry_capacity_ == stream.entries.capacity()
        && count <= entry_capacity_ && count <= object_history_entries_limit;
}

bool describe_object_history_edits(const ObjectHistory& history, const PreparedObjectHistory& prepared,
    ObjectHistoryChanges& output, std::string& error)
{
    ERRARE("[server/history] describe prepared edits stream={} sequence={}", prepared.request_.stream, prepared.request_.sequence);
    try {
        require_with_context(prepared.can_publish(history), "Prepared object history is stale, consumed or belongs to another owner");
        ObjectHistoryChanges staged;
        staged.request = prepared.request_;
        staged.world = prepared.world_;
        staged.generation = prepared.generation_;
        staged.runtime_generation = prepared.runtime_generation_;
        staged.replacement = prepared.selected_;
        staged.entries = history.streams()[prepared.stream_index_].entries;
        staged.effects = &prepared.effects();
        staged.receipt = &prepared.receipt_;
        staged.record_guards = prepared.entry_.record_guards;
        staged.array_guards = prepared.entry_.array_guards;
        staged.primitive_guards = prepared.entry_.primitive_guards;
        staged.localized_guards = prepared.entry_.localized_guards;
        staged.strref_guards = prepared.entry_.strref_guards;
        staged.string_guards = prepared.entry_.string_guards;
        staged.spatial_guards = prepared.entry_.spatial_guards;
        staged.spawn_guards = prepared.entry_.spawn_guards;
        staged.variable_guards = prepared.entry_.variable_guards;
        staged.placement_guards = prepared.entry_.placement_guards;
        staged.tile_guards = prepared.entry_.tile_guards;
        staged.primitive_order = prepared.entry_.primitive_order;
        staged.rebases = prepared.patches_;
        staged.memberships = &prepared.entry_.memberships;
        staged.membership_guards = prepared.entry_.membership_guards;
        output = staged;
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

void PreparedObjectHistory::publish(ObjectHistory& history, ObjectHistoryReceipt& output) noexcept
{
    static_assert(std::is_nothrow_move_assignable_v<ObjectHistoryEntry>);
    static_assert(std::is_nothrow_default_constructible_v<ObjectHistoryEntry>);
    static_assert(std::is_nothrow_move_assignable_v<ObjectHistoryReceipt>);
    auto& stream = history.streams_[stream_index_];
    for (const auto& patch : patches_) {
        auto& row = stream.entries[patch.entry];
        switch (patch.partition) {
        case ObjectHistoryPartition::dependency:
            row.effects.dependencies.versions[patch.slot] = patch.version;
            break;
        case ObjectHistoryPartition::record:
            row.record_guards[patch.slot] = patch.version;
            break;
        case ObjectHistoryPartition::array:
            row.array_guards[patch.slot] = patch.version;
            break;
        case ObjectHistoryPartition::membership:
            row.membership_guards[patch.slot] = patch.version;
            break;
        case ObjectHistoryPartition::primitive:
            row.primitive_guards[patch.slot] = patch.version;
            break;
        case ObjectHistoryPartition::localized:
            row.localized_guards[patch.slot] = patch.version;
            break;
        case ObjectHistoryPartition::strref:
            row.strref_guards[patch.slot] = patch.version;
            break;
        case ObjectHistoryPartition::string:
            row.string_guards[patch.slot] = patch.version;
            break;
        case ObjectHistoryPartition::tile:
            row.tile_guards[patch.slot] = patch.version;
            break;
        case ObjectHistoryPartition::placement:
            row.placement_guards[patch.slot] = patch.version;
            break;
        case ObjectHistoryPartition::variable:
            row.variable_guards[patch.slot] = patch.version;
            break;
        case ObjectHistoryPartition::spawn:
            row.spawn_guards[patch.slot] = patch.version;
            break;
        case ObjectHistoryPartition::spatial:
            row.spatial_guards[patch.slot] = patch.version;
            break;
        }
    }
    if (receipt_.changed) {
        if (selected_ != UINT32_MAX) { stream.entries[selected_] = std::move(entry_); }
        size_t destination = 0, removed = 0;
        for (size_t i = 0; i < stream.entries.size(); ++i) {
            if (removed < removed_.size() && removed_[removed] == i) {
                ++removed;
                continue;
            }
            if (destination != i) { stream.entries[destination] = std::move(stream.entries[i]); }
            ++destination;
        }
        stream.entries.resize(destination);
        if (selected_ == UINT32_MAX) { stream.entries.push_back(std::move(entry_)); }
    }
    stream.accepted_sequence = request_.sequence;
    stream.bytes = next_stream_bytes_;
    history.bytes_ = next_total_bytes_;
    ++history.mutation_serial_;
    output = std::move(receipt_);
}

bool prepare_object_history_edits(smalls::Runtime& runtime, kernel::Strings& strings, const PropsetBindings& propsets,
    const TextBindings& texts, std::span<const PropsetRequestedField> primitive_grants, std::span<const TextFieldSelection> text_grants,
    PropsetVersions& primitive_versions, ObjectFieldVersions& text_versions, ObjectHistory& history, ObjectHistoryRequest request,
    const ObjectAssignmentBatch& input, std::span<const ObjectHistoryReference> discards,
    PreparedObjectHistory& output, std::string& error, AdmissionFailure* failure, std::span<const ObjectSpatialTarget> spatial_grants, std::span<const ObjectHandle> spawn_grants, std::span<const ScalarVariableTarget> variable_grants, std::span<const InventoryPlacementTarget> placement_grants, const TileBindings* tiles, std::span<const TileFieldTarget> tile_grants, std::span<const PropsetGrantedField> array_grants, std::span<const PropsetGrantedField> record_grants)
{
    ERRARE("[server/history] prepare edit stream={} sequence={} discards={}", request.stream, request.sequence, discards.size());
    AdmissionFailure reason = AdmissionFailure::unavailable;
    if (failure) { *failure = reason; }
    try {
        PreparedObjectHistory staged;
        staged.begin(propsets, texts, history, request);
        reason = AdmissionFailure::rejected;
        const auto removed = discarded_entries(history.streams()[staged.stream_index_], discards);
        reason = AdmissionFailure::unavailable;
        const bool prepared = prepare_object_assignments(runtime, strings, propsets, texts, primitive_grants, text_grants,
            primitive_versions, text_versions, input, staged.native_, error, &reason, spatial_grants, spawn_grants, variable_grants, placement_grants, tiles, tile_grants, {}, array_grants, ObjectAssignmentOrigin::edit, record_grants);
        require_with_context(prepared, error);
        reason = AdmissionFailure::unavailable;
        if (changed(staged.native_.effects())) {
            staged.stage_entry(request.sequence, ObjectHistoryPhase::applied);
            staged.stage_retention(history, removed);
        }
        output = std::move(staged);
        error.clear();
        if (failure) { *failure = AdmissionFailure::none; }
        return true;
    } catch (const std::bad_alloc& ex) {
        if (failure) { *failure = AdmissionFailure::capacity; }
        error = error_with_context(ex.what());
        return false;
    } catch (const std::exception& ex) {
        if (failure) { *failure = reason; }
        error = error_with_context(ex.what());
        return false;
    }
}

bool prepare_object_history_compensations(smalls::Runtime& runtime, kernel::Strings& strings, const PropsetBindings& propsets,
    const TextBindings& texts, std::span<const PropsetRequestedField> primitive_grants, std::span<const TextFieldSelection> text_grants,
    PropsetVersions& primitive_versions, ObjectFieldVersions& text_versions, ObjectHistory& history, ObjectHistoryRequest request,
    ObjectHistorySelection selection, PreparedObjectHistory& output, std::string& error, AdmissionFailure* failure, std::span<const ObjectSpatialTarget> spatial_grants, std::span<const ObjectHandle> spawn_grants, std::span<const ScalarVariableTarget> variable_grants, std::span<const InventoryPlacementTarget> placement_grants, const TileBindings* tiles, std::span<const TileFieldTarget> tile_grants, std::span<const PropsetGrantedField> array_grants, std::span<const PropsetGrantedField> record_grants)
{
    ERRARE("[server/history] prepare compensation stream={} sequence={} selected_stream={} operation={} transition={} phase={}",
        request.stream, request.sequence, selection.reference.stream, selection.reference.operation, selection.transition, static_cast<int>(selection.phase));
    AdmissionFailure reason = AdmissionFailure::unavailable;
    if (failure) { *failure = reason; }
    try {
        PreparedObjectHistory staged;
        staged.begin(propsets, texts, history, request);
        reason = AdmissionFailure::rejected;
        require_with_context(selection.reference.stream == request.stream && selection.reference.operation > 0 && selection.transition > 0
                && (selection.phase == ObjectHistoryPhase::applied || selection.phase == ObjectHistoryPhase::undone),
            "Invalid or foreign object history compensation selection");
        const auto& stream = history.streams()[staged.stream_index_];
        const auto index = entry_index(stream.entries, selection.reference.operation);
        reason = AdmissionFailure::conflict;
        require_with_context(index < stream.entries.size(), "Object history operation is missing or expired");
        const auto& selected = stream.entries[index];
        require_with_context(selected.memberships.members.empty(), "Membership compensation requires lifecycle preparation");
        require_with_context(selected.transition == selection.transition && selected.phase == selection.phase,
            "Object history transition or phase changed");
        reason = AdmissionFailure::unavailable;
        staged.selected_ = static_cast<uint32_t>(index);
        ObjectAssignmentBatch reversed;
        const bool reversed_ok = reverse_object_assignments(propsets, texts, selected.effects, reversed, error, tiles);
        require_with_context(reversed_ok, error);
        require_with_context(reversed.records.fields.size() == selected.record_guards.size()
                && reversed.arrays.fields.size() == selected.array_guards.size()
                && reversed.propsets.versions.size() == selected.primitive_order.size()
                && reversed.localized.size() == selected.localized_guards.size() && reversed.strrefs.size() == selected.strref_guards.size()
                && reversed.strings.size() == selected.string_guards.size() && reversed.spatial.size() == selected.spatial_guards.size()
                && reversed.spawns.size() == selected.spawn_guards.size() && reversed.variables.size() == selected.variable_guards.size()
                && reversed.placements.size() == selected.placement_guards.size() && reversed.tiles.fields.size() == selected.tile_guards.size(),
            "Object history inverse guard layout changed");
        for (size_t i = 0; i < reversed.records.fields.size(); ++i) {
            reversed.records.fields[i].version = selected.record_guards[i];
        }
        for (size_t i = 0; i < reversed.arrays.fields.size(); ++i) {
            reversed.arrays.fields[i].version = selected.array_guards[i];
        }
        for (size_t i = 0; i < reversed.propsets.versions.size(); ++i) {
            reversed.propsets.versions[i] = selected.primitive_guards[selected.primitive_order[i]];
        }
        for (size_t i = 0; i < reversed.localized.size(); ++i) {
            reversed.localized[i].version = selected.localized_guards[i];
        }
        for (size_t i = 0; i < reversed.strrefs.size(); ++i) {
            reversed.strrefs[i].version = selected.strref_guards[i];
        }
        for (size_t i = 0; i < reversed.strings.size(); ++i) {
            reversed.strings[i].version = selected.string_guards[i];
        }
        for (size_t i = 0; i < reversed.spatial.size(); ++i) {
            reversed.spatial[i].version = selected.spatial_guards[i];
        }
        for (size_t i = 0; i < reversed.spawns.size(); ++i) {
            reversed.spawns[i].version = selected.spawn_guards[i];
        }
        for (size_t i = 0; i < reversed.tiles.fields.size(); ++i) {
            reversed.tiles.fields[i].version = selected.tile_guards[i];
        }
        for (size_t i = 0; i < reversed.placements.size(); ++i) {
            reversed.placements[i].version = selected.placement_guards[i];
        }
        for (size_t i = 0; i < reversed.variables.size(); ++i) {
            reversed.variables[i].version = selected.variable_guards[i];
        }
        reason = AdmissionFailure::unavailable;
        const bool prepared = prepare_object_assignments(runtime, strings, propsets, texts, primitive_grants, text_grants,
            primitive_versions, text_versions, reversed, staged.native_, error, &reason, spatial_grants, spawn_grants, variable_grants, placement_grants, tiles, tile_grants, {}, array_grants, ObjectAssignmentOrigin::retained_history, record_grants);
        require_with_context(prepared, error);
        reason = AdmissionFailure::unavailable;
        const auto phase = selection.phase == ObjectHistoryPhase::applied ? ObjectHistoryPhase::undone : ObjectHistoryPhase::applied;
        staged.stage_entry(selected.operation, phase);
        staged.stage_retention(history, {});
        staged.stage_rebases(stream, selected);
        output = std::move(staged);
        error.clear();
        if (failure) { *failure = AdmissionFailure::none; }
        return true;
    } catch (const std::bad_alloc& ex) {
        if (failure) { *failure = AdmissionFailure::capacity; }
        error = error_with_context(ex.what());
        return false;
    } catch (const std::exception& ex) {
        if (failure) { *failure = reason; }
        error = error_with_context(ex.what());
        return false;
    }
}

bool prepare_object_history_memberships(const PropsetBindings& propsets, const TextBindings& texts,
    ObjectHistory& history, ObjectHistoryRequest request, const ObjectMembershipEffects& input,
    std::span<const ObjectHistoryReference> discards, PreparedObjectHistory& output, std::string& error,
    const ObjectHistorySelection* selection, PreparedObjectAssignments tiles)
{
    ERRARE("[server/history] membership stream={} sequence={} rows={}", request.stream, request.sequence, input.members.size());
    error.clear();
    try {
        PreparedObjectHistory staged;
        staged.begin(propsets, texts, history, request);
        const auto& tile_effects = tiles.effects();
        require_with_context(tile_effects.records.fields.empty() && tile_effects.arrays.fields.empty() && tile_effects.propsets.fields.empty() && tile_effects.localized.empty()
                && tile_effects.strrefs.empty() && tile_effects.strings.empty() && tile_effects.spatial.empty()
                && tile_effects.spawns.empty() && tile_effects.variables.empty() && tile_effects.placements.empty()
                && (!tiles.ready() || (!tile_effects.tiles.fields.empty() && tile_effects.propsets.world == history.world() && tile_effects.propsets.generation == history.generation())),
            "Membership history accepts only prepared tile effects in the same epoch");
        require_with_context(history.runtime_generation() == kernel::runtime().propset_generation(), "Membership history runtime changed");
        const auto& stream = history.streams()[staged.stream_index_];
        const ObjectHistoryEntry* selected = nullptr;
        if (selection) {
            require_with_context(input.members.empty() && input.collections.empty() && discards.empty()
                    && selection->reference.stream == request.stream,
                "Membership compensation requires an empty batch and same-stream selection");
            const auto index = entry_index(stream.entries, selection->reference.operation);
            require_with_context(index < stream.entries.size(), "Membership history entry is missing or expired");
            selected = &stream.entries[index];
            require_with_context(selected->transition == selection->transition && selected->phase == selection->phase
                    && !selected->memberships.members.empty()
                    && selected->membership_guards.size() == selected->memberships.collections.size(),
                "Membership history transition, phase or partition changed");
            const auto& prior = selected->effects.tiles;
            const auto& next = tile_effects.tiles;
            require_with_context(prior.grids == next.grids && prior.fields.size() == next.fields.size()
                    && selected->tile_guards.size() == next.fields.size()
                    && (prior.fields.empty() || (prior.world == next.world && prior.generation == next.generation)),
                "Membership compensation tile layout changed");
            for (size_t i = 0; i < next.fields.size(); ++i) {
                require_with_context(next.fields[i].target == prior.fields[i].target
                        && next.fields[i].expected == prior.fields[i].desired
                        && next.fields[i].desired == prior.fields[i].expected
                        && next.fields[i].before_version == selected->tile_guards[i],
                    "Membership compensation tile values or guards changed");
            }
            staged.selected_ = static_cast<uint32_t>(index);
            staged.entry_.memberships = selected->memberships;
            for (auto& row : staged.entry_.memberships.members) {
                row.before_attached = !row.before_attached;
            }
            for (size_t i = 0; i < staged.entry_.memberships.collections.size(); ++i) {
                auto& row = staged.entry_.memberships.collections[i];
                require_with_context(selected->membership_guards[i] < UINT64_MAX, "Membership history revision exhausted");
                row.before_version = selected->membership_guards[i];
                row.after_version = row.before_version + 1;
            }
        } else {
            require_with_context(!input.members.empty() && input.members.size() <= 128 && input.collections.size() <= 128,
                "Membership history batch exceeds 128 rows");
            size_t bytes = 0;
            for (const auto& row : input.members) {
                const bool blueprint_ref = row.collection >= WorkspaceCollection::inventory
                    && row.collection <= WorkspaceCollection::store_weapons && !row.ref_resref.empty();
                require_with_context((blueprint_ref ? row.archive.empty() : !row.archive.empty())
                        && row.archive.size() <= 4 * 1024 * 1024 - bytes,
                    "Initial membership history requires bounded admitted archives");
                bytes += row.archive.size();
            }
            staged.entry_.memberships = input;
        }
        auto& effects = staged.entry_.memberships;
        const bool container_mode = effects.members.front().collection >= WorkspaceCollection::inventory
            && effects.members.front().collection <= WorkspaceCollection::store_weapons;
        const auto to_container_kind = [](WorkspaceCollection coll) {
            return static_cast<ContainerCollectionKind>(static_cast<uint8_t>(coll) - static_cast<uint8_t>(WorkspaceCollection::inventory));
        };
        for (const auto& grid : tile_effects.tiles.grids) {
            require_with_context(!container_mode && std::ranges::any_of(effects.collections, [&](const auto& row) { return row.area == grid.owner; }),
                "Membership tile grid has no admitted membership Area");
        }
        staged.native_ = std::move(tiles);
        auto key = [](const auto& row) { return std::tuple{row.area, row.collection, row.type}; };
        std::array<bool, 128> used{};
        for (size_t i = 0; i < effects.collections.size(); ++i) {
            const auto& row = effects.collections[i];
            if (container_mode) {
                require_with_context(row.collection >= WorkspaceCollection::inventory
                        && row.collection <= WorkspaceCollection::store_weapons
                        && row.type == ObjectType::item
                        && row.before_version && row.before_version < UINT64_MAX
                        && row.after_version == row.before_version + 1
                        && container_collection_version(row.area, to_container_kind(row.collection)) == row.before_version
                        && (!i || key(effects.collections[i - 1]) < key(row)),
                    "Container membership collection revision is stale or malformed");
            } else {
                const auto* area = kernel::objects().get<Area>(row.area);
                const auto collection = area_membership_index(row.type);
                require_with_context(area && row.collection == WorkspaceCollection::root
                        && collection < area_membership_types.size()
                        && row.before_version && row.before_version < UINT64_MAX && row.after_version == row.before_version + 1
                        && area->membership_revisions[collection] == row.before_version
                        && (!i || key(effects.collections[i - 1]) < key(row)),
                    "Membership collection revision is stale or malformed");
            }
        }
        std::vector<ObjectHandle> objects;
        objects.reserve(effects.members.size());
        for (size_t i = 0; i < effects.members.size(); ++i) {
            const auto& row = effects.members[i];
            const auto target = std::tuple{row.area, row.collection, static_cast<ObjectType>(row.object.type)};
            const auto found = std::ranges::lower_bound(effects.collections, target, {}, key);
            require_with_context(found != effects.collections.end() && key(*found) == target
                    && row.before_attached == effects.members.front().before_attached
                    && (!i || std::tuple{effects.members[i - 1].area, effects.members[i - 1].collection, static_cast<ObjectType>(effects.members[i - 1].object.type), effects.members[i - 1].index} < std::tuple{row.area, row.collection, static_cast<ObjectType>(row.object.type), row.index}),
                "Membership history rows must be sorted, unique and use declared collections");
            used[size_t(found - effects.collections.begin())] = true;
            objects.push_back(row.object);
        }
        for (size_t i = 0; i < effects.collections.size(); ++i) {
            require_with_context(used[i], "Unused membership history collection");
        }
        std::ranges::sort(objects);
        require_with_context(std::adjacent_find(objects.begin(), objects.end()) == objects.end(), "Repeated membership history child");
        if (container_mode) {
            std::vector<ContainerMembershipChange> changes;
            changes.reserve(effects.members.size());
            const bool attach = !effects.members.front().before_attached;
            if (attach) {
                for (const auto& row : effects.members) {
                    changes.push_back({row.area, row.object, to_container_kind(row.collection),
                        row.index, row.x, row.y, row.equip_slot, row.infinite, true});
                }
            } else {
                // Detach from highest index downward so indices remain stable within each container.
                for (size_t i = effects.members.size(); i-- > 0;) {
                    const auto& row = effects.members[i];
                    changes.push_back({row.area, row.object, to_container_kind(row.collection),
                        row.index, row.x, row.y, row.equip_slot, row.infinite, false});
                }
            }
            std::vector<ContainerMembershipChange> resolved;
            const bool prepared = prepare_container_memberships(changes, kernel::services().generation(),
                staged.container_native_, resolved, error);
            require_with_context(prepared, error);
        } else {
            std::vector<AreaMembershipRow> rows;
            rows.reserve(effects.members.size());
            for (size_t first = 0; first < effects.members.size();) {
                require_with_context(staged.membership_native_.size() < 16, "Membership history exceeds 16 Areas");
                const auto owner = effects.members[first].area;
                size_t last = first;
                rows.clear();
                while (last < effects.members.size() && effects.members[last].area == owner) {
                    const auto& row = effects.members[last++];
                    rows.push_back({row.object, row.index});
                }
                PreparedAreaMemberships native;
                const bool prepared = prepare_area_memberships(kernel::objects(), *kernel::objects().get<Area>(owner), rows,
                    !effects.members[first].before_attached, native, error);
                require_with_context(prepared, error);
                staged.membership_native_.push_back(std::move(native));
                first = last;
            }
        }
        const auto removed = discarded_entries(stream, discards);
        staged.stage_entry(selected ? selected->operation : request.sequence,
            selected && selected->phase == ObjectHistoryPhase::applied ? ObjectHistoryPhase::undone : ObjectHistoryPhase::applied);
        staged.stage_retention(history, removed);
        if (selected) {
            staged.stage_rebases(stream, *selected);
            for (size_t e = 0; e < stream.entries.size(); ++e) {
                if (e == staged.selected_ || std::ranges::binary_search(staged.removed_, static_cast<uint32_t>(e))) { continue; }
                const auto& other = stream.entries[e];
                for (size_t i = 0; i < other.memberships.collections.size(); ++i) {
                    const auto& row = other.memberships.collections[i];
                    const auto found = std::ranges::lower_bound(selected->memberships.collections, key(row), {}, key);
                    if (found != selected->memberships.collections.end() && key(*found) == key(row)
                        && other.membership_guards[i] == found->before_version) {
                        const auto index = size_t(found - selected->memberships.collections.begin());
                        staged.patches_.push_back({static_cast<uint16_t>(i), static_cast<uint8_t>(e), ObjectHistoryPartition::membership,
                            effects.collections[index].after_version});
                    }
                }
            }
        }
        output = std::move(staged);
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool publish_object_history_edits(smalls::Runtime& runtime, kernel::Strings& strings, PropsetVersions& primitives,
    ObjectFieldVersions& texts, ObjectHistory& history, PreparedObjectHistory&& prepared, ObjectHistoryReceipt& output) noexcept
{
    if (!prepared.can_publish(history)) { return false; }
    if ((!prepared.membership_native_.empty() || prepared.container_native_.ready())
        && (&runtime != &kernel::runtime() || prepared.runtime_generation_ != runtime.propset_generation())) { return false; }
    for (const auto& row : prepared.entry_.memberships.members) {
        if (!kernel::objects().valid(row.object)) { return false; }
    }
    for (const auto& row : prepared.entry_.memberships.collections) {
        if (row.collection >= WorkspaceCollection::inventory && row.collection <= WorkspaceCollection::store_weapons) {
            const auto kind = static_cast<ContainerCollectionKind>(static_cast<uint8_t>(row.collection) - static_cast<uint8_t>(WorkspaceCollection::inventory));
            if (container_collection_version(row.area, kind) != row.before_version) { return false; }
        } else {
            const auto* area = kernel::objects().get<Area>(row.area);
            const auto collection = area_membership_index(row.type);
            if (!area || collection >= area_membership_types.size() || area->membership_revisions[collection] != row.before_version) { return false; }
        }
    }
    if (prepared.container_native_.ready() && !prepared.container_native_.can_publish()) { return false; }
    if (prepared.native_.ready()
        && !publish_object_assignments(runtime, strings, primitives, texts, std::move(prepared.native_), prepared.entry_.effects)) { return false; }
    for (auto& native : prepared.membership_native_) {
        publish_area_memberships(std::move(native));
    }
    if (prepared.container_native_.ready()) {
        prepared.container_native_.publish_unchecked();
    }
    prepared.publish(history, output);
    return true;
}

} // namespace nw::server
