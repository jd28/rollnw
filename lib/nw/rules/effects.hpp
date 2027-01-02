#pragma once

#include "../objects/ObjectHandle.hpp"
#include "../util/FunctionPtr.hpp"
#include "../util/HandlePool.hpp"
#include "RuntimeObject.hpp"
#include "Spell.hpp"
#include "Versus.hpp"
#include "items.hpp"
#include "rule_type.hpp"

#include <array>

namespace nw {

// == Effect ==================================================================
// ============================================================================

DECLARE_RULE_TYPE(EffectType);

struct Effect;

enum struct EffectCategory {
    magical,
    extraordinary,
    supernatural,
    item,
    innate,
};

struct EffectHandle {
    TypedHandle runtime_handle;

    EffectType type = EffectType::invalid();
    int subtype = -1;
    ObjectHandle creator;
    Spell spell_id = Spell::invalid();
    EffectCategory category = EffectCategory::magical;
    int32_t visual = -1; // Profile attachment, copied with the applied effect.
    Effect* effect = nullptr;

    bool operator==(const EffectHandle&) const = default;
    auto operator<=>(const EffectHandle&) const = default;

    TypedHandle to_typed_handle() const { return runtime_handle; }
};

struct Effect : RuntimeObject {
    static constexpr uint16_t ints_count = 20;
    static constexpr uint16_t floats_count = 6;
    static constexpr uint16_t strings_count = 4;

    Effect();
    explicit Effect(EffectType type_);
    virtual ~Effect();

    /// Clears the effect such that it's as if default constructed
    void reset();

    /// Gets a floating point value
    float get_float(size_t index) const noexcept;

    /// Gets an integer point value
    int get_int(size_t index) const noexcept;

    /// Gets a string value
    StringView get_string(size_t index) const noexcept;

    // Data accessors
    int* ints() noexcept { return ints_.data(); }
    const int* ints() const noexcept { return ints_.data(); }

    float* floats() noexcept { return floats_.data(); }
    const float* floats() const noexcept { return floats_.data(); }

    String* strings() noexcept { return strings_.data(); }
    const String* strings() const noexcept { return strings_.data(); }

    /// Total size of an Effect instance
    static constexpr size_t total_size() noexcept
    {
        return sizeof(Effect);
    }

    /// Gets the effect's handle
    EffectHandle& handle() noexcept;

    /// Gets the effect's handle
    const EffectHandle& handle() const noexcept;

    /// Sets a floating point value
    void set_float(size_t index, float value);

    /// Sets an integer point value
    void set_int(size_t index, int value);

    /// Sets a string value
    void set_string(size_t index, String value);

    /// Sets the versus value
    void set_versus(Versus vs);

    /// Gets the versus value
    const Versus& versus() const noexcept;

    /// Lifetime in seconds. Zero or negative means permanent -- the effect
    /// lasts until something removes it explicitly. A positive duration is
    /// scheduled for removal by EffectSystem::apply_to().
    float duration = 0.0f;
    /// Recurring tick interval in seconds. Zero or negative means non-repeating.
    /// A positive interval schedules EventType::tick_effect every
    /// ceil(tick_interval * ticks_per_second) ticks while the effect stays active.
    float tick_interval = 0.0f;
    /// Valid only while linked. All members share the first member's runtime handle.
    TypedHandle link_root;
    /// Scheduled EventSystem deadline. Zero for permanent effects and link children.
    uint64_t expiry_tick = 0;

private:
    EffectHandle handle_;
    Versus versus_;
    std::array<int, ints_count> ints_{};
    std::array<float, floats_count> floats_{};
    std::array<String, strings_count> strings_{};
};

// == EffectArray =============================================================
// ============================================================================

struct EffectArray {
    EffectArray(nw::MemoryResource* allocator = nw::kernel::global_allocator());

    using storage = Vector<EffectHandle>;

    using iterator = storage::iterator;
    using const_iterator = storage::const_iterator;

    /// Adds an effect
    bool add(Effect* effect);

    /// Clears all effect handles
    void clear();

    iterator begin();
    const_iterator begin() const;

    iterator end();
    const_iterator end() const;

    /// Removes a range of effects
    void erase(iterator first, iterator last);

    /// Removes an effect
    bool remove(Effect* effect);

    /// Gets the number of applied effects
    size_t size() const noexcept;

    /// Allocated handle slots, including unused capacity retained after clear.
    size_t capacity() const noexcept;

    uint32_t effect_version = 0;

private:
    /// Retained from construction; this registry's storage is not yet allocator-aware.
    [[maybe_unused]] nw::MemoryResource* allocator_ = nullptr;
    storage effects_;
};

// == EffectSystem ============================================================
// ============================================================================

enum struct EquipIndex : uint32_t;
struct ObjectBase;
struct StaticTwoDA;

using EffectFunc = FunctionPtr<bool(ObjectBase*, const Effect*)>;
using EffectEventFunc = FunctionPtr<void(ObjectBase*, const Effect*, bool)>;
using EffectBatchEventFunc = FunctionPtr<void(ObjectBase*, const Vector<Effect*>&, bool)>;
using EffectPair = std::pair<EffectFunc, EffectFunc>;

constexpr uint32_t effect_object_mask_none = 0;
constexpr uint32_t effect_object_mask_all = 0xffffffffu;
constexpr uint32_t effect_event_none = 0;
constexpr uint32_t effect_event_apply = 1u << 0;
constexpr uint32_t effect_event_remove = 1u << 1;
constexpr uint32_t effect_event_tick = 1u << 2;
constexpr uint32_t effect_event_all = effect_event_apply | effect_event_remove;

constexpr uint32_t effect_object_mask(ObjectType type)
{
    return 1u << static_cast<uint32_t>(type);
}

struct EffectTypeMetadata {
    uint32_t object_mask = effect_object_mask_all;
    uint32_t event_mask = effect_event_none;
    bool has_versus_component = false;
    EffectFunc apply;
    EffectFunc remove;
};

struct EffectCallbackTimingStats {
    uint64_t filter_ns = 0;
    uint64_t marshal_ns = 0;
    uint64_t dispatch_ns = 0;
    uint64_t batches = 0;
    uint64_t effects_scanned = 0;
    uint64_t effects_dispatched = 0;
    uint64_t dropped_invalid_handles = 0;
};

struct EffectLimits {
    std::pair<int, int> ability{-12, 12};
    std::pair<int, int> armor_class{-20, 20};
    std::pair<int, int> attack{-20, 20};
    std::pair<int, int> saves{-20, 20};
    std::pair<int, int> skill{-50, 50};
};

struct EffectSystem : public kernel::Service {
    const static std::type_index type_index;

    EffectSystem(MemoryResource* scope);
    virtual ~EffectSystem() = default;

    /// Adds an effect type to the registry
    bool add(EffectType type, EffectFunc apply, EffectFunc remove);

    /// Adds an effect type to the registry with object mask metadata
    bool add(EffectType type, uint32_t object_mask, EffectFunc apply, EffectFunc remove);

    /// Adds an effect type to the registry with object and event mask metadata
    bool add(EffectType type, uint32_t object_mask, uint32_t event_mask, EffectFunc apply, EffectFunc remove,
        bool has_versus_component = false);

    /// True when the type is registered and its event mask selects this event.
    /// Effect types registered with ``effect_event_none`` want no script
    /// dispatch at all; before this was consulted the mask was stored and never
    /// read, so every applied effect reached the policy's ``on_effects``
    /// whether or not it had a handler there.
    bool wants_event_dispatch(EffectType type, bool is_apply) const;
    bool wants_tick_dispatch(EffectType type) const;

    /// Executes one recurring tick for a live effect on `obj` and reschedules
    /// the next tick if the effect remains attached to `obj`.
    bool tick_effect(ObjectBase* obj, Effect* effect);

    /// Applies an effect to an object
    bool apply(ObjectBase* obj, Effect* effect);

    /// Applies and commits an effect to an object
    bool apply_to(ObjectBase* obj, Effect* effect);

    /// Applies and commits multiple effects; returns committed count
    size_t apply_to(ObjectBase* obj, const Vector<Effect*>& effects, Vector<Effect*>* failed = nullptr);

    /// Commit one linked group. The first member owns the source and expiry.
    bool apply_linked_to(ObjectBase* obj, const Vector<Effect*>& members);

    /// Creates an effect
    Effect* create(EffectType type);

    /// Gets an effect by typed handle
    Effect* get(TypedHandle handle);
    const Effect* get(TypedHandle handle) const;

    /// Destroys an effect
    void destroy(Effect* effect);

    /// Initialize effect system
    virtual void initialize(kernel::ServiceInitTime time) override;

    /// Gets an item property cost table
    const StaticTwoDA* ip_cost_table(size_t table) const;

    /// Gets an item property definition
    const ItemPropertyDefinition* ip_definition(ItemPropertyType type) const;

    /// Gets all item property definitions
    const Vector<ItemPropertyDefinition>& ip_definitions() const noexcept;

    /// Gets an item property param table
    const StaticTwoDA* ip_param_table(size_t table) const;

    /// Gets the 'itemprops.2da' table;
    const StaticTwoDA* itemprops() const noexcept;

    /// Removes an effect to an object
    bool remove(ObjectBase* obj, Effect* effect);

    /// Removes and commits an effect from an object
    bool remove_from(ObjectBase* obj, Effect* effect);

    /// Removes and commits multiple effects; returns committed count
    size_t remove_from(ObjectBase* obj, const Vector<Effect*>& effects,
        bool destroy = false, Vector<Effect*>* failed = nullptr);

    /// Sets post-commit effect event callback
    void set_event_callback(EffectEventFunc callback);

    /// Sets post-commit bulk effect event callback
    void set_event_batch_callback(EffectBatchEventFunc callback);

    /// Enables/disables callback timing capture (off by default)
    void set_callback_timing_enabled(bool enabled);

    /// Resets callback timing counters
    void reset_callback_timing();

    /// Gets callback timing counters snapshot
    EffectCallbackTimingStats callback_timing_stats() const;

    /// Gets stats regarding the effect system
    nlohmann::json stats() const override;

    /// Effect related limits
    EffectLimits limits;

private:
    absl::flat_hash_map<int32_t, EffectTypeMetadata> registry_;
    Vector<ItemPropertyDefinition> ip_definitions_;
    Vector<const StaticTwoDA*> ip_cost_table_;
    Vector<const StaticTwoDA*> ip_param_table_;
    const StaticTwoDA* itemprop_table_ = nullptr;
    EffectEventFunc event_callback_;
    EffectBatchEventFunc event_batch_callback_;
    bool callback_timing_enabled_ = false;
    EffectCallbackTimingStats callback_timing_stats_;

    RuntimeObjectPool pool_;
};

} // namespace nw
