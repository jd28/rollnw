#include "appearance_catalog.hpp"
#include "appearance_view.hpp"
#include "item_preview.hpp"
#include "object_edits.hpp"
#include "test_nwn_root.hpp"
#include "ui_v1.hpp"
#include "workbench_appearance.hpp"
#include "workbench_body_preview.hpp"
#include "workbench_item_preview.hpp"
#include "workbench_object_preview.hpp"

#include <nw/kernel/Kernel.hpp>
#include <nw/kernel/Rules.hpp>
#include <nw/kernel/Strings.hpp>
#include <nw/objects/Door.hpp>
#include <nw/objects/Item.hpp>
#include <nw/objects/Module.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/objects/Placeable.hpp>
#include <nw/objects/Store.hpp>
#include <nw/serialization/GffBuilder.hpp>
#include <nw/server/view_interest.hpp>
#include <nw/server/workspace_compression.hpp>
#include <nw/server/workspace_views.hpp>
#include <nw/smalls/runtime.hpp>
#include <nw/util/scope_exit.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <nlohmann/json.hpp>

namespace {
using namespace nw;
using namespace nw::smalls;
using namespace nw::server;
using namespace nw::toolset;

class AppearanceRecords : public ::testing::Test {
protected:
    PropsetManifest manifest;
    ObjectHandle module{};
    ObjectHandle scope{};
    std::vector<ObjectHandle> owners;
    size_t encoded_bytes = 0;
    std::string error;
    void SetUp() override
    {
        auto* loaded = kernel::load_module("test_data/user/modules/DockerDemo.mod");
        ASSERT_NE(loaded, nullptr);
        module = loaded->handle();
        auto* area = kernel::objects().make<Area>();
        ASSERT_NE(area, nullptr);
        scope = area->handle();
        auto& rt = kernel::runtime();
        std::vector<ProfileRecordView> declarations;
        ASSERT_TRUE(rt.profile_record_views(declarations, error)) << error;
        PropsetViewBindings exports;
        ASSERT_TRUE(declare_propset_views(rt, 7, 9, {}, exports, error, declarations)) << error;
        manifest = exports.fields().manifest();
        ASSERT_NE(rt.load_module_from_source("test.appearance_records", R"(
from nwn1.propsets import {CreatureAppearance, CreatureStats, DoorState};
fn change(creature: Creature, appearance: int, wings: int, tail: int) {
    var value = get_propset!(CreatureAppearance)(creature);
    value.appearance = appearance; value.wings = wings; value.tail = tail;
}
fn change_door(door: Door, appearance: int, generic: int) {
    var value = get_propset!(DoorState)(door);
    value.appearance = appearance; value.generic_type = generic;
}
fn body_variant(creature: Creature, gender: int, phenotype: int) {
    var stats = get_propset!(CreatureStats)(creature);
    stats.gender = gender;
    var appearance = get_propset!(CreatureAppearance)(creature);
    appearance.phenotype = phenotype;
    appearance.body_part_thigh_left = gender == 1 ? 255 : 1;
    appearance.body_part_thigh_right = gender == 1 ? 1 : 255;
}
fn skin_color(creature: Creature, color: int) {
    var appearance = get_propset!(CreatureAppearance)(creature);
    appearance.color_skin = color;
}
)"),
            nullptr);
    }
    void TearDown() override
    {
        for (const auto owner : owners) {
            kernel::objects().destroy(owner);
        }
        kernel::objects().destroy(scope);
    }
    template <typename T>
    T* load(std::string_view fixture)
    {
        auto* value = kernel::objects().load_file<T>(std::filesystem::path{"test_data/user/development"} / fixture);
        if (value) { owners.push_back(value->handle()); }
        return value;
    }
    InformationRecordSelection selection(ObjectHandle owner, std::string_view name, std::vector<int32_t> args = {})
    {
        const auto found = std::ranges::find(manifest.views, name, &PropsetInformationView::name);
        EXPECT_NE(found, manifest.views.end());
        return {owner, uint32_t(found - manifest.views.begin() + 1), 2, std::move(args)};
    }
    ViewInterestMessage request(std::vector<InformationRecordSelection> selections)
    {
        ViewInterestMessage value{ViewInterestOp::open, {ViewKind::information_records, {7, 0, 0}}, 1};
        value.area = scope;
        value.source_sequence = 11;
        value.propset_generation = 9;
        value.catalogue_generation = 77;
        value.manifest_subscription = 5;
        value.records = std::move(selections);
        return value;
    }
    void capture(const ViewInterestMessage& selected, InformationRecordsView& output,
        std::span<const ObjectHandle> parents = {}, std::span<const ObjectHandle> container_roots = {})
    {
        ASSERT_TRUE(capture_workspace_information_records(manifest, selected, {7, 6, 11}, output, error, parents, container_roots)) << error;
        ASSERT_TRUE(validate_information_records(manifest, selected, output, error)) << error;
        std::string wire;
        ASSERT_TRUE(encode_information_records({&output, 1}, {&wire, 1}, error)) << error;
        encoded_bytes = wire.size();
        RecordProperty("encoded_bytes", int(wire.size()));
        const std::string_view bytes = wire;
        InformationRecordsView received;
        ASSERT_TRUE(decode_information_records({&bytes, 1}, {&received, 1}, error)) << error;
        EXPECT_EQ(received, output);
        output = std::move(received);
    }
    void change(Creature* creature, int appearance, int wings = 0, int tail = 0)
    {
        const auto result = kernel::runtime().execute_script("test.appearance_records", "change",
            {Value::make_object(creature->handle()), Value::make_int(appearance), Value::make_int(wings), Value::make_int(tail)});
        ASSERT_TRUE(result.ok()) << result.error_message;
    }
};

auto visual_signature(const ObjectVisualState& visual)
{
    nlohmann::json rows = nlohmann::json::array();
    for (const auto& row : visual.models) {
        rows.push_back({row.model.view(), row.plt_texture.view(), row.attach_to.view(), row.attach_from.view(),
            row.kind, row.slot, row.part, row.source_part, row.model_part, row.flags, row.plt_color_mask, row.plt_colors.data});
    }
    nlohmann::json lights = nlohmann::json::array();
    for (const auto& row : visual.lights) {
        lights.push_back({row.light_color, row.light_offset.x, row.light_offset.y, row.light_offset.z});
    }
    return nlohmann::json{visual.owner.to_ull(), visual.appearance, visual.body_variant,
        visual.hold_animation.view(), visual.base_plt_color_mask, visual.base_plt_colors.data, rows, lights};
}

void expect_decoded_item_previews(const PropsetManifest& manifest, const ViewInterestMessage& request,
    const InformationRecordsView& received, std::span<const ObjectVisualState> native)
{
    std::vector<PreviewRecordBinding> bindings;
    std::string error;
    ASSERT_TRUE(load_item_preview_bindings(kernel::runtime(), "toolset.ui", bindings, error)) << error;
    WorkbenchItemPreviews decoded;
    ASSERT_TRUE(build_workbench_item_previews(bindings, manifest, request, received, decoded, error)) << error;
    ASSERT_EQ(decoded.objects.size(), native.size());
    for (size_t i = 0; i < native.size(); ++i) {
        auto expected = native[i];
        expected.owner = request.records[i * 2].owner;
        EXPECT_EQ(visual_signature(decoded.objects[i].visual), visual_signature(expected));
        EXPECT_EQ(decoded.objects[i].mannequin, native[i].owner.type == ObjectType::creature);
    }
}

void expect_item_preview_rows(const InformationRecordValues& setup_result, const InformationRecordValues& models,
    const ObjectVisualState& native, bool mannequin)
{
    EXPECT_TRUE(native.lights.empty());
    EXPECT_TRUE(native.hold_animation.view().empty());
    ASSERT_EQ(setup_result.total, 1u);
    ASSERT_EQ(setup_result.pages.size(), 1u);
    const auto& setup = setup_result.pages[0];
    ASSERT_EQ(setup.integers.size(), 13u);
    EXPECT_EQ(setup.integers[0], native.appearance);
    EXPECT_EQ(setup.integers[1], native.body_variant);
    EXPECT_EQ(setup.integers[2], native.base_plt_color_mask);
    for (size_t j = 0; j < 10; ++j) {
        EXPECT_EQ(setup.integers[3 + j], native.base_plt_colors.data[j]);
    }
    ASSERT_EQ(setup.booleans.size(), 3u);
    EXPECT_EQ(setup.booleans[2], mannequin);
    if (mannequin) {
        const CreatureModelSelection selected{native.appearance, native.body_variant};
        CreatureModelDisplay rig;
        std::string error;
        ASSERT_TRUE(kernel::runtime().profile_creature_models({&selected, 1}, {&rig, 1}, error)) << error;
        ASSERT_LE(rig.models.size(), 3u);
        ASSERT_EQ(setup.strings.size(), 3u);
        for (size_t j = 0; j < 3; ++j) {
            EXPECT_EQ(setup.strings[j], j < rig.models.size() ? rig.models[j] : "");
        }
        EXPECT_EQ(setup.reals, (std::vector<float>{rig.wing_tail_scale, rig.helmet_scale, rig.hand_item_scale}));
        EXPECT_EQ(setup.booleans[0], rig.humanoid);
        EXPECT_EQ(setup.booleans[1], rig.hand_item_visible);
    } else {
        EXPECT_EQ(setup.strings, (std::vector<std::string>{"", "", ""}));
    }
    ASSERT_EQ(models.total, native.models.size());
    ASSERT_EQ(models.pages.size(), 1u);
    const auto& page = models.pages[0];
    ASSERT_EQ(page.strings.size(), models.total * 4);
    ASSERT_EQ(page.integers.size(), models.total * 17);
    for (size_t i = 0; i < models.total; ++i) {
        const auto& row = native.models[i];
        EXPECT_EQ(page.strings[i], row.model.view());
        EXPECT_EQ(page.strings[models.total + i], row.plt_texture.view());
        EXPECT_EQ(page.strings[models.total * 2 + i], row.attach_to.view());
        EXPECT_EQ(page.strings[models.total * 3 + i], row.attach_from.view());
        const std::array fields{row.kind, row.slot, row.part, row.source_part, row.model_part, int32_t(row.flags), int32_t(row.plt_color_mask)};
        for (size_t j = 0; j < fields.size(); ++j) {
            EXPECT_EQ(page.integers[models.total * j + i], fields[j]);
        }
        for (size_t j = 0; j < 10; ++j) {
            EXPECT_EQ(page.integers[models.total * 7 + i * 10 + j], row.plt_colors.data[j]);
        }
    }
}

void record_preview_bytes(const InformationRecordsView& values, const std::string& name)
{
    std::string wire, error;
    ASSERT_TRUE(encode_information_records({&values, 1}, {&wire, 1}, error)) << error;
    size_t compressed = 0;
    for (size_t offset = 0; offset < wire.size(); offset += workspace_frame_decoded_limit) {
        const auto bytes = std::string_view{wire}.substr(offset, workspace_frame_decoded_limit);
        std::string frame;
        WorkspaceFrameStatus status;
        ASSERT_TRUE(encode_workspace_frames({&bytes, 1}, {&frame, 1}, {&status, 1}));
        compressed += frame.size();
    }
    ::testing::Test::RecordProperty(name + "_encoded_bytes", int(wire.size()));
    ::testing::Test::RecordProperty(name + "_compressed_bytes", int(compressed));
}

TEST_F(AppearanceRecords, ResolvedVisualRecordsMatchEquippedNativeStateForBothAudiences)
{
    kernel::runtime().add_module_path("stdlib/toolset");
    std::vector<PreviewRecordBinding> bindings;
    ASSERT_TRUE(load_object_preview_bindings(kernel::runtime(), "toolset.ui", bindings, error)) << error;
    auto* creature = load<Creature>("pl_agent_001.utc");
    auto* item = load<Item>("cloth028.uti");
    auto* door = load<Door>("door_ttr_002.utd");
    auto* placeable = load<Placeable>("arrowcorpse001.utp");
    ASSERT_TRUE(creature && item && door && placeable);
    ASSERT_TRUE(update_appearance_preview_rows(creature->handle(), true));
    const std::array selected{creature->handle(), item->handle(), door->handle(), placeable->handle()};
    auto& components = kernel::objects().components();
    ASSERT_TRUE(components.add_visual_light(creature->handle(), 19, {1.25f, -2.5f, 3.0f}));
    std::vector<ObjectVisualState> native;
    std::vector<InformationRecordSelection> requests;
    for (const auto owner : selected) {
        ASSERT_NE(components.find_visual(owner), nullptr);
        native.push_back(*components.find_visual(owner));
        for (const auto name : {"object_visual_setup", "object_visual_models", "object_visual_lights"}) {
            requests.push_back(selection(owner, name));
        }
    }
    ASSERT_TRUE(std::ranges::any_of(native[0].models, [](const auto& row) { return row.slot >= 0; }));
    const auto count = kernel::objects().object_count();
    const auto epoch = object_mutation_state().epoch;
    nlohmann::json before, after;
    ASSERT_TRUE(serialize(creature, before, SerializationProfile::blueprint));
    InformationRecordsView game;
    for (uint8_t audience : std::array<uint8_t, 2>{1, 2}) {
        for (auto& row : requests) {
            row.client = audience;
        }
        InformationRecordsView received;
        ASSERT_NO_FATAL_FAILURE(capture(request(requests), received));
        RecordProperty("resolved_visual_batch_bytes", int(encoded_bytes));
        ASSERT_EQ(received.results.size(), 12u);
        for (size_t i = 0; i < native.size(); ++i) {
            const auto& source = native[i];
            const auto& setup = received.results[3 * i].pages[0];
            EXPECT_EQ(received.results[3 * i].total, 1u);
            ASSERT_EQ(setup.integers.size(), 13u);
            EXPECT_EQ(setup.integers[0], source.appearance);
            EXPECT_EQ(setup.integers[1], source.body_variant);
            EXPECT_EQ(setup.integers[2], source.base_plt_color_mask);
            for (size_t color = 0; color < 10; ++color) {
                EXPECT_EQ(setup.integers[3 + color], source.base_plt_colors.data[color]);
            }
            ASSERT_EQ(setup.strings.size(), 4u);
            const std::string_view expected_hold = source.owner.type == ObjectType::door
                ? std::string_view{"closed"}
                : source.hold_animation.view();
            EXPECT_EQ(setup.strings[0], expected_hold);
            EXPECT_EQ(setup.booleans[0], 1);
            if (source.owner.type == ObjectType::creature) {
                CreatureModelSelection choice{source.appearance, source.body_variant};
                CreatureModelDisplay rig;
                ASSERT_TRUE(kernel::runtime().profile_creature_models({&choice, 1}, {&rig, 1}, error)) << error;
                for (size_t r = 0; r < 3; ++r) {
                    EXPECT_EQ(setup.strings[r + 1], r < rig.models.size() ? rig.models[r] : "");
                }
                EXPECT_EQ(setup.reals, (std::vector<float>{rig.wing_tail_scale, rig.helmet_scale, rig.hand_item_scale}));
                EXPECT_EQ(setup.booleans, (std::vector<uint8_t>{1, uint8_t(rig.humanoid), uint8_t(rig.hand_item_visible)}));
            } else {
                EXPECT_EQ(setup.strings[1], "");
                EXPECT_EQ(setup.booleans, (std::vector<uint8_t>{1, 0, 0}));
            }
            const auto& models = received.results[3 * i + 1];
            ASSERT_EQ(models.total, source.models.size());
            for (size_t index = 0; index < source.models.size(); ++index) {
                const auto first = index / record_snapshot_page_limit * record_snapshot_page_limit;
                const auto rows = std::min<size_t>(record_snapshot_page_limit, source.models.size() - first);
                const auto r = index - first;
                const auto& page = models.pages[index / record_snapshot_page_limit];
                const auto& model = source.models[index];
                EXPECT_EQ(page.strings[r], model.model.view());
                EXPECT_EQ(page.strings[rows + r], model.plt_texture.view());
                EXPECT_EQ(page.strings[2 * rows + r], model.attach_to.view());
                EXPECT_EQ(page.strings[3 * rows + r], model.attach_from.view());
                const std::array numbers{model.kind, model.slot, model.part, model.source_part, model.model_part, int32_t(model.flags), int32_t(model.plt_color_mask)};
                for (size_t n = 0; n < numbers.size(); ++n) {
                    EXPECT_EQ(page.integers[n * rows + r], numbers[n]);
                }
                for (size_t c = 0; c < 10; ++c) {
                    EXPECT_EQ(page.integers[7 * rows + r * 10 + c], model.plt_colors.data[c]);
                }
            }
            const auto& lights = received.results[3 * i + 2];
            ASSERT_EQ(lights.total, source.lights.size());
            for (size_t r = 0; r < source.lights.size(); ++r) {
                const auto& light = source.lights[r];
                EXPECT_EQ(lights.pages[0].integers[r], light.light_color);
                EXPECT_EQ(lights.pages[0].reals[r], light.light_offset.x);
                EXPECT_EQ(lights.pages[0].reals[source.lights.size() + r], light.light_offset.y);
                EXPECT_EQ(lights.pages[0].reals[2 * source.lights.size() + r], light.light_offset.z);
            }
            EXPECT_EQ(visual_signature(*components.find_visual(source.owner)), visual_signature(source));
            RecordProperty("visual_models_" + std::to_string(i), int(models.total));
        }
        if (audience == 1) {
            game = received;
        } else {
            for (size_t i = 0; i < game.results.size(); ++i) {
                EXPECT_EQ(game.results[i].pages, received.results[i].pages);
            }
            WorkbenchObjectPreviews decoded;
            ASSERT_TRUE(build_workbench_object_previews(bindings, manifest, request(requests), received, decoded, error)) << error;
            ASSERT_EQ(decoded.objects.size(), native.size());
            for (size_t i = 0; i < native.size(); ++i) {
                EXPECT_TRUE(decoded.objects[i].available);
                auto expected = native[i];
                if (expected.owner.type == ObjectType::door) { expected.hold_animation = Resref{"closed"}; }
                EXPECT_EQ(visual_signature(decoded.objects[i].visual), visual_signature(expected));
            }
        }
    }
    for (const auto owner : selected) {
        auto open = request({selection(owner, "object_visual_setup"), selection(owner, "object_visual_models"), selection(owner, "object_visual_lights")});
        open.area = ObjectHandle{};
        open.object = owner;
        InformationRecordsView standalone;
        ASSERT_NO_FATAL_FAILURE(capture(open, standalone));
        EXPECT_EQ(standalone.scope, owner);
        WorkbenchObjectPreviews decoded;
        ASSERT_TRUE(build_workbench_object_previews(bindings, manifest, open, standalone, decoded, error)) << error;
        ASSERT_EQ(decoded.objects.size(), 1u);
        EXPECT_EQ(decoded.scope, owner);
        auto expected = *components.find_visual(owner);
        if (expected.owner.type == ObjectType::door) { expected.hold_animation = Resref{"closed"}; }
        EXPECT_EQ(visual_signature(decoded.objects[0].visual), visual_signature(expected));
    }
    ASSERT_TRUE(serialize(creature, after, SerializationProfile::blueprint));
    EXPECT_EQ(before, after);
    EXPECT_EQ(kernel::objects().object_count(), count);
    EXPECT_EQ(object_mutation_state().epoch, epoch);
}

TEST_F(AppearanceRecords, ResolvedVisualRecordsRejectInvalidRequestsWithoutReplacingPriorOutput)
{
    auto* creature = load<Creature>("pl_agent_001.utc");
    ASSERT_NE(creature, nullptr);
    auto valid = request({selection(creature->handle(), "object_visual_setup"), selection(creature->handle(), "object_visual_models")});
    InformationRecordsView output;
    ASSERT_NO_FATAL_FAILURE(capture(valid, output));
    const auto prior = output;
    for (int mode = 0; mode < 3; ++mode) {
        auto invalid = valid;
        if (mode == 0) { invalid.records.back().arguments.push_back(1); }
        if (mode == 1) { ++invalid.records.back().owner.version; }
        if (mode == 2) { invalid.records.back().client = 3; }
        EXPECT_FALSE(capture_workspace_information_records(manifest, invalid, {7, 6, 11}, output, error)) << mode;
        EXPECT_EQ(output, prior);
    }
    auto* empty = kernel::objects().make<Creature>();
    ASSERT_NE(empty, nullptr);
    owners.push_back(empty->handle());
    auto invalid = request({selection(creature->handle(), "object_visual_models"), selection(empty->handle(), "object_visual_setup")});
    EXPECT_FALSE(capture_workspace_information_records(manifest, invalid, {7, 6, 11}, output, error));
    EXPECT_EQ(output, prior);
}

TEST_F(AppearanceRecords, ItemPreviewArmorRecordsMatchNativeMannequinsWithoutChangingInputs)
{
    auto* armor = load<Item>("cloth028.uti");
    auto* actor = load<Creature>("pl_agent_001.utc");
    ASSERT_TRUE(armor && actor);
    auto* box = kernel::objects().make<Placeable>();
    owners.push_back(box->handle());
    auto& rt = kernel::runtime();
    rt.add_module_path("stdlib/toolset");
    auto& components = kernel::objects().components();
    ASSERT_NE(components.find_item_visuals(armor->handle()), nullptr);
    const auto original_item = *components.find_item_visuals(armor->handle());
    for (int source_mode : {0, 1, 2, 3}) {
        ASSERT_NO_FATAL_FAILURE(change(actor, source_mode == 2 ? 23 : 6, 1, 1));
        ASSERT_TRUE(rt.execute_script("test.appearance_records", "body_variant",
                          {Value::make_object(actor->handle()), Value::make_int(1), Value::make_int(1)})
                .ok());
        ASSERT_TRUE(rt.execute_script("test.appearance_records", "skin_color",
                          {Value::make_object(actor->handle()), Value::make_int(13)})
                .ok());
        ASSERT_TRUE(update_appearance_preview_rows(actor->handle(), true));
        const auto parent = source_mode == 0 ? ObjectHandle{} : source_mode == 3 ? box->handle()
                                                                                 : actor->handle();
        for (int robe : {0, 1}) {
            auto visual = original_item;
            visual.model_parts[14] = static_cast<uint16_t>(robe); // Profile armor robe part.
            visual.part_colors[18 * 6] = 37;                      // Torso cloth1 override; other channels inherit.
            ASSERT_TRUE(components.set_item_visuals(armor->handle(), visual.model_colors, visual.model_parts, visual.part_colors));
            for (int gender : {-1, 0, 1}) {
                const auto label = std::to_string(source_mode) + "_" + std::to_string(robe) + "_" + std::to_string(gender);
                SCOPED_TRACE(label);
                ItemPreviewState preview;
                ASSERT_TRUE(refresh_item_preview(preview, armor->handle(), parent, object_mutation_state().epoch));
                if (gender >= 0) {
                    ASSERT_TRUE(select_item_preview_gender(preview, armor->handle(), gender));
                    ASSERT_TRUE(refresh_item_preview(preview, armor->handle(), parent, object_mutation_state().epoch));
                }
                ASSERT_TRUE(preview.armor);
                const auto* native = components.find_visual(preview.preview_object());
                ASSERT_NE(native, nullptr) << preview.diagnostic;
                const auto baseline = *native;
                EXPECT_EQ(baseline.appearance, 6); // Fixed and absent parents use the profile's fallback.
                EXPECT_EQ(baseline.body_variant, gender < 0 ? (source_mode == 1 ? 1 : 0) : gender);
                std::array<nlohmann::json, 2> before, after;
                ASSERT_TRUE(serialize(armor, before[0], SerializationProfile::instance));
                ASSERT_TRUE(serialize(actor, before[1], SerializationProfile::instance));
                const auto actor_visual = visual_signature(*components.find_visual(actor->handle()));
                const auto count = kernel::objects().object_count();
                const auto epoch = object_mutation_state().epoch;
                auto choice = request({selection(armor->handle(), "item_preview_setup", {gender}),
                    selection(armor->handle(), "item_preview_models", {gender})});
                const std::array parents{parent, parent};
                InformationRecordsView output;
                ASSERT_NO_FATAL_FAILURE(capture(choice, output, parents));
                rt.gc()->collect_full();
                ASSERT_EQ(output.results.size(), 2u);
                ASSERT_NO_FATAL_FAILURE(expect_item_preview_rows(output.results[0], output.results[1], baseline, true));
                ASSERT_NO_FATAL_FAILURE(expect_decoded_item_previews(manifest, choice, output, {&baseline, 1}));
                ASSERT_TRUE(serialize(armor, after[0], SerializationProfile::instance));
                ASSERT_TRUE(serialize(actor, after[1], SerializationProfile::instance));
                EXPECT_EQ(after, before);
                EXPECT_EQ(visual_signature(*components.find_visual(actor->handle())), actor_visual);
                EXPECT_EQ(visual_signature(*components.find_visual(preview.preview_object())), visual_signature(baseline));
                EXPECT_EQ(kernel::objects().object_count(), count);
                EXPECT_EQ(object_mutation_state().epoch, epoch);
                ASSERT_NO_FATAL_FAILURE(record_preview_bytes(output, "armor_" + label));
            }
        }
    }
}

TEST_F(AppearanceRecords, ItemPreviewContainerRootsMatchNativeMannequinsInMixedBatch)
{
    auto* actor = load<Creature>("pl_agent_001.utc");
    auto* fixed = load<Creature>("pl_agent_001.utc");
    ASSERT_TRUE(actor && fixed);
    ASSERT_NO_FATAL_FAILURE(change(actor, 6, 1, 1));
    ASSERT_NO_FATAL_FAILURE(change(fixed, 23));
    auto& rt = kernel::runtime();
    rt.add_module_path("stdlib/toolset");
    ASSERT_TRUE(rt.execute_script("test.appearance_records", "body_variant",
                      {Value::make_object(actor->handle()), Value::make_int(1), Value::make_int(1)})
            .ok());
    ASSERT_TRUE(rt.execute_script("test.appearance_records", "skin_color",
                      {Value::make_object(actor->handle()), Value::make_int(13)})
            .ok());
    auto& objects = kernel::objects();
    auto* store = objects.make<Store>();
    auto* box = objects.make<Placeable>();
    auto* placed = objects.make<Item>();
    ASSERT_TRUE(store && box && placed);
    const std::array outer{actor->handle(), fixed->handle(), store->handle(), box->handle(), placed->handle()};
    owners.insert(owners.end(), outer.begin() + 2, outer.end());
    std::array<Item*, 5> armor{};
    std::array<ObjectHandle, 10> parents{}, container_roots{};
    auto& components = objects.components();
    for (size_t i = 0; i < armor.size(); ++i) {
        armor[i] = load<Item>("cloth028.uti");
        auto* bag = objects.make<Item>();
        ASSERT_TRUE(armor[i] && bag);
        owners.push_back(bag->handle());
        parents[i * 2] = parents[i * 2 + 1] = bag->handle();
        container_roots[i * 2] = container_roots[i * 2 + 1] = outer[i];
        auto visual = *components.find_item_visuals(armor[i]->handle());
        visual.model_parts[14] = static_cast<uint16_t>(i % 2); // Profile robe part.
        visual.part_colors[18 * 6] = 37;                       // Torso cloth1 override.
        ASSERT_TRUE(components.set_item_visuals(armor[i]->handle(), visual.model_colors, visual.model_parts, visual.part_colors));
    }
    for (int gender : {-1, 0, 1}) {
        SCOPED_TRACE(gender);
        std::array<ItemPreviewState, 5> previews;
        std::array<ObjectVisualState, 5> native;
        std::array<nlohmann::json, 10> before, after;
        std::vector<InformationRecordSelection> selections;
        for (size_t i = 0; i < armor.size(); ++i) {
            // The local workbench resolves the Creature from its ancestor stack.
            ASSERT_TRUE(refresh_item_preview(previews[i], armor[i]->handle(), outer[i], object_mutation_state().epoch));
            if (gender >= 0) {
                ASSERT_TRUE(select_item_preview_gender(previews[i], armor[i]->handle(), gender));
                ASSERT_TRUE(refresh_item_preview(previews[i], armor[i]->handle(), outer[i], object_mutation_state().epoch));
            }
            const auto* visual = components.find_visual(previews[i].preview_object());
            ASSERT_NE(visual, nullptr) << previews[i].diagnostic;
            native[i] = *visual;
            EXPECT_EQ(native[i].body_variant, gender < 0 ? (i == 0 ? 1 : 0) : gender);
            ASSERT_TRUE(serialize(armor[i], before[i], SerializationProfile::instance));
            selections.push_back(selection(armor[i]->handle(), "item_preview_setup", {gender}));
            selections.push_back(selection(armor[i]->handle(), "item_preview_models", {gender}));
        }
        ASSERT_TRUE(serialize(actor, before[5], SerializationProfile::instance));
        ASSERT_TRUE(serialize(fixed, before[6], SerializationProfile::instance));
        ASSERT_TRUE(serialize(store, before[7], SerializationProfile::instance));
        ASSERT_TRUE(serialize(box, before[8], SerializationProfile::instance));
        ASSERT_TRUE(serialize(placed, before[9], SerializationProfile::instance));
        const auto count = objects.object_count();
        const auto epoch = object_mutation_state().epoch;
        const auto choice = request(selections);
        InformationRecordsView received;
        ASSERT_NO_FATAL_FAILURE(capture(choice, received, parents, container_roots));
        rt.gc()->collect_full();
        ASSERT_NO_FATAL_FAILURE(expect_decoded_item_previews(manifest, choice, received, native));
        for (size_t i = 0; i < armor.size(); ++i) {
            ASSERT_NO_FATAL_FAILURE(expect_item_preview_rows(received.results[i * 2], received.results[i * 2 + 1], native[i], true));
            EXPECT_EQ(visual_signature(*components.find_visual(previews[i].preview_object())), visual_signature(native[i]));
            ASSERT_TRUE(serialize(armor[i], after[i], SerializationProfile::instance));
        }
        ASSERT_TRUE(serialize(actor, after[5], SerializationProfile::instance));
        ASSERT_TRUE(serialize(fixed, after[6], SerializationProfile::instance));
        ASSERT_TRUE(serialize(store, after[7], SerializationProfile::instance));
        ASSERT_TRUE(serialize(box, after[8], SerializationProfile::instance));
        ASSERT_TRUE(serialize(placed, after[9], SerializationProfile::instance));
        EXPECT_EQ(after, before);
        EXPECT_EQ(objects.object_count(), count);
        EXPECT_EQ(object_mutation_state().epoch, epoch);
        ASSERT_NO_FATAL_FAILURE(record_preview_bytes(received, "nested_armor_" + std::to_string(gender)));
    }
}

TEST_F(AppearanceRecords, ItemPreviewStandaloneAndMixedRecordsPreserveOrderAndDefaultModels)
{
    auto* armor = load<Item>("cloth028.uti");
    auto* weapon = kernel::objects().load<Item>("nw_wswss001");
    auto* simple = kernel::objects().load<Item>("x2_it_mbelt001");
    ASSERT_TRUE(armor && weapon && simple);
    owners.push_back(weapon->handle());
    owners.push_back(simple->handle());
    auto& components = kernel::objects().components();
    auto& rt = kernel::runtime();
    rt.add_module_path("stdlib/toolset");
    ItemPreviewState mannequin;
    ASSERT_TRUE(refresh_item_preview(mannequin, armor->handle(), ObjectHandle{}, object_mutation_state().epoch));
    ASSERT_NE(components.find_visual(mannequin.preview_object()), nullptr) << mannequin.diagnostic;
    const std::array objects{weapon->handle(), armor->handle(), simple->handle()};
    const std::array native_objects{weapon->handle(), mannequin.preview_object(), simple->handle()};
    std::vector<InformationRecordSelection> selections;
    for (auto owner : objects) {
        selections.push_back(selection(owner, "item_preview_setup", {-1}));
        selections.push_back(selection(owner, "item_preview_models", {-1}));
    }
    for (bool fallback : {false, true}) {
        if (fallback) {
            auto visual = *components.find_item_visuals(weapon->handle());
            visual.model_parts = {};
            ASSERT_TRUE(components.set_item_visuals(weapon->handle(), visual.model_colors, visual.model_parts, visual.part_colors));
            ASSERT_TRUE(rt.execute_script("nwn1.item", "update_standalone_visual", {Value::make_object(weapon->handle()), Value::make_bool(true)}).value.data.bval);
        }
        const auto count = kernel::objects().object_count();
        const auto epoch = object_mutation_state().epoch;
        std::array<nlohmann::json, 3> before, after;
        std::array<ObjectVisualState, 3> native;
        for (size_t i = 0; i < objects.size(); ++i) {
            ASSERT_TRUE(serialize(kernel::objects().get<Item>(objects[i]), before[i], SerializationProfile::instance));
            ASSERT_NE(components.find_visual(native_objects[i]), nullptr);
            native[i] = *components.find_visual(native_objects[i]);
        }
        InformationRecordsView values;
        ASSERT_NO_FATAL_FAILURE(capture(request(selections), values));
        ASSERT_EQ(values.results.size(), 6u);
        ASSERT_NO_FATAL_FAILURE(expect_decoded_item_previews(manifest, request(selections), values, native));
        for (size_t i = 0; i < objects.size(); ++i) {
            ASSERT_NO_FATAL_FAILURE(expect_item_preview_rows(values.results[i * 2], values.results[i * 2 + 1], native[i], i == 1));
            ASSERT_TRUE(serialize(kernel::objects().get<Item>(objects[i]), after[i], SerializationProfile::instance));
            EXPECT_EQ(visual_signature(*components.find_visual(native_objects[i])), visual_signature(native[i]));
        }
        EXPECT_EQ(after, before);
        EXPECT_EQ(kernel::objects().object_count(), count);
        EXPECT_EQ(object_mutation_state().epoch, epoch);
        ASSERT_NO_FATAL_FAILURE(record_preview_bytes(values, fallback ? "mixed_default" : "mixed"));
    }
}

TEST_F(AppearanceRecords, ItemPreviewRejectsInvalidSelectionsWithoutCreatingPropsetsOrReplacingOutput)
{
    auto* armor = load<Item>("cloth028.uti");
    ASSERT_NE(armor, nullptr);
    auto* bare = kernel::objects().make<Creature>();
    ASSERT_NE(bare, nullptr);
    owners.push_back(bare->handle());
    auto* missing = kernel::objects().make<Item>();
    ASSERT_NE(missing, nullptr);
    owners.push_back(missing->handle());
    const auto good = request({selection(armor->handle(), "item_preview_setup", {-1}),
        selection(armor->handle(), "item_preview_models", {-1})});
    InformationRecordsView output;
    ASSERT_NO_FATAL_FAILURE(capture(good, output));
    const auto retained = output;
    const auto count = kernel::objects().object_count();
    auto& rt = kernel::runtime();
    rt.free_object_propsets(bare->handle());
    rt.free_object_propsets(missing->handle());
    const auto body_type = rt.type_id("nwn1.propsets.CreatureAppearance", false);
    const auto item_type = rt.type_id("nwn1.propsets.ItemStats", false);
    EXPECT_NE(rt.find_propset_ref(body_type, bare->handle()).storage, ValueStorage::propset);
    EXPECT_NE(rt.find_propset_ref(item_type, missing->handle()).storage, ValueStorage::propset);
    for (int mode = 0; mode < 8; ++mode) {
        auto bad = good;
        std::array<ObjectHandle, 2> parents{}, container_roots{};
        if (mode == 0) { bad.records[1].arguments = {-2}; }
        if (mode == 1) { bad.records[1].arguments = {2}; }
        if (mode == 2) { bad.records[1].arguments.clear(); }
        if (mode == 3) { bad.records[1].arguments = {0, 1}; }
        if (mode == 4) { bad.records[1].owner = scope; }
        if (mode == 5) { bad.records[1].owner = missing->handle(); }
        if (mode == 6) { parents.fill(bare->handle()); }
        if (mode == 7) {
            parents.fill(missing->handle());
            container_roots.fill(bare->handle());
        }
        EXPECT_FALSE(capture_workspace_information_records(manifest, bad, {7, 6, 11}, output, error, parents, container_roots)) << mode;
        EXPECT_EQ(output, retained);
        EXPECT_EQ(kernel::objects().object_count(), count);
        EXPECT_NE(rt.find_propset_ref(body_type, bare->handle()).storage, ValueStorage::propset);
        EXPECT_NE(rt.find_propset_ref(item_type, missing->handle()).storage, ValueStorage::propset);
        EXPECT_NE(error.find("[ec]"), std::string::npos) << error;
    }
}

TEST_F(AppearanceRecords, ItemPreviewRejectsInvalidBodyAndBaseItemDataAtomically)
{
    auto* armor = load<Item>("cloth028.uti");
    auto* actor = load<Creature>("pl_agent_001.utc");
    ASSERT_TRUE(armor && actor);
    ASSERT_NO_FATAL_FAILURE(change(actor, 6));
    auto& rt = kernel::runtime();
    auto* script = rt.load_module_from_source("test.invalid_item_preview", R"(
from nwn1.propsets import { CreatureAppearance, ItemStats };
fn change(actor: Creature, item: Item, mode: int) {
    var body = get_propset!(CreatureAppearance)(actor);
    body.color_skin = mode == 0 ? 300 : 0;
    body.body_part_head = mode == 1 ? 256 : 1;
    if (mode == 2) {
        var stats = get_propset!(ItemStats)(item);
        stats.base_item = 999999;
    }
}
)");
    ASSERT_NE(script, nullptr);
    const auto selected = request({selection(armor->handle(), "item_preview_setup", {-1}),
        selection(armor->handle(), "item_preview_models", {-1})});
    const std::array parents{actor->handle(), actor->handle()};
    InformationRecordsView output;
    ASSERT_NO_FATAL_FAILURE(capture(selected, output, parents));
    const auto retained = output;
    const auto count = kernel::objects().object_count();
    for (int mode : {0, 1, 2}) {
        const auto changed = rt.execute_script(script, "change", {Value::make_object(actor->handle()), Value::make_object(armor->handle()), Value::make_int(mode)});
        ASSERT_TRUE(changed.ok()) << changed.error_message;
        EXPECT_FALSE(capture_workspace_information_records(manifest, selected, {7, 6, 11}, output, error, parents)) << mode;
        EXPECT_EQ(output, retained);
        EXPECT_EQ(kernel::objects().object_count(), count);
        EXPECT_NE(error.find("Item preview"), std::string::npos) << error;
    }
}

TEST_F(AppearanceRecords, ItemPreviewEightOwnersUseOneBoundedRecordBatch)
{
    auto* actor = load<Creature>("pl_agent_001.utc");
    ASSERT_NE(actor, nullptr);
    ASSERT_NO_FATAL_FAILURE(change(actor, 6));
    std::vector<InformationRecordSelection> selected;
    std::vector<ObjectHandle> parents;
    for (size_t i = 0; i < 8; ++i) {
        auto* item = load<Item>("cloth028.uti");
        ASSERT_NE(item, nullptr);
        selected.push_back(selection(item->handle(), "item_preview_setup", {int32_t(i % 2)}));
        selected.push_back(selection(item->handle(), "item_preview_models", {int32_t(i % 2)}));
        parents.push_back(actor->handle());
        parents.push_back(actor->handle());
    }
    const auto count = kernel::objects().object_count();
    InformationRecordsView output;
    ASSERT_NO_FATAL_FAILURE(capture(request(selected), output, parents));
    ASSERT_EQ(output.results.size(), 16u);
    for (size_t i = 0; i < 8; ++i) {
        EXPECT_EQ(output.results[i * 2].selection, selected[i * 2]);
        EXPECT_EQ(output.results[i * 2 + 1].selection, selected[i * 2 + 1]);
        EXPECT_EQ(output.results[i * 2].pages[0].integers[1], int32_t(i % 2));
        EXPECT_GT(output.results[i * 2 + 1].total, 0u);
        EXPECT_LE(output.results[i * 2 + 1].total, 130u);
    }
    EXPECT_EQ(kernel::objects().object_count(), count);
    ASSERT_NO_FATAL_FAILURE(record_preview_bytes(output, "eight_armor_previews"));
}

TEST_F(AppearanceRecords, ItemRecordsMatchNativePartsAndColorsWithoutAuthoredChanges)
{
    auto* armor = load<Item>("cloth028.uti");
    auto* weapon = kernel::objects().load<Item>("nw_wswss001");
    ASSERT_TRUE(armor && weapon);
    owners.push_back(weapon->handle());
    const auto count = kernel::objects().object_count();
    const auto epoch = object_mutation_state().epoch;
    std::vector<WorkbenchAppearanceBinding> bindings;
    kernel::runtime().add_module_path("stdlib/toolset");
    ASSERT_TRUE(load_workbench_appearance_bindings(kernel::runtime(), "toolset.ui", bindings, error)) << error;
    std::vector<InformationRecordSelection> selected;
    ASSERT_TRUE(select_workbench_appearances(bindings, manifest, owners, LanguageID::english, selected, error)) << error;
    ASSERT_EQ(selected.size(), 4u);
    const auto choice = request(selected);
    std::array<nlohmann::json, 2> before, after;
    ASSERT_TRUE(serialize(armor, before[0], SerializationProfile::instance));
    ASSERT_TRUE(serialize(weapon, before[1], SerializationProfile::instance));
    InformationRecordsView records;
    ASSERT_NO_FATAL_FAILURE(capture(choice, records));
    std::vector<WorkbenchAppearance> values;
    ASSERT_TRUE(build_workbench_appearances(bindings, manifest, choice, records, values, error)) << error;
    ASSERT_EQ(values.size(), 2u);
    EXPECT_EQ(values[0].item_parts.size(), 19u);
    EXPECT_EQ(values[0].item_colors.size(), 120u);
    EXPECT_EQ(values[1].item_parts.size(), 3u);
    EXPECT_TRUE(values[1].item_colors.empty());
    VirtualListHost lists;
    ItemEditor editor;
    for (const auto& value : values) {
        ASSERT_TRUE(editor.refresh(kernel::runtime(), value.object, lists));
        const auto native = editor.appearance_input();
        EXPECT_EQ(value.item_parts, (std::vector<ItemEditorPart>{native.parts.begin(), native.parts.end()}));
        EXPECT_EQ(value.item_colors, (std::vector<ItemEditorColor>{native.colors.begin(), native.colors.end()}));
    }
    ASSERT_TRUE(serialize(armor, after[0], SerializationProfile::instance));
    ASSERT_TRUE(serialize(weapon, after[1], SerializationProfile::instance));
    EXPECT_EQ(before, after);
    EXPECT_EQ(kernel::objects().object_count(), count);
    EXPECT_EQ(object_mutation_state().epoch, epoch);
    // Malformed owners/arguments are rejected before a partial batch escapes.
    auto bad = choice;
    bad.records[0].owner = scope;
    const auto retained = records;
    EXPECT_FALSE(capture_workspace_information_records(manifest, bad, {7, 6, 11}, records, error));
    EXPECT_EQ(records, retained);
    EXPECT_NE(error.find("Item Appearance selection"), std::string::npos) << error;
    bad = choice;
    bad.records[1].arguments = {0};
    EXPECT_FALSE(capture_workspace_information_records(manifest, bad, {7, 6, 11}, records, error));
    EXPECT_EQ(records, retained);
}

TEST_F(AppearanceRecords, BodyPreviewRecordsMatchNativeUnequippedVisualWithoutChangingLiveCreature)
{
    auto* creature = load<Creature>("pl_agent_001.utc");
    ASSERT_NE(creature, nullptr);
    auto& runtime = kernel::runtime();
    auto& components = kernel::objects().components();
    const auto owner = creature->handle();
    const auto count = kernel::objects().object_count();
    for (const auto appearance : {6, 23}) {
        for (const auto gender : {0, 1}) {
            for (const auto phenotype : {0, 1}) {
                SCOPED_TRACE(std::to_string(appearance) + "/" + std::to_string(gender) + "/" + std::to_string(phenotype));
                ASSERT_NO_FATAL_FAILURE(change(creature, appearance, 1, 1));
                const auto changed = runtime.execute_script("test.appearance_records", "body_variant",
                    {Value::make_object(owner), Value::make_int(gender), Value::make_int(phenotype)});
                ASSERT_TRUE(changed.ok()) << changed.error_message;
                ASSERT_TRUE(update_appearance_preview_rows(owner, true));
                const auto prior_visual = visual_signature(*components.find_visual(owner));
                nlohmann::json before, after;
                ASSERT_TRUE(serialize(creature, before, SerializationProfile::blueprint));
                const auto epoch = object_mutation_state().epoch;
                InformationRecordsView received;
                ASSERT_NO_FATAL_FAILURE(capture(request({selection(owner, "creature_body_setup"), selection(owner, "creature_body_models")}), received));
                runtime.add_module_path("stdlib/toolset");
                std::vector<BodyPreviewBinding> bindings;
                ASSERT_TRUE(load_body_preview_bindings(runtime, "toolset.ui", bindings, error)) << error;
                std::vector<InformationRecordSelection> selections;
                ASSERT_TRUE(select_workbench_body_previews(bindings, manifest, {&owner, 1}, selections, error)) << error;
                WorkbenchBodyPreviews decoded;
                ASSERT_TRUE(build_workbench_body_previews(bindings, manifest, request(selections), received, decoded, error)) << error;
                ASSERT_EQ(decoded.objects.size(), 1);
                EXPECT_EQ(decoded.objects[0].owner, owner);
                EXPECT_EQ(decoded.objects[0].selection.appearance, appearance);
                EXPECT_EQ(decoded.objects[0].models.size(), received.results[1].total);
                EXPECT_EQ(visual_signature(*components.find_visual(owner)), prior_visual);
                EXPECT_EQ(kernel::objects().object_count(), count);
                EXPECT_EQ(object_mutation_state().epoch, epoch);
                ASSERT_TRUE(serialize(creature, after, SerializationProfile::blueprint));
                EXPECT_EQ(after, before);
                RecordProperty("body_preview_bytes_" + std::to_string(appearance) + "_" + std::to_string(gender) + "_" + std::to_string(phenotype), int(encoded_bytes));

                ASSERT_TRUE(update_appearance_preview_rows(owner, false));
                const auto& native = *components.find_visual(owner);
                ASSERT_EQ(received.results.size(), 2);
                ASSERT_EQ(received.results[0].total, 1);
                const auto& setup = received.results[0].pages[0];
                ASSERT_EQ(setup.integers.size(), 13);
                EXPECT_EQ(setup.integers[0], native.appearance);
                EXPECT_EQ(setup.integers[1], native.body_variant);
                EXPECT_EQ(setup.integers[2], native.base_plt_color_mask);
                for (size_t i = 0; i < 10; ++i) {
                    EXPECT_EQ(setup.integers[3 + i], native.base_plt_colors.data[i]);
                }
                const CreatureModelSelection selected{native.appearance, native.body_variant};
                CreatureModelDisplay rig;
                ASSERT_TRUE(runtime.profile_creature_models({&selected, 1}, {&rig, 1}, error)) << error;
                ASSERT_LE(rig.models.size(), 3);
                ASSERT_EQ(setup.strings.size(), 3);
                for (size_t i = 0; i < 3; ++i) {
                    EXPECT_EQ(setup.strings[i], i < rig.models.size() ? rig.models[i] : "");
                }
                EXPECT_EQ(setup.reals, (std::vector<float>{rig.wing_tail_scale, rig.helmet_scale, rig.hand_item_scale}));
                EXPECT_EQ(setup.booleans, (std::vector<uint8_t>{uint8_t(rig.humanoid), uint8_t(rig.hand_item_visible)}));
                const auto& models = received.results[1];
                ASSERT_EQ(models.total, native.models.size());
                ASSERT_EQ(models.pages.size(), 1);
                const auto& page = models.pages[0];
                ASSERT_EQ(page.strings.size(), models.total * 4);
                ASSERT_EQ(page.integers.size(), models.total * 6);
                for (size_t i = 0; i < models.total; ++i) {
                    const auto& row = native.models[i];
                    EXPECT_EQ(page.strings[i], row.model.view());
                    EXPECT_EQ(page.strings[models.total + i], row.plt_texture.view());
                    EXPECT_EQ(page.strings[models.total * 2 + i], row.attach_to.view());
                    EXPECT_EQ(page.strings[models.total * 3 + i], row.attach_from.view());
                    const std::array fields{row.kind, row.slot, row.part, row.source_part, row.model_part, int32_t(row.flags)};
                    for (size_t j = 0; j < fields.size(); ++j) {
                        EXPECT_EQ(page.integers[models.total * j + i], fields[j]);
                    }
                    EXPECT_EQ(row.plt_color_mask, 0);
                }
                ASSERT_TRUE(update_appearance_preview_rows(owner, true));
                EXPECT_EQ(visual_signature(*components.find_visual(owner)), prior_visual);
            }
        }
    }
}

TEST_F(AppearanceRecords, BodyPreviewBatchesRejectWithoutMaterializingOrReplacingState)
{
    auto* creature = load<Creature>("pl_agent_001.utc");
    auto* placeable = load<Placeable>("arrowcorpse001.utp");
    ASSERT_NE(creature, nullptr);
    ASSERT_NE(placeable, nullptr);
    const auto owner = creature->handle();
    ASSERT_TRUE(update_appearance_preview_rows(owner, true));
    const auto prior_visual = visual_signature(*kernel::objects().components().find_visual(owner));
    const auto good = request({selection(owner, "creature_body_setup"), selection(owner, "creature_body_models")});
    InformationRecordsView output;
    ASSERT_NO_FATAL_FAILURE(capture(good, output));
    const auto prior = output;
    for (const auto color : {-1, 256}) {
        auto result = kernel::runtime().execute_script("test.appearance_records", "skin_color", {Value::make_object(owner), Value::make_int(color)});
        ASSERT_TRUE(result.ok()) << result.error_message;
        EXPECT_FALSE(capture_workspace_information_records(manifest, good, {7, 6, 11}, output, error));
        EXPECT_EQ(output, prior);
    }
    auto reset_color = kernel::runtime().execute_script("test.appearance_records", "skin_color", {Value::make_object(owner), Value::make_int(0)});
    ASSERT_TRUE(reset_color.ok()) << reset_color.error_message;
    auto bad_gender = kernel::runtime().execute_script("test.appearance_records", "body_variant", {Value::make_object(owner), Value::make_int(-1), Value::make_int(0)});
    ASSERT_TRUE(bad_gender.ok()) << bad_gender.error_message;
    EXPECT_FALSE(capture_workspace_information_records(manifest, good, {7, 6, 11}, output, error));
    EXPECT_EQ(output, prior);
    auto reset_gender = kernel::runtime().execute_script("test.appearance_records", "body_variant", {Value::make_object(owner), Value::make_int(0), Value::make_int(0)});
    ASSERT_TRUE(reset_gender.ok()) << reset_gender.error_message;
    for (const auto name : {"creature_body_setup", "creature_body_models"}) {
        auto bad = good;
        bad.records.push_back(selection(placeable->handle(), name));
        EXPECT_FALSE(capture_workspace_information_records(manifest, bad, {7, 6, 11}, output, error));
        EXPECT_EQ(output, prior);
        bad = request({selection(owner, name, {1})});
        EXPECT_FALSE(capture_workspace_information_records(manifest, bad, {7, 6, 11}, output, error));
        EXPECT_EQ(output, prior);
    }
    ASSERT_NO_FATAL_FAILURE(change(creature, 6, INT32_MAX));
    EXPECT_FALSE(capture_workspace_information_records(manifest, good, {7, 6, 11}, output, error));
    EXPECT_EQ(output, prior);
    ASSERT_NO_FATAL_FAILURE(change(creature, INT32_MAX));
    EXPECT_FALSE(capture_workspace_information_records(manifest, good, {7, 6, 11}, output, error));
    EXPECT_EQ(output, prior);
    EXPECT_EQ(visual_signature(*kernel::objects().components().find_visual(owner)), prior_visual);
    kernel::runtime().free_object_propsets(owner);
    EXPECT_FALSE(capture_workspace_information_records(manifest, good, {7, 6, 11}, output, error));
    EXPECT_EQ(output, prior);
    for (const auto name : {"nwn1.propsets.CreatureAppearance", "nwn1.propsets.CreatureStats"}) {
        const auto type = kernel::runtime().type_id(name, false);
        EXPECT_NE(kernel::runtime().find_propset_ref(type, owner).storage, ValueStorage::propset);
    }
}

TEST_F(AppearanceRecords, MixedBodyPreviewOwnersUseTheSameBatchAndOwnTheirResults)
{
    auto* first = load<Creature>("pl_agent_001.utc");
    auto* second = load<Creature>("pl_agent_001.utc");
    ASSERT_NE(first, nullptr);
    ASSERT_NE(second, nullptr);
    ASSERT_NO_FATAL_FAILURE(change(second, 23));
    InformationRecordsView separate[2], combined;
    std::vector<InformationRecordSelection> selections;
    for (size_t i = 0; i < 2; ++i) {
        const std::array pair{selection(owners[i], "creature_body_setup"), selection(owners[i], "creature_body_models")};
        ASSERT_NO_FATAL_FAILURE(capture(request({pair.begin(), pair.end()}), separate[i]));
        selections.insert(selections.end(), pair.begin(), pair.end());
    }
    ASSERT_NO_FATAL_FAILURE(capture(request(selections), combined));
    ASSERT_EQ(combined.results.size(), 4);
    for (size_t i = 0; i < 4; ++i) {
        EXPECT_EQ(combined.results[i], separate[i / 2].results[i % 2]);
    }
    kernel::runtime().add_module_path("stdlib/toolset");
    std::vector<BodyPreviewBinding> bindings;
    ASSERT_TRUE(load_body_preview_bindings(kernel::runtime(), "toolset.ui", bindings, error)) << error;
    WorkbenchBodyPreviews decoded;
    ASSERT_TRUE(build_workbench_body_previews(bindings, manifest, request(selections), combined, decoded, error)) << error;
    ASSERT_EQ(decoded.objects.size(), 2);
    EXPECT_EQ(decoded.objects[0].owner, owners[0]);
    EXPECT_EQ(decoded.objects[1].owner, owners[1]);
    const auto retained = combined;
    for (auto owner : owners) {
        kernel::objects().destroy(owner);
    }
    owners.clear();
    EXPECT_EQ(combined, retained);
    EXPECT_EQ(combined.results[0].pages[0].integers[0], 6);
    EXPECT_EQ(combined.results[2].pages[0].integers[0], 23);
    EXPECT_EQ(decoded.objects[0].selection.appearance, 6);
    EXPECT_EQ(decoded.objects[1].selection.appearance, 23);
    EXPECT_FALSE(decoded.objects[0].models.empty());
}

TEST_F(AppearanceRecords, InstalledWidgetBindingsDecodeCompleteMixedOwnerRecords)
{
    auto* creature = load<Creature>("pl_agent_001.utc");
    auto* placeable = load<Placeable>("arrowcorpse001.utp");
    auto* door = load<Door>("door_ttr_002.utd");
    ASSERT_NE(creature, nullptr);
    ASSERT_NE(placeable, nullptr);
    ASSERT_NE(door, nullptr);
    kernel::runtime().add_module_path("stdlib/toolset");
    std::vector<WorkbenchAppearanceBinding> bindings;
    ASSERT_TRUE(load_workbench_appearance_bindings(kernel::runtime(), "toolset.ui", bindings, error)) << error;
    std::vector<InformationRecordSelection> selections;
    ASSERT_TRUE(select_workbench_appearances(bindings, manifest, owners, LanguageID::english, selections, error)) << error;
    const auto selected = request(selections);
    InformationRecordsView received;
    capture(selected, received);
    ASSERT_FALSE(HasFatalFailure());
    std::vector<WorkbenchAppearance> output;
    ASSERT_TRUE(build_workbench_appearances(bindings, manifest, selected, received, output, error)) << error;
    ASSERT_EQ(output.size(), 3);
    EXPECT_EQ(output[0].fields[0]->value, object_appearance(kernel::runtime(), owners[0]));
    const auto colors = creature_color_editor_rows(kernel::runtime(), owners[0]);
    ASSERT_EQ(output[0].colors.size(), colors.size());
    for (size_t i = 0; i < colors.size(); ++i) {
        EXPECT_EQ(output[0].colors[i].value, colors[i].value);
        EXPECT_EQ(output[0].colors[i].palette, colors[i].palette);
        EXPECT_EQ(output[0].colors[i].label, colors[i].label);
    }
    EXPECT_EQ(output[0].parts.size(), 19);
    EXPECT_EQ(output[1].fields[0]->value, object_appearance(kernel::runtime(), owners[1]));
    EXPECT_TRUE(output[1].parts.empty());
    EXPECT_EQ(output[2].fields[0]->source, "Generic Door");
    EXPECT_TRUE(output[2].colors.empty());
}

TEST_F(AppearanceRecords, ReceivedCurrentValuesPreserveNativeAppearanceMarkup)
{
    ASSERT_NE(load<Creature>("pl_agent_001.utc"), nullptr);
    ASSERT_NE(load<Placeable>("arrowcorpse001.utp"), nullptr);
    ASSERT_NE(load<Door>("door_ttr_002.utd"), nullptr);
    kernel::runtime().add_module_path("stdlib/toolset");
    std::vector<WorkbenchAppearanceBinding> bindings;
    ASSERT_TRUE(load_workbench_appearance_bindings(kernel::runtime(), "toolset.ui", bindings, error)) << error;
    std::vector<InformationRecordSelection> selections;
    ASSERT_TRUE(select_workbench_appearances(bindings, manifest, owners, LanguageID::english, selections, error)) << error;
    const auto selected = request(selections);
    InformationRecordsView received;
    capture(selected, received);
    ASSERT_FALSE(HasFatalFailure());
    std::vector<WorkbenchAppearance> presentations;
    ASSERT_TRUE(build_workbench_appearances(bindings, manifest, selected, received, presentations, error)) << error;
    const auto render = [](const AppearanceViewState& state) {
        std::string markup;
        ObjectWorkbenchTarget target{.object = state.appearance_object, .surface = ObjectWorkbenchSurface::appearance, .matches_active_tab = true, .details_ready = true, .external = state.external};
        if (target.object.type == ObjectType::creature) {
            append_appearance_catalog_field_markup(markup, state, AppearanceEditorField::appearance);
            append_creature_accessories_markup(markup, state, target);
            append_creature_colors_markup(markup, state, target);
        } else if (target.object.type == ObjectType::placeable) {
            append_placeable_appearance_markup(markup, state);
        } else {
            append_door_appearance_markup(markup, state);
        }
        return markup;
    };
    for (size_t i = 0; i < owners.size(); ++i) {
        AppearanceViewState native;
        rebuild_active_appearances(native, 1, owners[i]);
        const auto baseline = render(native);
        AppearanceViewState external;
        external.appearance_object = owners[i];
        external.external = true;
        external.received = presentations[i];
        auto markup = render(external);
        // The existing layout/content stays identical; only the explicit
        // read-only explanation and disabled control attributes are added.
        const std::array additions{
            std::string{"<div class=\"property_tree_empty\">Server appearance is read-only.</div>"},
            std::string{" disabled=\"disabled\" title=\"Read-only server appearance\""},
            std::string{"disabled=\"disabled\" "}};
        for (const auto& addition : additions) {
            size_t position = 0;
            while ((position = markup.find(addition, position)) != std::string::npos) {
                markup.erase(position, addition.size());
            }
        }
        EXPECT_EQ(markup, baseline) << int(owners[i].type);
    }
}

TEST_F(AppearanceRecords, MixedCurrentAppearanceRowsMatchLocalCataloguesWithoutObjectMutation)
{
    auto* creature = load<Creature>("pl_agent_001.utc");
    auto* placeable = load<Placeable>("arrowcorpse001.utp");
    auto* door = load<Door>("door_ttr_002.utd");
    ASSERT_NE(creature, nullptr);
    ASSERT_NE(placeable, nullptr);
    ASSERT_NE(door, nullptr);
    std::array<nlohmann::json, 3> before, after;
    ASSERT_TRUE(serialize(creature, before[0], SerializationProfile::blueprint));
    ASSERT_TRUE(serialize(placeable, before[1], SerializationProfile::blueprint));
    ASSERT_TRUE(serialize(door, before[2], SerializationProfile::blueprint));
    const auto count = kernel::objects().object_count();
    InformationRecordsView output;
    capture(request({selection(owners[0], "object_appearance", {0}),
                selection(owners[1], "object_appearance", {0}), selection(owners[2], "object_appearance", {0})}),
        output);
    ASSERT_FALSE(HasFatalFailure());
    ASSERT_EQ(output.results.size(), 3);
    for (size_t i = 0; i < 2; ++i) {
        const auto& value = output.results[i];
        ASSERT_EQ(value.pages.size(), 1);
        ASSERT_GE(value.total, 1);
        const auto& page = value.pages[0];
        AppearanceCatalog catalog;
        ASSERT_TRUE(build_appearance_catalog(i ? AppearanceCatalogKind::placeable : AppearanceCatalogKind::creature, catalog));
        const auto current = object_appearance(kernel::runtime(), owners[i]);
        ASSERT_TRUE(current);
        const auto* local = find_appearance_catalog_row(catalog, *current);
        ASSERT_NE(local, nullptr);
        EXPECT_EQ(page.integers[0], *current);
        EXPECT_EQ(page.strings[0], "appearance");
        EXPECT_EQ(page.strings[value.total], local->name);
        EXPECT_EQ(page.strings[value.total * 2], local->model);
        EXPECT_EQ(page.booleans[0], 1);
    }
    const auto pair = door_appearance(kernel::runtime(), owners[2]);
    ASSERT_TRUE(pair);
    const auto& page = output.results[2].pages[0];
    ASSERT_EQ(output.results[2].total, 1);
    ASSERT_EQ(pair->appearance, 0); // This fixture is a portable generic Door.
    const auto* local = kernel::rules().genericdoors.get(GenericDoor::make(pair->generic_type));
    ASSERT_NE(local, nullptr);
    EXPECT_EQ(page.integers[0], pair->generic_type);
    EXPECT_EQ(page.strings[1], local->editor_name());
    EXPECT_EQ(page.strings[2], local->model.view());
    EXPECT_EQ(page.strings[3], "Generic Door");
    EXPECT_EQ(kernel::objects().object_count(), count);
    ASSERT_TRUE(serialize(creature, after[0], SerializationProfile::blueprint));
    ASSERT_TRUE(serialize(placeable, after[1], SerializationProfile::blueprint));
    ASSERT_TRUE(serialize(door, after[2], SerializationProfile::blueprint));
    EXPECT_EQ(before, after);
    kernel::objects().destroy(owners[0]);
    owners[0] = ObjectHandle{};
    EXPECT_FALSE(output.results[0].pages[0].strings.empty());
}

TEST_F(AppearanceRecords, CurrentAccessoriesColorsAndVisibleBodyPartsMatchExistingEditors)
{
    auto* creature = load<Creature>("pl_agent_001.utc");
    ASSERT_NE(creature, nullptr);
    ASSERT_NO_FATAL_FAILURE(change(creature, 6, 1, 1));
    InformationRecordsView output;
    capture(request({selection(owners[0], "object_appearance", {0}),
                selection(owners[0], "creature_colors"), selection(owners[0], "creature_body_parts")}),
        output);
    ASSERT_FALSE(HasFatalFailure());
    ASSERT_EQ(output.results.size(), 3);
    ASSERT_EQ(output.results[0].total, 3);
    const auto& fields = output.results[0].pages[0];
    for (size_t i = 1; i < 3; ++i) {
        AppearanceCatalog catalog;
        ASSERT_TRUE(build_appearance_catalog(i == 1 ? AppearanceCatalogKind::wing : AppearanceCatalogKind::tail, catalog));
        const auto* row = find_appearance_catalog_row(catalog, 1);
        ASSERT_NE(row, nullptr);
        EXPECT_EQ(fields.integers[i], row->id);
        EXPECT_EQ(fields.strings[i + 3], row->name);
        EXPECT_EQ(fields.strings[i + 6], row->model);
    }
    const auto colors = creature_color_editor_rows(kernel::runtime(), owners[0]);
    const auto& color_rows = output.results[1];
    ASSERT_EQ(color_rows.total, colors.size());
    ASSERT_EQ(colors.size(), 4);
    for (size_t i = 0; i < colors.size(); ++i) {
        EXPECT_EQ(color_rows.pages[0].integers[i], colors[i].color);
        EXPECT_EQ(color_rows.pages[0].integers[colors.size() + i], colors[i].value);
        EXPECT_EQ(color_rows.pages[0].integers[2 * colors.size() + i], colors[i].palette);
        EXPECT_EQ(color_rows.pages[0].strings[i], colors[i].label);
    }
    const auto body = creature_body_part_editor_snapshot(kernel::runtime(), owners[0]);
    ASSERT_TRUE(body);
    const auto& parts = output.results[2];
    size_t index = 0;
    for (const auto& row : kernel::rules().creature_body_parts.parts(body->assembly)) {
        if (!(row.flags & creature_body_part_info_flag_editor_visible)) { continue; }
        ASSERT_LT(index, parts.total);
        EXPECT_EQ(parts.pages[0].integers[index], row.part_id);
        EXPECT_EQ(parts.pages[0].integers[parts.total + index], body->values[row.part_id]);
        EXPECT_EQ(parts.pages[0].strings[index], row.label);
        ++index;
    }
    EXPECT_GT(index, 0);
    EXPECT_EQ(index, parts.total);
    RecordProperty("selected_body_parts", int(index));
    RecordProperty("creature_inspection_bytes", int(encoded_bytes));
    ASSERT_NO_FATAL_FAILURE(change(creature, 23));
    capture(request({selection(owners[0], "creature_colors"), selection(owners[0], "creature_body_parts")}), output);
    ASSERT_FALSE(HasFatalFailure());
    EXPECT_EQ(output.results[0].total, 0);
    EXPECT_EQ(output.results[1].total, 0);
}

TEST_F(AppearanceRecords, UnknownAppearanceIsUnavailableAndMalformedBatchesPreservePreviousOutput)
{
    auto* creature = load<Creature>("pl_agent_001.utc");
    auto* placeable = load<Placeable>("arrowcorpse001.utp");
    ASSERT_NE(creature, nullptr);
    ASSERT_NE(placeable, nullptr);
    ASSERT_NO_FATAL_FAILURE(change(creature, INT32_MAX));
    InformationRecordsView output;
    const auto good = request({selection(owners[0], "object_appearance", {0})});
    capture(good, output);
    ASSERT_FALSE(HasFatalFailure());
    ASSERT_EQ(output.results[0].total, 1);
    EXPECT_EQ(output.results[0].pages[0].integers[0], INT32_MAX);
    EXPECT_EQ(output.results[0].pages[0].booleans[0], 0);
    const auto prior = output;
    for (int mode = 0; mode < 6; ++mode) {
        auto bad = good;
        if (mode == 0) { bad.records.push_back(selection(module, "object_appearance", {0})); }
        if (mode == 1) { bad.records.push_back(selection(owners[1], "creature_colors")); }
        if (mode == 2) { bad.records.push_back(selection(owners[1], "creature_body_parts")); }
        if (mode == 3) { bad.records[0].arguments = {-1}; }
        if (mode == 4) { bad.records[0].arguments = {6}; }
        if (mode == 5) { bad.records[0].arguments = {}; }
        EXPECT_FALSE(capture_workspace_information_records(manifest, bad, {7, 6, 11}, output, error)) << mode;
        EXPECT_EQ(output, prior);
        EXPECT_FALSE(error.empty());
    }
    kernel::runtime().free_object_propsets(owners[0]);
    EXPECT_FALSE(capture_workspace_information_records(manifest, good, {7, 6, 11}, output, error));
    EXPECT_EQ(output, prior);
    const auto type = kernel::runtime().type_id("nwn1.propsets.CreatureAppearance", false);
    EXPECT_NE(kernel::runtime().find_propset_ref(type, owners[0]).storage, ValueStorage::propset);
    ASSERT_NO_FATAL_FAILURE(change(creature, 6)); // Only Appearance is restored.
    const auto no_stats = request({selection(owners[0], "creature_body_parts")});
    EXPECT_FALSE(capture_workspace_information_records(manifest, no_stats, {7, 6, 11}, output, error));
    EXPECT_EQ(output, prior);
    const auto stats = kernel::runtime().type_id("nwn1.propsets.CreatureStats", false);
    EXPECT_NE(kernel::runtime().find_propset_ref(stats, owners[0]).storage, ValueStorage::propset);
}

TEST_F(AppearanceRecords, TilesetDoorNamesAndModelsUseTheSelectedSourceAndInvalidRowsStayUnavailable)
{
    auto* door = load<Door>("door_ttr_002.utd");
    ASSERT_NE(door, nullptr);
    const auto& entries = kernel::rules().doortypes.entries;
    const auto found = std::ranges::find_if(entries, [](const auto& value) { return value.valid(); });
    ASSERT_NE(found, entries.end());
    const int32_t id = int32_t(found - entries.begin());
    ASSERT_NE(id, 0);
    for (const auto selected : {id, INT32_MAX}) {
        auto changed = kernel::runtime().execute_script("test.appearance_records", "change_door",
            {Value::make_object(door->handle()), Value::make_int(selected), Value::make_int(0)});
        ASSERT_TRUE(changed.ok()) << changed.error_message;
        InformationRecordsView output;
        capture(request({selection(owners[0], "object_appearance", {0})}), output);
        ASSERT_FALSE(HasFatalFailure());
        ASSERT_EQ(output.results[0].total, 1);
        const auto& row = output.results[0].pages[0];
        EXPECT_EQ(row.integers[0], selected);
        EXPECT_EQ(row.strings[3], "Tileset Door");
        if (selected == id) {
            EXPECT_EQ(row.strings[1], found->editor_name());
            EXPECT_EQ(row.strings[2], found->model.view());
        } else {
            EXPECT_EQ(row.booleans[0], 0);
            EXPECT_TRUE(row.strings[1].empty());
            EXPECT_TRUE(row.strings[2].empty());
        }
    }
}

TEST_F(AppearanceRecords, ServerCustomStringsAndFallbackLabelsAreResolvedBeforeTransfer)
{
    auto* creature = load<Creature>("pl_agent_001.utc");
    ASSERT_NE(creature, nullptr);
    ASSERT_NO_FATAL_FAILURE(change(creature, 6));
    auto& info = kernel::rules().appearances.entries[6];
    const auto previous = info;
    const auto cleanup = create_scope_exit([&] {
        info = previous;
        kernel::strings().unload_custom_tlk();
    });
    ASSERT_TRUE(kernel::strings().load_custom_tlk(nw::test::dedicated_dialog_tlk().value()));
    info.string_ref = 0x01001000;
    const auto selected = request({selection(owners[0], "object_appearance", {0})});
    InformationRecordsView output;
    capture(selected, output);
    ASSERT_FALSE(HasFatalFailure());
    EXPECT_EQ(output.results[0].pages[0].strings[output.results[0].total], "Stay here and don't move until I return.");
    const auto retained = output;
    info.string_ref = UINT32_MAX;
    info.label = "Module_Appearance_Label";
    capture(selected, output);
    ASSERT_FALSE(HasFatalFailure());
    EXPECT_EQ(output.results[0].pages[0].strings[output.results[0].total], "Module Appearance Label");
    EXPECT_EQ(retained.results[0].pages[0].strings[retained.results[0].total], "Stay here and don't move until I return.");
}
} // namespace
