#include "server_rule_catalogue_admission_fixtures.hpp"

#include <gtest/gtest.h>
#include <nw/objects/ObjectManager.hpp>

namespace {
using namespace nw::server;
namespace fixture = catalogue_admission_test;
class RuleCatalogueSubscriptions : public ::testing::Test {
protected:
    ViewAuthority authority;
    std::array<ViewSubscriptions, 2> peers;
    std::string error;
    uint64_t now = 10;
    void SetUp() override
    {
        authority.world = 456;
        authority.sequence = 7;
        authority.service_generation = nw::kernel::services().generation();
        ASSERT_TRUE(fixture::configure(authority, error)) << error;
        peers[0].grant = fixture::grant(authority);
        peers[1].grant = fixture::grant(authority, 1);
    }
    void TearDown() override { release_view_subscriptions(authority, peers); }
    ViewInterestMessage open(size_t peer, const ViewInterestMessage& input, ViewSnapshot& output)
    {
        ViewInterestMessage reply;
        EXPECT_TRUE(open_view_subscriptions(authority, {&peers[peer], 1}, {&input, 1}, {&output, 1}, {&reply, 1}, now));
        return reply;
    }
    ViewInterestMessage control(size_t peer, ViewInterestMessage input, ViewInterestOp op)
    {
        input.op = op;
        ViewInterestMessage reply;
        EXPECT_TRUE(control_view_subscriptions(authority, {&peers[peer], 1}, {&input, 1}, {&reply, 1}, now));
        return reply;
    }
    void install(size_t peer, const ViewInterestMessage& accepted)
    {
        ASSERT_TRUE(receive_view_subscriptions(authority, {&peers[peer], 1}, {&accepted.key, 1}, now));
        ASSERT_EQ(control(peer, accepted, ViewInterestOp::applied).op, ViewInterestOp::applied);
    }
};

TEST_F(RuleCatalogueSubscriptions, IndependentPeersRequireInstalledMetadataAndExactGrantsWithoutObjects)
{
    const auto objects = nw::kernel::objects().object_count();
    const std::array requests{fixture::manifest(456), fixture::manifest(456)};
    std::array<ViewSnapshot, 2> snapshots;
    std::array<ViewInterestMessage, 2> parents;
    ASSERT_TRUE(open_view_subscriptions(authority, peers, requests, snapshots, parents, now));
    for (size_t i = 0; i < 2; ++i) {
        ASSERT_EQ(parents[i].op, ViewInterestOp::accepted);
        EXPECT_EQ(std::get<RuleCatalogueManifestView>(snapshots[i]).catalogues.size(), 3u);
        EXPECT_EQ(control(i, parents[i], ViewInterestOp::applied).status, ViewInterestStatus::busy);
        EXPECT_EQ(open(i, fixture::pages(parents[i]), snapshots[i]).status, ViewInterestStatus::busy);
    }
    install(0, parents[0]);
    EXPECT_EQ(open(1, fixture::pages(parents[1], 3), snapshots[1]).status, ViewInterestStatus::busy);
    install(1, parents[1]);
    auto pages = fixture::pages(parents[0], 4);
    pages.catalogue_pages = {{456, 1, 2, 2}, {456, 1, 1, 0}};
    const auto accepted = open(0, pages, snapshots[0]);
    ASSERT_EQ(accepted.op, ViewInterestOp::accepted);
    const auto& values = std::get<RuleCataloguePagesView>(snapshots[0]).pages;
    ASSERT_EQ(values.size(), 2u);
    EXPECT_EQ(values[0].integers.front(), 768);
    EXPECT_EQ(values[0].integers.size(), 44u);
    EXPECT_EQ(values[1].integers.front(), 0);
    EXPECT_EQ(open(1, pages, snapshots[1]).status, ViewInterestStatus::denied);
    pages.request = 5;
    pages.catalogue_pages = {{456, 1, 3, 1}};
    ASSERT_EQ(open(1, pages, snapshots[1]).op, ViewInterestOp::accepted);
    EXPECT_EQ(std::get<RuleCataloguePagesView>(snapshots[1]).pages[0].integers.front(), 384);
    EXPECT_EQ(authority.module.pins, 0u);
    EXPECT_EQ(nw::kernel::objects().object_count(), objects);
    for (const auto& root : authority.roots) {
        EXPECT_EQ(root.pins, 0u);
    }
}

TEST_F(RuleCatalogueSubscriptions, MalformedGrantsAndFailedRequestsPreservePublishedSnapshots)
{
    const auto valid = peers[0].grant;
    ASSERT_TRUE(validate_view_grant(authority, valid, error)) << error;
    for (int mode = 0; mode < 10; ++mode) {
        auto bad = valid;
        if (mode == 0) { bad.catalogue_generation = 2; }
        if (mode == 1) { bad.catalogue_client = 0; }
        if (mode == 2) { bad.catalogue_client = 3; }
        if (mode == 3) { bad.catalogues = {2, 1}; }
        if (mode == 4) { bad.catalogues = {1, 1}; }
        if (mode == 5) { bad.catalogues = {0}; }
        if (mode == 6) { bad.catalogues = {4}; }
        if (mode == 7) { bad.catalogues = {3}; }
        if (mode == 8) { bad.capabilities = 0; }
        if (mode == 9) { bad.catalogues.resize(17, 1); }
        EXPECT_FALSE(validate_view_grant(authority, bad, error)) << mode;
        EXPECT_NE(error.find("catalogue grant"), error.npos) << error;
    }
    ViewSnapshot snapshot;
    const auto parent = open(0, fixture::manifest(456), snapshot);
    ASSERT_EQ(parent.op, ViewInterestOp::accepted);
    install(0, parent);
    const auto previous = std::get<RuleCatalogueManifestView>(snapshot);
    auto request = fixture::pages(parent);
    for (int mode = 0; mode < 5; ++mode) {
        auto bad = request;
        bad.request = mode + 2;
        if (mode == 0) { bad.manifest_subscription = 99; }
        if (mode == 1) { bad.catalogue_pages[0].catalogue = 3; }
        if (mode == 2) { bad.catalogue_pages[0].page = 3; }
        if (mode == 3) { bad.catalogue_generation = bad.catalogue_pages[0].generation = 2; }
        if (mode == 4) { bad.key.context.world = bad.catalogue_pages[0].world = 457; }
        EXPECT_EQ(open(0, bad, snapshot).op, ViewInterestOp::rejected) << mode;
        EXPECT_EQ(std::get<RuleCatalogueManifestView>(snapshot), previous);
        EXPECT_EQ(peers[0].rows.size(), 1u);
    }
    request.request = 9;
    EXPECT_EQ(open(1, request, snapshot).status, ViewInterestStatus::stale); // Other peer never installed metadata.
}

TEST_F(RuleCatalogueSubscriptions, ObjectEditsPreserveRulesAndParentCloseInvalidatesOnlyItsPeer)
{
    std::array<ViewInterestMessage, 2> parents, pages;
    ViewSnapshot snapshot;
    for (size_t i = 0; i < 2; ++i) {
        parents[i] = open(i, fixture::manifest(456), snapshot);
        ASSERT_EQ(parents[i].op, ViewInterestOp::accepted);
        install(i, parents[i]);
        pages[i] = open(i, fixture::pages(parents[i]), snapshot);
        ASSERT_EQ(pages[i].op, ViewInterestOp::accepted);
        install(i, pages[i]);
    }
    ++authority.sequence;
    std::array<ViewInterestMessage, view_interest_limit> changes;
    ASSERT_TRUE(reconcile_view_subscriptions(authority, peers[0], changes, now));
    EXPECT_EQ(peers[0].rows.size(), 2u);
    auto wrong = pages[0];
    ++wrong.catalogue_generation;
    EXPECT_EQ(control(0, wrong, ViewInterestOp::close).status, ViewInterestStatus::stale);
    EXPECT_EQ(peers[0].rows.size(), 2u);
    EXPECT_EQ(control(0, parents[0], ViewInterestOp::close).op, ViewInterestOp::closed);
    ASSERT_TRUE(reconcile_view_subscriptions(authority, peers[0], changes, now));
    EXPECT_EQ(changes[0].op, ViewInterestOp::resync);
    EXPECT_EQ(changes[0].key, pages[0].key);
    EXPECT_TRUE(peers[0].rows.empty());
    ASSERT_TRUE(reconcile_view_subscriptions(authority, peers[1], changes, now));
    EXPECT_EQ(peers[1].rows.size(), 2u);
    EXPECT_EQ(control(1, pages[1], ViewInterestOp::close).op, ViewInterestOp::closed);
    EXPECT_EQ(open(1, fixture::pages(parents[1], 3), snapshot).op, ViewInterestOp::accepted);
}

TEST_F(RuleCatalogueSubscriptions, RevocationReplacementAndLeaseInvalidateEveryTransferPhase)
{
    const auto service = authority.service_generation;
    for (int phase = 0; phase < 3; ++phase) {
        for (int change = 0; change < 7; ++change) {
            authority.world = 456;
            authority.service_generation = service;
            peers = {};
            peers[0].grant = fixture::grant(authority);
            ViewSnapshot snapshot;
            const auto parent = open(0, fixture::manifest(456), snapshot);
            ASSERT_EQ(parent.op, ViewInterestOp::accepted);
            install(0, parent);
            const auto page = open(0, fixture::pages(parent), snapshot);
            ASSERT_EQ(page.op, ViewInterestOp::accepted);
            if (phase >= 1) { ASSERT_TRUE(receive_view_subscriptions(authority, {&peers[0], 1}, {&page.key, 1}, now)); }
            if (phase == 2) { EXPECT_EQ(control(0, page, ViewInterestOp::applied).op, ViewInterestOp::applied); }
            if (change == 0) { peers[0].grant.capabilities = 0; }
            if (change == 1) { peers[0].grant.catalogues = {1}; }
            if (change == 2) { peers[0].grant = fixture::grant(authority, 1); }
            if (change == 3) { ++authority.world; }
            if (change == 4) { ++authority.service_generation; }
            if (change == 5) { ASSERT_TRUE(fixture::configure(authority, error, authority.rule_catalogues.generation() + 1)) << error; }
            std::array<ViewInterestMessage, view_interest_limit> changes;
            ASSERT_TRUE(reconcile_view_subscriptions(authority, peers[0], changes, change == 6 ? now + view_transfer_lease_ms : now));
            const size_t remaining = change == 6 ? (phase == 2 ? 2 : 1) : 0;
            EXPECT_EQ(peers[0].rows.size(), remaining) << phase << ':' << change;
            EXPECT_EQ(authority.module.pins, 0u);
        }
    }
}
} // namespace
