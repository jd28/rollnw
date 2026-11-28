#include "workbench_choices.hpp"
#include "workbench_text.hpp"

#include <nw/kernel/Kernel.hpp>
#include <nw/objects/Creature.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/objects/Sound.hpp>
#include <nw/serialization/component_propset_json.hpp>
#include <nw/server/workspace_views.hpp>
#include <nw/smalls/runtime.hpp>

#include <algorithm>
#include <gtest/gtest.h>

namespace {
using namespace nw;
using namespace nw::server;
using namespace nw::toolset;
class WorkbenchChoices : public ::testing::Test {
protected:
    ObjectHandle owner{};
    PropsetManifest manifest;
    ViewInterestMessage request{ViewInterestOp::open, {ViewKind::information_records, {7, 0, 0}}, 1};
    InformationRecordsView input;
    WorkbenchIntegerChoices output;
    std::string error;
    void SetUp() override
    {
        ASSERT_NE(kernel::load_module("test_data/user/modules/DockerDemo.mod"), nullptr);
        auto* sound = kernel::objects().load_file<Sound>("test_data/user/development/blue_bell.uts");
        ASSERT_NE(sound, nullptr);
        owner = sound->handle();
        auto& runtime = kernel::runtime();
        std::vector<smalls::ProfileRecordView> records;
        std::vector<smalls::PropsetViewDefinition> views;
        std::vector<smalls::PropsetAssignmentDefinition> assignments;
        ASSERT_TRUE(runtime.profile_record_views(records, error)) << error;
        ASSERT_TRUE(runtime.profile_replication_views(views, error)) << error;
        ASSERT_TRUE(runtime.profile_propset_assignments(assignments, error)) << error;
        PropsetViewBindings bindings;
        ASSERT_TRUE(declare_propset_views(runtime, 7, 9, views, bindings, error, records, assignments)) << error;
        manifest = bindings.fields().manifest();
        const auto source = std::ranges::find(manifest.views, "authored_object_choices_v1", &PropsetInformationView::name);
        ASSERT_NE(source, manifest.views.end());
        const WorkbenchChoiceSelection selection{owner, uint32_t(source - manifest.views.begin() + 1), 1};
        request.object = owner;
        request.source_sequence = 11;
        request.propset_generation = 9;
        request.catalogue_generation = 77;
        request.manifest_subscription = 5;
        request.records.resize(1);
        ASSERT_TRUE(select_workbench_choices(manifest, {&selection, 1}, request.records, error)) << error;
        InformationRecordsView captured;
        ASSERT_TRUE(capture_workspace_information_records(manifest, request, {7, 6, 11}, captured, error)) << error;
        std::string bytes;
        ASSERT_TRUE(encode_information_records({&captured, 1}, {&bytes, 1}, error)) << error;
        const std::string_view wire = bytes;
        ASSERT_TRUE(decode_information_records({&wire, 1}, {&input, 1}, error)) << error;
        output.current = 456;
        output.options = {{456, "retained", 0, 0}};
    }
    void TearDown() override { kernel::objects().destroy(owner); }
    bool build() { return build_workbench_choices(manifest, request, input, {&output, 1}, error); }
};

TEST_F(WorkbenchChoices, RealProfileChoicesResolveManifestFieldsWithoutNativeReads)
{
    kernel::objects().destroy(owner);
    ASSERT_FALSE(kernel::objects().valid(owner));
    ASSERT_TRUE(build()) << error;
    ASSERT_EQ(output.options.size(), 3u);
    ASSERT_EQ(output.rows.size(), 6u);
    EXPECT_EQ(output.options[0].label, "Everywhere");
    EXPECT_EQ(output.options[1].label, "Positional");
    EXPECT_EQ(output.options[2].label, "Random Position");
    for (size_t i = 0; i < output.options.size(); ++i) {
        const auto& option = output.options[i];
        EXPECT_EQ(option.key, int32_t(i));
        EXPECT_EQ(option.first, i * 2);
        EXPECT_EQ(option.count, 2u);
        for (const auto& row : std::span{output.rows}.subspan(option.first, option.count)) {
            EXPECT_EQ(row.target.owner, owner);
            const auto& schema = manifest.schemas.at(row.target.schema - 1);
            EXPECT_EQ(schema.name, "nwn1.propsets.SoundState");
            const auto& field = schema.fields.at(row.target.field - 1);
            EXPECT_EQ(row.element, 0u);
            if (field.name == "positional") {
                EXPECT_EQ(row.desired, i == 0 ? 0 : 1);
            } else {
                EXPECT_EQ(field.name, "random_position");
                EXPECT_EQ(row.desired, i == 2 ? 1 : 0);
            }
        }
    }
    input = {};
    manifest = {};
    EXPECT_EQ(output.options[2].label, "Random Position");
    EXPECT_EQ(output.rows.size(), 6u);
}

TEST_F(WorkbenchChoices, MalformedChoicesPreservePriorOutput)
{
    const auto original = input;
    for (int mode = 0; mode < 10; ++mode) {
        SCOPED_TRACE(mode);
        input = original;
        auto& page = input.results[0].pages[0];
        switch (mode) {
        case 0:
            page.integers[5] = 2;
            break; // Different property in final row.
        case 1:
            page.integers[12 + 5] = 99;
            break; // Disagreeing current option.
        case 2:
            page.strings[1] = "different";
            break;
        case 3:
            page.strings[12 + 1] = page.strings[12];
            break; // Duplicate target.
        case 4:
            page.strings[6 + 5] = "missing.Schema";
            break;
        case 5:
            page.strings[12 + 5] = "missing_field";
            break;
        case 6:
            page.integers[18 + 5] = 1;
            break; // Scalar cannot select element one.
        case 7:
            page.integers[24 + 5] += 1;
            break; // Expected values differ across choices.
        case 8:
            for (size_t i = 0; i < 6; ++i) {
                page.integers[12 + i] = 99;
            }
            break;
        case 9:
            page.integers[6 + 5] = 0;
            break; // Repeated noncontiguous option.
        }
        EXPECT_FALSE(build()) << mode;
        EXPECT_EQ(output.current, 456);
        ASSERT_EQ(output.options.size(), 1u);
        EXPECT_EQ(output.options[0].label, "retained");
        EXPECT_TRUE(output.rows.empty());
    }
}

TEST_F(WorkbenchChoices, LaterInvalidPropertyCannotPartiallyPublishEarlierChoices)
{
    request.records.push_back(request.records.front());
    request.records.back().arguments[0] = 2;
    input.results.push_back(input.results.front());
    input.results.back().selection = request.records.back();
    auto& page = input.results.back().pages[0];
    for (size_t i = 0; i < 6; ++i) {
        page.integers[i] = 2;
    }
    page.strings[6 + 5] = "unknown.Schema";
    std::array<WorkbenchIntegerChoices, 2> outputs;
    outputs[0].current = 123;
    outputs[1].current = 456;
    EXPECT_FALSE(build_workbench_choices(manifest, request, input, outputs, error));
    EXPECT_EQ(outputs[0].current, 123);
    EXPECT_EQ(outputs[1].current, 456);
    EXPECT_TRUE(outputs[0].options.empty());
    EXPECT_TRUE(outputs[0].rows.empty());
    EXPECT_TRUE(outputs[1].options.empty());
    EXPECT_TRUE(outputs[1].rows.empty());
}

TEST_F(WorkbenchChoices, DetailsResolveProfileChoiceProviderAndRejectStaleNamesAtomically)
{
    auto& runtime = kernel::runtime();
    runtime.add_module_path("stdlib/toolset");
    std::vector<WorkbenchTextBinding> bindings;
    ASSERT_TRUE(load_workbench_text_bindings(runtime, "toolset.ui", bindings, error)) << error;
    const auto choice_source = request.records[0].view;
    ASSERT_TRUE(select_workbench_text_details(bindings, manifest, {&owner, 1}, LanguageID::english, request.records, error)) << error;
    ASSERT_TRUE(capture_workspace_information_records(manifest, request, {7, 6, 11}, input, error)) << error;
    ObjectDetailsSnapshot details;
    ASSERT_TRUE(build_workbench_text_details(bindings, manifest, request, input, {&details, 1}, error)) << error;
    const auto row = std::ranges::find_if(details.rows, [](const auto& value) { return value.authored_choice_property != 0; });
    ASSERT_NE(row, details.rows.end());
    EXPECT_EQ(row->editor, ObjectDetailsEditorKind::integer_choice);
    EXPECT_EQ(row->authored_choice_source, choice_source);
    EXPECT_EQ(row->authored_choice_property, 1);
    EXPECT_EQ(row->authored_schema, 0u);
    EXPECT_EQ(row->authored_field, 0);
    EXPECT_EQ(details.text_view(row->label), "Placement");
    const auto index = size_t(row - details.rows.begin());
    const auto current = row->edit_value;
    auto& page = input.results[0].pages[0];
    const auto count = input.results[0].total;
    bool changed = false;
    for (size_t i = 0; i < count; ++i) {
        auto& name = page.strings[6 * count + i];
        if (!name.empty()) {
            name = "missing.choices";
            changed = true;
        }
    }
    ASSERT_TRUE(changed);
    EXPECT_FALSE(build_workbench_text_details(bindings, manifest, request, input, {&details, 1}, error));
    ASSERT_LT(index, details.rows.size());
    EXPECT_EQ(details.rows[index].authored_choice_source, choice_source);
    EXPECT_EQ(details.rows[index].edit_value, current);
    EXPECT_NE(error.find("missing.choices"), error.npos) << error;
}

TEST_F(WorkbenchChoices, InvalidSelectionAndMetadataPreserveOutputs)
{
    const auto selected = request.records;
    WorkbenchChoiceSelection selection{owner, selected[0].view, 0};
    EXPECT_FALSE(select_workbench_choices(manifest, {&selection, 1}, request.records, error));
    EXPECT_EQ(request.records, selected);
    selection.property = 1;
    auto& columns = manifest.views[selection.source - 1].records.columns;
    columns[0].type = smalls::DataValueType::floating;
    EXPECT_FALSE(select_workbench_choices(manifest, {&selection, 1}, request.records, error));
    EXPECT_EQ(request.records, selected);
    EXPECT_FALSE(build());
    EXPECT_EQ(output.current, 456);
}

TEST_F(WorkbenchChoices, QueuedChoiceOutlivesPopupButRejectsChangedDetails)
{
    ASSERT_TRUE(build()) << error;
    ObjectDetailsSnapshot details;
    details.external = true;
    details.object = owner;
    ObjectDetailsRow row;
    row.editor = ObjectDetailsEditorKind::integer_choice;
    row.authored_choice_source = output.selection.source;
    row.authored_choice_property = output.selection.property;
    row.edit_value = output.current;
    details.rows.push_back(row);
    const auto& option = output.options.back();
    const auto rows = std::span{output.rows}.subspan(option.first, option.count);
    BrowserIntegerEdit edit;
    edit.rows.assign(rows.begin(), rows.end());
    edit.publication = 42;
    edit.choice = BrowserIntegerChoiceLease{output.selection.source, output.selection.property, output.current};
    output = {}; // Closing the popup releases its choice data.
    kernel::objects().destroy(owner);
    ASSERT_TRUE(current_workbench_integer_edits(edit, details, 42));
    EXPECT_FALSE(current_workbench_integer_edits(edit, details, 43));

    const auto original = details;
    details.rows[0].authored_choice_source++;
    EXPECT_FALSE(current_workbench_integer_edits(edit, details, 42));
    details = original;
    details.rows[0].authored_choice_property++;
    EXPECT_FALSE(current_workbench_integer_edits(edit, details, 42));
    details = original;
    details.rows[0].edit_value++;
    EXPECT_FALSE(current_workbench_integer_edits(edit, details, 42));
    details = original;
    details.rows[0].editor = ObjectDetailsEditorKind::integer;
    EXPECT_FALSE(current_workbench_integer_edits(edit, details, 42));
    details = original;
    details.external = false;
    EXPECT_FALSE(current_workbench_integer_edits(edit, details, 42));
    details = original;
    details.object = ObjectHandle{};
    EXPECT_FALSE(current_workbench_integer_edits(edit, details, 42));
    details = original;
    edit.rows.back().target.owner = ObjectHandle{};
    EXPECT_FALSE(current_workbench_integer_edits(edit, details, 42));
    edit.rows.clear();
    EXPECT_FALSE(current_workbench_integer_edits(edit, details, 42));
}

TEST_F(WorkbenchChoices, ScalarGesturesStillRequireEveryVisibleTargetAndExpectedValue)
{
    ASSERT_TRUE(build()) << error;
    BrowserIntegerEdit edit;
    edit.rows.assign(output.rows.begin(), output.rows.begin() + 2);
    edit.publication = 42;
    ObjectDetailsSnapshot details;
    details.external = true;
    details.object = owner;
    for (const auto& assignment : edit.rows) {
        ObjectDetailsRow row;
        row.editor = ObjectDetailsEditorKind::integer;
        row.authored_schema = assignment.target.schema;
        row.authored_member = assignment.target.field;
        row.element_index = assignment.element;
        row.edit_value = assignment.expected;
        details.rows.push_back(row);
    }
    ASSERT_TRUE(current_workbench_integer_edits(edit, details, 42));
    details.rows.back().edit_value++;
    EXPECT_FALSE(current_workbench_integer_edits(edit, details, 42));
    details.rows.back().edit_value--;
    details.rows.back().element_index++;
    EXPECT_FALSE(current_workbench_integer_edits(edit, details, 42));
    details.rows.pop_back();
    EXPECT_FALSE(current_workbench_integer_edits(edit, details, 42));
}
} // namespace

TEST_F(WorkbenchChoices, ClassOptionsCarryExactReplacementAndAdditionPairs)
{
    auto* creature = kernel::objects().load_file<Creature>("test_data/user/development/test_creature.utc");
    ASSERT_NE(creature, nullptr);
    const auto actor = creature->handle();
    nlohmann::json source;
    ASSERT_TRUE(object_to_component_propset_json(creature, source, &kernel::runtime(), SerializationProfile::blueprint));
    source["nwn1.propsets.CreatureLevels"]["classes"] = {4, -1, -1, 10, -1, -1, -1, -1};
    source["nwn1.propsets.CreatureLevels"]["class_levels"] = {7, 0, 0, 20, 0, 0, 0, 0};
    ASSERT_TRUE(object_from_component_propset_json(creature, source, &kernel::runtime(), SerializationProfile::blueprint));
    const auto provider = std::ranges::find(manifest.views, "authored_creature_class_choices_v1", &PropsetInformationView::name);
    ASSERT_NE(provider, manifest.views.end());
    const auto view = uint32_t(provider - manifest.views.begin() + 1);
    for (const int property : {2, 4}) {
        const WorkbenchChoiceSelection selection{actor, view, property};
        request.object = actor;
        ASSERT_TRUE(select_workbench_choices(manifest, {&selection, 1}, request.records, error)) << error;
        InformationRecordsView captured;
        ASSERT_TRUE(capture_workspace_information_records(manifest, request, {7, 6, 11}, captured, error)) << error;
        std::string bytes;
        ASSERT_TRUE(encode_information_records({&captured, 1}, {&bytes, 1}, error)) << error;
        const std::string_view wire = bytes;
        ASSERT_TRUE(decode_information_records({&wire, 1}, {&input, 1}, error)) << error;
        ASSERT_TRUE(build()) << error;
        ASSERT_GT(output.options.size(), 1u);
        EXPECT_EQ(output.current, 0);
        for (const auto& option : output.options) {
            ASSERT_EQ(option.count, 2u);
            for (const auto& row : std::span{output.rows}.subspan(option.first, option.count)) {
                EXPECT_EQ(row.target.owner, actor);
                EXPECT_EQ(row.element, uint32_t(property - 1));
                const auto& field = manifest.schemas[row.target.schema - 1].fields[row.target.field - 1];
                if (field.name == "classes") {
                    EXPECT_EQ(row.expected, property == 2 ? -1 : 10);
                    EXPECT_EQ(row.desired, option.key ? option.key - 1 : row.expected);
                    if (option.key) {
                        EXPECT_NE(row.desired, 4);
                        EXPECT_NE(row.desired, 10);
                    }
                } else {
                    EXPECT_EQ(field.name, "class_levels");
                    EXPECT_EQ(row.expected, property == 2 ? 0 : 20);
                    EXPECT_EQ(row.desired, property == 2 && option.key ? 1 : row.expected);
                }
            }
        }
    }
    for (const int property : {0, 9}) {
        request.records[0].arguments = {property};
        InformationRecordsView captured;
        EXPECT_FALSE(capture_workspace_information_records(manifest, request, {7, 6, 11}, captured, error));
    }
    kernel::objects().destroy(actor);
    request.records[0].arguments = {4};
    ASSERT_TRUE(build()) << error; // Received values need no live client Creature.
}

TEST_F(WorkbenchChoices, MultiPageMenusKeepPerOptionAssignmentBatches)
{
    const auto original = input.results[0].pages[0];
    auto& result = input.results[0];
    result.total = 130;
    result.pages.clear();
    for (uint32_t first = 0; first < result.total; first += smalls::record_snapshot_page_limit) {
        const auto count = std::min(smalls::record_snapshot_page_limit, result.total - first);
        auto& page = result.pages.emplace_back();
        for (uint32_t column = 0; column < 6; ++column) {
            for (uint32_t i = 0; i < count; ++i) {
                const auto value = column == 1 ? int32_t((first + i) / 2) : original.integers[column * 6 + i % 2];
                page.integers.push_back(value);
            }
        }
        for (uint32_t column = 0; column < 3; ++column) {
            for (uint32_t i = 0; i < count; ++i) {
                page.strings.push_back(original.strings[column * 6 + i % 2]);
            }
        }
    }
    ASSERT_TRUE(build()) << error;
    ASSERT_EQ(output.options.size(), 65u);
    ASSERT_EQ(output.rows.size(), 130u);
    EXPECT_EQ(output.options.back().key, 64);
    EXPECT_EQ(output.options.back().count, 2u);
}

TEST_F(WorkbenchChoices, SelectedAppearanceCandidateUsesReceivedRowsAndRejectsMalformedRepliesAtomically)
{
    auto* creature = kernel::objects().load_file<Creature>("test_data/user/development/test_creature.utc");
    ASSERT_NE(creature, nullptr);
    const auto actor = creature->handle();
    const auto source = std::ranges::find(manifest.views, "appearance_candidates", &PropsetInformationView::name);
    ASSERT_NE(source, manifest.views.end());
    request.object = actor;
    request.records = {{actor, uint32_t(source - manifest.views.begin() + 1), uint8_t(smalls::PropsetClient::toolset), {6, 0}}};
    InformationRecordsView captured;
    ASSERT_TRUE(capture_workspace_information_records(manifest, request, {7, 6, 11}, captured, error)) << error;
    std::string bytes;
    ASSERT_TRUE(encode_information_records({&captured, 1}, {&bytes, 1}, error)) << error;
    const std::string_view wire = bytes;
    ASSERT_TRUE(decode_information_records({&wire, 1}, {&input, 1}, error)) << error;
    const auto options_source = std::ranges::find(manifest.views, "appearance_options", &PropsetInformationView::name);
    ASSERT_NE(options_source, manifest.views.end());
    auto options_request = request;
    options_request.records = {{actor, uint32_t(options_source - manifest.views.begin() + 1), uint8_t(smalls::PropsetClient::toolset), {0, -1, 512}}};
    InformationRecordsView options;
    ASSERT_TRUE(capture_workspace_information_records(manifest, options_request, {7, 6, 11}, options, error)) << error;
    ASSERT_EQ(options.results.size(), 1u);
    EXPECT_GT(options.results[0].total, 0u);
    int32_t last = -1;
    bool has_selected = false;
    for (const auto& page : options.results[0].pages) {
        const size_t count = page.integers.size() / 2;
        ASSERT_EQ(page.strings.size(), count * 3);
        for (size_t i = 0; i < count; ++i) {
            EXPECT_GT(page.integers[i], last);
            last = page.integers[i];
            has_selected |= last == 6;
            EXPECT_FALSE(page.strings[i].empty());
            EXPECT_FALSE(page.strings[count * 2 + i].empty());
        }
    }
    EXPECT_TRUE(has_selected);
    kernel::objects().destroy(actor);
    BrowserIntegerEdit edit;
    ASSERT_TRUE(build_workbench_integer_candidates(manifest, request, input, {&edit, 1}, error)) << error;
    ASSERT_EQ(edit.rows.size(), 21u);
    ASSERT_TRUE(edit.choice);
    EXPECT_EQ(edit.choice->source, request.records[0].view);
    for (const auto& row : edit.rows) {
        EXPECT_EQ(row.target.owner, actor);
        const auto& schema = manifest.schemas.at(row.target.schema - 1);
        EXPECT_EQ(schema.name, "nwn1.propsets.CreatureAppearance");
        if (schema.fields.at(row.target.field - 1).name == "appearance") { EXPECT_EQ(row.desired, 6); }
    }
    const auto good = input;
    const auto unchanged = [&] {
        edit.publication = 987;
        EXPECT_FALSE(build_workbench_integer_candidates(manifest, request, input, {&edit, 1}, error));
        EXPECT_EQ(edit.publication, 987u);
        EXPECT_EQ(edit.rows.size(), 21u);
    };
    // Nine-column candidate layout: six integer columns, three strings.
    input.results[0].pages[0].integers[21 + 1] = 7; // A second option, not one selected candidate.
    unchanged();
    input = good;
    input.results[0].pages[0].strings[2 * 21 + 1] = input.results[0].pages[0].strings[2 * 21];
    unchanged(); // Duplicate target.
    input = good;
    input.results[0].pages[0].integers.pop_back();
    unchanged();
    input = good;
    EXPECT_FALSE(build()); // A selected candidate is not a complete property menu.
}
