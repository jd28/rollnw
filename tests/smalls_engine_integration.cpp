#include "item_gff_builders.hpp"
#include "nwn1_test_builders.hpp"
#include "smalls_fixtures.hpp"

#include "nwn1_script_test_helpers.hpp"
#include <nw/compat/nwn1/body_part_catalog.hpp>
#include <nw/formats/StaticTwoDA.hpp>
#include <nw/gameplay/actions.hpp>
#include <nw/kernel/EventSystem.hpp>
#include <nw/kernel/Rules.hpp>
#include <nw/objects/Creature.hpp>
#include <nw/objects/Door.hpp>
#include <nw/objects/Item.hpp>
#include <nw/objects/ObjectComponentSystem.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/objects/Placeable.hpp>
#include <nw/objects/Player.hpp>
#include <nw/objects/Store.hpp>
#include <nw/resources/StaticDirectory.hpp>
#include <nw/rules/combat.hpp>
#include <nw/rules/feats.hpp>
#include <nw/smalls/Array.hpp>
#include <nw/smalls/data_spec.hpp>
#include <nw/smalls/runtime.hpp>
#include <nw/util/scope_exit.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <limits>
#include <set>

namespace fs = std::filesystem;

class SmallsEngineIntegration : public ::testing::Test {
protected:
    void SetUp() override
    {
        nw::kernel::services().start();
        nw::kernel::runtime().add_module_path(fs::path("stdlib/core"));
        nw::kernel::runtime().add_module_path(fs::path("stdlib/nwn1"));
    }

    void TearDown() override
    {
        nw::kernel::services().shutdown();
    }
};

namespace {

bool set_int_propset_field(nw::smalls::Runtime& rt, nw::smalls::Value ref,
    const char* field_name, int32_t value)
{
    const auto* def = rt.get_struct_def(ref.type_id);
    if (!def) { return false; }

    const uint32_t index = def->field_index(field_name);
    if (index == UINT32_MAX) { return false; }

    const auto& field = def->fields[index];
    return rt.write_value_field_at_offset(ref, field.offset, rt.int_type(),
        nw::smalls::Value::make_int(value));
}

bool seed_creature_appearance_propset(nw::Creature* creature,
    nw::Appearance appearance,
    int32_t head,
    int32_t torso,
    int32_t phenotype = 0)
{
    if (!creature) { return false; }

    auto& rt = nw::kernel::runtime();
    rt.init_object_propsets(creature->handle());
    const auto tid = rt.type_id("nwn1.propsets.CreatureAppearance", false);
    if (tid == nw::smalls::invalid_type_id) { return false; }

    auto ref = rt.get_or_create_propset_ref(tid, creature->handle());
    if (ref.type_id == nw::smalls::invalid_type_id) { return false; }

    return set_int_propset_field(rt, ref, "appearance", *appearance)
        && set_int_propset_field(rt, ref, "body_part_head", head)
        && set_int_propset_field(rt, ref, "body_part_torso", torso)
        && set_int_propset_field(rt, ref, "phenotype", phenotype);
}

void remove_known_spell_from_script(nw::Creature* creature, nw::Class class_, nw::Spell spell)
{
    if (!creature || class_ == nw::Class::invalid() || spell == nw::Spell::invalid()) { return; }

    nw::Vector<nw::smalls::Value> args;
    args.push_back(nwn1::bridge::make_object_arg(creature->handle()));
    args.push_back(nw::smalls::Value::make_int(*class_));
    args.push_back(nw::smalls::Value::make_int(*spell));
    nwn1::bridge::call_nwn1_module_void("nwn1.creature", "remove_known_spell", args);
}

int32_t creature_ability_score_from_script(const nw::Creature* creature, nw::Ability ability, bool base = false)
{
    if (!creature || ability == nw::Ability::invalid()) { return 0; }

    nw::Vector<nw::smalls::Value> args;
    args.push_back(nwn1::bridge::make_object_arg(creature->handle()));
    args.push_back(nw::smalls::Value::make_int(*ability));
    args.push_back(nw::smalls::Value::make_bool(base));
    return nwn1::bridge::call_nwn1_module_int("nwn1.creature", "get_ability_score", args).value_or(0);
}

} // namespace

TEST_F(SmallsEngineIntegration, NativeIntegerBoundariesRejectBeforeIndexConversion)
{
    auto& rt = nw::kernel::runtime();
    auto* creature = nw::kernel::objects().make<nw::Creature>();
    ASSERT_NE(creature, nullptr);

    auto* script = rt.load_module_from_source(
        "test.native_integer_boundaries", R"(
        import core.array as Array;
        import core.combat as Combat;
        import core.effects as Effects;

        fn effect_valid_at(obj: object, index: int): bool {
            return Effects.is_valid(Combat.object_effect_at(obj, index));
        }

        fn effect_type_at(obj: object, index: int): int {
            return Effects.get_type(Combat.object_effect_at(obj, index));
        }

        fn find_effect(obj: object, effect_type: int, start: int): int {
            return Combat.object_find_first_effect_of(obj, effect_type, -1, start);
        }

        fn effect_int_roundtrip(index: int): int {
            var effect = Effects.create();
            Effects.set_int(effect, index, 42);
            var result = Effects.get_int(effect, index);
            Effects.destroy(effect);
            return result;
        }

        fn slice_len(start: int, end: int): int {
            var values: array!(int) = {10, 20, 30};
            return Array.len(Array.slice(values, start, end));
        }
    )");
    ASSERT_NE(script, nullptr);
    ASSERT_EQ(script->errors(), 0);

    auto object = nw::smalls::Value::make_object(creature->handle());
    object.type_id = rt.object_subtype_for_tag(creature->handle().type);
    const auto call_object_index = [&](const char* function, int32_t index) {
        nw::Vector<nw::smalls::Value> args{
            object, nw::smalls::Value::make_int(index)};
        return rt.execute_script(script, function, args);
    };
    const auto call_find = [&](int32_t effect_type, int32_t start) {
        nw::Vector<nw::smalls::Value> args{
            object,
            nw::smalls::Value::make_int(effect_type),
            nw::smalls::Value::make_int(start),
        };
        return rt.execute_script(script, "find_effect", args);
    };
    const auto call_int = [&](const char* function, int32_t value) {
        nw::Vector<nw::smalls::Value> args{
            nw::smalls::Value::make_int(value)};
        return rt.execute_script(script, function, args);
    };
    const auto call_int_pair = [&](const char* function, int32_t first,
                                   int32_t second) {
        nw::Vector<nw::smalls::Value> args{
            nw::smalls::Value::make_int(first),
            nw::smalls::Value::make_int(second),
        };
        return rt.execute_script(script, function, args);
    };

    auto result = call_object_index("effect_valid_at", 0);
    ASSERT_TRUE(result.ok());
    EXPECT_FALSE(result.value.data.bval);
    result = call_find(1, std::numeric_limits<int32_t>::min());
    ASSERT_TRUE(result.ok());
    EXPECT_EQ(result.value.data.ival, -1);

    auto* first = nwn1::effect_haste();
    auto* second = nwn1::effect_damage_resistance(nw::Damage::make(8), 5);
    ASSERT_NE(first, nullptr);
    ASSERT_NE(second, nullptr);
    ASSERT_TRUE(nw::kernel::effects().apply_to(creature, first));
    ASSERT_TRUE(nw::kernel::effects().apply_to(creature, second));

    for (const int32_t index : {0, 1}) {
        result = call_object_index("effect_valid_at", index);
        ASSERT_TRUE(result.ok());
        EXPECT_TRUE(result.value.data.bval);
    }
    for (const int32_t index : {std::numeric_limits<int32_t>::min(), -1, 2,
             std::numeric_limits<int32_t>::max()}) {
        result = call_object_index("effect_valid_at", index);
        ASSERT_TRUE(result.ok());
        EXPECT_FALSE(result.value.data.bval);
    }

    result = call_object_index("effect_type_at", 1);
    ASSERT_TRUE(result.ok());
    const int32_t second_type = result.value.data.ival;
    result = call_find(second_type, 1);
    ASSERT_TRUE(result.ok());
    EXPECT_EQ(result.value.data.ival, 1);
    result = call_find(second_type, std::numeric_limits<int32_t>::min());
    ASSERT_TRUE(result.ok());
    EXPECT_EQ(result.value.data.ival, 1);
    result = call_find(second_type, std::numeric_limits<int32_t>::max());
    ASSERT_TRUE(result.ok());
    EXPECT_EQ(result.value.data.ival, -1);

    for (const int32_t index : {0, int32_t{nw::Effect::ints_count - 1}}) {
        result = call_int("effect_int_roundtrip", index);
        ASSERT_TRUE(result.ok());
        EXPECT_EQ(result.value.data.ival, 42);
    }
    for (const int32_t index : {std::numeric_limits<int32_t>::min(), -1,
             int32_t{nw::Effect::ints_count},
             std::numeric_limits<int32_t>::max()}) {
        result = call_int("effect_int_roundtrip", index);
        ASSERT_TRUE(result.ok());
        EXPECT_EQ(result.value.data.ival, 0);
    }

    result = call_int_pair("slice_len", 0, 3);
    ASSERT_TRUE(result.ok());
    EXPECT_EQ(result.value.data.ival, 3);
    result = call_int_pair("slice_len", -2,
        std::numeric_limits<int32_t>::max());
    ASSERT_TRUE(result.ok());
    EXPECT_EQ(result.value.data.ival, 2);
    result = call_int_pair("slice_len",
        std::numeric_limits<int32_t>::min(),
        std::numeric_limits<int32_t>::max());
    ASSERT_TRUE(result.ok());
    EXPECT_EQ(result.value.data.ival, 3);
    result = call_int_pair("slice_len",
        std::numeric_limits<int32_t>::max(),
        std::numeric_limits<int32_t>::max());
    ASSERT_TRUE(result.ok());
    EXPECT_EQ(result.value.data.ival, 0);
}

TEST_F(SmallsEngineIntegration, CoreCreatureAbilityApisReflectAppliedEffects)
{
    auto& rt = nw::kernel::runtime();

    auto* creature = nw::kernel::objects().load_file<nw::Creature>("test_data/user/development/drorry.utc");
    ASSERT_NE(creature, nullptr);

    std::string_view source = R"(
        from nwn1.constants import { ability_strength };
        import core.object as O;
        import nwn1.creature as C;
        import core.effects as E;
        import nwn1.effects as NWEff;

        fn main(target: Creature): int {
            var before = C.get_ability_score(target, ability_strength);
            var base_before = C.get_ability_score(target, ability_strength, true);
            var mod_before = C.get_ability_modifier(target, ability_strength);

            var eff = NWEff.ability_modifier(ability_strength, 2);
            if (!O.apply_effect(target, eff)) {
                return 0;
            }
            if (!O.has_effect_applied(target, eff)) {
                return 0;
            }

            var after = C.get_ability_score(target, ability_strength);
            var base_after = C.get_ability_score(target, ability_strength, true);
            var mod_after = C.get_ability_modifier(target, ability_strength);

            if (!O.remove_effect(target, eff)) {
                return 0;
            }
            if (O.has_effect_applied(target, eff)) {
                return 0;
            }

            var removed = C.get_ability_score(target, ability_strength);
            var removed_mod = C.get_ability_modifier(target, ability_strength);

            if (after == before + 2
                && base_after == base_before
                && mod_after == mod_before + 1
                && removed == before
                && removed_mod == mod_before) {
                return 1;
            }

            return 0;
        }
    )";

    auto* script = rt.load_module_from_source("test.core_creature_ability_effects", source);
    ASSERT_NE(script, nullptr);
    ASSERT_EQ(script->errors(), 0);

    nw::Vector<nw::smalls::Value> args;
    auto creature_value = nw::smalls::Value::make_object(creature->handle());
    creature_value.type_id = rt.object_subtype_for_tag(creature->handle().type);
    args.push_back(creature_value);

    auto result = rt.execute_script(script, "main", args);
    ASSERT_TRUE(result.ok());
    EXPECT_EQ(result.value.data.ival, 1);

    nw::kernel::objects().destroy(creature->handle());
}

TEST_F(SmallsEngineIntegration, CoreVisualSnapshotsOwnMixedRowsAcrossMutationAndCollection)
{
    using namespace nw;
    using namespace nw::smalls;
    auto& rt = kernel::runtime();
    auto* creature = kernel::objects().make<Creature>();
    auto* door = kernel::objects().make<Door>();
    auto* missing = kernel::objects().make<Store>();
    ASSERT_TRUE(creature && door && missing);
    auto& components = kernel::objects().components();
    ASSERT_TRUE(components.clear_visual(creature->handle(), 55));
    ASSERT_TRUE(components.set_visual_body_variant(creature->handle(), 3));
    ASSERT_TRUE(components.set_visual_hold_animation(creature->handle(), Resref{"hold_test"}));
    auto* visual = components.get_or_create_visual(creature->handle());
    visual->base_plt_color_mask = 771;
    visual->base_plt_colors.data[9] = 255;
    visual->models.push_back({.model = Resref{"resolved_mesh"}, .plt_texture = Resref{"resolved_plt"}, .attach_to = Resref{"hand_r"}, .attach_from = Resref{"root"}, .kind = ObjectVisualModelKind::item_model, .slot = 13, .part = 6, .source_part = 7, .model_part = 8, .flags = 1, .plt_color_mask = 252});
    visual->models[0].plt_colors.data[4] = 37;
    visual->lights.push_back({.light_offset = {1.25f, -2.5f, 3.0f}, .light_color = 3});
    ASSERT_TRUE(components.clear_visual(door->handle(), 9));
    const auto count = kernel::objects().object_count();
    auto* script = rt.load_module_from_source("test.visual_snapshots", R"(
import core.array as A;
import core.visual as V;
import core.types as T;
var states: array!(array!(V.VisualStateRow)) = {};
var models: array!(array!(V.VisualModelState)) = {};
var lights: array!(array!(V.VisualLightRow)) = {};
fn capture(first: object, second: object, missing: object): int {
    var objects: array!(object) = {first, second, first, missing};
    states = V.get_visual_states(objects);
    models = V.get_visual_models(objects);
    lights = V.get_visual_lights(objects);
    return check();
}
fn check(): int {
    gc_collect();
    if (A.len(states) != 4 || A.len(models) != 4 || A.len(lights) != 4) { return 0; }
    var first = states[0][0];
    var second = states[1][0];
    var missing = states[3][0];
    if (!first.available || first.appearance != 55 || first.body_variant != 3
        || T.resref_to_string(first.hold_animation) != "hold_test"
        || first.palette_mask != 771 || first.colors[9] != 255) { return 0; }
    if (second.appearance != 9 || A.len(models[1]) != 0 || A.len(lights[1]) != 0) { return 0; }
    if (missing.available || missing.appearance != -1 || A.len(models[3]) != 0 || A.len(lights[3]) != 0) { return 0; }
    for (var i = 0; i <= 2; i += 2) {
        if (A.len(models[i]) != 1 || A.len(lights[i]) != 1) { return 0; }
        var row = models[i][0];
        if (T.resref_to_string(row.model) != "resolved_mesh" || T.resref_to_string(row.plt_texture) != "resolved_plt"
            || T.resref_to_string(row.attach_to) != "hand_r" || T.resref_to_string(row.attach_from) != "root"
            || row.kind != 1 || row.slot != 13 || row.part != 6 || row.source_part != 7 || row.model_part != 8
            || row.flags != 1 || row.palette_mask != 252 || row.colors[4] != 37) { return 0; }
        var light = lights[i][0];
        if (light.color != 3 || light.offset_x != 1.25 || light.offset_y != -2.5 || light.offset_z != 3.0) { return 0; }
    }
    return 1;
}
)");
    ASSERT_NE(script, nullptr);
    ASSERT_EQ(script->errors(), 0);
    auto result = rt.execute_script(script, "capture", {Value::make_object(creature->handle()), Value::make_object(door->handle()), Value::make_object(missing->handle())});
    ASSERT_TRUE(result.ok()) << result.error_message;
    EXPECT_EQ(result.value.data.ival, 1);
    EXPECT_EQ(components.find_visual(creature->handle())->models.size(), 1u);
    EXPECT_EQ(components.find_visual(creature->handle())->base_plt_colors.data[9], 255);
    ASSERT_TRUE(components.clear_visual(creature->handle(), 99));
    result = rt.execute_script(script, "check");
    ASSERT_TRUE(result.ok()) << result.error_message;
    EXPECT_EQ(result.value.data.ival, 1);
    EXPECT_EQ(kernel::objects().object_count(), count);
}

TEST_F(SmallsEngineIntegration, CoreVisualSnapshotsRejectStaleAndOversizedBatchesWithContext)
{
    using namespace nw;
    using namespace nw::smalls;
    auto& rt = kernel::runtime();
    auto* owner = kernel::objects().make<Placeable>();
    ASSERT_NE(owner, nullptr);
    auto* script = rt.load_module_from_source("test.visual_snapshot_limits", R"(
import core.array as A;
import core.visual as V;
fn read(owner: object, count: int, kind: int): int {
    var objects: array!(object) = {};
    for (var i = 0; i < count; i += 1) { A.push(objects, owner); }
    if (kind == 0) { return A.len(V.get_visual_states(objects)); }
    elif (kind == 1) { return A.len(V.get_visual_models(objects)); }
    return A.len(V.get_visual_lights(objects));
}
)");
    ASSERT_NE(script, nullptr);
    ASSERT_EQ(script->errors(), 0);
    auto stale = owner->handle();
    ++stale.version;
    for (int32_t kind = 0; kind < 3; ++kind) {
        for (const int32_t count : {0, 4096}) {
            const auto result = rt.execute_script(script, "read",
                {Value::make_object(owner->handle()), Value::make_int(count), Value::make_int(kind)});
            ASSERT_TRUE(result.ok()) << result.error_message;
            EXPECT_EQ(result.value.data.ival, count);
        }
        auto result = rt.execute_script(script, "read",
            {Value::make_object(owner->handle()), Value::make_int(4097), Value::make_int(kind)});
        EXPECT_FALSE(result.ok());
        EXPECT_NE(result.error_message.find("4096"), result.error_message.npos);
        result = rt.execute_script(script, "read",
            {Value::make_object(stale), Value::make_int(1), Value::make_int(kind)});
        EXPECT_FALSE(result.ok());
        EXPECT_NE(result.error_message.find(std::to_string(stale.to_ull())), result.error_message.npos);
        EXPECT_NE(result.error_message.find("[core/visual]"), result.error_message.npos);
    }
}

TEST_F(SmallsEngineIntegration, CoreVisualSnapshotsBoundRowsAndRetainLargeCopiedArraysThroughGc)
{
    using namespace nw;
    using namespace nw::smalls;
    auto& rt = kernel::runtime();
    auto* owner = kernel::objects().make<Placeable>();
    ASSERT_NE(owner, nullptr);
    auto* visual = kernel::objects().components().get_or_create_visual(owner->handle());
    ASSERT_NE(visual, nullptr);
    visual->models.resize(16384);
    visual->models.back().plt_colors.data[9] = 77;
    visual->lights.resize(16384);
    visual->lights.back().light_color = 19;
    auto* script = rt.load_module_from_source("test.visual_row_limits", R"(
import core.array as A;
import core.visual as V;
fn read(owner: object, kind: int): int {
    var objects: array!(object) = {owner};
    if (kind == 0) {
        var rows = V.get_visual_models(objects);
        gc_collect();
        var last = rows[0][16383];
        return A.len(rows[0]) == 16384 && last.colors[9] == 77 ? 1 : 0;
    }
    var rows = V.get_visual_lights(objects);
    gc_collect();
    return A.len(rows[0]) == 16384 && rows[0][16383].color == 19 ? 1 : 0;
}
)");
    ASSERT_NE(script, nullptr);
    ASSERT_EQ(script->errors(), 0);
    for (int32_t kind = 0; kind < 2; ++kind) {
        auto result = rt.execute_script(script, "read", {Value::make_object(owner->handle()), Value::make_int(kind)});
        ASSERT_TRUE(result.ok()) << result.error_message;
        EXPECT_EQ(result.value.data.ival, 1);
    }
    visual->models.emplace_back();
    visual->lights.emplace_back();
    for (int32_t kind = 0; kind < 2; ++kind) {
        const auto result = rt.execute_script(script, "read", {Value::make_object(owner->handle()), Value::make_int(kind)});
        EXPECT_FALSE(result.ok());
        EXPECT_NE(result.error_message.find("16384"), result.error_message.npos);
        EXPECT_NE(result.error_message.find("16385"), result.error_message.npos);
    }
}

TEST_F(SmallsEngineIntegration, CoreVisualAcceptsObjectSubtypes)
{
    auto& rt = nw::kernel::runtime();

    auto* placeable = nw::kernel::objects().make<nw::Placeable>();
    auto* door = nw::kernel::objects().make<nw::Door>();
    auto* creature = nw::kernel::objects().make<nw::Creature>();
    ASSERT_NE(placeable, nullptr);
    ASSERT_NE(door, nullptr);
    ASSERT_NE(creature, nullptr);

    std::string_view source = R"(
        import core.types as T;
        import core.visual as V;

        fn root_kind(): int {
            return V.visual_model_kind_root;
        }

        fn slot_none(): int {
            return V.visual_model_slot_none;
        }

        fn creature_attachment_kind(): int {
            return V.visual_model_kind_creature_attachment;
        }

        fn wing_attachment_part(): int {
            return V.visual_creature_attachment_wing;
        }

        fn tail_attachment_part(): int {
            return V.visual_creature_attachment_tail;
        }

        fn hidden_in_game_flag(): int {
            return V.visual_model_flag_hidden_in_game;
        }

        fn hidden_in_toolset_flag(): int {
            return V.visual_model_flag_hidden_in_toolset;
        }

        fn material_plt_mask(): int {
            return V.visual_plt_mask_material;
        }

        fn invalid_rows_rejected(placeable: Placeable): int {
            if (!V.clear_visual(placeable, 44)) { return 0; }
            if (V.set_visual_hold_animation(placeable, T.resref(""))) {
                return 0;
            }
            if (V.set_visual_body_variant(placeable, -1)) {
                return 0;
            }
            if (V.add_visual_model(
                placeable,
                T.resref(""),
                T.resref(""),
                T.resref(""),
                V.visual_model_kind_root,
                V.visual_model_slot_none,
                0,
                V.visual_model_flag_none)) {
                return 0;
            }
            if (V.add_visual_model_row(
                placeable,
                T.resref(""),
                T.resref(""),
                T.resref(""),
                T.resref(""),
                V.visual_model_kind_root,
                V.visual_model_slot_none,
                0,
                0,
                0,
                V.visual_model_flag_none)) {
                return 0;
            }
            if (V.add_visual_model_row(
                placeable,
                T.resref("plc_o01"),
                T.resref(""),
                T.resref(""),
                T.resref(""),
                V.visual_model_kind_root,
                -2,
                0,
                0,
                0,
                V.visual_model_flag_none)) {
                return 0;
            }
            if (V.add_visual_part(
                placeable,
                T.resref(""),
                T.resref(""),
                V.visual_model_kind_creature_model_part,
                -1,
                0,
                0,
                0,
                V.visual_model_flag_none)) {
                return 0;
            }
            if (V.add_visual_model(
                placeable,
                T.resref("plc_o01"),
                T.resref(""),
                T.resref(""),
                V.visual_model_kind_root,
                V.visual_model_slot_none,
                0,
                8)) {
                return 0;
            }
            if (V.set_visual_plt_colors(
                placeable,
                V.visual_model_slot_none,
                V.visual_model_kind_root,
                0,
                V.visual_plt_mask_material,
                0, 0, 15, 16, 11, 12, 13, 14, 0, 0)) {
                return 0;
            }
            return 1;
        }

        fn add_mode_rows(creature: Creature): int {
            if (!V.clear_visual(creature, 55)) { return 0; }
            if (!V.add_visual_model(
                creature,
                T.resref("toolset_only"),
                T.resref(""),
                T.resref(""),
                V.visual_model_kind_root,
                V.visual_model_slot_none,
                0,
                V.visual_model_flag_hidden_in_game)) {
                return 0;
            }
            if (!V.add_visual_model(
                creature,
                T.resref("game_only"),
                T.resref(""),
                T.resref(""),
                V.visual_model_kind_root,
                V.visual_model_slot_none,
                0,
                V.visual_model_flag_hidden_in_toolset)) {
                return 0;
            }
            return 1;
        }

        fn main(placeable: Placeable, door: Door, creature: Creature): int {
            if (!V.clear_visual(placeable, 11)) { return 0; }
            if (!V.set_visual_hold_animation(placeable, T.resref("default"))) { return 0; }
            if (!V.add_visual_model(
                placeable,
                T.resref("plc_o01"),
                T.resref(""),
                T.resref(""),
                V.visual_model_kind_root,
                V.visual_model_slot_none,
                0,
                V.visual_model_flag_none)) {
                return 0;
            }
            if (!V.set_visual_plt_colors(
                placeable,
                V.visual_model_slot_none,
                V.visual_model_kind_root,
                0,
                V.visual_plt_mask_material,
                0, 0, 15, 16, 11, 12, 13, 14, 0, 0)) {
                return 0;
            }
            if (V.set_visual_plt_colors(
                placeable,
                V.visual_model_slot_none,
                V.visual_model_kind_root,
                0,
                1024,
                0, 0, 15, 16, 11, 12, 13, 14, 0, 0)) {
                return 0;
            }
            if (V.set_visual_plt_colors(
                placeable,
                V.visual_model_slot_none,
                V.visual_model_kind_root,
                0,
                V.visual_plt_mask_material,
                0, 0, 256, 16, 11, 12, 13, 14, 0, 0)) {
                return 0;
            }
            if (!V.add_visual_light(placeable, 1, 1.0, 2.0, 3.0)) {
                return 0;
            }

            if (!V.clear_visual(door, 22)) { return 0; }
            if (!V.add_visual_model(
                door,
                T.resref("door_ttr_002"),
                T.resref(""),
                T.resref(""),
                V.visual_model_kind_root,
                V.visual_model_slot_none,
                0,
                V.visual_model_flag_none)) {
                return 0;
            }

            if (!V.clear_visual(creature, 33)) { return 0; }
            if (!V.set_visual_body_variant(creature, 1)) { return 0; }
            if (!V.add_visual_model(
                creature,
                T.resref("c_aribeth"),
                T.resref(""),
                T.resref(""),
                V.visual_model_kind_root,
                V.visual_model_slot_none,
                0,
                V.visual_model_flag_none)) {
                return 0;
            }
            return 1;
        }
    )";

    auto* script = rt.load_module_from_source("test.core_visual_object_subtypes", source);
    ASSERT_NE(script, nullptr);
    ASSERT_EQ(script->errors(), 0) << "Script has errors";

    auto root_kind = rt.execute_script(script, "root_kind");
    ASSERT_TRUE(root_kind.ok()) << root_kind.error_message;
    EXPECT_EQ(root_kind.value.data.ival, nw::ObjectVisualModelKind::root);

    auto slot_none = rt.execute_script(script, "slot_none");
    ASSERT_TRUE(slot_none.ok()) << slot_none.error_message;
    EXPECT_EQ(slot_none.value.data.ival, nw::ObjectVisualModelSlot::none);

    auto creature_attachment_kind = rt.execute_script(script, "creature_attachment_kind");
    ASSERT_TRUE(creature_attachment_kind.ok()) << creature_attachment_kind.error_message;
    EXPECT_EQ(creature_attachment_kind.value.data.ival, nw::ObjectVisualModelKind::creature_attachment);

    auto wing_attachment_part = rt.execute_script(script, "wing_attachment_part");
    ASSERT_TRUE(wing_attachment_part.ok()) << wing_attachment_part.error_message;
    EXPECT_EQ(wing_attachment_part.value.data.ival, nw::ObjectVisualCreatureAttachmentPart::wing);

    auto tail_attachment_part = rt.execute_script(script, "tail_attachment_part");
    ASSERT_TRUE(tail_attachment_part.ok()) << tail_attachment_part.error_message;
    EXPECT_EQ(tail_attachment_part.value.data.ival, nw::ObjectVisualCreatureAttachmentPart::tail);

    auto hidden_in_game_flag = rt.execute_script(script, "hidden_in_game_flag");
    ASSERT_TRUE(hidden_in_game_flag.ok()) << hidden_in_game_flag.error_message;
    EXPECT_EQ(hidden_in_game_flag.value.data.ival, nw::ObjectVisualModelFlags::hidden_in_game);

    auto hidden_in_toolset_flag = rt.execute_script(script, "hidden_in_toolset_flag");
    ASSERT_TRUE(hidden_in_toolset_flag.ok()) << hidden_in_toolset_flag.error_message;
    EXPECT_EQ(hidden_in_toolset_flag.value.data.ival, nw::ObjectVisualModelFlags::hidden_in_toolset);

    constexpr uint32_t material_plt_mask = (1u << nw::plt_layer_metal1)
        | (1u << nw::plt_layer_metal2)
        | (1u << nw::plt_layer_cloth1)
        | (1u << nw::plt_layer_cloth2)
        | (1u << nw::plt_layer_leather1)
        | (1u << nw::plt_layer_leather2);
    auto material_mask = rt.execute_script(script, "material_plt_mask");
    ASSERT_TRUE(material_mask.ok()) << material_mask.error_message;
    EXPECT_EQ(material_mask.value.data.ival, material_plt_mask);

    auto make_object_arg = [&](nw::ObjectHandle handle) {
        auto value = nw::smalls::Value::make_object(handle);
        value.type_id = rt.object_subtype_for_tag(handle.type);
        return value;
    };

    nw::Vector<nw::smalls::Value> args;
    args.push_back(make_object_arg(placeable->handle()));
    args.push_back(make_object_arg(door->handle()));
    args.push_back(make_object_arg(creature->handle()));

    auto result = rt.execute_script(script, "main", args);
    ASSERT_TRUE(result.ok()) << result.error_message;
    ASSERT_EQ(result.value.data.ival, 1);

    auto& components = nw::kernel::objects().components();
    const auto* placeable_visual = components.find_visual(placeable->handle());
    ASSERT_NE(placeable_visual, nullptr);
    EXPECT_EQ(placeable_visual->appearance, 11);
    EXPECT_EQ(placeable_visual->hold_animation, nw::Resref{"default"});
    ASSERT_EQ(placeable_visual->models.size(), 1);
    EXPECT_EQ(placeable_visual->models[0].model, nw::Resref{"plc_o01"});
    EXPECT_EQ(placeable_visual->models[0].plt_color_mask, material_plt_mask);
    EXPECT_EQ(placeable_visual->models[0].plt_colors.data[nw::plt_layer_cloth1], 11);
    EXPECT_EQ(placeable_visual->models[0].plt_colors.data[nw::plt_layer_cloth2], 12);
    EXPECT_EQ(placeable_visual->models[0].plt_colors.data[nw::plt_layer_leather1], 13);
    EXPECT_EQ(placeable_visual->models[0].plt_colors.data[nw::plt_layer_leather2], 14);
    EXPECT_EQ(placeable_visual->models[0].plt_colors.data[nw::plt_layer_metal1], 15);
    EXPECT_EQ(placeable_visual->models[0].plt_colors.data[nw::plt_layer_metal2], 16);
    ASSERT_EQ(placeable_visual->lights.size(), 1);
    EXPECT_EQ(placeable_visual->lights[0].light_color, 1);

    const auto* door_visual = components.find_visual(door->handle());
    ASSERT_NE(door_visual, nullptr);
    EXPECT_EQ(door_visual->appearance, 22);
    ASSERT_EQ(door_visual->models.size(), 1);
    EXPECT_EQ(door_visual->models[0].model, nw::Resref{"door_ttr_002"});

    const auto* creature_visual = components.find_visual(creature->handle());
    ASSERT_NE(creature_visual, nullptr);
    EXPECT_EQ(creature_visual->appearance, 33);
    EXPECT_EQ(creature_visual->body_variant, 1);
    ASSERT_EQ(creature_visual->models.size(), 1);
    EXPECT_EQ(creature_visual->models[0].model, nw::Resref{"c_aribeth"});

    nw::Vector<nw::smalls::Value> invalid_args;
    invalid_args.push_back(make_object_arg(placeable->handle()));
    auto invalid_result = rt.execute_script(script, "invalid_rows_rejected", invalid_args);
    ASSERT_TRUE(invalid_result.ok()) << invalid_result.error_message;
    EXPECT_EQ(invalid_result.value.data.ival, 1);

    placeable_visual = components.find_visual(placeable->handle());
    ASSERT_NE(placeable_visual, nullptr);
    EXPECT_EQ(placeable_visual->appearance, 44);
    EXPECT_TRUE(placeable_visual->hold_animation.empty());
    EXPECT_TRUE(placeable_visual->models.empty());

    nw::Vector<nw::smalls::Value> mode_args;
    mode_args.push_back(make_object_arg(creature->handle()));
    auto mode_result = rt.execute_script(script, "add_mode_rows", mode_args);
    ASSERT_TRUE(mode_result.ok()) << mode_result.error_message;
    EXPECT_EQ(mode_result.value.data.ival, 1);

    creature_visual = components.find_visual(creature->handle());
    ASSERT_NE(creature_visual, nullptr);
    ASSERT_EQ(creature_visual->models.size(), 2);
    EXPECT_EQ(creature_visual->models[0].model, nw::Resref{"toolset_only"});
    EXPECT_FALSE(nw::object_visual_model_visible_in_mode(
        creature_visual->models[0],
        nw::ObjectVisualRenderMode::game));
    EXPECT_TRUE(nw::object_visual_model_visible_in_mode(
        creature_visual->models[0],
        nw::ObjectVisualRenderMode::toolset));
    EXPECT_EQ(creature_visual->models[1].model, nw::Resref{"game_only"});
    EXPECT_TRUE(nw::object_visual_model_visible_in_mode(
        creature_visual->models[1],
        nw::ObjectVisualRenderMode::game));
    EXPECT_FALSE(nw::object_visual_model_visible_in_mode(
        creature_visual->models[1],
        nw::ObjectVisualRenderMode::toolset));

    nw::kernel::objects().destroy(placeable->handle());
    nw::kernel::objects().destroy(door->handle());
    nw::kernel::objects().destroy(creature->handle());
}

TEST_F(SmallsEngineIntegration, Nwn1PlaceableAnimationStatesResolveToExplicitHoldNames)
{
    auto& rt = nw::kernel::runtime();
    std::string_view source = R"(
        import core.types as T;
        import nwn1.placeables as P;

        fn matches(state: int, expected: string): bool {
            var result = P.resolve_placeable_animation_state(state);
            return result.valid
                && result.error == ""
                && T.resref_to_string(result.hold_animation) == expected;
        }

        fn main(): int {
            if (!matches(0, "default")) { return 0; }
            if (!matches(1, "open")) { return 0; }
            if (!matches(2, "close")) { return 0; }
            if (!matches(3, "dead")) { return 0; }
            if (!matches(4, "on")) { return 0; }
            if (!matches(5, "off")) { return 0; }
            if (P.resolve_placeable_animation_state(-1).valid) { return 0; }
            if (P.resolve_placeable_animation_state(6).valid) { return 0; }
            return 1;
        }
    )";

    auto* script = rt.load_module_from_source("test.nwn1_placeable_animation_states", source);
    ASSERT_NE(script, nullptr);
    ASSERT_EQ(script->errors(), 0) << "Script has errors";

    auto result = rt.execute_script(script, "main");
    ASSERT_TRUE(result.ok()) << result.error_message;
    EXPECT_EQ(result.value.data.ival, 1);
}

TEST_F(SmallsEngineIntegration, CoreObjectSpatialApisReadAndWriteNativeComponents)
{
    auto& rt = nw::kernel::runtime();

    auto* item = nw::kernel::objects().make<nw::Item>();
    ASSERT_NE(item, nullptr);
    nw::Location location;
    location.position = {1.0f, 2.0f, 3.0f};
    location.orientation = {0.0f, 1.0f, 0.0f};
    ASSERT_TRUE(nw::kernel::objects().components().set_location(item->handle(), location));

    std::string_view source = R"(
        import core.math as Math;
        import core.object as O;

        fn main(target: object): int {
            var p = O.get_position(target);
            if (p.x != 1.0 || p.y != 2.0 || p.z != 3.0) {
                return 0;
            }

            if (!O.set_position(target, Math.make_vec3(4.0, 5.0, 6.0))) {
                return 0;
            }
            var p2 = O.get_position(target);
            if (p2.x != 4.0 || p2.y != 5.0 || p2.z != 6.0) {
                return 0;
            }

            var s = O.get_scale(target);
            if (s.x != 1.0 || s.y != 1.0 || s.z != 1.0) {
                return 0;
            }
            if (!O.set_scale(target, Math.make_vec3(2.0, 3.0, 4.0))) {
                return 0;
            }
            if (O.set_scale(target, Math.make_vec3(0.0, 1.0, 1.0))) {
                return 0;
            }
            var s2 = O.get_scale(target);
            if (s2.x != 2.0 || s2.y != 3.0 || s2.z != 4.0) {
                return 0;
            }

            if (!O.set_velocity(target, Math.make_vec3(7.0, 8.0, 9.0))) {
                return 0;
            }
            var v = O.get_velocity(target);
            if (v.x != 7.0 || v.y != 8.0 || v.z != 9.0) {
                return 0;
            }

            if (!O.set_angular_velocity(target, Math.make_vec3(10.0, 11.0, 12.0))) {
                return 0;
            }
            var av = O.get_angular_velocity(target);
            if (av.x != 10.0 || av.y != 11.0 || av.z != 12.0) {
                return 0;
            }

            return 1;
        }
    )";

    auto* script = rt.load_module_from_source("test.core_object_spatial", source);
    ASSERT_NE(script, nullptr);
    ASSERT_EQ(script->errors(), 0);

    nw::Vector<nw::smalls::Value> args;
    auto item_value = nw::smalls::Value::make_object(item->handle());
    item_value.type_id = rt.object_type();
    args.push_back(item_value);

    auto result = rt.execute_script(script, "main", args);
    ASSERT_TRUE(result.ok());
    EXPECT_EQ(result.value.data.ival, 1);
    location = nw::kernel::objects().components().location(item->handle());
    EXPECT_FLOAT_EQ(location.position.x, 4.0f);
    EXPECT_FLOAT_EQ(location.position.y, 5.0f);
    EXPECT_FLOAT_EQ(location.position.z, 6.0f);

    auto handle = item->handle();
    nw::kernel::objects().destroy(handle);
    EXPECT_EQ(nw::kernel::objects().components().find_spatial(handle), nullptr);
}

TEST_F(SmallsEngineIntegration, Nwn1ItemEquipApisProcessItemProperties)
{
    auto& rt = nw::kernel::runtime();

    auto* creature = nw::kernel::objects().load_file<nw::Creature>("test_data/user/development/drorry.utc");
    ASSERT_NE(creature, nullptr);
    rollnw::tests::TestItemGff item_spec{.base_item = nw::BaseItem::make(36)};
    item_spec.properties.push_back({
        .type = static_cast<uint16_t>(*nw::ItemPropertyType::make(0)),
        .subtype = 0,
        .cost_value = 2,
    });
    auto* item = rollnw::tests::make_item_from_gff(item_spec);
    ASSERT_NE(item, nullptr);
    item->instantiate();

    std::string_view source = R"(
        from nwn1.constants import { Ability, ability_strength, equip_index_arms };
        import core.item as Base;
        import nwn1.creature as NC;
        import nwn1.item as I;

        fn main(target: Creature, item: Item): int {
            if (!I.can_equip_item(target, item, equip_index_arms)) {
                return 0;
            }

            var before = NC.get_ability_score(target, ability_strength);
            if (!I.equip_item(target, item, equip_index_arms)) {
                return 0;
            }

            var equipped = Base.get_equipped_item(target, equip_index_arms);
            if (equipped != item) {
                return 0;
            }

            var after = NC.get_ability_score(target, ability_strength);
            var removed = I.unequip_item(target, equip_index_arms);
            if (removed != item) {
                return 0;
            }

            var final = NC.get_ability_score(target, ability_strength);
            if (after == before + 2 && final == before) {
                return 1;
            }
            return 0;
        }
    )";

    auto* script = rt.load_module_from_source("test.core_creature_equip_item", source);
    ASSERT_NE(script, nullptr);
    ASSERT_EQ(script->errors(), 0);

    nw::Vector<nw::smalls::Value> args;
    auto creature_value = nw::smalls::Value::make_object(creature->handle());
    creature_value.type_id = rt.object_subtype_for_tag(creature->handle().type);
    args.push_back(creature_value);
    auto item_value = nw::smalls::Value::make_object(item->handle());
    item_value.type_id = rt.object_subtype_for_tag(item->handle().type);
    args.push_back(item_value);

    auto result = rt.execute_script(script, "main", args);
    ASSERT_TRUE(result.ok());
    EXPECT_EQ(result.value.data.ival, 1);

    nw::kernel::objects().destroy(item->handle());
    nw::kernel::objects().destroy(creature->handle());
}

TEST_F(SmallsEngineIntegration, EquipmentChangesPublishFinalStateAndRejectStaleOrIneligibleRequests)
{
    auto& rt = nw::kernel::runtime();
    auto& objects = nw::kernel::objects();
    auto* creature = objects.load_file<nw::Creature>("test_data/user/development/drorry.utc");
    ASSERT_NE(creature, nullptr);
    rollnw::tests::TestItemGff old_spec{.base_item = nw::BaseItem::make(36)};
    old_spec.properties.push_back({.type = 0, .subtype = 0, .cost_value = 2});
    auto* old = rollnw::tests::make_item_from_gff(old_spec);
    rollnw::tests::TestItemGff new_spec{.base_item = nw::BaseItem::make(36)};
    new_spec.properties.push_back({.type = 0, .subtype = 0, .cost_value = 4});
    auto* incoming = rollnw::tests::make_item_from_gff(new_spec);
    ASSERT_TRUE(old && incoming);
    ASSERT_TRUE(old->instantiate());
    ASSERT_TRUE(incoming->instantiate());
    ASSERT_TRUE(nwn1::equip_item(creature, old, nw::EquipIndex::arms));
    ASSERT_TRUE(creature->inventory().add_item(incoming));
    const auto source = R"(
        import core.array as Array;
        import core.item as Base;
        import core.object as O;
        import nwn1.item as Items;
        import nwn1.creature as CreatureState;
        from nwn1.constants import { ability_strength, equip_index_arms };

        var expected_old: object = O.invalid;
        var expected_new: object = O.invalid;
        var expected_strength = 0;
        var legacy_count = 0;
        var batch_count = 0;
        var valid = true;
        var allow = true;

        fn observe(creature: Creature, _item: Item, slot: Base.EquipIndex) {
            legacy_count += 1;
            if (Base.get_equipped_item(creature, slot) as object != expected_new
                || !Base.inventory_has_item(creature as object, expected_old as Item)
                || Base.inventory_has_item(creature as object, expected_new as Item)
                || CreatureState.get_ability_score(creature, ability_strength) != expected_strength) {
                valid = false;
            }
        }
        fn committed(creature: Creature, changes: array!(Base.EquipmentChange), authoring: bool) {
            batch_count += 1;
            if (authoring || Array.len(changes) != 1 || changes[0].before != expected_old
                || changes[0].after != expected_new || changes[0].slot != equip_index_arms as int) { valid = false; }
        }
        fn eligible(_creature: Creature, _item: Item, _slot: Base.EquipIndex): bool { return allow; }
        fn main(creature: Creature, old: Item, incoming: Item): bool {
            expected_old = old as object;
            expected_new = incoming as object;
            expected_strength = CreatureState.get_ability_score(creature, ability_strength) + 2;
            Items.add_on_unequip_callback(observe);
            Items.add_on_equip_callback(observe);
            Items.add_on_equipment_changed_callback(committed);
            Items.add_can_equip_callback(eligible);
            var changes: array!(Base.EquipmentChange) = {{slot = equip_index_arms as int, before = old as object, after = incoming as object}};
            allow = false;
            if (Items.change_equipment(creature, changes) || batch_count != 0 || legacy_count != 0) { return false; }
            allow = true;
            if (!Items.change_equipment(creature, changes)) { return false; }
            if (!valid || batch_count != 1 || legacy_count != 2) { return false; }
            // A gameplay action held across the first commit is now stale.
            if (Items.change_equipment(creature, changes) || batch_count != 1 || legacy_count != 2) { return false; }
            var noop: array!(Base.EquipmentChange) = {{slot = equip_index_arms as int, before = incoming as object, after = incoming as object}};
            return Items.change_equipment(creature, noop) && valid && batch_count == 1 && legacy_count == 2;
        }
    )";
    auto* script = rt.load_module_from_source("test.equipment_changes", source);
    ASSERT_NE(script, nullptr);
    ASSERT_EQ(script->errors(), 0);
    const auto revision = creature->equipment.equip_version;
    const auto result = rt.execute_script(script, "main",
        {nwn1::bridge::make_object_arg(creature->handle()), nwn1::bridge::make_object_arg(old->handle()), nwn1::bridge::make_object_arg(incoming->handle())});
    ASSERT_TRUE(result.ok()) << result.error_message;
    EXPECT_TRUE(result.value.data.bval);
    EXPECT_EQ(creature->equipment.equip_version, revision + 1);
    EXPECT_EQ(nw::get_equipped_item(creature, nw::EquipIndex::arms), incoming);
    EXPECT_TRUE(creature->inventory().has_item(old));
}

TEST_F(SmallsEngineIntegration, Nwn1EquipCallbacksUpdateVisualRowsForChangedSlot)
{
    auto& rt = nw::kernel::runtime();
    auto mod = nw::kernel::load_module("test_data/user/modules/DockerDemo.mod");
    ASSERT_TRUE(mod);

    auto* creature = nw::kernel::objects().load_file<nw::Creature>("test_data/user/development/drorry.utc");
    ASSERT_NE(creature, nullptr);
    creature->equipment.equips[static_cast<size_t>(nw::EquipIndex::arms)] = nw::EquipItem{};
    creature->equipment.equips[static_cast<size_t>(nw::EquipIndex::cloak)] = nw::EquipItem{};
    auto& components = nw::kernel::objects().components();
    ASSERT_TRUE(components.clear_visual(creature->handle(), -1));

    rollnw::tests::TestItemGff gloves_spec{
        .base_item = nw::BaseItem::make(36),
        .model_parts = {1, 0, 0},
    };
    auto* gloves = rollnw::tests::make_item_from_gff(gloves_spec);
    ASSERT_NE(gloves, nullptr);
    gloves->instantiate();

    rollnw::tests::TestItemGff cloak_spec{
        .base_item = nw::BaseItem::make(80),
        .model_shape = rollnw::tests::TestItemModelShape::layered,
        .model_parts = {1, 0, 0},
        .model_colors = {11, 12, 13, 14, 15, 16},
    };
    auto* cloak = rollnw::tests::make_item_from_gff(cloak_spec);
    ASSERT_NE(cloak, nullptr);
    cloak->instantiate();

    std::string_view source = R"(
        import core.object as O;
        import nwn1.init as Init;
        import nwn1.item as I;
        from nwn1.constants import { equip_index_arms, equip_index_cloak };

        fn equip_both(target: Creature, gloves: Item, cloak: Item): int {
            Init.init();
            if (!I.equip_item(target, gloves, equip_index_arms)) {
                return 0;
            }
            if (!I.equip_item(target, cloak, equip_index_cloak)) {
                return 0;
            }
            return 1;
        }

        fn unequip_arms(target: Creature): int {
            var removed = I.unequip_item(target, equip_index_arms);
            return removed != O.invalid ? 1 : 0;
        }

        fn unequip_cloak(target: Creature): int {
            var removed = I.unequip_item(target, equip_index_cloak);
            return removed != O.invalid ? 1 : 0;
        }
    )";

    auto* script = rt.load_module_from_source("test.nwn1_equip_visual_rows", source);
    ASSERT_NE(script, nullptr);
    ASSERT_EQ(script->errors(), 0) << "Script has errors";

    auto object_arg = [&](nw::ObjectBase* obj) {
        auto value = nw::smalls::Value::make_object(obj->handle());
        value.type_id = rt.object_subtype_for_tag(obj->handle().type);
        return value;
    };

    nw::Vector<nw::smalls::Value> equip_args;
    equip_args.push_back(object_arg(creature));
    equip_args.push_back(object_arg(gloves));
    equip_args.push_back(object_arg(cloak));
    auto equip_result = rt.execute_script(script, "equip_both", equip_args);
    ASSERT_TRUE(equip_result.ok()) << equip_result.error_message;
    ASSERT_EQ(equip_result.value.data.ival, 1);

    const auto* visual = components.find_visual(creature->handle());
    ASSERT_NE(visual, nullptr);
    ASSERT_EQ(visual->models.size(), 2);

    const auto& glove_row = visual->models[0];
    EXPECT_EQ(glove_row.kind, nw::ObjectVisualModelKind::item_model);
    EXPECT_EQ(glove_row.slot, static_cast<int32_t>(nw::EquipIndex::arms));
    EXPECT_EQ(glove_row.model, nw::Resref{"it_glove_001"});
    EXPECT_EQ(glove_row.part, static_cast<int32_t>(nw::ItemModelParts::model1));

    const auto& cloak_row = visual->models[1];
    EXPECT_EQ(cloak_row.kind, nw::ObjectVisualModelKind::creature_model_part);
    EXPECT_EQ(cloak_row.slot, static_cast<int32_t>(nw::EquipIndex::cloak));
    EXPECT_FALSE(cloak_row.model.empty());
    EXPECT_TRUE(nw::kernel::resman().contains({cloak_row.model, nw::ResourceType::mdl}));
    EXPECT_EQ(cloak_row.plt_texture, nw::Resref{"cloak_004"});
    EXPECT_TRUE(nw::kernel::resman().contains({cloak_row.plt_texture, nw::ResourceType::plt}));
    EXPECT_EQ(cloak_row.source_part, 1);
    EXPECT_EQ(cloak_row.model_part, 4);
    EXPECT_EQ(cloak_row.flags, nw::ObjectVisualModelFlags::requires_wearer);
    constexpr uint32_t material_plt_mask = (1u << nw::plt_layer_metal1)
        | (1u << nw::plt_layer_metal2)
        | (1u << nw::plt_layer_cloth1)
        | (1u << nw::plt_layer_cloth2)
        | (1u << nw::plt_layer_leather1)
        | (1u << nw::plt_layer_leather2);
    EXPECT_EQ(cloak_row.plt_color_mask, material_plt_mask);
    EXPECT_EQ(cloak_row.plt_colors.data[nw::plt_layer_cloth1], 11);
    EXPECT_EQ(cloak_row.plt_colors.data[nw::plt_layer_cloth2], 12);
    EXPECT_EQ(cloak_row.plt_colors.data[nw::plt_layer_leather1], 13);
    EXPECT_EQ(cloak_row.plt_colors.data[nw::plt_layer_leather2], 14);
    EXPECT_EQ(cloak_row.plt_colors.data[nw::plt_layer_metal1], 15);
    EXPECT_EQ(cloak_row.plt_colors.data[nw::plt_layer_metal2], 16);

    nw::Vector<nw::smalls::Value> creature_arg;
    creature_arg.push_back(object_arg(creature));
    auto unequip_arms_result = rt.execute_script(script, "unequip_arms", creature_arg);
    ASSERT_TRUE(unequip_arms_result.ok()) << unequip_arms_result.error_message;
    ASSERT_EQ(unequip_arms_result.value.data.ival, 1);

    visual = components.find_visual(creature->handle());
    ASSERT_NE(visual, nullptr);
    ASSERT_EQ(visual->models.size(), 1);
    EXPECT_EQ(visual->models[0].kind, nw::ObjectVisualModelKind::creature_model_part);
    EXPECT_EQ(visual->models[0].slot, static_cast<int32_t>(nw::EquipIndex::cloak));

    nw::gameplay::EquipmentVisibility visibility{creature->handle(), cloak->handle(), 6, true};
    nw::gameplay::set_equipment_visibility({&visibility, 1});
    ASSERT_TRUE(visibility.applied);
    EXPECT_EQ(nw::get_equipped_item(creature, nw::EquipIndex::cloak), cloak);
    EXPECT_TRUE(visual->models.empty());
    visibility.hidden = false;
    nw::gameplay::set_equipment_visibility({&visibility, 1});
    ASSERT_TRUE(visibility.applied);
    ASSERT_EQ(visual->models.size(), 1u);
    EXPECT_EQ(visual->models[0].plt_texture, nw::Resref{"cloak_004"});

    auto unequip_cloak_result = rt.execute_script(script, "unequip_cloak", creature_arg);
    ASSERT_TRUE(unequip_cloak_result.ok()) << unequip_cloak_result.error_message;
    ASSERT_EQ(unequip_cloak_result.value.data.ival, 1);

    visual = components.find_visual(creature->handle());
    ASSERT_NE(visual, nullptr);
    EXPECT_TRUE(visual->models.empty());

    nw::kernel::objects().destroy(gloves->handle());
    nw::kernel::objects().destroy(cloak->handle());
    nw::kernel::objects().destroy(creature->handle());
}

TEST_F(SmallsEngineIntegration, Nwn1EquipCallbacksRebuildHumanoidBodyRowsForHeadSlot)
{
    auto& rt = nw::kernel::runtime();
    auto mod = nw::kernel::load_module("test_data/user/modules/DockerDemo.mod");
    ASSERT_TRUE(mod);
    ASSERT_TRUE(nw::kernel::resman().contains({nw::Resref{"pmh0_head001"}, nw::ResourceType::mdl}));

    auto* creature = nw::kernel::objects().make<nw::Creature>();
    ASSERT_NE(creature, nullptr);
    ASSERT_TRUE(seed_creature_appearance_propset(creature, nw::Appearance::make(6), 1, 1));
    ASSERT_TRUE(creature->instantiate());

    rollnw::tests::TestItemGff helmet_spec{
        .base_item = nw::BaseItem::make(17),
        .model_parts = {1, 0, 0},
    };
    auto* helmet = rollnw::tests::make_item_from_gff(helmet_spec);
    ASSERT_NE(helmet, nullptr);
    helmet->instantiate();

    auto has_visual_model = [](const nw::ObjectVisualState* visual, nw::Resref model) {
        if (!visual) { return false; }
        for (const auto& row : visual->models) {
            if (row.model == model) {
                return true;
            }
        }
        return false;
    };

    auto has_slot_model = [](const nw::ObjectVisualState* visual, nw::EquipIndex slot, nw::Resref model) {
        if (!visual) { return false; }
        for (const auto& row : visual->models) {
            if (row.slot == static_cast<int32_t>(slot)
                && row.kind == nw::ObjectVisualModelKind::item_model
                && row.model == model) {
                return true;
            }
        }
        return false;
    };

    const auto* visual = nw::kernel::objects().components().find_visual(creature->handle());
    ASSERT_TRUE(has_visual_model(visual, nw::Resref{"pmh0_head001"}));

    std::string_view source = R"(
        import core.object as O;
        import nwn1.init as Init;
        import nwn1.item as I;
        from nwn1.constants import { equip_index_head };

        fn equip_head(target: Creature, helmet: Item): int {
            Init.init();
            return I.equip_item(target, helmet, equip_index_head) ? 1 : 0;
        }

        fn unequip_head(target: Creature): int {
            var removed = I.unequip_item(target, equip_index_head);
            return removed != O.invalid ? 1 : 0;
        }
    )";

    auto* script = rt.load_module_from_source("test.nwn1_head_body_visual_rows", source);
    ASSERT_NE(script, nullptr);
    ASSERT_EQ(script->errors(), 0) << "Script has errors";

    auto object_arg = [&](nw::ObjectBase* obj) {
        auto value = nw::smalls::Value::make_object(obj->handle());
        value.type_id = rt.object_subtype_for_tag(obj->handle().type);
        return value;
    };

    nw::Vector<nw::smalls::Value> equip_args;
    equip_args.push_back(object_arg(creature));
    equip_args.push_back(object_arg(helmet));
    auto equip_result = rt.execute_script(script, "equip_head", equip_args);
    ASSERT_TRUE(equip_result.ok()) << equip_result.error_message;
    ASSERT_EQ(equip_result.value.data.ival, 1);

    visual = nw::kernel::objects().components().find_visual(creature->handle());
    ASSERT_FALSE(has_visual_model(visual, nw::Resref{"pmh0_head001"}));
    ASSERT_TRUE(has_slot_model(visual, nw::EquipIndex::head, nw::Resref{"helm_001"}));
    const auto helmet_row = std::find_if(visual->models.begin(), visual->models.end(), [](const auto& row) {
        return row.slot == static_cast<int32_t>(nw::EquipIndex::head)
            && row.kind == nw::ObjectVisualModelKind::item_model;
    });
    ASSERT_NE(helmet_row, visual->models.end());
    EXPECT_EQ(helmet_row->attach_to, nw::Resref{"head_g"});

    const auto version = creature->equipment.equip_version;
    const auto effect_count = creature->effects().size();
    const auto owner = creature->handle();
    nw::gameplay::EquipmentVisibility visibility{owner, helmet->handle(), 0, true};
    nw::gameplay::set_equipment_visibility({&visibility, 1});
    ASSERT_TRUE(visibility.applied);
    EXPECT_EQ(nw::gameplay::hidden_equipment_slots(owner), 1u);
    EXPECT_EQ(nw::get_equipped_item(creature, nw::EquipIndex::head), helmet);
    EXPECT_EQ(creature->equipment.equip_version, version);
    EXPECT_EQ(creature->effects().size(), effect_count);
    EXPECT_TRUE(has_visual_model(visual, nw::Resref{"pmh0_head001"}));
    EXPECT_FALSE(has_slot_model(visual, nw::EquipIndex::head, nw::Resref{"helm_001"}));

    std::array invalid{
        nw::gameplay::EquipmentVisibility{owner, {}, 0, false},
        nw::gameplay::EquipmentVisibility{owner, helmet->handle(), -1, false},
        nw::gameplay::EquipmentVisibility{owner, helmet->handle(), 32, false},
        nw::gameplay::EquipmentVisibility{owner, helmet->handle(), 7, false}};
    nw::gameplay::set_equipment_visibility(invalid);
    for (const auto& request : invalid) {
        EXPECT_FALSE(request.applied);
    }
    EXPECT_EQ(nw::gameplay::hidden_equipment_slots(owner), 1u);
    ASSERT_TRUE(rt.execute_script(script, "unequip_head", {object_arg(creature)}).ok());
    ASSERT_TRUE(rt.execute_script(script, "equip_head", equip_args).ok());
    EXPECT_EQ(nw::get_equipped_item(creature, nw::EquipIndex::head), helmet);
    EXPECT_TRUE(has_visual_model(visual, nw::Resref{"pmh0_head001"}));
    EXPECT_FALSE(has_slot_model(visual, nw::EquipIndex::head, nw::Resref{"helm_001"}));

    visibility.hidden = false;
    nw::gameplay::set_equipment_visibility({&visibility, 1});
    ASSERT_TRUE(visibility.applied);
    EXPECT_EQ(nw::gameplay::hidden_equipment_slots(owner), 0u);
    EXPECT_FALSE(has_visual_model(visual, nw::Resref{"pmh0_head001"}));
    EXPECT_TRUE(has_slot_model(visual, nw::EquipIndex::head, nw::Resref{"helm_001"}));

    nw::Vector<nw::smalls::Value> creature_arg;
    creature_arg.push_back(object_arg(creature));
    auto unequip_result = rt.execute_script(script, "unequip_head", creature_arg);
    ASSERT_TRUE(unequip_result.ok()) << unequip_result.error_message;
    ASSERT_EQ(unequip_result.value.data.ival, 1);

    visual = nw::kernel::objects().components().find_visual(creature->handle());
    ASSERT_TRUE(has_visual_model(visual, nw::Resref{"pmh0_head001"}));
    ASSERT_FALSE(has_slot_model(visual, nw::EquipIndex::head, nw::Resref{"helm_001"}));

    nw::kernel::objects().destroy(helmet->handle());
    nw::kernel::objects().destroy(creature->handle());
}

TEST_F(SmallsEngineIntegration, Nwn1SetAppearanceDefaultsMissingDynamicBodyParts)
{
    auto& rt = nw::kernel::runtime();
    auto mod = nw::kernel::load_module("test_data/user/modules/DockerDemo.mod");
    ASSERT_TRUE(mod);

    auto* creature = nw::kernel::objects().make<nw::Creature>();
    ASSERT_NE(creature, nullptr);
    ASSERT_TRUE(seed_creature_appearance_propset(creature, nw::Appearance::make(23), 0, 0));
    ASSERT_TRUE(creature->instantiate());

    std::string_view source = R"(
        import nwn1.creature_state as Cre;
        import nwn1.creature as NwnCre;

        fn main(target: Creature, appearance: int): int {
            if (!NwnCre.set_appearance(target, appearance)) { return -1; }
            for (var part = 0; part < Cre.body_part_count; part += 1) {
                var expected = 1;
                if (part == Cre.body_part_belt
                    || part == Cre.body_part_shoulder_left
                    || part == Cre.body_part_shoulder_right
                    || part == Cre.body_part_robe) {
                    expected = 0;
                }
                if (Cre.get_body_part(target, part) != expected) {
                    return -2 - part;
                }
            }
            return 1;
        }
    )";

    auto* script = rt.load_module_from_source("test.nwn1_default_dynamic_body_parts", source);
    ASSERT_NE(script, nullptr);
    ASSERT_EQ(script->errors(), 0) << "Script has errors";

    nw::Vector<nw::smalls::Value> args;
    auto object = nw::smalls::Value::make_object(creature->handle());
    object.type_id = rt.object_subtype_for_tag(creature->handle().type);
    args.push_back(object);
    args.push_back(nw::smalls::Value::make_int(*nw::Appearance::make(6)));
    auto result = rt.execute_script(script, "main", args);
    ASSERT_TRUE(result.ok()) << result.error_message;
    ASSERT_EQ(result.value.data.ival, 1);

    const auto* visual = nw::kernel::objects().components().find_visual(creature->handle());
    ASSERT_NE(visual, nullptr);
    const auto has_model = [visual](nw::Resref model) {
        return std::any_of(visual->models.begin(), visual->models.end(), [model](const auto& row) {
            return row.model == model;
        });
    };
    EXPECT_TRUE(has_model(nw::Resref{"pmh0_head001"}));
    EXPECT_TRUE(has_model(nw::Resref{"pmh0_chest001"}));

    nw::kernel::objects().destroy(creature->handle());
}

TEST_F(SmallsEngineIntegration, Nwn1HumanoidVisualRowsUseCreaturePhenotypeBeforeFallback)
{
    auto mod = nw::kernel::load_module("test_data/user/modules/DockerDemo.mod");
    ASSERT_TRUE(mod);
    ASSERT_TRUE(nw::kernel::resman().contains({nw::Resref{"pmh16_chest001"}, nw::ResourceType::mdl}));

    auto* creature = nw::kernel::objects().make<nw::Creature>();
    ASSERT_NE(creature, nullptr);
    ASSERT_TRUE(seed_creature_appearance_propset(
        creature, nw::Appearance::make(6), 1, 1, 16));
    ASSERT_TRUE(creature->instantiate());

    const auto* visual = nw::kernel::objects().components().find_visual(creature->handle());
    ASSERT_NE(visual, nullptr);
    const auto has_model = [visual](nw::Resref model) {
        return std::any_of(visual->models.begin(), visual->models.end(), [model](const auto& row) {
            return row.model == model;
        });
    };
    EXPECT_TRUE(has_model(nw::Resref{"pmh16_chest001"}));
    EXPECT_FALSE(has_model(nw::Resref{"pmh0_chest001"}));
    EXPECT_TRUE(has_model(nw::Resref{"pmh0_head001"}));

    nw::kernel::objects().destroy(creature->handle());
}

TEST_F(SmallsEngineIntegration, Nwn1HumanoidArmorPreservesMissingSegmentsAndSuppliesBaseMaterialColors)
{
    auto& rt = nw::kernel::runtime();
    auto mod = nw::kernel::load_module("test_data/user/modules/DockerDemo.mod");
    ASSERT_TRUE(mod);
    ASSERT_TRUE(nw::kernel::resman().contains({nw::Resref{"pmh0_legl001"}, nw::ResourceType::mdl}));
    ASSERT_TRUE(nw::kernel::resman().contains({nw::Resref{"pmh0_shol001"}, nw::ResourceType::mdl}));
    ASSERT_TRUE(nw::kernel::resman().contains({nw::Resref{"pmh0_shor001"}, nw::ResourceType::mdl}));

    auto* creature = nw::kernel::objects().make<nw::Creature>();
    ASSERT_NE(creature, nullptr);
    ASSERT_TRUE(seed_creature_appearance_propset(
        creature, nw::Appearance::make(6), 1, 1));
    ASSERT_TRUE(creature->instantiate());

    rollnw::tests::TestItemGff armor_spec{
        .base_item = nw::BaseItem::make(16),
        .model_shape = rollnw::tests::TestItemModelShape::layered,
        .model_colors = {31, 32, 33, 34, 35, 36},
    };
    nw::GffBuilder armor_builder{nw::Item::serial_id};
    rollnw::tests::add_test_item_fields(armor_builder.top, armor_spec);
    armor_builder.top.add_field("ArmorPart_Belt", uint8_t{0})
        .add_field("ArmorPart_LFoot", uint8_t{1})
        .add_field("ArmorPart_RFoot", uint8_t{1})
        .add_field("ArmorPart_LShin", uint8_t{1})
        .add_field("ArmorPart_RShin", uint8_t{1})
        .add_field("ArmorPart_LThigh", uint8_t{1})
        .add_field("ArmorPart_RThigh", uint8_t{1})
        .add_field("ArmorPart_LShoul", uint8_t{1})
        .add_field("ArmorPart_RShoul", uint8_t{1})
        .add_field("ArmorPart_Torso", uint8_t{1});
    armor_builder.build();

    nw::ResourceData armor_data;
    armor_data.bytes = armor_builder.to_byte_array();
    nw::Gff armor_gff{std::move(armor_data)};
    ASSERT_TRUE(armor_gff.valid()) << armor_gff.error();

    auto* armor = nw::kernel::objects().make<nw::Item>();
    ASSERT_NE(armor, nullptr);
    ASSERT_TRUE(nw::deserialize(
        armor, armor_gff.toplevel(), nw::SerializationProfile::blueprint));
    ASSERT_TRUE(armor->instantiate());
    ASSERT_TRUE(nw::equip_item_in_slot(creature, armor, nw::EquipIndex::chest));

    auto creature_value = nw::smalls::Value::make_object(creature->handle());
    creature_value.type_id = rt.object_subtype_for_tag(creature->handle().type);
    auto result = rt.execute_script("nwn1.creature", "update_visual", {creature_value});
    ASSERT_TRUE(result.ok()) << result.error_message;
    ASSERT_TRUE(result.value.data.bval);

    const auto* visual = nw::kernel::objects().components().find_visual(creature->handle());
    ASSERT_NE(visual, nullptr);
    const std::array missing_anchors{
        nw::Resref{"lfoot_g"},
        nw::Resref{"rfoot_g"},
        nw::Resref{"lshin_g"},
        nw::Resref{"rshin_g"},
        nw::Resref{"lthigh_g"},
        nw::Resref{"rthigh_g"},
    };
    for (const auto anchor : missing_anchors) {
        EXPECT_FALSE(std::any_of(visual->models.begin(), visual->models.end(), [anchor](const auto& row) {
            return row.attach_to == anchor;
        })) << anchor;
    }
    for (const auto anchor : {nw::Resref{"lshoulder_g"}, nw::Resref{"rshoulder_g"}}) {
        EXPECT_TRUE(std::any_of(visual->models.begin(), visual->models.end(), [anchor](const auto& row) {
            return row.attach_to == anchor;
        })) << anchor;
    }

    constexpr uint32_t material_plt_mask = (1u << nw::plt_layer_metal1)
        | (1u << nw::plt_layer_metal2)
        | (1u << nw::plt_layer_cloth1)
        | (1u << nw::plt_layer_cloth2)
        | (1u << nw::plt_layer_leather1)
        | (1u << nw::plt_layer_leather2);
    EXPECT_EQ(visual->base_plt_color_mask & material_plt_mask, material_plt_mask);
    EXPECT_EQ(visual->base_plt_colors.data[nw::plt_layer_metal1], 35);
    EXPECT_EQ(visual->base_plt_colors.data[nw::plt_layer_metal2], 36);
    EXPECT_EQ(visual->base_plt_colors.data[nw::plt_layer_cloth1], 31);
    EXPECT_EQ(visual->base_plt_colors.data[nw::plt_layer_cloth2], 32);
    EXPECT_EQ(visual->base_plt_colors.data[nw::plt_layer_leather1], 33);
    EXPECT_EQ(visual->base_plt_colors.data[nw::plt_layer_leather2], 34);

    nw::gameplay::EquipmentVisibility visibility{creature->handle(), armor->handle(), 1, true};
    nw::gameplay::set_equipment_visibility({&visibility, 1});
    ASSERT_TRUE(visibility.applied);
    EXPECT_EQ(nw::get_equipped_item(creature, nw::EquipIndex::chest), armor);
    EXPECT_EQ(visual->base_plt_color_mask & material_plt_mask, 0u);
    visibility.hidden = false;
    nw::gameplay::set_equipment_visibility({&visibility, 1});
    ASSERT_TRUE(visibility.applied);
    EXPECT_EQ(visual->base_plt_color_mask & material_plt_mask, material_plt_mask);
    EXPECT_EQ(visual->base_plt_colors.data[nw::plt_layer_metal1], 35);

    nw::kernel::objects().destroy(armor->handle());
    nw::kernel::objects().destroy(creature->handle());
}

TEST_F(SmallsEngineIntegration, Nwn1HumanoidArmorKeepsSideSpecificThighModels)
{
    auto mod = nw::kernel::load_module("test_data/user/modules/DockerDemo.mod");
    ASSERT_TRUE(mod);
    ASSERT_TRUE(nw::kernel::resman().contains({nw::Resref{"pma0_legl004"}, nw::ResourceType::mdl}));
    ASSERT_TRUE(nw::kernel::resman().contains({nw::Resref{"pma0_legr004"}, nw::ResourceType::mdl}));

    auto* creature = nw::kernel::objects().load_file<nw::Creature>(
        "test_data/user/development/drorry.utc");
    ASSERT_NE(creature, nullptr);

    const auto* visual = nw::kernel::objects().components().find_visual(creature->handle());
    ASSERT_NE(visual, nullptr);
    const auto find_model_at = [visual](nw::Resref anchor) {
        return std::find_if(visual->models.begin(), visual->models.end(), [anchor](const auto& row) {
            return row.attach_to == anchor;
        });
    };

    const auto left_thigh = find_model_at(nw::Resref{"lthigh_g"});
    ASSERT_NE(left_thigh, visual->models.end());
    EXPECT_EQ(left_thigh->model, nw::Resref{"pma0_legl004"});

    const auto right_thigh = find_model_at(nw::Resref{"rthigh_g"});
    ASSERT_NE(right_thigh, visual->models.end());
    EXPECT_EQ(right_thigh->model, nw::Resref{"pma0_legr004"});

    nw::kernel::objects().destroy(creature->handle());
}

TEST_F(SmallsEngineIntegration, Nwn1HumanoidMirrorsBodyVariationsButKeepsArmorPartsIndependent)
{
    auto& rt = nw::kernel::runtime();
    ASSERT_TRUE(nw::kernel::load_module("test_data/user/modules/DockerDemo.mod"));
    auto* creature = nw::kernel::objects().make<nw::Creature>();
    ASSERT_NE(creature, nullptr);
    ASSERT_TRUE(seed_creature_appearance_propset(creature, nw::Appearance::make(6), 1, 1));
    ASSERT_TRUE(creature->instantiate());
    auto* armor = nw::kernel::objects().make<nw::Item>();
    ASSERT_NE(armor, nullptr);
    ASSERT_TRUE(rollnw::tests::deserialize_item_from_gff(armor, {
                                                                    .base_item = nw::BaseItem::make(16),
                                                                    .model_shape = rollnw::tests::TestItemModelShape::layered,
                                                                    .model_colors = {31, 32, 33, 34, 35, 36},
                                                                }));
    ASSERT_TRUE(armor->instantiate());
    ASSERT_TRUE(nw::equip_item_in_slot(creature, armor, nw::EquipIndex::chest));

    auto* script = rt.load_module_from_source("test.independent_armor_parts", R"(
        import nwn1.creature as Cre;
        import nwn1.creature_state as State;
        import nwn1.item as Item;

        fn update(target: Creature, armor: Item, left: int, right: int, reverse: bool): bool {
            var body_parts: array!(int) = {State.body_part_thigh_left, State.body_part_thigh_right};
            var body_values: array!(int) = {reverse ? 255 : 1, reverse ? 1 : 255};
            if (!Cre.set_body_parts(target, body_parts, body_values)) { return false; }
            var parts: array!(int) = {Item.item_model_part_armor_lshoul, Item.item_model_part_armor_rshoul};
            var values: array!(int) = {left, right};
            var colors: array!(int) = {Item.item_color_cloth1, Item.item_color_cloth1};
            var color_values: array!(int) = {41, 42};
            return Item.set_visual_model_parts(armor, parts, values)
                && Item.set_visual_colors(armor, parts, colors, color_values)
                && Cre.update_visual(target);
        }
    )");
    ASSERT_NE(script, nullptr);
    ASSERT_EQ(script->errors(), 0);
    for (const auto values : {std::array{1, 0}, std::array{0, 1}, std::array{1, 1}, std::array{0, 0}}) {
        SCOPED_TRACE(::testing::Message() << "shoulders " << values[0] << ", " << values[1]);
        const auto result = rt.execute_script(script, "update", {
                                                                    nwn1::bridge::make_object_arg(creature->handle()),
                                                                    nwn1::bridge::make_object_arg(armor->handle()),
                                                                    nw::smalls::Value::make_int(values[0]),
                                                                    nw::smalls::Value::make_int(values[1]),
                                                                    nw::smalls::Value::make_bool(values[0] == 0),
                                                                });
        ASSERT_TRUE(result.ok()) << result.error_message;
        ASSERT_TRUE(result.value.data.bval);
        const auto* visual = nw::kernel::objects().components().find_visual(creature->handle());
        ASSERT_NE(visual, nullptr);
        const std::array shoulder_anchors{nw::Resref{"lshoulder_g"}, nw::Resref{"rshoulder_g"}};
        const std::array shoulder_models{nw::Resref{"pmh0_shol001"}, nw::Resref{"pmh0_shor001"}};
        const std::array shoulder_parts{6, 16};
        for (size_t side = 0; side < values.size(); ++side) {
            const auto row = std::ranges::find(visual->models, shoulder_anchors[side], &nw::ObjectVisualModel::attach_to);
            if (values[side] == 0) {
                EXPECT_EQ(row, visual->models.end());
            } else {
                ASSERT_NE(row, visual->models.end());
                EXPECT_EQ(row->model, shoulder_models[side]);
                EXPECT_EQ(row->part, shoulder_parts[side]);
                EXPECT_EQ(row->plt_colors.data[nw::plt_layer_cloth1], 41 + side);
            }
        }
        const std::array thigh_anchors{nw::Resref{"lthigh_g"}, nw::Resref{"rthigh_g"}};
        const std::array thigh_models{nw::Resref{"pmh0_legl001"}, nw::Resref{"pmh0_legr001"}};
        for (size_t side = 0; side < thigh_anchors.size(); ++side) {
            const auto row = std::ranges::find(visual->models, thigh_anchors[side], &nw::ObjectVisualModel::attach_to);
            ASSERT_NE(row, visual->models.end());
            EXPECT_EQ(row->model, thigh_models[side]);
        }
    }
    nw::kernel::objects().destroy(armor->handle());
    nw::kernel::objects().destroy(creature->handle());
}

TEST_F(SmallsEngineIntegration, Nwn1BodyPartCatalogFallsBackWithinTheSameSide)
{
    // Only resource names are input to catalog construction; mesh bytes are not read.
    const fs::path path{"tmp/side-specific-body-catalog"};
    fs::create_directories(path);
    for (const auto name : {"pmh16_legl004.mdl", "pmh0_legl004.mdl", "pmh0_legr004.mdl", "pmh0_legl005.mdl"}) {
        std::ofstream file{path / name};
        ASSERT_TRUE(file.good());
    }
    nw::StaticDirectory directory{path};
    nw::ResourceManager resources{nw::kernel::global_allocator()};
    ASSERT_TRUE(resources.add_custom_container(&directory, false));
    resources.build_registry();
    nw::AppearanceArray appearances;
    appearances.entries.push_back({.label = "Human", .model = nw::Resref{"h"}, .model_type = nw::AppearanceModelType::parts});
    const std::array fallbacks{0};
    nw::CreatureBodyPartCatalog catalog;
    nw::String diagnostic;
    ASSERT_TRUE(nwn1::build_body_part_catalog(appearances, fallbacks, resources, catalog, diagnostic)) << diagnostic;
    const auto assembly = nwn1::body_part_assembly_id(0, 0, 16, 0);
    ASSERT_GE(assembly, 0);
    const auto* left = catalog.option(assembly, 16, 4);
    const auto* right = catalog.option(assembly, 17, 4);
    ASSERT_NE(left, nullptr);
    ASSERT_NE(right, nullptr);
    EXPECT_EQ(left->model, nw::Resref{"pmh16_legl004"});
    EXPECT_EQ(right->model, nw::Resref{"pmh0_legr004"});
    ASSERT_NE(catalog.option(assembly, 16, 5), nullptr);
    EXPECT_EQ(catalog.option(assembly, 17, 5), nullptr);
}

TEST_F(SmallsEngineIntegration, Nwn1SetBodyPartsOwnsBatchValidationAndVisualUpdate)
{
    auto& rt = nw::kernel::runtime();
    auto mod = nw::kernel::load_module("test_data/user/modules/DockerDemo.mod");
    ASSERT_TRUE(mod);

    auto* creature = nw::kernel::objects().load_file<nw::Creature>(
        "test_data/user/development/pl_agent_001.utc");
    ASSERT_NE(creature, nullptr);
    const auto* initial_visual = nw::kernel::objects().components().find_visual(
        creature->handle());
    ASSERT_NE(initial_visual, nullptr);
    EXPECT_TRUE(std::any_of(initial_visual->models.begin(), initial_visual->models.end(), [](const auto& row) {
        return row.model == nw::Resref{"pmh0_robe020"};
    }));

    std::string_view source = R"(
        import core.array as arr;
        import nwn1.creature_state as Cre;
        import nwn1.creature as NwnCre;

        fn edit_dynamic(target: Creature): int {
            var parts: array!(int) = {Cre.body_part_head, Cre.body_part_torso, Cre.body_part_robe};
            var values: array!(int) = {1, 2, 255};
            if (!NwnCre.set_body_parts(target, parts, values)) { return -1; }

            var current = NwnCre.get_editable_body_parts(target);
            if (arr.len(current) != Cre.body_part_count
                || current[Cre.body_part_head] != 1
                || current[Cre.body_part_torso] != 2
                || current[Cre.body_part_robe] != 255) {
                return -2;
            }

            var invalid_parts: array!(int) = {Cre.body_part_head};
            var invalid_values: array!(int) = {256};
            if (NwnCre.set_body_parts(target, invalid_parts, invalid_values)) { return -3; }
            if (Cre.get_body_part(target, Cre.body_part_head) != 1) { return -4; }
            return 1;
        }

        fn reject_static(target: Creature, appearance: int): int {
            if (!NwnCre.set_appearance(target, appearance)) { return -1; }
            if (arr.len(NwnCre.get_editable_body_parts(target)) != 0) { return -2; }
            if (NwnCre.set_body_part(target, Cre.body_part_head, 1)) { return -3; }
            if (arr.len(NwnCre.get_body_part_options(target, Cre.body_part_head)) != 0) { return -4; }
            return 1;
        }
    )";

    auto* script = rt.load_module_from_source("test.nwn1_body_part_edits", source);
    ASSERT_NE(script, nullptr);
    ASSERT_EQ(script->errors(), 0) << "Script has errors";

    auto object = nw::smalls::Value::make_object(creature->handle());
    object.type_id = rt.object_subtype_for_tag(creature->handle().type);
    auto result = rt.execute_script(script, "edit_dynamic", {object});
    ASSERT_TRUE(result.ok()) << result.error_message;
    ASSERT_EQ(result.value.data.ival, 1);

    const auto* visual = nw::kernel::objects().components().find_visual(
        creature->handle());
    ASSERT_NE(visual, nullptr);
    EXPECT_TRUE(std::any_of(visual->models.begin(), visual->models.end(), [](const auto& row) {
        return row.model == nw::Resref{"pmh0_head001"};
    }));
    EXPECT_FALSE(std::any_of(visual->models.begin(), visual->models.end(), [](const auto& row) {
        return row.model == nw::Resref{"pmh0_robe020"};
    }));

    result = rt.execute_script(script,
        "reject_static",
        {object, nw::smalls::Value::make_int(*nw::Appearance::make(23))});
    ASSERT_TRUE(result.ok()) << result.error_message;
    EXPECT_EQ(result.value.data.ival, 1);

    nw::kernel::objects().destroy(creature->handle());
}

TEST_F(SmallsEngineIntegration, Nwn1SetCreatureColorsOwnsBatchValidationAndVisualUpdate)
{
    auto& rt = nw::kernel::runtime();
    auto mod = nw::kernel::load_module("test_data/user/modules/DockerDemo.mod");
    ASSERT_TRUE(mod);

    auto* creature = nw::kernel::objects().load_file<nw::Creature>(
        "test_data/user/development/pl_agent_001.utc");
    ASSERT_NE(creature, nullptr);

    std::string_view source = R"(
        import core.array as arr;
        import nwn1.creature_state as Cre;
        import nwn1.creature as NwnCre;

        fn edit_dynamic(target: Creature): int {
            var rows = NwnCre.get_color_editor_rows(target);
            if (arr.len(rows) != Cre.color_count
                || rows[Cre.color_hair].label != "Hair"
                || rows[Cre.color_hair].palette != NwnCre.creature_color_palette_hair
                || rows[Cre.color_skin].palette != NwnCre.creature_color_palette_skin) {
                return -1;
            }

            var colors: array!(int) = {
                Cre.color_hair,
                Cre.color_skin,
                Cre.color_tattoo1,
                Cre.color_tattoo2,
            };
            var values: array!(int) = {62, 29, 52, 91};
            if (!NwnCre.set_colors(target, colors, values)) { return -2; }

            var current = NwnCre.get_editable_colors(target);
            if (arr.len(current) != Cre.color_count
                || current[Cre.color_hair] != 62
                || current[Cre.color_skin] != 29
                || current[Cre.color_tattoo1] != 52
                || current[Cre.color_tattoo2] != 91) {
                return -3;
            }

            var invalid_colors: array!(int) = {Cre.color_hair};
            var invalid_values: array!(int) = {NwnCre.creature_color_value_count};
            if (NwnCre.set_colors(target, invalid_colors, invalid_values)) { return -4; }
            if (Cre.get_color(target, Cre.color_hair) != 62) { return -5; }
            return 1;
        }
    )";

    auto* script = rt.load_module_from_source("test.nwn1_creature_color_edits", source);
    ASSERT_NE(script, nullptr);
    ASSERT_EQ(script->errors(), 0) << "Script has errors";

    auto object = nw::smalls::Value::make_object(creature->handle());
    object.type_id = rt.object_subtype_for_tag(creature->handle().type);
    const auto result = rt.execute_script(script, "edit_dynamic", {object});
    ASSERT_TRUE(result.ok()) << result.error_message;
    ASSERT_EQ(result.value.data.ival, 1);

    const auto* visual = nw::kernel::objects().components().find_visual(
        creature->handle());
    ASSERT_NE(visual, nullptr);
    EXPECT_EQ(visual->base_plt_colors.data[nw::plt_layer_hair], 62);
    EXPECT_EQ(visual->base_plt_colors.data[nw::plt_layer_skin], 29);
    EXPECT_EQ(visual->base_plt_colors.data[nw::plt_layer_tattoo1], 52);
    EXPECT_EQ(visual->base_plt_colors.data[nw::plt_layer_tattoo2], 91);

    nw::kernel::objects().destroy(creature->handle());
}

TEST_F(SmallsEngineIntegration, Nwn1AppearancePreviewHidesAndRestoresEquipmentRows)
{
    auto& rt = nw::kernel::runtime();
    auto mod = nw::kernel::load_module("test_data/user/modules/DockerDemo.mod");
    ASSERT_TRUE(mod);

    auto* creature = nw::kernel::objects().load_file<nw::Creature>(
        "test_data/user/development/pl_agent_001.utc");
    ASSERT_NE(creature, nullptr);
    auto* equipped_chest = nw::get_equipped_item(creature, nw::EquipIndex::chest);
    ASSERT_NE(equipped_chest, nullptr);

    auto object = nw::smalls::Value::make_object(creature->handle());
    object.type_id = rt.object_subtype_for_tag(creature->handle().type);
    const auto update_preview = [&](bool equipment_visible) {
        return rt.execute_script("nwn1.creature", "update_appearance_preview",
            {object, nw::smalls::Value::make_bool(equipment_visible)});
    };
    const auto has_model = [creature](nw::Resref model) {
        const auto* visual = nw::kernel::objects().components().find_visual(creature->handle());
        return visual && std::any_of(visual->models.begin(), visual->models.end(), [model](const auto& row) {
            return row.model == model;
        });
    };
    const auto has_equipment_row = [creature]() {
        const auto* visual = nw::kernel::objects().components().find_visual(creature->handle());
        return visual && std::any_of(visual->models.begin(), visual->models.end(), [](const auto& row) {
            return row.slot != nw::ObjectVisualModelSlot::none;
        });
    };

    EXPECT_TRUE(has_equipment_row());
    EXPECT_TRUE(has_model(nw::Resref{"pmh0_robe020"}));

    auto result = update_preview(false);
    ASSERT_TRUE(result.ok()) << result.error_message;
    ASSERT_TRUE(result.value.data.bval);
    EXPECT_FALSE(has_equipment_row());
    EXPECT_FALSE(has_model(nw::Resref{"pmh0_robe020"}));
    EXPECT_TRUE(has_model(nw::Resref{"pmh0_chest001"}));
    EXPECT_TRUE(has_model(nw::Resref{"pmh0_handl001"}));
    EXPECT_TRUE(has_model(nw::Resref{"pmh0_handr001"}));
    EXPECT_TRUE(has_model(nw::Resref{"pmh0_legl001"}));
    EXPECT_TRUE(has_model(nw::Resref{"pmh0_legr001"}));
    EXPECT_EQ(nw::get_equipped_item(creature, nw::EquipIndex::chest), equipped_chest);

    result = update_preview(true);
    ASSERT_TRUE(result.ok()) << result.error_message;
    ASSERT_TRUE(result.value.data.bval);
    EXPECT_TRUE(has_equipment_row());
    EXPECT_TRUE(has_model(nw::Resref{"pmh0_robe020"}));
    EXPECT_EQ(nw::get_equipped_item(creature, nw::EquipIndex::chest), equipped_chest);

    nw::kernel::objects().destroy(creature->handle());
}

TEST_F(SmallsEngineIntegration, Nwn1ItemResolveVisualReturnsAttachmentValues)
{
    auto& rt = nw::kernel::runtime();
    auto mod = nw::kernel::load_module("test_data/user/modules/DockerDemo.mod");
    ASSERT_TRUE(mod);

    rollnw::tests::TestItemGff item_spec{
        .base_item = nw::BaseItem::make(0),
        .model_shape = rollnw::tests::TestItemModelShape::composite,
        .model_parts = {1, 2, 3},
    };
    auto* item = rollnw::tests::make_item_from_gff(item_spec);
    ASSERT_NE(item, nullptr);
    item->instantiate();

    std::string_view source = R"(
        import core.visual as V;
        import nwn1.item as I;
        import core.types as T;
        from core.item import { EquipIndex };
        from nwn1.constants import { equip_index_righthand };

        fn main(item: Item): int {
            var visual = I.resolve_visual(item);
            if (!visual.baseitem_valid || visual.requires_wearer_context) {
                return 0;
            }
            if (visual.attachment_count != 3) {
                return 0;
            }
            if (T.resref_to_string(visual.default_model) != "it_bag") {
                return 0;
            }
            var attachment0 = I.resolve_visual_row(item, 0);
            if (attachment0.kind != V.visual_model_kind_item_model || attachment0.part != 0) {
                return 0;
            }
            if (T.resref_to_string(attachment0.model) != "wswss_b_001") {
                return 0;
            }

            var attachment = I.resolve_visual_row(item, 1);
            if (attachment.kind != V.visual_model_kind_item_model || attachment.part != 1) {
                return 0;
            }
            if (attachment.slot != -1 || T.resref_to_string(attachment.attach_to) != "") {
                return 0;
            }
            if (T.resref_to_string(attachment.model) != "wswss_m_002") {
                return 0;
            }

            var attachment2 = I.resolve_visual_row(item, 2);
            if (attachment2.kind != V.visual_model_kind_item_model || attachment2.part != 2) {
                return 0;
            }
            if (T.resref_to_string(attachment2.model) != "wswss_t_003") {
                return 0;
            }

            var slotted = I.resolve_visual_row_for_slot(item, 1, equip_index_righthand, T.resref("rhand"));
            if (slotted.slot != equip_index_righthand || T.resref_to_string(slotted.attach_to) != "rhand") {
                return 0;
            }

            var invalid_slot = I.resolve_visual_row_for_slot(item, 1, EquipIndex(999), T.resref("rhand"));
            if (invalid_slot.slot != -1 || T.resref_to_string(invalid_slot.attach_to) != "") {
                return 0;
            }

            var icon = I.resolve_icon(item, 1, false);
            if (!icon.baseitem_valid || !icon.allow_default || icon.invalid_part || icon.is_plt) {
                return 0;
            }
            if (icon.part != 1) {
                return 0;
            }
            if (T.resref_to_string(icon.resref) != "iwswss_m_002") {
                return 0;
            }
            if (T.resref_to_string(icon.default_icon) != "iwswss") {
                return 0;
            }
            return 1;
        }
    )";

    auto* script = rt.load_module_from_source("test.nwn1_item_resolve_visual", source);
    ASSERT_NE(script, nullptr);
    ASSERT_EQ(script->errors(), 0);

    nw::Vector<nw::smalls::Value> args;
    auto item_value = nw::smalls::Value::make_object(item->handle());
    item_value.type_id = rt.object_subtype_for_tag(item->handle().type);
    args.push_back(item_value);

    auto result = rt.execute_script(script, "main", args);
    ASSERT_TRUE(result.ok());
    EXPECT_EQ(result.value.data.ival, 1);

    nw::kernel::objects().destroy(item->handle());
}

TEST_F(SmallsEngineIntegration, Nwn1StandaloneItemVisualWritesVisualRows)
{
    auto& rt = nw::kernel::runtime();
    auto mod = nw::kernel::load_module("test_data/user/modules/DockerDemo.mod");
    ASSERT_TRUE(mod);

    rollnw::tests::TestItemGff item_spec{
        .base_item = nw::BaseItem::make(36),
        .model_shape = rollnw::tests::TestItemModelShape::layered,
        .model_parts = {1, 0, 0},
        .model_colors = {11, 12, 13, 14, 15, 16},
    };
    auto* item = rollnw::tests::make_item_from_gff(item_spec);
    ASSERT_NE(item, nullptr);
    ASSERT_TRUE(item->instantiate());

    auto item_value = nw::smalls::Value::make_object(item->handle());
    item_value.type_id = rt.object_subtype_for_tag(item->handle().type);

    // Native object materialization invokes SmallS once; SmallS resolves and
    // publishes the complete renderer-facing visual batch before instantiate
    // returns.
    const auto* visual = nw::kernel::objects().components().find_visual(item->handle());
    ASSERT_NE(visual, nullptr);
    ASSERT_EQ(visual->models.size(), 1);

    const auto& row = visual->models[0];
    EXPECT_EQ(row.kind, nw::ObjectVisualModelKind::item_model);
    EXPECT_EQ(row.slot, static_cast<int32_t>(nw::EquipIndex::invalid));
    // Stock gloves have layer icons but no corresponding meshes. Both
    // variants use the base item's ground bag and retain the authored colors.
    EXPECT_EQ(row.model, nw::Resref{"it_bag"});
    EXPECT_EQ(row.part, static_cast<int32_t>(nw::ItemModelParts::model1));
    EXPECT_EQ(row.source_part, 0);
    EXPECT_EQ(row.model_part, 0);
    EXPECT_EQ(row.flags, 0u);

    constexpr uint32_t material_plt_mask = (1u << nw::plt_layer_metal1)
        | (1u << nw::plt_layer_metal2)
        | (1u << nw::plt_layer_cloth1)
        | (1u << nw::plt_layer_cloth2)
        | (1u << nw::plt_layer_leather1)
        | (1u << nw::plt_layer_leather2);
    EXPECT_EQ(row.plt_color_mask, material_plt_mask);
    EXPECT_EQ(row.plt_colors.data[nw::plt_layer_cloth1], 11);
    EXPECT_EQ(row.plt_colors.data[nw::plt_layer_cloth2], 12);
    EXPECT_EQ(row.plt_colors.data[nw::plt_layer_leather1], 13);
    EXPECT_EQ(row.plt_colors.data[nw::plt_layer_leather2], 14);
    EXPECT_EQ(row.plt_colors.data[nw::plt_layer_metal1], 15);
    EXPECT_EQ(row.plt_colors.data[nw::plt_layer_metal2], 16);

    const auto* icons = nw::kernel::objects().components().find_item_icons(item->handle());
    ASSERT_NE(icons, nullptr);
    const auto default_icon = icons->variant(0);
    const auto alternate_icon = icons->variant(1);
    ASSERT_EQ(default_icon.size(), 1);
    ASSERT_EQ(alternate_icon.size(), 1);
    EXPECT_EQ(default_icon[0].resource, nw::Resref{"iit_glove_001"});
    EXPECT_EQ(default_icon[0].resource, alternate_icon[0].resource);
    EXPECT_EQ(default_icon[0].flags, nw::ObjectItemIconFlags::allow_default);

    nw::Vector<nw::smalls::Value> mutation_args;
    mutation_args.push_back(item_value);
    mutation_args.push_back(nw::smalls::Value::make_int(0));
    mutation_args.push_back(nw::smalls::Value::make_int(2));
    auto mutation = rt.execute_script("nwn1.item", "set_visual_model_part", mutation_args);
    ASSERT_TRUE(mutation.ok()) << mutation.error_message;
    ASSERT_TRUE(mutation.value.data.bval);

    icons = nw::kernel::objects().components().find_item_icons(item->handle());
    ASSERT_NE(icons, nullptr);
    ASSERT_EQ(icons->variant(0).size(), 1);
    EXPECT_EQ(icons->variant(0)[0].resource, nw::Resref{"iit_glove_002"});
    visual = nw::kernel::objects().components().find_visual(item->handle());
    ASSERT_NE(visual, nullptr);
    ASSERT_EQ(visual->models.size(), 1);
    EXPECT_EQ(visual->models[0].model, nw::Resref{"it_bag"});

    nw::kernel::objects().destroy(item->handle());
}

TEST_F(SmallsEngineIntegration, CoreItemIconProtocolCarriesMaterialColors)
{
    auto& rt = nw::kernel::runtime();
    auto* item = nw::kernel::objects().make<nw::Item>();
    ASSERT_NE(item, nullptr);

    constexpr std::string_view source = R"(
        import core.types as T;
        import core.visual as V;

        fn main(item: Item): bool {
            if (!V.clear_item_icons(item)) { return false; }
            return V.add_item_icon_layer(
                item, 0, T.resref("direct_icon"), T.resref("fallback"), 0,
                V.item_icon_flag_plt, 15, 16, 11, 12, 13, 14);
        }
    )";
    auto* script = rt.load_module_from_source("test.item_icon_protocol", source);
    ASSERT_NE(script, nullptr);
    ASSERT_EQ(script->errors(), 0);

    nw::Vector<nw::smalls::Value> args;
    auto item_value = nw::smalls::Value::make_object(item->handle());
    item_value.type_id = rt.object_subtype_for_tag(item->handle().type);
    args.push_back(item_value);
    auto result = rt.execute_script(script, "main", args);
    ASSERT_TRUE(result.ok()) << result.error_message;
    ASSERT_TRUE(result.value.data.bval);

    const auto* icons = nw::kernel::objects().components().find_item_icons(item->handle());
    ASSERT_NE(icons, nullptr);
    const auto rows = icons->variant(0);
    ASSERT_EQ(rows.size(), 1);
    EXPECT_EQ(rows[0].flags, nw::ObjectItemIconFlags::plt);
    EXPECT_EQ(rows[0].plt_colors.data[nw::plt_layer_cloth1], 11);
    EXPECT_EQ(rows[0].plt_colors.data[nw::plt_layer_cloth2], 12);
    EXPECT_EQ(rows[0].plt_colors.data[nw::plt_layer_leather1], 13);
    EXPECT_EQ(rows[0].plt_colors.data[nw::plt_layer_leather2], 14);
    EXPECT_EQ(rows[0].plt_colors.data[nw::plt_layer_metal1], 15);
    EXPECT_EQ(rows[0].plt_colors.data[nw::plt_layer_metal2], 16);

    nw::kernel::objects().destroy(item->handle());
}

TEST_F(SmallsEngineIntegration, Nwn1ItemGeneratorCanTranslateItemProperty)
{
    auto& rt = nw::kernel::runtime();

    auto* creature = nw::kernel::objects().make<nw::Creature>();
    ASSERT_NE(creature, nullptr);
    rollnw::tests::TestItemGff item_spec{.base_item = nw::BaseItem::make(36)};
    item_spec.properties.push_back({
        .type = 65000,
        .subtype = 0,
        .cost_value = 2,
    });
    auto* item = rollnw::tests::make_item_from_gff(item_spec);
    ASSERT_NE(item, nullptr);
    item->instantiate();

    std::string_view source = R"(
        from core.item import { EquipIndex, ItemPropertyType };
        from core.types import { Ability };
        from nwn1.constants import { ability_strength, equip_index_arms };
        import core.item as Base;
        import nwn1.creature as NC;
        import nwn1.item as I;

        fn itemprop_to_row(ip: Base.ItemProperty, _equip: EquipIndex): Base.ItemEffectRow {
            return I.ability_modifier(Ability(ip.subtype), ip.cost_value);
        }

        fn main(target: Creature, item: Item): int {
            var probe = itemprop_to_row({ 65000, 0, 0, 2, 0, 0 }, EquipIndex(0));
            const test_prop_type = ItemPropertyType(65000);
            if (probe.op != Base.item_effect_op_ability_modifier
                || probe.subject != ability_strength as int
                || probe.value0 != 2) {
                return 0;
            }

            Base.set_generator_for_type(test_prop_type, itemprop_to_row);

            var before = NC.get_ability_score(target, ability_strength);
            if (!I.can_equip_item(target, item, equip_index_arms)) {
                Base.clear_generator_for_type(test_prop_type);
                return 0;
            }

            if (!I.equip_item(target, item, equip_index_arms)) {
                Base.clear_generator_for_type(test_prop_type);
                return 0;
            }

            var equipped = Base.get_equipped_item(target, equip_index_arms);
            if (equipped != item) {
                Base.clear_generator_for_type(test_prop_type);
                return 0;
            }

            var after = NC.get_ability_score(target, ability_strength);
            var removed = I.unequip_item(target, equip_index_arms);
            if (removed != item) {
                Base.clear_generator_for_type(test_prop_type);
                return 0;
            }

            var final = NC.get_ability_score(target, ability_strength);
            Base.clear_generator_for_type(test_prop_type);
            return (after == before + 2 && final == before) ? 1 : 0;
        }
    )";

    auto* script = rt.load_module_from_source("test.core_item_generator", source);
    ASSERT_NE(script, nullptr);
    ASSERT_EQ(script->errors(), 0);

    nw::Vector<nw::smalls::Value> args;
    auto creature_value = nw::smalls::Value::make_object(creature->handle());
    creature_value.type_id = rt.object_subtype_for_tag(creature->handle().type);
    args.push_back(creature_value);
    auto item_value = nw::smalls::Value::make_object(item->handle());
    item_value.type_id = rt.object_subtype_for_tag(item->handle().type);
    args.push_back(item_value);

    auto result = rt.execute_script(script, "main", args);
    ASSERT_TRUE(result.ok());
    EXPECT_EQ(result.value.data.ival, 1);

    nw::kernel::objects().destroy(item->handle());
    nw::kernel::objects().destroy(creature->handle());
}

TEST_F(SmallsEngineIntegration, Nwn1ItemEffectRowsUseTypedConstructors)
{
    auto& rt = nw::kernel::runtime();

    std::string_view source = R"(
        from nwn1.constants import { ability_strength };
        import core.item as Base;
        import nwn1.item as I;

        fn main(): int {
            var row = I.ability_modifier(ability_strength, 2);
            if (row.op != Base.item_effect_op_ability_modifier) { return 0; }
            if (row.timing != Base.item_effect_timing_equipped) { return 0; }
            if (row.subject != ability_strength as int) { return 0; }
            if (row.value0 != 2 || row.value1 != 0 || row.value2 != 0) { return 0; }
            if (row.condition != Base.item_effect_condition_none) { return 0; }
            if (row.flags != Base.item_effect_flag_none) { return 0; }

            var explicit: Base.ItemEffectRow = {
                op = 99,
                timing = 7,
                subject = 6,
                value0 = 5,
                value1 = 4,
                value2 = 3,
                condition = 2,
                flags = 1,
            };
            if (explicit.op != 99 || explicit.timing != 7 || explicit.subject != 6) { return 0; }
            if (explicit.value0 != 5 || explicit.value1 != 4 || explicit.value2 != 3) { return 0; }
            if (explicit.condition != 2 || explicit.flags != 1) { return 0; }

            return 1;
        }
    )";

    auto* script = rt.load_module_from_source("test.core_item_effect_rows", source);
    ASSERT_NE(script, nullptr);
    ASSERT_EQ(script->errors(), 0);

    auto result = rt.execute_script(script, "main", {});
    ASSERT_TRUE(result.ok()) << result.error_message;
    EXPECT_EQ(result.value.data.ival, 1);
}

TEST_F(SmallsEngineIntegration, Nwn1ItemEffectRowsTranslateDefaultOps)
{
    auto& rt = nw::kernel::runtime();

    std::string_view source = R"(
        import core.effects as E;
        import core.item as Base;
        import nwn1.item as I;
        import nwn1.constants as C;

        fn check(
            row: Base.ItemEffectRow,
            effect_type: int,
            subtype: int,
            int0: int,
            int1: int,
            int2: int,
            int3: int): bool {
            var effect = Base.item_effect_to_effect(row);
            if (!E.is_valid(effect)) { return false; }

            var ok = E.get_type(effect) == effect_type
                && E.get_subtype(effect) == subtype
                && E.get_int(effect, 0) == int0
                && E.get_int(effect, 1) == int1
                && E.get_int(effect, 2) == int2
                && E.get_int(effect, 3) == int3;
            E.destroy(effect);
            return ok;
        }

        fn main(): int {
            if (!check(I.ability_modifier(C.ability_strength, 2),
                C.effect_type_ability_increase as int, C.ability_strength as int, 2, 0, 0, 0)) { return 0; }

            if (!check(I.attack_modifier(C.attack_type_onhand, -1),
                C.effect_type_attack_decrease as int, C.attack_type_onhand as int, 1, 0, 0, 0)) { return 0; }

            if (!check(I.bonus_spell_slot(C.class_type_wizard, 3),
                C.effect_type_bonus_spell_of_level as int, C.class_type_wizard as int, 3, 0, 0, 0)) { return 0; }

            if (!check(I.damage_bonus(C.damage_type_fire, 1, 6, 2, C.damage_category_critical),
                C.effect_type_damage_increase as int, C.damage_type_fire as int, 1, 6, 2, C.damage_category_critical as int)) { return 0; }

            if (!check(I.haste(),
                C.effect_type_haste as int, -1, 0, 0, 0, 0)) { return 0; }

            if (!check(I.save_modifier(C.saving_throw_fort, -2, C.saving_throw_vs_poison),
                C.effect_type_saving_throw_decrease as int, C.saving_throw_fort as int, 2, C.saving_throw_vs_poison as int, 0, 0)) { return 0; }

            if (!check(I.skill_modifier(C.skill_hide, 4),
                C.effect_type_skill_increase as int, C.skill_hide as int, 4, 0, 0, 0)) { return 0; }

            return 1;
        }
    )";

    auto* script = rt.load_module_from_source("test.core_item_effect_row_translation", source);
    ASSERT_NE(script, nullptr);
    ASSERT_EQ(script->errors(), 0);

    auto result = rt.execute_script(script, "main", {});
    ASSERT_TRUE(result.ok()) << result.error_message;
    EXPECT_EQ(result.value.data.ival, 1);
}

TEST_F(SmallsEngineIntegration, PropsetGetIntrinsicUsesExplicitTypeArgAndPersists)
{
    auto& rt = nw::kernel::runtime();

    auto* creature = nw::kernel::objects().make<nw::Creature>();
    ASSERT_NE(creature, nullptr);

    std::string_view source = R"(
        [[propset]]
        type CreatureStats {
            str: int;
        };

        fn main(target: Creature): int {
            var stats = get_propset!(CreatureStats)(target);
            stats.str = 18;

            var again = get_propset!(CreatureStats)(target);
            if (again.str != 18) {
                return 0;
            }
            return 1;
        }
    )";

    auto* script = rt.load_module_from_source("test.propset_get_intrinsic", source);
    ASSERT_NE(script, nullptr);
    ASSERT_EQ(script->errors(), 0);

    nw::Vector<nw::smalls::Value> args;
    auto creature_value = nw::smalls::Value::make_object(creature->handle());
    creature_value.type_id = rt.object_subtype_for_tag(creature->handle().type);
    args.push_back(creature_value);

    auto result = rt.execute_script(script, "main", args);
    ASSERT_TRUE(result.ok());
    EXPECT_EQ(result.value.data.ival, 1);

    nw::kernel::objects().destroy(creature->handle());
}

TEST_F(SmallsEngineIntegration, PropsetDynamicArrayFieldMutationsPersist)
{
    auto& rt = nw::kernel::runtime();

    auto* creature = nw::kernel::objects().make<nw::Creature>();
    ASSERT_NE(creature, nullptr);

    std::string_view source = R"(
        import core.array as arr;

        [[propset]]
        type CreatureStats {
            nums: array!(int);
        };

        fn main(target: Creature): int {
            var stats = get_propset!(CreatureStats)(target);
            if (arr.len(stats.nums) != 0) {
                return 0;
            }

            arr.push(stats.nums, 10);
            arr.push(stats.nums, 20);

            var again = get_propset!(CreatureStats)(target);
            if (arr.len(again.nums) != 2) {
                return 0;
            }
            if (again.nums[1] != 20) {
                return 0;
            }

            again.nums[0] = 7;
            return stats.nums[0] == 7 ? 1 : 0;
        }
    )";

    auto* script = rt.load_module_from_source("test.propset_dynamic_array", source);
    ASSERT_NE(script, nullptr);
    ASSERT_EQ(script->errors(), 0);

    nw::Vector<nw::smalls::Value> args;
    auto creature_value = nw::smalls::Value::make_object(creature->handle());
    creature_value.type_id = rt.object_subtype_for_tag(creature->handle().type);
    args.push_back(creature_value);

    auto result = rt.execute_script(script, "main", args);
    ASSERT_TRUE(result.ok());
    EXPECT_EQ(result.value.data.ival, 1);

    nw::kernel::objects().destroy(creature->handle());
}

TEST_F(SmallsEngineIntegration, PropsetObjectComponentStoresNestedArraysAndTuples)
{
    auto& rt = nw::kernel::runtime();
    const auto nodes_before = rt.stats().at("object_component_array_nodes").get<size_t>();

    auto* creature = nw::kernel::objects().make<nw::Creature>();
    ASSERT_NE(creature, nullptr);

    std::string_view source = R"(
        import core.array as arr;

        [[value_type]]
        type HistoryEntry {
            ability: (int, int);
            skills: array!((int, int));
        };

        [[propset(Creature)]]
        type History {
            entries: array!(HistoryEntry);
        };

        fn load(target: Creature): int {
            var skills: array!((int, int)) = { (3, 4) };
            var history = get_propset!(History)(target);
            arr.push(history.entries, HistoryEntry { (1, 2), skills });
            arr.push(history.entries[0].skills, (5, 6));
            return check(target);
        }

        fn check(target: Creature): int {
            var history = get_propset!(History)(target);
            var entry = history.entries[0];
            gc_collect();
            if (arr.len(history.entries) != 1
                || entry.ability[0] != 1
                || entry.ability[1] != 2
                || arr.len(entry.skills) != 2
                || entry.skills[0][0] != 3
                || entry.skills[0][1] != 4
                || entry.skills[1][0] != 5
                || entry.skills[1][1] != 6) {
                return 0;
            }
            return 1;
        }
    )";

    auto* script = rt.load_module_from_source("test.propset_object_component", source);
    ASSERT_NE(script, nullptr);
    ASSERT_EQ(script->errors(), 0);

    nw::Vector<nw::smalls::Value> args;
    auto creature_value = nw::smalls::Value::make_object(creature->handle());
    creature_value.type_id = rt.object_subtype_for_tag(creature->handle().type);
    args.push_back(creature_value);

    auto result = rt.execute_script(script, "load", args);
    ASSERT_TRUE(result.ok()) << result.error_message;
    EXPECT_EQ(result.value.data.ival, 1);
    EXPECT_GT(rt.stats().at("object_component_array_nodes").get<size_t>(), nodes_before);

    rt.gc()->collect_minor();
    rt.gc()->collect_major();
    result = rt.execute_script(script, "check", args);
    ASSERT_TRUE(result.ok()) << result.error_message;
    EXPECT_EQ(result.value.data.ival, 1);

    nw::kernel::objects().destroy(creature->handle());
    EXPECT_EQ(rt.stats().at("object_component_array_nodes").get<size_t>(), nodes_before);
}

TEST_F(SmallsEngineIntegration, PropsetObjectComponentRejectsHeapOwnedElementGraphs)
{
    auto& rt = nw::kernel::runtime();

    std::string_view source = R"(
        [[value_type]]
        type BadEntry {
            labels: array!(string);
        };

        [[propset(Creature)]]
        type BadHistory {
            entries: array!(BadEntry);
        };
    )";

    auto* script = rt.load_module_from_source(
        "test.propset_object_component_rejects_heap_graph", source);
    ASSERT_NE(script, nullptr);
    EXPECT_GT(script->errors(), 0);
}

TEST_F(SmallsEngineIntegration, PropsetArrayFieldReassignmentIsCompileError)
{
    auto& rt = nw::kernel::runtime();

    std::string_view source = R"(
        [[propset]]
        type CreatureStats {
            nums: array!(int);
        };

        fn main(target: Creature): int {
            var stats = get_propset!(CreatureStats)(target);
            stats.nums = stats.nums;
            return 1;
        }
    )";

    auto* script = rt.load_module_from_source("test.propset_array_reassign_error", source);
    ASSERT_NE(script, nullptr);
    EXPECT_GT(script->errors(), 0);
}

TEST_F(SmallsEngineIntegration, PropsetIsolationAcrossObjectsAndTypes)
{
    auto& rt = nw::kernel::runtime();

    auto* a = nw::kernel::objects().make<nw::Creature>();
    auto* b = nw::kernel::objects().make<nw::Creature>();
    ASSERT_NE(a, nullptr);
    ASSERT_NE(b, nullptr);

    std::string_view source = R"(
        [[propset]]
        type StatsA {
            value: int;
        };

        [[propset]]
        type StatsB {
            value: int;
        };

        fn main(one: Creature, two: Creature): int {
            var a1 = get_propset!(StatsA)(one);
            var a2 = get_propset!(StatsA)(two);
            var b1 = get_propset!(StatsB)(one);

            a1.value = 11;
            a2.value = 22;
            b1.value = 33;

            if (get_propset!(StatsA)(one).value != 11) {
                return 0;
            }
            if (get_propset!(StatsA)(two).value != 22) {
                return 0;
            }
            if (get_propset!(StatsB)(one).value != 33) {
                return 0;
            }
            if (get_propset!(StatsB)(two).value != 0) {
                return 0;
            }
            return 1;
        }
    )";

    auto* script = rt.load_module_from_source("test.propset_isolation", source);
    ASSERT_NE(script, nullptr);
    ASSERT_EQ(script->errors(), 0);

    nw::Vector<nw::smalls::Value> args;
    auto a_value = nw::smalls::Value::make_object(a->handle());
    a_value.type_id = rt.object_subtype_for_tag(a->handle().type);
    args.push_back(a_value);
    auto b_value = nw::smalls::Value::make_object(b->handle());
    b_value.type_id = rt.object_subtype_for_tag(b->handle().type);
    args.push_back(b_value);

    auto result = rt.execute_script(script, "main", args);
    ASSERT_TRUE(result.ok());
    EXPECT_EQ(result.value.data.ival, 1);

    nw::kernel::objects().destroy(a->handle());
    nw::kernel::objects().destroy(b->handle());
}

TEST_F(SmallsEngineIntegration, PropsetStringFieldReadWrite)
{
    auto& rt = nw::kernel::runtime();

    auto* obj = nw::kernel::objects().make<nw::Creature>();
    ASSERT_NE(obj, nullptr);

    std::string_view source = R"(
        [[propset]]
        type StringStats {
            label: string;
        };

        fn main(target: Creature): int {
            var stats = get_propset!(StringStats)(target);
            if (stats.label != "") {
                return 0;
            }
            stats.label = "TARGET_TAG";
            if (get_propset!(StringStats)(target).label != "TARGET_TAG") {
                return 0;
            }
            return 1;
        }
    )";

    auto* script = rt.load_module_from_source("test.propset_string_field", source);
    ASSERT_NE(script, nullptr);
    ASSERT_EQ(script->errors(), 0);

    nw::Vector<nw::smalls::Value> args;
    auto obj_value = nw::smalls::Value::make_object(obj->handle());
    obj_value.type_id = rt.object_subtype_for_tag(obj->handle().type);
    args.push_back(obj_value);

    auto result = rt.execute_script(script, "main", args);
    ASSERT_TRUE(result.ok());
    EXPECT_EQ(result.value.data.ival, 1);

    nw::kernel::objects().destroy(obj->handle());
}

TEST_F(SmallsEngineIntegration, PropsetNativeResourceValueFieldsPersist)
{
    auto& rt = nw::kernel::runtime();

    auto* item = nw::kernel::objects().make<nw::Item>();
    ASSERT_NE(item, nullptr);

    std::string_view source = R"(
        import core.types as T;

        [[propset]]
        type ItemVisualManifest {
            model: T.ResRef;
            asset: T.Resource;
        };

        fn main(item: Item): int {
            var manifest = get_propset!(ItemVisualManifest)(item);
            manifest.model = T.resref("C_ARIBETH");
            manifest.asset = T.resource(T.resref("c_aribeth"), T.resource_type_mdl);

            var again = get_propset!(ItemVisualManifest)(item);
            if (T.resref_to_string(again.model) != "c_aribeth") {
                return 0;
            }
            if (T.resource_type(again.asset) != T.resource_type_mdl) {
                return 0;
            }
            if (T.resref_to_string(T.resource_resref(again.asset)) != "c_aribeth") {
                return 0;
            }
            return 1;
        }
    )";

    auto* script = rt.load_module_from_source("test.propset_native_resource_values", source);
    ASSERT_NE(script, nullptr);
    ASSERT_EQ(script->errors(), 0);

    nw::Vector<nw::smalls::Value> args;
    auto item_value = nw::smalls::Value::make_object(item->handle());
    item_value.type_id = rt.object_subtype_for_tag(item->handle().type);
    args.push_back(item_value);

    auto result = rt.execute_script(script, "main", args);
    ASSERT_TRUE(result.ok());
    EXPECT_EQ(result.value.data.ival, 1);

    nw::kernel::objects().destroy(item->handle());
}

TEST_F(SmallsEngineIntegration, PropsetFixedArrayFieldIndexing)
{
    auto& rt = nw::kernel::runtime();

    auto* creature = nw::kernel::objects().make<nw::Creature>();
    ASSERT_NE(creature, nullptr);

    std::string_view source = R"(
        [[propset]]
        type CreatureStats {
            scores: int[10];
        };

        fn main(target: Creature): int {
            var stats = get_propset!(CreatureStats)(target);

            // Test constant index read/write
            stats.scores[0] = 100;
            if (stats.scores[0] != 100) {
                return 11;  // Constant index write/read failed
            }

            stats.scores[5] = 50;
            if (stats.scores[5] != 50) {
                return 12;  // Constant index at offset 5 failed
            }

            // Test variable index
            var i = 3;
            stats.scores[i] = 30;
            if (stats.scores[3] != 30) {
                return 13;  // Variable index failed
            }

            // Test persistence - get propset again and verify
            var again = get_propset!(CreatureStats)(target);
            if (again.scores[0] != 100) {
                return 21;  // Persistence check 1 failed
            }
            if (again.scores[3] != 30) {
                return 22;  // Persistence check 2 failed
            }

            return 1;
        }
    )";

    auto* script = rt.load_module_from_source("test.propset_fixed_array", source);
    ASSERT_NE(script, nullptr);
    ASSERT_EQ(script->errors(), 0);

    nw::Vector<nw::smalls::Value> args;
    auto creature_value = nw::smalls::Value::make_object(creature->handle());
    creature_value.type_id = rt.object_subtype_for_tag(creature->handle().type);
    args.push_back(creature_value);

    auto result = rt.execute_script(script, "main", args);
    ASSERT_TRUE(result.ok()) << result.error_message;
    EXPECT_EQ(result.value.data.ival, 1);

    nw::kernel::objects().destroy(creature->handle());
}

TEST_F(SmallsEngineIntegration, PropsetFixedArrayFieldFloatBool)
{
    auto& rt = nw::kernel::runtime();

    auto* creature = nw::kernel::objects().make<nw::Creature>();
    ASSERT_NE(creature, nullptr);

    std::string_view source = R"(
        [[propset]]
        type CreatureStats {
            values: float[5];
            flags: bool[4];
        };

        fn main(target: Creature): int {
            var stats = get_propset!(CreatureStats)(target);

            // Test float array
            stats.values[0] = 1.5;
            stats.values[2] = 2.5;
            if (stats.values[0] != 1.5) {
                return 0;
            }
            if (stats.values[2] != 2.5) {
                return 0;
            }

            // Test bool array
            stats.flags[0] = true;
            stats.flags[1] = false;
            if (stats.flags[0] != true) {
                return 0;
            }
            if (stats.flags[1] != false) {
                return 0;
            }

            return 1;
        }
    )";

    auto* script = rt.load_module_from_source("test.propset_fixed_array_types", source);
    ASSERT_NE(script, nullptr);
    ASSERT_EQ(script->errors(), 0);

    nw::Vector<nw::smalls::Value> args;
    auto creature_value = nw::smalls::Value::make_object(creature->handle());
    creature_value.type_id = rt.object_subtype_for_tag(creature->handle().type);
    args.push_back(creature_value);

    auto result = rt.execute_script(script, "main", args);
    ASSERT_TRUE(result.ok()) << result.error_message;
    EXPECT_EQ(result.value.data.ival, 1);

    nw::kernel::objects().destroy(creature->handle());
}

TEST_F(SmallsEngineIntegration, PropsetFixedArrayFieldVariableIndexBounds)
{
    auto& rt = nw::kernel::runtime();

    auto* creature = nw::kernel::objects().make<nw::Creature>();
    ASSERT_NE(creature, nullptr);

    std::string_view source = R"(
        [[propset]]
        type CreatureStats {
            scores: int[4];
        };

        fn oob_high(target: Creature): int {
            var stats = get_propset!(CreatureStats)(target);
            var i = 4;
            return stats.scores[i];
        }

        fn oob_negative(target: Creature): int {
            var stats = get_propset!(CreatureStats)(target);
            var i = -1;
            return stats.scores[i];
        }
    )";

    auto* script = rt.load_module_from_source("test.propset_fixed_array_bounds", source);
    ASSERT_NE(script, nullptr);
    ASSERT_EQ(script->errors(), 0);

    nw::Vector<nw::smalls::Value> args;
    auto creature_value = nw::smalls::Value::make_object(creature->handle());
    creature_value.type_id = rt.object_subtype_for_tag(creature->handle().type);
    args.push_back(creature_value);

    auto high = rt.execute_script(script, "oob_high", args);
    EXPECT_FALSE(high.ok());

    auto negative = rt.execute_script(script, "oob_negative", args);
    EXPECT_FALSE(negative.ok());

    nw::kernel::objects().destroy(creature->handle());
}

TEST_F(SmallsEngineIntegration, Nwn1ItemGeneratorTypeSpecificOverCppFallback)
{
    auto& rt = nw::kernel::runtime();

    auto* creature = nw::kernel::objects().make<nw::Creature>();
    ASSERT_NE(creature, nullptr);
    rollnw::tests::TestItemGff item_spec{.base_item = nw::BaseItem::make(36)};
    item_spec.properties.push_back({
        .type = 65001,
        .subtype = 0,
    });
    auto* item = rollnw::tests::make_item_from_gff(item_spec);
    ASSERT_NE(item, nullptr);
    item->instantiate();

    // Type-specific smalls generator should take precedence over C++ EffectSystem::generate()
    std::string_view source = R"(
        from core.item import { EquipIndex, ItemPropertyType };
        from nwn1.constants import { ability_strength, equip_index_arms };
        import core.item as Base;
        import nwn1.creature as NC;
        import nwn1.item as I;

        fn typed_generator(ip: Base.ItemProperty, _equip: EquipIndex): Base.ItemEffectRow {
            return I.ability_modifier(ability_strength, 2);
        }

        fn main(target: Creature, item: Item): int {
            const test_prop_type = ItemPropertyType(65001);
            Base.set_generator_for_type(test_prop_type, typed_generator);
            var before = NC.get_ability_score(target, ability_strength);
            if (!I.equip_item(target, item, equip_index_arms)) {
                Base.clear_generators();
                return 0;
            }

            var after = NC.get_ability_score(target, ability_strength);
            var removed = I.unequip_item(target, equip_index_arms);
            if (removed != item) {
                Base.clear_generators();
                return 0;
            }

            var final = NC.get_ability_score(target, ability_strength);
            Base.clear_generators();
            return (after == before + 2 && final == before) ? 1 : 0;
        }
    )";

    auto* script = rt.load_module_from_source("test.core_item_generator_precedence", source);
    ASSERT_NE(script, nullptr);
    ASSERT_EQ(script->errors(), 0);

    nw::Vector<nw::smalls::Value> args;
    auto creature_value = nw::smalls::Value::make_object(creature->handle());
    creature_value.type_id = rt.object_subtype_for_tag(creature->handle().type);
    args.push_back(creature_value);
    auto item_value = nw::smalls::Value::make_object(item->handle());
    item_value.type_id = rt.object_subtype_for_tag(item->handle().type);
    args.push_back(item_value);

    auto result = rt.execute_script(script, "main", args);
    ASSERT_TRUE(result.ok());
    EXPECT_EQ(result.value.data.ival, 1);

    nw::kernel::objects().destroy(item->handle());
    nw::kernel::objects().destroy(creature->handle());
}

TEST_F(SmallsEngineIntegration, Nwn1ItemProcessCallsSmallsDirectly)
{
    auto& rt = nw::kernel::runtime();

    auto* creature = nw::kernel::objects().make<nw::Creature>();
    ASSERT_NE(creature, nullptr);
    rollnw::tests::TestItemGff item_spec{.base_item = nw::BaseItem::make(36)};
    item_spec.properties.push_back({
        .type = 65002,
        .subtype = 0,
    });
    auto* item = rollnw::tests::make_item_from_gff(item_spec);
    ASSERT_NE(item, nullptr);
    item->instantiate();

    // Register a type-specific generator, then call process_item_properties from smalls
    std::string_view source = R"(
        from core.item import { EquipIndex, ItemPropertyType };
        from nwn1.constants import { ability_strength, equip_index_arms };
        import core.item as Base;
        import nwn1.creature as C;
        import nwn1.item as I;

        fn typed_generator(ip: Base.ItemProperty, _equip: EquipIndex): Base.ItemEffectRow {
            return I.ability_modifier(ability_strength, 3);
        }

        fn main(target: Creature, item: Item): int {
            const test_prop_type = ItemPropertyType(65002);
            Base.set_generator_for_type(test_prop_type, typed_generator);

            var before = C.get_ability_score(target, ability_strength);
            var applied = Base.process_item_properties(target, item, EquipIndex(3), false);
            if (applied != 1) {
                Base.clear_generators();
                return 0;
            }

            var after = C.get_ability_score(target, ability_strength);
            var removed = Base.process_item_properties(target, item, EquipIndex(3), true);

            var final = C.get_ability_score(target, ability_strength);
            Base.clear_generators();
            return (after == before + 3 && final == before) ? 1 : 0;
        }
    )";

    auto* script = rt.load_module_from_source("test.core_item_process_direct", source);
    ASSERT_NE(script, nullptr);
    ASSERT_EQ(script->errors(), 0);

    nw::Vector<nw::smalls::Value> args;
    auto creature_value = nw::smalls::Value::make_object(creature->handle());
    creature_value.type_id = rt.object_subtype_for_tag(creature->handle().type);
    args.push_back(creature_value);
    auto item_value = nw::smalls::Value::make_object(item->handle());
    item_value.type_id = rt.object_subtype_for_tag(item->handle().type);
    args.push_back(item_value);

    auto result = rt.execute_script(script, "main", args);
    ASSERT_TRUE(result.ok());
    EXPECT_EQ(result.value.data.ival, 1);

    nw::kernel::objects().destroy(item->handle());
    nw::kernel::objects().destroy(creature->handle());
}

TEST_F(SmallsEngineIntegration, Nwn1ItemSmallsGeneratorsReplaceDefaultPath)
{
    auto& rt = nw::kernel::runtime();

    auto* creature = nw::kernel::objects().make<nw::Creature>();
    ASSERT_NE(creature, nullptr);
    rollnw::tests::TestItemGff item_spec{.base_item = nw::BaseItem::make(36)};
    item_spec.properties.push_back({
        .type = static_cast<uint16_t>(*nw::ItemPropertyType::make(0)),
        .subtype = 0,
        .cost_value = 2,
    });
    auto* item = rollnw::tests::make_item_from_gff(item_spec);
    ASSERT_NE(item, nullptr);
    item->instantiate();

    // Default smalls generators handle ip_ability_bonus directly (no C++ fallback)
    std::string_view source = R"(
        from core.item import { EquipIndex };
        from nwn1.constants import { ability_strength, equip_index_arms };
        import core.item as Base;
        import nwn1.creature as C;
        import nwn1.item as I;

        fn main(target: Creature, item: Item): int {
            var before = C.get_ability_score(target, ability_strength);
            var applied = Base.process_item_properties(target, item, equip_index_arms, false);
            if (applied != 1) {
                return 0;
            }

            var after = C.get_ability_score(target, ability_strength);
            Base.process_item_properties(target, item, EquipIndex(0), true);

            var final = C.get_ability_score(target, ability_strength);
            return (applied == 1 && after == before + 2 && final == before) ? 1 : 0;
        }
    )";

    auto* script2 = rt.load_module_from_source("test.core_item_smalls_default_generators", source);
    ASSERT_NE(script2, nullptr);
    ASSERT_EQ(script2->errors(), 0);

    nw::Vector<nw::smalls::Value> args2;
    auto creature_value2 = nw::smalls::Value::make_object(creature->handle());
    creature_value2.type_id = rt.object_subtype_for_tag(creature->handle().type);
    args2.push_back(creature_value2);
    auto item_value2 = nw::smalls::Value::make_object(item->handle());
    item_value2.type_id = rt.object_subtype_for_tag(item->handle().type);
    args2.push_back(item_value2);

    auto result2 = rt.execute_script(script2, "main", args2);
    ASSERT_TRUE(result2.ok());
    EXPECT_EQ(result2.value.data.ival, 1);

    nw::kernel::objects().destroy(item->handle());
    nw::kernel::objects().destroy(creature->handle());
}

TEST_F(SmallsEngineIntegration, Nwn1MonsterDamageItemPropertyAppliesBaseWeaponDamage)
{
    auto& rt = nw::kernel::runtime();
    ASSERT_TRUE(nwn1::bridge::ensure_nwn1_smalls_initialized());

    auto* creature = nw::kernel::objects().make<nw::Creature>();
    ASSERT_NE(creature, nullptr);
    rollnw::tests::TestItemGff item_spec{.base_item = nw::BaseItem::make(71)};
    item_spec.properties.push_back({
        .type = static_cast<uint16_t>(*nw::ItemPropertyType::make(77)),
        .cost_value = 1,
    });
    auto* item = rollnw::tests::make_item_from_gff(item_spec);
    ASSERT_NE(item, nullptr);
    item->instantiate();

    std::string_view source = R"(
        from nwn1.constants import { equip_index_creature_left };
        import core.item as Base;
        import nwn1.item as I;

        fn main(target: Creature, item: Item): int {
            return Base.process_item_properties(target, item, equip_index_creature_left, false);
        }
    )";

    auto* script = rt.load_module_from_source("test.nwn1_monster_damage_item_property", source);
    ASSERT_NE(script, nullptr);
    ASSERT_EQ(script->errors(), 0);

    nw::Vector<nw::smalls::Value> args;
    auto creature_value = nw::smalls::Value::make_object(creature->handle());
    creature_value.type_id = rt.object_subtype_for_tag(creature->handle().type);
    args.push_back(creature_value);
    auto item_value = nw::smalls::Value::make_object(item->handle());
    item_value.type_id = rt.object_subtype_for_tag(item->handle().type);
    args.push_back(item_value);

    auto result = rt.execute_script(script, "main", args);
    ASSERT_TRUE(result.ok());
    EXPECT_EQ(result.value.data.ival, 1);
    ASSERT_EQ(creature->effects().size(), 1);
    const auto& effect = *creature->effects().begin();
    EXPECT_EQ(effect.type, nw::EffectType::make(13));
    EXPECT_EQ(effect.subtype, *nw::Damage::make(12));

    nw::kernel::objects().destroy(item->handle());
    nw::kernel::objects().destroy(creature->handle());
}

TEST_F(SmallsEngineIntegration, Nwn1CombatCanSimulateAttack)
{
    auto mod = nw::kernel::load_module("test_data/user/modules/DockerDemo.mod");
    ASSERT_TRUE(mod);

    auto* attacker = nw::kernel::objects().load_file<nw::Creature>("test_data/user/development/pl_agent_001.utc");
    ASSERT_NE(attacker, nullptr);

    auto* target = nw::kernel::objects().load_file<nw::Creature>("test_data/user/development/nw_chicken.utc");
    ASSERT_NE(target, nullptr);

    auto& rt = nw::kernel::runtime();
    std::string_view source = R"(
        import core.combat as C;
        import nwn1.combat as NC;

        fn main(attacker: Creature, target: Creature): int {
            var data = NC.resolve_attack(attacker, target);
            if (data.attack_type < 0) {
                return 0;
            }
            if (data.attack_result < 0) {
                return 0;
            }
            if (!data.target_is_creature) {
                return 0;
            }
            return 1;
        }
    )";

    auto* script = rt.load_module_from_source("test.nwn1_combat_simulate_attack", source);
    ASSERT_NE(script, nullptr);
    ASSERT_EQ(script->errors(), 0);

    nw::Vector<nw::smalls::Value> args;
    auto attacker_value = nw::smalls::Value::make_object(attacker->handle());
    attacker_value.type_id = rt.object_subtype_for_tag(attacker->handle().type);
    args.push_back(attacker_value);

    auto target_value = nw::smalls::Value::make_object(target->handle());
    target_value.type_id = rt.object_subtype_for_tag(target->handle().type);
    args.push_back(target_value);

    auto result = rt.execute_script(script, "main", args);
    ASSERT_TRUE(result.ok());
    EXPECT_EQ(result.value.data.ival, 1);

    nw::kernel::objects().destroy(target->handle());
    nw::kernel::objects().destroy(attacker->handle());
}

TEST_F(SmallsEngineIntegration, Nwn1CombatKeenThreatReadsItemStatsPropset)
{
    auto mod = nw::kernel::load_module("test_data/user/modules/DockerDemo.mod");
    ASSERT_TRUE(mod);

    auto* attacker = nw::kernel::objects().make<nw::Creature>();
    ASSERT_NE(attacker, nullptr);

    rollnw::tests::TestItemGff weapon_spec{.base_item = nw::BaseItem::make(1)};
    weapon_spec.properties.push_back({
        .type = static_cast<uint16_t>(*nw::ItemPropertyType::make(43)),
    });
    auto* weapon = rollnw::tests::make_item_from_gff(weapon_spec);
    ASSERT_NE(weapon, nullptr);

    auto slot = static_cast<size_t>(nw::EquipIndex::righthand);
    attacker->equipment.equips[slot] = weapon->handle();
    ++attacker->equipment.equip_version;

    auto& rt = nw::kernel::runtime();
    std::string_view source = R"(
        import nwn1.combat as NC;
        from nwn1.constants import { attack_type_onhand };

        fn main(attacker: Creature): int {
            var base_threat = NC.weapon_critical_threat(attacker, attack_type_onhand);
            if (base_threat <= 0) {
                return 0;
            }
            return NC.resolve_critical_threat(attacker, attack_type_onhand) == base_threat * 2 ? 1 : 0;
        }
    )";

    auto* script = rt.load_module_from_source("test.nwn1_combat_keen_propset", source);
    ASSERT_NE(script, nullptr);
    ASSERT_EQ(script->errors(), 0);

    rt.init_object_propsets(attacker->handle());

    nw::Vector<nw::smalls::Value> args;
    auto attacker_value = nw::smalls::Value::make_object(attacker->handle());
    attacker_value.type_id = rt.object_subtype_for_tag(attacker->handle().type);
    args.push_back(attacker_value);

    auto result = rt.execute_script(script, "main", args);
    ASSERT_TRUE(result.ok());
    EXPECT_EQ(result.value.data.ival, 1);

    attacker->equipment.equips[slot] = nw::EquipItem{};
    nw::kernel::objects().destroy(weapon->handle());
    nw::kernel::objects().destroy(attacker->handle());
}

TEST_F(SmallsEngineIntegration, Nwn1CombatExplainAttackIsDeterministicAndSideEffectFree)
{
    auto mod = nw::kernel::load_module("test_data/user/modules/DockerDemo.mod");
    ASSERT_TRUE(mod);

    auto* attacker = nw::kernel::objects().load_file<nw::Creature>("test_data/user/development/pl_agent_001.utc");
    ASSERT_NE(attacker, nullptr);

    auto* target = nw::kernel::objects().load_file<nw::Creature>("test_data/user/development/nw_chicken.utc");
    ASSERT_NE(target, nullptr);

    auto& rt = nw::kernel::runtime();
    std::string_view source = R"(
        from nwn1.propsets import { CreatureCombat };
        import nwn1.combat as NC;

        fn main(attacker: Creature, target: Creature): int {
            var before_combat = get_propset!(CreatureCombat)(attacker);
            var before = before_combat.attack_current;
            var explain = NC.explain_attack(attacker, target);
            var after_combat = get_propset!(CreatureCombat)(attacker);
            var after = after_combat.attack_current;

            if (before != after) {
                return 0;
            }

            var total = 0;
            var armor_total = 0;
            for (var term in explain.terms) {
                if (term.group <= 7) {
                    total += term.value;
                }
                if (term.group == 8) {
                    armor_total += term.value;
                }
            }

            if (total != explain.attack_bonus) {
                return 0;
            }

            if (armor_total != explain.armor_class) {
                return 0;
            }

            if (explain.attack_type < 0 || explain.effective_attack_type < 0) {
                return 0;
            }

            return 1;
        }
    )";

    auto* script = rt.load_module_from_source("test.nwn1_combat_explain_attack", source);
    ASSERT_NE(script, nullptr);
    ASSERT_EQ(script->errors(), 0);

    nw::Vector<nw::smalls::Value> args;
    auto attacker_value = nw::smalls::Value::make_object(attacker->handle());
    attacker_value.type_id = rt.object_subtype_for_tag(attacker->handle().type);
    args.push_back(attacker_value);

    auto target_value = nw::smalls::Value::make_object(target->handle());
    target_value.type_id = rt.object_subtype_for_tag(target->handle().type);
    args.push_back(target_value);

    auto result = rt.execute_script(script, "main", args);
    ASSERT_TRUE(result.ok());
    EXPECT_EQ(result.value.data.ival, 1);

    nw::kernel::objects().destroy(target->handle());
    nw::kernel::objects().destroy(attacker->handle());
}

TEST_F(SmallsEngineIntegration, Nwn1EquipmentArmorClassProducerUsesEquippedItems)
{
    auto mod = nw::kernel::load_module("test_data/user/modules/DockerDemo.mod");
    ASSERT_TRUE(mod);

    auto* target = nw::kernel::objects().load_file<nw::Creature>("test_data/user/development/drorry.utc");
    ASSERT_NE(target, nullptr);
    target->equipment.equips[static_cast<size_t>(nw::EquipIndex::chest)] = nw::EquipItem{};
    target->equipment.equips[static_cast<size_t>(nw::EquipIndex::lefthand)] = nw::EquipItem{};

    auto* armor = nw::kernel::objects().load<nw::Item>(nw::Resref{"nw_maarcl004"});
    ASSERT_NE(armor, nullptr);

    rollnw::tests::TestItemGff shield_spec{.base_item = nw::BaseItem::make(14)};
    auto* shield = rollnw::tests::make_item_from_gff(shield_spec);
    ASSERT_NE(shield, nullptr);
    shield->instantiate();

    auto& rt = nw::kernel::runtime();
    std::string_view source = R"(
        from nwn1.propsets import { CreatureCombat };
        from nwn1.constants import { equip_index_chest, equip_index_lefthand };
        import core.object as O;
        import nwn1.init as Init;
        import nwn1.item as NItem;
        import nwn1.modifier as Mod;

        import nwn1.creature as CreatureRules;

        fn main(target: Creature, armor: Item, shield: Item): int {
            Init.init();

            if (NItem.calculate_item_ac(shield) != 1) { return -1; }
            if (!NItem.equip_item(target, armor, equip_index_chest)) { return -2; }
            if (!NItem.equip_item(target, shield, equip_index_lefthand)) { return -3; }
            if (!CreatureRules.set_equipment_hidden(target, equip_index_chest, true)) { return -11; }
            if (!CreatureRules.set_equipment_hidden(target, equip_index_lefthand, true)) { return -12; }

            var combat = get_propset!(CreatureCombat)(target);
            if (combat.ac_armor_base != 1) { return -4; }
            if (combat.ac_shield_base != 1) { return -5; }

            var armor_seen = false;
            var shield_seen = false;
            var trace = Mod.explain_armor_class(target, O.invalid);
            for (var term in trace.terms) {
                if (term.tag == "equipment_armor_class" && term.value == 1) {
                    armor_seen = true;
                }
                if (term.tag == "equipment_shield_class" && term.value == 1) {
                    shield_seen = true;
                }
            }
            if (!armor_seen || !shield_seen) { return -6; }
            if (trace.armor_class != Mod.compute_armor_class(target, O.invalid)) { return -7; }

            var removed = NItem.unequip_item(target, equip_index_lefthand);
            if (removed != shield) { return -8; }
            combat = get_propset!(CreatureCombat)(target);
            if (combat.ac_shield_base != 0) { return -9; }
            if (combat.ac_armor_base != 1) { return -10; }
            return 1;
        }
    )";

    auto* script = rt.load_module_from_source("test.nwn1_equipment_ac_producer", source);
    ASSERT_NE(script, nullptr);
    ASSERT_EQ(script->errors(), 0) << "Script has errors";

    auto object_arg = [&](nw::ObjectBase* obj) {
        auto value = nw::smalls::Value::make_object(obj->handle());
        value.type_id = rt.object_subtype_for_tag(obj->handle().type);
        return value;
    };

    nw::Vector<nw::smalls::Value> args;
    args.push_back(object_arg(target));
    args.push_back(object_arg(armor));
    args.push_back(object_arg(shield));

    auto result = rt.execute_script(script, "main", args);
    ASSERT_TRUE(result.ok()) << result.error_message;
    EXPECT_EQ(result.value.data.ival, 1);

    nw::kernel::objects().destroy(shield->handle());
    nw::kernel::objects().destroy(armor->handle());
    nw::kernel::objects().destroy(target->handle());
}

TEST_F(SmallsEngineIntegration, Nwn1CombatUsesPropsetCombatRoundState)
{
    auto mod = nw::kernel::load_module("test_data/user/modules/DockerDemo.mod");
    ASSERT_TRUE(mod);

    auto* attacker = nw::kernel::objects().load_file<nw::Creature>("test_data/user/development/pl_agent_001.utc");
    ASSERT_NE(attacker, nullptr);

    auto* target = nw::kernel::objects().load_file<nw::Creature>("test_data/user/development/nw_chicken.utc");
    ASSERT_NE(target, nullptr);

    auto& rt = nw::kernel::runtime();
    std::string_view source = R"(
        from nwn1.propsets import { CreatureCombat };
        import core.math as Math;
        import core.object as Obj;
        import nwn1.combat as NC;

        fn main(attacker: Creature, target: Creature): int {
            Obj.set_position(attacker, Math.make_vec3(0.0, 0.0, 0.0));
            Obj.set_position(target, Math.make_vec3(3.0, 4.0, 0.0));

            for (var i = 0; i < 3; i += 1) {
                var before_combat = get_propset!(CreatureCombat)(attacker);
                before_combat.target_distance_sq = 999.0;
                before_combat.target_state = 1;

                var data = NC.resolve_attack(attacker, target);
                if (data.attack_result < 0) {
                    return 0;
                }

                var combat = get_propset!(CreatureCombat)(attacker);
                if (combat.target_distance_sq != 25.0) {
                    return 0;
                }
                // Without a flanking ally in an area, real spatial flanking is false
                // and stale target_state=1 is cleared back to 0.
                if (combat.target_state != 0) {
                    return 0;
                }

                var total_attacks = combat.attacks_onhand + combat.attacks_offhand + combat.attacks_extra;
                if (total_attacks <= 0) {
                    return 0;
                }
                if (combat.attack_current < 0 || combat.attack_current >= total_attacks) {
                    return 0;
                }
                if (combat.attacks_onhand < 0 || combat.attacks_offhand < 0 || combat.attacks_extra < 0) {
                    return 0;
                }
                if (data.nth_attack < 0 || data.nth_attack >= total_attacks) {
                    return 0;
                }
            }

            return 1;
        }
    )";

    auto* script = rt.load_module_from_source("test.nwn1_combat_round_state_sync", source);
    ASSERT_NE(script, nullptr);
    ASSERT_EQ(script->errors(), 0);

    nw::Vector<nw::smalls::Value> args;
    auto attacker_value = nw::smalls::Value::make_object(attacker->handle());
    attacker_value.type_id = rt.object_subtype_for_tag(attacker->handle().type);
    args.push_back(attacker_value);

    auto target_value = nw::smalls::Value::make_object(target->handle());
    target_value.type_id = rt.object_subtype_for_tag(target->handle().type);
    args.push_back(target_value);

    auto result = rt.execute_script(script, "main", args);
    ASSERT_TRUE(result.ok());
    EXPECT_EQ(result.value.data.ival, 1);

    nw::kernel::objects().destroy(target->handle());
    nw::kernel::objects().destroy(attacker->handle());
}

TEST_F(SmallsEngineIntegration, Nwn1CombatModeReadsCreatureCombatPropset)
{
    auto mod = nw::kernel::load_module("test_data/user/modules/DockerDemo.mod");
    ASSERT_TRUE(mod);

    auto* attacker = nw::kernel::objects().load_file<nw::Creature>("test_data/user/development/pl_agent_001.utc");
    ASSERT_NE(attacker, nullptr);

    auto* target = nw::kernel::objects().load_file<nw::Creature>("test_data/user/development/nw_chicken.utc");
    ASSERT_NE(target, nullptr);

    auto& rt = nw::kernel::runtime();
    std::string_view source = R"(
        from nwn1.propsets import { CreatureCombat };
        from nwn1.constants import { attack_type_onhand, combat_mode_power_attack };
        import nwn1.combat as NC;

        fn main(attacker: Creature, target: Creature): int {
            var combat = get_propset!(CreatureCombat)(attacker);
            combat.combat_mode = 0;
            var base = NC.resolve_attack_bonus(attacker, attack_type_onhand, target);

            combat.combat_mode = combat_mode_power_attack;
            var powered = NC.resolve_attack_bonus(attacker, attack_type_onhand, target);

            combat.combat_mode = 0;
            var cleared = NC.resolve_attack_bonus(attacker, attack_type_onhand, target);

            return powered == base - 5 && cleared == base ? 1 : 0;
        }
    )";

    auto* script = rt.load_module_from_source("test.nwn1_combat_mode_propset", source);
    ASSERT_NE(script, nullptr);
    ASSERT_EQ(script->errors(), 0);

    nw::Vector<nw::smalls::Value> args;
    auto attacker_value = nw::smalls::Value::make_object(attacker->handle());
    attacker_value.type_id = rt.object_subtype_for_tag(attacker->handle().type);
    args.push_back(attacker_value);

    auto target_value = nw::smalls::Value::make_object(target->handle());
    target_value.type_id = rt.object_subtype_for_tag(target->handle().type);
    args.push_back(target_value);

    auto result = rt.execute_script(script, "main", args);
    ASSERT_TRUE(result.ok());
    EXPECT_EQ(result.value.data.ival, 1);

    nw::kernel::objects().destroy(target->handle());
    nw::kernel::objects().destroy(attacker->handle());
}

// == Propset Object Type Restriction Tests ===================================
// ============================================================================

TEST_F(SmallsEngineIntegration, PropsetObjectTypeRestriction_MatchingType_Succeeds)
{
    auto& rt = nw::kernel::runtime();

    std::string_view source = R"(
        [[propset(Creature)]]
        type CreatureTestPropset {
            value: int;
        };
    )";

    auto* script = rt.load_module_from_source("test.propset_type_match", source);
    ASSERT_NE(script, nullptr);
    ASSERT_EQ(script->errors(), 0);

    nw::smalls::TypeID propset_tid = rt.type_id("test.propset_type_match.CreatureTestPropset", false);
    ASSERT_NE(propset_tid, nw::smalls::invalid_type_id);

    auto* creature = nw::kernel::objects().make<nw::Creature>();
    ASSERT_NE(creature, nullptr);

    nw::smalls::Value ref = rt.get_or_create_propset_ref(propset_tid, creature->handle());
    EXPECT_EQ(ref.type_id, propset_tid);

    nw::kernel::objects().destroy(creature->handle());
}

TEST_F(SmallsEngineIntegration, PropsetObjectTypeRestriction_CreatureAcceptsPlayer_Succeeds)
{
    auto& rt = nw::kernel::runtime();

    std::string_view source = R"(
        [[propset(Creature)]]
        type CreaturePlayerPropset {
            value: int;
        };
    )";

    auto* script = rt.load_module_from_source("test.propset_type_player_match", source);
    ASSERT_NE(script, nullptr);
    ASSERT_EQ(script->errors(), 0);

    nw::smalls::TypeID propset_tid = rt.type_id("test.propset_type_player_match.CreaturePlayerPropset", false);
    ASSERT_NE(propset_tid, nw::smalls::invalid_type_id);

    auto* player = nw::kernel::objects().make<nw::Player>();
    ASSERT_NE(player, nullptr);

    nw::smalls::Value ref = rt.get_or_create_propset_ref(propset_tid, player->handle());
    EXPECT_EQ(ref.type_id, propset_tid);

    nw::kernel::objects().destroy(player->handle());
}

TEST_F(SmallsEngineIntegration, PropsetObjectTypeRestriction_PlayerRejectsCreature)
{
    auto& rt = nw::kernel::runtime();

    std::string_view source = R"(
        [[propset(Player)]]
        type PlayerOnlyPropset {
            value: int;
        };
    )";

    auto* script = rt.load_module_from_source("test.propset_type_player_only", source);
    ASSERT_NE(script, nullptr);
    ASSERT_EQ(script->errors(), 0);

    nw::smalls::TypeID propset_tid = rt.type_id(
        "test.propset_type_player_only.PlayerOnlyPropset", false);
    ASSERT_NE(propset_tid, nw::smalls::invalid_type_id);

    auto* player = nw::kernel::objects().make<nw::Player>();
    auto* creature = nw::kernel::objects().make<nw::Creature>();
    ASSERT_NE(player, nullptr);
    ASSERT_NE(creature, nullptr);

    EXPECT_EQ(rt.get_or_create_propset_ref(propset_tid, player->handle()).type_id,
        propset_tid);
    EXPECT_EQ(rt.get_or_create_propset_ref(propset_tid, creature->handle()).type_id,
        nw::smalls::invalid_type_id);

    nw::kernel::objects().destroy(creature->handle());
    nw::kernel::objects().destroy(player->handle());
}

TEST_F(SmallsEngineIntegration, PropsetObjectTypeRestriction_MismatchedType_Fails)
{
    auto& rt = nw::kernel::runtime();

    std::string_view source = R"(
        [[propset(Creature)]]
        type CreatureOnlyPropset {
            value: int;
        };
    )";

    auto* script = rt.load_module_from_source("test.propset_type_mismatch", source);
    ASSERT_NE(script, nullptr);
    ASSERT_EQ(script->errors(), 0);

    nw::smalls::TypeID propset_tid = rt.type_id("test.propset_type_mismatch.CreatureOnlyPropset", false);
    ASSERT_NE(propset_tid, nw::smalls::invalid_type_id);

    auto* item = nw::kernel::objects().make<nw::Item>();
    ASSERT_NE(item, nullptr);

    nw::smalls::Value ref = rt.get_or_create_propset_ref(propset_tid, item->handle());
    EXPECT_EQ(ref.type_id, nw::smalls::invalid_type_id);

    nw::kernel::objects().destroy(item->handle());
}

TEST_F(SmallsEngineIntegration, PropsetNoRestriction_AnyObject_Succeeds)
{
    auto& rt = nw::kernel::runtime();

    std::string_view source = R"(
        [[propset]]
        type UnrestrictedPropset {
            value: int;
        };
    )";

    auto* script = rt.load_module_from_source("test.propset_unrestricted", source);
    ASSERT_NE(script, nullptr);
    ASSERT_EQ(script->errors(), 0);

    nw::smalls::TypeID propset_tid = rt.type_id("test.propset_unrestricted.UnrestrictedPropset", false);
    ASSERT_NE(propset_tid, nw::smalls::invalid_type_id);

    auto* item = nw::kernel::objects().make<nw::Item>();
    ASSERT_NE(item, nullptr);

    nw::smalls::Value ref = rt.get_or_create_propset_ref(propset_tid, item->handle());
    EXPECT_EQ(ref.type_id, propset_tid);

    nw::kernel::objects().destroy(item->handle());
}

TEST_F(SmallsEngineIntegration, InitObjectPropsets_AllocatesAllTypeSpecificPropsets)
{
    auto& rt = nw::kernel::runtime();

    std::string_view source = R"(
        [[propset(Creature)]]
        type CreaturePropA { a: int; };

        [[propset(Creature)]]
        type CreaturePropB { b: int; };
    )";

    auto* script = rt.load_module_from_source("test.propset_init", source);
    ASSERT_NE(script, nullptr);
    ASSERT_EQ(script->errors(), 0);

    nw::smalls::TypeID tid_a = rt.type_id("test.propset_init.CreaturePropA", false);
    nw::smalls::TypeID tid_b = rt.type_id("test.propset_init.CreaturePropB", false);
    ASSERT_NE(tid_a, nw::smalls::invalid_type_id);
    ASSERT_NE(tid_b, nw::smalls::invalid_type_id);

    // Bootstrap: ensure pools are created and object_type_propsets_ is populated
    auto* bootstrap = nw::kernel::objects().make<nw::Creature>();
    ASSERT_NE(bootstrap, nullptr);
    rt.get_or_create_propset_ref(tid_a, bootstrap->handle());
    rt.get_or_create_propset_ref(tid_b, bootstrap->handle());
    nw::kernel::objects().destroy(bootstrap->handle());

    // Now create the real creature and use init_object_propsets
    auto* creature = nw::kernel::objects().make<nw::Creature>();
    ASSERT_NE(creature, nullptr);

    rt.init_object_propsets(creature->handle());

    // Both propsets should be accessible without lazy creation
    nw::smalls::Value ref_a = rt.get_or_create_propset_ref(tid_a, creature->handle());
    nw::smalls::Value ref_b = rt.get_or_create_propset_ref(tid_b, creature->handle());
    EXPECT_EQ(ref_a.type_id, tid_a);
    EXPECT_EQ(ref_b.type_id, tid_b);

    nw::kernel::objects().destroy(creature->handle());
}

TEST_F(SmallsEngineIntegration, FreeObjectPropsets_AllowsFreshCreation)
{
    auto& rt = nw::kernel::runtime();

    std::string_view source = R"(
        [[propset(Creature)]]
        type CreaturePropFree { value: int; };
    )";

    auto* script = rt.load_module_from_source("test.propset_free", source);
    ASSERT_NE(script, nullptr);
    ASSERT_EQ(script->errors(), 0);

    nw::smalls::TypeID propset_tid = rt.type_id("test.propset_free.CreaturePropFree", false);
    ASSERT_NE(propset_tid, nw::smalls::invalid_type_id);

    auto* creature = nw::kernel::objects().make<nw::Creature>();
    ASSERT_NE(creature, nullptr);

    // Create propset and write to it
    nw::smalls::Value ref = rt.get_or_create_propset_ref(propset_tid, creature->handle());
    ASSERT_EQ(ref.type_id, propset_tid);

    const nw::smalls::Type* type = rt.get_type(propset_tid);
    ASSERT_NE(type, nullptr);
    ASSERT_TRUE(type->type_kind == nw::smalls::TK_struct);

    // Write a non-zero value to offset 0 (value field)
    nw::smalls::Value val = nw::smalls::Value::make_int(42);
    rt.write_value_field_at_offset(ref, 0, rt.int_type(), val);

    // Free all propsets for this object
    rt.free_object_propsets(creature->handle());

    // Re-create — should be zero-initialized (fresh instance)
    nw::smalls::Value ref2 = rt.get_or_create_propset_ref(propset_tid, creature->handle());
    ASSERT_EQ(ref2.type_id, propset_tid);
    nw::smalls::Value read_back = rt.read_value_field_at_offset(ref2, 0, rt.int_type());
    EXPECT_EQ(read_back.data.ival, 0);

    nw::kernel::objects().destroy(creature->handle());
}

// == Propset Lifecycle Tests ==================================================
// ============================================================================

static void require_propset(nw::smalls::Runtime& rt, nw::ObjectHandle obj,
    const char* name, nw::smalls::Value& ref, const nw::smalls::StructDef*& def)
{
    nw::smalls::TypeID tid = rt.type_id(name, false);
    ASSERT_NE(tid, nw::smalls::invalid_type_id);
    ref = rt.get_or_create_propset_ref(tid, obj);
    ASSERT_EQ(ref.type_id, tid);
    def = rt.get_struct_def(tid);
    ASSERT_NE(def, nullptr);
}

static void write_propset_int(nw::smalls::Runtime& rt, const nw::smalls::Value& ref,
    const nw::smalls::StructDef* def, const char* field_name, int32_t value)
{
    uint32_t index = def->field_index(field_name);
    ASSERT_NE(index, UINT32_MAX);
    const nw::smalls::FieldDef& field = def->fields[index];
    ASSERT_TRUE(rt.write_value_field_at_offset(ref, field.offset, rt.int_type(),
        nw::smalls::Value::make_int(value)));
}

static void write_propset_int_element(nw::smalls::Runtime& rt, const nw::smalls::Value& ref,
    const nw::smalls::StructDef* def, const char* field_name, size_t index, int32_t value)
{
    uint32_t field_index = def->field_index(field_name);
    ASSERT_NE(field_index, UINT32_MAX);
    const nw::smalls::FieldDef& field = def->fields[field_index];
    ASSERT_FALSE(field.is_object_component_array);
    constexpr uint32_t int_stride = static_cast<uint32_t>(sizeof(int32_t));
    ASSERT_LE(index, static_cast<size_t>((UINT32_MAX - field.offset) / int_stride));
    uint32_t offset = field.offset + static_cast<uint32_t>(index) * int_stride;
    ASSERT_TRUE(rt.write_value_field_at_offset(ref, offset, rt.int_type(),
        nw::smalls::Value::make_int(value)));
}

static void write_propset_int_array(nw::smalls::Runtime& rt, const nw::smalls::Value& ref,
    const nw::smalls::StructDef* def, const char* field_name, std::initializer_list<int32_t> values)
{
    uint32_t field_index = def->field_index(field_name);
    ASSERT_NE(field_index, UINT32_MAX);
    const nw::smalls::FieldDef& field = def->fields[field_index];
    ASSERT_TRUE(field.is_object_component_array);

    nw::smalls::Value arr_val = rt.read_value_field_at_offset(ref, field.offset, field.type_id);
    nw::smalls::IArray* arr = rt.resolve_array(arr_val);
    ASSERT_NE(arr, nullptr);

    arr->clear();
    arr->reserve(values.size());
    for (int32_t value : values) {
        arr->append_value(nw::smalls::Value::make_int(value), rt);
    }
}

TEST_F(SmallsEngineIntegration, GenericObjectLifecycleOwnsCreaturePropsets)
{
    auto& rt = nw::kernel::runtime();

    auto* cre = nw::kernel::objects().make<nw::Creature>();
    ASSERT_NE(cre, nullptr);

    nw::smalls::Value ref;
    const nw::smalls::StructDef* def = nullptr;
    ASSERT_NO_FATAL_FAILURE(require_propset(rt, cre->handle(),
        "nwn1.propsets.CreatureStats", ref, def));
    ASSERT_NO_FATAL_FAILURE(write_propset_int_element(rt, ref, def, "abilities", 0, 18));

    // Generic destruction frees the Runtime-owned propsets.
    nw::kernel::objects().destroy(cre->handle());

    // New creature at same slot should get zero-initialized propset
    auto* cre2 = nw::kernel::objects().make<nw::Creature>();
    ASSERT_NE(cre2, nullptr);

    nw::smalls::Value ref2;
    const nw::smalls::StructDef* def2 = nullptr;
    ASSERT_NO_FATAL_FAILURE(require_propset(rt, cre2->handle(),
        "nwn1.propsets.CreatureStats", ref2, def2));
    uint32_t ai = def2->field_index("abilities");
    ASSERT_NE(ai, UINT32_MAX);
    nw::smalls::Value fresh = rt.read_value_field_at_offset(ref2, def2->fields[ai].offset, rt.int_type());
    EXPECT_EQ(fresh.data.ival, 0);

    nw::kernel::objects().destroy(cre2->handle());
}

// == PropsetScript Tests =====================================================
// ============================================================================

TEST_F(SmallsEngineIntegration, PropsetScript_AbilityScoreFromPropset)
{
    auto& rt = nw::kernel::runtime();

    auto* cre = nw::kernel::objects().make<nw::Creature>();
    ASSERT_NE(cre, nullptr);

    rt.free_object_propsets(cre->handle());
    rt.init_object_propsets(cre->handle());

    nw::smalls::Value stats_ref;
    const nw::smalls::StructDef* stats_def = nullptr;
    ASSERT_NO_FATAL_FAILURE(require_propset(rt, cre->handle(),
        "nwn1.propsets.CreatureStats", stats_ref, stats_def));
    ASSERT_NO_FATAL_FAILURE(write_propset_int_element(rt, stats_ref, stats_def,
        "abilities", 0, 18));
    ASSERT_NO_FATAL_FAILURE(write_propset_int(rt, stats_ref, stats_def, "race", -1));

    std::string_view source = R"(
        import nwn1.creature as NC;
        import nwn1.effects as NWEff;
        import core.object as O;
        from nwn1.constants import { ability_strength };

        fn main(target: Creature): int {
            // base path: propset only
            if (NC.get_ability_score(target, ability_strength, true) != 18) { return 0; }
            if (NC.get_ability_modifier(target, ability_strength, true) != 4) { return 0; }

            // live path: same before effects
            if (NC.get_ability_score(target, ability_strength) != 18) { return 0; }

            // apply +2 STR effect, live path should reflect it
            var eff = NWEff.ability_modifier(ability_strength, 2);
            if (!O.apply_effect(target, eff)) { return 0; }
            if (NC.get_ability_score(target, ability_strength) != 20) { return 0; }
            if (NC.get_ability_modifier(target, ability_strength) != 5) { return 0; }

            // base path unaffected by effect
            if (NC.get_ability_score(target, ability_strength, true) != 18) { return 0; }

            return 1;
        }
    )";

    auto* script = rt.load_module_from_source("test.propset_script_ability_score", source);
    ASSERT_NE(script, nullptr);
    ASSERT_EQ(script->errors(), 0);

    nw::Vector<nw::smalls::Value> args;
    auto creature_value = nw::smalls::Value::make_object(cre->handle());
    creature_value.type_id = rt.object_subtype_for_tag(cre->handle().type);
    args.push_back(creature_value);

    auto result = rt.execute_script(script, "main", args);
    ASSERT_TRUE(result.ok()) << result.error_message;
    EXPECT_EQ(result.value.data.ival, 1);

    nw::kernel::objects().destroy(cre->handle());
}

TEST_F(SmallsEngineIntegration, PropsetScript_SavingThrowBaseFromPropset)
{
    auto& rt = nw::kernel::runtime();

    auto* cre = nw::kernel::objects().make<nw::Creature>();
    ASSERT_NE(cre, nullptr);

    rt.free_object_propsets(cre->handle());
    rt.init_object_propsets(cre->handle());

    nw::smalls::Value stats_ref;
    const nw::smalls::StructDef* stats_def = nullptr;
    ASSERT_NO_FATAL_FAILURE(require_propset(rt, cre->handle(),
        "nwn1.propsets.CreatureStats", stats_ref, stats_def));
    ASSERT_NO_FATAL_FAILURE(write_propset_int(rt, stats_ref, stats_def, "save_fort", 3));
    ASSERT_NO_FATAL_FAILURE(write_propset_int_element(rt, stats_ref, stats_def,
        "abilities", 2, 14));
    ASSERT_NO_FATAL_FAILURE(write_propset_int(rt, stats_ref, stats_def, "race", -1));

    std::string_view source = R"(
        import nwn1.creature as NC;
        from nwn1.constants import { saving_throw_fort };

        fn main(target: Creature): int {
            return NC.get_saving_throw(target, saving_throw_fort);
        }
    )";

    auto* script = rt.load_module_from_source("test.propset_script_saving_throw", source);
    ASSERT_NE(script, nullptr);
    ASSERT_EQ(script->errors(), 0);

    nw::Vector<nw::smalls::Value> args;
    auto creature_value = nw::smalls::Value::make_object(cre->handle());
    creature_value.type_id = rt.object_subtype_for_tag(cre->handle().type);
    args.push_back(creature_value);

    auto result = rt.execute_script(script, "main", args);
    ASSERT_TRUE(result.ok()) << result.error_message;
    EXPECT_EQ(result.value.data.ival, 5); // 3 + (14 - 10) / 2 = 5

    nw::kernel::objects().destroy(cre->handle());
}

TEST_F(SmallsEngineIntegration, PropsetScript_SkillRankFromPropset)
{
    auto& rt = nw::kernel::runtime();

    auto* cre = nw::kernel::objects().make<nw::Creature>();
    ASSERT_NE(cre, nullptr);

    rt.free_object_propsets(cre->handle());
    rt.init_object_propsets(cre->handle());

    nw::smalls::Value stats_ref;
    const nw::smalls::StructDef* stats_def = nullptr;
    ASSERT_NO_FATAL_FAILURE(require_propset(rt, cre->handle(),
        "nwn1.propsets.CreatureStats", stats_ref, stats_def));
    ASSERT_NO_FATAL_FAILURE(write_propset_int_array(rt, stats_ref, stats_def,
        "skills", {7}));

    std::string_view source = R"(
        import nwn1.creature as NC;
        from nwn1.constants import { skill_animal_empathy };

        fn main(target: Creature): int {
            return NC.get_skill_rank(target, skill_animal_empathy);
        }
    )";

    auto* script = rt.load_module_from_source("test.propset_script_skill_rank", source);
    ASSERT_NE(script, nullptr);
    ASSERT_EQ(script->errors(), 0);

    nw::Vector<nw::smalls::Value> args;
    auto creature_value = nw::smalls::Value::make_object(cre->handle());
    creature_value.type_id = rt.object_subtype_for_tag(cre->handle().type);
    args.push_back(creature_value);

    auto result = rt.execute_script(script, "main", args);
    ASSERT_TRUE(result.ok()) << result.error_message;
    EXPECT_EQ(result.value.data.ival, 7);

    nw::kernel::objects().destroy(cre->handle());
}

TEST_F(SmallsEngineIntegration, PropsetScript_CreatureProgressionFromPropsets)
{
    auto& rt = nw::kernel::runtime();

    auto* cre = nw::kernel::objects().make<nw::Creature>();
    ASSERT_NE(cre, nullptr);

    rt.free_object_propsets(cre->handle());
    rt.init_object_propsets(cre->handle());

    nw::smalls::Value levels_ref;
    const nw::smalls::StructDef* levels_def = nullptr;
    ASSERT_NO_FATAL_FAILURE(require_propset(rt, cre->handle(),
        "nwn1.propsets.CreatureLevels", levels_ref, levels_def));
    for (size_t i = 0; i < 8; ++i) {
        ASSERT_NO_FATAL_FAILURE(write_propset_int_element(rt, levels_ref, levels_def,
            "classes", i, -1));
        ASSERT_NO_FATAL_FAILURE(write_propset_int_element(rt, levels_ref, levels_def,
            "class_levels", i, 0));
    }
    ASSERT_NO_FATAL_FAILURE(write_propset_int_element(rt, levels_ref, levels_def,
        "classes", 0, *nw::Class::make(4)));
    ASSERT_NO_FATAL_FAILURE(write_propset_int_element(rt, levels_ref, levels_def,
        "class_levels", 0, 3));
    ASSERT_NO_FATAL_FAILURE(write_propset_int_element(rt, levels_ref, levels_def,
        "classes", 1, *nw::Class::make(8)));
    ASSERT_NO_FATAL_FAILURE(write_propset_int_element(rt, levels_ref, levels_def,
        "class_levels", 1, 2));

    nw::smalls::Value stats_ref;
    const nw::smalls::StructDef* stats_def = nullptr;
    ASSERT_NO_FATAL_FAILURE(require_propset(rt, cre->handle(),
        "nwn1.propsets.CreatureStats", stats_ref, stats_def));
    ASSERT_NO_FATAL_FAILURE(write_propset_int_array(rt, stats_ref, stats_def,
        "feats", {*nw::Feat::make(754), *nw::Feat::make(754), *nw::Feat::make(757)}));

    std::string_view source = R"(
        import nwn1.creature_state as Cre;
        from core.types import { Class, Feat };
        from nwn1.constants import { class_type_fighter, class_type_rogue, class_type_wizard };

        fn main(target: Creature): int {
            if (Cre.get_total_levels(target) != 5) { return 10; }
            if (Cre.get_class_count(target) != 2) { return 11; }
            if (Cre.get_level_by_class(target, class_type_fighter) != 3) { return 12; }
            if (Cre.get_level_by_class(target, class_type_rogue) != 2) { return 13; }
            if (Cre.get_level_by_class(target, class_type_wizard) != 0) { return 14; }
            if (Cre.get_class_at(target, 0) != class_type_fighter) { return 15; }
            if (Cre.get_class_levels_at(target, 1) != 2) { return 16; }
            if (Cre.get_class_at(target, 2) != Class(-1)) { return 17; }
            if (Cre.get_class_levels_at(target, 2) != 0) { return 18; }

            if (!Cre.has_feat(target, Feat(754))) { return 20; }
            if (Cre.has_feat(target, Feat(755))) { return 21; }
            if (Cre.highest_feat_in_range(target, Feat(754), Feat(763)) != Feat(757)) {
                return 22;
            }
            if (Cre.count_feats_in_range(target, Feat(754), Feat(763)) != 2) {
                return 23;
            }
            if (Cre.highest_feat_in_range(target, Feat(755), Feat(756)) != Feat(-1)) {
                return 24;
            }
            if (Cre.progression_version(target) <= 0) { return 25; }

            return 1;
        }
    )";

    auto* script = rt.load_module_from_source("test.propset_script_creature_progression", source);
    ASSERT_NE(script, nullptr);
    ASSERT_EQ(script->errors(), 0);

    nw::Vector<nw::smalls::Value> args;
    auto creature_value = nw::smalls::Value::make_object(cre->handle());
    creature_value.type_id = rt.object_subtype_for_tag(cre->handle().type);
    args.push_back(creature_value);

    auto result = rt.execute_script(script, "main", args);
    ASSERT_TRUE(result.ok()) << result.error_message;
    EXPECT_EQ(result.value.data.ival, 1);

    nw::kernel::objects().destroy(cre->handle());
}

TEST_F(SmallsEngineIntegration, LoadConfigIntrinsicBuildsClassArray)
{
    auto& rt = nw::kernel::runtime();
    rt.add_module_path(fs::path("stdlib/nwn1"));

    std::string_view source = R"(
        import core.array as arr;
        import nwn1.rules as R;

        fn main(): int {
            var classes = load_config!(R.ClassEntry)("nwn1.data.classes");
            if (arr.len(classes) == 0) { return -1; }
            var barb = arr.get(classes, 0);
            var fighter = arr.get(classes, 4);
            if (barb.hit_die != 12) { return -2; }
            if (fighter.hit_die != 10) { return -3; }
            if (fighter.spellcaster) { return -4; }
            return 1;
        }
    )";

    auto* script = rt.load_module_from_source("test.load_config_classes", source);
    ASSERT_NE(script, nullptr);
    ASSERT_EQ(script->errors(), 0) << "Script has errors";

    auto result = rt.execute_script(script, "main", {});
    ASSERT_TRUE(result.ok()) << result.error_message;
    EXPECT_EQ(result.value.data.ival, 1);
}

TEST_F(SmallsEngineIntegration, MalformedStructuredRowsRemainHolesWithoutFailingCaller)
{
    auto& rt = nw::kernel::runtime();
    rt.add_module_path(fs::path("stdlib/nwn1"));

    constexpr std::string_view spec_source = R"json({
        "source": {
            "kind": "twoda",
            "resource": "data_spec_rows",
            "valid_when": { "column": "LABEL", "on_missing": "omit_row" }
        },
        "output": {
            "config_path": "test.data.malformed_appearance",
            "entry_type": "nwn1.rules.AppearanceDefinition",
            "fields": [
                { "target": "id", "value": { "kind": "row_index" } }
            ],
            "field_groups": [
                {
                    "target": "info",
                    "owner": "native",
                    "type": "core.creature.AppearanceInfo",
                    "fields": [
                        {
                            "target": "id",
                            "value": { "kind": "row_index" }
                        },
                        {
                            "target": "model_type",
                            "value": {
                                "kind": "enum",
                                "column": "KIND",
                                "values": { "P": 0, "F": 2 }
                            }
                        }
                    ]
                }
            ]
        }
    })json";

    nw::smalls::DataSpec spec;
    nw::Vector<nw::smalls::DataDiagnostic> diagnostics;
    ASSERT_TRUE(nw::smalls::parse_data_spec(
        spec_source, "test/data_specs/malformed_appearance.json", spec, diagnostics));
    ASSERT_TRUE(diagnostics.empty());
    nw::String registration_diagnostic;
    ASSERT_TRUE(rt.register_data_spec(std::move(spec), registration_diagnostic))
        << registration_diagnostic;

    auto* script = rt.load_module_from_source("test.malformed_config_is_recoverable", R"(
        import core.array as Array;
        import nwn1.rules as Rules;

        fn main(): bool {
            var first = load_config!(Rules.AppearanceDefinition)(
                "test.data.malformed_appearance");
            var cached = load_config!(Rules.AppearanceDefinition)(
                "test.data.malformed_appearance");
            if (Array.len(first) != 3 || Array.len(cached) != 3) {
                return false;
            }
            var malformed = Array.get(first, 0);
            var valid_a = Array.get(first, 1);
            var valid_b = Array.get(first, 2);
            return malformed.id == -1
                && valid_a.id == 1 && valid_a.info.id == 1
                && valid_a.info.model_type == 2
                && valid_b.id == 2 && valid_b.info.id == 2
                && valid_b.info.model_type == 0;
        }
    )");
    ASSERT_NE(script, nullptr);
    ASSERT_EQ(script->errors(), 0) << "Script has errors";

    const auto result = rt.execute_script(script, "main", {});
    ASSERT_TRUE(result.ok()) << result.error_message;
    EXPECT_TRUE(result.value.data.bval);
    EXPECT_GT(rt.data_spec_retained_vm_bytes(
                  "test.data.malformed_appearance"),
        0u);
}

TEST_F(SmallsEngineIntegration, MissingStructuredSourceReturnsEmptyArrayWithoutFailingCaller)
{
    auto& rt = nw::kernel::runtime();
    rt.add_module_path(fs::path("stdlib/nwn1"));

    constexpr std::string_view spec_source = R"json({
        "source": { "kind": "twoda", "resource": "does_not_exist" },
        "output": {
            "config_path": "test.data.missing_source",
            "entry_type": "nwn1.rules.AppearanceDefinition",
            "fields": [
                { "target": "id", "value": { "kind": "row_index" } }
            ]
        }
    })json";

    nw::smalls::DataSpec spec;
    nw::Vector<nw::smalls::DataDiagnostic> diagnostics;
    ASSERT_TRUE(nw::smalls::parse_data_spec(
        spec_source, "test/data_specs/missing_source.json", spec, diagnostics));
    ASSERT_TRUE(diagnostics.empty());
    nw::String registration_diagnostic;
    ASSERT_TRUE(rt.register_data_spec(std::move(spec), registration_diagnostic))
        << registration_diagnostic;

    auto* script = rt.load_module_from_source("test.missing_config_source", R"(
        import core.array as Array;
        import nwn1.rules as Rules;

        fn main(): bool {
            var first = load_config!(Rules.AppearanceDefinition)(
                "test.data.missing_source");
            var cached = load_config!(Rules.AppearanceDefinition)(
                "test.data.missing_source");
            return Array.len(first) == 0 && Array.len(cached) == 0;
        }
    )");
    ASSERT_NE(script, nullptr);
    ASSERT_EQ(script->errors(), 0) << "Script has errors";

    const auto result = rt.execute_script(script, "main", {});
    ASSERT_TRUE(result.ok()) << result.error_message;
    EXPECT_TRUE(result.value.data.bval);
    EXPECT_GT(rt.data_spec_retained_vm_bytes("test.data.missing_source"), 0u);
}

TEST_F(SmallsEngineIntegration, Nwn1ClassSaveBonusUsesSmallsConfig)
{
    auto& rt = nw::kernel::runtime();

    std::string_view source = R"(
        from nwn1.constants import {
            class_type_invalid,
            class_type_rogue,
            saving_throw_fort,
            saving_throw_reflex,
            saving_throw_will
        };
        import nwn1.classes as Classes;

        fn main(): int {
            if (Classes.save_bonus(class_type_rogue, 16, saving_throw_fort) != 5) { return 0; }
            if (Classes.save_bonus(class_type_rogue, 16, saving_throw_reflex) != 10) { return 0; }
            if (Classes.save_bonus(class_type_rogue, 16, saving_throw_will) != 5) { return 0; }
            if (Classes.save_bonus(class_type_rogue, 90, saving_throw_fort) != 0) { return 0; }
            if (Classes.save_bonus(class_type_invalid, 10, saving_throw_fort) != 0) { return 0; }
            return 1;
        }
    )";

    auto* script = rt.load_module_from_source("test.nwn1_class_save_bonus", source);
    ASSERT_NE(script, nullptr);
    ASSERT_EQ(script->errors(), 0) << "Script has errors";

    auto result = rt.execute_script(script, "main", {});
    ASSERT_TRUE(result.ok()) << result.error_message;
    EXPECT_EQ(result.value.data.ival, 1);
}

TEST_F(SmallsEngineIntegration, Nwn1CreatureCasterLevelUsesClassSpellgainConfig)
{
    auto& rt = nw::kernel::runtime();

    auto* creature = nw::kernel::objects().load_file<nw::Creature>("test_data/user/development/wizard_pm.utc");
    ASSERT_NE(creature, nullptr);

    std::string_view source = R"(
        from nwn1.constants import { class_type_assassin, class_type_wizard };
        import nwn1.creature as C;

        fn main(target: Creature): int {
            if (C.get_caster_level(target, class_type_wizard) != 18) { return 0; }
            if (C.get_caster_level(target, class_type_assassin) != 0) { return 0; }
            return 1;
        }
    )";

    auto* script = rt.load_module_from_source("test.nwn1_creature_caster_level", source);
    ASSERT_NE(script, nullptr);
    ASSERT_EQ(script->errors(), 0) << "Script has errors";

    nw::Vector<nw::smalls::Value> args;
    auto creature_value = nw::smalls::Value::make_object(creature->handle());
    creature_value.type_id = rt.object_subtype_for_tag(creature->handle().type);
    args.push_back(creature_value);

    auto result = rt.execute_script(script, "main", args);
    ASSERT_TRUE(result.ok()) << result.error_message;
    EXPECT_EQ(result.value.data.ival, 1);

    nw::kernel::objects().destroy(creature->handle());
}

TEST_F(SmallsEngineIntegration, Nwn1CreatureAvailableSpellUsesCountsLoadoutRows)
{
    auto& rt = nw::kernel::runtime();

    auto* creature = nw::kernel::objects().load_file<nw::Creature>("test_data/user/development/spell_test_2.utc");
    ASSERT_NE(creature, nullptr);

    std::string_view source = R"(
        from core.types import { Spell };
        from nwn1.constants import { class_type_cleric, class_type_fighter };
        import nwn1.creature as C;

        fn main(target: Creature): int {
            var hammer = Spell(76);
            if (C.get_available_spell_uses(target, class_type_cleric, hammer, 4, 255) != 3) {
                return 0;
            }
            if (C.get_available_spell_uses(target, class_type_cleric, hammer, 5, 255) != 0) {
                return 0;
            }
            if (C.get_available_spell_uses(target, class_type_fighter, hammer, 4, 255) != 0) {
                return 0;
            }
            return 1;
        }
    )";

    auto* script = rt.load_module_from_source("test.nwn1_creature_available_spell_uses", source);
    ASSERT_NE(script, nullptr);
    ASSERT_EQ(script->errors(), 0) << "Script has errors";

    nw::Vector<nw::smalls::Value> args;
    auto creature_value = nw::smalls::Value::make_object(creature->handle());
    creature_value.type_id = rt.object_subtype_for_tag(creature->handle().type);
    args.push_back(creature_value);

    auto result = rt.execute_script(script, "main", args);
    ASSERT_TRUE(result.ok()) << result.error_message;
    EXPECT_EQ(result.value.data.ival, 1);

    nw::kernel::objects().destroy(creature->handle());
}

TEST_F(SmallsEngineIntegration, Nwn1CreatureKnowsSpellUsesSmallsClassSpellConfig)
{
    auto& rt = nw::kernel::runtime();

    auto* creature = nw::kernel::objects().load_file<nw::Creature>("test_data/user/development/spell_test_2.utc");
    ASSERT_NE(creature, nullptr);
    remove_known_spell_from_script(creature, nw::Class::make(9), nw::Spell::make(39));

    std::string_view source = R"(
        from core.types import { Spell };
        from nwn1.constants import { class_type_cleric, class_type_fighter, class_type_sorcerer };
        import nwn1.classes as Classes;
        import nwn1.creature as C;

        fn main(target: Creature): int {
            var acid_fog = Spell(0);
            var delayed_blast_fireball = Spell(39);
            var hammer = Spell(76);
            var mordenkainens_sword = Spell(123);

            if (!Classes.spellbook_restricted(class_type_sorcerer)) { return 2; }
            if (Classes.spellbook_restricted(class_type_cleric)) { return 3; }
            if (Classes.spell_level(class_type_sorcerer, acid_fog) != 6) { return 4; }
            if (Classes.spell_level(class_type_cleric, hammer) != 4) { return 5; }
            if (Classes.spell_level(class_type_fighter, hammer) != -1) { return 6; }
            if (Classes.spells_gained(class_type_sorcerer, 11, 0) != 6) { return 11; }
            if (Classes.spells_known(class_type_sorcerer, 10, 5) != 1) { return 12; }
            if (Classes.spells_gained(class_type_fighter, 1, 0) != 0) { return 13; }
            if (Classes.spells_known(class_type_sorcerer, 0, 0) != 0) { return 14; }
            if (Classes.spells_known(class_type_sorcerer, 61, 0) != 0) { return 15; }
            if (Classes.spells_known(class_type_sorcerer, 1, 10) != 0) { return 16; }
            if (C.compute_total_spell_slots(target, class_type_sorcerer, 7) != 7) { return 17; }
            if (C.get_available_spell_slots(target, class_type_sorcerer, 7) != 7) { return 18; }

            if (!C.get_knows_spell(target, class_type_sorcerer, mordenkainens_sword)) { return 7; }
            if (C.get_knows_spell(target, class_type_sorcerer, delayed_blast_fireball)) { return 8; }
            if (!C.get_knows_spell(target, class_type_cleric, hammer)) { return 9; }
            if (C.get_knows_spell(target, class_type_fighter, hammer)) { return 10; }
            return 1;
        }
    )";

    auto* script = rt.load_module_from_source("test.nwn1_creature_knows_spell", source);
    ASSERT_NE(script, nullptr);
    ASSERT_EQ(script->errors(), 0) << "Script has errors";

    nw::Vector<nw::smalls::Value> args;
    auto creature_value = nw::smalls::Value::make_object(creature->handle());
    creature_value.type_id = rt.object_subtype_for_tag(creature->handle().type);
    args.push_back(creature_value);

    auto result = rt.execute_script(script, "main", args);
    ASSERT_TRUE(result.ok()) << result.error_message;
    EXPECT_EQ(result.value.data.ival, 1);

    nw::kernel::objects().destroy(creature->handle());
}

TEST_F(SmallsEngineIntegration, Nwn1MetamagicEffectiveSpellLevelUsesSmallsConfig)
{
    auto& rt = nw::kernel::runtime();

    std::string_view source = R"(
        from core.types import { Spell };
        from nwn1.constants import { class_type_wizard };
        import nwn1.metamagic as Meta;

        fn main(): int {
            var fireball = Spell(58);

            if (Meta.row_for_code(Meta.metamagic_quicken) != Meta.metamagic_row_quicken) { return 2; }
            if (Meta.level_adjustment(Meta.metamagic_quicken) != 4) { return 3; }
            if (Meta.level_adjustment(Meta.metamagic_any) != 0) { return 4; }
            if (Meta.effective_spell_level(class_type_wizard, fireball, Meta.metamagic_none) != 3) { return 5; }
            if (Meta.effective_spell_level(class_type_wizard, fireball, Meta.metamagic_quicken) != 7) { return 6; }
            if (Meta.effective_spell_level(class_type_wizard, fireball, 64) != -1) { return 7; }
            return 1;
        }
    )";

    auto* script = rt.load_module_from_source("test.nwn1_metamagic_effective_spell_level", source);
    ASSERT_NE(script, nullptr);
    ASSERT_EQ(script->errors(), 0) << "Script has errors";

    auto result = rt.execute_script(script, "main", {});
    ASSERT_TRUE(result.ok()) << result.error_message;
    EXPECT_EQ(result.value.data.ival, 1);
}

TEST_F(SmallsEngineIntegration, LoadConfigIntrinsicCachesResult)
{
    auto& rt = nw::kernel::runtime();
    rt.add_module_path(fs::path("stdlib/nwn1"));

    std::string_view source = R"(
        import core.array as arr;
        import nwn1.rules as R;

        fn main(): int {
            var a = load_config!(R.ClassEntry)("nwn1.data.classes");
            var b = load_config!(R.ClassEntry)("nwn1.data.classes");
            if (arr.len(a) != arr.len(b)) { return -1; }
            return 1;
        }
    )";

    auto* script = rt.load_module_from_source("test.load_config_cache", source);
    ASSERT_NE(script, nullptr);
    ASSERT_EQ(script->errors(), 0) << "Script has errors";

    auto result = rt.execute_script(script, "main", {});
    ASSERT_TRUE(result.ok()) << result.error_message;
    EXPECT_EQ(result.value.data.ival, 1);
}

TEST_F(SmallsEngineIntegration, LoadConfigIntrinsicFeatEntry)
{
    auto& rt = nw::kernel::runtime();
    rt.add_module_path(fs::path("stdlib/nwn1"));

    std::string_view source = R"(
        import core.array as arr;
        import nwn1.rules as R;

        fn main(): int {
            var feats = load_config!(R.FeatEntry)("nwn1.data.feats");
            if (arr.len(feats) == 0) { return -1; }
            var dodge = arr.get(feats, 10);
            if (dodge.id != 10) { return -2; }
            if (dodge.passive) { return -3; }
            if (dodge.min_dex != 13) { return -4; }
            if (dodge.min_str != 0 || dodge.min_con != 0) { return -5; }
            if (dodge.prereq_feat1 != -1 || dodge.prereq_feat2 != -1) { return -6; }
            var mobility = arr.get(feats, 26);
            if (mobility.prereq_feat1 != 10) { return -7; }
            if (mobility.min_dex != 13) { return -8; }
            var bard_song = arr.get(feats, 257);
            if (bard_song.max_cr != 20.0) { return -9; }
            if (bard_song.cr_value != 0.5) { return -10; }
            return 1;
        }
    )";

    auto* script = rt.load_module_from_source("test.load_config_feats", source);
    ASSERT_NE(script, nullptr);
    ASSERT_EQ(script->errors(), 0) << "Script has errors";

    auto result = rt.execute_script(script, "main", {});
    ASSERT_TRUE(result.ok()) << result.error_message;
    EXPECT_EQ(result.value.data.ival, 1);
}

TEST_F(SmallsEngineIntegration, LoadConfigIntrinsicProgressionTables)
{
    auto& rt = nw::kernel::runtime();
    rt.add_module_path(fs::path("stdlib/nwn1"));

    std::string_view source = R"(
        import core.array as arr;
        import nwn1.fractional_cr as FractionalCr;
        import nwn1.rules as R;

        fn main(): int {
            var fractional = load_config!(R.FractionalChallengeRatingEntry)("nwn1.data.fractionalcr");
            if (arr.len(fractional) == 0) { return -1; }
            var rounded = FractionalCr.resolve(0.5);
            if (rounded <= 0.0 || rounded > 1.0) { return -2; }
            return 1;
        }
    )";

    auto* script = rt.load_module_from_source("test.load_config_progression_tables", source);
    ASSERT_NE(script, nullptr);
    ASSERT_EQ(script->errors(), 0) << "Script has errors";

    auto result = rt.execute_script(script, "main", {});
    ASSERT_TRUE(result.ok()) << result.error_message;
    EXPECT_EQ(result.value.data.ival, 1);
}

TEST_F(SmallsEngineIntegration, CreatureBaseMoveRatesAreProfileRules)
{
    auto& rt = nw::kernel::runtime();
    rt.add_module_path(fs::path("stdlib/nwn1"));

    std::string_view source = R"(
        import nwn1.creature_speeds as CreatureSpeeds;

        fn main(): bool {
            return CreatureSpeeds.get_base_moverate(0) == 2.0
                && CreatureSpeeds.get_base_moverate(1) == 0.0
                && CreatureSpeeds.get_base_moverate(2) == 0.75
                && CreatureSpeeds.get_base_moverate(3) == 1.25
                && CreatureSpeeds.get_base_moverate(4) == 1.75
                && CreatureSpeeds.get_base_moverate(5) == 2.25
                && CreatureSpeeds.get_base_moverate(6) == 2.75
                && CreatureSpeeds.get_base_moverate(7) == 0.0
                && CreatureSpeeds.get_base_moverate(8) == 5.5
                && CreatureSpeeds.get_base_moverate(-1) == 0.0
                && CreatureSpeeds.get_base_moverate(9) == 0.0;
        }
    )";

    auto* script = rt.load_module_from_source("test.creature_base_move_rates", source);
    ASSERT_NE(script, nullptr);
    ASSERT_EQ(script->errors(), 0) << "Script has errors";

    const auto result = rt.execute_script(script, "main", {});
    ASSERT_TRUE(result.ok()) << result.error_message;
    EXPECT_TRUE(result.value.data.bval);
}

TEST_F(SmallsEngineIntegration, CreatureMovementRateIsPushedToNativeSpatialState)
{
    auto* creature = nw::kernel::objects().load_file<nw::Creature>(
        "test_data/user/development/pl_agent_001.utc");
    ASSERT_NE(creature, nullptr);

    auto& components = nw::kernel::objects().components();
    const auto* spatial = components.find_spatial(creature->handle());
    ASSERT_NE(spatial, nullptr);
    EXPECT_FLOAT_EQ(spatial->movement_rate, 1.75f);

    auto& rt = nw::kernel::runtime();
    std::string_view source = R"(
        import core.creature as NativeCreature;
        import nwn1.creature as C;
        from nwn1.propsets import { CreatureLevels };

        fn set_fast(creature: Creature): bool {
            var levels = get_propset!(CreatureLevels)(creature);
            levels.walkrate = 5;
            return C.update_movement_rate(creature)
                && C.get_base_moverate(creature) == 2.25
                && !NativeCreature.set_movement_rate(creature, -1.0);
        }
    )";

    auto* script = rt.load_module_from_source(
        "test.creature_movement_rate_push", source);
    ASSERT_NE(script, nullptr);
    ASSERT_EQ(script->errors(), 0) << "Script has errors";

    const auto result = rt.execute_script(script, "set_fast",
        {nw::smalls::Value::make_object(creature->handle())});
    ASSERT_TRUE(result.ok()) << result.error_message;
    EXPECT_TRUE(result.value.data.bval);

    spatial = components.find_spatial(creature->handle());
    ASSERT_NE(spatial, nullptr);
    EXPECT_FLOAT_EQ(spatial->movement_rate, 2.25f);
    EXPECT_FALSE(components.set_movement_rate(creature->handle(),
        std::numeric_limits<float>::quiet_NaN()));
    EXPECT_FLOAT_EQ(spatial->movement_rate, 2.25f);

    nw::kernel::objects().destroy(creature->handle());
}

TEST_F(SmallsEngineIntegration, Nwn1FeatRequirementsUseSmallsConfig)
{
    auto mod = nw::kernel::load_module("test_data/user/modules/DockerDemo.mod");
    ASSERT_TRUE(mod);

    auto* creature = nw::kernel::objects().load_file<nw::Creature>(
        "test_data/user/development/pl_agent_001.utc");
    ASSERT_NE(creature, nullptr);

    auto& rt = nw::kernel::runtime();
    rt.add_module_path(fs::path("stdlib/nwn1"));

    std::string_view source = R"(
        import core.array as arr;
        import nwn1.constants as Const;
        import nwn1.feats as Feats;
        import nwn1.init as Init;
        from nwn1.propsets import { CreatureCombat, CreatureStats };

        fn main(creature: Creature): int {
            Init.init();

            var stats = get_propset!(CreatureStats)(creature);
            var combat = get_propset!(CreatureCombat)(creature);
            stats.abilities[Const.ability_dexterity as int] = 1;
            combat.ability_cache_valid = false;
            arr.clear(stats.feats);
            if (Feats.can_take_feat(creature, Const.Feat(10))) { return -1; }

            stats.abilities[Const.ability_dexterity as int] = 13;
            combat.ability_cache_valid = false;
            if (!Feats.can_take_feat(creature, Const.Feat(10))) { return -2; }
            if (Feats.can_take_feat(creature, Const.Feat(26))) { return -3; }

            arr.clear(stats.feats);
            arr.push(stats.feats, 10);
            if (!Feats.can_take_feat(creature, Const.Feat(26))) { return -4; }
            if (Feats.can_take_feat(creature, Const.Feat(10))) { return -5; }
            return 1;
        }
    )";

    auto* script = rt.load_module_from_source("test.nwn1_feat_requirements", source);
    ASSERT_NE(script, nullptr);
    ASSERT_EQ(script->errors(), 0) << "Script has errors";

    auto result = rt.execute_script(script, "main", {nw::smalls::Value::make_object(creature->handle())});
    ASSERT_TRUE(result.ok()) << result.error_message;
    EXPECT_EQ(result.value.data.ival, 1);
}

TEST_F(SmallsEngineIntegration, CanonicalBaseItemDefinitionBuildsRuntimeProjections)
{
    auto& rt = nw::kernel::runtime();
    rt.add_module_path(fs::path("stdlib/nwn1"));

    std::string_view source = R"(
        import core.array as Array;
        import core.item as Item;
        import core.types as T;
        import nwn1.baseitems as B;
        import nwn1.requirements as Requirements;

        fn main(base_item: int, expected_ranged: int, expected_model_type: int): int {
            if (B.count() <= base_item) { return -1; }
            var base_item_type = Item.BaseItemType(base_item);
            if (!B.exists(base_item_type)) { return -2; }
            var info = B.get_info(base_item_type);
            var rules = B.get_rules(base_item_type);
            if ((rules.ranged ? 1 : 0) != expected_ranged) { return -4; }
            if (rules.damage_num <= 0 || rules.damage_die <= 0) { return -5; }
            if (info.model_type != expected_model_type) { return -6; }
            if (T.resref_to_string(info.item_class) != "wswss") { return -7; }
            if (T.resref_to_string(info.default_model) != "it_bag") { return -8; }
            if (T.resref_to_string(info.default_icon) != "iwswss") { return -11; }
            if (Array.len(rules.requirements) != 2) { return -12; }
            var requirement0 = Array.get(rules.requirements, 0);
            var requirement1 = Array.get(rules.requirements, 1);
            if (requirement0.req_type != Requirements.req_type_feat
                || requirement0.subtype != 45
                || requirement0.match != Requirements.qualifier_match_eq
                || requirement0.value != 1) { return -13; }
            if (requirement1.req_type != Requirements.req_type_feat
                || requirement1.subtype != 50
                || requirement1.match != Requirements.qualifier_match_eq
                || requirement1.value != 1) { return -14; }
            if (info.inventory_width <= 0 || info.inventory_height <= 0) { return -15; }
            if (info.equipable_slots == 0) { return -16; }
            if (rules.base_cost <= 0) { return -17; }
            if (info.stack_size <= 0) { return -18; }
            if (rules.cost_multiplier <= 0.0) { return -19; }
            if (info.rotate_on_ground != 1) { return -20; }
            return 1;
        }
    )";

    auto* script = rt.load_module_from_source("test.canonical_baseitems", source);
    ASSERT_NE(script, nullptr);
    ASSERT_EQ(script->errors(), 0) << "Script has errors";

    const auto definition_type = rt.type_id("nwn1.rules.BaseItemDefinition", false);
    const auto info_type = rt.type_id("core.item.BaseItemInfo", false);
    const auto rules_type = rt.type_id("nwn1.rules.BaseItemRules", false);
    ASSERT_NE(definition_type, nw::smalls::invalid_type_id);
    ASSERT_NE(info_type, nw::smalls::invalid_type_id);
    ASSERT_NE(rules_type, nw::smalls::invalid_type_id);
    ASSERT_NE(rt.get_struct_def(definition_type), nullptr);
    ASSERT_NE(rt.get_struct_def(info_type), nullptr);
    ASSERT_NE(rt.get_struct_def(rules_type), nullptr);
    EXPECT_TRUE(rt.get_struct_def(definition_type)->is_value_type);
    EXPECT_TRUE(rt.get_struct_def(info_type)->is_value_type);
    EXPECT_TRUE(rt.get_struct_def(rules_type)->is_value_type);

    nw::Vector<nw::smalls::Value> args;
    args.push_back(nw::smalls::Value::make_int(*nw::BaseItem::make(0)));
    args.push_back(nw::smalls::Value::make_int(0));
    args.push_back(nw::smalls::Value::make_int(static_cast<int32_t>(nw::ItemModelType::composite)));

    auto result = rt.execute_script(script, "main", args);
    ASSERT_TRUE(result.ok()) << result.error_message;
    EXPECT_EQ(result.value.data.ival, 1);

    const auto* native_info = nw::kernel::rules().baseitems.get(
        nw::BaseItem::make(*nw::BaseItem::make(0)));
    ASSERT_NE(native_info, nullptr);
    EXPECT_EQ(native_info->label, "shortsword");
    EXPECT_EQ(native_info->model_type, nw::ItemModelType::composite);
    EXPECT_EQ(native_info->item_property_column, 0);
    EXPECT_EQ(native_info->rotate_on_ground, 1);
    EXPECT_EQ(nw::kernel::rules().baseitems.get(nw::BaseItem::make(17))->rotate_on_ground, 0);
    EXPECT_EQ(nw::kernel::rules().baseitems.get(nw::BaseItem::make(6))->rotate_on_ground, 2);
}

TEST_F(SmallsEngineIntegration, InvalidBaseItemInfoPublicationPreservesNativeTable)
{
    auto& rt = nw::kernel::runtime();
    rt.add_module_path(fs::path("stdlib/nwn1"));

    const auto* before = nw::kernel::rules().baseitems.get(
        nw::BaseItem::make(*nw::BaseItem::make(0)));
    ASSERT_NE(before, nullptr);
    const auto before_label = before->label;

    std::string_view source = R"(
        import core.array as Array;
        from core.item import { BaseItemInfo, publish_baseitem_info };

        fn main(invalid_field: int): bool {
            var invalid: BaseItemInfo;
            invalid.label = "wrong-index";
            invalid.name = 0;
            invalid.model_type = 0;
            invalid.item_property_column = 0;
            invalid.inventory_width = 1;
            invalid.inventory_height = 1;
            invalid.equipable_slots = 0;
            invalid.stack_size = 1;

            if (invalid_field == 0) { invalid.model_type = 99; }
            elif (invalid_field == 1) { invalid.name = -2; }
            elif (invalid_field == 2) { invalid.item_property_column = -2; }
            elif (invalid_field == 3) { invalid.inventory_width = 11; }
            elif (invalid_field == 4) { invalid.inventory_height = 11; }
            elif (invalid_field == 5) { invalid.equipable_slots = -1; }
            elif (invalid_field == 6) { invalid.stack_size = 0; }
            elif (invalid_field == 7) { invalid.rotate_on_ground = -1; }
            else { invalid.rotate_on_ground = 3; }

            var entries: array!(BaseItemInfo) = {};
            Array.push(entries, invalid);
            return publish_baseitem_info(entries);
        }
    )";

    auto* script = rt.load_module_from_source(
        "test.invalid_baseitem_info_publication", source);
    ASSERT_NE(script, nullptr);
    ASSERT_EQ(script->errors(), 0) << "Script has errors";

    for (int32_t invalid_field = 0; invalid_field < 9; ++invalid_field) {
        auto result = rt.execute_script(script, "main",
            {nw::smalls::Value::make_int(invalid_field)});
        ASSERT_TRUE(result.ok()) << result.error_message;
        EXPECT_FALSE(result.value.data.bval);
    }

    const auto* after = nw::kernel::rules().baseitems.get(
        nw::BaseItem::make(*nw::BaseItem::make(0)));
    ASSERT_NE(after, nullptr);
    EXPECT_EQ(after->label, before_label);
}

TEST_F(SmallsEngineIntegration, EmptyBaseItemPublicationClearsOnlyBaseItemDomain)
{
    auto& rt = nw::kernel::runtime();
    rt.add_module_path(fs::path("stdlib/nwn1"));
    ASSERT_FALSE(nw::kernel::rules().baseitems.entries.empty());

    auto* script = rt.load_module_from_source(
        "test.empty_baseitem_info_publication", R"(
            import core.array as Array;
            from core.item import { BaseItemInfo, publish_baseitem_info };

            fn main(): bool {
                var empty: array!(BaseItemInfo) = {};
                return publish_baseitem_info(empty);
            }
        )");
    ASSERT_NE(script, nullptr);
    ASSERT_EQ(script->errors(), 0) << "Script has errors";

    const auto result = rt.execute_script(script, "main", {});
    ASSERT_TRUE(result.ok()) << result.error_message;
    EXPECT_TRUE(result.value.data.bval);
    EXPECT_TRUE(nw::kernel::rules().baseitems.entries.empty());
    EXPECT_FALSE(nw::kernel::rules().appearances.entries.empty());
}

TEST_F(SmallsEngineIntegration, Nwn1BaseItemRequirementsUseSmallsRules)
{
    auto& rt = nw::kernel::runtime();
    rt.add_module_path(fs::path("stdlib/nwn1"));

    auto* creature = nw::kernel::objects().load_file<nw::Creature>(
        "test_data/user/development/drorry.utc");
    ASSERT_NE(creature, nullptr);

    nw::smalls::Value stats_ref;
    const nw::smalls::StructDef* stats_def = nullptr;
    ASSERT_NO_FATAL_FAILURE(require_propset(rt, creature->handle(),
        "nwn1.propsets.CreatureStats", stats_ref, stats_def));

    std::string_view source = R"(
        from core.item import { BaseItemType };
        import nwn1.baseitems as BaseItems;

        fn main(target: Creature, base_item: int): int {
            return BaseItems.requirements_met(target, BaseItemType(base_item)) ? 1 : 0;
        }
    )";

    auto* script = rt.load_module_from_source("test.nwn1_baseitem_requirements", source);
    ASSERT_NE(script, nullptr);
    ASSERT_EQ(script->errors(), 0) << "Script has errors";

    auto run_check = [&](int base_item) {
        nw::Vector<nw::smalls::Value> args;
        auto creature_value = nw::smalls::Value::make_object(creature->handle());
        creature_value.type_id = rt.object_subtype_for_tag(creature->handle().type);
        args.push_back(creature_value);
        args.push_back(nw::smalls::Value::make_int(base_item));
        return rt.execute_script(script, "main", args);
    };

    // ReqFeat columns are alternative proficiencies: martial OR rogue for
    // shortswords, martial OR elf for longswords, one entry for battleaxes.
    const std::initializer_list<int32_t> feat_sets[]{{}, {45}, {50}, {256}, {46}, {48}, {49}, {51}, {45, 50}};
    for (const auto feats : feat_sets) {
        ASSERT_NO_FATAL_FAILURE(write_propset_int_array(rt, stats_ref, stats_def, "feats", feats));
        const auto has = [&](int feat) { return std::ranges::find(feats, feat) != feats.end(); };
        for (const int base_item : {0, 1, 2, 21, 50, -1}) {
            SCOPED_TRACE(base_item);
            SCOPED_TRACE(::testing::PrintToString(feats));
            const bool expected = base_item == 0 ? has(45) || has(50)
                : base_item == 1                 ? has(45) || has(256)
                : base_item == 2                 ? has(45)
                : base_item == 50                ? has(46) || has(48) || has(49) || has(50) || has(51)
                                                 : base_item == 21;
            const auto checked = run_check(base_item);
            ASSERT_TRUE(checked.ok()) << checked.error_message;
            EXPECT_EQ(checked.value.data.ival, expected ? 1 : 0);
        }
    }

    nw::kernel::objects().destroy(creature->handle());
}

// Regression for the weapon-category master-feat registration bug: before the
// fix, init.smalls only ever registered Weapon Focus/Specialization/Improved
// Critical/Overwhelming Critical/Devastating Critical/Weapon of Choice for
// BaseItemType(-1) (unarmed). mfeat.resolve() for a real weapon's base item
// silently returned 0 regardless of whether the creature had the matching
// feat. This drives the real per-base-item feat ids straight out of
// nwn1.baseitems (data-driven, not hardcoded), so it fails the same way the
// original bug did if nwn1.master_feats._ensure_weapon_category_feats()
// regresses.
TEST_F(SmallsEngineIntegration, Nwn1WeaponCategoryMasterFeatsResolveForRealWeapons)
{
    auto& rt = nw::kernel::runtime();
    rt.add_module_path(fs::path("stdlib/nwn1"));

    auto* creature = nw::kernel::objects().load_file<nw::Creature>(
        "test_data/user/development/drorry.utc");
    ASSERT_NE(creature, nullptr);

    nw::smalls::Value stats_ref;
    const nw::smalls::StructDef* stats_def = nullptr;
    ASSERT_NO_FATAL_FAILURE(require_propset(rt, creature->handle(),
        "nwn1.propsets.CreatureStats", stats_ref, stats_def));

    std::string_view source = R"(
        import nwn1.baseitems as BaseItems;
        import nwn1.master_feats as mfeat;
        import nwn1.constants as Const;

        fn feat_id(selector: int): int {
            if (selector == 0) { return BaseItems.weapon_focus_feat(Const.base_item_longsword); }
            if (selector == 1) { return BaseItems.weapon_specialization_feat(Const.base_item_longsword); }
            if (selector == 2) { return BaseItems.weapon_improved_critical_feat(Const.base_item_longsword); }
            if (selector == 3) { return BaseItems.epic_weapon_overwhelming_critical_feat(Const.base_item_longsword); }
            if (selector == 4) { return BaseItems.epic_weapon_devastating_critical_feat(Const.base_item_longsword); }
            return BaseItems.weapon_of_choice_feat(Const.base_item_longsword);
        }

        fn main(target: Creature, selector: int): int {
            if (selector == 0) { return mfeat.resolve(target, Const.mfeat_weapon_focus, Const.base_item_longsword); }
            if (selector == 1) { return mfeat.resolve(target, Const.mfeat_weapon_spec, Const.base_item_longsword); }
            if (selector == 2) { return mfeat.resolve(target, Const.mfeat_improved_crit, Const.base_item_longsword); }
            if (selector == 3) { return mfeat.resolve(target, Const.mfeat_overwhelming_crit, Const.base_item_longsword); }
            if (selector == 4) { return mfeat.resolve(target, Const.mfeat_devastating_crit, Const.base_item_longsword); }
            return mfeat.resolve(target, Const.mfeat_weapon_of_choice, Const.base_item_longsword);
        }
    )";

    auto* script = rt.load_module_from_source("test.nwn1_weapon_category_mfeat", source);
    ASSERT_NE(script, nullptr);
    ASSERT_EQ(script->errors(), 0) << "Script has errors";

    auto feat_id = [&](int selector) {
        nw::Vector<nw::smalls::Value> args;
        args.push_back(nw::smalls::Value::make_int(selector));
        const auto result = rt.execute_script(script, "feat_id", args);
        EXPECT_TRUE(result.ok()) << result.error_message;
        return result.value.data.ival;
    };

    auto resolve = [&](int selector) {
        nw::Vector<nw::smalls::Value> args;
        auto creature_value = nw::smalls::Value::make_object(creature->handle());
        creature_value.type_id = rt.object_subtype_for_tag(creature->handle().type);
        args.push_back(creature_value);
        args.push_back(nw::smalls::Value::make_int(selector));
        const auto result = rt.execute_script(script, "main", args);
        EXPECT_TRUE(result.ok()) << result.error_message;
        return result.value.data.ival;
    };

    // longsword's real per-base-item feat ids, so this proves the init.smalls
    // registration loop actually ran against baseitems.2da data, not just that
    // mfeat.resolve() returns a hardcoded value.
    const char* names[]{"weapon_focus", "weapon_spec", "improved_crit",
        "overwhelming_crit", "devastating_crit", "weapon_of_choice"};
    const int32_t expected_bonus[]{1, 2, 1, 1, 1, 1};

    for (int selector = 0; selector < 6; ++selector) {
        SCOPED_TRACE(names[selector]);
        const int feat = feat_id(selector);
        ASSERT_GE(feat, 0) << "longsword is expected to have a real feat for every weapon category";

        ASSERT_NO_FATAL_FAILURE(write_propset_int_array(rt, stats_ref, stats_def, "feats", {feat}));
        EXPECT_EQ(resolve(selector), expected_bonus[selector])
            << "creature has the matching feat; resolve() must return the category bonus for a real weapon";

        ASSERT_NO_FATAL_FAILURE(write_propset_int_array(rt, stats_ref, stats_def, "feats", {}));
        EXPECT_EQ(resolve(selector), 0)
            << "creature lacks the feat; resolve() must return 0";
    }

    nw::kernel::objects().destroy(creature->handle());
}

TEST_F(SmallsEngineIntegration, NativePlaceableAppearanceInfoAndSmallsRules)
{
    auto& rt = nw::kernel::runtime();
    rt.add_module_path(fs::path("stdlib/nwn1"));

    std::string_view source = R"(
        import core.types as T;
        import nwn1.placeables as P;

        fn main(): int {
            if (P.count() <= 109) { return -1; }
            var info = P.get_info(109);
            var rules = P.get_rules(109);
            if (info.id != 109) { return -2; }
            if (rules.id != 109) { return -3; }
            if (T.resref_to_string(info.model) != "plc_o01") { return -4; }
            if (info.string_ref < 0) { return -7; }
            if (rules.light_color != -1) { return -5; }
            if (!rules.static) { return -6; }

            return 1;
        }
    )";

    auto* script = rt.load_module_from_source("test.split_placeables", source);
    ASSERT_NE(script, nullptr);
    ASSERT_EQ(script->errors(), 0) << "Script has errors";

    const auto info_type = rt.type_id("core.placeable.PlaceableAppearanceInfo", false);
    const auto rules_type = rt.type_id("nwn1.rules.PlaceableRules", false);
    ASSERT_NE(info_type, nw::smalls::invalid_type_id);
    ASSERT_NE(rules_type, nw::smalls::invalid_type_id);
    ASSERT_NE(rt.get_struct_def(info_type), nullptr);
    ASSERT_NE(rt.get_struct_def(rules_type), nullptr);
    EXPECT_TRUE(rt.get_struct_def(info_type)->is_value_type);
    EXPECT_TRUE(rt.get_struct_def(rules_type)->is_value_type);

    auto result = rt.execute_script(script, "main", {});
    ASSERT_TRUE(result.ok()) << result.error_message;
    EXPECT_EQ(result.value.data.ival, 1);
}

TEST_F(SmallsEngineIntegration, ResidualNativePublishersAreTransactionalPerDomain)
{
    auto& rt = nw::kernel::runtime();
    const auto placeable_count = nw::kernel::rules().placeables.entries.size();
    const auto door_count = nw::kernel::rules().doortypes.entries.size();
    const auto wing_count = nw::kernel::rules().wingmodels.entries.size();
    ASSERT_GT(placeable_count, 0u);
    ASSERT_GT(door_count, 0u);
    ASSERT_GT(wing_count, 0u);

    auto* script = rt.load_module_from_source(
        "test.residual_native_publishers_transactional", R"(
            import core.array as Array;
            import core.creature as Creature;
            import core.door as Door;
            import core.placeable as Placeable;

            fn reject_placeables(): bool {
                var row: Placeable.PlaceableAppearanceInfo;
                row.id = 1;
                var rows: array!(Placeable.PlaceableAppearanceInfo) = {};
                Array.push(rows, row);
                return !Placeable.publish_placeable_info(rows);
            }

            fn reject_doors(): bool {
                var row: Door.DoorAppearanceInfo;
                row.id = 1;
                var rows: array!(Door.DoorAppearanceInfo) = {};
                Array.push(rows, row);
                return !Door.publish_door_type_info(rows);
            }

            fn reject_wings(): bool {
                var row: Creature.CreatureAccessoryModelInfo;
                row.id = 1;
                var rows: array!(Creature.CreatureAccessoryModelInfo) = {};
                Array.push(rows, row);
                return !Creature.publish_accessory_model_info(0, rows);
            }
        )");
    ASSERT_NE(script, nullptr);
    ASSERT_EQ(script->errors(), 0) << "Script has errors";

    for (const auto function : {
             "reject_placeables", "reject_doors", "reject_wings"}) {
        const auto result = rt.execute_script(script, function, {});
        ASSERT_TRUE(result.ok()) << result.error_message;
        EXPECT_TRUE(result.value.data.bval) << function;
    }

    EXPECT_EQ(nw::kernel::rules().placeables.entries.size(), placeable_count);
    EXPECT_EQ(nw::kernel::rules().doortypes.entries.size(), door_count);
    EXPECT_EQ(nw::kernel::rules().wingmodels.entries.size(), wing_count);
    EXPECT_FALSE(nw::kernel::rules().genericdoors.entries.empty());
    EXPECT_FALSE(nw::kernel::rules().tailmodels.entries.empty());
}

TEST_F(SmallsEngineIntegration, LoadConfigIntrinsicCloakModelEntry)
{
    auto& rt = nw::kernel::runtime();
    rt.add_module_path(fs::path("stdlib/nwn1"));

    std::string_view source = R"(
        import core.array as arr;
        import nwn1.rules as R;

        fn main(): int {
            var cloakmodels = load_config!(R.CloakModelEntry)("nwn1.data.cloakmodels");
            if (arr.len(cloakmodels) <= 1) { return -1; }

            var entry = arr.get(cloakmodels, 1);
            if (entry.id != 1) { return -2; }
            if (entry.model != 4) { return -3; }
            if (entry.icon < 0) { return -4; }

            return 1;
        }
    )";

    auto* script = rt.load_module_from_source("test.load_config_cloakmodels", source);
    ASSERT_NE(script, nullptr);
    ASSERT_EQ(script->errors(), 0) << "Script has errors";

    auto result = rt.execute_script(script, "main", {});
    ASSERT_TRUE(result.ok()) << result.error_message;
    EXPECT_EQ(result.value.data.ival, 1);
}

TEST_F(SmallsEngineIntegration, LoadConfigIntrinsicArmorEntry)
{
    auto& rt = nw::kernel::runtime();
    rt.add_module_path(fs::path("stdlib/nwn1"));

    std::string_view source = R"(
        import core.array as arr;
        import nwn1.rules as R;

        fn main(): int {
            var armor = load_config!(R.ArmorEntry)("nwn1.data.armor");
            if (arr.len(armor) <= 1) { return -1; }

            var entry = arr.get(armor, 1);
            if (entry.id != 1) { return -2; }
            if (entry.cost <= 0.0) { return -3; }

            return 1;
        }
    )";

    auto* script = rt.load_module_from_source("test.load_config_armor", source);
    ASSERT_NE(script, nullptr);
    ASSERT_EQ(script->errors(), 0) << "Script has errors";

    auto result = rt.execute_script(script, "main", {});
    ASSERT_TRUE(result.ok()) << result.error_message;
    EXPECT_EQ(result.value.data.ival, 1);
}

TEST_F(SmallsEngineIntegration, Nwn1MissingPerspaceUsesConfiguredLimitWithoutInventingCollision)
{
    auto& rt = nw::kernel::runtime();
    auto* script = rt.load_module_from_source("test.profile_clearance", R"(
        import nwn1.appearances as A;
        from core.creature import { AppearanceInfo };

        fn main(): int {
            var row: AppearanceInfo;
            row.navigation_radius = -1.0;
            row.collision_radius = -1.0;
            var missing = A.resolve_dimensions(row, 0.625);
            if (missing.navigation_radius != 0.625 || missing.navigation_margin != 0.0) { return -1; }
            if (missing.collision_radius != -1.0) { return -2; }
            row.navigation_radius = 0.3;
            var inherited = A.resolve_dimensions(row, 0.625);
            if (inherited.collision_radius != 0.3 || inherited.navigation_margin != 0.1) { return -3; }
            row.collision_radius = 0.0;
            var explicit_zero = A.resolve_dimensions(row, 0.625);
            if (explicit_zero.collision_radius != 0.0) { return -4; }
            return 1;
        }
    )");
    ASSERT_NE(script, nullptr);
    ASSERT_EQ(script->errors(), 0);
    const auto result = rt.execute_script(script, "main", {});
    ASSERT_TRUE(result.ok()) << result.error_message;
    EXPECT_EQ(result.value.data.ival, 1);
}

TEST_F(SmallsEngineIntegration, NativeAppearanceInfoAndSmallsRules)
{
    auto& rt = nw::kernel::runtime();
    rt.add_module_path(fs::path("stdlib/nwn1"));

    std::string_view source = R"(
        import core.types as T;
        import nwn1.appearances as A;
        import nwn1.creature as C;
        import nwn1.rules as R;

        fn main(bodak: int, human: int): int {
            if (A.count() <= bodak) { return -1; }

            var info = A.get_info(bodak);
            var rules = A.get_rules(bodak);
            if (info.id != bodak) { return -2; }
            if (T.resref_to_string(info.model) != "c_bodak") { return -4; }
            if (info.model_type != R.appearance_model_type_full) { return -5; }
            if (info.model_flags != 0) { return -22; }
            if (rules.size != 3) { return -6; }
            if (rules.movement_rate != 5) { return -7; }
            if (info.weapon_scale != 1.0) { return -8; }
            if (!info.has_arms) { return -9; }

            var resolved = C.resolve_creature_model(bodak);
            if (!resolved.valid) { return -10; }
            if (resolved.humanoid) { return -11; }
            if (T.resref_to_string(resolved.model) != "c_bodak") { return -12; }
            if (T.resref_to_string(resolved.race) != "c_bodak") { return -13; }
            if (!resolved.hand_item_visible) { return -14; }
            if (resolved.hand_item_scale != 1.0) { return -15; }
            if (resolved.hand_item_reason != C.appearance_hand_item_visible) { return -16; }

            var humanoid = C.resolve_creature_model(human);
            if (!humanoid.valid) { return -17; }
            if (!humanoid.humanoid) { return -18; }
            if (T.resref_to_string(humanoid.model) != "") { return -19; }
            if (T.resref_to_string(humanoid.race) != "h") { return -20; }
            if (humanoid.model_type != R.appearance_model_type_parts) { return -23; }
            if (humanoid.model_flags != R.appearance_model_flags_all) { return -24; }

            var invalid = C.resolve_creature_model(-1);
            if (invalid.valid) { return -21; }

            return 1;
        }
    )";

    auto* script = rt.load_module_from_source("test.split_appearance", source);
    ASSERT_NE(script, nullptr);
    ASSERT_EQ(script->errors(), 0) << "Script has errors";

    const auto info_type = rt.type_id("core.creature.AppearanceInfo", false);
    const auto rules_type = rt.type_id("nwn1.rules.AppearanceRules", false);
    ASSERT_NE(info_type, nw::smalls::invalid_type_id);
    ASSERT_NE(rules_type, nw::smalls::invalid_type_id);
    ASSERT_NE(rt.get_struct_def(info_type), nullptr);
    ASSERT_NE(rt.get_struct_def(rules_type), nullptr);
    EXPECT_TRUE(rt.get_struct_def(info_type)->is_value_type);
    EXPECT_TRUE(rt.get_struct_def(rules_type)->is_value_type);

    const size_t appearance_bytes = rt.data_spec_retained_vm_bytes("nwn1.data.appearance");
    EXPECT_GT(appearance_bytes, 0u);
    RecordProperty("appearance_retained_vm_bytes",
        std::to_string(appearance_bytes));

    nw::Vector<nw::smalls::Value> args;
    args.push_back(nw::smalls::Value::make_int(*nw::Appearance::make(23)));
    args.push_back(nw::smalls::Value::make_int(*nw::Appearance::make(6)));

    auto result = rt.execute_script(script, "main", args);
    ASSERT_TRUE(result.ok()) << result.error_message;
    EXPECT_EQ(result.value.data.ival, 1);
}

TEST_F(SmallsEngineIntegration, InvalidAppearancePublicationPreservesNativeTable)
{
    auto& rt = nw::kernel::runtime();
    rt.add_module_path(fs::path("stdlib/nwn1"));

    const auto appearance = nw::Appearance::make(*nw::Appearance::make(23));
    const auto* before = nw::kernel::rules().appearances.get(appearance);
    ASSERT_NE(before, nullptr);
    const auto before_label = before->label;
    std::string_view source = R"(
        import core.array as Array;
        from core.creature import {
            AppearanceInfo,
            publish_appearance_info
        };

        fn main(invalid_field: int): bool {
            var invalid: AppearanceInfo;
            invalid.id = 0;
            invalid.label = "invalid";
            invalid.string_ref = -1;
            invalid.model_type = 0;
            invalid.model_flags = 3;
            invalid.wing_tail_scale = 1.0;
            invalid.helmet_scale_m = 1.0;
            invalid.helmet_scale_f = 1.0;
            invalid.weapon_scale = -1.0;
            invalid.navigation_radius = -1.0;
            if (invalid_field == 0) { invalid.id = 1; }
            elif (invalid_field == 1) { invalid.model_flags = 4; }
            elif (invalid_field == 2) { invalid.model_flags = 0; }

            var entries: array!(AppearanceInfo) = {};
            Array.push(entries, invalid);

            return !publish_appearance_info(entries);
        }
    )";

    auto* script = rt.load_module_from_source(
        "test.invalid_appearance_info_publication", source);
    ASSERT_NE(script, nullptr);
    ASSERT_EQ(script->errors(), 0) << "Script has errors";

    for (int32_t invalid_field = 0; invalid_field < 3; ++invalid_field) {
        nw::Vector<nw::smalls::Value> args;
        args.push_back(nw::smalls::Value::make_int(invalid_field));
        const auto result = rt.execute_script(script, "main", args);
        ASSERT_TRUE(result.ok()) << result.error_message;
        EXPECT_TRUE(result.value.data.bval) << "invalid field " << invalid_field;
    }

    const auto* after = nw::kernel::rules().appearances.get(appearance);
    ASSERT_NE(after, nullptr);
    EXPECT_EQ(after->label, before_label);
}

TEST_F(SmallsEngineIntegration, EmptyAppearancePublicationClearsOnlyAppearanceDomain)
{
    auto& rt = nw::kernel::runtime();
    rt.add_module_path(fs::path("stdlib/nwn1"));
    ASSERT_FALSE(nw::kernel::rules().appearances.entries.empty());

    auto* script = rt.load_module_from_source(
        "test.empty_appearance_info_publication", R"(
            import core.array as Array;
            from core.creature import { AppearanceInfo, publish_appearance_info };

            fn main(): bool {
                var empty: array!(AppearanceInfo) = {};
                return publish_appearance_info(empty);
            }
        )");
    ASSERT_NE(script, nullptr);
    ASSERT_EQ(script->errors(), 0) << "Script has errors";

    const auto result = rt.execute_script(script, "main", {});
    ASSERT_TRUE(result.ok()) << result.error_message;
    EXPECT_TRUE(result.value.data.bval);
    EXPECT_TRUE(nw::kernel::rules().appearances.entries.empty());
    EXPECT_FALSE(nw::kernel::rules().baseitems.entries.empty());
}

TEST_F(SmallsEngineIntegration, NativeCreatureAccessoryFactsFeedSmallsRules)
{
    const auto first_model = [](const auto& entries) {
        for (size_t index = 1; index < entries.size(); ++index) {
            if (entries[index].valid() && !entries[index].model.empty()) {
                return static_cast<int32_t>(index);
            }
        }
        return int32_t{-1};
    };
    const int32_t wing = first_model(nw::kernel::rules().wingmodels.entries);
    const int32_t tail = first_model(nw::kernel::rules().tailmodels.entries);
    ASSERT_GT(wing, 0);
    ASSERT_GT(tail, 0);

    auto& rt = nw::kernel::runtime();
    rt.add_module_path(fs::path("stdlib/nwn1"));
    std::string_view source = R"(
        import core.creature as NativeCreature;
        import core.types as T;
        import nwn1.creature as CreatureRules;

        fn has_model(accessory: int, id: int): bool {
            return NativeCreature.accessory_exists(accessory, id)
                && T.resref_to_string(
                    NativeCreature.accessory_model(accessory, id)) != "";
        }

        fn rejects_invalid(): bool {
            return !NativeCreature.accessory_exists(-1, 1)
                && !NativeCreature.accessory_exists(0, -1)
                && !NativeCreature.accessory_exists(1, 2147483647)
                && T.resref_to_string(
                    NativeCreature.accessory_model(2, 1)) == "";
        }
    )";

    auto* script = rt.load_module_from_source(
        "test.native_creature_accessory_facts", source);
    ASSERT_NE(script, nullptr);
    ASSERT_EQ(script->errors(), 0) << "Script has errors";

    const auto check_model = [&](int32_t accessory, int32_t id) {
        nw::Vector<nw::smalls::Value> args;
        args.push_back(nw::smalls::Value::make_int(accessory));
        args.push_back(nw::smalls::Value::make_int(id));
        return rt.execute_script(script, "has_model", args);
    };
    auto result = check_model(0, wing);
    ASSERT_TRUE(result.ok()) << result.error_message;
    EXPECT_TRUE(result.value.data.bval);
    result = check_model(1, tail);
    ASSERT_TRUE(result.ok()) << result.error_message;
    EXPECT_TRUE(result.value.data.bval);
    result = rt.execute_script(script, "rejects_invalid", {});
    ASSERT_TRUE(result.ok()) << result.error_message;
    EXPECT_TRUE(result.value.data.bval);
}

TEST_F(SmallsEngineIntegration, CoreItemReturnsStoreInventoryByCategory)
{
    auto module = nw::kernel::load_module("test_data/user/modules/DockerDemo.mod");
    ASSERT_TRUE(module);

    auto& objects = nw::kernel::objects();
    auto& components = objects.components();
    auto* store = objects.make<nw::Store>();
    auto* armor = objects.make<nw::Item>();
    auto* weapon = objects.make<nw::Item>();
    ASSERT_NE(store, nullptr);
    ASSERT_NE(armor, nullptr);
    ASSERT_NE(weapon, nullptr);
    ASSERT_TRUE(components.set_item_layout(armor->handle(), 1, 1));
    ASSERT_TRUE(components.set_item_layout(weapon->handle(), 1, 1));
    ASSERT_TRUE(store->inventory().armor.add_item(armor));
    ASSERT_TRUE(store->inventory().weapons.add_item(weapon));

    auto& rt = nw::kernel::runtime();
    std::string_view source = R"(
        import core.array as Array;
        import core.item as Item;

        fn main(store: Store): int {
            var armor = Array.len(Item.store_inventory_items(
                store, Item.store_inventory_armor, 10));
            var armor_count = Item.store_inventory_item_count(
                store, Item.store_inventory_armor);
            var armor_capped = Array.len(Item.store_inventory_items(
                store, Item.store_inventory_armor, 0));
            var miscellaneous = Array.len(Item.store_inventory_items(
                store, Item.store_inventory_miscellaneous, 10));
            var weapons = Array.len(Item.store_inventory_items(
                store, Item.store_inventory_weapons, 10));
            var invalid = Array.len(Item.store_inventory_items(store, -1, 10));
            return armor * 10000 + armor_count * 1000 + armor_capped * 100
                + miscellaneous * 10 + weapons + invalid;
        }
    )";

    auto* script = rt.load_module_from_source(
        "test.core_item_store_inventory", source);
    ASSERT_NE(script, nullptr);
    ASSERT_EQ(script->errors(), 0);

    auto store_value = nw::smalls::Value::make_object(store->handle());
    store_value.type_id = rt.object_subtype_for_tag(store->handle().type);
    auto result = rt.execute_script(script, "main", {store_value});
    ASSERT_TRUE(result.ok()) << result.error_message;
    EXPECT_EQ(result.value.data.ival, 11001);
}

TEST_F(SmallsEngineIntegration, LoadConfigIntrinsicPhenotypeEntry)
{
    auto& rt = nw::kernel::runtime();

    std::string_view source = R"(
        import core.array as arr;
        import nwn1.rules as R;

        fn main(): int {
            var phenotypes = load_config!(R.PhenotypeEntry)("nwn1.data.phenotype");
            if (arr.len(phenotypes) == 0) { return -1; }
            var normal = arr.get(phenotypes, 0);
            if (normal.id != 0) { return -2; }
            if (normal.fallback != 0) { return -3; }
            return 1;
        }
    )";

    auto* script = rt.load_module_from_source("test.load_config_phenotype", source);
    ASSERT_NE(script, nullptr);
    ASSERT_EQ(script->errors(), 0) << "Script has errors";

    auto result = rt.execute_script(script, "main", {});
    ASSERT_TRUE(result.ok()) << result.error_message;
    EXPECT_EQ(result.value.data.ival, 1);
}

TEST_F(SmallsEngineIntegration, NativeDoorFactsPreserveSparseRowIds)
{
    auto& rt = nw::kernel::runtime();
    rt.add_module_path(fs::path("stdlib/nwn1"));

    std::string_view source = R"(
        import core.door as Door;
        import core.types as T;

        fn valid_model(model: T.ResRef): bool {
            var value = T.resref_to_string(model);
            return value != "" && value != "****" && value != "null" && value != "none";
        }

        fn main(): int {
            var doortype_count = Door.door_type_count();
            if (doortype_count == 0) { return -1; }

            var found_doortype = false;
            var found_doortype_name = false;
            for (var i = 0; i < doortype_count; i += 1) {
                var entry = Door.door_type_info(i);
                if (valid_model(entry.model)) {
                    if (entry.id != i) { return -2; }
                    found_doortype = true;
                    if (entry.string_ref >= 0) {
                        found_doortype_name = true;
                    }
                }
            }
            if (!found_doortype) { return -3; }
            if (!found_doortype_name) { return -7; }

            var genericdoor_count = Door.generic_door_count();
            if (genericdoor_count == 0) { return -4; }

            var found_generic = false;
            var found_generic_name = false;
            for (var i = 0; i < genericdoor_count; i += 1) {
                var entry = Door.generic_door_info(i);
                if (valid_model(entry.model)) {
                    if (entry.id != i) { return -5; }
                    found_generic = true;
                    if (entry.string_ref >= 0) {
                        found_generic_name = true;
                    }
                }
            }
            if (!found_generic) { return -6; }
            if (!found_generic_name) { return -8; }

            return 1;
        }
    )";

    auto* script = rt.load_module_from_source("test.load_config_doors", source);
    ASSERT_NE(script, nullptr);
    ASSERT_EQ(script->errors(), 0) << "Script has errors";

    auto result = rt.execute_script(script, "main", {});
    ASSERT_TRUE(result.ok()) << result.error_message;
    EXPECT_EQ(result.value.data.ival, 1);
}

TEST_F(SmallsEngineIntegration, Nwn1RulesItemModelResrefPolicy)
{
    auto& rt = nw::kernel::runtime();
    rt.add_module_path(fs::path("stdlib/nwn1"));

    std::string_view source = R"(
        import core.types as T;
        import nwn1.rules as R;

        fn main(): int {
            if (T.resref_to_string(R.item_model_resref(0, T.resref("IT_KEY"), 0, 42)) != "it_key_042") { return -1; }
            if (T.resref_to_string(R.item_model_resref(1, T.resref("HELM"), 0, 7)) != "helm_007") { return -2; }
            if (T.resref_to_string(R.item_model_resref(2, T.resref("WSwSs"), 0, 1)) != "wswss_b_001") { return -3; }
            if (T.resref_to_string(R.item_model_resref(2, T.resref("WSwSs"), 1, 2)) != "wswss_m_002") { return -4; }
            if (T.resref_to_string(R.item_model_resref(2, T.resref("WSwSs"), 2, 3)) != "wswss_t_003") { return -5; }
            if (T.resref_to_string(R.item_model_resref(2, T.resref("WSwSs"), 3, 4)) != "") { return -6; }
            if (T.resref_to_string(R.item_model_resref(2, T.resref("WSwSs"), 0, 0)) != "") { return -7; }
            if (T.resref_to_string(R.item_model_resref(3, T.resref("AArCl"), 0, 1)) != "") { return -8; }
            return 1;
        }
    )";

    auto* script = rt.load_module_from_source("test.nwn1_rules_item_model_resref_policy", source);
    ASSERT_NE(script, nullptr);
    ASSERT_EQ(script->errors(), 0) << "Script has errors";

    auto result = rt.execute_script(script, "main", {});
    ASSERT_TRUE(result.ok()) << result.error_message;
    EXPECT_EQ(result.value.data.ival, 1);
}

TEST_F(SmallsEngineIntegration, CanonicalDefinitionsRejectOutOfRangeIds)
{
    auto& rt = nw::kernel::runtime();
    rt.add_module_path(fs::path("stdlib/nwn1"));

    std::string_view source = R"(
        import core.item as Item;
        import core.creature as NativeCreature;
        import core.placeable as NativePlaceable;
        import core.types as T;
        import nwn1.appearances as A;
        import nwn1.baseitems as B;
        import nwn1.placeables as P;
        import nwn1.rules as R;

        fn main(): int {
            var invalid_creature = NativeCreature.appearance_info(-1);
            var invalid_appearance_rules = A.get_rules(A.count());
            var invalid_placeable = NativePlaceable.placeable_info(P.count());
            var invalid_placeable_rules = P.get_rules(P.count());
            var invalid_base_item = B.get_info(Item.BaseItemType(-1));
            var invalid_base_item_rules = B.get_rules(Item.BaseItemType(B.count()));

            if (B.exists(Item.BaseItemType(-1))) { return -1; }
            if (B.exists(Item.BaseItemType(B.count()))) { return -2; }
            if (invalid_creature.id != -1) { return -3; }
            if (invalid_appearance_rules.size != 0) { return -4; }
            if (invalid_placeable.id != -1) { return -5; }
            if (invalid_placeable_rules.id != -1) { return -6; }
            if (invalid_base_item.label != "") { return -7; }
            if (invalid_base_item_rules.base_cost != 0) { return -8; }
            return 1;
        }
    )";

    auto* script = rt.load_module_from_source("test.native_rules_bounds", source);
    ASSERT_NE(script, nullptr);
    ASSERT_EQ(script->errors(), 0) << "Script has errors";

    auto result = rt.execute_script(script, "main", {});
    ASSERT_TRUE(result.ok()) << result.error_message;
    EXPECT_EQ(result.value.data.ival, 1);
}

TEST_F(SmallsEngineIntegration, LoadConfigIntrinsicPathNormalizationForBaseItemDefinitions)
{
    auto& rt = nw::kernel::runtime();
    rt.add_module_path(fs::path("stdlib/nwn1"));

    std::string_view source = R"(
        import core.array as arr;
        import nwn1.rules as R;

        fn main(base_item: int): int {
            var dot_path = load_config!(R.BaseItemDefinition)("nwn1.data.baseitems");
            var slash_path = load_config!(R.BaseItemDefinition)("nwn1/data/baseitems");
            if (arr.len(dot_path) != arr.len(slash_path)) { return -1; }
            if (arr.len(dot_path) <= base_item) { return -2; }

            var a = arr.get(dot_path, base_item);
            var b = arr.get(slash_path, base_item);
            if (a.id != b.id) { return -3; }
            if (a.rules.weapon_focus_feat != b.rules.weapon_focus_feat) { return -4; }
            if (a.rules.weapon_of_choice_feat != b.rules.weapon_of_choice_feat) { return -5; }
            if (a.id != base_item || b.id != base_item) { return -6; }
            return 1;
        }
    )";

    auto* script = rt.load_module_from_source(
        "test.load_config_path_normalization_baseitem_definitions", source);
    ASSERT_NE(script, nullptr);
    ASSERT_EQ(script->errors(), 0) << "Script has errors";

    nw::Vector<nw::smalls::Value> args;
    args.push_back(nw::smalls::Value::make_int(*nw::BaseItem::make(0)));

    auto result = rt.execute_script(script, "main", args);
    ASSERT_TRUE(result.ok()) << result.error_message;
    EXPECT_EQ(result.value.data.ival, 1);
}

TEST_F(SmallsEngineIntegration, LoadConfigIntrinsicRaceEntry)
{
    auto& rt = nw::kernel::runtime();
    rt.add_module_path(fs::path("stdlib/nwn1"));

    std::string_view source = R"(
        import nwn1.races as races;

        fn main(race_id: int, ability: int): int {
            return races.ability_modifier(race_id, ability);
        }

        fn race_size(race_id: int): int {
            return races.size(race_id);
        }
    )";

    auto* script = rt.load_module_from_source("test.load_config_races", source);
    ASSERT_NE(script, nullptr);
    ASSERT_EQ(script->errors(), 0) << "Script has errors";

    nw::StaticTwoDA races{nw::kernel::resman().demand(
        nw::Resource{nw::StringView{"racialtypes"}, nw::ResourceType::twoda})};
    ASSERT_TRUE(races.is_valid());
    constexpr std::array ability_columns{
        "StrAdjust", "DexAdjust", "ConAdjust",
        "IntAdjust", "WisAdjust", "ChaAdjust"};
    const int max_races = std::min<int>(static_cast<int>(races.rows()), 16);
    for (int race = 0; race < max_races; ++race) {
        for (int ability = 0; ability < 6; ++ability) {
            nw::Vector<nw::smalls::Value> args;
            args.push_back(nw::smalls::Value::make_int(race));
            args.push_back(nw::smalls::Value::make_int(ability));

            auto result = rt.execute_script(script, "main", args);
            ASSERT_TRUE(result.ok()) << result.error_message;
            int32_t expected = 0;
            races.get_to(static_cast<size_t>(race),
                ability_columns[static_cast<size_t>(ability)], expected, false);
            EXPECT_EQ(result.value.data.ival, expected)
                << "race=" << race << " ability=" << ability;
        }

        nw::Vector<nw::smalls::Value> args;
        args.push_back(nw::smalls::Value::make_int(race));

        auto size_result = rt.execute_script(script, "race_size", args);
        ASSERT_TRUE(size_result.ok()) << size_result.error_message;
        EXPECT_EQ(size_result.value.data.ival, 3)
            << "race=" << race;
    }
}

TEST_F(SmallsEngineIntegration, Nwn1MassiveCriticalDamageRollFires)
{
    auto& rt = nw::kernel::runtime();
    rt.add_module_path(fs::path("stdlib/nwn1"));

    auto mod = nw::kernel::load_module("test_data/user/modules/DockerDemo.mod");
    ASSERT_TRUE(mod);

    auto* attacker = nw::kernel::objects().load_file<nw::Creature>(
        "test_data/user/development/drorry.utc");
    ASSERT_NE(attacker, nullptr);
    auto* target = nw::kernel::objects().load_file<nw::Creature>(
        "test_data/user/development/test_creature.utc");
    ASSERT_NE(target, nullptr);

    rollnw::tests::TestItemGff weapon_spec{.base_item = nw::BaseItem::make(1)};
    weapon_spec.properties.push_back({
        .type = static_cast<uint16_t>(*nw::ItemPropertyType::make(74)),
        .cost_value = 0,
    });
    auto* weapon = rollnw::tests::make_item_from_gff(weapon_spec);
    ASSERT_NE(weapon, nullptr);

    auto write_weapon_stats = [&](int32_t cost_value) {
        weapon_spec.properties[0].cost_value = static_cast<uint16_t>(cost_value);
        ASSERT_TRUE(rollnw::tests::deserialize_item_from_gff(weapon, weapon_spec));
    };

    std::string_view source = R"(
        import nwn1.combat as Combat;

        fn main(_attacker: Creature, _target: object, weapon: Item, critical_multiplier: int): int {
            return Combat.resolve_massive_critical_damage_bonus(weapon, critical_multiplier);
        }
    )";

    auto* script = rt.load_module_from_source("test.nwn1_massive_critical_damage_roll", source);
    ASSERT_NE(script, nullptr);
    ASSERT_EQ(script->errors(), 0) << "Script has errors";

    auto run_smalls = [&](int critical_multiplier) {
        nw::Vector<nw::smalls::Value> args;
        auto av = nw::smalls::Value::make_object(attacker->handle());
        av.type_id = rt.object_subtype_for_tag(attacker->handle().type);
        args.push_back(av);
        auto tv = nw::smalls::Value::make_object(target->handle());
        tv.type_id = rt.object_subtype_for_tag(target->handle().type);
        args.push_back(tv);
        auto wv = nw::smalls::Value::make_object(weapon->handle());
        wv.type_id = rt.object_subtype_for_tag(weapon->handle().type);
        args.push_back(wv);
        args.push_back(nw::smalls::Value::make_int(critical_multiplier));
        auto result = rt.execute_script(script, "main", args);
        EXPECT_TRUE(result.ok()) << result.error_message;
        return result.value.data.ival;
    };

    int chosen_cost = -1;
    for (int cost = 0; cost <= 255; ++cost) {
        write_weapon_stats(cost);
        auto value = run_smalls(2);
        if (value > 0) {
            chosen_cost = cost;
            break;
        }
    }

    ASSERT_GE(chosen_cost, 0) << "No massive critical cost value produced damage roll bonus";

    write_weapon_stats(chosen_cost);
    EXPECT_EQ(run_smalls(1), 0);
    EXPECT_GT(run_smalls(2), 0);
}

TEST_F(SmallsEngineIntegration, Nwn1MassiveCriticalDamageRollBenchmarkSmoke)
{
    auto& rt = nw::kernel::runtime();
    rt.add_module_path(fs::path("stdlib/nwn1"));

    auto mod = nw::kernel::load_module("test_data/user/modules/DockerDemo.mod");
    ASSERT_TRUE(mod);

    auto* attacker = nw::kernel::objects().load_file<nw::Creature>(
        "test_data/user/development/drorry.utc");
    ASSERT_NE(attacker, nullptr);
    auto* target = nw::kernel::objects().load_file<nw::Creature>(
        "test_data/user/development/test_creature.utc");
    ASSERT_NE(target, nullptr);

    rollnw::tests::TestItemGff weapon_spec{.base_item = nw::BaseItem::make(1)};
    weapon_spec.properties.push_back({
        .type = static_cast<uint16_t>(*nw::ItemPropertyType::make(74)),
        .cost_value = 0,
    });
    auto* weapon = rollnw::tests::make_item_from_gff(weapon_spec);
    ASSERT_NE(weapon, nullptr);

    auto write_weapon_stats = [&](int32_t cost_value) {
        weapon_spec.properties[0].cost_value = static_cast<uint16_t>(cost_value);
        ASSERT_TRUE(rollnw::tests::deserialize_item_from_gff(weapon, weapon_spec));
    };

    std::string_view source = R"(
        import nwn1.combat as Combat;

        fn main(_attacker: Creature, _target: object, weapon: Item, critical_multiplier: int, iters: int): int {
            var total = 0;
            for (var i = 0; i < iters; i += 1) {
                total += Combat.resolve_massive_critical_damage_bonus(weapon, critical_multiplier);
            }
            return total;
        }
    )";

    auto* script = rt.load_module_from_source("test.nwn1_massive_critical_damage_roll_bench", source);
    ASSERT_NE(script, nullptr);
    ASSERT_EQ(script->errors(), 0) << "Script has errors";

    auto run_smalls = [&](int critical_multiplier, int iters) {
        nw::Vector<nw::smalls::Value> args;
        auto av = nw::smalls::Value::make_object(attacker->handle());
        av.type_id = rt.object_subtype_for_tag(attacker->handle().type);
        args.push_back(av);
        auto tv = nw::smalls::Value::make_object(target->handle());
        tv.type_id = rt.object_subtype_for_tag(target->handle().type);
        args.push_back(tv);
        auto wv = nw::smalls::Value::make_object(weapon->handle());
        wv.type_id = rt.object_subtype_for_tag(weapon->handle().type);
        args.push_back(wv);
        args.push_back(nw::smalls::Value::make_int(critical_multiplier));
        args.push_back(nw::smalls::Value::make_int(iters));
        auto result = rt.execute_script(script, "main", args);
        EXPECT_TRUE(result.ok()) << result.error_message;
        return result.value.data.ival;
    };

    int chosen_cost = -1;
    for (int cost = 0; cost <= 255; ++cost) {
        write_weapon_stats(cost);
        if (run_smalls(2, 1) > 0) {
            chosen_cost = cost;
            break;
        }
    }
    ASSERT_GE(chosen_cost, 0) << "No massive critical cost value produced damage roll bonus";
    write_weapon_stats(chosen_cost);

    constexpr int iters = 2000;
    auto start = std::chrono::steady_clock::now();
    auto total = run_smalls(2, iters);
    auto elapsed = std::chrono::steady_clock::now() - start;

    EXPECT_GT(total, 0);
    auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count();
    EXPECT_GE(ms, 0);
}

// == Proof-of-concept: nwn1.creature.get_ability_score with real creature ====
// ============================================================================

TEST_F(SmallsEngineIntegration, Nwn1GetAbilityScoreEndToEndWithRealCreature)
{
    auto mod = nw::kernel::load_module("test_data/user/modules/DockerDemo.mod");
    ASSERT_TRUE(mod);

    auto* creature = nw::kernel::objects().load_file<nw::Creature>(
        "test_data/user/development/pl_agent_001.utc");
    ASSERT_NE(creature, nullptr);

    auto& rt = nw::kernel::runtime();

    // Bridge baseline: base=true (raw struct values, no effects) to test propset correctness
    std::array<int32_t, 6> base_scores;
    for (int i = 0; i < 6; ++i) {
        base_scores[i] = creature_ability_score_from_script(creature, nw::Ability::make(i), true);
    }

    std::string_view source = R"(
        import nwn1.creature as NC;
        import nwn1.effects as NWEff;
        import core.object as O;
        from nwn1.constants import {
            ability_strength, ability_dexterity, ability_constitution,
            ability_intelligence, ability_wisdom, ability_charisma
        };

        fn main(target: Creature,
                exp_str: int, exp_dex: int, exp_con: int,
                exp_int: int, exp_wis: int, exp_cha: int): int {

            // Verify base scores match bridge baseline (propset correctness)
            if (NC.get_ability_score(target, ability_strength,     true) != exp_str) { return -1; }
            if (NC.get_ability_score(target, ability_dexterity,    true) != exp_dex) { return -2; }
            if (NC.get_ability_score(target, ability_constitution, true) != exp_con) { return -3; }
            if (NC.get_ability_score(target, ability_intelligence, true) != exp_int) { return -4; }
            if (NC.get_ability_score(target, ability_wisdom,       true) != exp_wis) { return -5; }
            if (NC.get_ability_score(target, ability_charisma,     true) != exp_cha) { return -6; }

            // Apply +4 STR effect — live score increases, base score unchanged
            var eff = NWEff.ability_modifier(ability_strength, 4);
            if (!O.apply_effect(target, eff)) { return -7; }
            if (NC.get_ability_score(target, ability_strength)        != exp_str + 4) { return -8; }
            if (NC.get_ability_score(target, ability_strength, true)  != exp_str)     { return -9; }

            // Other abilities unaffected by STR effect
            if (NC.get_ability_score(target, ability_dexterity, true) != exp_dex) { return -10; }

            // Ability modifier tracks live score
            const expected_mod = (exp_str + 4 - 10) / 2;
            if (NC.get_ability_modifier(target, ability_strength) != expected_mod) { return -11; }

            return 1;
        }
    )";

    auto* script = rt.load_module_from_source("test.nwn1_ability_score_end_to_end", source);
    ASSERT_NE(script, nullptr);
    ASSERT_EQ(script->errors(), 0) << "Script has errors";

    nw::Vector<nw::smalls::Value> args;
    auto cv = nw::smalls::Value::make_object(creature->handle());
    cv.type_id = rt.object_subtype_for_tag(creature->handle().type);
    args.push_back(cv);
    for (int i = 0; i < 6; ++i) {
        args.push_back(nw::smalls::Value::make_int(base_scores[i]));
    }

    auto result = rt.execute_script(script, "main", args);
    ASSERT_TRUE(result.ok()) << result.error_message;
    EXPECT_EQ(result.value.data.ival, 1);

    nw::kernel::objects().destroy(creature->handle());
}

TEST_F(SmallsEngineIntegration, PropsetNewtypeFieldAllowed)
{
    auto& rt = nw::kernel::runtime();

    std::string_view source = R"(
        type HP(int);

        [[propset]]
        type CreatureHP {
            hp: HP;
        };

        fn main(target: Creature): int {
            var stats = get_propset!(CreatureHP)(target);
            stats.hp = HP(42);
            var again = get_propset!(CreatureHP)(target);
            if (again.hp != HP(42)) { return 0; }
            return 1;
        }
    )";

    auto* script = rt.load_module_from_source("test.propset_newtype_field", source);
    ASSERT_NE(script, nullptr);
    EXPECT_EQ(script->errors(), 0);

    auto* creature = nw::kernel::objects().make<nw::Creature>();
    ASSERT_NE(creature, nullptr);

    nw::Vector<nw::smalls::Value> args;
    auto cv = nw::smalls::Value::make_object(creature->handle());
    cv.type_id = rt.object_subtype_for_tag(creature->handle().type);
    args.push_back(cv);

    auto result2 = rt.execute_script(script, "main", args);
    ASSERT_TRUE(result2.ok()) << result2.error_message;
    EXPECT_EQ(result2.value.data.ival, 1);

    nw::kernel::objects().destroy(creature->handle());
}

TEST_F(SmallsEngineIntegration, PropsetNewtypeFixedArrayAllowed)
{
    auto& rt = nw::kernel::runtime();

    std::string_view source = R"(
        type Score(int);

        [[propset]]
        type CreatureScores {
            scores: Score[6];
        };

        fn main(target: Creature): int {
            var stats = get_propset!(CreatureScores)(target);
            stats.scores[0] = Score(18);
            var again = get_propset!(CreatureScores)(target);
            if (again.scores[0] != Score(18)) { return 0; }
            return 1;
        }
    )";

    auto* script = rt.load_module_from_source("test.propset_newtype_fixed_array", source);
    ASSERT_NE(script, nullptr);
    EXPECT_EQ(script->errors(), 0);

    auto* creature = nw::kernel::objects().make<nw::Creature>();
    ASSERT_NE(creature, nullptr);

    nw::Vector<nw::smalls::Value> args;
    auto cv = nw::smalls::Value::make_object(creature->handle());
    cv.type_id = rt.object_subtype_for_tag(creature->handle().type);
    args.push_back(cv);

    auto result2 = rt.execute_script(script, "main", args);
    ASSERT_TRUE(result2.ok()) << result2.error_message;
    EXPECT_EQ(result2.value.data.ival, 1);

    nw::kernel::objects().destroy(creature->handle());
}

TEST_F(SmallsEngineIntegration, ObjInvalidComparisonNoCast)
{
    auto& rt = nw::kernel::runtime();

    // Creature subtype compared directly with Obj.invalid -- no cast required
    std::string_view source = R"(
        import core.object as Obj;

        fn main(target: Creature): int {
            if (target == Obj.invalid) { return 0; }
            return 1;
        }
    )";

    auto* script = rt.load_module_from_source("test.obj_invalid_nocast", source);
    ASSERT_NE(script, nullptr);
    EXPECT_EQ(script->errors(), 0);

    auto* creature = nw::kernel::objects().make<nw::Creature>();
    ASSERT_NE(creature, nullptr);

    nw::Vector<nw::smalls::Value> args;
    auto cv = nw::smalls::Value::make_object(creature->handle());
    cv.type_id = rt.object_subtype_for_tag(creature->handle().type);
    args.push_back(cv);

    auto result2 = rt.execute_script(script, "main", args);
    ASSERT_TRUE(result2.ok()) << result2.error_message;
    EXPECT_EQ(result2.value.data.ival, 1);

    nw::kernel::objects().destroy(creature->handle());
}

// == NWN1 combat-rules completion ===========================================
// Regressions for the gaps closed out of issues/nwn1-combat-rules-completion.md.
// Each test names the rule it pins rather than the function it calls, because
// several of these were "implemented" in the sense that code existed and
// nothing ever reached it.

namespace {

// Loads drorry.utc and runs `source`'s `main(Creature, int)` for each selector,
// returning the integer results. Several of the rules below are cheapest to pin
// by asking the rules layer the same question under different creature state.
struct CombatRuleHarness {
    nw::smalls::Runtime* rt = nullptr;
    nw::Creature* creature = nullptr;
    nw::smalls::Script* script = nullptr;

    int call(const char* fn, int selector) const
    {
        nw::Vector<nw::smalls::Value> args;
        auto value = nw::smalls::Value::make_object(creature->handle());
        value.type_id = rt->object_subtype_for_tag(creature->handle().type);
        args.push_back(value);
        args.push_back(nw::smalls::Value::make_int(selector));
        const auto result = rt->execute_script(script, fn, args);
        EXPECT_TRUE(result.ok()) << result.error_message;
        return result.value.data.ival;
    }
};

} // namespace

#define COMBAT_RULE_HARNESS(harness, module_name, source_text)                      \
    auto& rt_ref = nw::kernel::runtime();                                           \
    rt_ref.add_module_path(fs::path("stdlib/nwn1"));                                \
    auto* loaded_creature = nw::kernel::objects().load_file<nw::Creature>(          \
        "test_data/user/development/drorry.utc");                                   \
    ASSERT_NE(loaded_creature, nullptr);                                            \
    auto* loaded_script = rt_ref.load_module_from_source(module_name, source_text); \
    ASSERT_NE(loaded_script, nullptr);                                              \
    ASSERT_EQ(loaded_script->errors(), 0) << "Script has errors";                   \
    CombatRuleHarness harness{&rt_ref, loaded_creature, loaded_script};

// The attack progression is one attack plus one per `iter` points of BAB past
// the first. `ab / iter` under-counted at every tier and gave a BAB 1-4
// character zero attacks, which left resolve_attack_type() returning
// attack_type_invalid for low-level creatures.
TEST_F(SmallsEngineIntegration, Nwn1AttackCountProgressionIsOneBasedNotFloorDivision)
{
    std::string_view source = R"(
        import nwn1.combat as NC;
        import nwn1.creature as NCre;
        import nwn1.constants as Const;

        fn main(target: Creature, selector: int): int {
            var bab = NC.base_attack_bonus(target);
            var iter = NCre.weapon_iteration_for_attack(target, Const.attack_type_onhand);
            if (selector == 0) { return bab; }
            if (selector == 1) { return iter; }
            if (selector == 2) { return NC.resolve_number_of_attacks_onhand(target); }
            // The progression this is supposed to implement, derived here
            // independently of the implementation under test.
            if (bab < 1 || iter <= 0) { return 0; }
            var expected = 1 + (bab - 1) / iter;
            if (iter == 5 && expected > 4) { expected = 4; }
            if (iter == 3 && expected > 6) { expected = 6; }
            return expected;
        }
    )";

    auto& rt = nw::kernel::runtime();
    rt.add_module_path(fs::path("stdlib/nwn1"));
    auto* script = rt.load_module_from_source("test.nwn1_attack_progression", source);
    ASSERT_NE(script, nullptr);
    ASSERT_EQ(script->errors(), 0) << "Script has errors";

    // Two fixtures on purpose: one epic creature to pin the 4/6 caps, and one
    // weak creature to pin the low-BAB end, which is where `ab / iter`
    // produced zero attacks and is invisible once a cap applies.
    for (const char* path : {"test_data/user/development/drorry.utc",
             "test_data/user/development/nw_chicken.utc"}) {
        SCOPED_TRACE(path);
        auto* creature = nw::kernel::objects().load_file<nw::Creature>(path);
        ASSERT_NE(creature, nullptr);

        auto call = [&](int selector) {
            nw::Vector<nw::smalls::Value> args;
            auto value = nw::smalls::Value::make_object(creature->handle());
            value.type_id = rt.object_subtype_for_tag(creature->handle().type);
            args.push_back(value);
            args.push_back(nw::smalls::Value::make_int(selector));
            const auto result = rt.execute_script(script, "main", args);
            EXPECT_TRUE(result.ok()) << result.error_message;
            return result.value.data.ival;
        };

        const int bab = call(0);
        const int iter = call(1);
        const int onhand = call(2);
        const int expected = call(3);

        EXPECT_GT(iter, 0);
        EXPECT_EQ(onhand, expected);
        if (bab >= 1) {
            EXPECT_GE(onhand, 1)
                << "a creature with BAB " << bab << " must get at least one attack";
            if (bab < iter) {
                // The exact case the old formula got wrong: floor(bab/iter) == 0.
                EXPECT_EQ(onhand, 1);
            }
        }
    }
}

// Rapid Shot and Flurry of Blows registered a -2 attack penalty and no extra
// attack, so taking either feat made a character strictly worse.
TEST_F(SmallsEngineIntegration, Nwn1RapidShotAndFlurryGrantTheirExtraAttack)
{
    std::string_view source = R"(
        import core.item as Item;
        import nwn1.combat as NC;
        import nwn1.combat_modes as modes;
        import nwn1.creature_state as Cre;
        import nwn1.init as Init;
        import nwn1.constants as Const;
        from nwn1.propsets import { CreatureCombat };

        // selector 0 baseline, 1 the mode active, 2 whether the mode is usable,
        // 3 Power Attack as a control -- it must never add an attack.
        // mode: 0 Rapid Shot, 1 Flurry of Blows.
        fn measure(target: Creature, mode: int, selector: int): int {
            Init.init();
            Cre.add_feat(target, Const.feat_rapid_shot);
            Cre.add_feat(target, Const.feat_flurry_of_blows);
            Cre.add_feat(target, Const.feat_power_attack);

            // Flurry needs monk weapons in both hands; empty hands qualify, so
            // clearing them is the loadout-independent way to reach it.
            if (mode == 1) {
                Item.unequip_item_in_slot(target, Const.equip_index_righthand);
                Item.unequip_item_in_slot(target, Const.equip_index_lefthand);
            }

            var combat = get_propset!(CreatureCombat)(target);
            var mode_id = mode == 0 ? Const.combat_mode_rapid_shot : Const.combat_mode_flurry_of_blows;

            if (selector == 0) {
                combat.combat_mode = 0;
                return NC.resolve_number_of_attacks_onhand(target);
            }
            if (selector == 1) {
                combat.combat_mode = mode_id;
                return NC.resolve_number_of_attacks_onhand(target);
            }
            if (selector == 2) {
                combat.combat_mode = mode_id;
                return modes.can_use(mode_id, target) ? 1 : 0;
            }
            combat.combat_mode = Const.combat_mode_power_attack;
            return NC.resolve_number_of_attacks_onhand(target);
        }
    )";

    auto& rt = nw::kernel::runtime();
    rt.add_module_path(fs::path("stdlib/nwn1"));
    auto* script = rt.load_module_from_source("test.nwn1_mode_extra_attacks", source);
    ASSERT_NE(script, nullptr);
    ASSERT_EQ(script->errors(), 0) << "Script has errors";

    // One fixture per mode, chosen so each mode is actually reachable: the
    // ranger carries a longbow, and drorry has the base attack bonus to show a
    // difference once its hands are cleared for Flurry.
    struct Case {
        const char* path;
        int mode;
        const char* name;
    };
    for (const Case& c : {Case{"test_data/user/development/rangerdexranged.utc", 0, "rapid shot"},
             Case{"test_data/user/development/drorry.utc", 1, "flurry of blows"}}) {
        SCOPED_TRACE(c.name);
        auto* creature = nw::kernel::objects().load_file<nw::Creature>(c.path);
        ASSERT_NE(creature, nullptr);

        auto call = [&](int selector) {
            nw::Vector<nw::smalls::Value> args;
            auto value = nw::smalls::Value::make_object(creature->handle());
            value.type_id = rt.object_subtype_for_tag(creature->handle().type);
            args.push_back(value);
            args.push_back(nw::smalls::Value::make_int(c.mode));
            args.push_back(nw::smalls::Value::make_int(selector));
            const auto result = rt.execute_script(script, "measure", args);
            EXPECT_TRUE(result.ok()) << result.error_message;
            return result.value.data.ival;
        };

        const int baseline = call(0);
        ASSERT_GE(baseline, 1) << "fixture needs at least one attack to show a difference";
        ASSERT_EQ(call(2), 1) << "mode must be usable here or this proves nothing";
        EXPECT_EQ(call(1), baseline + 1) << "the mode grants one extra attack";
        EXPECT_EQ(call(3), baseline) << "Power Attack must not grant an extra attack";
    }
}

// Improved Parry (feat.2da row 18) grants +4 to Parry skill checks. It was
// declared in constants.smalls and referenced nowhere.
TEST_F(SmallsEngineIntegration, Nwn1ImprovedParryAddsFourToParrySkill)
{
    std::string_view source = R"(
        import nwn1.creature as NCre;
        import nwn1.creature_state as Cre;
        import nwn1.init as Init;
        import nwn1.constants as Const;
        import core.object as Obj;

        fn main(target: Creature, selector: int): int {
            Init.init();
            if (selector == 0) {
                Cre.remove_feat(target, Const.feat_improved_parry);
                return NCre.get_skill_rank_full(target, Const.skill_parry, Obj.invalid);
            }
            if (selector == 1) {
                Cre.add_feat(target, Const.feat_improved_parry);
                return NCre.get_skill_rank_full(target, Const.skill_parry, Obj.invalid);
            }
            // Improved Parry must not leak into an unrelated skill.
            Cre.add_feat(target, Const.feat_improved_parry);
            return NCre.get_skill_rank_full(target, Const.skill_discipline, Obj.invalid);
        }
    )";

    COMBAT_RULE_HARNESS(harness, "test.nwn1_improved_parry", source);

    const int without = harness.call("main", 0);
    const int with = harness.call("main", 1);
    const int discipline_with = harness.call("main", 2);

    EXPECT_EQ(with, without + 4);

    // Re-check discipline with the feat removed to confirm the +4 was Parry-only.
    std::string_view discipline_source = R"(
        import nwn1.creature as NCre;
        import nwn1.creature_state as Cre;
        import nwn1.constants as Const;
        import core.object as Obj;

        fn main(target: Creature, _selector: int): int {
            Cre.remove_feat(target, Const.feat_improved_parry);
            return NCre.get_skill_rank_full(target, Const.skill_discipline, Obj.invalid);
        }
    )";
    auto* discipline_script = rt_ref.load_module_from_source(
        "test.nwn1_improved_parry_discipline", discipline_source);
    ASSERT_NE(discipline_script, nullptr);
    ASSERT_EQ(discipline_script->errors(), 0);
    CombatRuleHarness discipline_harness{&rt_ref, loaded_creature, discipline_script};
    EXPECT_EQ(discipline_with, discipline_harness.call("main", 0));
}

// Base-tier Resist Energy now resolves through mfeat_resist_energy, which had
// been declared and never populated.
TEST_F(SmallsEngineIntegration, Nwn1ResistEnergyResolvesThroughMasterFeat)
{
    std::string_view source = R"(
        import nwn1.creature_state as Cre;
        import nwn1.init as Init;
        import nwn1.master_feats as mfeat;
        import nwn1.constants as Const;

        fn main(target: Creature, selector: int): int {
            Init.init();
            if (selector == 0) {
                Cre.remove_feat(target, Const.feat_resist_energy_fire);
                return mfeat.resolve(target, Const.mfeat_resist_energy, Const.damage_type_fire);
            }
            if (selector == 1) {
                Cre.add_feat(target, Const.feat_resist_energy_fire);
                return mfeat.resolve(target, Const.mfeat_resist_energy, Const.damage_type_fire);
            }
            // Fire resistance must not answer for a different element.
            Cre.add_feat(target, Const.feat_resist_energy_fire);
            return mfeat.resolve(target, Const.mfeat_resist_energy, Const.damage_type_cold);
        }
    )";

    COMBAT_RULE_HARNESS(harness, "test.nwn1_resist_energy_mfeat", source);

    EXPECT_EQ(harness.call("main", 0), 0);
    EXPECT_EQ(harness.call("main", 1), 5);
    EXPECT_EQ(harness.call("main", 2), 0);
}

// Mechanical guard for the audit's systemic finding: a master-feat category
// whose registrations and consumers disagree can only ever resolve to 0 while
// looking implemented. This is the check that would have caught the
// weapon-category bug without an audit.
TEST_F(SmallsEngineIntegration, Nwn1MasterFeatRegistrationsAreSelfConsistent)
{
    std::string_view source = R"(
        import core.array as arr;
        import nwn1.init as Init;
        import nwn1.master_feats as mfeat;
        import nwn1.constants as Const;

        fn problem_count(): int {
            Init.init();
            return arr.len(mfeat.validate());
        }

        // Registration count for a category id, so a failure says which one.
        fn registrations(mf: int): int {
            Init.init();
            return mfeat.registration_count(Const.MasterFeat(mf));
        }

        fn bonus(mf: int): int {
            Init.init();
            return mfeat.bonus_of(Const.MasterFeat(mf));
        }
    )";

    auto& rt = nw::kernel::runtime();
    rt.add_module_path(fs::path("stdlib/nwn1"));
    auto* script = rt.load_module_from_source("test.nwn1_mfeat_validate", source);
    ASSERT_NE(script, nullptr);
    ASSERT_EQ(script->errors(), 0) << "Script has errors";

    auto call1 = [&](const char* fn, int arg) {
        nw::Vector<nw::smalls::Value> args;
        args.push_back(nw::smalls::Value::make_int(arg));
        const auto result = rt.execute_script(script, fn, args);
        EXPECT_TRUE(result.ok()) << result.error_message;
        return result.value.data.ival;
    };

    nw::Vector<nw::smalls::Value> no_args;
    const auto count_result = rt.execute_script(script, "problem_count", no_args);
    ASSERT_TRUE(count_result.ok()) << count_result.error_message;

    // Report the offending categories rather than just the count, so a failure
    // points at the category instead of sending the reader back to the guard.
    if (count_result.value.data.ival != 0) {
        constexpr int mfeat_arcane_defense = 7;
        constexpr int mfeat_epic_spell = 14;
        constexpr int mfeat_resist_energy_epic = 17;
        for (int mf = 0; mf < 18; ++mf) {
            const int registrations = call1("registrations", mf);
            const int bonus = call1("bonus", mf);
            const bool documented_inert = mf == mfeat_arcane_defense
                || mf == mfeat_epic_spell
                || mf == mfeat_resist_energy_epic;
            const bool consistent = documented_inert
                ? (registrations == 0 && bonus == 0)
                : (registrations > 0 && bonus != 0);
            EXPECT_TRUE(consistent)
                << "master feat " << mf << ": registrations=" << registrations
                << " bonus=" << bonus
                << (documented_inert ? " (documented inert)" : "");
        }
    }
    EXPECT_EQ(count_result.value.data.ival, 0);

    // Weapon-keyed categories must carry real base items, not only the
    // BaseItemType(-1) unarmed sentinel -- that is exactly how Weapon Focus and
    // friends silently did nothing for every real weapon.
    constexpr int mfeat_improved_crit = 0;
    constexpr int mfeat_weapon_focus = 1;
    constexpr int mfeat_weapon_spec = 2;
    constexpr int mfeat_weapon_of_choice = 9;
    constexpr int mfeat_weapon_focus_epic = 10;
    constexpr int mfeat_weapon_spec_epic = 11;
    constexpr int mfeat_overwhelming_crit = 12;
    constexpr int mfeat_devastating_crit = 13;
    for (const int mf : {mfeat_improved_crit, mfeat_weapon_focus, mfeat_weapon_spec,
             mfeat_weapon_of_choice, mfeat_weapon_focus_epic, mfeat_weapon_spec_epic,
             mfeat_overwhelming_crit, mfeat_devastating_crit}) {
        EXPECT_GT(call1("registrations", mf), 1)
            << "weapon-keyed master feat " << mf
            << " registers only the unarmed sentinel";
    }
}

// Negative damage immunity is vulnerability -- the target takes extra damage.
// damage_immunity_effect_delta() has always been able to return a negative
// delta; the smalls layer clamped it to 0 and threw the vulnerability away.
TEST_F(SmallsEngineIntegration, Nwn1NegativeDamageImmunityIsVulnerability)
{
    std::string_view source = R"(
        import core.object as Obj;
        import nwn1.combat as NC;
        import nwn1.effects as Eff;
        import nwn1.init as Init;
        import nwn1.constants as Const;

        fn main(target: Creature, selector: int): int {
            Init.init();

            if (selector == 0) {
                return NC.resolve_damage_immunity(target, Const.damage_type_fire, Obj.invalid);
            }
            if (selector == 1) {
                Obj.apply_effect(target, Eff.damage_immunity(Const.damage_type_fire, -50));
                return NC.resolve_damage_immunity(target, Const.damage_type_fire, Obj.invalid);
            }
            if (selector == 2) {
                // All of a weapon's applicable physical types being
                // vulnerabilities must survive the best-of-types pick, which
                // used to start its max at 0 and floored every negative away.
                Obj.apply_effect(target, Eff.damage_immunity(Const.damage_type_slashing, -25));
                return NC.resolve_damage_base_immunity(target, Obj.invalid, false, false, true);
            }
            if (selector == 3) {
                Obj.apply_effect(target, Eff.damage_immunity(Const.damage_type_acid, 50));
                return NC.resolve_damage_immunity(target, Const.damage_type_acid, Obj.invalid);
            }
            return 0;
        }
    )";

    COMBAT_RULE_HARNESS(harness, "test.nwn1_vulnerability", source);

    EXPECT_EQ(harness.call("main", 0), 0) << "no immunity effects means no delta";
    EXPECT_EQ(harness.call("main", 1), -50) << "a net-negative immunity must survive as vulnerability";
    EXPECT_EQ(harness.call("main", 2), -25) << "best-of-physical-types must be able to report a vulnerability";
    // Positive immunity must be untouched by the vulnerability change.
    EXPECT_EQ(harness.call("main", 3), 50) << "an immunity increase still resolves normally";
}

// A helpless target is flat-footed: it loses its dodge AC, and the
// target_state flat-footed bit (checked by Deflect Arrows and Sneak Attack, and
// previously never set by anything) is reported.
TEST_F(SmallsEngineIntegration, Nwn1HelplessTargetIsFlatFootedAndLosesDodgeArmorClass)
{
    std::string_view source = R"(
        import core.object as Obj;
        import nwn1.combat as NC;
        import nwn1.combat_primitives as Comb;
        import nwn1.effects as Eff;
        import nwn1.init as Init;
        import nwn1.modifier as Mod;
        import nwn1.constants as Const;
        from nwn1.propsets import { CreatureCombat };

        // Haste's +4 dodge is the simplest dodge source to stand up here.
        fn hasted_armor_class(target: Creature): int {
            var combat = get_propset!(CreatureCombat)(target);
            combat.hasted = 1;
            return Mod.compute_armor_class(target, Obj.invalid);
        }

        fn main(target: Creature, selector: int): int {
            Init.init();

            if (selector == 0) {
                var combat = get_propset!(CreatureCombat)(target);
                combat.hasted = 0;
                return Mod.compute_armor_class(target, Obj.invalid);
            }
            if (selector == 1) { return hasted_armor_class(target); }
            if (selector == 2) { return Comb.is_helpless(target) ? 1 : 0; }
            if (selector == 3) {
                Obj.apply_effect(target, Eff.paralyze());
                return Comb.is_helpless(target) ? 1 : 0;
            }
            if (selector == 4) { return hasted_armor_class(target); }
            if (selector == 5) {
                // The trace is the authoritative armor class on one attack
                // path, so it has to agree with compute_armor_class().
                return Mod.explain_armor_class(target, Obj.invalid).armor_class;
            }
            return 0;
        }
    )";

    COMBAT_RULE_HARNESS(harness, "test.nwn1_flat_footed", source);

    const int unhasted = harness.call("main", 0);
    const int hasted = harness.call("main", 1);
    EXPECT_EQ(hasted, unhasted + 4) << "haste contributes +4 dodge while not helpless";

    EXPECT_EQ(harness.call("main", 2), 0) << "fixture must start out able to act";
    EXPECT_EQ(harness.call("main", 3), 1) << "paralysis must read as helpless";

    const int hasted_while_helpless = harness.call("main", 4);
    EXPECT_EQ(hasted_while_helpless, unhasted) << "a helpless target keeps no dodge AC";
    EXPECT_EQ(harness.call("main", 5), hasted_while_helpless)
        << "explain_armor_class must match compute_armor_class";
}

// Flat-footed also has to reach combat's target_state, which is what Sneak
// Attack and Deflect Arrows actually consult.
TEST_F(SmallsEngineIntegration, Nwn1HelplessTargetReportsFlatFootedTargetState)
{
    auto& rt = nw::kernel::runtime();
    rt.add_module_path(fs::path("stdlib/nwn1"));

    auto* attacker = nw::kernel::objects().load_file<nw::Creature>(
        "test_data/user/development/drorry.utc");
    auto* target = nw::kernel::objects().load_file<nw::Creature>(
        "test_data/user/development/nw_chicken.utc");
    ASSERT_NE(attacker, nullptr);
    ASSERT_NE(target, nullptr);

    std::string_view source = R"(
        import core.object as Obj;
        import nwn1.combat as NC;
        import nwn1.effects as Eff;
        import nwn1.init as Init;

        const target_state_flatfooted = 128;

        fn main(attacker: Creature, target: Creature, apply_paralysis: int): int {
            Init.init();
            if (apply_paralysis != 0) {
                Obj.apply_effect(target, Eff.paralyze());
            }
            var state = NC.resolve_target_state(attacker, target, 4.0);
            return (state / target_state_flatfooted) % 2;
        }
    )";

    auto* script = rt.load_module_from_source("test.nwn1_flat_footed_state", source);
    ASSERT_NE(script, nullptr);
    ASSERT_EQ(script->errors(), 0) << "Script has errors";

    auto call = [&](int apply_paralysis) {
        nw::Vector<nw::smalls::Value> args;
        auto a = nw::smalls::Value::make_object(attacker->handle());
        a.type_id = rt.object_subtype_for_tag(attacker->handle().type);
        auto t = nw::smalls::Value::make_object(target->handle());
        t.type_id = rt.object_subtype_for_tag(target->handle().type);
        args.push_back(a);
        args.push_back(t);
        args.push_back(nw::smalls::Value::make_int(apply_paralysis));
        const auto result = rt.execute_script(script, "main", args);
        EXPECT_TRUE(result.ok()) << result.error_message;
        return result.value.data.ival;
    };

    EXPECT_EQ(call(0), 0) << "an unimpaired target is not flat-footed";
    EXPECT_EQ(call(1), 1) << "a paralyzed target must set the flat-footed bit";
}

// Damage application and the death effect. Nothing in the attack pipeline wrote
// hit points before this, so a resolved attack had no consequence at all.
TEST_F(SmallsEngineIntegration, Nwn1DamageApplicationAndDeathEffectReachHitPoints)
{
    std::string_view source = R"(
        import core.object as Obj;
        import nwn1.effects as Eff;
        import nwn1.hitpoints as HP;
        import nwn1.init as Init;
        from nwn1.propsets import { CreatureHealth };

        fn main(target: Creature, selector: int): int {
            Init.init();
            var health = get_propset!(CreatureHealth)(target);

            if (selector == 0) { return HP.get_current_hitpoints(target); }
            if (selector == 1) { return HP.apply_damage(target, 3); }
            if (selector == 2) { return health.hp_current; }
            if (selector == 3) {
                // Overkill is clamped, and the return value reports what was
                // actually removed rather than what was asked for.
                return HP.apply_damage(target, 100000);
            }
            if (selector == 4) { return health.hp_current; }
            if (selector == 5) {
                HP.heal_damage(target, 100000);
                return health.hp_current > 0 ? 1 : 0;
            }
            if (selector == 6) {
                Obj.apply_effect(target, Eff.death());
                return health.hp_current;
            }
            // Damage below 1 must be a no-op, not a heal.
            return HP.apply_damage(target, 0);
        }
    )";

    COMBAT_RULE_HARNESS(harness, "test.nwn1_damage_application", source);

    const int start_hp = harness.call("main", 0);
    ASSERT_GT(start_hp, 3) << "fixture needs headroom for this to mean anything";

    EXPECT_EQ(harness.call("main", 1), 3);
    EXPECT_EQ(harness.call("main", 2), start_hp - 3);

    EXPECT_EQ(harness.call("main", 3), start_hp - 3) << "overkill reports only what was removed";
    EXPECT_EQ(harness.call("main", 4), 0);

    EXPECT_EQ(harness.call("main", 5), 1) << "healing must bring the fixture back";
    EXPECT_EQ(harness.call("main", 6), 0) << "the death effect drops the target to 0 hit points";
    EXPECT_EQ(harness.call("main", 7), 0) << "non-positive damage is a no-op";
}

// Evasion / Improved Evasion change what a Reflex save means for damage.
// The save roll is random, so this pins the *set* of reachable outcomes over
// many trials rather than any single roll.
TEST_F(SmallsEngineIntegration, Nwn1EvasionChangesReflexDamageOutcomes)
{
    std::string_view source = R"(
        import core.bit as bit;
        import core.object as Obj;
        import nwn1.creature_state as Cre;
        import nwn1.init as Init;
        import nwn1.saving_throws as Saves;
        import nwn1.constants as Const;

        const amount = 10;

        // Bit 0: saw 0 damage. Bit 1: saw half. Bit 2: saw full.
        fn outcomes(target: Creature, selector: int): int {
            Init.init();
            Cre.remove_feat(target, Const.feat_evasion);
            Cre.remove_feat(target, Const.feat_improved_evasion);
            if (selector == 1) { Cre.add_feat(target, Const.feat_evasion); }
            if (selector == 2) { Cre.add_feat(target, Const.feat_improved_evasion); }

            var seen = 0;
            for (var i = 0; i < 400; i += 1) {
                var taken = Saves.resolve_reflex_damage(
                    target, 10, amount, Const.saving_throw_vs_all, Obj.invalid);
                if (taken == 0) { seen = bit.or(seen, 1); }
                elif (taken == amount / 2) { seen = bit.or(seen, 2); }
                elif (taken == amount) { seen = bit.or(seen, 4); }
                else { return -1; }
            }
            return seen;
        }
    )";

    COMBAT_RULE_HARNESS(harness, "test.nwn1_evasion", source);

    // Both a natural 1 and a natural 20 are reachable in 400 trials, so each
    // configuration must show exactly its two legal outcomes.
    EXPECT_EQ(harness.call("outcomes", 0), 2 | 4) << "no feat: half on save, full on failure";
    EXPECT_EQ(harness.call("outcomes", 1), 1 | 4) << "Evasion: none on save, full on failure";
    EXPECT_EQ(harness.call("outcomes", 2), 1 | 2) << "Improved Evasion: none on save, half on failure";
}

// The two save-or-die rules. Both are random, so each is pinned by "never
// without the feat, and reachable with it".
TEST_F(SmallsEngineIntegration, Nwn1SaveOrDieRulesRequireTheirFeatAndCanFire)
{
    std::string_view source = R"(
        import nwn1.combat as NC;
        import nwn1.creature_state as Cre;
        import nwn1.init as Init;
        import nwn1.master_feats as mfeat;
        import nwn1.constants as Const;

        fn death_attack_kills(attacker: Creature, target: Creature, trials: int): int {
            Init.init();
            var kills = 0;
            for (var i = 0; i < trials; i += 1) {
                if (NC.resolve_death_attack_kill(attacker, target)) { kills += 1; }
            }
            return kills;
        }

        fn death_attack_dc(attacker: Creature, _unused: int): int {
            Init.init();
            return NC.death_attack_dc(attacker);
        }

        fn assassin_levels(attacker: Creature, _unused: int): int {
            return Cre.get_level_by_class(attacker, Const.class_type_assassin);
        }

        // Devastating Critical's data wiring: the feat must resolve for a real
        // base item, which is what the headline audit bug broke.
        fn devastating_critical_registered(_attacker: Creature, _unused: int): int {
            Init.init();
            return mfeat.get(Const.mfeat_devastating_crit, Const.base_item_longsword)
                != Const.feat_type_invalid ? 1 : 0;
        }

        fn devastating_critical_dc(attacker: Creature, _unused: int): int {
            Init.init();
            return NC.devastating_critical_dc(attacker);
        }
    )";

    auto& rt = nw::kernel::runtime();
    rt.add_module_path(fs::path("stdlib/nwn1"));
    auto* script = rt.load_module_from_source("test.nwn1_save_or_die", source);
    ASSERT_NE(script, nullptr);
    ASSERT_EQ(script->errors(), 0) << "Script has errors";

    auto* attacker = nw::kernel::objects().load_file<nw::Creature>(
        "test_data/user/development/drorry.utc");
    auto* target = nw::kernel::objects().load_file<nw::Creature>(
        "test_data/user/development/nw_chicken.utc");
    ASSERT_NE(attacker, nullptr);
    ASSERT_NE(target, nullptr);

    auto obj_arg = [&](nw::Creature* cre) {
        auto value = nw::smalls::Value::make_object(cre->handle());
        value.type_id = rt.object_subtype_for_tag(cre->handle().type);
        return value;
    };

    auto call_pair = [&](const char* fn, int second) {
        nw::Vector<nw::smalls::Value> args;
        args.push_back(obj_arg(attacker));
        args.push_back(nw::smalls::Value::make_int(second));
        const auto result = rt.execute_script(script, fn, args);
        EXPECT_TRUE(result.ok()) << result.error_message;
        return result.value.data.ival;
    };

    // Devastating Critical: the per-base-item registration must exist, and the
    // DC must follow 10 + half level + Strength modifier.
    EXPECT_EQ(call_pair("devastating_critical_registered", 0), 1)
        << "mfeat_devastating_crit must resolve for a real base item";
    EXPECT_GE(call_pair("devastating_critical_dc", 0), 10);

    // Death Attack: no assassin levels on the fixture means it must never fire.
    const int assassin_levels = call_pair("assassin_levels", 0);
    nw::Vector<nw::smalls::Value> trial_args;
    trial_args.push_back(obj_arg(attacker));
    trial_args.push_back(obj_arg(target));
    trial_args.push_back(nw::smalls::Value::make_int(200));
    const auto kills = rt.execute_script(script, "death_attack_kills", trial_args);
    ASSERT_TRUE(kills.ok()) << kills.error_message;

    if (assassin_levels <= 0) {
        EXPECT_EQ(kills.value.data.ival, 0)
            << "Death Attack must not fire without assassin levels";
    } else {
        EXPECT_GT(kills.value.data.ival, 0) << "Death Attack must be able to kill";
        EXPECT_LT(kills.value.data.ival, 200) << "a natural 20 always saves";
    }
    EXPECT_GE(call_pair("death_attack_dc", 0), 10);
}

// Ammunition is spent per ranged attack, and an empty quiver means no attack.
TEST_F(SmallsEngineIntegration, Nwn1RangedAttacksConsumeAmmunition)
{
    std::string_view source = R"(
        import nwn1.baseitems as BaseItems;
        import nwn1.combat as NC;
        import nwn1.init as Init;
        import nwn1.constants as Const;

        fn main(target: Creature, selector: int): int {
            Init.init();
            // Melee weapons need no ammunition and must never be blocked.
            if (selector == 0) {
                return NC.consume_ammunition(target, Const.base_item_longsword) ? 1 : 0;
            }
            // A bow with no quiver equipped cannot shoot.
            if (selector == 1) {
                return NC.consume_ammunition(target, Const.base_item_longbow) ? 1 : 0;
            }
            if (selector == 2) { return BaseItems.ammunition_type(Const.base_item_longbow); }
            if (selector == 3) { return BaseItems.ammunition_type(Const.base_item_longsword); }
            if (selector == 4) { return BaseItems.arcane_spell_failure(Const.base_item_towershield); }
            if (selector == 5) { return BaseItems.arcane_spell_failure(Const.base_item_smallshield); }
            return BaseItems.arcane_spell_failure(Const.base_item_longsword);
        }
    )";

    COMBAT_RULE_HARNESS(harness, "test.nwn1_ammunition", source);

    EXPECT_EQ(harness.call("main", 0), 1) << "melee needs no ammunition";
    EXPECT_EQ(harness.call("main", 1), 0) << "a bow with no arrows cannot attack";
    EXPECT_EQ(harness.call("main", 2), 1) << "longbow draws arrows (AmmunitionType 1)";
    EXPECT_EQ(harness.call("main", 3), -1) << "a longsword has no ammunition type";

    // Shield arcane spell failure, straight from baseitems.2da.
    EXPECT_EQ(harness.call("main", 4), 50) << "tower shield";
    EXPECT_EQ(harness.call("main", 5), 5) << "small shield";
    EXPECT_EQ(harness.call("main", 6), 0) << "a longsword contributes none";
}

// Great Fortitude, Iron Will and Lightning Reflexes (and their epic versions)
// were absent from the rules entirely, and mod_type_save had no dispatch at
// all, so no feat could have granted a save bonus even if it had been declared.
TEST_F(SmallsEngineIntegration, Nwn1SaveBonusFeatsReachSavingThrows)
{
    std::string_view source = R"(
        import core.object as Obj;
        import nwn1.creature_state as Cre;
        import nwn1.init as Init;
        import nwn1.saving_throws as Saves;
        import nwn1.constants as Const;

        fn clear(target: Creature) {
            Cre.remove_feat(target, Const.feat_great_fortitude);
            Cre.remove_feat(target, Const.feat_iron_will);
            Cre.remove_feat(target, Const.feat_lightning_reflexes);
            Cre.remove_feat(target, Const.feat_epic_fortitude);
            Cre.remove_feat(target, Const.feat_epic_will);
            Cre.remove_feat(target, Const.feat_epic_reflexes);
        }

        fn save_of(target: Creature, which: int): int {
            var save = Const.saving_throw_fort;
            if (which == 1) { save = Const.saving_throw_reflex; }
            if (which == 2) { save = Const.saving_throw_will; }
            return Saves.get_saving_throw(target, save, Const.saving_throw_vs_all, Obj.invalid, false);
        }

        // selector: 0-2 baseline fort/reflex/will, 3-5 with the +2 feat,
        // 6-8 with base+epic stacked, 9-11 base save with the +2 feat held.
        fn main(target: Creature, selector: int): int {
            Init.init();
            clear(target);

            if (selector < 3) { return save_of(target, selector); }

            if (selector < 6) {
                var which = selector - 3;
                if (which == 0) { Cre.add_feat(target, Const.feat_great_fortitude); }
                if (which == 1) { Cre.add_feat(target, Const.feat_lightning_reflexes); }
                if (which == 2) { Cre.add_feat(target, Const.feat_iron_will); }
                return save_of(target, which);
            }

            if (selector < 9) {
                var which = selector - 6;
                if (which == 0) {
                    Cre.add_feat(target, Const.feat_great_fortitude);
                    Cre.add_feat(target, Const.feat_epic_fortitude);
                }
                if (which == 1) {
                    Cre.add_feat(target, Const.feat_lightning_reflexes);
                    Cre.add_feat(target, Const.feat_epic_reflexes);
                }
                if (which == 2) {
                    Cre.add_feat(target, Const.feat_iron_will);
                    Cre.add_feat(target, Const.feat_epic_will);
                }
                return save_of(target, which);
            }

            // Feat bonuses must stay out of the base save.
            var which_base = selector - 9;
            if (which_base == 0) { Cre.add_feat(target, Const.feat_great_fortitude); }
            if (which_base == 1) { Cre.add_feat(target, Const.feat_lightning_reflexes); }
            if (which_base == 2) { Cre.add_feat(target, Const.feat_iron_will); }
            var save = Const.saving_throw_fort;
            if (which_base == 1) { save = Const.saving_throw_reflex; }
            if (which_base == 2) { save = Const.saving_throw_will; }
            return Saves.get_saving_throw(target, save, Const.saving_throw_vs_all, Obj.invalid, true);
        }

        // A Fortitude feat must not leak into the other two saves.
        fn cross_talk(target: Creature, which: int): int {
            Init.init();
            clear(target);
            Cre.add_feat(target, Const.feat_great_fortitude);
            return save_of(target, which);
        }
    )";

    COMBAT_RULE_HARNESS(harness, "test.nwn1_save_feats", source);

    const char* names[] = {"fortitude", "reflex", "will"};
    for (int which = 0; which < 3; ++which) {
        SCOPED_TRACE(names[which]);
        const int baseline = harness.call("main", which);
        EXPECT_EQ(harness.call("main", 3 + which), baseline + 2) << "the +2 feat";
        EXPECT_EQ(harness.call("main", 6 + which), baseline + 6) << "epic stacks on the base feat";
        EXPECT_EQ(harness.call("main", 9 + which), baseline)
            << "base saves exclude feat bonuses";
    }

    // Only Fortitude is held; the other two must be unchanged from baseline.
    const int fort_base = harness.call("main", 0);
    const int reflex_base = harness.call("main", 1);
    const int will_base = harness.call("main", 2);
    EXPECT_EQ(harness.call("cross_talk", 0), fort_base + 2);
    EXPECT_EQ(harness.call("cross_talk", 1), reflex_base);
    EXPECT_EQ(harness.call("cross_talk", 2), will_base);
}

// Combat modes checked nothing, so any creature could use Expertise, Improved
// Expertise, Power Attack or Improved Power Attack without the feat. can_use()
// gates the Rapid Shot / Flurry extra attack, so this was handing out free
// attacks, not just mislabelling a mode.
TEST_F(SmallsEngineIntegration, Nwn1CombatModesRequireTheirFeat)
{
    std::string_view source = R"(
        import core.item as Item;
        import nwn1.baseitems as BaseItems;
        import nwn1.combat_modes as modes;
        import nwn1.creature_state as Cre;
        import nwn1.init as Init;
        import nwn1.item as NwnItem;
        import nwn1.constants as Const;

        fn clear(target: Creature) {
            Cre.remove_feat(target, Const.feat_expertise);
            Cre.remove_feat(target, Const.feat_improved_expertise);
            Cre.remove_feat(target, Const.feat_power_attack);
            Cre.remove_feat(target, Const.feat_improved_power_attack);
            Cre.remove_feat(target, Const.feat_rapid_shot);
            Cre.remove_feat(target, Const.feat_flurry_of_blows);
        }

        fn mode_of(which: int): int {
            if (which == 0) { return Const.combat_mode_expertise; }
            if (which == 1) { return Const.combat_mode_improved_expertise; }
            if (which == 2) { return Const.combat_mode_power_attack; }
            return Const.combat_mode_improved_power_attack;
        }

        fn grant(target: Creature, which: int) {
            if (which == 0) { Cre.add_feat(target, Const.feat_expertise); }
            if (which == 1) { Cre.add_feat(target, Const.feat_improved_expertise); }
            if (which == 2) { Cre.add_feat(target, Const.feat_power_attack); }
            if (which == 3) { Cre.add_feat(target, Const.feat_improved_power_attack); }
        }

        fn without_feat(target: Creature, which: int): int {
            Init.init();
            clear(target);
            return modes.can_use(mode_of(which), target) ? 1 : 0;
        }

        fn with_feat(target: Creature, which: int): int {
            Init.init();
            clear(target);
            grant(target, which);
            return modes.can_use(mode_of(which), target) ? 1 : 0;
        }

        // Rapid Shot needs the feat *and* a ranged weapon; report each half so
        // the assertion does not depend on the fixture's loadout.
        fn rapid_shot_state(target: Creature, selector: int): int {
            Init.init();
            clear(target);
            if (selector >= 1) { Cre.add_feat(target, Const.feat_rapid_shot); }
            if (selector == 2) {
                var rh = NwnItem.get_baseitem_type(
                    Item.get_equipped_item(target, Const.equip_index_righthand));
                return BaseItems.ranged(rh) ? 1 : 0;
            }
            return modes.can_use(Const.combat_mode_rapid_shot, target) ? 1 : 0;
        }

        // Parry is deliberately not feat-gated: NWN gates it on the skill.
        fn parry_open(target: Creature, _unused: int): int {
            Init.init();
            clear(target);
            return modes.can_use(Const.combat_mode_parry, target) ? 1 : 0;
        }
    )";

    COMBAT_RULE_HARNESS(harness, "test.nwn1_mode_feat_gating", source);

    const char* names[] = {"expertise", "improved expertise", "power attack",
        "improved power attack"};
    for (int which = 0; which < 4; ++which) {
        SCOPED_TRACE(names[which]);
        EXPECT_EQ(harness.call("without_feat", which), 0) << "unusable without the feat";
        EXPECT_EQ(harness.call("with_feat", which), 1) << "usable with the feat";
    }

    EXPECT_EQ(harness.call("rapid_shot_state", 0), 0) << "no feat means no Rapid Shot";
    const int has_ranged = harness.call("rapid_shot_state", 2);
    EXPECT_EQ(harness.call("rapid_shot_state", 1), has_ranged)
        << "with the feat, Rapid Shot tracks whether a ranged weapon is equipped";

    EXPECT_EQ(harness.call("parry_open", 0), 1) << "Parry is not feat-gated";
}

// Alertness, Combat Casting and the racial skill affinities were absent from
// the rules entirely, and races.smalls has no skill handling, so none of them
// had any path to a skill rank.
TEST_F(SmallsEngineIntegration, Nwn1PassiveSkillBonusFeatsReachSkillRanks)
{
    std::string_view source = R"(
        import core.array as arr;
        import core.object as Obj;
        import nwn1.creature as NCre;
        import nwn1.creature_state as Cre;
        import nwn1.init as Init;
        import nwn1.constants as Const;

        fn feat_of(which: int): Const.Feat {
            if (which == 0) { return Const.feat_alertness; }
            if (which == 1) { return Const.feat_combat_casting; }
            if (which == 2) { return Const.feat_skill_affinity_listen; }
            if (which == 3) { return Const.feat_skill_affinity_spot; }
            if (which == 4) { return Const.feat_skill_affinity_search; }
            if (which == 5) { return Const.feat_skill_affinity_concentration; }
            if (which == 6) { return Const.feat_skill_affinity_lore; }
            if (which == 7) { return Const.feat_skill_affinity_move_silently; }
            if (which == 8) { return Const.feat_partial_skill_affinity_listen; }
            if (which == 9) { return Const.feat_partial_skill_affinity_search; }
            return Const.feat_partial_skill_affinity_spot;
        }

        fn clear(target: Creature) {
            for (var i = 0; i < 11; i += 1) {
                Cre.remove_feat(target, feat_of(i));
            }
        }

        fn skill_of(which: int): Const.Skill {
            if (which == 0) { return Const.skill_listen; }
            if (which == 1) { return Const.skill_spot; }
            if (which == 2) { return Const.skill_search; }
            if (which == 3) { return Const.skill_concentration; }
            if (which == 4) { return Const.skill_lore; }
            return Const.skill_move_silently;
        }

        fn rank(target: Creature, skill: int): int {
            return NCre.get_skill_rank_full(target, skill_of(skill), Obj.invalid);
        }

        fn baseline(target: Creature, skill: int): int {
            Init.init();
            clear(target);
            return rank(target, skill);
        }

        // Grant feat `which`, then read skill `skill`. Encoded as which*16+skill
        // so one entry point covers the whole matrix.
        fn with_feat(target: Creature, packed: int): int {
            Init.init();
            clear(target);
            Cre.add_feat(target, feat_of(packed / 16));
            return rank(target, packed % 16);
        }
    )";

    COMBAT_RULE_HARNESS(harness, "test.nwn1_skill_bonus_feats", source);

    enum Skill { kListen = 0,
        kSpot,
        kSearch,
        kConcentration,
        kLore,
        kMoveSilently };

    int base[6];
    for (int skill = 0; skill < 6; ++skill) {
        base[skill] = harness.call("baseline", skill);
    }

    // feat index -> {skill, expected bonus}
    struct Expect {
        int feat;
        int skill;
        int bonus;
        const char* name;
    };
    const Expect cases[] = {
        {0, kListen, 2, "Alertness -> Listen"},
        {0, kSpot, 2, "Alertness -> Spot"},
        // Combat Casting cancels a situational -4 when casting defensively; it
        // is not a flat bonus, and neither the penalty nor defensive casting
        // exists yet, so it must contribute nothing rather than something.
        {1, kConcentration, 0, "Combat Casting -> Concentration (no flat bonus)"},
        {2, kListen, 2, "Skill Affinity: Listen"},
        {3, kSpot, 2, "Skill Affinity: Spot"},
        {4, kSearch, 2, "Skill Affinity: Search"},
        {5, kConcentration, 2, "Skill Affinity: Concentration"},
        {6, kLore, 2, "Skill Affinity: Lore"},
        {7, kMoveSilently, 2, "Skill Affinity: Move Silently"},
        {8, kListen, 1, "Partial Skill Affinity: Listen"},
        {9, kSearch, 1, "Partial Skill Affinity: Search"},
        {10, kSpot, 1, "Partial Skill Affinity: Spot"},
    };

    for (const Expect& e : cases) {
        SCOPED_TRACE(e.name);
        EXPECT_EQ(harness.call("with_feat", e.feat * 16 + e.skill),
            base[e.skill] + e.bonus);
    }

    // Alertness must not leak into an unrelated skill.
    EXPECT_EQ(harness.call("with_feat", 0 * 16 + kLore), base[kLore])
        << "Alertness touches only Listen and Spot";
    EXPECT_EQ(harness.call("with_feat", 1 * 16 + kListen), base[kListen]);
}

// Disarm / Improved Disarm were absent from the rules, and special attacks had
// the same unguarded-usable hole the combat modes did: special_attack.usable()
// returns true for anything unregistered, so Knockdown was available to any
// creature regardless of feats.
TEST_F(SmallsEngineIntegration, Nwn1DisarmAndSpecialAttackFeatGating)
{
    auto& rt = nw::kernel::runtime();
    rt.add_module_path(fs::path("stdlib/nwn1"));

    auto* attacker = nw::kernel::objects().load_file<nw::Creature>(
        "test_data/user/development/drorry.utc");
    auto* target = nw::kernel::objects().load_file<nw::Creature>(
        "test_data/user/development/dexweapfin.utc");
    ASSERT_NE(attacker, nullptr);
    ASSERT_NE(target, nullptr);

    std::string_view source = R"(
        import core.item as Item;
        import core.object as Obj;
        import nwn1.combat as NC;
        import nwn1.creature_state as Cre;
        import nwn1.init as Init;
        import nwn1.special_attack as SA;
        import nwn1.constants as Const;

        fn target_is_armed(_attacker: Creature, target: Creature, _selector: int): int {
            Init.init();
            return (Item.get_equipped_item(target, Const.equip_index_righthand) as object)
                != Obj.invalid ? 1 : 0;
        }

        // Feat gating, which is independent of any roll.
        fn usable(attacker: Creature, target: Creature, selector: int): int {
            Init.init();
            Cre.remove_feat(attacker, Const.feat_knockdown);
            Cre.remove_feat(attacker, Const.feat_improved_knockdown);
            Cre.remove_feat(attacker, Const.feat_disarm);
            Cre.remove_feat(attacker, Const.feat_improved_disarm);

            var feat = Const.feat_knockdown;
            if (selector % 4 == 1) { feat = Const.feat_improved_knockdown; }
            if (selector % 4 == 2) { feat = Const.feat_disarm; }
            if (selector % 4 == 3) { feat = Const.feat_improved_disarm; }

            if (selector >= 4) { Cre.add_feat(attacker, feat); }
            return SA.usable(feat as int, attacker, target) ? 1 : 0;
        }

        // A disarm against an unarmed target can never succeed, whatever the
        // roll -- there is nothing to take.
        fn disarm_unarmed_target(attacker: Creature, target: Creature, trials: int): int {
            Init.init();
            Item.unequip_item_in_slot(target, Const.equip_index_righthand);
            var successes = 0;
            for (var i = 0; i < trials; i += 1) {
                if (NC.resolve_disarm(attacker, target, 1000)) { successes += 1; }
            }
            return successes;
        }

        // With an unbeatable DC the armed target is disarmed, exactly once --
        // the second attempt finds the hand already empty.
        fn disarm_twice(attacker: Creature, target: Creature, _unused: int): int {
            Init.init();
            var first = NC.resolve_disarm(attacker, target, 1000) ? 1 : 0;
            var second = NC.resolve_disarm(attacker, target, 1000) ? 1 : 0;
            return first * 10 + second;
        }

        // The weapon must still exist on the target, in inventory, not orphaned.
        fn weapon_in_inventory(_attacker: Creature, target: Creature, _unused: int): int {
            var items = Item.inventory_items(target);
            var count = 0;
            for (var it in items) { count += 1; }
            return count;
        }
    )";

    auto* script = rt.load_module_from_source("test.nwn1_disarm", source);
    ASSERT_NE(script, nullptr);
    ASSERT_EQ(script->errors(), 0) << "Script has errors";

    auto call = [&](const char* fn, int selector) {
        nw::Vector<nw::smalls::Value> args;
        auto a = nw::smalls::Value::make_object(attacker->handle());
        a.type_id = rt.object_subtype_for_tag(attacker->handle().type);
        auto t = nw::smalls::Value::make_object(target->handle());
        t.type_id = rt.object_subtype_for_tag(target->handle().type);
        args.push_back(a);
        args.push_back(t);
        args.push_back(nw::smalls::Value::make_int(selector));
        const auto result = rt.execute_script(script, fn, args);
        EXPECT_TRUE(result.ok()) << result.error_message;
        return result.value.data.ival;
    };

    const char* names[] = {"knockdown", "improved knockdown", "disarm",
        "improved disarm"};
    for (int which = 0; which < 4; ++which) {
        SCOPED_TRACE(names[which]);
        EXPECT_EQ(call("usable", which), 0) << "unusable without the feat";
        EXPECT_EQ(call("usable", 4 + which), 1) << "usable with the feat";
    }

    ASSERT_EQ(call("target_is_armed", 0), 1) << "fixture must start armed";

    const int inventory_before = call("weapon_in_inventory", 0);
    EXPECT_EQ(call("disarm_twice", 0), 10)
        << "an unbeatable DC disarms once; the second attempt has nothing to take";
    EXPECT_EQ(call("target_is_armed", 0), 0) << "the hand is empty afterwards";
    EXPECT_EQ(call("weapon_in_inventory", 0), inventory_before + 1)
        << "the weapon must be re-homed in the target's inventory, not orphaned";

    EXPECT_EQ(call("disarm_unarmed_target", 50), 0)
        << "an unarmed target can never be disarmed";
}

// Effect durations were stored and never acted on. EventType::remove_effect is
// fully implemented in EventSystem::process(), but nothing ever scheduled one,
// so every effect was permanent regardless of its duration -- including the
// helpless conditions that make a target flat-footed.
TEST_F(SmallsEngineIntegration, Nwn1EffectDurationsExpireOnTheTickClock)
{
    std::string_view source = R"(
        import core.effects as eff;
        import core.object as Obj;
        import nwn1.combat_primitives as Comb;
        import nwn1.effects as Eff;
        import nwn1.init as Init;

        fn apply_timed_paralysis(target: Creature, _unused: int): int {
            Init.init();
            Obj.apply_effect(target, Eff.paralyze(2.0));
            return Comb.is_helpless(target) ? 1 : 0;
        }

        fn apply_permanent_paralysis(target: Creature, _unused: int): int {
            Init.init();
            Obj.apply_effect(target, Eff.paralyze());
            return Comb.is_helpless(target) ? 1 : 0;
        }

        fn helpless(target: Creature, _unused: int): int {
            return Comb.is_helpless(target) ? 1 : 0;
        }

        fn duration_round_trips(target: Creature, _unused: int): int {
            Init.init();
            var e = Eff.paralyze(3.5);
            // Scaled to avoid comparing floats in the harness.
            var seconds = eff.get_duration(e);
            eff.destroy(e);
            return (seconds * 10.0) as int;
        }
    )";

    COMBAT_RULE_HARNESS(harness, "test.nwn1_effect_expiry", source);
    auto& events = nw::kernel::events();

    EXPECT_EQ(harness.call("duration_round_trips", 0), 35)
        << "a duration set in script must reach the native effect";

    // A two-second paralysis at 60 ticks/s expires at tick 120.
    ASSERT_EQ(harness.call("apply_timed_paralysis", 0), 1) << "paralysis applies";

    const uint64_t start = events.current_tick();
    events.advance(119);
    events.process();
    EXPECT_EQ(harness.call("helpless", 0), 1)
        << "still paralyzed one tick before expiry";

    events.advance(1);
    events.process();
    EXPECT_EQ(harness.call("helpless", 0), 0)
        << "paralysis must end once its duration elapses";
    EXPECT_GE(events.current_tick() - start, 120u);

    // Zero duration stays permanent, so an indefinite condition is still
    // expressible -- and so this test cannot pass by everything expiring.
    ASSERT_EQ(harness.call("apply_permanent_paralysis", 0), 1);
    events.advance(60 * 60 * 24);
    events.process();
    EXPECT_EQ(harness.call("helpless", 0), 1)
        << "a zero duration means permanent, even a simulated day later";
}

// Three feats verified against the game's own descriptions in dialog.tlk, each
// of which turned out to need nothing the engine was missing.
TEST_F(SmallsEngineIntegration, Nwn1SkillMasteryAndSlipperyMind)
{
    std::string_view source = R"(
        import core.object as Obj;
        import nwn1.creature as NCre;
        import nwn1.creature_state as Cre;
        import nwn1.init as Init;
        import nwn1.saving_throws as Saves;
        import nwn1.constants as Const;

        // Skill Mastery takes 20 on Disable Trap / Open Lock / Set Trap, so a
        // DC that a 20 reaches must always succeed, and a DC beyond even that
        // must always fail. Counted over trials because the no-feat case rolls.
        fn open_lock_successes(target: Creature, packed: int): int {
            Init.init();
            Cre.remove_feat(target, Const.feat_skill_mastery);
            if (packed / 1000 == 1) { Cre.add_feat(target, Const.feat_skill_mastery); }
            const dc = packed % 1000;
            var hits = 0;
            for (var i = 0; i < 200; i += 1) {
                if (NCre.resolve_skill_check(target, Const.skill_open_lock, dc, Obj.invalid)) {
                    hits += 1;
                }
            }
            return hits;
        }

        // Skill Mastery must not reach an unlisted skill.
        fn discipline_successes(target: Creature, dc: int): int {
            Init.init();
            Cre.add_feat(target, Const.feat_skill_mastery);
            var hits = 0;
            for (var i = 0; i < 200; i += 1) {
                if (NCre.resolve_skill_check(target, Const.skill_discipline, dc, Obj.invalid)) {
                    hits += 1;
                }
            }
            return hits;
        }

        fn rank_of(target: Creature, which: int): int {
            Init.init();
            if (which == 0) {
                return NCre.get_skill_rank_full(target, Const.skill_open_lock, Obj.invalid);
            }
            return NCre.get_skill_rank_full(target, Const.skill_discipline, Obj.invalid);
        }

        // Slippery Mind rerolls a failed Will save versus mind-affecting
        // spells. Two chances beat one, so successes must rise -- and only for
        // that save and that category.
        fn will_mind_successes(target: Creature, packed: int): int {
            Init.init();
            Cre.remove_feat(target, Const.feat_slippery_mind);
            if (packed / 1000 == 1) { Cre.add_feat(target, Const.feat_slippery_mind); }
            const dc = packed % 1000;
            var hits = 0;
            for (var i = 0; i < 400; i += 1) {
                if (Saves.resolve_saving_throw(target, Const.saving_throw_will, dc,
                        Const.saving_throw_vs_mind_spells, Obj.invalid)) {
                    hits += 1;
                }
            }
            return hits;
        }

        fn fort_mind_successes(target: Creature, packed: int): int {
            Init.init();
            Cre.remove_feat(target, Const.feat_slippery_mind);
            if (packed / 1000 == 1) { Cre.add_feat(target, Const.feat_slippery_mind); }
            const dc = packed % 1000;
            var hits = 0;
            for (var i = 0; i < 400; i += 1) {
                if (Saves.resolve_saving_throw(target, Const.saving_throw_fort, dc,
                        Const.saving_throw_vs_mind_spells, Obj.invalid)) {
                    hits += 1;
                }
            }
            return hits;
        }
    )";

    COMBAT_RULE_HARNESS(harness, "test.nwn1_skill_mastery_slippery_mind", source);

    // A DC exactly at rank + 20 is reachable only by rolling a 20.
    const int lock_rank = harness.call("rank_of", 0);
    const int reachable_only_by_twenty = lock_rank + 20;

    EXPECT_EQ(harness.call("open_lock_successes", 1000 + reachable_only_by_twenty), 200)
        << "take 20 must always clear a DC of rank + 20";
    const int without = harness.call("open_lock_successes", reachable_only_by_twenty);
    EXPECT_LT(without, 200)
        << "without the feat the same DC needs a natural 20 and must sometimes fail";

    // Beyond rank + 20 nothing succeeds, feat or not.
    EXPECT_EQ(harness.call("open_lock_successes", 1000 + reachable_only_by_twenty + 1), 0)
        << "take 20 is not a bonus; an unreachable DC still fails";

    // Discipline is not one of the three listed skills.
    const int disc_rank = harness.call("rank_of", 1);
    EXPECT_LT(harness.call("discipline_successes", disc_rank + 20), 200)
        << "Skill Mastery must not reach an unlisted skill";

    // Slippery Mind: a mid DC, where a reroll clearly helps.
    const int mid_dc = 15;
    const int will_without = harness.call("will_mind_successes", mid_dc);
    const int will_with = harness.call("will_mind_successes", 1000 + mid_dc);
    EXPECT_GT(will_with, will_without)
        << "a reroll on failure must raise the success count over 400 trials";

    // The reroll is scoped to Will saves; Fortitude must be unaffected.
    const int fort_without = harness.call("fort_mind_successes", mid_dc);
    const int fort_with = harness.call("fort_mind_successes", 1000 + mid_dc);
    EXPECT_LT(std::abs(fort_with - fort_without), 120)
        << "Fortitude gets no reroll, so holding the feat must not shift it materially";
}

// On-hit weapon properties resolve through iprp_onhit.2da by label, not by
// hardcoded row id. Row ids are data: a module may reorder, trim or extend the
// table, and base NWN itself leaves a gap in it, so binding behaviour to a row
// number would silently attach the wrong effect.
//
// The fixtures behind this test are synthetic and deliberately put the labels
// at *different* rows than the shipping game does. That is the point: if any of
// this were hardcoded to the real ids, these assertions would fail. No game
// data is used.
TEST_F(SmallsEngineIntegration, Nwn1OnHitPropertiesResolveByLabelFromTable)
{
    std::string_view source = R"(
        import core.array as arr;
        import nwn1.init as Init;
        import nwn1.on_hit as on_hit;
        import nwn1.onhit_tables as tables;

        // Selector rather than a string argument, so the test does not have to
        // marshal strings across the boundary.
        fn label_at(which: int): string {
            if (which == 0) { return "Vorpal"; }
            if (which == 1) { return "Sleep"; }
            if (which == 2) { return "Stun"; }
            if (which == 3) { return "Wounding"; }
            if (which == 4) { return "Blindness"; }
            return "NotARealOnHitEffect";
        }

        fn row_of(which: int): int {
            Init.init();
            return tables.row_for_label(label_at(which));
        }

        fn label_of(row: int): string {
            Init.init();
            return tables.label_for_row(row);
        }

        fn property_count(): int { Init.init(); return tables.property_count(); }

        fn chance_of(cost_value: int): int { Init.init(); return tables.effect_chance(cost_value); }
        fn rounds_of(cost_value: int): int { Init.init(); return tables.duration_rounds(cost_value); }

        fn handlers_registered(): int {
            Init.init();
            return on_hit.has_handlers() ? 1 : 0;
        }

        fn unimplemented_count(): int {
            Init.init();
            on_hit.has_handlers();
            return arr.len(on_hit.unimplemented_labels());
        }

    )";

    auto& rt = nw::kernel::runtime();
    rt.add_module_path(fs::path("stdlib/nwn1"));
    auto* script = rt.load_module_from_source("test.nwn1_onhit_tables", source);
    ASSERT_NE(script, nullptr);
    ASSERT_EQ(script->errors(), 0) << "Script has errors";

    auto call_int = [&](const char* fn) {
        nw::Vector<nw::smalls::Value> args;
        const auto result = rt.execute_script(script, fn, args);
        EXPECT_TRUE(result.ok()) << result.error_message;
        return result.value.data.ival;
    };
    auto row_of = [&](int which) {
        nw::Vector<nw::smalls::Value> args;
        args.push_back(nw::smalls::Value::make_int(which));
        const auto result = rt.execute_script(script, "row_of", args);
        EXPECT_TRUE(result.ok()) << result.error_message;
        return result.value.data.ival;
    };

    ASSERT_GE(call_int("property_count"), 6) << "the on-hit table must be loaded";

    // Resolved from the fixture, which scrambles the rows relative to the real
    // game on purpose.
    EXPECT_EQ(row_of(0), 2) << "Vorpal";
    EXPECT_EQ(row_of(1), 3) << "Sleep";
    EXPECT_EQ(row_of(2), 0) << "Stun";
    EXPECT_EQ(row_of(3), 4) << "Wounding";
    EXPECT_EQ(row_of(4), 5) << "Blindness";

    EXPECT_EQ(row_of(5), -1) << "an unknown label must bind nothing";

    // The fixture leaves row 1 empty, as the shipping table also has a gap. It
    // must read as absent rather than crashing on a default-constructed entry
    // whose string fields are not readable.
    nw::Vector<nw::smalls::Value> gap_args;
    gap_args.push_back(nw::smalls::Value::make_int(1));
    const auto gap = rt.execute_script(script, "label_of", gap_args);
    EXPECT_TRUE(gap.ok()) << gap.error_message;

    // Chance and duration come from iprp_onhitdur.2da, keyed by cost value.
    EXPECT_EQ(call_int("handlers_registered"), 1);
    nw::Vector<nw::smalls::Value> a0;
    a0.push_back(nw::smalls::Value::make_int(0));
    EXPECT_EQ(rt.execute_script(script, "chance_of", a0).value.data.ival, 100);
    EXPECT_EQ(rt.execute_script(script, "rounds_of", a0).value.data.ival, 2);
    nw::Vector<nw::smalls::Value> a3;
    a3.push_back(nw::smalls::Value::make_int(3));
    EXPECT_EQ(rt.execute_script(script, "chance_of", a3).value.data.ival, 5);
    EXPECT_EQ(rt.execute_script(script, "rounds_of", a3).value.data.ival, 1);

    // A gap in the duration table must also mean "never fires".
    nw::Vector<nw::smalls::Value> a2;
    a2.push_back(nw::smalls::Value::make_int(2));
    EXPECT_EQ(rt.execute_script(script, "chance_of", a2).value.data.ival, 0);

    // A cost value naming no row must mean "never fires", not "always fires".
    nw::Vector<nw::smalls::Value> bogus;
    bogus.push_back(nw::smalls::Value::make_int(999));
    EXPECT_EQ(rt.execute_script(script, "chance_of", bogus).value.data.ival, 0);

    // The unhandled labels are a known, inspectable set rather than silence.
    EXPECT_GT(call_int("unimplemented_count"), 0)
        << "most on-hit effects are still unimplemented and must say so";
}

// Combat pacing belongs to the policy, not the engine. nw::combat passes a
// pacing budget of 0 by default, meaning "use the profile's own pacing", and
// the nwn1 policy answers with a six-second round divided among the attacker's
// attacks. The engine previously hardcoded a 60-tick default, which at 60 ticks
// per second is a one-second round.
TEST_F(SmallsEngineIntegration, Nwn1CombatPacingComesFromThePolicyNotTheEngine)
{
    std::string_view source = R"(
        import nwn1.combat as NC;
        import nwn1.constants as Const;

        // selector 0: policy pacing (budget 0). Otherwise an explicit budget.
        fn cooldown(target: Creature, selector: int): int {
            return NC.resolve_attack_cooldown_ticks(target, selector);
        }

        fn round_ticks(_target: Creature, _unused: int): int {
            return Const.combat_round_ticks;
        }

        fn ticks_per_second(_target: Creature, _unused: int): int {
            return Const.ticks_per_second;
        }
    )";

    COMBAT_RULE_HARNESS(harness, "test.nwn1_combat_pacing", source);

    // The script-side tick rate must agree with the engine's; it is mirrored,
    // not shared, because the tick clock is C++ and this is a profile value.
    EXPECT_EQ(harness.call("ticks_per_second", 0),
        static_cast<int>(nw::kernel::ticks_per_second));
    EXPECT_EQ(harness.call("round_ticks", 0),
        6 * static_cast<int>(nw::kernel::ticks_per_second))
        << "an NWN combat round is six seconds";

    const int round = harness.call("round_ticks", 0);
    const int policy_pacing = harness.call("cooldown", 0);
    ASSERT_GT(policy_pacing, 0);

    // Asking with no budget is exactly asking with the profile's round, which
    // is what "the engine does not define a round" means in practice. Asserted
    // as an identity rather than by re-deriving the divisor: the policy divides
    // by onhand + offhand + extra attacks, and a test that recomputes that is
    // just a second copy of the rule.
    EXPECT_EQ(policy_pacing, harness.call("cooldown", round));

    // And it is no longer the one-second round the engine used to impose.
    EXPECT_GT(policy_pacing, harness.call("cooldown", 60))
        << "the old 60-tick default would have paced attacks six times too fast";

    // An explicit budget is still honoured, so another pacing model can impose
    // its own without the policy changing.
    EXPECT_LT(harness.call("cooldown", 120), policy_pacing);
}

// Scripts can now schedule attacks. Deliberately request-shaped rather than
// callback-shaped: a script asks the engine to schedule, and the engine keeps
// no VM state in its event queue -- the same explicit-data contract
// nw::gameplay's action rows hold themselves to, and what makes the queue
// reconstructible for checkpoint and replay.
TEST_F(SmallsEngineIntegration, Nwn1ScriptsCanScheduleAttacks)
{
    auto& rt = nw::kernel::runtime();
    rt.add_module_path(fs::path("stdlib/nwn1"));

    // dexweapfin attacks, drorry defends, and not the other way round: drorry
    // holds Devastating Critical, which is save-or-die, so with it attacking
    // the sequence ends the moment a critical lands. That made this test flaky
    // rather than wrong -- it passed whenever the early attacks happened not to
    // crit.
    auto* attacker = nw::kernel::objects().load_file<nw::Creature>(
        "test_data/user/development/dexweapfin.utc");
    auto* target = nw::kernel::objects().load_file<nw::Creature>(
        "test_data/user/development/drorry.utc");
    ASSERT_NE(attacker, nullptr);
    ASSERT_NE(target, nullptr);

    std::string_view source = R"(
        import core.combat as NativeCombat;
        import nwn1.hitpoints as HP;
        import nwn1.init as Init;

        fn schedule(attacker: Creature, target: Creature, delay: int): int {
            Init.init();
            return NativeCombat.schedule_attack(attacker, target, delay) ? 1 : 0;
        }

        fn start_auto(attacker: Creature, target: Creature, pacing: int): int {
            Init.init();
            return NativeCombat.start_auto_attack(attacker, target, 0, pacing) ? 1 : 0;
        }

        fn stop_auto(attacker: Creature, _target: Creature, _unused: int): int {
            return NativeCombat.stop_auto_attack(attacker) ? 1 : 0;
        }

        fn target_hp(_attacker: Creature, target: Creature, _unused: int): int {
            return HP.get_current_hitpoints(target);
        }
    )";

    auto* script = rt.load_module_from_source("test.nwn1_script_scheduling", source);
    ASSERT_NE(script, nullptr);
    ASSERT_EQ(script->errors(), 0) << "Script has errors";

    auto call = [&](const char* fn, int arg) {
        nw::Vector<nw::smalls::Value> args;
        auto a = nw::smalls::Value::make_object(attacker->handle());
        a.type_id = rt.object_subtype_for_tag(attacker->handle().type);
        auto t = nw::smalls::Value::make_object(target->handle());
        t.type_id = rt.object_subtype_for_tag(target->handle().type);
        args.push_back(a);
        args.push_back(t);
        args.push_back(nw::smalls::Value::make_int(arg));
        const auto result = rt.execute_script(script, fn, args);
        EXPECT_TRUE(result.ok()) << result.error_message;
        return result.value.data.ival;
    };

    auto& events = nw::kernel::events();
    const int start_hp = call("target_hp", 0);
    ASSERT_GT(start_hp, 0);

    // A one-shot attack scheduled from script lands when its tick arrives, and
    // not before.
    const size_t pending_before = events.pending();
    ASSERT_EQ(call("schedule", 30), 1);
    EXPECT_EQ(events.pending(), pending_before + 1) << "the request reached the queue";

    events.advance(29);
    events.process();
    EXPECT_EQ(call("target_hp", 0), start_hp) << "not resolved before its tick";

    events.advance(1);
    events.process();

    // An auto-attack sequence started from script reschedules itself and
    // commits damage once at least one swing lands (advancing beyond one round
    // avoids flaking when every early attack roll misses).
    ASSERT_EQ(call("start_auto", 0), 1);
    for (int i = 0; i == 0 || (i < 50 && call("target_hp", 0) == start_hp); ++i) {
        events.advance(360);
        events.process();
    }
    EXPECT_GT(events.pending(), 0u) << "auto-attack must keep a future event queued";

    // And stopping it from script drains the sequence.
    ASSERT_EQ(call("stop_auto", 0), 1);
    for (int i = 0; i < 5; ++i) {
        events.advance(360);
        events.process();
    }
    EXPECT_EQ(events.pending(), 0u) << "stopping must leave nothing rescheduling";

    EXPECT_LT(call("target_hp", 0), start_hp)
        << "a scheduled attack must commit its damage";

    // Restarted and left alone, the sequence terminates on its own once the
    // target is dead rather than attacking a corpse forever. This only became
    // observable once damage was actually committed -- the first version of
    // this test ran 10 rounds, killed the target, and then failed on its own
    // expectation that the sequence would still be queued.
    ASSERT_EQ(call("start_auto", 0), 1);
    for (int i = 0; i < 500 && events.pending() > 0; ++i) {
        events.advance(360);
        events.process();
    }
    EXPECT_EQ(call("target_hp", 0), 0) << "the target should be dead by now";
    EXPECT_EQ(events.pending(), 0u) << "the sequence must stop itself on death";
}

// Initiative. mod_type_initiative existed as a bare constant with no dispatch
// and no registrations, so Improved Initiative, Blooded and Superior
// Initiative could not have done anything even if they had been declared.
// Improved and Superior are a SUCCESSOR chain in feat.2da, meaning the later
// replaces the earlier -- unlike the save feats, which have no SUCCESSOR and
// therefore do stack.
TEST_F(SmallsEngineIntegration, Nwn1InitiativeFeatsSupersedeRatherThanStack)
{
    std::string_view source = R"(
        import core.bit as bit;
        import core.object as Obj;
        import nwn1.combat as NC;
        import nwn1.creature as NCre;
        import nwn1.creature_state as Cre;
        import nwn1.feats as Feats;
        import nwn1.init as Init;
        import nwn1.modifier as Mod;
        import nwn1.constants as Const;

        fn bit_set(value: int, mask: int): bool {
            return bit.and(value, mask) != 0;
        }

        fn clear(target: Creature) {
            Cre.remove_feat(target, Const.feat_improved_initiative);
            Cre.remove_feat(target, Const.feat_blooded);
            Cre.remove_feat(target, Const.feat_epic_superior_initiative);
        }

        fn initiative_bonus(target: Creature): int {
            return Mod.sum_modifiers(target, Const.mod_type_initiative, -1, Obj.invalid);
        }

        // selector: bitmask -- 1 improved, 2 superior, 4 blooded.
        fn bonus_for(target: Creature, selector: int): int {
            Init.init();
            clear(target);
            if (bit_set(selector, 1)) { Cre.add_feat(target, Const.feat_improved_initiative); }
            if (bit_set(selector, 2)) { Cre.add_feat(target, Const.feat_epic_superior_initiative); }
            if (bit_set(selector, 4)) { Cre.add_feat(target, Const.feat_blooded); }
            return initiative_bonus(target);
        }

        // Blooded's other half. Reported as a delta so the creature's own Spot
        // ranks and other bonuses cannot make this pass on their own.
        fn blooded_spot_delta(target: Creature, _unused: int): int {
            Init.init();
            clear(target);
            const without = Mod.sum_modifiers(target, Const.mod_type_skill, Const.skill_spot as int, Obj.invalid);
            Cre.add_feat(target, Const.feat_blooded);
            const with_feat = Mod.sum_modifiers(target, Const.mod_type_skill, Const.skill_spot as int, Obj.invalid);
            clear(target);
            return with_feat - without;
        }

        // And it must not leak into initiative's neighbours.
        fn blooded_reflex_delta(target: Creature, _unused: int): int {
            Init.init();
            clear(target);
            const without = Mod.sum_modifiers(target, Const.mod_type_save, Const.saving_throw_reflex as int, Obj.invalid);
            Cre.add_feat(target, Const.feat_blooded);
            const with_feat = Mod.sum_modifiers(target, Const.mod_type_save, Const.saving_throw_reflex as int, Obj.invalid);
            clear(target);
            return with_feat - without;
        }

        // The supersession is read from feat.2da's SUCCESSOR column, not
        // hardcoded; this is the same lookup the rule makes.
        fn improved_successor(_target: Creature, _unused: int): int {
            return Feats.successor(Const.feat_improved_initiative);
        }

        // Great Fortitude's SUCCESSOR is unset, which is why the save feats
        // stack and these do not. Asserted so the distinction is pinned to
        // data rather than to two different literals in two rules.
        fn great_fortitude_successor(_target: Creature, _unused: int): int {
            return Feats.successor(Const.feat_great_fortitude);
        }

        fn dex_modifier(target: Creature, _unused: int): int {
            return NCre.get_ability_modifier(target, Const.ability_dexterity);
        }

        // One roll of the policy's initiative, with the feats of `selector`.
        fn roll(target: Creature, selector: int): int {
            Init.init();
            clear(target);
            if (bit_set(selector, 1)) { Cre.add_feat(target, Const.feat_improved_initiative); }
            if (bit_set(selector, 2)) { Cre.add_feat(target, Const.feat_epic_superior_initiative); }
            if (bit_set(selector, 4)) { Cre.add_feat(target, Const.feat_blooded); }
            return NC.resolve_initiative(target);
        }

        fn cleanup(target: Creature, _unused: int): int {
            clear(target);
            return 0;
        }
    )";

    COMBAT_RULE_HARNESS(harness, "test.nwn1_initiative", source);

    // The relationship under test comes from the game data, not from this file.
    EXPECT_EQ(harness.call("improved_successor", 0), 753)
        << "feat.2da says Superior Initiative succeeds Improved Initiative";
    EXPECT_EQ(harness.call("great_fortitude_successor", 0), -1)
        << "Great Fortitude has no successor, which is why save feats stack";

    EXPECT_EQ(harness.call("bonus_for", 0), 0) << "no initiative feats";
    EXPECT_EQ(harness.call("bonus_for", 1), 4) << "Improved Initiative";
    EXPECT_EQ(harness.call("bonus_for", 2), 8) << "Superior Initiative";
    EXPECT_EQ(harness.call("bonus_for", 3), 8)
        << "Superior Initiative replaces Improved Initiative; +12 would be stacking";
    EXPECT_EQ(harness.call("bonus_for", 4), 2) << "Blooded";
    EXPECT_EQ(harness.call("bonus_for", 5), 6) << "Blooded stacks with Improved";
    EXPECT_EQ(harness.call("bonus_for", 6), 10) << "Blooded stacks with Superior";
    EXPECT_EQ(harness.call("bonus_for", 7), 10)
        << "Blooded stacks, but Improved is still replaced by Superior";

    EXPECT_EQ(harness.call("blooded_spot_delta", 0), 2)
        << "Blooded is +2 initiative and +2 Spot";
    EXPECT_EQ(harness.call("blooded_reflex_delta", 0), 0)
        << "Blooded must not leak into saves";

    // A roll is d20 + Dex + the feat bonus, so it is bounded even though the
    // die is not. Checked over enough rolls to see both ends of the die.
    const int dex = harness.call("dex_modifier", 0);
    int lowest = std::numeric_limits<int>::max();
    int highest = std::numeric_limits<int>::min();
    for (int i = 0; i < 200; ++i) {
        const int value = harness.call("roll", 3); // Improved + Superior = +8
        ASSERT_GE(value, 1 + dex + 8) << "below d20 + Dex + 8";
        ASSERT_LE(value, 20 + dex + 8) << "above d20 + Dex + 8";
        lowest = std::min(lowest, value);
        highest = std::max(highest, value);
    }
    EXPECT_LT(lowest, highest) << "resolve_initiative must actually roll a die";

    harness.call("cleanup", 0);
}

// The engine side: initiative is rolled once per combat, cached, and turned
// into the event priority that orders a tick's attacks. Rolled on the
// inactive->active transition rather than per call, so retargeting mid-fight
// does not buy a fresh roll.
TEST_F(SmallsEngineIntegration, InitiativeIsRolledOncePerCombatAndOrdersAttackEvents)
{
    auto& rt = nw::kernel::runtime();
    rt.add_module_path(fs::path("stdlib/nwn1"));

    auto* attacker = nw::kernel::objects().load_file<nw::Creature>(
        "test_data/user/development/dexweapfin.utc");
    auto* first_target = nw::kernel::objects().load_file<nw::Creature>(
        "test_data/user/development/drorry.utc");
    auto* second_target = nw::kernel::objects().load_file<nw::Creature>(
        "test_data/user/development/nw_chicken.utc");
    ASSERT_NE(attacker, nullptr);
    ASSERT_NE(first_target, nullptr);
    ASSERT_NE(second_target, nullptr);

    std::string_view source = R"(
        import core.combat as NativeCombat;
        import nwn1.init as Init;

        fn start(attacker: Creature, target: Creature, _unused: int): int {
            Init.init();
            return NativeCombat.start_auto_attack(attacker, target, 30, 0) ? 1 : 0;
        }

        fn stop(attacker: Creature, _target: Creature, _unused: int): int {
            return NativeCombat.stop_auto_attack(attacker) ? 1 : 0;
        }

        fn initiative(attacker: Creature, _target: Creature, _unused: int): int {
            return NativeCombat.combat_initiative(attacker);
        }
    )";

    auto* script = rt.load_module_from_source("test.initiative_scheduling", source);
    ASSERT_NE(script, nullptr);
    ASSERT_EQ(script->errors(), 0) << "Script has errors";

    auto call = [&](const char* fn, nw::Creature* target) {
        nw::Vector<nw::smalls::Value> args;
        auto a = nw::smalls::Value::make_object(attacker->handle());
        a.type_id = rt.object_subtype_for_tag(attacker->handle().type);
        auto t = nw::smalls::Value::make_object(target->handle());
        t.type_id = rt.object_subtype_for_tag(target->handle().type);
        args.push_back(a);
        args.push_back(t);
        args.push_back(nw::smalls::Value::make_int(0));
        const auto result = rt.execute_script(script, fn, args);
        EXPECT_TRUE(result.ok()) << result.error_message;
        return result.value.data.ival;
    };

    auto& events = nw::kernel::events();
    events.process_until(std::numeric_limits<uint64_t>::max());

    EXPECT_EQ(call("initiative", first_target), 0)
        << "a creature that is not in combat has no initiative";

    ASSERT_EQ(call("start", first_target), 1);
    const int rolled = call("initiative", first_target);
    EXPECT_NE(rolled, 0) << "entering combat must roll initiative";

    // The scheduled attack carries the roll as its event priority, negated
    // because the queue takes the lowest first and higher initiative acts
    // first. This is the whole wiring: without it the roll is a number nobody
    // reads, which is how mod_type_initiative sat unused for so long.
    ASSERT_GT(events.pending(), 0u);
    EXPECT_EQ(events.queue_.top().priority, -static_cast<int64_t>(rolled));

    // Retargeting is not a new combat. Repeated so that a re-roll could not
    // coincidentally match -- one match is 1-in-20, twenty in a row is not.
    for (int i = 0; i < 20; ++i) {
        auto* target = (i % 2 == 0) ? second_target : first_target;
        ASSERT_EQ(call("start", target), 1);
        ASSERT_EQ(call("initiative", target), rolled)
            << "retargeting mid-combat re-rolled initiative";
    }

    // Leaving combat drops it, and the next combat rolls afresh.
    ASSERT_EQ(call("stop", first_target), 1);
    EXPECT_EQ(call("initiative", first_target), 0)
        << "initiative must not survive the combat it was rolled for";

    std::set<int> seen;
    for (int i = 0; i < 60; ++i) {
        ASSERT_EQ(call("start", first_target), 1);
        seen.insert(call("initiative", first_target));
        ASSERT_EQ(call("stop", first_target), 1);
    }
    EXPECT_GT(seen.size(), 1u)
        << "each combat must roll its own initiative, not reuse the first roll";

    events.process_until(std::numeric_limits<uint64_t>::max());
}

// Registry consistency. The recurring defect across this ruleset has not been
// wrong logic, it has been machinery that is declared, looks implemented, and
// nothing can reach: mod_type_save declared with its own declaration as its
// only reference, Knockdown never registered and therefore ungated rather than
// disabled, weapon feats keyed only to the unarmed sentinel. Each needed a
// person to go looking. These checks make that class mechanical.
TEST_F(SmallsEngineIntegration, Nwn1RegistriesAreSelfConsistent)
{
    std::string_view source = R"(
        import core.array as arr;
        import nwn1.effects as nwn1effects;
        import nwn1.init as Init;
        import nwn1.master_feats as mfeat;
        import nwn1.modifier as modifier;
        import nwn1.on_hit as on_hit;
        import nwn1.special_attack as special_attack;
        import nwn1.constants as Const;

        fn modifier_problems(): int {
            Init.init();
            return arr.len(modifier.validate());
        }

        fn special_attack_problems(): int {
            Init.init();
            return arr.len(special_attack.validate());
        }

        fn master_feat_problems(): int {
            Init.init();
            return arr.len(mfeat.validate());
        }

        // Spot checks that the guards have teeth, rather than passing because
        // they inspect nothing.
        fn save_modifiers_registered(): int {
            Init.init();
            return modifier.registration_count(Const.mod_type_save);
        }

        fn initiative_modifiers_registered(): int {
            Init.init();
            return modifier.registration_count(Const.mod_type_initiative);
        }

        fn regeneration_modifiers_registered(): int {
            Init.init();
            return modifier.registration_count(Const.mod_type_regeneration);
        }

        fn knockdown_registered(): int {
            Init.init();
            return special_attack.is_registered(Const.feat_knockdown as int) ? 1 : 0;
        }

        fn effect_problems(): int {
            Init.init();
            return arr.len(nwn1effects.validate());
        }

        fn on_hit_problems(): int {
            Init.init();
            return arr.len(on_hit.validate());
        }

        fn effect_types_registered(): int {
            Init.init();
            return nwn1effects.registered_type_count();
        }

        fn death_type_registered(): int {
            Init.init();
            return nwn1effects.is_type_registered(Const.effect_type_death) ? 1 : 0;
        }

        fn on_hit_handlers(): int {
            Init.init();
            return on_hit.has_handlers() ? 1 : 0;
        }
    )";

    auto& rt = nw::kernel::runtime();
    rt.add_module_path(fs::path("stdlib/nwn1"));
    auto* script = rt.load_module_from_source("test.nwn1_registry_consistency", source);
    ASSERT_NE(script, nullptr);
    ASSERT_EQ(script->errors(), 0) << "Script has errors";

    auto call = [&](const char* fn) {
        nw::Vector<nw::smalls::Value> args;
        const auto result = rt.execute_script(script, fn, args);
        EXPECT_TRUE(result.ok()) << result.error_message;
        return result.value.data.ival;
    };

    EXPECT_EQ(call("modifier_problems"), 0)
        << "a modifier is registered against a type nothing sums; it contributes nothing";
    EXPECT_EQ(call("special_attack_problems"), 0)
        << "a requestable special attack is unregistered, so usable() defaults "
           "open and the attack is ungated rather than disabled";
    EXPECT_EQ(call("master_feat_problems"), 0);

    // Teeth: the guards must be looking at populated registries, not empty ones.
    EXPECT_GT(call("save_modifiers_registered"), 0)
        << "the save feats register here; if this is 0 the guard above is vacuous";
    EXPECT_EQ(call("knockdown_registered"), 1)
        << "Knockdown must be registered or it is ungated";

    EXPECT_GT(call("initiative_modifiers_registered"), 0)
        << "the initiative feats register here; if this is 0 nothing bonuses initiative";

    // And a type with no dispatch must stay empty -- registering against
    // regeneration today would silently do nothing, which is what the guard
    // reports.
    EXPECT_EQ(call("regeneration_modifiers_registered"), 0)
        << "nothing sums mod_type_regeneration; a registration here would be inert";

    // Effect types: registered-for-dispatch implies on_effects handles it, and
    // every handled type is registered or its branch is unreachable.
    EXPECT_EQ(call("effect_problems"), 0)
        << "an effect type is registered for dispatch with no on_effects branch, "
           "or handled in on_effects without being registered";
    EXPECT_GT(call("effect_types_registered"), 10)
        << "the effect registry must be populated or the guard above is vacuous";
    EXPECT_EQ(call("death_type_registered"), 1);

    // On-hit: every label the profile asks for resolved, and no handler is
    // bound to a subtype the table does not have.
    EXPECT_EQ(call("on_hit_problems"), 0)
        << "an on-hit label did not resolve, so its property silently does "
           "nothing, or a handler is bound to a nonexistent subtype";
    EXPECT_EQ(call("on_hit_handlers"), 1)
        << "on-hit handlers must be registered or the guard above is vacuous";
}
