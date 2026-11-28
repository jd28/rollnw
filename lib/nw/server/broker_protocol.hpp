#pragma once

#include "broker.hpp"

namespace nw::server {

constexpr uint32_t broker_protocol_version = 3;

enum class BrokerMessageKind : uint8_t { admit,
    register_member,
    redeem };

struct BrokerMessage {
    BrokerMessageKind kind = BrokerMessageKind::admit;
    AccessToken token{}; // player/member credential, or ticket for redeem
    uint64_t instance = 0;
    uint64_t world = 0;
    uint64_t attempt = 0;
    uint16_t port = 0;
};

enum class BrokerReplyKind : uint8_t { admission,
    registered,
    redeemed,
    error };

struct BrokerReply {
    BrokerReplyKind kind = BrokerReplyKind::error;
    Status status = Status::invalid_input;
    AccessToken ticket{};
    uint64_t instance = 0;
    uint64_t world = 0;
    uint64_t attempt = 0;
    uint64_t player = 0;
    uint16_t port = 0;
};

// Bounded cold JSON protocol v3 with the common envelope validation.
// No object grants or trusted indices occur in requests. Redeemed identities are
// accepted only on the authenticated broker link. Endpoints are loopback-only.
// Output rows own their values; capacity mismatch rejects before writing.
bool decode_broker_messages(std::span<const std::string_view> input,
    std::span<BrokerMessage> output, std::span<Status> results);
bool encode_broker_messages(std::span<const BrokerMessage> input, std::span<std::string> output);
bool decode_broker_replies(std::span<const std::string_view> input,
    std::span<BrokerReply> output, std::span<Status> results);
bool encode_broker_replies(std::span<const BrokerReply> input, std::span<std::string> output);

} // namespace nw::server
