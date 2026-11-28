#include "../tools/client/browser_body_preview.hpp"
#include "render_test_gfx.hpp"
#include "server_browser_assets_fixture.hpp"

#include <nw/render/viewer/device.hpp>

namespace {
namespace viewer = nw::render::viewer;
using Phase = BrowserBodyPreviewsPhase;
using T = smalls::DataValueType;

class BrowserBodyPreviewsTest : public BrowserAssetAcquisition {
protected:
    TestGfxRuntime gfx;
    std::unique_ptr<viewer::ViewerDevice> device;
    std::unique_ptr<viewer::ViewerSession> viewport;
    BrowserViews views;
    BrowserAreaPresentation presentation;
    BrowserBodyPreviews demand;
    const ObjectHandle area{ObjectID{40000}, ObjectType::area, 7};
    const ObjectHandle owner{ObjectID{40001}, ObjectType::creature, 7};
    const ObjectHandle other{ObjectID{40002}, ObjectType::creature, 7};
    uint32_t resource = 0;
    uint64_t now = 100, subscription = 3;
    size_t downloads = 0;
    std::shared_ptr<render::RenderModel> original;
    std::vector<ViewInterestMessage> opens, applied, closed;
    std::vector<ViewSendState> senders;
    bool malformed = false, missing = false;
    std::vector<BodyPreviewBinding> bindings{
        {BodyPreviewRole::setup, "form", {"look", "variant", "rigs", "mask", "tints", "scale_a", "scale_b", "scale_c", "parts", "hands"}},
        {BodyPreviewRole::models, "pieces", {"mesh", "palette", "to", "from", "kind", "slot", "part", "source", "value", "flags"}}};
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
        value->static_area_model_info[0] = {.kind = ObjectType::creature, .object = owner};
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
        if (!gfx.initialize()) { GTEST_SKIP() << "Offscreen graphics context unavailable"; }
        device = std::make_unique<viewer::ViewerDevice>(gfx.context, kernel::resman());
        ASSERT_TRUE(device->initialize({.shader_roots = viewer_shader_roots()}));
        viewport = std::make_unique<viewer::ViewerSession>(*device->preview_resources());
        std::string bytes{ResourceData::from_file("test_data/user/development/test_mtr_material.mdl").bytes.string_view()};
        const std::string from = "test_mtr_material";
        size_t pos = 0;
        while ((pos = bytes.find(from, pos)) != bytes.npos) {
            bytes.replace(pos, from.size(), "zz_body_rig");
            pos += 11;
        }
        add("zz_body_rig.mdl", bytes);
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
        PropsetManifestView metadata{{7, 2, 1}, {7, 9, {}, {{"form", {}, 0, {3, "other.Form", {column("look", T::integer), column("variant", T::integer), column("rigs", T::resref, 3), column("mask", T::integer), column("tints", T::integer, 10), column("scale_a", T::floating), column("scale_b", T::floating), column("scale_c", T::floating), column("parts", T::boolean), column("hands", T::boolean)}, {}}}, {"pieces", {}, 0, {3, "other.Piece", {column("mesh", T::resref), column("palette", T::resref), column("to", T::resref), column("from", T::resref), column("kind", T::integer), column("slot", T::integer), column("part", T::integer), column("source", T::integer), column("value", T::integer), column("flags", T::integer)}, {}}}}}};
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
    }
    void TearDown() override
    {
        demand = {};
        if (viewport) { viewport->clear(); }
        original.reset();
        viewport.reset();
        device.reset();
        views = {};
        kernel::resman().unload_module();
        BrowserAssetAcquisition::TearDown();
    }
    bool begin() { return begin_browser_body_previews(session, views, *viewport, presentation, "selected.caf.json", 2, 3, bindings, now, demand, error); }
    Phase advance() { return advance_browser_body_previews(session, views, *viewport, presentation, "selected.caf.json", ++now, demand); }
    bool cancel() { return cancel_browser_body_previews(session, views, *viewport, now, demand, error); }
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
        ViewInterestMessage accepted{ViewInterestOp::accepted, {ViewKind::information_records, {7, ++subscription, 1}}, open.request, area};
        accepted.propset_generation = open.propset_generation;
        accepted.manifest_subscription = open.manifest_subscription;
        accepted.catalogue_generation = open.catalogue_generation;
        receive(accepted);
        if (cancelled) { return; }
        InformationRecordPage page{{100000, 4, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0}, {1, 1, 1}, {0, 1}, {missing ? "no_body_rig" : "zz_body_rig", "", ""}};
        if (malformed) { page.integers[3] = 999; }
        InformationRecordsView records{accepted.key.context, area, 9, 2, 77,
            {{open.records[0], 1, {page}}, {open.records[1], 0, {{}}}}};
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
                        EXPECT_TRUE(demand.displaced[0]);
                        EXPECT_NE(viewport->scene()->static_models[0], original);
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
        FAIL() << "Body preview did not finish";
    }
};

TEST_F(BrowserBodyPreviewsTest, OffscreenAcquiresPublishesExchangesThenAppliesAndRestores)
{
    const auto count = kernel::objects().object_count();
    const auto generation = viewport->scene_generation();
    const auto camera = viewport->camera().get_position();
    EXPECT_EQ(advance(), Phase::idle);
    ASSERT_TRUE(begin()) << error;
    ASSERT_NO_FATAL_FAILURE(ready());
    EXPECT_TRUE(applied.empty());
    EXPECT_EQ(viewport->scene()->static_models[0], original);
    ASSERT_NO_FATAL_FAILURE(finish());
    EXPECT_EQ(opens.size(), 1);
    ASSERT_EQ(opens[0].records.size(), 2);
    EXPECT_EQ(opens[0].records[0].owner, owner);
    EXPECT_EQ(applied.size(), 1);
    EXPECT_GT(downloads, 0);
    EXPECT_EQ(viewport->scene_generation(), generation);
    EXPECT_EQ(viewport->camera().get_position(), camera);
    EXPECT_EQ(viewport->active_object(), owner);
    EXPECT_EQ(viewport->scene()->static_model_instance(0)->root_transform[3], glm::vec4(3, 4, 0, 1));
    EXPECT_EQ(demand.assets.model_assets.phase, NwnModelAssetPhase::idle);
    const auto sequence = session.sequence;
    const auto downloaded = downloads;
    now += view_transfer_lease_ms * 2;
    for (int i = 0; i < 100; ++i) {
        EXPECT_EQ(advance(), Phase::installed);
    }
    EXPECT_EQ(session.sequence, sequence);
    EXPECT_EQ(downloads, downloaded);
    EXPECT_TRUE(views.outgoing.empty());
    ASSERT_TRUE(cancel()) << error;
    EXPECT_EQ(viewport->scene()->static_models[0], original);
    EXPECT_EQ(demand.phase, Phase::idle);
    pump();
    EXPECT_EQ(closed.size(), 1);
    EXPECT_EQ(kernel::objects().object_count(), count);
}

TEST_F(BrowserBodyPreviewsTest, OffscreenCancelBeforeOpenAndLateAcceptanceDoNotInstall)
{
    ASSERT_TRUE(begin()) << error;
    ASSERT_TRUE(cancel()) << error;
    EXPECT_TRUE(views.outgoing.empty());
    ASSERT_TRUE(begin()) << error;
    ASSERT_EQ(advance(), Phase::loading);
    ASSERT_TRUE(cancel()) << error;
    for (int i = 0; i < 4; ++i) {
        ++now;
        pump();
    }
    EXPECT_EQ(closed.size(), 1);
    EXPECT_TRUE(applied.empty());
    EXPECT_EQ(downloads, 0);
    EXPECT_EQ(viewport->scene()->static_models[0], original);
}

TEST_F(BrowserBodyPreviewsTest, OffscreenCancelAfterReceiptPreservesOriginalWithoutAcquisition)
{
    ASSERT_TRUE(begin()) << error;
    ASSERT_NO_FATAL_FAILURE(ready());
    ASSERT_TRUE(cancel()) << error;
    pump();
    EXPECT_EQ(closed.size(), 1);
    EXPECT_TRUE(applied.empty());
    EXPECT_EQ(downloads, 0);
    EXPECT_EQ(viewport->scene()->static_models[0], original);
}

TEST_F(BrowserBodyPreviewsTest, OffscreenSelectionChangeRestoresWithoutChangingNewSelection)
{
    ASSERT_TRUE(begin()) << error;
    ASSERT_NO_FATAL_FAILURE(finish());
    ASSERT_TRUE(viewport->set_area_object_selection(other));
    EXPECT_EQ(advance(), Phase::idle);
    EXPECT_EQ(viewport->active_object(), other);
    EXPECT_EQ(viewport->scene()->static_models[0], original);
    pump();
    EXPECT_EQ(closed.size(), 1);
}

TEST_F(BrowserBodyPreviewsTest, OffscreenInvalidatedInterestRestoresAndDoesNotRetry)
{
    ASSERT_TRUE(begin()) << error;
    ASSERT_NO_FATAL_FAILURE(finish());
    row(demand.request).phase = BrowserViewPhase::invalid;
    EXPECT_EQ(advance(), Phase::failed);
    EXPECT_FALSE(demand.diagnostic.empty());
    EXPECT_EQ(viewport->scene()->static_models[0], original);
    const auto sequence = session.sequence;
    for (int i = 0; i < 10; ++i) {
        EXPECT_EQ(advance(), Phase::failed);
    }
    EXPECT_EQ(session.sequence, sequence);
}

TEST_F(BrowserBodyPreviewsTest, OffscreenNewerPublicationAndNewAreaSurviveCancellation)
{
    ASSERT_TRUE(begin()) << error;
    ASSERT_NO_FATAL_FAILURE(finish());
    std::array<std::unique_ptr<viewer::PreviewScene>, 1> newer{std::make_unique<viewer::PreviewScene>()};
    newer[0]->owns_root_object = false;
    newer[0]->external_object_identities = true;
    newer[0]->active_object = owner;
    auto result = viewport->exchange_prepared_area_visuals(viewport->scene_generation(), demand.publication, newer);
    ASSERT_TRUE(result.ok()) << result.diagnostic;
    EXPECT_EQ(advance(), Phase::failed);
    EXPECT_TRUE(viewport->scene()->static_models.empty());
    EXPECT_FALSE(demand.displaced[0]);
    ASSERT_TRUE(cancel()) << error;
    pump();
    scene();
    ASSERT_TRUE(begin()) << error;
    ASSERT_NO_FATAL_FAILURE(finish());
    scene();
    const auto next = viewport->scene_generation();
    ASSERT_TRUE(cancel()) << error;
    EXPECT_EQ(viewport->scene_generation(), next);
    EXPECT_EQ(viewport->scene()->static_models[0], original);
}

TEST_F(BrowserBodyPreviewsTest, OffscreenReconnectDoesNotCloseReusedRequests)
{
    ASSERT_TRUE(begin()) << error;
    ASSERT_NO_FATAL_FAILURE(finish());
    auto previous = std::move(views);
    views = {};
    views.world = 7;
    views.generation = session.generation;
    const auto directory = session.directory;
    session.directory /= "reconnected";
    views.rows[10] = previous.rows[10];
    const auto reused = views.rows[10].request;
    EXPECT_TRUE(cancel()) << error;
    EXPECT_FALSE(viewport->scene());
    EXPECT_TRUE(views.outgoing.empty());
    EXPECT_EQ(views.rows[10].request, reused);
    session.directory = directory;
}

TEST_F(BrowserBodyPreviewsTest, OffscreenMalformedAndUnavailableRecordsPreserveOriginal)
{
    for (bool invalid : {true, false}) {
        malformed = invalid;
        missing = !invalid;
        ASSERT_TRUE(begin()) << error;
        ASSERT_NO_FATAL_FAILURE(ready());
        EXPECT_EQ(advance(), Phase::failed);
        EXPECT_EQ(viewport->scene()->static_models[0], original);
        EXPECT_FALSE(demand.diagnostic.empty());
        EXPECT_TRUE(applied.empty());
        ASSERT_TRUE(cancel()) << error;
        pump();
    }
}

TEST_F(BrowserBodyPreviewsTest, OffscreenPreflightMetadataAndLeaseFailuresDoNotMutateVisuals)
{
    ASSERT_TRUE(begin()) << error;
    const auto selection = demand.selection.object;
    auto invalid = bindings;
    invalid[0].source = "unknown";
    EXPECT_FALSE(begin_browser_body_previews(session, views, *viewport, presentation, "selected.caf.json", 2, 3, invalid, now, demand, error));
    EXPECT_EQ(demand.selection.object, selection);
    EXPECT_EQ(demand.phase, Phase::loading);
    std::get<PropsetManifestView>(views.rows[12].snapshot).manifest.generation++;
    EXPECT_EQ(advance(), Phase::failed);
    EXPECT_EQ(viewport->scene()->static_models[0], original);
    ASSERT_TRUE(cancel()) << error;
    std::get<PropsetManifestView>(views.rows[12].snapshot).manifest.generation--;
    ASSERT_TRUE(begin()) << error;
    views.outgoing.push_back("held control");
    EXPECT_EQ(advance(), Phase::loading);
    EXPECT_EQ(demand.request, 0);
    now += view_transfer_lease_ms;
    EXPECT_EQ(advance(), Phase::failed);
    EXPECT_NE(demand.diagnostic.find("timed out"), std::string::npos);
    views.outgoing.clear();
}

TEST_F(BrowserBodyPreviewsTest, OffscreenTwoRecordSlotsWaitAndCleanupFailureRequiresReset)
{
    ASSERT_TRUE(begin()) << error;
    for (size_t index : {10, 11}) {
        views.rows[index] = {.phase = BrowserViewPhase::live, .kind = ViewKind::information_records, .request = 100 + index};
    }
    EXPECT_EQ(advance(), Phase::loading);
    EXPECT_EQ(demand.request, 0);
    views.rows[10] = {};
    views.rows[11] = {};
    // Install a complete independent record consumer in the first slot.
    uint64_t observer = 0;
    ASSERT_TRUE(open_browser_records(session, views, 1, 2, 3, demand.selections, now, observer, error)) << error;
    for (int i = 0; i < 40 && row(observer).phase != BrowserViewPhase::ready; ++i) {
        ++now;
        pump();
    }
    ASSERT_EQ(row(observer).phase, BrowserViewPhase::ready);
    ASSERT_TRUE(install_browser_views(views, {&observer, 1}, now, error)) << error;
    pump();
    ASSERT_EQ(row(observer).phase, BrowserViewPhase::live);
    ASSERT_NO_FATAL_FAILURE(finish());
    EXPECT_EQ(row(observer).phase, BrowserViewPhase::live);
    EXPECT_TRUE(closed.empty());
    views.outgoing.resize(views.rows.size(), "held control");
    EXPECT_FALSE(cancel());
    EXPECT_EQ(demand.phase, Phase::reset_required);
    EXPECT_EQ(viewport->scene()->static_models[0], original);
    EXPECT_FALSE(demand.displaced[0]);
    EXPECT_EQ(row(observer).phase, BrowserViewPhase::live);
    views.outgoing.clear();
}

TEST_F(BrowserBodyPreviewsTest, OffscreenStaleAcquisitionAndForeignRequestFailWithoutClosingAnotherConsumer)
{
    ASSERT_TRUE(begin()) << error;
    ASSERT_NO_FATAL_FAILURE(ready());
    ASSERT_EQ(advance(), Phase::loading);
    kernel::resman().unfreeze();
    kernel::resman().build_registry();
    EXPECT_EQ(advance(), Phase::failed);
    EXPECT_EQ(viewport->scene()->static_models[0], original);
    ASSERT_TRUE(cancel()) << error;
    pump();
    ASSERT_TRUE(begin()) << error;
    ASSERT_NO_FATAL_FAILURE(finish());
    const auto request = demand.request;
    row(request).parent = 987;
    EXPECT_EQ(advance(), Phase::reset_required);
    EXPECT_EQ(viewport->scene()->static_models[0], original);
    EXPECT_EQ(row(request).phase, BrowserViewPhase::live);
    EXPECT_FALSE(demand.displaced[0]);
    EXPECT_TRUE(views.outgoing.empty());
}

TEST_F(BrowserBodyPreviewsTest, OffscreenAcquisitionAndAppliedLeasesRestoreWithoutRetry)
{
    ASSERT_TRUE(begin()) << error;
    ASSERT_NO_FATAL_FAILURE(ready());
    ASSERT_EQ(advance(), Phase::loading);
    EXPECT_NE(demand.assets.model_assets.phase, NwnModelAssetPhase::idle);
    now += view_transfer_lease_ms;
    EXPECT_EQ(advance(), Phase::failed);
    EXPECT_EQ(viewport->scene()->static_models[0], original);
    EXPECT_EQ(demand.assets.model_assets.phase, NwnModelAssetPhase::idle);
    ASSERT_TRUE(cancel()) << error;
    pump();
    ASSERT_TRUE(begin()) << error;
    for (int i = 0; i < 2000 && demand.phase != Phase::installed; ++i) {
        ASSERT_NE(advance(), Phase::failed) << demand.diagnostic;
        if (demand.phase != Phase::installed) { ASSERT_NO_FATAL_FAILURE(pump()); }
    }
    ASSERT_EQ(demand.phase, Phase::installed);
    ASSERT_EQ(row(demand.request).phase, BrowserViewPhase::applying);
    now += view_transfer_lease_ms;
    EXPECT_EQ(advance(), Phase::failed);
    EXPECT_EQ(viewport->scene()->static_models[0], original);
    EXPECT_FALSE(demand.displaced[0]);
    EXPECT_NE(demand.diagnostic.find("timed out"), std::string::npos);
}

TEST_F(BrowserBodyPreviewsTest, OffscreenPostExchangeAppliedFailureClearsOnlyOurScene)
{
    ASSERT_TRUE(begin()) << error;
    for (int i = 0; i < 2000 && demand.assets.model_assets.phase != NwnModelAssetPhase::ready; ++i) {
        ASSERT_EQ(advance(), Phase::loading) << demand.diagnostic;
        ASSERT_NO_FATAL_FAILURE(pump());
    }
    ASSERT_EQ(demand.assets.model_assets.phase, NwnModelAssetPhase::ready);
    EXPECT_EQ(viewport->scene()->static_models[0], original);
    // The install barrier must revalidate even after acquisition decoded a
    // valid record snapshot. Simulate invalidated staging at that boundary.
    std::get<InformationRecordsView>(row(demand.request).snapshot).generation++;
    EXPECT_EQ(advance(), Phase::reset_required);
    EXPECT_FALSE(viewport->scene());
    EXPECT_FALSE(demand.displaced[0]);
    EXPECT_EQ(demand.assets.model_assets.phase, NwnModelAssetPhase::idle);
    EXPECT_TRUE(applied.empty());
    EXPECT_FALSE(demand.diagnostic.empty());
}

} // namespace
