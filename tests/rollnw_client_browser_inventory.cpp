#include "browser_inventory.hpp"
#include "server_browser_assets_fixture.hpp"
#include "server_propset_fixtures.hpp"

#include <nw/render/viewer/area_render_scene.hpp>

namespace {
namespace viewer = nw::render::viewer;
using Phase = BrowserInventoryPhase;

class ClientBrowserInventory : public BrowserAssetAcquisition {
protected:
    BrowserViews views;
    BrowserAreaPresentation presentation;
    std::string active_path = "selected.caf.json";
    BrowserInventory demand;
    InventoryWorkbenchViewState widget;
    viewer::PreviewRenderResources render{nullptr};
    viewer::ViewerSession viewport{render};
    WorkbenchInformationBinding binding{ObjectWorkbenchSurface::inventory, "pack_cell"};
    const ObjectHandle area{ObjectID{100}, ObjectType::area, 1};
    const ObjectHandle owner{ObjectID{500}, ObjectType::creature, 1};
    const ObjectHandle other{ObjectID{501}, ObjectType::creature, 1};
    uint64_t now = 100, subscription = 2;
    uint32_t area_id = 0, icon_id = 0, fallback_id = 0, unused_id = 0, empty_dds_id = 0, tga_id = 0;
    uint32_t item_count = 17;
    bool grid_present = true, equipment_only = false;
    std::string image_name = "zz_inventory_icon", fallback_name;
    std::vector<ViewInterestMessage> opens, applied;
    std::vector<ViewSendState> senders;

    bool added_resman_container = false;

    void SetUp() override
    {
        kernel::services().start();
        BrowserAssetAcquisition::SetUp();
        area_id = add("selected.caf.json", "{}");
        auto bytes = ResourceData::from_file("test_data/user/development/bioRGBA.dds");
        ASSERT_GT(bytes.bytes.size(), 0u);
        icon_id = add("zz_inventory_icon.dds", bytes.bytes.string_view());
        fallback_id = add("zz_inventory_fallback.dds", bytes.bytes.string_view());
        unused_id = add("unused_item.uti.json", "{}");
        empty_dds_id = add("zz_empty_first.dds", "");
        auto tga = ResourceData::from_file("test_data/renderer/nwn_dump_user/development/tga/black.tga");
        ASSERT_GT(tga.bytes.size(), 0u);
        tga_id = add("zz_empty_first.tga", tga.bytes.string_view());
        mount();
        kernel::resman().unfreeze();
        ASSERT_TRUE(kernel::resman().load_module(session.resources_path));
        kernel::resman().build_registry();
        views.world = 7;
        views.generation = session.generation;
        views.discovered = true;
        views.capabilities = view_read_capabilities_mask;
        session.sequence = std::max(session.sequence, uint64_t{2});
        views.last_request = session.sequence;
        views.last_subscription = 2;
        const ViewContext context{7, 1, 1};
        AreaViewSnapshot snapshot{context, {.area = area, .width = 1, .height = 1, .tileset = "t"}};
        snapshot.view.tiles.resize(1);
        snapshot.view.objects = {{.object = owner, .appearance = 6}, {.object = other, .appearance = 6}};
        views.rows[0] = {.phase = BrowserViewPhase::live, .kind = ViewKind::area, .resource = area_id, .request = 1, .accepted = {ViewInterestOp::accepted, {ViewKind::area, context}, 1, area}, .snapshot = snapshot};
        auto metadata = propset_test::manifest();
        metadata.context = {7, 2, 1};
        metadata.manifest.world = 7;
        metadata.manifest.schemas[0].object_type = ObjectType::item;
        metadata.manifest.views = {{"pack_cell", {{1, 1, smalls::PropsetClient::toolset}}, 2}};
        ASSERT_TRUE(validate_propset_manifests({&metadata.manifest, 1}, error)) << error;
        ViewInterestMessage accepted{ViewInterestOp::accepted, {ViewKind::propset_manifest, metadata.context}, 2};
        accepted.propset_generation = 9;
        views.rows[12] = {.phase = BrowserViewPhase::live, .kind = ViewKind::propset_manifest, .request = 2, .accepted = accepted, .snapshot = metadata};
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
        widget = {};
        demand = {};
        views = {};
        kernel::resman().unload_module();
        if (added_resman_container) {
            kernel::services().shutdown();
        }
        BrowserAssetAcquisition::TearDown();
    }
    void begin(ObjectHandle object, uint8_t page = 0)
    {
        const auto selection = capture_browser_area_selection(session, views, viewport, presentation, active_path, object);
        ASSERT_TRUE(selection);
        ASSERT_TRUE(begin_browser_inventory(session, views, viewport, presentation, widget, *selection, 2,
            binding, LanguageID::english, page, 0, active_path, now, demand, error))
            << error;
    }
    Phase advance(std::string_view path = {})
    {
        ++now;
        return advance_browser_inventory(session, views, viewport, presentation, widget, path.empty() ? active_path : path, now, demand);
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
    ViewInterestMessage accept(const ViewInterestMessage& open)
    {
        ViewInterestMessage reply{ViewInterestOp::accepted, {open.key.kind, {7, ++subscription, 1}}, open.request, open.area};
        reply.object = open.object;
        reply.propset_generation = open.propset_generation;
        reply.manifest_subscription = open.manifest_subscription;
        reply.icon_variant = open.icon_variant;
        receive(reply);
        return reply;
    }
    void send(const ViewInterestMessage& open)
    {
        opens.push_back(open);
        const auto accepted = accept(open);
        ViewSnapshot snapshot;
        if (open.key.kind == ViewKind::inventory_pages) {
            EXPECT_EQ(open.inventory_pages.size(), 1);
            if (open.inventory_pages.size() != 1) { return; }
            WorkspaceInventoryPage page;
            page.world = 7;
            page.selection = open.inventory_pages[0];
            if (grid_present) {
                page.page_count = 3;
                page.row_count = page.column_count = 10;
            }
            if (equipment_only) { page.equipment[0] = ObjectHandle{ObjectID{9100}, ObjectType::item, 1}; }
            for (uint32_t i = 0; i < item_count; ++i) {
                const auto index = uint32_t(page.selection.page) * 100 + i;
                WorkspaceInventoryCell cell;
                cell.item = ObjectHandle{static_cast<ObjectID>(9000u + index), ObjectType::item, 1};
                cell.source_index = index;
                cell.row = static_cast<uint8_t>(i / 10);
                cell.column = static_cast<uint8_t>(i % 10);
                cell.width = cell.height = 1;
                page.items.push_back(cell);
            }
            snapshot = InventoryPageSnapshot{accepted.key.context, view_scope(accepted), {page}};
        } else if (open.key.kind == ViewKind::inspections) {
            EXPECT_LE(open.information.size(), object_inspection_batch_limit);
            InspectionViewSnapshot summaries{accepted.key.context, view_scope(accepted)};
            summaries.generation = open.propset_generation;
            summaries.manifest_subscription = open.manifest_subscription;
            for (const auto& selected : open.information) {
                summaries.information.push_back({selected, {{"Pack", "Name", "Server Item"}, {"Pack", "Resource", "asset"}, {"Pack", "Stack", "42"}}});
            }
            snapshot = std::move(summaries);
        } else {
            EXPECT_EQ(open.key.kind, ViewKind::item_icons);
            ItemIconViewSnapshot icons{accepted.key.context, view_scope(accepted), {7, open.icon_variant}};
            for (const auto item : open.icon_items) {
                icons.icons.items.push_back({item, {static_cast<uint32_t>(icons.icons.layers.size()), 1}});
                icons.icons.layers.push_back({image_name, fallback_name, {}, 0,
                    static_cast<uint8_t>(fallback_name.empty() ? ObjectItemIconFlags::none : ObjectItemIconFlags::allow_default)});
            }
            snapshot = std::move(icons);
        }
        auto& sender = senders.emplace_back();
        ASSERT_TRUE(prepare_view_sends({&snapshot, 1}, {&sender, 1}, now, error)) << error;
        receive(sender.begin);
    }
    void pump(bool assets = true)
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
                    if (message.key.kind == ViewKind::item_icons) {
                        EXPECT_EQ(widget.creature_inventory.status, InventoryViewStatus::ready);
                        EXPECT_EQ(demand.phase, Phase::installed);
                    } else {
                        EXPECT_FALSE(demand.pages.pages.empty()); // Staging really owns receipt before applied.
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
                const auto sender = std::ranges::find(senders, request.key,
                    [](const auto& row) { return row.begin.key; });
                ASSERT_NE(sender, senders.end());
                ViewTransferStatus status;
                ASSERT_TRUE(handle_view_requests({&*sender, 1}, {&request, 1}, {&reply, 1}, {&status, 1}, now));
                if (reply.op != ViewTransferOp::none) { receive(reply); }
            }
        }
        if (assets && !session.queued.empty()) { exchange(); }
    }
    void finish()
    {
        for (size_t i = 0; i < 500; ++i) {
            const auto phase = advance();
            ASSERT_NE(phase, Phase::failed) << demand.diagnostic;
            ASSERT_NE(phase, Phase::reset_required) << demand.diagnostic;
            pump();
            if (HasFatalFailure()) { return; }
            if (phase == Phase::installed && !demand.icon_request && views.outgoing.empty()) { return; }
        }
        FAIL() << "Inventory did not finish";
    }
    void reach_assets()
    {
        for (size_t i = 0; i < 500; ++i) {
            ASSERT_EQ(advance(), Phase::loading) << demand.diagnostic;
            pump(false);
            if (HasFatalFailure()) { return; }
            if (!session.queued.empty()) { return; }
        }
        FAIL() << "Inventory did not request assets";
    }
    void reach_ready(ViewKind kind)
    {
        for (size_t i = 0; i < 500; ++i) {
            ASSERT_EQ(advance(), Phase::loading) << demand.diagnostic;
            pump();
            if (HasFatalFailure()) { return; }
            if (std::ranges::any_of(views.rows, [&](const auto& row) {
                    return row.kind == kind && row.phase == BrowserViewPhase::ready;
                })) { return; }
        }
        FAIL() << "Inventory reply did not become ready";
    }
};

TEST_F(ClientBrowserInventory, MultipleSummaryBatchesPublishOneGridAfterModuleImages)
{
    const auto count = kernel::objects().object_count();
    begin(owner, 1);
    reach_assets();
    ASSERT_FALSE(HasFatalFailure());
    EXPECT_EQ(widget.creature_inventory.status, InventoryViewStatus::loading);
    EXPECT_EQ(widget.creature_inventory.page_count, 3);
    EXPECT_TRUE(widget.item_icon_cache.textures.empty());
    EXPECT_EQ(demand.summaries.size(), 17u);
    EXPECT_FALSE(session.published[icon_id - 1]);
    finish();
    ASSERT_FALSE(HasFatalFailure());
    ASSERT_EQ(opens.size(), 4u); // Page, two existing summary batches, icons.
    EXPECT_EQ(opens[1].information.size(), 16u);
    EXPECT_EQ(opens[2].information.size(), 1u);
    ASSERT_EQ(widget.creature_inventory.inventory.size(), 17u);
    EXPECT_EQ(widget.creature_inventory.inventory[0].source_index, 100u);
    EXPECT_EQ(widget.creature_inventory.text_view(widget.creature_inventory.inventory[0].name), "Server Item");
    EXPECT_EQ(widget.creature_inventory.inventory[0].stack_size, 42);
    EXPECT_EQ(widget.item_icon_cache.textures.size(), 1u);
    EXPECT_TRUE(session.complete[icon_id - 1]);
    EXPECT_TRUE(session.published[icon_id - 1]);
    EXPECT_FALSE(session.complete[area_id - 1]);
    EXPECT_FALSE(session.complete[unused_id - 1]);
    EXPECT_FALSE(session.complete[fallback_id - 1]);
    EXPECT_EQ(kernel::objects().object_count(), count);
    EXPECT_EQ(demand.summary_request, 0u);
    EXPECT_EQ(demand.icon_request, 0u);
    EXPECT_TRUE(std::ranges::none_of(views.rows, [](const auto& row) {
        return (row.kind == ViewKind::inspections || row.kind == ViewKind::item_icons)
            && row.phase != BrowserViewPhase::empty;
    }));
    const auto generation = widget.presentation_generation;
    for (int i = 0; i < 10; ++i) {
        EXPECT_EQ(advance(), Phase::installed);
    }
    EXPECT_EQ(widget.presentation_generation, generation);
    EXPECT_TRUE(views.outgoing.empty());
    ASSERT_TRUE(cancel_browser_inventory(session, views, widget, now, demand, error)) << error;
    EXPECT_TRUE(widget.creature_inventory.inventory.empty());
    EXPECT_NE(viewport.scene(), nullptr);
    pump();
}

TEST_F(ClientBrowserInventory, HiddenParentRowsPublishIconsIntoTheDisplayedCache)
{
    ItemIconTextureCache displayed_cache;
    begin(owner, 1);
    for (size_t i = 0; i < 500; ++i) {
        const auto phase = advance_browser_inventory(session, views, viewport, presentation,
            widget, active_path, ++now, demand, displayed_cache);
        ASSERT_NE(phase, Phase::failed) << demand.diagnostic;
        ASSERT_NE(phase, Phase::reset_required) << demand.diagnostic;
        pump();
        ASSERT_FALSE(HasFatalFailure());
        if (phase == Phase::installed && !demand.icon_request && views.outgoing.empty()) { break; }
    }
    ASSERT_EQ(demand.phase, Phase::installed) << demand.diagnostic;
    ASSERT_EQ(displayed_cache.textures.size(), 1);
    EXPECT_TRUE(widget.item_icon_cache.textures.empty());
    ASSERT_EQ(widget.creature_inventory.inventory.size(), item_count);
    for (const auto& row : widget.creature_inventory.inventory) {
        EXPECT_EQ(widget.creature_inventory.text_view(row.icon_source), displayed_cache.textures[0].source);
    }
    ASSERT_TRUE(cancel_browser_inventory(session, views, widget, now, demand, error)) << error;
    EXPECT_TRUE(widget.creature_inventory.inventory.empty());
    EXPECT_EQ(displayed_cache.textures.size(), 1);
}

TEST_F(ClientBrowserInventory, SelectedIconBatchesTransferOnlyRequiredModuleImagesAndRetireTheirInterest)
{
    begin(owner, 1);
    ASSERT_NO_FATAL_FAILURE(finish());
    ASSERT_EQ(demand.items.size(), 17u);
    ASSERT_FALSE(session.complete[fallback_id - 1]);
    image_name = "zz_inventory_fallback";
    BrowserIcons icons;
    ItemIconTextureCache cache;
    ASSERT_TRUE(begin_browser_icons(session, views, demand.page_request, 0, demand.items, now, icons, error)) << error;
    for (size_t i = 0; i < 500; ++i) {
        const auto phase = advance_browser_icons(session, views, cache, ++now, icons);
        ASSERT_NE(phase, BrowserIconsPhase::failed) << icons.diagnostic;
        ASSERT_NE(phase, BrowserIconsPhase::reset_required) << icons.diagnostic;
        pump();
        if (phase == BrowserIconsPhase::installed && !icons.request && views.outgoing.empty()) { break; }
    }
    ASSERT_EQ(icons.phase, BrowserIconsPhase::installed) << icons.diagnostic;
    EXPECT_EQ(icons.request, 0u);
    ASSERT_EQ(icons.images.sources.size(), demand.items.size());
    EXPECT_TRUE(std::ranges::all_of(icons.images.sources, [&](const auto& source) {
        return !source.empty() && source == icons.images.sources.front();
    }));
    ASSERT_EQ(cache.textures.size(), 1u);
    EXPECT_TRUE(session.complete[fallback_id - 1]);
    EXPECT_TRUE(session.published[fallback_id - 1]);
    EXPECT_FALSE(session.complete[unused_id - 1]);
    EXPECT_EQ(opens.back().icon_items, demand.items);
    const auto sequence = session.sequence;
    const auto* pixels = cache.textures[0].rgba.data();
    for (int i = 0; i < 20; ++i) {
        EXPECT_EQ(advance_browser_icons(session, views, cache, ++now, icons), BrowserIconsPhase::installed);
    }
    EXPECT_EQ(session.sequence, sequence);
    EXPECT_EQ(cache.textures[0].rgba.data(), pixels);
    ASSERT_TRUE(cancel_browser_icons(session, views, now, icons, error)) << error;
    EXPECT_TRUE(icons.images.sources.empty());
    EXPECT_TRUE(views.outgoing.empty());
    EXPECT_TRUE(std::ranges::any_of(views.rows, [&](const auto& row) {
        return row.request == demand.page_request && row.phase == BrowserViewPhase::live;
    }));
}

TEST_F(ClientBrowserInventory, EmptyPagesDoNotRequestItemDataAndPageChangesKeepNavigation)
{
    item_count = 0;
    begin(owner);
    finish();
    ASSERT_FALSE(HasFatalFailure());
    EXPECT_EQ(opens.size(), 1u);
    EXPECT_TRUE(widget.creature_inventory.inventory.empty());
    EXPECT_EQ(widget.creature_inventory.status, InventoryViewStatus::ready);
    widget.creature_inventory_page = 2; // Existing page control's only output.
    EXPECT_EQ(advance(), Phase::loading) << demand.diagnostic;
    EXPECT_EQ(demand.selection.object, owner);
    EXPECT_EQ(demand.binding.view, "pack_cell");
    EXPECT_EQ(widget.creature_inventory.page_count, 3);
    EXPECT_EQ(widget.creature_inventory.status, InventoryViewStatus::loading);
    std::string markup;
    append_creature_inventory_markup(markup, widget, {owner, ObjectWorkbenchSurface::inventory, true, true});
    EXPECT_NE(markup.find("data-page=\"1\""), markup.npos);
    EXPECT_NE(markup.find("Loading inventory page"), markup.npos);
    finish();
    ASSERT_FALSE(HasFatalFailure());
    EXPECT_EQ(opens.size(), 2u);
    EXPECT_EQ(opens.back().inventory_pages[0].page, 2);
    EXPECT_EQ(widget.creature_inventory.selected_page, 2);
    EXPECT_FALSE(session.complete[icon_id - 1]);
}

TEST_F(ClientBrowserInventory, AbsentGridPublishesEmptyStateAndStillLoadsEquippedItems)
{
    grid_present = false;
    item_count = 0;
    begin(owner);
    finish();
    ASSERT_FALSE(HasFatalFailure());
    ASSERT_EQ(opens.size(), 1u);
    EXPECT_EQ(widget.creature_inventory.status, InventoryViewStatus::ready);
    EXPECT_EQ(widget.creature_inventory.page_count, 0);
    EXPECT_EQ(advance(), Phase::installed);
    std::string markup;
    append_creature_inventory_markup(markup, widget, {owner, ObjectWorkbenchSurface::inventory, true, true});
    EXPECT_NE(markup.find("No inventory items."), markup.npos);
    EXPECT_EQ(markup.find("data-page="), markup.npos);
    EXPECT_FALSE(session.complete[icon_id - 1]);
    equipment_only = true;
    begin(other);
    finish();
    ASSERT_FALSE(HasFatalFailure());
    EXPECT_EQ(widget.creature_inventory.status, InventoryViewStatus::ready);
    EXPECT_EQ(widget.creature_inventory.page_count, 0);
    EXPECT_TRUE(widget.creature_inventory.inventory.empty());
    EXPECT_EQ(widget.creature_inventory.equipment[0].item, (ObjectHandle{ObjectID{9100}, ObjectType::item, 1}));
    EXPECT_EQ(widget.creature_inventory.text_view(widget.creature_inventory.equipment[0].name), "Server Item");
    EXPECT_EQ(opens.size(), 4u); // First empty page; second page, equipped summary and icon.
    EXPECT_TRUE(session.complete[icon_id - 1]);
    EXPECT_FALSE(session.complete[area_id - 1]);
    EXPECT_FALSE(session.complete[unused_id - 1]);
    EXPECT_EQ(advance(), Phase::installed);
}

TEST_F(ClientBrowserInventory, InstalledWinnersAndFallbacksUseExistingResourcePrecedence)
{
    auto bytes = ResourceData::from_file("test_data/user/development/bioRGBA.dds");
    write(root / "override/zz_inventory_icon.dds", bytes.bytes.string_view());
    kernel::resman().unfreeze();
    ASSERT_TRUE(kernel::resman().add_override_container(root, "override"));
    added_resman_container = true;
    kernel::resman().build_registry();
    begin(owner);
    finish();
    ASSERT_FALSE(HasFatalFailure());
    EXPECT_FALSE(session.complete[icon_id - 1]);
    EXPECT_EQ(widget.item_icon_cache.textures.size(), 1u);
    ASSERT_TRUE(cancel_browser_inventory(session, views, widget, now, demand, error));
    pump();
    image_name = "zz_missing_primary";
    fallback_name = "zz_inventory_fallback";
    begin(other);
    finish();
    ASSERT_FALSE(HasFatalFailure());
    EXPECT_TRUE(session.complete[fallback_id - 1]);
    EXPECT_EQ(widget.item_icon_cache.textures.size(), 1u);
}

TEST_F(ClientBrowserInventory, EmptyModuleDdsShadowsLocalBytesAndAllowsTga)
{
    auto bytes = ResourceData::from_file("test_data/user/development/bioRGBA.dds");
    write(root / "base/zz_empty_first.dds", bytes.bytes.string_view());
    kernel::resman().unfreeze();
    ASSERT_TRUE(kernel::resman().add_base_container(root, "base"));
    added_resman_container = true;
    kernel::resman().build_registry();
    image_name = "zz_empty_first";
    begin(owner);
    finish();
    ASSERT_FALSE(HasFatalFailure());
    EXPECT_TRUE(session.published[empty_dds_id - 1]);
    EXPECT_TRUE(session.published[tga_id - 1]);
    EXPECT_EQ(kernel::resman().demand({image_name, ResourceType::dds}).bytes.size(), 0u);
    EXPECT_GT(kernel::resman().demand({image_name, ResourceType::tga}).bytes.size(), 0u);
    EXPECT_EQ(widget.item_icon_cache.textures.size(), 1u);
    EXPECT_FALSE(session.complete[icon_id - 1]);
}

TEST_F(ClientBrowserInventory, CancelBeforeAcceptanceClosesLateIdentityWithoutPublishing)
{
    begin(owner);
    EXPECT_EQ(advance(), Phase::loading);
    const auto bytes = drain();
    ASSERT_EQ(bytes.size(), 1u);
    ViewInterestMessage open;
    const std::string_view encoded = bytes[0];
    ASSERT_TRUE(decode_view_interests({&encoded, 1}, {&open, 1}, error));
    ASSERT_TRUE(cancel_browser_inventory(session, views, widget, now, demand, error));
    EXPECT_TRUE(widget.creature_inventory.inventory.empty());
    accept(open);
    pump();
    EXPECT_TRUE(applied.empty());
    EXPECT_EQ(advance(), Phase::idle);
    begin(other);
    finish();
    EXPECT_EQ(widget.creature_inventory.object, other);
}

TEST_F(ClientBrowserInventory, RevokedSummaryClearsAccumulatedPageWithoutRetry)
{
    begin(owner);
    reach_assets();
    ASSERT_FALSE(HasFatalFailure());
    const auto row = std::ranges::find(views.rows, demand.summary_request, &BrowserView::request);
    ASSERT_NE(row, views.rows.end());
    auto revoked = row->accepted;
    revoked.op = ViewInterestOp::resync;
    revoked.status = ViewInterestStatus::stale;
    receive(revoked);
    const auto sequence = session.sequence;
    EXPECT_EQ(advance(), Phase::failed);
    EXPECT_TRUE(widget.creature_inventory.inventory.empty());
    EXPECT_EQ(widget.creature_inventory.status, InventoryViewStatus::invalid_data);
    EXPECT_EQ(advance(), Phase::failed);
    EXPECT_EQ(session.sequence, sequence);
    pump();
}

TEST_F(ClientBrowserInventory, PublishedGridStillRejectsManifestInvalidationAfterSummaryRetirement)
{
    begin(owner);
    finish();
    ASSERT_FALSE(HasFatalFailure());
    ASSERT_EQ(demand.summary_request, 0u);
    auto revoked = views.rows[12].accepted;
    revoked.op = ViewInterestOp::resync;
    revoked.status = ViewInterestStatus::stale;
    receive(revoked);
    const auto sequence = session.sequence;
    EXPECT_EQ(advance(), Phase::failed);
    EXPECT_TRUE(widget.creature_inventory.inventory.empty());
    EXPECT_EQ(widget.creature_inventory.status, InventoryViewStatus::invalid_data);
    EXPECT_EQ(advance(), Phase::failed);
    EXPECT_EQ(session.sequence, sequence);
    pump();
}

TEST_F(ClientBrowserInventory, ReconnectDoesNotCloseReusedRequests)
{
    begin(owner);
    finish();
    ASSERT_FALSE(HasFatalFailure());
    session.directory /= "new-session";
    const auto phases = views.rows;
    EXPECT_EQ(advance(), Phase::failed);
    EXPECT_TRUE(views.outgoing.empty());
    EXPECT_TRUE(widget.creature_inventory.inventory.empty());
    for (size_t i = 0; i < phases.size(); ++i) {
        EXPECT_EQ(views.rows[i].phase, phases[i].phase);
    }
}

TEST_F(ClientBrowserInventory, ChangedResourceGenerationDuringAcquisitionFailsBeforePublication)
{
    begin(owner);
    reach_assets();
    ASSERT_FALSE(HasFatalFailure());
    kernel::resman().unfreeze();
    kernel::resman().build_registry();
    EXPECT_EQ(advance(), Phase::failed) << demand.diagnostic;
    EXPECT_TRUE(widget.item_icon_cache.textures.empty());
    EXPECT_FALSE(session.published[icon_id - 1]);
    EXPECT_TRUE(widget.creature_inventory.inventory.empty());
    pump(); // Already queued cache transfers can finish after cancellation.
}

TEST_F(ClientBrowserInventory, SelectionAndWidgetReplacementCannotPublishOldRows)
{
    begin(owner);
    reach_assets();
    ASSERT_FALSE(HasFatalFailure());
    clear_active_creature_inventory(widget);
    widget.creature_inventory.object = other; // Another consumer now owns the widget.
    widget.creature_inventory.diagnostic = "new consumer";
    EXPECT_EQ(advance(), Phase::failed);
    EXPECT_EQ(widget.creature_inventory.object, other);
    EXPECT_EQ(widget.creature_inventory.diagnostic, "new consumer");
    pump();
    begin(owner);
    finish();
    ASSERT_FALSE(HasFatalFailure());
    ASSERT_TRUE(viewport.set_area_object_selection(other));
    EXPECT_EQ(advance(), Phase::failed);
    EXPECT_TRUE(widget.creature_inventory.inventory.empty());
}

TEST_F(ClientBrowserInventory, CapacityTimeoutAndBadPreflightHaveExplicitOutcomes)
{
    begin(owner);
    const auto retained = demand.selection;
    auto bad = retained;
    ++bad.object.version;
    EXPECT_FALSE(begin_browser_inventory(session, views, viewport, presentation, widget, bad, 2,
        binding, LanguageID::english, 0, 0, "selected.caf.json", now, demand, error));
    EXPECT_EQ(demand.selection.object, owner);
    views.rows[4].phase = BrowserViewPhase::receiving;
    EXPECT_EQ(advance(), Phase::loading);
    EXPECT_EQ(demand.page_request, 0u);
    now += view_transfer_lease_ms;
    EXPECT_EQ(advance(), Phase::failed);
    EXPECT_NE(demand.diagnostic.find("[client/inventory]"), demand.diagnostic.npos);
    EXPECT_TRUE(widget.creature_inventory.inventory.empty());
}

TEST_F(ClientBrowserInventory, MissingPageAppliedAcknowledgmentTimesOutWithoutChildRequests)
{
    begin(owner);
    reach_ready(ViewKind::inventory_pages);
    ASSERT_FALSE(HasFatalFailure());
    pump(); // Drain final receipt acknowledgment before installing.
    EXPECT_EQ(advance(), Phase::loading);
    const auto row = std::ranges::find(views.rows, demand.page_request, &BrowserView::request);
    ASSERT_NE(row, views.rows.end());
    ASSERT_EQ(row->phase, BrowserViewPhase::applying);
    const auto messages = drain(); // Withhold the server's applied acknowledgment.
    ASSERT_EQ(messages.size(), 1u);
    ViewInterestMessage message;
    const std::string_view encoded = messages[0];
    ASSERT_TRUE(decode_view_interests({&encoded, 1}, {&message, 1}, error));
    EXPECT_EQ(message.op, ViewInterestOp::applied);
    now += view_transfer_lease_ms;
    EXPECT_EQ(advance(), Phase::failed);
    EXPECT_NE(demand.diagnostic.find("timed out"), demand.diagnostic.npos);
    EXPECT_EQ(opens.size(), 1u);
    EXPECT_TRUE(widget.creature_inventory.inventory.empty());
    EXPECT_TRUE(widget.item_icon_cache.textures.empty());
}

TEST_F(ClientBrowserInventory, ChangedReadySummaryIsRejectedBeforeApplied)
{
    begin(owner);
    reach_ready(ViewKind::inspections);
    ASSERT_FALSE(HasFatalFailure());
    pump();
    const auto row = std::ranges::find(views.rows, demand.summary_request, &BrowserView::request);
    ASSERT_NE(row, views.rows.end());
    auto* snapshot = std::get_if<InspectionViewSnapshot>(&row->snapshot);
    ASSERT_NE(snapshot, nullptr);
    ASSERT_FALSE(snapshot->information.empty());
    ++snapshot->information[0].selection.object.version;
    EXPECT_EQ(advance(), Phase::failed);
    pump();
    EXPECT_EQ(applied.size(), 1u); // Only the valid page was installed.
    EXPECT_TRUE(widget.creature_inventory.inventory.empty());
    EXPECT_TRUE(widget.item_icon_cache.textures.empty());
}

TEST_F(ClientBrowserInventory, ManifestInvalidationReleasesInstalledInventory)
{
    begin(owner);
    finish();
    ASSERT_FALSE(HasFatalFailure());
    auto revoked = views.rows[12].accepted;
    revoked.op = ViewInterestOp::resync;
    revoked.status = ViewInterestStatus::stale;
    receive(revoked);
    EXPECT_EQ(advance(), Phase::failed);
    EXPECT_TRUE(widget.creature_inventory.inventory.empty());
    // Owned decoded images may remain cached; no revoked rows reference them.
    EXPECT_EQ(widget.item_icon_cache.textures.size(), 1u);
    std::string markup;
    append_creature_inventory_markup(markup, widget, {owner, ObjectWorkbenchSurface::inventory, true, true});
    EXPECT_EQ(markup.find("rollnw-item-icon://"), markup.npos);
    pump();
}

TEST_F(ClientBrowserInventory, AssetFailureCannotPublishOrRetry)
{
    begin(owner);
    reach_assets();
    ASSERT_FALSE(HasFatalFailure());
    session.phase = BrowserPhase::failed;
    session.diagnostic = "Interrupted resource transfer";
    EXPECT_EQ(advance(), Phase::failed);
    EXPECT_FALSE(session.published[icon_id - 1]);
    EXPECT_TRUE(widget.creature_inventory.inventory.empty());
    EXPECT_TRUE(widget.item_icon_cache.textures.empty());
    const auto sequence = session.sequence;
    EXPECT_EQ(advance(), Phase::failed);
    EXPECT_EQ(session.sequence, sequence);
}

TEST_F(ClientBrowserInventory, StandaloneInventoryLoadsOnlySelectedPageSummariesAndImages)
{
    ASSERT_NO_FATAL_FAILURE(standalone(owner, ResourceType::utc, "selected.utc"));
    const auto count = kernel::objects().object_count();
    begin(owner, 1);
    ASSERT_NO_FATAL_FAILURE(finish());
    EXPECT_EQ(demand.phase, Phase::installed);
    ASSERT_EQ(widget.creature_inventory.inventory.size(), 17u);
    EXPECT_EQ(widget.creature_inventory.inventory[0].source_index, 100u);
    EXPECT_EQ(widget.creature_inventory.text_view(widget.creature_inventory.inventory[0].name), "Server Item");
    EXPECT_TRUE(widget.creature_inventory.read_only);
    EXPECT_FALSE(viewport.scene());
    EXPECT_EQ(kernel::objects().object_count(), count);
    EXPECT_FALSE(session.complete[area_id - 1]);
    EXPECT_FALSE(session.complete[unused_id - 1]);
    EXPECT_TRUE(session.complete[icon_id - 1]);
    const auto generation = widget.presentation_generation;
    EXPECT_EQ(advance(), Phase::installed);
    EXPECT_EQ(widget.presentation_generation, generation);
    EXPECT_TRUE(views.outgoing.empty());
    ++views.rows[20].accepted.object.version;
    EXPECT_EQ(advance(), Phase::failed);
    EXPECT_TRUE(widget.creature_inventory.inventory.empty());
}
} // namespace
