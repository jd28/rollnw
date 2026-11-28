#include "browser_classes.hpp"
#include "object_workbench_view.hpp"
#include "workspace.hpp"

#include <nw/kernel/Kernel.hpp>
#include <nw/objects/Creature.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/render/viewer/area_render_scene.hpp>

#include <gtest/gtest.h>

namespace {
using namespace nw;
using namespace nw::toolset;
using namespace nw::server;
namespace viewer = nw::render::viewer;
using Phase = BrowserClassesPhase;

PropsetInformationView class_choice_provider()
{
    PropsetInformationView view;
    view.name = "slot_choices";
    view.records.clients = 2;
    view.records.schema = "demo.IntegerChoice";
    view.records.parameters = {"property"};
    for (const auto* name : {"property", "option", "current", "element", "expected", "desired"}) {
        view.records.columns.push_back({name, "int", "int", smalls::DataValueType::integer});
    }
    for (const auto* name : {"label", "schema", "field"}) {
        view.records.columns.push_back({name, "string", "string", smalls::DataValueType::string});
    }
    return view;
}

class ClientBrowserClasses : public ::testing::Test {
protected:
    BrowserSession session;
    BrowserViews views;
    BrowserAreaPresentation presentation;
    BrowserClasses demand;
    ObjectWorkbenchViewState widget;
    WorkspaceState workspace;
    viewer::PreviewRenderResources resources{nullptr};
    viewer::ViewerSession viewport{resources};
    const ObjectHandle area{ObjectID{100}, ObjectType::area, 1};
    ObjectHandle owner{ObjectID{500}, ObjectType::creature, 1};
    const ObjectHandle other{ObjectID{501}, ObjectType::creature, 1};
    std::vector<WorkbenchInformationBinding> bindings{{ObjectWorkbenchSurface::classes, "progression"}};
    std::string error;
    uint64_t now = 100, subscription = 3;
    std::vector<ViewInterestMessage> opens, applied, closed;
    std::vector<ViewSendState> senders;
    bool malformed = false, empty = false;

    void select()
    {
        auto& source = std::get<AreaViewSnapshot>(views.rows[0].snapshot);
        source.view.objects = {{.object = owner}, {.object = other}};
        viewport.scene()->area_objects = {owner, other};
        ASSERT_TRUE(viewport.set_area_object_selection(owner));
        const ObjectInspection root{{owner}, {{"Root", "Property", "Unchanged"}}};
        ASSERT_TRUE(publish_object_workbench_inspections({&root, 1}, "Root title", widget, workspace, error)) << error;
        widget.object_workbench_surface = ObjectWorkbenchSurface::classes;
    }
    void SetUp() override
    {
        kernel::services().shutdown();
        kernel::services().start();
        session.phase = BrowserPhase::ready;
        session.dependencies.world = 7;
        session.generation = 1;
        session.sequence = 3;
        session.directory = "session-one";
        session.catalog = {{1, 100, ResourceType::caf, "selected.caf.json", "Selected", "json", false}};
        session.complete = {0};
        views.world = 7;
        views.generation = 1;
        views.discovered = true;
        views.capabilities = view_read_capabilities_mask;
        views.last_request = views.last_subscription = 3;
        const ViewContext context{7, 1, 1};
        AreaViewSnapshot snapshot{context, {.area = area, .width = 1, .height = 1, .tileset = "t"}};
        snapshot.view.tiles.resize(1);
        views.rows[0] = {.phase = BrowserViewPhase::live, .kind = ViewKind::area, .resource = 1, .request = 1, .accepted = {ViewInterestOp::accepted, {ViewKind::area, context}, 1, area}, .snapshot = snapshot};
        PropsetManifestView metadata{{7, 2, 1}, {7, 9, {}, {}}};
        PropsetSchema schema{"demo.State", ObjectType::creature, {}};
        for (const auto* name : {"classes", "levels"}) {
            schema.fields.push_back({name, smalls::PropsetPrimitive::integer, smalls::PropsetFieldShape::fixed_array,
                8, 8, {{PropsetTypeKind::primitive, "int"}}});
        }
        metadata.manifest.schemas.push_back(std::move(schema));
        PropsetInformationView view;
        view.name = "progression";
        view.records.clients = 2;
        view.records.schema = "demo.ClassRow";
        for (const auto* name : {"slot", "class_id", "level", "minimum", "maximum", "choice_property", "choice_current"}) {
            view.records.columns.push_back({name, "int", "int", smalls::DataValueType::integer});
        }
        view.records.columns.push_back({"editable", "bool", "bool", smalls::DataValueType::boolean});
        view.records.columns.push_back({"removable", "bool", "bool", smalls::DataValueType::boolean});
        for (const auto* name : {"label", "schema", "level_field", "identity_field", "choice_source"}) {
            view.records.columns.push_back({name, "string", "string", smalls::DataValueType::string});
        }
        metadata.manifest.views.push_back(std::move(view));
        metadata.manifest.views.push_back(class_choice_provider());
        ASSERT_TRUE(validate_propset_manifests({&metadata.manifest, 1}, error)) << error;
        ViewInterestMessage accepted{ViewInterestOp::accepted, {ViewKind::propset_manifest, metadata.context}, 2};
        accepted.propset_generation = 9;
        views.rows[12] = {.phase = BrowserViewPhase::live, .kind = ViewKind::propset_manifest, .request = 2, .accepted = accepted, .snapshot = metadata};
        RuleCatalogueManifestView rules{{7, 3, 1}, 77, {}};
        const ViewTransferKey rules_key{ViewKind::rule_catalogue_manifest, rules.context};
        ViewSnapshot rules_snapshot = rules;
        ASSERT_TRUE(install_rule_catalogue_manifests({&rules_key, 1}, {&rules_snapshot, 1}, {&views.rule_catalogues, 1}, error)) << error;
        accepted = {ViewInterestOp::accepted, rules_key, 3};
        accepted.catalogue_generation = rules.generation;
        views.rows[18] = {.phase = BrowserViewPhase::live, .kind = ViewKind::rule_catalogue_manifest, .request = 3, .accepted = accepted, .snapshot = rules_snapshot};
        auto scene = std::make_unique<viewer::PreviewScene>();
        scene->is_area = true;
        scene->owns_root_object = false;
        scene->external_object_identities = true;
        scene->area_render_scene = std::make_unique<viewer::AreaRenderScene>();
        ASSERT_TRUE(viewport.install_prepared_area(scene, "selected.caf.json"));
        viewport.set_area_object_selection_enabled(true);
        presentation = {.area_request = 1, .context = context, .catalog_generation = 1, .service_generation = kernel::services().generation(), .scene_generation = viewport.scene_generation(), .session_directory = session.directory, .area = area};
        workspace.open_area_tab("selected.caf.json", "Selected");
        workspace.read_only = true;
        select();
    }
    void TearDown() override
    {
        viewport.clear();
        views = {};
        kernel::services().shutdown();
        kernel::services().start();
    }
    bool begin() { return begin_browser_classes(session, views, viewport, presentation, widget, workspace, 2, 3, bindings, now, demand, error); }
    Phase advance() { return advance_browser_classes(session, views, viewport, presentation, widget, workspace, ++now, demand); }
    bool cancel() { return cancel_browser_classes(session, views, widget, now, demand, error); }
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
        ASSERT_EQ(open.key.kind, ViewKind::information_records);
        ASSERT_EQ(open.records.size(), 1u);
        ViewInterestMessage accepted{ViewInterestOp::accepted, {open.key.kind, {7, ++subscription, 1}}, open.request, open.area};
        accepted.propset_generation = open.propset_generation;
        accepted.manifest_subscription = open.manifest_subscription;
        accepted.catalogue_generation = open.catalogue_generation;
        receive(accepted);
        if (cancelled) { return; }
        InformationRecordsView source{accepted.key.context, area, 9, 2, 77, {{open.records[0], empty ? 0u : 2u, {{}}}}};
        if (!empty) {
            auto& page = source.results[0].pages[0];
            page.integers = {0, malformed ? 0 : 3, 4, 10, 7, 3, 1, 1, 60, 60, 1, 4, 0, 0};
            page.booleans = {1, 1, 1, 1};
            page.strings = {"Scholar <A>", "Mage", "demo.State", "demo.State", "levels", "levels", "classes", "classes", "slot_choices", "slot_choices"};
        }
        ViewSnapshot snapshot = std::move(source);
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
                    EXPECT_EQ(demand.phase, Phase::installed);
                    EXPECT_EQ(widget.creature_view.creature_class_presentation.status, ObjectDetailsStatus::ready);
                    EXPECT_EQ(widget.creature_view.creature_class_publication, demand.publication);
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
        for (int i = 0; i < 30 && row().phase != BrowserViewPhase::ready; ++i) {
            ++now;
            pump();
            if (HasFatalFailure()) { return; }
        }
        ASSERT_EQ(row().phase, BrowserViewPhase::ready);
    }
    void finish()
    {
        ready();
        ASSERT_EQ(advance(), Phase::installed) << demand.diagnostic;
        pump();
        ASSERT_EQ(row().phase, BrowserViewPhase::live);
    }
};

TEST_F(ClientBrowserClasses, NamedSelectionPublishesOwnedReadonlyValuesBeforeApplied)
{
    const auto count = kernel::objects().object_count();
    const auto root = widget.object_details_publication;
    const auto scene = viewport.scene_generation();
    ASSERT_TRUE(begin()) << error;
    EXPECT_TRUE(views.outgoing.empty());
    EXPECT_EQ(widget.creature_view.creature_class_presentation.diagnostic, "Loading Classes...");
    finish();
    ASSERT_FALSE(HasFatalFailure());
    ASSERT_EQ(opens.size(), 1u);
    EXPECT_EQ(opens[0].records[0].view, 1u);
    EXPECT_EQ(opens[0].records[0].owner, owner);
    EXPECT_EQ(opens[0].records[0].client, 2);
    const auto& classes = widget.creature_view.creature_class_presentation;
    ASSERT_EQ(classes.rows.size(), 2u);
    EXPECT_TRUE(classes.read_only);
    EXPECT_EQ(classes.text_view(classes.rows[0].label), "Scholar <A>");
    EXPECT_EQ(classes.text_view(classes.rows[0].value), "7");
    std::get<InformationRecordsView>(row().snapshot).results[0].pages[0].strings[0] = "mutated receipt";
    EXPECT_EQ(classes.text_view(classes.rows[0].label), "Scholar <A>");
    std::string markup;
    append_creature_classes_markup(markup, widget.creature_view, object_workbench_target(widget, workspace));
    EXPECT_NE(markup.find("Scholar &lt;A&gt;"), markup.npos);
    EXPECT_NE(markup.find("7"), markup.npos);
    EXPECT_NE(markup.find("Class levels are editable"), markup.npos);
    EXPECT_NE(markup.find("disabled"), markup.npos);
    const auto publication = widget.creature_view.creature_class_publication;
    for (int i = 0; i < 5; ++i) {
        EXPECT_EQ(advance(), Phase::installed);
    }
    EXPECT_EQ(widget.creature_view.creature_class_publication, publication);
    EXPECT_TRUE(views.outgoing.empty());
    EXPECT_EQ(widget.object_details_publication, root);
    EXPECT_EQ(widget.object_title, "Root title");
    EXPECT_EQ(viewport.scene_generation(), scene);
    EXPECT_EQ(kernel::objects().object_count(), count);
    EXPECT_EQ(workspace.undo_count(), 0u);
    EXPECT_FALSE(session.complete[0]);
    ASSERT_TRUE(cancel()) << error;
    pump();
    EXPECT_EQ(closed.size(), 1u);
    EXPECT_TRUE(widget.creature_view.creature_class_presentation.rows.empty());
    EXPECT_TRUE(widget.creature_view.creature_class_presentation.read_only);
}

TEST_F(ClientBrowserClasses, NativeCollisionAndDirectRebuildCannotOverwriteReceivedValues)
{
    auto* native = kernel::objects().make<Creature>();
    ASSERT_NE(native, nullptr);
    owner = native->handle();
    select();
    ASSERT_TRUE(begin()) << error;
    finish();
    ASSERT_FALSE(HasFatalFailure());
    const auto text = widget.creature_view.creature_class_presentation.text;
    rebuild_creature_class_presentation(widget.creature_view, owner);
    EXPECT_EQ(widget.creature_view.creature_class_presentation.text, text);
    EXPECT_TRUE(widget.creature_view.creature_class_presentation.read_only);
    kernel::objects().destroy(owner);
}

TEST_F(ClientBrowserClasses, InvalidReplacementPreservesTheInstalledConsumer)
{
    ASSERT_TRUE(begin()) << error;
    finish();
    const auto request = demand.request;
    const auto text = widget.creature_view.creature_class_presentation.text;
    bindings[0].view = "unknown";
    EXPECT_FALSE(begin());
    EXPECT_EQ(demand.request, request);
    EXPECT_EQ(demand.phase, Phase::installed);
    EXPECT_EQ(widget.creature_view.creature_class_presentation.text, text);
    EXPECT_TRUE(views.outgoing.empty());
    bindings[0].view = "progression";
    widget.creature_view.creature_class_publication = UINT64_MAX;
    EXPECT_FALSE(begin());
    EXPECT_EQ(demand.request, request);
    EXPECT_TRUE(views.outgoing.empty());
}

TEST_F(ClientBrowserClasses, SectionLanguageAndRootChangesCancelWithoutClearingSuccessors)
{
    ASSERT_TRUE(begin());
    finish();
    widget.object_workbench_surface = ObjectWorkbenchSurface::details;
    EXPECT_EQ(advance(), Phase::idle);
    pump();
    widget.object_workbench_surface = ObjectWorkbenchSurface::classes;
    ASSERT_TRUE(begin());
    widget.toolset_language = LanguageID::french;
    EXPECT_EQ(advance(), Phase::idle);
    ASSERT_TRUE(begin());
    ++widget.object_details_publication;
    widget.creature_view.creature_class_presentation.diagnostic = "new root";
    EXPECT_EQ(advance(), Phase::idle);
    EXPECT_EQ(widget.creature_view.creature_class_presentation.diagnostic, "new root");
}

TEST_F(ClientBrowserClasses, LateAcceptanceClosesCancelledDemandWithoutPublication)
{
    ASSERT_TRUE(begin());
    ASSERT_EQ(advance(), Phase::loading);
    const auto request = demand.request;
    ASSERT_TRUE(cancel());
    pump(); // Accept the already queued open after cancellation.
    pump(); // Drain its correlated close.
    EXPECT_TRUE(applied.empty());
    ASSERT_EQ(closed.size(), 1u);
    EXPECT_EQ(closed[0].request, request);
    EXPECT_TRUE(widget.creature_view.creature_class_presentation.rows.empty());
    EXPECT_EQ(demand.phase, Phase::idle);
}

TEST_F(ClientBrowserClasses, MalformedPresentationIsVisibleAndDoesNotRetry)
{
    malformed = true;
    ASSERT_TRUE(begin());
    ready();
    EXPECT_EQ(advance(), Phase::failed);
    const auto& classes = widget.creature_view.creature_class_presentation;
    EXPECT_EQ(classes.status, ObjectDetailsStatus::invalid_data);
    EXPECT_NE(classes.diagnostic.find("repeated Classes slot"), classes.diagnostic.npos);
    EXPECT_NE(classes.diagnostic.find("[client/classes-demand]"), classes.diagnostic.npos);
    EXPECT_TRUE(classes.rows.empty());
    EXPECT_TRUE(applied.empty());
    pump();
    for (int i = 0; i < 5; ++i) {
        EXPECT_EQ(advance(), Phase::failed);
    }
    EXPECT_EQ(opens.size(), 1u);
}

TEST_F(ClientBrowserClasses, EmptyReplyIsACompleteReadonlyPresentation)
{
    empty = true;
    ASSERT_TRUE(begin());
    finish();
    ASSERT_FALSE(HasFatalFailure());
    EXPECT_EQ(widget.creature_view.creature_class_presentation.status, ObjectDetailsStatus::ready);
    EXPECT_TRUE(widget.creature_view.creature_class_presentation.rows.empty());
    EXPECT_EQ(applied.size(), 1u);
}

TEST_F(ClientBrowserClasses, SourceAndManifestInvalidationReleaseOnlyTheWidget)
{
    ASSERT_TRUE(begin());
    finish();
    const auto scene = viewport.scene_generation();
    ++views.rows[0].accepted.key.context.sequence;
    EXPECT_EQ(advance(), Phase::failed);
    EXPECT_TRUE(widget.creature_view.creature_class_presentation.rows.empty());
    EXPECT_EQ(viewport.scene_generation(), scene);
    EXPECT_EQ(widget.object_title, "Root title");
    pump();
    --views.rows[0].accepted.key.context.sequence;
    ASSERT_TRUE(begin());
    ++std::get<PropsetManifestView>(views.rows[12].snapshot).manifest.generation;
    EXPECT_EQ(advance(), Phase::failed);
    EXPECT_EQ(opens.size(), 1u);
}

TEST_F(ClientBrowserClasses, RulesManifestInvalidationRetiresNumericClassRows)
{
    ASSERT_TRUE(begin());
    finish();
    ASSERT_FALSE(HasFatalFailure());
    const auto scene = viewport.scene_generation();
    views.rows[18].phase = BrowserViewPhase::invalid;
    EXPECT_EQ(advance(), Phase::failed);
    EXPECT_TRUE(widget.creature_view.creature_class_presentation.rows.empty());
    EXPECT_EQ(viewport.scene_generation(), scene);
    EXPECT_EQ(widget.object_title, "Root title");
}

TEST_F(ClientBrowserClasses, CapacityAndAcknowledgmentLeasesFailWithoutAutomaticReopen)
{
    ASSERT_TRUE(begin());
    views.outgoing.push_back("occupied");
    EXPECT_EQ(advance(), Phase::loading);
    EXPECT_EQ(demand.request, 0u);
    now += view_transfer_lease_ms;
    EXPECT_EQ(advance(), Phase::failed);
    views.outgoing.clear();
    ASSERT_TRUE(begin());
    ready();
    ASSERT_EQ(advance(), Phase::installed);
    ASSERT_EQ(row().phase, BrowserViewPhase::applying);
    now += view_transfer_lease_ms;
    EXPECT_EQ(advance(), Phase::failed);
    EXPECT_EQ(opens.size(), 1u);
    EXPECT_TRUE(widget.creature_view.creature_class_presentation.rows.empty());
}

TEST_F(ClientBrowserClasses, ReconnectAndNewPublicationCannotBeClearedByOldDemand)
{
    ASSERT_TRUE(begin());
    finish();
    ++widget.creature_view.creature_class_publication;
    widget.creature_view.creature_class_presentation.text = "new publisher";
    session.directory = "session-two";
    const auto previous = views.outgoing.size();
    ASSERT_TRUE(cancel());
    EXPECT_EQ(views.outgoing.size(), previous);
    EXPECT_EQ(widget.creature_view.creature_class_presentation.text, "new publisher");
}

TEST_F(ClientBrowserClasses, ForeignReusedRequestRequiresResetAndDoesNotCloseIt)
{
    ASSERT_TRUE(begin());
    finish();
    row().parent = 999;
    EXPECT_FALSE(cancel());
    EXPECT_EQ(demand.phase, Phase::reset_required);
    EXPECT_TRUE(views.outgoing.empty());
    EXPECT_EQ(row().phase, BrowserViewPhase::live);
}

TEST_F(ClientBrowserClasses, ServerRejectionReportsFailureWithoutAnAppliedReplyOrRetry)
{
    ASSERT_TRUE(begin());
    ASSERT_EQ(advance(), Phase::loading);
    std::array<std::string, 1> outgoing;
    ASSERT_TRUE(next_browser_view_messages(views, outgoing, now, error));
    const std::string_view bytes = outgoing[0];
    ViewInterestMessage reply;
    ASSERT_TRUE(decode_view_interests({&bytes, 1}, {&reply, 1}, error)) << error;
    reply.op = ViewInterestOp::rejected;
    reply.status = ViewInterestStatus::denied;
    reply.records.clear();
    reply.source_sequence = 0;
    receive(reply);
    ASSERT_FALSE(HasFatalFailure());
    EXPECT_EQ(advance(), Phase::failed);
    EXPECT_EQ(widget.creature_view.creature_class_presentation.status, ObjectDetailsStatus::invalid_data);
    EXPECT_FALSE(demand.diagnostic.empty());
    pump();
    EXPECT_TRUE(applied.empty());
    EXPECT_EQ(advance(), Phase::failed);
    EXPECT_TRUE(views.outgoing.empty());
}

TEST_F(ClientBrowserClasses, OldConsumerCannotClearNewPublicationInTheSameSession)
{
    ASSERT_TRUE(begin());
    finish();
    auto previous = std::move(demand);
    demand = {};
    ASSERT_TRUE(begin());
    const auto publication = demand.publication;
    ASSERT_NE(publication, previous.publication);
    ASSERT_TRUE(cancel_browser_classes(session, views, widget, now, previous, error));
    EXPECT_EQ(widget.creature_view.creature_class_publication, publication);
    EXPECT_EQ(widget.creature_view.creature_class_presentation.diagnostic, "Loading Classes...");
    pump();
    finish();
    ASSERT_FALSE(HasFatalFailure());
    EXPECT_EQ(opens.size(), 2u);
    EXPECT_EQ(closed.size(), 1u);
}

TEST_F(ClientBrowserClasses, DisconnectAndTabReplacementRetireDemandWithoutNativeFallback)
{
    ASSERT_TRUE(begin());
    session.phase = BrowserPhase::failed;
    EXPECT_EQ(advance(), Phase::failed);
    EXPECT_TRUE(views.outgoing.empty());
    EXPECT_EQ(widget.object_title, "Root title");
    session.phase = BrowserPhase::ready;
    ASSERT_TRUE(begin());
    workspace.active_tab()->detail = "replaced.caf.json";
    EXPECT_EQ(advance(), Phase::idle);
    EXPECT_TRUE(widget.creature_view.creature_class_presentation.read_only);
    EXPECT_TRUE(widget.creature_view.creature_class_presentation.rows.empty());
    EXPECT_TRUE(views.outgoing.empty());
}

TEST_F(ClientBrowserClasses, FullControlQueueRequiresResetAfterReleasingTheWidget)
{
    ASSERT_TRUE(begin());
    finish();
    for (size_t i = 0; i < views.rows.size(); ++i) {
        views.outgoing.push_back("occupied");
    }
    EXPECT_FALSE(cancel());
    EXPECT_EQ(demand.phase, Phase::reset_required);
    EXPECT_TRUE(widget.creature_view.creature_class_presentation.rows.empty());
    EXPECT_TRUE(widget.creature_view.creature_class_presentation.read_only);
    EXPECT_EQ(views.outgoing.size(), views.rows.size());
}
class ClientClassRecords : public ::testing::Test {
protected:
    const ObjectHandle owner{ObjectID{500}, ObjectType::creature, 1};
    PropsetManifest manifest;
    ViewInterestMessage request;
    InformationRecordsView input;
    CreatureClassPresentationSnapshot output;
    std::string error;
    void SetUp() override
    {
        manifest.world = 7;
        manifest.generation = 9;
        PropsetSchema schema{"demo.Progression", ObjectType::creature, {}};
        for (const auto* name : {"identities", "levels"}) {
            schema.fields.push_back({name, smalls::PropsetPrimitive::integer, smalls::PropsetFieldShape::fixed_array,
                8, 8, {{PropsetTypeKind::primitive, "int"}}});
        }
        manifest.schemas.push_back(std::move(schema));
        PropsetInformationView view;
        view.name = "progression";
        view.records.clients = 2;
        view.records.schema = "demo.ClassRow";
        for (const auto* name : {"slot", "class_id", "level", "minimum", "maximum", "choice_property", "choice_current"}) {
            view.records.columns.push_back({name, "int", "int", smalls::DataValueType::integer});
        }
        view.records.columns.push_back({"editable", "bool", "bool", smalls::DataValueType::boolean});
        view.records.columns.push_back({"removable", "bool", "bool", smalls::DataValueType::boolean});
        for (const auto* name : {"label", "schema", "level_field", "identity_field", "choice_source"}) {
            view.records.columns.push_back({name, "string", "string", smalls::DataValueType::string});
        }
        manifest.views.push_back(std::move(view));
        manifest.views.push_back(class_choice_provider());
        request = {ViewInterestOp::open, {ViewKind::information_records, {7, 0, 0}}, 3};
        request.object = owner;
        request.source_sequence = 1;
        request.propset_generation = 9;
        request.manifest_subscription = 2;
        request.catalogue_generation = 4;
        request.records = {{owner, 1, 2, {}}};
        InformationRecordPage page;
        page.integers = {0, 3, 42, 999, 7, 20, 1, 1, 60, 60, 1, 4, 0, 0};
        page.booleans = {1, 0, 1, 0};
        page.strings = {"Scholar <A>", "Unknown", "demo.Progression", "demo.Progression",
            "levels", "levels", "identities", "identities", "slot_choices", "slot_choices"};
        input = {{7, 3, 1}, owner, 9, 2, 4, {{request.records[0], 2, {page}}}};
    }
    bool build() { return build_received_class_presentations(manifest, request, input, {&output, 1}, error); }
};

TEST_F(ClientClassRecords, ResolvesReceivedFieldsAndPreservesSparseNumericRows)
{
    ASSERT_TRUE(build()) << error;
    ASSERT_EQ(output.rows.size(), 2u);
    EXPECT_TRUE(output.read_only);
    EXPECT_EQ(output.object, owner);
    const auto& first = output.rows[0];
    EXPECT_EQ(first.slot, 0);
    EXPECT_EQ(first.class_id, 42);
    EXPECT_EQ(first.level, 7);
    EXPECT_EQ(first.minimum_level, 1);
    EXPECT_EQ(first.maximum_level, 60);
    EXPECT_EQ(first.authored_schema, 1u);
    EXPECT_EQ(first.authored_level_field, 2u);
    EXPECT_EQ(first.authored_identity_field, 1u);
    EXPECT_TRUE(first.level_editable);
    EXPECT_TRUE(first.removable);
    EXPECT_EQ(first.choice_source, 2u);
    EXPECT_EQ(first.choice_property, 1);
    EXPECT_EQ(first.choice_current, 0);
    EXPECT_EQ(output.text_view(first.label), "Scholar <A>");
    EXPECT_EQ(output.text_view(first.value), "7");
    EXPECT_EQ(output.rows[1].slot, 3);
    EXPECT_FALSE(output.rows[1].level_editable);
    EXPECT_FALSE(output.rows[1].removable);
}

TEST_F(ClientClassRecords, EmptySlotsAreAvailableWithoutVisibleRows)
{
    auto& page = input.results[0].pages[0];
    page.integers[2] = page.integers[3] = -1;
    page.integers[4] = page.integers[5] = 0;
    page.booleans = {0, 0, 0, 0};
    ASSERT_TRUE(build()) << error;
    EXPECT_TRUE(output.rows.empty());
    ASSERT_EQ(output.available_slots.size(), 2u);
    EXPECT_EQ(output.available_slots[1].slot, 3);
    EXPECT_EQ(output.available_slots[1].choice_property, 4);
    const auto original = input;
    for (int mode = 0; mode < 5; ++mode) {
        input = original;
        auto& invalid = input.results[0].pages[0];
        if (mode == 0) { invalid.integers[1] = 0; }
        if (mode == 1) { invalid.integers[4] = 1; }
        if (mode == 2) { invalid.booleans[0] = 1; }
        if (mode == 3) { invalid.strings[8] = "absent"; }
        if (mode == 4) { invalid.integers[10] = 0; }
        EXPECT_FALSE(build()) << mode;
        EXPECT_TRUE(output.rows.empty());
        ASSERT_EQ(output.available_slots.size(), 2u);
    }
}

TEST_F(ClientClassRecords, InvalidBindingsAndValuesPreservePublishedOutput)
{
    ASSERT_TRUE(build()) << error;
    const auto text = output.text;
    const auto pristine = input;
    for (int mode = 0; mode < 6; ++mode) {
        SCOPED_TRACE(mode);
        input = pristine;
        auto& page = input.results[0].pages[0];
        if (mode == 0) { page.integers[1] = 0; }
        if (mode == 1) { page.integers[0] = 8; }
        if (mode == 2) { page.strings[4] = "missing"; }
        if (mode == 3) { page.strings[4] = "identities"; }
        if (mode == 4) { page.integers[6] = 61; }
        if (mode == 5) { page.integers.pop_back(); }
        EXPECT_FALSE(build());
        EXPECT_FALSE(error.empty());
        EXPECT_EQ(output.text, text);
        ASSERT_EQ(output.rows.size(), 2u);
        EXPECT_EQ(output.rows[0].level, 7);
    }
}

} // namespace
