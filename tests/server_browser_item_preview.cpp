#include "../tools/client/browser_item_preview.hpp"
#include "../tools/client/object_workbench_view.hpp"
#include "../tools/client/viewer_viewport.hpp"
#include "../tools/client/workspace.hpp"
#include "render_test_gfx.hpp"
#include "server_browser_assets_fixture.hpp"

#include <nw/render/viewer/device.hpp>
#include <nw/util/scope_exit.hpp>

namespace {
namespace viewer = nw::render::viewer;
using Phase = BrowserItemPreviewsPhase;
using T = smalls::DataValueType;

class BrowserItemPreviewsTest : public BrowserAssetAcquisition {
protected:
    TestGfxRuntime gfx;
    std::unique_ptr<viewer::ViewerDevice> device;
    std::unique_ptr<viewer::PreviewRenderResources> cpu_resources;
    std::unique_ptr<viewer::ViewerSession> viewport, item_viewport;
    BrowserDetails details;
    ObjectWorkbenchViewState widget;
    WorkspaceState workspace;
    BrowserViews views;
    BrowserAreaPresentation presentation;
    BrowserItemPreviews demand;
    const ObjectHandle area{ObjectID{40000}, ObjectType::area, 7};
    const ObjectHandle owner{ObjectID{40001}, ObjectType::item, 7};
    const ObjectHandle other{ObjectID{40002}, ObjectType::creature, 7};
    uint32_t resource = 0;
    uint64_t now = 100, subscription = 3;
    size_t downloads = 0;
    std::shared_ptr<render::RenderModel> original;
    std::vector<ViewInterestMessage> opens, applied, closed;
    std::vector<ViewSendState> senders;
    bool malformed = false, missing = false, mannequin = false;
    std::string active_path = "selected.caf.json";
    virtual bool uses_graphics() const { return true; }
    std::vector<PreviewRecordBinding> bindings{
        {PreviewRecordRole::setup, "form", {"look", "variant", "rigs", "mask", "tints", "scale_a", "scale_b", "scale_c", "parts", "hands", "rigged"}},
        {PreviewRecordRole::models, "pieces", {"mesh", "palette", "to", "from", "kind", "slot", "part", "source", "value", "flags", "mask", "colors"}}};
    static smalls::RecordColumn column(std::string name, T type, uint32_t count = 0)
    {
        const std::string label = type == T::integer ? "int" : type == T::floating ? "float"
            : type == T::boolean                                                   ? "bool"
                                                                                   : "resref";
        return {std::move(name), count ? label + "[" + std::to_string(count) + "]" : label, label, type, count != 0, count ? count : 1};
    }
    void scene()
    {
        auto value = std::make_unique<viewer::PreviewScene>();
        value->is_area = true;
        value->owns_root_object = false;
        value->external_object_identities = true;
        value->area_objects = {owner, other};
        original = std::make_shared<render::RenderModel>();
        original->bounds = {{0, 0, 0}, {1, 1, 1}};
        value->add(original);
        value->static_area_model_info[0] = {.kind = ObjectType::item, .object = owner};
        value->area_render_scene = std::make_unique<viewer::AreaRenderScene>();
        value->area_render_scene->rebuild(*value);
        ASSERT_TRUE(viewport->install_prepared_area(value, "selected.caf.json"));
        viewport->set_area_object_selection_enabled(true);
        ASSERT_TRUE(viewport->set_area_object_selection(owner));
        presentation = {.area_request = 1, .context = {7, 1, 1}, .catalog_generation = session.generation, .service_generation = kernel::services().generation(), .scene_generation = viewport->scene_generation(), .session_directory = session.directory, .area = area};
    }
    void SetUp() override
    {
        BrowserAssetAcquisition::SetUp();
        if (uses_graphics()) {
            if (!gfx.initialize()) { GTEST_SKIP() << "Offscreen graphics context unavailable"; }
            device = std::make_unique<viewer::ViewerDevice>(gfx.context, kernel::resman());
            ASSERT_TRUE(device->initialize({.shader_roots = viewer_shader_roots()}));
        } else {
            cpu_resources = std::make_unique<viewer::PreviewRenderResources>(nullptr);
        }
        auto& render = device ? *device->preview_resources() : *cpu_resources;
        viewport = std::make_unique<viewer::ViewerSession>(render);
        item_viewport = std::make_unique<viewer::ViewerSession>(render);
        std::string bytes{ResourceData::from_file("test_data/user/development/test_mtr_material.mdl").bytes.string_view()};
        const std::string from = "test_mtr_material";
        size_t pos = 0;
        while ((pos = bytes.find(from, pos)) != bytes.npos) {
            bytes.replace(pos, from.size(), "zz_item_model");
            pos += 13;
        }
        add("zz_item_model.mdl", bytes);
        resource = add("selected.caf.json", "{}");
        mount();
        kernel::resman().unfreeze();
        ASSERT_TRUE(kernel::resman().load_module(session.resources_path));
        kernel::resman().build_registry();
        session.sequence = std::max(session.sequence, uint64_t{3});
        views.world = 7;
        views.generation = session.generation;
        views.discovered = true;
        views.capabilities = view_read_capabilities_mask;
        views.last_request = session.sequence;
        views.last_subscription = 3;
        AreaViewSnapshot snapshot{{7, 1, 1}, {.area = area, .width = 1, .height = 1, .tileset = "t"}};
        snapshot.view.tiles.resize(1);
        snapshot.view.objects = {{.object = owner, .position = {3, 4, 0}}, {.object = other}};
        views.rows[0] = {.phase = BrowserViewPhase::live, .kind = ViewKind::area, .resource = resource, .request = 1, .accepted = {ViewInterestOp::accepted, {ViewKind::area, snapshot.context}, 1, area}, .snapshot = snapshot};
        PropsetManifestView metadata{{7, 2, 1}, {7, 9, {}, {{"form", {}, 0, {3, "other.Form", {column("look", T::integer), column("variant", T::integer), column("rigs", T::resref, 3), column("mask", T::integer), column("tints", T::integer, 10), column("scale_a", T::floating), column("scale_b", T::floating), column("scale_c", T::floating), column("parts", T::boolean), column("hands", T::boolean), column("rigged", T::boolean)}, {"variant"}}}, {"pieces", {}, 0, {3, "other.Piece", {column("mesh", T::resref), column("palette", T::resref), column("to", T::resref), column("from", T::resref), column("kind", T::integer), column("slot", T::integer), column("part", T::integer), column("source", T::integer), column("value", T::integer), column("flags", T::integer), column("mask", T::integer), column("colors", T::integer, 10)}, {"variant"}}}}}};
        ASSERT_TRUE(validate_propset_manifests({&metadata.manifest, 1}, error)) << error;
        ViewInterestMessage accepted{ViewInterestOp::accepted, {ViewKind::propset_manifest, metadata.context}, 2};
        accepted.propset_generation = 9;
        views.rows[12] = {.phase = BrowserViewPhase::live, .kind = ViewKind::propset_manifest, .request = 2, .accepted = accepted, .snapshot = metadata};
        RuleCatalogueManifestView rules{{7, 3, 1}, 77, {}};
        const ViewTransferKey key{ViewKind::rule_catalogue_manifest, rules.context};
        ViewSnapshot rules_snapshot = rules;
        ASSERT_TRUE(install_rule_catalogue_manifests({&key, 1}, {&rules_snapshot, 1}, {&views.rule_catalogues, 1}, error)) << error;
        accepted = {ViewInterestOp::accepted, key, 3};
        accepted.catalogue_generation = 77;
        views.rows[18] = {.phase = BrowserViewPhase::live, .kind = ViewKind::rule_catalogue_manifest, .request = 3, .accepted = accepted, .snapshot = rules_snapshot};
        scene();
        workspace.open_area_tab("selected.caf.json", "Selected");
        workspace.read_only = true;
        bind_root();
    }
    void bind_root(uint64_t inventory = 0)
    {
        const auto selection = capture_browser_area_selection(session, views, *viewport, presentation,
            active_path, browser_selected_object(*viewport, presentation));
        ASSERT_TRUE(selection);
        const ObjectInspection inspection{{owner, ObjectInspectionSurface::details, LanguageID::english}, {}};
        ASSERT_TRUE(publish_object_workbench_inspections({&inspection, 1}, "Selected Item", widget, workspace, error)) << error;
        details = {.phase = BrowserDetailsPhase::installed, .selection = *selection, .area = presentation.area, .object = owner, .inventory_request = inventory, .inventory_context = inventory ? row(inventory).accepted.key.context : ViewContext{}, .tab_id = workspace.active_tab_id(), .manifest_request = 2, .manifest_generation = 9, .rules_request = 3, .rules_generation = 77, .publication = widget.object_details_publication};
    }
    void TearDown() override
    {
        demand = {};
        item_viewport.reset();
        if (viewport) { viewport->clear(); }
        original.reset();
        viewport.reset();
        device.reset();
        cpu_resources.reset();
        views = {};
        kernel::resman().unload_module();
        BrowserAssetAcquisition::TearDown();
    }
    bool begin(int32_t variant = -1) { return begin_browser_item_previews(session, views, *viewport, presentation, widget, workspace,
        details, bindings, variant, *item_viewport, now, demand, error); }
    Phase advance() { return advance_browser_item_previews(session, views, *viewport, presentation, widget, workspace,
        details, *item_viewport, ++now, demand); }
    bool cancel() { return cancel_browser_item_previews(session, views, *item_viewport, now, demand, error); }
    BrowserView& row(uint64_t request)
    {
        auto it = std::ranges::find(views.rows, request, &BrowserView::request);
        EXPECT_NE(it, views.rows.end());
        return it == views.rows.end() ? views.rows[0] : *it;
    }
    template <typename Message>
    void receive(const Message& message)
    {
        std::string bytes;
        if constexpr (std::is_same_v<Message, ViewInterestMessage>) {
            ASSERT_TRUE(encode_view_interests({&message, 1}, {&bytes, 1}, error)) << error;
        } else {
            ASSERT_TRUE(encode_view_transfers({&message, 1}, {&bytes, 1}, error)) << error;
        }
        const std::string_view encoded = bytes;
        ASSERT_TRUE(receive_browser_view_messages(views, {&encoded, 1}, now, error)) << error;
    }
    void send(const ViewInterestMessage& open)
    {
        opens.push_back(open);
        const bool cancelled = row(open.request).cancelled;
        ViewInterestMessage accepted{ViewInterestOp::accepted, {ViewKind::information_records, {7, ++subscription, 1}}, open.request, open.area};
        accepted.object = open.object;
        accepted.propset_generation = open.propset_generation;
        accepted.manifest_subscription = open.manifest_subscription;
        accepted.catalogue_generation = open.catalogue_generation;
        receive(accepted);
        if (cancelled) { return; }
        const int32_t variant = open.records[0].arguments[0] < 0 ? 4 : open.records[0].arguments[0];
        InformationRecordPage page{{mannequin ? 100000 : -1, variant, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
            {1, 1, 1}, {0, 1, uint8_t(mannequin)}, {mannequin ? (missing ? "missing_rig" : "zz_item_model") : "", "", ""}};
        if (malformed) { page.integers[3] = 999; }
        InformationRecordsView records{accepted.key.context, presentation.area, 9, 2, 77, {{open.records[0], 1, {page}}}};
        if (mannequin) {
            records.results.push_back({open.records[1], 0, {{}}});
        } else {
            records.results.push_back({open.records[1], 1, {{{1, -1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0}, {}, {}, {missing ? "missing_optional" : "zz_item_model", "", "", ""}}}});
        }
        ViewSnapshot snapshot = records;
        auto& sender = senders.emplace_back();
        ASSERT_TRUE(prepare_view_sends({&snapshot, 1}, {&sender, 1}, now, error)) << error;
        receive(sender.begin);
    }
    void pump()
    {
        std::array<std::string, 4> messages;
        ASSERT_TRUE(next_browser_view_messages(views, messages, now, error)) << error;
        for (const auto& bytes : messages) {
            if (bytes.empty()) { continue; }
            const std::string_view encoded = bytes;
            if (encoded.starts_with("RNVI")) {
                ViewInterestMessage message;
                ASSERT_TRUE(decode_view_interests({&encoded, 1}, {&message, 1}, error)) << error;
                if (message.op == ViewInterestOp::open) {
                    send(message);
                } else if (message.op == ViewInterestOp::applied) {
                    applied.push_back(message);
                    if (message.request == demand.request) {
                        EXPECT_EQ(demand.phase, Phase::installed);
                        EXPECT_TRUE(item_viewport->scene());
                        EXPECT_EQ(item_viewport->active_object(), owner);
                        EXPECT_EQ(item_viewport->scene_generation(), demand.installed_scene);
                    }
                    receive(message);
                } else {
                    ASSERT_EQ(message.op, ViewInterestOp::close);
                    closed.push_back(message);
                    message.op = ViewInterestOp::closed;
                    receive(message);
                }
            } else {
                ViewTransferMessage request, reply;
                ASSERT_TRUE(decode_view_transfers({&encoded, 1}, {&request, 1}, error)) << error;
                const auto sender = std::ranges::find(senders, request.key, [](const auto& value) { return value.begin.key; });
                ASSERT_NE(sender, senders.end());
                ViewTransferStatus status;
                ASSERT_TRUE(handle_view_requests({&*sender, 1}, {&request, 1}, {&reply, 1}, {&status, 1}, now));
                if (reply.op != ViewTransferOp::none) { receive(reply); }
            }
        }
        if (!session.queued.empty()) {
            exchange();
            ++downloads;
        }
    }
    void ready()
    {
        ASSERT_EQ(advance(), Phase::loading);
        ASSERT_NE(demand.request, 0);
        for (int i = 0; i < 40 && row(demand.request).phase != BrowserViewPhase::ready; ++i) {
            ++now;
            pump();
        }
        ASSERT_EQ(row(demand.request).phase, BrowserViewPhase::ready);
    }
    void finish()
    {
        for (int i = 0; i < 2000; ++i) {
            const auto phase = advance();
            ASSERT_NE(phase, Phase::failed) << demand.diagnostic;
            ASSERT_NE(phase, Phase::reset_required) << demand.diagnostic;
            pump();
            if (HasFatalFailure()) { return; }
            if (phase == Phase::installed && row(demand.request).phase == BrowserViewPhase::live && views.outgoing.empty()) { return; }
        }
        FAIL() << "Item preview did not finish";
    }
};

// Exercise receipt, publication and exact scene ownership without creating a
// graphics context. Missing optional geometry produces the supported empty Item
// preview; GPU geometry parity remains in the explicit Offscreen tests below.
class HeadlessItemPreviews : public BrowserItemPreviewsTest, public ::testing::WithParamInterface<int> {
protected:
    bool uses_graphics() const override { return false; }
    void SetUp() override
    {
        BrowserItemPreviewsTest::SetUp();
        ASSERT_FALSE(HasFatalFailure());
        missing = true;
        if (!GetParam()) { return; }
        const std::array kinds{ObjectType::item, ObjectType::creature, ObjectType::placeable, ObjectType::item};
        const std::array types{ResourceType::uti, ResourceType::utc, ResourceType::utp, ResourceType::uti};
        const auto index = GetParam() - 1;
        const auto target_root = index == 0 ? owner : ObjectHandle{ObjectID{40010}, kinds[index], 7};
        auto& entry = session.catalog[resource - 1];
        entry.type = types[index];
        active_path = entry.path = "selected." + std::string{ResourceType::to_string(types[index])} + ".json";
        views.rows[0] = {};
        const ViewContext context{7, 1, 1};
        ViewInterestMessage accepted{ViewInterestOp::accepted, {ViewKind::object, context}, 1};
        accepted.object = target_root;
        views.rows[20] = {.phase = BrowserViewPhase::live, .kind = ViewKind::object, .resource = resource, .request = 1, .expected_type = target_root.type, .accepted = accepted, .snapshot = ObjectViewSnapshot{context, target_root, resource, 1}};
        presentation = {};
        workspace.open_or_replace_tab("preview:" + active_path, "Selected", WorkspaceTabKind::preview, active_path);
        ASSERT_TRUE(install_browser_object_presentation(session, views, 1, presentation, now, error)) << error;
        uint64_t parent = 0;
        if (target_root != owner) {
            parent = 4;
            WorkspaceInventoryPage page{7, {target_root, 0}, 1, 10, 6};
            page.items.push_back({owner, 0, 0, 0, 1, 1});
            const ViewContext page_context{7, 4, 1};
            ViewInterestMessage page_accepted{ViewInterestOp::accepted, {ViewKind::inventory_pages, page_context}, parent};
            page_accepted.object = target_root;
            views.rows[14] = {.phase = BrowserViewPhase::live, .kind = ViewKind::inventory_pages, .request = parent, .parent = 1, .requested_scope = target_root, .inventory_selections = {page.selection}, .accepted = page_accepted, .snapshot = InventoryPageSnapshot{page_context, target_root, {page}}};
            session.sequence = views.last_request = views.last_subscription = subscription = parent;
        }
        bind_root(parent);
    }
};

TEST_P(HeadlessItemPreviews, PublishesBeforeAppliedAndReleasesOnlyItsOwnInterest)
{
    const auto count = kernel::objects().object_count();
    const auto* unrelated = viewport->scene();
    const auto generation = viewport->scene_generation();
    ASSERT_TRUE(begin()) << error;
    ASSERT_NO_FATAL_FAILURE(finish());
    EXPECT_EQ(item_viewport->active_object(), owner);
    EXPECT_FALSE(item_viewport->scene()->owns_root_object);
    EXPECT_TRUE(item_viewport->scene()->external_object_identities);
    EXPECT_EQ(item_viewport->local_active_object(), ObjectHandle{});
    EXPECT_FALSE(demand.renderable);
    ASSERT_EQ(opens.size(), 1u);
    EXPECT_EQ(opens[0].object, GetParam() ? presentation.area : ObjectHandle{});
    EXPECT_EQ(opens[0].area, GetParam() ? ObjectHandle{} : area);
    EXPECT_EQ(row(demand.request).inventory_request, details.inventory_request);
    EXPECT_EQ(applied.size(), 1u);
    EXPECT_EQ(downloads, 0u);
    const auto request = demand.request;
    const auto sequence = session.sequence;
    now += 2 * view_transfer_lease_ms;
    for (int i = 0; i < 30; ++i) {
        EXPECT_EQ(advance(), Phase::installed);
    }
    EXPECT_EQ(session.sequence, sequence);
    ASSERT_TRUE(cancel()) << error;
    ASSERT_NO_FATAL_FAILURE(pump());
    ASSERT_EQ(closed.size(), 1u);
    EXPECT_EQ(closed[0].request, request);
    EXPECT_EQ(row(1).phase, BrowserViewPhase::live);
    EXPECT_FALSE(item_viewport->scene());
    EXPECT_EQ(viewport->scene(), unrelated);
    EXPECT_EQ(viewport->scene_generation(), generation);
    EXPECT_EQ(kernel::objects().object_count(), count);
}

TEST_P(HeadlessItemPreviews, RetainsSameItemThroughRefreshAndReleasesFailedReplacement)
{
    ASSERT_TRUE(begin()) << error;
    ASSERT_NO_FATAL_FAILURE(finish());
    const auto* scene = item_viewport->scene();
    const auto generation = item_viewport->scene_generation();
    item_viewport->camera().yaw(23.0f);
    const auto camera = item_viewport->camera().get_view_matrix();
    ASSERT_TRUE(cancel_browser_item_previews(session, views, *item_viewport, now, demand, error, true)) << error;
    EXPECT_EQ(demand.phase, Phase::suspended);
    EXPECT_EQ(item_viewport->scene(), scene);
    EXPECT_EQ(demand.request, 0u);
    pump();
    ASSERT_TRUE(begin(38)) << error;
    EXPECT_EQ(item_viewport->scene_generation(), generation);
    EXPECT_EQ(item_viewport->scene(), scene);
    ASSERT_NO_FATAL_FAILURE(ready());
    EXPECT_EQ(item_viewport->scene(), scene);
    ASSERT_NO_FATAL_FAILURE(finish());
    EXPECT_NE(item_viewport->scene_generation(), generation);
    EXPECT_EQ(item_viewport->camera().get_view_matrix(), camera);
    EXPECT_EQ(demand.displayed_variant, 38);
    const auto acknowledgements = applied.size();
    malformed = true;
    ASSERT_TRUE(begin(39)) << error;
    ASSERT_TRUE(item_viewport->scene());
    pump(); // Drain the previous interest's close before the next open.
    ASSERT_NO_FATAL_FAILURE(ready());
    EXPECT_EQ(advance(), Phase::failed);
    EXPECT_FALSE(item_viewport->scene());
    EXPECT_EQ(applied.size(), acknowledgements);
}

TEST_P(HeadlessItemPreviews, IdenticalRecordsReuseSceneButResourceChangesRequireReplacement)
{
    ASSERT_TRUE(begin()) << error;
    ASSERT_NO_FATAL_FAILURE(finish());
    const auto* scene = item_viewport->scene();
    const auto generation = item_viewport->scene_generation();
    const auto initial_downloads = downloads;
    ASSERT_TRUE(begin()) << error;
    pump();
    ASSERT_NO_FATAL_FAILURE(finish());
    EXPECT_TRUE(demand.reuse_visuals);
    EXPECT_EQ(item_viewport->scene(), scene);
    EXPECT_EQ(item_viewport->scene_generation(), generation);
    EXPECT_EQ(downloads, initial_downloads);
    ASSERT_TRUE(begin()) << error;
    pump();
    ASSERT_NO_FATAL_FAILURE(ready());
    ASSERT_EQ(advance(), Phase::loading);
    ASSERT_TRUE(demand.reuse_visuals);
    kernel::resman().unfreeze();
    kernel::resman().build_registry();
    ASSERT_NO_FATAL_FAILURE(finish());
    EXPECT_FALSE(demand.reuse_visuals);
    EXPECT_NE(item_viewport->scene_generation(), generation);
}

TEST_P(HeadlessItemPreviews, InterruptedChangedRecordsNeverDescribeTheRetainedScene)
{
    ASSERT_TRUE(begin(4)) << error;
    ASSERT_NO_FATAL_FAILURE(finish());
    const auto generation = item_viewport->scene_generation();
    const auto installed = demand.records;
    ASSERT_TRUE(begin(38)) << error;
    pump();
    ASSERT_NO_FATAL_FAILURE(ready());
    ASSERT_EQ(advance(), Phase::loading);
    EXPECT_FALSE(demand.reuse_visuals);
    ASSERT_FALSE(demand.pending_records.empty());
    EXPECT_EQ(demand.records, installed);
    EXPECT_NE(demand.pending_records, installed);
    ASSERT_TRUE(begin(38)) << error;
    EXPECT_TRUE(demand.pending_records.empty());
    EXPECT_EQ(item_viewport->scene_generation(), generation);
    pump();
    ASSERT_NO_FATAL_FAILURE(finish());
    EXPECT_FALSE(demand.reuse_visuals);
    EXPECT_EQ(demand.displayed_variant, 38);
    EXPECT_NE(item_viewport->scene_generation(), generation);
}

TEST_P(HeadlessItemPreviews, SuspendedCancellationPreservesSuccessorScene)
{
    ASSERT_TRUE(begin()) << error;
    ASSERT_NO_FATAL_FAILURE(finish());
    ASSERT_TRUE(cancel_browser_item_previews(session, views, *item_viewport, now, demand, error, true)) << error;
    auto successor = std::make_unique<viewer::PreviewScene>();
    successor->external_object_identities = true;
    successor->owns_root_object = false;
    successor->active_object = owner;
    ASSERT_TRUE(item_viewport->install_prepared_object(successor, "successor"));
    const auto generation = item_viewport->scene_generation();
    ASSERT_TRUE(cancel()) << error;
    EXPECT_EQ(item_viewport->scene_generation(), generation);
    EXPECT_TRUE(item_viewport->scene());
}

TEST_P(HeadlessItemPreviews, ReplacedRootOrInventoryParentInvalidatesWithoutRetry)
{
    ASSERT_TRUE(begin()) << error;
    ASSERT_NO_FATAL_FAILURE(finish());
    row(details.inventory_request ? details.inventory_request : 1).phase = BrowserViewPhase::invalid;
    EXPECT_EQ(advance(), Phase::failed);
    EXPECT_FALSE(item_viewport->scene());
    const auto sequence = session.sequence;
    EXPECT_EQ(advance(), Phase::failed);
    EXPECT_EQ(session.sequence, sequence);
    EXPECT_TRUE(viewport->scene());
}

TEST_P(HeadlessItemPreviews, NewerViewportSurvivesCancellation)
{
    ASSERT_TRUE(begin()) << error;
    ASSERT_NO_FATAL_FAILURE(finish());
    auto successor = std::make_unique<viewer::PreviewScene>();
    successor->external_object_identities = true;
    successor->owns_root_object = false;
    successor->active_object = other;
    ASSERT_TRUE(item_viewport->install_prepared_object(successor, "newer Creature preview"));
    const auto generation = item_viewport->scene_generation();
    ASSERT_TRUE(cancel()) << error;
    EXPECT_EQ(item_viewport->active_object(), other);
    EXPECT_EQ(item_viewport->scene_generation(), generation);
    EXPECT_TRUE(viewport->scene());
}

TEST_P(HeadlessItemPreviews, MalformedPayloadFailsBeforeScenePublication)
{
    malformed = true;
    ASSERT_TRUE(begin()) << error;
    ASSERT_NO_FATAL_FAILURE(ready());
    EXPECT_EQ(advance(), Phase::failed);
    EXPECT_FALSE(item_viewport->scene());
    EXPECT_TRUE(applied.empty());
    EXPECT_EQ(downloads, 0u);
    EXPECT_TRUE(viewport->scene());
}

TEST_P(HeadlessItemPreviews, CancellationBeforeOpenAndAfterReceiptNeverApplies)
{
    ASSERT_TRUE(begin()) << error;
    ASSERT_TRUE(cancel()) << error;
    ASSERT_NO_FATAL_FAILURE(pump());
    EXPECT_TRUE(opens.empty());
    ASSERT_TRUE(begin()) << error;
    ASSERT_NO_FATAL_FAILURE(ready());
    ASSERT_TRUE(cancel()) << error;
    ASSERT_NO_FATAL_FAILURE(pump());
    EXPECT_TRUE(applied.empty());
    EXPECT_FALSE(item_viewport->scene());
    EXPECT_TRUE(viewport->scene());
}

TEST_P(HeadlessItemPreviews, MetadataReplacementFailsBeforeAcquisition)
{
    ASSERT_TRUE(begin()) << error;
    ASSERT_NO_FATAL_FAILURE(ready());
    ++std::get<PropsetManifestView>(views.rows[12].snapshot).manifest.generation;
    EXPECT_EQ(advance(), Phase::failed);
    EXPECT_FALSE(item_viewport->scene());
    EXPECT_EQ(downloads, 0u);
    EXPECT_TRUE(applied.empty());
}

INSTANTIATE_TEST_SUITE_P(AreaAndStandalone, HeadlessItemPreviews, ::testing::Range(0, 5));

TEST_F(BrowserItemPreviewsTest, OffscreenPublishesSeparateScenesBeforeAppliedAndRetainsAreaAndInstalledAssets)
{
    const auto count = kernel::objects().object_count();
    const auto area_generation = viewport->scene_generation();
    const auto camera = viewport->camera().get_view_matrix();
    size_t acquired = 0;
    for (bool rigged : {false, true}) {
        mannequin = rigged;
        ASSERT_TRUE(begin(37)) << error; // Opaque profile variant, not an NWN enum.
        ASSERT_NO_FATAL_FAILURE(ready());
        EXPECT_FALSE(item_viewport->scene());
        const auto acknowledged = applied.size();
        ASSERT_NO_FATAL_FAILURE(finish());
        ASSERT_TRUE(item_viewport->scene());
        EXPECT_EQ(demand.displayed_variant, 37);
        EXPECT_EQ(demand.mannequin, rigged);
        EXPECT_TRUE(demand.renderable);
        EXPECT_EQ(item_viewport->active_object(), owner);
        EXPECT_EQ(item_viewport->scene()->root_object, ObjectHandle{});
        EXPECT_FALSE(item_viewport->scene()->owns_root_object);
        EXPECT_EQ(item_viewport->scene()->static_models.size(), 1u);
        EXPECT_EQ(applied.size(), acknowledged + 1);
        EXPECT_EQ(opens.back().records[0].arguments, (std::vector<int32_t>{37}));
        EXPECT_EQ(viewport->scene_generation(), area_generation);
        EXPECT_EQ(viewport->camera().get_view_matrix(), camera);
        EXPECT_EQ(viewport->scene()->static_models[0], original);
        EXPECT_EQ(demand.assets.model_assets.phase, NwnModelAssetPhase::idle);
        if (rigged) { EXPECT_EQ(downloads, acquired); }
        acquired = downloads;
        const auto sequence = session.sequence;
        now += view_transfer_lease_ms * 2;
        for (int i = 0; i < 30; ++i) {
            EXPECT_EQ(advance(), Phase::installed);
        }
        EXPECT_EQ(session.sequence, sequence);
        EXPECT_TRUE(views.outgoing.empty());
        if (rigged) {
            item_viewport->camera().yaw(35.0f);
            item_viewport->camera().pitch(12.0f);
            const auto item_camera = item_viewport->camera().get_view_matrix();
            const auto old_scene = item_viewport->scene_generation();
            ASSERT_TRUE(begin(38)) << error;
            ASSERT_NO_FATAL_FAILURE(finish());
            EXPECT_EQ(demand.displayed_variant, 38);
            EXPECT_NE(item_viewport->scene_generation(), old_scene);
            EXPECT_EQ(item_viewport->camera().get_view_matrix(), item_camera);
            EXPECT_EQ(downloads, acquired);
        }
        ASSERT_TRUE(cancel()) << error;
        EXPECT_FALSE(item_viewport->scene());
        pump();
    }
    EXPECT_GT(acquired, 0u);
    EXPECT_EQ(kernel::objects().object_count(), count);
}

TEST_F(BrowserItemPreviewsTest, OffscreenInventoryScopeExpiresWithItsRetainedPage)
{
    ASSERT_TRUE(viewport->set_area_object_selection(other));
    WorkspaceInventoryPage page{7, {other, 0}, 1, 10, 6};
    page.items.push_back({owner, 0, 0, 0, 1, 1});
    const ViewContext context{7, 4, 1};
    views.rows[14] = {.phase = BrowserViewPhase::live, .kind = ViewKind::inventory_pages, .request = 4, .parent = 1, .requested_scope = area, .inventory_selections = {page.selection}, .accepted = {ViewInterestOp::accepted, {ViewKind::inventory_pages, context}, 4, area}, .snapshot = InventoryPageSnapshot{context, area, {page}}};
    session.sequence = views.last_request = views.last_subscription = subscription = 4;
    bind_root(4);
    ASSERT_TRUE(begin()) << error;
    ASSERT_NO_FATAL_FAILURE(finish());
    EXPECT_EQ(row(demand.request).inventory_request, 4u);
    EXPECT_EQ(viewport->active_object(), other);
    views.rows[14].phase = BrowserViewPhase::invalid;
    EXPECT_EQ(advance(), Phase::failed);
    EXPECT_FALSE(item_viewport->scene());
    const auto sequence = session.sequence;
    EXPECT_EQ(advance(), Phase::failed);
    EXPECT_EQ(session.sequence, sequence);
    EXPECT_EQ(viewport->active_object(), other);
}

TEST_F(BrowserItemPreviewsTest, OffscreenCancellationBeforeOpenLateAcceptanceAndReceiptNeverApply)
{
    for (int phase = 0; phase < 3; ++phase) {
        ASSERT_TRUE(begin()) << error;
        if (phase == 1) { ASSERT_EQ(advance(), Phase::loading); }
        if (phase == 2) { ASSERT_NO_FATAL_FAILURE(ready()); }
        ASSERT_TRUE(cancel()) << error;
        for (int i = 0; i < 6; ++i) {
            ++now;
            pump();
        }
        EXPECT_EQ(demand.phase, Phase::idle);
        EXPECT_FALSE(item_viewport->scene());
        EXPECT_TRUE(applied.empty());
        EXPECT_EQ(downloads, 0u);
    }
    EXPECT_EQ(closed.size(), 2u);
}

TEST_F(BrowserItemPreviewsTest, OffscreenNavigationAndNewerViewportNeverClearSuccessorScenes)
{
    ASSERT_TRUE(begin()) << error;
    ASSERT_NO_FATAL_FAILURE(finish());
    ++details.publication;
    EXPECT_EQ(advance(), Phase::idle);
    EXPECT_FALSE(item_viewport->scene());
    pump();
    --details.publication;
    ASSERT_TRUE(begin()) << error;
    ASSERT_NO_FATAL_FAILURE(finish());
    auto successor = std::make_unique<viewer::PreviewScene>();
    successor->external_object_identities = true;
    successor->owns_root_object = false;
    successor->active_object = owner;
    ASSERT_TRUE(item_viewport->install_prepared_object(successor, "successor"));
    const auto generation = item_viewport->scene_generation();
    EXPECT_EQ(advance(), Phase::failed);
    EXPECT_EQ(item_viewport->scene_generation(), generation);
    EXPECT_TRUE(item_viewport->scene());
    ASSERT_TRUE(cancel()) << error;
    EXPECT_EQ(item_viewport->scene_generation(), generation);
    EXPECT_TRUE(item_viewport->scene());
}

TEST_F(BrowserItemPreviewsTest, OffscreenReconnectDoesNotCloseReusedRequestNumbers)
{
    ASSERT_TRUE(begin()) << error;
    ASSERT_NO_FATAL_FAILURE(finish());
    const auto request = demand.request;
    session.directory /= "reconnected";
    EXPECT_TRUE(cancel()) << error;
    EXPECT_FALSE(item_viewport->scene());
    EXPECT_TRUE(views.outgoing.empty());
    EXPECT_EQ(row(request).phase, BrowserViewPhase::live);
    session.directory = session.directory.parent_path();
}

TEST_F(BrowserItemPreviewsTest, OffscreenMalformedMissingRequiredAndStaleResourcesFailWithoutRetry)
{
    for (int mode = 0; mode < 3; ++mode) {
        mannequin = mode == 1;
        missing = mode == 1;
        malformed = mode == 0;
        ASSERT_TRUE(begin()) << error;
        ASSERT_NO_FATAL_FAILURE(ready());
        if (mode == 2) {
            ASSERT_EQ(advance(), Phase::loading);
            kernel::resman().unfreeze();
            kernel::resman().build_registry();
        }
        EXPECT_EQ(advance(), Phase::failed) << demand.diagnostic;
        EXPECT_FALSE(item_viewport->scene());
        EXPECT_FALSE(demand.diagnostic.empty());
        EXPECT_TRUE(applied.empty());
        const auto sequence = session.sequence;
        EXPECT_EQ(advance(), Phase::failed);
        EXPECT_EQ(session.sequence, sequence);
        ASSERT_TRUE(cancel()) << error;
        pump();
    }
}

TEST_F(BrowserItemPreviewsTest, OffscreenTimeoutAndInvalidationReleaseOnlyThisPreview)
{
    ASSERT_TRUE(begin()) << error;
    now += view_transfer_lease_ms;
    EXPECT_EQ(advance(), Phase::failed);
    EXPECT_FALSE(item_viewport->scene());
    ASSERT_TRUE(cancel()) << error;
    ASSERT_TRUE(begin()) << error;
    for (int i = 0; i < 2000 && demand.phase != Phase::installed; ++i) {
        advance();
        ASSERT_NE(demand.phase, Phase::failed) << demand.diagnostic;
        if (demand.phase != Phase::installed) { pump(); }
    }
    ASSERT_EQ(demand.phase, Phase::installed);
    now += view_transfer_lease_ms;
    EXPECT_EQ(advance(), Phase::failed); // Applied was queued but never acknowledged.
    EXPECT_FALSE(item_viewport->scene());
    EXPECT_EQ(viewport->scene()->static_models[0], original);
}

TEST_F(BrowserItemPreviewsTest, OffscreenPreflightPreservesDemandAndMissingOptionalModelsInstallEmptyScenes)
{
    ASSERT_TRUE(begin()) << error;
    ASSERT_NO_FATAL_FAILURE(finish());
    const auto generation = item_viewport->scene_generation();
    const auto request = demand.request;
    ++widget.object_details_publication;
    EXPECT_FALSE(begin());
    --widget.object_details_publication;
    EXPECT_EQ(item_viewport->scene_generation(), generation);
    EXPECT_EQ(demand.request, request);
    ASSERT_TRUE(cancel()) << error;
    pump();
    missing = true;
    ASSERT_TRUE(begin()) << error;
    ASSERT_NO_FATAL_FAILURE(finish());
    EXPECT_FALSE(demand.renderable);
    EXPECT_TRUE(item_viewport->scene()->static_models.empty());
}
TEST(ClientItemViewport, OffscreenFramesCompleteBoundsInPortraitAndLandscapePanes)
{
    TestGfxRuntime gfx;
    if (!gfx.initialize()) { GTEST_SKIP() << "Offscreen graphics context unavailable"; }
    ASSERT_TRUE(gfx::resize_context(gfx.context, 1024, 1024));
    const auto previous = std::filesystem::current_path();
    const auto restore = create_scope_exit([&] { std::filesystem::current_path(previous); });
    std::filesystem::current_path(ROLLNW_TEST_SOURCE_DIR);
    ClientViewerViewport viewport{gfx.context};
    const ObjectHandle item{ObjectID{40001}, ObjectType::item, 7};
    const auto objects = kernel::objects().object_count();
    // Synthetic horizontal weapon bounds; the portrait dimensions reproduce
    // the normal-shell pane where Brownie Sword was clipped.
    const render::Bounds bounds{{-0.6f, -0.03f, -0.04f}, {0.6f, 0.03f, 0.04f}};
    for (const auto rect : {ClientViewportRect{0, 0, 267, 700},
             ClientViewportRect{0, 0, 267, 420}, ClientViewportRect{0, 0, 600, 200}}) {
        viewport.clear();
        auto* view = viewport.prepare_item_viewport();
        ASSERT_NE(view, nullptr);
        auto scene = std::make_unique<viewer::PreviewScene>();
        scene->external_object_identities = true;
        scene->owns_root_object = false;
        scene->active_object = item;
        auto model = std::make_shared<render::RenderModel>();
        model->bounds = bounds;
        scene->add(model);
        ASSERT_TRUE(view->install_prepared_object(scene, "received weapon"));
        auto* commands = gfx::begin_frame(gfx.context);
        ASSERT_NE(commands, nullptr);
        gfx::cmd_begin_render(commands, {}, gfx::RenderLoadOp::clear);
        gfx::cmd_end_render(commands);
        EXPECT_TRUE(viewport.render_prepared_item(commands, item, view->scene_generation(), false, rect, 0));
        const auto projection = view->camera().get_projection_matrix() * view->camera().get_view_matrix();
        for (unsigned i = 0; i < 8; ++i) {
            const auto point = glm::vec3{(i & 1) ? bounds.max.x : bounds.min.x,
                (i & 2) ? bounds.max.y : bounds.min.y, (i & 4) ? bounds.max.z : bounds.min.z};
            const auto clip = projection * glm::vec4{point, 1.0f};
            EXPECT_GT(clip.w, 0.0f);
            EXPECT_LT(std::abs(clip.x / clip.w), 1.0f);
            EXPECT_LT(std::abs(clip.y / clip.w), 1.0f);
            EXPECT_GT(clip.z / clip.w, 0.0f);
            EXPECT_LT(clip.z / clip.w, 1.0f);
        }
        EXPECT_FALSE(viewport.render_prepared_item(commands, item, view->scene_generation() + 1, false, rect, 0));
        EXPECT_EQ(view->active_object(), item);
        gfx::end_frame(gfx.context);
    }
    viewport.clear();
    EXPECT_EQ(kernel::objects().object_count(), objects);
}
} // namespace
