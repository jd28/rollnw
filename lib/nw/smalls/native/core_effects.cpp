#include "../stdlib.hpp"

#include "../../objects/Creature.hpp"
#include "../../rules/effects.hpp"

#include <algorithm>

namespace nw::smalls {

void register_core_effects(Runtime& rt)
{
    if (rt.get_native_module("core.effects")) {
        return;
    }

    rt.module("core.effects")
        .handle_type("Effect", nw::RuntimeObjectPool::TYPE_EFFECT)
        .function("invalid", +[]() -> nw::TypedHandle { return {}; })
        .function("create", +[]() -> nw::TypedHandle {
            auto* eff = nw::kernel::effects().create(nw::EffectType::invalid());
            if (!eff) { return {}; }
            return eff->handle().to_typed_handle(); })
        .function("apply", +[](nw::TypedHandle eff) {
            auto* e = nw::kernel::effects().get(eff);
            if (!e) {
                return;
            }

            nw::TypedHandle typed = e->handle().to_typed_handle();
            nw::kernel::runtime().set_handle_ownership(typed, OwnershipMode::ENGINE_OWNED); })
        .function("is_valid", +[](nw::TypedHandle eff) -> bool { return nw::kernel::effects().get(eff) != nullptr; })
        .function("is_link_child", +[](nw::TypedHandle eff) -> bool {
            const auto* e = nw::kernel::effects().get(eff);
            return e && e->link_root.is_valid() && e->link_root != eff; })
        .function("destroy", +[](nw::TypedHandle eff) {
            auto* e = nw::kernel::effects().get(eff);
            if (!e) {
                return;
            }

            auto mode = nw::kernel::runtime().handle_ownership(eff);
            if (!mode || *mode != OwnershipMode::VM_OWNED) {
                return;
            }

            nw::kernel::effects().destroy(e); })
        .function("get_int", +[](nw::TypedHandle eff, int32_t index) -> int32_t {
            auto* e = nw::kernel::effects().get(eff);
            if (!e || index < 0 || index >= nw::Effect::ints_count) {
                return 0;
            }
            return e->get_int(static_cast<size_t>(index)); })
        .function("set_int", +[](nw::TypedHandle eff, int32_t index, int32_t value) {
            auto* e = nw::kernel::effects().get(eff);
            if (!e || index < 0 || index >= nw::Effect::ints_count) {
                return;
            }
            e->set_int(static_cast<size_t>(index), value); })
        .function("set_ints", +[](nw::TypedHandle eff, IArray* values) {
            auto* e = nw::kernel::effects().get(eff);
            if (!e || !values) {
                return;
            }

            const size_t count = std::min(values->size(), size_t(nw::Effect::ints_count));
            Value temp;
            auto& runtime = nw::kernel::runtime();
            for (size_t i = 0; i < count; ++i) {
                if (!values->get_value(i, temp, runtime)) {
                    break;
                }
                if (temp.type_id != runtime.int_type()) {
                    continue;
                }
                e->set_int(i, temp.data.ival);
            } })
        .function("get_type", +[](nw::TypedHandle eff) -> int32_t {
            auto* e = nw::kernel::effects().get(eff);
            if (!e) {
                return -1;
            }
            return *e->handle().type; })
        .function("set_type", +[](nw::TypedHandle eff, int32_t effect_type) {
            auto* e = nw::kernel::effects().get(eff);
            if (!e || e->link_root.is_valid()) {
                return;
            }
            e->handle().type = nw::EffectType::make(effect_type); })
        .function("get_subtype", +[](nw::TypedHandle eff) -> int32_t {
            auto* e = nw::kernel::effects().get(eff);
            if (!e) {
                return -1;
            }
            return e->handle().subtype; })
        .function("set_subtype", +[](nw::TypedHandle eff, int32_t subtype) {
            auto* e = nw::kernel::effects().get(eff);
            if (!e || e->link_root.is_valid()) {
                return;
            }
            e->handle().subtype = subtype; })
        .function("get_category", +[](nw::TypedHandle eff) -> int32_t {
            auto* e = nw::kernel::effects().get(eff);
            return e ? static_cast<int32_t>(e->handle().category) : -1; })
        .function("set_category", +[](nw::TypedHandle eff, int32_t category) {
            auto* e = nw::kernel::effects().get(eff);
            if (!e || e->link_root.is_valid() || category < 0 || category > static_cast<int32_t>(nw::EffectCategory::innate)) {
                return;
            }
            e->handle().category = static_cast<nw::EffectCategory>(category); })
        .function("get_spell_id", +[](nw::TypedHandle eff) -> int32_t {
            auto* e = nw::kernel::effects().get(eff);
            return e ? *e->handle().spell_id : -1; })
        .function("set_spell_id", +[](nw::TypedHandle eff, int32_t spell_id) {
            auto* e = nw::kernel::effects().get(eff);
            if (!e || e->link_root.is_valid()) {
                return;
            }
            e->handle().spell_id = spell_id >= 0 ? nw::Spell::make(spell_id) : nw::Spell::invalid(); })
        .function("get_creator", +[](nw::TypedHandle eff) -> nw::ObjectHandle {
            auto* e = nw::kernel::effects().get(eff);
            return e ? e->handle().creator : nw::ObjectHandle{}; })
        .function("set_creator", +[](nw::TypedHandle eff, nw::ObjectHandle creator) {
            auto* e = nw::kernel::effects().get(eff);
            if (!e || e->link_root.is_valid()) {
                return;
            }
            e->handle().creator = creator; })
        .function("get_duration", +[](nw::TypedHandle eff) -> float {
            auto* e = nw::kernel::effects().get(eff);
            return e ? e->duration : 0.0f; })
        .function("set_visual", +[](nw::TypedHandle eff, int32_t visual) {
            if (visual < -1 || nw::kernel::runtime().handle_ownership(eff) != OwnershipMode::VM_OWNED) { return; }
            if (auto* e = nw::kernel::effects().get(eff)) { e->handle().visual = visual; } })
        .function("set_duration", +[](nw::TypedHandle eff, float seconds) {
            auto* e = nw::kernel::effects().get(eff);
            if (!e || e->link_root.is_valid() || e->expiry_tick != 0) {
                return;
            }
            e->duration = seconds; })
        .function("get_tick_interval", +[](nw::TypedHandle eff) -> float {
            auto* e = nw::kernel::effects().get(eff);
            return e ? e->tick_interval : 0.0f; })
        .function("set_tick_interval", +[](nw::TypedHandle eff, float seconds) {
            auto* e = nw::kernel::effects().get(eff);
            if (!e || e->link_root.is_valid()) {
                return;
            }
            e->tick_interval = seconds; })
        .function("register_type_metadata", +[](int32_t effect_type, int32_t object_mask, int32_t event_mask, bool has_versus_component) { nw::kernel::effects().add(
                                                                                                                                               nw::EffectType::make(effect_type),
                                                                                                                                               static_cast<uint32_t>(object_mask),
                                                                                                                                               static_cast<uint32_t>(event_mask),
                                                                                                                                               {},
                                                                                                                                               {},
                                                                                                                                               has_versus_component); })
        .finalize();
}

} // namespace nw::smalls
