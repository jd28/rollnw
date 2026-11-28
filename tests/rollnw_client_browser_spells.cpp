#include "browser_spells.hpp"
#include "server_browser_assets_fixture.hpp"

#include <nw/render/viewer/area_render_scene.hpp>

namespace {
namespace viewer = nw::render::viewer;
using Phase = BrowserSpellsPhase;

class ClientBrowserSpells : public BrowserAssetAcquisition {
protected:
    BrowserViews views;
    BrowserAreaPresentation presentation;
    std::string active_path = "selected.caf.json";
    BrowserSpells demand;
    CreatureWorkbenchViewState widget;
    viewer::PreviewRenderResources render{nullptr};
    viewer::ViewerSession viewport{render};
    std::vector<WorkbenchSpellBinding> bindings{
        {WorkbenchSpellRole::classes, "branches", {"track", "caption", "prepared"}, {}},
        {WorkbenchSpellRole::modifiers, "modes", {"mode", "caption"}, {}},
        {WorkbenchSpellRole::state, "selected", {"key", "tier", "remaining", "owned"}, {"track", "flavor"}},
        {WorkbenchSpellRole::definitions, "abilities", {"caption"}, {}}};
    const ObjectHandle area{ObjectID{100}, ObjectType::area, 1};
    const ObjectHandle owner{ObjectID{500}, ObjectType::creature, 1};
    const ObjectHandle other{ObjectID{501}, ObjectType::creature, 1};
    uint64_t now = 100, subscription = 3;
    bool caster = true, unknown_key = false;
    std::vector<ViewInterestMessage> opens, applied;
    std::vector<ViewSendState> senders;

    static smalls::RecordColumn integer(std::string name)
    {
        return {std::move(name), "int", "int", smalls::DataValueType::integer};
    }
    static smalls::RecordColumn boolean(std::string name)
    {
        return {std::move(name), "bool", "bool", smalls::DataValueType::boolean};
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
        PropsetManifestView metadata{{7, 2, 1}, {7, 2, {}, {{"branches", {}, 0, {3, "other.Branch", {integer("track"), integer("caption"), boolean("prepared")}, {}}}, {"modes", {}, 0, {3, "other.Mode", {integer("mode"), integer("caption")}, {}}}, {"selected", {}, 0, {3, "other.State", {integer("key"), integer("tier"), integer("remaining"), boolean("owned")}, {"flavor", "track"}}}}}};
        ASSERT_TRUE(validate_propset_manifests({&metadata.manifest, 1}, error)) << error;
        ViewInterestMessage accepted{ViewInterestOp::accepted, {ViewKind::propset_manifest, metadata.context}, 2};
        accepted.propset_generation = 2;
        views.rows[12] = {.phase = BrowserViewPhase::live, .kind = ViewKind::propset_manifest, .request = 2, .accepted = accepted, .snapshot = metadata};
        RuleCatalogueManifestView rules{{7, 3, 1}, 77,
            {{"abilities", "other.Record", smalls::PropsetClient::toolset, LanguageID::invalid, 260, {integer("key"), integer("caption")}}}};
        const ViewTransferKey key{ViewKind::rule_catalogue_manifest, rules.context};
        ViewSnapshot rules_snapshot = rules;
        ASSERT_TRUE(install_rule_catalogue_manifests({&key, 1}, {&rules_snapshot, 1}, {&views.rule_catalogues, 1}, error)) << error;
        accepted = {ViewInterestOp::accepted, key, 3};
        accepted.catalogue_generation = rules.generation;
        views.rows[18] = {.phase = BrowserViewPhase::live, .kind = ViewKind::rule_catalogue_manifest, .request = 3, .accepted = accepted, .snapshot = rules_snapshot};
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
        clear_active_creature_spells(widget);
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
        ASSERT_TRUE(begin_browser_spells(session, views, viewport, presentation, widget, *selection, 2, 3,
            bindings, active_path, now, demand, error))
            << error;
    }
    Phase advance(std::string_view path = {})
    {
        return advance_browser_spells(session, views, viewport, presentation, widget, path.empty() ? active_path : path, ++now, demand);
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
        const auto row = std::ranges::find(views.rows, open.request, &BrowserView::request);
        ASSERT_NE(row, views.rows.end());
        const bool cancelled = row->cancelled;
        ViewInterestMessage accepted{ViewInterestOp::accepted, {open.key.kind, {7, ++subscription, 1}}, open.request, open.area};
        accepted.object = open.object;
        accepted.propset_generation = open.propset_generation;
        accepted.manifest_subscription = open.manifest_subscription;
        accepted.catalogue_generation = open.catalogue_generation;
        receive(accepted);
        if (cancelled) { return; }
        ViewSnapshot snapshot;
        if (open.key.kind == ViewKind::rule_catalogue_pages) {
            ASSERT_EQ(open.catalogue_pages.size(), 1u);
            const auto selected = open.catalogue_pages.front();
            const uint32_t first = selected.page * smalls::record_snapshot_page_limit;
            const uint32_t count = std::min(smalls::record_snapshot_page_limit, 260u - first);
            RuleCataloguePagesView pages{accepted.key.context, 77, 3, {{1, selected.page}}};
            for (uint32_t i = first; i < first + count; ++i) {
                pages.pages[0].integers.push_back(i * 3 + 2);
            }
            pages.pages[0].integers.insert(pages.pages[0].integers.end(), count, INT32_MAX);
            snapshot = std::move(pages);
        } else {
            ASSERT_EQ(open.key.kind, ViewKind::information_records);
            InformationRecordsView records{accepted.key.context, view_scope(accepted), 2, 2, 77, {}};
            for (const auto& selected : open.records) {
                auto& values = records.results.emplace_back();
                values.selection = selected;
                if (selected.view == 1) {
                    values.total = caster ? 2 : 0;
                    auto& page = values.pages.emplace_back();
                    if (caster) {
                        page.integers = {43, 71, INT32_MAX, INT32_MAX};
                        page.booleans = {1, 0};
                    }
                } else if (selected.view == 2) {
                    values.total = 2;
                    values.pages.push_back({{0, 5, INT32_MAX, INT32_MAX}});
                } else {
                    ASSERT_EQ(selected.view, 3u);
                    ASSERT_EQ(selected.arguments.size(), 2u);
                    values.total = 260;
                    for (uint32_t first = 0; first < values.total; first += smalls::record_snapshot_page_limit) {
                        const auto count = std::min(smalls::record_snapshot_page_limit, values.total - first);
                        auto& page = values.pages.emplace_back();
                        for (uint32_t i = first; i < first + count; ++i) {
                            page.integers.push_back(unknown_key && i == 0 ? INT32_MAX : i * 3 + 2);
                            page.booleans.push_back(i % 2 == 0);
                        }
                        for (uint32_t i = first; i < first + count; ++i) {
                            page.integers.push_back(i % 10);
                        }
                        page.integers.insert(page.integers.end(), count, selected.arguments[0] + 1);
                    }
                }
            }
            snapshot = std::move(records);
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
                    if (message.key.kind == ViewKind::information_records) {
                        EXPECT_EQ(demand.current.request, message.request);
                        EXPECT_EQ(widget.creature_spell_generation, demand.presentation_generation);
                        EXPECT_FALSE(demand.records[0].results.empty());
                        if (demand.current.selections.size() == 1) {
                            EXPECT_EQ(demand.phase, Phase::installed);
                            EXPECT_EQ(widget.creature_spells.status, CreatureSpellViewStatus::ready);
                            EXPECT_EQ(widget.creature_spells.selected_class, demand.current.selections[0].arguments[1]);
                            EXPECT_EQ(widget.creature_spells.selected_metamagic, demand.current.selections[0].arguments[0]);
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
        for (size_t i = 0; i < 2000; ++i) {
            const auto phase = advance();
            ASSERT_NE(phase, Phase::failed) << demand.diagnostic;
            ASSERT_NE(phase, Phase::reset_required) << demand.diagnostic;
            pump();
            if (HasFatalFailure()) { return; }
            if (phase == Phase::installed && views.outgoing.empty()) { return; }
        }
        FAIL() << "Spells did not finish";
    }
    void choose(int32_t class_id, int32_t modifier)
    {
        widget.creature_spell_selection = CreatureSpellSelection{class_id, modifier};
    }
};

TEST_F(ClientBrowserSpells, PublishesCompleteRowsBeforeAppliedAndKeepsFiltersLocal)
{
    begin(owner);
    EXPECT_EQ(widget.creature_spells.diagnostic, "Loading spells...");
    EXPECT_TRUE(widget.creature_spells.read_only);
    finish();
    ASSERT_EQ(demand.phase, Phase::installed);
    ASSERT_EQ(widget.creature_spells.rows.size(), 260u);
    EXPECT_EQ(opens.size(), 5u); // Choices, three shared pages, selected state.
    EXPECT_EQ(opens.front().records.size(), 2u);
    EXPECT_EQ(opens.back().records.front().arguments, (std::vector<int32_t>{0, 43}));
    EXPECT_TRUE(demand.records[1].results.empty());
    const auto revision = widget.creature_spell_generation;
    const auto* rows = widget.creature_spells.rows.data();
    widget.creature_spell_query = "Spell 2";
    widget.creature_spell_level = 0;
    filter_active_creature_spells(widget);
    ASSERT_FALSE(widget.creature_spell_matches.empty());
    for (auto index : widget.creature_spell_matches) {
        EXPECT_EQ(widget.creature_spells.rows[index].level, 0);
        EXPECT_TRUE(widget.creature_spells.text_view(widget.creature_spells.rows[index].name).starts_with("Spell 2"));
    }
    for (int i = 0; i < 10; ++i) {
        EXPECT_EQ(advance(), Phase::installed);
    }
    EXPECT_EQ(widget.creature_spell_generation, revision);
    EXPECT_EQ(widget.creature_spells.rows.data(), rows);
    EXPECT_TRUE(views.outgoing.empty());
    EXPECT_EQ(opens.size(), 5u);
}

TEST_F(ClientBrowserSpells, NonCasterSkipsDefinitionsAndSelectedState)
{
    caster = false;
    begin(owner);
    finish();
    ASSERT_EQ(demand.phase, Phase::installed);
    EXPECT_EQ(opens.size(), 1u);
    EXPECT_EQ(widget.creature_spells.status, CreatureSpellViewStatus::ready);
    EXPECT_TRUE(widget.creature_spells.classes.empty());
    EXPECT_FALSE(views.rule_catalogues.complete(1));
    EXPECT_FALSE(widget.creature_spells.diagnostic.empty());
    EXPECT_EQ(advance(), Phase::installed);
}

TEST_F(ClientBrowserSpells, ReplacesSelectionWithoutRepeatingChoicesOrSharedPages)
{
    begin(owner);
    finish();
    const auto revision = widget.creature_spell_generation;
    const auto old_request = demand.current.request;
    choose(71, 5);
    ASSERT_EQ(advance(), Phase::loading);
    EXPECT_EQ(widget.creature_spells.selected_class, 43);
    EXPECT_EQ(widget.creature_spell_generation, revision);
    EXPECT_EQ(demand.current.request, old_request);
    finish();
    ASSERT_EQ(demand.phase, Phase::installed);
    EXPECT_EQ(opens.size(), 6u);
    EXPECT_EQ(opens.back().records.front().arguments, (std::vector<int32_t>{5, 71}));
    EXPECT_EQ(widget.creature_spells.selected_class, 71);
    EXPECT_EQ(widget.creature_spells.selected_metamagic, 5);
    EXPECT_FALSE(widget.creature_spells.memorizes);
    EXPECT_EQ(widget.creature_spells.rows.front().uses, 6);
    EXPECT_FALSE(widget.creature_spell_selection);
    EXPECT_EQ(std::ranges::find(views.rows, old_request, &BrowserView::request), views.rows.end());
}

TEST_F(ClientBrowserSpells, CoalescesChangesAndClosesSupersededRequestBeforeLateAcceptance)
{
    begin(owner);
    finish();
    choose(71, 0);
    ASSERT_EQ(advance(), Phase::loading);
    auto messages = drain();
    ASSERT_EQ(messages.size(), 1u);
    ViewInterestMessage late;
    const std::string_view bytes = messages[0];
    ASSERT_TRUE(decode_view_interests({&bytes, 1}, {&late, 1}, error)) << error;
    choose(43, 5);
    ASSERT_EQ(advance(), Phase::loading);
    EXPECT_TRUE(demand.closing);
    EXPECT_TRUE(std::ranges::find(views.rows, late.request, &BrowserView::request)->cancelled);
    EXPECT_EQ(widget.creature_spells.selected_class, 43);
    EXPECT_EQ(widget.creature_spells.selected_metamagic, 0);
    send(late);
    pump();
    finish();
    ASSERT_EQ(demand.phase, Phase::installed);
    EXPECT_EQ(opens.size(), 7u);
    EXPECT_EQ(widget.creature_spells.selected_class, 43);
    EXPECT_EQ(widget.creature_spells.selected_metamagic, 5);
    EXPECT_TRUE(std::ranges::none_of(applied, [&](const auto& row) { return row.request == late.request; }));
}

TEST_F(ClientBrowserSpells, RevertingPendingSelectionPreservesInstalledRowsWithoutRefetch)
{
    begin(owner);
    finish();
    const auto revision = widget.creature_spell_generation;
    choose(71, 5);
    ASSERT_EQ(advance(), Phase::loading);
    pump();
    choose(43, 0);
    finish();
    EXPECT_EQ(demand.phase, Phase::installed);
    EXPECT_EQ(opens.size(), 6u);
    EXPECT_EQ(widget.creature_spell_generation, revision);
    EXPECT_FALSE(widget.creature_spell_selection);
}

TEST_F(ClientBrowserSpells, InvalidReplacementPreservesCurrentDemandAndWidget)
{
    begin(owner);
    finish();
    const auto revision = widget.creature_spell_generation;
    const auto request = demand.current.request;
    auto invalid = bindings;
    invalid.back().source = "missing";
    const auto selection = capture_browser_area_selection(session, views, viewport, presentation, "selected.caf.json", other);
    ASSERT_TRUE(selection);
    EXPECT_FALSE(begin_browser_spells(session, views, viewport, presentation, widget, *selection, 2, 3,
        invalid, "selected.caf.json", now, demand, error));
    EXPECT_EQ(widget.creature_spell_generation, revision);
    EXPECT_EQ(demand.current.request, request);
    EXPECT_EQ(viewport.active_object(), owner);
    EXPECT_TRUE(views.outgoing.empty());
}

TEST_F(ClientBrowserSpells, ReplacingOwnerReusesSharedDefinitionsAndClearsOldRows)
{
    begin(owner);
    finish();
    begin(other);
    EXPECT_TRUE(widget.creature_spells.rows.empty());
    EXPECT_EQ(widget.creature_spells.object, other);
    pump();
    finish();
    EXPECT_EQ(demand.phase, Phase::installed);
    EXPECT_EQ(opens.size(), 7u);
    EXPECT_EQ(opens.back().records.front().owner, other);
    EXPECT_TRUE(views.rule_catalogues.complete(1));
}

TEST_F(ClientBrowserSpells, CancelBeforeAcceptanceClosesLateIdentityAndDoesNotDownload)
{
    begin(owner);
    ASSERT_EQ(advance(), Phase::loading);
    ASSERT_TRUE(cancel_browser_spells(session, views, widget, now, demand, error)) << error;
    pump(); // Delayed open/acceptance must queue a close, not a transfer.
    pump();
    EXPECT_EQ(demand.phase, Phase::idle);
    EXPECT_EQ(widget.creature_spells.object, ObjectHandle{});
    EXPECT_TRUE(senders.empty());
    EXPECT_TRUE(views.outgoing.empty());
    EXPECT_TRUE(std::ranges::none_of(views.rows, [](const auto& row) { return row.kind == ViewKind::information_records; }));
}

TEST_F(ClientBrowserSpells, UnknownStateKeysFailWithoutPublishingAndReleaseOwnedRows)
{
    unknown_key = true;
    begin(owner);
    for (size_t i = 0; i < 1000 && demand.phase == Phase::loading; ++i) {
        advance();
        pump();
        if (HasFatalFailure()) { return; }
    }
    EXPECT_EQ(demand.phase, Phase::failed) << demand.diagnostic;
    EXPECT_FALSE(demand.diagnostic.empty());
    EXPECT_EQ(widget.creature_spells.object, ObjectHandle{});
    EXPECT_TRUE(demand.records[0].results.empty());
    EXPECT_TRUE(views.rule_catalogues.complete(1));
    EXPECT_TRUE(std::ranges::none_of(applied, [&](const auto& row) { return row.request == opens.back().request; }));
}

TEST_F(ClientBrowserSpells, InvalidatedParentClearsConsumerAndDoesNotRetry)
{
    begin(owner);
    finish();
    views.rows[0].phase = BrowserViewPhase::invalid;
    EXPECT_EQ(advance(), Phase::failed) << demand.diagnostic;
    EXPECT_EQ(widget.creature_spells.object, ObjectHandle{});
    const auto count = opens.size();
    pump();
    EXPECT_EQ(advance(), Phase::failed);
    EXPECT_EQ(opens.size(), count);
}

TEST_F(ClientBrowserSpells, SessionRestartDoesNotCloseReusedRequestIdentity)
{
    begin(owner);
    finish();
    ++session.generation;
    ++views.generation;
    EXPECT_EQ(advance(), Phase::failed);
    EXPECT_TRUE(views.outgoing.empty());
    EXPECT_EQ(widget.creature_spells.object, ObjectHandle{});
}

TEST_F(ClientBrowserSpells, CleanupPreservesAnotherWidgetRevision)
{
    begin(owner);
    finish();
    auto replacement = widget.creature_spells;
    replacement.object = other;
    publish_creature_spells(widget, std::move(replacement));
    const auto revision = widget.creature_spell_generation;
    EXPECT_EQ(advance(), Phase::failed);
    EXPECT_EQ(widget.creature_spell_generation, revision);
    EXPECT_EQ(widget.creature_spells.object, other);
    EXPECT_EQ(widget.creature_spells.rows.size(), 260u);
}

TEST_F(ClientBrowserSpells, WaitingForCapacityAndAcceptanceHasBoundedLease)
{
    begin(owner);
    views.outgoing.emplace_back("occupied");
    now += view_transfer_lease_ms;
    EXPECT_EQ(advance(), Phase::failed);
    EXPECT_EQ(demand.diagnostic.find("timed out") != std::string::npos, true);
    views.outgoing.clear();
    begin(owner);
    ASSERT_EQ(advance(), Phase::loading);
    drain(); // No acceptance follows this request.
    now += view_transfer_lease_ms;
    EXPECT_EQ(advance(), Phase::failed);
    EXPECT_EQ(widget.creature_spells.object, ObjectHandle{});
}

TEST_F(ClientBrowserSpells, FullCloseQueueRequiresResetAndReleasesWidget)
{
    begin(owner);
    finish();
    while (views.outgoing.size() < views.rows.size()) {
        views.outgoing.emplace_back("occupied");
    }
    EXPECT_FALSE(cancel_browser_spells(session, views, widget, now, demand, error));
    EXPECT_EQ(demand.phase, Phase::reset_required);
    EXPECT_EQ(widget.creature_spells.object, ObjectHandle{});
    EXPECT_FALSE(cancel_browser_spells(session, views, widget, now, demand, error));
}

TEST_F(ClientBrowserSpells, SupersedingReceivingStateIgnoresAnInFlightChunk)
{
    begin(owner);
    finish();
    choose(71, 0);
    ASSERT_EQ(advance(), Phase::loading);
    pump(); // Accepted and begin received; the transfer pump creates chunk requests.
    const auto pending = demand.pending.request;
    const auto row = std::ranges::find(views.rows, pending, &BrowserView::request);
    ASSERT_NE(row, views.rows.end());
    ASSERT_EQ(row->phase, BrowserViewPhase::receiving);
    const auto messages = drain();
    ASSERT_EQ(messages.size(), 1u);
    const std::string_view bytes = messages[0];
    ViewTransferMessage request, reply;
    ASSERT_TRUE(decode_view_transfers({&bytes, 1}, {&request, 1}, error)) << error;
    choose(43, 5);
    ASSERT_EQ(advance(), Phase::loading);
    EXPECT_TRUE(demand.closing);
    EXPECT_EQ(row->phase, BrowserViewPhase::closing);
    const auto sender = std::ranges::find(senders, request.key, [](const auto& value) { return value.begin.key; });
    ASSERT_NE(sender, senders.end());
    ViewTransferStatus status;
    ASSERT_TRUE(handle_view_requests({&*sender, 1}, {&request, 1}, {&reply, 1}, {&status, 1}, now));
    ASSERT_NE(reply.op, ViewTransferOp::none);
    receive(reply); // Late bytes cannot install or restart the cancelled request.
    finish();
    EXPECT_EQ(demand.phase, Phase::installed);
    EXPECT_EQ(widget.creature_spells.selected_metamagic, 5);
    EXPECT_TRUE(std::ranges::none_of(applied, [&](const auto& value) { return value.request == pending; }));
}

TEST_F(ClientBrowserSpells, UnofferedSelectionDoesNotReachTheNetwork)
{
    begin(owner);
    finish();
    const auto count = opens.size();
    choose(999, 0);
    EXPECT_EQ(advance(), Phase::failed);
    EXPECT_NE(demand.diagnostic.find("class 999"), std::string::npos);
    pump();
    EXPECT_EQ(opens.size(), count);
}

TEST_F(ClientBrowserSpells, ChangedRulesManifestInvalidatesInstalledRows)
{
    begin(owner);
    finish();
    views.rows[18].phase = BrowserViewPhase::invalid;
    EXPECT_EQ(advance(), Phase::failed);
    EXPECT_EQ(widget.creature_spells.object, ObjectHandle{});
    EXPECT_TRUE(demand.records[0].results.empty());
}

TEST_F(ClientBrowserSpells, MismatchedReadyResponseIsNeverPublishedOrAcknowledged)
{
    begin(owner);
    finish();
    const auto revision = widget.creature_spell_generation;
    choose(71, 5);
    for (size_t i = 0; i < 1000; ++i) {
        ASSERT_EQ(advance(), Phase::loading) << demand.diagnostic;
        pump();
        ASSERT_FALSE(HasFatalFailure());
        const auto row = std::ranges::find(views.rows, demand.pending.request, &BrowserView::request);
        if (row == views.rows.end() || row->phase != BrowserViewPhase::ready) { continue; }
        EXPECT_EQ(widget.creature_spell_generation, revision);
        EXPECT_EQ(widget.creature_spells.selected_class, 43);
        const auto request = row->request;
        auto& values = std::get<InformationRecordsView>(row->snapshot);
        values.results[0].selection.arguments[0] = 0;
        EXPECT_EQ(advance(), Phase::failed);
        pump();
        EXPECT_EQ(widget.creature_spells.object, ObjectHandle{});
        EXPECT_TRUE(std::ranges::none_of(applied, [&](const auto& value) { return value.request == request; }));
        return;
    }
    FAIL() << "Selected state was not ready";
}

TEST_F(ClientBrowserSpells, StandaloneRootInstallsWithoutAreaSelectionOrAuthoredDownload)
{
    ASSERT_NO_FATAL_FAILURE(standalone(owner, ResourceType::utc, "selected.utc"));
    const auto count = kernel::objects().object_count();
    begin(owner);
    ASSERT_NO_FATAL_FAILURE(finish());
    EXPECT_EQ(widget.creature_spells.rows.size(), 260u);
    EXPECT_TRUE(widget.creature_spells.read_only);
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
    EXPECT_TRUE(widget.creature_spells.rows.empty());
}
} // namespace
