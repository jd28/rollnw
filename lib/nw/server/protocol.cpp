#include "protocol.hpp"
#include "protocol_json.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <charconv>
#include <chrono>

namespace nw::server {
namespace {

using Json = nlohmann::json;
using detail::fields;
using detail::identity;
using detail::number;
using detail::write;

bool decode(const Json& value, ClientMessage& message)
{
    uint32_t version = 0;
    if (!value.is_object() || !value.contains("version") || !number(value["version"], version)
        || version != protocol_version || !value.contains("kind") || !value["kind"].is_string()) { return false; }
    const auto& kind = value["kind"].get_ref<const std::string&>();
    if (kind == "dependencies_ready") {
        message.kind = MessageKind::dependencies_ready;
        return fields(value, {"version", "kind", "world"})
            && identity(value["world"], message.world) && message.world != 0;
    }
    if (kind == "hello") {
        size_t expected_fields = 2;
        if (value.contains("token")) {
            ++expected_fields;
            if (!value["token"].is_string()) { return false; }
            const std::array<std::string_view, 1> tokens{value["token"].get_ref<const std::string&>()};
            if (!decode_access_tokens(tokens, std::span{&message.token, 1})) { return false; }
        }
        if (value.contains("role")) {
            ++expected_fields;
            if (!value["role"].is_string()) { return false; }
            const auto& role = value["role"].get_ref<const std::string&>();
            if (role == "dm") {
                message.requested_dm_role = true;
            } else if (role != "player") {
                return false;
            }
        }
        return value.size() == expected_fields;
    }
    return false; // Retired equipment/inspect/subscribe messages are never admitted.
}

Json error(Status status)
{
    return {{"version", protocol_version}, {"kind", "error"}, {"status", status_name(status)}};
}

} // namespace

bool decode_client_messages(std::span<const std::string_view> input,
    std::span<ClientMessage> output, std::span<Status> results)
{
    if (input.size() != output.size() || input.size() != results.size()) { return false; }
    for (size_t i = 0; i < input.size(); ++i) {
        output[i] = {};
        results[i] = Status::invalid_input;
        Json json;
        ClientMessage message;
        if (detail::read_json(input[i], json) && decode(json, message)) {
            output[i] = message;
            results[i] = Status::ok;
        }
    }
    return true;
}

bool encode_statuses(std::span<const Status> input, std::span<std::string> output)
{
    if (input.size() != output.size()) { return false; }
    bool valid = true;
    for (size_t i = 0; i < input.size(); ++i) {
        valid &= write(error(input[i]), output[i]);
    }
    return valid;
}

bool decode_access_tokens(std::span<const std::string_view> input, std::span<AccessToken> output)
{
    if (input.size() != output.size()) { return false; }
    for (size_t i = 0; i < input.size(); ++i) {
        output[i] = {};
        if (input[i].size() != 64) { return false; }
        AccessToken token{};
        for (size_t byte = 0; byte < token.size(); ++byte) {
            unsigned value = 0;
            const auto* begin = input[i].data() + byte * 2;
            const auto [end, code] = std::from_chars(begin, begin + 2, value, 16);
            if (code != std::errc{} || end != begin + 2) { return false; }
            token[byte] = static_cast<uint8_t>(value);
        }
        output[i] = token;
    }
    return true;
}

bool encode_access_tokens(std::span<const AccessToken> input, std::span<std::string> output)
{
    if (input.size() != output.size()) { return false; }
    constexpr std::string_view digits = "0123456789abcdef";
    for (size_t i = 0; i < input.size(); ++i) {
        output[i].resize(64);
        for (size_t byte = 0; byte < input[i].size(); ++byte) {
            output[i][byte * 2] = digits[input[i][byte] >> 4];
            output[i][byte * 2 + 1] = digits[input[i][byte] & 15];
        }
    }
    return true;
}

namespace detail {

uint64_t network_time_ms()
{
    static const auto origin = std::chrono::steady_clock::now();
    return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - origin)
            .count());
}

} // namespace detail

} // namespace nw::server
