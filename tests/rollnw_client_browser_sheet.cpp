#include "browser_sheet.hpp"
#include "rml_smalls_bridge.hpp"
#include "script_commands.hpp"
#include "toolset_backend.hpp"

#include <nw/kernel/Kernel.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/render/viewer/area_render_scene.hpp>
#include <nw/smalls/Array.hpp>
#include <nw/smalls/Bytecode.hpp>
#include <nw/smalls/runtime.hpp>

#include <gtest/gtest.h>

namespace {
using namespace nw;
using namespace nw::toolset;
using namespace nw::server;
namespace viewer = nw::render::viewer;

class ClientBrowserSheet : public ::testing::Test {
protected:
    BrowserSession session;
    BrowserViews views;
    BrowserAreaPresentation presentation;
    BrowserSheet sheet;
    viewer::PreviewRenderResources resources{nullptr};
    viewer::ViewerSession viewport{resources};
    RmlSmallsBridge bridge;
    WorkspaceState workspace;
    ToolsetBackend backend;
    std::string error;
    uint64_t now = 100;
    std::string path = "selected.caf.json";
    std::vector<WorkbenchInformationBinding> bindings{{ObjectWorkbenchSurface::sheet, "summary"}};
    const ObjectHandle area{ObjectID{100}, ObjectType::area, 1};
    const ObjectHandle owner{ObjectID{500}, ObjectType::creature, 1};
    const ObjectHandle other{ObjectID{501}, ObjectType::creature, 1};

    void SetUp() override
    {
        kernel::services().shutdown();
        kernel::services().start();
        backend.bind(&bridge, nullptr, &workspace);
        ASSERT_TRUE(backend.initialize());
        session.phase = BrowserPhase::ready;
        session.dependencies.world = 7;
        session.generation = 1;
        session.sequence = 1;
        session.directory = "session-one"; // Identity only; this fixture never acquires files.
        session.catalog = {{1, 100, ResourceType::caf, "selected.caf.json", "Selected", "json", false}};
        session.complete = {0};
        views.world = 7;
        views.generation = 1;
        views.discovered = true;
        views.capabilities = read_information_views;
        views.last_request = views.last_subscription = session.sequence = 2;
        const ViewContext context{7, 1, 1};
        AreaViewSnapshot snapshot{context, {.area = area, .width = 1, .height = 1, .tileset = "t"}};
        snapshot.view.tiles.resize(1);
        snapshot.view.objects = {{.object = owner, .appearance = 6}, {.object = other, .appearance = 6}};
        views.rows[0] = {.phase = BrowserViewPhase::live, .kind = ViewKind::area, .resource = 1, .request = 1, .accepted = {ViewInterestOp::accepted, {ViewKind::area, context}, 1, area}, .snapshot = snapshot};
        PropsetManifestView metadata{{7, 2, 1}, {7, 2, {}, {{"summary", {}, 2}}}};
        ViewInterestMessage accepted{ViewInterestOp::accepted, {ViewKind::propset_manifest, metadata.context}, 2};
        accepted.propset_generation = 2;
        views.rows[12] = {.phase = BrowserViewPhase::live, .kind = ViewKind::propset_manifest, .request = 2, .accepted = accepted, .snapshot = metadata};
        // Prepared membership only: model construction/rendering has separate
        // scene coverage. These full identities have no client native objects.
        auto scene = std::make_unique<viewer::PreviewScene>();
        scene->is_area = true;
        scene->owns_root_object = false;
        scene->external_object_identities = true;
        scene->area_objects = {owner, other};
        scene->area_render_scene = std::make_unique<viewer::AreaRenderScene>();
        ASSERT_TRUE(viewport.install_prepared_area(scene, "selected.caf.json"));
        presentation = {.area_request = 1, .context = context, .catalog_generation = 1, .service_generation = kernel::services().generation(), .scene_generation = viewport.scene_generation(), .session_directory = session.directory, .area = area};
        EXPECT_FALSE(kernel::objects().valid(owner));
    }
    void TearDown() override
    {
        bridge.clear_active_object();
        script_command_host().bind(nullptr, nullptr);
        viewport.clear();
        kernel::services().shutdown();
        kernel::services().start();
    }
    void standalone()
    {
        viewport.clear();
        path = "selected.utc";
        session.catalog[0] = {1, 100, ResourceType::utc, path, "Selected", "gff", false};
        views.rows[0] = {};
        const ViewContext context{7, 1, 1};
        ViewInterestMessage accepted{ViewInterestOp::accepted, {ViewKind::object, context}, 1};
        accepted.object = owner;
        views.rows[20] = {.phase = BrowserViewPhase::live, .kind = ViewKind::object, .resource = 1, .request = 1, .expected_type = owner.type, .accepted = accepted, .snapshot = ObjectViewSnapshot{context, owner, 1, 1}};
        presentation = {};
        ASSERT_TRUE(install_browser_object_presentation(session, views, 1, presentation, now, error)) << error;
    }
    std::string text()
    {
        auto& runtime = kernel::runtime();
        auto* script = runtime.get_module("toolset.ui");
        auto* module = script ? runtime.get_or_compile_module(script) : nullptr;
        EXPECT_NE(module, nullptr);
        if (!module) { return "error"; }
        const auto slot = module->global_slot_map.find("rml_model");
        EXPECT_NE(slot, module->global_slot_map.end());
        if (slot == module->global_slot_map.end()) { return "error"; }
        const auto field = [&](const smalls::Value& value, std::string_view name) {
            const auto* definition = runtime.get_struct_def(value.type_id);
            EXPECT_NE(definition, nullptr);
            return definition ? runtime.read_struct_value_field(value, definition, definition->field_index(name)) : smalls::Value{};
        };
        const auto rows = field(module->globals.at(slot->second), "creature_sheet_rows");
        auto* array = runtime.get_array_typed(rows.data.hptr);
        EXPECT_NE(array, nullptr);
        if (!array) { return "error"; }
        if (array->size() < 2) { return {}; }
        smalls::Value row;
        EXPECT_TRUE(array->get_value(1, row, runtime));
        return std::string{runtime.get_string_view(field(row, "value").data.hptr)};
    }
    void begin(ObjectHandle object, LanguageID language = LanguageID::english)
    {
        const auto intent = capture_browser_area_selection(session, views, viewport, presentation, path, object);
        ASSERT_TRUE(intent);
        ASSERT_TRUE(begin_browser_sheet(session, views, viewport, presentation, bridge, *intent, 2, bindings, language,
            path, now, sheet, error))
            << error;
    }
    BrowserSheetPhase advance(std::string_view active = {})
    {
        return advance_browser_sheet(session, views, viewport, presentation, bridge, active.empty() ? path : active, now, sheet);
    }
    std::vector<std::string> drain()
    {
        std::array<std::string, 4> messages;
        EXPECT_TRUE(next_browser_view_messages(views, messages, now, error)) << error;
        std::vector<std::string> result;
        for (auto& bytes : messages) {
            if (!bytes.empty()) { result.push_back(std::move(bytes)); }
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
    ViewInterestMessage open(uint64_t subscription = 3)
    {
        EXPECT_EQ(advance(), BrowserSheetPhase::loading) << sheet.diagnostic;
        const auto bytes = drain();
        EXPECT_EQ(bytes.size(), 1);
        if (bytes.size() != 1) { return {}; }
        const std::string_view encoded = bytes.front();
        ViewInterestMessage message;
        EXPECT_TRUE(decode_view_interests({&encoded, 1}, {&message, 1}, error)) << error;
        EXPECT_EQ(message.op, ViewInterestOp::open);
        EXPECT_TRUE(message.inspections.empty());
        EXPECT_EQ(message.information.size(), 1);
        EXPECT_EQ(view_scope(message), presentation.area);
        message.information.clear();
        message.source_sequence = 0;
        message.op = ViewInterestOp::accepted;
        message.key.context = {7, subscription, 1};
        return message;
    }
    ViewSendState start(const ViewInterestMessage& accepted, std::string value = "Server sheet")
    {
        receive(accepted);
        ViewSnapshot snapshot = InspectionViewSnapshot{accepted.key.context, presentation.area, {}, sheet.manifest_generation, sheet.manifest_context.subscription,
            {{sheet.information, {{"Identity", "Name", std::move(value)}}}}};
        ViewSendState sender;
        EXPECT_TRUE(prepare_view_sends({&snapshot, 1}, {&sender, 1}, now, error)) << error;
        receive(sender.begin);
        return sender;
    }
    void finish(ViewSendState& sender)
    {
        for (size_t step = 0; sender.phase == ViewTransferPhase::active && step < 100; ++step) {
            const auto messages = drain();
            ASSERT_EQ(messages.size(), 1);
            const std::string_view bytes = messages.front();
            ViewTransferMessage pull, reply;
            ASSERT_TRUE(decode_view_transfers({&bytes, 1}, {&pull, 1}, error)) << error;
            ViewTransferStatus status;
            ASSERT_TRUE(handle_view_requests({&sender, 1}, {&pull, 1}, {&reply, 1}, {&status, 1}, now));
            if (reply.op != ViewTransferOp::none) { receive(reply); }
            ++now;
        }
        ASSERT_EQ(sender.phase, ViewTransferPhase::complete);
    }
    ViewInterestMessage install(uint64_t subscription = 3)
    {
        const auto accepted = open(subscription);
        auto sender = start(accepted);
        finish(sender);
        EXPECT_EQ(advance(), BrowserSheetPhase::installed) << sheet.diagnostic;
        return accepted;
    }
    std::vector<ViewInterestMessage> interests()
    {
        std::vector<ViewInterestMessage> result;
        for (const auto& bytes : drain()) {
            const std::string_view encoded = bytes;
            ViewInterestMessage message;
            EXPECT_TRUE(decode_view_interests({&encoded, 1}, {&message, 1}, error)) << error;
            result.push_back(std::move(message));
        }
        return result;
    }
};

TEST_F(ClientBrowserSheet, CompleteReceiptPublishesBeforeAppliedWithoutNativeReplicaOrRepeatWork)
{
    const auto count = kernel::objects().object_count();
    begin(owner);
    ASSERT_FALSE(HasFatalFailure());
    EXPECT_TRUE(text().empty());
    EXPECT_TRUE(views.outgoing.empty());
    const auto accepted = open();
    EXPECT_EQ(advance(), BrowserSheetPhase::loading);
    EXPECT_TRUE(drain().empty()); // One open, even on repeated frames.
    auto sender = start(accepted, "José <A> & B");
    finish(sender);
    ASSERT_FALSE(HasFatalFailure());
    EXPECT_TRUE(text().empty());
    EXPECT_TRUE(views.outgoing.empty()); // Receipt is not installation.
    (void)bridge.take_presentation_change();
    EXPECT_EQ(advance(), BrowserSheetPhase::installed) << sheet.diagnostic;
    EXPECT_EQ(text(), "José <A> & B");
    EXPECT_TRUE(bridge.take_presentation_change());
    EXPECT_EQ(bridge.active_object(), ObjectHandle{});
    EXPECT_FALSE(kernel::objects().valid(owner));
    EXPECT_EQ(kernel::objects().object_count(), count);
    EXPECT_EQ(presentation.inspection_request, sheet.request);
    ASSERT_EQ(presentation.details.size(), 1);
    const auto controls = interests();
    ASSERT_EQ(controls.size(), 1);
    EXPECT_EQ(controls[0].op, ViewInterestOp::applied);
    auto reply = accepted;
    reply.op = ViewInterestOp::applied;
    receive(reply);
    EXPECT_EQ(advance(), BrowserSheetPhase::installed);
    EXPECT_FALSE(bridge.take_presentation_change());
    EXPECT_TRUE(drain().empty());
    EXPECT_FALSE(session.complete[0]);
    ASSERT_TRUE(cancel_browser_sheet(session, views, presentation, bridge, now, sheet, error)) << error;
    EXPECT_TRUE(text().empty());
    EXPECT_TRUE(presentation.details.empty());
    EXPECT_NE(viewport.scene(), nullptr);
    const auto closes = interests();
    ASSERT_EQ(closes.size(), 1);
    EXPECT_EQ(closes[0].op, ViewInterestOp::close);
}

TEST_F(ClientBrowserSheet, ReplacementBeforeAcceptanceWaitsForCloseAndUsesNewLanguage)
{
    begin(owner);
    const auto first = open();
    begin(other, LanguageID::french);
    ASSERT_FALSE(HasFatalFailure());
    EXPECT_EQ(advance(), BrowserSheetPhase::loading);
    EXPECT_EQ(sheet.request, 0);
    EXPECT_TRUE(drain().empty());
    receive(first); // Late identity closes the cancelled demand, never publishes it.
    const auto closes = interests();
    ASSERT_EQ(closes.size(), 1);
    EXPECT_EQ(closes[0].op, ViewInterestOp::close);
    auto closed = first;
    closed.op = ViewInterestOp::closed;
    receive(closed);
    const auto next = open(4);
    EXPECT_NE(next.request, first.request);
    const auto& request = views.rows[2];
    ASSERT_EQ(request.information_selections.size(), 1);
    EXPECT_EQ(request.information_selections[0].object, other);
    EXPECT_EQ(request.information_selections[0].language, LanguageID::french);
    auto sender = start(next, "Nouvelle sélection");
    finish(sender);
    EXPECT_EQ(advance(), BrowserSheetPhase::installed) << sheet.diagnostic;
    EXPECT_EQ(text(), "Nouvelle sélection");
}

TEST_F(ClientBrowserSheet, CancellingDuringTransferDropsLatePartsAndDoesNotAcknowledgeInstallation)
{
    begin(owner);
    const auto accepted = open();
    auto sender = start(accepted);
    const auto requests = drain();
    ASSERT_EQ(requests.size(), 1);
    const std::string_view bytes = requests.front();
    ViewTransferMessage pull, reply;
    ASSERT_TRUE(decode_view_transfers({&bytes, 1}, {&pull, 1}, error));
    ViewTransferStatus status;
    ASSERT_TRUE(handle_view_requests({&sender, 1}, {&pull, 1}, {&reply, 1}, {&status, 1}, now));
    ASSERT_TRUE(cancel_browser_sheet(session, views, presentation, bridge, now, sheet, error)) << error;
    receive(reply);
    EXPECT_TRUE(text().empty());
    EXPECT_EQ(advance(), BrowserSheetPhase::idle);
    const auto controls = interests();
    ASSERT_EQ(controls.size(), 1);
    EXPECT_EQ(controls[0].op, ViewInterestOp::close);
}

TEST_F(ClientBrowserSheet, InvalidNewSelectionPreservesTheInstalledSheet)
{
    begin(owner);
    install();
    ASSERT_FALSE(HasFatalFailure());
    const auto request = sheet.request;
    const auto sequence = session.sequence;
    (void)bridge.take_presentation_change();
    for (int failure = 0; failure < 5; ++failure) {
        auto selected = sheet.selection;
        auto language = LanguageID::english;
        if (failure == 0) { ++selected.object.version; }
        if (failure == 1) { ++selected.scene_generation; }
        if (failure == 2) { selected.session_directory /= "other"; }
        if (failure == 3) { language = static_cast<LanguageID>(UINT32_MAX); }
        if (failure == 4) { views.capabilities = 0; }
        EXPECT_FALSE(begin_browser_sheet(session, views, viewport, presentation, bridge, selected, 2, bindings, language,
            "selected.caf.json", now, sheet, error))
            << failure;
        EXPECT_EQ(sheet.phase, BrowserSheetPhase::installed);
        EXPECT_EQ(sheet.request, request);
        EXPECT_EQ(session.sequence, sequence);
        EXPECT_EQ(text(), "Server sheet");
        EXPECT_FALSE(bridge.take_presentation_change());
    }
}

TEST_F(ClientBrowserSheet, ChangedHighlightAndTabReleaseRowsWithoutReopening)
{
    begin(owner);
    install();
    ASSERT_FALSE(HasFatalFailure());
    (void)interests();
    ASSERT_TRUE(viewport.set_area_object_selection(other));
    EXPECT_EQ(advance(), BrowserSheetPhase::failed);
    EXPECT_TRUE(text().empty());
    EXPECT_TRUE(presentation.details.empty());
    const auto sequence = session.sequence;
    EXPECT_EQ(advance(), BrowserSheetPhase::failed);
    EXPECT_EQ(session.sequence, sequence);
    auto close = interests();
    ASSERT_EQ(close.size(), 1);
    close[0].op = ViewInterestOp::closed;
    receive(close[0]);
    begin(other);
    install(4);
    ASSERT_FALSE(HasFatalFailure());
    EXPECT_EQ(advance("other.caf.json"), BrowserSheetPhase::failed);
    EXPECT_TRUE(text().empty());
}

TEST_F(ClientBrowserSheet, CorruptReadyRowsFailBeforeAppliedAndClearTheWaitingSheet)
{
    begin(owner);
    const auto accepted = open();
    auto sender = start(accepted);
    finish(sender);
    auto& snapshot = std::get<InspectionViewSnapshot>(views.rows[2].snapshot);
    snapshot.information[0].rows[0].value = std::string{"bad\0text", 8};
    EXPECT_EQ(advance(), BrowserSheetPhase::failed);
    EXPECT_NE(sheet.diagnostic.find("[client/sheet]"), sheet.diagnostic.npos);
    EXPECT_TRUE(text().empty());
    const auto controls = interests();
    ASSERT_EQ(controls.size(), 1);
    EXPECT_EQ(controls[0].op, ViewInterestOp::close);
}

TEST_F(ClientBrowserSheet, CapacityAndReceiptTimeoutsClearDemand)
{
    begin(owner);
    views.rows[4].phase = BrowserViewPhase::receiving;
    EXPECT_EQ(advance(), BrowserSheetPhase::loading);
    EXPECT_EQ(sheet.request, 0);
    now += view_transfer_lease_ms;
    EXPECT_EQ(advance(), BrowserSheetPhase::failed);
    EXPECT_TRUE(text().empty());
    views.rows[4] = {};
    begin(owner);
    open();
    now += view_transfer_lease_ms;
    EXPECT_EQ(advance(), BrowserSheetPhase::failed);
    EXPECT_TRUE(text().empty());
}

TEST_F(ClientBrowserSheet, MissingAppliedAcknowledgmentTimesOutAndClearsInstalledRows)
{
    begin(owner);
    install();
    ASSERT_FALSE(HasFatalFailure());
    (void)interests();
    now += view_transfer_lease_ms;
    EXPECT_EQ(advance(), BrowserSheetPhase::failed);
    EXPECT_TRUE(text().empty());
    EXPECT_TRUE(presentation.details.empty());
}

TEST_F(ClientBrowserSheet, ReconnectNeverClosesAReusedRequest)
{
    begin(owner);
    install();
    ASSERT_FALSE(HasFatalFailure());
    (void)interests();
    session.directory = "session-two";
    presentation.session_directory = session.directory;
    const auto before = views.rows[2].phase;
    EXPECT_EQ(advance(), BrowserSheetPhase::failed);
    EXPECT_TRUE(text().empty());
    EXPECT_EQ(views.rows[2].phase, before);
    EXPECT_TRUE(views.outgoing.empty());
    EXPECT_NE(presentation.inspection_request, 0); // Belongs to the new session.
}

TEST_F(ClientBrowserSheet, ServerInvalidationClearsInstalledRowsWithoutReopening)
{
    begin(owner);
    auto reply = install();
    ASSERT_FALSE(HasFatalFailure());
    (void)interests();
    reply.op = ViewInterestOp::resync;
    reply.status = ViewInterestStatus::stale;
    receive(reply);
    const auto sequence = session.sequence;
    EXPECT_EQ(advance(), BrowserSheetPhase::failed);
    EXPECT_TRUE(text().empty());
    EXPECT_TRUE(presentation.details.empty());
    EXPECT_EQ(advance(), BrowserSheetPhase::failed);
    EXPECT_EQ(session.sequence, sequence);
    EXPECT_TRUE(interests().empty()); // Server already invalidated this interest.
}

TEST_F(ClientBrowserSheet, RejectedRequestClearsWaitingRowsWithoutRetry)
{
    begin(owner);
    auto reply = open();
    reply.op = ViewInterestOp::rejected;
    reply.status = ViewInterestStatus::denied;
    reply.key.context.subscription = reply.key.context.sequence = 0;
    receive(reply);
    ASSERT_FALSE(HasFatalFailure());
    const auto sequence = session.sequence;
    EXPECT_EQ(advance(), BrowserSheetPhase::failed);
    EXPECT_TRUE(text().empty());
    EXPECT_EQ(advance(), BrowserSheetPhase::failed);
    EXPECT_EQ(session.sequence, sequence);
    EXPECT_TRUE(interests().empty());
}

TEST_F(ClientBrowserSheet, DisconnectClearsConsumersAfterViewStateIsReleased)
{
    begin(owner);
    install();
    ASSERT_FALSE(HasFatalFailure());
    session.phase = BrowserPhase::failed;
    views = {};
    EXPECT_EQ(advance(), BrowserSheetPhase::failed);
    EXPECT_TRUE(text().empty());
    EXPECT_TRUE(presentation.details.empty());
    EXPECT_TRUE(views.outgoing.empty());
    EXPECT_TRUE(cancel_browser_sheet(session, views, presentation, bridge, now, sheet, error));
}

TEST_F(ClientBrowserSheet, SceneReleaseInvalidatesInstalledRows)
{
    begin(owner);
    install();
    ASSERT_FALSE(HasFatalFailure());
    (void)interests();
    viewport.clear();
    EXPECT_EQ(advance(), BrowserSheetPhase::failed);
    EXPECT_TRUE(text().empty());
    EXPECT_TRUE(presentation.details.empty());
    EXPECT_FALSE(viewport.scene());
}

TEST_F(ClientBrowserSheet, ServiceReplacementDoesNotClearTheNewRuntimeSheet)
{
    begin(owner);
    install();
    ASSERT_FALSE(HasFatalFailure());
    (void)interests();
    kernel::services().shutdown();
    kernel::services().start();
    RmlSmallsBridge replacement;
    backend.bind(&replacement, nullptr, &workspace);
    ASSERT_TRUE(backend.initialize());
    const ObjectInspection newer{{other, ObjectInspectionSurface::creature_sheet}, {{"Identity", "Name", "New runtime"}}};
    ASSERT_TRUE(replacement.publish_creature_sheet_inspections({&newer, 1}, error)) << error;
    EXPECT_EQ(advance(), BrowserSheetPhase::failed);
    EXPECT_TRUE(presentation.details.empty());
    EXPECT_EQ(text(), "New runtime");
    replacement.clear_active_object();
}

TEST_F(ClientBrowserSheet, CloseFailureClearsUiAndRequiresConnectionReset)
{
    begin(owner);
    install();
    ASSERT_FALSE(HasFatalFailure());
    views.outgoing.assign(views.rows.size(), "full");
    EXPECT_FALSE(cancel_browser_sheet(session, views, presentation, bridge, now, sheet, error));
    EXPECT_EQ(sheet.phase, BrowserSheetPhase::reset_required);
    EXPECT_TRUE(text().empty());
    EXPECT_TRUE(presentation.details.empty());
    EXPECT_EQ(advance(), BrowserSheetPhase::reset_required);
}

TEST_F(ClientBrowserSheet, StandaloneSheetUsesDeclaredNameWithoutSceneOrNativeReplica)
{
    ASSERT_NO_FATAL_FAILURE(standalone());
    const auto count = kernel::objects().object_count();
    begin(owner);
    auto reply = install();
    ASSERT_FALSE(HasFatalFailure());
    EXPECT_EQ(sheet.information.view, "summary");
    EXPECT_EQ(sheet.scope, owner);
    EXPECT_EQ(text(), "Server sheet");
    EXPECT_FALSE(viewport.scene());
    EXPECT_FALSE(kernel::objects().valid(owner));
    EXPECT_EQ(kernel::objects().object_count(), count);
    (void)interests();
    reply.op = ViewInterestOp::applied;
    receive(reply);
    EXPECT_EQ(advance(), BrowserSheetPhase::installed);
    EXPECT_TRUE(drain().empty());
    EXPECT_FALSE(session.complete[0]);
    EXPECT_TRUE(cancel_browser_sheet(session, views, presentation, bridge, now, sheet, error)) << error;
    EXPECT_TRUE(text().empty());
    EXPECT_EQ(views.rows[20].phase, BrowserViewPhase::live);
}

TEST_F(ClientBrowserSheet, MetadataReplacementClearsStandaloneSheetWithoutRetry)
{
    ASSERT_NO_FATAL_FAILURE(standalone());
    begin(owner);
    install();
    ASSERT_FALSE(HasFatalFailure());
    (void)interests();
    ++std::get<PropsetManifestView>(views.rows[12].snapshot).manifest.generation;
    EXPECT_EQ(advance(), BrowserSheetPhase::failed);
    EXPECT_TRUE(text().empty());
    const auto sequence = session.sequence;
    EXPECT_EQ(advance(), BrowserSheetPhase::failed);
    EXPECT_EQ(session.sequence, sequence);
    const auto closed = interests();
    ASSERT_EQ(closed.size(), 1);
    EXPECT_EQ(closed[0].op, ViewInterestOp::close);
}

TEST_F(ClientBrowserSheet, InvalidBindingPreservesInstalledStandaloneSheet)
{
    ASSERT_NO_FATAL_FAILURE(standalone());
    begin(owner);
    install();
    ASSERT_FALSE(HasFatalFailure());
    const auto request = sheet.request;
    bindings[0].view = "missing";
    EXPECT_FALSE(begin_browser_sheet(session, views, viewport, presentation, bridge, sheet.selection,
        2, bindings, LanguageID::english, path, now, sheet, error));
    EXPECT_EQ(sheet.phase, BrowserSheetPhase::installed);
    EXPECT_EQ(sheet.request, request);
    EXPECT_EQ(text(), "Server sheet");
}
} // namespace
