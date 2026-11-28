#include "workbench_object_preview.hpp"

#include <nw/kernel/Kernel.hpp>
#include <nw/objects/Creature.hpp>
#include <nw/objects/Encounter.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/server/workspace_views.hpp>
#include <nw/smalls/runtime.hpp>

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <algorithm>

namespace {
using namespace nw;
using namespace nw::smalls;
using namespace nw::server;
using namespace nw::toolset;
using Json = nlohmann::json;

Json visual_signature(const ObjectVisualState& visual)
{
    Json result = {visual.owner.to_ull(), visual.appearance, visual.body_variant, visual.hold_animation.view(),
        visual.base_plt_color_mask, visual.base_plt_colors.data};
    for (const auto& row : visual.models) {
        result.push_back({row.model.view(), row.plt_texture.view(), row.attach_to.view(), row.attach_from.view(), row.kind,
            row.slot, row.part, row.source_part, row.model_part, row.flags, row.plt_color_mask, row.plt_colors.data});
    }
    for (const auto& row : visual.lights) {
        result.push_back({row.light_color, row.light_offset.x, row.light_offset.y, row.light_offset.z});
    }
    return result;
}

Json signature(const WorkbenchGalleryPreviews& value)
{
    Json result = {value.owner.to_ull(), value.total, value.prepared, value.diagnostic,
        value.previews.context.world, value.previews.context.subscription, value.previews.context.sequence,
        value.previews.scope.to_ull(), value.previews.generation, value.previews.manifest_subscription, value.previews.catalogue_generation};
    for (const auto& entry : value.entries) {
        result.push_back({entry.source.view(), entry.child.to_ull(), entry.diagnostic, entry.object});
    }
    for (const auto& object : value.previews.objects) {
        result.push_back({object.available, visual_signature(object.visual), object.display.models, object.display.error,
            object.display.wing_tail_scale, object.display.helmet_scale, object.display.hand_item_scale,
            object.display.humanoid, object.display.hand_item_visible});
    }
    return result;
}

class GalleryPreviewRecords : public ::testing::Test {
protected:
    PropsetManifest manifest;
    std::vector<PreviewRecordBinding> bindings;
    std::vector<ObjectHandle> objects;
    std::vector<ProfilePreviewObject> rows;
    ViewInterestMessage request;
    InformationRecordsView input;
    WorkbenchGalleryPreviews output;
    std::string error;

    void SetUp() override
    {
        ASSERT_NE(kernel::load_module("test_data/user/modules/DockerDemo.mod"), nullptr);
        auto& rt = kernel::runtime();
        rt.add_module_path("stdlib/toolset");
        std::vector<ProfileRecordView> declarations;
        ASSERT_TRUE(rt.profile_record_views(declarations, error)) << error;
        PropsetViewBindings exports;
        ASSERT_TRUE(declare_propset_views(rt, 7, 9, {}, exports, error, declarations)) << error;
        manifest = exports.fields().manifest();
        ASSERT_TRUE(load_gallery_preview_bindings(rt, "toolset.ui", bindings, error)) << error;
        ASSERT_EQ(bindings.size(), 4u);
        auto* parent = kernel::objects().make<Encounter>();
        ASSERT_NE(parent, nullptr);
        objects.push_back(parent->handle());
        request = {ViewInterestOp::open, {ViewKind::information_records, {7, 0, 0}}, 1};
        request.object = parent->handle();
        request.source_sequence = 11;
        request.propset_generation = 9;
        request.catalogue_generation = 77;
        request.manifest_subscription = 5;
        ASSERT_TRUE(select_workbench_gallery_previews(bindings, manifest, parent->handle(), request.records, error)) << error;
    }
    void TearDown() override { release(); }
    void release()
    {
        for (auto object : objects) {
            kernel::objects().destroy(object);
        }
        objects.clear();
    }
    void child()
    {
        auto* creature = kernel::objects().load_file<Creature>("test_data/user/development/drorry.utc.json");
        ASSERT_NE(creature, nullptr);
        objects.push_back(creature->handle());
        rows.push_back({Resource{Resref{"drorry"}, ResourceType::utc}, creature->handle(), {}});
    }
    void capture(bool prepared = true, uint32_t total = UINT32_MAX, std::string_view diagnostic = {})
    {
        const ProfilePreviewContext context{prepared, total == UINT32_MAX ? uint32_t(rows.size()) : total, rows, diagnostic};
        const std::array contexts{context, context, context, context};
        InformationRecordsView captured;
        ASSERT_TRUE(capture_workspace_information_records(manifest, request, {7, 6, 11}, captured, error, {}, {}, contexts)) << error;
        std::string wire;
        ASSERT_TRUE(encode_information_records({&captured, 1}, {&wire, 1}, error)) << error;
        RecordProperty("record_bytes", int(wire.size()));
        const std::string_view bytes = wire;
        ASSERT_TRUE(decode_information_records({&bytes, 1}, {&input, 1}, error)) << error;
        EXPECT_EQ(input, captured);
    }
    bool build() { return build_workbench_gallery_previews(bindings, manifest, request, input, output, error); }
};

TEST_F(GalleryPreviewRecords, FullNativeVisualsAndMissingSourcesBecomeOwnedIndexedRows)
{
    ASSERT_NO_FATAL_FAILURE(child());
    rows.push_back(ProfilePreviewObject{Resource{Resref{"missing_gallery"}, ResourceType::utc}, ObjectHandle{}, "missing source"});
    ASSERT_NO_FATAL_FAILURE(child());
    auto& components = kernel::objects().components();
    ASSERT_TRUE(components.add_visual_light(objects[1], 1, {1, 2, 3}));
    ASSERT_TRUE(components.add_visual_light(objects[2], 2, {-1, 4, 5}));
    std::vector<Json> expected;
    std::vector<CreatureModelSelection> selections;
    for (size_t i = 1; i < objects.size(); ++i) {
        const auto* state = components.find_visual(objects[i]);
        ASSERT_NE(state, nullptr);
        expected.push_back(visual_signature(*state));
        selections.push_back({state->appearance, state->body_variant});
    }
    std::vector<CreatureModelDisplay> rigs(selections.size());
    ASSERT_TRUE(kernel::runtime().profile_creature_models(selections, rigs, error)) << error;
    const auto count = kernel::objects().object_count();
    ASSERT_NO_FATAL_FAILURE(capture());
    EXPECT_EQ(kernel::objects().object_count(), count);
    // Decode after native roots are gone; identities must never resolve locally.
    release();
    const auto empty_count = kernel::objects().object_count();
    ASSERT_TRUE(build()) << error;
    EXPECT_EQ(kernel::objects().object_count(), empty_count);
    ASSERT_EQ(output.entries.size(), 3u);
    EXPECT_EQ(output.total, 3u);
    EXPECT_TRUE(output.prepared);
    EXPECT_EQ(output.entries[1].child, ObjectHandle{});
    EXPECT_EQ(output.entries[1].object, UINT32_MAX);
    EXPECT_EQ(output.entries[1].diagnostic, "missing source");
    EXPECT_EQ(output.entries[2].object, 1u);
    ASSERT_EQ(output.previews.objects.size(), 2u);
    for (size_t i = 0; i < 2; ++i) {
        EXPECT_EQ(visual_signature(output.previews.objects[i].visual), expected[i]);
        const auto& actual = output.previews.objects[i].display;
        EXPECT_EQ(actual.models, rigs[i].models);
        EXPECT_EQ(actual.wing_tail_scale, rigs[i].wing_tail_scale);
        EXPECT_EQ(actual.helmet_scale, rigs[i].helmet_scale);
        EXPECT_EQ(actual.hand_item_scale, rigs[i].hand_item_scale);
        EXPECT_EQ(actual.humanoid, rigs[i].humanoid);
        EXPECT_EQ(actual.hand_item_visible, rigs[i].hand_item_visible);
    }
    const auto saved = signature(output);
    input = {};
    bindings.clear();
    manifest = {};
    EXPECT_EQ(signature(output), saved);
}

TEST_F(GalleryPreviewRecords, EmptyUnpreparedAndUnavailableHeadersCarryNoVisualRows)
{
    for (int mode = 0; mode < 3; ++mode) {
        ASSERT_NO_FATAL_FAILURE(capture(mode != 0, 0, mode == 2 ? "source unavailable" : ""));
        ASSERT_TRUE(build()) << error;
        EXPECT_EQ(output.prepared, mode != 0);
        EXPECT_TRUE(output.entries.empty());
        EXPECT_TRUE(output.previews.objects.empty());
        EXPECT_EQ(output.diagnostic, mode == 0 ? "Preview gallery has not been prepared" : mode == 1 ? ""
                                                                                                     : "source unavailable");
        for (size_t role = 0; role < 3; ++role) {
            EXPECT_EQ(input.results[role].total, 0u);
        }
    }
}

TEST_F(GalleryPreviewRecords, SixteenChildrenAndMultiPageModelsPreserveDenseEntryAssociations)
{
    for (int i = 0; i < 16; ++i) {
        ASSERT_NO_FATAL_FAILURE(child());
    }
    auto& components = kernel::objects().components();
    const auto* state = components.find_visual(objects[1]);
    ASSERT_NE(state, nullptr);
    ASSERT_FALSE(state->models.empty());
    const auto extra = state->models.front();
    for (int i = 0; i < 129; ++i) {
        ASSERT_TRUE(components.add_visual_model(objects[1], extra));
    }
    ASSERT_NO_FATAL_FAILURE(capture(true, 19));
    ASSERT_GT(input.results[1].pages.size(), 1u);
    ASSERT_TRUE(build()) << error;
    ASSERT_EQ(output.entries.size(), 16u);
    ASSERT_EQ(output.previews.objects.size(), 16u);
    EXPECT_EQ(output.total, 19u);
    for (size_t i = 0; i < 16; ++i) {
        EXPECT_EQ(output.entries[i].object, i);
        EXPECT_EQ(visual_signature(output.previews.objects[i].visual), visual_signature(*components.find_visual(objects[i + 1])));
    }
    const auto saved = signature(output);
    ASSERT_NO_FATAL_FAILURE(child());
    const ProfilePreviewContext context{true, 17, rows, {}};
    const std::array contexts{context, context, context, context};
    const auto prior = input;
    EXPECT_FALSE(capture_workspace_information_records(manifest, request, {7, 6, 11}, input, error, {}, {}, contexts));
    EXPECT_EQ(input, prior);
    EXPECT_EQ(signature(output), saved);
}

TEST_F(GalleryPreviewRecords, BadIndicesIdentitiesAndCorrelationPreserveThePriorGallery)
{
    ASSERT_NO_FATAL_FAILURE(child());
    rows.push_back(ProfilePreviewObject{Resource{Resref{"missing"}, ResourceType::utc}, ObjectHandle{}, "missing"});
    ASSERT_NO_FATAL_FAILURE(child());
    ASSERT_NO_FATAL_FAILURE(capture());
    ASSERT_TRUE(build()) << error;
    const auto saved = signature(output);
    const auto good = input;
    for (int mode = 0; mode < 10; ++mode) {
        input = good;
        auto& setup = input.results[0].pages[0];
        auto& entry = input.results[3].pages[0];
        if (mode == 0) { setup.integers[setup.integers.size() - 2] = -1; }
        if (mode == 1) { setup.integers.back() = 3; }
        if (mode == 2) { setup.integers.back() = 0; }
        if (mode == 3) { setup.integers.back() = 1; }
        if (mode == 4) { entry.objects[2] = entry.objects[0]; }
        if (mode == 5) { entry.objects[1] = entry.objects[0]; }
        if (mode == 6) { entry.integers[2] = 1; }
        if (mode == 7) { entry.booleans[1] = 0; }
        if (mode == 8) { input.context.sequence++; }
        if (mode == 9) { input.results.pop_back(); }
        EXPECT_FALSE(build()) << mode;
        EXPECT_EQ(signature(output), saved) << mode;
        EXPECT_NE(error.find("[ec]"), error.npos) << error;
    }
}

TEST_F(GalleryPreviewRecords, RenamedRecordsAndColumnsResolveThroughInstalledBindings)
{
    ASSERT_NO_FATAL_FAILURE(child());
    ASSERT_TRUE(kernel::objects().components().add_visual_light(objects[1], 1, {1, 2, 3}));
    ASSERT_NO_FATAL_FAILURE(capture());
    ASSERT_TRUE(build()) << error;
    const auto expected = signature(output);
    for (auto& binding : bindings) {
        auto view = std::ranges::find(manifest.views, binding.source, &PropsetInformationView::name);
        ASSERT_NE(view, manifest.views.end());
        binding.source = view->name = "alternate_" + view->name;
        view->records.schema = "other." + view->name;
        for (size_t i = 0; i < binding.columns.size(); ++i) {
            auto column = std::ranges::find(view->records.columns, binding.columns[i], &RecordColumn::name);
            ASSERT_NE(column, view->records.columns.end());
            binding.columns[i] = column->name = "field_" + std::to_string(i);
        }
        const auto role = size_t(binding.role);
        auto& columns = view->records.columns;
        if (role < 3) {
            // Move the entry index before the other integer columns, retaining
            // all values. Other primitive pools keep their independent offsets.
            std::rotate(columns.begin(), columns.end() - 1, columns.end());
            const auto& result = input.results[role];
            for (size_t p = 0; p < result.pages.size(); ++p) {
                const auto count = std::min(128u, result.total - uint32_t(p) * 128);
                auto& integers = input.results[role].pages[p].integers;
                std::rotate(integers.begin(), integers.end() - count, integers.end());
            }
        } else {
            std::swap(columns[0], columns[1]);
            auto& integers = input.results[role].pages[0].integers;
            std::swap_ranges(integers.begin(), integers.begin() + input.results[role].total,
                integers.begin() + input.results[role].total);
        }
    }
    std::ranges::reverse(bindings);
    std::ranges::sort(manifest.views, {}, &PropsetInformationView::name);
    ASSERT_TRUE(select_workbench_gallery_previews(bindings, manifest, request.object, request.records, error)) << error;
    for (size_t i = 0; i < input.results.size(); ++i) {
        input.results[i].selection = request.records[i];
    }
    ASSERT_TRUE(build()) << error;
    EXPECT_EQ(signature(output), expected);
}

TEST_F(GalleryPreviewRecords, GroupedProvidersScatterTwoParentsWithoutMixingEntryIndices)
{
    ASSERT_NO_FATAL_FAILURE(child());
    ASSERT_NO_FATAL_FAILURE(child());
    auto* other = kernel::objects().make<Encounter>();
    ASSERT_NE(other, nullptr);
    objects.push_back(other->handle());
    const auto missing = ProfilePreviewObject{Resource{Resref{"missing"}, ResourceType::utc}, ObjectHandle{}, "missing"};
    const std::array first{rows[0], missing};
    const std::array second{missing, rows[1]};
    const std::array contexts{ProfilePreviewContext{true, 2, first, {}}, ProfilePreviewContext{true, 2, second, {}}};
    const std::array parents{request.object, other->handle()};
    auto combined = request;
    combined.records.clear();
    std::vector<InformationRecordValues> expected;
    std::vector<ProfilePreviewContext> aligned;
    for (size_t i = 0; i < parents.size(); ++i) {
        auto selected = request;
        ASSERT_TRUE(select_workbench_gallery_previews(bindings, manifest, parents[i], selected.records, error)) << error;
        const std::array local{contexts[i], contexts[i], contexts[i], contexts[i]};
        InformationRecordsView captured;
        ASSERT_TRUE(capture_workspace_information_records(manifest, selected, {7, 6, 11}, captured, error, {}, {}, local)) << error;
        expected.insert(expected.end(), captured.results.begin(), captured.results.end());
        combined.records.insert(combined.records.end(), selected.records.begin(), selected.records.end());
        aligned.insert(aligned.end(), local.begin(), local.end());
    }
    InformationRecordsView captured;
    ASSERT_TRUE(capture_workspace_information_records(manifest, combined, {7, 6, 11}, captured, error, {}, {}, aligned)) << error;
    EXPECT_EQ(captured.results, expected);
    EXPECT_EQ(captured.results[0].pages[0].integers.back(), 0);
    EXPECT_EQ(captured.results[4].pages[0].integers.back(), 1);
}
} // namespace
