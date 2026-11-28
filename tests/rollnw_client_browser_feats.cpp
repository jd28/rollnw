#include "browser_feats.hpp"
#include "server_browser_assets_fixture.hpp"

#include <nw/render/viewer/area_render_scene.hpp>

namespace {
namespace viewer = nw::render::viewer;
using Phase = BrowserFeatsPhase;

class ClientBrowserFeats : public BrowserAssetAcquisition {
protected:
    BrowserViews views;
    BrowserAreaPresentation presentation;
    std::string active_path = "selected.caf.json";
    BrowserFeats demand;
    CreatureWorkbenchViewState widget;
    viewer::PreviewRenderResources render{nullptr};
    viewer::ViewerSession viewport{render};
    WorkbenchCatalogueBinding binding{ObjectWorkbenchSurface::feats, "learned", "ranks", "title"};
    const ObjectHandle area{ObjectID{100}, ObjectType::area, 1};
    const ObjectHandle owner{ObjectID{500}, ObjectType::creature, 1};
    const ObjectHandle other{ObjectID{501}, ObjectType::creature, 1};
    uint64_t now = 100, subscription = 3;
    uint32_t assigned = 260;
    bool unknown_key = false;
    std::vector<ViewInterestMessage> opens, applied;
    std::vector<ViewSendState> senders;

    void rules(uint32_t total)
    {
        // Fixture configuration before demand; a live generation is immutable.
        ASSERT_EQ(demand.phase, Phase::idle);
        views.rule_catalogues = {};
        RuleCatalogueManifestView metadata{{7, 3, 1}, 77,
            {{"ranks", "other.Record", smalls::PropsetClient::toolset, LanguageID::invalid, total,
                {{"id", "int", "int", smalls::DataValueType::integer}, {"title", "int", "int", smalls::DataValueType::integer}}}}};
        const ViewTransferKey key{ViewKind::rule_catalogue_manifest, metadata.context};
        ViewSnapshot snapshot = metadata;
        ASSERT_TRUE(install_rule_catalogue_manifests({&key, 1}, {&snapshot, 1}, {&views.rule_catalogues, 1}, error)) << error;
        ViewInterestMessage accepted{ViewInterestOp::accepted, key, 3};
        accepted.catalogue_generation = metadata.generation;
        views.rows[18] = {.phase = BrowserViewPhase::live, .kind = ViewKind::rule_catalogue_manifest, .request = 3, .accepted = accepted, .snapshot = snapshot};
    }
    void SetUp() override
    {
        kernel::services().shutdown();
        kernel::services().start();
        BrowserAssetAcquisition::SetUp();
        const auto resource = add("selected.caf.json", "{}");
        mount();
        views.world = 7;
        views.generation = session.generation;
        views.discovered = true;
        views.capabilities = view_read_capabilities_mask;
        session.sequence = std::max(session.sequence, uint64_t{3});
        views.last_request = session.sequence;
        views.last_subscription = subscription;
        const ViewContext context{7, 1, 1};
        AreaViewSnapshot snapshot{context, {.area = area, .width = 1, .height = 1, .tileset = "t"}};
        snapshot.view.tiles.resize(1);
        snapshot.view.objects = {{.object = owner, .appearance = 6}, {.object = other, .appearance = 6}};
        views.rows[0] = {.phase = BrowserViewPhase::live, .kind = ViewKind::area, .resource = resource, .request = 1, .accepted = {ViewInterestOp::accepted, {ViewKind::area, context}, 1, area}, .snapshot = snapshot};
        PropsetManifestView metadata;
        metadata.context = {7, 2, 1};
        metadata.manifest.world = 7;
        metadata.manifest.generation = 2;
        metadata.manifest.schemas = {{"other.State", ObjectType::creature,
            {{"assignments", smalls::PropsetPrimitive::integer, smalls::PropsetFieldShape::dynamic_array,
                0, 65536, {{PropsetTypeKind::primitive, "int"}}}}}};
        metadata.manifest.views = {{"learned", {{1, 1, smalls::PropsetClient::shared}}}};
        ASSERT_TRUE(validate_propset_manifests({&metadata.manifest, 1}, error)) << error;
        ViewInterestMessage accepted{ViewInterestOp::accepted, {ViewKind::propset_manifest, metadata.context}, 2};
        accepted.propset_generation = 2;
        views.rows[12] = {.phase = BrowserViewPhase::live, .kind = ViewKind::propset_manifest, .request = 2, .accepted = accepted, .snapshot = metadata};
        rules(260);
        auto scene = std::make_unique<viewer::PreviewScene>();
        scene->is_area = true;
        scene->owns_root_object = false;
        scene->external_object_identities = true;
        scene->area_objects = {owner, other};
        scene->area_render_scene = std::make_unique<viewer::AreaRenderScene>();
        ASSERT_TRUE(viewport.install_prepared_area(scene, "selected.caf.json"));
        presentation = {.area_request = 1, .context = context, .catalog_generation = session.generation, .service_generation = kernel::services().generation(), .scene_generation = viewport.scene_generation(), .session_directory = session.directory, .area = area};
    }
    void standalone(ObjectHandle object, ResourceType::type type, std::string path)
    {
        viewport.clear();
        const auto resource = views.rows[0].resource;
        auto& entry = session.catalog[resource - 1];
        entry.type = type;
        entry.path = path;
        entry.format = "gff";
        views.rows[0] = {};
        const ViewContext context{7, 1, 1};
        ViewInterestMessage accepted{ViewInterestOp::accepted, {ViewKind::object, context}, 1};
        accepted.object = object;
        views.rows[20] = {.phase = BrowserViewPhase::live, .kind = ViewKind::object, .resource = resource, .request = 1, .expected_type = object.type, .accepted = accepted, .snapshot = ObjectViewSnapshot{context, object, resource, 1}};
        presentation = {};
        active_path = std::move(path);
        ASSERT_TRUE(install_browser_object_presentation(session, views, 1, presentation, now, error)) << error;
    }
    void TearDown() override
    {
        viewport.clear();
        clear_active_creature_feats(widget);
        demand = {};
        views = {};
        BrowserAssetAcquisition::TearDown();
        kernel::services().shutdown();
        kernel::services().start();
    }
    void begin(ObjectHandle object)
    {
        const auto selection = capture_browser_area_selection(session, views, viewport, presentation, active_path, object);
        ASSERT_TRUE(selection);
        ASSERT_TRUE(begin_browser_feats(session, views, viewport, presentation, widget, *selection, 2, 3,
            binding, active_path, now, demand, error))
            << error;
    }
    Phase advance(std::string_view path = {})
    {
        return advance_browser_feats(session, views, viewport, presentation, widget, path.empty() ? active_path : path, ++now, demand);
    }
    std::vector<std::string> drain()
    {
        std::array<std::string, 4> messages;
        EXPECT_TRUE(next_browser_view_messages(views, messages, now, error)) << error;
        std::vector<std::string> result;
        for (auto& message : messages) {
            if (!message.empty()) { result.push_back(std::move(message)); }
        }
        return result;
    }
    template <typename T>
    void receive(const T& input)
    {
        std::string bytes;
        if constexpr (std::is_same_v<T, ViewInterestMessage>) {
            ASSERT_TRUE(encode_view_interests({&input, 1}, {&bytes, 1}, error)) << error;
        } else {
            ASSERT_TRUE(encode_view_transfers({&input, 1}, {&bytes, 1}, error)) << error;
        }
        const std::string_view encoded = bytes;
        ASSERT_TRUE(receive_browser_view_messages(views, {&encoded, 1}, now, error)) << error;
    }
    void send(const ViewInterestMessage& open)
    {
        opens.push_back(open);
        ViewInterestMessage accepted{ViewInterestOp::accepted, {open.key.kind, {7, ++subscription, 1}}, open.request, open.area};
        accepted.object = open.object;
        accepted.propset_generation = open.propset_generation;
        accepted.manifest_subscription = open.manifest_subscription;
        accepted.catalogue_generation = open.catalogue_generation;
        receive(accepted);
        ViewSnapshot snapshot;
        if (open.key.kind == ViewKind::rule_catalogue_pages) {
            EXPECT_EQ(open.catalogue_pages.size(), 1u);
            const auto selected = open.catalogue_pages.front();
            const auto total = views.rule_catalogues.manifest().catalogues[0].total;
            const uint32_t first = selected.page * smalls::record_snapshot_page_limit;
            const uint32_t count = std::min(smalls::record_snapshot_page_limit, total - first);
            RuleCataloguePagesView pages{accepted.key.context, 77, 3, {{1, selected.page}}};
            for (uint32_t i = first; i < first + count; ++i) {
                pages.pages[0].integers.push_back(i * 3 + 2);
            }
            pages.pages[0].integers.insert(pages.pages[0].integers.end(), count, INT32_MAX);
            snapshot = std::move(pages);
        } else {
            EXPECT_EQ(open.key.kind, ViewKind::propset_baseline);
            EXPECT_LE(open.propset_fields.size(), 16u);
            PropsetBaseline values{7, 2, 1};
            values.catalogue_generation = open.catalogue_generation;
            for (const auto& field : open.propset_fields) {
                const uint32_t count = std::min(field.count, assigned - field.first);
                values.fields.push_back({field.target, smalls::PropsetPrimitive::integer, true, assigned,
                    field.first, static_cast<uint32_t>(values.integers.size()), count});
                for (uint32_t i = field.first; i < field.first + count; ++i) {
                    values.integers.push_back(unknown_key ? INT32_MAX : i * 3 + 2);
                }
            }
            snapshot = PropsetBaselineView{accepted.key.context, std::move(values)};
        }
        auto& sender = senders.emplace_back();
        ASSERT_TRUE(prepare_view_sends({&snapshot, 1}, {&sender, 1}, now, error)) << error;
        receive(sender.begin);
    }
    void pump()
    {
        for (const auto& bytes : drain()) {
            const std::string_view encoded = bytes;
            if (encoded.starts_with("RNVI")) {
                ViewInterestMessage message;
                ASSERT_TRUE(decode_view_interests({&encoded, 1}, {&message, 1}, error)) << error;
                if (message.op == ViewInterestOp::open) {
                    send(message);
                } else if (message.op == ViewInterestOp::applied) {
                    applied.push_back(message);
                    if (message.key.kind == ViewKind::propset_baseline) {
                        EXPECT_FALSE(demand.assignments.empty());
                        if (demand.acquired == demand.total) {
                            EXPECT_EQ(demand.phase, Phase::installed);
                            EXPECT_EQ(widget.creature_feats.status, CreatureFeatViewStatus::ready);
                        } else {
                            EXPECT_TRUE(widget.creature_feats.rows.empty());
                        }
                    }
                    receive(message);
                } else {
                    EXPECT_EQ(message.op, ViewInterestOp::close);
                    message.op = ViewInterestOp::closed;
                    receive(message);
                }
            } else {
                ViewTransferMessage request, reply;
                ASSERT_TRUE(decode_view_transfers({&encoded, 1}, {&request, 1}, error)) << error;
                const auto sender = std::ranges::find(senders, request.key, [](const auto& row) { return row.begin.key; });
                ASSERT_NE(sender, senders.end());
                ViewTransferStatus status;
                ASSERT_TRUE(handle_view_requests({&*sender, 1}, {&request, 1}, {&reply, 1}, {&status, 1}, now));
                if (reply.op != ViewTransferOp::none) { receive(reply); }
            }
        }
    }
    void finish()
    {
        for (size_t i = 0; i < 12000; ++i) {
            const auto phase = advance();
            ASSERT_NE(phase, Phase::failed) << demand.diagnostic;
            ASSERT_NE(phase, Phase::reset_required) << demand.diagnostic;
            pump();
            if (HasFatalFailure()) { return; }
            if (phase == Phase::installed && views.outgoing.empty()) { return; }
        }
        FAIL() << "Feats did not finish";
    }
    void reach_ready()
    {
        for (size_t i = 0; i < 500; ++i) {
            ASSERT_EQ(advance(), Phase::loading) << demand.diagnostic;
            pump();
            if (HasFatalFailure()) { return; }
            if (views.rows[13].phase == BrowserViewPhase::ready) { return; }
        }
        FAIL() << "Assignment receipt was not ready";
    }
};

TEST_F(ClientBrowserFeats, IntermediateCloseCapacityWaitHasAFiniteLease)
{
    begin(owner);
    reach_ready();
    ASSERT_FALSE(HasFatalFailure());
    ASSERT_EQ(advance(), Phase::loading);
    pump();
    ASSERT_EQ(views.rows[13].phase, BrowserViewPhase::live);
    ASSERT_LT(demand.acquired, demand.total);
    views.outgoing.push_back("pending control");
    EXPECT_EQ(advance(), Phase::loading);
    now += view_transfer_lease_ms;
    EXPECT_EQ(advance(), Phase::failed) << demand.diagnostic;
    EXPECT_NE(demand.diagnostic.find("timed out"), std::string::npos);
    EXPECT_TRUE(demand.assignments.empty());
    EXPECT_TRUE(widget.creature_feats.rows.empty());
    EXPECT_EQ(views.rows[13].phase, BrowserViewPhase::closing);
}

TEST_F(ClientBrowserFeats, AcquiresAllPagesPublishesBeforeAppliedAndFiltersWithoutRequests)
{
    begin(owner);
    EXPECT_TRUE(widget.creature_feats.read_only);
    EXPECT_EQ(widget.creature_feats.diagnostic, "Loading feats...");
    finish();
    ASSERT_EQ(demand.phase, Phase::installed);
    EXPECT_EQ(widget.creature_feats.rows.size(), 260u);
    EXPECT_EQ(widget.creature_feats.assigned_count, 260u);
    ASSERT_TRUE(widget.creature_feat_baseline);
    const auto baseline = *widget.creature_feat_baseline;
    EXPECT_EQ(baseline.expected.integers.size(), 260u);
    EXPECT_EQ(opens.size(), 5u); // Three shared pages, first assignment page, remaining batch.
    EXPECT_EQ(demand.assignments.size(), 2u);
    EXPECT_EQ(views.rows[13].phase, BrowserViewPhase::live);
    const auto revision = widget.creature_feat_generation;
    for (int i = 0; i < 10; ++i) {
        EXPECT_EQ(advance(), Phase::installed);
    }
    EXPECT_EQ(widget.creature_feat_generation, revision);
    widget.creature_feat_query = "Feat 5";
    EXPECT_EQ(advance(), Phase::installed);
    ASSERT_FALSE(widget.creature_feats.rows.empty());
    for (const auto& row : widget.creature_feats.rows) {
        EXPECT_TRUE(widget.creature_feats.text_view(row.name).starts_with("Feat 5"));
    }
    EXPECT_GT(widget.creature_feat_generation, revision);
    ASSERT_TRUE(widget.creature_feat_baseline);
    EXPECT_EQ(*widget.creature_feat_baseline, baseline);
    EXPECT_TRUE(views.outgoing.empty());
    EXPECT_EQ(opens.size(), 5u);
    EXPECT_TRUE(views.rule_catalogues.complete(1));
}

TEST_F(ClientBrowserFeats, EmptyAssignmentsStillAcquirePresentZeroLengthPage)
{
    assigned = 0;
    rules(0);
    begin(owner);
    finish();
    EXPECT_EQ(demand.phase, Phase::installed);
    EXPECT_TRUE(widget.creature_feats.rows.empty());
    EXPECT_EQ(widget.creature_feats.status, CreatureFeatViewStatus::ready);
    ASSERT_EQ(demand.assignments.size(), 1u);
    EXPECT_TRUE(demand.assignments[0].fields[0].present);
    EXPECT_EQ(demand.assignments[0].fields[0].total, 0u);
    EXPECT_EQ(opens.size(), 2u);
}

TEST_F(ClientBrowserFeats, MaximumAssignmentsUseBoundedBatchesWithoutTruncation)
{
    assigned = 65536;
    rules(assigned);
    begin(owner);
    finish();
    EXPECT_EQ(demand.phase, Phase::installed);
    EXPECT_EQ(widget.creature_feats.assigned_count, assigned);
    EXPECT_EQ(widget.creature_feats.rows.size(), assigned);
    EXPECT_EQ(demand.assignments.size(), 33u);
    EXPECT_FALSE(widget.creature_feat_baseline);
    EXPECT_NE(widget.creature_feats.diagnostic.find("65536"), std::string::npos);
    EXPECT_NE(widget.creature_feats.diagnostic.find("8000"), std::string::npos);
    EXPECT_EQ(opens.size(), 512u + 33u);
}

TEST_F(ClientBrowserFeats, SwitchingOwnersReusesSharedRulesAndCancelsOnlyPreviousState)
{
    begin(owner);
    finish();
    const auto old_request = demand.request;
    const auto opens_before = opens.size();
    begin(other);
    EXPECT_EQ(widget.creature_feats.object, other);
    EXPECT_TRUE(widget.creature_feats.rows.empty());
    finish();
    EXPECT_NE(demand.request, old_request);
    EXPECT_EQ(opens.size() - opens_before, 2u);
    EXPECT_EQ(widget.creature_feats.object, other);
    EXPECT_EQ(views.rows[12].phase, BrowserViewPhase::live);
    EXPECT_EQ(views.rows[18].phase, BrowserViewPhase::live);
}

TEST_F(ClientBrowserFeats, InvalidReplacementPreservesInstalledRowsAndDemand)
{
    begin(owner);
    finish();
    const auto request = demand.request;
    const auto revision = widget.creature_feat_generation;
    auto invalid = binding;
    invalid.view = "absent";
    EXPECT_FALSE(begin_browser_feats(session, views, viewport, presentation, widget, demand.selection, 2, 3,
        invalid, "selected.caf.json", now, demand, error));
    EXPECT_EQ(demand.request, request);
    EXPECT_EQ(widget.creature_feat_generation, revision);
    EXPECT_TRUE(views.outgoing.empty());
    EXPECT_EQ(advance(), Phase::installed);
}

TEST_F(ClientBrowserFeats, OldCancellationCannotEraseNewerRowsOrCloseReconnectedRequests)
{
    begin(owner);
    finish();
    const auto old_request = demand.request;
    const auto newer = widget.creature_feats;
    publish_creature_feats(widget, newer);
    session.directory /= "reconnected";
    EXPECT_TRUE(cancel_browser_feats(session, views, widget, now, demand, error)) << error;
    EXPECT_EQ(widget.creature_feats.rows.size(), 260u);
    EXPECT_EQ(views.rows[13].request, old_request);
    EXPECT_TRUE(views.outgoing.empty());
}

TEST_F(ClientBrowserFeats, SelectionChangeClearsOwnedRowsAndClosesInterest)
{
    begin(owner);
    finish();
    EXPECT_EQ(advance("another.caf.json"), Phase::failed);
    EXPECT_TRUE(widget.creature_feats.rows.empty());
    EXPECT_EQ(views.rows[13].phase, BrowserViewPhase::closing);
    EXPECT_FALSE(demand.diagnostic.empty());
    EXPECT_TRUE(views.rule_catalogues.complete(1));
}

TEST_F(ClientBrowserFeats, RuleManifestInvalidationClearsInstalledRows)
{
    begin(owner);
    finish();
    auto resync = views.rows[18].accepted;
    resync.op = ViewInterestOp::resync;
    resync.status = ViewInterestStatus::stale;
    receive(resync);
    EXPECT_EQ(advance(), Phase::failed);
    EXPECT_TRUE(widget.creature_feats.rows.empty());
    EXPECT_TRUE(demand.assignments.empty());
}

TEST_F(ClientBrowserFeats, UnknownAssignmentsNeverPublishOrAcknowledgeFinalReceipt)
{
    assigned = 1;
    unknown_key = true;
    begin(owner);
    reach_ready();
    EXPECT_EQ(advance(), Phase::failed);
    EXPECT_TRUE(widget.creature_feats.rows.empty());
    EXPECT_TRUE(std::ranges::none_of(applied, [](const auto& row) { return row.key.kind == ViewKind::propset_baseline; }));
    EXPECT_NE(demand.diagnostic.find("missing from the complete catalogue"), std::string::npos) << demand.diagnostic;
}

TEST_F(ClientBrowserFeats, CapacityAndInterruptedReceiptHaveFiniteLeases)
{
    begin(owner);
    reach_ready();
    ASSERT_EQ(advance(), Phase::loading); // Own first page; waiting for applied acknowledgement.
    now += view_transfer_lease_ms;
    EXPECT_EQ(advance(), Phase::failed);
    EXPECT_TRUE(widget.creature_feats.rows.empty());
    EXPECT_TRUE(demand.assignments.empty());
    EXPECT_NE(demand.diagnostic.find("timed out"), std::string::npos);
}

TEST_F(ClientBrowserFeats, CleanupQueueFailureRequiresResetAfterReleasingRows)
{
    begin(owner);
    finish();
    views.outgoing.resize(views.rows.size(), "occupied");
    EXPECT_FALSE(cancel_browser_feats(session, views, widget, now, demand, error));
    EXPECT_EQ(demand.phase, Phase::reset_required);
    EXPECT_TRUE(widget.creature_feats.rows.empty());
    EXPECT_TRUE(demand.assignments.empty());
    EXPECT_FALSE(error.empty());
}

TEST_F(ClientBrowserFeats, CancelBeforeAcceptanceClosesLateCatalogueReplyWithoutPublishing)
{
    begin(owner);
    EXPECT_EQ(advance(), Phase::loading);
    ASSERT_EQ(views.rows[19].phase, BrowserViewPhase::opening);
    const auto queued = drain();
    ASSERT_EQ(queued.size(), 1u);
    ASSERT_TRUE(cancel_browser_feats(session, views, widget, now, demand, error)) << error;
    EXPECT_TRUE(widget.creature_feats.rows.empty());
    ViewInterestMessage open;
    const std::string_view encoded = queued[0];
    ASSERT_TRUE(decode_view_interests({&encoded, 1}, {&open, 1}, error)) << error;
    send(open);
    EXPECT_EQ(views.rows[19].phase, BrowserViewPhase::closing);
    EXPECT_FALSE(views.rule_catalogues.complete(1));
    EXPECT_EQ(demand.phase, Phase::idle);
}
TEST_F(ClientBrowserFeats, FailedDemandCanBeReplacedWhileItsCloseIsPending)
{
    assigned = 1;
    unknown_key = true;
    begin(owner);
    reach_ready();
    ASSERT_EQ(advance(), Phase::failed);
    ASSERT_EQ(views.rows[13].phase, BrowserViewPhase::closing);
    unknown_key = false;
    begin(other);
    finish();
    EXPECT_EQ(demand.phase, Phase::installed);
    EXPECT_EQ(widget.creature_feats.object, other);
    EXPECT_EQ(widget.creature_feats.assigned_count, 1u);
}

TEST_F(ClientBrowserFeats, CachedRulesDoNotRestartTheAssignmentCapacityLease)
{
    begin(owner);
    finish();
    ASSERT_TRUE(cancel_browser_feats(session, views, widget, now, demand, error)) << error;
    pump();
    begin(other);
    views.outgoing.push_back("occupied");
    ASSERT_EQ(advance(), Phase::loading);
    EXPECT_EQ(demand.catalogues.phase, BrowserCataloguesPhase::ready);
    const auto request_count = opens.size();
    for (int i = 0; i < 5; ++i) {
        EXPECT_EQ(advance(), Phase::loading);
    }
    now += view_transfer_lease_ms;
    EXPECT_EQ(advance(), Phase::failed);
    EXPECT_EQ(opens.size(), request_count);
    EXPECT_EQ(views.outgoing.size(), 1u);
    EXPECT_TRUE(widget.creature_feats.rows.empty());
}

TEST_F(ClientBrowserFeats, CorruptReadyIdentityIsRejectedBeforePublication)
{
    begin(owner);
    reach_ready();
    std::get<PropsetBaselineView>(views.rows[13].snapshot).baseline.fields[0].target.owner = other;
    EXPECT_EQ(advance(), Phase::failed);
    EXPECT_TRUE(widget.creature_feats.rows.empty());
    EXPECT_TRUE(std::ranges::none_of(applied, [](const auto& row) { return row.key.kind == ViewKind::propset_baseline; }));
}

TEST_F(ClientBrowserFeats, LostIntermediateInterestCannotSilentlyResume)
{
    begin(owner);
    reach_ready();
    ASSERT_EQ(advance(), Phase::loading);
    pump();
    ASSERT_EQ(views.rows[13].phase, BrowserViewPhase::live);
    views.rows[13] = {};
    EXPECT_EQ(advance(), Phase::failed);
    EXPECT_TRUE(widget.creature_feats.rows.empty());
    EXPECT_TRUE(views.outgoing.empty());
}

TEST_F(ClientBrowserFeats, DisconnectAndSchemaInvalidationReleaseRows)
{
    begin(owner);
    finish();
    auto resync = views.rows[12].accepted;
    resync.op = ViewInterestOp::resync;
    resync.status = ViewInterestStatus::stale;
    receive(resync);
    EXPECT_EQ(advance(), Phase::failed);
    EXPECT_TRUE(widget.creature_feats.rows.empty());
    EXPECT_TRUE(demand.assignments.empty());
    views = {};
    EXPECT_TRUE(cancel_browser_feats(session, views, widget, now, demand, error)) << error;
    EXPECT_EQ(demand.phase, Phase::idle);
    EXPECT_TRUE(views.outgoing.empty());
}

TEST_F(ClientBrowserFeats, StandaloneRootInstallsWithoutAreaSelectionOrAuthoredDownload)
{
    ASSERT_NO_FATAL_FAILURE(standalone(owner, ResourceType::utc, "selected.utc"));
    const auto count = kernel::objects().object_count();
    begin(owner);
    ASSERT_NO_FATAL_FAILURE(finish());
    EXPECT_EQ(widget.creature_feats.rows.size(), 260u);
    EXPECT_TRUE(widget.creature_feats.read_only);
    EXPECT_FALSE(viewport.scene());
    EXPECT_EQ(kernel::objects().object_count(), count);
    EXPECT_FALSE(kernel::objects().valid(owner));
    const auto sequence = session.sequence;
    EXPECT_EQ(advance(), Phase::installed);
    EXPECT_EQ(session.sequence, sequence);
    EXPECT_TRUE(views.outgoing.empty());
    EXPECT_FALSE(session.complete[views.rows[20].resource - 1]);
    ++views.rows[20].accepted.object.version;
    EXPECT_EQ(advance(), Phase::failed);
    EXPECT_TRUE(widget.creature_feats.rows.empty());
}
} // namespace
