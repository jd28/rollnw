#pragma once

#include <nw/server/view_protocol.hpp>

namespace rule_test {
using namespace nw;
using namespace nw::server;
using namespace nw::smalls;

inline RuleCatalogueManifestView manifest()
{
    return {{7, 10, 1}, 9, {{"choices", "profile.Row", PropsetClient::shared, LanguageID::invalid, 260, {{"key", "profile.Key", "profile.Key", DataValueType::integer}, {"power", "float", "float", DataValueType::floating}, {"active", "bool", "bool", DataValueType::boolean}, {"label", "string", "string", DataValueType::string}, {"resource", "core.types.ResRef", "core.types.ResRef", DataValueType::resref}, {"lanes", "int[2]", "int", DataValueType::integer, true, 2}}}}};
}

inline RuleCataloguePagesView pages(uint32_t index = 0, bool large = false)
{
    RuleCataloguePagesView value{{7, 11 + index, 1}, 9, 10, {{1, index}}};
    auto& page = value.pages[0];
    const uint32_t count = index == 2 ? 4 : 128;
    for (uint32_t i = 0; i < count; ++i) {
        page.integers.push_back(int32_t(index * 128 + i) * 3 - 100);
    }
    for (uint32_t i = 0; i < count; ++i) {
        page.integers.push_back(int32_t(i));
        page.integers.push_back(-int32_t(i));
        page.reals.push_back(float(i) / 2);
        page.booleans.push_back(uint8_t(i % 2));
        page.strings.push_back(large ? std::string(512, char('a' + i % 20)) : "café " + std::to_string(i));
    }
    for (uint32_t i = 0; i < count; ++i) {
        page.strings.push_back("icon");
    }
    return value;
}

inline std::vector<RuleCatalogueRequest> requests(const RuleCataloguePagesView& view)
{
    std::vector<RuleCatalogueRequest> result;
    for (const auto& page : view.pages) {
        result.push_back({view.context.world, view.generation, page.catalogue, page.page});
    }
    return result;
}
} // namespace rule_test
