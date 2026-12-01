#include "test_kernel_restore.hpp"

#include <nw/kernel/Kernel.hpp>
#include <nw/kernel/Strings.hpp>
#include <nw/objects/Item.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/server/object_assignments.hpp>
#include <nw/server/workspace_intents.hpp>
#include <nw/server/workspace_operations.hpp>
#include <nw/smalls/PropsetPool.hpp>
#include <nw/smalls/runtime.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <bit>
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
constexpr std::string_view schema_name = "object_assignment_test.propsets.Chronicle";
constexpr std::string_view grid_name = "object_assignment_test.propsets.Grid";
constexpr auto schema_source = R"(
import core.types as T;
[[value_type]] type Record { key: int; weight: float; };
[[propset]] type Chronicle { inscription: T.TextRef; number: int; phase: float; enabled: bool; history: array!(int); records: array!(Record); };
[[propset]] type Grid { cells: int[1024]; };
)";

class ObjectAssignments : public ::testing::Test {
protected:
    std::filesystem::path package = std::filesystem::path{"stdlib"} / "object_assignment_test";
    ConfigOptions prior_options;
    TypeID schema;
    ObjectHandle owner;
    std::vector<ObjectHandle> owners;
    PropsetBindings primitives;
    TextBindings texts;
    PropsetVersions primitive_versions;
    ObjectFieldVersions text_versions;
    std::vector<PropsetRequestedField> primitive_grants;
    std::vector<TextFieldSelection> text_grants;
    ObjectAssignmentEffects effects;
    std::string error;

    void SetUp() override
    {
        nw::test::defer_game_services_restore();
        prior_options = kernel::config().options();
        kernel::services().shutdown();
        std::filesystem::create_directories(package / "data_specs");
        std::ofstream{package / "resources.json"} << "[]";
        std::ofstream{package / "package.json"} << R"({"name":"object-assignment-test","version":"1.0.0"})";
        std::ofstream{package / "propsets.smalls"} << schema_source;
        std::ofstream{package / "combat.smalls"} << combat;
        std::ofstream{package / "profile.smalls"} << R"(
import core.replication as R;
import core.array as A;
from core.replication import { DerivedRecords };
from object_assignment_test.propsets import { Record };
var derived_mode = 0;
fn enable_derived(mode: int) { derived_mode = mode; }
fn derived_records(indices: array!(int), owners: array!(object), schemas: array!(string), fields: array!(string),
    elements: array!(int), kinds: array!(int), reads: array!(bool), cuts: array!(int),
    before_i: array!(int), after_i: array!(int), before_f: array!(float), after_f: array!(float),
    before_b: array!(bool), after_b: array!(bool)): array!(array!(Record)) {
    var result: array!(array!(Record)) = {};
    for (var i = 0; i < A.len(indices); i += 1) {
        var row = indices[i];
        var offset = cuts[row * 2 + 1];
        var key = after_i[offset];
        var values: array!(Record) = {};
        if (derived_mode == 2) { key = -999; }
        if (key != 0) { A.push(values, Record {key = key, weight = 0.0}); }
        A.push(result, values);
    }
    return result;
}
fn prepare_primitive_assignments(owners: array!(object), schemas: array!(string), fields: array!(string),
    elements: array!(int), kinds: array!(int), reads: array!(bool), cuts: array!(int),
    before_i: array!(int), after_i: array!(int), before_f: array!(float), after_f: array!(float),
    before_b: array!(bool), after_b: array!(bool)): R.PrimitivePreparation {
    if (derived_mode == 3) { return R.primitive_preparation(-1, "invalid preparation status"); }
    var selected: array!(DerivedRecords) = {};
    if (derived_mode != 0) {
        for (var i = 0; i < A.len(owners); i += 1) {
            if (!reads[i] && fields[i] == "number") {
                A.push(selected, DerivedRecords {row = i, schema = "object_assignment_test.propsets.Chronicle",
                    field = "records", source = "derived_records"});
            }
        }
    }
    return R.primitive_preparation(R.validation_accepted, "", selected);
}
fn validate_record_assignments(owners: array!(object), schemas: array!(string), fields: array!(string),
    columns: array!(string), kinds: array!(int), extents: array!(int), cuts: array!(int),
    before_i: array!(int), after_i: array!(int), before_f: array!(float), after_f: array!(float),
    before_b: array!(bool), after_b: array!(bool), before_s: array!(string), after_s: array!(string)): R.Validation {
    for (var i = 0; i < A.len(after_i); i += 1) {
        if (after_i[i] == -999) { return R.validation(R.validation_rejected, "invalid derived value"); }
    }
    return R.validation();
}
fn init(): bool { return true; }
fn object_instantiated(_obj: object) {}
fn match_qualifier(_obj: object, _type: int, _subtype: int, _match: int, _value: int): bool { return true; }
)";
        ConfigOptions options;
        options.profile = "object_assignment_test";
        options.include_install = options.include_user = false;
        kernel::config().initialize(std::move(options));
        kernel::config().set_init_module("");
        ASSERT_NO_THROW(kernel::services().start());
        schema = kernel::runtime().type_id(schema_name, false);
        ASSERT_NE(schema, invalid_type_id);
        ASSERT_EQ(kernel::runtime().type_id("nwn1.propsets.CreatureStats", false), invalid_type_id);
        configure();
        owner = add_owner();
        effects.propsets.world = 777;
        effects.propsets.generation = 888;
    }
    void TearDown() override
    {
        kernel::services().shutdown();
        std::filesystem::remove_all(package);
        kernel::config().initialize(prior_options);
    }
    void configure(uint64_t world = 41, uint64_t generation = 5)
    {
        const PropsetViewDefinition view{"state", {{std::string{schema_name}, "number"}, {std::string{schema_name}, "phase"}, {std::string{schema_name}, "enabled"}, {std::string{grid_name}, "cells"}, {std::string{schema_name}, "history"}}};
        const std::array assignments{PropsetAssignmentDefinition{std::string{schema_name}, "number"},
            PropsetAssignmentDefinition{std::string{schema_name}, "phase"}, PropsetAssignmentDefinition{std::string{schema_name}, "enabled"},
            PropsetAssignmentDefinition{std::string{grid_name}, "cells"}, PropsetAssignmentDefinition{std::string{schema_name}, "history"},
            PropsetAssignmentDefinition{std::string{schema_name}, "records"}};
        PropsetViewBindings compiled;
        ASSERT_TRUE(declare_propset_views(kernel::runtime(), world, generation, {&view, 1}, compiled, error, {}, assignments)) << error;
        primitives = compiled.fields();
        const std::array declarations{TextAssignmentDefinition{"inscription", ObjectTextStorage::propset_text_ref, std::string{schema_name}, "inscription"},
            TextAssignmentDefinition{"label", ObjectTextStorage::object_name}, TextAssignmentDefinition{"area", ObjectTextStorage::area_name},
            TextAssignmentDefinition{"tag", ObjectTextStorage::object_tag}, TextAssignmentDefinition{"comment", ObjectTextStorage::object_comment}};
        ASSERT_TRUE(declare_text_assignments(kernel::runtime(), world, generation, declarations, texts, error)) << error;
    }
    uint32_t text_id(std::string_view name) const
    {
        const auto fields = texts.fields();
        const auto found = std::ranges::find(fields, name, &TextFieldDescription::name);
        if (found == fields.end()) {
            ADD_FAILURE() << "Missing text field " << name;
            return 0;
        }
        return uint32_t(found - fields.begin() + 1);
    }
    TextFieldSelection text(std::string_view name = "inscription", LanguageID language = LanguageID::english, bool feminine = false, ObjectHandle object = ObjectHandle{}) const
    {
        return {object.id == object_invalid ? owner : object, text_id(name), Language::to_runtime_id(language, feminine)};
    }
    TextFieldSelection strref(std::string_view name = "inscription", ObjectHandle object = ObjectHandle{}) const
    {
        return {object.id == object_invalid ? owner : object, text_id(name), UINT32_MAX};
    }
    PropsetRequestedField primitive(std::string_view name = "number", uint32_t first = 0, uint32_t count = 1, ObjectHandle object = ObjectHandle{}) const
    {
        const auto& schemas = primitives.manifest().schemas;
        const auto source = std::ranges::find(schemas, name == "cells" ? grid_name : schema_name, &PropsetSchema::name);
        if (source == schemas.end()) {
            ADD_FAILURE();
            return {{ObjectHandle{}, 0, 0}, 0, 1};
        }
        const auto& fields = source->fields;
        const auto found = std::ranges::find(fields, name, &PropsetSchemaField::name);
        if (found == fields.end()) {
            ADD_FAILURE();
            return {{ObjectHandle{}, 0, 0}, 0, 1};
        }
        return {{object.id == object_invalid ? owner : object, uint32_t(source - schemas.begin() + 1), uint32_t(found - fields.begin() + 1)}, first, count};
    }
    ObjectHandle add_owner()
    {
        auto* item = kernel::objects().make<Item>();
        if (!item) {
            ADD_FAILURE();
            return ObjectHandle{};
        }
        const auto result = item->handle();
        owners.push_back(result);
        item->name.add(LanguageID::english, "Label");
        auto& rt = kernel::runtime();
        const auto propset = rt.get_or_create_propset_ref(schema, result);
        if (propset.storage != ValueStorage::propset) { ADD_FAILURE(); }
        return result;
    }
    void store(ObjectHandle object, TextRef ref)
    {
        auto& rt = kernel::runtime();
        const auto* def = rt.get_struct_def(schema);
        ASSERT_TRUE(rt.write_struct_value_field(rt.find_propset_ref(schema, object), def,
            def->field_index("inscription"), smalls::detail::make_value(&rt, ref)));
    }
    TextRef reference(ObjectHandle object) const
    {
        auto& rt = kernel::runtime();
        const auto* def = rt.get_struct_def(schema);
        const auto propset = rt.find_propset_ref(schema, object);
        TextRef result;
        std::memcpy(&result, propset.data.propset_ptr + sizeof(PropsetHeader) + def->fields[def->field_index("inscription")].offset, sizeof(result));
        return result;
    }
    void initialize(std::span<const TextSlotVersion> seeds = {})
    {
        ASSERT_TRUE(bind_propset_versions(kernel::runtime(), primitives, {}, primitive_versions, error)) << error;
        ASSERT_TRUE(bind_object_field_versions(kernel::runtime(), texts, seeds, text_versions, error)) << error;
    }
    void grant(std::span<const PropsetRequestedField> propsets, std::span<const TextFieldSelection> selected)
    {
        primitive_grants.assign(propsets.begin(), propsets.end());
        text_grants.assign(selected.begin(), selected.end());
        std::ranges::sort(primitive_grants, {}, [](const auto& row) { return std::tie(row.target, row.first); });
        std::ranges::sort(text_grants);
    }
    ObjectAssignmentBatch capture(std::span<const PropsetRequestedField> propsets, std::span<const TextFieldSelection> selected)
    {
        ObjectAssignmentBatch result;
        EXPECT_TRUE(capture_object_assignments(kernel::runtime(), kernel::strings(), primitives, texts, primitive_grants, text_grants,
            primitive_versions, text_versions, propsets, selected, result, error))
            << error;
        return result;
    }
    bool prepare(const ObjectAssignmentBatch& batch, PreparedObjectAssignments& output, AdmissionFailure* failure = nullptr,
        std::span<const ObjectSpatialTarget> spatial_grants = {})
    {
        return prepare_object_assignments(kernel::runtime(), kernel::strings(), primitives, texts, primitive_grants, text_grants,
            primitive_versions, text_versions, batch, output, error, failure, spatial_grants);
    }
    bool publish(PreparedObjectAssignments& prepared)
    {
        return publish_object_assignments(kernel::runtime(), kernel::strings(), primitive_versions, text_versions, std::move(prepared), effects);
    }
    bool apply(const ObjectAssignmentBatch& batch)
    {
        return apply_object_assignments(kernel::runtime(), kernel::strings(), primitives, texts, primitive_grants, text_grants,
            primitive_versions, text_versions, batch, effects, error);
    }
    std::vector<TextSlotVersion> counters() const { return {text_versions.rows().begin(), text_versions.rows().end()}; }
    std::vector<PropsetSlotVersion> primitive_counters() const { return {primitive_versions.rows().begin(), primitive_versions.rows().end()}; }
    uint64_t counter(TextFieldSelection selected) const
    {
        const auto rows = text_versions.rows();
        const auto found = std::ranges::find(rows, selected, &TextSlotVersion::target);
        return found == rows.end() ? 1 : found->version;
    }
    std::vector<std::vector<uint8_t>> native() const
    {
        std::vector<std::vector<uint8_t>> result;
        auto& rt = kernel::runtime();
        for (const auto object : owners) {
            const auto* live = kernel::objects().get_object_base(object);
            if (!live || live->handle() != object) { continue; }
            for (auto type : {schema, rt.type_id(grid_name, false)}) {
                const auto ref = rt.find_propset_ref(type, object);
                if (ref.storage == ValueStorage::propset) {
                    result.emplace_back(ref.data.propset_ptr, ref.data.propset_ptr + sizeof(PropsetHeader) + rt.get_struct_def(type)->size);
                }
            }
        }
        return result;
    }
    std::vector<LocString> names() const
    {
        std::vector<LocString> result;
        for (auto object : owners) {
            const auto* live = kernel::objects().get_object_base(object);
            if (live && live->handle() == object) { result.push_back(live->name); }
        }
        return result;
    }
    void reject(const ObjectAssignmentBatch& batch)
    {
        const auto bytes = native();
        const auto labels = names();
        const auto text_rows = counters();
        const auto primitive_rows = primitive_counters();
        const auto prior = effects;
        const auto count = kernel::strings().authoring_text_ref_count();
        const auto retained = kernel::strings().authoring_text_bytes();
        EXPECT_FALSE(apply(batch));
        EXPECT_FALSE(error.empty());
        EXPECT_EQ(native(), bytes);
        EXPECT_EQ(names(), labels);
        EXPECT_EQ(counters(), text_rows);
        EXPECT_EQ(primitive_counters(), primitive_rows);
        EXPECT_EQ(effects, prior);
        EXPECT_EQ(kernel::strings().authoring_text_ref_count(), count);
        EXPECT_EQ(kernel::strings().authoring_text_bytes(), retained);
    }
};

TEST_F(ObjectAssignments, VariableInversesPreserveDisjointEditsAndRejectMalformedEffects)
{
    initialize();
    const std::array grants{
        ScalarVariableTarget{owner, "a", ScalarVariableType::integer},
        ScalarVariableTarget{owner, "b", ScalarVariableType::integer}};
    auto capture_slots = [&](std::span<const ScalarVariableTarget> requested, ObjectAssignmentBatch& result) {
        return capture_object_assignments(kernel::runtime(), kernel::strings(), primitives, texts, {}, {},
            primitive_versions, text_versions, {}, {}, result, error, {}, {}, {}, {}, grants, requested);
    };
    auto apply_slots = [&](const ObjectAssignmentBatch& batch) {
        return apply_object_assignments(kernel::runtime(), kernel::strings(), primitives, texts, {}, {},
            primitive_versions, text_versions, batch, effects, error, {}, {}, grants);
    };
    ObjectAssignmentBatch first, second;
    ASSERT_TRUE(capture_slots(std::span{grants}.first(1), first)) << error;
    ASSERT_TRUE(capture_slots(std::span{grants}.subspan(1), second)) << error;
    first.variables[0].values.desired_present = true;
    first.variables[0].values.desired.integer = 23;
    second.variables[0].values.desired_present = true;
    second.variables[0].values.desired.integer = 42;
    ASSERT_TRUE(apply_slots(first)) << error;
    const auto original_effects = effects;
    ObjectAssignmentBatch forward, inverse;
    ASSERT_TRUE(forward_object_assignments(primitives, texts, original_effects, forward, error)) << error;
    EXPECT_EQ(forward, first);
    ASSERT_TRUE(reverse_object_assignments(primitives, texts, original_effects, inverse, error)) << error;
    EXPECT_EQ(inverse.variables[0].version, 2u);
    EXPECT_TRUE(inverse.variables[0].values.expected_present);
    EXPECT_FALSE(inverse.variables[0].values.desired_present);
    ASSERT_TRUE(apply_slots(second)) << error;
    ASSERT_TRUE(apply_slots(inverse)) << error;
    ObjectAssignmentBatch redo;
    ASSERT_TRUE(reverse_object_assignments(primitives, texts, effects, redo, error)) << error;
    ASSERT_TRUE(apply_slots(redo)) << error;
    EXPECT_FALSE(apply_slots(inverse));
    ObjectAssignmentBatch current;
    ASSERT_TRUE(capture_slots(grants, current)) << error;
    EXPECT_EQ(current.variables[0].values.expected.integer, 23);
    EXPECT_EQ(current.variables[0].version, 4u);
    EXPECT_EQ(current.variables[1].values.expected.integer, 42);
    EXPECT_EQ(current.variables[1].version, 2u);
    const auto saved = inverse;
    auto malformed = original_effects;
    malformed.variables.push_back(malformed.variables.front());
    EXPECT_FALSE(reverse_object_assignments(primitives, texts, malformed, inverse, error));
    EXPECT_EQ(inverse, saved);
    malformed = original_effects;
    malformed.variables[0].after_version += 1;
    EXPECT_FALSE(reverse_object_assignments(primitives, texts, malformed, inverse, error));
    EXPECT_EQ(inverse, saved);
    malformed = original_effects;
    malformed.variables[0].values.expected.integer = 99; // Absent slot payload.
    EXPECT_FALSE(reverse_object_assignments(primitives, texts, malformed, inverse, error));
    EXPECT_EQ(inverse, saved);
    WorkspaceObjectOperations durable;
    durable.profile = "sentinel";
    EXPECT_FALSE(capture_workspace_operations(kernel::runtime(), primitives, texts, {}, original_effects, durable, error));
    EXPECT_EQ(durable.profile, "sentinel");
    EXPECT_FALSE(error.empty());
}

TEST_F(ObjectAssignments, VariableSlotsUseExactGrantsAndIndependentVersions)
{
    initialize();
    const std::array grants{
        ScalarVariableTarget{owner, "a", ScalarVariableType::integer},
        ScalarVariableTarget{owner, "b", ScalarVariableType::string}};
    auto capture_slots = [&](std::span<const ScalarVariableTarget> requested, ObjectAssignmentBatch& result) {
        return capture_object_assignments(kernel::runtime(), kernel::strings(), primitives, texts, {}, {},
            primitive_versions, text_versions, {}, {}, result, error, {}, {}, {}, {}, grants, requested);
    };
    auto apply_slots = [&](const ObjectAssignmentBatch& batch, std::span<const ScalarVariableTarget> admitted) {
        return apply_object_assignments(kernel::runtime(), kernel::strings(), primitives, texts, {}, {},
            primitive_versions, text_versions, batch, effects, error, {}, {}, admitted);
    };
    ObjectAssignmentBatch first, second;
    ASSERT_TRUE(capture_slots(std::span{grants}.first(1), first)) << error;
    ASSERT_TRUE(capture_slots(std::span{grants}.subspan(1), second)) << error;
    ASSERT_EQ(first.variables.size(), 1u);
    EXPECT_EQ(first.variables[0].version, 1u);
    EXPECT_FALSE(first.variables[0].values.expected_present);
    first.variables[0].values.desired_present = true;
    first.variables[0].values.desired.integer = 23;
    EXPECT_FALSE(apply_slots(first, {}));
    EXPECT_TRUE(text_versions.variable_rows().empty());
    second.variables[0].values.desired_present = true;
    second.variables[0].values.desired.string = "independent";
    ASSERT_TRUE(apply_slots(second, grants)) << error;
    ASSERT_TRUE(apply_slots(first, grants)) << error;
    ASSERT_EQ(effects.variables.size(), 1u);
    EXPECT_EQ(effects.variables[0].before_version, 1u);
    EXPECT_EQ(effects.variables[0].after_version, 2u);
    ASSERT_EQ(text_versions.variable_rows().size(), 2u);
    EXPECT_FALSE(apply_slots(first, grants));
    ObjectAssignmentBatch current;
    ASSERT_TRUE(capture_slots(grants, current)) << error;
    ASSERT_EQ(current.variables.size(), 2u);
    EXPECT_EQ(current.variables[0].version, 2u);
    EXPECT_EQ(current.variables[0].values.expected.integer, 23);
    EXPECT_EQ(current.variables[1].values.expected.string, "independent");
    auto removal = current;
    removal.variables.resize(1);
    removal.variables[0].values.desired_present = false;
    removal.variables[0].values.desired.integer = 0;
    ASSERT_TRUE(apply_slots(removal, grants)) << error;
    ASSERT_TRUE(capture_slots(std::span{grants}.first(1), current)) << error;
    EXPECT_FALSE(current.variables[0].values.expected_present);
    EXPECT_EQ(current.variables[0].version, 3u);
    EXPECT_EQ(text_versions.variable_rows().size(), 2u); // Absent slots retain guards.
}

TEST_F(ObjectAssignments, StalePrimitiveCategoryPropagatesWithoutChangingMixedFields)
{
    initialize();
    const auto number = primitive();
    const auto locale = text();
    grant({&number, 1}, {&locale, 1});
    auto first = capture({&number, 1}, {&locale, 1});
    auto stale = first;
    first.propsets.desired.integers = {7};
    ASSERT_TRUE(apply(first)) << error;
    stale.propsets.desired.integers = {8};
    stale.localized[0].desired_present = true;
    stale.localized[0].desired = "Must not publish";
    const auto before = native();
    PreparedObjectAssignments prepared;
    AdmissionFailure failure = AdmissionFailure::none;
    EXPECT_FALSE(prepare(stale, prepared, &failure));
    EXPECT_EQ(failure, AdmissionFailure::conflict);
    EXPECT_FALSE(prepared.ready());
    EXPECT_EQ(native(), before);
    EXPECT_EQ(counter(locale), 1);
}

TEST_F(ObjectAssignments, CaptureOwnsSelectedValuesAndCreatesNoCountersOrReferences)
{
    initialize();
    LocString authored{0x80000000u};
    authored.add(LanguageID::english, "Inscription");
    authored.add(LanguageID::french, "");
    const auto shared = kernel::strings().make_text_ref(authored);
    store(owner, shared);
    ASSERT_TRUE(kernel::strings().set_text_override(shared, LanguageID::english, "Runtime"));
    const std::array selected{text(), strref(), text("inscription", LanguageID::french), text("inscription", LanguageID::german), text("label")};
    const auto number = primitive();
    grant({&number, 1}, selected);
    const auto before = native();
    const auto count = kernel::strings().authoring_text_ref_count();
    auto batch = capture({&number, 1}, selected);
    ASSERT_EQ(batch.localized.size(), 4);
    ASSERT_EQ(batch.strrefs.size(), 1);
    EXPECT_EQ(batch.propsets.world, 41);
    EXPECT_EQ(batch.propsets.generation, 5);
    EXPECT_EQ(batch.localized[0].target, selected[0]);
    EXPECT_EQ(batch.localized[0].expected, "Inscription");
    EXPECT_TRUE(batch.localized[1].expected_present);
    EXPECT_TRUE(batch.localized[1].expected.empty());
    EXPECT_FALSE(batch.localized[2].expected_present);
    EXPECT_EQ(batch.localized[3].desired, "Label");
    EXPECT_EQ(batch.strrefs[0].expected, 0x80000000u);
    for (const auto& row : batch.localized) {
        EXPECT_EQ(row.version, 1);
        EXPECT_EQ(row.expected, row.desired);
        EXPECT_EQ(row.expected_present, row.desired_present);
    }
    ASSERT_TRUE(apply(batch)) << error;
    EXPECT_TRUE(effects.propsets.fields.empty());
    EXPECT_TRUE(effects.localized.empty());
    EXPECT_TRUE(effects.strrefs.empty());
    EXPECT_TRUE(text_versions.rows().empty());
    EXPECT_TRUE(primitive_versions.rows().empty());
    EXPECT_EQ(native(), before);
    EXPECT_EQ(kernel::strings().authoring_text_ref_count(), count);
    kernel::services().shutdown();
    EXPECT_EQ(batch.localized[0].expected, "Inscription");
    EXPECT_EQ(batch.localized[3].expected, "Label");
}

TEST_F(ObjectAssignments, RecordsShareAtomicScalarTextAndRevisionPublication)
{
    initialize();
    const auto number = primitive();
    const auto label = text("label");
    const auto record = primitive("records").target;
    grant({&number, 1}, {&label, 1});
    auto batch = capture({&number, 1}, {&label, 1});
    ASSERT_TRUE(capture_propset_record_assignments(kernel::runtime(), primitives, {&record, 1}, primitive_versions,
        {&record, 1}, batch.records, error))
        << error;
    batch.propsets.desired.integers = {42};
    batch.localized[0].desired = "Changed";
    auto& desired = batch.records.fields[0].desired;
    desired.total = desired.count = 2;
    desired.integers = {17, 19};
    desired.reals = {-0.0f, 1.5f};
    PreparedObjectAssignments prepared;
    EXPECT_FALSE(prepare(batch, prepared));
    EXPECT_FALSE(prepared.ready());
    AdmissionFailure failure;
    const auto prepare_records = [&](const ObjectAssignmentBatch& input) {
        return prepare_object_assignments(kernel::runtime(), kernel::strings(), primitives, texts, primitive_grants, text_grants,
            primitive_versions, text_versions, input, prepared, error, &failure, {}, {}, {}, {}, nullptr, {}, {}, {},
            ObjectAssignmentOrigin::edit, {&record, 1});
    };
    ASSERT_TRUE(prepare_records(batch)) << error;
    EXPECT_TRUE(primitive_versions.rows().empty());
    EXPECT_TRUE(text_versions.rows().empty());
    EXPECT_EQ(kernel::objects().get<Item>(owner)->name.get(LanguageID::english), "Label");
    auto stale = batch;
    stale.records.fields[0].version = 2;
    EXPECT_FALSE(prepare_records(stale));
    EXPECT_EQ(failure, AdmissionFailure::conflict);
    EXPECT_TRUE(prepared.ready());
    stale = batch;
    stale.localized[0].expected = "wrong";
    EXPECT_FALSE(prepare_records(stale));
    EXPECT_TRUE(prepared.ready());
    EXPECT_TRUE(primitive_versions.rows().empty());
    EXPECT_TRUE(text_versions.rows().empty());
    ASSERT_TRUE(publish(prepared));
    EXPECT_EQ(effects.records, batch.records);
    ASSERT_EQ(primitive_versions.rows().size(), 2);
    for (const auto& row : primitive_versions.rows()) {
        EXPECT_EQ(row.version, 2);
    }
    ASSERT_EQ(text_versions.rows().size(), 1);
    EXPECT_EQ(text_versions.rows()[0].version, 2);
    auto current = capture({&number, 1}, {&label, 1});
    EXPECT_EQ(current.propsets.expected.integers, batch.propsets.desired.integers);
    EXPECT_EQ(current.localized[0].expected, "Changed");
    ASSERT_TRUE(capture_propset_record_assignments(kernel::runtime(), primitives, {&record, 1}, primitive_versions,
        {&record, 1}, current.records, error))
        << error;
    EXPECT_EQ(current.records.fields[0].expected, desired);
    EXPECT_EQ(current.records.fields[0].version, 2);
    ObjectAssignmentBatch packed, inverse;
    ASSERT_TRUE(forward_object_assignments(primitives, texts, effects, packed, error)) << error;
    EXPECT_EQ(packed.records, batch.records);
    ASSERT_TRUE(reverse_object_assignments(primitives, texts, effects, inverse, error)) << error;
    EXPECT_EQ(inverse.records.fields[0].expected, batch.records.fields[0].desired);
    EXPECT_EQ(inverse.records.fields[0].desired, batch.records.fields[0].expected);
    EXPECT_EQ(inverse.records.fields[0].version, 2);
    for (int mode = 0; mode < 5; ++mode) {
        auto invalid = effects;
        if (mode == 0) { invalid.records.fields[0].version = INT64_MAX; }
        if (mode == 1) { invalid.records.fields[0].desired.columns[0].offset = 1; }
        if (mode == 2) { invalid.records.fields[0].desired.schema = "wrong"; }
        if (mode == 3) { invalid.records.fields.push_back(invalid.records.fields[0]); }
        if (mode == 4) { invalid.records.fields[0].desired = invalid.records.fields[0].expected; }
        const auto retained = packed;
        EXPECT_FALSE(forward_object_assignments(primitives, texts, invalid, packed, error));
        EXPECT_EQ(packed, retained);
    }
    ASSERT_TRUE(prepare_records(current)) << error;
    EXPECT_TRUE(prepared.effects().records.fields.empty());
    ASSERT_TRUE(publish(prepared));
    for (const auto& row : primitive_versions.rows()) {
        EXPECT_EQ(row.version, 2);
    }
    EXPECT_EQ(text_versions.rows()[0].version, 2);
    ASSERT_TRUE(prepare_records(inverse)) << error;
    ASSERT_TRUE(publish(prepared));
    EXPECT_EQ(kernel::objects().get<Item>(owner)->name.get(LanguageID::english), "Label");
    EXPECT_FALSE(prepare_records(inverse));
    EXPECT_EQ(failure, AdmissionFailure::conflict);
    ObjectAssignmentBatch redo;
    ASSERT_TRUE(reverse_object_assignments(primitives, texts, effects, redo, error)) << error;
    ASSERT_TRUE(prepare_records(redo)) << error;
    ASSERT_TRUE(publish(prepared));
    for (const auto& row : primitive_versions.rows()) {
        EXPECT_EQ(row.version, 4);
    }
    EXPECT_EQ(text_versions.rows()[0].version, 4);
    ASSERT_TRUE(capture_propset_record_assignments(kernel::runtime(), primitives, {&record, 1}, primitive_versions,
        {&record, 1}, current.records, error))
        << error;
    EXPECT_EQ(current.records.fields[0].expected, desired);
}

TEST_F(ObjectAssignments, WholeArraysShareAtomicScalarTextAndRevisionPublication)
{
    initialize();
    const auto number = primitive();
    const auto label = text("label");
    const auto array = primitive("history").target;
    grant({&number, 1}, {&label, 1});
    auto batch = capture({&number, 1}, {&label, 1});
    ASSERT_TRUE(capture_propset_array_assignments(kernel::runtime(), primitives, {&array, 1}, primitive_versions,
        {&array, 1}, batch.arrays, error))
        << error;
    batch.propsets.desired.integers = {42};
    batch.localized[0].desired = "Changed";
    batch.arrays.desired.integers = {3, 7, 9};
    batch.arrays.fields[0].after_count = 3;
    PreparedObjectAssignments prepared;
    EXPECT_FALSE(prepare(batch, prepared)); // Ordinary scalar/read grants cannot grant whole-array writes.
    EXPECT_FALSE(prepared.ready());
    AdmissionFailure failure;
    const auto prepare_arrays = [&](const ObjectAssignmentBatch& input) {
        return prepare_object_assignments(kernel::runtime(), kernel::strings(), primitives, texts, primitive_grants, text_grants,
            primitive_versions, text_versions, input, prepared, error, &failure, {}, {}, {}, {}, nullptr, {}, {}, {&array, 1});
    };
    ASSERT_TRUE(prepare_arrays(batch)) << error;
    EXPECT_TRUE(primitive_versions.rows().empty());
    EXPECT_TRUE(text_versions.rows().empty());
    EXPECT_EQ(kernel::objects().get<Item>(owner)->name.get(LanguageID::english), "Label");
    auto stale = batch;
    stale.arrays.fields[0].version = 2;
    EXPECT_FALSE(prepare_arrays(stale));
    EXPECT_EQ(failure, AdmissionFailure::conflict);
    EXPECT_TRUE(prepared.ready());
    ASSERT_TRUE(publish(prepared));
    EXPECT_EQ(effects.arrays, batch.arrays);
    ASSERT_EQ(primitive_versions.rows().size(), 2);
    for (const auto& row : primitive_versions.rows()) {
        EXPECT_EQ(row.version, 2);
    }
    ASSERT_EQ(text_versions.rows().size(), 1);
    EXPECT_EQ(text_versions.rows()[0].version, 2);
    auto current = capture({&number, 1}, {&label, 1});
    EXPECT_EQ(current.propsets.expected.integers, batch.propsets.desired.integers);
    EXPECT_EQ(current.localized[0].expected, "Changed");
    ASSERT_TRUE(capture_propset_array_assignments(kernel::runtime(), primitives, {&array, 1}, primitive_versions,
        {&array, 1}, current.arrays, error))
        << error;
    EXPECT_EQ(current.arrays.expected.integers, batch.arrays.desired.integers);
    EXPECT_EQ(current.arrays.fields[0].version, 2);
    ASSERT_TRUE(prepare_arrays(current)) << error;
    EXPECT_TRUE(prepared.effects().arrays.fields.empty());
    ASSERT_TRUE(publish(prepared));
    EXPECT_EQ(primitive_versions.rows().size(), 2);
    for (const auto& row : primitive_versions.rows()) {
        EXPECT_EQ(row.version, 2);
    }
}

TEST_F(ObjectAssignments, WholeArrayEffectsPackForwardAndInverseWithoutLosingValues)
{
    initialize();
    auto accepted = effects;
    accepted.propsets.world = primitive_versions.world();
    accepted.propsets.generation = primitive_versions.generation();
    accepted.arrays.world = accepted.propsets.world;
    accepted.arrays.generation = accepted.propsets.generation;
    accepted.arrays.fields = {{primitive("history").target, PropsetPrimitive::integer, 0, 0, 0, 1, 1}};
    accepted.arrays.desired.integers = {7};
    ObjectAssignmentBatch output;
    output.propsets.world = 999;
    ASSERT_TRUE(forward_object_assignments(primitives, texts, accepted, output, error)) << error;
    EXPECT_EQ(output.arrays, accepted.arrays);
    ASSERT_TRUE(reverse_object_assignments(primitives, texts, accepted, output, error)) << error;
    EXPECT_EQ(output.arrays.expected, accepted.arrays.desired);
    EXPECT_EQ(output.arrays.desired, accepted.arrays.expected);
    EXPECT_EQ(output.arrays.fields[0].before_count, 1);
    EXPECT_EQ(output.arrays.fields[0].after_count, 0);
    EXPECT_EQ(output.arrays.fields[0].version, 2);
    const auto before = output;
    auto invalid = accepted;
    invalid.arrays.fields[0].version = INT64_MAX;
    EXPECT_FALSE(reverse_object_assignments(primitives, texts, invalid, output, error));
    EXPECT_EQ(output, before);
    WorkspaceObjectOperations durable;
    EXPECT_FALSE(capture_workspace_operations(kernel::runtime(), primitives, texts, {}, accepted, durable, error));
    EXPECT_TRUE(durable.owners.empty());
}

TEST_F(ObjectAssignments, DisjointOldCapturesComposeLocalesStrrefAndPrimitiveWithoutChangingOtherGuards)
{
    initialize();
    const auto other = add_owner();
    LocString authored{1000};
    authored.add(LanguageID::english, "Old");
    authored.add(LanguageID::french, "");
    authored.add(LanguageID::french, "Feminine", true);
    const auto shared = kernel::strings().make_text_ref(authored);
    store(owner, shared);
    store(other, shared);
    ASSERT_TRUE(kernel::strings().set_text_override(shared, LanguageID::english, "Runtime"));
    const auto english = text(), french = text("inscription", LanguageID::french), reference_selection = strref();
    const std::array selected{english, french, reference_selection};
    const auto number = primitive();
    grant({&number, 1}, selected);
    auto a = capture({}, {&english, 1});
    auto b = capture({}, {&french, 1});
    auto c = capture({}, {&reference_selection, 1});
    auto d = capture({&number, 1}, {});
    a.localized[0].desired = "New";
    b.localized[0].desired = "Français";
    c.strrefs[0].desired = UINT32_MAX;
    d.propsets.desired.integers = {33};
    ASSERT_TRUE(apply(a)) << error;
    EXPECT_EQ(counter(french), 1);
    EXPECT_EQ(counter(reference_selection), 1);
    ASSERT_TRUE(apply(b)) << error;
    ASSERT_TRUE(apply(c)) << error;
    ASSERT_TRUE(apply(d)) << error;
    const auto changed = reference(owner);
    EXPECT_NE(changed, shared);
    EXPECT_EQ(reference(other), shared);
    EXPECT_EQ(kernel::strings().to_locstring(shared), authored);
    const auto current = kernel::strings().to_locstring(changed);
    EXPECT_EQ(current.get(LanguageID::english), "New");
    EXPECT_EQ(current.get(LanguageID::french), "Français");
    EXPECT_EQ(current.get(LanguageID::french, true), "Feminine");
    EXPECT_EQ(current.strref(), UINT32_MAX);
    EXPECT_EQ(kernel::strings().get(changed, LanguageID::english), "Runtime");
    for (auto selector : selected) {
        EXPECT_EQ(counter(selector), 2);
    }
    EXPECT_EQ(counter(text("inscription", LanguageID::french, true)), 1);
    EXPECT_EQ(capture({&number, 1}, {}).propsets.expected.integers, (std::vector<int32_t>{33}));
}

TEST_F(ObjectAssignments, LocalePresenceAndUnsignedStrrefABACannotReviveOldGuards)
{
    initialize();
    const auto locale = text(), reference_selection = strref();
    const std::array selected{locale, reference_selection};
    grant({}, selected);
    const auto original = capture({}, selected);
    auto changed = original;
    changed.localized[0].desired_present = true;
    changed.localized[0].desired = ""; // Absent -> authored empty.
    changed.strrefs[0].desired = 0;
    ASSERT_TRUE(apply(changed)) << error;
    reject(original);
    auto reverse = capture({}, selected);
    reverse.localized[0].desired_present = false;
    reverse.strrefs[0].desired = UINT32_MAX;
    ASSERT_TRUE(apply(reverse)) << error;
    EXPECT_EQ(counter(locale), 3);
    EXPECT_EQ(counter(reference_selection), 3);
    EXPECT_FALSE(kernel::strings().to_locstring(reference(owner)).contains(LanguageID::english));
    reject(original);
    reject(changed);
    const auto current = capture({}, selected);
    const auto before = native();
    const auto quota = kernel::strings().authoring_text_ref_count();
    ASSERT_TRUE(apply(current)) << error;
    EXPECT_TRUE(effects.localized.empty());
    EXPECT_TRUE(effects.strrefs.empty());
    EXPECT_EQ(native(), before);
    EXPECT_EQ(counter(locale), 3);
    EXPECT_EQ(kernel::strings().authoring_text_ref_count(), quota);
    for (uint32_t value : {0u, 0x80000000u, UINT32_MAX - 1, UINT32_MAX}) {
        auto batch = capture({}, {&reference_selection, 1});
        batch.strrefs[0].desired = value;
        ASSERT_TRUE(apply(batch)) << error;
        EXPECT_EQ(kernel::strings().to_locstring(reference(owner)).strref(), value);
    }
}

TEST_F(ObjectAssignments, PreparedMixedEffectsOwnValuesAndFailureKeepsTheOriginalReadyBatch)
{
    initialize();
    const auto number = primitive();
    const std::array selected{text(), text("label"), strref()};
    grant({&number, 1}, selected);
    auto batch = capture({&number, 1}, selected);
    batch.propsets.desired.integers = {21};
    batch.localized[0].desired_present = true;
    batch.localized[0].desired = "Inscription";
    batch.localized[1].desired = "Renamed";
    batch.strrefs[0].desired = 0x80000000u;
    const auto bytes = native();
    const auto labels = names();
    const auto quota = kernel::strings().authoring_text_ref_count();
    PreparedObjectAssignments prepared;
    ASSERT_TRUE(prepare(batch, prepared)) << error;
    const auto planned = prepared.effects();
    ASSERT_EQ(planned.propsets.fields.size(), 1);
    ASSERT_EQ(planned.localized.size(), 2);
    ASSERT_EQ(planned.strrefs.size(), 1);
    for (const auto& row : planned.localized) {
        EXPECT_EQ(row.before_version, 1);
        EXPECT_EQ(row.after_version, 2);
    }
    auto stale_text = batch;
    stale_text.localized[1].expected = "Stale";
    EXPECT_FALSE(prepare(stale_text, prepared));
    auto stale_primitive = batch;
    stale_primitive.propsets.expected.integers = {99};
    EXPECT_FALSE(prepare(stale_primitive, prepared));
    EXPECT_TRUE(prepared.ready());
    EXPECT_EQ(prepared.effects(), planned);
    EXPECT_EQ(native(), bytes);
    EXPECT_EQ(names(), labels);
    EXPECT_TRUE(counters().empty());
    EXPECT_TRUE(primitive_counters().empty());
    EXPECT_EQ(kernel::strings().authoring_text_ref_count(), quota);
    batch = {};
    ASSERT_TRUE(publish(prepared));
    EXPECT_FALSE(prepared.ready());
    EXPECT_EQ(effects, planned);
    EXPECT_EQ(kernel::strings().to_locstring(reference(owner)).get(LanguageID::english), "Inscription");
    EXPECT_EQ(kernel::objects().get<Item>(owner)->name.get(LanguageID::english), "Renamed");
    EXPECT_EQ(capture({&number, 1}, {}).propsets.expected.integers, (std::vector<int32_t>{21}));
    EXPECT_EQ(counters().size(), 3);
    EXPECT_EQ(primitive_counters().size(), 1);
    EXPECT_EQ(kernel::strings().authoring_text_ref_count(), quota + 1);
}

TEST_F(ObjectAssignments, PreparedLifecycleAndWrongReceiversAreInertAndSuccessfulReplacementWins)
{
    static_assert(!std::is_copy_constructible_v<PreparedObjectAssignments>);
    static_assert(std::is_nothrow_move_assignable_v<PreparedObjectAssignments>);
    RecordProperty("localized_text_effect_bytes", int(sizeof(LocalizedTextAssignmentEffect)));
    RecordProperty("strref_effect_bytes", int(sizeof(StrrefAssignmentEffect)));
    RecordProperty("prepared_object_assignments_bytes", int(sizeof(PreparedObjectAssignments)));
    initialize();
    ObjectFieldVersions other;
    ASSERT_TRUE(bind_object_field_versions(kernel::runtime(), texts, {}, other, error)) << error;
    kernel::Strings foreign{kernel::strings().allocator()};
    const auto selected = text();
    grant({}, {&selected, 1});
    auto batch = capture({}, {&selected, 1});
    batch.localized[0].desired_present = true;
    batch.localized[0].desired = "First";
    const auto bytes = native();
    const auto prior = effects;
    PreparedObjectAssignments prepared;
    EXPECT_FALSE(publish(prepared));
    {
        PreparedObjectAssignments discarded;
        ASSERT_TRUE(prepare(batch, discarded)) << error;
    }
    EXPECT_EQ(native(), bytes);
    ASSERT_TRUE(prepare(batch, prepared)) << error;
    batch.localized[0].desired = "Replacement";
    ASSERT_TRUE(prepare(batch, prepared)) << error;
    PreparedObjectAssignments moved{std::move(prepared)};
    EXPECT_FALSE(prepared.ready());
    PreparedObjectAssignments final;
    final = std::move(moved);
    EXPECT_FALSE(moved.ready());
    auto& alias = final;
    final = std::move(alias);
    const auto planned = final.effects();
    EXPECT_FALSE(publish_object_assignments(kernel::runtime(), kernel::strings(), primitive_versions, other, std::move(final), effects));
    EXPECT_FALSE(publish_object_assignments(kernel::runtime(), foreign, primitive_versions, text_versions, std::move(final), effects));
    EXPECT_TRUE(final.ready());
    EXPECT_EQ(final.effects(), planned);
    EXPECT_EQ(effects, prior);
    EXPECT_EQ(native(), bytes);
    EXPECT_TRUE(counters().empty());
    ASSERT_TRUE(publish(final));
    EXPECT_EQ(effects, planned);
    EXPECT_EQ(kernel::strings().to_locstring(reference(owner)).get(LanguageID::english), "Replacement");
    EXPECT_FALSE(publish(final));
    EXPECT_EQ(effects, planned);
    const auto empty = capture({}, {});
    ASSERT_TRUE(prepare(empty, final)) << error;
    ASSERT_TRUE(publish(final));
    EXPECT_FALSE(publish(final));
}
TEST_F(ObjectAssignments, ExactTextGrantsRejectBeforeAnyNativeContentRead)
{
    initialize();
    const auto number = primitive();
    const auto selected = text();
    grant({&number, 1}, {&selected, 1});
    auto batch = capture({&number, 1}, {&selected, 1});
    batch.localized[0].desired_present = true;
    batch.localized[0].desired = "New";
    batch.localized[0].version = 2; // Also stale; missing grants must reject first.
    batch.propsets.desired.integers = {4};
    const auto saved = batch;
    // Malformed native content would fail capture if admission touched it first.
    store(owner, TextRef{UINT32_MAX});
    for (auto denied : {text("inscription", LanguageID::french), strref(), text("label")}) {
        text_grants = {denied};
        reject(batch);
        EXPECT_NE(error.find("grant"), error.npos) << error;
        EXPECT_FALSE(capture_object_assignments(kernel::runtime(), kernel::strings(), primitives, texts, primitive_grants, text_grants,
            primitive_versions, text_versions, {&number, 1}, {&selected, 1}, batch, error));
        EXPECT_EQ(batch, saved);
        EXPECT_NE(error.find("grant"), error.npos) << error;
    }
    text_grants = {selected};
    primitive_grants.clear();
    reject(batch);
    EXPECT_NE(error.find("grant"), error.npos) << error;
}

TEST_F(ObjectAssignments, InvalidGrantShapesAndMalformedSelectorsPreserveEveryParticipant)
{
    initialize();
    const auto selected = text();
    const auto number = primitive();
    grant({&number, 1}, {&selected, 1});
    const auto initial = capture({&number, 1}, {&selected, 1});
    const auto valid_grants = text_grants;
    const auto later = text("label");
    for (const auto& invalid : std::vector<std::vector<TextFieldSelection>>{
             {}, {selected, selected}, {later, selected}, {{owner, 0, 0}}, {{owner, text_id("inscription"), 1}},
             {{owner, text_id("inscription"), 126}}, std::vector<TextFieldSelection>(propset_grants_limit + 1, selected)}) {
        text_grants = invalid;
        reject(initial);
    }
    text_grants = valid_grants;
    for (int mode = 0; mode < 15; ++mode) {
        SCOPED_TRACE(mode);
        auto batch = initial;
        auto& row = batch.localized[0];
        row.desired_present = true;
        row.desired = "New";
        batch.propsets.desired.integers = {8};
        if (mode == 0) { row.version = 0; }
        if (mode == 1) { row.version = 2; }
        if (mode == 2) { row.version = uint64_t{INT64_MAX} + 1; }
        if (mode == 3) { row.target.translation = UINT32_MAX; }
        if (mode == 4) { row.expected = "Absent nonempty"; }
        if (mode == 5) { row.desired_present = false; }
        if (mode == 6) { row.desired.assign(1, char(0xff)); }
        if (mode == 7) { row.desired.assign("bad\0text", 8); }
        if (mode == 8) { row.desired.assign(object_locstring_text_limit + 1, 'x'); }
        if (mode == 9) { batch.localized.push_back(row); }
        if (mode == 10) { row.desired.reserve(object_locstring_bytes_limit); }
        if (mode == 11) { batch.propsets.world = 42; }
        if (mode == 12) { ++batch.propsets.generation; }
        if (mode == 13) { row.target.field = UINT32_MAX; }
        if (mode == 14) { batch.localized.resize(object_locstring_batch_limit + 1, row); }
        reject(batch);
    }
}

TEST_F(ObjectAssignments, FullHandleStorageAndMappingEpochMismatchesRejectAtomically)
{
    initialize();
    const auto selected = text();
    grant({}, {&selected, 1});
    const auto initial = capture({}, {&selected, 1});
    const auto absent = kernel::objects().make<Item>()->handle();
    owners.push_back(absent);
    for (int mode = 0; mode < 7; ++mode) {
        auto batch = initial;
        auto& row = batch.localized[0];
        row.desired_present = true;
        row.desired = "Changed";
        if (mode == 0) { ++row.target.owner.version; }
        if (mode == 1) { row.target.owner.type = ObjectType::creature; }
        if (mode == 2) { row.target.owner = ObjectHandle{}; }
        if (mode == 3) { row.target.owner = absent; }
        if (mode == 4) { row.target.field = text_id("area"); }
        if (mode == 5) { row.target.field = 0; }
        if (mode == 6) { row.target.field = UINT32_MAX; }
        text_grants = {row.target};
        reject(batch);
    }
    text_grants = {selected};
    const auto current_texts = texts;
    const std::array declaration{TextAssignmentDefinition{"label", ObjectTextStorage::object_name}};
    ASSERT_TRUE(declare_text_assignments(kernel::runtime(), 41, 6, declaration, texts, error)) << error;
    reject(initial);
    texts = current_texts;
    auto* item = kernel::objects().get<Item>(owner);
    ASSERT_NE(item, nullptr);
    store(owner, TextRef{UINT32_MAX});
    reject(initial);
}

TEST_F(ObjectAssignments, SaturatedTextNoopsSucceedButChangedSelectorsRejectTheWholeMixedBatch)
{
    const auto selected = text();
    const TextSlotVersion seed{selected, INT64_MAX};
    initialize({&seed, 1});
    const auto number = primitive();
    grant({&number, 1}, {&selected, 1});
    auto batch = capture({&number, 1}, {&selected, 1});
    ASSERT_EQ(batch.localized[0].version, INT64_MAX);
    ASSERT_TRUE(apply(batch)) << error;
    EXPECT_TRUE(effects.localized.empty());
    batch.propsets.desired.integers = {5};
    batch.localized[0].desired_present = true;
    batch.localized[0].desired = "Changed";
    reject(batch);
    PreparedObjectAssignments prepared;
    AdmissionFailure failure = AdmissionFailure::none;
    EXPECT_FALSE(prepare(batch, prepared, &failure));
    EXPECT_EQ(failure, AdmissionFailure::capacity);
    batch.localized[0].desired_present = false;
    batch.localized[0].desired.clear();
    ASSERT_TRUE(prepare(batch, prepared, &failure)) << error;
    EXPECT_EQ(failure, AdmissionFailure::none);
    ASSERT_TRUE(publish(prepared)) << error;
    EXPECT_EQ(counter(selected), INT64_MAX);
    EXPECT_TRUE(effects.localized.empty());
    EXPECT_EQ(effects.propsets.fields.size(), 1);
}

TEST_F(ObjectAssignments, TextSeedRebindAndPruneKeepLiveCountersWithoutGrantsOrTranslations)
{
    const auto other = add_owner();
    const auto first = text(), second = text("label", LanguageID::french, false, other);
    const std::array seeds{TextSlotVersion{second, 11}, TextSlotVersion{first, 7}};
    initialize(seeds);
    EXPECT_TRUE(std::ranges::is_sorted(text_versions.rows(), {}, &TextSlotVersion::target));
    const auto saved = counters();
    EXPECT_FALSE(bind_object_field_versions(kernel::runtime(), texts, {}, text_versions, error));
    EXPECT_EQ(counters(), saved);
    ASSERT_TRUE(prune_object_field_versions(kernel::runtime(), texts, text_versions, error)) << error;
    EXPECT_EQ(counters(), saved);
    configure(41, 6);
    for (int mode = 0; mode < 6; ++mode) {
        auto bad = seeds;
        if (mode == 0) { bad[0].version = 1; }
        if (mode == 1) { bad[0].version = uint64_t{INT64_MAX} + 1; }
        if (mode == 2) { bad[0] = bad[1]; }
        if (mode == 3) { bad[0].target.translation = 1; }
        if (mode == 4) { bad[0].target.field = 0; }
        if (mode == 5) { ++bad[0].target.owner.version; }
        EXPECT_FALSE(bind_object_field_versions(kernel::runtime(), texts, bad, text_versions, error));
        EXPECT_EQ(counters(), saved);
        EXPECT_EQ(text_versions.generation(), 5);
    }
    EXPECT_FALSE(prune_object_field_versions(kernel::runtime(), texts, text_versions, error));
    ASSERT_TRUE(bind_object_field_versions(kernel::runtime(), texts, seeds, text_versions, error)) << error;
    kernel::objects().destroy(owner);
    const auto replacement = add_owner();
    ASSERT_NE(replacement, owner);
    ASSERT_TRUE(prune_object_field_versions(kernel::runtime(), texts, text_versions, error)) << error;
    ASSERT_EQ(text_versions.rows().size(), 1);
    EXPECT_EQ(text_versions.rows()[0], seeds[0]);
    EXPECT_EQ(counter(first), 1);
    EXPECT_EQ(counter(second), 11);
}
TEST_F(ObjectAssignments, ColdSeedsMayRestoreAggregateContentBeyondOneEditBatchBudget)
{
    while (owners.size() < 16) {
        add_owner();
    }
    LocString authored;
    const std::string value(object_locstring_text_limit, 'x');
    for (auto language : {LanguageID::english, LanguageID::french, LanguageID::german, LanguageID::italian}) {
        ASSERT_TRUE(authored.add(language, value));
    }
    std::vector<TextSlotVersion> seeds;
    size_t aggregate_bytes = 0;
    for (auto object : owners) {
        auto* item = kernel::objects().get<Item>(object);
        ASSERT_NE(item, nullptr);
        item->name = authored;
        store(object, kernel::strings().make_text_ref(authored));
        aggregate_bytes += 2 * authored.retained_bytes();
        seeds.push_back({text("label", LanguageID::english, false, object), 2});
        seeds.push_back({text("inscription", LanguageID::english, false, object), 2});
    }
    ASSERT_GT(aggregate_bytes, object_locstring_bytes_limit);
    initialize(seeds);
    EXPECT_EQ(text_versions.rows().size(), seeds.size());
    for (const auto& row : seeds) {
        EXPECT_EQ(counter(row.target), 2);
    }
}

TEST_F(ObjectAssignments, NewTextRowsMergeAroundRetainedCountersAndExistingUpdatesRetainStorage)
{
    const auto en = text(), fr = text("inscription", LanguageID::french), de = text("inscription", LanguageID::german);
    const auto label = text("label"), label_fr = text("label", LanguageID::french);
    const std::array seeds{TextSlotVersion{fr, 9}, TextSlotVersion{label, 5}};
    initialize(seeds);
    const std::array selected{label_fr, de, label, en, fr};
    const auto number = primitive();
    grant({&number, 1}, selected);
    auto batch = capture({&number, 1}, selected);
    batch.propsets.desired.integers = {1};
    for (auto& row : batch.localized) {
        row.desired_present = true;
        row.desired = "Changed";
    }
    ASSERT_TRUE(apply(batch)) << error;
    EXPECT_TRUE(std::ranges::is_sorted(text_versions.rows(), {}, &TextSlotVersion::target));
    EXPECT_EQ(counters().size(), 5);
    EXPECT_EQ(counter(en), 2);
    EXPECT_EQ(counter(fr), 10);
    EXPECT_EQ(counter(de), 2);
    EXPECT_EQ(counter(label), 6);
    EXPECT_EQ(counter(label_fr), 2);
    const auto* storage = text_versions.rows().data();
    batch = capture({&number, 1}, selected);
    batch.propsets.desired.integers = {2};
    for (auto& row : batch.localized) {
        row.desired = "Again";
    }
    ASSERT_TRUE(apply(batch)) << error;
    EXPECT_EQ(text_versions.rows().data(), storage);
    EXPECT_EQ(counter(fr), 11);
    EXPECT_EQ(counter(label), 7);
}

TEST_F(ObjectAssignments, FullTextCapacityPreservesPrimitiveCapacityAndAllowsTrackedChangesAndNoops)
{
    while (owners.size() < object_field_versions_limit / 40 + 1) {
        add_owner();
    }
    const std::array languages{LanguageID::english, LanguageID::french, LanguageID::german, LanguageID::italian,
        LanguageID::spanish, LanguageID::polish, LanguageID::korean, LanguageID::chinese_traditional,
        LanguageID::chinese_simplified, LanguageID::japanese};
    std::vector<TextSlotVersion> seeds;
    seeds.reserve(object_field_versions_limit);
    for (size_t i = 0; i < object_field_versions_limit / 40; ++i) {
        for (const std::string_view name : {"inscription", "label"}) {
            for (auto language : languages) {
                seeds.push_back({text(name, language, false, owners[i]), 2});
                if (Language::has_feminine(language)) { seeds.push_back({text(name, language, true, owners[i]), 2}); }
            }
            seeds.push_back({strref(name, owners[i]), 2});
        }
    }
    ASSERT_EQ(seeds.size(), object_field_versions_limit);
    initialize(seeds);
    RecordProperty("text_slot_version_row_bytes", int(sizeof(TextSlotVersion)));
    EXPECT_EQ(text_versions.rows().size(), object_field_versions_limit);
    EXPECT_TRUE(primitive_versions.rows().empty());
    const auto tracked = text();
    const auto untouched = text("inscription", LanguageID::english, false, owners.back());
    const std::array selected{tracked, untouched};
    const auto number = primitive();
    grant({&number, 1}, selected);
    auto batch = capture({&number, 1}, selected);
    batch.propsets.desired.integers = {7};
    batch.localized[0].desired_present = true;
    batch.localized[0].desired = "Tracked";
    ASSERT_TRUE(apply(batch)) << error;
    EXPECT_EQ(counter(tracked), 3);
    EXPECT_EQ(counter(untouched), 1);
    EXPECT_EQ(text_versions.rows().size(), object_field_versions_limit);
    EXPECT_EQ(primitive_versions.rows().size(), 1);
    auto overflow = capture({&number, 1}, selected);
    overflow.propsets.desired.integers = {9};
    overflow.localized[0].desired = "Retained change";
    overflow.localized[1].desired_present = true;
    overflow.localized[1].desired = "Needs new slot";
    reject(overflow);
    EXPECT_EQ(counter(tracked), 3);
    EXPECT_EQ(counter(untouched), 1);
    ASSERT_TRUE(apply(capture({}, {&untouched, 1}))) << error;
    ASSERT_TRUE(apply(capture({}, {}))) << error;
    EXPECT_EQ(text_versions.rows().size(), object_field_versions_limit);
    ASSERT_TRUE(kernel::objects().components().set_position(owner, glm::vec3{0.0f}));
    const ObjectSpatialTarget position{owner, ObjectSpatialField::position};
    auto spatial = capture({}, {});
    spatial.spatial.push_back({position, 1, glm::vec3{0.0f}, glm::vec3{1.0f}});
    PreparedObjectAssignments prepared;
    AdmissionFailure failure;
    EXPECT_FALSE(prepare(spatial, prepared, &failure, {&position, 1}));
    EXPECT_EQ(failure, AdmissionFailure::capacity);
    EXPECT_TRUE(text_versions.spatial_rows().empty());
    EXPECT_EQ(kernel::objects().components().find_spatial(owner)->position, glm::vec3{0.0f});
}

TEST_F(ObjectAssignments, MaximumMixedBatchRetainsAllPrimitiveAndTextEffectsWithinSixteenOwners)
{
    while (owners.size() < propset_snapshot_objects_limit) {
        add_owner();
    }
    initialize();
    std::vector<PropsetRequestedField> selected;
    std::vector<TextFieldSelection> translations;
    const std::array languages{LanguageID::english, LanguageID::french, LanguageID::german, LanguageID::italian,
        LanguageID::spanish, LanguageID::polish, LanguageID::korean, LanguageID::japanese};
    for (auto object : owners) {
        ASSERT_EQ(kernel::runtime().get_or_create_propset_ref(kernel::runtime().type_id(grid_name, false), object).storage, ValueStorage::propset);
        for (uint32_t first = 0; first < 1024; first += propset_snapshot_page_limit) {
            selected.push_back(primitive("cells", first, propset_snapshot_page_limit, object));
        }
        for (auto language : languages) {
            translations.push_back(text("inscription", language, false, object));
        }
    }
    ASSERT_EQ(selected.size(), propset_snapshot_fields_limit);
    ASSERT_EQ(translations.size(), object_locstring_batch_limit);
    grant(selected, translations);
    auto batch = capture(selected, translations);
    ASSERT_EQ(batch.propsets.desired.integers.size(), propset_assignment_elements_limit);
    std::ranges::fill(batch.propsets.desired.integers, 3);
    for (auto& row : batch.localized) {
        row.desired_present = true;
        row.desired = "New";
    }
    ASSERT_TRUE(apply(batch)) << error;
    ASSERT_EQ(effects.propsets.fields.size(), propset_assignment_elements_limit);
    ASSERT_EQ(effects.localized.size(), object_locstring_batch_limit);
    EXPECT_EQ(primitive_versions.rows().size(), propset_assignment_elements_limit);
    EXPECT_EQ(text_versions.rows().size(), object_locstring_batch_limit);
    const auto recaptured = capture(selected, translations);
    EXPECT_EQ(recaptured.propsets.expected.integers, batch.propsets.desired.integers);
    for (const auto& row : recaptured.localized) {
        EXPECT_EQ(row.version, 2);
        EXPECT_EQ(row.expected, "New");
    }
    ObjectAssignmentBatch reverse;
    ASSERT_TRUE(reverse_object_assignments(primitives, texts, effects, reverse, error)) << error;
    ASSERT_EQ(reverse.propsets.elements.size(), propset_assignment_elements_limit);
    ASSERT_EQ(reverse.propsets.fields.size(), propset_snapshot_objects_limit);
    ASSERT_EQ(reverse.localized.size(), object_locstring_batch_limit);
    for (const auto& row : reverse.propsets.fields) {
        EXPECT_EQ(row.first, 0);
        EXPECT_EQ(row.count, 1024);
        EXPECT_EQ(row.total, 1024);
    }
    ASSERT_TRUE(apply(reverse)) << error;
    EXPECT_EQ(effects.propsets.fields.size(), propset_assignment_elements_limit);
    EXPECT_EQ(effects.localized.size(), object_locstring_batch_limit);
    const auto restored = capture(selected, translations);
    EXPECT_TRUE(std::ranges::all_of(restored.propsets.expected.integers, [](int32_t value) { return value == 0; }));
    for (const auto& row : restored.localized) {
        EXPECT_FALSE(row.expected_present);
        EXPECT_TRUE(row.expected.empty());
        EXPECT_EQ(row.version, 3);
    }
    ASSERT_TRUE(reverse_object_assignments(primitives, texts, effects, reverse, error)) << error;
    ASSERT_TRUE(apply(reverse)) << error;
    const auto reapplied = capture(selected, translations);
    EXPECT_EQ(reapplied.propsets.expected.integers, recaptured.propsets.expected.integers);
    for (const auto& row : reapplied.localized) {
        EXPECT_EQ(row.expected, "New");
        EXPECT_EQ(row.version, 4);
    }
    const auto seventeenth = add_owner();
    const auto extra = primitive("number", 0, 1, seventeenth);
    grant({&extra, 1}, translations);
    auto output = recaptured;
    EXPECT_FALSE(capture_object_assignments(kernel::runtime(), kernel::strings(), primitives, texts, primitive_grants, text_grants,
        primitive_versions, text_versions, {&extra, 1}, translations, output, error));
    EXPECT_EQ(output, recaptured);
    EXPECT_NE(error.find("16 combined owners"), error.npos) << error;
}

TEST_F(ObjectAssignments, FragmentedCompensationPreservesForeignGapsAndNeedsOnlySelectedGrants)
{
    initialize();
    ASSERT_EQ(kernel::runtime().get_or_create_propset_ref(kernel::runtime().type_id(grid_name, false), owner).storage, ValueStorage::propset);
    std::vector<PropsetRequestedField> pages;
    for (uint32_t first = 0; first < 1024; first += propset_snapshot_page_limit) {
        pages.push_back(primitive("cells", first, propset_snapshot_page_limit));
    }
    const std::array selected{text(), text("label"), strref()};
    grant(pages, selected);
    auto forward = capture(pages, selected);
    for (size_t i = 0; i < forward.propsets.desired.integers.size(); i += 2) {
        forward.propsets.desired.integers[i] = 10;
    }
    forward.localized[0].desired_present = true;
    forward.localized[0].desired = "Inscribed";
    forward.localized[1].desired = "Renamed";
    forward.strrefs[0].desired = 0x80000000u;
    ASSERT_TRUE(apply(forward)) << error;
    ASSERT_EQ(effects.propsets.fields.size(), 512);
    ObjectAssignmentBatch reverse;
    ASSERT_TRUE(reverse_object_assignments(primitives, texts, effects, reverse, error)) << error;
    ASSERT_EQ(reverse.propsets.fields.size(), 1);
    ASSERT_EQ(reverse.propsets.elements.size(), 512);
    EXPECT_EQ(reverse.propsets.fields[0].first, 0);
    EXPECT_EQ(reverse.propsets.fields[0].count, 512);
    for (uint32_t i = 0; i < 512; ++i) {
        EXPECT_EQ(reverse.propsets.elements[i], i * 2);
    }

    const auto gap = primitive("cells", 1);
    auto foreign = capture({&gap, 1}, {});
    foreign.propsets.desired.integers = {77};
    ASSERT_TRUE(apply(foreign)) << error;
    const auto foreign_effect = effects.propsets.fields[0];
    std::vector<PropsetRequestedField> exact;
    for (uint32_t i = 0; i < 1024; i += 2) {
        exact.push_back(primitive("cells", i));
    }
    grant(exact, selected);
    ASSERT_TRUE(apply(reverse)) << error;
    ASSERT_EQ(effects.propsets.fields.size(), 512);
    for (const auto& row : effects.propsets.fields) {
        EXPECT_EQ(row.element % 2, 0);
        EXPECT_EQ(row.before_version, 2);
        EXPECT_EQ(row.after_version, 3);
    }
    const auto undone = effects;
    grant(pages, selected);
    const auto restored = capture(pages, selected);
    for (size_t i = 0; i < restored.propsets.expected.integers.size(); ++i) {
        EXPECT_EQ(restored.propsets.expected.integers[i], i == 1 ? 77 : 0);
        EXPECT_EQ(restored.propsets.versions[i], i % 2 == 0 ? 3 : (i == 1 ? foreign_effect.after_version : 1));
    }
    EXPECT_FALSE(restored.localized[0].expected_present);
    EXPECT_EQ(restored.localized[1].expected, "Label");
    EXPECT_EQ(restored.strrefs[0].expected, UINT32_MAX);
    ASSERT_TRUE(reverse_object_assignments(primitives, texts, undone, reverse, error)) << error;
    grant(exact, selected);
    ASSERT_TRUE(apply(reverse)) << error;
    grant(pages, selected);
    const auto redone = capture(pages, selected);
    for (size_t i = 0; i < redone.propsets.expected.integers.size(); ++i) {
        EXPECT_EQ(redone.propsets.expected.integers[i], i % 2 == 0 ? 10 : (i == 1 ? 77 : 0));
    }
    EXPECT_EQ(redone.localized[0].expected, "Inscribed");
    EXPECT_EQ(redone.localized[1].expected, "Renamed");
    EXPECT_EQ(redone.strrefs[0].expected, 0x80000000u);
}

TEST_F(ObjectAssignments, SparseMixedLateFailurePreservesTheReadyCompensation)
{
    initialize();
    ASSERT_EQ(kernel::runtime().get_or_create_propset_ref(kernel::runtime().type_id(grid_name, false), owner).storage, ValueStorage::propset);
    const auto cells = primitive("cells", 0, 8);
    const std::array selected{text(), text("label"), strref()};
    grant({&cells, 1}, selected);
    auto forward = capture({&cells, 1}, selected);
    forward.propsets.desired.integers = {11, 0, 22, 0, 33, 0, 44, 0};
    forward.localized[0].desired_present = true;
    forward.localized[0].desired = "Inscribed";
    forward.localized[1].desired = "Renamed";
    forward.strrefs[0].desired = 0x80000000u;
    ASSERT_TRUE(apply(forward)) << error;
    ObjectAssignmentBatch reverse;
    ASSERT_TRUE(reverse_object_assignments(primitives, texts, effects, reverse, error)) << error;
    PreparedObjectAssignments ready;
    ASSERT_TRUE(prepare(reverse, ready)) << error;
    const auto planned = ready.effects();
    const auto bytes = native();
    const auto labels = names();
    const auto text_rows = counters();
    const auto primitive_rows = primitive_counters();
    const auto count = kernel::strings().authoring_text_ref_count();
    const auto retained = kernel::strings().authoring_text_bytes();
    for (int mode = 0; mode < 6; ++mode) {
        SCOPED_TRACE(mode);
        auto invalid = reverse;
        if (mode == 0) { invalid.propsets.expected.integers.back() = -99; }
        if (mode == 1) { ++invalid.propsets.versions.back(); }
        if (mode == 2) { invalid.localized.back().expected = "Wrong"; }
        if (mode == 3) { ++invalid.localized.back().version; }
        if (mode == 4) { --invalid.strrefs.back().expected; }
        if (mode == 5) { invalid.propsets.elements.back() = invalid.propsets.elements.front(); }
        EXPECT_FALSE(prepare(invalid, ready)) << mode;
        EXPECT_FALSE(error.empty());
        EXPECT_TRUE(ready.ready());
        EXPECT_EQ(ready.effects(), planned);
        EXPECT_EQ(native(), bytes);
        EXPECT_EQ(names(), labels);
        EXPECT_EQ(counters(), text_rows);
        EXPECT_EQ(primitive_counters(), primitive_rows);
        EXPECT_EQ(kernel::strings().authoring_text_ref_count(), count);
        EXPECT_EQ(kernel::strings().authoring_text_bytes(), retained);
    }
    ASSERT_TRUE(publish(ready));
    EXPECT_EQ(effects, planned);
    const auto restored = capture({&cells, 1}, selected);
    EXPECT_TRUE(std::ranges::all_of(restored.propsets.expected.integers, [](int32_t value) { return value == 0; }));
    EXPECT_FALSE(restored.localized[0].expected_present);
    EXPECT_EQ(restored.localized[1].expected, "Label");
    EXPECT_EQ(restored.strrefs[0].expected, UINT32_MAX);
}

TEST_F(ObjectAssignments, SparseCompensationDoesNotRefreshGuardsForPrimitiveOrTextABA)
{
    initialize();
    const auto number = primitive();
    const auto selected = text("label");
    grant({&number, 1}, {&selected, 1});
    auto forward = capture({&number, 1}, {&selected, 1});
    forward.propsets.desired.integers = {19};
    forward.localized[0].desired = "Renamed";
    ASSERT_TRUE(apply(forward)) << error;
    ObjectAssignmentBatch reverse;
    ASSERT_TRUE(reverse_object_assignments(primitives, texts, effects, reverse, error)) << error;
    ASSERT_EQ(reverse.propsets.elements, std::vector<uint32_t>{0});
    for (int32_t value : {33, 19}) {
        auto foreign = capture({&number, 1}, {});
        foreign.propsets.desired.integers = {value};
        ASSERT_TRUE(apply(foreign)) << error;
    }
    reject(reverse);
    EXPECT_NE(error.find("version"), error.npos) << error;
    // Isolate the text selection without refreshing either stale guard.
    reverse.propsets.fields.clear();
    reverse.propsets.elements.clear();
    reverse.propsets.versions.clear();
    reverse.propsets.expected = {};
    reverse.propsets.desired = {};
    for (const std::string value : {"Other", "Renamed"}) {
        auto foreign = capture({}, {&selected, 1});
        foreign.localized[0].desired = value;
        ASSERT_TRUE(apply(foreign)) << error;
    }
    reject(reverse);
    EXPECT_NE(error.find("version"), error.npos) << error;
    EXPECT_EQ(capture({&number, 1}, {}).propsets.expected.integers, std::vector<int32_t>{19});
    EXPECT_EQ(capture({}, {&selected, 1}).localized[0].expected, "Renamed");
}

TEST_F(ObjectAssignments, ReversalOwnsTypedValuesAndUsesEachAcceptedTransitionsVersions)
{
    initialize();
    const std::array numbers{primitive("number"), primitive("phase"), primitive("enabled")};
    const std::array selected{text(), text("label"), strref()};
    grant(numbers, selected);
    auto forward = capture(numbers, selected);
    forward.propsets.desired.integers = {-17};
    forward.propsets.desired.reals = {-0.0f};
    forward.propsets.desired.booleans = {1};
    forward.localized[0].desired_present = true;
    forward.localized[0].desired = "";
    forward.localized[1].desired = std::string(128, 'x');
    forward.strrefs[0].desired = 0x80000000u;
    ASSERT_TRUE(apply(forward)) << error;
    auto accepted = effects;
    ObjectAssignmentBatch reverse;
    ASSERT_TRUE(reverse_object_assignments(primitives, texts, accepted, reverse, error)) << error;
    ASSERT_EQ(reverse.propsets.elements.size(), 3);
    ASSERT_EQ(reverse.propsets.expected.reals.size(), 1);
    EXPECT_EQ(std::bit_cast<uint32_t>(reverse.propsets.expected.reals[0]), std::bit_cast<uint32_t>(-0.0f));
    EXPECT_EQ(std::bit_cast<uint32_t>(reverse.propsets.desired.reals[0]), std::bit_cast<uint32_t>(0.0f));
    EXPECT_EQ(reverse.propsets.expected.integers, std::vector<int32_t>{-17});
    EXPECT_EQ(reverse.propsets.desired.integers, std::vector<int32_t>{0});
    EXPECT_EQ(reverse.propsets.expected.booleans, std::vector<uint8_t>{1});
    EXPECT_EQ(reverse.propsets.desired.booleans, std::vector<uint8_t>{0});
    accepted = {};
    effects = {};
    ASSERT_TRUE(apply(reverse)) << error;
    const auto undone = capture(numbers, selected);
    EXPECT_EQ(std::bit_cast<uint32_t>(undone.propsets.expected.reals[0]), std::bit_cast<uint32_t>(0.0f));
    EXPECT_FALSE(undone.localized[0].expected_present);
    EXPECT_EQ(undone.localized[1].expected, "Label");
    EXPECT_EQ(undone.strrefs[0].expected, UINT32_MAX);
    ASSERT_TRUE(reverse_object_assignments(primitives, texts, effects, reverse, error)) << error;
    EXPECT_TRUE(std::ranges::all_of(reverse.propsets.versions, [](uint64_t value) { return value == 3; }));
    ASSERT_TRUE(apply(reverse)) << error;
    const auto redone = capture(numbers, selected);
    EXPECT_EQ(redone.propsets.expected.integers, forward.propsets.desired.integers);
    EXPECT_EQ(std::bit_cast<uint32_t>(redone.propsets.expected.reals[0]), std::bit_cast<uint32_t>(-0.0f));
    EXPECT_EQ(redone.propsets.expected.booleans, forward.propsets.desired.booleans);
    EXPECT_TRUE(redone.localized[0].expected_present);
    EXPECT_TRUE(redone.localized[0].expected.empty());
    EXPECT_EQ(redone.localized[1].expected, std::string(128, 'x'));
    EXPECT_EQ(redone.strrefs[0].expected, 0x80000000u);
}

TEST_F(ObjectAssignments, MalformedCompensationEffectsNeverReplaceThePriorOutput)
{
    initialize();
    const std::array numbers{primitive("number"), primitive("phase"), primitive("enabled")};
    const std::array selected{text(), text("label"), strref()};
    grant(numbers, selected);
    auto forward = capture(numbers, selected);
    forward.propsets.desired.integers = {11};
    forward.propsets.desired.reals = {1.5f};
    forward.propsets.desired.booleans = {1};
    forward.localized[0].desired_present = true;
    forward.localized[0].desired = "Inscribed";
    forward.localized[1].desired = "Renamed";
    forward.strrefs[0].desired = 0x80000000u;
    ASSERT_TRUE(apply(forward)) << error;
    const auto accepted = effects;
    ObjectAssignmentBatch output;
    ASSERT_TRUE(reverse_object_assignments(primitives, texts, accepted, output, error)) << error;
    const auto saved = output;
    const auto bytes = native();
    const auto labels = names();
    const auto text_rows = counters();
    const auto primitive_rows = primitive_counters();
    for (int mode = 0; mode < 31; ++mode) {
        SCOPED_TRACE(mode);
        auto invalid = accepted;
        auto& number = invalid.propsets.fields[0];
        if (mode == 0) { invalid.propsets.world = 0; }
        if (mode == 1) { ++invalid.propsets.generation; }
        if (mode == 2) { number.target.schema = 0; }
        if (mode == 3) { number.target.field = UINT32_MAX; }
        if (mode == 4) { number.element = 1; }
        if (mode == 5) { number.offset = 1; }
        if (mode == 6) { number.before_version = 0; }
        if (mode == 7) { number.after_version = number.before_version; }
        if (mode == 8) { number.after_version = uint64_t{INT64_MAX} + 1; }
        if (mode == 9) { invalid.propsets.fields.push_back(number); }
        if (mode == 10) { invalid.propsets.after.integers = invalid.propsets.before.integers; }
        if (mode == 11) { invalid.propsets.after.integers.clear(); }
        if (mode == 12) { invalid.propsets.before.integers.push_back(2); }
        if (mode == 13) { invalid.propsets.after.reals[0] = std::numeric_limits<float>::infinity(); }
        if (mode == 14) { invalid.propsets.after.booleans[0] = 2; }
        if (mode == 15) { number.primitive = PropsetPrimitive::real; }
        if (mode == 16) { invalid.localized.push_back(invalid.localized[0]); }
        if (mode == 17) { invalid.localized[0].desired.assign(1, char(0xff)); }
        if (mode == 18) { invalid.localized[0].expected = "Absent"; }
        if (mode == 19) { invalid.localized[0].target.translation = UINT32_MAX; }
        if (mode == 20) { invalid.localized[0].after_version = invalid.localized[0].before_version; }
        if (mode == 21) { invalid.localized[0].target.field = UINT32_MAX; }
        if (mode == 22) {
            invalid.localized[0].desired_present = false;
            invalid.localized[0].desired.clear();
        }
        if (mode == 23) { invalid.strrefs[0].desired = invalid.strrefs[0].expected; }
        if (mode == 24) { invalid.strrefs[0].after_version = 0; }
        if (mode == 25) { invalid.strrefs[0].target.field = 0; }
        if (mode == 26) { invalid.strrefs.push_back(invalid.strrefs[0]); }
        if (mode == 27) { invalid.localized[0].desired.reserve(object_locstring_bytes_limit); }
        if (mode == 28) { invalid.propsets.fields.resize(propset_assignment_elements_limit + 1, number); }
        if (mode == 29) { invalid.localized.resize(object_locstring_batch_limit + 1, invalid.localized[0]); }
        if (mode == 30) { number.target.owner = ObjectHandle{}; }
        EXPECT_FALSE(reverse_object_assignments(primitives, texts, invalid, output, error)) << mode;
        EXPECT_FALSE(error.empty());
        EXPECT_EQ(output, saved);
        EXPECT_EQ(native(), bytes);
        EXPECT_EQ(names(), labels);
        EXPECT_EQ(counters(), text_rows);
        EXPECT_EQ(primitive_counters(), primitive_rows);
    }
}

TEST_F(ObjectAssignments, ReplacementRuntimeRejectsPreparedMixedStorageWithoutDereferencingOldBorrows)
{
    initialize();
    const auto selected = text();
    const auto number = primitive();
    grant({&number, 1}, {&selected, 1});
    auto batch = capture({&number, 1}, {&selected, 1});
    batch.propsets.desired.integers = {19};
    batch.localized[0].desired_present = true;
    batch.localized[0].desired = "Changed";
    PreparedObjectAssignments prepared;
    ASSERT_TRUE(prepare(batch, prepared)) << error;
    const auto planned = prepared.effects();
    const auto prior = effects;
    const auto generation = primitive_versions.runtime_generation();
    owners.clear();
    kernel::services().shutdown();
    kernel::services().start();
    schema = kernel::runtime().type_id(schema_name, false);
    const auto replacement = add_owner();
    EXPECT_FALSE(publish(prepared));
    EXPECT_TRUE(prepared.ready());
    EXPECT_EQ(prepared.effects(), planned);
    EXPECT_EQ(effects, prior);
    EXPECT_TRUE(text_versions.rows().empty());
    EXPECT_TRUE(primitive_versions.rows().empty());
    EXPECT_EQ(kernel::objects().get<Item>(replacement)->name.get(LanguageID::english), "Label");
    EXPECT_FALSE(prune_object_field_versions(kernel::runtime(), texts, text_versions, error));
    configure();
    EXPECT_NE(texts.runtime_generation(), generation);
    EXPECT_FALSE(bind_object_field_versions(kernel::runtime(), texts, {}, text_versions, error));
    prepared = PreparedObjectAssignments{}; // Discard expired borrows without reads.
    configure(41, 6);
    ASSERT_TRUE(bind_object_field_versions(kernel::runtime(), texts, {}, text_versions, error)) << error;
}

TEST_F(ObjectAssignments, PlainStringsCaptureAndPublishWithExistingPartitions)
{
    initialize();
    const auto number = primitive();
    const std::array selected{TextFieldSelection{owner, text_id("comment"), plain_text_selector}, text("label"),
        TextFieldSelection{owner, text_id("tag"), plain_text_selector}};
    grant(std::span{&number, 1}, selected);
    auto batch = capture(std::span{&number, 1}, selected);
    ASSERT_EQ(batch.strings.size(), 2u);
    ASSERT_EQ(batch.localized.size(), 1u);
    EXPECT_EQ(batch.strings[0].target.field, text_id("comment"));
    EXPECT_EQ(batch.strings[1].target.field, text_id("tag"));
    EXPECT_EQ(batch.strings[0].version, 1u);
    EXPECT_TRUE(batch.strings[0].expected.empty());
    ASSERT_TRUE(apply(batch)) << error;
    EXPECT_TRUE(effects.strings.empty());
    EXPECT_TRUE(counters().empty());
    batch.strings[0].desired = "Author comment";
    batch.strings[1].desired = "edited_tag";
    batch.localized[0].desired = "Changed label";
    batch.propsets.desired.integers[0] = 42;
    PreparedObjectAssignments prepared;
    ASSERT_TRUE(prepare(batch, prepared)) << error;
    auto* object = kernel::objects().get_object_base(owner);
    EXPECT_TRUE(object->comment.empty());
    EXPECT_EQ(kernel::objects().get_by_tag("edited_tag"), nullptr);
    ASSERT_TRUE(publish(prepared));
    EXPECT_EQ(object->comment, "Author comment");
    EXPECT_EQ(object->name.get(LanguageID::english), "Changed label");
    EXPECT_EQ(kernel::objects().get_by_tag("edited_tag"), object);
    ASSERT_EQ(effects.strings.size(), 2u);
    EXPECT_EQ(effects.strings[0].before_version, 1u);
    EXPECT_EQ(effects.strings[0].after_version, 2u);
    EXPECT_EQ(counter(selected[0]), 2u);
    EXPECT_EQ(counter(selected[2]), 2u);
    ObjectAssignmentBatch reversed;
    ASSERT_TRUE(reverse_object_assignments(primitives, texts, effects, reversed, error)) << error;
    ASSERT_TRUE(apply(reversed)) << error;
    EXPECT_TRUE(object->comment.empty());
    EXPECT_FALSE(object->tag);
    EXPECT_EQ(object->name.get(LanguageID::english), "Label");
    EXPECT_EQ(kernel::objects().get_by_tag("edited_tag"), nullptr);
    EXPECT_EQ(counter(selected[0]), 3u);
}

TEST_F(ObjectAssignments, PlainStringReversalPreservesDisjointEditAndRejectsOldVersion)
{
    initialize();
    const TextFieldSelection tag{owner, text_id("tag"), plain_text_selector};
    const TextFieldSelection comment{owner, text_id("comment"), plain_text_selector};
    const std::array grants{tag, comment};
    grant({}, grants);
    auto a = capture({}, std::span{&tag, 1});
    a.strings[0].desired = "A";
    const auto stale = a;
    ASSERT_TRUE(apply(a)) << error;
    const auto effect_a = effects;
    auto b = capture({}, std::span{&comment, 1});
    b.strings[0].desired = "B";
    ASSERT_TRUE(apply(b)) << error;
    ObjectAssignmentBatch inverse;
    ASSERT_TRUE(reverse_object_assignments(primitives, texts, effect_a, inverse, error)) << error;
    ASSERT_TRUE(apply(inverse)) << error;
    auto* object = kernel::objects().get_object_base(owner);
    EXPECT_FALSE(object->tag);
    EXPECT_EQ(object->comment, "B");
    EXPECT_EQ(counter(tag), 3u);
    EXPECT_EQ(counter(comment), 2u);
    PreparedObjectAssignments prepared;
    AdmissionFailure failure = AdmissionFailure::none;
    EXPECT_FALSE(prepare(stale, prepared, &failure));
    EXPECT_EQ(failure, AdmissionFailure::conflict);
    EXPECT_FALSE(object->tag);
    EXPECT_EQ(object->comment, "B");
    ObjectFieldVersions seeded;
    ASSERT_TRUE(bind_object_field_versions(kernel::runtime(), texts, counters(), seeded, error)) << error;
    EXPECT_EQ(std::vector<TextSlotVersion>(seeded.rows().begin(), seeded.rows().end()), counters());
}

TEST_F(ObjectAssignments, PlainStringValidationRequiresDurableObjectBindings)
{
    initialize();
    const TextFieldSelection tag{owner, text_id("tag"), plain_text_selector};
    grant({}, std::span{&tag, 1});
    auto batch = capture({}, std::span{&tag, 1});
    batch.strings[0].desired = "new_tag";
    for (const auto& invalid : {std::string{"x\0y", 3}, std::string{"\xc0\xaf", 2},
             std::string(object_locstring_text_limit + 1, 'x')}) {
        auto changed = batch;
        changed.strings[0].desired = invalid;
        reject(changed);
        EXPECT_FALSE(kernel::objects().get_object_base(owner)->tag);
    }
    auto changed = batch;
    changed.strings[0].target.field = text_id("label");
    reject(changed);
    changed = batch;
    changed.strings.push_back(changed.strings[0]);
    reject(changed);
    changed = batch;
    changed.strings[0].version = 0;
    reject(changed);
    grant({}, {});
    reject(batch);
    grant({}, std::span{&tag, 1});
    WorkspaceIntent intent;
    intent.store_token.assign(64, 'a');
    intent.stream = intent.sequence = 1;
    intent.assignments = batch;
    std::string bytes = "retained";
    ASSERT_TRUE(encode_workspace_intents(std::span{&intent, 1}, std::span{&bytes, 1}, error)) << error;
    EXPECT_EQ(bytes[4], 1);
    ASSERT_TRUE(apply(batch)) << error;
    WorkspaceObjectOperations operations;
    operations.profile = "retained";
    EXPECT_FALSE(capture_workspace_operations(kernel::runtime(), primitives, texts, {}, effects, operations, error));
    EXPECT_EQ(operations.profile, "retained");
    EXPECT_FALSE(error.empty());
}

} // namespace

TEST_F(ObjectAssignments, SpatialCaptureRequiresExactGrantsAndReadsSeededVersions)
{
    initialize();
    ASSERT_TRUE(kernel::objects().components().set_position(owner, glm::vec3{3.0f}));
    const std::array grants{ObjectSpatialTarget{owner, ObjectSpatialField::position},
        ObjectSpatialTarget{owner, ObjectSpatialField::orientation}, ObjectSpatialTarget{owner, ObjectSpatialField::scale}};
    ObjectAssignmentBatch captured;
    const auto capture_spatial = [&](std::span<const ObjectSpatialTarget> allowed, std::span<const ObjectSpatialTarget> selected) {
        return capture_object_assignments(kernel::runtime(), kernel::strings(), primitives, texts, {}, {},
            primitive_versions, text_versions, {}, {}, captured, error, allowed, selected);
    };
    ASSERT_TRUE(capture_spatial(grants, grants)) << error;
    ASSERT_EQ(captured.spatial.size(), 3u);
    EXPECT_EQ(captured.spatial[0].expected, glm::vec3{3.0f});
    EXPECT_EQ(captured.spatial[0].desired, captured.spatial[0].expected);
    EXPECT_EQ(captured.spatial[0].version, 1u);
    ObjectFieldVersions seeded;
    const std::array seeds{SpatialSlotVersion{grants[2], 9}, SpatialSlotVersion{grants[0], 7}};
    ASSERT_TRUE(bind_object_field_versions(kernel::runtime(), texts, {}, seeded, error, seeds)) << error;
    text_versions = std::move(seeded);
    ASSERT_TRUE(capture_spatial(grants, grants)) << error;
    EXPECT_EQ(captured.spatial[0].version, 7u);
    EXPECT_EQ(captured.spatial[1].version, 1u);
    EXPECT_EQ(captured.spatial[2].version, 9u);
    const auto before = captured;
    EXPECT_FALSE(capture_spatial({}, grants));
    EXPECT_EQ(captured, before);
    auto duplicate = grants;
    duplicate[1] = duplicate[0];
    EXPECT_FALSE(capture_spatial(duplicate, grants));
    EXPECT_FALSE(capture_spatial(grants, duplicate));
    auto unordered = grants;
    std::swap(unordered[0], unordered[2]);
    EXPECT_FALSE(capture_spatial(unordered, grants));
    EXPECT_EQ(captured, before);
    configure(41, 6);
    EXPECT_FALSE(capture_spatial(grants, grants));
    EXPECT_EQ(captured, before);
}

TEST_F(ObjectAssignments, SpatialSeedsAreAtomicAndPruneOnlyDeadOwners)
{
    initialize();
    const auto second = add_owner();
    ASSERT_TRUE(kernel::objects().components().set_position(owner, glm::vec3{0.0f}));
    ASSERT_TRUE(kernel::objects().components().set_position(second, glm::vec3{0.0f}));
    const std::array seeds{SpatialSlotVersion{{owner, ObjectSpatialField::position}, 2},
        SpatialSlotVersion{{second, ObjectSpatialField::position}, 3}};
    ObjectFieldVersions seeded;
    auto bad = seeds;
    bad[1] = bad[0];
    EXPECT_FALSE(bind_object_field_versions(kernel::runtime(), texts, {}, seeded, error, bad));
    EXPECT_EQ(seeded.world(), 0u);
    bad = seeds;
    bad[1].version = 1;
    EXPECT_FALSE(bind_object_field_versions(kernel::runtime(), texts, {}, seeded, error, bad));
    bad = seeds;
    bad[1].target.field = static_cast<ObjectSpatialField>(255);
    EXPECT_FALSE(bind_object_field_versions(kernel::runtime(), texts, {}, seeded, error, bad));
    std::vector<TextSlotVersion> at_limit(object_field_versions_limit);
    EXPECT_FALSE(bind_object_field_versions(kernel::runtime(), texts, at_limit, seeded, error, seeds));
    EXPECT_NE(error.find("100000"), std::string::npos);
    ASSERT_TRUE(bind_object_field_versions(kernel::runtime(), texts, {}, seeded, error, seeds)) << error;
    EXPECT_FALSE(bind_object_field_versions(kernel::runtime(), texts, {}, seeded, error));
    ASSERT_EQ(seeded.spatial_rows().size(), 2u);
    kernel::objects().components().remove(owner);
    ASSERT_TRUE(prune_object_field_versions(kernel::runtime(), texts, seeded, error));
    EXPECT_EQ(seeded.spatial_rows().size(), 2u);
    kernel::objects().destroy(second);
    ASSERT_TRUE(prune_object_field_versions(kernel::runtime(), texts, seeded, error));
    ASSERT_EQ(seeded.spatial_rows().size(), 1u);
    EXPECT_EQ(seeded.spatial_rows()[0].target.owner, owner);
}

TEST_F(ObjectAssignments, SpatialCaptureSharesOwnerBoundsWithText)
{
    initialize();
    std::vector<ObjectSpatialTarget> grants;
    for (size_t i = 0; i < object_spatial_owners_limit; ++i) {
        const auto added = add_owner();
        ASSERT_TRUE(kernel::objects().components().set_position(added, glm::vec3{0.0f}));
        grants.push_back({added, ObjectSpatialField::position});
    }
    std::ranges::sort(grants);
    const std::array text{TextFieldSelection{owner, text_id("label"), 0}};
    ObjectAssignmentBatch output;
    output.propsets.world = 999;
    EXPECT_FALSE(capture_object_assignments(kernel::runtime(), kernel::strings(), primitives, texts, {}, text,
        primitive_versions, text_versions, {}, text, output, error, grants, grants));
    EXPECT_NE(error.find("16 combined owners"), std::string::npos);
    EXPECT_EQ(output.propsets.world, 999u);
    ASSERT_TRUE(capture_object_assignments(kernel::runtime(), kernel::strings(), primitives, texts, {}, text,
        primitive_versions, text_versions, {}, text, output, error, grants, std::span{grants}.first(15)))
        << error;
    EXPECT_EQ(output.spatial.size(), 15u);
    EXPECT_EQ(output.localized.size(), 1u);
    const auto before = output;
    const std::vector<ObjectSpatialTarget> oversized(49, grants.front());
    EXPECT_FALSE(capture_object_assignments(kernel::runtime(), kernel::strings(), primitives, texts, {}, {},
        primitive_versions, text_versions, {}, {}, output, error, grants, oversized));
    const std::vector<ObjectSpatialTarget> excess_grants(propset_grants_limit + 1, grants.front());
    EXPECT_FALSE(capture_object_assignments(kernel::runtime(), kernel::strings(), primitives, texts, {}, {},
        primitive_versions, text_versions, {}, {}, output, error, excess_grants, std::span{grants}.first(1)));
    EXPECT_EQ(output, before);
}

TEST_F(ObjectAssignments, SpatialWritesRequireExactGrants)
{
    initialize();
    ASSERT_TRUE(kernel::objects().components().set_position(owner, glm::vec3{0.0f}));
    auto batch = capture({}, {});
    PreparedObjectAssignments prepared;
    ASSERT_TRUE(prepare(batch, prepared));
    batch.spatial.push_back({{owner, ObjectSpatialField::position}, 1, glm::vec3{0.0f}, glm::vec3{9.0f}});
    AdmissionFailure failure;
    EXPECT_FALSE(prepare(batch, prepared, &failure));
    EXPECT_EQ(failure, AdmissionFailure::rejected);
    EXPECT_NE(error.find("Spatial selector is not granted"), std::string::npos);
    ASSERT_TRUE(publish(prepared));
    EXPECT_EQ(kernel::objects().components().find_spatial(owner)->position, glm::vec3{0.0f});
    EXPECT_TRUE(text_versions.spatial_rows().empty());
}

TEST_F(ObjectAssignments, SpatialAssignmentsPublishAtomicallyWithTextAndAdvanceOnlyChangedSlots)
{
    initialize();
    ASSERT_TRUE(kernel::objects().components().set_position(owner, glm::vec3{0.0f}));
    const ObjectSpatialTarget position{owner, ObjectSpatialField::position};
    const auto label = text("label");
    grant({}, {&label, 1});
    auto batch = capture({}, {&label, 1});
    batch.localized[0].desired = "Moved";
    batch.spatial.push_back({position, 1, glm::vec3{0.0f}, glm::vec3{3.0f}});
    PreparedObjectAssignments prepared;
    ASSERT_TRUE(prepare(batch, prepared, nullptr, {&position, 1})) << error;
    EXPECT_EQ(kernel::objects().components().find_spatial(owner)->position, glm::vec3{0.0f});
    EXPECT_TRUE(text_versions.rows().empty());
    EXPECT_TRUE(text_versions.spatial_rows().empty());
    ASSERT_TRUE(publish(prepared));
    EXPECT_EQ(kernel::objects().components().find_spatial(owner)->position, glm::vec3{3.0f});
    EXPECT_EQ(capture({}, {&label, 1}).localized[0].expected, "Moved");
    ASSERT_EQ(effects.spatial.size(), 1u);
    EXPECT_EQ(effects.spatial[0].before_version, 1u);
    EXPECT_EQ(effects.spatial[0].after_version, 2u);
    ASSERT_EQ(text_versions.rows().size(), 1u);
    ASSERT_EQ(text_versions.spatial_rows().size(), 1u);
    EXPECT_EQ(text_versions.spatial_rows()[0].version, 2u);
    ObjectAssignmentBatch packed;
    packed.propsets.world = 999;
    ASSERT_TRUE(reverse_object_assignments(primitives, texts, effects, packed, error)) << error;
    ASSERT_EQ(packed.spatial.size(), 1u);
    EXPECT_EQ(packed.spatial[0].version, 2u);
    EXPECT_EQ(packed.spatial[0].expected, glm::vec3{3.0f});
    EXPECT_EQ(packed.spatial[0].desired, glm::vec3{0.0f});
    WorkspaceObjectOperations durable;
    EXPECT_FALSE(capture_workspace_operations(kernel::runtime(), primitives, texts, {}, effects, durable, error));
    EXPECT_FALSE(error.empty()); // No durable identity bindings supplied.

    auto no_op = capture({}, {});
    no_op.spatial.push_back({position, 2, glm::vec3{3.0f}, glm::vec3{3.0f}});
    ASSERT_TRUE(prepare(no_op, prepared, nullptr, {&position, 1})) << error;
    ASSERT_TRUE(publish(prepared));
    EXPECT_TRUE(effects.spatial.empty());
    EXPECT_EQ(text_versions.spatial_rows()[0].version, 2u);
    no_op.spatial[0].version = 1;
    AdmissionFailure failure;
    EXPECT_FALSE(prepare(no_op, prepared, &failure, {&position, 1}));
    EXPECT_EQ(failure, AdmissionFailure::conflict);
    EXPECT_EQ(kernel::objects().components().find_spatial(owner)->position, glm::vec3{3.0f});
}

TEST_F(ObjectAssignments, SpatialAssignmentsPreserveFloatBitsAndRejectChangedReceivers)
{
    initialize();
    ASSERT_TRUE(kernel::objects().components().set_position(owner, glm::vec3{0.0f}));
    const ObjectSpatialTarget position{owner, ObjectSpatialField::position};
    auto batch = capture({}, {});
    batch.spatial.push_back({position, 1, glm::vec3{0.0f}, glm::vec3{-0.0f, 0.0f, 0.0f}});
    PreparedObjectAssignments prepared;
    ASSERT_TRUE(prepare(batch, prepared, nullptr, {&position, 1})) << error;
    ASSERT_TRUE(publish(prepared));
    ASSERT_EQ(effects.spatial.size(), 1u);
    EXPECT_EQ(std::bit_cast<uint32_t>(effects.spatial[0].desired.x), 0x80000000u);
    batch.spatial[0] = {position, 2, glm::vec3{-0.0f, 0.0f, 0.0f}, glm::vec3{9.0f}};
    ASSERT_TRUE(prepare(batch, prepared, nullptr, {&position, 1})) << error;
    PreparedObjectAssignments moved = std::move(prepared);
    EXPECT_FALSE(prepared.ready());
    ASSERT_TRUE(kernel::objects().components().set_position(owner, glm::vec3{2.0f}));
    const auto retained = effects;
    EXPECT_FALSE(publish(moved));
    EXPECT_EQ(effects, retained);
    EXPECT_EQ(text_versions.spatial_rows()[0].version, 2u);
    batch.spatial[0].expected = glm::vec3{2.0f};
    batch.spatial[0].desired.x = std::numeric_limits<float>::quiet_NaN();
    EXPECT_FALSE(prepare(batch, prepared, nullptr, {&position, 1}));
    EXPECT_EQ(text_versions.spatial_rows()[0].version, 2u);
    EXPECT_EQ(kernel::objects().components().find_spatial(owner)->position, glm::vec3{2.0f});
}

TEST_F(ObjectAssignments, SpatialVersionExhaustionAllowsNoOpButRejectsChanges)
{
    ASSERT_TRUE(kernel::objects().components().set_position(owner, glm::vec3{0.0f}));
    const ObjectSpatialTarget position{owner, ObjectSpatialField::position};
    ASSERT_TRUE(bind_propset_versions(kernel::runtime(), primitives, {}, primitive_versions, error)) << error;
    const SpatialSlotVersion seed{position, INT64_MAX};
    ASSERT_TRUE(bind_object_field_versions(kernel::runtime(), texts, {}, text_versions, error, {&seed, 1})) << error;
    auto batch = capture({}, {});
    batch.spatial.push_back({position, INT64_MAX, glm::vec3{0.0f}, glm::vec3{0.0f}});
    PreparedObjectAssignments prepared;
    ASSERT_TRUE(prepare(batch, prepared, nullptr, {&position, 1})) << error;
    batch.spatial[0].desired.x = 1.0f;
    AdmissionFailure failure;
    EXPECT_FALSE(prepare(batch, prepared, &failure, {&position, 1}));
    EXPECT_EQ(failure, AdmissionFailure::capacity);
    ASSERT_TRUE(publish(prepared));
    EXPECT_TRUE(effects.spatial.empty());
    EXPECT_EQ(text_versions.spatial_rows()[0].version, uint64_t{INT64_MAX});
    EXPECT_EQ(kernel::objects().components().find_spatial(owner)->position, glm::vec3{0.0f});
}

TEST_F(ObjectAssignments, SpatialCounterMergePreservesTrackedSlotsAndInsertsInOrder)
{
    ASSERT_TRUE(kernel::objects().components().set_position(owner, glm::vec3{0.0f}));
    ASSERT_TRUE(kernel::objects().components().set_orientation(owner, glm::vec3{0.0f}));
    ASSERT_TRUE(kernel::objects().components().set_scale(owner, glm::vec3{1.0f}));
    const std::array targets{ObjectSpatialTarget{owner, ObjectSpatialField::position},
        ObjectSpatialTarget{owner, ObjectSpatialField::orientation}, ObjectSpatialTarget{owner, ObjectSpatialField::scale}};
    ASSERT_TRUE(bind_propset_versions(kernel::runtime(), primitives, {}, primitive_versions, error)) << error;
    const std::array seeds{SpatialSlotVersion{targets[0], 2}, SpatialSlotVersion{targets[2], 3}};
    ASSERT_TRUE(bind_object_field_versions(kernel::runtime(), texts, {}, text_versions, error, seeds)) << error;
    auto batch = capture({}, {});
    batch.spatial = {{targets[1], 1, glm::vec3{0.0f}, glm::vec3{1.0f}},
        {targets[0], 2, glm::vec3{0.0f}, glm::vec3{2.0f}},
        {targets[2], 3, glm::vec3{1.0f}, glm::vec3{1.0f}}};
    ASSERT_TRUE(apply_object_assignments(kernel::runtime(), kernel::strings(), primitives, texts, {}, {},
        primitive_versions, text_versions, batch, effects, error, targets))
        << error;
    ASSERT_EQ(text_versions.spatial_rows().size(), 3u);
    const std::array<uint64_t, 3> versions{3, 2, 3};
    for (size_t i = 0; i < targets.size(); ++i) {
        EXPECT_EQ(text_versions.spatial_rows()[i].target, targets[i]);
        EXPECT_EQ(text_versions.spatial_rows()[i].version, versions[i]);
    }
    ASSERT_EQ(effects.spatial.size(), 2u);
}

TEST_F(ObjectAssignments, SpatialInverseAndRedoPreserveBitsAndRequireCurrentVersions)
{
    initialize();
    ASSERT_TRUE(kernel::objects().components().set_position(owner, glm::vec3{0.0f}));
    const ObjectSpatialTarget target{owner, ObjectSpatialField::position};
    auto batch = capture({}, {});
    batch.spatial.push_back({target, 1, glm::vec3{0.0f}, glm::vec3{-0.0f, 0.0f, 0.0f}});
    const auto apply_spatial = [&](const ObjectAssignmentBatch& input) {
        return apply_object_assignments(kernel::runtime(), kernel::strings(), primitives, texts, {}, {},
            primitive_versions, text_versions, input, effects, error, {&target, 1});
    };
    ASSERT_TRUE(apply_spatial(batch)) << error;
    ObjectAssignmentBatch forward, inverse;
    ASSERT_TRUE(forward_object_assignments(primitives, texts, effects, forward, error)) << error;
    EXPECT_EQ(forward.spatial[0].version, 1u);
    EXPECT_EQ(std::bit_cast<uint32_t>(forward.spatial[0].desired.x), 0x80000000u);
    ASSERT_TRUE(reverse_object_assignments(primitives, texts, effects, inverse, error)) << error;
    EXPECT_EQ(inverse.spatial[0].version, 2u);
    EXPECT_EQ(std::bit_cast<uint32_t>(inverse.spatial[0].expected.x), 0x80000000u);
    EXPECT_EQ(std::bit_cast<uint32_t>(inverse.spatial[0].desired.x), 0u);
    ASSERT_TRUE(apply_spatial(inverse)) << error;
    EXPECT_EQ(std::bit_cast<uint32_t>(kernel::objects().components().find_spatial(owner)->position.x), 0u);
    ObjectAssignmentBatch redo;
    ASSERT_TRUE(reverse_object_assignments(primitives, texts, effects, redo, error)) << error;
    ASSERT_TRUE(apply_spatial(redo)) << error;
    EXPECT_EQ(std::bit_cast<uint32_t>(kernel::objects().components().find_spatial(owner)->position.x), 0x80000000u);
    EXPECT_EQ(text_versions.spatial_rows()[0].version, 4u);
    EXPECT_FALSE(apply_spatial(inverse));
    EXPECT_EQ(text_versions.spatial_rows()[0].version, 4u);
}

TEST_F(ObjectAssignments, SpatialEffectPackingRejectsMalformedRowsAtomically)
{
    ObjectAssignmentEffects valid;
    valid.propsets.world = primitives.manifest().world;
    valid.propsets.generation = primitives.manifest().generation;
    valid.spatial.push_back({{owner, ObjectSpatialField::position}, 1, 2, glm::vec3{0.0f}, glm::vec3{1.0f}});
    ObjectAssignmentBatch output;
    ASSERT_TRUE(reverse_object_assignments(primitives, texts, valid, output, error)) << error;
    const auto before = output;
    for (int mode = 0; mode < 9; ++mode) {
        auto invalid = valid;
        auto& row = invalid.spatial[0];
        switch (mode) {
        case 0:
            row.before_version = 0;
            break;
        case 1:
            row.after_version = 3;
            break;
        case 2:
            row.desired = row.expected;
            break;
        case 3:
            row.desired.x = std::numeric_limits<float>::infinity();
            break;
        case 4:
            row.target.field = ObjectSpatialField::scale;
            break;
        case 5:
            row.target.field = static_cast<ObjectSpatialField>(255);
            break;
        case 6:
            row.target.owner = ObjectHandle{};
            break;
        case 7:
            invalid.spatial.push_back(row);
            break;
        case 8:
            invalid.spatial.resize(object_spatial_slots_limit + 1, row);
            break;
        }
        EXPECT_FALSE(reverse_object_assignments(primitives, texts, invalid, output, error)) << mode;
        EXPECT_EQ(output, before);
        EXPECT_FALSE(forward_object_assignments(primitives, texts, invalid, output, error)) << mode;
        EXPECT_EQ(output, before);
    }
}

TEST_F(ObjectAssignments, SpawnCaptureVersionsAndMixedPublicationRequireExactGrants)
{
    initialize();
    auto& components = kernel::objects().components();
    ASSERT_TRUE(components.set_position(owner, glm::vec3{0}));
    const std::array points{ObjectSpawnPoint{{1, 2, 3}, 0.5f}};
    ASSERT_TRUE(components.set_spawn_points(owner, points));
    const std::array grants{owner};
    const std::array spatial_grants{ObjectSpatialTarget{owner, ObjectSpatialField::position}};
    ObjectAssignmentBatch batch;
    const auto capture_spawn = [&](std::span<const ObjectHandle> allowed) {
        return capture_object_assignments(kernel::runtime(), kernel::strings(), primitives, texts,
            {}, {}, primitive_versions, text_versions, {}, {}, batch, error, spatial_grants, spatial_grants, allowed, grants);
    };
    EXPECT_FALSE(capture_spawn({}));
    ASSERT_TRUE(capture_spawn(grants)) << error;
    ASSERT_EQ(batch.spawns.size(), 1u);
    EXPECT_EQ(batch.spawns[0].version, 1u);
    batch.spawns[0].desired[0].position += glm::vec3{9};
    batch.spatial[0].desired = glm::vec3{9};
    PreparedObjectAssignments prepared;
    AdmissionFailure failure;
    EXPECT_FALSE(prepare_object_assignments(kernel::runtime(), kernel::strings(), primitives, texts, {}, {},
        primitive_versions, text_versions, batch, prepared, error, &failure, spatial_grants));
    ASSERT_TRUE(prepare_object_assignments(kernel::runtime(), kernel::strings(), primitives, texts, {}, {},
        primitive_versions, text_versions, batch, prepared, error, &failure, spatial_grants, grants))
        << error;
    components.find_geometry(owner)->spawn_points[0].orientation = 1;
    EXPECT_FALSE(publish_object_assignments(kernel::runtime(), kernel::strings(), primitive_versions, text_versions, std::move(prepared), effects));
    EXPECT_TRUE(text_versions.spawn_rows().empty());
    EXPECT_TRUE(text_versions.spatial_rows().empty());
    EXPECT_EQ(components.find_spatial(owner)->position, glm::vec3{0});
    components.find_geometry(owner)->spawn_points[0].orientation = 0.5f;
    ASSERT_TRUE(publish_object_assignments(kernel::runtime(), kernel::strings(), primitive_versions, text_versions, std::move(prepared), effects));
    ASSERT_EQ(text_versions.spawn_rows().size(), 1u);
    EXPECT_EQ(text_versions.spawn_rows()[0].version, 2u);
    ASSERT_EQ(effects.spawns.size(), 1u);
    EXPECT_EQ(effects.spawns[0].before_version, 1u);
    EXPECT_EQ(effects.spawns[0].after_version, 2u);
    EXPECT_EQ(components.find_spatial(owner)->position, glm::vec3{9});
    EXPECT_FALSE(prepare_object_assignments(kernel::runtime(), kernel::strings(), primitives, texts, {}, {},
        primitive_versions, text_versions, batch, prepared, error, &failure, spatial_grants, grants));
    EXPECT_EQ(failure, AdmissionFailure::conflict);
    ASSERT_TRUE(capture_spawn(grants)) << error;
    EXPECT_EQ(batch.spawns[0].version, 2u);
    ASSERT_TRUE(apply_object_assignments(kernel::runtime(), kernel::strings(), primitives, texts, {}, {},
        primitive_versions, text_versions, batch, effects, error, spatial_grants, grants))
        << error;
    EXPECT_TRUE(effects.spawns.empty());
    EXPECT_EQ(text_versions.spawn_rows()[0].version, 2u);
}

TEST_F(ObjectAssignments, SpawnWireAndMissingDurableIdentityPreserveFailureOutputs)
{
    initialize();
    const std::vector<ObjectSpawnPoint> points{{{1, 2, 3}, 0.5f}};
    ObjectAssignmentBatch output;
    output.propsets.world = 777;
    ObjectAssignmentEffects input;
    input.propsets.world = primitives.manifest().world;
    input.propsets.generation = primitives.manifest().generation;
    input.spawns = {{owner, 1, 2, points, {}}};
    ASSERT_TRUE(forward_object_assignments(primitives, texts, input, output, error)) << error;
    EXPECT_EQ(output.spawns.size(), 1u);
    WorkspaceObjectOperations stored;
    stored.profile = "retained";
    EXPECT_FALSE(capture_workspace_operations(kernel::runtime(), primitives, texts, {}, input, stored, error));
    EXPECT_FALSE(error.empty());
    EXPECT_EQ(stored.profile, "retained");
    WorkspaceIntent intent;
    intent.store_token = std::string(64, 'a');
    intent.stream = intent.sequence = 1;
    intent.assignments.propsets.world = input.propsets.world;
    intent.assignments.propsets.generation = input.propsets.generation;
    intent.assignments.spawns = {{owner, 1, points, {}}};
    std::string wire = "retained";
    ASSERT_TRUE(encode_workspace_intents({&intent, 1}, {&wire, 1}, error)) << error;
    wire = "retained";
    WorkspaceCaptureReply reply{1, WorkspaceCaptureStatus::ready, intent.assignments};
    EXPECT_FALSE(encode_workspace_capture_replies({&reply, 1}, {&wire, 1}, error));
    reply.status = WorkspaceCaptureStatus::denied;
    EXPECT_FALSE(encode_workspace_capture_replies({&reply, 1}, {&wire, 1}, error));
    EXPECT_EQ(wire, "retained");
}

TEST_F(ObjectAssignments, SpawnVersionsPruneDeadOwnersAndCaptureRejectsDuplicateSelectors)
{
    initialize();
    auto& components = kernel::objects().components();
    ASSERT_TRUE(components.set_position(owner, glm::vec3{0}));
    const std::array points{ObjectSpawnPoint{{1, 2, 3}, 0.5f}};
    ASSERT_TRUE(components.set_spawn_points(owner, points));
    const std::array grants{owner};
    const std::array duplicate{owner, owner};
    ObjectAssignmentBatch batch;
    EXPECT_FALSE(capture_object_assignments(kernel::runtime(), kernel::strings(), primitives, texts, {}, {},
        primitive_versions, text_versions, {}, {}, batch, error, {}, {}, grants, duplicate));
    EXPECT_FALSE(capture_object_assignments(kernel::runtime(), kernel::strings(), primitives, texts, {}, {},
        primitive_versions, text_versions, {}, {}, batch, error, {}, {}, duplicate, grants));
    ASSERT_TRUE(capture_object_assignments(kernel::runtime(), kernel::strings(), primitives, texts, {}, {},
        primitive_versions, text_versions, {}, {}, batch, error, {}, {}, grants, grants));
    batch.spawns[0].desired.clear();
    ASSERT_TRUE(apply_object_assignments(kernel::runtime(), kernel::strings(), primitives, texts, {}, {},
        primitive_versions, text_versions, batch, effects, error, {}, grants))
        << error;
    ASSERT_TRUE(prune_object_field_versions(kernel::runtime(), texts, text_versions, error));
    EXPECT_EQ(text_versions.spawn_rows().size(), 1u);
    kernel::objects().destroy(owner);
    ASSERT_TRUE(prune_object_field_versions(kernel::runtime(), texts, text_versions, error));
    EXPECT_TRUE(text_versions.spawn_rows().empty());
}

TEST_F(ObjectAssignments, SpawnForwardInverseAndRedoPreserveExactValuesAndVersions)
{
    initialize();
    auto& components = kernel::objects().components();
    ASSERT_TRUE(components.set_position(owner, glm::vec3{0}));
    const std::array points{ObjectSpawnPoint{{0, 2, 3}, 0.5f}};
    ASSERT_TRUE(components.set_spawn_points(owner, points));
    const std::array grants{owner};
    ObjectAssignmentBatch batch;
    ASSERT_TRUE(capture_object_assignments(kernel::runtime(), kernel::strings(), primitives, texts, {}, {},
        primitive_versions, text_versions, {}, {}, batch, error, {}, {}, grants, grants));
    batch.spawns[0].desired[0].position.x = -0.0f;
    const auto apply_spawn = [&](const ObjectAssignmentBatch& value) {
        return apply_object_assignments(kernel::runtime(), kernel::strings(), primitives, texts, {}, {},
            primitive_versions, text_versions, value, effects, error, {}, grants);
    };
    ASSERT_TRUE(apply_spawn(batch)) << error;
    const auto accepted = effects;
    ObjectAssignmentBatch forward, inverse;
    ASSERT_TRUE(forward_object_assignments(primitives, texts, accepted, forward, error));
    EXPECT_EQ(forward.spawns[0].version, 1u);
    EXPECT_EQ(std::bit_cast<uint32_t>(forward.spawns[0].desired[0].position.x), 0x80000000u);
    ASSERT_TRUE(reverse_object_assignments(primitives, texts, accepted, inverse, error));
    EXPECT_EQ(inverse.spawns[0].version, 2u);
    EXPECT_EQ(std::bit_cast<uint32_t>(inverse.spawns[0].expected[0].position.x), 0x80000000u);
    ASSERT_TRUE(apply_spawn(inverse)) << error;
    EXPECT_EQ(std::bit_cast<uint32_t>(components.find_geometry(owner)->spawn_points[0].position.x), 0u);
    const auto undone = effects;
    EXPECT_FALSE(apply_spawn(inverse));
    ASSERT_TRUE(reverse_object_assignments(primitives, texts, undone, inverse, error));
    EXPECT_EQ(inverse.spawns[0].version, 3u);
    ASSERT_TRUE(apply_spawn(inverse)) << error;
    EXPECT_EQ(std::bit_cast<uint32_t>(components.find_geometry(owner)->spawn_points[0].position.x), 0x80000000u);
    EXPECT_EQ(text_versions.spawn_rows()[0].version, 4u);
}

TEST_F(ObjectAssignments, MalformedSpawnEffectsNeverReplacePackedOutput)
{
    initialize();
    ObjectAssignmentEffects accepted;
    accepted.propsets.world = primitives.manifest().world;
    accepted.propsets.generation = primitives.manifest().generation;
    accepted.spawns = {{owner, 1, 2, {{{1, 2, 3}, 0.5f}}, {}}};
    ObjectAssignmentBatch output;
    output.propsets.world = 777;
    const auto retained = output;
    for (int mode = 0; mode < 7; ++mode) {
        auto invalid = accepted;
        if (mode == 0) { invalid.spawns[0].before_version = 0; }
        if (mode == 1) { invalid.spawns[0].after_version = 3; }
        if (mode == 2) { invalid.spawns.push_back(invalid.spawns[0]); }
        if (mode == 3) { invalid.spawns[0].expected[0].orientation = std::numeric_limits<float>::infinity(); }
        if (mode == 4) { invalid.spawns[0].desired = invalid.spawns[0].expected; }
        if (mode == 5) { invalid.spawns[0].desired.resize(object_spawn_points_limit + 1); }
        if (mode == 6) { invalid.spawns[0].target = ObjectHandle{}; }
        EXPECT_FALSE(reverse_object_assignments(primitives, texts, invalid, output, error)) << mode;
        EXPECT_EQ(output, retained);
        EXPECT_FALSE(forward_object_assignments(primitives, texts, invalid, output, error)) << mode;
        EXPECT_EQ(output, retained);
    }
}

TEST_F(ObjectAssignments, SpawnSeedsValidateStorageBoundsAndExhaustion)
{
    initialize();
    auto& components = kernel::objects().components();
    ASSERT_TRUE(components.set_position(owner, glm::vec3{0}));
    const std::array points{ObjectSpawnPoint{{1, 2, 3}, 0.5f}};
    ASSERT_TRUE(components.set_spawn_points(owner, points));
    ObjectFieldVersions seeded;
    const std::array seeds{SpawnSlotVersion{owner, INT64_MAX}};
    auto bad = seeds;
    bad[0].version = 1;
    EXPECT_FALSE(bind_object_field_versions(kernel::runtime(), texts, {}, seeded, error, {}, bad));
    bad[0].version = uint64_t(INT64_MAX) + 1;
    EXPECT_FALSE(bind_object_field_versions(kernel::runtime(), texts, {}, seeded, error, {}, bad));
    const std::array duplicate{seeds[0], seeds[0]};
    EXPECT_FALSE(bind_object_field_versions(kernel::runtime(), texts, {}, seeded, error, {}, duplicate));
    bad = seeds;
    bad[0].target = add_owner();
    EXPECT_FALSE(bind_object_field_versions(kernel::runtime(), texts, {}, seeded, error, {}, bad));
    components.find_geometry(owner)->spawn_points[0].orientation = std::numeric_limits<float>::infinity();
    EXPECT_FALSE(bind_object_field_versions(kernel::runtime(), texts, {}, seeded, error, {}, seeds));
    components.find_geometry(owner)->spawn_points[0].orientation = 0.5f;
    std::vector<TextSlotVersion> full(object_field_versions_limit);
    EXPECT_FALSE(bind_object_field_versions(kernel::runtime(), texts, full, seeded, error, {}, seeds));
    EXPECT_NE(error.find("100000"), std::string::npos);
    EXPECT_EQ(seeded.world(), 0u);
    ASSERT_TRUE(bind_object_field_versions(kernel::runtime(), texts, {}, seeded, error, {}, seeds)) << error;
    ASSERT_EQ(seeded.spawn_rows().size(), 1u);
    EXPECT_EQ(seeded.spawn_rows()[0].version, uint64_t(INT64_MAX));
    EXPECT_FALSE(bind_object_field_versions(kernel::runtime(), texts, {}, seeded, error));
    EXPECT_EQ(seeded.spawn_rows()[0].version, uint64_t(INT64_MAX));
    const std::array grants{owner};
    ObjectAssignmentBatch batch;
    ASSERT_TRUE(capture_object_assignments(kernel::runtime(), kernel::strings(), primitives, texts, {}, {},
        primitive_versions, seeded, {}, {}, batch, error, {}, {}, grants, grants))
        << error;
    EXPECT_EQ(batch.spawns[0].version, uint64_t(INT64_MAX));
    ASSERT_TRUE(apply_object_assignments(kernel::runtime(), kernel::strings(), primitives, texts, {}, {},
        primitive_versions, seeded, batch, effects, error, {}, grants))
        << error;
    EXPECT_TRUE(effects.spawns.empty());
    batch.spawns[0].desired.clear();
    PreparedObjectAssignments prepared;
    AdmissionFailure failure;
    EXPECT_FALSE(prepare_object_assignments(kernel::runtime(), kernel::strings(), primitives, texts, {}, {},
        primitive_versions, seeded, batch, prepared, error, &failure, {}, grants));
    EXPECT_EQ(seeded.spawn_rows()[0].version, uint64_t(INT64_MAX));
    EXPECT_EQ(components.find_geometry(owner)->spawn_points.size(), 1u);
}

TEST_F(ObjectAssignments, PlacementCaptureRequiresExactGrantsAndPreservesOutputOnFailure)
{
    configure();
    auto& runtime = kernel::runtime();
    ASSERT_TRUE(bind_object_field_versions(runtime, texts, {}, text_versions, error)) << error;
    auto* container = kernel::objects().get<Item>(owner);
    auto* item = kernel::objects().make<Item>();
    auto* layout = kernel::objects().components().get_or_create_item_layout(item->handle());
    layout->inventory_width = layout->inventory_height = 1;
    auto* grid = kernel::objects().components().get_or_create_inventory(*container, 1, 4, 4);
    ASSERT_TRUE(grid->add_item(item));
    const InventoryPlacementTarget target{owner, item->handle()};
    PlacementAssignment output;
    ASSERT_TRUE(capture_inventory_assignment_rows(runtime, texts, text_versions, {&target, 1}, {&target, 1}, {&output, 1}, error)) << error;
    EXPECT_EQ(output.target, target);
    EXPECT_EQ(output.version, 1u);
    EXPECT_EQ(output.expected, output.desired);
    EXPECT_EQ(output.expected, (InventoryPosition{grid->items[0].pos_x, grid->items[0].pos_y}));
    const auto before = output;
    EXPECT_FALSE(capture_inventory_assignment_rows(runtime, texts, text_versions, {}, {&target, 1}, {&output, 1}, error));
    EXPECT_EQ(output, before);
    const std::array repeated{target, target};
    EXPECT_FALSE(capture_inventory_assignment_rows(runtime, texts, text_versions, repeated, {&target, 1}, {&output, 1}, error));
    EXPECT_EQ(output, before);
    std::array<PlacementAssignment, 2> repeated_output{before, before};
    const auto repeated_before = repeated_output;
    EXPECT_FALSE(capture_inventory_assignment_rows(runtime, texts, text_versions, {&target, 1}, repeated, repeated_output, error));
    EXPECT_EQ(repeated_output, repeated_before);
    configure(41, 6);
    EXPECT_FALSE(capture_inventory_assignment_rows(runtime, texts, text_versions, {&target, 1}, {&target, 1}, {&output, 1}, error));
    EXPECT_EQ(output, before);
}

TEST_F(ObjectAssignments, PlacementSeedsValidateAtomicallyAndRetainLiveDetachedVersions)
{
    configure();
    auto& runtime = kernel::runtime();
    auto* container = kernel::objects().get<Item>(owner);
    auto* item = kernel::objects().make<Item>();
    const auto handle = item->handle();
    auto* layout = kernel::objects().components().get_or_create_item_layout(handle);
    layout->inventory_width = layout->inventory_height = 1;
    auto* grid = kernel::objects().components().get_or_create_inventory(*container, 1, 4, 4);
    ASSERT_TRUE(grid->add_item(item));
    const InventoryPlacementTarget target{owner, handle};
    PlacementSlotVersion seed{target, 7};
    ASSERT_TRUE(bind_object_field_versions(runtime, texts, {}, text_versions, error, {}, {}, {&seed, 1})) << error;
    PlacementAssignment output;
    ASSERT_TRUE(capture_inventory_assignment_rows(runtime, texts, text_versions, {&target, 1}, {&target, 1}, {&output, 1}, error)) << error;
    EXPECT_EQ(output.version, 7u);
    configure(41, 6);
    seed.version = 1;
    EXPECT_FALSE(bind_object_field_versions(runtime, texts, {}, text_versions, error, {}, {}, {&seed, 1}));
    EXPECT_EQ(text_versions.generation(), 5u);
    ASSERT_EQ(text_versions.placement_rows().size(), 1u);
    EXPECT_EQ(text_versions.placement_rows()[0].version, 7u);
    seed.version = 7;
    const std::array repeated{seed, seed};
    EXPECT_FALSE(bind_object_field_versions(runtime, texts, {}, text_versions, error, {}, {}, repeated));
    EXPECT_EQ(text_versions.generation(), 5u);
    ASSERT_EQ(text_versions.placement_rows().size(), 1u);
    EXPECT_EQ(text_versions.placement_rows()[0], seed);
    configure();
    grid->items.clear();
    ASSERT_TRUE(prune_object_field_versions(runtime, texts, text_versions, error)) << error;
    EXPECT_EQ(text_versions.placement_rows().size(), 1u);
    EXPECT_FALSE(capture_inventory_assignment_rows(runtime, texts, text_versions, {&target, 1}, {&target, 1}, {&output, 1}, error));
    kernel::objects().destroy(handle);
    ASSERT_TRUE(prune_object_field_versions(runtime, texts, text_versions, error)) << error;
    EXPECT_TRUE(text_versions.placement_rows().empty());
}

TEST_F(ObjectAssignments, PlacementSwapsPublishVersionsAndExactInverse)
{
    configure();
    initialize();
    auto& runtime = kernel::runtime();
    auto* container = kernel::objects().get<Item>(owner);
    auto* grid = kernel::objects().components().get_or_create_inventory(*container, 1, 4, 4);
    std::array<InventoryPlacementTarget, 2> targets;
    for (auto& target : targets) {
        auto* item = kernel::objects().make<Item>();
        auto* layout = kernel::objects().components().get_or_create_item_layout(item->handle());
        layout->inventory_width = layout->inventory_height = 1;
        ASSERT_TRUE(grid->add_item(item));
        target = {owner, item->handle()};
    }
    std::ranges::sort(targets);
    auto batch = capture({}, {});
    batch.placements.resize(2);
    ASSERT_TRUE(capture_inventory_assignment_rows(runtime, texts, text_versions, targets, targets, batch.placements, error)) << error;
    std::swap(batch.placements[0].desired, batch.placements[1].desired);
    const auto before = grid->items;
    const auto apply_placements = [&](const ObjectAssignmentBatch& input) {
        return apply_object_assignments(runtime, kernel::strings(), primitives, texts, {}, {}, primitive_versions, text_versions,
            input, effects, error, {}, {}, {}, targets);
    };
    ASSERT_TRUE(apply_placements(batch)) << error;
    ASSERT_EQ(effects.placements.size(), 2u);
    EXPECT_EQ(effects.placements[0].before_version, 1u);
    EXPECT_EQ(effects.placements[0].after_version, 2u);
    EXPECT_EQ(text_versions.placement_rows().size(), 2u);
    ObjectAssignmentBatch inverse;
    ASSERT_TRUE(reverse_object_assignments(primitives, texts, effects, inverse, error)) << error;
    EXPECT_EQ(inverse.placements[0].expected, batch.placements[0].desired);
    EXPECT_EQ(inverse.placements[0].version, 2u);
    ASSERT_TRUE(apply_placements(inverse)) << error;
    EXPECT_TRUE(std::ranges::equal(grid->items, before));
    EXPECT_EQ(text_versions.placement_rows()[0].version, 3u);
    EXPECT_FALSE(apply_placements(batch));
    EXPECT_TRUE(std::ranges::equal(grid->items, before));
    EXPECT_EQ(text_versions.placement_rows()[0].version, 3u);
}

TEST_F(ObjectAssignments, PlacementAdmissionRejectsMissingGrantsAndLateGridChanges)
{
    configure();
    initialize();
    auto& runtime = kernel::runtime();
    auto* container = kernel::objects().get<Item>(owner);
    auto* item = kernel::objects().make<Item>();
    auto* layout = kernel::objects().components().get_or_create_item_layout(item->handle());
    layout->inventory_width = layout->inventory_height = 1;
    auto* grid = kernel::objects().components().get_or_create_inventory(*container, 1, 4, 4);
    ASSERT_TRUE(grid->add_item(item));
    const InventoryPlacementTarget target{owner, item->handle()};
    auto batch = capture({}, {});
    batch.placements.resize(1);
    ASSERT_TRUE(capture_inventory_assignment_rows(runtime, texts, text_versions, {&target, 1}, {&target, 1}, batch.placements, error)) << error;
    PreparedObjectAssignments prepared;
    EXPECT_FALSE(prepare(batch, prepared));
    const auto prepare_placements = [&] {
        return prepare_object_assignments(runtime, kernel::strings(), primitives, texts, {}, {}, primitive_versions, text_versions,
            batch, prepared, error, nullptr, {}, {}, {}, {&target, 1});
    };
    ASSERT_TRUE(prepare_placements()) << error;
    ASSERT_TRUE(publish(prepared));
    EXPECT_TRUE(effects.placements.empty());
    EXPECT_TRUE(text_versions.placement_rows().empty());
    batch.placements[0].desired.x = 2;
    ASSERT_TRUE(prepare_placements()) << error;
    grid->items[0].infinite = true;
    EXPECT_FALSE(publish(prepared));
    EXPECT_TRUE(text_versions.placement_rows().empty());
    EXPECT_EQ(grid->items[0].pos_x, batch.placements[0].expected.x);
    grid->items[0].infinite = false;
    ASSERT_TRUE(publish(prepared));
    EXPECT_EQ(grid->items[0].pos_x, 2u);
    EXPECT_EQ(text_versions.placement_rows()[0].version, 2u);
}

TEST_F(ObjectAssignments, PlacementEffectsRejectInvalidTransitionsAndUnsupportedAdapters)
{
    configure();
    ObjectAssignmentEffects input;
    input.propsets.world = primitives.manifest().world;
    input.propsets.generation = primitives.manifest().generation;
    const InventoryPlacementTarget target{owner, add_owner()};
    input.placements.push_back({target, 1, 2, {0, 0}, {1, 0}});
    ObjectAssignmentBatch packed;
    ASSERT_TRUE(forward_object_assignments(primitives, texts, input, packed, error)) << error;
    const auto before = packed;
    input.placements[0].after_version = 4;
    EXPECT_FALSE(reverse_object_assignments(primitives, texts, input, packed, error));
    EXPECT_EQ(packed, before);
    input.placements[0].after_version = 2;
    input.placements.push_back(input.placements[0]);
    EXPECT_FALSE(reverse_object_assignments(primitives, texts, input, packed, error));
    EXPECT_EQ(packed, before);
    input.placements.pop_back();
    WorkspaceObjectOperations stored;
    stored.profile = "retained";
    EXPECT_FALSE(capture_workspace_operations(kernel::runtime(), primitives, texts, {}, input, stored, error));
    EXPECT_EQ(stored.profile, "retained");
    WorkspaceIntent intent;
    intent.store_token = std::string(64, 'a');
    intent.stream = intent.sequence = 1;
    intent.assignments = packed;
    std::string wire = "retained";
    ASSERT_TRUE(encode_workspace_intents({&intent, 1}, {&wire, 1}, error)) << error;
    EXPECT_EQ(static_cast<uint8_t>(wire[4]), 1u);
    wire = "retained";
    WorkspaceCaptureReply reply{1, WorkspaceCaptureStatus::ready, packed};
    EXPECT_FALSE(encode_workspace_capture_replies({&reply, 1}, {&wire, 1}, error));
    EXPECT_EQ(wire, "retained");
}

TEST_F(ObjectAssignments, PlacementExhaustionRejectsChangesButAllowsValidatedNoOp)
{
    configure();
    auto& runtime = kernel::runtime();
    ASSERT_TRUE(bind_propset_versions(runtime, primitives, {}, primitive_versions, error)) << error;
    auto* container = kernel::objects().get<Item>(owner);
    auto* item = kernel::objects().make<Item>();
    auto* layout = kernel::objects().components().get_or_create_item_layout(item->handle());
    layout->inventory_width = layout->inventory_height = 1;
    auto* grid = kernel::objects().components().get_or_create_inventory(*container, 1, 4, 4);
    ASSERT_TRUE(grid->add_item(item));
    const InventoryPlacementTarget target{owner, item->handle()};
    const PlacementSlotVersion seed{target, INT64_MAX};
    ASSERT_TRUE(bind_object_field_versions(runtime, texts, {}, text_versions, error, {}, {}, {&seed, 1})) << error;
    auto batch = capture({}, {});
    batch.placements.resize(1);
    ASSERT_TRUE(capture_inventory_assignment_rows(runtime, texts, text_versions, {&target, 1}, {&target, 1}, batch.placements, error)) << error;
    PreparedObjectAssignments prepared;
    AdmissionFailure failure;
    const auto prepare_placements = [&] {
        return prepare_object_assignments(runtime, kernel::strings(), primitives, texts, {}, {}, primitive_versions, text_versions,
            batch, prepared, error, &failure, {}, {}, {}, {&target, 1});
    };
    ASSERT_TRUE(prepare_placements()) << error;
    ASSERT_TRUE(publish(prepared));
    EXPECT_TRUE(effects.placements.empty());
    batch.placements[0].desired.x = 2;
    EXPECT_FALSE(prepare_placements());
    EXPECT_EQ(failure, AdmissionFailure::capacity);
    EXPECT_EQ(text_versions.placement_rows()[0], seed);
    EXPECT_EQ(grid->items[0].pos_x, batch.placements[0].expected.x);
    batch.placements[0].version = 1;
    EXPECT_FALSE(prepare_placements());
    EXPECT_EQ(failure, AdmissionFailure::conflict);
    batch.placements[0].version = INT64_MAX;
    batch.strings.push_back({{owner, text_id("comment")}, 1, "", "mixed"});
    EXPECT_FALSE(prepare_placements());
    EXPECT_EQ(failure, AdmissionFailure::rejected);
}

TEST_F(ObjectAssignments, DerivedRecordsCommitWithPrimitiveAndRequireRetainedUndoEffects)
{
    initialize();
    const auto selected = primitive();
    const auto record = primitive("records").target;
    grant({&selected, 1}, {});
    auto batch = capture({&selected, 1}, {});
    batch.propsets.desired.integers = {7};
    auto& runtime = kernel::runtime();
    const auto mode = [&](int value) {
        return runtime.execute_script("object_assignment_test.profile", "enable_derived", {Value::make_int(value)}).ok();
    };
    ASSERT_TRUE(mode(2));
    PreparedObjectAssignments prepared;
    AdmissionFailure failure;
    EXPECT_FALSE(prepare(batch, prepared, &failure));
    EXPECT_EQ(failure, AdmissionFailure::rejected);
    EXPECT_FALSE(prepared.ready());
    EXPECT_TRUE(primitive_versions.rows().empty());
    ASSERT_TRUE(mode(3));
    EXPECT_FALSE(prepare(batch, prepared, &failure));
    EXPECT_EQ(failure, AdmissionFailure::unavailable);
    EXPECT_FALSE(error.empty());
    EXPECT_FALSE(prepared.ready());
    EXPECT_TRUE(primitive_versions.rows().empty());
    ASSERT_TRUE(mode(1));
    ASSERT_TRUE(prepare(batch, prepared, &failure)) << error;
    ASSERT_EQ(prepared.effects().records.fields.size(), 1u);
    EXPECT_EQ(prepared.effects().records.fields[0].target, record);
    EXPECT_TRUE(prepared.effects().records.fields[0].expected.integers.empty());
    EXPECT_EQ(prepared.effects().records.fields[0].desired.integers, (std::vector<int32_t>{7}));
    ASSERT_TRUE(publish(prepared));
    ASSERT_EQ(primitive_versions.rows().size(), 2u);
    ObjectAssignmentBatch inverse;
    ASSERT_TRUE(reverse_object_assignments(primitives, texts, effects, inverse, error)) << error;
    const auto prepare_history = [&](const ObjectAssignmentBatch& input) {
        return prepare_object_assignments(runtime, kernel::strings(), primitives, texts, primitive_grants, text_grants,
            primitive_versions, text_versions, input, prepared, error, &failure, {}, {}, {}, {}, nullptr, {}, {}, {},
            ObjectAssignmentOrigin::retained_history, {&record, 1});
    };
    auto omitted = inverse;
    omitted.records = {};
    EXPECT_FALSE(prepare_history(omitted));
    EXPECT_EQ(failure, AdmissionFailure::conflict);
    EXPECT_FALSE(prepared.ready());
    ASSERT_TRUE(prepare_history(inverse)) << error;
    ASSERT_TRUE(publish(prepared));
    ObjectAssignmentBatch redo;
    ASSERT_TRUE(reverse_object_assignments(primitives, texts, effects, redo, error)) << error;
    ASSERT_TRUE(prepare_history(redo)) << error;
    ASSERT_TRUE(publish(prepared));
    PropsetRecordAssignmentBatch current;
    ASSERT_TRUE(capture_propset_record_assignments(runtime, primitives, {&record, 1}, primitive_versions,
        {&record, 1}, current, error))
        << error;
    EXPECT_EQ(current.fields[0].expected.integers, (std::vector<int32_t>{7}));
    EXPECT_EQ(current.fields[0].version, 4u);
}

TEST_F(ObjectAssignments, DerivedRecordsDoNotAuthorizeExplicitOverrides)
{
    initialize();
    const auto selected = primitive();
    const auto record = primitive("records").target;
    grant({&selected, 1}, {});
    auto batch = capture({&selected, 1}, {});
    batch.propsets.desired.integers = {7};
    auto& runtime = kernel::runtime();
    ASSERT_TRUE(runtime.execute_script("object_assignment_test.profile", "enable_derived", {Value::make_int(1)}).ok());
    ASSERT_TRUE(capture_propset_record_assignments(runtime, primitives, {&record, 1}, primitive_versions,
        {&record, 1}, batch.records, error))
        << error;
    auto& desired = batch.records.fields[0].desired;
    desired.count = desired.total = 1;
    desired.integers = {7};
    desired.reals = {0.0f};
    PreparedObjectAssignments prepared;
    EXPECT_FALSE(prepare(batch, prepared)); // Derived permission does not grant an explicit write.
    const auto with_grant = [&](const ObjectAssignmentBatch& input) {
        return prepare_object_assignments(runtime, kernel::strings(), primitives, texts, primitive_grants, text_grants,
            primitive_versions, text_versions, input, prepared, error, nullptr, {}, {}, {}, {}, nullptr, {}, {}, {},
            ObjectAssignmentOrigin::edit, {&record, 1});
    };
    auto different = batch;
    different.records.fields[0].desired.integers = {9};
    EXPECT_FALSE(with_grant(different));
    different = batch;
    different.records.fields[0].desired.reals = {-0.0f};
    EXPECT_FALSE(with_grant(different));
    EXPECT_TRUE(primitive_versions.rows().empty());
    ASSERT_TRUE(with_grant(batch)) << error;
    ASSERT_TRUE(publish(prepared));
    ASSERT_EQ(effects.records.fields.size(), 1u);
    EXPECT_EQ(effects.records.fields[0].desired.integers, (std::vector<int32_t>{7}));
}
