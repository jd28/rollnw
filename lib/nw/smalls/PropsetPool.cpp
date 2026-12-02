#include "PropsetPool.hpp"

#include "Ast.hpp"
#include "VirtualMachine.hpp"
#include "propset_records.hpp"
#include "runtime.hpp"

#include "../kernel/Kernel.hpp"
#include "../objects/ObjectManager.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>
#include <limits>
#include <type_traits>

namespace nw::smalls {

namespace {

constexpr uint32_t align_up_u32(uint32_t value, uint32_t alignment)
{
    return (value + alignment - 1) & ~(alignment - 1);
}

inline uint64_t propset_profile_now_ns() noexcept
{
    auto now = std::chrono::steady_clock::now().time_since_epoch();
    return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(now).count());
}

// == Thread-Local Propset Cache ==============================================
// 16-entry direct-mapped cache for fast propset lookup in hot paths.
// Identity: propset type plus the complete ObjectHandle.
// Each entry is cache-line sized so a single fetch covers the full entry.

struct alignas(64) PropsetCacheEntry {
    uint64_t owner_bits = 0; // Object ID, type, and version
    uint32_t propset_type = 0;
    uint8_t* entry = nullptr; // Propset data pointer (header at entry[0])
};

static_assert(sizeof(PropsetCacheEntry) == 64);

// 16-entry cache — comfortable for 3-4 creatures × 3-4 propsets each
thread_local PropsetCacheEntry g_propset_cache[16] = {};
thread_local uint64_t g_propset_cache_generation = 0;
std::atomic<uint64_t> g_next_propset_cache_generation{1};

inline void propset_cache_clear_all()
{
    for (auto& cache_entry : g_propset_cache) {
        cache_entry.owner_bits = 0;
        cache_entry.propset_type = 0;
        cache_entry.entry = nullptr;
    }
}

inline void propset_cache_select_generation(uint64_t generation)
{
    if (ABSL_PREDICT_FALSE(g_propset_cache_generation != generation)) {
        propset_cache_clear_all();
        g_propset_cache_generation = generation;
    }
}

// Multiplicative hash for cache indexing — better distribution than XOR for
// small sequential IDs (type_ids and object_ids both tend to be dense).
inline size_t propset_cache_index(TypeID type_id, ObjectHandle obj)
{
    auto h = static_cast<size_t>(type_id.value) * 2654435761u
        + static_cast<size_t>(obj.id)
        + static_cast<size_t>(obj.type) * 2246822519u;
    return h & 0xF; // % 16
}

// Check if cache entry is valid for given type/object
inline bool propset_cache_hit(const PropsetCacheEntry& cache_entry, TypeID type_id, ObjectHandle obj)
{
    return cache_entry.propset_type == static_cast<uint32_t>(type_id.value)
        && cache_entry.owner_bits == obj.to_ull();
}

// Update cache with new entry
inline void propset_cache_update(size_t idx, TypeID type_id, ObjectHandle obj, uint8_t* entry)
{
    g_propset_cache[idx].owner_bits = obj.to_ull();
    g_propset_cache[idx].propset_type = static_cast<uint32_t>(type_id.value);
    g_propset_cache[idx].entry = entry;
}

// Invalidate all cache entries for an object (called on destruction)
inline void propset_cache_invalidate_object(ObjectHandle obj)
{
    for (auto& cache_entry : g_propset_cache) {
        if (cache_entry.owner_bits == obj.to_ull()) {
            cache_entry.owner_bits = 0;
            cache_entry.propset_type = 0;
            cache_entry.entry = nullptr;
        }
    }
}

uint64_t pack_owner(ObjectHandle handle)
{
    return handle.to_ull();
}

ObjectHandle unpack_owner(uint64_t bits)
{
    ObjectHandle handle{};
    handle.id = static_cast<ObjectID>(static_cast<uint32_t>(bits & 0xFFFFFFFFu));
    handle.version = static_cast<uint32_t>((bits >> 32) & 0x00FFFFFFu);
    handle.type = static_cast<ObjectType>((bits >> 56) & 0xFFu);
    return handle;
}

uint32_t unpack_owner_id(uint64_t bits)
{
    return static_cast<uint32_t>(bits & 0xFFFFFFFFu);
}

bool propset_accepts_object_type(ObjectType propset_type, ObjectType object_type)
{
    if (propset_type == ObjectType::invalid || propset_type == object_type) {
        return true;
    }

    return propset_type == ObjectType::creature && object_type == ObjectType::player;
}

void register_object_type_propset(
    absl::flat_hash_map<uint8_t, std::vector<TypeID>>& object_type_propsets,
    ObjectType object_type,
    TypeID type_id)
{
    if (object_type == ObjectType::invalid) {
        return;
    }

    object_type_propsets[static_cast<uint8_t>(object_type)].push_back(type_id);
    if (object_type == ObjectType::creature) {
        object_type_propsets[static_cast<uint8_t>(ObjectType::player)].push_back(type_id);
    }
}

bool has_annotation(const StructDef* def, StringView name)
{
    if (!def) {
        return false;
    }
    if (name == "propset") {
        return def->is_propset;
    }
    return false;
}

void pin_propset_heap_ref(Runtime& rt, HeapPtr ptr) noexcept
{
    if (ptr.value == 0) {
        return;
    }
    if (auto* header = rt.heap_.try_get_header(ptr)) {
        rt.heap_.pin(ptr);
        if (header->type_id == rt.string_type()) {
            const auto* sr = static_cast<const StringRepr*>(rt.heap_.get_ptr(ptr));
            if (sr && sr->backing.value != 0) {
                rt.heap_.pin(sr->backing);
            }
        }
    }
}

void unpin_propset_heap_ref(Runtime& rt, HeapPtr ptr) noexcept
{
    if (ptr.value == 0) {
        return;
    }
    if (auto* header = rt.heap_.try_get_header(ptr)) {
        if (header->type_id == rt.string_type()) {
            const auto* sr = static_cast<const StringRepr*>(rt.heap_.get_ptr(ptr));
            if (sr && sr->backing.value != 0) {
                rt.heap_.unpin(sr->backing);
            }
        }
        rt.heap_.unpin(ptr);
    }
}

Value read_field_value(Runtime& rt, void* ptr, TypeID type_id)
{
    // Unwrap newtypes to find the underlying storage type while preserving the
    // original type_id so the returned value carries the correct (newtype) type.
    TypeID original_type_id = type_id;
    {
        const Type* t = rt.get_type(type_id);
        while (t && t->type_kind == TK_newtype && t->type_params[0].is<TypeID>()) {
            type_id = t->type_params[0].as<TypeID>();
            t = rt.get_type(type_id);
        }
    }

    if (type_id == rt.int_type()) {
        Value v = Value::make_int(*static_cast<int32_t*>(ptr));
        v.type_id = original_type_id;
        return v;
    }
    if (type_id == rt.float_type()) {
        Value v = Value::make_float(*static_cast<float*>(ptr));
        v.type_id = original_type_id;
        return v;
    }
    if (type_id == rt.bool_type()) {
        Value v = Value::make_bool(*static_cast<bool*>(ptr));
        v.type_id = original_type_id;
        return v;
    }
    if (type_id == rt.string_type()) {
        return Value::make_string(*static_cast<HeapPtr*>(ptr));
    }
    if (rt.is_object_like_type(type_id)) {
        Value v(original_type_id);
        v.storage = ValueStorage::immediate;
        v.data.oval = *static_cast<ObjectHandle*>(ptr);
        return v;
    }
    if (rt.is_native_value_type(type_id)) {
        const Type* type = rt.get_type(type_id);
        if (!type) { return Value{}; }
        HeapPtr value_ptr = rt.heap_.allocate(type->size, type->alignment, original_type_id);
        if (value_ptr.value == 0) { return Value{}; }
        std::memcpy(rt.heap_.get_ptr(value_ptr), ptr, type->size);
        return Value::make_heap(value_ptr, original_type_id);
    }

    const Type* type = rt.get_type(type_id);
    if (type && rt.type_table_.is_heap_type(type_id)) {
        return Value::make_heap(*static_cast<HeapPtr*>(ptr), original_type_id);
    }

    return Value{};
}

void write_field_value(Runtime& rt, void* ptr, TypeID type_id, const Value& value)
{
    // Unwrap newtypes to find the underlying storage type for writing raw bytes.
    {
        const Type* t = rt.get_type(type_id);
        while (t && t->type_kind == TK_newtype && t->type_params[0].is<TypeID>()) {
            type_id = t->type_params[0].as<TypeID>();
            t = rt.get_type(type_id);
        }
    }

    if (type_id == rt.int_type()) {
        *static_cast<int32_t*>(ptr) = value.data.ival;
        return;
    }
    if (type_id == rt.float_type()) {
        *static_cast<float*>(ptr) = value.data.fval;
        return;
    }
    if (type_id == rt.bool_type()) {
        *static_cast<bool*>(ptr) = value.data.bval;
        return;
    }
    if (type_id == rt.string_type()) {
        *static_cast<HeapPtr*>(ptr) = value.data.hptr;
        return;
    }
    if (rt.is_object_like_type(type_id)) {
        *static_cast<ObjectHandle*>(ptr) = value.data.oval;
        return;
    }
    if (rt.is_native_value_type(type_id)) {
        const Type* type = rt.get_type(type_id);
        void* src = rt.get_value_data_ptr(value);
        if (type && src) {
            std::memcpy(ptr, src, type->size);
        } else if (type) {
            std::memset(ptr, 0, type->size);
        }
        return;
    }

    *static_cast<HeapPtr*>(ptr) = value.data.hptr;
}

} // namespace

PropsetPoolManager::PropsetPoolManager()
    : cache_generation_{g_next_propset_cache_generation.fetch_add(1, std::memory_order_relaxed)}
{
    CHECK_F(cache_generation_ != 0, "Propset cache generation overflow");
}

// == Type Queries =============================================================

bool PropsetPoolManager::is_propset_type(const Runtime& rt, TypeID type_id) const
{
    const Type* type = rt.get_type(type_id);
    if (!type || type->type_kind != TK_struct || !type->type_params[0].is<StructID>()) {
        return false;
    }
    const StructDef* def = rt.type_table_.get(type->type_params[0].as<StructID>());
    return has_annotation(def, "propset");
}

Value PropsetPoolManager::find(Runtime& /*rt*/, TypeID propset_type, ObjectHandle obj)
{
    if (!nw::kernel::objects().valid(obj)) {
        return Value{};
    }

    propset_cache_select_generation(cache_generation_);

    size_t cache_idx = propset_cache_index(propset_type, obj);
    const PropsetCacheEntry& cache_entry = g_propset_cache[cache_idx];
    if (propset_cache_hit(cache_entry, propset_type, obj)) {
        auto* hdr = reinterpret_cast<PropsetHeader*>(cache_entry.entry);
        if (ABSL_PREDICT_TRUE(hdr->alive() && unpack_owner(hdr->owner_bits) == obj)) {
            Value out(propset_type);
            out.storage = ValueStorage::propset;
            out.data.propset_ptr = cache_entry.entry;
            return out;
        }
    }

    Pool* pool = get_pool(propset_type);
    if (!pool) {
        return Value{};
    }

    if (!propset_accepts_object_type(pool->info.object_type, obj.type)) {
        return Value{};
    }

    uint8_t* entry = get_entry(*pool, static_cast<uint32_t>(obj.id));
    if (!entry) {
        return Value{};
    }

    auto* hdr = reinterpret_cast<PropsetHeader*>(entry);
    if (!hdr->alive() || unpack_owner(hdr->owner_bits) != obj) {
        return Value{};
    }

    propset_cache_update(cache_idx, propset_type, obj, entry);

    Value out(propset_type);
    out.storage = ValueStorage::propset;
    out.data.propset_ptr = entry;
    return out;
}

// == Pool Management ==========================================================

PropsetPoolManager::Pool* PropsetPoolManager::get_pool(TypeID type_id)
{
    auto it = pools_.find(type_id);
    return it == pools_.end() ? nullptr : &it->second;
}

const PropsetPoolManager::Pool* PropsetPoolManager::get_pool(TypeID type_id) const
{
    auto it = pools_.find(type_id);
    return it == pools_.end() ? nullptr : &it->second;
}

PropsetPoolManager::Pool* PropsetPoolManager::ensure_pool(Runtime& rt, TypeID type_id)
{
    auto it = pools_.find(type_id);
    if (it != pools_.end()) {
        return &it->second;
    }

    const Type* type = rt.get_type(type_id);
    if (!type || type->type_kind != TK_struct || !type->type_params[0].is<StructID>()) {
        return nullptr;
    }
    const StructDef* def = rt.type_table_.get(type->type_params[0].as<StructID>());
    if (!has_annotation(def, "propset")) {
        return nullptr;
    }

    Pool pool;
    pool.info.type_id = type_id;
    pool.info.def = def;
    pool.info.object_type = def->propset_object_type;
    pool.entry_stride = align_up_u32(
        static_cast<uint32_t>(sizeof(PropsetHeader)) + def->size,
        static_cast<uint32_t>(alignof(PropsetHeader)));
    pool.info.field_types.reserve(def->field_count);
    for (uint32_t i = 0; i < def->field_count; ++i) {
        pool.info.field_types.push_back(def->fields[i].type_id);
        pool.info.offset_to_field[def->fields[i].offset] = i;
        if (def->fields[i].is_object_component_array) {
            pool.info.component_array_offsets.push_back(def->fields[i].offset);
        }
    }

    auto [inserted_it, _] = pools_.emplace(type_id, std::move(pool));
    register_object_type_propset(object_type_propsets_, inserted_it->second.info.object_type, type_id);
    return &inserted_it->second;
}

// == Chunk Access =============================================================

uint8_t* PropsetPoolManager::get_entry(Pool& pool, uint32_t object_id)
{
    uint32_t chunk_idx = object_id / chunk_size;
    uint32_t slot_idx = object_id % chunk_size;
    if (chunk_idx >= pool.chunks.size() || !pool.chunks[chunk_idx]) {
        return nullptr;
    }
    return pool.chunks[chunk_idx].get() + static_cast<size_t>(slot_idx) * pool.entry_stride;
}

uint8_t* PropsetPoolManager::get_or_alloc_entry(Pool& pool, uint32_t object_id)
{
    uint32_t chunk_idx = object_id / chunk_size;
    uint32_t slot_idx = object_id % chunk_size;
    if (chunk_idx >= pool.chunks.size()) {
        pool.chunks.resize(chunk_idx + 1);
    }
    if (!pool.chunks[chunk_idx]) {
        size_t chunk_bytes = static_cast<size_t>(chunk_size) * pool.entry_stride;
        pool.chunks[chunk_idx] = std::make_unique<uint8_t[]>(chunk_bytes);
        std::memset(pool.chunks[chunk_idx].get(), 0, chunk_bytes);
    }
    return pool.chunks[chunk_idx].get() + static_cast<size_t>(slot_idx) * pool.entry_stride;
}

// == Entry Lifecycle ==========================================================

void PropsetPoolManager::free_entry(Runtime& rt, Pool& pool, uint32_t /*object_id*/, PropsetHeader* hdr, uint8_t* data)
{
    if (!hdr->alive()) {
        return;
    }

    object_values_.release(unpack_owner(hdr->owner_bits));

    // Release pinned leaf heap references owned by this propset entry
    for (uint32_t i = 0; i < pool.info.def->heap_ref_count; ++i) {
        auto* ptr = reinterpret_cast<HeapPtr*>(data + pool.info.def->heap_ref_offsets[i]);
        if (ptr->value != 0) {
            unpin_propset_heap_ref(rt, *ptr);
            heap_owners_.erase(ptr->value);
            *ptr = HeapPtr{0};
        }
    }

    std::memset(data, 0, pool.info.def->size);
    hdr->owner_bits = 0;
    hdr->dirty_bits = 0;
    hdr->flags = 0; // Clears HDR_ALIVE and all other flags
}

void PropsetPoolManager::mark_entry_dirty(PropsetHeader* hdr, uint32_t field_index, bool is_heap_field) noexcept
{
    mark_entry_dirty(invalid_type_id, hdr, field_index, is_heap_field);
}

void PropsetPoolManager::mark_entry_dirty(TypeID propset_type, PropsetHeader* hdr, uint32_t field_index, bool /*is_heap_field*/) noexcept
{
    const bool newly_dirty = (hdr->flags & PropsetHeader::HDR_AGGREGATE_DIRTY) == 0;
    if (field_index < 64) {
        hdr->dirty_bits |= (uint64_t{1} << field_index);
    } else {
        hdr->dirty_bits = ~uint64_t{0};
    }
    hdr->flags |= PropsetHeader::HDR_AGGREGATE_DIRTY;
    hdr->flags &= ~PropsetHeader::HDR_IS_STATIC;
    if (newly_dirty) {
        if (propset_type != invalid_type_id && dirty_ring_count_ < dirty_ring_capacity) {
            dirty_ring_[dirty_ring_count_++] = DirtyKey{
                .propset_type = propset_type,
                .owner = unpack_owner(hdr->owner_bits),
            };
        } else {
            dirty_overflow_ = true;
        }
    }
}

void PropsetPoolManager::bind_heap_owner(Pool& pool, uint32_t object_id, uint32_t field_index, HeapPtr ptr)
{
    if (ptr.value == 0) {
        return;
    }
    heap_owners_[ptr.value] = HeapOwner{
        .propset_type = pool.info.type_id,
        .object_id = object_id,
        .field_index = field_index,
    };
}

void PropsetPoolManager::unbind_heap_owner(HeapPtr ptr)
{
    if (ptr.value == 0) {
        return;
    }
    heap_owners_.erase(ptr.value);
}

void PropsetPoolManager::update_entry_heap_liveness(Runtime& /*rt*/, Pool& pool, PropsetHeader* hdr, uint8_t* data)
{
    bool has_live = false;
    for (uint32_t i = 0; i < pool.info.def->heap_ref_count; ++i) {
        auto* ptr = reinterpret_cast<HeapPtr*>(data + pool.info.def->heap_ref_offsets[i]);
        if (ptr->value != 0) {
            has_live = true;
            break;
        }
    }
    if (has_live) {
        hdr->flags |= PropsetHeader::HDR_HAS_LIVE_HEAP_REFS;
    } else {
        hdr->flags &= ~PropsetHeader::HDR_HAS_LIVE_HEAP_REFS;
    }
}

// == get_or_create ============================================================

Value PropsetPoolManager::get_or_create(Runtime& rt, TypeID propset_type, ObjectHandle obj)
{
    const bool _pe0 = rt.is_vm_profile_enabled();
    const bool _pt0 = _pe0 && rt.is_vm_profile_timing_enabled();
    struct ProfileScope {
        Runtime& rt;
        bool enabled;
        bool timing;
        uint64_t start;
        ~ProfileScope()
        {
            if (enabled) {
                rt.record_propset_get_or_create(timing ? (propset_profile_now_ns() - start) : 0);
            }
        }
    } profile_scope{rt, _pe0, _pt0, _pt0 ? propset_profile_now_ns() : 0};

    if (!nw::kernel::objects().valid(obj)) {
        rt.fail("get_propset: invalid object handle");
        return Value{};
    }

    // Protect against stale pointers when runtimes/pools are recreated between
    // benchmark iterations or kernel reloads in the same thread.
    propset_cache_select_generation(cache_generation_);

    // Fast path: check thread-local cache first (~20-30ns vs ~150ns slow path)
    size_t cache_idx = propset_cache_index(propset_type, obj);
    const PropsetCacheEntry& cache_entry = g_propset_cache[cache_idx];
    if (propset_cache_hit(cache_entry, propset_type, obj)) {
        // Verify the entry is still alive (safety check)
        auto* hdr = reinterpret_cast<PropsetHeader*>(cache_entry.entry);
        if (ABSL_PREDICT_TRUE(hdr->alive())) {
            Value out(propset_type);
            out.storage = ValueStorage::propset;
            out.data.propset_ptr = cache_entry.entry;
            return out;
        }
        // Entry was freed, fall through to slow path
    }

    Pool* pool = ensure_pool(rt, propset_type);
    if (!pool) {
        rt.fail("get_propset: requested type is not a [[propset]] struct");
        return Value{};
    }

    if (!propset_accepts_object_type(pool->info.object_type, obj.type)) {
        rt.fail("get_propset: object type mismatch for type-restricted propset");
        return Value{};
    }

    uint32_t object_id = static_cast<uint32_t>(obj.id);
    uint8_t* entry = get_or_alloc_entry(*pool, object_id);
    auto* hdr = reinterpret_cast<PropsetHeader*>(entry);
    uint8_t* data = entry + sizeof(PropsetHeader);

    if (hdr->alive()) {
        if (unpack_owner(hdr->owner_bits) == obj) {
            // Fast path: entry is already initialized for this object
            // Update cache and return
            propset_cache_update(cache_idx, propset_type, obj, entry);
            Value out(propset_type);
            out.storage = ValueStorage::propset;
            out.data.propset_ptr = entry;
            return out;
        }
        // Same slot ID but different object version — stale entry, reinitialize
        free_entry(rt, *pool, object_id, hdr, data);
    }

    // Initialize a fresh entry
    std::memset(data, 0, pool->info.def->size);
    for (uint32_t i = 0; i < pool->info.def->field_count; ++i) {
        const FieldDef& field = pool->info.def->fields[i];
        if (!field.is_object_component_array) {
            rt.initialize_zero_defaults(field.type_id, data + field.offset);
        }
    }

    hdr->owner_bits = pack_owner(obj);
    hdr->dirty_bits = 0;
    hdr->flags = PropsetHeader::HDR_ALIVE | PropsetHeader::HDR_IS_STATIC;
    if (!pool->info.component_array_offsets.empty()) {
        hdr->flags |= PropsetHeader::HDR_HAS_COMPONENT_ARRAYS;
    }

    // Initialize arrays in object-lifetime component storage.
    if (hdr->has_component_arrays()) {
        for (uint32_t offset : pool->info.component_array_offsets) {
            auto* handle_ptr = reinterpret_cast<HeapPtr*>(data + offset);
            auto field_it = pool->info.offset_to_field.find(offset);
            if (field_it != pool->info.offset_to_field.end()) {
                uint32_t field_idx = field_it->second;
                TypeID field_type_id = pool->info.def->fields[field_idx].type_id;
                const Type* field_type = rt.get_type(field_type_id);
                if (field_type && field_type->type_kind == TK_array && field_type->type_params[0].is<TypeID>()) {
                    TypeID elem_type = field_type->type_params[0].as<TypeID>();
                    *handle_ptr = object_values_.create_array(rt,
                        ObjectValueOwner{obj, propset_type, field_idx}, elem_type, 0);
                    if (handle_ptr->value == 0) {
                        object_values_.release(obj);
                        std::memset(data, 0, pool->info.def->size);
                        hdr->flags = 0;
                        return Value{};
                    }
                }
            }
        }
    }

    // Bind and pin any non-zero leaf heap refs from default initialization
    if (pool->info.def->heap_ref_count > 0) {
        for (uint32_t i = 0; i < pool->info.def->heap_ref_count; ++i) {
            uint32_t heap_off = pool->info.def->heap_ref_offsets[i];
            auto* ptr = reinterpret_cast<HeapPtr*>(data + heap_off);
            auto field_it = pool->info.offset_to_field.find(heap_off);
            if (ptr->value != 0 && field_it != pool->info.offset_to_field.end()) {
                pin_propset_heap_ref(rt, *ptr);
                bind_heap_owner(*pool, object_id, field_it->second, *ptr);
            }
        }
    }

    update_entry_heap_liveness(rt, *pool, hdr, data);

    // Update cache with newly created entry
    propset_cache_update(cache_idx, propset_type, obj, entry);

    Value out(propset_type);
    out.storage = ValueStorage::propset;
    out.data.propset_ptr = entry;
    return out;
}

// == read_field ===============================================================

Value PropsetPoolManager::read_field(Runtime& rt, const Value& propset_ref, uint32_t offset, TypeID field_type, bool mark_heap_get_dirty)
{
    uint8_t* entry = propset_ref.data.propset_ptr;
    auto* hdr = reinterpret_cast<PropsetHeader*>(entry);
    uint8_t* data = entry + sizeof(PropsetHeader);

    if (!hdr->alive()) {
        rt.fail("dangling propset reference");
        return Value{};
    }

    // Fast path: non-heap scalar field with no component arrays.
    // Dirty marking on read only applies to heap fields, so we can return directly.
    if (!rt.type_table_.is_heap_type(field_type) && !hdr->has_component_arrays()) {
        return read_field_value(rt, data + offset, field_type);
    }

    // Slow path: heap field or entry contains component arrays.
    Pool* pool = get_pool(propset_ref.type_id);
    if (!pool) {
        rt.fail("dangling propset reference");
        return Value{};
    }

    auto field_it = pool->info.offset_to_field.find(offset);

    // Check for object-component array field.
    if (hdr->has_component_arrays() && field_it != pool->info.offset_to_field.end()
        && pool->info.def->fields[field_it->second].is_object_component_array) {
        auto* handle_ptr = reinterpret_cast<HeapPtr*>(data + offset);
        if (!object_values_.get_array(*handle_ptr)) {
            LOG_F(WARNING, "[PropsetPool] Object component array handle not initialized at offset {}", offset);
            return Value{};
        }
        Value out = Value::make_object_component_array(*handle_ptr, field_type);
        if (mark_heap_get_dirty) {
            mark_entry_dirty(pool->info.type_id, hdr, field_it->second, /*is_heap_field=*/false);
        }
        return out;
    }

    // Heap-typed propset fields are stored as HeapPtr slots owned by this row.
    if (rt.type_table_.is_heap_type(field_type)) {
        auto* ptr = reinterpret_cast<HeapPtr*>(data + offset);

        if (!mark_heap_get_dirty) {
            const auto* header = rt.heap_.try_get_header(*ptr);
            return header && header->type_id == field_type
                ? read_field_value(rt, data + offset, field_type)
                : Value{};
        }

        const auto ensure_initialized = [&]() {
            if (ptr->value == 0) {
                rt.initialize_zero_defaults(field_type, reinterpret_cast<uint8_t*>(ptr));
                if (ptr->value != 0) {
                    pin_propset_heap_ref(rt, *ptr);
                }
                if (field_it != pool->info.offset_to_field.end()) {
                    uint32_t object_id = unpack_owner_id(hdr->owner_bits);
                    bind_heap_owner(*pool, object_id, field_it->second, *ptr);
                }
                update_entry_heap_liveness(rt, *pool, hdr, data);
            }
        };

        if (ptr->value != 0) {
            bool valid = false;
            if (auto* header = rt.heap_.try_get_header(*ptr)) {
                valid = (header->type_id == field_type);
            }
            if (!valid) {
                unbind_heap_owner(*ptr);
                *ptr = HeapPtr{0};
            }
        }

        ensure_initialized();
    }

    Value out = read_field_value(rt, data + offset, field_type);

    if (mark_heap_get_dirty && rt.type_table_.is_heap_type(field_type)) {
        if (field_it != pool->info.offset_to_field.end()) {
            mark_entry_dirty(pool->info.type_id, hdr, field_it->second, /*is_heap_field=*/true);
            if (out.storage == ValueStorage::heap) {
                uint32_t object_id = unpack_owner_id(hdr->owner_bits);
                bind_heap_owner(*pool, object_id, field_it->second, out.data.hptr);
            }
            update_entry_heap_liveness(rt, *pool, hdr, data);
        }
    }

    return out;
}

// == write_field ==============================================================

bool PropsetPoolManager::prepare_record_array(Runtime& rt, const PropsetRecordDescription& binding,
    ObjectHandle owner, uint32_t count, FieldStorage& output, FieldEditFailure& failure)
{
    auto* pool = get_pool(binding.schema);
    const auto* definition = rt.get_struct_def(binding.schema);
    const auto* record = rt.get_struct_def(binding.record_type);
    const auto* object = nw::kernel::objects().get_object_base(owner);
    if (!object || object->handle() != owner) {
        failure = FieldEditFailure::target_changed;
        return false;
    }
    if (!pool || !definition || pool->info.def != definition || !definition->is_propset || definition->is_transient
        || binding.field >= definition->field_count || pool->info.field_types.size() != definition->field_count
        || pool->info.object_type != definition->propset_object_type
        || uint64_t{sizeof(PropsetHeader)} + definition->size > pool->entry_stride
        || !propset_accepts_object_type(pool->info.object_type, owner.type)
        || !record || !record->is_value_type || count > propset_snapshot_array_limit) { return false; }
    const auto& field = definition->fields[binding.field];
    const auto* array_type = rt.get_type(field.type_id);
    if (field.type_id != binding.array_type || pool->info.field_types[binding.field] != field.type_id
        || !field.is_object_component_array || uint64_t{field.offset} + sizeof(HeapPtr) > definition->size
        || !array_type || array_type->type_kind != TK_array || !array_type->type_params[0].is<TypeID>()
        || array_type->type_params[0].as<TypeID>() != binding.record_type) { return false; }
    auto* entry = get_entry(*pool, uint32_t(owner.id));
    if (!entry) {
        failure = FieldEditFailure::target_changed;
        return false;
    }
    auto* header = reinterpret_cast<PropsetHeader*>(entry);
    if (!header->alive() || header->owner_bits != owner.to_ull()) {
        failure = FieldEditFailure::target_changed;
        return false;
    }
    HeapPtr pointer;
    std::memcpy(&pointer, entry + sizeof(PropsetHeader) + field.offset, sizeof(pointer));
    FieldStorage staged{header, {}, pointer};
    failure = FieldEditFailure::value_changed;
    if (!object_values_.flat_elements(pointer, {owner, binding.schema, binding.field}, binding.record_type,
            record->size, 0, count, count, staged.values)) { return false; }
    output = staged;
    failure = FieldEditFailure::unavailable;
    return true;
}

bool PropsetPoolManager::prepare_primitive_field(Runtime& rt,
    const PropsetFieldDescription& binding, const PropsetSnapshotField& selection,
    FieldStorage& output, FieldEditFailure& failure)
{
    auto* pool = get_pool(binding.schema);
    const auto* definition = rt.get_struct_def(binding.schema);
    const auto* object = nw::kernel::objects().get_object_base(selection.owner);
    if (!pool || !definition || pool->info.def != definition || !definition->is_propset
        || binding.field >= definition->field_count
        || pool->info.field_types.size() != definition->field_count
        || pool->info.object_type != definition->propset_object_type
        || uint64_t{sizeof(PropsetHeader)} + definition->size > pool->entry_stride
        || !propset_accepts_object_type(pool->info.object_type, selection.owner.type)
        || selection.primitive != binding.primitive || !selection.present
        || (!selection.count && binding.shape != PropsetFieldShape::dynamic_array) || selection.total > propset_snapshot_array_limit
        || selection.first > selection.total || selection.count > selection.total - selection.first) {
        return false;
    }
    if (!object || object->handle() != selection.owner) {
        failure = FieldEditFailure::target_changed;
        return false;
    }
    TypeID storage;
    size_t stride = 0;
    switch (binding.primitive) {
    case PropsetPrimitive::integer:
        storage = rt.int_type();
        stride = sizeof(int32_t);
        break;
    case PropsetPrimitive::real:
        storage = rt.float_type();
        stride = sizeof(float);
        break;
    case PropsetPrimitive::boolean:
        storage = rt.bool_type();
        stride = sizeof(bool);
        break;
    case PropsetPrimitive::resref:
        if (binding.shape != PropsetFieldShape::dynamic_array) { return false; }
        storage = rt.type_id("core.types.ResRef", false);
        stride = sizeof(Resref);
        break;
    default:
        return false;
    }
    const auto* element = rt.get_type(binding.element_type);
    const auto* primitive = rt.get_type(storage);
    const auto& field = definition->fields[binding.field];
    const auto original = pool->info.offset_to_field.find(field.offset);
    if (!element || !primitive || binding.storage_type != storage
        || element->size != stride || primitive->size != stride || field.type_id != binding.field_type
        || pool->info.field_types[binding.field] != field.type_id
        || original == pool->info.offset_to_field.end() || original->second != binding.field) {
        return false;
    }
    auto* entry = get_entry(*pool, static_cast<uint32_t>(selection.owner.id));
    if (!entry) {
        failure = FieldEditFailure::target_changed;
        return false;
    }
    auto* header = reinterpret_cast<PropsetHeader*>(entry);
    if (!header->alive() || header->owner_bits != selection.owner.to_ull()) {
        failure = FieldEditFailure::target_changed;
        return false;
    }
    auto* data = entry + sizeof(PropsetHeader);
    FieldStorage prepared{header, {}};
    if (binding.shape == PropsetFieldShape::dynamic_array) {
        if (!field.is_object_component_array || uint64_t{field.offset} + sizeof(HeapPtr) > definition->size) { return false; }
        HeapPtr pointer;
        std::memcpy(&pointer, data + field.offset, sizeof(pointer));
        if (!object_values_.flat_elements(pointer,
                {selection.owner, binding.schema, binding.field}, binding.element_type, stride,
                selection.first, selection.count, selection.total, prepared.values)) { return false; }
        prepared.array = pointer;
    } else {
        if (field.is_object_component_array || selection.total != binding.extent
            || (binding.shape != PropsetFieldShape::scalar && binding.shape != PropsetFieldShape::fixed_array)
            || uint64_t{field.offset} + uint64_t{binding.extent} * stride > definition->size) {
            return false;
        }
        prepared.values = {data + field.offset + selection.first * stride, selection.count * stride};
    }
    output = prepared;
    return true;
}

bool PropsetPoolManager::prepare_text_ref_field(Runtime& rt, TypeID schema, uint32_t field_index,
    ObjectHandle owner, TextRefFieldStorage& output)
{
    static_assert(std::is_trivially_copyable_v<TextRef>);
    auto* pool = get_pool(schema);
    const auto* definition = rt.get_struct_def(schema);
    const auto* object = nw::kernel::objects().get_object_base(owner);
    if (!pool || !definition || pool->info.def != definition || !definition->is_propset
        || !definition->fields || field_index >= definition->field_count
        || pool->info.field_types.size() != definition->field_count
        || pool->info.object_type != definition->propset_object_type
        || uint64_t{sizeof(PropsetHeader)} + definition->size > pool->entry_stride
        || !object || object->handle() != owner
        || !propset_accepts_object_type(pool->info.object_type, owner.type)) {
        return false;
    }
    const auto type_id = rt.type_id("core.types.TextRef", false);
    const auto* type = rt.get_type(type_id);
    const auto& field = definition->fields[field_index];
    const auto original = pool->info.offset_to_field.find(field.offset);
    if (!type || !rt.is_native_value_type(type_id) || type->type_kind != TK_opaque
        || type->size != sizeof(TextRef)
        || type->alignment != alignof(TextRef) || type->contains_heap_refs
        || field.type_id != type_id || pool->info.field_types[field_index] != type_id
        || field.is_object_component_array
        || original == pool->info.offset_to_field.end() || original->second != field_index
        || field.offset % alignof(TextRef) != 0
        || uint64_t{field.offset} + sizeof(TextRef) > definition->size) {
        return false;
    }
    auto* entry = get_entry(*pool, static_cast<uint32_t>(owner.id));
    if (!entry) { return false; }
    auto* header = reinterpret_cast<PropsetHeader*>(entry);
    if (!header->alive() || header->owner_bits != owner.to_ull()) { return false; }
    auto* value = entry + sizeof(PropsetHeader) + field.offset;
    if (reinterpret_cast<uintptr_t>(value) % alignof(TextRef) != 0) { return false; }
    TextRefFieldStorage prepared{header, value, {}};
    std::memcpy(&prepared.current, value, sizeof(TextRef));
    output = prepared;
    return true;
}

bool PropsetPoolManager::write_field(Runtime& rt, const Value& propset_ref, uint32_t offset, TypeID field_type, const Value& value)
{
    const bool _pe1 = rt.is_vm_profile_enabled();
    const bool _pt1 = _pe1 && rt.is_vm_profile_timing_enabled();
    struct ProfileScope {
        Runtime& rt;
        bool enabled;
        bool timing;
        uint64_t start;
        ~ProfileScope()
        {
            if (enabled) {
                rt.record_propset_write_field(timing ? (propset_profile_now_ns() - start) : 0);
            }
        }
    } profile_scope{rt, _pe1, _pt1, _pt1 ? propset_profile_now_ns() : 0};

    uint8_t* entry = propset_ref.data.propset_ptr;
    if (rt.is_vm_profile_enabled()) {
        rt.record_propset_write_field_site(propset_ref.type_id, offset);
    }
    auto* hdr = reinterpret_cast<PropsetHeader*>(entry);
    uint8_t* data = entry + sizeof(PropsetHeader);

    if (!hdr->alive()) {
        rt.fail("dangling propset reference");
        return false;
    }

    Pool* pool = get_pool(propset_ref.type_id);
    if (!pool) {
        rt.fail("dangling propset reference");
        return false;
    }

    auto field_it = pool->info.offset_to_field.find(offset);

    // Component array identity is stable for the object's lifetime.
    if (field_it != pool->info.offset_to_field.end()
        && pool->info.def->fields[field_it->second].is_object_component_array) {
        rt.fail("cannot assign to propset array field (use .push(), .clear(), etc. instead)");
        return false;
    }

    const bool is_heap_field = rt.type_table_.is_heap_type(field_type);
    HeapPtr old_heap_ptr{};
    if (is_heap_field) {
        old_heap_ptr = *reinterpret_cast<HeapPtr*>(data + offset);
    }

    write_field_value(rt, data + offset, field_type, value);

    if (is_heap_field) {
        HeapPtr new_heap_ptr = *reinterpret_cast<HeapPtr*>(data + offset);
        if (new_heap_ptr.value != old_heap_ptr.value) {
            if (new_heap_ptr.value != 0) {
                pin_propset_heap_ref(rt, new_heap_ptr);
            }
            if (old_heap_ptr.value != 0) {
                unpin_propset_heap_ref(rt, old_heap_ptr);
                unbind_heap_owner(old_heap_ptr);
            }
        }
    }

    if (field_it != pool->info.offset_to_field.end()) {
        mark_entry_dirty(pool->info.type_id, hdr, field_it->second, is_heap_field);
        if (is_heap_field) {
            HeapPtr ptr = *reinterpret_cast<HeapPtr*>(data + offset);
            uint32_t object_id = unpack_owner_id(hdr->owner_bits);
            bind_heap_owner(*pool, object_id, field_it->second, ptr);
        }
    }

    update_entry_heap_liveness(rt, *pool, hdr, data);
    return true;
}

bool PropsetPoolManager::mark_field_mutation(const Value& propset_ref, uint32_t field_index)
{
    if (propset_ref.storage != ValueStorage::propset || !propset_ref.data.propset_ptr) {
        return false;
    }

    Pool* pool = get_pool(propset_ref.type_id);
    auto* hdr = reinterpret_cast<PropsetHeader*>(propset_ref.data.propset_ptr);
    if (!pool || !hdr->alive() || field_index >= pool->info.def->field_count) {
        return false;
    }

    mark_entry_dirty(pool->info.type_id, hdr, field_index);
    return true;
}

bool PropsetPoolManager::mark_offset_mutation(const Value& propset_ref, uint32_t offset)
{
    if (propset_ref.storage != ValueStorage::propset || !propset_ref.data.propset_ptr) {
        return false;
    }

    Pool* pool = get_pool(propset_ref.type_id);
    auto* hdr = reinterpret_cast<PropsetHeader*>(propset_ref.data.propset_ptr);
    if (!pool || !hdr->alive() || !pool->info.def || offset >= pool->info.def->size) {
        return false;
    }

    const auto it = pool->info.offset_to_field.find(offset);
    if (it != pool->info.offset_to_field.end()) {
        mark_entry_dirty(pool->info.type_id, hdr, it->second);
        return true;
    }

    // Sub-field inside an inline value_type struct or fixed array: find the owning top-level field.
    uint32_t owner_field = 64u;
    for (uint32_t i = 0; i < pool->info.def->field_count; ++i) {
        const auto& f = pool->info.def->fields[i];
        if (offset >= f.offset) {
            owner_field = i;
        } else {
            break;
        }
    }
    mark_entry_dirty(pool->info.type_id, hdr, owner_field);
    return true;
}

size_t PropsetPoolManager::drain_dirty_propsets(std::vector<PropsetDirtyEntry>& out)
{
    out.clear();
    if (!dirty_overflow_) {
        out.reserve(dirty_ring_count_);
        for (uint32_t i = 0; i < dirty_ring_count_; ++i) {
            const auto& key = dirty_ring_[i];
            Pool* pool = get_pool(key.propset_type);
            if (!pool) { continue; }
            uint8_t* entry = get_entry(*pool, static_cast<uint32_t>(key.owner.id));
            if (!entry) { continue; }
            auto* hdr = reinterpret_cast<PropsetHeader*>(entry);
            if (!hdr->alive() || unpack_owner(hdr->owner_bits) != key.owner
                || (hdr->flags & PropsetHeader::HDR_AGGREGATE_DIRTY) == 0) {
                continue;
            }
            out.push_back(PropsetDirtyEntry{
                .propset_type = key.propset_type,
                .owner = key.owner,
                .dirty_bits = hdr->dirty_bits,
            });
            hdr->dirty_bits = 0;
            hdr->flags &= ~PropsetHeader::HDR_AGGREGATE_DIRTY;
        }
        dirty_ring_count_ = 0;
        return out.size();
    }

    // Overflow or untyped-edit fallback: scan allocated chunks once and clear flags.
    for (auto& [type_id, pool] : pools_) {
        if (pool.entry_stride == 0) { continue; }
        for (auto& chunk : pool.chunks) {
            if (!chunk) { continue; }
            for (uint32_t slot = 0; slot < chunk_size; ++slot) {
                auto* hdr = reinterpret_cast<PropsetHeader*>(chunk.get() + static_cast<size_t>(slot) * pool.entry_stride);
                if (!hdr->alive() || (hdr->flags & PropsetHeader::HDR_AGGREGATE_DIRTY) == 0) {
                    continue;
                }
                out.push_back(PropsetDirtyEntry{
                    .propset_type = type_id,
                    .owner = unpack_owner(hdr->owner_bits),
                    .dirty_bits = hdr->dirty_bits,
                });
                hdr->dirty_bits = 0;
                hdr->flags &= ~PropsetHeader::HDR_AGGREGATE_DIRTY;
            }
        }
    }
    dirty_ring_count_ = 0;
    dirty_overflow_ = false;
    return out.size();
}

void PropsetPoolManager::clear_dirty_propsets() noexcept
{
    if (!dirty_overflow_) {
        for (uint32_t i = 0; i < dirty_ring_count_; ++i) {
            const auto& key = dirty_ring_[i];
            Pool* pool = get_pool(key.propset_type);
            if (!pool) { continue; }
            uint8_t* entry = get_entry(*pool, static_cast<uint32_t>(key.owner.id));
            if (!entry) { continue; }
            auto* hdr = reinterpret_cast<PropsetHeader*>(entry);
            if (hdr->alive() && unpack_owner(hdr->owner_bits) == key.owner) {
                hdr->dirty_bits = 0;
                hdr->flags &= ~PropsetHeader::HDR_AGGREGATE_DIRTY;
            }
        }
        dirty_ring_count_ = 0;
        return;
    }

    for (auto& [_, pool] : pools_) {
        if (pool.entry_stride == 0) { continue; }
        for (auto& chunk : pool.chunks) {
            if (!chunk) { continue; }
            for (uint32_t slot = 0; slot < chunk_size; ++slot) {
                auto* hdr = reinterpret_cast<PropsetHeader*>(chunk.get() + static_cast<size_t>(slot) * pool.entry_stride);
                if (hdr->alive()) {
                    hdr->dirty_bits = 0;
                    hdr->flags &= ~PropsetHeader::HDR_AGGREGATE_DIRTY;
                }
            }
        }
    }
    dirty_ring_count_ = 0;
    dirty_overflow_ = false;
}

// == Object Lifecycle =========================================================

void PropsetPoolManager::init_object_propsets(Runtime& rt, ObjectHandle obj)
{
    if (obj.type == ObjectType::invalid) { return; }

    auto it = object_type_propsets_.find(static_cast<uint8_t>(obj.type));
    if (it == object_type_propsets_.end()) { return; }

    for (TypeID type_id : it->second) {
        get_or_create(rt, type_id, obj);
    }
}

void PropsetPoolManager::free_object_propsets(Runtime& rt, ObjectHandle obj)
{
    // Invalidate cache entries for this object before freeing
    propset_cache_invalidate_object(obj);

    uint32_t object_id = static_cast<uint32_t>(obj.id);
    for (auto& [_, pool] : pools_) {
        uint8_t* entry = get_entry(pool, object_id);
        if (!entry) { continue; }
        auto* hdr = reinterpret_cast<PropsetHeader*>(entry);
        if (!hdr->alive() || unpack_owner(hdr->owner_bits) != obj) { continue; }
        uint8_t* data = entry + sizeof(PropsetHeader);
        free_entry(rt, pool, object_id, hdr, data);
    }
}

void PropsetPoolManager::prime_pools(Runtime& rt)
{
    const auto& types = rt.type_table_.types_;
    for (size_t i = 0; i < types.size(); ++i) {
        if (types[i].type_kind == TK_struct) {
            ensure_pool(rt, TypeID{static_cast<int32_t>(i + 1)});
        }
    }
}

void PropsetPoolManager::object_propset_types(ObjectType type, std::vector<TypeID>& out) const
{
    auto it = object_type_propsets_.find(static_cast<uint8_t>(type));
    if (it == object_type_propsets_.end()) { return; }

    out.insert(out.end(), it->second.begin(), it->second.end());
}

// == Heap Mutation Notification ===============================================

void PropsetPoolManager::mark_heap_mutation(HeapPtr ptr)
{
    if (ptr.value == 0) {
        return;
    }
    auto it = heap_owners_.find(ptr.value);
    if (it == heap_owners_.end()) {
        return;
    }

    Pool* pool = get_pool(it->second.propset_type);
    if (!pool) {
        return;
    }

    uint8_t* entry = get_entry(*pool, it->second.object_id);
    if (!entry) {
        return;
    }

    auto* hdr = reinterpret_cast<PropsetHeader*>(entry);
    mark_entry_dirty(pool->info.type_id, hdr, it->second.field_index, /*is_heap_field=*/true);
}

void PropsetPoolManager::mark_component_mutation(HeapPtr ptr)
{
    const ObjectValueOwner* value_owner = object_values_.owner(ptr);
    if (!value_owner) { return; }

    Pool* pool = get_pool(value_owner->propset_type);
    if (!pool) { return; }

    uint8_t* entry = get_entry(*pool, static_cast<uint32_t>(value_owner->object.id));
    if (!entry) { return; }

    auto* header = reinterpret_cast<PropsetHeader*>(entry);
    if (!header->alive() || unpack_owner(header->owner_bits) != value_owner->object) {
        return;
    }
    mark_entry_dirty(pool->info.type_id, header, value_owner->field_index);
}

IArray* PropsetPoolManager::component_array(HeapPtr ptr) noexcept
{
    return object_values_.get_array(ptr);
}

const IArray* PropsetPoolManager::component_array(HeapPtr ptr) const noexcept
{
    return object_values_.get_array(ptr);
}

const ObjectValueOwner* PropsetPoolManager::component_owner(HeapPtr ptr) const noexcept
{
    return object_values_.owner(ptr);
}

size_t PropsetPoolManager::component_node_count() const noexcept
{
    return object_values_.node_count();
}

size_t PropsetPoolManager::component_retained_bytes() const noexcept
{
    return object_values_.retained_bytes();
}

bool PropsetPoolManager::measure_object_storage(std::span<const ObjectHandle> input,
    std::span<ObjectValueStorage> output) const noexcept
{
    return object_values_.measure_objects(input, output);
}

// == Pruning ==================================================================

bool PropsetPoolManager::measure_object_storage(const Runtime& rt, std::span<const ObjectHandle> input,
    std::span<ObjectValueStorage> output) const noexcept
{
    if (input.size() != output.size() || input.size() > 128) { return false; }
    std::array<ObjectValueStorage, 128> staged{};
    if (!object_values_.measure_objects(input, std::span{staged}.first(input.size()))) { return false; }
    std::array<HeapPtr, 128> strings{};
    std::array<size_t, 128> bytes{};
    for (const auto& [_, pool] : pools_) {
        for (uint32_t field = 0; field < pool.info.def->field_count; ++field) {
            const auto& definition = pool.info.def->fields[field];
            auto type = definition.type_id;
            const Type* descriptor = rt.get_type(type);
            while (descriptor && descriptor->type_kind == TK_newtype && descriptor->type_params[0].is<TypeID>()) {
                type = descriptor->type_params[0].as<TypeID>();
                descriptor = rt.get_type(type);
            }
            if (type != rt.string_type()) { continue; }
            if (definition.offset > pool.info.def->size
                || sizeof(HeapPtr) > pool.info.def->size - definition.offset) { return false; }
            strings.fill({});
            for (size_t i = 0; i < input.size(); ++i) {
                const auto id = static_cast<uint32_t>(input[i].id);
                const auto chunk = id / chunk_size;
                if (chunk >= pool.chunks.size() || !pool.chunks[chunk]) { continue; }
                const auto* entry = pool.chunks[chunk].get() + size_t{id % chunk_size} * pool.entry_stride;
                const auto* header = reinterpret_cast<const PropsetHeader*>(entry);
                if (!header->alive() || header->owner_bits != input[i].to_ull()) { continue; }
                std::memcpy(&strings[i], entry + sizeof(PropsetHeader) + definition.offset, sizeof(HeapPtr));
            }
            if (!rt.measure_strings(std::span{strings}.first(input.size()), std::span{bytes}.first(input.size()))) { return false; }
            for (size_t i = 0; i < input.size(); ++i) {
                if (bytes[i] > std::numeric_limits<size_t>::max() - staged[i].bytes) { return false; }
                staged[i].bytes += bytes[i];
            }
        }
    }
    std::copy_n(staged.begin(), input.size(), output.begin());
    return true;
}

void PropsetPoolManager::prune_invalid_owners(Runtime& rt)
{
    for (auto& [_, pool] : pools_) {
        for (auto& chunk_ptr : pool.chunks) {
            if (!chunk_ptr) { continue; }
            uint8_t* chunk = chunk_ptr.get();
            for (uint32_t i = 0; i < chunk_size; ++i) {
                uint8_t* entry = chunk + static_cast<size_t>(i) * pool.entry_stride;
                auto* hdr = reinterpret_cast<PropsetHeader*>(entry);
                if (!hdr->alive()) { continue; }
                ObjectHandle owner = unpack_owner(hdr->owner_bits);
                if (!nw::kernel::objects().valid(owner)) {
                    uint32_t object_id = unpack_owner_id(hdr->owner_bits);
                    uint8_t* data = entry + sizeof(PropsetHeader);
                    free_entry(rt, pool, object_id, hdr, data);
                }
            }
        }
    }
}

} // namespace nw::smalls
