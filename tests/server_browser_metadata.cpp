#include "../tools/client/browser_metadata.hpp"
#include "server_propset_fixtures.hpp"
#include "server_rule_catalogue_fixtures.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <type_traits>

namespace {
using namespace nw;
using namespace nw::server;
using namespace nw::toolset;
using Phase = BrowserMetadataPhase;

class BrowserMetadataTest : public ::testing::Test {
protected:
    BrowserSession session;
    BrowserViews views;
    BrowserMetadata metadata;
    ViewSendState sender;
    ViewInterestMessage accepted;
    uint64_t now = 100;
    std::string error;

    void SetUp() override
    {
        session.phase = BrowserPhase::ready;
        session.dependencies.world = 456;
        session.generation = 1;
        session.directory = "session-one";
    }
    std::vector<std::string> drain()
    {
        std::array<std::string, 4> bytes;
        EXPECT_TRUE(next_browser_view_messages(views, bytes, now, error)) << error;
        std::vector<std::string> output;
        for (auto& value : bytes) {
            if (!value.empty()) { output.push_back(std::move(value)); }
        }
        return output;
    }
    template <typename T>
    void receive(const T& message)
    {
        std::string bytes;
        if constexpr (std::is_same_v<T, BrowserMessage>) {
            ASSERT_TRUE(encode_browser_messages({&message, 1}, {&bytes, 1}));
        } else if constexpr (std::is_same_v<T, ViewInterestMessage>) {
            ASSERT_TRUE(encode_view_interests({&message, 1}, {&bytes, 1}, error)) << error;
        } else {
            ASSERT_TRUE(encode_view_transfers({&message, 1}, {&bytes, 1}, error)) << error;
        }
        const std::string_view wire = bytes;
        ASSERT_TRUE(receive_browser_view_messages(views, {&wire, 1}, now, error)) << error;
    }
    void start(uint32_t caps = read_propset_views | read_rule_catalogues)
    {
        ASSERT_TRUE(begin_browser_metadata(session, views, now, metadata, error)) << error;
        EXPECT_EQ(metadata.phase, Phase::discovering);
        const auto messages = drain();
        ASSERT_EQ(messages.size(), 1);
        const std::string_view wire = messages[0];
        BrowserMessage request;
        ASSERT_TRUE(decode_browser_messages({&wire, 1}, {&request, 1}));
        EXPECT_EQ(request.kind, BrowserMessageKind::view_capabilities_request);
        request.kind = BrowserMessageKind::view_capabilities;
        request.capabilities = caps;
        receive(request);
    }
    Phase advance() { return advance_browser_metadata(session, views, now, metadata); }
    ViewInterestMessage open()
    {
        EXPECT_EQ(advance(), Phase::loading) << metadata.diagnostic;
        const auto messages = drain();
        EXPECT_EQ(messages.size(), 1);
        if (messages.empty()) { return {}; }
        const std::string_view wire = messages[0];
        ViewInterestMessage request;
        EXPECT_TRUE(decode_view_interests({&wire, 1}, {&request, 1}, error)) << error;
        EXPECT_EQ(request.op, ViewInterestOp::open);
        EXPECT_EQ(request.area, ObjectHandle{});
        EXPECT_EQ(request.module, ObjectHandle{});
        EXPECT_TRUE(request.catalogue_pages.empty());
        EXPECT_TRUE(request.records.empty());
        return request;
    }
    void announce(ViewInterestMessage request)
    {
        accepted = request;
        accepted.op = ViewInterestOp::accepted;
        accepted.key.context = {456, request.request, 12};
        ViewSnapshot source;
        if (request.key.kind == ViewKind::propset_manifest) {
            auto value = propset_test::manifest();
            value.context = accepted.key.context;
            accepted.propset_generation = value.manifest.generation;
            source = std::move(value);
        } else {
            ASSERT_EQ(request.key.kind, ViewKind::rule_catalogue_manifest);
            auto value = rule_test::manifest();
            value.context = accepted.key.context;
            value.generation = 77;
            accepted.catalogue_generation = value.generation;
            source = std::move(value);
        }
        receive(accepted);
        ASSERT_TRUE(prepare_view_sends({&source, 1}, {&sender, 1}, now, error)) << error;
        receive(sender.begin);
    }
    void download()
    {
        while (sender.phase == ViewTransferPhase::active) {
            const auto messages = drain();
            ASSERT_EQ(messages.size(), 1);
            const std::string_view wire = messages[0];
            ViewTransferMessage request, reply;
            ASSERT_TRUE(decode_view_transfers({&wire, 1}, {&request, 1}, error)) << error;
            ViewTransferStatus status;
            ASSERT_TRUE(handle_view_requests({&sender, 1}, {&request, 1}, {&reply, 1}, {&status, 1}, now));
            if (reply.op != ViewTransferOp::none) { receive(reply); }
        }
        EXPECT_EQ(metadata.phase, Phase::loading); // Receipt is not installation.
    }
    void apply()
    {
        EXPECT_EQ(advance(), Phase::loading) << metadata.diagnostic;
        const auto messages = drain();
        ASSERT_EQ(messages.size(), 1);
        const std::string_view wire = messages[0];
        ViewInterestMessage applied;
        ASSERT_TRUE(decode_view_interests({&wire, 1}, {&applied, 1}, error)) << error;
        EXPECT_EQ(applied.op, ViewInterestOp::applied);
        EXPECT_EQ(applied.key, accepted.key);
        EXPECT_EQ(advance(), Phase::loading); // Server has not acknowledged it yet.
        EXPECT_TRUE(drain().empty());
        receive(applied);
    }
    void finish()
    {
        for (size_t i = 0; i < 2 && advance() != Phase::ready; ++i) {
            announce(open());
            ASSERT_FALSE(HasFatalFailure());
            download();
            ASSERT_FALSE(HasFatalFailure());
            apply();
            ASSERT_FALSE(HasFatalFailure());
        }
        ASSERT_EQ(advance(), Phase::ready) << metadata.diagnostic;
        EXPECT_TRUE(drain().empty());
        EXPECT_TRUE(session.queued.empty());
        EXPECT_TRUE(session.complete.empty());
        EXPECT_TRUE(session.open_path.empty());
    }
};

class BrowserMetadataCapabilities : public BrowserMetadataTest, public ::testing::WithParamInterface<uint32_t> { };
TEST_P(BrowserMetadataCapabilities, AcquiresOnlyAdvertisedManifestsAndRetainsNoObjectOrPageDemand)
{
    start(GetParam());
    finish();
    ASSERT_FALSE(HasFatalFailure());
    EXPECT_EQ(metadata.requests[0] != 0, bool(GetParam() & read_propset_views));
    EXPECT_EQ(metadata.requests[1] != 0, bool(GetParam() & read_rule_catalogues));
    if (metadata.requests[0]) { EXPECT_NE(browser_information(views, metadata.requests[0]), nullptr); }
    if (metadata.requests[1]) {
        const auto* rules = browser_rule_catalogues(views, metadata.requests[1]);
        ASSERT_NE(rules, nullptr);
        EXPECT_FALSE(rules->contains(1, 0));
        EXPECT_EQ(metadata.generations[1], 77);
    }
    const auto sequence = session.sequence;
    now += 2 * view_transfer_lease_ms;
    for (size_t i = 0; i < 100; ++i) {
        EXPECT_EQ(advance(), Phase::ready);
    }
    EXPECT_EQ(session.sequence, sequence);
    EXPECT_TRUE(drain().empty());
}
INSTANTIATE_TEST_SUITE_P(Advertised, BrowserMetadataCapabilities,
    ::testing::Values(0u, uint32_t(read_propset_views), uint32_t(read_rule_catalogues), read_propset_views | read_rule_catalogues));

TEST_F(BrowserMetadataTest, InvalidBeginPreservesBothControllerAndViews)
{
    session.phase = BrowserPhase::connecting;
    EXPECT_FALSE(begin_browser_metadata(session, views, now, metadata, error));
    EXPECT_EQ(metadata.phase, Phase::idle);
    EXPECT_EQ(views.world, 0);
    EXPECT_EQ(session.sequence, 0);
    session.phase = BrowserPhase::ready;
    session.directory.clear();
    EXPECT_FALSE(begin_browser_metadata(session, views, now, metadata, error));
    session.directory = "session-one";
    start();
    const auto sequence = session.sequence;
    EXPECT_FALSE(begin_browser_metadata(session, views, now, metadata, error));
    EXPECT_EQ(metadata.phase, Phase::discovering);
    EXPECT_EQ(session.sequence, sequence);
}

TEST_F(BrowserMetadataTest, BusyControlsAndTransfersWaitWithoutRepeatingRequests)
{
    start();
    views.outgoing.resize(views.rows.size(), "occupied");
    EXPECT_EQ(advance(), Phase::loading);
    EXPECT_EQ(metadata.requests[0], 0);
    EXPECT_EQ(session.sequence, 1);
    views.outgoing.clear();
    views.rows[0] = {.phase = BrowserViewPhase::opening, .request = 99};
    EXPECT_EQ(advance(), Phase::loading);
    EXPECT_TRUE(views.outgoing.empty());
    views.rows[0] = {};
    finish();
}

TEST_F(BrowserMetadataTest, DiscoveryAndCapacityLeasesFailWithoutRetries)
{
    ASSERT_TRUE(begin_browser_metadata(session, views, now, metadata, error));
    now += view_transfer_lease_ms;
    EXPECT_EQ(advance(), Phase::failed);
    EXPECT_FALSE(metadata.diagnostic.empty());
    views = {};
    metadata = {};
    start();
    views.outgoing.resize(views.rows.size(), "occupied");
    EXPECT_EQ(advance(), Phase::loading);
    now += view_transfer_lease_ms;
    EXPECT_EQ(advance(), Phase::failed);
    views.outgoing.clear();
    const auto sequence = session.sequence;
    EXPECT_EQ(advance(), Phase::failed);
    EXPECT_TRUE(views.outgoing.empty());
    EXPECT_EQ(session.sequence, sequence);
}

TEST_F(BrowserMetadataTest, RejectionLeavesOwnedDiagnosticAndRequiresConnectionTeardown)
{
    start();
    auto rejected = open();
    rejected.op = ViewInterestOp::rejected;
    rejected.status = ViewInterestStatus::denied;
    receive(rejected);
    EXPECT_EQ(advance(), Phase::failed);
    EXPECT_NE(metadata.diagnostic.find("Server rejected"), std::string::npos);
    EXPECT_TRUE(views.outgoing.empty());
    EXPECT_EQ(metadata.requests[1], 0);
}

TEST_F(BrowserMetadataTest, RequestExhaustionRejectsWithoutAllocatingAnInterest)
{
    start();
    session.sequence = INT64_MAX;
    EXPECT_EQ(advance(), Phase::failed);
    EXPECT_FALSE(metadata.diagnostic.empty());
    EXPECT_EQ(metadata.requests, (std::array<uint64_t, 2>{}));
    EXPECT_TRUE(views.outgoing.empty());
}

class BrowserMetadataTimeout : public BrowserMetadataTest, public ::testing::WithParamInterface<int> { };
TEST_P(BrowserMetadataTimeout, WaitingForReceiptInstallationAndAppliedIsBounded)
{
    start();
    const auto request = open();
    if (GetParam() >= 1) { announce(request); }
    if (GetParam() >= 2) { download(); }
    if (GetParam() == 3) { EXPECT_EQ(advance(), Phase::loading); }
    now += view_transfer_lease_ms;
    EXPECT_EQ(advance(), Phase::failed);
    EXPECT_FALSE(metadata.diagnostic.empty());
}
INSTANTIATE_TEST_SUITE_P(Stages, BrowserMetadataTimeout, ::testing::Values(0, 1, 2, 3));

class BrowserMetadataInvalidation : public BrowserMetadataTest, public ::testing::WithParamInterface<int> { };
TEST_P(BrowserMetadataInvalidation, StaleReadyDataCannotSurviveConnectionOrManifestReplacement)
{
    start();
    finish();
    ASSERT_FALSE(HasFatalFailure());
    auto& information = *std::ranges::find(views.rows, metadata.requests[0], &BrowserView::request);
    auto& rules = *std::ranges::find(views.rows, metadata.requests[1], &BrowserView::request);
    switch (GetParam()) {
    case 0:
        session.phase = BrowserPhase::failed;
        break;
    case 1:
        session.directory = "session-two";
        break;
    case 2:
        ++session.dependencies.world;
        break;
    case 3:
        ++session.generation;
        break;
    case 4:
        ++views.world;
        break;
    case 5:
        ++views.generation;
        break;
    case 6:
        ++views.discovery_request;
        break;
    case 7:
        views.capabilities = 0;
        break;
    case 8:
        information = {};
        break;
    case 9:
        information.cancelled = true;
        break;
    case 10:
        ++information.accepted.key.context.subscription;
        break;
    case 11:
        ++information.accepted.propset_generation;
        break;
    case 12:
        ++rules.accepted.catalogue_generation;
        break;
    case 13:
        now = 0;
        break;
    case 14: {
        auto stale = information.accepted;
        stale.op = ViewInterestOp::resync;
        stale.status = ViewInterestStatus::stale;
        receive(stale);
        break;
    }
    case 15: {
        auto stale = rules.accepted;
        stale.op = ViewInterestOp::resync;
        stale.status = ViewInterestStatus::stale;
        receive(stale);
        break;
    }
    }
    const auto sequence = session.sequence;
    const auto queued = views.outgoing.size();
    EXPECT_EQ(advance(), Phase::failed);
    EXPECT_FALSE(metadata.diagnostic.empty());
    EXPECT_EQ(session.sequence, sequence);
    EXPECT_EQ(views.outgoing.size(), queued); // The controller never closes a replacement connection.
}
INSTANTIATE_TEST_SUITE_P(Causes, BrowserMetadataInvalidation, ::testing::Range(0, 16));

TEST_F(BrowserMetadataTest, ConnectionResetAllowsFreshDiscoveryWithoutReusingOldData)
{
    start();
    finish();
    ASSERT_FALSE(HasFatalFailure());
    const auto old = metadata;
    metadata = {};
    views = {};
    session.directory = "session-two";
    session.sequence = 0;
    start();
    auto stale = old;
    EXPECT_EQ(advance_browser_metadata(session, views, now, stale), Phase::failed);
    EXPECT_TRUE(views.discovered);
    finish();
    ASSERT_FALSE(HasFatalFailure());
    EXPECT_EQ(metadata.requests, old.requests);
    EXPECT_NE(metadata.session_directory, old.session_directory);
}
} // namespace
