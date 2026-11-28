#pragma once

#include <nw/server/view_interest.hpp>

#include <algorithm>

namespace record_test {
using namespace nw;
using namespace nw::server;

inline PropsetManifest manifest()
{
    using smalls::DataValueType;
    return {7, 9, {}, {{"readings", {}, 0, {3, "alternate.Readings", {{"label", "string", "string", DataValueType::string}, {"samples", "float[2]", "float", DataValueType::floating, true, 2}, {"active", "bool", "bool", DataValueType::boolean}, {"count", "int", "int", DataValueType::integer}, {"asset", "resref", "resref", DataValueType::resref}}, {"channel", "mode"}}}}};
}

inline ViewInterestMessage request()
{
    ViewInterestMessage result{ViewInterestOp::open, {ViewKind::information_records, {7, 0, 0}}, 2,
        {ObjectID{1}, ObjectType::area, 2}};
    result.source_sequence = 3;
    result.propset_generation = 9;
    result.manifest_subscription = 1;
    result.catalogue_generation = 11;
    result.records = {{result.area, 1, 2, {-7, 42}}};
    return result;
}

inline InformationRecordsView values(uint32_t rows = 129, size_t text_size = 8)
{
    const auto open = request();
    InformationRecordsView result{{7, 2, 3}, open.area, 9, 1, 11,
        {{open.records[0], rows, {}}}};
    for (uint32_t first = 0; first < rows || result.results[0].pages.empty(); first += smalls::record_snapshot_page_limit) {
        auto& page = result.results[0].pages.emplace_back();
        const auto count = std::min(smalls::record_snapshot_page_limit, rows - first);
        for (uint32_t i = 0; i < count; ++i) {
            page.strings.emplace_back(text_size, 'a' + i % 26);
            page.reals.insert(page.reals.end(), {float(first + i), -1.25f});
            page.booleans.push_back(i % 2);
            page.integers.push_back(-int32_t(first + i));
        }
        page.strings.insert(page.strings.end(), count, "selected_asset");
    }
    return result;
}
} // namespace record_test
