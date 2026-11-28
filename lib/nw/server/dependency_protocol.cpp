#include "dependency_protocol.hpp"

#include "protocol.hpp"
#include "protocol_json.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>

namespace nw::server {
namespace {
using Json = nlohmann::json;

bool valid_name(std::string_view name)
{
    return !name.empty() && name.size() <= module_dependency_name_limit
        && name != "." && name != ".."
        && std::ranges::none_of(name, [](unsigned char c) {
               return c < 32 || c == 127 || c == '/' || c == '\\' || c == ':';
           });
}

bool read(const Json& value, ModuleDependencyMessage& output)
{
    uint32_t version = 0;
    if (!detail::fields(value, {"version", "kind", "world", "haks", "tlk"})
        || !detail::number(value["version"], version) || version != protocol_version
        || value["kind"] != "module_dependencies"
        || !detail::identity(value["world"], output.world) || !output.world
        || !value["haks"].is_array() || value["haks"].size() > module_hak_limit
        || !value["tlk"].is_string()) { return false; }
    for (const auto& hak : value["haks"]) {
        if (!hak.is_string() || !valid_name(hak.get_ref<const std::string&>())) { return false; }
        output.haks.push_back(hak.get<std::string>());
    }
    output.tlk = value["tlk"].get<std::string>();
    return output.tlk.empty() || valid_name(output.tlk);
}
} // namespace

bool encode_module_dependencies(std::span<const ModuleDependencyMessage> input,
    std::span<std::string> output)
{
    if (input.size() != output.size()) { return false; }
    bool valid = true;
    for (size_t i = 0; i < input.size(); ++i) {
        output[i].clear();
        const auto& message = input[i];
        if (!message.world || message.haks.size() > module_hak_limit
            || std::ranges::any_of(message.haks, [](const auto& name) { return !valid_name(name); })
            || (!message.tlk.empty() && !valid_name(message.tlk))) {
            valid = false;
            continue;
        }
        if (!detail::write({{"version", protocol_version}, {"kind", "module_dependencies"},
                               {"world", std::to_string(message.world)}, {"haks", message.haks}, {"tlk", message.tlk}},
                output[i])) {
            valid = false;
        }
    }
    return valid;
}

bool decode_module_dependencies(std::span<const std::string_view> input,
    std::span<ModuleDependencyMessage> output)
{
    if (input.size() != output.size()) { return false; }
    bool valid = true;
    for (size_t i = 0; i < input.size(); ++i) {
        output[i] = {};
        Json value;
        ModuleDependencyMessage decoded;
        if (detail::read_json(input[i], value) && read(value, decoded)) {
            output[i] = std::move(decoded);
        } else {
            valid = false;
        }
    }
    return valid;
}
} // namespace nw::server
