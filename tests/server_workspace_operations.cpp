#include "test_kernel_restore.hpp"

#include <nw/kernel/Kernel.hpp>
#include <nw/kernel/Strings.hpp>
#include <nw/objects/Item.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/serialization/component_propset_json.hpp>
#include <nw/server/workspace_files.hpp>
#include <nw/server/workspace_history.hpp>
#include <nw/server/workspace_memberships.hpp>
#include <nw/server/workspace_operations.hpp>
#include <nw/server/workspace_store.hpp>
#include <nw/smalls/PropsetPool.hpp>
#include <nw/smalls/runtime.hpp>

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <numeric>
#include <tuple>

namespace {
using namespace nw;
using namespace nw::server;
using namespace nw::smalls;
using Json = nlohmann::json;
namespace fs = std::filesystem;
constexpr std::string_view profile_name = "workspace_operations_test";
constexpr std::string_view schema_name = "workspace_operations_test.propsets.State";
constexpr std::string_view document_path = "shared/areas/one.caf.json";
constexpr std::string_view first_uuid = "12345678-1234-4234-8234-123456789abc";
constexpr std::string_view second_uuid = "22345678-1234-4234-8234-123456789abc";
bool normalize_test_archives(std::span<const Json> input, std::span<Json> output, std::string& error)
{
    for (size_t i = 0; i < input.size(); ++i) {
        const auto charge = input[i].find("legacy_charge");
        const auto comment = input[i].find("legacy_comment");
        if (charge == input[i].end() && comment == input[i].end()) { continue; }
        output[i] = input[i];
        if (charge != input[i].end()) {
            if (!charge->is_number_integer()) {
                error = "invalid legacy charge";
                return false;
            }
            output[i][std::string{schema_name}]["charge"] = *charge;
            output[i].erase("legacy_charge");
        }
        if (comment != input[i].end()) {
            if (!comment->is_string()) {
                error = "invalid legacy comment";
                return false;
            }
            output[i]["comments"] = *comment;
            output[i].erase("legacy_comment");
        }
    }
    return true;
}

constexpr auto combat_source = R"(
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

std::string schema_source(bool reordered)
{
    std::string result = "import core.types as T;\n[[value_type]] type Entry { key: int; weight: float; };\n[[propset(Item)]] type State { ";
    result += reordered
        ? "alternate: T.TextRef; cells: int[8]; enabled: bool; phase: float; charge: int; inscription: T.TextRef; alpha: int;"
        : "alpha: int; inscription: T.TextRef; charge: int; phase: float; enabled: bool; cells: int[8]; alternate: T.TextRef;";
    result += R"( history: array!(int); resources: array!(T.ResRef); records: array!(Entry); };
[[propset]] type Loose { value: int; };
[[transient, propset(Item)]] type Scratch { value: int; };
[[propset(Area)]] type AreaState { value: int; };
)";
    return result;
}

class WorkspaceOperations : public ::testing::Test {
protected:
    fs::path package = fs::path{"stdlib"} / std::string{profile_name};
    fs::path temporary, project;
    ConfigOptions prior_options;
    uint64_t world = 41, generation = 5;
    Area* area = nullptr;
    Item* first = nullptr;
    Item* second = nullptr;
    TypeID schema;
    PropsetBindings propsets;
    TextBindings texts;
    PropsetVersions primitive_versions;
    ObjectFieldVersions text_versions;
    std::vector<PropsetRequestedField> primitive_grants;
    std::vector<TextFieldSelection> text_grants;
    std::vector<WorkspaceDocumentIdentities> identities;
    std::string error;

    void write(const fs::path& path, std::string_view bytes)
    {
        fs::create_directories(path.parent_path());
        std::ofstream output{path, std::ios::binary};
        output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        ASSERT_TRUE(output.good());
    }
    void SetUp() override
    {
        nw::test::defer_game_services_restore();
        prior_options = kernel::config().options();
        kernel::services().shutdown();
        temporary = fs::temp_directory_path() / ("rollnw-operations-" + nw::server::detail::workspace_random_token());
        project = temporary / "project";
        fs::create_directories(package / "data_specs");
        write(package / "resources.json", "[]");
        write(package / "package.json", R"({"name":"workspace-operations-test","version":"1.0.0"})");
        write(package / "propsets.smalls", schema_source(false));
        write(package / "combat.smalls", combat_source);
        write(package / "profile.smalls", R"(
fn init(): bool { return true; }
fn object_instantiated(_obj: object) {}
fn match_qualifier(_obj: object, _type: int, _subtype: int, _match: int, _value: int): bool { return true; }
)");
        ConfigOptions options;
        options.profile = std::string{profile_name};
        options.include_install = options.include_user = false;
        kernel::config().initialize(std::move(options));
        kernel::config().set_init_module("");
        ASSERT_NO_THROW(kernel::services().start());
        configure();
        area = kernel::objects().make<Area>();
        ASSERT_NE(area, nullptr);
        area->resref = Resref{"operations_area"};
        area->name.add(LanguageID::english, "Area name");
        first = kernel::objects().make<Item>();
        second = kernel::objects().make<Item>();
        ASSERT_NE(first, nullptr);
        ASSERT_NE(second, nullptr);
        area->items = {first, second};
        first->resref = Resref{"first"};
        second->resref = Resref{"second"};
        first->uuid = *uuids::uuid::from_string(first_uuid);
        second->uuid = *uuids::uuid::from_string(second_uuid);
        for (auto* item : area->items) {
            item->name.add(LanguageID::english, "Item name");
            write_field(item->handle(), "charge", Value::make_int(7));
            write_field(item->handle(), "phase", Value::make_float(1.25f));
            write_field(item->handle(), "enabled", Value::make_bool(false));
            LocString source{1000};
            source.add(LanguageID::english, "Inscription");
            source.add(LanguageID::french, "");
            const auto ref = kernel::strings().make_text_ref(source);
            write_field(item->handle(), "inscription", smalls::detail::make_value(&kernel::runtime(), ref));
            write_field(item->handle(), "alternate", smalls::detail::make_value(&kernel::runtime(), ref));
        }
        bind_identities();
    }
    void TearDown() override
    {
        identities.clear();
        kernel::services().shutdown();
        fs::remove_all(package);
        fs::remove_all(temporary);
        kernel::config().initialize(prior_options);
    }
    void configure(bool shifted = false, std::string_view text_destination = "inscription", bool assign_charge = true)
    {
        auto& runtime = kernel::runtime();
        schema = runtime.type_id(schema_name, false);
        ASSERT_NE(schema, invalid_type_id);
        ASSERT_EQ(runtime.type_id("nwn1.propsets.CreatureStats", false), invalid_type_id);
        PropsetViewDefinition view{"state", {}};
        std::vector<PropsetAssignmentDefinition> assignments;
        for (const auto name : {"charge", "phase", "enabled", "cells", "history", "resources"}) {
            view.fields.push_back({std::string{schema_name}, name});
            if (assign_charge || std::string_view{name} != "charge") { assignments.push_back({std::string{schema_name}, name}); }
        }
        assignments.push_back({std::string{schema_name}, "records"});
        if (shifted) {
            view.fields.push_back({std::string{schema_name}, "alpha"});
            assignments.push_back({std::string{schema_name}, "alpha"});
        }
        for (const auto suffix : {"Loose", "Scratch", "AreaState"}) {
            const auto name = std::string{profile_name} + ".propsets." + suffix;
            view.fields.push_back({name, "value"});
            assignments.push_back({name, "value"});
        }
        PropsetViewBindings compiled;
        ASSERT_TRUE(declare_propset_views(runtime, world, generation, {&view, 1}, compiled, error, {}, assignments)) << error;
        propsets = compiled.fields();
        const std::array declarations{
            TextAssignmentDefinition{"inscription", ObjectTextStorage::propset_text_ref, std::string{schema_name}, std::string{text_destination}},
            TextAssignmentDefinition{"label", ObjectTextStorage::object_name},
            TextAssignmentDefinition{"area", ObjectTextStorage::area_name},
            TextAssignmentDefinition{"tag", ObjectTextStorage::object_tag},
            TextAssignmentDefinition{"comment", ObjectTextStorage::object_comment}};
        ASSERT_TRUE(declare_text_assignments(runtime, world, generation, declarations, texts, error)) << error;
        ASSERT_TRUE(bind_propset_versions(runtime, propsets, {}, primitive_versions, error)) << error;
        ASSERT_TRUE(bind_object_field_versions(runtime, texts, {}, text_versions, error)) << error;
    }
    void write_field(ObjectHandle owner, std::string_view name, const Value& value)
    {
        auto& runtime = kernel::runtime();
        const auto* definition = runtime.get_struct_def(schema);
        ASSERT_TRUE(runtime.write_struct_value_field(runtime.find_propset_ref(schema, owner), definition, definition->field_index(name), value));
    }
    Json snapshot() const
    {
        Json result;
        serialize(area, result);
        return result;
    }
    void bind_identities()
    {
        const auto bytes = snapshot().dump();
        const WorkspaceIdentitySource input{{area->handle(), 1, SerializationProfile::instance}, document_path, bytes};
        PreparedWorkspaceIdentities prepared;
        ASSERT_TRUE(prepare_workspace_identities(kernel::objects(), world, {&input, 1}, prepared, error)) << error;
        ASSERT_TRUE(prepared.changes().empty());
        identities.resize(1);
        ASSERT_TRUE(publish_workspace_identities(kernel::objects(), world, std::move(prepared), identities));
    }
    PropsetRequestedField primitive(std::string_view name, ObjectHandle owner = ObjectHandle{}, uint32_t count = 1, std::string_view type = schema_name) const
    {
        const auto& schemas = propsets.manifest().schemas;
        const auto found = std::ranges::find(schemas, type, &PropsetSchema::name);
        EXPECT_NE(found, schemas.end());
        if (found == schemas.end()) { return {{ObjectHandle{}, 0, 0}, 0, 1}; }
        const auto field = std::ranges::find(found->fields, name, &PropsetSchemaField::name);
        EXPECT_NE(field, found->fields.end());
        return {{owner.id == object_invalid ? first->handle() : owner, uint32_t(found - schemas.begin() + 1), uint32_t(field - found->fields.begin() + 1)}, 0, count};
    }
    TextFieldSelection text(std::string_view name, ObjectHandle owner = ObjectHandle{}, LanguageID language = LanguageID::english, bool feminine = false, bool strref = false) const
    {
        const auto fields = texts.fields();
        const auto found = std::ranges::find(fields, name, &TextFieldDescription::name);
        EXPECT_NE(found, fields.end());
        return {owner.id == object_invalid ? first->handle() : owner, uint32_t(found - fields.begin() + 1), strref ? UINT32_MAX : Language::to_runtime_id(language, feminine)};
    }
    ObjectAssignmentBatch capture(std::span<const PropsetRequestedField> primitives, std::span<const TextFieldSelection> selected)
    {
        primitive_grants.assign(primitives.begin(), primitives.end());
        text_grants.assign(selected.begin(), selected.end());
        std::ranges::sort(primitive_grants, {}, [](const auto& row) { return std::tie(row.target, row.first); });
        std::ranges::sort(text_grants);
        ObjectAssignmentBatch result;
        EXPECT_TRUE(capture_object_assignments(kernel::runtime(), kernel::strings(), propsets, texts, primitive_grants, text_grants,
            primitive_versions, text_versions, primitives, selected, result, error))
            << error;
        return result;
    }
    bool prepare(const ObjectAssignmentBatch& input, PreparedObjectAssignments& output)
    {
        return prepare_object_assignments(kernel::runtime(), kernel::strings(), propsets, texts, primitive_grants, text_grants,
            primitive_versions, text_versions, input, output, error);
    }
    bool publish(PreparedObjectAssignments& prepared)
    {
        ObjectAssignmentEffects effects;
        return publish_object_assignments(kernel::runtime(), kernel::strings(), primitive_versions, text_versions, std::move(prepared), effects);
    }
    WorkspaceObjectOperations operations(const PreparedObjectAssignments& prepared)
    {
        WorkspaceObjectOperations result;
        EXPECT_TRUE(capture_workspace_operations(kernel::runtime(), propsets, texts, identities, prepared.effects(), result, error)) << error;
        return result;
    }
    WorkspaceObjectOperations mixed(PreparedObjectAssignments& prepared)
    {
        const std::array primitives{primitive("charge"), primitive("phase"), primitive("enabled"), primitive("cells", ObjectHandle{}, 8)};
        const std::array selected{text("inscription"), text("inscription", ObjectHandle{}, LanguageID::french), text("inscription", ObjectHandle{}, LanguageID::french, true),
            text("inscription", ObjectHandle{}, LanguageID::english, false, true), text("label"), text("area", area->handle())};
        auto batch = capture(primitives, selected);
        batch.propsets.desired.integers[0] = INT32_MIN;
        batch.propsets.desired.integers[2] = INT32_MAX; // Cell 1; selected gaps stay zero.
        batch.propsets.desired.integers[7] = -27;       // Cell 6.
        batch.propsets.desired.reals[0] = -0.0f;
        batch.propsets.desired.booleans[0] = 1;
        batch.localized[0].desired = "Écriture 日本語";
        batch.localized[1].desired_present = false;
        batch.localized[1].desired.clear();
        batch.localized[2].desired_present = true;
        batch.localized[2].desired.clear();
        batch.localized[3].desired = "Renamed item";
        batch.localized[4].desired = "Renamed area";
        batch.strrefs[0].desired = UINT32_MAX - 1;
        EXPECT_TRUE(prepare(batch, prepared)) << error;
        return operations(prepared);
    }
    bool replay(const WorkspaceObjectOperations& input, PreparedObjectAssignments& output, std::span<const std::string> paths = {})
    {
        const std::array default_paths{std::string{document_path}};
        return prepare_workspace_operations(kernel::runtime(), kernel::strings(), propsets, texts, identities,
            primitive_versions, text_versions, input, paths.empty() ? std::span<const std::string>{default_paths} : paths, output, error);
    }
    std::string encode(const WorkspaceObjectOperations& input)
    {
        std::string result;
        EXPECT_TRUE(encode_workspace_operations({&input, 1}, {&result, 1}, error)) << error;
        return result;
    }
    WorkspaceObjectOperations decode(std::string_view input)
    {
        WorkspaceObjectOperations result;
        EXPECT_TRUE(decode_workspace_operations({&input, 1}, {&result, 1}, error)) << error;
        return result;
    }
    void start_store(WorkspaceStore& store, std::string_view source, WorkspaceStream& stream)
    {
        write(project / "rollnw.json", R"({"format":"rollnw.module","version":1,"module":"shared/module.ifo.json","roots":{"shared":"shared"}})");
        write(project / "shared/module.ifo.json", R"({"$type":"IFO","name":"operations"})");
        write(project / fs::path{document_path}, source);
        ASSERT_TRUE(store.create(project, error)) << error;
        const auto now = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
        const WorkspaceStreamGrant grant{"test-author", now};
        ASSERT_TRUE(store.create_streams({&grant, 1}, {&stream, 1}, error)) << error;
    }
    void restart(Json checkpoint, bool reorder_objects = false, bool reorder_fields = true)
    {
        identities.clear();
        primitive_versions = {};
        text_versions = {};
        kernel::services().shutdown();
        write(package / "propsets.smalls", schema_source(reorder_fields));
        ++world;
        ++generation;
        ASSERT_NO_THROW(kernel::services().start());
        configure(reorder_fields);
        for (int i = 0; i < 3; ++i) {
            ASSERT_NE(kernel::objects().make<Item>(), nullptr);
            ASSERT_NE(kernel::objects().make<Area>(), nullptr);
        }
        if (reorder_objects) { std::ranges::reverse(checkpoint["items"]); }
        area = kernel::objects().make<Area>();
        ASSERT_NE(area, nullptr);
        ASSERT_TRUE(deserialize(area, checkpoint));
        first = second = nullptr;
        for (auto* item : area->items) {
            if (item->uuid == *uuids::uuid::from_string(first_uuid)) { first = item; }
            if (item->uuid == *uuids::uuid::from_string(second_uuid)) { second = item; }
        }
        ASSERT_NE(first, nullptr);
        ASSERT_NE(second, nullptr);
        bind_identities();
    }
    float phase() const
    {
        auto& runtime = kernel::runtime();
        const auto ref = runtime.find_propset_ref(schema, first->handle());
        const auto* definition = runtime.get_struct_def(schema);
        float result = 0;
        std::memcpy(&result, ref.data.propset_ptr + sizeof(PropsetHeader) + definition->fields[definition->field_index("phase")].offset, sizeof(result));
        return result;
    }
    LocString inscription() const
    {
        auto& runtime = kernel::runtime();
        const auto ref = runtime.find_propset_ref(schema, first->handle());
        const auto* definition = runtime.get_struct_def(schema);
        TextRef result;
        std::memcpy(&result, ref.data.propset_ptr + sizeof(PropsetHeader) + definition->fields[definition->field_index("inscription")].offset, sizeof(result));
        return kernel::strings().to_locstring(result);
    }
};

TEST_F(WorkspaceOperations, MembershipHistoryCommitsBeforeNativePublicationAndRestoresRetainedHandle)
{
    const auto original = snapshot();
    const auto source = original.dump();
    const auto handle = first->handle();
    WorkspaceStore store;
    WorkspaceStream stream;
    start_store(store, source, stream);
    ObjectHistory history;
    std::vector<ObjectHistoryReference> expired;
    ASSERT_TRUE(bind_object_history(propsets, texts, history, expired, error)) << error;
    const ObjectHistoryStreamRegistration registration{stream.number, 0};
    ASSERT_TRUE(register_object_history_streams(history, {&registration, 1}, error)) << error;
    WorkspaceCheckpointSources sources;
    const WorkspaceIdentitySource identity{{area->handle(), 1, SerializationProfile::instance}, document_path, source};
    ASSERT_TRUE(prepare_workspace_checkpoint_sources(kernel::objects(), world, {&identity, 1}, identities, sources, error)) << error;
    std::vector<WorkspaceAreaMemberArchive> archives;
    ASSERT_TRUE(capture_workspace_area_members(kernel::objects(), world, sources, {&handle, 1}, archives, error)) << error;
    const WorkspaceAreaMemberGrant grant{area->handle(), handle};
    PreparedWorkspaceAreaRemovals removal;
    ASSERT_TRUE(prepare_workspace_area_removals(kernel::objects(), world, sources, {&grant, 1}, archives, removal, error)) << error;
    ASSERT_EQ(removal.retained.size(), 1u);
    ObjectMembershipEffects effects;
    effects.members.push_back({area->handle(), handle, archives[0].index, true, archives[0].bytes});
    effects.collections.push_back({area->handle(), ObjectType::item, archives[0].membership_revision, archives[0].membership_revision + 1});
    // Retain the full candidate identity set for restoration, including detached descendants.
    const std::vector<WorkspaceObjectIdentity> objects(identities[0].objects().begin(), identities[0].objects().end());
    const WorkspaceMembershipCheckpointBindings binding{objects};
    WorkspaceMembershipRetention retention;
    std::vector<std::string> records;
    std::string final_events;
    for (int64_t sequence = 1; sequence <= 2; ++sequence) {
        const ObjectHistorySelection selection{{stream.number, 1}, 1, ObjectHistoryPhase::applied};
        PreparedObjectHistory native;
        ASSERT_TRUE(prepare_object_history_memberships(propsets, texts, history, {stream.number, sequence},
            sequence == 1 ? effects : ObjectMembershipEffects{}, {}, native, error, sequence == 1 ? nullptr : &selection))
            << error;
        WorkspaceHistoryChanges durable;
        ASSERT_TRUE(prepare_workspace_history(kernel::runtime(), propsets, texts, identities, history, native, durable, error)) << error;
        PreparedWorkspaceCheckpointUpdates updated;
        ASSERT_TRUE(prepare_workspace_membership_checkpoints(kernel::runtime(), kernel::strings(), identities,
            durable.operations, {&binding, 1}, sources, updated, error))
            << error;
        auto retained = removal.retained;
        for (auto& row : retained) {
            row.attached = sequence == 2;
        }
        const WorkspaceSubtreeReference reference{{stream.number, 1}, handle};
        PreparedWorkspaceMembershipRetention next;
        ASSERT_TRUE(prepare_workspace_membership_retentions(kernel::objects(), retention, retained,
            sequence == 1 ? std::span{&reference, 1} : std::span<const WorkspaceSubtreeReference>{}, {},
            native.history_bytes_after(), next, error))
            << error;
        WorkspaceOperationCommit request;
        request.request = {store.token(), stream.number, sequence, nw::server::detail::workspace_digest(durable.encoded_operations)};
        request.documents.assign(updated.documents().begin(), updated.documents().end());
        request.operations = durable.encoded_operations;
        request.history = durable.history;
        WorkspaceOutcome outcome;
        ASSERT_TRUE(store.commit_operations({&request, 1}, {&outcome, 1}, error)) << error;
        ASSERT_EQ(outcome.status, WorkspaceOutcomeStatus::committed);
        // Durable acceptance does not itself mutate native ownership or identities.
        EXPECT_EQ(area->items.size(), sequence == 1 ? 2u : 1u);
        EXPECT_EQ(identities[0].objects().size(), sequence == 1 ? 2u : 1u);
        WorkspaceOutcome duplicate;
        ASSERT_TRUE(store.commit_operations({&request, 1}, {&duplicate, 1}, error)) << error;
        EXPECT_EQ(duplicate.status, WorkspaceOutcomeStatus::committed);
        EXPECT_EQ(store.commit_sequence(), sequence);
        ObjectHistoryReceipt receipt;
        ASSERT_TRUE(publish_object_history_edits(kernel::runtime(), kernel::strings(), primitive_versions,
            text_versions, history, std::move(native), receipt));
        ASSERT_TRUE(publish_workspace_checkpoint_updates(sources, std::move(updated)));
        ASSERT_TRUE(publish_workspace_membership_retentions(retention, std::move(next), error)) << error;
        EXPECT_TRUE(kernel::objects().valid(handle));
        EXPECT_EQ(area->items.size(), sequence == 1 ? 1u : 2u);
        EXPECT_EQ(identities[0].objects().size(), sequence == 1 ? 1u : 2u);
        records.push_back(request.operations);
        final_events = request.history[0].events;
    }
    EXPECT_EQ(area->items[0]->handle(), handle);
    EXPECT_EQ(snapshot(), original);
    ASSERT_TRUE(release_workspace_membership_retentions(kernel::objects(), retention, error)) << error;
    EXPECT_TRUE(kernel::objects().valid(handle)); // Attached roots remain Area-owned.
    store.close();
    ASSERT_TRUE(store.open_for_recovery(project, error)) << error;
    std::vector<WorkspaceRecoveryRecord> recovered;
    ASSERT_TRUE(store.read_recovery_records(0, 16, recovered, error)) << error;
    ASSERT_EQ(recovered.size(), 2u);
    for (size_t i = 0; i < records.size(); ++i) {
        EXPECT_EQ(recovered[i].operations, records[i]);
    }
    ASSERT_TRUE(store.complete_recovery(recovered.back().commit, error)) << error;
    const WorkspaceHistoryRetirement retirement{stream.number, 1, final_events};
    ASSERT_TRUE(store.retire_history_entries({&retirement, 1}, error)) << error;
}

TEST_F(WorkspaceOperations, VariableHistoryAndOperationCommitTogetherAndSurviveStoreReopen)
{
    const auto original = snapshot();
    const auto source = original.dump();
    WorkspaceStore store;
    WorkspaceStream stream;
    start_store(store, source, stream);
    ObjectHistory history;
    std::vector<ObjectHistoryReference> expired;
    ASSERT_TRUE(bind_object_history(propsets, texts, history, expired, error)) << error;
    const ObjectHistoryStreamRegistration registration{stream.number, 0};
    ASSERT_TRUE(register_object_history_streams(history, {&registration, 1}, error)) << error;
    const ScalarVariableTarget target{first->handle(), "durable", ScalarVariableType::integer};
    ObjectAssignmentBatch batch;
    ASSERT_TRUE(capture_object_assignments(kernel::runtime(), kernel::strings(), propsets, texts, {}, {},
        primitive_versions, text_versions, {}, {}, batch, error, {}, {}, {}, {}, {&target, 1}, {&target, 1}))
        << error;
    batch.variables[0].values.desired_present = true;
    batch.variables[0].values.desired.integer = 73;
    PreparedObjectHistory prepared;
    ASSERT_TRUE(prepare_object_history_edits(kernel::runtime(), kernel::strings(), propsets, texts, {}, {},
        primitive_versions, text_versions, history, {stream.number, 1}, batch, {}, prepared, error, nullptr, {}, {}, {&target, 1}))
        << error;
    WorkspaceHistoryChanges durable;
    ASSERT_TRUE(prepare_workspace_history(kernel::runtime(), propsets, texts, identities, history, prepared, durable, error)) << error;
    WorkspaceOperationCommit request;
    request.request = {store.token(), stream.number, 1, nw::server::detail::workspace_digest(durable.encoded_operations)};
    request.documents.push_back({std::string{document_path}, nw::server::detail::workspace_digest(source), workspace_document_limit});
    request.operations = durable.encoded_operations;
    request.history = durable.history;
    WorkspaceOutcome outcome;
    ASSERT_TRUE(store.commit_operations({&request, 1}, {&outcome, 1}, error)) << error;
    ASSERT_EQ(outcome.status, WorkspaceOutcomeStatus::committed);
    EXPECT_EQ(snapshot(), original);
    prepared = {}; // Simulate loss before native publication.
    store.close();
    restart(original);
    ASSERT_TRUE(store.open_for_recovery(project, error)) << error;
    std::vector<WorkspaceRecoveryRecord> records;
    ASSERT_TRUE(store.read_recovery_records(0, 16, records, error)) << error;
    ASSERT_EQ(records.size(), 1u);
    EXPECT_EQ(records[0].operations, request.operations);
    PreparedObjectAssignments replayed;
    ASSERT_TRUE(replay(decode(records[0].operations), replayed, records[0].paths)) << error;
    ASSERT_TRUE(publish(replayed));
    EXPECT_EQ(kernel::objects().components().find_locals(first->handle())->get_int("durable"), 73);
    ASSERT_TRUE(store.complete_recovery(records[0].commit, error)) << error;
    WorkspaceHistoryRetirement retirement{stream.number, 1, durable.history[0].events};
    auto wrong = retirement;
    wrong.expected_events += "wrong";
    EXPECT_FALSE(store.retire_history_entries({&wrong, 1}, error));
    ASSERT_TRUE(store.retire_history_entries({&retirement, 1}, error)) << error;
}

TEST_F(WorkspaceOperations, VariableRecordsResolveNestedOwnersAfterRestartAndRejectDuplicateReplay)
{
    auto* locals = kernel::objects().components().get_or_create_locals(first->handle());
    ASSERT_NE(locals, nullptr);
    locals->set_int("shared", 7);
    locals->set_string("shared", "preserved");
    const auto original = snapshot();
    const ScalarVariableTarget target{first->handle(), "shared", ScalarVariableType::integer};
    ObjectAssignmentBatch batch;
    ASSERT_TRUE(capture_object_assignments(kernel::runtime(), kernel::strings(), propsets, texts, {}, {},
        primitive_versions, text_versions, {}, {}, batch, error, {}, {}, {}, {}, {&target, 1}, {&target, 1}))
        << error;
    batch.variables[0].values.desired.integer = 23;
    PreparedObjectAssignments prepared;
    ASSERT_TRUE(prepare_object_assignments(kernel::runtime(), kernel::strings(), propsets, texts, {}, {},
        primitive_versions, text_versions, batch, prepared, error, nullptr, {}, {}, {&target, 1}))
        << error;
    const auto record = decode(encode(operations(prepared)));
    prepared = {};
    const auto prior_owner = first->handle();
    restart(original, true);
    ASSERT_NE(first->handle(), prior_owner);
    ASSERT_TRUE(replay(record, prepared)) << error;
    ASSERT_TRUE(publish(prepared));
    const auto* restored = kernel::objects().components().find_locals(first->handle());
    ASSERT_NE(restored, nullptr);
    EXPECT_EQ(restored->get_int("shared"), 23);
    EXPECT_EQ(restored->get_string("shared"), "preserved");
    const auto after = snapshot();
    EXPECT_FALSE(replay(record, prepared));
    EXPECT_EQ(snapshot(), after);
}

TEST_F(WorkspaceOperations, ArraysReplayWithMixedFieldsAcrossRestartAndRejectDuplicateReplay)
{
    auto& runtime = kernel::runtime();
    const auto* definition = runtime.get_struct_def(schema);
    const std::array values{Value::make_int(3), Value::make_int(5)};
    ASSERT_TRUE(runtime.replace_propset_component_array(runtime.find_propset_ref(schema, first->handle()), definition->field_index("history"), values));
    const auto original = snapshot();
    const auto old_handle = first->handle();
    PreparedObjectAssignments prepared;
    ObjectAssignmentEffects effects;
    auto record = mixed(prepared);
    prepared = {};
    const auto found = std::ranges::find(record.owners, first->uuid, &WorkspaceObjectTarget::uuid);
    ASSERT_NE(found, record.owners.end());
    const auto owner_index = static_cast<uint32_t>(found - record.owners.begin());
    const auto descriptor_index = static_cast<uint32_t>(record.primitive_fields.size());
    record.primitive_fields.push_back({std::string{schema_name}, ObjectType::item,
        {"history", PropsetPrimitive::integer, PropsetFieldShape::dynamic_array, 0, 65536, {{PropsetTypeKind::primitive, "int"}}}});
    record.arrays = {{owner_index, descriptor_index, 2, 3}};
    record.array_before.integers = {3, 5};
    record.array_after.integers = {7, 11, 13};
    record = decode(encode(record));
    restart(original, true, true);
    ASSERT_NE(first->handle(), old_handle);
    ASSERT_TRUE(replay(record, prepared)) << error;
    auto invalid = record;
    invalid.array_before.integers[1] = 99;
    EXPECT_FALSE(replay(invalid, prepared));
    EXPECT_TRUE(prepared.ready());
    ASSERT_TRUE(publish_object_assignments(kernel::runtime(), kernel::strings(), primitive_versions, text_versions, std::move(prepared), effects));
    ASSERT_EQ(effects.arrays.fields.size(), 1u);
    EXPECT_EQ(effects.arrays.fields[0].target.owner, first->handle());
    EXPECT_EQ(effects.arrays.expected.integers, record.array_before.integers);
    EXPECT_EQ(effects.arrays.desired.integers, record.array_after.integers);
    EXPECT_FALSE(effects.propsets.fields.empty());
    EXPECT_FALSE(effects.localized.empty());
    const auto after = snapshot();
    const auto child = std::ranges::find_if(after.at("items"), [&](const Json& item) {
        return item.at("object").at("uuid").get_ref<const std::string&>() == first_uuid;
    });
    ASSERT_NE(child, after.at("items").end());
    EXPECT_EQ(child->at(std::string{schema_name}).at("history"), Json::array({7, 11, 13}));
    EXPECT_FALSE(replay(record, prepared));
    EXPECT_EQ(snapshot(), after);
}

TEST_F(WorkspaceOperations, ArrayOnlyReplaySupportsEmptyGrowthAndShrink)
{
    WorkspaceObjectOperations record;
    record.profile = std::string{profile_name};
    record.owners = {{std::string{document_path}, first->uuid, ObjectType::item}};
    record.primitive_fields = {{std::string{schema_name}, ObjectType::item,
        {"history", PropsetPrimitive::integer, PropsetFieldShape::dynamic_array, 0, 65536, {{PropsetTypeKind::primitive, "int"}}}}};
    record.arrays = {{0, 0, 0, 3}};
    record.array_after.integers = {2, 4, 6};
    PreparedObjectAssignments prepared;
    ObjectAssignmentEffects effects;
    const auto original = snapshot();
    ASSERT_TRUE(replay(record, prepared)) << error;
    const auto captured = operations(prepared);
    EXPECT_EQ(captured, record);
    record = decode(encode(captured));
    prepared = {};
    restart(original, true, true);
    ASSERT_TRUE(replay(record, prepared)) << error;
    ASSERT_TRUE(publish_object_assignments(kernel::runtime(), kernel::strings(), primitive_versions, text_versions, std::move(prepared), effects));
    EXPECT_EQ(effects.arrays.fields[0].version, 1u);
    record.array_before = record.array_after;
    record.array_after.integers = {9};
    record.arrays[0].before_count = 3;
    record.arrays[0].after_count = 1;
    ASSERT_TRUE(replay(record, prepared)) << error;
    ASSERT_TRUE(publish_object_assignments(kernel::runtime(), kernel::strings(), primitive_versions, text_versions, std::move(prepared), effects));
    EXPECT_EQ(effects.arrays.fields[0].version, 2u);
    record.array_before = record.array_after;
    record.array_after = {};
    record.arrays[0].before_count = 1;
    record.arrays[0].after_count = 0;
    ASSERT_TRUE(replay(record, prepared)) << error;
    ASSERT_TRUE(publish_object_assignments(kernel::runtime(), kernel::strings(), primitive_versions, text_versions, std::move(prepared), effects));
    EXPECT_EQ(effects.arrays.fields[0].version, 3u);
    EXPECT_TRUE(effects.arrays.desired.integers.empty());
    EXPECT_FALSE(replay(record, prepared));
}

TEST_F(WorkspaceOperations, ArrayWireRoundTripsTypedLengthsAndPreservesOlderEncoding)
{
    PreparedObjectAssignments prepared;
    auto input = mixed(prepared);
    prepared = {};
    const auto legacy = input;
    const auto old_wire = encode(legacy);
    const auto first_descriptor = static_cast<uint32_t>(input.primitive_fields.size());
    for (const auto primitive : {smalls::PropsetPrimitive::integer, smalls::PropsetPrimitive::real, smalls::PropsetPrimitive::boolean}) {
        const auto name = primitive == smalls::PropsetPrimitive::integer ? "int" : primitive == smalls::PropsetPrimitive::real ? "float"
                                                                                                                               : "bool";
        input.primitive_fields.push_back({std::string{schema_name}, ObjectType::item,
            {std::string{"array_"} + name, primitive, smalls::PropsetFieldShape::dynamic_array, 0, 65536, {{PropsetTypeKind::primitive, name}}}});
    }
    input.arrays = {{0, first_descriptor, 0, 3}, {0, first_descriptor + 1, 1, 1}, {0, first_descriptor + 2, 2, 0}};
    input.array_after.integers = {3, -7, 3}; // Generic arrays preserve order and duplicates.
    input.array_before.reals = {-0.0f};
    input.array_after.reals = {0.0f};
    input.array_before.booleans = {1, 0};
    const auto wire = encode(input);
    ASSERT_GT(wire.size(), 6u);
    EXPECT_EQ(static_cast<uint8_t>(wire[4]), 1u);
    const std::string_view bytes{wire};
    WorkspaceObjectOperations output;
    ASSERT_TRUE(decode_workspace_operations({&bytes, 1}, {&output, 1}, error)) << error;
    EXPECT_EQ(output, input);
    EXPECT_EQ(std::bit_cast<uint32_t>(output.array_before.reals[0]), std::bit_cast<uint32_t>(-0.0f));
    EXPECT_EQ(encode(output), wire);
    output.arrays.clear();
    output.array_before = {};
    output.array_after = {};
    output.primitive_fields.resize(first_descriptor);
    EXPECT_EQ(encode(output), old_wire);
    EXPECT_FALSE(replay(input, prepared));
    EXPECT_NE(error.find("Workspace primitive field description changed"), std::string::npos);
    EXPECT_FALSE(prepared.ready());
    output = input;
    for (size_t length = 0; length < wire.size(); ++length) {
        const std::string_view truncated{wire.data(), length};
        EXPECT_FALSE(decode_workspace_operations({&truncated, 1}, {&output, 1}, error)) << length;
        EXPECT_EQ(output, input);
    }
}

TEST_F(WorkspaceOperations, ResourceArraysRecoverByUuidAndCheckpointExactNativeJson)
{
    const auto original = snapshot();
    const auto source = original.dump();
    const auto old_handle = first->handle();
    WorkspaceObjectOperations record;
    record.profile = std::string{profile_name};
    record.owners = {{std::string{document_path}, first->uuid, ObjectType::item}};
    record.primitive_fields = {{std::string{schema_name}, ObjectType::item,
        {"resources", PropsetPrimitive::resref, PropsetFieldShape::dynamic_array, 0, 65536, {{PropsetTypeKind::primitive, "core.types.ResRef"}}}}};
    record.arrays = {{0, 0, 0, 3}};
    record.array_after.resources = {"wind", "bell", "wind"};
    PreparedObjectAssignments prepared;
    ASSERT_TRUE(replay(record, prepared)) << error;
    EXPECT_EQ(operations(prepared), record);
    const auto wire = encode(record);
    ASSERT_GT(wire.size(), 8u);
    EXPECT_EQ(uint8_t(wire[4]), 1);
    EXPECT_EQ(decode(wire), record);
    for (size_t size = 0; size < wire.size(); ++size) {
        const auto truncated = std::string_view{wire}.substr(0, size);
        auto preserved = record;
        EXPECT_FALSE(decode_workspace_operations({&truncated, 1}, {&preserved, 1}, error));
        EXPECT_EQ(preserved, record);
    }
    auto old = wire;
    old[4] = 2;
    const std::string_view downgraded{old};
    auto preserved = record;
    EXPECT_FALSE(decode_workspace_operations({&downgraded, 1}, {&preserved, 1}, error));
    EXPECT_EQ(preserved, record);
    for (const auto& text : {std::string("WIND"), std::string("a\0b", 3), std::string(1, char(0xff)), std::string(Resref::maximum_size + 1, 'x')}) {
        auto malformed = record;
        malformed.array_after.resources[0] = text;
        std::string output = "untouched";
        EXPECT_FALSE(encode_workspace_operations({&malformed, 1}, {&output, 1}, error));
        EXPECT_EQ(output, "untouched");
    }
    const auto first_reference = wire.find("wind");
    ASSERT_NE(first_reference, std::string::npos);
    ASSERT_GE(first_reference, 8u);
    // Replace the final desired-reference column with a bounded-wire but
    // over-budget owned string column. Decode must reject before row validation.
    auto oversized = wire.substr(0, first_reference - 8);
    const auto append32 = [&](uint32_t value) {
        for (unsigned byte = 0; byte < 4; ++byte) {
            oversized.push_back(char((value >> (byte * 8)) & 255));
        }
    };
    append32(300);
    for (size_t i = 0; i < 300; ++i) {
        append32(Resref::maximum_size);
        oversized.append(Resref::maximum_size, 'x');
    }
    const std::string_view too_large{oversized};
    EXPECT_FALSE(decode_workspace_operations({&too_large, 1}, {&preserved, 1}, error));
    EXPECT_NE(error.find("storage limit"), std::string::npos);
    EXPECT_EQ(preserved, record);
    WorkspaceStore store;
    WorkspaceStream stream;
    start_store(store, source, stream);
    WorkspaceOperationCommit commit;
    commit.request = {store.token(), stream.number, 1, nw::server::detail::workspace_digest(wire)};
    commit.documents = {{std::string{document_path}, nw::server::detail::workspace_digest(source), workspace_document_limit}};
    commit.operations = wire;
    WorkspaceOutcome outcome;
    ASSERT_TRUE(store.commit_operations({&commit, 1}, {&outcome, 1}, error)) << error;
    ASSERT_EQ(outcome.status, WorkspaceOutcomeStatus::committed);
    EXPECT_EQ(snapshot(), original);
    prepared = {};
    store.close();
    restart(original, false, true);
    ASSERT_NE(first->handle(), old_handle);
    ASSERT_TRUE(store.open_for_recovery(project, error)) << error;
    std::vector<WorkspaceRecoveryRecord> records;
    ASSERT_TRUE(store.read_recovery_records(0, 16, records, error)) << error;
    ASSERT_EQ(records.size(), 1u);
    const auto restored = decode(records[0].operations);
    WorkspaceCheckpointSources sources;
    const WorkspaceIdentitySource identity{{area->handle(), 1, SerializationProfile::instance}, document_path, source};
    ASSERT_TRUE(prepare_workspace_checkpoint_sources(kernel::objects(), world, {&identity, 1}, identities, sources, error)) << error;
    ASSERT_TRUE(replay(restored, prepared, records[0].paths)) << error;
    PreparedWorkspaceCheckpointUpdates updates;
    ASSERT_TRUE(prepare_workspace_checkpoint_updates(kernel::runtime(), kernel::strings(), identities, restored, sources, updates, error)) << error;
    ASSERT_TRUE(publish(prepared));
    ASSERT_TRUE(publish_workspace_checkpoint_updates(sources, std::move(updates)));
    EXPECT_FALSE(replay(restored, prepared));
    ASSERT_TRUE(store.complete_recovery(records[0].commit, error)) << error;
    std::vector<WorkspaceDirtyDocument> dirty;
    ASSERT_TRUE(store.read_dirty_documents(dirty, error)) << error;
    std::vector<WorkspaceChange> changes;
    ASSERT_TRUE(encode_workspace_checkpoint_sources(dirty, sources, changes, error)) << error;
    ASSERT_EQ(changes.size(), 1u);
    auto expected = original;
    expected["items"][0][std::string{schema_name}]["resources"] = record.array_after.resources;
    EXPECT_EQ(Json::parse(changes[0].bytes), expected);
    ASSERT_TRUE(store.stage_checkpoint(records[0].commit, changes, error)) << error;
    ASSERT_TRUE(store.drain_pending_files(error)) << error;
    EXPECT_EQ(Json::parse(nw::server::detail::read_workspace_file(project / fs::path{document_path}, workspace_document_limit)), expected);
    store.close();
    restart(expected, false, false);
    EXPECT_EQ(snapshot(), expected);
    // Exercise native and source-string comparison on a nonempty replacement.
    record.array_before = record.array_after;
    record.array_after.resources = {"bell", "wind", "wind"};
    record.arrays[0].before_count = 3;
    const auto expected_bytes = expected.dump();
    WorkspaceCheckpointSources next_sources;
    const WorkspaceIdentitySource next_identity{{area->handle(), 1, SerializationProfile::instance}, document_path, expected_bytes};
    ASSERT_TRUE(prepare_workspace_checkpoint_sources(kernel::objects(), world, {&next_identity, 1}, identities, next_sources, error)) << error;
    ASSERT_TRUE(replay(record, prepared)) << error;
    ASSERT_TRUE(prepare_workspace_checkpoint_updates(kernel::runtime(), kernel::strings(), identities, record, next_sources, updates, error)) << error;
    ASSERT_TRUE(publish(prepared));
    ASSERT_TRUE(publish_workspace_checkpoint_updates(next_sources, std::move(updates)));
    const WorkspaceDirtyDocument next_dirty{std::string{document_path}, nw::server::detail::workspace_digest(expected_bytes), 1, 1, workspace_document_limit};
    ASSERT_TRUE(encode_workspace_checkpoint_sources({&next_dirty, 1}, next_sources, changes, error)) << error;
    ASSERT_EQ(changes.size(), 1u);
    expected["items"][0][std::string{schema_name}]["resources"] = record.array_after.resources;
    EXPECT_EQ(Json::parse(changes[0].bytes), expected);
    EXPECT_EQ(snapshot(), expected);
}

TEST_F(WorkspaceOperations, ArrayWireRejectsMalformedRowsAndBudgetsAtomically)
{
    WorkspaceObjectOperations input;
    input.profile = "test";
    input.owners.push_back({"blueprints/test.uti.json", {}, ObjectType::item});
    input.primitive_fields.push_back({"test.propsets.State", ObjectType::item,
        {"values", smalls::PropsetPrimitive::integer, smalls::PropsetFieldShape::dynamic_array, 0, 65536, {{PropsetTypeKind::primitive, "int"}}}});
    input.arrays = {{0, 0, 0, 1}};
    input.array_after.integers = {1};
    ASSERT_TRUE(validate_workspace_operations({&input, 1}, error)) << error;
    const auto rejects = [&](WorkspaceObjectOperations bad) {
        std::string output = "unchanged";
        EXPECT_FALSE(encode_workspace_operations({&bad, 1}, {&output, 1}, error));
        EXPECT_EQ(output, "unchanged");
        EXPECT_FALSE(error.empty());
    };
    auto bad = input;
    bad.array_after.resources = {"wind"};
    rejects(bad);
    bad = input;
    bad.primitive_fields[0].field.primitive = smalls::PropsetPrimitive::resref; // Wrong int type chain still rejects.
    rejects(bad);
    bad = input;
    bad.arrays[0].owner = 1;
    rejects(bad);
    bad = input;
    bad.arrays[0].field = 1;
    rejects(bad);
    bad = input;
    bad.arrays.push_back(bad.arrays[0]);
    bad.array_after.integers.push_back(2);
    rejects(bad);
    bad = input;
    bad.array_before = bad.array_after;
    bad.arrays[0].before_count = 1;
    rejects(bad);
    bad = input;
    bad.arrays[0].after_count = 2;
    rejects(bad);
    bad = input;
    bad.array_after.integers.push_back(2);
    rejects(bad);
    bad = input;
    bad.primitive_fields[0].field = {"values", smalls::PropsetPrimitive::integer, smalls::PropsetFieldShape::scalar, 1, 1, {{PropsetTypeKind::primitive, "int"}}};
    rejects(bad);
    bad = input;
    bad.arrays.clear();
    rejects(bad);
    bad = input;
    bad.arrays[0].after_count = propset_assignment_elements_limit + 1;
    bad.array_after.integers.resize(propset_assignment_elements_limit + 1, 7);
    rejects(bad);
    bad.arrays[0].after_count = propset_assignment_elements_limit;
    bad.array_after.integers.resize(propset_assignment_elements_limit);
    ASSERT_TRUE(validate_workspace_operations({&bad, 1}, error)) << error;
    const auto wire = encode(bad);
    const auto decoded = decode(wire);
    EXPECT_EQ(decoded, bad);
}

TEST_F(WorkspaceOperations, VariableWireRoundTripsTypedPresenceAndRejectsMalformedRecords)
{
    WorkspaceObjectOperations input;
    input.profile = "test";
    input.owners.push_back({"blueprints/test.uti.json", {}, ObjectType::item});
    for (const auto type : {ScalarVariableType::integer, ScalarVariableType::floating, ScalarVariableType::string}) {
        ScalarVariableAssignment values;
        values.expected.name = values.desired.name = "shared";
        values.expected.type = values.desired.type = type;
        values.desired_present = true;
        if (type == ScalarVariableType::integer) { values.desired.integer = INT32_MIN; }
        if (type == ScalarVariableType::floating) { values.desired.floating = 1.25f; }
        if (type == ScalarVariableType::string) { values.desired.string = "café"; }
        input.variables.push_back({0, std::move(values)});
    }
    input.variables.push_back({0, {{"removed", ScalarVariableType::integer, 7}, {"removed", ScalarVariableType::integer}, true, false}});
    const auto wire = encode(input);
    ASSERT_GT(wire.size(), 6u);
    EXPECT_EQ(static_cast<uint8_t>(wire[4]), 1u);
    std::string_view bytes{wire};
    WorkspaceObjectOperations output;
    ASSERT_TRUE(decode_workspace_operations({&bytes, 1}, {&output, 1}, error)) << error;
    EXPECT_EQ(output, input);
    PreparedObjectAssignments prepared;
    auto combined = mixed(prepared);
    prepared = {};
    const auto old_wire = encode(combined);
    EXPECT_EQ(static_cast<uint8_t>(old_wire[4]), 1u);
    combined.variables = input.variables;
    const auto combined_wire = encode(combined);
    const std::string_view combined_bytes{combined_wire};
    WorkspaceObjectOperations combined_output;
    ASSERT_TRUE(decode_workspace_operations({&combined_bytes, 1}, {&combined_output, 1}, error)) << error;
    EXPECT_EQ(combined_output, combined);
    for (size_t size = 0; size < wire.size(); ++size) {
        const std::string_view truncated{wire.data(), size};
        EXPECT_FALSE(decode_workspace_operations({&truncated, 1}, {&output, 1}, error)) << size;
        EXPECT_EQ(output, input);
    }
    auto rejects = [&](WorkspaceObjectOperations bad) {
        std::string encoded = "sentinel";
        EXPECT_FALSE(encode_workspace_operations({&bad, 1}, {&encoded, 1}, error));
        EXPECT_EQ(encoded, "sentinel");
    };
    auto bad = input;
    bad.variables.push_back(bad.variables.front());
    rejects(bad);
    bad = input;
    bad.variables[0].owner = 1;
    rejects(bad);
    bad = input;
    bad.variables[0].values.expected.integer = 9;
    rejects(bad);
    bad = input;
    bad.variables[0].values.desired.name = "other";
    rejects(bad);
    bad = input;
    bad.variables[1].values.desired.floating = std::numeric_limits<float>::infinity();
    rejects(bad);
    bad = input;
    bad.variables[2].values.desired.string.assign(scalar_variable_text_limit + 1, 'x');
    rejects(bad);
    bad = input;
    bad.variables[0].values.expected = bad.variables[0].values.desired;
    bad.variables[0].values.expected_present = true;
    rejects(bad);
}

TEST_F(WorkspaceOperations, MixedPreparedEffectsOwnStableTargetsAndPreserveExactSelectedValues)
{
    const auto before = snapshot();
    PreparedObjectAssignments prepared;
    const auto captured = mixed(prepared);
    ASSERT_TRUE(prepared.ready());
    EXPECT_EQ(snapshot(), before);
    ASSERT_EQ(captured.owners.size(), 2u);
    EXPECT_EQ(captured.profile, profile_name);
    EXPECT_EQ(captured.primitives.size(), 4u);
    EXPECT_EQ(captured.elements.size(), 5u); // Three scalars and two sparse cells.
    size_t column = 0;
    for (const auto& group : captured.primitives) {
        const auto& field = captured.primitive_fields[group.field].field;
        if (field.primitive != PropsetPrimitive::integer) { continue; }
        if (field.name == "cells") {
            ASSERT_EQ(group.count, 2u);
            EXPECT_EQ(captured.before.integers[column], 0);
            EXPECT_EQ(captured.before.integers[column + 1], 0);
            EXPECT_EQ(captured.after.integers[column], INT32_MAX);
            EXPECT_EQ(captured.after.integers[column + 1], -27);
        } else {
            EXPECT_EQ(field.name, "charge");
            ASSERT_EQ(group.count, 1u);
            EXPECT_EQ(captured.before.integers[column], 7);
            EXPECT_EQ(captured.after.integers[column], INT32_MIN);
        }
        column += group.count;
    }
    EXPECT_EQ(column, captured.before.integers.size());
    ASSERT_EQ(captured.after.reals.size(), 1u);
    EXPECT_EQ(std::bit_cast<uint32_t>(captured.after.reals[0]), 0x80000000u);
    const auto bytes = encode(captured);
    const auto decoded = decode(bytes);
    EXPECT_EQ(decoded, captured);
    EXPECT_EQ(std::bit_cast<uint32_t>(decoded.after.reals[0]), 0x80000000u);
    RecordProperty("mixed_operation_wire_bytes", static_cast<int>(bytes.size()));
    RecordProperty("source_caf_bytes", static_cast<int>(before.dump().size()));
    prepared = {};
    ASSERT_TRUE(replay(decoded, prepared)) << error;
    ASSERT_TRUE(publish(prepared));
    EXPECT_EQ(std::bit_cast<uint32_t>(phase()), 0x80000000u);
    const auto after = snapshot();
    EXPECT_EQ(after["items"][0][std::string{schema_name}]["charge"], INT32_MIN);
    EXPECT_EQ(after["items"][0][std::string{schema_name}]["cells"], (Json::array({0, INT32_MAX, 0, 0, 0, 0, -27, 0})));
    EXPECT_EQ(after["items"][1], before["items"][1]);
    EXPECT_EQ(first->uuid, *uuids::uuid::from_string(first_uuid));
    EXPECT_EQ(area->name.get(LanguageID::english), "Renamed area");
}

TEST_F(WorkspaceOperations, DurableMixedRecordReplaysAfterRestartThenCheckpointsNativeCaf)
{
    const auto checkpoint = snapshot();
    const auto source = checkpoint.dump();
    const auto old_handle = first->handle();
    const auto old_field = primitive("charge").target.field;
    PreparedObjectAssignments prepared;
    auto captured = mixed(prepared);
    const auto wire = encode(captured);
    WorkspaceStore store;
    WorkspaceStream stream;
    start_store(store, source, stream);
    WorkspaceOperationCommit request;
    request.request = {store.token(), stream.number, 1, nw::server::detail::workspace_digest(wire)};
    request.documents.push_back({std::string{document_path}, nw::server::detail::workspace_digest(source), workspace_document_limit});
    request.operations = wire;
    WorkspaceOutcome outcome;
    ASSERT_TRUE(store.commit_operations({&request, 1}, {&outcome, 1}, error)) << error;
    ASSERT_EQ(outcome.status, WorkspaceOutcomeStatus::committed);
    EXPECT_EQ(snapshot(), checkpoint);
    EXPECT_EQ(store.files_sequence(), 0);
    prepared = {};
    captured = {};
    store.close();
    restart(checkpoint);
    ASSERT_NE(first->handle(), old_handle);
    ASSERT_NE(primitive("charge").target.field, old_field);
    ASSERT_TRUE(store.open_for_recovery(project, error)) << error;
    ASSERT_TRUE(store.fenced());
    std::vector<WorkspaceRecoveryRecord> records;
    ASSERT_TRUE(store.read_recovery_records(0, 16, records, error)) << error;
    ASSERT_EQ(records.size(), 1u);
    auto restored = decode(records[0].operations);
    ASSERT_TRUE(replay(restored, prepared, records[0].paths)) << error;
    EXPECT_EQ(snapshot()["items"][0][std::string{schema_name}]["charge"], 7);
    ASSERT_TRUE(publish(prepared));
    EXPECT_EQ(std::bit_cast<uint32_t>(phase()), 0x80000000u);
    ASSERT_TRUE(store.complete_recovery(records[0].commit, error)) << error;
    const auto saved = snapshot();
    const WorkspaceChange change{std::string{document_path}, nw::server::detail::workspace_digest(source), saved.dump()};
    ASSERT_TRUE(store.stage_checkpoint(1, {&change, 1}, error)) << error;
    ASSERT_TRUE(store.drain_pending_files(error)) << error;
    EXPECT_EQ(store.files_sequence(), 1);
    EXPECT_EQ(nw::server::detail::read_workspace_file(project / fs::path{document_path}, workspace_document_limit), change.bytes);
    ASSERT_TRUE(store.query_outcomes({&request.request, 1}, {&outcome, 1}, error)) << error;
    EXPECT_EQ(outcome.status, WorkspaceOutcomeStatus::committed);
    store.close();
    restart(saved, false, false);
    EXPECT_EQ(snapshot(), saved);
    EXPECT_EQ(std::bit_cast<uint32_t>(phase()), 0x80000000u);
    EXPECT_EQ(first->uuid, *uuids::uuid::from_string(first_uuid));
    EXPECT_EQ(second->uuid, *uuids::uuid::from_string(second_uuid));
    const auto authored = inscription();
    EXPECT_EQ(authored.strref(), UINT32_MAX - 1);
    EXPECT_EQ(authored.get(LanguageID::english), "Écriture 日本語");
    EXPECT_FALSE(authored.contains(LanguageID::french));
    EXPECT_TRUE(authored.contains(LanguageID::french, true));
    EXPECT_TRUE(authored.get(LanguageID::french, true).empty());
    ASSERT_TRUE(store.open(project, error)) << error;
    EXPECT_FALSE(store.fenced());
    RecordProperty("replayed_native_records", 1);
    RecordProperty("checkpoint_caf_bytes", static_cast<int>(change.bytes.size()));
}

TEST_F(WorkspaceOperations, ReorderedDescendantsAndSchemaFieldsResolveByUuidAndNames)
{
    const auto source = snapshot();
    const auto old_handle = first->handle();
    const auto old_field = primitive("charge").target.field;
    PreparedObjectAssignments prepared;
    const auto captured = mixed(prepared);
    prepared = {};
    restart(source, true, true);
    ASSERT_EQ(area->items[1], first);
    ASSERT_NE(first->handle(), old_handle);
    ASSERT_NE(primitive("charge").target.field, old_field);
    ASSERT_TRUE(replay(captured, prepared)) << error;
    ASSERT_TRUE(publish(prepared));
    const auto saved = snapshot();
    EXPECT_EQ(saved["items"][1][std::string{schema_name}]["charge"], INT32_MIN);
    EXPECT_EQ(saved["items"][0][std::string{schema_name}]["charge"], 7);
    EXPECT_EQ(first->uuid, *uuids::uuid::from_string(first_uuid));
    EXPECT_EQ(std::bit_cast<uint32_t>(phase()), 0x80000000u);
}

TEST_F(WorkspaceOperations, SequentialRepeatedSlotRecordsUseCurrentGuardsAndRejectAlreadyAppliedValues)
{
    const auto source = snapshot();
    const auto selected = primitive("charge");
    auto first_batch = capture({&selected, 1}, {});
    first_batch.propsets.desired.integers[0] = 11;
    PreparedObjectAssignments prepared;
    ASSERT_TRUE(prepare(first_batch, prepared)) << error;
    const auto one = operations(prepared);
    ASSERT_TRUE(publish(prepared));
    auto second_batch = capture({&selected, 1}, {});
    second_batch.propsets.desired.integers[0] = 19;
    ASSERT_TRUE(prepare(second_batch, prepared)) << error;
    const auto two = operations(prepared);
    prepared = {};
    restart(source);
    EXPECT_FALSE(replay(two, prepared));
    EXPECT_FALSE(prepared.ready());
    ASSERT_TRUE(replay(one, prepared)) << error;
    ASSERT_TRUE(publish(prepared));
    EXPECT_FALSE(replay(one, prepared)); // Equal after-value is not proof of replay.
    EXPECT_FALSE(prepared.ready());
    auto wrong_tail = two;
    wrong_tail.before.integers[0] = 12;
    EXPECT_FALSE(replay(wrong_tail, prepared));
    EXPECT_EQ(snapshot()["items"][0][std::string{schema_name}]["charge"], 11);
    ASSERT_TRUE(replay(two, prepared)) << error;
    ASSERT_TRUE(publish(prepared));
    EXPECT_EQ(snapshot()["items"][0][std::string{schema_name}]["charge"], 19);
    ASSERT_EQ(primitive_versions.rows().size(), 1u);
    EXPECT_EQ(primitive_versions.rows()[0].version, 3);
}

TEST_F(WorkspaceOperations, LateExpectedValueFailurePreservesPreparedOutputNativeValuesAndLedgers)
{
    PreparedObjectAssignments prepared;
    const auto captured = mixed(prepared);
    prepared = {};
    ASSERT_TRUE(replay(captured, prepared)) << error;
    const auto expected_effects = prepared.effects();
    const auto before = snapshot();
    const auto primitive_rows = std::vector<PropsetSlotVersion>{primitive_versions.rows().begin(), primitive_versions.rows().end()};
    const auto text_rows = std::vector<TextSlotVersion>{text_versions.rows().begin(), text_versions.rows().end()};
    const auto strings = kernel::strings().authoring_text_ref_count();
    auto invalid = captured;
    ASSERT_FALSE(invalid.localized.empty());
    invalid.localized.back().expected = "stale final text";
    EXPECT_FALSE(replay(invalid, prepared));
    EXPECT_TRUE(prepared.ready());
    EXPECT_EQ(prepared.effects(), expected_effects);
    EXPECT_EQ(snapshot(), before);
    EXPECT_EQ((std::vector<PropsetSlotVersion>{primitive_versions.rows().begin(), primitive_versions.rows().end()}), primitive_rows);
    EXPECT_EQ((std::vector<TextSlotVersion>{text_versions.rows().begin(), text_versions.rows().end()}), text_rows);
    EXPECT_EQ(kernel::strings().authoring_text_ref_count(), strings);
    ASSERT_TRUE(publish(prepared));
    EXPECT_EQ(first->name.get(LanguageID::english), "Renamed item");
}

TEST_F(WorkspaceOperations, FailedLaterJournalReplayKeepsStoreFencedUntilWorldReloadAndCompleteReplay)
{
    const auto checkpoint = snapshot();
    const auto source = checkpoint.dump();
    WorkspaceStore store;
    WorkspaceStream stream;
    start_store(store, source, stream);
    const auto selected = primitive("charge");
    std::array<WorkspaceRequest, 2> requests;
    PreparedObjectAssignments prepared;
    for (size_t i = 0; i < requests.size(); ++i) {
        auto batch = capture({&selected, 1}, {});
        batch.propsets.desired.integers[0] = i ? 19 : 11;
        ASSERT_TRUE(prepare(batch, prepared)) << error;
        const auto wire = encode(operations(prepared));
        WorkspaceOperationCommit request;
        request.request = {store.token(), stream.number, static_cast<int64_t>(i + 1), nw::server::detail::workspace_digest(wire)};
        request.operations = wire;
        request.documents.push_back({std::string{document_path}, nw::server::detail::workspace_digest(source), workspace_document_limit});
        WorkspaceOutcome outcome;
        ASSERT_TRUE(store.commit_operations({&request, 1}, {&outcome, 1}, error)) << error;
        ASSERT_EQ(outcome.status, WorkspaceOutcomeStatus::committed);
        requests[i] = request.request;
        if (!i) { ASSERT_TRUE(publish(prepared)); }
    }
    prepared = {};
    store.close();
    restart(checkpoint);
    ASSERT_TRUE(store.open_for_recovery(project, error)) << error;
    std::vector<WorkspaceRecoveryRecord> records;
    ASSERT_TRUE(store.read_recovery_records(0, 16, records, error)) << error;
    ASSERT_EQ(records.size(), 2u);
    const auto one = decode(records[0].operations), two = decode(records[1].operations);
    ASSERT_TRUE(replay(one, prepared, records[0].paths)) << error;
    ASSERT_TRUE(publish(prepared));
    write_field(first->handle(), "charge", Value::make_int(12)); // Fault: an unauthorized writer during startup.
    EXPECT_FALSE(replay(two, prepared, records[1].paths));
    EXPECT_FALSE(prepared.ready());
    EXPECT_TRUE(store.fenced());
    EXPECT_FALSE(store.complete_recovery(1, error));
    EXPECT_EQ(store.files_sequence(), 0);
    EXPECT_EQ(nw::server::detail::read_workspace_file(project / fs::path{document_path}, workspace_document_limit), source);
    std::array<WorkspaceOutcome, 2> outcomes;
    ASSERT_TRUE(store.query_outcomes(requests, outcomes, error)) << error;
    EXPECT_EQ(outcomes[0].status, WorkspaceOutcomeStatus::committed);
    EXPECT_EQ(outcomes[1].status, WorkspaceOutcomeStatus::committed);
    restart(checkpoint); // Drop the partially replayed world; never replay into its prefix.
    for (const auto& row : records) {
        const auto decoded = decode(row.operations);
        ASSERT_TRUE(replay(decoded, prepared, row.paths)) << error;
        ASSERT_TRUE(publish(prepared));
    }
    ASSERT_TRUE(store.complete_recovery(2, error)) << error;
    EXPECT_FALSE(store.fenced());
    EXPECT_EQ(snapshot()["items"][0][std::string{schema_name}]["charge"], 19);
    const WorkspaceChange final{std::string{document_path}, nw::server::detail::workspace_digest(source), snapshot().dump()};
    ASSERT_TRUE(store.stage_checkpoint(2, {&final, 1}, error)) << error;
    ASSERT_TRUE(store.drain_pending_files(error)) << error;
    EXPECT_EQ(store.files_sequence(), 2);
}

TEST_F(WorkspaceOperations, CaptureRejectsSerializerOmittedPropsetsWithoutChangingOutput)
{
    PreparedObjectAssignments prepared;
    const auto retained = mixed(prepared);
    prepared = {};
    for (const auto suffix : {"Loose", "Scratch", "AreaState"}) {
        const auto type_name = std::string{profile_name} + ".propsets." + suffix;
        const auto owner = std::string_view{suffix} == "AreaState" ? area->handle() : first->handle();
        const auto type = kernel::runtime().type_id(type_name, false);
        ASSERT_NE(type, invalid_type_id);
        ASSERT_EQ(kernel::runtime().get_or_create_propset_ref(type, owner).storage, ValueStorage::propset);
        const auto selected = primitive("value", owner, 1, type_name);
        auto batch = capture({&selected, 1}, {});
        batch.propsets.desired.integers[0] = 1;
        ASSERT_TRUE(prepare(batch, prepared)) << error;
        auto output = retained;
        EXPECT_FALSE(capture_workspace_operations(kernel::runtime(), propsets, texts, identities, prepared.effects(), output, error)) << suffix;
        EXPECT_EQ(output, retained);
        prepared = {};
    }
}

TEST_F(WorkspaceOperations, ReplayRejectsProfileSchemaEligibilityAndTextAliasRetargeting)
{
    PreparedObjectAssignments prepared;
    const auto captured = mixed(prepared);
    prepared = {};
    auto changed = captured;
    changed.profile = "another_profile";
    EXPECT_FALSE(replay(changed, prepared));
    changed = captured;
    changed.primitive_fields[0].schema += "Missing";
    EXPECT_FALSE(replay(changed, prepared));
    changed = captured;
    changed.primitive_fields[0].field.types.insert(changed.primitive_fields[0].field.types.begin(),
        {PropsetTypeKind::newtype, "workspace_operations_test.propsets.DifferentInt"});
    ASSERT_TRUE(validate_workspace_operations({&changed, 1}, error)) << error;
    EXPECT_FALSE(replay(changed, prepared));
    changed = captured;
    const auto cells = std::ranges::find(changed.primitive_fields, "cells", [](const auto& row) { return row.field.name; });
    ASSERT_NE(cells, changed.primitive_fields.end());
    cells->field.extent = cells->field.total_limit = 16;
    ASSERT_TRUE(validate_workspace_operations({&changed, 1}, error)) << error;
    EXPECT_FALSE(replay(changed, prepared));
    ++generation;
    configure(false, "alternate"); // Same initial text; only actual destination differs.
    EXPECT_FALSE(replay(captured, prepared));
    ++generation;
    configure(false, "inscription", false);
    EXPECT_FALSE(replay(captured, prepared));
    EXPECT_FALSE(prepared.ready());
    EXPECT_EQ(snapshot()["items"][0][std::string{schema_name}]["charge"], 7);
}

TEST_F(WorkspaceOperations, ReplayRejectsMissingTargetsPathMembershipAndComponents)
{
    PreparedObjectAssignments prepared;
    const auto captured = mixed(prepared);
    prepared = {};
    auto changed = captured;
    changed.owners[0].uuid = *uuids::uuid::from_string("99999999-1234-4234-8234-123456789abc");
    EXPECT_FALSE(replay(changed, prepared));
    changed = captured;
    changed.owners[0].path = "shared/areas/unknown.caf.json";
    const std::array mixed_paths{std::string{document_path}, changed.owners[0].path};
    EXPECT_FALSE(replay(changed, prepared, mixed_paths));
    const std::array wrong_paths{std::string{"shared/areas/another.caf.json"}};
    EXPECT_FALSE(replay(captured, prepared, wrong_paths));
    const std::array duplicate_paths{std::string{document_path}, std::string{document_path}};
    EXPECT_FALSE(replay(captured, prepared, duplicate_paths));
    EXPECT_FALSE(prepare_workspace_operations(kernel::runtime(), kernel::strings(), propsets, texts, identities,
        primitive_versions, text_versions, captured, {}, prepared, error));
    kernel::runtime().free_object_propsets(first->handle());
    EXPECT_NE(kernel::runtime().find_propset_ref(schema, first->handle()).storage, ValueStorage::propset);
    EXPECT_FALSE(replay(captured, prepared));
    EXPECT_NE(kernel::runtime().find_propset_ref(schema, first->handle()).storage, ValueStorage::propset);
    EXPECT_FALSE(prepared.ready());
}

TEST_F(WorkspaceOperations, TypedValidationRejectsUnusedRepeatedNoOpAndOutOfRangeRows)
{
    PreparedObjectAssignments prepared;
    const auto valid = mixed(prepared);
    prepared = {};
    const auto reject = [&](const WorkspaceObjectOperations& invalid) {
        std::string encoded = "keep prior bytes";
        EXPECT_FALSE(validate_workspace_operations({&invalid, 1}, error));
        EXPECT_FALSE(encode_workspace_operations({&invalid, 1}, {&encoded, 1}, error));
        EXPECT_EQ(encoded, "keep prior bytes");
    };
    auto invalid = valid;
    invalid.owners.push_back(invalid.owners[0]);
    reject(invalid);
    invalid = valid;
    invalid.owners.push_back({std::string{document_path}, second->uuid, ObjectType::item});
    reject(invalid); // A distinct but unused target is also forbidden.
    invalid = valid;
    invalid.primitive_fields.push_back(invalid.primitive_fields[0]);
    reject(invalid);
    invalid = valid;
    auto unused = invalid.primitive_fields[0];
    unused.schema += "Unused";
    invalid.primitive_fields.push_back(std::move(unused));
    reject(invalid);
    invalid = valid;
    invalid.primitives.push_back(invalid.primitives[0]);
    reject(invalid);
    invalid = valid;
    invalid.localized.push_back(invalid.localized[0]);
    reject(invalid);
    invalid = valid;
    invalid.strrefs.push_back(invalid.strrefs[0]);
    reject(invalid);
    invalid = valid;
    invalid.elements.back() = UINT32_MAX;
    reject(invalid);
    invalid = valid;
    invalid.after.integers[0] = invalid.before.integers[0];
    reject(invalid);
    invalid = valid;
    invalid.after.booleans[0] = 2;
    reject(invalid);
    invalid = valid;
    invalid.after.reals[0] = std::numeric_limits<float>::infinity();
    reject(invalid);
    invalid = valid;
    invalid.before.integers.push_back(99);
    reject(invalid);
    invalid = valid;
    invalid.localized[0].expected_present = false;
    reject(invalid);
    invalid = valid;
    invalid.localized[0].desired.assign(object_locstring_text_limit + 1, 'x');
    reject(invalid);
    invalid = valid;
    invalid.localized[0].desired = std::string{"bad\0text", 8};
    reject(invalid);
    invalid = valid;
    invalid.localized[0].desired = "\xc0\xaf";
    reject(invalid);
    invalid = valid;
    invalid.profile.assign(257, 'a');
    reject(invalid);
    invalid = valid;
    invalid.owners[0].path = "../escape";
    reject(invalid);
    reject({});
}

TEST_F(WorkspaceOperations, WireRejectsTruncationTrailingHeadersCountsAndLateBatchFailureAtomically)
{
    PreparedObjectAssignments prepared;
    const auto valid = mixed(prepared);
    prepared = {};
    const auto wire = encode(valid);
    ASSERT_GT(wire.size(), 12u);
    for (size_t size = 0; size < wire.size(); ++size) {
        const std::string_view truncated{wire.data(), size};
        auto output = valid;
        EXPECT_FALSE(decode_workspace_operations({&truncated, 1}, {&output, 1}, error)) << size;
        EXPECT_EQ(output, valid);
    }
    std::vector<std::string> malformed;
    malformed.push_back(wire + "trailing");
    malformed.push_back(wire);
    malformed.back()[0] = 'X';
    malformed.push_back(wire);
    malformed.back()[4] = 2;
    malformed.push_back(wire);
    malformed.back()[6] = 1;
    malformed.push_back(wire);
    for (size_t i = 8; i < 12; ++i) {
        malformed.back()[i] = static_cast<char>(0xff);
    }
    malformed.push_back(std::string(workspace_operation_limit + 1, 'x'));
    for (const auto& bytes : malformed) {
        const std::array<std::string_view, 2> input{wire, bytes};
        std::array output{valid, valid};
        EXPECT_FALSE(decode_workspace_operations(input, output, error));
        EXPECT_EQ(output[0], valid);
        EXPECT_EQ(output[1], valid);
    }
    const std::vector<WorkspaceObjectOperations> too_many(9, valid);
    std::vector<std::string> encoded(9, "unchanged");
    EXPECT_FALSE(encode_workspace_operations(too_many, encoded, error));
    EXPECT_TRUE(std::ranges::all_of(encoded, [](const auto& value) { return value == "unchanged"; }));
    const std::array input{valid, valid};
    std::string wrong_size = "unchanged";
    EXPECT_FALSE(encode_workspace_operations(input, {&wrong_size, 1}, error));
    EXPECT_EQ(wrong_size, "unchanged");
    const std::vector<WorkspaceObjectOperations> full_batch(8, valid);
    std::vector<std::string> full_wire(8);
    ASSERT_TRUE(encode_workspace_operations(full_batch, full_wire, error)) << error;
    std::vector<std::string_view> full_views;
    for (const auto& bytes : full_wire) {
        full_views.push_back(bytes);
    }
    std::vector<WorkspaceObjectOperations> full_output(8);
    ASSERT_TRUE(decode_workspace_operations(full_views, full_output, error)) << error;
    EXPECT_EQ(full_output, full_batch);
}

TEST_F(WorkspaceOperations, WireRejectsNonFiniteFloatsInvalidBooleansAndPresenceBytes)
{
    PreparedObjectAssignments prepared;
    const auto valid = mixed(prepared);
    prepared = {};
    const auto wire = encode(valid);
    const auto string_size = [](std::string_view text) { return 4 + text.size(); };
    size_t cursor = 8 + string_size(valid.profile) + 4;
    for (const auto& owner : valid.owners) {
        cursor += string_size(owner.path) + 1 + 16;
    }
    cursor += 4;
    for (const auto& row : valid.primitive_fields) {
        cursor += string_size(row.schema) + 1 + string_size(row.field.name) + 2 + 12 + 4;
        for (const auto& type : row.field.types) {
            cursor += 1 + string_size(type.name);
        }
    }
    cursor += 4;
    for (const auto& row : valid.text_fields) {
        cursor += string_size(row.declaration.name) + 2 + string_size(row.declaration.schema) + string_size(row.declaration.field);
    }
    cursor += 4 + valid.primitives.size() * 12 + 4 + valid.elements.size() * 4;
    cursor += 12 + valid.before.integers.size() * 4 + valid.before.reals.size() * 4 + valid.before.booleans.size();
    cursor += 4 + valid.after.integers.size() * 4;
    const size_t after_real = cursor + 4;
    cursor += 4 + valid.after.reals.size() * 4;
    const size_t after_bool = cursor + 4;
    cursor += 4 + valid.after.booleans.size();
    const size_t presence = cursor + 4 + 12;
    ASSERT_LT(presence, wire.size());
    std::array corrupt{wire, wire, wire};
    const std::array<unsigned char, 4> infinity{0, 0, 0x80, 0x7f};
    for (size_t i = 0; i < infinity.size(); ++i) {
        corrupt[0][after_real + i] = static_cast<char>(infinity[i]);
    }
    corrupt[1][after_bool] = 2;
    corrupt[2][presence] = 2;
    for (const auto& bytes : corrupt) {
        const std::string_view input{bytes};
        auto output = valid;
        EXPECT_FALSE(decode_workspace_operations({&input, 1}, {&output, 1}, error));
        EXPECT_EQ(output, valid);
    }
}

TEST_F(WorkspaceOperations, FiniteFloatBitsSurviveCodecNativeReplayAndJsonReload)
{
    for (const uint32_t bits : {0x3f800001u, 0x00800000u, 0x80000000u, 0x7f7fffffu}) {
        const auto selected = primitive("phase");
        auto batch = capture({&selected, 1}, {});
        batch.propsets.desired.reals[0] = std::bit_cast<float>(bits);
        PreparedObjectAssignments prepared;
        ASSERT_TRUE(prepare(batch, prepared)) << error;
        const auto decoded = decode(encode(operations(prepared)));
        prepared = {};
        ASSERT_EQ(std::bit_cast<uint32_t>(decoded.after.reals[0]), bits);
        ASSERT_TRUE(replay(decoded, prepared)) << error;
        ASSERT_TRUE(publish(prepared));
        EXPECT_EQ(std::bit_cast<uint32_t>(phase()), bits);
        restart(snapshot());
        EXPECT_EQ(std::bit_cast<uint32_t>(phase()), bits);
    }
}

TEST_F(WorkspaceOperations, TypedCodecSupportsElementLimitAndRejectsExcessBeforeOutputPublication)
{
    PreparedObjectAssignments prepared;
    const auto captured = mixed(prepared);
    prepared = {};
    WorkspaceObjectOperations maximal;
    maximal.profile = captured.profile;
    const auto item = std::ranges::find(captured.owners, ObjectType::item, &WorkspaceObjectTarget::type);
    ASSERT_NE(item, captured.owners.end());
    maximal.owners.push_back(*item);
    const auto cells = std::ranges::find(captured.primitive_fields, "cells", [](const auto& row) { return row.field.name; });
    ASSERT_NE(cells, captured.primitive_fields.end());
    maximal.primitive_fields.push_back(*cells);
    maximal.primitive_fields[0].field.extent = maximal.primitive_fields[0].field.total_limit = 16384;
    maximal.primitives.push_back({0, 0, 16384});
    maximal.elements.resize(16384);
    std::iota(maximal.elements.begin(), maximal.elements.end(), 0u);
    maximal.before.integers.resize(16384, 0);
    maximal.after.integers.resize(16384, 1);
    const auto wire = encode(maximal);
    EXPECT_EQ(decode(wire), maximal); // Structural codec only; runtime still rejects changed extent.
    EXPECT_FALSE(replay(maximal, prepared));
    maximal.elements.push_back(16384);
    maximal.before.integers.push_back(0);
    maximal.after.integers.push_back(1);
    ++maximal.primitives[0].count;
    ++maximal.primitive_fields[0].field.extent;
    ++maximal.primitive_fields[0].field.total_limit;
    std::string retained = "unchanged";
    EXPECT_FALSE(encode_workspace_operations({&maximal, 1}, {&retained, 1}, error));
    EXPECT_EQ(retained, "unchanged");
}

TEST_F(WorkspaceOperations, PlainStringsRecoverFromDurableJournalWithNewHandlesAndReorderedObjects)
{
    const auto checkpoint = snapshot();
    const auto source = checkpoint.dump();
    const auto old_handle = first->handle();
    std::array selected{text("tag"), text("comment", second->handle())};
    for (auto& row : selected) {
        row.translation = plain_text_selector;
    }
    auto batch = capture({}, selected);
    ASSERT_EQ(batch.strings.size(), 2u);
    batch.strings[0].desired = "recovered_tag";
    batch.strings[1].desired = "Notes 日本語";
    PreparedObjectAssignments prepared;
    ASSERT_TRUE(prepare(batch, prepared)) << error;
    const auto recorded = operations(prepared);
    ASSERT_EQ(recorded.strings.size(), 2u);
    const auto wire = encode(recorded);
    EXPECT_EQ(wire[4], 1);
    EXPECT_EQ(decode(wire), recorded);
    WorkspaceStore store;
    WorkspaceStream stream;
    start_store(store, source, stream);
    WorkspaceOperationCommit request;
    request.request = {store.token(), stream.number, 1, nw::server::detail::workspace_digest(wire)};
    request.documents.push_back({std::string{document_path}, nw::server::detail::workspace_digest(source), workspace_document_limit});
    request.operations = wire;
    WorkspaceOutcome outcome;
    ASSERT_TRUE(store.commit_operations({&request, 1}, {&outcome, 1}, error)) << error;
    ASSERT_EQ(outcome.status, WorkspaceOutcomeStatus::committed);
    prepared = {};
    store.close();
    restart(checkpoint, true);
    ASSERT_NE(first->handle(), old_handle);
    ASSERT_TRUE(store.open_for_recovery(project, error)) << error;
    std::vector<WorkspaceRecoveryRecord> records;
    ASSERT_TRUE(store.read_recovery_records(0, 16, records, error)) << error;
    ASSERT_EQ(records.size(), 1u);
    const auto recovered = decode(records[0].operations);
    ASSERT_TRUE(replay(recovered, prepared, records[0].paths)) << error;
    EXPECT_EQ(first->tag.view(), "");
    ASSERT_TRUE(publish(prepared));
    EXPECT_EQ(first->tag.view(), "recovered_tag");
    EXPECT_EQ(kernel::objects().get_by_tag("recovered_tag"), first);
    EXPECT_EQ(second->comment, "Notes 日本語");
    const auto saved = snapshot();
    EXPECT_FALSE(replay(recovered, prepared, records[0].paths));
    EXPECT_EQ(snapshot(), saved);
    ASSERT_TRUE(store.complete_recovery(records[0].commit, error)) << error;
    const WorkspaceChange change{std::string{document_path}, nw::server::detail::workspace_digest(source), saved.dump()};
    ASSERT_TRUE(store.stage_checkpoint(1, {&change, 1}, error)) << error;
    ASSERT_TRUE(store.drain_pending_files(error)) << error;
    store.close();
    restart(saved);
    EXPECT_EQ(first->tag.view(), "recovered_tag");
    EXPECT_EQ(second->comment, "Notes 日本語");
}

TEST_F(WorkspaceOperations, PlainStringCodecRejectsTruncationAndInvalidStorageWithoutPublishing)
{
    auto selected = text("tag");
    selected.translation = plain_text_selector;
    auto batch = capture({}, {&selected, 1});
    batch.strings[0].desired = "new_tag";
    PreparedObjectAssignments prepared;
    ASSERT_TRUE(prepare(batch, prepared)) << error;
    const auto valid = operations(prepared);
    prepared = {};
    const auto wire = encode(valid);
    for (size_t size = 0; size < wire.size(); ++size) {
        const std::string_view truncated{wire.data(), size};
        auto output = valid;
        EXPECT_FALSE(decode_workspace_operations({&truncated, 1}, {&output, 1}, error)) << size;
        EXPECT_EQ(output, valid);
    }
    for (int mode = 0; mode < 8; ++mode) {
        auto invalid = valid;
        if (mode == 0) { invalid.strings[0].desired = invalid.strings[0].expected; }
        if (mode == 1) { invalid.strings.push_back(invalid.strings[0]); }
        if (mode == 2) { invalid.strings[0].field = 128; }
        if (mode == 3) { invalid.text_fields[0].declaration.storage = ObjectTextStorage::object_name; }
        if (mode == 4) { invalid.strings[0].desired = std::string("a\0b", 3); }
        if (mode == 5) { invalid.strings[0].desired = std::string(1, char(0xff)); }
        if (mode == 6) { invalid.strings[0].desired.resize(object_locstring_text_limit + 1, 'x'); }
        if (mode == 7) { invalid.strrefs.push_back({0, 0, 1, 2}); }
        std::string output = "retained";
        EXPECT_FALSE(encode_workspace_operations({&invalid, 1}, {&output, 1}, error)) << mode;
        EXPECT_EQ(output, "retained");
    }
    auto changed = valid;
    changed.text_fields[0].declaration.name = "comment";
    EXPECT_FALSE(replay(changed, prepared));
    EXPECT_EQ(first->tag.view(), "");
}

} // namespace

TEST_F(WorkspaceOperations, LegacyTextJournalRebindsCanonicalDestinationsWithoutRetargeting)
{
    const auto checkpoint = snapshot();
    const auto source = checkpoint.dump();
    const auto old_handle = first->handle();
    PreparedObjectAssignments prepared;
    const auto recorded = mixed(prepared);
    const auto wire = encode(recorded);
    WorkspaceStore store;
    WorkspaceStream stream;
    start_store(store, source, stream);
    WorkspaceOperationCommit request;
    request.request = {store.token(), stream.number, 1, nw::server::detail::workspace_digest(wire)};
    request.documents.push_back({std::string{document_path}, nw::server::detail::workspace_digest(source), workspace_document_limit});
    request.operations = wire;
    WorkspaceOutcome outcome;
    ASSERT_TRUE(store.commit_operations({&request, 1}, {&outcome, 1}, error)) << error;
    ASSERT_EQ(outcome.status, WorkspaceOutcomeStatus::committed);
    prepared = {};
    store.close();
    restart(checkpoint, true);
    ASSERT_NE(first->handle(), old_handle);
    ASSERT_TRUE(store.open_for_recovery(project, error)) << error;
    std::vector<WorkspaceRecoveryRecord> records;
    ASSERT_TRUE(store.read_recovery_records(0, 16, records, error)) << error;
    ASSERT_EQ(records.size(), 1u);
    EXPECT_EQ(records[0].operations, wire);
    const auto recovered = decode(records[0].operations);
    const auto canonical = std::string{schema_name} + ".inscription";
    const auto bind = [&](std::string_view destination) {
        std::vector<TextAssignmentDefinition> declarations{
            {"label", ObjectTextStorage::object_name}, {"area", ObjectTextStorage::area_name}};
        if (!destination.empty()) {
            declarations.push_back({canonical, ObjectTextStorage::propset_text_ref,
                std::string{schema_name}, std::string{destination}});
        }
        EXPECT_TRUE(declare_text_assignments(kernel::runtime(), world, generation, declarations, texts, error)) << error;
        // Each candidate is an independent fixture binding; none has published.
        ObjectFieldVersions candidate_versions;
        ASSERT_TRUE(bind_object_field_versions(kernel::runtime(), texts, {}, candidate_versions, error)) << error;
        text_versions = std::move(candidate_versions);
    };
    const auto unchanged = snapshot();
    bind("alternate"); // The new canonical name cannot conceal a different native destination.
    EXPECT_FALSE(replay(recovered, prepared, records[0].paths));
    EXPECT_FALSE(prepared.ready());
    EXPECT_EQ(snapshot(), unchanged);
    bind(""); // Retired assignment eligibility is not restored by recovery.
    EXPECT_FALSE(replay(recovered, prepared, records[0].paths));
    EXPECT_EQ(snapshot(), unchanged);
    bind("inscription");
    ASSERT_TRUE(replay(recovered, prepared, records[0].paths)) << error;
    EXPECT_EQ(encode(recovered), wire); // Migration does not rewrite the journal identity.
    ASSERT_TRUE(publish(prepared));
    EXPECT_EQ(inscription().get(LanguageID::english), "Écriture 日本語");
    EXPECT_EQ(inscription().strref(), UINT32_MAX - 1);
    ASSERT_TRUE(store.complete_recovery(records[0].commit, error)) << error;
    const auto saved = snapshot();
    const WorkspaceChange change{std::string{document_path}, nw::server::detail::workspace_digest(source), saved.dump()};
    ASSERT_TRUE(store.stage_checkpoint(1, {&change, 1}, error)) << error;
    ASSERT_TRUE(store.drain_pending_files(error)) << error;
    EXPECT_EQ(nw::server::detail::read_workspace_file(project / fs::path{document_path}, workspace_document_limit), change.bytes);
    store.close();
    restart(saved);
    EXPECT_EQ(inscription().get(LanguageID::english), "Écriture 日本語");
    EXPECT_EQ(inscription().strref(), UINT32_MAX - 1);
}

TEST_F(WorkspaceOperations, SpatialCodecPreservesFloatBitsAndLegacyVersions)
{
    WorkspaceObjectOperations spatial;
    spatial.profile = std::string{profile_name};
    spatial.owners.push_back({std::string{document_path}, *uuids::uuid::from_string(first_uuid), ObjectType::item});
    spatial.spatial.push_back({0, ObjectSpatialField::position, glm::vec3{0.0f}, {-0.0f, 1.0f, 2.0f}});
    spatial.spatial.push_back({0, ObjectSpatialField::orientation, glm::vec3{0.0f}, {1.0f, 0.0f, 0.0f}});
    spatial.spatial.push_back({0, ObjectSpatialField::scale, glm::vec3{1.0f}, glm::vec3{2.0f}});
    const auto bytes = encode(spatial);
    ASSERT_EQ(bytes[4], 1);
    const auto restored = decode(bytes);
    EXPECT_EQ(restored, spatial);
    EXPECT_EQ(std::bit_cast<uint32_t>(restored.spatial[0].desired.x), 0x80000000u);
    EXPECT_EQ(encode(restored), bytes);
    PreparedObjectAssignments prepared;
    auto legacy = mixed(prepared);
    const auto old_bytes = encode(legacy);
    ASSERT_EQ(old_bytes[4], 1);
    const auto owner = std::ranges::find_if(legacy.owners, [](const auto& row) { return row.type == ObjectType::item; });
    ASSERT_NE(owner, legacy.owners.end());
    auto row = spatial.spatial[0];
    row.owner = uint32_t(owner - legacy.owners.begin());
    legacy.spatial.push_back(row);
    EXPECT_EQ(decode(encode(legacy)), legacy);
    legacy.spatial.clear();
    EXPECT_EQ(encode(legacy), old_bytes);
}

TEST_F(WorkspaceOperations, SpatialCodecRejectsInvalidRowsAndTruncationAtomically)
{
    WorkspaceObjectOperations valid;
    valid.profile = std::string{profile_name};
    valid.owners.push_back({std::string{document_path}, *uuids::uuid::from_string(first_uuid), ObjectType::item});
    valid.spatial.push_back({0, ObjectSpatialField::position, glm::vec3{0.0f}, glm::vec3{1.0f}});
    const auto bytes = encode(valid);
    for (size_t count = 0; count < bytes.size(); ++count) {
        const std::string_view truncated{bytes.data(), count};
        auto output = valid;
        EXPECT_FALSE(decode_workspace_operations({&truncated, 1}, {&output, 1}, error)) << count;
        EXPECT_EQ(output, valid);
    }
    for (int mode = 0; mode < 8; ++mode) {
        auto invalid = valid;
        if (mode == 0) { invalid.spatial[0].owner = 1; }
        if (mode == 1) { invalid.spatial[0].field = ObjectSpatialField(255); }
        if (mode == 2) { invalid.spatial.push_back(invalid.spatial[0]); }
        if (mode == 3) { invalid.spatial[0].desired = invalid.spatial[0].expected; }
        if (mode == 4) { invalid.spatial[0].desired.x = std::numeric_limits<float>::infinity(); }
        if (mode == 5) { invalid.spatial[0].field = ObjectSpatialField::scale; }
        if (mode == 6) { invalid.spatial.resize(object_spatial_slots_limit + 1, invalid.spatial[0]); }
        if (mode == 7) {
            invalid.owners[0].type = ObjectType::area;
            invalid.owners[0].uuid = {};
        }
        const std::array batch{valid, invalid};
        std::array<std::string, 2> output{"preserved", "preserved"};
        EXPECT_FALSE(encode_workspace_operations(batch, output, error)) << mode;
        EXPECT_EQ(output[0], "preserved");
        EXPECT_EQ(output[1], "preserved");
    }
}

TEST_F(WorkspaceOperations, SpatialReplayRebindsUuidAndPreservesExactVectors)
{
    ASSERT_TRUE(kernel::objects().components().set_position(first->handle(), glm::vec3{0.0f}));
    const auto old_handle = first->handle();
    const auto before = snapshot();
    const std::array selected{ObjectSpatialTarget{old_handle, ObjectSpatialField::position},
        ObjectSpatialTarget{old_handle, ObjectSpatialField::orientation}, ObjectSpatialTarget{old_handle, ObjectSpatialField::scale}};
    ObjectAssignmentBatch batch;
    ASSERT_TRUE(capture_object_assignments(kernel::runtime(), kernel::strings(), propsets, texts, {}, {},
        primitive_versions, text_versions, {}, {}, batch, error, selected, selected))
        << error;
    batch.spatial[0].desired = {-0.0f, 12.0f, 3.0f};
    batch.spatial[1].desired = {1.0f, 0.0f, 0.0f};
    batch.spatial[2].desired = {2.0f, 3.0f, 4.0f};
    PreparedObjectAssignments prepared;
    ASSERT_TRUE(prepare_object_assignments(kernel::runtime(), kernel::strings(), propsets, texts, {}, {},
        primitive_versions, text_versions, batch, prepared, error, nullptr, selected))
        << error;
    const auto recorded = decode(encode(operations(prepared)));
    ASSERT_EQ(recorded.spatial.size(), 3u);
    prepared = {};
    restart(before, true);
    ASSERT_NE(first->handle(), old_handle);
    ASSERT_TRUE(replay(recorded, prepared)) << error;
    ASSERT_TRUE(publish(prepared));
    const auto* spatial = kernel::objects().components().find_spatial(first->handle());
    ASSERT_NE(spatial, nullptr);
    EXPECT_EQ(std::bit_cast<uint32_t>(spatial->position.x), 0x80000000u);
    EXPECT_EQ(spatial->position, batch.spatial[0].desired);
    EXPECT_EQ(spatial->orientation, batch.spatial[1].desired);
    EXPECT_EQ(spatial->scale, batch.spatial[2].desired);
    EXPECT_FALSE(replay(recorded, prepared));
    const auto saved = snapshot();
    restart(saved);
    spatial = kernel::objects().components().find_spatial(first->handle());
    ASSERT_NE(spatial, nullptr);
    EXPECT_EQ(std::bit_cast<uint32_t>(spatial->position.x), 0x80000000u);
    EXPECT_EQ(spatial->scale, batch.spatial[2].desired);
}

TEST_F(WorkspaceOperations, SpawnCodecBoundsBitsAndTruncation)
{
    WorkspaceObjectOperations input;
    input.profile = std::string{profile_name};
    input.owners.push_back({std::string{document_path}, *uuids::uuid::from_string(first_uuid), ObjectType::item});
    input.spawns.push_back({0, {{{0, 2, 3}, 0.5f}}, {{{-0.0f, 2, 3}, 0.5f}}});
    const auto bytes = encode(input);
    ASSERT_EQ(bytes[4], 1);
    const auto restored = decode(bytes);
    ASSERT_EQ(restored.spawns.size(), 1u);
    EXPECT_EQ(std::bit_cast<uint32_t>(restored.spawns[0].desired[0].position.x), 0x80000000u);
    EXPECT_EQ(encode(restored), bytes);
    for (size_t length = 0; length < bytes.size(); ++length) {
        const std::string_view truncated{bytes.data(), length};
        auto output = input;
        EXPECT_FALSE(decode_workspace_operations({&truncated, 1}, {&output, 1}, error));
        EXPECT_EQ(output, input);
    }
    for (int mode = 0; mode < 6; ++mode) {
        auto invalid = input;
        if (mode == 0) { invalid.spawns[0].owner = 1; }
        if (mode == 1) { invalid.spawns.push_back(invalid.spawns[0]); }
        if (mode == 2) { invalid.spawns[0].desired = invalid.spawns[0].expected; }
        if (mode == 3) { invalid.spawns[0].desired[0].orientation = std::numeric_limits<float>::infinity(); }
        if (mode == 4) { invalid.spawns[0].desired.resize(object_spawn_points_limit + 1); }
        if (mode == 5) { invalid.spawns.resize(object_spawn_owners_limit + 1, invalid.spawns[0]); }
        std::string output = "unchanged";
        EXPECT_FALSE(encode_workspace_operations({&invalid, 1}, {&output, 1}, error));
        EXPECT_EQ(output, "unchanged");
    }
    input.spawns[0].desired.clear();
    EXPECT_EQ(decode(encode(input)), input);
}

TEST_F(WorkspaceOperations, SpawnReplayRebindsUuidAndRejectsStaleExpectedArrays)
{
    auto& components = kernel::objects().components();
    const auto old_handle = first->handle();
    ASSERT_TRUE(components.set_position(old_handle, glm::vec3{0}));
    const std::array points{ObjectSpawnPoint{{0, 2, 3}, 0.5f}};
    ASSERT_TRUE(components.set_spawn_points(old_handle, points));
    const auto before = snapshot();
    const std::array selected{old_handle};
    ObjectAssignmentBatch batch;
    ASSERT_TRUE(capture_object_assignments(kernel::runtime(), kernel::strings(), propsets, texts, {}, {},
        primitive_versions, text_versions, {}, {}, batch, error, {}, {}, selected, selected))
        << error;
    batch.spawns[0].desired[0].position.x = -0.0f;
    PreparedObjectAssignments prepared;
    ASSERT_TRUE(prepare_object_assignments(kernel::runtime(), kernel::strings(), propsets, texts, {}, {},
        primitive_versions, text_versions, batch, prepared, error, nullptr, {}, selected))
        << error;
    const auto recorded = decode(encode(operations(prepared)));
    prepared = {};
    restart(before, true);
    ASSERT_NE(first->handle(), old_handle);
    ASSERT_TRUE(replay(recorded, prepared)) << error;
    ASSERT_TRUE(publish(prepared));
    const auto* geometry = kernel::objects().components().find_geometry(first->handle());
    ASSERT_NE(geometry, nullptr);
    EXPECT_EQ(std::bit_cast<uint32_t>(geometry->spawn_points[0].position.x), 0x80000000u);
    EXPECT_FALSE(replay(recorded, prepared));
}

TEST_F(WorkspaceOperations, PlacementCodecRejectsMalformedTargetsAndTruncation)
{
    WorkspaceObjectOperations valid;
    valid.profile = std::string{profile_name};
    valid.owners.push_back({std::string{document_path}, *uuids::uuid::from_string(first_uuid), ObjectType::item});
    valid.placement_items.push_back({std::string{document_path}, *uuids::uuid::from_string(second_uuid), ObjectType::item});
    valid.placements.push_back({0, 0, {0, 3}, {2, 3}});
    const auto bytes = encode(valid);
    ASSERT_EQ(static_cast<uint8_t>(bytes[4]), 1u);
    EXPECT_EQ(decode(bytes), valid);
    for (size_t count = 0; count < bytes.size(); ++count) {
        const std::string_view truncated{bytes.data(), count};
        auto output = valid;
        EXPECT_FALSE(decode_workspace_operations({&truncated, 1}, {&output, 1}, error)) << count;
        EXPECT_EQ(output, valid);
    }
    for (int mode = 0; mode < 10; ++mode) {
        auto invalid = valid;
        if (mode == 0) { invalid.placements[0].owner = 1; }
        if (mode == 1) { invalid.placements[0].item = 1; }
        if (mode == 2) { invalid.placement_items[0].uuid = {}; }
        if (mode == 3) { invalid.placement_items[0].path = "other.caf.json"; }
        if (mode == 4) { invalid.placement_items[0].type = ObjectType::creature; }
        if (mode == 5) { invalid.placements[0].desired = invalid.placements[0].expected; }
        if (mode == 6) { invalid.placements.resize(129, invalid.placements[0]); }
        if (mode == 7) { invalid.placement_items[0].uuid = invalid.owners[0].uuid; }
        if (mode == 8) { invalid.placements.clear(); }
        if (mode == 9) {
            invalid.placement_items.push_back(invalid.placement_items[0]);
            invalid.placements.push_back(invalid.placements[0]);
        }
        const std::array batch{valid, invalid};
        std::array<std::string, 2> output{"retained", "retained"};
        EXPECT_FALSE(encode_workspace_operations(batch, output, error)) << mode;
        EXPECT_EQ(output[0], "retained");
        EXPECT_EQ(output[1], "retained");
    }
}

TEST_F(WorkspaceOperations, PlacementReplayResolvesNestedUuidAfterRestart)
{
    auto* item = kernel::objects().make<Item>();
    item->uuid = *uuids::uuid::from_string("32345678-1234-4234-8234-123456789abc");
    auto* layout = kernel::objects().components().get_or_create_item_layout(item->handle());
    layout->inventory_width = layout->inventory_height = 1;
    auto* grid = kernel::objects().components().get_or_create_inventory(*first, 1, 4, 4);
    ASSERT_TRUE(grid->add_item(item));
    bind_identities();
    const auto source = snapshot();
    const InventoryPlacementTarget target{first->handle(), item->handle()};
    auto batch = capture({}, {});
    batch.placements.resize(1);
    ASSERT_TRUE(capture_inventory_assignment_rows(kernel::runtime(), texts, text_versions, {&target, 1}, {&target, 1}, batch.placements, error)) << error;
    batch.placements[0].desired.x = 2;
    PreparedObjectAssignments prepared;
    ASSERT_TRUE(prepare_object_assignments(kernel::runtime(), kernel::strings(), propsets, texts, {}, {}, primitive_versions, text_versions,
        batch, prepared, error, nullptr, {}, {}, {}, {&target, 1}))
        << error;
    const auto recorded = decode(encode(operations(prepared)));
    ASSERT_EQ(recorded.placements.size(), 1u);
    ASSERT_EQ(recorded.placement_items.size(), 1u);
    EXPECT_EQ(recorded.placement_items[0].uuid, item->uuid);
    prepared = {};
    restart(source, true);
    ASSERT_NE(first->handle(), target.owner);
    grid = kernel::objects().components().find_inventory(*first);
    ASSERT_NE(grid, nullptr);
    ASSERT_EQ(grid->items.size(), 1u);
    const auto new_item = grid->items[0].item.as<ObjectHandle>();
    ASSERT_NE(new_item, target.item);
    layout = kernel::objects().components().get_or_create_item_layout(new_item);
    layout->inventory_width = layout->inventory_height = 1;
    ASSERT_TRUE(grid->instantiate());
    auto wrong_member = recorded;
    wrong_member.placement_items[0].uuid = second->uuid;
    EXPECT_FALSE(replay(wrong_member, prepared));
    EXPECT_FALSE(prepared.ready());
    auto wrong_owner = recorded;
    wrong_owner.owners[0].uuid = second->uuid;
    EXPECT_FALSE(replay(wrong_owner, prepared));
    EXPECT_FALSE(prepared.ready());
    ASSERT_TRUE(replay(recorded, prepared)) << error;
    ASSERT_TRUE(publish(prepared));
    EXPECT_EQ(grid->items[0].pos_x, 2u);
    EXPECT_EQ(grid->items[0].item.as<ObjectHandle>(), new_item);
    EXPECT_FALSE(replay(recorded, prepared));
    EXPECT_EQ(grid->items[0].pos_x, 2u);
}

TEST_F(WorkspaceOperations, PlacementHistoryAndOperationCommitTogetherAndSurviveStoreReopen)
{
    auto* member = kernel::objects().make<Item>();
    member->uuid = *uuids::uuid::from_string("32345678-1234-4234-8234-123456789abc");
    auto* layout = kernel::objects().components().get_or_create_item_layout(member->handle());
    layout->inventory_width = layout->inventory_height = 1;
    auto* grid = kernel::objects().components().get_or_create_inventory(*first, 1, 4, 4);
    ASSERT_TRUE(grid->add_item(member));
    bind_identities();
    const auto original = snapshot();
    const auto source = original.dump();
    WorkspaceStore store;
    WorkspaceStream stream;
    start_store(store, source, stream);
    ObjectHistory history;
    std::vector<ObjectHistoryReference> expired;
    ASSERT_TRUE(bind_object_history(propsets, texts, history, expired, error)) << error;
    const ObjectHistoryStreamRegistration registration{stream.number, 0};
    ASSERT_TRUE(register_object_history_streams(history, {&registration, 1}, error)) << error;
    const InventoryPlacementTarget target{first->handle(), member->handle()};
    auto batch = capture({}, {});
    batch.placements.resize(1);
    ASSERT_TRUE(capture_inventory_assignment_rows(kernel::runtime(), texts, text_versions, {&target, 1}, {&target, 1}, batch.placements, error)) << error;
    batch.placements[0].desired.x = 2;
    PreparedObjectHistory prepared;
    ASSERT_TRUE(prepare_object_history_edits(kernel::runtime(), kernel::strings(), propsets, texts, {}, {},
        primitive_versions, text_versions, history, {stream.number, 1}, batch, {}, prepared, error, nullptr, {}, {}, {}, {&target, 1}))
        << error;
    WorkspaceHistoryChanges durable;
    ASSERT_TRUE(prepare_workspace_history(kernel::runtime(), propsets, texts, identities, history, prepared, durable, error)) << error;
    WorkspaceOperationCommit request;
    request.request = {store.token(), stream.number, 1, nw::server::detail::workspace_digest(durable.encoded_operations)};
    request.documents.push_back({std::string{document_path}, nw::server::detail::workspace_digest(source), workspace_document_limit});
    request.operations = durable.encoded_operations;
    request.history = durable.history;
    WorkspaceOutcome outcome;
    ASSERT_TRUE(store.commit_operations({&request, 1}, {&outcome, 1}, error)) << error;
    ASSERT_EQ(outcome.status, WorkspaceOutcomeStatus::committed);
    EXPECT_EQ(snapshot(), original);
    prepared = {}; // Simulate loss before native publication.
    store.close();
    restart(original);
    ASSERT_TRUE(store.open_for_recovery(project, error)) << error;
    std::vector<WorkspaceRecoveryRecord> records;
    ASSERT_TRUE(store.read_recovery_records(0, 16, records, error)) << error;
    ASSERT_EQ(records.size(), 1u);
    EXPECT_EQ(records[0].operations, request.operations);
    grid = kernel::objects().components().find_inventory(*first);
    ASSERT_NE(grid, nullptr);
    ASSERT_EQ(grid->items.size(), 1u);
    const auto rebound = grid->items[0].item.as<ObjectHandle>();
    ASSERT_NE(rebound, target.item);
    layout = kernel::objects().components().get_or_create_item_layout(rebound);
    layout->inventory_width = layout->inventory_height = 1;
    ASSERT_TRUE(grid->instantiate());
    PreparedObjectAssignments replayed;
    ASSERT_TRUE(replay(decode(records[0].operations), replayed, records[0].paths)) << error;
    ASSERT_TRUE(publish(replayed));
    EXPECT_EQ(grid->items[0].pos_x, 2u);
    ASSERT_TRUE(store.complete_recovery(records[0].commit, error)) << error;
    WorkspaceHistoryRetirement retirement{stream.number, 1, durable.history[0].events};
    auto wrong = retirement;
    wrong.expected_events += "wrong";
    EXPECT_FALSE(store.retire_history_entries({&wrong, 1}, error));
    ASSERT_TRUE(store.retire_history_entries({&retirement, 1}, error)) << error;
}

TEST(WorkspaceMembershipCodec, RoundTripsMembershipAndCoupledTilesWithoutLiveHandles)
{
    WorkspaceObjectOperations record;
    record.profile = "nwn1";
    record.owners = {{"shared/areas/a.caf.json", {}, ObjectType::area}};
    record.memberships = {{0, *uuids::uuid::from_string("12345678-1234-4234-8234-123456789abc"),
        ObjectType::door, WorkspaceCollection::doors, 2, true, R"({"future":"kept"})"}};
    std::string error;
    for (int mode = 0; mode < 4; ++mode) {
        if (mode == 1) { record.memberships[0].before_attached = false; }
        if (mode == 2) {
            record.tile_fields = {{{"nwn1.terrain.Tile", "id", {-1, 100}}, AreaTileField::id}};
            record.tile_grids = {{0, 1, 1, Resref{"ttr01"}}};
            record.tiles = {{0, 0, 0, 0, -1}};
        }
        if (mode == 3) { record.memberships.clear(); } // Legacy tile-only encoding remains v7.
        std::string encoded;
        ASSERT_TRUE(encode_workspace_operations({&record, 1}, {&encoded, 1}, error)) << error;
        ASSERT_GT(encoded.size(), 8u);
        EXPECT_EQ(static_cast<uint8_t>(encoded[4]), 1u);
        const std::string_view wire = encoded;
        WorkspaceObjectOperations decoded;
        ASSERT_TRUE(decode_workspace_operations({&wire, 1}, {&decoded, 1}, error)) << error;
        EXPECT_EQ(decoded, record);
        for (size_t end = 0; end < encoded.size(); ++end) {
            const auto truncated = wire.substr(0, end);
            EXPECT_FALSE(decode_workspace_operations({&truncated, 1}, {&decoded, 1}, error)) << end;
            EXPECT_EQ(decoded, record);
        }
    }
}

TEST(WorkspaceMembershipCodec, RejectsInvalidMembershipTablesAtomically)
{
    WorkspaceObjectOperations record;
    record.profile = "nwn1";
    record.owners = {{"shared/areas/a.caf.json", {}, ObjectType::area}};
    record.memberships = {{0, *uuids::uuid::from_string("12345678-1234-4234-8234-123456789abc"),
        ObjectType::door, WorkspaceCollection::doors, 2, true, "{}"}};
    for (int mode = 0; mode < 8; ++mode) {
        auto bad = record;
        if (mode == 0) { bad.memberships[0].owner = 1; }
        if (mode == 1) { bad.memberships[0].uuid = {}; }
        if (mode == 2) { bad.memberships[0].type = ObjectType::creature; }
        if (mode == 3) { bad.memberships[0].collection = WorkspaceCollection::inventory; }
        if (mode == 4) { bad.memberships[0].archive.clear(); }
        if (mode == 5) { bad.memberships.push_back(bad.memberships[0]); }
        if (mode == 6) { bad.memberships[0].archive.assign(workspace_operation_limit, 'x'); }
        if (mode == 7) { bad.owners[0].type = ObjectType::creature; }
        std::string encoded = "retained", error;
        EXPECT_FALSE(encode_workspace_operations({&bad, 1}, {&encoded, 1}, error)) << mode;
        EXPECT_EQ(encoded, "retained");
    }
}

TEST_F(WorkspaceOperations, FieldReplayRejectsMembershipInsteadOfApplyingPartialRecord)
{
    WorkspaceObjectOperations record;
    record.profile = std::string{profile_name};
    record.owners = {{std::string{document_path}, {}, ObjectType::area}};
    record.memberships = {{0, first->uuid, ObjectType::item, WorkspaceCollection::items, 0, true, "{}"}};
    ASSERT_TRUE(validate_workspace_operations({&record, 1}, error)) << error;
    PreparedObjectAssignments prepared;
    const auto size = area->items.size();
    EXPECT_FALSE(replay(record, prepared));
    EXPECT_NE(error.find("lifecycle coordinator"), std::string::npos);
    EXPECT_EQ(area->items.size(), size);
}

TEST_F(WorkspaceOperations, DependencyCodecPreservesValuesAndRejectsMalformedRowsAtomically)
{
    PreparedObjectAssignments prepared;
    const auto captured = mixed(prepared);
    prepared = {};
    WorkspaceObjectOperations input;
    input.profile = captured.profile;
    const auto owner = std::ranges::find(captured.owners, ObjectType::item, &WorkspaceObjectTarget::type);
    ASSERT_NE(owner, captured.owners.end());
    input.owners.push_back(*owner);
    input.spatial.push_back({0, ObjectSpatialField::position, glm::vec3{0.0f}, glm::vec3{1.0f}});
    const auto legacy = encode(input);
    ASSERT_EQ(legacy[4], 1);
    for (const auto name : {"cells", "phase", "enabled"}) {
        const auto field = std::ranges::find(captured.primitive_fields, name, [](const auto& row) { return row.field.name; });
        ASSERT_NE(field, captured.primitive_fields.end());
        input.primitive_fields.push_back(*field);
        input.dependencies.fields.push_back({0, uint32_t(input.primitive_fields.size() - 1), 1});
        input.dependencies.elements.push_back(0);
    }
    input.dependencies.expected.integers = {INT32_MIN};
    input.dependencies.expected.reals = {-0.0f};
    input.dependencies.expected.booleans = {1};
    const auto wire = encode(input);
    ASSERT_FALSE(wire.empty()) << error;
    EXPECT_EQ(wire[4], 1);
    const auto restored = decode(wire);
    EXPECT_EQ(restored, input);
    ASSERT_EQ(restored.dependencies.expected.reals.size(), 1);
    EXPECT_EQ(std::bit_cast<uint32_t>(restored.dependencies.expected.reals[0]), 0x80000000u);
    EXPECT_EQ(encode(restored), wire);
    EXPECT_FALSE(replay(restored, prepared)); // Mismatched dependency expectations must reject replay.
    for (size_t size = 0; size < wire.size(); ++size) {
        std::string_view truncated{wire.data(), size};
        auto retained = input;
        EXPECT_FALSE(decode_workspace_operations({&truncated, 1}, {&retained, 1}, error)) << size;
        EXPECT_EQ(retained, input);
    }
    const auto rejects = [&](const WorkspaceObjectOperations& bad) {
        std::string retained = "unchanged";
        EXPECT_FALSE(encode_workspace_operations({&bad, 1}, {&retained, 1}, error));
        EXPECT_EQ(retained, "unchanged");
    };
    auto bad = input;
    bad.dependencies.fields[0].owner = 1;
    rejects(bad);
    bad = input;
    bad.dependencies.fields[0].field = 3;
    rejects(bad);
    bad = input;
    bad.dependencies.fields[0].count = 0;
    rejects(bad);
    bad = input;
    bad.dependencies.elements[0] = 8;
    rejects(bad);
    bad = input;
    bad.dependencies.expected.booleans[0] = 2;
    rejects(bad);
    bad = input;
    bad.dependencies.expected.integers.clear();
    rejects(bad);
    bad = input;
    bad.dependencies.fields.push_back(bad.dependencies.fields[0]);
    bad.dependencies.elements.push_back(0);
    bad.dependencies.expected.integers.push_back(1);
    rejects(bad);
    bad = input;
    bad.primitives.push_back({0, 0, 1});
    bad.elements = {0};
    bad.before.integers = {0};
    bad.after.integers = {1};
    rejects(bad);
    bad = input;
    bad.dependencies.elements.resize(propset_assignment_elements_limit + 1);
    rejects(bad);
    bad = input;
    bad.spatial.clear();
    rejects(bad);
    input.dependencies = {};
    input.primitive_fields.clear();
    EXPECT_EQ(encode(input), legacy);
}

TEST_F(WorkspaceOperations, DependenciesRebindAfterRestartAndRejectChangedExpectedValues)
{
    const auto checkpoint = snapshot();
    PreparedObjectAssignments prepared;
    const auto captured = mixed(prepared);
    prepared = {};
    WorkspaceObjectOperations input;
    input.profile = captured.profile;
    const auto owner = std::ranges::find(captured.owners, ObjectType::item, &WorkspaceObjectTarget::type);
    ASSERT_NE(owner, captured.owners.end());
    input.owners.push_back(*owner);
    for (const auto name : {"charge", "cells"}) {
        const auto field = std::ranges::find(captured.primitive_fields, name, [](const auto& row) { return row.field.name; });
        ASSERT_NE(field, captured.primitive_fields.end());
        input.primitive_fields.push_back(*field);
    }
    input.primitives = {{0, 0, 1}};
    input.elements = {0};
    input.before.integers = {checkpoint["items"][0][std::string{schema_name}]["charge"].get<int32_t>()};
    input.after.integers = {17};
    input.dependencies.fields = {{0, 1, 2}};
    input.dependencies.elements = {2, 6};
    input.dependencies.expected.integers = {0, 0};
    const auto wire = encode(input);
    const auto original_handle = first->handle();
    restart(checkpoint, true, true);
    ASSERT_NE(first->handle(), original_handle);
    const auto before = snapshot();
    auto bad = decode(wire);
    bad.dependencies.expected.integers[1] = 7;
    EXPECT_FALSE(replay(bad, prepared));
    EXPECT_EQ(snapshot(), before);
    EXPECT_TRUE(primitive_versions.rows().empty());
    bad = decode(wire);
    bad.owners[0].uuid = *uuids::uuid::from_string("ffffffff-ffff-4fff-8fff-ffffffffffff");
    EXPECT_FALSE(replay(bad, prepared));
    EXPECT_EQ(snapshot(), before);
    ASSERT_TRUE(replay(decode(wire), prepared)) << error;
    ObjectAssignmentEffects effects;
    ASSERT_TRUE(publish_object_assignments(kernel::runtime(), kernel::strings(), primitive_versions, text_versions, std::move(prepared), effects));
    ASSERT_EQ(effects.dependencies.fields.size(), 1);
    EXPECT_EQ(effects.dependencies.fields[0].target.owner, first->handle());
    EXPECT_EQ(effects.dependencies.elements, (std::vector<uint32_t>{2, 6}));
    EXPECT_EQ(effects.dependencies.expected.integers, (std::vector<int32_t>{0, 0}));
    EXPECT_EQ(effects.dependencies.versions, (std::vector<uint64_t>{1, 1}));
    ASSERT_EQ(primitive_versions.rows().size(), 1); // Only charge is written.
    EXPECT_EQ(primitive_versions.rows()[0].target, primitive("charge").target);
    EXPECT_FALSE(replay(decode(wire), prepared)); // Changed write expectation.
}

TEST_F(WorkspaceOperations, StorageMembershipExcludesReadOnlyDependencyDocuments)
{
    area->items.pop_back();
    bind_identities();
    constexpr std::string_view dependency_path = "blueprints/dependency.uti.json";
    Json json;
    const auto serialize_item = static_cast<bool (*)(const Item*, Json&, SerializationProfile)>(&serialize);
    ASSERT_TRUE(serialize_item(second, json, SerializationProfile::blueprint));
    const auto bytes = json.dump();
    const WorkspaceIdentitySource source{{second->handle(), 2, SerializationProfile::blueprint}, dependency_path, bytes};
    PreparedWorkspaceIdentities identities_token;
    ASSERT_TRUE(prepare_workspace_identities(kernel::objects(), world, {&source, 1}, identities_token, error)) << error;
    std::vector<WorkspaceDocumentIdentities> added(1);
    ASSERT_TRUE(publish_workspace_identities(kernel::objects(), world, std::move(identities_token), added));
    identities.push_back(std::move(added.front()));
    const auto write_field = primitive("charge");
    const auto read_field = primitive("charge", second->handle());
    auto batch = capture({&write_field, 1}, {});
    primitive_grants.push_back(read_field);
    std::ranges::sort(primitive_grants, {}, &PropsetRequestedField::target);
    ASSERT_TRUE(capture_propset_dependencies(kernel::runtime(), propsets, primitive_grants, primitive_versions,
        {&read_field, 1}, batch.dependencies, error))
        << error;
    batch.propsets.desired.integers[0] = 19;
    PreparedObjectAssignments prepared;
    ASSERT_TRUE(prepare(batch, prepared)) << error;
    const auto recorded = operations(prepared);
    prepared = {};
    const auto decoded = decode(encode(recorded));
    const std::array both_paths{std::string{document_path}, std::string{dependency_path}};
    EXPECT_FALSE(replay(decoded, prepared, both_paths));
    EXPECT_NE(error.find("no written owner"), std::string::npos);
    const std::array only_read{std::string{dependency_path}};
    EXPECT_FALSE(replay(decoded, prepared, only_read));
    ASSERT_TRUE(replay(decoded, prepared)) << error; // Default is only the written CAF.
    ASSERT_TRUE(publish(prepared));
    Json preserved;
    ASSERT_TRUE(serialize_item(second, preserved, SerializationProfile::blueprint));
    EXPECT_EQ(preserved, json);
}

TEST_F(WorkspaceOperations, CapturesMixedRecordEffectsWithPersistentOwnersAndSchemaNames)
{
    const std::array primitives{primitive("charge")};
    const std::array selected{text("label")};
    auto batch = capture(primitives, selected);
    const auto target = primitive("records").target;
    ASSERT_TRUE(capture_propset_record_assignments(kernel::runtime(), propsets, {&target, 1}, primitive_versions,
        {&target, 1}, batch.records, error))
        << error;
    batch.propsets.desired.integers[0] = 37;
    batch.localized[0].desired = "Record owner";
    auto& desired = batch.records.fields[0].desired;
    desired.total = desired.count = 1;
    desired.integers = {19};
    desired.reals = {-0.0f};
    PreparedObjectAssignments prepared;
    ASSERT_TRUE(prepare_object_assignments(kernel::runtime(), kernel::strings(), propsets, texts, primitive_grants, text_grants,
        primitive_versions, text_versions, batch, prepared, error, nullptr, {}, {}, {}, {}, nullptr, {}, {}, {},
        ObjectAssignmentOrigin::edit, {&target, 1}))
        << error;
    const auto native_before = snapshot();
    const auto durable = operations(prepared);
    EXPECT_EQ(snapshot(), native_before);
    ASSERT_EQ(durable.records.size(), 1);
    ASSERT_EQ(durable.record_fields.size(), 1);
    EXPECT_EQ(durable.record_fields[0].schema, schema_name);
    EXPECT_EQ(durable.record_fields[0].field, "records");
    EXPECT_EQ(durable.record_fields[0].record_schema, "workspace_operations_test.propsets.Entry");
    EXPECT_EQ(durable.owners[durable.records[0].owner].path, document_path);
    EXPECT_EQ(durable.owners[durable.records[0].owner].uuid, *uuids::uuid::from_string(first_uuid));
    EXPECT_FALSE(durable.primitives.empty());
    EXPECT_FALSE(durable.localized.empty());
    EXPECT_EQ(durable.records[0].desired.integers, desired.integers);
    const auto bytes = encode(durable);
    EXPECT_EQ(bytes[4], 1);
    EXPECT_EQ(decode(bytes), durable);
    const auto source = native_before.dump();
    const WorkspaceIdentitySource identity{{area->handle(), 1, SerializationProfile::instance}, document_path, source};
    WorkspaceCheckpointSources sources, after_sources;
    ASSERT_TRUE(prepare_workspace_checkpoint_sources(kernel::objects(), world, {&identity, 1}, identities, sources, error)) << error;
    ASSERT_TRUE(prepare_workspace_checkpoint_sources(kernel::objects(), world, {&identity, 1}, identities, after_sources, error)) << error;
    PreparedWorkspaceCheckpointUpdates checkpoint;
    ASSERT_TRUE(prepare_workspace_checkpoint_updates(kernel::runtime(), kernel::strings(), identities, durable, sources, checkpoint, error)) << error;
    auto malformed = durable;
    malformed.record_fields[0].columns[0].name = "missing";
    PreparedWorkspaceCheckpointUpdates rejected;
    EXPECT_FALSE(prepare_workspace_checkpoint_updates(kernel::runtime(), kernel::strings(), identities, malformed, sources, rejected, error));
    ASSERT_TRUE(publish(prepared));
    PropsetRecordAssignmentBatch current;
    ASSERT_TRUE(capture_propset_record_assignments(kernel::runtime(), propsets, {&target, 1}, primitive_versions,
        {&target, 1}, current, error))
        << error;
    EXPECT_EQ(current.fields[0].expected, desired);
    PreparedObjectAssignments replayed;
    EXPECT_FALSE(replay(durable, replayed)); // Already applied before-values conflict.
    const auto expected_snapshot = snapshot();
    ASSERT_TRUE(publish_workspace_checkpoint_updates(sources, std::move(checkpoint)));
    ASSERT_TRUE(overlay_workspace_operations(kernel::runtime(), kernel::strings(), identities, durable, after_sources, error)) << error;
    const WorkspaceDirtyDocument dirty{std::string{document_path}, nw::server::detail::workspace_digest(source), 1, 1, workspace_document_limit};
    for (const auto* staged : {&sources, &after_sources}) {
        std::vector<WorkspaceChange> changes;
        ASSERT_TRUE(encode_workspace_checkpoint_sources({&dirty, 1}, *staged, changes, error)) << error;
        ASSERT_EQ(changes.size(), 1);
        EXPECT_EQ(Json::parse(changes[0].bytes).dump(), expected_snapshot.dump());
    }

    WorkspaceObjectOperations reverse_records;
    reverse_records.profile = durable.profile;
    reverse_records.owners = durable.owners;
    reverse_records.record_fields = durable.record_fields;
    reverse_records.records = durable.records;
    std::swap(reverse_records.records[0].expected, reverse_records.records[0].desired);
    PreparedWorkspaceCheckpointUpdates reverse_checkpoint;
    ASSERT_TRUE(prepare_workspace_checkpoint_updates(kernel::runtime(), kernel::strings(), identities, reverse_records,
        sources, reverse_checkpoint, error))
        << error;
    auto wrong_values = reverse_records;
    ++wrong_values.records[0].expected.integers[0];
    EXPECT_FALSE(prepare_workspace_checkpoint_updates(kernel::runtime(), kernel::strings(), identities, wrong_values,
        sources, rejected, error));
    ASSERT_TRUE(publish_workspace_checkpoint_updates(sources, std::move(reverse_checkpoint)));
    std::vector<WorkspaceChange> reversed_changes;
    ASSERT_TRUE(encode_workspace_checkpoint_sources({&dirty, 1}, sources, reversed_changes, error)) << error;
    auto expected_reversed = expected_snapshot;
    expected_reversed["items"][0][std::string{schema_name}]["records"] = Json::array();
    EXPECT_EQ(Json::parse(reversed_changes[0].bytes).dump(), expected_reversed.dump());
    const auto old_handle = first->handle();
    restart(native_before, true, true);
    ASSERT_NE(first->handle(), old_handle);
    const auto restarted_before = snapshot();
    auto invalid = durable;
    invalid.record_fields[0].columns[0].name = "changed";
    EXPECT_FALSE(replay(invalid, replayed));
    EXPECT_EQ(snapshot(), restarted_before);
    EXPECT_TRUE(primitive_versions.rows().empty());
    ASSERT_TRUE(replay(decode(bytes), replayed)) << error;
    EXPECT_EQ(snapshot(), restarted_before); // Preparation does not publish.
    ASSERT_TRUE(publish(replayed));
    auto expected_replayed = restarted_before;
    expected_replayed["items"][1]["object"]["name"] = expected_snapshot["items"][0]["object"]["name"];
    auto& restored_state = expected_replayed["items"][1][std::string{schema_name}];
    const auto& committed_state = expected_snapshot["items"][0][std::string{schema_name}];
    for (const auto name : {"charge", "inscription", "records"}) {
        restored_state[name] = committed_state[name];
    }
    EXPECT_EQ(snapshot(), expected_replayed);
    const auto restored_target = primitive("records").target;
    ASSERT_TRUE(capture_propset_record_assignments(kernel::runtime(), propsets, {&restored_target, 1}, primitive_versions,
        {&restored_target, 1}, current, error))
        << error;
    EXPECT_EQ(current.fields[0].expected, desired);
    EXPECT_TRUE(std::signbit(current.fields[0].expected.reals[0]));
    EXPECT_FALSE(replay(durable, replayed));
}

TEST_F(WorkspaceOperations, RecordCollectionsAndHistoryRecoverFromJournalThenCheckpoint)
{
    const auto original = snapshot();
    const auto source = original.dump();
    const auto old_handle = first->handle();
    WorkspaceStore store;
    WorkspaceStream stream;
    start_store(store, source, stream);
    ObjectHistory history;
    std::vector<ObjectHistoryReference> expired;
    ASSERT_TRUE(bind_object_history(propsets, texts, history, expired, error)) << error;
    const ObjectHistoryStreamRegistration registration{stream.number, 0};
    ASSERT_TRUE(register_object_history_streams(history, {&registration, 1}, error)) << error;
    const auto target = primitive("records").target;
    auto batch = capture({}, {});
    ASSERT_TRUE(capture_propset_record_assignments(kernel::runtime(), propsets, {&target, 1}, primitive_versions,
        {&target, 1}, batch.records, error))
        << error;
    auto& desired = batch.records.fields[0].desired;
    desired.total = desired.count = 2;
    desired.integers = {17, 23};
    desired.reals = {-0.0f, 1.25f};
    PreparedObjectHistory prepared;
    ASSERT_TRUE(prepare_object_history_edits(kernel::runtime(), kernel::strings(), propsets, texts, {}, {},
        primitive_versions, text_versions, history, {stream.number, 1}, batch, {}, prepared, error,
        nullptr, {}, {}, {}, {}, nullptr, {}, {}, {&target, 1}))
        << error;
    WorkspaceHistoryChanges durable;
    ASSERT_TRUE(prepare_workspace_history(kernel::runtime(), propsets, texts, identities, history, prepared, durable, error)) << error;
    WorkspaceOperationCommit request;
    request.request = {store.token(), stream.number, 1, nw::server::detail::workspace_digest(durable.encoded_operations)};
    request.documents.push_back({std::string{document_path}, nw::server::detail::workspace_digest(source), workspace_document_limit});
    request.operations = durable.encoded_operations;
    request.history = durable.history;
    WorkspaceOutcome outcome;
    ASSERT_TRUE(store.commit_operations({&request, 1}, {&outcome, 1}, error)) << error;
    ASSERT_EQ(outcome.status, WorkspaceOutcomeStatus::committed);
    ASSERT_TRUE(store.commit_operations({&request, 1}, {&outcome, 1}, error)) << error;
    EXPECT_EQ(store.commit_sequence(), 1);
    EXPECT_EQ(snapshot(), original);
    EXPECT_EQ(nw::server::detail::read_workspace_file(project / fs::path{document_path}, workspace_document_limit), source);
    prepared = {}; // Durable acceptance survived; native publication never happened.
    store.close();
    restart(original, true, true);
    ASSERT_NE(first->handle(), old_handle);
    ASSERT_TRUE(store.open_for_recovery(project, error)) << error;
    EXPECT_TRUE(store.fenced());
    std::vector<WorkspaceRecoveryRecord> records;
    ASSERT_TRUE(store.read_recovery_records(0, 16, records, error)) << error;
    ASSERT_EQ(records.size(), 1);
    EXPECT_EQ(records[0].operations, request.operations);
    PreparedObjectAssignments replayed;
    ASSERT_TRUE(replay(decode(records[0].operations), replayed, records[0].paths)) << error;
    ASSERT_TRUE(publish(replayed));
    const auto restored_target = primitive("records").target;
    PropsetRecordAssignmentBatch restored;
    ASSERT_TRUE(capture_propset_record_assignments(kernel::runtime(), propsets, {&restored_target, 1}, primitive_versions,
        {&restored_target, 1}, restored, error))
        << error;
    EXPECT_EQ(restored.fields[0].expected, desired);
    EXPECT_TRUE(std::signbit(restored.fields[0].expected.reals[0]));
    EXPECT_FALSE(replay(decode(records[0].operations), replayed, records[0].paths));
    ASSERT_TRUE(store.complete_recovery(records[0].commit, error)) << error;
    const auto saved = snapshot();
    const WorkspaceChange checkpoint{std::string{document_path}, nw::server::detail::workspace_digest(source), saved.dump()};
    ASSERT_TRUE(store.stage_checkpoint(1, {&checkpoint, 1}, error)) << error;
    ASSERT_TRUE(store.drain_pending_files(error)) << error;
    EXPECT_EQ(store.files_sequence(), 1);
    EXPECT_EQ(nw::server::detail::read_workspace_file(project / fs::path{document_path}, workspace_document_limit), checkpoint.bytes);
    ASSERT_TRUE(store.query_outcomes({&request.request, 1}, {&outcome, 1}, error)) << error;
    EXPECT_EQ(outcome.status, WorkspaceOutcomeStatus::committed);
    store.close();
    restart(saved, false, true);
    EXPECT_EQ(snapshot(), saved);
    ASSERT_TRUE(store.open(project, error)) << error;
    EXPECT_FALSE(store.fenced());
    WorkspaceHistoryRetirement retirement{stream.number, 1, durable.history[0].events};
    auto wrong = retirement;
    wrong.expected_events += "wrong";
    EXPECT_FALSE(store.retire_history_entries({&wrong, 1}, error));
    ASSERT_TRUE(store.retire_history_entries({&retirement, 1}, error)) << error;
}

TEST_F(WorkspaceOperations, RecordCodecPreservesReflectedValuesAndRejectsMalformedRows)
{
    WorkspaceObjectOperations input;
    input.profile = std::string{profile_name};
    input.owners.push_back({std::string{document_path}, *uuids::uuid::from_string(first_uuid), ObjectType::item});
    WorkspaceRecordDescriptor descriptor;
    descriptor.schema = std::string{schema_name};
    descriptor.field = "collection";
    descriptor.record_schema = "independent.Record";
    descriptor.object_type = ObjectType::item;
    descriptor.columns = {
        {"id", "int", "int", smalls::DataValueType::integer},
        {"weight", "float", "float", smalls::DataValueType::floating},
        {"active", "bool", "bool", smalls::DataValueType::boolean},
        {"asset", "ResRef", "ResRef", smalls::DataValueType::resref}};
    input.record_fields.push_back(descriptor);
    WorkspaceRecordOperation row;
    row.expected = {1, {19}, {-0.0f}, {1}, {"asset_a"}};
    row.desired = {2, {20, 21}, {0.0f, 2.0f}, {0, 1}, {"asset_b", ""}};
    input.records.push_back(row);
    PreparedObjectAssignments replayed;
    EXPECT_FALSE(replay(input, replayed));
    EXPECT_NE(error.find("Workspace record field description changed"), std::string::npos);
    const auto bytes = encode(input);
    ASSERT_FALSE(bytes.empty());
    EXPECT_EQ(bytes[4], 1);
    EXPECT_EQ(decode(bytes), input);
    EXPECT_EQ(encode(decode(bytes)), bytes);
    EXPECT_TRUE(std::signbit(decode(bytes).records[0].expected.reals[0]));
    auto signed_zero = input;
    signed_zero.records[0].desired = signed_zero.records[0].expected;
    signed_zero.records[0].desired.reals[0] = 0.0f;
    EXPECT_EQ(encode(decode(encode(signed_zero))), encode(signed_zero));
    PreparedObjectAssignments prepared;
    auto mixed_record = mixed(prepared);
    prepared = {};
    const auto legacy_bytes = encode(mixed_record);
    mixed_record.record_fields = input.record_fields;
    mixed_record.records = input.records;
    EXPECT_EQ(decode(encode(mixed_record)), mixed_record);
    mixed_record.record_fields.clear();
    mixed_record.records.clear();
    EXPECT_EQ(encode(mixed_record), legacy_bytes);

    for (size_t length = 0; length < bytes.size(); ++length) {
        const std::string_view truncated{bytes.data(), length};
        auto output = input;
        EXPECT_FALSE(decode_workspace_operations({&truncated, 1}, {&output, 1}, error));
        EXPECT_EQ(output, input);
    }
    for (int mode = 0; mode < 13; ++mode) {
        auto invalid = input;
        if (mode == 0) { invalid.records[0].owner = 1; }
        if (mode == 1) { invalid.records[0].field = 1; }
        if (mode == 2) { invalid.records.push_back(invalid.records[0]); }
        if (mode == 3) { invalid.records[0].desired = invalid.records[0].expected; }
        if (mode == 4) { invalid.records[0].desired.booleans[0] = 2; }
        if (mode == 5) { invalid.records[0].desired.strings[0] = "UPPER"; }
        if (mode == 6) { invalid.records[0].desired.strings[0] = std::string{"a\0b", 3}; }
        if (mode == 7) { invalid.records[0].desired.count = 3; }
        if (mode == 8) { invalid.record_fields[0].columns[0].offset = 1; }
        if (mode == 9) { invalid.record_fields[0].columns[0].type = smalls::DataValueType::object; }
        if (mode == 10) { invalid.record_fields[0].object_type = ObjectType::creature; }
        if (mode == 11) {
            invalid.record_fields.push_back(descriptor);
            invalid.record_fields.back().field = "unused";
        }
        if (mode == 12) { invalid.records[0].desired.reals[0] = std::numeric_limits<float>::infinity(); }
        SCOPED_TRACE(mode);
        std::string output = "retained";
        EXPECT_FALSE(encode_workspace_operations({&invalid, 1}, {&output, 1}, error));
        EXPECT_EQ(output, "retained");
    }
    // A single column can consume the full combined assignment budget.
    auto large = input;
    large.record_fields[0].columns.resize(1);
    large.records[0].expected = {};
    large.records[0].desired = {};
    large.records[0].desired.count = propset_assignment_elements_limit;
    large.records[0].desired.integers.resize(propset_assignment_elements_limit, 7);
    EXPECT_EQ(decode(encode(large)), large);
    large.records[0].desired.integers.push_back(8);
    ++large.records[0].desired.count;
    EXPECT_FALSE(validate_workspace_operations({&large, 1}, error));
}

TEST_F(WorkspaceOperations, ProfileArchiveAdapterNormalizesLoadingAndCheckpointSourcesWithoutChangingDigest)
{
    auto& runtime = kernel::runtime();
    EXPECT_FALSE(runtime.profile_archive_migration_available());
    EXPECT_FALSE(runtime.register_profile_archive_migration("foreign", normalize_test_archives, error));
    ASSERT_TRUE(runtime.register_profile_archive_migration(profile_name, normalize_test_archives, error)) << error;
    EXPECT_FALSE(runtime.register_profile_archive_migration(profile_name, normalize_test_archives, error));
    auto legacy = snapshot();
    legacy["legacy_comment"] = legacy["comments"];
    legacy.erase("comments");
    legacy["items"][0]["legacy_charge"] = 73;
    legacy["items"][0][std::string{schema_name}].erase("charge");
    const auto bytes = legacy.dump();
    const auto unchanged_source = legacy;
    const auto loaded = object_from_component_propset_json(first, legacy["items"][0], &runtime, SerializationProfile::instance);
    ASSERT_TRUE(loaded) << loaded.error;
    EXPECT_EQ(legacy, unchanged_source);
    auto expected = snapshot();
    EXPECT_EQ(expected["items"][0][std::string{schema_name}]["charge"], 73);
    WorkspaceCheckpointSources sources;
    const WorkspaceIdentitySource identity{{area->handle(), 1, SerializationProfile::instance}, document_path, bytes};
    ASSERT_TRUE(prepare_workspace_checkpoint_sources(kernel::objects(), world, {&identity, 1}, identities, sources, error)) << error;
    std::vector<WorkspaceChange> untouched;
    ASSERT_TRUE(encode_workspace_checkpoint_sources({}, sources, untouched, error)) << error;
    EXPECT_TRUE(untouched.empty()); // Normalization alone does not schedule a save.
    const auto selected = primitive("charge");
    auto edit = capture({&selected, 1}, {});
    edit.propsets.desired.integers[0] = 74;
    PreparedObjectAssignments prepared;
    ASSERT_TRUE(prepare(edit, prepared)) << error;
    const auto durable = operations(prepared);
    PreparedWorkspaceCheckpointUpdates update;
    ASSERT_TRUE(prepare_workspace_checkpoint_updates(runtime, kernel::strings(), identities, durable, sources, update, error)) << error;
    ASSERT_TRUE(publish(prepared));
    ASSERT_TRUE(publish_workspace_checkpoint_updates(sources, std::move(update)));
    expected["items"][0][std::string{schema_name}]["charge"] = 74;
    const WorkspaceDirtyDocument dirty{std::string{document_path}, nw::server::detail::workspace_digest(bytes), 1, 1, workspace_document_limit};
    std::vector<WorkspaceChange> changes;
    ASSERT_TRUE(encode_workspace_checkpoint_sources({&dirty, 1}, sources, changes, error)) << error;
    ASSERT_EQ(changes.size(), 1);
    EXPECT_EQ(changes[0].expected_digest, dirty.base_digest);
    EXPECT_EQ(Json::parse(changes[0].bytes), expected);
}

TEST_F(WorkspaceOperations, ProfileArchiveAdapterFailurePreservesNativeStateAndWholeOutputBatch)
{
    auto& runtime = kernel::runtime();
    ASSERT_TRUE(runtime.register_profile_archive_migration(profile_name, normalize_test_archives, error)) << error;
    const auto before = snapshot();
    auto invalid = before["items"][0];
    invalid["legacy_charge"] = "not an integer";
    invalid["object"]["name"] = {{"strref", 0}, {"strings", Json::array()}};
    const auto loaded = object_from_component_propset_json(first, invalid, &runtime, SerializationProfile::instance);
    EXPECT_FALSE(loaded);
    EXPECT_NE(loaded.error.find("invalid legacy charge"), std::string::npos);
    EXPECT_EQ(snapshot(), before);
    std::array<Json, 2> input{before["items"][0], invalid};
    input[0]["legacy_charge"] = 41;
    std::array<Json, 2> output{"preserved", "also preserved"};
    const auto saved = output;
    EXPECT_FALSE(runtime.migrate_profile_archives(input, output, error));
    EXPECT_EQ(output, saved);
}
