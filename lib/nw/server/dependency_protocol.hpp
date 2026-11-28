#pragma once

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace nw::server {

constexpr size_t module_hak_limit = 128;
constexpr size_t module_dependency_name_limit = 128;

struct ModuleDependencyMessage {
    uint64_t world = 0;
    std::vector<std::string> haks;
    std::string tlk; // empty means no custom TLK; companion handling belongs to Strings
};

// First authenticated world response for every role. Owned decoded names feed
// existing resource APIs directly; no server filesystem paths cross the wire.
// World is nonzero, HAK order is preserved, names/count/message size are bounded.
// Invalid rows clear their outputs; batch capacity mismatch does not modify them.
bool encode_module_dependencies(std::span<const ModuleDependencyMessage> input,
    std::span<std::string> output);
bool decode_module_dependencies(std::span<const std::string_view> input,
    std::span<ModuleDependencyMessage> output);

} // namespace nw::server
