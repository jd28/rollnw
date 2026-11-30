#include "test_kernel_restore.hpp"

#include <nw/kernel/Kernel.hpp>
#include <nw/kernel/Strings.hpp>
#include <nw/objects/Area.hpp>
#include <nw/objects/Item.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/server/object_history.hpp>
#include <nw/server/workspace_history.hpp>
#include <nw/server/workspace_intents.hpp>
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

// Required kernel bootstrap hooks; the authored fields have no NWN policies.
constexpr auto combat = R"(
import core.effects as E;
[[value_type]] type Attack {
    attack_type: int; attack_result: int; attack_roll: int; attack_bonus: int;
    armor_class: int; nth_attack: int; damage_total: int; critical_multiplier: int;
    critical_threat: int; concealment: int; iteration_penalty: int;
    is_ranged: bool; target_is_creature: bool;
    effects_to_apply: array!(E.Effect); effects_to_remove: array!(E.Effect);
};
fn resolve_attack(_attacker: Creature, _target: object): Attack { var result: Attack; return result; }
fn resolve_attack_cooldown_ticks(_attacker: Creature, _ticks: int): int { return 1; }
)";
constexpr std::string_view schema_name = "object_history_test.propsets.State";
constexpr std::string_view grid_name = "object_history_test.propsets.Grid";

class ObjectHistoryTest : public ::testing::Test {
protected:
    std::filesystem::path package = std::filesystem::path{"stdlib"} / "object_history_test";
    ConfigOptions prior_options;
    TypeID schema;
    ObjectHandle owner;
    std::vector<ObjectHandle> owners;
    PropsetBindings primitives;
    TextBindings texts;
    PropsetVersions primitive_versions;
    ObjectFieldVersions text_versions;
    std::vector<PropsetRequestedField> primitive_grants;
    std::vector<PropsetGrantedField> array_grants, record_grants;
    std::vector<TextFieldSelection> text_grants;
    std::vector<ObjectSpatialTarget> spatial_grants;
    std::vector<ObjectHandle> spawn_grants;
    std::vector<ScalarVariableTarget> variable_grants;
    std::vector<InventoryPlacementTarget> placement_grants;
    ObjectHistory history;
    ObjectHistoryReceipt receipt;
    std::string error;

    void SetUp() override
    {
        nw::test::defer_game_services_restore();
        prior_options = kernel::config().options();
        kernel::services().shutdown();
        std::filesystem::create_directories(package / "data_specs");
        std::ofstream{package / "resources.json"} << "[]";
        std::ofstream{package / "package.json"} << R"({"name":"object-history-test","version":"1.0.0"})";
        std::ofstream{package / "propsets.smalls"} << R"(
import core.types as T;
[[value_type]] type Entry { key: int; weight: float; };
[[propset]] type State { records: array!(Entry); first: int; second: int; phase: float; enabled: bool; inscription: T.TextRef; history: array!(int); resources: array!(T.ResRef); };
[[propset]] type Grid { cells: int[1024]; };
)";
        std::ofstream{package / "combat.smalls"} << combat;
        std::ofstream{package / "profile.smalls"} << R"(
fn init(): bool { return true; }
fn object_instantiated(_obj: object) {}
fn match_qualifier(_obj: object, _type: int, _subtype: int, _match: int, _value: int): bool { return true; }
)";
        ConfigOptions options;
        options.profile = "object_history_test";
        options.include_install = options.include_user = false;
        kernel::config().initialize(std::move(options));
        kernel::config().set_init_module("");
        ASSERT_NO_THROW(kernel::services().start());
        schema = kernel::runtime().type_id(schema_name, false);
        ASSERT_NE(schema, invalid_type_id);
        ASSERT_EQ(kernel::runtime().type_id("nwn1.propsets.CreatureStats", false), invalid_type_id);
        configure();
        owner = add_owner();
        grant_all();
        ASSERT_TRUE(bind_propset_versions(kernel::runtime(), primitives, {}, primitive_versions, error)) << error;
        ASSERT_TRUE(bind_object_field_versions(kernel::runtime(), texts, {}, text_versions, error)) << error;
        std::vector<ObjectHistoryReference> expired;
        ASSERT_TRUE(bind_object_history(primitives, texts, history, expired, error)) << error;
        const std::array streams{ObjectHistoryStreamRegistration{1, 0}, ObjectHistoryStreamRegistration{2, 0}};
        ASSERT_TRUE(register_object_history_streams(history, streams, error)) << error;
    }
    void TearDown() override
    {
        kernel::services().shutdown();
        std::filesystem::remove_all(package);
        kernel::config().initialize(prior_options);
    }
    void configure(uint64_t world = 41, uint64_t generation = 5)
    {
        std::vector<PropsetViewField> fields;
        std::vector<PropsetAssignmentDefinition> assignments;
        for (const auto name : {"first", "second", "phase", "enabled", "history", "resources"}) {
            fields.push_back({std::string{schema_name}, name});
            assignments.push_back({std::string{schema_name}, name});
        }
        assignments.push_back({std::string{schema_name}, "records"});
        fields.push_back({std::string{grid_name}, "cells"});
        assignments.push_back({std::string{grid_name}, "cells"});
        const PropsetViewDefinition view{"state", std::move(fields)};
        PropsetViewBindings compiled;
        ASSERT_TRUE(declare_propset_views(kernel::runtime(), world, generation, {&view, 1}, compiled, error, {}, assignments)) << error;
        primitives = compiled.fields();
        const std::array declarations{TextAssignmentDefinition{"inscription", ObjectTextStorage::propset_text_ref, std::string{schema_name}, "inscription"},
            TextAssignmentDefinition{"label", ObjectTextStorage::object_name},
            TextAssignmentDefinition{"tag", ObjectTextStorage::object_tag},
            TextAssignmentDefinition{"comment", ObjectTextStorage::object_comment}};
        ASSERT_TRUE(declare_text_assignments(kernel::runtime(), world, generation, declarations, texts, error)) << error;
    }
    ObjectHandle add_owner()
    {
        auto* item = kernel::objects().make<Item>();
        if (!item) {
            ADD_FAILURE();
            return ObjectHandle{};
        }
        owners.push_back(item->handle());
        item->name.add(LanguageID::english, "Initial");
        const auto component = kernel::runtime().get_or_create_propset_ref(schema, item->handle());
        EXPECT_EQ(component.storage, ValueStorage::propset);
        return item->handle();
    }
    PropsetRequestedField primitive(std::string_view name = "first", uint32_t first = 0, uint32_t count = 1, ObjectHandle object = ObjectHandle{}) const
    {
        const auto& schemas = primitives.manifest().schemas;
        const auto found = std::ranges::find(schemas, name == "cells" ? grid_name : schema_name, &PropsetSchema::name);
        if (found == schemas.end()) {
            ADD_FAILURE();
            return {{ObjectHandle{}, 0, 0}, 0, 1};
        }
        const auto selected = std::ranges::find(found->fields, name, &PropsetSchemaField::name);
        if (selected == found->fields.end()) {
            ADD_FAILURE();
            return {{ObjectHandle{}, 0, 0}, 0, 1};
        }
        return {{object.id == object_invalid ? owner : object, uint32_t(found - schemas.begin() + 1), uint32_t(selected - found->fields.begin() + 1)}, first, count};
    }
    TextFieldSelection text(std::string_view name = "inscription", LanguageID language = LanguageID::english, ObjectHandle object = ObjectHandle{}) const
    {
        const auto fields = texts.fields();
        const auto found = std::ranges::find(fields, name, &TextFieldDescription::name);
        if (found == fields.end()) {
            ADD_FAILURE();
            return {ObjectHandle{}, 0, 0};
        }
        return {object.id == object_invalid ? owner : object, uint32_t(found - fields.begin() + 1), Language::to_runtime_id(language, false)};
    }
    TextFieldSelection strref(std::string_view name = "inscription", ObjectHandle object = ObjectHandle{}) const
    {
        auto result = text(name, LanguageID::english, object);
        result.translation = UINT32_MAX;
        return result;
    }
    TextFieldSelection plain(std::string_view name) const
    {
        auto result = text(name);
        result.translation = plain_text_selector;
        return result;
    }
    ObjectAssignmentBatch string_edit(std::string_view name, std::string value)
    {
        const auto selection = plain(name);
        auto result = capture({}, {&selection, 1});
        if (!result.strings.empty()) { result.strings[0].desired = std::move(value); }
        return result;
    }
    std::string string_value(std::string_view name)
    {
        const auto selection = plain(name);
        auto result = capture({}, {&selection, 1});
        return result.strings.empty() ? std::string{} : result.strings[0].expected;
    }
    void grant_all()
    {
        primitive_grants.clear();
        array_grants.clear();
        text_grants.clear();
        for (const auto object : owners) {
            if (!kernel::objects().get_object_base(object)) { continue; }
            for (const auto name : {"first", "second", "phase", "enabled"}) {
                primitive_grants.push_back(primitive(name, 0, 1, object));
            }
            array_grants.push_back(primitive("history", 0, 1, object).target);
            array_grants.push_back(primitive("resources", 0, 1, object).target);
            primitive_grants.push_back(primitive("cells", 0, 1024, object));
            for (const auto name : {"tag", "comment"}) {
                auto selection = plain(name);
                selection.owner = object;
                text_grants.push_back(selection);
            }
            for (const auto name : {"label", "inscription"}) {
                text_grants.push_back(text(name, LanguageID::english, object));
                text_grants.push_back(text(name, LanguageID::french, object));
                text_grants.push_back(strref(name, object));
            }
        }
        std::ranges::sort(primitive_grants, {}, [](const auto& row) { return std::tie(row.target, row.first); });
        std::ranges::sort(text_grants);
        std::ranges::sort(array_grants);
    }
    ObjectAssignmentBatch capture(std::span<const PropsetRequestedField> selected, std::span<const TextFieldSelection> strings = {})
    {
        ObjectAssignmentBatch result;
        EXPECT_TRUE(capture_object_assignments(kernel::runtime(), kernel::strings(), primitives, texts, primitive_grants, text_grants,
            primitive_versions, text_versions, selected, strings, result, error))
            << error;
        return result;
    }
    ObjectAssignmentBatch number(int32_t value, std::string_view name = "first", ObjectHandle object = ObjectHandle{})
    {
        const auto selected = primitive(name, 0, 1, object);
        auto result = capture({&selected, 1});
        if (!result.propsets.desired.integers.empty()) { result.propsets.desired.integers[0] = value; }
        return result;
    }
    int32_t value(std::string_view name = "first", ObjectHandle object = ObjectHandle{})
    {
        const auto selected = primitive(name, 0, 1, object);
        const auto current = capture({&selected, 1});
        EXPECT_EQ(current.propsets.expected.integers.size(), 1u);
        return current.propsets.expected.integers.empty() ? 0 : current.propsets.expected.integers[0];
    }
    std::vector<std::vector<uint8_t>> native() const
    {
        std::vector<std::vector<uint8_t>> result;
        auto& rt = kernel::runtime();
        for (const auto object : owners) {
            const auto* live = kernel::objects().get_object_base(object);
            if (!live || live->handle() != object) { continue; }
            const auto ref = rt.find_propset_ref(schema, object);
            if (ref.storage == ValueStorage::propset) {
                result.emplace_back(ref.data.propset_ptr, ref.data.propset_ptr + sizeof(PropsetHeader) + rt.get_struct_def(schema)->size);
            }
        }
        return result;
    }
    const ObjectHistoryStream* stream(int64_t id = 1) const
    {
        const auto rows = history.streams();
        const auto found = std::ranges::find(rows, id, &ObjectHistoryStream::stream);
        return found == rows.end() ? nullptr : &*found;
    }
    const ObjectHistoryEntry* entry(int64_t operation, int64_t id = 1) const { return history.find({id, operation}); }
    ObjectAssignmentBatch move(ObjectSpatialField field, glm::vec3 desired)
    {
        const ObjectSpatialTarget target{owner, field};
        ObjectAssignmentBatch batch;
        EXPECT_TRUE(capture_object_assignments(kernel::runtime(), kernel::strings(), primitives, texts, {}, {},
            primitive_versions, text_versions, {}, {}, batch, error, spatial_grants, {&target, 1}))
            << error;
        if (!batch.spatial.empty()) { batch.spatial[0].desired = desired; }
        return batch;
    }
    InventoryPlacementTarget add_inventory_item()
    {
        auto* container = kernel::objects().get<Item>(owner);
        auto* item = kernel::objects().make<Item>();
        auto* layout = kernel::objects().components().get_or_create_item_layout(item->handle());
        layout->inventory_width = layout->inventory_height = 1;
        auto* grid = kernel::objects().components().get_or_create_inventory(*container, 1, 4, 4);
        EXPECT_TRUE(grid->add_item(item));
        InventoryPlacementTarget target{owner, item->handle()};
        placement_grants.push_back(target);
        std::ranges::sort(placement_grants);
        return target;
    }
    ObjectAssignmentBatch placement(InventoryPlacementTarget target, uint16_t x)
    {
        auto batch = capture({});
        batch.placements.resize(1);
        EXPECT_TRUE(capture_inventory_assignment_rows(kernel::runtime(), texts, text_versions, placement_grants,
            {&target, 1}, batch.placements, error))
            << error;
        batch.placements[0].desired.x = x;
        return batch;
    }
    uint16_t placement_x(InventoryPlacementTarget target)
    {
        InventoryPlacementAssignment row;
        EXPECT_TRUE(capture_inventory_placements({&target, 1}, {&row, 1}, error)) << error;
        return row.expected.x;
    }
    ObjectAssignmentBatch variable(std::string name, int32_t desired)
    {
        const ScalarVariableTarget target{owner, std::move(name), ScalarVariableType::integer};
        ObjectAssignmentBatch batch;
        EXPECT_TRUE(capture_object_assignments(kernel::runtime(), kernel::strings(), primitives, texts, {}, {},
            primitive_versions, text_versions, {}, {}, batch, error, {}, {}, {}, {}, variable_grants, {&target, 1}))
            << error;
        if (!batch.variables.empty()) {
            batch.variables[0].values.desired_present = true;
            batch.variables[0].values.desired.integer = desired;
        }
        return batch;
    }
    ObjectAssignmentBatch arrays(std::vector<int32_t> desired)
    {
        auto batch = capture({});
        const auto target = primitive("history").target;
        EXPECT_TRUE(capture_propset_array_assignments(kernel::runtime(), primitives, array_grants,
            primitive_versions, {&target, 1}, batch.arrays, error))
            << error;
        if (!batch.arrays.fields.empty()) {
            batch.arrays.fields[0].after_count = static_cast<uint32_t>(desired.size());
            batch.arrays.desired.integers = std::move(desired);
        }
        return batch;
    }
    std::vector<int32_t> array_values() { return arrays({}).arrays.expected.integers; }
    bool prepare(int64_t sequence, const ObjectAssignmentBatch& batch, PreparedObjectHistory& output,
        int64_t id = 1, std::span<const ObjectHistoryReference> discards = {})
    {
        return prepare_object_history_edits(kernel::runtime(), kernel::strings(), primitives, texts, primitive_grants, text_grants,
            primitive_versions, text_versions, history, {id, sequence}, batch, discards, output, error, nullptr, spatial_grants, spawn_grants, variable_grants, placement_grants, nullptr, {}, array_grants, record_grants);
    }
    bool publish(PreparedObjectHistory& prepared)
    {
        return publish_object_history_edits(kernel::runtime(), kernel::strings(), primitive_versions, text_versions,
            history, std::move(prepared), receipt);
    }
    bool edit(int64_t sequence, const ObjectAssignmentBatch& batch, int64_t id = 1,
        std::span<const ObjectHistoryReference> discards = {})
    {
        PreparedObjectHistory prepared;
        return prepare(sequence, batch, prepared, id, discards) && publish(prepared);
    }
    bool compensate(int64_t sequence, ObjectHistorySelection selected, int64_t id = 1)
    {
        PreparedObjectHistory prepared;
        return prepare_object_history_compensations(kernel::runtime(), kernel::strings(), primitives, texts, primitive_grants, text_grants,
                   primitive_versions, text_versions, history, {id, sequence}, selected, prepared, error, nullptr, spatial_grants, spawn_grants, variable_grants, placement_grants, nullptr, {}, array_grants, record_grants)
            && publish(prepared);
    }
    bool undo(int64_t sequence, int64_t operation, int64_t id = 1)
    {
        const auto* selected = entry(operation, id);
        if (!selected) {
            ADD_FAILURE();
            return false;
        }
        return compensate(sequence, {{id, operation}, selected->transition, ObjectHistoryPhase::applied}, id);
    }
    bool redo(int64_t sequence, int64_t operation, int64_t id = 1)
    {
        const auto* selected = entry(operation, id);
        if (!selected) {
            ADD_FAILURE();
            return false;
        }
        return compensate(sequence, {{id, operation}, selected->transition, ObjectHistoryPhase::undone}, id);
    }
    template <typename Action>
    void reject(Action&& action)
    {
        const std::vector<ObjectHistoryStream> before(history.streams().begin(), history.streams().end());
        const auto serial = history.mutation_serial();
        const auto bytes = history.bytes();
        const auto native_before = native();
        const std::vector<PropsetSlotVersion> primitive_before(primitive_versions.rows().begin(), primitive_versions.rows().end());
        const std::vector<TextSlotVersion> text_before(text_versions.rows().begin(), text_versions.rows().end());
        std::vector<LocString> names;
        for (const auto object : owners) {
            const auto* live = kernel::objects().get_object_base(object);
            if (live && live->handle() == object) { names.push_back(live->name); }
        }
        const auto reference_count = kernel::strings().authoring_text_ref_count();
        const auto reference_bytes = kernel::strings().authoring_text_bytes();
        const auto prior_receipt = receipt;
        error.clear();
        EXPECT_FALSE(action());
        EXPECT_FALSE(error.empty());
        EXPECT_EQ(history.mutation_serial(), serial);
        EXPECT_EQ(history.bytes(), bytes);
        ASSERT_EQ(history.streams().size(), before.size());
        for (size_t i = 0; i < before.size(); ++i) {
            const auto& old = before[i];
            const auto& current = history.streams()[i];
            EXPECT_EQ(current.stream, old.stream);
            EXPECT_EQ(current.accepted_sequence, old.accepted_sequence);
            EXPECT_EQ(current.bytes, old.bytes);
            ASSERT_EQ(current.entries.size(), old.entries.size());
            for (size_t j = 0; j < old.entries.size(); ++j) {
                const auto& a = current.entries[j];
                const auto& b = old.entries[j];
                EXPECT_EQ(a.operation, b.operation);
                EXPECT_EQ(a.transition, b.transition);
                EXPECT_EQ(a.phase, b.phase);
                EXPECT_EQ(a.effects, b.effects);
                EXPECT_EQ(a.primitive_guards, b.primitive_guards);
                EXPECT_EQ(a.localized_guards, b.localized_guards);
                EXPECT_EQ(a.strref_guards, b.strref_guards);
                EXPECT_EQ(a.string_guards, b.string_guards);
                EXPECT_EQ(a.primitive_order, b.primitive_order);
                EXPECT_EQ(a.localized_order, b.localized_order);
                EXPECT_EQ(a.strref_order, b.strref_order);
                EXPECT_EQ(a.string_order, b.string_order);
                EXPECT_EQ(a.owners, b.owners);
                EXPECT_EQ(a.bytes, b.bytes);
            }
        }
        EXPECT_EQ(native(), native_before);
        EXPECT_EQ((std::vector<PropsetSlotVersion>{primitive_versions.rows().begin(), primitive_versions.rows().end()}), primitive_before);
        EXPECT_EQ((std::vector<TextSlotVersion>{text_versions.rows().begin(), text_versions.rows().end()}), text_before);
        size_t index = 0;
        for (const auto object : owners) {
            const auto* live = kernel::objects().get_object_base(object);
            if (live && live->handle() == object) { EXPECT_EQ(live->name, names[index++]); }
        }
        EXPECT_EQ(kernel::strings().authoring_text_ref_count(), reference_count);
        EXPECT_EQ(kernel::strings().authoring_text_bytes(), reference_bytes);
        EXPECT_EQ(receipt, prior_receipt);
    }
};

TEST_F(ObjectHistoryTest, MembershipHistoryPreservesHandlesAndRejectsStalePublication)
{
    auto* area = kernel::objects().make<Area>();
    ASSERT_NE(area, nullptr);
    area->items.push_back(kernel::objects().get<Item>(owner));
    ObjectMembershipEffects input;
    // Archive semantics are the lifecycle admission layer's responsibility.
    input.members.push_back({area->handle(), owner, 0, true, "{}"});
    input.collections.push_back({area->handle(), ObjectType::item, 1, 2});
    PreparedObjectHistory prepared;
    ASSERT_TRUE(prepare_object_history_memberships(primitives, texts, history, {1, 1}, input, {}, prepared, error)) << error;
    EXPECT_EQ(area->items.size(), 1u);
    EXPECT_EQ(history.find({1, 1}), nullptr);
    ObjectHistoryChanges described;
    ASSERT_TRUE(describe_object_history_edits(history, prepared, described, error)) << error;
    ASSERT_NE(described.memberships, nullptr);
    EXPECT_EQ(*described.memberships, input);
    auto invalid = input;
    invalid.collections.clear();
    EXPECT_FALSE(prepare_object_history_memberships(primitives, texts, history, {1, 1}, invalid, {}, prepared, error));
    EXPECT_TRUE(prepared.ready());
    invalid = input;
    invalid.members[0].archive.resize(4 * 1024 * 1024 + 1, 'x');
    EXPECT_FALSE(prepare_object_history_memberships(primitives, texts, history, {1, 1}, invalid, {}, prepared, error));
    EXPECT_TRUE(prepared.ready());
    PreparedObjectHistory moved = std::move(prepared);
    EXPECT_FALSE(prepared.ready());
    prepared = std::move(moved);
    EXPECT_FALSE(moved.ready());
    WorkspaceHistoryChanges durable;
    durable.encoded_operations = "unchanged";
    EXPECT_FALSE(prepare_workspace_history(kernel::runtime(), primitives, texts, {}, history, prepared, durable, error));
    EXPECT_EQ(durable.encoded_operations, "unchanged"); // No silent field-only durable record.
    ASSERT_TRUE(publish(prepared));
    EXPECT_TRUE(area->items.empty());
    EXPECT_TRUE(kernel::objects().valid(owner));
    ASSERT_NE(history.find({1, 1}), nullptr);
    EXPECT_EQ(history.find({1, 1})->memberships, input);
    auto undo_selection = ObjectHistorySelection{{1, 1}, 1, ObjectHistoryPhase::applied};
    ASSERT_TRUE(prepare_object_history_memberships(primitives, texts, history, {1, 2}, {}, {}, prepared, error, &undo_selection)) << error;
    ASSERT_TRUE(publish(prepared));
    ASSERT_EQ(area->items.size(), 1u);
    EXPECT_EQ(area->items[0]->handle(), owner);
    EXPECT_EQ(receipt.phase, ObjectHistoryPhase::undone);
    auto redo_selection = ObjectHistorySelection{{1, 1}, 2, ObjectHistoryPhase::undone};
    ASSERT_TRUE(prepare_object_history_memberships(primitives, texts, history, {1, 3}, {}, {}, prepared, error, &redo_selection)) << error;
    ASSERT_TRUE(publish(prepared));
    EXPECT_TRUE(area->items.empty());
    undo_selection.transition = 3;
    ASSERT_TRUE(prepare_object_history_memberships(primitives, texts, history, {1, 4}, {}, {}, prepared, error, &undo_selection)) << error;
    const std::array rows{AreaMembershipRow{owner, 0}};
    PreparedAreaMemberships native;
    ASSERT_TRUE(prepare_area_memberships(kernel::objects(), *area, rows, true, native, error)) << error;
    publish_area_memberships(std::move(native));
    ASSERT_TRUE(prepare_area_memberships(kernel::objects(), *area, rows, false, native, error)) << error;
    publish_area_memberships(std::move(native));
    EXPECT_FALSE(publish(prepared)); // Simulated forbidden interleaving is detected before mutation.
    EXPECT_TRUE(area->items.empty());
    EXPECT_EQ(history.find({1, 1})->transition, 3);
    EXPECT_FALSE(prepare_object_history_memberships(primitives, texts, history, {1, 4}, {}, {}, prepared, error, &undo_selection));
    EXPECT_TRUE(kernel::objects().valid(owner));
}

TEST_F(ObjectHistoryTest, InitialMembershipInsertionUndoesAndRedoesTheSameHandle)
{
    auto* area = kernel::objects().make<Area>();
    ASSERT_NE(area, nullptr);
    ObjectMembershipEffects input;
    input.members.push_back({area->handle(), owner, 0, false, "{}"});
    input.collections.push_back({area->handle(), ObjectType::item, 1, 2});
    PreparedObjectHistory prepared;
    ASSERT_TRUE(prepare_object_history_memberships(primitives, texts, history, {1, 1}, input, {}, prepared, error)) << error;
    EXPECT_TRUE(area->items.empty());
    EXPECT_EQ(history.find({1, 1}), nullptr);
    auto invalid = input;
    invalid.members[0].index = 1; // Cannot insert beyond the empty collection.
    EXPECT_FALSE(prepare_object_history_memberships(primitives, texts, history, {1, 1}, invalid, {}, prepared, error));
    EXPECT_TRUE(prepared.ready());
    ASSERT_TRUE(publish(prepared));
    ASSERT_EQ(area->items.size(), 1u);
    EXPECT_EQ(area->items[0]->handle(), owner);
    auto selection = ObjectHistorySelection{{1, 1}, 1, ObjectHistoryPhase::applied};
    ASSERT_TRUE(prepare_object_history_memberships(primitives, texts, history, {1, 2}, {}, {}, prepared, error, &selection)) << error;
    EXPECT_EQ(area->items.size(), 1u);
    ASSERT_TRUE(publish(prepared));
    EXPECT_TRUE(area->items.empty());
    EXPECT_TRUE(kernel::objects().valid(owner));
    EXPECT_EQ(receipt.phase, ObjectHistoryPhase::undone);
    selection = {{1, 1}, 2, ObjectHistoryPhase::undone};
    ASSERT_TRUE(prepare_object_history_memberships(primitives, texts, history, {1, 3}, {}, {}, prepared, error, &selection)) << error;
    ASSERT_TRUE(publish(prepared));
    ASSERT_EQ(area->items.size(), 1u);
    EXPECT_EQ(area->items[0]->handle(), owner);
    EXPECT_EQ(receipt.phase, ObjectHistoryPhase::applied);
    selection = {{1, 1}, 3, ObjectHistoryPhase::applied};
    ASSERT_TRUE(prepare_object_history_memberships(primitives, texts, history, {1, 4}, {}, {}, prepared, error, &selection)) << error;
    ++area->membership_revisions[area_membership_index(ObjectType::item)];
    EXPECT_FALSE(publish(prepared));
    ASSERT_EQ(area->items.size(), 1u);
    EXPECT_EQ(history.find({1, 1})->transition, 3);
    // The fixture retains ownership of owner; release the test Area only.
    area->items.clear();
    kernel::objects().destroy(area->handle());
}

TEST_F(ObjectHistoryTest, MembershipCompensationsRebaseSameStreamCollectionGuards)
{
    auto* area = kernel::objects().make<Area>();
    ASSERT_NE(area, nullptr);
    const auto second = add_owner();
    area->items = {kernel::objects().get<Item>(owner), kernel::objects().get<Item>(second)};
    auto remove = [&](ObjectHandle object, int64_t sequence) {
        const auto version = area->membership_revisions[area_membership_index(ObjectType::item)];
        ObjectMembershipEffects input;
        input.members.push_back({area->handle(), object, 0, true, "{}"});
        input.collections.push_back({area->handle(), ObjectType::item, version, version + 1});
        PreparedObjectHistory prepared;
        return prepare_object_history_memberships(primitives, texts, history, {1, sequence}, input, {}, prepared, error) && publish(prepared);
    };
    auto compensate_members = [&](int64_t operation, int64_t sequence) {
        const auto* entry = history.find({1, operation});
        if (!entry) { return false; }
        ObjectHistorySelection selection{{1, operation}, entry->transition, entry->phase};
        PreparedObjectHistory prepared;
        return prepare_object_history_memberships(primitives, texts, history, {1, sequence}, {}, {}, prepared, error, &selection) && publish(prepared);
    };
    ASSERT_TRUE(remove(owner, 1)) << error;
    ASSERT_TRUE(remove(second, 2)) << error;
    EXPECT_FALSE(compensate_members(1, 3)); // A later structural edit still occupies the collection guard.
    ASSERT_TRUE(compensate_members(2, 3)) << error;
    EXPECT_EQ(history.find({1, 1})->membership_guards[0], 4u);
    ASSERT_TRUE(compensate_members(1, 4)) << error;
    ASSERT_EQ(area->items.size(), 2u);
    EXPECT_EQ(area->items[0]->handle(), owner);
    EXPECT_EQ(area->items[1]->handle(), second);
    ASSERT_TRUE(compensate_members(1, 5)) << error;
    ASSERT_TRUE(compensate_members(2, 6)) << error;
    EXPECT_TRUE(area->items.empty());
    EXPECT_TRUE(kernel::objects().valid(owner));
    EXPECT_TRUE(kernel::objects().valid(second));
    std::vector<ObjectHistoryReference> expired;
    const std::array streams{int64_t{1}};
    ASSERT_TRUE(retire_object_history_streams(history, streams, expired, error)) << error;
    EXPECT_EQ(expired.size(), 2u);
    EXPECT_TRUE(kernel::objects().valid(owner)); // Retention owner releases objects after durable retirement.
}

TEST_F(ObjectHistoryTest, RemoteMembershipRoundTripDoesNotRebasePersonalGuards)
{
    auto* area = kernel::objects().make<Area>();
    ASSERT_NE(area, nullptr);
    const auto second = add_owner();
    area->items = {kernel::objects().get<Item>(owner), kernel::objects().get<Item>(second)};
    auto remove = [&](ObjectHandle object, int64_t stream) {
        const auto version = area->membership_revisions[area_membership_index(ObjectType::item)];
        ObjectMembershipEffects input;
        input.members.push_back({area->handle(), object, 0, true, "{}"});
        input.collections.push_back({area->handle(), ObjectType::item, version, version + 1});
        PreparedObjectHistory prepared;
        return prepare_object_history_memberships(primitives, texts, history, {stream, 1}, input, {}, prepared, error) && publish(prepared);
    };
    ASSERT_TRUE(remove(owner, 1)) << error;
    ASSERT_TRUE(remove(second, 2)) << error;
    ObjectHistorySelection other{{2, 1}, 1, ObjectHistoryPhase::applied};
    PreparedObjectHistory prepared;
    ASSERT_TRUE(prepare_object_history_memberships(primitives, texts, history, {2, 2}, {}, {}, prepared, error, &other)) << error;
    ASSERT_TRUE(publish(prepared));
    ASSERT_EQ(area->items.size(), 1u);
    EXPECT_EQ(area->items[0]->handle(), second);
    EXPECT_EQ(history.find({1, 1})->membership_guards[0], 2u);
    ObjectHistorySelection own{{1, 1}, 1, ObjectHistoryPhase::applied};
    EXPECT_FALSE(prepare_object_history_memberships(primitives, texts, history, {1, 2}, {}, {}, prepared, error, &own));
    EXPECT_FALSE(prepare_object_history_memberships(primitives, texts, history, {1, 2}, {}, {}, prepared, error, &other));
    EXPECT_EQ(area->items.size(), 1u);
    EXPECT_EQ(history.find({1, 1})->transition, 1);
    EXPECT_TRUE(kernel::objects().valid(owner));
}

TEST_F(ObjectHistoryTest, VariableStreamsUndoDisjointSlotsAndRetainRemoteConflicts)
{
    variable_grants = {{owner, "a", ScalarVariableType::integer}, {owner, "b", ScalarVariableType::integer}};
    ASSERT_TRUE(edit(1, variable("a", 11), 1)) << error;
    ASSERT_TRUE(edit(1, variable("b", 22), 2)) << error;
    ASSERT_TRUE(undo(2, 1, 1)) << error;
    auto a = variable("a", 99);
    auto b = variable("b", 99);
    EXPECT_FALSE(a.variables[0].values.expected_present);
    EXPECT_EQ(b.variables[0].values.expected.integer, 22);
    EXPECT_EQ(entry(1, 2)->variable_guards, (std::vector<uint64_t>{2}));
    ASSERT_TRUE(redo(3, 1, 1)) << error;
    ASSERT_TRUE(edit(2, variable("a", 33), 2)) << error;
    EXPECT_FALSE(undo(4, 1, 1));
    EXPECT_EQ(stream(1)->accepted_sequence, 3);
    EXPECT_EQ(variable("a", 99).variables[0].values.expected.integer, 33);
    ASSERT_TRUE(undo(3, 1, 2)) << error; // b remains independent of stream 2's a edit.
    EXPECT_FALSE(variable("b", 99).variables[0].values.expected_present);
    EXPECT_EQ(variable("a", 99).variables[0].values.expected.integer, 33);
}

TEST_F(ObjectHistoryTest, ConsecutiveVariableUndoRedoRebasesOnlyActiveGuards)
{
    variable_grants = {{owner, "a", ScalarVariableType::integer}};
    ASSERT_TRUE(edit(1, variable("a", 1))) << error;
    ASSERT_TRUE(edit(2, variable("a", 2))) << error;
    ASSERT_TRUE(undo(3, 2)) << error;
    EXPECT_EQ(entry(1)->variable_guards, (std::vector<uint64_t>{4}));
    EXPECT_EQ(entry(1)->effects.variables[0].after_version, 2u);
    ASSERT_TRUE(undo(4, 1)) << error;
    EXPECT_FALSE(variable("a", 9).variables[0].values.expected_present);
    ASSERT_TRUE(redo(5, 1)) << error;
    EXPECT_EQ(entry(2)->variable_guards, (std::vector<uint64_t>{6}));
    EXPECT_EQ(entry(2)->effects.variables[0].after_version, 4u);
    ASSERT_TRUE(redo(6, 2)) << error;
    EXPECT_EQ(variable("a", 9).variables[0].values.expected.integer, 2);
    EXPECT_EQ(stream()->accepted_sequence, 6);
}

TEST_F(ObjectHistoryTest, PreparedDescriptionBorrowsMixedEffectsAndMapsPrimitivePackingOrder)
{
    ASSERT_TRUE(edit(1, number(7))) << error;
    std::array selected{primitive(), primitive("second")};
    std::ranges::sort(selected, std::greater{}, &PropsetRequestedField::target);
    const std::array strings{text("inscription", LanguageID::french), text(), strref("label"), strref()};
    auto batch = capture(selected, strings);
    for (auto& value : batch.propsets.desired.integers) {
        value += 11;
    }
    for (size_t i = 0; i < batch.localized.size(); ++i) {
        batch.localized[i].desired_present = true;
        batch.localized[i].desired = "Text " + std::to_string(i);
    }
    for (size_t i = 0; i < batch.strrefs.size(); ++i) {
        batch.strrefs[i].desired = static_cast<uint32_t>(20 + i);
    }
    PreparedObjectHistory prepared;
    ASSERT_TRUE(prepare(2, batch, prepared)) << error;
    const auto serial = history.mutation_serial();
    ObjectHistoryChanges changes;
    ASSERT_TRUE(describe_object_history_edits(history, prepared, changes, error)) << error;
    EXPECT_EQ(history.mutation_serial(), serial);
    EXPECT_EQ(changes.request, (ObjectHistoryRequest{1, 2}));
    EXPECT_EQ(changes.world, history.world());
    EXPECT_EQ(changes.generation, history.generation());
    EXPECT_EQ(changes.runtime_generation, history.runtime_generation());
    EXPECT_EQ(changes.replacement, UINT32_MAX);
    const auto* prior_stream = stream();
    ASSERT_NE(prior_stream, nullptr);
    EXPECT_EQ(changes.entries.data(), prior_stream->entries.data());
    ASSERT_EQ(changes.entries.size(), 1u);
    EXPECT_EQ(changes.effects, &prepared.effects());
    ASSERT_NE(changes.receipt, nullptr);
    EXPECT_EQ(changes.receipt->reference, (ObjectHistoryReference{1, 2}));
    EXPECT_TRUE(changes.receipt->changed);
    EXPECT_TRUE(changes.rebases.empty());
    ASSERT_EQ(changes.primitive_order.size(), 2u);
    EXPECT_EQ(changes.primitive_order[0], 1u);
    EXPECT_EQ(changes.primitive_order[1], 0u);
    ObjectAssignmentBatch packed;
    ASSERT_TRUE(forward_object_assignments(primitives, texts, *changes.effects, packed, error)) << error;
    for (size_t i = 0; i < changes.primitive_order.size(); ++i) {
        const auto index = changes.primitive_order[i];
        const auto& effect = changes.effects->propsets.fields[index];
        EXPECT_EQ(packed.propsets.versions[i], effect.before_version);
        EXPECT_EQ(changes.primitive_guards[index], effect.after_version);
    }
    ASSERT_EQ(changes.localized_guards.size(), 2u);
    ASSERT_EQ(changes.strref_guards.size(), 2u);
    for (size_t i = 0; i < packed.localized.size(); ++i) {
        EXPECT_EQ(packed.localized[i].target, changes.effects->localized[i].target);
        EXPECT_EQ(packed.localized[i].target, batch.localized[i].target);
        EXPECT_EQ(changes.localized_guards[i], changes.effects->localized[i].after_version);
    }
    for (size_t i = 0; i < packed.strrefs.size(); ++i) {
        EXPECT_EQ(packed.strrefs[i].target, changes.effects->strrefs[i].target);
        EXPECT_EQ(packed.strrefs[i].target, batch.strrefs[i].target);
        EXPECT_EQ(changes.strref_guards[i], changes.effects->strrefs[i].after_version);
    }
}

TEST_F(ObjectHistoryTest, PreparedDescriptionExposesExactCompensationRebasesBeforePublication)
{
    const auto field = primitive();
    const std::array strings{text(), strref()};
    const auto update = [&](int32_t number, std::string label, uint32_t reference) {
        auto batch = capture({&field, 1}, strings);
        batch.propsets.desired.integers[0] = number;
        batch.localized[0].desired_present = true;
        batch.localized[0].desired = std::move(label);
        batch.strrefs[0].desired = reference;
        return batch;
    };
    ASSERT_TRUE(edit(1, update(1, "One", 1))) << error;
    ASSERT_TRUE(edit(2, update(2, "Two", 2))) << error;
    PreparedObjectHistory prepared;
    ASSERT_TRUE(prepare_object_history_compensations(kernel::runtime(), kernel::strings(), primitives, texts,
        primitive_grants, text_grants, primitive_versions, text_versions, history, {1, 3},
        {{1, 2}, 2, ObjectHistoryPhase::applied}, prepared, error))
        << error;
    ObjectHistoryChanges changes;
    ASSERT_TRUE(describe_object_history_edits(history, prepared, changes, error)) << error;
    ASSERT_EQ(changes.entries.size(), 2u);
    EXPECT_EQ(changes.replacement, 1u);
    EXPECT_EQ(changes.entries[changes.replacement].operation, 2);
    EXPECT_EQ(changes.receipt->reference, (ObjectHistoryReference{1, 2}));
    EXPECT_EQ(changes.receipt->transition, 3);
    EXPECT_EQ(changes.receipt->phase, ObjectHistoryPhase::undone);
    ASSERT_EQ(changes.rebases.size(), 3u);
    const std::array partitions{ObjectHistoryPartition::primitive, ObjectHistoryPartition::localized, ObjectHistoryPartition::strref};
    for (size_t i = 0; i < partitions.size(); ++i) {
        const auto& patch = changes.rebases[i];
        EXPECT_EQ(patch.entry, 0u);
        EXPECT_EQ(changes.entries[patch.entry].operation, 1);
        EXPECT_EQ(patch.slot, 0u);
        EXPECT_EQ(patch.partition, partitions[i]);
        EXPECT_EQ(patch.version, 4u);
    }
    EXPECT_EQ(changes.entries[0].primitive_guards[0], 2u);
    EXPECT_EQ(changes.entries[0].localized_guards[0], 2u);
    EXPECT_EQ(changes.entries[0].strref_guards[0], 2u);
    // Save only owned expected metadata; the borrowed description expires at publish.
    const auto expected = std::vector<ObjectHistoryGuardPatch>{changes.rebases.begin(), changes.rebases.end()};
    ASSERT_TRUE(publish(prepared));
    EXPECT_EQ(entry(1)->primitive_guards[0], expected[0].version);
    EXPECT_EQ(entry(1)->localized_guards[0], expected[1].version);
    EXPECT_EQ(entry(1)->strref_guards[0], expected[2].version);
}

TEST_F(ObjectHistoryTest, PreparedDescriptionReportsExactExpiryAndNoopKeepsRedoBranch)
{
    ASSERT_TRUE(edit(1, number(1))) << error;
    ASSERT_TRUE(undo(2, 1)) << error;
    const std::array discards{ObjectHistoryReference{1, 1}};
    PreparedObjectHistory prepared;
    ASSERT_TRUE(prepare(3, number(0), prepared, 1, discards)) << error;
    ObjectHistoryChanges changes;
    ASSERT_TRUE(describe_object_history_edits(history, prepared, changes, error)) << error;
    ASSERT_NE(changes.effects, nullptr);
    ASSERT_NE(changes.receipt, nullptr);
    EXPECT_FALSE(changes.receipt->changed);
    EXPECT_EQ(changes.receipt->transition, 3);
    EXPECT_EQ(changes.receipt->reference, ObjectHistoryReference{});
    EXPECT_TRUE(changes.receipt->expired.empty());
    EXPECT_TRUE(changes.effects->propsets.fields.empty());
    EXPECT_TRUE(changes.primitive_guards.empty());
    EXPECT_TRUE(changes.primitive_order.empty());
    EXPECT_TRUE(changes.rebases.empty());
    ASSERT_TRUE(publish(prepared));
    ASSERT_NE(entry(1), nullptr);
    ASSERT_TRUE(prepare(4, number(9), prepared, 1, discards)) << error;
    ASSERT_TRUE(describe_object_history_edits(history, prepared, changes, error)) << error;
    EXPECT_EQ(changes.receipt->expired, (std::vector<ObjectHistoryReference>{{1, 1}}));
    EXPECT_EQ(changes.entries[0].operation, 1);
    EXPECT_EQ(changes.replacement, UINT32_MAX);
    EXPECT_TRUE(changes.receipt->changed);
    ASSERT_TRUE(publish(prepared));
    EXPECT_EQ(entry(1), nullptr);
    EXPECT_NE(entry(4), nullptr);
}

TEST_F(ObjectHistoryTest, PreparedDescriptionRejectsEmptyMovedConsumedAndStaleTokensWithoutChangingOutput)
{
    ObjectHistoryChanges output;
    output.world = 991;
    PreparedObjectHistory empty;
    EXPECT_FALSE(describe_object_history_edits(history, empty, output, error));
    EXPECT_EQ(output.world, 991u);
    EXPECT_EQ(output.effects, nullptr);
    PreparedObjectHistory prepared;
    ASSERT_TRUE(prepare(1, number(1), prepared)) << error;
    PreparedObjectHistory moved{std::move(prepared)};
    EXPECT_FALSE(describe_object_history_edits(history, prepared, output, error));
    EXPECT_EQ(output.world, 991u);
    ObjectHistory other;
    EXPECT_FALSE(describe_object_history_edits(other, moved, output, error));
    EXPECT_EQ(output.world, 991u);
    ObjectHistoryChanges valid;
    ASSERT_TRUE(describe_object_history_edits(history, moved, valid, error)) << error;
    ASSERT_TRUE(publish(moved));
    EXPECT_FALSE(describe_object_history_edits(history, moved, output, error));
    EXPECT_EQ(output.world, 991u);
    ASSERT_TRUE(prepare(2, number(2), prepared)) << error;
    const ObjectHistoryStreamRegistration extra{3, 0};
    ASSERT_TRUE(register_object_history_streams(history, {&extra, 1}, error)) << error;
    EXPECT_FALSE(describe_object_history_edits(history, prepared, output, error));
    EXPECT_EQ(output.world, 991u);
    EXPECT_EQ(output.effects, nullptr);
    EXPECT_EQ(output.receipt, nullptr);
}

TEST_F(ObjectHistoryTest, ConsecutiveCompensationsRebaseActiveGuardsWithoutRewritingHistoricalVersions)
{
    ASSERT_TRUE(edit(1, number(1))) << error;
    ASSERT_TRUE(edit(2, number(2))) << error;
    ASSERT_TRUE(undo(3, 2)) << error;
    EXPECT_EQ(value(), 1);
    ASSERT_NE(entry(1), nullptr);
    EXPECT_EQ(entry(1)->effects.propsets.fields[0].after_version, 2u);
    EXPECT_EQ(entry(1)->primitive_guards, (std::vector<uint64_t>{4}));
    EXPECT_EQ(entry(1)->transition, 1);
    ASSERT_TRUE(undo(4, 1)) << error;
    EXPECT_EQ(value(), 0);
    ASSERT_TRUE(redo(5, 1)) << error;
    EXPECT_EQ(value(), 1);
    EXPECT_EQ(entry(2)->primitive_guards, (std::vector<uint64_t>{6}));
    EXPECT_EQ(entry(2)->effects.propsets.fields[0].after_version, 4u);
    ASSERT_TRUE(redo(6, 2)) << error;
    EXPECT_EQ(value(), 2);
    EXPECT_EQ(entry(1)->transition, 5);
    EXPECT_EQ(entry(2)->transition, 6);
    const auto* current_stream = stream();
    ASSERT_NE(current_stream, nullptr);
    EXPECT_EQ(current_stream->accepted_sequence, 6);
    EXPECT_EQ(current_stream->entries.size(), 2u);
}

TEST_F(ObjectHistoryTest, TwoStreamsUndoDisjointPrimitiveAndLocalizedSlotsIndependently)
{
    const auto first = primitive();
    const auto second = primitive("second");
    const auto english = text();
    const auto french = text("inscription", LanguageID::french);
    auto a = capture({&first, 1}, {&english, 1});
    a.propsets.desired.integers[0] = 1;
    a.localized[0].desired_present = true;
    a.localized[0].desired = "One";
    auto b = capture({&second, 1}, {&french, 1});
    b.propsets.desired.integers[0] = 2;
    b.localized[0].desired_present = true;
    b.localized[0].desired = "Deux";
    ASSERT_TRUE(edit(1, a, 1)) << error;
    ASSERT_TRUE(edit(1, b, 2)) << error;
    ASSERT_TRUE(undo(2, 1, 1)) << error;
    EXPECT_EQ(value(), 0);
    EXPECT_EQ(value("second"), 2);
    const std::array selected{english, french};
    auto current = capture({}, selected);
    EXPECT_FALSE(current.localized[0].expected_present);
    EXPECT_EQ(current.localized[1].expected, "Deux");
    EXPECT_EQ(entry(1, 2)->localized_guards, (std::vector<uint64_t>{2}));
    ASSERT_TRUE(undo(2, 1, 2)) << error;
    current = capture({}, selected);
    EXPECT_FALSE(current.localized[1].expected_present);
    EXPECT_EQ(value("second"), 0);
}

TEST_F(ObjectHistoryTest, RemoteSameSlotAndChangeAwayAndBackKeepPersonalCompensationConflicting)
{
    ASSERT_TRUE(edit(1, number(1), 1)) << error;
    ASSERT_TRUE(edit(1, number(2), 2)) << error;
    reject([&] { return undo(2, 1, 1); });
    ASSERT_TRUE(edit(2, number(1), 2)) << error;
    EXPECT_EQ(value(), 1);
    reject([&] { return undo(2, 1, 1); });
    EXPECT_EQ(entry(1, 1)->primitive_guards, (std::vector<uint64_t>{2}));
}

TEST_F(ObjectHistoryTest, RemoteABABetweenPersonalEditsCannotRebaseAnOlderGuard)
{
    ASSERT_TRUE(edit(1, number(1), 1)) << error;
    ASSERT_TRUE(edit(1, number(7), 2)) << error;
    ASSERT_TRUE(edit(2, number(1), 2)) << error;
    ASSERT_TRUE(edit(2, number(2), 1)) << error;
    ASSERT_TRUE(undo(3, 2, 1)) << error;
    EXPECT_EQ(value(), 1);
    EXPECT_EQ(entry(1, 1)->primitive_guards, (std::vector<uint64_t>{2}));
    EXPECT_EQ(entry(2, 1)->effects.propsets.fields[0].after_version, 6u);
    reject([&] { return undo(4, 1, 1); });
}

TEST_F(ObjectHistoryTest, PartialOverlapRebasesOnlyMatchingSlotsAndPreservesOtherStreamChanges)
{
    const std::array selected{primitive(), primitive("second")};
    auto first = capture(selected);
    first.propsets.desired.integers = {1, 10};
    ASSERT_TRUE(edit(1, first)) << error;
    ASSERT_TRUE(edit(2, number(2))) << error;
    const auto enabled = primitive("enabled");
    auto remote = capture({&enabled, 1});
    remote.propsets.desired.booleans[0] = 1;
    ASSERT_TRUE(edit(1, remote, 2)) << error;
    ASSERT_TRUE(undo(3, 2)) << error;
    EXPECT_EQ(entry(1)->primitive_guards, (std::vector<uint64_t>{4, 2}));
    ASSERT_TRUE(undo(4, 1)) << error;
    EXPECT_EQ(value(), 0);
    EXPECT_EQ(value("second"), 0);
    EXPECT_EQ(capture({&enabled, 1}).propsets.expected.booleans, (std::vector<uint8_t>{1}));
    ASSERT_TRUE(redo(5, 1)) << error;
    ASSERT_TRUE(redo(6, 2)) << error;
    EXPECT_EQ(value(), 2);
    EXPECT_EQ(value("second"), 10);
}

TEST_F(ObjectHistoryTest, MixedPresenceUnsignedReferencesAndSignedZeroSurviveUndoAndRedo)
{
    const auto phase = primitive("phase");
    const std::array selected{text(), strref(), text("label")};
    auto batch = capture({&phase, 1}, selected);
    batch.propsets.desired.reals[0] = -0.0f;
    batch.localized[0].desired_present = true;
    batch.localized[0].desired = "";
    batch.localized[1].desired = "Changed";
    batch.strrefs[0].desired = 0xf0000001;
    ASSERT_TRUE(edit(1, batch)) << error;
    ASSERT_TRUE(undo(2, 1)) << error;
    auto current = capture({&phase, 1}, selected);
    EXPECT_EQ(std::bit_cast<uint32_t>(current.propsets.expected.reals[0]), std::bit_cast<uint32_t>(0.0f));
    EXPECT_FALSE(current.localized[0].expected_present);
    EXPECT_EQ(current.localized[1].expected, "Initial");
    EXPECT_EQ(current.strrefs[0].expected, UINT32_MAX);
    ASSERT_TRUE(redo(3, 1)) << error;
    current = capture({&phase, 1}, selected);
    EXPECT_EQ(std::bit_cast<uint32_t>(current.propsets.expected.reals[0]), std::bit_cast<uint32_t>(-0.0f));
    EXPECT_TRUE(current.localized[0].expected_present);
    EXPECT_TRUE(current.localized[0].expected.empty());
    EXPECT_EQ(current.localized[1].expected, "Changed");
    EXPECT_EQ(current.strrefs[0].expected, 0xf0000001u);
}

TEST_F(ObjectHistoryTest, UnsortedMixedRowsRebasePrimitiveLocalizedAndReferenceGuardsBySlot)
{
    const std::array selected{primitive("second"), primitive(), primitive("phase")};
    const std::array strings{text("inscription", LanguageID::french), text(), strref()};
    auto first = capture(selected, strings);
    first.propsets.desired.integers = {10, 1};
    first.propsets.desired.reals = {-0.0f};
    first.localized[0].desired_present = first.localized[1].desired_present = true;
    first.localized[0].desired = "Premier";
    first.localized[1].desired = "First";
    first.strrefs[0].desired = 7;
    ASSERT_TRUE(edit(1, first)) << error;
    const auto number_selection = primitive();
    const std::array next_strings{strref(), text()};
    auto next = capture({&number_selection, 1}, next_strings);
    next.propsets.desired.integers[0] = 2;
    next.localized[0].desired = "Second";
    next.strrefs[0].desired = 9;
    ASSERT_TRUE(edit(2, next)) << error;
    ASSERT_TRUE(undo(3, 2)) << error;
    EXPECT_EQ(entry(1)->primitive_guards, (std::vector<uint64_t>{2, 4, 2}));
    EXPECT_EQ(entry(1)->localized_guards, (std::vector<uint64_t>{2, 4}));
    EXPECT_EQ(entry(1)->strref_guards, (std::vector<uint64_t>{4}));
    ASSERT_TRUE(undo(4, 1)) << error;
    auto actual = capture(selected, strings);
    EXPECT_EQ(actual.propsets.expected.integers, (std::vector<int32_t>{0, 0}));
    EXPECT_FALSE(actual.localized[0].expected_present);
    EXPECT_FALSE(actual.localized[1].expected_present);
    EXPECT_EQ(actual.strrefs[0].expected, UINT32_MAX);
    ASSERT_TRUE(redo(5, 1)) << error;
    ASSERT_TRUE(redo(6, 2)) << error;
    actual = capture(selected, strings);
    EXPECT_EQ(actual.propsets.expected.integers, (std::vector<int32_t>{10, 2}));
    EXPECT_EQ(std::bit_cast<uint32_t>(actual.propsets.expected.reals[0]), std::bit_cast<uint32_t>(-0.0f));
    EXPECT_EQ(actual.localized[0].expected, "Premier");
    EXPECT_EQ(actual.localized[1].expected, "Second");
    EXPECT_EQ(actual.strrefs[0].expected, 9u);
}

TEST_F(ObjectHistoryTest, CurrentGrantsAndLateMixedConflictsRejectWithoutChangingHistoryOrNativeState)
{
    const auto selected = primitive();
    const auto localized = text();
    auto batch = capture({&selected, 1}, {&localized, 1});
    batch.propsets.desired.integers[0] = 1;
    batch.localized[0].desired_present = true;
    batch.localized[0].desired = "Owned";
    ASSERT_TRUE(edit(1, batch)) << error;
    const auto old_grants = primitive_grants;
    primitive_grants.clear();
    reject([&] { return undo(2, 1); });
    primitive_grants = old_grants;
    const auto old_text_grants = text_grants;
    text_grants.clear();
    reject([&] { return undo(2, 1); });
    text_grants = old_text_grants;
    auto remote = capture({}, {&localized, 1});
    remote.localized[0].desired = "Foreign";
    ASSERT_TRUE(edit(1, remote, 2)) << error;
    reject([&] { return undo(2, 1); });
    auto invalid = capture({&selected, 1}, {&localized, 1});
    invalid.propsets.desired.integers[0] = 8;
    invalid.localized[0].expected = "Wrong before";
    invalid.localized[0].desired = "Invalid";
    reject([&] { return edit(2, invalid); });
    EXPECT_EQ(value(), 1);
}

TEST_F(ObjectHistoryTest, NewEditsRetireOnlyExplicitUndoneReferencesAndIgnoreExpiredPastReferences)
{
    ASSERT_TRUE(edit(1, number(1))) << error;
    ASSERT_TRUE(edit(2, number(2, "second"))) << error;
    ASSERT_TRUE(undo(3, 1)) << error;
    const ObjectHistoryReference abandoned{1, 1};
    ASSERT_TRUE(edit(4, number(3), 1, {&abandoned, 1})) << error;
    EXPECT_EQ(entry(1), nullptr);
    ASSERT_NE(entry(2), nullptr);
    EXPECT_EQ(receipt.expired, (std::vector<ObjectHistoryReference>{{1, 1}}));
    ASSERT_TRUE(edit(5, number(5, "second"))) << error;
    ASSERT_TRUE(undo(6, 5)) << error;
    ASSERT_TRUE(edit(7, number(4))) << error;
    ASSERT_NE(entry(5), nullptr);
    EXPECT_EQ(entry(5)->phase, ObjectHistoryPhase::undone);
    ASSERT_TRUE(edit(8, number(6), 1, {&abandoned, 1})) << error;
    EXPECT_TRUE(receipt.expired.empty());
    ASSERT_NE(entry(5), nullptr);
}

TEST_F(ObjectHistoryTest, NoopsAdvanceOnlyWatermarkAndPreserveExplicitRedoBranch)
{
    ASSERT_TRUE(edit(1, number(1))) << error;
    ASSERT_TRUE(undo(2, 1)) << error;
    const auto bytes = history.bytes();
    const auto serial = history.mutation_serial();
    const ObjectHistoryReference branch{1, 1};
    ASSERT_TRUE(edit(3, number(0), 1, {&branch, 1})) << error;
    EXPECT_FALSE(receipt.changed);
    EXPECT_EQ(receipt.reference, ObjectHistoryReference{});
    EXPECT_EQ(receipt.transition, 3);
    EXPECT_TRUE(receipt.expired.empty());
    EXPECT_EQ(history.bytes(), bytes);
    EXPECT_GT(history.mutation_serial(), serial);
    EXPECT_EQ(stream()->accepted_sequence, 3);
    ASSERT_NE(entry(1), nullptr);
    EXPECT_EQ(entry(1)->phase, ObjectHistoryPhase::undone);
    ASSERT_TRUE(redo(4, 1)) << error;
    EXPECT_EQ(value(), 1);
}

TEST_F(ObjectHistoryTest, InvalidSequencesSelectionPhasesAndDiscardReferencesRejectAtomically)
{
    ASSERT_TRUE(edit(10, number(1))) << error;
    for (const auto sequence : {int64_t{0}, int64_t{-1}, int64_t{9}, int64_t{10}}) {
        reject([&] { return edit(sequence, number(2)); });
    }
    reject([&] { return edit(11, number(2), 3); });
    for (const auto selected : {ObjectHistorySelection{{1, 10}, 9, ObjectHistoryPhase::applied},
             ObjectHistorySelection{{1, 10}, 10, ObjectHistoryPhase::undone},
             ObjectHistorySelection{{1, 9}, 9, ObjectHistoryPhase::applied},
             ObjectHistorySelection{{2, 10}, 10, ObjectHistoryPhase::applied},
             ObjectHistorySelection{{1, 10}, 10, static_cast<ObjectHistoryPhase>(9)}}) {
        reject([&] { return compensate(11, selected); });
    }
    for (const auto reference : {ObjectHistoryReference{2, 1}, ObjectHistoryReference{1, 0},
             ObjectHistoryReference{1, 11}, ObjectHistoryReference{1, 10}}) {
        reject([&] { return edit(11, number(2), 1, {&reference, 1}); });
    }
    ASSERT_TRUE(undo(11, 10)) << error;
    const std::array repeated{ObjectHistoryReference{1, 10}, ObjectHistoryReference{1, 10}};
    reject([&] { return edit(12, number(2), 1, repeated); });
    const std::vector<ObjectHistoryReference> too_many(object_history_entries_limit + 1, {1, 1});
    reject([&] { return edit(12, number(2), 1, too_many); });
}

TEST_F(ObjectHistoryTest, StreamLifecycleRestoresTrustedFloorsAndPublishesBatchesAtomically)
{
    const std::array invalid{ObjectHistoryStreamRegistration{3, 100}, ObjectHistoryStreamRegistration{4, -1}};
    reject([&] { return register_object_history_streams(history, invalid, error); });
    EXPECT_EQ(stream(3), nullptr);
    const ObjectHistoryStreamRegistration registration{3, 100};
    ASSERT_TRUE(register_object_history_streams(history, {&registration, 1}, error)) << error;
    reject([&] { return register_object_history_streams(history, {&registration, 1}, error); });
    reject([&] { return edit(100, number(1), 3); });
    ASSERT_TRUE(edit(102, number(1), 3)) << error;
    const std::array<int64_t, 2> duplicate{3, 3};
    std::vector<ObjectHistoryReference> expired{{77, 88}};
    reject([&] { return retire_object_history_streams(history, duplicate, expired, error); });
    EXPECT_EQ(expired, (std::vector<ObjectHistoryReference>{{77, 88}}));
    const int64_t retired = 3;
    ASSERT_TRUE(retire_object_history_streams(history, {&retired, 1}, expired, error)) << error;
    EXPECT_EQ(expired, (std::vector<ObjectHistoryReference>{{3, 102}}));
    EXPECT_EQ(stream(3), nullptr);
    reject([&] { return edit(103, number(2), 3); });
    const ObjectHistoryStreamRegistration resumed{3, 102};
    ASSERT_TRUE(register_object_history_streams(history, {&resumed, 1}, error)) << error;
    reject([&] { return edit(102, number(2), 3); });
    ASSERT_TRUE(edit(103, number(2), 3)) << error;
    EXPECT_EQ(stream(3)->accepted_sequence, 103);
    EXPECT_EQ(entry(102, 3), nullptr);
}

TEST_F(ObjectHistoryTest, RegistrationCapacityAndSaturatedFloorsRemainExplicit)
{
    std::vector<ObjectHistoryStreamRegistration> registrations;
    for (int64_t id = 3; id <= int64_t(object_history_streams_limit); ++id) {
        registrations.push_back({id, id == 3 ? INT64_MAX : 0});
    }
    ASSERT_TRUE(register_object_history_streams(history, registrations, error)) << error;
    ASSERT_EQ(history.streams().size(), object_history_streams_limit);
    const ObjectHistoryStreamRegistration excessive{257, 0};
    reject([&] { return register_object_history_streams(history, {&excessive, 1}, error); });
    reject([&] { return edit(INT64_MAX, number(1), 3); });
    EXPECT_EQ(value(), 0);
    RecordProperty("history_stream_header_bytes", static_cast<int>(sizeof(ObjectHistoryStream)));
    RecordProperty("history_entry_header_bytes", static_cast<int>(sizeof(ObjectHistoryEntry)));
    RecordProperty("registered_streams_accounted_bytes", static_cast<int>(history.bytes()));
}

TEST_F(ObjectHistoryTest, OwnerExpiryUsesFullHandlesAndPreservesStreamWatermarks)
{
    const auto second = add_owner();
    grant_all();
    ASSERT_TRUE(edit(1, number(1))) << error;
    ASSERT_TRUE(edit(2, number(2, "first", second))) << error;
    std::vector<ObjectHistoryReference> expired{{77, 88}};
    const std::array invalid{owner, ObjectHandle{}};
    reject([&] { return expire_object_history_owners(history, invalid, expired, error); });
    EXPECT_EQ(expired, (std::vector<ObjectHistoryReference>{{77, 88}}));
    const auto old = owner;
    ASSERT_TRUE(expire_object_history_owners(history, {&old, 1}, expired, error)) << error;
    EXPECT_EQ(expired, (std::vector<ObjectHistoryReference>{{1, 1}}));
    EXPECT_EQ(entry(1), nullptr);
    ASSERT_NE(entry(2), nullptr);
    EXPECT_EQ(stream()->accepted_sequence, 2);
    kernel::objects().destroy(old);
    owner = add_owner();
    EXPECT_NE(owner, old);
    grant_all();
    ASSERT_TRUE(edit(3, number(3))) << error;
    ASSERT_TRUE(expire_object_history_owners(history, {&old, 1}, expired, error)) << error;
    EXPECT_TRUE(expired.empty());
    ASSERT_NE(entry(3), nullptr);
    EXPECT_EQ(entry(3)->owners, (std::vector<ObjectHandle>{owner}));
    EXPECT_EQ(stream()->accepted_sequence, 3);
    EXPECT_EQ(value(), 3);
}

TEST_F(ObjectHistoryTest, EpochReplacementExpiresEntriesAndFencesPreparedPublication)
{
    ASSERT_TRUE(edit(1, number(1))) << error;
    PreparedObjectHistory prepared;
    ASSERT_TRUE(prepare(2, number(2), prepared)) << error;
    std::vector<ObjectHistoryReference> expired{{77, 88}};
    reject([&] { return bind_object_history(primitives, texts, history, expired, error); });
    EXPECT_EQ(expired, (std::vector<ObjectHistoryReference>{{77, 88}}));
    configure(41, 6);
    ASSERT_TRUE(bind_object_history(primitives, texts, history, expired, error)) << error;
    EXPECT_EQ(expired, (std::vector<ObjectHistoryReference>{{1, 1}}));
    EXPECT_TRUE(history.streams().empty());
    const auto before = native();
    const auto prior_receipt = receipt;
    EXPECT_FALSE(publish(prepared));
    EXPECT_TRUE(prepared.ready());
    EXPECT_EQ(native(), before);
    EXPECT_EQ(receipt, prior_receipt);
    prepared = PreparedObjectHistory{};
    ASSERT_TRUE(bind_propset_versions(kernel::runtime(), primitives, {}, primitive_versions, error)) << error;
    ASSERT_TRUE(bind_object_field_versions(kernel::runtime(), texts, {}, text_versions, error)) << error;
    const ObjectHistoryStreamRegistration resumed{1, 1};
    ASSERT_TRUE(register_object_history_streams(history, {&resumed, 1}, error)) << error;
    ASSERT_TRUE(edit(2, number(2))) << error;
    EXPECT_EQ(value(), 2);
}

TEST_F(ObjectHistoryTest, CountRetentionEvictsOnlyTheOldestEntriesOfTheRequestingStream)
{
    ASSERT_TRUE(edit(1, number(1, "second"), 2)) << error;
    for (int64_t sequence = 1; sequence <= int64_t(object_history_entries_limit) + 2; ++sequence) {
        ASSERT_TRUE(edit(sequence, number(static_cast<int32_t>(sequence)))) << error;
        if (sequence <= int64_t(object_history_entries_limit)) {
            EXPECT_TRUE(receipt.expired.empty());
        } else {
            EXPECT_EQ(receipt.expired, (std::vector<ObjectHistoryReference>{{1, sequence - int64_t(object_history_entries_limit)}}));
        }
    }
    const auto* current_stream = stream();
    ASSERT_NE(current_stream, nullptr);
    ASSERT_EQ(current_stream->entries.size(), object_history_entries_limit);
    EXPECT_EQ(current_stream->entries.front().operation, 3);
    EXPECT_EQ(current_stream->accepted_sequence, 130);
    EXPECT_EQ(entry(1), nullptr);
    ASSERT_NE(entry(1, 2), nullptr);
    EXPECT_EQ(stream(2)->accepted_sequence, 1);
    reject([&] { return compensate(131, {{1, 1}, 1, ObjectHistoryPhase::applied}); });
}

TEST_F(ObjectHistoryTest, DirectTextByteRetentionEvictsWithinTheStreamBudgetWithoutCatalogueGrowth)
{
    while (owners.size() < propset_snapshot_objects_limit) {
        add_owner();
    }
    grant_all();
    std::vector<TextFieldSelection> selected;
    for (const auto object : owners) {
        selected.push_back(text("label", LanguageID::english, object));
        selected.push_back(text("label", LanguageID::french, object));
    }
    const auto references = kernel::strings().authoring_text_ref_count();
    const auto text_bytes = kernel::strings().authoring_text_bytes();
    bool evicted = false;
    size_t largest_entry = 0;
    for (int64_t sequence = 1; sequence <= 40; ++sequence) {
        auto batch = capture({}, selected);
        for (auto& row : batch.localized) {
            row.desired_present = true;
            row.desired.assign(object_locstring_text_limit, static_cast<char>('a' + sequence % 26));
        }
        ASSERT_TRUE(edit(sequence, batch)) << error;
        evicted = evicted || !receipt.expired.empty();
        const auto* accepted = entry(sequence);
        ASSERT_NE(accepted, nullptr);
        largest_entry = std::max(largest_entry, accepted->bytes);
        const auto* current_stream = stream();
        ASSERT_NE(current_stream, nullptr);
        EXPECT_LE(current_stream->bytes, object_history_stream_bytes_limit);
        EXPECT_LE(history.bytes(), object_history_bytes_limit);
    }
    EXPECT_TRUE(evicted);
    const auto* current_stream = stream();
    ASSERT_NE(current_stream, nullptr);
    ASSERT_FALSE(current_stream->entries.empty());
    EXPECT_LT(current_stream->entries.size(), object_history_entries_limit);
    EXPECT_GT(current_stream->entries.front().operation, 1);
    ASSERT_TRUE(undo(41, 40)) << error;
    ASSERT_NE(entry(40), nullptr);
    EXPECT_EQ(entry(40)->phase, ObjectHistoryPhase::undone);
    EXPECT_EQ(kernel::strings().authoring_text_ref_count(), references);
    EXPECT_EQ(kernel::strings().authoring_text_bytes(), text_bytes);
    size_t payload = 0;
    for (const auto& row : current_stream->entries) {
        payload += row.bytes;
    }
    EXPECT_EQ(current_stream->bytes, payload + current_stream->entries.capacity() * sizeof(ObjectHistoryEntry));
    RecordProperty("largest_text_history_entry_bytes", static_cast<int>(largest_entry));
    RecordProperty("retained_text_history_entries", static_cast<int>(current_stream->entries.size()));
    RecordProperty("retained_text_history_bytes", static_cast<int>(current_stream->bytes));
}

TEST_F(ObjectHistoryTest, MaximumPrimitiveHistoryAndSparseCompensationPreserveForeignGapEdits)
{
    while (owners.size() < propset_snapshot_objects_limit) {
        add_owner();
    }
    grant_all();
    const auto grid = kernel::runtime().type_id(grid_name, false);
    std::vector<PropsetRequestedField> selected;
    for (const auto object : owners) {
        ASSERT_EQ(kernel::runtime().get_or_create_propset_ref(grid, object).storage, ValueStorage::propset);
        for (uint32_t first = 0; first < 1024; first += propset_snapshot_page_limit) {
            selected.push_back(primitive("cells", first, propset_snapshot_page_limit, object));
        }
    }
    auto batch = capture(selected);
    ASSERT_EQ(batch.propsets.desired.integers.size(), propset_assignment_elements_limit);
    std::ranges::fill(batch.propsets.desired.integers, 1);
    ASSERT_TRUE(edit(1, batch)) << error;
    ASSERT_EQ(entry(1)->effects.propsets.fields.size(), propset_assignment_elements_limit);
    ASSERT_TRUE(undo(2, 1)) << error;
    EXPECT_EQ(capture(selected).propsets.expected.integers, (std::vector<int32_t>(propset_assignment_elements_limit, 0)));
    ASSERT_TRUE(redo(3, 1)) << error;
    batch = capture(selected);
    for (size_t i = 0; i < batch.propsets.desired.integers.size(); i += 2) {
        batch.propsets.desired.integers[i] = 2;
    }
    ASSERT_TRUE(edit(4, batch)) << error;
    ASSERT_EQ(entry(4)->effects.propsets.fields.size(), propset_assignment_elements_limit / 2);
    auto remote = capture(selected);
    for (size_t i = 1; i < remote.propsets.desired.integers.size(); i += 2) {
        remote.propsets.desired.integers[i] = 7;
    }
    ASSERT_TRUE(edit(1, remote, 2)) << error;
    ASSERT_TRUE(undo(5, 4)) << error;
    const auto actual = capture(selected);
    for (size_t i = 0; i < actual.propsets.expected.integers.size(); ++i) {
        EXPECT_EQ(actual.propsets.expected.integers[i], i % 2 ? 7 : 1);
    }
    RecordProperty("max_history_primitive_slots", static_cast<int>(entry(1)->primitive_guards.size()));
    RecordProperty("max_history_primitive_entry_bytes", static_cast<int>(entry(1)->bytes));
    RecordProperty("sparse_compensation_runs", static_cast<int>(entry(4)->primitive_guards.size()));
}

TEST_F(ObjectHistoryTest, PreparedMovesDiscardWrongReceiversAndFailedReplacementPreserveAtomicReadiness)
{
    static_assert(!std::is_copy_constructible_v<PreparedObjectHistory>);
    static_assert(std::is_nothrow_move_constructible_v<PreparedObjectHistory>);
    static_assert(std::is_nothrow_move_assignable_v<PreparedObjectHistory>);
    RecordProperty("prepared_history_bytes", static_cast<int>(sizeof(PreparedObjectHistory)));
    PreparedObjectHistory empty;
    const auto before_receipt = receipt;
    EXPECT_FALSE(publish(empty));
    EXPECT_EQ(receipt, before_receipt);
    {
        PreparedObjectHistory discarded;
        ASSERT_TRUE(prepare(1, number(1), discarded)) << error;
        EXPECT_EQ(value(), 0);
        const auto* current_stream = stream();
        ASSERT_NE(current_stream, nullptr);
        EXPECT_TRUE(current_stream->entries.empty());
    }
    PreparedObjectHistory prepared;
    auto batch = number(9);
    ASSERT_TRUE(prepare(1, batch, prepared)) << error;
    const auto prepared_effects = prepared.effects();
    batch.propsets.expected.integers[0] = 7;
    reject([&] { return prepare(1, batch, prepared); });
    EXPECT_TRUE(prepared.ready());
    EXPECT_EQ(prepared.effects(), prepared_effects);
    ObjectHistory other;
    std::vector<ObjectHistoryReference> expired;
    ASSERT_TRUE(bind_object_history(primitives, texts, other, expired, error)) << error;
    const ObjectHistoryStreamRegistration registration{1, 0};
    ASSERT_TRUE(register_object_history_streams(other, {&registration, 1}, error)) << error;
    EXPECT_FALSE(publish_object_history_edits(kernel::runtime(), kernel::strings(), primitive_versions, text_versions,
        other, std::move(prepared), receipt));
    EXPECT_TRUE(prepared.ready());
    EXPECT_TRUE(other.streams()[0].entries.empty());
    EXPECT_EQ(value(), 0);
    PreparedObjectHistory moved{std::move(prepared)};
    EXPECT_FALSE(prepared.ready());
    auto& same = moved;
    moved = std::move(same);
    ASSERT_TRUE(publish(moved));
    EXPECT_FALSE(moved.ready());
    EXPECT_EQ(value(), 9);
    EXPECT_EQ(receipt.reference, (ObjectHistoryReference{1, 1}));
    EXPECT_FALSE(publish(moved));
    const auto* current_stream = stream();
    ASSERT_NE(current_stream, nullptr);
    EXPECT_EQ(current_stream->entries.size(), 1u);
}

TEST_F(ObjectHistoryTest, HistoryMovesResetSourceAndFencePreparationsBoundToTheOldReceiver)
{
    ASSERT_TRUE(edit(1, number(1))) << error;
    PreparedObjectHistory prepared;
    ASSERT_TRUE(prepare(2, number(2), prepared)) << error;
    const auto native_before = native();
    const auto old_bytes = history.bytes();
    ObjectHistory moved{std::move(history)};
    EXPECT_EQ(history.world(), 0u);
    EXPECT_EQ(history.generation(), 0u);
    EXPECT_EQ(history.runtime_generation(), 0u);
    EXPECT_EQ(history.mutation_serial(), 0u);
    EXPECT_EQ(history.bytes(), 0u);
    EXPECT_TRUE(history.streams().empty());
    const ObjectHistoryStreamRegistration registration{3, 0};
    EXPECT_FALSE(register_object_history_streams(history, {&registration, 1}, error));
    EXPECT_FALSE(error.empty());
    EXPECT_FALSE(publish_object_history_edits(kernel::runtime(), kernel::strings(), primitive_versions, text_versions,
        moved, std::move(prepared), receipt));
    EXPECT_FALSE(publish(prepared));
    EXPECT_TRUE(prepared.ready());
    EXPECT_EQ(native(), native_before);
    EXPECT_EQ(moved.bytes(), old_bytes);
    ASSERT_NE(moved.find({1, 1}), nullptr);
    prepared = PreparedObjectHistory{};
    auto& same = moved;
    moved = std::move(same);
    ASSERT_NE(moved.find({1, 1}), nullptr);
    EXPECT_EQ(moved.bytes(), old_bytes);
    history = std::move(moved);
    EXPECT_EQ(moved.world(), 0u);
    EXPECT_EQ(moved.bytes(), 0u);
    EXPECT_TRUE(moved.streams().empty());
    ASSERT_TRUE(edit(2, number(2))) << error;
    std::vector<ObjectHistoryReference> expired;
    ASSERT_TRUE(bind_object_history(primitives, texts, moved, expired, error)) << error;
    EXPECT_TRUE(expired.empty());
    const ObjectHistoryStreamRegistration resumed{1, 2};
    ASSERT_TRUE(register_object_history_streams(moved, {&resumed, 1}, error)) << error;
    EXPECT_EQ(moved.streams()[0].accepted_sequence, 2);
}

TEST(ObjectHistoryRetention, FixedGlobalBoundRejectsWithoutAllocatingItsAccountedCapacity)
{
    nw::server::detail::ObjectHistoryRetention result;
    std::string error;
    constexpr size_t headers = 128, candidate = 64;
    const size_t other = object_history_bytes_limit - headers - candidate;
    ASSERT_TRUE(nw::server::detail::plan_object_history_retention({}, {}, UINT32_MAX, candidate, headers, other, result, error)) << error;
    EXPECT_EQ(result.total_bytes, object_history_bytes_limit);
    EXPECT_EQ(result.stream_bytes, headers + candidate);
    EXPECT_EQ(result.entry_count, 1u);
    const auto prior = result;
    for (const auto excess : {size_t{1}, std::numeric_limits<size_t>::max() - candidate}) {
        EXPECT_FALSE(nw::server::detail::plan_object_history_retention({}, {}, UINT32_MAX, candidate + excess, headers, other, result, error));
        EXPECT_FALSE(error.empty());
        EXPECT_EQ(result.expired, prior.expired);
        EXPECT_EQ(result.entry_count, prior.entry_count);
        EXPECT_EQ(result.payload_bytes, prior.payload_bytes);
        EXPECT_EQ(result.stream_bytes, prior.stream_bytes);
        EXPECT_EQ(result.total_bytes, prior.total_bytes);
    }
    EXPECT_FALSE(nw::server::detail::plan_object_history_retention({}, {}, UINT32_MAX, candidate, headers,
        std::numeric_limits<size_t>::max(), result, error));
}

TEST(ObjectHistoryRetention, ExplicitRetirementAndProtectedReplacementUseTheSameFixedPolicy)
{
    nw::server::detail::ObjectHistoryRetention result;
    std::string error;
    const size_t header = 128 * sizeof(ObjectHistoryEntry);
    const size_t capacity = object_history_stream_bytes_limit - header;
    const std::array<size_t, 3> entries{capacity / 3, capacity / 3, capacity / 3};
    ASSERT_TRUE(nw::server::detail::plan_object_history_retention(entries, {}, 0, capacity / 2, header, 0, result, error)) << error;
    EXPECT_EQ(result.expired, (std::vector<uint32_t>{1}));
    EXPECT_EQ(result.entry_count, 2u);
    EXPECT_EQ(result.payload_bytes, capacity / 2 + entries[2]);
    const auto prior = result;
    const std::array<uint32_t, 1> protected_index{0};
    EXPECT_FALSE(nw::server::detail::plan_object_history_retention(entries, protected_index, 0, 64, header, 0, result, error));
    EXPECT_EQ(result.expired, prior.expired);
    EXPECT_EQ(result.total_bytes, prior.total_bytes);
    const std::array<uint32_t, 2> explicit_discards{0, 2};
    ASSERT_TRUE(nw::server::detail::plan_object_history_retention(entries, explicit_discards, UINT32_MAX, 64, header, 0, result, error)) << error;
    EXPECT_EQ(result.expired, (std::vector<uint32_t>{0, 2}));
    EXPECT_EQ(result.entry_count, 2u);
    const std::vector<size_t> count_limit(object_history_entries_limit, 1);
    ASSERT_TRUE(nw::server::detail::plan_object_history_retention(count_limit, {}, UINT32_MAX, 1, header, 0, result, error)) << error;
    EXPECT_EQ(result.expired, (std::vector<uint32_t>{0}));
    EXPECT_EQ(result.entry_count, object_history_entries_limit);
}

} // namespace

TEST_F(ObjectHistoryTest, PlainStringsUndoDisjointFieldsAcrossStreams)
{
    ASSERT_TRUE(edit(1, string_edit("tag", "history_tag"), 1)) << error;
    ASSERT_TRUE(edit(1, string_edit("comment", "Another editor"), 2)) << error;
    ASSERT_TRUE(undo(2, 1, 1)) << error;
    EXPECT_EQ(string_value("tag"), "");
    EXPECT_EQ(string_value("comment"), "Another editor");
    ASSERT_TRUE(redo(3, 1, 1)) << error;
    EXPECT_EQ(string_value("tag"), "history_tag");
    ASSERT_TRUE(undo(2, 1, 2)) << error;
    EXPECT_EQ(string_value("comment"), "");
    EXPECT_EQ(string_value("tag"), "history_tag");
}

TEST_F(ObjectHistoryTest, PlainStringForeignChangesConflictEvenAfterRestoringBytes)
{
    ASSERT_TRUE(edit(1, string_edit("tag", "One"), 1)) << error;
    ASSERT_TRUE(edit(1, string_edit("tag", "Two"), 2)) << error;
    reject([&] { return undo(2, 1, 1); });
    EXPECT_EQ(string_value("tag"), "Two");
    ASSERT_TRUE(edit(2, string_edit("tag", "One"), 2)) << error;
    reject([&] { return undo(2, 1, 1); });
    EXPECT_EQ(string_value("tag"), "One");
}

TEST_F(ObjectHistoryTest, PlainStringChainedCompensationsExposeAndRebaseGuards)
{
    ASSERT_TRUE(edit(1, string_edit("tag", "One"))) << error;
    ASSERT_TRUE(edit(2, string_edit("tag", "Two"))) << error;
    PreparedObjectHistory prepared;
    ASSERT_TRUE(prepare_object_history_compensations(kernel::runtime(), kernel::strings(), primitives, texts,
        primitive_grants, text_grants, primitive_versions, text_versions, history, {1, 3},
        {{1, 2}, 2, ObjectHistoryPhase::applied}, prepared, error))
        << error;
    ObjectHistoryChanges changes;
    ASSERT_TRUE(describe_object_history_edits(history, prepared, changes, error)) << error;
    ASSERT_EQ(changes.string_guards.size(), 1u);
    ASSERT_EQ(changes.rebases.size(), 1u);
    EXPECT_EQ(changes.rebases[0].partition, ObjectHistoryPartition::string);
    EXPECT_EQ(changes.rebases[0].version, 4u);
    EXPECT_EQ(string_value("tag"), "Two");
    ASSERT_TRUE(publish(prepared));
    EXPECT_EQ(entry(1)->string_guards, (std::vector<uint64_t>{4}));
    ASSERT_TRUE(undo(4, 1)) << error;
    EXPECT_EQ(string_value("tag"), "");
    ASSERT_TRUE(redo(5, 1)) << error;
    EXPECT_EQ(string_value("tag"), "One");
    ASSERT_TRUE(redo(6, 2)) << error;
    EXPECT_EQ(string_value("tag"), "Two");
}

TEST_F(ObjectHistoryTest, SpatialHistoryRebasesOwnChainsAndPreservesFloatBits)
{
    ASSERT_TRUE(kernel::objects().components().set_position(owner, glm::vec3{0.0f}));
    spatial_grants = {{owner, ObjectSpatialField::position}};
    const auto initial_bytes = history.bytes();
    ASSERT_TRUE(edit(1, move(ObjectSpatialField::position, {-0.0f, 0.0f, 0.0f}))) << error;
    ASSERT_TRUE(edit(2, move(ObjectSpatialField::position, glm::vec3{2.0f}))) << error;
    EXPECT_GT(history.bytes(), initial_bytes);
    ASSERT_EQ(entry(1)->spatial_guards.size(), 1u);
    ASSERT_EQ(entry(1)->owners.size(), 1u);
    EXPECT_EQ(entry(1)->owners[0], owner);
    ASSERT_TRUE(undo(3, 2)) << error;
    EXPECT_EQ(std::bit_cast<uint32_t>(kernel::objects().components().find_spatial(owner)->position.x), 0x80000000u);
    EXPECT_EQ(entry(1)->spatial_guards[0], 4u);
    ASSERT_TRUE(undo(4, 1)) << error;
    EXPECT_EQ(std::bit_cast<uint32_t>(kernel::objects().components().find_spatial(owner)->position.x), 0u);
    ASSERT_TRUE(redo(5, 1)) << error;
    ASSERT_TRUE(redo(6, 2)) << error;
    EXPECT_EQ(kernel::objects().components().find_spatial(owner)->position, glm::vec3{2.0f});
    std::vector<ObjectHistoryReference> expired;
    ASSERT_TRUE(expire_object_history_owners(history, {&owner, 1}, expired, error)) << error;
    EXPECT_EQ(expired.size(), 2u);
    EXPECT_EQ(entry(1), nullptr);
    EXPECT_EQ(entry(2), nullptr);
}

TEST_F(ObjectHistoryTest, SpatialHistoryKeepsPeerSlotsIndependentAndRejectsForeignOverwrite)
{
    ASSERT_TRUE(kernel::objects().components().set_position(owner, glm::vec3{0.0f}));
    ASSERT_TRUE(kernel::objects().components().set_orientation(owner, glm::vec3{0.0f}));
    spatial_grants = {{owner, ObjectSpatialField::position}, {owner, ObjectSpatialField::orientation}};
    ASSERT_TRUE(edit(1, move(ObjectSpatialField::position, glm::vec3{1.0f}), 1)) << error;
    ASSERT_TRUE(edit(1, move(ObjectSpatialField::orientation, glm::vec3{2.0f}), 2)) << error;
    ASSERT_TRUE(undo(2, 1, 1)) << error;
    EXPECT_EQ(kernel::objects().components().find_spatial(owner)->orientation, glm::vec3{2.0f});
    ASSERT_TRUE(redo(3, 1, 1)) << error;
    ASSERT_TRUE(edit(2, move(ObjectSpatialField::position, glm::vec3{4.0f}), 2)) << error;
    const auto serial = history.mutation_serial();
    EXPECT_FALSE(undo(4, 1, 1));
    EXPECT_EQ(history.mutation_serial(), serial);
    EXPECT_EQ(kernel::objects().components().find_spatial(owner)->position, glm::vec3{4.0f});
    EXPECT_EQ(entry(1, 1)->spatial_guards[0], 4u);
    ASSERT_TRUE(edit(3, move(ObjectSpatialField::position, glm::vec3{1.0f}), 2)) << error;
    const auto restored_serial = history.mutation_serial();
    EXPECT_FALSE(undo(4, 1, 1));
    EXPECT_EQ(history.mutation_serial(), restored_serial);
    EXPECT_EQ(kernel::objects().components().find_spatial(owner)->position, glm::vec3{1.0f});
    EXPECT_EQ(entry(1, 1)->spatial_guards[0], 4u);
}

TEST_F(ObjectHistoryTest, SpatialHistoryHonorsRevocationAndDescribesGuards)
{
    ASSERT_TRUE(kernel::objects().components().set_position(owner, glm::vec3{0.0f}));
    spatial_grants = {{owner, ObjectSpatialField::position}};
    PreparedObjectHistory prepared;
    ASSERT_TRUE(prepare(1, move(ObjectSpatialField::position, glm::vec3{1.0f}), prepared)) << error;
    ObjectHistoryChanges changes;
    ASSERT_TRUE(describe_object_history_edits(history, prepared, changes, error)) << error;
    ASSERT_EQ(changes.spatial_guards.size(), 1u);
    EXPECT_EQ(changes.spatial_guards[0], 2u);
    ASSERT_EQ(changes.effects->spatial.size(), 1u);
    WorkspaceHistoryChanges durable;
    durable.encoded_operations = "preserved";
    EXPECT_FALSE(prepare_workspace_history(kernel::runtime(), primitives, texts, {}, history, prepared, durable, error));
    EXPECT_EQ(durable.encoded_operations, "preserved");
    EXPECT_TRUE(durable.history.empty());
    EXPECT_FALSE(error.empty()); // Missing durable identity bindings.
    ASSERT_TRUE(publish(prepared));
    const ObjectHistoryReference selected{1, 1};
    std::vector<WorkspaceHistoryRetirement> retired(1);
    EXPECT_TRUE(prepare_workspace_history_retirements(history, {&selected, 1}, retired, error)) << error;
    EXPECT_EQ(retired.size(), 1u);
    EXPECT_FALSE(retired[0].expected_events.empty());
    spatial_grants.clear();
    const auto serial = history.mutation_serial();
    EXPECT_FALSE(undo(2, 1));
    EXPECT_EQ(history.mutation_serial(), serial);
    EXPECT_EQ(kernel::objects().components().find_spatial(owner)->position, glm::vec3{1.0f});
    spatial_grants = {{owner, ObjectSpatialField::position}};
    ASSERT_TRUE(undo(2, 1)) << error;
}

TEST_F(ObjectHistoryTest, SpawnHistoryRebasesOwnChainsAndChecksRevokedGrants)
{
    auto& components = kernel::objects().components();
    ASSERT_TRUE(components.set_position(owner, glm::vec3{0}));
    const std::array points{ObjectSpawnPoint{{0, 2, 3}, 0.5f}};
    ASSERT_TRUE(components.set_spawn_points(owner, points));
    spawn_grants = {owner};
    const auto capture_spawn = [&](float x) {
        ObjectAssignmentBatch batch;
        EXPECT_TRUE(capture_object_assignments(kernel::runtime(), kernel::strings(), primitives, texts, {}, {},
            primitive_versions, text_versions, {}, {}, batch, error, {}, {}, spawn_grants, spawn_grants))
            << error;
        if (!batch.spawns.empty()) { batch.spawns[0].desired[0].position.x = x; }
        return batch;
    };
    const auto initial_bytes = history.bytes();
    ASSERT_TRUE(edit(1, capture_spawn(-0.0f))) << error;
    ASSERT_TRUE(edit(2, capture_spawn(2.0f))) << error;
    EXPECT_GT(history.bytes(), initial_bytes);
    ASSERT_EQ(entry(1)->spawn_guards.size(), 1u);
    ASSERT_EQ(entry(1)->owners.size(), 1u);
    EXPECT_EQ(entry(1)->owners[0], owner);
    ASSERT_TRUE(undo(3, 2)) << error;
    EXPECT_EQ(std::bit_cast<uint32_t>(components.find_geometry(owner)->spawn_points[0].position.x), 0x80000000u);
    EXPECT_EQ(entry(1)->spawn_guards[0], 4u);
    spawn_grants.clear();
    EXPECT_FALSE(undo(4, 1));
    EXPECT_EQ(entry(1)->spawn_guards[0], 4u);
    spawn_grants = {owner};
    ASSERT_TRUE(undo(4, 1)) << error;
    EXPECT_EQ(std::bit_cast<uint32_t>(components.find_geometry(owner)->spawn_points[0].position.x), 0u);
    ASSERT_TRUE(redo(5, 1)) << error;
    ASSERT_TRUE(redo(6, 2)) << error;
    EXPECT_EQ(components.find_geometry(owner)->spawn_points[0].position.x, 2.0f);
    ASSERT_TRUE(edit(1, capture_spawn(3.0f), 2)) << error;
    EXPECT_FALSE(undo(7, 2));
    EXPECT_EQ(components.find_geometry(owner)->spawn_points[0].position.x, 3.0f);
    std::vector<ObjectHistoryReference> expired;
    ASSERT_TRUE(expire_object_history_owners(history, {&owner, 1}, expired, error)) << error;
    EXPECT_EQ(expired.size(), 3u);
}

TEST_F(ObjectHistoryTest, PlacementUndoPreservesOtherStreamAndRejectsOccupiedInverse)
{
    const auto first = add_inventory_item();
    const auto second = add_inventory_item();
    ASSERT_EQ(placement_x(first), 0u);
    ASSERT_EQ(placement_x(second), 1u);
    ASSERT_TRUE(edit(1, placement(first, 2), 1)) << error;
    ASSERT_TRUE(edit(1, placement(second, 3), 2)) << error;
    ASSERT_TRUE(undo(2, 1, 1)) << error;
    EXPECT_EQ(placement_x(first), 0u);
    EXPECT_EQ(placement_x(second), 3u);
    ASSERT_TRUE(redo(3, 1, 1)) << error;
    ASSERT_TRUE(edit(2, placement(second, 0), 2)) << error;
    EXPECT_FALSE(undo(4, 1, 1));
    EXPECT_EQ(stream(1)->accepted_sequence, 3);
    EXPECT_EQ(entry(1, 1)->phase, ObjectHistoryPhase::applied);
    EXPECT_EQ(placement_x(first), 2u);
    EXPECT_EQ(placement_x(second), 0u);
    ASSERT_TRUE(undo(3, 2, 2)) << error;
    ASSERT_TRUE(undo(4, 1, 1)) << error;
    EXPECT_EQ(placement_x(first), 0u);
    EXPECT_EQ(placement_x(second), 3u);
}

TEST_F(ObjectHistoryTest, PlacementHistoryRebasesOwnChainAndRechecksGrants)
{
    const auto item = add_inventory_item();
    ASSERT_TRUE(edit(1, placement(item, 1))) << error;
    ASSERT_TRUE(edit(2, placement(item, 2))) << error;
    ASSERT_TRUE(undo(3, 2)) << error;
    ASSERT_TRUE(undo(4, 1)) << error;
    EXPECT_EQ(placement_x(item), 0u);
    ASSERT_TRUE(redo(5, 1)) << error;
    ASSERT_TRUE(redo(6, 2)) << error;
    EXPECT_EQ(placement_x(item), 2u);
    placement_grants.clear();
    EXPECT_FALSE(undo(7, 2));
    EXPECT_EQ(stream()->accepted_sequence, 6);
    placement_grants.push_back(item);
    ASSERT_TRUE(undo(7, 2)) << error;
    EXPECT_EQ(placement_x(item), 1u);
}

TEST_F(ObjectHistoryTest, PlacementHistoryTracksItemExpiryAndRejectsMissingDurableIdentities)
{
    const auto item = add_inventory_item();
    PreparedObjectHistory prepared;
    ASSERT_TRUE(prepare(1, placement(item, 2), prepared)) << error;
    ObjectHistoryChanges changes;
    ASSERT_TRUE(describe_object_history_edits(history, prepared, changes, error)) << error;
    ASSERT_EQ(changes.placement_guards.size(), 1u);
    EXPECT_EQ(changes.placement_guards[0], 2u);
    WorkspaceHistoryChanges durable;
    durable.encoded_operations = "retained";
    EXPECT_FALSE(prepare_workspace_history(kernel::runtime(), primitives, texts, {}, history, prepared, durable, error));
    EXPECT_EQ(durable.encoded_operations, "retained");
    ASSERT_TRUE(publish(prepared));
    ASSERT_NE(entry(1), nullptr);
    EXPECT_TRUE(std::ranges::binary_search(entry(1)->owners, item.item));
    std::vector<ObjectHistoryReference> expired;
    ASSERT_TRUE(expire_object_history_owners(history, {&item.item, 1}, expired, error)) << error;
    ASSERT_EQ(expired.size(), 1u);
    EXPECT_EQ(expired[0], (ObjectHistoryReference{1, 1}));
    EXPECT_EQ(entry(1), nullptr);
}

TEST_F(ObjectHistoryTest, PlacementForeignCompensationDoesNotRebasePersonalGuards)
{
    const auto item = add_inventory_item();
    ASSERT_TRUE(edit(1, placement(item, 1), 1)) << error;
    ASSERT_TRUE(edit(1, placement(item, 2), 2)) << error;
    EXPECT_FALSE(undo(2, 1, 1));
    ASSERT_TRUE(undo(2, 1, 2)) << error;
    EXPECT_EQ(placement_x(item), 1u);
    // Restoring the same coordinates in a different stream does not authorize
    // this stream to reuse an older field version.
    EXPECT_FALSE(undo(2, 1, 1));
    EXPECT_EQ(stream(1)->accepted_sequence, 1);
    EXPECT_EQ(placement_x(item), 1u);
}

TEST_F(ObjectHistoryTest, PlacementBatchHistoryRetainsMoreThanSixteenItemDependencies)
{
    auto* container = kernel::objects().get<Item>(owner);
    auto* grid = kernel::objects().components().get_or_create_inventory(*container, 2, 4, 4);
    ASSERT_EQ(grid->pages(), 2);
    for (size_t i = 0; i < 18; ++i) {
        add_inventory_item();
    }
    ASSERT_EQ(placement_grants.size(), 18u);
    auto batch = capture({});
    batch.placements.resize(placement_grants.size());
    ASSERT_TRUE(capture_inventory_assignment_rows(kernel::runtime(), texts, text_versions, placement_grants,
        placement_grants, batch.placements, error))
        << error;
    for (size_t i = 0; i < batch.placements.size(); i += 2) {
        std::swap(batch.placements[i].desired, batch.placements[i + 1].desired);
    }
    const auto original = grid->items;
    ASSERT_TRUE(edit(1, batch)) << error;
    ASSERT_NE(entry(1), nullptr);
    EXPECT_EQ(entry(1)->owners.size(), 19u);
    EXPECT_EQ(entry(1)->placement_guards.size(), 18u);
    ASSERT_TRUE(undo(2, 1)) << error;
    EXPECT_TRUE(std::ranges::equal(grid->items, original));
}

TEST_F(ObjectHistoryTest, WholeArraysUndoRedoAndRebaseSameStreamWithDisjointForeignEdits)
{
    const auto initial_bytes = history.bytes();
    ASSERT_TRUE(edit(1, arrays({3, 1, 3}))) << error;
    ASSERT_NE(entry(1), nullptr);
    EXPECT_GT(history.bytes(), initial_bytes);
    EXPECT_EQ(entry(1)->owners, std::vector<ObjectHandle>{owner});
    EXPECT_EQ(entry(1)->array_guards, std::vector<uint64_t>{2});
    ASSERT_TRUE(edit(2, arrays({9}))) << error;
    ASSERT_TRUE(edit(1, number(37), 2)) << error;
    ASSERT_TRUE(undo(3, 2)) << error;
    EXPECT_EQ(array_values(), (std::vector<int32_t>{3, 1, 3}));
    EXPECT_EQ(entry(1)->array_guards[0], 4u);
    ASSERT_TRUE(undo(4, 1)) << error;
    EXPECT_TRUE(array_values().empty());
    EXPECT_EQ(value(), 37);
    ASSERT_TRUE(redo(5, 1)) << error;
    ASSERT_TRUE(redo(6, 2)) << error;
    EXPECT_EQ(array_values(), std::vector<int32_t>{9});
    ASSERT_TRUE(edit(7, arrays({}))) << error;
    ASSERT_TRUE(undo(8, 7)) << error;
    EXPECT_EQ(array_values(), std::vector<int32_t>{9});
    ASSERT_TRUE(redo(9, 7)) << error;
    EXPECT_TRUE(array_values().empty());
}

TEST_F(ObjectHistoryTest, ResourceArraysRetainOwnedBytesAndRestorePersonalGuards)
{
    const auto resources = [&](std::vector<std::string> desired) {
        auto batch = capture({});
        const auto target = primitive("resources").target;
        EXPECT_TRUE(capture_propset_array_assignments(kernel::runtime(), primitives, array_grants,
            primitive_versions, {&target, 1}, batch.arrays, error))
            << error;
        if (!batch.arrays.fields.empty()) {
            batch.arrays.fields[0].after_count = static_cast<uint32_t>(desired.size());
            batch.arrays.desired.resources = std::move(desired);
        }
        return batch;
    };
    const std::vector<std::string> first_values{std::string(1024, 'w'), "bell", "wind"};
    const auto initial_bytes = history.bytes();
    ASSERT_TRUE(edit(1, resources(first_values))) << error;
    ASSERT_NE(entry(1), nullptr);
    EXPECT_GE(entry(1)->bytes, first_values[0].size() + 1 + first_values.size() * sizeof(std::string));
    ASSERT_TRUE(edit(2, resources({"wind", "bell"}))) << error;
    ASSERT_TRUE(edit(1, number(37), 2)) << error;
    ASSERT_TRUE(undo(3, 2)) << error;
    EXPECT_EQ(resources({}).arrays.expected.resources, first_values);
    EXPECT_EQ(entry(1)->array_guards[0], 4u);
    ASSERT_TRUE(undo(4, 1)) << error;
    EXPECT_TRUE(resources({}).arrays.expected.resources.empty());
    EXPECT_EQ(value(), 37);
    ASSERT_TRUE(redo(5, 1)) << error;
    ASSERT_TRUE(redo(6, 2)) << error;
    EXPECT_EQ(resources({}).arrays.expected.resources, (std::vector<std::string>{"wind", "bell"}));
    ASSERT_TRUE(edit(2, resources({"other"}), 2)) << error;
    ASSERT_TRUE(undo(3, 2, 2)) << error;
    EXPECT_FALSE(undo(7, 2)); // Another stream restored equal values; it cannot restore our guard.
    std::vector<ObjectHistoryReference> expired;
    ASSERT_TRUE(expire_object_history_owners(history, {&owner, 1}, expired, error)) << error;
    EXPECT_EQ(history.bytes(), initial_bytes);
}

TEST_F(ObjectHistoryTest, WholeArraysRejectForeignABAAndRevokedGrants)
{
    ASSERT_TRUE(edit(1, arrays({1}))) << error;
    ASSERT_TRUE(edit(1, arrays({2}), 2)) << error;
    ASSERT_TRUE(undo(2, 1, 2)) << error;
    EXPECT_EQ(array_values(), std::vector<int32_t>{1});
    EXPECT_FALSE(undo(2, 1));
    EXPECT_EQ(entry(1)->transition, 1);
    EXPECT_EQ(entry(1)->array_guards[0], 2u);
    ASSERT_TRUE(edit(3, arrays({4}))) << error;
    array_grants.clear();
    EXPECT_FALSE(undo(4, 3));
    EXPECT_EQ(entry(3)->transition, 3);
    grant_all();
    EXPECT_EQ(array_values(), std::vector<int32_t>{4});
    ASSERT_TRUE(undo(4, 3)) << error;
}

TEST_F(ObjectHistoryTest, WholeArrayNoopsAndOwnerExpiryRespectRetention)
{
    const auto bytes = history.bytes();
    ASSERT_TRUE(edit(1, arrays({}))) << error;
    EXPECT_FALSE(receipt.changed);
    EXPECT_EQ(history.bytes(), bytes);
    EXPECT_EQ(entry(1), nullptr);
    ASSERT_TRUE(edit(2, arrays({1, 2}))) << error;
    std::vector<ObjectHistoryReference> expired;
    ASSERT_TRUE(expire_object_history_owners(history, {&owner, 1}, expired, error)) << error;
    ASSERT_EQ(expired.size(), 1u);
    EXPECT_EQ(expired[0].operation, 2);
    EXPECT_EQ(entry(2), nullptr);
    EXPECT_EQ(history.bytes(), bytes);
}

TEST_F(ObjectHistoryTest, MixedArrayHistoryPreservesReadyBatchAfterLateConflict)
{
    auto batch = number(12);
    batch.arrays = arrays({8, 2}).arrays;
    PreparedObjectHistory prepared;
    ASSERT_TRUE(prepare(1, batch, prepared)) << error;
    auto conflict = batch;
    ++conflict.arrays.fields[0].version;
    EXPECT_FALSE(prepare(1, conflict, prepared));
    EXPECT_EQ(value(), 0);
    EXPECT_TRUE(array_values().empty());
    ASSERT_TRUE(publish(prepared)) << error;
    EXPECT_EQ(value(), 12);
    EXPECT_EQ(array_values(), (std::vector<int32_t>{8, 2}));
    ASSERT_TRUE(undo(2, 1)) << error;
    EXPECT_EQ(value(), 0);
    EXPECT_TRUE(array_values().empty());
    ASSERT_TRUE(redo(3, 1)) << error;
    EXPECT_EQ(value(), 12);
    EXPECT_EQ(array_values(), (std::vector<int32_t>{8, 2}));
}

TEST_F(ObjectHistoryTest, PrimitiveReadDependenciesSurviveHistoryAndRejectForeignChanges)
{
    const auto dependency = primitive("second");
    auto first = number(10);
    ASSERT_TRUE(capture_propset_dependencies(kernel::runtime(), primitives, primitive_grants, primitive_versions,
        {&dependency, 1}, first.dependencies, error))
        << error;
    ASSERT_TRUE(edit(1, first)) << error;
    EXPECT_EQ(entry(1)->effects.dependencies, first.dependencies);
    WorkspaceObjectOperations persisted;
    persisted.profile = "preserved";
    EXPECT_FALSE(capture_workspace_operations(kernel::runtime(), primitives, texts, {}, entry(1)->effects, persisted, error));
    // Missing durable identities still reject capture atomically.
    EXPECT_EQ(persisted.profile, "preserved");
    WorkspaceIntent intent;
    intent.assignments = first;
    std::string wire = "preserved";
    EXPECT_FALSE(encode_workspace_intents({&intent, 1}, {&wire, 1}, error));
    // Invalid workspace identity still rejects without replacing output.
    EXPECT_EQ(wire, "preserved");
    ASSERT_TRUE(undo(2, 1)) << error;
    EXPECT_EQ(value(), 0);
    ASSERT_TRUE(redo(3, 1)) << error;
    ASSERT_TRUE(edit(1, number(7, "second"), 2)) << error;
    EXPECT_FALSE(undo(4, 1));
    EXPECT_EQ(value(), 10);
    EXPECT_EQ(value("second"), 7);
    // Returning the value through another stream does not erase its revision.
    ASSERT_TRUE(undo(2, 1, 2)) << error;
    EXPECT_EQ(value("second"), 0);
    EXPECT_FALSE(undo(4, 1));
    EXPECT_EQ(value(), 10);
}

TEST_F(ObjectHistoryTest, PrimitiveDependenciesRejectWriteOverlapAndGuardOnlyHasNoHistory)
{
    const auto dependency = primitive();
    auto batch = number(10);
    ASSERT_TRUE(capture_propset_dependencies(kernel::runtime(), primitives, primitive_grants, primitive_versions,
        {&dependency, 1}, batch.dependencies, error))
        << error;
    EXPECT_FALSE(edit(1, batch));
    EXPECT_EQ(value(), 0);
    batch.propsets = capture({}).propsets;
    ASSERT_TRUE(edit(1, batch)) << error;
    EXPECT_EQ(entry(1), nullptr);
    EXPECT_EQ(value(), 0);
}

TEST_F(ObjectHistoryTest, OwnCompensationRebasesReadDependenciesWithoutMaskingForeignChanges)
{
    const auto dependency = primitive("second");
    auto first = number(10);
    ASSERT_TRUE(capture_propset_dependencies(kernel::runtime(), primitives, primitive_grants, primitive_versions,
        {&dependency, 1}, first.dependencies, error))
        << error;
    ASSERT_TRUE(edit(1, first)) << error;
    ASSERT_TRUE(edit(2, number(7, "second"))) << error;
    EXPECT_FALSE(undo(3, 1));
    ASSERT_TRUE(undo(3, 2)) << error;
    EXPECT_EQ(entry(1)->effects.dependencies.versions, (std::vector<uint64_t>{3}));
    ASSERT_TRUE(undo(4, 1)) << error;
    EXPECT_EQ(value(), 0);
    ASSERT_TRUE(redo(5, 1)) << error;
    EXPECT_EQ(value(), 10);
    ASSERT_TRUE(redo(6, 2)) << error;
    EXPECT_FALSE(undo(7, 1));
    ASSERT_TRUE(undo(7, 2)) << error;
    ASSERT_TRUE(undo(8, 1)) << error;
    EXPECT_EQ(value(), 0);
    EXPECT_EQ(value("second"), 0);
}

TEST_F(ObjectHistoryTest, RecordsUndoRedoRebaseAndRejectForeignABA)
{
    const auto target = primitive("records").target;
    record_grants = {target};
    const auto records = [&](int key) {
        ObjectAssignmentBatch batch = number(value());
        EXPECT_TRUE(capture_propset_record_assignments(kernel::runtime(), primitives, record_grants,
            primitive_versions, record_grants, batch.records, error))
            << error;
        auto& page = batch.records.fields[0].desired;
        page.total = page.count = 1;
        page.integers = {key};
        page.reals = {-0.0f};
        return batch;
    };
    const auto initial_bytes = history.bytes();
    ASSERT_TRUE(edit(1, records(3))) << error;
    EXPECT_GT(history.bytes(), initial_bytes);
    EXPECT_EQ(entry(1)->owners, std::vector<ObjectHandle>{owner});
    EXPECT_EQ(entry(1)->record_guards, std::vector<uint64_t>{2});
    ASSERT_TRUE(edit(2, records(9))) << error;
    ASSERT_TRUE(edit(1, number(37), 2)) << error;
    ASSERT_TRUE(undo(3, 2)) << error;
    EXPECT_EQ(entry(1)->record_guards, std::vector<uint64_t>{4});
    record_grants.clear();
    EXPECT_FALSE(undo(4, 1));
    EXPECT_EQ(entry(1)->record_guards, std::vector<uint64_t>{4});
    record_grants = {target};
    EXPECT_EQ(records(3).records.fields[0].expected.integers, std::vector<int32_t>{3});
    ASSERT_TRUE(undo(4, 1)) << error;
    EXPECT_TRUE(records(3).records.fields[0].expected.integers.empty());
    EXPECT_EQ(value(), 37);
    ASSERT_TRUE(redo(5, 1)) << error;
    ASSERT_TRUE(redo(6, 2)) << error;
    auto current = records(9);
    EXPECT_EQ(current.records.fields[0].expected.integers, std::vector<int32_t>{9});
    EXPECT_EQ(std::bit_cast<uint32_t>(current.records.fields[0].expected.reals[0]), std::bit_cast<uint32_t>(-0.0f));
    ASSERT_TRUE(edit(2, records(5), 2)) << error;
    ASSERT_TRUE(undo(3, 2, 2)) << error;
    EXPECT_FALSE(undo(7, 2)); // Foreign ABA does not rebase this stream.
    ASSERT_TRUE(edit(8, records(7))) << error;
    record_grants.clear();
    EXPECT_FALSE(undo(9, 8));
    record_grants = {target};
    EXPECT_EQ(records(7).records.fields[0].expected.integers, std::vector<int32_t>{7});
    std::vector<ObjectHistoryReference> expired;
    ASSERT_TRUE(expire_object_history_owners(history, {&owner, 1}, expired, error)) << error;
    EXPECT_EQ(expired.size(), 5u);
}
