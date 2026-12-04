#include "server_propset_admission_fixtures.hpp"
#include "server_rule_catalogue_admission_fixtures.hpp"
#include "test_nwn_root.hpp"

#include <nw/formats/Tileset.hpp>
#include <nw/kernel/Kernel.hpp>
#include <nw/kernel/Strings.hpp>
#include <nw/objects/Item.hpp>
#include <nw/objects/Module.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/objects/Store.hpp>
#include <nw/serialization/GffBuilder.hpp>
#include <nw/server/browser_protocol.hpp>
#include <nw/server/view_membership_updates.hpp>
#include <nw/server/view_subscriptions.hpp>
#include <nw/smalls/PropsetPool.hpp>
#include <nw/util/scope_exit.hpp>

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

namespace {
using namespace nw;
using namespace nw::server;
class ViewSubscriptionsTest : public ::testing::Test {
protected:
    ViewAuthority authority;
    std::array<ViewSubscriptions, 2> peers;
    std::array<ObjectHandle, 2> areas;
    Tileset tileset;
    std::string error;
    uint64_t now = 10;
    void SetUp() override
    {
        authority.world = UINT64_MAX;
        authority.service_generation = kernel::services().generation();
        authority.sequence = 7;
        tileset.tiles.resize(1);
        std::array<WorkspaceAreaSource, 2> source;
        for (uint32_t i = 0; i < 2; ++i) {
            auto* area = kernel::objects().make<Area>();
            areas[i] = area->handle();
            area->width = area->height = 1;
            area->tiles.resize(1);
            area->tileset = &tileset;
            area->tileset_resref = Resref{"test_tileset"};
            area->name.add(LanguageID::english, i == 0 ? "Visible" : "Other area");
            source[i] = {areas[i], i + 1, 1};
        }
        ASSERT_TRUE(register_view_roots(authority, source, error)) << error;
        for (auto& peer : peers) {
            peer.grant = {read_area_views | read_inspection_views, {areas[0]}};
        }
    }
    void TearDown() override
    {
        release_view_subscriptions(authority, peers);
        for (const auto area : areas) {
            kernel::objects().destroy(area);
        }
    }
    ViewInterestMessage request(uint64_t id = 1, ViewKind kind = ViewKind::area)
    {
        ViewInterestMessage value{ViewInterestOp::open, {kind, {authority.world, 0, 0}}, id, areas[0]};
        if (kind == ViewKind::inspections) { value.inspections = {{areas[0]}}; }
        return value;
    }
    ViewInterestMessage open(size_t peer, ViewInterestMessage input, ViewSnapshot& snapshot)
    {
        ViewInterestMessage reply;
        EXPECT_TRUE(open_view_subscriptions(authority, std::span{&peers[peer], 1}, std::span{&input, 1}, std::span{&snapshot, 1}, std::span{&reply, 1}, now));
        return reply;
    }
    ViewInterestMessage control(size_t peer, ViewInterestMessage input, ViewInterestOp op)
    {
        input.op = op;
        ViewInterestMessage reply;
        EXPECT_TRUE(control_view_subscriptions(authority, std::span{&peers[peer], 1}, std::span{&input, 1}, std::span{&reply, 1}, now));
        return reply;
    }
    void received(size_t peer, ViewTransferKey key)
    {
        EXPECT_TRUE(receive_view_subscriptions(authority, std::span{&peers[peer], 1}, std::span{&key, 1}, now));
    }
    nlohmann::json root_state() const
    {
        auto result = nlohmann::json::array();
        for (const auto& row : authority.roots) {
            auto bindings = nlohmann::json::array();
            for (const auto& binding : row.bindings.objects) {
                bindings.push_back({binding.object.to_ull(), binding.document, binding.field_versions});
            }
            result.push_back({row.source.object.to_ull(), row.source.document, row.source.revision,
                row.source.toolset, row.pins, row.sequence, row.changed_sequence, row.bindings.world, std::move(bindings)});
        }
        return result;
    }
    void add_spatial_member(ObjectHandle& object)
    {
        const auto source = authority.roots[0].source;
        ASSERT_TRUE(unregister_view_roots(authority, std::span{areas}.first(1), error)) << error;
        auto* waypoint = kernel::objects().make<Waypoint>();
        object = waypoint->handle();
        auto* area = kernel::objects().get<Area>(areas[0]);
        ASSERT_NE(area, nullptr);
        area->waypoints.push_back(waypoint);
        kernel::objects().components().get_or_create_spatial(object)->area = areas[0].id;
        ASSERT_TRUE(register_view_roots(authority, {&source, 1}, error)) << error;
    }
    void retain_spatial_cut(ObjectHandle object, uint64_t sequence)
    {
        auto& root = authority.roots[0];
        ViewAreaCut cut;
        cut.baseline = root.changed_sequence;
        cut.sequence = sequence;
        cut.count = 1;
        cut.objects[0] = {object, {float(sequence), 2, 3}, {1, 0, 0}, {1, 1, 1}};
        root.area_changes.push_back(cut);
        root.changed_sequence = authority.sequence = sequence;
        for (auto& value : authority.roots) {
            if (value.source.document) { value.sequence = sequence; }
        }
    }
};

TEST_F(ViewSubscriptionsTest, SpatialSelectionUsesIndependentInstalledCutsWithoutAdvancingPeers)
{
    ObjectHandle object;
    add_spatial_member(object);
    ASSERT_FALSE(HasFatalFailure());
    std::array<ViewTransferKey, 2> keys;
    std::array<ViewSnapshot, 2> snapshots;
    const auto first = open(0, request(), snapshots[0]);
    ASSERT_EQ(first.op, ViewInterestOp::accepted);
    received(0, first.key);
    ASSERT_EQ(control(0, first, ViewInterestOp::applied).op, ViewInterestOp::applied);
    keys[0] = first.key;
    // An unrelated commit advances publication without changing this Area.
    authority.sequence = 8;
    for (auto& root : authority.roots) {
        if (root.source.document) { root.sequence = 8; }
    }
    const auto second = open(1, request(), snapshots[1]);
    ASSERT_EQ(second.op, ViewInterestOp::accepted);
    received(1, second.key);
    ASSERT_EQ(control(1, second, ViewInterestOp::applied).op, ViewInterestOp::applied);
    keys[1] = second.key;
    ASSERT_EQ(keys[0].context.sequence, 7u);
    ASSERT_EQ(keys[1].context.sequence, 7u);
    ASSERT_EQ(control(1, second, ViewInterestOp::close).op, ViewInterestOp::closed);
    auto& root = authority.roots[0];
    ViewAreaCut cut;
    cut.baseline = 7;
    cut.sequence = 9;
    cut.count = 1;
    cut.objects[0] = {object, {1, 2, 3}, {1, 0, 0}, {1, 1, 1}};
    root.area_changes.push_back(cut);
    root.changed_sequence = 9;
    authority.sequence = 10;
    for (auto& value : authority.roots) {
        if (value.source.document) { value.sequence = 10; }
    }
    const auto newer = open(1, request(2), snapshots[1]);
    ASSERT_EQ(newer.op, ViewInterestOp::accepted);
    received(1, newer.key);
    ASSERT_EQ(control(1, newer, ViewInterestOp::applied).op, ViewInterestOp::applied);
    keys[1] = newer.key;
    ASSERT_EQ(keys[1].context.sequence, 9u);
    cut.baseline = 9;
    cut.sequence = 11;
    cut.objects[0].position.x = 5;
    root.area_changes.push_back(cut);
    root.changed_sequence = 11;
    authority.sequence = 12; // Another unrelated publication after the edits.
    for (auto& value : authority.roots) {
        if (value.source.document) { value.sequence = 12; }
    }
    const auto before_roots = root_state();
    const auto before_peers = peers;
    std::array<AreaSpatialDelta, 2> deltas;
    std::array<ViewSpatialUpdateStatus, 2> statuses;
    ASSERT_TRUE(select_view_spatial_updates(authority, peers, keys, deltas, statuses, now));
    for (size_t i = 0; i < peers.size(); ++i) {
        ASSERT_EQ(statuses[i], ViewSpatialUpdateStatus::ready);
        EXPECT_EQ(deltas[i].baseline, keys[i].context.sequence);
        EXPECT_EQ(deltas[i].context.sequence, i == 0 ? 9u : 11u);
        EXPECT_EQ(deltas[i].context.subscription, keys[i].context.subscription);
        EXPECT_EQ(deltas[i].context.world, authority.world);
        EXPECT_EQ(deltas[i].area, areas[0]);
        ASSERT_EQ(deltas[i].objects.size(), 1u);
        EXPECT_EQ(deltas[i].objects[0], root.area_changes[i].objects[0]);
        EXPECT_EQ(peers[i].rows[0].accepted, before_peers[i].rows[0].accepted);
        EXPECT_EQ(peers[i].rows[0].phase, ViewInterestPhase::live);
        EXPECT_EQ(peers[i].rows[0].progress_ms, before_peers[i].rows[0].progress_ms);
    }
    EXPECT_EQ(root_state(), before_roots);
    // Selection is not an installation acknowledgment or a relaxation of stale
    // reconciliation. Until delivery is integrated, the existing path resyncs.
    std::array<ViewInterestMessage, view_interest_limit> replies;
    ASSERT_TRUE(reconcile_view_subscriptions(authority, peers[0], replies, now));
    EXPECT_EQ(replies[0].op, ViewInterestOp::resync);
    EXPECT_EQ(replies[0].key, keys[0]);
    EXPECT_EQ(root.pins, 1u);
}

TEST_F(ViewSubscriptionsTest, SpatialSelectionRejectsGapsRevocationAndPendingViewsWithoutReplacingOutput)
{
    ObjectHandle object;
    add_spatial_member(object);
    ASSERT_FALSE(HasFatalFailure());
    ViewSnapshot snapshot;
    const auto accepted = open(0, request(), snapshot);
    ASSERT_EQ(accepted.op, ViewInterestOp::accepted);
    received(0, accepted.key);
    ASSERT_EQ(control(0, accepted, ViewInterestOp::applied).op, ViewInterestOp::applied);
    auto& root = authority.roots[0];
    ViewAreaCut cut;
    cut.baseline = 7;
    cut.sequence = 9;
    cut.count = 1;
    cut.objects[0] = {object, {1, 2, 3}, {1, 0, 0}, {1, 1, 1}};
    root.area_changes.push_back(cut);
    cut.baseline = 9;
    cut.sequence = 11;
    root.area_changes.push_back(cut);
    root.changed_sequence = authority.sequence = 11;
    for (auto& value : authority.roots) {
        if (value.source.document) { value.sequence = 11; }
    }
    const auto original_root = root;
    const auto original_peer = peers[0];
    const AreaSpatialDelta sentinel{{123, 456, 789}, 788, areas[1], {}};
    for (int mode = 0; mode < 15; ++mode) {
        SCOPED_TRACE(mode);
        root = original_root;
        peers[0] = original_peer;
        auto key = accepted.key;
        switch (mode) {
        case 0:
            root.area_changes.clear();
            break;
        case 1:
            root.area_changes.erase(root.area_changes.begin());
            break;
        case 2:
            root.area_changes[1].baseline = 10;
            break;
        case 3:
            root.area_changes.pop_back();
            break;
        case 4:
            root.area_changes[0].count = 17;
            break;
        case 5:
            root.area_changes[0].sequence = 7;
            break;
        case 6:
            peers[0].grant.areas.clear();
            break;
        case 7:
            peers[0].grant.capabilities = 0;
            break;
        case 8:
            peers[0].rows[0].phase = ViewInterestPhase::receiving;
            break;
        case 9:
            peers[0].rows[0].phase = ViewInterestPhase::installing;
            break;
        case 10:
            ++key.context.subscription;
            break;
        case 11:
            ++key.context.world;
            break;
        case 12:
            root.area_changes.resize(view_area_cuts_limit + 1);
            break;
        case 13:
            root.area_changes[0].count = 0;
            break;
        case 14:
            root.area_changes.back().sequence = 12;
            root.changed_sequence = 12;
            break;
        }
        auto delta = sentinel;
        auto status = ViewSpatialUpdateStatus::ready;
        ASSERT_TRUE(select_view_spatial_updates(authority, std::span{peers}.first(1), {&key, 1}, {&delta, 1}, {&status, 1}, now));
        EXPECT_EQ(status, ViewSpatialUpdateStatus::resync);
        EXPECT_EQ(delta, sentinel);
        ASSERT_EQ(peers[0].rows.size(), 1u);
        EXPECT_EQ(peers[0].rows[0].accepted, original_peer.rows[0].accepted);
        EXPECT_EQ(root.pins, original_root.pins);
    }
    root = original_root;
    peers[0] = original_peer;
    // Exact current installation needs no new delta, even if the global cut is
    // carried farther by unrelated work. A malformed batch changes nothing.
    peers[0].rows[0].accepted.key.context.sequence = 11;
    auto key = peers[0].rows[0].accepted.key;
    auto delta = sentinel;
    auto status = ViewSpatialUpdateStatus::ready;
    ASSERT_TRUE(select_view_spatial_updates(authority, std::span{peers}.first(1), {&key, 1}, {&delta, 1}, {&status, 1}, now));
    EXPECT_EQ(status, ViewSpatialUpdateStatus::current);
    EXPECT_EQ(delta, sentinel);
    EXPECT_FALSE(select_view_spatial_updates(authority, peers, {&key, 1}, {&delta, 1}, {&status, 1}, now));
    EXPECT_EQ(status, ViewSpatialUpdateStatus::current);
    EXPECT_EQ(delta, sentinel);
}

TEST_F(ViewSubscriptionsTest, InterleavedTileAndSpatialCutsRequireCapabilityAndExactInstallation)
{
    ObjectHandle object;
    add_spatial_member(object);
    ASSERT_FALSE(HasFatalFailure());
    std::array<ViewInterestMessage, 2> accepted;
    for (size_t i = 0; i < peers.size(); ++i) {
        auto input = request();
        input.spatial_updates = true;
        input.tile_updates = i == 0;
        ViewSnapshot snapshot;
        accepted[i] = open(i, input, snapshot);
        ASSERT_EQ(accepted[i].op, ViewInterestOp::accepted);
        received(i, accepted[i].key);
        ASSERT_EQ(control(i, accepted[i], ViewInterestOp::applied).op, ViewInterestOp::applied);
    }
    retain_spatial_cut(object, 9);
    auto& root = authority.roots[0];
    ViewAreaCut tile;
    tile.baseline = 9;
    tile.sequence = 10;
    tile.tiles.push_back({0, {0, 2, 0, 0, 0, 0, 0, 0, 0, 0}});
    root.area_changes.push_back(tile);
    root.changed_sequence = 10;
    retain_spatial_cut(object, 11);
    std::array installed{accepted[0].key, accepted[1].key};
    std::array<ViewSnapshot, 2> snapshots;
    std::array<ViewSpatialUpdateStatus, 2> statuses;
    ASSERT_TRUE(select_view_area_updates(authority, peers, installed, snapshots, statuses, now));
    EXPECT_EQ(statuses[0], ViewSpatialUpdateStatus::ready);
    EXPECT_EQ(statuses[1], ViewSpatialUpdateStatus::resync); // Cannot skip the intervening tile cut.
    EXPECT_TRUE(std::holds_alternative<std::monostate>(snapshots[1]));
    for (const uint64_t sequence : {9u, 10u, 11u}) {
        installed[0] = peers[0].rows[0].accepted.key;
        ASSERT_TRUE(select_view_area_updates(authority, std::span{peers}.first(1), std::span{installed}.first(1), std::span{snapshots}.first(1), std::span{statuses}.first(1), now));
        ASSERT_EQ(statuses[0], ViewSpatialUpdateStatus::ready);
        const auto kind = sequence == 10 ? ViewKind::area_tile_delta : ViewKind::area_spatial_delta;
        if (sequence == 10) {
            ASSERT_TRUE(std::holds_alternative<AreaTileDelta>(snapshots[0]));
            EXPECT_EQ(std::get<AreaTileDelta>(snapshots[0]).tiles, tile.tiles);
            EXPECT_EQ(std::get<AreaTileDelta>(snapshots[0]).baseline, 9u);
        } else {
            ASSERT_TRUE(std::holds_alternative<AreaSpatialDelta>(snapshots[0]));
        }
        auto pending = installed[0];
        pending.kind = kind;
        pending.context.sequence = sequence;
        auto wrong = pending;
        wrong.kind = kind == ViewKind::area_tile_delta ? ViewKind::area_spatial_delta : ViewKind::area_tile_delta;
        ASSERT_TRUE(begin_view_area_updates(authority, std::span{peers}.first(1), std::span{installed}.first(1), {&wrong, 1}, std::span{statuses}.first(1), now));
        EXPECT_EQ(statuses[0], ViewSpatialUpdateStatus::resync);
        EXPECT_EQ(peers[0].rows[0].pending_area_sequence, 0u);
        ASSERT_TRUE(begin_view_area_updates(authority, std::span{peers}.first(1), std::span{installed}.first(1), {&pending, 1}, std::span{statuses}.first(1), now));
        ASSERT_EQ(statuses[0], ViewSpatialUpdateStatus::ready);
        auto applied = accepted[0];
        applied.key = pending;
        applied.spatial_updates = applied.tile_updates = false;
        EXPECT_EQ(control(0, applied, ViewInterestOp::applied).status, ViewInterestStatus::busy);
        EXPECT_EQ(peers[0].rows[0].accepted.key, installed[0]);
        received(0, pending);
        EXPECT_EQ(peers[0].rows[0].accepted.key, installed[0]);
        ASSERT_EQ(control(0, applied, ViewInterestOp::applied).op, ViewInterestOp::applied);
        EXPECT_EQ(peers[0].rows[0].accepted.key.context.sequence, sequence);
        EXPECT_EQ(control(0, applied, ViewInterestOp::applied).op, ViewInterestOp::applied);
        applied.key = wrong;
        EXPECT_EQ(control(0, applied, ViewInterestOp::applied).op, ViewInterestOp::rejected);
    }
    std::array<ViewInterestMessage, view_interest_limit> replies;
    ASSERT_TRUE(reconcile_view_subscriptions(authority, peers[0], replies, now));
    EXPECT_EQ(replies[0].op, ViewInterestOp::none);
    ASSERT_TRUE(reconcile_view_subscriptions(authority, peers[1], replies, now));
    EXPECT_EQ(replies[0].op, ViewInterestOp::resync);
    EXPECT_TRUE(peers[1].rows.empty());
}
TEST_F(ViewSubscriptionsTest, MembershipPreparationBoundsRetainedCapacityAndPreservesOutputOnFailure)
{
    ObjectHandle object;
    add_spatial_member(object);
    ASSERT_FALSE(HasFatalFailure());
    const uint32_t slot = 0;
    const WorkspaceAreaMemberGrant target{authority.roots[0].source.object, object};
    std::vector<ViewAreaCut> cuts;
    ASSERT_TRUE(prepare_view_membership_updates(authority, {&slot, 1}, {&target, 1}, false, cuts, error)) << error;
    ASSERT_EQ(cuts.size(), 1u);
    EXPECT_EQ(cuts[0].removed, std::vector<ObjectHandle>{object});
    EXPECT_GT(cuts[0].membership_bytes, sizeof(ViewAreaCut));
    EXPECT_EQ(cuts[0].baseline, authority.roots[0].changed_sequence);
    EXPECT_EQ(cuts[0].sequence, 0u);
    EXPECT_TRUE(authority.roots[0].area_changes.empty());
    authority.roots[1].area_changes.resize(1);
    authority.roots[1].area_changes[0].membership_bytes = view_membership_retained_bytes_limit;
    EXPECT_FALSE(prepare_view_membership_updates(authority, {&slot, 1}, {&target, 1}, false, cuts, error));
    ASSERT_EQ(cuts.size(), 1u);
    EXPECT_EQ(cuts[0].removed, std::vector<ObjectHandle>{object});
    authority.roots[1].area_changes.clear();
    authority.roots[0].area_changes.resize(view_area_cuts_limit);
    authority.roots[0].area_changes[0].membership_bytes = view_membership_retained_bytes_limit;
    // The oldest revision is released by the matching committed publication.
    ASSERT_TRUE(prepare_view_membership_updates(authority, {&slot, 1}, {&target, 1}, false, cuts, error)) << error;
    EXPECT_EQ(authority.roots[0].area_changes[0].membership_bytes, view_membership_retained_bytes_limit);
    const std::array duplicates{slot, slot};
    EXPECT_FALSE(prepare_view_membership_updates(authority, duplicates, {&target, 1}, false, cuts, error));
    EXPECT_EQ(cuts[0].removed, std::vector<ObjectHandle>{object});
}

TEST_F(ViewSubscriptionsTest, CombinedMembershipPreparationChargesTilesAndRejectsForeignRoots)
{
    ObjectHandle object;
    add_spatial_member(object);
    ASSERT_FALSE(HasFatalFailure());
    const uint32_t slot = 0;
    const WorkspaceAreaMemberGrant target{authority.roots[0].source.object, object};
    AreaTileFieldRow tile{target.area, 0};
    tile.after.height = tile.before.height + 1;
    std::vector<ViewAreaCut> cuts;
    ASSERT_TRUE(prepare_view_membership_updates(authority, {&slot, 1}, {&target, 1}, false, cuts, error, {&tile, 1})) << error;
    ASSERT_EQ(cuts.size(), 1u);
    ASSERT_EQ(cuts[0].tiles.size(), 1u);
    EXPECT_EQ(cuts[0].tiles[0].tile, tile.after);
    EXPECT_EQ(cuts[0].membership_bytes, sizeof(ViewAreaCut) + cuts[0].removed.capacity() * sizeof(ObjectHandle) + cuts[0].tiles.capacity() * sizeof(AreaTileDeltaRow));
    const auto charged = cuts[0].membership_bytes;
    authority.roots[1].area_changes.resize(1);
    authority.roots[1].area_changes[0].membership_bytes = view_membership_retained_bytes_limit - charged + 1;
    EXPECT_FALSE(prepare_view_membership_updates(authority, {&slot, 1}, {&target, 1}, false, cuts, error, {&tile, 1}));
    EXPECT_EQ(cuts[0].membership_bytes, charged);
    authority.roots[1].area_changes.clear();
    const std::array duplicates{tile, tile};
    EXPECT_FALSE(prepare_view_membership_updates(authority, {&slot, 1}, {&target, 1}, false, cuts, error, duplicates));
    tile.owner = authority.roots[1].source.object;
    EXPECT_FALSE(prepare_view_membership_updates(authority, {&slot, 1}, {&target, 1}, false, cuts, error, {&tile, 1}));
    EXPECT_EQ(cuts[0].removed, std::vector<ObjectHandle>{object});
    EXPECT_EQ(cuts[0].tiles.size(), 1u);
}

TEST_F(ViewSubscriptionsTest, InterleavedMembershipCutsRequireOptInAndExactInstallation)
{
    ObjectHandle object;
    add_spatial_member(object);
    ASSERT_FALSE(HasFatalFailure());
    std::array<ViewInterestMessage, 2> accepted;
    for (size_t i = 0; i < peers.size(); ++i) {
        auto input = request();
        input.spatial_updates = true;
        input.tile_updates = true;
        input.membership_updates = i == 0;
        ViewSnapshot snapshot;
        accepted[i] = open(i, input, snapshot);
        ASSERT_EQ(accepted[i].op, ViewInterestOp::accepted);
        received(i, accepted[i].key);
        ASSERT_EQ(control(i, accepted[i], ViewInterestOp::applied).op, ViewInterestOp::applied);
    }
    retain_spatial_cut(object, 9);
    auto& root = authority.roots[0];
    ViewAreaCut tile;
    tile.baseline = 9;
    tile.sequence = 10;
    tile.removed.push_back(object);
    root.area_changes.push_back(tile);
    root.changed_sequence = 10;
    retain_spatial_cut(object, 11);
    std::array installed{accepted[0].key, accepted[1].key};
    std::array<ViewSnapshot, 2> snapshots;
    std::array<ViewSpatialUpdateStatus, 2> statuses;
    ASSERT_TRUE(select_view_area_updates(authority, peers, installed, snapshots, statuses, now));
    EXPECT_EQ(statuses[0], ViewSpatialUpdateStatus::ready);
    EXPECT_EQ(statuses[1], ViewSpatialUpdateStatus::resync); // Cannot skip the intervening membership cut.
    EXPECT_TRUE(std::holds_alternative<std::monostate>(snapshots[1]));
    for (const uint64_t sequence : {9u, 10u, 11u}) {
        installed[0] = peers[0].rows[0].accepted.key;
        ASSERT_TRUE(select_view_area_updates(authority, std::span{peers}.first(1), std::span{installed}.first(1), std::span{snapshots}.first(1), std::span{statuses}.first(1), now));
        ASSERT_EQ(statuses[0], ViewSpatialUpdateStatus::ready);
        const auto kind = sequence == 10 ? ViewKind::area_membership_delta : ViewKind::area_spatial_delta;
        if (sequence == 10) {
            ASSERT_TRUE(std::holds_alternative<AreaMembershipDelta>(snapshots[0]));
            EXPECT_EQ(std::get<AreaMembershipDelta>(snapshots[0]).removed, tile.removed);
            EXPECT_EQ(std::get<AreaMembershipDelta>(snapshots[0]).baseline, 9u);
        } else {
            ASSERT_TRUE(std::holds_alternative<AreaSpatialDelta>(snapshots[0]));
        }
        auto pending = installed[0];
        pending.kind = kind;
        pending.context.sequence = sequence;
        auto wrong = pending;
        wrong.kind = kind == ViewKind::area_membership_delta ? ViewKind::area_spatial_delta : ViewKind::area_membership_delta;
        ASSERT_TRUE(begin_view_area_updates(authority, std::span{peers}.first(1), std::span{installed}.first(1), {&wrong, 1}, std::span{statuses}.first(1), now));
        EXPECT_EQ(statuses[0], ViewSpatialUpdateStatus::resync);
        EXPECT_EQ(peers[0].rows[0].pending_area_sequence, 0u);
        ASSERT_TRUE(begin_view_area_updates(authority, std::span{peers}.first(1), std::span{installed}.first(1), {&pending, 1}, std::span{statuses}.first(1), now));
        ASSERT_EQ(statuses[0], ViewSpatialUpdateStatus::ready);
        auto applied = accepted[0];
        applied.key = pending;
        applied.spatial_updates = applied.tile_updates = applied.membership_updates = false;
        EXPECT_EQ(control(0, applied, ViewInterestOp::applied).status, ViewInterestStatus::busy);
        EXPECT_EQ(peers[0].rows[0].accepted.key, installed[0]);
        received(0, pending);
        EXPECT_EQ(peers[0].rows[0].accepted.key, installed[0]);
        ASSERT_EQ(control(0, applied, ViewInterestOp::applied).op, ViewInterestOp::applied);
        EXPECT_EQ(peers[0].rows[0].accepted.key.context.sequence, sequence);
        EXPECT_EQ(control(0, applied, ViewInterestOp::applied).op, ViewInterestOp::applied);
        applied.key = wrong;
        EXPECT_EQ(control(0, applied, ViewInterestOp::applied).op, ViewInterestOp::rejected);
    }
    std::array<ViewInterestMessage, view_interest_limit> replies;
    ASSERT_TRUE(reconcile_view_subscriptions(authority, peers[0], replies, now));
    EXPECT_EQ(replies[0].op, ViewInterestOp::none);
    ASSERT_TRUE(reconcile_view_subscriptions(authority, peers[1], replies, now));
    EXPECT_EQ(replies[0].op, ViewInterestOp::resync);
    EXPECT_TRUE(peers[1].rows.empty());
}

TEST_F(ViewSubscriptionsTest, CombinedMembershipCutsRequireVersionTwoAndExactInstallation)
{
    ObjectHandle object;
    add_spatial_member(object);
    ASSERT_FALSE(HasFatalFailure());
    std::array<ViewInterestMessage, 2> accepted;
    for (size_t i = 0; i < peers.size(); ++i) {
        auto input = request();
        input.spatial_updates = true;
        input.tile_updates = true;
        input.membership_updates = i == 0;
        ViewSnapshot snapshot;
        accepted[i] = open(i, input, snapshot);
        ASSERT_EQ(accepted[i].op, ViewInterestOp::accepted);
        received(i, accepted[i].key);
        ASSERT_EQ(control(i, accepted[i], ViewInterestOp::applied).op, ViewInterestOp::applied);
    }
    retain_spatial_cut(object, 9);
    auto& root = authority.roots[0];
    ViewAreaCut tile;
    tile.baseline = 9;
    tile.sequence = 10;
    tile.removed.push_back(object);
    tile.tiles.push_back({0, {0, 2, 0, 0, 0, 0, 0, 0, 0, 0}});
    root.area_changes.push_back(tile);
    root.changed_sequence = 10;
    retain_spatial_cut(object, 11);
    std::array installed{accepted[0].key, accepted[1].key};
    std::array<ViewSnapshot, 2> snapshots;
    std::array<ViewSpatialUpdateStatus, 2> statuses;
    ASSERT_TRUE(select_view_area_updates(authority, peers, installed, snapshots, statuses, now));
    EXPECT_EQ(statuses[0], ViewSpatialUpdateStatus::ready);
    EXPECT_EQ(statuses[1], ViewSpatialUpdateStatus::resync); // Cannot skip the intervening membership cut.
    EXPECT_TRUE(std::holds_alternative<std::monostate>(snapshots[1]));
    for (const uint64_t sequence : {9u, 10u, 11u}) {
        installed[0] = peers[0].rows[0].accepted.key;
        ASSERT_TRUE(select_view_area_updates(authority, std::span{peers}.first(1), std::span{installed}.first(1), std::span{snapshots}.first(1), std::span{statuses}.first(1), now));
        ASSERT_EQ(statuses[0], ViewSpatialUpdateStatus::ready);
        const auto kind = sequence == 10 ? ViewKind::area_membership_delta : ViewKind::area_spatial_delta;
        if (sequence == 10) {
            ASSERT_TRUE(std::holds_alternative<AreaMembershipDelta>(snapshots[0]));
            EXPECT_EQ(std::get<AreaMembershipDelta>(snapshots[0]).removed, tile.removed);
            EXPECT_EQ(std::get<AreaMembershipDelta>(snapshots[0]).tiles, tile.tiles);
            EXPECT_EQ(std::get<AreaMembershipDelta>(snapshots[0]).baseline, 9u);
        } else {
            ASSERT_TRUE(std::holds_alternative<AreaSpatialDelta>(snapshots[0]));
        }
        auto pending = installed[0];
        pending.kind = kind;
        pending.context.sequence = sequence;
        auto wrong = pending;
        wrong.kind = kind == ViewKind::area_membership_delta ? ViewKind::area_spatial_delta : ViewKind::area_membership_delta;
        ASSERT_TRUE(begin_view_area_updates(authority, std::span{peers}.first(1), std::span{installed}.first(1), {&wrong, 1}, std::span{statuses}.first(1), now));
        EXPECT_EQ(statuses[0], ViewSpatialUpdateStatus::resync);
        EXPECT_EQ(peers[0].rows[0].pending_area_sequence, 0u);
        ASSERT_TRUE(begin_view_area_updates(authority, std::span{peers}.first(1), std::span{installed}.first(1), {&pending, 1}, std::span{statuses}.first(1), now));
        ASSERT_EQ(statuses[0], ViewSpatialUpdateStatus::ready);
        auto applied = accepted[0];
        applied.key = pending;
        applied.spatial_updates = applied.tile_updates = applied.membership_updates = false;
        EXPECT_EQ(control(0, applied, ViewInterestOp::applied).status, ViewInterestStatus::busy);
        EXPECT_EQ(peers[0].rows[0].accepted.key, installed[0]);
        received(0, pending);
        EXPECT_EQ(peers[0].rows[0].accepted.key, installed[0]);
        ASSERT_EQ(control(0, applied, ViewInterestOp::applied).op, ViewInterestOp::applied);
        EXPECT_EQ(peers[0].rows[0].accepted.key.context.sequence, sequence);
        EXPECT_EQ(control(0, applied, ViewInterestOp::applied).op, ViewInterestOp::applied);
        applied.key = wrong;
        EXPECT_EQ(control(0, applied, ViewInterestOp::applied).op, ViewInterestOp::rejected);
    }
    std::array<ViewInterestMessage, view_interest_limit> replies;
    ASSERT_TRUE(reconcile_view_subscriptions(authority, peers[0], replies, now));
    EXPECT_EQ(replies[0].op, ViewInterestOp::none);
    ASSERT_TRUE(reconcile_view_subscriptions(authority, peers[1], replies, now));
    EXPECT_EQ(replies[0].op, ViewInterestOp::resync);
    EXPECT_TRUE(peers[1].rows.empty());
}

TEST_F(ViewSubscriptionsTest, SpatialUpdatesAdvanceOnlyAfterExactReceiptAndInstallation)
{
    ObjectHandle object;
    add_spatial_member(object);
    ASSERT_FALSE(HasFatalFailure());
    std::array<ViewInterestMessage, 2> accepted;
    for (size_t i = 0; i < peers.size(); ++i) {
        ViewSnapshot snapshot;
        auto input = request();
        input.spatial_updates = true;
        input.tile_updates = i == 0;
        accepted[i] = open(i, input, snapshot);
        ASSERT_EQ(accepted[i].op, ViewInterestOp::accepted);
        EXPECT_EQ(accepted[i].tile_updates, input.tile_updates);
        received(i, accepted[i].key);
        ASSERT_EQ(control(i, accepted[i], ViewInterestOp::applied).op, ViewInterestOp::applied);
    }
    retain_spatial_cut(object, 9);
    retain_spatial_cut(object, 11);
    auto installed = accepted[0].key;
    auto pending = installed;
    pending.kind = ViewKind::area_spatial_delta;
    pending.context.sequence = 9;
    auto status = ViewSpatialUpdateStatus::unavailable;
    ASSERT_TRUE(begin_view_area_updates(authority, std::span{peers}.first(1), {&installed, 1}, {&pending, 1}, {&status, 1}, now));
    ASSERT_EQ(status, ViewSpatialUpdateStatus::ready);
    auto message = accepted[0];
    message.key = pending;
    message.spatial_updates = false;
    message.tile_updates = false;
    EXPECT_EQ(peers[0].rows[0].accepted.key, installed);
    EXPECT_EQ(control(0, message, ViewInterestOp::applied).status, ViewInterestStatus::busy);
    received(0, installed); // An old full-snapshot receipt cannot complete a delta.
    EXPECT_EQ(peers[0].rows[0].phase, ViewInterestPhase::receiving);
    received(0, pending);
    EXPECT_EQ(peers[0].rows[0].phase, ViewInterestPhase::installing);
    const auto progress = peers[0].rows[0].progress_ms;
    ++now;
    received(0, pending);
    EXPECT_EQ(peers[0].rows[0].progress_ms, progress);
    EXPECT_EQ(control(0, accepted[0], ViewInterestOp::applied).status, ViewInterestStatus::busy);
    EXPECT_EQ(peers[0].rows[0].accepted.key, installed);
    ASSERT_EQ(control(0, message, ViewInterestOp::applied).op, ViewInterestOp::applied);
    EXPECT_EQ(peers[0].rows[0].accepted.key.kind, ViewKind::area);
    EXPECT_EQ(peers[0].rows[0].accepted.key.context.sequence, 9u);
    EXPECT_EQ(peers[0].rows[0].pending_area_sequence, 0u);
    EXPECT_LT(peers[0].rows[0].accepted.key.context.sequence, authority.roots[0].changed_sequence);
    EXPECT_EQ(control(0, message, ViewInterestOp::applied).op, ViewInterestOp::applied);
    std::array<ViewInterestMessage, view_interest_limit> replies;
    ASSERT_TRUE(reconcile_view_subscriptions(authority, peers[0], replies, now));
    EXPECT_EQ(replies[0].op, ViewInterestOp::none);
    EXPECT_EQ(authority.roots[0].pins, 2u);

    installed = peers[0].rows[0].accepted.key;
    pending.context.sequence = 11;
    ASSERT_TRUE(begin_view_area_updates(authority, std::span{peers}.first(1), {&installed, 1}, {&pending, 1}, {&status, 1}, now));
    ASSERT_EQ(status, ViewSpatialUpdateStatus::ready);
    EXPECT_EQ(control(0, message, ViewInterestOp::applied).op, ViewInterestOp::rejected);
    message.key = pending;
    auto future = message;
    ++future.key.context.sequence;
    EXPECT_EQ(control(0, future, ViewInterestOp::applied).op, ViewInterestOp::rejected);
    received(0, pending);
    ASSERT_EQ(control(0, message, ViewInterestOp::applied).op, ViewInterestOp::applied);
    EXPECT_EQ(peers[0].rows[0].accepted.key.context.sequence, 11u);
    const auto close = peers[0].rows[0].accepted;
    EXPECT_EQ(control(0, close, ViewInterestOp::close).op, ViewInterestOp::closed);
    EXPECT_EQ(authority.roots[0].pins, 1u);

    installed = accepted[1].key;
    pending = {ViewKind::area_spatial_delta, installed.context};
    pending.context.sequence = 9;
    ASSERT_TRUE(begin_view_area_updates(authority, std::span{peers}.subspan(1), {&installed, 1}, {&pending, 1}, {&status, 1}, now));
    ASSERT_EQ(status, ViewSpatialUpdateStatus::ready);
    message = accepted[1];
    message.key = pending;
    message.spatial_updates = false;
    message.tile_updates = false;
    EXPECT_EQ(control(1, message, ViewInterestOp::close).op, ViewInterestOp::closed);
    EXPECT_EQ(control(1, message, ViewInterestOp::close).op, ViewInterestOp::closed);
    EXPECT_EQ(authority.roots[0].pins, 0u);
}

TEST_F(ViewSubscriptionsTest, PendingSpatialUpdatesResyncOnRevocationRetentionLossAndLeaseExpiry)
{
    ObjectHandle object;
    add_spatial_member(object);
    ASSERT_FALSE(HasFatalFailure());
    ViewSnapshot snapshot;
    auto input = request();
    input.spatial_updates = true;
    const auto accepted = open(0, input, snapshot);
    ASSERT_EQ(accepted.op, ViewInterestOp::accepted);
    received(0, accepted.key);
    ASSERT_EQ(control(0, accepted, ViewInterestOp::applied).op, ViewInterestOp::applied);
    retain_spatial_cut(object, 9);
    auto pending = accepted.key;
    pending.kind = ViewKind::area_spatial_delta;
    pending.context.sequence = 9;
    auto status = ViewSpatialUpdateStatus::unavailable;
    auto wrong = pending;
    ++wrong.context.sequence;
    EXPECT_TRUE(begin_view_area_updates(authority, std::span{peers}.first(1), {&accepted.key, 1}, {&wrong, 1}, {&status, 1}, now));
    EXPECT_EQ(status, ViewSpatialUpdateStatus::resync);
    EXPECT_EQ(peers[0].rows[0].phase, ViewInterestPhase::live);
    EXPECT_FALSE(begin_view_area_updates(authority, peers, {&accepted.key, 1}, {&pending, 1}, {&status, 1}, now));
    ASSERT_TRUE(begin_view_area_updates(authority, std::span{peers}.first(1), {&accepted.key, 1}, {&pending, 1}, {&status, 1}, now));
    ASSERT_EQ(status, ViewSpatialUpdateStatus::ready);
    ASSERT_TRUE(begin_view_area_updates(authority, std::span{peers}.first(1), {&accepted.key, 1}, {&pending, 1}, {&status, 1}, now + 1));
    EXPECT_EQ(status, ViewSpatialUpdateStatus::busy);
    EXPECT_EQ(peers[0].rows[0].progress_ms, now);
    const auto original = peers[0];
    const auto original_root = authority.roots[0];
    for (int mode = 0; mode < 5; ++mode) {
        SCOPED_TRACE(mode);
        peers[0] = original;
        authority.roots[0] = original_root;
        auto time = now;
        if (mode == 0) { peers[0].grant.areas.clear(); }
        if (mode == 1) { peers[0].grant.capabilities = 0; }
        if (mode == 2) { authority.roots[0].area_changes.clear(); }
        if (mode == 3) { time += view_transfer_lease_ms; }
        if (mode == 4) {
            received(0, pending);
            time += view_transfer_lease_ms;
        }
        std::array<ViewInterestMessage, view_interest_limit> replies;
        ASSERT_TRUE(reconcile_view_subscriptions(authority, peers[0], replies, time));
        EXPECT_EQ(replies[0].op, ViewInterestOp::resync);
        EXPECT_EQ(replies[0].key, pending);
        EXPECT_TRUE(peers[0].rows.empty());
        EXPECT_EQ(authority.roots[0].pins, 0u);
    }
}

TEST_F(ViewSubscriptionsTest, CarriedForwardRootsKeepPendingAndLiveViewsAtTheirOwnCut)
{
    peers[1].grant.areas = {areas[1]};
    peers[1].grant.capabilities |= read_variable_views;
    const auto unchanged_cut = authority.roots[1].changed_sequence;
    for (int phase = 0; phase < 3; ++phase) {
        SCOPED_TRACE(phase);
        std::array<ViewSnapshot, 2> snapshots;
        auto other = request(phase * 10 + 1);
        other.area = areas[1];
        const auto changed = open(0, request(phase * 10 + 1), snapshots[0]);
        const auto retained = open(1, other, snapshots[1]);
        ASSERT_EQ(changed.op, ViewInterestOp::accepted);
        ASSERT_EQ(retained.op, ViewInterestOp::accepted);
        if (phase >= 1) { received(1, retained.key); }
        if (phase == 2) { ASSERT_EQ(control(1, retained, ViewInterestOp::applied).op, ViewInterestOp::applied); }
        ++authority.sequence;
        for (auto& root : authority.roots) {
            if (root.source.document) { root.sequence = authority.sequence; }
        }
        authority.roots[0].changed_sequence = authority.sequence;
        ++authority.roots[0].source.revision;
        std::array<ViewInterestMessage, view_interest_limit> replies;
        ASSERT_TRUE(reconcile_view_subscriptions(authority, peers[0], replies, now));
        EXPECT_EQ(replies[0].op, ViewInterestOp::resync);
        ASSERT_TRUE(reconcile_view_subscriptions(authority, peers[1], replies, now));
        EXPECT_EQ(replies[0].op, ViewInterestOp::none);
        ASSERT_EQ(peers[1].rows.size(), 1u);
        if (phase == 0) { received(1, retained.key); }
        if (phase < 2) { ASSERT_EQ(control(1, retained, ViewInterestOp::applied).op, ViewInterestOp::applied); }
        EXPECT_EQ(peers[1].rows[0].accepted.key.context.sequence, unchanged_cut);
        other = request(phase * 10 + 2, ViewKind::inspections);
        other.area = areas[1];
        other.inspections = {{areas[1]}};
        const auto inspection = open(1, other, snapshots[1]);
        ASSERT_EQ(inspection.op, ViewInterestOp::accepted);
        EXPECT_EQ(inspection.key.context.sequence, unchanged_cut);
        EXPECT_EQ(control(1, inspection, ViewInterestOp::close).op, ViewInterestOp::closed);
        other = request(phase * 10 + 3, ViewKind::variables);
        other.area = areas[1];
        other.source_sequence = unchanged_cut;
        other.variables = {{areas[1]}};
        const auto variables = open(1, other, snapshots[1]);
        ASSERT_EQ(variables.op, ViewInterestOp::accepted);
        EXPECT_EQ(variables.key.context.sequence, unchanged_cut);
        EXPECT_EQ(control(1, variables, ViewInterestOp::close).op, ViewInterestOp::closed);
        other.request++;
        other.source_sequence = authority.sequence;
        EXPECT_EQ(open(1, other, snapshots[1]).status, ViewInterestStatus::stale);
        EXPECT_EQ(control(1, retained, ViewInterestOp::close).op, ViewInterestOp::closed);
    }
}

TEST_F(ViewSubscriptionsTest, FutureRootChangeCutCannotGrantOrPublishViews)
{
    authority.roots[0].changed_sequence = authority.sequence + 1;
    EXPECT_FALSE(validate_view_grant(authority, peers[0].grant, error));
    ViewSnapshot snapshot;
    EXPECT_EQ(open(0, request(1), snapshot).status, ViewInterestStatus::stale);
    EXPECT_TRUE(std::holds_alternative<std::monostate>(snapshot));
    EXPECT_TRUE(peers[0].rows.empty());
}

TEST_F(ViewSubscriptionsTest, ObjectIdentityInstallLeaseExpiresOnlyPendingReaders)
{
    const auto object = kernel::objects().make<Item>()->handle();
    auto cleanup = scope_exit([&] {
        release_view_subscriptions(authority, peers);
        kernel::objects().destroy(object);
    });
    const ViewRootSource source{object, 3, 1};
    ASSERT_TRUE(register_view_roots(authority, {&source, 1}, error)) << error;
    for (auto& peer : peers) {
        peer.grant.capabilities = read_object_views;
        peer.grant.areas.clear();
        peer.grant.objects = {object};
    }
    ViewInterestMessage input{ViewInterestOp::open, {ViewKind::object, {authority.world, 0, 0}}, 1};
    input.object = object;
    ViewSnapshot snapshot;
    const auto first = open(0, input, snapshot);
    ASSERT_EQ(first.op, ViewInterestOp::accepted);
    ASSERT_TRUE(std::holds_alternative<ObjectViewSnapshot>(snapshot));
    EXPECT_EQ(std::get<ObjectViewSnapshot>(snapshot), (ObjectViewSnapshot{first.key.context, object, 3, 1}));
    received(0, first.key);
    ASSERT_EQ(control(0, first, ViewInterestOp::applied).op, ViewInterestOp::applied);
    for (const bool received_bytes : {false, true}) {
        const auto pending = open(1, input, snapshot);
        ASSERT_EQ(pending.op, ViewInterestOp::accepted);
        if (received_bytes) { received(1, pending.key); }
        EXPECT_EQ(authority.roots[2].pins, 2u);
        std::array<ViewInterestMessage, view_interest_limit> replies;
        now += view_transfer_lease_ms - 1;
        ASSERT_TRUE(reconcile_view_subscriptions(authority, peers[1], replies, now));
        EXPECT_EQ(replies[0].op, ViewInterestOp::none);
        ++now;
        ASSERT_TRUE(reconcile_view_subscriptions(authority, peers[1], replies, now));
        EXPECT_EQ(replies[0].op, ViewInterestOp::resync);
        EXPECT_EQ(replies[0].key, pending.key);
        EXPECT_TRUE(peers[1].rows.empty());
        EXPECT_EQ(authority.roots[2].pins, 1u);
        ASSERT_TRUE(reconcile_view_subscriptions(authority, peers[0], replies, now));
        EXPECT_EQ(replies[0].op, ViewInterestOp::none);
        EXPECT_EQ(peers[0].rows.size(), 1u);
        ++input.request;
    }
}

TEST_F(ViewSubscriptionsTest, StandaloneRootsBindOnlyTheirOwnHandlesAndDoNotGrantAreaAccess)
{
    auto& objects = kernel::objects();
    const std::array roots{objects.make<Creature>()->handle(), objects.make<Door>()->handle(),
        objects.make<Encounter>()->handle(), objects.make<Item>()->handle(), objects.make<Placeable>()->handle(),
        objects.make<Sound>()->handle(), objects.make<Store>()->handle(), objects.make<Trigger>()->handle(),
        objects.make<Waypoint>()->handle()};
    auto cleanup = scope_exit([&] {
        for (auto root : roots) {
            objects.destroy(root);
        }
    });
    auto* child = objects.make<Item>();
    objects.get<Item>(roots[3])->inventory().items.push_back({false, 0, 0, child->handle()});
    const auto count = objects.object_count();
    std::array<ViewRootSource, roots.size()> sources;
    for (size_t i = 0; i < roots.size(); ++i) {
        sources[i] = {roots[i], static_cast<uint32_t>(i + 3), 1};
    }
    ASSERT_TRUE(register_view_roots(authority, sources, error)) << error;
    EXPECT_EQ(objects.object_count(), count);
    for (size_t i = 0; i < sources.size(); ++i) {
        const auto& root = authority.roots[i + 2];
        EXPECT_EQ(root.source.object, roots[i]);
        EXPECT_EQ(root.source.document, i + 3);
        EXPECT_EQ(root.sequence, authority.sequence);
        EXPECT_EQ(root.pins, 0u);
        ASSERT_EQ(root.bindings.objects.size(), 1u);
        EXPECT_EQ(root.bindings.objects[0].object, roots[i]);
        EXPECT_EQ(root.bindings.objects[0].document, i + 3);
    }
    peers[0].grant.capabilities = read_variable_views;
    for (size_t i = 0; i < roots.size(); ++i) {
        peers[0].grant.objects = {roots[i]};
        ASSERT_TRUE(validate_view_grant(authority, peers[0].grant, error)) << error;
        auto selected = request(i + 10, ViewKind::variables);
        selected.area = ObjectHandle{};
        selected.object = roots[i];
        selected.source_sequence = authority.sequence;
        selected.variables = {{roots[i]}};
        ViewSnapshot snapshot;
        const auto accepted = open(0, selected, snapshot);
        ASSERT_EQ(accepted.op, ViewInterestOp::accepted);
        ASSERT_TRUE(std::holds_alternative<VariableViewSnapshot>(snapshot));
        EXPECT_EQ(std::get<VariableViewSnapshot>(snapshot).scope, roots[i]);
        EXPECT_EQ(authority.roots[i + 2].pins, 1u);
        EXPECT_EQ(control(0, accepted, ViewInterestOp::close).op, ViewInterestOp::closed);
        EXPECT_EQ(authority.roots[i + 2].pins, 0u);
    }
    peers[0].grant.objects.clear();
    auto grant = peers[0].grant;
    grant.areas = {roots[3]};
    EXPECT_FALSE(validate_view_grant(authority, grant, error));
    auto invalid = request();
    invalid.area = roots[3];
    ViewSnapshot output;
    EXPECT_EQ(open(0, invalid, output).status, ViewInterestStatus::invalid);
    EXPECT_TRUE(std::holds_alternative<std::monostate>(output));
    const WorkspaceAreaSource disguised{roots[3], 20, 1, false};
    EXPECT_FALSE(register_view_roots(authority, std::span{&disguised, 1}, error));
    authority.roots[5].pins = 1;
    const auto pinned = root_state();
    EXPECT_FALSE(unregister_view_roots(authority, roots, error));
    EXPECT_EQ(root_state(), pinned);
    authority.roots[5].pins = 0;
    ASSERT_TRUE(unregister_view_roots(authority, roots, error)) << error;
    EXPECT_EQ(objects.object_count(), count); // Registration never owns native destruction.
}

TEST_F(ViewSubscriptionsTest, StandaloneScopesKeepRootIconsAndNestedPagesIndependentAcrossPeers)
{
    auto& objects = kernel::objects();
    auto* owner = objects.load_file<Item>("test_data/user/development/cloth028.uti");
    auto* child = objects.load_file<Item>("test_data/user/development/cloth028.uti");
    auto* foreign = objects.make<Item>();
    ASSERT_NE(owner, nullptr);
    ASSERT_NE(child, nullptr);
    const auto root = owner->handle(), nested = child->handle(), other = foreign->handle();
    auto cleanup = scope_exit([&] {
        release_view_subscriptions(authority, peers);
        objects.destroy(root);
        objects.destroy(other);
    });
    owner->inventory() = Inventory{1, 10, 10, owner};
    owner->inventory().items.push_back({false, 0, 0, nested});
    ASSERT_TRUE(objects.components().set_item_layout(nested, 1, 1));
    objects.components().get_or_create_locals(nested)->set_int("value", 9);
    const std::array<ViewRootSource, 2> sources{{{root, 3, 1}, {other, 4, 1}}};
    ASSERT_TRUE(register_view_roots(authority, sources, error)) << error;
    for (auto& peer : peers) {
        peer.grant.capabilities = read_variable_views | read_inventory_views | read_item_icons;
        peer.grant.areas.clear();
    }
    const auto selected = [&](size_t peer, ViewKind kind, ObjectHandle target) {
        ViewInterestMessage value{ViewInterestOp::open, {kind, {authority.world, 0, 0}}, peers[peer].last_request + 1};
        value.object = root;
        value.source_sequence = authority.sequence;
        if (kind == ViewKind::variables) { value.variables = {{target}}; }
        if (kind == ViewKind::inventory_pages) { value.inventory_pages = {{target, 0}}; }
        if (kind == ViewKind::item_icons) { value.icon_items = {target}; }
        return value;
    };
    ViewSnapshot output;
    EXPECT_EQ(open(0, selected(0, ViewKind::variables, root), output).status, ViewInterestStatus::denied);
    for (auto& peer : peers) {
        peer.grant.objects = {root};
        ASSERT_TRUE(validate_view_grant(authority, peer.grant, error)) << error;
    }
    auto wrong_scope = selected(0, ViewKind::variables, root);
    wrong_scope.object = other;
    EXPECT_EQ(open(0, wrong_scope, output).status, ViewInterestStatus::denied);
    EXPECT_EQ(open(0, selected(0, ViewKind::variables, other), output).status, ViewInterestStatus::denied);
    EXPECT_EQ(open(0, selected(0, ViewKind::variables, nested), output).status, ViewInterestStatus::denied);
    const auto own_icon = open(0, selected(0, ViewKind::item_icons, root), output);
    ASSERT_EQ(own_icon.op, ViewInterestOp::accepted);
    ASSERT_TRUE(std::holds_alternative<ItemIconViewSnapshot>(output));
    EXPECT_EQ(std::get<ItemIconViewSnapshot>(output).scope, root);
    EXPECT_EQ(std::get<ItemIconViewSnapshot>(output).icons.items[0].item, root);
    EXPECT_EQ(peers[0].rows.back().inventory_parent, 0u);
    received(0, own_icon.key);
    ASSERT_EQ(control(0, own_icon, ViewInterestOp::applied).op, ViewInterestOp::applied);
    EXPECT_EQ(open(0, selected(0, ViewKind::item_icons, nested), output).status, ViewInterestStatus::denied);
    const auto page = open(0, selected(0, ViewKind::inventory_pages, root), output);
    ASSERT_EQ(page.op, ViewInterestOp::accepted);
    EXPECT_EQ(control(0, page, ViewInterestOp::applied).status, ViewInterestStatus::busy);
    received(0, page.key);
    EXPECT_EQ(open(0, selected(0, ViewKind::variables, nested), output).status, ViewInterestStatus::denied);
    ASSERT_EQ(control(0, page, ViewInterestOp::applied).op, ViewInterestOp::applied);
    const auto values = open(0, selected(0, ViewKind::variables, nested), output);
    ASSERT_EQ(values.op, ViewInterestOp::accepted);
    const auto& rows = std::get<VariableViewSnapshot>(output).pages[0].rows;
    const auto found = std::ranges::find_if(rows, [](const auto& row) { return row.value.name == "value"; });
    ASSERT_NE(found, rows.end());
    EXPECT_EQ(found->value.type, ScalarVariableType::integer);
    EXPECT_EQ(found->value.integer, 9);
    received(0, values.key);
    ASSERT_EQ(control(0, values, ViewInterestOp::applied).op, ViewInterestOp::applied);
    EXPECT_EQ(open(1, selected(1, ViewKind::variables, nested), output).status, ViewInterestStatus::denied);
    const auto own_values = open(1, selected(1, ViewKind::variables, root), output);
    ASSERT_EQ(own_values.op, ViewInterestOp::accepted);
    received(1, own_values.key);
    ASSERT_EQ(control(1, own_values, ViewInterestOp::applied).op, ViewInterestOp::applied);
    EXPECT_EQ(authority.roots[2].pins, 4u);
    ASSERT_EQ(control(0, page, ViewInterestOp::close).op, ViewInterestOp::closed);
    std::array<ViewInterestMessage, view_interest_limit> replies;
    ASSERT_TRUE(reconcile_view_subscriptions(authority, peers[0], replies, now));
    EXPECT_TRUE(std::ranges::any_of(replies, [&](const auto& row) { return row.op == ViewInterestOp::resync && row.key == values.key; }));
    ASSERT_EQ(peers[0].rows.size(), 1u);
    EXPECT_EQ(peers[0].rows[0].accepted.key, own_icon.key);
    EXPECT_EQ(authority.roots[2].pins, 2u);
    peers[0].grant.objects.clear();
    ASSERT_TRUE(reconcile_view_subscriptions(authority, peers[0], replies, now));
    EXPECT_TRUE(peers[0].rows.empty());
    EXPECT_EQ(authority.roots[2].pins, 1u);
    EXPECT_FALSE(unregister_view_roots(authority, {&root, 1}, error));
    ASSERT_EQ(control(1, own_values, ViewInterestOp::close).op, ViewInterestOp::closed);
    EXPECT_EQ(authority.roots[2].pins, 0u);
    const std::array handles{root, other};
    ASSERT_TRUE(unregister_view_roots(authority, handles, error)) << error;
}

TEST_F(ViewSubscriptionsTest, InvalidStandaloneRegistrationBatchesPreserveEveryRoot)
{
    auto& objects = kernel::objects();
    const std::array roots{objects.make<Item>()->handle(), objects.make<Door>()->handle()};
    auto cleanup = scope_exit([&] { for (auto root : roots) { objects.destroy(root); } });
    const auto before = root_state();
    const auto count = objects.object_count();
    for (int mode = 0; mode < 13; ++mode) {
        SCOPED_TRACE(mode);
        std::array<ViewRootSource, 2> sources{{{roots[0], 3, 1}, {roots[1], 4, 1}}};
        auto& bad = sources[1];
        switch (mode) {
        case 0:
            bad.document = 0;
            break;
        case 1:
            bad.document = browser_catalog_limit + 1;
            break;
        case 2:
            bad.revision = 0;
            break;
        case 3:
            bad.revision = uint64_t{INT64_MAX} + 1;
            break;
        case 4:
            bad.document = 3;
            break;
        case 5:
            bad.object = roots[0];
            break;
        case 6:
            bad.document = 1;
            break;
        case 7:
            bad.object = areas[0];
            break;
        case 8:
            ++bad.object.version;
            break;
        case 9:
            bad.object.type = ObjectType::player;
            break;
        case 10:
            bad.toolset = true;
            break;
        case 11:
            bad.object = ObjectHandle{};
            break;
        case 12:
            ++authority.service_generation;
            break;
        }
        EXPECT_FALSE(register_view_roots(authority, sources, error));
        EXPECT_FALSE(error.empty());
        if (mode == 12) { --authority.service_generation; }
        EXPECT_EQ(root_state(), before);
        EXPECT_EQ(objects.object_count(), count);
    }
    std::array<ViewRootSource, view_batch_limit + 1> oversized;
    EXPECT_FALSE(register_view_roots(authority, oversized, error));
    EXPECT_EQ(root_state(), before);
}

TEST_F(ViewSubscriptionsTest, StandalonePropsetsRequireExactFieldsAndAnInstalledManifest)
{
    ASSERT_TRUE(propset_admission_test::configure(authority, error)) << error;
    auto& objects = kernel::objects();
    const auto root = objects.make<Door>()->handle();
    auto cleanup = scope_exit([&] { release_view_subscriptions(authority, peers); objects.destroy(root); });
    const ViewRootSource source{root, 3, 1};
    ASSERT_TRUE(register_view_roots(authority, {&source, 1}, error)) << error;
    ASSERT_TRUE(propset_admission_test::populate(root));
    peers[0].grant = propset_admission_test::grant(authority, root);
    ASSERT_TRUE(validate_view_grant(authority, peers[0].grant, error)) << error;
    const auto grant = peers[0].grant;
    for (int mode = 0; mode < 5; ++mode) {
        auto bad = grant;
        if (mode == 0) { bad.objects.push_back(root); }
        if (mode == 1) { bad.objects = {areas[0]}; }
        if (mode == 2) { ++bad.objects[0].version; }
        if (mode == 3) { bad.propset_fields[0].owner = areas[0]; }
        if (mode == 4) { bad.objects.resize(view_root_limit + 1, root); }
        EXPECT_FALSE(validate_view_grant(authority, bad, error)) << mode;
    }
    ViewSnapshot output;
    const auto parent = open(0, propset_admission_test::manifest(authority.world), output);
    ASSERT_EQ(parent.op, ViewInterestOp::accepted);
    auto selected = propset_admission_test::baseline(parent, root, 2);
    received(0, parent.key);
    EXPECT_EQ(open(0, selected, output).status, ViewInterestStatus::busy);
    ASSERT_EQ(control(0, parent, ViewInterestOp::applied).op, ViewInterestOp::applied);
    selected.request = 3;
    selected.propset_fields[0].target.field = 3;
    EXPECT_EQ(open(0, selected, output).status, ViewInterestStatus::denied);
    selected = propset_admission_test::baseline(parent, root, 4);
    const auto accepted = open(0, selected, output);
    ASSERT_EQ(accepted.op, ViewInterestOp::accepted);
    EXPECT_EQ(accepted.object, root);
    ASSERT_TRUE(std::holds_alternative<PropsetBaselineView>(output));
    EXPECT_EQ(std::get<PropsetBaselineView>(output).baseline.fields.size(), 2u);
    EXPECT_EQ(std::get<PropsetBaselineView>(output).baseline.integers.front(), 17);
    EXPECT_EQ(authority.roots[2].pins, 1u);
    auto forged = accepted;
    forged.object = ObjectHandle{};
    forged.area = areas[0];
    EXPECT_EQ(control(0, forged, ViewInterestOp::close).status, ViewInterestStatus::stale);
    EXPECT_EQ(authority.roots[2].pins, 1u);
    ASSERT_EQ(control(0, parent, ViewInterestOp::close).op, ViewInterestOp::closed);
    std::array<ViewInterestMessage, view_interest_limit> replies;
    ASSERT_TRUE(reconcile_view_subscriptions(authority, peers[0], replies, now));
    EXPECT_TRUE(peers[0].rows.empty());
    EXPECT_EQ(authority.roots[2].pins, 0u);
}

TEST_F(ViewSubscriptionsTest, StandaloneStorePagesAdmitOnlyTheirInstalledNamedDetails)
{
    auto& objects = kernel::objects();
    auto& rt = kernel::runtime();
    auto* store = objects.make<Store>();
    auto* item = objects.load_file<Item>("test_data/user/development/cloth028.uti");
    ASSERT_NE(item, nullptr);
    const auto root = store->handle(), member = item->handle();
    store->inventory().miscellaneous.items.push_back({false, 0, 0, member});
    auto cleanup = scope_exit([&] { release_view_subscriptions(authority, peers); objects.destroy(root); });
    const ViewRootSource source{root, 3, 1};
    ASSERT_TRUE(register_view_roots(authority, {&source, 1}, error)) << error;
    std::vector<smalls::PropsetViewDefinition> declarations;
    ASSERT_TRUE(rt.profile_replication_views(declarations, error)) << error;
    ASSERT_TRUE(register_view_information(authority, 1, declarations, error)) << error;
    std::array<ViewInterestMessage, 2> manifests;
    ViewSnapshot output;
    for (size_t i = 0; i < peers.size(); ++i) {
        auto& grant = peers[i].grant;
        grant.capabilities = read_propset_views | read_information_views | read_list_views;
        grant.propset_generation = 1;
        grant.presentation_clients = 2;
        grant.areas.clear();
        grant.objects = {root};
        ASSERT_TRUE(validate_view_grant(authority, grant, error)) << error;
        manifests[i] = open(i, propset_admission_test::manifest(authority.world), output);
        ASSERT_EQ(manifests[i].op, ViewInterestOp::accepted);
        received(i, manifests[i].key);
        ASSERT_EQ(control(i, manifests[i], ViewInterestOp::applied).op, ViewInterestOp::applied);
    }
    const auto details = [&](size_t peer, ObjectHandle target) {
        ViewInterestMessage selected{ViewInterestOp::open, {ViewKind::inspections, {authority.world, 0, 0}}, peers[peer].last_request + 1};
        selected.object = root;
        selected.source_sequence = authority.sequence;
        selected.propset_generation = 1;
        selected.manifest_subscription = manifests[peer].key.context.subscription;
        selected.information = {{target, "object_details", 2, LanguageID::english}};
        return selected;
    };
    const auto own = open(0, details(0, root), output);
    ASSERT_EQ(own.op, ViewInterestOp::accepted);
    received(0, own.key);
    ASSERT_EQ(control(0, own, ViewInterestOp::applied).op, ViewInterestOp::applied);
    EXPECT_EQ(open(0, details(0, member), output).status, ViewInterestStatus::denied);
    ViewInterestMessage list{ViewInterestOp::open, {ViewKind::lists, {authority.world, 0, 0}}, peers[0].last_request + 1};
    list.object = root;
    list.source_sequence = authority.sequence;
    list.lists = {{root, ObjectListSurface::store_inventory, LanguageID::english, 0, 1}};
    const auto page = open(0, list, output);
    ASSERT_EQ(page.op, ViewInterestOp::accepted);
    ASSERT_TRUE(std::holds_alternative<ListViewSnapshot>(output));
    EXPECT_EQ(std::get<ListViewSnapshot>(output).scope, root);
    EXPECT_EQ(std::get<ListViewSnapshot>(output).pages[0].rows[0].member, member);
    received(0, page.key);
    ASSERT_EQ(control(0, page, ViewInterestOp::applied).op, ViewInterestOp::applied);
    const auto selected = details(0, member);
    const auto child = open(0, selected, output);
    ASSERT_EQ(child.op, ViewInterestOp::accepted);
    ASSERT_TRUE(std::holds_alternative<InspectionViewSnapshot>(output));
    const auto actual = std::get<InspectionViewSnapshot>(output);
    EXPECT_EQ(actual.scope, root);
    NamedInspection expected;
    ASSERT_TRUE(rt.profile_information(selected.information, {&expected, 1}, error)) << error;
    ASSERT_EQ(actual.information.size(), 1u);
    EXPECT_EQ(actual.information[0], expected);
    received(0, child.key);
    ASSERT_EQ(control(0, child, ViewInterestOp::applied).op, ViewInterestOp::applied);
    EXPECT_EQ(open(1, details(1, member), output).status, ViewInterestStatus::denied);
    ASSERT_EQ(control(0, page, ViewInterestOp::close).op, ViewInterestOp::closed);
    std::array<ViewInterestMessage, view_interest_limit> resync;
    ASSERT_TRUE(reconcile_view_subscriptions(authority, peers[0], resync, now));
    EXPECT_TRUE(std::ranges::any_of(resync, [&](const auto& row) { return row.op == ViewInterestOp::resync && row.key == child.key; }));
    EXPECT_EQ(authority.roots[2].pins, 1u);
}

TEST_F(ViewSubscriptionsTest, MixedRootsPreserveInputOrderAndNormalAreaSubscriptions)
{
    auto& objects = kernel::objects();
    const std::array roots{objects.make<Item>()->handle(), objects.make<Door>()->handle()};
    auto cleanup = scope_exit([&] { for (auto root : roots) { objects.destroy(root); } });
    ASSERT_TRUE(unregister_view_roots(authority, std::span{areas}.first(1), error)) << error;
    const std::array<ViewRootSource, 3> sources{{{roots[0], 3, 1}, {areas[0], 1, 1, true}, {roots[1], 4, 1}}};
    ASSERT_TRUE(register_view_roots(authority, sources, error)) << error;
    EXPECT_EQ(authority.roots[0].source.object, roots[0]);
    EXPECT_EQ(authority.roots[1].source.object, areas[1]);
    EXPECT_EQ(authority.roots[2].source.object, areas[0]);
    EXPECT_EQ(authority.roots[3].source.object, roots[1]);
    ViewSnapshot output;
    const auto accepted = open(0, request(), output);
    ASSERT_EQ(accepted.op, ViewInterestOp::accepted);
    ASSERT_TRUE(std::holds_alternative<AreaViewSnapshot>(output));
    EXPECT_EQ(std::get<AreaViewSnapshot>(output).view.area, areas[0]);
    EXPECT_EQ(authority.roots[2].pins, 1u);
    EXPECT_EQ(authority.roots[0].pins, 0u);
    const auto before = root_state();
    const std::array release{roots[0], areas[0], roots[1]};
    EXPECT_FALSE(unregister_view_roots(authority, release, error));
    EXPECT_EQ(root_state(), before);
    control(0, accepted, ViewInterestOp::close);
    ASSERT_TRUE(unregister_view_roots(authority, release, error)) << error;
    EXPECT_EQ(authority.roots[1].source.object, areas[1]);
}

TEST_F(ViewSubscriptionsTest, DirectAreaMembersCannotAlsoBeRegisteredAsStandaloneRoots)
{
    auto& objects = kernel::objects();
    auto* item = objects.load_file<Item>("test_data/user/development/cloth028.uti");
    ASSERT_NE(item, nullptr);
    auto* area = objects.get<Area>(areas[0]);
    auto cleanup = scope_exit([&] { area->items.clear(); objects.destroy(item->handle()); });
    const auto source = authority.roots[0].source;
    ASSERT_TRUE(unregister_view_roots(authority, std::span{areas}.first(1), error)) << error;
    area->items.push_back(item);
    objects.components().get_or_create_spatial(item->handle())->area = areas[0].id;
    ASSERT_TRUE(register_view_roots(authority, std::span{&source, 1}, error)) << error;
    const ViewRootSource standalone{item->handle(), 3, 1};
    const auto before = root_state();
    EXPECT_FALSE(register_view_roots(authority, std::span{&standalone, 1}, error));
    EXPECT_NE(error.find("multiple roots"), std::string::npos) << error;
    EXPECT_EQ(root_state(), before);
    ASSERT_TRUE(unregister_view_roots(authority, std::span{areas}.first(1), error)) << error;
    const auto empty = root_state();
    const std::array mixed{standalone, source};
    EXPECT_FALSE(register_view_roots(authority, mixed, error));
    EXPECT_EQ(root_state(), empty);
    ASSERT_TRUE(register_view_roots(authority, std::span{&standalone, 1}, error)) << error;
    const auto root_only = root_state();
    EXPECT_FALSE(register_view_roots(authority, std::span{&source, 1}, error));
    EXPECT_EQ(root_state(), root_only);
}

TEST_F(ViewSubscriptionsTest, StandaloneRootsShareCapacityAndRejectStaleOrInvalidReleaseBatches)
{
    auto& objects = kernel::objects();
    std::vector<ObjectHandle> handles;
    auto cleanup = scope_exit([&] { for (auto handle : handles) { objects.destroy(handle); } });
    for (size_t first = 2; first < view_root_limit;) {
        std::array<ViewRootSource, view_batch_limit> sources;
        const auto count = std::min(view_batch_limit, view_root_limit - first);
        for (size_t i = 0; i < count; ++i) {
            handles.push_back(objects.make<Door>()->handle());
            sources[i] = {handles.back(), static_cast<uint32_t>(first + i + 1), 1};
        }
        ASSERT_TRUE(register_view_roots(authority, std::span{sources}.first(count), error)) << error;
        first += count;
    }
    handles.push_back(objects.make<Door>()->handle());
    const ViewRootSource extra{handles.back(), view_root_limit + 1, 1};
    const auto before = root_state();
    EXPECT_FALSE(register_view_roots(authority, std::span{&extra, 1}, error));
    EXPECT_EQ(root_state(), before);
    const std::array duplicate{handles[0], handles[0]};
    EXPECT_FALSE(unregister_view_roots(authority, duplicate, error));
    const std::array unknown{handles[0], handles.back()};
    EXPECT_FALSE(unregister_view_roots(authority, unknown, error));
    ++authority.service_generation;
    EXPECT_FALSE(unregister_view_roots(authority, std::span{handles}.first(2), error));
    --authority.service_generation;
    EXPECT_EQ(root_state(), before);
    ASSERT_TRUE(unregister_view_roots(authority, std::span{handles}.first(1), error)) << error;
    ASSERT_TRUE(register_view_roots(authority, std::span{&extra, 1}, error)) << error;
    EXPECT_EQ(authority.roots[2].source.object, handles.back());
}

TEST_F(ViewSubscriptionsTest, SyntheticBindingBudgetsRejectBeforePublication)
{
    auto& objects = kernel::objects();
    const auto handle = objects.make<Door>()->handle();
    auto cleanup = scope_exit([&] { objects.destroy(handle); });
    auto& bindings = authority.roots[0].bindings.objects;
    const auto original = bindings;
    auto restore = scope_exit([&] { bindings = original; });
    const ViewRootSource source{handle, 3, 1};
    // Synthetic accounting-only fixtures, not a representative native graph.
    // The two resident roots already exhaust (or exceed) the binding budget.
    for (const auto count : {workspace_binding_limit - 1, workspace_binding_limit}) {
        bindings.resize(count, original.front());
        EXPECT_FALSE(register_view_roots(authority, std::span{&source, 1}, error));
        EXPECT_NE(error.find("binding"), std::string::npos) << error;
        EXPECT_EQ(bindings.size(), count);
        EXPECT_EQ(authority.roots[2].source.document, 0u);
    }
}

TEST_F(ViewSubscriptionsTest, RetiredGrantsAndKindsCannotPinOrPublish)
{
    for (const auto [kind, bit] : {std::pair{2, 2}, std::pair{7, 128}}) {
        auto grant = peers[0].grant;
        grant.capabilities |= bit;
        EXPECT_FALSE(validate_view_grant(authority, grant, error));
        auto selected = request(1, static_cast<ViewKind>(kind));
        ViewSnapshot output;
        ViewInterestMessage reply;
        ASSERT_TRUE(open_view_subscriptions(authority, {&peers[0], 1}, {&selected, 1}, {&output, 1}, {&reply, 1}, now));
        EXPECT_EQ(reply.op, ViewInterestOp::rejected);
        EXPECT_EQ(reply.status, ViewInterestStatus::invalid);
        EXPECT_TRUE(std::holds_alternative<std::monostate>(output));
        EXPECT_TRUE(peers[0].rows.empty());
        EXPECT_EQ(authority.roots[0].pins, 0);
    }
}

TEST_F(ViewSubscriptionsTest, TwoPeersPinOneNativeAreaAndInspectionAddsNoAreaSnapshot)
{
    const auto count = kernel::objects().object_count();
    std::array<ViewSnapshot, 2> output;
    const std::array requests{request(), request()};
    std::array<ViewInterestMessage, 2> replies;
    ASSERT_TRUE(open_view_subscriptions(authority, peers, requests, output, replies, now));
    EXPECT_EQ(authority.roots[0].pins, 2u);
    EXPECT_EQ(kernel::objects().object_count(), count);
    EXPECT_FALSE(unregister_view_roots(authority, std::span{&areas[0], 1}, error));
    for (size_t i = 0; i < 2; ++i) {
        ASSERT_EQ(replies[i].op, ViewInterestOp::accepted);
        EXPECT_EQ(std::get<AreaViewSnapshot>(output[i]).view.area, areas[0]);
        EXPECT_EQ(std::get<AreaViewSnapshot>(output[i]).context.sequence, 7u);
        EXPECT_EQ(control(i, replies[i], ViewInterestOp::applied).status, ViewInterestStatus::busy);
        received(i, replies[i].key);
        EXPECT_EQ(control(i, replies[i], ViewInterestOp::applied).op, ViewInterestOp::applied);
        EXPECT_EQ(control(i, replies[i], ViewInterestOp::applied).op, ViewInterestOp::applied);
    }
    const auto inspection = open(0, request(2, ViewKind::inspections), output[0]);
    ASSERT_EQ(inspection.op, ViewInterestOp::accepted);
    ASSERT_TRUE(std::holds_alternative<InspectionViewSnapshot>(output[0]));
    EXPECT_EQ(std::get<InspectionViewSnapshot>(output[0]).views[0].rows[0].value, "Visible");
    EXPECT_EQ(authority.roots[0].pins, 3u);
    EXPECT_EQ(control(0, inspection, ViewInterestOp::close).op, ViewInterestOp::closed);
    EXPECT_EQ(control(0, inspection, ViewInterestOp::close).op, ViewInterestOp::closed);
    EXPECT_EQ(authority.roots[0].pins, 2u);
    release_view_subscriptions(authority, peers);
    EXPECT_EQ(authority.roots[0].pins, 0u);
    EXPECT_TRUE(unregister_view_roots(authority, std::span{&areas[0], 1}, error));
}
TEST_F(ViewSubscriptionsTest, PermissionsPrecedeLookupAndForeignInspectionTargetsDoNotLeak)
{
    ViewSnapshot output;
    auto input = request();
    input.area = areas[1];
    EXPECT_EQ(open(0, input, output).status, ViewInterestStatus::denied);
    input = request(2, ViewKind::inspections);
    input.inspections[0].object = areas[1];
    EXPECT_EQ(open(0, input, output).status, ViewInterestStatus::denied);
    input = request(3);
    input.toolset = true;
    EXPECT_EQ(open(0, input, output).status, ViewInterestStatus::denied);
    peers[0].grant.capabilities = 0;
    EXPECT_EQ(open(0, request(4), output).status, ViewInterestStatus::denied);
    EXPECT_TRUE(std::holds_alternative<std::monostate>(output));
    EXPECT_EQ(authority.roots[0].pins, 0u);
    EXPECT_EQ(authority.roots[1].pins, 0u);
}
TEST_F(ViewSubscriptionsTest, CreatureInspectionUsesOnlyDirectAuthorizedMembership)
{
    ASSERT_TRUE(unregister_view_roots(authority, areas, error));
    std::array<ObjectHandle, 2> creatures;
    std::array<WorkspaceAreaSource, 2> sources;
    for (uint32_t i = 0; i < 2; ++i) {
        auto* area = kernel::objects().get<Area>(areas[i]);
        auto* creature = kernel::objects().load_file<Creature>(std::filesystem::path{ROLLNW_TEST_SOURCE_DIR} / "tests/test_data/user/development/nw_chicken.utc");
        ASSERT_NE(creature, nullptr);
        area->creatures.push_back(creature);
        creatures[i] = creature->handle();
        kernel::objects().components().find_spatial(creatures[i])->area = areas[i].id;
        sources[i] = {areas[i], i + 1, 1};
    }
    ASSERT_TRUE(register_view_roots(authority, sources, error)) << error;
    EXPECT_EQ(authority.roots[0].bindings.objects.size(), 2u);
    auto selected = request(1, ViewKind::inspections);
    selected.inspections = {{creatures[0]}};
    ViewSnapshot output;
    const auto accepted = open(0, selected, output);
    ASSERT_EQ(accepted.op, ViewInterestOp::accepted);
    const auto& views = std::get<InspectionViewSnapshot>(output).views;
    ASSERT_EQ(views.size(), 1u);
    EXPECT_EQ(views[0].selection.object, creatures[0]);
    EXPECT_FALSE(views[0].rows.empty());
    selected.inspections[0].object = creatures[1];
    EXPECT_EQ(open(1, selected, output).status, ViewInterestStatus::denied);
    EXPECT_EQ(authority.roots[1].pins, 0u);
}

TEST_F(ViewSubscriptionsTest, RequestOrderingBusyAndFailedCapturePreserveExistingInterests)
{
    ViewSnapshot output;
    const auto first = open(0, request(), output);
    ASSERT_EQ(first.op, ViewInterestOp::accepted);
    EXPECT_EQ(open(0, request(), output).status, ViewInterestStatus::stale);
    EXPECT_EQ(open(0, request(2), output).status, ViewInterestStatus::busy);
    received(0, first.key);
    EXPECT_EQ(control(0, first, ViewInterestOp::applied).op, ViewInterestOp::applied);
    auto* area = kernel::objects().get<Area>(areas[0]);
    area->tileset = nullptr;
    EXPECT_EQ(open(0, request(3), output).status, ViewInterestStatus::unavailable);
    EXPECT_EQ(peers[0].rows.size(), 1u);
    EXPECT_EQ(authority.roots[0].pins, 1u);
    EXPECT_EQ(std::get<AreaViewSnapshot>(output).view.area, areas[0]);
    area->tileset = &tileset;
    EXPECT_EQ(open(0, request(4), output).op, ViewInterestOp::accepted);
}
TEST_F(ViewSubscriptionsTest, WrongIdentityCannotApplyCloseOrReleaseAnotherInterest)
{
    ViewSnapshot output;
    const auto accepted = open(0, request(), output);
    received(0, accepted.key);
    for (int variation = 0; variation < 5; ++variation) {
        auto wrong = accepted;
        if (variation == 0) { ++wrong.key.context.sequence; }
        if (variation == 1) { --wrong.key.context.world; }
        if (variation == 2) { ++wrong.request; }
        if (variation == 3) { wrong.area = areas[1]; }
        if (variation == 4) { wrong.toolset = true; }
        EXPECT_NE(control(0, wrong, ViewInterestOp::applied).op, ViewInterestOp::applied);
        control(0, wrong, ViewInterestOp::close);
        EXPECT_EQ(authority.roots[0].pins, 1u);
    }
    EXPECT_EQ(control(1, accepted, ViewInterestOp::applied).status, ViewInterestStatus::stale);
    EXPECT_EQ(control(0, accepted, ViewInterestOp::applied).op, ViewInterestOp::applied);
}
TEST_F(ViewSubscriptionsTest, SequenceAdvanceResyncsReceivingInstallingAndLiveInterests)
{
    ViewSnapshot output;
    for (int phase = 0; phase < 3; ++phase) {
        const auto accepted = open(0, request(static_cast<uint64_t>(phase + 1)), output);
        ASSERT_EQ(accepted.op, ViewInterestOp::accepted);
        if (phase >= 1) { received(0, accepted.key); }
        if (phase == 2) { control(0, accepted, ViewInterestOp::applied); }
        ++authority.sequence;
        std::array<ViewInterestMessage, view_interest_limit> replies;
        ASSERT_TRUE(reconcile_view_subscriptions(authority, peers[0], replies, now));
        EXPECT_EQ(replies[0].op, ViewInterestOp::resync);
        EXPECT_TRUE(peers[0].rows.empty());
        EXPECT_EQ(authority.roots[0].pins, 0u);
        EXPECT_EQ(control(0, accepted, ViewInterestOp::applied).status, ViewInterestStatus::stale);
        const auto source = authority.roots[0].source;
        ASSERT_TRUE(unregister_view_roots(authority, std::span{&areas[0], 1}, error));
        ASSERT_TRUE(register_view_roots(authority, std::span{&source, 1}, error)) << error;
    }
}
TEST_F(ViewSubscriptionsTest, InstallLeaseDoesNotRenewOnDuplicatesAndLiveInterestDoesNotExpire)
{
    ViewSnapshot output;
    const auto accepted = open(0, request(), output);
    received(0, accepted.key);
    ++now;
    received(0, accepted.key);
    EXPECT_EQ(peers[0].rows[0].progress_ms, 10u);
    now = 10 + view_transfer_lease_ms;
    EXPECT_EQ(control(0, accepted, ViewInterestOp::applied).op, ViewInterestOp::resync);
    EXPECT_EQ(authority.roots[0].pins, 0u);
    const auto fresh = open(0, request(2), output);
    received(0, fresh.key);
    control(0, fresh, ViewInterestOp::applied);
    now += view_transfer_lease_ms * 2;
    std::array<ViewInterestMessage, view_interest_limit> replies;
    EXPECT_TRUE(reconcile_view_subscriptions(authority, peers[0], replies, now));
    EXPECT_EQ(replies[0].op, ViewInterestOp::none);
    EXPECT_EQ(authority.roots[0].pins, 1u);
}
TEST_F(ViewSubscriptionsTest, StaleNativeAndServiceIdentitiesRequireResnapshot)
{
    ViewSnapshot output;
    const auto accepted = open(0, request(), output);
    auto wrong = accepted.key;
    ++wrong.context.subscription;
    received(0, wrong);
    EXPECT_EQ(peers[0].rows[0].phase, ViewInterestPhase::receiving);
    ++authority.service_generation;
    std::array<ViewInterestMessage, view_interest_limit> replies;
    EXPECT_TRUE(reconcile_view_subscriptions(authority, peers[0], replies, now));
    EXPECT_EQ(replies[0].op, ViewInterestOp::resync);
    --authority.service_generation;
    auto* area = kernel::objects().get<Area>(areas[0]);
    const auto saved = area->handle();
    auto changed = saved;
    ++changed.version;
    area->set_handle(changed);
    EXPECT_EQ(open(0, request(2), output).status, ViewInterestStatus::stale);
    area->set_handle(saved);
}
TEST_F(ViewSubscriptionsTest, CapacityAndRegistrationFailuresAreAtomic)
{
    const std::array<WorkspaceAreaSource, 2> duplicate{{{areas[0], 3, 1}, {areas[1], 4, 1}}};
    EXPECT_FALSE(register_view_roots(authority, duplicate, error));
    EXPECT_EQ(authority.roots[0].source.document, 1u);
    EXPECT_EQ(authority.roots[1].source.document, 2u);
    auto grant = peers[0].grant;
    grant.areas.push_back(areas[0]);
    EXPECT_FALSE(validate_view_grant(authority, grant, error));
    ViewSnapshot output;
    ViewInterestMessage last;
    for (uint64_t i = 1; i <= view_interest_limit; ++i) {
        last = open(0, request(i), output);
        ASSERT_EQ(last.op, ViewInterestOp::accepted);
        received(0, last.key);
    }
    EXPECT_EQ(open(0, request(view_interest_limit + 1), output).status, ViewInterestStatus::busy);
    const auto request_row = request(100);
    EXPECT_FALSE(open_view_subscriptions(authority, peers, std::span{&request_row, 1}, {}, {}, now));
    EXPECT_FALSE(reconcile_view_subscriptions(authority, peers[0], {}, now));
    EXPECT_EQ(authority.roots[0].pins, view_interest_limit);
    control(0, last, ViewInterestOp::close);
    peers[0].next_subscription = uint64_t{INT64_MAX} + 1;
    EXPECT_EQ(open(0, request(101), output).status, ViewInterestStatus::busy);
}
} // namespace

TEST_F(ViewSubscriptionsTest, InspectionGrantScopesEntireSelectionAndSeparatesReceiptFromInstallation)
{
    peers[0].grant.capabilities = read_area_views;
    auto selected = request(1, ViewKind::inspections);
    selected.inspections = {{areas[0]}};
    ViewSnapshot output;
    EXPECT_EQ(open(0, selected, output).status, ViewInterestStatus::denied);
    peers[0].grant.capabilities = read_inspection_views;
    peers[1].grant.capabilities = read_inspection_views;
    selected.request = 2;
    selected.inspections.push_back({areas[1]});
    EXPECT_EQ(open(0, selected, output).status, ViewInterestStatus::denied);
    EXPECT_TRUE(std::holds_alternative<std::monostate>(output));
    EXPECT_EQ(authority.roots[0].pins, 0u);
    selected.inspections.pop_back();
    selected.request = 3;
    auto first = open(0, selected, output);
    ASSERT_EQ(first.op, ViewInterestOp::accepted);
    ASSERT_TRUE(std::holds_alternative<InspectionViewSnapshot>(output));
    const auto& view = std::get<InspectionViewSnapshot>(output);
    ASSERT_EQ(view.views.size(), 1u);
    EXPECT_EQ(view.views[0].selection, selected.inspections[0]);
    EXPECT_EQ(view.scope, areas[0]);
    EXPECT_EQ(view.context, first.key.context);
    EXPECT_TRUE(first.inspections.empty());
    EXPECT_EQ(control(0, first, ViewInterestOp::applied).status, ViewInterestStatus::busy);
    const auto second = open(1, selected, output);
    ASSERT_EQ(second.op, ViewInterestOp::accepted);
    EXPECT_EQ(authority.roots[0].pins, 2u);
    received(0, first.key);
    EXPECT_EQ(control(0, first, ViewInterestOp::applied).op, ViewInterestOp::applied);
    EXPECT_EQ(peers[1].rows[0].phase, ViewInterestPhase::receiving);
    EXPECT_EQ(control(0, first, ViewInterestOp::close).op, ViewInterestOp::closed);
    EXPECT_EQ(authority.roots[0].pins, 1u);
    ++authority.sequence;
    std::array<ViewInterestMessage, view_interest_limit> replies;
    ASSERT_TRUE(reconcile_view_subscriptions(authority, peers[1], replies, now));
    EXPECT_EQ(replies[0].op, ViewInterestOp::resync);
    EXPECT_EQ(authority.roots[0].pins, 0u);
}

TEST_F(ViewSubscriptionsTest, InspectionIncludesPlacedObjectsButNeverTheirInventoryAndDetectsNativeReplacement)
{
    const auto source = authority.roots[0].source;
    ASSERT_TRUE(unregister_view_roots(authority, std::span{&areas[0], 1}, error));
    auto* area = kernel::objects().get<Area>(areas[0]);
    auto* placed = kernel::objects().load_file<Item>("test_data/user/development/cloth028.uti");
    ASSERT_NE(placed, nullptr);
    auto* nested = kernel::objects().make<Item>();
    const auto placed_handle = placed->handle();
    const auto nested_handle = nested->handle();
    placed->name.add(LanguageID::english, "Visible bag");
    placed->inventory().items.push_back({false, 0, 0, nested_handle});
    area->items.push_back(placed);
    kernel::objects().components().get_or_create_spatial(placed_handle)->area = areas[0].id;
    ASSERT_TRUE(register_view_roots(authority, std::span{&source, 1}, error)) << error;
    peers[0].grant.capabilities = read_inspection_views;
    auto selected = request(1, ViewKind::inspections);
    selected.inspections = {{placed_handle}};
    ViewSnapshot output;
    const auto accepted = open(0, selected, output);
    ASSERT_EQ(accepted.op, ViewInterestOp::accepted);
    ASSERT_TRUE(std::holds_alternative<InspectionViewSnapshot>(output));
    const auto saved = std::get<InspectionViewSnapshot>(output);
    received(0, accepted.key);
    selected.request = 2;
    selected.inspections.push_back({nested_handle});
    EXPECT_EQ(open(0, selected, output).status, ViewInterestStatus::denied);
    EXPECT_EQ(std::get<InspectionViewSnapshot>(output), saved);
    EXPECT_EQ(authority.roots[0].pins, 1u);
    // Full native identity matters even if the slot/version still resolves.
    auto changed = placed_handle;
    changed.type = ObjectType::waypoint;
    placed->set_handle(changed);
    std::array<ViewInterestMessage, view_interest_limit> replies;
    ASSERT_TRUE(reconcile_view_subscriptions(authority, peers[0], replies, now));
    EXPECT_EQ(replies[0].op, ViewInterestOp::resync);
    EXPECT_EQ(authority.roots[0].pins, 0u);
    selected.request = 3;
    selected.inspections.pop_back();
    EXPECT_EQ(open(0, selected, output).status, ViewInterestStatus::stale);
    EXPECT_EQ(std::get<InspectionViewSnapshot>(output), saved);
    placed->set_handle(placed_handle);
    area->items.clear();
    kernel::objects().destroy(placed_handle);
}

TEST_F(ViewSubscriptionsTest, ListsRequireGrantedOwnersExactSequenceAndIndependentReceipt)
{
    const auto source = authority.roots[0].source;
    ASSERT_TRUE(unregister_view_roots(authority, std::span{&areas[0], 1}, error));
    auto* area = kernel::objects().get<Area>(areas[0]);
    ASSERT_NE(area, nullptr);
    auto* store = kernel::objects().make<Store>();
    area->stores.push_back(store);
    kernel::objects().components().get_or_create_spatial(store->handle())->area = areas[0].id;
    auto* member = kernel::objects().make<Item>();
    member->name.add(LanguageID::english, "Stock");
    store->inventory().miscellaneous.items.push_back({false, 0, 0, member->handle()});
    ASSERT_TRUE(register_view_roots(authority, std::span{&source, 1}, error)) << error;
    auto input = request(1, ViewKind::lists);
    input.source_sequence = authority.sequence;
    input.lists = {{.owner = store->handle()}};
    ViewSnapshot output;
    EXPECT_EQ(open(0, input, output).status, ViewInterestStatus::denied);
    peers[0].grant.capabilities = read_list_views | read_inspection_views;
    peers[1].grant.capabilities = read_list_views;
    EXPECT_TRUE(validate_view_grant(authority, peers[0].grant, error));
    input.request = 2;
    input.area = areas[1];
    EXPECT_EQ(open(0, input, output).status, ViewInterestStatus::denied);
    input.area = areas[0];
    input.request = 3;
    ++input.lists[0].owner.version;
    EXPECT_EQ(open(0, input, output).status, ViewInterestStatus::denied);
    input.lists[0].owner = store->handle();
    for (uint64_t sequence : {0u, 6u, 8u}) {
        ++input.request;
        input.source_sequence = sequence;
        EXPECT_EQ(open(0, input, output).status, ViewInterestStatus::stale);
        EXPECT_EQ(authority.roots[0].pins, 0u);
    }
    ++input.request;
    input.source_sequence = authority.sequence;
    input.lists[0].first = 2;
    EXPECT_EQ(open(0, input, output).status, ViewInterestStatus::unavailable);
    input.lists[0].first = 0;
    ++input.request;
    const auto first = open(0, input, output);
    ASSERT_EQ(first.op, ViewInterestOp::accepted);
    const auto saved = std::get<ListViewSnapshot>(output);
    ASSERT_EQ(saved.pages[0].rows.size(), 1u);
    EXPECT_EQ(saved.pages[0].rows[0].member, member->handle());
    EXPECT_EQ(saved.pages[0].selection, input.lists[0]);
    EXPECT_EQ(saved.context, first.key.context);
    EXPECT_EQ(first.source_sequence, 0u);
    EXPECT_TRUE(first.lists.empty());
    EXPECT_EQ(control(0, first, ViewInterestOp::applied).status, ViewInterestStatus::busy);
    input.lists[0].first = 1; // Empty-at-end page still captures total and owner.
    const auto second = open(1, input, output);
    ASSERT_EQ(second.op, ViewInterestOp::accepted);
    EXPECT_TRUE(std::get<ListViewSnapshot>(output).pages[0].rows.empty());
    EXPECT_EQ(authority.roots[0].pins, 2u);
    received(0, first.key);
    EXPECT_EQ(control(0, first, ViewInterestOp::applied).op, ViewInterestOp::applied);
    EXPECT_EQ(peers[1].rows[0].phase, ViewInterestPhase::receiving);
    auto inspect = request(input.request + 1, ViewKind::inspections);
    inspect.inspections = {{member->handle()}};
    EXPECT_EQ(open(0, inspect, output).status, ViewInterestStatus::denied);
    EXPECT_EQ(control(0, first, ViewInterestOp::close).op, ViewInterestOp::closed);
    ++authority.sequence;
    std::array<ViewInterestMessage, view_interest_limit> replies;
    ASSERT_TRUE(reconcile_view_subscriptions(authority, peers[1], replies, now));
    EXPECT_EQ(replies[0].op, ViewInterestOp::resync);
    EXPECT_EQ(authority.roots[0].pins, 0u);
    EXPECT_EQ(saved.pages[0].rows[0].cells[1], "Stock");
}

TEST_F(ViewSubscriptionsTest, ListsAtSequenceZeroDetectReplacedMembersAndOwners)
{
    ASSERT_TRUE(unregister_view_roots(authority, areas, error));
    authority.sequence = 0;
    auto* area = kernel::objects().get<Area>(areas[0]);
    ASSERT_NE(area, nullptr);
    auto* store = kernel::objects().make<Store>();
    area->stores.push_back(store);
    kernel::objects().components().get_or_create_spatial(store->handle())->area = areas[0].id;
    auto* member = kernel::objects().make<Item>();
    store->inventory().miscellaneous.items.push_back({false, 0, 0, member->handle()});
    const WorkspaceAreaSource source{areas[0], 1, 1};
    ASSERT_TRUE(register_view_roots(authority, std::span{&source, 1}, error));
    peers[0].grant.capabilities = read_list_views;
    auto input = request(1, ViewKind::lists);
    input.lists = {{.owner = store->handle()}};
    ViewSnapshot output;
    const auto accepted = open(0, input, output);
    ASSERT_EQ(accepted.op, ViewInterestOp::accepted);
    EXPECT_EQ(accepted.key.context.sequence, 0u);
    const auto saved = std::get<ListViewSnapshot>(output);
    const auto handle = member->handle();
    auto replaced = handle;
    replaced.type = ObjectType::waypoint;
    member->set_handle(replaced);
    received(0, accepted.key);
    EXPECT_EQ(control(0, accepted, ViewInterestOp::applied).op, ViewInterestOp::resync);
    EXPECT_EQ(authority.roots[0].pins, 0u);
    member->set_handle(handle);
    input.request = 2;
    const auto owner_handle = store->handle();
    replaced = owner_handle;
    replaced.type = ObjectType::creature;
    store->set_handle(replaced);
    EXPECT_EQ(open(0, input, output).status, ViewInterestStatus::stale);
    EXPECT_EQ(std::get<ListViewSnapshot>(output), saved);
    store->set_handle(owner_handle);
}

TEST_F(ViewSubscriptionsTest, InventoryPagesRequireDirectOwnerExactSequenceAndIndependentReceipt)
{
    const auto source = authority.roots[0].source;
    ASSERT_TRUE(unregister_view_roots(authority, std::span{&areas[0], 1}, error));
    auto& objects = kernel::objects();
    auto* area = objects.get<Area>(areas[0]);
    auto* placed = objects.load_file<Item>("test_data/user/development/cloth028.uti");
    ASSERT_NE(placed, nullptr);
    const auto owner = placed->handle();
    auto* member = objects.make<Item>();
    const auto member_handle = member->handle();
    ASSERT_TRUE(objects.components().set_item_layout(member_handle, 1, 1));
    placed->inventory().items.push_back({false, 0, 0, member_handle});
    area->items.push_back(placed);
    objects.components().get_or_create_spatial(owner)->area = areas[0].id;
    ASSERT_TRUE(register_view_roots(authority, std::span{&source, 1}, error)) << error;
    auto cleanup = scope_exit([&] { area->items.clear(); objects.destroy(owner); });
    auto input = request(1, ViewKind::inventory_pages);
    input.source_sequence = authority.sequence;
    input.inventory_pages = {{owner, 0}};
    ViewSnapshot output;
    EXPECT_EQ(open(0, input, output).status, ViewInterestStatus::denied);
    peers[0].grant.capabilities = peers[1].grant.capabilities = read_inventory_views;
    EXPECT_TRUE(validate_view_grant(authority, peers[0].grant, error)) << error;
    input.request = 2;
    input.inventory_pages = {{member_handle, 0}};
    EXPECT_EQ(open(0, input, output).status, ViewInterestStatus::denied);
    input.request = 3;
    input.inventory_pages = {{owner, 0}};
    input.area = areas[1];
    EXPECT_EQ(open(0, input, output).status, ViewInterestStatus::denied);
    input.area = areas[0];
    for (uint64_t sequence : {0u, 6u, 8u}) {
        ++input.request;
        input.source_sequence = sequence;
        EXPECT_EQ(open(0, input, output).status, ViewInterestStatus::stale);
    }
    input.source_sequence = authority.sequence;
    ++input.request;
    input.inventory_pages[0].page = 1;
    EXPECT_EQ(open(0, input, output).status, ViewInterestStatus::unavailable);
    EXPECT_EQ(authority.roots[0].pins, 0u);
    input.inventory_pages[0].page = 0;
    ++input.request;
    const auto first = open(0, input, output);
    ASSERT_EQ(first.op, ViewInterestOp::accepted);
    ASSERT_TRUE(std::holds_alternative<InventoryPageSnapshot>(output));
    const auto saved = std::get<InventoryPageSnapshot>(output);
    ASSERT_EQ(saved.pages.size(), 1u);
    ASSERT_EQ(saved.pages[0].items.size(), 1u);
    EXPECT_EQ(saved.pages[0].items[0].item, member_handle);
    EXPECT_EQ(saved.pages[0].selection, input.inventory_pages[0]);
    EXPECT_EQ(saved.context, first.key.context);
    EXPECT_TRUE(first.inventory_pages.empty());
    EXPECT_EQ(control(0, first, ViewInterestOp::applied).status, ViewInterestStatus::busy);
    const auto second = open(1, input, output);
    ASSERT_EQ(second.op, ViewInterestOp::accepted);
    EXPECT_EQ(authority.roots[0].pins, 2u);
    received(0, first.key);
    EXPECT_EQ(control(0, first, ViewInterestOp::applied).op, ViewInterestOp::applied);
    EXPECT_EQ(peers[1].rows[0].phase, ViewInterestPhase::receiving);
    EXPECT_EQ(control(0, first, ViewInterestOp::close).op, ViewInterestOp::closed);
    EXPECT_EQ(authority.roots[0].pins, 1u);
    auto replaced = member_handle;
    replaced.type = ObjectType::waypoint;
    member->set_handle(replaced);
    std::array<ViewInterestMessage, view_interest_limit> replies;
    ASSERT_TRUE(reconcile_view_subscriptions(authority, peers[1], replies, now));
    EXPECT_EQ(replies[0].op, ViewInterestOp::resync);
    EXPECT_EQ(authority.roots[0].pins, 0u);
    member->set_handle(member_handle);
    EXPECT_EQ(saved.pages[0].items[0].item, member_handle);
}

class NestedInventoryFixture : public ViewSubscriptionsTest {
protected:
    std::vector<ObjectHandle> chain;
    bool store_root = false;
    void initialize_chain(bool store, size_t count = 4)
    {
        store_root = store;
        const auto source = authority.roots[0].source;
        ASSERT_TRUE(unregister_view_roots(authority, {&areas[0], 1}, error)) << error;
        auto& objects = kernel::objects();
        auto* area = objects.get<Area>(areas[0]);
        if (store) {
            auto* owner = objects.make<Store>();
            ASSERT_NE(owner, nullptr);
            chain.push_back(owner->handle());
            area->stores.push_back(owner);
        }
        for (size_t i = chain.size(); i < count; ++i) {
            auto* item = objects.make<Item>();
            ASSERT_NE(item, nullptr);
            item->name.add(LanguageID::english, "Nested item " + std::to_string(i));
            item->inventory() = Inventory{1, 10, 10, item};
            ASSERT_TRUE(objects.components().set_item_layout(item->handle(), 1, 1));
            chain.push_back(item->handle());
            if (i == 0) {
                objects.components().get_or_create_visual(item->handle());
                area->items.push_back(item);
            } else if (store && i == 1) {
                objects.get<Store>(chain[0])->inventory().miscellaneous.items.push_back({false, 0, 0, item->handle()});
            } else {
                objects.get<Item>(chain[i - 1])->inventory().items.push_back({false, 0, 0, item->handle()});
            }
        }
        objects.components().get_or_create_spatial(chain[0])->area = areas[0].id;
        objects.components().get_or_create_locals(chain.back())->set_int("value", 42);
        ASSERT_TRUE(register_view_roots(authority, {&source, 1}, error)) << error;
        for (auto& peer : peers) {
            peer.grant.capabilities = read_list_views | read_inventory_views | read_variable_views | read_inspection_views;
        }
    }
    ViewInterestMessage page(size_t peer, size_t depth)
    {
        auto result = request(peers[peer].last_request + 1, store_root && !depth ? ViewKind::lists : ViewKind::inventory_pages);
        result.source_sequence = authority.sequence;
        if (result.key.kind == ViewKind::lists) {
            result.lists = {{chain[depth]}};
        } else {
            result.inventory_pages = {{chain[depth], 0}};
        }
        return result;
    }
    void install(size_t peer, const ViewInterestMessage& accepted)
    {
        ASSERT_EQ(accepted.op, ViewInterestOp::accepted);
        received(peer, accepted.key);
        ASSERT_EQ(control(peer, accepted, ViewInterestOp::applied).op, ViewInterestOp::applied);
    }
    nlohmann::json source_json()
    {
        nlohmann::json result;
        const bool ok = store_root ? serialize(kernel::objects().get<Store>(chain[0]), result, SerializationProfile::instance)
                                   : serialize(kernel::objects().get<Item>(chain[0]), result, SerializationProfile::instance);
        EXPECT_TRUE(ok);
        return result;
    }
    std::string snapshot_bytes(const ViewSnapshot& snapshot)
    {
        ViewSendState encoded;
        EXPECT_TRUE(prepare_view_sends({&snapshot, 1}, {&encoded, 1}, now, error)) << error;
        return encoded.bytes;
    }
};

class NestedInventoryAdmission : public NestedInventoryFixture, public ::testing::WithParamInterface<bool> { };
TEST_P(NestedInventoryAdmission, EveryLevelRequiresSamePeerInstalledMembershipAndPreservesSource)
{
    ASSERT_NO_FATAL_FAILURE(initialize_chain(GetParam()));
    const auto before = source_json();
    const auto object_count = kernel::objects().object_count();
    ViewSnapshot output;
    EXPECT_EQ(open(0, page(0, 1), output).status, ViewInterestStatus::denied);
    for (size_t depth = 0; depth < chain.size() - 1; ++depth) {
        const auto accepted = open(0, page(0, depth), output);
        ASSERT_EQ(accepted.op, ViewInterestOp::accepted);
        EXPECT_EQ(peers[0].rows.back().inventory_members,
            (std::vector<ViewInventoryMember>{{chain[depth + 1], chain[depth]}}));
        const auto saved = snapshot_bytes(output);
        EXPECT_EQ(open(0, page(0, depth + 1), output).status, ViewInterestStatus::busy);
        EXPECT_EQ(snapshot_bytes(output), saved);
        received(0, accepted.key);
        EXPECT_EQ(open(0, page(0, depth + 1), output).status, ViewInterestStatus::denied);
        EXPECT_EQ(snapshot_bytes(output), saved);
        ASSERT_EQ(control(0, accepted, ViewInterestOp::applied).op, ViewInterestOp::applied);
        EXPECT_EQ(open(1, page(1, depth + 1), output).status, ViewInterestStatus::denied);
    }
    auto mixed = page(0, chain.size() - 1);
    mixed.inventory_pages.push_back({chain[1], 0}); // No single parent contains both unbound owners.
    const auto saved = snapshot_bytes(output);
    EXPECT_EQ(open(0, mixed, output).status, ViewInterestStatus::denied);
    EXPECT_EQ(snapshot_bytes(output), saved);
    auto variables = request(peers[0].last_request + 1, ViewKind::variables);
    variables.source_sequence = authority.sequence;
    variables.variables = {{chain.back()}};
    const auto accepted = open(0, variables, output);
    ASSERT_EQ(accepted.op, ViewInterestOp::accepted);
    ASSERT_NO_FATAL_FAILURE(install(0, accepted));
    EXPECT_EQ(std::get<VariableViewSnapshot>(output).pages[0].rows[0].value.integer, 42);
    auto direct = request(peers[0].last_request + 1, ViewKind::inspections);
    direct.inspections = {{chain.back()}};
    EXPECT_EQ(open(0, direct, output).status, ViewInterestStatus::denied);
    EXPECT_EQ(kernel::objects().object_count(), object_count);
    EXPECT_EQ(source_json(), before);
    peers[0].grant.capabilities &= ~read_variable_views;
    std::array<ViewInterestMessage, view_interest_limit> replies;
    ASSERT_TRUE(reconcile_view_subscriptions(authority, peers[0], replies, now));
    ASSERT_EQ(std::ranges::count(replies, ViewInterestOp::resync, &ViewInterestMessage::op), 1u);
    EXPECT_EQ(replies[0].key, accepted.key);
    EXPECT_EQ(replies[0].op, ViewInterestOp::resync);
    EXPECT_EQ(authority.roots[0].pins, chain.size() - 1);
}
INSTANTIATE_TEST_SUITE_P(GridAndStore, NestedInventoryAdmission, ::testing::Bool());

class NestedInventoryInvalidation : public NestedInventoryFixture, public ::testing::WithParamInterface<std::tuple<bool, int>> { };
TEST_P(NestedInventoryInvalidation, AncestorChangesInvalidateDescendantsAndReleaseTheirPins)
{
    const auto [store, mode] = GetParam();
    ASSERT_NO_FATAL_FAILURE(initialize_chain(store));
    std::array<ViewInterestMessage, 3> accepted;
    ViewSnapshot output;
    for (size_t depth = 0; depth < accepted.size(); ++depth) {
        accepted[depth] = open(0, page(0, depth), output);
        ASSERT_NO_FATAL_FAILURE(install(0, accepted[depth]));
    }
    auto* replaced = kernel::objects().get_object_base(chain[1]);
    const auto restore = scope_exit([&] { replaced->set_handle(chain[1]); });
    if (mode == 0) { EXPECT_EQ(control(0, accepted[0], ViewInterestOp::close).op, ViewInterestOp::closed); }
    if (mode == 1) { peers[0].grant.capabilities &= ~(store ? read_list_views : read_inventory_views); }
    if (mode == 2) { peers[0].grant.areas.clear(); }
    if (mode == 3) { ++authority.sequence; }
    if (mode == 4) {
        auto changed = chain[1];
        ++changed.version;
        replaced->set_handle(changed);
    }
    if (mode == 5) { EXPECT_EQ(control(0, accepted[1], ViewInterestOp::close).op, ViewInterestOp::closed); }
    std::array<ViewInterestMessage, view_interest_limit> replies;
    ASSERT_TRUE(reconcile_view_subscriptions(authority, peers[0], replies, now));
    const size_t expected = mode == 5 ? 1 : mode == 0 ? 2
                                                      : 3;
    EXPECT_EQ(std::ranges::count(replies, ViewInterestOp::resync, &ViewInterestMessage::op), expected);
    EXPECT_EQ(authority.roots[0].pins, mode == 5 ? 1u : 0u);
    EXPECT_EQ(peers[0].rows.size(), mode == 5 ? 1u : 0u);
    const auto saved = snapshot_bytes(output);
    EXPECT_NE(open(0, page(0, 2), output).op, ViewInterestOp::accepted);
    EXPECT_EQ(snapshot_bytes(output), saved);
}
INSTANTIATE_TEST_SUITE_P(GridAndStore, NestedInventoryInvalidation, ::testing::Combine(::testing::Bool(), ::testing::Range(0, 6)));

TEST_F(NestedInventoryFixture, DeepChainsStopAtTheExistingInterestBudgetAndCloseWithoutLeaking)
{
    ASSERT_NO_FATAL_FAILURE(initialize_chain(false, view_interest_limit + 1));
    ViewSnapshot output;
    ViewInterestMessage first;
    for (size_t depth = 0; depth < view_interest_limit; ++depth) {
        auto accepted = open(0, page(0, depth), output);
        ASSERT_NO_FATAL_FAILURE(install(0, accepted));
        if (!depth) { first = accepted; }
    }
    const auto saved = snapshot_bytes(output);
    EXPECT_EQ(open(0, page(0, view_interest_limit), output).status, ViewInterestStatus::busy);
    EXPECT_EQ(snapshot_bytes(output), saved);
    EXPECT_EQ(authority.roots[0].pins, view_interest_limit);
    EXPECT_EQ(control(0, first, ViewInterestOp::close).op, ViewInterestOp::closed);
    std::array<ViewInterestMessage, view_interest_limit> replies;
    ASSERT_TRUE(reconcile_view_subscriptions(authority, peers[0], replies, now));
    EXPECT_EQ(std::ranges::count(replies, ViewInterestOp::resync, &ViewInterestMessage::op), view_interest_limit - 1);
    EXPECT_TRUE(peers[0].rows.empty());
    EXPECT_EQ(authority.roots[0].pins, 0u);
}

TEST_F(NestedInventoryFixture, StoreMembershipIsLimitedToTheInstalledBatchAcrossPageBoundaries)
{
    ASSERT_NO_FATAL_FAILURE(initialize_chain(true));
    auto& objects = kernel::objects();
    auto& stock = objects.get<Store>(chain[0])->inventory().miscellaneous.items;
    ObjectHandle last;
    for (size_t i = 1; i <= object_list_page_limit; ++i) {
        auto* item = objects.make<Item>();
        ASSERT_NE(item, nullptr);
        item->inventory() = Inventory{1, 10, 10, item};
        last = item->handle();
        stock.push_back({false, 0, 0, last});
    }
    const auto before = source_json();
    ViewSnapshot output;
    const auto first = open(0, page(0, 0), output);
    ASSERT_NO_FATAL_FAILURE(install(0, first));
    ASSERT_EQ(peers[0].rows.back().inventory_members.size(), object_list_page_limit);
    auto child = page(0, 1);
    child.inventory_pages = {{last, 0}};
    EXPECT_EQ(open(0, child, output).status, ViewInterestStatus::denied);
    auto second_page = page(0, 0);
    second_page.lists[0].first = object_list_page_limit;
    const auto second = open(0, second_page, output);
    ASSERT_NO_FATAL_FAILURE(install(0, second));
    child.request = peers[0].last_request + 1;
    child.inventory_pages.push_back({chain[1], 0});
    EXPECT_EQ(open(0, child, output).status, ViewInterestStatus::denied);
    auto batch = page(0, 0);
    batch.lists.push_back(second_page.lists[0]);
    const auto both = open(0, batch, output);
    ASSERT_NO_FATAL_FAILURE(install(0, both));
    child.request = peers[0].last_request + 1;
    const auto allowed = open(0, child, output);
    ASSERT_EQ(allowed.op, ViewInterestOp::accepted);
    EXPECT_EQ(peers[0].rows.back().inventory_parent, both.key.context.subscription);
    EXPECT_EQ(std::get<InventoryPageSnapshot>(output).pages.size(), 2u);
    EXPECT_EQ(source_json(), before);
}

TEST_F(NestedInventoryFixture, MissingGridPublishesAbsenceWithoutMaterializingInventory)
{
    ASSERT_NO_FATAL_FAILURE(initialize_chain(true));
    auto& objects = kernel::objects();
    auto* owner = objects.make<Item>();
    ASSERT_NE(owner, nullptr);
    ASSERT_TRUE(objects.components().set_item_layout(owner->handle(), 1, 1));
    objects.get<Item>(chain.back())->inventory().items.push_back({false, 0, 0, owner->handle()});
    chain.push_back(owner->handle());
    const auto before = source_json();
    ViewSnapshot output;
    for (size_t depth = 0; depth < chain.size() - 1; ++depth) {
        const auto accepted = open(0, page(0, depth), output);
        ASSERT_NO_FATAL_FAILURE(install(0, accepted));
    }
    const auto saved = snapshot_bytes(output);
    auto invalid = page(0, chain.size() - 1);
    invalid.inventory_pages[0].page = 1;
    EXPECT_EQ(open(0, invalid, output).status, ViewInterestStatus::unavailable);
    EXPECT_EQ(snapshot_bytes(output), saved);
    EXPECT_EQ(authority.roots[0].pins, chain.size() - 1);
    const auto accepted = open(0, page(0, chain.size() - 1), output);
    ASSERT_NO_FATAL_FAILURE(install(0, accepted));
    EXPECT_EQ(std::get<InventoryPageSnapshot>(output).pages[0].page_count, 0);
    EXPECT_EQ(authority.roots[0].pins, chain.size());
    EXPECT_EQ(kernel::objects().components().find_inventory(*owner), nullptr);
    EXPECT_EQ(source_json(), before);
}

TEST_F(ViewSubscriptionsTest, SelectedIconsRequireSamePeerLivePageMembersAndCloseWithIt)
{
    const auto source = authority.roots[0].source;
    ASSERT_TRUE(unregister_view_roots(authority, std::span{&areas[0], 1}, error));
    auto& objects = kernel::objects();
    auto* area = objects.get<Area>(areas[0]);
    auto* placed = objects.load_file<Item>("test_data/user/development/cloth028.uti");
    auto* member = objects.load_file<Item>("test_data/user/development/cloth028.uti");
    ASSERT_NE(placed, nullptr);
    ASSERT_NE(member, nullptr);
    const auto owner = placed->handle();
    const auto nested = member->handle();
    ASSERT_TRUE(objects.components().set_item_layout(nested, 1, 1));
    ASSERT_TRUE(objects.components().add_item_icon_layer(nested, 1, {.resource = Resref{"biorgba"}}));
    placed->inventory().items.push_back({false, 0, 0, nested});
    area->items.push_back(placed);
    objects.components().get_or_create_spatial(owner)->area = areas[0].id;
    ASSERT_TRUE(register_view_roots(authority, std::span{&source, 1}, error)) << error;
    auto cleanup = scope_exit([&] { area->items.clear(); objects.destroy(owner); });
    const auto foreign = objects.make<Item>()->handle();
    auto cleanup_foreign = scope_exit([&] { objects.destroy(foreign); });
    for (auto& peer : peers) {
        peer.grant.capabilities = read_inventory_views | read_item_icons;
        ASSERT_TRUE(validate_view_grant(authority, peer.grant, error)) << error;
    }
    ViewSnapshot output;
    auto icons = request(1, ViewKind::item_icons);
    icons.source_sequence = authority.sequence;
    icons.icon_variant = 1;
    icons.icon_items = {nested};
    EXPECT_EQ(open(0, icons, output).status, ViewInterestStatus::denied);
    EXPECT_EQ(open(1, icons, output).status, ViewInterestStatus::denied);
    auto page = request(2, ViewKind::inventory_pages);
    page.source_sequence = authority.sequence;
    page.inventory_pages = {{owner, 0}};
    const auto accepted_page = open(0, page, output);
    ASSERT_EQ(accepted_page.op, ViewInterestOp::accepted);
    icons.request = 3;
    EXPECT_EQ(open(0, icons, output).status, ViewInterestStatus::busy);
    received(0, accepted_page.key);
    icons.request = 4;
    EXPECT_EQ(open(0, icons, output).status, ViewInterestStatus::denied);
    ASSERT_EQ(control(0, accepted_page, ViewInterestOp::applied).op, ViewInterestOp::applied);
    icons.request = 5;
    icons.icon_items = {owner}; // Page owner is observed, but not a cell/equipment member.
    EXPECT_EQ(open(0, icons, output).status, ViewInterestStatus::denied);
    icons.request = 6;
    icons.icon_items = {foreign};
    EXPECT_EQ(open(0, icons, output).status, ViewInterestStatus::denied);
    icons.request = 7;
    icons.icon_items = {nested};
    icons.area = areas[1];
    EXPECT_EQ(open(0, icons, output).status, ViewInterestStatus::denied);
    icons.area = areas[0];
    icons.request = 8;
    icons.source_sequence = authority.sequence + 1;
    EXPECT_EQ(open(0, icons, output).status, ViewInterestStatus::stale);
    icons.source_sequence = authority.sequence;
    icons.request = 9;
    const auto accepted_icons = open(0, icons, output);
    ASSERT_EQ(accepted_icons.op, ViewInterestOp::accepted);
    EXPECT_EQ(accepted_icons.icon_variant, 1u);
    ASSERT_TRUE(std::holds_alternative<ItemIconViewSnapshot>(output));
    const auto& snapshot = std::get<ItemIconViewSnapshot>(output);
    EXPECT_EQ(snapshot.scope, areas[0]);
    EXPECT_EQ(snapshot.icons.variant, 1u);
    ASSERT_EQ(snapshot.icons.items.size(), 1u);
    EXPECT_EQ(snapshot.icons.items[0].item, nested);
    ASSERT_FALSE(snapshot.icons.layers.empty());
    EXPECT_EQ(snapshot.icons.layers.back().resource, "biorgba");
    EXPECT_EQ(peers[0].rows.back().inventory_parent, accepted_page.key.context.subscription);
    auto wrong_variant = accepted_icons;
    wrong_variant.icon_variant = 0;
    EXPECT_EQ(control(0, wrong_variant, ViewInterestOp::applied).status, ViewInterestStatus::stale);
    EXPECT_EQ(control(0, accepted_icons, ViewInterestOp::applied).status, ViewInterestStatus::busy);
    received(0, accepted_icons.key);
    ASSERT_EQ(control(0, accepted_icons, ViewInterestOp::applied).op, ViewInterestOp::applied);
    EXPECT_EQ(authority.roots[0].pins, 2u);
    icons.request = 2;
    EXPECT_EQ(open(1, icons, output).status, ViewInterestStatus::denied);
    ASSERT_EQ(control(0, accepted_page, ViewInterestOp::close).op, ViewInterestOp::closed);
    std::array<ViewInterestMessage, view_interest_limit> replies;
    ASSERT_TRUE(reconcile_view_subscriptions(authority, peers[0], replies, now));
    EXPECT_EQ(replies[0].op, ViewInterestOp::resync);
    EXPECT_EQ(replies[0].key, accepted_icons.key);
    EXPECT_EQ(authority.roots[0].pins, 0u);

    page.request = 10;
    const auto replacement_page = open(0, page, output);
    ASSERT_EQ(replacement_page.op, ViewInterestOp::accepted);
    received(0, replacement_page.key);
    ASSERT_EQ(control(0, replacement_page, ViewInterestOp::applied).op, ViewInterestOp::applied);
    icons.request = 11;
    const auto revoked_icons = open(0, icons, output);
    ASSERT_EQ(revoked_icons.op, ViewInterestOp::accepted);
    received(0, revoked_icons.key);
    ASSERT_EQ(control(0, revoked_icons, ViewInterestOp::applied).op, ViewInterestOp::applied);
    peers[0].grant.capabilities &= ~read_item_icons;
    ASSERT_TRUE(reconcile_view_subscriptions(authority, peers[0], replies, now));
    EXPECT_EQ(replies[0].key, revoked_icons.key);
    EXPECT_EQ(authority.roots[0].pins, 1u);
    peers[0].grant.capabilities |= read_item_icons;
    icons.request = 12;
    const auto changed_icons = open(0, icons, output);
    ASSERT_EQ(changed_icons.op, ViewInterestOp::accepted);
    received(0, changed_icons.key);
    ASSERT_EQ(control(0, changed_icons, ViewInterestOp::applied).op, ViewInterestOp::applied);
    auto changed = nested;
    changed.type = ObjectType::waypoint;
    member->set_handle(changed);
    auto restore_member = scope_exit([&] { member->set_handle(nested); });
    ASSERT_TRUE(reconcile_view_subscriptions(authority, peers[0], replies, now));
    EXPECT_EQ(replies[0].key, replacement_page.key);
    EXPECT_EQ(replies[1].key, changed_icons.key);
    EXPECT_EQ(authority.roots[0].pins, 0u);
}

class NestedInformationSubscriptions : public ViewSubscriptionsTest, public ::testing::WithParamInterface<bool> { };
TEST_P(NestedInformationSubscriptions, RequiresSamePeerLiveInventoryPage)
{
    const std::string name = GetParam() ? "object_details" : "inventory_item";
    const uint8_t audience = GetParam() ? 2 : 1;
    const auto source = authority.roots[0].source;
    ASSERT_TRUE(unregister_view_roots(authority, std::span{&areas[0], 1}, error));
    auto& objects = kernel::objects();
    auto* area = objects.get<Area>(areas[0]);
    auto* placed = objects.load_file<Item>("test_data/user/development/cloth028.uti");
    auto* member = objects.load_file<Item>("test_data/user/development/cloth028.uti");
    ASSERT_NE(placed, nullptr);
    ASSERT_NE(member, nullptr);
    const auto owner = placed->handle();
    const auto nested = member->handle();
    ASSERT_TRUE(objects.components().set_item_layout(nested, 1, 1));
    placed->inventory().items.push_back({false, 0, 0, nested});
    area->items.push_back(placed);
    objects.components().get_or_create_spatial(owner)->area = areas[0].id;
    ASSERT_TRUE(register_view_roots(authority, std::span{&source, 1}, error)) << error;
    auto cleanup = scope_exit([&] { area->items.clear(); objects.destroy(owner); });
    const auto other = objects.make<Item>()->handle();
    auto cleanup_other = scope_exit([&] { objects.destroy(other); });

    std::vector<smalls::PropsetViewDefinition> declarations;
    ASSERT_TRUE(kernel::runtime().profile_replication_views(declarations, error)) << error;
    ASSERT_TRUE(register_view_information(authority, 1, declarations, error)) << error;
    for (auto& peer : peers) {
        peer.grant.capabilities = read_inventory_views | read_propset_views | read_information_views;
        peer.grant.propset_generation = 1;
        peer.grant.presentation_clients = 3;
        ASSERT_TRUE(validate_view_grant(authority, peer.grant, error)) << error;
    }
    ViewSnapshot output;
    std::array<ViewInterestMessage, 2> manifests;
    for (size_t i = 0; i < peers.size(); ++i) {
        manifests[i] = open(i, propset_admission_test::manifest(authority.world), output);
        ASSERT_EQ(manifests[i].op, ViewInterestOp::accepted);
        received(i, manifests[i].key);
        ASSERT_EQ(control(i, manifests[i], ViewInterestOp::applied).op, ViewInterestOp::applied);
    }
    auto information = request(2, ViewKind::inspections);
    information.inspections.clear();
    information.source_sequence = authority.sequence;
    information.propset_generation = 1;
    information.manifest_subscription = manifests[0].key.context.subscription;
    information.information = {{nested, name, audience, LanguageID::english}};
    EXPECT_EQ(open(0, information, output).status, ViewInterestStatus::denied);
    auto page = request(3, ViewKind::inventory_pages);
    page.source_sequence = authority.sequence;
    page.inventory_pages = {{owner, 0}};
    const auto accepted_page = open(0, page, output);
    ASSERT_EQ(accepted_page.op, ViewInterestOp::accepted);
    const auto saved_page = std::get<InventoryPageSnapshot>(output);
    information.request = 4;
    EXPECT_EQ(open(0, information, output).status, ViewInterestStatus::busy);
    EXPECT_EQ(std::get<InventoryPageSnapshot>(output), saved_page);
    received(0, accepted_page.key);
    information.request = 5;
    EXPECT_EQ(open(0, information, output).status, ViewInterestStatus::denied);
    ASSERT_EQ(control(0, accepted_page, ViewInterestOp::applied).op, ViewInterestOp::applied);
    information.request = 6;
    information.information.push_back({other, name, audience, LanguageID::english});
    EXPECT_EQ(open(0, information, output).status, ViewInterestStatus::denied);
    information.information.pop_back();
    information.request = 7;
    const auto summary = open(0, information, output);
    ASSERT_EQ(summary.op, ViewInterestOp::accepted);
    ASSERT_TRUE(std::holds_alternative<InspectionViewSnapshot>(output));
    const auto& view = std::get<InspectionViewSnapshot>(output);
    ASSERT_EQ(view.information.size(), 1u);
    EXPECT_EQ(view.information[0].selection.object, nested);
    ASSERT_FALSE(view.information[0].rows.empty());
    EXPECT_EQ(peers[0].rows.back().inventory_parent, accepted_page.key.context.subscription);
    auto foreign = information;
    foreign.request = 2;
    foreign.manifest_subscription = manifests[1].key.context.subscription;
    EXPECT_EQ(open(1, foreign, output).status, ViewInterestStatus::denied);
    received(0, summary.key);
    ASSERT_EQ(control(0, summary, ViewInterestOp::applied).op, ViewInterestOp::applied);
    ASSERT_EQ(control(0, accepted_page, ViewInterestOp::close).op, ViewInterestOp::closed);
    std::array<ViewInterestMessage, view_interest_limit> replies;
    ASSERT_TRUE(reconcile_view_subscriptions(authority, peers[0], replies, now));
    EXPECT_EQ(replies[0].op, ViewInterestOp::resync);
    EXPECT_EQ(replies[0].key, summary.key);
    EXPECT_EQ(authority.roots[0].pins, 0u);
    information.request = 8;
    information.information = {{owner, name, audience, LanguageID::english}};
    const auto direct = open(0, information, output);
    ASSERT_EQ(direct.op, ViewInterestOp::accepted); // Direct binding keeps its prior admission path.
    received(0, direct.key);
    ASSERT_EQ(control(0, direct, ViewInterestOp::applied).op, ViewInterestOp::applied);

    page.request = 9;
    const auto revoked_page = open(0, page, output);
    ASSERT_EQ(revoked_page.op, ViewInterestOp::accepted);
    received(0, revoked_page.key);
    ASSERT_EQ(control(0, revoked_page, ViewInterestOp::applied).op, ViewInterestOp::applied);
    information.request = 10;
    information.information = {{nested, name, audience, LanguageID::english}};
    const auto revoked_summary = open(0, information, output);
    ASSERT_EQ(revoked_summary.op, ViewInterestOp::accepted);
    received(0, revoked_summary.key);
    ASSERT_EQ(control(0, revoked_summary, ViewInterestOp::applied).op, ViewInterestOp::applied);
    peers[0].grant.capabilities &= ~read_inventory_views;
    ASSERT_TRUE(reconcile_view_subscriptions(authority, peers[0], replies, now));
    EXPECT_EQ(replies[0].key, revoked_page.key);
    EXPECT_EQ(replies[1].key, revoked_summary.key);
    EXPECT_EQ(authority.roots[0].pins, 1u); // The direct Item view remains live.

    peers[0].grant.capabilities |= read_inventory_views;
    page.request = 11;
    const auto replaced_page = open(0, page, output);
    ASSERT_EQ(replaced_page.op, ViewInterestOp::accepted);
    received(0, replaced_page.key);
    ASSERT_EQ(control(0, replaced_page, ViewInterestOp::applied).op, ViewInterestOp::applied);
    information.request = 12;
    const auto replaced_summary = open(0, information, output);
    ASSERT_EQ(replaced_summary.op, ViewInterestOp::accepted);
    received(0, replaced_summary.key);
    ASSERT_EQ(control(0, replaced_summary, ViewInterestOp::applied).op, ViewInterestOp::applied);
    auto changed = nested;
    changed.type = ObjectType::waypoint;
    member->set_handle(changed);
    auto restore_member = scope_exit([&] { member->set_handle(nested); });
    ASSERT_TRUE(reconcile_view_subscriptions(authority, peers[0], replies, now));
    EXPECT_EQ(replies[0].key, replaced_page.key);
    EXPECT_EQ(replies[1].key, replaced_summary.key);
    EXPECT_EQ(authority.roots[0].pins, 1u);
}

namespace {
class ViewModuleTest : public ViewSubscriptionsTest {
protected:
    ObjectHandle module;
    void SetUp() override
    {
        ViewSubscriptionsTest::SetUp();
        if (HasFatalFailure()) { return; }
        auto* root = kernel::objects().make<Module>();
        module = root->handle();
        root->name.add(LanguageID::english, "Server module");
        root->name.add(LanguageID::french, "Module français");
        root->start_year = 1372;
        root->entry_position = root->entry_orientation = glm::vec3{0};
        root->areas = Vector<Resref>{Resref{"not_loaded"}};
        ASSERT_TRUE(register_view_module(authority, module, error)) << error;
        for (auto& peer : peers) {
            peer.grant = {read_module_views, {}, module};
        }
    }
    void TearDown() override
    {
        release_view_subscriptions(authority, peers);
        EXPECT_TRUE(unregister_view_module(authority, error)) << error;
        kernel::objects().destroy(module);
        ViewSubscriptionsTest::TearDown();
    }
    ViewInterestMessage module_request(uint64_t id = 1, LanguageID language = LanguageID::english)
    {
        ViewInterestMessage value;
        value.op = ViewInterestOp::open;
        value.key = {ViewKind::module, {authority.world, 0, 0}};
        value.request = id;
        value.module = module;
        value.inspections = {{module, ObjectInspectionSurface::details, language}};
        return value;
    }
};
} // namespace

INSTANTIATE_TEST_SUITE_P(NestedInformation, NestedInformationSubscriptions, ::testing::Bool());

TEST_F(ViewModuleTest, TwoPeersInspectTheHostModuleWithoutGrantingOrLoadingDescendants)
{
    const auto count = kernel::objects().object_count();
    EXPECT_FALSE(register_view_module(authority, module, error));
    EXPECT_FALSE(register_view_module(authority, areas[0], error));
    auto foreign = peers[0].grant;
    ++foreign.module.version;
    EXPECT_FALSE(validate_view_grant(authority, foreign, error));
    ASSERT_TRUE(validate_view_grant(authority, peers[0].grant, error)) << error;
    peers[0].grant.module = ObjectHandle{};
    ViewSnapshot unchanged;
    EXPECT_EQ(open(0, module_request(), unchanged).status, ViewInterestStatus::denied);
    EXPECT_EQ(authority.module.pins, 0u);
    peers[0].grant.module = module;
    const std::array requests{module_request(2), module_request(1, LanguageID::french)};
    std::array<ViewSnapshot, 2> snapshots;
    std::array<ViewInterestMessage, 2> accepted;
    ASSERT_TRUE(open_view_subscriptions(authority, peers, requests, snapshots, accepted, now));
    EXPECT_EQ(authority.module.pins, 2u);
    EXPECT_FALSE(unregister_view_module(authority, error));
    for (size_t i = 0; i < peers.size(); ++i) {
        ASSERT_EQ(accepted[i].op, ViewInterestOp::accepted);
        EXPECT_EQ(accepted[i].module, module);
        EXPECT_EQ(accepted[i].area, ObjectHandle{});
        ASSERT_TRUE(std::holds_alternative<ModuleViewSnapshot>(snapshots[i]));
        const auto& value = std::get<ModuleViewSnapshot>(snapshots[i]);
        EXPECT_EQ(value.name, i == 0 ? "Server module" : "Module français");
        EXPECT_EQ(value.view.selection, requests[i].inspections[0]);
        EXPECT_FALSE(value.view.rows.empty());
        EXPECT_EQ(value.context.sequence, authority.sequence);
        EXPECT_EQ(control(i, accepted[i], ViewInterestOp::applied).status, ViewInterestStatus::busy);
        received(i, accepted[i].key);
        EXPECT_EQ(control(i, accepted[i], ViewInterestOp::applied).op, ViewInterestOp::applied);
    }
    EXPECT_EQ(open(0, request(3), unchanged).status, ViewInterestStatus::denied);
    EXPECT_EQ(kernel::objects().object_count(), count);
    const auto* module_obj = kernel::objects().get<Module>(module);
    ASSERT_NE(module_obj, nullptr);
    EXPECT_TRUE(module_obj->areas.is<Vector<Resref>>());
    EXPECT_EQ(authority.roots[0].pins, 0u);
    for (size_t i = 0; i < peers.size(); ++i) {
        EXPECT_EQ(control(i, accepted[i], ViewInterestOp::close).op, ViewInterestOp::closed);
        EXPECT_EQ(authority.module.pins, 1u - i);
        EXPECT_NE(kernel::objects().get<Module>(module), nullptr);
    }
    EXPECT_TRUE(unregister_view_module(authority, error));
    EXPECT_EQ(kernel::objects().object_count(), count);
}

TEST_F(ViewModuleTest, FailedCaptureAndWrongIdentityPreserveInstalledRowsAndHostLifetime)
{
    ViewSnapshot snapshot;
    const auto accepted = open(0, module_request(), snapshot);
    ASSERT_EQ(accepted.op, ViewInterestOp::accepted);
    received(0, accepted.key);
    ASSERT_EQ(control(0, accepted, ViewInterestOp::applied).op, ViewInterestOp::applied);
    const auto saved = std::get<ModuleViewSnapshot>(snapshot);
    auto wrong = accepted;
    ++wrong.module.version;
    EXPECT_EQ(control(0, wrong, ViewInterestOp::close).status, ViewInterestStatus::stale);
    EXPECT_EQ(authority.module.pins, 1u);
    kernel::objects().get<Module>(module)->name.add(LanguageID::english, std::string(16385, 'x'));
    EXPECT_EQ(open(0, module_request(2), snapshot).status, ViewInterestStatus::unavailable);
    EXPECT_EQ(std::get<ModuleViewSnapshot>(snapshot), saved);
    EXPECT_EQ(authority.module.pins, 1u);
    EXPECT_EQ(peers[0].rows.size(), 1u);
    EXPECT_EQ(open(1, module_request(1, LanguageID::french), snapshot).op, ViewInterestOp::accepted);
    release_view_subscriptions(authority, peers);
    EXPECT_EQ(authority.module.pins, 0u);
    EXPECT_NE(kernel::objects().get<Module>(module), nullptr);
}

TEST_F(ViewModuleTest, SequenceChangesResyncEveryPhaseAndRequireFreshRegistration)
{
    ViewSnapshot snapshot;
    for (int phase = 0; phase < 3; ++phase) {
        const auto accepted = open(0, module_request(static_cast<uint64_t>(phase * 2 + 1)), snapshot);
        ASSERT_EQ(accepted.op, ViewInterestOp::accepted);
        if (phase >= 1) { received(0, accepted.key); }
        if (phase == 2) { ASSERT_EQ(control(0, accepted, ViewInterestOp::applied).op, ViewInterestOp::applied); }
        ++authority.sequence;
        std::array<ViewInterestMessage, view_interest_limit> replies;
        ASSERT_TRUE(reconcile_view_subscriptions(authority, peers[0], replies, now));
        EXPECT_EQ(replies[0].op, ViewInterestOp::resync);
        EXPECT_EQ(replies[0].module, module);
        EXPECT_EQ(authority.module.pins, 0u);
        EXPECT_FALSE(validate_view_grant(authority, peers[0].grant, error));
        EXPECT_EQ(open(0, module_request(static_cast<uint64_t>(phase * 2 + 2)), snapshot).status, ViewInterestStatus::stale);
        ASSERT_TRUE(unregister_view_module(authority, error));
        ASSERT_TRUE(register_view_module(authority, module, error)) << error;
    }
    kernel::objects().destroy(module);
    EXPECT_EQ(open(0, module_request(7), snapshot).status, ViewInterestStatus::stale);
}

TEST_F(ViewModuleTest, CustomTlkTitleAndDetailsUseTheSameAuthoredString)
{
    auto& strings = kernel::strings();
    ASSERT_TRUE(strings.load_custom_tlk(nw::test::dedicated_dialog_tlk().value()));
    auto cleanup = scope_exit([&] { strings.unload_custom_tlk(); });
    kernel::objects().get<Module>(module)->name.set_strref(0x01001000);
    ViewSnapshot snapshot;
    for (size_t i = 0; i < peers.size(); ++i) {
        const auto language = i ? LanguageID::german : LanguageID::french;
        ASSERT_EQ(open(i, module_request(1, language), snapshot).op, ViewInterestOp::accepted);
        const auto& value = std::get<ModuleViewSnapshot>(snapshot);
        EXPECT_EQ(value.name, i ? "Stay here and don't move until I return." : "Module français");
        const auto row = std::ranges::find(value.view.rows, "Name", &ObjectInspectionRow::label);
        ASSERT_NE(row, value.view.rows.end());
        EXPECT_EQ(row->value, value.name);
    }
}

TEST_F(ViewModuleTest, VariablesPinModuleAndAreaScopesIndependentlyWithExactSequences)
{
    auto* native = kernel::objects().get<Module>(module);
    native->locals.set_int("dup", 7);
    native->locals.set_float("dup", 1.5f);
    native->locals.set_string("dup", "1.5");
    const auto count = kernel::objects().object_count();
    auto selected = module_request();
    selected.key.kind = ViewKind::variables;
    selected.inspections.clear();
    selected.source_sequence = authority.sequence;
    selected.variables = {{module, 1, 1}};
    std::array<ViewInterestMessage, 2> accepted;
    std::array<ViewSnapshot, 2> output;
    for (size_t i = 0; i < peers.size(); ++i) {
        peers[i].grant.capabilities = read_variable_views;
        EXPECT_TRUE(validate_view_grant(authority, peers[i].grant, error));
        accepted[i] = open(i, selected, output[i]);
        ASSERT_EQ(accepted[i].op, ViewInterestOp::accepted);
        const auto& view = std::get<VariableViewSnapshot>(output[i]);
        EXPECT_EQ(view.scope, module);
        ASSERT_EQ(view.pages[0].rows.size(), 1u);
        EXPECT_EQ(view.pages[0].rows[0].value.floating, 1.5f);
        EXPECT_EQ(view.pages[0].rows[0].present_types, 7);
        EXPECT_EQ(view.pages[0].total, 3u);
        EXPECT_EQ(control(i, accepted[i], ViewInterestOp::applied).status, ViewInterestStatus::busy);
        received(i, accepted[i].key);
    }
    EXPECT_EQ(authority.module.pins, 2u);
    EXPECT_EQ(authority.roots[0].pins, 0u);
    EXPECT_FALSE(unregister_view_module(authority, error));
    EXPECT_EQ(kernel::objects().object_count(), count);
    EXPECT_TRUE(native->areas.is<Vector<Resref>>());
    ASSERT_EQ(control(0, accepted[0], ViewInterestOp::applied).op, ViewInterestOp::applied);
    peers[0].grant.areas = {areas[0]};
    auto area_request = request(2, ViewKind::variables);
    area_request.source_sequence = authority.sequence;
    area_request.variables = {{areas[0]}};
    ViewSnapshot area_output;
    const auto area_accepted = open(0, area_request, area_output);
    ASSERT_EQ(area_accepted.op, ViewInterestOp::accepted);
    EXPECT_EQ(authority.roots[0].pins, 1u);
    EXPECT_EQ(authority.module.pins, 2u);
    EXPECT_EQ(control(0, area_accepted, ViewInterestOp::close).op, ViewInterestOp::closed);
    EXPECT_EQ(authority.roots[0].pins, 0u);
    ++authority.sequence;
    std::array<ViewInterestMessage, view_interest_limit> replies;
    for (auto& peer : peers) {
        ASSERT_TRUE(reconcile_view_subscriptions(authority, peer, replies, now));
        EXPECT_EQ(replies[0].op, ViewInterestOp::resync);
        EXPECT_TRUE(peer.rows.empty());
    }
    EXPECT_EQ(authority.module.pins, 0u);
}

TEST_F(ViewModuleTest, VariableAdmissionRejectsMissingGrantsStaleSequencesAndInvalidDataAtomically)
{
    auto selected = module_request();
    selected.key.kind = ViewKind::variables;
    selected.inspections.clear();
    selected.source_sequence = authority.sequence;
    selected.variables = {{module}};
    ViewSnapshot output;
    EXPECT_EQ(open(0, selected, output).status, ViewInterestStatus::denied);
    peers[0].grant.capabilities = read_variable_views;
    peers[0].grant.module = ObjectHandle{};
    ++selected.request;
    EXPECT_EQ(open(0, selected, output).status, ViewInterestStatus::denied);
    peers[0].grant.module = module;
    for (const auto sequence : {authority.sequence - 1, authority.sequence + 1}) {
        ++selected.request;
        selected.source_sequence = sequence;
        EXPECT_EQ(open(0, selected, output).status, ViewInterestStatus::stale);
    }
    selected.source_sequence = authority.sequence;
    ++selected.request;
    const auto accepted = open(0, selected, output);
    ASSERT_EQ(accepted.op, ViewInterestOp::accepted);
    const auto saved = std::get<VariableViewSnapshot>(output);
    EXPECT_EQ(control(0, accepted, ViewInterestOp::close).op, ViewInterestOp::closed);
    kernel::objects().get<Module>(module)->locals.set_string("oversized", std::string(scalar_variable_text_limit + 1, 'x'));
    ++selected.request;
    EXPECT_EQ(open(0, selected, output).status, ViewInterestStatus::unavailable);
    EXPECT_EQ(std::get<VariableViewSnapshot>(output), saved);
    EXPECT_EQ(authority.module.pins, 0u);
    EXPECT_TRUE(peers[0].rows.empty());
    selected.variables[0].owner = areas[0];
    ++selected.request;
    EXPECT_EQ(open(0, selected, output).status, ViewInterestStatus::invalid);
}

TEST_F(ViewSubscriptionsTest, VariablesCannotReadForeignOrNestedOwnersAndObserveFullNativeHandles)
{
    const auto source = authority.roots[0].source;
    ASSERT_TRUE(unregister_view_roots(authority, {&areas[0], 1}, error));
    auto* area = kernel::objects().get<Area>(areas[0]);
    ASSERT_NE(area, nullptr);
    auto* store = kernel::objects().make<Store>();
    const auto handle = store->handle();
    auto* nested = kernel::objects().make<Item>();
    const auto nested_handle = nested->handle();
    store->inventory().miscellaneous.items.push_back({false, 0, 0, nested_handle});
    area->stores.push_back(store);
    kernel::objects().components().get_or_create_spatial(handle)->area = areas[0].id;
    kernel::objects().components().get_or_create_locals(handle)->set_int("visible", 9);
    ASSERT_TRUE(register_view_roots(authority, {&source, 1}, error)) << error;
    auto cleanup = scope_exit([&] { area->stores.clear(); kernel::objects().destroy(handle); });
    peers[0].grant.capabilities = read_variable_views;
    auto selected = request(1, ViewKind::variables);
    selected.source_sequence = authority.sequence;
    selected.variables = {{handle}};
    ViewSnapshot output;
    const auto accepted = open(0, selected, output);
    ASSERT_EQ(accepted.op, ViewInterestOp::accepted);
    const auto saved = std::get<VariableViewSnapshot>(output);
    EXPECT_EQ(saved.pages[0].rows[0].value.integer, 9);
    received(0, accepted.key);
    for (const auto owner : {nested_handle, areas[1]}) {
        ++selected.request;
        selected.variables[0].owner = owner;
        EXPECT_EQ(open(0, selected, output).status, ViewInterestStatus::denied);
        EXPECT_EQ(std::get<VariableViewSnapshot>(output), saved);
    }
    auto changed = handle;
    changed.type = ObjectType::waypoint;
    store->set_handle(changed);
    std::array<ViewInterestMessage, view_interest_limit> replies;
    ASSERT_TRUE(reconcile_view_subscriptions(authority, peers[0], replies, now));
    EXPECT_EQ(replies[0].op, ViewInterestOp::resync);
    EXPECT_EQ(authority.roots[0].pins, 0u);
    ++selected.request;
    selected.variables[0].owner = handle;
    EXPECT_EQ(open(0, selected, output).status, ViewInterestStatus::stale);
    store->set_handle(handle);
}

namespace {
class PropsetSubscriptionsTest : public ViewSubscriptionsTest {
protected:
    void SetUp() override
    {
        ViewSubscriptionsTest::SetUp();
        ASSERT_TRUE(propset_admission_test::configure(authority, error)) << error;
        ASSERT_TRUE(propset_admission_test::populate(areas[0]));
        for (auto& peer : peers) {
            peer.grant = propset_admission_test::grant(authority, areas[0]);
            ASSERT_TRUE(validate_view_grant(authority, peer.grant, error)) << error;
        }
    }
    ViewInterestMessage install_manifest(size_t peer, ViewSnapshot& snapshot)
    {
        auto accepted = open(peer, propset_admission_test::manifest(authority.world), snapshot);
        EXPECT_EQ(accepted.op, ViewInterestOp::accepted);
        received(peer, accepted.key);
        EXPECT_EQ(control(peer, accepted, ViewInterestOp::applied).op, ViewInterestOp::applied);
        return accepted;
    }
};

TEST_F(PropsetSubscriptionsTest, ConnectionManifestNeedsNoNativeScopeAndBlocksValuesUntilInstalled)
{
    const auto objects = kernel::objects().object_count();
    ViewSnapshot output;
    auto parent = open(0, propset_admission_test::manifest(authority.world), output);
    ASSERT_EQ(parent.op, ViewInterestOp::accepted);
    EXPECT_EQ(parent.propset_generation, 1);
    EXPECT_EQ(parent.area, ObjectHandle{});
    EXPECT_EQ(authority.roots[0].pins, 0);
    EXPECT_EQ(kernel::objects().object_count(), objects);
    auto selected = propset_admission_test::baseline(parent, areas[0]);
    EXPECT_EQ(open(0, selected, output).status, ViewInterestStatus::busy);
    EXPECT_EQ(control(0, parent, ViewInterestOp::applied).status, ViewInterestStatus::busy);
    received(0, parent.key);
    ++selected.request;
    EXPECT_EQ(open(0, selected, output).status, ViewInterestStatus::busy);
    EXPECT_EQ(control(0, parent, ViewInterestOp::applied).op, ViewInterestOp::applied);
    ++selected.request;
    const auto accepted = open(0, selected, output);
    ASSERT_EQ(accepted.op, ViewInterestOp::accepted);
    EXPECT_EQ(std::get<PropsetBaselineView>(output).baseline.integers, (std::vector<int32_t>{17, 0, 1, 2}));
    EXPECT_EQ(authority.roots[0].pins, 1);
    EXPECT_EQ(control(0, accepted, ViewInterestOp::applied).status, ViewInterestStatus::busy);
    received(0, accepted.key);
    EXPECT_EQ(control(0, accepted, ViewInterestOp::applied).op, ViewInterestOp::applied);
    auto changed = accepted;
    ++changed.propset_generation;
    EXPECT_EQ(control(0, changed, ViewInterestOp::close).status, ViewInterestStatus::stale);
    EXPECT_EQ(authority.roots[0].pins, 1);
    EXPECT_EQ(control(0, accepted, ViewInterestOp::close).op, ViewInterestOp::closed);
    EXPECT_EQ(authority.roots[0].pins, 0);
    peers[1].grant.areas.clear();
    peers[1].grant.propset_fields.clear();
    EXPECT_TRUE(validate_view_grant(authority, peers[1].grant, error)) << error;
    EXPECT_EQ(open(1, propset_admission_test::manifest(authority.world), output).op, ViewInterestOp::accepted);
}

TEST_F(PropsetSubscriptionsTest, DeniedFieldsForeignOwnersAndStaleMetadataPreserveSnapshots)
{
    ViewSnapshot output;
    const auto parent = install_manifest(0, output);
    const auto before = std::get<PropsetManifestView>(output);
    for (int mode = 0; mode < 7; ++mode) {
        auto selected = propset_admission_test::baseline(parent, areas[0], mode + 2);
        auto status = ViewInterestStatus::denied;
        switch (mode) {
        case 0:
            selected.propset_fields[0].target.field = 3;
            break;
        case 1:
            selected.propset_fields[0].target.owner = areas[1];
            break;
        case 2:
            ++selected.propset_fields[0].target.owner.version;
            break;
        case 3:
            ++selected.propset_generation;
            status = ViewInterestStatus::stale;
            break;
        case 4:
            ++selected.source_sequence;
            status = ViewInterestStatus::stale;
            break;
        case 5:
            ++selected.manifest_subscription;
            status = ViewInterestStatus::stale;
            break;
        case 6:
            selected.propset_fields[1].first = 100;
            status = ViewInterestStatus::unavailable;
            break;
        }
        EXPECT_EQ(open(0, selected, output).status, status) << mode;
        ASSERT_TRUE(std::holds_alternative<PropsetManifestView>(output));
        EXPECT_EQ(std::get<PropsetManifestView>(output), before);
        EXPECT_EQ(authority.roots[0].pins, 0);
    }
    // Even a mistakenly trusted field row cannot bypass native area membership.
    peers[0].grant.propset_fields = {{areas[1], 1, 1}};
    EXPECT_FALSE(validate_view_grant(authority, peers[0].grant, error));
    auto foreign = propset_admission_test::baseline(parent, areas[0], 10);
    foreign.propset_fields = {{{areas[1], 1, 1}, 0, 1}};
    EXPECT_EQ(open(0, foreign, output).status, ViewInterestStatus::denied);
}

TEST_F(PropsetSubscriptionsTest, ParentCloseAndFieldRevocationReleaseOnlyAffectedPeerPins)
{
    std::array<ViewInterestMessage, 2> parents;
    std::array<ViewSnapshot, 2> output;
    for (size_t i = 0; i < 2; ++i) {
        parents[i] = install_manifest(i, output[i]);
        const auto accepted = open(i, propset_admission_test::baseline(parents[i], areas[0]), output[i]);
        ASSERT_EQ(accepted.op, ViewInterestOp::accepted);
        received(i, accepted.key);
        EXPECT_EQ(control(i, accepted, ViewInterestOp::applied).op, ViewInterestOp::applied);
    }
    EXPECT_EQ(authority.roots[0].pins, 2);
    EXPECT_EQ(control(0, parents[0], ViewInterestOp::close).op, ViewInterestOp::closed);
    std::array<ViewInterestMessage, view_interest_limit> replies;
    ASSERT_TRUE(reconcile_view_subscriptions(authority, peers[0], replies, now));
    EXPECT_EQ(replies[0].op, ViewInterestOp::resync);
    EXPECT_EQ(replies[0].key.kind, ViewKind::propset_baseline);
    EXPECT_TRUE(peers[0].rows.empty());
    EXPECT_EQ(authority.roots[0].pins, 1);
    peers[1].grant.propset_fields.clear();
    ASSERT_TRUE(reconcile_view_subscriptions(authority, peers[1], replies, now));
    EXPECT_EQ(replies[0].key.kind, ViewKind::propset_baseline);
    EXPECT_EQ(authority.roots[0].pins, 0);
    ASSERT_EQ(peers[1].rows.size(), 1);
    EXPECT_EQ(peers[1].rows[0].accepted.key.kind, ViewKind::propset_manifest);
}

TEST_F(PropsetSubscriptionsTest, PublishedSequenceKeepsManifestButInvalidatesValues)
{
    ViewSnapshot output;
    const auto parent = install_manifest(0, output);
    ASSERT_EQ(open(0, propset_admission_test::baseline(parent, areas[0]), output).op, ViewInterestOp::accepted);
    ++authority.sequence;
    std::array<ViewInterestMessage, view_interest_limit> replies;
    ASSERT_TRUE(reconcile_view_subscriptions(authority, peers[0], replies, now));
    EXPECT_EQ(replies[0].op, ViewInterestOp::resync);
    EXPECT_EQ(replies[0].key.kind, ViewKind::propset_baseline);
    ASSERT_EQ(peers[0].rows.size(), 1);
    EXPECT_EQ(peers[0].rows[0].accepted.key, parent.key);
    EXPECT_EQ(authority.roots[0].pins, 0);
    EXPECT_FALSE(register_view_propsets(authority, 1, {}, error));
    ASSERT_TRUE(propset_admission_test::configure(authority, error, 2)) << error;
    ASSERT_TRUE(reconcile_view_subscriptions(authority, peers[0], replies, now));
    EXPECT_EQ(replies[0].key.kind, ViewKind::propset_manifest);
    EXPECT_TRUE(peers[0].rows.empty());
    EXPECT_EQ(open(0, propset_admission_test::manifest(authority.world, 3), output).status, ViewInterestStatus::stale);
}

TEST_F(PropsetSubscriptionsTest, PoolReplacementInvalidatesManifestWithoutReadingNativeValues)
{
    ViewSnapshot output;
    install_manifest(0, output);
    auto& rt = kernel::runtime();
    auto original = std::move(rt.propsets_);
    auto restore = scope_exit([&] { rt.propsets_ = std::move(original); });
    rt.propsets_ = std::make_unique<smalls::PropsetPoolManager>();
    std::array<ViewInterestMessage, view_interest_limit> replies;
    ASSERT_TRUE(reconcile_view_subscriptions(authority, peers[0], replies, now));
    EXPECT_EQ(replies[0].op, ViewInterestOp::resync);
    EXPECT_TRUE(peers[0].rows.empty());
    EXPECT_FALSE(validate_view_grant(authority, peers[0].grant, error));
}

TEST_F(PropsetSubscriptionsTest, CapabilityLossAndManifestLeaseReleaseConnectionMetadata)
{
    ViewSnapshot output;
    auto parent = open(0, propset_admission_test::manifest(authority.world), output);
    ASSERT_EQ(parent.op, ViewInterestOp::accepted);
    std::array<ViewInterestMessage, view_interest_limit> replies;
    ASSERT_TRUE(reconcile_view_subscriptions(authority, peers[0], replies, now + view_transfer_lease_ms));
    EXPECT_TRUE(peers[0].rows.empty());
    EXPECT_EQ(replies[0].op, ViewInterestOp::resync);
    parent = open(0, propset_admission_test::manifest(authority.world, 2), output);
    received(0, parent.key);
    EXPECT_EQ(control(0, parent, ViewInterestOp::applied).op, ViewInterestOp::applied);
    peers[0].grant.capabilities = 0;
    ASSERT_TRUE(reconcile_view_subscriptions(authority, peers[0], replies, now));
    EXPECT_TRUE(peers[0].rows.empty());
    EXPECT_EQ(authority.roots[0].pins, 0);
}
} // namespace

TEST_F(PropsetSubscriptionsTest, TrustedFieldGrantsRejectMalformedAndUnscopedRows)
{
    const auto valid = peers[0].grant;
    for (int mode = 0; mode < 7; ++mode) {
        auto bad = valid;
        switch (mode) {
        case 0:
            bad.capabilities = 0;
            break;
        case 1:
            ++bad.propset_generation;
            break;
        case 2:
            bad.propset_fields.at(0).field = 0;
            break;
        case 3:
            bad.propset_fields.push_back(bad.propset_fields.back());
            break;
        case 4:
            std::swap(bad.propset_fields.at(0), bad.propset_fields.at(1));
            break;
        case 5:
            bad.propset_fields.at(0).owner = areas[1];
            break;
        case 6: {
            const auto field = bad.propset_fields[0];
            bad.propset_fields.assign(propset_grants_limit + 1, field);
            break;
        }
        }
        EXPECT_FALSE(validate_view_grant(authority, bad, error)) << mode;
        EXPECT_FALSE(error.empty());
    }
    EXPECT_TRUE(validate_view_grant(authority, valid, error)) << error;
}

TEST_F(PropsetSubscriptionsTest, FullOwnerHandlesAndServiceReplacementInvalidateWithoutLeakingPins)
{
    ViewSnapshot output;
    const auto parent = install_manifest(0, output);
    ASSERT_EQ(open(0, propset_admission_test::baseline(parent, areas[0]), output).op, ViewInterestOp::accepted);
    auto* area = kernel::objects().get<Area>(areas[0]);
    ASSERT_NE(area, nullptr);
    auto changed = areas[0];
    ++changed.version;
    area->set_handle(changed);
    auto restore = scope_exit([&] { area->set_handle(areas[0]); });
    std::array<ViewInterestMessage, view_interest_limit> replies;
    ASSERT_TRUE(reconcile_view_subscriptions(authority, peers[0], replies, now));
    EXPECT_EQ(replies[0].key.kind, ViewKind::propset_baseline);
    EXPECT_EQ(authority.roots[0].pins, 0);
    ASSERT_EQ(peers[0].rows.size(), 1);
    ++authority.service_generation;
    ASSERT_TRUE(reconcile_view_subscriptions(authority, peers[0], replies, now));
    EXPECT_EQ(replies[0].key.kind, ViewKind::propset_manifest);
    EXPECT_TRUE(peers[0].rows.empty());
}

TEST_F(PropsetSubscriptionsTest, NamedInformationRegistrationPublishesViewsAndInvalidatesOlderSubscriptions)
{
    ViewSnapshot output;
    const auto parent = install_manifest(0, output);
    const auto baseline = open(0, propset_admission_test::baseline(parent, areas[0]), output);
    ASSERT_EQ(baseline.op, ViewInterestOp::accepted);
    received(0, baseline.key);
    ASSERT_EQ(control(0, baseline, ViewInterestOp::applied).op, ViewInterestOp::applied);
    auto declarations = propset_admission_test::information();
    ASSERT_TRUE(register_view_information(authority, 2, declarations, error)) << error;
    const auto registered = authority.propset_bindings.manifest();
    ASSERT_EQ(registered.views.size(), 1);
    EXPECT_EQ(registered.views[0].name, "status");
    EXPECT_FALSE(register_view_information(authority, 2, {}, error));
    declarations[0].fields[0].field = "not_installed";
    EXPECT_FALSE(register_view_information(authority, 3, declarations, error));
    EXPECT_EQ(authority.propset_bindings.manifest(), registered);
    std::array<ViewInterestMessage, view_interest_limit> replies;
    ASSERT_TRUE(reconcile_view_subscriptions(authority, peers[0], replies, now));
    EXPECT_EQ(replies[0].op, ViewInterestOp::resync);
    EXPECT_EQ(replies[1].op, ViewInterestOp::resync);
    EXPECT_TRUE(peers[0].rows.empty());
    EXPECT_EQ(authority.roots[0].pins, 0);
    peers[0].grant = propset_admission_test::grant(authority, areas[0]);
    const auto replacement = open(0, propset_admission_test::manifest(authority.world, 3), output);
    ASSERT_EQ(replacement.op, ViewInterestOp::accepted);
    EXPECT_EQ(std::get<PropsetManifestView>(output).manifest, registered);
    received(0, replacement.key);
    ASSERT_EQ(control(0, replacement, ViewInterestOp::applied).op, ViewInterestOp::applied);
    auto stale = propset_admission_test::baseline(parent, areas[0], 4);
    EXPECT_EQ(open(0, stale, output).status, ViewInterestStatus::stale);
    PropsetViewSelection view{areas[0], 1, smalls::PropsetClient::game};
    PropsetCaptureRequest selected;
    ASSERT_TRUE(select_propset_views(registered, authority.sequence, {&view, 1}, selected, error)) << error;
    auto fresh = propset_admission_test::baseline(replacement, areas[0], 5);
    fresh.propset_fields = selected.fields;
    ASSERT_EQ(open(0, fresh, output).op, ViewInterestOp::accepted);
    EXPECT_EQ(std::get<PropsetBaselineView>(output).baseline.integers, (std::vector<int32_t>{17}));
}

TEST_F(ViewSubscriptionsTest, SelectedProfileInformationRegistersWithoutOpeningObjectsOrGrantingFields)
{
    const auto before = kernel::objects().object_count();
    std::vector<smalls::PropsetViewDefinition> declarations;
    ASSERT_TRUE(kernel::runtime().profile_replication_views(declarations, error)) << error;
    ASSERT_FALSE(declarations.empty());
    ASSERT_TRUE(register_view_information(authority, 1, declarations, error)) << error;
    EXPECT_EQ(kernel::objects().object_count(), before);
    EXPECT_TRUE(peers[0].grant.propset_fields.empty());
    EXPECT_TRUE(peers[0].rows.empty());
    peers[0].grant = {};
    peers[0].grant.capabilities = read_propset_views;
    peers[0].grant.propset_generation = 1;
    ViewSnapshot output;
    const auto accepted = open(0, propset_admission_test::manifest(authority.world), output);
    ASSERT_EQ(accepted.op, ViewInterestOp::accepted);
    const auto& metadata = std::get<PropsetManifestView>(output).manifest;
    ASSERT_EQ(metadata.views.size(), declarations.size());
    EXPECT_EQ(metadata.views[1].name, "creature_health");
    EXPECT_EQ(metadata.views[1].fields.size(), 4);
    EXPECT_EQ(kernel::objects().object_count(), before);
    EXPECT_EQ(authority.roots[0].pins, 0);
}

TEST_F(PropsetSubscriptionsTest, NamedAudiencePolicyRequiresNativeScopeAndRevokesSelectedFields)
{
    auto declarations = propset_admission_test::information();
    declarations[0].fields.push_back({"test.subscription_state.State", "secret", smalls::PropsetClient::game});
    ASSERT_TRUE(register_view_information(authority, 2, declarations, error)) << error;
    for (auto& peer : peers) {
        peer.grant = propset_admission_test::grant(authority, areas[0]);
        peer.grant.propset_fields.clear();
    }
    peers[0].grant.propset_clients = 1;
    peers[1].grant.propset_clients = 2;
    ASSERT_TRUE(validate_view_grant(authority, peers[0].grant, error)) << error;
    ASSERT_TRUE(validate_view_grant(authority, peers[1].grant, error)) << error;
    std::array<ViewSnapshot, 2> output;
    const std::array parents{install_manifest(0, output[0]), install_manifest(1, output[1])};
    for (size_t i = 0; i < 2; ++i) {
        auto denied = propset_admission_test::baseline(parents[i], areas[0], 2);
        denied.propset_fields = {{{areas[0], 1, i == 0 ? 2u : 3u}, 0, 1}};
        EXPECT_EQ(open(i, denied, output[i]).status, ViewInterestStatus::denied);
        for (const auto foreign : {areas[1], kernel::objects().make<Item>()->handle()}) {
            auto outside = propset_admission_test::baseline(parents[i], areas[0], ++denied.request);
            outside.propset_fields = {{{foreign, 1, 1}, 0, 1}};
            EXPECT_EQ(open(i, outside, output[i]).status, ViewInterestStatus::denied);
            if (foreign.type == ObjectType::item) { kernel::objects().destroy(foreign); }
        }
        const PropsetViewSelection view{areas[0], 1, i == 0 ? smalls::PropsetClient::game : smalls::PropsetClient::toolset};
        PropsetCaptureRequest selected;
        ASSERT_TRUE(select_propset_views(authority.propset_bindings.manifest(), authority.sequence, {&view, 1}, selected, error)) << error;
        auto request = propset_admission_test::baseline(parents[i], areas[0], 5);
        request.propset_fields = selected.fields;
        const auto accepted = open(i, request, output[i]);
        ASSERT_EQ(accepted.op, ViewInterestOp::accepted);
        EXPECT_EQ(std::get<PropsetBaselineView>(output[i]).baseline.integers,
            i == 0 ? (std::vector<int32_t>{17, 0}) : (std::vector<int32_t>{17, 0, 1, 2}));
        received(i, accepted.key);
        EXPECT_EQ(control(i, accepted, ViewInterestOp::applied).op, ViewInterestOp::applied);
        EXPECT_TRUE(peers[i].grant.propset_fields.empty()); // No per-owner field table was materialized.
    }
    std::array<ViewInterestMessage, view_interest_limit> replies;
    peers[1].grant.propset_clients = 1; // Shared charge remains permitted, toolset history does not.
    ASSERT_TRUE(reconcile_view_subscriptions(authority, peers[1], replies, now));
    EXPECT_EQ(replies[0].key.kind, ViewKind::propset_baseline);
    EXPECT_EQ(replies[0].op, ViewInterestOp::resync);
    EXPECT_EQ(authority.roots[0].pins, 1);
    EXPECT_EQ(peers[1].rows.size(), 1);
    EXPECT_EQ(peers[0].rows.size(), 2);
    peers[0].grant.propset_clients = 0;
    ASSERT_TRUE(reconcile_view_subscriptions(authority, peers[0], replies, now));
    EXPECT_EQ(replies[0].key.kind, ViewKind::propset_baseline);
    EXPECT_EQ(authority.roots[0].pins, 0);
}

TEST_F(PropsetSubscriptionsTest, AudienceGrantsRejectInvalidPolicyAndPreserveExactGrantMode)
{
    auto bad = peers[0].grant;
    bad.propset_clients = 1;
    EXPECT_FALSE(validate_view_grant(authority, bad, error)); // Field-only exports declare no audiences.
    ASSERT_TRUE(register_view_information(authority, 2, propset_admission_test::information(), error)) << error;
    peers[0].grant = propset_admission_test::grant(authority, areas[0]);
    bad = peers[0].grant;
    bad.propset_clients = 4;
    EXPECT_FALSE(validate_view_grant(authority, bad, error));
    bad = {};
    bad.propset_clients = 2;
    EXPECT_FALSE(validate_view_grant(authority, bad, error));
    peers[0].grant.propset_fields.resize(1);
    ViewSnapshot output;
    auto parent = install_manifest(0, output);
    auto selected = propset_admission_test::baseline(parent, areas[0], 2);
    EXPECT_EQ(open(0, selected, output).status, ViewInterestStatus::denied); // Naming views did not change exact-only default.
    selected.propset_fields.resize(1);
    ++selected.request;
    EXPECT_EQ(open(0, selected, output).op, ViewInterestOp::accepted);
}

TEST_F(PropsetSubscriptionsTest, NamedAudienceScopeNeverExtendsIntoPlacedObjectInventory)
{
    const auto source = authority.roots[0].source;
    ASSERT_TRUE(unregister_view_roots(authority, {&areas[0], 1}, error));
    auto* area = kernel::objects().get<Area>(areas[0]);
    auto* placed = kernel::objects().load_file<Item>("test_data/user/development/cloth028.uti");
    ASSERT_NE(placed, nullptr);
    auto* nested = kernel::objects().make<Item>();
    placed->inventory().items.push_back({false, 0, 0, nested->handle()});
    area->items.push_back(placed);
    kernel::objects().components().get_or_create_spatial(placed->handle())->area = areas[0].id;
    ASSERT_TRUE(register_view_roots(authority, {&source, 1}, error)) << error;
    ASSERT_TRUE(register_view_information(authority, 2, propset_admission_test::information(), error)) << error;
    ASSERT_TRUE(propset_admission_test::populate(placed->handle()));
    ASSERT_TRUE(propset_admission_test::populate(nested->handle()));
    peers[0].grant = propset_admission_test::grant(authority, areas[0]);
    peers[0].grant.propset_fields.clear();
    peers[0].grant.propset_clients = 2;
    ASSERT_TRUE(validate_view_grant(authority, peers[0].grant, error)) << error;
    ViewSnapshot output;
    const auto parent = install_manifest(0, output);
    auto selected = propset_admission_test::baseline(parent, areas[0], 2);
    selected.propset_fields = {{{nested->handle(), 1, 1}, 0, 1}};
    EXPECT_EQ(open(0, selected, output).status, ViewInterestStatus::denied);
    selected.propset_fields[0].target.owner = placed->handle();
    ++selected.request;
    ASSERT_EQ(open(0, selected, output).op, ViewInterestOp::accepted);
    EXPECT_EQ(std::get<PropsetBaselineView>(output).baseline.integers, (std::vector<int32_t>{17}));
}

TEST_F(PropsetSubscriptionsTest, RulesGenerationStampsCaptureAndInvalidatesReceivingAndLiveBaselines)
{
    ASSERT_TRUE(catalogue_admission_test::configure(authority, error, 7)) << error;
    std::array<ViewSnapshot, 2> snapshots;
    std::array<ViewInterestMessage, 2> parents, values;
    for (size_t i = 0; i < 2; ++i) {
        parents[i] = install_manifest(i, snapshots[i]);
        auto request = propset_admission_test::baseline(parents[i], areas[0]);
        request.catalogue_generation = i == 0 ? 7 : 0;
        values[i] = open(i, request, snapshots[i]);
        ASSERT_EQ(values[i].op, ViewInterestOp::accepted);
        EXPECT_EQ(values[i].catalogue_generation, 7u);
        const auto& baseline = std::get<PropsetBaselineView>(snapshots[i]).baseline;
        EXPECT_EQ(baseline.generation, 1u);
        EXPECT_EQ(baseline.catalogue_generation, 7u);
        EXPECT_EQ(baseline.integers, (std::vector<int32_t>{17, 0, 1, 2}));
    }
    received(0, values[0].key);
    EXPECT_EQ(control(0, values[0], ViewInterestOp::applied).op, ViewInterestOp::applied);
    ASSERT_TRUE(catalogue_admission_test::configure(authority, error, 8)) << error;
    for (size_t i = 0; i < 2; ++i) {
        std::array<ViewInterestMessage, view_interest_limit> updates;
        ASSERT_TRUE(reconcile_view_subscriptions(authority, peers[i], updates, now));
        EXPECT_EQ(updates[0].op, ViewInterestOp::resync);
        EXPECT_EQ(updates[0].key, values[i].key);
        EXPECT_EQ(updates[0].catalogue_generation, 7u);
        ASSERT_EQ(peers[i].rows.size(), 1u);
        EXPECT_EQ(peers[i].rows[0].accepted.key, parents[i].key);
        auto request = propset_admission_test::baseline(parents[i], areas[0], 3);
        request.catalogue_generation = 7;
        const auto old = std::get<PropsetBaselineView>(snapshots[i]).baseline;
        EXPECT_EQ(open(i, request, snapshots[i]).status, ViewInterestStatus::stale);
        EXPECT_EQ(std::get<PropsetBaselineView>(snapshots[i]).baseline, old);
        request.request = 4;
        request.catalogue_generation = 8;
        const auto renewed = open(i, request, snapshots[i]);
        EXPECT_EQ(renewed.op, ViewInterestOp::accepted);
        EXPECT_EQ(renewed.catalogue_generation, 8u);
        EXPECT_EQ(std::get<PropsetBaselineView>(snapshots[i]).baseline.catalogue_generation, 8u);
    }
    reset_rule_catalogues({&authority.rule_catalogues, 1});
    for (size_t i = 0; i < 2; ++i) {
        std::array<ViewInterestMessage, view_interest_limit> updates;
        ASSERT_TRUE(reconcile_view_subscriptions(authority, peers[i], updates, now));
        EXPECT_EQ(updates[0].op, ViewInterestOp::resync);
        EXPECT_EQ(updates[0].catalogue_generation, 8u);
        ASSERT_EQ(peers[i].rows.size(), 1u);
        auto request = propset_admission_test::baseline(parents[i], areas[0], 5);
        request.catalogue_generation = 8;
        EXPECT_EQ(open(i, request, snapshots[i]).status, ViewInterestStatus::stale);
        request.request = 6;
        request.catalogue_generation = 0;
        const auto unstamped = open(i, request, snapshots[i]);
        EXPECT_EQ(unstamped.op, ViewInterestOp::accepted);
        EXPECT_EQ(unstamped.catalogue_generation, 0u);
        EXPECT_EQ(std::get<PropsetBaselineView>(snapshots[i]).baseline.catalogue_generation, 0u);
    }
}
