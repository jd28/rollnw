#include "test_kernel_restore.hpp"

#include <nw/kernel/Kernel.hpp>
#include <nw/kernel/Strings.hpp>
#include <nw/objects/Area.hpp>
#include <nw/objects/Item.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/serialization/GffBuilder.hpp>
#include <nw/server/workspace_history.hpp>
#include <nw/smalls/runtime.hpp>

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>
#include <tuple>

namespace {
using namespace nw;
using namespace nw::server;
using namespace nw::smalls;
namespace fs = std::filesystem;
constexpr std::string_view profile = "workspace_history_test";
constexpr std::string_view schema_name = "workspace_history_test.propsets.State";

// Only the required kernel bootstrap hook shape is game-specific; all authored
// fields in this fixture belong to the independent test profile.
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

// Independent test-side inspection of the documented fixed envelope; not a
// production history decoder or a path for restoring undo after restart.
uint64_t integer(std::string_view bytes, size_t offset, size_t width = 8)
{
    EXPECT_LE(offset + width, bytes.size());
    if (offset + width > bytes.size()) { return 0; }
    uint64_t result = 0;
    for (size_t i = 0; i < width; ++i) {
        result |= uint64_t{static_cast<unsigned char>(bytes[offset + i])} << (8 * i);
    }
    return result;
}

class WorkspaceHistoryTest : public ::testing::Test {
protected:
    fs::path package = fs::path{"stdlib"} / std::string{profile};
    ConfigOptions previous;
    Area* area = nullptr;
    Item* item = nullptr;
    PropsetBindings propsets;
    TextBindings texts;
    PropsetVersions primitive_versions;
    ObjectFieldVersions text_versions;
    ObjectHistory history;
    std::vector<WorkspaceDocumentIdentities> identities;
    std::vector<PropsetRequestedField> primitive_grants;
    std::vector<PropsetGrantedField> array_grants, record_grants;
    std::vector<TextFieldSelection> text_grants;
    std::vector<ObjectSpatialTarget> spatial_grants;
    std::vector<ObjectHandle> spawn_grants;
    std::vector<ScalarVariableTarget> variable_grants;
    std::vector<InventoryPlacementTarget> placement_grants;
    std::string error;

    void write(std::string_view file, std::string_view bytes)
    {
        std::ofstream out{package / fs::path{file}};
        out << bytes;
        ASSERT_TRUE(out.good());
    }
    void SetUp() override
    {
        nw::test::defer_game_services_restore();
        previous = kernel::config().options();
        kernel::services().shutdown();
        fs::create_directories(package / "data_specs");
        write("resources.json", "[]");
        write("package.json", R"({"name":"workspace-history-test","version":"1.0.0"})");
        write("propsets.smalls", "[[value_type]] type Entry { key: int; }; [[propset(Item)]] type State { records: array!(Entry); first: int; second: int; cells: int[4]; history: array!(int); };\n");
        write("combat.smalls", combat);
        write("profile.smalls", R"(
fn init(): bool { return true; }
fn object_instantiated(_obj: object) {}
fn match_qualifier(_obj: object, _type: int, _subtype: int, _match: int, _value: int): bool { return true; }
)");
        ConfigOptions options;
        options.profile = std::string{profile};
        options.include_install = options.include_user = false;
        kernel::config().initialize(std::move(options));
        kernel::config().set_init_module("");
        ASSERT_NO_THROW(kernel::services().start());
        PropsetViewDefinition view{"state", {}};
        std::vector<PropsetAssignmentDefinition> assignments;
        for (const auto name : {"first", "second", "cells", "history"}) {
            view.fields.push_back({std::string{schema_name}, name});
            assignments.push_back({std::string{schema_name}, name});
        }
        assignments.push_back({std::string{schema_name}, "records"});
        PropsetViewBindings compiled;
        ASSERT_TRUE(declare_propset_views(kernel::runtime(), 41, 5, {&view, 1}, compiled, error, {}, assignments)) << error;
        propsets = compiled.fields();
        const std::array declarations{TextAssignmentDefinition{"label", ObjectTextStorage::object_name},
            TextAssignmentDefinition{"tag", ObjectTextStorage::object_tag}};
        ASSERT_TRUE(declare_text_assignments(kernel::runtime(), 41, 5, declarations, texts, error)) << error;
        ASSERT_TRUE(bind_propset_versions(kernel::runtime(), propsets, {}, primitive_versions, error)) << error;
        ASSERT_TRUE(bind_object_field_versions(kernel::runtime(), texts, {}, text_versions, error)) << error;
        std::vector<ObjectHistoryReference> expired;
        ASSERT_TRUE(bind_object_history(propsets, texts, history, expired, error)) << error;
        const std::array streams{ObjectHistoryStreamRegistration{1, 0}, ObjectHistoryStreamRegistration{2, 0}};
        ASSERT_TRUE(register_object_history_streams(history, streams, error)) << error;
        area = kernel::objects().make<Area>();
        item = kernel::objects().make<Item>();
        ASSERT_NE(area, nullptr);
        ASSERT_NE(item, nullptr);
        area->items.push_back(item);
        item->uuid = *uuids::uuid::from_string("12345678-1234-4234-8234-123456789abc");
        item->name.add(LanguageID::english, "Initial");
        nlohmann::json source;
        serialize(area, source);
        const auto bytes = source.dump();
        const WorkspaceIdentitySource input{{area->handle(), 1, SerializationProfile::instance}, "areas/history.caf.json", bytes};
        identities.resize(1);
        ASSERT_TRUE(bind_existing_workspace_identities(kernel::objects(), 41, {&input, 1}, identities, error)) << error;
        for (const auto name : {"first", "second", "cells"}) {
            primitive_grants.push_back(primitive(name));
        }
        std::ranges::sort(primitive_grants, {}, &PropsetRequestedField::target);
        text_grants = {text(LanguageID::english), text(LanguageID::french), text(LanguageID::english, true),
            {item->handle(), 2, plain_text_selector}};
        std::ranges::sort(text_grants);
        array_grants.push_back(primitive("history").target);
    }
    void TearDown() override
    {
        identities.clear();
        kernel::services().shutdown();
        fs::remove_all(package);
        kernel::config().initialize(previous);
    }
    PropsetRequestedField primitive(std::string_view name) const
    {
        const auto& fields = propsets.manifest().schemas[0].fields;
        const auto found = std::ranges::find(fields, name, &PropsetSchemaField::name);
        EXPECT_NE(found, fields.end());
        return {{item->handle(), 1, static_cast<uint32_t>(found - fields.begin() + 1)}, 0, name == "cells" ? 4u : 1u};
    }
    TextFieldSelection text(LanguageID language, bool strref = false) const
    {
        return {item->handle(), 1, strref ? UINT32_MAX : Language::to_runtime_id(language, false)};
    }
    ObjectAssignmentBatch capture()
    {
        std::array selected{primitive("second"), primitive("first"), primitive("cells")};
        std::ranges::sort(selected, [](const auto& a, const auto& b) { return a.target > b.target; });
        const std::array strings{text(LanguageID::french), text(LanguageID::english), text(LanguageID::english, true)};
        ObjectAssignmentBatch batch;
        EXPECT_TRUE(capture_object_assignments(kernel::runtime(), kernel::strings(), propsets, texts,
            primitive_grants, text_grants, primitive_versions, text_versions, selected, strings, batch, error))
            << error;
        return batch;
    }
    bool prepare_arrays(int64_t sequence, std::vector<int32_t> values, PreparedObjectHistory& prepared, bool mixed = false)
    {
        ObjectAssignmentBatch batch;
        if (!capture_object_assignments(kernel::runtime(), kernel::strings(), propsets, texts,
                primitive_grants, text_grants, primitive_versions, text_versions, {}, {}, batch, error)) { return false; }
        if (mixed) {
            batch = capture();
            batch.propsets.desired.integers[0] = static_cast<int32_t>(sequence + 10);
        }
        if (!capture_propset_array_assignments(kernel::runtime(), propsets, array_grants,
                primitive_versions, array_grants, batch.arrays, error)) { return false; }
        batch.arrays.fields[0].after_count = static_cast<uint32_t>(values.size());
        batch.arrays.desired.integers = std::move(values);
        return prepare_object_history_edits(kernel::runtime(), kernel::strings(), propsets, texts,
            primitive_grants, text_grants, primitive_versions, text_versions, history, {1, sequence}, batch,
            {}, prepared, error, nullptr, {}, {}, {}, {}, nullptr, {}, array_grants, record_grants);
    }
    bool prepare(int64_t sequence, int32_t value, PreparedObjectHistory& prepared,
        std::span<const ObjectHistoryReference> discards = {})
    {
        auto batch = capture();
        for (size_t i = 0; i < batch.propsets.desired.integers.size(); ++i) {
            batch.propsets.desired.integers[i] = value + static_cast<int32_t>(i);
        }
        for (size_t i = 0; i < batch.localized.size(); ++i) {
            batch.localized[i].desired_present = true;
            batch.localized[i].desired = std::to_string(value) + " text " + std::to_string(i);
        }
        batch.strrefs[0].desired = static_cast<uint32_t>(value);
        if (!spatial_grants.empty()) {
            ObjectAssignmentBatch spatial;
            const TextFieldSelection tag{item->handle(), 2, plain_text_selector};
            if (!capture_object_assignments(kernel::runtime(), kernel::strings(), propsets, texts,
                    primitive_grants, text_grants, primitive_versions, text_versions, {}, {&tag, 1}, spatial, error,
                    spatial_grants, spatial_grants)) { return false; }
            batch.spatial = std::move(spatial.spatial);
            for (auto& row : batch.spatial) {
                row.desired = glm::vec3{float(value)};
            }
            batch.strings = std::move(spatial.strings);
            batch.strings[0].desired = std::to_string(value);
        }
        if (!spawn_grants.empty()) {
            ObjectAssignmentBatch captured;
            if (!capture_object_assignments(kernel::runtime(), kernel::strings(), propsets, texts,
                    primitive_grants, text_grants, primitive_versions, text_versions, {}, {}, captured, error,
                    {}, {}, spawn_grants, spawn_grants)) { return false; }
            batch.spawns = std::move(captured.spawns);
            for (auto& row : batch.spawns) {
                for (auto& point : row.desired) {
                    point.position = glm::vec3{float(value)};
                }
            }
        }
        return prepare_object_history_edits(kernel::runtime(), kernel::strings(), propsets, texts,
            primitive_grants, text_grants, primitive_versions, text_versions, history, {1, sequence}, batch, discards, prepared, error, nullptr, spatial_grants, spawn_grants, variable_grants, placement_grants, nullptr, {}, array_grants, record_grants);
    }
    bool publish(PreparedObjectHistory& prepared)
    {
        ObjectHistoryReceipt receipt;
        return publish_object_history_edits(kernel::runtime(), kernel::strings(), primitive_versions,
            text_versions, history, std::move(prepared), receipt);
    }
    bool encode(const PreparedObjectHistory& prepared, WorkspaceHistoryChanges& output)
    {
        return prepare_workspace_history(kernel::runtime(), propsets, texts, identities, history, prepared, output, error);
    }
    bool compensate(int64_t sequence, int64_t operation, PreparedObjectHistory& prepared)
    {
        const auto* entry = history.find({1, operation});
        if (!entry) { return false; }
        return prepare_object_history_compensations(kernel::runtime(), kernel::strings(), propsets, texts,
            primitive_grants, text_grants, primitive_versions, text_versions, history, {1, sequence},
            {{1, operation}, entry->transition, entry->phase}, prepared, error, nullptr, spatial_grants, spawn_grants, variable_grants, placement_grants, nullptr, {}, array_grants, record_grants);
    }
};

TEST_F(WorkspaceHistoryTest, MembershipEnvelopesRetainDetachedArchivesAndRebaseVersionEightGuards)
{
    nlohmann::json archive;
    ASSERT_TRUE(serialize(item, archive, SerializationProfile::instance));
    archive["future_field"] = {{"keep", 7}};
    const auto original = item->handle();
    ObjectMembershipEffects input;
    input.members.push_back({area->handle(), original, 0, true, archive.dump()});
    input.collections.push_back({area->handle(), ObjectType::item, 1, 2});
    PreparedObjectHistory prepared;
    ASSERT_TRUE(prepare_object_history_memberships(propsets, texts, history, {1, 1}, input, {}, prepared, error)) << error;
    WorkspaceHistoryChanges first;
    ASSERT_TRUE(encode(prepared, first)) << error;
    ASSERT_EQ(first.history.size(), 1u);
    EXPECT_EQ(first.history[0].kind, WorkspaceHistoryMutationKind::insert);
    const auto& events = first.history[0].events;
    EXPECT_EQ(events.substr(0, 4), "RNHS");
    EXPECT_EQ(integer(events, 4, 2), 1u);
    EXPECT_EQ(events.size(), 124u);
    EXPECT_EQ(integer(events, 100, 4), 1u);
    EXPECT_EQ(integer(events, 116), 2u);
    for (size_t offset = 64; offset < 116; offset += 4) {
        if (offset == 100) { continue; }
        EXPECT_EQ(integer(events, offset, 4), 0u);
    }
    const auto& inverse = first.history[0].inverse;
    EXPECT_EQ(inverse.substr(0, 4), "RNHI");
    EXPECT_EQ(integer(inverse, 4, 2), 1u);
    EXPECT_EQ(integer(inverse, 48, 4), 1u);
    const auto length = integer(inverse, 8, 4);
    EXPECT_EQ(inverse.size(), 64u + length + 8u);
    EXPECT_EQ(integer(inverse, 64 + length), 1u);
    const std::string_view wire{inverse.data() + 64, size_t(length)};
    WorkspaceObjectOperations decoded;
    ASSERT_TRUE(decode_workspace_operations({&wire, 1}, {&decoded, 1}, error)) << error;
    EXPECT_EQ(decoded, first.operations);
    ASSERT_EQ(decoded.memberships.size(), 1u);
    EXPECT_EQ(decoded.owners[0].path, "areas/history.caf.json");
    EXPECT_EQ(decoded.memberships[0].uuid, item->uuid);
    EXPECT_EQ(nlohmann::json::parse(decoded.memberships[0].archive), archive);
    ASSERT_TRUE(publish(prepared));
    EXPECT_TRUE(area->items.empty());
    // Model post-removal identity publication: the live child remains retained,
    // but is no longer in the Area's active workspace identity table.
    nlohmann::json detached_source;
    serialize(area, detached_source);
    const auto bytes = detached_source.dump();
    const WorkspaceIdentitySource identity{{area->handle(), 1, SerializationProfile::instance}, "areas/history.caf.json", bytes};
    ASSERT_TRUE(bind_existing_workspace_identities(kernel::objects(), 41, {&identity, 1}, identities, error)) << error;
    EXPECT_TRUE(identities[0].objects().empty());
    ObjectHistorySelection selection{{1, 1}, 1, ObjectHistoryPhase::applied};
    ASSERT_TRUE(prepare_object_history_memberships(propsets, texts, history, {1, 2}, {}, {}, prepared, error, &selection)) << error;
    WorkspaceHistoryChanges undone;
    ASSERT_TRUE(encode(prepared, undone)) << error;
    EXPECT_EQ(undone.history[0].kind, WorkspaceHistoryMutationKind::replace);
    EXPECT_EQ(undone.history[0].expected_events, events);
    EXPECT_FALSE(undone.operations.memberships[0].before_attached);
    EXPECT_EQ(undone.operations.memberships[0].archive, archive.dump());
    EXPECT_EQ(integer(undone.history[0].events, 116), 3u);
    ASSERT_TRUE(publish(prepared));
    ASSERT_EQ(area->items.size(), 1u);
    EXPECT_EQ(area->items[0]->handle(), original);
    input.collections[0].before_version = 3;
    input.collections[0].after_version = 4;
    ASSERT_TRUE(prepare_object_history_memberships(propsets, texts, history, {1, 3}, input, {}, prepared, error)) << error;
    WorkspaceHistoryChanges second;
    ASSERT_TRUE(encode(prepared, second)) << error;
    ASSERT_TRUE(publish(prepared));
    selection = {{1, 3}, 3, ObjectHistoryPhase::applied};
    ASSERT_TRUE(prepare_object_history_memberships(propsets, texts, history, {1, 4}, {}, {}, prepared, error, &selection)) << error;
    WorkspaceHistoryChanges rebased;
    ASSERT_TRUE(encode(prepared, rebased)) << error;
    ASSERT_EQ(rebased.history.size(), 2u);
    EXPECT_EQ(rebased.history[1].kind, WorkspaceHistoryMutationKind::metadata);
    EXPECT_EQ(rebased.history[1].operation, 1);
    EXPECT_EQ(rebased.history[1].expected_events, undone.history[0].events);
    auto expected = undone.history[0].events;
    expected[116] = 5;
    EXPECT_EQ(rebased.history[1].events, expected);
    EXPECT_TRUE(rebased.history[1].inverse.empty());
    ASSERT_TRUE(publish(prepared));
    const std::array references{ObjectHistoryReference{1, 1}, ObjectHistoryReference{1, 3}};
    std::vector<WorkspaceHistoryRetirement> retired;
    ASSERT_TRUE(prepare_workspace_history_retirements(history, references, retired, error)) << error;
    ASSERT_EQ(retired.size(), 2u);
    EXPECT_EQ(retired[0].expected_events, rebased.history[1].events);
    EXPECT_EQ(retired[1].expected_events, rebased.history[0].events);
}

TEST_F(WorkspaceHistoryTest, MembershipEncodingRejectsMismatchedArchiveIdentityWithoutPublishingOutput)
{
    nlohmann::json archive;
    ASSERT_TRUE(serialize(item, archive, SerializationProfile::instance));
    ObjectMembershipEffects input;
    input.members.push_back({area->handle(), item->handle(), 0, true, archive.dump()});
    input.collections.push_back({area->handle(), ObjectType::item, 1, 2});
    PreparedObjectHistory prepared;
    ASSERT_TRUE(prepare_object_history_memberships(propsets, texts, history, {1, 1}, input, {}, prepared, error)) << error;
    const auto uuid = item->uuid;
    item->uuid = *uuids::uuid::from_string("22345678-1234-4234-8234-123456789abc");
    WorkspaceHistoryChanges output;
    output.encoded_operations = "unchanged";
    EXPECT_FALSE(encode(prepared, output));
    EXPECT_EQ(output.encoded_operations, "unchanged");
    EXPECT_EQ(area->items.size(), 1u);
    EXPECT_EQ(history.find({1, 1}), nullptr);
    item->uuid = uuid;
    ASSERT_TRUE(encode(prepared, output)) << error;
}

TEST_F(WorkspaceHistoryTest, VariableEnvelopesPersistExactGuardsAndRebaseAtVersionFiveOffsets)
{
    variable_grants = {{item->handle(), "counter", ScalarVariableType::integer}};
    auto change = [&](int64_t sequence, int32_t value, PreparedObjectHistory& output) {
        ObjectAssignmentBatch batch;
        if (!capture_object_assignments(kernel::runtime(), kernel::strings(), propsets, texts, {}, {},
                primitive_versions, text_versions, {}, {}, batch, error, {}, {}, {}, {}, variable_grants, variable_grants)) { return false; }
        batch.variables[0].values.desired_present = true;
        batch.variables[0].values.desired.integer = value;
        return prepare_object_history_edits(kernel::runtime(), kernel::strings(), propsets, texts, {}, {},
            primitive_versions, text_versions, history, {1, sequence}, batch, {}, output, error, nullptr, {}, {}, variable_grants);
    };
    PreparedObjectHistory prepared;
    ASSERT_TRUE(change(1, 1, prepared)) << error;
    WorkspaceHistoryChanges first;
    ASSERT_TRUE(encode(prepared, first)) << error;
    ASSERT_EQ(first.history.size(), 1u);
    const auto& row = first.history[0];
    EXPECT_EQ(integer(row.events, 4, 2), 1u);
    EXPECT_EQ(integer(row.events, 88, 4), 1u);
    EXPECT_EQ(integer(row.events, 116), 2u);
    EXPECT_EQ(row.events.size(), 124u);
    EXPECT_EQ(integer(row.inverse, 4, 2), 1u);
    EXPECT_EQ(integer(row.inverse, 36, 4), 1u);
    EXPECT_EQ(row.inverse.substr(64, first.encoded_operations.size()), first.encoded_operations);
    EXPECT_EQ(integer(row.inverse, 64 + first.encoded_operations.size()), 1u);
    ASSERT_TRUE(publish(prepared));
    ASSERT_TRUE(change(2, 2, prepared)) << error;
    ASSERT_TRUE(publish(prepared));
    ASSERT_TRUE(compensate(3, 2, prepared)) << error;
    WorkspaceHistoryChanges undone;
    ASSERT_TRUE(encode(prepared, undone)) << error;
    ASSERT_EQ(undone.history.size(), 2u);
    EXPECT_EQ(undone.history[1].kind, WorkspaceHistoryMutationKind::metadata);
    EXPECT_EQ(undone.history[1].expected_events, row.events);
    EXPECT_EQ(integer(undone.history[1].events, 116), 4u);
    ASSERT_TRUE(publish(prepared));
    ASSERT_TRUE(compensate(4, 1, prepared)) << error;
    WorkspaceHistoryChanges older;
    ASSERT_TRUE(encode(prepared, older)) << error;
    EXPECT_EQ(older.history[0].expected_events, undone.history[1].events);
    ASSERT_TRUE(publish(prepared));
    const ObjectHistoryReference reference{1, 1};
    std::vector<WorkspaceHistoryRetirement> retired;
    ASSERT_TRUE(prepare_workspace_history_retirements(history, {&reference, 1}, retired, error)) << error;
    ASSERT_EQ(retired.size(), 1u);
    EXPECT_EQ(retired[0].expected_events, older.history[0].events);
}

TEST_F(WorkspaceHistoryTest, CaptureOnceOwnsRecoveryAndCanonicalHistoryVersionColumns)
{
    PreparedObjectHistory prepared;
    ASSERT_TRUE(prepare(1, 10, prepared)) << error;
    WorkspaceHistoryChanges output;
    ASSERT_TRUE(encode(prepared, output)) << error;
    ASSERT_EQ(output.history.size(), 1u);
    const auto& row = output.history[0];
    EXPECT_EQ(row.kind, WorkspaceHistoryMutationKind::insert);
    EXPECT_EQ(row.operation, 1);
    EXPECT_TRUE(row.expected_events.empty());
    const auto& events = row.events;
    ASSERT_GE(events.size(), 116u);
    EXPECT_EQ(events.substr(0, 4), "RNHS");
    EXPECT_EQ(integer(events, 4, 2), 1u);
    EXPECT_EQ(integer(events, 6, 2), 0u);
    EXPECT_EQ(integer(events, 8), 41u);
    EXPECT_EQ(integer(events, 16), 5u);
    EXPECT_EQ(integer(events, 24), history.runtime_generation());
    EXPECT_EQ(integer(events, 32), 1u);
    EXPECT_EQ(integer(events, 40), 1u);
    EXPECT_EQ(integer(events, 48), 1u);
    EXPECT_EQ(integer(events, 56, 1), static_cast<uint8_t>(ObjectHistoryPhase::applied));
    EXPECT_EQ(integer(events, 57, 7), 0u);
    EXPECT_EQ(integer(events, 64, 4), 6u);
    EXPECT_EQ(integer(events, 68, 4), 2u);
    EXPECT_EQ(integer(events, 72, 4), 1u);
    EXPECT_EQ(integer(events, 76, 4), 0u);
    EXPECT_EQ(events.size(), 116u + 9u * 8u);
    const auto& inverse = row.inverse;
    EXPECT_EQ(inverse.substr(0, 4), "RNHI");
    EXPECT_EQ(integer(inverse, 4, 2), 1u);
    EXPECT_EQ(integer(inverse, 8, 4), output.encoded_operations.size());
    EXPECT_EQ(integer(inverse, 12, 4), 6u);
    EXPECT_EQ(integer(inverse, 16, 4), 2u);
    EXPECT_EQ(integer(inverse, 20, 4), 1u);
    EXPECT_EQ(inverse.substr(64, output.encoded_operations.size()), output.encoded_operations);
    ObjectHistoryChanges changes;
    ASSERT_TRUE(describe_object_history_edits(history, prepared, changes, error)) << error;
    ASSERT_EQ(changes.primitive_order.size(), 6u);
    EXPECT_NE(changes.primitive_order[0], 0u);
    const auto version_offset = 64 + output.encoded_operations.size();
    for (size_t i = 0; i < changes.primitive_order.size(); ++i) {
        const auto& effect = changes.effects->propsets.fields[changes.primitive_order[i]];
        EXPECT_EQ(integer(events, 116 + i * 8), effect.after_version);
        EXPECT_EQ(integer(inverse, version_offset + i * 8), effect.before_version);
    }
    for (size_t i = 0; i < changes.effects->localized.size(); ++i) {
        EXPECT_EQ(output.operations.localized[i].translation, changes.effects->localized[i].target.translation);
        EXPECT_EQ(integer(events, 116 + (6 + i) * 8), changes.effects->localized[i].after_version);
        EXPECT_EQ(integer(inverse, version_offset + (6 + i) * 8), changes.effects->localized[i].before_version);
    }
    EXPECT_EQ(integer(events, 116 + 8 * 8), changes.effects->strrefs[0].after_version);
    EXPECT_EQ(integer(inverse, version_offset + 8 * 8), changes.effects->strrefs[0].before_version);
    const std::string_view wire{output.encoded_operations};
    WorkspaceObjectOperations decoded;
    ASSERT_TRUE(decode_workspace_operations({&wire, 1}, {&decoded, 1}, error)) << error;
    EXPECT_EQ(decoded, output.operations);
    EXPECT_EQ(decoded.profile, profile);
    EXPECT_EQ(decoded.owners[0].uuid, item->uuid);
    EXPECT_TRUE(history.streams()[0].entries.empty());
    EXPECT_EQ(item->name.get(LanguageID::english), "Initial");
}

TEST_F(WorkspaceHistoryTest, CompensationReplacesOriginalEntryAndEncodesOnlyAffectedGuardMetadata)
{
    PreparedObjectHistory prepared;
    WorkspaceHistoryChanges first, second, undo;
    ASSERT_TRUE(prepare(1, 10, prepared)) << error;
    ASSERT_TRUE(encode(prepared, first)) << error;
    ASSERT_TRUE(publish(prepared));
    ASSERT_TRUE(prepare(2, 20, prepared)) << error;
    ASSERT_TRUE(encode(prepared, second)) << error;
    ASSERT_TRUE(publish(prepared));
    ASSERT_TRUE(compensate(3, 2, prepared)) << error;
    ASSERT_TRUE(encode(prepared, undo)) << error;
    ASSERT_EQ(undo.history.size(), 2u);
    const auto& replacement = undo.history[0];
    const auto& rebase = undo.history[1];
    EXPECT_EQ(replacement.kind, WorkspaceHistoryMutationKind::replace);
    EXPECT_EQ(replacement.operation, 2);
    EXPECT_EQ(replacement.expected_events, second.history[0].events);
    EXPECT_EQ(integer(replacement.events, 48), 3u);
    EXPECT_EQ(integer(replacement.events, 56, 1), static_cast<uint8_t>(ObjectHistoryPhase::undone));
    EXPECT_EQ(rebase.kind, WorkspaceHistoryMutationKind::metadata);
    EXPECT_EQ(rebase.operation, 1);
    EXPECT_EQ(rebase.expected_events, first.history[0].events);
    EXPECT_TRUE(rebase.inverse.empty());
    EXPECT_EQ(rebase.events.substr(0, 116), first.history[0].events.substr(0, 116));
    for (size_t i = 0; i < 9; ++i) {
        EXPECT_EQ(integer(rebase.events, 116 + i * 8), 4u);
    }
    ASSERT_TRUE(publish(prepared));
    std::vector<WorkspaceHistoryRetirement> current;
    const std::array references{ObjectHistoryReference{1, 1}, ObjectHistoryReference{1, 2}};
    ASSERT_TRUE(prepare_workspace_history_retirements(history, references, current, error)) << error;
    ASSERT_EQ(current.size(), 2u);
    EXPECT_EQ(current[0].expected_events, rebase.events);
    EXPECT_EQ(current[1].expected_events, replacement.events);
    ASSERT_TRUE(compensate(4, 1, prepared)) << error;
    WorkspaceHistoryChanges next;
    ASSERT_TRUE(encode(prepared, next)) << error;
    EXPECT_EQ(next.history[0].expected_events, rebase.events);
}

TEST_F(WorkspaceHistoryTest, ExplicitExpiryUsesExactCurrentMetadataAndNoopDoesNotDiscardRedo)
{
    PreparedObjectHistory prepared;
    WorkspaceHistoryChanges first, undo;
    ASSERT_TRUE(prepare(1, 10, prepared)) << error;
    ASSERT_TRUE(encode(prepared, first)) << error;
    ASSERT_TRUE(publish(prepared));
    ASSERT_TRUE(compensate(2, 1, prepared)) << error;
    ASSERT_TRUE(encode(prepared, undo)) << error;
    ASSERT_TRUE(publish(prepared));
    const std::array discards{ObjectHistoryReference{1, 1}};
    const auto noop = capture();
    ASSERT_TRUE(prepare_object_history_edits(kernel::runtime(), kernel::strings(), propsets, texts, primitive_grants,
        text_grants, primitive_versions, text_versions, history, {1, 3}, noop, discards, prepared, error))
        << error;
    WorkspaceHistoryChanges empty = first;
    ASSERT_TRUE(encode(prepared, empty)) << error;
    EXPECT_TRUE(empty.history.empty());
    EXPECT_TRUE(empty.encoded_operations.empty());
    EXPECT_TRUE(empty.operations.owners.empty());
    ASSERT_TRUE(publish(prepared));
    ASSERT_TRUE(prepare(4, 30, prepared, discards)) << error;
    WorkspaceHistoryChanges replacement;
    ASSERT_TRUE(encode(prepared, replacement)) << error;
    ASSERT_EQ(replacement.history.size(), 2u);
    EXPECT_EQ(replacement.history[0].kind, WorkspaceHistoryMutationKind::insert);
    EXPECT_EQ(replacement.history[1].kind, WorkspaceHistoryMutationKind::erase);
    EXPECT_EQ(replacement.history[1].operation, 1);
    EXPECT_EQ(replacement.history[1].expected_events, undo.history[0].events);
    EXPECT_TRUE(replacement.history[1].events.empty());
    EXPECT_TRUE(replacement.history[1].inverse.empty());
}

TEST_F(WorkspaceHistoryTest, InvalidIdentityAndStalePreparedTokenPreserveAllOwnedOutput)
{
    PreparedObjectHistory prepared;
    ASSERT_TRUE(prepare(1, 10, prepared)) << error;
    WorkspaceHistoryChanges output;
    ASSERT_TRUE(encode(prepared, output)) << error;
    const auto original_wire = output.encoded_operations;
    const auto original_events = output.history[0].events;
    const auto original_inverse = output.history[0].inverse;
    EXPECT_FALSE(prepare_workspace_history(kernel::runtime(), propsets, texts, {}, history, prepared, output, error));
    EXPECT_EQ(output.encoded_operations, original_wire);
    EXPECT_EQ(output.history[0].events, original_events);
    EXPECT_EQ(output.history[0].inverse, original_inverse);
    const ObjectHistoryStreamRegistration registration{3, 0};
    ASSERT_TRUE(register_object_history_streams(history, {&registration, 1}, error)) << error;
    EXPECT_FALSE(encode(prepared, output));
    EXPECT_EQ(output.encoded_operations, original_wire);
    EXPECT_EQ(output.history[0].events, original_events);
    EXPECT_EQ(output.history[0].inverse, original_inverse);
}

TEST_F(WorkspaceHistoryTest, RetirementRejectsMissingDuplicateAndOversizedBatchesWithoutNativeReads)
{
    PreparedObjectHistory prepared;
    WorkspaceHistoryChanges accepted;
    ASSERT_TRUE(prepare(1, 10, prepared)) << error;
    ASSERT_TRUE(encode(prepared, accepted)) << error;
    ASSERT_TRUE(publish(prepared));
    identities.clear(); // A clean checkpoint may have released these already.
    const auto evicted = item->handle();
    area->items.clear();
    kernel::objects().destroy(evicted);
    item = nullptr;
    EXPECT_EQ(kernel::objects().get_object_base(evicted), nullptr);
    const ObjectHistoryReference reference{1, 1};
    std::vector<WorkspaceHistoryRetirement> output;
    ASSERT_TRUE(prepare_workspace_history_retirements(history, {&reference, 1}, output, error)) << error;
    ASSERT_EQ(output.size(), 1u);
    EXPECT_EQ(output[0].expected_events, accepted.history[0].events);
    const std::array repeated{reference, reference};
    EXPECT_FALSE(prepare_workspace_history_retirements(history, repeated, output, error));
    EXPECT_EQ(output.size(), 1u);
    EXPECT_EQ(output[0].expected_events, accepted.history[0].events);
    const std::array missing{reference, ObjectHistoryReference{2, 1}};
    EXPECT_FALSE(prepare_workspace_history_retirements(history, missing, output, error));
    EXPECT_EQ(output.size(), 1u);
    EXPECT_EQ(output[0].expected_events, accepted.history[0].events);
    const std::vector<ObjectHistoryReference> oversized(129, reference);
    EXPECT_FALSE(prepare_workspace_history_retirements(history, oversized, output, error));
    EXPECT_EQ(output.size(), 1u);
    EXPECT_EQ(output[0].expected_events, accepted.history[0].events);
    ASSERT_TRUE(prepare_workspace_history_retirements(history, {}, output, error)) << error;
    EXPECT_TRUE(output.empty());
}

TEST_F(WorkspaceHistoryTest, PlainStringEnvelopesRetainExactGuardsAndCompensationRebases)
{
    const TextFieldSelection tag{item->handle(), 2, plain_text_selector};
    const auto edit_tag = [&](int64_t sequence, std::string value, PreparedObjectHistory& output) {
        ObjectAssignmentBatch batch;
        if (!capture_object_assignments(kernel::runtime(), kernel::strings(), propsets, texts,
                primitive_grants, text_grants, primitive_versions, text_versions, {}, {&tag, 1}, batch, error)) { return false; }
        batch.strings[0].desired = std::move(value);
        return prepare_object_history_edits(kernel::runtime(), kernel::strings(), propsets, texts,
            primitive_grants, text_grants, primitive_versions, text_versions, history, {1, sequence}, batch, {}, output, error);
    };
    PreparedObjectHistory prepared;
    ASSERT_TRUE(edit_tag(1, "One", prepared)) << error;
    WorkspaceHistoryChanges first;
    ASSERT_TRUE(encode(prepared, first)) << error;
    ASSERT_EQ(first.history.size(), 1u);
    const auto& row = first.history[0];
    EXPECT_EQ(integer(row.events, 4, 2), 1u);
    EXPECT_EQ(integer(row.events, 76, 4), 1u);
    EXPECT_EQ(integer(row.events, 116), 2u);
    EXPECT_EQ(row.events.size(), 124u);
    EXPECT_EQ(integer(row.inverse, 4, 2), 1u);
    EXPECT_EQ(integer(row.inverse, 24, 4), 1u);
    EXPECT_EQ(row.inverse.substr(64, first.encoded_operations.size()), first.encoded_operations);
    EXPECT_EQ(integer(row.inverse, 64 + first.encoded_operations.size()), 1u);
    ASSERT_TRUE(publish(prepared));
    ASSERT_TRUE(edit_tag(2, "Two", prepared)) << error;
    WorkspaceHistoryChanges second;
    ASSERT_TRUE(encode(prepared, second)) << error;
    ASSERT_TRUE(publish(prepared));
    ASSERT_TRUE(compensate(3, 2, prepared)) << error;
    WorkspaceHistoryChanges undo;
    ASSERT_TRUE(encode(prepared, undo)) << error;
    ASSERT_EQ(undo.history.size(), 2u);
    EXPECT_EQ(undo.history[0].expected_events, second.history[0].events);
    EXPECT_EQ(undo.history[1].expected_events, first.history[0].events);
    EXPECT_EQ(integer(undo.history[1].events, 116), 4u);
    ASSERT_EQ(undo.operations.strings.size(), 1u);
    EXPECT_EQ(undo.operations.strings[0].expected, "Two");
    EXPECT_EQ(undo.operations.strings[0].desired, "One");
    ASSERT_TRUE(publish(prepared));
    ASSERT_TRUE(compensate(4, 1, prepared)) << error;
    WorkspaceHistoryChanges older;
    ASSERT_TRUE(encode(prepared, older)) << error;
    EXPECT_EQ(older.history[0].expected_events, undo.history[1].events);
    ASSERT_TRUE(publish(prepared));
    EXPECT_EQ(item->tag.view(), "");
}

TEST_F(WorkspaceHistoryTest, SpatialEnvelopesRebaseAndRetireExactMetadata)
{
    ASSERT_TRUE(kernel::objects().components().set_position(item->handle(), glm::vec3{0.0f}));
    spatial_grants = {{item->handle(), ObjectSpatialField::position}};
    const auto move = [&](int64_t sequence, float value, PreparedObjectHistory& output) {
        ObjectAssignmentBatch batch;
        if (!capture_object_assignments(kernel::runtime(), kernel::strings(), propsets, texts,
                primitive_grants, text_grants, primitive_versions, text_versions, {}, {}, batch, error,
                spatial_grants, spatial_grants)) { return false; }
        batch.spatial[0].desired = glm::vec3{value};
        return prepare_object_history_edits(kernel::runtime(), kernel::strings(), propsets, texts,
            primitive_grants, text_grants, primitive_versions, text_versions, history, {1, sequence}, batch, {}, output, error, nullptr, spatial_grants, spawn_grants, variable_grants, placement_grants, nullptr, {}, array_grants, record_grants);
    };
    PreparedObjectHistory prepared;
    ASSERT_TRUE(move(1, 1.0f, prepared)) << error;
    WorkspaceHistoryChanges first;
    ASSERT_TRUE(encode(prepared, first)) << error;
    ASSERT_EQ(first.history.size(), 1u);
    const auto& row = first.history[0];
    EXPECT_EQ(integer(row.events, 4, 2), 1u);
    EXPECT_EQ(integer(row.events, 76, 4), 0u);
    EXPECT_EQ(integer(row.events, 80, 4), 1u);
    EXPECT_EQ(integer(row.events, 116), 2u);
    EXPECT_EQ(row.events.size(), 124u);
    EXPECT_EQ(integer(row.inverse, 4, 2), 1u);
    EXPECT_EQ(integer(row.inverse, 24, 4), 0u);
    EXPECT_EQ(integer(row.inverse, 28, 4), 1u);
    EXPECT_EQ(row.inverse.substr(64, first.encoded_operations.size()), first.encoded_operations);
    EXPECT_EQ(integer(row.inverse, 64 + first.encoded_operations.size()), 1u);
    ASSERT_TRUE(publish(prepared));
    ASSERT_TRUE(move(2, 2.0f, prepared)) << error;
    WorkspaceHistoryChanges second;
    ASSERT_TRUE(encode(prepared, second)) << error;
    ASSERT_TRUE(publish(prepared));
    ASSERT_TRUE(compensate(3, 2, prepared)) << error;
    WorkspaceHistoryChanges undo;
    ASSERT_TRUE(encode(prepared, undo)) << error;
    ASSERT_EQ(undo.history.size(), 2u);
    EXPECT_EQ(undo.history[0].expected_events, second.history[0].events);
    EXPECT_EQ(undo.history[1].expected_events, first.history[0].events);
    EXPECT_EQ(integer(undo.history[1].events, 116), 4u);
    ASSERT_EQ(undo.operations.spatial.size(), 1u);
    EXPECT_EQ(undo.operations.spatial[0].expected, glm::vec3{2.0f});
    EXPECT_EQ(undo.operations.spatial[0].desired, glm::vec3{1.0f});
    ASSERT_TRUE(publish(prepared));
    ASSERT_TRUE(compensate(4, 1, prepared)) << error;
    WorkspaceHistoryChanges older;
    ASSERT_TRUE(encode(prepared, older)) << error;
    EXPECT_EQ(older.history[0].expected_events, undo.history[1].events);
    ASSERT_TRUE(publish(prepared));
    EXPECT_EQ(kernel::objects().components().find_spatial(item->handle())->position, glm::vec3{0.0f});
    const ObjectHistoryReference reference{1, 1};
    std::vector<WorkspaceHistoryRetirement> retired;
    ASSERT_TRUE(prepare_workspace_history_retirements(history, {&reference, 1}, retired, error)) << error;
    ASSERT_EQ(retired.size(), 1u);
    EXPECT_EQ(retired[0].expected_events, older.history[0].events);
}

TEST_F(WorkspaceHistoryTest, MixedSpatialHistoryRebasesEveryPartitionAtVersionThreeOffsets)
{
    ASSERT_TRUE(kernel::objects().components().set_position(item->handle(), glm::vec3{0.0f}));
    spatial_grants = {{item->handle(), ObjectSpatialField::position}};
    PreparedObjectHistory prepared;
    WorkspaceHistoryChanges first, second, undo;
    ASSERT_TRUE(prepare(1, 10, prepared)) << error;
    ASSERT_TRUE(encode(prepared, first)) << error;
    ASSERT_TRUE(publish(prepared));
    ASSERT_TRUE(prepare(2, 20, prepared)) << error;
    ASSERT_TRUE(encode(prepared, second)) << error;
    ASSERT_TRUE(publish(prepared));
    ASSERT_TRUE(compensate(3, 2, prepared)) << error;
    ASSERT_TRUE(encode(prepared, undo)) << error;
    ASSERT_EQ(undo.history.size(), 2u);
    const auto& rebase = undo.history[1];
    EXPECT_EQ(rebase.expected_events, first.history[0].events);
    EXPECT_EQ(integer(rebase.events, 4, 2), 1u);
    EXPECT_EQ(integer(rebase.events, 64, 4), 6u);
    EXPECT_EQ(integer(rebase.events, 68, 4), 2u);
    EXPECT_EQ(integer(rebase.events, 72, 4), 1u);
    EXPECT_EQ(integer(rebase.events, 76, 4), 1u);
    EXPECT_EQ(integer(rebase.events, 80, 4), 1u);
    ASSERT_EQ(rebase.events.size(), 116u + 11u * 8u);
    for (size_t i = 0; i < 11; ++i) {
        EXPECT_EQ(integer(rebase.events, 116 + i * 8), 4u) << i;
    }
    const auto& inverse = undo.history[0].inverse;
    EXPECT_EQ(integer(inverse, 24, 4), 1u);
    EXPECT_EQ(integer(inverse, 28, 4), 1u);
    const size_t offset = 64 + undo.encoded_operations.size();
    ASSERT_EQ(inverse.size(), offset + 11u * 8u);
    for (size_t i = 0; i < 11; ++i) {
        EXPECT_EQ(integer(inverse, offset + i * 8), 3u) << i;
    }
    ASSERT_TRUE(publish(prepared));
    ASSERT_TRUE(compensate(4, 1, prepared)) << error;
    WorkspaceHistoryChanges older;
    ASSERT_TRUE(encode(prepared, older)) << error;
    EXPECT_EQ(older.history[0].expected_events, rebase.events);
    ASSERT_TRUE(publish(prepared));
    EXPECT_EQ(item->tag.view(), "");
    EXPECT_EQ(kernel::objects().components().find_spatial(item->handle())->position, glm::vec3{0.0f});
}

} // namespace

TEST_F(WorkspaceHistoryTest, SpawnEnvelopesRebaseAndRetireExactMetadata)
{
    ASSERT_TRUE(kernel::objects().components().set_position(item->handle(), glm::vec3{0.0f}));
    const std::array points{ObjectSpawnPoint{{0, 0, 0}, 0}};
    ASSERT_TRUE(kernel::objects().components().set_spawn_points(item->handle(), points));
    spawn_grants = {item->handle()};
    const auto move = [&](int64_t sequence, float value, PreparedObjectHistory& output) {
        ObjectAssignmentBatch batch;
        if (!capture_object_assignments(kernel::runtime(), kernel::strings(), propsets, texts,
                primitive_grants, text_grants, primitive_versions, text_versions, {}, {}, batch, error,
                {}, {}, spawn_grants, spawn_grants)) { return false; }
        batch.spawns[0].desired[0].position = glm::vec3{value};
        return prepare_object_history_edits(kernel::runtime(), kernel::strings(), propsets, texts,
            primitive_grants, text_grants, primitive_versions, text_versions, history, {1, sequence}, batch, {}, output, error, nullptr, spatial_grants, spawn_grants, variable_grants, placement_grants, nullptr, {}, array_grants, record_grants);
    };
    PreparedObjectHistory prepared;
    ASSERT_TRUE(move(1, 1.0f, prepared)) << error;
    WorkspaceHistoryChanges first;
    ASSERT_TRUE(encode(prepared, first)) << error;
    ASSERT_EQ(first.history.size(), 1u);
    const auto& row = first.history[0];
    EXPECT_EQ(integer(row.events, 4, 2), 1u);
    EXPECT_EQ(integer(row.events, 76, 4), 0u);
    EXPECT_EQ(integer(row.events, 80, 4), 0u);
    EXPECT_EQ(integer(row.events, 84, 4), 1u);
    EXPECT_EQ(integer(row.events, 116), 2u);
    EXPECT_EQ(row.events.size(), 124u);
    EXPECT_EQ(integer(row.inverse, 4, 2), 1u);
    EXPECT_EQ(integer(row.inverse, 24, 4), 0u);
    EXPECT_EQ(integer(row.inverse, 28, 4), 0u);
    EXPECT_EQ(integer(row.inverse, 32, 4), 1u);
    EXPECT_EQ(row.inverse.substr(64, first.encoded_operations.size()), first.encoded_operations);
    EXPECT_EQ(integer(row.inverse, 64 + first.encoded_operations.size()), 1u);
    ASSERT_TRUE(publish(prepared));
    ASSERT_TRUE(move(2, 2.0f, prepared)) << error;
    WorkspaceHistoryChanges second;
    ASSERT_TRUE(encode(prepared, second)) << error;
    ASSERT_TRUE(publish(prepared));
    ASSERT_TRUE(compensate(3, 2, prepared)) << error;
    WorkspaceHistoryChanges undo;
    ASSERT_TRUE(encode(prepared, undo)) << error;
    ASSERT_EQ(undo.history.size(), 2u);
    EXPECT_EQ(undo.history[0].expected_events, second.history[0].events);
    EXPECT_EQ(undo.history[1].expected_events, first.history[0].events);
    EXPECT_EQ(integer(undo.history[1].events, 116), 4u);
    ASSERT_EQ(undo.operations.spawns.size(), 1u);
    EXPECT_EQ(undo.operations.spawns[0].expected[0].position, glm::vec3{2.0f});
    EXPECT_EQ(undo.operations.spawns[0].desired[0].position, glm::vec3{1.0f});
    ASSERT_TRUE(publish(prepared));
    ASSERT_TRUE(compensate(4, 1, prepared)) << error;
    WorkspaceHistoryChanges older;
    ASSERT_TRUE(encode(prepared, older)) << error;
    EXPECT_EQ(older.history[0].expected_events, undo.history[1].events);
    ASSERT_TRUE(publish(prepared));
    EXPECT_EQ(kernel::objects().components().find_geometry(item->handle())->spawn_points[0].position, glm::vec3{0.0f});
    const ObjectHistoryReference reference{1, 1};
    std::vector<WorkspaceHistoryRetirement> retired;
    ASSERT_TRUE(prepare_workspace_history_retirements(history, {&reference, 1}, retired, error)) << error;
    ASSERT_EQ(retired.size(), 1u);
    EXPECT_EQ(retired[0].expected_events, older.history[0].events);
}

TEST_F(WorkspaceHistoryTest, MixedSpawnHistoryRebasesEveryPartitionAtVersionFourOffsets)
{
    ASSERT_TRUE(kernel::objects().components().set_position(item->handle(), glm::vec3{0.0f}));
    spatial_grants = {{item->handle(), ObjectSpatialField::position}};
    const std::array points{ObjectSpawnPoint{{0, 0, 0}, 0}};
    ASSERT_TRUE(kernel::objects().components().set_spawn_points(item->handle(), points));
    spawn_grants = {item->handle()};
    PreparedObjectHistory prepared;
    WorkspaceHistoryChanges first, second, undo;
    ASSERT_TRUE(prepare(1, 10, prepared)) << error;
    ASSERT_TRUE(encode(prepared, first)) << error;
    ASSERT_TRUE(publish(prepared));
    ASSERT_TRUE(prepare(2, 20, prepared)) << error;
    ASSERT_TRUE(encode(prepared, second)) << error;
    ASSERT_TRUE(publish(prepared));
    ASSERT_TRUE(compensate(3, 2, prepared)) << error;
    ASSERT_TRUE(encode(prepared, undo)) << error;
    ASSERT_EQ(undo.history.size(), 2u);
    const auto& rebase = undo.history[1];
    EXPECT_EQ(rebase.expected_events, first.history[0].events);
    EXPECT_EQ(integer(rebase.events, 4, 2), 1u);
    EXPECT_EQ(integer(rebase.events, 64, 4), 6u);
    EXPECT_EQ(integer(rebase.events, 68, 4), 2u);
    EXPECT_EQ(integer(rebase.events, 72, 4), 1u);
    EXPECT_EQ(integer(rebase.events, 76, 4), 1u);
    EXPECT_EQ(integer(rebase.events, 80, 4), 1u);
    EXPECT_EQ(integer(rebase.events, 84, 4), 1u);
    ASSERT_EQ(rebase.events.size(), 116u + 12u * 8u);
    for (size_t i = 0; i < 12; ++i) {
        EXPECT_EQ(integer(rebase.events, 116 + i * 8), 4u) << i;
    }
    const auto& inverse = undo.history[0].inverse;
    EXPECT_EQ(integer(inverse, 24, 4), 1u);
    EXPECT_EQ(integer(inverse, 28, 4), 1u);
    EXPECT_EQ(integer(inverse, 32, 4), 1u);
    const size_t offset = 64 + undo.encoded_operations.size();
    ASSERT_EQ(inverse.size(), offset + 12u * 8u);
    for (size_t i = 0; i < 12; ++i) {
        EXPECT_EQ(integer(inverse, offset + i * 8), 3u) << i;
    }
    ASSERT_TRUE(publish(prepared));
    ASSERT_TRUE(compensate(4, 1, prepared)) << error;
    WorkspaceHistoryChanges older;
    ASSERT_TRUE(encode(prepared, older)) << error;
    EXPECT_EQ(older.history[0].expected_events, rebase.events);
    ASSERT_TRUE(publish(prepared));
    EXPECT_EQ(kernel::objects().components().find_geometry(item->handle())->spawn_points[0].position, glm::vec3{0});
    EXPECT_EQ(item->tag.view(), "");
    EXPECT_EQ(kernel::objects().components().find_spatial(item->handle())->position, glm::vec3{0.0f});
}

TEST_F(WorkspaceHistoryTest, PlacementEnvelopesPreserveGuardsAndRebaseAtVersionSixOffsets)
{
    auto* member = kernel::objects().make<Item>();
    member->uuid = *uuids::uuid::from_string("22345678-1234-4234-8234-123456789abc");
    auto* layout = kernel::objects().components().get_or_create_item_layout(member->handle());
    layout->inventory_width = layout->inventory_height = 1;
    auto* grid = kernel::objects().components().get_or_create_inventory(*item, 1, 4, 4);
    ASSERT_TRUE(grid->add_item(member));
    nlohmann::json source;
    serialize(area, source);
    const auto bytes = source.dump();
    const WorkspaceIdentitySource identity{{area->handle(), 1, SerializationProfile::instance}, "areas/history.caf.json", bytes};
    ASSERT_TRUE(bind_existing_workspace_identities(kernel::objects(), 41, {&identity, 1}, identities, error)) << error;
    placement_grants = {{item->handle(), member->handle()}};
    const auto change = [&](int64_t sequence, uint16_t x, PreparedObjectHistory& output) {
        ObjectAssignmentBatch batch;
        batch.propsets.world = texts.world();
        batch.propsets.generation = texts.generation();
        batch.placements.resize(1);
        if (!capture_inventory_assignment_rows(kernel::runtime(), texts, text_versions, placement_grants, placement_grants, batch.placements, error)) { return false; }
        batch.placements[0].desired.x = x;
        return prepare_object_history_edits(kernel::runtime(), kernel::strings(), propsets, texts, {}, {}, primitive_versions, text_versions,
            history, {1, sequence}, batch, {}, output, error, nullptr, {}, {}, {}, placement_grants);
    };
    PreparedObjectHistory prepared;
    WorkspaceHistoryChanges first, undone, older;
    ASSERT_TRUE(change(1, 1, prepared)) << error;
    ASSERT_TRUE(encode(prepared, first)) << error;
    ASSERT_EQ(first.history.size(), 1u);
    const auto& row = first.history[0];
    EXPECT_EQ(integer(row.events, 4, 2), 1u);
    EXPECT_EQ(integer(row.events, 92, 4), 1u);
    EXPECT_EQ(integer(row.events, 116), 2u);
    EXPECT_EQ(row.events.size(), 124u);
    EXPECT_EQ(integer(row.inverse, 4, 2), 1u);
    EXPECT_EQ(integer(row.inverse, 40, 4), 1u);
    EXPECT_EQ(row.inverse.substr(64, first.encoded_operations.size()), first.encoded_operations);
    EXPECT_EQ(integer(row.inverse, 64 + first.encoded_operations.size()), 1u);
    ASSERT_TRUE(publish(prepared));
    ASSERT_TRUE(change(2, 2, prepared)) << error;
    ASSERT_TRUE(publish(prepared));
    ASSERT_TRUE(compensate(3, 2, prepared)) << error;
    ASSERT_TRUE(encode(prepared, undone)) << error;
    ASSERT_EQ(undone.history.size(), 2u);
    EXPECT_EQ(undone.history[1].expected_events, row.events);
    EXPECT_EQ(integer(undone.history[1].events, 116), 4u);
    EXPECT_TRUE(undone.history[1].inverse.empty());
    ASSERT_TRUE(publish(prepared));
    ASSERT_TRUE(compensate(4, 1, prepared)) << error;
    ASSERT_TRUE(encode(prepared, older)) << error;
    EXPECT_EQ(older.history[0].expected_events, undone.history[1].events);
    ASSERT_TRUE(publish(prepared));
    EXPECT_EQ(grid->items[0].pos_x, 0u);
    const ObjectHistoryReference reference{1, 1};
    std::vector<WorkspaceHistoryRetirement> retired;
    ASSERT_TRUE(prepare_workspace_history_retirements(history, {&reference, 1}, retired, error)) << error;
    ASSERT_EQ(retired.size(), 1u);
    EXPECT_EQ(retired[0].expected_events, older.history[0].events);
}

TEST_F(WorkspaceHistoryTest, InitialInsertionEncodesWithoutPublishingChildIdentityAndKeepsInverseArchives)
{
    nlohmann::json archive;
    ASSERT_TRUE(serialize(item, archive, SerializationProfile::instance));
    archive["future_field"] = {{"preserve", true}};
    const auto original = item->handle();
    area->items.clear();
    nlohmann::json empty;
    serialize(area, empty);
    const auto bytes = empty.dump();
    const WorkspaceIdentitySource source{{area->handle(), 1, SerializationProfile::instance}, "areas/history.caf.json", bytes};
    ASSERT_TRUE(bind_existing_workspace_identities(kernel::objects(), 41, {&source, 1}, identities, error)) << error;
    EXPECT_TRUE(identities[0].objects().empty());
    ObjectMembershipEffects input;
    input.members.push_back({area->handle(), original, 0, false, archive.dump()});
    input.collections.push_back({area->handle(), ObjectType::item, 1, 2});
    PreparedObjectHistory prepared;
    ASSERT_TRUE(prepare_object_history_memberships(propsets, texts, history, {1, 1}, input, {}, prepared, error)) << error;
    WorkspaceHistoryChanges insertion;
    ASSERT_TRUE(encode(prepared, insertion)) << error;
    ASSERT_EQ(insertion.operations.memberships.size(), 1u);
    EXPECT_FALSE(insertion.operations.memberships[0].before_attached);
    EXPECT_EQ(insertion.operations.memberships[0].uuid, item->uuid);
    EXPECT_EQ(insertion.operations.memberships[0].archive, archive.dump());
    EXPECT_TRUE(identities[0].objects().empty());
    EXPECT_TRUE(area->items.empty());
    EXPECT_EQ(insertion.history[0].kind, WorkspaceHistoryMutationKind::insert);
    EXPECT_EQ(integer(insertion.history[0].events, 4, 2), 1u);
    const std::string_view encoded = insertion.encoded_operations;
    WorkspaceObjectOperations decoded;
    ASSERT_TRUE(decode_workspace_operations({&encoded, 1}, {&decoded, 1}, error)) << error;
    EXPECT_EQ(decoded, insertion.operations);
    ASSERT_TRUE(publish(prepared));
    ASSERT_EQ(area->items.size(), 1u);
    EXPECT_EQ(area->items[0]->handle(), original);
    ObjectHistorySelection selection{{1, 1}, 1, ObjectHistoryPhase::applied};
    ASSERT_TRUE(prepare_object_history_memberships(propsets, texts, history, {1, 2}, {}, {}, prepared, error, &selection)) << error;
    WorkspaceHistoryChanges undo;
    ASSERT_TRUE(encode(prepared, undo)) << error;
    EXPECT_TRUE(undo.operations.memberships[0].before_attached);
    EXPECT_EQ(undo.operations.memberships[0].archive, archive.dump());
    EXPECT_EQ(undo.history[0].expected_events, insertion.history[0].events);
    ASSERT_TRUE(publish(prepared));
    EXPECT_TRUE(area->items.empty());
    EXPECT_TRUE(kernel::objects().valid(original));
    selection = {{1, 1}, 2, ObjectHistoryPhase::undone};
    ASSERT_TRUE(prepare_object_history_memberships(propsets, texts, history, {1, 3}, {}, {}, prepared, error, &selection)) << error;
    WorkspaceHistoryChanges redo;
    ASSERT_TRUE(encode(prepared, redo)) << error;
    EXPECT_EQ(redo.operations, insertion.operations);
    EXPECT_EQ(redo.history[0].expected_events, undo.history[0].events);
    ASSERT_TRUE(publish(prepared));
    ASSERT_EQ(area->items.size(), 1u);
    EXPECT_EQ(area->items[0]->handle(), original);
}

TEST_F(WorkspaceHistoryTest, WholeArrayVersionNineEnvelopesRebaseAndRetireExactGuards)
{
    PreparedObjectHistory prepared;
    ASSERT_TRUE(prepare_arrays(1, {3, 1, 3}, prepared)) << error;
    WorkspaceHistoryChanges first;
    ASSERT_TRUE(encode(prepared, first)) << error;
    ASSERT_EQ(first.history.size(), 1u);
    const auto& events = first.history[0].events;
    EXPECT_EQ(integer(events, 4, 2), 1u);
    EXPECT_EQ(events.size(), 124u);
    for (size_t offset = 64; offset < 116; offset += 4) {
        if (offset == 104) { continue; }
        EXPECT_EQ(integer(events, offset, 4), 0u);
    }
    EXPECT_EQ(integer(events, 104, 4), 1u);
    EXPECT_EQ(integer(events, 116), 2u);
    const auto& inverse = first.history[0].inverse;
    EXPECT_EQ(integer(inverse, 4, 2), 1u);
    EXPECT_EQ(integer(inverse, 52, 4), 1u);
    EXPECT_EQ(inverse.size(), 64u + first.encoded_operations.size() + 8u);
    EXPECT_EQ(inverse.substr(64, first.encoded_operations.size()), first.encoded_operations);
    EXPECT_EQ(integer(inverse, 64 + first.encoded_operations.size()), 1u);
    ASSERT_EQ(first.operations.arrays.size(), 1u);
    EXPECT_EQ(first.operations.array_after.integers, (std::vector<int32_t>{3, 1, 3}));
    ASSERT_TRUE(publish(prepared)) << error;
    ASSERT_TRUE(prepare_arrays(2, {}, prepared)) << error;
    ASSERT_TRUE(publish(prepared)) << error;
    ASSERT_TRUE(compensate(3, 2, prepared)) << error;
    WorkspaceHistoryChanges undone;
    ASSERT_TRUE(encode(prepared, undone)) << error;
    ASSERT_EQ(undone.history.size(), 2u);
    EXPECT_EQ(undone.history[1].kind, WorkspaceHistoryMutationKind::metadata);
    EXPECT_EQ(undone.history[1].expected_events, events);
    auto rebased = events;
    rebased[116] = 4;
    EXPECT_EQ(undone.history[1].events, rebased);
    ASSERT_TRUE(publish(prepared)) << error;
    ASSERT_TRUE(compensate(4, 1, prepared)) << error;
    WorkspaceHistoryChanges older;
    ASSERT_TRUE(encode(prepared, older)) << error;
    EXPECT_EQ(older.history[0].expected_events, rebased);
    EXPECT_EQ(integer(older.history[0].events, 116), 5u);
    ASSERT_TRUE(publish(prepared)) << error;
    const ObjectHistoryReference selected{1, 1};
    std::vector<WorkspaceHistoryRetirement> retired;
    ASSERT_TRUE(prepare_workspace_history_retirements(history, {&selected, 1}, retired, error)) << error;
    ASSERT_EQ(retired.size(), 1u);
    EXPECT_EQ(retired[0].expected_events, older.history[0].events);
}

TEST_F(WorkspaceHistoryTest, MixedArrayAndScalarGuardPatchesAddressIndependentColumns)
{
    PreparedObjectHistory prepared;
    ASSERT_TRUE(prepare_arrays(1, {8, 4}, prepared, true)) << error;
    WorkspaceHistoryChanges first;
    ASSERT_TRUE(encode(prepared, first)) << error;
    const auto events = first.history[0].events;
    ASSERT_EQ(events.size(), 132u);
    EXPECT_EQ(integer(events, 64, 4), 1u);
    EXPECT_EQ(integer(events, 104, 4), 1u);
    EXPECT_EQ(integer(events, 116), 2u);
    EXPECT_EQ(integer(events, 124), 2u);
    ASSERT_TRUE(publish(prepared)) << error;
    ASSERT_TRUE(prepare_arrays(2, {9}, prepared, true)) << error;
    ASSERT_TRUE(publish(prepared)) << error;
    ASSERT_TRUE(compensate(3, 2, prepared)) << error;
    WorkspaceHistoryChanges undone;
    ASSERT_TRUE(encode(prepared, undone)) << error;
    ASSERT_EQ(undone.history.size(), 2u);
    auto rebased = events;
    rebased[116] = 4;
    rebased[124] = 4;
    EXPECT_EQ(undone.history[1].expected_events, events);
    EXPECT_EQ(undone.history[1].events, rebased);
    ASSERT_TRUE(publish(prepared)) << error;
    ASSERT_TRUE(compensate(4, 1, prepared)) << error;
    WorkspaceHistoryChanges older;
    ASSERT_TRUE(encode(prepared, older)) << error;
    EXPECT_EQ(older.history[0].expected_events, rebased);
    EXPECT_EQ(integer(older.history[0].events, 116), 5u);
    EXPECT_EQ(integer(older.history[0].events, 124), 5u);
    ASSERT_TRUE(publish(prepared)) << error;
}

TEST_F(WorkspaceHistoryTest, DependencyVersionTenGuardsCaptureRebaseAndRetire)
{
    const auto prepare_field = [&](int64_t sequence, std::string_view name, int32_t value, bool guarded, PreparedObjectHistory& prepared) {
        const auto selected = primitive(name);
        ObjectAssignmentBatch batch;
        if (!capture_object_assignments(kernel::runtime(), kernel::strings(), propsets, texts,
                primitive_grants, text_grants, primitive_versions, text_versions, {&selected, 1}, {}, batch, error)) { return false; }
        batch.propsets.desired.integers[0] = value;
        if (guarded) {
            const auto dependency = primitive("second");
            if (!capture_propset_dependencies(kernel::runtime(), propsets, primitive_grants, primitive_versions,
                    {&dependency, 1}, batch.dependencies, error)) { return false; }
        }
        return prepare_object_history_edits(kernel::runtime(), kernel::strings(), propsets, texts,
            primitive_grants, text_grants, primitive_versions, text_versions, history, {1, sequence}, batch, {}, prepared, error);
    };
    PreparedObjectHistory prepared;
    ASSERT_TRUE(prepare_field(1, "first", 10, true, prepared)) << error;
    WorkspaceHistoryChanges first;
    ASSERT_TRUE(encode(prepared, first)) << error;
    ASSERT_EQ(first.history.size(), 1u);
    const auto events = first.history[0].events;
    EXPECT_EQ(integer(events, 4, 2), 1u);
    ASSERT_EQ(events.size(), 132u);
    EXPECT_EQ(integer(events, 64, 4), 1u);
    EXPECT_EQ(integer(events, 108, 4), 1u);
    EXPECT_EQ(integer(events, 116), 2u);
    EXPECT_EQ(integer(events, 124), 1u);
    const auto& inverse = first.history[0].inverse;
    EXPECT_EQ(integer(inverse, 4, 2), 1u);
    EXPECT_EQ(integer(inverse, 56, 4), 1u);
    EXPECT_EQ(inverse.size(), 64u + first.encoded_operations.size() + 16u);
    EXPECT_EQ(inverse.substr(64, first.encoded_operations.size()), first.encoded_operations);
    EXPECT_EQ(integer(inverse, 64 + first.encoded_operations.size()), 1u);
    EXPECT_EQ(integer(inverse, 72 + first.encoded_operations.size()), 1u);
    ASSERT_EQ(first.operations.dependencies.fields.size(), 1u);
    EXPECT_EQ(first.operations.dependencies.elements, (std::vector<uint32_t>{0}));
    EXPECT_EQ(first.operations.dependencies.expected.integers, (std::vector<int32_t>{0}));
    ASSERT_TRUE(publish(prepared)) << error;
    ASSERT_TRUE(prepare_field(2, "second", 7, false, prepared)) << error;
    ASSERT_TRUE(publish(prepared)) << error;
    EXPECT_FALSE(compensate(3, 1, prepared));
    ASSERT_TRUE(compensate(3, 2, prepared)) << error;
    WorkspaceHistoryChanges undone;
    ASSERT_TRUE(encode(prepared, undone)) << error;
    ASSERT_EQ(undone.history.size(), 2u);
    EXPECT_EQ(undone.history[1].expected_events, events);
    auto rebased = events;
    rebased[124] = 3;
    EXPECT_EQ(undone.history[1].events, rebased);
    ASSERT_TRUE(publish(prepared)) << error;
    ASSERT_TRUE(compensate(4, 1, prepared)) << error;
    WorkspaceHistoryChanges older;
    ASSERT_TRUE(encode(prepared, older)) << error;
    EXPECT_EQ(older.history[0].expected_events, rebased);
    EXPECT_EQ(integer(older.history[0].events, 116), 3u);
    EXPECT_EQ(integer(older.history[0].events, 124), 3u);
    ASSERT_TRUE(publish(prepared)) << error;
    const ObjectHistoryReference selected{1, 1};
    std::vector<WorkspaceHistoryRetirement> retired;
    ASSERT_TRUE(prepare_workspace_history_retirements(history, {&selected, 1}, retired, error)) << error;
    ASSERT_EQ(retired.size(), 1u);
    EXPECT_EQ(retired[0].expected_events, older.history[0].events);
}

TEST_F(WorkspaceHistoryTest, RecordEnvelopesRetainAndRebaseExactGuards)
{
    record_grants = {primitive("records").target};
    const auto change = [&](int64_t sequence, int key, PreparedObjectHistory& prepared) {
        ObjectAssignmentBatch batch;
        batch.propsets.world = propsets.manifest().world;
        batch.propsets.generation = propsets.manifest().generation;
        if (!capture_propset_record_assignments(kernel::runtime(), propsets, record_grants,
                primitive_versions, record_grants, batch.records, error)) { return false; }
        auto& page = batch.records.fields[0].desired;
        page.total = page.count = 1;
        page.integers = {key};
        return prepare_object_history_edits(kernel::runtime(), kernel::strings(), propsets, texts,
            primitive_grants, text_grants, primitive_versions, text_versions, history, {1, sequence}, batch, {}, prepared,
            error, nullptr, {}, {}, {}, {}, nullptr, {}, {}, record_grants);
    };
    PreparedObjectHistory prepared;
    WorkspaceHistoryChanges first, second, undone, older;
    ASSERT_TRUE(change(1, 3, prepared)) << error;
    ASSERT_TRUE(encode(prepared, first)) << error;
    ASSERT_EQ(first.history.size(), 1);
    const auto& row = first.history[0];
    EXPECT_EQ(integer(row.events, 4, 2), 1u);
    EXPECT_EQ(integer(row.events, 112, 4), 1u);
    EXPECT_EQ(row.events.size(), 124u);
    EXPECT_EQ(integer(row.events, 116), 2u);
    EXPECT_EQ(integer(row.inverse, 4, 2), 1u);
    EXPECT_EQ(integer(row.inverse, 60, 4), 1u);
    EXPECT_EQ(row.inverse.substr(64, first.encoded_operations.size()), first.encoded_operations);
    EXPECT_EQ(integer(row.inverse, 64 + first.encoded_operations.size()), 1u);
    ASSERT_TRUE(publish(prepared));
    ASSERT_TRUE(change(2, 9, prepared)) << error;
    ASSERT_TRUE(encode(prepared, second)) << error;
    ASSERT_TRUE(publish(prepared));
    ASSERT_TRUE(compensate(3, 2, prepared)) << error;
    ASSERT_TRUE(encode(prepared, undone)) << error;
    ASSERT_EQ(undone.history.size(), 2);
    EXPECT_EQ(undone.history[0].expected_events, second.history[0].events);
    ASSERT_EQ(undone.operations.records.size(), 1u);
    EXPECT_EQ(undone.operations.records[0].expected.integers, std::vector<int32_t>{9});
    EXPECT_EQ(undone.operations.records[0].desired.integers, std::vector<int32_t>{3});
    EXPECT_EQ(undone.history[1].expected_events, row.events);
    EXPECT_EQ(integer(undone.history[1].events, 116), 4u);
    EXPECT_TRUE(undone.history[1].inverse.empty());
    ASSERT_TRUE(publish(prepared));
    ASSERT_TRUE(compensate(4, 1, prepared)) << error;
    ASSERT_TRUE(encode(prepared, older)) << error;
    ASSERT_EQ(older.history.size(), 1u);
    EXPECT_EQ(older.history[0].expected_events, undone.history[1].events);
    ASSERT_TRUE(publish(prepared));
    PropsetRecordAssignmentBatch current;
    ASSERT_TRUE(capture_propset_record_assignments(kernel::runtime(), propsets, record_grants,
        primitive_versions, record_grants, current, error))
        << error;
    ASSERT_EQ(current.fields.size(), 1u);
    EXPECT_TRUE(current.fields[0].expected.integers.empty());
    const ObjectHistoryReference reference{1, 1};
    std::vector<WorkspaceHistoryRetirement> retired;
    ASSERT_TRUE(prepare_workspace_history_retirements(history, {&reference, 1}, retired, error)) << error;
    ASSERT_EQ(retired.size(), 1);
    EXPECT_EQ(integer(retired[0].expected_events, 116), 5u);
    EXPECT_EQ(retired[0].expected_events, older.history[0].events);
}
