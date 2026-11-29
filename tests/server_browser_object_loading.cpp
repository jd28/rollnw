#include "../tools/client/browser_object_loading.hpp"
#include "server_browser_assets_fixture.hpp"

#include <nw/smalls/runtime.hpp>

namespace {
namespace viewer = nw::render::viewer;
using Phase = BrowserObjectLoadingPhase;
using T = smalls::DataValueType;

class BrowserObjectLoadingTest : public BrowserAssetAcquisition {
protected:
    BrowserViews views;
    BrowserMetadata metadata;
    BrowserAreaPresentation presentation;
    BrowserObjectLoading demand;
    viewer::PreviewRenderResources render{nullptr};
    viewer::ViewerSession viewport{render};
    std::vector<PreviewRecordBinding> bindings;
    std::vector<ViewSendState> senders;
    std::vector<ViewInterestMessage> opened, applied, closed;
    std::vector<std::pair<ObjectType, uint32_t>> roots;
    PropsetManifest manifest;
    ObjectHandle owner{};
    uint64_t now = 100, subscription = 2;
    uint32_t resource = 0;
    bool malformed = false, empty_gallery = false, hold_root = false, mannequin = false;
    float preview_scale = 1.0f;
    size_t native_count = 0;

    void SetUp() override
    {
        BrowserAssetAcquisition::SetUp();
        for (const auto& [type, name] : std::array<std::pair<ObjectType, const char*>, 9>{
                 std::pair{ObjectType::creature, "creature.utc.json"}, {ObjectType::door, "door.utd.json"},
                 {ObjectType::placeable, "placeable.utp.json"}, {ObjectType::sound, "sound.uts.json"},
                 {ObjectType::store, "store.utm.json"}, {ObjectType::waypoint, "waypoint.utw.json"},
                 {ObjectType::item, "item.uti.json"}, {ObjectType::encounter, "encounter.ute.json"},
                 {ObjectType::trigger, "trigger.utt.json"}}) {
            roots.push_back({type, add(name, "Authored blueprint bytes must never be acquired")});
        }
        add("zz_received.mdl", model("zz_received"));
        mount();
        kernel::resman().unfreeze();
        ASSERT_TRUE(kernel::resman().load_module(session.resources_path));
        kernel::resman().build_registry();
        auto& runtime = kernel::runtime();
        runtime.add_module_path("stdlib/toolset");
        std::vector<smalls::ProfileRecordView> declarations;
        ASSERT_TRUE(runtime.profile_record_views(declarations, error)) << error;
        PropsetViewBindings exports;
        ASSERT_TRUE(declare_propset_views(runtime, 7, 9, {}, exports, error, declarations)) << error;
        manifest = exports.fields().manifest();
        views.world = 7;
        views.generation = session.generation;
        views.discovered = true;
        views.capabilities = view_read_capabilities_mask;
        views.last_request = session.sequence = std::max(session.sequence, uint64_t{2});
        views.last_subscription = 2;
        PropsetManifestView information{{7, 1, 11}, manifest};
        ViewInterestMessage accepted{ViewInterestOp::accepted, {ViewKind::propset_manifest, information.context}, 1};
        accepted.propset_generation = 9;
        views.rows[12] = {.phase = BrowserViewPhase::live, .kind = ViewKind::propset_manifest, .request = 1, .accepted = accepted, .snapshot = information};
        RuleCatalogueManifestView rules{{7, 2, 11}, 77, {}};
        const ViewTransferKey key{ViewKind::rule_catalogue_manifest, rules.context};
        ViewSnapshot snapshot = rules;
        ASSERT_TRUE(install_rule_catalogue_manifests({&key, 1}, {&snapshot, 1}, {&views.rule_catalogues, 1}, error)) << error;
        accepted = {ViewInterestOp::accepted, key, 2};
        accepted.catalogue_generation = 77;
        views.rows[18] = {.phase = BrowserViewPhase::live, .kind = ViewKind::rule_catalogue_manifest, .request = 2, .accepted = accepted, .snapshot = snapshot};
        metadata = {.phase = BrowserMetadataPhase::ready, .session_directory = session.directory, .world = 7, .catalog_generation = session.generation, .requests = {1, 2}, .generations = {9, 77}};
        native_count = kernel::objects().object_count();
    }
    void TearDown() override
    {
        viewport.clear();
        demand = {};
        views = {};
        kernel::resman().unload_module();
        BrowserAssetAcquisition::TearDown();
    }
    void begin(ObjectType type)
    {
        const auto row = std::ranges::find(roots, type, &std::pair<ObjectType, uint32_t>::first);
        ASSERT_NE(row, roots.end());
        resource = row->second;
        owner = ObjectHandle{ObjectID{uint32_t(50000 + int(type))}, type, 7};
        ASSERT_TRUE(load_browser_object_preview_bindings(kernel::runtime(), "toolset.ui", type, bindings, error)) << error;
        ASSERT_TRUE(begin_browser_object_loading(session, views, metadata, resource, bindings, now, demand, error)) << error;
    }
    Phase advance() { return advance_browser_object_loading(session, views, demand, viewport, presentation, ++now); }
    template <typename Message>
    void receive(const Message& value)
    {
        std::string bytes;
        if constexpr (std::is_same_v<Message, ViewInterestMessage>) {
            ASSERT_TRUE(encode_view_interests({&value, 1}, {&bytes, 1}, error)) << error;
        } else {
            ASSERT_TRUE(encode_view_transfers({&value, 1}, {&bytes, 1}, error)) << error;
        }
        const std::string_view wire = bytes;
        ASSERT_TRUE(receive_browser_view_messages(views, {&wire, 1}, now, error)) << error;
    }
    void transfer(const ViewInterestMessage& accepted, ViewSnapshot snapshot)
    {
        receive(accepted);
        if (HasFatalFailure()) { return; }
        auto& sender = senders.emplace_back();
        ASSERT_TRUE(prepare_view_sends({&snapshot, 1}, {&sender, 1}, now, error)) << error;
        receive(sender.begin);
    }
    InformationRecordsView records(const ViewInterestMessage& request, ViewContext context)
    {
        const bool gallery = owner.type == ObjectType::encounter;
        const bool rig = gallery || owner.type == ObjectType::creature || (owner.type == ObjectType::item && mannequin);
        InformationRecordsView result{context, owner, 9, 1, 77, {}};
        for (size_t role = 0; role < request.records.size(); ++role) {
            const auto& selected = request.records[role];
            const auto& columns = manifest.views[selected.view - 1].records.columns;
            const auto kind = bindings[role].role;
            const uint32_t count = kind == PreviewRecordRole::lights ? 0
                : gallery && empty_gallery                           ? (kind == PreviewRecordRole::entries ? 1 : 0)
                : gallery                                            ? (kind == PreviewRecordRole::entries ? 3 : 2)
                                                                     : 1;
            InformationRecordPage page;
            for (const auto& column : columns) {
                for (uint32_t row = 0; row < count; ++row) {
                    const uint32_t entry = kind == PreviewRecordRole::entries ? row : row * 2;
                    for (uint32_t cell = 0; cell < column.extent; ++cell) {
                        const auto& name = column.name;
                        switch (column.type) {
                        case T::integer: {
                            int32_t value = 0;
                            if (name == "appearance") { value = malformed ? -2 : 100000; }
                            if (name == "kind") { value = int32_t(owner.type == ObjectType::item && !mannequin ? ObjectVisualModelKind::item_model : ObjectVisualModelKind::root); }
                            if (name == "index") { value = empty_gallery ? -1 : int32_t(entry); }
                            if (name == "entry") { value = int32_t(entry); }
                            if (name == "total") { value = empty_gallery ? 0 : 3; }
                            page.integers.push_back(value);
                            break;
                        }
                        case T::floating:
                            page.reals.push_back(name == "scale"                                                       ? preview_scale
                                    : name == "wing_tail_scale" || name == "helmet_scale" || name == "hand_item_scale" ? 1.0f
                                                                                                                       : 0.0f);
                            break;
                        case T::boolean:
                            page.booleans.push_back(name == "available" ? !(gallery && kind == PreviewRecordRole::entries && (empty_gallery || row == 1))
                                    : name == "mannequin"               ? mannequin
                                                                        : name == "prepared" || name == "hand_item_visible");
                            break;
                        case T::string:
                        case T::resref:
                            page.strings.push_back(name == "model" || (name == "roots" && cell == 0 && rig) ? "zz_received"
                                    : name == "source" && !empty_gallery                                    ? "source"
                                    : name == "diagnostic" && gallery && row == 1                           ? "Missing source"
                                                                                                            : "");
                            break;
                        case T::object:
                            page.objects.push_back(empty_gallery || row == 1 ? ObjectHandle{} : ObjectHandle{ObjectID{50020 + row}, ObjectType::creature, 7});
                            break;
                        }
                    }
                }
            }
            result.results.push_back({selected, count, {std::move(page)}});
        }
        return result;
    }
    void pump()
    {
        std::array<std::string, 4> messages;
        ASSERT_TRUE(next_browser_view_messages(views, messages, now, error)) << error;
        for (const auto& bytes : messages) {
            if (bytes.empty()) { continue; }
            const std::string_view wire = bytes;
            if (wire.starts_with("RNVI")) {
                ViewInterestMessage message;
                ASSERT_TRUE(decode_view_interests({&wire, 1}, {&message, 1}, error)) << error;
                if (message.op == ViewInterestOp::open) {
                    opened.push_back(message);
                    auto accepted = message;
                    accepted.op = ViewInterestOp::accepted;
                    accepted.key.context = {7, ++subscription, 11};
                    accepted.source_sequence = 0;
                    accepted.records.clear();
                    transfer(accepted, records(message, accepted.key.context));
                } else if (message.op == ViewInterestOp::applied) {
                    applied.push_back(message);
                    if (message.request == demand.root_request) { EXPECT_EQ(presentation.area, owner); }
                    if (message.request == demand.request) {
                        EXPECT_EQ(demand.phase, Phase::installed);
                        EXPECT_EQ(viewport.active_object(), owner);
                    }
                    receive(message);
                } else {
                    ASSERT_EQ(message.op, ViewInterestOp::close);
                    closed.push_back(message);
                    message.op = ViewInterestOp::closed;
                    receive(message);
                }
            } else if (wire.starts_with("RNWT")) {
                ViewTransferMessage request, reply;
                ASSERT_TRUE(decode_view_transfers({&wire, 1}, {&request, 1}, error)) << error;
                const auto sender = std::ranges::find(senders, request.key, [](const auto& value) { return value.begin.key; });
                ASSERT_NE(sender, senders.end());
                ViewTransferStatus status;
                ASSERT_TRUE(handle_view_requests({&*sender, 1}, {&request, 1}, {&reply, 1}, {&status, 1}, now));
                if (reply.op != ViewTransferOp::none) { receive(reply); }
            } else {
                BrowserMessage message;
                ASSERT_TRUE(decode_browser_messages({&wire, 1}, {&message, 1})) << error;
                ASSERT_EQ(message.kind, BrowserMessageKind::object_open);
                EXPECT_EQ(message.resource, resource);
                if (!hold_root) {
                    ViewInterestMessage accepted{ViewInterestOp::accepted, {ViewKind::object, {7, ++subscription, 11}}, message.request};
                    accepted.object = owner;
                    transfer(accepted, ObjectViewSnapshot{accepted.key.context, owner, resource, 1});
                }
            }
        }
        if (!session.queued.empty()) { exchange(); }
    }
    void finish()
    {
        for (int i = 0; i < 2000; ++i) {
            const auto phase = advance();
            ASSERT_NE(phase, Phase::failed) << demand.diagnostic;
            ASSERT_NE(phase, Phase::reset_required) << demand.diagnostic;
            pump();
            if (HasFatalFailure()) { return; }
            if (phase == Phase::installed && views.outgoing.empty()) { return; }
        }
        FAIL() << "Standalone preview did not install";
    }
    void cancel()
    {
        ASSERT_TRUE(cancel_browser_object_loading(session, views, viewport, presentation, ++now, demand, error)) << error;
        for (int i = 0; i < 4; ++i) {
            pump();
        }
    }
};

TEST_F(BrowserObjectLoadingTest, EveryExistingPreviewFamilyUsesEncodedViewsWithoutBlueprintDownloads)
{
    for (const auto& [type, id] : roots) {
        SCOPED_TRACE(int(type));
        ASSERT_NO_FATAL_FAILURE(begin(type));
        ASSERT_NO_FATAL_FAILURE(finish());
        ASSERT_NE(viewport.scene(), nullptr);
        EXPECT_EQ(viewport.active_object(), owner);
        EXPECT_EQ(viewport.local_active_object(), ObjectHandle{});
        EXPECT_FALSE(viewport.scene()->owns_root_object);
        EXPECT_EQ(kernel::objects().object_count(), native_count);
        EXPECT_FALSE(fs::exists(session.resources_path / catalog.resources[id - 1].path));
        if (type == ObjectType::trigger) { EXPECT_TRUE(demand.selections.empty()); }
        if (type == ObjectType::encounter) {
            EXPECT_TRUE(viewport.scene()->playback_prepared);
            EXPECT_TRUE(std::ranges::any_of(viewport.scene()->load_report.events, [](const auto& event) { return event.category == "gallery_source"; }));
        }
        viewport.tick(16);
        ASSERT_NO_FATAL_FAILURE(cancel());
        EXPECT_EQ(viewport.scene(), nullptr);
        EXPECT_EQ(presentation.area_request, 0u);
    }
    RecordProperty("preview_families", 9);
    RecordProperty("authored_blueprints_acquired", 0);
}

TEST_F(BrowserObjectLoadingTest, RefreshKeepsEachPreviewFamilyVisibleAndPreservesCameraAtHandoff)
{
    for (const auto& [type, id] : roots) {
        SCOPED_TRACE(int(type));
        ASSERT_NO_FATAL_FAILURE(begin(type));
        ASSERT_NO_FATAL_FAILURE(finish());
        viewport.camera().set_free_view({10, 20, 30}, {1, 2, 3}, viewer::Camera::ProjectionMode::perspective);
        const auto position = viewport.camera().get_position();
        const auto target = viewport.camera().get_target();
        const auto* scene = viewport.scene();
        const auto generation = viewport.scene_generation();
        const auto retained = capture_browser_object_scene(session, views, viewport, demand);
        ASSERT_TRUE(retained);
        ASSERT_TRUE(cancel_browser_object_loading(session, views, viewport, presentation, ++now, demand, error, true)) << error;
        EXPECT_EQ(viewport.scene(), scene);
        for (int i = 0; i < 4; ++i) {
            pump();
        }
        ASSERT_NO_FATAL_FAILURE(begin(type));
        demand.retained_scene = retained;
        ASSERT_TRUE(retained_browser_object_scene_current(session, views, viewport, demand));
        for (size_t i = 0; i < 1000 && demand.phase != Phase::installed; ++i) {
            const auto phase = advance();
            ASSERT_NE(phase, Phase::failed) << demand.diagnostic;
            ASSERT_NE(phase, Phase::reset_required) << demand.diagnostic;
            if (phase != Phase::installed) {
                EXPECT_EQ(viewport.scene(), scene);
                EXPECT_EQ(viewport.scene_generation(), generation);
                EXPECT_TRUE(retained_browser_object_scene_current(session, views, viewport, demand));
            }
            EXPECT_EQ(viewport.camera().get_position(), position);
            EXPECT_EQ(viewport.camera().get_target(), target);
            pump();
            ASSERT_FALSE(HasFatalFailure());
        }
        ASSERT_EQ(demand.phase, Phase::installed) << demand.diagnostic;
        EXPECT_EQ(viewport.scene_generation(), generation);
        EXPECT_EQ(viewport.scene(), scene);
        EXPECT_TRUE(demand.reuse_visuals);
        EXPECT_FALSE(demand.retained_scene);
        EXPECT_EQ(viewport.active_object(), owner);
        EXPECT_EQ(kernel::objects().object_count(), native_count);
        EXPECT_FALSE(fs::exists(session.resources_path / catalog.resources[id - 1].path));
        ASSERT_NO_FATAL_FAILURE(cancel());
    }
}

TEST_F(BrowserObjectLoadingTest, ChangedPreviewRecordsOrResourceAndRulesGenerationReplaceTheScene)
{
    for (int mode = 0; mode < 3; ++mode) {
        SCOPED_TRACE(mode);
        preview_scale = 1.0f;
        ASSERT_NO_FATAL_FAILURE(begin(ObjectType::waypoint));
        ASSERT_NO_FATAL_FAILURE(finish());
        const auto prior_records = demand.records;
        auto retained = capture_browser_object_scene(session, views, viewport, demand);
        ASSERT_TRUE(retained);
        const auto generation = viewport.scene_generation();
        ASSERT_TRUE(cancel_browser_object_loading(session, views, viewport, presentation, ++now, demand, error, true)) << error;
        for (int i = 0; i < 4; ++i) {
            pump();
        }
        if (mode == 0) { preview_scale = 2.0f; }
        if (mode == 1) { retained->resource_generation ^= 1; }
        if (mode == 2) { retained->rules_generation ^= 1; }
        ASSERT_NO_FATAL_FAILURE(begin(ObjectType::waypoint));
        demand.retained_scene = std::move(retained);
        ASSERT_NO_FATAL_FAILURE(finish());
        if (mode == 0) { EXPECT_NE(demand.records, prior_records); }
        EXPECT_FALSE(demand.reuse_visuals);
        EXPECT_GT(viewport.scene_generation(), generation);
        ASSERT_NO_FATAL_FAILURE(cancel());
    }
}

TEST_F(BrowserObjectLoadingTest, RetainedRefreshCancellationClearsOnlyItsOwnScene)
{
    for (const bool successor : {false, true}) {
        ASSERT_NO_FATAL_FAILURE(begin(ObjectType::trigger));
        ASSERT_NO_FATAL_FAILURE(finish());
        const auto retained = capture_browser_object_scene(session, views, viewport, demand);
        ASSERT_TRUE(retained);
        ASSERT_TRUE(cancel_browser_object_loading(session, views, viewport, presentation, ++now, demand, error, true)) << error;
        for (int i = 0; i < 4; ++i) {
            pump();
        }
        ASSERT_NO_FATAL_FAILURE(begin(ObjectType::trigger));
        demand.retained_scene = retained;
        if (successor) {
            auto scene = std::make_unique<viewer::PreviewScene>();
            scene->owns_root_object = false;
            scene->external_object_identities = true;
            scene->active_object = owner;
            ASSERT_TRUE(viewport.install_prepared_object(scene, "successor"));
            EXPECT_FALSE(retained_browser_object_scene_current(session, views, viewport, demand));
            EXPECT_EQ(advance(), Phase::failed);
            EXPECT_EQ(viewport.loaded_source(), "successor");
        }
        ASSERT_NO_FATAL_FAILURE(cancel());
        EXPECT_EQ(viewport.scene() != nullptr, successor);
        viewport.clear();
    }
}

TEST_F(BrowserObjectLoadingTest, LoadingResyncReopensButDenialAndExpiredAcquisitionDoNotRetry)
{
    for (int mode = 0; mode < 3; ++mode) {
        ASSERT_NO_FATAL_FAILURE(begin(ObjectType::waypoint));
        for (int i = 0; i < 100 && !demand.decoded; ++i) {
            ASSERT_EQ(advance(), Phase::loading) << demand.diagnostic;
            pump();
        }
        ASSERT_TRUE(demand.decoded);
        const auto root_request = demand.root_request;
        const auto records_request = demand.request;
        const auto started = demand.started_ms;
        const auto root_view = std::ranges::find(views.rows, root_request, &BrowserView::request);
        ASSERT_NE(root_view, views.rows.end());
        auto reply = root_view->accepted;
        reply.op = mode == 1 ? ViewInterestOp::rejected : ViewInterestOp::resync;
        reply.status = ViewInterestStatus::stale;
        receive(reply);
        if (mode == 2) { now = started + view_transfer_lease_ms; }
        if (mode == 0) {
            ASSERT_EQ(advance(), Phase::loading) << demand.diagnostic;
            EXPECT_EQ(demand.root_request, 0u);
            EXPECT_FALSE(demand.decoded);
            EXPECT_EQ(demand.started_ms, started);
            pump();
            ASSERT_NO_FATAL_FAILURE(finish());
            EXPECT_NE(demand.root_request, root_request);
            for (const auto& ack : applied) {
                EXPECT_NE(ack.request, records_request);
            }
        } else {
            EXPECT_EQ(advance(), Phase::failed);
            pump();
            const auto count = opened.size();
            EXPECT_EQ(advance(), Phase::failed);
            pump();
            EXPECT_EQ(opened.size(), count);
        }
        ASSERT_NO_FATAL_FAILURE(cancel());
    }
}

TEST_F(BrowserObjectLoadingTest, RepeatedRefreshRetainsOriginalSceneAndDropsIncompleteStaging)
{
    ASSERT_NO_FATAL_FAILURE(begin(ObjectType::waypoint));
    ASSERT_NO_FATAL_FAILURE(finish());
    const auto* scene = viewport.scene();
    const auto generation = viewport.scene_generation();
    viewport.camera().set_free_view({10, 20, 30}, {1, 2, 3}, viewer::Camera::ProjectionMode::perspective);
    const auto camera = viewport.camera().get_view_matrix();
    auto retained = capture_browser_object_scene(session, views, viewport, demand);
    ASSERT_TRUE(retained);
    ASSERT_TRUE(cancel_browser_object_loading(session, views, viewport, presentation, ++now, demand, error, true)) << error;
    for (int i = 0; i < 4; ++i) {
        pump();
    }
    for (const bool decode : {false, true}) {
        ASSERT_NO_FATAL_FAILURE(begin(ObjectType::waypoint));
        demand.retained_scene = retained;
        if (decode) {
            preview_scale = 2.0f;
            for (int i = 0; i < 100 && !demand.decoded; ++i) {
                ASSERT_EQ(advance(), Phase::loading) << demand.diagnostic;
                pump();
            }
            ASSERT_TRUE(demand.decoded);
        }
        const auto interrupted_request = demand.request;
        const auto first_applied = applied.size();
        retained = capture_browser_object_scene(session, views, viewport, demand);
        ASSERT_TRUE(retained);
        EXPECT_EQ(retained->scene_generation, generation);
        EXPECT_EQ(viewport.scene(), scene);
        ASSERT_TRUE(cancel_browser_object_loading(session, views, viewport, presentation, ++now, demand, error, true)) << error;
        for (int i = 0; i < 4; ++i) {
            pump();
        }
        EXPECT_EQ(demand.phase, Phase::idle);
        EXPECT_EQ(viewport.scene(), scene);
        EXPECT_EQ(viewport.camera().get_view_matrix(), camera);
        for (size_t i = first_applied; i < applied.size(); ++i) {
            EXPECT_NE(applied[i].request, interrupted_request);
        }
    }
    preview_scale = 1.0f;
    ASSERT_NO_FATAL_FAILURE(begin(ObjectType::waypoint));
    demand.retained_scene = retained;
    ASSERT_NO_FATAL_FAILURE(finish());
    EXPECT_EQ(viewport.scene(), scene);
    EXPECT_EQ(viewport.scene_generation(), generation);
    EXPECT_EQ(viewport.camera().get_view_matrix(), camera);
    EXPECT_EQ(kernel::objects().object_count(), native_count);
}

TEST_F(BrowserObjectLoadingTest, FailedRetainedRefreshReleasesDisplayWithoutAcknowledgingOrRetrying)
{
    for (int mode = 0; mode < 4; ++mode) {
        SCOPED_TRACE(mode);
        ASSERT_NO_FATAL_FAILURE(begin(ObjectType::creature));
        ASSERT_NO_FATAL_FAILURE(finish());
        auto retained = capture_browser_object_scene(session, views, viewport, demand);
        ASSERT_TRUE(retained);
        ASSERT_TRUE(cancel_browser_object_loading(session, views, viewport, presentation, ++now, demand, error, true)) << error;
        for (int i = 0; i < 4; ++i) {
            pump();
        }
        ASSERT_NO_FATAL_FAILURE(begin(ObjectType::creature));
        demand.retained_scene = std::move(retained);
        const auto prior_applied = applied.size();
        if (mode == 0) { malformed = true; }
        if (mode == 1) { ++views.rows[12].accepted.key.context.sequence; }
        if (mode == 2) { session.phase = BrowserPhase::failed; }
        if (mode == 3) { now += view_transfer_lease_ms; }
        uint64_t replacement_records = 0;
        for (int i = 0; i < 100 && demand.phase == Phase::loading; ++i) {
            advance();
            if (demand.request) { replacement_records = demand.request; }
            ASSERT_NO_FATAL_FAILURE(pump());
        }
        EXPECT_EQ(demand.phase, Phase::failed) << demand.diagnostic;
        EXPECT_FALSE(demand.diagnostic.empty());
        EXPECT_EQ(viewport.scene(), nullptr);
        EXPECT_EQ(presentation.area_request, 0);
        EXPECT_FALSE(demand.retained_scene);
        EXPECT_EQ(kernel::objects().object_count(), native_count);
        for (size_t i = prior_applied; i < applied.size(); ++i) {
            EXPECT_NE(applied[i].request, replacement_records);
        }
        const auto prior_opened = opened.size();
        EXPECT_EQ(advance(), Phase::failed);
        ASSERT_NO_FATAL_FAILURE(pump());
        EXPECT_EQ(opened.size(), prior_opened);
        ASSERT_NO_FATAL_FAILURE(cancel());
        malformed = false;
        if (mode == 1) { --views.rows[12].accepted.key.context.sequence; }
        session.phase = BrowserPhase::ready;
        ASSERT_NO_FATAL_FAILURE(begin(ObjectType::creature));
        ASSERT_NO_FATAL_FAILURE(finish());
        ASSERT_NO_FATAL_FAILURE(cancel());
    }
}

TEST_F(BrowserObjectLoadingTest, EmptyGalleryAndItemMannequinUseExistingSpecializedPaths)
{
    empty_gallery = true;
    ASSERT_NO_FATAL_FAILURE(begin(ObjectType::encounter));
    ASSERT_NO_FATAL_FAILURE(finish());
    EXPECT_TRUE(viewport.scene()->static_models.empty());
    EXPECT_FALSE(fs::exists(session.resources_path / "zz_received.mdl"));
    ASSERT_NO_FATAL_FAILURE(cancel());
    mannequin = true;
    ASSERT_NO_FATAL_FAILURE(begin(ObjectType::item));
    ASSERT_NO_FATAL_FAILURE(finish());
    EXPECT_FALSE(viewport.scene()->static_models.empty());
}

TEST_F(BrowserObjectLoadingTest, CancellationAndExplicitRetryCloseOnlyTheActiveRoot)
{
    ASSERT_NO_FATAL_FAILURE(begin(ObjectType::creature));
    ASSERT_EQ(advance(), Phase::loading);
    ASSERT_NO_FATAL_FAILURE(pump());
    ASSERT_NO_FATAL_FAILURE(cancel());
    ASSERT_NO_FATAL_FAILURE(begin(ObjectType::door));
    ASSERT_NO_FATAL_FAILURE(finish());
    auto successor = std::make_unique<viewer::PreviewScene>();
    successor->owns_root_object = false;
    successor->external_object_identities = true;
    successor->active_object = ObjectHandle{ObjectID{60000}, ObjectType::door, 7};
    ASSERT_TRUE(viewport.install_prepared_object(successor, "successor"));
    const auto* retained = viewport.scene();
    ASSERT_NO_FATAL_FAILURE(cancel());
    EXPECT_EQ(viewport.scene(), retained);
}

TEST_F(BrowserObjectLoadingTest, MalformedValuesAndStaleMetadataFailWithoutNativeFallbackOrRetry)
{
    malformed = true;
    ASSERT_NO_FATAL_FAILURE(begin(ObjectType::creature));
    for (int i = 0; i < 100 && demand.phase == Phase::loading; ++i) {
        advance();
        ASSERT_NO_FATAL_FAILURE(pump());
    }
    EXPECT_EQ(demand.phase, Phase::failed) << demand.diagnostic;
    EXPECT_NE(demand.diagnostic.find("[ec]"), demand.diagnostic.npos);
    EXPECT_EQ(viewport.scene(), nullptr);
    const auto controls = opened.size();
    EXPECT_EQ(advance(), Phase::failed);
    EXPECT_EQ(opened.size(), controls);
    ASSERT_NO_FATAL_FAILURE(cancel());
    malformed = false;
    ASSERT_NO_FATAL_FAILURE(begin(ObjectType::placeable));
    ++views.rows[12].accepted.key.context.sequence;
    EXPECT_EQ(advance(), Phase::failed);
    EXPECT_EQ(viewport.scene(), nullptr);
}

TEST_F(BrowserObjectLoadingTest, DisconnectAndLeaseExpiryReleaseOwnedConsumers)
{
    ASSERT_NO_FATAL_FAILURE(begin(ObjectType::door));
    ASSERT_NO_FATAL_FAILURE(finish());
    session.phase = BrowserPhase::failed;
    EXPECT_EQ(advance(), Phase::failed);
    EXPECT_EQ(viewport.scene(), nullptr);
    ASSERT_NO_FATAL_FAILURE(cancel());
    session.phase = BrowserPhase::ready;
    hold_root = true;
    ASSERT_NO_FATAL_FAILURE(begin(ObjectType::trigger));
    EXPECT_EQ(advance(), Phase::loading);
    ASSERT_NO_FATAL_FAILURE(pump());
    now += view_transfer_lease_ms;
    EXPECT_EQ(advance(), Phase::failed);
    EXPECT_NE(demand.diagnostic.find("lease"), demand.diagnostic.npos);
}

TEST_F(BrowserObjectLoadingTest, ReconnectDoesNotCloseReusedRequestsOrClearNewBindings)
{
    ASSERT_NO_FATAL_FAILURE(begin(ObjectType::trigger));
    ASSERT_NO_FATAL_FAILURE(finish());
    const auto request = demand.root_request;
    session.directory /= "new-session";
    presentation.session_directory = session.directory;
    viewport.clear();
    ASSERT_TRUE(cancel_browser_object_loading(session, views, viewport, presentation, ++now, demand, error)) << error;
    EXPECT_EQ(presentation.area_request, request);
    EXPECT_TRUE(views.outgoing.empty());
}

TEST_F(BrowserObjectLoadingTest, InstalledPreviewRetiresTemporaryRecordsAndSurvivesSiblingRecordInstall)
{
    ASSERT_NO_FATAL_FAILURE(begin(ObjectType::creature));
    ASSERT_NO_FATAL_FAILURE(finish());
    const auto* scene = viewport.scene();
    ASSERT_NE(scene, nullptr);
    const auto generation = viewport.scene_generation();
    ASSERT_NE(demand.request, 0u);
    const auto preview_records = demand.request;

    // Simulate a sibling consumer (such as BrowserDetails) installing its own
    // information_records batch without retaining the standalone preview record.
    uint64_t sibling_request = 0;
    ASSERT_TRUE(open_browser_records(session, views, demand.root_request, metadata.requests[0],
        metadata.requests[1], demand.selections, ++now, sibling_request, error))
        << error;
    for (int i = 0; i < 40; ++i) {
        const auto row = std::ranges::find(views.rows, sibling_request, &BrowserView::request);
        if (row != views.rows.end() && row->phase == BrowserViewPhase::ready) { break; }
        ++now;
        pump();
    }
    ASSERT_TRUE(install_browser_views(views, {&sibling_request, 1}, ++now, error)) << error;
    const auto preview_row = std::ranges::find(views.rows, preview_records, &BrowserView::request);
    ASSERT_NE(preview_row, views.rows.end());
    EXPECT_EQ(preview_row->phase, BrowserViewPhase::closing);

    EXPECT_EQ(advance(), Phase::installed) << demand.diagnostic;
    EXPECT_EQ(demand.request, 0u);
    EXPECT_EQ(viewport.scene(), scene);
    EXPECT_EQ(viewport.scene_generation(), generation);
    EXPECT_EQ(viewport.active_object(), owner);
    pump();
    EXPECT_EQ(advance(), Phase::installed) << demand.diagnostic;
    EXPECT_EQ(viewport.scene(), scene);
    ASSERT_NO_FATAL_FAILURE(cancel());
    EXPECT_EQ(viewport.scene(), nullptr);
}
} // namespace
