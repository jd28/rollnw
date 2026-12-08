#include "protocol_json.hpp"

#include "protocol.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <charconv>

namespace nw::server::detail {
namespace {
using Json = nlohmann::json;
}

bool fields(const Json& value, std::initializer_list<std::string_view> names)
{
    if (!value.is_object() || value.size() != names.size()) { return false; }
    for (auto name : names) {
        if (!value.contains(name)) { return false; }
    }
    return true;
}

bool number(const Json& value, uint32_t& output)
{
    if (!value.is_number_unsigned()) { return false; }
    const auto n = value.get<uint64_t>();
    if (n > UINT32_MAX) { return false; }
    output = static_cast<uint32_t>(n);
    return true;
}

bool identity(const Json& value, uint64_t& output)
{
    if (!value.is_string()) { return false; }
    const auto& text = value.get_ref<const std::string&>();
    if (text.empty() || text.size() > 20 || (text.size() > 1 && text[0] == '0')) { return false; }
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), output);
    return error == std::errc{} && end == text.data() + text.size();
}

bool write(const Json& value, std::string& output)
{
    auto encoded = value.dump(-1, ' ', false, Json::error_handler_t::replace);
    if (encoded.size() > max_message_bytes) {
        output.clear();
        return false;
    }
    output = std::move(encoded);
    return true;
}

bool read_json(std::string_view text, Json& output)
{
    return read_json(text, output, max_message_bytes);
}

bool read_json(std::string_view text, Json& output, size_t max_bytes)
{
    if (text.empty() || text.size() > max_bytes) { return false; }
    // Bound nesting before the DOM parser can recurse or allocate deeply.
    size_t depth = 0;
    bool quoted = false;
    bool escaped = false;
    bool valid = true;
    for (char c : text) {
        if (quoted) {
            if (escaped) {
                escaped = false;
            } else if (c == '\\') {
                escaped = true;
            } else if (c == '"') {
                quoted = false;
            }
        } else if (c == '"') {
            quoted = true;
        } else if (c == '{' || c == '[') {
            if (++depth > 8) {
                valid = false;
                break;
            }
        } else if (c == '}' || c == ']') {
            if (depth == 0) {
                valid = false;
                break;
            }
            --depth;
        }
    }
    if (!valid || quoted || depth != 0) { return false; }
    // Reject duplicate names instead of silently accepting the last value.
    // Live DM session_ready has twelve top-level fields; bound key tracking too.
    std::array<std::vector<std::string>, 9> keys;
    const auto check_keys = [&](int level, Json::parse_event_t event, Json& value) {
        const auto index = static_cast<size_t>(level);
        if (event == Json::parse_event_t::object_start) { keys[index + 1].clear(); }
        if (event == Json::parse_event_t::key) {
            auto& names = keys[index];
            const auto& name = value.get_ref<const std::string&>();
            if (names.size() >= 16 || std::find(names.begin(), names.end(), name) != names.end()) {
                valid = false;
            } else {
                names.push_back(name);
            }
        }
        return valid;
    };
    output = Json::parse(text, check_keys, false);
    return valid && !output.is_discarded();
}

std::string encode_hex_bytes(std::string_view bytes)
{
    constexpr std::string_view digits = "0123456789abcdef";
    std::string out;
    out.reserve(bytes.size() * 2);
    for (const unsigned char ch : bytes) {
        out += digits[ch >> 4];
        out += digits[ch & 15];
    }
    return out;
}

bool decode_hex_bytes(std::string_view text, std::string& output)
{
    constexpr std::string_view digits = "0123456789abcdef";
    output.clear();
    if (text.size() % 2) { return false; }
    std::string bytes;
    bytes.reserve(text.size() / 2);
    for (size_t i = 0; i < text.size(); i += 2) {
        const auto a = digits.find(text[i]), b = digits.find(text[i + 1]);
        if (a == digits.npos || b == digits.npos) { return false; }
        bytes.push_back(static_cast<char>((a << 4) | b));
    }
    output = std::move(bytes);
    return true;
}

} // namespace nw::server::detail
