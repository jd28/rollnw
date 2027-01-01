#include "effects.hpp"

#include "../gameplay/visual_effects.hpp"
#include "../kernel/EventSystem.hpp"
#include "../kernel/Kernel.hpp"
#include "../kernel/TwoDACache.hpp"
#include "../objects/ObjectBase.hpp"
#include "../objects/ObjectManager.hpp"
#include "../smalls/Array.hpp"
#include "../smalls/Bytecode.hpp"
#include "../smalls/runtime.hpp"
#include "../util/profile.hpp"

#include "nlohmann/json.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>

namespace nw {

namespace {

void dispatch_on_effects(nw::ObjectBase* obj, const nw::Vector<nw::Effect*>& effects, bool is_apply,
    nw::EffectCallbackTimingStats* timing_stats = nullptr)
{
    if (!obj || effects.empty()) { return; }

    // Honour the registered event mask. It was stored and never read, so every
    // applied effect reached the policy regardless of whether it had a handler
    // -- decorative at the registration site and a per-application VM call for
    // the majority of types that want nothing.
    nw::Vector<nw::Effect*> wanted;
    wanted.reserve(effects.size());
    for (auto* effect : effects) {
        if (effect && nw::kernel::effects().wants_event_dispatch(effect->handle().type, is_apply)) {
            wanted.push_back(effect);
        }
    }
    if (wanted.empty()) { return; }
    const nw::Vector<nw::Effect*>& effects_to_dispatch = wanted;

    auto& rt = nw::kernel::runtime();
    auto* script = rt.get_module(nw::kernel::config().effects_policy_module());
    if (!script) { return; }

    // get_or_compile_module is O(1) when already compiled (hash map lookup).
    auto* bytecode_module = rt.get_or_compile_module(script);
    if (!bytecode_module) { return; }

    auto* fn = bytecode_module->get_function("on_effects");
    if (!fn) { return; }

    const auto marshal_start = timing_stats ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};

    nw::Vector<nw::smalls::Value> args;
    auto object_value = nw::smalls::Value::make_object(obj->handle());
    object_value.type_id = rt.object_subtype_for_tag(obj->handle().type);
    args.push_back(object_value);

    nw::Vector<nw::TypedHandle> pinned_handles;
    pinned_handles.reserve(effects_to_dispatch.size());

    nw::Vector<nw::smalls::Value> marshaled_effects;
    marshaled_effects.reserve(effects_to_dispatch.size());
    nw::smalls::TypeID effect_value_type = nw::smalls::invalid_type_id;

    for (const auto* effect : effects_to_dispatch) {
        if (!effect) { continue; }
        auto effect_handle = effect->handle().to_typed_handle();
        auto effect_value = nw::smalls::detail::make_value(&rt, effect_handle);
        if (effect_value.type_id == nw::smalls::invalid_type_id) {
            if (timing_stats) { ++timing_stats->dropped_invalid_handles; }
            continue;
        }
        if (effect_value_type == nw::smalls::invalid_type_id) {
            effect_value_type = effect_value.type_id;
        }
        // Pin as ENGINE_OWNED to prevent GC from collecting the handle cell
        // during marshaling and VM execution. Released below after execute_compiled.
        rt.set_handle_ownership(effect_handle, nw::smalls::OwnershipMode::ENGINE_OWNED);
        pinned_handles.push_back(effect_handle);
        marshaled_effects.push_back(effect_value);
    }

    auto release_pins = [&]() {
        for (const auto& h : pinned_handles) {
            rt.set_handle_ownership(h, nw::smalls::OwnershipMode::VM_OWNED);
        }
    };

    if (effect_value_type == nw::smalls::invalid_type_id || marshaled_effects.empty()) { return; }

    auto array_ptr = rt.create_array_typed(effect_value_type, marshaled_effects.size());
    if (!array_ptr.value) {
        release_pins();
        return;
    }

    auto* array = rt.get_array_typed(array_ptr);
    if (!array) {
        release_pins();
        return;
    }

    for (const auto& v : marshaled_effects) {
        array->append_value(v, rt);
    }

    auto* array_header = rt.heap_.get_header(array_ptr);
    if (!array_header) {
        release_pins();
        return;
    }

    args.push_back(nw::smalls::Value::make_heap(array_ptr, array_header->type_id));
    args.push_back(nw::smalls::Value::make_bool(is_apply));

    if (timing_stats) {
        timing_stats->marshal_ns += static_cast<uint64_t>(
            std::chrono::duration_cast<std::chrono::nanoseconds>(
                std::chrono::steady_clock::now() - marshal_start)
                .count());
    }

    const auto dispatch_start = timing_stats ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
    auto result = rt.execute_compiled(bytecode_module, fn, args);

    // For apply: keep handles ENGINE_OWNED so the GC cannot collect them while
    // the effects remain on the object — required for the remove dispatch to
    // read effect data (e.g. amount) from a valid handle cell.
    // For remove: release to VM_OWNED; the effects are being torn down so the
    // cells can be collected once the engine destroys the C++ Effect objects.
    if (!is_apply) {
        release_pins();
    }

    if (timing_stats) {
        timing_stats->dispatch_ns += static_cast<uint64_t>(
            std::chrono::duration_cast<std::chrono::nanoseconds>(
                std::chrono::steady_clock::now() - dispatch_start)
                .count());
    }

    if (!result.ok()) {
        LOG_F(WARNING, "[effects] on_effects failed: {}", result.error_message);
    }
}

void dispatch_on_effect_tick(nw::ObjectBase* obj, nw::Effect* effect)
{
    if (!obj || !effect) { return; }

    auto* rt = nw::kernel::services().get_mut<nw::smalls::Runtime>();
    if (!rt) { return; }

    auto* script = rt->get_module(nw::kernel::config().effects_policy_module());
    if (!script) { return; }

    auto* bytecode_module = rt->get_or_compile_module(script);
    if (!bytecode_module) { return; }

    auto* fn = bytecode_module->get_function("on_effect_tick");
    if (!fn) { return; }

    const nw::TypedHandle effect_handle = effect->handle().to_typed_handle();
    rt->intern_handle(effect_handle, nw::smalls::OwnershipMode::ENGINE_OWNED, true);
    auto effect_value = nw::smalls::detail::make_value(rt, effect_handle);
    if (effect_value.type_id == nw::smalls::invalid_type_id) {
        return;
    }

    auto object_value = nw::smalls::Value::make_object(obj->handle());
    object_value.type_id = rt->object_subtype_for_tag(obj->handle().type);

    nw::Vector<nw::smalls::Value> args;
    args.push_back(object_value);
    args.push_back(effect_value);

    auto result = rt->execute_compiled(bytecode_module, fn, args);
    if (!result.ok()) {
        LOG_F(WARNING, "[effects] on_effect_tick failed: {}", result.error_message);
    }
}

void pin_effect_handle(nw::Effect* effect, bool pin)
{
    if (!effect->link_root.is_valid() && (!(effect->tick_interval > 0.0f) || !std::isfinite(effect->tick_interval))) {
        return;
    }
    auto* rt = nw::kernel::services().get_mut<nw::smalls::Runtime>();
    if (!rt) { return; }
    const nw::TypedHandle effect_handle = effect->handle().to_typed_handle();
    if (!effect_handle.is_valid()) { return; }
    if (pin) {
        rt->intern_handle(effect_handle, nw::smalls::OwnershipMode::ENGINE_OWNED, true);
    } else {
        rt->set_handle_ownership(effect_handle, nw::smalls::OwnershipMode::VM_OWNED);
    }
}

struct ItemPropertyCatalog {
    Vector<ItemPropertyDefinition> definitions;
    Vector<const StaticTwoDA*> cost_tables;
    Vector<const StaticTwoDA*> param_tables;
    const StaticTwoDA* baseitem_table = nullptr;
};

bool load_item_property_tables(StringView index_name, StringView column,
    StringView kind, Vector<const StaticTwoDA*>& result)
{
    const auto* index = kernel::twodas().get(index_name);
    if (!index) {
        LOG_F(ERROR, "  ... missing item property {} index '{}'", kind, index_name);
        return false;
    }

    result.assign(index->rows(), nullptr);
    for (size_t row = 0; row < index->rows(); ++row) {
        const auto resref = index->get<StringView>(row, column);
        if (!resref) { continue; }

        result[row] = kernel::twodas().get(*resref);
        if (!result[row]) {
            LOG_F(ERROR,
                "  ... item property {} index row {} references missing table '{}'",
                kind, row, *resref);
            return false;
        }
    }
    return true;
}

const StaticTwoDA* resolve_item_property_table_reference(
    int32_t index, const Vector<const StaticTwoDA*>& tables,
    StringView source_column, size_t source_row, bool& valid)
{
    if (index < 0 || static_cast<size_t>(index) >= tables.size()
        || !tables[static_cast<size_t>(index)]) {
        LOG_F(ERROR,
            "  ... itempropdef row {} has invalid {} reference {}",
            source_row, source_column, index);
        valid = false;
        return nullptr;
    }
    return tables[static_cast<size_t>(index)];
}

bool build_item_property_catalog(ItemPropertyCatalog& result)
{
    if (!load_item_property_tables(
            "iprp_costtable", "Name", "cost", result.cost_tables)
        || !load_item_property_tables(
            "iprp_paramtable", "TableResRef", "parameter", result.param_tables)) {
        return false;
    }

    const auto* definitions = kernel::twodas().get("itempropdef");
    result.baseitem_table = kernel::twodas().get("itemprops");
    if (!definitions || !result.baseitem_table) {
        LOG_F(ERROR,
            "  ... missing required item property table '{}'",
            definitions ? "itemprops" : "itempropdef");
        return false;
    }

    result.definitions.reserve(definitions->rows());
    bool valid = true;
    for (size_t row = 0; row < definitions->rows(); ++row) {
        ItemPropertyDefinition definition;
        definitions->get_to(row, "Name", definition.name);

        if (const auto resref = definitions->get<StringView>(row, "SubTypeResRef")) {
            definition.subtype = kernel::twodas().get(*resref);
            if (!definition.subtype) {
                LOG_F(ERROR,
                    "  ... itempropdef row {} references missing subtype table '{}'",
                    row, *resref);
                valid = false;
            }
        }
        if (const auto index = definitions->get<int32_t>(row, "CostTableResRef")) {
            definition.cost_table = resolve_item_property_table_reference(
                *index, result.cost_tables, "CostTableResRef", row, valid);
        }
        if (const auto index = definitions->get<int32_t>(row, "Param1ResRef")) {
            definition.param_table = resolve_item_property_table_reference(
                *index, result.param_tables, "Param1ResRef", row, valid);
        }
        definitions->get_to(row, "Cost", definition.cost);
        definitions->get_to(row, "GameStrRef", definition.game_string);
        definitions->get_to(row, "Description", definition.description);
        result.definitions.push_back(definition);
    }
    return valid;
}

} // namespace

DEFINE_RULE_TYPE(EffectType);

Effect::Effect()
    : Effect(EffectType::invalid())
{
}

Effect::Effect(EffectType type_)
{
    handle_.type = type_;
}

Effect::~Effect() = default;

void Effect::reset()
{
    handle_ = EffectHandle{};
    link_root = {};
    duration = 0.0f;
    tick_interval = 0.0f;
    expiry_tick = 0;

    versus_ = Versus{};
    std::fill(ints(), ints() + ints_count, 0);
    std::fill(floats(), floats() + floats_count, 0.0f);
    for (uint16_t i = 0; i < strings_count; ++i) {
        strings()[i].clear();
    }
}

float Effect::get_float(size_t index) const noexcept
{
    return index < floats_count ? floats()[index] : 0.0f;
}

int Effect::get_int(size_t index) const noexcept
{
    return index < ints_count ? ints()[index] : 0;
}

StringView Effect::get_string(size_t index) const noexcept
{
    return index < strings_count ? strings()[index] : StringView{};
}

EffectHandle& Effect::handle() noexcept
{
    return handle_;
}

const EffectHandle& Effect::handle() const noexcept
{
    return handle_;
}

void Effect::set_float(size_t index, float value)
{
    if (index < floats_count) { floats()[index] = value; }
}

void Effect::set_int(size_t index, int value)
{
    if (index < ints_count) { ints()[index] = value; }
}

void Effect::set_string(size_t index, String value)
{
    if (index < strings_count) { strings()[index] = std::move(value); }
}

void Effect::set_versus(Versus vs) { versus_ = vs; }

const Versus& Effect::versus() const noexcept { return versus_; }

// == EffectArray =============================================================
// ============================================================================

EffectArray::EffectArray(nw::MemoryResource* allocator)
    : allocator_(allocator)
{
}

EffectArray::iterator EffectArray::begin() { return effects_.begin(); }
EffectArray::const_iterator EffectArray::begin() const { return effects_.begin(); }

EffectArray::iterator EffectArray::end() { return effects_.end(); }
EffectArray::const_iterator EffectArray::end() const { return effects_.end(); }

bool EffectArray::add(Effect* effect)
{
    if (!effect) { return false; }
    auto needle = effect->handle();

    auto comp = [](const EffectHandle& lhs, const EffectHandle& rhs) {
        return std::tie(lhs.type, lhs.subtype) < std::tie(rhs.type, rhs.subtype);
    };
    auto it = std::lower_bound(std::begin(effects_), std::end(effects_), needle, comp);
    effects_.insert(it, needle);
    ++effect_version;

    return true;
}

void EffectArray::clear()
{
    if (effects_.empty()) { return; }

    effects_.clear();
    ++effect_version;
}

void EffectArray::erase(EffectArray::iterator first, EffectArray::iterator last)
{
    if (first != last) { ++effect_version; }
    effects_.erase(first, last);
}

bool EffectArray::remove(Effect* effect)
{
    if (!effect) { return false; }
    auto needle = effect->handle();
    int count = 0;

    auto it = std::remove_if(std::begin(effects_), std::end(effects_), [&count, needle](const EffectHandle& handle) {
        if (needle == handle) {
            ++count;
            return true;
        }
        return false;
    });
    effects_.erase(it, std::end(effects_));
    if (count > 0) { ++effect_version; }
    return count > 0;
}

size_t EffectArray::size() const noexcept
{
    return effects_.size();
}

size_t EffectArray::capacity() const noexcept
{
    return effects_.capacity();
}

// == EffectSystem ============================================================
// ============================================================================

const std::type_index EffectSystem::type_index{typeid(EffectSystem)};

EffectSystem::EffectSystem(MemoryResource* allocator)
    : Service(allocator)
    , pool_()
{
}

bool EffectSystem::add(EffectType type, EffectFunc apply, EffectFunc remove)
{
    return add(type, effect_object_mask_all, effect_event_none, std::move(apply), std::move(remove), false);
}

bool EffectSystem::add(EffectType type, uint32_t object_mask, EffectFunc apply, EffectFunc remove)
{
    return add(type, object_mask, effect_event_none, std::move(apply), std::move(remove), false);
}

bool EffectSystem::add(EffectType type, uint32_t object_mask, uint32_t event_mask, EffectFunc apply, EffectFunc remove,
    bool has_versus_component)
{
    auto [it, added] = registry_.try_emplace(*type);
    it->second.object_mask = object_mask;
    it->second.event_mask = event_mask;
    it->second.has_versus_component = has_versus_component;
    it->second.apply = std::move(apply);
    it->second.remove = std::move(remove);
    return added;
}

bool EffectSystem::wants_event_dispatch(EffectType type, bool is_apply) const
{
    auto it = registry_.find(*type);
    if (it == std::end(registry_)) { return false; }
    const uint32_t wanted = is_apply ? effect_event_apply : effect_event_remove;
    return (it->second.event_mask & wanted) != 0;
}

bool EffectSystem::wants_tick_dispatch(EffectType type) const
{
    auto it = registry_.find(*type);
    if (it == std::end(registry_)) { return false; }
    return (it->second.event_mask & effect_event_tick) != 0;
}

bool EffectSystem::apply(ObjectBase* obj, Effect* effect)
{
    if (!effect || effect->link_root.is_valid()) { return false; }
    auto it = registry_.find(*effect->handle().type);
    if (it == std::end(registry_)) { return false; }

    if (!obj) { return false; }
    uint32_t obj_mask = effect_object_mask(obj->handle().type);
    if ((it->second.object_mask & obj_mask) == 0) {
        return false;
    }

    if (it->second.apply && it->second.apply(obj, effect)) {
        return true;
    }
    if (!it->second.apply) {
        return true;
    }
    return false;
}

namespace {

// Round positive durations up to a whole tick. Cap before conversion so
// the countdown's integer percentage calculation also fits in uint64_t.
uint64_t duration_ticks(float seconds)
{
    if (!(seconds > 0.f)) { return 0; }
    const double ticks = std::ceil(static_cast<double>(seconds) * static_cast<double>(kernel::ticks_per_second));
    return static_cast<uint64_t>(std::min(ticks, 1e15));
}

void schedule_effect_expiry(ObjectBase* obj, Effect* effect)
{
    if (!obj || !effect || !(effect->duration > 0.0f)) {
        return;
    }

    // Deliberately not kernel::events(), which throws when the service is
    // absent; an effect applied without an event service stays permanent
    // instead of taking the caller down.
    auto* event_system = kernel::services().get_mut<kernel::EventSystem>();
    if (!event_system) {
        return;
    }

    effect->expiry_tick = event_system->current_tick() + duration_ticks(effect->duration);
    event_system->add_at(kernel::EventType::remove_effect, obj, effect->expiry_tick, effect);
}

void schedule_effect_tick(ObjectBase* obj, Effect* effect)
{
    if (!obj || !effect || !(effect->tick_interval > 0.0f) || !std::isfinite(effect->tick_interval)) {
        return;
    }

    auto* event_system = kernel::services().get_mut<kernel::EventSystem>();
    if (!event_system) {
        return;
    }

    event_system->add_in(kernel::EventType::tick_effect, obj, duration_ticks(effect->tick_interval), effect);
}

} // namespace

std::vector<ActiveSpell> project_active_spells(ObjectHandle actor)
{
    std::vector<ActiveSpell> result;
    if (actor.type != ObjectType::creature) { return result; }
    const auto* obj = kernel::objects().get_object_base(actor);
    if (!obj || obj->effects().size() == 0) { return result; }
    // Independent applications can have different durations. Show the one
    // that will expire last. Only linked roots have a deadline.
    std::array<uint64_t, active_spell_limit> deadlines;
    const auto now = kernel::events().current_tick();
    for (const auto& row : obj->effects()) {
        const auto id = *row.spell_id;
        if (id < 0 || !row.effect || row.effect->expiry_tick <= now) { continue; }
        const auto total = duration_ticks(row.effect->duration);
        if (!total) { continue; }
        const auto left = std::min(total, row.effect->expiry_tick - now);
        const auto percent = static_cast<uint8_t>((left * 100 + total - 1) / total);
        const auto index = size_t(std::ranges::find(result, id, &ActiveSpell::spell) - result.begin());
        if (index == result.size()) {
            if (index == active_spell_limit) { continue; }
            result.push_back({id, percent});
        } else if (row.effect->expiry_tick > deadlines[index]) {
            result[index].percent = percent;
        } else {
            continue;
        }
        deadlines[index] = row.effect->expiry_tick;
    }
    return result;
}

bool EffectSystem::apply_to(ObjectBase* obj, Effect* effect)
{
    if (!obj || !effect) {
        return false;
    }

    if (!apply(obj, effect)) {
        return false;
    }

    if (!obj->effects().add(effect)) {
        return false;
    }

    pin_effect_handle(effect, true);
    dispatch_on_effects(obj, {effect}, true);

    if (event_callback_) {
        event_callback_(obj, effect, true);
    }

    schedule_effect_expiry(obj, effect);
    schedule_effect_tick(obj, effect);

    return true;
}

size_t EffectSystem::apply_to(ObjectBase* obj, const Vector<Effect*>& effects, Vector<Effect*>* failed)
{
    if (!obj) {
        if (failed) {
            failed->insert(std::end(*failed), std::begin(effects), std::end(effects));
        }
        return 0;
    }

    Vector<Effect*> applied_effects;
    applied_effects.reserve(effects.size());
    size_t applied = 0;
    for (auto* effect : effects) {
        if (!effect) { continue; }
        if (!apply(obj, effect) || !obj->effects().add(effect)) {
            if (failed) { failed->push_back(effect); }
            continue;
        }
        pin_effect_handle(effect, true);
        ++applied;
        applied_effects.push_back(effect);
    }

    if (!applied_effects.empty()) {
        auto* timing = callback_timing_enabled_ ? &callback_timing_stats_ : nullptr;
        if (timing) {
            timing->effects_scanned += effects.size();
            timing->effects_dispatched += applied_effects.size();
        }
        dispatch_on_effects(obj, applied_effects, true, timing);
        if (timing) { ++timing->batches; }
        if (event_batch_callback_) { event_batch_callback_(obj, applied_effects, true); }
        for (auto* effect : applied_effects) {
            schedule_effect_expiry(obj, effect);
            schedule_effect_tick(obj, effect);
        }
    }

    return applied;
}

bool EffectSystem::apply_linked_to(ObjectBase* obj, const Vector<Effect*>& members)
{
    if (!obj || members.empty()) { return false; }
    // Validate the entire group before publishing any rows or scheduling events.
    for (auto it = members.begin(); it != members.end(); ++it) {
        const auto* effect = *it;
        if (!effect || effect->link_root.is_valid() || get(effect->handle().runtime_handle) != effect
            || std::find(members.begin(), it, effect) != it
            || std::ranges::any_of(obj->effects(), [effect](const EffectHandle& row) { return row.effect == effect; })) {
            return false;
        }
    }
    if (members.size() == 1) { return apply_to(obj, members.front()); }
    for (auto* effect : members) {
        if (!apply(obj, effect)) { return false; }
    }

    auto* first = members.front();
    const auto& source = first->handle();
    for (auto* effect : members) {
        effect->link_root = source.runtime_handle;
        effect->handle().creator = source.creator;
        effect->handle().spell_id = source.spell_id;
        effect->handle().category = source.category;
        effect->duration = first->duration;
        obj->effects().add(effect);
        pin_effect_handle(effect, true);
        schedule_effect_tick(obj, effect);
    }
    schedule_effect_expiry(obj, first);
    dispatch_on_effects(obj, members, true);
    if (event_batch_callback_) { event_batch_callback_(obj, members, true); }
    return true;
}

bool EffectSystem::tick_effect(ObjectBase* obj, Effect* effect)
{
    if (!obj || !effect || !(effect->tick_interval > 0.0f) || !std::isfinite(effect->tick_interval)) {
        return false;
    }

    const ObjectHandle obj_handle = obj->handle();
    const TypedHandle effect_handle = effect->handle().runtime_handle;
    auto is_still_applied = [](const ObjectBase* target, TypedHandle h) {
        return std::any_of(target->effects().begin(), target->effects().end(),
            [h](const EffectHandle& eh) { return eh.runtime_handle == h; });
    };
    if (!is_still_applied(obj, effect_handle)) {
        return false;
    }

    const uint64_t gen_before = kernel::services().generation();
    if (wants_tick_dispatch(effect->handle().type)) {
        dispatch_on_effect_tick(obj, effect);
    }
    if (kernel::services().generation() != gen_before) {
        return true;
    }

    auto* live_obj = kernel::objects().get_object_base(obj_handle);
    auto* live_effect = get(effect_handle);
    if (!live_obj || !live_effect || !is_still_applied(live_obj, effect_handle)) {
        return true;
    }

    schedule_effect_tick(live_obj, live_effect);
    return true;
}

Effect* EffectSystem::create(EffectType type)
{
    TypedHandle handle = pool_.allocate_effect();
    if (!handle.is_valid()) { return nullptr; }

    auto* effect = static_cast<Effect*>(pool_.get(handle));
    if (!effect) { return nullptr; }

    effect->reset();
    effect->handle().type = type;
    effect->handle().effect = effect;
    effect->handle().runtime_handle = handle;

    return effect;
}

Effect* EffectSystem::get(TypedHandle handle)
{
    if (!handle.is_valid() || handle.type != RuntimeObjectPool::TYPE_EFFECT) {
        return nullptr;
    }
    return static_cast<Effect*>(pool_.get(handle));
}

const Effect* EffectSystem::get(TypedHandle handle) const
{
    if (!handle.is_valid() || handle.type != RuntimeObjectPool::TYPE_EFFECT) {
        return nullptr;
    }
    return static_cast<const Effect*>(pool_.get(handle));
}

void EffectSystem::destroy(Effect* effect)
{
    if (!effect) { return; }
    pool_.destroy(effect->handle().to_typed_handle());
}

void EffectSystem::initialize(kernel::ServiceInitTime time)
{
    NW_PROFILE_SCOPE_N("effects.initialize");

    if (time != kernel::ServiceInitTime::kernel_start && time != kernel::ServiceInitTime::module_post_load) {
        return;
    }

    auto start = std::chrono::high_resolution_clock::now();

    LOG_F(INFO, "kernel: effect system initializing...");
    ItemPropertyCatalog candidate;
    if (build_item_property_catalog(candidate)) {
        ip_definitions_.swap(candidate.definitions);
        ip_cost_table_.swap(candidate.cost_tables);
        ip_param_table_.swap(candidate.param_tables);
        itemprop_table_ = candidate.baseitem_table;
        LOG_F(INFO,
            "  ... published item property catalog: {} definitions, {} cost rows, {} parameter rows",
            ip_definitions_.size(), ip_cost_table_.size(), ip_param_table_.size());
    } else {
        ip_definitions_.clear();
        ip_cost_table_.clear();
        ip_param_table_.clear();
        itemprop_table_ = nullptr;
        LOG_F(ERROR, "  ... rejected item property catalog");
    }

    auto elapsed = std::chrono::high_resolution_clock::now() - start;
    LOG_F(INFO, "kernel: effect system initialized. ({}ms)",
        std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count());
}

const StaticTwoDA* EffectSystem::ip_cost_table(size_t table) const
{
    if (table >= ip_cost_table_.size()) { return nullptr; }
    return ip_cost_table_[table];
}

const ItemPropertyDefinition* EffectSystem::ip_definition(ItemPropertyType type) const
{
    if (type.idx() >= ip_definitions_.size()) { return nullptr; }
    return &ip_definitions_[type.idx()];
}

const Vector<ItemPropertyDefinition>& EffectSystem::ip_definitions() const noexcept
{
    return ip_definitions_;
}

const StaticTwoDA* EffectSystem::ip_param_table(size_t table) const
{
    if (table >= ip_param_table_.size()) { return nullptr; }
    return ip_param_table_[table];
}

const StaticTwoDA* EffectSystem::itemprops() const noexcept
{
    return itemprop_table_;
}

bool EffectSystem::remove(ObjectBase* obj, Effect* effect)
{
    if (!effect) { return false; }
    auto it = registry_.find(*effect->handle().type);
    if (it == std::end(registry_)) { return false; }

    if (!obj) { return false; }
    uint32_t obj_mask = effect_object_mask(obj->handle().type);
    if ((it->second.object_mask & obj_mask) == 0) {
        return false;
    }

    if (it->second.remove && it->second.remove(obj, effect)) {
        return true;
    }
    if (!it->second.remove) {
        return true;
    }
    return false;
}

bool EffectSystem::remove_from(ObjectBase* obj, Effect* effect)
{
    if (!obj || !effect) {
        return false;
    }
    if (effect->link_root.is_valid()) {
        return remove_from(obj, Vector<Effect*>{effect}) != 0;
    }

    if (!remove(obj, effect)) {
        return false;
    }

    if (!obj->effects().remove(effect)) {
        return false;
    }

    dispatch_on_effects(obj, {effect}, false);
    pin_effect_handle(effect, false);
    effect->expiry_tick = 0;

    if (event_callback_) {
        event_callback_(obj, effect, false);
    }

    return true;
}

size_t EffectSystem::remove_from(ObjectBase* obj, const Vector<Effect*>& effects,
    bool destroy, Vector<Effect*>* failed)
{
    if (!obj) {
        if (failed) {
            failed->insert(std::end(*failed), std::begin(effects), std::end(effects));
        }
        return 0;
    }

    Vector<Effect*> removed_effects;
    removed_effects.reserve(effects.size());
    size_t removed = 0;
    for (auto* effect : effects) {
        if (!effect) { continue; }
        if (effect->link_root.is_valid()) {
            // A dispel may select a child. Teardown can supply every member.
            if (std::ranges::find(removed_effects, effect) != removed_effects.end()) { continue; }
            const auto root = effect->link_root;
            const auto belongs = [root](const EffectHandle& row) {
                return row.effect && row.effect->link_root == root;
            };
            const auto start = removed_effects.size();
            auto& active = obj->effects();
            for (const auto& row : active) {
                if (belongs(row)) { removed_effects.push_back(row.effect); }
            }
            if (removed_effects.size() == start || !std::all_of(removed_effects.begin() + start, removed_effects.end(), [&](Effect* member) { return remove(obj, member); })) {
                removed_effects.resize(start);
                if (failed) { failed->push_back(effect); }
                continue;
            }
            active.erase(std::remove_if(active.begin(), active.end(), belongs), active.end());
            removed += removed_effects.size() - start;
            continue;
        }
        if (!remove(obj, effect) || !obj->effects().remove(effect)) {
            if (failed) { failed->push_back(effect); }
            continue;
        }
        ++removed;
        removed_effects.push_back(effect);
    }

    if (!removed_effects.empty()) {
        auto* timing = callback_timing_enabled_ ? &callback_timing_stats_ : nullptr;
        if (timing) {
            timing->effects_scanned += effects.size();
            timing->effects_dispatched += removed_effects.size();
        }
        dispatch_on_effects(obj, removed_effects, false, timing);
        for (auto* effect : removed_effects) {
            pin_effect_handle(effect, false);
            effect->link_root = {};
            effect->expiry_tick = 0;
        }
        if (timing) { ++timing->batches; }
        if (event_batch_callback_) { event_batch_callback_(obj, removed_effects, false); }
    }

    if (destroy) {
        for (auto* effect : removed_effects) {
            this->destroy(effect);
        }
    }

    return removed;
}

void EffectSystem::set_event_callback(EffectEventFunc callback)
{
    event_callback_ = callback;
}

void EffectSystem::set_event_batch_callback(EffectBatchEventFunc callback)
{
    event_batch_callback_ = callback;
}

void EffectSystem::set_callback_timing_enabled(bool enabled)
{
    callback_timing_enabled_ = enabled;
}

void EffectSystem::reset_callback_timing()
{
    callback_timing_stats_ = {};
}

EffectCallbackTimingStats EffectSystem::callback_timing_stats() const
{
    return callback_timing_stats_;
}

nlohmann::json EffectSystem::stats() const
{
    nlohmann::json j;
    j["effect system"] = {
        {"item_property_catalog", {
                                      {"definitions", ip_definitions_.size()},
                                      {"cost_table_rows", ip_cost_table_.size()},
                                      {"param_table_rows", ip_param_table_.size()},
                                      {"has_baseitem_table", itemprop_table_ != nullptr},
                                  }},
        {"callback_timing_enabled", callback_timing_enabled_},
        {"callback_timing", {
                                {"filter_ns", callback_timing_stats_.filter_ns},
                                {"marshal_ns", callback_timing_stats_.marshal_ns},
                                {"dispatch_ns", callback_timing_stats_.dispatch_ns},
                                {"batches", callback_timing_stats_.batches},
                                {"effects_scanned", callback_timing_stats_.effects_scanned},
                                {"effects_dispatched", callback_timing_stats_.effects_dispatched},
                                {"dropped_invalid_handles", callback_timing_stats_.dropped_invalid_handles},
                            }},
    };
    return j;
}

} // namespace nw
