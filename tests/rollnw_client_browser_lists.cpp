#include "browser_lists.hpp"
#include "object_workbench_view.hpp"
#include "rml_managed_list.hpp"
#include "toolset_backend.hpp"
#include "workspace.hpp"

#include <nw/kernel/Kernel.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/render/viewer/area_render_scene.hpp>
#include <nw/smalls/runtime.hpp>

#include <gtest/gtest.h>

namespace {
using namespace nw;
using namespace nw::toolset;
using namespace nw::server;
namespace viewer = nw::render::viewer;
using Phase = BrowserListsPhase;

class ClientBrowserLists : public ::testing::Test {
protected:
    BrowserSession session;
    BrowserViews views;
    BrowserAreaPresentation presentation;
    std::string active_path = "selected.caf.json";
    BrowserLists lists;
    VirtualListHost host;
    viewer::PreviewRenderResources resources{nullptr};
    viewer::ViewerSession viewport{resources};
    std::string error;
    uint64_t now = 100, subscription = 1;
    const ObjectHandle area{ObjectID{100}, ObjectType::area, 1};
    std::array<ObjectHandle, 4> owners{ObjectHandle{ObjectID{500}, ObjectType::store, 1},
        ObjectHandle{ObjectID{501}, ObjectType::encounter, 1}, ObjectHandle{ObjectID{502}, ObjectType::sound, 1},
        ObjectHandle{ObjectID{503}, ObjectType::item, 1}};

    void SetUp() override
    {
        kernel::services().shutdown();
        kernel::services().start();
        session.phase = BrowserPhase::ready;
        session.dependencies.world = views.world = 7;
        session.generation = views.generation = 1;
        session.sequence = views.last_request = views.last_subscription = 1;
        session.directory = "lists-session";
        session.catalog = {{1, 100, ResourceType::caf, "selected.caf.json", "Selected", "json", false}};
        session.complete = {0};
        views.discovered = true;
        views.capabilities = read_list_views;
        const ViewContext context{7, 1, 1};
        AreaViewSnapshot snapshot{context, {.area = area, .width = 1, .height = 1, .tileset = "t"}};
        snapshot.view.tiles.resize(1);
        for (auto owner : owners) {
            snapshot.view.objects.push_back({.object = owner});
        }
        views.rows[0] = {.phase = BrowserViewPhase::live, .kind = ViewKind::area, .resource = 1, .request = 1, .accepted = {ViewInterestOp::accepted, {ViewKind::area, context}, 1, area}, .snapshot = snapshot};
        auto scene = std::make_unique<viewer::PreviewScene>();
        scene->is_area = true;
        scene->owns_root_object = false;
        scene->external_object_identities = true;
        scene->area_objects.assign(owners.begin(), owners.end());
        scene->area_render_scene = std::make_unique<viewer::AreaRenderScene>();
        ASSERT_TRUE(viewport.install_prepared_area(scene, "selected.caf.json"));
        presentation = {.area_request = 1, .context = context, .catalog_generation = 1, .service_generation = kernel::services().generation(), .scene_generation = viewport.scene_generation(), .session_directory = session.directory, .area = area};
        ASSERT_TRUE(host.create("received.rows", {.row_height = 34, .overscan = 6}));
        for (auto owner : owners) {
            EXPECT_FALSE(kernel::objects().valid(owner));
        }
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
        kernel::services().shutdown();
        kernel::services().start();
    }
    void begin(size_t family = 0, uint32_t limit = 1024)
    {
        const auto selection = capture_browser_area_selection(session, views, viewport, presentation, active_path, owners[family]);
        ASSERT_TRUE(selection);
        const BrowserListTarget target{static_cast<ObjectListSurface>(family + 1), "received.rows", "No entries here.", limit};
        ASSERT_TRUE(begin_browser_lists(session, views, viewport, presentation, host, {*selection}, target,
            LanguageID::english, active_path, now, lists, error))
            << error;
    }
    Phase advance(std::string_view resource = {})
    {
        return advance_browser_lists(session, views, viewport, presentation, host, resource.empty() ? active_path : resource, now, lists);
    }
    std::vector<std::string> drain()
    {
        std::array<std::string, 4> output;
        EXPECT_TRUE(next_browser_view_messages(views, output, now, error)) << error;
        std::vector<std::string> result;
        for (auto& bytes : output) {
            if (!bytes.empty()) { result.push_back(std::move(bytes)); }
        }
        return result;
    }
    template <typename T>
    void receive(const T& message)
    {
        std::string bytes;
        if constexpr (std::is_same_v<T, ViewInterestMessage>) {
            ASSERT_TRUE(encode_view_interests({&message, 1}, {&bytes, 1}, error)) << error;
        } else {
            ASSERT_TRUE(encode_view_transfers({&message, 1}, {&bytes, 1}, error)) << error;
        }
        const std::string_view input = bytes;
        ASSERT_TRUE(receive_browser_view_messages(views, {&input, 1}, now, error)) << error;
    }
    ViewInterestMessage control(ViewInterestOp op)
    {
        const auto messages = drain();
        EXPECT_EQ(messages.size(), 1u);
        if (messages.size() != 1) { return {}; }
        const std::string_view bytes = messages[0];
        ViewInterestMessage result;
        EXPECT_TRUE(decode_view_interests({&bytes, 1}, {&result, 1}, error)) << error;
        EXPECT_EQ(result.op, op);
        return result;
    }
    ViewInterestMessage open()
    {
        EXPECT_EQ(advance(), Phase::loading) << lists.diagnostic;
        return accept_open();
    }
    ViewInterestMessage accept_open()
    {
        auto accepted = control(ViewInterestOp::open);
        EXPECT_EQ(accepted.key.kind, ViewKind::lists);
        EXPECT_EQ(accepted.lists, lists.pending);
        accepted.lists.clear();
        accepted.op = ViewInterestOp::accepted;
        accepted.source_sequence = 0;
        accepted.key.context = {7, ++subscription, 1};
        receive(accepted);
        return accepted;
    }
    void reply(const ViewInterestMessage& accepted, uint32_t total, bool repeated_member = false,
        std::span<const ObjectListSelection> selections = {})
    {
        ListViewSnapshot snapshot{accepted.key.context, view_scope(accepted)};
        if (selections.empty()) { selections = lists.pending; }
        for (const auto& selection : selections) {
            ObjectListPage page{selection, total};
            EXPECT_LE(selection.first, total);
            if (selection.first > total) { return; }
            for (uint32_t j = 0; j < std::min(selection.count, total - selection.first); ++j) {
                const auto index = selection.first + j;
                ObjectListRow row;
                row.cells[0] = "Entry " + std::to_string(index);
                if (selection.surface == ObjectListSurface::store_inventory) {
                    row.member = ObjectHandle{static_cast<ObjectID>(50000 + (repeated_member && j == 0 ? 0 : index)), ObjectType::item, 1};
                    row.cells[1] = "Name <" + std::to_string(index) + ">";
                    row.cells[2] = "resource";
                    row.cells[3] = "1";
                } else if (selection.surface == ObjectListSurface::encounter_spawns) {
                    row.cells[1] = "1.5";
                    row.cells[2] = "0";
                } else if (selection.surface == ObjectListSurface::item_properties) {
                    row.enabled_mask = 1;
                }
                page.rows.push_back(std::move(row));
            }
            snapshot.pages.push_back(std::move(page));
        }
        const ViewSnapshot input = snapshot;
        ViewSendState sender;
        ASSERT_TRUE(prepare_view_sends({&input, 1}, {&sender, 1}, now, error)) << error;
        receive(sender.begin);
        for (size_t steps = 0; sender.phase == ViewTransferPhase::active && steps < 1000; ++steps) {
            const auto messages = drain();
            ASSERT_EQ(messages.size(), 1u);
            const std::string_view bytes = messages[0];
            ViewTransferMessage pull, response;
            ViewTransferStatus status;
            ASSERT_TRUE(decode_view_transfers({&bytes, 1}, {&pull, 1}, error)) << error;
            ASSERT_TRUE(handle_view_requests({&sender, 1}, {&pull, 1}, {&response, 1}, {&status, 1}, now));
            if (response.op != ViewTransferOp::none) { receive(response); }
            ++now;
        }
        ASSERT_EQ(sender.phase, ViewTransferPhase::complete);
    }
    void acknowledge()
    {
        auto applied = control(ViewInterestOp::applied);
        receive(applied);
    }
    void next_batch()
    {
        acknowledge();
        ASSERT_EQ(advance(), Phase::loading) << lists.diagnostic;
        auto closed = control(ViewInterestOp::close);
        closed.op = ViewInterestOp::closed;
        receive(closed);
        ASSERT_EQ(advance(), Phase::loading) << lists.diagnostic;
        ASSERT_EQ(lists.request, 0u);
    }
};

TEST_F(ClientBrowserLists, CompleteSinglePagePublishesOnceBeforeAppliedAndSurvivesLocalSelection)
{
    const auto count = kernel::objects().object_count();
    begin();
    ASSERT_FALSE(HasFatalFailure());
    const auto loading = host.window("received.rows", 200, 0);
    ASSERT_TRUE(loading);
    EXPECT_TRUE(loading->external);
    EXPECT_NE(render_managed_list_window("received.rows", *loading, "No rows").find("Loading entries..."), std::string::npos);
    const auto accepted = open();
    reply(accepted, 2);
    ASSERT_FALSE(HasFatalFailure());
    EXPECT_TRUE(host.window("received.rows", 200, 0)->items.empty());
    ASSERT_EQ(advance(), Phase::installed) << lists.diagnostic;
    const auto window = host.window("received.rows", 200, 0);
    ASSERT_EQ(window->items.size(), 2u);
    EXPECT_EQ(window->title, "2 entries");
    EXPECT_NE(render_managed_list_window("received.rows", *window, "No rows").find("Name &lt;0&gt;"), std::string::npos);
    EXPECT_TRUE(lists.rows.empty());
    const auto publication = host.publication("received.rows");
    acknowledge();
    ASSERT_TRUE(host.push_activate("received.rows", 1));
    for (int i = 0; i < 8; ++i) {
        ++now;
        EXPECT_EQ(advance(), Phase::installed);
    }
    EXPECT_EQ(host.publication("received.rows"), publication);
    EXPECT_EQ(host.get_selected("received.rows")->index, 1);
    EXPECT_TRUE(views.outgoing.empty());
    EXPECT_EQ(kernel::objects().object_count(), count);
    EXPECT_FALSE(kernel::objects().valid(owners[0]));
}

TEST_F(ClientBrowserLists, ContiguousBatchesPreserveTheExistingVisiblePrefixPolicy)
{
    begin(0, 1024);
    reply(open(), 1700);
    ASSERT_EQ(advance(), Phase::loading) << lists.diagnostic;
    EXPECT_EQ(lists.rows.size(), 128u);
    EXPECT_TRUE(host.window("received.rows", 200, 0)->items.empty());
    next_batch();
    auto accepted = open();
    ASSERT_EQ(lists.pending.size(), 7u);
    EXPECT_EQ(lists.pending.front().first, 128u);
    EXPECT_EQ(lists.pending.back().first, 896u);
    reply(accepted, 1700);
    ASSERT_EQ(advance(), Phase::installed) << lists.diagnostic;
    const auto window = host.window("received.rows", 200, 0);
    ASSERT_EQ(window->items.size(), 1024u);
    EXPECT_EQ(window->items.back().cells[0], "Entry 1023");
    EXPECT_EQ(window->title, "Showing first 1024 of 1700 entries");
    acknowledge();
    EXPECT_EQ(advance(), Phase::installed);
    EXPECT_TRUE(views.outgoing.empty());
}

TEST_F(ClientBrowserLists, EmptyValueCollectionsKeepTheirOwnedEmptyMessage)
{
    begin(2);
    reply(open(), 0);
    ASSERT_EQ(advance(), Phase::installed) << lists.diagnostic;
    const auto window = host.window("received.rows", 200, 0);
    EXPECT_EQ(window->title, "No entries here.");
    EXPECT_NE(render_managed_list_window("received.rows", *window, "Native text").find("No entries here."), std::string::npos);
    EXPECT_EQ(render_managed_list_window("received.rows", *window, "Native text").find("Native text"), std::string::npos);
}

TEST_F(ClientBrowserLists, FinalShortPageAndAppliedPropertyAvailabilityRemainExact)
{
    begin(3, 65535);
    reply(open(), 273);
    ASSERT_EQ(advance(), Phase::loading);
    next_batch();
    const auto accepted = open();
    ASSERT_EQ(lists.pending.size(), 2u);
    EXPECT_EQ(lists.pending.back().count, 17u);
    reply(accepted, 273);
    ASSERT_EQ(advance(), Phase::installed) << lists.diagnostic;
    const auto window = host.window("received.rows", 200, 0);
    ASSERT_EQ(window->items.size(), 273u);
    EXPECT_EQ(window->items.back().key, "272");
    EXPECT_EQ(window->items.back().enabled_mask, 1);
    EXPECT_FALSE(host.push_activate("received.rows", 0, 1));
}

TEST_F(ClientBrowserLists, InvalidReplacementPreservesTheInstalledConsumer)
{
    begin();
    reply(open(), 1);
    ASSERT_EQ(advance(), Phase::installed);
    acknowledge();
    const auto old_request = lists.request;
    const auto old_publication = lists.publication;
    for (int failure = 0; failure < 8; ++failure) {
        auto target = lists.target;
        auto selection = lists.selection;
        if (failure == 0) { target.row_limit = 0; }
        if (failure == 1) { target.row_limit = 65536; }
        if (failure == 2) { target.list_id = "missing"; }
        if (failure == 3) { target.empty_text.clear(); }
        if (failure == 4) { target.empty_text = std::string(1, char(0xff)); }
        if (failure == 5) { target.surface = ObjectListSurface::sound_resources; }
        if (failure == 6) { ++selection.context.sequence; }
        if (failure == 7) { views.capabilities = 0; }
        EXPECT_FALSE(begin_browser_lists(session, views, viewport, presentation, host, {selection}, target,
            lists.language, "selected.caf.json", now, lists, error))
            << failure;
        EXPECT_EQ(lists.phase, Phase::installed);
        EXPECT_EQ(lists.request, old_request);
        EXPECT_EQ(host.publication("received.rows"), old_publication);
        EXPECT_TRUE(views.outgoing.empty());
    }
}

TEST_F(ClientBrowserLists, ChangedTotalsFailWithoutPartialRows)
{
    begin();
    reply(open(), 200);
    ASSERT_EQ(advance(), Phase::loading);
    next_batch();
    reply(open(), 201);
    EXPECT_EQ(advance(), Phase::failed) << lists.diagnostic;
    EXPECT_TRUE(lists.rows.empty());
    EXPECT_TRUE(host.externally_owned("received.rows"));
    EXPECT_TRUE(host.window("received.rows", 200, 0)->items.empty());
    EXPECT_NE(lists.diagnostic.find("total"), std::string::npos);
}

TEST_F(ClientBrowserLists, CrossPageDuplicateMembersRejectAtAtomicPublication)
{
    begin();
    reply(open(), 200);
    ASSERT_EQ(advance(), Phase::loading);
    next_batch();
    reply(open(), 200, true);
    EXPECT_EQ(advance(), Phase::failed) << lists.diagnostic;
    EXPECT_NE(lists.diagnostic.find("repeats key"), std::string::npos);
    EXPECT_TRUE(host.window("received.rows", 200, 0)->items.empty());
}

TEST_F(ClientBrowserLists, CancelDuringOpeningReleasesOnlyItsPublication)
{
    begin(1);
    EXPECT_EQ(advance(), Phase::loading);
    (void)control(ViewInterestOp::open);
    const auto request = lists.request;
    ASSERT_TRUE(cancel_browser_lists(session, views, host, now, lists, error)) << error;
    EXPECT_EQ(lists.phase, Phase::idle);
    EXPECT_FALSE(host.externally_owned("received.rows"));
    const auto row = std::ranges::find(views.rows, request, &BrowserView::request);
    ASSERT_NE(row, views.rows.end());
    EXPECT_TRUE(row->cancelled);
}

TEST_F(ClientBrowserLists, CapacityTimeoutDoesNotRetry)
{
    begin();
    views.outgoing.push_back("pending control");
    EXPECT_EQ(advance(), Phase::loading);
    EXPECT_EQ(lists.request, 0u);
    now += view_transfer_lease_ms;
    EXPECT_EQ(advance(), Phase::failed);
    EXPECT_TRUE(host.externally_owned("received.rows"));
    EXPECT_NE(host.window("received.rows", 200, 0)->title.find("timed out"), std::string::npos);
    const auto queued = views.outgoing.size();
    EXPECT_EQ(advance(), Phase::failed);
    EXPECT_EQ(views.outgoing.size(), queued);
}

TEST_F(ClientBrowserLists, ReceiptAndAppliedAcknowledgmentTimeoutsClearRows)
{
    for (bool installed : {false, true}) {
        begin();
        const auto accepted = open();
        if (installed) {
            reply(accepted, 2);
            ASSERT_EQ(advance(), Phase::installed);
            (void)control(ViewInterestOp::applied);
        }
        now += view_transfer_lease_ms;
        EXPECT_EQ(advance(), Phase::failed) << lists.diagnostic;
        EXPECT_TRUE(host.window("received.rows", 200, 0)->items.empty());
        EXPECT_NE(lists.diagnostic.find("timed out"), std::string::npos);
        auto closed = control(ViewInterestOp::close);
        EXPECT_EQ(closed.request, accepted.request);
        closed.op = ViewInterestOp::closed;
        receive(closed);
        ASSERT_TRUE(cancel_browser_lists(session, views, host, now, lists, error)) << error;
    }
}

TEST_F(ClientBrowserLists, IntermediateCloseCapacityWaitAlsoExpires)
{
    begin();
    reply(open(), 200);
    ASSERT_EQ(advance(), Phase::loading);
    acknowledge();
    views.outgoing.push_back("pending control");
    EXPECT_EQ(advance(), Phase::loading);
    now += view_transfer_lease_ms;
    EXPECT_EQ(advance(), Phase::failed) << lists.diagnostic;
    EXPECT_NE(lists.diagnostic.find("timed out"), std::string::npos);
    EXPECT_TRUE(lists.rows.empty());
    EXPECT_TRUE(host.window("received.rows", 200, 0)->items.empty());
}

TEST_F(ClientBrowserLists, RejectedAndResynchronizedInterestsKeepOwnedDiagnostics)
{
    for (auto op : {ViewInterestOp::rejected, ViewInterestOp::resync}) {
        begin();
        auto rejected = open();
        if (op == ViewInterestOp::resync) {
            reply(rejected, 2);
            ASSERT_EQ(advance(), Phase::installed);
            acknowledge();
        }
        rejected.op = op;
        rejected.status = ViewInterestStatus::stale;
        receive(rejected);
        ASSERT_FALSE(HasFatalFailure());
        EXPECT_EQ(advance(), Phase::failed) << lists.diagnostic;
        EXPECT_NE(lists.diagnostic.find("View requires reopening"), std::string::npos);
        EXPECT_TRUE(host.externally_owned("received.rows"));
        EXPECT_TRUE(host.window("received.rows", 200, 0)->items.empty());
        EXPECT_TRUE(views.outgoing.empty());
        ASSERT_TRUE(cancel_browser_lists(session, views, host, now, lists, error)) << error;
    }
}

TEST_F(ClientBrowserLists, InstalledEncounterCancellationRestoresNativeCallbacks)
{
    ASSERT_TRUE(host.set_callback("received.rows", UiListEventType::activate, "native.activate"));
    begin(1);
    const auto accepted = open();
    reply(accepted, 2);
    ASSERT_EQ(advance(), Phase::installed) << lists.diagnostic;
    acknowledge();
    const auto window = host.window("received.rows", 200, 0);
    ASSERT_EQ(window->items.size(), 2u);
    EXPECT_EQ(window->items[0].cell_count, 3);
    EXPECT_EQ(window->items[0].cells[1], "1.5");
    EXPECT_EQ(window->items[0].cells[2], "0");
    EXPECT_TRUE(host.callback("received.rows", UiListEventType::activate).empty());
    ASSERT_TRUE(cancel_browser_lists(session, views, host, now, lists, error)) << error;
    EXPECT_FALSE(host.externally_owned("received.rows"));
    EXPECT_EQ(host.callback("received.rows", UiListEventType::activate), "native.activate");
    EXPECT_EQ(control(ViewInterestOp::close).request, accepted.request);
}

TEST_F(ClientBrowserLists, FullControlQueueFailsCleanupWithNoStaleRows)
{
    begin();
    reply(open(), 2);
    ASSERT_EQ(advance(), Phase::installed);
    acknowledge();
    views.outgoing.resize(views.rows.size(), "pending control");
    EXPECT_EQ(advance("other.caf.json"), Phase::reset_required);
    EXPECT_TRUE(host.window("received.rows", 200, 0)->items.empty());
    EXPECT_NE(lists.diagnostic.find("queue is full"), std::string::npos);
    EXPECT_EQ(views.outgoing.size(), views.rows.size());
    EXPECT_FALSE(cancel_browser_lists(session, views, host, now, lists, error));
}

TEST_F(ClientBrowserLists, AccumulatedCapacityRejectsWithoutPartialPublication)
{
    begin(3, 65535);
    for (size_t batch = 0; batch < 40; ++batch) {
        reply(open(), 65535);
        ASSERT_FALSE(HasFatalFailure());
        const auto phase = advance();
        ASSERT_TRUE(phase == Phase::loading || phase == Phase::failed) << lists.diagnostic;
        EXPECT_TRUE(host.window("received.rows", 200, 0)->items.empty());
        if (phase == Phase::failed) { break; }
        next_batch();
        ASSERT_FALSE(HasFatalFailure());
    }
    EXPECT_EQ(lists.phase, Phase::failed);
    EXPECT_NE(lists.diagnostic.find("storage exceeds"), std::string::npos);
    EXPECT_TRUE(lists.rows.empty());
    EXPECT_EQ(lists.bytes, 0u);
}

class ClientBrowserListsInvalidation : public ClientBrowserLists, public ::testing::WithParamInterface<int> { };
TEST_P(ClientBrowserListsInvalidation, ClearsStaleRowsAndPreservesNewerOwners)
{
    begin();
    reply(open(), 1);
    ASSERT_EQ(advance(), Phase::installed);
    acknowledge();
    const auto mode = GetParam();
    std::string_view resource = {};
    if (mode == 0) { session.phase = BrowserPhase::failed; }
    if (mode == 1) { ++presentation.context.sequence; }
    if (mode == 2) { ASSERT_TRUE(viewport.set_area_object_selection(owners[1])); }
    if (mode == 3) { resource = "another.caf.json"; }
    if (mode == 4) {
        host.reset();
        ASSERT_TRUE(host.create("received.rows", {}));
    }
    if (mode >= 5) {
        if (mode == 7) {
            const std::string_view id = "received.rows";
            host.release_lists({&id, 1});
            ASSERT_TRUE(host.destroy(id));
            ASSERT_TRUE(host.create(std::string{id}, {}));
        }
        const std::array<UiListItem, 1> rows{{{.key = "new", .cells = {"New owner"}}}};
        const UiListPublication publication{"received.rows", "New publisher", rows};
        ASSERT_TRUE(host.publish_lists({&publication, 1}, error));
        if (mode == 7) { ASSERT_TRUE(host.publish_lists({&publication, 1}, error)); }
    }
    if (mode == 6) {
        session.directory = "reconnected";
        views.rows[4] = {.phase = BrowserViewPhase::live, .kind = ViewKind::module, .request = lists.request};
    }
    const auto new_publication = host.publication("received.rows");
    EXPECT_EQ(advance(resource), Phase::failed) << lists.diagnostic;
    const auto window = host.window("received.rows", 200, 0);
    if (mode >= 5) {
        ASSERT_EQ(window->items.size(), 1u);
        EXPECT_EQ(window->items[0].cells[0], "New owner");
        EXPECT_EQ(host.publication("received.rows"), new_publication);
    } else {
        EXPECT_TRUE(window->items.empty());
    }
    if (mode == 6) {
        EXPECT_TRUE(views.outgoing.empty());
        EXPECT_EQ(views.rows[4].kind, ViewKind::module);
        EXPECT_EQ(views.rows[4].phase, BrowserViewPhase::live);
    }
    ASSERT_TRUE(cancel_browser_lists(session, views, host, now, lists, error)) << error;
    if (mode >= 5) { EXPECT_EQ(host.publication("received.rows"), new_publication); }
}
INSTANTIATE_TEST_SUITE_P(Sources, ClientBrowserListsInvalidation, ::testing::Range(0, 8));

class ClientWorkbenchLists : public ClientBrowserLists {
protected:
    WorkspaceState workspace;
    ObjectWorkbenchViewState workbench;
    ToolsetBackend backend;
    std::vector<WorkbenchListBinding> bindings;

    void SetUp() override
    {
        ClientBrowserLists::SetUp();
        kernel::runtime().add_module_path("stdlib/toolset");
        ASSERT_TRUE(load_workbench_list_bindings(kernel::runtime(), "toolset.ui", bindings, error)) << error;
        ASSERT_EQ(bindings.size(), owners.size());
        for (const auto& binding : bindings) {
            ASSERT_TRUE(host.create(binding.target.list_id, {}));
        }
        workspace.read_only = true;
        workspace.open_area_tab("selected.caf.json", "Selected");
    }
    void surface(ObjectWorkbenchSurface selected)
    {
        ObjectWorkbenchSurfaceClick click{selected};
        ASSERT_TRUE(apply_object_workbench_surface_click(click, workbench, nullptr, backend));
        ASSERT_EQ(workbench.object_workbench_surface, selected);
    }
    void show(size_t family)
    {
        const ObjectInspection details{{owners[family]}, {{"Server", "Name", "Received owner"}}};
        ASSERT_TRUE(publish_object_workbench_inspections({&details, 1}, "Remote owner", workbench, workspace, error)) << error;
        surface(bindings[family].surface);
    }
    bool enter()
    {
        return begin_browser_workbench_lists(session, views, viewport, presentation, host, workbench, workspace,
            bindings, now, lists, error);
    }
    Phase tick()
    {
        return advance_browser_workbench_lists(session, views, viewport, presentation, host, workbench, workspace,
            bindings, now, lists);
    }
    ViewInterestMessage open_section()
    {
        EXPECT_EQ(tick(), Phase::loading) << lists.diagnostic;
        return accept_open();
    }
    void closed()
    {
        auto message = control(ViewInterestOp::close);
        message.op = ViewInterestOp::closed;
        receive(message);
    }
};

class ClientNestedLists : public ClientWorkbenchLists, public ::testing::WithParamInterface<bool> {
protected:
    const ObjectHandle nested{ObjectID{700}, ObjectType::item, 1};
    void SetUp() override
    {
        owners[3].type = ObjectType::creature;
        ClientWorkbenchLists::SetUp();
        WorkspaceInventoryPage page{7, {owners[3], 0}, 1, 10, 6};
        if (GetParam()) {
            page.equipment[0] = nested;
        } else {
            page.items.push_back({nested, 97, 0, 0, 1, 1});
        }
        const ViewContext context{7, 2, 1};
        const InventoryPageSnapshot snapshot{context, area, {page}};
        ASSERT_TRUE(validate_inventory_views({&snapshot, 1}, error)) << error;
        views.rows[14] = {.phase = BrowserViewPhase::live, .kind = ViewKind::inventory_pages, .request = 2, .parent = 1, .requested_scope = area, .inventory_selections = {page.selection}, .accepted = {ViewInterestOp::accepted, {ViewKind::inventory_pages, context}, 2, area}, .snapshot = snapshot};
        session.sequence = views.last_request = views.last_subscription = subscription = 2;
        ASSERT_TRUE(viewport.set_area_object_selection(owners[3]));
        const ObjectInspection details{{nested}, {{"Server", "Name", "Remote Item"}}};
        ASSERT_TRUE(publish_object_workbench_inspections({&details, 1}, "Remote Item", workbench, workspace, error));
        surface(ObjectWorkbenchSurface::item_properties);
    }
    bool enter_page()
    {
        return begin_browser_workbench_lists(session, views, viewport, presentation, host, workbench, workspace,
            bindings, now, lists, error, 2);
    }
};

TEST_P(ClientNestedLists, CompletePagesUseOnlySelectedItemAndRetainParentSelection)
{
    const auto count = kernel::objects().object_count();
    ASSERT_TRUE(enter_page()) << error;
    EXPECT_EQ(lists.object, nested);
    EXPECT_EQ(lists.selection.object, owners[3]);
    EXPECT_EQ(viewport.active_object(), owners[3]);
    reply(open_section(), 130);
    ASSERT_EQ(tick(), Phase::loading) << lists.diagnostic;
    ASSERT_EQ(lists.rows.size(), 128u);
    EXPECT_TRUE(host.window(lists.target.list_id, 200, 0)->items.empty());
    next_batch();
    reply(open_section(), 130);
    ASSERT_EQ(tick(), Phase::installed) << lists.diagnostic;
    acknowledge();
    const auto window = host.window(lists.target.list_id, 10000, 0);
    ASSERT_EQ(window->items.size(), 130u);
    EXPECT_EQ(window->items.back().cells[0], "Entry 129");
    EXPECT_EQ(lists.pending[0].owner, nested);
    EXPECT_EQ(lists.pending[0].first, 128u);
    EXPECT_EQ(views.rows[4].inventory_request, 2u);
    EXPECT_EQ(kernel::objects().object_count(), count);
    const auto publication = host.publication(lists.target.list_id);
    for (int i = 0; i < 20; ++i) {
        EXPECT_EQ(tick(), Phase::installed);
    }
    EXPECT_EQ(host.publication(lists.target.list_id), publication);
    EXPECT_TRUE(views.outgoing.empty());
    surface(ObjectWorkbenchSurface::details);
    EXPECT_EQ(tick(), Phase::idle);
    EXPECT_EQ(views.rows[14].phase, BrowserViewPhase::live);
    EXPECT_EQ(viewport.active_object(), owners[3]);
}

TEST_P(ClientNestedLists, ForeignAndStalePageRejectBeforeReplacingTheConsumer)
{
    ASSERT_TRUE(enter_page()) << error;
    reply(open_section(), 1);
    ASSERT_EQ(tick(), Phase::installed);
    acknowledge();
    const auto publication = host.publication(lists.target.list_id);
    auto& page = std::get<InventoryPageSnapshot>(views.rows[14].snapshot).pages[0];
    const auto saved = page;
    page.items.clear();
    page.equipment = {};
    EXPECT_FALSE(enter_page());
    EXPECT_EQ(lists.phase, Phase::installed);
    EXPECT_EQ(host.publication(lists.target.list_id), publication);
    EXPECT_TRUE(views.outgoing.empty());
    page = saved;
    ++views.rows[14].accepted.key.context.sequence;
    EXPECT_FALSE(enter_page());
    EXPECT_EQ(host.publication(lists.target.list_id), publication);
}

TEST_P(ClientNestedLists, ParentInvalidationClearsRowsWithoutRetry)
{
    ASSERT_TRUE(enter_page()) << error;
    reply(open_section(), 1);
    ASSERT_EQ(tick(), Phase::installed);
    acknowledge();
    views.rows[14].phase = BrowserViewPhase::invalid;
    EXPECT_EQ(tick(), Phase::failed);
    EXPECT_TRUE(host.window(lists.target.list_id, 200, 0)->items.empty());
    EXPECT_FALSE(lists.diagnostic.empty());
    const auto sequence = session.sequence;
    for (int i = 0; i < 20; ++i) {
        EXPECT_EQ(tick(), Phase::failed);
    }
    EXPECT_EQ(session.sequence, sequence);
}

TEST_P(ClientNestedLists, LowLevelSelectionAndInstallationRecheckMembership)
{
    const ObjectListSelection foreign{{ObjectID{701}, ObjectType::item, 1}, ObjectListSurface::item_properties};
    uint64_t request = 0;
    EXPECT_FALSE(open_browser_lists(session, views, 2, {&foreign, 1}, now, request, error));
    EXPECT_TRUE(views.outgoing.empty());
    ASSERT_TRUE(enter_page()) << error;
    reply(open_section(), 1);
    auto& page = std::get<InventoryPageSnapshot>(views.rows[14].snapshot).pages[0];
    page.items.clear();
    page.equipment = {};
    EXPECT_EQ(tick(), Phase::failed);
    EXPECT_TRUE(host.window(lists.target.list_id, 200, 0)->items.empty());
    EXPECT_EQ(views.rows[14].phase, BrowserViewPhase::live);
}
INSTANTIATE_TEST_SUITE_P(SelectedPage, ClientNestedLists, ::testing::Bool());

TEST_F(ClientWorkbenchLists, InstalledSectionsDriveExistingListsAndReleaseOnNavigation)
{
    const auto object_count = kernel::objects().object_count();
    for (size_t family = 0; family < owners.size(); ++family) {
        show(family);
        ASSERT_FALSE(HasFatalFailure());
        EXPECT_EQ(tick(), Phase::idle); // Navigation alone cannot open a document/interest.
        EXPECT_TRUE(views.outgoing.empty());
        workbench.toolset_language = LanguageID::french;
        ASSERT_TRUE(enter()) << error;
        const auto accepted = open_section();
        ASSERT_EQ(lists.pending.size(), 1u);
        EXPECT_EQ(lists.pending.front().owner, owners[family]);
        EXPECT_EQ(lists.pending.front().surface, bindings[family].target.surface);
        EXPECT_EQ(lists.pending.front().language, LanguageID::french);
        reply(accepted, 0);
        ASSERT_EQ(tick(), Phase::installed) << lists.diagnostic;
        acknowledge();
        const auto id = bindings[family].target.list_id;
        EXPECT_TRUE(host.externally_owned(id));
        EXPECT_EQ(host.window(id, 200, 0)->title, bindings[family].target.empty_text);
        EXPECT_NE(render_managed_list_window(id, *host.window(id, 200, 0), "Native fallback").find(bindings[family].target.empty_text), std::string::npos);
        const auto publication = host.publication(id);
        EXPECT_EQ(host.rows(id).size(), host.window(id, 200, 0)->items.size());
        EXPECT_EQ(host.window(id, 200, 0)->generation, host.generation());
        EXPECT_EQ(host.window(id, 200, 0)->publication, publication);
        if (family == 1 || family == 2) {
            const auto current = [&] { return current_browser_list_edits(session, views, host, workbench, workspace, lists, publication); };
            ASSERT_TRUE(current());
            EXPECT_FALSE(current_browser_list_edits(session, views, host, workbench, workspace, lists, publication + 1));
            ++session.generation;
            EXPECT_FALSE(current());
            --session.generation;
            surface(ObjectWorkbenchSurface::details);
            EXPECT_FALSE(current());
            surface(bindings[family].surface);
            const auto request = std::ranges::find(views.rows, lists.request, &BrowserView::request);
            ASSERT_NE(request, views.rows.end());
            request->phase = BrowserViewPhase::invalid;
            EXPECT_FALSE(current());
            request->phase = BrowserViewPhase::live;
            ++request->accepted.key.context.sequence;
            EXPECT_FALSE(current());
            --request->accepted.key.context.sequence;
            EXPECT_TRUE(current());
        }
        for (int frame = 0; frame < 4; ++frame) {
            EXPECT_EQ(tick(), Phase::installed);
        }
        EXPECT_EQ(host.publication(id), publication);
        surface(ObjectWorkbenchSurface::details);
        EXPECT_EQ(tick(), Phase::idle);
        EXPECT_FALSE(host.externally_owned(id));
        EXPECT_TRUE(host.window(id, 200, 0)->items.empty());
        closed();
    }
    EXPECT_EQ(kernel::objects().object_count(), object_count);
    EXPECT_EQ(workspace.undo_count(), 0u);
}

TEST_F(ClientWorkbenchLists, AlternateUiPolicyControlsWidgetPrefixAndEmptyText)
{
    show(2);
    bindings[2].target = {ObjectListSurface::sound_resources, "received.rows", "Custom empty text", 3};
    ASSERT_TRUE(enter()) << error;
    const auto accepted = open_section();
    ASSERT_EQ(lists.pending.front().count, 3u);
    reply(accepted, 9);
    ASSERT_EQ(tick(), Phase::installed) << lists.diagnostic;
    acknowledge();
    const auto window = host.window("received.rows", 200, 0);
    EXPECT_EQ(window->items.size(), 3u);
    EXPECT_EQ(window->title, "Showing first 3 of 9 entries");
    EXPECT_FALSE(host.externally_owned("data.sound.resources"));
    bindings[2].target.row_limit = 4;
    EXPECT_EQ(tick(), Phase::idle);
    EXPECT_FALSE(host.externally_owned("received.rows"));
    closed();
    EXPECT_EQ(tick(), Phase::idle);
    EXPECT_TRUE(views.outgoing.empty());
}

TEST_F(ClientWorkbenchLists, LeavingBeforeAcceptanceCannotPublishIntoNativeReplacement)
{
    show(0);
    ASSERT_TRUE(enter()) << error;
    ASSERT_EQ(tick(), Phase::loading);
    auto accepted = control(ViewInterestOp::open);
    surface(ObjectWorkbenchSurface::details);
    EXPECT_EQ(tick(), Phase::idle);
    const auto id = bindings[0].target.list_id;
    ASSERT_TRUE(host.set_items(id, {{.key = "local", .cells = {"Native replacement"}}}));
    accepted.lists.clear();
    accepted.source_sequence = 0;
    accepted.op = ViewInterestOp::accepted;
    accepted.key.context = {7, ++subscription, 1};
    receive(accepted);
    closed();
    EXPECT_EQ(tick(), Phase::idle);
    EXPECT_EQ(host.window(id, 200, 0)->items.front().cells[0], "Native replacement");
    EXPECT_FALSE(host.externally_owned(id));
}

TEST_F(ClientWorkbenchLists, InvalidEntryPreservesTheCurrentConsumerAndFailedFramesNeverReopen)
{
    show(1);
    ASSERT_TRUE(enter()) << error;
    const auto accepted = open_section();
    reply(accepted, 2);
    ASSERT_EQ(tick(), Phase::installed);
    acknowledge();
    const auto publication = lists.publication;
    const auto request = lists.request;
    const auto valid = bindings;
    bindings[1].target.row_limit = 0;
    EXPECT_FALSE(enter());
    EXPECT_EQ(lists.request, request);
    EXPECT_EQ(lists.publication, publication);
    bindings = valid;
    workbench.object_details.external = false;
    EXPECT_FALSE(enter());
    EXPECT_EQ(lists.request, request);
    workbench.object_details.external = true;
    auto resync = accepted;
    resync.op = ViewInterestOp::resync;
    resync.status = ViewInterestStatus::stale;
    receive(resync);
    ASSERT_EQ(tick(), Phase::failed);
    const auto failure = lists.publication;
    for (int frame = 0; frame < 4; ++frame) {
        EXPECT_EQ(tick(), Phase::failed);
    }
    EXPECT_EQ(lists.publication, failure);
    EXPECT_TRUE(views.outgoing.empty());
    surface(ObjectWorkbenchSurface::details);
    EXPECT_EQ(tick(), Phase::idle);
    EXPECT_FALSE(host.externally_owned(valid[1].target.list_id));
}

class ClientWorkbenchListsReplacement : public ClientWorkbenchLists, public ::testing::WithParamInterface<int> { };
TEST_P(ClientWorkbenchListsReplacement, ChangedRootFactsCancelWithoutOpeningAnotherInterest)
{
    show(0);
    ASSERT_TRUE(enter()) << error;
    reply(open_section(), 2);
    ASSERT_EQ(tick(), Phase::installed);
    acknowledge();
    const auto id = lists.target.list_id;
    const auto mode = GetParam();
    if (mode == 0) { show(1); }
    if (mode == 1) { workspace.open_area_tab("other.caf.json", "Other"); }
    if (mode == 2) { workspace.open_tab("other", "Other"); }
    if (mode == 3) { workspace.read_only = false; }
    if (mode == 4) { workbench.object_details.external = false; }
    if (mode == 5) { workbench.toolset_language = LanguageID::german; }
    if (mode == 6) { bindings.clear(); }
    EXPECT_EQ(tick(), Phase::idle) << lists.diagnostic;
    EXPECT_FALSE(host.externally_owned(id));
    EXPECT_TRUE(host.window(id, 200, 0)->items.empty());
    closed();
    EXPECT_EQ(tick(), Phase::idle);
    EXPECT_TRUE(views.outgoing.empty());
}
INSTANTIATE_TEST_SUITE_P(Roots, ClientWorkbenchListsReplacement, ::testing::Range(0, 7));

class ClientStoreMembers : public ClientBrowserLists {
protected:
    std::vector<ObjectListSelection> member_pages;

    void display(uint32_t total = 156)
    {
        begin();
        reply(open(), total);
        const auto phase = advance();
        if (phase == Phase::loading) {
            next_batch();
            reply(open(), total);
            ASSERT_EQ(advance(), Phase::installed) << lists.diagnostic;
        } else {
            ASSERT_EQ(phase, Phase::installed) << lists.diagnostic;
        }
        acknowledge();
        ASSERT_EQ(advance(), Phase::installed);
    }

    void choose(uint32_t index)
    {
        ASSERT_TRUE(host.push_activate("received.rows", static_cast<int>(index)));
        const auto selection = host.get_selected("received.rows");
        ASSERT_TRUE(selection);
        ASSERT_TRUE(begin_browser_list_member(session, views, host, *selection, now, lists, error)) << error;
    }

    ViewInterestMessage member_open()
    {
        EXPECT_EQ(advance(), Phase::installed) << lists.diagnostic;
        auto accepted = control(ViewInterestOp::open);
        member_pages = accepted.lists;
        EXPECT_EQ(member_pages.size(), 1u);
        if (!member_pages.empty()) {
            EXPECT_EQ(member_pages[0].count, 1u);
            EXPECT_EQ(member_pages[0].owner, owners[0]);
        }
        accepted.lists.clear();
        accepted.op = ViewInterestOp::accepted;
        accepted.source_sequence = 0;
        accepted.key.context = {7, ++subscription, 1};
        receive(accepted);
        return accepted;
    }

    std::vector<ViewInterestMessage> finish_controls()
    {
        std::vector<ViewInterestMessage> result;
        for (const auto& bytes : drain()) {
            ViewInterestMessage message;
            const std::string_view input = bytes;
            EXPECT_TRUE(decode_view_interests({&input, 1}, {&message, 1}, error)) << error;
            result.push_back(message);
            EXPECT_TRUE(message.op == ViewInterestOp::close || message.op == ViewInterestOp::applied);
            if (message.op == ViewInterestOp::close) { message.op = ViewInterestOp::closed; }
            receive(message);
        }
        return result;
    }
};

class ClientStoreMemberPositions : public ClientStoreMembers, public ::testing::WithParamInterface<uint32_t> { };
TEST_P(ClientStoreMemberPositions, ReacquiresOneRowWithoutRepublishingAndWaitsForInstallation)
{
    ASSERT_NO_FATAL_FAILURE(display());
    const auto original_request = lists.request;
    const auto publication = host.publication("received.rows");
    const auto* rows = host.window("received.rows", 200, 0)->items.data();
    const auto objects = kernel::objects().object_count();
    ASSERT_NO_FATAL_FAILURE(choose(GetParam()));
    EXPECT_TRUE(views.outgoing.empty());
    const auto accepted = member_open();
    ASSERT_EQ(member_pages.size(), 1u);
    EXPECT_EQ(member_pages[0].first, GetParam());
    EXPECT_EQ(lists.member.phase, Phase::loading);
    const ObjectHandle expected{ObjectID{50000 + GetParam()}, ObjectType::item, 1};
    const ObjectListSelection properties{expected, ObjectListSurface::item_properties};
    uint64_t child = 0;
    EXPECT_FALSE(open_browser_lists(session, views, accepted.request, {&properties, 1}, now, child, error));
    reply(accepted, 156, false, member_pages);
    ASSERT_EQ(advance(), Phase::installed) << lists.diagnostic;
    EXPECT_EQ(lists.member.phase, Phase::loading); // Receipt alone cannot admit inspection.
    EXPECT_FALSE(open_browser_lists(session, views, accepted.request, {&properties, 1}, now, child, error));
    const auto controls = finish_controls();
    ASSERT_EQ(controls.size(), 2u);
    EXPECT_EQ(std::ranges::count(controls, ViewInterestOp::applied, &ViewInterestMessage::op), 1);
    EXPECT_TRUE(std::ranges::any_of(controls, [&](const auto& row) { return row.request == original_request && row.op == ViewInterestOp::close; }));
    ASSERT_EQ(advance(), Phase::installed);
    EXPECT_EQ(lists.member.phase, Phase::installed) << lists.member.diagnostic;
    EXPECT_EQ(lists.member.item, expected);
    EXPECT_EQ(lists.request, accepted.request);
    EXPECT_EQ(host.publication("received.rows"), publication);
    EXPECT_EQ(host.window("received.rows", 200, 0)->items.data(), rows);
    EXPECT_EQ(host.get_selected("received.rows")->index, static_cast<int>(GetParam()));
    for (int i = 0; i < 3; ++i) {
        ASSERT_TRUE(begin_browser_list_member(session, views, host, *host.get_selected("received.rows"), ++now, lists, error));
        EXPECT_EQ(advance(), Phase::installed);
        EXPECT_TRUE(views.outgoing.empty());
    }
    EXPECT_EQ(kernel::objects().object_count(), objects);
    EXPECT_TRUE(open_browser_lists(session, views, lists.request, {&properties, 1}, now, child, error)) << error;
}
INSTANTIATE_TEST_SUITE_P(Rows, ClientStoreMemberPositions, ::testing::Values(0u, 127u, 128u, 155u));

TEST_F(ClientStoreMembers, SingleRowListAndExplicitReplacementUseTheSamePath)
{
    ASSERT_NO_FATAL_FAILURE(display(1));
    ASSERT_NO_FATAL_FAILURE(choose(0));
    auto accepted = member_open();
    reply(accepted, 1, false, member_pages);
    ASSERT_EQ(advance(), Phase::installed);
    finish_controls();
    ASSERT_EQ(advance(), Phase::installed);
    EXPECT_EQ(lists.member.phase, Phase::installed);
    ASSERT_TRUE(cancel_browser_lists(session, views, host, now, lists, error));
    finish_controls();
    EXPECT_FALSE(host.externally_owned("received.rows"));
    ASSERT_NO_FATAL_FAILURE(display(3));
    ASSERT_NO_FATAL_FAILURE(choose(0));
    accepted = member_open();
    const auto first = accepted.request;
    ASSERT_NO_FATAL_FAILURE(choose(2)); // Cancels pending selection before starting another.
    const auto closed = finish_controls();
    ASSERT_EQ(closed.size(), 1u);
    EXPECT_EQ(closed[0].request, first);
    accepted = member_open();
    EXPECT_EQ(member_pages[0].first, 2u);
    reply(accepted, 3, false, member_pages);
    ASSERT_EQ(advance(), Phase::installed);
    finish_controls();
    ASSERT_EQ(advance(), Phase::installed);
    EXPECT_EQ(lists.member.item, (ObjectHandle{ObjectID{50002}, ObjectType::item, 1}));
}

TEST_F(ClientStoreMembers, InvalidSelectionsPreserveTheInstalledDisplayAndDemand)
{
    ASSERT_NO_FATAL_FAILURE(display(3));
    ASSERT_NO_FATAL_FAILURE(choose(1));
    const auto good = *host.get_selected("received.rows");
    const auto publication = lists.publication;
    for (int mode = 0; mode < 4; ++mode) {
        auto bad = good;
        if (mode == 0) { bad.index = -1; }
        if (mode == 1) { bad.index = 3; }
        if (mode == 2) { bad.key = "another row"; }
        if (mode == 3) { bad.list_id = "another list"; }
        EXPECT_FALSE(begin_browser_list_member(session, views, host, bad, now, lists, error));
        EXPECT_EQ(lists.member.selection.key, good.key);
        EXPECT_EQ(lists.member.selection.index, good.index);
        EXPECT_EQ(lists.publication, publication);
        EXPECT_TRUE(views.outgoing.empty());
    }
    views.capabilities = 0;
    EXPECT_FALSE(begin_browser_list_member(session, views, host, good, now, lists, error));
    EXPECT_EQ(lists.phase, Phase::installed);
    views.capabilities = read_list_views;
    session.phase = BrowserPhase::failed;
    EXPECT_FALSE(begin_browser_list_member(session, views, host, good, now, lists, error));
    EXPECT_TRUE(views.outgoing.empty());
}

class ClientStoreMemberReplies : public ClientStoreMembers, public ::testing::WithParamInterface<int> { };
TEST_P(ClientStoreMemberReplies, RejectsWrongMemberTotalOrMissingRowWithoutLosingTheList)
{
    ASSERT_NO_FATAL_FAILURE(display(3));
    const auto request = lists.request;
    const auto publication = lists.publication;
    ASSERT_NO_FATAL_FAILURE(choose(1));
    const auto accepted = member_open();
    reply(accepted, GetParam() == 1 ? 4 : GetParam() == 2 ? 1
                                                          : 3,
        GetParam() == 0, member_pages);
    ASSERT_EQ(advance(), Phase::installed) << lists.diagnostic;
    EXPECT_EQ(lists.member.phase, Phase::failed);
    EXPECT_NE(lists.member.diagnostic.find("displayed Item or total"), std::string::npos);
    EXPECT_EQ(lists.request, request);
    EXPECT_EQ(lists.publication, publication);
    EXPECT_EQ(host.window("received.rows", 200, 0)->items.size(), 3u);
    const auto controls = finish_controls();
    ASSERT_EQ(controls.size(), 1u);
    EXPECT_EQ(controls[0].op, ViewInterestOp::close);
    EXPECT_EQ(controls[0].request, accepted.request);
    for (int i = 0; i < 3; ++i) {
        EXPECT_EQ(advance(), Phase::installed);
        EXPECT_TRUE(views.outgoing.empty());
    }
    ASSERT_NO_FATAL_FAILURE(choose(1)); // Explicit retry is allowed after failure.
    EXPECT_EQ(lists.member.phase, Phase::loading);
}
INSTANTIATE_TEST_SUITE_P(Reply, ClientStoreMemberReplies, ::testing::Range(0, 3));

class ClientStoreMemberSelectionChanges : public ClientStoreMembers, public ::testing::WithParamInterface<int> { };
TEST_P(ClientStoreMemberSelectionChanges, ChangingSelectionDuringAcquisitionNeverHandsOffTheOldItem)
{
    ASSERT_NO_FATAL_FAILURE(display(3));
    ASSERT_NO_FATAL_FAILURE(choose(1));
    ViewInterestMessage accepted;
    if (GetParam() >= 1) { accepted = member_open(); }
    if (GetParam() >= 2) { reply(accepted, 3, false, member_pages); }
    if (GetParam() >= 3) {
        ASSERT_EQ(advance(), Phase::installed);
        finish_controls();
    }
    ASSERT_TRUE(host.push_activate("received.rows", 2));
    ASSERT_EQ(advance(), Phase::installed);
    EXPECT_EQ(lists.member.phase, Phase::failed);
    EXPECT_NE(lists.member.diagnostic.find("changed before inspection"), std::string::npos);
    EXPECT_EQ(host.window("received.rows", 200, 0)->items.size(), 3u);
    EXPECT_EQ(host.get_selected("received.rows")->index, 2);
    finish_controls();
    EXPECT_EQ(advance(), Phase::installed);
    EXPECT_TRUE(views.outgoing.empty());
}
INSTANTIATE_TEST_SUITE_P(Stage, ClientStoreMemberSelectionChanges, ::testing::Range(0, 4));

TEST_F(ClientStoreMembers, PendingTimeoutRetainsDisplayAndCancellationClosesBothOwnedRequests)
{
    ASSERT_NO_FATAL_FAILURE(display(3));
    ASSERT_NO_FATAL_FAILURE(choose(1));
    const auto accepted = member_open();
    now += view_transfer_lease_ms;
    ASSERT_EQ(advance(), Phase::installed);
    EXPECT_EQ(lists.member.phase, Phase::failed);
    EXPECT_NE(lists.member.diagnostic.find("timed out"), std::string::npos);
    EXPECT_EQ(host.window("received.rows", 200, 0)->items.size(), 3u);
    finish_controls();
    ASSERT_NO_FATAL_FAILURE(choose(1));
    const auto retry = member_open();
    const auto original = lists.request;
    ASSERT_TRUE(cancel_browser_lists(session, views, host, now, lists, error)) << error;
    const auto controls = finish_controls();
    ASSERT_EQ(controls.size(), 2u);
    EXPECT_TRUE(std::ranges::any_of(controls, [&](const auto& row) { return row.request == original; }));
    EXPECT_TRUE(std::ranges::any_of(controls, [&](const auto& row) { return row.request == retry.request; }));
    EXPECT_NE(accepted.request, retry.request);
    EXPECT_EQ(lists.phase, Phase::idle);
    EXPECT_EQ(lists.member.phase, Phase::idle);
    EXPECT_FALSE(host.externally_owned("received.rows"));
}

TEST_F(ClientStoreMembers, PublisherReplacementAndAreaLossCannotLeaveAnAdmittedMember)
{
    for (const bool replace_host : {true, false}) {
        ASSERT_NO_FATAL_FAILURE(display(3));
        ASSERT_NO_FATAL_FAILURE(choose(1));
        const auto accepted = member_open();
        reply(accepted, 3, false, member_pages);
        ASSERT_EQ(advance(), Phase::installed);
        finish_controls();
        ASSERT_EQ(advance(), Phase::installed);
        ASSERT_EQ(lists.member.phase, Phase::installed);
        if (replace_host) {
            const std::array rows{UiListItem{.key = "new publisher", .cells = {"Keep this"}}};
            const UiListPublication input{"received.rows", "Replacement", rows};
            ASSERT_TRUE(host.publish_lists({&input, 1}, error));
        } else {
            views.rows[0].phase = BrowserViewPhase::invalid;
        }
        EXPECT_EQ(advance(), Phase::failed);
        EXPECT_EQ(lists.member.phase, Phase::failed);
        if (replace_host) {
            EXPECT_EQ(host.window("received.rows", 200, 0)->title, "Replacement");
            EXPECT_EQ(host.window("received.rows", 200, 0)->items[0].key, "new publisher");
        } else {
            EXPECT_TRUE(host.window("received.rows", 200, 0)->items.empty());
        }
        finish_controls();
        ASSERT_TRUE(cancel_browser_lists(session, views, host, now, lists, error));
        const std::string_view id = "received.rows";
        host.release_lists({&id, 1});
    }
}

class ClientStandaloneLists : public ClientBrowserLists, public ::testing::WithParamInterface<size_t> { };
INSTANTIATE_TEST_SUITE_P(Collections, ClientStandaloneLists, ::testing::Range(size_t{0}, size_t{4}));

TEST_P(ClientStandaloneLists, PublishesRowsWithoutAreaOrNativeReplica)
{
    const std::array types{ResourceType::utm, ResourceType::ute, ResourceType::uts, ResourceType::uti};
    const std::array paths{"selected.utm", "selected.ute", "selected.uts", "selected.uti"};
    ASSERT_NO_FATAL_FAILURE(standalone(owners[GetParam()], types[GetParam()], paths[GetParam()]));
    const auto count = kernel::objects().object_count();
    begin(GetParam());
    const auto accepted = open();
    EXPECT_EQ(view_scope(accepted), owners[GetParam()]);
    reply(accepted, 2);
    ASSERT_EQ(advance(), Phase::installed) << lists.diagnostic;
    const auto window = host.window("received.rows", 200, 0);
    ASSERT_TRUE(window);
    EXPECT_EQ(window->items.size(), 2u);
    EXPECT_FALSE(viewport.scene());
    EXPECT_EQ(kernel::objects().object_count(), count);
    EXPECT_FALSE(session.complete[0]);
    acknowledge();
    const auto publication = host.publication("received.rows");
    EXPECT_EQ(advance(), Phase::installed);
    EXPECT_EQ(host.publication("received.rows"), publication);
    EXPECT_TRUE(views.outgoing.empty());
    ++views.rows[20].accepted.object.version;
    EXPECT_EQ(advance(), Phase::failed);
    EXPECT_TRUE(host.window("received.rows", 200, 0)->items.empty());
}
} // namespace
