#include "browser_appearance.hpp"
#include "object_workbench_view.hpp"
#include "ui_v1.hpp"
#include "workspace.hpp"

#include <nw/kernel/Kernel.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/render/viewer/area_render_scene.hpp>
#include <nw/util/scope_exit.hpp>

#include <gtest/gtest.h>

namespace {
using namespace nw;
using namespace nw::toolset;
using namespace nw::server;
namespace viewer = nw::render::viewer;
using Phase = BrowserAppearancesPhase;

class ClientBrowserAppearances : public ::testing::Test {
protected:
    BrowserSession session;
    BrowserViews views;
    BrowserAreaPresentation presentation;
    std::string active_path = "selected.caf.json";
    BrowserAppearances demand;
    ObjectWorkbenchViewState widget;
    WorkspaceState workspace;
    viewer::PreviewRenderResources resources{nullptr};
    viewer::ViewerSession viewport{resources};
    const ObjectHandle area{ObjectID{100}, ObjectType::area, 1};
    ObjectHandle owner{ObjectID{500}, ObjectType::creature, 1};
    const ObjectHandle other{ObjectID{501}, ObjectType::creature, 1};
    const ObjectHandle door{ObjectID{502}, ObjectType::door, 1};
    const ObjectHandle placeable{ObjectID{503}, ObjectType::placeable, 1};
    std::vector<WorkbenchAppearanceBinding> bindings{
        {WorkbenchAppearanceRole::fields, "form", {"key", "number", "caption", "asset", "origin", "exists"}, {"locale"}, {"primary", "first", "second"}},
        {WorkbenchAppearanceRole::colors, "tints", {"channel", "caption", "index", "table"}, {}, {}},
        {WorkbenchAppearanceRole::parts, "limbs", {"index", "caption", "mesh"}, {}, {}}};
    std::string error;
    uint64_t now = 100, subscription = 3;
    std::vector<ViewInterestMessage> opens, applied, closed;
    std::vector<ViewSendState> senders;
    static smalls::RecordColumn column(std::string name, smalls::DataValueType type)
    {
        const std::string label = type == smalls::DataValueType::integer ? "int" : type == smalls::DataValueType::boolean ? "bool"
                                                                                                                          : "string";
        return {std::move(name), label, label, type};
    }
    void scene()
    {
        auto value = std::make_unique<viewer::PreviewScene>();
        value->is_area = true;
        value->owns_root_object = false;
        value->external_object_identities = true;
        value->area_objects = {owner, other, door, placeable};
        value->area_render_scene = std::make_unique<viewer::AreaRenderScene>();
        ASSERT_TRUE(viewport.install_prepared_area(value, "selected.caf.json"));
        presentation = {.area_request = 1, .context = {7, 1, 1}, .catalog_generation = 1, .service_generation = kernel::services().generation(), .scene_generation = viewport.scene_generation(), .session_directory = session.directory, .area = area};
    }
    void select(ObjectHandle object)
    {
        if (presentation.area.type == ObjectType::area) { ASSERT_TRUE(viewport.set_area_object_selection(object)); }
        const ObjectInspection root{{object}, {{"Group", "Property", "Root details retained"}}};
        ASSERT_TRUE(publish_object_workbench_inspections({&root, 1}, "Root title retained", widget, workspace, error)) << error;
        widget.object_workbench_surface = ObjectWorkbenchSurface::appearance;
    }
    void SetUp() override
    {
        kernel::services().start();
        ui_v1_host().reset();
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
        snapshot.view.objects = {{.object = owner}, {.object = other}, {.object = door}, {.object = placeable}};
        views.rows[0] = {.phase = BrowserViewPhase::live, .kind = ViewKind::area, .resource = 1, .request = 1, .accepted = {ViewInterestOp::accepted, {ViewKind::area, context}, 1, area}, .snapshot = snapshot};
        using T = smalls::DataValueType;
        PropsetManifestView metadata{{7, 2, 1}, {7, 2, {}, {{"form", {}, 0, {3, "other.Form", {column("key", T::string), column("number", T::integer), column("caption", T::string), column("asset", T::string), column("origin", T::string), column("exists", T::boolean)}, {"locale"}}}, {"limbs", {}, 0, {3, "other.Limb", {column("index", T::integer), column("caption", T::string), column("mesh", T::integer)}, {}}}, {"tints", {}, 0, {3, "other.Tint", {column("channel", T::integer), column("caption", T::string), column("index", T::integer), column("table", T::integer)}, {}}}}}};
        ASSERT_TRUE(validate_propset_manifests({&metadata.manifest, 1}, error)) << error;
        ViewInterestMessage accepted{ViewInterestOp::accepted, {ViewKind::propset_manifest, metadata.context}, 2};
        accepted.propset_generation = 2;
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
        select(owner);
        EXPECT_FALSE(kernel::objects().valid(owner));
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
        workspace.open_or_replace_tab("preview:" + active_path, "Selected", WorkspaceTabKind::preview, active_path);
        ASSERT_TRUE(install_browser_object_presentation(session, views, 1, presentation, now, error)) << error;
    }
    void TearDown() override
    {
        clear_active_appearances(widget.appearance_view);
        ui_v1_host().reset();
        viewport.clear();
        views = {};
    }
    bool begin() { return begin_browser_appearances(session, views, viewport, presentation, widget, workspace, 2, 3, bindings, now, demand, error); }
    Phase advance() { return advance_browser_appearances(session, views, viewport, presentation, widget, workspace, ++now, demand); }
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
    void send(const ViewInterestMessage& open)
    {
        opens.push_back(open);
        const auto found = std::ranges::find(views.rows, open.request, &BrowserView::request);
        ASSERT_NE(found, views.rows.end());
        const bool cancelled = found->cancelled;
        ASSERT_EQ(open.key.kind, ViewKind::information_records);
        ViewInterestMessage accepted{ViewInterestOp::accepted, {open.key.kind, {7, ++subscription, 1}}, open.request, open.area};
        accepted.object = open.object;
        accepted.propset_generation = open.propset_generation;
        accepted.manifest_subscription = open.manifest_subscription;
        accepted.catalogue_generation = open.catalogue_generation;
        receive(accepted);
        if (cancelled) { return; }
        InformationRecordsView records{accepted.key.context, view_scope(accepted), 2, 2, 77, {}};
        for (const auto& selected : open.records) {
            InformationRecordPage page;
            if (selected.view == 1) {
                page.integers = {17};
                page.strings = {"primary", "Remote <appearance>", "chosen_model", "Remote source"};
                page.booleans = {1};
            } else if (selected.view == 2) {
                page.integers = {10, 7};
                page.strings = {"Remote head"};
            } else if (selected.view == 4) {
                page.integers = {4, 9, 1};
                page.strings = {"Remote layer", "Variation 9"};
                page.booleans = {1, 0};
            } else if (selected.view == 5) {
                page.integers = {4, 0, 17, 255, 0};
                page.strings = {"Remote cloth"};
                page.booleans = {1};
            } else {
                ASSERT_EQ(selected.view, 3);
                page.integers = {0, 175, 0};
                page.strings = {"Remote skin"};
            }
            records.results.push_back({selected, 1, {std::move(page)}});
        }
        ViewSnapshot snapshot = std::move(records);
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
                    EXPECT_EQ(demand.phase, Phase::installed);
                    EXPECT_TRUE(appearance_presentations_current(widget.appearance_view));
                    EXPECT_EQ(widget.appearance_view.appearance_publication, demand.publication);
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
    BrowserView& row(uint64_t id)
    {
        auto found = std::ranges::find(views.rows, id, &BrowserView::request);
        EXPECT_NE(found, views.rows.end());
        return found != views.rows.end() ? *found : views.rows[0];
    }
    void ready()
    {
        ASSERT_EQ(advance(), Phase::loading);
        ASSERT_NE(demand.request, 0u);
        for (int i = 0; i < 30 && row(demand.request).phase != BrowserViewPhase::ready; ++i) {
            ++now;
            pump();
            if (HasFatalFailure()) { return; }
        }
        ASSERT_EQ(row(demand.request).phase, BrowserViewPhase::ready);
    }
    void finish()
    {
        for (int i = 0; i < 50; ++i) {
            const auto phase = advance();
            ASSERT_NE(phase, Phase::failed) << demand.diagnostic;
            ASSERT_NE(phase, Phase::reset_required) << demand.diagnostic;
            pump();
            if (HasFatalFailure()) { return; }
            if (phase == Phase::installed && row(demand.request).phase == BrowserViewPhase::live && views.outgoing.empty()) { return; }
        }
        FAIL() << "Appearance did not finish";
    }
};

class ClientNestedAppearances : public ClientBrowserAppearances, public ::testing::WithParamInterface<bool> {
protected:
    const ObjectHandle item{ObjectID{700}, ObjectType::item, 1};
    void SetUp() override
    {
        ClientBrowserAppearances::SetUp();
        using T = smalls::DataValueType;
        auto& manifest = std::get<PropsetManifestView>(views.rows[12].snapshot).manifest;
        manifest.views.push_back({"visual_parts", {}, 0, {3, "another.Piece", {column("part", T::integer), column("caption", T::string), column("value", T::integer), column("description", T::string), column("tinted", T::boolean), column("split", T::boolean), column("reset", T::integer)}, {}}});
        manifest.views.push_back({"visual_tints", {}, 0, {3, "another.Paint", {column("part", T::integer), column("channel", T::integer), column("caption", T::string), column("value", T::integer), column("stored", T::integer), column("palette", T::integer), column("inherited", T::boolean)}, {}}});
        bindings.push_back({WorkbenchAppearanceRole::item_parts, "visual_parts", {"part", "caption", "value", "description", "tinted", "split", "reset"}, {}, {}});
        bindings.push_back({WorkbenchAppearanceRole::item_colors, "visual_tints", {"part", "channel", "caption", "value", "stored", "palette", "inherited"}, {}, {}});
        WorkspaceInventoryPage page{7, {owner, 0}, 1, 10, 6};
        if (GetParam()) {
            page.equipment[0] = item;
        } else {
            page.items = {{item, 23, 0, 0, 1, 1}};
        }
        const ViewContext context{7, 4, 1};
        views.rows[14] = {.phase = BrowserViewPhase::live, .kind = ViewKind::inventory_pages, .request = 4, .parent = 1, .requested_scope = area, .inventory_selections = {page.selection}, .accepted = {ViewInterestOp::accepted, {ViewKind::inventory_pages, context}, 4, area}, .snapshot = InventoryPageSnapshot{context, area, {page}}};
        session.sequence = views.last_request = views.last_subscription = subscription = 4;
        const ObjectInspection root{{item}, {{"Item", "Name", "Remote Item"}}};
        ASSERT_TRUE(publish_object_workbench_inspections({&root, 1}, "Remote Item", widget, workspace, error));
        widget.object_workbench_surface = ObjectWorkbenchSurface::appearance;
    }
    bool begin_nested() { return begin_browser_appearances(session, views, viewport, presentation, widget, workspace, 2, 3, bindings, now, demand, error, 4); }
};

TEST_P(ClientNestedAppearances, InstallsBothRolesWithoutMovingPlacedSelectionAndClosesOnlyTheChild)
{
    const auto count = kernel::objects().object_count();
    ASSERT_TRUE(begin_nested()) << error;
    ASSERT_NO_FATAL_FAILURE(finish());
    ASSERT_TRUE(widget.appearance_view.received);
    EXPECT_EQ(widget.appearance_view.received->object, item);
    ASSERT_EQ(widget.appearance_view.received->item_parts.size(), 1u);
    EXPECT_EQ(widget.appearance_view.received->item_parts[0].value, 9);
    ASSERT_EQ(widget.appearance_view.received->item_colors.size(), 1u);
    EXPECT_TRUE(widget.appearance_view.received->item_colors[0].inherited);
    EXPECT_EQ(viewport.active_object(), owner);
    EXPECT_EQ(row(demand.request).inventory_request, 4u);
    EXPECT_EQ(opens.size(), 1u);
    EXPECT_EQ(opens[0].records.size(), 2u);
    const auto sequence = session.sequence;
    for (int i = 0; i < 30; ++i) {
        EXPECT_EQ(advance(), Phase::installed);
    }
    EXPECT_EQ(session.sequence, sequence);
    EXPECT_EQ(kernel::objects().object_count(), count);
    widget.object_workbench_surface = ObjectWorkbenchSurface::details;
    EXPECT_EQ(advance(), Phase::idle);
    pump();
    EXPECT_FALSE(widget.appearance_view.received);
    EXPECT_EQ(row(4).phase, BrowserViewPhase::live);
    ASSERT_EQ(closed.size(), 1u);
    EXPECT_NE(closed[0].request, 4u);
}

TEST_P(ClientNestedAppearances, InvalidatedPageClearsRowsWithoutRetryAndForeignPreflightPreservesTheView)
{
    ASSERT_TRUE(begin_nested()) << error;
    ASSERT_NO_FATAL_FAILURE(finish());
    const auto request = demand.request;
    const auto publication = widget.appearance_view.appearance_publication;
    auto& page = std::get<InventoryPageSnapshot>(row(4).snapshot).pages[0];
    page.items.clear();
    page.equipment = {};
    EXPECT_FALSE(begin_nested());
    EXPECT_EQ(demand.request, request);
    EXPECT_EQ(widget.appearance_view.appearance_publication, publication);
    row(4).phase = BrowserViewPhase::invalid;
    EXPECT_EQ(advance(), Phase::failed);
    EXPECT_FALSE(widget.appearance_view.received);
    EXPECT_FALSE(widget.appearance_view.appearance_diagnostic.empty());
    const auto sequence = session.sequence;
    for (int i = 0; i < 30; ++i) {
        EXPECT_EQ(advance(), Phase::failed);
    }
    EXPECT_EQ(session.sequence, sequence);
}
TEST_P(ClientNestedAppearances, InvalidItemRowsNeverPublishOrAcknowledge)
{
    for (int invalid = 0; invalid < 10; ++invalid) {
        SCOPED_TRACE(invalid);
        ASSERT_TRUE(begin_nested()) << error;
        ASSERT_NO_FATAL_FAILURE(ready());
        auto& received = std::get<InformationRecordsView>(row(demand.request).snapshot);
        auto& part = received.results[0].pages[0];
        auto& color = received.results[1].pages[0];
        switch (invalid) {
        case 0:
            part.integers[0] = -1;
            break;
        case 1:
            part.integers[1] = 256;
            break;
        case 2:
            part.integers[2] = -1;
            break;
        case 3:
            color.integers[2] = 176;
            break;
        case 4:
            color.integers[3] = 256;
            break;
        case 5:
            color.integers[4] = 3;
            break;
        case 6:
            color.integers[0] = 5;
            break;
        case 7:
            color.strings[0].push_back('\0');
            break;
        case 8:
            received.results[1].selection.owner = other;
            break;
        case 9:
            ++received.context.sequence;
            break;
        }
        EXPECT_EQ(advance(), Phase::failed) << demand.diagnostic;
        EXPECT_FALSE(widget.appearance_view.received);
        EXPECT_FALSE(widget.appearance_view.appearance_diagnostic.empty());
        EXPECT_TRUE(applied.empty());
        ASSERT_TRUE(cancel_browser_appearances(session, views, widget, now, demand, error)) << error;
        ASSERT_NO_FATAL_FAILURE(pump());
        EXPECT_EQ(row(4).phase, BrowserViewPhase::live);
    }
}
INSTANTIATE_TEST_SUITE_P(SelectedPage, ClientNestedAppearances, ::testing::Bool());

TEST_F(ClientBrowserAppearances, CompleteBatchPublishesBeforeAppliedAndInstalledFramesDoNoAcquisition)
{
    const auto count = kernel::objects().object_count();
    const auto epoch = object_mutation_state().epoch;
    EXPECT_EQ(advance(), Phase::idle);
    EXPECT_TRUE(views.outgoing.empty());
    ASSERT_TRUE(begin()) << error;
    EXPECT_FALSE(widget.appearance_view.received);
    EXPECT_TRUE(widget.appearance_view.external);
    ASSERT_NO_FATAL_FAILURE(ready());
    EXPECT_TRUE(applied.empty());
    EXPECT_FALSE(widget.appearance_view.received);
    ASSERT_NO_FATAL_FAILURE(finish());
    ASSERT_TRUE(widget.appearance_view.received);
    EXPECT_EQ(widget.appearance_view.received->fields[0]->name, "Remote <appearance>");
    EXPECT_EQ(widget.appearance_view.received->colors[0].value, 175);
    EXPECT_EQ(widget.appearance_view.received->parts[0].label, "Remote head");
    EXPECT_EQ(opens.size(), 1u);
    EXPECT_EQ(opens[0].records.size(), 3u);
    EXPECT_EQ(applied.size(), 1u);
    EXPECT_TRUE(closed.empty());
    const auto publication = demand.publication;
    const auto sequence = session.sequence;
    now += view_transfer_lease_ms * 2;
    for (int i = 0; i < 100; ++i) {
        EXPECT_EQ(advance(), Phase::installed);
    }
    EXPECT_EQ(widget.appearance_view.appearance_publication, publication);
    EXPECT_EQ(session.sequence, sequence);
    EXPECT_TRUE(views.outgoing.empty());
    EXPECT_EQ(kernel::objects().object_count(), count);
    EXPECT_EQ(object_mutation_state().epoch, epoch);
    EXPECT_EQ(workspace.undo_count(), 0u);
    EXPECT_FALSE(workspace.active_tab()->dirty);
    EXPECT_EQ(widget.object_title, "Root title retained");
    widget.appearance_view.received->candidate_source = 4;
    BrowserIntegerEdit edit;
    edit.publication = demand.publication;
    edit.choice = BrowserIntegerChoiceLease{4, 7, 17};
    edit.rows = {{{owner, 1, 1}, 17, 19}};
    EXPECT_TRUE(current_browser_appearance_edits(edit, demand, widget, workspace));
    ++edit.publication;
    EXPECT_FALSE(current_browser_appearance_edits(edit, demand, widget, workspace));
    --edit.publication;
    edit.rows[0].target.owner = other;
    EXPECT_FALSE(current_browser_appearance_edits(edit, demand, widget, workspace));
    edit.rows.clear();
    edit.choice->property = 0; // Candidate property identity comes from the profile.
    edit.candidate = BrowserRecordCandidate{};
    edit.candidate->selections = {{owner, 4, 2, {19, 0}}};
    EXPECT_TRUE(current_browser_appearance_edits(edit, demand, widget, workspace));
    ++edit.choice->current;
    EXPECT_FALSE(current_browser_appearance_edits(edit, demand, widget, workspace));
    --edit.choice->current;
    ASSERT_TRUE(close_browser_views(views, {&demand.request, 1}, now, error)) << error;
    demand.request = 0;
    demand.subscription_released = true;
    ASSERT_EQ(advance(), Phase::installed);
    pump();
    ASSERT_EQ(advance(), Phase::installed);
    EXPECT_EQ(opens.size(), 1u); // Candidate reuses the released slot, not a second baseline.
    EXPECT_EQ(widget.appearance_view.appearance_publication, publication);
}

TEST_F(ClientBrowserAppearances, DoorAndPlaceableUseSingleSourceOnTheSamePath)
{
    for (const auto object : {door, placeable}) {
        ASSERT_TRUE(cancel_browser_appearances(session, views, widget, now, demand, error)) << error;
        pump();
        select(object);
        ASSERT_TRUE(begin()) << error;
        ASSERT_NO_FATAL_FAILURE(finish());
        ASSERT_EQ(opens.back().records.size(), 1u);
        EXPECT_EQ(opens.back().records[0].owner, object);
        EXPECT_EQ(widget.appearance_view.received->object, object);
        EXPECT_EQ(widget.appearance_view.received->fields[0]->model, "chosen_model");
        EXPECT_TRUE(widget.appearance_view.received->parts.empty());
    }
}

TEST_F(ClientBrowserAppearances, NativeHandleCollisionDoesNotReadOrMutateTheLocalObject)
{
    auto* local = kernel::objects().make<Creature>();
    ASSERT_NE(local, nullptr);
    owner = local->handle();
    const auto cleanup_local = scope_exit([&] { kernel::objects().destroy(owner); });
    std::get<AreaViewSnapshot>(views.rows[0].snapshot).view.objects[0].object = owner;
    scene();
    select(owner);
    const auto count = kernel::objects().object_count();
    const auto epoch = object_mutation_state().epoch;
    ASSERT_TRUE(begin()) << error;
    ASSERT_NO_FATAL_FAILURE(finish());
    EXPECT_EQ(widget.appearance_view.received->fields[0]->name, "Remote <appearance>");
    EXPECT_EQ(kernel::objects().object_count(), count);
    EXPECT_EQ(object_mutation_state().epoch, epoch);
}

TEST_F(ClientBrowserAppearances, CancelBeforeAcceptanceDrainsLateIdentityAndReplacementLanguage)
{
    ASSERT_TRUE(begin()) << error;
    ASSERT_EQ(advance(), Phase::loading);
    const auto messages = drain();
    ASSERT_EQ(messages.size(), 1u);
    const std::string_view bytes = messages[0];
    ViewInterestMessage old;
    ASSERT_TRUE(decode_view_interests({&bytes, 1}, {&old, 1}, error)) << error;
    ASSERT_TRUE(cancel_browser_appearances(session, views, widget, now, demand, error)) << error;
    EXPECT_TRUE(widget.appearance_view.external);
    EXPECT_FALSE(widget.appearance_view.received);
    select(other);
    widget.toolset_language = LanguageID::french;
    ASSERT_TRUE(begin()) << error;
    EXPECT_EQ(advance(), Phase::loading);
    EXPECT_EQ(demand.request, 0u);
    send(old);
    pump();
    ASSERT_NO_FATAL_FAILURE(finish());
    EXPECT_EQ(widget.appearance_view.received->object, other);
    EXPECT_EQ(opens.back().records[0].arguments, (std::vector<int32_t>{int32_t(LanguageID::french)}));
    EXPECT_EQ(applied.size(), 1u);
    ASSERT_EQ(closed.size(), 1u);
    EXPECT_EQ(closed[0].request, old.request);
}

class ClientBrowserAppearancesInvalidation : public ClientBrowserAppearances, public ::testing::WithParamInterface<int> { };
TEST_P(ClientBrowserAppearancesInvalidation, ReplacementClearsOnlyOwnedRowsAndNeverRetries)
{
    ASSERT_TRUE(begin()) << error;
    ASSERT_NO_FATAL_FAILURE(finish());
    bool navigation = false;
    switch (GetParam()) {
    case 0:
        session.phase = BrowserPhase::failed;
        break;
    case 1:
        ++session.dependencies.world;
        break;
    case 2:
        ++session.generation;
        break;
    case 3:
        session.directory = "session-two";
        break;
    case 4:
        ++views.rows[0].accepted.key.context.sequence;
        break;
    case 5:
        views.rows[0].phase = BrowserViewPhase::invalid;
        break;
    case 6:
        views.rows[12].phase = BrowserViewPhase::invalid;
        break;
    case 7:
        views.rows[18].phase = BrowserViewPhase::invalid;
        break;
    case 8:
        viewport.clear();
        break;
    case 9:
        widget.toolset_language = LanguageID::french;
        navigation = true;
        break;
    case 10:
        workspace.open_area_tab("replacement.caf.json", "Replacement");
        navigation = true;
        break;
    case 11:
        workspace.read_only = false;
        navigation = true;
        break;
    case 12:
        ASSERT_TRUE(viewport.set_area_object_selection(other));
        break;
    case 13:
        views.capabilities &= ~read_information_views;
        break;
    case 14:
        kernel::services().shutdown();
        kernel::services().start();
        break;
    case 15:
        widget.object_workbench_surface = ObjectWorkbenchSurface::details;
        navigation = true;
        break;
    case 16:
        row(demand.request).phase = BrowserViewPhase::invalid;
        break;
    case 17:
        ++views.rows[12].accepted.key.context.subscription;
        break;
    case 18:
        ui_v1_host().reset();
        break;
    case 19:
        views.discovered = false;
        break;
    }
    const auto expected = navigation ? Phase::idle : Phase::failed;
    EXPECT_EQ(advance(), expected) << demand.diagnostic;
    EXPECT_FALSE(widget.appearance_view.received);
    EXPECT_TRUE(widget.appearance_view.external);
    EXPECT_EQ(widget.object_title, "Root title retained");
    const auto sequence = session.sequence;
    for (int i = 0; i < 3; ++i) {
        EXPECT_EQ(advance(), expected);
    }
    EXPECT_EQ(session.sequence, sequence);
}
INSTANTIATE_TEST_SUITE_P(SelectedAppearance, ClientBrowserAppearancesInvalidation, ::testing::Range(0, 20));

class ClientBrowserAppearancesMalformed : public ClientBrowserAppearances, public ::testing::WithParamInterface<int> { };
TEST_P(ClientBrowserAppearancesMalformed, BadCompleteRepliesNeverPublishOrAcknowledgeAndFailureIsVisible)
{
    ASSERT_TRUE(begin()) << error;
    ASSERT_NO_FATAL_FAILURE(ready());
    auto& received = std::get<InformationRecordsView>(row(demand.request).snapshot);
    switch (GetParam()) {
    case 0:
        received.results[0].pages[0].strings[1].push_back('\0');
        break;
    case 1:
        received.results[0].selection.owner = other;
        break;
    case 2:
        ++received.context.sequence;
        break;
    case 3:
        received.results[0].selection.arguments[0] = int32_t(LanguageID::french);
        break;
    case 4:
        received.results[1].pages[0].integers[1] = 176;
        break;
    case 5:
        received.results.pop_back();
        break;
    }
    EXPECT_EQ(advance(), Phase::failed) << demand.diagnostic;
    EXPECT_FALSE(widget.appearance_view.received);
    EXPECT_TRUE(widget.appearance_view.external);
    EXPECT_FALSE(widget.appearance_view.appearance_diagnostic.empty());
    std::string markup;
    append_appearance_catalog_field_markup(markup, widget.appearance_view, AppearanceEditorField::appearance);
    EXPECT_NE(markup.find("property_tree_empty error"), std::string::npos);
    EXPECT_EQ(markup.find("Loading appearance..."), std::string::npos);
    EXPECT_TRUE(applied.empty());
    pump();
    EXPECT_EQ(advance(), Phase::failed);
    widget.object_workbench_surface = ObjectWorkbenchSurface::details;
    EXPECT_EQ(advance(), Phase::idle);
    EXPECT_TRUE(widget.appearance_view.appearance_diagnostic.empty());
}
INSTANTIATE_TEST_SUITE_P(SelectedAppearance, ClientBrowserAppearancesMalformed, ::testing::Range(0, 6));

TEST_F(ClientBrowserAppearances, InvalidPreflightPreservesExistingDemandAndCounterExhaustionRejects)
{
    ASSERT_TRUE(begin()) << error;
    ASSERT_NO_FATAL_FAILURE(finish());
    const auto request = demand.request;
    const auto publication = demand.publication;
    bindings[0].columns[0] = "missing";
    EXPECT_FALSE(begin());
    EXPECT_EQ(demand.request, request);
    EXPECT_EQ(demand.publication, publication);
    EXPECT_TRUE(appearance_presentations_current(widget.appearance_view));
    bindings[0].columns[0] = "key";
    widget.appearance_view.appearance_publication = UINT64_MAX;
    EXPECT_FALSE(begin());
    EXPECT_EQ(demand.request, request);
    EXPECT_TRUE(widget.appearance_view.received);
    EXPECT_EQ(widget.appearance_view.appearance_publication, UINT64_MAX);
}

TEST_F(ClientBrowserAppearances, CapacityWaitIsBoundedWithoutOpeningOrRetrying)
{
    ASSERT_TRUE(begin()) << error;
    views.outgoing.push_back("unrelated control");
    EXPECT_EQ(advance(), Phase::loading);
    EXPECT_EQ(demand.request, 0u);
    now += view_transfer_lease_ms;
    EXPECT_EQ(advance(), Phase::failed);
    EXPECT_EQ(session.sequence, 3u);
    EXPECT_EQ(views.outgoing.size(), 1u);
    EXPECT_FALSE(widget.appearance_view.appearance_diagnostic.empty());
    EXPECT_EQ(advance(), Phase::failed);
}

class ClientBrowserAppearancesTimeout : public ClientBrowserAppearances, public ::testing::WithParamInterface<int> { };
TEST_P(ClientBrowserAppearancesTimeout, StalledOpeningReceiptOrAppliedFailsWithoutRetry)
{
    ASSERT_TRUE(begin()) << error;
    ASSERT_EQ(advance(), Phase::loading);
    if (GetParam() > 0) { pump(); }
    if (GetParam() > 1) {
        ASSERT_NO_FATAL_FAILURE(ready());
        if (GetParam() == 2) {
            views.outgoing.push_back("occupied control");
        } else {
            ASSERT_EQ(advance(), Phase::installed);
        }
    }
    now += view_transfer_lease_ms;
    EXPECT_EQ(advance(), Phase::failed) << demand.diagnostic;
    EXPECT_FALSE(widget.appearance_view.received);
    EXPECT_FALSE(widget.appearance_view.appearance_diagnostic.empty());
    EXPECT_EQ(advance(), Phase::failed);
}
INSTANTIATE_TEST_SUITE_P(SelectedAppearance, ClientBrowserAppearancesTimeout, ::testing::Range(0, 4));

TEST_F(ClientBrowserAppearances, NewSameOwnerPublicationAndNewSessionRequestsSurviveOldCleanup)
{
    ASSERT_TRUE(begin()) << error;
    ASSERT_NO_FATAL_FAILURE(finish());
    auto newer = *widget.appearance_view.received;
    newer.fields[0]->name = "Newer publication";
    ASSERT_TRUE(publish_appearance_presentations({&newer, 1}, widget.appearance_view, object_workbench_target(widget, workspace), error)) << error;
    const auto id = demand.request;
    session.directory = "session-two";
    row(id).record_selections[0].owner = other;
    EXPECT_EQ(advance(), Phase::idle);
    EXPECT_EQ(widget.appearance_view.received->fields[0]->name, "Newer publication");
    EXPECT_EQ(row(id).phase, BrowserViewPhase::live);
    EXPECT_TRUE(closed.empty());
}

TEST_F(ClientBrowserAppearances, NewBodyListPublisherSurvivesInvalidationAndOldCleanup)
{
    ASSERT_TRUE(begin()) << error;
    ASSERT_NO_FATAL_FAILURE(finish());
    const std::array rows{UiListItem{.key = "new", .cells = {"New publisher"}}};
    const UiListPublication replacement{"creature.appearance.body_parts", "Newer", rows, true};
    ASSERT_TRUE(ui_v1_host().publish_lists({&replacement, 1}, error)) << error;
    EXPECT_EQ(advance(), Phase::failed);
    EXPECT_FALSE(widget.appearance_view.received);
    EXPECT_EQ(ui_v1_host().window("creature.appearance.body_parts", 100, 0)->items[0].cells[0], "New publisher");
    EXPECT_TRUE(ui_v1_host().window("creature.appearance.body_parts", 100, 0)->visible);
}

TEST_F(ClientBrowserAppearances, NewSameOwnerPublicationSurvivesCleanupWithinTheSameConnection)
{
    ASSERT_TRUE(begin()) << error;
    ASSERT_NO_FATAL_FAILURE(finish());
    auto newer = *widget.appearance_view.received;
    newer.fields[0]->name = "Newer publication";
    ASSERT_TRUE(publish_appearance_presentations({&newer, 1}, widget.appearance_view, object_workbench_target(widget, workspace), error)) << error;
    const auto id = demand.request;
    EXPECT_EQ(advance(), Phase::idle);
    ASSERT_NO_FATAL_FAILURE(pump());
    EXPECT_EQ(widget.appearance_view.received->fields[0]->name, "Newer publication");
    EXPECT_TRUE(appearance_presentations_current(widget.appearance_view));
    ASSERT_EQ(closed.size(), 1u);
    EXPECT_EQ(closed[0].request, id);
}

TEST_F(ClientBrowserAppearances, MismatchedRequestRequiresResetWithoutClosingAnotherConsumer)
{
    ASSERT_TRUE(begin()) << error;
    ASSERT_NO_FATAL_FAILURE(finish());
    const auto id = demand.request;
    row(id).record_selections[0].owner = other;
    EXPECT_EQ(advance(), Phase::reset_required);
    EXPECT_FALSE(widget.appearance_view.received);
    EXPECT_FALSE(widget.appearance_view.appearance_diagnostic.empty());
    EXPECT_TRUE(widget.appearance_view.external);
    EXPECT_EQ(row(id).phase, BrowserViewPhase::live);
    EXPECT_TRUE(views.outgoing.empty());
    EXPECT_TRUE(closed.empty());
}

TEST_F(ClientBrowserAppearances, FullControlQueueDuringCleanupRequiresResetAndReleasesOwnedRows)
{
    ASSERT_TRUE(begin()) << error;
    ASSERT_NO_FATAL_FAILURE(finish());
    views.outgoing.assign(views.rows.size(), "occupied control");
    EXPECT_FALSE(cancel_browser_appearances(session, views, widget, now, demand, error));
    EXPECT_EQ(demand.phase, Phase::reset_required);
    EXPECT_FALSE(widget.appearance_view.received);
    EXPECT_TRUE(widget.appearance_view.external);
    EXPECT_FALSE(widget.appearance_view.appearance_diagnostic.empty());
    EXPECT_FALSE(begin());
    EXPECT_EQ(advance(), Phase::reset_required);
    EXPECT_EQ(views.outgoing.size(), views.rows.size());
}

class ClientStandaloneAppearances : public ClientBrowserAppearances, public ::testing::WithParamInterface<size_t> { };
INSTANTIATE_TEST_SUITE_P(Appearances, ClientStandaloneAppearances, ::testing::Range(size_t{0}, size_t{3}));

TEST_P(ClientStandaloneAppearances, PublishesAppearanceWithoutNativeObjectOrArea)
{
    const std::array objects{owner, door, placeable};
    const std::array types{ResourceType::utc, ResourceType::utd, ResourceType::utp};
    const std::array paths{"selected.utc", "selected.utd", "selected.utp"};
    const auto object = objects[GetParam()];
    ASSERT_NO_FATAL_FAILURE(standalone(object, types[GetParam()], paths[GetParam()]));
    select(object);
    const auto count = kernel::objects().object_count();
    ASSERT_TRUE(begin()) << error;
    ASSERT_NO_FATAL_FAILURE(finish());
    ASSERT_TRUE(widget.appearance_view.received);
    EXPECT_EQ(widget.appearance_view.received->object, object);
    EXPECT_EQ(widget.appearance_view.received->fields[0]->name, "Remote <appearance>");
    if (object.type == ObjectType::creature) { EXPECT_EQ(widget.appearance_view.received->colors[0].value, 175); }
    EXPECT_FALSE(viewport.scene());
    EXPECT_EQ(kernel::objects().object_count(), count);
    EXPECT_FALSE(session.complete[0]);
    const auto publication = demand.publication;
    EXPECT_EQ(advance(), Phase::installed);
    EXPECT_EQ(demand.publication, publication);
    EXPECT_TRUE(views.outgoing.empty());
    ++views.rows[20].accepted.object.version;
    EXPECT_EQ(advance(), Phase::failed);
    EXPECT_FALSE(widget.appearance_view.received);
}
} // namespace
