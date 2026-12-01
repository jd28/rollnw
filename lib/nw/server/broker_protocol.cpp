#include "broker_protocol.hpp"

#include "protocol_json.hpp"

#include <nlohmann/json.hpp>

namespace nw::server {
namespace {
using Json = nlohmann::json;
using detail::fields;
using detail::identity;
using detail::number;

bool header(const Json& value)
{
    uint32_t version = 0;
    return value.is_object() && value.contains("version") && number(value["version"], version)
        && version == broker_protocol_version && value.contains("kind") && value["kind"].is_string();
}

bool token(const Json& value, AccessToken& output)
{
    if (!value.is_string()) { return false; }
    const std::array<std::string_view, 1> text{value.get_ref<const std::string&>()};
    return decode_access_tokens(text, std::span{&output, 1}) && output != AccessToken{};
}

std::string token_text(const AccessToken& value)
{
    std::array<std::string, 1> output;
    encode_access_tokens(std::span{&value, 1}, output);
    return std::move(output[0]);
}

bool port_number(const Json& value, uint16_t& output)
{
    uint32_t parsed = 0;
    if (!number(value, parsed) || parsed == 0 || parsed > UINT16_MAX) { return false; }
    output = static_cast<uint16_t>(parsed);
    return true;
}

bool status_value(const Json& value, Status& status)
{
    if (!value.is_string()) { return false; }
    // Status values are contiguous; used_admission is the last protocol status.
    for (uint32_t i = 0; i <= static_cast<uint32_t>(Status::used_admission); ++i) {
        const auto candidate = static_cast<Status>(i);
        if (value.get_ref<const std::string&>() == status_name(candidate)) {
            status = candidate;
            return true;
        }
    }
    return false;
}

bool decode_message(const Json& value, BrokerMessage& output)
{
    if (!header(value)) { return false; }
    if (value["kind"] == "admit") {
        output.kind = BrokerMessageKind::admit;
        return fields(value, {"version", "kind", "token", "instance"})
            && token(value["token"], output.token)
            && identity(value["instance"], output.instance) && output.instance != 0;
    }
    if (value["kind"] == "register") {
        output.kind = BrokerMessageKind::register_member;
        return fields(value, {"version", "kind", "token", "world", "port"})
            && token(value["token"], output.token)
            && identity(value["world"], output.world) && output.world != 0
            && port_number(value["port"], output.port);
    }
    if (value["kind"] == "redeem") {
        output.kind = BrokerMessageKind::redeem;
        return fields(value, {"version", "kind", "ticket", "attempt"})
            && token(value["ticket"], output.token)
            && identity(value["attempt"], output.attempt) && output.attempt != 0;
    }
    return false;
}

bool decode_reply(const Json& value, BrokerReply& output)
{
    if (!header(value) || !value.contains("status") || !status_value(value["status"], output.status)) { return false; }
    if (value["kind"] == "error") {
        output.kind = BrokerReplyKind::error;
        return output.status != Status::ok && fields(value, {"version", "kind", "status"});
    }
    if (value["kind"] == "registered") {
        output.kind = BrokerReplyKind::registered;
        if (output.status != Status::ok) { return fields(value, {"version", "kind", "status"}); }
        return fields(value, {"version", "kind", "status", "instance", "world"})
            && identity(value["instance"], output.instance) && output.instance != 0
            && identity(value["world"], output.world) && output.world != 0;
    }
    if (value["kind"] == "admission") {
        output.kind = BrokerReplyKind::admission;
        if (output.status != Status::ok) { return fields(value, {"version", "kind", "status"}); }
        uint32_t lifetime = 0;
        return fields(value, {"version", "kind", "status", "instance", "world", "host", "port", "ticket", "expires_ms"})
            && value["host"] == "127.0.0.1"
            && identity(value["instance"], output.instance) && output.instance != 0
            && identity(value["world"], output.world) && output.world != 0
            && token(value["ticket"], output.ticket) && port_number(value["port"], output.port)
            && number(value["expires_ms"], lifetime) && lifetime == admission_lifetime_ms;
    }
    if (value["kind"] == "redeemed") {
        output.kind = BrokerReplyKind::redeemed;
        if (!value.contains("attempt") || !identity(value["attempt"], output.attempt) || output.attempt == 0) { return false; }
        if (output.status != Status::ok) { return fields(value, {"version", "kind", "status", "attempt"}); }
        return fields(value, {"version", "kind", "status", "attempt", "player", "world"})
            && identity(value["player"], output.player) && output.player != 0
            && identity(value["world"], output.world) && output.world != 0;
    }
    return false;
}
} // namespace

bool decode_broker_messages(std::span<const std::string_view> input,
    std::span<BrokerMessage> output, std::span<Status> results)
{
    if (input.size() != output.size() || input.size() != results.size()) { return false; }
    for (size_t i = 0; i < input.size(); ++i) {
        output[i] = {};
        results[i] = Status::invalid_input;
        Json value;
        BrokerMessage message;
        if (detail::read_json(input[i], value) && decode_message(value, message)) {
            output[i] = message;
            results[i] = Status::ok;
        }
    }
    return true;
}

bool encode_broker_messages(std::span<const BrokerMessage> input, std::span<std::string> output)
{
    if (input.size() != output.size()) { return false; }
    bool valid = true;
    for (size_t i = 0; i < input.size(); ++i) {
        const auto& row = input[i];
        Json value{{"version", broker_protocol_version}};
        switch (row.kind) {
        case BrokerMessageKind::admit:
            value.update({{"kind", "admit"}, {"token", token_text(row.token)}, {"instance", std::to_string(row.instance)}});
            break;
        case BrokerMessageKind::register_member:
            value.update({{"kind", "register"}, {"token", token_text(row.token)}, {"world", std::to_string(row.world)}, {"port", row.port}});
            break;
        case BrokerMessageKind::redeem:
            value.update({{"kind", "redeem"}, {"ticket", token_text(row.token)}, {"attempt", std::to_string(row.attempt)}});
            break;
        }
        BrokerMessage checked;
        if (!decode_message(value, checked) || !detail::write(value, output[i])) {
            output[i].clear();
            valid = false;
        }
    }
    return valid;
}

bool decode_broker_replies(std::span<const std::string_view> input,
    std::span<BrokerReply> output, std::span<Status> results)
{
    if (input.size() != output.size() || input.size() != results.size()) { return false; }
    for (size_t i = 0; i < input.size(); ++i) {
        output[i] = {};
        results[i] = Status::invalid_input;
        Json value;
        BrokerReply reply;
        if (detail::read_json(input[i], value) && decode_reply(value, reply)) {
            output[i] = reply;
            results[i] = Status::ok;
        }
    }
    return true;
}

bool encode_broker_replies(std::span<const BrokerReply> input, std::span<std::string> output)
{
    if (input.size() != output.size()) { return false; }
    bool valid = true;
    for (size_t i = 0; i < input.size(); ++i) {
        const auto& row = input[i];
        Json value{{"version", broker_protocol_version}, {"status", status_name(row.status)}};
        switch (row.kind) {
        case BrokerReplyKind::admission:
            value["kind"] = "admission";
            if (row.status == Status::ok) {
                value.update({{"instance", std::to_string(row.instance)}, {"world", std::to_string(row.world)},
                    {"host", "127.0.0.1"}, {"port", row.port}, {"ticket", token_text(row.ticket)}, {"expires_ms", admission_lifetime_ms}});
            }
            break;
        case BrokerReplyKind::registered:
            value["kind"] = "registered";
            if (row.status == Status::ok) {
                value.update({{"instance", std::to_string(row.instance)}, {"world", std::to_string(row.world)}});
            }
            break;
        case BrokerReplyKind::redeemed:
            value.update({{"kind", "redeemed"}, {"attempt", std::to_string(row.attempt)}});
            if (row.status == Status::ok) {
                value.update({{"player", std::to_string(row.player)}, {"world", std::to_string(row.world)}});
            }
            break;
        case BrokerReplyKind::error:
            value["kind"] = "error";
            break;
        }
        BrokerReply checked;
        if (!decode_reply(value, checked) || !detail::write(value, output[i])) {
            output[i].clear();
            valid = false;
        }
    }
    return valid;
}

} // namespace nw::server
