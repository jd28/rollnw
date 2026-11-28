#include "../tools/client/browser_catalogues.hpp"
#include "../tools/client/browser_module_presentation.hpp"
#include "../tools/client/browser_preview.hpp"
#include "../tools/client/browser_views.hpp"
#include "../tools/client/object_edits.hpp"

#include "../tools/ui/object_list_presentation.hpp"
#include "../tools/ui/smalls_object_properties.hpp"
#include "server_information_record_fixtures.hpp"
#include "server_propset_fixtures.hpp"
#include "server_rule_catalogue_fixtures.hpp"
#include "server_view_fixtures.hpp"
#include <nw/kernel/Kernel.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/server/view_subscriptions.hpp>

#include <nw/resources/assets.hpp>
#include <nw/smalls/runtime.hpp>
#include <nw/util/scope_exit.hpp>

#include <gtest/gtest.h>

namespace {
using namespace nw;
using namespace nw::server;
using namespace nw::toolset;

class BrowserViewsTest : public ::testing::Test {
protected:
    BrowserSession session;
    BrowserViews views;
    uint64_t now = 100, request = 0;
    std::string error;

    void SetUp() override
    {
        session.phase = BrowserPhase::ready;
        session.dependencies.world = 456;
        session.generation = 1;
        session.catalog = {{1, 4096, ResourceType::caf, "area.caf.json", "Area", "json"},
            {2, 4096, ResourceType::are, "area.are", "Legacy", "gff"}};
    }
    bool receive(std::string_view bytes)
    {
        return receive_browser_view_messages(views, std::span{&bytes, 1}, now, error);
    }
    bool receive(const BrowserMessage& message)
    {
        std::string bytes;
        EXPECT_TRUE(encode_browser_messages(std::span{&message, 1}, std::span{&bytes, 1}));
        return receive(bytes);
    }
    bool receive(const ViewInterestMessage& message)
    {
        std::string bytes;
        EXPECT_TRUE(encode_view_interests(std::span{&message, 1}, std::span{&bytes, 1}, error)) << error;
        return receive(bytes);
    }
    bool receive(const ViewTransferMessage& message)
    {
        std::string bytes;
        EXPECT_TRUE(encode_view_transfers(std::span{&message, 1}, std::span{&bytes, 1}, error)) << error;
        return receive(bytes);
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
    void discover(uint32_t capabilities = 29, uint32_t interest_revision = 0)
    {
        ASSERT_TRUE(enable_browser_views(session, views, now, error)) << error;
        ASSERT_EQ(drain().size(), 1u);
        ASSERT_TRUE(receive(BrowserMessage{.kind = BrowserMessageKind::view_capabilities,
            .world = 456,
            .generation = 1,
            .request = views.discovery_request,
            .capabilities = capabilities,
            .interest_revision = interest_revision}))
            << error;
    }
    BrowserView& row()
    {
        return *std::ranges::find(views.rows, request, &BrowserView::request);
    }
    ViewInterestMessage open(uint64_t subscription = 1, bool spatial_updates = false)
    {
        EXPECT_TRUE(open_browser_area(session, views, 1, true, now, request, error, spatial_updates)) << error;
        EXPECT_EQ(drain().size(), 1u);
        ViewInterestMessage accepted{ViewInterestOp::accepted, {ViewKind::area, {456, subscription, 12}}, request,
            view_test::area().view.area, true};
        accepted.spatial_updates = spatial_updates;
        return accepted;
    }
    ViewInterestMessage inspect(uint64_t subscription = 2)
    {
        const auto source = view_test::inspections();
        std::vector<ObjectInspectionSelection> selections;
        for (const auto& view : source.views) {
            selections.push_back(view.selection);
        }
        EXPECT_TRUE(open_browser_inspections(session, views, views.rows[0].request, selections, now, request, error)) << error;
        const auto output = drain();
        EXPECT_EQ(output.size(), 1u);
        if (output.empty()) { return {}; }
        const std::string_view bytes = output[0];
        ViewInterestMessage open;
        EXPECT_TRUE(decode_view_interests(std::span{&bytes, 1}, std::span{&open, 1}, error)) << error;
        EXPECT_EQ(open.inspections, selections);
        open.op = ViewInterestOp::accepted;
        open.key.context.subscription = subscription;
        open.key.context.sequence = 12;
        open.inspections.clear();
        return open;
    }
    ViewInterestMessage lists(uint64_t subscription = 2, bool large = false)
    {
        const auto source = view_test::lists(large);
        const auto& selection = source.pages[0].selection;
        EXPECT_TRUE(open_browser_lists(session, views, views.rows[0].request, std::span{&selection, 1}, now, request, error)) << error;
        const auto output = drain();
        EXPECT_EQ(output.size(), 1u);
        if (output.empty()) { return {}; }
        const std::string_view bytes = output[0];
        ViewInterestMessage open;
        EXPECT_TRUE(decode_view_interests(std::span{&bytes, 1}, std::span{&open, 1}, error)) << error;
        EXPECT_EQ(open.source_sequence, views.rows[0].accepted.key.context.sequence);
        EXPECT_EQ(open.lists, std::vector{selection});
        open.op = ViewInterestOp::accepted;
        open.key.context.subscription = subscription;
        open.key.context.sequence = open.source_sequence;
        open.source_sequence = 0;
        open.lists.clear();
        return open;
    }
    ViewInterestMessage inventory(uint64_t subscription = 2)
    {
        const auto source = view_test::inventory_pages();
        std::array<WorkspaceInventorySelection, 2> selections{source.pages[0].selection, source.pages[1].selection};
        EXPECT_TRUE(open_browser_inventory_pages(session, views, views.rows[0].request, selections, now, request, error)) << error;
        const auto output = drain();
        EXPECT_EQ(output.size(), 1u);
        if (output.empty()) { return {}; }
        const std::string_view bytes = output[0];
        ViewInterestMessage open;
        EXPECT_TRUE(decode_view_interests(std::span{&bytes, 1}, std::span{&open, 1}, error)) << error;
        EXPECT_EQ(open.source_sequence, views.rows[0].accepted.key.context.sequence);
        EXPECT_EQ(open.inventory_pages, (std::vector{selections[0], selections[1]}));
        open.op = ViewInterestOp::accepted;
        open.key.context.subscription = subscription;
        open.key.context.sequence = open.source_sequence;
        open.source_sequence = 0;
        open.inventory_pages.clear();
        return open;
    }
    ViewInterestMessage icons(uint64_t page_request, uint64_t subscription, uint8_t variant = 0)
    {
        const auto source = view_test::item_icons();
        const std::array items{source.icons.items[0].item, source.icons.items[1].item};
        EXPECT_TRUE(open_browser_item_icons(session, views, page_request, variant, items, now, request, error)) << error;
        const auto output = drain();
        EXPECT_EQ(output.size(), 1u);
        if (output.empty()) { return {}; }
        const std::string_view bytes = output[0];
        ViewInterestMessage open;
        EXPECT_TRUE(decode_view_interests({&bytes, 1}, {&open, 1}, error)) << error;
        EXPECT_EQ(open.source_sequence, views.rows[0].accepted.key.context.sequence);
        EXPECT_EQ(open.icon_items, (std::vector{items[0], items[1]}));
        EXPECT_EQ(open.icon_variant, variant);
        open.op = ViewInterestOp::accepted;
        open.key.context.subscription = subscription;
        open.key.context.sequence = open.source_sequence;
        open.source_sequence = 0;
        open.icon_items.clear();
        return open;
    }
    PropsetManifestView information_source()
    {
        auto source = propset_test::manifest();
        source.manifest.views = {{"status", {{1, 1, smalls::PropsetClient::game}, {1, 2, smalls::PropsetClient::toolset}, {1, 3, smalls::PropsetClient::shared}}}};
        return source;
    }
    ViewInterestMessage information(uint64_t subscription = 2)
    {
        EXPECT_TRUE(open_browser_information(session, views, now, request, error)) << error;
        const auto output = drain();
        EXPECT_EQ(output.size(), 1);
        if (output.empty()) { return {}; }
        const std::string_view bytes = output[0];
        ViewInterestMessage accepted;
        EXPECT_TRUE(decode_view_interests({&bytes, 1}, {&accepted, 1}, error)) << error;
        EXPECT_EQ(accepted.key.kind, ViewKind::propset_manifest);
        EXPECT_EQ(accepted.area, ObjectHandle{});
        accepted.op = ViewInterestOp::accepted;
        accepted.key.context = {456, subscription, 12};
        accepted.propset_generation = 9;
        return accepted;
    }
    ViewInterestMessage live_information(uint64_t subscription = 2)
    {
        const auto accepted = information(subscription);
        auto source = information_source();
        source.context = accepted.key.context;
        transfer(accepted, source);
        install(accepted);
        (void)drain();
        return accepted;
    }
    ViewInterestMessage live_presentation_information()
    {
        const auto accepted = information(2);
        auto source = information_source();
        source.context = accepted.key.context;
        source.manifest.views[0].presentation_clients = 3;
        transfer(accepted, source);
        install(accepted);
        (void)drain();
        return accepted;
    }
    ViewInterestMessage presentations(uint64_t metadata, uint64_t subscription = 3)
    {
        const NamedInspectionSelection selected{view_test::inspections().views[0].selection.object, "status", 2};
        EXPECT_TRUE(open_browser_presentations(session, views, views.rows[0].request, metadata, {&selected, 1}, now, request, error)) << error;
        const auto output = drain();
        EXPECT_EQ(output.size(), 1);
        if (output.empty()) { return {}; }
        const std::string_view bytes = output[0];
        ViewInterestMessage accepted;
        EXPECT_TRUE(decode_view_interests({&bytes, 1}, {&accepted, 1}, error)) << error;
        EXPECT_EQ(accepted.information, std::vector{selected});
        accepted.op = ViewInterestOp::accepted;
        accepted.key.context = {456, subscription, accepted.source_sequence};
        accepted.source_sequence = 0;
        accepted.information.clear();
        return accepted;
    }
    InspectionViewSnapshot presentation_source(const ViewInterestMessage& accepted)
    {
        return {accepted.key.context, accepted.area, {}, accepted.propset_generation, accepted.manifest_subscription,
            {{row().information_selections[0], {{"Progression", "Rank", "seventh"}}}}};
    }
    ViewInterestMessage propsets(uint64_t metadata, uint64_t subscription = 3,
        smalls::PropsetClient client = smalls::PropsetClient::toolset, uint64_t catalogue_generation = 0)
    {
        const auto source = propset_test::request();
        EXPECT_FALSE(source.fields.empty());
        if (source.fields.empty()) { return {}; }
        const PropsetViewSelection selected{source.fields.front().target.owner, 1, client};
        EXPECT_TRUE(open_browser_propsets(session, views, views.rows[0].request, metadata,
            {&selected, 1}, now, request, error, catalogue_generation))
            << error;
        const auto output = drain();
        EXPECT_EQ(output.size(), 1);
        if (output.empty()) { return {}; }
        const std::string_view bytes = output[0];
        ViewInterestMessage accepted;
        EXPECT_TRUE(decode_view_interests({&bytes, 1}, {&accepted, 1}, error)) << error;
        EXPECT_EQ(accepted.propset_fields, row().propset_selection.fields);
        EXPECT_EQ(accepted.propset_generation, 9);
        EXPECT_EQ(accepted.catalogue_generation, catalogue_generation);
        accepted.op = ViewInterestOp::accepted;
        accepted.key.context = {456, subscription, accepted.source_sequence};
        accepted.propset_fields.clear();
        accepted.source_sequence = 0;
        return accepted;
    }
    PropsetBaselineView propset_source(const ViewInterestMessage& accepted,
        smalls::PropsetClient client = smalls::PropsetClient::toolset)
    {
        auto source = propset_test::baseline();
        source.context = accepted.key.context;
        source.baseline.catalogue_generation = accepted.catalogue_generation;
        if (client == smalls::PropsetClient::toolset) {
            source.baseline.fields.erase(source.baseline.fields.begin());
            source.baseline.booleans.clear();
        } else {
            source.baseline.fields.erase(source.baseline.fields.begin() + 1);
            source.baseline.integers.clear();
        }
        return source;
    }
    ViewInterestMessage module(uint64_t subscription = 1, LanguageID language = LanguageID::french)
    {
        EXPECT_TRUE(open_browser_module(session, views, language, now, request, error)) << error;
        const auto output = drain();
        EXPECT_EQ(output.size(), 1u);
        if (output.empty()) { return {}; }
        const std::string_view bytes = output[0];
        BrowserMessage sent;
        EXPECT_TRUE(decode_browser_messages(std::span{&bytes, 1}, std::span{&sent, 1}));
        EXPECT_EQ(sent.kind, BrowserMessageKind::module_open);
        EXPECT_EQ(sent.language, static_cast<uint32_t>(language));
        ViewInterestMessage accepted{ViewInterestOp::accepted, {ViewKind::module, {456, subscription, 12}}, request};
        accepted.module = view_test::module().view.selection.object;
        return accepted;
    }
    ViewInterestMessage variables(uint64_t parent_request, uint64_t subscription, uint32_t first = 0, uint32_t count = 128)
    {
        const auto parent = std::ranges::find(views.rows, parent_request, &BrowserView::request);
        EXPECT_NE(parent, views.rows.end());
        if (parent == views.rows.end()) { return {}; }
        const auto scope = view_scope(parent->accepted);
        const ScalarVariableSelection selection{scope, first, count};
        EXPECT_TRUE(open_browser_variables(session, views, parent_request, {&selection, 1}, now, request, error)) << error;
        const auto output = drain();
        EXPECT_EQ(output.size(), 1u);
        if (output.empty()) { return {}; }
        const std::string_view bytes = output[0];
        ViewInterestMessage open;
        EXPECT_TRUE(decode_view_interests({&bytes, 1}, {&open, 1}, error)) << error;
        EXPECT_EQ(open.source_sequence, parent->accepted.key.context.sequence);
        EXPECT_EQ(open.variables, std::vector{selection});
        open.op = ViewInterestOp::accepted;
        open.key.context.subscription = subscription;
        open.key.context.sequence = open.source_sequence;
        open.source_sequence = 0;
        open.variables.clear();
        return open;
    }
    void transfer(const ViewInterestMessage& accepted, const ViewSnapshot& source, bool valid = true)
    {
        ASSERT_TRUE(receive(accepted)) << error;
        ViewSendState sender;
        ASSERT_TRUE(prepare_view_sends(std::span{&source, 1}, std::span{&sender, 1}, now, error)) << error;
        ASSERT_TRUE(receive(sender.begin)) << error;
        while (sender.phase == ViewTransferPhase::active) {
            const auto output = drain();
            ASSERT_EQ(output.size(), 1u);
            const std::string_view bytes = output[0];
            ViewTransferMessage pull, reply;
            ASSERT_TRUE(decode_view_transfers(std::span{&bytes, 1}, std::span{&pull, 1}, error)) << error;
            ViewTransferStatus status;
            ASSERT_TRUE(handle_view_requests(std::span{&sender, 1}, std::span{&pull, 1}, std::span{&reply, 1}, std::span{&status, 1}, now));
            if (reply.op != ViewTransferOp::none) {
                const bool received = receive(reply);
                if (!received) {
                    EXPECT_FALSE(valid) << error;
                    return;
                }
                // Complete receipt is still not ready until its final receipt is emitted.
                EXPECT_EQ(row().phase, BrowserViewPhase::receiving);
                EXPECT_FALSE(install_browser_views(views, std::span{&request, 1}, now, error));
                if (accepted.key.kind == ViewKind::inspections) {
                    std::array<ObjectDetailsSnapshot, 2> presentation;
                    EXPECT_FALSE(build_browser_inspection_details(views, request, presentation, error));
                } else if (accepted.key.kind == ViewKind::lists) {
                    ObjectListPresentation presentation;
                    EXPECT_FALSE(build_browser_list_presentations(views, request, std::span{&presentation, 1}, error));
                } else if (accepted.key.kind == ViewKind::variables) {
                    ObjectVariablePagePresentation presentation;
                    EXPECT_FALSE(build_browser_variable_presentations(views, request, {&presentation, 1}, error));
                } else if (accepted.key.kind == ViewKind::inventory_pages) {
                    std::vector<WorkspaceInventoryPage> pages;
                    EXPECT_FALSE(build_browser_inventory_pages(views, request, pages, error));
                } else if (accepted.key.kind == ViewKind::item_icons) {
                    WorkspaceItemIcons icons;
                    EXPECT_FALSE(build_browser_item_icons(views, request, icons, error));
                }
            }
            ++now;
        }
        EXPECT_TRUE(valid);
        ASSERT_EQ(row().phase, BrowserViewPhase::ready);
    }
    void download(const ViewInterestMessage& accepted, bool large = false)
    {
        if (accepted.key.kind == ViewKind::area) {
            auto source = view_test::area(large);
            source.context = accepted.key.context;
            transfer(accepted, source);
        } else if (accepted.key.kind == ViewKind::lists) {
            auto source = view_test::lists(large);
            source.context = accepted.key.context;
            transfer(accepted, source);
        } else if (accepted.key.kind == ViewKind::inventory_pages) {
            auto source = view_test::inventory_pages();
            source.context = accepted.key.context;
            transfer(accepted, source);
        } else if (accepted.key.kind == ViewKind::item_icons) {
            auto source = view_test::item_icons();
            source.context = accepted.key.context;
            source.icons.variant = row().icon_variant;
            transfer(accepted, source);
        } else if (accepted.key.kind == ViewKind::module) {
            auto source = view_test::module(large);
            source.context = accepted.key.context;
            source.view.selection.language = row().language;
            transfer(accepted, source);
        } else if (accepted.key.kind == ViewKind::variables) {
            auto source = view_test::variables(large, accepted.module != ObjectHandle{});
            source.context = accepted.key.context;
            auto& page = source.pages[0];
            page.selection = row().variable_selections[0];
            page.rows.erase(page.rows.begin(), page.rows.begin() + page.selection.first);
            page.rows.resize(std::min(page.rows.size(), static_cast<size_t>(page.selection.count)));
            transfer(accepted, source);
        } else {
            auto source = view_test::inspections(large);
            source.context = accepted.key.context;
            transfer(accepted, source);
        }
    }
    void live_area()
    {
        const auto accepted = open();
        download(accepted);
        install(accepted);
        (void)drain();
    }
    void install(const ViewInterestMessage& accepted)
    {
        ASSERT_TRUE(install_browser_views(views, std::span{&request, 1}, now, error)) << error;
        auto applied = accepted;
        applied.op = ViewInterestOp::applied;
        ASSERT_TRUE(receive(applied)) << error;
    }
    void updating_area()
    {
        discover(read_area_views | read_toolset_views | read_inspection_views, view_interest_version);
        auto accepted = open(1, true);
        auto source = view_test::area();
        ViewObject object;
        object.object = ObjectHandle{ObjectID{2}, ObjectType::placeable, 1};
        source.view.objects.push_back(object);
        transfer(accepted, source);
        install(accepted);
        (void)drain();
    }
    ViewInterestMessage spatial_acceptance()
    {
        auto accepted = row().accepted;
        accepted.key.kind = ViewKind::area_spatial_delta;
        accepted.key.context.sequence += 2;
        accepted.spatial_updates = false;
        return accepted;
    }
    AreaSpatialDelta spatial_delta(const ViewInterestMessage& accepted)
    {
        const auto& area = std::get<AreaViewSnapshot>(row().snapshot);
        return {accepted.key.context, area.context.sequence, area.view.area,
            {{area.view.objects[0].object, {5, 6, 7}, {0, 1, 0}, {1, 1, 1}}}};
    }
    std::string installed_bytes()
    {
        ViewSendState sender;
        EXPECT_TRUE(prepare_view_sends({&row().snapshot, 1}, {&sender, 1}, now, error)) << error;
        return sender.bytes;
    }
    void area_update_transfer(const ViewInterestMessage& accepted, ViewSnapshot source, bool valid = true)
    {
        const auto prior = installed_bytes();
        ASSERT_TRUE(receive(accepted)) << error;
        ViewSendState sender;
        ASSERT_TRUE(prepare_view_sends({&source, 1}, {&sender, 1}, now, error)) << error;
        ASSERT_TRUE(receive(sender.begin)) << error;
        while (sender.phase == ViewTransferPhase::active) {
            const auto output = drain();
            ASSERT_EQ(output.size(), 1u);
            const std::string_view bytes = output[0];
            ViewTransferMessage pull, reply;
            ASSERT_TRUE(decode_view_transfers({&bytes, 1}, {&pull, 1}, error)) << error;
            ViewTransferStatus status;
            ASSERT_TRUE(handle_view_requests({&sender, 1}, {&pull, 1}, {&reply, 1}, {&status, 1}, now));
            if (reply.op != ViewTransferOp::none) {
                if (!receive(reply)) {
                    EXPECT_FALSE(valid) << error;
                    EXPECT_EQ(installed_bytes(), prior);
                    return;
                }
                EXPECT_EQ(views.area_updates[0].phase, BrowserViewPhase::receiving);
                EXPECT_EQ(row().phase, BrowserViewPhase::live);
                EXPECT_EQ(installed_bytes(), prior);
            }
            ++now;
        }
        EXPECT_TRUE(valid);
        EXPECT_EQ(views.area_updates[0].phase, BrowserViewPhase::ready);
        EXPECT_EQ(installed_bytes(), prior);
        EXPECT_TRUE(drain().empty()); // Receipt is never an installation acknowledgement.
    }
    ViewInterestMessage accepted_open()
    {
        const auto output = drain();
        EXPECT_EQ(output.size(), 1u);
        if (output.size() != 1) { return {}; }
        const std::string_view wire = output[0];
        ViewInterestMessage open;
        EXPECT_TRUE(decode_view_interests({&wire, 1}, {&open, 1}, error)) << error;
        ViewInterestMessage accepted{ViewInterestOp::accepted,
            {open.key.kind, {456, views.last_subscription + 1, open.source_sequence}}, open.request, open.area};
        accepted.module = open.module;
        accepted.object = open.object;
        accepted.propset_generation = open.propset_generation;
        accepted.manifest_subscription = open.manifest_subscription;
        accepted.catalogue_generation = open.catalogue_generation;
        accepted.icon_variant = open.icon_variant;
        return accepted;
    }
    uint32_t add_object(ResourceType::type type = ResourceType::uti, std::string format = "json")
    {
        const auto id = static_cast<uint32_t>(session.catalog.size() + 1);
        session.catalog.push_back({id, 4096, static_cast<uint32_t>(type), "selected." + std::string{ResourceType::to_string(type)} + ".json", "Selected", std::move(format)});
        return id;
    }
    ViewInterestMessage object_root(uint32_t resource)
    {
        EXPECT_TRUE(open_browser_object(session, views, resource, now, request, error)) << error;
        const auto output = drain();
        EXPECT_EQ(output.size(), 1u);
        if (output.size() != 1) { return {}; }
        const std::string_view bytes = output[0];
        BrowserMessage sent;
        EXPECT_TRUE(decode_browser_messages({&bytes, 1}, {&sent, 1}));
        EXPECT_EQ(sent.kind, BrowserMessageKind::object_open);
        EXPECT_EQ(sent.resource, resource);
        ViewInterestMessage accepted{ViewInterestOp::accepted, {ViewKind::object, {456, views.last_subscription + 1, 12}}, request};
        accepted.object = ObjectHandle{ObjectID{resource + 100}, row().expected_type, 1};
        return accepted;
    }
    ViewInterestMessage live_object_root(uint32_t resource)
    {
        const auto accepted = object_root(resource);
        transfer(accepted, ObjectViewSnapshot{accepted.key.context, accepted.object, resource, 1});
        install(accepted);
        (void)drain();
        return accepted;
    }
};

TEST_F(BrowserViewsTest, StandaloneRootsRetainIndependentIdentityForAllCatalogTypes)
{
    discover(view_read_capabilities_mask);
    live_area();
    const auto native_count = kernel::objects().object_count();
    const std::array types{ResourceType::utc, ResourceType::utd, ResourceType::ute, ResourceType::uti,
        ResourceType::utp, ResourceType::uts, ResourceType::utm, ResourceType::utt, ResourceType::utw};
    std::vector<ViewInterestMessage> roots;
    for (const auto type : types) {
        roots.push_back(live_object_root(add_object(type)));
        for (const auto& root : roots) {
            const auto* identity = browser_object(views, root.request);
            ASSERT_NE(identity, nullptr);
            EXPECT_EQ(identity->object, root.object);
        }
        EXPECT_EQ(views.rows[0].phase, BrowserViewPhase::live);
    }
    EXPECT_EQ(kernel::objects().object_count(), native_count);
    const auto first = roots.front().request;
    ASSERT_TRUE(close_browser_views(views, {&first, 1}, now, error)) << error;
    EXPECT_EQ(browser_object(views, first), nullptr);
    for (size_t i = 1; i < roots.size(); ++i) {
        EXPECT_NE(browser_object(views, roots[i].request), nullptr);
    }
    EXPECT_EQ(views.rows[0].phase, BrowserViewPhase::live);
}

TEST_F(BrowserViewsTest, StandaloneRootsShareOverflowCapacityAndRejectInvalidOpensAtomically)
{
    const auto resource = add_object();
    discover(view_read_capabilities_mask);
    uint64_t output = 999;
    const auto sequence = session.sequence;
    for (uint32_t bad : {0u, 1u, 2u, 4u}) {
        EXPECT_FALSE(open_browser_object(session, views, bad, now, output, error));
    }
    for (const auto format : {"tiles", "raw", "gff", "future-binary"}) {
        session.catalog.back().format = format;
        EXPECT_FALSE(open_browser_object(session, views, resource, now, output, error));
    }
    session.catalog.back().format = "json";
    views.capabilities &= ~read_object_views;
    EXPECT_FALSE(open_browser_object(session, views, resource, now, output, error));
    views.capabilities |= read_object_views;
    ++session.generation;
    EXPECT_FALSE(open_browser_object(session, views, resource, now, output, error));
    --session.generation;
    EXPECT_EQ(output, 999u);
    EXPECT_EQ(session.sequence, sequence);
    EXPECT_TRUE(views.outgoing.empty());
    // Existing retained grid/Store rows consume the same capacity.
    for (size_t i = 20; i < views.rows.size() - 1; ++i) {
        views.rows[i].phase = BrowserViewPhase::live;
        views.rows[i].kind = ViewKind::inventory_pages;
    }
    const auto root = live_object_root(resource);
    EXPECT_EQ(views.rows.back().request, root.request);
    EXPECT_FALSE(open_browser_object(session, views, resource, now, output, error));
    EXPECT_EQ(output, 999u);
    EXPECT_TRUE(browser_views_waiting(views, ViewKind::object));
    EXPECT_NE(browser_object(views, root.request), nullptr);
}

TEST_F(BrowserViewsTest, StandaloneIdentityRejectsWrongTypesDocumentsHandlesAndControls)
{
    discover(view_read_capabilities_mask);
    const auto resource = add_object();
    const auto saved = views;
    const auto sequence = session.sequence;
    for (int mode = 0; mode < 3; ++mode) {
        views = saved;
        session.sequence = sequence;
        const auto accepted = object_root(resource);
        auto wrong_type = accepted;
        wrong_type.object.type = ObjectType::creature;
        EXPECT_FALSE(receive(wrong_type));
        EXPECT_EQ(row().phase, BrowserViewPhase::opening);
        ObjectViewSnapshot snapshot{accepted.key.context, accepted.object, resource, 1};
        if (mode == 0) { ++snapshot.document; }
        if (mode == 1) { ++snapshot.object.version; }
        if (mode < 2) {
            transfer(accepted, snapshot, false);
            EXPECT_EQ(browser_object(views, accepted.request), nullptr);
        } else {
            transfer(accepted, snapshot);
            install(accepted);
            auto changed = accepted;
            changed.op = ViewInterestOp::resync;
            changed.status = ViewInterestStatus::stale;
            ++changed.object.version;
            EXPECT_FALSE(receive(changed));
            EXPECT_EQ(row().phase, BrowserViewPhase::live);
            EXPECT_NE(browser_object(views, accepted.request), nullptr);
        }
    }
}

TEST_F(BrowserViewsTest, StandaloneCancellationAndCatalogFailurePreserveOtherRoots)
{
    discover(view_read_capabilities_mask);
    const auto resource = add_object();
    const auto kept = live_object_root(resource);
    const auto pending = object_root(resource);
    ASSERT_TRUE(close_browser_views(views, {&pending.request, 1}, now, error));
    EXPECT_TRUE(drain().empty());
    ASSERT_TRUE(receive(pending)) << error;
    EXPECT_EQ(row().phase, BrowserViewPhase::closing);
    const auto messages = drain();
    ASSERT_EQ(messages.size(), 1u);
    ViewInterestMessage close;
    const std::string_view wire = messages[0];
    ASSERT_TRUE(decode_view_interests({&wire, 1}, {&close, 1}, error));
    EXPECT_EQ(close.op, ViewInterestOp::close);
    EXPECT_EQ(close.object, pending.object);
    close.op = ViewInterestOp::closed;
    ASSERT_TRUE(receive(close));
    EXPECT_NE(browser_object(views, kept.request), nullptr);
    const auto failed = object_root(resource);
    BrowserMessage response{.kind = BrowserMessageKind::object_failed, .world = 456, .generation = 1, .request = failed.request, .resource = resource + 1, .status = uint32_t(ViewInterestStatus::unavailable)};
    EXPECT_FALSE(receive(response));
    response.resource = resource;
    ASSERT_TRUE(receive(response));
    EXPECT_EQ(row().phase, BrowserViewPhase::invalid);
    EXPECT_NE(browser_object(views, kept.request), nullptr);
}

TEST_F(BrowserViewsTest, StandaloneItemVariablesAndOwnIconRequireInstallationAndExactScope)
{
    discover(view_read_capabilities_mask);
    const auto resource = add_object();
    const auto root = object_root(resource);
    const ScalarVariableSelection variable{root.object};
    uint64_t pending = 999;
    EXPECT_FALSE(open_browser_variables(session, views, root.request, {&variable, 1}, now, pending, error));
    transfer(root, ObjectViewSnapshot{root.key.context, root.object, resource, 1});
    EXPECT_NE(browser_object(views, root.request), nullptr);
    EXPECT_FALSE(open_browser_variables(session, views, root.request, {&variable, 1}, now, pending, error));
    install(root);
    (void)drain();
    ASSERT_TRUE(open_browser_variables(session, views, root.request, {&variable, 1}, now, request, error)) << error;
    const auto selected = accepted_open();
    EXPECT_EQ(selected.object, root.object);
    EXPECT_EQ(selected.area, ObjectHandle{});
    transfer(selected, VariableViewSnapshot{selected.key.context, root.object, {{variable, 0, {}}}});
    ObjectVariablePagePresentation variables;
    ASSERT_TRUE(build_browser_variable_presentations(views, selected.request, {&variables, 1}, error)) << error;
    install(selected);
    (void)drain();
    auto foreign = root.object;
    ++foreign.version;
    EXPECT_FALSE(open_browser_item_icons(session, views, root.request, 0, {&foreign, 1}, now, pending, error));
    ASSERT_TRUE(open_browser_item_icons(session, views, root.request, 0, {&root.object, 1}, now, request, error)) << error;
    const auto icons = accepted_open();
    EXPECT_EQ(icons.object, root.object);
    auto source = view_test::item_icons();
    source.context = icons.key.context;
    source.scope = root.object;
    source.icons.items.resize(1);
    source.icons.items[0].item = root.object;
    transfer(icons, source);
    WorkspaceItemIcons layers;
    ASSERT_TRUE(build_browser_item_icons(views, request, layers, error)) << error;
    EXPECT_EQ(layers.items[0].item, root.object);
    install(icons);
    (void)drain();
    ASSERT_TRUE(close_browser_views(views, {&root.request, 1}, now, error));
    EXPECT_FALSE(build_browser_item_icons(views, icons.request, layers, error));
    EXPECT_FALSE(build_browser_variable_presentations(views, selected.request, {&variables, 1}, error));
    EXPECT_EQ(layers.items[0].item, root.object); // Failed reads preserve owned output.
}

TEST_F(BrowserViewsTest, StandaloneNamedPresentationAndRawValuesShareExistingMetadata)
{
    discover(view_read_capabilities_mask);
    const auto root = live_object_root(add_object(ResourceType::utc));
    const auto metadata = live_presentation_information();
    const NamedInspectionSelection text{root.object, "status", 2};
    ASSERT_TRUE(open_browser_presentations(session, views, root.request, metadata.request, {&text, 1}, now, request, error)) << error;
    const auto named = accepted_open();
    EXPECT_EQ(named.object, root.object);
    transfer(named, InspectionViewSnapshot{named.key.context, root.object, {}, named.propset_generation, named.manifest_subscription, {{text, {{"Status", "Rank", "seventh"}}}}});
    std::vector<NamedInspection> presentation;
    ASSERT_TRUE(build_browser_presentations(views, named.request, presentation, error)) << error;
    EXPECT_EQ(presentation[0].rows[0].value, "seventh");
    install(named);
    (void)drain();
    const PropsetViewSelection fields{root.object, 1, smalls::PropsetClient::toolset};
    ASSERT_TRUE(open_browser_propsets(session, views, root.request, metadata.request, {&fields, 1}, now, request, error)) << error;
    const auto raw = accepted_open();
    auto source = propset_source(raw);
    for (auto& field : source.baseline.fields) {
        field.target.owner = root.object;
    }
    transfer(raw, source);
    PropsetBaseline values;
    ASSERT_TRUE(build_browser_propset_values(views, raw.request, values, error)) << error;
    EXPECT_EQ(values.integers, (std::vector<int32_t>{-3, 7, 7}));
    install(raw);
    (void)drain();
    ASSERT_TRUE(close_browser_views(views, {&root.request, 1}, now, error));
    EXPECT_FALSE(build_browser_presentations(views, named.request, presentation, error));
    EXPECT_FALSE(build_browser_propset_values(views, raw.request, values, error));
    EXPECT_NE(browser_information(views, metadata.request), nullptr);
}

TEST_F(BrowserViewsTest, DiscoveryIsExplicitAndNeverOpensOrAcknowledges)
{
    EXPECT_TRUE(drain().empty());
    session.phase = BrowserPhase::assets;
    EXPECT_FALSE(enable_browser_views(session, views, now, error));
    EXPECT_EQ(session.sequence, 0u);
    session.phase = BrowserPhase::ready;
    discover();
    EXPECT_TRUE(drain().empty());
    EXPECT_TRUE(std::ranges::all_of(views.rows, [](const auto& r) { return r.phase == BrowserViewPhase::empty; }));
    EXPECT_FALSE(enable_browser_views(session, views, now, error));
    for (auto id : {0u, 3u}) {
        EXPECT_FALSE(open_browser_area(session, views, id, true, now, request, error));
    }
    ++session.generation;
    EXPECT_FALSE(open_browser_area(session, views, 1, true, now, request, error));
}

TEST_F(BrowserViewsTest, DiscoveryRetainsRevisionAndRejectsUncorrelatedChangesWithoutOpeningViews)
{
    for (const uint32_t revision : {0u, 15u, 17u, 65535u}) {
        views = {};
        discover(read_area_views, revision);
        ASSERT_FALSE(HasFatalFailure());
        EXPECT_EQ(views.interest_revision, revision);
        EXPECT_TRUE(drain().empty());
        EXPECT_TRUE(std::ranges::all_of(views.rows, [](const auto& row) { return row.phase == BrowserViewPhase::empty; }));
        BrowserMessage reply{.kind = BrowserMessageKind::view_capabilities,
            .world = views.world,
            .generation = views.generation,
            .request = views.discovery_request,
            .capabilities = read_area_views,
            .interest_revision = revision};
        ASSERT_TRUE(receive(reply)) << error;
        reply.interest_revision = revision == 17 ? 15 : 17;
        EXPECT_FALSE(receive(reply));
        EXPECT_EQ(views.interest_revision, revision);
        EXPECT_EQ(views.capabilities, read_area_views);
        ASSERT_TRUE(refresh_browser_views(session, views, now, error)) << error;
        ASSERT_EQ(drain().size(), 1u);
        reply.request = views.discovery_request;
        ASSERT_TRUE(receive(reply)) << error;
        EXPECT_EQ(views.interest_revision, reply.interest_revision);
    }
}

TEST_F(BrowserViewsTest, UnsupportedCapabilityAndRequestExhaustionRejectWithoutMutation)
{
    discover(0);
    EXPECT_FALSE(open_browser_area(session, views, 1, false, now, request, error));
    views.capabilities = 1;
    EXPECT_FALSE(open_browser_area(session, views, 1, true, now, request, error));
    session.sequence = INT64_MAX;
    EXPECT_FALSE(open_browser_area(session, views, 1, false, now, request, error));
    EXPECT_TRUE(views.outgoing.empty());
    EXPECT_EQ(request, 0u);
}

TEST_F(BrowserViewsTest, LegacyAreaAndUnsupportedFormatPairsRejectBeforeRequest)
{
    discover();
    for (const auto type : {ResourceType::are, ResourceType::caf, ResourceType::git}) {
        session.catalog[1].type = type;
        session.catalog[1].format = "binary";
        EXPECT_FALSE(open_browser_area(session, views, 2, true, now, request, error));
        EXPECT_EQ(request, 0);
        EXPECT_TRUE(views.outgoing.empty());
    }
    session.catalog[1].type = ResourceType::are;
    session.catalog[1].format = "gff";
    EXPECT_FALSE(open_browser_area(session, views, 2, true, now, request, error));
    EXPECT_EQ(request, 0u);
    EXPECT_TRUE(views.outgoing.empty());
}

TEST_F(BrowserViewsTest, LargeCompressedReceiptDoesNotApplyUntilCallerInstalls)
{
    discover();
    const auto accepted = open();
    download(accepted, true);
    ASSERT_FALSE(HasFatalFailure());
    EXPECT_TRUE(drain().empty());
    EXPECT_TRUE(std::holds_alternative<AreaViewSnapshot>(row().snapshot));
    EXPECT_TRUE(row().receiver.bytes.empty());
    ASSERT_TRUE(install_browser_views(views, std::span{&request, 1}, now, error));
    EXPECT_EQ(row().phase, BrowserViewPhase::applying);
    const auto output = drain();
    ASSERT_EQ(output.size(), 1u);
    const std::string_view bytes = output[0];
    ViewInterestMessage applied;
    ASSERT_TRUE(decode_view_interests(std::span{&bytes, 1}, std::span{&applied, 1}, error));
    EXPECT_EQ(applied.op, ViewInterestOp::applied);
    EXPECT_EQ(applied.key, accepted.key);
    ASSERT_TRUE(receive(applied));
    EXPECT_EQ(row().phase, BrowserViewPhase::live);
}

TEST_F(BrowserViewsTest, CancelBeforeAcceptanceClosesIdentityWithoutPullingData)
{
    discover();
    const auto accepted = open();
    ASSERT_TRUE(close_browser_views(views, std::span{&request, 1}, now, error));
    EXPECT_TRUE(drain().empty());
    ASSERT_TRUE(receive(accepted));
    EXPECT_EQ(row().phase, BrowserViewPhase::closing);
    ASSERT_TRUE(receive(ViewTransferMessage{ViewTransferOp::begin, accepted.key, 100}));
    EXPECT_EQ(row().receiver.phase, ViewTransferPhase::idle);
    const auto output = drain();
    ASSERT_EQ(output.size(), 1u);
    const std::string_view bytes = output[0];
    ViewInterestMessage close;
    ASSERT_TRUE(decode_view_interests(std::span{&bytes, 1}, std::span{&close, 1}, error));
    EXPECT_EQ(close.op, ViewInterestOp::close);
    close.op = ViewInterestOp::closed;
    ASSERT_TRUE(receive(close));
    EXPECT_EQ(views.rows[0].phase, BrowserViewPhase::empty);
    ASSERT_TRUE(receive(accepted)); // late acceptance cannot reopen a released slot
    EXPECT_TRUE(drain().empty());
}

TEST_F(BrowserViewsTest, ReplacementRetainsLiveInterestUntilExplicitInstallation)
{
    discover();
    const auto first = open();
    download(first);
    install(first);
    (void)drain();
    const auto second = open(2);
    uint64_t rejected = 99;
    EXPECT_FALSE(open_browser_area(session, views, 1, true, now, rejected, error));
    EXPECT_EQ(rejected, 99u);
    download(second);
    EXPECT_EQ(views.rows[0].phase, BrowserViewPhase::live);
    EXPECT_TRUE(drain().empty());
    ASSERT_TRUE(install_browser_views(views, std::span{&request, 1}, now, error));
    EXPECT_EQ(views.rows[0].phase, BrowserViewPhase::closing);
    EXPECT_TRUE(std::holds_alternative<std::monostate>(views.rows[0].snapshot));
    auto output = drain();
    ASSERT_EQ(output.size(), 2u);
    const std::array<std::string_view, 2> bytes{output[0], output[1]};
    std::array<ViewInterestMessage, 2> replies;
    ASSERT_TRUE(decode_view_interests(bytes, replies, error));
    EXPECT_EQ(replies[0].op, ViewInterestOp::applied);
    EXPECT_EQ(replies[0].key, second.key);
    EXPECT_EQ(replies[1].op, ViewInterestOp::close);
    EXPECT_EQ(replies[1].key, first.key);
}

TEST_F(BrowserViewsTest, CancelDuringTransferReleasesStagingAndPreservesLiveArea)
{
    discover();
    const auto first = open();
    download(first);
    install(first);
    (void)drain();
    const auto second = open(2);
    ASSERT_TRUE(receive(second));
    ASSERT_TRUE(receive(ViewTransferMessage{ViewTransferOp::begin, second.key, 1024 * 1024}));
    EXPECT_GE(row().receiver.bytes.capacity(), 1024 * 1024u);
    const std::array invalid{request, request};
    EXPECT_FALSE(close_browser_views(views, invalid, now, error));
    EXPECT_EQ(row().phase, BrowserViewPhase::receiving);
    ASSERT_TRUE(close_browser_views(views, std::span{&request, 1}, now, error));
    EXPECT_EQ(row().phase, BrowserViewPhase::closing);
    EXPECT_LT(row().receiver.bytes.capacity(), 1024 * 1024u);
    EXPECT_EQ(views.rows[0].phase, BrowserViewPhase::live);
    EXPECT_EQ(drain().size(), 1u);
}

TEST_F(BrowserViewsTest, ResyncIsVisibleAndRequiresExplicitReleaseAndReopen)
{
    discover();
    const auto accepted = open();
    download(accepted);
    install(accepted);
    (void)drain();
    auto resync = accepted;
    resync.op = ViewInterestOp::resync;
    resync.status = ViewInterestStatus::stale;
    ASSERT_TRUE(receive(resync));
    EXPECT_EQ(row().phase, BrowserViewPhase::invalid);
    EXPECT_FALSE(views.diagnostic.empty());
    EXPECT_TRUE(std::holds_alternative<std::monostate>(row().snapshot));
    EXPECT_FALSE(install_browser_views(views, std::span{&request, 1}, now, error));
    ASSERT_TRUE(close_browser_views(views, std::span{&request, 1}, now, error));
    EXPECT_TRUE(drain().empty());
    EXPECT_EQ(views.rows[0].phase, BrowserViewPhase::empty);
}

TEST_F(BrowserViewsTest, OnlyExplicitResyncMarksAnInvalidRootRecoverable)
{
    for (const auto op : {ViewInterestOp::resync, ViewInterestOp::rejected, ViewInterestOp::closed}) {
        views = {};
        discover();
        const auto accepted = open();
        download(accepted);
        install(accepted);
        (void)drain();
        auto reply = accepted;
        reply.op = op;
        reply.status = op == ViewInterestOp::closed ? ViewInterestStatus::ok : ViewInterestStatus::stale;
        ASSERT_TRUE(receive(reply));
        EXPECT_EQ(row().phase, BrowserViewPhase::invalid);
        EXPECT_EQ(row().resync_requested, op == ViewInterestOp::resync);
        ASSERT_TRUE(close_browser_views(views, {&request, 1}, now, error));
        EXPECT_FALSE(views.rows[0].resync_requested);
    }
}

TEST_F(BrowserViewsTest, DuplicateAcceptanceDoesNotRenewTransferLease)
{
    discover();
    const auto accepted = open();
    ASSERT_TRUE(receive(accepted));
    const auto progress = row().receiver.progress_ms;
    now += 100;
    ASSERT_TRUE(receive(accepted));
    EXPECT_EQ(row().receiver.progress_ms, progress);
    auto stale = accepted;
    ++stale.key.context.world;
    ASSERT_TRUE(receive(stale));
    EXPECT_EQ(row().accepted, accepted);
    now = progress + view_transfer_lease_ms;
    std::array<std::string, 4> output;
    EXPECT_FALSE(next_browser_view_messages(views, output, now, error));
    EXPECT_FALSE(error.empty());
}

TEST_F(BrowserViewsTest, InvalidDirectionsIdentityAndOffsetsFailExplicitly)
{
    discover();
    auto accepted = open();
    auto invalid = accepted;
    invalid.op = ViewInterestOp::applied;
    EXPECT_FALSE(receive(invalid));
    ASSERT_TRUE(receive(accepted));
    invalid = accepted;
    invalid.area = ObjectHandle::from_ull(accepted.area.to_ull() + 1);
    EXPECT_FALSE(receive(invalid));
    ASSERT_TRUE(receive(ViewTransferMessage{ViewTransferOp::begin, accepted.key, 128}));
    (void)drain();
    EXPECT_FALSE(receive(ViewTransferMessage{ViewTransferOp::request, accepted.key, 128}));
    EXPECT_EQ(row().phase, BrowserViewPhase::receiving);
    EXPECT_TRUE(std::holds_alternative<std::monostate>(row().snapshot));
}

TEST_F(BrowserViewsTest, AdvertisedSpatialSupportDoesNotAuthorizeUnrequestedModeChanges)
{
    discover(read_area_views | read_toolset_views, view_interest_version);
    const auto accepted = open();
    auto changed = accepted;
    changed.spatial_updates = true;
    const auto started = row().progress_ms;
    ++now;
    EXPECT_FALSE(receive(changed));
    EXPECT_EQ(row().phase, BrowserViewPhase::opening);
    EXPECT_EQ(row().progress_ms, started);
    EXPECT_EQ(views.last_subscription, 0u);
    EXPECT_TRUE(std::holds_alternative<std::monostate>(row().snapshot));

    download(accepted);
    install(accepted);
    ASSERT_EQ(row().phase, BrowserViewPhase::live);
    (void)drain();
    const auto installed = row().accepted.key;
    const auto progress = row().progress_ms;
    ++now;
    EXPECT_FALSE(receive(changed));
    changed.op = ViewInterestOp::applied;
    EXPECT_FALSE(receive(changed));
    EXPECT_EQ(row().phase, BrowserViewPhase::live);
    EXPECT_EQ(row().accepted.key, installed);
    EXPECT_FALSE(row().accepted.spatial_updates);
    EXPECT_EQ(row().progress_ms, progress);
    EXPECT_TRUE(drain().empty());
}

TEST_F(BrowserViewsTest, ExplicitAreaUpdateOptInRequiresAdvertisedSupport)
{
    discover(read_area_views | read_toolset_views, 0);
    const auto sequence = session.sequence;
    EXPECT_FALSE(open_browser_area(session, views, 1, true, now, request, error, true));
    EXPECT_EQ(session.sequence, sequence);
    EXPECT_EQ(request, 0u);
    EXPECT_TRUE(views.outgoing.empty());
    ASSERT_TRUE(refresh_browser_views(session, views, now, error));
    (void)drain();
    ASSERT_TRUE(receive(BrowserMessage{.kind = BrowserMessageKind::view_capabilities, .world = 456, .generation = 1, .request = views.discovery_request, .capabilities = read_area_views | read_toolset_views, .interest_revision = view_interest_version}));
    ASSERT_TRUE(open_browser_area(session, views, 1, true, now, request, error, true));
    const auto output = drain();
    ASSERT_EQ(output.size(), 1u);
    const std::string_view wire = output[0];
    BrowserMessage open;
    ASSERT_TRUE(decode_browser_messages({&wire, 1}, {&open, 1}));
    EXPECT_TRUE(open.spatial_updates);
    EXPECT_TRUE(row().accepted.spatial_updates);
}

TEST_F(BrowserViewsTest, TileReceiptAndInstallationPreserveAreaUntilExplicitHandoff)
{
    updating_area();
    // Seed the negotiated capability; production open opt-in waits for scene handoff.
    row().accepted.tile_updates = true;
    auto accepted = spatial_acceptance();
    accepted.tile_updates = false;
    accepted.key.kind = ViewKind::area_tile_delta;
    const auto before = std::get<AreaViewSnapshot>(row().snapshot);
    auto tile = before.view.tiles[0];
    tile.height += 1;
    const AreaTileDelta delta{accepted.key.context, before.context.sequence, before.view.area, {{0, tile}}};
    area_update_transfer(accepted, delta);
    ASSERT_FALSE(HasFatalFailure());
    EXPECT_EQ(std::get<AreaViewSnapshot>(row().snapshot).view, before.view);
    auto applied = accepted;
    applied.op = ViewInterestOp::applied;
    EXPECT_FALSE(receive(applied));
    ASSERT_TRUE(install_browser_area_updates(views, {&request, 1}, now, error)) << error;
    const auto& installed = std::get<AreaViewSnapshot>(row().snapshot);
    EXPECT_EQ(installed.view.tiles[0], tile);
    EXPECT_EQ(installed.view.objects, before.view.objects);
    EXPECT_EQ(installed.context, delta.context);
    EXPECT_EQ(row().phase, BrowserViewPhase::applying);
    const auto outgoing = drain();
    ASSERT_EQ(outgoing.size(), 1u);
    const std::string_view bytes = outgoing[0];
    ViewInterestMessage acknowledgement;
    ASSERT_TRUE(decode_view_interests({&bytes, 1}, {&acknowledgement, 1}, error)) << error;
    EXPECT_EQ(acknowledgement, applied);
    ASSERT_TRUE(receive(applied)) << error;
    EXPECT_EQ(row().phase, BrowserViewPhase::live);
    EXPECT_TRUE(row().accepted.tile_updates);
}

TEST_F(BrowserViewsTest, TileUpdatesRequireOptInAndRejectOutOfGridInstallation)
{
    updating_area();
    auto accepted = spatial_acceptance();
    accepted.key.kind = ViewKind::area_tile_delta;
    const auto before = installed_bytes();
    EXPECT_FALSE(receive(accepted));
    EXPECT_EQ(views.area_updates[0].phase, BrowserViewPhase::empty);
    row().accepted.tile_updates = true;
    const auto& installed = std::get<AreaViewSnapshot>(row().snapshot);
    const AreaTileDelta delta{accepted.key.context, installed.context.sequence, installed.view.area,
        {{static_cast<uint32_t>(installed.view.tiles.size()), installed.view.tiles[0]}}};
    area_update_transfer(accepted, delta);
    ASSERT_FALSE(HasFatalFailure());
    EXPECT_FALSE(install_browser_area_updates(views, {&request, 1}, now, error));
    EXPECT_EQ(installed_bytes(), before);
    EXPECT_EQ(row().phase, BrowserViewPhase::live);
    EXPECT_TRUE(drain().empty());
}

TEST_F(BrowserViewsTest, MembershipReceiptAndInstallationPreserveAreaUntilExplicitHandoff)
{
    updating_area();
    // Seed the negotiated capability; production open opt-in waits for scene handoff.
    row().accepted.tile_updates = row().accepted.membership_updates = true;
    auto accepted = spatial_acceptance();
    accepted.tile_updates = accepted.membership_updates = false;
    accepted.key.kind = ViewKind::area_membership_delta;
    const auto before = std::get<AreaViewSnapshot>(row().snapshot);
    ASSERT_FALSE(before.view.objects.empty());
    const AreaMembershipDelta delta{accepted.key.context, before.context.sequence, before.view.area,
        {before.view.objects[0].object}};
    area_update_transfer(accepted, delta);
    ASSERT_FALSE(HasFatalFailure());
    EXPECT_EQ(std::get<AreaViewSnapshot>(row().snapshot).view, before.view);
    auto applied = accepted;
    applied.op = ViewInterestOp::applied;
    EXPECT_FALSE(receive(applied));
    ASSERT_TRUE(install_browser_area_updates(views, {&request, 1}, now, error)) << error;
    const auto& installed = std::get<AreaViewSnapshot>(row().snapshot);
    EXPECT_EQ(installed.view.tiles, before.view.tiles);
    EXPECT_EQ(installed.view.objects.size(), before.view.objects.size() - 1);
    EXPECT_EQ(std::ranges::find(installed.view.objects, delta.removed[0], &ViewObject::object), installed.view.objects.end());
    EXPECT_EQ(installed.context, delta.context);
    EXPECT_EQ(row().phase, BrowserViewPhase::applying);
    const auto outgoing = drain();
    ASSERT_EQ(outgoing.size(), 1u);
    const std::string_view bytes = outgoing[0];
    ViewInterestMessage acknowledgement;
    ASSERT_TRUE(decode_view_interests({&bytes, 1}, {&acknowledgement, 1}, error)) << error;
    EXPECT_EQ(acknowledgement, applied);
    ASSERT_TRUE(receive(applied)) << error;
    EXPECT_EQ(row().phase, BrowserViewPhase::live);
    EXPECT_TRUE(row().accepted.membership_updates);
}

TEST_F(BrowserViewsTest, CombinedMembershipTilesApplyAtomicallyWithMembershipUpdates)
{
    updating_area();
    row().accepted.tile_updates = row().accepted.membership_updates = true;
    auto accepted = spatial_acceptance();
    accepted.key.kind = ViewKind::area_membership_delta;
    accepted.tile_updates = accepted.membership_updates = false;
    const auto before = std::get<AreaViewSnapshot>(row().snapshot);
    ASSERT_FALSE(before.view.objects.empty());
    AreaMembershipDelta delta{accepted.key.context, before.context.sequence, before.view.area,
        {before.view.objects[0].object}};
    delta.tiles = {{0, before.view.tiles[0]}};
    ++delta.tiles[0].tile.height;
    area_update_transfer(accepted, delta, true);
    ASSERT_EQ(views.area_updates[0].phase, BrowserViewPhase::ready);
    ASSERT_TRUE(install_browser_area_updates(views, {&request, 1}, now, error)) << error;
    const auto& after = std::get<AreaViewSnapshot>(row().snapshot);
    EXPECT_EQ(after.view.tiles[0].height, before.view.tiles[0].height + 1);
    EXPECT_EQ(after.view.objects.size(), before.view.objects.size() - 1);
    EXPECT_EQ(after.context, accepted.key.context);
}

TEST_F(BrowserViewsTest, MembershipUpdatesRequireOptInAndRejectUnknownRemoval)
{
    updating_area();
    auto accepted = spatial_acceptance();
    accepted.key.kind = ViewKind::area_membership_delta;
    const auto before = installed_bytes();
    EXPECT_FALSE(receive(accepted));
    EXPECT_EQ(views.area_updates[0].phase, BrowserViewPhase::empty);
    row().accepted.tile_updates = row().accepted.membership_updates = true;
    const auto& installed = std::get<AreaViewSnapshot>(row().snapshot);
    const AreaMembershipDelta delta{accepted.key.context, installed.context.sequence, installed.view.area,
        {ObjectHandle{ObjectID{9999}, ObjectType::item, 1}}};
    area_update_transfer(accepted, delta);
    ASSERT_FALSE(HasFatalFailure());
    EXPECT_FALSE(install_browser_area_updates(views, {&request, 1}, now, error));
    EXPECT_EQ(installed_bytes(), before);
    EXPECT_EQ(row().phase, BrowserViewPhase::live);
    EXPECT_TRUE(drain().empty());
}

TEST_F(BrowserViewsTest, SpatialReceiptPreservesInstalledAreaAndWaitsForInstallation)
{
    updating_area();
    const auto accepted = spatial_acceptance();
    const auto delta = spatial_delta(accepted);
    area_update_transfer(accepted, delta);
    ASSERT_EQ(views.area_updates[0].phase, BrowserViewPhase::ready);
    EXPECT_EQ(std::get<AreaSpatialDelta>(views.area_updates[0].snapshot), delta);
    EXPECT_EQ(row().accepted.key.context.sequence, delta.baseline);
    const auto progress = views.area_updates[0].progress_ms;
    ++now;
    ASSERT_TRUE(receive(accepted));
    EXPECT_EQ(views.area_updates[0].progress_ms, progress);
    auto applied = accepted;
    applied.op = ViewInterestOp::applied;
    EXPECT_FALSE(receive(applied));
    EXPECT_EQ(row().accepted.key.context.sequence, delta.baseline);
    EXPECT_FALSE(install_browser_views(views, {&request, 1}, now, error));
    EXPECT_TRUE(drain().empty());
    now = progress + view_transfer_lease_ms;
    std::array<std::string, 4> output;
    EXPECT_FALSE(next_browser_view_messages(views, output, now, error));
    EXPECT_NE(error.find("installation timed out"), std::string::npos);
}

TEST_F(BrowserViewsTest, SpatialReceiptRejectsWrongIdentityAndBaseline)
{
    updating_area();
    const auto accepted = spatial_acceptance();
    auto invalid = accepted;
    ++invalid.key.context.subscription;
    EXPECT_FALSE(receive(invalid));
    EXPECT_EQ(views.area_updates[0].phase, BrowserViewPhase::empty);
    invalid = accepted;
    invalid.key.context.sequence = row().accepted.key.context.sequence;
    EXPECT_FALSE(receive(invalid));
    EXPECT_EQ(views.area_updates[0].phase, BrowserViewPhase::empty);
    auto delta = spatial_delta(accepted);
    --delta.baseline;
    area_update_transfer(accepted, delta, false);
    EXPECT_EQ(views.area_updates[0].phase, BrowserViewPhase::invalid);
    EXPECT_TRUE(std::holds_alternative<std::monostate>(views.area_updates[0].snapshot));
    EXPECT_EQ(row().accepted.key.context.sequence, 12u);
    std::array<std::string, 4> output;
    EXPECT_FALSE(next_browser_view_messages(views, output, now, error));
}

TEST_F(BrowserViewsTest, SpatialPendingCancellationReleasesStagingAndClosesInstalledKey)
{
    updating_area();
    const auto accepted = spatial_acceptance();
    area_update_transfer(accepted, spatial_delta(accepted));
    const auto installed = row().accepted;
    ASSERT_TRUE(close_browser_views(views, {&request, 1}, now, error));
    EXPECT_EQ(views.area_updates[0].phase, BrowserViewPhase::empty);
    EXPECT_TRUE(std::holds_alternative<std::monostate>(views.area_updates[0].snapshot));
    const auto output = drain();
    ASSERT_EQ(output.size(), 1u);
    const std::string_view bytes = output[0];
    ViewInterestMessage close;
    ASSERT_TRUE(decode_view_interests({&bytes, 1}, {&close, 1}, error));
    EXPECT_EQ(close.op, ViewInterestOp::close);
    EXPECT_EQ(close.key, installed.key);
    EXPECT_TRUE(close.spatial_updates);
    ASSERT_TRUE(receive(accepted)); // In-flight update acceptance cannot resurrect a closing row.
    EXPECT_EQ(views.area_updates[0].phase, BrowserViewPhase::empty);
    auto closed = installed;
    closed.op = ViewInterestOp::closed;
    ASSERT_TRUE(receive(closed));
    EXPECT_EQ(views.rows[0].phase, BrowserViewPhase::empty);
}

TEST_F(BrowserViewsTest, SpatialPendingResyncAndDuplicateAcceptanceKeepBoundedLifetime)
{
    updating_area();
    const auto accepted = spatial_acceptance();
    ASSERT_TRUE(receive(accepted));
    const auto started = row().receiver.progress_ms;
    ++now;
    ASSERT_TRUE(receive(accepted));
    EXPECT_EQ(row().receiver.progress_ms, started);
    auto newer = accepted;
    ++newer.key.context.sequence;
    EXPECT_FALSE(receive(newer));
    auto resync = accepted;
    resync.op = ViewInterestOp::resync;
    resync.status = ViewInterestStatus::stale;
    ASSERT_TRUE(receive(resync));
    EXPECT_EQ(row().phase, BrowserViewPhase::invalid);
    EXPECT_EQ(views.area_updates[0].phase, BrowserViewPhase::empty);
}

TEST_F(BrowserViewsTest, SpatialPendingReceiptTimeoutNeverAdvancesInstalledSequence)
{
    updating_area();
    const auto accepted = spatial_acceptance();
    const auto prior = installed_bytes();
    ASSERT_TRUE(receive(accepted));
    const auto started = row().receiver.progress_ms;
    now = started + view_transfer_lease_ms - 1;
    ASSERT_TRUE(receive(accepted));
    EXPECT_EQ(row().receiver.progress_ms, started);
    ++now;
    std::array<std::string, 4> output;
    EXPECT_FALSE(next_browser_view_messages(views, output, now, error));
    EXPECT_EQ(installed_bytes(), prior);
    EXPECT_EQ(row().accepted.key.context.sequence, 12u);
    ASSERT_TRUE(close_browser_views(views, {&request, 1}, now, error));
    EXPECT_EQ(views.area_updates[0].phase, BrowserViewPhase::empty);
    EXPECT_EQ(row().receiver.phase, ViewTransferPhase::idle);
}

TEST_F(BrowserViewsTest, SpatialInstallationAdvancesOnlyAfterValidRowsAndControlCapacity)
{
    updating_area();
    for (int cut = 0; cut < 2; ++cut) {
        const auto accepted = spatial_acceptance();
        const auto delta = spatial_delta(accepted);
        area_update_transfer(accepted, delta);
        const auto before = installed_bytes();
        auto& staged = std::get<AreaSpatialDelta>(views.area_updates[0].snapshot);
        const auto owner = staged.objects[0].object;
        staged.objects[0].object = ObjectHandle{ObjectID{900}, ObjectType::placeable, 1};
        EXPECT_FALSE(install_browser_area_updates(views, {&request, 1}, now, error));
        EXPECT_EQ(installed_bytes(), before);
        EXPECT_TRUE(views.outgoing.empty());
        staged.objects[0].object = owner;
        views.outgoing.resize(views.rows.size(), "occupied");
        EXPECT_FALSE(install_browser_area_updates(views, {&request, 1}, now, error));
        EXPECT_EQ(installed_bytes(), before);
        EXPECT_EQ(views.outgoing.size(), views.rows.size());
        views.outgoing.clear();
        ASSERT_TRUE(install_browser_area_updates(views, {&request, 1}, now, error)) << error;
        EXPECT_EQ(row().accepted.key.context, delta.context);
        EXPECT_EQ(views.area_updates[0].phase, BrowserViewPhase::applying);
        EXPECT_EQ(row().phase, BrowserViewPhase::applying);
        auto wrong_ack = row().accepted;
        wrong_ack.op = ViewInterestOp::applied;
        EXPECT_FALSE(receive(wrong_ack));
        EXPECT_EQ(row().phase, BrowserViewPhase::applying);
        const auto& installed = std::get<AreaViewSnapshot>(row().snapshot);
        EXPECT_EQ(installed.view.objects[0].position, delta.objects[0].position);
        const auto output = drain();
        ASSERT_EQ(output.size(), 1u);
        const std::string_view bytes = output[0];
        ViewInterestMessage applied;
        ASSERT_TRUE(decode_view_interests({&bytes, 1}, {&applied, 1}, error));
        EXPECT_EQ(applied.op, ViewInterestOp::applied);
        EXPECT_EQ(applied.key, accepted.key);
        ASSERT_TRUE(receive(applied));
        EXPECT_EQ(views.area_updates[0].phase, BrowserViewPhase::live);
        EXPECT_EQ(row().phase, BrowserViewPhase::live);
        EXPECT_TRUE(std::holds_alternative<std::monostate>(views.area_updates[0].snapshot));
        ASSERT_TRUE(receive(applied));
        ASSERT_TRUE(receive(accepted));
        EXPECT_TRUE(drain().empty());
    }
}

TEST_F(BrowserViewsTest, SpatialInstallationClosesObsoleteSelectedConsumers)
{
    updating_area();
    const auto area_request = request;
    const auto inspection = inspect();
    download(inspection);
    install(inspection);
    (void)drain();
    request = area_request;
    const auto accepted = spatial_acceptance();
    area_update_transfer(accepted, spatial_delta(accepted));
    ASSERT_TRUE(install_browser_area_updates(views, {&request, 1}, now, error)) << error;
    EXPECT_EQ(views.rows[2].phase, BrowserViewPhase::closing);
    EXPECT_TRUE(std::holds_alternative<std::monostate>(views.rows[2].snapshot));
    uint64_t next = 0;
    const ObjectInspectionSelection selection{row().accepted.area};
    EXPECT_FALSE(open_browser_inspections(session, views, request, {&selection, 1}, now, next, error));
    const auto output = drain();
    ASSERT_EQ(output.size(), 2u);
    for (size_t i = 0; i < output.size(); ++i) {
        const std::string_view bytes = output[i];
        ViewInterestMessage control;
        ASSERT_TRUE(decode_view_interests({&bytes, 1}, {&control, 1}, error));
        EXPECT_EQ(control.op, i ? ViewInterestOp::applied : ViewInterestOp::close);
        EXPECT_EQ(control.key, i ? accepted.key : inspection.key);
    }
}

TEST_F(BrowserViewsTest, DiscoveryOpenReadyAndCloseLeasesExpire)
{
    for (int phase = 0; phase < 4; ++phase) {
        views = {};
        now = 100;
        ASSERT_TRUE(enable_browser_views(session, views, now, error));
        (void)drain();
        if (phase) {
            ASSERT_TRUE(receive(BrowserMessage{.kind = BrowserMessageKind::view_capabilities,
                .world = 456,
                .generation = 1,
                .request = views.discovery_request,
                .capabilities = 5}));
            const auto accepted = open();
            if (phase > 1) { download(accepted); }
            if (phase == 3) {
                ASSERT_TRUE(close_browser_views(views, std::span{&request, 1}, now, error));
                (void)drain();
            }
        }
        now += view_transfer_lease_ms;
        std::array<std::string, 4> output;
        EXPECT_FALSE(next_browser_view_messages(views, output, now, error));
    }
}

TEST_F(BrowserViewsTest, CorrelatedAreaFailureLeavesPreviousLiveAreaAvailable)
{
    discover();
    const auto first = open();
    download(first);
    install(first);
    (void)drain();
    (void)open(2);
    const BrowserMessage failed{.kind = BrowserMessageKind::area_failed,
        .world = 456,
        .generation = 1,
        .request = request,
        .resource = 1,
        .status = static_cast<uint32_t>(ViewInterestStatus::unavailable)};
    ASSERT_TRUE(receive(failed));
    EXPECT_EQ(row().phase, BrowserViewPhase::invalid);
    EXPECT_EQ(views.rows[0].phase, BrowserViewPhase::live);
    EXPECT_TRUE(receive(failed));
    EXPECT_TRUE(drain().empty());
}

TEST_F(BrowserViewsTest, SnapshotAreaMustMatchAcceptanceEvenWithValidWireAndContext)
{
    discover();
    const auto accepted = open();
    ASSERT_TRUE(receive(accepted));
    auto area = view_test::area();
    area.view.area = ObjectHandle::from_ull(area.view.area.to_ull() + 1);
    const ViewSnapshot source = area;
    ViewSendState sender;
    ASSERT_TRUE(prepare_view_sends(std::span{&source, 1}, std::span{&sender, 1}, now, error));
    ASSERT_TRUE(receive(sender.begin));
    auto output = drain();
    ASSERT_EQ(output.size(), 1u);
    const std::string_view bytes = output[0];
    ViewTransferMessage pull, reply;
    ASSERT_TRUE(decode_view_transfers(std::span{&bytes, 1}, std::span{&pull, 1}, error));
    ViewTransferStatus status;
    ASSERT_TRUE(handle_view_requests(std::span{&sender, 1}, std::span{&pull, 1}, std::span{&reply, 1}, std::span{&status, 1}, now));
    EXPECT_FALSE(receive(reply));
    EXPECT_EQ(row().phase, BrowserViewPhase::receiving);
    EXPECT_FALSE(install_browser_views(views, std::span{&request, 1}, now, error));
}

TEST_F(BrowserViewsTest, RepeatedRejectionIsHarmlessAndAtomicCloseRejectsUnknownIds)
{
    discover();
    auto rejected = open();
    rejected.op = ViewInterestOp::rejected;
    rejected.key.context.subscription = rejected.key.context.sequence = 0;
    rejected.status = ViewInterestStatus::unavailable;
    ASSERT_TRUE(receive(rejected));
    ASSERT_TRUE(receive(rejected));
    EXPECT_EQ(row().phase, BrowserViewPhase::invalid);
    const std::array ids{request, uint64_t{999}};
    EXPECT_FALSE(close_browser_views(views, ids, now, error));
    EXPECT_EQ(row().phase, BrowserViewPhase::invalid);
    EXPECT_TRUE(views.outgoing.empty());
}
} // namespace

TEST_F(BrowserViewsTest, InspectionReceiptAdaptsExistingDetailsWithoutAcknowledgingOrLookingUpObjects)
{
    discover();
    live_area();
    const auto accepted = inspect();
    std::array<ObjectDetailsSnapshot, 2> output;
    EXPECT_FALSE(build_browser_inspection_details(views, request, output, error));
    download(accepted, true);
    ASSERT_FALSE(HasFatalFailure());
    ASSERT_TRUE(build_browser_inspection_details(views, request, output, error)) << error;
    const auto fixture = view_test::inspections(true);
    for (size_t i = 0; i < output.size(); ++i) {
        EXPECT_EQ(output[i].object, fixture.views[i].selection.object);
        EXPECT_EQ(output[i].status, ObjectDetailsStatus::ready);
        for (const auto& entry : output[i].rows) {
            EXPECT_EQ(entry.editor, ObjectDetailsEditorKind::read_only);
            EXPECT_EQ(entry.field_index, UINT32_MAX);
        }
    }
    EXPECT_EQ(output[0].text_view(output[0].rows[1].value), "José");
    EXPECT_TRUE(drain().empty());
    EXPECT_EQ(row().phase, BrowserViewPhase::ready);
    const auto saved = output[0].text;
    EXPECT_FALSE(build_browser_inspection_details(views, request, std::span{output}.first(1), error));
    EXPECT_EQ(output[0].text, saved);
    install(accepted);
    EXPECT_EQ(row().phase, BrowserViewPhase::live);
    EXPECT_EQ(drain().size(), 1u);
}

TEST_F(BrowserViewsTest, InspectionOpenRejectsWithoutMutationUntilCapabilityAndLiveParentAreAvailable)
{
    discover(5);
    const ObjectInspectionSelection selection{view_test::area().view.area};
    uint64_t result = 99;
    const auto try_open = [&](uint64_t parent) {
        EXPECT_FALSE(open_browser_inspections(session, views, parent, std::span{&selection, 1}, now, result, error));
        EXPECT_EQ(result, 99u);
    };
    try_open(0);
    live_area();
    const auto parent = request;
    try_open(parent);
    views.capabilities = 13;
    try_open(999);
    const auto sequence = session.sequence;
    const std::array repeated{selection, selection};
    EXPECT_FALSE(open_browser_inspections(session, views, parent, repeated, now, result, error));
    EXPECT_EQ(session.sequence, sequence);
    EXPECT_TRUE(views.outgoing.empty());
    const auto replacement = open(2);
    try_open(parent); // One server transfer per peer; do not create a second.
    ASSERT_TRUE(close_browser_views(views, std::span{&request, 1}, now, error));
    ASSERT_TRUE(receive(replacement));
    (void)drain();
    session.sequence = INT64_MAX;
    try_open(parent);
}

TEST_F(BrowserViewsTest, ValidInspectionWireMustMatchOriginalAreaAndOrderedSelections)
{
    for (int mismatch = 0; mismatch < 6; ++mismatch) {
        SCOPED_TRACE(mismatch);
        views = {};
        discover();
        live_area();
        const auto accepted = inspect();
        auto source = view_test::inspections();
        source.context = accepted.key.context;
        switch (mismatch) {
        case 0:
            source.scope = ObjectHandle::from_ull(source.scope.to_ull() + 1);
            break;
        case 1:
            source.views[0].selection.object = ObjectHandle::from_ull(source.views[0].selection.object.to_ull() + 1);
            break;
        case 2:
            source.views[0].selection.language = LanguageID::english;
            break;
        case 3:
            source.views[0].selection.surface = ObjectInspectionSurface::details;
            break;
        case 4:
            std::swap(source.views[0], source.views[1]);
            break;
        case 5:
            source.views.pop_back();
            break;
        }
        transfer(accepted, source, false);
        std::array<ObjectDetailsSnapshot, 2> output;
        output[0].text = "Previous complete presentation";
        EXPECT_FALSE(build_browser_inspection_details(views, request, output, error));
        EXPECT_EQ(output[0].text, "Previous complete presentation");
        EXPECT_EQ(row().phase, BrowserViewPhase::receiving);
    }
}

TEST_F(BrowserViewsTest, InspectionAcceptanceRejectsWrongAreaKindAndPrematureApplied)
{
    discover();
    live_area();
    const auto accepted = inspect();
    auto wrong = accepted;
    wrong.area = ObjectHandle::from_ull(wrong.area.to_ull() + 1);
    EXPECT_FALSE(receive(wrong));
    wrong = accepted;
    wrong.key.kind = ViewKind::area;
    EXPECT_FALSE(receive(wrong));
    wrong = accepted;
    wrong.op = ViewInterestOp::applied;
    EXPECT_FALSE(receive(wrong));
    wrong = accepted;
    ++wrong.key.context.sequence;
    EXPECT_FALSE(receive(wrong));
    EXPECT_EQ(row().phase, BrowserViewPhase::opening);
    ASSERT_TRUE(receive(accepted));
    ViewTransferMessage part{ViewTransferOp::begin, accepted.key, 100};
    part.key.kind = ViewKind::area;
    EXPECT_FALSE(receive(part));
    part.key = accepted.key;
    ++part.key.context.sequence;
    EXPECT_FALSE(receive(part));
}

TEST_F(BrowserViewsTest, InspectionReplacementKeepsPreviousPresentationUntilExplicitInstall)
{
    discover();
    live_area();
    const auto first = inspect();
    download(first);
    install(first);
    (void)drain();
    const auto second = inspect(3);
    download(second);
    std::array<ObjectDetailsSnapshot, 2> output;
    ASSERT_TRUE(build_browser_inspection_details(views, first.request, output, error));
    ASSERT_TRUE(install_browser_views(views, std::span{&request, 1}, now, error));
    EXPECT_EQ(views.rows[2].phase, BrowserViewPhase::closing);
    EXPECT_EQ(views.rows[0].phase, BrowserViewPhase::live);
    EXPECT_FALSE(build_browser_inspection_details(views, first.request, output, error));
    EXPECT_EQ(drain().size(), 2u); // New applied, old close.
}

TEST_F(BrowserViewsTest, ClosingAreaCancelsInspectionBeforeAcceptanceAndReleasesBothPins)
{
    discover();
    live_area();
    const auto parent = views.rows[0].request;
    const auto accepted = inspect();
    ASSERT_TRUE(close_browser_views(views, std::span{&parent, 1}, now, error));
    EXPECT_TRUE(row().cancelled);
    EXPECT_EQ(drain().size(), 1u); // Parent close; child identity not yet known.
    ASSERT_TRUE(receive(accepted));
    EXPECT_EQ(row().phase, BrowserViewPhase::closing);
    EXPECT_EQ(row().receiver.phase, ViewTransferPhase::idle);
    EXPECT_EQ(drain().size(), 1u);
    auto closed = accepted;
    closed.op = ViewInterestOp::closed;
    ASSERT_TRUE(receive(closed));
    EXPECT_EQ(views.rows[2].phase, BrowserViewPhase::empty);
}

TEST_F(BrowserViewsTest, AreaReplacementAndResyncReleaseDependentInspectionStaging)
{
    for (bool resync : {false, true}) {
        views = {};
        discover();
        live_area();
        auto parent = views.rows[0].accepted;
        const auto child = inspect();
        download(child);
        install(child);
        (void)drain();
        if (resync) {
            parent.op = ViewInterestOp::resync;
            parent.status = ViewInterestStatus::stale;
            ASSERT_TRUE(receive(parent));
            EXPECT_EQ(views.rows[0].phase, BrowserViewPhase::invalid);
            EXPECT_EQ(drain().size(), 1u);
        } else {
            const auto replacement = open(3);
            download(replacement);
            ASSERT_TRUE(install_browser_views(views, std::span{&request, 1}, now, error));
            EXPECT_EQ(drain().size(), 3u); // New area applied, old area and inspection closed.
        }
        EXPECT_EQ(views.rows[2].phase, BrowserViewPhase::closing);
        EXPECT_TRUE(std::holds_alternative<std::monostate>(views.rows[2].snapshot));
    }
}

TEST_F(BrowserViewsTest, InspectionCloseQueueExhaustionIsAtomicAndDuplicateAcceptanceCannotExtendLease)
{
    discover();
    live_area();
    const auto accepted = inspect();
    ASSERT_TRUE(receive(accepted));
    const auto progress = row().receiver.progress_ms;
    views.outgoing.resize(views.rows.size(), "occupied");
    const auto parent = views.rows[0].request;
    EXPECT_FALSE(close_browser_views(views, std::span{&parent, 1}, now, error));
    EXPECT_EQ(views.rows[0].phase, BrowserViewPhase::live);
    EXPECT_EQ(row().phase, BrowserViewPhase::receiving);
    views.outgoing.clear();
    ++now;
    ASSERT_TRUE(receive(accepted));
    EXPECT_EQ(row().receiver.progress_ms, progress);
    now = progress + view_transfer_lease_ms;
    std::array<std::string, 4> output;
    EXPECT_FALSE(next_browser_view_messages(views, output, now, error));
}

TEST_F(BrowserViewsTest, MixedInstallationRejectsChildOfReplacedAreaAndMixedCloseDoesNotDuplicateControls)
{
    discover();
    live_area();
    const auto parent = request;
    const auto inspection = inspect();
    download(inspection);
    const auto replacement = open(3);
    download(replacement);
    const std::array installing{inspection.request, replacement.request};
    EXPECT_FALSE(install_browser_views(views, installing, now, error));
    EXPECT_EQ(views.rows[0].phase, BrowserViewPhase::live);
    EXPECT_EQ(views.rows[1].phase, BrowserViewPhase::ready);
    EXPECT_EQ(views.rows[2].phase, BrowserViewPhase::ready);
    EXPECT_TRUE(views.outgoing.empty());
    const std::array closing{parent, inspection.request};
    ASSERT_TRUE(close_browser_views(views, closing, now, error));
    EXPECT_EQ(drain().size(), 2u);
    EXPECT_EQ(views.rows[1].phase, BrowserViewPhase::ready);
}

TEST_F(BrowserViewsTest, CancelInspectionTransferPreservesPreviousLivePresentation)
{
    discover();
    live_area();
    const auto first = inspect();
    download(first);
    install(first);
    (void)drain();
    const auto replacement = inspect(3);
    ASSERT_TRUE(receive(replacement));
    ASSERT_TRUE(receive(ViewTransferMessage{ViewTransferOp::begin, replacement.key, 1024 * 1024}));
    ASSERT_GE(row().receiver.bytes.capacity(), 1024 * 1024u);
    ASSERT_TRUE(close_browser_views(views, std::span{&request, 1}, now, error));
    EXPECT_LT(row().receiver.bytes.capacity(), 1024 * 1024u);
    EXPECT_EQ(row().phase, BrowserViewPhase::closing);
    EXPECT_EQ(drain().size(), 1u);
    std::array<ObjectDetailsSnapshot, 2> output;
    EXPECT_TRUE(build_browser_inspection_details(views, first.request, output, error));
    EXPECT_EQ(views.rows[0].phase, BrowserViewPhase::live);
}

TEST(ObjectListPresentation, OwnsExistingCellsAndFullServerKeysWithoutNativeObjects)
{
    const auto owner = ObjectHandle::from_ull((uint64_t(ObjectType::store) << 56) | (uint64_t{7} << 32) | 60000);
    const auto member = ObjectHandle::from_ull((uint64_t(ObjectType::item) << 56) | (uint64_t{9} << 32) | 60001);
    ObjectListPage page{.selection = {.owner = owner, .first = 130, .count = 1}, .total = 200, .rows = {{member, {"Armor", "Épée", "sword", "3"}}}};
    ObjectListPresentation output;
    std::string error;
    ASSERT_TRUE(build_object_list_presentations(std::span{&page, 1}, std::span{&output, 1}, error)) << error;
    EXPECT_EQ(output.selection, page.selection);
    EXPECT_EQ(output.total, 200u);
    ASSERT_EQ(output.items.size(), 1u);
    EXPECT_EQ(output.items[0].key, std::to_string(member.to_ull()));
    EXPECT_EQ(output.items[0].cells, page.rows[0].cells);
    EXPECT_EQ(output.items[0].cell_count, 4);
    EXPECT_EQ(output.items[0].enabled_mask, 15);
    EXPECT_TRUE(output.items[0].icon_source.empty());
    page = {};
    EXPECT_EQ(output.items[0].cells[1], "Épée");
}

TEST(ObjectListPresentation, InvalidPageBatchNeverReplacesAnEarlierConsumer)
{
    const auto owner = ObjectHandle::from_ull((uint64_t(ObjectType::store) << 56) | (uint64_t{1} << 32) | 100);
    const auto member = ObjectHandle::from_ull((uint64_t(ObjectType::item) << 56) | (uint64_t{1} << 32) | 101);
    const ObjectListPage valid{.selection = {.owner = owner, .count = 1}, .total = 1, .rows = {{member, {"Category", "Name", "resource", "1"}}}};
    std::array input{valid, valid};
    input[1].selection.language = LanguageID::french;
    const auto original = input;
    std::array<ObjectListPresentation, 2> output;
    std::string error;
    ASSERT_TRUE(build_object_list_presentations(input, output, error)) << error;
    for (int failure = 0; failure < 14; ++failure) {
        input = original;
        auto& invalid = input[1];
        if (failure == 0) { invalid.selection.first = 2; }
        if (failure == 1) { invalid.selection.count = 0; }
        if (failure == 2) { invalid.selection.count = object_list_page_limit + 1; }
        if (failure == 3) { invalid.rows.clear(); }
        if (failure == 4) { invalid.rows.push_back(invalid.rows[0]); }
        if (failure == 5) { invalid.rows[0].member = ObjectHandle{}; }
        if (failure == 6) { invalid.rows[0].cells[0] = std::string(1, '\xff'); }
        if (failure == 7) { invalid.rows[0].cells[0] = std::string("a\0b", 3); }
        if (failure == 8) { invalid.rows[0].cells[0].resize(object_list_text_limit + 1); }
        if (failure == 9) { invalid.total = UINT32_MAX; }
        if (failure == 10) { invalid.selection = input[0].selection; }
        if (failure == 11) { invalid.selection.owner.type = ObjectType::creature; }
        if (failure == 12) { invalid.selection.surface = static_cast<ObjectListSurface>(99); }
        if (failure == 13) {
            invalid.selection.count = invalid.total = 2;
            invalid.rows.push_back(invalid.rows[0]);
        }
        EXPECT_FALSE(build_object_list_presentations(input, output, error)) << failure;
        EXPECT_FALSE(error.empty());
        EXPECT_EQ(output[0].items[0].cells[1], "Name");
        EXPECT_EQ(output[1].items.size(), 1u);
    }
    EXPECT_FALSE(build_object_list_presentations(original, std::span{output}.first(1), error));
    std::vector<ObjectListPage> oversized(object_list_batch_limit + 1, valid);
    EXPECT_FALSE(validate_object_lists(oversized, error));
    auto page = valid;
    page.selection.count = page.total = object_list_page_limit;
    page.rows.resize(object_list_page_limit, valid.rows[0]);
    for (uint32_t i = 0; i < page.rows.size(); ++i) {
        page.rows[i].member.id = static_cast<ObjectID>(1000 + i);
        page.rows[i].cells[0].assign(object_list_text_limit, 'x');
    }
    EXPECT_FALSE(validate_object_lists(std::span{&page, 1}, error));
    EXPECT_NE(error.find("storage"), std::string::npos);
}

TEST(ObjectListPresentation, EmptyCollectionAndTailAreCompleteWithoutPlaceholderRows)
{
    const auto owner = ObjectHandle::from_ull((uint64_t(ObjectType::store) << 56) | (uint64_t{1} << 32) | 100);
    const std::array input{ObjectListPage{.selection = {.owner = owner}},
        ObjectListPage{.selection = {.owner = owner, .first = 200}, .total = 200}};
    std::array<ObjectListPresentation, 2> output;
    std::string error;
    ASSERT_TRUE(build_object_list_presentations(input, output, error)) << error;
    EXPECT_TRUE(output[0].items.empty());
    EXPECT_EQ(output[0].total, 0u);
    EXPECT_TRUE(output[1].items.empty());
    EXPECT_EQ(output[1].total, 200u);
    EXPECT_TRUE(build_object_list_presentations({}, {}, error));
}

TEST_F(BrowserViewsTest, ListsReceiveBoundedPagesAndPreserveExistingRowsThroughReplacement)
{
    discover();
    live_area();
    const auto first = lists(2, true);
    download(first, true);
    ASSERT_FALSE(HasFatalFailure());
    EXPECT_TRUE(drain().empty());
    ObjectListPresentation rows;
    ASSERT_TRUE(build_browser_list_presentations(views, first.request, std::span{&rows, 1}, error)) << error;
    EXPECT_EQ(rows.items.size(), 128u);
    EXPECT_EQ(rows.total, 131u);
    EXPECT_EQ(rows.selection, view_test::lists(true).pages[0].selection);
    EXPECT_EQ(rows.items[0].key, std::to_string(view_test::lists(true).pages[0].rows[0].member.to_ull()));
    install(first);
    (void)drain();
    const auto second = lists(3);
    download(second);
    EXPECT_EQ(rows.items.size(), 128u); // Caller owns old presentation during staging.
    EXPECT_EQ(views.rows[4].phase, BrowserViewPhase::live);
    EXPECT_EQ(views.rows[5].phase, BrowserViewPhase::ready);
    EXPECT_FALSE(build_browser_list_presentations(views, second.request, {}, error));
    EXPECT_EQ(rows.items.size(), 128u);
    ASSERT_TRUE(build_browser_list_presentations(views, second.request, std::span{&rows, 1}, error));
    EXPECT_EQ(rows.items.size(), 2u);
    install(second);
    EXPECT_EQ(views.rows[4].phase, BrowserViewPhase::closing);
    EXPECT_TRUE(std::holds_alternative<std::monostate>(views.rows[4].snapshot));
    EXPECT_EQ(drain().size(), 2u); // Applied replacement and closed previous batch.
}

TEST_F(BrowserViewsTest, InventoryPagesReceiveOwnedBatchesAndReplaceOnlyAfterInstallation)
{
    discover(1053);
    live_area();
    const auto first = inventory(2);
    download(first);
    std::vector<WorkspaceInventoryPage> pages;
    ASSERT_TRUE(build_browser_inventory_pages(views, first.request, pages, error)) << error;
    ASSERT_EQ(pages.size(), 2u);
    ASSERT_EQ(pages[0].items.size(), 2u);
    EXPECT_EQ(pages[0].items[0].item, view_test::inventory_pages().pages[0].items[0].item);
    install(first);
    (void)drain();
    const auto second = inventory(3);
    download(second);
    EXPECT_EQ(views.rows[14].phase, BrowserViewPhase::live);
    EXPECT_EQ(views.rows[15].phase, BrowserViewPhase::ready);
    EXPECT_EQ(pages.size(), 2u); // The caller owns the earlier complete batch.
    ASSERT_TRUE(build_browser_inventory_pages(views, second.request, pages, error)) << error;
    EXPECT_EQ(pages[1].selection.page, 1u);
    install(second);
    EXPECT_EQ(views.rows[14].phase, BrowserViewPhase::closing);
    EXPECT_TRUE(std::holds_alternative<std::monostate>(views.rows[14].snapshot));
    EXPECT_EQ(drain().size(), 2u);
}

TEST_F(BrowserViewsTest, SelectedItemIconsReceiveOwnedLayersAndFollowPageReplacement)
{
    discover(3101);
    live_area();
    const auto page = inventory(2);
    download(page);
    install(page);
    (void)drain();
    const auto first = icons(page.request, 3);
    download(first);
    WorkspaceItemIcons layers;
    ASSERT_TRUE(build_browser_item_icons(views, first.request, layers, error)) << error;
    EXPECT_EQ(layers.items.size(), 2u);
    EXPECT_EQ(layers.items[0].item, view_test::item_icons().icons.items[0].item);
    EXPECT_EQ(layers.layers[0].resource, "biorgba");
    EXPECT_EQ(layers.variant, 0u);
    install(first);
    (void)drain();

    const auto second = icons(page.request, 4, 1);
    download(second);
    EXPECT_EQ(views.rows[16].phase, BrowserViewPhase::live);
    EXPECT_EQ(views.rows[17].phase, BrowserViewPhase::ready);
    EXPECT_EQ(layers.variant, 0u);
    ASSERT_TRUE(build_browser_item_icons(views, second.request, layers, error)) << error;
    EXPECT_EQ(layers.variant, 1u);
    install(second);
    EXPECT_EQ(views.rows[16].phase, BrowserViewPhase::closing);
    EXPECT_TRUE(std::holds_alternative<std::monostate>(views.rows[16].snapshot));
    (void)drain();

    ASSERT_TRUE(close_browser_views(views, {&page.request, 1}, now, error)) << error;
    EXPECT_EQ(views.rows[17].phase, BrowserViewPhase::closing);
    EXPECT_TRUE(std::holds_alternative<std::monostate>(views.rows[17].snapshot));
    EXPECT_FALSE(build_browser_item_icons(views, second.request, layers, error));
    EXPECT_EQ(layers.variant, 1u);
}

TEST_F(BrowserViewsTest, SelectedItemIconsRejectInvalidSelectionAndMismatchedReplies)
{
    discover(3101);
    live_area();
    const auto item = view_test::item_icons().icons.items[0].item;
    uint64_t result = 999;
    EXPECT_FALSE(open_browser_item_icons(session, views, 777, 0, {&item, 1}, now, result, error));
    const auto page = inventory(2);
    EXPECT_FALSE(open_browser_item_icons(session, views, page.request, 0, {&item, 1}, now, result, error));
    download(page);
    install(page);
    (void)drain();
    const auto sequence = session.sequence;
    views.capabilities &= ~read_item_icons;
    EXPECT_FALSE(open_browser_item_icons(session, views, page.request, 0, {&item, 1}, now, result, error));
    views.capabilities |= read_item_icons;
    EXPECT_FALSE(open_browser_item_icons(session, views, page.request, 2, {&item, 1}, now, result, error));
    EXPECT_FALSE(open_browser_item_icons(session, views, page.request, 0, {}, now, result, error));
    auto foreign = item;
    foreign.id = ObjectID{102};
    EXPECT_FALSE(open_browser_item_icons(session, views, page.request, 0, {&foreign, 1}, now, result, error));
    auto wrong_type = item;
    wrong_type.type = ObjectType::creature;
    EXPECT_FALSE(open_browser_item_icons(session, views, page.request, 0, {&wrong_type, 1}, now, result, error));
    std::vector<ObjectHandle> excessive(object_list_page_limit + 1, item);
    EXPECT_FALSE(open_browser_item_icons(session, views, page.request, 0, excessive, now, result, error));
    EXPECT_EQ(result, 999u);
    EXPECT_EQ(session.sequence, sequence);
    EXPECT_EQ(views.rows[16].phase, BrowserViewPhase::empty);

    const auto accepted = icons(page.request, 3, 1);
    auto wrong_variant = accepted;
    wrong_variant.icon_variant = 0;
    EXPECT_FALSE(receive(wrong_variant));
    EXPECT_EQ(row().phase, BrowserViewPhase::opening);
    auto source = view_test::item_icons();
    source.context = accepted.key.context;
    source.icons.variant = 1;
    source.icons.items[0].item = foreign;
    transfer(accepted, source, false);
    EXPECT_EQ(row().phase, BrowserViewPhase::receiving);
    WorkspaceItemIcons retained = view_test::item_icons().icons;
    EXPECT_FALSE(build_browser_item_icons(views, accepted.request, retained, error));
    EXPECT_EQ(retained.items[0].item, item);
}

TEST_F(BrowserViewsTest, SelectedItemIconsReleaseOnPageResync)
{
    discover(3101);
    live_area();
    const auto page = inventory(2);
    download(page);
    install(page);
    (void)drain();
    const auto selected = icons(page.request, 3);
    download(selected);
    install(selected);
    (void)drain();
    auto resync = page;
    resync.op = ViewInterestOp::resync;
    resync.status = ViewInterestStatus::stale;
    ASSERT_TRUE(receive(resync)) << error;
    EXPECT_EQ(views.rows[14].phase, BrowserViewPhase::invalid);
    EXPECT_EQ(views.rows[16].phase, BrowserViewPhase::closing);
    EXPECT_TRUE(std::holds_alternative<std::monostate>(views.rows[16].snapshot));
    WorkspaceItemIcons output;
    EXPECT_FALSE(build_browser_item_icons(views, selected.request, output, error));
    EXPECT_TRUE(output.items.empty());
}

TEST_F(BrowserViewsTest, InterruptedSelectedItemIconsNeverPublishPartialLayers)
{
    discover(3101);
    live_area();
    const auto page = inventory(2);
    download(page);
    install(page);
    (void)drain();
    const auto selected = icons(page.request, 3);
    ASSERT_TRUE(receive(selected)) << error;
    auto source = view_test::item_icons();
    source.context = selected.key.context;
    ViewSendState sender;
    ViewSnapshot staged = source;
    ASSERT_TRUE(prepare_view_sends({&staged, 1}, {&sender, 1}, now, error)) << error;
    ASSERT_TRUE(receive(sender.begin)) << error;
    EXPECT_EQ(views.rows[16].phase, BrowserViewPhase::receiving);
    WorkspaceItemIcons output;
    EXPECT_FALSE(build_browser_item_icons(views, selected.request, output, error));
    auto resync = page;
    resync.op = ViewInterestOp::resync;
    resync.status = ViewInterestStatus::stale;
    ASSERT_TRUE(receive(resync)) << error;
    EXPECT_EQ(views.rows[16].phase, BrowserViewPhase::closing);
    EXPECT_TRUE(std::holds_alternative<std::monostate>(views.rows[16].snapshot));
    EXPECT_TRUE(output.layers.empty());
}

TEST_F(BrowserViewsTest, InventoryPagesRejectUnavailableInvalidAndUncorrelatedSelections)
{
    discover(29);
    live_area();
    const auto parent = views.rows[0].request;
    const auto selection = view_test::inventory_pages().pages[0].selection;
    uint64_t result = 999;
    const auto sequence = session.sequence;
    EXPECT_FALSE(open_browser_inventory_pages(session, views, parent, {&selection, 1}, now, result, error));
    views.capabilities |= read_inventory_views;
    for (int mode = 0; mode < 5; ++mode) {
        auto invalid = selection;
        if (mode == 0) { invalid.owner.type = ObjectType::area; }
        if (mode == 1) { invalid.owner.version = ObjectHandle::max_version; }
        if (mode == 2) { views.rows[0].phase = BrowserViewPhase::applying; }
        if (mode == 3) { invalid.owner.id = object_invalid; }
        if (mode == 4) { invalid.owner.type = ObjectType::store; }
        EXPECT_FALSE(open_browser_inventory_pages(session, views, parent, {&invalid, 1}, now, result, error)) << mode;
        views.rows[0].phase = BrowserViewPhase::live;
    }
    const std::array repeated{selection, selection};
    EXPECT_FALSE(open_browser_inventory_pages(session, views, parent, repeated, now, result, error));
    EXPECT_FALSE(open_browser_inventory_pages(session, views, parent, {}, now, result, error));
    std::vector<WorkspaceInventorySelection> excessive(view_batch_limit + 1, selection);
    EXPECT_FALSE(open_browser_inventory_pages(session, views, parent, excessive, now, result, error));
    EXPECT_FALSE(open_browser_inventory_pages(session, views, 999, {&selection, 1}, now, result, error));
    EXPECT_EQ(result, 999u);
    EXPECT_EQ(session.sequence, sequence);
    EXPECT_EQ(views.rows[14].phase, BrowserViewPhase::empty);
    EXPECT_TRUE(views.outgoing.empty());

    const auto baseline = views;
    for (int mode = 0; mode < 3; ++mode) {
        views = baseline;
        session.sequence = sequence;
        const auto accepted = inventory(2);
        auto source = view_test::inventory_pages();
        source.context = accepted.key.context;
        if (mode == 0) { ++source.scope.version; }
        if (mode == 1) { ++source.pages[0].selection.owner.version; }
        if (mode == 2) { std::swap(source.pages[0], source.pages[1]); }
        transfer(accepted, source, false);
        std::vector<WorkspaceInventoryPage> retained{view_test::inventory_pages().pages[0]};
        EXPECT_FALSE(build_browser_inventory_pages(views, accepted.request, retained, error)) << mode;
        EXPECT_EQ(retained[0], view_test::inventory_pages().pages[0]);
    }
}

TEST_F(BrowserViewsTest, AreaCloseReleasesInventoryPageStaging)
{
    discover(1053);
    live_area();
    const auto parent = views.rows[0].request;
    const auto selected = inventory(2);
    download(selected);
    ASSERT_EQ(views.rows[14].phase, BrowserViewPhase::ready);
    ASSERT_TRUE(close_browser_views(views, {&parent, 1}, now, error)) << error;
    EXPECT_EQ(views.rows[14].phase, BrowserViewPhase::closing);
    EXPECT_TRUE(std::holds_alternative<std::monostate>(views.rows[14].snapshot));
    std::vector<WorkspaceInventoryPage> pages;
    EXPECT_FALSE(build_browser_inventory_pages(views, selected.request, pages, error));
    EXPECT_EQ(drain().size(), 2u);
}

TEST_F(BrowserViewsTest, AreaResyncInvalidatesInstalledInventoryPages)
{
    discover(1053);
    live_area();
    const auto selected = inventory(2);
    download(selected);
    install(selected);
    (void)drain();
    auto parent = views.rows[0].accepted;
    parent.op = ViewInterestOp::resync;
    parent.status = ViewInterestStatus::stale;
    ASSERT_TRUE(receive(parent)) << error;
    EXPECT_EQ(views.rows[0].phase, BrowserViewPhase::invalid);
    EXPECT_EQ(views.rows[14].phase, BrowserViewPhase::closing);
    EXPECT_TRUE(std::holds_alternative<std::monostate>(views.rows[14].snapshot));
    EXPECT_EQ(drain().size(), 1u);
}

TEST_F(BrowserViewsTest, ListsRejectUnsupportedOrInvalidRequestsWithoutConsumingIdentity)
{
    discover(13);
    live_area();
    const auto parent = request;
    const auto selection = view_test::lists().pages[0].selection;
    uint64_t result = 999;
    const auto sequence = session.sequence;
    EXPECT_FALSE(open_browser_lists(session, views, parent, std::span{&selection, 1}, now, result, error));
    views.capabilities = 29;
    for (int mode = 0; mode < 7; ++mode) {
        auto selected = selection;
        if (mode == 0) { selected.count = 0; }
        if (mode == 1) { selected.count = object_list_page_limit + 1; }
        if (mode == 2) { selected.first = UINT32_MAX; }
        if (mode == 3) { selected.language = LanguageID::invalid; }
        if (mode == 4) { selected.owner.type = ObjectType::creature; }
        if (mode == 5) { selected.surface = static_cast<ObjectListSurface>(99); }
        if (mode == 6) { views.rows[0].phase = BrowserViewPhase::applying; }
        EXPECT_FALSE(open_browser_lists(session, views, parent, std::span{&selected, 1}, now, result, error)) << mode;
        views.rows[0].phase = BrowserViewPhase::live;
    }
    const std::array repeated{selection, selection};
    EXPECT_FALSE(open_browser_lists(session, views, parent, repeated, now, result, error));
    EXPECT_FALSE(open_browser_lists(session, views, parent, {}, now, result, error));
    std::vector<ObjectListSelection> too_many(object_list_batch_limit + 1, selection);
    EXPECT_FALSE(open_browser_lists(session, views, parent, too_many, now, result, error));
    EXPECT_FALSE(open_browser_lists(session, views, 999, std::span{&selection, 1}, now, result, error));
    EXPECT_EQ(result, 999u);
    EXPECT_EQ(session.sequence, sequence);
    EXPECT_EQ(views.rows[4].phase, BrowserViewPhase::empty);
    EXPECT_TRUE(views.outgoing.empty());
}

TEST_F(BrowserViewsTest, ListsRejectMismatchedAcceptanceAndCompletePageIdentity)
{
    discover();
    live_area();
    const auto baseline = views;
    const auto sequence = session.sequence;
    for (int mode = 0; mode < 10; ++mode) {
        views = baseline;
        session.sequence = sequence;
        const auto accepted = lists();
        if (mode < 2) {
            auto bad = accepted;
            if (mode == 0) { ++bad.area.version; }
            if (mode == 1) { ++bad.key.context.sequence; }
            EXPECT_FALSE(receive(bad)) << mode;
            continue;
        }
        auto source = view_test::lists();
        source.context = accepted.key.context;
        auto& page = source.pages[0];
        if (mode == 2) { ++source.scope.version; }
        if (mode == 3) { ++page.selection.owner.version; }
        if (mode == 4) { page.selection.language = LanguageID::english; }
        if (mode == 5) {
            --page.selection.first;
            ++page.selection.count;
            page.rows.push_back(page.rows[0]);
            ++page.rows.back().member.version;
        }
        if (mode == 6) { ++page.selection.count; } // Tail row count unchanged, requested count differs.
        if (mode == 7) {
            page.selection.first = page.total;
            page.rows.clear();
        }
        if (mode == 8) {
            auto extra = page;
            ++extra.selection.owner.version;
            source.pages.push_back(std::move(extra));
        }
        if (mode == 9) { ++source.context.sequence; }
        if (mode == 9) {
            ASSERT_TRUE(receive(accepted));
            ViewSendState sender;
            const ViewSnapshot snapshot = source;
            ASSERT_TRUE(prepare_view_sends(std::span{&snapshot, 1}, std::span{&sender, 1}, now, error));
            EXPECT_FALSE(receive(sender.begin));
        } else {
            transfer(accepted, source, false);
        }
        ObjectListPresentation output{.total = 999};
        EXPECT_FALSE(build_browser_list_presentations(views, accepted.request, std::span{&output, 1}, error));
        EXPECT_EQ(output.total, 999u);
    }
}

TEST_F(BrowserViewsTest, ListBatchesPreserveOrderedSelectionsAndAllowEmptyTailPages)
{
    discover();
    live_area();
    auto source = view_test::lists();
    auto tail = source.pages[0];
    tail.selection.first = tail.total;
    tail.rows.clear();
    source.pages.push_back(tail);
    const std::array selections{source.pages[0].selection, tail.selection};
    ASSERT_TRUE(open_browser_lists(session, views, request, selections, now, request, error));
    EXPECT_EQ(drain().size(), 1u);
    ViewInterestMessage accepted{ViewInterestOp::accepted, {ViewKind::lists, {456, 2, 12}}, request, source.scope};
    source.context = accepted.key.context;
    const auto saved = views;
    transfer(accepted, source);
    std::array<ObjectListPresentation, 2> rows;
    ASSERT_TRUE(build_browser_list_presentations(views, request, rows, error));
    EXPECT_EQ(rows[0].items.size(), 2u);
    EXPECT_TRUE(rows[1].items.empty());
    EXPECT_EQ(rows[1].total, 5u);
    views = saved;
    std::swap(source.pages[0], source.pages[1]);
    transfer(accepted, source, false);
}

TEST_F(BrowserViewsTest, ListCancellationAndParentResyncDiscardStagingWithoutApplying)
{
    discover();
    live_area();
    const auto parent = views.rows[0].accepted;
    const auto accepted = lists();
    ASSERT_TRUE(close_browser_views(views, std::span{&request, 1}, now, error));
    EXPECT_TRUE(row().cancelled);
    EXPECT_TRUE(drain().empty());
    ASSERT_TRUE(receive(accepted));
    EXPECT_EQ(row().phase, BrowserViewPhase::closing);
    EXPECT_EQ(drain().size(), 1u);
    auto closed = accepted;
    closed.op = ViewInterestOp::closed;
    ASSERT_TRUE(receive(closed));
    const auto second = lists(3, true);
    ASSERT_TRUE(receive(second));
    auto source = view_test::lists(true);
    source.context = second.key.context;
    const ViewSnapshot snapshot = source;
    ViewSendState sender;
    ASSERT_TRUE(prepare_view_sends(std::span{&snapshot, 1}, std::span{&sender, 1}, now, error));
    ASSERT_TRUE(receive(sender.begin));
    auto stale = parent;
    stale.op = ViewInterestOp::resync;
    stale.status = ViewInterestStatus::stale;
    ASSERT_TRUE(receive(stale));
    EXPECT_EQ(views.rows[0].phase, BrowserViewPhase::invalid);
    EXPECT_EQ(row().phase, BrowserViewPhase::closing);
    EXPECT_TRUE(std::holds_alternative<std::monostate>(row().snapshot));
    EXPECT_TRUE(row().receiver.bytes.empty());
    EXPECT_EQ(drain().size(), 1u);
    ASSERT_TRUE(receive(sender.begin)); // Late packets cannot republish a cancelled page.
    EXPECT_TRUE(drain().empty());
}

TEST_F(BrowserViewsTest, ListBuildAndInstallationRecheckParentSequenceAndLease)
{
    discover();
    live_area();
    const auto accepted = lists();
    download(accepted);
    ObjectListPresentation rows{.total = 999};
    ++views.rows[0].accepted.key.context.sequence;
    EXPECT_FALSE(build_browser_list_presentations(views, request, std::span{&rows, 1}, error));
    EXPECT_FALSE(install_browser_views(views, std::span{&request, 1}, now, error));
    EXPECT_EQ(rows.total, 999u);
    --views.rows[0].accepted.key.context.sequence;
    now += view_transfer_lease_ms;
    EXPECT_FALSE(install_browser_views(views, std::span{&request, 1}, now, error));
    EXPECT_TRUE(views.outgoing.empty());
}

TEST_F(BrowserViewsTest, FourteenSlotsCloseAtomicallyAndFourMessagePumpsDrainTheBoundedQueue)
{
    discover(view_read_capabilities_mask);
    live_area();
    auto inspection = inspect();
    download(inspection);
    install(inspection);
    (void)drain();
    auto list = lists(3);
    download(list);
    install(list);
    (void)drain();
    inspection = inspect(4);
    download(inspection);
    list = lists(5);
    download(list);
    const auto area = open(6);
    download(area);
    auto mod = module(7);
    download(mod);
    install(mod);
    (void)drain();
    mod = module(8);
    download(mod);
    auto vars = variables(views.rows[6].request, 9);
    download(vars);
    install(vars);
    (void)drain();
    vars = variables(views.rows[6].request, 10);
    download(vars);
    auto inventory_rows = inventory(11);
    download(inventory_rows);
    install(inventory_rows);
    (void)drain();
    inventory_rows = inventory(12);
    download(inventory_rows);
    live_information(13);
    const auto metadata = request;
    const auto values = propsets(metadata, 14);
    transfer(values, propset_source(values));
    std::vector<uint64_t> ids;
    for (const auto& row : views.rows) {
        if (row.request) { ids.push_back(row.request); }
    }
    ASSERT_EQ(ids.size(), 14);
    views.outgoing.insert(views.outgoing.end(), views.rows.size() - ids.size() + 1, "occupied");
    EXPECT_FALSE(close_browser_views(views, ids, now, error));
    EXPECT_EQ(views.rows[0].phase, BrowserViewPhase::live);
    EXPECT_EQ(views.rows[5].phase, BrowserViewPhase::ready);
    views.outgoing.clear();
    ASSERT_TRUE(close_browser_views(views, ids, now, error));
    EXPECT_EQ(views.outgoing.size(), 14u);
    EXPECT_EQ(drain().size(), 4u);
    EXPECT_EQ(drain().size(), 4u);
    EXPECT_EQ(drain().size(), 4u);
    EXPECT_EQ(drain().size(), 2u);
    EXPECT_TRUE(drain().empty());
    for (const auto& row : views.rows) {
        if (!row.request) { continue; }
        EXPECT_EQ(row.phase, BrowserViewPhase::closing);
        EXPECT_TRUE(std::holds_alternative<std::monostate>(row.snapshot));
    }
}

TEST_F(BrowserViewsTest, ModuleRequiresExplicitCapabilityReadinessAndValidLanguage)
{
    discover();
    uint64_t untouched = 999;
    const auto sequence = session.sequence;
    EXPECT_FALSE(open_browser_module(session, views, LanguageID::english, now, untouched, error));
    views.capabilities = 32; // Module-only profile needs no area/display support.
    EXPECT_FALSE(open_browser_module(session, views, LanguageID::invalid, now, untouched, error));
    ++session.generation;
    EXPECT_FALSE(open_browser_module(session, views, LanguageID::english, now, untouched, error));
    --session.generation;
    EXPECT_EQ(untouched, 999u);
    EXPECT_EQ(session.sequence, sequence);
    EXPECT_TRUE(drain().empty());
    EXPECT_TRUE(std::ranges::all_of(views.rows, [](const auto& value) { return value.phase == BrowserViewPhase::empty; }));
    const auto accepted = module();
    EXPECT_FALSE(open_browser_module(session, views, LanguageID::english, now, untouched, error));
    EXPECT_EQ(row().parent, 0u);
    EXPECT_EQ(row().resource, 0u);
    download(accepted);
    EXPECT_FALSE(open_browser_module(session, views, LanguageID::english, now, untouched, error));
    session.sequence = INT64_MAX;
    EXPECT_FALSE(open_browser_module(session, views, LanguageID::english, now, untouched, error));
}

TEST_F(BrowserViewsTest, ModulePresentationOwnsTitleDetailsAndOrderedManifestBeforeApplied)
{
    discover(32);
    const auto before = kernel::objects().object_count();
    session.dependencies.haks = {"second", "first", "second"};
    session.dependencies.tlk = "custom";
    const auto accepted = module();
    BrowserModulePresentation output;
    EXPECT_FALSE(build_browser_module_presentations(session, views, std::span{&request, 1}, std::span{&output, 1}, error));
    download(accepted);
    ASSERT_TRUE(build_browser_module_presentations(session, views, std::span{&request, 1}, std::span{&output, 1}, error)) << error;
    EXPECT_EQ(output.name, "Module");
    EXPECT_EQ(output.details.object, accepted.module);
    EXPECT_EQ(output.details.status, ObjectDetailsStatus::ready);
    EXPECT_NE(output.details.text.find("Module français"), std::string::npos);
    EXPECT_EQ(output.summary.haks, session.dependencies.haks);
    EXPECT_EQ(output.tlk, "custom");
    EXPECT_TRUE(output.summary.ok);
    EXPECT_TRUE(std::ranges::all_of(output.details.rows, [](const auto& value) { return value.editor == ObjectDetailsEditorKind::read_only; }));
    EXPECT_TRUE(drain().empty()); // Building presentation does not acknowledge it.
    ASSERT_TRUE(install_browser_module_presentation(session, views, request, output, now, error)) << error;
    EXPECT_EQ(row().phase, BrowserViewPhase::applying);
    EXPECT_FALSE(reconcile_browser_module_presentation(session, views, output));
    const auto sent = drain();
    ASSERT_EQ(sent.size(), 1u);
    const std::string_view bytes = sent[0];
    ViewInterestMessage applied;
    ASSERT_TRUE(decode_view_interests(std::span{&bytes, 1}, std::span{&applied, 1}, error));
    EXPECT_EQ(applied.op, ViewInterestOp::applied);
    ASSERT_TRUE(receive(applied));
    std::get<ModuleViewSnapshot>(row().snapshot).name = "Changed staging";
    session.dependencies.haks.clear();
    EXPECT_EQ(output.name, "Module");
    EXPECT_EQ(output.summary.haks.size(), 3u);
    EXPECT_EQ(kernel::objects().object_count(), before);
}

TEST_F(BrowserViewsTest, ModuleReplacementAndAreaLifetimeAreIndependent)
{
    discover(61);
    live_area();
    const auto area = views.rows[0].accepted;
    const auto first = module(2);
    download(first);
    BrowserModulePresentation output;
    ASSERT_TRUE(install_browser_module_presentation(session, views, request, output, now, error));
    auto applied = first;
    applied.op = ViewInterestOp::applied;
    ASSERT_TRUE(receive(applied));
    (void)drain();
    const auto replacement = module(3, LanguageID::english);
    auto source = view_test::module();
    source.context = replacement.key.context;
    source.view.selection.language = LanguageID::english;
    source.name = "Replacement";
    transfer(replacement, source);
    EXPECT_EQ(output.name, "Module");
    ASSERT_TRUE(close_browser_views(views, std::span{&area.request, 1}, now, error));
    EXPECT_FALSE(reconcile_browser_module_presentation(session, views, output));
    EXPECT_EQ(views.rows[6].phase, BrowserViewPhase::live);
    EXPECT_EQ(views.rows[7].phase, BrowserViewPhase::ready);
    (void)drain();
    ASSERT_TRUE(install_browser_module_presentation(session, views, request, output, now, error));
    EXPECT_EQ(output.name, "Replacement");
    EXPECT_EQ(views.rows[6].phase, BrowserViewPhase::closing);
    EXPECT_EQ(views.rows[7].phase, BrowserViewPhase::applying);
    EXPECT_EQ(views.rows[0].phase, BrowserViewPhase::closing);
    EXPECT_EQ(drain().size(), 2u);
}

TEST_F(BrowserViewsTest, ModuleRepliesMustMatchLanguageHandleContextAndControlIdentity)
{
    discover(32);
    const auto baseline = views;
    const auto sequence = session.sequence;
    for (int mode = 0; mode < 4; ++mode) {
        views = baseline;
        session.sequence = sequence;
        const auto accepted = module();
        auto source = view_test::module();
        source.context = accepted.key.context;
        if (mode == 0) { source.view.selection.language = LanguageID::english; }
        if (mode == 1) { ++source.view.selection.object.version; }
        if (mode < 2) {
            transfer(accepted, source, false);
        } else {
            download(accepted);
            auto wrong = accepted;
            if (mode == 2) { ++wrong.module.version; }
            if (mode == 3) { ++wrong.key.context.sequence; }
            EXPECT_FALSE(receive(wrong));
        }
    }
    views = baseline;
    session.sequence = sequence;
    const auto accepted = module();
    ASSERT_TRUE(receive(accepted));
    const auto progress = row().progress_ms;
    ++now;
    ASSERT_TRUE(receive(accepted));
    EXPECT_EQ(row().progress_ms, progress);
    auto premature = accepted;
    premature.op = ViewInterestOp::applied;
    EXPECT_FALSE(receive(premature));
}

TEST_F(BrowserViewsTest, ModuleFailureAndCancelBeforeAcceptanceDoNotApplyOrTouchArea)
{
    discover(61);
    live_area();
    const auto accepted = module(2);
    BrowserModulePresentation output;
    ASSERT_TRUE(close_browser_module_presentation(views, output, now, error));
    EXPECT_TRUE(row().cancelled);
    EXPECT_TRUE(drain().empty());
    ASSERT_TRUE(receive(accepted));
    EXPECT_EQ(row().phase, BrowserViewPhase::closing);
    EXPECT_EQ(drain().size(), 1u);
    auto closed = accepted;
    closed.op = ViewInterestOp::closed;
    ASSERT_TRUE(receive(closed));
    EXPECT_EQ(views.rows[6].phase, BrowserViewPhase::empty);
    const auto second = module(3);
    BrowserMessage failed{.kind = BrowserMessageKind::module_failed, .world = 456, .generation = 99, .request = second.request, .status = 5};
    ASSERT_TRUE(receive(failed));
    EXPECT_EQ(row().phase, BrowserViewPhase::opening);
    failed.generation = 1;
    ASSERT_TRUE(receive(failed));
    EXPECT_EQ(row().phase, BrowserViewPhase::invalid);
    EXPECT_FALSE(views.diagnostic.empty());
    EXPECT_TRUE(drain().empty());
    ASSERT_TRUE(close_browser_module_presentation(views, output, now, error));
    EXPECT_EQ(views.rows[0].phase, BrowserViewPhase::live);
}

TEST_F(BrowserViewsTest, ModulePresentationBatchRejectsInvalidInputsWithoutPublishing)
{
    discover(32);
    const auto first = module();
    download(first);
    install(first);
    (void)drain();
    const auto second = module(2);
    download(second);
    const std::array ids{first.request, second.request};
    std::array<BrowserModulePresentation, 2> output;
    ASSERT_TRUE(build_browser_module_presentations(session, views, ids, output, error));
    const auto saved = views;
    const auto dependencies = session.dependencies;
    for (int mode = 0; mode < 6; ++mode) {
        if (mode == 0) { std::get<ModuleViewSnapshot>(row().snapshot).name.assign(16385, 'x'); }
        if (mode == 1) { ++row().accepted.module.version; }
        if (mode == 2) { row().phase = BrowserViewPhase::receiving; }
        if (mode == 3) { ++session.dependencies.world; }
        if (mode == 4) { session.dependencies.haks.assign(129, "x"); }
        if (mode == 5) { session.dependencies.tlk = "../outside"; }
        output[0].name = output[1].name = "Unchanged";
        EXPECT_FALSE(build_browser_module_presentations(session, views, ids, output, error)) << mode;
        EXPECT_EQ(output[0].name, "Unchanged");
        EXPECT_EQ(output[1].name, "Unchanged");
        views = saved;
        session.dependencies = dependencies;
    }
    const std::array duplicate{first.request, first.request};
    EXPECT_FALSE(build_browser_module_presentations(session, views, duplicate, output, error));
    EXPECT_FALSE(build_browser_module_presentations(session, views, ids, std::span{output}.first(1), error));
    const std::array excessive{first.request, first.request, first.request};
    std::array<BrowserModulePresentation, 3> too_many;
    EXPECT_FALSE(build_browser_module_presentations(session, views, excessive, too_many, error));
    EXPECT_TRUE(build_browser_module_presentations(session, views, {}, {}, error));
}

TEST_F(BrowserViewsTest, ModuleInstallationAndInvalidationHaveExplicitFailureLifetimes)
{
    discover(32);
    const auto accepted = module();
    download(accepted);
    const auto saved = views;
    BrowserModulePresentation output{.name = "Previous"};
    EXPECT_FALSE(install_browser_module_presentation(session, views, request, output, now + view_transfer_lease_ms, error));
    EXPECT_EQ(output.name, "Previous");
    views.outgoing.push_back("pending");
    EXPECT_FALSE(install_browser_module_presentation(session, views, request, output, now, error));
    EXPECT_TRUE(error.empty());
    EXPECT_EQ(output.name, "Previous");
    views.outgoing.clear();
    row().accepted.toolset = true; // Corrupt control: rejection after presentation handoff.
    EXPECT_FALSE(install_browser_module_presentation(session, views, request, output, now, error));
    EXPECT_EQ(output.request, 0u);
    EXPECT_TRUE(output.name.empty());
    for (int mode = 0; mode < 7; ++mode) {
        views = saved;
        ASSERT_TRUE(install_browser_module_presentation(session, views, request, output, now, error));
        if (mode == 0) { ++output.context.world; }
        if (mode == 1) { ++output.catalog_generation; }
        if (mode == 2) { output.session_directory /= "other-connection"; }
        if (mode == 3) { ++output.details.object.version; }
        if (mode == 4) { views = {}; }
        if (mode == 5) { row().phase = BrowserViewPhase::invalid; }
        if (mode == 6) {
            auto resync = accepted;
            resync.op = ViewInterestOp::resync;
            resync.status = ViewInterestStatus::stale;
            ASSERT_TRUE(receive(resync));
        }
        EXPECT_TRUE(reconcile_browser_module_presentation(session, views, output)) << mode;
        EXPECT_FALSE(reconcile_browser_module_presentation(session, views, output));
        EXPECT_EQ(output.request, 0u);
    }
    views = {};
    EXPECT_TRUE(close_browser_module_presentation(views, output, now, error));
}

TEST_F(BrowserViewsTest, VariablesPreserveTypedPresentationAndFollowOnlyTheirParent)
{
    discover(125);
    live_area();
    const auto area_request = request;
    auto mod = module(2);
    download(mod);
    install(mod);
    (void)drain();
    const auto parent = request;
    auto selected = variables(parent, 3, 2, 1);
    download(selected);
    ObjectVariablePagePresentation presentation;
    ASSERT_TRUE(build_browser_variable_presentations(views, request, {&presentation, 1}, error)) << error;
    EXPECT_TRUE(presentation.snapshot.read_only);
    EXPECT_EQ(presentation.total, 5u);
    EXPECT_EQ(presentation.selection.first, 2u);
    ASSERT_EQ(presentation.snapshot.rows.size(), 1u);
    EXPECT_EQ(presentation.snapshot.rows[0].variable.type, ObjectVariableType::floating);
    EXPECT_TRUE(has_object_variable_warning(presentation.snapshot.rows[0].warnings, ObjectVariableWarning::duplicate_name));
    const auto first_request = request;
    install(selected);
    (void)drain();
    const auto area_identity = views.rows[0].accepted;
    ASSERT_TRUE(close_browser_views(views, {&area_request, 1}, now, error));
    EXPECT_EQ(views.rows[8].phase, BrowserViewPhase::live);
    EXPECT_EQ(drain().size(), 1u);
    auto closed = area_identity;
    closed.op = ViewInterestOp::closed;
    ASSERT_TRUE(receive(closed));
    selected = variables(parent, 4);
    download(selected);
    ObjectVariablePagePresentation replacement;
    ASSERT_TRUE(build_browser_variable_presentations(views, request, {&replacement, 1}, error)) << error;
    EXPECT_EQ(replacement.snapshot.rows.size(), 5u);
    install(selected);
    EXPECT_EQ(views.rows[8].phase, BrowserViewPhase::closing);
    EXPECT_EQ(views.rows[9].phase, BrowserViewPhase::live);
    // Installation sends applied before closing the old page.
    const auto controls = drain();
    ASSERT_EQ(controls.size(), 2u);
    ViewInterestMessage old_close;
    const std::string_view bytes = controls[1];
    ASSERT_TRUE(decode_view_interests({&bytes, 1}, {&old_close, 1}, error));
    EXPECT_EQ(old_close.request, first_request);
    old_close.op = ViewInterestOp::closed;
    ASSERT_TRUE(receive(old_close));
    EXPECT_EQ(views.rows[8].phase, BrowserViewPhase::empty);
    EXPECT_EQ(presentation.snapshot.rows[0].variable.name, "dup");
    ASSERT_TRUE(close_browser_views(views, {&parent, 1}, now, error));
    EXPECT_EQ(views.rows[6].phase, BrowserViewPhase::closing);
    EXPECT_EQ(views.rows[9].phase, BrowserViewPhase::closing);
    EXPECT_EQ(drain().size(), 2u);
    EXPECT_FALSE(build_browser_variable_presentations(views, request, {&replacement, 1}, error));
    EXPECT_EQ(replacement.snapshot.rows.size(), 5u);
}

TEST_F(BrowserViewsTest, VariablesRejectUncorrelatedScopeSequenceAndPages)
{
    for (int mode = 0; mode < 6; ++mode) {
        SCOPED_TRACE(mode);
        session.sequence = 0;
        views = {};
        discover(125);
        live_area();
        const auto parent = request;
        auto accepted = variables(parent, 2);
        if (mode == 0) {
            ++accepted.area.version;
            EXPECT_FALSE(receive(accepted));
        } else if (mode == 1) {
            ++accepted.key.context.sequence;
            EXPECT_FALSE(receive(accepted));
        } else if (mode == 2) {
            views.rows[0].phase = BrowserViewPhase::invalid;
            EXPECT_FALSE(receive(accepted));
        } else {
            auto source = view_test::variables();
            source.context = accepted.key.context;
            if (mode == 3) { --source.pages[0].selection.count; }
            if (mode == 4) { ++source.pages[0].selection.owner.version; }
            if (mode == 5) {
                ++source.pages[0].selection.first;
                source.pages[0].rows.erase(source.pages[0].rows.begin());
            }
            transfer(accepted, source, false);
        }
        EXPECT_FALSE(install_browser_views(views, {&request, 1}, now, error));
    }
}

TEST_F(BrowserViewsTest, VariablesRejectInvalidOpensAndCloseCancelledOrResyncedChildren)
{
    discover();
    const ScalarVariableSelection selection{view_test::area().view.area};
    uint64_t unchanged = 999;
    EXPECT_FALSE(open_browser_variables(session, views, 1, {&selection, 1}, now, unchanged, error));
    EXPECT_EQ(unchanged, 999u);
    views.capabilities = 125;
    EXPECT_FALSE(open_browser_variables(session, views, 0, {&selection, 1}, now, unchanged, error));
    live_area();
    const auto parent = request;
    const auto sequence = session.sequence;
    const std::array duplicated{selection, selection};
    EXPECT_FALSE(open_browser_variables(session, views, parent, duplicated, now, unchanged, error));
    EXPECT_EQ(session.sequence, sequence);
    EXPECT_TRUE(views.outgoing.empty());
    const auto accepted = variables(parent, 2);
    const auto variable_request = request;
    ASSERT_TRUE(close_browser_views(views, {&parent, 1}, now, error));
    EXPECT_TRUE(row().cancelled);
    EXPECT_EQ(drain().size(), 1u);
    ASSERT_TRUE(receive(accepted));
    EXPECT_EQ(row().phase, BrowserViewPhase::closing);
    EXPECT_EQ(drain().size(), 1u);
    auto closed = accepted;
    closed.op = ViewInterestOp::closed;
    ASSERT_TRUE(receive(closed));
    EXPECT_EQ(views.rows[8].phase, BrowserViewPhase::empty);
    EXPECT_FALSE(install_browser_views(views, {&variable_request, 1}, now, error));

    session.sequence = 0;
    views = {};
    discover(125);
    live_area();
    auto next = variables(request, 2);
    download(next);
    ObjectVariablePagePresentation output;
    ASSERT_TRUE(build_browser_variable_presentations(views, request, {&output, 1}, error));
    auto resync = views.rows[0].accepted;
    resync.op = ViewInterestOp::resync;
    resync.status = ViewInterestStatus::stale;
    ASSERT_TRUE(receive(resync));
    EXPECT_EQ(views.rows[8].phase, BrowserViewPhase::closing);
    EXPECT_FALSE(build_browser_variable_presentations(views, request, {&output, 1}, error));
    EXPECT_EQ(output.snapshot.rows.size(), 5u);
    EXPECT_FALSE(install_browser_views(views, {&request, 1}, now, error));
}

TEST_F(BrowserViewsTest, ValueListsKeepDuplicatePositionsColumnsAndParentLifecycle)
{
    discover();
    live_area();
    const auto parent = request;
    auto source = view_test::value_lists();
    const std::array selections{source.pages[0].selection, source.pages[1].selection};
    ASSERT_TRUE(open_browser_lists(session, views, parent, selections, now, request, error));
    EXPECT_EQ(drain().size(), 1u);
    ViewInterestMessage accepted{ViewInterestOp::accepted, {ViewKind::lists, {456, 2, 12}}, request, source.scope};
    source.context = accepted.key.context;
    transfer(accepted, source);
    std::array<ObjectListPresentation, 2> rows;
    ASSERT_TRUE(build_browser_list_presentations(views, request, rows, error));
    ASSERT_EQ(rows[0].items.size(), 2u);
    EXPECT_EQ(rows[0].items[0].key, "130");
    EXPECT_EQ(rows[0].items[1].key, "131");
    EXPECT_EQ(rows[0].items[0].cells, rows[0].items[1].cells);
    EXPECT_EQ(rows[0].items[0].cell_count, 3);
    EXPECT_EQ(rows[0].items[0].enabled_mask, 7);
    EXPECT_EQ(rows[1].items[0].key, "128");
    EXPECT_EQ(rows[1].items[0].cell_count, 1);
    EXPECT_EQ(rows[1].items[0].enabled_mask, 1);
    install(accepted);
    (void)drain();
    ASSERT_TRUE(close_browser_views(views, {&parent, 1}, now, error));
    EXPECT_EQ(drain().size(), 2u);
    EXPECT_FALSE(build_browser_list_presentations(views, accepted.request, rows, error));
    EXPECT_EQ(rows[0].items[0].cells[0], "duplicate"); // Caller owns its prior rows.
}

TEST_F(BrowserViewsTest, ItemPropertiesKeepPositionAndAvailabilityThroughOwnedInstallation)
{
    discover();
    live_area();
    const auto parent = request;
    auto source = view_test::property_lists(true);
    const auto selection = source.pages[0].selection;
    ASSERT_TRUE(open_browser_lists(session, views, parent, {&selection, 1}, now, request, error));
    EXPECT_EQ(drain().size(), 1u);
    ViewInterestMessage accepted{ViewInterestOp::accepted, {ViewKind::lists, {456, 2, 12}}, request, source.scope};
    source.context = accepted.key.context;
    transfer(accepted, source);
    ObjectListPresentation output;
    ASSERT_TRUE(build_browser_list_presentations(views, request, {&output, 1}, error));
    ASSERT_EQ(output.items.size(), 128u);
    EXPECT_EQ(output.items[0].key, "128");
    EXPECT_EQ(output.items.back().key, "255");
    EXPECT_EQ(output.items[0].cell_count, 4);
    EXPECT_EQ(output.items[0].enabled_mask, 1);
    EXPECT_EQ(output.items.back().enabled_mask, 15);
    EXPECT_EQ(output.items[0].cells, output.items.back().cells);
    install(accepted);
    (void)drain();
    ASSERT_TRUE(close_browser_views(views, {&parent, 1}, now, error));
    EXPECT_EQ(drain().size(), 2u);
    EXPECT_FALSE(build_browser_list_presentations(views, accepted.request, {&output, 1}, error));
    EXPECT_EQ(output.items[0].cells[0], std::string(600, 'a'));
}

TEST(CreatureClassPresentations, LocalNumericStateUsesProfileRulesWithoutNativeOwners)
{
    auto& runtime = nw::kernel::runtime();
    const auto owner = nw::ObjectHandle{.id = nw::ObjectID{123456}, .type = nw::ObjectType::creature, .version = 21};
    ASSERT_EQ(nw::kernel::objects().get_object_base(owner), nullptr);
    std::array<nw::CreatureClassState, 2> input{
        nw::CreatureClassState{owner, {{0, 4, 7}, {3, 10, 20}, {7, 999999, 1}}},
        nw::CreatureClassState{nw::ObjectHandle{.id = nw::ObjectID{123457}, .type = nw::ObjectType::creature, .version = 21}, {}}};
    std::array<nw::toolset::CreatureClassPresentationSnapshot, 2> output;
    std::string error;
    ASSERT_TRUE(nw::toolset::build_creature_class_presentations(runtime, input, output, error)) << error;
    EXPECT_EQ(output[0].object, owner);
    EXPECT_EQ(output[0].status, nw::toolset::ObjectDetailsStatus::ready);
    ASSERT_EQ(output[0].rows.size(), 3u);
    EXPECT_EQ(output[0].rows[1].slot, 3);
    EXPECT_EQ(output[0].rows[1].level, 20);
    EXPECT_EQ(output[0].rows[1].minimum_level, 1);
    EXPECT_EQ(output[0].rows[1].maximum_level, 60);
    EXPECT_EQ(output[0].text_view(output[0].rows[2].label), "Class 999999");
    EXPECT_EQ(output[1].status, nw::toolset::ObjectDetailsStatus::ready);
    EXPECT_TRUE(output[1].rows.empty());
    const auto text = output[0].text;
    // A late bad owner preserves both previously installed consumers.
    input[1].rows = {{0, 4, 61}};
    EXPECT_FALSE(nw::toolset::build_creature_class_presentations(runtime, input, output, error));
    EXPECT_EQ(output[0].text, text);
    EXPECT_TRUE(output[1].rows.empty());
    EXPECT_NE(error.find("Class level is outside profile bounds"), error.npos) << error;
    EXPECT_NE(error.find("level=61"), error.npos);
    input[1].rows = {{0, 4, 1}, {0, 10, 2}};
    EXPECT_FALSE(nw::toolset::build_creature_class_presentations(runtime, input, output, error));
    EXPECT_EQ(output[0].text, text);
    EXPECT_FALSE(nw::toolset::build_creature_class_presentations(runtime, input, std::span{output}.first(1), error));
    EXPECT_TRUE(nw::toolset::build_creature_class_presentations(runtime, {}, {}, error));
}

TEST(CreatureClassPresentations, NumericContractsAndLocalRuleTextRejectMalformedBatches)
{
    const auto owner = nw::ObjectHandle{.id = nw::ObjectID{123456}, .type = nw::ObjectType::creature, .version = 21};
    nw::CreatureClassState input{owner, {{11, 4, 90}}};
    std::string error;
    // Core syntax does not impose NWN's eight slots or maximum level 60.
    ASSERT_TRUE(nw::validate_creature_classes({&input, 1}, error)) << error;
    for (auto row : {nw::CreatureClassLevel{-1, 4, 1}, nw::CreatureClassLevel{0, -1, 1}, nw::CreatureClassLevel{0, 4, 0}}) {
        input.rows = {row};
        EXPECT_FALSE(nw::validate_creature_classes({&input, 1}, error));
    }
    input.rows.clear();
    for (int i = 0; i < 129; ++i) {
        input.rows.push_back({i, 4, 1});
    }
    EXPECT_FALSE(nw::validate_creature_classes({&input, 1}, error));
    input.rows.resize(128);
    EXPECT_TRUE(nw::validate_creature_classes({&input, 1}, error));
    const std::array duplicates{input, input};
    EXPECT_FALSE(nw::validate_creature_classes(duplicates, error));
    nw::CreatureClassRule rule{"Local", 1, 100};
    ASSERT_TRUE(nw::validate_creature_class_rules({&rule, 1}, error));
    for (const auto& label : {std::string{}, std::string("bad\0label", 9), std::string("\xff"), std::string(nw::creature_class_text_limit + 1, 'a')}) {
        rule.label = label;
        EXPECT_FALSE(nw::validate_creature_class_rules({&rule, 1}, error));
    }
    rule = {std::string(nw::creature_class_text_limit, 'a'), 1, 100};
    std::vector<nw::CreatureClassRule> rules(65, rule);
    EXPECT_FALSE(nw::validate_creature_class_rules(rules, error));
}

TEST(CreatureClassPresentations, LocalWrapperUsesTheSameBatchAndRejectsDestroyedOwners)
{
    auto& objects = nw::kernel::objects();
    auto& runtime = nw::kernel::runtime();
    auto* creature = objects.load_file<nw::Creature>("test_data/user/development/test_creature.utc");
    ASSERT_NE(creature, nullptr);
    const auto owner = creature->handle();
    auto cleanup = scope_exit([&] { if (objects.valid(owner)) { objects.destroy(owner); } });
    nw::CreatureClassState state;
    std::string error;
    ASSERT_TRUE(runtime.profile_creature_classes({&owner, 1}, {&state, 1}, error)) << error;
    ASSERT_FALSE(state.rows.empty());
    nw::toolset::CreatureClassPresentationSnapshot batch, local;
    ASSERT_TRUE(nw::toolset::build_creature_class_presentations(runtime, {&state, 1}, {&batch, 1}, error)) << error;
    nw::toolset::build_creature_class_presentation(runtime, owner, local);
    EXPECT_EQ(local.status, nw::toolset::ObjectDetailsStatus::ready) << local.diagnostic;
    EXPECT_EQ(local.object, owner);
    EXPECT_EQ(local.text, batch.text);
    ASSERT_EQ(local.rows.size(), state.rows.size());
    for (size_t i = 0; i < state.rows.size(); ++i) {
        EXPECT_EQ(local.rows[i].slot, state.rows[i].slot);
        EXPECT_EQ(local.rows[i].level, state.rows[i].level);
        EXPECT_EQ(local.rows[i].minimum_level, batch.rows[i].minimum_level);
        EXPECT_EQ(local.rows[i].maximum_level, batch.rows[i].maximum_level);
    }
    objects.destroy(owner);
    nw::toolset::build_creature_class_presentation(runtime, owner, local);
    EXPECT_EQ(local.status, nw::toolset::ObjectDetailsStatus::invalid_object);
    EXPECT_TRUE(local.rows.empty());
    // Existing captured state still formats successfully after native teardown.
    ASSERT_TRUE(nw::toolset::build_creature_class_presentations(runtime, {&state, 1}, {&local, 1}, error)) << error;
    EXPECT_EQ(local.text, batch.text);
}

namespace {
TEST_F(BrowserViewsTest, InformationDiscoveryIsExplicitAndNeedsNoAreaOrLocalProfile)
{
    discover(256);
    EXPECT_TRUE(std::ranges::all_of(views.rows, [](const auto& view) { return view.phase == BrowserViewPhase::empty; }));
    const auto accepted = information(1);
    auto source = information_source();
    source.context = accepted.key.context;
    transfer(accepted, source);
    ASSERT_FALSE(HasFatalFailure());
    EXPECT_EQ(browser_information(views, request), nullptr); // Receipt alone is not installed discovery.
    EXPECT_TRUE(drain().empty());
    install(accepted);
    (void)drain();
    const auto* metadata = browser_information(views, request);
    ASSERT_NE(metadata, nullptr);
    EXPECT_EQ(metadata->views[0].name, "status");
    EXPECT_EQ(views.rows[0].phase, BrowserViewPhase::empty);
    EXPECT_TRUE(session.complete.empty());
    const auto sequence = session.sequence;
    uint64_t rejected = 999;
    EXPECT_FALSE(open_browser_information(session, views, now, rejected, error));
    EXPECT_EQ(rejected, 999);
    EXPECT_EQ(session.sequence, sequence);
    EXPECT_EQ(browser_information(views, 999), nullptr);
    ASSERT_TRUE(close_browser_views(views, {&request, 1}, now, error));
    EXPECT_EQ(browser_information(views, request), nullptr);
    EXPECT_TRUE(std::holds_alternative<std::monostate>(row().snapshot));
}

TEST_F(BrowserViewsTest, NewerMetadataCanDescribeAnUnchangedOlderRoot)
{
    discover(381);
    live_area();
    const auto root_cut = views.rows[0].accepted.key.context.sequence;
    auto metadata = information();
    metadata.key.context.sequence = root_cut + 1;
    auto source = information_source();
    source.context = metadata.key.context;
    transfer(metadata, source);
    install(metadata);
    (void)drain();
    ASSERT_FALSE(HasFatalFailure());
    const auto accepted = propsets(metadata.request);
    EXPECT_EQ(accepted.key.context.sequence, root_cut);
    transfer(accepted, propset_source(accepted));
    ASSERT_FALSE(HasFatalFailure());
    PropsetBaseline values;
    ASSERT_TRUE(build_browser_propset_values(views, accepted.request, values, error)) << error;
    install(accepted);
    EXPECT_EQ(views.rows[13].phase, BrowserViewPhase::live);
}

TEST_F(BrowserViewsTest, NamedPropsetsRequireBothInstalledParentsAndOwnOnlySelectedPages)
{
    discover(381);
    live_area();
    const auto area = views.rows[0].request;
    const auto metadata = live_information();
    const auto accepted = propsets(metadata.request);
    PropsetBaseline values;
    EXPECT_FALSE(build_browser_propset_values(views, request, values, error));
    transfer(accepted, propset_source(accepted));
    ASSERT_FALSE(HasFatalFailure());
    ASSERT_TRUE(build_browser_propset_values(views, request, values, error)) << error;
    EXPECT_EQ(values.integers, (std::vector<int32_t>{-3, 7, 7}));
    EXPECT_TRUE(values.booleans.empty());
    EXPECT_TRUE(drain().empty());
    install(accepted);
    (void)drain();
    EXPECT_FALSE(open_browser_propsets(session, views, area, metadata.request, {}, now, request, error));
    const auto old = values;
    ASSERT_TRUE(close_browser_views(views, {&area, 1}, now, error)) << error;
    EXPECT_EQ(views.rows[13].phase, BrowserViewPhase::closing);
    EXPECT_TRUE(std::holds_alternative<std::monostate>(views.rows[13].snapshot));
    EXPECT_NE(browser_information(views, metadata.request), nullptr);
    EXPECT_FALSE(build_browser_propset_values(views, accepted.request, values, error));
    EXPECT_EQ(values, old); // Caller owns its prior result; failed reads don't publish defaults.
    EXPECT_EQ(drain().size(), 2);
}

TEST_F(BrowserViewsTest, NamedPropsetRequestsRejectInvalidSelectionsWithoutConsumingIdentity)
{
    discover(381);
    live_area();
    const auto metadata = live_information();
    const auto original = views;
    const auto sequence = session.sequence;
    const auto source = propset_test::request();
    ASSERT_FALSE(source.fields.empty());
    const PropsetViewSelection valid{source.fields.front().target.owner, 1, smalls::PropsetClient::toolset};
    uint64_t result = 999;
    for (int mode = 0; mode < 10; ++mode) {
        views = original;
        auto selection = valid;
        uint64_t parent = views.rows[0].request, manifest = metadata.request;
        switch (mode) {
        case 0:
            views.capabilities &= ~256u;
            break;
        case 1:
            parent = 999;
            break;
        case 2:
            manifest = 999;
            break;
        case 3:
            views.rows[0].phase = BrowserViewPhase::applying;
            break;
        case 4:
            views.rows[12].phase = BrowserViewPhase::ready;
            break;
        case 5:
            selection.view = 0;
            break;
        case 6:
            selection.view = 2;
            break;
        case 7:
            selection.client = smalls::PropsetClient::shared;
            break;
        case 8:
            selection.count = 129;
            break;
        case 9:
            selection.first = 65537;
            break;
        }
        EXPECT_FALSE(open_browser_propsets(session, views, parent, manifest, {&selection, 1}, now, result, error)) << mode;
        EXPECT_EQ(result, 999);
        EXPECT_EQ(session.sequence, sequence);
        EXPECT_EQ(views.rows[13].phase, BrowserViewPhase::empty);
        EXPECT_TRUE(views.outgoing.empty());
    }
    views = original;
    const std::array repeated{valid, valid};
    EXPECT_FALSE(open_browser_propsets(session, views, views.rows[0].request, metadata.request, repeated, now, result, error));
    EXPECT_FALSE(open_browser_propsets(session, views, views.rows[0].request, metadata.request, {}, now, result, error));
    const std::vector<PropsetViewSelection> too_many(17, valid);
    EXPECT_FALSE(open_browser_propsets(session, views, views.rows[0].request, metadata.request, too_many, now, result, error));
    EXPECT_EQ(session.sequence, sequence);
}

TEST_F(BrowserViewsTest, NamedPropsetsRejectWrongAcceptanceAndUnrequestedCompleteValues)
{
    discover(381);
    live_area();
    const auto metadata = live_information();
    const auto original = views;
    const auto sequence = session.sequence;
    for (int mode = 0; mode < 9; ++mode) {
        views = original;
        session.sequence = sequence;
        const auto accepted = propsets(metadata.request);
        if (mode < 4) {
            auto bad = accepted;
            if (mode == 0) { ++bad.propset_generation; }
            if (mode == 1) { ++bad.manifest_subscription; }
            if (mode == 2) { ++bad.key.context.sequence; }
            if (mode == 3) { ++bad.area.version; }
            EXPECT_FALSE(receive(bad)) << mode;
            continue;
        }
        auto source = propset_source(accepted);
        if (mode == 4) { ++source.baseline.generation; }
        if (mode == 5) { ++source.baseline.fields[0].target.owner.version; }
        if (mode == 6) { source.baseline.fields[0].target.field = 1; }
        if (mode == 7) { ++source.baseline.fields[0].total; }
        if (mode == 8) { std::swap(source.baseline.fields[0], source.baseline.fields[1]); }
        transfer(accepted, source, false);
        ASSERT_FALSE(HasFatalFailure()) << mode;
        PropsetBaseline values;
        EXPECT_FALSE(build_browser_propset_values(views, request, values, error));
    }
}

TEST_F(BrowserViewsTest, PropsetRulesStampCorrelatesAcceptancePayloadAndOwnedReads)
{
    discover(381);
    live_area();
    const auto metadata = live_information();
    const auto original = views;
    const auto sequence = session.sequence;
    for (int mode = 0; mode < 4; ++mode) {
        views = original;
        session.sequence = sequence;
        auto accepted = propsets(metadata.request, 3, smalls::PropsetClient::toolset, mode == 0 ? 0 : 77);
        if (mode == 0) { accepted.catalogue_generation = 77; } // Accept current host rules.
        if (mode == 1) {
            ++accepted.catalogue_generation;
            EXPECT_FALSE(receive(accepted));
            EXPECT_NE(error.find("requested catalogue generation 77 received 78"), std::string::npos);
            continue;
        }
        auto source = propset_source(accepted);
        if (mode == 2) { ++source.baseline.catalogue_generation; }
        transfer(accepted, source, mode != 2);
        ASSERT_FALSE(HasFatalFailure());
        PropsetBaseline output;
        if (mode == 2) {
            EXPECT_NE(error.find("baseline catalogue generation 78 accepted 77"), std::string::npos);
            EXPECT_FALSE(build_browser_propset_values(views, request, output, error));
            continue;
        }
        ASSERT_TRUE(build_browser_propset_values(views, request, output, error)) << error;
        EXPECT_EQ(output, source.baseline);
        EXPECT_EQ(output.catalogue_generation, 77u);
        const auto retained = output;
        ++std::get<PropsetBaselineView>(row().snapshot).baseline.catalogue_generation;
        EXPECT_FALSE(build_browser_propset_values(views, request, output, error));
        EXPECT_NE(error.find("baseline catalogue generation 78 accepted 77"), std::string::npos);
        EXPECT_EQ(output, retained);
    }
}

TEST_F(BrowserViewsTest, ManifestCloseCancelsPendingPropsetsAndCorrelatesDelayedAcceptance)
{
    discover(381);
    live_area();
    const auto metadata = live_information();
    const auto accepted = propsets(metadata.request);
    ASSERT_TRUE(close_browser_views(views, {&metadata.request, 1}, now, error)) << error;
    EXPECT_TRUE(row().cancelled);
    EXPECT_EQ(drain().size(), 1);
    auto closed = metadata;
    closed.op = ViewInterestOp::closed;
    ASSERT_TRUE(receive(closed));
    ASSERT_TRUE(receive(accepted)) << error; // Expected manifest ID survives its parent's destruction.
    EXPECT_EQ(row().phase, BrowserViewPhase::closing);
    EXPECT_EQ(drain().size(), 1);
    EXPECT_TRUE(receive(ViewTransferMessage{ViewTransferOp::begin, accepted.key, 128}));
    closed = accepted;
    closed.op = ViewInterestOp::closed;
    ASSERT_TRUE(receive(closed)) << error;
    EXPECT_EQ(views.rows[13].phase, BrowserViewPhase::empty);
    EXPECT_EQ(views.rows[0].phase, BrowserViewPhase::live);
    const auto replacement = live_information(4);
    EXPECT_GT(replacement.key.context.subscription, metadata.key.context.subscription);
    EXPECT_EQ(views.rows[13].phase, BrowserViewPhase::empty);
}

TEST_F(BrowserViewsTest, ManifestGenerationMismatchAndResyncNeverExposeSelectedValues)
{
    discover(381);
    live_area();
    const auto saved = views;
    const auto sequence = session.sequence;
    const auto accepted = information();
    auto source = information_source();
    source.context = accepted.key.context;
    ++source.manifest.generation;
    transfer(accepted, source, false);
    ASSERT_FALSE(HasFatalFailure());
    EXPECT_EQ(browser_information(views, request), nullptr);
    views = saved;
    session.sequence = sequence;
    const auto metadata = live_information();
    const auto values = propsets(metadata.request);
    transfer(values, propset_source(values));
    install(values);
    (void)drain();
    auto invalidated = metadata;
    invalidated.op = ViewInterestOp::resync;
    invalidated.status = ViewInterestStatus::stale;
    ASSERT_TRUE(receive(invalidated)) << error;
    EXPECT_EQ(views.rows[12].phase, BrowserViewPhase::invalid);
    EXPECT_EQ(views.rows[13].phase, BrowserViewPhase::closing);
    EXPECT_EQ(browser_information(views, metadata.request), nullptr);
    PropsetBaseline output;
    EXPECT_FALSE(build_browser_propset_values(views, values.request, output, error));
    EXPECT_TRUE(std::holds_alternative<std::monostate>(views.rows[13].snapshot));
}
}

namespace {
TEST_F(BrowserViewsTest, ModulePropsetsUseTheSameManifestAndCloseOnlyTheirSelectedBatch)
{
    discover(381);
    const auto parent = module(1);
    download(parent);
    install(parent);
    (void)drain();
    const auto metadata = information(2);
    auto schema = information_source();
    schema.context = metadata.key.context;
    schema.manifest.schemas[0].object_type = ObjectType::invalid;
    transfer(metadata, schema);
    install(metadata);
    (void)drain();
    const PropsetViewSelection selected{parent.module, 1, smalls::PropsetClient::toolset};
    ASSERT_TRUE(open_browser_propsets(session, views, parent.request, metadata.request, {&selected, 1}, now, request, error)) << error;
    const auto output = drain();
    ASSERT_EQ(output.size(), 1);
    const std::string_view wire = output[0];
    ViewInterestMessage accepted;
    ASSERT_TRUE(decode_view_interests({&wire, 1}, {&accepted, 1}, error));
    EXPECT_EQ(accepted.module, parent.module);
    EXPECT_EQ(accepted.area, ObjectHandle{});
    accepted.op = ViewInterestOp::accepted;
    accepted.key.context = {456, 3, 12};
    accepted.propset_fields.clear();
    accepted.source_sequence = 0;
    auto source = propset_source(accepted);
    for (auto& field : source.baseline.fields) {
        field.target.owner = parent.module;
    }
    transfer(accepted, source);
    ASSERT_FALSE(HasFatalFailure());
    PropsetBaseline values;
    ASSERT_TRUE(build_browser_propset_values(views, request, values, error)) << error;
    EXPECT_EQ(values.fields[0].target.owner, parent.module);
    ASSERT_TRUE(close_browser_views(views, {&request, 1}, now, error));
    EXPECT_EQ(views.rows[6].phase, BrowserViewPhase::live);
    EXPECT_NE(browser_information(views, metadata.request), nullptr);
}

TEST_F(BrowserViewsTest, InformationAndPropsetInstallationRetainExistingLeases)
{
    discover(381);
    live_area();
    const auto metadata = live_information();
    const auto accepted = propsets(metadata.request);
    transfer(accepted, propset_source(accepted));
    ASSERT_FALSE(HasFatalFailure());
    now = row().progress_ms + view_transfer_lease_ms;
    EXPECT_FALSE(install_browser_views(views, {&request, 1}, now, error));
    std::array<std::string, 4> output;
    EXPECT_FALSE(next_browser_view_messages(views, output, now, error));
    EXPECT_NE(browser_information(views, metadata.request), nullptr); // Only the selected install stalled.
}
}

TEST(CreatureClassPresentations, NamedRowsAreOwnedReadOnlyTextWithoutLocalRulesOrEditTargets)
{
    using namespace nw;
    using namespace nw::toolset;
    const ObjectHandle owner{ObjectID{123456}, ObjectType::creature, 23};
    std::array<NamedInspection, 2> source{
        NamedInspection{{owner, "alternate_progression", 2}, {{"Paths", "Scholar <A>", "rank ninety"}, {"Paths", "Scholar <A>", ""}}},
        NamedInspection{{ObjectHandle{ObjectID{123457}, ObjectType::creature, 23}, "alternate_progression", 2}, {}}};
    std::array<CreatureClassPresentationSnapshot, 2> output;
    std::string error;
    ASSERT_TRUE(build_readonly_class_presentations(source, output, error)) << error;
    ASSERT_EQ(output[0].rows.size(), 2);
    EXPECT_TRUE(output[0].read_only);
    EXPECT_TRUE(output[1].read_only);
    EXPECT_EQ(output[1].status, ObjectDetailsStatus::ready);
    for (const auto& row : output[0].rows) {
        EXPECT_EQ(row.slot, -1);
    }
    source = {};
    EXPECT_EQ(output[0].object, owner);
    EXPECT_EQ(output[0].text_view(output[0].rows[0].label), "Scholar <A>");
    EXPECT_EQ(output[0].text_view(output[0].rows[0].value), "rank ninety");
    EXPECT_TRUE(output[0].text_view(output[0].rows[1].value).empty());
    EXPECT_TRUE(output[1].rows.empty());
}

TEST(CreatureClassPresentations, NamedRowsRejectUnrepresentableGroupsAndMalformedLateOwnersAtomically)
{
    using namespace nw;
    using namespace nw::toolset;
    const ObjectHandle owner{ObjectID{123456}, ObjectType::creature, 23};
    std::array<NamedInspection, 2> source{
        NamedInspection{{owner, "paths", 2}, {{"Paths", "Scholar", "9"}}},
        NamedInspection{{ObjectHandle{ObjectID{123457}, ObjectType::creature, 23}, "paths", 2}, {}}};
    std::array<CreatureClassPresentationSnapshot, 2> output;
    std::string error;
    ASSERT_TRUE(build_readonly_class_presentations(source, output, error)) << error;
    const auto text = output[0].text;
    const auto good = source[1];
    for (int mode = 0; mode < 4; ++mode) {
        source[1] = good;
        if (mode == 0) { source[1].selection.object.type = ObjectType::item; }
        if (mode == 1) { source[1].rows = {{"A", "one", "1"}, {"B", "two", "2"}}; }
        if (mode == 2) { source[1].rows = {{"A", "", "1"}}; }
        if (mode == 3) { source[1].rows = {{"A", "label", std::string(object_inspection_text_limit + 1, 'v')}}; }
        EXPECT_FALSE(build_readonly_class_presentations(source, output, error)) << mode;
        EXPECT_EQ(output[0].text, text);
        EXPECT_TRUE(output[1].rows.empty());
        EXPECT_TRUE(output[0].read_only);
    }
    EXPECT_FALSE(build_readonly_class_presentations(source, std::span{output}.first(1), error));
    EXPECT_TRUE(build_readonly_class_presentations({}, {}, error));
}

namespace {
TEST_F(BrowserViewsTest, NamedPresentationsOwnTextAndCloseWithEitherParent)
{
    discover(893);
    live_area();
    const auto metadata = live_presentation_information();
    const auto accepted = presentations(metadata.request);
    std::vector<NamedInspection> rows;
    EXPECT_FALSE(build_browser_presentations(views, request, rows, error));
    transfer(accepted, presentation_source(accepted));
    ASSERT_FALSE(HasFatalFailure());
    ASSERT_TRUE(build_browser_presentations(views, request, rows, error)) << error;
    ASSERT_EQ(rows.size(), 1);
    EXPECT_EQ(rows[0].rows[0].value, "seventh");
    CreatureClassPresentationSnapshot presentation;
    ASSERT_TRUE(build_readonly_class_presentations(rows, {&presentation, 1}, error));
    EXPECT_TRUE(presentation.read_only);
    EXPECT_TRUE(drain().empty()); // Receipt did not acknowledge installation.
    install(accepted);
    (void)drain();
    ASSERT_TRUE(close_browser_views(views, {&metadata.request, 1}, now, error));
    EXPECT_EQ(row().phase, BrowserViewPhase::closing);
    EXPECT_TRUE(std::holds_alternative<std::monostate>(row().snapshot));
    EXPECT_EQ(views.rows[0].phase, BrowserViewPhase::live);
    const auto owned = rows;
    EXPECT_FALSE(build_browser_presentations(views, request, rows, error));
    EXPECT_EQ(rows, owned);
    EXPECT_TRUE(presentation.read_only);
    EXPECT_EQ(drain().size(), 2);
}

TEST_F(BrowserViewsTest, NamedPresentationsRejectInvalidDemandAndUncorrelatedReplies)
{
    discover(893);
    live_area();
    const auto metadata = live_presentation_information();
    const auto original = views;
    const auto sequence = session.sequence;
    for (int mode = 0; mode < 7; ++mode) {
        views = original;
        NamedInspectionSelection selected{view_test::inspections().views[0].selection.object, "status", 2};
        auto parent = views.rows[0].request, manifest = metadata.request;
        switch (mode) {
        case 0:
            views.capabilities &= ~512u;
            break;
        case 1:
            selected.view = "missing";
            break;
        case 2:
            selected.client = 3;
            break;
        case 3:
            parent = 999;
            break;
        case 4:
            manifest = 999;
            break;
        case 5:
            views.rows[12].phase = BrowserViewPhase::ready;
            break;
        case 6:
            views.rows[0].phase = BrowserViewPhase::applying;
            break;
        }
        uint64_t unchanged = 999;
        EXPECT_FALSE(open_browser_presentations(session, views, parent, manifest, {&selected, 1}, now, unchanged, error)) << mode;
        EXPECT_EQ(unchanged, 999);
        EXPECT_EQ(session.sequence, sequence);
        EXPECT_TRUE(views.outgoing.empty());
    }
    for (int mode = 0; mode < 9; ++mode) {
        SCOPED_TRACE(mode);
        views = original;
        session.sequence = sequence;
        auto accepted = presentations(metadata.request);
        auto source = presentation_source(accepted);
        if (mode < 3) {
            if (mode == 0) { ++accepted.propset_generation; }
            if (mode == 1) { ++accepted.manifest_subscription; }
            if (mode == 2) { ++accepted.key.context.sequence; }
            EXPECT_FALSE(receive(accepted));
        } else {
            if (mode == 3) { ++source.generation; }
            if (mode == 4) { ++source.manifest_subscription; }
            if (mode == 5) { ++source.information[0].selection.object.version; }
            if (mode == 6) { source.information[0].selection.client = 1; }
            if (mode == 7) { source.information[0].selection.view = "other"; }
            if (mode == 8) { source.information[0].selection.language = LanguageID::french; }
            transfer(accepted, source, false);
        }
        EXPECT_NE(row().phase, BrowserViewPhase::ready);
        std::vector<NamedInspection> preserved{NamedInspection{NamedInspectionSelection{view_test::inspections().views[0].selection.object, "retained", 1}, {}}};
        const auto old = preserved;
        EXPECT_FALSE(build_browser_presentations(views, request, preserved, error));
        EXPECT_EQ(preserved, old);
    }
}

TEST_F(BrowserViewsTest, SelectedItemInformationUsesDeclaredViewAndClosesWithItsPage)
{
    discover(1917);
    live_area();
    const auto page = inventory(2);
    download(page);
    install(page);
    (void)drain();
    const auto metadata = information(3);
    auto manifest = information_source();
    manifest.context = metadata.key.context;
    manifest.manifest.views[0].name = "alternate_item";
    manifest.manifest.views[0].presentation_clients = 3;
    transfer(metadata, manifest);
    install(metadata);
    (void)drain();

    NamedInspectionSelection selected{view_test::inventory_pages().pages[0].items[0].item,
        "alternate_item", 1};
    const auto sequence = session.sequence;
    uint64_t unchanged = 999;
    auto foreign = selected;
    foreign.object.id = ObjectID{400};
    EXPECT_FALSE(open_browser_inventory_presentations(session, views, page.request, metadata.request,
        {&foreign, 1}, now, unchanged, error));
    foreign = selected;
    ++foreign.object.version;
    EXPECT_FALSE(open_browser_inventory_presentations(session, views, page.request, metadata.request,
        {&foreign, 1}, now, unchanged, error));
    foreign = selected;
    foreign.object.type = ObjectType::creature;
    EXPECT_FALSE(open_browser_inventory_presentations(session, views, page.request, metadata.request,
        {&foreign, 1}, now, unchanged, error));
    EXPECT_FALSE(open_browser_inventory_presentations(session, views, 999, metadata.request,
        {&selected, 1}, now, unchanged, error));
    auto missing = selected;
    missing.view = "missing";
    EXPECT_FALSE(open_browser_inventory_presentations(session, views, page.request, metadata.request,
        {&missing, 1}, now, unchanged, error));
    views.rows[14].phase = BrowserViewPhase::ready;
    EXPECT_FALSE(open_browser_inventory_presentations(session, views, page.request, metadata.request,
        {&selected, 1}, now, unchanged, error));
    views.rows[14].phase = BrowserViewPhase::live;
    EXPECT_EQ(unchanged, 999u);
    EXPECT_EQ(session.sequence, sequence);
    EXPECT_TRUE(views.outgoing.empty());

    ASSERT_TRUE(open_browser_inventory_presentations(session, views, page.request, metadata.request,
        {&selected, 1}, now, request, error))
        << error;
    const auto outgoing = drain();
    ASSERT_EQ(outgoing.size(), 1u);
    const std::string_view wire = outgoing[0];
    ViewInterestMessage accepted;
    ASSERT_TRUE(decode_view_interests({&wire, 1}, {&accepted, 1}, error)) << error;
    EXPECT_EQ(accepted.information, std::vector{selected});
    EXPECT_EQ(accepted.area, page.area);
    EXPECT_EQ(accepted.source_sequence, page.key.context.sequence);
    accepted.op = ViewInterestOp::accepted;
    accepted.key.context = {456, 4, accepted.source_sequence};
    accepted.source_sequence = 0;
    accepted.information.clear();
    InspectionViewSnapshot source{accepted.key.context, accepted.area, {},
        accepted.propset_generation, accepted.manifest_subscription,
        {{selected, {{"Inventory", "Name", "Alternate bag"}}}}};
    transfer(accepted, source);
    std::vector<NamedInspection> rows;
    ASSERT_TRUE(build_browser_presentations(views, accepted.request, rows, error)) << error;
    ASSERT_EQ(rows.size(), 1u);
    EXPECT_EQ(rows[0].rows[0].value, "Alternate bag");
    install(accepted);
    (void)drain();
    const auto installed = views;
    ASSERT_TRUE(close_browser_views(views, {&page.request, 1}, now, error)) << error;
    EXPECT_EQ(row().phase, BrowserViewPhase::closing);
    EXPECT_TRUE(std::holds_alternative<std::monostate>(row().snapshot));
    EXPECT_FALSE(build_browser_presentations(views, accepted.request, rows, error));
    EXPECT_EQ(rows[0].rows[0].value, "Alternate bag");
    EXPECT_EQ(drain().size(), 2u);

    views = installed;
    auto resync = page;
    resync.op = ViewInterestOp::resync;
    resync.status = ViewInterestStatus::stale;
    ASSERT_TRUE(receive(resync)) << error;
    EXPECT_EQ(row().phase, BrowserViewPhase::closing);
    EXPECT_TRUE(std::holds_alternative<std::monostate>(row().snapshot));
    EXPECT_EQ(drain().size(), 1u);
}

TEST_F(BrowserViewsTest, NamedPresentationCancellationRetainsIdentityAfterManifestCloses)
{
    discover(893);
    live_area();
    const auto metadata = live_presentation_information();
    const auto accepted = presentations(metadata.request);
    ASSERT_TRUE(close_browser_views(views, {&metadata.request, 1}, now, error));
    EXPECT_TRUE(row().cancelled);
    (void)drain();
    ASSERT_TRUE(receive(accepted)) << error;
    EXPECT_EQ(row().phase, BrowserViewPhase::closing);
    const auto outgoing = drain();
    ASSERT_EQ(outgoing.size(), 1);
    const std::string_view bytes = outgoing[0];
    ViewInterestMessage close;
    ASSERT_TRUE(decode_view_interests({&bytes, 1}, {&close, 1}, error));
    EXPECT_EQ(close.op, ViewInterestOp::close);
    EXPECT_EQ(close.propset_generation, accepted.propset_generation);
    EXPECT_EQ(close.manifest_subscription, accepted.manifest_subscription);
}
}

namespace {
class BrowserRuleViewsTest : public BrowserViewsTest {
protected:
    ViewInterestMessage rules(uint64_t subscription = 10, uint64_t generation = 9)
    {
        EXPECT_TRUE(open_browser_rule_catalogues(session, views, now, request, error)) << error;
        const auto output = drain();
        EXPECT_EQ(output.size(), 1u);
        if (output.empty()) { return {}; }
        const std::string_view bytes = output[0];
        ViewInterestMessage accepted;
        EXPECT_TRUE(decode_view_interests({&bytes, 1}, {&accepted, 1}, error)) << error;
        EXPECT_EQ(accepted.key.kind, ViewKind::rule_catalogue_manifest);
        accepted.op = ViewInterestOp::accepted;
        accepted.key.context = {456, subscription, 12};
        accepted.catalogue_generation = generation;
        return accepted;
    }
    RuleCatalogueManifestView metadata(const ViewInterestMessage& accepted)
    {
        auto result = rule_test::manifest();
        result.context = accepted.key.context;
        result.generation = accepted.catalogue_generation;
        return result;
    }
    ViewInterestMessage live_rules()
    {
        auto accepted = rules();
        transfer(accepted, metadata(accepted));
        install(accepted);
        (void)drain();
        return accepted;
    }
    ViewInterestMessage pages(const ViewInterestMessage& parent, uint32_t page = 0, uint64_t subscription = 11)
    {
        const RuleCatalogueRequest selected{456, parent.catalogue_generation, 1, page};
        EXPECT_TRUE(open_browser_rule_catalogue_pages(session, views, parent.request, {&selected, 1}, now, request, error)) << error;
        const auto output = drain();
        EXPECT_EQ(output.size(), 1u);
        if (output.empty()) { return {}; }
        const std::string_view bytes = output[0];
        ViewInterestMessage accepted;
        EXPECT_TRUE(decode_view_interests({&bytes, 1}, {&accepted, 1}, error)) << error;
        EXPECT_EQ(accepted.catalogue_pages, (std::vector{selected}));
        accepted.op = ViewInterestOp::accepted;
        accepted.key.context = {456, subscription, 13};
        accepted.catalogue_pages.clear();
        return accepted;
    }
    RuleCataloguePagesView values(const ViewInterestMessage& accepted, uint32_t page = 0)
    {
        auto result = rule_test::pages(page);
        result.context = accepted.key.context;
        result.generation = accepted.catalogue_generation;
        result.manifest_subscription = accepted.manifest_subscription;
        return result;
    }
    void closed(const ViewInterestMessage& accepted)
    {
        ASSERT_TRUE(close_browser_views(views, {&accepted.request, 1}, now, error)) << error;
        (void)drain();
        auto reply = accepted;
        reply.op = ViewInterestOp::closed;
        ASSERT_TRUE(receive(reply)) << error;
    }
};

TEST_F(BrowserRuleViewsTest, DiscoveryReceiptAndInstallationAreSeparateFromReusableCachedRecords)
{
    discover(read_rule_catalogues | read_area_views | read_toolset_views);
    EXPECT_EQ(views.rule_catalogues.manifest().generation, 0u);
    const auto parent = rules();
    transfer(parent, metadata(parent));
    EXPECT_EQ(views.rule_catalogues.manifest().generation, 0u);
    EXPECT_EQ(browser_rule_catalogues(views, parent.request), nullptr);
    ASSERT_TRUE(install_browser_views(views, {&parent.request, 1}, now, error)) << error;
    EXPECT_EQ(browser_rule_catalogues(views, parent.request), nullptr); // Server has not acknowledged application.
    auto applied = parent;
    applied.op = ViewInterestOp::applied;
    ASSERT_TRUE(receive(applied)) << error;
    (void)drain();
    ASSERT_NE(browser_rule_catalogues(views, parent.request), nullptr);
    for (uint32_t page = 0; page < 3; ++page) {
        const auto accepted = pages(parent, page, 11 + page);
        transfer(accepted, values(accepted, page));
        const RuleCatalogueRequest selected{456, 9, 1, page};
        smalls::RecordPage output;
        EXPECT_FALSE(read_cached_rule_catalogue_pages(views.rule_catalogues, {&selected, 1}, {&output, 1}, error));
        install(accepted);
        (void)drain();
        ASSERT_TRUE(read_cached_rule_catalogue_pages(*browser_rule_catalogues(views, parent.request), {&selected, 1}, {&output, 1}, error)) << error;
        EXPECT_EQ(output.integers.front(), int32_t(page * 128) * 3 - 100);
        closed(accepted);
        EXPECT_NE(browser_rule_catalogues(views, parent.request), nullptr);
    }
    EXPECT_TRUE(views.rule_catalogues.complete(1));
    const auto retained = views.rule_catalogues.retained_bytes();
    const auto area = open(14);
    download(area);
    install(area);
    (void)drain();
    closed(area);
    EXPECT_EQ(views.rule_catalogues.retained_bytes(), retained);
    closed(parent);
    EXPECT_EQ(browser_rule_catalogues(views, parent.request), nullptr);
    EXPECT_EQ(views.rule_catalogues.retained_bytes(), 0u);
}

TEST_F(BrowserRuleViewsTest, InvalidLocalBatchesPreserveCountersControlsAndExistingMetadata)
{
    discover(read_rule_catalogues);
    const auto parent = live_rules();
    const auto previous = views.rule_catalogues.manifest();
    const auto sequence = session.sequence;
    const auto last = views.last_request;
    uint64_t result = 777;
    for (int mode = 0; mode < 9; ++mode) {
        std::vector<RuleCatalogueRequest> selections{{456, 9, 1, 0}};
        if (mode == 0) { selections.clear(); }
        if (mode == 1) { selections.resize(17, selections[0]); }
        if (mode == 2) { selections.push_back(selections[0]); }
        if (mode == 3) { selections[0].world = 457; }
        if (mode == 4) { selections[0].generation = 10; }
        if (mode == 5) { selections[0].catalogue = 0; }
        if (mode == 6) { selections[0].catalogue = 2; }
        if (mode == 7) { selections[0].page = 3; }
        EXPECT_FALSE(open_browser_rule_catalogue_pages(session, views, mode == 8 ? 0 : parent.request, selections, now, result, error)) << mode;
        EXPECT_EQ(result, 777u);
        EXPECT_EQ(session.sequence, sequence);
        EXPECT_EQ(views.last_request, last);
        EXPECT_TRUE(views.outgoing.empty());
        EXPECT_EQ(views.rule_catalogues.manifest(), previous);
        EXPECT_EQ(views.rows[19].phase, BrowserViewPhase::empty);
    }
    views.capabilities = 0;
    const RuleCatalogueRequest selected{456, 9, 1, 0};
    EXPECT_FALSE(open_browser_rule_catalogue_pages(session, views, parent.request, {&selected, 1}, now, result, error));
}

TEST_F(BrowserRuleViewsTest, ParentCancelBeforePageAcceptanceClearsCacheAndClosesLateIdentity)
{
    discover(read_rule_catalogues);
    const auto parent = live_rules();
    const auto first = pages(parent);
    transfer(first, values(first));
    install(first);
    (void)drain();
    closed(first);
    const auto pending_page = pages(parent, 1, 12);
    ASSERT_TRUE(close_browser_views(views, {&parent.request, 1}, now, error)) << error;
    EXPECT_EQ(views.rule_catalogues.retained_bytes(), 0u);
    EXPECT_TRUE(row().cancelled);
    ASSERT_TRUE(receive(pending_page)) << error;
    EXPECT_EQ(row().phase, BrowserViewPhase::closing);
    EXPECT_EQ(row().receiver.phase, ViewTransferPhase::idle);
    EXPECT_EQ(drain().size(), 2u);
    auto reply = parent;
    reply.op = ViewInterestOp::closed;
    ASSERT_TRUE(receive(reply));
    reply = pending_page;
    reply.op = ViewInterestOp::closed;
    ASSERT_TRUE(receive(reply));
    const auto replacement = rules(13, 10);
    transfer(replacement, metadata(replacement));
    install(replacement);
    EXPECT_EQ(browser_rule_catalogues(views, replacement.request)->manifest().generation, 10u);
    EXPECT_FALSE(views.rule_catalogues.complete(1));
}

TEST_F(BrowserRuleViewsTest, MetadataResyncClosesInFlightPagesWithoutFollowingObjectLifetime)
{
    discover(read_rule_catalogues);
    const auto parent = live_rules();
    const auto accepted = pages(parent);
    ASSERT_TRUE(receive(accepted));
    auto resync = parent;
    resync.op = ViewInterestOp::resync;
    resync.status = ViewInterestStatus::stale;
    ASSERT_TRUE(receive(resync)) << error;
    EXPECT_EQ(browser_rule_catalogues(views, parent.request), nullptr);
    EXPECT_EQ(views.rule_catalogues.retained_bytes(), 0u);
    EXPECT_EQ(row().phase, BrowserViewPhase::closing);
    ViewSendState sender;
    const ViewSnapshot source = values(accepted);
    ASSERT_TRUE(prepare_view_sends({&source, 1}, {&sender, 1}, now, error));
    ASSERT_TRUE(receive(sender.begin)) << error; // A queued old announcement cannot repopulate state.
    EXPECT_EQ(row().receiver.phase, ViewTransferPhase::idle);
    EXPECT_EQ(drain().size(), 1u);
}

TEST_F(BrowserRuleViewsTest, CachePublicationFailuresPreserveOldPagesAndDoNotSendApplied)
{
    discover(read_rule_catalogues);
    const auto parent = live_rules();
    const auto first = pages(parent);
    transfer(first, values(first));
    install(first);
    (void)drain();
    closed(first);
    const auto retained = views.rule_catalogues.retained_bytes();
    const auto second = pages(parent, 1, 12);
    auto duplicate_key = values(second, 1);
    duplicate_key.pages[0].integers[0] = -100; // Unique in this response, repeated in the installed first page.
    transfer(second, duplicate_key);
    EXPECT_FALSE(install_browser_views(views, {&second.request, 1}, now, error));
    EXPECT_NE(error.find("Repeated rule key across acquired catalogue pages"), error.npos) << error;
    EXPECT_TRUE(views.outgoing.empty());
    EXPECT_EQ(row().phase, BrowserViewPhase::ready);
    EXPECT_EQ(views.rule_catalogues.retained_bytes(), retained);
    smalls::RecordPage output;
    const RuleCatalogueRequest selected{456, 9, 1, 0};
    ASSERT_TRUE(read_cached_rule_catalogue_pages(views.rule_catalogues, {&selected, 1}, {&output, 1}, error));
    EXPECT_EQ(output.integers.front(), -100);
    row().snapshot = values(second, 1);
    views.outgoing.resize(views.rows.size(), "occupied");
    EXPECT_FALSE(install_browser_views(views, {&second.request, 1}, now, error));
    EXPECT_EQ(views.outgoing.size(), views.rows.size());
    EXPECT_EQ(views.rule_catalogues.retained_bytes(), retained);
    views.outgoing.clear();
    install(second);
    EXPECT_GT(views.rule_catalogues.retained_bytes(), retained);
}

TEST_F(BrowserRuleViewsTest, MalformedRepliesCannotInstallUnrequestedGenerationOrPages)
{
    discover(read_rule_catalogues);
    const auto parent = live_rules();
    const auto accepted = pages(parent);
    const auto saved = views;
    for (int mode = 0; mode < 5; ++mode) {
        views = saved;
        auto wrong = values(accepted);
        if (mode == 0) { ++wrong.generation; }
        if (mode == 1) { --wrong.manifest_subscription; }
        if (mode == 2) { wrong.pages[0].page = 1; }
        if (mode == 3) { wrong.pages[0].catalogue = 2; }
        if (mode == 4) { wrong.pages[0].integers.pop_back(); }
        transfer(accepted, wrong, false);
        EXPECT_FALSE(views.rule_catalogues.complete(1));
        EXPECT_EQ(views.rule_catalogues.manifest().context, parent.key.context);
    }
}
} // namespace

TEST_F(BrowserRuleViewsTest, ExplicitRefreshRenewsGrantsWithoutClosingViewsAndIgnoresOldDiscoveryReplies)
{
    discover(read_rule_catalogues);
    const auto parent = live_rules();
    const auto old_discovery = views.discovery_request;
    ASSERT_TRUE(refresh_browser_views(session, views, now, error)) << error;
    EXPECT_FALSE(views.discovered);
    EXPECT_GT(views.discovery_request, old_discovery);
    ASSERT_NE(browser_rule_catalogues(views, parent.request), nullptr);
    const auto sequence = session.sequence;
    const RuleCatalogueRequest selected{456, 9, 1, 0};
    EXPECT_FALSE(open_browser_rule_catalogue_pages(session, views, parent.request, {&selected, 1}, now, request, error));
    EXPECT_EQ(session.sequence, sequence);
    EXPECT_FALSE(refresh_browser_views(session, views, now, error));
    BrowserMessage reply{.kind = BrowserMessageKind::view_capabilities, .world = 456, .generation = 1, .request = old_discovery, .capabilities = 0};
    ASSERT_TRUE(receive(reply)) << error;
    EXPECT_FALSE(views.discovered);
    reply.request = views.discovery_request;
    reply.capabilities = read_rule_catalogues;
    ASSERT_TRUE(receive(reply)) << error;
    EXPECT_TRUE(views.discovered);
    ASSERT_NE(browser_rule_catalogues(views, parent.request), nullptr);
    EXPECT_EQ(drain().size(), 1u);
}

namespace {
using CataloguePhase = BrowserCataloguesPhase;
class BrowserCatalogueAcquisitionTest : public BrowserRuleViewsTest {
protected:
    BrowserCatalogues demand;
    ViewInterestMessage parent;
    std::vector<RuleCatalogueRequest> fetched;

    void prepare(bool empty_catalogue = false)
    {
        discover(read_rule_catalogues);
        parent = rules();
        auto source = metadata(parent);
        if (empty_catalogue) {
            auto extra = source.catalogues.front();
            extra.name = "empty";
            extra.total = 0;
            source.catalogues.push_back(std::move(extra));
        }
        transfer(parent, source);
        install(parent);
        (void)drain();
    }
    void begin(std::span<const uint32_t> ids)
    {
        ASSERT_TRUE(begin_browser_catalogues(session, views, parent.request, ids, now, demand, error)) << error;
    }
    CataloguePhase advance()
    {
        return advance_browser_catalogues(session, views, ++now, demand);
    }
    ViewInterestMessage accept()
    {
        request = demand.page_request;
        auto messages = drain();
        EXPECT_EQ(messages.size(), 1u);
        if (messages.empty()) { return {}; }
        ViewInterestMessage accepted;
        const std::string_view bytes = messages.front();
        EXPECT_TRUE(decode_view_interests({&bytes, 1}, {&accepted, 1}, error)) << error;
        fetched.insert(fetched.end(), accepted.catalogue_pages.begin(), accepted.catalogue_pages.end());
        accepted.op = ViewInterestOp::accepted;
        accepted.key.context = {456, views.last_subscription + 1, 13};
        accepted.catalogue_pages.clear();
        return accepted;
    }
    void deliver()
    {
        const auto accepted = accept();
        auto source = values(accepted, fetched.back().page);
        source.pages[0].catalogue = fetched.back().catalogue;
        if (source.pages[0].catalogue == 2) { source.pages[0] = {2, 0}; }
        transfer(accepted, source);
        EXPECT_EQ(advance(), CataloguePhase::loading) << demand.diagnostic;
        EXPECT_EQ(row().phase, BrowserViewPhase::applying);
        auto messages = drain();
        ASSERT_EQ(messages.size(), 1u);
        auto reply = accepted;
        reply.op = ViewInterestOp::applied;
        ASSERT_TRUE(receive(reply)) << error;
        EXPECT_EQ(advance(), CataloguePhase::loading) << demand.diagnostic;
        EXPECT_EQ(row().phase, BrowserViewPhase::closing);
        messages = drain();
        ASSERT_EQ(messages.size(), 1u);
        reply.op = ViewInterestOp::closed;
        ASSERT_TRUE(receive(reply)) << error;
    }
};

TEST_F(BrowserCatalogueAcquisitionTest, AcquiresCompleteSelectedCataloguesAndReusesThemWithoutRequests)
{
    prepare(true);
    const std::array ids{1u, 2u};
    begin(ids);
    EXPECT_EQ(demand.phase, CataloguePhase::loading);
    EXPECT_EQ(browser_catalogues(session, views, demand), nullptr);
    for (size_t i = 0; i < 4; ++i) {
        ASSERT_EQ(advance(), CataloguePhase::loading) << demand.diagnostic;
        ASSERT_NE(demand.page_request, 0u);
        deliver();
        EXPECT_EQ(browser_catalogues(session, views, demand), nullptr);
    }
    ASSERT_EQ(advance(), CataloguePhase::ready) << demand.diagnostic;
    ASSERT_NE(browser_catalogues(session, views, demand), nullptr);
    EXPECT_EQ(fetched, (std::vector<RuleCatalogueRequest>{{456, 9, 1, 0}, {456, 9, 1, 1}, {456, 9, 1, 2}, {456, 9, 2, 0}}));
    const auto& cache = views.rule_catalogues;
    EXPECT_TRUE(cache.complete(1));
    EXPECT_TRUE(cache.complete(2));
    EXPECT_TRUE(cache.contains(1, 2));
    EXPECT_TRUE(cache.contains(2, 0));
    EXPECT_FALSE(cache.contains(0, 0));
    EXPECT_FALSE(cache.contains(3, 0));
    EXPECT_FALSE(cache.contains(1, 3));
    EXPECT_FALSE(cache.contains(2, 1));
    const auto sequence = session.sequence;
    const auto retained = cache.retained_bytes();
    for (size_t i = 0; i < 20; ++i) {
        EXPECT_EQ(advance(), CataloguePhase::ready);
    }
    ASSERT_TRUE(cancel_browser_catalogues(session, views, now, demand, error));
    begin(ids);
    views.outgoing.push_back("unrelated control");
    ASSERT_EQ(advance(), CataloguePhase::ready);
    EXPECT_EQ(session.sequence, sequence);
    EXPECT_EQ(views.outgoing, (std::deque<std::string>{"unrelated control"}));
    views.outgoing.clear();
    EXPECT_EQ(cache.retained_bytes(), retained);
    for (uint32_t page = 0; page < 3; ++page) {
        smalls::RecordPage output;
        const RuleCatalogueRequest selected{456, 9, 1, page};
        ASSERT_TRUE(read_cached_rule_catalogue_pages(cache, {&selected, 1}, {&output, 1}, error)) << error;
        const auto source = rule_test::pages(page).pages[0];
        EXPECT_EQ(output.integers, source.integers);
        EXPECT_EQ(output.reals, source.reals);
        EXPECT_EQ(output.booleans, source.booleans);
        EXPECT_EQ(output.strings, source.strings);
    }
}

TEST_F(BrowserCatalogueAcquisitionTest, SkipsCachedHolesAndCancellationKeepsPreviouslyAcquiredPages)
{
    prepare();
    const auto middle = pages(parent, 1);
    transfer(middle, values(middle, 1));
    install(middle);
    (void)drain();
    closed(middle);
    const std::array ids{1u};
    begin(ids);
    ASSERT_EQ(advance(), CataloguePhase::loading);
    deliver();
    ASSERT_EQ(advance(), CataloguePhase::loading);
    const auto pending = accept();
    ASSERT_TRUE(cancel_browser_catalogues(session, views, now, demand, error));
    EXPECT_EQ(demand.phase, CataloguePhase::idle);
    EXPECT_TRUE(views.rule_catalogues.contains(1, 0));
    EXPECT_TRUE(views.rule_catalogues.contains(1, 1));
    EXPECT_FALSE(views.rule_catalogues.contains(1, 2));
    ASSERT_TRUE(receive(pending));
    ASSERT_EQ(drain().size(), 1u);
    auto reply = pending;
    reply.op = ViewInterestOp::closed;
    ASSERT_TRUE(receive(reply));
    begin(ids);
    ASSERT_EQ(advance(), CataloguePhase::loading);
    deliver();
    ASSERT_EQ(advance(), CataloguePhase::ready) << demand.diagnostic;
    EXPECT_EQ(fetched, (std::vector<RuleCatalogueRequest>{{456, 9, 1, 0}, {456, 9, 1, 2}, {456, 9, 1, 2}}));
}

TEST_F(BrowserCatalogueAcquisitionTest, InvalidReplacementPreservesDemandAndControls)
{
    prepare();
    const std::array ids{1u};
    begin(ids);
    ASSERT_EQ(advance(), CataloguePhase::loading);
    const auto pending = demand.page_request;
    const auto controls = views.outgoing;
    for (const auto& invalid : {std::vector<uint32_t>{}, {0}, {2}, {1, 1}, std::vector<uint32_t>(17, 1)}) {
        EXPECT_FALSE(begin_browser_catalogues(session, views, parent.request, invalid, now, demand, error));
        EXPECT_EQ(demand.page_request, pending);
        EXPECT_EQ(demand.phase, CataloguePhase::loading);
        EXPECT_EQ(views.outgoing, controls);
    }
    EXPECT_FALSE(begin_browser_catalogues(session, views, 0, ids, now, demand, error));
    EXPECT_EQ(demand.page_request, pending);
    views.capabilities = 0;
    EXPECT_FALSE(begin_browser_catalogues(session, views, parent.request, ids, now, demand, error));
    EXPECT_EQ(views.outgoing, controls);
}

TEST_F(BrowserCatalogueAcquisitionTest, CapacityWaitHasALeaseAndDoesNotRepeatedlyOpen)
{
    prepare();
    const std::array ids{1u};
    begin(ids);
    const auto sequence = session.sequence;
    views.outgoing.push_back("occupied");
    for (size_t i = 0; i < 10; ++i) {
        EXPECT_EQ(advance(), CataloguePhase::loading) << demand.diagnostic;
    }
    EXPECT_EQ(demand.page_request, 0u);
    EXPECT_EQ(session.sequence, sequence);
    views.outgoing.clear();
    ASSERT_EQ(advance(), CataloguePhase::loading);
    const auto opened = session.sequence;
    for (size_t i = 0; i < 10; ++i) {
        EXPECT_EQ(advance(), CataloguePhase::loading) << demand.diagnostic;
    }
    EXPECT_EQ(session.sequence, opened);
    now += view_transfer_lease_ms;
    EXPECT_EQ(advance(), CataloguePhase::failed);
    EXPECT_NE(demand.diagnostic.find("timed out"), std::string::npos);
    EXPECT_EQ(advance(), CataloguePhase::failed);
    EXPECT_EQ(session.sequence, opened);
    EXPECT_TRUE(views.rows[19].cancelled);
}

TEST_F(BrowserCatalogueAcquisitionTest, GenerationInvalidationAndNewSessionNeverExposeOrCloseOldDemands)
{
    prepare();
    const std::array ids{1u};
    begin(ids);
    for (size_t i = 0; i < 3; ++i) {
        ASSERT_EQ(advance(), CataloguePhase::loading);
        deliver();
    }
    ASSERT_EQ(advance(), CataloguePhase::ready);
    auto resync = parent;
    resync.op = ViewInterestOp::resync;
    resync.status = ViewInterestStatus::stale;
    ASSERT_TRUE(receive(resync));
    EXPECT_EQ(browser_catalogues(session, views, demand), nullptr);
    EXPECT_EQ(advance(), CataloguePhase::failed);
    EXPECT_TRUE(views.outgoing.empty());
    ASSERT_TRUE(cancel_browser_catalogues(session, views, now, demand, error));
    closed(parent);
    parent = rules(views.last_subscription + 1, 10);
    transfer(parent, metadata(parent));
    install(parent);
    (void)drain();
    begin(ids);
    ASSERT_EQ(advance(), CataloguePhase::loading);
    const auto controls = views.outgoing;
    session.directory = "replacement-session";
    EXPECT_EQ(advance(), CataloguePhase::failed);
    EXPECT_EQ(views.outgoing, controls);
    EXPECT_EQ(views.rows[19].phase, BrowserViewPhase::opening);
    ASSERT_TRUE(cancel_browser_catalogues(session, views, now, demand, error));
    EXPECT_EQ(views.outgoing, controls);
}

TEST_F(BrowserCatalogueAcquisitionTest, CleanupQueueFailureRequiresResetAndNeverClaimsCompletion)
{
    prepare();
    const std::array ids{1u};
    begin(ids);
    ASSERT_EQ(advance(), CataloguePhase::loading);
    const auto accepted = accept();
    ASSERT_TRUE(receive(accepted));
    views.outgoing.resize(views.rows.size(), "occupied");
    EXPECT_FALSE(cancel_browser_catalogues(session, views, now, demand, error));
    EXPECT_EQ(demand.phase, CataloguePhase::reset_required);
    EXPECT_EQ(browser_catalogues(session, views, demand), nullptr);
    EXPECT_EQ(views.outgoing.size(), views.rows.size());
    EXPECT_FALSE(begin_browser_catalogues(session, views, parent.request, ids, now, demand, error));
    EXPECT_EQ(advance(), CataloguePhase::reset_required);
}
} // namespace

namespace {
TEST_F(BrowserCatalogueAcquisitionTest, JoinsOnlyCompleteCurrentRulesWithMatchingObjectState)
{
    discover(8061);
    live_area();
    const auto schema = live_information();
    parent = rules(3, 77);
    transfer(parent, metadata(parent));
    install(parent);
    (void)drain();
    const std::array ids{1u};
    begin(ids);
    auto accepted = propsets(schema.request, 4, smalls::PropsetClient::toolset, 77);
    const auto source = propset_source(accepted);
    transfer(accepted, source);
    const auto state_request = request;
    PropsetBaseline output;
    output.integers = {1234};
    const auto untouched = output;
    EXPECT_FALSE(build_browser_catalogue_propsets(session, views, demand, state_request, output, error));
    EXPECT_EQ(output, untouched);
    install(accepted);
    (void)drain();
    for (size_t i = 0; i < 3; ++i) {
        ASSERT_EQ(advance(), CataloguePhase::loading);
        deliver();
    }
    ASSERT_EQ(advance(), CataloguePhase::ready);
    ASSERT_TRUE(build_browser_catalogue_propsets(session, views, demand, state_request, output, error)) << error;
    EXPECT_EQ(output, source.baseline);
    EXPECT_EQ(output.generation, 9u); // Schema and rules need not share a generation.
    EXPECT_EQ(output.catalogue_generation, 77u);
    const auto retained = output;
    closed(accepted);
    for (uint64_t generation : {0u, 78u}) {
        accepted = propsets(schema.request, views.last_subscription + 1, smalls::PropsetClient::toolset, generation);
        transfer(accepted, propset_source(accepted));
        EXPECT_FALSE(build_browser_catalogue_propsets(session, views, demand, request, output, error));
        EXPECT_EQ(output, retained);
        closed(accepted);
    }
    accepted = propsets(schema.request, views.last_subscription + 1, smalls::PropsetClient::toolset, 77);
    transfer(accepted, propset_source(accepted));
    ASSERT_TRUE(build_browser_catalogue_propsets(session, views, demand, request, output, error)) << error;
    auto stale = parent;
    stale.op = ViewInterestOp::resync;
    stale.status = ViewInterestStatus::stale;
    ASSERT_TRUE(receive(stale));
    EXPECT_FALSE(build_browser_catalogue_propsets(session, views, demand, request, output, error));
    EXPECT_EQ(output, retained); // Owned values survive; new publication is refused.
}

class BrowserRecordViewsTest : public BrowserRuleViewsTest {
protected:
    ViewInterestMessage schema, rules_parent;
    InformationRecordSelection selection;

    void SetUp() override
    {
        BrowserViewsTest::SetUp();
        discover(view_read_capabilities_mask);
        live_area();
        schema = information();
        auto manifest = record_test::manifest();
        manifest.world = 456;
        transfer(schema, PropsetManifestView{schema.key.context, manifest});
        install(schema);
        (void)drain();
        rules_parent = live_rules();
        selection = {views.rows[0].accepted.area, 1, 2, {-7, 42}};
    }
    ViewInterestMessage records(uint64_t parent = 0)
    {
        EXPECT_TRUE(open_browser_records(session, views, parent ? parent : views.rows[0].request,
            schema.request, rules_parent.request, {&selection, 1}, now, request, error))
            << error;
        const auto output = drain();
        EXPECT_EQ(output.size(), 1u);
        if (output.empty()) { return {}; }
        const std::string_view bytes = output[0];
        ViewInterestMessage accepted;
        EXPECT_TRUE(decode_view_interests({&bytes, 1}, {&accepted, 1}, error)) << error;
        EXPECT_EQ(accepted.records, std::vector{selection});
        EXPECT_EQ(accepted.source_sequence, 12u);
        EXPECT_EQ(accepted.propset_generation, schema.propset_generation);
        EXPECT_EQ(accepted.manifest_subscription, schema.key.context.subscription);
        EXPECT_EQ(accepted.catalogue_generation, rules_parent.catalogue_generation);
        accepted.op = ViewInterestOp::accepted;
        accepted.key.context = {456, views.last_subscription + 1, accepted.source_sequence};
        accepted.source_sequence = 0;
        accepted.records.clear();
        return accepted;
    }
    InformationRecordsView values(const ViewInterestMessage& accepted, uint32_t count = 129)
    {
        auto result = record_test::values(count);
        result.context = accepted.key.context;
        result.scope = view_scope(accepted);
        result.generation = accepted.propset_generation;
        result.manifest_subscription = accepted.manifest_subscription;
        result.catalogue_generation = accepted.catalogue_generation;
        result.results[0].selection = selection;
        return result;
    }
};

TEST_F(BrowserRecordViewsTest, CompleteTypedBatchesPublishOnlyAfterReceiptAndRemainOwned)
{
    const auto accepted = records();
    InformationRecordsView output = record_test::values(0);
    const auto original = output;
    EXPECT_FALSE(build_browser_record_values(views, request, output, error));
    EXPECT_EQ(output, original);
    const auto source = values(accepted);
    transfer(accepted, source);
    EXPECT_TRUE(views.outgoing.empty());
    ASSERT_TRUE(build_browser_record_values(views, request, output, error)) << error;
    EXPECT_EQ(output, source);
    EXPECT_EQ(row().phase, BrowserViewPhase::ready);
    EXPECT_TRUE(views.outgoing.empty());
    install(accepted);
    EXPECT_EQ(drain().size(), 1u);
    closed(accepted);
    EXPECT_FALSE(build_browser_record_values(views, accepted.request, output, error));
    EXPECT_EQ(output, source);
}

TEST_F(BrowserRecordViewsTest, ReplacementKeepsCurrentRowsUntilValidatedInstallation)
{
    const auto first = records();
    const auto source = values(first);
    transfer(first, source);
    install(first);
    (void)drain();
    selection.arguments[0] = 99;
    const auto replacement = records();
    transfer(replacement, values(replacement, 0));
    InformationRecordsView output;
    ASSERT_TRUE(build_browser_record_values(views, first.request, output, error)) << error;
    EXPECT_EQ(output, source);
    views.outgoing.resize(views.rows.size() - 1, "occupied");
    EXPECT_FALSE(install_browser_views(views, {&request, 1}, now, error));
    EXPECT_EQ(views.rows[10].phase, BrowserViewPhase::live);
    EXPECT_EQ(row().phase, BrowserViewPhase::ready);
    EXPECT_EQ(views.outgoing.size(), views.rows.size() - 1);
    views.outgoing.clear();
    install(replacement);
    EXPECT_EQ(drain().size(), 2u); // Apply replacement and close previous batch.
    EXPECT_EQ(views.rows[10].phase, BrowserViewPhase::closing);
    ASSERT_TRUE(build_browser_record_values(views, replacement.request, output, error));
    EXPECT_EQ(output.results[0].total, 0u);
    EXPECT_EQ(output.results[0].pages.size(), 1u);
}

TEST_F(BrowserRecordViewsTest, ExplicitRetentionKeepsAnotherCompleteLiveConsumer)
{
    const auto first = records();
    transfer(first, values(first));
    install(first);
    (void)drain();
    selection.arguments[0] = 99;
    const auto second = records();
    transfer(second, values(second, 0));
    const auto saved = views;
    for (uint64_t invalid : {uint64_t{0}, uint64_t{99999}, schema.request, second.request}) {
        EXPECT_FALSE(install_browser_views(views, {&second.request, 1}, now, error, {&invalid, 1}));
        EXPECT_EQ(row().phase, BrowserViewPhase::ready);
        EXPECT_EQ(views.rows[10].phase, BrowserViewPhase::live);
        EXPECT_EQ(views.outgoing, saved.outgoing);
    }
    for (int invalid = 0; invalid < 4; ++invalid) {
        views = saved;
        if (invalid == 0) { views.rows[10].phase = BrowserViewPhase::closing; }
        if (invalid == 1) { views.rows[10].cancelled = true; }
        if (invalid == 2) { views.rows[10].accepted.catalogue_generation++; }
        if (invalid == 3) { std::get<InformationRecordsView>(views.rows[10].snapshot).results[0].pages[0].integers.clear(); }
        EXPECT_FALSE(install_browser_views(views, {&second.request, 1}, now, error, {&first.request, 1}));
        EXPECT_EQ(row().phase, BrowserViewPhase::ready);
        EXPECT_EQ(views.outgoing, saved.outgoing);
    }
    views = saved;
    ASSERT_TRUE(install_browser_views(views, {&second.request, 1}, now, error, {&first.request, 1})) << error;
    EXPECT_EQ(drain().size(), 1u); // Only applied; the first consumer is retained.
    EXPECT_EQ(views.rows[10].phase, BrowserViewPhase::live);
    InformationRecordsView output;
    ASSERT_TRUE(build_browser_record_values(views, first.request, output, error)) << error;
    EXPECT_EQ(output.results[0].total, 129u);
    ASSERT_TRUE(close_browser_views(views, {&second.request, 1}, now, error)) << error;
    EXPECT_EQ(views.rows[10].phase, BrowserViewPhase::live);
}

TEST_F(BrowserRecordViewsTest, InvalidDemandPreservesCountersControlsAndCallerIdentity)
{
    const auto sequence = session.sequence;
    const auto saved = views;
    for (int mode = 0; mode < 12; ++mode) {
        SCOPED_TRACE(mode);
        views = saved;
        auto selected = selection;
        auto parent = views.rows[0].request;
        auto manifest = schema.request;
        auto rules = rules_parent.request;
        switch (mode) {
        case 0:
            selected.view = 2;
            break;
        case 1:
            selected.arguments.pop_back();
            break;
        case 2:
            selected.client = 3;
            break;
        case 3:
            parent = 0;
            break;
        case 4:
            manifest = 0;
            break;
        case 5:
            rules = 0;
            break;
        case 6:
            views.capabilities &= ~read_information_views;
            break;
        case 7:
            views.rows[12].phase = BrowserViewPhase::ready;
            break;
        case 8:
            views.rows[18].phase = BrowserViewPhase::ready;
            break;
        case 9:
            views.rows[0].cancelled = true;
            break;
        case 10:
            selected.owner = ObjectHandle{};
            break;
        case 11:
            views.outgoing.resize(views.rows.size(), "occupied");
            break;
        }
        const auto queued = views.outgoing;
        uint64_t unchanged = 999;
        EXPECT_FALSE(open_browser_records(session, views, parent, manifest, rules, {&selected, 1}, now, unchanged, error));
        EXPECT_FALSE(error.empty());
        EXPECT_EQ(unchanged, 999u);
        EXPECT_EQ(session.sequence, sequence);
        EXPECT_EQ(views.outgoing, queued);
        EXPECT_EQ(views.rows[10].phase, BrowserViewPhase::empty);
    }
    views = saved;
    const std::array repeated{selection, selection};
    EXPECT_FALSE(open_browser_records(session, views, views.rows[0].request, schema.request,
        rules_parent.request, repeated, now, request, error));
    EXPECT_FALSE(open_browser_records(session, views, views.rows[0].request, schema.request,
        rules_parent.request, {}, now, request, error));
    EXPECT_EQ(session.sequence, sequence);
    selection.arguments.push_back(7);
    std::get<PropsetManifestView>(views.rows[12].snapshot).manifest.views[0].records.parameters.push_back("variant");
    views.interest_revision = 0;
    uint64_t unchanged = 999;
    EXPECT_FALSE(open_browser_records(session, views, views.rows[0].request, schema.request,
        rules_parent.request, {&selection, 1}, now, unchanged, error));
    EXPECT_EQ(unchanged, 999u);
    EXPECT_EQ(session.sequence, sequence);
    EXPECT_TRUE(views.outgoing.empty());
    views.interest_revision = view_interest_version;
    EXPECT_TRUE(open_browser_records(session, views, views.rows[0].request, schema.request,
        rules_parent.request, {&selection, 1}, now, unchanged, error))
        << error;
    EXPECT_NE(unchanged, 999u);
}

TEST_F(BrowserRecordViewsTest, AcceptanceRejectsWrongScopeSequenceSchemaRulesOrManifest)
{
    const auto accepted = records();
    const auto original = views;
    for (int mode = 0; mode < 6; ++mode) {
        SCOPED_TRACE(mode);
        views = original;
        auto bad = accepted;
        switch (mode) {
        case 0:
            ++bad.area.version;
            break;
        case 1:
            ++bad.key.context.sequence;
            break;
        case 2:
            ++bad.propset_generation;
            break;
        case 3:
            ++bad.catalogue_generation;
            break;
        case 4:
            ++bad.manifest_subscription;
            break;
        case 5:
            bad.key.context.subscription = views.last_subscription;
            break;
        }
        EXPECT_FALSE(receive(bad)) << error;
        EXPECT_EQ(row().phase, BrowserViewPhase::opening);
        EXPECT_EQ(views.last_subscription, original.last_subscription);
    }
}

TEST_F(BrowserRecordViewsTest, StructurallyValidWireCannotPublishWrongValuesOrSelections)
{
    const auto accepted = records();
    const auto original = views;
    for (int mode = 0; mode < 7; ++mode) {
        SCOPED_TRACE(mode);
        views = original;
        auto bad = values(accepted);
        switch (mode) {
        case 0:
            ++bad.scope.version;
            break;
        case 1:
            ++bad.catalogue_generation;
            break;
        case 2:
            ++bad.generation;
            break;
        case 3:
            ++bad.manifest_subscription;
            break;
        case 4:
            ++bad.results[0].selection.arguments[0];
            break;
        case 5:
            bad.results[0].pages[0].reals.pop_back();
            break;
        case 6:
            bad.results[0].pages[0].strings.back().resize(Resref::maximum_size + 1, 'x');
            break;
        }
        transfer(accepted, bad, false);
        InformationRecordsView output;
        EXPECT_FALSE(build_browser_record_values(views, request, output, error));
        EXPECT_FALSE(install_browser_views(views, {&request, 1}, now, error));
    }
}

TEST_F(BrowserRecordViewsTest, PublicationAndInstallRevalidateParentsAndValues)
{
    const auto accepted = records();
    const auto source = values(accepted);
    transfer(accepted, source);
    const auto original = views;
    for (int mode = 0; mode < 5; ++mode) {
        SCOPED_TRACE(mode);
        views = original;
        switch (mode) {
        case 0:
            ++views.rows[0].accepted.key.context.sequence;
            break;
        case 1:
            ++views.rows[12].accepted.propset_generation;
            break;
        case 2:
            ++views.rows[18].accepted.catalogue_generation;
            break;
        case 3:
            ++std::get<InformationRecordsView>(row().snapshot).context.subscription;
            break;
        case 4:
            std::get<InformationRecordsView>(row().snapshot).results[0].pages[0].integers.clear();
            break;
        }
        auto output = source;
        EXPECT_FALSE(build_browser_record_values(views, request, output, error));
        EXPECT_EQ(output, source);
        EXPECT_FALSE(install_browser_views(views, {&request, 1}, now, error));
        EXPECT_TRUE(views.outgoing.empty());
        EXPECT_EQ(row().phase, BrowserViewPhase::ready);
    }
}

TEST_F(BrowserRecordViewsTest, EveryParentCloseOrResyncReleasesLiveRecords)
{
    const auto accepted = records();
    transfer(accepted, values(accepted));
    install(accepted);
    (void)drain();
    const auto original = views;
    for (const auto parent : {views.rows[0].request, schema.request, rules_parent.request}) {
        for (bool resync : {false, true}) {
            SCOPED_TRACE(parent);
            SCOPED_TRACE(resync);
            views = original;
            if (resync) {
                auto message = std::ranges::find(views.rows, parent, &BrowserView::request)->accepted;
                message.op = ViewInterestOp::resync;
                message.status = ViewInterestStatus::stale;
                ASSERT_TRUE(receive(message)) << error;
            } else {
                ASSERT_TRUE(close_browser_views(views, {&parent, 1}, now, error)) << error;
            }
            EXPECT_EQ(row().phase, BrowserViewPhase::closing);
            EXPECT_TRUE(std::holds_alternative<std::monostate>(row().snapshot));
            EXPECT_EQ(drain().size(), resync ? 1u : 2u);
        }
    }
}

TEST_F(BrowserRecordViewsTest, CancelBeforeAcceptanceKeepsIdentityAfterParentsAreReleased)
{
    const auto accepted = records();
    ASSERT_TRUE(close_browser_views(views, {&rules_parent.request, 1}, now, error));
    EXPECT_TRUE(row().cancelled);
    EXPECT_EQ(drain().size(), 1u);
    auto reply = rules_parent;
    reply.op = ViewInterestOp::closed;
    ASSERT_TRUE(receive(reply));
    ASSERT_TRUE(receive(accepted)) << error;
    EXPECT_EQ(row().phase, BrowserViewPhase::closing);
    const auto output = drain();
    ASSERT_EQ(output.size(), 1u);
    const std::string_view bytes = output[0];
    ASSERT_TRUE(decode_view_interests({&bytes, 1}, {&reply, 1}, error));
    EXPECT_EQ(reply.op, ViewInterestOp::close);
    EXPECT_EQ(reply.key, accepted.key);
    reply.op = ViewInterestOp::closed;
    ASSERT_TRUE(receive(reply));
    EXPECT_EQ(views.rows[10].phase, BrowserViewPhase::empty);
}

TEST_F(BrowserRecordViewsTest, InventoryRecordsRequirePageMembershipAndFollowPageReplacement)
{
    const auto page = inventory(11);
    download(page);
    install(page);
    (void)drain();
    selection.owner = view_test::inventory_pages().pages[0].items[0].item;
    auto foreign = selection;
    ++foreign.owner.version;
    const auto sequence = session.sequence;
    EXPECT_FALSE(open_browser_records(session, views, page.request, schema.request, rules_parent.request,
        {&foreign, 1}, now, request, error));
    EXPECT_EQ(session.sequence, sequence);
    const auto accepted = records(page.request);
    transfer(accepted, values(accepted, 1));
    install(accepted);
    (void)drain();
    const auto replacement = inventory(13);
    download(replacement);
    install(replacement);
    EXPECT_EQ(views.rows[10].phase, BrowserViewPhase::closing);
    EXPECT_TRUE(std::holds_alternative<std::monostate>(views.rows[10].snapshot));
    EXPECT_EQ(drain().size(), 3u);
}

TEST_F(BrowserRecordViewsTest, ModuleRecordsUseModuleScopeAndSurviveUnrelatedAreaClose)
{
    const auto mod = module(11);
    download(mod);
    install(mod);
    (void)drain();
    selection.owner = mod.module;
    const auto accepted = records(mod.request);
    EXPECT_EQ(accepted.area, ObjectHandle{});
    EXPECT_EQ(accepted.module, mod.module);
    const auto source = values(accepted, 1);
    transfer(accepted, source);
    install(accepted);
    (void)drain();
    ASSERT_TRUE(close_browser_views(views, {&views.rows[0].request, 1}, now, error));
    InformationRecordsView output;
    ASSERT_TRUE(build_browser_record_values(views, request, output, error)) << error;
    EXPECT_EQ(output, source);
}

TEST_F(BrowserRecordViewsTest, InterruptedTransferAndExpiredReadyStateCannotApply)
{
    const auto accepted = records();
    const auto original = views;
    ASSERT_TRUE(receive(accepted));
    ViewSnapshot source = values(accepted);
    ViewSendState sender;
    ASSERT_TRUE(prepare_view_sends({&source, 1}, {&sender, 1}, now, error));
    ASSERT_TRUE(receive(sender.begin));
    ASSERT_TRUE(close_browser_views(views, {&request, 1}, now, error));
    InformationRecordsView output;
    EXPECT_FALSE(build_browser_record_values(views, request, output, error));
    EXPECT_EQ(row().phase, BrowserViewPhase::closing);
    EXPECT_TRUE(std::holds_alternative<std::monostate>(row().snapshot));
    views = original;
    transfer(accepted, source);
    now = row().progress_ms + view_transfer_lease_ms;
    EXPECT_FALSE(install_browser_views(views, {&request, 1}, now, error));
    std::array<std::string, 4> messages;
    EXPECT_FALSE(next_browser_view_messages(views, messages, now, error));
    EXPECT_TRUE(views.outgoing.empty());
}

class BrowserNestedPagesTest : public BrowserRecordViewsTest {
protected:
    const ObjectHandle owner{ObjectID{30}, ObjectType::placeable, 1};
    const ObjectHandle bag{ObjectID{100}, ObjectType::item, 1};
    const ObjectHandle inner{ObjectID{101}, ObjectType::item, 1};
    const ObjectHandle leaf{ObjectID{102}, ObjectType::item, 1};

    ViewInterestMessage grid(uint64_t parent, ObjectHandle container, ObjectHandle member, bool live = true)
    {
        const WorkspaceInventorySelection selected{container, 0};
        EXPECT_TRUE(open_browser_inventory_pages(session, views, parent, {&selected, 1}, now, request, error)) << error;
        const auto accepted = accepted_open();
        InventoryPageSnapshot snapshot{accepted.key.context, view_scope(accepted), {}};
        WorkspaceInventoryPage page{.world = 456, .selection = selected, .page_count = 1, .row_count = 1, .column_count = 1};
        page.items.push_back({member, 0, 0, 0, 1, 1});
        snapshot.pages.push_back(std::move(page));
        transfer(accepted, snapshot);
        if (live) {
            install(accepted);
            (void)drain();
        }
        return accepted;
    }
    ViewInterestMessage stock()
    {
        auto source = view_test::lists();
        source.pages[0].rows[0].member = bag;
        source.pages[0].rows[1].member = inner;
        const auto selected = source.pages[0].selection;
        EXPECT_TRUE(open_browser_lists(session, views, views.rows[0].request, {&selected, 1}, now, request, error)) << error;
        const auto accepted = accepted_open();
        source.context = accepted.key.context;
        transfer(accepted, source);
        install(accepted);
        (void)drain();
        return accepted;
    }
    const BrowserView& at(uint64_t id) { return *std::ranges::find(views.rows, id, &BrowserView::request); }
};

TEST_F(BrowserNestedPagesTest, StandaloneStoreAndGridAncestryRetainTypedRecordsAndResolveRootOwners)
{
    const auto root = live_object_root(add_object(ResourceType::utm));
    auto source = view_test::lists();
    auto selected = source.pages[0].selection;
    selected.owner = root.object;
    ASSERT_TRUE(open_browser_lists(session, views, root.request, {&selected, 1}, now, request, error)) << error;
    const auto store = accepted_open();
    source.context = store.key.context;
    source.scope = root.object;
    source.pages[0].selection = selected;
    source.pages[0].rows[0].member = bag;
    source.pages[0].rows[1].member = inner;
    transfer(store, source);
    ASSERT_FALSE(HasFatalFailure());
    install(store);
    (void)drain();
    const auto child = grid(store.request, bag, leaf);
    ASSERT_FALSE(HasFatalFailure());
    EXPECT_EQ(at(child.request).requested_scope, root.object);
    EXPECT_EQ(at(child.request).parent, root.request);
    EXPECT_EQ(at(child.request).inventory_request, store.request);
    ObjectHandle ancestor;
    ASSERT_TRUE(build_browser_inventory_owners(views, child.request, {&leaf, 1}, {&ancestor, 1}, error)) << error;
    EXPECT_EQ(ancestor, root.object);
    selection.owner = leaf;
    const auto record = records(child.request);
    EXPECT_EQ(record.object, root.object);
    transfer(record, values(record, 1));
    InformationRecordsView received;
    ASSERT_TRUE(build_browser_record_values(views, record.request, received, error)) << error;
    EXPECT_EQ(received.scope, root.object);
    EXPECT_EQ(received.results[0].selection.owner, leaf);
    install(record);
    (void)drain();
    auto stale = root;
    stale.op = ViewInterestOp::resync;
    stale.status = ViewInterestStatus::stale;
    ASSERT_TRUE(receive(stale)) << error;
    EXPECT_EQ(browser_object(views, root.request), nullptr);
    for (auto id : {store.request, child.request, record.request}) {
        EXPECT_EQ(at(id).phase, BrowserViewPhase::closing);
    }
    EXPECT_EQ(views.rows[0].phase, BrowserViewPhase::live);
    EXPECT_NE(browser_information(views, schema.request), nullptr);
    EXPECT_NE(browser_rule_catalogues(views, rules_parent.request), nullptr);
}

TEST_F(BrowserNestedPagesTest, ChildInstallationRetainsAncestorsAndCloseReleasesEarlierSlotDescendants)
{
    const auto root = grid(views.rows[0].request, owner, bag);
    const auto child = grid(root.request, bag, inner);
    const auto grandchild = grid(child.request, inner, leaf);
    EXPECT_EQ(at(root.request).phase, BrowserViewPhase::live);
    EXPECT_EQ(at(child.request).phase, BrowserViewPhase::live);
    EXPECT_EQ(at(grandchild.request).phase, BrowserViewPhase::live);
    EXPECT_EQ(at(grandchild.request).inventory_request, child.request);
    selection.owner = leaf;
    const auto record = records(grandchild.request);
    transfer(record, values(record, 1));
    install(record);
    (void)drain();
    InformationRecordsView result;
    ASSERT_TRUE(build_browser_record_values(views, record.request, result, error)) << error;
    const auto owned = result;

    // Atomic failure cannot retire some ancestors while leaving other rows live.
    views.outgoing.resize(views.rows.size() - 3, "occupied");
    EXPECT_FALSE(close_browser_views(views, {&root.request, 1}, now, error));
    for (const auto id : {root.request, child.request, grandchild.request, record.request}) {
        EXPECT_EQ(at(id).phase, BrowserViewPhase::live);
    }
    views.outgoing.clear();
    ASSERT_TRUE(close_browser_views(views, {&root.request, 1}, now, error)) << error;
    for (const auto id : {root.request, child.request, grandchild.request, record.request}) {
        EXPECT_EQ(at(id).phase, BrowserViewPhase::closing);
        EXPECT_TRUE(std::holds_alternative<std::monostate>(at(id).snapshot));
    }
    EXPECT_EQ(views.outgoing.size(), 4u);
    EXPECT_FALSE(build_browser_record_values(views, record.request, result, error));
    EXPECT_EQ(result, owned);
    EXPECT_EQ(at(schema.request).phase, BrowserViewPhase::live);
    EXPECT_EQ(at(rules_parent.request).phase, BrowserViewPhase::live);
}

TEST_F(BrowserNestedPagesTest, StoreAndEveryGridAncestorResyncReleaseAllDescendants)
{
    const auto root = stock();
    const auto child = grid(root.request, bag, inner);
    const auto grandchild = grid(child.request, inner, leaf);
    selection.owner = leaf;
    const auto record = records(grandchild.request);
    transfer(record, values(record, 1));
    install(record);
    (void)drain();
    const auto installed = views;
    for (const auto& ancestor : {root, child, grandchild}) {
        views = installed;
        auto stale = ancestor;
        stale.op = ViewInterestOp::resync;
        stale.status = ViewInterestStatus::stale;
        ASSERT_TRUE(receive(stale)) << error;
        EXPECT_EQ(at(ancestor.request).phase, BrowserViewPhase::invalid);
        for (const auto id : {root.request, child.request, grandchild.request, record.request}) {
            if (id > ancestor.request) {
                EXPECT_EQ(at(id).phase, BrowserViewPhase::closing);
                EXPECT_TRUE(std::holds_alternative<std::monostate>(at(id).snapshot));
            }
        }
    }
}

TEST_F(BrowserNestedPagesTest, StorePageAdmitsIconsVariablesRecordsAndItemListsWithoutClosingItself)
{
    const auto root = stock();
    const std::array items{bag, inner};
    ASSERT_TRUE(open_browser_item_icons(session, views, root.request, 0, items, now, request, error)) << error;
    auto accepted = accepted_open();
    ItemIconViewSnapshot icons{accepted.key.context, accepted.area, {456, 0, {{bag, {}}, {inner, {}}}, {}}};
    transfer(accepted, icons);
    install(accepted);
    (void)drain();
    const ScalarVariableSelection variable{bag, 0, 128};
    ASSERT_TRUE(open_browser_variables(session, views, root.request, {&variable, 1}, now, request, error)) << error;
    accepted = accepted_open();
    transfer(accepted, VariableViewSnapshot{accepted.key.context, accepted.area, {{variable, 0, {}}}});
    install(accepted);
    (void)drain();
    selection.owner = bag;
    accepted = records(root.request);
    transfer(accepted, values(accepted, 1));
    install(accepted);
    (void)drain();
    const ObjectListSelection properties{bag, ObjectListSurface::item_properties};
    ASSERT_TRUE(open_browser_lists(session, views, root.request, {&properties, 1}, now, request, error)) << error;
    accepted = accepted_open();
    transfer(accepted, ListViewSnapshot{accepted.key.context, accepted.area, {{properties, 0, {}}}});
    install(accepted);
    (void)drain();
    EXPECT_EQ(at(root.request).phase, BrowserViewPhase::live);
    EXPECT_EQ(at(accepted.request).phase, BrowserViewPhase::live);
    EXPECT_EQ(at(accepted.request).inventory_request, root.request);

    const WorkspaceInventorySelection selected{bag, 0};
    const auto sequence = session.sequence;
    uint64_t unchanged = 999;
    EXPECT_FALSE(open_browser_inventory_pages(session, views, accepted.request, {&selected, 1}, now, unchanged, error));
    EXPECT_EQ(session.sequence, sequence);
    EXPECT_EQ(unchanged, 999u);
    EXPECT_TRUE(views.outgoing.empty()); // Item-property values confer no membership.

    // The Store source and old property list occupy both fixed list slots.
    // A replacement needs overflow until it installs, without retiring stock.
    const auto previous = accepted.request;
    ASSERT_FALSE(browser_views_waiting(views, ViewKind::lists));
    ASSERT_TRUE(open_browser_lists(session, views, root.request, {&properties, 1}, now, request, error)) << error;
    EXPECT_GE(&row() - views.rows.data(), 20);
    accepted = accepted_open();
    transfer(accepted, ListViewSnapshot{accepted.key.context, accepted.area, {{properties, 0, {}}}});
    install(accepted);
    (void)drain();
    EXPECT_EQ(at(root.request).phase, BrowserViewPhase::live);
    EXPECT_EQ(at(previous).phase, BrowserViewPhase::closing);
    EXPECT_EQ(at(accepted.request).phase, BrowserViewPhase::live);
}

TEST_F(BrowserNestedPagesTest, ExactOnePageMembershipAndInstalledBarrierRejectWholeBatches)
{
    const auto root = stock();
    const auto child = grid(root.request, bag, leaf, false);
    const WorkspaceInventorySelection selected{leaf, 0};
    uint64_t unchanged = 999;
    EXPECT_FALSE(open_browser_inventory_pages(session, views, child.request, {&selected, 1}, now, unchanged, error));
    ASSERT_TRUE(install_browser_views(views, {&child.request, 1}, now, error)) << error;
    (void)drain();
    EXPECT_FALSE(open_browser_inventory_pages(session, views, child.request, {&selected, 1}, now, unchanged, error));
    auto applied = child;
    applied.op = ViewInterestOp::applied;
    ASSERT_TRUE(receive(applied)) << error;
    const auto sequence = session.sequence;
    // One member from stock, one from the nested grid: never union their grants.
    const std::array mixed{WorkspaceInventorySelection{inner, 0}, selected};
    EXPECT_FALSE(open_browser_inventory_pages(session, views, root.request, mixed, now, unchanged, error));
    EXPECT_FALSE(open_browser_inventory_pages(session, views, child.request, mixed, now, unchanged, error));
    auto foreign = selected;
    ++foreign.owner.version;
    EXPECT_FALSE(open_browser_inventory_pages(session, views, child.request, {&foreign, 1}, now, unchanged, error));
    EXPECT_EQ(unchanged, 999u);
    EXPECT_EQ(session.sequence, sequence);
    EXPECT_TRUE(views.outgoing.empty());
    EXPECT_EQ(at(root.request).phase, BrowserViewPhase::live);
    EXPECT_EQ(at(child.request).phase, BrowserViewPhase::live);
}

TEST_F(BrowserNestedPagesTest, CyclesAndChangedSourceSnapshotsRejectWithoutPublishing)
{
    const auto root = grid(views.rows[0].request, owner, bag);
    const auto child = grid(root.request, bag, inner);
    const auto grandchild = grid(child.request, inner, leaf);
    const auto installed = views;
    std::vector<WorkspaceInventoryPage> pages;
    ASSERT_TRUE(build_browser_inventory_pages(views, grandchild.request, pages, error)) << error;
    const auto owned = pages;
    for (int change = 0; change < 5; ++change) {
        views = installed;
        auto& row = *std::ranges::find(views.rows, child.request, &BrowserView::request);
        if (change == 0) { row.inventory_request = grandchild.request; }
        if (change == 1) { ++row.accepted.key.context.sequence; }
        if (change == 2) { std::get<InventoryPageSnapshot>(row.snapshot).pages[0].items.clear(); }
        if (change == 3) { row.cancelled = true; }
        if (change == 4) { row.requested_scope.version++; }
        EXPECT_FALSE(build_browser_inventory_pages(views, grandchild.request, pages, error));
        EXPECT_EQ(pages, owned);
        const auto sequence = session.sequence;
        uint64_t unchanged = 999;
        const WorkspaceInventorySelection selected{leaf, 0};
        EXPECT_FALSE(open_browser_inventory_pages(session, views, grandchild.request, {&selected, 1}, now, unchanged, error));
        EXPECT_EQ(unchanged, 999u);
        EXPECT_EQ(session.sequence, sequence);
        EXPECT_TRUE(views.outgoing.empty());
    }
}

TEST_F(BrowserNestedPagesTest, CapacityIsBoundedAndLeafReplacementReusesOverflowAfterClosed)
{
    RecordProperty("browser_view_bytes", sizeof(BrowserView));
    RecordProperty("browser_views_bytes", sizeof(BrowserViews));
    std::vector<ViewInterestMessage> chain;
    auto parent = views.rows[0].request;
    auto container = owner;
    for (uint32_t i = 0; i < 14; ++i) {
        const ObjectHandle member{ObjectID{100 + i}, ObjectType::item, 1};
        ASSERT_FALSE(browser_views_waiting(views, ViewKind::inventory_pages));
        chain.push_back(grid(parent, container, member));
        parent = chain.back().request;
        container = member;
    }
    EXPECT_TRUE(browser_views_waiting(views, ViewKind::inventory_pages));
    const WorkspaceInventorySelection selected{container, 0};
    const auto sequence = session.sequence;
    uint64_t unchanged = 999;
    EXPECT_FALSE(open_browser_inventory_pages(session, views, parent, {&selected, 1}, now, unchanged, error));
    EXPECT_EQ(unchanged, 999u);
    EXPECT_EQ(session.sequence, sequence);
    EXPECT_TRUE(views.outgoing.empty());
    const auto last = chain.back();
    ASSERT_TRUE(close_browser_views(views, {&last.request, 1}, now, error)) << error;
    (void)drain();
    auto closed = last;
    closed.op = ViewInterestOp::closed;
    ASSERT_TRUE(receive(closed)) << error;
    EXPECT_FALSE(browser_views_waiting(views, ViewKind::inventory_pages));
    container.id = ObjectID{112};
    const auto replacement = grid(chain[12].request, container, leaf);
    EXPECT_EQ(at(replacement.request).phase, BrowserViewPhase::live);
    EXPECT_EQ(at(chain.front().request).phase, BrowserViewPhase::live);
}

TEST_F(BrowserNestedPagesTest, AncestorCloseBeforeChildAcceptanceKeepsLateIdentityOnlyForClosing)
{
    const auto root = grid(views.rows[0].request, owner, bag);
    const auto child = grid(root.request, bag, inner);
    const WorkspaceInventorySelection selected{inner, 0};
    ASSERT_TRUE(open_browser_inventory_pages(session, views, child.request, {&selected, 1}, now, request, error)) << error;
    const auto late = accepted_open();
    ASSERT_TRUE(close_browser_views(views, {&root.request, 1}, now, error)) << error;
    EXPECT_TRUE(at(late.request).cancelled);
    EXPECT_EQ(at(late.request).phase, BrowserViewPhase::opening);
    (void)drain();
    ASSERT_TRUE(receive(late)) << error;
    EXPECT_EQ(at(late.request).phase, BrowserViewPhase::closing);
    EXPECT_TRUE(std::holds_alternative<std::monostate>(at(late.request).snapshot));
    const auto output = drain();
    ASSERT_EQ(output.size(), 1u);
    const std::string_view wire = output[0];
    ViewInterestMessage close;
    ASSERT_TRUE(decode_view_interests({&wire, 1}, {&close, 1}, error)) << error;
    EXPECT_EQ(close.op, ViewInterestOp::close);
    EXPECT_EQ(close.key, late.key);
}

TEST_F(BrowserNestedPagesTest, UnrelatedGridReplacementRetiresOldAncestryAndChildren)
{
    const auto root = grid(views.rows[0].request, owner, bag);
    const auto child = grid(root.request, bag, inner);
    selection.owner = inner;
    const auto record = records(child.request);
    transfer(record, values(record, 1));
    install(record);
    (void)drain();
    const auto replacement = grid(views.rows[0].request, owner, leaf);
    for (const auto id : {root.request, child.request, record.request}) {
        EXPECT_EQ(at(id).phase, BrowserViewPhase::closing);
        EXPECT_TRUE(std::holds_alternative<std::monostate>(at(id).snapshot));
    }
    EXPECT_EQ(at(replacement.request).phase, BrowserViewPhase::live);
    EXPECT_EQ(at(replacement.request).inventory_request, 0u);
}
TEST_F(BrowserViewsTest, StoreSelectedItemPresentationsFollowTheirExactInstalledPage)
{
    discover(view_read_capabilities_mask);
    live_area();
    const auto stock = lists();
    download(stock);
    install(stock);
    (void)drain();
    const auto metadata = information(3);
    auto manifest = information_source();
    manifest.context = metadata.key.context;
    manifest.manifest.views[0].presentation_clients = 3;
    transfer(metadata, manifest);
    install(metadata);
    (void)drain();
    const NamedInspectionSelection selected{view_test::lists().pages[0].rows[0].member, "status", 2};
    ASSERT_TRUE(open_browser_inventory_presentations(session, views, stock.request, metadata.request,
        {&selected, 1}, now, request, error))
        << error;
    const auto output = drain();
    ASSERT_EQ(output.size(), 1u);
    const std::string_view wire = output[0];
    ViewInterestMessage accepted;
    ASSERT_TRUE(decode_view_interests({&wire, 1}, {&accepted, 1}, error)) << error;
    accepted.op = ViewInterestOp::accepted;
    accepted.key.context = {456, 4, accepted.source_sequence};
    accepted.source_sequence = 0;
    accepted.information.clear();
    InspectionViewSnapshot source{accepted.key.context, accepted.area, {},
        accepted.propset_generation, accepted.manifest_subscription,
        {{selected, {{"Stock", "Name", "Selected Store Item"}}}}};
    transfer(accepted, source);
    install(accepted);
    (void)drain();
    std::vector<NamedInspection> rows;
    ASSERT_TRUE(build_browser_presentations(views, accepted.request, rows, error)) << error;
    EXPECT_EQ(rows[0].rows[0].value, "Selected Store Item");
    ASSERT_TRUE(close_browser_views(views, {&stock.request, 1}, now, error)) << error;
    EXPECT_EQ(row().phase, BrowserViewPhase::closing);
    EXPECT_FALSE(build_browser_presentations(views, accepted.request, rows, error));
    EXPECT_EQ(rows[0].rows[0].value, "Selected Store Item");
}

TEST_F(BrowserNestedPagesTest, PlacedOwnerBatchFollowsExactGridAndStoreAncestryAtomically)
{
    const auto root = stock();
    const auto child = grid(root.request, bag, inner);
    const auto grandchild = grid(child.request, inner, leaf);
    std::array owners{ObjectHandle{}, ObjectHandle{}};
    const std::array items{bag, inner};
    ASSERT_TRUE(build_browser_inventory_owners(views, root.request, items, owners, error)) << error;
    const auto store = std::get<ListViewSnapshot>(at(root.request).snapshot).pages[0].selection.owner;
    EXPECT_EQ(owners, (std::array{store, store}));
    ObjectHandle placed{};
    ASSERT_TRUE(build_browser_inventory_owners(views, grandchild.request, {&leaf, 1}, {&placed, 1}, error)) << error;
    EXPECT_EQ(placed, store);
    const auto preserved = owners;
    const std::array mixed{bag, leaf};
    EXPECT_FALSE(build_browser_inventory_owners(views, root.request, mixed, owners, error));
    EXPECT_EQ(owners, preserved);
    EXPECT_FALSE(build_browser_inventory_owners(views, root.request, items, {owners.data(), 1}, error));
    EXPECT_EQ(owners, preserved);
    auto changed = leaf;
    ++changed.version;
    EXPECT_FALSE(build_browser_inventory_owners(views, grandchild.request, {&changed, 1}, {&placed, 1}, error));
    EXPECT_EQ(placed, store);
    ASSERT_TRUE(close_browser_views(views, {&child.request, 1}, now, error)) << error;
    EXPECT_FALSE(build_browser_inventory_owners(views, grandchild.request, {&leaf, 1}, {&placed, 1}, error));
    EXPECT_EQ(placed, store);
}

} // namespace

TEST(BrowserPreview, ReceivesCompleteVisualsAndCancelsWithoutChangingArea)
{
    auto visual = view_test::object_visuals();
    BrowserViews views;
    views.world = visual.context.world;
    auto& area = views.rows[0];
    area.kind = ViewKind::area;
    area.phase = BrowserViewPhase::live;
    area.accepted.area = visual.scope;
    area.accepted.key = {ViewKind::area, {views.world, 91, visual.context.sequence}};
    const auto accepted = area.accepted;
    BrowserPreview preview;
    const ViewTransferKey key{ViewKind::object_visuals, visual.context};
    std::string error, wire;
    ASSERT_TRUE(expect_browser_preview(preview, views, key, visual.scope, visual.view.objects.size(), 1, error)) << error;
    ViewSnapshot source = visual;
    ViewSendState sender;
    ASSERT_TRUE(prepare_view_sends({&source, 1}, {&sender, 1}, 1, error)) << error;
    ASSERT_TRUE(receive_browser_preview(preview, sender.begin, 1, error)) << error;
    for (size_t i = 0; i < 1024; ++i) {
        ASSERT_TRUE(next_browser_preview_message(preview, views, wire, 1, error)) << error;
        if (wire.empty()) { break; }
        const std::string_view bytes = wire;
        ViewTransferMessage request, response;
        ASSERT_TRUE(decode_view_transfers({&bytes, 1}, {&request, 1}, error)) << error;
        ViewTransferStatus status;
        ASSERT_TRUE(handle_view_requests({&sender, 1}, {&request, 1}, {&response, 1}, {&status, 1}, 1));
        if (response.op != ViewTransferOp::none) {
            ASSERT_TRUE(receive_browser_preview(preview, response, 1, error)) << error;
        }
    }
    ASSERT_TRUE(preview.snapshot);
    EXPECT_EQ(*preview.snapshot, visual);
    EXPECT_EQ(sender.phase, ViewTransferPhase::complete);
    EXPECT_EQ(area.accepted, accepted);
    EXPECT_EQ(area.phase, BrowserViewPhase::live);
    preview.cancelled = true;
    ASSERT_TRUE(next_browser_preview_message(preview, views, wire, 2, error)) << error;
    const std::string_view bytes = wire;
    ViewTransferMessage cancel;
    ASSERT_TRUE(decode_view_transfers({&bytes, 1}, {&cancel, 1}, error)) << error;
    EXPECT_EQ(cancel.op, ViewTransferOp::cancel);
    EXPECT_EQ(cancel.key, key);
    EXPECT_FALSE(preview.active);
    EXPECT_FALSE(preview.snapshot);
    EXPECT_TRUE(receive_browser_preview(preview, sender.begin, 2, error)); // Queued old frame.
    EXPECT_EQ(area.accepted, accepted);
}

TEST(BrowserPreview, ParentLossBeforeBeginCancelsWithoutPullingParts)
{
    const auto visual = view_test::object_visuals();
    BrowserViews views;
    views.world = visual.context.world;
    auto& area = views.rows[0];
    area.kind = ViewKind::area;
    area.phase = BrowserViewPhase::live;
    area.accepted.area = visual.scope;
    area.accepted.key = {ViewKind::area, {views.world, 91, 0}};
    BrowserPreview preview;
    const ViewTransferKey key{ViewKind::object_visuals, visual.context};
    std::string error, wire;
    ASSERT_TRUE(expect_browser_preview(preview, views, key, visual.scope, visual.view.objects.size(), 1, error));
    area.phase = BrowserViewPhase::closing;
    ASSERT_TRUE(next_browser_preview_message(preview, views, wire, 2, error));
    EXPECT_TRUE(wire.empty());
    EXPECT_TRUE(preview.cancelled);
    ViewSnapshot source = visual;
    ViewSendState sender;
    ASSERT_TRUE(prepare_view_sends({&source, 1}, {&sender, 1}, 2, error));
    ASSERT_TRUE(receive_browser_preview(preview, sender.begin, 2, error));
    ASSERT_TRUE(next_browser_preview_message(preview, views, wire, 2, error));
    const std::string_view bytes = wire;
    ViewTransferMessage cancel;
    ASSERT_TRUE(decode_view_transfers({&bytes, 1}, {&cancel, 1}, error));
    EXPECT_EQ(cancel.op, ViewTransferOp::cancel);
    EXPECT_FALSE(preview.snapshot);
    EXPECT_FALSE(preview.active);
}

TEST(BrowserPreview, CancelledCaptureReplyAfterAreaCloseDrainsOnlyItsTransfer)
{
    const auto visual = view_test::object_visuals();
    BrowserViews views;
    views.world = visual.context.world;
    BrowserPreview preview;
    const ViewTransferKey key{ViewKind::object_visuals, visual.context};
    std::string error, wire;
    preview.cancelled_request = key.context.subscription + 1;
    EXPECT_FALSE(expect_browser_preview(preview, views, key, visual.scope, visual.view.objects.size(), 1, error));
    EXPECT_FALSE(preview.active);
    preview.cancelled_request = key.context.subscription;
    ASSERT_TRUE(expect_browser_preview(preview, views, key, visual.scope, visual.view.objects.size(), 1, error)) << error;
    EXPECT_TRUE(preview.cancelled);
    EXPECT_EQ(preview.parent, 0);
    ASSERT_TRUE(next_browser_preview_message(preview, views, wire, 2, error));
    EXPECT_TRUE(wire.empty());
    ViewSnapshot source = visual;
    ViewSendState sender;
    ASSERT_TRUE(prepare_view_sends({&source, 1}, {&sender, 1}, 2, error));
    ASSERT_TRUE(receive_browser_preview(preview, sender.begin, 2, error));
    ASSERT_TRUE(next_browser_preview_message(preview, views, wire, 2, error));
    const std::string_view bytes = wire;
    ViewTransferMessage cancel;
    ASSERT_TRUE(decode_view_transfers({&bytes, 1}, {&cancel, 1}, error));
    EXPECT_EQ(cancel.op, ViewTransferOp::cancel);
    EXPECT_EQ(cancel.key, key);
    EXPECT_FALSE(preview.snapshot);
    EXPECT_FALSE(preview.active);
    // The consumed cancellation is not permission to receive a different scope.
    auto next = key;
    ++next.context.subscription;
    EXPECT_FALSE(expect_browser_preview(preview, views, next, visual.scope, visual.view.objects.size(), 3, error));
}

TEST(BrowserPreview, RejectsMismatchedSnapshotBeforePublication)
{
    for (bool wrong_scope : {false, true}) {
        auto visual = view_test::object_visuals();
        BrowserViews views;
        views.world = visual.context.world;
        auto& area = views.rows[0];
        area.kind = ViewKind::area;
        area.phase = BrowserViewPhase::live;
        area.accepted.area = visual.scope;
        area.accepted.key = {ViewKind::area, {views.world, 91, 0}};
        BrowserPreview preview;
        const ViewTransferKey key{ViewKind::object_visuals, visual.context};
        std::string error, wire;
        ASSERT_TRUE(expect_browser_preview(preview, views, key, visual.scope,
            wrong_scope ? visual.view.objects.size() : 1, 1, error));
        if (wrong_scope) { visual.scope = ObjectHandle{ObjectID{999}, ObjectType::area, 1}; }
        ViewSnapshot source = visual;
        ViewSendState sender;
        ASSERT_TRUE(prepare_view_sends({&source, 1}, {&sender, 1}, 1, error));
        ASSERT_TRUE(receive_browser_preview(preview, sender.begin, 1, error));
        bool rejected = false;
        for (size_t i = 0; i < 1024; ++i) {
            ASSERT_TRUE(next_browser_preview_message(preview, views, wire, 1, error));
            ASSERT_FALSE(wire.empty());
            const std::string_view bytes = wire;
            ViewTransferMessage request, response;
            ASSERT_TRUE(decode_view_transfers({&bytes, 1}, {&request, 1}, error));
            ViewTransferStatus status;
            ASSERT_TRUE(handle_view_requests({&sender, 1}, {&request, 1}, {&response, 1}, {&status, 1}, 1));
            if (!receive_browser_preview(preview, response, 1, error)) {
                rejected = true;
                break;
            }
        }
        EXPECT_TRUE(rejected);
        EXPECT_FALSE(preview.snapshot);
    }
}

TEST(BrowserPreview, RejectsUnrequestedFramesAndExpiredAnnouncement)
{
    const auto visual = view_test::object_visuals();
    ViewSnapshot source = visual;
    ViewSendState sender;
    std::string error, wire;
    ASSERT_TRUE(prepare_view_sends({&source, 1}, {&sender, 1}, 1, error));
    BrowserPreview preview;
    EXPECT_FALSE(receive_browser_preview(preview, sender.begin, 1, error));
    BrowserViews views;
    views.world = visual.context.world;
    auto& area = views.rows[0];
    area.kind = ViewKind::area;
    area.phase = BrowserViewPhase::live;
    area.accepted.area = visual.scope;
    area.accepted.key = {ViewKind::area, {views.world, 91, 0}};
    ASSERT_TRUE(expect_browser_preview(preview, views, sender.begin.key, visual.scope, visual.view.objects.size(), 1, error));
    auto future = sender.begin;
    ++future.key.context.subscription;
    EXPECT_FALSE(receive_browser_preview(preview, future, 1, error));
    EXPECT_FALSE(next_browser_preview_message(preview, views, wire, 1 + view_transfer_lease_ms, error));
    EXPECT_FALSE(preview.snapshot);
}
