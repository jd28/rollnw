#include "server_checkpoint_allocations.hpp"
#include "server_propset_admission_fixtures.hpp"
#include "test_kernel_restore.hpp"

#include <nw/kernel/Kernel.hpp>
#include <nw/objects/Creature.hpp>
#include <nw/objects/Item.hpp>
#include <nw/objects/Module.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/server/propset_assignments.hpp>
#include <nw/server/propset_replica.hpp>
#include <nw/server/propset_replication.hpp>
#include <nw/smalls/PropsetPool.hpp>
#include <nw/smalls/Smalls.hpp>
#include <nw/smalls/propset_records.hpp>
#include <nw/smalls/propset_snapshot.hpp>
#include <nw/smalls/runtime.hpp>
#include <nw/util/scope_exit.hpp>

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>

namespace {
using namespace nw;
using namespace nw::smalls;
using namespace nw::server;

// Required bootstrap contract, unrelated to the selected profile's propsets.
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
    var result: Attack; return result;
}
fn resolve_attack_cooldown_ticks(_attacker: Creature, _ticks: int): int { return 1; }
)";
constexpr auto schemas = R"(
from core.types import { ResRef };
type Sigil(int);
[[value_type]]
type Pair { x: int; y: float; };
[[propset(Creature)]]
type Resonance {
    sigil: Sigil; charge: int; awake: bool; phase: float;
    bands: int[3]; waves: float[2]; switches: bool[2];
    history: array!(Sigil); samples: array!(float); gates: array!(bool);
    note: string; target: object;
    sigils: Sigil[2]; records: array!(Pair);
    resources: array!(ResRef);
};
[[propset]]
type Optional { value: int; history: array!(int); };
)";

class PropsetSnapshots : public ::testing::Test {
protected:
    std::filesystem::path package = std::filesystem::path{"stdlib"} / "snapshot_test";
    ConfigOptions original;
    std::string error;
    ObjectHandle owner;
    TypeID schema;
    PropsetFieldBindings bindings;
    PropsetSnapshot snapshot;

    void SetUp() override
    {
        nw::test::defer_game_services_restore();
        original = kernel::config().options();
        kernel::services().shutdown();
        std::filesystem::create_directories(package / "data_specs");
        std::ofstream{package / "resources.json"} << "[]";
        std::ofstream{package / "package.json"} << R"({"name":"snapshot-test","version":"1.0.0"})";
        std::ofstream{package / "propsets.smalls"} << schemas;
        std::ofstream{package / "combat.smalls"} << combat;
        std::ofstream{package / "profile.smalls"} << R"(
fn init(): bool { return true; }
fn object_instantiated(_obj: object) {}
fn match_qualifier(_obj: object, _type: int, _subtype: int, _match: int, _value: int): bool { return true; }
)";
        ConfigOptions options;
        options.profile = "snapshot_test";
        options.include_install = options.include_user = false;
        kernel::config().initialize(std::move(options));
        kernel::config().set_init_module("");
        ASSERT_NO_THROW(kernel::services().start());
        owner = kernel::objects().make<Creature>()->handle();
        schema = kernel::runtime().type_id("snapshot_test.propsets.Resonance", false);
        ASSERT_NE(schema, invalid_type_id);
    }
    void TearDown() override
    {
        kernel::services().shutdown();
        std::filesystem::remove_all(package);
        kernel::config().initialize(original);
    }
    uint32_t field(std::string_view name)
    {
        return kernel::runtime().get_struct_def(schema)->field_index(name);
    }
    Value source()
    {
        return kernel::runtime().find_propset_ref(schema, owner);
    }
    void bind(std::initializer_list<std::string_view> names)
    {
        std::vector<PropsetFieldRequest> requests;
        for (auto name : names) {
            requests.push_back({schema, field(name)});
        }
        ASSERT_TRUE(kernel::runtime().describe_propset_fields(requests, bindings, error)) << error;
    }
    void write(std::string_view name, Value value, uint32_t index = 0)
    {
        auto& rt = kernel::runtime();
        const auto& member = rt.get_struct_def(schema)->fields[field(name)];
        TypeID type = member.type_id;
        if (rt.get_type(type)->type_kind == TK_fixed_array) {
            type = rt.get_type(type)->type_params[0].as<TypeID>();
        }
        value.type_id = type;
        ASSERT_TRUE(rt.write_value_field_at_offset(source(), member.offset + index * rt.get_type(type)->size, type, value));
    }
    void array(std::string_view name, std::vector<Value> values)
    {
        auto& rt = kernel::runtime();
        const auto& member = rt.get_struct_def(schema)->fields[field(name)];
        const TypeID element = rt.get_type(member.type_id)->type_params[0].as<TypeID>();
        for (auto& value : values) {
            value.type_id = element;
        }
        ASSERT_TRUE(rt.replace_propset_component_array(source(), field(name), values));
    }
    bool capture(std::span<const PropsetFieldSelection> selections)
    {
        return kernel::runtime().capture_propset_fields(bindings, selections, snapshot, error);
    }
    void restart(std::string_view declarations)
    {
        kernel::services().shutdown();
        std::ofstream{package / "propsets.smalls"} << declarations;
        ASSERT_NO_THROW(kernel::services().start());
        owner = kernel::objects().make<Creature>()->handle();
        schema = kernel::runtime().type_id("snapshot_test.propsets.Resonance", false);
    }
    void expect_unchanged_failure(std::span<const PropsetFieldSelection> selections)
    {
        const auto previous = snapshot;
        EXPECT_FALSE(capture(selections));
        EXPECT_FALSE(error.empty());
        EXPECT_EQ(previous.fields, snapshot.fields);
        EXPECT_EQ(previous.integers, snapshot.integers);
        EXPECT_EQ(previous.reals, snapshot.reals);
        EXPECT_EQ(previous.booleans, snapshot.booleans);
    }
};

constexpr auto view_hook = R"(
import core.replication as R;
from core.replication import { View };
fn replication_views(): array!(R.View) {
    var state = "snapshot_test.propsets.Resonance";
    return {View {name = "status", fields = {
        R.field(state, "charge", R.shared),
        R.field(state, "awake", R.game),
        R.field(state, "history", R.toolset, 8),
    }}};
}
)";

TEST_F(PropsetSnapshots, DeclaredViewsShareFieldsButKeepToolsetDataOutOfGameCaptures)
{
    std::ofstream{package / "profile.smalls", std::ios::app} << view_hook;
    restart(schemas);
    auto& rt = kernel::runtime();
    std::vector<PropsetViewDefinition> declarations;
    ASSERT_TRUE(rt.profile_replication_views(declarations, error)) << error;
    ASSERT_EQ(declarations.size(), 1);
    ASSERT_EQ(declarations[0].fields.size(), 3); // Shared field is declared once.
    PropsetViewBindings information;
    ASSERT_TRUE(declare_propset_views(rt, 41, 5, declarations, information, error)) << error;
    ASSERT_EQ(information.views().size(), 1);
    EXPECT_EQ(information.views()[0].name, "status");
    EXPECT_EQ(rt.type_id("nwn1.propsets.CreatureHealth", false), invalid_type_id);
    write("charge", Value::make_int(23));
    write("awake", Value::make_bool(true));
    array("history", {Value::make_int(101), Value::make_int(202), Value::make_int(303)});
    const auto* header = reinterpret_cast<const PropsetHeader*>(source().data.propset_ptr);
    const auto dirty = header->dirty_bits;
    const auto flags = header->flags;
    PropsetViewSelection selection{owner, 1, PropsetClient::game, 1, 2};
    PropsetCaptureRequest game, toolset;
    ASSERT_TRUE(select_propset_views(information, 7, {&selection, 1}, game, error)) << error;
    selection.client = PropsetClient::toolset;
    ASSERT_TRUE(select_propset_views(information, 7, {&selection, 1}, toolset, error)) << error;
    ASSERT_EQ(game.fields.size(), 2);
    ASSERT_EQ(toolset.fields.size(), 2);
    EXPECT_EQ(game.fields[1].target, toolset.fields[0].target); // charge
    EXPECT_EQ(toolset.fields[0].first, 0);                      // Scalar isn't paged.
    EXPECT_EQ(toolset.fields[0].count, 1);
    EXPECT_EQ(toolset.fields[1].first, 1);
    EXPECT_EQ(toolset.fields[1].count, 2);
    std::vector<PropsetGrantedField> targets;
    for (const auto& page : game.fields) {
        targets.push_back(page.target);
    }
    PropsetReadGrant game_grant, toolset_grant;
    ASSERT_TRUE(grant_propset_fields(information.fields(), 7, targets, game_grant, error));
    targets.clear();
    for (const auto& page : toolset.fields) {
        targets.push_back(page.target);
    }
    ASSERT_TRUE(grant_propset_fields(information.fields(), 7, targets, toolset_grant, error));
    PropsetBaseline game_data, toolset_data;
    ASSERT_TRUE(capture_propset_baselines(rt, information.fields(), game_grant, {&game, 1}, 7, {&game_data, 1}, error)) << error;
    ASSERT_TRUE(capture_propset_baselines(rt, information.fields(), toolset_grant, {&toolset, 1}, 7, {&toolset_data, 1}, error)) << error;
    EXPECT_EQ(game_data.integers, (std::vector<int32_t>{23}));
    EXPECT_EQ(game_data.booleans, (std::vector<uint8_t>{1}));
    EXPECT_EQ(toolset_data.integers, (std::vector<int32_t>{23, 202, 303}));
    EXPECT_TRUE(toolset_data.booleans.empty());
    const auto prior = game_data;
    EXPECT_FALSE(capture_propset_baselines(rt, information.fields(), game_grant, {&toolset, 1}, 7, {&game_data, 1}, error));
    EXPECT_EQ(game_data, prior); // Selecting toolset is not a permission grant.
    EXPECT_NE(error.find("access denied"), std::string::npos);
    EXPECT_EQ(header->dirty_bits, dirty);
    EXPECT_EQ(header->flags, flags);
    kernel::services().shutdown();
    EXPECT_EQ(toolset_data.integers, (std::vector<int32_t>{23, 202, 303}));
    EXPECT_EQ(information.views()[0].name, "status");
    const PropsetManifestView metadata{{41, 1, 7}, information.fields().manifest()};
    const PropsetBaselineView state{{41, 2, 7}, toolset_data};
    std::string metadata_bytes, state_bytes;
    ASSERT_TRUE(encode_propset_manifest_views({&metadata, 1}, {&metadata_bytes, 1}, error)) << error;
    ASSERT_TRUE(encode_propset_baseline_views({&state, 1}, {&state_bytes, 1}, error)) << error;
    const std::string_view metadata_wire = metadata_bytes, state_wire = state_bytes;
    PropsetManifestView decoded_metadata;
    PropsetBaselineView decoded_state;
    ASSERT_TRUE(decode_propset_manifest_views({&metadata_wire, 1}, {&decoded_metadata, 1}, error)) << error;
    ASSERT_TRUE(decode_propset_baseline_views({&state_wire, 1}, {&decoded_state, 1}, error)) << error;
    const ViewTransferKey metadata_key{ViewKind::propset_manifest, metadata.context};
    const ViewTransferKey state_key{ViewKind::propset_baseline, state.context};
    const ViewSnapshot metadata_snapshot = decoded_metadata, state_snapshot = decoded_state;
    PropsetReplica receiver;
    ASSERT_TRUE(install_propset_manifests({&metadata_key, 1}, {&metadata_snapshot, 1}, {&receiver, 1}, error)) << error;
    PropsetCaptureRequest remote_selection;
    ASSERT_TRUE(select_propset_views(receiver.manifest(), 7, {&selection, 1}, remote_selection, error)) << error;
    EXPECT_EQ(remote_selection, toolset); // No Runtime remains on either side of the decoded metadata.
    ASSERT_TRUE(install_propset_replicas({&state_key, 1}, {&toolset, 1}, {&state_snapshot, 1}, {&receiver, 1}, error)) << error;
    PropsetBaseline received;
    ASSERT_TRUE(read_propset_replicas({&receiver, 1}, {&toolset, 1}, {&received, 1}, error)) << error;
    EXPECT_EQ(received, toolset_data); // No server Runtime or receiver profile exists here.
}

TEST_F(PropsetSnapshots, ProfileViewDeclarationsSurviveCompactionAndMissingHookIsEmpty)
{
    std::vector<PropsetViewDefinition> declarations{{"old", {}}};
    ASSERT_TRUE(kernel::runtime().profile_replication_views(declarations, error)) << error;
    EXPECT_TRUE(declarations.empty());
    std::ofstream{package / "profile.smalls", std::ios::app} << view_hook;
    restart(schemas);
    auto& rt = kernel::runtime();
    auto* script = rt.get_module("snapshot_test.profile");
    ASSERT_NE(script, nullptr);
    script->discard_ast();
    script->discard_source();
    ASSERT_TRUE(rt.profile_replication_views(declarations, error)) << error;
    ASSERT_EQ(declarations.size(), 1);
    EXPECT_EQ(declarations[0].fields[2].maximum, 8);
    const auto before = declarations;
    kernel::services().shutdown();
    EXPECT_EQ(declarations, before);
}

TEST_F(PropsetSnapshots, InvalidProfileViewResultsPreserveOutputWithDeclarationContext)
{
    std::ofstream{package / "profile.smalls", std::ios::app} << R"(
import core.replication as R;
from core.replication import { View };
fn replication_views(): array!(R.View) {
    return {View {name = "broken", fields = {R.field("S", "f", 259)}}};
}
)";
    restart(schemas);
    std::vector<PropsetViewDefinition> declarations{{"previous", {}}};
    const auto before = declarations;
    EXPECT_FALSE(kernel::runtime().profile_replication_views(declarations, error));
    EXPECT_EQ(declarations, before);
    EXPECT_NE(error.find("broken"), std::string::npos);
    EXPECT_NE(error.find("clients"), std::string::npos);
}

TEST_F(PropsetSnapshots, CompilesViewUnionOnceAndRejectsConflictingDeclarationsAtomically)
{
    const PropsetViewField charge{"snapshot_test.propsets.Resonance", "charge", PropsetClient::shared};
    std::vector<PropsetViewDefinition> declarations{{"second", {charge}}, {"first", {charge}}};
    PropsetViewBindings information;
    auto& rt = kernel::runtime();
    ASSERT_TRUE(declare_propset_views(rt, 41, 5, declarations, information, error)) << error;
    ASSERT_EQ(information.views().size(), 2);
    EXPECT_EQ(information.views()[0].name, "first");
    EXPECT_EQ(information.fields().manifest().schemas[0].fields.size(), 1);
    const auto before = information.fields().manifest();
    declarations[1].fields[0].maximum = 7;
    EXPECT_FALSE(declare_propset_views(rt, 41, 6, declarations, information, error));
    EXPECT_EQ(information.fields().manifest(), before);
    EXPECT_NE(error.find("charge"), std::string::npos);
    declarations[1].fields[0] = charge;
    declarations[1].fields[0].field = "note"; // Strings need their own real consumer contract.
    EXPECT_FALSE(declare_propset_views(rt, 41, 6, declarations, information, error));
    EXPECT_EQ(information.fields().manifest(), before);
    EXPECT_NE(error.find("note"), std::string::npos);
    ASSERT_TRUE(declare_propset_views(rt, 41, 6, {}, information, error));
    EXPECT_TRUE(information.views().empty());
    EXPECT_TRUE(information.fields().manifest().schemas.empty());
}

TEST_F(PropsetSnapshots, PresentationOnlyDeclarationsNeedNoRawSchemaAndRejectEmptyViews)
{
    const PropsetViewDefinition declaration{"summary", {}, 2};
    PropsetViewBindings information;
    ASSERT_TRUE(declare_propset_views(kernel::runtime(), 41, 5, {&declaration, 1}, information, error)) << error;
    const auto saved = information.fields().manifest();
    EXPECT_TRUE(saved.schemas.empty());
    ASSERT_EQ(saved.views.size(), 1u);
    EXPECT_EQ(saved.views[0].presentation_clients, 2);
    EXPECT_TRUE(saved.views[0].fields.empty());
    auto invalid = declaration;
    invalid.presentation_clients = 0;
    EXPECT_FALSE(declare_propset_views(kernel::runtime(), 41, 6, {&invalid, 1}, information, error));
    EXPECT_EQ(information.fields().manifest(), saved);
    invalid.presentation_clients = 4;
    EXPECT_FALSE(declare_propset_views(kernel::runtime(), 41, 6, {&invalid, 1}, information, error));
    EXPECT_EQ(information.fields().manifest(), saved);
}

TEST_F(PropsetSnapshots, ViewSelectionBoundsAndOverlapsPreserveRequest)
{
    const PropsetViewDefinition declaration{"status", {{"snapshot_test.propsets.Resonance", "charge", PropsetClient::toolset}}};
    PropsetViewBindings information;
    ASSERT_TRUE(declare_propset_views(kernel::runtime(), 41, 5, {&declaration, 1}, information, error)) << error;
    PropsetViewSelection selection{owner, 1, PropsetClient::toolset};
    PropsetCaptureRequest request;
    ASSERT_TRUE(select_propset_views(information, 7, {&selection, 1}, request, error)) << error;
    const auto before = request;
    auto invalid = selection;
    invalid.client = PropsetClient::game;
    EXPECT_FALSE(select_propset_views(information, 7, {&invalid, 1}, request, error));
    invalid.client = PropsetClient::shared;
    EXPECT_FALSE(select_propset_views(information, 7, {&invalid, 1}, request, error));
    invalid = selection;
    invalid.view = 0;
    EXPECT_FALSE(select_propset_views(information, 7, {&invalid, 1}, request, error));
    invalid.view = 2;
    EXPECT_FALSE(select_propset_views(information, 7, {&invalid, 1}, request, error));
    invalid = selection;
    invalid.owner = kernel::objects().make<Item>()->handle();
    EXPECT_FALSE(select_propset_views(information, 7, {&invalid, 1}, request, error));
    invalid = selection;
    invalid.count = 129;
    EXPECT_FALSE(select_propset_views(information, 7, {&invalid, 1}, request, error));
    invalid.count = 0;
    EXPECT_FALSE(select_propset_views(information, 7, {&invalid, 1}, request, error));
    const std::array repeated{selection, selection};
    EXPECT_FALSE(select_propset_views(information, 7, repeated, request, error));
    EXPECT_FALSE(select_propset_views(information, UINT64_MAX, {&selection, 1}, request, error));
    EXPECT_FALSE(select_propset_views(information, 7, {}, request, error));
    EXPECT_EQ(request, before);
}

TEST_F(PropsetSnapshots, ViewExpansionHonorsArrayMaximumAndExistingCaptureRowLimit)
{
    std::string source = "[[propset(Creature)]] type Resonance {";
    PropsetViewDefinition wide{"wide", {}};
    for (size_t i = 0; i < 129; ++i) {
        const auto name = "field" + std::to_string(i);
        source += name + ": int;";
        wide.fields.push_back({"snapshot_test.propsets.Resonance", name});
    }
    source += "history: array!(int); };";
    restart(source);
    PropsetViewBindings views;
    ASSERT_TRUE(declare_propset_views(kernel::runtime(), 41, 5, {&wide, 1}, views, error)) << error;
    PropsetViewSelection selection{owner, 1, PropsetClient::game};
    PropsetCaptureRequest request{99, 99, 99, {}};
    const auto before = request;
    EXPECT_FALSE(select_propset_views(views, 7, {&selection, 1}, request, error));
    EXPECT_NE(error.find("128"), std::string::npos);
    EXPECT_EQ(request, before);
    const PropsetViewDefinition history{"history", {{"snapshot_test.propsets.Resonance", "history", PropsetClient::shared, 8}}};
    ASSERT_TRUE(declare_propset_views(kernel::runtime(), 41, 6, {&history, 1}, views, error)) << error;
    selection.first = 9;
    EXPECT_FALSE(select_propset_views(views, 7, {&selection, 1}, request, error));
    EXPECT_EQ(request, before);
    selection.first = 8;
    ASSERT_TRUE(select_propset_views(views, 7, {&selection, 1}, request, error)) << error;
    EXPECT_EQ(request.fields[0].first, 8); // An empty end page is a valid request.
    std::vector<PropsetViewSelection> too_many(17, selection);
    EXPECT_FALSE(select_propset_views(views, 7, too_many, request, error));
}

TEST(PropsetViewDeclarations, RejectsDuplicatesTextMasksBoundsAndOwnedStorage)
{
    std::string error;
    const PropsetViewDefinition view{"status", {{"p.State", "x", PropsetClient::shared}}};
    const auto check = [&](std::vector<PropsetViewDefinition> input) { return validate_propset_views(input, error); };
    EXPECT_TRUE(check({}));
    EXPECT_TRUE(check({view}));
    EXPECT_FALSE(check({view, view}));
    auto invalid = view;
    invalid.fields.push_back(invalid.fields[0]);
    EXPECT_FALSE(check({invalid}));
    invalid = view;
    invalid.fields[0].clients = static_cast<PropsetClient>(4);
    EXPECT_FALSE(check({invalid}));
    invalid = view;
    invalid.fields[0].maximum = 0;
    EXPECT_FALSE(check({invalid}));
    invalid.fields[0].maximum = 65537;
    EXPECT_FALSE(check({invalid}));
    invalid = view;
    invalid.name = "bad\xff";
    EXPECT_FALSE(check({invalid}));
    invalid.name = std::string("a\0b", 3);
    EXPECT_FALSE(check({invalid}));
    invalid.name.assign(257, 'a');
    EXPECT_FALSE(check({invalid}));
    invalid = view;
    invalid.fields.clear();
    EXPECT_FALSE(check({invalid}));
    invalid = view;
    invalid.fields.reserve(propset_views_bytes_limit / sizeof(PropsetViewField) + 1);
    EXPECT_FALSE(validate_propset_views({&invalid, 1}, error));
    EXPECT_FALSE(check(std::vector<PropsetViewDefinition>(257, view)));
    invalid = view;
    invalid.fields.resize(propset_bindings_fields_limit + 1, view.fields[0]);
    EXPECT_FALSE(check({invalid}));
}

TEST(PropsetAssignmentDeclarations, RejectsInvalidIdentifiersDuplicatesAndOwnedStorage)
{
    std::string error;
    const PropsetAssignmentDefinition row{"profile.State", "charge"};
    EXPECT_TRUE(validate_propset_assignments({}, error)) << error;
    EXPECT_TRUE(validate_propset_assignments({&row, 1}, error)) << error;
    const std::array distinct{row, PropsetAssignmentDefinition{"profile.State", "phase"},
        PropsetAssignmentDefinition{"profile.Other", "charge"}};
    EXPECT_TRUE(validate_propset_assignments(distinct, error)) << error;
    const std::array repeated{row, distinct[1], row};
    EXPECT_FALSE(validate_propset_assignments(repeated, error));
    EXPECT_NE(error.find("charge"), error.npos);

    const std::array invalid_text{std::string{}, std::string{"bad\xff"},
        std::string{"a\0b", 3}, std::string(257, 'a')};
    for (bool schema : {true, false}) {
        for (const auto& value : invalid_text) {
            auto invalid = row;
            (schema ? invalid.schema : invalid.field) = value;
            const auto before = invalid;
            EXPECT_FALSE(validate_propset_assignments({&invalid, 1}, error));
            EXPECT_FALSE(error.empty());
            EXPECT_EQ(invalid, before);
        }
        auto large = row;
        (schema ? large.schema : large.field).reserve(propset_views_bytes_limit);
        EXPECT_FALSE(validate_propset_assignments({&large, 1}, error));
        EXPECT_NE(error.find("1 MiB"), error.npos);
    }
    PropsetAssignmentDefinition boundary{std::string(256, 's'), {}};
    for (size_t i = 0; i < 128; ++i) {
        boundary.field += "\xc3\xa9";
    }
    EXPECT_TRUE(validate_propset_assignments({&boundary, 1}, error)) << error;
    std::vector<PropsetAssignmentDefinition> maximum;
    maximum.reserve(propset_bindings_fields_limit + 1);
    for (size_t i = 0; i < propset_bindings_fields_limit; ++i) {
        maximum.push_back({"profile.State", "field" + std::to_string(i)});
    }
    EXPECT_TRUE(validate_propset_assignments(maximum, error)) << error;
    maximum.push_back({"profile.State", "overflow"});
    EXPECT_FALSE(validate_propset_assignments(maximum, error));
    EXPECT_NE(error.find("4096"), error.npos);
}

TEST_F(PropsetSnapshots, AnnotatedAssignmentsUseSelectedProfileAndCanonicalText)
{
    std::ofstream{package / "profile.smalls", std::ios::app} << R"(
import core.replication as R;
from core.replication import { View };
fn replication_views(): array!(R.View) {
    return {View {name = "custom_editing", presentation_clients = R.toolset,
        fields = {}}};
}
)";
    restart(R"(
import core.types as T;
type Sigil(int);
[[propset(Creature)]] type Resonance {
    [[edit(-2, 8)]] sigil: Sigil;
    [[edit(0, 255)]] bands: int[3];
    [[edit]] awake: bool;
    [[edit]] phase: float;
    [[edit]] label: T.TextRef;
    untouched: int;
};
)");
    auto& runtime = kernel::runtime();
    auto* unrelated = runtime.load_module_from_source("other.propsets", R"(
[[propset]] type Foreign { [[edit]] value: int; };
)");
    ASSERT_NE(unrelated, nullptr);
    ASSERT_EQ(unrelated->errors(), 0);
    ASSERT_NE(runtime.get_or_compile_module(unrelated), nullptr);
    auto* nested = runtime.load_module_from_source("snapshot_test.propsets.extra", R"(
import core.types as T;
[[propset]] type Foreign {
    [[edit]] value: int;
    [[edit]] label: T.TextRef;
};
)");
    ASSERT_NE(nested, nullptr);
    ASSERT_NE(runtime.get_or_compile_module(nested), nullptr);
    ASSERT_NE(runtime.get_struct_def(runtime.type_id("snapshot_test.propsets.extra.Foreign", false)), nullptr);
    std::vector<PropsetAssignmentDefinition> assignments;
    ASSERT_TRUE(runtime.profile_propset_assignments(assignments, error)) << error;
    const std::vector<PropsetAssignmentDefinition> expected{
        {"snapshot_test.propsets.Resonance", "awake", 0, 1},
        {"snapshot_test.propsets.Resonance", "bands", 0, 255},
        {"snapshot_test.propsets.Resonance", "phase"},
        {"snapshot_test.propsets.Resonance", "sigil", -2, 8},
        {"snapshot_test.propsets.Resonance", "untouched"}};
    EXPECT_EQ(assignments, expected);
    std::vector<TextAssignmentDefinition> texts;
    ASSERT_TRUE(runtime.profile_text_assignments(texts, error)) << error;
    const std::vector<TextAssignmentDefinition> expected_texts{
        {"snapshot_test.propsets.Resonance.label", ObjectTextStorage::propset_text_ref,
            "snapshot_test.propsets.Resonance", "label"}};
    EXPECT_EQ(texts, expected_texts);
    std::vector<PropsetViewDefinition> views;
    ASSERT_TRUE(runtime.profile_replication_views(views, error)) << error;
    ASSERT_EQ(views.size(), 1u);
    EXPECT_EQ(views[0].name, "custom_editing");
    EXPECT_TRUE(views[0].fields.empty());
    PropsetViewBindings compiled;
    ASSERT_TRUE(declare_propset_views(runtime, 7, 9, views, compiled, error, {}, assignments)) << error;
    auto invalid_boolean = assignments;
    invalid_boolean[0].maximum = 2;
    EXPECT_FALSE(declare_propset_views(runtime, 7, 9, views, compiled, error, {}, invalid_boolean));
    ASSERT_TRUE(declare_propset_views(runtime, 7, 9, views, compiled, error, {}, assignments)) << error;
    auto* reader = runtime.load_module_from_source("test.edit_metadata_read", R"(
import core.object as O;
import core.array as A;
fn check(): bool {
    var schema = "snapshot_test.propsets.Resonance";
    var rows = O.describe_edit_fields({schema, schema, schema, "unknown", schema}, {"sigil", "bands", "untouched", "field", "awake"});
    var empty = O.describe_edit_fields({}, {});
    return A.len(empty) == 0 && A.len(rows) == 5 && rows[0].editable
        && rows[0].minimum == -2 && rows[0].maximum == 8
        && rows[1].editable && rows[1].minimum == 0 && rows[1].maximum == 255
        && rows[2].editable && rows[2].minimum == -2147483648 && rows[2].maximum == 2147483647 && !rows[3].editable
        && rows[4].editable && rows[4].minimum == 0 && rows[4].maximum == 1;
}
fn mismatch(): bool { return A.len(O.describe_edit_fields({"missing"}, {})) == 0; }
fn returned(): array!(O.FieldEdit) {
    return O.describe_edit_fields({"snapshot_test.propsets.Resonance"}, {"sigil"});
}
fn oversized(): bool {
    var names: array!(string) = {};
    for (var i = 0; i < 129; i += 1) { A.push(names, "missing"); }
    return A.len(O.describe_edit_fields(names, names)) == 0;
}
)");
    ASSERT_NE(reader, nullptr);
    ASSERT_EQ(reader->errors(), 0);
    const auto checked = runtime.execute_script(reader, "check");
    ASSERT_TRUE(checked.ok()) << checked.error_message;
    EXPECT_TRUE(checked.value.data.bval);
    EXPECT_FALSE(runtime.execute_script(reader, "mismatch").ok());
    EXPECT_FALSE(runtime.execute_script(reader, "oversized").ok());
    const auto returned = runtime.execute_script(reader, "returned");
    ASSERT_TRUE(returned.ok()) << returned.error_message;
    Runtime::ScopedRoots returned_roots{runtime, 1};
    returned_roots.add(returned.value);
    runtime.gc()->collect_full();
    const auto* inline_rows = dynamic_cast<const StructArray*>(runtime.get_array_typed(returned.value.data.hptr));
    ASSERT_NE(inline_rows, nullptr);
    ASSERT_EQ(inline_rows->size(), 1u);
    const auto* row_type = runtime.get_struct_def(inline_rows->element_type());
    ASSERT_NE(row_type, nullptr);
    EXPECT_TRUE(row_type->is_value_type);
    int32_t minimum = 0, maximum = 0;
    const auto* row_bytes = static_cast<const uint8_t*>(inline_rows->element_data(0));
    std::memcpy(&minimum, row_bytes + row_type->fields[1].offset, sizeof(minimum));
    std::memcpy(&maximum, row_bytes + row_type->fields[2].offset, sizeof(maximum));
    EXPECT_EQ(minimum, -2);
    EXPECT_EQ(maximum, 8);
    runtime.get_module("snapshot_test.propsets")->discard_ast();
    runtime.get_module("snapshot_test.propsets")->discard_source();
    ASSERT_TRUE(runtime.profile_propset_assignments(assignments, error)) << error;
    EXPECT_EQ(assignments, expected);
    ASSERT_TRUE(runtime.profile_text_assignments(texts, error)) << error;
    EXPECT_EQ(texts, expected_texts);
}

TEST_F(PropsetSnapshots, TextSourcesAndAssignmentsReflectUnannotatedAndTransientFields)
{
    std::ofstream{package / "profile.smalls", std::ios::app} << R"(
fn text_read_intrinsics(): array!(int) { return {4, 1}; }
)";
    constexpr auto declarations = R"(
import core.types as T;
[[propset(Creature)]] type Resonance {
    readonly_label: T.TextRef;
    [[edit]] label: T.TextRef;
    scalar: int;
};
[[transient, propset(Creature)]] type Cached { label: T.TextRef; };
)";
    restart(declarations);
    auto& runtime = kernel::runtime();
    const auto sources = runtime.profile_text_sources();
    ASSERT_EQ(sources.size(), 5u);
    EXPECT_EQ(sources[0].storage, ObjectTextStorage::object_name);
    EXPECT_EQ(sources[1].storage, ObjectTextStorage::module_description);
    EXPECT_EQ(sources[1].object_type, ObjectType::module);
    EXPECT_EQ(sources[2].schema, "snapshot_test.propsets.Cached");
    EXPECT_EQ(sources[3].field, "label");
    EXPECT_EQ(sources[4].field, "readonly_label");
    for (size_t i = 3; i < sources.size(); ++i) {
        EXPECT_EQ(sources[i].schema, "snapshot_test.propsets.Resonance");
        EXPECT_EQ(sources[i].storage, ObjectTextStorage::propset_text_ref);
        EXPECT_EQ(sources[i].object_type, ObjectType::creature);
        EXPECT_EQ(sources[i].propset_type, schema);
        EXPECT_EQ(sources[i].field_index, runtime.get_struct_def(schema)->field_index(sources[i].field));
    }
    std::vector<TextAssignmentDefinition> assignments;
    ASSERT_TRUE(runtime.profile_text_assignments(assignments, error)) << error;
    ASSERT_EQ(assignments.size(), 3u);
    EXPECT_EQ(assignments[0].schema, "snapshot_test.propsets.Cached");
    EXPECT_EQ(assignments[2].field, "readonly_label");
    const auto* data = sources.data();
    runtime.get_module("snapshot_test.propsets")->discard_ast();
    runtime.get_module("snapshot_test.propsets")->discard_source();
    EXPECT_EQ(runtime.profile_text_sources().data(), data);
    EXPECT_EQ(runtime.profile_text_sources()[4].field, "readonly_label");
    // Recompile a replacement Runtime; no cached source rows survive it.
    restart(R"(import core.types as T;
[[propset(Creature)]] type Resonance { replacement: T.TextRef; };
)");
    const auto replaced = kernel::runtime().profile_text_sources();
    ASSERT_EQ(replaced.size(), 3u);
    EXPECT_EQ(replaced[2].field, "replacement");
}

TEST_F(PropsetSnapshots, TextReadSourcesRejectDuplicateIntrinsicDeclarations)
{
    std::ofstream{package / "profile.smalls", std::ios::app}
        << "\nfn text_read_intrinsics(): array!(int) { return {1, 1}; }\n";
    kernel::services().shutdown();
    EXPECT_THROW(kernel::services().start(), std::runtime_error);
}

TEST_F(PropsetSnapshots, TextReadSourcesRejectPlainStringIntrinsics)
{
    std::ofstream{package / "profile.smalls", std::ios::app}
        << "\nfn text_read_intrinsics(): array!(int) { return {7}; }\n";
    kernel::services().shutdown();
    EXPECT_THROW(kernel::services().start(), std::runtime_error);
}

TEST_F(PropsetSnapshots, TextReadSourcesRejectOversizedIntrinsicBatch)
{
    std::ofstream{package / "profile.smalls", std::ios::app}
        << "\nfn text_read_intrinsics(): array!(int) { return {1, 2, 3, 4, 1}; }\n";
    kernel::services().shutdown();
    EXPECT_THROW(kernel::services().start(), std::runtime_error);
}

TEST_F(PropsetSnapshots, TextReadSourcesRejectWrongHookSignature)
{
    std::ofstream{package / "profile.smalls", std::ios::app}
        << "\nfn text_read_intrinsics(): bool { return true; }\n";
    kernel::services().shutdown();
    EXPECT_THROW(kernel::services().start(), std::runtime_error);
}

TEST_F(PropsetSnapshots, AnnotatedAssignmentsRejectDuplicateHooksAtomically)
{
    std::ofstream{package / "profile.smalls", std::ios::app} << R"(
import core.replication as R;
fn propset_assignments(): array!(R.Assignment) {
    return {R.assignment("snapshot_test.propsets.Resonance", "charge"), R.assignment("snapshot_test.propsets.Resonance", "charge")};
}
fn text_assignments(): array!(R.TextAssignment) {
    return {R.text_assignment("old_label", R.text_propset, "snapshot_test.propsets.Resonance", "label"), R.text_assignment("old_label", R.text_propset, "snapshot_test.propsets.Resonance", "label")};
}
)";
    restart(R"(
import core.types as T;
[[propset(Creature)]] type Resonance {
    [[edit]] charge: int;
    [[edit]] label: T.TextRef;
};
)");
    std::vector<PropsetAssignmentDefinition> assignments{{"prior.State", "value"}};
    const auto before = assignments;
    EXPECT_FALSE(kernel::runtime().profile_propset_assignments(assignments, error));
    EXPECT_EQ(assignments, before);
    std::vector<TextAssignmentDefinition> texts{{"prior", ObjectTextStorage::object_name, {}, {}}};
    const auto text_before = texts;
    EXPECT_FALSE(kernel::runtime().profile_text_assignments(texts, error));
    EXPECT_EQ(texts, text_before);
}

TEST_F(PropsetSnapshots, AnnotatedAssignmentsDoNotPopulateGameplayViews)
{
    std::ofstream{package / "profile.smalls", std::ios::app} << R"(
import core.replication as R;
from core.replication import { View };
fn replication_views(): array!(R.View) {
    return {View {name = "custom", presentation_clients = R.shared, fields = {}}};
}
)";
    restart(R"([[propset(Creature)]] type State { [[edit]] value: int; };)");
    std::vector<PropsetAssignmentDefinition> assignments;
    ASSERT_TRUE(kernel::runtime().profile_propset_assignments(assignments, error)) << error;
    ASSERT_EQ(assignments.size(), 1u);
    std::vector<PropsetViewDefinition> views;
    ASSERT_TRUE(kernel::runtime().profile_replication_views(views, error)) << error;
    ASSERT_EQ(views.size(), 1u);
    EXPECT_EQ(views[0].presentation_clients, static_cast<uint8_t>(PropsetClient::shared));
    EXPECT_TRUE(views[0].fields.empty());
    PropsetViewBindings compiled;
    ASSERT_TRUE(declare_propset_views(kernel::runtime(), 7, 9, views, compiled, error, {}, assignments)) << error;
    EXPECT_TRUE(compiled.fields().assignment_allowed(1, 1));
    EXPECT_EQ(compiled.fields().view_clients(1, 1), 0);
}

TEST_F(PropsetSnapshots, MissingAndEmptyAssignmentHooksRetainTypeDefaults)
{
    std::vector<PropsetAssignmentDefinition> assignments;
    ASSERT_TRUE(kernel::runtime().profile_propset_assignments(assignments, error)) << error;
    ASSERT_EQ(assignments.size(), 14u);
    EXPECT_EQ(std::ranges::count(assignments, "resources", &PropsetAssignmentDefinition::field), 1);
    const auto expected = assignments;
    EXPECT_EQ(std::ranges::count(assignments, "history", &PropsetAssignmentDefinition::field), 2);
    EXPECT_EQ(std::ranges::count(assignments, "note", &PropsetAssignmentDefinition::field), 0);
    std::ofstream{package / "profile.smalls", std::ios::app} << R"(
import core.replication as R;
fn propset_assignments(): array!(R.Assignment) { return {}; }
)";
    restart(schemas);
    ASSERT_TRUE(kernel::runtime().profile_propset_assignments(assignments, error)) << error;
    EXPECT_EQ(assignments, expected);
}

TEST_F(PropsetSnapshots, AssignmentHookCopiesSurviveCompactionAndRuntimeReplacement)
{
    std::ofstream{package / "profile.smalls", std::ios::app} << R"(
import core.replication as R;
fn propset_assignments(): array!(R.Assignment) {
    var state = "snapshot_test.propsets.Resonance";
    return {R.assignment(state, "charge"), R.assignment(state, "bands", 0, 1),
        R.assignment(state, "history"), R.assignment(state, "sigil")};
}
)";
    restart(schemas);
    auto& rt = kernel::runtime();
    auto* script = rt.get_module("snapshot_test.profile");
    ASSERT_NE(script, nullptr);
    script->discard_ast();
    script->discard_source();
    std::vector<PropsetAssignmentDefinition> assignments;
    ASSERT_TRUE(rt.profile_propset_assignments(assignments, error)) << error;
    const std::vector<PropsetAssignmentDefinition> expected{
        {"snapshot_test.propsets.Resonance", "charge"}, {"snapshot_test.propsets.Resonance", "bands", 0, 1},
        {"snapshot_test.propsets.Resonance", "history"}, {"snapshot_test.propsets.Resonance", "sigil"},
        {"snapshot_test.propsets.Optional", "history"},
        {"snapshot_test.propsets.Optional", "value"},
        {"snapshot_test.propsets.Resonance", "awake", 0, 1},
        {"snapshot_test.propsets.Resonance", "gates", 0, 1},
        {"snapshot_test.propsets.Resonance", "phase"},
        {"snapshot_test.propsets.Resonance", "resources"},
        {"snapshot_test.propsets.Resonance", "samples"},
        {"snapshot_test.propsets.Resonance", "sigils"},
        {"snapshot_test.propsets.Resonance", "switches", 0, 1},
        {"snapshot_test.propsets.Resonance", "waves"}};
    EXPECT_EQ(assignments, expected);
    rt.gc()->collect_full();
    EXPECT_EQ(assignments, expected);
    restart(schemas);
    EXPECT_EQ(assignments, expected);
    std::vector<PropsetAssignmentDefinition> fresh;
    ASSERT_TRUE(kernel::runtime().profile_propset_assignments(fresh, error)) << error;
    EXPECT_EQ(fresh, expected);
}

TEST_F(PropsetSnapshots, InvalidAssignmentHookRowsPreservePreviousDeclarations)
{
    std::ofstream{package / "profile.smalls", std::ios::app} << R"(
import core.replication as R;
fn propset_assignments(): array!(R.Assignment) {
    return {R.assignment("snapshot_test.propsets.Resonance", "charge"),
        R.assignment("snapshot_test.propsets.Resonance", "")};
}
)";
    restart(schemas);
    std::vector<PropsetAssignmentDefinition> assignments{{"old.State", "old_field"}};
    const auto before = assignments;
    EXPECT_FALSE(kernel::runtime().profile_propset_assignments(assignments, error));
    EXPECT_EQ(assignments, before);
    EXPECT_NE(error.find("assignments"), error.npos);
    EXPECT_NE(error.find("declaration 1"), error.npos);
    EXPECT_NE(error.find("field"), error.npos);
}

TEST_F(PropsetSnapshots, ReversedAssignmentBoundsPreservePreviousDeclarations)
{
    std::ofstream{package / "profile.smalls", std::ios::app} << R"(
import core.replication as R;
fn propset_assignments(): array!(R.Assignment) {
    return {R.assignment("snapshot_test.propsets.Resonance", "charge", 2, 1)};
}
)";
    restart(schemas);
    std::vector<PropsetAssignmentDefinition> assignments{{"old.State", "old_field"}};
    const auto before = assignments;
    EXPECT_FALSE(kernel::runtime().profile_propset_assignments(assignments, error));
    EXPECT_EQ(assignments, before);
    EXPECT_NE(error.find("bounds are reversed"), error.npos);
}

TEST_F(PropsetSnapshots, IntegerBoundsCannotBeAttachedToOtherPrimitiveTypes)
{
    const std::string name = "snapshot_test.propsets.Resonance";
    const PropsetViewDefinition declaration{"state", {{name, "phase"}}};
    const PropsetAssignmentDefinition assignment{name, "phase", 0, 1};
    PropsetViewBindings compiled;
    EXPECT_FALSE(declare_propset_views(kernel::runtime(), 7, 9, {&declaration, 1}, compiled, error, {}, {&assignment, 1}));
    EXPECT_NE(error.find("require an integer field"), error.npos);
}

TEST_F(PropsetSnapshots, InvalidAssignmentHookSignatureFailsProfileStartup)
{
    std::ofstream{package / "profile.smalls", std::ios::app} << "\nfn propset_assignments(): bool { return true; }\n";
    kernel::services().shutdown();
    EXPECT_THROW(kernel::services().start(), std::runtime_error);
}

TEST_F(PropsetSnapshots, OversizedAssignmentHookPreservesPreviousDeclarations)
{
    std::ofstream{package / "profile.smalls", std::ios::app} << R"(
import core.array as A;
import core.replication as R;
fn propset_assignments(): array!(R.Assignment) {
    var result: array!(R.Assignment) = {};
    for (var i = 0; i < 4097; i += 1) {
        A.push(result, R.assignment("snapshot_test.propsets.Resonance", "charge"));
    }
    return result;
}
)";
    restart(schemas);
    std::vector<PropsetAssignmentDefinition> assignments{{"old.State", "old_field"}};
    const auto before = assignments;
    EXPECT_FALSE(kernel::runtime().profile_propset_assignments(assignments, error));
    EXPECT_EQ(assignments, before);
    EXPECT_NE(error.find("4096"), error.npos);
}

TEST_F(PropsetSnapshots, AnnotatedAssignmentsRejectReflectedByteBudgetWithoutPublishing)
{
    for (const bool text : {false, true}) {
        SCOPED_TRACE(text ? "TextRef" : "scalar");
        std::string declarations = "import core.types as T;\n[[propset(Creature)]] type Resonance {\n";
        const size_t count = text ? 2600 : 3600;
        const std::string prefix(text ? 160 : 220, 'f');
        for (size_t i = 0; i < count; ++i) {
            declarations += "[[edit]] " + prefix + std::to_string(i) + (text ? ": T.TextRef;\n" : ": int;\n");
        }
        declarations += "};\n";
        ASSERT_NO_FATAL_FAILURE(restart(declarations));
        auto& runtime = kernel::runtime();
        if (text) {
            std::vector<TextAssignmentDefinition> output{{"old", ObjectTextStorage::object_name, {}, {}}};
            const auto before = output;
            EXPECT_FALSE(runtime.profile_text_assignments(output, error));
            EXPECT_EQ(output, before);
        } else {
            std::vector<PropsetAssignmentDefinition> output{{"old.State", "field"}};
            const auto before = output;
            EXPECT_FALSE(runtime.profile_propset_assignments(output, error));
            EXPECT_EQ(output, before);
        }
        EXPECT_NE(error.find("1 MiB"), error.npos) << error;
    }
}

TEST_F(PropsetSnapshots, AssignmentEligibilityUsesExportedStorageAndIsIndependentOfReadAudience)
{
    const std::string name = "snapshot_test.propsets.Resonance";
    const PropsetViewDefinition declaration{"state", {
                                                         {name, "charge", PropsetClient::game},
                                                         {name, "awake", PropsetClient::game},
                                                         {name, "phase", PropsetClient::toolset},
                                                         {name, "bands", PropsetClient::shared},
                                                         {name, "history", PropsetClient::toolset, 8},
                                                         {name, "sigil", PropsetClient::shared},
                                                         {name, "switches", PropsetClient::shared},
                                                     }};
    const std::array assignments{PropsetAssignmentDefinition{name, "sigil"},
        PropsetAssignmentDefinition{name, "charge"}, PropsetAssignmentDefinition{name, "phase"},
        PropsetAssignmentDefinition{name, "bands"}, PropsetAssignmentDefinition{name, "history"},
        PropsetAssignmentDefinition{name, "switches"}};
    write("charge", Value::make_int(23));
    write("awake", Value::make_bool(true));
    write("phase", Value::make_float(-0.0f));
    write("bands", Value::make_int(91), 2);
    write("sigil", Value::make_int(14));
    array("history", {Value::make_int(7), Value::make_int(8)});
    bind({"charge", "awake", "phase", "bands", "history", "sigil", "switches"});
    std::vector<PropsetFieldSelection> selected;
    for (uint32_t i = 0; i < bindings.fields().size(); ++i) {
        selected.push_back({owner, i, 0, bindings.fields()[i].shape == PropsetFieldShape::scalar ? 1u : 128u});
    }
    ASSERT_TRUE(capture(selected)) << error;
    const auto before = snapshot;
    ASSERT_EQ(before.reals.size(), 1);
    EXPECT_EQ(std::bit_cast<uint32_t>(before.reals[0]), 0x80000000u);
    const auto ref = source();
    ASSERT_EQ(ref.storage, ValueStorage::propset);
    ASSERT_NE(ref.data.propset_ptr, nullptr);
    auto* header = reinterpret_cast<PropsetHeader*>(ref.data.propset_ptr);
    header->dirty_bits = 0;
    header->flags &= ~PropsetHeader::HDR_AGGREGATE_DIRTY;
    const size_t bytes = sizeof(PropsetHeader) + kernel::runtime().get_struct_def(schema)->size;
    const std::vector<uint8_t> native(ref.data.propset_ptr, ref.data.propset_ptr + bytes);
    const auto count = kernel::objects().object_count();
    PropsetViewBindings compiled, read_only;
    ASSERT_TRUE(declare_propset_views(kernel::runtime(), 41, 5, {&declaration, 1}, compiled, error, {}, assignments)) << error;
    ASSERT_TRUE(declare_propset_views(kernel::runtime(), 41, 5, {&declaration, 1}, read_only, error)) << error;
    EXPECT_EQ(compiled.fields().manifest(), read_only.fields().manifest());
    ASSERT_EQ(compiled.fields().manifest().schemas.size(), 1);
    const auto& fields = compiled.fields().manifest().schemas[0].fields;
    ASSERT_EQ(fields.size(), 7);
    for (uint32_t i = 0; i < fields.size(); ++i) {
        const bool allowed = std::ranges::find(assignments, PropsetAssignmentDefinition{name, fields[i].name}) != assignments.end();
        EXPECT_EQ(compiled.fields().assignment_allowed(1, i + 1), allowed) << fields[i].name;
        EXPECT_FALSE(read_only.fields().assignment_allowed(1, i + 1));
        EXPECT_EQ(compiled.fields().view_clients(1, i + 1), read_only.fields().view_clients(1, i + 1));
    }
    EXPECT_EQ(fields[0].name, "awake");
    EXPECT_EQ(fields[0].primitive, PropsetPrimitive::boolean);
    EXPECT_FALSE(compiled.fields().assignment_allowed(1, 1));
    EXPECT_EQ(fields[1].shape, PropsetFieldShape::fixed_array);
    EXPECT_EQ(fields[1].extent, 3);
    EXPECT_EQ(fields[2].name, "charge");
    EXPECT_EQ(compiled.fields().view_clients(1, 3), 1);
    EXPECT_TRUE(compiled.fields().assignment_allowed(1, 3));
    EXPECT_EQ(fields[3].shape, PropsetFieldShape::dynamic_array);
    EXPECT_EQ(fields[3].total_limit, 8);
    ASSERT_FALSE(fields[3].types.empty());
    EXPECT_EQ(fields[3].types.front().name, "snapshot_test.propsets.Sigil");
    EXPECT_EQ(fields[4].primitive, PropsetPrimitive::real);
    EXPECT_EQ(compiled.fields().view_clients(1, 5), 2);
    EXPECT_TRUE(compiled.fields().assignment_allowed(1, 5));
    ASSERT_FALSE(fields[5].types.empty());
    EXPECT_EQ(fields[5].types.front().name, "snapshot_test.propsets.Sigil");
    for (const auto ids : {std::array<uint32_t, 2>{0, 1}, {1, 0}, {2, 1}, {1, 8}, {UINT32_MAX, UINT32_MAX}}) {
        EXPECT_FALSE(compiled.fields().assignment_allowed(ids[0], ids[1]));
    }
    PropsetBindings receiver;
    ASSERT_TRUE(bind_propset_schemas(kernel::runtime(), compiled.fields().manifest(), receiver, error)) << error;
    for (uint32_t i = 0; i < fields.size(); ++i) {
        EXPECT_FALSE(receiver.assignment_allowed(1, i + 1));
    }
    const PropsetExportField exported{name, "charge"};
    ASSERT_TRUE(declare_propset_fields(kernel::runtime(), 41, 6, {&exported, 1}, receiver, error)) << error;
    EXPECT_FALSE(receiver.assignment_allowed(1, 1));
    PropsetReadGrant denied;
    ASSERT_TRUE(grant_propset_fields(compiled.fields(), 7, {}, denied, error)) << error;
    const PropsetCaptureRequest request{41, 5, 7, {{{owner, 1, 3}, 0, 1}}};
    EXPECT_FALSE(capture_granted_propsets(kernel::runtime(), compiled.fields(), denied, request, 7, snapshot, error));
    EXPECT_EQ(snapshot.fields, before.fields);
    EXPECT_EQ(snapshot.integers, before.integers);
    EXPECT_EQ(snapshot.reals, before.reals);
    ASSERT_EQ(snapshot.reals.size(), 1);
    EXPECT_EQ(std::bit_cast<uint32_t>(snapshot.reals[0]), 0x80000000u);
    EXPECT_EQ(snapshot.booleans, before.booleans);
    ASSERT_TRUE(capture(selected)) << error;
    EXPECT_EQ(snapshot.fields, before.fields);
    EXPECT_EQ(snapshot.integers, before.integers);
    EXPECT_EQ(snapshot.reals, before.reals);
    ASSERT_EQ(snapshot.reals.size(), 1);
    EXPECT_EQ(std::bit_cast<uint32_t>(snapshot.reals[0]), 0x80000000u);
    EXPECT_EQ(snapshot.booleans, before.booleans);
    EXPECT_EQ(std::memcmp(native.data(), ref.data.propset_ptr, bytes), 0);
    EXPECT_EQ(kernel::objects().object_count(), count);
}

TEST_F(PropsetSnapshots, AssignmentOnlyFieldsDoNotJoinReadViews)
{
    const std::string name = "snapshot_test.propsets.Resonance";
    const PropsetViewDefinition view{"state", {{name, "charge", PropsetClient::game}}};
    const PropsetAssignmentDefinition assignment{name, "awake", 0, 1};
    PropsetViewBindings compiled;
    ASSERT_TRUE(declare_propset_views(kernel::runtime(), 41, 5, {&view, 1}, compiled, error, {}, {&assignment, 1})) << error;
    const auto& manifest = compiled.fields().manifest();
    ASSERT_EQ(manifest.schemas.size(), 1u);
    ASSERT_EQ(manifest.schemas[0].fields.size(), 2u);
    EXPECT_EQ(manifest.schemas[0].fields[0].name, "awake");
    EXPECT_EQ(manifest.schemas[0].fields[1].name, "charge");
    EXPECT_TRUE(compiled.fields().assignment_allowed(1, 1));
    EXPECT_FALSE(compiled.fields().assignment_allowed(1, 2));
    EXPECT_EQ(compiled.fields().view_clients(1, 1), 0);
    EXPECT_EQ(compiled.fields().view_clients(1, 2), 1);
    ASSERT_EQ(manifest.views.size(), 1u);
    ASSERT_EQ(manifest.views[0].fields.size(), 1u);
    EXPECT_EQ(manifest.views[0].fields[0].field, 2u);
}

TEST_F(PropsetSnapshots, InvalidAssignmentNamesPreserveCompiledEligibility)
{
    const std::string name = "snapshot_test.propsets.Resonance";
    const PropsetViewDefinition view{"state", {{name, "charge"}, {name, "phase"}}};
    const PropsetAssignmentDefinition charge{name, "charge"};
    PropsetViewBindings compiled;
    ASSERT_TRUE(declare_propset_views(kernel::runtime(), 41, 5, {&view, 1}, compiled, error, {}, {&charge, 1})) << error;
    const auto before = compiled.fields().manifest();
    const std::vector<std::vector<PropsetAssignmentDefinition>> invalid{
        {{"unknown.State", "charge"}}, {{name, "missing"}},
        {{name, "note"}}, {charge, charge}, {{name, std::string{"bad\xff"}}},
        {{std::string{"bad\0schema", 10}, "charge"}}};
    for (const auto& rows : invalid) {
        EXPECT_FALSE(declare_propset_views(kernel::runtime(), 41, 6, {&view, 1}, compiled, error, {}, rows));
        EXPECT_FALSE(error.empty());
        EXPECT_EQ(compiled.fields().manifest(), before);
        EXPECT_TRUE(compiled.fields().assignment_allowed(1, 1));
        EXPECT_FALSE(compiled.fields().assignment_allowed(1, 2));
    }
    ASSERT_TRUE(declare_propset_views(kernel::runtime(), 41, 6, {}, compiled, error, {}, {&charge, 1})) << error;
    EXPECT_TRUE(compiled.fields().manifest().views.empty());
    EXPECT_TRUE(compiled.fields().assignment_allowed(1, 1));
    EXPECT_EQ(compiled.fields().view_clients(1, 1), 0);
}

TEST_F(PropsetSnapshots, AssignmentRegistrationPublishesOnlyAtGreaterGeneration)
{
    const std::string name = "snapshot_test.propsets.Resonance";
    const PropsetViewDefinition view{"state", {{name, "charge"}, {name, "phase"}}};
    const PropsetAssignmentDefinition charge{name, "charge"}, phase{name, "phase"}, invalid{name, "missing"};
    ViewAuthority authority;
    authority.world = 41;
    authority.sequence = 7;
    authority.service_generation = kernel::services().generation();
    write("charge", Value::make_int(39));
    const auto ref = source();
    ASSERT_EQ(ref.storage, ValueStorage::propset);
    ASSERT_NE(ref.data.propset_ptr, nullptr);
    auto* header = reinterpret_cast<PropsetHeader*>(ref.data.propset_ptr);
    header->dirty_bits = 0;
    header->flags &= ~PropsetHeader::HDR_AGGREGATE_DIRTY;
    const size_t bytes = sizeof(PropsetHeader) + kernel::runtime().get_struct_def(schema)->size;
    const std::vector<uint8_t> native(ref.data.propset_ptr, ref.data.propset_ptr + bytes);
    ASSERT_TRUE(register_view_information(authority, 5, {&view, 1}, error, {}, {&charge, 1})) << error;
    const auto before = authority.propset_bindings.manifest();
    EXPECT_FALSE(register_view_information(authority, 6, {&view, 1}, error, {}, {&invalid, 1}));
    EXPECT_EQ(authority.propset_bindings.manifest(), before);
    EXPECT_TRUE(authority.propset_bindings.assignment_allowed(1, 1));
    EXPECT_FALSE(authority.propset_bindings.assignment_allowed(1, 2));
    for (const uint64_t generation : {4u, 5u}) {
        EXPECT_FALSE(register_view_information(authority, generation, {&view, 1}, error, {}, {&phase, 1}));
        EXPECT_EQ(authority.propset_bindings.manifest(), before);
        EXPECT_TRUE(authority.propset_bindings.assignment_allowed(1, 1));
        EXPECT_FALSE(authority.propset_bindings.assignment_allowed(1, 2));
    }
    ASSERT_TRUE(register_view_information(authority, 6, {&view, 1}, error, {}, {&phase, 1})) << error;
    EXPECT_EQ(authority.propset_bindings.manifest().generation, 6);
    EXPECT_FALSE(authority.propset_bindings.assignment_allowed(1, 1));
    EXPECT_TRUE(authority.propset_bindings.assignment_allowed(1, 2));
    ASSERT_TRUE(register_view_information(authority, 7, {&view, 1}, error)) << error;
    EXPECT_FALSE(authority.propset_bindings.assignment_allowed(1, 1));
    EXPECT_FALSE(authority.propset_bindings.assignment_allowed(1, 2));
    EXPECT_EQ(std::memcmp(native.data(), ref.data.propset_ptr, bytes), 0);
}

TEST_F(PropsetSnapshots, AssignmentNamesRemainStableAcrossReorderedRuntimeFields)
{
    const std::string name = "snapshot_test.propsets.Resonance";
    const PropsetViewDefinition view{"state", {{name, "sigil"}, {name, "charge"}}};
    const PropsetAssignmentDefinition assignment{name, "charge"};
    PropsetViewBindings before, after;
    ASSERT_TRUE(declare_propset_views(kernel::runtime(), 41, 5, {&view, 1}, before, error, {}, {&assignment, 1})) << error;
    const auto old_type = schema;
    const auto old_field = field("charge");
    std::string reordered = std::string{"type Unrelated(int);\n"} + schemas;
    const std::string original_fields = "sigil: Sigil; charge: int;";
    reordered.replace(reordered.find(original_fields), original_fields.size(), "charge: int; sigil: Sigil;");
    restart(reordered);
    EXPECT_NE(schema, old_type);
    EXPECT_NE(field("charge"), old_field);
    ASSERT_TRUE(declare_propset_views(kernel::runtime(), 41, 5, {&view, 1}, after, error, {}, {&assignment, 1})) << error;
    EXPECT_EQ(after.fields().manifest(), before.fields().manifest());
    EXPECT_NE(after.fields().runtime_generation(), before.fields().runtime_generation());
    EXPECT_TRUE(after.fields().assignment_allowed(1, 1));
    EXPECT_FALSE(after.fields().assignment_allowed(1, 2));
    write("charge", Value::make_int(42));
    write("sigil", Value::make_int(19));
    const PropsetGrantedField field{owner, 1, 1};
    PropsetReadGrant grant;
    ASSERT_TRUE(grant_propset_fields(after.fields(), 7, {&field, 1}, grant, error)) << error;
    const PropsetCaptureRequest request{41, 5, 7, {{field, 0, 1}}};
    ASSERT_TRUE(capture_granted_propsets(kernel::runtime(), after.fields(), grant, request, 7, snapshot, error)) << error;
    EXPECT_EQ(snapshot.integers, (std::vector<int32_t>{42}));
    const auto saved = snapshot;
    EXPECT_FALSE(capture_granted_propsets(kernel::runtime(), before.fields(), grant, request, 7, snapshot, error));
    EXPECT_EQ(snapshot.fields, saved.fields);
    EXPECT_EQ(snapshot.integers, saved.integers);
    EXPECT_EQ(snapshot.reals, saved.reals);
    EXPECT_EQ(snapshot.booleans, saved.booleans);
}

TEST_F(PropsetSnapshots, CapturesAlternateProfileCodeChangesWithIdenticalSchemas)
{
    const std::array<PropsetExportField, 1> fields{{{"snapshot_test.propsets.Resonance", "charge"}}};
    const std::array<StringView, 2> roots{"snapshot_test.profile", "snapshot_test.propsets"};
    PropsetBindings before, after;
    ScriptSources first, second;
    restart(std::string{schemas} + "\nfn charge_cost(): int { return 1; }\n");
    ASSERT_NE(kernel::runtime().get_or_compile_module(kernel::runtime().get_module(roots[1])), nullptr);
    ASSERT_TRUE(declare_propset_fields(kernel::runtime(), 1, 1, fields, before, error)) << error;
    ASSERT_TRUE(kernel::runtime().describe_script_sources(roots, first, error)) << error;

    restart(std::string{schemas} + "\nfn charge_cost(): int { return 2; }\n");
    ASSERT_NE(kernel::runtime().get_or_compile_module(kernel::runtime().get_module(roots[1])), nullptr);
    ASSERT_TRUE(declare_propset_fields(kernel::runtime(), 1, 1, fields, after, error)) << error;
    ASSERT_TRUE(kernel::runtime().describe_script_sources(roots, second, error)) << error;
    EXPECT_EQ(before.manifest(), after.manifest());
    EXPECT_NE(first, second);
    EXPECT_EQ(kernel::runtime().type_id("nwn1.propsets.CreatureStats", false), invalid_type_id);
}

TEST_F(PropsetSnapshots, CapturesAlternateProfilePrimitivesWithoutMutatingSources)
{
    auto& rt = kernel::runtime();
    ASSERT_EQ(rt.type_id("nwn1.propsets.CreatureStats", false), invalid_type_id);
    bind({"sigil", "charge", "awake", "phase", "bands", "waves", "switches", "history", "samples", "gates"});
    ASSERT_EQ(bindings.fields().size(), 10);
    EXPECT_EQ(bindings.fields()[0].element_name, "snapshot_test.propsets.Sigil");
    EXPECT_EQ(bindings.fields()[4].shape, PropsetFieldShape::fixed_array);
    EXPECT_EQ(bindings.fields()[4].extent, 3);
    EXPECT_EQ(bindings.fields()[7].shape, PropsetFieldShape::dynamic_array);
    EXPECT_EQ(bindings.fields()[7].element_name, "snapshot_test.propsets.Sigil");
    write("sigil", Value::make_int(INT32_MIN));
    write("charge", Value::make_int(INT32_MAX));
    write("awake", Value::make_bool(true));
    write("phase", Value::make_float(-0.0f));
    write("bands", Value::make_int(11), 0);
    write("bands", Value::make_int(22), 1);
    write("bands", Value::make_int(33), 2);
    write("waves", Value::make_float(-0.0f), 0);
    write("waves", Value::make_float(2.5f), 1);
    write("switches", Value::make_bool(true), 1);
    array("history", {Value::make_int(INT32_MIN), Value::make_int(7), Value::make_int(INT32_MAX)});
    array("samples", {Value::make_float(-0.0f), Value::make_float(0.5f)});
    array("gates", {Value::make_bool(true), Value::make_bool(false)});

    auto ref = source();
    ASSERT_EQ(ref.storage, ValueStorage::propset);
    auto* header = reinterpret_cast<PropsetHeader*>(ref.data.propset_ptr);
    // No publication API exists yet. Establish a clean mask to detect false dirtiness.
    header->dirty_bits = 0;
    header->flags &= ~PropsetHeader::HDR_AGGREGATE_DIRTY;
    const size_t bytes = sizeof(PropsetHeader) + rt.get_struct_def(schema)->size;
    const std::vector<uint8_t> before(ref.data.propset_ptr, ref.data.propset_ptr + bytes);
    const size_t objects = kernel::objects().object_count();
    const size_t allocations = rt.heap_.alloc_count();
    std::vector<PropsetFieldSelection> selections;
    for (uint32_t i = 0; i < 10; ++i) {
        selections.push_back({owner, i, 0, i < 4 ? 1u : 128u});
    }
    ASSERT_TRUE(capture(selections)) << error;
    EXPECT_EQ(std::memcmp(before.data(), ref.data.propset_ptr, bytes), 0);
    EXPECT_EQ(kernel::objects().object_count(), objects);
    EXPECT_EQ(rt.heap_.alloc_count(), allocations);
    EXPECT_EQ(snapshot.integers, (std::vector<int32_t>{INT32_MIN, INT32_MAX, 11, 22, 33, INT32_MIN, 7, INT32_MAX}));
    EXPECT_EQ(snapshot.booleans, (std::vector<uint8_t>{1, 0, 1, 1, 0}));
    ASSERT_EQ(snapshot.reals.size(), 5);
    EXPECT_EQ(std::bit_cast<uint32_t>(snapshot.reals[0]), 0x80000000u);
    EXPECT_EQ(std::bit_cast<uint32_t>(snapshot.reals[1]), 0x80000000u);
    EXPECT_EQ(std::bit_cast<uint32_t>(snapshot.reals[3]), 0x80000000u);
    EXPECT_EQ(snapshot.reals[2], 2.5f);
    EXPECT_EQ(snapshot.reals[4], 0.5f);
    const auto saved = snapshot;
    ASSERT_TRUE(capture(selections)) << error;
    EXPECT_EQ(saved.integers, snapshot.integers);
    EXPECT_EQ(std::memcmp(before.data(), ref.data.propset_ptr, bytes), 0);
    // Positive control: the ordinary mutable-array accessor does mark this field.
    rt.read_struct_value_field(ref, rt.get_struct_def(schema), field("history"));
    EXPECT_NE(header->dirty_bits, 0u);
    kernel::objects().destroy(owner);
    kernel::services().shutdown();
    EXPECT_EQ(saved.integers, snapshot.integers);
    EXPECT_EQ(snapshot.fields.size(), 10);
    EXPECT_EQ(bindings.fields()[0].element_name, "snapshot_test.propsets.Sigil");
}

TEST_F(PropsetSnapshots, DistinguishesAbsentEmptyAndEndPagesWithoutMaterialization)
{
    bind({"history", "bands"});
    std::array selections{PropsetFieldSelection{owner, 0, 0, 128}, PropsetFieldSelection{owner, 1, 3, 128}};
    ASSERT_TRUE(capture(selections)) << error;
    ASSERT_EQ(snapshot.fields.size(), 2);
    EXPECT_TRUE(snapshot.fields[0].present);
    EXPECT_EQ(snapshot.fields[0].total, 0);
    EXPECT_EQ(snapshot.fields[0].count, 0);
    EXPECT_TRUE(snapshot.fields[1].present);
    EXPECT_EQ(snapshot.fields[1].total, 3);
    EXPECT_EQ(snapshot.fields[1].first, 3);
    EXPECT_EQ(snapshot.fields[1].count, 0);

    schema = kernel::runtime().type_id("snapshot_test.propsets.Optional", false);
    bind({"value", "history"});
    EXPECT_NE(source().storage, ValueStorage::propset);
    const std::array absent{PropsetFieldSelection{owner, 0}, PropsetFieldSelection{owner, 1, 5, 2}};
    ASSERT_TRUE(capture(absent)) << error;
    EXPECT_NE(source().storage, ValueStorage::propset);
    EXPECT_EQ(snapshot.fields.size(), 2);
    EXPECT_FALSE(snapshot.fields[0].present);
    EXPECT_FALSE(snapshot.fields[1].present);
    EXPECT_TRUE(snapshot.integers.empty());
}

TEST_F(PropsetSnapshots, PreservesFixedNewtypeValuesAndClipsLastPage)
{
    bind({"sigils"});
    ASSERT_EQ(bindings.fields().size(), 1);
    EXPECT_EQ(bindings.fields()[0].element_name, "snapshot_test.propsets.Sigil");
    EXPECT_EQ(bindings.fields()[0].extent, 2);
    write("sigils", Value::make_int(INT32_MIN), 0);
    write("sigils", Value::make_int(INT32_MAX), 1);
    const std::array input{PropsetFieldSelection{owner, 0, 1, 128}};
    ASSERT_TRUE(capture(input)) << error;
    EXPECT_EQ(snapshot.integers, (std::vector<int32_t>{INT32_MAX}));
    EXPECT_EQ(snapshot.fields[0].total, 2);
    EXPECT_EQ(snapshot.fields[0].first, 1);
    EXPECT_EQ(snapshot.fields[0].count, 1);
    const std::array bad{PropsetFieldSelection{owner, 0, 3, 1}};
    expect_unchanged_failure(bad);
}

TEST_F(PropsetSnapshots, EmptyBatchesPublishNoFieldsAndClearPriorError)
{
    auto& rt = kernel::runtime();
    error = "previous failure";
    ASSERT_TRUE(rt.describe_propset_fields({}, bindings, error)) << error;
    EXPECT_TRUE(error.empty());
    snapshot.integers.push_back(123);
    error = "previous failure";
    ASSERT_TRUE(capture({})) << error;
    EXPECT_TRUE(error.empty());
    EXPECT_TRUE(snapshot.fields.empty());
    EXPECT_TRUE(snapshot.integers.empty());
}

TEST_F(PropsetSnapshots, CapturesBoundedPagesAndRejectsOverlapsAndBadRangesAtomically)
{
    bind({"history", "charge"});
    std::vector<Value> values(256);
    for (int32_t i = 0; i < 256; ++i) {
        values[i] = Value::make_int(i);
    }
    array("history", values);
    const std::array pages{PropsetFieldSelection{owner, 0, 0, 128}, PropsetFieldSelection{owner, 0, 128, 128}};
    ASSERT_TRUE(capture(pages)) << error;
    ASSERT_EQ(snapshot.integers.size(), 256);
    EXPECT_EQ(snapshot.integers.front(), 0);
    EXPECT_EQ(snapshot.integers.back(), 255);
    EXPECT_EQ(snapshot.fields[1].offset, 128);
    EXPECT_EQ(snapshot.fields[1].total, 256);
    const std::array overlap{pages[0], PropsetFieldSelection{owner, 0, 127, 128}};
    expect_unchanged_failure(overlap);
    for (auto invalid : {PropsetFieldSelection{owner, 0, 257, 1}, {owner, 0, 0, 0},
             {owner, 0, 0, 129}, {owner, 0, UINT32_MAX, 128}, {owner, 1, 1, 1},
             {owner, 1, 0, 2}, {owner, 2, 0, 1}}) {
        expect_unchanged_failure(std::span{&invalid, 1});
    }
    std::vector<PropsetFieldSelection> too_many(129, pages[0]);
    expect_unchanged_failure(too_many);
    auto end = PropsetFieldSelection{owner, 0, 256, 1};
    ASSERT_TRUE(capture(std::span{&end, 1})) << error;
    EXPECT_TRUE(snapshot.fields[0].present);
    EXPECT_EQ(snapshot.fields[0].count, 0);
}

TEST_F(PropsetSnapshots, RejectsNonfiniteValuesWithFieldAndElementContext)
{
    bind({"charge", "samples"});
    array("samples", {Value::make_float(1.0f)});
    const std::array input{PropsetFieldSelection{owner, 0}, PropsetFieldSelection{owner, 1}};
    ASSERT_TRUE(capture(input)) << error;
    for (float bad : {std::numeric_limits<float>::infinity(), -std::numeric_limits<float>::infinity(), std::numeric_limits<float>::quiet_NaN()}) {
        array("samples", {Value::make_float(bad)});
        expect_unchanged_failure(input);
        EXPECT_NE(error.find("snapshot_test.propsets.Resonance"), std::string::npos);
        EXPECT_NE(error.find("samples"), std::string::npos);
        EXPECT_NE(error.find("element 0"), std::string::npos);
        EXPECT_NE(error.find(std::to_string(owner.to_ull())), std::string::npos);
    }
}

TEST_F(PropsetSnapshots, RejectsMissingArrayStorageWithoutRepair)
{
    bind({"history"});
    array("history", {Value::make_int(9)});
    const std::array input{PropsetFieldSelection{owner}};
    ASSERT_TRUE(capture(input)) << error;
    auto& rt = kernel::runtime();
    auto ref = source();
    const auto* def = rt.get_struct_def(schema);
    const auto& member = def->fields[field("history")];
    ASSERT_TRUE(member.is_object_component_array);
    auto* slot = ref.data.propset_ptr + sizeof(PropsetHeader) + member.offset;
    HeapPtr original_array;
    std::memcpy(&original_array, slot, sizeof(original_array));
    std::memset(slot, 0, sizeof(original_array));
    const size_t bytes = sizeof(PropsetHeader) + def->size;
    const std::vector<uint8_t> before(ref.data.propset_ptr, ref.data.propset_ptr + bytes);
    expect_unchanged_failure(input);
    EXPECT_EQ(std::memcmp(before.data(), ref.data.propset_ptr, bytes), 0);
    std::memcpy(slot, &original_array, sizeof(original_array));
    ASSERT_TRUE(capture(input)) << error;
    EXPECT_EQ(snapshot.integers, (std::vector<int32_t>{9}));
}

TEST_F(PropsetSnapshots, RejectsInvalidOwnersEvenWhenPropsetIsAbsent)
{
    bind({"charge"});
    auto input = PropsetFieldSelection{owner};
    ASSERT_TRUE(capture(std::span{&input, 1})) << error;
    input.owner.version ^= 1;
    expect_unchanged_failure(std::span{&input, 1});
    input.owner = owner;
    input.owner.type = ObjectType::item;
    expect_unchanged_failure(std::span{&input, 1});
    input.owner = kernel::objects().make<Item>()->handle();
    expect_unchanged_failure(std::span{&input, 1});
    EXPECT_NE(error.find("owner type"), std::string::npos);
    schema = kernel::runtime().type_id("snapshot_test.propsets.Optional", false);
    bind({"value"});
    input.owner = owner;
    kernel::objects().destroy(owner);
    expect_unchanged_failure(std::span{&input, 1});
}

TEST_F(PropsetSnapshots, RejectsStaleAndMissingBindingsAfterRuntimeReplacement)
{
    bind({"charge"});
    const std::array input{PropsetFieldSelection{owner}};
    ASSERT_TRUE(capture(input)) << error;
    kernel::services().shutdown();
    ASSERT_NO_THROW(kernel::services().start());
    owner = kernel::objects().make<Creature>()->handle();
    const std::array replacement{PropsetFieldSelection{owner}};
    expect_unchanged_failure(replacement);
    EXPECT_NE(error.find("Stale"), std::string::npos);
    bindings = {};
    expect_unchanged_failure(replacement);
    schema = kernel::runtime().type_id("snapshot_test.propsets.Resonance", false);
    bind({"charge"});
    ASSERT_TRUE(capture(replacement)) << error;
}

TEST_F(PropsetSnapshots, RejectsUnsupportedAndDuplicateDescriptionsAtomically)
{
    bind({"charge"});
    auto& rt = kernel::runtime();
    for (auto bad : {field("note"), field("target"), UINT32_MAX}) {
        const std::array requests{PropsetFieldRequest{schema, field("sigil")}, PropsetFieldRequest{schema, bad}};
        EXPECT_FALSE(rt.describe_propset_fields(requests, bindings, error));
        ASSERT_EQ(bindings.fields().size(), 1);
        EXPECT_EQ(bindings.fields()[0].field_name, "charge");
    }
    const std::array repeated{PropsetFieldRequest{schema, field("charge")}, PropsetFieldRequest{schema, field("charge")}};
    EXPECT_FALSE(rt.describe_propset_fields(repeated, bindings, error));
    const std::array non_schema{PropsetFieldRequest{rt.int_type(), 0}};
    EXPECT_FALSE(rt.describe_propset_fields(non_schema, bindings, error));
    std::vector<PropsetFieldRequest> too_many(propset_bindings_fields_limit + 1, {schema, field("charge")});
    EXPECT_FALSE(rt.describe_propset_fields(too_many, bindings, error));
    ASSERT_EQ(bindings.fields().size(), 1);
}

TEST_F(PropsetSnapshots, EnforcesOwnerArrayAndSelectionBudgets)
{
    bind({"history"});
    std::vector<Value> values(65536, Value::make_int(1));
    array("history", values);
    std::vector<PropsetFieldSelection> selections;
    for (uint32_t i = 0; i < 128; ++i) {
        selections.push_back({owner, 0, i * 128, 128});
    }
    ASSERT_TRUE(capture(selections)) << error;
    EXPECT_EQ(snapshot.fields.size(), 128);
    EXPECT_EQ(snapshot.integers.size(), 16384);
    values.push_back(Value::make_int(2));
    array("history", values);
    expect_unchanged_failure(selections);
    EXPECT_NE(error.find("65536"), std::string::npos);
    selections.clear();
    for (uint32_t i = 0; i < 16; ++i) {
        selections.push_back({kernel::objects().make<Creature>()->handle()});
    }
    ASSERT_TRUE(capture(selections)) << error;
    selections.push_back({kernel::objects().make<Creature>()->handle()});
    expect_unchanged_failure(selections);
    EXPECT_NE(error.find("16 objects"), std::string::npos);
}

TEST_F(PropsetSnapshots, CapturesCompleteRecordEditsBeyondDisplayPagesWithReadGuards)
{
    auto& rt = kernel::runtime();
    const std::array assignments{PropsetAssignmentDefinition{"snapshot_test.propsets.Resonance", "records"}};
    PropsetViewBindings compiled;
    ASSERT_TRUE(declare_propset_views(rt, 7, 9, {}, compiled, error, {}, assignments)) << error;
    const auto& authority = compiled.fields();
    PropsetVersions versions;
    ASSERT_TRUE(bind_propset_versions(rt, authority, {}, versions, error)) << error;
    const std::array selected{PropsetGrantedField{owner, 1, 1}};
    PropsetRecordAssignmentBatch captured;
    ASSERT_TRUE(capture_propset_record_assignments(rt, authority, selected, versions, selected, captured, error)) << error;
    ASSERT_EQ(captured.fields.size(), 1);
    EXPECT_EQ(captured.fields[0].expected.count, 0);
    EXPECT_EQ(captured.fields[0].version, 1);
    EXPECT_TRUE(versions.rows().empty());
    auto batch = captured;
    auto& desired = batch.fields[0].desired;
    desired.total = desired.count = 300;
    desired.integers.resize(300);
    desired.reals.resize(300, -0.0f);
    for (int32_t i = 0; i < 300; ++i) {
        desired.integers[i] = i;
    }
    PreparedPropsetRecordAssignments prepared;
    ASSERT_TRUE(prepare_propset_record_assignments(rt, authority, selected, versions, batch, prepared, error)) << error;
    PropsetRecordAssignmentBatch effects;
    ASSERT_TRUE(publish_propset_record_assignments(rt, versions, std::move(prepared), effects));
    ASSERT_TRUE(capture_propset_record_assignments(rt, authority, selected, versions, selected, captured, error)) << error;
    ASSERT_EQ(captured.fields.size(), 1);
    EXPECT_EQ(captured.fields[0].expected.count, 300);
    EXPECT_EQ(captured.fields[0].expected, desired);
    EXPECT_EQ(captured.fields[0].desired, desired);
    EXPECT_EQ(captured.fields[0].version, 2);
    EXPECT_TRUE(std::signbit(captured.fields[0].expected.reals.back()));
    const auto saved = captured;
    EXPECT_FALSE(capture_propset_record_assignments(rt, authority, {}, versions, selected, captured, error));
    EXPECT_EQ(captured, saved);
    const std::array duplicate{selected[0], selected[0]};
    EXPECT_FALSE(capture_propset_record_assignments(rt, authority, selected, versions, duplicate, captured, error));
    EXPECT_EQ(captured, saved);
    // A valid transition can create a collection whose doubled readback would
    // exceed the edit budget. Reject complete capture, never truncate to a page.
    batch = saved;
    batch.fields[0].desired.total = batch.fields[0].desired.count = 4100;
    batch.fields[0].desired.integers.resize(4100);
    batch.fields[0].desired.reals.resize(4100);
    ASSERT_TRUE(prepare_propset_record_assignments(rt, authority, selected, versions, batch, prepared, error)) << error;
    ASSERT_TRUE(publish_propset_record_assignments(rt, versions, std::move(prepared), effects));
    EXPECT_FALSE(capture_propset_record_assignments(rt, authority, selected, versions, selected, captured, error));
    EXPECT_NE(error.find("8192 cells"), std::string::npos);
    EXPECT_EQ(captured, saved);
    ASSERT_TRUE(capture_propset_record_assignments(rt, authority, {}, versions, {}, captured, error)) << error;
    EXPECT_TRUE(captured.fields.empty());
}

TEST_F(PropsetSnapshots, RecordRevisionSeedsDoNotInstantiateMissingStorage)
{
    restart(std::string{schemas} + "\n[[propset]] type Unattached { records: array!(Pair); };\n");
    auto& rt = kernel::runtime();
    const auto type = rt.type_id("snapshot_test.propsets.Unattached", false);
    ASSERT_NE(type, invalid_type_id);
    EXPECT_NE(rt.find_propset_ref(type, owner).storage, ValueStorage::propset);
    const std::array assignments{PropsetAssignmentDefinition{"snapshot_test.propsets.Unattached", "records"}};
    PropsetViewBindings compiled;
    ASSERT_TRUE(declare_propset_views(rt, 7, 9, {}, compiled, error, {}, assignments)) << error;
    PropsetVersions versions;
    const PropsetSlotVersion seed{{owner, 1, 1}, propset_array_version_element, 5};
    EXPECT_FALSE(bind_propset_versions(rt, compiled.fields(), {&seed, 1}, versions, error));
    EXPECT_NE(error.find("component is absent"), std::string::npos);
    EXPECT_EQ(versions.world(), 0);
    EXPECT_TRUE(versions.rows().empty());
    EXPECT_NE(rt.find_propset_ref(type, owner).storage, ValueStorage::propset);
}

TEST_F(PropsetSnapshots, RestoresRecordRevisionsWithLiveStorageAndAtomicSeedFailure)
{
    const std::array assignments{
        PropsetAssignmentDefinition{"snapshot_test.propsets.Resonance", "charge"},
        PropsetAssignmentDefinition{"snapshot_test.propsets.Resonance", "records"}};
    PropsetViewBindings compiled;
    ASSERT_TRUE(declare_propset_views(kernel::runtime(), 7, 9, {}, compiled, error, {}, assignments)) << error;
    const std::array seeds{
        PropsetSlotVersion{{owner, 1, 1}, 0, 3},
        PropsetSlotVersion{{owner, 1, 2}, propset_array_version_element, 5}};
    PropsetVersions versions;
    ASSERT_TRUE(bind_propset_versions(kernel::runtime(), compiled.fields(), seeds, versions, error)) << error;
    EXPECT_EQ(std::vector(versions.rows().begin(), versions.rows().end()), std::vector(seeds.begin(), seeds.end()));
    const auto saved = std::vector(versions.rows().begin(), versions.rows().end());
    ASSERT_TRUE(declare_propset_views(kernel::runtime(), 7, 10, {}, compiled, error, {}, assignments)) << error;
    const auto unchanged = [&] {
        EXPECT_EQ(versions.generation(), 9);
        EXPECT_EQ(std::vector(versions.rows().begin(), versions.rows().end()), saved);
    };
    for (auto element : {0u, 1u}) {
        auto invalid = seeds;
        invalid[1].element = element;
        EXPECT_FALSE(bind_propset_versions(kernel::runtime(), compiled.fields(), invalid, versions, error));
        unchanged();
    }
    for (auto revision : {uint64_t{0}, uint64_t{1}, uint64_t{INT64_MAX} + 1}) {
        auto invalid = seeds;
        invalid[1].version = revision;
        EXPECT_FALSE(bind_propset_versions(kernel::runtime(), compiled.fields(), invalid, versions, error));
        unchanged();
    }
    auto duplicate = saved;
    duplicate.push_back(saved[1]);
    EXPECT_FALSE(bind_propset_versions(kernel::runtime(), compiled.fields(), duplicate, versions, error));
    unchanged();
    kernel::objects().destroy(owner);
    EXPECT_FALSE(bind_propset_versions(kernel::runtime(), compiled.fields(), seeds, versions, error));
    unchanged();

    restart(schemas);
    auto& rt = kernel::runtime();
    ASSERT_TRUE(declare_propset_views(rt, 7, 10, {}, compiled, error, {}, assignments)) << error;
    auto rebound = seeds;
    for (auto& row : rebound) {
        row.target.owner = owner;
    }
    ASSERT_TRUE(bind_propset_versions(rt, compiled.fields(), rebound, versions, error)) << error;
    EXPECT_EQ(versions.runtime_generation(), compiled.fields().runtime_generation());
    EXPECT_EQ(versions.generation(), 10);
    PropsetRecordBindings records;
    const std::array requests{PropsetFieldRequest{schema, field("records")}};
    ASSERT_TRUE(rt.describe_propset_records(requests, records, error)) << error;
    RecordPage page;
    const PropsetFieldSelection selection{owner};
    ASSERT_TRUE(rt.capture_propset_records(records, {&selection, 1}, {&page, 1}, error)) << error;
    auto desired = page;
    desired.total = desired.count = 1;
    desired.integers = {19};
    desired.reals = {3.0f};
    PropsetRecordAssignmentBatch batch{7, 10, {{{owner, 1, 2}, page, desired, 5}}};
    const PropsetGrantedField grant{owner, 1, 2};
    PreparedPropsetRecordAssignments prepared;
    ASSERT_TRUE(prepare_propset_record_assignments(rt, compiled.fields(), {&grant, 1}, versions, batch, prepared, error)) << error;
    PropsetRecordAssignmentBatch effects;
    ASSERT_TRUE(publish_propset_record_assignments(rt, versions, std::move(prepared), effects));
    ASSERT_EQ(versions.rows().size(), 2);
    EXPECT_EQ(versions.rows()[0].version, 3);
    EXPECT_EQ(versions.rows()[1].version, 6);
}

TEST_F(PropsetSnapshots, RecordAssignmentsShareRevisionsAndPublishAtomically)
{
    auto& rt = kernel::runtime();
    const std::array assignments{PropsetAssignmentDefinition{"snapshot_test.propsets.Resonance", "records"}};
    PropsetViewBindings compiled;
    ASSERT_TRUE(declare_propset_views(rt, 7, 9, {}, compiled, error, {}, assignments)) << error;
    const auto& authority = compiled.fields();
    PropsetVersions versions;
    ASSERT_TRUE(bind_propset_versions(rt, authority, {}, versions, error)) << error;
    PropsetRecordBindings records;
    const std::array requests{PropsetFieldRequest{schema, field("records")}};
    ASSERT_TRUE(rt.describe_propset_records(requests, records, error)) << error;
    std::array<RecordPage, 1> pages;
    const std::array selections{PropsetFieldSelection{owner}};
    ASSERT_TRUE(rt.capture_propset_records(records, selections, pages, error)) << error;
    const auto empty = pages[0];
    auto desired = empty;
    desired.total = desired.count = 1;
    desired.integers = {17};
    desired.reals = {-0.0f};
    PropsetRecordAssignmentBatch batch{7, 9, {{{owner, 1, 1}, empty, desired, 1}}};
    const std::array grants{PropsetGrantedField{owner, 1, 1}};
    PreparedPropsetRecordAssignments prepared;
    AdmissionFailure failure = AdmissionFailure::none;
    EXPECT_FALSE(prepare_propset_record_assignments(rt, authority, {}, versions, batch, prepared, error, &failure));
    EXPECT_EQ(failure, AdmissionFailure::rejected);
    ASSERT_TRUE(prepare_propset_record_assignments(rt, authority, grants, versions, batch, prepared, error, &failure)) << error;
    EXPECT_TRUE(versions.rows().empty());
    ASSERT_TRUE(rt.capture_propset_records(records, selections, pages, error)) << error;
    EXPECT_EQ(pages[0], empty);
    auto invalid = batch;
    invalid.fields[0].version = 2;
    EXPECT_FALSE(prepare_propset_record_assignments(rt, authority, grants, versions, invalid, prepared, error, &failure));
    EXPECT_EQ(failure, AdmissionFailure::conflict);
    EXPECT_TRUE(prepared.ready());
    PropsetRecordAssignmentBatch effects;
    ASSERT_TRUE(publish_propset_record_assignments(rt, versions, std::move(prepared), effects));
    EXPECT_FALSE(publish_propset_record_assignments(rt, versions, std::move(prepared), effects));
    EXPECT_EQ(effects, batch);
    ASSERT_EQ(versions.rows().size(), 1);
    EXPECT_EQ(versions.rows()[0].element, propset_array_version_element);
    EXPECT_EQ(versions.rows()[0].version, 2);
    ASSERT_TRUE(rt.capture_propset_records(records, selections, pages, error)) << error;
    EXPECT_EQ(pages[0], desired);
    EXPECT_TRUE(std::signbit(pages[0].reals[0]));
    EXPECT_FALSE(prepare_propset_record_assignments(rt, authority, grants, versions, batch, prepared, error, &failure));
    EXPECT_EQ(failure, AdmissionFailure::conflict);
    batch.fields[0] = {grants[0], desired, desired, 2};
    ASSERT_TRUE(prepare_propset_record_assignments(rt, authority, grants, versions, batch, prepared, error)) << error;
    EXPECT_TRUE(prepared.changes().fields.empty());
    ASSERT_TRUE(publish_propset_record_assignments(rt, versions, std::move(prepared), effects));
    EXPECT_EQ(versions.rows()[0].version, 2);

    const auto second = kernel::objects().make<Creature>()->handle();
    std::array both{grants[0], PropsetGrantedField{second, 1, 1}};
    std::ranges::sort(both);
    batch.fields[0].desired = empty;
    batch.fields.push_back({{second, 1, 1}, desired, empty, 1});
    EXPECT_FALSE(prepare_propset_record_assignments(rt, authority, both, versions, batch, prepared, error, &failure));
    EXPECT_EQ(failure, AdmissionFailure::conflict);
    ASSERT_TRUE(rt.capture_propset_records(records, selections, pages, error)) << error;
    EXPECT_EQ(pages[0], desired);
    EXPECT_EQ(versions.rows().size(), 1);
    batch.fields[1].expected = empty;
    batch.fields[1].desired = desired;
    ASSERT_TRUE(prepare_propset_record_assignments(rt, authority, both, versions, batch, prepared, error)) << error;
    ASSERT_TRUE(publish_propset_record_assignments(rt, versions, std::move(prepared), effects));
    EXPECT_EQ(effects.fields.size(), 2);
    ASSERT_EQ(versions.rows().size(), 2);
    ASSERT_TRUE(rt.capture_propset_records(records, selections, pages, error)) << error;
    EXPECT_EQ(pages[0], empty);
    const std::array other_selection{PropsetFieldSelection{second}};
    ASSERT_TRUE(rt.capture_propset_records(records, other_selection, pages, error)) << error;
    EXPECT_EQ(pages[0], desired);

    auto bounded = assignments;
    bounded[0].minimum = 0;
    EXPECT_FALSE(declare_propset_views(rt, 7, 10, {}, compiled, error, {}, bounded));
    EXPECT_EQ(compiled.fields().manifest().generation, 9);
}

TEST_F(PropsetSnapshots, RecordManifestSharesFieldIdentityAndRejectsPrimitiveCapture)
{
    const std::array exports{
        PropsetExportField{"snapshot_test.propsets.Resonance", "records", 128},
        PropsetExportField{"snapshot_test.propsets.Resonance", "charge"},
        PropsetExportField{"snapshot_test.propsets.Resonance", "sigil"}};
    PropsetBindings host, client;
    ASSERT_TRUE(declare_propset_fields(kernel::runtime(), 7, 9, exports, host, error)) << error;
    const auto& manifest = host.manifest();
    ASSERT_EQ(manifest.record_schemas.size(), 1);
    EXPECT_EQ(manifest.record_schemas[0].name, "snapshot_test.propsets.Pair");
    ASSERT_EQ(manifest.record_schemas[0].columns.size(), 2);
    EXPECT_EQ(manifest.record_schemas[0].columns[0].name, "x");
    EXPECT_EQ(manifest.record_schemas[0].columns[1].type, DataValueType::floating);
    const auto& fields = manifest.schemas[0].fields;
    ASSERT_EQ(fields.size(), 3);
    EXPECT_EQ(fields[0].name, "charge");
    EXPECT_EQ(fields[1].name, "records");
    EXPECT_EQ(fields[1].shape, PropsetFieldShape::record_array);
    EXPECT_EQ(fields[1].record, 1);
    EXPECT_TRUE(fields[1].types.empty());
    EXPECT_EQ(fields[2].name, "sigil");
    std::string encoded;
    ASSERT_TRUE(encode_propset_manifests({&manifest, 1}, {&encoded, 1}, error)) << error;
    ASSERT_GT(encoded.size(), 6);
    EXPECT_EQ(encoded[4], 1);
    const std::string_view bytes = encoded;
    PropsetManifest received;
    ASSERT_TRUE(decode_propset_manifests({&bytes, 1}, {&received, 1}, error)) << error;
    EXPECT_EQ(received, manifest);
    ASSERT_TRUE(bind_propset_schemas(kernel::runtime(), received, client, error)) << error;
    auto invalid = manifest;
    invalid.schemas[0].fields[1].record = 2;
    EXPECT_FALSE(validate_propset_manifests({&invalid, 1}, error));
    invalid = manifest;
    invalid.record_schemas[0].columns[0].name = "different";
    EXPECT_FALSE(bind_propset_schemas(kernel::runtime(), invalid, client, error));
    EXPECT_EQ(client.manifest(), manifest);
    received.resource_preparations = {{"remote_provider", 1, 2}};
    ASSERT_TRUE(bind_propset_schemas(kernel::runtime(), received, client, error)) << error;
    EXPECT_EQ(client.manifest(), received); // No matching local provider is required.

    bind({"records"});
    const std::array selected{PropsetFieldSelection{owner}};
    EXPECT_FALSE(capture(selected));
    EXPECT_NE(error.find("Record arrays require record capture"), std::string::npos);
    PropsetCaptureRequest request{7, 9, 0, {{{owner, 1, 2}, 0, 128}}};
    PropsetBaseline baseline;
    baseline.world = 7;
    baseline.generation = 9;
    baseline.fields.push_back({{owner, 1, 2}});
    EXPECT_FALSE(validate_propset_baselines(manifest, {&request, 1}, {&baseline, 1}, error));
    EXPECT_NE(error.find("Record arrays require record baselines"), std::string::npos);
}

TEST_F(PropsetSnapshots, NegotiatesExportedNamesAcrossDifferentRuntimeIdsAndFieldOrders)
{
    const auto old_type = schema;
    const std::array exports{
        PropsetExportField{"snapshot_test.propsets.Resonance", "history", 200},
        PropsetExportField{"snapshot_test.propsets.Resonance", "charge"},
        PropsetExportField{"snapshot_test.propsets.Resonance", "sigil"},
    };
    PropsetBindings host, client;
    ASSERT_TRUE(declare_propset_fields(kernel::runtime(), 7, 9, exports, host, error)) << error;
    ASSERT_EQ(host.manifest().schemas.size(), 1);
    const auto& fields = host.manifest().schemas[0].fields;
    ASSERT_EQ(fields.size(), 3);
    EXPECT_EQ(fields[0].name, "charge");
    EXPECT_EQ(fields[1].name, "history");
    EXPECT_EQ(fields[1].total_limit, 200);
    EXPECT_EQ(fields[2].types.front().name, "snapshot_test.propsets.Sigil");
    std::string encoded;
    ASSERT_TRUE(encode_propset_manifests(std::span{&host.manifest(), 1}, std::span{&encoded, 1}, error)) << error;
    std::string changed = std::string{"type Unrelated(int);\n"} + schemas;
    const std::string before = "sigil: Sigil; charge: int;";
    changed.replace(changed.find(before), before.size(), "charge: int; sigil: Sigil;");
    restart(changed);
    EXPECT_NE(schema, old_type);
    PropsetManifest received;
    const std::string_view bytes = encoded;
    ASSERT_TRUE(decode_propset_manifests(std::span{&bytes, 1}, std::span{&received, 1}, error)) << error;
    ASSERT_TRUE(bind_propset_schemas(kernel::runtime(), received, client, error)) << error;
    EXPECT_EQ(client.manifest(), host.manifest());
    write("charge", Value::make_int(42));
    PropsetReadGrant grant;
    const std::array selected{PropsetGrantedField{owner, 1, 1}};
    ASSERT_TRUE(grant_propset_fields(client, 0, selected, grant, error)) << error;
    PropsetCaptureRequest request{7, 9, 0, {{{owner, 1, 1}, 0, 1}}};
    ASSERT_TRUE(capture_granted_propsets(kernel::runtime(), client, grant, request, 0, snapshot, error)) << error;
    EXPECT_EQ(snapshot.integers, (std::vector<int32_t>{42}));
    EXPECT_EQ(snapshot.fields[0].binding, 0);
    // Old local bindings cannot capture after Runtime replacement, even though
    // their canonical manifest is structurally equal.
    EXPECT_FALSE(capture_granted_propsets(kernel::runtime(), host, grant, request, 0, snapshot, error));
    EXPECT_NE(error.find("stale propset field grant"), std::string::npos);
}

TEST_F(PropsetSnapshots, RejectsChangedTypeDespiteSameRuntimeTypeId)
{
    const auto old_type = schema;
    PropsetBindings host, client;
    const std::array exports{PropsetExportField{"snapshot_test.propsets.Resonance", "charge"}};
    ASSERT_TRUE(declare_propset_fields(kernel::runtime(), 1, 1, exports, host, error)) << error;
    ASSERT_TRUE(bind_propset_schemas(kernel::runtime(), host.manifest(), client, error)) << error;
    std::string changed = schemas;
    const std::string before = "charge: int;";
    changed.replace(changed.find(before), before.size(), "charge: float;");
    restart(changed);
    ASSERT_EQ(schema, old_type);
    EXPECT_FALSE(bind_propset_schemas(kernel::runtime(), host.manifest(), client, error));
    EXPECT_NE(error.find("structure mismatch"), std::string::npos);
    EXPECT_NE(error.find("charge"), std::string::npos);
    EXPECT_EQ(client.manifest(), host.manifest());
}

TEST_F(PropsetSnapshots, RebindingAfterRuntimeReplacementRequiresFreshGrants)
{
    PropsetBindings authority, replacement;
    const std::array exports{PropsetExportField{"snapshot_test.propsets.Resonance", "charge"}};
    ASSERT_TRUE(declare_propset_fields(kernel::runtime(), 1, 2, exports, authority, error)) << error;
    PropsetReadGrant grant;
    const std::array allowed{PropsetGrantedField{owner, 1, 1}};
    ASSERT_TRUE(grant_propset_fields(authority, 0, allowed, grant, error)) << error;
    restart(schemas);
    ASSERT_TRUE(bind_propset_schemas(kernel::runtime(), authority.manifest(), replacement, error)) << error;
    PropsetCaptureRequest request{1, 2, 0, {{{owner, 1, 1}, 0, 1}}};
    EXPECT_FALSE(capture_granted_propsets(kernel::runtime(), replacement, grant, request, 0, snapshot, error));
    EXPECT_NE(error.find("stale propset field grant"), std::string::npos);
    const std::array fresh{PropsetGrantedField{owner, 1, 1}};
    ASSERT_TRUE(grant_propset_fields(replacement, 0, fresh, grant, error)) << error;
    ASSERT_TRUE(capture_granted_propsets(kernel::runtime(), replacement, grant, request, 0, snapshot, error)) << error;
}

TEST_F(PropsetSnapshots, RejectsChangedNewtypeChainAndObjectRestriction)
{
    PropsetBindings host, client;
    const std::array exports{PropsetExportField{"snapshot_test.propsets.Resonance", "sigil"}};
    ASSERT_TRUE(declare_propset_fields(kernel::runtime(), 1, 1, exports, host, error)) << error;
    std::string changed = schemas;
    const std::string before = "type Sigil(int);";
    changed.replace(changed.find(before), before.size(), "type Base(int); type Sigil(Base);");
    restart(changed);
    EXPECT_FALSE(bind_propset_schemas(kernel::runtime(), host.manifest(), client, error));
    EXPECT_NE(error.find("structure mismatch"), std::string::npos);
    changed = schemas;
    changed.replace(changed.find("propset(Creature)"), std::string_view{"propset(Creature)"}.size(), "propset(Item)");
    restart(changed);
    EXPECT_FALSE(bind_propset_schemas(kernel::runtime(), host.manifest(), client, error));
    EXPECT_NE(error.find("restriction mismatch"), std::string::npos);
}

TEST_F(PropsetSnapshots, RequiresEveryFieldGrantBeforeReadingAnyValues)
{
    PropsetBindings authority;
    const std::array exports{PropsetExportField{"snapshot_test.propsets.Resonance", "charge"},
        PropsetExportField{"snapshot_test.propsets.Resonance", "phase"},
        PropsetExportField{"snapshot_test.propsets.Resonance", "history", 4}};
    ASSERT_TRUE(declare_propset_fields(kernel::runtime(), 1, 2, exports, authority, error)) << error;
    PropsetReadGrant grant;
    const std::array allowed{PropsetGrantedField{owner, 1, 1}, PropsetGrantedField{owner, 1, 3}};
    ASSERT_TRUE(grant_propset_fields(authority, 3, allowed, grant, error)) << error;
    write("charge", Value::make_int(4));
    PropsetCaptureRequest request{1, 2, 3, {{{owner, 1, 1}, 0, 1}}};
    ASSERT_TRUE(capture_granted_propsets(kernel::runtime(), authority, grant, request, 3, snapshot, error)) << error;
    const auto prior = snapshot;
    write("phase", Value::make_float(std::numeric_limits<float>::quiet_NaN()));
    request.fields = {{{owner, 1, 3}, 0, 1}, {{owner, 1, 2}, 0, 1}};
    EXPECT_FALSE(capture_granted_propsets(kernel::runtime(), authority, grant, request, 3, snapshot, error));
    EXPECT_NE(error.find("access denied"), std::string::npos);
    EXPECT_EQ(error.find("finite"), std::string::npos);
    EXPECT_EQ(snapshot.fields, prior.fields);
    EXPECT_EQ(snapshot.integers, prior.integers);
    // Replacement with no fields revokes earlier grants.
    ASSERT_TRUE(grant_propset_fields(authority, 3, {}, grant, error)) << error;
    request.fields = {{{owner, 1, 1}, 0, 1}};
    EXPECT_FALSE(capture_granted_propsets(kernel::runtime(), authority, grant, request, 3, snapshot, error));
    EXPECT_NE(error.find("access denied"), std::string::npos);
}

TEST_F(PropsetSnapshots, FencesWrongContextChangedManifestAndObjectReuse)
{
    PropsetBindings authority, changed;
    const std::array exports{PropsetExportField{"snapshot_test.propsets.Resonance", "charge"}};
    ASSERT_TRUE(declare_propset_fields(kernel::runtime(), 1, 2, exports, authority, error)) << error;
    const std::array allowed{PropsetGrantedField{owner, 1, 1}};
    PropsetReadGrant grant;
    ASSERT_TRUE(grant_propset_fields(authority, 3, allowed, grant, error)) << error;
    PropsetCaptureRequest request{1, 2, 3, {{{owner, 1, 1}, 0, 1}}};
    ASSERT_TRUE(capture_granted_propsets(kernel::runtime(), authority, grant, request, 3, snapshot, error)) << error;
    for (auto invalid : {PropsetCaptureRequest{2, 2, 3, request.fields},
             PropsetCaptureRequest{1, 3, 3, request.fields}, PropsetCaptureRequest{1, 2, 4, request.fields}}) {
        EXPECT_FALSE(capture_granted_propsets(kernel::runtime(), authority, grant, invalid, 3, snapshot, error));
    }
    EXPECT_FALSE(capture_granted_propsets(kernel::runtime(), authority, grant, request, 4, snapshot, error));
    const std::array other{PropsetExportField{"snapshot_test.propsets.Resonance", "phase"}};
    ASSERT_TRUE(declare_propset_fields(kernel::runtime(), 1, 2, other, changed, error)) << error;
    EXPECT_FALSE(capture_granted_propsets(kernel::runtime(), changed, grant, request, 3, snapshot, error));
    EXPECT_NE(error.find("stale propset field grant"), std::string::npos);
    kernel::objects().destroy(owner);
    EXPECT_FALSE(capture_granted_propsets(kernel::runtime(), authority, grant, request, 3, snapshot, error));
    EXPECT_NE(error.find("stale propset owner"), std::string::npos);
}

TEST_F(PropsetSnapshots, EnforcesExportTotalPolicyAndPreservesPreviousGrantOnFailure)
{
    PropsetBindings authority;
    const std::array exports{PropsetExportField{"snapshot_test.propsets.Resonance", "history", 2}};
    ASSERT_TRUE(declare_propset_fields(kernel::runtime(), 1, 1, exports, authority, error)) << error;
    const std::array allowed{PropsetGrantedField{owner, 1, 1}};
    PropsetReadGrant grant;
    ASSERT_TRUE(grant_propset_fields(authority, 0, allowed, grant, error)) << error;
    const std::array duplicate{allowed[0], allowed[0]};
    EXPECT_FALSE(grant_propset_fields(authority, 0, duplicate, grant, error));
    const std::array invalid{PropsetGrantedField{owner, 0, 1}};
    EXPECT_FALSE(grant_propset_fields(authority, 0, invalid, grant, error));
    PropsetCaptureRequest request{1, 1, 0, {{{owner, 1, 1}, 0, 128}}};
    array("history", {Value::make_int(1), Value::make_int(2)});
    ASSERT_TRUE(capture_granted_propsets(kernel::runtime(), authority, grant, request, 0, snapshot, error)) << error;
    EXPECT_EQ(snapshot.integers, (std::vector<int32_t>{1, 2}));
    array("history", {Value::make_int(1), Value::make_int(2), Value::make_int(3)});
    EXPECT_FALSE(capture_granted_propsets(kernel::runtime(), authority, grant, request, 0, snapshot, error));
    EXPECT_NE(error.find("total 3 policy limit 2"), std::string::npos);
    EXPECT_EQ(snapshot.integers, (std::vector<int32_t>{1, 2}));
    const std::array repeated{exports[0], exports[0]};
    EXPECT_FALSE(declare_propset_fields(kernel::runtime(), 1, 1, repeated, authority, error));
    EXPECT_EQ(authority.manifest().schemas[0].fields.size(), 1);
    kernel::runtime().free_object_propsets(owner);
    request.fields[0].first = 3;
    request.fields[0].count = 1;
    EXPECT_FALSE(capture_granted_propsets(kernel::runtime(), authority, grant, request, 0, snapshot, error));
    EXPECT_NE(error.find("page starts beyond export policy"), std::string::npos);
    EXPECT_EQ(snapshot.integers, (std::vector<int32_t>{1, 2}));
    request.fields[0].first = 2;
    ASSERT_TRUE(capture_granted_propsets(kernel::runtime(), authority, grant, request, 0, snapshot, error)) << error;
    EXPECT_FALSE(snapshot.fields[0].present);
}

TEST_F(PropsetSnapshots, EmptyExportsDenyAllAndInvalidDeclarationsPreserveBindings)
{
    PropsetBindings authority;
    ASSERT_TRUE(declare_propset_fields(kernel::runtime(), 1, 1, {}, authority, error)) << error;
    EXPECT_TRUE(authority.manifest().schemas.empty());
    PropsetReadGrant grant;
    const std::array requested{PropsetGrantedField{owner, 1, 1}};
    EXPECT_FALSE(grant_propset_fields(authority, 0, requested, grant, error));
    for (const auto invalid : {
             PropsetExportField{"snapshot_test.propsets.Missing", "value"},
             PropsetExportField{"snapshot_test.propsets.Resonance", "missing"},
             PropsetExportField{"snapshot_test.propsets.Resonance", "history", 0},
             PropsetExportField{"snapshot_test.propsets.Resonance", "history", 65537}}) {
        EXPECT_FALSE(declare_propset_fields(kernel::runtime(), 1, 1, std::span{&invalid, 1}, authority, error));
        EXPECT_TRUE(authority.manifest().schemas.empty());
    }
}

TEST_F(PropsetSnapshots, IndependentPeersReceiveOnlyTheirGrantedFields)
{
    PropsetBindings authority;
    const std::array exports{PropsetExportField{"snapshot_test.propsets.Resonance", "charge"},
        PropsetExportField{"snapshot_test.propsets.Resonance", "history", 128}};
    ASSERT_TRUE(declare_propset_fields(kernel::runtime(), 5, 6, exports, authority, error)) << error;
    PropsetReadGrant first, second;
    const std::array charges{PropsetGrantedField{owner, 1, 1}};
    const std::array histories{PropsetGrantedField{owner, 1, 2}};
    ASSERT_TRUE(grant_propset_fields(authority, 7, charges, first, error)) << error;
    ASSERT_TRUE(grant_propset_fields(authority, 7, histories, second, error)) << error;
    write("charge", Value::make_int(17));
    array("history", {Value::make_int(8), Value::make_int(9)});
    PropsetCaptureRequest request{5, 6, 7, {{{owner, 1, 1}, 0, 1}}};
    ASSERT_TRUE(capture_granted_propsets(kernel::runtime(), authority, first, request, 7, snapshot, error)) << error;
    EXPECT_EQ(snapshot.integers, (std::vector<int32_t>{17}));
    EXPECT_FALSE(capture_granted_propsets(kernel::runtime(), authority, second, request, 7, snapshot, error));
    EXPECT_EQ(snapshot.integers, (std::vector<int32_t>{17}));
    request.fields = {{{owner, 1, 2}, 0, 128}};
    ASSERT_TRUE(capture_granted_propsets(kernel::runtime(), authority, second, request, 7, snapshot, error)) << error;
    EXPECT_EQ(snapshot.integers, (std::vector<int32_t>{8, 9}));
    ASSERT_TRUE(grant_propset_fields(authority, 7, {}, first, error)) << error;
    ASSERT_TRUE(capture_granted_propsets(kernel::runtime(), authority, second, request, 7, snapshot, error)) << error;
}

TEST_F(PropsetSnapshots, DescribesLargeSchemaOnceButKeepsCaptureSelectionBound)
{
    std::string wide = "[[propset]] type Wide {";
    for (uint32_t i = 0; i < propset_bindings_fields_limit; ++i) {
        wide += "field" + std::to_string(i) + ": int;";
    }
    wide += "};";
    restart(std::string{schemas} + wide);
    const auto type = kernel::runtime().type_id("snapshot_test.propsets.Wide", false);
    std::vector<PropsetFieldRequest> fields;
    for (uint32_t i = 0; i < propset_bindings_fields_limit; ++i) {
        fields.push_back({type, i});
    }
    ASSERT_TRUE(kernel::runtime().describe_propset_fields(fields, bindings, error)) << error;
    EXPECT_EQ(bindings.fields().size(), propset_bindings_fields_limit);
    const auto last = PropsetFieldSelection{owner, propset_bindings_fields_limit - 1};
    ASSERT_TRUE(capture(std::span{&last, 1})) << error;
    EXPECT_FALSE(snapshot.fields[0].present);
    std::vector<PropsetFieldSelection> selections(129, last);
    expect_unchanged_failure(selections);
    fields.push_back({type, 0});
    EXPECT_FALSE(kernel::runtime().describe_propset_fields(fields, bindings, error));
    EXPECT_NE(error.find("4096"), std::string::npos);

    std::vector<PropsetExportField> exports;
    for (const auto& description : bindings.fields()) {
        exports.push_back({"snapshot_test.propsets.Wide", description.field_name});
    }
    PropsetBindings authority;
    ASSERT_TRUE(declare_propset_fields(kernel::runtime(), 7, 8, exports, authority, error)) << error;
    EXPECT_EQ(authority.manifest().schemas[0].fields.size(), propset_fields_limit);
    std::vector<PropsetGrantedField> allowed;
    for (uint32_t i = 1; i <= propset_grants_limit; ++i) {
        allowed.push_back({owner, 1, i});
    }
    PropsetReadGrant grant;
    ASSERT_TRUE(grant_propset_fields(authority, 0, allowed, grant, error)) << error;
    PropsetCaptureRequest request{7, 8, 0, {{{owner, 1, propset_fields_limit}, 0, 1}}};
    ASSERT_TRUE(capture_granted_propsets(kernel::runtime(), authority, grant, request, 0, snapshot, error)) << error;
    EXPECT_FALSE(snapshot.fields[0].present);
    allowed.push_back(allowed[0]);
    EXPECT_FALSE(grant_propset_fields(authority, 0, allowed, grant, error));
    EXPECT_NE(error.find("4096"), std::string::npos);
    exports.push_back(exports[0]);
    EXPECT_FALSE(declare_propset_fields(kernel::runtime(), 7, 8, exports, authority, error));
    EXPECT_NE(error.find("4096"), std::string::npos);
}

TEST_F(PropsetSnapshots, ServerBaselinesDecodeAfterRuntimeAndObjectsAreGone)
{
    auto& rt = kernel::runtime();
    bind({"resources"});
    const PropsetFieldSelection resource_selection{owner, 0, 0, 128};
    ASSERT_TRUE(capture({&resource_selection, 1})) << error;
    const auto empty_resources = snapshot;
    auto populated_resources = snapshot;
    populated_resources.fields[0].total = populated_resources.fields[0].count = 3;
    populated_resources.resources = {"bell", "wind", "bell"};
    PreparedPropsetArrays prepared;
    ASSERT_TRUE(rt.prepare_propset_arrays(bindings, empty_resources, populated_resources, prepared, error)) << error;
    ASSERT_TRUE(rt.publish_propset_arrays(std::move(prepared)));
    write("charge", Value::make_int(INT32_MIN));
    write("sigil", Value::make_int(INT32_MAX));
    write("awake", Value::make_bool(true));
    write("phase", Value::make_float(-0.0f));
    write("bands", Value::make_int(9), 2);
    write("waves", Value::make_float(1.5f), 1);
    write("switches", Value::make_bool(true), 0);
    array("history", {Value::make_int(5), Value::make_int(5), Value::make_int(-7)});
    array("samples", {Value::make_float(-0.0f), Value::make_float(0.5f)});
    array("gates", {Value::make_bool(false), Value::make_bool(true)});
    std::vector<PropsetExportField> exports;
    for (const auto name : {"charge", "sigil", "awake", "phase", "bands", "waves", "switches", "history", "samples", "gates", "resources"}) {
        exports.push_back({"snapshot_test.propsets.Resonance", name});
    }
    PropsetBindings authority;
    ASSERT_TRUE(declare_propset_fields(rt, 7, 9, exports, authority, error)) << error;
    const auto manifest = authority.manifest();
    std::vector<PropsetGrantedField> fields;
    PropsetCaptureRequest request{7, 9, 11, {}};
    // Request in reverse order to distinguish advertised IDs from local bindings.
    for (uint32_t i = static_cast<uint32_t>(exports.size()); i > 0; --i) {
        fields.push_back({owner, 1, i});
        const auto count = manifest.schemas[0].fields[i - 1].shape == PropsetFieldShape::scalar ? 1u : 128u;
        request.fields.push_back({fields.back(), 0, count});
    }
    PropsetReadGrant grant;
    ASSERT_TRUE(grant_propset_fields(authority, 11, fields, grant, error)) << error;
    const auto ref = source();
    auto* header = reinterpret_cast<PropsetHeader*>(ref.data.propset_ptr);
    header->dirty_bits = 0;
    header->flags &= ~PropsetHeader::HDR_AGGREGATE_DIRTY;
    const size_t bytes = sizeof(PropsetHeader) + rt.get_struct_def(schema)->size;
    const std::vector<uint8_t> before(ref.data.propset_ptr, ref.data.propset_ptr + bytes);
    const auto allocations = rt.heap_.alloc_count();
    PropsetBaseline captured;
    ASSERT_TRUE(capture_propset_baselines(rt, authority, grant, std::span{&request, 1}, 11, std::span{&captured, 1}, error)) << error;
    EXPECT_EQ(std::memcmp(before.data(), ref.data.propset_ptr, bytes), 0);
    EXPECT_EQ(rt.heap_.alloc_count(), allocations);
    ASSERT_EQ(captured.fields.size(), fields.size());
    for (size_t i = 0; i < fields.size(); ++i) {
        EXPECT_EQ(captured.fields[i].target, request.fields[i].target);
    }
    ASSERT_TRUE(capture_granted_propsets(rt, authority, grant, request, 11, snapshot, error)) << error;
    EXPECT_EQ(captured.integers, snapshot.integers);
    EXPECT_EQ(captured.reals, snapshot.reals);
    EXPECT_EQ(captured.booleans, snapshot.booleans);
    EXPECT_EQ(captured.resources, populated_resources.resources);
    EXPECT_EQ(captured.resources, snapshot.resources);
    const auto old_capture = captured;
    auto changed_resources = populated_resources;
    changed_resources.resources = {"wind", "bell", "bell"};
    ASSERT_TRUE(rt.prepare_propset_arrays(bindings, populated_resources, changed_resources, prepared, error)) << error;
    ASSERT_TRUE(rt.publish_propset_arrays(std::move(prepared)));
    // A caller advances the authoritative sequence before issuing a new grant.
    EXPECT_FALSE(capture_propset_baselines(rt, authority, grant, {&request, 1}, 12, {&captured, 1}, error));
    EXPECT_EQ(captured, old_capture);
    request.source_sequence = 12;
    EXPECT_FALSE(capture_propset_baselines(rt, authority, grant, {&request, 1}, 12, {&captured, 1}, error));
    EXPECT_EQ(captured, old_capture);
    ASSERT_TRUE(grant_propset_fields(authority, 12, fields, grant, error)) << error;
    ASSERT_TRUE(capture_propset_baselines(rt, authority, grant, {&request, 1}, 12, {&captured, 1}, error)) << error;
    EXPECT_EQ(captured.resources, changed_resources.resources);
    EXPECT_EQ(captured.integers, old_capture.integers);
    EXPECT_EQ(captured.reals, old_capture.reals);
    EXPECT_EQ(captured.booleans, old_capture.booleans);
    kernel::services().shutdown();
    std::string encoded;
    ASSERT_TRUE(encode_propset_baselines(std::span{&captured, 1}, std::span{&encoded, 1}, error)) << error;
    RecordProperty("baseline_bytes", static_cast<int>(encoded.size()));
    RecordProperty("baseline_fields", static_cast<int>(captured.fields.size()));
    const std::string_view wire = encoded;
    PropsetBaseline received;
    ASSERT_TRUE(decode_propset_baselines(std::span{&wire, 1}, std::span{&received, 1}, error)) << error;
    ASSERT_TRUE(validate_propset_baselines(manifest, std::span{&request, 1}, std::span{&received, 1}, error)) << error;
    EXPECT_EQ(received, captured);
    for (size_t i = 0; i < captured.reals.size(); ++i) {
        EXPECT_EQ(std::bit_cast<uint32_t>(received.reals[i]), std::bit_cast<uint32_t>(captured.reals[i]));
    }
}

TEST_F(PropsetSnapshots, BaselineBatchesPreserveGrantsAndAtomicPublication)
{
    auto& rt = kernel::runtime();
    write("charge", Value::make_int(19));
    array("history", {Value::make_int(3), Value::make_int(8)});
    const std::array exports{PropsetExportField{"snapshot_test.propsets.Resonance", "charge"},
        PropsetExportField{"snapshot_test.propsets.Resonance", "history"}};
    PropsetBindings authority;
    ASSERT_TRUE(declare_propset_fields(rt, 3, 4, exports, authority, error)) << error;
    const std::array<PropsetGrantedField, 2> fields{{{owner, 1, 1}, {owner, 1, 2}}};
    PropsetReadGrant full, limited;
    ASSERT_TRUE(grant_propset_fields(authority, 5, fields, full, error)) << error;
    ASSERT_TRUE(grant_propset_fields(authority, 5, std::span{fields.data(), 1}, limited, error)) << error;
    const std::array<PropsetCaptureRequest, 2> requests{{{3, 4, 5, {{fields[0], 0, 1}}}, {3, 4, 5, {{fields[1], 0, 128}}}}};
    std::array<PropsetBaseline, 2> output;
    ASSERT_TRUE(capture_propset_baselines(rt, authority, full, requests, 5, output, error)) << error;
    EXPECT_EQ(output[0].integers, (std::vector<int32_t>{19}));
    EXPECT_EQ(output[1].integers, (std::vector<int32_t>{3, 8}));
    const auto before = output;
    EXPECT_FALSE(capture_propset_baselines(rt, authority, limited, requests, 5, output, error));
    EXPECT_NE(error.find("access denied"), std::string::npos) << error;
    EXPECT_EQ(output, before);
    EXPECT_FALSE(capture_propset_baselines(rt, authority, full, requests, 6, output, error));
    EXPECT_EQ(output, before);
    EXPECT_FALSE(capture_propset_baselines(rt, authority, full, requests, 5, std::span{output.data(), 1}, error));
    EXPECT_EQ(output, before);
    kernel::objects().destroy(owner);
    EXPECT_FALSE(capture_propset_baselines(rt, authority, full, requests, 5, output, error));
    EXPECT_EQ(output, before);
}

constexpr size_t nwn_scalar_assignments = 336;

#ifdef ROLLNW_CHECKPOINT_ALLOCATIONS
TEST(PropsetSnapshotNwnProfile, MetadataAllocationInventory)
{
    nw::test::CheckpointAllocationScope control;
    void* memory = ::operator new(32);
    static_cast<volatile unsigned char*>(memory)[0] = 7;
    const auto observed = control.stop();
    ::operator delete(memory);
    ASSERT_GE(observed, 1u);

    auto& runtime = kernel::runtime();
    std::string error;
    nlohmann::json measurements;
    for (int sample = 0; sample < 10; ++sample) {
        std::vector<PropsetAssignmentDefinition> scalar;
        nw::test::CheckpointAllocationScope scalar_scope;
        const bool scalar_ok = runtime.profile_propset_assignments(scalar, error);
        const auto scalar_count = scalar_scope.stop();
        ASSERT_TRUE(scalar_ok) << error;
        ASSERT_EQ(scalar.size(), nwn_scalar_assignments);
        measurements["scalar_declarations"].push_back(scalar_count);

        std::vector<TextAssignmentDefinition> texts;
        nw::test::CheckpointAllocationScope text_scope;
        const bool text_ok = runtime.profile_text_assignments(texts, error);
        const auto text_count = text_scope.stop();
        ASSERT_TRUE(text_ok) << error;
        ASSERT_EQ(texts.size(), 108u); // Nine TextRefs, 67 propset strings/ResRefs, 6 base intrinsics, 26 Area/Module native strings/ResRefs.
        measurements["text_declarations"].push_back(text_count);
    }

    std::vector<ProfileRecordSelection> selections;
    scope_exit cleanup([&] {
        for (const auto& selected : selections) {
            kernel::objects().destroy(selected.object);
        }
    });
    const auto fixture = std::filesystem::path{ROLLNW_TEST_SOURCE_DIR}
        / "tests/test_data/user/development/cloth028.uti";
    for (size_t i = 0; i < 16; ++i) {
        auto* item = kernel::objects().load_file<Item>(fixture);
        ASSERT_NE(item, nullptr);
        selections.push_back({item->handle(), "object_titles", PropsetClient::game, {0}});
    }
    for (const size_t count : {size_t{1}, size_t{16}}) {
        for (const bool refresh : {false, true}) {
            const auto key = std::to_string(count) + (refresh ? "_refresh_capture" : "_cached_capture");
            // First call warms provider compilation and metadata before sampling.
            for (int sample = -1; sample < 10; ++sample) {
                nw::test::CheckpointAllocationScope allocations;
                bool ok = true;
                if (refresh) {
                    std::vector<ProfileRecordView> declarations;
                    ok = runtime.profile_record_views(declarations, error);
                }
                Runtime::ScopedRoots roots{runtime, count};
                std::vector<ProfileRecordView> exports;
                std::vector<Value> sources;
                ok = ok && runtime.profile_record_sources(std::span{selections.data(), count}, exports, sources, roots, error);
                const auto calls = allocations.stop();
                ASSERT_TRUE(ok) << error;
                ASSERT_EQ(exports.size(), count);
                ASSERT_EQ(sources.size(), count);
                if (sample >= 0) { measurements[key].push_back(calls); }
            }
        }
    }
    RecordProperty("metadata_allocation_calls", measurements.dump());
}
#endif

TEST(PropsetSnapshotNwnProfile, CompiledSchemaInventory)
{
    auto& runtime = kernel::runtime();
    nlohmann::json compiled_schemas = nlohmann::json::array();
    size_t fields = 0, editable = 0, transient_fields = 0;
    constexpr std::string_view prefix = "nwn1.propsets.";
    for (const auto& type : runtime.type_table_.types_) {
        const auto name = type.name.view();
        if (!name.starts_with(prefix) || name.substr(prefix.size()).find('.') != name.npos
            || type.type_kind != TK_struct || !type.type_params[0].is<StructID>()) { continue; }
        const auto* definition = runtime.type_table_.get(type.type_params[0].as<StructID>());
        if (!definition || !definition->is_propset) { continue; }
        size_t annotated = 0;
        for (uint32_t i = 0; i < definition->field_count; ++i) {
            annotated += definition->fields[i].is_editable ? 1 : 0;
        }
        compiled_schemas.push_back({{"schema", name}, {"fields", definition->field_count},
            {"transient", definition->is_transient}, {"editable", annotated}});
        fields += definition->field_count;
        editable += annotated;
        if (definition->is_transient) {
            transient_fields += definition->field_count;
            EXPECT_GT(annotated, 0u);
        }
    }
    std::vector<PropsetAssignmentDefinition> scalars;
    std::vector<TextAssignmentDefinition> texts;
    std::vector<ProfileRecordView> records;
    std::string error;
    ASSERT_TRUE(runtime.profile_propset_assignments(scalars, error)) << error;
    ASSERT_TRUE(runtime.profile_text_assignments(texts, error)) << error;
    ASSERT_TRUE(runtime.profile_record_views(records, error)) << error;
    const auto text_fields = std::ranges::count_if(texts, [](const auto& field) {
        return is_propset_text_storage(field.storage);
    });
    // Record collections and native component/Area/Module fields have explicit profile assignments, not propset edit metadata.
    const auto explicit_assignments = std::ranges::count_if(scalars, [](const auto& field) {
        return (field.schema == "nwn1.propsets.CreatureSpellbook" && field.field == "entries")
            || (field.schema == "nwn1.propsets.EncounterState" && field.field == "creatures")
            || field.schema == smalls::item_visuals_schema_name
            || field.schema == smalls::item_properties_schema_name
            || field.schema == smalls::area_fields_schema_name
            || field.schema == smalls::module_fields_schema_name;
    });
    EXPECT_EQ(explicit_assignments, 46);
    EXPECT_EQ(editable, scalars.size() - explicit_assignments + text_fields);
    EXPECT_EQ(editable, 366u);
    size_t all_fields = 0;
    for (const auto* definition : runtime.type_table_.structs_) {
        if (definition) { all_fields += definition->field_count; }
    }
    const nlohmann::json inventory{
        {"schemas", compiled_schemas}, {"schema_count", compiled_schemas.size()}, {"fields", fields},
        {"transient_fields", transient_fields}, {"editable_fields", editable},
        {"scalar_assignments", scalars.size()}, {"text_assignments", texts.size()},
        {"text_read_sources", runtime.profile_text_sources().size()}, {"record_exports", records.size()},
        {"field_def_size", sizeof(FieldDef)}, {"field_def_alignment", alignof(FieldDef)},
        {"all_reflected_field_rows", all_fields}, {"all_reflected_field_bytes", all_fields * sizeof(FieldDef)}};
    RecordProperty("compiled_schema_inventory", inventory.dump());
}

TEST(PropsetSnapshotNwnProfile, DeclaresSharedHealthAndAuthoredToolsetFieldsOnce)
{
    auto& rt = kernel::runtime();
    std::string error;
    const auto text_sources = rt.profile_text_sources();
    ASSERT_EQ(text_sources.size(), 13u); // Four intrinsics and nine TextRefs, including description_id.
    EXPECT_EQ(std::ranges::count(text_sources, ObjectTextStorage::propset_text_ref,
                  &ProfileTextSource::storage),
        9);
    const auto identified_description = std::ranges::find(text_sources, "description_id", &ProfileTextSource::field);
    ASSERT_NE(identified_description, text_sources.end());
    EXPECT_EQ(identified_description->schema, "nwn1.propsets.ItemDescriptor");
    std::vector<TextAssignmentDefinition> text_assignments;
    ASSERT_TRUE(rt.profile_text_assignments(text_assignments, error)) << error;
    EXPECT_NE(std::ranges::find(text_assignments, "description_id", &TextAssignmentDefinition::field), text_assignments.end());
    std::vector<PropsetViewDefinition> declarations;
    ASSERT_TRUE(rt.profile_replication_views(declarations, error)) << error;
    std::vector<PropsetAssignmentDefinition> assignments{{"old.State", "old_field"}};
    ASSERT_TRUE(rt.profile_propset_assignments(assignments, error)) << error;
    ASSERT_EQ(assignments.size(), nwn_scalar_assignments);
    const std::array constrained{
        PropsetAssignmentDefinition{"nwn1.propsets.CreatureStats", "save_fort", -32768, 32767},
        PropsetAssignmentDefinition{"nwn1.propsets.CreatureStats", "abilities", 0, 255},
        PropsetAssignmentDefinition{"nwn1.propsets.DoorState", "lock_dc", 0, 250},
        PropsetAssignmentDefinition{"nwn1.propsets.ItemStats", "stack_size", 1, 65535},
        PropsetAssignmentDefinition{"nwn1.propsets.ItemStats", "charges", 0, 255},
        PropsetAssignmentDefinition{"nwn1.propsets.ItemStats", "droppable", 0, 1},
        PropsetAssignmentDefinition{"nwn1.propsets.CreatureAppearance", "appearance"},
        PropsetAssignmentDefinition{"nwn1.propsets.CreatureAppearance", "hidden_equipment_slots"},
        PropsetAssignmentDefinition{"core.item.ItemProperties", "entries"},
        PropsetAssignmentDefinition{"core.item.ItemVisuals", "model_colors", 0, 255},
        PropsetAssignmentDefinition{"core.item.ItemVisuals", "model_parts", 0, 65535},
        PropsetAssignmentDefinition{"core.item.ItemVisuals", "part_colors", 0, 255}};
    for (const auto& expected : constrained) {
        EXPECT_NE(std::ranges::find(assignments, expected), assignments.end()) << expected.schema << "." << expected.field;
    }
    ASSERT_EQ(declarations.size(), 6);
    EXPECT_EQ(declarations[5].name, "creature_sheet");
    EXPECT_EQ(declarations[5].presentation_clients, 2);
    EXPECT_TRUE(declarations[5].fields.empty());
    EXPECT_EQ(declarations[4].name, "object_details");
    EXPECT_EQ(declarations[4].presentation_clients, 2);
    EXPECT_TRUE(declarations[4].fields.empty());
    EXPECT_EQ(declarations[0].name, "creature_health");
    ASSERT_EQ(declarations[0].fields.size(), 4);
    auto* creature = kernel::objects().load<Creature>("drorry");
    ASSERT_NE(creature, nullptr);
    const auto owner = creature->handle();
    scope_exit cleanup([&] { kernel::objects().destroy(owner); });
    PropsetViewBindings views;
    ASSERT_TRUE(declare_propset_views(rt, 42, 6, declarations, views, error, {}, assignments)) << error;
    const auto& manifest = views.fields().manifest();
    ASSERT_EQ(manifest.schemas.size(), 20); // Includes profile-owned record arrays and native core.{item,area,module} schemas.
    for (uint32_t schema = 0; schema < manifest.schemas.size(); ++schema) {
        for (uint32_t field = 0; field < manifest.schemas[schema].fields.size(); ++field) {
            EXPECT_EQ(views.fields().assignment_allowed(schema + 1, field + 1), std::ranges::any_of(assignments, [&](const auto& row) { return row.schema == manifest.schemas[schema].name && row.field == manifest.schemas[schema].fields[field].name; }));
        }
    }
    const auto health_schema = std::ranges::find(manifest.schemas, "nwn1.propsets.CreatureHealth", &PropsetSchema::name);
    ASSERT_NE(health_schema, manifest.schemas.end());
    EXPECT_NE(std::ranges::find(health_schema->fields, "hp_max", &PropsetSchemaField::name), health_schema->fields.end());
    const auto type = rt.type_id("nwn1.propsets.CreatureHealth", false);
    const auto* def = rt.get_struct_def(type);
    ASSERT_NE(def, nullptr);
    const auto ref = rt.find_propset_ref(type, owner);
    const auto* header = reinterpret_cast<const PropsetHeader*>(ref.data.propset_ptr);
    const auto dirty = header->dirty_bits;
    const auto flags = header->flags;
    for (const auto client : {PropsetClient::game, PropsetClient::toolset}) {
        const PropsetViewSelection selection{owner, 2, client};
        PropsetCaptureRequest request;
        ASSERT_TRUE(select_propset_views(views, 12, {&selection, 1}, request, error)) << error;
        EXPECT_EQ(request.fields.size(), client == PropsetClient::game ? 2 : 4);
        std::vector<PropsetGrantedField> targets;
        for (const auto& field : request.fields) {
            targets.push_back(field.target);
        }
        PropsetReadGrant grant;
        ASSERT_TRUE(grant_propset_fields(views.fields(), 12, targets, grant, error)) << error;
        PropsetBaseline output;
        ASSERT_TRUE(capture_propset_baselines(rt, views.fields(), grant, {&request, 1}, 12, {&output, 1}, error)) << error;
        std::string encoded;
        ASSERT_TRUE(encode_propset_baselines({&output, 1}, {&encoded, 1}, error)) << error;
        RecordProperty(client == PropsetClient::game ? "game_health_baseline_bytes" : "toolset_health_baseline_bytes", static_cast<int>(encoded.size()));
        for (const auto& field : output.fields) {
            const auto& name = manifest.schemas[field.target.schema - 1].fields[field.target.field - 1].name;
            const auto& source = def->fields[def->field_index(name)];
            const auto value = rt.read_value_field_at_offset(ref, source.offset, source.type_id);
            EXPECT_EQ(output.integers[field.offset], value.data.ival) << name;
        }
    }
    EXPECT_EQ(declarations[1].name, "creature_progression");
    EXPECT_EQ(declarations[2].name, "creature_feats");
    EXPECT_EQ(declarations[2].fields[0].field, "feats");
    EXPECT_EQ(declarations[3].name, "inventory_item");
    ASSERT_EQ(declarations[3].fields.size(), 1);
    EXPECT_EQ(declarations[3].fields[0].schema, "nwn1.propsets.ItemStats");
    EXPECT_EQ(declarations[3].fields[0].field, "stack_size");
    const auto native = rt.execute_script("nwn1.creature", "get_class_slots", {smalls::detail::make_value(&rt, owner)});
    ASSERT_TRUE(native.ok()) << native.error_message;
    smalls::Runtime::ScopedRoots roots{rt, 1};
    roots.add(native.value);
    PropsetBaseline game;
    for (const auto client : {PropsetClient::game, PropsetClient::toolset}) {
        const PropsetViewSelection selected{owner, 3, client};
        PropsetCaptureRequest request;
        ASSERT_TRUE(select_propset_views(views, 12, {&selected, 1}, request, error)) << error;
        ASSERT_EQ(request.fields.size(), 2);
        std::vector<PropsetGrantedField> fields;
        for (const auto& field : request.fields) {
            fields.push_back(field.target);
        }
        PropsetReadGrant grant;
        ASSERT_TRUE(grant_propset_fields(views.fields(), 12, fields, grant, error)) << error;
        PropsetBaseline baseline;
        ASSERT_TRUE(capture_propset_baselines(rt, views.fields(), grant, {&request, 1}, 12, {&baseline, 1}, error)) << error;
        ASSERT_EQ(baseline.integers.size(), 16);
        for (const auto& field : baseline.fields) {
            ASSERT_EQ(field.count, 8);
            const auto& metadata = manifest.schemas[field.target.schema - 1].fields[field.target.field - 1];
            const auto component = metadata.name == "classes" ? 0 : 1;
            for (uint32_t i = 0; i < 8; ++i) {
                smalls::Value value;
                ASSERT_TRUE(rt.array_get(native.value.data.hptr, 2 * i + component, value));
                EXPECT_EQ(baseline.integers[field.offset + i], value.data.ival);
            }
        }
        if (client == PropsetClient::game) {
            game = baseline;
        } else {
            EXPECT_EQ(game, baseline);
        }
    }
    EXPECT_EQ(header->dirty_bits, dirty);
    EXPECT_EQ(header->flags, flags);
}

TEST_F(PropsetSnapshots, NamedMembershipSurvivesLocalBindingAndParticipatesInGrantIdentity)
{
    auto& rt = kernel::runtime();
    std::vector<PropsetViewDefinition> declarations{{"status", {{"snapshot_test.propsets.Resonance", "charge", PropsetClient::shared}}}};
    PropsetViewBindings compiled;
    ASSERT_TRUE(declare_propset_views(rt, 41, 5, declarations, compiled, error)) << error;
    PropsetBindings bound;
    ASSERT_TRUE(bind_propset_schemas(rt, compiled.fields().manifest(), bound, error)) << error;
    EXPECT_EQ(bound.manifest(), compiled.fields().manifest());
    EXPECT_EQ(bound.view_clients(1, 1), 3);
    EXPECT_EQ(bound.view_clients(0, 1), 0);
    EXPECT_EQ(bound.view_clients(1, 0), 0);
    EXPECT_EQ(bound.view_clients(2, 1), 0);
    EXPECT_EQ(bound.view_clients(1, 2), 0);
    const PropsetGrantedField field{owner, 1, 1};
    PropsetReadGrant grant;
    ASSERT_TRUE(grant_propset_fields(compiled.fields(), 7, {&field, 1}, grant, error)) << error;
    const PropsetViewSelection selected{owner, 1};
    PropsetCaptureRequest request;
    ASSERT_TRUE(select_propset_views(bound.manifest(), 7, {&selected, 1}, request, error)) << error;
    PropsetBaseline values;
    ASSERT_TRUE(capture_propset_baselines(rt, bound, grant, {&request, 1}, 7, {&values, 1}, error)) << error;
    const auto prior = values;
    declarations[0].fields[0].clients = PropsetClient::toolset;
    ASSERT_TRUE(declare_propset_views(rt, 41, 5, declarations, compiled, error)) << error;
    EXPECT_EQ(compiled.fields().view_clients(1, 1), 2);
    EXPECT_FALSE(capture_propset_baselines(rt, compiled.fields(), grant, {&request, 1}, 7, {&values, 1}, error));
    EXPECT_EQ(values, prior); // An accidentally reused generation cannot reuse grants with changed membership.
}

TEST_F(PropsetSnapshots, InvalidReplicationHookSignatureFailsProfileStartup)
{
    std::ofstream{package / "profile.smalls", std::ios::app} << "\nfn replication_views(): bool { return true; }\n";
    kernel::services().shutdown();
    EXPECT_THROW(kernel::services().start(), std::runtime_error);
}

TEST(PropsetSnapshotNwnProfile, CapturesExistingStatsAndLevelsThroughSameBoundary)
{
    auto& rt = kernel::runtime();
    const auto owner = kernel::objects().make<Creature>()->handle();
    const auto stats = rt.type_id("nwn1.propsets.CreatureStats", false);
    const auto levels = rt.type_id("nwn1.propsets.CreatureLevels", false);
    ASSERT_NE(stats, invalid_type_id);
    ASSERT_NE(levels, invalid_type_id);
    const uint32_t feats = rt.get_struct_def(stats)->field_index("feats");
    const uint32_t classes = rt.get_struct_def(levels)->field_index("classes");
    const std::array requests{PropsetFieldRequest{stats, feats}, PropsetFieldRequest{levels, classes}};
    PropsetFieldBindings bindings;
    PropsetSnapshot snapshot;
    std::string error;
    ASSERT_TRUE(rt.describe_propset_fields(requests, bindings, error)) << error;
    std::vector<Value> values;
    for (int32_t i = 0; i < 109; ++i) {
        values.push_back(Value::make_int(i));
    }
    const auto reference = rt.find_propset_ref(stats, owner);
    ASSERT_TRUE(rt.replace_propset_component_array(reference, feats, values));
    const std::array selections{PropsetFieldSelection{owner, 0, 0, 128}, PropsetFieldSelection{owner, 1, 0, 128}};
    ASSERT_TRUE(rt.capture_propset_fields(bindings, selections, snapshot, error)) << error;
    ASSERT_EQ(snapshot.fields.size(), 2);
    EXPECT_EQ(snapshot.fields[0].total, 109);
    EXPECT_EQ(snapshot.fields[1].total, 8);
    ASSERT_EQ(snapshot.integers.size(), 117);
    for (int32_t i = 0; i < 109; ++i) {
        EXPECT_EQ(snapshot.integers[i], i);
    }
    const auto local = rt.find_propset_ref(levels, owner);
    for (int32_t i = 0; i < 8; ++i) {
        int32_t expected = 0;
        ASSERT_TRUE(rt.read_propset_int_element(local, classes, i, expected));
        EXPECT_EQ(snapshot.integers[109 + i], expected);
    }
    kernel::objects().destroy(owner);
}

} // namespace

TEST_F(PropsetSnapshots, AlternateProfileAdmitsModuleScopedValuesThroughInstalledManifest)
{
    ViewAuthority authority;
    authority.world = 42;
    authority.sequence = 3;
    authority.service_generation = kernel::services().generation();
    ASSERT_TRUE(propset_admission_test::configure(authority, error)) << error;
    const auto module = kernel::objects().make<Module>()->handle();
    ASSERT_TRUE(register_view_module(authority, module, error)) << error;
    ASSERT_TRUE(propset_admission_test::populate(module));
    ViewSubscriptions peer;
    auto cleanup = scope_exit([&] { release_view_subscriptions(authority, std::span{&peer, 1}); });
    peer.grant = propset_admission_test::grant(authority, module);
    ASSERT_TRUE(validate_view_grant(authority, peer.grant, error)) << error;
    auto request = propset_admission_test::manifest(authority.world);
    ViewInterestMessage reply;
    ViewSnapshot source;
    ASSERT_TRUE(open_view_subscriptions(authority, std::span{&peer, 1}, std::span{&request, 1}, std::span{&source, 1}, std::span{&reply, 1}, 1));
    ASSERT_EQ(reply.op, ViewInterestOp::accepted);
    EXPECT_EQ(authority.module.pins, 0);
    PropsetReplica replica;
    ASSERT_TRUE(install_propset_manifests(std::span{&reply.key, 1}, std::span{&source, 1}, std::span{&replica, 1}, error)) << error;
    ASSERT_TRUE(receive_view_subscriptions(authority, std::span{&peer, 1}, std::span{&reply.key, 1}, 2));
    request = reply;
    request.op = ViewInterestOp::applied;
    ASSERT_TRUE(control_view_subscriptions(authority, std::span{&peer, 1}, std::span{&request, 1}, std::span{&reply, 1}, 3));
    ASSERT_EQ(reply.op, ViewInterestOp::applied);
    request = propset_admission_test::baseline(reply, module);
    ASSERT_TRUE(open_view_subscriptions(authority, std::span{&peer, 1}, std::span{&request, 1}, std::span{&source, 1}, std::span{&reply, 1}, 4));
    ASSERT_EQ(reply.op, ViewInterestOp::accepted);
    EXPECT_EQ(authority.module.pins, 1);
    const PropsetCaptureRequest selection{authority.world, 1, authority.sequence, request.propset_fields};
    ASSERT_TRUE(install_propset_replicas(std::span{&reply.key, 1}, std::span{&selection, 1}, std::span{&source, 1}, std::span{&replica, 1}, error)) << error;
    PropsetBaseline output;
    ASSERT_TRUE(read_propset_replicas(std::span{&replica, 1}, std::span{&selection, 1}, std::span{&output, 1}, error)) << error;
    EXPECT_EQ(output.integers, (std::vector<int32_t>{17, 0, 1, 2}));
    EXPECT_EQ(output.fields[0].target.owner, module);
}
