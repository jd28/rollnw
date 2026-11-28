#include "browser_variables.hpp"
#include "object_workbench_view.hpp"
#include "workspace.hpp"

#include <nw/kernel/Kernel.hpp>
#include <nw/objects/Creature.hpp>
#include <nw/objects/ObjectManager.hpp>

#include <gtest/gtest.h>

namespace {
using namespace nw;
using namespace nw::toolset;
using namespace nw::server;
using Phase = BrowserVariablesPhase;

class ClientBrowserVariables : public ::testing::Test {
protected:
    BrowserSession session;
    BrowserViews views;
    BrowserVariables demand;
    ObjectWorkbenchViewState widget;
    WorkspaceState workspace;
    const ObjectHandle area{ObjectID{100}, ObjectType::area, 1};
    const ObjectHandle module{ObjectID{200}, ObjectType::module, 1};
    ObjectHandle owner{ObjectID{500}, ObjectType::creature, 1};
    std::vector<ScalarVariableRow> source;
    std::string error;
    uint64_t now = 100, subscription = 2, parent = 1;
    std::vector<ViewInterestMessage> opens, applied, closed;
    std::vector<ViewSendState> senders;
    uint32_t advertised_total = 0;
    bool changed_total = false, bad_order = false;

    void rows(uint32_t count)
    {
        source.clear();
        for (uint32_t i = 0; i < count; ++i) {
            source.push_back({{fmt::format("v{:06}", i), ScalarVariableType::integer, static_cast<int32_t>(i)}, 1});
        }
    }
    void select(ObjectHandle object)
    {
        const ObjectInspection root{{object}, {{"Root", "Value", "Unchanged"}}};
        ASSERT_TRUE(publish_object_workbench_inspections({&root, 1}, "Root title", widget, workspace, error)) << error;
        widget.object_workbench_surface = ObjectWorkbenchSurface::variables;
    }
    void home()
    {
        parent = 2;
        workspace.ensure_default_tabs("Module", true);
        ASSERT_TRUE(workspace.set_active_tab("home"));
        select(module);
    }
    void standalone()
    {
        session.catalog[0] = {1, 100, ResourceType::utc, "selected.utc", "Selected", "gff", false};
        views.rows[0] = {};
        const ViewContext context{7, 1, 1};
        ViewInterestMessage accepted{ViewInterestOp::accepted, {ViewKind::object, context}, 1};
        accepted.object = owner;
        views.rows[20] = {.phase = BrowserViewPhase::live, .kind = ViewKind::object, .resource = 1, .request = 1, .expected_type = owner.type, .accepted = accepted, .snapshot = ObjectViewSnapshot{context, owner, 1, 1}};
        workspace.open_or_replace_tab("preview:selected.utc", "Selected", WorkspaceTabKind::preview, "selected.utc");
        select(owner);
    }
    void inventory(bool equipped = false)
    {
        const ObjectHandle item{ObjectID{700}, ObjectType::item, 1};
        WorkspaceInventoryPage page{7, {owner, 0}, 1, 10, 6};
        if (equipped) {
            page.equipment[0] = item;
        } else {
            page.items.push_back({item, 97, 0, 0, 1, 1});
        }
        const ViewContext context{7, 3, 1};
        const auto scope = views.rows[20].kind == ViewKind::object ? owner : area;
        ViewInterestMessage accepted{ViewInterestOp::accepted, {ViewKind::inventory_pages, context}, 3};
        if (scope.type == ObjectType::area) {
            accepted.area = scope;
        } else {
            accepted.object = scope;
        }
        views.rows[14] = {.phase = BrowserViewPhase::live, .kind = ViewKind::inventory_pages, .request = 3, .parent = 1, .requested_scope = scope, .inventory_selections = {page.selection}, .accepted = accepted, .snapshot = InventoryPageSnapshot{context, scope, {page}}};
        parent = session.sequence = views.last_request = views.last_subscription = subscription = 3;
        select(item);
    }
    void SetUp() override
    {
        kernel::services().shutdown();
        kernel::services().start();
        session.phase = BrowserPhase::ready;
        session.dependencies.world = 7;
        session.generation = 1;
        session.sequence = 2;
        session.directory = "session-one";
        session.catalog = {{1, 100, ResourceType::caf, "selected.caf.json", "Selected", "json", false}};
        session.complete = {0};
        views.world = 7;
        views.generation = 1;
        views.discovered = true;
        views.capabilities = view_read_capabilities_mask;
        views.last_request = views.last_subscription = 2;
        const ViewContext context{7, 1, 1};
        AreaViewSnapshot snapshot{context, {.area = area, .width = 1, .height = 1, .tileset = "t"}};
        snapshot.view.tiles.resize(1);
        snapshot.view.objects = {{.object = owner}};
        views.rows[0] = {.phase = BrowserViewPhase::live, .kind = ViewKind::area, .resource = 1, .request = 1, .accepted = {ViewInterestOp::accepted, {ViewKind::area, context}, 1, area}, .snapshot = snapshot};
        ViewInterestMessage accepted{ViewInterestOp::accepted, {ViewKind::module, {7, 2, 1}}, 2};
        accepted.module = module;
        ModuleViewSnapshot mod{accepted.key.context, "Module", {{module}, {{"Root", "Name", "Module"}}}};
        views.rows[6] = {.phase = BrowserViewPhase::live, .kind = ViewKind::module, .request = 2, .accepted = accepted, .snapshot = mod};
        workspace.open_area_tab("selected.caf.json", "Selected");
        workspace.read_only = true;
        select(owner);
        rows(3);
    }
    void TearDown() override
    {
        views = {};
        kernel::services().shutdown();
        kernel::services().start();
    }
    bool begin() { return begin_browser_variables(session, views, widget, workspace, parent, now, demand, error); }
    Phase advance() { return advance_browser_variables(session, views, widget, workspace, ++now, demand); }
    bool cancel() { return cancel_browser_variables(session, views, widget, now, demand, error); }
    BrowserView& row()
    {
        const auto found = std::ranges::find(views.rows, demand.request, &BrowserView::request);
        EXPECT_NE(found, views.rows.end());
        return found != views.rows.end() ? *found : views.rows[0];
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
        const auto found = std::ranges::find(views.rows, open.request, &BrowserView::request);
        ASSERT_NE(found, views.rows.end());
        const bool cancelled = found->cancelled;
        ASSERT_EQ(open.key.kind, ViewKind::variables);
        ASSERT_EQ(open.variables.size(), 1u);
        EXPECT_LE(open.variables[0].count, browser_variable_page_rows);
        ViewInterestMessage accepted{ViewInterestOp::accepted, {open.key.kind, {7, ++subscription, 1}}, open.request, open.area};
        accepted.module = open.module;
        accepted.object = open.object;
        receive(accepted);
        if (cancelled) { return; }
        const auto selection = open.variables[0];
        const auto total = advertised_total ? advertised_total : static_cast<uint32_t>(source.size()) + uint32_t(changed_total && selection.first != 0);
        ScalarVariablePage page{selection, total};
        const auto count = std::min(selection.count, total - selection.first);
        ASSERT_LE(selection.first + count, source.size());
        page.rows.assign(source.begin() + selection.first, source.begin() + selection.first + count);
        if (bad_order && selection.first) {
            for (auto& value : page.rows) {
                value.value.name = "a" + value.value.name;
            }
        }
        ViewSnapshot snapshot = VariableViewSnapshot{accepted.key.context, view_scope(open), {std::move(page)}};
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
                    if (demand.phase == Phase::installed) {
                        EXPECT_EQ(widget.object_variables.status, ObjectVariableSnapshotStatus::ready);
                        EXPECT_EQ(widget.object_variables.rows.size(), source.size());
                        EXPECT_TRUE(demand.rows.empty());
                    } else {
                        EXPECT_EQ(demand.phase, Phase::loading);
                        EXPECT_TRUE(widget.object_variables.rows.empty());
                        EXPECT_FALSE(demand.rows.empty());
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
    }
    void ready()
    {
        ASSERT_EQ(advance(), Phase::loading);
        for (int i = 0; i < 100 && row().phase != BrowserViewPhase::ready; ++i) {
            ++now;
            pump();
            if (HasFatalFailure()) { return; }
        }
        ASSERT_EQ(row().phase, BrowserViewPhase::ready);
    }
    void run()
    {
        for (int i = 0; i < 2000; ++i) {
            const auto phase = advance();
            if (phase == Phase::failed || phase == Phase::reset_required) { return; }
            pump();
            if (HasFatalFailure() || phase == Phase::installed) { return; }
        }
        FAIL() << "Variables demand did not finish";
    }
};

TEST_F(ClientBrowserVariables, StandaloneTablesUseBoundedPagesAndKeepRootAndModuleLive)
{
    ASSERT_NO_FATAL_FAILURE(standalone());
    const auto count = kernel::objects().object_count();
    rows(browser_variable_page_rows + 3);
    ASSERT_TRUE(begin()) << error;
    ASSERT_NO_FATAL_FAILURE(run());
    ASSERT_EQ(demand.phase, Phase::installed) << demand.diagnostic;
    EXPECT_EQ(opens.size(), 2u);
    EXPECT_EQ(widget.object_variables.rows.size(), source.size());
    EXPECT_TRUE(widget.object_variables.read_only);
    for (const auto& open : opens) {
        EXPECT_EQ(open.object, owner);
        EXPECT_EQ(open.area, ObjectHandle{});
        EXPECT_EQ(open.module, ObjectHandle{});
    }
    EXPECT_EQ(views.rows[20].phase, BrowserViewPhase::live);
    EXPECT_EQ(views.rows[6].phase, BrowserViewPhase::live);
    EXPECT_EQ(kernel::objects().object_count(), count);
    EXPECT_FALSE(session.complete[0]);
    const auto sequence = session.sequence;
    for (int i = 0; i < 10; ++i) {
        EXPECT_EQ(advance(), Phase::installed);
    }
    EXPECT_EQ(session.sequence, sequence);
}

TEST_F(ClientBrowserVariables, StandaloneNestedTablesRejectForeignOwnerAndReleaseOnRootIdentityChange)
{
    ASSERT_NO_FATAL_FAILURE(standalone());
    inventory();
    ASSERT_FALSE(HasFatalFailure());
    ASSERT_TRUE(begin()) << error;
    ASSERT_NO_FATAL_FAILURE(run());
    ASSERT_EQ(demand.phase, Phase::installed) << demand.diagnostic;
    EXPECT_EQ(opens.back().object, owner);
    EXPECT_EQ(opens.back().variables[0].owner, widget.object_details.object);
    auto changed = std::get<ObjectViewSnapshot>(views.rows[20].snapshot);
    ++changed.object.version;
    views.rows[20].snapshot = changed;
    EXPECT_EQ(advance(), Phase::failed);
    EXPECT_TRUE(widget.object_variables.rows.empty());
    EXPECT_EQ(views.rows[14].phase, BrowserViewPhase::live);
    ASSERT_TRUE(cancel());
    --changed.object.version;
    views.rows[20].snapshot = changed;
    const ObjectHandle foreign{ObjectID{888}, ObjectType::item, 1};
    select(foreign);
    const auto publication = widget.object_variables_publication;
    EXPECT_FALSE(begin());
    EXPECT_EQ(widget.object_variables_publication, publication);
}

TEST_F(ClientBrowserVariables, EmptyModuleTableUsesTheSamePathAndDoesNotDependOnArea)
{
    home();
    source.clear();
    ASSERT_TRUE(begin()) << error;
    views.rows[0] = {};
    run();
    ASSERT_EQ(demand.phase, Phase::installed) << demand.diagnostic;
    ASSERT_EQ(opens.size(), 1u);
    EXPECT_EQ(opens[0].module, module);
    EXPECT_EQ(opens[0].variables[0].owner, module);
    EXPECT_EQ(widget.object_variables.object, module);
    EXPECT_TRUE(widget.object_variables.rows.empty());
    EXPECT_TRUE(widget.object_variables.read_only);
    EXPECT_EQ(applied.size(), 1u);
}

TEST_F(ClientBrowserVariables, AreaAndMemberTablesPublishOnlyCompleteOwnedValues)
{
    const auto native_count = kernel::objects().object_count();
    const auto root = widget.object_details_publication;
    ASSERT_TRUE(begin()) << error;
    EXPECT_EQ(widget.object_variables.diagnostic, "Loading Variables...");
    EXPECT_TRUE(views.outgoing.empty());
    run();
    ASSERT_EQ(demand.phase, Phase::installed) << demand.diagnostic;
    EXPECT_EQ(widget.object_variables.rows.size(), source.size());
    EXPECT_EQ(widget.object_variables_publication, demand.publication);
    EXPECT_EQ(widget.object_details_publication, root);
    EXPECT_EQ(widget.object_title, "Root title");
    const auto publication = widget.object_variables_publication;
    for (int i = 0; i < 5; ++i) {
        EXPECT_EQ(advance(), Phase::installed);
    }
    EXPECT_EQ(widget.object_variables_publication, publication);
    EXPECT_TRUE(views.outgoing.empty());
    EXPECT_EQ(kernel::objects().object_count(), native_count);
    EXPECT_EQ(workspace.undo_count(), 0u);
    EXPECT_FALSE(session.complete[0]);
    std::get<VariableViewSnapshot>(row().snapshot).pages[0].rows[0].value.name = "changed receipt";
    EXPECT_EQ(widget.object_variables.rows[0].variable.name, "v000000");
    ASSERT_TRUE(cancel());
    pump();
    select(area);
    ASSERT_TRUE(begin()) << error;
    run();
    EXPECT_EQ(demand.phase, Phase::installed) << demand.diagnostic;
    EXPECT_EQ(widget.object_variables.object, area);
}

TEST_F(ClientBrowserVariables, MultiplePagesPreserveTypesAndDuplicateWarningsWithoutPrefixes)
{
    rows(32);
    source[1] = {{"v000001", ScalarVariableType::floating, 0, 1.25f}, 2};
    source[15].present_types = 5;
    source.insert(source.begin() + 16, {{"v000015", ScalarVariableType::string, 0, 0, "007"}, 5});
    ASSERT_TRUE(begin());
    ready();
    ASSERT_EQ(advance(), Phase::loading);
    EXPECT_EQ(demand.rows.size(), 16u);
    EXPECT_TRUE(widget.object_variables.rows.empty());
    pump();
    run();
    ASSERT_EQ(demand.phase, Phase::installed) << demand.diagnostic;
    ASSERT_EQ(opens.size(), 3u);
    EXPECT_EQ(opens[0].variables[0].first, 0u);
    EXPECT_EQ(opens[1].variables[0].first, 16u);
    EXPECT_EQ(opens[2].variables[0].first, 32u);
    EXPECT_EQ(opens[2].variables[0].count, 1u);
    EXPECT_EQ(closed.size(), 2u);
    EXPECT_EQ(applied.size(), 3u);
    ASSERT_EQ(widget.object_variables.rows.size(), 33u);
    EXPECT_EQ(format_object_variable_value(widget.object_variables.rows[1].variable), "1.25");
    EXPECT_EQ(widget.object_variables.rows[16].variable.string, "007");
    EXPECT_TRUE(has_object_variable_warning(widget.object_variables.rows[15].warnings, ObjectVariableWarning::duplicate_name));
    EXPECT_TRUE(has_object_variable_warning(widget.object_variables.rows[16].warnings, ObjectVariableWarning::duplicate_name));
    EXPECT_TRUE(has_object_variable_warning(widget.object_variables.rows[16].warnings, ObjectVariableWarning::string_looks_integer));
}

TEST_F(ClientBrowserVariables, NativeHandleCollisionNeverReadsOrWritesLocalValues)
{
    auto* native = kernel::objects().make<Creature>();
    ASSERT_NE(native, nullptr);
    owner = native->handle();
    std::get<AreaViewSnapshot>(views.rows[0].snapshot).view.objects = {{.object = owner}};
    select(owner);
    ObjectVariableSnapshot before;
    snapshot_object_variables(owner, before);
    ASSERT_TRUE(begin());
    run();
    ASSERT_EQ(demand.phase, Phase::installed) << demand.diagnostic;
    ObjectVariableSnapshot after;
    snapshot_object_variables(owner, after);
    EXPECT_EQ(after.rows.size(), before.rows.size());
    EXPECT_EQ(widget.object_variables.rows.size(), source.size());
    EXPECT_TRUE(widget.object_variables.read_only);
    kernel::objects().destroy(owner);
}

TEST_F(ClientBrowserVariables, InvalidParentOwnerAndExhaustionPreserveTheCurrentConsumer)
{
    ASSERT_TRUE(begin());
    run();
    ASSERT_EQ(demand.phase, Phase::installed);
    const auto request = demand.request;
    parent = 2;
    EXPECT_FALSE(begin());
    EXPECT_EQ(demand.request, request);
    EXPECT_EQ(widget.object_variables.rows.size(), source.size());
    parent = 1;
    std::get<AreaViewSnapshot>(views.rows[0].snapshot).view.objects.clear();
    EXPECT_FALSE(begin());
    EXPECT_EQ(demand.request, request);
    std::get<AreaViewSnapshot>(views.rows[0].snapshot).view.objects = {{.object = owner}};
    widget.object_variables_publication = UINT64_MAX;
    EXPECT_FALSE(begin());
    EXPECT_TRUE(views.outgoing.empty());
}

TEST_F(ClientBrowserVariables, ChangedTotalAndCrossPageOrderingRejectWithoutPartialPublication)
{
    rows(33);
    changed_total = true;
    ASSERT_TRUE(begin());
    run();
    EXPECT_EQ(demand.phase, Phase::failed);
    EXPECT_NE(demand.diagnostic.find("total changed"), demand.diagnostic.npos);
    EXPECT_TRUE(widget.object_variables.rows.empty());
    EXPECT_TRUE(demand.rows.empty());
    pump();
    changed_total = false;
    bad_order = true;
    ASSERT_TRUE(begin());
    run();
    EXPECT_EQ(demand.phase, Phase::failed);
    EXPECT_NE(demand.diagnostic.find("strictly ordered"), demand.diagnostic.npos);
    EXPECT_TRUE(widget.object_variables.rows.empty());
    EXPECT_EQ(applied.size(), 2u); // Only the first page of each attempt.
}

TEST_F(ClientBrowserVariables, OversizedAdvertisedTotalRejectsBeforeReservingTheTable)
{
    rows(16);
    advertised_total = INT32_MAX;
    ASSERT_TRUE(begin());
    run();
    EXPECT_EQ(demand.phase, Phase::failed);
    EXPECT_NE(demand.diagnostic.find("row storage"), demand.diagnostic.npos);
    EXPECT_TRUE(demand.rows.empty());
    EXPECT_EQ(demand.rows.capacity(), 0u);
    EXPECT_TRUE(widget.object_variables.rows.empty());
    EXPECT_TRUE(applied.empty());
    EXPECT_EQ(opens.size(), 1u);
}

TEST_F(ClientBrowserVariables, MaximumTextPagesFitTheWireButOversizedTableFailsVisibly)
{
    rows(600);
    for (auto& value : source) {
        value.value.name.resize(scalar_variable_text_limit, 'n');
        value.value.type = ScalarVariableType::string;
        value.value.integer = 0;
        value.value.string.assign(scalar_variable_text_limit, 'x');
        value.present_types = 4;
    }
    ASSERT_TRUE(begin());
    run();
    ASSERT_FALSE(HasFatalFailure());
    EXPECT_EQ(demand.phase, Phase::failed);
    EXPECT_NE(demand.diagnostic.find("text exceeds"), demand.diagnostic.npos);
    EXPECT_GT(applied.size(), 1u);
    EXPECT_TRUE(widget.object_variables.rows.empty());
    EXPECT_EQ(widget.object_variables.status, ObjectVariableSnapshotStatus::invalid_data);
    EXPECT_TRUE(demand.rows.empty());
    EXPECT_EQ(demand.bytes, 0u);
    EXPECT_EQ(advance(), Phase::failed);
}

TEST_F(ClientBrowserVariables, SourceInvalidationDropsStagingAndDoesNotRetry)
{
    rows(33);
    ASSERT_TRUE(begin());
    ready();
    ASSERT_EQ(advance(), Phase::loading);
    pump();
    ASSERT_EQ(demand.rows.size(), 16u);
    ++views.rows[0].accepted.key.context.sequence;
    EXPECT_EQ(advance(), Phase::failed);
    EXPECT_TRUE(demand.rows.empty());
    EXPECT_TRUE(widget.object_variables.rows.empty());
    EXPECT_EQ(widget.object_title, "Root title");
    pump();
    for (int i = 0; i < 5; ++i) {
        EXPECT_EQ(advance(), Phase::failed);
    }
    EXPECT_EQ(opens.size(), 1u);
}

TEST_F(ClientBrowserVariables, LateAcceptanceAfterCancelCannotPublishOrLeakAnInterest)
{
    ASSERT_TRUE(begin());
    ASSERT_EQ(advance(), Phase::loading);
    ASSERT_TRUE(cancel());
    pump();
    pump();
    EXPECT_EQ(closed.size(), 1u);
    EXPECT_TRUE(applied.empty());
    EXPECT_TRUE(widget.object_variables.rows.empty());
    EXPECT_EQ(demand.phase, Phase::idle);
}

TEST_F(ClientBrowserVariables, TabReplacementInvalidatesTheExistingVariableRenderMatch)
{
    ASSERT_TRUE(begin());
    run();
    ASSERT_TRUE(active_object_variables_match_tab(widget, workspace));
    workspace.active_tab()->detail = "replacement.caf.json";
    EXPECT_FALSE(active_object_variables_match_tab(widget, workspace));
    EXPECT_EQ(advance(), Phase::idle);
    EXPECT_TRUE(widget.object_variables.rows.empty());
    EXPECT_FALSE(widget.object_variables_rendered);
}

TEST_F(ClientBrowserVariables, OldCancellationPreservesANewerPublicationAndReconnectRequests)
{
    ASSERT_TRUE(begin());
    run();
    auto previous = std::move(demand);
    demand = {};
    ASSERT_TRUE(begin());
    const auto publication = demand.publication;
    ASSERT_TRUE(cancel_browser_variables(session, views, widget, now, previous, error));
    EXPECT_EQ(widget.object_variables_publication, publication);
    EXPECT_EQ(widget.object_variables.diagnostic, "Loading Variables...");
    pump();
    run();
    ASSERT_EQ(demand.phase, Phase::installed);
    session.directory = "new-session";
    ASSERT_TRUE(cancel());
    EXPECT_TRUE(views.outgoing.empty());
}

TEST_F(ClientBrowserVariables, CapacityLeaseFailsWithoutOpeningOrRetrying)
{
    ASSERT_TRUE(begin());
    views.outgoing.push_back("occupied");
    EXPECT_EQ(advance(), Phase::loading);
    now += view_transfer_lease_ms;
    EXPECT_EQ(advance(), Phase::failed);
    EXPECT_EQ(demand.request, 0u);
    EXPECT_TRUE(widget.object_variables.rows.empty());
    EXPECT_EQ(advance(), Phase::failed);
}

TEST_F(ClientBrowserVariables, ReceiptLeaseFailsWithoutPublishing)
{
    ASSERT_TRUE(begin());
    ASSERT_EQ(advance(), Phase::loading);
    now += view_transfer_lease_ms;
    EXPECT_EQ(advance(), Phase::failed);
    EXPECT_TRUE(widget.object_variables.rows.empty());
    EXPECT_TRUE(applied.empty());
}

TEST_F(ClientBrowserVariables, AcknowledgmentLeaseReleasesTheInstalledConsumer)
{
    ASSERT_TRUE(begin());
    ready();
    ASSERT_EQ(advance(), Phase::installed);
    now += view_transfer_lease_ms;
    EXPECT_EQ(advance(), Phase::failed);
    EXPECT_TRUE(widget.object_variables.rows.empty());
}

TEST_F(ClientBrowserVariables, CloseLeaseReleasesIncompleteStaging)
{
    rows(33);
    ASSERT_TRUE(begin());
    ready();
    ASSERT_EQ(advance(), Phase::loading);
    pump();
    ASSERT_EQ(advance(), Phase::loading);
    ASSERT_TRUE(demand.closing);
    now += view_transfer_lease_ms;
    EXPECT_EQ(advance(), Phase::failed);
    EXPECT_TRUE(demand.rows.empty());
    EXPECT_TRUE(widget.object_variables.rows.empty());
}

TEST_F(ClientBrowserVariables, ForeignRequestRequiresResetWithoutClosingIt)
{
    ASSERT_TRUE(begin());
    run();
    row().parent = 999;
    EXPECT_FALSE(cancel());
    EXPECT_EQ(demand.phase, Phase::reset_required);
    EXPECT_TRUE(views.outgoing.empty());
    EXPECT_EQ(row().phase, BrowserViewPhase::live);
}

TEST_F(ClientBrowserVariables, FullCloseQueueRequiresResetAfterReleasingTheWidget)
{
    ASSERT_TRUE(begin());
    run();
    for (size_t i = 0; i < views.rows.size(); ++i) {
        views.outgoing.push_back("occupied");
    }
    EXPECT_FALSE(cancel());
    EXPECT_EQ(demand.phase, Phase::reset_required);
    EXPECT_EQ(views.outgoing.size(), views.rows.size());
    EXPECT_TRUE(widget.object_variables.rows.empty());
}

TEST_F(ClientBrowserVariables, ServerRejectionPreservesItsDiagnosticAndNeverRetries)
{
    ASSERT_TRUE(begin());
    ASSERT_EQ(advance(), Phase::loading);
    std::array<std::string, 1> outgoing;
    ASSERT_TRUE(next_browser_view_messages(views, outgoing, now, error));
    const std::string_view bytes = outgoing[0];
    ViewInterestMessage reply;
    ASSERT_TRUE(decode_view_interests({&bytes, 1}, {&reply, 1}, error));
    reply.op = ViewInterestOp::rejected;
    reply.status = ViewInterestStatus::denied;
    reply.variables.clear();
    reply.source_sequence = 0;
    receive(reply);
    ASSERT_FALSE(HasFatalFailure());
    const auto reason = views.diagnostic;
    EXPECT_EQ(advance(), Phase::failed);
    EXPECT_NE(demand.diagnostic.find(reason), demand.diagnostic.npos);
    EXPECT_NE(demand.diagnostic.find("invalidated"), demand.diagnostic.npos);
    EXPECT_TRUE(widget.object_variables.rows.empty());
    EXPECT_TRUE(applied.empty());
    EXPECT_EQ(advance(), Phase::failed);
}
class ClientNestedVariables : public ClientBrowserVariables, public ::testing::WithParamInterface<bool> { };

TEST_P(ClientNestedVariables, PagesPublishOnlySelectedItemValuesAndLeaveInventoryLive)
{
    inventory(GetParam());
    rows(33);
    const auto item = widget.object_details.object;
    const auto count = kernel::objects().object_count();
    ASSERT_TRUE(begin()) << error;
    run();
    ASSERT_EQ(demand.phase, Phase::installed) << demand.diagnostic;
    EXPECT_EQ(demand.parent_request, 1u);
    EXPECT_EQ(demand.inventory_request, 3u);
    EXPECT_EQ(widget.object_variables.object, item);
    ASSERT_EQ(widget.object_variables.rows.size(), 33u);
    EXPECT_EQ(widget.object_variables.rows.back().variable.integer, 32);
    EXPECT_EQ(opens.size(), 3u);
    for (const auto& open : opens) {
        EXPECT_EQ(open.variables[0].owner, item);
    }
    EXPECT_EQ(row().inventory_request, 3u);
    EXPECT_EQ(views.rows[14].phase, BrowserViewPhase::live);
    EXPECT_EQ(kernel::objects().object_count(), count);
    ASSERT_TRUE(cancel()) << error;
    pump();
    EXPECT_TRUE(widget.object_variables.rows.empty());
    EXPECT_EQ(views.rows[14].phase, BrowserViewPhase::live);
    EXPECT_TRUE(std::ranges::none_of(closed, [](const auto& value) { return value.request == 3; }));
}

TEST_P(ClientNestedVariables, ForeignOrChangedPageRejectsBeforePublishingOrSending)
{
    inventory(GetParam());
    const auto publication = widget.object_variables_publication;
    const auto sequence = session.sequence;
    const auto valid = widget.object_details.object;
    select(ObjectHandle{ObjectID{701}, ObjectType::item, 1});
    EXPECT_FALSE(begin());
    select(valid);
    const auto target_publication = widget.object_variables_publication;
    ++views.rows[14].accepted.key.context.sequence;
    EXPECT_FALSE(begin());
    --views.rows[14].accepted.key.context.sequence;
    views.rows[14].parent = 2; // Module cannot own this page.
    EXPECT_FALSE(begin());
    EXPECT_EQ(widget.object_variables_publication, target_publication);
    EXPECT_GE(target_publication, publication);
    EXPECT_EQ(session.sequence, sequence);
    EXPECT_TRUE(views.outgoing.empty());
    EXPECT_EQ(demand.phase, Phase::idle);
}

TEST_P(ClientNestedVariables, PageInvalidationClearsInstalledRowsWithoutRetry)
{
    inventory(GetParam());
    ASSERT_TRUE(begin()) << error;
    run();
    ASSERT_EQ(demand.phase, Phase::installed) << demand.diagnostic;
    auto invalid = views.rows[14].accepted;
    invalid.op = ViewInterestOp::resync;
    invalid.status = ViewInterestStatus::stale;
    receive(invalid);
    const auto sequence = session.sequence;
    EXPECT_EQ(advance(), Phase::failed);
    EXPECT_TRUE(widget.object_variables.rows.empty());
    EXPECT_EQ(widget.object_variables.status, ObjectVariableSnapshotStatus::invalid_data);
    EXPECT_EQ(advance(), Phase::failed);
    EXPECT_EQ(session.sequence, sequence);
}

TEST_P(ClientNestedVariables, LowLevelSelectionAndInstallRecheckMembership)
{
    inventory(GetParam());
    const ScalarVariableSelection foreign{ObjectHandle{ObjectID{701}, ObjectType::item, 1}};
    uint64_t request = 0;
    EXPECT_FALSE(open_browser_variables(session, views, parent, {&foreign, 1}, now, request, error));
    EXPECT_EQ(request, 0u);
    EXPECT_TRUE(views.outgoing.empty());
    ASSERT_TRUE(begin()) << error;
    ready();
    ASSERT_FALSE(HasFatalFailure());
    auto& page = std::get<InventoryPageSnapshot>(views.rows[14].snapshot).pages[0];
    page.items.clear();
    page.equipment.fill(ObjectHandle{});
    EXPECT_FALSE(install_browser_views(views, {&demand.request, 1}, now, error));
    EXPECT_TRUE(widget.object_variables.rows.empty());
    EXPECT_TRUE(applied.empty());
}
INSTANTIATE_TEST_SUITE_P(SelectedPage, ClientNestedVariables, ::testing::Bool());

} // namespace
