#pragma once

#include "world.hpp"

#include <array>
#include <string>
#include <string_view>

namespace nw::server {

constexpr uint32_t protocol_version = 2;
constexpr size_t max_message_bytes = 64 * 1024;
using AccessToken = std::array<uint8_t, 32>;

enum class MessageKind : uint8_t {
    hello,
    dependencies_ready
};

struct ClientMessage {
    MessageKind kind = MessageKind::hello;
    AccessToken token{};
    uint64_t world = 0;
    bool requested_dm_role = false;
};

// Protocol v2 requires dependency readiness before catalog/view operations.
// Uses bounded UTF-8 JSON for these cold operations.
// Unsigned 64-bit incarnations are canonical decimal strings (including "0");
// version is a JSON unsigned integer. Unknown fields, operations,
// malformed values and messages over 64 KiB reject before admission. Inputs are
// borrowed for the call; decoded rows own all values and contain no JSON nodes.
// No caller session identity or permissions appear in a client message.
bool decode_client_messages(std::span<const std::string_view> input,
    std::span<ClientMessage> output, std::span<Status> results);

// Cold status response. No object/private fields occur in error records.
bool encode_statuses(std::span<const Status> input, std::span<std::string> output);

// Host provisioning and hello parsing share the same strict token representation.
bool decode_access_tokens(std::span<const std::string_view> input, std::span<AccessToken> output);
bool encode_access_tokens(std::span<const AccessToken> input, std::span<std::string> output);

namespace detail {
uint64_t network_time_ms();
} // namespace detail

} // namespace nw::server
