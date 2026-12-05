#include <nw/kernel/Kernel.hpp>
#include <nw/kernel/Strings.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/serialization/GffBuilder.hpp>
#include <nw/server/text_assignments.hpp>
#include <nw/server/view_interest.hpp>
#include <nw/server/workspace_views.hpp>
#include <nw/smalls/GarbageCollector.hpp>
#include <nw/smalls/Smalls.hpp>
#include <nw/smalls/runtime.hpp>

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <algorithm>

namespace {
using namespace nw;
using namespace nw::server;

class AuthoredTextRecords : public ::testing::Test {
protected:
    PropsetManifest manifest;
    std::vector<ObjectHandle> owners;
    std::string error;

    void SetUp() override
    {
        ASSERT_NE(kernel::load_module("test_data/user/modules/DockerDemo.mod"), nullptr);
        std::vector<smalls::ProfileRecordView> declarations;
        ASSERT_TRUE(kernel::runtime().profile_record_views(declarations, error)) << error;
        PropsetViewBindings bindings;
        ASSERT_TRUE(declare_propset_views(kernel::runtime(), 7, 9, {}, bindings, error, declarations)) << error;
        manifest = bindings.fields().manifest();
    }
    void TearDown() override
    {
        for (auto owner : owners) {
            kernel::objects().destroy(owner);
        }
    }
    template <typename T>
    T* make()
    {
        auto* value = kernel::objects().make<T>();
        if (value) { owners.push_back(value->handle()); }
        return value;
    }
    template <typename T>
    T* load(const char* fixture)
    {
        auto* value = kernel::objects().load_file<T>(std::filesystem::path{"test_data/user/development"} / fixture);
        if (value) { owners.push_back(value->handle()); }
        return value;
    }
    uint32_t view(std::string_view name)
    {
        const auto found = std::ranges::find(manifest.views, name, &PropsetInformationView::name);
        return found == manifest.views.end() ? 0 : uint32_t(found - manifest.views.begin() + 1);
    }
    int32_t text_key(ObjectTextStorage storage, std::string_view schema = {}, std::string_view field = {})
    {
        const auto sources = kernel::runtime().profile_text_sources();
        const auto found = std::ranges::find_if(sources, [&](const auto& row) {
            return row.storage == storage && row.schema == schema && row.field == field;
        });
        EXPECT_NE(found, sources.end());
        return found == sources.end() ? 0 : int32_t(found - sources.begin() + 1);
    }
    int32_t text_key(std::string_view schema, std::string_view field)
    {
        return text_key(ObjectTextStorage::propset_text_ref, schema, field);
    }
    void scope(ViewInterestMessage& request, ObjectHandle owner)
    {
        request.area = request.module = request.object = ObjectHandle{};
        if (owner.type == ObjectType::area) {
            request.area = owner;
        } else if (owner.type == ObjectType::module) {
            request.module = owner;
        } else {
            request.object = owner;
        }
    }
    ViewInterestMessage request(std::string_view name, std::vector<int32_t> arguments)
    {
        ViewInterestMessage result{ViewInterestOp::open, {ViewKind::information_records, {7, 0, 0}}, 1};
        scope(result, owners.front());
        result.source_sequence = 11;
        result.propset_generation = 9;
        result.catalogue_generation = 77;
        result.manifest_subscription = 5;
        for (auto owner : owners) {
            result.records.push_back({owner, view(name), 2, arguments});
        }
        return result;
    }
    bool capture(const ViewInterestMessage& selected, InformationRecordsView& result)
    {
        return capture_workspace_information_records(manifest, selected, {7, 6, 11}, result, error);
    }
    void roundtrip(const ViewInterestMessage& selected, InformationRecordsView& result)
    {
        ASSERT_TRUE(capture(selected, result)) << error;
        ASSERT_TRUE(validate_information_records(manifest, selected, result, error)) << error;
        std::string encoded;
        ASSERT_TRUE(encode_information_records({&result, 1}, {&encoded, 1}, error)) << error;
        const std::string_view bytes = encoded;
        InformationRecordsView received;
        ASSERT_TRUE(decode_information_records({&bytes, 1}, {&received, 1}, error)) << error;
        EXPECT_EQ(received, result);
        result = std::move(received);
    }
};

TEST_F(AuthoredTextRecords, DeclaredFieldsCaptureTheSameAuthoredValuesAsReadRecords)
{
    auto* area = make<Area>();
    auto* item = load<Item>("cloth028.uti");
    auto* creature = load<Creature>("wizard_pm.utc");
    auto* door = load<Door>("door_ttr_002.utd");
    auto* placeable = load<Placeable>("arrowcorpse001.utp");
    auto* waypoint = load<Waypoint>("wp_behexit001.utw");
    ASSERT_TRUE(area && item && creature && door && placeable && waypoint);
    area->name.add(LanguageID::english, "Editable area");
    auto& runtime = kernel::runtime();
    std::vector<smalls::TextAssignmentDefinition> declarations;
    ASSERT_TRUE(runtime.profile_text_assignments(declarations, error)) << error;
    ASSERT_EQ(declarations.size(), 108u);
    TextBindings bindings;
    ASSERT_TRUE(declare_text_assignments(runtime, 7, 9, declarations, bindings, error)) << error;
    auto field = [&](std::string_view name) -> uint32_t {
        const auto rows = bindings.fields();
        const auto found = std::ranges::find(rows, name, &TextFieldDescription::name);
        return found == rows.end() ? 0 : uint32_t(found - rows.begin() + 1);
    };
    const std::array selected{TextFieldTarget{area->handle(), field("area_name")},
        TextFieldTarget{item->handle(), field("object_name")},
        TextFieldTarget{creature->handle(), field("nwn1.propsets.CreatureDescriptor.name_first")},
        TextFieldTarget{creature->handle(), field("nwn1.propsets.CreatureDescriptor.name_last")},
        TextFieldTarget{creature->handle(), field("nwn1.propsets.CreatureDescriptor.description")},
        TextFieldTarget{item->handle(), field("nwn1.propsets.ItemDescriptor.description")},
        TextFieldTarget{door->handle(), field("nwn1.propsets.DoorState.description")},
        TextFieldTarget{placeable->handle(), field("nwn1.propsets.PlaceableState.description")},
        TextFieldTarget{waypoint->handle(), field("nwn1.propsets.WaypointState.description")},
        TextFieldTarget{waypoint->handle(), field("nwn1.propsets.WaypointState.map_note")}};
    std::array<ObjectLocStringTarget, 10> targets;
    ASSERT_TRUE(resolve_text_targets(runtime, bindings, selected, targets, error)) << error;
    EXPECT_EQ(targets[0].storage, ObjectTextStorage::area_name);
    EXPECT_EQ(targets[1].storage, ObjectTextStorage::object_name);
    EXPECT_EQ(targets[2].storage, ObjectTextStorage::propset_text_ref);
    EXPECT_EQ(targets[3].storage, ObjectTextStorage::propset_text_ref);
    EXPECT_NE(targets[2].field_index, targets[3].field_index);
    std::array<ObjectLocalizedTextSelection, 10> texts;
    for (size_t i = 0; i < texts.size(); ++i) {
        texts[i] = {targets[i], LanguageID::english};
    }
    std::array<ObjectLocalizedTextAssignment, 10> captured;
    ASSERT_TRUE(capture_object_text_assignments(runtime, kernel::strings(), texts, {}, captured, {}, error)) << error;
    EXPECT_EQ(captured[0].expected, "Editable area");
    auto requested = request("authored_text_values_v2", {});
    requested.records.clear();
    for (size_t i = 0; i < selected.size(); ++i) {
        const auto& target = targets[i];
        const auto key = target.storage == ObjectTextStorage::propset_text_ref
            ? text_key(runtime.type_name(target.propset_type), runtime.get_struct_def(target.propset_type)->fields[target.field_index].name.view())
            : text_key(target.storage);
        requested.records.push_back({selected[i].owner, view("authored_text_values_v2"), 2, {key, 0}});
    }
    InformationRecordsView received;
    ASSERT_NO_FATAL_FAILURE(roundtrip(requested, received));
    ASSERT_EQ(received.results.size(), captured.size());
    for (size_t i = 0; i < captured.size(); ++i) {
        ASSERT_EQ(received.results[i].pages.size(), 1u);
        EXPECT_EQ(received.results[i].pages[0].strings[1], captured[i].expected);
        EXPECT_EQ(captured[i].desired, captured[i].expected);
    }
}

TEST_F(AuthoredTextRecords, EveryDetailsOwnerPreservesExistingRowsAndExposesOnlySupportedKeys)
{
    ASSERT_NE(make<Area>(), nullptr);
    ASSERT_NE(load<Creature>("wizard_pm.utc"), nullptr);
    ASSERT_NE(load<Door>("door_ttr_002.utd"), nullptr);
    ASSERT_NE(load<Encounter>("boundelementallo.ute"), nullptr);
    auto* item = load<Item>("cloth028.uti");
    ASSERT_NE(item, nullptr);
    ASSERT_NE(make<Module>(), nullptr);
    ASSERT_NE(load<Placeable>("arrowcorpse001.utp"), nullptr);
    ASSERT_NE(load<Sound>("blue_bell.uts"), nullptr);
    ASSERT_NE(load<Store>("storethief002.utm"), nullptr);
    ASSERT_NE(load<Trigger>("newtransition001.utt"), nullptr);
    ASSERT_NE(load<Waypoint>("wp_behexit001.utw"), nullptr);
    std::vector<ObjectInspectionSelection> selections;
    for (auto owner : owners) {
        selections.push_back({owner, ObjectInspectionSurface::details, LanguageID::french});
    }
    std::vector<ObjectInspection> baseline(owners.size());
    ASSERT_TRUE(kernel::runtime().profile_object_inspections(selections, baseline, error)) << error;
    nlohmann::json before, after;
    ASSERT_TRUE(serialize(item, before, SerializationProfile::instance));
    const auto count = kernel::objects().object_count();
    auto selected = request("authored_object_details_v2", {1});
    InformationRecordsView result;
    const auto object_name = text_key(ObjectTextStorage::object_name);
    const std::array<std::vector<int32_t>, 11> expected{{{text_key(ObjectTextStorage::area_name)},
        {text_key("nwn1.propsets.CreatureDescriptor", "name_first"), text_key("nwn1.propsets.CreatureDescriptor", "name_last"), text_key("nwn1.propsets.CreatureDescriptor", "description")},
        {object_name, text_key("nwn1.propsets.DoorState", "description")},
        {object_name},
        {object_name, text_key("nwn1.propsets.ItemDescriptor", "description"), text_key("nwn1.propsets.ItemDescriptor", "description_id")},
        {text_key(ObjectTextStorage::module_name), text_key(ObjectTextStorage::module_description)},
        {object_name, text_key("nwn1.propsets.PlaceableState", "description")},
        {object_name}, {object_name}, {object_name},
        {object_name, text_key("nwn1.propsets.WaypointState", "map_note"), text_key("nwn1.propsets.WaypointState", "description")}}};
    std::vector<smalls::TextAssignmentDefinition> declared_texts;
    ASSERT_TRUE(kernel::runtime().profile_text_assignments(declared_texts, error)) << error;
    for (size_t i = 0; i < owners.size(); ++i) {
        scope(selected, owners[i]);
        selected.records = {{owners[i], view("authored_object_details_v2"), 2, {1}}};
        ASSERT_NO_FATAL_FAILURE(roundtrip(selected, result));
        const auto& rows = result.results.front();
        ASSERT_EQ(rows.total, baseline[i].rows.size());
        ASSERT_EQ(rows.pages.size(), 1u);
        const auto& page = rows.pages.front();
        ASSERT_EQ(page.strings.size(), rows.total * 6);
        ASSERT_EQ(page.integers.size(), rows.total * 6);
        std::vector<int32_t> keys;
        size_t lock_fields = 0;
        std::vector<std::string> new_fields;
        switch (owners[i].type) {
        case ObjectType::encounter:
            new_fields = {"active", "player_only", "reset", "creatures_max", "creatures_recommended", "respawns", "reset_time"};
            break;
        case ObjectType::placeable:
            new_fields = {"useable", "static", "has_inventory"};
            break;
        case ObjectType::waypoint:
            new_fields = {"map_note_enabled", "has_map_note"};
            break;
        case ObjectType::trigger:
            new_fields = {"is_trapped", "trap_detect_dc", "trap_disarm_dc"};
            break;
        case ObjectType::sound:
            new_fields = {"active", "continuous", "looping", "random", "volume", "priority", "interval", "interval_variation"};
            break;
        case ObjectType::store:
            new_fields = {"blackmarket"};
            break;
        default:
            break;
        }
        size_t new_controls = 0;
        for (size_t j = 0; j < rows.total; ++j) {
            EXPECT_EQ(page.strings[j], baseline[i].rows[j].group);
            EXPECT_EQ(page.strings[rows.total + j], baseline[i].rows[j].label);
            EXPECT_EQ(page.strings[2 * rows.total + j], baseline[i].rows[j].value);
            if (owners[i].type == ObjectType::item) {
                const auto& detail = baseline[i].rows[j];
                const auto label = detail.label;
                if (label == "Additional Cost" || label == "Stack Size" || label == "Charges" || label == "Identified" || label == "Cursed" || label == "Stolen") {
                    const std::string field = label == "Additional Cost" ? "cost_additional" : label == "Stack Size" ? "stack_size"
                        : label == "Charges"                                                                         ? "charges"
                        : label == "Identified"                                                                      ? "identified"
                        : label == "Cursed"                                                                          ? "cursed"
                                                                                                                     : "stolen";
                    EXPECT_EQ(page.strings[4 * rows.total + j], "nwn1.propsets.ItemStats");
                    EXPECT_EQ(page.strings[5 * rows.total + j], field);
                    if (label == "Additional Cost" || label == "Stack Size" || label == "Charges") { EXPECT_EQ(std::to_string(page.integers[rows.total + j]), detail.value); }
                    EXPECT_EQ(page.integers[2 * rows.total + j], label == "Stack Size" ? 1 : 0);
                    EXPECT_EQ(page.integers[3 * rows.total + j], label == "Additional Cost" ? INT32_MAX : label == "Stack Size" ? 65535
                            : label == "Charges"                                                                                ? 255
                                                                                                                                : 1);
                }
            }
            if ((owners[i].type == ObjectType::door || owners[i].type == ObjectType::placeable)
                && (baseline[i].rows[j].group == "Lock" || baseline[i].rows[j].group == "Trap")) {
                const auto& field = page.strings[5 * rows.total + j];
                if (!field.empty()) {
                    ++lock_fields;
                    EXPECT_EQ(page.strings[4 * rows.total + j], owners[i].type == ObjectType::door ? "nwn1.propsets.DoorState" : "nwn1.propsets.PlaceableState");
                    EXPECT_TRUE(field == "lockable" || field == "locked" || field == "key_required" || field == "remove_key"
                        || field == "lock_dc" || field == "unlock_dc" || field == "is_trapped" || field == "trap_type"
                        || field == "trap_detectable" || field == "trap_detect_dc" || field == "trap_disarmable"
                        || field == "trap_disarm_dc" || field == "trap_one_shot");
                    EXPECT_EQ(page.integers[2 * rows.total + j], 0);
                    EXPECT_EQ(page.integers[3 * rows.total + j], field.ends_with("_dc") ? 250 : field == "trap_type" ? 255
                                                                                                                     : 1);
                }
            }
            if (owners[i].type == ObjectType::creature && baseline[i].rows[j].group == "Abilities") {
                const auto element = page.integers[4 * rows.total + j];
                EXPECT_EQ(page.strings[4 * rows.total + j], "nwn1.propsets.CreatureStats");
                EXPECT_EQ(page.strings[5 * rows.total + j], "abilities");
                EXPECT_GE(element, 0);
                EXPECT_LT(element, 6);
                EXPECT_EQ(page.integers[2 * rows.total + j], 0);
                EXPECT_EQ(page.integers[3 * rows.total + j], 255);
            }
            if (owners[i].type == ObjectType::creature) {
                const auto& field = page.strings[5 * rows.total + j];
                if (field == "save_fort" || field == "save_reflex" || field == "save_will") {
                    EXPECT_EQ(page.strings[4 * rows.total + j], "nwn1.propsets.CreatureStats");
                    EXPECT_EQ(page.integers[2 * rows.total + j], -32768);
                    EXPECT_EQ(page.integers[3 * rows.total + j], 32767);
                }
            }
            const auto& scalar_field = page.strings[5 * rows.total + j];
            if (std::ranges::find(new_fields, scalar_field) != new_fields.end()) {
                ++new_controls;
                const bool timing = scalar_field == "interval" || scalar_field == "interval_variation";
                const bool spawn_count = scalar_field == "creatures_max" || scalar_field == "creatures_recommended" || scalar_field == "respawns" || scalar_field == "reset_time";
                EXPECT_FALSE(page.strings[4 * rows.total + j].empty());
                EXPECT_EQ(page.integers[2 * rows.total + j], scalar_field == "respawns" ? -1 : 0);
                EXPECT_EQ(page.integers[3 * rows.total + j], (spawn_count || timing) ? INT32_MAX : scalar_field == "priority" ? 255
                        : scalar_field == "volume"                                                                            ? 127
                        : scalar_field.ends_with("_dc")                                                                       ? 250
                                                                                                                              : 1);
                EXPECT_EQ(page.integers[4 * rows.total + j], -1);
                EXPECT_EQ(page.integers[5 * rows.total + j], (spawn_count || timing || scalar_field == "priority") ? 2 : scalar_field == "volume" ? 5
                        : scalar_field.ends_with("_dc")                                                                                           ? 2
                                                                                                                                                  : 1);
            }
            const auto key = page.integers[j];
            std::string assignment;
            if (key) {
                const auto sources = kernel::runtime().profile_text_sources();
                ASSERT_LE(size_t(key), sources.size());
                const auto& source = sources[key - 1];
                if (source.storage == ObjectTextStorage::object_name) {
                    assignment = "object_name";
                } else if (source.storage == ObjectTextStorage::area_name) {
                    assignment = "area_name";
                } else if (source.storage == ObjectTextStorage::module_name) {
                    assignment = "module_name";
                } else if (source.storage == ObjectTextStorage::module_description) {
                    assignment = "module_description";
                } else if (source.storage == ObjectTextStorage::propset_text_ref) {
                    assignment = source.schema + "." + source.field;
                }
            }
            const auto& actual_assignment = page.strings[3 * rows.total + j];
            if (!key && baseline[i].rows[j].label == "Tag") {
                EXPECT_EQ(actual_assignment, "object_tag");
            } else if (!key && baseline[i].rows[j].label == "Comments") {
                EXPECT_EQ(actual_assignment, owners[i].type == ObjectType::module ? "" : "object_comment");
            } else if (!key && !actual_assignment.empty()) {
                const auto found = std::ranges::find(declared_texts, actual_assignment, &smalls::TextAssignmentDefinition::name);
                ASSERT_NE(found, declared_texts.end()) << "Undeclared plain text assignment: " << actual_assignment;
                EXPECT_TRUE(is_plain_text_storage(found->storage));
            } else {
                EXPECT_EQ(actual_assignment, assignment);
            }
            if (key) { keys.push_back(key); }
        }
        EXPECT_EQ(new_controls, new_fields.size());
        EXPECT_EQ(lock_fields, owners[i].type == ObjectType::door || owners[i].type == ObjectType::placeable ? 13u : 0u);
        EXPECT_EQ(keys, expected[i]);
        auto values = selected;
        values.records.clear();
        for (auto key : keys) {
            values.records.push_back({owners[i], view("authored_text_values_v2"), 2, {key, int32_t(Language::to_runtime_id(LanguageID::french))}});
        }
        InformationRecordsView captured;
        ASSERT_NO_FATAL_FAILURE(roundtrip(values, captured));
        for (const auto& row : captured.results) {
            EXPECT_EQ(row.total, 1u);
        }
    }
    EXPECT_EQ(kernel::objects().object_count(), count);
    ASSERT_TRUE(serialize(item, after, SerializationProfile::instance));
    EXPECT_EQ(after, before);
}

TEST_F(AuthoredTextRecords, MixedStorageAndLocalesKeepFieldIdentityAndExcludeOverrides)
{
    auto* area = make<Area>();
    auto* item = load<Item>("cloth028.uti");
    auto* module = make<Module>();
    auto* creature = load<Creature>("wizard_pm.utc");
    auto* waypoint = load<Waypoint>("wp_behexit001.utw");
    ASSERT_TRUE(area && item && module && creature && waypoint);
    area->name.add(LanguageID::english, "Area inline");
    module->description.add(LanguageID::french, "Module féminin", true);
    auto& runtime = kernel::runtime();
    ASSERT_NE(runtime.load_module_from_source("test.authored_record_setup", R"(
        import core.types as T;
        from nwn1.propsets import {ItemDescriptor, CreatureDescriptor, WaypointState};
        fn assign(item: Item, creature: Creature, waypoint: Waypoint, first: T.TextRef, last: T.TextRef, description: T.TextRef, note: T.TextRef) {
            var item_state = get_propset!(ItemDescriptor)(item);
            item_state.description = description;
            var state = get_propset!(CreatureDescriptor)(creature);
            state.name_first = first; state.name_last = last; state.description = description;
            var marker = get_propset!(WaypointState)(waypoint);
            marker.description = description; marker.map_note = note;
        }
    )"),
        nullptr);
    std::array<TextRef, 4> references;
    const std::array texts{"First", "Last", "Description", "Note"};
    for (size_t i = 0; i < references.size(); ++i) {
        LocString text{1000};
        text.add(LanguageID::english, texts[i]);
        text.add(LanguageID::french, "");
        text.add(LanguageID::french, std::string{texts[i]} + " féminine", true);
        references[i] = kernel::strings().make_text_ref(text);
        ASSERT_TRUE(kernel::strings().set_text_override(references[i], LanguageID::english, "Runtime only"));
    }
    const auto assigned = runtime.execute_script("test.authored_record_setup", "assign", {smalls::detail::make_value(&runtime, item->handle()), smalls::detail::make_value(&runtime, creature->handle()), smalls::detail::make_value(&runtime, waypoint->handle()), smalls::detail::make_value(&runtime, references[0]), smalls::detail::make_value(&runtime, references[1]), smalls::detail::make_value(&runtime, references[2]), smalls::detail::make_value(&runtime, references[3])});
    ASSERT_TRUE(assigned.ok()) << assigned.error_message;
    auto selected = request("authored_text_values_v2", {});
    selected.records = {{area->handle(), view("authored_text_values_v2"), 2, {text_key(ObjectTextStorage::area_name), 0}},
        {creature->handle(), view("authored_text_values_v2"), 2, {text_key("nwn1.propsets.CreatureDescriptor", "name_first"), 0}},
        {item->handle(), view("authored_text_values_v2"), 2, {text_key("nwn1.propsets.ItemDescriptor", "description"), 2}},
        {creature->handle(), view("authored_text_values_v2"), 2, {text_key("nwn1.propsets.CreatureDescriptor", "name_last"), 3}},
        {waypoint->handle(), view("authored_text_values_v2"), 2, {text_key("nwn1.propsets.WaypointState", "map_note"), 0}},
        {waypoint->handle(), view("authored_text_values_v2"), 2, {text_key("nwn1.propsets.WaypointState", "description"), 4}}};
    InformationRecordsView result;
    ASSERT_NO_FATAL_FAILURE(roundtrip(selected, result));
    const std::array expected{"Area inline", "First", "", "Last féminine", "Note", ""};
    for (size_t i = 0; i < result.results.size(); ++i) {
        const auto& page = result.results[i].pages.at(0);
        ASSERT_EQ(page.strings.size(), 3u);
        EXPECT_EQ(page.strings[1], expected[i]);
        EXPECT_EQ(page.strings[0], i == 0 ? "" : "1000");
        EXPECT_EQ(page.strings[2], i == 0 ? "" : kernel::strings().get(1000, selected.records[i].arguments[1] % 2 != 0));
        EXPECT_EQ(page.booleans, (std::vector<uint8_t>{uint8_t(i != 5)}));
    }
    auto module_request = selected;
    scope(module_request, module->handle());
    module_request.records = {{module->handle(), view("authored_text_values_v2"), 2, {text_key(ObjectTextStorage::module_description), 3}}};
    InformationRecordsView module_result;
    ASSERT_NO_FATAL_FAILURE(roundtrip(module_request, module_result));
    EXPECT_EQ(module_result.results[0].pages[0].strings, (std::vector<std::string>{"", "Module féminin", ""}));
    const auto retained = result;
    ASSERT_TRUE(kernel::strings().set_text(references[0], LanguageID::english, "Changed"));
    runtime.gc()->collect_major();
    EXPECT_EQ(result, retained);
    EXPECT_EQ(kernel::strings().get(references[1], LanguageID::english), "Runtime only");
}

TEST_F(AuthoredTextRecords, InvalidSelectionsAndAudiencesPreserveEarlierValues)
{
    ASSERT_NE(make<Area>(), nullptr);
    EXPECT_EQ(view("authored_text_values"), 0u);
    EXPECT_EQ(view("authored_object_details"), 0u);
    auto valid = request("authored_text_values_v2", {text_key(ObjectTextStorage::area_name), 0});
    InformationRecordsView result;
    ASSERT_NO_FATAL_FAILURE(roundtrip(valid, result));
    const auto previous = result;
    for (int mode = 0; mode < 10; ++mode) {
        auto bad = valid;
        auto& selection = bad.records.front();
        if (mode == 0) { selection.client = 1; }
        if (mode == 1) { ++selection.owner.version; }
        if (mode == 2) { selection.arguments.pop_back(); }
        if (mode == 3) { selection.arguments[0] = 0; }
        if (mode == 4) { selection.arguments[0] = text_key(ObjectTextStorage::module_description); }
        if (mode == 5) { selection.arguments[1] = -1; }
        if (mode == 6) { selection.arguments[1] = 12; }
        if (mode == 7) { selection.arguments[1] = 264; }
        if (mode == 8) { selection.arguments[1] = INT32_MIN; }
        if (mode == 9) { selection.arguments[1] = INT32_MAX; }
        EXPECT_FALSE(capture(bad, result)) << mode;
        EXPECT_EQ(result, previous);
        EXPECT_NE(error.find("[ec]"), error.npos) << error;
    }
    auto details = request("authored_object_details_v2", {0});
    details.records[0].client = 1;
    EXPECT_FALSE(capture(details, result));
    EXPECT_EQ(result, previous);
}

TEST_F(AuthoredTextRecords, MissingPropsetsRejectWithoutCreatingComponents)
{
    auto* item = load<Item>("cloth028.uti");
    ASSERT_NE(item, nullptr);
    auto& runtime = kernel::runtime();
    runtime.free_object_propsets(item->handle());
    const auto type = runtime.type_id("nwn1.propsets.ItemDescriptor", false);
    const auto stats = runtime.type_id("nwn1.propsets.ItemStats", false);
    InformationRecordsView result;
    EXPECT_FALSE(capture(request("authored_object_details_v2", {0}), result));
    EXPECT_FALSE(capture(request("authored_text_values_v2", {text_key("nwn1.propsets.ItemDescriptor", "description"), 0}), result));
    EXPECT_NE(runtime.find_propset_ref(type, item->handle()).storage, smalls::ValueStorage::propset);
    EXPECT_NE(runtime.find_propset_ref(stats, item->handle()).storage, smalls::ValueStorage::propset);
    // A native name remains readable independently of a missing description.
    ASSERT_NO_FATAL_FAILURE(roundtrip(request("authored_text_values_v2", {text_key(ObjectTextStorage::object_name), 0}), result));
}

TEST_F(AuthoredTextRecords, MaximumMixedBatchAndOversizedCellsUseAtomicCapture)
{
    for (int i = 0; i < 16; ++i) {
        auto* area = make<Area>();
        ASSERT_NE(area, nullptr);
        area->name.add(LanguageID::english, std::to_string(i));
    }
    const auto selected = request("authored_text_values_v2", {text_key(ObjectTextStorage::area_name), 0});
    InformationRecordsView result;
    ASSERT_NO_FATAL_FAILURE(roundtrip(selected, result));
    for (size_t i = 0; i < owners.size(); ++i) {
        EXPECT_EQ(result.results[i].pages[0].strings[1], std::to_string(i));
    }
    const auto previous = result;
    auto* last = kernel::objects().get<Area>(owners.back());
    last->name.add(LanguageID::english, std::string(16385, 'x'));
    EXPECT_FALSE(capture(selected, result));
    EXPECT_EQ(result, previous);
    EXPECT_NE(error.find("16 KiB"), error.npos) << error;
    ASSERT_NE(make<Area>(), nullptr);
    EXPECT_FALSE(capture(request("authored_text_values_v2", {text_key(ObjectTextStorage::area_name), 0}), result));
    EXPECT_EQ(result, previous);
}

TEST_F(AuthoredTextRecords, EmptyProvidersReturnEmptyBatches)
{
    auto& runtime = kernel::runtime();
    ASSERT_NE(runtime.load_module_from_source("test.empty_authored_records", R"(
        import core.array as A;
        import nwn1.authored_text as T;
        fn check(): bool { return A.len(T.details({}, {})) == 0 && A.len(T.values({}, {})) == 0; }
    )"),
        nullptr);
    const auto result = runtime.execute_script("test.empty_authored_records", "check");
    ASSERT_TRUE(result.ok()) << result.error_message;
    EXPECT_TRUE(result.value.data.bval);
}
TEST_F(AuthoredTextRecords, AbilityCacheTracksRawScoreChangesWithoutManualInvalidation)
{
    auto* creature = load<Creature>("wizard_pm.utc");
    ASSERT_NE(creature, nullptr);
    auto& runtime = kernel::runtime();
    auto* script = runtime.load_module_from_source("test.ability_cache_inputs", R"(
        import nwn1.creature as C;
        import nwn1.constants as K;
        from nwn1.propsets import {CreatureStats};
        fn main(obj: Creature): bool {
            var stats = get_propset!(CreatureStats)(obj);
            for (var i = 0; i < 6; i += 1) {
                var before = C.get_ability_score(obj, K.Ability(i));
                var original = stats.abilities[i];
                stats.abilities[i] = original + 1;
                if (C.get_ability_score(obj, K.Ability(i)) != before + 1) { return false; }
                stats.abilities[i] = original;
                if (C.get_ability_score(obj, K.Ability(i)) != before) { return false; }
            }
            var before = C.get_ability_score(obj, K.Ability(0));
            var base_before = C.get_ability_score(obj, K.Ability(0), true);
            var race = stats.race;
            stats.race = race == 6 ? 5 : 6;
            var base_after = C.get_ability_score(obj, K.Ability(0), true);
            if (C.get_ability_score(obj, K.Ability(0)) != before + base_after - base_before) { return false; }
            stats.race = race;
            return C.get_ability_score(obj, K.Ability(0)) == before;
        }
    )");
    ASSERT_NE(script, nullptr);
    ASSERT_EQ(script->errors(), 0);
    const auto result = runtime.execute_script(script, "main", {smalls::Value::make_object(creature->handle())});
    ASSERT_TRUE(result.ok()) << result.error_message;
    EXPECT_TRUE(result.value.data.bval);
}

} // namespace

TEST_F(AuthoredTextRecords, DoorPosesFollowAuthoredStateWithoutMutatingVisualCaches)
{
    auto* door = load<Door>("door_ttr_002.utd");
    auto* placeable = load<Placeable>("arrowcorpse001.utp");
    ASSERT_NE(door, nullptr);
    ASSERT_NE(placeable, nullptr);
    auto& runtime = kernel::runtime();
    auto& components = kernel::objects().components();
    ASSERT_TRUE(components.set_visual_hold_animation(door->handle(), Resref{"native_hold"}));
    ASSERT_TRUE(components.set_visual_hold_animation(placeable->handle(), Resref{"on"}));
    ASSERT_NE(runtime.load_module_from_source("test.door_pose_edits", R"(
        from nwn1.propsets import {DoorState};
        fn set(obj: Door, state: int): bool {
            var fields = get_propset!(DoorState)(obj);
            fields.open_state = state;
            return true;
        }
    )"),
        nullptr);
    const std::array expected{"closed", "opened1", "opened2"};
    std::array<Resref, 2> animations;
    for (int state = 0; state < 3; ++state) {
        const auto edited = runtime.execute_script("test.door_pose_edits", "set",
            {smalls::detail::make_value(&runtime, door->handle()), smalls::Value::make_int(state)});
        ASSERT_TRUE(edited.ok()) << edited.error_message;
        ASSERT_TRUE(runtime.profile_object_animations(owners, animations, error)) << error;
        EXPECT_EQ(animations[0], Resref{expected[state]});
        EXPECT_EQ(animations[1], Resref{"on"});
        EXPECT_EQ(components.find_visual(door->handle())->hold_animation, Resref{"native_hold"});
        auto selected = request("object_visual_setup", {});
        InformationRecordsView result;
        ASSERT_NO_FATAL_FAILURE(roundtrip(selected, result));
        ASSERT_EQ(result.results.size(), 2u);
        EXPECT_EQ(result.results[0].pages[0].strings[0], expected[state]);
        EXPECT_EQ(result.results[1].pages[0].strings[0], "on");
    }
    const auto retained = animations;
    const auto invalid = runtime.execute_script("test.door_pose_edits", "set",
        {smalls::detail::make_value(&runtime, door->handle()), smalls::Value::make_int(3)});
    ASSERT_TRUE(invalid.ok());
    EXPECT_FALSE(runtime.profile_object_animations(owners, animations, error));
    EXPECT_EQ(animations, retained);
    EXPECT_FALSE(runtime.profile_object_animations(owners, std::span{animations}.first(1), error));
    EXPECT_EQ(animations, retained);
}

namespace {
TEST_F(AuthoredTextRecords, RecordReflectionInventory)
{
    auto& runtime = kernel::runtime();
    std::vector<smalls::ProfileRecordView> declarations;
    ASSERT_TRUE(runtime.profile_record_views(declarations, error)) << error;
    auto inventory = nlohmann::json::array();
    for (const auto& view : declarations) {
        const auto* definition = runtime.get_struct_def(runtime.type_id(view.schema.schema, false));
        ASSERT_NE(definition, nullptr);
        bool complete = view.fields.size() == definition->field_count;
        for (size_t i = 0; i < view.fields.size(); ++i) {
            complete &= view.fields[i] == i;
        }
        std::vector<std::string> fields;
        for (const auto& column : view.schema.columns) {
            fields.push_back(column.name);
        }
        inventory.push_back({{"name", view.name}, {"schema", view.schema.schema},
            {"fields", fields}, {"complete", complete}});
    }
    EXPECT_FALSE(inventory.empty());
    RecordProperty("record_exports", inventory.dump());
}
} // namespace

namespace {
TEST_F(AuthoredTextRecords, ValueRowColumnsKeepCopiesWritebackAndStringsAcrossCollection)
{
    auto& runtime = kernel::runtime();
    auto* door = make<Door>();
    ASSERT_NE(door, nullptr);
    auto* reader = runtime.load_module_from_source("test.inline_detail_lifetime", R"(
import nwn1.inspection as I;
[[value_type]] type OwnedRow { label: string; value: string; };
fn rows(owner: Door): array!(OwnedRow) {
    var source = I.get_object_details_rows(owner);
    var result: array!(OwnedRow) = {OwnedRow {label = source[0].label, value = source[0].value}};
    var copied = result[0];
    copied.label = "Owned copied row";
    if (result[0].label == copied.label) { panic("value row aliased the array"); }
    result[0] = copied;
    return result;
}
)");
    ASSERT_NE(reader, nullptr);
    smalls::RecordPage owned;
    {
        const auto result = runtime.execute_script(reader, "rows", {smalls::detail::make_value(&runtime, door->handle())});
        ASSERT_TRUE(result.ok()) << result.error_message;
        smalls::Runtime::ScopedRoots roots{runtime, 1};
        roots.add(result.value);
        const auto* array = dynamic_cast<const smalls::StructArray*>(runtime.get_array_typed(result.value.data.hptr));
        ASSERT_NE(array, nullptr);
        const auto* definition = runtime.get_struct_def(array->element_type());
        ASSERT_NE(definition, nullptr);
        const std::array fields{definition->field_index("label"), definition->field_index("value")};
        const smalls::RecordPageSelection selected{0, fields};
        ASSERT_TRUE(smalls::capture_record_pages(runtime, {&result.value, 1}, {&selected, 1}, {&owned, 1}, error)) << error;
        runtime.gc()->collect_full();
        smalls::RecordPage after;
        ASSERT_TRUE(smalls::capture_record_pages(runtime, {&result.value, 1}, {&selected, 1}, {&after, 1}, error)) << error;
        EXPECT_EQ(after, owned);
    }
    runtime.gc()->collect_full();
    ASSERT_FALSE(owned.strings.empty());
    EXPECT_EQ(owned.strings.front(), "Owned copied row");
}

TEST_F(AuthoredTextRecords, NativeAndConnectedDetailsUseReflectedBounds)
{
    auto& runtime = kernel::runtime();
    auto* door = make<Door>();
    ASSERT_NE(door, nullptr);
    auto* reader = runtime.load_module_from_source("test.shared_detail_bounds", R"(
import nwn1.inspection as I;
import nwn1.authored_text as T;
fn check(owner: Door): bool {
    var native = false;
    for (var row in I.get_object_details_rows(owner)) {
        if (row.field == "lock_dc") {
            native = row.edit_eligible && row.edit_min == 0 && row.edit_max == 17;
        }
    }
    var objects: array!(object) = {owner};
    var arguments: array!(array!(int)) = {{0}};
    var result = T.details(objects, arguments);
    var rows = result[0];
    for (var row in rows) {
        if (row.scalar_field == "lock_dc") {
            return native && row.scalar_minimum == 0 && row.scalar_maximum == 17;
        }
    }
    return false;
}
)");
    ASSERT_NE(reader, nullptr);
    ASSERT_EQ(reader->errors(), 0);
    const auto* definition = runtime.get_struct_def(runtime.type_id("nwn1.propsets.DoorState", false));
    ASSERT_NE(definition, nullptr);
    const auto index = definition->field_index("lock_dc");
    ASSERT_LT(index, definition->field_count);
    auto& metadata = definition->fields[index];
    const auto prior_maximum = metadata.edit_max;
    metadata.edit_max = 17; // Probe the reflected source without editing any profile file.
    const auto result = runtime.execute_script(reader, "check", {smalls::detail::make_value(&runtime, door->handle())});
    metadata.edit_max = prior_maximum;
    ASSERT_TRUE(result.ok()) << result.error_message;
    EXPECT_TRUE(result.value.data.bval);
}
} // namespace

TEST_F(AuthoredTextRecords, ProfileChoicesDescribeAtomicSoundPlacementWithoutChangingFields)
{
    auto* sound = load<Sound>("blue_bell.uts");
    ASSERT_NE(sound, nullptr);
    auto& runtime = kernel::runtime();
    auto* script = runtime.load_module_from_source("test.sound_choice_values", R"(
        from nwn1.propsets import {SoundState};
        fn set(obj: Sound, positional: int, random_position: int): bool {
            var fields = get_propset!(SoundState)(obj);
            fields.positional = positional;
            fields.random_position = random_position;
            return true;
        }
        fn check(obj: Sound, positional: int, random_position: int): bool {
            var fields = get_propset!(SoundState)(obj);
            return fields.positional == positional && fields.random_position == random_position;
        }
    )");
    ASSERT_NE(script, nullptr);
    ASSERT_EQ(script->errors(), 0);
    const std::array labels{"Everywhere", "Positional", "Random Position"};
    for (int positional = 0; positional <= 1; ++positional) {
        for (int random = 0; random <= 1; ++random) {
            const std::vector args{smalls::Value::make_object(sound->handle()), smalls::Value::make_int(positional), smalls::Value::make_int(random)};
            ASSERT_TRUE(runtime.execute_script(script, "set", args).ok());
            InformationRecordsView result;
            ASSERT_NO_FATAL_FAILURE(roundtrip(request("authored_object_choices_v1", {1}), result));
            ASSERT_EQ(result.results.size(), 1u);
            ASSERT_EQ(result.results[0].total, 6u);
            ASSERT_EQ(result.results[0].pages.size(), 1u);
            const auto& page = result.results[0].pages[0];
            ASSERT_EQ(page.integers.size(), 36u);
            ASSERT_EQ(page.strings.size(), 18u);
            for (size_t i = 0; i < 6; ++i) {
                const auto option = static_cast<int32_t>(i / 2);
                EXPECT_EQ(page.integers[i], 1);
                EXPECT_EQ(page.integers[6 + i], option);
                EXPECT_EQ(page.integers[12 + i], positional == 0 ? 0 : (random == 0 ? 1 : 2));
                EXPECT_EQ(page.integers[18 + i], 0);
                EXPECT_EQ(page.integers[24 + i], i % 2 == 0 ? positional : random);
                EXPECT_EQ(page.integers[30 + i], i % 2 == 0 ? (option == 0 ? 0 : 1) : (option == 2 ? 1 : 0));
                EXPECT_EQ(page.strings[i], labels[option]);
                EXPECT_EQ(page.strings[6 + i], "nwn1.propsets.SoundState");
                EXPECT_EQ(page.strings[12 + i], i % 2 == 0 ? "positional" : "random_position");
            }
            const auto checked = runtime.execute_script(script, "check", args);
            ASSERT_TRUE(checked.ok());
            EXPECT_TRUE(checked.value.data.bval);
            const auto retained = result;
            EXPECT_FALSE(capture(request("authored_object_choices_v1", {0}), result));
            EXPECT_EQ(result, retained);
            auto gameplay = request("authored_object_choices_v1", {1});
            gameplay.records[0].client = 1;
            EXPECT_FALSE(capture(gameplay, result));
            EXPECT_EQ(result, retained);
        }
    }
    ASSERT_TRUE(runtime.execute_script(script, "set", {smalls::Value::make_object(sound->handle()), smalls::Value::make_int(2), smalls::Value::make_int(0)}).ok());
    InformationRecordsView result;
    EXPECT_FALSE(capture(request("authored_object_choices_v1", {1}), result));
    ASSERT_NE(load<Item>("cloth028.uti"), nullptr);
    auto wrong = request("authored_object_choices_v1", {1});
    wrong.records.erase(wrong.records.begin());
    scope(wrong, owners.back());
    EXPECT_FALSE(capture(wrong, result));
}
