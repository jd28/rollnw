#pragma once

#include "ObjectValueComponent.hpp"
#include "ScriptHeap.hpp"
#include "types.hpp"

#include "../i18n/TextRef.hpp"
#include "../objects/ObjectHandle.hpp"
#include "../util/field_edit_failure.hpp"

#include <absl/container/flat_hash_map.h>

#include <array>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace nw {
class PreparedObjectFields;
class PreparedObjectStrings;
}

namespace nw::smalls {

struct Runtime;
struct GCRootVisitor;
struct Value;
struct PropsetFieldDescription;
struct PropsetSnapshotField;
struct PropsetRecordDescription;

/// Header stored at the start of every propset entry in the chunked array.
/// Entry layout: [PropsetHeader (24 bytes)] [struct_data (def->size bytes)]
/// The header is 24 bytes, keeping struct_data 8-byte aligned.
struct PropsetHeader {
    uint64_t owner_bits = 0; ///< Packed ObjectHandle bits (see ObjectHandle::to_ull).
    uint64_t dirty_bits = 0; ///< Per-field dirty mask; field >= 64 sets all bits.
    uint8_t flags = 0;       ///< Packed booleans — see HDR_* constants.
    uint8_t _pad[7] = {};    ///< Padding to 24 bytes total.

    static constexpr uint8_t HDR_ALIVE = 0x01;
    static constexpr uint8_t HDR_AGGREGATE_DIRTY = 0x02;
    static constexpr uint8_t HDR_HAS_LIVE_HEAP_REFS = 0x04;
    static constexpr uint8_t HDR_IS_STATIC = 0x08;
    static constexpr uint8_t HDR_HAS_COMPONENT_ARRAYS = 0x10;

    bool alive() const noexcept { return flags & HDR_ALIVE; }
    bool aggregate_dirty() const noexcept { return flags & HDR_AGGREGATE_DIRTY; }
    bool has_live_heap_refs() const noexcept { return flags & HDR_HAS_LIVE_HEAP_REFS; }
    bool is_static() const noexcept { return flags & HDR_IS_STATIC; }
    bool has_component_arrays() const noexcept { return flags & HDR_HAS_COMPONENT_ARRAYS; }
};

static_assert(sizeof(PropsetHeader) == 24, "PropsetHeader must be exactly 24 bytes");
static_assert(alignof(PropsetHeader) == 8, "PropsetHeader must be 8-byte aligned");

struct PropsetDirtyEntry {
    TypeID propset_type = invalid_type_id;
    ObjectHandle owner{};
    uint64_t dirty_bits = 0;
};

class PropsetPoolManager {
public:
    /// Slots per chunk — matches the object manager's ObjectArray chunk size.
    static constexpr uint32_t chunk_size = 2048;

    PropsetPoolManager();
    PropsetPoolManager(const PropsetPoolManager&) = delete;
    PropsetPoolManager& operator=(const PropsetPoolManager&) = delete;
    PropsetPoolManager(PropsetPoolManager&&) = delete;
    PropsetPoolManager& operator=(PropsetPoolManager&&) = delete;

    bool is_propset_type(const Runtime& rt, TypeID type_id) const;
    Value find(Runtime& rt, TypeID propset_type, ObjectHandle obj);
    Value get_or_create(Runtime& rt, TypeID propset_type, ObjectHandle obj);

    void init_object_propsets(Runtime& rt, ObjectHandle obj);
    void free_object_propsets(Runtime& rt, ObjectHandle obj);
    void prime_pools(Runtime& rt);
    void object_propset_types(ObjectType type, std::vector<TypeID>& out) const;

    uint64_t generation() const noexcept { return cache_generation_; }

    // With mark_heap_get_dirty=false, invalid heap storage is rejected without
    // repairing it. Callers must validate the reflected field layout first.
    Value read_field(Runtime& rt, const Value& propset_ref, uint32_t offset, TypeID field_type, bool mark_heap_get_dirty);
    bool write_field(Runtime& rt, const Value& propset_ref, uint32_t offset, TypeID field_type, const Value& value);
    bool mark_field_mutation(const Value& propset_ref, uint32_t field_index);
    bool mark_offset_mutation(const Value& propset_ref, uint32_t offset);

    // Drains all propset entries dirtied since the last drain, clearing their
    // dirty_bits and HDR_AGGREGATE_DIRTY flags. Fast path is O(dirty) via a
    // fixed noexcept ring; rare ring overflow falls back to scanning pools.
    size_t drain_dirty_propsets(std::vector<PropsetDirtyEntry>& out);
    void clear_dirty_propsets() noexcept;

    void mark_heap_mutation(HeapPtr ptr);
    void mark_component_mutation(HeapPtr ptr);
    [[nodiscard]] IArray* component_array(HeapPtr ptr) noexcept;
    [[nodiscard]] const IArray* component_array(HeapPtr ptr) const noexcept;
    [[nodiscard]] const ObjectValueOwner* component_owner(HeapPtr ptr) const noexcept;
    [[nodiscard]] size_t component_node_count() const noexcept;
    [[nodiscard]] size_t component_retained_bytes() const noexcept;
    [[nodiscard]] bool measure_object_storage(std::span<const ObjectHandle> input,
        std::span<ObjectValueStorage> output) const noexcept;

    // Component arrays plus directly owned propset strings. Missing owner rows
    // charge zero; callers requiring liveness must check ObjectManager first.
    // <=128 aligned rows; invalid storage/overflow preserves all outputs.
    [[nodiscard]] bool measure_object_storage(const Runtime&, std::span<const ObjectHandle> input,
        std::span<ObjectValueStorage> output) const noexcept;

private:
    friend struct Runtime;
    friend class nw::PreparedObjectFields;
    friend class nw::PreparedObjectStrings;

    // Synchronous field publication only: borrows expire on any object,
    // schema or array mutation. Preparation validates the complete live layout.
    struct FieldStorage {
        PropsetHeader* header = nullptr;
        std::span<uint8_t> values;
        HeapPtr array{};
    };
    bool prepare_primitive_field(Runtime& rt, const PropsetFieldDescription& binding,
        const PropsetSnapshotField& selection, FieldStorage& output, FieldEditFailure& failure);
    bool prepare_record_array(Runtime& rt, const PropsetRecordDescription& binding,
        ObjectHandle owner, uint32_t count, FieldStorage& output, FieldEditFailure& failure);
    void publish_flat_array(HeapPtr array, std::vector<uint8_t>& bytes, size_t count) noexcept
    {
        object_values_.exchange_flat_array(array, bytes, count);
    }

    // Exact scalar TextRef storage for the same exclusive publication interval.
    // No component creation, VM value allocation or arbitrary native-value write.
    struct TextRefFieldStorage {
        PropsetHeader* header = nullptr;
        uint8_t* value = nullptr;
        TextRef current{};
    };
    bool prepare_text_ref_field(Runtime& rt, TypeID schema, uint32_t field,
        ObjectHandle owner, TextRefFieldStorage& output);

    struct TypeInfo {
        TypeID type_id = invalid_type_id;
        const StructDef* def = nullptr;
        uint32_t schema_version = 1;
        std::vector<TypeID> field_types;
        absl::flat_hash_map<uint32_t, uint32_t> offset_to_field;
        std::vector<uint32_t> component_array_offsets;
        ObjectType object_type = ObjectType::invalid; // invalid = unrestricted
    };

    struct Pool {
        TypeInfo info;
        /// Chunks indexed by (object_id / chunk_size).
        /// Each chunk holds chunk_size entries of entry_stride bytes each.
        std::vector<std::unique_ptr<uint8_t[]>> chunks;
        uint32_t entry_stride = 0; ///< sizeof(PropsetHeader) + def->size
    };

    struct HeapOwner {
        TypeID propset_type = invalid_type_id;
        uint32_t object_id = 0;
        uint32_t field_index = 0;
    };

    Pool* ensure_pool(Runtime& rt, TypeID type_id);
    Pool* get_pool(TypeID type_id);
    const Pool* get_pool(TypeID type_id) const;

    /// Returns pointer to entry start (PropsetHeader), or nullptr if chunk not allocated.
    uint8_t* get_entry(Pool& pool, uint32_t object_id);
    /// Returns pointer to entry start, allocating the chunk if needed.
    uint8_t* get_or_alloc_entry(Pool& pool, uint32_t object_id);

    void free_entry(Runtime& rt, Pool& pool, uint32_t object_id, PropsetHeader* hdr, uint8_t* data);
    void mark_entry_dirty(PropsetHeader* hdr, uint32_t field_index, bool is_heap_field = false) noexcept;
    void mark_entry_dirty(TypeID propset_type, PropsetHeader* hdr, uint32_t field_index, bool is_heap_field = false) noexcept;
    void update_entry_heap_liveness(Runtime& rt, Pool& pool, PropsetHeader* hdr, uint8_t* data);
    void bind_heap_owner(Pool& pool, uint32_t object_id, uint32_t field_index, HeapPtr ptr);
    void unbind_heap_owner(HeapPtr ptr);
    void prune_invalid_owners(Runtime& rt);

    struct DirtyKey {
        TypeID propset_type = invalid_type_id;
        ObjectHandle owner{};
    };
    static constexpr size_t dirty_ring_capacity = 1024;

    // The thread-local lookup cache outlives Runtime instances. A monotonic
    // identity is required because allocators may reconstruct this manager at
    // the same address after a kernel restart.
    uint64_t cache_generation_ = 0;
    absl::flat_hash_map<TypeID, Pool> pools_;
    absl::flat_hash_map<uint32_t, HeapOwner> heap_owners_;
    absl::flat_hash_map<uint8_t, std::vector<TypeID>> object_type_propsets_;
    ObjectValueComponent object_values_;
    std::array<DirtyKey, dirty_ring_capacity> dirty_ring_{};
    uint32_t dirty_ring_count_ = 0;
    bool dirty_overflow_ = false;
};

} // namespace nw::smalls
