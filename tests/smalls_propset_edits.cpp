#include "test_kernel_restore.hpp"

#include <nw/kernel/Kernel.hpp>
#include <nw/objects/Creature.hpp>
#include <nw/objects/Item.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/smalls/PropsetPool.hpp>
#include <nw/smalls/Smalls.hpp>
#include <nw/smalls/propset_records.hpp>
#include <nw/smalls/propset_snapshot.hpp>
#include <nw/smalls/runtime.hpp>
#include <nw/util/platform.hpp>
#include <nw/util/scope_exit.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <type_traits>
#include <utility>

namespace {
using namespace nw;
using namespace nw::smalls;

// The kernel bootstrap needs these hooks; the selected data has no NWN rules.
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
fn resolve_attack(_attacker: Creature, _target: object): Attack { var result: Attack; return result; }
fn resolve_attack_cooldown_ticks(_attacker: Creature, _ticks: int): int { return 1; }
)";
constexpr auto schemas = R"(
from core.types import { ResRef, TextRef };
type Sigil(int);
[[value_type]]
type Pair { x: int; y: float; };
[[value_type]]
type MixedRecord { key: Sigil; weight: float; active: bool; resource: ResRef; gates: bool[2]; };
[[value_type]]
type ManagedRecord { label: TextRef; };
[[value_type]]
type NestedRecord { cells: array!(int); };
[[propset(Creature)]]
type Resonance {
    sigil: Sigil; charge: int; awake: bool; phase: float;
    bands: int[3]; waves: float[2]; switches: bool[2];
    history: array!(Sigil); samples: array!(float); gates: array!(bool);
    note: string; target: object; records: array!(Pair); backup: array!(Sigil);
    mixed: array!(MixedRecord); managed: array!(ManagedRecord); nested: array!(NestedRecord);
    resources: array!(ResRef);
};
[[propset]]
type Optional { value: int; };
[[propset(Creature)]]
type Other { history: array!(Sigil); };
[[propset(Creature)]]
type Sparse { cells: int[2048]; };
)";

void expect_snapshot(const PropsetSnapshot& actual, const PropsetSnapshot& expected)
{
    EXPECT_EQ(actual.fields, expected.fields);
    EXPECT_EQ(actual.integers, expected.integers);
    EXPECT_EQ(actual.booleans, expected.booleans);
    EXPECT_EQ(actual.resources, expected.resources);
    ASSERT_EQ(actual.reals.size(), expected.reals.size());
    for (size_t i = 0; i < actual.reals.size(); ++i) {
        EXPECT_EQ(std::bit_cast<uint32_t>(actual.reals[i]), std::bit_cast<uint32_t>(expected.reals[i])) << i;
    }
}

class PropsetEdits : public ::testing::Test {
protected:
    std::filesystem::path stdlib_root = nw::create_unique_tmp_path();
    std::filesystem::path package = stdlib_root / "propset_edit_test";
    ConfigOptions original;
    TypeID schema;
    ObjectHandle owner;
    std::vector<ObjectHandle> owners;
    PropsetFieldBindings bindings;
    std::vector<PropsetFieldSelection> watched;
    std::string error;

    void SetUp() override
    {
        nw::test::defer_game_services_restore();
        original = kernel::config().options();
        kernel::services().shutdown();
        std::filesystem::copy("stdlib/core", stdlib_root / "core", std::filesystem::copy_options::recursive);
        std::filesystem::create_directories(package / "data_specs");
        std::ofstream{package / "resources.json"} << "[]";
        std::ofstream{package / "package.json"} << R"({"name":"propset-edit-test","version":"1.0.0"})";
        {
            std::ofstream file{package / "propsets.smalls"};
            file << schemas << "\n[[propset(Creature)]]\ntype Wide {\n";
            for (size_t i = 0; i < 65; ++i) {
                file << "field" << i << ": int;\n";
            }
            file << "};\n";
        }
        std::ofstream{package / "combat.smalls"} << combat;
        std::ofstream{package / "profile.smalls"} << R"(
fn init(): bool { return true; }
fn object_instantiated(_obj: object) {}
fn match_qualifier(_obj: object, _type: int, _subtype: int, _match: int, _value: int): bool { return true; }
)";
        ConfigOptions options;
        options.profile = "propset_edit_test";
        options.stdlib_path = stdlib_root;
        options.include_install = options.include_user = false;
        kernel::config().initialize(std::move(options));
        kernel::config().set_init_module("");
        ASSERT_NO_THROW(kernel::services().start());
        owner = kernel::objects().make<Creature>()->handle();
        owners.push_back(owner);
        schema = kernel::runtime().type_id("propset_edit_test.propsets.Resonance", false);
        ASSERT_NE(schema, invalid_type_id);
        ASSERT_EQ(kernel::runtime().type_id("nwn1.propsets.CreatureStats", false), invalid_type_id);
    }
    void TearDown() override
    {
        kernel::services().shutdown();
        std::filesystem::remove_all(stdlib_root);
        kernel::config().initialize(original);
    }
    uint32_t field(std::string_view name) { return kernel::runtime().get_struct_def(schema)->field_index(name); }
    Value source(ObjectHandle object) { return kernel::runtime().find_propset_ref(schema, object); }
    PropsetHeader* header(ObjectHandle object)
    {
        const auto ref = source(object);
        if (ref.storage != ValueStorage::propset || !ref.data.propset_ptr) {
            throw std::runtime_error("missing propset header");
        }
        return reinterpret_cast<PropsetHeader*>(ref.data.propset_ptr);
    }
    void clean()
    {
        for (auto object : owners) {
            auto* value = header(object);
            ASSERT_NE(value, nullptr);
            value->dirty_bits = 0;
            value->flags &= ~PropsetHeader::HDR_AGGREGATE_DIRTY;
        }
    }
    void bind(std::initializer_list<std::string_view> names)
    {
        std::vector<PropsetFieldRequest> rows;
        for (auto name : names) {
            rows.push_back({schema, field(name)});
        }
        ASSERT_TRUE(kernel::runtime().describe_propset_fields(rows, bindings, error)) << error;
    }
    void write(std::string_view name, Value value, uint32_t index = 0)
    {
        auto& rt = kernel::runtime();
        const auto& member = rt.get_struct_def(schema)->fields[field(name)];
        auto type = member.type_id;
        if (rt.get_type(type)->type_kind == TK_fixed_array) { type = rt.get_type(type)->type_params[0].as<TypeID>(); }
        value.type_id = type;
        ASSERT_TRUE(rt.write_value_field_at_offset(source(owner), member.offset + index * rt.get_type(type)->size, type, value));
    }
    void array(std::string_view name, std::vector<Value> values)
    {
        auto& rt = kernel::runtime();
        const auto& member = rt.get_struct_def(schema)->fields[field(name)];
        const auto type = rt.get_type(member.type_id)->type_params[0].as<TypeID>();
        for (auto& value : values) {
            value.type_id = type;
        }
        ASSERT_TRUE(rt.replace_propset_component_array(source(owner), field(name), values));
    }
    PropsetSnapshot capture(std::span<const PropsetFieldSelection> selections)
    {
        PropsetSnapshot value;
        EXPECT_TRUE(kernel::runtime().capture_propset_fields(bindings, selections, value, error)) << error;
        return value;
    }
    void expect_rejected(const PropsetSnapshot& expected, const PropsetSnapshot& desired,
        std::string_view role = {}, std::string_view column = {})
    {
        const auto before = capture(watched);
        std::vector<std::pair<uint64_t, uint8_t>> dirt;
        for (auto object : owners) {
            const auto* value = header(object);
            ASSERT_NE(value, nullptr);
            dirt.emplace_back(value->dirty_bits, value->flags);
        }
        error.clear();
        EXPECT_FALSE(kernel::runtime().apply_propset_fields(bindings, expected, desired, error));
        EXPECT_FALSE(error.empty());
        if (!role.empty()) { EXPECT_NE(error.find(role), std::string::npos) << error; }
        if (!column.empty()) { EXPECT_NE(error.find(column), std::string::npos) << error; }
        expect_snapshot(capture(watched), before);
        for (size_t i = 0; i < owners.size(); ++i) {
            const auto* value = header(owners[i]);
            ASSERT_NE(value, nullptr);
            EXPECT_EQ(value->dirty_bits, dirt[i].first);
            EXPECT_EQ(value->flags, dirt[i].second);
        }
    }
};

TEST_F(PropsetEdits, WholeArraysGrowShrinkAndEmptyWithoutReplacingAliases)
{
    auto& rt = kernel::runtime();
    bind({"history", "samples", "gates", "resources"});
    array("history", {Value::make_int(4)});
    array("gates", {Value::make_bool(true), Value::make_bool(false)});
    watched = {{owner, 0, 0, 8}, {owner, 1, 0, 8}, {owner, 2, 0, 8}, {owner, 3, 0, 8}};
    const auto before = capture(watched);
    auto after = before;
    after.integers = {8, 9, 10};
    after.reals = {-0.0f, 2.0f};
    after.booleans.clear();
    after.resources = {"tone", "tone", ""}; // Generic storage preserves duplicates and empty references.
    after.fields[0].total = after.fields[0].count = 3;
    after.fields[1].total = after.fields[1].count = 2;
    after.fields[2].total = after.fields[2].count = 0;
    after.fields[3].total = after.fields[3].count = 3;
    const auto& definition = rt.get_struct_def(schema)->fields[field("history")];
    const auto reference = rt.read_value_field_at_offset(source(owner), definition.offset, definition.type_id);
    auto* alias = rt.resolve_array(reference);
    ASSERT_NE(alias, nullptr);
    std::array<ObjectValueStorage, 1> initial{}, final{};
    ASSERT_TRUE(rt.propsets_->measure_object_storage({&owner, 1}, initial));
    clean();
    PreparedPropsetArrays prepared;
    ASSERT_TRUE(rt.prepare_propset_arrays(bindings, before, after, prepared, error)) << error;
    EXPECT_TRUE(prepared.ready());
    EXPECT_EQ(alias->size(), 1u);
    EXPECT_EQ(header(owner)->dirty_bits, 0u);
    EXPECT_TRUE(rt.publish_propset_arrays(std::move(prepared)));
    EXPECT_FALSE(prepared.ready());
    EXPECT_FALSE(rt.publish_propset_arrays(std::move(prepared)));
    EXPECT_EQ(rt.resolve_array(reference), alias);
    EXPECT_EQ(alias->size(), 3u);
    expect_snapshot(capture(watched), after);
    EXPECT_NE(header(owner)->dirty_bits, 0u);
    ASSERT_TRUE(rt.propsets_->measure_object_storage({&owner, 1}, final));
    EXPECT_EQ(initial[0].arrays, final[0].arrays);
    ASSERT_TRUE(rt.prepare_propset_arrays(bindings, after, before, prepared, error)) << error;
    PreparedPropsetArrays moved{std::move(prepared)};
    EXPECT_FALSE(prepared.ready());
    EXPECT_FALSE(rt.publish_propset_arrays(std::move(prepared)));
    ASSERT_TRUE(rt.publish_propset_arrays(std::move(moved)));
    expect_snapshot(capture(watched), before);
    EXPECT_EQ(rt.resolve_array(reference), alias);
    EXPECT_EQ(alias->size(), 1u);
}

TEST_F(PropsetEdits, ResourceArraysRejectMalformedValuesAndKeepOwnedSnapshots)
{
    auto& rt = kernel::runtime();
    bind({"resources"});
    watched = {{owner, 0, 0, 8}};
    const auto empty = capture(watched);
    auto desired = empty;
    desired.fields[0].total = desired.fields[0].count = 2;
    desired.resources = {"bell", "wind"};
    PreparedPropsetArrays prepared;
    ASSERT_TRUE(rt.prepare_propset_arrays(bindings, empty, desired, prepared, error)) << error;
    for (const std::string& bad : {std::string(Resref::maximum_size + 1, 'a'), std::string{"a\0b", 3}, std::string{"\xff", 1}, std::string{"BELL"}}) {
        auto invalid = desired;
        invalid.resources[1] = bad;
        EXPECT_FALSE(rt.prepare_propset_arrays(bindings, empty, invalid, prepared, error));
        EXPECT_TRUE(prepared.ready());
        expect_snapshot(capture(watched), empty);
    }
    EXPECT_FALSE(rt.apply_propset_fields(bindings, empty, desired, error));
    ASSERT_TRUE(rt.publish_propset_arrays(std::move(prepared)));
    auto retained = capture(watched);
    expect_snapshot(retained, desired);
    EXPECT_FALSE(rt.prepare_propset_arrays(bindings, empty, desired, prepared, error));
    auto reordered = retained;
    std::reverse(reordered.resources.begin(), reordered.resources.end());
    ASSERT_TRUE(rt.prepare_propset_arrays(bindings, retained, reordered, prepared, error)) << error;
    ASSERT_TRUE(rt.publish_propset_arrays(std::move(prepared)));
    expect_snapshot(capture(watched), reordered);
    kernel::services().shutdown();
    EXPECT_EQ(retained.resources, (std::vector<std::string>{"bell", "wind"}));
}

TEST_F(PropsetEdits, WholeArraysRejectLateMismatchesAndPreservePreparedOutput)
{
    auto& rt = kernel::runtime();
    bind({"history", "gates"});
    array("history", {Value::make_int(4)});
    array("gates", {Value::make_bool(true)});
    watched = {{owner, 0, 0, 8}, {owner, 1, 0, 8}};
    const auto before = capture(watched);
    auto after = before;
    after.integers = {7, 8};
    after.fields[0].total = after.fields[0].count = 2;
    after.booleans = {0};
    clean();
    PreparedPropsetArrays prepared;
    ASSERT_TRUE(rt.prepare_propset_arrays(bindings, before, after, prepared, error)) << error;
    auto invalid = before;
    invalid.booleans = {0};
    FieldEditFailure failure;
    EXPECT_FALSE(rt.prepare_propset_arrays(bindings, invalid, after, prepared, error, &failure));
    EXPECT_EQ(failure, FieldEditFailure::value_changed);
    EXPECT_TRUE(prepared.ready());
    expect_snapshot(capture(watched), before);
    EXPECT_EQ(header(owner)->dirty_bits, 0u);
    invalid = after;
    invalid.booleans = {2};
    EXPECT_FALSE(rt.prepare_propset_arrays(bindings, before, invalid, prepared, error));
    invalid = after;
    invalid.fields[0].first = 1;
    EXPECT_FALSE(rt.prepare_propset_arrays(bindings, before, invalid, prepared, error));
    EXPECT_EQ(header(owner)->dirty_bits, 0u);
    ASSERT_TRUE(rt.publish_propset_arrays(std::move(prepared)));
    expect_snapshot(capture(watched), after);
}

TEST_F(PropsetEdits, WholeArraysRejectOversizedNonfiniteAndDuplicateRows)
{
    auto& rt = kernel::runtime();
    bind({"samples"});
    watched = {{owner, 0, 0, 8}};
    const auto before = capture(watched);
    auto after = before;
    after.fields[0].total = after.fields[0].count = 1;
    after.reals = {std::numeric_limits<float>::infinity()};
    PreparedPropsetArrays prepared;
    EXPECT_FALSE(rt.prepare_propset_arrays(bindings, before, after, prepared, error));
    after.fields[0].total = after.fields[0].count = propset_edit_elements_limit + 1;
    after.reals.assign(propset_edit_elements_limit + 1, 1.0f);
    EXPECT_FALSE(rt.prepare_propset_arrays(bindings, before, after, prepared, error));
    EXPECT_NE(error.find("16384"), error.npos);
    auto duplicate = before;
    duplicate.fields.push_back(duplicate.fields.front());
    EXPECT_FALSE(rt.prepare_propset_arrays(bindings, duplicate, duplicate, prepared, error));
    EXPECT_FALSE(prepared.ready());
    clean();
    ASSERT_TRUE(rt.prepare_propset_arrays(bindings, before, before, prepared, error)) << error;
    ASSERT_TRUE(rt.publish_propset_arrays(std::move(prepared)));
    EXPECT_EQ(header(owner)->dirty_bits, 0u);
    expect_snapshot(capture(watched), before);
    ASSERT_TRUE(rt.prepare_propset_arrays(bindings, {}, {}, prepared, error)) << error;
    EXPECT_TRUE(rt.publish_propset_arrays(std::move(prepared)));
}

TEST_F(PropsetEdits, WholeArrayTokenRejectsReplacementRuntimeWithoutTouchingFreedStorage)
{
    bind({"history"});
    watched = {{owner, 0, 0, 8}};
    const auto before = capture(watched);
    auto after = before;
    after.fields[0].total = after.fields[0].count = 1;
    after.integers = {7};
    PreparedPropsetArrays prepared;
    ASSERT_TRUE(kernel::runtime().prepare_propset_arrays(bindings, before, after, prepared, error)) << error;
    // Deliberate lifetime misuse: publication must reject before native access.
    kernel::services().shutdown();
    ASSERT_NO_THROW(kernel::services().start());
    EXPECT_FALSE(kernel::runtime().publish_propset_arrays(std::move(prepared)));
    EXPECT_TRUE(prepared.ready());
    prepared = PreparedPropsetArrays{};
    EXPECT_FALSE(prepared.ready());
}

TEST_F(PropsetEdits, ComponentStorageMeasuresRetainedCapacityPerOwnerWithoutMutation)
{
    auto& runtime = kernel::runtime();
    const auto second = kernel::objects().make<Creature>()->handle();
    owners.push_back(second);
    const std::array selected{owner, second, owner};
    std::array<ObjectValueStorage, 3> initial, grown, shrunk;
    ASSERT_TRUE(runtime.propsets_->measure_object_storage(selected, initial));
    EXPECT_EQ(initial[0], initial[2]);
    array("history", std::vector<Value>(256, Value::make_int(7)));
    ASSERT_TRUE(runtime.propsets_->measure_object_storage(selected, grown));
    EXPECT_GT(grown[0].bytes, initial[0].bytes);
    EXPECT_GE(grown[0].bytes, 256 * sizeof(int32_t));
    EXPECT_EQ(grown[1], initial[1]);
    EXPECT_EQ(grown[0], grown[2]);
    array("history", {});
    ASSERT_TRUE(runtime.propsets_->measure_object_storage(selected, shrunk));
    // Clearing elements retains the allocated capacity until object destruction.
    EXPECT_GE(shrunk[0].bytes, grown[0].bytes);
    EXPECT_GE(shrunk[0].arrays, grown[0].arrays);
    EXPECT_EQ(shrunk[1], initial[1]);
    const auto retained = shrunk;
    EXPECT_FALSE(runtime.propsets_->measure_object_storage(selected, std::span{shrunk}.first(1)));
    EXPECT_EQ(shrunk, retained);
    const auto global_before = runtime.propsets_->component_retained_bytes();
    ASSERT_TRUE(runtime.propsets_->measure_object_storage(selected, shrunk));
    EXPECT_EQ(runtime.propsets_->component_retained_bytes(), global_before);
    kernel::objects().destroy(owner);
    ASSERT_TRUE(runtime.propsets_->measure_object_storage(selected, shrunk));
    EXPECT_EQ(shrunk[0], ObjectValueStorage{});
    EXPECT_EQ(shrunk[1], initial[1]);
    EXPECT_EQ(shrunk[2], ObjectValueStorage{});
}

TEST_F(PropsetEdits, StorageChargesWholeStringBackingAndRejectsInvalidReferences)
{
    auto& rt = kernel::runtime();
    const std::array selected{owner, owner};
    std::array<ObjectValueStorage, 2> before{}, after{};
    ASSERT_TRUE(rt.propsets_->measure_object_storage(rt, selected, before));
    const auto string = rt.alloc_string(String(8192, 's'));
    Runtime::ScopedRoots roots{rt, 2};
    roots.add(Value::make_string(string));
    const auto* repr = static_cast<const StringRepr*>(rt.heap_.get_ptr(string));
    const auto view = rt.alloc_string_view(repr->backing, 4096, 1);
    roots.add(Value::make_string(view));
    const std::array strings{string, view, HeapPtr{}};
    std::array<size_t, 3> bytes{};
    ASSERT_TRUE(rt.measure_strings(strings, bytes));
    EXPECT_GE(bytes[0], 8192u);
    EXPECT_EQ(bytes[0], bytes[1]);
    EXPECT_EQ(bytes[2], 0u);
    write("note", Value::make_string(view));
    ASSERT_TRUE(rt.propsets_->measure_object_storage(rt, selected, after));
    EXPECT_EQ(after[0], after[1]);
    EXPECT_GE(after[0].bytes, bytes[1]);
    EXPECT_GT(after[0].bytes, before[0].bytes);
    const auto retained = after;
    auto* view_repr = static_cast<StringRepr*>(rt.heap_.get_ptr(view));
    const auto backing = view_repr->backing;
    view_repr->backing = view; // A live allocation of the wrong kind.
    EXPECT_FALSE(rt.propsets_->measure_object_storage(rt, selected, after));
    EXPECT_EQ(after, retained);
    view_repr->backing = backing;
    view_repr->length = UINT32_MAX;
    EXPECT_FALSE(rt.propsets_->measure_object_storage(rt, selected, after));
    EXPECT_EQ(after, retained);
    view_repr->length = 1;
    EXPECT_FALSE(rt.measure_strings(strings, std::span{bytes}.first(1)));
    ASSERT_TRUE(rt.propsets_->measure_object_storage(rt, selected, after));
    EXPECT_EQ(after, retained);
}

TEST_F(PropsetEdits, ComponentStorageIncludesNestedNodesAfterParentClear)
{
    auto& runtime = kernel::runtime();
    ObjectValueComponent component;
    const auto nested_type = runtime.get_struct_def(schema)->fields[field("history")].type_id;
    const auto pointer = component.create_array(runtime, {owner, schema, field("history")}, nested_type);
    ASSERT_NE(pointer.value, 0u);
    auto* parent = component.get_array(pointer);
    ASSERT_NE(parent, nullptr);
    parent->resize(3);
    ASSERT_EQ(parent->size(), 3u);
    ObjectValueStorage before, after;
    ASSERT_TRUE(component.measure_objects({&owner, 1}, {&before, 1}));
    EXPECT_EQ(before.arrays, 4u);
    parent->clear();
    ASSERT_TRUE(component.measure_objects({&owner, 1}, {&after, 1}));
    EXPECT_EQ(after, before);
    component.release(owner);
    ASSERT_TRUE(component.measure_objects({&owner, 1}, {&after, 1}));
    EXPECT_EQ(after, ObjectValueStorage{});
    EXPECT_EQ(component.node_count(), 0u);
}

TEST_F(PropsetEdits, PreparationOwnsInputsAndPublicationMatchesTheApplyWrapper)
{
    static_assert(!std::is_copy_constructible_v<PreparedPropsetFields>);
    static_assert(std::is_nothrow_move_constructible_v<PreparedPropsetFields>);
    static_assert(std::is_nothrow_move_assignable_v<PreparedPropsetFields>);
    RecordProperty("prepared_native_bytes", static_cast<int>(sizeof(PreparedPropsetFields)));
    bind({"charge", "phase", "awake", "bands"});
    watched = {{owner, 0}, {owner, 1}, {owner, 2}, {owner, 3, 0, 3}};
    const auto expected = capture(watched);
    auto desired = expected;
    desired.integers = {17, 0, 23, 0};
    desired.reals = {-0.0f};
    desired.booleans = {1};
    clean();
    header(owner)->dirty_bits = uint64_t{1} << field("note");
    header(owner)->flags |= PropsetHeader::HDR_IS_STATIC;
    const auto initial_dirty = header(owner)->dirty_bits;
    const auto initial_flags = header(owner)->flags;
    PreparedPropsetFields prepared;
    {
        auto before = expected;
        auto after = desired;
        error = "old error";
        ASSERT_TRUE(kernel::runtime().prepare_propset_fields(bindings, before, after, prepared, error)) << error;
        EXPECT_TRUE(error.empty());
        EXPECT_TRUE(prepared.ready());
        expect_snapshot(capture(watched), expected);
        EXPECT_EQ(header(owner)->dirty_bits, initial_dirty);
        EXPECT_EQ(header(owner)->flags, initial_flags);
        before = {};
        after.integers.assign(100, -99);
        after.reals = {42.0f};
        after.booleans = {0};
    }
    ASSERT_TRUE(kernel::runtime().publish_propset_fields(std::move(prepared)));
    EXPECT_FALSE(prepared.ready());
    expect_snapshot(capture(watched), desired);
    const auto published_dirty = header(owner)->dirty_bits;
    const auto published_flags = header(owner)->flags;
    EXPECT_EQ(published_dirty, initial_dirty | (uint64_t{1} << field("charge")) | (uint64_t{1} << field("phase")) | (uint64_t{1} << field("awake")) | (uint64_t{1} << field("bands")));
    EXPECT_EQ(published_flags, (initial_flags | PropsetHeader::HDR_AGGREGATE_DIRTY) & ~PropsetHeader::HDR_IS_STATIC);
    ASSERT_TRUE(kernel::runtime().apply_propset_fields(bindings, desired, expected, error)) << error;
    header(owner)->dirty_bits = initial_dirty;
    header(owner)->flags = initial_flags;
    ASSERT_TRUE(kernel::runtime().apply_propset_fields(bindings, expected, desired, error)) << error;
    expect_snapshot(capture(watched), desired);
    EXPECT_EQ(header(owner)->dirty_bits, published_dirty);
    EXPECT_EQ(header(owner)->flags, published_flags);
}

TEST_F(PropsetEdits, IndexedPreparationOwnsIndicesAndLeavesUnselectedNonfiniteGapsUntouched)
{
    bind({"charge", "phase", "awake", "bands", "waves", "switches"});
    write("bands", Value::make_int(81), 1);
    write("waves", Value::make_float(std::numeric_limits<float>::quiet_NaN()), 1);
    write("switches", Value::make_bool(true), 0);
    PropsetSnapshot before;
    before.fields = {
        {owner, 0, PropsetPrimitive::integer, true, 1, 0, 0, 1},
        {owner, 1, PropsetPrimitive::real, true, 1, 0, 0, 1},
        {owner, 2, PropsetPrimitive::boolean, true, 1, 0, 0, 1},
        {owner, 3, PropsetPrimitive::integer, true, 3, 0, 1, 2},
        {owner, 4, PropsetPrimitive::real, true, 2, 0, 1, 1},
        {owner, 5, PropsetPrimitive::boolean, true, 2, 0, 1, 1}};
    before.integers = {0, 0, 0};
    before.reals = {0.0f, 0.0f};
    before.booleans = {0, 0};
    auto after = before;
    after.integers = {9, 17, 23};
    after.reals = {-0.0f, 3.5f};
    after.booleans = {1, 1};
    const std::vector<uint32_t> indices{0, 0, 0, 0, 2, 0, 1};
    clean();
    PreparedPropsetFields prepared;
    {
        auto copied_indices = indices;
        auto copied_after = after;
        ASSERT_TRUE(kernel::runtime().prepare_propset_fields(bindings, before, copied_after, copied_indices, prepared, error)) << error;
        EXPECT_EQ(header(owner)->dirty_bits, 0u);
        copied_indices.assign(1000, UINT32_MAX);
        copied_after.integers.assign(1000, -99);
        copied_after.reals.clear();
        copied_after.booleans.clear();
    }
    PreparedPropsetFields moved{std::move(prepared)};
    EXPECT_FALSE(prepared.ready());
    auto& same = moved;
    moved = std::move(same);
    ASSERT_TRUE(kernel::runtime().publish_propset_fields(std::move(moved)));
    EXPECT_FALSE(moved.ready());
    EXPECT_FALSE(kernel::runtime().publish_propset_fields(std::move(moved)));
    const std::array selections{PropsetFieldSelection{owner, 0}, PropsetFieldSelection{owner, 1},
        PropsetFieldSelection{owner, 2}, PropsetFieldSelection{owner, 3, 0, 3},
        PropsetFieldSelection{owner, 4, 0, 1}, PropsetFieldSelection{owner, 5, 0, 2}};
    const auto actual = capture(selections);
    EXPECT_EQ(actual.integers, (std::vector<int32_t>{9, 17, 81, 23}));
    EXPECT_EQ(actual.booleans, (std::vector<uint8_t>{1, 1, 1}));
    ASSERT_EQ(actual.reals.size(), 2u);
    EXPECT_EQ(std::bit_cast<uint32_t>(actual.reals[0]), std::bit_cast<uint32_t>(-0.0f));
    EXPECT_EQ(actual.reals[1], 3.5f);
    const auto& wave = kernel::runtime().get_struct_def(schema)->fields[field("waves")];
    uint32_t gap = 0;
    std::memcpy(&gap, source(owner).data.propset_ptr + sizeof(PropsetHeader) + wave.offset + sizeof(float), sizeof(gap));
    EXPECT_EQ(gap, std::bit_cast<uint32_t>(std::numeric_limits<float>::quiet_NaN()));
    const uint64_t dirty = (uint64_t{1} << field("charge")) | (uint64_t{1} << field("phase"))
        | (uint64_t{1} << field("awake")) | (uint64_t{1} << field("bands"))
        | (uint64_t{1} << field("waves")) | (uint64_t{1} << field("switches"));
    EXPECT_EQ(header(owner)->dirty_bits, dirty);
    ASSERT_TRUE(kernel::runtime().prepare_propset_fields(bindings, after, before, indices, prepared, error)) << error;
    ASSERT_TRUE(kernel::runtime().publish_propset_fields(std::move(prepared)));
    EXPECT_EQ(capture(selections).integers, (std::vector<int32_t>{0, 0, 81, 0}));
}

TEST_F(PropsetEdits, IndexedMalformedSelectionsPreserveNativeStateAndPriorReadyOutput)
{
    bind({"charge", "bands", "phase", "awake"});
    watched = {{owner, 0}, {owner, 1, 0, 3}, {owner, 2}, {owner, 3}};
    const auto captured_before = capture(watched);
    PropsetSnapshot before;
    before.fields = {{owner, 0, PropsetPrimitive::integer, true, 1, 0, 0, 1},
        {owner, 1, PropsetPrimitive::integer, true, 3, 0, 1, 2},
        {owner, 2, PropsetPrimitive::real, true, 1, 0, 0, 1},
        {owner, 3, PropsetPrimitive::boolean, true, 1, 0, 0, 1}};
    before.integers = {0, 0, 0};
    before.reals = {0.0f};
    before.booleans = {0};
    auto after = before;
    after.integers = {9, 17, 23};
    after.reals = {2.0f};
    after.booleans = {1};
    const std::vector<uint32_t> indices{0, 0, 2, 0, 0};
    clean();
    auto* owner_header = header(owner);
    ASSERT_NE(owner_header, nullptr);
    const auto flags = owner_header->flags;
    PreparedPropsetFields prepared;
    ASSERT_TRUE(kernel::runtime().prepare_propset_fields(bindings, before, after, indices, prepared, error)) << error;
    const auto reject = [&](PropsetSnapshot invalid_before, PropsetSnapshot invalid_after, std::vector<uint32_t> invalid_indices) {
        EXPECT_FALSE(kernel::runtime().prepare_propset_fields(bindings, invalid_before, invalid_after, invalid_indices, prepared, error));
        EXPECT_FALSE(error.empty());
        EXPECT_TRUE(prepared.ready());
        expect_snapshot(capture(watched), captured_before);
        auto* current_header = header(owner);
        ASSERT_NE(current_header, nullptr);
        EXPECT_EQ(current_header->dirty_bits, 0u);
        EXPECT_EQ(current_header->flags, flags);
    };
    auto changed_indices = indices;
    changed_indices[2] = 0;
    reject(before, after, changed_indices);
    changed_indices = indices;
    changed_indices[1] = 2;
    changed_indices[2] = 1;
    reject(before, after, changed_indices);
    changed_indices = indices;
    changed_indices[2] = 3;
    reject(before, after, changed_indices);
    changed_indices = indices;
    changed_indices.pop_back();
    reject(before, after, changed_indices);
    changed_indices = indices;
    changed_indices.push_back(0);
    reject(before, after, changed_indices);
    reject(before, after, std::vector<uint32_t>(propset_edit_elements_limit + 1));
    auto bad_before = before;
    auto bad_after = after;
    bad_before.fields[1].first = bad_after.fields[1].first = 1;
    reject(bad_before, bad_after, indices);
    bad_before = before;
    bad_after = after;
    bad_before.fields[1].total = bad_after.fields[1].total = 4;
    reject(bad_before, bad_after, indices);
    bad_before = before;
    bad_before.integers.back() = 99;
    reject(bad_before, after, indices);
    bad_after = after;
    bad_after.reals[0] = std::numeric_limits<float>::infinity();
    reject(before, bad_after, indices);
    bad_after = after;
    bad_after.booleans[0] = 2;
    reject(before, bad_after, indices);
    bad_after = after;
    bad_after.integers.push_back(0);
    reject(before, bad_after, indices);
    bad_before = before;
    bad_after = after;
    bad_before.fields[1].binding = bad_after.fields[1].binding = 0;
    reject(bad_before, bad_after, indices);
    auto stale = owner;
    ++stale.version;
    auto wrong_type = owner;
    wrong_type.type = ObjectType::item;
    for (const auto invalid : {ObjectHandle{}, stale, wrong_type}) {
        bad_before = before;
        bad_after = after;
        bad_before.fields.back().owner = bad_after.fields.back().owner = invalid;
        reject(bad_before, bad_after, indices);
    }
    ASSERT_TRUE(kernel::runtime().publish_propset_fields(std::move(prepared)));
    EXPECT_EQ(capture(watched).integers, (std::vector<int32_t>{9, 17, 0, 23}));
}

TEST_F(PropsetEdits, IndexedNoopsDiscardAndStaleReceiversRemainInert)
{
    bind({"bands"});
    watched = {{owner, 0, 0, 3}};
    const auto captured_before = capture(watched);
    PropsetSnapshot before;
    before.fields = {{owner, 0, PropsetPrimitive::integer, true, 3, 0, 0, 2}};
    before.integers = {0, 0};
    const std::array<uint32_t, 2> indices{0, 2};
    clean();
    const auto flags = header(owner)->flags;
    {
        PreparedPropsetFields discarded;
        auto after = before;
        after.integers = {1, 2};
        ASSERT_TRUE(kernel::runtime().prepare_propset_fields(bindings, before, after, indices, discarded, error)) << error;
    }
    expect_snapshot(capture(watched), captured_before);
    PreparedPropsetFields prepared;
    ASSERT_TRUE(kernel::runtime().prepare_propset_fields(bindings, before, before, indices, prepared, error)) << error;
    ASSERT_TRUE(kernel::runtime().publish_propset_fields(std::move(prepared)));
    EXPECT_FALSE(prepared.ready());
    EXPECT_EQ(header(owner)->dirty_bits, 0u);
    EXPECT_EQ(header(owner)->flags, flags);
    auto after = before;
    after.integers = {3, 4};
    ASSERT_TRUE(kernel::runtime().prepare_propset_fields(bindings, before, after, indices, prepared, error)) << error;
    kernel::services().shutdown();
    ASSERT_NO_THROW(kernel::services().start());
    owner = kernel::objects().make<Creature>()->handle();
    owners = {owner};
    schema = kernel::runtime().type_id("propset_edit_test.propsets.Resonance", false);
    bind({"bands"});
    watched = {{owner, 0, 0, 3}};
    const auto new_values = capture(watched);
    const auto new_dirty = header(owner)->dirty_bits;
    const auto new_flags = header(owner)->flags;
    EXPECT_FALSE(kernel::runtime().publish_propset_fields(std::move(prepared)));
    EXPECT_TRUE(prepared.ready());
    expect_snapshot(capture(watched), new_values);
    EXPECT_EQ(header(owner)->dirty_bits, new_dirty);
    EXPECT_EQ(header(owner)->flags, new_flags);
}

TEST_F(PropsetEdits, IndexedDynamicStorageAndChangedOriginalLayoutRejectBeforePublication)
{
    bind({"charge", "history"});
    array("history", {Value::make_int(1), Value::make_int(2)});
    watched = {{owner, 0}, {owner, 1, 0, 2}};
    auto before = capture(watched);
    auto after = before;
    after.integers = {7, 8, 9};
    const std::array<uint32_t, 3> indices{0, 0, 1};
    clean();
    PreparedPropsetFields prepared;
    EXPECT_FALSE(kernel::runtime().prepare_propset_fields(bindings, before, after, indices, prepared, error));
    EXPECT_FALSE(prepared.ready());
    expect_snapshot(capture(watched), before);
    EXPECT_EQ(header(owner)->dirty_bits, 0u);

    bind({"charge", "bands"});
    watched = {{owner, 0}, {owner, 1, 0, 3}};
    before = capture(watched);
    after = before;
    after.integers = {7, 8, 9, 10};
    const std::array<uint32_t, 4> fixed_indices{0, 0, 1, 2};
    const auto* definition = kernel::runtime().get_struct_def(schema);
    const auto bands = field("bands");
    const auto offset = definition->fields[bands].offset;
    auto restore = scope_exit([&] { definition->fields[bands].offset = offset; });
    definition->fields[bands].offset = definition->fields[field("waves")].offset;
    EXPECT_FALSE(kernel::runtime().prepare_propset_fields(bindings, before, after, fixed_indices, prepared, error));
    definition->fields[bands].offset = offset;
    EXPECT_FALSE(prepared.ready());
    expect_snapshot(capture(watched), before);
    EXPECT_EQ(header(owner)->dirty_bits, 0u);
}

TEST_F(PropsetEdits, IndexedMaximumElementsAcrossSixteenOwnersPublishWithoutWritingGaps)
{
    while (owners.size() < propset_snapshot_objects_limit) {
        owners.push_back(kernel::objects().make<Creature>()->handle());
    }
    const auto sparse = kernel::runtime().type_id("propset_edit_test.propsets.Sparse", false);
    const std::array requests{PropsetFieldRequest{sparse, 0}};
    ASSERT_TRUE(kernel::runtime().describe_propset_fields(requests, bindings, error)) << error;
    PropsetSnapshot before;
    std::vector<uint32_t> indices;
    for (const auto object : owners) {
        const auto component = kernel::runtime().get_or_create_propset_ref(sparse, object);
        ASSERT_EQ(component.storage, ValueStorage::propset);
        before.fields.push_back({object, 0, PropsetPrimitive::integer, true, 2048, 0,
            static_cast<uint32_t>(before.integers.size()), 1024});
        before.integers.resize(before.integers.size() + 1024);
        for (uint32_t element = 0; element < 2048; element += 2) {
            indices.push_back(element);
        }
    }
    ASSERT_EQ(indices.size(), propset_edit_elements_limit);
    auto after = before;
    for (size_t i = 0; i < after.integers.size(); ++i) {
        after.integers[i] = static_cast<int32_t>(i + 1);
    }
    PreparedPropsetFields prepared;
    ASSERT_TRUE(kernel::runtime().prepare_propset_fields(bindings, before, after, indices, prepared, error)) << error;
    RecordProperty("indexed_elements", static_cast<int>(indices.size()));
    RecordProperty("indexed_payload_bytes", static_cast<int>(indices.size() * sizeof(uint32_t)));
    RecordProperty("prepared_indexed_native_bytes", static_cast<int>(sizeof(PreparedPropsetFields)));
    ASSERT_TRUE(kernel::runtime().publish_propset_fields(std::move(prepared)));
    for (size_t owner_index = 0; owner_index < owners.size(); ++owner_index) {
        for (uint32_t first = 0; first < 2048; first += propset_snapshot_page_limit) {
            const PropsetFieldSelection selected{owners[owner_index], 0, first, propset_snapshot_page_limit};
            const auto current = capture(std::span{&selected, 1});
            for (size_t i = 0; i < current.integers.size(); ++i) {
                const uint32_t element = first + static_cast<uint32_t>(i);
                EXPECT_EQ(current.integers[i], element % 2 ? 0 : static_cast<int32_t>(owner_index * 1024 + element / 2 + 1));
            }
        }
    }
    before = after;
    const auto extra = kernel::objects().make<Creature>()->handle();
    owners.push_back(extra);
    before.fields.back().count = after.fields.back().count = 1023;
    before.integers.pop_back();
    after.integers.pop_back();
    indices.pop_back();
    before.fields.push_back({extra, 0, PropsetPrimitive::integer, true, 2048, 0,
        static_cast<uint32_t>(before.integers.size()), 1});
    after.fields = before.fields;
    before.integers.push_back(0);
    after.integers.push_back(7);
    indices.push_back(0);
    EXPECT_FALSE(kernel::runtime().prepare_propset_fields(bindings, before, after, indices, prepared, error));
    EXPECT_FALSE(prepared.ready());
}

TEST_F(PropsetEdits, PreparedMovesDiscardAndRepeatedPublicationAreSafe)
{
    bind({"charge"});
    watched = {{owner, 0}};
    const auto expected = capture(watched);
    auto desired = expected;
    desired.integers = {19};
    clean();
    const auto flags = header(owner)->flags;
    PreparedPropsetFields empty;
    EXPECT_FALSE(empty.ready());
    EXPECT_FALSE(kernel::runtime().publish_propset_fields(std::move(empty)));
    {
        PreparedPropsetFields first;
        ASSERT_TRUE(kernel::runtime().prepare_propset_fields(bindings, expected, desired, first, error)) << error;
        PreparedPropsetFields second{std::move(first)};
        EXPECT_FALSE(first.ready());
        EXPECT_TRUE(second.ready());
        PreparedPropsetFields third;
        third = std::move(second);
        EXPECT_FALSE(second.ready());
        EXPECT_TRUE(third.ready());
        EXPECT_FALSE(kernel::runtime().publish_propset_fields(std::move(first)));
        EXPECT_FALSE(kernel::runtime().publish_propset_fields(std::move(second)));
    }
    expect_snapshot(capture(watched), expected);
    EXPECT_EQ(header(owner)->dirty_bits, 0u);
    EXPECT_EQ(header(owner)->flags, flags);
    ASSERT_TRUE(kernel::runtime().prepare_propset_fields(bindings, expected, desired, empty, error)) << error;
    PreparedPropsetFields moved{std::move(empty)};
    auto& same = moved;
    moved = std::move(same);
    EXPECT_TRUE(moved.ready());
    ASSERT_TRUE(kernel::runtime().publish_propset_fields(std::move(moved)));
    const auto dirty = header(owner)->dirty_bits;
    const auto published_flags = header(owner)->flags;
    EXPECT_FALSE(kernel::runtime().publish_propset_fields(std::move(moved)));
    expect_snapshot(capture(watched), desired);
    EXPECT_EQ(header(owner)->dirty_bits, dirty);
    EXPECT_EQ(header(owner)->flags, published_flags);
}

TEST_F(PropsetEdits, FailedReplacementPreparationRetainsTheOriginalReadyValues)
{
    bind({"charge", "bands"});
    watched = {{owner, 0}, {owner, 1, 2, 1}};
    const auto expected = capture(watched);
    auto desired = expected;
    desired.integers = {7, 8};
    clean();
    const auto flags = header(owner)->flags;
    PreparedPropsetFields prepared;
    ASSERT_TRUE(kernel::runtime().prepare_propset_fields(bindings, expected, desired, prepared, error)) << error;
    auto stale = expected;
    stale.integers[1] = 99;
    auto replacement = expected;
    replacement.integers = {70, 80};
    EXPECT_FALSE(kernel::runtime().prepare_propset_fields(bindings, stale, replacement, prepared, error));
    EXPECT_FALSE(error.empty());
    EXPECT_TRUE(prepared.ready());
    expect_snapshot(capture(watched), expected);
    EXPECT_EQ(header(owner)->dirty_bits, 0u);
    EXPECT_EQ(header(owner)->flags, flags);
    ASSERT_TRUE(kernel::runtime().publish_propset_fields(std::move(prepared)));
    expect_snapshot(capture(watched), desired);
    ASSERT_TRUE(kernel::runtime().prepare_propset_fields(bindings, desired, expected, prepared, error)) << error;
    ASSERT_TRUE(kernel::runtime().prepare_propset_fields(bindings, desired, replacement, prepared, error)) << error;
    ASSERT_TRUE(kernel::runtime().publish_propset_fields(std::move(prepared)));
    expect_snapshot(capture(watched), replacement);
}

TEST_F(PropsetEdits, PreparedEmptyAndNoopBatchesConsumeReadinessOnce)
{
    bind({"phase"});
    write("phase", Value::make_float(-0.0f));
    watched = {{owner, 0}};
    const auto expected = capture(watched);
    clean();
    auto* owner_header = header(owner);
    ASSERT_NE(owner_header, nullptr);
    owner_header->flags |= PropsetHeader::HDR_IS_STATIC;
    const auto flags = owner_header->flags;
    PreparedPropsetFields prepared;
    for (const auto& batch : std::array{expected, PropsetSnapshot{}}) {
        ASSERT_TRUE(kernel::runtime().prepare_propset_fields(bindings, batch, batch, prepared, error)) << error;
        ASSERT_TRUE(prepared.ready());
        ASSERT_TRUE(kernel::runtime().publish_propset_fields(std::move(prepared)));
        EXPECT_FALSE(prepared.ready());
        EXPECT_FALSE(kernel::runtime().publish_propset_fields(std::move(prepared)));
        expect_snapshot(capture(watched), expected);
        auto* current_header = header(owner);
        ASSERT_NE(current_header, nullptr);
        EXPECT_EQ(current_header->dirty_bits, 0u);
        EXPECT_EQ(current_header->flags, flags);
    }
}

TEST_F(PropsetEdits, NewLiveRuntimeRejectsAnOldPreparedTokenWithoutDereferencingItsDestinations)
{
    bind({"charge"});
    watched = {{owner, 0}};
    const auto expected = capture(watched);
    auto desired = expected;
    desired.integers = {17};
    PreparedPropsetFields prepared;
    ASSERT_TRUE(kernel::runtime().prepare_propset_fields(bindings, expected, desired, prepared, error)) << error;
    // Deliberate lifetime misuse checks the receiver guard only; replacement is
    // not supported during the exclusive preparation/publication interval.
    kernel::services().shutdown();
    ASSERT_NO_THROW(kernel::services().start());
    owner = kernel::objects().make<Creature>()->handle();
    owners = {owner};
    schema = kernel::runtime().type_id("propset_edit_test.propsets.Resonance", false);
    ASSERT_NE(header(owner), nullptr);
    const auto dirty = header(owner)->dirty_bits;
    const auto flags = header(owner)->flags;
    EXPECT_FALSE(kernel::runtime().publish_propset_fields(std::move(prepared)));
    EXPECT_TRUE(prepared.ready());
    prepared = PreparedPropsetFields{};
    EXPECT_FALSE(prepared.ready());
    bind({"charge"});
    watched = {{owner, 0}};
    EXPECT_EQ(capture(watched).integers, (std::vector<int32_t>{0}));
    EXPECT_EQ(header(owner)->dirty_bits, dirty);
    EXPECT_EQ(header(owner)->flags, flags);
}

TEST_F(PropsetEdits, MixedPrimitivesShapesAndOwnersApplyAndReverseExactValues)
{
    bind({"sigil", "charge", "awake", "phase", "bands", "waves", "switches", "history", "samples", "gates"});
    write("sigil", Value::make_int(12));
    write("phase", Value::make_float(1.5f));
    write("bands", Value::make_int(31), 2);
    array("history", {Value::make_int(7), Value::make_int(8), Value::make_int(9)});
    array("samples", {Value::make_float(2.5f), Value::make_float(3.5f)});
    array("gates", {Value::make_bool(true), Value::make_bool(false)});
    const auto second = kernel::objects().make<Creature>()->handle();
    owners.push_back(second);
    watched = {{owner, 0}, {owner, 1}, {owner, 2}, {owner, 3}, {owner, 4, 0, 3}, {owner, 5, 0, 2},
        {owner, 6, 0, 2}, {owner, 7, 0, 3}, {owner, 8, 0, 2}, {owner, 9, 0, 2}, {second, 1}};
    const auto expected = capture(watched);
    auto desired = expected;
    for (auto& value : desired.integers) {
        value += 100;
    }
    for (auto& value : desired.reals) {
        value += 4.25f;
    }
    for (auto& value : desired.booleans) {
        value ^= 1;
    }
    clean();
    ASSERT_TRUE(kernel::runtime().apply_propset_fields(bindings, expected, desired, error)) << error;
    expect_snapshot(capture(watched), desired);
    EXPECT_EQ(header(owner)->dirty_bits, (uint64_t{1} << 10) - 1);
    EXPECT_TRUE(header(owner)->aggregate_dirty());
    EXPECT_EQ(header(second)->dirty_bits, uint64_t{1} << field("charge"));
    ASSERT_TRUE(kernel::runtime().apply_propset_fields(bindings, desired, expected, error)) << error;
    expect_snapshot(capture(watched), expected);
}

TEST_F(PropsetEdits, NonzeroFixedElementsMarkOnlyTheirOwningFieldsAndPreserveSiblings)
{
    bind({"bands", "waves", "switches", "charge"});
    watched = {{owner, 0, 0, 3}, {owner, 1, 0, 2}, {owner, 2, 0, 2}, {owner, 3}};
    const auto full = capture(watched);
    const std::array selected{PropsetFieldSelection{owner, 0, 2, 1}, PropsetFieldSelection{owner, 1, 1, 1}, PropsetFieldSelection{owner, 2, 1, 1}};
    const auto expected = capture(selected);
    auto desired = expected;
    desired.integers[0] = 73;
    desired.reals[0] = -3.5f;
    desired.booleans[0] = 1;
    clean();
    auto* owner_header = header(owner);
    ASSERT_NE(owner_header, nullptr);
    owner_header->flags |= PropsetHeader::HDR_IS_STATIC;
    const auto flags = header(owner)->flags;
    ASSERT_TRUE(kernel::runtime().apply_propset_fields(bindings, expected, desired, error)) << error;
    auto after = full;
    after.integers[2] = 73;
    after.reals[1] = -3.5f;
    after.booleans[1] = 1;
    expect_snapshot(capture(watched), after);
    EXPECT_EQ(header(owner)->dirty_bits, (uint64_t{1} << field("bands")) | (uint64_t{1} << field("waves")) | (uint64_t{1} << field("switches")));
    EXPECT_EQ(header(owner)->flags, (flags | PropsetHeader::HDR_AGGREGATE_DIRTY) & ~PropsetHeader::HDR_IS_STATIC);
}

TEST_F(PropsetEdits, NoopAndEmptyBatchesPreserveDirtyMetadataAndSignedZeroBits)
{
    bind({"phase", "charge"});
    write("phase", Value::make_float(-0.0f));
    watched = {{owner, 0}, {owner, 1}};
    const auto expected = capture(watched);
    clean();
    header(owner)->dirty_bits = uint64_t{1} << field("bands");
    header(owner)->flags |= PropsetHeader::HDR_IS_STATIC;
    const auto flags = header(owner)->flags;
    error = "old error";
    ASSERT_TRUE(kernel::runtime().apply_propset_fields(bindings, expected, expected, error)) << error;
    EXPECT_TRUE(error.empty());
    EXPECT_EQ(header(owner)->dirty_bits, uint64_t{1} << field("bands"));
    EXPECT_EQ(header(owner)->flags, flags);
    expect_snapshot(capture(watched), expected);
    ASSERT_TRUE(kernel::runtime().apply_propset_fields(bindings, {}, {}, error)) << error;
    EXPECT_EQ(header(owner)->dirty_bits, uint64_t{1} << field("bands"));
    EXPECT_EQ(header(owner)->flags, flags);
    auto desired = expected;
    desired.reals[0] = 0.0f;
    ASSERT_TRUE(kernel::runtime().apply_propset_fields(bindings, expected, desired, error)) << error;
    expect_snapshot(capture(watched), desired);
    EXPECT_NE(header(owner)->dirty_bits & (uint64_t{1} << field("phase")), 0u);
    ASSERT_TRUE(kernel::runtime().apply_propset_fields(bindings, desired, expected, error)) << error;
    expect_snapshot(capture(watched), expected);
}

TEST_F(PropsetEdits, StaleExpectedValuesIncludingSignedZeroRejectTheWholeBatch)
{
    bind({"charge", "phase", "awake"});
    write("phase", Value::make_float(-0.0f));
    watched = {{owner, 0}, {owner, 1}, {owner, 2}};
    const auto current = capture(watched);
    auto desired = current;
    desired.integers[0] = 50;
    desired.reals[0] = 3.0f;
    desired.booleans[0] = 1;
    clean();
    auto stale = current;
    stale.reals[0] = 0.0f;
    expect_rejected(stale, desired);
    stale = current;
    stale.booleans[0] = 1;
    expect_rejected(stale, desired);
    stale = current;
    stale.integers[0] += 1;
    expect_rejected(stale, desired);
}

TEST_F(PropsetEdits, MalformedRowsAndPayloadsLeaveEveryValueAndDirtyFlagUnchanged)
{
    bind({"charge", "bands", "samples", "awake"});
    array("samples", {Value::make_float(2.0f), Value::make_float(4.0f)});
    watched = {{owner, 0}, {owner, 1, 0, 3}, {owner, 2, 0, 2}, {owner, 3}};
    const auto current = capture(watched);
    struct Case {
        const char* name;
        void (*change)(PropsetSnapshot&, PropsetSnapshot&);
        std::string_view role = {}, column = {};
    };
    const std::array cases{
        Case{"mismatched row", [](auto&, auto& b) { ++b.fields[0].first; }},
        Case{"missing row", [](auto&, auto& b) { b.fields.pop_back(); }},
        Case{"invalid binding", [](auto& a, auto& b) { a.fields[0].binding = b.fields[0].binding = UINT32_MAX; }},
        Case{"wrong primitive", [](auto& a, auto& b) { a.fields[0].primitive = b.fields[0].primitive = PropsetPrimitive::real; }},
        Case{"unknown primitive", [](auto& a, auto& b) { a.fields[0].primitive = b.fields[0].primitive = PropsetPrimitive(255); }},
        Case{"absent row", [](auto& a, auto& b) { a.fields[0].present = b.fields[0].present = false; }},
        Case{"zero count", [](auto& a, auto& b) { a.fields[0].count = b.fields[0].count = 0; }},
        Case{"changed extent", [](auto& a, auto& b) { ++a.fields[2].total; ++b.fields[2].total; }},
        Case{"past fixed end", [](auto& a, auto& b) { a.fields[1].first = b.fields[1].first = 3; }},
        Case{"overflowing first", [](auto& a, auto& b) { a.fields[2].first = b.fields[2].first = UINT32_MAX; }},
        Case{"overflowing offset", [](auto& a, auto& b) { a.fields[0].offset = b.fields[0].offset = UINT32_MAX; }},
        Case{"payload overlap", [](auto& a, auto& b) { a.fields[1].offset = b.fields[1].offset = 0; }},
        Case{"unused integer", [](auto& a, auto& b) { a.integers.push_back(8); b.integers.push_back(8); }},
        Case{"unused real", [](auto& a, auto& b) { a.reals.push_back(8); b.reals.push_back(8); }},
        Case{"unused boolean", [](auto& a, auto& b) { a.booleans.push_back(0); b.booleans.push_back(0); }},
        Case{"missing expected payload", [](auto& a, auto&) { a.integers.pop_back(); }},
        Case{"missing desired payload", [](auto&, auto& b) { b.reals.clear(); }},
        Case{"noncanonical expected boolean", [](auto& a, auto&) { a.booleans[0] = 2; }, "validating expected snapshot", "boolean column index=0 value=2"},
        Case{"noncanonical desired boolean", [](auto&, auto& b) { b.booleans[0] = 2; }, "validating desired snapshot", "boolean column index=0 value=2"},
        Case{"noncanonical desired boolean 255", [](auto&, auto& b) { b.booleans[0] = 255; }, "validating desired snapshot", "boolean column index=0 value=255"},
        Case{"expected nan", [](auto& a, auto&) { a.reals[1] = std::numeric_limits<float>::quiet_NaN(); }, "validating expected snapshot", "real column index=1 value=nan"},
        Case{"desired nan", [](auto&, auto& b) { b.reals[1] = std::numeric_limits<float>::quiet_NaN(); }, "validating desired snapshot", "real column index=1 value=nan"},
        Case{"desired infinity", [](auto&, auto& b) { b.reals[0] = std::numeric_limits<float>::infinity(); }, "validating desired snapshot", "real column index=0 value=inf"},
        Case{"expected negative infinity", [](auto& a, auto&) { a.reals[0] = -std::numeric_limits<float>::infinity(); }, "validating expected snapshot", "real column index=0 value=-inf"},
    };
    clean();
    auto* owner_header = header(owner);
    ASSERT_NE(owner_header, nullptr);
    owner_header->flags |= PropsetHeader::HDR_IS_STATIC;
    for (const auto& test : cases) {
        SCOPED_TRACE(test.name);
        auto expected = current;
        auto desired = current;
        desired.integers[0] = 99;
        test.change(expected, desired);
        expect_rejected(expected, desired, test.role, test.column);
    }
}

TEST_F(PropsetEdits, FullyCoveredButReorderedPayloadSlicesReject)
{
    bind({"charge", "bands"});
    write("charge", Value::make_int(10));
    write("bands", Value::make_int(20));
    write("bands", Value::make_int(30), 1);
    write("bands", Value::make_int(40), 2);
    watched = {{owner, 0}, {owner, 1, 0, 3}};
    auto expected = capture(watched);
    expected.fields[0].offset = 3;
    expected.fields[1].offset = 0;
    expected.integers = {20, 30, 40, 10};
    auto desired = expected;
    desired.integers[3] = 11;
    clean();
    expect_rejected(expected, desired);
}

TEST_F(PropsetEdits, NativeSelectionOverlapRejectsEvenWithDisjointPayloadSlices)
{
    bind({"bands"});
    watched = {{owner, 0, 0, 3}};
    const auto full = capture(watched);
    auto expected = full;
    expected.fields[0].count = 2;
    auto repeated = expected.fields[0];
    repeated.first = 1;
    repeated.offset = 2;
    expected.fields.push_back(repeated);
    expected.integers = {full.integers[0], full.integers[1], full.integers[1], full.integers[2]};
    auto desired = expected;
    desired.integers[0] = 44;
    clean();
    expect_rejected(expected, desired);
}

TEST_F(PropsetEdits, AbsentComponentsAndEmptyPagesAreNeverMaterialized)
{
    auto& rt = kernel::runtime();
    const auto optional = rt.type_id("propset_edit_test.propsets.Optional", false);
    const std::array requests{PropsetFieldRequest{schema, field("charge")}, PropsetFieldRequest{optional, 0}, PropsetFieldRequest{schema, field("history")}};
    ASSERT_TRUE(rt.describe_propset_fields(requests, bindings, error)) << error;
    watched = {{owner, 0}};
    const std::array selected{PropsetFieldSelection{owner, 0}, PropsetFieldSelection{owner, 1}};
    const auto expected = capture(selected);
    ASSERT_FALSE(expected.fields[1].present);
    auto desired = expected;
    desired.integers[0] = 50;
    clean();
    expect_rejected(expected, desired);
    EXPECT_NE(rt.find_propset_ref(optional, owner).storage, ValueStorage::propset);
    const std::array empty{PropsetFieldSelection{owner, 0}, PropsetFieldSelection{owner, 2}};
    const auto empty_expected = capture(empty);
    ASSERT_TRUE(empty_expected.fields[1].present);
    ASSERT_EQ(empty_expected.fields[1].count, 0u);
    auto empty_desired = empty_expected;
    empty_desired.integers[0] = 50;
    expect_rejected(empty_expected, empty_desired);
}

TEST_F(PropsetEdits, ChangedArrayExtentRejectsBeforeAnyScalarStore)
{
    bind({"charge", "history"});
    array("history", {Value::make_int(1), Value::make_int(2)});
    const std::array selected{PropsetFieldSelection{owner, 0}, PropsetFieldSelection{owner, 1, 0, 2}};
    const auto expected = capture(selected);
    auto desired = expected;
    desired.integers = {90, 91, 92};
    array("history", {Value::make_int(1), Value::make_int(2), Value::make_int(3)});
    watched = {{owner, 0}, {owner, 1, 0, 3}};
    clean();
    expect_rejected(expected, desired);
}

TEST_F(PropsetEdits, MissingArrayStorageRejectsWithoutRepairOrPartialScalarWrites)
{
    bind({"charge", "history"});
    array("history", {Value::make_int(9)});
    const std::array selected{PropsetFieldSelection{owner, 0}, PropsetFieldSelection{owner, 1}};
    const auto expected = capture(selected);
    auto desired = expected;
    desired.integers = {11, 12};
    auto ref = source(owner);
    const auto* def = kernel::runtime().get_struct_def(schema);
    const auto offset = def->fields[field("history")].offset;
    auto* slot = ref.data.propset_ptr + sizeof(PropsetHeader) + offset;
    HeapPtr original_array;
    std::memcpy(&original_array, slot, sizeof(original_array));
    auto restore = scope_exit([&] { std::memcpy(slot, &original_array, sizeof(original_array)); });
    std::memset(slot, 0, sizeof(original_array));
    watched = {{owner, 0}};
    clean();
    const size_t size = sizeof(PropsetHeader) + def->size;
    const std::vector<uint8_t> before(ref.data.propset_ptr, ref.data.propset_ptr + size);
    expect_rejected(expected, desired);
    EXPECT_EQ(std::memcmp(before.data(), ref.data.propset_ptr, size), 0);
}

TEST_F(PropsetEdits, InvalidAndReusedOwnersRejectWholeBatches)
{
    bind({"charge"});
    watched = {{owner, 0}};
    const auto original_value = capture(watched);
    const auto other = kernel::objects().make<Creature>()->handle();
    const auto item = kernel::objects().make<Item>()->handle();
    kernel::objects().destroy(other);
    const auto replacement = kernel::objects().make<Creature>()->handle();
    EXPECT_NE(replacement, other);
    auto stale = owner;
    stale.version ^= 1;
    auto wrong_type = owner;
    wrong_type.type = ObjectType::item;
    clean();
    for (const auto target : {ObjectHandle{}, stale, wrong_type, other, item}) {
        SCOPED_TRACE(target.to_ull());
        auto expected = original_value;
        auto second = expected.fields[0];
        second.owner = target;
        second.offset = 1;
        expected.fields.push_back(second);
        expected.integers.push_back(0);
        auto desired = expected;
        desired.integers = {11, 12};
        expect_rejected(expected, desired);
    }
}

TEST_F(PropsetEdits, ForeignArrayOwnersTypesAndFieldsRejectWithoutMutation)
{
    bind({"charge", "history"});
    array("history", {Value::make_int(9)});
    array("backup", {Value::make_int(9)});
    const std::array selected{PropsetFieldSelection{owner, 0}, PropsetFieldSelection{owner, 1}};
    const auto expected = capture(selected);
    auto desired = expected;
    desired.integers = {11, 12};
    auto& rt = kernel::runtime();
    const auto second = kernel::objects().make<Creature>()->handle();
    owners.push_back(second);
    const auto other_type = rt.type_id("propset_edit_test.propsets.Other", false);
    const auto history = field("history");
    const std::array values{Value::make_int(9)};
    auto typed_values = values;
    typed_values[0].type_id = rt.get_type(rt.get_struct_def(schema)->fields[history].type_id)->type_params[0].as<TypeID>();
    ASSERT_TRUE(rt.replace_propset_component_array(source(second), history, typed_values));
    const auto other_ref = rt.find_propset_ref(other_type, owner);
    ASSERT_TRUE(rt.replace_propset_component_array(other_ref, 0, typed_values));
    const auto pointer = [&](Value ref, uint32_t offset) {
        HeapPtr result;
        std::memcpy(&result, ref.data.propset_ptr + sizeof(PropsetHeader) + offset, sizeof(result));
        return result;
    };
    const auto* def = rt.get_struct_def(schema);
    const auto ref = source(owner);
    const auto offset = def->fields[history].offset;
    auto* slot = ref.data.propset_ptr + sizeof(PropsetHeader) + offset;
    const auto original_array = pointer(ref, offset);
    auto restore = scope_exit([&] { std::memcpy(slot, &original_array, sizeof(original_array)); });
    const std::array foreign{
        pointer(source(second), offset),
        pointer(ref, def->fields[field("backup")].offset),
        pointer(other_ref, rt.get_struct_def(other_type)->fields[0].offset),
    };
    watched = {{owner, 0}};
    clean();
    for (const auto replacement : foreign) {
        SCOPED_TRACE(replacement.value);
        std::memcpy(slot, &replacement, sizeof(replacement));
        const size_t size = sizeof(PropsetHeader) + def->size;
        const std::vector<uint8_t> before(ref.data.propset_ptr, ref.data.propset_ptr + size);
        expect_rejected(expected, desired);
        EXPECT_EQ(std::memcmp(before.data(), ref.data.propset_ptr, size), 0);
    }
}

TEST_F(PropsetEdits, ForgedTypeBitsCannotAuthorizeAnUnrestrictedPropsetWrite)
{
    auto& rt = kernel::runtime();
    auto forged = owner;
    forged.type = ObjectType::item;
    const auto optional = rt.type_id("propset_edit_test.propsets.Optional", false);
    const auto forged_ref = rt.get_or_create_propset_ref(optional, forged);
    EXPECT_NE(forged_ref.storage, ValueStorage::propset);
    const std::array requests{PropsetFieldRequest{schema, field("charge")}, PropsetFieldRequest{optional, 0}};
    ASSERT_TRUE(rt.describe_propset_fields(requests, bindings, error)) << error;
    watched = {{owner, 0}};
    auto expected = capture(watched);
    expected.fields.push_back({forged, 1, PropsetPrimitive::integer, true, 1, 0, 1, 1});
    expected.integers.push_back(7);
    auto desired = expected;
    desired.integers = {11, 12};
    const auto owner_ref = source(owner);
    const auto* def = rt.get_struct_def(schema);
    const size_t size = sizeof(PropsetHeader) + def->size;
    const std::vector<uint8_t> before(owner_ref.data.propset_ptr, owner_ref.data.propset_ptr + size);
    clean();
    expect_rejected(expected, desired);
    EXPECT_EQ(std::memcmp(before.data(), owner_ref.data.propset_ptr, size), 0);
}

TEST_F(PropsetEdits, ChangedReflectedOffsetAndTypeRejectBeforeCaptureOrStore)
{
    bind({"sigil", "charge"});
    watched = {{owner, 0}, {owner, 1}};
    const auto expected = capture(watched);
    auto desired = expected;
    desired.integers = {11, 12};
    auto& rt = kernel::runtime();
    const auto* def = rt.get_struct_def(schema);
    auto& member = def->fields[field("charge")];
    const auto original_field = member;
    auto restore = scope_exit([&] { member = original_field; });
    const auto ref = source(owner);
    clean();
    const size_t size = sizeof(PropsetHeader) + def->size;
    const std::vector<uint8_t> before(ref.data.propset_ptr, ref.data.propset_ptr + size);
    for (const bool offset : {true, false}) {
        SCOPED_TRACE(offset ? "offset" : "type");
        member = original_field;
        if (offset) {
            member.offset = def->fields[field("bands")].offset;
        } else {
            member.type_id = rt.float_type();
        }
        EXPECT_FALSE(rt.apply_propset_fields(bindings, expected, desired, error));
        EXPECT_FALSE(error.empty());
        EXPECT_EQ(std::memcmp(before.data(), ref.data.propset_ptr, size), 0);
    }
}

TEST_F(PropsetEdits, HighFieldIndicesRetainTheExistingDirtyMaskContract)
{
    schema = kernel::runtime().type_id("propset_edit_test.propsets.Wide", false);
    ASSERT_NE(schema, invalid_type_id);
    bind({"field63", "field64"});
    watched = {{owner, 0}, {owner, 1}};
    const auto expected = capture(watched);
    auto desired = expected;
    desired.integers[0] = 17;
    clean();
    auto* owner_header = header(owner);
    ASSERT_NE(owner_header, nullptr);
    owner_header->flags |= PropsetHeader::HDR_IS_STATIC;
    const auto flags = header(owner)->flags;
    ASSERT_TRUE(kernel::runtime().apply_propset_fields(bindings, expected, desired, error)) << error;
    EXPECT_EQ(header(owner)->dirty_bits, uint64_t{1} << 63);
    EXPECT_EQ(header(owner)->flags, (flags | PropsetHeader::HDR_AGGREGATE_DIRTY) & ~PropsetHeader::HDR_IS_STATIC);
    auto last = desired;
    last.integers[1] = 18;
    clean();
    ASSERT_TRUE(kernel::runtime().apply_propset_fields(bindings, desired, last, error)) << error;
    EXPECT_EQ(header(owner)->dirty_bits, UINT64_MAX);
    expect_snapshot(capture(watched), last);
}

TEST_F(PropsetEdits, StaleRuntimeAndMissingBindingsRejectEvenEmptyBatches)
{
    bind({"charge"});
    watched = {{owner, 0}};
    const auto expected = capture(watched);
    auto desired = expected;
    desired.integers[0] = 17;
    EXPECT_FALSE(kernel::runtime().apply_propset_fields({}, {}, {}, error));
    EXPECT_FALSE(error.empty());
    kernel::services().shutdown();
    ASSERT_NO_THROW(kernel::services().start());
    owner = kernel::objects().make<Creature>()->handle();
    owners = {owner};
    auto& rt = kernel::runtime();
    schema = rt.type_id("propset_edit_test.propsets.Resonance", false);
    const auto* value = header(owner);
    ASSERT_NE(value, nullptr);
    const auto dirty = value->dirty_bits;
    const auto flags = value->flags;
    EXPECT_FALSE(rt.apply_propset_fields(bindings, expected, desired, error));
    EXPECT_FALSE(error.empty());
    EXPECT_FALSE(rt.apply_propset_fields(bindings, {}, {}, error));
    EXPECT_EQ(header(owner)->dirty_bits, dirty);
    EXPECT_EQ(header(owner)->flags, flags);
    bind({"charge"});
    watched = {{owner, 0}};
    EXPECT_EQ(capture(watched).integers, (std::vector<int32_t>{0}));
}

TEST_F(PropsetEdits, MaximumRowsAndPagesApplyButExcessRowsOrPagesReject)
{
    bind({"history"});
    array("history", std::vector<Value>(256, Value::make_int(1)));
    for (uint32_t i = 0; i < propset_snapshot_fields_limit; ++i) {
        watched.push_back({owner, 0, i * 2, 2});
    }
    const auto expected = capture(watched);
    auto desired = expected;
    std::ranges::fill(desired.integers, 2);
    clean();
    ASSERT_TRUE(kernel::runtime().apply_propset_fields(bindings, expected, desired, error)) << error;
    expect_snapshot(capture(watched), desired);
    auto excessive = desired;
    auto row = excessive.fields.back();
    row.offset = uint32_t(excessive.integers.size());
    excessive.fields.push_back(row);
    excessive.integers.insert(excessive.integers.end(), 2, 2);
    expect_rejected(excessive, excessive);
    watched = {{owner, 0, 0, propset_snapshot_page_limit}};
    const auto page = capture(watched);
    auto page_after = page;
    std::ranges::fill(page_after.integers, 3);
    ASSERT_TRUE(kernel::runtime().apply_propset_fields(bindings, page, page_after, error)) << error;
    auto oversized_page = page_after;
    oversized_page.fields[0].count = propset_snapshot_page_limit + 1;
    oversized_page.integers.push_back(2);
    expect_rejected(oversized_page, oversized_page);
}

TEST_F(PropsetEdits, SixteenOwnersApplyAndSeventeenthRejectsAtomically)
{
    bind({"charge"});
    while (owners.size() < propset_snapshot_objects_limit) {
        owners.push_back(kernel::objects().make<Creature>()->handle());
    }
    for (auto object : owners) {
        watched.push_back({object, 0});
    }
    const auto expected = capture(watched);
    auto desired = expected;
    std::ranges::fill(desired.integers, 15);
    clean();
    ASSERT_TRUE(kernel::runtime().apply_propset_fields(bindings, expected, desired, error)) << error;
    expect_snapshot(capture(watched), desired);
    const auto extra = kernel::objects().make<Creature>()->handle();
    owners.push_back(extra);
    auto oversized = desired;
    auto row = oversized.fields[0];
    row.owner = extra;
    row.offset = uint32_t(oversized.integers.size());
    oversized.fields.push_back(row);
    oversized.integers.push_back(0);
    auto after = oversized;
    std::ranges::fill(after.integers, 40);
    clean();
    expect_rejected(oversized, after);
    const std::array selected{PropsetFieldSelection{extra}};
    EXPECT_EQ(capture(selected).integers, (std::vector<int32_t>{0}));
}

TEST_F(PropsetEdits, SourceArrayLimitAcceptsLastElementAndRejectsLargerStorage)
{
    bind({"history", "charge"});
    array("history", std::vector<Value>(propset_snapshot_array_limit, Value::make_int(7)));
    watched = {{owner, 0, propset_snapshot_array_limit - 1, 1}, {owner, 1}};
    const auto expected = capture(watched);
    auto desired = expected;
    desired.integers[0] = 8;
    ASSERT_TRUE(kernel::runtime().apply_propset_fields(bindings, expected, desired, error)) << error;
    expect_snapshot(capture(watched), desired);
    array("history", std::vector<Value>(propset_snapshot_array_limit + 1, Value::make_int(7)));
    auto oversized = expected;
    oversized.fields[0].total = propset_snapshot_array_limit + 1;
    auto after = oversized;
    after.integers = {8, 9};
    watched = {{owner, 1}};
    clean();
    expect_rejected(oversized, after);
}

TEST_F(PropsetEdits, OwnedByteLimitsAndUnusedBuffersRejectBeforePublication)
{
    bind({"charge"});
    watched = {{owner, 0}};
    const auto current = capture(watched);
    for (const bool expected_side : {false, true}) {
        auto expected = current;
        auto desired = current;
        desired.integers[0] = 99;
        auto& oversized = expected_side ? expected : desired;
        oversized.integers.resize(propset_snapshot_bytes_limit / sizeof(int32_t) + 1);
        clean();
        expect_rejected(expected, desired);
    }
    PropsetSnapshot unused;
    unused.booleans = {0};
    expect_rejected(unused, unused);
}

TEST(PropsetEditsNwnProfile, CapturedStatsAndLevelsUseTheSameCheckedPrimitiveAndReverse)
{
    auto& rt = kernel::runtime();
    const auto owner = kernel::objects().make<Creature>()->handle();
    auto cleanup = scope_exit([&] { kernel::objects().destroy(owner); });
    const auto stats = rt.type_id("nwn1.propsets.CreatureStats", false);
    const auto levels = rt.type_id("nwn1.propsets.CreatureLevels", false);
    ASSERT_NE(stats, invalid_type_id);
    ASSERT_NE(levels, invalid_type_id);
    const auto* stat_def = rt.get_struct_def(stats);
    const auto* level_def = rt.get_struct_def(levels);
    const auto skills = stat_def->field_index("skills");
    const std::array requests{PropsetFieldRequest{stats, stat_def->field_index("abilities")},
        PropsetFieldRequest{stats, stat_def->field_index("cr")}, PropsetFieldRequest{stats, skills},
        PropsetFieldRequest{levels, level_def->field_index("class_levels")}};
    const std::array skill_values{Value::make_int(1), Value::make_int(2), Value::make_int(3)};
    ASSERT_TRUE(rt.replace_propset_component_array(rt.find_propset_ref(stats, owner), skills, skill_values));
    PropsetFieldBindings bindings;
    std::string error;
    ASSERT_TRUE(rt.describe_propset_fields(requests, bindings, error)) << error;
    const std::array selections{PropsetFieldSelection{owner, 0, 0, 6}, PropsetFieldSelection{owner, 1},
        PropsetFieldSelection{owner, 2, 0, 3}, PropsetFieldSelection{owner, 3, 0, 8}};
    PropsetSnapshot expected, actual;
    ASSERT_TRUE(rt.capture_propset_fields(bindings, selections, expected, error)) << error;
    auto desired = expected;
    desired.integers[5] = 17;
    desired.integers[7] = 4;
    desired.integers.back() = 2;
    desired.reals[0] = 1.25f;
    ASSERT_TRUE(rt.apply_propset_fields(bindings, expected, desired, error)) << error;
    ASSERT_TRUE(rt.capture_propset_fields(bindings, selections, actual, error)) << error;
    expect_snapshot(actual, desired);
    ASSERT_TRUE(rt.apply_propset_fields(bindings, desired, expected, error)) << error;
    ASSERT_TRUE(rt.capture_propset_fields(bindings, selections, actual, error)) << error;
    expect_snapshot(actual, expected);
}

} // namespace

TEST_F(PropsetEdits, RecordCollectionsCaptureReflectedMixedValuesWithoutMutation)
{
    auto& rt = kernel::runtime();
    Runtime::ScopedRoots roots{rt};
    const auto record_type = rt.type_id("propset_edit_test.propsets.MixedRecord", false);
    const auto* definition = rt.get_struct_def(record_type);
    ASSERT_NE(definition, nullptr);
    auto record = Value::make_heap(rt.alloc_struct(record_type), record_type);
    roots.add(record);
    const auto set = [&](std::string_view name, Value value) {
        const auto index = definition->field_index(name);
        value.type_id = definition->fields[index].type_id;
        return rt.write_struct_value_field(record, definition, index, value);
    };
    ASSERT_TRUE(set("key", Value::make_int(42)));
    ASSERT_TRUE(set("weight", Value::make_float(1.25f)));
    ASSERT_TRUE(set("active", Value::make_bool(true)));
    auto resource = nw::smalls::detail::make_value(&rt, Resref{"custom_asset"});
    roots.add(resource);
    ASSERT_TRUE(set("resource", resource));
    array("mixed", {record});
    PropsetRecordBindings records;
    const std::array requests{PropsetFieldRequest{schema, field("records")}, PropsetFieldRequest{schema, field("mixed")}};
    ASSERT_TRUE(rt.describe_propset_records(requests, records, error)) << error;
    ASSERT_EQ(records.fields().size(), 2u);
    EXPECT_EQ(records.fields()[0].layout.schema, "propset_edit_test.propsets.Pair");
    ASSERT_EQ(records.fields()[1].layout.columns.size(), 5u);
    EXPECT_EQ(records.fields()[1].layout.columns[0].declared_type, "propset_edit_test.propsets.Sigil");
    EXPECT_EQ(records.fields()[1].layout.columns[3].type, DataValueType::resref);
    EXPECT_EQ(records.fields()[1].layout.columns[4].extent, 2u);
    const std::array selected{PropsetFieldSelection{owner, 0, 0, 128}, PropsetFieldSelection{owner, 1, 0, 128}};
    std::array<RecordPage, 2> pages;
    clean();
    const auto allocations = rt.heap_.alloc_count();
    const auto dirty = header(owner)->dirty_bits;
    const auto flags = header(owner)->flags;
    ASSERT_TRUE(rt.capture_propset_records(records, selected, pages, error)) << error;
    EXPECT_EQ(rt.heap_.alloc_count(), allocations);
    EXPECT_EQ(header(owner)->dirty_bits, dirty);
    EXPECT_EQ(header(owner)->flags, flags);
    EXPECT_EQ(pages[0].total, 0u);
    EXPECT_EQ(pages[1].total, 1u);
    EXPECT_EQ(pages[1].integers, (std::vector<int32_t>{42}));
    EXPECT_EQ(pages[1].reals, (std::vector<float>{1.25f}));
    EXPECT_EQ(pages[1].booleans, (std::vector<uint8_t>{1, 0, 0}));
    EXPECT_EQ(pages[1].strings, (std::vector<std::string>{"custom_asset"}));
    const auto saved = pages;
    auto invalid = selected;
    invalid[1].first = 2;
    EXPECT_FALSE(rt.capture_propset_records(records, invalid, pages, error));
    EXPECT_EQ(pages, saved);
    invalid[1] = invalid[0];
    EXPECT_FALSE(rt.capture_propset_records(records, invalid, pages, error));
    EXPECT_EQ(pages, saved);
    kernel::objects().destroy(owner);
    EXPECT_EQ(pages, saved);
    EXPECT_FALSE(rt.capture_propset_records(records, selected, pages, error));
    EXPECT_EQ(pages, saved);
}

TEST_F(PropsetEdits, RecordCollectionsRejectUnsupportedBindingsAndPreserveOutput)
{
    auto& rt = kernel::runtime();
    PropsetRecordBindings records;
    const PropsetFieldRequest valid{schema, field("records")};
    ASSERT_TRUE(rt.describe_propset_records({&valid, 1}, records, error)) << error;
    const auto generation = records.generation();
    const auto layout = records.fields()[0].layout;
    for (auto name : {"managed", "nested", "charge", "history"}) {
        const std::array requests{valid, PropsetFieldRequest{schema, field(name)}};
        EXPECT_FALSE(rt.describe_propset_records(requests, records, error)) << name;
        EXPECT_EQ(records.generation(), generation);
        ASSERT_EQ(records.fields().size(), 1u);
        EXPECT_EQ(records.fields()[0].layout, layout);
    }
    const std::array duplicate{valid, valid};
    EXPECT_FALSE(rt.describe_propset_records(duplicate, records, error));
    PropsetRecordBindings unbound;
    const PropsetFieldSelection selection{owner, 0, 0, 1};
    RecordPage page;
    page.schema = "preserved";
    EXPECT_FALSE(rt.capture_propset_records(unbound, {&selection, 1}, {&page, 1}, error));
    EXPECT_EQ(page.schema, "preserved");
    EXPECT_FALSE(rt.capture_propset_records(records, {&selection, 1}, {}, error));
    EXPECT_EQ(page.schema, "preserved");
}

TEST_F(PropsetEdits, RecordArraysPublishAtomicallyAndPreserveAliases)
{
    auto& rt = kernel::runtime();
    PropsetRecordBindings records;
    const PropsetFieldRequest request{schema, field("mixed")};
    ASSERT_TRUE(rt.describe_propset_records({&request, 1}, records, error)) << error;
    const PropsetFieldSelection selection{owner, 0, 0, 128};
    RecordPage empty;
    ASSERT_TRUE(rt.capture_propset_records(records, {&selection, 1}, {&empty, 1}, error)) << error;
    auto desired = empty;
    desired.count = desired.total = 2;
    desired.columns[4].offset = 2;
    desired.integers = {11, -7};
    desired.reals = {1.25f, -0.0f};
    desired.booleans = {1, 0, 0, 1, 1, 0};
    desired.strings = {"first_asset", "second_asset"};
    const auto& field_def = rt.get_struct_def(schema)->fields[field("mixed")];
    const auto value = rt.read_value_field_at_offset(source(owner), field_def.offset, field_def.type_id);
    auto* alias = rt.resolve_array(value);
    ASSERT_NE(alias, nullptr);
    const auto second = kernel::objects().make<Creature>()->handle();
    owners.push_back(second);
    std::array<PropsetRecordAssignment, 2> edits{{{owner, 0, empty, desired}, {second, 0, empty, desired}}};
    clean();
    PreparedPropsetArrays prepared;
    ASSERT_TRUE(rt.prepare_propset_record_arrays(records, std::span{edits}.first(1), prepared, error)) << error;
    EXPECT_EQ(alias->size(), 0u);
    EXPECT_EQ(header(owner)->dirty_bits, 0u);
    edits[1].desired.reals[1] = std::numeric_limits<float>::infinity();
    EXPECT_FALSE(rt.prepare_propset_record_arrays(records, edits, prepared, error));
    EXPECT_TRUE(prepared.ready());
    EXPECT_EQ(alias->size(), 0u);
    EXPECT_EQ(header(owner)->dirty_bits, 0u);
    EXPECT_EQ(header(second)->dirty_bits, 0u);
    const auto allocations = rt.heap_.alloc_count();
    ASSERT_TRUE(rt.publish_propset_arrays(std::move(prepared)));
    EXPECT_EQ(rt.heap_.alloc_count(), allocations);
    EXPECT_FALSE(rt.publish_propset_arrays(std::move(prepared)));
    EXPECT_EQ(rt.resolve_array(value), alias);
    EXPECT_EQ(alias->size(), 2u);
    RecordPage received;
    ASSERT_TRUE(rt.capture_propset_records(records, {&selection, 1}, {&received, 1}, error)) << error;
    EXPECT_EQ(received, desired);
    EXPECT_EQ(std::bit_cast<uint32_t>(received.reals[1]), std::bit_cast<uint32_t>(-0.0f));
    FieldEditFailure failure = FieldEditFailure::none;
    EXPECT_FALSE(rt.prepare_propset_record_arrays(records, std::span{edits}.first(1), prepared, error, &failure));
    EXPECT_EQ(failure, FieldEditFailure::value_changed);
    EXPECT_EQ(alias->size(), 2u);
    edits[0].expected = desired;
    // Padding is not an authored value and must not cause a CAS conflict.
    const auto* record_def = rt.get_struct_def(records.fields()[0].record_type);
    const auto padding_first = record_def->fields[2].offset + sizeof(bool);
    const auto padding_end = record_def->fields[3].offset;
    ASSERT_GT(padding_end, padding_first);
    auto* bytes = const_cast<uint8_t*>(static_cast<const uint8_t*>(alias->element_data(0)));
    std::fill(bytes + padding_first, bytes + padding_end, uint8_t{0x7f});
    clean();
    ASSERT_TRUE(rt.prepare_propset_record_arrays(records, std::span{edits}.first(1), prepared, error)) << error;
    ASSERT_TRUE(rt.publish_propset_arrays(std::move(prepared)));
    EXPECT_EQ(header(owner)->dirty_bits, 0u);
    edits[1].desired = desired;
    ASSERT_TRUE(rt.prepare_propset_record_arrays(records, edits, prepared, error)) << error;
    ASSERT_TRUE(rt.publish_propset_arrays(std::move(prepared)));
    EXPECT_EQ(header(owner)->dirty_bits, 0u);
    EXPECT_NE(header(second)->dirty_bits, 0u);
    const PropsetFieldSelection second_selection{second, 0, 0, 128};
    ASSERT_TRUE(rt.capture_propset_records(records, {&second_selection, 1}, {&received, 1}, error)) << error;
    EXPECT_EQ(received, desired);
    edits[0].desired = empty;
    ASSERT_TRUE(rt.prepare_propset_record_arrays(records, std::span{edits}.first(1), prepared, error)) << error;
    auto moved = std::move(prepared);
    EXPECT_FALSE(prepared.ready());
    ASSERT_TRUE(rt.publish_propset_arrays(std::move(moved)));
    EXPECT_EQ(rt.resolve_array(value), alias);
    EXPECT_EQ(alias->size(), 0u);
    ASSERT_TRUE(rt.capture_propset_records(records, {&selection, 1}, {&received, 1}, error)) << error;
    EXPECT_EQ(received, empty);
}

TEST_F(PropsetEdits, RecordArraysRejectMalformedColumnsValuesAndDuplicates)
{
    auto& rt = kernel::runtime();
    PropsetRecordBindings records;
    const PropsetFieldRequest request{schema, field("mixed")};
    ASSERT_TRUE(rt.describe_propset_records({&request, 1}, records, error)) << error;
    const PropsetFieldSelection selection{owner, 0, 0, 128};
    RecordPage empty;
    ASSERT_TRUE(rt.capture_propset_records(records, {&selection, 1}, {&empty, 1}, error)) << error;
    auto desired = empty;
    desired.count = desired.total = 1;
    desired.columns[4].offset = 1;
    desired.integers = {1};
    desired.reals = {1.0f};
    desired.booleans = {1, 0, 1};
    desired.strings = {"asset"};
    const PropsetRecordAssignment valid{owner, 0, empty, desired};
    for (int mode = 0; mode < 9; ++mode) {
        SCOPED_TRACE(mode);
        auto invalid = valid;
        if (mode == 0) { invalid.desired.booleans[0] = 2; }
        if (mode == 1) { invalid.desired.strings[0] = "ASSET"; }
        if (mode == 2) { invalid.desired.strings[0] = std::string("bad\0asset", 9); }
        if (mode == 3) { invalid.desired.columns[4].offset = 0; }
        if (mode == 4) { invalid.desired.first = 1; }
        if (mode == 5) { invalid.desired.integers.push_back(5); }
        if (mode == 6) { invalid.desired.columns[0].name = "unknown"; }
        if (mode == 7) { invalid.desired.reals[0] = std::numeric_limits<float>::quiet_NaN(); }
        if (mode == 8) { invalid.desired.strings[0] = std::string(Resref::maximum_size + 1, 'a'); }
        PreparedPropsetArrays prepared;
        EXPECT_FALSE(rt.prepare_propset_record_arrays(records, {&invalid, 1}, prepared, error));
        EXPECT_FALSE(prepared.ready());
        RecordPage received;
        ASSERT_TRUE(rt.capture_propset_records(records, {&selection, 1}, {&received, 1}, error)) << error;
        EXPECT_EQ(received, empty);
    }
    const std::array duplicate{valid, valid};
    PreparedPropsetArrays prepared;
    EXPECT_FALSE(rt.prepare_propset_record_arrays(records, duplicate, prepared, error));
    ASSERT_TRUE(rt.prepare_propset_record_arrays(records, {&valid, 1}, prepared, error)) << error;
    kernel::services().shutdown();
    ASSERT_NO_THROW(kernel::services().start());
    EXPECT_FALSE(kernel::runtime().publish_propset_arrays(std::move(prepared)));
}
