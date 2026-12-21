#include "server_record_context_fixtures.hpp"
#include "test_kernel_restore.hpp"

#include <nw/compat/nwn1/creature_ability_loadout.hpp>
#include <nw/formats/Tileset.hpp>
#include <nw/kernel/Kernel.hpp>
#include <nw/kernel/ModelCache.hpp>
#include <nw/kernel/Rules.hpp>
#include <nw/kernel/Strings.hpp>
#include <nw/objects/AreaDoorHooks.hpp>
#include <nw/objects/AreaRegions.hpp>
#include <nw/objects/AreaTileFields.hpp>
#include <nw/objects/Door.hpp>
#include <nw/objects/Encounter.hpp>
#include <nw/objects/Item.hpp>
#include <nw/objects/Module.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/objects/ObjectText.hpp>
#include <nw/objects/Placeable.hpp>
#include <nw/objects/ScalarVariables.hpp>
#include <nw/objects/Sound.hpp>
#include <nw/objects/Store.hpp>
#include <nw/objects/Trigger.hpp>
#include <nw/resources/ResourceManager.hpp>
#include <nw/serialization/GffBuilder.hpp>
#include <nw/server/catalog_blueprints.hpp>
#include <nw/server/object_history.hpp>
#include <nw/server/propset_assignments.hpp>
#include <nw/server/view_protocol.hpp>
#include <nw/server/view_subscriptions.hpp>
#include <nw/server/workspace_views.hpp>
#include <nw/smalls/Smalls.hpp>
#include <nw/smalls/runtime.hpp>
#include <nw/util/scope_exit.hpp>

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>

namespace {
using namespace nw;
using namespace nw::server;
namespace fs = std::filesystem;

// This package imports only core modules and has no resource containers/data
// specs. Combat is a required bootstrap contract, unrelated to display policy.
constexpr auto combat = R"(
import core.effects as E;
[[value_type]]
type Attack {
    attack_type: int; attack_result: int; attack_roll: int; attack_bonus: int;
    armor_class: int; nth_attack: int; damage_total: int; critical_multiplier: int;
    critical_threat: int; concealment: int; iteration_penalty: int;
    is_ranged: bool; target_is_creature: bool;
    effects_to_apply: array!(E.Effect); effects_to_remove: array!(E.Effect);
};
fn resolve_attack(_attacker: Creature, _target: object): Attack {
    var result: Attack;
    return result;
}
fn resolve_attack_cooldown_ticks(_attacker: Creature, _ticks: int): int { return 1; }
)";
constexpr auto base = R"(
fn init(): bool { return true; }
fn object_instantiated(_obj: object) {}
fn match_qualifier(_obj: object, _type: int, _subtype: int, _match: int, _value: int): bool { return true; }
)";
constexpr auto projections = R"(
import core.array as A;
import core.object as O;
from core.display import { MarkerDisplay, SoundDisplay };
import core.types as T;
var bad = 0;
var selected_name: T.TextRef;
fn set_bad(value: int) { bad = value; }
fn set_name(value: T.TextRef) { selected_name = value; }
fn query_presence(objects: array!(object), schema: string): array!(bool) {
    return O.find_propsets(objects, schema);
}
fn project_item_displays(objects: array!(object)): array!(int) {
    var result: array!(int) = {};
    if (bad == 2) { return result; }
    for (var i = 0; i < A.len(objects); i += 1) {
        var pose = 2;
        if (bad == 1) { pose = -1; }
        A.push(result, pose);
    }
    return result;
}
fn project_marker_displays(objects: array!(object)): array!(MarkerDisplay) {
    var result: array!(MarkerDisplay) = {};
    for (var i = 0; i < A.len(objects); i += 1) {
        var row = MarkerDisplay { model = T.resref("alternate_marker"), appearance = 31, error = "" };
        if (bad == 3) { row.model = T.resref(""); }
        A.push(result, row);
    }
    return result;
}
fn project_sound_displays(objects: array!(object)): array!(SoundDisplay) {
    var result: array!(SoundDisplay) = {};
    for (var i = 0; i < A.len(objects); i += 1) {
        var row = SoundDisplay { distance_min = 4.0, distance_max = 9.0, elevation = 3.0,
            positional = true, random_position = true, valid = true };
        if (bad == 4) { row.distance_max = -1.0; }
        A.push(result, row);
    }
    return result;
}
fn project_creature_names(objects: array!(object), last: array!(bool)): array!(T.TextRef) {
    var result: array!(T.TextRef) = {};
    for (var i = 0; i < A.len(objects); i += 1) {
        if (last[i]) { A.push(result, T.make_inline_text_ref("Alternate last", 0)); }
        else { A.push(result, selected_name); }
    }
    return result;
}
)";

class ProfileDisplays : public ::testing::Test {
protected:
    fs::path package = fs::path{"stdlib"} / "display_test";
    ConfigOptions original;
    std::string error;
    Tileset tileset;
    ObjectHandle root;
    void SetUp() override
    {
        nw::test::defer_game_services_restore();
        original = kernel::config().options();
        kernel::services().shutdown();
        fs::create_directories(package / "data_specs");
        std::ofstream{package / "resources.json"} << "[]";
        std::ofstream{package / "package.json"} << R"({"name":"display-test","version":"1.0.0"})";
        std::ofstream{package / "propsets.smalls"} << "const placeholder = 0;";
        std::ofstream{package / "combat.smalls"} << combat;
    }
    void TearDown() override
    {
        if (root.id != object_invalid && kernel::services().mode() == kernel::ServiceMode::game) {
            if (auto* area = kernel::objects().get<Area>(root)) {
                area->clear();
                kernel::objects().destroy(root);
            }
        }
        kernel::services().shutdown();
        fs::remove_all(package);
        kernel::config().initialize(original);
    }
    void start(std::string_view hooks = projections, std::string_view lifecycle = base)
    {
        std::ofstream{package / "profile.smalls"} << lifecycle << hooks;
        ConfigOptions options;
        options.profile = "display_test";
        options.include_install = options.include_user = false;
        kernel::config().initialize(std::move(options));
        kernel::config().set_init_module("");
        kernel::services().start();
    }
    Area* area()
    {
        auto* result = kernel::objects().make<Area>();
        root = result->handle();
        result->width = result->height = 1;
        result->tiles.resize(1);
        tileset.tiles.resize(1);
        result->tileset = &tileset;
        result->tileset_resref = Resref{"test_tileset"};
        return result;
    }
    template <typename T>
    T* add(Vector<T*>& members)
    {
        auto* object = kernel::objects().make<T>();
        members.push_back(object);
        kernel::objects().components().get_or_create_spatial(object->handle())->area = root.id;
        return object;
    }
    bool capture(std::vector<WorkspaceAreaView>& output, bool toolset = true)
    {
        const WorkspaceAreaSource source{root, 1, 1, toolset};
        return capture_workspace_areas(kernel::objects(), 123, std::span{&source, 1}, output, error);
    }
    void bad(int32_t value)
    {
        ASSERT_TRUE(kernel::runtime().execute_script("display_test.profile", "set_bad", {smalls::Value::make_int(value)}).ok());
    }
    void name(TextRef reference)
    {
        auto& rt = kernel::runtime();
        ASSERT_TRUE(rt.execute_script("display_test.profile", "set_name", {smalls::detail::make_value(&rt, reference)}).ok());
    }
};

TEST_F(ProfileDisplays, NativeTextBatchesUseAlternatePropsetsWithoutNwnData)
{
    start("");
    auto* owner = area();
    auto* item = add(owner->items);
    auto& rt = kernel::runtime();
    ASSERT_NE(rt.load_module_from_source("test.native_text", R"(
import core.types as T;
[[propset]] type Chronicle { inscription: T.TextRef; };
fn initialize(obj: object, value: T.TextRef) {
    var record = get_propset!(Chronicle)(obj);
    record.inscription = value;
}
)"),
        nullptr);
    const auto schema = rt.type_id("test.native_text.Chronicle", false);
    const auto* definition = rt.get_struct_def(schema);
    ASSERT_NE(definition, nullptr);
    const ObjectLocStringTarget target{item->handle(), ObjectTextStorage::propset_text_ref,
        schema, definition->field_index("inscription")};
    LocString before;
    before.add(LanguageID::english, "Old inscription");
    LocString after;
    after.add(LanguageID::english, "New inscription");
    const auto value = kernel::strings().make_text_ref(before);
    const auto propset = rt.get_or_create_propset_ref(schema, item->handle());
    ASSERT_TRUE(rt.write_struct_value_field(propset, definition, target.field_index, smalls::detail::make_value(&rt, value)));
    ObjectLocStringEdit edit{target, before, after};
    const auto generation = kernel::services().generation();
    auto result = apply_object_locstrings(rt, {&edit, 1}, false, generation);
    ASSERT_EQ(result.status, ObjectTextStatus::success) << result.diagnostic;
    LocString actual;
    ASSERT_TRUE(read_object_locstrings(rt, {&target, 1}, {&actual, 1}, error)) << error;
    EXPECT_EQ(actual, after);
    result = apply_object_locstrings(rt, {&edit, 1}, true, generation);
    ASSERT_EQ(result.status, ObjectTextStatus::success) << result.diagnostic;
    ASSERT_TRUE(read_object_locstrings(rt, {&target, 1}, {&actual, 1}, error)) << error;
    EXPECT_EQ(actual, before);
    EXPECT_EQ(rt.type_id("nwn1.propsets.ItemDescriptor", false), smalls::invalid_type_id);
}

constexpr auto preview_resource_hooks = R"(
import core.array as A;
from core.preview import { Resources };
import core.types as T;
var bad = 0;
var calls = 0;
var message = "alternate policy";
var resource_name = "alternate_preview";
fn set_bad(value: int) { bad = value; }
fn set_message(value: string) { message = value; }
fn set_resource(value: string) { resource_name = value; }
fn count_calls(): int { return calls; }
fn preview_resources(objects: array!(object)): array!(Resources) {
    calls += 1;
    var result: array!(Resources) = {};
    if (bad == 1) { return result; }
    if (bad == 7) { panic("preview source failure"); }
    for (var i = 0; i < A.len(objects); i += 1) {
        var row = Resources {total = 2, resources = {}, diagnostic = message};
        var kind = T.resource_type_uti;
        if (bad == 5) { kind = T.resource_type_invalid; }
        if (bad == 8) { kind = 2147483647; }
        if (bad == 9) { kind = 65534; }
        var count = 2;
        if (bad == 4) { row.total = 17; count = 17; }
        if (bad == 6) { row.total = 16; count = 16; }
        for (var j = 0; j < count; j += 1) {
            A.push(row.resources, T.resource(T.resref(resource_name), kind));
        }
        if (bad == 2) { row.total = -1; }
        if (bad == 3) { row.total = 3; }
        A.push(result, row);
    }
    return result;
}
)";

TEST_F(ProfileDisplays, PreviewResourcesUseAlternatePolicyAndRetainOwnedValues)
{
    ASSERT_NO_THROW(start(preview_resource_hooks));
    auto* a = area();
    const std::array owners{add(a->stores)->handle(), add(a->waypoints)->handle()};
    auto& rt = kernel::runtime();
    EXPECT_EQ(rt.type_id("nwn1.propsets.EncounterState", false), smalls::invalid_type_id);
    const auto count = kernel::objects().object_count();
    std::array<smalls::ProfilePreviewResources, 2> result;
    ASSERT_TRUE(rt.profile_preview_resources(owners, result, error)) << error;
    for (const auto& row : result) {
        EXPECT_EQ(row.total, 2u);
        EXPECT_EQ(row.resources, (std::vector<Resource>(2, Resource{Resref{"alternate_preview"}, ResourceType::uti})));
        EXPECT_EQ(row.diagnostic, "alternate policy");
    }
    const auto saved = result;
    ASSERT_TRUE(rt.execute_script("display_test.profile", "set_resource", {smalls::Value::make_heap(rt.alloc_string("changed"), rt.string_type())}).ok());
    rt.gc()->collect_full();
    EXPECT_EQ(result, saved);
    EXPECT_EQ(kernel::objects().object_count(), count);
}

TEST_F(ProfileDisplays, PreviewResourcesPreflightRejectsOwnersAndCapacityBeforeProviderExecution)
{
    ASSERT_NO_THROW(start(preview_resource_hooks));
    auto* a = area();
    std::array owners{add(a->stores)->handle(), add(a->stores)->handle()};
    auto& rt = kernel::runtime();
    std::array<smalls::ProfilePreviewResources, 2> result;
    result[0].diagnostic = "retained";
    const auto saved = result;
    EXPECT_TRUE(rt.profile_preview_resources({}, {}, error));
    EXPECT_FALSE(rt.profile_preview_resources(owners, {}, error));
    auto duplicate = owners;
    duplicate[1] = duplicate[0];
    EXPECT_FALSE(rt.profile_preview_resources(duplicate, result, error));
    auto stale = owners;
    ++stale[1].version;
    EXPECT_FALSE(rt.profile_preview_resources(stale, result, error));
    std::array<ObjectHandle, 17> oversized;
    oversized.fill(owners[0]);
    std::array<smalls::ProfilePreviewResources, 17> extra;
    EXPECT_FALSE(rt.profile_preview_resources(oversized, extra, error));
    EXPECT_EQ(result, saved);
    const auto calls = rt.execute_script("display_test.profile", "count_calls");
    ASSERT_TRUE(calls.ok());
    EXPECT_EQ(calls.value.data.ival, 0);
}

TEST_F(ProfileDisplays, PreviewResourcesRejectMalformedResultsAndKeepPreviousOutput)
{
    ASSERT_NO_THROW(start(preview_resource_hooks));
    auto* a = area();
    const std::array owners{add(a->stores)->handle(), add(a->stores)->handle()};
    auto& rt = kernel::runtime();
    std::array<smalls::ProfilePreviewResources, 2> result;
    ASSERT_TRUE(rt.profile_preview_resources(owners, result, error)) << error;
    const auto saved = result;
    for (int mode : {1, 2, 3, 4, 5, 7, 8, 9}) {
        ASSERT_NO_FATAL_FAILURE(bad(mode));
        EXPECT_FALSE(rt.profile_preview_resources(owners, result, error)) << mode;
        EXPECT_NE(error.find("[profile/previews]"), error.npos) << error;
        EXPECT_EQ(result, saved);
    }
    ASSERT_NO_FATAL_FAILURE(bad(0));
    for (const auto& text : {std::string(16 * 1024 + 1, 'a'), std::string{"bad\0text", 8}, std::string(1, char(0xff))}) {
        ASSERT_TRUE(rt.execute_script("display_test.profile", "set_message", {smalls::Value::make_heap(rt.alloc_string(text), rt.string_type())}).ok());
        EXPECT_FALSE(rt.profile_preview_resources(owners, result, error));
        EXPECT_NE(error.find("selection 0 owner"), error.npos) << error;
        EXPECT_EQ(result, saved);
    }
}

TEST_F(ProfileDisplays, PreviewResourcesBoundMaximumBatchAndAggregateMetadata)
{
    ASSERT_NO_THROW(start(preview_resource_hooks));
    auto* a = area();
    std::array<ObjectHandle, 16> owners;
    for (auto& owner : owners) {
        owner = add(a->stores)->handle();
    }
    auto& rt = kernel::runtime();
    std::array<smalls::ProfilePreviewResources, 16> result;
    ASSERT_NO_FATAL_FAILURE(bad(6));
    ASSERT_TRUE(rt.profile_preview_resources(owners, result, error)) << error;
    for (const auto& row : result) {
        EXPECT_EQ(row.resources.size(), 16u);
    }
    const auto saved = result;
    ASSERT_TRUE(rt.execute_script("display_test.profile", "set_resource",
                      {smalls::Value::make_heap(rt.alloc_string(std::string(Resref::maximum_size, 'a')), rt.string_type())})
            .ok());
    EXPECT_FALSE(rt.profile_preview_resources(owners, result, error));
    EXPECT_NE(error.find("exceeds 1 MiB"), error.npos) << error;
    EXPECT_EQ(result, saved);
}

TEST_F(ProfileDisplays, PreviewResourcesMissingHookAndWrongSignatureAreExplicit)
{
    ASSERT_NO_THROW(start(""));
    const auto owner = area()->handle();
    std::array<smalls::ProfilePreviewResources, 1> result;
    result[0].diagnostic = "old";
    ASSERT_TRUE(kernel::runtime().profile_preview_resources({&owner, 1}, result, error)) << error;
    EXPECT_EQ(result[0], smalls::ProfilePreviewResources{});
    kernel::services().shutdown();
    root = ObjectHandle{};
    EXPECT_THROW(start("fn preview_resources(objects: array!(object)): array!(int) { return {}; }"), std::runtime_error);
}

TEST_F(ProfileDisplays, AlternateProfileSuppliesOwnedDisplayAndNamesWithoutNwnData)
{
    ASSERT_NO_THROW(start());
    auto& rt = kernel::runtime();
    EXPECT_TRUE(rt.profile_displays_available());
    EXPECT_EQ(rt.type_id("nwn1.propsets.ItemStats", false), smalls::invalid_type_id);
    auto* a = area();
    auto* item = add(a->items);
    kernel::objects().components().get_or_create_visual(item->handle());
    auto* creature = add(a->creatures);
    kernel::objects().components().get_or_create_visual(creature->handle())->appearance = 8;
    const auto waypoint = add(a->waypoints)->handle();
    ObjectMarkerDisplay owned_marker;
    ASSERT_TRUE(rt.profile_marker_displays(std::span{&waypoint, 1}, std::span{&owned_marker, 1}, error)) << error;
    add(a->sounds);
    const auto count = kernel::objects().object_count();
    std::vector<WorkspaceAreaView> output;
    ASSERT_TRUE(capture(output)) << error;
    EXPECT_EQ(output[0].view.objects[1].ground_rotation, 2);
    EXPECT_EQ(output[0].view.models.back().model, "alternate_marker");
    EXPECT_EQ(output[0].view.objects.back().appearance, 31);
    ASSERT_EQ(output[0].view.toolset.sounds.size(), 1u);
    EXPECT_EQ(output[0].view.toolset.sounds[0].distance_min, 4);
    EXPECT_EQ(output[0].view.toolset.sounds[0].distance_max, 9);
    EXPECT_TRUE(output[0].view.toolset.sounds[0].random_position);
    LocString authored{4321};
    authored.add(LanguageID::english, "Alternate first");
    const auto reference = kernel::strings().make_text_ref(authored);
    name(reference);
    const std::array requests{ObjectNameSelection{creature->handle(), false}, ObjectNameSelection{creature->handle(), true}};
    std::array<LocString, 2> names;
    ASSERT_TRUE(rt.profile_creature_names(requests, names, error)) << error;
    EXPECT_EQ(names[0].strref(), 4321u);
    EXPECT_EQ(names[0].get(LanguageID::english), "Alternate first");
    EXPECT_EQ(names[1].get(LanguageID::english), "Alternate last");
    EXPECT_EQ(kernel::objects().object_count(), count);
    kernel::strings().set_text(reference, LanguageID::english, "changed");
    EXPECT_EQ(names[0].get(LanguageID::english), "Alternate first");
    a->clear();
    kernel::objects().destroy(root);
    root = ObjectHandle{};
    kernel::services().shutdown();
    EXPECT_EQ(owned_marker.model, "alternate_marker");
    EXPECT_TRUE(owned_marker.valid());
    AreaViewSnapshot snapshot{{123, 1, 0}, output[0].view};
    std::string wire;
    ASSERT_TRUE(encode_area_views(std::span{&snapshot, 1}, std::span{&wire, 1}, error)) << error;
    EXPECT_EQ(names[0].get(LanguageID::english), "Alternate first");
    ASSERT_NO_THROW(kernel::services().start());
    EXPECT_TRUE(kernel::runtime().profile_displays_available());
    EXPECT_EQ(kernel::runtime().type_id("nwn1.propsets.ItemStats", false), smalls::invalid_type_id);
}

TEST_F(ProfileDisplays, MalformedResultsPreserveViewsAndOnlyRequestedKindsRun)
{
    ASSERT_NO_THROW(start());
    auto* a = area();
    auto* item = add(a->items);
    kernel::objects().components().get_or_create_visual(item->handle());
    add(a->waypoints);
    add(a->sounds);
    std::vector<WorkspaceAreaView> output;
    ASSERT_TRUE(capture(output)) << error;
    for (int mode : {1, 2, 3, 4}) {
        bad(mode);
        EXPECT_FALSE(capture(output));
        EXPECT_FALSE(error.empty());
        EXPECT_EQ(output[0].view.models.back().model, "alternate_marker");
    }
    ASSERT_TRUE(capture(output, false)) << error; // Invalid sound is unrequested.
    EXPECT_TRUE(output[0].view.toolset.sounds.empty());
    bad(0);
    int32_t pose = 19;
    auto stale = item->handle();
    ++stale.version;
    EXPECT_FALSE(kernel::runtime().profile_item_displays(std::span{&stale, 1}, std::span{&pose, 1}, error));
    EXPECT_EQ(pose, 19);
    const std::array duplicate{item->handle(), item->handle()};
    std::array<int32_t, 2> poses{17, 18};
    EXPECT_FALSE(kernel::runtime().profile_item_displays(duplicate, poses, error));
    EXPECT_EQ(poses[0], 17);
    const std::vector<ObjectHandle> oversized(4097, item->handle());
    std::vector<int32_t> many_poses(oversized.size(), 17);
    EXPECT_FALSE(kernel::runtime().profile_item_displays(oversized, many_poses, error));
    EXPECT_EQ(many_poses.back(), 17);
    EXPECT_FALSE(kernel::runtime().profile_item_displays(std::span{&root, 1}, std::span{&pose, 1}, error));
    EXPECT_EQ(pose, 19);
}

TEST_F(ProfileDisplays, NameLimitsAreCheckedBeforeCopyAndFieldSelectionIsExact)
{
    ASSERT_NO_THROW(start());
    auto* a = area();
    auto* creature = add(a->creatures);
    LocString large;
    large.add(LanguageID::english, std::string(16 * 1024 + 1, 'x'));
    name(kernel::strings().make_text_ref(large));
    ObjectNameSelection request{creature->handle(), true};
    LocString output;
    ASSERT_TRUE(kernel::runtime().profile_creature_names(std::span{&request, 1}, std::span{&output, 1}, error));
    EXPECT_EQ(output.get(LanguageID::english), "Alternate last");
    request.last = false;
    EXPECT_FALSE(kernel::runtime().profile_creature_names(std::span{&request, 1}, std::span{&output, 1}, error));
    EXPECT_EQ(output.get(LanguageID::english), "Alternate last");
}

TEST_F(ProfileDisplays, MissingHooksRefuseRequestedWorkWithoutNwnFallback)
{
    ASSERT_NO_THROW(start(""));
    EXPECT_FALSE(kernel::runtime().profile_displays_available());
    auto* a = area();
    const auto handle = add(a->items)->handle();
    int32_t output = 17;
    EXPECT_FALSE(kernel::runtime().profile_item_displays(std::span{&handle, 1}, std::span{&output, 1}, error));
    EXPECT_EQ(output, 17);
    EXPECT_TRUE(kernel::runtime().profile_item_displays({}, {}, error));
    EXPECT_EQ(kernel::runtime().type_id("nwn1.propsets.ItemStats", false), smalls::invalid_type_id);
}

TEST_F(ProfileDisplays, InvalidHookSignatureRejectsProfileStartup)
{
    EXPECT_THROW(start("fn project_item_displays(objects: array!(object)): bool { return true; }"), std::runtime_error);
}

TEST_F(ProfileDisplays, StartupDeclarationsOwnOrderedCanonicalNamesWithoutNwnFallback)
{
    ASSERT_NO_THROW(start(R"(
fn startup_models(): array!(string) {
    var models: array!(string) = {"Alternate_Root", "second", "ALTERNATE_ROOT"};
    return models;
}
)"));
    Vector<String> names{"old"};
    ASSERT_TRUE(kernel::runtime().profile_startup_models(names, error)) << error;
    EXPECT_EQ(names, (Vector<String>{"alternate_root", "second"}));
    EXPECT_EQ(kernel::runtime().type_id("nwn1.propsets.ItemStats", false), smalls::invalid_type_id);
    kernel::services().shutdown();
    EXPECT_EQ(names, (Vector<String>{"alternate_root", "second"}));
}

TEST_F(ProfileDisplays, CreatureMotionsAreSelectedByTheActivePackage)
{
    ASSERT_NO_THROW(start(R"(
import core.array as A;
import core.display as D;
from core.display import { CreatureAnimation };
fn project_creature_animations(): array!(CreatureAnimation) {
    var rows: array!(CreatureAnimation) = {};
    A.push(rows, CreatureAnimation { motion = D.motion_swing, clips = {"strike", "jab"}, alternate_clips = {"riposte"}, duration = 0.75 });
    A.push(rows, CreatureAnimation { motion = D.motion_fall, clips = {"collapse"}, delay = 0.25, duration = 2.0 });
    return rows;
}
)"));
    const auto& motions = creature_animations();
    EXPECT_EQ(motions[CreatureMotion::swing].clips, (std::vector<std::string>{"strike", "jab"}));
    EXPECT_EQ(motions[CreatureMotion::swing].alternate_clips, (std::vector<std::string>{"riposte"}));
    EXPECT_TRUE(motions[CreatureMotion::fall].alternate_clips.empty());
    EXPECT_FLOAT_EQ(motions[CreatureMotion::swing].duration, 0.75f);
    EXPECT_FLOAT_EQ(motions[CreatureMotion::fall].delay, 0.25f);
    EXPECT_TRUE(motions[CreatureMotion::ready].clips.empty());
}

TEST_F(ProfileDisplays, InvalidCreatureMotionRejectsStartup)
{
    EXPECT_THROW(start(R"(
import core.array as A;
from core.display import { CreatureAnimation };
fn project_creature_animations(): array!(CreatureAnimation) {
    var rows: array!(CreatureAnimation) = {};
    A.push(rows, CreatureAnimation { motion = -1, clips = {"bad"} });
    return rows;
}
)"),
        std::runtime_error);
}

TEST_F(ProfileDisplays, MissingStartupDeclarationIsAnEmptyBatch)
{
    ASSERT_NO_THROW(start(""));
    EXPECT_TRUE(creature_animations()[CreatureMotion::swing].clips.empty());
    Vector<String> names{"old"};
    ASSERT_TRUE(kernel::runtime().profile_startup_models(names, error)) << error;
    EXPECT_TRUE(names.empty());
    EXPECT_TRUE(error.empty());
}

TEST_F(ProfileDisplays, EmptyStartupDeclarationIsValid)
{
    ASSERT_NO_THROW(start(R"(
fn startup_models(): array!(string) {
    var models: array!(string) = {};
    return models;
}
)"));
    Vector<String> names{"old"};
    ASSERT_TRUE(kernel::runtime().profile_startup_models(names, error)) << error;
    EXPECT_TRUE(names.empty());
}

TEST_F(ProfileDisplays, InvalidStartupSignatureRejectsBootstrap)
{
    EXPECT_THROW(start("fn startup_models(): bool { return true; }"), std::runtime_error);
}

TEST_F(ProfileDisplays, InvalidStartupNamesAndCountsPreserveThePreviousBatch)
{
    const auto hooks = std::string{projections} + R"(
fn startup_models(): array!(string) {
    var models: array!(string) = {"first"};
    if (bad == 1) { A.push(models, ""); }
    if (bad == 2) {
        var name = "";
        for (var i = 0; i < 4097; i += 1) { name += "x"; }
        A.push(models, name);
    }
    if (bad == 3) {
        for (var i = 0; i < 4096; i += 1) { A.push(models, "repeated"); }
    }
    return models;
}
)";
    ASSERT_NO_THROW(start(hooks));
    Vector<String> names{"retained"};
    for (int32_t mode : {1, 2, 3}) {
        bad(mode);
        EXPECT_FALSE(kernel::runtime().profile_startup_models(names, error));
        EXPECT_FALSE(error.empty());
        EXPECT_EQ(names, (Vector<String>{"retained"}));
    }
    bad(0);
    ASSERT_TRUE(kernel::runtime().profile_startup_models(names, error)) << error;
    EXPECT_EQ(names, (Vector<String>{"first"}));
}

TEST(ProfileDisplaysNwn, StartupDeclarationMatchesSharedMarkerConsumers)
{
    Vector<String> names;
    std::string error;
    ASSERT_TRUE(kernel::runtime().profile_startup_models(names, error)) << error;
    EXPECT_EQ(names, (Vector<String>{"gi_sound_area", "gi_sound_pos", "gi_sound_rndm", "gi_store", "spawnpoint"}));
    kernel::ModelCache cache{kernel::global_allocator()};
    size_t available = 0, bytes = 0;
    for (const auto& name : names) {
        auto data = kernel::resman().demand({Resref{name}, ResourceType::mdl});
        bytes += data.bytes.size();
        if (data.bytes.size() == 0) { continue; } // Optional in a server-only install.
        ++available;
        const StringView key = name;
        EXPECT_TRUE(cache.retain_models(std::span{&key, 1})) << name;
    }
    RecordProperty("installed_startup_models", static_cast<int>(available));
    RecordProperty("installed_root_source_bytes", std::to_string(bytes));
}

TEST_F(ProfileDisplays, PresenceQueryBoundsMissingSchemasAndStaleHandles)
{
    ASSERT_NO_THROW(start());
    auto& rt = kernel::runtime();
    const auto handle = area()->handle();
    auto stale = handle;
    ++stale.version;
    smalls::Runtime::ScopedRoots roots{rt, 2};
    const auto pointer = rt.create_array_typed(rt.object_type(), 4097);
    const auto input = smalls::Value::make_heap(pointer, rt.type_id("array!(object)", false));
    roots.add(input);
    const auto schema = smalls::Value::make_heap(rt.alloc_string("missing.Schema"), rt.string_type());
    roots.add(schema);
    auto* array = rt.get_array_typed(pointer);
    ASSERT_NE(array, nullptr);
    const auto query = [&]() { return rt.execute_script("display_test.profile", "query_presence", {input, schema}); };
    auto empty = query();
    ASSERT_TRUE(empty.ok()) << empty.error_message;
    EXPECT_EQ(rt.array_size(empty.value.data.hptr), 0u);
    array->append_value(smalls::Value::make_object(handle), rt);
    array->append_value(smalls::Value::make_object(stale), rt);
    auto missing = query();
    ASSERT_TRUE(missing.ok()) << missing.error_message;
    ASSERT_EQ(rt.array_size(missing.value.data.hptr), 2u);
    for (uint32_t i = 0; i < 2; ++i) {
        smalls::Value value;
        ASSERT_TRUE(rt.array_get(missing.value.data.hptr, i, value));
        EXPECT_FALSE(value.data.bval);
    }
    while (array->size() <= 4096) {
        array->append_value(smalls::Value::make_object(handle), rt);
    }
    EXPECT_FALSE(query().ok());
}

TEST_F(ProfileDisplays, FailedBlueprintLifecycleRollsBackNativeOwnershipAndCanRetry)
{
    std::string lifecycle = base;
    const std::string original_hook = "fn object_instantiated(_obj: object) {}";
    lifecycle.replace(lifecycle.find(original_hook), original_hook.size(), R"(
import core.array as A;
import core.object as O;
from display_test.propsets import { Loaded };
var reject = true;
var seen: array!(object) = {};
fn object_instantiated(obj: object) {
    A.push(seen, obj);
    var state = get_propset!(Loaded)(obj as Door);
    state.value += 1;
    if (reject && O.get_tag(obj) == "fail") { panic("deliberate blueprint lifecycle failure"); }
}
fn allow() { reject = false; }
fn seen_objects(): array!(object) { return seen; }
)");
    std::ofstream{package / "propsets.smalls"} << "[[propset(Door)]] type Loaded { value: int; };";
    ASSERT_NO_THROW(start("", lifecycle));
    BrowserCatalog catalog;
    catalog.world = 456;
    CatalogBlueprints owner{catalog.world, catalog.generation, kernel::services().generation(), kernel::resman().generation()};
    SCOPE_EXIT([&] {
        std::vector<uint32_t> ids;
        for (const auto& value : owner.roots) {
            if (value.document) { ids.push_back(value.document); }
        }
        EXPECT_TRUE(release_catalog_blueprints(owner, ids, error)) << error;
    });
    auto& objects = kernel::objects();
    auto* prototype = objects.make<Door>();
    const auto prototype_handle = prototype->handle();
    SCOPE_EXIT([&] { objects.destroy(prototype_handle); });
    nlohmann::json document;
    ASSERT_TRUE(serialize(prototype, document, SerializationProfile::blueprint));
    objects.destroy(prototype->handle());
    const auto add = [&](const char* tag) {
        document["object"]["resref"] = "door";
        document["object"]["tag"] = tag;
        const auto text = document.dump();
        const auto id = static_cast<uint32_t>(catalog.resources.size() + 1);
        const auto name = std::to_string(id) + ".utd.json";
        const auto file = package / name;
        std::ofstream{file} << text;
        catalog.resources.push_back({id, static_cast<uint32_t>(text.size()), ResourceType::utd, name, name, "json", false});
        catalog.sources.push_back({file, fs::last_write_time(file)});
        return id;
    };
    const std::array initial{add("resident")};
    CatalogBlueprintSources sources;
    std::array<ObjectHandle, 1> resident;
    ASSERT_TRUE(read_catalog_blueprints(catalog, initial, sources, error)) << error;
    ASSERT_TRUE(load_catalog_blueprints(owner, sources, resident, error)) << error;
    const auto stats = objects.stats();
    const auto roots = owner.roots;
    const std::array ids{add("fail"), add("good")}; // Reverse instantiation completes good before fail.
    ASSERT_TRUE(read_catalog_blueprints(catalog, ids, sources, error)) << error;
    std::array<ObjectHandle, 2> handles{resident[0], resident[0]};
    EXPECT_FALSE(load_catalog_blueprints(owner, sources, handles, error));
    EXPECT_NE(error.find("instantiation failed"), error.npos) << error;
    EXPECT_NE(error.find("resource='2.utd'"), error.npos) << error;
    EXPECT_EQ(owner.roots, roots);
    EXPECT_EQ(objects.stats(), stats);
    EXPECT_EQ(handles[0], resident[0]);
    EXPECT_EQ(handles[1], resident[0]);
    auto& runtime = kernel::runtime();
    const auto seen = runtime.execute_script("display_test.profile", "seen_objects");
    ASSERT_TRUE(seen.ok());
    const auto schema = runtime.type_id("display_test.propsets.Loaded", false);
    std::array<ObjectHandle, 2> failed;
    for (size_t i = 0; i < failed.size(); ++i) {
        smalls::Value value;
        ASSERT_TRUE(runtime.array_get(seen.value.data.hptr, static_cast<uint32_t>(i + 1), value));
        failed[i] = value.data.oval;
        EXPECT_FALSE(objects.valid(failed[i]));
        EXPECT_NE(runtime.find_propset_ref(schema, failed[i]).storage, smalls::ValueStorage::propset);
    }
    ASSERT_TRUE(runtime.execute_script("display_test.profile", "allow").ok());
    ASSERT_TRUE(load_catalog_blueprints(owner, sources, handles, error)) << error;
    EXPECT_NE(handles[0], handles[1]);
    for (const auto handle : handles) {
        EXPECT_TRUE(objects.valid(handle));
        EXPECT_NE(handle, failed[0]);
        EXPECT_NE(handle, failed[1]);
    }
    EXPECT_TRUE(objects.valid(resident[0]));
}

TEST_F(ProfileDisplays, NativeLifecycleFailureDoesNotCacheSuccessfulInstantiation)
{
    std::string lifecycle = base;
    const std::string original_hook = "fn object_instantiated(_obj: object) {}";
    lifecycle.replace(lifecycle.find(original_hook), original_hook.size(), R"(
var reject = true;
fn object_instantiated(_obj: object) { if (reject) { panic("deliberate native lifecycle failure"); } }
fn allow() { reject = false; }
)");
    ASSERT_NO_THROW(start("", lifecycle));
    auto& objects = kernel::objects();
    const std::array<ObjectBase*, 4> values{objects.make<Creature>(), objects.make<Item>(), objects.make<Placeable>(), objects.make<Door>()};
    SCOPE_EXIT([&] { for (auto* value : values) { objects.destroy(value->handle()); } });
    for (auto* value : values) {
        EXPECT_FALSE(value->instantiate());
        EXPECT_FALSE(value->instantiate()); // A failed hook must not set the completed flag.
    }
    ASSERT_TRUE(kernel::runtime().execute_script("display_test.profile", "allow").ok());
    for (auto* value : values) {
        EXPECT_TRUE(value->instantiate());
    }
}

TEST(ProfileDisplaysNwn, MissingRequiredPropsetsAreNotMaterializedDuringProjection)
{
    auto& rt = kernel::runtime();
    const auto item = kernel::objects().make<Item>()->handle();
    const auto sound = kernel::objects().make<Sound>()->handle();
    const auto creature = kernel::objects().make<Creature>()->handle();
    const auto marker = kernel::objects().make<Waypoint>()->handle();
    for (const auto object : {item, sound, creature, marker}) {
        rt.free_object_propsets(object);
    }
    int32_t pose = 17;
    ObjectSoundDisplay display;
    LocString name;
    const ObjectNameSelection selection{creature};
    std::string error;
    EXPECT_FALSE(rt.profile_item_displays(std::span{&item, 1}, std::span{&pose, 1}, error));
    EXPECT_FALSE(rt.profile_sound_displays(std::span{&sound, 1}, std::span{&display, 1}, error));
    EXPECT_FALSE(rt.profile_creature_names(std::span{&selection, 1}, std::span{&name, 1}, error));
    ObjectMarkerDisplay fallback;
    EXPECT_TRUE(rt.profile_marker_displays(std::span{&marker, 1}, std::span{&fallback, 1}, error));
    EXPECT_FALSE(fallback.valid());
    EXPECT_FALSE(fallback.error.empty());
    for (const auto& [object, schema] : {std::pair{item, "nwn1.propsets.ItemStats"},
             std::pair{sound, "nwn1.propsets.SoundState"}, std::pair{creature, "nwn1.propsets.CreatureDescriptor"},
             std::pair{marker, "nwn1.propsets.WaypointState"}}) {
        EXPECT_NE(rt.find_propset_ref(rt.type_id(schema, false), object).storage, smalls::ValueStorage::propset);
        kernel::objects().destroy(object);
    }
}
constexpr auto creature_projections = R"(
import core.array as A;
from core.display import { CreatureModelDisplay };
var bad = 0;
fn set_bad(value: int) { bad = value; }
fn project_creature_models(appearances: array!(int), variants: array!(int)): array!(CreatureModelDisplay) {
    var result: array!(CreatureModelDisplay) = {};
    if (bad == 1) { return result; }
    for (var i = 0; i < A.len(appearances); i += 1) {
        var names: array!(string) = {"ALT_ROOT", "fallback"};
        var message = "";
        if (appearances[i] < 0) { names = {}; message = "unknown appearance"; }
        if (bad == 2) { names[0] = ""; }
        if (bad == 3) {
            var name = "";
            for (var j = 0; j < 4097; j += 1) { name += "x"; }
            names[0] = name;
        }
        if (bad == 4) { for (var j = 0; j < 4096; j += 1) { A.push(names, "extra"); } }
        var scale = 2.5;
        if (bad == 5) { scale = -1.0; }
        if (bad == 6) { names = {}; }
        if (bad == 7) { message = "contradictory success"; }
        A.push(result, CreatureModelDisplay { models = names, error = message,
            humanoid = variants[i] == 17, wing_tail_scale = scale,
            helmet_scale = 1.25, hand_item_scale = 0.5, hand_item_visible = false });
    }
    return result;
}
)";

TEST_F(ProfileDisplays, CreatureModelsUseSelectedProfileWithoutObjectsOrNwnRules)
{
    ASSERT_NO_THROW(start(creature_projections));
    const std::array input{CreatureModelSelection{812, 17}, CreatureModelSelection{812, -8}, CreatureModelSelection{-1, 0}};
    std::array<CreatureModelDisplay, 3> output;
    const auto count = kernel::objects().object_count();
    ASSERT_TRUE(kernel::runtime().profile_creature_models(input, output, error)) << error;
    EXPECT_EQ(output[0].models, (std::vector<std::string>{"alt_root", "fallback"}));
    EXPECT_TRUE(output[0].humanoid);
    EXPECT_FALSE(output[1].humanoid);
    EXPECT_FLOAT_EQ(output[0].wing_tail_scale, 2.5f);
    EXPECT_FLOAT_EQ(output[0].helmet_scale, 1.25f);
    EXPECT_FLOAT_EQ(output[0].hand_item_scale, 0.5f);
    EXPECT_FALSE(output[0].hand_item_visible);
    EXPECT_FALSE(output[2].valid());
    EXPECT_EQ(output[2].error, "unknown appearance");
    EXPECT_EQ(kernel::objects().object_count(), count);
    kernel::services().shutdown();
    EXPECT_EQ(output[0].models[0], "alt_root"); // No VM/Strings lifetime dependency.
    EXPECT_EQ(output[2].error, "unknown appearance");
}

TEST_F(ProfileDisplays, CreatureModelsRejectMalformedOutputsAtomically)
{
    ASSERT_NO_THROW(start(creature_projections));
    const std::array input{CreatureModelSelection{812, 17}, CreatureModelSelection{812, 17}};
    std::array<CreatureModelDisplay, 2> output;
    for (auto& row : output) {
        row.models = {"retained"};
    }
    for (int mode = 1; mode <= 7; ++mode) {
        bad(mode);
        EXPECT_FALSE(kernel::runtime().profile_creature_models(input, output, error)) << mode;
        EXPECT_FALSE(error.empty()) << mode;
        for (const auto& row : output) {
            EXPECT_EQ(row.models, (std::vector<std::string>{"retained"}));
        }
    }
    bad(0);
    EXPECT_FALSE(kernel::runtime().profile_creature_models(input, std::span{output}.first(1), error));
    std::vector<CreatureModelSelection> oversized(4097);
    std::vector<CreatureModelDisplay> excess(4097);
    EXPECT_FALSE(kernel::runtime().profile_creature_models(oversized, excess, error));
    EXPECT_TRUE(kernel::runtime().profile_creature_models({}, {}, error));
}

TEST_F(ProfileDisplays, CreatureModelHookMissingAndWrongSignatureAreExplicit)
{
    ASSERT_NO_THROW(start());
    const CreatureModelSelection input{6, 0};
    CreatureModelDisplay output;
    output.models = {"retained"};
    EXPECT_FALSE(kernel::runtime().profile_creature_models(std::span{&input, 1}, std::span{&output, 1}, error));
    EXPECT_EQ(output.models[0], "retained");
    kernel::services().shutdown();
    EXPECT_THROW(start("fn project_creature_models(): int { return 0; }"), std::runtime_error);
}

TEST(ProfileDisplaysNwn, CreatureModelsCoverInstalledAppearanceRows)
{
    const auto count = kernel::rules().appearances.entries.size();
    size_t fixed = 0, humanoid = 0, invalid = 0;
    std::string error;
    for (size_t begin = 0; begin < count; begin += 128) {
        std::vector<CreatureModelSelection> input;
        for (size_t i = begin; i < std::min(begin + 128, count); ++i) {
            input.push_back({static_cast<int32_t>(i), 0});
            input.push_back({static_cast<int32_t>(i), 1});
        }
        std::vector<CreatureModelDisplay> output(input.size());
        ASSERT_TRUE(kernel::runtime().profile_creature_models(input, output, error)) << error << " at row " << begin;
        for (const auto& row : output) {
            if (!row.valid()) {
                ++invalid;
            } else if (row.humanoid) {
                ++humanoid;
                EXPECT_LE(row.models.size(), 3u);
            } else {
                ++fixed;
                EXPECT_EQ(row.models.size(), 1u);
            }
        }
    }
    EXPECT_GT(fixed, 0u);
    EXPECT_GT(humanoid, 0u);
    RecordProperty("appearance_variants", std::to_string(count * 2));
    RecordProperty("fixed_model_recipes", std::to_string(fixed));
    RecordProperty("humanoid_recipes", std::to_string(humanoid));
    RecordProperty("invalid_appearance_variants", std::to_string(invalid));
}

TEST(ProfileDisplaysNwn, CreatureModelsShareAppearanceRulesAndOrderedRigFallbacks)
{
    ASSERT_GT(kernel::rules().appearances.entries.size(), 6u);
    auto* appearance = &kernel::rules().appearances.entries[6];
    const auto original = *appearance;
    const auto restore = scope_exit([&] { *appearance = original; });
    appearance->label = "Human-Test Label";
    appearance->model = Resref{"h"};
    appearance->model_type = AppearanceModelType::parts;
    appearance->wing_tail_scale = 1.75f;
    appearance->helmet_scale_m = 0.75f;
    appearance->helmet_scale_f = 1.25f;
    appearance->weapon_scale = 0.5f;
    appearance->has_arms = true;
    const std::array input{CreatureModelSelection{6, 0}, CreatureModelSelection{6, 1},
        CreatureModelSelection{6, 99}, CreatureModelSelection{-1, 0}, CreatureModelSelection{23, 0}};
    std::array<CreatureModelDisplay, 5> output;
    std::string error;
    ASSERT_TRUE(kernel::runtime().profile_creature_models(input, output, error)) << error;
    EXPECT_EQ(output[0].models, (std::vector<std::string>{"pmh0", "a_human_test_label", "a_ma"}));
    EXPECT_EQ(output[1].models, (std::vector<std::string>{"pfh0", "a_human_test_label", "a_fa"}));
    EXPECT_EQ(output[2].models, output[0].models);
    EXPECT_FLOAT_EQ(output[0].wing_tail_scale, 1.75f);
    EXPECT_FLOAT_EQ(output[0].helmet_scale, 0.75f);
    EXPECT_FLOAT_EQ(output[1].helmet_scale, 1.25f);
    EXPECT_FLOAT_EQ(output[0].hand_item_scale, 0.5f);
    EXPECT_TRUE(output[0].hand_item_visible);
    EXPECT_FALSE(output[3].valid());
    EXPECT_FALSE(output[3].error.empty());
    ASSERT_TRUE(output[4].valid());
    EXPECT_FALSE(output[4].humanoid);
    EXPECT_EQ(output[4].models.size(), 1u);
    appearance->has_arms = false;
    ASSERT_TRUE(kernel::runtime().profile_creature_models(input, output, error)) << error;
    EXPECT_FALSE(output[0].hand_item_visible);
    EXPECT_FLOAT_EQ(output[0].hand_item_scale, 1.0f);
    appearance->label = std::string(Resref::maximum_size + 1, 'x');
    ASSERT_TRUE(kernel::runtime().profile_creature_models(input, output, error)) << error;
    EXPECT_EQ(output[0].models, (std::vector<std::string>{"pmh0", "a_ma"}));
}

constexpr auto area_projections = R"(
import core.array as A;
from core.display import { ToolsetModelDisplay };
var bad = 0;
fn set_bad(value: int) { bad = value; }
fn project_model_uses(types: array!(int), kinds: array!(int), slots: array!(int), parts: array!(int),
    humanoid: array!(bool), hands: array!(bool)): array!(int) {
    var result: array!(int) = {};
    if (bad == 1) { return result; }
    for (var i = 0; i < A.len(types); i += 1) {
        var use = 0;
        if (types[i] == 97 && kinds[i] == 3 && slots[i] == 81 && parts[i] == 72 && humanoid[i] && !hands[i]) { use = 3; }
        if (bad == 2) { use = 4; }
        A.push(result, use);
    }
    return result;
}
fn project_toolset_models(types: array!(int), positional: array!(bool), random_position: array!(bool)): array!(ToolsetModelDisplay) {
    var result: array!(ToolsetModelDisplay) = {};
    if (bad == 1) { return result; }
    for (var i = 0; i < A.len(types); i += 1) {
        var name = "";
        if (types[i] == 97 && positional[i] && random_position[i]) { name = "ALTERNATE_HELPER"; }
        var scale = 2.5;
        if (bad == 2) { scale = 0.0; }
        A.push(result, ToolsetModelDisplay { model = name, scale = scale, render = false });
    }
    return result;
}
)";

TEST_F(ProfileDisplays, AreaAssetPolicyUsesSelectedProfileAndOwnsResults)
{
    ASSERT_NO_THROW(start(area_projections));
    const std::array selections{SceneModelSelection{97, 3, 81, 72, true, false}, SceneModelSelection{}};
    std::array<int32_t, 2> uses;
    ASSERT_TRUE(kernel::runtime().profile_model_uses(selections, uses, error)) << error;
    EXPECT_EQ(uses, (std::array<int32_t, 2>{3, 0}));
    const std::array helpers{ToolsetModelSelection{97, true, true}, ToolsetModelSelection{}};
    std::array<ToolsetModelDisplay, 2> models;
    ASSERT_TRUE(kernel::runtime().profile_toolset_models(helpers, models, error)) << error;
    EXPECT_EQ(models[0].model, "alternate_helper");
    EXPECT_TRUE(models[1].model.empty());
    EXPECT_FLOAT_EQ(models[0].scale, 2.5f);
    EXPECT_FALSE(models[0].render);
    for (int mode : {1, 2}) {
        bad(mode);
        EXPECT_FALSE(kernel::runtime().profile_model_uses(selections, uses, error));
        EXPECT_EQ(uses, (std::array<int32_t, 2>{3, 0}));
        EXPECT_FALSE(kernel::runtime().profile_toolset_models(helpers, models, error));
        EXPECT_EQ(models[0].model, "alternate_helper");
    }
    EXPECT_FALSE(kernel::runtime().profile_model_uses(selections, {}, error));
    EXPECT_FALSE(kernel::runtime().profile_toolset_models(helpers, {}, error));
    std::vector<SceneModelSelection> excess(4097);
    std::vector<int32_t> extra(4097);
    EXPECT_FALSE(kernel::runtime().profile_model_uses(excess, extra, error));
    std::vector<ToolsetModelSelection> many(4097);
    std::vector<ToolsetModelDisplay> outputs(4097);
    EXPECT_FALSE(kernel::runtime().profile_toolset_models(many, outputs, error));
    kernel::services().shutdown();
    EXPECT_EQ(models[0].model, "alternate_helper");
}

TEST_F(ProfileDisplays, AreaAssetHooksAreOptionalButRequiredForNonemptyUse)
{
    ASSERT_NO_THROW(start());
    SceneModelSelection input;
    int32_t use = 19;
    ToolsetModelSelection helper;
    ToolsetModelDisplay model{.model = "retained"};
    EXPECT_TRUE(kernel::runtime().profile_model_uses({}, {}, error));
    EXPECT_TRUE(kernel::runtime().profile_toolset_models({}, {}, error));
    EXPECT_FALSE(kernel::runtime().profile_model_uses(std::span{&input, 1}, std::span{&use, 1}, error));
    EXPECT_FALSE(kernel::runtime().profile_toolset_models(std::span{&helper, 1}, std::span{&model, 1}, error));
    EXPECT_EQ(use, 19);
    EXPECT_EQ(model.model, "retained");
    for (const auto hook : {"fn project_model_uses(): int { return 0; }", "fn project_toolset_models(): int { return 0; }"}) {
        kernel::services().shutdown();
        EXPECT_THROW(start(hook), std::runtime_error);
    }
}

TEST(ProfileDisplaysNwn, AreaModelSelectionAndHelperRecipesMatchExistingConsumerPolicy)
{
    const int32_t creature = static_cast<int32_t>(ObjectType::creature);
    const std::array selections{
        SceneModelSelection{creature, ObjectVisualModelKind::root, -1, 0, true, true},
        SceneModelSelection{creature, ObjectVisualModelKind::creature_model_part, -1, 0, true, true},
        SceneModelSelection{creature, ObjectVisualModelKind::creature_model_part, -1, 0, false, true},
        SceneModelSelection{creature, ObjectVisualModelKind::item_model, 4, 0, true, false},
        SceneModelSelection{creature, ObjectVisualModelKind::item_model, 4, 0, true, true},
        SceneModelSelection{creature, ObjectVisualModelKind::creature_model_part, 6, 0, false, false},
        SceneModelSelection{static_cast<int32_t>(ObjectType::placeable), ObjectVisualModelKind::root}};
    std::array<int32_t, selections.size()> uses;
    std::string error;
    ASSERT_TRUE(kernel::runtime().profile_model_uses(selections, uses, error)) << error;
    EXPECT_EQ(uses, (std::array<int32_t, 7>{0, 1, 0, 0, 1, 3, 2}));
    const std::array helpers{
        ToolsetModelSelection{static_cast<int32_t>(ObjectType::sound), false, false},
        ToolsetModelSelection{static_cast<int32_t>(ObjectType::sound), true, false},
        ToolsetModelSelection{static_cast<int32_t>(ObjectType::sound), true, true},
        ToolsetModelSelection{static_cast<int32_t>(ObjectType::store)},
        ToolsetModelSelection{static_cast<int32_t>(ObjectType::encounter)}};
    std::array<ToolsetModelDisplay, helpers.size()> models;
    ASSERT_TRUE(kernel::runtime().profile_toolset_models(helpers, models, error)) << error;
    const std::array names{"gi_sound_area", "gi_sound_pos", "gi_sound_rndm", "gi_store", "spawnpoint"};
    for (size_t i = 0; i < names.size(); ++i) {
        EXPECT_EQ(models[i].model, names[i]);
        EXPECT_FLOAT_EQ(models[i].scale, i < 3 ? 0.25f : 1.0f);
        EXPECT_EQ(models[i].render, i != 4);
    }
}

} // namespace

TEST_F(ProfileDisplays, InspectionsUseOnlySelectedProfileAndOwnTheirRows)
{
    start(R"(
import core.array as A;
from core.inspection import { Row, View };
var bad = 0;
fn set_bad(value: int) { bad = value; }
fn project_object_inspections(objects: array!(object), surfaces: array!(int), languages: array!(int)): array!(View) {
    var result: array!(View) = {};
    if (bad == 1) { return result; }
    for (var index = 0; index < A.len(objects); index += 1) {
        var rows: array!(Row) = {};
        if (bad == 6) {
            var empty: Row;
            A.push(rows, empty);
        }
        var count = 1;
        if (bad == 2) { count = 128; }
        var text = f"{languages[index]}";
        if (bad == 3 || bad == 4) {
            text = "x";
            for (var i = 0; i < 14; i += 1) { text = text + text; }
            if (bad == 3) { text = text + "x"; }
            else { count = 65; }
        }
        var group = "Alternate";
        if (bad == 5 && index == 1) { group = ""; }
        for (var i = 0; i < count; i += 1) {
            A.push(rows, Row {group = group, label = "Language", value = text});
        }
        A.push(result, View {rows = rows});
    }
    return result;
}
)");
    auto* object = area();
    auto& rt = kernel::runtime();
    EXPECT_EQ(rt.type_id("nwn1.propsets.CreatureStats", false), smalls::invalid_type_id);
    std::vector<ObjectInspectionSelection> input{{object->handle(), ObjectInspectionSurface::details, LanguageID::french}};
    std::vector<ObjectInspection> output(1);
    ASSERT_TRUE(rt.profile_object_inspections(input, output, error)) << error;
    ASSERT_EQ(output[0].rows.size(), 1);
    EXPECT_EQ(output[0].rows[0].group, "Alternate");
    EXPECT_EQ(output[0].rows[0].value, "1");
    EXPECT_TRUE(rt.profile_inspections_available());
    const auto saved = output;
    const auto valid = input;
    const auto rejected = [&] {
        EXPECT_FALSE(rt.profile_object_inspections(input, output, error));
        EXPECT_FALSE(error.empty());
        EXPECT_EQ(output, saved);
        input = valid;
    };
    bad(1);
    rejected();
    bad(2);
    rejected();
    bad(3);
    rejected();
    bad(4);
    rejected();
    bad(6);
    rejected();
    bad(0);
    input[0].object.version = (input[0].object.version + 1) & ObjectHandle::max_version;
    rejected();
    input[0].object.type = ObjectType::item;
    rejected();
    input[0].language = LanguageID::invalid;
    rejected();
    input[0].surface = ObjectInspectionSurface::creature_sheet;
    rejected();
    input[0].surface = static_cast<ObjectInspectionSurface>(99);
    rejected();
    auto duplicates = std::vector{valid[0], valid[0]};
    std::vector<ObjectInspection> duplicate_output{saved[0], saved[0]};
    EXPECT_FALSE(rt.profile_object_inspections(duplicates, duplicate_output, error));
    EXPECT_EQ(duplicate_output[0], saved[0]);
    duplicates[1].language = LanguageID::english;
    bad(5);
    EXPECT_FALSE(rt.profile_object_inspections(duplicates, duplicate_output, error));
    EXPECT_EQ(duplicate_output, (std::vector{saved[0], saved[0]}));
    bad(0);
    auto oversized = std::vector<ObjectInspectionSelection>(object_inspection_batch_limit + 1, valid[0]);
    std::vector<ObjectInspection> oversized_output(oversized.size());
    EXPECT_FALSE(rt.profile_object_inspections(oversized, oversized_output, error));
    object->clear();
    kernel::objects().destroy(root);
    root = ObjectHandle{};
    kernel::services().shutdown();
    EXPECT_EQ(output, saved);
    EXPECT_TRUE(validate_object_inspections(output, error)) << error;
}

TEST_F(ProfileDisplays, MissingInspectionHookDoesNotFallBackToNativeFields)
{
    start("");
    EXPECT_FALSE(kernel::runtime().profile_inspections_available());
    const ObjectInspectionSelection input{area()->handle()};
    ObjectInspection output{input, {{"Saved", "Label", "Value"}}};
    const auto saved = output;
    EXPECT_FALSE(kernel::runtime().profile_object_inspections(std::span{&input, 1}, std::span{&output, 1}, error));
    EXPECT_FALSE(error.empty());
    EXPECT_EQ(output, saved);
}

TEST_F(ProfileDisplays, InspectionHookSignatureIsValidated)
{
    EXPECT_THROW(start(R"(
fn project_object_inspections(objects: array!(object)): int { return 0; }
)"),
        std::runtime_error);
}

TEST_F(ProfileDisplays, CollectionPagesUseOnlySelectedProfileAndRejectMalformedResultsAtomically)
{
    start(R"(
import core.array as A;
from core.object_list import { Row, Page };
var bad = 0;
var member: object;
fn set_bad(value: int) { bad = value; }
fn set_member(value: object) { member = value; }
fn project_object_lists(objects: array!(object), surfaces: array!(int), languages: array!(int),
    first: array!(int), counts: array!(int)): array!(Page) {
    var result: array!(Page) = {};
    if (bad == 1) { return result; }
    for (var i = 0; i < A.len(objects); i += 1) {
        var total = 1;
        if (bad == 2) { total = -1; }
        var rows: array!(Row) = {};
        var text = f"{languages[i]}";
        if (bad == 4) {
            text = "x";
            for (var n = 0; n < 15; n += 1) { text = text + text; }
        }
        if (first[i] == 0) {
            A.push(rows, Row {member = member, cell0 = "Alternate", cell1 = text, cell2 = "", cell3 = "7"});
        }
        if (bad == 3) { rows = {}; }
        if (bad == 5 && i == 1) { var empty: Row; rows = {empty}; }
        if (bad == 6) { total = 2; A.push(rows, rows[0]); }
        A.push(result, Page {total = total, rows = rows});
    }
    return result;
}
)");
    auto* a = area();
    const auto owner = add(a->stores)->handle();
    const auto member = add(a->items)->handle();
    auto& rt = kernel::runtime();
    ASSERT_TRUE(rt.execute_script("display_test.profile", "set_member", {smalls::Value::make_object(member)}).ok());
    EXPECT_TRUE(rt.profile_lists_available());
    EXPECT_EQ(rt.type_id("nwn1.propsets.ItemStats", false), smalls::invalid_type_id);
    std::array input{ObjectListSelection{.owner = owner, .language = LanguageID::french},
        ObjectListSelection{.owner = owner, .language = LanguageID::english}};
    std::array<ObjectListPage, 2> output;
    ASSERT_TRUE(rt.profile_object_lists(input, output, error)) << error;
    EXPECT_EQ(output[0].rows[0].cells[0], "Alternate");
    EXPECT_EQ(output[0].rows[0].cells[1], "1");
    EXPECT_EQ(output[0].rows[0].member, member);
    const auto saved = output;
    for (int mode = 1; mode <= 6; ++mode) {
        bad(mode);
        EXPECT_FALSE(rt.profile_object_lists(input, output, error));
        EXPECT_FALSE(error.empty());
        EXPECT_EQ(output, saved);
    }
    bad(0);
    const auto valid_input = input;
    for (int invalid = 0; invalid < 8; ++invalid) {
        input = valid_input;
        if (invalid == 0) { ++input[0].owner.version; }
        if (invalid == 1) { input[0].count = 0; }
        if (invalid == 2) { input[0].count = object_list_page_limit + 1; }
        if (invalid == 3) { input[0].first = 2; }
        if (invalid == 4) { input[0].language = LanguageID::invalid; }
        if (invalid == 5) { input[0].surface = static_cast<ObjectListSurface>(99); }
        if (invalid == 6) { input[1] = input[0]; }
        if (invalid == 7) {
            input[0].owner = a->handle();
            input[0].owner.type = ObjectType::store;
        }
        EXPECT_FALSE(rt.profile_object_lists(input, output, error));
        EXPECT_EQ(output, saved);
    }
    auto spoofed = owner;
    spoofed.type = ObjectType::item;
    ASSERT_TRUE(rt.execute_script("display_test.profile", "set_member", {smalls::Value::make_object(spoofed)}).ok());
    EXPECT_FALSE(rt.profile_object_lists(valid_input, output, error));
    EXPECT_EQ(output, saved);
    a->clear();
    kernel::objects().destroy(root);
    root = ObjectHandle{};
    kernel::services().shutdown();
    EXPECT_EQ(output, saved);
    EXPECT_TRUE(validate_object_lists(output, error)) << error;
}

TEST_F(ProfileDisplays, MissingCollectionHookDoesNotFallBackToNativeInventory)
{
    start("");
    EXPECT_FALSE(kernel::runtime().profile_lists_available());
    const ObjectListSelection input{.owner = add(area()->stores)->handle()};
    ObjectListPage output{.total = 17};
    const auto saved = output;
    EXPECT_FALSE(kernel::runtime().profile_object_lists(std::span{&input, 1}, std::span{&output, 1}, error));
    EXPECT_FALSE(error.empty());
    EXPECT_EQ(output, saved);
}

TEST_F(ProfileDisplays, CollectionHookSignatureIsValidated)
{
    EXPECT_THROW(start("fn project_object_lists(objects: array!(object)): int { return 0; }"), std::runtime_error);
}

TEST(NwnObjectLists, StorePagesMatchExistingColumnsAcrossCategoriesWithoutNestedGraphs)
{
    auto& objects = kernel::objects();
    auto& rt = kernel::runtime();
    auto* store = objects.make<Store>();
    ASSERT_NE(store, nullptr);
    const auto handle = store->handle();
    auto cleanup = scope_exit([&] { if (objects.valid(handle)) { objects.destroy(handle); } });
    std::vector<ObjectHandle> members;
    const auto add_item = [&](Inventory& inventory, const std::string& label) {
        auto* item = objects.make<Item>();
        item->name.add(LanguageID::english, label);
        item->name.add(LanguageID::french, "fr " + label);
        item->resref = Resref{label};
        inventory.items.push_back({false, 0, 0, item->handle()});
        members.push_back(item->handle());
        return item;
    };
    auto* bag = add_item(store->inventory().armor, "armor0");
    auto* nested = objects.make<Item>();
    // An oversized unselected name proves that paging does not project children.
    nested->name.add(LanguageID::english, std::string(object_list_text_limit + 1, 'x'));
    bag->inventory().items.push_back({false, 0, 0, nested->handle()});
    add_item(store->inventory().armor, "armor1");
    // Existing native readers/counts skip unresolved entries in the same order.
    store->inventory().miscellaneous.items.push_back({false, 0, 0, Resref{"unresolved"}});
    for (int i = 0; i < 130; ++i) {
        add_item(store->inventory().miscellaneous, "misc" + std::to_string(i));
    }
    add_item(store->inventory().potions, "potion");
    add_item(store->inventory().weapons, "weapon");
    const auto type = rt.type_id("nwn1.propsets.ItemStats", false);
    const auto* definition = rt.get_struct_def(type);
    ASSERT_NE(definition, nullptr);
    ASSERT_TRUE(rt.write_struct_value_field(rt.get_or_create_propset_ref(type, members[1]), definition,
        definition->field_index("stack_size"), smalls::Value::make_int(23)));
    const std::array input{ObjectListSelection{.owner = handle, .language = LanguageID::french, .first = 1, .count = 3},
        ObjectListSelection{.owner = handle, .first = 128},
        ObjectListSelection{.owner = handle, .first = 134}};
    std::array<ObjectListPage, input.size()> output;
    const auto count = objects.object_count();
    std::string error;
    ASSERT_TRUE(rt.profile_object_lists(input, output, error)) << error;
    EXPECT_EQ(objects.object_count(), count);
    EXPECT_EQ(output[0].total, 134u);
    ASSERT_EQ(output[0].rows.size(), 3u);
    EXPECT_EQ(output[0].rows[0].cells, (std::array<std::string, 4>{"Armor", "fr armor1", "armor1", "23"}));
    EXPECT_EQ(output[0].rows[1].cells[0], "Miscellaneous");
    EXPECT_EQ(output[0].rows[1].cells[1], "fr misc0");
    EXPECT_EQ(output[0].rows[0].member, members[1]);
    ASSERT_EQ(output[1].rows.size(), 6u);
    EXPECT_EQ(output[1].rows[0].member, members[128]);
    EXPECT_EQ(output[1].rows[4].cells[0], "Potions");
    EXPECT_EQ(output[1].rows[5].cells[0], "Weapons");
    EXPECT_TRUE(output[2].rows.empty());
    EXPECT_EQ(output[2].total, 134u);
    const auto saved = output;
    objects.destroy(handle);
    EXPECT_TRUE(validate_object_lists(output, error));
    EXPECT_EQ(output, saved);
}

TEST(NwnObjectLists, NativeInventoryUiKeepsItsOneArgumentCallAndLegacyNameLookup)
{
    auto& rt = kernel::runtime();
    auto* item = kernel::objects().make<Item>();
    ASSERT_NE(item, nullptr);
    const auto handle = item->handle();
    auto cleanup = scope_exit([&] { kernel::objects().destroy(handle); });
    item->name.add(LanguageID::english, "Legacy name");
    item->name.add(LanguageID::french, "Autre nom");
    const auto item_type = rt.object_subtype_for_tag(ObjectType::item);
    const auto array = rt.create_array_typed(item_type, 1);
    auto value = smalls::Value::make_object(handle);
    value.type_id = item_type;
    rt.get_array_typed(array)->append_value(value, rt);
    const auto result = rt.execute_script("nwn1.item", "get_inventory_editor_rows",
        {smalls::Value::make_heap(array, rt.type_id("array!(Item)", false))});
    ASSERT_TRUE(result.ok()) << result.error_message;
    ASSERT_EQ(rt.array_size(result.value.data.hptr), 1u);
    smalls::Value row;
    ASSERT_TRUE(rt.array_get(result.value.data.hptr, 0, row));
    const auto* definition = rt.get_struct_def(row.type_id);
    ASSERT_NE(definition, nullptr);
    const auto name = rt.read_struct_value_field(row, definition, definition->field_index("name"));
    EXPECT_EQ(rt.get_string_view(name.data.hptr), kernel::strings().get(item->name));
}

TEST_F(ProfileDisplays, ListAdmissionChecksNativeOwnershipWithoutProfileSpecificPresentationRules)
{
    start(std::string{projections} + R"(
from core.object_list import { Row, Page };
var member: object;
fn set_member(value: object) { member = value; }
fn project_object_lists(objects: array!(object), surfaces: array!(int), languages: array!(int),
    first: array!(int), counts: array!(int)): array!(Page) {
    var row = Row {member = member, cell0 = "Alternate", cell1 = "Custom", cell2 = "", cell3 = "7"};
    return {Page {total = 1, rows = {row}}};
}
)");
    auto* native_area = area();
    auto* store = add(native_area->stores);
    auto* other_store = add(native_area->stores);
    auto* member = kernel::objects().make<Item>();
    other_store->inventory().armor.items.push_back({false, 0, 0, member->handle()});
    ASSERT_TRUE(kernel::runtime().execute_script("display_test.profile", "set_member", {smalls::Value::make_object(member->handle())}).ok());
    ViewAuthority authority{.world = 123, .service_generation = kernel::services().generation(), .sequence = 7};
    const WorkspaceAreaSource source{root, 1, 1};
    ASSERT_TRUE(register_view_roots(authority, std::span{&source, 1}, error)) << error;
    ViewSubscriptions peer{.grant = {read_list_views, {root}}};
    auto cleanup = scope_exit([&] { release_view_subscriptions(authority, std::span{&peer, 1}); });
    ViewInterestMessage input{ViewInterestOp::open, {ViewKind::lists, {123, 0, 0}}, 1, root};
    input.source_sequence = 7;
    input.lists = {{.owner = store->handle()}};
    ViewSnapshot output;
    ViewInterestMessage reply;
    const auto open = [&] {
        EXPECT_TRUE(open_view_subscriptions(authority, std::span{&peer, 1}, std::span{&input, 1},
            std::span{&output, 1}, std::span{&reply, 1}, 10));
    };
    open();
    EXPECT_EQ(reply.status, ViewInterestStatus::unavailable);
    EXPECT_TRUE(std::holds_alternative<std::monostate>(output));
    EXPECT_EQ(authority.roots[0].pins, 0u);
    // The profile may format its own cells, but it cannot return another owner's member.
    input.request = 2;
    input.lists[0].owner = other_store->handle();
    open();
    ASSERT_EQ(reply.op, ViewInterestOp::accepted);
    EXPECT_EQ(std::get<ListViewSnapshot>(output).pages[0].rows[0].cells[0], "Alternate");
    EXPECT_EQ(kernel::runtime().type_id("nwn1.propsets.ItemStats", false), smalls::invalid_type_id);
}

TEST_F(ProfileDisplays, ModuleAdmissionUsesSelectedInspectionPolicyWithoutDisplayHooks)
{
    start(R"(
import core.array as A;
from core.inspection import { Row, View };
fn project_object_inspections(objects: array!(object), surfaces: array!(int), languages: array!(int)): array!(View) {
    var result: array!(View) = {};
    for (var index = 0; index < A.len(objects); index += 1) {
        var rows: array!(Row) = {};
        A.push(rows, Row {group = "Alternate", label = "Language", value = f"{languages[index]}"});
        A.push(result, View {rows = rows});
    }
    return result;
}
)");
    auto* module = kernel::objects().make<Module>();
    const auto handle = module->handle();
    module->name.add(LanguageID::french, "Autre module");
    ViewAuthority authority;
    authority.world = 456;
    authority.service_generation = kernel::services().generation();
    ViewSubscriptions peer;
    auto cleanup = scope_exit([&] {
        release_view_subscriptions(authority, std::span{&peer, 1});
        EXPECT_TRUE(unregister_view_module(authority, error)) << error;
        kernel::objects().destroy(handle);
    });
    ASSERT_TRUE(register_view_module(authority, handle, error)) << error;
    peer.grant = {read_module_views, {}, handle};
    ASSERT_TRUE(validate_view_grant(authority, peer.grant, error)) << error;
    EXPECT_FALSE(kernel::runtime().profile_displays_available());
    EXPECT_TRUE(kernel::runtime().profile_inspections_available());
    EXPECT_EQ(kernel::runtime().type_id("nwn1.propsets.CreatureStats", false), smalls::invalid_type_id);
    ViewInterestMessage request;
    request.op = ViewInterestOp::open;
    request.key = {ViewKind::module, {authority.world, 0, 0}};
    request.request = 1;
    request.module = handle;
    request.inspections = {{handle, ObjectInspectionSurface::details, LanguageID::french}};
    ViewSnapshot snapshot;
    ViewInterestMessage reply;
    ASSERT_TRUE(open_view_subscriptions(authority, std::span{&peer, 1}, std::span{&request, 1}, std::span{&snapshot, 1}, std::span{&reply, 1}, 10));
    ASSERT_EQ(reply.op, ViewInterestOp::accepted);
    const auto& view = std::get<ModuleViewSnapshot>(snapshot);
    EXPECT_EQ(view.name, "Autre module");
    EXPECT_EQ(view.view.rows, (std::vector<ObjectInspectionRow>{{"Alternate", "Language", "1"}}));
    EXPECT_EQ(authority.module.pins, 1u);
}

TEST_F(ProfileDisplays, ScalarVariablesNeedNoProfilePresentationOrRules)
{
    start("");
    auto* root_area = area();
    auto* module = kernel::objects().make<Module>();
    ASSERT_NE(module, nullptr);
    const auto handle = module->handle();
    auto cleanup = scope_exit([&] { kernel::objects().destroy(handle); });
    module->locals.set_int("module", 7);
    auto* locals = kernel::objects().components().get_or_create_locals(root);
    locals->set_float("area", 1.5f);
    locals->set_string("area", "exact text");
    const std::array selections{ScalarVariableSelection{handle}, ScalarVariableSelection{root_area->handle()}};
    std::array<ScalarVariablePage, 2> pages;
    ASSERT_TRUE(capture_scalar_variables(kernel::objects(), selections, pages, error)) << error;
    EXPECT_FALSE(kernel::runtime().profile_displays_available());
    EXPECT_FALSE(kernel::runtime().profile_inspections_available());
    EXPECT_EQ(kernel::runtime().type_id("nwn1.propsets.CreatureStats", false), smalls::invalid_type_id);
    ASSERT_EQ(pages[0].rows.size(), 1u);
    EXPECT_EQ(pages[0].rows[0].value.integer, 7);
    ASSERT_EQ(pages[1].rows.size(), 2u);
    EXPECT_EQ(pages[1].rows[0].value.floating, 1.5f);
    EXPECT_EQ(pages[1].rows[1].value.string, "exact text");
    EXPECT_EQ(pages[1].rows[1].present_types, 6);
    ViewAuthority authority;
    authority.world = 456;
    authority.service_generation = kernel::services().generation();
    ViewSubscriptions peer;
    auto release = scope_exit([&] {
        release_view_subscriptions(authority, {&peer, 1});
        EXPECT_TRUE(unregister_view_module(authority, error)) << error;
    });
    ASSERT_TRUE(register_view_module(authority, handle, error));
    peer.grant = {read_variable_views, {}, handle};
    ViewInterestMessage request{ViewInterestOp::open, {ViewKind::variables, {456, 0, 0}}, 1};
    request.module = handle;
    request.variables = {{handle}};
    ViewSnapshot snapshot;
    ViewInterestMessage reply;
    ASSERT_TRUE(open_view_subscriptions(authority, {&peer, 1}, {&request, 1}, {&snapshot, 1}, {&reply, 1}, 10));
    ASSERT_EQ(reply.op, ViewInterestOp::accepted);
    EXPECT_EQ(std::get<VariableViewSnapshot>(snapshot).pages[0], pages[0]);
    EXPECT_EQ(authority.module.pins, 1u);
}

TEST(NwnObjectLists, EncounterAndSoundPagesPreserveNativeOrderDuplicatesAndEmptyTails)
{
    auto& objects = kernel::objects();
    auto& rt = kernel::runtime();
    auto* encounter = objects.load_file<Encounter>("test_data/user/development/boundelementallo.ute");
    auto* sound = objects.load_file<Sound>("test_data/user/development/blue_bell.uts");
    ASSERT_NE(encounter, nullptr);
    ASSERT_NE(sound, nullptr);
    auto cleanup = scope_exit([&] { objects.destroy(encounter->handle()); objects.destroy(sound->handle()); });
    nlohmann::json encounters, sounds;
    ASSERT_TRUE(serialize(encounter, encounters, SerializationProfile::blueprint));
    ASSERT_TRUE(serialize(sound, sounds, SerializationProfile::blueprint));
    const std::array initial{ObjectListSelection{encounter->handle(), ObjectListSurface::encounter_spawns},
        ObjectListSelection{sound->handle(), ObjectListSurface::sound_resources}};
    std::array<ObjectListPage, 2> loaded;
    std::string error;
    ASSERT_TRUE(rt.profile_object_lists(initial, loaded, error)) << error;
    const auto& native_spawns = encounters["nwn1.propsets.EncounterState"]["creatures"];
    const auto& native_sounds = sounds["nwn1.propsets.SoundState"]["sounds"];
    ASSERT_EQ(loaded[0].rows.size(), native_spawns.size());
    ASSERT_EQ(loaded[1].rows.size(), native_sounds.size());
    for (size_t i = 0; i < native_spawns.size(); ++i) {
        EXPECT_EQ(loaded[0].rows[i].cells[0], native_spawns[i]["resref"].get<std::string>());
        EXPECT_EQ(loaded[0].rows[i].cells[1], fmt::format("{}", native_spawns[i]["cr"].get<float>()));
        EXPECT_EQ(loaded[0].rows[i].cells[2], fmt::format("{}", native_spawns[i]["single_spawn"].get<int>()));
    }
    for (size_t i = 0; i < native_sounds.size(); ++i) {
        EXPECT_EQ(loaded[1].rows[i].cells[0], native_sounds[i].get<std::string>());
    }
    // Oversized source arrays are paged; referenced blueprints/audio are never opened.
    encounters["nwn1.propsets.EncounterState"]["creatures"] = std::vector<nlohmann::json>(131,
        {{"appearance", 23}, {"cr", 1.5}, {"resref", "zz_missing_spawn"}, {"single_spawn", 1}});
    sounds["nwn1.propsets.SoundState"]["sounds"] = std::vector<std::string>(129, "zz_no_audio");
    sounds["nwn1.propsets.SoundState"]["sounds"][128] = "";
    ASSERT_TRUE(deserialize(encounter, encounters, SerializationProfile::blueprint));
    ASSERT_TRUE(deserialize(sound, sounds, SerializationProfile::blueprint));
    const auto count = objects.object_count();
    const std::array input{ObjectListSelection{encounter->handle(), ObjectListSurface::encounter_spawns, LanguageID::english, 127, 2},
        ObjectListSelection{encounter->handle(), ObjectListSurface::encounter_spawns, LanguageID::english, 131, 1},
        ObjectListSelection{sound->handle(), ObjectListSurface::sound_resources, LanguageID::english, 127, 128}};
    std::array<ObjectListPage, 3> output;
    ASSERT_TRUE(rt.profile_object_lists(input, output, error)) << error;
    EXPECT_EQ(output[0].total, 131u);
    ASSERT_EQ(output[0].rows.size(), 2u);
    EXPECT_EQ(output[0].rows[0], output[0].rows[1]);
    EXPECT_EQ(output[0].rows[0].member, ObjectHandle{});
    EXPECT_EQ(output[0].rows[0].cells, (std::array<std::string, 4>{"zz_missing_spawn", "1.5", "1", ""}));
    EXPECT_TRUE(output[1].rows.empty());
    EXPECT_EQ(output[2].total, 129u);
    ASSERT_EQ(output[2].rows.size(), 2u);
    EXPECT_EQ(output[2].rows[0].cells[0], "zz_no_audio");
    EXPECT_TRUE(output[2].rows[1].cells[0].empty());
    EXPECT_EQ(objects.object_count(), count);
    const auto saved = output;
    for (size_t i = 0; i < input.size(); ++i) {
        auto invalid = input;
        invalid[i].first = output[i].total + 1;
        EXPECT_FALSE(rt.profile_object_lists(invalid, output, error));
        EXPECT_EQ(output, saved);
    }
    encounters["nwn1.propsets.EncounterState"]["creatures"] = nlohmann::json::array();
    sounds["nwn1.propsets.SoundState"]["sounds"] = nlohmann::json::array();
    ASSERT_TRUE(deserialize(encounter, encounters, SerializationProfile::blueprint));
    ASSERT_TRUE(deserialize(sound, sounds, SerializationProfile::blueprint));
    ASSERT_TRUE(rt.profile_object_lists(initial, loaded, error)) << error;
    EXPECT_EQ(loaded[0].total, 0u);
    EXPECT_EQ(loaded[1].total, 0u);
    EXPECT_TRUE(loaded[0].rows.empty());
    EXPECT_TRUE(loaded[1].rows.empty());
}

TEST_F(ProfileDisplays, ValueListsUseSelectedPolicyAndObserveOnlyTheirGrantedOwners)
{
    start(std::string{projections} + R"(
from core.object_list import { Row, Page };
import core.object_list as L;
fn project_object_lists(objects: array!(object), surfaces: array!(int), languages: array!(int),
    first: array!(int), counts: array!(int)): array!(Page) {
    var result: array!(Page) = {};
    for (var i = 0; i < A.len(objects); i += 1) {
        var row = Row {member = O.invalid, cell0 = "Alternate", cell1 = "", cell2 = "", cell3 = ""};
        if (surfaces[i] == L.encounter_spawns) { row.cell1 = "Custom CR"; row.cell2 = "Custom flag"; }
        if (bad == 1) { row.member = objects[i]; }
        if (bad == 2) { row.cell3 = "hidden"; }
        var rows: array!(Row) = {row};
        if (bad == 3) { rows = {}; }
        A.push(result, Page {total = 1, rows = rows});
    }
    return result;
}
)");
    auto* native_area = area();
    const auto encounter = add(native_area->encounters)->handle();
    const auto sound = add(native_area->sounds)->handle();
    auto& rt = kernel::runtime();
    const std::array selections{ObjectListSelection{encounter, ObjectListSurface::encounter_spawns},
        ObjectListSelection{sound, ObjectListSurface::sound_resources}};
    std::array<ObjectListPage, 2> pages;
    ASSERT_TRUE(rt.profile_object_lists(selections, pages, error)) << error;
    EXPECT_EQ(pages[0].rows[0].cells[1], "Custom CR");
    EXPECT_EQ(pages[1].rows[0].cells[0], "Alternate");
    EXPECT_EQ(rt.type_id("nwn1.propsets.EncounterState", false), smalls::invalid_type_id);
    EXPECT_EQ(rt.type_id("nwn1.propsets.SoundState", false), smalls::invalid_type_id);
    const auto saved = pages;
    for (int mode = 1; mode <= 3; ++mode) {
        bad(mode);
        EXPECT_FALSE(rt.profile_object_lists(selections, pages, error));
        EXPECT_EQ(pages, saved);
    }
    bad(0);
    ViewAuthority authority{.world = 123, .service_generation = kernel::services().generation(), .sequence = 7};
    const WorkspaceAreaSource source{root, 1, 1};
    ASSERT_TRUE(register_view_roots(authority, {&source, 1}, error)) << error;
    ViewSubscriptions peer{.grant = {read_list_views, {root}}};
    auto cleanup = scope_exit([&] { release_view_subscriptions(authority, {&peer, 1}); });
    ViewInterestMessage input{ViewInterestOp::open, {ViewKind::lists, {123, 0, 0}}, 1, root};
    input.source_sequence = 7;
    input.lists.assign(selections.begin(), selections.end());
    ViewSnapshot snapshot;
    ViewInterestMessage reply;
    ASSERT_TRUE(open_view_subscriptions(authority, {&peer, 1}, {&input, 1}, {&snapshot, 1}, {&reply, 1}, 10));
    ASSERT_EQ(reply.op, ViewInterestOp::accepted);
    EXPECT_EQ(peer.rows[0].observed, (std::vector{encounter, sound}));
    EXPECT_EQ(authority.roots[0].pins, 1u);
    auto* owner = kernel::objects().get<Sound>(sound);
    ASSERT_NE(owner, nullptr);
    auto changed = sound;
    ++changed.version;
    owner->set_handle(changed);
    auto restore = scope_exit([&] { owner->set_handle(sound); });
    std::array<ViewInterestMessage, view_interest_limit> replies;
    ASSERT_TRUE(reconcile_view_subscriptions(authority, peer, replies, 11));
    EXPECT_EQ(replies[0].op, ViewInterestOp::resync);
    EXPECT_EQ(authority.roots[0].pins, 0u);
    EXPECT_EQ(std::get<ListViewSnapshot>(snapshot).pages, (std::vector{saved[0], saved[1]}));
}

TEST(NwnObjectLists, ItemPropertyPagesMatchLegacyLabelsAndAvailabilityWithoutFullEditorData)
{
    auto& objects = kernel::objects();
    auto& rt = kernel::runtime();
    auto* item = objects.make<Item>();
    ASSERT_NE(item, nullptr);
    const auto handle = item->handle();
    auto cleanup = scope_exit([&] { objects.destroy(handle); });
    std::vector<ItemProperty> properties(131);
    for (auto& value : properties) {
        value = {.type = 16, .subtype = 3, .cost_table = 4, .cost_value = 2, .param_table = 255, .param_value = 255};
    }
    properties[129].type = 31;                    // Unknown policy row must remain visible.
    properties[130].tag.assign(1024 * 1024, 'x'); // Outside the selected page.
    properties[127].tag = "retained legacy tag";
    ASSERT_TRUE(objects.components().set_item_properties(handle, properties));
    auto argument = smalls::Value::make_object(handle);
    argument.type_id = rt.object_subtype_for_tag(ObjectType::item);
    const auto legacy = rt.execute_script("nwn1.item", "get_applied_item_property_rows", {argument});
    ASSERT_TRUE(legacy.ok()) << legacy.error_message;
    smalls::Runtime::ScopedRoots roots{rt, 1};
    roots.add(legacy.value);
    ASSERT_EQ(rt.array_size(legacy.value.data.hptr), properties.size());
    const std::array input{ObjectListSelection{handle, ObjectListSurface::item_properties, LanguageID::english, 127, 3},
        ObjectListSelection{handle, ObjectListSurface::item_properties, LanguageID::english, 131, 1}};
    std::array<ObjectListPage, 2> output;
    std::string error;
    const auto count = objects.object_count();
    ASSERT_TRUE(rt.profile_object_lists(input, output, error)) << error;
    EXPECT_EQ(objects.object_count(), count);
    EXPECT_EQ(output[0].total, 131u);
    ASSERT_EQ(output[0].rows.size(), 3u);
    EXPECT_EQ(output[0].rows[0], output[0].rows[1]);
    EXPECT_EQ(output[0].rows[2].cells[0], "Unknown item property (31)");
    EXPECT_TRUE(output[1].rows.empty());
    for (size_t i = 0; i < output[0].rows.size(); ++i) {
        smalls::Value row;
        ASSERT_TRUE(rt.array_get(legacy.value.data.hptr, 127 + static_cast<uint32_t>(i), row));
        const auto* definition = rt.get_struct_def(row.type_id);
        ASSERT_NE(definition, nullptr);
        const auto field = [&](const char* name) {
            return rt.read_struct_value_field(row, definition, definition->field_index(name));
        };
        const auto text = [&](const char* name) { return std::string{rt.get_string_view(field(name).data.hptr)}; };
        const bool subtype = field("has_subtype").data.bval;
        const bool param = field("has_param").data.bval;
        const bool cost = field("has_cost").data.bval;
        const std::array<std::string, 4> expected{text("label"), subtype ? text("subtype_label") : "-",
            param ? text("param_label") : "-", cost ? text("cost_label") : "-"};
        EXPECT_EQ(output[0].rows[i].cells, expected);
        EXPECT_EQ(output[0].rows[i].enabled_mask, 1 | (subtype ? 2 : 0) | (param ? 4 : 0) | (cost ? 8 : 0));
        EXPECT_EQ(output[0].rows[i].member, ObjectHandle{});
        EXPECT_EQ(field("index").data.ival, 127 + i);
        if (i == 0) { EXPECT_EQ(text("tag"), "retained legacy tag"); }
    }
    const auto saved = output;
    auto bad = input;
    bad[1].first = 132;
    EXPECT_FALSE(rt.profile_object_lists(bad, output, error));
    EXPECT_EQ(output, saved);
    ++bad[0].owner.version;
    EXPECT_FALSE(rt.profile_object_lists(bad, output, error));
    EXPECT_EQ(output, saved);
    ASSERT_TRUE(objects.components().set_item_properties(handle, {}));
    ObjectListSelection empty{handle, ObjectListSurface::item_properties};
    ObjectListPage page;
    ASSERT_TRUE(rt.profile_object_lists({&empty, 1}, {&page, 1}, error)) << error;
    EXPECT_EQ(page.total, 0u);
    EXPECT_TRUE(page.rows.empty());
}

TEST(NwnObjectLists, NativeItemPropertyValuesBoundRangesValidateHandlesAndOmitTags)
{
    auto& objects = kernel::objects();
    auto& rt = kernel::runtime();
    auto* item = objects.make<Item>();
    auto* sound = objects.make<Sound>();
    ASSERT_NE(item, nullptr);
    ASSERT_NE(sound, nullptr);
    const auto handle = item->handle();
    auto cleanup = scope_exit([&] { objects.destroy(handle); objects.destroy(sound->handle()); });
    const auto* script = rt.load_module_from_source("test.property_pages", R"(
import core.item as I;
import core.array as A;
fn count(item: Item): int { return I.item_property_count(item); }
fn values(item: Item, first: int, count: int): array!(I.ItemProperty) {
    return I.item_property_values(item, first, count);
}
)");
    ASSERT_NE(script, nullptr);
    std::vector<ItemProperty> properties(130, {.type = 52, .subtype = 7, .cost_table = 2, .cost_value = 8, .param_table = 3, .param_value = 9, .tag = "legacy"});
    properties[128].tag.assign(1024 * 1024, 'x');
    ASSERT_TRUE(objects.components().set_item_properties(handle, properties));
    const auto argument = [&](ObjectHandle owner) {
        auto value = smalls::Value::make_object(owner);
        value.type_id = rt.object_subtype_for_tag(ObjectType::item);
        return value;
    };
    auto result = rt.execute_script("test.property_pages", "count", {argument(handle)});
    ASSERT_TRUE(result.ok()) << result.error_message;
    EXPECT_EQ(result.value.data.ival, 130);
    result = rt.execute_script("test.property_pages", "values",
        {argument(handle), smalls::Value::make_int(128), smalls::Value::make_int(128)});
    ASSERT_TRUE(result.ok()) << result.error_message;
    ASSERT_EQ(rt.array_size(result.value.data.hptr), 2u);
    smalls::Value row;
    ASSERT_TRUE(rt.array_get(result.value.data.hptr, 0, row));
    const auto* definition = rt.get_struct_def(row.type_id);
    ASSERT_NE(definition, nullptr);
    const auto field = [&](const char* name) {
        return rt.read_struct_value_field(row, definition, definition->field_index(name));
    };
    EXPECT_EQ(field("prop_type").data.ival, 52);
    EXPECT_EQ(field("subtype").data.ival, 7);
    EXPECT_EQ(field("cost_table").data.ival, 2);
    EXPECT_EQ(field("cost_value").data.ival, 8);
    EXPECT_EQ(field("param_table").data.ival, 3);
    EXPECT_EQ(field("param_value").data.ival, 9);
    EXPECT_TRUE(rt.get_string_view(field("tag").data.hptr).empty());
    result = rt.execute_script("test.property_pages", "values",
        {argument(handle), smalls::Value::make_int(0), smalls::Value::make_int(128)});
    ASSERT_TRUE(result.ok()) << result.error_message;
    EXPECT_EQ(rt.array_size(result.value.data.hptr), 128u);
    for (const auto range : {std::array{130, 1}, std::array{131, 1}, std::array{-1, 1},
             std::array{0, 0}, std::array{0, -1}, std::array{0, 129}}) {
        result = rt.execute_script("test.property_pages", "values",
            {argument(handle), smalls::Value::make_int(range[0]), smalls::Value::make_int(range[1])});
        ASSERT_TRUE(result.ok()) << result.error_message;
        EXPECT_EQ(rt.array_size(result.value.data.hptr), 0u);
    }
    auto stale = handle;
    ++stale.version;
    auto forged = sound->handle();
    forged.type = ObjectType::item;
    for (auto invalid : {ObjectHandle{}, stale, forged}) {
        result = rt.execute_script("test.property_pages", "count", {argument(invalid)});
        ASSERT_TRUE(result.ok()) << result.error_message;
        EXPECT_EQ(result.value.data.ival, -1);
        result = rt.execute_script("test.property_pages", "values",
            {argument(invalid), smalls::Value::make_int(0), smalls::Value::make_int(1)});
        ASSERT_TRUE(result.ok()) << result.error_message;
        EXPECT_EQ(rt.array_size(result.value.data.hptr), 0u);
    }
}

TEST_F(ProfileDisplays, ItemPropertyCellsAndMasksBelongToSelectedProfile)
{
    start(std::string{projections} + R"(
from core.object_list import { Row, Page };
fn project_object_lists(objects: array!(object), surfaces: array!(int), languages: array!(int),
    first: array!(int), counts: array!(int)): array!(Page) {
    var result: array!(Page) = {};
    for (var i = 0; i < A.len(objects); i += 1) {
        var mask = 5;
        if (bad == 1) { mask = -1; }
        if (bad == 2) { mask = 17; }
        if (bad == 3) { mask = 2; }
        var row = Row {member = O.invalid, cell0 = "Alternate", cell1 = "-", cell2 = "-", cell3 = "-", enabled_mask = mask};
        if (bad == 4) { row.member = objects[i]; }
        A.push(result, Page {total = 1, rows = {row}});
    }
    return result;
}
)");
    auto* native_area = area();
    const auto item = add(native_area->items)->handle();
    auto& rt = kernel::runtime();
    const ObjectListSelection selection{item, ObjectListSurface::item_properties};
    ObjectListPage page;
    ASSERT_TRUE(rt.profile_object_lists({&selection, 1}, {&page, 1}, error)) << error;
    ASSERT_EQ(page.rows.size(), 1u);
    EXPECT_EQ(page.rows[0].cells[0], "Alternate");
    EXPECT_EQ(page.rows[0].enabled_mask, 5);
    EXPECT_EQ(rt.type_id("nwn1.propsets.ItemStats", false), smalls::invalid_type_id);
    const auto saved = page;
    for (int mode = 1; mode <= 4; ++mode) {
        bad(mode);
        EXPECT_FALSE(rt.profile_object_lists({&selection, 1}, {&page, 1}, error));
        EXPECT_EQ(page, saved);
    }
}

TEST_F(ProfileDisplays, ClassStateAndLocalRulesAreSeparateSelectedProfileBatches)
{
    constexpr auto hooks = R"(
import core.array as A;
import core.creature_classes as C;
from core.creature_classes import { Level, State, Rule };
var bad = 0;
fn set_bad(value: int) { bad = value; }
fn project_creature_classes(objects: array!(object)): array!(C.State) {
    var result: array!(C.State) = {};
    if (bad == 9) { return result; }
    for (var obj in objects) {
        var rows: array!(C.Level) = {Level {slot = 11, class_id = 701, level = 90}};
        if (bad == 1) { A.push(rows, rows[0]); }
        if (bad == 2) { rows[0] = Level {slot = 11, class_id = -1, level = 90}; }
        if (bad == 3) { rows[0] = Level {slot = 11, class_id = 701, level = 0}; }
        if (bad == 4) {
            for (var i = 0; i < 128; i += 1) { A.push(rows, Level {slot = 12 + i, class_id = i, level = 90}); }
        }
        A.push(result, State {rows = rows});
    }
    return result;
}
fn class_rules(ids: array!(int)): array!(C.Rule) {
    var result: array!(C.Rule) = {};
    if (bad == 9) { return result; }
    for (var id in ids) {
        var row = Rule {label = f"Alternate class {id}", minimum_level = 80, maximum_level = 100};
        if (bad == 6) { row.minimum_level = 0; }
        if (bad == 7) { row.maximum_level = 79; }
        if (bad == 8) { row.label = ""; }
        A.push(result, row);
    }
    return result;
}
)";
    ASSERT_NO_THROW(start(hooks));
    auto& rt = kernel::runtime();
    auto* a = area();
    const auto first = add(a->creatures)->handle();
    const auto second = add(a->creatures)->handle();
    const std::array input{first, second};
    std::array<CreatureClassState, 2> states;
    EXPECT_TRUE(rt.profile_classes_available());
    ASSERT_TRUE(rt.profile_creature_classes(input, states, error)) << error;
    EXPECT_EQ(states[0].owner, first);
    EXPECT_EQ(states[1].owner, second);
    EXPECT_EQ(states[0].rows, (std::vector{CreatureClassLevel{11, 701, 90}}));
    EXPECT_EQ(rt.type_id("nwn1.propsets.CreatureLevels", false), smalls::invalid_type_id);
    const auto saved = states;
    for (const auto mode : {1, 2, 3, 4, 9}) {
        bad(mode);
        EXPECT_FALSE(rt.profile_creature_classes(input, states, error)) << mode;
        EXPECT_EQ(states, saved);
        EXPECT_NE(error.find("[profile/classes]"), error.npos);
    }
    bad(0);
    auto stale = first;
    ++stale.version;
    for (const auto owner : {stale, ObjectHandle{first.id, ObjectType::item, first.version}}) {
        const std::array invalid{first, owner};
        EXPECT_FALSE(rt.profile_creature_classes(invalid, states, error));
        EXPECT_EQ(states, saved);
    }
    const std::array duplicate{first, first};
    EXPECT_FALSE(rt.profile_creature_classes(duplicate, states, error));
    EXPECT_EQ(states, saved);
    EXPECT_FALSE(rt.profile_creature_classes(input, std::span{states}.first(1), error));
    EXPECT_TRUE(rt.profile_creature_classes({}, {}, error));
    const std::array<int32_t, 2> ids{701, 701};
    std::array<CreatureClassRule, 2> rules;
    ASSERT_TRUE(rt.profile_class_rules(ids, rules, error)) << error;
    EXPECT_EQ(rules[0], (CreatureClassRule{"Alternate class 701", 80, 100}));
    EXPECT_EQ(rules[1], rules[0]);
    const auto saved_rules = rules;
    for (const auto mode : {6, 7, 8, 9}) {
        bad(mode);
        EXPECT_FALSE(rt.profile_class_rules(ids, rules, error));
        EXPECT_EQ(rules, saved_rules);
    }
    bad(0);
    // Rule lookup survives destruction of every native source object.
    a->clear();
    ASSERT_TRUE(rt.profile_class_rules(ids, rules, error)) << error;
    EXPECT_EQ(rules, saved_rules);
    EXPECT_EQ(states, saved);
}

TEST_F(ProfileDisplays, ClassHooksAreOptionalButDeclaredSignaturesMustMatch)
{
    ASSERT_NO_THROW(start());
    auto* a = area();
    const auto owner = add(a->creatures)->handle();
    EXPECT_FALSE(kernel::runtime().profile_classes_available());
    CreatureClassState state{owner, {{1, 7, 9}}};
    const auto saved = state;
    EXPECT_FALSE(kernel::runtime().profile_creature_classes({&owner, 1}, {&state, 1}, error));
    EXPECT_EQ(state, saved);
    const int32_t id = 7;
    CreatureClassRule rule{"retained", 1, 60};
    EXPECT_FALSE(kernel::runtime().profile_class_rules({&id, 1}, {&rule, 1}, error));
    EXPECT_EQ(rule.label, "retained");
    a->clear();
    kernel::objects().destroy(root);
    root = ObjectHandle{};
    kernel::services().shutdown();
    EXPECT_THROW(start("fn project_creature_classes(objects: array!(object)): int { return 0; }"), std::runtime_error);
    kernel::services().shutdown();
    EXPECT_THROW(start("fn class_rules(ids: array!(int)): int { return 0; }"), std::runtime_error);
}

TEST(NwnClasses, NumericCapturePreservesSparseSlotsWithoutRuleLookupsAndMatchesLegacyPresentation)
{
    auto& objects = kernel::objects();
    auto& rt = kernel::runtime();
    auto* creature = objects.load_file<Creature>("test_data/user/development/test_creature.utc");
    ASSERT_NE(creature, nullptr);
    const auto owner = creature->handle();
    auto cleanup = scope_exit([&] { objects.destroy(owner); });
    nlohmann::json data;
    ASSERT_TRUE(serialize(creature, data, SerializationProfile::blueprint));
    auto& levels = data["nwn1.propsets.CreatureLevels"];
    levels["classes"] = {4, -1, -1, 10, -1, -1, -1, 999999};
    levels["class_levels"] = {7, 0, 0, 20, 0, 0, 0, 1};
    ASSERT_TRUE(deserialize(creature, data, SerializationProfile::blueprint));
    CreatureClassState state;
    std::string error;
    ASSERT_TRUE(rt.profile_creature_classes({&owner, 1}, {&state, 1}, error)) << error;
    EXPECT_EQ(state.rows, (std::vector{CreatureClassLevel{0, 4, 7}, CreatureClassLevel{3, 10, 20}, CreatureClassLevel{7, 999999, 1}}));
    const std::array<int32_t, 3> ids{4, 10, 999999};
    std::array<CreatureClassRule, 3> rules;
    ASSERT_TRUE(rt.profile_class_rules(ids, rules, error)) << error;
    EXPECT_EQ(rules[2].label, "Class 999999");
    auto argument = smalls::Value::make_object(owner);
    argument.type_id = rt.object_subtype_for_tag(ObjectType::creature);
    const auto legacy = rt.execute_script("nwn1.creature", "get_property_editor_rows", {argument});
    ASSERT_TRUE(legacy.ok()) << legacy.error_message;
    smalls::Runtime::ScopedRoots roots{rt, 1};
    roots.add(legacy.value);
    size_t class_row = 0;
    for (size_t i = 0; i < rt.array_size(legacy.value.data.hptr); ++i) {
        smalls::Value row;
        ASSERT_TRUE(rt.array_get(legacy.value.data.hptr, static_cast<uint32_t>(i), row));
        const auto field = [&](const char* name) { return rt.read_struct_field(row.data.hptr, row.type_id, name); };
        if (field("surface").data.ival != 1) { continue; }
        ASSERT_LT(class_row, state.rows.size());
        EXPECT_EQ(field("class_slot").data.ival, state.rows[class_row].slot);
        EXPECT_EQ(field("class_level").data.ival, state.rows[class_row].level);
        EXPECT_EQ(field("class_level_min").data.ival, rules[class_row].minimum_level);
        EXPECT_EQ(field("class_level_max").data.ival, rules[class_row].maximum_level);
        EXPECT_EQ(rt.get_string_view(field("label").data.hptr), rules[class_row].label);
        ++class_row;
    }
    EXPECT_EQ(class_row, 3u);
    levels["classes"] = std::vector<int>(8, -1);
    levels["class_levels"] = std::vector<int>(8, 0);
    ASSERT_TRUE(deserialize(creature, data, SerializationProfile::blueprint));
    ASSERT_TRUE(rt.profile_creature_classes({&owner, 1}, {&state, 1}, error)) << error;
    EXPECT_TRUE(state.rows.empty());
}

namespace {
TEST_F(ProfileDisplays, NamedInformationUsesProfileRowsAndOwnsResultsAfterShutdown)
{
    ASSERT_NO_THROW(start(R"(
import core.array as A;
import core.inspection as I;
from core.inspection import { Row, View };
var bad = 0;
fn set_bad(value: int) { bad = value; }
fn project_information(objects: array!(object), names: array!(string), clients: array!(int), languages: array!(int)): array!(I.View) {
    var result: array!(I.View) = {};
    if (bad == 1) { return result; }
    for (var i = 0; i < A.len(objects); i += 1) {
        var rows: array!(Row) = {Row {group = "Energy", label = names[i], value = f"{languages[i]}"}};
        if (clients[i] == 2) { A.push(rows, Row {group = "Authored", label = "Capacity", value = "ninety"}); }
        if (bad == 2 && i == 1) { rows[0] = Row {group = "Energy", label = "", value = "invalid"}; }
        if (bad == 3) { for (var n = 0; n < 128; n += 1) { A.push(rows, rows[0]); } }
        A.push(result, View {rows = rows});
    }
    return result;
}
)"));
    auto& rt = kernel::runtime();
    const auto owner = area()->handle();
    std::array input{NamedInspectionSelection{owner, "energy", 1}, NamedInspectionSelection{owner, "energy", 2, LanguageID::french}};
    std::array<NamedInspection, 2> output;
    ASSERT_TRUE(rt.profile_information(input, output, error)) << error;
    ASSERT_EQ(output[0].rows.size(), 1);
    ASSERT_EQ(output[1].rows.size(), 2);
    EXPECT_EQ(output[1].rows[1].value, "ninety");
    EXPECT_EQ(output[1].rows[0].value, std::to_string(static_cast<int>(LanguageID::french)));
    EXPECT_EQ(rt.type_id("nwn1.propsets.CreatureLevels", false), smalls::invalid_type_id);
    const auto saved = output;
    for (int mode = 1; mode <= 3; ++mode) {
        bad(mode);
        EXPECT_FALSE(rt.profile_information(input, output, error)) << mode;
        EXPECT_EQ(output, saved);
        EXPECT_NE(error.find("[profile/information]"), error.npos);
    }
    bad(0);
    const auto good = input[1];
    for (int mode = 0; mode < 7; ++mode) {
        input[1] = good;
        if (mode == 0) { ++input[1].object.version; }
        if (mode == 1) { input[1].view.clear(); }
        if (mode == 2) { input[1].client = 3; }
        if (mode == 3) { input[1] = input[0]; }
        if (mode == 4) { input[1].view.assign(257, 'x'); }
        if (mode == 5) { input[1].view = std::string{"bad\0name", 8}; }
        if (mode == 6) { input[1].view = std::string(1, char(0xff)); }
        EXPECT_FALSE(rt.profile_information(input, output, error)) << mode;
        EXPECT_EQ(output, saved);
    }
    input[1] = good;
    EXPECT_FALSE(rt.profile_information(input, std::span{output}.first(1), error));
    EXPECT_TRUE(rt.profile_information({}, {}, error));
    auto malformed = saved;
    malformed[1].rows[0].value = std::string(1, char(0xff));
    EXPECT_FALSE(validate_named_inspections(malformed, error));
    EXPECT_NE(error.find("view 'energy'"), error.npos);
    EXPECT_NE(error.find("row 0"), error.npos);
    malformed = saved;
    malformed[1].rows.reserve(object_inspection_bytes_limit / sizeof(ObjectInspectionRow));
    EXPECT_FALSE(validate_named_inspections(malformed, error));
    kernel::objects().destroy(root);
    root = ObjectHandle{};
    kernel::services().shutdown();
    EXPECT_EQ(output, saved);
    EXPECT_TRUE(validate_named_inspections(output, error)) << error;
}

TEST_F(ProfileDisplays, NamedInformationHookIsOptionalAndSignatureChecked)
{
    ASSERT_NO_THROW(start());
    EXPECT_FALSE(kernel::runtime().profile_information_available());
    ViewAuthority authority;
    authority.world = 456;
    authority.service_generation = kernel::services().generation();
    const smalls::PropsetViewDefinition declared{"energy", {{"missing.State", "charge"}}, 3};
    EXPECT_FALSE(register_view_information(authority, 1, {&declared, 1}, error));
    EXPECT_NE(error.find("project_information"), error.npos);
    EXPECT_EQ(authority.propset_bindings.manifest().generation, 0);
    const NamedInspectionSelection input{area()->handle(), "unavailable", 1};
    NamedInspection output{input, {{"retained", "label", "value"}}};
    const auto saved = output;
    EXPECT_FALSE(kernel::runtime().profile_information({&input, 1}, {&output, 1}, error));
    EXPECT_EQ(output, saved);
    kernel::objects().destroy(root);
    root = ObjectHandle{};
    kernel::services().shutdown();
    EXPECT_THROW(start("fn project_information(objects: array!(object)): int { return 0; }"), std::runtime_error);
}

TEST(NamedInformationNwn, ProgressionAndHealthUseServerRulesAndPreserveAuthoredState)
{
    auto& rt = kernel::runtime();
    auto* creature = kernel::objects().load_file<Creature>("test_data/user/development/test_creature.utc");
    ASSERT_NE(creature, nullptr);
    const auto owner = creature->handle();
    auto cleanup = scope_exit([&] { kernel::objects().destroy(owner); });
    nlohmann::json authored;
    ASSERT_TRUE(serialize(creature, authored, SerializationProfile::blueprint));
    auto& levels = authored["nwn1.propsets.CreatureLevels"];
    levels["classes"] = {4, -1, -1, 10, -1, -1, -1, 999999};
    levels["class_levels"] = {7, 0, 0, 20, 0, 0, 0, 1};
    authored["nwn1.propsets.CreatureHealth"]["hp_max"] = -123;
    ASSERT_TRUE(deserialize(creature, authored, SerializationProfile::blueprint));
    nlohmann::json before;
    ASSERT_TRUE(serialize(creature, before, SerializationProfile::blueprint));
    const std::array selections{NamedInspectionSelection{owner, "creature_progression", 1},
        NamedInspectionSelection{owner, "creature_progression", 2},
        NamedInspectionSelection{owner, "creature_health", 1}, NamedInspectionSelection{owner, "creature_health", 2}};
    std::array<NamedInspection, 4> output;
    std::string error;
    ASSERT_TRUE(rt.profile_information(selections, output, error)) << error;
    ASSERT_EQ(output[0].rows.size(), 3);
    EXPECT_EQ(output[0].rows, output[1].rows);
    const std::array<int32_t, 3> ids{4, 10, 999999};
    std::array<CreatureClassRule, 3> rules;
    ASSERT_TRUE(rt.profile_class_rules(ids, rules, error)) << error;
    for (size_t i = 0; i < rules.size(); ++i) {
        EXPECT_EQ(output[0].rows[i].label, rules[i].label);
    }
    EXPECT_EQ(output[0].rows[0].value, "7");
    EXPECT_EQ(output[0].rows[1].value, "20");
    EXPECT_EQ(output[0].rows[2].label, "Class 999999");
    EXPECT_EQ(output[2].rows.size(), 2);
    EXPECT_EQ(output[3].rows.size(), 4);
    const auto hp = rt.execute_script("nwn1.hitpoints", "get_current_hitpoints", {smalls::Value::make_object(owner)});
    const auto max = rt.execute_script("nwn1.hitpoints", "get_max_hitpoints", {smalls::Value::make_object(owner)});
    ASSERT_TRUE(hp.ok()) << hp.error_message;
    ASSERT_TRUE(max.ok()) << max.error_message;
    EXPECT_EQ(output[2].rows[0].value, std::to_string(hp.value.data.ival) + " / " + std::to_string(max.value.data.ival));
    EXPECT_NE(max.value.data.ival, -123);
    nlohmann::json after;
    ASSERT_TRUE(serialize(creature, after, SerializationProfile::blueprint));
    EXPECT_EQ(before, after);
    auto invalid = selections[0];
    invalid.view = "unknown";
    const auto saved = output[0];
    EXPECT_FALSE(rt.profile_information({&invalid, 1}, {&output[0], 1}, error));
    EXPECT_EQ(output[0], saved);
    EXPECT_NE(error.find("unknown"), error.npos);
    levels["class_levels"][0] = 61;
    ASSERT_TRUE(deserialize(creature, authored, SerializationProfile::blueprint));
    EXPECT_FALSE(rt.profile_information({&selections[0], 1}, {&output[0], 1}, error));
    EXPECT_EQ(output[0], saved);
    EXPECT_NE(error.find("slot 0"), error.npos);
    EXPECT_NE(error.find("level 61"), error.npos);
}

TEST(NamedInformationNwn, InventoryItemsUseProfileNamesInRequestedOrder)
{
    auto& objects = kernel::objects();
    auto* first = objects.make<Item>();
    auto* second = objects.make<Item>();
    ASSERT_NE(first, nullptr);
    ASSERT_NE(second, nullptr);
    const auto first_handle = first->handle();
    const auto second_handle = second->handle();
    auto cleanup = scope_exit([&] {
        objects.destroy(first_handle);
        objects.destroy(second_handle);
    });
    // Only an identified item exposes its authored translation to a game client.
    auto& rt = kernel::runtime();
    const auto type = rt.type_id("nwn1.propsets.ItemStats", false);
    const auto* definition = rt.get_struct_def(type);
    ASSERT_NE(definition, nullptr);
    ASSERT_TRUE(rt.write_struct_value_field(rt.get_or_create_propset_ref(type, first_handle), definition,
        definition->field_index("identified"), smalls::Value::make_int(1)));
    first->resref = Resref{"first_item"};
    first->name.add(LanguageID::english, "First item");
    first->name.add(LanguageID::french, "Premier objet");
    second->resref = Resref{"second_item"};
    second->name.add(LanguageID::english, "Second item");
    nlohmann::json first_before, second_before;
    ASSERT_TRUE(serialize(first, first_before, SerializationProfile::blueprint));
    ASSERT_TRUE(serialize(second, second_before, SerializationProfile::blueprint));
    const std::array selections{
        NamedInspectionSelection{first_handle, "inventory_item", 1, LanguageID::french},
        NamedInspectionSelection{second_handle, "inventory_item", 2, LanguageID::english},
        NamedInspectionSelection{first_handle, "inventory_item", 2, LanguageID::english}};
    std::array<NamedInspection, 3> output;
    std::string error;
    ASSERT_TRUE(kernel::runtime().profile_information(selections, output, error)) << error;
    ASSERT_TRUE(validate_named_inspections(output, error)) << error;
    ASSERT_EQ(output[0].rows.size(), 3);
    ASSERT_EQ(output[1].rows.size(), 3);
    ASSERT_EQ(output[2].rows.size(), 3);
    EXPECT_EQ(output[0].rows[0].value, "Premier objet");
    EXPECT_EQ(output[0].rows[1].value, "first_item");
    EXPECT_EQ(output[1].rows[0].value, "Second item");
    EXPECT_EQ(output[1].rows[1].value, "second_item");
    EXPECT_EQ(output[2].rows[0].value, "First item");
    EXPECT_EQ(output[0].rows[2].label, "Stack");
    EXPECT_EQ(output[0].rows[2].value, output[2].rows[2].value);
    nlohmann::json first_after, second_after;
    ASSERT_TRUE(serialize(first, first_after, SerializationProfile::blueprint));
    ASSERT_TRUE(serialize(second, second_after, SerializationProfile::blueprint));
    EXPECT_EQ(first_after, first_before);
    EXPECT_EQ(second_after, second_before);
    const auto saved = output;
    auto invalid = selections[1];
    ++invalid.object.version;
    EXPECT_FALSE(kernel::runtime().profile_information({&invalid, 1}, {&output[0], 1}, error));
    EXPECT_EQ(output, saved);
}

TEST(NamedInformationNwn, NamedDetailsMatchExistingRowsAndRejectGameAudienceWithoutMutation)
{
    auto& objects = kernel::objects();
    auto* item = objects.load_file<Item>("test_data/user/development/cloth028.uti");
    auto* creature = objects.load<Creature>("drorry");
    ASSERT_NE(item, nullptr);
    ASSERT_NE(creature, nullptr);
    const auto item_handle = item->handle(), creature_handle = creature->handle();
    auto cleanup = scope_exit([&] { objects.destroy(item_handle); objects.destroy(creature_handle); });
    item->name.add(LanguageID::french, "Armure locale");
    nlohmann::json before_item, before_creature;
    ASSERT_TRUE(serialize(item, before_item, SerializationProfile::blueprint));
    ASSERT_TRUE(serialize(creature, before_creature, SerializationProfile::blueprint));
    const std::array selections{
        NamedInspectionSelection{item_handle, "object_details", 2, LanguageID::french},
        NamedInspectionSelection{creature_handle, "object_details", 2, LanguageID::english},
        NamedInspectionSelection{item_handle, "object_details", 2, LanguageID::english}};
    std::array<ObjectInspectionSelection, 3> native_selections;
    for (size_t i = 0; i < selections.size(); ++i) {
        native_selections[i] = {selections[i].object, ObjectInspectionSurface::details, selections[i].language};
    }
    std::array<ObjectInspection, 3> native;
    std::array<NamedInspection, 3> received;
    std::string error;
    auto& runtime = kernel::runtime();
    ASSERT_TRUE(runtime.profile_object_inspections(native_selections, native, error)) << error;
    ASSERT_TRUE(runtime.profile_information(selections, received, error)) << error;
    for (size_t i = 0; i < received.size(); ++i) {
        EXPECT_EQ(received[i].selection, selections[i]);
        EXPECT_EQ(received[i].rows, native[i].rows);
        EXPECT_FALSE(received[i].rows.empty());
    }
    const auto base_item = std::ranges::find(received[2].rows, "Base Item Type", &ObjectInspectionRow::label);
    ASSERT_NE(base_item, received[2].rows.end());
    EXPECT_EQ(base_item->value, "Armor");
    nlohmann::json after_item, after_creature;
    ASSERT_TRUE(serialize(item, after_item, SerializationProfile::blueprint));
    ASSERT_TRUE(serialize(creature, after_creature, SerializationProfile::blueprint));
    EXPECT_EQ(after_item, before_item);
    EXPECT_EQ(after_creature, before_creature);
    const auto saved = received;
    auto denied = selections;
    denied[1].client = 1;
    EXPECT_FALSE(runtime.profile_information(denied, received, error));
    EXPECT_EQ(received, saved);
    EXPECT_NE(error.find("Unsupported information"), error.npos);
}

TEST(NamedInformationNwn, NamedSheetMatchesProfileRowsInMixedBatchesAndRejectsInvalidOwners)
{
    auto& objects = kernel::objects();
    auto* creature = objects.load<Creature>("drorry");
    auto* item = objects.load_file<Item>("test_data/user/development/cloth028.uti");
    ASSERT_TRUE(creature && item);
    const auto owner = creature->handle(), item_handle = item->handle();
    auto cleanup = scope_exit([&] { objects.destroy(owner); objects.destroy(item_handle); });
    nlohmann::json before, after;
    ASSERT_TRUE(serialize(creature, before, SerializationProfile::blueprint));
    const std::array selected{
        NamedInspectionSelection{owner, "creature_sheet", 2, LanguageID::french},
        NamedInspectionSelection{item_handle, "object_details", 2, LanguageID::english},
        NamedInspectionSelection{owner, "creature_sheet", 2, LanguageID::english}};
    const std::array native_selections{
        ObjectInspectionSelection{owner, ObjectInspectionSurface::creature_sheet, LanguageID::french},
        ObjectInspectionSelection{item_handle, ObjectInspectionSurface::details, LanguageID::english},
        ObjectInspectionSelection{owner, ObjectInspectionSurface::creature_sheet, LanguageID::english}};
    std::array<ObjectInspection, 3> native;
    std::array<NamedInspection, 3> received;
    std::string error;
    auto& runtime = kernel::runtime();
    ASSERT_TRUE(runtime.profile_object_inspections(native_selections, native, error)) << error;
    ASSERT_TRUE(runtime.profile_information(selected, received, error)) << error;
    for (size_t i = 0; i < selected.size(); ++i) {
        EXPECT_EQ(received[i].selection, selected[i]);
        EXPECT_EQ(received[i].rows, native[i].rows);
        EXPECT_FALSE(received[i].rows.empty());
    }
    const auto saved = received;
    for (int failure = 0; failure < 3; ++failure) {
        auto invalid = selected;
        if (failure == 0) { invalid[2].object = item_handle; }
        if (failure == 1) { invalid[2].client = 1; }
        if (failure == 2) { ++invalid[2].object.version; }
        EXPECT_FALSE(runtime.profile_information(invalid, received, error));
        EXPECT_EQ(received, saved);
    }
    ASSERT_TRUE(serialize(creature, after, SerializationProfile::blueprint));
    EXPECT_EQ(before, after);
}

}

namespace {
TEST_F(ProfileDisplays, NamedDeliveryAdmitsExplicitAudiencesAndInvalidatesIndependentPeers)
{
    ASSERT_NO_THROW(start(R"(
import core.array as A;
import core.inspection as I;
import core.replication as R;
from core.inspection import { Row, View };
[[propset]] type Energy { charge: int; };
var calls = 0;
fn captures(): int { return calls; }
fn replication_views(): array!(R.View) {
    var declaration: R.View;
    declaration.name = "energy";
    declaration.fields = {R.field("display_test.profile.Energy", "charge", R.shared)};
    declaration.presentation_clients = R.shared;
    return {declaration};
}
fn project_information(objects: array!(object), names: array!(string), clients: array!(int), languages: array!(int)): array!(I.View) {
    calls += 1;
    var result: array!(I.View) = {};
    for (var i = 0; i < A.len(objects); i += 1) {
        A.push(result, View {rows = {Row {group = "Energy", label = names[i], value = f"audience {clients[i]}"}}});
    }
    return result;
}
)"));
    auto& rt = kernel::runtime();
    const auto owner = area()->handle();
    ViewAuthority authority;
    authority.world = 456;
    authority.service_generation = kernel::services().generation();
    authority.sequence = 7;
    const WorkspaceAreaSource source{owner, 1, 1};
    ASSERT_TRUE(register_view_roots(authority, {&source, 1}, error)) << error;
    std::vector<smalls::PropsetViewDefinition> declarations;
    ASSERT_TRUE(rt.profile_replication_views(declarations, error)) << error;
    ASSERT_EQ(declarations.size(), 1);
    EXPECT_EQ(declarations[0].presentation_clients, 3);
    ASSERT_TRUE(register_view_information(authority, 1, declarations, error)) << error;
    std::array<ViewSubscriptions, 2> peers;
    auto cleanup = scope_exit([&] { release_view_subscriptions(authority, peers); });
    std::array<ViewSnapshot, 2> snapshots;
    std::array<ViewInterestMessage, 2> requests, replies;
    for (size_t i = 0; i < 2; ++i) {
        auto& grant = peers[i].grant;
        grant.capabilities = read_propset_views | read_information_views;
        grant.areas = {owner};
        grant.propset_generation = 1;
        grant.presentation_clients = uint8_t(i + 1);
        ASSERT_TRUE(validate_view_grant(authority, grant, error)) << error;
        requests[i] = {ViewInterestOp::open, {ViewKind::propset_manifest, {456, 0, 0}}, 1};
    }
    ASSERT_TRUE(open_view_subscriptions(authority, peers, requests, snapshots, replies, 10));
    const auto manifests = replies;
    std::array<ViewTransferKey, 2> keys{replies[0].key, replies[1].key};
    ASSERT_TRUE(receive_view_subscriptions(authority, peers, keys, 10));
    for (size_t i = 0; i < 2; ++i) {
        requests[i] = replies[i];
        requests[i].op = ViewInterestOp::applied;
    }
    ASSERT_TRUE(control_view_subscriptions(authority, peers, requests, replies, 10));
    for (size_t i = 0; i < 2; ++i) {
        ASSERT_EQ(replies[i].op, ViewInterestOp::applied);
        requests[i] = {ViewInterestOp::open, {ViewKind::inspections, {456, 0, 0}}, 2, owner};
        requests[i].propset_generation = 1;
        requests[i].manifest_subscription = manifests[i].key.context.subscription;
        requests[i].source_sequence = 7;
        requests[i].information = {{owner, "energy", uint8_t(i + 1)}};
    }
    auto valid = requests[0];
    const auto grant = peers[0].grant;
    for (int mode = 0; mode < 9; ++mode) {
        auto bad = valid;
        bad.request = 2 + mode;
        switch (mode) {
        case 0:
            peers[0].grant.presentation_clients = 0;
            break;
        case 1:
            peers[0].grant.capabilities &= ~read_information_views;
            break;
        case 2:
            bad.information[0].view = "missing";
            break;
        case 3:
            bad.information[0].client = 2;
            break;
        case 4:
            ++bad.propset_generation;
            break;
        case 5:
            ++bad.manifest_subscription;
            break;
        case 6:
            --bad.source_sequence;
            break;
        case 7:
            ++bad.information[0].object.version;
            break;
        case 8:
            peers[0].grant.areas.clear();
            break;
        }
        ASSERT_TRUE(open_view_subscriptions(authority, {&peers[0], 1}, {&bad, 1}, {&snapshots[0], 1}, {&replies[0], 1}, 10));
        EXPECT_EQ(replies[0].op, ViewInterestOp::rejected) << mode;
        EXPECT_EQ(peers[0].rows.size(), 1);
        EXPECT_EQ(authority.roots[0].pins, 0);
        EXPECT_TRUE(std::holds_alternative<PropsetManifestView>(snapshots[0]));
        peers[0].grant = grant;
    }
    EXPECT_EQ(rt.execute_script("display_test.profile", "captures", {}).value.data.ival, 0);
    requests[0].request = 11;
    ASSERT_TRUE(open_view_subscriptions(authority, peers, requests, snapshots, replies, 11));
    for (size_t i = 0; i < 2; ++i) {
        ASSERT_EQ(replies[i].op, ViewInterestOp::accepted);
        const auto& captured = std::get<InspectionViewSnapshot>(snapshots[i]);
        ASSERT_EQ(captured.information.size(), 1);
        EXPECT_EQ(captured.information[0].rows[0].value, "audience " + std::to_string(i + 1));
        EXPECT_TRUE(peers[i].grant.propset_fields.empty());
    }
    EXPECT_EQ(rt.execute_script("display_test.profile", "captures", {}).value.data.ival, 2);
    EXPECT_EQ(rt.type_id("nwn1.propsets.CreatureLevels", false), smalls::invalid_type_id);
    EXPECT_EQ(authority.roots[0].pins, 2);
    peers[0].grant.presentation_clients = 0;
    std::array<ViewInterestMessage, view_interest_limit> changes;
    ASSERT_TRUE(reconcile_view_subscriptions(authority, peers[0], changes, 12));
    EXPECT_EQ(changes[0].op, ViewInterestOp::resync);
    EXPECT_EQ(peers[0].rows.size(), 1);
    EXPECT_EQ(peers[1].rows.size(), 2);
    EXPECT_EQ(authority.roots[0].pins, 1);
    ASSERT_TRUE(register_view_information(authority, 2, declarations, error));
    ASSERT_TRUE(reconcile_view_subscriptions(authority, peers[1], changes, 13));
    EXPECT_TRUE(peers[1].rows.empty());
    EXPECT_EQ(authority.roots[0].pins, 0);
    EXPECT_EQ(std::get<InspectionViewSnapshot>(snapshots[1]).information[0].rows[0].value, "audience 2");
    release_view_subscriptions(authority, peers);
    auto* module = kernel::objects().make<Module>();
    const auto module_owner = module->handle();
    auto release_module = scope_exit([&] {
        release_view_subscriptions(authority, peers);
        EXPECT_TRUE(unregister_view_module(authority, error));
        kernel::objects().destroy(module_owner);
    });
    ASSERT_TRUE(register_view_module(authority, module_owner, error));
    peers[0].grant = {};
    peers[0].grant.capabilities = read_propset_views | read_information_views;
    peers[0].grant.propset_generation = 2;
    peers[0].grant.module = module_owner;
    peers[0].grant.presentation_clients = 2;
    ASSERT_TRUE(validate_view_grant(authority, peers[0].grant, error)) << error;
    requests[0] = {ViewInterestOp::open, {ViewKind::propset_manifest, {456, 0, 0}}, 100};
    ASSERT_TRUE(open_view_subscriptions(authority, {&peers[0], 1}, {&requests[0], 1}, {&snapshots[0], 1}, {&replies[0], 1}, 14));
    ASSERT_EQ(replies[0].op, ViewInterestOp::accepted);
    const auto metadata = replies[0];
    ASSERT_TRUE(receive_view_subscriptions(authority, {&peers[0], 1}, {&metadata.key, 1}, 14));
    requests[0] = metadata;
    requests[0].op = ViewInterestOp::applied;
    ASSERT_TRUE(control_view_subscriptions(authority, {&peers[0], 1}, {&requests[0], 1}, {&replies[0], 1}, 14));
    requests[0] = {ViewInterestOp::open, {ViewKind::inspections, {456, 0, 0}}, 101};
    requests[0].module = module_owner;
    requests[0].source_sequence = 7;
    requests[0].propset_generation = 2;
    requests[0].manifest_subscription = metadata.key.context.subscription;
    requests[0].information = {{owner, "energy", 2}};
    ASSERT_TRUE(open_view_subscriptions(authority, {&peers[0], 1}, {&requests[0], 1}, {&snapshots[0], 1}, {&replies[0], 1}, 14));
    EXPECT_EQ(replies[0].status, ViewInterestStatus::invalid); // Module grants no descendants.
    requests[0].information[0].object = module_owner;
    ASSERT_TRUE(open_view_subscriptions(authority, {&peers[0], 1}, {&requests[0], 1}, {&snapshots[0], 1}, {&replies[0], 1}, 14));
    ASSERT_EQ(replies[0].op, ViewInterestOp::accepted);
    EXPECT_EQ(authority.module.pins, 1);
    const auto& captured = std::get<InspectionViewSnapshot>(snapshots[0]);
    EXPECT_EQ(captured.scope, module_owner);
    EXPECT_EQ(captured.information[0].rows[0].value, "audience 2");
    ++authority.sequence;
    ASSERT_TRUE(reconcile_view_subscriptions(authority, peers[0], changes, 15));
    EXPECT_EQ(changes[0].op, ViewInterestOp::resync);
    EXPECT_EQ(authority.module.pins, 0);
}
}

namespace {
using namespace nw::smalls;

constexpr auto catalogue_hooks = R"(
import core.array as A;
import core.replication as R;
type RuleRow { key: int; title: string; weight: float; hidden: array!(int); };
var catalogue_bad = 0;
var catalogue_count = 0;
fn set_bad(value: int) { catalogue_bad = value; }
fn catalogue_calls(): int { return catalogue_count; }
fn wrong_args(value: int): array!(RuleRow) { return {}; }
fn wrong_result(): array!(int) { return {1}; }
fn shared_rows(): array!(RuleRow) {
    catalogue_count += 1;
    if (catalogue_bad == 20) {
        return {RuleRow {key = 7, title = "first"}, RuleRow {key = 7, title = "duplicate"}};
    }
    if (catalogue_bad == 21) {
        var rows: array!(RuleRow) = {};
        for (var i = 0; i < 65537; i += 1) { A.push(rows, RuleRow {key = i}); }
        return rows;
    }
    return {RuleRow {key = -7, title = "one", weight = 1.25}, RuleRow {key = 42, title = "two", weight = 2.5}};
}
fn rule_catalogues(): array!(R.Catalogue) {
    var declaration = R.catalogue("shared_choices", "shared_rows", {"key", "title"});
    if (catalogue_bad == 1) { declaration.source = "missing"; }
    if (catalogue_bad == 2) { declaration.fields = {"missing"}; }
    if (catalogue_bad == 3) { declaration.fields = {"key", "key"}; }
    if (catalogue_bad == 4) { declaration.clients = 0; }
    if (catalogue_bad == 5) { declaration.language = 99; }
    if (catalogue_bad == 6) { declaration.name = ""; }
    if (catalogue_bad == 7) { return {declaration, declaration}; }
    if (catalogue_bad == 8) { declaration.fields = {}; }
    if (catalogue_bad == 9) { declaration.source = "wrong_args"; }
    if (catalogue_bad == 10) { declaration.source = "wrong_result"; }
    if (catalogue_bad == 11) { declaration.fields = {"key", "hidden"}; }
    if (catalogue_bad == 12) {
        var rows: array!(R.Catalogue) = {};
        for (var i = 0; i < 17; i += 1) { A.push(rows, declaration); }
        return rows;
    }
    if (catalogue_bad == 13) {
        var fields: array!(string) = {};
        for (var i = 0; i < 65; i += 1) { A.push(fields, "key"); }
        declaration.fields = fields;
    }
    return {declaration, R.catalogue("tool_choices", "shared_rows", {"key", "weight"}, R.toolset)};
}
)";

TEST_F(ProfileDisplays, RuleCataloguesResolveSelectedRecordsOnceAndRootResultsAcrossCollection)
{
    ASSERT_NO_THROW(start(catalogue_hooks));
    auto& rt = kernel::runtime();
    EXPECT_EQ(rt.type_id("nwn1.propsets.CreatureStats", false), invalid_type_id);
    Runtime::ScopedRoots roots{rt, 33};
    std::vector<ProfileCatalogueExport> exports;
    std::vector<Value> sources;
    ASSERT_TRUE(rt.profile_rule_catalogues(exports, sources, roots, error)) << error;
    ASSERT_EQ(exports.size(), 2u);
    ASSERT_EQ(sources.size(), 1u);
    EXPECT_EQ(exports[0].source, 0u);
    EXPECT_EQ(exports[1].source, 0u);
    EXPECT_EQ(exports[0].fields, (std::vector<uint32_t>{0, 1}));
    EXPECT_EQ(exports[1].fields, (std::vector<uint32_t>{0, 2}));
    EXPECT_EQ(exports[0].language, LanguageID::invalid);
    EXPECT_EQ(rt.execute_script("display_test.profile", "catalogue_calls").value.data.ival, 1);
    rt.gc()->collect_full();
    const RecordPageSelection request{0, exports[0].fields};
    RecordPage output;
    ASSERT_TRUE(capture_record_pages(rt, sources, {&request, 1}, {&output, 1}, error)) << error;
    EXPECT_EQ(output.integers, (std::vector<int32_t>{-7, 42}));
    EXPECT_EQ(output.strings, (std::vector<std::string>{"one", "two"}));
}

TEST_F(ProfileDisplays, RuleCatalogueDeclarationsRejectBeforeProvidersAndPreserveOutputs)
{
    ASSERT_NO_THROW(start(catalogue_hooks));
    auto& rt = kernel::runtime();
    Runtime::ScopedRoots roots{rt, 33};
    std::vector<ProfileCatalogueExport> exports;
    std::vector<Value> sources;
    ASSERT_TRUE(rt.profile_rule_catalogues(exports, sources, roots, error)) << error;
    const auto original_exports = exports;
    const auto source = sources[0];
    for (int mode : {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 12, 13}) {
        bad(mode);
        EXPECT_FALSE(rt.profile_rule_catalogues(exports, sources, roots, error)) << mode;
        EXPECT_NE(error.find("[profile/catalogues]"), error.npos) << error;
        EXPECT_EQ(exports, original_exports);
        ASSERT_EQ(sources.size(), 1u);
        EXPECT_EQ(sources[0].data.hptr, source.data.hptr);
        EXPECT_EQ(rt.execute_script("display_test.profile", "catalogue_calls").value.data.ival, 1) << mode;
    }
    rt.gc()->collect_full();
    EXPECT_EQ(rt.resolve_array(sources[0])->size(), 2u);
}

TEST_F(ProfileDisplays, RuleCatalogueRegistrationRequiresCurrentAuthorityAndPublishesOnlyCompleteGenerations)
{
    ASSERT_NO_THROW(start(catalogue_hooks));
    auto& rt = kernel::runtime();
    ViewAuthority authority;
    authority.world = 123;
    authority.service_generation = kernel::services().generation();
    ASSERT_TRUE(register_view_rule_catalogues(authority, 1, error)) << error;
    ASSERT_EQ(authority.rule_catalogues.catalogues().size(), 2u);
    const uint32_t admitted = 1;
    const RuleCatalogueRequest request{123, 1, 1, 0};
    RecordPage output;
    ASSERT_TRUE(read_rule_catalogue_pages(authority.rule_catalogues, PropsetClient::game, {&admitted, 1}, {&request, 1}, {&output, 1}, error)) << error;
    EXPECT_EQ(output.strings, (std::vector<std::string>{"one", "two"}));
    const auto previous = output;
    EXPECT_FALSE(register_view_rule_catalogues(authority, 1, error));
    EXPECT_EQ(rt.execute_script("display_test.profile", "catalogue_calls").value.data.ival, 1);
    for (int mode : {11, 20, 21}) {
        bad(mode);
        EXPECT_FALSE(register_view_rule_catalogues(authority, 2, error)) << mode;
        const auto expected = mode == 11 ? "Unsupported record field"
            : mode == 20                 ? "Repeated rule catalogue record key"
                                         : "65536";
        EXPECT_NE(error.find(expected), error.npos) << error;
        EXPECT_EQ(authority.rule_catalogues.generation(), 1u);
        ASSERT_TRUE(read_rule_catalogue_pages(authority.rule_catalogues, PropsetClient::game, {&admitted, 1}, {&request, 1}, {&output, 1}, error)) << error;
        EXPECT_EQ(output, previous);
    }
    bad(0);
    ASSERT_TRUE(register_view_rule_catalogues(authority, 2, error)) << error;
    EXPECT_FALSE(read_rule_catalogue_pages(authority.rule_catalogues, PropsetClient::game, {&admitted, 1}, {&request, 1}, {&output, 1}, error));
    EXPECT_EQ(output, previous);
    ++authority.service_generation;
    const auto calls = rt.execute_script("display_test.profile", "catalogue_calls").value.data.ival;
    EXPECT_FALSE(register_view_rule_catalogues(authority, 3, error));
    EXPECT_EQ(rt.execute_script("display_test.profile", "catalogue_calls").value.data.ival, calls);
}

TEST_F(ProfileDisplays, MissingAndEmptyRuleCatalogueDeclarationsPublishEmptyBatches)
{
    ASSERT_NO_THROW(start(""));
    auto& rt = kernel::runtime();
    {
        Runtime::ScopedRoots roots{rt};
        std::vector<ProfileCatalogueExport> exports{{"prior", 0, {0}}};
        std::vector<Value> sources{Value::make_int(3)};
        ASSERT_TRUE(rt.profile_rule_catalogues(exports, sources, roots, error)) << error;
        EXPECT_TRUE(exports.empty());
        EXPECT_TRUE(sources.empty());
    }
    RuleCatalogues store;
    ASSERT_TRUE(freeze_profile_rule_catalogues(rt, 123, 1, store, error)) << error;
    EXPECT_EQ(store.generation(), 1u);
    EXPECT_TRUE(store.catalogues().empty());
    kernel::services().shutdown();
    ASSERT_NO_THROW(start("import core.replication as R; fn rule_catalogues(): array!(R.Catalogue) { return {}; }"));
    ASSERT_TRUE(freeze_profile_rule_catalogues(kernel::runtime(), 123, 2, store, error)) << error;
    EXPECT_TRUE(store.catalogues().empty());
}

TEST_F(ProfileDisplays, RuleCatalogueHookSignatureIsValidatedAtProfileStartup)
{
    EXPECT_THROW(start("fn rule_catalogues(): bool { return true; }"), std::runtime_error);
}

TEST(ProfileCatalogueNwn, DeclaredSelectorsMatchResolvedProfileRows)
{
    auto& rt = kernel::runtime();
    RuleCatalogues store;
    std::string error;
    ASSERT_TRUE(freeze_profile_rule_catalogues(rt, 456, 1, store, error)) << error;
    ASSERT_EQ(store.catalogues().size(), 2u);
    EXPECT_EQ(store.catalogues()[0].name, "creature.feats");
    EXPECT_EQ(store.catalogues()[1].name, "creature.spells");
    const std::array providers{"feat_catalogue_rows", "spell_catalogue_rows"};
    Runtime::ScopedRoots roots{rt, providers.size()};
    for (uint32_t c = 0; c < providers.size(); ++c) {
        const auto result = rt.execute_script("nwn1.profile", providers[c]);
        ASSERT_TRUE(result.ok()) << result.error_message;
        roots.add(result.value);
        const auto* rows = rt.resolve_array(result.value);
        ASSERT_NE(rows, nullptr);
        EXPECT_EQ(store.catalogues()[c].total, rows->size());
        EXPECT_GT(rows->size(), record_snapshot_page_limit);
        const auto* definition = rt.get_struct_def(rows->element_type());
        const uint32_t admitted = c + 1;
        for (uint32_t first = 0; first < rows->size(); first += record_snapshot_page_limit) {
            const RuleCatalogueRequest request{456, 1, c + 1, first / record_snapshot_page_limit};
            RecordPage page;
            ASSERT_TRUE(read_rule_catalogue_pages(store, PropsetClient::game, {&admitted, 1}, {&request, 1}, {&page, 1}, error)) << error;
            for (uint32_t r = 0; r < page.count; ++r) {
                Value expected;
                ASSERT_TRUE(rows->get_value(first + r, expected, rt));
                for (const auto& column : page.columns) {
                    EXPECT_EQ(page.integers[column.offset + r],
                        rt.read_struct_value_field(expected, definition, definition->field_index(column.name)).data.ival);
                }
            }
        }
        RecordProperty(c == 0 ? "feat_catalogue_rows" : "spell_catalogue_rows", int(rows->size()));
    }
    RecordProperty("frozen_catalogues_bytes", int(store.retained_bytes()));
}
} // namespace

namespace {
using namespace nw::smalls;
constexpr auto record_hooks = R"(
import core.array as A;
import core.replication as R;
type Row { key: int; label: string; score: float; hidden: array!(int); };
var record_bad = 0;
var record_calls = 0;
var record_owners = 0;
fn set_record_bad(value: int) { record_bad = value; }
fn provider_calls(): int { return record_calls; }
fn selected_owners(): int { return record_owners; }
fn rows(objects: array!(object), arguments: array!(array!(int))): array!(array!(Row)) {
    record_calls += 1;
    record_owners += A.len(objects);
    if (record_bad == 20) { return {}; }
    if (record_bad == 26) { record_bad = 5; }
    var result: array!(array!(Row)) = {};
    for (var i = 0; i < A.len(objects); i += 1) {
        if (record_bad == 21) {
            var excessive: array!(Row) = {};
            for (var j = 0; j < 65537; j += 1) { A.push(excessive, Row {key = j}); }
            A.push(result, excessive);
        } elif (record_bad == 22) {
            var empty: array!(Row) = {};
            A.push(result, empty);
        } elif (record_bad == 23 || record_bad == 24 || record_bad == 25) {
            var values: array!(Row) = {};
            var count = 257;
            if (record_bad == 24) { count = 16384; }
            if (record_bad == 25) { count = 65536; }
            for (var j = 0; j < count; j += 1) {
                A.push(values, Row {key = j, label = "a retained row with enough text to exceed the owned result budget", score = 1.25});
            }
            A.push(result, values);
        } else {
            var key = arguments[i][0];
            var values: array!(Row) = {Row {key = key, label = f"choice {key}", score = 1.25},
                Row {key = arguments[i][1], label = "second", score = 2.5}};
            A.push(result, values);
        }
    }
    return result;
}
fn wrong_args(value: int): array!(array!(Row)) { return {}; }
fn wrong_result(objects: array!(object), arguments: array!(array!(int))): array!(Row) { return {}; }
fn information_records(): array!(R.Records) {
    var row = R.records("selection", "rows", {"key", "label"}, {"branch", "mode"});
    if (record_bad == 1) { row.source = "missing"; }
    if (record_bad == 2) { row.fields = {"missing"}; }
    if (record_bad == 3) { row.fields = {"key", "key"}; }
    if (record_bad == 4) { row.clients = 0; }
    if (record_bad == 5) { row.parameters = {"a", "b", "c", "d"}; }
    if (record_bad == 6) { row.name = ""; }
    if (record_bad == 7) { return {row, row}; }
    if (record_bad == 8) { row.fields = {}; }
    if (record_bad == 9) { row.source = "wrong_args"; }
    if (record_bad == 10) { row.source = "wrong_result"; }
    if (record_bad == 11) { row.fields = {"key", "hidden"}; }
    if (record_bad == 12) {
        var result: array!(R.Records) = {};
        for (var i = 0; i < 257; i += 1) { A.push(result, row); }
        return result;
    }
    if (record_bad == 13) { row.parameters = {"branch", "branch"}; }
    return {row, R.records("score", "rows", {"key", "score"}, {"branch", "mode"}, R.toolset)};
}
)";

TEST_F(ProfileDisplays, RecordDeclarationsDescribeFieldsWithoutExecutingProviders)
{
    ASSERT_NO_THROW(start(record_hooks));
    auto& rt = kernel::runtime();
    std::vector<ProfileRecordView> declarations;
    ASSERT_TRUE(rt.profile_record_views(declarations, error)) << error;
    ASSERT_EQ(declarations.size(), 2u);
    EXPECT_EQ(declarations[0].name, "selection");
    EXPECT_EQ(declarations[0].parameters, (std::vector<std::string>{"branch", "mode"}));
    EXPECT_EQ(declarations[0].schema.schema, "display_test.profile.Row");
    ASSERT_EQ(declarations[0].schema.columns.size(), 2u);
    EXPECT_EQ(declarations[0].schema.columns[1].type, DataValueType::string);
    EXPECT_EQ(declarations[0].schema.total, 0u);
    EXPECT_EQ(rt.execute_script("display_test.profile", "provider_calls").value.data.ival, 0);
    const auto previous = declarations;
    for (int mode = 1; mode <= 13; ++mode) {
        ASSERT_TRUE(rt.execute_script("display_test.profile", "set_record_bad", {Value::make_int(mode)}).ok());
        EXPECT_FALSE(rt.profile_record_views(declarations, error)) << mode;
        EXPECT_EQ(declarations, previous) << mode;
        EXPECT_NE(error.find("[ec]"), std::string::npos) << error;
        EXPECT_EQ(rt.execute_script("display_test.profile", "provider_calls").value.data.ival, 0);
    }
}

TEST_F(ProfileDisplays, RecordDeclarationCapacityIsSeparateFromSelectionAndMetadataBudgets)
{
    std::string fields;
    for (int i = 0; i < 64; ++i) {
        fields += "f" + std::to_string(i) + ": int;";
    }
    const std::string script = "import core.array as A; import core.replication as R; type Row {" + fields + R"(};
var count = 17;
var field_count = 1;
var calls = 0;
fn configure(n: int, f: int) { count = n; field_count = f; }
fn provider_calls(): int { return calls; }
fn information_records(): array!(R.Records) {
    var fields: array!(string) = {};
    for (var i = 0; i < field_count; i += 1) { A.push(fields, f"f{i}"); }
    var result: array!(R.Records) = {};
    for (var i = 0; i < count; i += 1) { A.push(result, R.records(f"view_{i}", "rows", fields, {})); }
    return result;
}
fn rows(objects: array!(object), arguments: array!(array!(int))): array!(array!(Row)) {
    calls += 1;
    var result: array!(array!(Row)) = {};
    for (var owner in objects) { var values: array!(Row) = {Row {f0 = 7}}; A.push(result, values); }
    return result;
}
)";
    ASSERT_NO_THROW(start(script));
    auto& rt = kernel::runtime();
    std::vector<ProfileRecordView> declarations;
    for (int count : {17, 256}) {
        ASSERT_TRUE(rt.execute_script("display_test.profile", "configure", {Value::make_int(count), Value::make_int(1)}).ok());
        ASSERT_TRUE(rt.profile_record_views(declarations, error)) << error;
        ASSERT_EQ(declarations.size(), size_t(count));
        EXPECT_EQ(declarations.back().name, "view_" + std::to_string(count - 1));
        EXPECT_EQ(declarations.back().schema.columns.size(), 1u);
        PropsetViewBindings exports;
        ASSERT_TRUE(declare_propset_views(rt, 7, 9, {}, exports, error, declarations)) << error;
        EXPECT_EQ(exports.fields().manifest().views.size(), size_t(count));
    }
    EXPECT_EQ(rt.execute_script("display_test.profile", "provider_calls").value.data.ival, 0);
    const auto prior = declarations;
    const auto owner = area()->handle();
    std::vector<ProfileRecordSelection> selected;
    for (int i = 0; i < 16; ++i) {
        selected.push_back({owner, "view_" + std::to_string(i), PropsetClient::game, {}});
    }
    Runtime::ScopedRoots roots{rt, 16};
    std::vector<ProfileRecordView> exports;
    std::vector<Value> sources;
    ASSERT_TRUE(rt.profile_record_sources(selected, exports, sources, roots, error)) << error;
    ASSERT_EQ(sources.size(), 16u);
    selected.push_back({owner, "view_16", PropsetClient::game, {}});
    EXPECT_FALSE(rt.profile_record_sources(selected, exports, sources, roots, error));
    EXPECT_EQ(sources.size(), 16u);
    EXPECT_EQ(rt.execute_script("display_test.profile", "provider_calls").value.data.ival, 1);
    ASSERT_TRUE(rt.execute_script("display_test.profile", "configure", {Value::make_int(257), Value::make_int(1)}).ok());
    EXPECT_FALSE(rt.profile_record_views(declarations, error));
    EXPECT_NE(error.find("256"), error.npos);
    EXPECT_EQ(declarations, prior);
    ASSERT_TRUE(rt.execute_script("display_test.profile", "configure", {Value::make_int(256), Value::make_int(64)}).ok());
    EXPECT_FALSE(rt.profile_record_views(declarations, error));
    EXPECT_NE(error.find("1 MiB"), error.npos) << error;
    EXPECT_EQ(declarations, prior);
}

TEST_F(ProfileDisplays, RecordSourcesBatchSharedProvidersAndKeepInputOrderAcrossGc)
{
    std::string hooks{record_hooks};
    const std::string old_parameters = R"({"branch", "mode"})";
    for (auto at = hooks.find(old_parameters); at != std::string::npos; at = hooks.find(old_parameters)) {
        hooks.replace(at, old_parameters.size(), R"({"branch", "mode", "variant"})");
    }
    const std::string old_key = "var key = arguments[i][0];";
    hooks.replace(hooks.find(old_key), old_key.size(), "var key = arguments[i][2];");
    ASSERT_NO_THROW(start(hooks));
    auto& rt = kernel::runtime();
    auto* scope = area();
    const auto owner = scope->handle();
    auto* other = add(scope->creatures);
    const std::array selections{
        ProfileRecordSelection{owner, "score", PropsetClient::toolset, {0, 43, 42}},
        ProfileRecordSelection{other->handle(), "selection", PropsetClient::game, {0, -8, -7}}};
    Runtime::ScopedRoots roots{rt, 16};
    std::vector<ProfileRecordView> declarations;
    std::vector<Value> sources;
    ASSERT_TRUE(rt.profile_record_sources(selections, declarations, sources, roots, error)) << error;
    EXPECT_EQ(rt.execute_script("display_test.profile", "provider_calls").value.data.ival, 1);
    EXPECT_EQ(rt.execute_script("display_test.profile", "selected_owners").value.data.ival, 2);
    EXPECT_EQ(rt.type_id("nwn1.propsets.CreatureStats", false), invalid_type_id);
    rt.gc()->collect_full();
    ASSERT_EQ(declarations.size(), 2u);
    ASSERT_EQ(sources.size(), 2u);
    const std::array requests{RecordPageSelection{0, declarations[0].fields}, RecordPageSelection{1, declarations[1].fields}};
    std::array<RecordPage, 2> pages;
    ASSERT_TRUE(capture_record_pages(rt, sources, requests, pages, error)) << error;
    EXPECT_EQ(pages[0].integers, (std::vector<int32_t>{42, 43}));
    EXPECT_EQ(pages[0].reals, (std::vector<float>{1.25f, 2.5f}));
    EXPECT_EQ(pages[1].integers, (std::vector<int32_t>{-7, -8}));
    EXPECT_EQ(pages[1].strings, (std::vector<std::string>{"choice -7", "second"}));
    EXPECT_EQ(declarations[0].name, "score");
    EXPECT_EQ(declarations[1].name, "selection");
}

TEST_F(ProfileDisplays, RecordPreflightRejectsWholeBatchBeforeAnyProvider)
{
    ASSERT_NO_THROW(start(record_hooks));
    auto& rt = kernel::runtime();
    const auto owner = area()->handle();
    const ProfileRecordSelection good{owner, "selection", PropsetClient::toolset, {1, 2}};
    Runtime::ScopedRoots roots{rt, 16};
    std::vector<ProfileRecordView> declarations;
    std::vector<Value> sources;
    ASSERT_TRUE(rt.profile_record_sources({&good, 1}, declarations, sources, roots, error)) << error;
    const auto previous = declarations;
    const auto pointer = sources[0].data.hptr;
    for (int mode = 0; mode < 7; ++mode) {
        auto invalid = good;
        if (mode == 0) { ++invalid.object.version; }
        if (mode == 1) { invalid.view = "unknown"; }
        if (mode == 2) { invalid.client = PropsetClient::shared; }
        if (mode == 3) { invalid.arguments.pop_back(); }
        if (mode == 4) { invalid.arguments.push_back(3); }
        if (mode == 5) {
            invalid.view = "score";
            invalid.client = PropsetClient::game;
        }
        const std::array batch{good, invalid}; // Mode 6 repeats a valid selection.
        EXPECT_FALSE(rt.profile_record_sources(batch, declarations, sources, roots, error)) << mode;
        EXPECT_EQ(declarations, previous);
        EXPECT_EQ(sources[0].data.hptr, pointer);
        EXPECT_EQ(rt.execute_script("display_test.profile", "provider_calls").value.data.ival, 1);
        EXPECT_NE(error.find("[ec]"), std::string::npos) << error;
    }
    std::vector<ProfileRecordSelection> oversized(17, good);
    EXPECT_FALSE(rt.profile_record_sources(oversized, declarations, sources, roots, error));
    EXPECT_EQ(rt.execute_script("display_test.profile", "provider_calls").value.data.ival, 1);
}

TEST_F(ProfileDisplays, MalformedRecordProviderResultsPreservePriorSources)
{
    ASSERT_NO_THROW(start(record_hooks));
    auto& rt = kernel::runtime();
    const ProfileRecordSelection selected{area()->handle(), "selection", PropsetClient::game, {1, 2}};
    Runtime::ScopedRoots roots{rt, 16};
    std::vector<ProfileRecordView> declarations;
    std::vector<Value> sources;
    ASSERT_TRUE(rt.profile_record_sources({&selected, 1}, declarations, sources, roots, error)) << error;
    const auto previous = declarations;
    const auto pointer = sources[0].data.hptr;
    for (const int mode : {20, 21}) {
        ASSERT_TRUE(rt.execute_script("display_test.profile", "set_record_bad", {Value::make_int(mode)}).ok());
        EXPECT_FALSE(rt.profile_record_sources({&selected, 1}, declarations, sources, roots, error)) << mode;
        EXPECT_EQ(declarations, previous);
        EXPECT_EQ(sources[0].data.hptr, pointer);
    }
    rt.gc()->collect_full();
    RecordPage page;
    const RecordPageSelection request{0, declarations[0].fields};
    ASSERT_TRUE(capture_record_pages(rt, sources, {&request, 1}, {&page, 1}, error)) << error;
    EXPECT_EQ(page.integers.front(), 1);
}

TEST_F(ProfileDisplays, MissingRecordHookIsEmptyAndRejectsNonemptyRequests)
{
    ASSERT_NO_THROW(start(""));
    auto& rt = kernel::runtime();
    std::vector<ProfileRecordView> declarations(1);
    ASSERT_TRUE(rt.profile_record_views(declarations, error)) << error;
    EXPECT_TRUE(declarations.empty());
    const ProfileRecordSelection selected{area()->handle(), "selection", PropsetClient::game, {}};
    Runtime::ScopedRoots roots{rt, 2};
    std::vector<Value> sources;
    EXPECT_FALSE(rt.profile_record_sources({&selected, 1}, declarations, sources, roots, error));
    EXPECT_TRUE(rt.profile_record_sources({}, declarations, sources, roots, error)) << error;
    EXPECT_TRUE(declarations.empty());
    EXPECT_TRUE(sources.empty());
}

TEST_F(ProfileDisplays, RecordHookSignatureIsValidatedAtStartup)
{
    EXPECT_THROW(start("fn information_records(): bool { return true; }"), std::runtime_error);
}
} // namespace

namespace {
TEST_F(ProfileDisplays, CopiedRecordProviderPagesSurviveRuntimeShutdown)
{
    ASSERT_NO_THROW(start(record_hooks));
    auto& rt = kernel::runtime();
    RecordPage copied;
    {
        const ProfileRecordSelection request{area()->handle(), "selection", PropsetClient::game, {31, 32}};
        Runtime::ScopedRoots roots{rt, 8};
        std::vector<ProfileRecordView> exports;
        std::vector<Value> sources;
        ASSERT_TRUE(rt.profile_record_sources({&request, 1}, exports, sources, roots, error)) << error;
        const RecordPageSelection page{0, exports[0].fields};
        ASSERT_TRUE(capture_record_pages(rt, sources, {&page, 1}, {&copied, 1}, error)) << error;
    }
    kernel::services().shutdown();
    root = ObjectHandle{};
    EXPECT_EQ(copied.integers, (std::vector<int32_t>{31, 32}));
    EXPECT_EQ(copied.strings, (std::vector<std::string>{"choice 31", "second"}));
}
} // namespace

namespace {
TEST_F(ProfileDisplays, EmptyRecordDeclarationsRemainAnEmptyCapability)
{
    ASSERT_NO_THROW(start("import core.replication as R; fn information_records(): array!(R.Records) { return {}; }"));
    auto& rt = kernel::runtime();
    std::vector<ProfileRecordView> output(1);
    ASSERT_TRUE(rt.profile_record_views(output, error)) << error;
    EXPECT_TRUE(output.empty());
    const ProfileRecordSelection request{area()->handle(), "selection", PropsetClient::game, {}};
    Runtime::ScopedRoots roots{rt, 2};
    std::vector<Value> sources;
    EXPECT_FALSE(rt.profile_record_sources({&request, 1}, output, sources, roots, error));
    EXPECT_TRUE(output.empty());
}

TEST_F(ProfileDisplays, RecordOnlyInformationRegistersAndInvalidatesTwoPeersWithoutProvidersOrNativeObjects)
{
    ASSERT_NO_THROW(start(record_hooks));
    auto& rt = kernel::runtime();
    std::vector<ProfileRecordView> records;
    ASSERT_TRUE(rt.profile_record_views(records, error)) << error;
    const auto object_count = kernel::objects().object_count();
    ViewAuthority authority;
    authority.world = 123;
    authority.service_generation = kernel::services().generation();
    authority.sequence = 7;
    ASSERT_TRUE(register_view_information(authority, 1, {}, error, records)) << error;
    const auto original_manifest = authority.propset_bindings.manifest();
    EXPECT_TRUE(original_manifest.schemas.empty());
    ASSERT_EQ(original_manifest.views.size(), 2u);
    EXPECT_EQ(original_manifest.views[0].name, "score");
    EXPECT_EQ(original_manifest.views[1].name, "selection");
    EXPECT_EQ(original_manifest.views[1].records.columns[1].type, DataValueType::string);
    EXPECT_FALSE(rt.profile_information_available());
    EXPECT_EQ(rt.type_id("nwn1.propsets.CreatureStats", false), invalid_type_id);
    PropsetBindings rebound;
    ASSERT_TRUE(bind_propset_schemas(rt, original_manifest, rebound, error)) << error;
    EXPECT_EQ(rebound.manifest(), original_manifest);
    EXPECT_EQ(rebound.view_clients(1, 1), 0);

    std::array<ViewSubscriptions, 2> peers;
    std::array<ViewInterestMessage, 2> requests, replies;
    std::array<ViewSnapshot, 2> snapshots;
    for (size_t i = 0; i < peers.size(); ++i) {
        peers[i].grant.capabilities = read_propset_views;
        peers[i].grant.propset_generation = 1;
        requests[i] = {ViewInterestOp::open, {ViewKind::propset_manifest, {123, 0, 0}}, i + 1};
    }
    ASSERT_TRUE(open_view_subscriptions(authority, peers, requests, snapshots, replies, 10));
    for (size_t i = 0; i < peers.size(); ++i) {
        ASSERT_EQ(replies[i].op, ViewInterestOp::accepted);
        EXPECT_EQ(std::get<PropsetManifestView>(snapshots[i]).manifest, original_manifest);
        EXPECT_TRUE(peers[i].grant.propset_fields.empty());
    }
    EXPECT_EQ(kernel::objects().object_count(), object_count);
    EXPECT_EQ(rt.execute_script("display_test.profile", "provider_calls").value.data.ival, 0);
    auto invalid = records;
    invalid[0].schema.columns[0].offset = 1;
    EXPECT_FALSE(register_view_information(authority, 2, {}, error, invalid));
    EXPECT_EQ(authority.propset_bindings.manifest(), original_manifest);
    records[0].parameters[0] = "channel";
    ASSERT_TRUE(register_view_information(authority, 2, {}, error, records)) << error;
    for (auto& peer : peers) {
        std::array<ViewInterestMessage, view_interest_limit> resync;
        ASSERT_TRUE(reconcile_view_subscriptions(authority, peer, resync, 11));
        EXPECT_EQ(resync[0].op, ViewInterestOp::resync);
        EXPECT_TRUE(peer.rows.empty());
    }
    EXPECT_EQ(rt.execute_script("display_test.profile", "provider_calls").value.data.ival, 0);
}

TEST_F(ProfileDisplays, RecordMetadataMergesWithNamedFieldsAndChangesTheirGrantIdentity)
{
    ASSERT_NO_THROW(start(record_hooks));
    auto& rt = kernel::runtime();
    auto* script = rt.load_module_from_source("test.record_state", "[[propset]] type State { value: int; };");
    ASSERT_NE(script, nullptr);
    ASSERT_NE(rt.get_or_compile_module(script), nullptr);
    std::vector<ProfileRecordView> records;
    ASSERT_TRUE(rt.profile_record_views(records, error)) << error;
    const PropsetViewDefinition declaration{"selection", {{"test.record_state.State", "value", PropsetClient::shared}}};
    PropsetViewBindings bindings;
    ASSERT_TRUE(declare_propset_views(rt, 123, 1, {&declaration, 1}, bindings, error, records)) << error;
    const auto& manifest = bindings.fields().manifest();
    ASSERT_EQ(manifest.views.size(), 2u);
    EXPECT_EQ(manifest.views[1].fields.size(), 1u);
    EXPECT_EQ(manifest.views[1].records.schema, "display_test.profile.Row");
    const auto owner = area()->handle();
    const PropsetGrantedField field{owner, 1, 1};
    PropsetReadGrant grant;
    ASSERT_TRUE(grant_propset_fields(bindings.fields(), 7, {&field, 1}, grant, error)) << error;
    const PropsetCaptureRequest request{123, 1, 7, {{field, 0, 1}}};
    PropsetSnapshot captured;
    ASSERT_TRUE(capture_granted_propsets(rt, bindings.fields(), grant, request, 7, captured, error)) << error;
    const auto previous = captured;
    records[0].parameters[0] = "different";
    ASSERT_TRUE(declare_propset_views(rt, 123, 1, {&declaration, 1}, bindings, error, records)) << error;
    EXPECT_FALSE(capture_granted_propsets(rt, bindings.fields(), grant, request, 7, captured, error));
    EXPECT_EQ(captured.fields, previous.fields); // Same numeric generation cannot bypass changed metadata.
    EXPECT_EQ(captured.integers, previous.integers);
    EXPECT_EQ(captured.reals, previous.reals);
    EXPECT_EQ(captured.booleans, previous.booleans);
    const auto declared = bindings.fields().manifest();
    records.push_back(records[0]);
    EXPECT_FALSE(declare_propset_views(rt, 123, 2, {&declaration, 1}, bindings, error, records));
    EXPECT_EQ(bindings.fields().manifest(), declared);
    EXPECT_EQ(rt.execute_script("display_test.profile", "provider_calls").value.data.ival, 0);
}
} // namespace

namespace {
class ProfileRecords : public ProfileDisplays {
protected:
    ViewAuthority authority;
    std::array<ViewSubscriptions, 2> peers;
    std::array<ViewInterestMessage, 2> parents;
    void initialize(std::string_view hooks = record_hooks)
    {
        start(hooks);
        area();
        authority.world = 123;
        authority.service_generation = kernel::services().generation();
        authority.sequence = 7;
        const WorkspaceAreaSource source{root, 1, 1, false};
        ASSERT_TRUE(register_view_roots(authority, {&source, 1}, error)) << error;
        std::vector<ProfileRecordView> records;
        ASSERT_TRUE(kernel::runtime().profile_record_views(records, error)) << error;
        ASSERT_TRUE(register_view_information(authority, 1, {}, error, records)) << error;
        ASSERT_TRUE(register_view_rule_catalogues(authority, 1, error)) << error;
        for (size_t i = 0; i < peers.size(); ++i) {
            auto& grant = peers[i].grant;
            grant.capabilities = read_propset_views | read_information_views;
            grant.propset_generation = 1;
            grant.presentation_clients = 2;
            grant.areas = {root};
            ASSERT_TRUE(validate_view_grant(authority, grant, error)) << error;
            ViewInterestMessage request{ViewInterestOp::open, {ViewKind::propset_manifest, {123, 0, 0}}, 1};
            ViewSnapshot metadata;
            ASSERT_TRUE(open_view_subscriptions(authority, {&peers[i], 1}, {&request, 1}, {&metadata, 1}, {&parents[i], 1}, 10));
            ASSERT_EQ(parents[i].op, ViewInterestOp::accepted);
            install(i, parents[i]);
        }
    }
    void install(size_t i, const ViewInterestMessage& accepted)
    {
        const auto row = std::ranges::find_if(peers[i].rows, [&](const auto& value) { return value.accepted.key == accepted.key; });
        ASSERT_NE(row, peers[i].rows.end());
        const auto now = row->progress_ms + 1;
        ASSERT_TRUE(receive_view_subscriptions(authority, {&peers[i], 1}, {&accepted.key, 1}, now));
        auto applied = accepted;
        applied.op = ViewInterestOp::applied;
        ViewInterestMessage reply;
        ASSERT_TRUE(control_view_subscriptions(authority, {&peers[i], 1}, {&applied, 1}, {&reply, 1}, now + 1));
        ASSERT_EQ(reply.op, ViewInterestOp::applied);
    }
    ViewInterestMessage request(size_t i)
    {
        ViewInterestMessage result{ViewInterestOp::open, {ViewKind::information_records, {123, 0, 0}}, peers[i].last_request + 1, root};
        result.source_sequence = 7;
        result.propset_generation = result.catalogue_generation = 1;
        result.manifest_subscription = parents[i].key.context.subscription;
        result.records = {{root, 2, 2, {int32_t(i + 10), -7}}, {root, 1, 2, {42, 43}}};
        return result;
    }
    int calls() { return kernel::runtime().execute_script("display_test.profile", "provider_calls").value.data.ival; }
};

TEST_F(ProfileRecords, TwoPeersCaptureOncePerBatchAndReleaseOnlyTheirOwnInterests)
{
    ASSERT_NO_FATAL_FAILURE(initialize());
    const auto count = kernel::objects().object_count();
    EXPECT_FALSE(kernel::runtime().profile_information_available());
    EXPECT_EQ(calls(), 0);
    std::array<ViewInterestMessage, 2> opens{request(0), request(1)}, replies;
    std::array<ViewSnapshot, 2> output;
    ASSERT_TRUE(open_view_subscriptions(authority, peers, opens, output, replies, 20));
    EXPECT_EQ(calls(), 2);
    EXPECT_EQ(authority.roots[0].pins, 2u);
    for (size_t i = 0; i < peers.size(); ++i) {
        ASSERT_EQ(replies[i].op, ViewInterestOp::accepted);
        ASSERT_TRUE(std::holds_alternative<InformationRecordsView>(output[i]));
        const auto& records = std::get<InformationRecordsView>(output[i]);
        ASSERT_TRUE(validate_information_records(authority.propset_bindings.manifest(), opens[i], records, error)) << error;
        EXPECT_EQ(records.results[0].pages[0].integers, (std::vector<int32_t>{int32_t(i + 10), -7}));
        EXPECT_EQ(records.results[1].pages[0].reals, (std::vector<float>{1.25f, 2.5f}));
        ASSERT_NO_FATAL_FAILURE(install(i, replies[i]));
    }
    auto close = parents[0];
    close.op = ViewInterestOp::close;
    ViewInterestMessage closed;
    ASSERT_TRUE(control_view_subscriptions(authority, {&peers[0], 1}, {&close, 1}, {&closed, 1}, 25));
    std::array<ViewInterestMessage, view_interest_limit> resync;
    ASSERT_TRUE(reconcile_view_subscriptions(authority, peers[0], resync, 26));
    EXPECT_EQ(resync[0].op, ViewInterestOp::resync);
    EXPECT_TRUE(peers[0].rows.empty());
    EXPECT_EQ(peers[1].rows.size(), 2u);
    EXPECT_EQ(authority.roots[0].pins, 1u);
    release_view_subscriptions(authority, {&peers[1], 1});
    EXPECT_EQ(authority.roots[0].pins, 0u);
    EXPECT_EQ(kernel::objects().object_count(), count);
    kernel::runtime().gc()->collect_full();
    kernel::services().shutdown();
    root = ObjectHandle{};
    EXPECT_EQ(std::get<InformationRecordsView>(output[1]).results[0].pages[0].strings.front(), "choice 11");
}

TEST_F(ProfileRecords, AllAdmissionChecksPrecedeProvidersAndPreserveEarlierOutput)
{
    ASSERT_NO_FATAL_FAILURE(initialize());
    ViewSnapshot output = PropsetManifestView{{123, 1, 7}, authority.propset_bindings.manifest()};
    const auto prior = std::get<PropsetManifestView>(output);
    const auto original_grant = peers[0].grant;
    auto* outside = kernel::objects().make<Item>();
    const auto outside_handle = outside->handle();
    auto cleanup = scope_exit([&] { kernel::objects().destroy(outside_handle); });
    for (int mode = 0; mode < 13; ++mode) {
        auto bad = request(0);
        peers[0].grant = original_grant;
        if (mode == 0) { bad.records[1].arguments.pop_back(); }
        if (mode == 1) { bad.records[1].view = 99; }
        if (mode == 2) { bad.records[1].client = 1; }
        if (mode == 3) { ++bad.records[1].owner.version; }
        if (mode == 4) { bad.records[1].owner = outside_handle; }
        if (mode == 5) { ++bad.propset_generation; }
        if (mode == 6) { ++bad.catalogue_generation; }
        if (mode == 7) { ++bad.source_sequence; }
        if (mode == 8) { ++bad.manifest_subscription; }
        if (mode == 9) { peers[0].grant.capabilities &= ~read_information_views; }
        if (mode == 10) { peers[0].grant.capabilities &= ~read_propset_views; }
        if (mode == 11) { peers[0].grant.presentation_clients = 1; }
        if (mode == 12) { peers[0].rows[0].phase = ViewInterestPhase::installing; }
        ViewInterestMessage reply;
        ASSERT_TRUE(open_view_subscriptions(authority, {&peers[0], 1}, {&bad, 1}, {&output, 1}, {&reply, 1}, 20));
        EXPECT_EQ(reply.op, ViewInterestOp::rejected) << mode;
        EXPECT_EQ(calls(), 0) << mode;
        ASSERT_TRUE(std::holds_alternative<PropsetManifestView>(output));
        EXPECT_EQ(std::get<PropsetManifestView>(output), prior);
        EXPECT_EQ(authority.roots[0].pins, 0u);
    }

    peers[0].grant = original_grant;
    peers[0].rows[0].phase = ViewInterestPhase::live;
    auto changed = authority.propset_bindings.manifest();
    changed.views[1].records.columns[0].name = "changed";
    const auto selected = request(0);
    InformationRecordsView retained;
    retained.context.world = 999;
    EXPECT_FALSE(capture_workspace_information_records(changed, selected, {123, 2, 7}, retained, error));
    EXPECT_EQ(calls(), 0);
    EXPECT_EQ(retained.context.world, 999u);
    release_view_subscriptions(authority, peers);
}

TEST_F(ProfileRecords, StandaloneScopesUseAlternateProfileRecordsAndDenyBeforeProviders)
{
    ASSERT_NO_FATAL_FAILURE(initialize());
    auto& objects = kernel::objects();
    const auto object = objects.make<Door>()->handle();
    auto cleanup = scope_exit([&] { release_view_subscriptions(authority, peers); objects.destroy(object); });
    const ViewRootSource source{object, 2, 1};
    ASSERT_TRUE(register_view_roots(authority, {&source, 1}, error)) << error;
    auto selected = [&](size_t peer) {
        auto value = request(peer);
        value.area = ObjectHandle{};
        value.object = object;
        for (auto& row : value.records) {
            row.owner = object;
        }
        return value;
    };
    std::array<ViewSnapshot, 2> output;
    std::array<ViewInterestMessage, 2> accepted;
    auto denied = selected(0);
    ASSERT_TRUE(open_view_subscriptions(authority, {&peers[0], 1}, {&denied, 1}, {&output[0], 1}, {&accepted[0], 1}, 20));
    EXPECT_EQ(accepted[0].status, ViewInterestStatus::denied);
    EXPECT_EQ(calls(), 0);
    for (auto& peer : peers) {
        peer.grant.objects = {object};
        ASSERT_TRUE(validate_view_grant(authority, peer.grant, error)) << error;
    }
    denied = selected(0);
    denied.records[0].owner = root; // Another explicitly granted scope still cannot escape this root.
    ASSERT_TRUE(open_view_subscriptions(authority, {&peers[0], 1}, {&denied, 1}, {&output[0], 1}, {&accepted[0], 1}, 21));
    EXPECT_EQ(accepted[0].status, ViewInterestStatus::denied);
    EXPECT_EQ(calls(), 0);
    const std::array input{selected(0), selected(1)};
    ASSERT_TRUE(open_view_subscriptions(authority, peers, input, output, accepted, 22));
    EXPECT_EQ(calls(), 2);
    EXPECT_EQ(authority.roots[1].pins, 2u);
    for (size_t i = 0; i < peers.size(); ++i) {
        ASSERT_EQ(accepted[i].op, ViewInterestOp::accepted);
        const auto& records = std::get<InformationRecordsView>(output[i]);
        EXPECT_EQ(records.scope, object);
        ASSERT_TRUE(validate_information_records(authority.propset_bindings.manifest(), input[i], records, error)) << error;
        EXPECT_EQ(records.results[0].pages[0].integers, (std::vector<int32_t>{int32_t(i + 10), -7}));
        ASSERT_NO_FATAL_FAILURE(install(i, accepted[i]));
    }
    peers[0].grant.objects.clear();
    std::array<ViewInterestMessage, view_interest_limit> resync;
    ASSERT_TRUE(reconcile_view_subscriptions(authority, peers[0], resync, 25));
    EXPECT_EQ(resync[0].key, accepted[0].key);
    EXPECT_EQ(resync[0].op, ViewInterestOp::resync);
    EXPECT_EQ(authority.roots[1].pins, 1u);
    EXPECT_EQ(peers[1].rows.size(), 2u);
    EXPECT_EQ(calls(), 2);
}

TEST_F(ProfileRecords, StandaloneNestedRecordsRetainTrustedParentAndContainerRoot)
{
    ASSERT_NO_FATAL_FAILURE(initialize(record_context_test::hooks));
    auto& objects = kernel::objects();
    const std::array chain{objects.make<Item>()->handle(), objects.make<Item>()->handle(), objects.make<Item>()->handle()};
    auto cleanup = scope_exit([&] { release_view_subscriptions(authority, peers); objects.destroy(chain[0]); });
    const std::array tags{"outer", "bag", "leaf"};
    for (size_t i = 0; i < chain.size(); ++i) {
        auto* item = objects.get<Item>(chain[i]);
        item->tag = kernel::strings().intern(tags[i]);
        ASSERT_TRUE(objects.components().set_item_layout(chain[i], 1, 1));
        if (i + 1 < chain.size()) {
            item->inventory() = Inventory{1, 10, 10, item};
            item->inventory().items.push_back({false, 0, 0, chain[i + 1]});
        }
    }
    const ViewRootSource source{chain[0], 2, 1};
    ASSERT_TRUE(register_view_roots(authority, {&source, 1}, error)) << error;
    for (auto& peer : peers) {
        peer.grant.objects = {chain[0]};
        peer.grant.capabilities |= read_inventory_views;
        ASSERT_TRUE(validate_view_grant(authority, peer.grant, error)) << error;
    }
    const auto selected = [&](size_t peer) {
        auto value = request(peer);
        value.area = ObjectHandle{};
        value.object = chain[0];
        value.records = {{chain[2], 4, 2, {17}}, {chain[0], 4, 2, {18}}};
        return value;
    };
    ViewSnapshot output;
    ViewInterestMessage reply;
    const auto denied = selected(1);
    ASSERT_TRUE(open_view_subscriptions(authority, {&peers[1], 1}, {&denied, 1}, {&output, 1}, {&reply, 1}, 20));
    EXPECT_EQ(reply.status, ViewInterestStatus::denied);
    std::array<ViewInterestMessage, 2> pages;
    for (size_t i = 0; i < pages.size(); ++i) {
        ViewInterestMessage page{ViewInterestOp::open, {ViewKind::inventory_pages, {123, 0, 0}}, peers[0].last_request + 1};
        page.object = chain[0];
        page.source_sequence = authority.sequence;
        page.inventory_pages = {{chain[i], 0}};
        ASSERT_TRUE(open_view_subscriptions(authority, {&peers[0], 1}, {&page, 1}, {&output, 1}, {&pages[i], 1}, 21 + i * 3));
        ASSERT_EQ(pages[i].op, ViewInterestOp::accepted);
        ASSERT_NO_FATAL_FAILURE(install(0, pages[i]));
    }
    const auto input = selected(0);
    ASSERT_TRUE(open_view_subscriptions(authority, {&peers[0], 1}, {&input, 1}, {&output, 1}, {&reply, 1}, 30));
    ASSERT_EQ(reply.op, ViewInterestOp::accepted);
    const auto accepted = reply;
    const auto& records = std::get<InformationRecordsView>(output);
    EXPECT_EQ(records.scope, chain[0]);
    EXPECT_EQ(records.results[0].pages[0].strings, (std::vector<std::string>{"leaf", "bag", "outer"}));
    EXPECT_EQ(records.results[1].pages[0].strings, (std::vector<std::string>{"outer", "none", "none"}));
    ASSERT_NO_FATAL_FAILURE(install(0, accepted));
    auto close = pages[1];
    close.op = ViewInterestOp::close;
    ASSERT_TRUE(control_view_subscriptions(authority, {&peers[0], 1}, {&close, 1}, {&reply, 1}, 33));
    std::array<ViewInterestMessage, view_interest_limit> resync;
    ASSERT_TRUE(reconcile_view_subscriptions(authority, peers[0], resync, 34));
    EXPECT_TRUE(std::ranges::any_of(resync, [&](const auto& row) { return row.op == ViewInterestOp::resync && row.key == accepted.key; }));
    EXPECT_EQ(authority.roots[1].pins, 1u); // Only the outer inventory page remains.
}

TEST_F(ProfileRecords, EmptyPagedMaximumAndOversizedResultsUseOneProviderAndOwnedCopies)
{
    ASSERT_NO_FATAL_FAILURE(initialize());
    auto selected = request(0);
    selected.records.resize(1);
    InformationRecordsView output;
    auto& rt = kernel::runtime();
    for (int mode : {22, 23, 25}) {
        ASSERT_TRUE(rt.execute_script("display_test.profile", "set_record_bad", {Value::make_int(mode)}).ok());
        selected.records[0].view = mode == 25 ? 1 : 2;
        const int previous_calls = calls();
        ASSERT_TRUE(capture_workspace_information_records(authority.propset_bindings.manifest(), selected, {123, 2, 7}, output, error)) << error;
        EXPECT_EQ(calls(), previous_calls + 1);
        const auto rows = mode == 22 ? 0u : mode == 23 ? 257u
                                                       : 65536u;
        EXPECT_EQ(output.results[0].total, rows);
        EXPECT_EQ(output.results[0].pages.size(), mode == 22 ? 1u : mode == 23 ? 3u
                                                                               : 512u);
        if (rows) { EXPECT_EQ(output.results[0].pages.back().integers.back(), int32_t(rows - 1)); }
    }
    const auto previous = output;
    selected.records[0].view = 2;
    for (int mode : {20, 21, 24, 26}) {
        ASSERT_TRUE(rt.execute_script("display_test.profile", "set_record_bad", {Value::make_int(mode)}).ok());
        EXPECT_FALSE(capture_workspace_information_records(authority.propset_bindings.manifest(), selected, {123, 2, 7}, output, error)) << mode;
        EXPECT_EQ(output, previous);
        EXPECT_NE(error.find("[ec]"), std::string::npos) << error;
    }
    release_view_subscriptions(authority, peers);
}

TEST_F(ProfileRecords, RulesAndGrantChangesInvalidateValuesButKeepMetadata)
{
    ASSERT_NO_FATAL_FAILURE(initialize());
    std::array<ViewInterestMessage, 2> opens{request(0), request(1)}, replies;
    std::array<ViewSnapshot, 2> output;
    ASSERT_TRUE(open_view_subscriptions(authority, peers, opens, output, replies, 20));
    for (size_t i = 0; i < peers.size(); ++i) {
        ASSERT_EQ(replies[i].op, ViewInterestOp::accepted);
        ASSERT_NO_FATAL_FAILURE(install(i, replies[i]));
    }
    peers[0].grant.presentation_clients = 0;
    std::array<ViewInterestMessage, view_interest_limit> resync;
    ASSERT_TRUE(reconcile_view_subscriptions(authority, peers[0], resync, 30));
    EXPECT_EQ(resync[0].op, ViewInterestOp::resync);
    ASSERT_EQ(peers[0].rows.size(), 1u);
    EXPECT_EQ(peers[0].rows[0].accepted.key.kind, ViewKind::propset_manifest);
    ASSERT_TRUE(register_view_rule_catalogues(authority, 2, error)) << error;
    ASSERT_TRUE(reconcile_view_subscriptions(authority, peers[1], resync, 31));
    EXPECT_EQ(resync[0].op, ViewInterestOp::resync);
    ASSERT_EQ(peers[1].rows.size(), 1u);
    EXPECT_EQ(authority.roots[0].pins, 0u);
    EXPECT_EQ(calls(), 2);
    release_view_subscriptions(authority, peers);
}
} // namespace

namespace {
TEST_F(ProfileRecords, ModuleScopeCapturesOnlyItsOwnRecordsAndReleasesItsPin)
{
    ASSERT_NO_FATAL_FAILURE(initialize());
    const auto module = kernel::objects().make<Module>()->handle();
    auto cleanup = scope_exit([&] { kernel::objects().destroy(module); });
    ASSERT_TRUE(register_view_module(authority, module, error)) << error;
    peers[0].grant.module = module;
    auto selected = request(0);
    selected.area = ObjectHandle{};
    selected.module = module;
    for (auto& row : selected.records) {
        row.owner = module;
    }
    ViewSnapshot output;
    ViewInterestMessage accepted;
    ASSERT_TRUE(open_view_subscriptions(authority, {&peers[0], 1}, {&selected, 1}, {&output, 1}, {&accepted, 1}, 20));
    ASSERT_EQ(accepted.op, ViewInterestOp::accepted);
    EXPECT_EQ(authority.module.pins, 1u);
    EXPECT_EQ(authority.roots[0].pins, 0u);
    EXPECT_EQ(std::get<InformationRecordsView>(output).scope, module);
    ASSERT_NO_FATAL_FAILURE(install(0, accepted));
    peers[0].grant.module = ObjectHandle{};
    std::array<ViewInterestMessage, view_interest_limit> replies;
    ASSERT_TRUE(reconcile_view_subscriptions(authority, peers[0], replies, 30));
    EXPECT_EQ(replies[0].op, ViewInterestOp::resync);
    EXPECT_EQ(authority.module.pins, 0u);
    release_view_subscriptions(authority, peers);
}

TEST_F(ProfileRecords, NestedItemsRequireOneInstalledInventoryParentAndCloseWithIt)
{
    ASSERT_NO_FATAL_FAILURE(initialize());
    const auto source = authority.roots[0].source;
    ASSERT_TRUE(unregister_view_roots(authority, {&root, 1}, error)) << error;
    auto* scope = kernel::objects().get<Area>(root);
    ASSERT_NE(scope, nullptr);
    auto* box = add(scope->placeables);
    kernel::objects().components().get_or_create_visual(box->handle());
    auto* item = kernel::objects().make<Item>();
    box->inventory() = Inventory{1, 10, 10, box};
    box->inventory().items.push_back({false, 0, 0, item->handle()});
    auto* layout = kernel::objects().components().get_or_create_item_layout(item->handle());
    layout->inventory_width = layout->inventory_height = 1;
    ASSERT_TRUE(register_view_roots(authority, {&source, 1}, error)) << error;
    auto selected = request(0);
    selected.records[0].owner = selected.records[1].owner = item->handle();
    ViewSnapshot output;
    ViewInterestMessage reply;
    ASSERT_TRUE(open_view_subscriptions(authority, {&peers[0], 1}, {&selected, 1}, {&output, 1}, {&reply, 1}, 20));
    EXPECT_EQ(reply.status, ViewInterestStatus::denied);
    EXPECT_EQ(calls(), 0);
    peers[0].grant.capabilities |= read_inventory_views;
    ViewInterestMessage inventory{ViewInterestOp::open, {ViewKind::inventory_pages, {123, 0, 0}}, peers[0].last_request + 1, root};
    inventory.source_sequence = authority.sequence;
    inventory.inventory_pages = {{box->handle(), 0}};
    ViewInterestMessage parent;
    ASSERT_TRUE(open_view_subscriptions(authority, {&peers[0], 1}, {&inventory, 1}, {&output, 1}, {&parent, 1}, 21));
    ASSERT_EQ(parent.op, ViewInterestOp::accepted);
    ASSERT_NO_FATAL_FAILURE(install(0, parent));
    const auto outside = kernel::objects().make<Item>()->handle();
    auto cleanup = scope_exit([&] { kernel::objects().destroy(outside); });
    selected.records[1].owner = outside;
    selected.request = peers[0].last_request + 1;
    ASSERT_TRUE(open_view_subscriptions(authority, {&peers[0], 1}, {&selected, 1}, {&output, 1}, {&reply, 1}, 24));
    EXPECT_EQ(reply.status, ViewInterestStatus::denied);
    EXPECT_EQ(calls(), 0);
    selected.records[1].owner = item->handle();
    selected.request = peers[0].last_request + 1;
    ASSERT_TRUE(open_view_subscriptions(authority, {&peers[0], 1}, {&selected, 1}, {&output, 1}, {&reply, 1}, 25));
    ASSERT_EQ(reply.op, ViewInterestOp::accepted);
    EXPECT_EQ(peers[0].rows.back().inventory_parent, parent.key.context.subscription);
    EXPECT_EQ(calls(), 1);
    ASSERT_NO_FATAL_FAILURE(install(0, reply));
    parent.op = ViewInterestOp::close;
    ASSERT_TRUE(control_view_subscriptions(authority, {&peers[0], 1}, {&parent, 1}, {&reply, 1}, 28));
    std::array<ViewInterestMessage, view_interest_limit> replies;
    ASSERT_TRUE(reconcile_view_subscriptions(authority, peers[0], replies, 29));
    EXPECT_EQ(replies[0].op, ViewInterestOp::resync);
    EXPECT_EQ(replies[0].key.kind, ViewKind::information_records);
    EXPECT_EQ(authority.roots[0].pins, 0u);
    release_view_subscriptions(authority, peers);
}

class ProfileRecordInvalidation : public ProfileRecords, public ::testing::WithParamInterface<int> { };
TEST_P(ProfileRecordInvalidation, ChangedOwnersGenerationsAndExpiredLeasesReleaseValues)
{
    ASSERT_NO_FATAL_FAILURE(initialize());
    const auto selected = request(0);
    ViewSnapshot output;
    ViewInterestMessage accepted;
    ASSERT_TRUE(open_view_subscriptions(authority, {&peers[0], 1}, {&selected, 1}, {&output, 1}, {&accepted, 1}, 20));
    ASSERT_EQ(accepted.op, ViewInterestOp::accepted);
    const auto mode = GetParam();
    if (mode < 5) { ASSERT_NO_FATAL_FAILURE(install(0, accepted)); }
    if (mode == 0) { ++authority.sequence; }
    if (mode == 1) {
        std::vector<ProfileRecordView> records;
        ASSERT_TRUE(kernel::runtime().profile_record_views(records, error)) << error;
        ASSERT_TRUE(register_view_information(authority, 2, {}, error, records)) << error;
    }
    if (mode == 2) { kernel::objects().destroy(root); }
    if (mode == 3) {
        kernel::services().shutdown();
        root = ObjectHandle{};
    }
    if (mode == 4) { peers[0].grant.areas.clear(); }
    if (mode == 6) { ASSERT_TRUE(receive_view_subscriptions(authority, {&peers[0], 1}, {&accepted.key, 1}, 21)); }
    std::array<ViewInterestMessage, view_interest_limit> replies;
    ASSERT_TRUE(reconcile_view_subscriptions(authority, peers[0], replies, mode < 5 ? 30 : 21 + view_transfer_lease_ms));
    EXPECT_TRUE(std::ranges::any_of(replies, [](const auto& reply) {
        return reply.op == ViewInterestOp::resync && reply.key.kind == ViewKind::information_records;
    }));
    EXPECT_EQ(authority.roots[0].pins, 0u);
    EXPECT_EQ(std::get<InformationRecordsView>(output).results[0].pages[0].integers[0], 10);
    release_view_subscriptions(authority, peers);
}
INSTANTIATE_TEST_SUITE_P(SelectedRecords, ProfileRecordInvalidation, ::testing::Range(0, 7));
} // namespace

namespace {
TEST_F(ProfileDisplays, RecordParentContextsStayAlignedAcrossGroupedProvidersAndGc)
{
    ASSERT_NO_THROW(start(record_context_test::hooks));
    auto& rt = kernel::runtime();
    auto* scope = area();
    auto* first = add(scope->creatures);
    auto* second = add(scope->creatures);
    scope->tag = kernel::strings().intern("root");
    first->tag = kernel::strings().intern("first");
    second->tag = kernel::strings().intern("second");
    const std::array requests{
        ProfileRecordSelection{root, "plain", PropsetClient::game, {10}},
        ProfileRecordSelection{first->handle(), "context", PropsetClient::toolset, {20}, root},
        ProfileRecordSelection{root, "context", PropsetClient::game, {30}},
        ProfileRecordSelection{second->handle(), "parent", PropsetClient::toolset, {40}, first->handle()},
        ProfileRecordSelection{second->handle(), "root", PropsetClient::toolset, {50}, first->handle(), first->handle()},
        ProfileRecordSelection{first->handle(), "root", PropsetClient::game, {60}, root, root}};
    Runtime::ScopedRoots roots{rt, 32};
    std::vector<ProfileRecordView> declarations;
    ASSERT_TRUE(rt.profile_record_views(declarations, error)) << error;
    EXPECT_EQ(rt.execute_script("display_test.profile", "provider_calls").value.data.ival, 0);
    std::vector<Value> sources;
    ASSERT_TRUE(rt.profile_record_sources(requests, declarations, sources, roots, error)) << error;
    EXPECT_EQ(rt.execute_script("display_test.profile", "provider_calls").value.data.ival, 1);
    EXPECT_EQ(rt.execute_script("display_test.profile", "plain_provider_calls").value.data.ival, 1);
    EXPECT_EQ(rt.execute_script("display_test.profile", "root_provider_calls").value.data.ival, 1);
    rt.gc()->collect_full();
    std::array<RecordPageSelection, 6> selections;
    std::array<RecordPage, 6> pages;
    for (size_t i = 0; i < selections.size(); ++i) {
        selections[i] = {uint32_t(i), declarations[i].fields};
        EXPECT_EQ(declarations[i].context_parameters, i == 0 ? 0 : i < 4 ? 1
                                                                         : 2);
    }
    ASSERT_TRUE(capture_record_pages(rt, sources, selections, pages, error)) << error;
    EXPECT_EQ(pages[0].strings, (std::vector<std::string>{"root", "plain"}));
    EXPECT_EQ(pages[1].strings, (std::vector<std::string>{"first", "root"}));
    EXPECT_EQ(pages[2].strings, (std::vector<std::string>{"root", "none"}));
    EXPECT_EQ(pages[3].strings, (std::vector<std::string>{"first"}));
    EXPECT_EQ(pages[4].strings, (std::vector<std::string>{"second", "first", "first"}));
    EXPECT_EQ(pages[5].strings, (std::vector<std::string>{"first", "root", "root"}));
    for (size_t i = 0; i < pages.size(); ++i) {
        EXPECT_EQ(pages[i].integers, (std::vector<int32_t>{int32_t((i + 1) * 10)}));
    }
    EXPECT_EQ(rt.type_id("nwn1.propsets.CreatureStats", false), invalid_type_id);
}

TEST_F(ProfileDisplays, RecordPreviewContextsAreAlignedOwnedAndProfileIndependent)
{
    ASSERT_NO_THROW(start(record_context_test::preview_hooks));
    auto& rt = kernel::runtime();
    auto* scope = area();
    auto* child = add(scope->stores);
    child->tag = kernel::strings().intern("child");
    const std::array rows{ProfilePreviewObject{Resource{Resref{"test"}, ResourceType::uti}, child->handle(), "present"}};
    const std::array requests{
        ProfileRecordSelection{root, "rows", PropsetClient::toolset, {}, {}, {}, {true, 1, rows, {}}},
        ProfileRecordSelection{child->handle(), "rows", PropsetClient::game, {}},
        ProfileRecordSelection{root, "summary", PropsetClient::toolset, {}, {}, {}, {true, 0, {}, {}}}};
    Runtime::ScopedRoots roots{rt, 32};
    std::vector<ProfileRecordView> declarations;
    std::vector<Value> sources;
    ASSERT_TRUE(rt.profile_record_sources(requests, declarations, sources, roots, error)) << error;
    EXPECT_EQ(rt.execute_script("display_test.profile", "provider_calls").value.data.ival, 1);
    std::array<RecordPageSelection, 3> selected;
    std::array<RecordPage, 3> pages;
    for (size_t i = 0; i < selected.size(); ++i) {
        selected[i] = {uint32_t(i), declarations[i].fields};
        EXPECT_EQ(declarations[i].context_parameters, 3);
    }
    rt.gc()->collect_full();
    ASSERT_TRUE(capture_record_pages(rt, sources, selected, pages, error)) << error;
    EXPECT_EQ(pages[0].strings, (std::vector<std::string>{"test.uti", "child", "present"}));
    EXPECT_EQ(pages[0].integers, (std::vector<int32_t>{1, 0}));
    EXPECT_EQ(pages[1].booleans, (std::vector<uint8_t>{0}));
    EXPECT_EQ(pages[2].booleans, (std::vector<uint8_t>{1}));
    const auto saved = pages;
    const auto mutation = rt.execute_script("display_test.profile", "mutate_saved");
    ASSERT_TRUE(mutation.ok()) << mutation.error_message;
    EXPECT_TRUE(mutation.value.data.bval);
    rt.gc()->collect_full();
    EXPECT_EQ(pages, saved);
    EXPECT_EQ(rows[0].diagnostic, "present");
    EXPECT_EQ(rt.type_id("nwn1.propsets.EncounterState", false), invalid_type_id);
}

TEST_F(ProfileDisplays, RecordPreviewPreflightRejectsInvalidContextsBeforeProviderExecution)
{
    ASSERT_NO_THROW(start(record_context_test::preview_hooks));
    auto& rt = kernel::runtime();
    auto* scope = area();
    const auto child = add(scope->stores)->handle();
    Runtime::ScopedRoots roots{rt, 32};
    std::vector<ProfileRecordView> declarations;
    std::vector<Value> sources;
    const ProfileRecordSelection good{root, "rows", PropsetClient::toolset, {}};
    ASSERT_TRUE(rt.profile_record_sources({&good, 1}, declarations, sources, roots, error)) << error;
    const auto previous = declarations;
    const auto pointer = sources[0].data.hptr;
    for (int mode = 0; mode < 11; ++mode) {
        std::vector<ProfilePreviewObject> rows{{Resource{Resref{"test"}, ResourceType::uti}, child, {}}};
        auto request = good;
        request.preview = {true, 1, rows, {}};
        if (mode == 0) { request.preview.prepared = false; }
        if (mode == 1) { request.preview.total = 2; }
        if (mode == 2) { request.preview.total = UINT32_MAX; }
        if (mode == 3) { ++rows[0].object.version; }
        if (mode == 4) { rows[0].object = root; }
        if (mode == 5) { rows[0].resource.type = ResourceType::invalid; }
        if (mode == 6) { rows[0].diagnostic.assign(16 * 1024 + 1, 'a'); }
        if (mode == 7) { rows[0].diagnostic = std::string{"bad\0text", 8}; }
        if (mode == 8) { rows[0].diagnostic = std::string(1, char(0xff)); }
        if (mode == 9) {
            rows.push_back(rows[0]);
            request.preview = {true, 2, rows, {}};
        }
        if (mode == 10) {
            rows.resize(17, rows[0]);
            request.preview = {true, 17, rows, {}};
        }
        EXPECT_FALSE(rt.profile_record_sources({&request, 1}, declarations, sources, roots, error)) << mode;
        EXPECT_NE(error.find("[profile/records]"), error.npos) << error;
        EXPECT_EQ(declarations, previous);
        ASSERT_EQ(sources.size(), 1u);
        EXPECT_EQ(sources[0].data.hptr, pointer);
    }
    EXPECT_EQ(rt.execute_script("display_test.profile", "provider_calls").value.data.ival, 1);
}

TEST_F(ProfileDisplays, RecordPreviewContextBudgetCountsRepeatedProviderInputs)
{
    ASSERT_NO_THROW(start(record_context_test::preview_hooks));
    auto& rt = kernel::runtime();
    auto* scope = area();
    std::array<ProfilePreviewObject, 16> children;
    for (auto& child : children) {
        child = {Resource{Resref{"test"}, ResourceType::uti}, add(scope->stores)->handle(), std::string(16 * 1024, 'a')};
    }
    std::array<ProfileRecordSelection, 16> requests;
    for (auto& request : requests) {
        request = ProfileRecordSelection{add(scope->stores)->handle(), "rows", PropsetClient::game, {}, {}, {}, {true, 16, children, {}}};
    }
    Runtime::ScopedRoots roots{rt, 32};
    std::vector<ProfileRecordView> declarations;
    std::vector<Value> sources;
    EXPECT_FALSE(rt.profile_record_sources(requests, declarations, sources, roots, error));
    EXPECT_NE(error.find("context exceeds 1 MiB"), error.npos) << error;
    EXPECT_EQ(rt.execute_script("display_test.profile", "provider_calls").value.data.ival, 0);
}

TEST_F(ProfileDisplays, RecordPreviewContextMaximumBatchKeepsUnavailableRowsAndRootedValues)
{
    ASSERT_NO_THROW(start(record_context_test::preview_hooks));
    auto& rt = kernel::runtime();
    auto* scope = area();
    std::array<ProfilePreviewObject, 16> children;
    for (size_t i = 0; i < children.size(); ++i) {
        children[i] = {Resource{Resref{"test"}, ResourceType::uti}, i % 2 ? ObjectHandle{} : add(scope->stores)->handle(), {}};
    }
    std::array<ProfileRecordSelection, 16> requests;
    for (auto& request : requests) {
        request = ProfileRecordSelection{add(scope->stores)->handle(), "rows", PropsetClient::toolset, {}, {}, {}, {true, 19, children, {}}};
    }
    Runtime::ScopedRoots roots{rt, 32};
    std::vector<ProfileRecordView> declarations;
    std::vector<Value> sources;
    ASSERT_TRUE(rt.profile_record_sources(requests, declarations, sources, roots, error)) << error;
    rt.gc()->collect_full();
    std::array<RecordPageSelection, 16> selected;
    std::array<RecordPage, 16> pages;
    for (size_t i = 0; i < selected.size(); ++i) {
        selected[i] = {uint32_t(i), declarations[i].fields};
    }
    ASSERT_TRUE(capture_record_pages(rt, sources, selected, pages, error)) << error;
    for (const auto& page : pages) {
        EXPECT_EQ(page.total, 16u);
        EXPECT_EQ(page.strings.size(), 48u);
        for (size_t i = 0; i < children.size(); ++i) {
            EXPECT_EQ(page.integers[i], 19);
            EXPECT_EQ(page.integers[16 + i], int32_t(i));
            if (i % 2) { EXPECT_EQ(page.strings[16 + i], "absent"); }
        }
    }
    EXPECT_EQ(rt.execute_script("display_test.profile", "provider_calls").value.data.ival, 1);
}

TEST_F(ProfileDisplays, RecordParentPreflightRejectsStaleForgedSelfAndRepeatedSelectionsAtomically)
{
    ASSERT_NO_THROW(start(record_context_test::hooks));
    auto& rt = kernel::runtime();
    auto* scope = area();
    const auto parent = add(scope->creatures)->handle();
    const ProfileRecordSelection good{root, "context", PropsetClient::toolset, {1}, parent};
    Runtime::ScopedRoots roots{rt, 32};
    std::vector<ProfileRecordView> declarations;
    std::vector<Value> sources;
    ASSERT_TRUE(rt.profile_record_sources({&good, 1}, declarations, sources, roots, error)) << error;
    const auto previous = declarations;
    const auto pointer = sources[0].data.hptr;
    for (int mode = 0; mode < 6; ++mode) {
        auto bad = good;
        bad.arguments = {2};
        if (mode == 0) { ++bad.parent.version; }
        if (mode == 1) { bad.parent.type = ObjectType::placeable; }
        if (mode == 2) { bad.parent = root; }
        if (mode == 3) {
            bad.parent = ObjectHandle{};
            bad.parent.version = 0;
        }
        if (mode == 4) {
            bad.parent = ObjectHandle{};
            bad.arguments = good.arguments;
        }
        if (mode == 5) {
            bad.view = "plain";
            ++bad.parent.version;
        }
        const std::array batch{good, bad};
        EXPECT_FALSE(rt.profile_record_sources(batch, declarations, sources, roots, error)) << mode;
        EXPECT_EQ(declarations, previous);
        EXPECT_EQ(sources[0].data.hptr, pointer);
        EXPECT_EQ(rt.execute_script("display_test.profile", "provider_calls").value.data.ival, 1);
        EXPECT_EQ(rt.execute_script("display_test.profile", "plain_provider_calls").value.data.ival, 0);
        EXPECT_NE(error.find("[ec]"), std::string::npos) << error;
    }
    for (int mode : {1, 2, 3}) {
        ASSERT_TRUE(rt.execute_script("display_test.profile", "set_bad", {Value::make_int(mode)}).ok());
        EXPECT_FALSE(rt.profile_record_views(declarations, error));
        EXPECT_EQ(declarations, previous);
        EXPECT_EQ(rt.execute_script("display_test.profile", "provider_calls").value.data.ival, 1);
    }
}

TEST_F(ProfileDisplays, RecordContainerRootPreflightPreservesOutputsAndNeverRunsRejectedProviders)
{
    ASSERT_NO_THROW(start(record_context_test::hooks));
    auto& rt = kernel::runtime();
    auto* scope = area();
    const auto parent = add(scope->creatures)->handle();
    const auto outer = add(scope->creatures)->handle();
    const ProfileRecordSelection good{root, "root", PropsetClient::toolset, {1}, parent, outer};
    Runtime::ScopedRoots roots{rt, 32};
    std::vector<ProfileRecordView> declarations;
    std::vector<Value> sources;
    ASSERT_TRUE(rt.profile_record_sources({&good, 1}, declarations, sources, roots, error)) << error;
    const auto previous = declarations;
    const auto pointer = sources[0].data.hptr;
    for (int mode = 0; mode < 7; ++mode) {
        SCOPED_TRACE(mode);
        auto bad = good;
        bad.arguments = {2};
        if (mode == 0) { ++bad.container_root.version; }
        if (mode == 1) { bad.container_root.type = ObjectType::placeable; }
        if (mode == 2) { bad.container_root = root; }
        if (mode == 3) {
            bad.container_root = ObjectHandle{};
            bad.container_root.version = 0;
        }
        if (mode == 4) { bad.parent = ObjectHandle{}; }
        if (mode == 5) {
            bad.container_root = parent;
            bad.arguments = good.arguments;
        }
        if (mode == 6) {
            bad.view = "plain";
            ++bad.container_root.version;
        }
        const std::array batch{good, bad};
        EXPECT_FALSE(rt.profile_record_sources(batch, declarations, sources, roots, error));
        EXPECT_EQ(declarations, previous);
        ASSERT_EQ(sources.size(), 1u);
        EXPECT_EQ(sources[0].data.hptr, pointer);
        EXPECT_EQ(rt.execute_script("display_test.profile", "root_provider_calls").value.data.ival, 1);
        EXPECT_EQ(rt.execute_script("display_test.profile", "plain_provider_calls").value.data.ival, 0);
        EXPECT_NE(error.find("[ec]"), std::string::npos) << error;
    }
}

TEST_F(ProfileRecords, RecordParentSpanMustMatchSelectedBatchBeforeProviders)
{
    ASSERT_NO_FATAL_FAILURE(initialize(record_context_test::hooks));
    auto selected = request(0);
    selected.records = {{root, 1, 2, {1}}, {root, 2, 2, {2}}};
    InformationRecordsView output;
    output.context.world = 999;
    const std::array<ObjectHandle, 1> invalid_size{};
    EXPECT_FALSE(capture_workspace_information_records(authority.propset_bindings.manifest(), selected, {123, 2, 7}, output, error, invalid_size));
    EXPECT_EQ(output.context.world, 999u);
    EXPECT_EQ(calls(), 0);
    const std::array<ObjectHandle, 2> context_parents{};
    EXPECT_FALSE(capture_workspace_information_records(authority.propset_bindings.manifest(), selected, {123, 2, 7}, output, error, context_parents, invalid_size));
    EXPECT_FALSE(capture_workspace_information_records(authority.propset_bindings.manifest(), selected, {123, 2, 7}, output, error, {}, context_parents));
    EXPECT_EQ(output.context.world, 999u);
    EXPECT_EQ(calls(), 0);
    ASSERT_TRUE(capture_workspace_information_records(authority.propset_bindings.manifest(), selected, {123, 2, 7}, output, error)) << error;
    EXPECT_EQ(output.results[0].pages[0].strings.back(), "none");
    EXPECT_EQ(output.results[1].pages[0].strings.back(), "none");
    release_view_subscriptions(authority, peers);
}

TEST_F(ProfileRecords, InventoryParentContextsAdmitOnlyInstalledPeersAndRetireOnSourceChange)
{
    ASSERT_NO_FATAL_FAILURE(initialize(record_context_test::hooks));
    const auto source = authority.roots[0].source;
    ASSERT_TRUE(unregister_view_roots(authority, {&root, 1}, error)) << error;
    auto* scope = kernel::objects().get<Area>(root);
    ASSERT_NE(scope, nullptr);
    auto* box = add(scope->placeables);
    box->tag = kernel::strings().intern("container");
    kernel::objects().components().get_or_create_visual(box->handle());
    auto* item = kernel::objects().make<Item>();
    item->tag = kernel::strings().intern("member");
    box->inventory() = Inventory{1, 10, 10, box};
    box->inventory().items.push_back({false, 0, 0, item->handle()});
    ASSERT_TRUE(kernel::objects().components().set_item_layout(item->handle(), 1, 1));
    ASSERT_TRUE(register_view_roots(authority, {&source, 1}, error)) << error;
    const auto object_count = kernel::objects().object_count();
    std::array<ViewInterestMessage, 2> installed_pages, accepted;
    std::array<ViewSnapshot, 2> values;
    for (size_t i = 0; i < peers.size(); ++i) {
        auto selected = request(i);
        selected.records = {{item->handle(), 1, 2, {1}}, {box->handle(), 1, 2, {2}}};
        ViewInterestMessage reply;
        ASSERT_TRUE(open_view_subscriptions(authority, {&peers[i], 1}, {&selected, 1}, {&values[i], 1}, {&reply, 1}, 20));
        EXPECT_EQ(reply.status, ViewInterestStatus::denied);
        EXPECT_EQ(calls(), int(i)); // The other peer's page cannot supply context.
        peers[i].grant.capabilities |= read_inventory_views;
        ViewInterestMessage page{ViewInterestOp::open, {ViewKind::inventory_pages, {123, 0, 0}}, peers[i].last_request + 1, root};
        page.source_sequence = authority.sequence;
        page.inventory_pages = {{box->handle(), 0}};
        ASSERT_TRUE(open_view_subscriptions(authority, {&peers[i], 1}, {&page, 1}, {&values[i], 1}, {&installed_pages[i], 1}, 21));
        ASSERT_EQ(installed_pages[i].op, ViewInterestOp::accepted);
        ASSERT_TRUE(receive_view_subscriptions(authority, {&peers[i], 1}, {&installed_pages[i].key, 1}, 22));
        selected.request = peers[i].last_request + 1;
        ASSERT_TRUE(open_view_subscriptions(authority, {&peers[i], 1}, {&selected, 1}, {&values[i], 1}, {&reply, 1}, 23));
        EXPECT_EQ(reply.status, ViewInterestStatus::denied);
        ASSERT_NO_FATAL_FAILURE(install(i, installed_pages[i]));
        selected.request = peers[i].last_request + 1;
        ASSERT_TRUE(open_view_subscriptions(authority, {&peers[i], 1}, {&selected, 1}, {&values[i], 1}, {&accepted[i], 1}, 26));
        ASSERT_EQ(accepted[i].op, ViewInterestOp::accepted);
        const auto& records = std::get<InformationRecordsView>(values[i]);
        EXPECT_EQ(records.results[0].pages[0].strings, (std::vector<std::string>{"member", "container"}));
        EXPECT_EQ(records.results[1].pages[0].strings, (std::vector<std::string>{"container", "none"}));
        EXPECT_EQ(calls(), int(i + 1));
        ASSERT_NO_FATAL_FAILURE(install(i, accepted[i]));
    }
    EXPECT_EQ(kernel::objects().object_count(), object_count);
    auto close = installed_pages[0];
    close.op = ViewInterestOp::close;
    ViewInterestMessage closed;
    ASSERT_TRUE(control_view_subscriptions(authority, {&peers[0], 1}, {&close, 1}, {&closed, 1}, 30));
    std::array<ViewInterestMessage, view_interest_limit> resync;
    ASSERT_TRUE(reconcile_view_subscriptions(authority, peers[0], resync, 31));
    EXPECT_EQ(resync[0].key, accepted[0].key);
    EXPECT_EQ(peers[1].rows.size(), 3u);
    ++authority.sequence;
    ASSERT_TRUE(reconcile_view_subscriptions(authority, peers[1], resync, 32));
    EXPECT_TRUE(std::ranges::any_of(resync, [&](const auto& row) { return row.op == ViewInterestOp::resync && row.key == accepted[1].key; }));
    EXPECT_EQ(authority.roots[0].pins, 0u);
    release_view_subscriptions(authority, peers);
}

class ProfileRecordRoots : public ProfileRecords, public ::testing::WithParamInterface<bool> { };
TEST_P(ProfileRecordRoots, NestedRecordRootsUseInstalledMembershipAndRejectBrokenAncestorChains)
{
    const auto hooks = std::string{record_context_test::hooks} + R"(
from core.object_list import { Row, Page };
var stock_member: object;
fn set_stock_member(value: object) { stock_member = value; }
fn project_object_lists(objects: array!(object), surfaces: array!(int), languages: array!(int),
    first: array!(int), counts: array!(int)): array!(Page) {
    var result: array!(Page) = {};
    for (var owner in objects) {
        var row = Row {member = stock_member, cell0 = "bag", cell1 = "", cell2 = "", cell3 = ""};
        A.push(result, Page {total = 1, rows = {row}});
    }
    return result;
}
)";
    ASSERT_NO_FATAL_FAILURE(initialize(hooks));
    const auto source = authority.roots[0].source;
    ASSERT_TRUE(unregister_view_roots(authority, {&root, 1}, error)) << error;
    auto& objects = kernel::objects();
    auto* scope = objects.get<Area>(root);
    auto* store = GetParam() ? add(scope->stores) : nullptr;
    auto* box = store ? nullptr : add(scope->placeables);
    const auto outer = store ? store->handle() : box->handle();
    auto* bag = objects.make<Item>();
    auto* inner = objects.make<Item>();
    auto* item = objects.make<Item>();
    objects.get_object_base(outer)->tag = kernel::strings().intern("outer");
    bag->tag = kernel::strings().intern("bag");
    inner->tag = kernel::strings().intern("inner");
    item->tag = kernel::strings().intern("item");
    objects.components().get_or_create_visual(outer);
    if (store) {
        store->inventory().miscellaneous.items.push_back({false, 0, 0, bag->handle()});
        ASSERT_TRUE(kernel::runtime().execute_script("display_test.profile", "set_stock_member", {Value::make_object(bag->handle())}).ok());
    } else {
        box->inventory() = Inventory{1, 10, 10, box};
        box->inventory().items.push_back({false, 0, 0, bag->handle()});
    }
    bag->inventory() = Inventory{1, 10, 10, bag};
    bag->inventory().items.push_back({false, 0, 0, inner->handle()});
    inner->inventory() = Inventory{1, 10, 10, inner};
    inner->inventory().items.push_back({false, 0, 0, item->handle()});
    for (const auto* value : {bag, inner, item}) {
        ASSERT_TRUE(objects.components().set_item_layout(value->handle(), 1, 1));
    }
    ASSERT_TRUE(register_view_roots(authority, {&source, 1}, error)) << error;
    auto& peer = peers[0];
    peer.grant.capabilities |= read_inventory_views | read_list_views;
    const auto& views = authority.propset_bindings.manifest().views;
    const auto found = std::ranges::find(views, "root", &PropsetInformationView::name);
    ASSERT_NE(found, views.end());
    const auto view = static_cast<uint32_t>(found - views.begin() + 1);
    const std::array chain{outer, bag->handle(), inner->handle(), item->handle()};
    const std::array names{"outer", "bag", "inner", "item"};
    const auto object_count = objects.object_count();
    std::array<ViewInterestMessage, 3> pages{}, records{};
    ViewSnapshot output;
    for (size_t depth = 0; depth < pages.size(); ++depth) {
        SCOPED_TRACE(depth);
        ViewInterestMessage page{ViewInterestOp::open, {store && !depth ? ViewKind::lists : ViewKind::inventory_pages, {123, 0, 0}}, peer.last_request + 1, root};
        page.source_sequence = authority.sequence;
        if (page.key.kind == ViewKind::lists) {
            page.lists = {{chain[depth]}};
        } else {
            page.inventory_pages = {{chain[depth], 0}};
        }
        ASSERT_TRUE(open_view_subscriptions(authority, {&peer, 1}, {&page, 1}, {&output, 1}, {&pages[depth], 1}, 20));
        ASSERT_EQ(pages[depth].op, ViewInterestOp::accepted);
        ASSERT_NO_FATAL_FAILURE(install(0, pages[depth]));
        auto selected = request(0);
        selected.records = {{chain[depth + 1], view, 2, {1}}, {outer, view, 2, {2}}};
        ASSERT_TRUE(open_view_subscriptions(authority, {&peer, 1}, {&selected, 1}, {&output, 1}, {&records[depth], 1}, 25));
        ASSERT_EQ(records[depth].op, ViewInterestOp::accepted);
        const auto& rows = std::get<InformationRecordsView>(output).results;
        EXPECT_EQ(rows[0].pages[0].strings, (std::vector<std::string>{names[depth + 1], names[depth], "outer"}));
        EXPECT_EQ(rows[1].pages[0].strings, (std::vector<std::string>{"outer", "none", "none"}));
        ASSERT_NO_FATAL_FAILURE(install(0, records[depth]));
    }
    const auto previous = std::get<InformationRecordsView>(output);
    const auto saved_rows = peer.rows;
    const auto next_subscription = peer.next_subscription;
    for (int mode = 0; mode < 6; ++mode) {
        SCOPED_TRACE(mode);
        const auto page_row = [&](size_t depth) -> ViewSubscription& {
            return *std::ranges::find(peer.rows, pages[depth].key.context.subscription,
                [](const auto& row) { return row.accepted.key.context.subscription; });
        };
        if (mode == 0) { page_row(1).inventory_members.clear(); }
        if (mode == 1) { page_row(2).inventory_parent = 0; }
        if (mode == 2) { page_row(2).inventory_parent = pages[2].key.context.subscription; }
        if (mode == 3) { page_row(1).inventory_members[0].parent = item->handle(); }
        if (mode == 4) { page_row(0).inventory_members[0].parent = inner->handle(); }
        if (mode == 5) { page_row(1).root = 1; }
        auto selected = request(0);
        selected.records = {{item->handle(), view, 2, {3}}};
        ViewInterestMessage rejected;
        ASSERT_TRUE(open_view_subscriptions(authority, {&peer, 1}, {&selected, 1}, {&output, 1}, {&rejected, 1}, 30));
        EXPECT_EQ(rejected.op, ViewInterestOp::rejected);
        EXPECT_EQ(std::get<InformationRecordsView>(output), previous);
        EXPECT_EQ(peer.next_subscription, next_subscription);
        EXPECT_EQ(kernel::runtime().execute_script("display_test.profile", "root_provider_calls").value.data.ival, 3);
        peer.rows = saved_rows;
    }
    auto close = pages[0];
    close.op = ViewInterestOp::close;
    ViewInterestMessage closed;
    ASSERT_TRUE(control_view_subscriptions(authority, {&peer, 1}, {&close, 1}, {&closed, 1}, 31));
    std::array<ViewInterestMessage, view_interest_limit> replies;
    ASSERT_TRUE(reconcile_view_subscriptions(authority, peer, replies, 32));
    EXPECT_EQ(peer.rows.size(), 1u); // Only connection metadata remains.
    EXPECT_EQ(authority.roots[0].pins, 0u);
    EXPECT_EQ(objects.object_count(), object_count);
    EXPECT_EQ(kernel::runtime().type_id("nwn1.propsets.ItemStats", false), invalid_type_id);
    release_view_subscriptions(authority, peers);
}
INSTANTIATE_TEST_SUITE_P(InstalledContainerSources, ProfileRecordRoots, ::testing::Bool());

TEST_F(ProfileRecords, InventoryParentsDeduplicateRepeatedEquipmentAndRejectConflictingOwners)
{
    ASSERT_NO_FATAL_FAILURE(initialize(record_context_test::hooks));
    const auto source = authority.roots[0].source;
    ASSERT_TRUE(unregister_view_roots(authority, {&root, 1}, error)) << error;
    auto* scope = kernel::objects().get<Area>(root);
    auto* first = add(scope->creatures);
    auto* second = add(scope->creatures);
    auto* item = kernel::objects().make<Item>();
    for (auto* creature : {first, second}) {
        kernel::objects().components().get_or_create_visual(creature->handle())->appearance = 0;
        creature->inventory() = Inventory{2, 10, 10, creature};
        creature->equipment.equips[0] = item->handle();
    }
    auto cleanup = scope_exit([&] { second->equipment.equips[0] = {}; });
    ASSERT_TRUE(register_view_roots(authority, {&source, 1}, error)) << error;
    peers[0].grant.capabilities |= read_inventory_views;
    ViewInterestMessage page{ViewInterestOp::open, {ViewKind::inventory_pages, {123, 0, 0}}, peers[0].last_request + 1, root};
    page.source_sequence = authority.sequence;
    page.inventory_pages = {{first->handle(), 0}, {first->handle(), 1}};
    ViewSnapshot output;
    ViewInterestMessage accepted;
    ASSERT_TRUE(open_view_subscriptions(authority, {&peers[0], 1}, {&page, 1}, {&output, 1}, {&accepted, 1}, 20));
    ASSERT_EQ(accepted.op, ViewInterestOp::accepted);
    EXPECT_EQ(peers[0].rows.back().inventory_members, (std::vector<ViewInventoryMember>{{item->handle(), first->handle()}}));
    ASSERT_NO_FATAL_FAILURE(install(0, accepted));
    const auto previous = std::get<InventoryPageSnapshot>(output);
    const auto rows = peers[0].rows.size();
    const auto next = peers[0].next_subscription;
    page.request = peers[0].last_request + 1;
    page.inventory_pages[1] = {second->handle(), 0};
    ViewInterestMessage rejected;
    ASSERT_TRUE(open_view_subscriptions(authority, {&peers[0], 1}, {&page, 1}, {&output, 1}, {&rejected, 1}, 25));
    EXPECT_EQ(rejected.op, ViewInterestOp::rejected);
    EXPECT_EQ(rejected.status, ViewInterestStatus::unavailable);
    EXPECT_EQ(std::get<InventoryPageSnapshot>(output), previous);
    EXPECT_EQ(peers[0].rows.size(), rows);
    EXPECT_EQ(peers[0].next_subscription, next);
    EXPECT_EQ(authority.roots[0].pins, 1u);
    EXPECT_EQ(calls(), 0);
    release_view_subscriptions(authority, peers);
}
} // namespace

namespace {
TEST_F(ProfileDisplays, ReflectedRecordFieldsCacheCapturesAndRefreshAtomically)
{
    constexpr auto hooks = R"(
import core.replication as R;
import core.array as A;
type Row { key: int; label: string; };
var declarations = 0;
var bad = false;
fn declaration_calls(): int { return declarations; }
fn set_bad(value: bool) { bad = value; }
fn information_records(): array!(R.Records) {
    declarations += 1;
    if (bad) { return {R.records("all", "rows", {"missing"})}; }
    return {R.records("all", "rows"), R.records("subset", "rows", {"label"})};
}
fn rows(objects: array!(object), arguments: array!(array!(int))): array!(array!(Row)) {
    var result: array!(array!(Row)) = {};
    for (var object in objects) {
        var values: array!(Row) = {Row {key = 7, label = "value"}};
        A.push(result, values);
    }
    return result;
}
)";
    for (int generation = 0; generation < 2; ++generation) {
        if (generation) {
            kernel::services().shutdown();
            root = ObjectHandle{};
        }
        ASSERT_NO_THROW(start(hooks));
        auto& runtime = kernel::runtime();
        const auto calls = [&] { return runtime.execute_script("display_test.profile", "declaration_calls").value.data.ival; };
        std::vector<ProfileRecordView> declared;
        ASSERT_TRUE(runtime.profile_record_views(declared, error)) << error;
        ASSERT_EQ(declared.size(), 2u);
        EXPECT_EQ(declared[0].fields, (std::vector<uint32_t>{0, 1}));
        EXPECT_EQ(declared[1].fields, (std::vector<uint32_t>{1}));
        EXPECT_EQ(calls(), 1);
        const auto prior = declared;
        const ProfileRecordSelection selected{area()->handle(), "all", PropsetClient::game, {}};
        Runtime::ScopedRoots roots{runtime, 4};
        std::vector<ProfileRecordView> exports;
        std::vector<Value> sources;
        for (int capture = 0; capture < 2; ++capture) {
            ASSERT_TRUE(runtime.profile_record_sources({&selected, 1}, exports, sources, roots, error)) << error;
            EXPECT_EQ(exports[0].fields, prior[0].fields);
        }
        EXPECT_EQ(calls(), 1); // Captures do not re-execute declaration metadata.
        ASSERT_TRUE(runtime.execute_script("display_test.profile", "set_bad", {Value::make_bool(true)}).ok());
        EXPECT_FALSE(runtime.profile_record_views(declared, error));
        EXPECT_EQ(declared, prior);
        ASSERT_TRUE(runtime.profile_record_sources({&selected, 1}, exports, sources, roots, error)) << error;
        EXPECT_EQ(calls(), 2); // Failed explicit refresh retained the valid cache.
        EXPECT_EQ(exports[0].fields, prior[0].fields);
        runtime.gc()->collect_full();
        ASSERT_TRUE(runtime.execute_script("display_test.profile", "set_bad", {Value::make_bool(false)}).ok());
        ASSERT_TRUE(runtime.profile_record_views(declared, error)) << error;
        EXPECT_EQ(calls(), 3);
        EXPECT_EQ(declared, prior);
    }
}
TEST_F(ProfileDisplays, TileDeclarationsComeFromTheSelectedProfileAndRejectMalformedRows)
{
    start(R"(
import core.replication as R;
import core.array as A;
var bad = 0;
fn set_bad(value: int) { bad = value; }
fn tile_assignments(): array!(R.TileAssignment) {
    var field = "elevation";
    var storage = R.tile_height;
    if (bad == 1) { field = ""; }
    if (bad == 2) { storage = 99; }
    var rows: array!(R.TileAssignment) = {R.tile_assignment("other.Grid", field, storage)};
    if (bad == 3) {
        for (var i = 0; i < 11; i += 1) { A.push(rows, rows[0]); }
    }
    return rows;
}
)");
    std::vector<smalls::TileFieldDefinition> declarations;
    auto& runtime = kernel::runtime();
    ASSERT_TRUE(runtime.profile_tile_assignments(declarations, error)) << error;
    ASSERT_EQ(declarations.size(), 1u);
    EXPECT_EQ(declarations[0].schema, "other.Grid");
    EXPECT_EQ(declarations[0].field, "elevation");
    EXPECT_EQ(declarations[0].storage, AreaTileField::height);
    EXPECT_FALSE(declarations[0].domain);
    for (int mode = 1; mode <= 3; ++mode) {
        ASSERT_TRUE(runtime.execute_script("display_test.profile", "set_bad", {smalls::Value::make_int(mode)}).ok());
        EXPECT_FALSE(runtime.profile_tile_assignments(declarations, error));
        ASSERT_EQ(declarations.size(), 1u);
        EXPECT_EQ(declarations[0].field, "elevation");
    }
}

TEST_F(ProfileDisplays, TileDeclarationsMissingHookExposeNoNativeDefaults)
{
    start("");
    std::vector<smalls::TileFieldDefinition> declarations(1);
    ASSERT_TRUE(kernel::runtime().profile_tile_assignments(declarations, error)) << error;
    EXPECT_TRUE(declarations.empty());
}

TEST_F(ProfileDisplays, TileDeclarationWrongSignatureFailsBootstrap)
{
    EXPECT_THROW(start("fn tile_assignments(): int { return 0; }"), std::runtime_error);
}

TEST_F(ProfileDisplays, TileValidationUsesSelectedProfileWithoutWritingNativeRows)
{
    start(R"(
import core.replication as R;
var calls = 0;
var fail = false;
fn fail_validation() { fail = true; }
fn validation_calls(): int { return calls; }
fn validate_tile_rows(owners: array!(object), cells: array!(int), before: array!(int), after: array!(int)): R.Validation {
    calls += 1;
    if (fail) { var outside = cells[100000]; }
    if (cells[0] != 0 || before[1] != 0) { return R.validation(R.validation_rejected, "bad input packing"); }
    if (after[1] > 7) { return R.validation(R.validation_rejected, "custom elevation domain"); }
    return R.validation();
}
)");
    auto* target = area();
    auto& runtime = kernel::runtime();
    const auto calls = [&] { return runtime.execute_script("display_test.profile", "validation_calls").value.data.ival; };
    std::array rows{AreaTileFieldRow{target->handle(), 0, target->tiles[0], target->tiles[0]}};
    rows[0].after.height = 7;
    auto outcome = smalls::ProfileValidationStatus::unavailable;
    ASSERT_TRUE(runtime.profile_validate_tile_rows(rows, error, &outcome)) << error;
    EXPECT_EQ(outcome, smalls::ProfileValidationStatus::accepted);
    EXPECT_EQ(calls(), 1);
    EXPECT_EQ(target->tiles[0].height, 0);
    rows[0].after.height = 8;
    EXPECT_FALSE(runtime.profile_validate_tile_rows(rows, error, &outcome));
    EXPECT_EQ(outcome, smalls::ProfileValidationStatus::rejected);
    EXPECT_NE(error.find("custom elevation domain"), error.npos);
    EXPECT_EQ(calls(), 2);
    EXPECT_EQ(target->tiles[0].height, 0);
    rows[0].before.height = 1;
    EXPECT_FALSE(runtime.profile_validate_tile_rows(rows, error, &outcome));
    EXPECT_EQ(outcome, smalls::ProfileValidationStatus::conflict);
    EXPECT_NE(error.find("source changed"), error.npos);
    rows[0].before.height = 0;
    const std::array repeated{rows[0], rows[0]};
    EXPECT_FALSE(runtime.profile_validate_tile_rows(repeated, error));
    rows[0].tile = 1;
    EXPECT_FALSE(runtime.profile_validate_tile_rows(rows, error));
    EXPECT_EQ(calls(), 2); // Bad native inputs never invoke policy.
    EXPECT_TRUE(runtime.profile_validate_tile_rows({}, error));
    EXPECT_EQ(calls(), 2);
    rows[0].tile = 0;
    rows[0].after.height = 7;
    runtime.gc()->collect_full();
    ASSERT_TRUE(runtime.execute_script("display_test.profile", "fail_validation").ok());
    EXPECT_FALSE(runtime.profile_validate_tile_rows(rows, error, &outcome));
    EXPECT_EQ(outcome, smalls::ProfileValidationStatus::unavailable);
    EXPECT_FALSE(error.empty());
    EXPECT_EQ(calls(), 3);
    EXPECT_EQ(target->tiles[0].height, 0);
}

TEST_F(ProfileDisplays, TileInsertionValidationMissingHookRejects)
{
    start("");
    auto* target = area();
    const std::array objects{target->handle()};
    auto status = smalls::ProfileValidationStatus::accepted;
    EXPECT_FALSE(kernel::runtime().profile_validate_area_insertions(target->handle(), objects, {}, error, &status));
    EXPECT_EQ(status, smalls::ProfileValidationStatus::unavailable);
    EXPECT_NE(error.find("does not provide insertion validation"), error.npos);
}

TEST_F(ProfileDisplays, TileInsertionValidationWrongSignatureFailsBootstrap)
{
    EXPECT_THROW(start("fn validate_area_insertions(): int { return 0; }"), std::runtime_error);
}

TEST_F(ProfileDisplays, TileValidationMissingHookRejects)
{
    start("");
    auto* target = area();
    const std::array rows{AreaTileFieldRow{target->handle(), 0, target->tiles[0], target->tiles[0]}};
    auto outcome = smalls::ProfileValidationStatus::accepted;
    EXPECT_FALSE(kernel::runtime().profile_validate_tile_rows(rows, error, &outcome));
    EXPECT_EQ(outcome, smalls::ProfileValidationStatus::unavailable);
    EXPECT_NE(error.find("does not provide tile validation"), error.npos);
}

TEST_F(ProfileDisplays, TileValidationPacksEveryFieldAcrossCells)
{
    start(R"(
import core.replication as R;
import core.array as A;
fn validate_tile_rows(owners: array!(object), cells: array!(int), before: array!(int), after: array!(int)): R.Validation {
    if (A.len(owners) != 2 || A.len(cells) != 2 || A.len(before) != 22 || A.len(after) != 22) { return R.validation(R.validation_rejected, "bad lengths"); }
    if (owners[0] != owners[1] || cells[0] != 0 || cells[1] != 1) { return R.validation(R.validation_rejected, "bad targets"); }
    if (before[10] != 0 || after[10] != 5 || before[21] != 6 || after[21] != 0) { return R.validation(R.validation_rejected, "bad liquid column"); }
    for (var i = 0; i < 20; i += 1) {
        var index = i + i / 10;
        if (before[index] != i + 10 + (i / 10) * 10 || after[index] != before[index] + 10) { return R.validation(R.validation_rejected, "bad columns"); }
    }
    return R.validation();
}
)");
    auto* target = area();
    target->width = 2;
    target->tiles = {{10, 11, 12, 13, 14, 15, 16, 17, 18, 19}, {30, 31, 32, 33, 34, 35, 36, 37, 38, 39, 6}};
    const std::array rows{
        AreaTileFieldRow{target->handle(), 0, target->tiles[0], {20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 5}},
        AreaTileFieldRow{target->handle(), 1, target->tiles[1], {40, 41, 42, 43, 44, 45, 46, 47, 48, 49}}};
    ASSERT_TRUE(kernel::runtime().profile_validate_tile_rows(rows, error)) << error;
    EXPECT_EQ(target->tiles[0], rows[0].before);
    EXPECT_EQ(target->tiles[1], rows[1].before);
    const std::array removed{target->handle()};
    EXPECT_FALSE(kernel::runtime().profile_validate_tile_rows(rows, error, nullptr, removed));
    EXPECT_NE(error.find("does not accept tile removal context"), std::string::npos);
}

TEST_F(ProfileDisplays, TileValidationReceivesBoundedRemovalContext)
{
    start(R"(
import core.replication as R;
import core.array as A;
fn validate_tile_rows(owners: array!(object), cells: array!(int), before: array!(int), after: array!(int), removed: array!(object)): R.Validation {
    if (A.len(removed) != 1 || removed[0] != owners[0]) { return R.validation(R.validation_rejected, "bad removal context"); }
    return R.validation();
}
)");
    auto* target = area();
    const std::array rows{AreaTileFieldRow{target->handle(), 0, target->tiles[0], target->tiles[0]}};
    const std::array removed{target->handle()};
    ASSERT_TRUE(kernel::runtime().profile_validate_tile_rows(rows, error, nullptr, removed)) << error;
    const std::vector<ObjectHandle> oversized(129, target->handle());
    EXPECT_FALSE(kernel::runtime().profile_validate_tile_rows(rows, error, nullptr, oversized));
    EXPECT_NE(error.find("removal limit"), error.npos);
    const std::array repeated{target->handle(), target->handle()};
    EXPECT_FALSE(kernel::runtime().profile_validate_tile_rows(rows, error, nullptr, repeated));
    const std::array stale{ObjectHandle{}};
    EXPECT_FALSE(kernel::runtime().profile_validate_tile_rows(rows, error, nullptr, stale));
    EXPECT_FALSE(kernel::runtime().profile_validate_tile_rows({}, error, nullptr, removed));
}

TEST_F(ProfileDisplays, TileValidationBudgetsRejectBeforePolicy)
{
    start(R"(
import core.replication as R;
var calls = 0;
fn validation_calls(): int { return calls; }
fn validate_tile_rows(owners: array!(object), cells: array!(int), before: array!(int), after: array!(int)): R.Validation {
    calls += 1;
    return R.validation();
}
)");
    std::vector<AreaTileFieldRow> rows;
    for (size_t i = 0; i <= area_tile_field_owners_limit; ++i) {
        auto* target = area();
        rows.push_back({target->handle(), 0, target->tiles[0], target->tiles[0]});
    }
    auto& runtime = kernel::runtime();
    ASSERT_TRUE(runtime.profile_validate_tile_rows(std::span{rows}.first(area_tile_field_owners_limit), error)) << error;
    EXPECT_FALSE(runtime.profile_validate_tile_rows(rows, error));
    EXPECT_NE(error.find("owner limit"), error.npos);
    rows.resize(area_tile_fields_limit + 1);
    EXPECT_FALSE(runtime.profile_validate_tile_rows(rows, error));
    EXPECT_NE(error.find("row limit"), error.npos);
    EXPECT_EQ(runtime.execute_script("display_test.profile", "validation_calls").value.data.ival, 1);
}

TEST_F(ProfileDisplays, TileValidationWrongSignatureFailsBootstrap)
{
    EXPECT_THROW(start("fn validate_tile_rows(owners: array!(object), cells: array!(int), before: array!(int), after: array!(int)): string { return \"\"; }"), std::runtime_error);
}

TEST_F(ProfileDisplays, TileValidationStatusesAreTypedAndMalformedOutcomesAreUnavailable)
{
    start(R"(
import core.replication as R;
import core.string as S;
var mode = 0;
fn set_mode(value: int) { mode = value; }
fn validate_tile_rows(owners: array!(object), cells: array!(int), before: array!(int), after: array!(int)): R.Validation {
    if (mode == 0) { return R.validation(); }
    if (mode < 4) { return R.validation(mode, "same diagnostic for distinct statuses"); }
    if (mode == 4) { return R.validation(99, "unknown"); }
    if (mode == 5) { return R.validation(R.validation_accepted, "not empty"); }
    if (mode == 6) { return R.validation(R.validation_rejected); }
    return R.validation(R.validation_rejected, S.pad_left("", 16385, "x"));
}
)");
    auto* target = area();
    const std::array rows{AreaTileFieldRow{target->handle(), 0, target->tiles[0], target->tiles[0]}};
    auto& runtime = kernel::runtime();
    for (int mode = 0; mode < 8; ++mode) {
        SCOPED_TRACE(mode);
        ASSERT_TRUE(runtime.execute_script("display_test.profile", "set_mode", {smalls::Value::make_int(mode)}).ok());
        auto outcome = smalls::ProfileValidationStatus::accepted;
        EXPECT_EQ(runtime.profile_validate_tile_rows(rows, error, &outcome), mode == 0);
        EXPECT_EQ(outcome, mode < 4 ? static_cast<smalls::ProfileValidationStatus>(mode) : smalls::ProfileValidationStatus::unavailable);
        EXPECT_EQ(error.empty(), mode == 0);
    }
}

} // namespace

TEST_F(ProfileDisplays, DuplicatePreparationUsesSelectedPolicyAndRejectsInvalidBatches)
{
    start(R"(
import core.replication as R;
var calls = 0;
fn validation_calls(): int { return calls; }
fn prepare_area_duplicates(_area: object, _sources: array!(object), _copies: array!(object)): R.Validation {
    calls += 1;
    return R.validation(R.validation_rejected, "profile duplicate policy");
}
)");
    auto* target = area();
    const std::array sources{add(target->items)->handle()};
    auto* copy = kernel::objects().make<Item>();
    ASSERT_TRUE(kernel::objects().components().set_area(copy->handle(), object_invalid));
    const std::array copies{copy->handle()};
    auto& runtime = kernel::runtime();
    const auto calls = [&] { return runtime.execute_script("display_test.profile", "validation_calls").value.data.ival; };
    auto outcome = smalls::ProfileValidationStatus::unavailable;
    EXPECT_FALSE(runtime.profile_prepare_area_duplicates(root, sources, copies, error, &outcome));
    EXPECT_EQ(outcome, smalls::ProfileValidationStatus::rejected);
    EXPECT_NE(error.find("profile duplicate policy"), error.npos);
    EXPECT_EQ(calls(), 1);
    EXPECT_FALSE(runtime.profile_prepare_area_duplicates(root, sources, {}, error));
    EXPECT_FALSE(runtime.profile_prepare_area_duplicates(root, sources, sources, error));
    const std::array repeated_sources{sources[0], sources[0]};
    const std::array repeated_copies{copies[0], copies[0]};
    EXPECT_FALSE(runtime.profile_prepare_area_duplicates(root, repeated_sources, repeated_copies, error));
    const std::vector<ObjectHandle> oversized(129, sources[0]);
    EXPECT_FALSE(runtime.profile_prepare_area_duplicates(root, oversized, oversized, error));
    ASSERT_TRUE(kernel::objects().components().set_area(copy->handle(), root.id));
    EXPECT_FALSE(runtime.profile_prepare_area_duplicates(root, sources, copies, error));
    ASSERT_TRUE(kernel::objects().components().set_area(copy->handle(), object_invalid));
    auto stale = copies;
    ++stale[0].version;
    EXPECT_FALSE(runtime.profile_prepare_area_duplicates(root, sources, stale, error));
    const std::array wrong_types{root};
    EXPECT_FALSE(runtime.profile_prepare_area_duplicates(root, sources, wrong_types, error));
    EXPECT_TRUE(runtime.profile_prepare_area_duplicates(root, {}, {}, error));
    EXPECT_EQ(calls(), 1);
    kernel::objects().destroy(copy->handle());
}

TEST_F(ProfileDisplays, DuplicatePreparationMissingHookRejects)
{
    start("");
    auto* target = area();
    const std::array sources{add(target->items)->handle()};
    auto* copy = kernel::objects().make<Item>();
    ASSERT_TRUE(kernel::objects().components().set_area(copy->handle(), object_invalid));
    const std::array copies{copy->handle()};
    EXPECT_FALSE(kernel::runtime().profile_prepare_area_duplicates(root, sources, copies, error));
    EXPECT_NE(error.find("does not provide duplicate preparation"), error.npos);
    kernel::objects().destroy(copy->handle());
}

TEST_F(ProfileDisplays, DuplicatePreparationWrongSignatureFailsBootstrap)
{
    EXPECT_THROW(start("fn prepare_area_duplicates(): int { return 0; }"), std::runtime_error);
}

TEST_F(ProfileDisplays, PlacementPreparationUsesSelectedPolicyAndPreflightsEveryPose)
{
    start(R"(
import core.replication as R;
var calls = 0;
fn validation_calls(): int { return calls; }
fn prepare_area_placements(_area: object, owners: array!(object), poses: array!(float)): R.Validation {
    calls += 1;
    if (poses[0] != 2.0 || poses[1] != 3.0 || poses[3] != 1.0 || poses[6] != 2.0) {
        return R.validation(R.validation_unavailable, "incorrect pose columns");
    }
    return R.validation(R.validation_rejected, "profile placement policy");
}
)");
    area();
    auto* copy = kernel::objects().make<Item>();
    ASSERT_TRUE(kernel::objects().components().set_area(copy->handle(), object_invalid));
    ObjectSpatialState pose{.owner = copy->handle(), .area = root.id, .position = {2, 3, 0}, .orientation = {1, 0, 0}, .scale = {2, 2, 2}};
    auto& runtime = kernel::runtime();
    auto outcome = smalls::ProfileValidationStatus::accepted;
    EXPECT_FALSE(runtime.profile_prepare_area_placements(root, {&pose, 1}, error, &outcome));
    EXPECT_EQ(outcome, smalls::ProfileValidationStatus::rejected);
    EXPECT_NE(error.find("profile placement policy"), error.npos);
    const std::array repeated{pose, pose};
    EXPECT_FALSE(runtime.profile_prepare_area_placements(root, repeated, error));
    pose.scale.x = 0;
    EXPECT_FALSE(runtime.profile_prepare_area_placements(root, {&pose, 1}, error));
    pose.scale.x = 2;
    ++pose.owner.version;
    EXPECT_FALSE(runtime.profile_prepare_area_placements(root, {&pose, 1}, error));
    --pose.owner.version;
    ASSERT_TRUE(kernel::objects().components().set_area(copy->handle(), root.id));
    EXPECT_FALSE(runtime.profile_prepare_area_placements(root, {&pose, 1}, error));
    EXPECT_TRUE(runtime.profile_prepare_area_placements(root, {}, error));
    EXPECT_EQ(runtime.execute_script("display_test.profile", "validation_calls").value.data.ival, 1);
    kernel::objects().destroy(copy->handle());
}

TEST_F(ProfileDisplays, PlacementPreparationMissingHookRejects)
{
    start("");
    area();
    auto* copy = kernel::objects().make<Item>();
    ASSERT_TRUE(kernel::objects().components().set_area(copy->handle(), object_invalid));
    ObjectSpatialState pose{.owner = copy->handle(), .area = root.id};
    EXPECT_FALSE(kernel::runtime().profile_prepare_area_placements(root, {&pose, 1}, error));
    EXPECT_NE(error.find("does not provide placement preparation"), error.npos);
    kernel::objects().destroy(copy->handle());
}

TEST_F(ProfileDisplays, PlacementPreparationWrongSignatureFailsBootstrap)
{
    EXPECT_THROW(start("fn prepare_area_placements(): int { return 0; }"), std::runtime_error);
}

TEST(NwnRegionInsertions, ValidatesTransformedFootprintsWithoutMutatingObjects)
{
    auto& objects = kernel::objects();
    auto& components = objects.components();
    auto* area = objects.make<Area>();
    auto* trigger = objects.make<Trigger>();
    auto* encounter = objects.make<Encounter>();
    auto cleanup = scope_exit([&] { objects.destroy(trigger->handle()); objects.destroy(encounter->handle()); objects.destroy(area->handle()); });
    area->width = area->height = 1;
    const std::array owners{trigger->handle(), encounter->handle()};
    const std::array points{glm::vec3{0, 0, 0}, glm::vec3{4, 0, 0}, glm::vec3{2, 2, 0}, glm::vec3{4, 4, 0}, glm::vec3{0, 4, 0}};
    for (const auto owner : owners) {
        ASSERT_TRUE(components.set_position(owner, {1, 1, 0}));
        ASSERT_TRUE(components.set_orientation(owner, {1, 0, 0}));
        ASSERT_TRUE(components.set_geometry(owner, points));
    }
    std::string error;
    auto status = smalls::ProfileValidationStatus::unavailable;
    ASSERT_TRUE(kernel::runtime().profile_validate_area_insertions(area->handle(), owners, {}, error, &status)) << error;
    EXPECT_EQ(status, smalls::ProfileValidationStatus::accepted);
    ASSERT_TRUE(components.set_position(encounter->handle(), {9, 9, 0}));
    EXPECT_FALSE(kernel::runtime().profile_validate_area_insertions(area->handle(), owners, {}, error, &status));
    EXPECT_EQ(status, smalls::ProfileValidationStatus::rejected);
    EXPECT_NE(error.find("outside"), error.npos);
    ASSERT_TRUE(components.set_position(encounter->handle(), {1, 1, 0}));
    const std::array crossing{glm::vec3{0, 0, 0}, glm::vec3{4, 4, 0}, glm::vec3{0, 4, 0}, glm::vec3{4, 0, 0}};
    ASSERT_TRUE(components.set_geometry(encounter->handle(), crossing));
    EXPECT_FALSE(kernel::runtime().profile_validate_area_insertions(area->handle(), owners, {}, error, &status));
    EXPECT_EQ(status, smalls::ProfileValidationStatus::rejected);
    EXPECT_NE(error.find("intersects"), error.npos);
    ASSERT_TRUE(components.set_geometry(encounter->handle(), {}));
    EXPECT_FALSE(kernel::runtime().profile_validate_area_insertions(area->handle(), owners, {}, error, &status));
    EXPECT_EQ(status, smalls::ProfileValidationStatus::rejected);
    EXPECT_TRUE(std::ranges::equal(components.find_geometry(trigger->handle())->points, points));
    EXPECT_EQ(components.find_spatial(trigger->handle())->position, glm::vec3(1, 1, 0));
    EXPECT_TRUE(area->triggers.empty());
    EXPECT_TRUE(area->encounters.empty());
}

TEST(NwnRegionInsertions, BoundedPathBatchesRejectLateInvalidPaths)
{
    const std::array triangle{glm::vec3{1, 1, 0}, glm::vec3{3, 1, 0}, glm::vec3{1, 3, 0}};
    std::array<nw::AreaRegionPath, 2> paths{{{1, 1, triangle, true}, {1, 1, triangle, true}}};
    std::string error;
    EXPECT_TRUE(nw::validate_area_region_paths(paths, error));
    paths[1].width = 0;
    EXPECT_FALSE(nw::validate_area_region_paths(paths, error));
    EXPECT_FALSE(error.empty());
    EXPECT_TRUE(nw::validate_area_region_paths({}, error));
    EXPECT_TRUE(error.empty());
    const std::array<nw::AreaRegionPath, 129> too_many{};
    EXPECT_FALSE(nw::validate_area_region_paths(too_many, error));
    EXPECT_NE(error.find("128"), error.npos);
}

TEST(NwnPlacementPreparation, ResolvesDistinctHooksAndTranslatesSpawnsWithoutAttaching)
{
    auto& objects = kernel::objects();
    auto& components = objects.components();
    auto* area = objects.make<Area>();
    auto* first = objects.make<Door>();
    auto* second = objects.make<Door>();
    auto* encounter = objects.make<Encounter>();
    auto cleanup = scope_exit([&] { objects.destroy(first->handle()); objects.destroy(second->handle()); objects.destroy(encounter->handle()); objects.destroy(area->handle()); });
    Tileset tileset;
    tileset.tiles.resize(1);
    tileset.tiles[0].door_slots = {{.position = {-2, 0, 0}, .type = 1}, {.position = {2, 0, 0}, .type = 1}};
    area->width = area->height = 1;
    area->tiles.resize(1);
    area->tileset = &tileset;
    std::string error;
    nw::AreaDoorHookSnapshot hooks;
    ASSERT_TRUE(nw::build_area_door_hooks(*area, hooks, error)) << error;
    ASSERT_EQ(hooks.hooks.size(), 2u);
    const std::array owners{first->handle(), second->handle(), encounter->handle()};
    for (const auto owner : owners) {
        ASSERT_TRUE(components.set_area(owner, object_invalid));
    }
    const ObjectSpawnPoint spawn{.position = {1, 2, 0}, .orientation = 0.5f};
    ASSERT_TRUE(components.set_spawn_points(encounter->handle(), {&spawn, 1}));
    std::array poses{
        ObjectSpatialState{.owner = owners[0], .area = area->handle().id, .position = {5, 5, 0}, .orientation = {1, 0, 0}},
        ObjectSpatialState{.owner = owners[1], .area = area->handle().id, .position = {5, 5, 0}, .orientation = {1, 0, 0}},
        ObjectSpatialState{.owner = owners[2], .area = area->handle().id, .position = {4, 4, 0}, .orientation = {1, 0, 0}}};
    // A later rejected row must not leave the earlier detached door moved.
    poses[2].position.x = -1;
    EXPECT_FALSE(kernel::runtime().profile_prepare_area_placements(area->handle(), poses, error));
    EXPECT_EQ(components.find_spatial(owners[0])->position, glm::vec3{0});
    poses[2].position.x = 4;
    ASSERT_TRUE(kernel::runtime().profile_prepare_area_placements(area->handle(), poses, error)) << error;
    EXPECT_EQ(components.find_spatial(owners[0])->position, hooks.hooks[0].position);
    EXPECT_EQ(components.find_spatial(owners[1])->position, hooks.hooks[1].position);
    EXPECT_EQ(components.find_spatial(owners[2])->position, poses[2].position);
    EXPECT_EQ(components.find_geometry(owners[2])->spawn_points[0].position, spawn.position + poses[2].position);
    EXPECT_FLOAT_EQ(components.find_geometry(owners[2])->spawn_points[0].orientation, spawn.orientation);
    for (const auto owner : owners) {
        EXPECT_EQ(components.find_spatial(owner)->area, object_invalid);
    }
    EXPECT_TRUE(area->doors.empty());
    EXPECT_TRUE(area->encounters.empty());
}

TEST(NwnPlacementPreparation, ReceivedAppearancesShareHookPolicyAndRejectBatchesAtomically)
{
    std::string error;
    const std::array<int32_t, 4> appearances{0, 1, 17, 255};
    std::array<int32_t, 4> types{};
    ASSERT_TRUE(nw::resolve_area_door_hook_types(appearances, types, error)) << error;
    EXPECT_EQ(types, (std::array<int32_t, 4>{-1, 1, 17, 255}));
    auto* door = kernel::objects().make<Door>();
    auto cleanup = scope_exit([&] { kernel::objects().destroy(door->handle()); });
    EXPECT_EQ(nw::area_door_hook_type(door->handle()), types[0]);
    const auto baseline = types;
    auto invalid = appearances;
    invalid.back() = -1;
    EXPECT_FALSE(nw::resolve_area_door_hook_types(invalid, types, error));
    EXPECT_EQ(types, baseline);
    EXPECT_FALSE(nw::resolve_area_door_hook_types(appearances, std::span{types}.first(3), error));
    EXPECT_EQ(types, baseline);
    std::array<int32_t, 5> oversized{};
    EXPECT_FALSE(nw::resolve_area_door_hook_types(oversized, oversized, error));
    EXPECT_TRUE(nw::resolve_area_door_hook_types({}, {}, error));

    Tileset tileset;
    tileset.tiles.resize(1);
    tileset.tiles[0].door_slots = {{.position = {-2, 0, 0}, .type = 1}, {.position = {2, 0, 0}, .type = 17}};
    const std::array<AreaTile, 1> tiles{};
    const ObjectHandle area{.id = ObjectID{99}, .type = ObjectType::area};
    nw::AreaDoorHookSnapshot hooks;
    ASSERT_TRUE(nw::build_area_door_hooks({area, 1, 1, tiles, &tileset, {}}, hooks, error)) << error;
    const auto typed = nw::nearest_area_door_hook(hooks, {5, 5, 0}, types[2]);
    ASSERT_TRUE(typed);
    EXPECT_EQ(typed->type, 17);
    const std::array occupied{nw::AreaDoorPosition{door->handle(), typed->position}};
    ASSERT_TRUE(nw::build_area_door_hooks({area, 1, 1, tiles, &tileset, occupied}, hooks, error)) << error;
    EXPECT_FALSE(nw::nearest_area_door_hook(hooks, {5, 5, 0}, types[2]));
    const auto generic = nw::nearest_area_door_hook(hooks, {5, 5, 0}, types[0]);
    ASSERT_TRUE(generic);
    EXPECT_EQ(generic->type, 1);
}

TEST_F(ProfileDisplays, ArrayValidationUsesCopiedTypedColumnsAndSelectedPolicy)
{
    std::ofstream{package / "propsets.smalls"} << "from core.types import { ResRef }; [[propset(Item)]] type State { values: array!(int); weights: array!(float); flags: array!(bool); resources: array!(ResRef); };";
    start(R"(
import core.replication as R;
import core.array as A;
fn validate_array_assignments(owners: array!(object), schemas: array!(string), fields: array!(string),
    kinds: array!(int), cuts: array!(int), before_i: array!(int), after_i: array!(int),
    before_f: array!(float), after_f: array!(float), before_b: array!(bool), after_b: array!(bool),
    before_s: array!(string), after_s: array!(string)): R.Validation {
    if (A.len(owners) != 4 || schemas[0] != "display_test.propsets.State" || fields[0] != "values"
        || kinds[1] != 1 || kinds[2] != 2 || kinds[3] != 3
        || before_s[0] != "tone" || after_s[0] != "wind" || after_s[1] != "wind" || cuts[1] != 0 || cuts[3] != 3
        || before_f[0] != 1.5 || after_f[0] != 2.5 || before_b[0] || !after_b[0]) {
        return R.validation(R.validation_rejected, "invalid candidate columns");
    }
    if (after_i[0] == 99) { panic("custom policy failed"); }
    if (after_i[0] < 0) { return R.validation(R.validation_rejected, "negative custom value"); }
    // Copies may be changed; the original native objects and caller buffers are not exposed.
    after_i[0] = 77;
    after_s[0] = "policy_copy";
    return R.validation();
}
)");
    auto& runtime = kernel::runtime();
    const auto type = runtime.type_id("display_test.propsets.State", false);
    const auto object = kernel::objects().make<Item>()->handle();
    const std::array requests{smalls::PropsetFieldRequest{type, 0}, smalls::PropsetFieldRequest{type, 1}, smalls::PropsetFieldRequest{type, 2}, smalls::PropsetFieldRequest{type, 3}};
    smalls::PropsetFieldBindings bindings;
    ASSERT_TRUE(runtime.describe_propset_fields(requests, bindings, error)) << error;
    smalls::PropsetSnapshot before, after;
    before.fields = {{object, 0, smalls::PropsetPrimitive::integer, true, 0, 0, 0, 0},
        {object, 1, smalls::PropsetPrimitive::real, true, 1, 0, 0, 1},
        {object, 2, smalls::PropsetPrimitive::boolean, true, 1, 0, 0, 1},
        {object, 3, smalls::PropsetPrimitive::resref, true, 1, 0, 0, 1}};
    before.reals = {1.5f};
    before.booleans = {0};
    before.resources = {"tone"};
    after = before;
    after.fields[0].total = after.fields[0].count = 3;
    after.integers = {5, 2, 5}; // This profile allows ordered duplicates.
    after.reals = {2.5f};
    after.booleans = {1};
    after.resources = {"wind", "wind"};
    after.fields[3].total = after.fields[3].count = 2;
    auto status = smalls::ProfileValidationStatus::unavailable;
    ASSERT_TRUE(runtime.profile_validate_array_assignments(bindings, before, after, error, &status)) << error;
    EXPECT_EQ(status, smalls::ProfileValidationStatus::accepted);
    EXPECT_EQ(after.integers, (std::vector<int32_t>{5, 2, 5}));
    EXPECT_EQ(after.resources, (std::vector<std::string>{"wind", "wind"}));
    after.integers[0] = -1;
    EXPECT_FALSE(runtime.profile_validate_array_assignments(bindings, before, after, error, &status));
    EXPECT_EQ(status, smalls::ProfileValidationStatus::rejected);
    EXPECT_NE(error.find("negative custom value"), std::string::npos);
    after.integers[0] = 99;
    EXPECT_FALSE(runtime.profile_validate_array_assignments(bindings, before, after, error, &status));
    EXPECT_EQ(status, smalls::ProfileValidationStatus::unavailable);
    EXPECT_EQ(after.integers[0], 99);
    after.integers[0] = 5;
    ++after.fields[0].offset;
    EXPECT_FALSE(runtime.profile_validate_array_assignments(bindings, before, after, error, &status));
    EXPECT_EQ(status, smalls::ProfileValidationStatus::unavailable);
    --after.fields[0].offset;
    for (const auto& invalid : {std::string(Resref::maximum_size + 1, 'x'), std::string("a\0b", 3), std::string(1, char(0xff))}) {
        after.resources[0] = invalid;
        EXPECT_FALSE(runtime.profile_validate_array_assignments(bindings, before, after, error, &status));
        EXPECT_EQ(status, smalls::ProfileValidationStatus::unavailable);
        EXPECT_NE(error.find("Invalid array policy resource reference"), std::string::npos);
        EXPECT_EQ(after.resources[0], invalid);
    }
    after.resources[0] = "wind";
    after.resources.push_back("unused");
    EXPECT_FALSE(runtime.profile_validate_array_assignments(bindings, before, after, error));
    EXPECT_NE(error.find("Unused array policy values"), std::string::npos);
    after.resources.pop_back();
    after.booleans[0] = 2;
    EXPECT_FALSE(runtime.profile_validate_array_assignments(bindings, before, after, error));
}

TEST_F(ProfileDisplays, ArrayValidationMissingHookRejectsNonemptyCandidates)
{
    std::ofstream{package / "propsets.smalls"} << "[[propset(Item)]] type State { values: array!(int); };";
    start("");
    auto& runtime = kernel::runtime();
    const auto type = runtime.type_id("display_test.propsets.State", false);
    const smalls::PropsetFieldRequest request{type, 0};
    smalls::PropsetFieldBindings bindings;
    ASSERT_TRUE(runtime.describe_propset_fields({&request, 1}, bindings, error)) << error;
    smalls::PropsetSnapshot snapshot;
    EXPECT_TRUE(runtime.profile_validate_array_assignments(bindings, snapshot, snapshot, error)) << error;
    const auto object = kernel::objects().make<Item>()->handle();
    snapshot.fields = {{object, 0, smalls::PropsetPrimitive::integer, true, 0, 0, 0, 0}};
    EXPECT_FALSE(runtime.profile_validate_array_assignments(bindings, snapshot, snapshot, error));
    EXPECT_NE(error.find("does not provide array assignment validation"), std::string::npos);
}

TEST_F(ProfileDisplays, ArrayValidationWrongSignatureFailsBootstrap)
{
    EXPECT_THROW(start("fn validate_array_assignments(): bool { return true; }"), std::runtime_error);
}

TEST_F(ProfileDisplays, PrimitiveValidationCopiesTypedCandidatesAndReadDependencies)
{
    std::ofstream{package / "propsets.smalls"} << "[[propset(Item)]] type State { levels: int[4]; weight: float; flag: bool; kind: int[4]; };";
    start(R"(
import core.replication as R;
import core.array as A;
fn validate_primitive_assignments(owners: array!(object), schemas: array!(string), fields: array!(string),
    elements: array!(int), kinds: array!(int), reads: array!(bool), cuts: array!(int),
    before_i: array!(int), after_i: array!(int), before_f: array!(float), after_f: array!(float),
    before_b: array!(bool), after_b: array!(bool)): R.Validation {
    if (A.len(owners) != 4 || owners[0] != owners[3] || schemas[0] != "display_test.propsets.State"
        || fields[0] != "levels" || elements[0] != 2 || elements[3] != 2
        || kinds[1] != 1 || kinds[2] != 2 || reads[0] || !reads[3]
        || cuts[6] != 1 || cuts[7] != -1 || before_i[1] != 7
        || before_f[0] != 1.5 || after_f[0] != 2.5 || before_b[0] || !after_b[0]) {
        return R.validation(R.validation_rejected, "invalid primitive columns");
    }
    if (after_i[0] == 99) { panic("primitive policy failed"); }
    if (after_i[0] < 0) { return R.validation(R.validation_rejected, "negative level"); }
    after_i[0] = 77;
    return R.validation();
}
)");
    auto& runtime = kernel::runtime();
    const auto type = runtime.type_id("display_test.propsets.State", false);
    const auto object = kernel::objects().make<Item>()->handle();
    const std::array requests{smalls::PropsetFieldRequest{type, 0}, smalls::PropsetFieldRequest{type, 1},
        smalls::PropsetFieldRequest{type, 2}, smalls::PropsetFieldRequest{type, 3}};
    smalls::PropsetFieldBindings bindings;
    ASSERT_TRUE(runtime.describe_propset_fields(requests, bindings, error)) << error;
    std::array rows{smalls::ProfilePrimitiveCandidate{object, 0, 2, 0, 0},
        smalls::ProfilePrimitiveCandidate{object, 1, 0, 0, 0}, smalls::ProfilePrimitiveCandidate{object, 2, 0, 0, 0},
        smalls::ProfilePrimitiveCandidate{object, 3, 2, 1, UINT32_MAX}};
    std::array<int32_t, 2> before_i{1, 7};
    std::array<int32_t, 1> after_i{2};
    std::array<float, 1> before_f{1.5f}, after_f{2.5f};
    std::array<uint8_t, 1> before_b{0}, after_b{1};
    smalls::ProfileValidationStatus status;
    const auto validate = [&] {
        return runtime.profile_validate_primitive_assignments(bindings, rows,
            {before_i, before_f, before_b}, {after_i, after_f, after_b}, error, &status);
    };
    ASSERT_TRUE(validate()) << error;
    EXPECT_EQ(status, smalls::ProfileValidationStatus::accepted);
    EXPECT_EQ(after_i[0], 2); // Script received a copy.
    after_i[0] = -1;
    EXPECT_FALSE(validate());
    EXPECT_EQ(status, smalls::ProfileValidationStatus::rejected);
    EXPECT_NE(error.find("negative level"), std::string::npos);
    after_i[0] = 99;
    EXPECT_FALSE(validate());
    EXPECT_EQ(status, smalls::ProfileValidationStatus::unavailable);
    after_i[0] = 2;
    rows[3].element = 4;
    EXPECT_FALSE(validate());
    rows[3].element = 2;
    rows[3].binding = 0;
    EXPECT_FALSE(validate()); // Duplicate write/read slot.
    rows[3].binding = 3;
    after_b[0] = 2;
    EXPECT_FALSE(validate());
    after_b[0] = 1;
    rows[0].before = 1;
    EXPECT_FALSE(validate()); // Columns must be packed.
    rows[0].before = 0;
    ASSERT_TRUE(validate()) << error;
}

TEST_F(ProfileDisplays, PrimitiveValidationAbsentHookStillChecksInputs)
{
    std::ofstream{package / "propsets.smalls"} << "[[propset(Item)]] type State { value: int; };";
    start("");
    auto& runtime = kernel::runtime();
    const auto type = runtime.type_id("display_test.propsets.State", false);
    const smalls::PropsetFieldRequest request{type, 0};
    smalls::PropsetFieldBindings bindings;
    ASSERT_TRUE(runtime.describe_propset_fields({&request, 1}, bindings, error)) << error;
    const auto owner = kernel::objects().make<Item>()->handle();
    smalls::ProfilePrimitiveCandidate row{owner, 0, 0, 0, 0};
    const std::array<int32_t, 1> before{1}, after{2};
    EXPECT_TRUE(runtime.profile_validate_primitive_assignments(bindings, {&row, 1}, {before, {}, {}}, {after, {}, {}}, error)) << error;
    row.element = 1;
    EXPECT_FALSE(runtime.profile_validate_primitive_assignments(bindings, {&row, 1}, {before, {}, {}}, {after, {}, {}}, error));
}

TEST_F(ProfileDisplays, PrimitiveValidationGuardsNativeAdmissionButSkipsReadChecks)
{
    std::ofstream{package / "propsets.smalls"} << "[[propset(Item)]] type State { value: int; };";
    start(R"(
import core.replication as R;
fn validate_primitive_assignments(owners: array!(object), schemas: array!(string), fields: array!(string),
    elements: array!(int), kinds: array!(int), reads: array!(bool), cuts: array!(int),
    before_i: array!(int), after_i: array!(int), before_f: array!(float), after_f: array!(float),
    before_b: array!(bool), after_b: array!(bool)): R.Validation {
    return R.validation(R.validation_rejected, "blocked by independent profile");
}
)");
    auto& runtime = kernel::runtime();
    const auto owner = kernel::objects().make<Item>()->handle();
    const smalls::PropsetViewDefinition view{"state", {{"display_test.propsets.State", "value"}}};
    const smalls::PropsetAssignmentDefinition assignment{"display_test.propsets.State", "value"};
    PropsetViewBindings compiled;
    ASSERT_TRUE(declare_propset_views(runtime, 41, 5, {&view, 1}, compiled, error, {}, {&assignment, 1})) << error;
    const auto& bindings = compiled.fields();
    PropsetVersions versions;
    ASSERT_TRUE(bind_propset_versions(runtime, bindings, {}, versions, error)) << error;
    const PropsetRequestedField selection{{owner, 1, 1}, 0, 1};
    PropsetAssignmentBatch captured;
    ASSERT_TRUE(capture_propset_assignments(runtime, bindings, {&selection, 1}, versions, {&selection, 1}, captured, error)) << error;
    {
        PreparedPropsetAssignments prepared;
        ASSERT_TRUE(prepare_propset_assignments(runtime, bindings, {&selection, 1}, versions, captured, prepared, error)) << error;
        EXPECT_TRUE(prepared.effects().fields.empty());
    }
    PropsetReadDependencies dependencies;
    ASSERT_TRUE(capture_propset_dependencies(runtime, bindings, {&selection, 1}, versions, {&selection, 1}, dependencies, error)) << error;
    EXPECT_TRUE(validate_propset_dependencies(runtime, bindings, {&selection, 1}, versions, dependencies, error)) << error;
    auto changed = captured;
    changed.desired.integers[0] = 42;
    PreparedPropsetAssignments rejected;
    AdmissionFailure failure;
    EXPECT_FALSE(prepare_propset_assignments(runtime, bindings, {&selection, 1}, versions, changed, rejected, error, &failure));
    EXPECT_EQ(failure, AdmissionFailure::rejected);
    EXPECT_NE(error.find("blocked by independent profile"), std::string::npos);
    EXPECT_FALSE(rejected.ready());
    EXPECT_TRUE(versions.rows().empty());
    PropsetAssignmentBatch reread;
    ASSERT_TRUE(capture_propset_assignments(runtime, bindings, {&selection, 1}, versions, {&selection, 1}, reread, error)) << error;
    EXPECT_EQ(reread.expected.integers, captured.expected.integers);
}

TEST_F(ProfileDisplays, PrimitiveValidationTypedSignatureBootstraps)
{
    EXPECT_NO_THROW(start(R"(
import core.replication as R;
fn validate_primitive_assignments(owners: array!(object), schemas: array!(string), fields: array!(string),
    elements: array!(int), kinds: array!(int), reads: array!(bool), cuts: array!(int),
    before_i: array!(int), after_i: array!(int), before_f: array!(float), after_f: array!(float),
    before_b: array!(bool), after_b: array!(bool)): R.Validation { return R.validation(); }
)"));
}

TEST_F(ProfileDisplays, ResourcePreparationsValidateDeclarationsAtBootstrap)
{
    std::ofstream{package / "propsets.smalls"} << R"(
[[value_type]] type Entry { key: int; };
[[propset(Item)]] type State { entries: array!(Entry); scalar: int; };
)";
    start("");
    EXPECT_TRUE(kernel::runtime().profile_resource_preparations().empty());
    kernel::services().shutdown();
    const std::string providers = R"(
import core.replication as R;
from display_test.propsets import { Entry };
fn prepare(owners: array!(object), sources: array!(object), first: array!(int), counts: array!(int)): array!(array!(Entry)) { return {}; }
fn wrong(): array!(array!(Entry)) { return {}; }
)";
    const auto declaration = [](std::string_view rows) {
        return "fn resource_preparations(): array!(R.ResourcePreparation) { return {" + std::string{rows} + "}; }";
    };
    const std::string valid = "R.resource_preparation(\"append\", \"prepare\", \"display_test.propsets.State\", \"entries\")";
    ASSERT_NO_THROW(start(providers + declaration(valid)));
    const auto compiled = kernel::runtime().profile_resource_preparations();
    ASSERT_EQ(compiled.size(), 1u);
    EXPECT_EQ(compiled[0].name, "append");
    EXPECT_EQ(compiled[0].field, 0u);
    const auto owner = kernel::objects().make<Item>()->handle();
    const smalls::ProfileResourceSelection selection{owner, 0, 0, 1};
    std::vector<smalls::ProfileRecordCandidate> candidates(1);
    candidates[0].field = 123;
    EXPECT_FALSE(kernel::runtime().prepare_profile_resource_records({&selection, 1}, {&owner, 1}, candidates, error));
    EXPECT_NE(error.find("wrong number or type of arrays"), std::string::npos) << error;
    ASSERT_EQ(candidates.size(), 1u);
    EXPECT_EQ(candidates[0].field, 123u);
    kernel::services().shutdown();
    const std::array invalid{
        std::pair{declaration(valid + ", " + valid), "Duplicate resource preparation"},
        std::pair{declaration("R.resource_preparation(\"append\", \"wrong\", \"display_test.propsets.State\", \"entries\")"), "requires owners, sources"},
        std::pair{declaration("R.resource_preparation(\"append\", \"prepare\", \"display_test.propsets.State\", \"scalar\")"), "owned dynamic component array"},
        std::pair{std::string{"fn resource_preparations(): bool { return true; }"}, "zero-argument typed array provider"}};
    for (const auto& [hook, diagnostic] : invalid) {
        SCOPED_TRACE(diagnostic);
        try {
            start(providers + hook);
            FAIL() << "Invalid resource preparation declaration accepted";
        } catch (const std::runtime_error& ex) {
            EXPECT_NE(std::string_view{ex.what()}.find(diagnostic), std::string_view::npos) << ex.what();
        }
        kernel::services().shutdown();
    }
}

TEST_F(ProfileDisplays, PrimitiveValidationWrongSignatureFailsBootstrap)
{
    try {
        start("fn validate_primitive_assignments(): bool { return true; }");
        FAIL() << "Invalid primitive policy signature accepted";
    } catch (const std::runtime_error& ex) {
        EXPECT_NE(std::string_view{ex.what()}.find("invalid selected-profile validate_primitive_assignments hook"), std::string_view::npos);
    }
}

TEST_F(ProfileDisplays, PrimitiveValidationArraySignatureIsNotAccepted)
{
    try {
        start(R"(
import core.replication as R;
fn validate_primitive_assignments(owners: array!(object), schemas: array!(string), fields: array!(string),
    kinds: array!(int), cuts: array!(int), before_i: array!(int), after_i: array!(int),
    before_f: array!(float), after_f: array!(float), before_b: array!(bool), after_b: array!(bool)): R.Validation {
    return R.validation();
}
)");
        FAIL() << "Whole-array policy accepted as element policy";
    } catch (const std::runtime_error& ex) {
        EXPECT_NE(std::string_view{ex.what()}.find("invalid selected-profile validate_primitive_assignments hook"), std::string_view::npos);
    }
}

TEST(NwnArrayValidation, FeatCandidatesFollowStoragePolicyWithoutChangingObjects)
{
    auto& runtime = kernel::runtime();
    const auto type = runtime.type_id("nwn1.propsets.CreatureStats", false);
    const auto* definition = runtime.get_struct_def(type);
    ASSERT_NE(definition, nullptr);
    auto* creature = kernel::objects().make<Creature>();
    const auto owner = creature->handle();
    auto cleanup = scope_exit([&] { kernel::objects().destroy(owner); });
    const std::array requests{smalls::PropsetFieldRequest{type, definition->field_index("feats")},
        smalls::PropsetFieldRequest{type, definition->field_index("skills")}};
    smalls::PropsetFieldBindings bindings;
    std::string error;
    ASSERT_TRUE(runtime.describe_propset_fields(requests, bindings, error)) << error;
    smalls::PropsetSnapshot before, after;
    before.fields = {{owner, 0, smalls::PropsetPrimitive::integer, true, 0, 0, 0, 0}};
    after = before;
    const auto validate = [&](std::vector<int32_t> values) {
        after.integers = std::move(values);
        after.fields[0].total = after.fields[0].count = static_cast<uint32_t>(after.integers.size());
        return runtime.profile_validate_array_assignments(bindings, before, after, error);
    };
    EXPECT_TRUE(validate({})) << error;
    EXPECT_TRUE(validate({0, 5, INT32_MAX})) << error;
    EXPECT_FALSE(validate({-1}));
    EXPECT_FALSE(validate({5, 5}));
    EXPECT_FALSE(validate({5, 2}));
    before.fields[0].total = before.fields[0].count = 3;
    before.integers = {5, 2, 2}; // Repair is permitted; candidates must be valid.
    EXPECT_TRUE(validate({2, 5})) << error;
    EXPECT_TRUE(validate({})) << error;
    before.fields[0].binding = after.fields[0].binding = 1;
    before.fields[0].total = before.fields[0].count = 0;
    before.integers.clear();
    EXPECT_TRUE(validate({0, 12, 255})) << error;
    EXPECT_FALSE(validate({-1}));
    EXPECT_FALSE(validate({256}));
    std::vector<int32_t> too_many(257, 1);
    EXPECT_FALSE(validate(std::move(too_many)));
}

TEST(NwnArrayValidation, SoundCandidatesPreserveOrderDuplicatesAndNativeStorage)
{
    auto& runtime = kernel::runtime();
    const auto type = runtime.type_id("nwn1.propsets.SoundState", false);
    const auto* definition = runtime.get_struct_def(type);
    ASSERT_NE(definition, nullptr);
    const auto owner = kernel::objects().make<Sound>()->handle();
    auto cleanup = scope_exit([&] { kernel::objects().destroy(owner); });
    const smalls::PropsetFieldRequest request{type, definition->field_index("sounds")};
    smalls::PropsetFieldBindings bindings;
    std::string error;
    ASSERT_TRUE(runtime.describe_propset_fields({&request, 1}, bindings, error)) << error;
    smalls::PropsetSnapshot before, after;
    const smalls::PropsetFieldSelection selection{owner, 0, 0, 128};
    ASSERT_TRUE(runtime.capture_propset_fields(bindings, {&selection, 1}, before, error)) << error;
    ASSERT_TRUE(before.resources.empty());
    after = before;
    const auto validate = [&](std::vector<std::string> values) {
        after.resources = std::move(values);
        after.fields[0].total = after.fields[0].count = static_cast<uint32_t>(after.resources.size());
        return runtime.profile_validate_array_assignments(bindings, before, after, error);
    };
    EXPECT_TRUE(validate({})) << error;
    EXPECT_TRUE(validate({"wind", "bell", "wind"})) << error;
    EXPECT_EQ(after.resources, (std::vector<std::string>{"wind", "bell", "wind"}));
    EXPECT_TRUE(validate(std::vector<std::string>(1024, "wind"))) << error;
    EXPECT_FALSE(validate(std::vector<std::string>(1025, "wind")));
    EXPECT_NE(error.find("1024"), std::string::npos);
    EXPECT_FALSE(validate({"wind", ""}));
    EXPECT_NE(error.find("empty references"), std::string::npos);
    // Policy sees desired data only; it does not publish it into the object.
    smalls::PropsetSnapshot captured;
    ASSERT_TRUE(runtime.capture_propset_fields(bindings, {&selection, 1}, captured, error)) << error;
    EXPECT_EQ(captured.resources, before.resources);
    EXPECT_EQ(captured.fields, before.fields);
    // Charge owned string headers plus bytes before constructing any VM arrays.
    before.resources.assign(129, std::string(Resref::maximum_size, 'a'));
    before.fields[0].total = before.fields[0].count = 129;
    const auto allocations = runtime.heap_.alloc_count();
    EXPECT_FALSE(validate(before.resources));
    EXPECT_NE(error.find("1 MiB"), std::string::npos);
    EXPECT_EQ(runtime.heap_.alloc_count(), allocations);
}

TEST(NwnPrimitiveValidation, AppearanceCandidatesIncludeBodyInitializationWithoutMutatingOwners)
{
    auto& runtime = kernel::runtime();
    auto& objects = kernel::objects();
    auto* creature = objects.load_file<Creature>("test_data/user/development/test_creature.utc");
    ASSERT_NE(creature, nullptr);
    const auto owner = creature->handle();
    auto cleanup = scope_exit([&] { objects.destroy(owner); });
    auto* script = runtime.load_module_from_source("test.appearance_candidates", R"(
import core.array as A;
import nwn1.appearance_authoring as Authoring;
import nwn1.creature_state as CS;
import nwn1.creature as C;
import nwn1.replication as Replication;
import core.replication as R;
from nwn1.propsets import { CreatureAppearance };
fn initialize(owner: Creature) {
    var state = get_propset!(CreatureAppearance)(owner);
    state.appearance = 23;
    for (var part = 0; part < CS.body_part_count; part += 1) { CS.set_body_part(owner, part, 0); }
}
fn check(owner: Creature, appearance: int): bool {
    var batches = Authoring.candidates({owner}, {{appearance, 0}});
    if (A.len(batches) != 1 || A.len(batches[0]) != 21) { return false; }
    var rows = batches[0];
    if (rows[0].schema != "nwn1.propsets.CreatureAppearance" || rows[0].field != "appearance"
        || rows[0].expected != 23 || rows[0].desired != appearance) { return false; }
    var fields = Authoring.body_fields();
    for (var part = 0; part < CS.body_part_count; part += 1) {
        var row = rows[part + 1];
        var wanted = appearance == 23 ? 0 : C._default_body_part(part);
        if (row.schema != rows[0].schema || row.field != fields[part] || row.element != 0
            || row.expected != 0 || row.desired != wanted || CS.get_body_part(owner, part) != 0) { return false; }
    }
    return CS.get_appearance(owner) == 23;
}
fn check_colors(owner: Creature): bool {
    var current = CS.get_color(owner, 0);
    var desired = (current + 17) % 176;
    var batches = Authoring.color_candidates({owner}, {{0, desired}});
    var rows = batches[0];
    if (A.len(rows) != 1 || rows[0].property != 1 || rows[0].current != current
        || rows[0].field != "color_hair" || rows[0].expected != current || rows[0].desired != desired) { return false; }
    var accepted = Authoring.validate_assignments({owner}, {"nwn1.propsets.CreatureAppearance"},
        {"color_hair"}, {0}, {0}, {false}, {0, 0}, {current}, {desired});
    var rejected = Authoring.validate_assignments({owner}, {"nwn1.propsets.CreatureAppearance"},
        {"color_hair"}, {0}, {0}, {false}, {0, 0}, {current}, {176});
    return accepted.status == R.validation_accepted && rejected.status == R.validation_rejected && CS.get_color(owner, 0) == current;
}
fn check_accessories(owner: Creature): bool {
    for (var accessory = 0; accessory < 2; accessory += 1) {
        var current = CS.get_accessory(owner, accessory);
        var batches = Authoring.accessory_candidates({owner}, {{accessory, 0}});
        var rows = batches[0];
        var field = accessory == 0 ? "wings" : "tail";
        if (A.len(rows) != 1 || rows[0].property != accessory + 1 || rows[0].field != field
            || rows[0].expected != current || rows[0].desired != 0) { return false; }
        var rejected = Authoring.validate_assignments({owner}, {"nwn1.propsets.CreatureAppearance"},
            {field}, {0}, {0}, {false}, {0, 0}, {current}, {2147483647});
        if (rejected.status != R.validation_rejected || CS.get_accessory(owner, accessory) != current) { return false; }
    }
    return true;
}
fn check_body(owner: Creature): bool {
    var fields = Authoring.body_fields();
    var checked = 0;
    for (var part = 0; part < A.len(fields); part += 1) {
        if (!C.can_set_body_parts(owner, {part}, {0})) { continue; }
        var current = CS.get_body_part(owner, part);
        var options = Authoring.body_options({owner}, {{part}});
        var rows = options[0];
        if (A.len(rows) <= 0 || A.len(rows) > 256) { return false; }
        var previous = -1;
        var found = false;
        for (var row in rows) {
            if (row.id <= previous || row.id > 255 || row.label != f"{row.id}") { return false; }
            previous = row.id;
            if (row.id == current) { found = true; }
        }
        if (!found) { return false; }
        var candidates = Authoring.body_candidates({owner}, {{part, 255}});
        var candidate = candidates[0];
        if (A.len(candidate) != 1 || candidate[0].property != part + 1 || candidate[0].field != fields[part]
            || candidate[0].expected != current || candidate[0].desired != 255) { return false; }
        var accepted = Authoring.validate_assignments({owner}, {"nwn1.propsets.CreatureAppearance"},
            {fields[part]}, {0}, {0}, {false}, {0, 0}, {current}, {255});
        var rejected = Authoring.validate_assignments({owner}, {"nwn1.propsets.CreatureAppearance"},
            {fields[part]}, {0}, {0}, {false}, {0, 0}, {current}, {256});
        if (accepted.status != R.validation_accepted || rejected.status != R.validation_rejected
            || CS.get_body_part(owner, part) != current) { return false; }
        checked += 1;
    }
    return checked > 0;
}
fn bad_body(owner: Creature): bool {
    Authoring.body_candidates({owner}, {{20, 0}});
    return true;
}
fn bad_color(owner: Creature): bool {
    Authoring.color_candidates({owner}, {{4, 0}});
    return true;
}
fn bad_shape(owner: Creature): bool {
    Authoring.candidates({owner}, {{6}});
    return true;
}
fn bad_generic(owner: Creature): bool {
    Authoring.candidates({owner}, {{6, 1}});
    return true;
}
fn mixed(owner: Creature, door: Door, placeable: Placeable): bool {
    var batches = Authoring.candidates({owner, door, placeable}, {{6, 0}, {0, 0}, {0, 0}});
    if (A.len(batches) != 3 || A.len(batches[0]) != 21 || A.len(batches[1]) != 2 || A.len(batches[2]) != 1) { return false; }
    return batches[1][0].schema == "nwn1.propsets.DoorState" && batches[1][0].field == "appearance"
        && batches[1][1].field == "generic_type" && batches[1][0].desired == 0 && batches[1][1].desired == 0
        && batches[2][0].schema == "nwn1.propsets.PlaceableState" && batches[2][0].desired == 0;
}
fn validate(owner: Creature, mode: int): bool {
    var batches = Authoring.candidates({owner}, {{6, 0}});
    var owners: array!(object) = {};
    var schemas: array!(string) = {};
    var fields: array!(string) = {};
    var elements: array!(int) = {};
    var kinds: array!(int) = {};
    var reads: array!(bool) = {};
    var cuts: array!(int) = {};
    var before: array!(int) = {};
    var after: array!(int) = {};
    for (var row in batches[0]) {
        if (row.expected == row.desired || (mode == 1 && row.field == "body_part_head")) { continue; }
        A.push(owners, owner as object);
        A.push(schemas, row.schema);
        A.push(fields, row.field);
        A.push(elements, row.element);
        A.push(kinds, 0);
        A.push(reads, false);
        A.push(cuts, A.len(before));
        A.push(cuts, A.len(after));
        A.push(before, row.expected);
        var desired = row.desired;
        if (mode == 2 && row.field == "body_part_head") { desired = 2; }
        if (mode == 3 && row.field == "appearance") { desired = -1; }
        A.push(after, desired);
    }
    var result = Replication.validate_primitive_assignments(owners, schemas, fields, elements,
        kinds, reads, cuts, before, after, {}, {}, {}, {});
    return result.status == (mode == 0 ? R.validation_accepted : R.validation_rejected);
}
)");
    ASSERT_NE(script, nullptr);
    ASSERT_EQ(script->errors(), 0);
    auto value = smalls::Value::make_object(owner);
    value.type_id = runtime.object_subtype_for_tag(owner.type);
    ASSERT_TRUE(runtime.execute_script(script, "initialize", {value}).ok());
    nlohmann::json before, after;
    ASSERT_TRUE(serialize(creature, before, SerializationProfile::blueprint));
    for (int appearance : {6, 23}) {
        const auto result = runtime.execute_script(script, "check", {value, smalls::Value::make_int(appearance)});
        ASSERT_TRUE(result.ok()) << result.error_message;
        EXPECT_TRUE(result.value.data.bval);
    }
    EXPECT_FALSE(runtime.execute_script(script, "check", {value, smalls::Value::make_int(-1)}).ok());
    EXPECT_FALSE(runtime.execute_script(script, "bad_shape", {value}).ok());
    EXPECT_FALSE(runtime.execute_script(script, "bad_generic", {value}).ok());
    for (int mode : {0, 1, 2, 3}) {
        const auto result = runtime.execute_script(script, "validate", {value, smalls::Value::make_int(mode)});
        ASSERT_TRUE(result.ok()) << result.error_message;
        EXPECT_TRUE(result.value.data.bval) << mode;
    }
    ASSERT_TRUE(serialize(creature, after, SerializationProfile::blueprint));
    EXPECT_EQ(before, after);

    auto* door = objects.load_file<Door>("test_data/user/development/door_ttr_002.utd");
    ASSERT_NE(door, nullptr);
    auto door_cleanup = scope_exit([&] { objects.destroy(door->handle()); });
    auto* placeable = objects.load_file<Placeable>("test_data/user/development/arrowcorpse001.utp");
    ASSERT_NE(placeable, nullptr);
    auto placeable_cleanup = scope_exit([&] { objects.destroy(placeable->handle()); });
    nlohmann::json door_before, placeable_before, door_after, placeable_after;
    ASSERT_TRUE(serialize(door, door_before, SerializationProfile::blueprint));
    ASSERT_TRUE(serialize(placeable, placeable_before, SerializationProfile::blueprint));
    auto door_value = smalls::Value::make_object(door->handle());
    door_value.type_id = runtime.object_subtype_for_tag(ObjectType::door);
    auto placeable_value = smalls::Value::make_object(placeable->handle());
    placeable_value.type_id = runtime.object_subtype_for_tag(ObjectType::placeable);
    const auto mixed = runtime.execute_script(script, "mixed", {value, door_value, placeable_value});
    ASSERT_TRUE(mixed.ok()) << mixed.error_message;
    EXPECT_TRUE(mixed.value.data.bval);
    ASSERT_TRUE(serialize(door, door_after, SerializationProfile::blueprint));
    ASSERT_TRUE(serialize(placeable, placeable_after, SerializationProfile::blueprint));
    EXPECT_EQ(door_before, door_after);
    EXPECT_EQ(placeable_before, placeable_after);

    std::vector<smalls::ProfileRecordView> records;
    std::string error;
    ASSERT_TRUE(runtime.profile_record_views(records, error)) << error;
    const auto found = std::ranges::find(records, "appearance_candidates", &smalls::ProfileRecordView::name);
    ASSERT_NE(found, records.end());
    EXPECT_EQ(found->parameters, (std::vector<std::string>{"appearance", "generic_type"}));

    // Compare real capture/admission/history with the existing local profile policy.
    const auto native = runtime.execute_script("nwn1.creature", "set_appearance", {value, smalls::Value::make_int(6)});
    ASSERT_TRUE(native.ok()) << native.error_message;
    ASSERT_TRUE(native.value.data.bval);
    const auto colors = runtime.execute_script(script, "check_colors", {value});
    ASSERT_TRUE(colors.ok()) << colors.error_message;
    EXPECT_TRUE(colors.value.data.bval);
    EXPECT_FALSE(runtime.execute_script(script, "bad_color", {value}).ok());
    const auto accessories = runtime.execute_script(script, "check_accessories", {value});
    ASSERT_TRUE(accessories.ok()) << accessories.error_message;
    EXPECT_TRUE(accessories.value.data.bval);
    const auto body = runtime.execute_script(script, "check_body", {value});
    ASSERT_TRUE(body.ok()) << body.error_message;
    EXPECT_TRUE(body.value.data.bval);
    EXPECT_FALSE(runtime.execute_script(script, "bad_body", {value}).ok());

    nlohmann::json desired;
    ASSERT_TRUE(serialize(creature, desired, SerializationProfile::blueprint));
    ASSERT_TRUE(deserialize(creature, before, SerializationProfile::blueprint));
    constexpr std::string_view schema = "nwn1.propsets.CreatureAppearance";
    smalls::PropsetViewDefinition view{"appearance"};
    std::vector<smalls::PropsetAssignmentDefinition> assignments;
    for (const auto& [name, ignored] : before[schema].items()) {
        if (name != "appearance" && !name.starts_with("body_part_")) { continue; }
        view.fields.push_back({std::string{schema}, name});
        assignments.push_back({std::string{schema}, name});
    }
    ASSERT_EQ(assignments.size(), 21u);
    PropsetViewBindings compiled;
    ASSERT_TRUE(declare_propset_views(runtime, 41, 5, {&view, 1}, compiled, error, {}, assignments)) << error;
    const auto& bindings = compiled.fields();
    std::vector<PropsetRequestedField> grants;
    const auto& fields = bindings.manifest().schemas[0].fields;
    for (uint32_t i = 0; i < fields.size(); ++i) {
        grants.push_back({{owner, 1, i + 1}, 0, 1});
    }
    PropsetVersions versions;
    TextBindings texts;
    ObjectFieldVersions text_versions;
    ObjectHistory history;
    std::vector<ObjectHistoryReference> expired;
    ASSERT_TRUE(bind_propset_versions(runtime, bindings, {}, versions, error)) << error;
    ASSERT_TRUE(declare_text_assignments(runtime, 41, 5, {}, texts, error)) << error;
    ASSERT_TRUE(bind_object_field_versions(runtime, texts, {}, text_versions, error)) << error;
    ASSERT_TRUE(bind_object_history(bindings, texts, history, expired, error)) << error;
    const ObjectHistoryStreamRegistration registration{1, 0};
    ASSERT_TRUE(register_object_history_streams(history, {&registration, 1}, error)) << error;
    ObjectAssignmentBatch batch;
    ASSERT_TRUE(capture_object_assignments(runtime, kernel::strings(), bindings, texts, grants, {}, versions, text_versions,
        grants, {}, batch, error))
        << error;
    for (const auto& field : batch.propsets.fields) {
        batch.propsets.desired.integers[field.offset] = desired[schema][fields[field.target.field - 1].name].get<int32_t>();
    }
    PreparedObjectHistory prepared;
    ASSERT_TRUE(prepare_object_history_edits(runtime, kernel::strings(), bindings, texts, grants, {}, versions, text_versions,
        history, {1, 1}, batch, {}, prepared, error))
        << error;
    ObjectHistoryReceipt receipt;
    ASSERT_TRUE(publish_object_history_edits(runtime, kernel::strings(), versions, text_versions, history, std::move(prepared), receipt));
    ASSERT_TRUE(serialize(creature, after, SerializationProfile::blueprint));
    EXPECT_EQ(after, desired);
    ASSERT_TRUE(prepare_object_history_compensations(runtime, kernel::strings(), bindings, texts, grants, {}, versions, text_versions,
        history, {1, 2}, {{1, 1}, 1, ObjectHistoryPhase::applied}, prepared, error))
        << error;
    ASSERT_TRUE(publish_object_history_edits(runtime, kernel::strings(), versions, text_versions, history, std::move(prepared), receipt));
    ASSERT_TRUE(serialize(creature, after, SerializationProfile::blueprint));
    EXPECT_EQ(after, before);
    ASSERT_TRUE(prepare_object_history_compensations(runtime, kernel::strings(), bindings, texts, grants, {}, versions, text_versions,
        history, {1, 3}, {{1, 1}, 2, ObjectHistoryPhase::undone}, prepared, error))
        << error;
    ASSERT_TRUE(publish_object_history_edits(runtime, kernel::strings(), versions, text_versions, history, std::move(prepared), receipt));
    ASSERT_TRUE(serialize(creature, after, SerializationProfile::blueprint));
    EXPECT_EQ(after, desired);
}

TEST(NwnPrimitiveValidation, ClassLevelsRequireIdentityGuardsAndValidOccupiedSlots)
{
    auto& runtime = kernel::runtime();
    auto& objects = kernel::objects();
    auto* creature = objects.load_file<Creature>("test_data/user/development/test_creature.utc");
    ASSERT_NE(creature, nullptr);
    const auto owner = creature->handle();
    auto cleanup = scope_exit([&] { objects.destroy(owner); });
    nlohmann::json source;
    ASSERT_TRUE(serialize(creature, source, SerializationProfile::blueprint));
    auto& levels = source["nwn1.propsets.CreatureLevels"];
    levels["classes"] = {4, -1, -1, 10, -1, -1, -1, 999999};
    levels["class_levels"] = {7, 0, 0, 20, 0, 0, 0, 1};
    ASSERT_TRUE(deserialize(creature, source, SerializationProfile::blueprint));
    nlohmann::json original;
    ASSERT_TRUE(serialize(creature, original, SerializationProfile::blueprint));
    const auto type = runtime.type_id("nwn1.propsets.CreatureLevels", false);
    const auto* definition = runtime.get_struct_def(type);
    ASSERT_NE(definition, nullptr);
    const std::array requests{smalls::PropsetFieldRequest{type, definition->field_index("class_levels")},
        smalls::PropsetFieldRequest{type, definition->field_index("classes")}};
    smalls::PropsetFieldBindings bindings;
    std::string error;
    ASSERT_TRUE(runtime.describe_propset_fields(requests, bindings, error)) << error;
    std::vector<smalls::ProfilePrimitiveCandidate> rows{{owner, 0, 0, 0, 0}, {owner, 0, 3, 1, 1},
        {owner, 1, 0, 2, UINT32_MAX}, {owner, 1, 3, 3, UINT32_MAX}};
    std::vector<int32_t> before{7, 20, 4, 10}, after{8, 21};
    const auto validate = [&] {
        return runtime.profile_validate_primitive_assignments(bindings, rows, {before, {}, {}}, {after, {}, {}}, error);
    };
    EXPECT_TRUE(validate()) << error;
    after[0] = 0;
    EXPECT_FALSE(validate());
    after[0] = 61;
    EXPECT_FALSE(validate());
    after[0] = 60;
    EXPECT_TRUE(validate()) << error;
    before[2] = 10;
    EXPECT_FALSE(validate());
    EXPECT_NE(error.find("matching class-slot dependency"), std::string::npos);
    before[2] = 4;
    rows.pop_back();
    before.pop_back();
    EXPECT_FALSE(validate());
    rows = {{owner, 0, 1, 0, 0}, {owner, 1, 1, 1, UINT32_MAX}};
    before = {0, -1};
    after = {1};
    EXPECT_FALSE(validate()); // Empty class slot.
    rows[0].element = rows[1].element = 7;
    before = {1, 999999};
    EXPECT_FALSE(validate()); // Unknown class ID.
    rows = {{owner, 1, 0, 0, 0}};
    before = {4};
    after = {10};
    EXPECT_FALSE(validate());
    EXPECT_NE(error.find("profile policy"), std::string::npos);
    nlohmann::json unchanged;
    ASSERT_TRUE(serialize(creature, unchanged, SerializationProfile::blueprint));
    EXPECT_EQ(unchanged, original);
}

TEST(NwnPrimitiveValidation, GuardedClassLevelsCommitUndoRedoAndRejectReplacedClasses)
{
    auto& runtime = kernel::runtime();
    auto& strings = kernel::strings();
    auto& objects = kernel::objects();
    auto* creature = objects.load_file<Creature>("test_data/user/development/test_creature.utc");
    ASSERT_NE(creature, nullptr);
    const auto owner = creature->handle();
    auto cleanup = scope_exit([&] { objects.destroy(owner); });
    constexpr std::string_view schema = "nwn1.propsets.CreatureLevels";
    nlohmann::json source;
    ASSERT_TRUE(serialize(creature, source, SerializationProfile::blueprint));
    source[schema]["classes"] = {4, -1, -1, 10, -1, -1, -1, -1};
    source[schema]["class_levels"] = {7, 0, 0, 20, 0, 0, 0, 0};
    ASSERT_TRUE(deserialize(creature, source, SerializationProfile::blueprint));
    const smalls::PropsetViewDefinition view{"levels", {{std::string{schema}, "class_levels"}, {std::string{schema}, "classes"}}};
    const std::array assignments{smalls::PropsetAssignmentDefinition{std::string{schema}, "class_levels"},
        smalls::PropsetAssignmentDefinition{std::string{schema}, "classes"}};
    PropsetViewBindings compiled;
    std::string error;
    ASSERT_TRUE(declare_propset_views(runtime, 41, 5, {&view, 1}, compiled, error, {}, assignments)) << error;
    const auto& bindings = compiled.fields();
    const auto select = [&](std::string_view name, uint32_t element) {
        const auto& fields = bindings.manifest().schemas[0].fields;
        const auto found = std::ranges::find(fields, name, &PropsetSchemaField::name);
        return PropsetRequestedField{{owner, 1, uint32_t(found - fields.begin() + 1)}, element, 1};
    };
    const auto level = select("class_levels", 3), identity = select("classes", 3);
    std::array grants{level, identity};
    std::ranges::sort(grants, {}, [](const auto& row) { return std::tie(row.target, row.first); });
    PropsetVersions versions;
    TextBindings texts;
    ObjectFieldVersions text_versions;
    ObjectHistory history;
    std::vector<ObjectHistoryReference> expired;
    ASSERT_TRUE(bind_propset_versions(runtime, bindings, {}, versions, error)) << error;
    ASSERT_TRUE(declare_text_assignments(runtime, 41, 5, {}, texts, error)) << error;
    ASSERT_TRUE(bind_object_field_versions(runtime, texts, {}, text_versions, error)) << error;
    ASSERT_TRUE(bind_object_history(bindings, texts, history, expired, error)) << error;
    const ObjectHistoryStreamRegistration registration{1, 0};
    ASSERT_TRUE(register_object_history_streams(history, {&registration, 1}, error)) << error;
    ObjectAssignmentBatch batch;
    ASSERT_TRUE(capture_object_assignments(runtime, strings, bindings, texts, grants, {}, versions, text_versions,
        {&level, 1}, {}, batch, error))
        << error;
    batch.propsets.desired.integers[0] = 21;
    PreparedObjectHistory prepared;
    AdmissionFailure failure;
    EXPECT_FALSE(prepare_object_history_edits(runtime, strings, bindings, texts, grants, {}, versions, text_versions,
        history, {1, 1}, batch, {}, prepared, error, &failure));
    EXPECT_EQ(failure, AdmissionFailure::rejected);
    EXPECT_TRUE(versions.rows().empty());
    ASSERT_TRUE(capture_propset_dependencies(runtime, bindings, grants, versions, {&identity, 1}, batch.dependencies, error)) << error;
    ASSERT_TRUE(prepare_object_history_edits(runtime, strings, bindings, texts, grants, {}, versions, text_versions,
        history, {1, 1}, batch, {}, prepared, error))
        << error;
    ObjectHistoryReceipt receipt;
    ASSERT_TRUE(publish_object_history_edits(runtime, strings, versions, text_versions, history, std::move(prepared), receipt));
    const auto check_level = [&](int32_t expected) {
        PropsetAssignmentBatch current;
        ASSERT_TRUE(capture_propset_assignments(runtime, bindings, grants, versions, {&level, 1}, current, error)) << error;
        EXPECT_EQ(current.expected.integers, std::vector<int32_t>{expected});
    };
    check_level(21);
    ASSERT_TRUE(prepare_object_history_compensations(runtime, strings, bindings, texts, grants, {}, versions, text_versions,
        history, {1, 2}, {{1, 1}, 1, ObjectHistoryPhase::applied}, prepared, error))
        << error;
    ASSERT_TRUE(publish_object_history_edits(runtime, strings, versions, text_versions, history, std::move(prepared), receipt));
    check_level(20);
    ASSERT_TRUE(prepare_object_history_compensations(runtime, strings, bindings, texts, grants, {}, versions, text_versions,
        history, {1, 3}, {{1, 1}, 2, ObjectHistoryPhase::undone}, prepared, error))
        << error;
    ASSERT_TRUE(publish_object_history_edits(runtime, strings, versions, text_versions, history, std::move(prepared), receipt));
    check_level(21);
    // Simulate a lifecycle change outside this edit stream. A stale level undo
    // must not apply to a different class, even at the same slot and level value.
    const auto type = runtime.type_id(schema, false);
    const auto* definition = runtime.get_struct_def(type);
    ASSERT_TRUE(runtime.write_propset_int_element(runtime.find_propset_ref(type, owner), definition->field_index("classes"), 3, 4));
    EXPECT_FALSE(prepare_object_history_compensations(runtime, strings, bindings, texts, grants, {}, versions, text_versions,
        history, {1, 4}, {{1, 1}, 3, ObjectHistoryPhase::applied}, prepared, error, &failure));
    EXPECT_EQ(failure, AdmissionFailure::conflict);
    check_level(21);
}

TEST(NwnPrimitiveValidation, AuthoredClassRecordsPreserveSparseIdentityAndProfileBounds)
{
    using namespace nw::smalls;
    auto& runtime = kernel::runtime();
    auto& objects = kernel::objects();
    auto* creature = objects.load_file<Creature>("test_data/user/development/test_creature.utc");
    ASSERT_NE(creature, nullptr);
    const auto owner = creature->handle();
    auto cleanup = scope_exit([&] { objects.destroy(owner); });
    nlohmann::json source;
    ASSERT_TRUE(serialize(creature, source, SerializationProfile::blueprint));
    source["nwn1.propsets.CreatureLevels"]["classes"] = {4, -1, -1, 10, -1, -1, -1, 999999};
    source["nwn1.propsets.CreatureLevels"]["class_levels"] = {7, 0, 0, 20, 0, 0, 0, 1};
    ASSERT_TRUE(deserialize(creature, source, SerializationProfile::blueprint));
    ProfileRecordSelection request{owner, "authored_creature_classes_v2", PropsetClient::toolset, {}};
    Runtime::ScopedRoots roots{runtime, 16};
    std::vector<ProfileRecordView> declarations;
    std::vector<Value> values;
    std::string error;
    ASSERT_TRUE(runtime.profile_record_sources({&request, 1}, declarations, values, roots, error)) << error;
    ASSERT_EQ(declarations.size(), 1u);
    ASSERT_EQ(declarations[0].clients, PropsetClient::toolset);
    const RecordPageSelection selection{0, declarations[0].fields};
    RecordPage page;
    ASSERT_TRUE(capture_record_pages(runtime, values, {&selection, 1}, {&page, 1}, error)) << error;
    ASSERT_EQ(page.count, 8u);
    ASSERT_EQ(page.columns.size(), 14u);
    const auto integers = [&](std::string_view name) {
        const auto found = std::ranges::find(page.columns, name, &RecordColumn::name);
        if (found == page.columns.end()) {
            ADD_FAILURE() << name;
            return std::vector<int32_t>{};
        }
        return std::vector<int32_t>{page.integers.begin() + found->offset, page.integers.begin() + found->offset + page.count};
    };
    EXPECT_EQ(integers("slot"), (std::vector<int32_t>{0, 1, 2, 3, 4, 5, 6, 7}));
    EXPECT_EQ(integers("class_id"), (std::vector<int32_t>{4, -1, -1, 10, -1, -1, -1, 999999}));
    EXPECT_EQ(integers("level"), (std::vector<int32_t>{7, 0, 0, 20, 0, 0, 0, 1}));
    EXPECT_EQ(integers("minimum"), (std::vector<int32_t>{1, 1, 1, 1, 1, 1, 1, 1}));
    EXPECT_EQ(integers("maximum"), (std::vector<int32_t>{60, 60, 60, 60, 60, 60, 60, 60}));
    EXPECT_EQ(page.booleans, (std::vector<uint8_t>{1, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1}));
    for (const auto& [name, expected] : std::array{std::pair{"schema", "nwn1.propsets.CreatureLevels"},
             std::pair{"level_field", "class_levels"}, std::pair{"identity_field", "classes"}, std::pair{"choice_source", "authored_creature_class_choices_v1"}}) {
        const auto found = std::ranges::find(page.columns, name, &RecordColumn::name);
        ASSERT_NE(found, page.columns.end());
        for (uint32_t i = 0; i < page.count; ++i) {
            EXPECT_EQ(page.strings[found->offset + i], expected);
        }
    }
    EXPECT_EQ(integers("choice_property"), (std::vector<int32_t>{1, 2, 3, 4, 5, 6, 7, 8}));
    EXPECT_EQ(integers("choice_current"), (std::vector<int32_t>{0, 0, 0, 0, 0, 0, 0, 0}));
    request.client = PropsetClient::game;
    EXPECT_FALSE(runtime.profile_record_sources({&request, 1}, declarations, values, roots, error));
    request.client = PropsetClient::toolset;
    request.arguments = {1};
    EXPECT_FALSE(runtime.profile_record_sources({&request, 1}, declarations, values, roots, error));
}

TEST(NwnPrimitiveValidation, EncounterCandidatesPreserveOrderedDuplicatesWithoutMutation)
{
    using namespace nw::smalls;
    auto& runtime = kernel::runtime();
    const auto preparations = runtime.profile_resource_preparations();
    ASSERT_EQ(preparations.size(), 1u);
    EXPECT_EQ(preparations[0].name, "encounter_spawn_insert_v1");
    EXPECT_EQ(preparations[0].source, "encounter_spawn_insert_records");
    EXPECT_EQ(preparations[0].schema_name, "nwn1.propsets.EncounterState");
    EXPECT_EQ(preparations[0].field_name, "creatures");
    EXPECT_EQ(preparations[0].schema, runtime.type_id("nwn1.propsets.EncounterState", false));
    EXPECT_EQ(preparations[0].field, runtime.get_struct_def(preparations[0].schema)->field_index("creatures"));
    auto& objects = kernel::objects();
    auto* encounter = objects.make<Encounter>();
    ASSERT_NE(encounter, nullptr);
    auto cleanup = scope_exit([&] { objects.destroy(encounter->handle()); });
    nlohmann::json original;
    ASSERT_TRUE(serialize(encounter, original, SerializationProfile::blueprint));
    const nlohmann::json spawn{{"appearance", 23}, {"cr", 399.0}, {"resref", "pause_test_arch"}, {"single_spawn", 0}};
    original["nwn1.propsets.EncounterState"]["creatures"] = nlohmann::json::array({spawn, spawn});
    ASSERT_TRUE(deserialize(encounter, original, SerializationProfile::blueprint));
    ProfileRecordSelection request{encounter->handle(), "authored_encounter_spawn_single_v1", PropsetClient::toolset, {1, 0, 1}};
    const auto project = [&](RecordPage& page) {
        Runtime::ScopedRoots roots{runtime, 16};
        std::vector<ProfileRecordView> declarations;
        std::vector<Value> values;
        std::string error;
        if (!runtime.profile_record_sources({&request, 1}, declarations, values, roots, error)) { return false; }
        const RecordPageSelection selection{0, declarations.at(0).fields};
        return capture_record_pages(runtime, values, {&selection, 1}, {&page, 1}, error);
    };
    RecordPage page;
    ASSERT_TRUE(project(page));
    ASSERT_EQ(page.count, 2u);
    ASSERT_EQ(page.columns.size(), 4u);
    EXPECT_EQ(page.integers, (std::vector<int32_t>{23, 23, 0, 1}));
    EXPECT_EQ(page.reals, (std::vector<float>{399.0f, 399.0f}));
    EXPECT_EQ(page.strings, (std::vector<std::string>{"pause_test_arch", "pause_test_arch"}));
    const auto unchanged = page;
    request.arguments = {0, 0, 0};
    RecordPage baseline;
    ASSERT_TRUE(project(baseline));
    const auto type = runtime.type_id("nwn1.propsets.EncounterState", false);
    const auto* definition = runtime.get_struct_def(type);
    ASSERT_NE(definition, nullptr);
    const PropsetFieldRequest field{type, definition->field_index("creatures")};
    PropsetRecordBindings bindings;
    std::string policy_error;
    ASSERT_TRUE(runtime.describe_propset_records({&field, 1}, bindings, policy_error)) << policy_error;
    PropsetRecordAssignment edit;
    edit.owner = encounter->handle();
    edit.expected = baseline;
    edit.desired = unchanged;
    const auto admitted = [&](bool forward) {
        return runtime.profile_validate_record_assignments(bindings, {&edit, 1}, policy_error, nullptr, forward);
    };
    ASSERT_TRUE(admitted(true)) << policy_error;
    edit.desired.integers.back() = 2;
    EXPECT_FALSE(admitted(false));
    edit.desired = unchanged;
    edit.desired.integers[2] = 1; // Two simultaneous checkbox changes are not one gesture.
    EXPECT_FALSE(admitted(true));
    EXPECT_TRUE(admitted(false)) << policy_error; // Exact inverse restoration may change multiple rows.
    edit.desired = unchanged;
    edit.desired.reals[0] = 12.0f;
    EXPECT_FALSE(admitted(true));
    edit.desired = unchanged;
    edit.desired.strings[0].clear();
    EXPECT_FALSE(admitted(false));
    for (const auto& arguments : std::vector<std::vector<int32_t>>{{2, 0, 1}, {-1, 0, 1}, {0, 1, 0}, {0, 0, 2}, {0}}) {
        request.arguments = arguments;
        EXPECT_FALSE(project(page));
        EXPECT_EQ(page, unchanged);
    }
    request.view = "authored_encounter_spawn_remove_v1";
    request.arguments = {0};
    ASSERT_TRUE(project(page));
    EXPECT_EQ(page.count, 1u);
    EXPECT_EQ(page.integers, (std::vector<int32_t>{23, 0}));
    edit.desired = page;
    ASSERT_TRUE(admitted(true)) << policy_error;
    std::swap(edit.expected, edit.desired);
    EXPECT_FALSE(admitted(true));                 // Forward insertion is not yet supported.
    ASSERT_TRUE(admitted(false)) << policy_error; // Undo may restore the removed duplicate.
    nlohmann::json after;
    ASSERT_TRUE(serialize(encounter, after, SerializationProfile::blueprint));
    EXPECT_EQ(after, original);
    original["nwn1.propsets.EncounterState"]["creatures"] = nlohmann::json::array({spawn});
    ASSERT_TRUE(deserialize(encounter, original, SerializationProfile::blueprint));
    ASSERT_TRUE(project(page));
    EXPECT_EQ(page.count, 0u);
    EXPECT_TRUE(page.integers.empty());
    request.client = PropsetClient::game;
    EXPECT_FALSE(project(page));
    ASSERT_TRUE(serialize(encounter, after, SerializationProfile::blueprint));
    EXPECT_EQ(after, original);

    auto* creature = objects.make<Creature>();
    ASSERT_NE(creature, nullptr);
    auto release_source = scope_exit([&] { objects.destroy(creature->handle()); });
    creature->resref = Resref{"spawn_source"};
    nlohmann::json source_json;
    ASSERT_TRUE(serialize(creature, source_json, SerializationProfile::blueprint));
    source_json["nwn1.propsets.CreatureAppearance"]["appearance"] = 23;
    source_json["nwn1.propsets.CreatureStats"]["cr"] = 12.5;
    ASSERT_TRUE(deserialize(creature, source_json, SerializationProfile::blueprint));
    const std::array source_handles{creature->handle(), creature->handle()};
    ProfileResourceSelection selection{encounter->handle(), 0, 0, 2};
    std::vector<ProfileRecordCandidate> candidates;
    ASSERT_TRUE(runtime.prepare_profile_resource_records({&selection, 1}, source_handles, candidates, policy_error)) << policy_error;
    ASSERT_EQ(candidates.size(), 1u);
    EXPECT_EQ(candidates[0].owner, encounter->handle());
    EXPECT_EQ(candidates[0].generation, runtime.propset_generation());
    EXPECT_EQ(candidates[0].expected.count, 1u);
    const auto insertion = candidates[0].desired;
    EXPECT_EQ(insertion.count, 3u);
    EXPECT_EQ(insertion.integers, (std::vector<int32_t>{23, 23, 23, 0, 0, 0}));
    EXPECT_EQ(insertion.reals, (std::vector<float>{399, 12.5f, 12.5f}));
    EXPECT_EQ(insertion.strings, (std::vector<std::string>{"pause_test_arch", "spawn_source", "spawn_source"}));
    for (const auto invalid : std::array{
             ProfileResourceSelection{encounter->handle(), UINT32_MAX, 0, 2},
             ProfileResourceSelection{encounter->handle(), 0, 1, 1},
             ProfileResourceSelection{encounter->handle(), 0, 0, 0},
             ProfileResourceSelection{encounter->handle(), 0, 0, 1},
             ProfileResourceSelection{encounter->handle(), 0, 0, UINT32_MAX},
             ProfileResourceSelection{creature->handle(), 0, 0, 2}}) {
        EXPECT_FALSE(runtime.prepare_profile_resource_records({&invalid, 1}, source_handles, candidates, policy_error));
        ASSERT_EQ(candidates.size(), 1u);
        EXPECT_EQ(candidates[0].desired, insertion);
    }
    const std::array wrong_sources{encounter->handle(), encounter->handle()};
    EXPECT_FALSE(runtime.prepare_profile_resource_records({&selection, 1}, wrong_sources, candidates, policy_error));
    const std::array dead_sources{ObjectHandle{}, creature->handle()};
    EXPECT_FALSE(runtime.prepare_profile_resource_records({&selection, 1}, dead_sources, candidates, policy_error));
    EXPECT_EQ(candidates[0].desired, insertion);
    const std::array duplicate_targets{ProfileResourceSelection{encounter->handle(), 0, 0, 1},
        ProfileResourceSelection{encounter->handle(), 0, 1, 1}};
    EXPECT_FALSE(runtime.prepare_profile_resource_records(duplicate_targets, source_handles, candidates, policy_error));
    EXPECT_EQ(candidates[0].desired, insertion);
    auto* second = objects.make<Encounter>();
    ASSERT_NE(second, nullptr);
    auto release_second = scope_exit([&] { objects.destroy(second->handle()); });
    ASSERT_TRUE(deserialize(second, original, SerializationProfile::blueprint));
    const std::array batch{ProfileResourceSelection{encounter->handle(), 0, 0, 1},
        ProfileResourceSelection{second->handle(), 0, 1, 1}};
    ASSERT_TRUE(runtime.prepare_profile_resource_records(batch, source_handles, candidates, policy_error)) << policy_error;
    ASSERT_EQ(candidates.size(), 2u);
    EXPECT_EQ(candidates[0].owner, encounter->handle());
    EXPECT_EQ(candidates[1].owner, second->handle());
    EXPECT_EQ(candidates[0].desired, candidates[1].desired);
    EXPECT_EQ(candidates[0].desired.count, 2u);
    ASSERT_TRUE(serialize(second, after, SerializationProfile::blueprint));
    EXPECT_EQ(after, original);
    ASSERT_TRUE(serialize(encounter, after, SerializationProfile::blueprint));
    EXPECT_EQ(after, original);
    ASSERT_TRUE(serialize(creature, after, SerializationProfile::blueprint));
    EXPECT_EQ(after, source_json);
}

TEST_F(ProfileDisplays, PrimitivePreparationPreservesOutputOnPolicyFailure)
{
    std::ofstream{package / "propsets.smalls"} << "[[propset(Item)]] type State { value: int; kind: int; };";
    start(R"(
import core.replication as R;
import core.array as A;
fn prepare_primitive_assignments(owners: array!(object), schemas: array!(string), fields: array!(string),
    elements: array!(int), kinds: array!(int), reads: array!(bool), cuts: array!(int),
    before_i: array!(int), after_i: array!(int), before_f: array!(float), after_f: array!(float),
    before_b: array!(bool), after_b: array!(bool)): R.PrimitivePreparation {
    if (A.len(owners) != 2 || fields[0] != "value" || reads[0] || !reads[1] || before_i[1] != 3) {
        return R.primitive_preparation(R.validation_rejected, "bad candidate columns");
    }
    var mode = after_i[0];
    after_i[0] = 99;
    if (mode == 1) { return R.primitive_preparation(R.validation_rejected, "policy rejected"); }
    if (mode == 2) { return R.primitive_preparation(-1, "invalid status"); }
    return R.primitive_preparation();
}
)");
    auto& runtime = kernel::runtime();
    const auto type = runtime.type_id("display_test.propsets.State", false);
    const auto owner = kernel::objects().make<Item>()->handle();
    const std::array requests{smalls::PropsetFieldRequest{type, 0}, smalls::PropsetFieldRequest{type, 1}};
    smalls::PropsetFieldBindings bindings;
    ASSERT_TRUE(runtime.describe_propset_fields(requests, bindings, error)) << error;
    const std::array rows{smalls::ProfilePrimitiveCandidate{owner, 0, 0, 0, 0},
        smalls::ProfilePrimitiveCandidate{owner, 1, 0, 1, UINT32_MAX}};
    const std::array<int32_t, 2> before{0, 3};
    std::array<int32_t, 1> after{1};
    std::vector<smalls::ProfileRecordCandidate> output(1);
    output[0].owner = owner;
    output[0].field = 7;
    smalls::ProfileValidationStatus status;
    const auto prepare = [&] {
        return runtime.profile_prepare_primitive_assignments(bindings, rows, {before, {}, {}}, {after, {}, {}}, output, error, &status);
    };
    for (int mode = 1; mode <= 2; ++mode) {
        after[0] = mode;
        EXPECT_FALSE(prepare()) << mode;
        EXPECT_EQ(status, mode == 1 ? smalls::ProfileValidationStatus::rejected : smalls::ProfileValidationStatus::unavailable);
        ASSERT_EQ(output.size(), 1u);
        EXPECT_EQ(output[0].owner, owner);
        EXPECT_EQ(output[0].field, 7u);
        EXPECT_EQ(after[0], mode); // Profile receives copied candidate columns.
    }
    after[0] = 3;
    ASSERT_TRUE(prepare()) << error;
    EXPECT_TRUE(output.empty());
    EXPECT_EQ(after[0], 3);
}

TEST(NwnPrimitiveValidation, ClassPreparationRemovesOnlySourcesAbsentFromFinalCandidate)
{
    auto& runtime = kernel::runtime();
    auto& objects = kernel::objects();
    auto* creature = objects.load_file<Creature>("test_data/user/development/test_creature.utc");
    ASSERT_NE(creature, nullptr);
    const auto owner = creature->handle();
    auto cleanup = scope_exit([&] { objects.destroy(owner); });
    nlohmann::json source;
    ASSERT_TRUE(serialize(creature, source, SerializationProfile::blueprint));
    source["nwn1.propsets.CreatureLevels"]["classes"] = {4, -1, -1, 10, -1, -1, -1, -1};
    source["nwn1.propsets.CreatureLevels"]["class_levels"] = {7, 0, 0, 20, 0, 0, 0, 0};
    source["nwn1.propsets.CreatureSpellbook"]["entries"] = nlohmann::json::array({{{"class_id", 4}, {"spell_level", 0}, {"slot", -1}, {"spell_id", 12}, {"metamagic", 0}, {"flags", -1}},
        {{"class_id", 10}, {"spell_level", 1}, {"slot", 0}, {"spell_id", -1}, {"metamagic", 2}, {"flags", 3}}});
    ASSERT_TRUE(deserialize(creature, source, SerializationProfile::blueprint));
    nlohmann::json original;
    ASSERT_TRUE(serialize(creature, original, SerializationProfile::blueprint));
    const auto type = runtime.type_id("nwn1.propsets.CreatureLevels", false);
    const auto* definition = runtime.get_struct_def(type);
    ASSERT_NE(definition, nullptr);
    const std::array requests{smalls::PropsetFieldRequest{type, definition->field_index("classes")},
        smalls::PropsetFieldRequest{type, definition->field_index("class_levels")}};
    smalls::PropsetFieldBindings bindings;
    std::string error;
    ASSERT_TRUE(runtime.describe_propset_fields(requests, bindings, error)) << error;
    std::vector<smalls::ProfilePrimitiveCandidate> rows{{owner, 0, 0, 0, 0}, {owner, 1, 0, 1, 1}};
    std::vector<int32_t> before{4, 7}, after{-1, 0};
    std::vector<smalls::ProfileRecordCandidate> removed;
    const auto prepare = [&] {
        return runtime.profile_prepare_primitive_assignments(bindings, rows, {before, {}, {}}, {after, {}, {}}, removed, error);
    };
    ASSERT_TRUE(prepare()) << error;
    ASSERT_EQ(removed.size(), 1u);
    EXPECT_EQ(removed[0].owner, owner);
    EXPECT_EQ(removed[0].expected.count, 2u);
    EXPECT_EQ(removed[0].desired.integers, (std::vector<int32_t>{10, 1, 0, -1, 2, 3}));
    after = {-1, 7};
    EXPECT_FALSE(prepare()); // Removing an ID without clearing its level is invalid.
    ASSERT_EQ(removed.size(), 1u);
    EXPECT_EQ(removed[0].expected.count, 2u);
    EXPECT_EQ(removed[0].desired.integers, (std::vector<int32_t>{10, 1, 0, -1, 2, 3}));
    rows = {{owner, 0, 0, 0, 0}, {owner, 0, 3, 1, 1}};
    before = {4, 10};
    after = {10, 4};
    ASSERT_TRUE(prepare()) << error;
    EXPECT_TRUE(removed.empty()); // Swapping slots retains both sources.
    rows = {{owner, 0, 0, 0, 0}};
    before = {4};
    after = {0};
    ASSERT_TRUE(prepare()) << error;
    ASSERT_EQ(removed.size(), 1u);
    EXPECT_EQ(removed[0].expected.count, 2u);
    EXPECT_EQ(removed[0].desired.integers, (std::vector<int32_t>{10, 1, 0, -1, 2, 3}));
    after = {10};
    EXPECT_FALSE(prepare()); // Duplicate class in the complete candidate.
    rows = {{owner, 0, 1, 0, 0}, {owner, 1, 1, 1, 1}};
    before = {-1, 0};
    after = {0, 1};
    ASSERT_TRUE(prepare()) << error;
    EXPECT_TRUE(removed.empty()); // Addition has no source to remove.
    nlohmann::json unchanged;
    ASSERT_TRUE(serialize(creature, unchanged, SerializationProfile::blueprint));
    EXPECT_EQ(unchanged, original);
}

TEST(NwnPrimitiveValidation, ClassRemovalPublishesLoadoutCleanupAndPersonalInverseAtomically)
{
    auto& runtime = kernel::runtime();
    auto& strings = kernel::strings();
    auto& objects = kernel::objects();
    auto* creature = objects.load_file<Creature>("test_data/user/development/test_creature.utc");
    ASSERT_NE(creature, nullptr);
    const auto owner = creature->handle();
    auto cleanup = scope_exit([&] { objects.destroy(owner); });
    constexpr std::string_view schema = "nwn1.propsets.CreatureLevels";
    nlohmann::json source;
    ASSERT_TRUE(serialize(creature, source, SerializationProfile::blueprint));
    source[schema]["classes"] = {4, -1, -1, 10, -1, -1, -1, -1};
    source[schema]["class_levels"] = {7, 0, 0, 20, 0, 0, 0, 0};
    ASSERT_TRUE(deserialize(creature, source, SerializationProfile::blueprint));
    const smalls::PropsetViewDefinition view{"levels", {{std::string{schema}, "class_levels"}, {std::string{schema}, "classes"}}};
    const std::array assignments{smalls::PropsetAssignmentDefinition{std::string{schema}, "class_levels"},
        smalls::PropsetAssignmentDefinition{std::string{schema}, "classes"},
        smalls::PropsetAssignmentDefinition{"nwn1.propsets.CreatureSpellbook", "entries"}};
    PropsetViewBindings compiled;
    std::string error;
    ASSERT_TRUE(declare_propset_views(runtime, 41, 5, {&view, 1}, compiled, error, {}, assignments)) << error;
    const auto& bindings = compiled.fields();
    const PropsetGrantedField record_grant{owner, 2, 1};
    const auto select = [&](std::string_view name, uint32_t element) {
        const auto& fields = bindings.manifest().schemas[0].fields;
        const auto found = std::ranges::find(fields, name, &PropsetSchemaField::name);
        return PropsetRequestedField{{owner, 1, uint32_t(found - fields.begin() + 1)}, element, 1};
    };
    const auto level = select("class_levels", 0), identity = select("classes", 0);
    std::array grants{level, identity};
    std::ranges::sort(grants, {}, [](const auto& row) { return std::tie(row.target, row.first); });
    PropsetVersions versions;
    TextBindings texts;
    ObjectFieldVersions text_versions;
    ObjectHistory history;
    std::vector<ObjectHistoryReference> expired;
    ASSERT_TRUE(bind_propset_versions(runtime, bindings, {}, versions, error)) << error;
    ASSERT_TRUE(declare_text_assignments(runtime, 41, 5, {}, texts, error)) << error;
    ASSERT_TRUE(bind_object_field_versions(runtime, texts, {}, text_versions, error)) << error;
    ASSERT_TRUE(bind_object_history(bindings, texts, history, expired, error)) << error;
    const ObjectHistoryStreamRegistration registration{1, 0};
    ASSERT_TRUE(register_object_history_streams(history, {&registration, 1}, error)) << error;
    const Vector<ObjectAbilityLoadoutEntry> original{{4, 0, -1, 12, 0, UINT32_MAX}, {10, 1, 0, -1, 2, 3}};
    const auto captured = [&] {
        ObjectAbilityAssignment result;
        EXPECT_TRUE(nwn1::capture_creature_spellbooks({&owner, 1}, {&result, 1}, error)) << error;
        return result.expected;
    };
    const auto replace_spells = [&](const auto& values) {
        ObjectAbilityAssignment row{owner, captured(), values};
        smalls::PropsetFieldBindings fields;
        if (!runtime.describe_propset_fields({}, fields, error)) { return false; }
        PreparedObjectFields token;
        if (!nwn1::prepare_creature_spellbooks({&row, 1}, fields, {}, {}, token, error)) { return false; }
        return publish_object_fields(runtime, strings, std::move(token));
    };
    ASSERT_TRUE(replace_spells(original)) << error;
    ObjectAssignmentBatch batch;
    ASSERT_TRUE(capture_object_assignments(runtime, strings, bindings, texts, grants, {}, versions, text_versions,
        grants, {}, batch, error))
        << error;
    for (const auto& field : batch.propsets.fields) {
        batch.propsets.desired.integers[field.offset] = field.target == level.target ? 0 : -1;
    }
    PreparedPropsetAssignments primitive_only;
    EXPECT_FALSE(prepare_propset_assignments(runtime, bindings, grants, versions, batch.propsets, primitive_only, error));
    EXPECT_NE(error.find("combined object admission"), std::string::npos);
    PreparedObjectHistory prepared;
    ASSERT_TRUE(prepare_object_history_edits(runtime, strings, bindings, texts, grants, {}, versions, text_versions,
        history, {1, 1}, batch, {}, prepared, error))
        << error;
    ASSERT_EQ(prepared.effects().records.fields.size(), 1u);
    EXPECT_EQ(prepared.effects().records.fields[0].expected.count, 2u);
    EXPECT_EQ(prepared.effects().records.fields[0].desired.integers, (std::vector<int32_t>{10, 1, 0, -1, 2, 3}));
    EXPECT_EQ(captured(), original);
    ObjectHistoryReceipt receipt;
    ASSERT_TRUE(publish_object_history_edits(runtime, strings, versions, text_versions, history, std::move(prepared), receipt));
    ASSERT_EQ(captured().size(), 1u);
    EXPECT_EQ(captured()[0], original[1]);
    ASSERT_TRUE(prepare_object_history_compensations(runtime, strings, bindings, texts, grants, {}, versions, text_versions,
        history, {1, 2}, {{1, 1}, 1, ObjectHistoryPhase::applied}, prepared, error, nullptr,
        {}, {}, {}, {}, nullptr, {}, {}, {&record_grant, 1}))
        << error;
    ASSERT_TRUE(publish_object_history_edits(runtime, strings, versions, text_versions, history, std::move(prepared), receipt));
    EXPECT_EQ(captured(), original);
    ASSERT_TRUE(prepare_object_history_compensations(runtime, strings, bindings, texts, grants, {}, versions, text_versions,
        history, {1, 3}, {{1, 1}, 2, ObjectHistoryPhase::undone}, prepared, error, nullptr,
        {}, {}, {}, {}, nullptr, {}, {}, {&record_grant, 1}))
        << error;
    ASSERT_TRUE(publish_object_history_edits(runtime, strings, versions, text_versions, history, std::move(prepared), receipt));
    ASSERT_EQ(captured().size(), 1u);
    EXPECT_EQ(captured()[0], original[1]);
    PropsetAssignmentBatch current;
    ASSERT_TRUE(capture_propset_assignments(runtime, bindings, grants, versions, grants, current, error)) << error;
    for (const auto& field : current.fields) {
        EXPECT_EQ(current.expected.integers[field.offset], field.target == level.target ? 0 : -1);
    }
    ASSERT_TRUE(capture_object_assignments(runtime, strings, bindings, texts, grants, {}, versions, text_versions,
        grants, {}, batch, error))
        << error;
    for (const auto& field : batch.propsets.fields) {
        batch.propsets.desired.integers[field.offset] = field.target == level.target ? 7 : 4;
    }
    ASSERT_TRUE(prepare_object_history_edits(runtime, strings, bindings, texts, grants, {}, versions, text_versions,
        history, {1, 4}, batch, {}, prepared, error))
        << error;
    ASSERT_TRUE(publish_object_history_edits(runtime, strings, versions, text_versions, history, std::move(prepared), receipt));
    // Later ability changes are not part of the earlier class-add operation.
    ASSERT_TRUE(replace_spells(original)) << error;
    AdmissionFailure failure = AdmissionFailure::none;
    EXPECT_FALSE(prepare_object_history_compensations(runtime, strings, bindings, texts, grants, {}, versions, text_versions,
        history, {1, 5}, {receipt.reference, receipt.transition, receipt.phase}, prepared, error, &failure,
        {}, {}, {}, {}, nullptr, {}, {}, {&record_grant, 1}));
    EXPECT_EQ(failure, AdmissionFailure::conflict);
    EXPECT_NE(error.find("absent from retained effects"), std::string::npos) << error;
    EXPECT_EQ(captured(), original);
    ASSERT_TRUE(capture_propset_assignments(runtime, bindings, grants, versions, grants, current, error)) << error;
    for (const auto& field : current.fields) {
        EXPECT_EQ(current.expected.integers[field.offset], field.target == level.target ? 7 : 4);
    }
}

TEST_F(ProfileDisplays, RecordValidationUsesReflectedColumnsAndCopiedTypedValues)
{
    std::ofstream{package / "propsets.smalls"} << R"(
from core.types import { ResRef };
[[value_type]] type Entry { keys: int[2]; weight: float; active: bool; asset: ResRef; };
[[propset(Item)]] type State { entries: array!(Entry); };
)";
    start(R"(
import core.replication as R;
import core.array as A;
fn validate_record_assignments(owners: array!(object), schemas: array!(string), fields: array!(string),
    columns: array!(string), kinds: array!(int), extents: array!(int), cuts: array!(int),
    before_i: array!(int), after_i: array!(int), before_f: array!(float), after_f: array!(float),
    before_b: array!(bool), after_b: array!(bool), before_s: array!(string), after_s: array!(string)): R.Validation {
    if (A.len(owners) != 4 || schemas[0] != "display_test.propsets.State" || fields[0] != "entries"
        || columns[0] != "keys" || columns[3] != "asset" || kinds[1] != 1 || kinds[2] != 2 || kinds[3] != 3
        || extents[0] != 2 || cuts[1] != 0 || cuts[3] != 2 || after_f[0] != 2.5
        || !after_b[0] || after_s[0] != "asset") {
        return R.validation(R.validation_rejected, "incorrect record columns");
    }
    if (after_i[0] == 99) { panic("record policy failed"); }
    if (after_i[0] < 0) { return R.validation(R.validation_rejected, "negative record key"); }
    after_i[0] = 77;
    after_s[0] = "changed";
    return R.validation();
}
fn validate_record_edits(owners: array!(object), schemas: array!(string), fields: array!(string),
    columns: array!(string), kinds: array!(int), extents: array!(int), cuts: array!(int),
    before_i: array!(int), after_i: array!(int), before_f: array!(float), after_f: array!(float),
    before_b: array!(bool), after_b: array!(bool), before_s: array!(string), after_s: array!(string)): R.Validation {
    if (after_i[0] == 77 || after_s[0] == "changed") { panic("policy received mutated input"); }
    if (after_i[1] == 3) { return R.validation(R.validation_conflict, "current rule changed"); }
    return validate_record_assignments(owners, schemas, fields, columns, kinds, extents, cuts,
        before_i, after_i, before_f, after_f, before_b, after_b, before_s, after_s);
}
)");
    auto& runtime = kernel::runtime();
    const auto type = runtime.type_id("display_test.propsets.State", false);
    const smalls::PropsetFieldRequest request{type, 0};
    smalls::PropsetRecordBindings bindings;
    ASSERT_TRUE(runtime.describe_propset_records({&request, 1}, bindings, error)) << error;
    smalls::PropsetRecordAssignment row;
    row.owner = kernel::objects().make<Item>()->handle();
    row.expected = row.desired = bindings.fields()[0].layout;
    row.desired.total = row.desired.count = 1;
    row.desired.integers = {5, 2};
    row.desired.reals = {2.5f};
    row.desired.booleans = {1};
    row.desired.strings = {"asset"};
    auto status = smalls::ProfileValidationStatus::unavailable;
    ASSERT_TRUE(runtime.profile_validate_record_assignments(bindings, {&row, 1}, error, &status)) << error;
    EXPECT_EQ(status, smalls::ProfileValidationStatus::accepted);
    EXPECT_EQ(row.desired.integers[0], 5);
    EXPECT_EQ(row.desired.strings[0], "asset");
    ASSERT_TRUE(runtime.profile_validate_record_assignments(bindings, {&row, 1}, error, &status, true)) << error;
    row.desired.integers[1] = 3;
    EXPECT_FALSE(runtime.profile_validate_record_assignments(bindings, {&row, 1}, error, &status, true));
    EXPECT_EQ(status, smalls::ProfileValidationStatus::conflict);
    EXPECT_NE(error.find("current rule changed"), std::string::npos);
    ASSERT_TRUE(runtime.profile_validate_record_assignments(bindings, {&row, 1}, error, &status)) << error;
    EXPECT_EQ(row.desired.integers, (std::vector<int32_t>{5, 3}));
    row.desired.integers[1] = 2;
    row.desired.integers[0] = -1;
    EXPECT_FALSE(runtime.profile_validate_record_assignments(bindings, {&row, 1}, error, &status));
    EXPECT_EQ(status, smalls::ProfileValidationStatus::rejected);
    row.desired.integers[0] = 99;
    EXPECT_FALSE(runtime.profile_validate_record_assignments(bindings, {&row, 1}, error, &status));
    EXPECT_EQ(status, smalls::ProfileValidationStatus::unavailable);
    row.desired.integers[0] = 5;
    for (int mode = 0; mode < 7; ++mode) {
        auto invalid = row;
        if (mode == 0) { invalid.desired.columns[0].offset = 1; }
        if (mode == 1) { invalid.desired.integers.push_back(3); }
        if (mode == 2) { invalid.desired.strings[0] = "UPPER"; }
        if (mode == 3) { invalid.desired.booleans[0] = 2; }
        if (mode == 4) { invalid.desired.reals[0] = std::numeric_limits<float>::infinity(); }
        if (mode == 5) { invalid.desired.columns[0].extent = 1; }
        if (mode == 6) { invalid.desired.first = 1; }
        EXPECT_FALSE(runtime.profile_validate_record_assignments(bindings, {&invalid, 1}, error, &status));
        EXPECT_EQ(status, smalls::ProfileValidationStatus::unavailable);
    }
    const std::array repeated{row, row};
    EXPECT_FALSE(runtime.profile_validate_record_assignments(bindings, repeated, error));

    // Server policy admission uses explicit grants before invoking the VM.
    server::PropsetViewBindings compiled;
    const smalls::PropsetAssignmentDefinition declaration{"display_test.propsets.State", "entries"};
    ASSERT_TRUE(server::declare_propset_views(runtime, 41, 5, {}, compiled, error, {}, {&declaration, 1})) << error;
    const auto& server_bindings = compiled.fields();
    server::PropsetVersions versions;
    ASSERT_TRUE(server::bind_propset_versions(runtime, server_bindings, {}, versions, error)) << error;
    const server::PropsetGrantedField target{row.owner, 1, 1};
    server::PropsetRecordAssignmentBatch candidate{41, 5, {{target, row.expected, row.desired, 1}}};
    const smalls::PropsetRecordTarget native_target{row.owner, 0};
    smalls::RecordPage native_before;
    ASSERT_TRUE(runtime.capture_propset_record_arrays(bindings, {&native_target, 1}, {&native_before, 1}, error)) << error;
    server::AdmissionFailure failure;
    ASSERT_TRUE(server::validate_propset_record_assignments(runtime, server_bindings, {&target, 1}, versions, candidate, error, &failure)) << error;
    EXPECT_EQ(failure, server::AdmissionFailure::none);
    EXPECT_TRUE(versions.rows().empty());
    EXPECT_EQ(candidate.fields[0].desired.integers[0], 5);
    EXPECT_EQ(candidate.fields[0].desired.strings[0], "asset");
    smalls::RecordPage native_after;
    ASSERT_TRUE(runtime.capture_propset_record_arrays(bindings, {&native_target, 1}, {&native_after, 1}, error)) << error;
    EXPECT_EQ(native_after, native_before);
    candidate.fields[0].desired.integers[1] = 3;
    EXPECT_FALSE(server::validate_propset_record_assignments(runtime, server_bindings, {&target, 1}, versions, candidate, error, &failure, true));
    EXPECT_EQ(failure, server::AdmissionFailure::conflict);
    ASSERT_TRUE(server::validate_propset_record_assignments(runtime, server_bindings, {&target, 1}, versions, candidate, error, &failure)) << error;
    candidate.fields[0].desired.integers[1] = 2;
    ASSERT_TRUE(server::validate_propset_record_assignments(runtime, server_bindings, {&target, 1}, versions, candidate, error, &failure, true)) << error;
    candidate.fields[0].desired.integers[0] = 99; // Hook would panic if reached.
    EXPECT_FALSE(server::validate_propset_record_assignments(runtime, server_bindings, {}, versions, candidate, error, &failure));
    EXPECT_EQ(failure, server::AdmissionFailure::rejected);
    EXPECT_NE(error.find("not granted"), std::string::npos);
    EXPECT_FALSE(server::validate_propset_record_assignments(runtime, server_bindings, {&target, 1}, versions, candidate, error, &failure));
    EXPECT_EQ(failure, server::AdmissionFailure::unavailable);
    candidate.fields[0].desired.integers[0] = -1;
    EXPECT_FALSE(server::validate_propset_record_assignments(runtime, server_bindings, {&target, 1}, versions, candidate, error, &failure));
    EXPECT_EQ(failure, server::AdmissionFailure::rejected);
    candidate.fields[0].desired.integers[0] = 5;
    ++candidate.generation;
    EXPECT_FALSE(server::validate_propset_record_assignments(runtime, server_bindings, {&target, 1}, versions, candidate, error, &failure));
    EXPECT_EQ(failure, server::AdmissionFailure::rejected);
    EXPECT_TRUE(versions.rows().empty());
}

TEST_F(ProfileDisplays, RecordValidationFailsClosedWithoutPolicyAndRejectsBadHookSignature)
{
    std::ofstream{package / "propsets.smalls"} << "[[value_type]] type Entry { key: int; }; [[propset(Item)]] type State { entries: array!(Entry); };";
    start("");
    auto& runtime = kernel::runtime();
    const smalls::PropsetFieldRequest request{runtime.type_id("display_test.propsets.State", false), 0};
    smalls::PropsetRecordBindings bindings;
    ASSERT_TRUE(runtime.describe_propset_records({&request, 1}, bindings, error)) << error;
    smalls::PropsetRecordAssignment row;
    row.owner = kernel::objects().make<Item>()->handle();
    row.expected = row.desired = bindings.fields()[0].layout;
    EXPECT_TRUE(runtime.profile_validate_record_assignments(bindings, {}, error));
    EXPECT_FALSE(runtime.profile_validate_record_assignments(bindings, {&row, 1}, error));
    EXPECT_NE(error.find("does not provide record assignment validation"), std::string::npos);
    kernel::services().shutdown();
    EXPECT_THROW(start("fn validate_record_assignments(): bool { return true; }"), std::runtime_error);
    kernel::services().shutdown();
    EXPECT_THROW(start("fn validate_record_edits(): bool { return true; }"), std::runtime_error);
    kernel::services().shutdown();
    start(R"(
import core.replication as R;
fn validate_record_assignments(owners: array!(object), schemas: array!(string), fields: array!(string),
    columns: array!(string), kinds: array!(int), extents: array!(int), cuts: array!(int),
    before_i: array!(int), after_i: array!(int), before_f: array!(float), after_f: array!(float),
    before_b: array!(bool), after_b: array!(bool), before_s: array!(string), after_s: array!(string)): R.Validation {
    return R.validation(R.validation_rejected, "structural fallback");
}
)");
    auto& restarted = kernel::runtime();
    const smalls::PropsetFieldRequest current{restarted.type_id("display_test.propsets.State", false), 0};
    ASSERT_TRUE(restarted.describe_propset_records({&current, 1}, bindings, error)) << error;
    row.owner = kernel::objects().make<Item>()->handle();
    row.expected = row.desired = bindings.fields()[0].layout;
    auto status = smalls::ProfileValidationStatus::unavailable;
    EXPECT_FALSE(restarted.profile_validate_record_assignments(bindings, {&row, 1}, error, &status, true));
    EXPECT_EQ(status, smalls::ProfileValidationStatus::rejected);
    EXPECT_NE(error.find("structural fallback"), std::string::npos);
}

TEST_F(ProfileDisplays, PrimitivePreparationCapturesTypedRecordCandidatesWithoutWriting)
{
    std::ofstream{package / "propsets.smalls"} << R"(
from core.types import { ResRef, resref };
[[value_type]] type Entry { key: int; active: bool; resource: ResRef; weight: float; };
[[propset(Item)]] type State { value: int; records: array!(Entry); };
)";
    start(R"(
import core.replication as R;
import core.array as A;
from core.replication import { DerivedRecords };
from core.types import { ResRef, resref };
from display_test.propsets import { State, Entry };
fn initialize(owner: object) {
    var state = get_propset!(State)(owner);
    A.push(state.records, Entry {key = 5, active = true, resource = resref("old"), weight = -0.0});
}
fn derive(indices: array!(int), owners: array!(object), schemas: array!(string), fields: array!(string),
    elements: array!(int), kinds: array!(int), reads: array!(bool), cuts: array!(int),
    before_i: array!(int), after_i: array!(int), before_f: array!(float), after_f: array!(float),
    before_b: array!(bool), after_b: array!(bool)): array!(array!(Entry)) {
    if (after_i[0] == 6) { return {}; }
    var result: array!(array!(Entry)) = {};
    for (var i = 0; i < A.len(indices); i += 1) {
        var index = indices[i];
        var values: array!(Entry) = {Entry {key = after_i[index], active = false, resource = resref("new"), weight = 1.25}};
        if (after_i[0] == 7) {
            for (var j = 0; j < 3000; j += 1) { A.push(values, values[0]); }
        }
        A.push(result, values);
    }
    return result;
}
fn prepare_primitive_assignments(owners: array!(object), schemas: array!(string), fields: array!(string),
    elements: array!(int), kinds: array!(int), reads: array!(bool), cuts: array!(int),
    before_i: array!(int), after_i: array!(int), before_f: array!(float), after_f: array!(float),
    before_b: array!(bool), after_b: array!(bool)): R.PrimitivePreparation {
    var selected: array!(DerivedRecords) = {
        DerivedRecords {row = 0, schema = "display_test.propsets.State", field = "records", source = "derive"}
    };
    if (A.len(owners) == 2) {
        A.push(selected, DerivedRecords {row = 1, schema = "display_test.propsets.State", field = "records", source = "derive"});
    }
    if (after_i[0] == 2) { A.push(selected, selected[0]); }
    if (after_i[0] == 3) {
        selected[0] = DerivedRecords {row = 1, schema = "display_test.propsets.State", field = "records", source = "derive"};
    }
    if (after_i[0] == 4) {
        selected[0] = DerivedRecords {row = 0, schema = "nwn1.propsets.State", field = "records", source = "derive"};
    }
    if (after_i[0] == 5) {
        selected[0] = DerivedRecords {row = 0, schema = "display_test.propsets.State", field = "records", source = "missing"};
    }
    return R.primitive_preparation(R.validation_accepted, "", selected);
}
)");
    auto& runtime = kernel::runtime();
    const auto type = runtime.type_id("display_test.propsets.State", false);
    const auto owner = kernel::objects().make<Item>()->handle();
    ASSERT_TRUE(runtime.execute_script("display_test.profile", "initialize", {smalls::Value::make_object(owner)}).ok());
    const std::array requests{smalls::PropsetFieldRequest{type, 0}};
    smalls::PropsetFieldBindings bindings;
    ASSERT_TRUE(runtime.describe_propset_fields(requests, bindings, error)) << error;
    const std::array rows{smalls::ProfilePrimitiveCandidate{owner, 0, 0, 0, 0}};
    const std::array<int32_t, 1> before{0};
    std::array<int32_t, 1> after{1};
    std::vector<smalls::ProfileRecordCandidate> output;
    const auto prepare = [&] {
        return runtime.profile_prepare_primitive_assignments(bindings, rows, {before, {}, {}}, {after, {}, {}}, output, error);
    };
    ASSERT_TRUE(prepare()) << error;
    ASSERT_EQ(output.size(), 1u);
    EXPECT_EQ(output[0].owner, owner);
    EXPECT_EQ(output[0].schema, type);
    EXPECT_EQ(output[0].field, 1u);
    EXPECT_EQ(output[0].generation, runtime.propset_generation());
    EXPECT_EQ(output[0].expected.integers, (std::vector<int32_t>{5}));
    EXPECT_EQ(output[0].desired.integers, (std::vector<int32_t>{1}));
    EXPECT_EQ(output[0].desired.booleans, (std::vector<uint8_t>{0}));
    EXPECT_EQ(output[0].desired.strings, (std::vector<std::string>{"new"}));
    EXPECT_EQ(output[0].desired.reals, (std::vector<float>{1.25f}));
    const auto expected = output[0].expected;
    const auto desired = output[0].desired;
    for (int mode = 2; mode <= 7; ++mode) {
        after[0] = mode;
        EXPECT_FALSE(prepare()) << mode;
        ASSERT_EQ(output.size(), 1u);
        EXPECT_EQ(output[0].expected, expected);
        EXPECT_EQ(output[0].desired, desired);
    }
    after[0] = 1;
    ASSERT_TRUE(prepare()) << error;
    EXPECT_EQ(output[0].expected, expected); // No provider/capture mutated native records.
    const auto second = kernel::objects().make<Item>()->handle();
    ASSERT_TRUE(runtime.execute_script("display_test.profile", "initialize", {smalls::Value::make_object(second)}).ok());
    const std::array batch_rows{rows[0], smalls::ProfilePrimitiveCandidate{second, 0, 0, 1, 1}};
    const std::array<int32_t, 2> batch_before{0, 0}, batch_after{1, 8};
    ASSERT_TRUE(runtime.profile_prepare_primitive_assignments(bindings, batch_rows,
        {batch_before, {}, {}}, {batch_after, {}, {}}, output, error))
        << error;
    ASSERT_EQ(output.size(), 2u);
    EXPECT_EQ(output[0].owner, owner);
    EXPECT_EQ(output[1].owner, second);
    EXPECT_EQ(output[1].expected, expected);
    EXPECT_EQ(output[0].desired.integers, (std::vector<int32_t>{1}));
    EXPECT_EQ(output[1].desired.integers, (std::vector<int32_t>{8}));
}

TEST(NwnPrimitiveValidation, ItemModelOptionsPreserveNativeRowsAndRejectUnavailableSelections)
{
    using namespace nw::smalls;
    auto& runtime = kernel::runtime();
    auto& objects = kernel::objects();
    auto* item = objects.load_file<Item>("test_data/user/development/cloth028.uti");
    ASSERT_NE(item, nullptr);
    const auto owner = item->handle();
    auto cleanup = scope_exit([&] { objects.destroy(owner); });
    nlohmann::json before, after;
    ASSERT_TRUE(serialize(item, before, SerializationProfile::blueprint));
    auto* script = runtime.load_module_from_source("test.item_model_options", R"(
import core.array as A;
import nwn1.appearance_authoring as Authoring;
import nwn1.item as Items;
fn check(owner: Item, part: int, axis: int): bool {
    var native = Items.get_item_model_editor_options(owner, part, axis);
    var batches = Authoring.item_model_options({owner}, {{part, axis}});
    if (A.len(batches) != 1 || A.len(batches[0]) != A.len(native)) { return false; }
    var rows = batches[0];
    if (A.len(rows) > 256) { return false; }
    for (var i = 0; i < A.len(rows); i += 1) {
        if (rows[i].value != native[i].value || rows[i].packed_value != native[i].packed_value
            || rows[i].label != native[i].label || rows[i].detail != native[i].detail) { return false; }
    }
    return true;
}
fn first_part(owner: Item): int { return Items.get_item_editor_parts(owner)[0].part; }
)");
    ASSERT_NE(script, nullptr);
    ASSERT_EQ(script->errors(), 0);
    auto value = Value::make_object(owner);
    value.type_id = runtime.object_subtype_for_tag(owner.type);
    const auto part = runtime.execute_script(script, "first_part", {value});
    ASSERT_TRUE(part.ok()) << part.error_message;
    const auto checked = runtime.execute_script(script, "check", {value, part.value, Value::make_int(0)});
    ASSERT_TRUE(checked.ok()) << checked.error_message;
    EXPECT_TRUE(checked.value.data.bval);
    std::string error;
    Runtime::ScopedRoots roots{runtime, 32};
    std::vector<ProfileRecordView> declarations;
    std::vector<Value> sources;
    ProfileRecordSelection selection{owner, "appearance_item_model_options", PropsetClient::toolset, {part.value.data.ival, 0}};
    ASSERT_TRUE(runtime.profile_record_sources({&selection, 1}, declarations, sources, roots, error)) << error;
    ASSERT_EQ(declarations.size(), 1u);
    EXPECT_EQ(declarations[0].fields.size(), 4u);
    for (auto arguments : {std::vector<int32_t>{-1, 0}, std::vector<int32_t>{19, 0}, std::vector<int32_t>{0, 2}, std::vector<int32_t>{0}}) {
        selection.arguments = arguments;
        EXPECT_FALSE(runtime.profile_record_sources({&selection, 1}, declarations, sources, roots, error));
    }
    selection.arguments = {part.value.data.ival, 0};
    selection.client = PropsetClient::game;
    EXPECT_FALSE(runtime.profile_record_sources({&selection, 1}, declarations, sources, roots, error));
    ASSERT_TRUE(serialize(item, after, SerializationProfile::blueprint));
    EXPECT_EQ(before, after);
}

TEST(NwnPrimitiveValidation, ItemVisualCandidatesAndForwardPolicyRoundtripWithStructuralHistory)
{
    using namespace nw::smalls;
    using namespace nw::server;
    auto& runtime = kernel::runtime();
    auto& objects = kernel::objects();
    auto* item = objects.load_file<Item>("test_data/user/development/cloth028.uti");
    ASSERT_NE(item, nullptr);
    const auto owner = item->handle();
    auto cleanup = scope_exit([&] { objects.destroy(owner); });

    std::string error;
    std::vector<PropsetViewDefinition> views;
    std::vector<ProfileRecordView> records;
    std::vector<PropsetAssignmentDefinition> assignments;
    ASSERT_TRUE(runtime.profile_replication_views(views, error)) << error;
    ASSERT_TRUE(runtime.profile_record_views(records, error)) << error;
    ASSERT_TRUE(runtime.profile_propset_assignments(assignments, error)) << error;
    PropsetViewBindings compiled;
    ASSERT_TRUE(declare_propset_views(runtime, 77, 1, views, compiled, error, records, assignments)) << error;
    const auto& propsets = compiled.fields();
    TextBindings texts;
    ASSERT_TRUE(declare_text_assignments(runtime, 77, 1, {}, texts, error)) << error;
    PropsetVersions primitive_versions;
    ObjectFieldVersions text_versions;
    ASSERT_TRUE(bind_propset_versions(runtime, propsets, {}, primitive_versions, error)) << error;
    ASSERT_TRUE(bind_object_field_versions(runtime, texts, {}, text_versions, error)) << error;

    const auto find_field = [&](std::string_view field_name) -> PropsetGrantedField {
        const auto& schemas = propsets.manifest().schemas;
        const auto schema = std::ranges::find(schemas, item_visuals_schema_name, &PropsetSchema::name);
        EXPECT_NE(schema, schemas.end());
        if (schema == schemas.end()) { return PropsetGrantedField{ObjectHandle{}, 0, 0}; }
        const auto field = std::ranges::find(schema->fields, field_name, &PropsetSchemaField::name);
        EXPECT_NE(field, schema->fields.end());
        return {owner, uint32_t(schema - schemas.begin() + 1), uint32_t(field - schema->fields.begin() + 1)};
    };
    const auto model_parts_target = find_field("model_parts");
    const auto model_colors_target = find_field("model_colors");
    const auto part_colors_target = find_field("part_colors");
    ASSERT_NE(model_parts_target.schema, 0u);
    ASSERT_NE(model_colors_target.schema, 0u);
    ASSERT_NE(part_colors_target.schema, 0u);

    auto* script = runtime.load_module_from_source("test.item_visual_candidates", R"(
import core.array as A;
import nwn1.item as Items;
fn first_part(owner: Item): int { return Items.get_item_editor_parts(owner)[0].part; }
fn alternate_option(owner: Item, part: int): int {
    var current = Items.get_visual_model_part(owner, part);
    for (var row in Items.get_item_model_editor_options(owner, part, 0)) {
        if (row.packed_value != current) { return row.packed_value; }
    }
    return -1;
}
)");
    ASSERT_NE(script, nullptr);
    ASSERT_EQ(script->errors(), 0);
    auto item_val = Value::make_object(owner);
    item_val.type_id = runtime.object_subtype_for_tag(owner.type);
    const auto part_res = runtime.execute_script(script, "first_part", {item_val});
    ASSERT_TRUE(part_res.ok()) << part_res.error_message;
    const int32_t part = part_res.value.data.ival;
    const auto opt_res = runtime.execute_script(script, "alternate_option", {item_val, Value::make_int(part)});
    ASSERT_TRUE(opt_res.ok()) << opt_res.error_message;
    const int32_t alternate = opt_res.value.data.ival;
    ASSERT_GE(alternate, 0);

    // 1. Candidate record sources: model, reset, global color, per-part color + invalid rejections.
    Runtime::ScopedRoots roots{runtime, 32};
    std::vector<ProfileRecordView> decls;
    std::vector<Value> sources;
    const std::array valid_selections{
        ProfileRecordSelection{owner, "appearance_item_model_candidates", PropsetClient::toolset, {part, alternate}},
        ProfileRecordSelection{owner, "appearance_item_reset_candidates", PropsetClient::toolset, {part}},
        ProfileRecordSelection{owner, "appearance_item_reset_candidates", PropsetClient::toolset, {-1}},
        ProfileRecordSelection{owner, "appearance_item_color_candidates", PropsetClient::toolset, {-1, 0, 42}},
        ProfileRecordSelection{owner, "appearance_item_color_candidates", PropsetClient::toolset, {part, 0, 255}}};
    for (const auto& sel : valid_selections) {
        ASSERT_TRUE(runtime.profile_record_sources({&sel, 1}, decls, sources, roots, error)) << sel.view << ": " << error;
        ASSERT_EQ(decls.size(), 1u);
    }
    const std::array invalid_selections{
        ProfileRecordSelection{owner, "appearance_item_model_candidates", PropsetClient::toolset, {part, 9999}},
        ProfileRecordSelection{owner, "appearance_item_model_candidates", PropsetClient::toolset, {99, 1}},
        ProfileRecordSelection{owner, "appearance_item_color_candidates", PropsetClient::toolset, {-1, 0, 255}},
        ProfileRecordSelection{owner, "appearance_item_color_candidates", PropsetClient::toolset, {-1, 0, 200}},
        ProfileRecordSelection{owner, "appearance_item_reset_candidates", PropsetClient::toolset, {99}}};
    for (const auto& sel : invalid_selections) {
        EXPECT_FALSE(runtime.profile_record_sources({&sel, 1}, decls, sources, roots, error)) << sel.view;
    }

    // 2. Capture, forward-validate, commit, reject invalid forward value, and structurally undo/redo.
    const std::array grants{
        PropsetRequestedField{model_colors_target, 0, 6},
        PropsetRequestedField{model_parts_target, 0, 19},
        PropsetRequestedField{part_colors_target, 0, 114}};
    const std::array requests{
        PropsetRequestedField{model_colors_target, 0, 1},
        PropsetRequestedField{model_parts_target, uint32_t(part), 1}};
    ObjectAssignmentBatch batch;
    ASSERT_TRUE(capture_object_assignments(runtime, kernel::strings(), propsets, texts, grants, {},
        primitive_versions, text_versions, requests, {}, batch, error))
        << error;
    const int32_t original_color = batch.propsets.expected.integers[0];
    const int32_t original_part = batch.propsets.expected.integers[1];
    const int32_t desired_color = original_color == 42 ? 43 : 42;

    // Invalid global color (255 is inherit-only for per-part, forbidden for global) rejected by forward policy!
    batch.propsets.desired.integers = {255, alternate};
    PreparedObjectAssignments prepared;
    AdmissionFailure failure = AdmissionFailure::none;
    EXPECT_FALSE(prepare_object_assignments(runtime, kernel::strings(), propsets, texts, grants, {},
        primitive_versions, text_versions, batch, prepared, error, &failure));
    EXPECT_EQ(failure, AdmissionFailure::rejected);

    // Valid edit commits and updates native ObjectItemVisualState.
    batch.propsets.desired.integers = {desired_color, alternate};
    ASSERT_TRUE(prepare_object_assignments(runtime, kernel::strings(), propsets, texts, grants, {},
        primitive_versions, text_versions, batch, prepared, error, &failure))
        << error;
    ObjectAssignmentEffects effects;
    ASSERT_TRUE(publish_object_assignments(runtime, kernel::strings(), primitive_versions, text_versions, std::move(prepared), effects));
    EXPECT_EQ(objects.components().find_item_visuals(owner)->model_colors[0], uint8_t(desired_color));
    EXPECT_EQ(objects.components().find_item_visuals(owner)->model_parts[part], uint16_t(alternate));

    // Structural undo restores exact original values.
    ObjectAssignmentBatch reversed;
    ASSERT_TRUE(reverse_object_assignments(propsets, texts, effects, reversed, error)) << error;
    ASSERT_TRUE(prepare_object_assignments(runtime, kernel::strings(), propsets, texts, grants, {},
        primitive_versions, text_versions, reversed, prepared, error, &failure,
        {}, {}, {}, {}, nullptr, {}, {}, {}, ObjectAssignmentOrigin::retained_history))
        << error;
    ASSERT_TRUE(publish_object_assignments(runtime, kernel::strings(), primitive_versions, text_versions, std::move(prepared), effects));
    EXPECT_EQ(objects.components().find_item_visuals(owner)->model_colors[0], uint8_t(original_color));
    EXPECT_EQ(objects.components().find_item_visuals(owner)->model_parts[part], uint16_t(original_part));
}

TEST(NwnPrimitiveValidation, ItemPropertyCandidatesAndForwardPolicyRoundtripWithStructuralHistory)
{
    using namespace nw::smalls;
    using namespace nw::server;
    auto& runtime = kernel::runtime();
    auto& objects = kernel::objects();
    auto* item = objects.load_file<Item>("test_data/user/development/cloth028.uti");
    ASSERT_NE(item, nullptr);
    const auto owner = item->handle();
    auto cleanup = scope_exit([&] { objects.destroy(owner); });

    // Seed one legacy/imported property with a non-empty tag so we can prove
    // removing and undoing it preserves its exact tag structurally.
    const ItemProperty legacy_entry{
        .type = 1,
        .subtype = 0,
        .cost_table = 2,
        .cost_value = 1,
        .param_table = 255,
        .param_value = 255,
        .tag = "legacy_tag_preserved",
    };
    ASSERT_TRUE(objects.components().set_item_properties(owner, {&legacy_entry, 1}));

    std::string error;
    std::vector<PropsetViewDefinition> views;
    std::vector<ProfileRecordView> records;
    std::vector<PropsetAssignmentDefinition> assignments;
    ASSERT_TRUE(runtime.profile_replication_views(views, error)) << error;
    ASSERT_TRUE(runtime.profile_record_views(records, error)) << error;
    ASSERT_TRUE(runtime.profile_propset_assignments(assignments, error)) << error;
    PropsetViewBindings compiled;
    ASSERT_TRUE(declare_propset_views(runtime, 78, 1, views, compiled, error, records, assignments)) << error;
    const auto& propsets = compiled.fields();
    TextBindings texts;
    ASSERT_TRUE(declare_text_assignments(runtime, 78, 1, {}, texts, error)) << error;
    PropsetVersions primitive_versions;
    ObjectFieldVersions text_versions;
    ASSERT_TRUE(bind_propset_versions(runtime, propsets, {}, primitive_versions, error)) << error;
    ASSERT_TRUE(bind_object_field_versions(runtime, texts, {}, text_versions, error)) << error;

    const auto& schemas = propsets.manifest().schemas;
    const auto schema = std::ranges::find(schemas, item_properties_schema_name, &PropsetSchema::name);
    ASSERT_NE(schema, schemas.end());
    const auto field = std::ranges::find(schema->fields, item_properties_field_name, &PropsetSchemaField::name);
    ASSERT_NE(field, schema->fields.end());
    const PropsetGrantedField target{owner, uint32_t(schema - schemas.begin() + 1), uint32_t(field - schema->fields.begin() + 1)};
    const std::array record_grants{target};

    // Query available item properties and add/set/remove candidates via Smalls profile views.
    auto* script = runtime.load_module_from_source("test.item_property_candidates", R"(
import core.array as A;
import nwn1.profile as Profile;
fn available_first_type(obj: object): int {
    var rows = Profile.item_available_property_records({obj}, {{}});
    if (A.len(rows) != 1 || A.len(rows[0]) == 0) { return -1; }
    return rows[0][0].prop_type;
}
fn add_count(obj: object, prop_type: int): int {
    var rows = Profile.item_property_add_records({obj}, {{prop_type}});
    return A.len(rows[0]);
}
fn remove_count(obj: object, index: int): int {
    var rows = Profile.item_property_remove_records({obj}, {{index}});
    return A.len(rows[0]);
}
)");
    ASSERT_NE(script, nullptr);
    auto obj_val = Value::make_object(owner);
    obj_val.type_id = runtime.object_type();
    const auto first_type_res = runtime.execute_script("test.item_property_candidates", "available_first_type", {obj_val});
    ASSERT_TRUE(first_type_res.ok()) << first_type_res.error_message;
    const int32_t allowed_type = first_type_res.value.data.ival;
    ASSERT_GE(allowed_type, 0);
    const auto add_res = runtime.execute_script("test.item_property_candidates", "add_count", {obj_val, Value::make_int(allowed_type)});
    ASSERT_TRUE(add_res.ok()) << add_res.error_message;
    EXPECT_EQ(add_res.value.data.ival, 2);
    const auto rem_res = runtime.execute_script("test.item_property_candidates", "remove_count", {obj_val, Value::make_int(0)});
    ASSERT_TRUE(rem_res.ok()) << rem_res.error_message;
    EXPECT_EQ(rem_res.value.data.ival, 0);

    // Capture current record array (1 legacy row with tag) and remove it via forward admission.
    ObjectAssignmentBatch batch;
    ASSERT_TRUE(capture_object_assignments(runtime, kernel::strings(), propsets, texts, {}, {},
        primitive_versions, text_versions, {}, {}, batch, error))
        << error;
    ASSERT_TRUE(capture_propset_record_assignments(runtime, propsets, record_grants, primitive_versions,
        record_grants, batch.records, error))
        << error;
    ASSERT_EQ(batch.records.fields.size(), 1u);
    ASSERT_EQ(batch.records.fields[0].expected.count, 1u);
    EXPECT_EQ(batch.records.fields[0].expected.strings[0], "legacy_tag_preserved");

    // Forward edit adding a row with a non-empty tag must reject under forward edit policy!
    auto bad_batch = batch;
    auto& bad_desired = bad_batch.records.fields[0].desired;
    bad_desired.count = bad_desired.total = 2;
    bad_desired.integers = {1, allowed_type, 0, 0, 2, 0, 1, 0, 255, 255, 255, 255};
    for (size_t c = 0; c < 6; ++c) {
        bad_desired.columns[c].offset = uint32_t(c * 2);
    }
    bad_desired.strings = {"legacy_tag_preserved", "forged_tag"};
    PreparedObjectAssignments prepared;
    AdmissionFailure failure = AdmissionFailure::none;
    EXPECT_FALSE(validate_propset_record_assignments(runtime, propsets, record_grants,
        primitive_versions, bad_batch.records, error, &failure, true));
    EXPECT_EQ(failure, AdmissionFailure::rejected);

    // Forward edit removing the legacy row succeeds under both forward policy and admission!
    auto& desired = batch.records.fields[0].desired;
    desired.count = desired.total = 0;
    desired.integers.clear();
    desired.strings.clear();
    for (auto& col : desired.columns) {
        col.offset = 0;
    }
    ASSERT_TRUE(validate_propset_record_assignments(runtime, propsets, record_grants,
        primitive_versions, batch.records, error, &failure, true))
        << error;
    ASSERT_TRUE(prepare_object_assignments(runtime, kernel::strings(), propsets, texts, {}, {},
        primitive_versions, text_versions, batch, prepared, error, &failure,
        {}, {}, {}, {}, nullptr, {}, {}, {}, ObjectAssignmentOrigin::edit, record_grants))
        << error;
    ObjectAssignmentEffects effects;
    ASSERT_TRUE(publish_object_assignments(runtime, kernel::strings(), primitive_versions, text_versions, std::move(prepared), effects));
    EXPECT_TRUE(objects.components().find_item_properties(owner)->entries.empty());

    // Structural undo restores the exact legacy row INCLUDING its non-empty tag!
    ObjectAssignmentBatch reversed;
    ASSERT_TRUE(reverse_object_assignments(propsets, texts, effects, reversed, error)) << error;
    ASSERT_TRUE(prepare_object_assignments(runtime, kernel::strings(), propsets, texts, {}, {},
        primitive_versions, text_versions, reversed, prepared, error, &failure,
        {}, {}, {}, {}, nullptr, {}, {}, {}, ObjectAssignmentOrigin::retained_history, record_grants))
        << error;
    ASSERT_TRUE(publish_object_assignments(runtime, kernel::strings(), primitive_versions, text_versions, std::move(prepared), effects));
    const auto* restored = objects.components().find_item_properties(owner);
    ASSERT_NE(restored, nullptr);
    ASSERT_EQ(restored->entries.size(), 1u);
    EXPECT_EQ(restored->entries[0].type, legacy_entry.type);
    EXPECT_EQ(restored->entries[0].cost_table, legacy_entry.cost_table);
    EXPECT_EQ(restored->entries[0].cost_value, legacy_entry.cost_value);
    EXPECT_EQ(restored->entries[0].tag, "legacy_tag_preserved");
}
