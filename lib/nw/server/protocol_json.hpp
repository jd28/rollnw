#pragma once

#include <nlohmann/json_fwd.hpp>

#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <string>
#include <string_view>

namespace nw::server::detail {

bool fields(const nlohmann::json& value, std::initializer_list<std::string_view> names);
bool number(const nlohmann::json& value, uint32_t& output);
bool identity(const nlohmann::json& value, uint64_t& output);
bool read_json(std::string_view text, nlohmann::json& output);
// Bounded assembled application payloads can exceed one transport message.
// Callers choose the explicit payload bound before any DOM allocation.
bool read_json(std::string_view text, nlohmann::json& output, size_t max_bytes);
bool write(const nlohmann::json& value, std::string& output);

// Byte-array conversion only; message callers enforce their byte capacities.
std::string encode_hex_bytes(std::string_view bytes);
bool decode_hex_bytes(std::string_view text, std::string& output);

} // namespace nw::server::detail
