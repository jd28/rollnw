#include "test_kernel_restore.hpp"

#include <nw/kernel/Kernel.hpp>
#include <nw/objects/Creature.hpp>
#include <nw/objects/Item.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/server/propset_assignments.hpp>
#include <nw/smalls/PropsetPool.hpp>
#include <nw/smalls/Smalls.hpp>
#include <nw/smalls/runtime.hpp>
#include <nw/util/platform.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <tuple>
#include <type_traits>
#include <utility>

namespace {
using namespace nw;
using namespace nw::smalls;
using namespace nw::server;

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
from core.types import { ResRef };
type Sigil(int);
[[propset(Creature)]]
type Resonance {
    charge: int; sigil: Sigil; awake: bool; phase: float;
    bands: int[3]; waves: float[2]; switches: bool[2];
    cells: int[1024]; history: array!(int); secret: int; resources: array!(ResRef);
};
[[propset]]
type Optional { value: int; };
)";
constexpr std::string_view schema_name = "assignment_test.propsets.Resonance";

void expect_values(const PropsetAssignmentValues& actual, const PropsetAssignmentValues& expected)
{
    EXPECT_EQ(actual.integers, expected.integers);
    EXPECT_EQ(actual.booleans, expected.booleans);
    EXPECT_EQ(actual.resources, expected.resources);
    ASSERT_EQ(actual.reals.size(), expected.reals.size());
    for (size_t i = 0; i < actual.reals.size(); ++i) {
        EXPECT_EQ(std::bit_cast<uint32_t>(actual.reals[i]), std::bit_cast<uint32_t>(expected.reals[i])) << i;
    }
}

void expect_batch(const PropsetAssignmentBatch& actual, const PropsetAssignmentBatch& expected)
{
    EXPECT_EQ(actual.world, expected.world);
    EXPECT_EQ(actual.generation, expected.generation);
    EXPECT_EQ(actual.fields, expected.fields);
    EXPECT_EQ(actual.versions, expected.versions);
    EXPECT_EQ(actual.elements, expected.elements);
    expect_values(actual.expected, expected.expected);
    expect_values(actual.desired, expected.desired);
}

void expect_effects(const PropsetAssignmentEffects& actual, const PropsetAssignmentEffects& expected)
{
    EXPECT_EQ(actual.world, expected.world);
    EXPECT_EQ(actual.generation, expected.generation);
    EXPECT_EQ(actual.fields, expected.fields);
    expect_values(actual.before, expected.before);
    expect_values(actual.after, expected.after);
}

class PropsetAssignments : public ::testing::Test {
protected:
    std::filesystem::path stdlib_root = nw::create_unique_tmp_path();
    std::filesystem::path package = stdlib_root / "assignment_test";
    ConfigOptions original;
    TypeID schema;
    ObjectHandle owner;
    std::vector<ObjectHandle> owners;
    PropsetBindings bindings;
    PropsetVersions versions;
    std::vector<PropsetRequestedField> grants;
    PropsetAssignmentEffects effects;
    std::string error;

    void SetUp() override
    {
        nw::test::defer_game_services_restore();
        original = kernel::config().options();
        kernel::services().shutdown();
        std::filesystem::copy("stdlib/core", stdlib_root / "core", std::filesystem::copy_options::recursive);
        std::filesystem::create_directories(package / "data_specs");
        std::ofstream{package / "resources.json"} << "[]";
        std::ofstream{package / "package.json"} << R"({"name":"assignment-test","version":"1.0.0"})";
        std::ofstream{package / "propsets.smalls"} << schemas;
        std::ofstream{package / "combat.smalls"} << combat;
        std::ofstream{package / "profile.smalls"} << R"(
fn init(): bool { return true; }
fn object_instantiated(_obj: object) {}
fn match_qualifier(_obj: object, _type: int, _subtype: int, _match: int, _value: int): bool { return true; }
)";
        ConfigOptions options;
        options.profile = "assignment_test";
        options.stdlib_path = stdlib_root;
        options.include_install = options.include_user = false;
        kernel::config().initialize(std::move(options));
        kernel::config().set_init_module("");
        ASSERT_NO_THROW(kernel::services().start());
        schema = kernel::runtime().type_id(schema_name, false);
        ASSERT_NE(schema, invalid_type_id);
        configure();
        owner = add_owner();
        effects.world = 777;
        effects.generation = 888;
    }
    void TearDown() override
    {
        kernel::services().shutdown();
        std::filesystem::remove_all(stdlib_root);
        kernel::config().initialize(original);
    }
    void configure(uint64_t world = 41, uint64_t generation = 5, int32_t minimum = INT32_MIN, int32_t maximum = INT32_MAX)
    {
        PropsetViewDefinition view{"state", {}};
        std::vector<PropsetAssignmentDefinition> assignments;
        for (const auto name : {"charge", "sigil", "awake", "phase", "bands", "waves", "switches", "cells", "history", "secret", "resources"}) {
            view.fields.push_back({std::string{schema_name}, name});
            if (std::string_view{name} != "secret") {
                const bool bounded = std::string_view{name} == "charge" || std::string_view{name} == "bands";
                assignments.push_back({std::string{schema_name}, name, bounded ? minimum : INT32_MIN, bounded ? maximum : INT32_MAX});
            }
        }
        view.fields.push_back({"assignment_test.propsets.Optional", "value"});
        assignments.push_back({"assignment_test.propsets.Optional", "value"});
        PropsetViewBindings compiled;
        ASSERT_TRUE(declare_propset_views(kernel::runtime(), world, generation, {&view, 1}, compiled, error, {}, assignments)) << error;
        bindings = compiled.fields();
    }
    PropsetGrantedField target(ObjectHandle object, std::string_view field, std::string_view type = schema_name) const
    {
        const auto& manifest_schemas = bindings.manifest().schemas;
        const auto found = std::ranges::find(manifest_schemas, type, &PropsetSchema::name);
        if (found != manifest_schemas.end()) {
            const auto member = std::ranges::find(found->fields, field, &PropsetSchemaField::name);
            if (member != found->fields.end()) {
                return {object, static_cast<uint32_t>(found - manifest_schemas.begin() + 1), static_cast<uint32_t>(member - found->fields.begin() + 1)};
            }
        }
        ADD_FAILURE() << "Missing fixture field " << type << "." << field;
        return {ObjectHandle{}, 0, 0};
    }
    PropsetRequestedField select(std::string_view field, uint32_t first = 0, uint32_t count = 1) const
    {
        return {target(owner, field), first, count};
    }
    ObjectHandle add_owner()
    {
        const auto object = kernel::objects().make<Creature>()->handle();
        owners.push_back(object);
        const auto& manifest_schemas = bindings.manifest().schemas;
        for (uint32_t s = 0; s < manifest_schemas.size(); ++s) {
            if (manifest_schemas[s].name != schema_name) { continue; }
            for (uint32_t f = 0; f < manifest_schemas[s].fields.size(); ++f) {
                const auto& field = manifest_schemas[s].fields[f];
                if (bindings.assignment_allowed(s + 1, f + 1) && field.shape != PropsetFieldShape::dynamic_array) {
                    grants.push_back({{object, s + 1, f + 1}, 0, field.extent});
                }
            }
        }
        std::ranges::sort(grants, {}, [](const auto& row) { return std::tie(row.target, row.first); });
        return object;
    }
    void initialize(std::span<const PropsetSlotVersion> seeds = {})
    {
        ASSERT_TRUE(bind_propset_versions(kernel::runtime(), bindings, seeds, versions, error)) << error;
    }
    PropsetAssignmentBatch capture(std::span<const PropsetRequestedField> selections)
    {
        PropsetAssignmentBatch batch;
        EXPECT_TRUE(capture_propset_assignments(kernel::runtime(), bindings, grants, versions, selections, batch, error)) << error;
        return batch;
    }
    bool apply(const PropsetAssignmentBatch& batch)
    {
        return apply_propset_assignments(kernel::runtime(), bindings, grants, versions, batch, effects, error);
    }
    std::vector<PropsetSlotVersion> counters() const { return {versions.rows().begin(), versions.rows().end()}; }
    uint64_t counter(PropsetGrantedField field, uint32_t element = 0) const
    {
        for (const auto& row : versions.rows()) {
            if (row.target == field && row.element == element) { return row.version; }
        }
        return 1;
    }
    void write(std::string_view name, Value value, uint32_t index = 0)
    {
        auto& rt = kernel::runtime();
        const auto* def = rt.get_struct_def(schema);
        const auto& member = def->fields[def->field_index(name)];
        auto type = member.type_id;
        if (rt.get_type(type)->type_kind == TK_fixed_array) { type = rt.get_type(type)->type_params[0].as<TypeID>(); }
        value.type_id = type;
        const auto ref = rt.find_propset_ref(schema, owner);
        ASSERT_TRUE(rt.write_value_field_at_offset(ref, member.offset + index * rt.get_type(type)->size, type, value));
    }
    Value read(std::string_view name, uint32_t index = 0)
    {
        auto& rt = kernel::runtime();
        const auto* def = rt.get_struct_def(schema);
        const auto& member = def->fields[def->field_index(name)];
        auto type = member.type_id;
        if (rt.get_type(type)->type_kind == TK_fixed_array) { type = rt.get_type(type)->type_params[0].as<TypeID>(); }
        return rt.read_value_field_at_offset(rt.find_propset_ref(schema, owner), member.offset + index * rt.get_type(type)->size, type);
    }
    void clean()
    {
        for (const auto object : owners) {
            const auto ref = kernel::runtime().find_propset_ref(schema, object);
            ASSERT_EQ(ref.storage, ValueStorage::propset);
            ASSERT_NE(ref.data.propset_ptr, nullptr);
            auto* header = reinterpret_cast<PropsetHeader*>(ref.data.propset_ptr);
            header->dirty_bits = 0;
            header->flags &= ~PropsetHeader::HDR_AGGREGATE_DIRTY;
            header->flags |= PropsetHeader::HDR_IS_STATIC;
        }
    }
    std::vector<std::vector<uint8_t>> native() const
    {
        std::vector<std::vector<uint8_t>> result;
        auto& rt = kernel::runtime();
        for (const auto object : owners) {
            const auto* live = kernel::objects().get_object_base(object);
            if (!live || live->handle() != object) { continue; }
            const auto ref = rt.find_propset_ref(schema, object);
            if (ref.storage != ValueStorage::propset || !ref.data.propset_ptr) {
                ADD_FAILURE() << "Missing fixture propset " << object.to_ull();
                continue;
            }
            result.emplace_back(ref.data.propset_ptr, ref.data.propset_ptr + sizeof(PropsetHeader) + rt.get_struct_def(schema)->size);
        }
        return result;
    }
    void expect_rejected(const PropsetAssignmentBatch& batch)
    {
        const auto before = native();
        const auto slots = counters();
        const auto prior = effects;
        EXPECT_FALSE(apply(batch));
        EXPECT_FALSE(error.empty());
        EXPECT_EQ(native(), before);
        EXPECT_EQ(counters(), slots);
        expect_effects(effects, prior);
    }
};

TEST_F(PropsetAssignments, ProfileIntegerBoundsRejectWholeBatchesAndAllowRepair)
{
    configure(41, 5, 0, 1);
    initialize();
    // Existing source values may be outside the authored domain. Capture them
    // exactly so the user can repair them without weakening desired validation.
    write("charge", Value::make_int(99));
    const std::array selections{select("bands", 0, 3), select("charge")};
    auto batch = capture(selections);
    ASSERT_EQ(batch.desired.integers.size(), 4u);
    EXPECT_EQ(batch.expected.integers.back(), 99);
    batch.desired.integers = {0, 1, 0, 1};
    for (const auto invalid : {INT32_MIN, -1, 2, INT32_MAX}) {
        auto bad = batch;
        bad.desired.integers[1] = invalid;
        expect_rejected(bad);
        EXPECT_NE(error.find("profile assignment bounds"), error.npos);
        EXPECT_NE(error.find("desired=" + std::to_string(invalid)), error.npos);
    }
    ASSERT_TRUE(apply(batch)) << error;
    EXPECT_EQ(read("bands", 1).data.ival, 1);
    EXPECT_EQ(read("charge").data.ival, 1);
    // Undo cannot restore a value that the profile now forbids.
    PropsetAssignmentBatch inverse;
    ASSERT_TRUE(reverse_propset_assignments(bindings, effects, inverse, error)) << error;
    expect_rejected(inverse);
    auto endpoints = capture(selections);
    endpoints.desired.integers = {1, 0, 1, 0};
    ASSERT_TRUE(apply(endpoints)) << error;
    auto sparse = capture(selections);
    sparse.elements = {0, 1, 2, 0};
    sparse.desired.integers[2] = 2;
    expect_rejected(sparse);
}

TEST_F(PropsetAssignments, NativeExpectedValueConflictsForContiguousAndIndexedSelections)
{
    initialize();
    const auto selected = select("charge");
    auto batch = capture({&selected, 1});
    ASSERT_EQ(batch.expected.integers.size(), 1u);
    batch.expected.integers[0] = 12345;
    batch.desired.integers[0] = 54321;
    const auto before = native();
    for (bool indexed : {false, true}) {
        batch.elements = indexed ? std::vector<uint32_t>{0} : std::vector<uint32_t>{};
        PreparedPropsetAssignments prepared;
        AdmissionFailure failure = AdmissionFailure::none;
        EXPECT_FALSE(prepare_propset_assignments(kernel::runtime(), bindings, grants, versions, batch, prepared, error, &failure));
        EXPECT_EQ(failure, AdmissionFailure::conflict);
        EXPECT_FALSE(prepared.ready());
        EXPECT_EQ(native(), before);
        EXPECT_EQ(counter(selected.target), 1);
    }
}

TEST_F(PropsetAssignments, MissingNativeOwnerReportsConflictWithoutPublishing)
{
    initialize();
    const auto selected = select("charge");
    auto batch = capture({&selected, 1});
    batch.desired.integers = {42};
    kernel::objects().destroy(owner);
    PreparedPropsetAssignments prepared;
    AdmissionFailure failure = AdmissionFailure::none;
    EXPECT_FALSE(prepare_propset_assignments(kernel::runtime(), bindings, grants, versions, batch, prepared, error, &failure));
    EXPECT_EQ(failure, AdmissionFailure::conflict);
    EXPECT_FALSE(prepared.ready());
    EXPECT_TRUE(versions.rows().empty());
}

TEST_F(PropsetAssignments, PreparedEffectsOwnInputsWithoutPublishingValuesCountersOrDirtyFlags)
{
    static_assert(!std::is_copy_constructible_v<PreparedPropsetAssignments>);
    static_assert(std::is_nothrow_move_constructible_v<PreparedPropsetAssignments>);
    static_assert(std::is_nothrow_move_assignable_v<PreparedPropsetAssignments>);
    RecordProperty("prepared_assignment_bytes", static_cast<int>(sizeof(PreparedPropsetAssignments)));
    const PropsetSlotVersion seed{target(owner, "charge"), 0, 5};
    initialize({&seed, 1});
    const std::array selected{select("charge"), select("phase"), select("awake"), select("bands", 0, 3)};
    clean();
    const auto before = native();
    const auto slots = counters();
    const auto previous_output = effects;
    PropsetAssignmentEffects expected_effects;
    expected_effects.world = 41;
    expected_effects.generation = 5;
    expected_effects.fields = {{selected[0].target, 0, PropsetPrimitive::integer, 0, 5, 6},
        {selected[1].target, 0, PropsetPrimitive::real, 0, 1, 2},
        {selected[2].target, 0, PropsetPrimitive::boolean, 0, 1, 2},
        {selected[3].target, 2, PropsetPrimitive::integer, 1, 1, 2}};
    expected_effects.before = {{0, 0}, {0.0f}, {0}};
    expected_effects.after = {{17, 23}, {-0.0f}, {1}};
    PropsetAssignmentValues desired{{17, 0, 0, 23}, {-0.0f}, {1}};
    PreparedPropsetAssignments prepared;
    {
        auto batch = capture(selected);
        batch.desired = desired;
        error = "old error";
        ASSERT_TRUE(prepare_propset_assignments(kernel::runtime(), bindings, grants, versions, batch, prepared, error)) << error;
        EXPECT_TRUE(error.empty());
        EXPECT_TRUE(prepared.ready());
        expect_effects(prepared.effects(), expected_effects);
        EXPECT_EQ(native(), before);
        EXPECT_EQ(counters(), slots);
        expect_effects(effects, previous_output);
        batch.expected = {};
        batch.desired.integers.assign(100, -99);
        batch.fields.clear();
        batch.versions.clear();
    }
    ASSERT_TRUE(publish_propset_assignments(kernel::runtime(), versions, std::move(prepared), effects));
    EXPECT_FALSE(prepared.ready());
    expect_effects(effects, expected_effects);
    expect_values(capture(selected).expected, desired);
    EXPECT_EQ(counter(selected[0].target), 6);
    EXPECT_EQ(counter(selected[1].target), 2);
    EXPECT_EQ(counter(selected[2].target), 2);
    EXPECT_EQ(counter(selected[3].target, 1), 1);
    EXPECT_EQ(counter(selected[3].target, 2), 2);
    EXPECT_EQ(versions.rows().size(), 4);
    const auto* def = kernel::runtime().get_struct_def(schema);
    const auto ref = kernel::runtime().find_propset_ref(schema, owner);
    const auto* header = reinterpret_cast<PropsetHeader*>(ref.data.propset_ptr);
    EXPECT_EQ(header->dirty_bits, (uint64_t{1} << def->field_index("charge")) | (uint64_t{1} << def->field_index("phase")) | (uint64_t{1} << def->field_index("awake")) | (uint64_t{1} << def->field_index("bands")));
    EXPECT_TRUE(header->aggregate_dirty());
    EXPECT_FALSE(header->flags & PropsetHeader::HDR_IS_STATIC);
}

TEST_F(PropsetAssignments, PreparedMovesWrongTableAndDiscardPreserveReadinessAndState)
{
    initialize();
    PropsetVersions other;
    ASSERT_TRUE(bind_propset_versions(kernel::runtime(), bindings, {}, other, error)) << error;
    const auto selected = select("charge");
    auto batch = capture({&selected, 1});
    batch.desired.integers = {19};
    clean();
    const auto before = native();
    const auto previous_output = effects;
    PreparedPropsetAssignments empty;
    EXPECT_FALSE(publish_propset_assignments(kernel::runtime(), versions, std::move(empty), effects));
    expect_effects(effects, previous_output);
    {
        PreparedPropsetAssignments discarded;
        ASSERT_TRUE(prepare_propset_assignments(kernel::runtime(), bindings, grants, versions, batch, discarded, error)) << error;
        EXPECT_TRUE(discarded.ready());
    }
    EXPECT_EQ(native(), before);
    EXPECT_TRUE(versions.rows().empty());
    expect_effects(effects, previous_output);
    PreparedPropsetAssignments first;
    ASSERT_TRUE(prepare_propset_assignments(kernel::runtime(), bindings, grants, versions, batch, first, error)) << error;
    const auto planned = first.effects();
    PreparedPropsetAssignments second{std::move(first)};
    EXPECT_FALSE(first.ready());
    EXPECT_TRUE(second.ready());
    PreparedPropsetAssignments third;
    third = std::move(second);
    EXPECT_FALSE(second.ready());
    auto& same = third;
    third = std::move(same);
    EXPECT_TRUE(third.ready());
    expect_effects(third.effects(), planned);
    EXPECT_FALSE(publish_propset_assignments(kernel::runtime(), versions, std::move(first), effects));
    EXPECT_FALSE(publish_propset_assignments(kernel::runtime(), versions, std::move(second), effects));
    EXPECT_FALSE(publish_propset_assignments(kernel::runtime(), other, std::move(third), effects));
    EXPECT_TRUE(third.ready());
    expect_effects(third.effects(), planned);
    EXPECT_TRUE(other.rows().empty());
    EXPECT_TRUE(versions.rows().empty());
    EXPECT_EQ(native(), before);
    expect_effects(effects, previous_output);
    ASSERT_TRUE(publish_propset_assignments(kernel::runtime(), versions, std::move(third), effects));
    EXPECT_FALSE(third.ready());
    expect_effects(effects, planned);
    const auto published = native();
    const auto published_slots = counters();
    EXPECT_FALSE(publish_propset_assignments(kernel::runtime(), versions, std::move(third), effects));
    EXPECT_EQ(native(), published);
    EXPECT_EQ(counters(), published_slots);
    expect_effects(effects, planned);
}

TEST_F(PropsetAssignments, FailedReplacementPreparationKeepsOriginalEffectsAndReservedPublication)
{
    const PropsetSlotVersion seed{target(owner, "charge"), 0, 3};
    initialize({&seed, 1});
    const std::array selected{select("charge"), select("bands", 2)};
    auto batch = capture(selected);
    batch.desired.integers = {11, 22};
    const std::array expanded{selected[0], selected[1], select("cells", 0, 32)};
    auto invalid = capture(expanded);
    std::fill(invalid.desired.integers.begin(), invalid.desired.integers.end(), 99);
    invalid.expected.integers[1] = 7; // Reject during native preparation, after counter reservation.
    clean();
    const auto before = native();
    const auto slots = counters();
    const auto previous_output = effects;
    PreparedPropsetAssignments prepared;
    ASSERT_TRUE(prepare_propset_assignments(kernel::runtime(), bindings, grants, versions, batch, prepared, error)) << error;
    const auto planned = prepared.effects();
    EXPECT_FALSE(prepare_propset_assignments(kernel::runtime(), bindings, grants, versions, invalid, prepared, error));
    EXPECT_FALSE(error.empty());
    EXPECT_TRUE(prepared.ready());
    expect_effects(prepared.effects(), planned);
    EXPECT_EQ(native(), before);
    EXPECT_EQ(counters(), slots);
    expect_effects(effects, previous_output);
    ASSERT_TRUE(publish_propset_assignments(kernel::runtime(), versions, std::move(prepared), effects));
    expect_effects(effects, planned);
    EXPECT_EQ(capture(selected).expected.integers, batch.desired.integers);
    EXPECT_EQ(counter(selected[0].target), 4);
    EXPECT_EQ(counter(selected[1].target, 2), 2);
    EXPECT_EQ(counter(expanded[2].target), 1);
    EXPECT_EQ(versions.rows().size(), 2);
    auto current = capture(selected);
    auto replacement = current;
    replacement.desired.integers = {31, 32};
    ASSERT_TRUE(prepare_propset_assignments(kernel::runtime(), bindings, grants, versions, current, prepared, error)) << error;
    ASSERT_TRUE(prepare_propset_assignments(kernel::runtime(), bindings, grants, versions, replacement, prepared, error)) << error;
    ASSERT_TRUE(publish_propset_assignments(kernel::runtime(), versions, std::move(prepared), effects));
    EXPECT_EQ(capture(selected).expected.integers, replacement.desired.integers);
    EXPECT_EQ(counter(selected[0].target), 5);
    EXPECT_EQ(counter(selected[1].target, 2), 3);
}

TEST_F(PropsetAssignments, PreparedEmptyAndSaturatedNoopsPublishExactlyOnce)
{
    const auto selected = select("charge");
    const PropsetSlotVersion seed{selected.target, 0, INT64_MAX};
    initialize({&seed, 1});
    const std::array batches{capture({&selected, 1}), capture({})};
    clean();
    const auto before = native();
    const auto slots = counters();
    PreparedPropsetAssignments prepared;
    for (const auto& batch : batches) {
        ASSERT_TRUE(prepare_propset_assignments(kernel::runtime(), bindings, grants, versions, batch, prepared, error)) << error;
        EXPECT_TRUE(prepared.ready());
        EXPECT_TRUE(prepared.effects().fields.empty());
        EXPECT_EQ(native(), before);
        EXPECT_EQ(counters(), slots);
        ASSERT_TRUE(publish_propset_assignments(kernel::runtime(), versions, std::move(prepared), effects));
        EXPECT_FALSE(prepared.ready());
        EXPECT_TRUE(effects.fields.empty());
        EXPECT_EQ(effects.world, 41);
        const auto prior_output = effects;
        EXPECT_FALSE(publish_propset_assignments(kernel::runtime(), versions, std::move(prepared), effects));
        expect_effects(effects, prior_output);
        EXPECT_EQ(native(), before);
        EXPECT_EQ(counters(), slots);
    }
}

TEST_F(PropsetAssignments, NewLiveRuntimeRejectsPreparedAssignmentWithoutDereferencingOldStorage)
{
    initialize();
    const auto selected = select("charge");
    auto batch = capture({&selected, 1});
    batch.desired.integers = {17};
    PreparedPropsetAssignments prepared;
    ASSERT_TRUE(prepare_propset_assignments(kernel::runtime(), bindings, grants, versions, batch, prepared, error)) << error;
    const auto planned = prepared.effects();
    const auto previous_output = effects;
    const auto slots = counters();
    // Deliberate lifetime misuse checks the live receiver guard, not support
    // for service replacement inside the exclusive publication interval.
    kernel::services().shutdown();
    ASSERT_NO_THROW(kernel::services().start());
    schema = kernel::runtime().type_id(schema_name, false);
    owner = kernel::objects().make<Creature>()->handle();
    owners = {owner};
    const auto fresh = native();
    EXPECT_FALSE(publish_propset_assignments(kernel::runtime(), versions, std::move(prepared), effects));
    EXPECT_TRUE(prepared.ready());
    expect_effects(prepared.effects(), planned);
    expect_effects(effects, previous_output);
    EXPECT_EQ(native(), fresh);
    EXPECT_EQ(counters(), slots);
    prepared = PreparedPropsetAssignments{};
    EXPECT_FALSE(prepared.ready());
}

TEST_F(PropsetAssignments, CaptureAndEmptyNoopsOwnValuesWithoutMaterializingCounters)
{
    initialize();
    write("charge", Value::make_int(31));
    write("phase", Value::make_float(-0.0f));
    write("awake", Value::make_bool(true));
    clean();
    const auto before = native();
    const std::array selected{select("charge"), select("phase"), select("awake"), select("bands", 1, 2)};
    auto batch = capture(selected);
    ASSERT_EQ(batch.fields.size(), selected.size());
    EXPECT_EQ(batch.world, 41);
    EXPECT_EQ(batch.generation, 5);
    EXPECT_EQ(batch.expected.integers, (std::vector<int32_t>{31, 0, 0}));
    EXPECT_EQ(batch.expected.booleans, (std::vector<uint8_t>{1}));
    ASSERT_EQ(batch.expected.reals.size(), 1);
    EXPECT_EQ(std::bit_cast<uint32_t>(batch.expected.reals[0]), 0x80000000u);
    expect_values(batch.expected, batch.desired);
    EXPECT_EQ(batch.versions, (std::vector<uint64_t>{1, 1, 1, 1, 1}));
    EXPECT_TRUE(versions.rows().empty());
    ASSERT_TRUE(apply(batch)) << error;
    EXPECT_TRUE(effects.fields.empty());
    EXPECT_TRUE(versions.rows().empty());
    EXPECT_EQ(native(), before);
    const auto empty = capture({});
    EXPECT_TRUE(empty.fields.empty());
    ASSERT_TRUE(apply(empty)) << error;
    EXPECT_TRUE(effects.fields.empty());
    EXPECT_EQ(native(), before);
    kernel::services().shutdown();
    EXPECT_EQ(batch.expected.integers, (std::vector<int32_t>{31, 0, 0}));
    EXPECT_EQ(std::bit_cast<uint32_t>(batch.expected.reals[0]), 0x80000000u);
}

TEST_F(PropsetAssignments, TwoAuthorsCanApplyDisjointFieldsAndFixedElementsFromTheSameCaptureTime)
{
    initialize();
    const std::array first{select("charge"), select("bands", 0)};
    const std::array second{select("sigil"), select("bands", 2)};
    auto a = capture(first);
    auto b = capture(second);
    ASSERT_EQ(a.expected.integers.size(), 2);
    ASSERT_EQ(b.expected.integers.size(), 2);
    a.desired.integers = {11, 12};
    b.desired.integers = {21, 22};
    ASSERT_TRUE(apply(a)) << error;
    ASSERT_TRUE(apply(b)) << error;
    EXPECT_EQ(capture(first).expected.integers, a.desired.integers);
    EXPECT_EQ(capture(second).expected.integers, b.desired.integers);
    EXPECT_EQ(counter(target(owner, "charge")), 2);
    EXPECT_EQ(counter(target(owner, "sigil")), 2);
    EXPECT_EQ(counter(target(owner, "bands"), 0), 2);
    EXPECT_EQ(counter(target(owner, "bands"), 1), 1);
    EXPECT_EQ(counter(target(owner, "bands"), 2), 2);
    EXPECT_EQ(versions.rows().size(), 4);
}

TEST_F(PropsetAssignments, OverlapAndABACannotReuseEarlierVersionsEvenForNoops)
{
    initialize();
    const auto selected = select("charge");
    const auto original_batch = capture({&selected, 1});
    auto changed = original_batch;
    changed.desired.integers = {9};
    ASSERT_TRUE(apply(changed)) << error;
    expect_rejected(original_batch);
    auto reverse = capture({&selected, 1});
    reverse.desired = original_batch.expected;
    ASSERT_TRUE(apply(reverse)) << error;
    EXPECT_EQ(counter(selected.target), 3);
    EXPECT_EQ(capture({&selected, 1}).expected.integers, original_batch.expected.integers);
    expect_rejected(changed);
    expect_rejected(original_batch);
    auto current_noop = capture({&selected, 1});
    clean();
    const auto before = native();
    ASSERT_TRUE(apply(current_noop)) << error;
    EXPECT_TRUE(effects.fields.empty());
    EXPECT_EQ(counter(selected.target), 3);
    EXPECT_EQ(native(), before);
}

TEST_F(PropsetAssignments, SparseEffectsIncludeSignedZeroChangesAndExcludeUnchangedNeighbors)
{
    initialize();
    const std::array selected{select("phase"), select("bands", 0, 3), select("switches", 0, 2)};
    auto batch = capture(selected);
    ASSERT_EQ(batch.desired.reals.size(), 1);
    ASSERT_EQ(batch.desired.integers.size(), 3);
    ASSERT_EQ(batch.desired.booleans.size(), 2);
    batch.desired.reals[0] = -0.0f;
    batch.desired.integers[2] = 14;
    batch.desired.booleans[1] = 1;
    ASSERT_TRUE(apply(batch)) << error;
    ASSERT_EQ(effects.fields.size(), 3);
    EXPECT_EQ(effects.world, 41);
    EXPECT_EQ(effects.generation, 5);
    EXPECT_EQ(effects.before.integers, (std::vector<int32_t>{0}));
    EXPECT_EQ(effects.after.integers, (std::vector<int32_t>{14}));
    EXPECT_EQ(effects.before.booleans, (std::vector<uint8_t>{0}));
    EXPECT_EQ(effects.after.booleans, (std::vector<uint8_t>{1}));
    ASSERT_EQ(effects.before.reals.size(), 1);
    ASSERT_EQ(effects.after.reals.size(), 1);
    EXPECT_EQ(std::bit_cast<uint32_t>(effects.before.reals[0]), 0u);
    EXPECT_EQ(std::bit_cast<uint32_t>(effects.after.reals[0]), 0x80000000u);
    for (const auto& row : effects.fields) {
        EXPECT_EQ(row.before_version, 1);
        EXPECT_EQ(row.after_version, 2);
        EXPECT_EQ(row.offset, 0);
    }
    EXPECT_EQ(counter(target(owner, "bands"), 1), 1);
    EXPECT_EQ(counter(target(owner, "bands"), 2), 2);
    EXPECT_EQ(counter(target(owner, "switches"), 0), 1);
    EXPECT_EQ(counter(target(owner, "switches"), 1), 2);
    const auto saved_effects = effects;
    auto reverse = capture(selected);
    reverse.desired = batch.expected;
    ASSERT_TRUE(apply(reverse)) << error;
    EXPECT_EQ(counter(target(owner, "phase")), 3);
    EXPECT_EQ(counter(target(owner, "bands"), 2), 3);
    EXPECT_EQ(counter(target(owner, "switches"), 1), 3);
    kernel::services().shutdown();
    EXPECT_EQ(std::bit_cast<uint32_t>(saved_effects.after.reals[0]), 0x80000000u);
}

TEST_F(PropsetAssignments, SaturatedNoopsSucceedButAnyChangedSaturatedSlotRejectsAtomically)
{
    const auto phase = select("phase");
    const PropsetSlotVersion seed{phase.target, 0, INT64_MAX};
    initialize({&seed, 1});
    const std::array selected{select("charge"), phase};
    auto batch = capture(selected);
    ASSERT_EQ(batch.versions.size(), 2);
    EXPECT_EQ(batch.versions[1], INT64_MAX);
    clean();
    const auto before = native();
    ASSERT_TRUE(apply(batch)) << error;
    EXPECT_TRUE(effects.fields.empty());
    EXPECT_EQ(native(), before);
    batch.desired.integers = {8};
    batch.desired.reals = {-0.0f};
    expect_rejected(batch);
    PreparedPropsetAssignments prepared;
    AdmissionFailure failure = AdmissionFailure::none;
    EXPECT_FALSE(prepare_propset_assignments(kernel::runtime(), bindings, grants, versions, batch, prepared, error, &failure));
    EXPECT_EQ(failure, AdmissionFailure::capacity);
    batch.desired.reals = batch.expected.reals;
    ASSERT_TRUE(prepare_propset_assignments(kernel::runtime(), bindings, grants, versions, batch, prepared, error, &failure)) << error;
    EXPECT_EQ(failure, AdmissionFailure::none);
    ASSERT_TRUE(publish_propset_assignments(kernel::runtime(), versions, std::move(prepared), effects));
    ASSERT_EQ(effects.fields.size(), 1);
    EXPECT_EQ(effects.fields[0].target, target(owner, "charge"));
    EXPECT_EQ(counter(phase.target), INT64_MAX);
}

TEST_F(PropsetAssignments, SeedIngestionSortsAndRejectsInvalidRowsWithoutReplacingThePriorEpoch)
{
    const auto cells = target(owner, "cells");
    const std::array seeds{PropsetSlotVersion{cells, 8, 9}, PropsetSlotVersion{cells, 2, 3},
        PropsetSlotVersion{target(owner, "charge"), 0, INT64_MAX}};
    clean();
    const auto bytes = native();
    initialize(seeds);
    EXPECT_EQ(native(), bytes);
    EXPECT_TRUE(std::ranges::is_sorted(versions.rows(), {}, [](const auto& row) { return std::tie(row.target, row.element); }));
    const auto before = counters();
    const auto old_world = versions.world(), old_generation = versions.generation(), old_runtime = versions.runtime_generation();
    configure(41, 6);
    auto forged = owner;
    forged.type = ObjectType::item;
    const std::vector<std::vector<PropsetSlotVersion>> invalid{
        {{cells, 0, 0}}, {{cells, 0, 1}}, {{cells, 0, uint64_t{INT64_MAX} + 1}},
        {{cells, 0, 2}, {cells, 0, 3}}, {{cells, 1024, 2}},
        {{target(owner, "charge"), 1, 2}}, {{target(owner, "history"), 0, 2}},
        {{target(owner, "secret"), 0, 2}}, {{target(owner, "value", "assignment_test.propsets.Optional"), 0, 2}},
        {{{forged, cells.schema, cells.field}, 0, 2}}, {{{owner, 0, cells.field}, 0, 2}},
        {{{owner, cells.schema, UINT32_MAX}, 0, 2}}};
    for (const auto& rows : invalid) {
        EXPECT_FALSE(bind_propset_versions(kernel::runtime(), bindings, rows, versions, error));
        EXPECT_FALSE(error.empty());
        EXPECT_EQ(counters(), before);
        EXPECT_EQ(versions.world(), old_world);
        EXPECT_EQ(versions.generation(), old_generation);
        EXPECT_EQ(versions.runtime_generation(), old_runtime);
    }
    const std::vector<PropsetSlotVersion> too_many(propset_versions_limit + 1, seeds[0]);
    EXPECT_FALSE(bind_propset_versions(kernel::runtime(), bindings, too_many, versions, error));
    EXPECT_EQ(counters(), before);
    ASSERT_TRUE(bind_propset_versions(kernel::runtime(), bindings, {}, versions, error)) << error;
    EXPECT_TRUE(versions.rows().empty());
    EXPECT_EQ(versions.generation(), 6);
}

TEST_F(PropsetAssignments, ExactHostRangesCannotBeExpandedCombinedOrReplacedByReadGrants)
{
    initialize();
    const auto field = target(owner, "bands");
    grants = {{field, 1, 2}};
    const PropsetRequestedField within{field, 1, 2};
    auto batch = capture({&within, 1});
    const auto saved = batch;
    PreparedPropsetAssignments prepared;
    AdmissionFailure failure = AdmissionFailure::none;
    for (const auto request : {PropsetRequestedField{field, 0, 1}, {field, 2, 2}}) {
        EXPECT_FALSE(capture_propset_assignments(kernel::runtime(), bindings, grants, versions, {&request, 1}, batch, error));
        expect_batch(batch, saved);
    }
    grants = {{field, 0, 1}, {field, 1, 2}};
    const PropsetRequestedField across{field, 0, 3};
    EXPECT_FALSE(capture_propset_assignments(kernel::runtime(), bindings, grants, versions, {&across, 1}, batch, error));
    expect_batch(batch, saved);
    for (const auto& invalid : std::vector<std::vector<PropsetRequestedField>>{
             {{field, 1, 1}, {field, 0, 1}}, {{field, 0, 2}, {field, 1, 2}},
             {{field, 0, 1}, {field, 0, 1}}, {{field, 0, 0}}, {{field, 3, 1}}}) {
        EXPECT_FALSE(capture_propset_assignments(kernel::runtime(), bindings, invalid, versions, {&within, 1}, batch, error));
        expect_batch(batch, saved);
        EXPECT_FALSE(prepare_propset_assignments(kernel::runtime(), bindings, invalid, versions, saved, prepared, error, &failure));
        EXPECT_EQ(failure, AdmissionFailure::unavailable);
    }
    const std::vector<PropsetRequestedField> too_many(propset_grants_limit + 1, within);
    EXPECT_FALSE(capture_propset_assignments(kernel::runtime(), bindings, too_many, versions, {&within, 1}, batch, error));
    expect_batch(batch, saved);
    PropsetReadGrant read_grant;
    ASSERT_TRUE(grant_propset_fields(bindings, 0, {&field, 1}, read_grant, error)) << error;
    grants.clear();
    batch = saved;
    batch.desired.integers = {20, 30};
    expect_rejected(batch);
    EXPECT_FALSE(prepare_propset_assignments(kernel::runtime(), bindings, grants, versions, batch, prepared, error, &failure));
    EXPECT_EQ(failure, AdmissionFailure::rejected);
    EXPECT_FALSE(capture_propset_assignments(kernel::runtime(), bindings, grants, versions, {&within, 1}, batch, error));
    auto secret = select("secret");
    grants = {secret};
    EXPECT_FALSE(capture_propset_assignments(kernel::runtime(), bindings, grants, versions, {&secret, 1}, batch, error));
}

TEST_F(PropsetAssignments, MalformedPayloadsVersionsAndSelectionsPreserveAllState)
{
    initialize();
    const std::array selected{select("charge"), select("phase"), select("awake"), select("bands", 1, 2)};
    const auto initial = capture(selected);
    ASSERT_EQ(initial.fields.size(), 4);
    std::vector<PropsetAssignmentBatch> invalid;
    const auto mutate = [&](auto change) {
        auto batch = initial;
        batch.desired.integers = {10, 20, 30};
        batch.desired.reals = {2.5f};
        batch.desired.booleans = {1};
        change(batch);
        invalid.push_back(std::move(batch));
    };
    mutate([](auto& b) { b.versions.clear(); });
    mutate([](auto& b) { b.versions.push_back(1); });
    mutate([](auto& b) { b.versions[0] = 0; });
    mutate([](auto& b) { b.versions[0] = 2; });
    mutate([](auto& b) { b.versions[0] = uint64_t{INT64_MAX} + 1; });
    mutate([](auto& b) { b.expected.integers.pop_back(); });
    mutate([](auto& b) { b.desired.integers.push_back(0); });
    mutate([](auto& b) { b.expected.reals[0] = std::numeric_limits<float>::quiet_NaN(); });
    mutate([](auto& b) { b.desired.reals[0] = std::numeric_limits<float>::infinity(); });
    mutate([](auto& b) { b.expected.booleans[0] = 2; });
    mutate([](auto& b) { b.desired.booleans[0] = 255; });
    mutate([](auto& b) { b.fields[0].present = false; });
    mutate([](auto& b) { b.fields[0].primitive = static_cast<PropsetPrimitive>(255); });
    mutate([](auto& b) { b.fields[0].total = 2; });
    mutate([](auto& b) { b.fields[0].first = 1; });
    mutate([](auto& b) { b.fields[0].offset = 1; });
    mutate([](auto& b) { b.fields[0].offset = 2; b.fields[3].offset = 0; });
    mutate([](auto& b) { b.fields[0].count = 0; });
    mutate([](auto& b) { b.fields[3].count = 129; });
    mutate([](auto& b) { b.fields[3].first = UINT32_MAX; });
    mutate([](auto& b) { b.fields[3].target = b.fields[0].target; });
    mutate([](auto& b) { b.fields.resize(propset_snapshot_fields_limit + 1, b.fields[0]); });
    mutate([](auto& b) {
        b.expected.integers.resize(propset_snapshot_bytes_limit / sizeof(int32_t) + 1);
        b.desired.integers.resize(b.expected.integers.size());
    });
    clean();
    for (const auto& batch : invalid) {
        expect_rejected(batch);
    }
}

TEST_F(PropsetAssignments, WrongContextsHandlesAndFieldIdsRejectBeforePublication)
{
    initialize();
    const auto selected = select("charge");
    const auto initial = capture({&selected, 1});
    auto forged = owner;
    forged.type = ObjectType::item;
    auto stale = owner;
    stale.version ^= 1;
    const auto other = kernel::objects().make<Item>()->handle();
    const std::array invalid_targets{PropsetGrantedField{forged, selected.target.schema, selected.target.field},
        PropsetGrantedField{stale, selected.target.schema, selected.target.field},
        PropsetGrantedField{other, selected.target.schema, selected.target.field},
        PropsetGrantedField{{}, selected.target.schema, selected.target.field},
        PropsetGrantedField{owner, 0, selected.target.field}, PropsetGrantedField{owner, selected.target.schema, 0},
        PropsetGrantedField{owner, UINT32_MAX, UINT32_MAX}};
    for (const auto field : invalid_targets) {
        auto batch = initial;
        batch.fields[0].target = field;
        batch.desired.integers = {15};
        grants = {{field, 0, 1}};
        expect_rejected(batch);
    }
    const auto optional = kernel::runtime().type_id("assignment_test.propsets.Optional", false);
    const auto ref = kernel::runtime().get_or_create_propset_ref(optional, owner);
    ASSERT_EQ(ref.storage, ValueStorage::propset);
    ASSERT_NE(ref.data.propset_ptr, nullptr);
    const size_t bytes = sizeof(PropsetHeader) + kernel::runtime().get_struct_def(optional)->size;
    const std::vector<uint8_t> optional_before(ref.data.propset_ptr, ref.data.propset_ptr + bytes);
    const PropsetRequestedField unrestricted{target(owner, "value", "assignment_test.propsets.Optional"), 0, 1};
    grants = {unrestricted};
    const auto captured = capture({&unrestricted, 1});
    auto bad = captured;
    bad.fields[0].target.owner = forged;
    bad.desired.integers = {71};
    const PropsetRequestedField forged_range{bad.fields[0].target, 0, 1};
    grants = {forged_range};
    expect_rejected(bad);
    auto output = captured;
    EXPECT_FALSE(capture_propset_assignments(kernel::runtime(), bindings, grants, versions, {&forged_range, 1}, output, error));
    expect_batch(output, captured);
    EXPECT_EQ(std::memcmp(optional_before.data(), ref.data.propset_ptr, bytes), 0);
    grants = {selected};
    for (const auto context : {std::array<uint64_t, 2>{0, 5}, {42, 5}, {41, 0}, {41, 6}}) {
        auto batch = initial;
        batch.world = context[0];
        batch.generation = context[1];
        batch.desired.integers = {15};
        expect_rejected(batch);
    }
    kernel::objects().destroy(other);
}

TEST_F(PropsetAssignments, WholeArrayPreparationPublishesGrowthShrinkEmptyAndNoops)
{
    initialize();
    auto& rt = kernel::runtime();
    const auto selected = target(owner, "history");
    uint64_t revision = 1;
    for (const std::vector<int32_t>& values : {std::vector<int32_t>{7, 8, 9}, std::vector<int32_t>{4}, std::vector<int32_t>{}, std::vector<int32_t>{}}) {
        PropsetArrayAssignmentBatch input, published;
        ASSERT_TRUE(capture_propset_array_assignments(rt, bindings, {&selected, 1}, versions, {&selected, 1}, input, error)) << error;
        const auto captured = input;
        input.desired.integers = values;
        input.fields[0].after_count = static_cast<uint32_t>(values.size());
        const bool changed = input.expected != input.desired;
        PreparedPropsetArrayAssignments prepared;
        ASSERT_TRUE(prepare_propset_array_assignments(rt, bindings, {&selected, 1}, versions, input, prepared, error)) << error;
        EXPECT_TRUE(prepared.ready());
        EXPECT_EQ(prepared.changes().fields.size(), changed ? 1 : 0);
        EXPECT_EQ(counter(selected, propset_array_version_element), revision);
        PropsetArrayAssignmentBatch current;
        ASSERT_TRUE(capture_propset_array_assignments(rt, bindings, {&selected, 1}, versions, {&selected, 1}, current, error)) << error;
        EXPECT_EQ(current, captured);
        auto wrong = versions;
        EXPECT_FALSE(publish_propset_array_assignments(rt, wrong, std::move(prepared), published));
        EXPECT_TRUE(prepared.ready());
        auto moved = std::move(prepared);
        EXPECT_FALSE(prepared.ready());
        ASSERT_TRUE(publish_propset_array_assignments(rt, versions, std::move(moved), published));
        EXPECT_FALSE(moved.ready());
        EXPECT_FALSE(publish_propset_array_assignments(rt, versions, std::move(moved), published));
        revision += changed;
        EXPECT_EQ(counter(selected, propset_array_version_element), revision);
        ASSERT_TRUE(capture_propset_array_assignments(rt, bindings, {&selected, 1}, versions, {&selected, 1}, current, error)) << error;
        EXPECT_EQ(current.expected.integers, values);
        if (changed) {
            EXPECT_EQ(published, input);
        } else {
            EXPECT_TRUE(published.fields.empty());
            EXPECT_TRUE(published.expected.integers.empty());
        }
    }
}

TEST_F(PropsetAssignments, WholeArrayFailurePreservesReadyTokenAndRejectsStaleRevisions)
{
    initialize();
    auto& rt = kernel::runtime();
    const auto selected = target(owner, "history");
    PropsetArrayAssignmentBatch input, published;
    ASSERT_TRUE(capture_propset_array_assignments(rt, bindings, {&selected, 1}, versions, {&selected, 1}, input, error)) << error;
    input.desired.integers = {3, 5};
    input.fields[0].after_count = 2;
    PreparedPropsetArrayAssignments prepared;
    ASSERT_TRUE(prepare_propset_array_assignments(rt, bindings, {&selected, 1}, versions, input, prepared, error)) << error;
    const auto changes = prepared.changes();
    auto invalid = input;
    invalid.fields[0].after_offset = 1;
    EXPECT_FALSE(prepare_propset_array_assignments(rt, bindings, {&selected, 1}, versions, invalid, prepared, error));
    EXPECT_FALSE(error.empty());
    EXPECT_TRUE(prepared.ready());
    EXPECT_EQ(prepared.changes(), changes);
    EXPECT_TRUE(versions.rows().empty());
    ASSERT_TRUE(publish_propset_array_assignments(rt, versions, std::move(prepared), published));
    PropsetArrayAssignmentBatch current;
    ASSERT_TRUE(capture_propset_array_assignments(rt, bindings, {&selected, 1}, versions, {&selected, 1}, current, error)) << error;
    current.fields[0].version = 1;
    AdmissionFailure failure;
    EXPECT_FALSE(prepare_propset_array_assignments(rt, bindings, {&selected, 1}, versions, current, prepared, error, &failure));
    EXPECT_EQ(failure, AdmissionFailure::conflict);
    EXPECT_FALSE(prepared.ready());
    current.fields[0].version = 2;
    current.expected.integers[0] = 99;
    EXPECT_FALSE(prepare_propset_array_assignments(rt, bindings, {&selected, 1}, versions, current, prepared, error, &failure));
    EXPECT_EQ(failure, AdmissionFailure::conflict);
    EXPECT_EQ(counter(selected, propset_array_version_element), 2);
}

TEST_F(PropsetAssignments, WholeArrayLateBatchFailurePublishesNothing)
{
    initialize();
    auto& rt = kernel::runtime();
    std::array selected{target(owner, "history"), target(add_owner(), "history")};
    std::ranges::sort(selected);
    PropsetArrayAssignmentBatch input;
    ASSERT_TRUE(capture_propset_array_assignments(rt, bindings, selected, versions, selected, input, error)) << error;
    input.desired.integers = {4, 6};
    input.fields[0].after_count = 1;
    input.fields[1].after_offset = 1;
    input.fields[1].after_count = 1;
    input.fields[1].version = 7;
    PreparedPropsetArrayAssignments prepared;
    AdmissionFailure failure;
    EXPECT_FALSE(prepare_propset_array_assignments(rt, bindings, selected, versions, input, prepared, error, &failure));
    EXPECT_EQ(failure, AdmissionFailure::conflict);
    EXPECT_FALSE(prepared.ready());
    EXPECT_TRUE(versions.rows().empty());
    PropsetArrayAssignmentBatch current;
    ASSERT_TRUE(capture_propset_array_assignments(rt, bindings, selected, versions, selected, current, error)) << error;
    EXPECT_TRUE(current.expected.integers.empty());
    input.fields[1].version = 1;
    ASSERT_TRUE(prepare_propset_array_assignments(rt, bindings, selected, versions, input, prepared, error)) << error;
    ASSERT_TRUE(publish_propset_array_assignments(rt, versions, std::move(prepared), current));
    EXPECT_EQ(current, input);
    ASSERT_EQ(versions.rows().size(), 2);
    EXPECT_EQ(versions.rows()[0].version, 2);
    EXPECT_EQ(versions.rows()[1].version, 2);
}

TEST_F(PropsetAssignments, ResourceArraysCompareContentsAndPreserveAtomicHistory)
{
    initialize();
    auto& rt = kernel::runtime();
    std::array selected{target(owner, "history"), target(owner, "resources")};
    std::ranges::sort(selected);
    PropsetArrayAssignmentBatch input, accepted, inverse, current;
    ASSERT_TRUE(capture_propset_array_assignments(rt, bindings, selected, versions, selected, input, error)) << error;
    input.desired.integers = {7};
    input.desired.resources = {"wind", "bell", "wind"};
    for (auto& row : input.fields) {
        row.after_count = row.primitive == PropsetPrimitive::resref ? 3 : 1;
    }
    PreparedPropsetArrayAssignments prepared;
    ASSERT_TRUE(prepare_propset_array_assignments(rt, bindings, selected, versions, input, prepared, error)) << error;
    // Failure after successful preparation preserves that token and all native data.
    auto invalid = input;
    invalid.desired.resources[1] = "BELL";
    EXPECT_FALSE(prepare_propset_array_assignments(rt, bindings, selected, versions, invalid, prepared, error));
    ASSERT_TRUE(prepared.ready());
    ASSERT_TRUE(publish_propset_array_assignments(rt, versions, std::move(prepared), accepted));
    ASSERT_TRUE(capture_propset_array_assignments(rt, bindings, selected, versions, selected, current, error)) << error;
    EXPECT_EQ(current.expected.resources, input.desired.resources);
    EXPECT_EQ(current.expected.integers, input.desired.integers);
    // Distinct string allocations with equal content are a no-op.
    ASSERT_TRUE(prepare_propset_array_assignments(rt, bindings, selected, versions, current, prepared, error)) << error;
    EXPECT_TRUE(prepared.changes().fields.empty());
    PropsetArrayAssignmentBatch noop;
    ASSERT_TRUE(publish_propset_array_assignments(rt, versions, std::move(prepared), noop));
    ASSERT_TRUE(reverse_propset_array_assignments(bindings, accepted, inverse, error)) << error;
    EXPECT_EQ(inverse.expected.resources, input.desired.resources);
    EXPECT_TRUE(inverse.desired.resources.empty());
    ASSERT_TRUE(prepare_propset_array_assignments(rt, bindings, selected, versions, inverse, prepared, error)) << error;
    ASSERT_TRUE(publish_propset_array_assignments(rt, versions, std::move(prepared), accepted));
    ASSERT_TRUE(reverse_propset_array_assignments(bindings, accepted, inverse, error)) << error;
    ASSERT_TRUE(prepare_propset_array_assignments(rt, bindings, selected, versions, inverse, prepared, error)) << error;
    ASSERT_TRUE(publish_propset_array_assignments(rt, versions, std::move(prepared), accepted));
    AdmissionFailure failure;
    EXPECT_FALSE(prepare_propset_array_assignments(rt, bindings, selected, versions, inverse, prepared, error, &failure));
    EXPECT_EQ(failure, AdmissionFailure::conflict);
    ASSERT_TRUE(capture_propset_array_assignments(rt, bindings, selected, versions, selected, current, error)) << error;
    current.desired.resources = {"bell", "wind", "wind"};
    ASSERT_TRUE(prepare_propset_array_assignments(rt, bindings, selected, versions, current, prepared, error)) << error;
    ASSERT_EQ(prepared.changes().fields.size(), 1u);
    EXPECT_EQ(prepared.changes().fields[0].primitive, PropsetPrimitive::resref);
    ASSERT_TRUE(publish_propset_array_assignments(rt, versions, std::move(prepared), accepted));
    ASSERT_TRUE(capture_propset_array_assignments(rt, bindings, selected, versions, selected, current, error)) << error;
    EXPECT_EQ(current.expected.resources, (std::vector<std::string>{"bell", "wind", "wind"}));
    auto stale = current;
    stale.expected.resources[0] = "changed";
    EXPECT_FALSE(prepare_propset_array_assignments(rt, bindings, selected, versions, stale, prepared, error, &failure));
    EXPECT_EQ(failure, AdmissionFailure::conflict);
    for (const auto& value : {std::string(Resref::maximum_size + 1, 'x'), std::string("a\0b", 3), std::string(1, char(0xff))}) {
        invalid = current;
        invalid.desired.resources[0] = value;
        EXPECT_FALSE(prepare_propset_array_assignments(rt, bindings, selected, versions, invalid, prepared, error));
    }
    PropsetArrayAssignmentBatch preserved;
    ASSERT_TRUE(capture_propset_array_assignments(rt, bindings, selected, versions, selected, preserved, error)) << error;
    EXPECT_EQ(preserved, current);
    invalid = current;
    invalid.desired.resources.push_back("unused");
    EXPECT_FALSE(prepare_propset_array_assignments(rt, bindings, selected, versions, invalid, prepared, error));
}

TEST_F(PropsetAssignments, WholeArrayInverseRestoresEmptyFieldAndRejectsStaleSameFieldGuard)
{
    initialize();
    auto& runtime = kernel::runtime();
    const auto selected = target(owner, "history");
    PropsetArrayAssignmentBatch batch, accepted, inverse;
    ASSERT_TRUE(capture_propset_array_assignments(runtime, bindings, {&selected, 1}, versions, {&selected, 1}, batch, error)) << error;
    batch.fields[0].after_count = 3;
    batch.desired.integers = {5, 8, 13};
    PreparedPropsetArrayAssignments prepared;
    ASSERT_TRUE(prepare_propset_array_assignments(runtime, bindings, {&selected, 1}, versions, batch, prepared, error)) << error;
    ASSERT_TRUE(publish_propset_array_assignments(runtime, versions, std::move(prepared), accepted));
    ASSERT_TRUE(reverse_propset_array_assignments(bindings, accepted, inverse, error)) << error;
    EXPECT_EQ(inverse.fields[0].version, 2);
    EXPECT_EQ(inverse.expected.integers, batch.desired.integers);
    EXPECT_TRUE(inverse.desired.integers.empty());
    ASSERT_TRUE(prepare_propset_array_assignments(runtime, bindings, {&selected, 1}, versions, inverse, prepared, error)) << error;
    ASSERT_TRUE(publish_propset_array_assignments(runtime, versions, std::move(prepared), accepted));
    PropsetArrayAssignmentBatch redo;
    ASSERT_TRUE(reverse_propset_array_assignments(bindings, accepted, redo, error)) << error;
    EXPECT_EQ(redo.fields[0].version, 3);
    ASSERT_TRUE(prepare_propset_array_assignments(runtime, bindings, {&selected, 1}, versions, redo, prepared, error)) << error;
    ASSERT_TRUE(publish_propset_array_assignments(runtime, versions, std::move(prepared), accepted));
    AdmissionFailure failure;
    EXPECT_FALSE(prepare_propset_array_assignments(runtime, bindings, {&selected, 1}, versions, inverse, prepared, error, &failure));
    EXPECT_EQ(failure, AdmissionFailure::conflict); // Values match, but the old inverse must not survive ABA.
    const auto previous = redo;
    auto invalid = accepted;
    invalid.desired = invalid.expected;
    invalid.fields[0].after_count = invalid.fields[0].before_count;
    EXPECT_FALSE(reverse_propset_array_assignments(bindings, invalid, redo, error));
    EXPECT_EQ(redo, previous);
    invalid = accepted;
    invalid.fields[0].after_offset = UINT32_MAX;
    EXPECT_FALSE(forward_propset_array_assignments(bindings, invalid, redo, error));
    EXPECT_EQ(redo, previous);
}

TEST_F(PropsetAssignments, WholeArrayCapturePagesAndEmptyFieldsDoNotCreateCounters)
{
    initialize();
    auto& rt = kernel::runtime();
    const auto selected = target(owner, "history");
    PropsetArrayAssignmentBatch output;
    ASSERT_TRUE(capture_propset_array_assignments(rt, bindings, {&selected, 1}, versions, {&selected, 1}, output, error)) << error;
    ASSERT_EQ(output.fields.size(), 1);
    EXPECT_EQ(output.fields[0].before_count, 0);
    EXPECT_EQ(output.fields[0].version, 1);
    EXPECT_TRUE(output.expected.integers.empty());
    std::vector<Value> values;
    for (int32_t i = 0; i < 300; ++i) {
        values.push_back(Value::make_int(i));
    }
    ASSERT_TRUE(rt.replace_propset_component_array(rt.find_propset_ref(schema, owner), rt.get_struct_def(schema)->field_index("history"), values));
    ASSERT_TRUE(capture_propset_array_assignments(rt, bindings, {&selected, 1}, versions, {&selected, 1}, output, error)) << error;
    ASSERT_EQ(output.expected.integers.size(), 300);
    for (int32_t i = 0; i < 300; ++i) {
        EXPECT_EQ(output.expected.integers[i], i);
    }
    EXPECT_EQ(output.fields[0].before_count, 300);
    EXPECT_EQ(output.fields[0].after_count, 300);
    EXPECT_EQ(output.expected, output.desired);
    EXPECT_TRUE(versions.rows().empty());
    ASSERT_TRUE(capture_propset_array_assignments(rt, bindings, {}, versions, {}, output, error)) << error;
    EXPECT_TRUE(output.fields.empty());
}

TEST_F(PropsetAssignments, WholeArrayCaptureRejectsInvalidAccessAndBudgetAtomically)
{
    initialize();
    auto& rt = kernel::runtime();
    const auto selected = target(owner, "history");
    PropsetArrayAssignmentBatch output;
    ASSERT_TRUE(capture_propset_array_assignments(rt, bindings, {&selected, 1}, versions, {&selected, 1}, output, error)) << error;
    const auto before = output;
    EXPECT_FALSE(capture_propset_array_assignments(rt, bindings, {}, versions, {&selected, 1}, output, error));
    EXPECT_EQ(output, before);
    const std::array duplicates{selected, selected};
    EXPECT_FALSE(capture_propset_array_assignments(rt, bindings, {&selected, 1}, versions, duplicates, output, error));
    EXPECT_EQ(output, before);
    EXPECT_FALSE(capture_propset_array_assignments(rt, bindings, duplicates, versions, {&selected, 1}, output, error));
    EXPECT_EQ(output, before);
    const auto scalar = target(owner, "charge");
    EXPECT_FALSE(capture_propset_array_assignments(rt, bindings, {&scalar, 1}, versions, {&scalar, 1}, output, error));
    EXPECT_EQ(output, before);
    const std::vector<Value> values(propset_assignment_elements_limit / 2 + 1, Value::make_int(7));
    ASSERT_TRUE(rt.replace_propset_component_array(rt.find_propset_ref(schema, owner), rt.get_struct_def(schema)->field_index("history"), values));
    EXPECT_FALSE(capture_propset_array_assignments(rt, bindings, {&selected, 1}, versions, {&selected, 1}, output, error));
    EXPECT_EQ(output, before);
    EXPECT_TRUE(versions.rows().empty());
}

TEST_F(PropsetAssignments, WholeArrayRevisionSeedsRequireWholeFieldAndPruneDestroyedOwners)
{
    auto& rt = kernel::runtime();
    const auto selected = target(owner, "history");
    const PropsetSlotVersion seed{selected, propset_array_version_element, 9};
    initialize({&seed, 1});
    PropsetArrayAssignmentBatch output;
    ASSERT_TRUE(capture_propset_array_assignments(rt, bindings, {&selected, 1}, versions, {&selected, 1}, output, error)) << error;
    ASSERT_EQ(output.fields.size(), 1);
    EXPECT_EQ(output.fields[0].version, 9);
    for (const auto invalid : {PropsetSlotVersion{selected, 0, 9}, PropsetSlotVersion{target(owner, "charge"), propset_array_version_element, 9}}) {
        PropsetVersions rejected;
        EXPECT_FALSE(bind_propset_versions(rt, bindings, {&invalid, 1}, rejected, error));
        EXPECT_TRUE(rejected.rows().empty());
        EXPECT_EQ(rejected.world(), 0);
    }
    kernel::objects().destroy(owner);
    ASSERT_TRUE(prune_propset_versions(rt, bindings, versions, error)) << error;
    EXPECT_TRUE(versions.rows().empty());
    const auto before = output;
    EXPECT_FALSE(capture_propset_array_assignments(rt, bindings, {&selected, 1}, versions, {&selected, 1}, output, error));
    EXPECT_EQ(output, before);
}

TEST_F(PropsetAssignments, DynamicAndAbsentComponentsRejectWithoutMaterialization)
{
    initialize();
    const auto scalar = select("charge");
    auto output = capture({&scalar, 1});
    const auto before = output;
    const auto ref = kernel::runtime().find_propset_ref(schema, owner);
    const auto* def = kernel::runtime().get_struct_def(schema);
    const std::array values{Value::make_int(7), Value::make_int(8)};
    ASSERT_TRUE(kernel::runtime().replace_propset_component_array(ref, def->field_index("history"), values));
    clean();
    const auto bytes = native();
    const auto absent_type = kernel::runtime().type_id("assignment_test.propsets.Optional", false);
    ASSERT_NE(kernel::runtime().find_propset_ref(absent_type, owner).storage, ValueStorage::propset);
    for (const auto selected : {select("history", 0, 1),
             PropsetRequestedField{target(owner, "value", "assignment_test.propsets.Optional"), 0, 1}}) {
        grants = {selected};
        EXPECT_FALSE(capture_propset_assignments(kernel::runtime(), bindings, grants, versions, {&selected, 1}, output, error));
        expect_batch(output, before);
        auto batch = before;
        batch.fields[0].target = selected.target;
        batch.fields[0].total = selected.target == target(owner, "history") ? 2 : 1;
        batch.expected.integers = {7};
        batch.desired.integers = {9};
        expect_rejected(batch);
    }
    EXPECT_EQ(native(), bytes);
    EXPECT_TRUE(versions.rows().empty());
    EXPECT_NE(kernel::runtime().find_propset_ref(absent_type, owner).storage, ValueStorage::propset);
}

TEST_F(PropsetAssignments, LateNativeValueFailurePreservesCountersFlagsAndPriorEffects)
{
    const std::array seeds{PropsetSlotVersion{target(owner, "charge"), 0, 2},
        PropsetSlotVersion{target(owner, "bands"), 2, 2}};
    initialize(seeds);
    const std::array selected{select("charge"), select("bands", 2)};
    auto batch = capture(selected);
    batch.desired.integers = {7, 8};
    ASSERT_TRUE(apply(batch)) << error;
    const std::array expanded{selected[0], selected[1], select("cells")};
    auto next = capture(expanded);
    next.desired.integers = {70, 80, 90};
    // Deliberately violate exclusive ownership to exercise the native guard.
    // This does not claim that arbitrary external writers publish slot versions.
    write("bands", Value::make_int(99), 2);
    clean();
    expect_rejected(next);
    EXPECT_EQ(counter(target(owner, "charge")), 3);
    EXPECT_EQ(counter(target(owner, "bands"), 2), 3);
    EXPECT_EQ(counter(target(owner, "cells")), 1);
}

TEST_F(PropsetAssignments, NewRowsMergeBeforeBetweenAndAfterExistingRows)
{
    const auto field = target(owner, "cells");
    const std::array seeds{PropsetSlotVersion{field, 2, 5}, PropsetSlotVersion{field, 6, 9}, PropsetSlotVersion{field, 10, 3}};
    initialize(seeds);
    const std::array<PropsetRequestedField, 4> selected{{{field, 12, 1}, {field, 0, 1}, {field, 6, 1}, {field, 4, 1}}};
    auto batch = capture(selected);
    batch.desired.integers = {120, 10, 60, 40};
    ASSERT_TRUE(apply(batch)) << error;
    const std::vector<PropsetSlotVersion> expected{{field, 0, 2}, {field, 2, 5}, {field, 4, 2}, {field, 6, 10}, {field, 10, 3}, {field, 12, 2}};
    EXPECT_EQ(counters(), expected);
    const auto* storage = versions.rows().data();
    auto existing = capture(selected);
    for (auto& value : existing.desired.integers) {
        ++value;
    }
    ASSERT_TRUE(apply(existing)) << error;
    EXPECT_EQ(versions.rows().data(), storage);
    EXPECT_EQ(counter(field, 2), 5);
    EXPECT_EQ(counter(field, 10), 3);
    EXPECT_EQ(counter(field, 6), 11);
}

TEST_F(PropsetAssignments, FullCapacityAllowsExistingSlotsAndNoopsButRejectsNewChangedSlots)
{
    while (owners.size() * 1024 < propset_versions_limit) {
        add_owner();
    }
    std::vector<PropsetSlotVersion> seeds;
    seeds.reserve(propset_versions_limit);
    for (size_t i = 0; i < propset_versions_limit; ++i) {
        seeds.push_back({target(owners[i / 1024], "cells"), static_cast<uint32_t>(i % 1024), 2});
    }
    initialize(seeds);
    RecordProperty("slot_version_row_bytes", static_cast<int>(sizeof(PropsetSlotVersion)));
    RecordProperty("assignment_effect_row_bytes", static_cast<int>(sizeof(PropsetAssignmentEffect)));
    ASSERT_EQ(versions.rows().size(), propset_versions_limit);
    const PropsetRequestedField existing{target(owner, "cells"), 0, 1};
    const PropsetRequestedField untouched{target(owners.back(), "cells"), 1023, 1};
    auto edit = capture({&existing, 1});
    edit.desired.integers = {31};
    ASSERT_TRUE(apply(edit)) << error;
    EXPECT_EQ(counter(existing.target), 3);
    auto noop = capture({&untouched, 1});
    EXPECT_EQ(noop.versions, (std::vector<uint64_t>{1}));
    ASSERT_TRUE(apply(noop)) << error;
    EXPECT_TRUE(effects.fields.empty());
    EXPECT_EQ(versions.rows().size(), propset_versions_limit);
    ASSERT_TRUE(apply(capture({}))) << error;
    EXPECT_TRUE(effects.fields.empty());
    EXPECT_EQ(versions.rows().size(), propset_versions_limit);
    const std::array selected{existing, untouched};
    auto overflow = capture(selected);
    overflow.desired.integers = {32, 33};
    clean();
    expect_rejected(overflow);
    EXPECT_EQ(counter(existing.target), 3);
    EXPECT_EQ(counter(untouched.target, untouched.first), 1);
}

TEST_F(PropsetAssignments, PruningRemovesOnlyDestroyedFullOwnersAndPreservesLiveCounters)
{
    const auto other = add_owner();
    const std::array seeds{PropsetSlotVersion{target(owner, "charge"), 0, 5}, PropsetSlotVersion{target(other, "charge"), 0, 9}};
    initialize(seeds);
    const auto before = counters();
    const auto old_selection = select("charge");
    auto old_batch = capture({&old_selection, 1});
    old_batch.desired.integers = {13};
    grants.clear();
    ASSERT_TRUE(prune_propset_versions(kernel::runtime(), bindings, versions, error)) << error;
    EXPECT_EQ(counters(), before);
    const auto old = owner;
    kernel::objects().destroy(old);
    const auto replacement = add_owner();
    ASSERT_EQ(replacement.id, old.id);
    EXPECT_NE(replacement, old);
    grants = {old_selection};
    expect_rejected(old_batch);
    ASSERT_TRUE(prune_propset_versions(kernel::runtime(), bindings, versions, error)) << error;
    ASSERT_EQ(versions.rows().size(), 1);
    EXPECT_EQ(versions.rows()[0], seeds[1]);
    EXPECT_EQ(counter(target(replacement, "charge")), 1);
    const auto retained = counters();
    configure(41, 6);
    EXPECT_FALSE(prune_propset_versions(kernel::runtime(), bindings, versions, error));
    EXPECT_EQ(counters(), retained);
}

TEST_F(PropsetAssignments, EpochChangesFenceOldRequestsAndSameIdentityCannotResetCounters)
{
    const PropsetSlotVersion seed{target(owner, "charge"), 0, 8};
    initialize({&seed, 1});
    const auto selected = select("charge");
    auto old = capture({&selected, 1});
    old.desired.integers = {12};
    EXPECT_FALSE(bind_propset_versions(kernel::runtime(), bindings, {}, versions, error));
    EXPECT_EQ(counter(selected.target), 8);
    configure(41, 4);
    EXPECT_FALSE(bind_propset_versions(kernel::runtime(), bindings, {}, versions, error));
    EXPECT_EQ(counter(selected.target), 8);
    configure(41, 6);
    ASSERT_TRUE(bind_propset_versions(kernel::runtime(), bindings, {}, versions, error)) << error;
    EXPECT_TRUE(versions.rows().empty());
    expect_rejected(old);
    auto current = capture({&selected, 1});
    current.desired.integers = {13};
    ASSERT_TRUE(apply(current)) << error;
    configure(42, 1);
    ASSERT_TRUE(bind_propset_versions(kernel::runtime(), bindings, {}, versions, error)) << error;
    EXPECT_EQ(versions.world(), 42);
    EXPECT_EQ(versions.generation(), 1);
    expect_rejected(current);
}

TEST_F(PropsetAssignments, RuntimeReplacementRequiresANewSchemaEpochEvenWithFreshBindings)
{
    initialize();
    const auto selected = select("charge");
    auto old = capture({&selected, 1});
    old.desired.integers = {17};
    const auto old_bindings = bindings;
    kernel::services().shutdown();
    ASSERT_NO_THROW(kernel::services().start());
    schema = kernel::runtime().type_id(schema_name, false);
    owners.clear();
    grants.clear();
    owner = add_owner();
    EXPECT_FALSE(prune_propset_versions(kernel::runtime(), bindings, versions, error));
    expect_rejected(old);
    configure();
    EXPECT_NE(bindings.runtime_generation(), old_bindings.runtime_generation());
    EXPECT_FALSE(bind_propset_versions(kernel::runtime(), bindings, {}, versions, error));
    configure(41, 6);
    ASSERT_TRUE(bind_propset_versions(kernel::runtime(), bindings, {}, versions, error)) << error;
    expect_rejected(old);
    const auto fresh_selection = select("charge");
    auto fresh = capture({&fresh_selection, 1});
    fresh.desired.integers = {18};
    ASSERT_TRUE(apply(fresh)) << error;
}

TEST_F(PropsetAssignments, MaximumExpandedEffectsContainEveryChangedElement)
{
    while (owners.size() < propset_snapshot_objects_limit) {
        add_owner();
    }
    initialize();
    std::vector<PropsetRequestedField> selected;
    for (const auto object : owners) {
        for (uint32_t first = 0; first < 1024; first += propset_snapshot_page_limit) {
            selected.push_back({target(object, "cells"), first, propset_snapshot_page_limit});
        }
    }
    ASSERT_EQ(selected.size(), propset_snapshot_fields_limit);
    auto batch = capture(selected);
    ASSERT_EQ(batch.desired.integers.size(), propset_assignment_elements_limit);
    for (size_t i = 0; i < batch.desired.integers.size(); ++i) {
        batch.desired.integers[i] = static_cast<int32_t>(i + 1);
    }
    ASSERT_TRUE(apply(batch)) << error;
    ASSERT_EQ(effects.fields.size(), propset_assignment_elements_limit);
    EXPECT_EQ(versions.rows().size(), propset_assignment_elements_limit);
    EXPECT_EQ(effects.after.integers, batch.desired.integers);
    EXPECT_EQ(effects.before.integers, (std::vector<int32_t>(propset_assignment_elements_limit, 0)));
    for (size_t i = 0; i < effects.fields.size(); ++i) {
        const auto& row = effects.fields[i];
        EXPECT_EQ(row.target, selected[i / propset_snapshot_page_limit].target);
        EXPECT_EQ(row.element, selected[i / propset_snapshot_page_limit].first + i % propset_snapshot_page_limit);
        EXPECT_EQ(row.offset, i);
        EXPECT_EQ(row.before_version, 1);
        EXPECT_EQ(row.after_version, 2);
    }
    PropsetAssignmentBatch reversed;
    ASSERT_TRUE(reverse_propset_assignments(bindings, effects, reversed, error)) << error;
    EXPECT_EQ(reversed.fields.size(), owners.size());
    EXPECT_EQ(reversed.elements.size(), propset_assignment_elements_limit);
    for (const auto& row : reversed.fields) {
        EXPECT_EQ(row.first, 0);
        EXPECT_EQ(row.count, 1024);
    }
    ASSERT_TRUE(apply(reversed)) << error;
    EXPECT_EQ(capture(selected).expected.integers, (std::vector<int32_t>(propset_assignment_elements_limit, 0)));
    ASSERT_TRUE(reverse_propset_assignments(bindings, effects, reversed, error)) << error;
    ASSERT_TRUE(apply(reversed)) << error;
    EXPECT_EQ(capture(selected).expected.integers, batch.desired.integers);
    const auto stored = effects;
    auto excessive = batch;
    excessive.fields.push_back(batch.fields.back());
    expect_rejected(excessive);
    expect_effects(effects, stored);
    add_owner();
    std::vector<PropsetRequestedField> too_many_owners;
    for (const auto object : owners) {
        too_many_owners.push_back({target(object, "charge"), 0, 1});
    }
    ASSERT_EQ(too_many_owners.size(), 17);
    auto output = batch;
    EXPECT_FALSE(capture_propset_assignments(kernel::runtime(), bindings, grants, versions, too_many_owners, output, error));
    expect_batch(output, batch);
}

TEST_F(PropsetAssignments, IndexedGroupsKeepTypedColumnsAndExactGrantsIndependentOfGaps)
{
    initialize();
    const std::array selected{select("cells", 0, 3), select("phase"), select("awake"), select("bands", 0, 2), select("waves", 1)};
    auto batch = capture(selected);
    batch.fields.back().first = 0;
    batch.elements = {0, 4, 127, 0, 0, 0, 2, 1};
    batch.desired = {{10, 40, 1270, 8, 9}, {-0.0f, 2.25f}, {1}};
    write("cells", Value::make_int(91), 1);
    write("bands", Value::make_int(99), 1);
    write("waves", Value::make_float(std::numeric_limits<float>::quiet_NaN()), 0);
    const auto gap_bits = std::bit_cast<uint32_t>(read("waves").data.fval);
    grants = {select("cells"), select("cells", 4), select("cells", 127), select("phase"), select("awake"), select("bands"), select("bands", 2), select("waves", 1)};
    std::ranges::sort(grants, {}, [](const auto& row) { return std::tie(row.target, row.first); });
    clean();
    PreparedPropsetAssignments prepared;
    ASSERT_TRUE(prepare_propset_assignments(kernel::runtime(), bindings, grants, versions, batch, prepared, error)) << error;
    const auto planned = prepared.effects();
    batch.elements.clear();
    batch.expected = batch.desired = {};
    ASSERT_TRUE(publish_propset_assignments(kernel::runtime(), versions, std::move(prepared), effects));
    expect_effects(effects, planned);
    EXPECT_EQ(read("cells").data.ival, 10);
    EXPECT_EQ(read("cells", 4).data.ival, 40);
    EXPECT_EQ(read("cells", 127).data.ival, 1270);
    EXPECT_EQ(read("cells", 1).data.ival, 91);
    EXPECT_EQ(read("bands", 1).data.ival, 99);
    EXPECT_EQ(std::bit_cast<uint32_t>(read("waves").data.fval), gap_bits);
    EXPECT_EQ(std::bit_cast<uint32_t>(read("phase").data.fval), std::bit_cast<uint32_t>(-0.0f));
    EXPECT_EQ(read("waves", 1).data.fval, 2.25f);
    EXPECT_EQ(counter(target(owner, "cells"), 4), 2);
    EXPECT_EQ(counter(target(owner, "cells"), 1), 1);
    EXPECT_EQ(counter(target(owner, "bands"), 2), 2);
    PropsetAssignmentBatch reverse;
    ASSERT_TRUE(reverse_propset_assignments(bindings, effects, reverse, error)) << error;
    ASSERT_TRUE(apply(reverse)) << error;
    EXPECT_EQ(read("cells", 4).data.ival, 0);
    EXPECT_EQ(read("cells", 1).data.ival, 91);
    EXPECT_EQ(read("bands", 1).data.ival, 99);
    EXPECT_EQ(std::bit_cast<uint32_t>(read("waves").data.fval), gap_bits);
    EXPECT_EQ(std::bit_cast<uint32_t>(read("phase").data.fval), std::bit_cast<uint32_t>(0.0f));
}

TEST_F(PropsetAssignments, FragmentedReversalExceedsRangeLimitAndPreservesForeignGapEdit)
{
    initialize();
    std::vector<PropsetRequestedField> selected;
    for (uint32_t first = 0; first < 1024; first += propset_snapshot_page_limit) {
        selected.push_back(select("cells", first, propset_snapshot_page_limit));
    }
    auto batch = capture(selected);
    for (size_t i = 0; i < batch.desired.integers.size(); i += 2) {
        batch.desired.integers[i] = static_cast<int32_t>(i + 1);
    }
    ASSERT_TRUE(apply(batch)) << error;
    ASSERT_EQ(effects.fields.size(), 512);
    PropsetAssignmentBatch reverse;
    ASSERT_TRUE(reverse_propset_assignments(bindings, effects, reverse, error)) << error;
    ASSERT_EQ(reverse.fields.size(), 1);
    EXPECT_EQ(reverse.fields[0].count, 512);
    ASSERT_EQ(reverse.elements.size(), 512);
    const auto gap = select("cells", 1);
    auto foreign = capture({&gap, 1});
    foreign.desired.integers[0] = 77;
    ASSERT_TRUE(apply(foreign)) << error;
    const auto original_grants = grants;
    grants.clear();
    for (uint32_t i = 0; i < 1024; i += 2) {
        grants.push_back(select("cells", i));
    }
    ASSERT_TRUE(apply(reverse)) << error;
    EXPECT_EQ(read("cells", 1).data.ival, 77);
    EXPECT_EQ(counter(target(owner, "cells"), 1), 2);
    for (uint32_t i = 0; i < 1024; i += 2) {
        EXPECT_EQ(read("cells", i).data.ival, 0) << i;
        EXPECT_EQ(counter(target(owner, "cells"), i), 3) << i;
    }
    auto old = reverse;
    old.expected = old.desired;
    expect_rejected(old); // Matching values do not refresh old guards after ABA.
    grants = original_grants;
}

TEST_F(PropsetAssignments, IndexedMalformedSelectionsPreserveNativeCountersAndReadyOutput)
{
    initialize();
    const auto selected = select("cells", 0, 3);
    auto batch = capture({&selected, 1});
    batch.elements = {0, 4, 127};
    batch.desired.integers = {1, 2, 3};
    PreparedPropsetAssignments prepared;
    ASSERT_TRUE(prepare_propset_assignments(kernel::runtime(), bindings, grants, versions, batch, prepared, error)) << error;
    const auto planned = prepared.effects();
    const auto before = native();
    const auto slots = counters();
    std::vector<PropsetAssignmentBatch> malformed;
    auto bad = batch;
    bad.elements[1] = 0;
    malformed.push_back(bad);
    bad = batch;
    std::swap(bad.elements[0], bad.elements[2]);
    malformed.push_back(bad);
    bad = batch;
    bad.elements.back() = 1024;
    malformed.push_back(bad);
    bad = batch;
    bad.elements.pop_back();
    malformed.push_back(bad);
    bad = batch;
    bad.elements.push_back(128);
    malformed.push_back(bad);
    bad = batch;
    bad.elements.resize(propset_assignment_elements_limit + 1);
    malformed.push_back(bad);
    bad = batch;
    bad.fields[0].first = 1;
    malformed.push_back(bad);
    bad = batch;
    bad.fields[0].total = 1023;
    malformed.push_back(bad);
    bad = batch;
    bad.fields[0].count = 0;
    malformed.push_back(bad);
    bad = batch;
    bad.fields[0].count = 2;
    auto duplicate = bad.fields[0];
    duplicate.offset = 2;
    duplicate.count = 1;
    bad.fields.push_back(duplicate);
    malformed.push_back(bad);
    for (size_t i = 0; i < malformed.size(); ++i) {
        SCOPED_TRACE(i);
        EXPECT_FALSE(prepare_propset_assignments(kernel::runtime(), bindings, grants, versions, malformed[i], prepared, error));
        EXPECT_FALSE(error.empty());
        EXPECT_EQ(native(), before);
        EXPECT_EQ(counters(), slots);
        EXPECT_TRUE(prepared.ready());
        expect_effects(prepared.effects(), planned);
    }
    ASSERT_TRUE(publish_propset_assignments(kernel::runtime(), versions, std::move(prepared), effects));
    EXPECT_EQ(read("cells", 4).data.ival, 2);
}

TEST_F(PropsetAssignments, IndexedGrantDenialPrecedesStaleCounterAndInvalidNativeValue)
{
    initialize();
    const auto selected = select("cells", 0, 2);
    auto batch = capture({&selected, 1});
    batch.elements = {0, 127};
    batch.versions[0] = 99;
    batch.expected.integers[0] = 88;
    batch.desired.integers = {1, 2};
    grants = {select("cells")};
    expect_rejected(batch);
    EXPECT_NE(error.find("not granted"), std::string::npos) << error;
    grants.push_back(select("cells", 126));
    expect_rejected(batch);
    EXPECT_NE(error.find("not granted"), std::string::npos) << error;
    grants.back().first = 127;
    expect_rejected(batch);
    EXPECT_NE(error.find("version conflict"), std::string::npos) << error;
}

TEST_F(PropsetAssignments, IndexedNoopsHonorSaturationAndEverySelectedVersion)
{
    const auto field = target(owner, "cells");
    const PropsetSlotVersion saturated{field, 0, INT64_MAX};
    initialize({&saturated, 1});
    const auto selected = select("cells", 0, 2);
    auto batch = capture({&selected, 1});
    batch.elements = {0, 4};
    clean();
    const auto before = native();
    ASSERT_TRUE(apply(batch)) << error;
    EXPECT_TRUE(effects.fields.empty());
    EXPECT_EQ(native(), before);
    batch.desired.integers[1] = 7;
    ASSERT_TRUE(apply(batch)) << error;
    EXPECT_EQ(counter(field, 4), 2);
    EXPECT_EQ(counter(field, 0), INT64_MAX);
    auto stale_noop = batch;
    stale_noop.expected = stale_noop.desired;
    expect_rejected(stale_noop);
    auto changed_saturated = stale_noop;
    changed_saturated.versions[1] = 2;
    changed_saturated.desired.integers = {9, 8};
    expect_rejected(changed_saturated);
    EXPECT_EQ(read("cells", 4).data.ival, 7);
}

TEST_F(PropsetAssignments, ReverseEffectsRejectMalformedTransitionsAndDoNotResolveNativeOwners)
{
    initialize();
    const std::array selected{select("cells", 2), select("phase"), select("awake"), select("cells", 0)};
    auto batch = capture(selected);
    batch.desired = {{10, 20}, {-0.0f}, {1}};
    ASSERT_TRUE(apply(batch)) << error;
    const auto accepted = effects;
    PropsetAssignmentBatch reverse;
    ASSERT_TRUE(reverse_propset_assignments(bindings, accepted, reverse, error)) << error;
    const auto prior = reverse;
    std::vector<PropsetAssignmentEffects> malformed;
    auto bad = accepted;
    ++bad.generation;
    malformed.push_back(bad);
    bad = accepted;
    bad.fields[0].before_version = 0;
    malformed.push_back(bad);
    bad = accepted;
    ++bad.fields[0].after_version;
    malformed.push_back(bad);
    bad = accepted;
    bad.fields[0].before_version = INT64_MAX;
    bad.fields[0].after_version = uint64_t{INT64_MAX} + 1;
    malformed.push_back(bad);
    bad = accepted;
    bad.fields[0].offset = 1;
    malformed.push_back(bad);
    bad = accepted;
    bad.fields[0].element = 1024;
    malformed.push_back(bad);
    bad = accepted;
    bad.fields.back().element = bad.fields[0].element;
    malformed.push_back(bad);
    bad = accepted;
    bad.fields[0].target.field = 0;
    malformed.push_back(bad);
    bad = accepted;
    bad.after.integers[0] = bad.before.integers[0];
    malformed.push_back(bad);
    bad = accepted;
    bad.after.reals[0] = std::numeric_limits<float>::infinity();
    malformed.push_back(bad);
    bad = accepted;
    bad.after.booleans[0] = 2;
    malformed.push_back(bad);
    bad = accepted;
    bad.before.integers.push_back(0);
    bad.after.integers.push_back(1);
    malformed.push_back(bad);
    bad = accepted;
    bad.fields.reserve(propset_assignment_elements_limit * 2);
    malformed.push_back(std::move(bad));
    for (size_t i = 0; i < malformed.size(); ++i) {
        SCOPED_TRACE(i);
        EXPECT_FALSE(reverse_propset_assignments(bindings, malformed[i], reverse, error));
        EXPECT_FALSE(error.empty());
        expect_batch(reverse, prior);
    }
    kernel::objects().destroy(owner);
    ASSERT_TRUE(reverse_propset_assignments(bindings, accepted, reverse, error)) << error;
    expect_batch(reverse, prior); // Only later admission resolves current objects.
    expect_rejected(reverse);
}

} // namespace

TEST_F(PropsetAssignments, ReadDependenciesValidateWithoutPublishingAndRejectChangedValues)
{
    initialize();
    const std::array selections{select("charge"), select("awake"), select("phase"), select("bands", 1, 2)};
    PropsetReadDependencies dependency;
    ASSERT_TRUE(capture_propset_dependencies(kernel::runtime(), bindings, grants, versions, selections, dependency, error)) << error;
    clean();
    const auto before = native();
    const auto slots = counters();
    AdmissionFailure failure = AdmissionFailure::unavailable;
    ASSERT_TRUE(validate_propset_dependencies(kernel::runtime(), bindings, grants, versions, dependency, error, &failure)) << error;
    EXPECT_EQ(failure, AdmissionFailure::none);
    EXPECT_EQ(native(), before);
    EXPECT_EQ(counters(), slots);
    auto edit = capture(std::span{selections}.first(1));
    edit.desired.integers[0] += 1;
    ASSERT_TRUE(apply(edit)) << error;
    const auto changed = native();
    const auto changed_slots = counters();
    EXPECT_FALSE(validate_propset_dependencies(kernel::runtime(), bindings, grants, versions, dependency, error, &failure));
    EXPECT_EQ(failure, AdmissionFailure::conflict);
    EXPECT_EQ(native(), changed);
    EXPECT_EQ(counters(), changed_slots);
    const auto preserved = dependency;
    EXPECT_FALSE(capture_propset_dependencies(kernel::runtime(), bindings, {}, versions, selections, dependency, error));
    EXPECT_EQ(dependency, preserved);
}

TEST_F(PropsetAssignments, ReadDependenciesRejectMalformedAndBitChangedInputs)
{
    initialize();
    const std::array selections{select("phase"), select("awake")};
    PropsetReadDependencies captured;
    ASSERT_TRUE(capture_propset_dependencies(kernel::runtime(), bindings, grants, versions, selections, captured, error)) << error;
    clean();
    const auto before = native();
    const auto rejected = [&](PropsetReadDependencies input) {
        EXPECT_FALSE(validate_propset_dependencies(kernel::runtime(), bindings, grants, versions, input, error));
        EXPECT_EQ(native(), before);
        EXPECT_TRUE(versions.rows().empty());
    };
    auto bad = captured;
    bad.expected.reals[0] = std::bit_cast<float>(std::bit_cast<uint32_t>(bad.expected.reals[0]) ^ 0x80000000u);
    rejected(bad);
    bad = captured;
    bad.expected.booleans[0] = 2;
    rejected(bad);
    bad = captured;
    bad.versions.clear();
    rejected(bad);
    bad = captured;
    bad.fields.push_back(bad.fields.front());
    rejected(bad);
    bad = captured;
    bad.expected.integers.resize(propset_assignment_elements_limit + 1);
    rejected(bad);
}
