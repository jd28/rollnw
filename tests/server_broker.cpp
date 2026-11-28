#include <gtest/gtest.h>

#include <nlohmann/json.hpp>
#include <nw/server/broker_protocol.hpp>

namespace {
using namespace nw::server;
using Json = nlohmann::json;

AccessToken credential(uint8_t value)
{
    AccessToken result{};
    result.fill(value);
    return result;
}

class ServerBroker : public ::testing::Test {
protected:
    Broker broker;
    std::array<BrokerPlayer, 2> players{{{10, credential(1)}, {20, credential(2)}}};
    std::array<BrokerInstance, 2> instances{{{100, credential(3)}, {200, credential(4)}}};
    std::array<BrokerGrant, 3> grants{{
        {0, 0},
        {1, 0},
        {0, 1},
    }};

    void SetUp() override
    {
        ASSERT_TRUE(initialize_broker(broker, players, instances, grants));
        const std::array input{
            MemberRegistration{instances[0].credential, 123, 5121},
            MemberRegistration{instances[1].credential, 456, 5122},
        };
        std::array<MemberResult, 2> output;
        ASSERT_TRUE(register_members(broker, input, output));
        ASSERT_EQ(output[0].status, Status::ok);
        ASSERT_EQ(output[1].status, Status::ok);
    }

    AdmissionResult issue(uint32_t player = 0, uint64_t instance = 100, uint64_t now = 1000)
    {
        const std::array input{AdmissionRequest{players[player].credential, instance}};
        std::array<AdmissionResult, 1> output;
        EXPECT_TRUE(issue_admissions(broker, input, now, output));
        return output[0];
    }

    RedemptionResult redeem(const AccessToken& ticket, uint64_t attempt = 1, uint32_t instance = 0, uint64_t now = 1001)
    {
        const std::array input{RedemptionRequest{instance, ticket, attempt}};
        std::array<RedemptionResult, 1> output;
        EXPECT_TRUE(redeem_admissions(broker, input, now, output));
        return output[0];
    }
};

TEST_F(ServerBroker, AdmissionsCarryOnlyConfiguredPlayerAndDestinationScope)
{
    const auto admission = issue();
    ASSERT_EQ(admission.status, Status::ok);
    EXPECT_EQ(admission.instance, 100u);
    EXPECT_EQ(admission.world, 123u);
    EXPECT_EQ(admission.port, 5121u);
    const auto grant = redeem(admission.ticket);
    ASSERT_EQ(grant.status, Status::ok);
    EXPECT_EQ(grant.player, 10u);
    EXPECT_EQ(grant.world, 123u);
    const auto observer = issue(1);
    EXPECT_EQ(redeem(observer.ticket, 2).player, 20u);
    EXPECT_EQ(issue(1, 200).status, Status::forbidden);
    EXPECT_EQ(issue(0, 999).status, Status::forbidden);
    const std::array bad{AdmissionRequest{credential(9), 100}};
    std::array<AdmissionResult, 1> denied;
    ASSERT_TRUE(issue_admissions(broker, bad, 1000, denied));
    EXPECT_EQ(denied[0].status, Status::forbidden);
    EXPECT_EQ(denied[0].ticket, AccessToken{});
    EXPECT_EQ(denied[0].world, 0u);
}

TEST_F(ServerBroker, TicketHasOneDestinationAttemptAndIdempotentRedemption)
{
    const auto ticket = issue().ticket;
    EXPECT_EQ(redeem(ticket, 7, 1).status, Status::forbidden);
    ASSERT_EQ(redeem(ticket, 7).status, Status::ok);
    EXPECT_EQ(redeem(ticket, 7).status, Status::ok);
    EXPECT_EQ(redeem(ticket, 8).status, Status::used_admission);
    EXPECT_EQ(redeem(ticket, 0).status, Status::invalid_input);
}

TEST_F(ServerBroker, ExpiryReplacementAndClockExhaustionDoNotCreateGrants)
{
    const auto first = issue();
    EXPECT_EQ(redeem(first.ticket, 1, 0, 1000 + admission_lifetime_ms).status, Status::expired_admission);
    const auto next = issue();
    EXPECT_NE(first.ticket, next.ticket);
    EXPECT_EQ(redeem(first.ticket).status, Status::forbidden);
    EXPECT_EQ(issue(0, 100, UINT64_MAX).status, Status::capacity);
    EXPECT_EQ(redeem(next.ticket).status, Status::ok);
    EXPECT_EQ(broker.tickets.size(), grants.size());
}

TEST_F(ServerBroker, MemberRestartInvalidatesTicketsAndStaleDisconnectCannotRevokeNewMember)
{
    const auto old = issue();
    const std::array registration{MemberRegistration{instances[0].credential, 789, 5123}};
    std::array<MemberResult, 1> output;
    ASSERT_TRUE(register_members(broker, registration, output));
    EXPECT_EQ(output[0].status, Status::invalid_session);
    const std::array closed{MemberDisconnect{0, 123}};
    unregister_members(broker, closed);
    EXPECT_EQ(issue().status, Status::unavailable);
    ASSERT_TRUE(register_members(broker, registration, output));
    ASSERT_EQ(output[0].status, Status::ok);
    unregister_members(broker, closed);
    EXPECT_EQ(broker.states[0].world, 789u);
    EXPECT_EQ(redeem(old.ticket).status, Status::forbidden);
    const auto fresh = issue();
    EXPECT_EQ(fresh.world, 789u);
    EXPECT_EQ(fresh.port, 5123u);
    EXPECT_EQ(redeem(fresh.ticket).status, Status::ok);
}

TEST_F(ServerBroker, MalformedProvisioningLeavesExistingAuthorityIntact)
{
    const auto ticket = issue().ticket;
    auto bad_players = players;
    bad_players[1].id = bad_players[0].id;
    EXPECT_FALSE(initialize_broker(broker, bad_players, instances, grants));
    bad_players = players;
    bad_players[1].credential = instances[0].credential;
    EXPECT_FALSE(initialize_broker(broker, bad_players, instances, grants));
    auto bad_grants = grants;
    bad_grants[1] = bad_grants[0];
    EXPECT_FALSE(initialize_broker(broker, players, instances, bad_grants));
    bad_grants = grants;
    bad_grants[0].instance = static_cast<uint32_t>(instances.size());
    EXPECT_FALSE(initialize_broker(broker, players, instances, bad_grants));
    EXPECT_EQ(redeem(ticket).status, Status::ok);
}

TEST_F(ServerBroker, BatchCapacityRejectsBeforeConsumingTickets)
{
    const auto ticket = issue().ticket;
    const std::array input{RedemptionRequest{0, ticket, 10}};
    EXPECT_FALSE(redeem_admissions(broker, input, 1001, {}));
    EXPECT_EQ(redeem(ticket, 11).status, Status::ok);
    const std::array admissions{AdmissionRequest{players[0].credential, 100}};
    EXPECT_FALSE(issue_admissions(broker, admissions, 1001, {}));
    EXPECT_EQ(redeem(ticket, 11).status, Status::ok);
}

TEST(ServerBrokerProtocol, RejectsInjectedAuthorityDuplicateFieldsAndMalformedEndpoints)
{
    const std::string token(64, '1');
    auto request = Json{{"version", broker_protocol_version}, {"kind", "admit"}, {"token", token}, {"instance", "100"}};
    const std::array<std::string, 6> cases{
        request.dump().insert(1, "\"version\":1,"),
        Json{{"version", broker_protocol_version}, {"kind", "admit"}, {"token", token}, {"instance", "100"}, {"permissions", 5}}.dump(),
        Json{{"version", broker_protocol_version}, {"kind", "register"}, {"token", token}, {"world", "3"}, {"port", 65536}}.dump(),
        Json{{"version", broker_protocol_version}, {"kind", "redeem"}, {"ticket", token}, {"attempt", "00"}}.dump(),
        std::string(max_message_bytes + 1, ' '),
        "[[[[[[[[[0]]]]]]]]]",
    };
    for (const auto& text : cases) {
        const std::array<std::string_view, 1> input{text};
        std::array<BrokerMessage, 1> output;
        std::array<Status, 1> status;
        ASSERT_TRUE(decode_broker_messages(input, output, status));
        EXPECT_EQ(status[0], Status::invalid_input);
        EXPECT_EQ(output[0].token, AccessToken{});
    }
}

TEST(ServerBrokerProtocol, FullWidthRequestsAndRepliesRoundTripWithoutNativeHandles)
{
    const std::array messages{
        BrokerMessage{.kind = BrokerMessageKind::admit, .token = credential(3), .instance = UINT64_MAX},
        BrokerMessage{.kind = BrokerMessageKind::register_member, .token = credential(4), .world = UINT64_MAX, .port = 65535},
        BrokerMessage{.kind = BrokerMessageKind::redeem, .token = credential(5), .attempt = UINT64_MAX},
    };
    std::array<std::string, 3> encoded;
    ASSERT_TRUE(encode_broker_messages(messages, encoded));
    std::array<std::string_view, 3> input{encoded[0], encoded[1], encoded[2]};
    std::array<BrokerMessage, 3> decoded;
    std::array<Status, 3> status;
    ASSERT_TRUE(decode_broker_messages(input, decoded, status));
    EXPECT_EQ(decoded[0].instance, UINT64_MAX);
    EXPECT_EQ(decoded[1].world, UINT64_MAX);
    EXPECT_EQ(decoded[2].attempt, UINT64_MAX);
    for (auto value : status)
        EXPECT_EQ(value, Status::ok);
    const std::array replies{
        BrokerReply{.kind = BrokerReplyKind::admission, .status = Status::ok, .ticket = credential(6), .instance = 1, .world = 2, .port = 5121},
        BrokerReply{.kind = BrokerReplyKind::redeemed, .status = Status::ok, .world = 2, .attempt = UINT64_MAX, .player = UINT64_MAX},
        BrokerReply{.kind = BrokerReplyKind::redeemed, .status = Status::used_admission, .attempt = UINT64_MAX, .player = 99},
    };
    ASSERT_TRUE(encode_broker_replies(replies, encoded));
    input = {encoded[0], encoded[1], encoded[2]};
    std::array<BrokerReply, 3> decoded_replies;
    ASSERT_TRUE(decode_broker_replies(input, decoded_replies, status));
    for (auto value : status)
        EXPECT_EQ(value, Status::ok);
    EXPECT_EQ(decoded_replies[1].player, UINT64_MAX);
    const auto denied = Json::parse(encoded[2]);
    EXPECT_FALSE(denied.contains("player"));
    EXPECT_FALSE(denied.contains("actor"));
    EXPECT_EQ(decoded_replies[2].status, Status::used_admission);
}
TEST(ServerBrokerProtocol, LegacyVersionsAndActorGrantsReject)
{
    Json base{{"version", broker_protocol_version}, {"kind", "redeemed"}, {"status", "ok"},
        {"attempt", "1"}, {"player", "2"}, {"world", "3"}};
    for (int mode = 0; mode < 3; ++mode) {
        auto value = base;
        if (mode == 0) { value["version"] = 2; }
        if (mode == 1) { value["actor"] = "4"; }
        if (mode == 2) { value["permissions"] = 5; }
        const auto wire = value.dump();
        const std::string_view input = wire;
        BrokerReply output;
        Status result;
        ASSERT_TRUE(decode_broker_replies({&input, 1}, {&output, 1}, {&result, 1}));
        EXPECT_EQ(result, Status::invalid_input);
        EXPECT_EQ(output.player, 0u);
    }
}

} // namespace
