#include "browser_area_objects.hpp"
#include "browser_details.hpp"
#include "browser_home.hpp"
#include "browser_workbench.hpp"
#include "object_workbench_view.hpp"
#include "rml_smalls_bridge.hpp"
#include "script_commands.hpp"
#include "toolset_backend.hpp"
#include "workspace.hpp"

#include <nw/kernel/Kernel.hpp>
#include <nw/objects/Item.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/render/viewer/area_render_scene.hpp>
#include <nw/resources/ResourceManager.hpp>
#include <nw/smalls/runtime.hpp>
#include <nw/util/scope_exit.hpp>

#include <gtest/gtest.h>

#include <fstream>

namespace {
using namespace nw;
using namespace nw::toolset;
using namespace nw::server;
namespace viewer = nw::render::viewer;
using Phase = BrowserDetailsPhase;

class ClientBrowserDetails : public ::testing::Test {
protected:
    BrowserSession session;
    BrowserViews views;
    BrowserAreaPresentation presentation;
    BrowserWorkbench composition;
    BrowserDetails& demand = composition.details;
    ObjectWorkbenchViewState widget;
    WorkspaceState workspace;
    viewer::PreviewRenderResources resources{nullptr};
    viewer::ViewerSession viewport{resources};
    const ObjectHandle area{ObjectID{100}, ObjectType::area, 1};
    ObjectHandle owner{ObjectID{500}, ObjectType::creature, 1};
    const ObjectHandle other{ObjectID{501}, ObjectType::creature, 1};
    std::vector<WorkbenchTitleBinding> bindings{{"heading", "caption", "locale"}};
    std::vector<WorkbenchInformationBinding> information{{ObjectWorkbenchSurface::details, "traits"}};
    std::vector<WorkbenchTextBinding> text_bindings{
        {WorkbenchTextRole::details, "traits", {"group", "label", "value", "key"}, {"locale"}},
        {WorkbenchTextRole::values, "translations", {"reference", "text", "resolved", "present"}, {"field", "translation"}}};
    std::string error;
    uint64_t now = 100, subscription = 3;
    std::vector<ViewInterestMessage> opens, applied, closed;
    std::vector<ViewSendState> senders;
    std::vector<WorkspaceInventoryPage> grid_pages;
    std::vector<ObjectHandle> stock;
    std::string icon_name;
    void SetUp() override
    {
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
        snapshot.view.objects = {{.object = owner}, {.object = other}};
        views.rows[0] = {.phase = BrowserViewPhase::live, .kind = ViewKind::area, .resource = 1, .request = 1, .accepted = {ViewInterestOp::accepted, {ViewKind::area, context}, 1, area}, .snapshot = snapshot};
        PropsetManifestView metadata{{7, 2, 1}, {7, 2, {}, {{"heading", {}, 0, {3, "unrelated.Caption", {{"caption", "string", "string", smalls::DataValueType::string}}, {"locale"}}}}}};
        using T = smalls::DataValueType;
        metadata.manifest.views.push_back({"traits", {}, 2, {2, "unrelated.Traits", {{"group", "string", "string", T::string}, {"label", "string", "string", T::string}, {"value", "string", "string", T::string}, {"key", "int", "int", T::integer}}, {"locale"}}});
        metadata.manifest.views.push_back({"translations", {}, 0, {2, "unrelated.Text", {{"reference", "string", "string", T::string}, {"text", "string", "string", T::string}, {"resolved", "string", "string", T::string}, {"present", "bool", "bool", T::boolean}}, {"field", "translation"}}});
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
        auto scene = std::make_unique<viewer::PreviewScene>();
        scene->is_area = true;
        scene->owns_root_object = false;
        scene->external_object_identities = true;
        scene->area_objects = {owner, other};
        scene->area_render_scene = std::make_unique<viewer::AreaRenderScene>();
        ASSERT_TRUE(viewport.install_prepared_area(scene, "selected.caf.json"));
        presentation = {.area_request = 1, .context = context, .catalog_generation = 1, .service_generation = kernel::services().generation(), .scene_generation = viewport.scene_generation(), .session_directory = session.directory, .area = area};
        workspace.open_area_tab("selected.caf.json", "Selected");
        workspace.read_only = true;
        EXPECT_FALSE(kernel::objects().valid(owner));
    }
    void TearDown() override
    {
        viewport.clear();
        views = {};
    }
    void standalone(BrowserViewPhase phase = BrowserViewPhase::live, bool clear_scene = true)
    {
        if (clear_scene) { viewport.clear(); }
        session.catalog[0] = {1, 100, ResourceType::utc, "selected.utc", "Selected", "gff", false};
        views.rows[0] = {};
        const ViewContext context{7, 1, 1};
        ViewInterestMessage accepted{ViewInterestOp::accepted, {ViewKind::object, context}, 1};
        accepted.object = owner;
        views.rows[20] = {.phase = phase, .kind = ViewKind::object, .resource = 1, .request = 1, .progress_ms = now, .expected_type = owner.type, .accepted = accepted, .snapshot = ObjectViewSnapshot{context, owner, 1, 1}};
        presentation = {};
        workspace.open_or_replace_tab("preview:selected.utc", "Selected", WorkspaceTabKind::preview, "selected.utc");
        ASSERT_TRUE(install_browser_object_presentation(session, views, 1, presentation, now, error)) << error;
    }
    ObjectHandle nested{ObjectID{700}, ObjectType::item, 1};
    void inventory_page(bool equipped = false)
    {
        WorkspaceInventoryPage page{7, {owner, 0}, 1, 10, 6};
        if (equipped) {
            page.equipment[0] = nested;
        } else {
            page.items.push_back({nested, 0, 0, 0, 1, 1});
        }
        const ViewContext context{7, 4, 1};
        ViewInterestMessage accepted{ViewInterestOp::accepted, {ViewKind::inventory_pages, context}, 4};
        if (presentation.area.type == ObjectType::area) {
            accepted.area = presentation.area;
        } else {
            accepted.object = presentation.area;
        }
        views.rows[14] = {.phase = BrowserViewPhase::live, .kind = ViewKind::inventory_pages, .request = 4, .parent = 1, .requested_scope = presentation.area, .inventory_selections = {page.selection}, .accepted = accepted, .snapshot = InventoryPageSnapshot{context, presentation.area, {page}}};
        session.sequence = views.last_request = views.last_subscription = subscription = 4;
    }
    bool begin_nested(ObjectHandle item)
    {
        const auto intent = capture_browser_area_selection(session, views, viewport, presentation, workspace.active_tab()->detail, owner);
        if (!intent) { return false; }
        return begin_browser_details(session, views, viewport, presentation, widget, workspace, {*intent, 4, item},
            2, 3, bindings, text_bindings, now, demand, error);
    }
    bool begin(ObjectHandle object)
    {
        const auto intent = capture_browser_area_selection(session, views, viewport, presentation, workspace.active_tab()->detail, object);
        if (!intent) { return false; }
        return begin_browser_details(session, views, viewport, presentation, widget, workspace, {*intent}, 2, 3, bindings, text_bindings, now, demand, error);
    }
    Phase advance() { return advance_browser_details(session, views, viewport, presentation, widget, workspace, ++now, demand); }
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
        const auto row = std::ranges::find(views.rows, open.request, &BrowserView::request);
        ASSERT_NE(row, views.rows.end());
        const bool cancelled = row->cancelled;
        ViewInterestMessage accepted{ViewInterestOp::accepted, {open.key.kind, {7, ++subscription, open.source_sequence ? open.source_sequence : 1}}, open.request, open.area};
        accepted.object = open.object;
        accepted.module = open.module;
        accepted.propset_generation = open.propset_generation;
        accepted.manifest_subscription = open.manifest_subscription;
        accepted.catalogue_generation = open.catalogue_generation;
        receive(accepted);
        if (cancelled) { return; }
        ViewSnapshot snapshot;
        if (open.key.kind == ViewKind::module) {
            snapshot = ModuleViewSnapshot{accepted.key.context, "Server Module", {{open.module, ObjectInspectionSurface::details, row->language}, {{"Module", "Name", "Initial module text"}}}};
        } else if (open.key.kind == ViewKind::information_records) {
            InformationRecordsView records{accepted.key.context, view_scope(open), 2, 2, 77};
            for (const auto& selection : open.records) {
                const auto& name = browser_information(views, 2)->views[selection.view - 1].name;
                if (name == "traits") {
                    records.results.push_back({selection, 2, {{{700, 0}, {}, {}, {"Group", "Group", "Name", "Value", "This row is not the title", "42"}}}});
                } else if (name == "progression") {
                    InformationRecordPage page;
                    page.integers = {0, 42, 7, 1, 60, 9, 0};
                    page.booleans = {1, 1};
                    page.strings = {"Scholar", "demo.Progression", "levels", "identities", "slot_choices"};
                    records.results.push_back({selection, 1, {std::move(page)}});
                } else if (name == "zz_choices" || name == "slot_choices") {
                    records.results.push_back({selection, 2, {{{9, 9, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1}, {}, {}, {"Off", "On", "unrelated.State", "unrelated.State", "active", "active"}}}});
                } else if (name == "translations") {
                    records.results.push_back({selection, 1, {{{}, {}, {1}, {"4294967294", "Remote inline " + std::to_string(selection.arguments[1]), "Remote <TLK>"}}}});
                } else if (name == "visual_parts") {
                    InformationRecordPage page;
                    page.integers = {4, 9, 1};
                    page.strings = {"Received part", "Variation 9"};
                    page.booleans = {0, 0};
                    records.results.push_back({selection, 1, {std::move(page)}});
                } else if (name == "visual_tints") {
                    records.results.push_back({selection, 0, {{}}});
                } else {
                    records.results.push_back({selection, 1, {{{}, {}, {}, {"Remote <title>"}}}});
                }
            }
            snapshot = std::move(records);
        } else if (open.key.kind == ViewKind::inventory_pages) {
            InventoryPageSnapshot pages{accepted.key.context, view_scope(open), {}};
            for (const auto& selected : open.inventory_pages) {
                const auto page = std::ranges::find(grid_pages, selected, &WorkspaceInventoryPage::selection);
                ASSERT_NE(page, grid_pages.end());
                pages.pages.push_back(*page);
            }
            snapshot = std::move(pages);
        } else if (open.key.kind == ViewKind::item_icons) {
            ItemIconViewSnapshot icons{accepted.key.context, view_scope(open), {7, open.icon_variant}};
            for (const auto item : open.icon_items) {
                icons.icons.items.push_back({item, {static_cast<uint32_t>(icons.icons.layers.size()), icon_name.empty() ? 0u : 1u}});
                if (!icon_name.empty()) { icons.icons.layers.push_back({icon_name}); }
            }
            snapshot = std::move(icons);
        } else if (open.key.kind == ViewKind::variables) {
            ASSERT_EQ(open.variables.size(), 1u);
            snapshot = VariableViewSnapshot{accepted.key.context, view_scope(open), {{open.variables[0], 0}}};
        } else if (open.key.kind == ViewKind::lists) {
            ListViewSnapshot lists{accepted.key.context, view_scope(open)};
            for (const auto& selection : open.lists) {
                auto& page = lists.pages.emplace_back(selection, 1);
                if (selection.surface == ObjectListSurface::store_inventory) {
                    page.total = static_cast<uint32_t>(stock.size());
                    for (uint32_t i = selection.first; i < std::min(page.total, selection.first + selection.count); ++i) {
                        page.rows.push_back({.member = stock[i], .cells = {"Stock", "Received Item", "item", "1"}});
                    }
                } else {
                    page.rows.push_back({.cells = {"Assigned property", "-", "-", "-"}, .enabled_mask = 1});
                }
            }
            snapshot = std::move(lists);
        } else {
            ASSERT_EQ(open.key.kind, ViewKind::inspections);
            if (!open.information.empty() && open.information[0].view == "contents") {
                InspectionViewSnapshot summaries{accepted.key.context, view_scope(open), {}, 2, 2};
                for (const auto& selected : open.information) {
                    summaries.information.push_back({selected, {{"Pack", "Name", "Nested Item"}, {"Pack", "Resource", "asset"}, {"Pack", "Stack", "1"}}});
                }
                snapshot = std::move(summaries);
            } else if (!open.information.empty()) {
                ASSERT_EQ(open.information.size(), 1u);
                snapshot = InspectionViewSnapshot{accepted.key.context, view_scope(open), {}, 2, 2,
                    {{open.information[0], {{"Group", "Name", "This row is not the title"}, {"Group", "Value", "42"}}}}};
            } else {
                ASSERT_EQ(open.inspections.size(), 1u);
                snapshot = InspectionViewSnapshot{accepted.key.context, view_scope(open),
                    {{open.inspections[0], {{"Group", "Value", "Child"}}}}};
            }
        }
        auto& sender = senders.emplace_back();
        ASSERT_TRUE(prepare_view_sends({&snapshot, 1}, {&sender, 1}, now, error)) << error;
        receive(sender.begin);
    }
    virtual void on_applied()
    {
        if (applied.back().key.kind == ViewKind::item_icons) { return; } // Independent of selected Details.
        EXPECT_EQ(demand.phase, Phase::installed);
        EXPECT_EQ(widget.object_details.status, ObjectDetailsStatus::ready);
        EXPECT_EQ(widget.object_title, "Remote <title>");
        EXPECT_EQ(widget.object_details_publication, demand.publication);
        if (applied.back().request == demand.text.request) {
            EXPECT_EQ(demand.text.phase, Phase::installed);
            ASSERT_TRUE(widget.locstring_received);
            EXPECT_EQ(widget.locstring_received->selection, demand.text.selected);
            EXPECT_EQ(widget.locstring_publication, demand.publication);
        }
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
                    on_applied();
                    receive(message);
                } else {
                    ASSERT_EQ(message.op, ViewInterestOp::close);
                    closed.push_back(message);
                    message.op = ViewInterestOp::closed;
                    receive(message);
                }
            } else if (encoded.starts_with("{")) {
                BrowserMessage message;
                ASSERT_TRUE(decode_browser_messages({&encoded, 1}, {&message, 1}));
                ASSERT_EQ(message.kind, BrowserMessageKind::module_open);
                ViewInterestMessage open{ViewInterestOp::open, {ViewKind::module, {message.world, 0, 0}}, message.request};
                open.module = owner;
                send(open);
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
    BrowserView& row(uint64_t id)
    {
        auto found = std::ranges::find(views.rows, id, &BrowserView::request);
        EXPECT_NE(found, views.rows.end());
        return found != views.rows.end() ? *found : views.rows[0];
    }
    void ready(uint64_t id)
    {
        for (int i = 0; i < 30 && row(id).phase != BrowserViewPhase::ready; ++i) {
            ++now;
            pump();
            if (HasFatalFailure()) { return; }
        }
        ASSERT_EQ(row(id).phase, BrowserViewPhase::ready);
    }
    void receipts()
    {
        ASSERT_TRUE(begin(owner)) << error;
        ASSERT_EQ(advance(), Phase::loading);
        ASSERT_NE(demand.request, 0u);
        ready(demand.request);
    }
    void finish(bool retire = true)
    {
        for (size_t i = 0; i < 100; ++i) {
            const auto phase = advance();
            ASSERT_NE(phase, Phase::failed) << demand.diagnostic;
            ASSERT_NE(phase, Phase::reset_required) << demand.diagnostic;
            pump();
            if (HasFatalFailure()) { return; }
            if (phase == Phase::installed && views.outgoing.empty()
                && (!retire || !demand.request)) { return; }
        }
        FAIL() << "Details did not finish";
    }
    void select_text()
    {
        widget.object_workbench_surface = ObjectWorkbenchSurface::locstring;
        widget.locstring_row = 1;
        widget.locstring_language = widget.toolset_language;
        widget.locstring_feminine = false;
        widget.locstring_choose_source = true;
    }
    void finish_text()
    {
        for (int i = 0; i < 100; ++i) {
            ASSERT_EQ(advance(), Phase::installed) << demand.diagnostic;
            pump();
            ASSERT_NE(demand.text.phase, Phase::failed) << widget.locstring_diagnostic;
            if (demand.text.phase == Phase::installed && !demand.text.request) { return; }
        }
        FAIL() << "Selected text did not finish";
    }
};

class ClientBrowserHome : public ClientBrowserDetails {
protected:
    BrowserHome home;
    BrowserMetadata metadata;
    void SetUp() override
    {
        ClientBrowserDetails::SetUp();
        views.rows[0] = {};
        viewport.clear();
        presentation = {};
        owner.type = ObjectType::module;
        workspace.open_or_replace_tab("home", "Home", WorkspaceTabKind::home, "");
        metadata.phase = BrowserMetadataPhase::ready;
        metadata.requests = {2, 3};
    }
    void on_applied() override
    {
        if (applied.back().key.kind == ViewKind::module) {
            EXPECT_EQ(home.presentation.request, applied.back().request);
            EXPECT_EQ(home.presentation.details.object, owner);
            EXPECT_EQ(home.presentation.name, "Server Module");
        } else if (applied.back().key.kind == ViewKind::information_records) {
            EXPECT_EQ(home.details.phase, Phase::installed);
            EXPECT_EQ(widget.object_details.object, owner);
            EXPECT_EQ(widget.object_title, "Remote <title>");
            if (applied.back().request == home.details.text.request) {
                ASSERT_TRUE(widget.locstring_received);
                EXPECT_EQ(widget.locstring_received->selection, home.details.text.selected);
            }
        } else {
            EXPECT_EQ(applied.back().key.kind, ViewKind::variables);
            EXPECT_EQ(widget.object_variables.object, owner);
            EXPECT_TRUE(widget.object_variables.read_only);
        }
    }
    bool tick()
    {
        return advance_browser_home(session, views, metadata, widget, workspace, bindings, text_bindings, ++now, home);
    }
    void finish_home(bool text = false)
    {
        for (size_t i = 0; i < 100; ++i) {
            tick();
            ASSERT_NE(home.phase, BrowserHomePhase::failed) << home.diagnostic;
            ASSERT_NE(home.phase, BrowserHomePhase::reset_required) << home.diagnostic;
            pump();
            if (HasFatalFailure()) { return; }
            if (home.details.phase == Phase::installed && !home.details.request
                && (!text || (home.details.text.phase == Phase::installed && !home.details.text.request))) { return; }
        }
        FAIL() << "Home did not finish";
    }
};

TEST_F(ClientBrowserHome, ModuleDetailsAndSelectedTextShareTheNormalRecordPipeline)
{
    const auto objects = kernel::objects().object_count();
    session.dependencies.haks = {"later", "earlier"};
    session.dependencies.tlk = "custom";
    ASSERT_NO_FATAL_FAILURE(finish_home());
    EXPECT_TRUE(widget.object_details.external);
    EXPECT_EQ(widget.object_details.object, owner);
    EXPECT_EQ(widget.active_object_tab_id, "home");
    EXPECT_EQ(home.presentation.summary.haks, session.dependencies.haks);
    EXPECT_EQ(home.presentation.tlk, "custom");
    ASSERT_EQ(opens.size(), 2u);
    EXPECT_EQ(opens[1].records.size(), 2u);
    EXPECT_EQ(opens[1].module, owner);
    EXPECT_EQ(opens[1].area, ObjectHandle{});
    select_text();
    ASSERT_NO_FATAL_FAILURE(finish_home(true));
    ASSERT_TRUE(widget.locstring_received);
    EXPECT_EQ(widget.locstring_received->text, "Remote inline 0");
    EXPECT_EQ(widget.locstring_received->reference, 4294967294u);
    EXPECT_EQ(widget.locstring_received->resolved, "Remote <TLK>");
    const auto requests = opens.size();
    for (int i = 0; i < 5; ++i) {
        EXPECT_FALSE(tick());
        pump();
    }
    EXPECT_EQ(opens.size(), requests);
    widget.locstring_language = LanguageID::french;
    widget.locstring_feminine = true;
    ASSERT_NO_FATAL_FAILURE(finish_home(true));
    EXPECT_EQ(widget.locstring_received->selection.language, LanguageID::french);
    EXPECT_TRUE(widget.locstring_received->selection.feminine);
    widget.object_workbench_surface = ObjectWorkbenchSurface::details;
    tick();
    EXPECT_FALSE(widget.locstring_received);
    EXPECT_EQ(home.details.text.phase, Phase::idle);
    EXPECT_EQ(kernel::objects().object_count(), objects);
    EXPECT_EQ(workspace.undo_count(), 0);
}

TEST_F(ClientBrowserHome, ModuleRefreshKeepsRowsAndScrollButRetiresOldControls)
{
    ASSERT_NO_FATAL_FAILURE(finish_home());
    const auto parent = home.presentation.request;
    const auto publication = widget.object_details_publication;
    const auto rows = widget.object_details.rows.size();
    ASSERT_GT(rows, 0u);
    widget.details_list.set_scroll_top(20);
    ASSERT_GT(widget.details_list.scroll_top(), 0);
    row(parent).phase = BrowserViewPhase::invalid;
    row(parent).resync_requested = true;
    ASSERT_TRUE(tick());
    ASSERT_EQ(home.details.phase, Phase::suspended) << home.diagnostic;
    EXPECT_GT(widget.object_details_publication, publication);
    EXPECT_EQ(widget.object_details.rows.size(), rows);
    EXPECT_EQ(widget.details_list.scroll_top(), 20);
    ASSERT_NO_FATAL_FAILURE(finish_home());
    EXPECT_GT(home.presentation.request, parent);
    EXPECT_EQ(widget.object_details.object, owner);
    EXPECT_EQ(widget.details_list.scroll_top(), 20);
}

TEST_F(ClientBrowserHome, VariablesAndHaksNavigationRetainTheModuleRoot)
{
    ASSERT_NO_FATAL_FAILURE(finish_home());
    const auto parent = home.presentation.request;
    widget.object_workbench_surface = ObjectWorkbenchSurface::variables;
    for (int i = 0; i < 100 && home.variables.phase != BrowserVariablesPhase::installed; ++i) {
        tick();
        pump();
    }
    ASSERT_EQ(home.variables.phase, BrowserVariablesPhase::installed) << home.diagnostic;
    EXPECT_TRUE(widget.object_variables.read_only);
    EXPECT_EQ(widget.object_variables.object, owner);
    widget.object_workbench_surface = ObjectWorkbenchSurface::haks;
    tick();
    EXPECT_EQ(home.variables.phase, BrowserVariablesPhase::idle);
    EXPECT_EQ(home.presentation.request, parent);
    EXPECT_EQ(row(parent).phase, BrowserViewPhase::live);
    EXPECT_EQ(home.details.phase, Phase::installed);
}

TEST_F(ClientBrowserHome, InactiveOrUnreadyHomeDoesNotOpenAnything)
{
    metadata.phase = BrowserMetadataPhase::loading;
    EXPECT_FALSE(tick());
    EXPECT_TRUE(views.outgoing.empty());
    metadata.phase = BrowserMetadataPhase::ready;
    workspace.open_area_tab("selected.caf.json", "Selected");
    EXPECT_FALSE(tick());
    EXPECT_EQ(home.phase, BrowserHomePhase::idle);
    EXPECT_TRUE(views.outgoing.empty());
}

TEST_F(ClientBrowserHome, FullModuleSlotsWaitForCloseBeforeOpening)
{
    for (size_t i = 0; i < 2; ++i) {
        const auto id = uint64_t{4} + i;
        ViewInterestMessage accepted{ViewInterestOp::accepted, {ViewKind::module, {7, id, 1}}, id};
        accepted.module = owner;
        views.rows[6 + i] = {.phase = BrowserViewPhase::closing, .kind = ViewKind::module, .request = id, .progress_ms = now, .accepted = accepted};
    }
    session.sequence = views.last_request = views.last_subscription = subscription = 5;
    tick();
    EXPECT_EQ(home.phase, BrowserHomePhase::loading);
    EXPECT_EQ(home.presentation.request, 0u);
    EXPECT_TRUE(views.outgoing.empty());
    views.rows[6] = {}; // One previous close was acknowledged.
    tick();
    EXPECT_EQ(home.presentation.request, 6u);
    EXPECT_EQ(views.outgoing.size(), 1u);
}

TEST_F(ClientBrowserHome, LeavingBeforeAcceptanceClosesLateModuleAndNeverInstalls)
{
    tick();
    const auto request = home.presentation.request;
    ASSERT_NE(request, 0u);
    workspace.open_area_tab("selected.caf.json", "Selected");
    EXPECT_TRUE(tick());
    EXPECT_EQ(home.phase, BrowserHomePhase::idle);
    EXPECT_FALSE(widget.object_details.external);
    pump();
    pump();
    ASSERT_FALSE(closed.empty());
    EXPECT_EQ(closed.back().request, request);
    EXPECT_FALSE(widget.object_details.external);
}

TEST_F(ClientBrowserHome, MetadataLossClearsValuesAndFailsWithoutRetry)
{
    ASSERT_NO_FATAL_FAILURE(finish_home());
    select_text();
    ASSERT_NO_FATAL_FAILURE(finish_home(true));
    views.rows[12] = {}; // Installed information manifest.
    tick();
    EXPECT_EQ(home.phase, BrowserHomePhase::failed) << home.diagnostic;
    EXPECT_FALSE(widget.locstring_received);
    EXPECT_FALSE(widget.object_details.external);
    EXPECT_FALSE(home.diagnostic.empty());
    const auto requests = opens.size();
    for (int i = 0; i < 3; ++i) {
        tick();
        pump();
    }
    EXPECT_EQ(opens.size(), requests);
}

TEST_F(ClientBrowserHome, OldSessionCleanupPreservesReusedRequestsAndNewPublication)
{
    ASSERT_NO_FATAL_FAILURE(finish_home());
    select_text();
    tick();
    const auto old_root = home.presentation.request;
    session.directory = "replacement-session";
    auto replacement = widget.object_details;
    ASSERT_TRUE(publish_object_workbench_details(std::move(replacement), "New title", widget, workspace, error));
    const auto publication = widget.object_details_publication;
    const auto old_row = row(old_root);
    views.outgoing.clear();
    ASSERT_TRUE(cancel_browser_home(session, views, widget, workspace, ++now, home, error)) << error;
    EXPECT_EQ(widget.object_details_publication, publication);
    EXPECT_EQ(widget.object_title, "New title");
    EXPECT_EQ(row(old_root).accepted.key, old_row.accepted.key);
    EXPECT_TRUE(views.outgoing.empty());
}

TEST_F(ClientBrowserHome, ServiceReplacementReleasesOldCopiesBeforeReopening)
{
    ASSERT_NO_FATAL_FAILURE(finish_home());
    select_text();
    ASSERT_NO_FATAL_FAILURE(finish_home(true));
    const auto parent = home.presentation.request;
    kernel::services().shutdown();
    kernel::services().start();
    tick();
    EXPECT_FALSE(widget.locstring_received);
    EXPECT_FALSE(widget.object_details.external);
    EXPECT_EQ(row(parent).phase, BrowserViewPhase::closing);
    ASSERT_NO_FATAL_FAILURE(finish_home());
    EXPECT_GT(home.presentation.request, parent);
}

TEST_F(ClientBrowserHome, UnacceptedModuleTimeoutRequiresResetWithoutRetry)
{
    tick();
    ASSERT_NE(home.presentation.request, 0u);
    now += view_transfer_lease_ms;
    tick();
    EXPECT_EQ(home.phase, BrowserHomePhase::reset_required);
    EXPECT_NE(home.diagnostic.find("timed out"), home.diagnostic.npos);
    const auto sequence = session.sequence;
    EXPECT_FALSE(tick());
    EXPECT_EQ(session.sequence, sequence);
    kernel::services().shutdown();
    kernel::services().start();
    EXPECT_FALSE(tick());
    EXPECT_EQ(home.phase, BrowserHomePhase::reset_required);
    EXPECT_EQ(session.sequence, sequence);
}

TEST_F(ClientBrowserHome, ForeignParentCleanupRequiresResetAndPreservesForeignRow)
{
    ASSERT_NO_FATAL_FAILURE(finish_home());
    const auto parent = home.presentation.request;
    row(parent).language = LanguageID::french;
    EXPECT_FALSE(cancel_browser_home(session, views, widget, workspace, ++now, home, error));
    EXPECT_EQ(home.phase, BrowserHomePhase::reset_required);
    EXPECT_NE(error.find("another consumer"), error.npos);
    EXPECT_FALSE(row(parent).cancelled);
}

class ClientBrowserText : public ClientBrowserDetails { };

TEST_F(ClientBrowserText, ExplicitSelectionPublishesBeforeAppliedAndRetiresWithoutNativeObjects)
{
    ASSERT_TRUE(begin(owner)) << error;
    ASSERT_NO_FATAL_FAILURE(finish());
    const auto root_publication = demand.publication;
    ASSERT_EQ(opens.size(), 1u);
    select_text();
    ASSERT_NO_FATAL_FAILURE(finish_text());
    ASSERT_EQ(opens.size(), 2u);
    ASSERT_EQ(opens.back().records.size(), 1u);
    EXPECT_EQ(opens.back().records[0], (InformationRecordSelection{owner, 3, 2, {700, 0}}));
    ASSERT_TRUE(widget.locstring_received);
    EXPECT_EQ(widget.locstring_received->text, "Remote inline 0");
    EXPECT_EQ(widget.locstring_received->resolved, "Remote <TLK>");
    EXPECT_EQ(widget.locstring_received->reference, 4294967294u);
    EXPECT_FALSE(widget.locstring_language); // Same initial source choice as the native panel.
    EXPECT_EQ(widget.object_details_publication, root_publication);
    EXPECT_FALSE(kernel::objects().valid(owner));
    const auto sequence = session.sequence;
    for (int i = 0; i < 20; ++i) {
        EXPECT_EQ(advance(), Phase::installed);
        pump();
    }
    EXPECT_EQ(session.sequence, sequence);
    widget.locstring_language = LanguageID::english; // Already in this received row.
    widget.locstring_choose_source = false;
    EXPECT_EQ(advance(), Phase::installed);
    EXPECT_EQ(session.sequence, sequence);
    widget.object_workbench_surface = ObjectWorkbenchSurface::details;
    EXPECT_EQ(advance(), Phase::installed);
    EXPECT_EQ(demand.text.phase, Phase::idle);
    EXPECT_FALSE(widget.locstring_received);
    EXPECT_EQ(widget.object_title, "Remote <title>");
    EXPECT_EQ(workspace.undo_count(), 0u);
}

TEST_F(ClientBrowserText, TranslationChangeCancelsLateReplyAndHonorsExplicitSourceChoice)
{
    ASSERT_TRUE(begin(owner)) << error;
    ASSERT_NO_FATAL_FAILURE(finish());
    select_text();
    ASSERT_EQ(advance(), Phase::installed);
    auto messages = drain();
    ASSERT_EQ(messages.size(), 1u);
    ViewInterestMessage old;
    const std::string_view bytes = messages[0];
    ASSERT_TRUE(decode_view_interests({&bytes, 1}, {&old, 1}, error));
    widget.locstring_language = LanguageID::french;
    widget.locstring_feminine = true;
    widget.locstring_choose_source = false;
    ASSERT_EQ(advance(), Phase::installed);
    EXPECT_FALSE(widget.locstring_received);
    send(old);
    ASSERT_NO_FATAL_FAILURE(finish_text());
    ASSERT_TRUE(widget.locstring_received);
    EXPECT_EQ(widget.locstring_received->selection, (WorkbenchTextSelection{owner, 700, LanguageID::french, true}));
    EXPECT_EQ(widget.locstring_received->text, "Remote inline 3");
    EXPECT_EQ(widget.locstring_language, LanguageID::french);
    EXPECT_TRUE(std::ranges::none_of(applied, [&](const auto& row) { return row.request == old.request; }));
    EXPECT_TRUE(std::ranges::any_of(closed, [&](const auto& row) { return row.request == old.request; }));
}

TEST_F(ClientBrowserText, InvalidValuesFailOnlyThePanelAndExplicitNewSelectionCanRecover)
{
    ASSERT_TRUE(begin(owner)) << error;
    ASSERT_NO_FATAL_FAILURE(finish());
    select_text();
    ASSERT_EQ(advance(), Phase::installed);
    const auto id = demand.text.request;
    ASSERT_NO_FATAL_FAILURE(ready(id));
    auto& received = std::get<InformationRecordsView>(row(id).snapshot);
    received.results[0].pages[0].strings[0] = "-1";
    EXPECT_EQ(advance(), Phase::installed);
    EXPECT_EQ(demand.text.phase, Phase::failed);
    EXPECT_FALSE(widget.locstring_received);
    EXPECT_NE(widget.locstring_diagnostic.find("[ec]"), std::string::npos);
    const auto sequence = session.sequence;
    pump();
    for (int i = 0; i < 5; ++i) {
        EXPECT_EQ(advance(), Phase::installed);
    }
    EXPECT_EQ(session.sequence, sequence);
    EXPECT_EQ(widget.object_details.status, ObjectDetailsStatus::ready);
    EXPECT_TRUE(std::ranges::none_of(applied, [&](const auto& row) { return row.request == id; }));
    widget.locstring_language = LanguageID::german;
    widget.locstring_choose_source = false;
    ASSERT_NO_FATAL_FAILURE(finish_text());
    EXPECT_TRUE(widget.locstring_received);
    EXPECT_TRUE(widget.locstring_diagnostic.empty());
}

TEST_F(ClientBrowserText, UnacceptedRequestTimeoutRequiresTransportResetWithoutRetry)
{
    ASSERT_NO_FATAL_FAILURE(standalone());
    ASSERT_TRUE(begin(owner)) << error;
    ASSERT_NO_FATAL_FAILURE(finish());
    select_text();
    ASSERT_EQ(advance(), Phase::installed);
    now += view_transfer_lease_ms;
    EXPECT_EQ(advance(), Phase::installed);
    EXPECT_EQ(demand.text.phase, Phase::failed);
    EXPECT_NE(widget.locstring_diagnostic.find("timed out"), std::string::npos);
    const auto sequence = session.sequence;
    EXPECT_EQ(advance(), Phase::installed);
    EXPECT_EQ(session.sequence, sequence);
    std::array<std::string, 4> messages;
    EXPECT_FALSE(next_browser_view_messages(views, messages, now, error));
    EXPECT_NE(error.find("timed out"), std::string::npos);
    session.phase = BrowserPhase::failed;
    EXPECT_EQ(advance(), Phase::failed);
    EXPECT_FALSE(widget.locstring_received);
    EXPECT_FALSE(widget.object_details.external);
}

TEST_F(ClientBrowserText, BackCancelsBeforeAcceptanceWithoutReceivingValues)
{
    ASSERT_NO_FATAL_FAILURE(standalone());
    ASSERT_TRUE(begin(owner)) << error;
    ASSERT_NO_FATAL_FAILURE(finish());
    select_text();
    EXPECT_EQ(advance(), Phase::installed);
    const auto id = demand.text.request;
    ASSERT_NE(id, 0u);
    widget.object_workbench_surface = ObjectWorkbenchSurface::details;
    EXPECT_EQ(advance(), Phase::installed);
    pump();
    pump();
    EXPECT_FALSE(widget.locstring_received);
    EXPECT_TRUE(std::ranges::none_of(applied, [&](const auto& row) { return row.request == id; }));
    EXPECT_TRUE(std::ranges::any_of(closed, [&](const auto& row) { return row.request == id; }));
    EXPECT_EQ(row(1).phase, BrowserViewPhase::live);
}

class ClientBrowserChoices : public ClientBrowserDetails {
protected:
    void SetUp() override
    {
        ClientBrowserDetails::SetUp();
        ASSERT_FALSE(HasFatalFailure());
        auto& manifest = std::get<PropsetManifestView>(views.rows[12].snapshot).manifest;
        manifest.schemas = {{"unrelated.State", ObjectType::invalid,
            {{"active", smalls::PropsetPrimitive::integer, smalls::PropsetFieldShape::scalar, 1, 1, {{PropsetTypeKind::primitive, "int"}}}}}};
        using T = smalls::DataValueType;
        manifest.views.push_back({"zz_choices", {}, 0, {2, "unrelated.Choices", {{"property", "int", "int", T::integer}, {"option", "int", "int", T::integer}, {"current", "int", "int", T::integer}, {"label", "string", "string", T::string}, {"schema", "string", "string", T::string}, {"field", "string", "string", T::string}, {"element", "int", "int", T::integer}, {"expected", "int", "int", T::integer}, {"desired", "int", "int", T::integer}}, {"property"}}});
        ASSERT_TRUE(validate_propset_manifests({&manifest, 1}, error)) << error;
    }
    void select_choice()
    {
        auto& selected = widget.object_details.rows.back();
        selected.editor = ObjectDetailsEditorKind::integer_choice;
        selected.authored_choice_source = 4;
        selected.authored_choice_property = 9;
        selected.edit_value = 0;
        widget.object_workbench_surface = ObjectWorkbenchSurface::details;
        widget.object_details_combobox_row = uint32_t(widget.object_details.rows.size() - 1);
    }
    void finish_choice()
    {
        for (int i = 0; i < 100; ++i) {
            ASSERT_EQ(advance(), Phase::installed) << demand.diagnostic;
            pump();
            ASSERT_NE(demand.choice.phase, Phase::failed) << widget.object_details_choices_diagnostic;
            if (demand.choice.phase == Phase::installed && !demand.choice.request) { return; }
        }
        FAIL() << "Choice records did not finish";
    }
    void on_applied() override
    {
        ClientBrowserDetails::on_applied();
        if (applied.back().request == demand.choice.request) {
            EXPECT_EQ(demand.choice.phase, Phase::installed);
            ASSERT_TRUE(widget.object_details_choices);
            EXPECT_EQ(widget.object_details_choices->selection, demand.choice.selected);
            EXPECT_EQ(widget.object_details_choices_publication, demand.publication);
        }
    }
};

TEST_F(ClientBrowserChoices, ExplicitSelectionPublishesBeforeAppliedAndRetires)
{
    ASSERT_TRUE(begin(owner)) << error;
    ASSERT_NO_FATAL_FAILURE(finish());
    ASSERT_EQ(opens.size(), 1u);
    select_choice();
    ASSERT_NO_FATAL_FAILURE(finish_choice());
    ASSERT_EQ(opens.size(), 2u);
    ASSERT_TRUE(widget.object_details_choices);
    EXPECT_EQ(widget.object_details_choices->options.size(), 2u);
    EXPECT_EQ(widget.object_details_choices->options[1].label, "On");
    EXPECT_FALSE(kernel::objects().valid(owner));
    const auto sequence = session.sequence;
    for (int i = 0; i < 10; ++i) {
        ASSERT_EQ(advance(), Phase::installed);
        pump();
    }
    EXPECT_EQ(session.sequence, sequence);
    const auto opened = opens.size();
    clear_object_details_combobox_state(widget);
    select_choice(); // Reopen the same row before a network tick observes close.
    ASSERT_NO_FATAL_FAILURE(finish_choice());
    EXPECT_EQ(opens.size(), opened + 1);
    clear_object_details_combobox_state(widget);
    EXPECT_EQ(advance(), Phase::installed);
    EXPECT_EQ(demand.choice.phase, Phase::idle);
    EXPECT_FALSE(widget.object_details_choices);
    EXPECT_EQ(widget.object_title, "Remote <title>");
}

TEST_F(ClientBrowserChoices, ClosingBeforeAcceptanceCannotInstallLateChoices)
{
    ASSERT_TRUE(begin(owner)) << error;
    ASSERT_NO_FATAL_FAILURE(finish());
    select_choice();
    ASSERT_EQ(advance(), Phase::installed);
    const auto id = demand.choice.request;
    ASSERT_NE(id, 0u);
    clear_object_details_combobox_state(widget);
    EXPECT_EQ(advance(), Phase::installed);
    pump();
    pump();
    EXPECT_FALSE(widget.object_details_choices);
    EXPECT_TRUE(std::ranges::none_of(applied, [&](const auto& message) { return message.request == id; }));
    EXPECT_TRUE(std::ranges::any_of(closed, [&](const auto& message) { return message.request == id; }));
    EXPECT_EQ(row(1).phase, BrowserViewPhase::live);
}

TEST_F(ClientBrowserChoices, NewDetailsPublicationRejectsLateChoicesAndPreservesReplacement)
{
    ASSERT_TRUE(begin(owner)) << error;
    ASSERT_NO_FATAL_FAILURE(finish());
    select_choice();
    ASSERT_EQ(advance(), Phase::installed);
    const auto id = demand.choice.request;
    ASSERT_NE(id, 0u);
    ASSERT_NO_FATAL_FAILURE(ready(id));
    auto replacement = widget.object_details;
    replacement.rows.back().edit_value = 1;
    ASSERT_TRUE(publish_object_workbench_details(std::move(replacement), "New publication", widget, workspace, error)) << error;
    const auto publication = widget.object_details_publication;
    EXPECT_FALSE(widget.object_details_combobox_row);
    EXPECT_EQ(advance(), Phase::failed);
    pump();
    pump();
    EXPECT_EQ(widget.object_details_publication, publication);
    EXPECT_EQ(widget.object_title, "New publication");
    EXPECT_EQ(widget.object_details.rows.back().edit_value, 1);
    EXPECT_FALSE(widget.object_details_choices);
    EXPECT_TRUE(std::ranges::none_of(applied, [&](const auto& message) { return message.request == id; }));
    EXPECT_TRUE(std::ranges::any_of(closed, [&](const auto& message) { return message.request == id; }));
}

TEST_F(ClientBrowserChoices, DifferentCurrentOptionFailsChildAndKeepsDetailsUsable)
{
    ASSERT_TRUE(begin(owner)) << error;
    ASSERT_NO_FATAL_FAILURE(finish());
    select_choice();
    widget.object_details.rows.back().edit_value = 1;
    for (int i = 0; i < 100 && demand.choice.phase != Phase::failed; ++i) {
        ASSERT_EQ(advance(), Phase::installed);
        pump();
    }
    EXPECT_EQ(demand.choice.phase, Phase::failed);
    EXPECT_FALSE(widget.object_details_choices);
    EXPECT_NE(widget.object_details_choices_diagnostic.find("Choices changed"), error.npos);
    EXPECT_EQ(widget.object_details.status, ObjectDetailsStatus::ready);
    clear_object_details_combobox_state(widget);
    ASSERT_EQ(advance(), Phase::installed);
    select_choice();
    ASSERT_NO_FATAL_FAILURE(finish_choice());
    EXPECT_TRUE(widget.object_details_choices);
}

class ClientBrowserTextInvalidation : public ClientBrowserText, public ::testing::WithParamInterface<int> { };
TEST_P(ClientBrowserTextInvalidation, RootReplacementClearsTextButPreservesNewPublicationsAndConnections)
{
    inventory_page();
    ASSERT_TRUE(begin_nested(nested)) << error;
    ASSERT_NO_FATAL_FAILURE(finish());
    select_text();
    ASSERT_NO_FATAL_FAILURE(finish_text());
    widget.locstring_language = LanguageID::french;
    widget.locstring_choose_source = false;
    ASSERT_EQ(advance(), Phase::installed);
    const auto id = demand.text.request;
    ASSERT_NE(id, 0u);
    ASSERT_NO_FATAL_FAILURE(ready(id));
    if (GetParam() == 0) { row(4).phase = BrowserViewPhase::invalid; }
    if (GetParam() == 1) { ++std::get<PropsetManifestView>(row(2).snapshot).manifest.generation; }
    if (GetParam() == 2) { presentation.service_generation = 0; }
    if (GetParam() >= 3) {
        const ObjectInspection replacement{{nested}, {{"New", "Value", "New publisher"}}};
        ASSERT_TRUE(publish_object_workbench_inspections({&replacement, 1}, "New title", widget, workspace, error));
        widget.locstring_received = WorkbenchTextValue{.text = "New publisher text"};
        widget.locstring_publication = widget.object_details_publication;
    }
    if (GetParam() == 4) {
        session.directory = "new-session";
        row(id).record_selections[0].owner = other;
    }
    EXPECT_EQ(advance(), Phase::failed);
    EXPECT_EQ(widget.locstring_received.has_value(), GetParam() >= 3);
    if (GetParam() >= 3) { EXPECT_EQ(widget.locstring_received->text, "New publisher text"); }
    if (GetParam() == 4) {
        EXPECT_EQ(row(id).phase, BrowserViewPhase::ready);
    } else {
        EXPECT_TRUE(row(id).cancelled || row(id).phase == BrowserViewPhase::closing);
    }
}
INSTANTIATE_TEST_SUITE_P(SelectedText, ClientBrowserTextInvalidation, ::testing::Range(0, 5));

class ClientBrowserAreaObjects : public ClientBrowserDetails {
protected:
    BrowserAreaObjects objects;
    BrowserMetadata metadata{.phase = BrowserMetadataPhase::ready, .requests = {2, 3}};
    bool tick(bool visible = true)
    {
        return advance_browser_area_objects(session, views, metadata, viewport, presentation, widget, workspace,
            bindings, visible, ++now, objects);
    }
    void on_applied() override
    {
        EXPECT_GT(objects.completed, 0u);
        EXPECT_EQ(widget.placed_objects.front().name, "Remote <title>");
        EXPECT_EQ(widget.object_details.status, ObjectDetailsStatus::empty);
    }
    void members(size_t count)
    {
        auto& snapshot = std::get<AreaViewSnapshot>(views.rows[0].snapshot);
        snapshot.view.objects.clear();
        auto scene = std::make_unique<viewer::PreviewScene>();
        scene->is_area = true;
        scene->owns_root_object = false;
        scene->external_object_identities = true;
        scene->area_render_scene = std::make_unique<viewer::AreaRenderScene>();
        for (size_t i = 0; i < count; ++i) {
            const ObjectHandle object{ObjectID{uint32_t(500 + i)}, ObjectType::creature, 1};
            snapshot.view.objects.push_back({.object = object});
            scene->area_objects.push_back(object);
        }
        ASSERT_TRUE(viewport.install_prepared_area(scene, "selected.caf.json"));
        presentation.scene_generation = viewport.scene_generation();
    }
    void finish_objects()
    {
        for (int i = 0; i < 100; ++i) {
            tick();
            ASSERT_NE(objects.phase, BrowserAreaObjectsPhase::failed) << objects.diagnostic;
            ASSERT_NE(objects.phase, BrowserAreaObjectsPhase::reset_required) << objects.diagnostic;
            pump();
            if (HasFatalFailure()) { return; }
            if (objects.phase == BrowserAreaObjectsPhase::ready && views.outgoing.empty()) { return; }
        }
        FAIL() << "Placed-object names did not finish";
    }
};

TEST_F(ClientBrowserAreaObjects, NamesAreDemandedOnlyWhileVisibleInOrderedBatchesWithoutDetails)
{
    members(35);
    const auto native_count = kernel::objects().object_count();
    EXPECT_FALSE(tick(false));
    EXPECT_TRUE(views.outgoing.empty());
    EXPECT_TRUE(widget.placed_objects.empty());
    EXPECT_TRUE(tick());
    ASSERT_EQ(widget.placed_objects.size(), 35u);
    EXPECT_TRUE(widget.placed_objects.front().name.empty());
    EXPECT_TRUE(widget.placed_objects_titles_pending);
    auto selection = capture_browser_area_selection(session, views, viewport, presentation, workspace.active_tab()->detail, owner);
    ASSERT_TRUE(selection);
    ASSERT_TRUE(apply_browser_area_selection(*selection, session, views, viewport, presentation, "selected.caf.json", now, error)) << error;
    EXPECT_EQ(viewport.active_object(), owner); // Clickable before the name reply.
    finish_objects();
    ASSERT_EQ(opens.size(), 3u);
    EXPECT_EQ(opens[0].records.size(), 16u);
    EXPECT_EQ(opens[1].records.size(), 16u);
    EXPECT_EQ(opens[2].records.size(), 3u);
    size_t index = 0;
    for (const auto& open : opens) {
        EXPECT_EQ(open.key.kind, ViewKind::information_records);
        for (const auto& record : open.records) {
            EXPECT_EQ(record.owner, widget.placed_objects[index++].object);
            EXPECT_EQ(record.view, 1u); // Fixture declares heading/caption/locale.
        }
    }
    EXPECT_EQ(applied.size(), 3u);
    EXPECT_EQ(closed.size(), 3u);
    EXPECT_EQ(kernel::objects().object_count(), native_count);
    EXPECT_EQ(widget.object_details.status, ObjectDetailsStatus::empty);
    const auto sequence = session.sequence;
    for (int i = 0; i < 20; ++i) {
        EXPECT_FALSE(tick());
    }
    EXPECT_EQ(session.sequence, sequence);
}

TEST_F(ClientBrowserAreaObjects, HiddenListCancelsPendingNamesRetainsCompletedRowsAndResumes)
{
    members(18);
    tick();
    ready(objects.request);
    tick();
    pump();
    ASSERT_EQ(objects.completed, 16u);
    tick();
    const auto request = objects.request;
    ASSERT_NE(request, 0u);
    const auto publication = objects.publication;
    tick(false);
    EXPECT_TRUE(row(request).cancelled);
    EXPECT_EQ(objects.request, 0u);
    pump();
    pump();
    now += view_transfer_lease_ms * 2;
    for (int i = 0; i < 10; ++i) {
        tick(false);
    }
    EXPECT_EQ(widget.placed_objects[0].name, "Remote <title>");
    EXPECT_TRUE(widget.placed_objects[16].name.empty());
    EXPECT_FALSE(widget.placed_objects_titles_pending);
    finish_objects();
    EXPECT_EQ(objects.publication, publication);
    EXPECT_EQ(objects.completed, 18u);
    EXPECT_EQ(opens.back().records.size(), 2u);
}

TEST_F(ClientBrowserAreaObjects, EmptyAreaAndUnsupportedBindingDoNotRetry)
{
    members(0);
    tick();
    EXPECT_EQ(objects.phase, BrowserAreaObjectsPhase::ready);
    EXPECT_FALSE(widget.placed_objects_resource.empty());
    EXPECT_TRUE(views.outgoing.empty());
    members(2);
    bindings[0].view = "unknown";
    tick();
    ASSERT_EQ(objects.phase, BrowserAreaObjectsPhase::failed);
    EXPECT_FALSE(objects.diagnostic.empty());
    EXPECT_EQ(widget.placed_objects[0].name, "Creature");
    const auto sequence = session.sequence;
    for (int i = 0; i < 10; ++i) {
        EXPECT_FALSE(tick());
    }
    EXPECT_EQ(session.sequence, sequence);
}

TEST_F(ClientBrowserAreaObjects, MalformedBatchPublishesNoNamesAndReportsContext)
{
    tick();
    ready(objects.request);
    auto& snapshot = std::get<InformationRecordsView>(row(objects.request).snapshot);
    snapshot.results.back().pages[0].strings.clear();
    tick();
    EXPECT_EQ(objects.phase, BrowserAreaObjectsPhase::failed);
    EXPECT_NE(objects.diagnostic.find("client/area-objects"), std::string::npos);
    for (const auto& member : widget.placed_objects) {
        EXPECT_EQ(member.name, "Creature");
    }
    pump();
    EXPECT_TRUE(applied.empty());
    const auto sequence = session.sequence;
    EXPECT_FALSE(tick());
    EXPECT_EQ(session.sequence, sequence);
}

TEST_F(ClientBrowserAreaObjects, LanguageAndSourceReplacementDiscardOldNamesAndRequests)
{
    finish_objects();
    const auto publication = objects.publication;
    widget.toolset_language = LanguageID::french;
    tick();
    EXPECT_GT(objects.publication, publication);
    EXPECT_TRUE(widget.placed_objects.front().name.empty());
    EXPECT_TRUE(widget.placed_objects_titles_pending);
    EXPECT_EQ(objects.selections.front().arguments[0], int32_t(LanguageID::french));
    pump();
    views.rows[0].phase = BrowserViewPhase::invalid;
    tick();
    EXPECT_TRUE(widget.placed_objects.empty());
    EXPECT_TRUE(widget.placed_objects_resource.empty());
    EXPECT_EQ(objects.phase, BrowserAreaObjectsPhase::idle);
    EXPECT_EQ(widget.object_details.status, ObjectDetailsStatus::empty);
}

TEST_F(ClientBrowserAreaObjects, ReconnectDoesNotCloseReusedRequestAndSameHandleIntentIsStale)
{
    tick();
    auto click = capture_browser_area_selection(session, views, viewport, presentation, workspace.active_tab()->detail, owner);
    ASSERT_TRUE(click);
    const auto request = objects.request;
    session.directory = "session-two";
    presentation.session_directory = session.directory;
    ASSERT_TRUE(cancel_browser_area_objects(session, views, widget, now, objects, error)) << error;
    EXPECT_FALSE(row(request).cancelled);
    EXPECT_FALSE(apply_browser_area_selection(*click, session, views, viewport, presentation, "selected.caf.json", now, error));
    EXPECT_EQ(viewport.active_object(), ObjectHandle{});
    EXPECT_TRUE(widget.placed_objects.empty());
}

TEST_F(ClientBrowserAreaObjects, RequestTimeoutStopsRetryAndCleanupFailureRequiresReset)
{
    tick();
    now += view_transfer_lease_ms;
    tick();
    EXPECT_EQ(objects.phase, BrowserAreaObjectsPhase::failed);
    EXPECT_NE(objects.diagnostic.find("timed out"), std::string::npos);
    EXPECT_FALSE(tick());
    // Losing ownership of our request must never cancel another consumer.
    ASSERT_TRUE(cancel_browser_area_objects(session, views, widget, now, objects, error));
    views.outgoing.clear();
    views.rows[10] = {};
    tick();
    ASSERT_NE(objects.request, 0u);
    row(objects.request).parent = 99;
    EXPECT_FALSE(cancel_browser_area_objects(session, views, widget, now, objects, error));
    EXPECT_EQ(objects.phase, BrowserAreaObjectsPhase::reset_required);
    EXPECT_FALSE(widget.placed_objects_resource.size());
}

TEST_F(ClientBrowserDetails, CombinedRecordsPublishTogetherBeforeAppliedAndTemporaryInterestRetires)
{
    const auto count = kernel::objects().object_count();
    ASSERT_TRUE(begin(owner)) << error;
    EXPECT_TRUE(widget.object_details.external);
    EXPECT_EQ(widget.object_details.status, ObjectDetailsStatus::empty);
    EXPECT_EQ(widget.object_details.diagnostic, "Loading Details...");
    EXPECT_EQ(advance(), Phase::loading);
    ASSERT_NO_FATAL_FAILURE(ready(demand.request));
    EXPECT_TRUE(widget.object_title.empty());
    EXPECT_TRUE(applied.empty());
    const auto generation = widget.object_details_publication;
    ASSERT_NO_FATAL_FAILURE(finish());
    EXPECT_GT(widget.object_details_publication, generation);
    EXPECT_EQ(widget.object_details.object, owner);
    EXPECT_EQ(widget.object_title, "Remote <title>");
    ASSERT_EQ(widget.object_details.rows.size(), 3u); // Group plus two values.
    EXPECT_EQ(opens.size(), 1u);
    EXPECT_EQ(applied.size(), 1u);
    EXPECT_EQ(closed.size(), 1u);
    const auto installed = widget.object_details_publication;
    for (int i = 0; i < 5; ++i) {
        EXPECT_EQ(advance(), Phase::installed);
        pump();
    }
    EXPECT_EQ(widget.object_details_publication, installed);
    EXPECT_EQ(opens.size(), 1u);
    EXPECT_EQ(kernel::objects().object_count(), count);
    EXPECT_EQ(workspace.undo_count(), 0u);
    EXPECT_FALSE(session.complete[0]);
}

TEST_F(ClientBrowserDetails, StandaloneBindingInstallsBeforeAppliedAndRebindsWithoutControls)
{
    ASSERT_NO_FATAL_FAILURE(standalone(BrowserViewPhase::ready));
    EXPECT_EQ(row(1).phase, BrowserViewPhase::applying);
    EXPECT_EQ(presentation.area, owner);
    EXPECT_EQ(presentation.scene_generation, 0u);
    EXPECT_EQ(viewport.scene(), nullptr);
    EXPECT_FALSE(begin(owner)); // Selected demand waits for host installation acknowledgement.
    const auto messages = drain();
    ASSERT_EQ(messages.size(), 1u);
    const std::string_view wire = messages[0];
    ViewInterestMessage ack;
    ASSERT_TRUE(decode_view_interests({&wire, 1}, {&ack, 1}, error));
    EXPECT_EQ(ack.op, ViewInterestOp::applied);
    EXPECT_EQ(ack.object, owner);
    receive(ack);
    ASSERT_FALSE(HasFatalFailure());
    const auto sequence = session.sequence;
    presentation = {}; // Consumers are empty; retain the root interest.
    ASSERT_TRUE(install_browser_object_presentation(session, views, 1, presentation, now, error));
    EXPECT_TRUE(views.outgoing.empty());
    EXPECT_EQ(session.sequence, sequence);
    EXPECT_FALSE(install_browser_object_presentation(session, views, 1, presentation, now, error));
    EXPECT_EQ(presentation.area, owner);
    ASSERT_TRUE(begin(owner)) << error;
    ASSERT_NO_FATAL_FAILURE(finish());
    EXPECT_EQ(widget.object_title, "Remote <title>");
    EXPECT_EQ(widget.object_details.object, owner);
    EXPECT_FALSE(session.complete[0]);
    EXPECT_EQ(workspace.active_tab()->document.object(), ObjectHandle{});
}

TEST_F(ClientBrowserDetails, StandaloneSelectionAndCloseDoNotTouchAnUnrelatedAreaViewer)
{
    auto* scene = viewport.scene();
    const auto generation = viewport.scene_generation();
    ASSERT_NO_FATAL_FAILURE(standalone(BrowserViewPhase::live, false));
    ASSERT_TRUE(begin(owner)) << error;
    ASSERT_NO_FATAL_FAILURE(finish());
    EXPECT_EQ(viewport.scene(), scene);
    EXPECT_EQ(viewport.scene_generation(), generation);
    ASSERT_TRUE(cancel_browser_details(session, views, widget, workspace, now, demand, error));
    ASSERT_TRUE(close_browser_area_presentation(views, viewport, presentation, now, error));
    EXPECT_EQ(viewport.scene(), scene);
    EXPECT_EQ(viewport.scene_generation(), generation);
    EXPECT_EQ(presentation.area_request, 0u);
    ASSERT_TRUE(close_browser_area_presentation(views, viewport, presentation, now, error));
    EXPECT_EQ(viewport.scene(), scene);
    EXPECT_EQ(viewport.scene_generation(), generation);
}

TEST_F(ClientBrowserDetails, StandaloneBindingDefersQueuedControlsAndClearsFailedInstallation)
{
    ASSERT_NO_FATAL_FAILURE(standalone());
    presentation = {};
    row(1).phase = BrowserViewPhase::ready;
    views.outgoing.push_back("queued control");
    EXPECT_FALSE(install_browser_object_presentation(session, views, 1, presentation, now, error));
    EXPECT_TRUE(error.empty());
    EXPECT_EQ(presentation.area_request, 0u);
    views.outgoing.clear();
    EXPECT_FALSE(install_browser_object_presentation(session, views, 1, presentation, now + view_transfer_lease_ms, error));
    EXPECT_FALSE(error.empty());
    EXPECT_EQ(presentation.area_request, 0u);
    row(1).accepted.toolset = true; // Invalid applied control, after consumer handoff.
    EXPECT_FALSE(install_browser_object_presentation(session, views, 1, presentation, now, error));
    EXPECT_FALSE(error.empty());
    EXPECT_EQ(presentation.area_request, 0u);
    EXPECT_EQ(row(1).phase, BrowserViewPhase::ready);
    EXPECT_TRUE(views.outgoing.empty());
}

TEST_F(ClientBrowserDetails, StandaloneScopesRejectForeignSelectionsPathsAndReplacedSources)
{
    ASSERT_NO_FATAL_FAILURE(standalone());
    auto selection = capture_browser_area_selection(session, views, viewport, presentation, "selected.utc", owner);
    ASSERT_TRUE(selection);
    EXPECT_FALSE(capture_browser_area_selection(session, views, viewport, presentation, "selected.utc", other));
    EXPECT_FALSE(capture_browser_area_selection(session, views, viewport, presentation, "wrong.utc", owner));
    auto stale = *selection;
    ++stale.object.version;
    EXPECT_FALSE(browser_area_selection_current(session, views, viewport, presentation, "selected.utc", stale));
    ++session.generation;
    EXPECT_FALSE(browser_area_selection_current(session, views, viewport, presentation, "selected.utc", *selection));
    --session.generation;
    session.directory = "reconnected";
    EXPECT_FALSE(browser_area_selection_current(session, views, viewport, presentation, "selected.utc", *selection));
    session.directory = presentation.session_directory;
    ++presentation.service_generation;
    EXPECT_FALSE(browser_area_selection_current(session, views, viewport, presentation, "selected.utc", *selection));
    --presentation.service_generation;
    ASSERT_TRUE(begin(owner)) << error;
    ASSERT_NO_FATAL_FAILURE(finish());
    ++std::get<ObjectViewSnapshot>(row(1).snapshot).object.version;
    EXPECT_EQ(advance(), Phase::failed);
    EXPECT_FALSE(widget.object_details.external);
    EXPECT_TRUE(reconcile_browser_area_presentation(session, views, viewport, presentation));
    EXPECT_EQ(presentation.area_request, 0u);
}

TEST_F(ClientBrowserDetails, StandaloneNestedDetailsAndBackKeepRootAndPageWithoutPicking)
{
    ASSERT_NO_FATAL_FAILURE(standalone());
    inventory_page();
    ASSERT_TRUE(begin_nested(nested)) << error;
    ASSERT_NO_FATAL_FAILURE(finish());
    EXPECT_EQ(widget.object_details.object, nested);
    EXPECT_EQ(viewport.scene(), nullptr);
    EXPECT_EQ(row(4).phase, BrowserViewPhase::live);
    ASSERT_TRUE(begin(owner)) << error;
    ASSERT_NO_FATAL_FAILURE(finish());
    EXPECT_EQ(widget.object_details.object, owner);
    EXPECT_EQ(row(1).phase, BrowserViewPhase::live);
    EXPECT_EQ(row(4).phase, BrowserViewPhase::live);
    EXPECT_EQ(viewport.scene(), nullptr);
    for (const auto& open : opens) {
        EXPECT_EQ(open.object, owner);
        EXPECT_EQ(open.area, ObjectHandle{});
    }
}

TEST_F(ClientBrowserDetails, RootAreaSelectionUsesTheSameBatchPath)
{
    ASSERT_TRUE(begin(area)) << error;
    EXPECT_EQ(viewport.active_object(), ObjectHandle{});
    ASSERT_NO_FATAL_FAILURE(finish());
    EXPECT_EQ(widget.object_details.object, area);
    EXPECT_EQ(opens[0].records[0].owner, area);
    ASSERT_EQ(opens[0].records.size(), 2u);
    EXPECT_EQ(opens[0].records[1].owner, area);
}

TEST_F(ClientBrowserDetails, NestedItemsKeepThePlacedSelectionAndRetainTheirInventoryParent)
{
    const auto count = kernel::objects().object_count();
    inventory_page();
    ASSERT_TRUE(begin_nested(nested)) << error;
    EXPECT_EQ(viewport.active_object(), owner);
    EXPECT_EQ(widget.object_details.object, nested);
    ASSERT_NO_FATAL_FAILURE(finish());
    ASSERT_EQ(opens.size(), 1u);
    EXPECT_EQ(opens[0].records[0].owner, nested);
    EXPECT_EQ(opens[0].records[1], (InformationRecordSelection{nested, 2, 2, {int32_t(LanguageID::english)}}));
    EXPECT_TRUE(opens[0].information.empty());
    EXPECT_TRUE(opens[0].inspections.empty());
    EXPECT_EQ(widget.object_details.rows[1].authored_field, 700);
    EXPECT_EQ(widget.object_title, "Remote <title>");
    EXPECT_EQ(widget.object_details.object, nested);
    EXPECT_EQ(viewport.active_object(), owner);
    EXPECT_EQ(row(4).phase, BrowserViewPhase::live);
    EXPECT_EQ(kernel::objects().object_count(), count);
    EXPECT_FALSE(session.complete[0]);
    EXPECT_EQ(workspace.undo_count(), 0u);
    ASSERT_TRUE(cancel_browser_details(session, views, widget, workspace, now, demand, error)) << error;
    EXPECT_EQ(row(4).phase, BrowserViewPhase::live);
    EXPECT_TRUE(views.outgoing.empty());
    ASSERT_TRUE(begin(owner)) << error;
    ASSERT_NO_FATAL_FAILURE(finish());
    EXPECT_EQ(widget.object_details.object, owner);
    EXPECT_EQ(row(4).phase, BrowserViewPhase::live);
}

TEST_F(ClientBrowserDetails, EquippedItemsUseTheSamePageGrant)
{
    inventory_page(true);
    ASSERT_TRUE(begin_nested(nested)) << error;
    ASSERT_NO_FATAL_FAILURE(finish());
    EXPECT_EQ(widget.object_details.object, nested);
    EXPECT_EQ(viewport.active_object(), owner);
}

TEST_F(ClientBrowserDetails, NestedItemHandleCollisionDoesNotUseTheLocalObject)
{
    auto* local = kernel::objects().make<Item>();
    ASSERT_NE(local, nullptr);
    nested = local->handle();
    local->name.add(LanguageID::english, "Local item is not the server item");
    inventory_page();
    const auto count = kernel::objects().object_count();
    ASSERT_TRUE(begin_nested(nested)) << error;
    ASSERT_NO_FATAL_FAILURE(finish());
    EXPECT_EQ(widget.object_title, "Remote <title>");
    EXPECT_EQ(widget.object_details.object, nested);
    EXPECT_EQ(kernel::objects().object_count(), count);
    ASSERT_TRUE(cancel_browser_details(session, views, widget, workspace, now, demand, error)) << error;
    EXPECT_EQ(kernel::objects().get<Item>(nested), local);
    EXPECT_EQ(local->name.get(LanguageID::english), "Local item is not the server item");
    kernel::objects().destroy(nested);
}

TEST_F(ClientBrowserDetails, NestedPreflightPreservesPublishedDetailsForForeignItemsOwnersAndViews)
{
    inventory_page();
    ASSERT_TRUE(begin(owner)) << error;
    ASSERT_NO_FATAL_FAILURE(finish());
    const auto publication = widget.object_details_publication;
    auto foreign = nested;
    ++foreign.version;
    EXPECT_FALSE(begin_nested(foreign));
    EXPECT_NE(error.find(std::to_string(foreign.to_ull())), error.npos) << error;
    EXPECT_NE(error.find("absent from its source page"), error.npos) << error;
    row(4).inventory_selections[0].owner = other;
    EXPECT_FALSE(begin_nested(nested));
    row(4).inventory_selections[0].owner = owner;
    text_bindings[0].source = "not-offered";
    EXPECT_FALSE(begin_nested(nested));
    EXPECT_EQ(widget.object_details_publication, publication);
    EXPECT_EQ(demand.object, owner);
    EXPECT_EQ(viewport.active_object(), owner);
    EXPECT_TRUE(views.outgoing.empty());
}

class ClientBrowserNestedDetailsInvalidation : public ClientBrowserDetails, public ::testing::WithParamInterface<int> { };
TEST_P(ClientBrowserNestedDetailsInvalidation, ParentReplacementClearsValuesAndKeepsOnlyTheCurrentRootHeaderWithoutRetrying)
{
    inventory_page();
    ASSERT_TRUE(begin_nested(nested)) << error;
    ASSERT_NO_FATAL_FAILURE(finish());
    switch (GetParam()) {
    case 0:
        row(4).phase = BrowserViewPhase::invalid;
        break;
    case 1:
        ++row(4).accepted.key.context.sequence;
        break;
    case 2:
        ++row(4).accepted.key.context.subscription;
        break;
    case 3:
        row(4).parent = 99;
        break;
    case 4:
        row(4).cancelled = true;
        break;
    case 5:
        session.directory = "reconnected";
        break;
    }
    const auto sequence = session.sequence;
    EXPECT_EQ(advance(), Phase::failed);
    EXPECT_EQ(widget.object_details.external, GetParam() != 5);
    EXPECT_TRUE(widget.object_details.rows.empty());
    if (GetParam() != 5) {
        EXPECT_EQ(widget.object_details.object, nested);
        EXPECT_EQ(widget.object_details.status, ObjectDetailsStatus::invalid_data);
        EXPECT_FALSE(widget.object_details.diagnostic.empty());
    }
    EXPECT_TRUE(widget.object_title.empty());
    EXPECT_TRUE(views.outgoing.empty());
    EXPECT_EQ(advance(), Phase::failed);
    EXPECT_EQ(session.sequence, sequence);
}
INSTANTIATE_TEST_SUITE_P(NestedDetails, ClientBrowserNestedDetailsInvalidation, ::testing::Range(0, 6));

TEST_F(ClientBrowserDetails, ChildInspectionReplacementPreservesOwnedRootDetails)
{
    ASSERT_TRUE(begin(owner)) << error;
    ASSERT_NO_FATAL_FAILURE(finish(false));
    const auto publication = widget.object_details_publication;
    auto intent = capture_browser_area_selection(session, views, viewport, presentation, workspace.active_tab()->detail, owner);
    ASSERT_TRUE(intent);
    ASSERT_TRUE(apply_browser_area_selection(*intent, session, views, viewport, presentation, "selected.caf.json", now, error)) << error;
    pump();
    EXPECT_EQ(advance(), Phase::installed) << demand.diagnostic;
    pump();
    EXPECT_EQ(widget.object_details_publication, publication);
    EXPECT_EQ(widget.object_title, "Remote <title>");
    const ObjectInspectionSelection selected{owner, ObjectInspectionSurface::creature_sheet, LanguageID::english};
    uint64_t child = 0;
    ASSERT_TRUE(open_browser_inspections(session, views, 1, {&selected, 1}, now, child, error)) << error;
    ready(child);
    ASSERT_TRUE(install_browser_views(views, {&child, 1}, now, error)) << error;
    pump();
    EXPECT_EQ(advance(), Phase::installed) << demand.diagnostic;
    EXPECT_EQ(widget.object_details_publication, publication);
    EXPECT_EQ(row(child).phase, BrowserViewPhase::live);
    ASSERT_TRUE(cancel_browser_details(session, views, widget, workspace, now, demand, error)) << error;
    EXPECT_FALSE(widget.object_details.external);
    EXPECT_EQ(row(child).phase, BrowserViewPhase::live); // Child belongs to its own controller.
}

TEST_F(ClientBrowserDetails, CancelBeforeAcceptanceClosesLateIdentityAndReplacementUsesNewLanguage)
{
    ASSERT_TRUE(begin(owner)) << error;
    EXPECT_EQ(advance(), Phase::loading);
    const auto queued = drain();
    ASSERT_EQ(queued.size(), 1u);
    ViewInterestMessage old;
    const std::string_view bytes = queued[0];
    ASSERT_TRUE(decode_view_interests({&bytes, 1}, {&old, 1}, error)) << error;
    widget.toolset_language = LanguageID::french;
    ASSERT_TRUE(begin(other)) << error;
    EXPECT_EQ(advance(), Phase::loading);
    EXPECT_EQ(demand.request, 0u);
    send(old);
    pump();
    ASSERT_NO_FATAL_FAILURE(finish());
    EXPECT_EQ(widget.object_details.object, other);
    EXPECT_EQ(opens[1].records[0].arguments, (std::vector<int32_t>{int32_t(LanguageID::french)}));
    EXPECT_EQ(opens[1].records[1].arguments, (std::vector<int32_t>{int32_t(LanguageID::french)}));
    EXPECT_EQ(applied.size(), 1u);
}

class ClientBrowserDetailsInvalidation : public ClientBrowserDetails, public ::testing::WithParamInterface<int> { };
TEST_P(ClientBrowserDetailsInvalidation, SourceReplacementClearsOwnedRowsWithoutReopening)
{
    ASSERT_TRUE(begin(owner)) << error;
    ASSERT_NO_FATAL_FAILURE(finish());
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
        break;
    case 10:
        workspace.open_area_tab("replacement.caf.json", "Replacement");
        break;
    case 11:
        workspace.read_only = false;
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
    }
    EXPECT_EQ(advance(), Phase::failed) << demand.diagnostic;
    EXPECT_FALSE(widget.object_details.external);
    EXPECT_TRUE(widget.object_title.empty());
    const auto sequence = session.sequence;
    for (int i = 0; i < 3; ++i) {
        EXPECT_EQ(advance(), Phase::failed);
    }
    EXPECT_EQ(session.sequence, sequence);
}
INSTANTIATE_TEST_SUITE_P(SelectedDetails, ClientBrowserDetailsInvalidation, ::testing::Range(0, 15));

TEST_F(ClientBrowserDetails, ANewSameOwnerPublisherAndReconnectRequestsSurviveOldCleanup)
{
    ASSERT_NO_FATAL_FAILURE(receipts());
    const auto id = demand.request;
    const ObjectInspection replacement{{owner}, {{"New", "Value", "Other publisher"}}};
    ASSERT_TRUE(publish_object_workbench_inspections({&replacement, 1}, "New title", widget, workspace, error)) << error;
    session.directory = "new-connection";
    auto& reused = row(id);
    reused.record_selections[0].owner = other;
    EXPECT_EQ(advance(), Phase::failed);
    EXPECT_EQ(widget.object_title, "New title");
    EXPECT_TRUE(widget.object_details.external);
    EXPECT_EQ(row(id).phase, BrowserViewPhase::ready);
    ASSERT_TRUE(cancel_browser_details(session, views, widget, workspace, now, demand, error)) << error;
    EXPECT_EQ(widget.object_title, "New title");
}

class ClientBrowserDetailsMalformed : public ClientBrowserDetails, public ::testing::WithParamInterface<int> { };
TEST_P(ClientBrowserDetailsMalformed, InvalidPairsNeverPublishPartialRowsOrAppliedAndFailureRemainsVisible)
{
    ASSERT_NO_FATAL_FAILURE(receipts());
    auto& title = std::get<InformationRecordsView>(row(demand.request).snapshot);
    auto& details = title;
    switch (GetParam()) {
    case 0:
        title.results[0].pages[0].strings[0].push_back('\0');
        break;
    case 1:
        details.results[1].selection.owner = other;
        break;
    case 2:
        ++details.context.sequence;
        break;
    case 3:
        details.results[1].selection.arguments[0] = int32_t(LanguageID::french);
        break;
    case 4:
        details.results[1].pages[0].strings[4] = std::string(1, char(0xff));
        break;
    }
    EXPECT_EQ(advance(), Phase::failed) << demand.diagnostic;
    EXPECT_TRUE(widget.object_details.external);
    EXPECT_EQ(widget.object_details.status, ObjectDetailsStatus::invalid_data);
    EXPECT_FALSE(widget.object_details.diagnostic.empty());
    EXPECT_TRUE(widget.object_title.empty());
    EXPECT_TRUE(widget.object_details.rows.empty());
    EXPECT_TRUE(applied.empty());
    pump();
    const auto count = opens.size();
    EXPECT_EQ(advance(), Phase::failed);
    EXPECT_EQ(opens.size(), count);
    session.phase = BrowserPhase::failed;
    EXPECT_EQ(advance(), Phase::failed);
    EXPECT_FALSE(widget.object_details.external);
}
INSTANTIATE_TEST_SUITE_P(SelectedDetails, ClientBrowserDetailsMalformed, ::testing::Range(0, 5));

TEST_F(ClientBrowserDetails, CapacityTimeoutAndInvalidPreflightDoNotRetryOrReplaceValidDemand)
{
    ASSERT_TRUE(begin(owner)) << error;
    const auto publication = widget.object_details_publication;
    bindings[0].column = "missing";
    EXPECT_FALSE(begin(other));
    EXPECT_EQ(widget.object_details_publication, publication);
    EXPECT_EQ(demand.selection.object, owner);
    views.outgoing.push_back("unrelated control");
    EXPECT_EQ(advance(), Phase::loading);
    now += view_transfer_lease_ms;
    EXPECT_EQ(advance(), Phase::failed);
    EXPECT_EQ(widget.object_details.status, ObjectDetailsStatus::invalid_data);
    EXPECT_EQ(views.outgoing.size(), 1u);
    EXPECT_EQ(advance(), Phase::failed);
    EXPECT_EQ(session.sequence, 3u);
}

TEST_F(ClientBrowserDetails, ExhaustedPublicationRejectsWithoutChangingTheExistingWorkbench)
{
    widget.object_details_publication = UINT64_MAX;
    widget.object_title = "Preserved";
    EXPECT_FALSE(begin(owner));
    EXPECT_EQ(demand.phase, Phase::idle);
    EXPECT_EQ(widget.object_title, "Preserved");
    const ObjectInspection selected{{owner}, {}};
    EXPECT_FALSE(publish_object_workbench_inspections({&selected, 1}, "Rejected", widget, workspace, error));
    EXPECT_EQ(widget.object_title, "Preserved");
    EXPECT_EQ(widget.object_details_publication, UINT64_MAX);
}

TEST_F(ClientBrowserDetails, RetiredDetailsKeepDisplayAndNavigationButRejectScalarEdits)
{
    const ObjectInspection selected{{owner}, {{"Identity", "Name", "Retained name"}}};
    ASSERT_TRUE(publish_object_workbench_inspections({&selected, 1}, "Retained title", widget, workspace, error)) << error;
    auto& row = widget.object_details.rows.back();
    row.editor = ObjectDetailsEditorKind::integer;
    row.authored_schema = 3;
    row.authored_member = 4;
    row.edit_value = 7;
    BrowserIntegerEdit edit;
    edit.publication = widget.object_details_publication;
    edit.rows.push_back({{owner, 3, 4}, 7, 8, 0});
    ASSERT_TRUE(current_workbench_integer_edits(edit, widget.object_details, widget.object_details_publication));
    const auto text = widget.object_details.text;
    const auto rows = widget.object_details.rows.size();
    const auto tab = widget.active_object_tab_id;
    const auto resource = widget.object_resource;
    widget.object_workbench_tab_scroll_x = 42;
    widget.object_variables.object = other;
    widget.locstring_row = 0;
    widget.locstring_publication = edit.publication;
    ASSERT_TRUE(retire_object_workbench_details(widget, error)) << error;
    EXPECT_EQ(widget.object_details.text, text);
    EXPECT_EQ(widget.object_details.rows.size(), rows);
    EXPECT_EQ(widget.object_details.status, ObjectDetailsStatus::ready);
    EXPECT_EQ(widget.object_title, "Retained title");
    EXPECT_EQ(widget.active_object_tab_id, tab);
    EXPECT_EQ(widget.object_resource, resource);
    EXPECT_EQ(widget.object_workbench_tab_scroll_x, 42);
    EXPECT_EQ(widget.object_variables.object, other);
    EXPECT_FALSE(widget.locstring_row);
    EXPECT_EQ(widget.locstring_publication, 0);
    EXPECT_FALSE(current_workbench_integer_edits(edit, widget.object_details, widget.object_details_publication));
    edit.publication = widget.object_details_publication;
    EXPECT_FALSE(current_workbench_integer_edits(edit, widget.object_details, widget.object_details_publication));
    ASSERT_TRUE(publish_object_workbench_inspections({&selected, 1}, "Fresh title", widget, workspace, error)) << error;
    EXPECT_EQ(widget.object_variables.object, other);
    EXPECT_EQ(widget.object_workbench_tab_scroll_x, 42);
}

TEST_F(ClientBrowserDetails, InvalidDetailsRetirementPreservesPublicationAndRows)
{
    EXPECT_FALSE(retire_object_workbench_details(widget, error));
    const ObjectInspection selected{{owner}, {{"Identity", "Name", "Retained name"}}};
    ASSERT_TRUE(publish_object_workbench_inspections({&selected, 1}, "Retained title", widget, workspace, error)) << error;
    widget.object_details.rows.back().editor = ObjectDetailsEditorKind::integer;
    widget.object_details_publication = UINT64_MAX;
    const auto text = widget.object_details.text;
    EXPECT_FALSE(retire_object_workbench_details(widget, error));
    EXPECT_EQ(widget.object_details_publication, UINT64_MAX);
    EXPECT_EQ(widget.object_details.rows.back().editor, ObjectDetailsEditorKind::integer);
    EXPECT_EQ(widget.object_details.text, text);
    EXPECT_EQ(widget.object_title, "Retained title");
}

TEST_F(ClientBrowserDetails, SuspendedRefreshRetainsRowsUntilMatchingReplacementArrives)
{
    ASSERT_NO_FATAL_FAILURE(receipts());
    ASSERT_NO_FATAL_FAILURE(finish(false));
    const auto text = widget.object_details.text;
    const auto title = widget.object_title;
    const auto publication = widget.object_details_publication;
    ASSERT_TRUE(suspend_browser_details(session, views, widget, workspace, now, demand, error)) << error;
    EXPECT_EQ(demand.phase, Phase::suspended);
    EXPECT_EQ(demand.request, 0);
    EXPECT_EQ(widget.object_details.text, text);
    EXPECT_EQ(widget.object_title, title);
    EXPECT_GT(widget.object_details_publication, publication);
    EXPECT_FALSE(browser_details_current(session, views, viewport, presentation, widget, workspace, demand));
    const auto suspended = widget.object_details_publication;
    ASSERT_TRUE(suspend_browser_details(session, views, widget, workspace, now, demand, error)) << error;
    EXPECT_EQ(widget.object_details_publication, suspended);
    pump();
    ASSERT_TRUE(begin(owner)) << error;
    EXPECT_EQ(demand.phase, Phase::loading);
    EXPECT_EQ(widget.object_details_publication, suspended);
    EXPECT_EQ(widget.object_details.text, text);
    EXPECT_EQ(widget.object_title, title);
    EXPECT_EQ(widget.object_details.status, ObjectDetailsStatus::ready);
    ASSERT_NO_FATAL_FAILURE(finish());
    EXPECT_GT(widget.object_details_publication, suspended);
    EXPECT_TRUE(browser_details_current(session, views, viewport, presentation, widget, workspace, demand));
}

TEST_F(ClientBrowserDetails, SuspendedSelectionChangeAndExplicitCancellationClearOwnedDisplay)
{
    ASSERT_NO_FATAL_FAILURE(receipts());
    ASSERT_NO_FATAL_FAILURE(finish());
    ASSERT_TRUE(suspend_browser_details(session, views, widget, workspace, now, demand, error)) << error;
    ASSERT_TRUE(begin(other)) << error;
    EXPECT_EQ(widget.object_details.object, other);
    EXPECT_EQ(widget.object_details.status, ObjectDetailsStatus::empty);
    EXPECT_TRUE(widget.object_details.rows.empty());
    ASSERT_NO_FATAL_FAILURE(finish());
    ASSERT_TRUE(suspend_browser_details(session, views, widget, workspace, now, demand, error)) << error;
    ASSERT_TRUE(cancel_browser_details(session, views, widget, workspace, now, demand, error)) << error;
    EXPECT_EQ(demand.phase, Phase::idle);
    EXPECT_FALSE(widget.object_details.external);
}

TEST_F(ClientBrowserDetails, RepeatedRefreshRetainsDisplayAndDiscardsUnpublishedReplacements)
{
    ASSERT_NO_FATAL_FAILURE(receipts());
    ASSERT_NO_FATAL_FAILURE(finish());
    const auto text = widget.object_details.text;
    const auto title = widget.object_title;
    for (const bool complete_reply : {false, true}) {
        ASSERT_TRUE(suspend_browser_details(session, views, widget, workspace, now, demand, error)) << error;
        ASSERT_TRUE(begin(owner)) << error;
        ASSERT_EQ(advance(), Phase::loading);
        const auto pending = demand.request;
        ASSERT_NE(pending, 0);
        if (complete_reply) { ASSERT_NO_FATAL_FAILURE(ready(pending)); }
        const auto publication = widget.object_details_publication;
        ASSERT_TRUE(suspend_browser_details(session, views, widget, workspace, now, demand, error)) << error;
        ASSERT_EQ(demand.phase, Phase::suspended);
        EXPECT_EQ(demand.request, 0);
        EXPECT_GT(widget.object_details_publication, publication);
        EXPECT_EQ(widget.object_details.text, text);
        EXPECT_EQ(widget.object_title, title);
        EXPECT_FALSE(browser_details_current(session, views, viewport, presentation, widget, workspace, demand));
        pump();
        ASSERT_FALSE(HasFatalFailure());
        EXPECT_EQ(widget.object_details.text, text);
        ASSERT_TRUE(begin(owner)) << error;
        EXPECT_EQ(widget.object_details.text, text);
        ASSERT_NO_FATAL_FAILURE(finish());
    }
}

TEST_F(ClientBrowserDetails, InitialLoadingPlaceholderIsNotRetainedOnRefresh)
{
    ASSERT_TRUE(begin(owner)) << error;
    ASSERT_EQ(widget.object_details.status, ObjectDetailsStatus::empty);
    ASSERT_TRUE(suspend_browser_details(session, views, widget, workspace, now, demand, error)) << error;
    EXPECT_EQ(demand.phase, Phase::idle);
    EXPECT_FALSE(widget.object_details.external);
}

TEST_F(ClientBrowserDetails, SuspensionRejectsChangedSessionEvenWithIdenticalOwner)
{
    ASSERT_NO_FATAL_FAILURE(receipts());
    ASSERT_NO_FATAL_FAILURE(finish());
    session.directory = "another-session";
    ASSERT_TRUE(suspend_browser_details(session, views, widget, workspace, now, demand, error)) << error;
    EXPECT_EQ(demand.phase, Phase::idle);
    EXPECT_FALSE(widget.object_details.external);
}

TEST_F(ClientBrowserDetails, SameOwnerNewPublicationSurvivesCleanupWithinTheSameConnection)
{
    ASSERT_NO_FATAL_FAILURE(receipts());
    const auto previous = demand.publication;
    const ObjectInspection replacement{{owner}, {{"New", "Value", "Other publisher"}}};
    ASSERT_TRUE(publish_object_workbench_inspections({&replacement, 1}, "New title", widget, workspace, error)) << error;
    EXPECT_GT(widget.object_details_publication, previous);
    EXPECT_EQ(advance(), Phase::failed);
    pump();
    EXPECT_EQ(closed.size(), 1u);
    EXPECT_TRUE(applied.empty());
    EXPECT_EQ(widget.object_title, "New title");
    EXPECT_TRUE(widget.object_details.external);
    ASSERT_TRUE(cancel_browser_details(session, views, widget, workspace, now, demand, error)) << error;
    EXPECT_EQ(widget.object_title, "New title");
}

TEST_F(ClientBrowserDetails, FullControlQueueDuringCleanupRequiresResetAndReleasesDisplayedRows)
{
    ASSERT_NO_FATAL_FAILURE(receipts());
    views.outgoing.assign(views.rows.size(), "occupied control");
    EXPECT_FALSE(cancel_browser_details(session, views, widget, workspace, now, demand, error));
    EXPECT_EQ(demand.phase, Phase::reset_required);
    EXPECT_FALSE(widget.object_details.external);
    EXPECT_FALSE(demand.diagnostic.empty());
    EXPECT_FALSE(begin(other));
    EXPECT_EQ(advance(), Phase::reset_required);
    EXPECT_EQ(views.outgoing.size(), views.rows.size());
}

class ClientBrowserDetailsTimeout : public ClientBrowserDetails, public ::testing::WithParamInterface<int> { };
TEST_P(ClientBrowserDetailsTimeout, StalledReceiptAndInstallationFailWithoutRetry)
{
    ASSERT_TRUE(begin(owner)) << error;
    ASSERT_EQ(advance(), Phase::loading);
    if (GetParam() == 1 || GetParam() == 3) { ASSERT_NO_FATAL_FAILURE(ready(demand.request)); }
    if (GetParam() == 1) { views.outgoing.push_back("occupied control"); }
    if (GetParam() == 2) { pump(); } // Accepted and receiving, no part receipt yet.
    if (GetParam() == 3) {
        ASSERT_EQ(advance(), Phase::installed); // Do not deliver applied acknowledgement.
    }
    now += view_transfer_lease_ms;
    EXPECT_EQ(advance(), Phase::failed) << demand.diagnostic;
    EXPECT_EQ(widget.object_details.status, ObjectDetailsStatus::invalid_data);
    EXPECT_FALSE(widget.object_details.diagnostic.empty());
    const auto sequence = session.sequence;
    EXPECT_EQ(advance(), Phase::failed);
    EXPECT_EQ(session.sequence, sequence);
}
INSTANTIATE_TEST_SUITE_P(SelectedDetails, ClientBrowserDetailsTimeout, ::testing::Range(0, 4));

class ClientBrowserWorkbench : public ClientBrowserDetails {
protected:
    BrowserMetadata metadata;
    BrowserWorkbenchBindings ui;
    RmlSmallsBridge bridge;
    VirtualListHost lists;
    ObjectHandle selected = owner;

    void SetUp() override
    {
        ClientBrowserDetails::SetUp();
        auto& manifest = std::get<PropsetManifestView>(views.rows[12].snapshot).manifest;
        PropsetSchema progression_schema{"demo.Progression", ObjectType::creature, {}};
        for (const auto* name : {"identities", "levels"}) {
            progression_schema.fields.push_back({name, smalls::PropsetPrimitive::integer,
                smalls::PropsetFieldShape::fixed_array, 8, 8, {{PropsetTypeKind::primitive, "int"}}});
        }
        manifest.schemas.push_back(std::move(progression_schema));
        PropsetInformationView progression;
        progression.name = "progression";
        progression.records.clients = 2;
        progression.records.schema = "demo.ClassRow";
        for (const auto* name : {"slot", "class_id", "level", "minimum", "maximum", "choice_property", "choice_current"}) {
            progression.records.columns.push_back({name, "int", "int", smalls::DataValueType::integer});
        }
        progression.records.columns.push_back({"editable", "bool", "bool", smalls::DataValueType::boolean});
        progression.records.columns.push_back({"removable", "bool", "bool", smalls::DataValueType::boolean});
        for (const auto* name : {"label", "schema", "level_field", "identity_field", "choice_source"}) {
            progression.records.columns.push_back({name, "string", "string", smalls::DataValueType::string});
        }
        manifest.views.push_back(std::move(progression));
        using T = smalls::DataValueType;
        manifest.views.push_back({"slot_choices", {}, 0, {2, "unrelated.Choices", {{"property", "int", "int", T::integer}, {"option", "int", "int", T::integer}, {"current", "int", "int", T::integer}, {"label", "string", "string", T::string}, {"schema", "string", "string", T::string}, {"field", "string", "string", T::string}, {"element", "int", "int", T::integer}, {"expected", "int", "int", T::integer}, {"desired", "int", "int", T::integer}}, {"property"}}});
        std::ranges::sort(manifest.views, {}, &PropsetInformationView::name);
        ASSERT_TRUE(validate_propset_manifests({&manifest, 1}, error)) << error;
        metadata.phase = BrowserMetadataPhase::ready;
        metadata.requests = {2, 3};
        ui.titles = bindings;
        ui.text = text_bindings;
        ui.information = information;
        ui.information.push_back({ObjectWorkbenchSurface::classes, "progression"});
    }
    bool tick(BrowserWorkbenchRestore* restore = nullptr, render::viewer::ViewerSession* item_viewer = nullptr)
    {
        return advance_browser_workbench(session, views, metadata, viewport, presentation,
            widget, workspace, bridge, lists, ui, selected, ++now, composition, item_viewer, restore);
    }
    void root_ready()
    {
        for (size_t i = 0; i < 100; ++i) {
            tick();
            pump();
            ASSERT_FALSE(composition.reset_required) << composition.diagnostic;
            ASSERT_NE(demand.phase, Phase::failed) << demand.diagnostic;
            if (demand.phase == Phase::installed && !demand.request) { return; }
        }
        FAIL() << "Composed root did not finish";
    }
};

TEST_F(ClientBrowserWorkbench, StandaloneSheetComposesNamedDemandAndReturnsToDetails)
{
    ToolsetBackend backend;
    backend.bind(&bridge, nullptr, &workspace);
    auto cleanup = scope_exit([&] {
        bridge.clear_active_object();
        script_command_host().bind(nullptr, nullptr);
    });
    ASSERT_TRUE(backend.initialize());
    ui.information.push_back({ObjectWorkbenchSurface::sheet, "traits"});
    ASSERT_NO_FATAL_FAILURE(standalone());
    ASSERT_NO_FATAL_FAILURE(root_ready());
    const auto publication = widget.object_details_publication;
    widget.object_workbench_surface = ObjectWorkbenchSurface::sheet;
    for (int i = 0; i < 100 && composition.sheet.phase != BrowserSheetPhase::installed; ++i) {
        tick();
        pump();
    }
    ASSERT_EQ(composition.sheet.phase, BrowserSheetPhase::installed) << composition.diagnostic;
    EXPECT_EQ(composition.sheet.information.view, "traits");
    EXPECT_FALSE(viewport.scene());
    EXPECT_EQ(widget.object_details_publication, publication);
    widget.object_workbench_surface = ObjectWorkbenchSurface::details;
    tick();
    pump();
    EXPECT_EQ(composition.sheet.phase, BrowserSheetPhase::idle);
    EXPECT_EQ(widget.object_title, "Remote <title>");
    EXPECT_EQ(widget.object_details_publication, publication);
    bridge.clear_active_object();
}

TEST_F(ClientBrowserWorkbench, StandaloneDetailsClassesAndVariablesUseTheExistingWorkbenchWithoutScene)
{
    const auto count = kernel::objects().object_count();
    ASSERT_NO_FATAL_FAILURE(standalone());
    ASSERT_NO_FATAL_FAILURE(root_ready());
    EXPECT_EQ(widget.object_title, "Remote <title>");
    const auto sequence = session.sequence;
    for (int i = 0; i < 20; ++i) {
        EXPECT_FALSE(tick());
    }
    EXPECT_EQ(session.sequence, sequence);
    widget.object_workbench_surface = ObjectWorkbenchSurface::classes;
    for (int i = 0; i < 100 && composition.classes.phase != BrowserClassesPhase::installed; ++i) {
        tick();
        pump();
    }
    ASSERT_EQ(composition.classes.phase, BrowserClassesPhase::installed) << composition.diagnostic;
    widget.object_workbench_surface = ObjectWorkbenchSurface::variables;
    for (int i = 0; i < 100 && composition.variables.phase != BrowserVariablesPhase::installed; ++i) {
        tick();
        pump();
    }
    ASSERT_EQ(composition.variables.phase, BrowserVariablesPhase::installed) << composition.diagnostic;
    EXPECT_EQ(widget.object_variables.object, owner);
    EXPECT_TRUE(widget.object_variables.read_only);
    EXPECT_EQ(viewport.scene(), nullptr);
    EXPECT_EQ(kernel::objects().object_count(), count);
    for (const auto& open : opens) {
        EXPECT_EQ(open.object, owner);
    }
    workspace.open_area_tab("selected.caf.json", "Area");
    EXPECT_TRUE(tick());
    EXPECT_FALSE(widget.object_details.external);
    EXPECT_EQ(row(1).phase, BrowserViewPhase::live);
}

TEST_F(ClientBrowserWorkbench, SelectedRootOpensOnlyDetailsAndStableFramesDoNotRequestAgain)
{
    const auto count = kernel::objects().object_count();
    root_ready();
    ASSERT_EQ(opens.size(), 1u);
    EXPECT_TRUE(widget.object_details.external);
    EXPECT_EQ(widget.object_details.object, owner);
    EXPECT_EQ(workspace.active_tab()->document.object(), ObjectHandle{});
    const auto sequence = session.sequence;
    for (int i = 0; i < 50; ++i) {
        EXPECT_FALSE(tick());
        pump();
    }
    EXPECT_EQ(session.sequence, sequence);
    EXPECT_EQ(kernel::objects().object_count(), count);
}

TEST_F(ClientBrowserWorkbench, RefreshCancellationAndReplacementKeepSameOwnerDetailsVisible)
{
    for (size_t i = 0; i < 100 && demand.phase != Phase::installed; ++i) {
        tick();
        pump();
    }
    ASSERT_EQ(demand.phase, Phase::installed) << demand.diagnostic;
    const auto text = widget.object_details.text;
    const auto title = widget.object_title;
    ++presentation.context.sequence;
    views.rows[0].accepted.key.context = presentation.context;
    std::get<AreaViewSnapshot>(views.rows[0].snapshot).context = presentation.context;
    ASSERT_TRUE(cancel_browser_workbench(session, views, viewport, presentation,
        widget, workspace, bridge, lists, ++now, composition, error, nullptr, true))
        << error;
    ASSERT_EQ(demand.phase, Phase::suspended);
    EXPECT_EQ(widget.object_details.text, text);
    const auto publication = widget.object_details_publication;
    pump();
    tick();
    EXPECT_EQ(demand.phase, Phase::loading);
    EXPECT_EQ(widget.object_details_publication, publication);
    EXPECT_EQ(widget.object_details.text, text);
    EXPECT_EQ(widget.object_title, title);
    for (size_t i = 0; i < 100 && demand.phase != Phase::installed; ++i) {
        pump();
        tick();
    }
    ASSERT_EQ(demand.phase, Phase::installed) << demand.diagnostic;
    EXPECT_GT(widget.object_details_publication, publication);
    ASSERT_TRUE(cancel_browser_workbench(session, views, viewport, presentation,
        widget, workspace, bridge, lists, ++now, composition, error))
        << error;
    EXPECT_EQ(demand.phase, Phase::idle);
    EXPECT_FALSE(widget.object_details.external);
}

TEST_F(ClientBrowserWorkbench, SuspendedWorkbenchWithoutTargetClearsDeletedObjectDetailsOnCancel)
{
    root_ready();
    ASSERT_TRUE(widget.object_details.external);
    ASSERT_EQ(widget.object_details.object, owner);
    ASSERT_TRUE(cancel_browser_workbench(session, views, viewport, presentation,
        widget, workspace, bridge, lists, ++now, composition, error, nullptr, true))
        << error;
    EXPECT_EQ(composition.target.area_request, 0u);
    ASSERT_EQ(demand.phase, Phase::suspended);
    ASSERT_TRUE(widget.object_details.external);
    ASSERT_TRUE(cancel_browser_workbench(session, views, viewport, presentation,
        widget, workspace, bridge, lists, ++now, composition, error))
        << error;
    EXPECT_EQ(demand.phase, Phase::idle);
    EXPECT_FALSE(widget.object_details.external);
    EXPECT_EQ(widget.object_details.object.type, ObjectType::invalid);
}

TEST_F(ClientBrowserWorkbench, SectionEntryRequestsNamedClassesAndLeavingClosesOnlyItsInterest)
{
    root_ready();
    widget.object_workbench_surface = ObjectWorkbenchSurface::classes;
    for (int i = 0; i < 100 && composition.classes.phase != BrowserClassesPhase::installed; ++i) {
        tick();
        pump();
    }
    ASSERT_EQ(composition.classes.phase, BrowserClassesPhase::installed) << composition.diagnostic;
    ASSERT_EQ(opens.size(), 2u);
    ASSERT_EQ(opens.back().records.size(), 1u);
    EXPECT_EQ(browser_information(views, 2)->views[opens.back().records[0].view - 1].name, "progression"); // Alternate name, from the fixture declaration.
    EXPECT_EQ(widget.creature_view.creature_class_presentation.object, owner);
    const auto root = widget.object_details_publication;
    const auto request = composition.classes.request;
    widget.object_workbench_surface = ObjectWorkbenchSurface::details;
    EXPECT_TRUE(tick());
    pump();
    EXPECT_EQ(composition.classes.phase, BrowserClassesPhase::idle);
    EXPECT_EQ(widget.object_details_publication, root);
    EXPECT_EQ(demand.phase, Phase::installed);
    EXPECT_EQ(views.rows[0].phase, BrowserViewPhase::live);
    EXPECT_TRUE(std::ranges::any_of(closed, [&](const auto& close) { return close.request == request; }));
}

TEST_F(ClientBrowserWorkbench, VariablesDemandUsesCurrentAreaAndSelection)
{
    root_ready();
    widget.object_workbench_surface = ObjectWorkbenchSurface::variables;
    for (int i = 0; i < 100 && composition.variables.phase != BrowserVariablesPhase::installed; ++i) {
        tick();
        pump();
    }
    ASSERT_EQ(composition.variables.phase, BrowserVariablesPhase::installed) << composition.diagnostic;
    ASSERT_EQ(opens.size(), 2u);
    EXPECT_EQ(opens.back().key.kind, ViewKind::variables);
    EXPECT_EQ(opens.back().variables[0].owner, owner);
    EXPECT_EQ(widget.object_variables.object, owner);
    EXPECT_TRUE(widget.object_variables.read_only);
}

TEST_F(ClientBrowserWorkbench, UnsupportedSectionDoesNotRetryAndAnotherSectionStillWorks)
{
    root_ready();
    widget.object_workbench_surface = ObjectWorkbenchSurface::feats;
    EXPECT_TRUE(tick());
    EXPECT_FALSE(composition.diagnostic.empty());
    const auto sequence = session.sequence;
    for (int i = 0; i < 50; ++i) {
        EXPECT_FALSE(tick());
    }
    EXPECT_EQ(session.sequence, sequence);
    EXPECT_EQ(demand.phase, Phase::installed);
    widget.object_workbench_surface = ObjectWorkbenchSurface::classes;
    for (int i = 0; i < 100 && composition.classes.phase != BrowserClassesPhase::installed; ++i) {
        tick();
        pump();
    }
    EXPECT_EQ(composition.classes.phase, BrowserClassesPhase::installed) << composition.diagnostic;
    EXPECT_TRUE(composition.diagnostic.empty());
}

TEST_F(ClientBrowserWorkbench, ReplacingSelectionCancelsOldSectionBeforeNewRoot)
{
    root_ready();
    widget.object_workbench_surface = ObjectWorkbenchSurface::classes;
    tick();
    pump(); // Old selection is still receiving when the user picks another object.
    selected = other;
    root_ready();
    EXPECT_EQ(widget.object_details.object, other);
    EXPECT_EQ(composition.target.object, other);
    EXPECT_EQ(composition.classes.phase, BrowserClassesPhase::idle);
    EXPECT_FALSE(kernel::objects().valid(other));
}

TEST_F(ClientBrowserWorkbench, LeavingAreaClosesChildrenAndRootWithoutClosingParent)
{
    root_ready();
    widget.object_workbench_surface = ObjectWorkbenchSurface::classes;
    for (int i = 0; i < 100 && composition.classes.phase != BrowserClassesPhase::installed; ++i) {
        tick();
        pump();
    }
    ASSERT_EQ(composition.classes.phase, BrowserClassesPhase::installed);
    workspace.open_tab("home", "Home", WorkspaceTabKind::home);
    EXPECT_TRUE(tick());
    pump();
    EXPECT_EQ(demand.phase, Phase::idle);
    EXPECT_EQ(composition.classes.phase, BrowserClassesPhase::idle);
    EXPECT_EQ(widget.object_details.status, ObjectDetailsStatus::empty);
    EXPECT_EQ(views.rows[0].phase, BrowserViewPhase::live);
    EXPECT_EQ(presentation.area_request, 1u);
}

TEST_F(ClientBrowserWorkbench, InvalidatedRootCancelsDisplayedSectionWithoutAutomaticRetry)
{
    root_ready();
    widget.object_workbench_surface = ObjectWorkbenchSurface::classes;
    for (int i = 0; i < 100 && composition.classes.phase != BrowserClassesPhase::installed; ++i) {
        tick();
        pump();
    }
    views.rows[0].phase = BrowserViewPhase::invalid;
    EXPECT_TRUE(tick());
    EXPECT_EQ(demand.phase, Phase::failed);
    EXPECT_EQ(composition.classes.phase, BrowserClassesPhase::idle);
    const auto sequence = session.sequence;
    for (int i = 0; i < 20; ++i) {
        tick();
    }
    EXPECT_EQ(session.sequence, sequence);
}

TEST_F(ClientBrowserWorkbench, InstalledUiBindingsLoadAsOneOwnedBatch)
{
    kernel::runtime().add_module_path("stdlib/toolset");
    BrowserWorkbenchBindings loaded;
    ASSERT_TRUE(load_browser_workbench_bindings(kernel::runtime(), "toolset.ui", loaded, error)) << error;
    EXPECT_EQ(loaded.information.size(), 4u);
    EXPECT_EQ(loaded.text.size(), 2u);
    EXPECT_FALSE(loaded.titles.empty());
    EXPECT_FALSE(loaded.spells.empty());
    EXPECT_FALSE(loaded.appearances.empty());
    EXPECT_FALSE(loaded.bodies.empty());
    EXPECT_FALSE(loaded.items.empty());
    const auto saved = loaded.information;
    EXPECT_FALSE(load_browser_workbench_bindings(kernel::runtime(), "missing.ui", loaded, error));
    EXPECT_EQ(loaded.information, saved);
}

class ClientBrowserItemNavigation : public ClientBrowserWorkbench {
protected:
    uint64_t page_request = 0;
    void page_icon(bool equipped)
    {
        auto& grid = widget.inventory_view;
        const std::string source = "rollnw-item-icon://v1/retained";
        const InventoryTextSlice slice{static_cast<uint32_t>(grid.creature_inventory.text.size()), static_cast<uint32_t>(source.size())};
        grid.creature_inventory.text += source;
        if (equipped) {
            grid.creature_inventory.equipment[0].icon_source = slice;
        } else {
            grid.creature_inventory.inventory[0].icon_source = slice;
        }
        grid.item_icon_cache.resource_generation = kernel::resman().generation();
        grid.item_icon_cache.textures = {{.source = source, .width = 1, .height = 1, .rgba = {1, 2, 3, 255}}};
    }
    void grid_ready(bool equipped = false)
    {
        ASSERT_NO_FATAL_FAILURE(root_ready());
        const auto request = session.sequence + 1;
        const auto next_subscription = subscription + 1;
        inventory_page(equipped);
        page_request = request;
        session.sequence = views.last_request = request;
        views.last_subscription = subscription = next_subscription;
        views.rows[14].request = views.rows[14].accepted.request = request;
        views.rows[14].accepted.key.context.subscription = next_subscription;
        std::get<InventoryPageSnapshot>(views.rows[14].snapshot).context = views.rows[14].accepted.key.context;
        auto& page = std::get<InventoryPageSnapshot>(views.rows[14].snapshot).pages[0];
        page.page_count = 2;
        page.selection.page = 1;
        views.rows[14].inventory_selections = {page.selection};
        if (!equipped) { page.items[0].source_index = 23; }
        auto& grid = widget.inventory_view;
        grid.creature_inventory = {.object = owner, .status = InventoryViewStatus::ready, .read_only = true, .selected_page = 1, .page_count = 2, .row_count = 10, .column_count = 6};
        if (equipped) {
            grid.creature_inventory.equipment[0].item = nested;
        } else {
            grid.creature_inventory.inventory.push_back({.item = nested, .source_index = 23, .page = 1, .width = 1, .height = 1});
        }
        grid.creature_inventory.text = "Retained grid data";
        ++grid.presentation_generation;
        grid.creature_inventory_page = 1;
        grid.creature_inventory_selection = equipped ? -1 : 23;
        composition.surface = widget.object_workbench_surface = ObjectWorkbenchSurface::inventory;
        composition.inventory = {.phase = BrowserInventoryPhase::installed, .selection = composition.target, .area = area, .object = owner, .language = LanguageID::english, .page = 1, .manifest_request = 2, .manifest_generation = 2, .page_request = page_request, .presentation_generation = grid.presentation_generation};
    }
    InventoryItemNavigationClick edge(bool back = false)
    {
        return {.kind = back ? InventoryItemNavigationClick::Kind::back : InventoryItemNavigationClick::Kind::edit,
            .surface = widget.object_workbench_surface,
            .owner = widget.object_details.object,
            .item = back ? widget.inventory_item_parents.back().object : nested,
            .tab_id = workspace.active_tab_id(),
            .selection = widget.inventory_view.creature_inventory_selection,
            .page = widget.inventory_view.creature_inventory_page,
            .external = true,
            .details_publication = widget.object_details_publication,
            .inventory_publication = widget.inventory_view.presentation_generation};
    }
    void open_item()
    {
        widget.inventory_navigation = edge();
        ASSERT_NO_FATAL_FAILURE(root_ready());
        ASSERT_EQ(widget.object_details.object, nested);
        ASSERT_FALSE(composition.parents.empty());
    }
};

class ClientBrowserInventoryIcon : public ClientBrowserItemNavigation, public ::testing::WithParamInterface<bool> { };

TEST_P(ClientBrowserInventoryIcon, ReusesPagePixelsAcrossSectionsAndClearsOnBack)
{
    ASSERT_NO_FATAL_FAILURE(grid_ready(GetParam()));
    page_icon(GetParam());
    const auto* pixels = widget.inventory_view.item_icon_cache.textures[0].rgba.data();
    const auto count = kernel::objects().object_count();
    ASSERT_NO_FATAL_FAILURE(open_item());
    auto& preview = widget.item_preview;
    EXPECT_TRUE(preview.external);
    EXPECT_EQ(preview.item, nested);
    EXPECT_EQ(preview.icon, "rollnw-item-icon://v1/retained");
    EXPECT_TRUE(preview.diagnostic.empty());
    EXPECT_EQ(preview.preview_object(), ObjectHandle{});
    EXPECT_TRUE(preview.icons.textures.empty());
    const auto revision = preview.revision;
    const auto sequence = session.sequence;
    for (int i = 0; i < 30; ++i) {
        EXPECT_FALSE(tick());
    }
    EXPECT_EQ(preview.revision, revision);
    EXPECT_EQ(session.sequence, sequence);
    widget.object_workbench_surface = ObjectWorkbenchSurface::variables;
    for (int i = 0; i < 100 && composition.variables.phase != BrowserVariablesPhase::installed; ++i) {
        tick();
        pump();
    }
    ASSERT_EQ(composition.variables.phase, BrowserVariablesPhase::installed);
    EXPECT_EQ(preview.revision, revision);
    EXPECT_EQ(preview.icon, "rollnw-item-icon://v1/retained");
    EXPECT_EQ(widget.inventory_view.item_icon_cache.textures[0].rgba.data(), pixels);
    widget.inventory_navigation = edge(true);
    ASSERT_NO_FATAL_FAILURE(root_ready());
    EXPECT_TRUE(preview.icon.empty());
    EXPECT_FALSE(preview.external);
    EXPECT_EQ(widget.inventory_view.item_icon_cache.textures[0].rgba.data(), pixels);
    EXPECT_EQ(kernel::objects().object_count(), count);
    EXPECT_TRUE(std::ranges::none_of(opens, [](const auto& open) { return open.key.kind == ViewKind::item_icons || open.key.kind == ViewKind::inventory_pages; }));
}

TEST_P(ClientBrowserInventoryIcon, MissingOrStaleSourcesDoNotResolveNativeItemsOrRetry)
{
    ASSERT_NO_FATAL_FAILURE(grid_ready(GetParam()));
    page_icon(GetParam());
    const auto count = kernel::objects().object_count();
    for (int mode = 0; mode < 6; ++mode) {
        SCOPED_TRACE(mode);
        auto rows = widget.inventory_view.creature_inventory;
        auto cache = widget.inventory_view.item_icon_cache;
        auto item = nested;
        if (mode == 0) { ++item.version; }
        if (mode == 1) { rows.text.clear(); }
        if (mode == 2) { cache.textures.clear(); }
        if (mode == 3) { ++cache.resource_generation; }
        if (mode == 4) { rows.read_only = false; }
        if (mode == 5) { rows.status = InventoryViewStatus::loading; }
        ItemPreviewState preview;
        EXPECT_TRUE(refresh_inventory_item_preview(preview, item, rows, cache, 1));
        EXPECT_TRUE(preview.external);
        EXPECT_TRUE(preview.icon.empty());
        EXPECT_FALSE(preview.diagnostic.empty());
        EXPECT_EQ(preview.preview_object(), ObjectHandle{});
        EXPECT_FALSE(select_item_preview_gender(preview, item, 1));
        EXPECT_EQ(kernel::objects().object_count(), count);
        if (mode < 4) { EXPECT_FALSE(refresh_inventory_item_preview(preview, item, rows, cache, 1)); }
    }
}

TEST_P(ClientBrowserInventoryIcon, UnrelatedModelPublicationRetainsOwnedPixelsAndSelectedPreview)
{
    ASSERT_NO_FATAL_FAILURE(grid_ready(GetParam()));
    page_icon(GetParam());
    ASSERT_NO_FATAL_FAILURE(open_item());
    auto& preview = widget.item_preview;
    const auto icon = preview.icon;
    const auto revision = preview.revision;
    const auto* pixels = widget.inventory_view.item_icon_cache.textures[0].rgba.data();
    preview.received_scene = 42;
    preview.armor = true;
    preview.gender = 1;
    kernel::resman().unfreeze();
    kernel::resman().build_registry();
    EXPECT_FALSE(tick());
    EXPECT_EQ(preview.icon, icon);
    EXPECT_EQ(preview.revision, revision);
    EXPECT_EQ(preview.received_scene, 42u);
    EXPECT_EQ(preview.gender, 1);
    EXPECT_EQ(widget.inventory_view.item_icon_cache.textures[0].rgba.data(), pixels);
    EXPECT_EQ(preview.preview_object(), ObjectHandle{});
    EXPECT_TRUE(preview.has_3d_preview());
}

TEST_P(ClientBrowserInventoryIcon, CacheGenerationChangeClearsTheDisplayedSource)
{
    ASSERT_NO_FATAL_FAILURE(grid_ready(GetParam()));
    page_icon(GetParam());
    ASSERT_NO_FATAL_FAILURE(open_item());
    ASSERT_FALSE(widget.item_preview.icon.empty());
    ++widget.inventory_view.item_icon_cache.resource_generation;
    EXPECT_TRUE(tick());
    EXPECT_TRUE(widget.item_preview.icon.empty());
    EXPECT_FALSE(widget.item_preview.diagnostic.empty());
    const auto sequence = session.sequence;
    const auto revision = widget.item_preview.revision;
    EXPECT_FALSE(tick());
    EXPECT_EQ(widget.item_preview.revision, revision);
    EXPECT_EQ(session.sequence, sequence);
}
INSTANTIATE_TEST_SUITE_P(SelectedPage, ClientBrowserInventoryIcon, ::testing::Bool());

TEST_F(ClientBrowserItemNavigation, SparsePageOpensItemAndBackRetainsRowsAndSelectionWithoutPageTransfers)
{
    ASSERT_NO_FATAL_FAILURE(grid_ready());
    const auto publication = widget.inventory_view.presentation_generation;
    const auto* cache = &widget.inventory_view.item_icon_cache;
    const auto count = kernel::objects().object_count();
    ASSERT_NO_FATAL_FAILURE(open_item());
    EXPECT_EQ(viewport.active_object(), owner);
    EXPECT_EQ(demand.inventory_request, page_request);
    EXPECT_EQ(views.rows[14].phase, BrowserViewPhase::live);
    EXPECT_EQ(composition.parents.back().widget.creature_inventory.text, "Retained grid data");
    EXPECT_EQ(widget.inventory_item_parents.size(), 1u);
    EXPECT_EQ(widget.inventory_item_parents[0].title, "Remote <title>");
    EXPECT_EQ(opens.size(), 2u);
    const auto sequence = session.sequence;
    for (int i = 0; i < 30; ++i) {
        EXPECT_FALSE(tick());
    }
    EXPECT_EQ(session.sequence, sequence);
    widget.inventory_navigation = edge(true);
    ASSERT_NO_FATAL_FAILURE(root_ready());
    EXPECT_TRUE(composition.parents.empty());
    EXPECT_EQ(widget.object_details.object, owner);
    EXPECT_EQ(widget.object_workbench_surface, ObjectWorkbenchSurface::inventory);
    EXPECT_EQ(widget.inventory_view.creature_inventory_page, 1);
    EXPECT_EQ(widget.inventory_view.creature_inventory_selection, 23);
    EXPECT_EQ(widget.inventory_view.creature_inventory.text, "Retained grid data");
    EXPECT_GT(widget.inventory_view.presentation_generation, publication);
    EXPECT_EQ(&widget.inventory_view.item_icon_cache, cache);
    EXPECT_EQ(opens.size(), 3u);
    EXPECT_TRUE(std::ranges::none_of(opens, [](const auto& open) { return open.key.kind == ViewKind::inventory_pages || open.key.kind == ViewKind::item_icons; }));
    EXPECT_TRUE(std::ranges::none_of(closed, [&](const auto& close) { return close.request == page_request; }));
    EXPECT_EQ(kernel::objects().object_count(), count);
}

TEST_F(ClientBrowserItemNavigation, EquippedItemsOpenAndUnsupportedSectionsNeverRequestParentData)
{
    ASSERT_NO_FATAL_FAILURE(grid_ready(true));
    ASSERT_NO_FATAL_FAILURE(open_item());
    const auto sequence = session.sequence;
    for (const auto surface : {ObjectWorkbenchSurface::item_properties, ObjectWorkbenchSurface::inventory}) {
        widget.object_workbench_surface = surface;
        EXPECT_TRUE(tick());
        EXPECT_FALSE(composition.diagnostic.empty());
        EXPECT_EQ(session.sequence, sequence);
        EXPECT_EQ(widget.object_details.object, nested);
        EXPECT_EQ(composition.parents.back().inventory.phase, BrowserInventoryPhase::installed);
    }
}

TEST_F(ClientBrowserItemNavigation, StaleOrForeignEdgesPreserveTheDisplayedParent)
{
    ASSERT_NO_FATAL_FAILURE(grid_ready());
    for (int mode = 0; mode < 7; ++mode) {
        auto click = edge();
        if (mode == 0) { ++click.details_publication; }
        if (mode == 1) { ++click.inventory_publication; }
        if (mode == 2) { ++click.page; }
        if (mode == 3) { ++click.selection; }
        if (mode == 4) { click.item = ObjectHandle{ObjectID{701}, ObjectType::item, 1}; }
        if (mode == 5) { click.owner = other; }
        if (mode == 6) { click.tab_id = "another tab"; }
        widget.inventory_navigation = click;
        tick();
        EXPECT_FALSE(widget.inventory_navigation);
        EXPECT_TRUE(composition.parents.empty()) << mode;
        EXPECT_EQ(widget.object_details.object, owner) << mode;
        EXPECT_EQ(widget.inventory_view.creature_inventory.text, "Retained grid data") << mode;
        EXPECT_EQ(composition.inventory.phase, BrowserInventoryPhase::installed);
        EXPECT_EQ(opens.size(), 1u);
    }
}

TEST_F(ClientBrowserItemNavigation, BackWhileReceivingRetiresTheChildAndRestoresTheParent)
{
    ASSERT_NO_FATAL_FAILURE(grid_ready());
    widget.inventory_navigation = edge();
    tick();
    ASSERT_EQ(demand.phase, Phase::loading);
    const auto child_request = demand.request;
    ASSERT_NE(child_request, 0u);
    widget.inventory_navigation = edge(true);
    ASSERT_NO_FATAL_FAILURE(root_ready());
    EXPECT_EQ(widget.object_details.object, owner);
    EXPECT_EQ(widget.inventory_view.creature_inventory_selection, 23);
    EXPECT_TRUE(composition.parents.empty());
    EXPECT_TRUE(std::ranges::any_of(closed, [&](const auto& close) { return close.request == child_request; }));
}

TEST_F(ClientBrowserItemNavigation, RejectedDetailsKeepBackAvailableWithoutRetry)
{
    ASSERT_NO_FATAL_FAILURE(grid_ready());
    widget.inventory_navigation = edge();
    tick();
    ASSERT_EQ(demand.phase, Phase::loading);
    ASSERT_EQ(drain().size(), 1u);
    ViewInterestMessage rejected{ViewInterestOp::rejected, {ViewKind::information_records, {7, 0, 0}}, demand.request, area};
    rejected.status = ViewInterestStatus::denied;
    rejected.propset_generation = 2;
    rejected.manifest_subscription = 2;
    rejected.catalogue_generation = 77;
    ASSERT_NO_FATAL_FAILURE(receive(rejected));
    tick();
    ASSERT_EQ(demand.phase, Phase::failed);
    EXPECT_EQ(widget.object_details.status, ObjectDetailsStatus::invalid_data);
    ASSERT_EQ(widget.inventory_item_parents.size(), 1u);
    EXPECT_EQ(widget.inventory_item_parents[0].object, owner);
    const auto sequence = session.sequence;
    tick();
    EXPECT_EQ(session.sequence, sequence);
    widget.inventory_navigation = edge(true);
    ASSERT_NO_FATAL_FAILURE(root_ready());
    EXPECT_EQ(widget.object_details.object, owner);
    EXPECT_EQ(widget.inventory_view.creature_inventory_selection, 23);
    EXPECT_TRUE(composition.parents.empty());
}

TEST_F(ClientBrowserItemNavigation, PageInvalidationClearsChildWithoutAutomaticRetry)
{
    ASSERT_NO_FATAL_FAILURE(grid_ready());
    page_icon(false);
    ASSERT_NO_FATAL_FAILURE(open_item());
    ASSERT_FALSE(widget.item_preview.icon.empty());
    views.rows[14].phase = BrowserViewPhase::invalid;
    EXPECT_TRUE(tick());
    EXPECT_EQ(demand.phase, Phase::failed);
    EXPECT_EQ(composition.parents.back().inventory.phase, BrowserInventoryPhase::failed);
    EXPECT_EQ(widget.object_details.status, ObjectDetailsStatus::invalid_data);
    EXPECT_TRUE(widget.item_preview.icon.empty());
    EXPECT_FALSE(widget.item_preview.external);
    EXPECT_FALSE(composition.diagnostic.empty());
    const auto sequence = session.sequence;
    for (int i = 0; i < 30; ++i) {
        tick();
    }
    EXPECT_EQ(session.sequence, sequence);
}

TEST_F(ClientBrowserItemNavigation, SelectionAndTabReplacementReleaseTheRetainedPage)
{
    for (const bool leave : {false, true}) {
        ASSERT_NO_FATAL_FAILURE(grid_ready());
        page_icon(false);
        ASSERT_NO_FATAL_FAILURE(open_item());
        ASSERT_FALSE(widget.item_preview.icon.empty());
        if (leave) {
            workspace.open_tab("home", "Home", WorkspaceTabKind::home);
        } else {
            selected = other;
        }
        tick();
        pump();
        EXPECT_TRUE(composition.parents.empty());
        EXPECT_EQ(composition.inventory.phase, BrowserInventoryPhase::idle);
        EXPECT_TRUE(widget.inventory_item_parents.empty());
        EXPECT_TRUE(widget.item_preview.icon.empty());
        EXPECT_TRUE(std::ranges::any_of(closed, [&](const auto& close) { return close.request == page_request; }));
        if (!leave) {
            selected = owner;
            root_ready();
        }
    }
}
TEST_F(ClientBrowserItemNavigation, VariablesUseNestedItemAndBackClosesThemWithoutClosingParent)
{
    ASSERT_NO_FATAL_FAILURE(grid_ready(true));
    ASSERT_NO_FATAL_FAILURE(open_item());
    widget.object_workbench_surface = ObjectWorkbenchSurface::variables;
    for (int i = 0; i < 100 && composition.variables.phase != BrowserVariablesPhase::installed; ++i) {
        tick();
        pump();
    }
    ASSERT_EQ(composition.variables.phase, BrowserVariablesPhase::installed) << composition.diagnostic;
    EXPECT_EQ(opens.back().key.kind, ViewKind::variables);
    ASSERT_EQ(opens.back().variables.size(), 1u);
    EXPECT_EQ(opens.back().variables[0].owner, nested);
    EXPECT_EQ(widget.object_variables.object, nested);
    EXPECT_EQ(widget.object_variables.status, ObjectVariableSnapshotStatus::ready);
    EXPECT_EQ(viewport.active_object(), owner);
    const auto child_request = composition.variables.request;
    widget.inventory_navigation = edge(true);
    ASSERT_NO_FATAL_FAILURE(root_ready());
    EXPECT_EQ(composition.variables.phase, BrowserVariablesPhase::idle);
    EXPECT_EQ(widget.object_details.object, owner);
    EXPECT_EQ(widget.object_workbench_surface, ObjectWorkbenchSurface::inventory);
    EXPECT_TRUE(std::ranges::any_of(closed, [&](const auto& close) { return close.request == child_request; }));
    EXPECT_TRUE(std::ranges::none_of(closed, [&](const auto& close) { return close.request == page_request; }));
}

TEST_F(ClientBrowserItemNavigation, AppearanceUsesNestedItemAndSwitchingOrBackRetiresOnlyChildRecords)
{
    using T = smalls::DataValueType;
    const auto column = [](std::string name, T type) {
        const std::string label = type == T::integer ? "int" : type == T::boolean ? "bool"
                                                                                  : "string";
        return smalls::RecordColumn{std::move(name), label, label, type};
    };
    auto& manifest = std::get<PropsetManifestView>(views.rows[12].snapshot).manifest;
    manifest.views.push_back({"visual_parts", {}, 0, {3, "another.Piece", {column("part", T::integer), column("caption", T::string), column("value", T::integer), column("description", T::string), column("tinted", T::boolean), column("split", T::boolean), column("reset", T::integer)}, {}}});
    manifest.views.push_back({"visual_tints", {}, 0, {3, "another.Paint", {column("part", T::integer), column("channel", T::integer), column("caption", T::string), column("value", T::integer), column("stored", T::integer), column("palette", T::integer), column("inherited", T::boolean)}, {}}});
    ui.appearances = {{WorkbenchAppearanceRole::item_parts, "visual_parts", {"part", "caption", "value", "description", "tinted", "split", "reset"}, {}, {}},
        {WorkbenchAppearanceRole::item_colors, "visual_tints", {"part", "channel", "caption", "value", "stored", "palette", "inherited"}, {}, {}}};
    ASSERT_NO_FATAL_FAILURE(grid_ready(true));
    ASSERT_NO_FATAL_FAILURE(open_item());
    for (const bool back : {false, true}) {
        widget.object_workbench_surface = ObjectWorkbenchSurface::appearance;
        for (int i = 0; i < 100 && composition.appearances.phase != BrowserAppearancesPhase::installed; ++i) {
            tick();
            pump();
        }
        ASSERT_EQ(composition.appearances.phase, BrowserAppearancesPhase::installed) << composition.diagnostic;
        EXPECT_EQ(opens.back().records[0].owner, nested);
        ASSERT_TRUE(widget.appearance_view.received);
        ASSERT_EQ(widget.appearance_view.received->item_parts.size(), 1u);
        EXPECT_EQ(widget.appearance_view.received->item_parts[0].value, 9);
        EXPECT_EQ(viewport.active_object(), owner);
        const auto child = composition.appearances.request;
        if (back) {
            widget.inventory_navigation = edge(true);
        } else {
            widget.object_workbench_surface = ObjectWorkbenchSurface::details;
        }
        ASSERT_NO_FATAL_FAILURE(root_ready());
        EXPECT_EQ(composition.appearances.phase, BrowserAppearancesPhase::idle);
        EXPECT_FALSE(widget.appearance_view.received);
        EXPECT_TRUE(std::ranges::any_of(closed, [&](const auto& close) { return close.request == child; }));
        EXPECT_TRUE(std::ranges::none_of(closed, [&](const auto& close) { return close.request == page_request; }));
    }
    EXPECT_EQ(widget.object_details.object, owner);
    EXPECT_EQ(widget.object_workbench_surface, ObjectWorkbenchSurface::inventory);
}

TEST_F(ClientBrowserItemNavigation, PropertiesUseNestedItemAndSwitchingOrBackRetiresOnlyChildLists)
{
    ASSERT_TRUE(lists.create("item.properties.applied", {}));
    ui.lists = {{ObjectWorkbenchSurface::item_properties,
        {ObjectListSurface::item_properties, "item.properties.applied", "No properties.", 65535}}};
    ASSERT_NO_FATAL_FAILURE(grid_ready(true));
    ASSERT_NO_FATAL_FAILURE(open_item());
    for (const bool back : {false, true}) {
        widget.object_workbench_surface = ObjectWorkbenchSurface::item_properties;
        for (int i = 0; i < 100 && composition.lists.phase != BrowserListsPhase::installed; ++i) {
            tick();
            pump();
        }
        ASSERT_EQ(composition.lists.phase, BrowserListsPhase::installed) << composition.diagnostic;
        EXPECT_EQ(opens.back().lists[0].owner, nested);
        ASSERT_EQ(lists.window("item.properties.applied", 200, 0)->items.size(), 1u);
        EXPECT_EQ(viewport.active_object(), owner);
        const auto child = composition.lists.request;
        if (back) {
            widget.inventory_navigation = edge(true);
        } else {
            widget.object_workbench_surface = ObjectWorkbenchSurface::details;
        }
        ASSERT_NO_FATAL_FAILURE(root_ready());
        EXPECT_EQ(composition.lists.phase, BrowserListsPhase::idle);
        EXPECT_FALSE(lists.externally_owned("item.properties.applied"));
        EXPECT_TRUE(std::ranges::any_of(closed, [&](const auto& close) { return close.request == child; }));
        EXPECT_TRUE(std::ranges::none_of(closed, [&](const auto& close) { return close.request == page_request; }));
    }
    EXPECT_EQ(widget.object_details.object, owner);
    EXPECT_EQ(widget.object_workbench_surface, ObjectWorkbenchSurface::inventory);
}

class ClientNestedGridNavigation : public ClientBrowserItemNavigation {
protected:
    void on_applied() override
    {
        if (demand.phase != Phase::suspended) {
            ClientBrowserItemNavigation::on_applied();
            return;
        }
        // Ancestor inventory requests complete while the selected Details stay suspended.
        EXPECT_NE(applied.back().key.kind, ViewKind::information_records);
        EXPECT_EQ(widget.object_details.status, ObjectDetailsStatus::ready);
        EXPECT_EQ(widget.object_details.object, demand.object);
        EXPECT_EQ(widget.object_details_publication, demand.publication);
    }
    BrowserSession storage;
    const ObjectHandle inner{ObjectID{900010}, ObjectType::item, 2};
    const ObjectHandle leaf{ObjectID{900011}, ObjectType::item, 3};
    void SetUp() override
    {
        ClientBrowserItemNavigation::SetUp();
        ASSERT_TRUE(start_browser_session(storage, std::filesystem::temp_directory_path() / "rollnw-nested-grid-navigation", error)) << error;
        session.directory = storage.directory;
        session.resources_path = storage.resources_path;
        session.published = {0};
        presentation.session_directory = session.directory;
        std::ofstream module{session.resources_path / "module.ifo.json"};
        module << "{}";
        module.close();
        ASSERT_TRUE(module);
        kernel::resman().unfreeze();
        ASSERT_TRUE(kernel::resman().load_module(session.resources_path));
        kernel::resman().build_registry();
        ui.information.push_back({ObjectWorkbenchSurface::inventory, "contents"});
        auto& manifest = std::get<PropsetManifestView>(views.rows[12].snapshot).manifest;
        manifest.views.insert(manifest.views.begin(), {"contents", {}, 2});
        ASSERT_TRUE(validate_propset_manifests({&manifest, 1}, error)) << error;
        for (const auto& pair : {std::pair{nested, inner}, std::pair{inner, leaf}}) {
            WorkspaceInventoryPage page{.world = 7, .selection = {pair.first, 0}, .page_count = 2, .row_count = 2, .column_count = 2};
            page.items.push_back({pair.second, 17, 0, 0, 1, 1});
            grid_pages.push_back(page);
            page.selection.page = 1;
            page.items.clear();
            grid_pages.push_back(page);
        }
        grid_pages.push_back({.world = 7, .selection = {leaf, 0}});
    }
    void TearDown() override
    {
        viewport.clear();
        kernel::resman().unload_module();
        close_browser_session(storage);
        ClientBrowserItemNavigation::TearDown();
    }
    void grid_ready()
    {
        widget.object_workbench_surface = ObjectWorkbenchSurface::inventory;
        for (size_t i = 0; i < 100; ++i) {
            tick();
            pump();
            ASSERT_FALSE(composition.reset_required) << composition.diagnostic;
            ASSERT_NE(composition.inventory.phase, BrowserInventoryPhase::failed) << composition.inventory.diagnostic;
            if (composition.inventory.phase == BrowserInventoryPhase::installed) { return; }
        }
        FAIL() << "Nested grid did not install: " << composition.diagnostic;
    }
    void descend(ObjectHandle item)
    {
        widget.inventory_view.creature_inventory_selection = 17;
        auto click = edge();
        click.item = item;
        widget.inventory_navigation = click;
        root_ready();
        ASSERT_EQ(widget.object_details.object, item);
    }
};

TEST_F(ClientNestedGridNavigation, TwoContainersAcquireOwnPagesAndBackRestoresAllParentsWithoutRefetch)
{
    ASSERT_NO_FATAL_FAILURE(ClientBrowserItemNavigation::grid_ready());
    page_icon(false);
    const auto* cache = &widget.inventory_view.item_icon_cache;
    const auto count = kernel::objects().object_count();
    ASSERT_NO_FATAL_FAILURE(open_item());
    ASSERT_NO_FATAL_FAILURE(grid_ready());
    EXPECT_EQ(composition.inventory.object, nested);
    EXPECT_EQ(composition.inventory.inventory_request, page_request);
    const auto bag_page = composition.inventory.page_request;
    ASSERT_NO_FATAL_FAILURE(descend(inner));
    ASSERT_NO_FATAL_FAILURE(grid_ready());
    EXPECT_EQ(composition.inventory.object, inner);
    EXPECT_EQ(composition.inventory.inventory_request, bag_page);
    const auto inner_page = composition.inventory.page_request;
    ASSERT_NO_FATAL_FAILURE(descend(leaf));
    ASSERT_EQ(composition.parents.size(), 3u);
    ASSERT_NO_FATAL_FAILURE(grid_ready());
    EXPECT_EQ(widget.inventory_view.creature_inventory.page_count, 0);
    EXPECT_EQ(widget.inventory_view.creature_inventory.object, leaf);
    const auto pages = std::ranges::count(opens, ViewKind::inventory_pages, [](const auto& row) { return row.key.kind; });
    for (const auto object : {inner, nested, owner}) {
        widget.inventory_navigation = edge(true);
        ASSERT_NO_FATAL_FAILURE(root_ready());
        EXPECT_EQ(widget.object_details.object, object);
        EXPECT_EQ(widget.object_workbench_surface, ObjectWorkbenchSurface::inventory);
        EXPECT_EQ(widget.inventory_view.creature_inventory.object, object);
        EXPECT_EQ(widget.inventory_view.creature_inventory_selection, object == owner ? 23 : 17);
        EXPECT_EQ(viewport.active_object(), owner);
        EXPECT_EQ(&widget.inventory_view.item_icon_cache, cache);
        EXPECT_EQ(std::ranges::count(opens, ViewKind::inventory_pages, [](const auto& row) { return row.key.kind; }), pages);
    }
    EXPECT_TRUE(composition.parents.empty());
    EXPECT_TRUE(std::ranges::any_of(closed, [&](const auto& close) { return close.request == inner_page; }));
    EXPECT_TRUE(std::ranges::any_of(closed, [&](const auto& close) { return close.request == bag_page; }));
    EXPECT_TRUE(std::ranges::none_of(closed, [&](const auto& close) { return close.request == page_request; }));
    EXPECT_EQ(kernel::objects().object_count(), count);
    EXPECT_FALSE(workspace.active_tab()->dirty);
    EXPECT_EQ(workspace.undo_count(), 0u);
}

TEST_F(ClientNestedGridNavigation, RefreshReacquiresNestedPagesAndRebuildsBackNavigation)
{
    ASSERT_NO_FATAL_FAILURE(ClientBrowserItemNavigation::grid_ready());
    auto root_page = std::get<InventoryPageSnapshot>(views.rows[14].snapshot).pages[0];
    grid_pages.push_back(root_page);
    root_page.selection.page = 0;
    root_page.items.clear();
    grid_pages.push_back(root_page);
    ASSERT_NO_FATAL_FAILURE(open_item());
    ASSERT_NO_FATAL_FAILURE(grid_ready());
    ASSERT_NO_FATAL_FAILURE(descend(inner));
    ASSERT_NO_FATAL_FAILURE(grid_ready());
    widget.inventory_view.creature_inventory_selection = 17;
    auto restore = capture_browser_workbench_restore(composition, widget, workspace);
    ASSERT_TRUE(restore);
    ASSERT_EQ(restore->count, 2u);
    const auto old_page = composition.inventory.page_request;
    const auto count = kernel::objects().object_count();
    ASSERT_TRUE(cancel_browser_workbench(session, views, viewport, presentation,
        widget, workspace, bridge, lists, ++now, composition, error))
        << error;
    pump();
    for (size_t i = 0; i < 300 && restore; ++i) {
        advance_browser_workbench_restore(restore, composition, widget, workspace);
        tick();
        pump();
        ASSERT_FALSE(composition.reset_required) << composition.diagnostic;
        ASSERT_TRUE(composition.diagnostic.empty()) << composition.diagnostic;
    }
    ASSERT_FALSE(restore);
    ASSERT_EQ(widget.object_details.object, inner);
    ASSERT_EQ(composition.parents.size(), 2u);
    EXPECT_EQ(widget.object_workbench_surface, ObjectWorkbenchSurface::inventory);
    EXPECT_EQ(widget.inventory_view.creature_inventory_selection, 17);
    EXPECT_NE(composition.inventory.page_request, old_page);
    for (const auto object : {nested, owner}) {
        widget.inventory_navigation = edge(true);
        ASSERT_NO_FATAL_FAILURE(root_ready());
        EXPECT_EQ(widget.object_details.object, object);
        EXPECT_EQ(widget.object_workbench_surface, ObjectWorkbenchSurface::inventory);
        EXPECT_EQ(widget.inventory_view.creature_inventory.object, object);
        EXPECT_EQ(widget.inventory_view.creature_inventory_selection, object == owner ? 23 : 17);
    }
    EXPECT_TRUE(composition.parents.empty());
    EXPECT_EQ(kernel::objects().object_count(), count);
    EXPECT_EQ(workspace.undo_count(), 0u);
}

TEST_F(ClientNestedGridNavigation, RefreshReacquiresParentsWithoutPublishingTheirDetails)
{
    ASSERT_NO_FATAL_FAILURE(ClientBrowserItemNavigation::grid_ready());
    grid_pages.push_back(std::get<InventoryPageSnapshot>(views.rows[14].snapshot).pages[0]);
    ASSERT_NO_FATAL_FAILURE(open_item());
    ASSERT_NO_FATAL_FAILURE(grid_ready());
    ASSERT_NO_FATAL_FAILURE(descend(inner));
    ASSERT_NO_FATAL_FAILURE(grid_ready());
    widget.inventory_view.creature_inventory_selection = 17;
    auto restore = capture_browser_workbench_restore(composition, widget, workspace);
    ASSERT_TRUE(restore);
    ASSERT_EQ(restore->count, 2);
    const auto text = widget.object_details.text;
    const auto title = widget.object_title;
    const auto first_open = opens.size();
    ASSERT_TRUE(cancel_browser_workbench(session, views, viewport, presentation,
        widget, workspace, bridge, lists, ++now, composition, error, nullptr, true))
        << error;
    ASSERT_EQ(demand.phase, Phase::suspended);
    pump();
    for (size_t i = 0; i < 500 && restore; ++i) {
        advance_browser_workbench_restore(restore, composition, widget, workspace);
        tick(restore ? &*restore : nullptr);
        pump();
        ASSERT_FALSE(composition.reset_required) << composition.diagnostic;
        ASSERT_TRUE(composition.diagnostic.empty()) << composition.diagnostic;
        EXPECT_EQ(widget.object_details.object, inner);
        EXPECT_EQ(widget.object_details.text, text);
        EXPECT_EQ(widget.object_title, title);
        EXPECT_EQ(widget.object_details.status, ObjectDetailsStatus::ready);
    }
    ASSERT_FALSE(restore);
    ASSERT_EQ(demand.phase, Phase::installed);
    ASSERT_EQ(composition.parents.size(), 2);
    EXPECT_EQ(widget.inventory_view.creature_inventory_selection, 17);
    for (size_t i = first_open; i < opens.size(); ++i) {
        if (opens[i].key.kind != ViewKind::information_records) { continue; }
        for (const auto& record : opens[i].records) {
            EXPECT_EQ(record.owner, inner);
        }
    }
    for (const auto& parent : composition.parents) {
        EXPECT_TRUE(parent.widget.item_icon_cache.textures.empty());
    }
    for (const auto object : {nested, owner}) {
        widget.inventory_navigation = edge(true);
        ASSERT_NO_FATAL_FAILURE(root_ready());
        EXPECT_EQ(widget.object_details.object, object);
        EXPECT_EQ(widget.inventory_view.creature_inventory.object, object);
    }
}

TEST_F(ClientNestedGridNavigation, RepeatedRefreshKeepsIntentThroughParentAndDetailsAcquisition)
{
    ASSERT_NO_FATAL_FAILURE(ClientBrowserItemNavigation::grid_ready());
    grid_pages.push_back(std::get<InventoryPageSnapshot>(views.rows[14].snapshot).pages[0]);
    ASSERT_NO_FATAL_FAILURE(open_item());
    ASSERT_NO_FATAL_FAILURE(grid_ready());
    ASSERT_NO_FATAL_FAILURE(descend(inner));
    ASSERT_NO_FATAL_FAILURE(grid_ready());
    widget.inventory_view.creature_inventory_selection = 17;
    auto restore = capture_browser_workbench_restore(composition, widget, workspace);
    ASSERT_TRUE(restore);
    const auto text = widget.object_details.text;
    ASSERT_TRUE(cancel_browser_workbench(session, views, viewport, presentation,
        widget, workspace, bridge, lists, ++now, composition, error, nullptr, true))
        << error;
    for (const bool wait_for_details : {false, true}) {
        pump();
        for (size_t i = 0; i < 400; ++i) {
            tick(&*restore);
            pump();
            ASSERT_TRUE(composition.diagnostic.empty()) << composition.diagnostic;
            if (wait_for_details ? demand.phase == Phase::loading : !composition.parents.empty()) { break; }
        }
        ASSERT_EQ(demand.phase, wait_for_details ? Phase::loading : Phase::suspended);
        auto repeated = capture_browser_workbench_restore(composition, widget, workspace, &*restore);
        ASSERT_TRUE(repeated);
        EXPECT_EQ(repeated->count, 2u);
        EXPECT_EQ(repeated->owner, inner);
        EXPECT_EQ(repeated->selected, leaf);
        EXPECT_EQ(repeated->next, 0u);
        EXPECT_FALSE(repeated->reacquiring);
        widget.object_workbench_surface = ObjectWorkbenchSurface::variables;
        EXPECT_FALSE(capture_browser_workbench_restore(composition, widget, workspace, &*restore));
        widget.object_workbench_surface = ObjectWorkbenchSurface::inventory;
        auto stale = *restore;
        ++stale.source.service_generation;
        EXPECT_FALSE(capture_browser_workbench_restore(composition, widget, workspace, &stale));
        ASSERT_TRUE(cancel_browser_workbench(session, views, viewport, presentation,
            widget, workspace, bridge, lists, ++now, composition, error, nullptr, true))
            << error;
        restore = std::move(repeated);
        EXPECT_EQ(widget.object_details.text, text);
        EXPECT_EQ(widget.object_details.object, inner);
    }
    pump();
    for (size_t i = 0; i < 500 && restore; ++i) {
        advance_browser_workbench_restore(restore, composition, widget, workspace);
        tick(restore ? &*restore : nullptr);
        pump();
        ASSERT_TRUE(composition.diagnostic.empty()) << composition.diagnostic;
        EXPECT_EQ(widget.object_details.object, inner);
        EXPECT_EQ(widget.object_details.text, text);
    }
    ASSERT_FALSE(restore);
    EXPECT_EQ(demand.phase, Phase::installed);
    EXPECT_EQ(composition.parents.size(), 2u);
    EXPECT_EQ(widget.inventory_view.creature_inventory_selection, 17);
}

TEST_F(ClientNestedGridNavigation, RefreshRetainsItemSceneThroughParentAndDetailsAcquisition)
{
    ASSERT_NO_FATAL_FAILURE(ClientBrowserItemNavigation::grid_ready());
    grid_pages.push_back(std::get<InventoryPageSnapshot>(views.rows[14].snapshot).pages[0]);
    ASSERT_NO_FATAL_FAILURE(open_item());
    ASSERT_NO_FATAL_FAILURE(grid_ready());
    render::viewer::ViewerSession item_viewer{viewport.render_resources()};
    auto scene = std::make_unique<render::viewer::PreviewScene>();
    scene->external_object_identities = true;
    scene->owns_root_object = false;
    scene->active_object = nested;
    ASSERT_TRUE(item_viewer.install_prepared_object(scene, "retained Item"));
    const auto generation = item_viewer.scene_generation();
    composition.items.phase = BrowserItemPreviewsPhase::installed;
    composition.items.selection = demand.selection;
    composition.items.item = nested;
    composition.items.installed_scene = generation;
    widget.item_preview.received_scene = generation;
    auto restore = capture_browser_workbench_restore(composition, widget, workspace);
    ASSERT_TRUE(restore);
    ASSERT_TRUE(cancel_browser_workbench(session, views, viewport, presentation,
        widget, workspace, bridge, lists, ++now, composition, error, &item_viewer, true))
        << error;
    ASSERT_EQ(composition.items.phase, BrowserItemPreviewsPhase::suspended);
    for (size_t i = 0; i < 300 && demand.phase == Phase::suspended; ++i) {
        tick(&*restore, &item_viewer);
        EXPECT_EQ(item_viewer.scene_generation(), generation);
        EXPECT_EQ(widget.item_preview.received_scene, generation);
        ASSERT_TRUE(composition.diagnostic.empty()) << composition.diagnostic;
        pump();
    }
    ASSERT_EQ(demand.phase, Phase::loading);
    EXPECT_EQ(composition.items.phase, BrowserItemPreviewsPhase::suspended);
    ASSERT_TRUE(item_viewer.scene());
    ASSERT_TRUE(cancel_browser_workbench(session, views, viewport, presentation,
        widget, workspace, bridge, lists, ++now, composition, error, &item_viewer))
        << error;
    EXPECT_FALSE(item_viewer.scene());
    EXPECT_EQ(widget.item_preview.received_scene, 0u);
}

TEST_F(ClientNestedGridNavigation, RefreshRejectsRemovedMembershipAndReleasesSuspendedDisplay)
{
    ASSERT_NO_FATAL_FAILURE(ClientBrowserItemNavigation::grid_ready());
    grid_pages.push_back(std::get<InventoryPageSnapshot>(views.rows[14].snapshot).pages[0]);
    ASSERT_NO_FATAL_FAILURE(open_item());
    ASSERT_NO_FATAL_FAILURE(grid_ready());
    auto restore = capture_browser_workbench_restore(composition, widget, workspace);
    ASSERT_TRUE(restore);
    ASSERT_TRUE(cancel_browser_workbench(session, views, viewport, presentation,
        widget, workspace, bridge, lists, ++now, composition, error, nullptr, true))
        << error;
    for (auto& page : grid_pages) {
        if (page.selection.owner == owner) { page.items.clear(); }
    }
    pump();
    for (size_t i = 0; i < 300 && composition.diagnostic.empty(); ++i) {
        tick(&*restore);
        pump();
    }
    EXPECT_FALSE(composition.diagnostic.empty());
    EXPECT_FALSE(composition.reset_required);
    EXPECT_FALSE(widget.object_details.external);
    EXPECT_TRUE(composition.parents.empty());
    EXPECT_EQ(demand.phase, Phase::idle);
}

TEST_F(ClientNestedGridNavigation, AbandonedRefreshLeavesSuspensionAndClosesPartialParents)
{
    ASSERT_NO_FATAL_FAILURE(ClientBrowserItemNavigation::grid_ready());
    grid_pages.push_back(std::get<InventoryPageSnapshot>(views.rows[14].snapshot).pages[0]);
    ASSERT_NO_FATAL_FAILURE(open_item());
    ASSERT_NO_FATAL_FAILURE(grid_ready());
    auto restore = capture_browser_workbench_restore(composition, widget, workspace);
    ASSERT_TRUE(restore);
    ASSERT_TRUE(cancel_browser_workbench(session, views, viewport, presentation,
        widget, workspace, bridge, lists, ++now, composition, error, nullptr, true))
        << error;
    pump();
    tick(&*restore);
    ASSERT_TRUE(restore->reacquiring);
    ASSERT_EQ(demand.phase, Phase::suspended);
    restore.reset();
    tick();
    EXPECT_NE(demand.phase, Phase::suspended);
    EXPECT_TRUE(composition.parents.empty());
    EXPECT_EQ(widget.object_details.object, owner);
    ASSERT_NO_FATAL_FAILURE(root_ready());
}

TEST_F(ClientNestedGridNavigation, NestedPageButtonsAndVariablesUseSelectedItemAndKeepAncestor)
{
    ASSERT_NO_FATAL_FAILURE(ClientBrowserItemNavigation::grid_ready());
    ASSERT_NO_FATAL_FAILURE(open_item());
    ASSERT_NO_FATAL_FAILURE(grid_ready());
    const auto first = composition.inventory.page_request;
    widget.inventory_view.creature_inventory_page = 1;
    ASSERT_NO_FATAL_FAILURE(grid_ready());
    EXPECT_EQ(composition.inventory.object, nested);
    EXPECT_NE(composition.inventory.page_request, first);
    EXPECT_TRUE(widget.inventory_view.creature_inventory.inventory.empty());
    EXPECT_EQ(widget.inventory_view.creature_inventory_page, 1);
    EXPECT_TRUE(std::ranges::none_of(closed, [&](const auto& close) { return close.request == page_request; }));
    widget.inventory_view.creature_inventory_page = 0;
    ASSERT_NO_FATAL_FAILURE(grid_ready());
    ASSERT_NO_FATAL_FAILURE(descend(inner));
    const auto retained = composition.parents.back().inventory.page_request;
    widget.object_workbench_surface = ObjectWorkbenchSurface::variables;
    for (int i = 0; i < 100 && composition.variables.phase != BrowserVariablesPhase::installed; ++i) {
        tick();
        pump();
    }
    ASSERT_EQ(composition.variables.phase, BrowserVariablesPhase::installed) << composition.diagnostic;
    EXPECT_EQ(composition.variables.owner, inner);
    EXPECT_EQ(composition.variables.inventory_request, retained);
    widget.inventory_navigation = edge(true);
    ASSERT_NO_FATAL_FAILURE(root_ready());
    EXPECT_EQ(widget.object_details.object, nested);
    EXPECT_EQ(widget.inventory_view.creature_inventory_selection, 17);
    EXPECT_TRUE(std::ranges::none_of(closed, [&](const auto& close) { return close.request == retained; }));
}

TEST_F(ClientNestedGridNavigation, ChildPagePublicationRetainsParentIconPixelsAcrossResourceGenerations)
{
    ASSERT_NO_FATAL_FAILURE(ClientBrowserItemNavigation::grid_ready());
    page_icon(false);
    const auto source = widget.inventory_view.item_icon_cache.textures[0].source;
    const auto* pixels = widget.inventory_view.item_icon_cache.textures[0].rgba.data();
    ASSERT_NO_FATAL_FAILURE(open_item());
    ASSERT_NO_FATAL_FAILURE(grid_ready());
    widget.item_preview.received_scene = 42;
    widget.item_preview.armor = true;
    widget.item_preview.gender = 1;
    const auto check_pixels = [&] {
        const auto* texture = find_generated_texture(widget.inventory_view.item_icon_cache.textures, source);
        EXPECT_NE(texture, nullptr);
        if (texture) { EXPECT_EQ(texture->rgba.data(), pixels); }
    };
    check_pixels();
    kernel::resman().unfreeze();
    kernel::resman().build_registry();
    widget.inventory_view.creature_inventory_page = 1;
    ASSERT_NO_FATAL_FAILURE(grid_ready());
    check_pixels();
    widget.inventory_view.creature_inventory_page = 0;
    ASSERT_NO_FATAL_FAILURE(grid_ready());
    tick();
    check_pixels();
    EXPECT_EQ(widget.item_preview.received_scene, 42u);
    EXPECT_EQ(widget.item_preview.gender, 1);
    widget.inventory_navigation = edge(true);
    ASSERT_NO_FATAL_FAILURE(root_ready());
    check_pixels();
    EXPECT_EQ(widget.inventory_view.creature_inventory.text_view(widget.inventory_view.creature_inventory.inventory[0].icon_source), source);
    EXPECT_TRUE(widget.inventory_view.item_icon_cache.retained_sources.empty());
}

TEST_F(ClientNestedGridNavigation, InvalidAncestorDoesNotReopenOrLeaveNestedConsumersOnTabClose)
{
    ASSERT_NO_FATAL_FAILURE(ClientBrowserItemNavigation::grid_ready());
    ASSERT_NO_FATAL_FAILURE(open_item());
    ASSERT_NO_FATAL_FAILURE(grid_ready());
    ASSERT_NO_FATAL_FAILURE(descend(inner));
    const auto sequence = session.sequence;
    views.rows[14].phase = BrowserViewPhase::invalid;
    tick();
    EXPECT_EQ(demand.phase, Phase::failed);
    EXPECT_TRUE(std::ranges::all_of(composition.parents, [](const auto& row) { return row.inventory.phase == BrowserInventoryPhase::failed; }));
    for (int i = 0; i < 5; ++i) {
        tick();
        pump();
    }
    EXPECT_EQ(session.sequence, sequence);
    workspace.open_tab("home", "Home", WorkspaceTabKind::home);
    tick();
    pump();
    EXPECT_TRUE(composition.parents.empty());
    EXPECT_EQ(composition.inventory.phase, BrowserInventoryPhase::idle);
    EXPECT_FALSE(composition.reset_required) << composition.diagnostic;
}

TEST_F(ClientNestedGridNavigation, DepthLimitPreservesCurrentGridAndBackRemainsAvailable)
{
    ASSERT_NO_FATAL_FAILURE(ClientBrowserItemNavigation::grid_ready());
    ASSERT_NO_FATAL_FAILURE(open_item());
    grid_pages.clear();
    ObjectHandle container = nested;
    for (uint32_t i = 0; i < 12; ++i) {
        const ObjectHandle child{ObjectID{910000 + i}, ObjectType::item, 1};
        grid_pages.push_back({.world = 7, .selection = {container, 0}, .page_count = 1, .row_count = 1, .column_count = 1, .items = {{child, 17, 0, 0, 1, 1}}});
        container = child;
    }
    for (size_t i = 0; i < 11; ++i) {
        ASSERT_NO_FATAL_FAILURE(grid_ready());
        ASSERT_NO_FATAL_FAILURE(descend(grid_pages[i].items[0].item));
    }
    ASSERT_NO_FATAL_FAILURE(grid_ready());
    ASSERT_EQ(composition.parents.size(), 12u);
    const auto selected_item = widget.object_details.object;
    const auto sequence = session.sequence;
    widget.inventory_view.creature_inventory_selection = 17;
    auto click = edge();
    click.item = grid_pages.back().items[0].item;
    widget.inventory_navigation = click;
    EXPECT_TRUE(tick());
    EXPECT_EQ(session.sequence, sequence);
    EXPECT_EQ(widget.object_details.object, selected_item);
    EXPECT_EQ(composition.inventory.phase, BrowserInventoryPhase::installed);
    EXPECT_FALSE(composition.diagnostic.empty());
    while (!composition.parents.empty()) {
        widget.inventory_navigation = edge(true);
        ASSERT_NO_FATAL_FAILURE(root_ready());
    }
    EXPECT_EQ(widget.object_details.object, owner);
    EXPECT_EQ(widget.inventory_view.creature_inventory_selection, 23);
}

TEST_F(ClientNestedGridNavigation, BackAfterAncestorLossKeepsHeaderAndReturnsToPlacedOwner)
{
    ASSERT_NO_FATAL_FAILURE(ClientBrowserItemNavigation::grid_ready());
    grid_pages.push_back(std::get<InventoryPageSnapshot>(views.rows[14].snapshot).pages[0]);
    ASSERT_NO_FATAL_FAILURE(open_item());
    ASSERT_NO_FATAL_FAILURE(grid_ready());
    ASSERT_NO_FATAL_FAILURE(descend(inner));
    views.rows[14].phase = BrowserViewPhase::invalid;
    tick();
    pump();
    ASSERT_EQ(demand.phase, Phase::failed);
    EXPECT_TRUE(widget.object_details.external);
    EXPECT_EQ(widget.object_details.status, ObjectDetailsStatus::invalid_data);
    EXPECT_TRUE(widget.object_details.rows.empty());
    ASSERT_EQ(widget.inventory_item_parents.size(), 2u);
    const auto publication = widget.object_details_publication;
    const auto sequence = session.sequence;
    tick();
    pump();
    EXPECT_EQ(widget.object_details_publication, publication);
    EXPECT_EQ(session.sequence, sequence);
    widget.inventory_navigation = edge(true);
    ASSERT_NO_FATAL_FAILURE(root_ready());
    EXPECT_TRUE(composition.parents.empty());
    EXPECT_EQ(widget.object_details.object, owner);
    EXPECT_EQ(viewport.active_object(), owner);
    ASSERT_NO_FATAL_FAILURE(grid_ready());
    EXPECT_EQ(widget.inventory_view.creature_inventory.object, owner);
}

class ClientStoreNavigation : public ClientNestedGridNavigation {
protected:
    void on_applied() override
    {
        if (demand.phase == Phase::idle && !composition.diagnostic.empty()) {
            // The full list is acknowledged before restoration detects that its
            // selected member disappeared and releases the suspended Details.
            EXPECT_EQ(applied.back().key.kind, ViewKind::lists);
            EXPECT_FALSE(widget.object_details.external);
            return;
        }
        ClientNestedGridNavigation::on_applied();
    }
    static constexpr std::string_view list_id = "data.store.inventory";
    void SetUp() override
    {
        owner.type = ObjectType::store;
        selected = owner;
        ClientNestedGridNavigation::SetUp();
        for (uint32_t i = 0; i < 156; ++i) {
            stock.push_back(i == 0 ? nested : ObjectHandle{ObjectID{71000 + i}, ObjectType::item, 3});
        }
        ASSERT_TRUE(lists.create(std::string{list_id}, {}));
        ASSERT_TRUE(lists.create("item.properties.applied", {}));
        ui.lists = {{ObjectWorkbenchSurface::store_inventory,
                        {ObjectListSurface::store_inventory, std::string{list_id}, "Empty stock", 1024}},
            {ObjectWorkbenchSurface::item_properties,
                {ObjectListSurface::item_properties, "item.properties.applied", "No properties", 65535}}};
    }
    void store_ready()
    {
        ASSERT_NO_FATAL_FAILURE(root_ready());
        widget.object_workbench_surface = ObjectWorkbenchSurface::store_inventory;
        for (int i = 0; i < 150; ++i) {
            tick();
            pump();
            ASSERT_FALSE(composition.reset_required) << composition.diagnostic;
            ASSERT_NE(composition.lists.phase, BrowserListsPhase::failed) << composition.lists.diagnostic;
            if (composition.lists.phase == BrowserListsPhase::installed) { return; }
        }
        FAIL() << "Store list did not install";
    }
    InventoryItemNavigationClick store_edge(int index)
    {
        EXPECT_TRUE(lists.push_activate(list_id, index));
        auto click = edge();
        click.item = stock[index];
        click.selection = index;
        click.store_key = std::to_string(click.item.to_ull());
        click.list_generation = lists.generation();
        click.list_publication = lists.publication(list_id);
        return click;
    }
    void displayed(ObjectHandle item)
    {
        for (int i = 0; i < 150; ++i) {
            tick();
            pump();
            ASSERT_FALSE(composition.reset_required) << composition.diagnostic;
            ASSERT_NE(demand.phase, Phase::failed) << demand.diagnostic;
            if (demand.phase == Phase::installed && demand.object == item
                && !demand.request) { return; }
        }
        FAIL() << "Item did not install: " << composition.diagnostic;
    }
    void open_store_item(int index = 0)
    {
        widget.inventory_navigation = store_edge(index);
        ASSERT_NO_FATAL_FAILURE(displayed(stock[index]));
        ASSERT_TRUE(composition.store);
        ASSERT_EQ(widget.inventory_item_parents.size(), 1u);
        EXPECT_EQ(widget.inventory_item_parents[0].object, owner);
        EXPECT_EQ(widget.inventory_item_parents[0].surface, ObjectWorkbenchSurface::store_inventory);
    }
};

TEST_F(ClientStoreNavigation, RefreshReacquiresReorderedStockAndNestedPagesWithoutReplacingDetails)
{
    for (const bool nested_grid : {false, true}) {
        ASSERT_NO_FATAL_FAILURE(store_ready());
        ASSERT_NO_FATAL_FAILURE(open_store_item());
        if (nested_grid) {
            ASSERT_NO_FATAL_FAILURE(grid_ready());
            ASSERT_NO_FATAL_FAILURE(descend(inner));
        }
        const auto selected_item = demand.object;
        const auto text = widget.object_details.text;
        const auto title = widget.object_title;
        auto restore = capture_browser_workbench_restore(composition, widget, workspace);
        ASSERT_TRUE(restore);
        EXPECT_EQ(restore->store_item, nested);
        const auto first_open = opens.size();
        ASSERT_TRUE(cancel_browser_workbench(session, views, viewport, presentation,
            widget, workspace, bridge, lists, ++now, composition, error, nullptr, true))
            << error;
        std::swap(stock[0], stock[100]);
        pump();
        for (size_t i = 0; i < 600 && restore; ++i) {
            advance_browser_workbench_restore(restore, composition, widget, workspace);
            tick(restore ? &*restore : nullptr);
            pump();
            ASSERT_TRUE(composition.diagnostic.empty()) << composition.diagnostic;
            ASSERT_FALSE(composition.reset_required);
            EXPECT_EQ(widget.object_details.object, selected_item);
            EXPECT_EQ(widget.object_details.text, text);
            EXPECT_EQ(widget.object_title, title);
        }
        ASSERT_FALSE(restore);
        ASSERT_EQ(demand.phase, Phase::installed);
        ASSERT_TRUE(composition.store);
        EXPECT_EQ(composition.store->lists.member.item, nested);
        EXPECT_EQ(composition.store->lists.member.selection.index, 100);
        EXPECT_EQ(composition.parents.size(), size_t(nested_grid));
        for (size_t i = first_open; i < opens.size(); ++i) {
            if (opens[i].key.kind != ViewKind::information_records) { continue; }
            for (const auto& record : opens[i].records) {
                EXPECT_EQ(record.owner, selected_item);
            }
        }
        if (nested_grid) {
            widget.inventory_navigation = edge(true);
            ASSERT_NO_FATAL_FAILURE(displayed(nested));
        }
        widget.inventory_navigation = edge(true);
        ASSERT_NO_FATAL_FAILURE(store_ready());
        EXPECT_FALSE(composition.store);
        const auto selected_row = lists.get_selected(list_id);
        ASSERT_TRUE(selected_row);
        EXPECT_EQ(selected_row->index, 100);
        std::swap(stock[0], stock[100]);
        ASSERT_TRUE(cancel_browser_workbench(session, views, viewport, presentation,
            widget, workspace, bridge, lists, ++now, composition, error))
            << error;
        pump();
    }
}

TEST_F(ClientStoreNavigation, RefreshRejectsRemovedStockWithoutOpeningAnotherItem)
{
    ASSERT_NO_FATAL_FAILURE(store_ready());
    ASSERT_NO_FATAL_FAILURE(open_store_item());
    auto restore = capture_browser_workbench_restore(composition, widget, workspace);
    ASSERT_TRUE(restore);
    const auto first_open = opens.size();
    ASSERT_TRUE(cancel_browser_workbench(session, views, viewport, presentation,
        widget, workspace, bridge, lists, ++now, composition, error, nullptr, true))
        << error;
    stock.erase(stock.begin());
    pump();
    for (size_t i = 0; i < 600 && composition.diagnostic.empty(); ++i) {
        tick(&*restore);
        pump();
    }
    EXPECT_FALSE(composition.diagnostic.empty());
    EXPECT_FALSE(composition.reset_required);
    EXPECT_FALSE(composition.store);
    EXPECT_FALSE(widget.object_details.external);
    EXPECT_EQ(demand.phase, Phase::idle);
    for (size_t i = first_open; i < opens.size(); ++i) {
        EXPECT_NE(opens[i].key.kind, ViewKind::information_records);
    }
}

TEST_F(ClientStoreNavigation, SelectedItemTextUsesRetainedStoreMembershipAndBackClearsOnlyChild)
{
    ASSERT_NO_FATAL_FAILURE(store_ready());
    ASSERT_NO_FATAL_FAILURE(open_store_item());
    const auto parent = demand.inventory_request;
    select_text();
    for (int i = 0; i < 100 && (demand.text.phase != Phase::installed || demand.text.request); ++i) {
        tick();
        pump();
    }
    ASSERT_EQ(demand.text.phase, Phase::installed) << widget.locstring_diagnostic;
    ASSERT_TRUE(widget.locstring_received);
    EXPECT_EQ(widget.locstring_received->selection.owner, nested);
    EXPECT_EQ(row(parent).phase, BrowserViewPhase::live);
    EXPECT_TRUE(composition.diagnostic.empty());
    widget.inventory_navigation = edge(true);
    ASSERT_NO_FATAL_FAILURE(root_ready());
    EXPECT_FALSE(widget.locstring_received);
    EXPECT_EQ(widget.object_details.object, owner);
    EXPECT_FALSE(composition.store);
    EXPECT_EQ(workspace.undo_count(), 0u);
}

TEST_F(ClientStoreNavigation, EarlyAndFinalRowsInspectAndBackRetainsPublicationAndSelection)
{
    ASSERT_NO_FATAL_FAILURE(store_ready());
    const auto publication = lists.publication(list_id);
    const auto* rows = lists.window(list_id, 200, 0)->items.data();
    const auto count = kernel::objects().object_count();
    for (const int index : {0, 155}) {
        ASSERT_NO_FATAL_FAILURE(open_store_item(index));
        const auto source = composition.store->lists.request;
        EXPECT_EQ(demand.inventory_request, source);
        EXPECT_EQ(composition.store->lists.member.selection.index, index);
        EXPECT_TRUE(std::ranges::any_of(opens, [&](const auto& message) {
            return message.request == source && message.lists.size() == 1
                && message.lists[0].first == uint32_t(index) && message.lists[0].count == 1;
        }));
        EXPECT_EQ(viewport.active_object(), owner);
        widget.inventory_navigation = edge(true);
        ASSERT_NO_FATAL_FAILURE(displayed(owner));
        EXPECT_FALSE(composition.store);
        EXPECT_TRUE(widget.inventory_item_parents.empty());
        EXPECT_EQ(composition.surface, ObjectWorkbenchSurface::store_inventory);
        EXPECT_EQ(composition.lists.request, source);
        EXPECT_EQ(lists.publication(list_id), publication);
        EXPECT_EQ(lists.window(list_id, 200, 0)->items.data(), rows);
        EXPECT_EQ(lists.get_selected(list_id)->index, index);
        const auto sequence = session.sequence;
        for (int i = 0; i < 10; ++i) {
            EXPECT_FALSE(tick());
            pump();
        }
        EXPECT_EQ(session.sequence, sequence);
        EXPECT_EQ(widget.object_details.object, owner); // No implicit reopen after Back.
    }
    EXPECT_EQ(kernel::objects().object_count(), count);
}

TEST_F(ClientStoreNavigation, PropertiesAndNestedGridsKeepStoreSourceUntilFinalBack)
{
    ASSERT_NO_FATAL_FAILURE(store_ready());
    const auto publication = lists.publication(list_id);
    ASSERT_NO_FATAL_FAILURE(open_store_item());
    const auto source = composition.store->lists.request;
    widget.object_workbench_surface = ObjectWorkbenchSurface::item_properties;
    for (int i = 0; i < 100 && composition.lists.phase != BrowserListsPhase::installed; ++i) {
        tick();
        pump();
    }
    ASSERT_EQ(composition.lists.phase, BrowserListsPhase::installed) << composition.diagnostic;
    EXPECT_EQ(composition.lists.object, nested);
    EXPECT_EQ(composition.lists.inventory_request, source);
    EXPECT_EQ(row(source).phase, BrowserViewPhase::live);
    ASSERT_NO_FATAL_FAILURE(grid_ready());
    ASSERT_NO_FATAL_FAILURE(descend(inner));
    ASSERT_EQ(widget.inventory_item_parents.size(), 2u);
    EXPECT_EQ(widget.inventory_item_parents[0].object, owner);
    EXPECT_EQ(widget.inventory_item_parents[1].object, nested);
    ASSERT_NO_FATAL_FAILURE(grid_ready());
    ASSERT_NO_FATAL_FAILURE(descend(leaf));
    for (const auto parent : {inner, nested, owner}) {
        widget.inventory_navigation = edge(true);
        ASSERT_NO_FATAL_FAILURE(displayed(parent));
        EXPECT_EQ(row(source).phase, BrowserViewPhase::live);
    }
    EXPECT_FALSE(composition.store);
    EXPECT_TRUE(composition.parents.empty());
    EXPECT_EQ(lists.publication(list_id), publication);
    EXPECT_EQ(lists.get_selected(list_id)->index, 0);
}

TEST_F(ClientStoreNavigation, StaleClicksAndChangedPendingSelectionNeverOpenAnItem)
{
    ASSERT_NO_FATAL_FAILURE(store_ready());
    const auto good = store_edge(0);
    const auto sequence = session.sequence;
    for (int mode = 0; mode < 5; ++mode) {
        auto stale = good;
        if (mode == 0) { ++stale.list_publication; }
        if (mode == 1) { ++stale.list_generation; }
        if (mode == 2) { ++stale.selection; }
        if (mode == 3) { stale.item = stock[1]; }
        if (mode == 4) { stale.store_key = std::to_string(stock[1].to_ull()); }
        widget.inventory_navigation = stale;
        tick();
        EXPECT_FALSE(composition.store_pending);
        EXPECT_FALSE(composition.store);
        EXPECT_EQ(session.sequence, sequence);
    }
    widget.inventory_navigation = good;
    tick();
    ASSERT_TRUE(composition.store_pending);
    ASSERT_TRUE(lists.push_activate(list_id, 1));
    for (int i = 0; i < 30; ++i) {
        tick();
        pump();
    }
    EXPECT_FALSE(composition.store_pending);
    EXPECT_FALSE(composition.store);
    EXPECT_EQ(widget.object_details.object, owner);
    EXPECT_FALSE(composition.diagnostic.empty());
    EXPECT_EQ(lists.get_selected(list_id)->index, 1);
    ASSERT_NO_FATAL_FAILURE(open_store_item(1)); // Explicit retry is allowed.
}

TEST_F(ClientStoreNavigation, SelectionChangeAfterAdmissionBeforeHandoffNeverOpensOldItem)
{
    ASSERT_NO_FATAL_FAILURE(store_ready());
    widget.inventory_navigation = store_edge(0);
    tick();
    ASSERT_TRUE(composition.store_pending);
    for (int i = 0; i < 100 && composition.lists.member.phase != BrowserListsPhase::installed; ++i) {
        pump();
        advance_browser_lists(session, views, viewport, presentation, lists, "selected.caf.json", ++now, composition.lists);
    }
    ASSERT_EQ(composition.lists.member.phase, BrowserListsPhase::installed);
    ASSERT_TRUE(lists.push_activate(list_id, 1));
    tick();
    EXPECT_FALSE(composition.store_pending);
    EXPECT_FALSE(composition.store);
    EXPECT_EQ(widget.object_details.object, owner);
    EXPECT_FALSE(composition.diagnostic.empty());
}

TEST_F(ClientStoreNavigation, LeavingDuringReacquisitionCancelsGestureWithoutOpeningLater)
{
    ASSERT_NO_FATAL_FAILURE(store_ready());
    widget.inventory_navigation = store_edge(0);
    tick();
    ASSERT_TRUE(composition.store_pending);
    const auto request = composition.lists.member.request;
    widget.object_workbench_surface = ObjectWorkbenchSurface::details;
    for (int i = 0; i < 30; ++i) {
        tick();
        pump();
    }
    EXPECT_FALSE(composition.store_pending);
    EXPECT_FALSE(composition.store);
    EXPECT_EQ(widget.object_details.object, owner);
    EXPECT_FALSE(lists.externally_owned(list_id));
    EXPECT_TRUE(std::ranges::none_of(views.rows, [&](const auto& view) { return view.request == request; }));
}

TEST_F(ClientStoreNavigation, SourceLossPreservesBackAndExplicitReturnReacquiresStore)
{
    ASSERT_NO_FATAL_FAILURE(store_ready());
    ASSERT_NO_FATAL_FAILURE(open_store_item());
    const auto source = composition.store->lists.request;
    row(source).phase = BrowserViewPhase::invalid;
    for (int i = 0; i < 15; ++i) {
        tick();
        pump();
    }
    ASSERT_EQ(demand.phase, Phase::failed);
    ASSERT_FALSE(widget.inventory_item_parents.empty());
    EXPECT_FALSE(composition.reset_required) << composition.diagnostic;
    const auto sequence = session.sequence;
    tick();
    EXPECT_EQ(session.sequence, sequence);
    widget.inventory_navigation = edge(true);
    ASSERT_NO_FATAL_FAILURE(displayed(owner));
    ASSERT_NO_FATAL_FAILURE(store_ready());
    EXPECT_FALSE(composition.store);
    EXPECT_NE(composition.lists.request, source);
    EXPECT_EQ(widget.object_workbench_surface, ObjectWorkbenchSurface::store_inventory);
}

TEST_F(ClientStoreNavigation, TabCloseReleasesDescendantsAndStoreWithoutNativeObjects)
{
    ASSERT_NO_FATAL_FAILURE(store_ready());
    ASSERT_NO_FATAL_FAILURE(open_store_item());
    ASSERT_NO_FATAL_FAILURE(grid_ready());
    ASSERT_NO_FATAL_FAILURE(descend(inner));
    const auto source = composition.store->lists.request;
    workspace.active_tab()->closable = true;
    ASSERT_TRUE(workspace.close_tab(workspace.active_tab_id()));
    for (int i = 0; i < 30; ++i) {
        tick();
        pump();
    }
    EXPECT_FALSE(composition.reset_required) << composition.diagnostic;
    EXPECT_FALSE(composition.store);
    EXPECT_TRUE(composition.parents.empty());
    EXPECT_FALSE(lists.externally_owned(list_id));
    EXPECT_TRUE(std::ranges::none_of(views.rows, [&](const auto& view) { return view.request == source; }));
    EXPECT_FALSE(kernel::objects().valid(nested));
}

class ClientStoreIcons : public ClientStoreNavigation {
protected:
    void SetUp() override
    {
        ClientStoreNavigation::SetUp();
        icon_name = "zz_store_icon";
        for (const auto name : {"zz_store_icon", "zz_child_icon"}) {
            const auto path = std::string{name} + ".dds";
            std::filesystem::copy_file("test_data/user/development/bioRGBA.dds", session.resources_path / path);
            const auto size = std::filesystem::file_size(session.resources_path / path);
            ASSERT_LE(size, UINT32_MAX);
            session.catalog.push_back({static_cast<uint32_t>(session.catalog.size() + 1), static_cast<uint32_t>(size), ResourceType::dds, path, name, "binary", false});
            session.complete.push_back(1);
            session.published.push_back(0);
        }
    }
    void icons_ready()
    {
        for (int i = 0; i < 150; ++i) {
            tick();
            pump();
            ASSERT_TRUE(composition.store);
            const auto& icons = composition.store->icons;
            ASSERT_NE(icons.phase, BrowserIconsPhase::failed) << icons.diagnostic;
            ASSERT_FALSE(composition.reset_required) << composition.diagnostic;
            if (icons.phase == BrowserIconsPhase::installed && !icons.request) { return; }
        }
        FAIL() << "Store icons did not install";
    }
    void reach_icon_assets()
    {
        for (int i = 0; i < 150; ++i) {
            tick();
            pump();
            ASSERT_TRUE(composition.store);
            ASSERT_EQ(composition.store->icons.phase, BrowserIconsPhase::loading) << composition.store->icons.diagnostic;
            if (composition.store->icons.assets.index.scope.world) { return; }
        }
        FAIL() << "Store icon assets did not stage";
    }
};

TEST_F(ClientStoreIcons, OnlySelectedRowsAcquireIconsAndStableFramesKeepPixelsWithoutNativeItems)
{
    ASSERT_NO_FATAL_FAILURE(store_ready());
    const auto objects = kernel::objects().object_count();
    for (const int index : {0, 155}) {
        ASSERT_NO_FATAL_FAILURE(open_store_item(index));
        ASSERT_NO_FATAL_FAILURE(icons_ready());
        auto& cache = widget.inventory_view.item_icon_cache;
        ASSERT_FALSE(widget.item_preview.icon.empty());
        const auto* pixels = find_generated_texture(cache.textures, widget.item_preview.icon)->rgba.data();
        const auto revision = widget.item_preview.revision;
        const auto sequence = session.sequence;
        for (int i = 0; i < 20; ++i) {
            EXPECT_FALSE(tick());
            pump();
        }
        EXPECT_EQ(widget.item_preview.revision, revision);
        EXPECT_EQ(session.sequence, sequence);
        EXPECT_EQ(find_generated_texture(cache.textures, widget.item_preview.icon)->rgba.data(), pixels);
        EXPECT_TRUE(widget.item_preview.icons.textures.empty());
        widget.inventory_navigation = edge(true);
        ASSERT_NO_FATAL_FAILURE(displayed(owner));
        EXPECT_TRUE(widget.item_preview.icon.empty());
        EXPECT_TRUE(cache.retained_sources.empty());
    }
    std::vector<ObjectHandle> requested;
    for (const auto& open : opens) {
        if (open.key.kind == ViewKind::item_icons) {
            ASSERT_EQ(open.icon_items.size(), 1u);
            requested.push_back(open.icon_items[0]);
        }
    }
    EXPECT_EQ(requested, (std::vector<ObjectHandle>{stock.front(), stock.back()}));
    EXPECT_EQ(kernel::objects().object_count(), objects);
}

TEST_F(ClientStoreIcons, NestedGridCompositionAndBackRetainStorePixelsWithoutReacquisition)
{
    ASSERT_NO_FATAL_FAILURE(store_ready());
    ASSERT_NO_FATAL_FAILURE(open_store_item());
    ASSERT_NO_FATAL_FAILURE(icons_ready());
    const auto source = widget.item_preview.icon;
    const auto* pixels = find_generated_texture(widget.inventory_view.item_icon_cache.textures, source)->rgba.data();
    icon_name = "zz_child_icon";
    ASSERT_NO_FATAL_FAILURE(grid_ready());
    ASSERT_NO_FATAL_FAILURE(descend(inner));
    EXPECT_NE(widget.item_preview.icon, source);
    EXPECT_EQ(find_generated_texture(widget.inventory_view.item_icon_cache.textures, source)->rgba.data(), pixels);
    widget.inventory_navigation = edge(true);
    ASSERT_NO_FATAL_FAILURE(displayed(nested));
    EXPECT_EQ(widget.item_preview.icon, source);
    EXPECT_EQ(find_generated_texture(widget.inventory_view.item_icon_cache.textures, source)->rgba.data(), pixels);
    const auto requests = std::ranges::count_if(opens, [](const auto& open) { return open.key.kind == ViewKind::item_icons; });
    EXPECT_EQ(requests, 2); // One Store Item and one selected child grid.
}

TEST_F(ClientStoreIcons, LateIconsPreserveIndependentPreviewAndExistingVisibleGridPixels)
{
    session.complete[1] = 0; // Hold only image readiness; Details can still install.
    ASSERT_NO_FATAL_FAILURE(store_ready());
    ASSERT_NO_FATAL_FAILURE(open_store_item());
    ASSERT_NO_FATAL_FAILURE(reach_icon_assets());
    widget.item_preview.received_scene = 81;
    widget.item_preview.armor = true;
    widget.item_preview.gender = 1;
    widget.item_preview.dragging = true;
    // A previously published active grid may coexist with pending selected icons.
    widget.inventory_view.creature_inventory.inventory.resize(1);
    page_icon(false);
    const auto retained = widget.inventory_view.item_icon_cache.textures[0].source;
    const auto* pixels = widget.inventory_view.item_icon_cache.textures[0].rgba.data();
    session.complete[1] = 1;
    session.queued.clear(); // Fixture delivers the already-written image now.
    ASSERT_NO_FATAL_FAILURE(icons_ready());
    EXPECT_FALSE(widget.item_preview.icon.empty());
    EXPECT_EQ(widget.item_preview.received_scene, 81u);
    EXPECT_TRUE(widget.item_preview.armor);
    EXPECT_EQ(widget.item_preview.gender, 1);
    EXPECT_TRUE(widget.item_preview.dragging);
    const auto* texture = find_generated_texture(widget.inventory_view.item_icon_cache.textures, retained);
    ASSERT_NE(texture, nullptr);
    EXPECT_EQ(texture->rgba.data(), pixels);
}

TEST_F(ClientStoreIcons, ChangedRegistryDuringAcquisitionFailsOnceWithoutReplacingDetails)
{
    session.complete[1] = 0;
    ASSERT_NO_FATAL_FAILURE(store_ready());
    ASSERT_NO_FATAL_FAILURE(open_store_item());
    ASSERT_NO_FATAL_FAILURE(reach_icon_assets());
    kernel::resman().unfreeze();
    kernel::resman().build_registry();
    tick();
    pump();
    ASSERT_EQ(composition.store->icons.phase, BrowserIconsPhase::failed);
    EXPECT_FALSE(composition.store->icons.diagnostic.empty());
    EXPECT_EQ(widget.object_details.object, nested);
    EXPECT_TRUE(widget.item_preview.icon.empty());
    const auto sequence = session.sequence;
    for (int i = 0; i < 10; ++i) {
        tick();
        pump();
    }
    EXPECT_EQ(session.sequence, sequence);
}

TEST_F(ClientStoreIcons, SourceInvalidationClearsPublishedIconAndBackStillWorks)
{
    ASSERT_NO_FATAL_FAILURE(store_ready());
    ASSERT_NO_FATAL_FAILURE(open_store_item());
    ASSERT_NO_FATAL_FAILURE(icons_ready());
    row(composition.store->lists.request).phase = BrowserViewPhase::invalid;
    tick();
    pump();
    EXPECT_TRUE(widget.item_preview.icon.empty());
    EXPECT_EQ(composition.store->icons.phase, BrowserIconsPhase::failed);
    EXPECT_FALSE(composition.reset_required) << composition.diagnostic;
    widget.inventory_navigation = edge(true);
    ASSERT_NO_FATAL_FAILURE(displayed(owner));
    ASSERT_NO_FATAL_FAILURE(store_ready());
    EXPECT_FALSE(composition.store);
}

TEST_F(ClientStoreIcons, ReconnectCleanupDoesNotCloseReusedRequests)
{
    session.complete[1] = 0;
    ASSERT_NO_FATAL_FAILURE(store_ready());
    ASSERT_NO_FATAL_FAILURE(open_store_item());
    ASSERT_NO_FATAL_FAILURE(reach_icon_assets());
    auto old = std::move(composition.store->icons);
    const auto request = old.request;
    ++session.generation;
    ++views.generation;
    views.outgoing.clear();
    EXPECT_TRUE(cancel_browser_icons(session, views, now, old, error)) << error;
    EXPECT_TRUE(views.outgoing.empty());
    EXPECT_FALSE(row(request).cancelled);
}

TEST_F(ClientStoreIcons, MalformedReadyLayersRejectBeforePublishingPixels)
{
    ASSERT_NO_FATAL_FAILURE(store_ready());
    widget.inventory_navigation = store_edge(0);
    for (int i = 0; i < 150; ++i) {
        if (composition.store && composition.store->icons.request
            && row(composition.store->icons.request).phase == BrowserViewPhase::ready) {
            auto& icons = composition.store->icons;
            auto& snapshot = std::get<ItemIconViewSnapshot>(row(icons.request).snapshot);
            snapshot.icons.items[0].layers.first = 1;
            tick();
            EXPECT_EQ(icons.phase, BrowserIconsPhase::failed);
            EXPECT_TRUE(widget.item_preview.icon.empty());
            EXPECT_TRUE(widget.inventory_view.item_icon_cache.textures.empty());
            return;
        }
        tick();
        pump();
    }
    FAIL() << "Icon reply did not become ready";
}

TEST_F(ClientStoreIcons, InvalidPreflightPreservesDemandAndCapacityTimeoutDoesNotRetry)
{
    ASSERT_NO_FATAL_FAILURE(store_ready());
    ASSERT_NO_FATAL_FAILURE(open_store_item());
    const auto source = composition.store->lists.request;
    BrowserIcons icons;
    ASSERT_TRUE(begin_browser_icons(session, views, source, 0, {&nested, 1}, now, icons, error)) << error;
    EXPECT_FALSE(begin_browser_icons(session, views, source, 255, {&nested, 1}, now, icons, error));
    EXPECT_EQ(icons.source, source);
    EXPECT_EQ(icons.items, std::vector<ObjectHandle>{nested});
    views.outgoing.assign(views.rows.size(), "occupied control");
    now += view_transfer_lease_ms;
    EXPECT_EQ(advance_browser_icons(session, views, widget.inventory_view.item_icon_cache, now, icons), BrowserIconsPhase::failed);
    EXPECT_EQ(icons.request, 0u);
    const auto sequence = session.sequence;
    views.outgoing.clear();
    EXPECT_EQ(advance_browser_icons(session, views, widget.inventory_view.item_icon_cache, ++now, icons), BrowserIconsPhase::failed);
    EXPECT_EQ(session.sequence, sequence);
}

TEST_F(ClientStoreIcons, LeavingBeforeIconAcceptanceClosesLateReplyWithoutPublishing)
{
    ASSERT_NO_FATAL_FAILURE(store_ready());
    widget.inventory_navigation = store_edge(0);
    uint64_t request = 0;
    for (int i = 0; i < 150; ++i) {
        tick();
        if (composition.store && composition.store->icons.request
            && row(composition.store->icons.request).phase == BrowserViewPhase::opening) {
            request = composition.store->icons.request;
            break;
        }
        pump();
    }
    ASSERT_NE(request, 0u);
    workspace.open_tab("home", "Home", WorkspaceTabKind::home);
    for (int i = 0; i < 30; ++i) {
        tick();
        pump();
    }
    EXPECT_FALSE(composition.reset_required) << composition.diagnostic;
    EXPECT_FALSE(composition.store);
    EXPECT_TRUE(widget.item_preview.icon.empty());
    EXPECT_TRUE(widget.inventory_view.item_icon_cache.textures.empty());
    EXPECT_TRUE(std::ranges::none_of(views.rows, [&](const auto& view) { return view.request == request; }));
    EXPECT_EQ(views.rows[0].phase, BrowserViewPhase::live);
}

TEST_F(ClientStoreIcons, MissingCompletedCacheFileCannotPublishAnIcon)
{
    session.complete[1] = 0;
    ASSERT_NO_FATAL_FAILURE(store_ready());
    ASSERT_NO_FATAL_FAILURE(open_store_item());
    ASSERT_NO_FATAL_FAILURE(reach_icon_assets());
    ASSERT_TRUE(std::filesystem::remove(session.resources_path / "zz_store_icon.dds"));
    session.complete[1] = 1;
    session.queued.clear();
    for (int i = 0; i < 20 && composition.store->icons.phase == BrowserIconsPhase::loading; ++i) {
        tick();
        pump();
    }
    EXPECT_EQ(composition.store->icons.phase, BrowserIconsPhase::failed);
    EXPECT_FALSE(composition.store->icons.diagnostic.empty());
    EXPECT_TRUE(widget.item_preview.icon.empty());
    EXPECT_TRUE(widget.inventory_view.item_icon_cache.textures.empty());
    EXPECT_EQ(widget.object_details.object, nested);
}

} // namespace
