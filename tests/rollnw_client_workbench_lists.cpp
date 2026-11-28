#include "workbench_lists.hpp"

#include <nw/kernel/Kernel.hpp>
#include <nw/smalls/runtime.hpp>

#include <gtest/gtest.h>

namespace {
using namespace nw;
using namespace nw::toolset;

const std::string shape = R"(
type Binding { surface: string; source: int; list_id: string; empty_text: string; row_limit: int; };
fn __toolset_list_bindings_v1(): array!(Binding) { return {
)";
const std::string entry = R"(Binding {surface = "sounds", source = 3, list_id = "custom.audio",
    empty_text = "Nothing selected & no entries.", row_limit = 7})";

TEST(WorkbenchListDeclarations, ShippedAndUnrelatedDeclarationsPreserveOwnedPolicy)
{
    auto& runtime = kernel::runtime();
    runtime.add_module_path("stdlib/toolset");
    std::vector<WorkbenchListBinding> output;
    std::string error;
    ASSERT_TRUE(load_workbench_list_bindings(runtime, "toolset.ui", output, error)) << error;
    ASSERT_EQ(output.size(), 4u);
    const std::array ids{"data.store.inventory", "data.encounter.spawns", "data.sound.resources", "item.properties.applied"};
    const std::array sections{ObjectWorkbenchSurface::store_inventory, ObjectWorkbenchSurface::spawns,
        ObjectWorkbenchSurface::sounds, ObjectWorkbenchSurface::item_properties};
    for (size_t i = 0; i < output.size(); ++i) {
        EXPECT_EQ(output[i].surface, sections[i]);
        EXPECT_EQ(output[i].target.list_id, ids[i]);
        EXPECT_EQ(output[i].target.surface, static_cast<ObjectListSurface>(i + 1));
        EXPECT_EQ(output[i].target.row_limit, i == 3 ? 65535u : 1024u);
        EXPECT_EQ(output[i].schema.empty(), i == 0);
    }
    EXPECT_EQ(output[1].schema, "nwn1.propsets.EncounterState");
    EXPECT_EQ(output[1].field, "creatures");
    EXPECT_EQ(output[1].remove_source, "authored_encounter_spawn_remove_v1");
    EXPECT_EQ(output[1].single_source, "authored_encounter_spawn_single_v1");
    EXPECT_EQ(output[2].schema, "nwn1.propsets.SoundState");
    EXPECT_EQ(output[2].field, "sounds");
    EXPECT_EQ(output[3].schema, "core.item.ItemProperties");
    EXPECT_EQ(output[3].field, "entries");
    EXPECT_EQ(output[3].available_source, "item_available_properties");
    EXPECT_EQ(output[3].options_source, "item_property_options");
    EXPECT_EQ(output[3].add_source, "authored_item_property_add_v1");
    EXPECT_EQ(output[3].remove_source, "authored_item_property_remove_v1");
    EXPECT_EQ(output[3].set_source, "authored_item_property_set_v1");
    ASSERT_NE(runtime.load_module_from_source("test.list_other", shape + entry + "}; }"), nullptr);
    ASSERT_TRUE(load_workbench_list_bindings(runtime, "test.list_other", output, error)) << error;
    ASSERT_EQ(output.size(), 1u);
    EXPECT_EQ(output[0].target.list_id, "custom.audio");
    EXPECT_EQ(output[0].target.empty_text, "Nothing selected & no entries.");
    EXPECT_EQ(output[0].target.row_limit, 7u);
    const auto retained = output;
    ASSERT_NE(runtime.load_module_from_source("test.list_empty", shape + "}; }"), nullptr);
    ASSERT_TRUE(load_workbench_list_bindings(runtime, "test.list_empty", output, error)) << error;
    EXPECT_TRUE(output.empty());
    EXPECT_EQ(retained[0].target.list_id, "custom.audio");
}

TEST(WorkbenchListDeclarations, InvalidHooksPreserveThePreviousBatchWithContext)
{
    auto& runtime = kernel::runtime();
    std::string error;
    const std::vector<WorkbenchListBinding> retained{{ObjectWorkbenchSurface::sounds,
        {ObjectListSurface::sound_resources, "preserved", "No rows", 1}}};
    const std::array sources{
        std::string{"fn unrelated(): int { return 1; }"},
        std::string{"fn __toolset_list_bindings_v1(): int { return 1; }"},
        std::string{"fn __toolset_list_bindings_v1(): array!(int) { return {}; }"},
        std::string{R"(type Binding {surface: string; source: string; list_id: string; empty_text: string; row_limit: int; };
            fn __toolset_list_bindings_v1(): array!(Binding) { return {}; })"},
        shape + R"(Binding {surface = "unknown", source = 3, list_id = "x", empty_text = "x", row_limit = 1})" + "}; }",
        shape + R"(Binding {surface = "sounds", source = 259, list_id = "x", empty_text = "x", row_limit = 1})" + "}; }",
        shape + R"(Binding {surface = "sounds", source = 3, list_id = "x", empty_text = "x", row_limit = -1})" + "}; }",
        shape + entry + "," + entry + "}; }",
        shape + entry + "," + entry + "," + entry + "," + entry + "," + entry + "}; }"};
    for (size_t i = 0; i < sources.size(); ++i) {
        const auto module = "test.list_invalid_" + std::to_string(i);
        ASSERT_NE(runtime.load_module_from_source(module, sources[i]), nullptr) << i;
        auto output = retained;
        EXPECT_FALSE(load_workbench_list_bindings(runtime, module, output, error)) << i;
        EXPECT_EQ(output, retained) << i;
        EXPECT_NE(error.find(module), std::string::npos) << error;
    }
}

TEST(WorkbenchListDeclarations, BoundsAndDuplicateWidgetsRejectBeforeUse)
{
    const WorkbenchListBinding valid{ObjectWorkbenchSurface::sounds,
        {ObjectListSurface::sound_resources, "custom.audio", "No rows", 1}};
    std::string error;
    for (int mode = 0; mode < 12; ++mode) {
        std::vector<WorkbenchListBinding> input{valid};
        auto& target = input[0].target;
        if (mode == 0) { input[0].surface = ObjectWorkbenchSurface::classes; }
        if (mode == 1) { target.surface = static_cast<ObjectListSurface>(0); }
        if (mode == 2) { target.row_limit = 0; }
        if (mode == 3) { target.row_limit = 65536; }
        if (mode == 4) { target.list_id.clear(); }
        if (mode == 5) { target.list_id.assign(257, 'x'); }
        if (mode == 6) { target.list_id = std::string(1, char(0xff)); }
        if (mode == 7) { target.empty_text.clear(); }
        if (mode == 8) { target.empty_text.assign(object_list_text_limit + 1, 'x'); }
        if (mode == 9) { target.empty_text.push_back('\0'); }
        if (mode == 10) {
            input.push_back(valid);
            input.back().target.list_id = "different";
        }
        if (mode == 11) {
            input.push_back(valid);
            input.back().surface = ObjectWorkbenchSurface::spawns;
        }
        EXPECT_FALSE(validate_workbench_list_bindings(input, error)) << mode;
        EXPECT_FALSE(error.empty());
        EXPECT_NE(error.find("row "), std::string::npos) << error;
    }
    auto maximum = valid;
    maximum.target.list_id.assign(256, 'x');
    maximum.target.empty_text.assign(object_list_text_limit, 'x');
    maximum.target.row_limit = 65535;
    EXPECT_TRUE(validate_workbench_list_bindings({&maximum, 1}, error)) << error;
    EXPECT_TRUE(validate_workbench_list_bindings({}, error)) << error;

    auto editable = valid;
    editable.surface = ObjectWorkbenchSurface::spawns;
    editable.remove_source = "discard";
    editable.single_source = "toggle";
    editable.schema = "other.Collection";
    editable.field = "rows";
    editable.index_parameter = "row";
    editable.expected_parameter = "before";
    editable.desired_parameter = "after";
    server::PropsetManifest manifest;
    smalls::RecordColumn column{.name = "value", .declared_type = "int", .element_type = "int"};
    manifest.record_schemas.push_back({"other.Entry", {column}});
    server::PropsetSchemaField field;
    field.name = "rows";
    field.shape = smalls::PropsetFieldShape::record_array;
    field.record = 1;
    manifest.schemas.push_back({"other.Collection", ObjectType::encounter, {field}});
    manifest.views.push_back({"discard", {}, 0, {2, "other.Entry", {column}, {"row"}}});
    manifest.views.push_back({"toggle", {}, 0, {2, "other.Entry", {column}, {"after", "row", "before"}}});
    WorkbenchListEdits selected;
    ASSERT_TRUE(select_workbench_list_edits({&editable, 1}, manifest, {&selected, 1}, error)) << error;
    EXPECT_EQ(selected.schema, 1u);
    EXPECT_EQ(selected.field, 1u);
    EXPECT_EQ(selected.sources, (std::array<uint32_t, 2>{1, 2}));
    EXPECT_EQ(selected.parameters, (std::array<uint32_t, 3>{1, 2, 0}));
    EXPECT_EQ(selected.resource_action, 0u);
    manifest.resource_preparations = {{"other_append", 1, 1}};
    ASSERT_TRUE(select_workbench_list_edits({&editable, 1}, manifest, {&selected, 1}, error)) << error;
    EXPECT_EQ(selected.resource_action, 1u);
    const auto retained = selected;
    for (int mode = 0; mode < 6; ++mode) {
        auto bad = editable;
        auto metadata = manifest;
        if (mode == 0) { bad.expected_parameter = bad.index_parameter; }
        if (mode == 1) { bad.field = "missing"; }
        if (mode == 2) { metadata.views[1].records.clients = 1; }
        if (mode == 3) { metadata.views[1].records.columns[0].name = "other"; }
        if (mode == 4) { metadata.views[1].records.parameters.pop_back(); }
        if (mode == 5) { bad.single_source.clear(); }
        EXPECT_FALSE(select_workbench_list_edits({&bad, 1}, metadata, {&selected, 1}, error)) << mode;
        EXPECT_EQ(selected, retained);
    }
    ASSERT_TRUE(select_workbench_list_edits({&valid, 1}, {}, {&selected, 1}, error)) << error;
    EXPECT_EQ(selected, WorkbenchListEdits{});
}
TEST(WorkbenchListDeclarations, ResourceArrayTargetsUseReceivedSchemaAndRejectOtherShapes)
{
    WorkbenchListBinding binding{ObjectWorkbenchSurface::sounds,
        {ObjectListSurface::sound_resources, "custom.audio", "Empty", 7}};
    binding.schema = "other.Media";
    binding.field = "clips";
    server::PropsetSchemaField field;
    field.name = "clips";
    field.shape = smalls::PropsetFieldShape::dynamic_array;
    field.primitive = smalls::PropsetPrimitive::resref;
    server::PropsetManifest manifest;
    manifest.schemas.push_back({"other.Media", ObjectType::sound, {field}});
    WorkbenchListEdits output;
    std::string error;
    ASSERT_TRUE(select_workbench_list_edits({&binding, 1}, manifest, {&output, 1}, error)) << error;
    EXPECT_EQ(output.schema, 1u);
    EXPECT_EQ(output.field, 1u);
    EXPECT_EQ(output.sources, (std::array<uint32_t, 2>{}));
    const auto previous = output;
    for (int mode = 0; mode < 6; ++mode) {
        auto invalid = manifest;
        auto declaration = binding;
        if (mode == 0) { invalid.schemas[0].fields[0].shape = smalls::PropsetFieldShape::scalar; }
        if (mode == 1) { invalid.schemas[0].fields[0].primitive = smalls::PropsetPrimitive::integer; }
        if (mode == 2) { invalid.schemas[0].name = "replaced"; }
        if (mode == 3) { invalid.schemas[0].fields.clear(); }
        if (mode == 4) { declaration.remove_source = "record_provider"; }
        if (mode == 5) { declaration.field.clear(); }
        EXPECT_FALSE(select_workbench_list_edits({&declaration, 1}, invalid, {&output, 1}, error)) << mode;
        EXPECT_EQ(output, previous);
    }
}
} // namespace
