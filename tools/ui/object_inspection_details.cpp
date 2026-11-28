#include "smalls_object_properties.hpp"

#include <algorithm>

namespace nw::toolset {
namespace {
PropertyTextSlice append_text(std::string_view value, std::string& output)
{
    // The validated batch bounds all source text below the slice range.
    static_assert(object_inspection_bytes_limit < UINT32_MAX);
    const PropertyTextSlice slice{static_cast<uint32_t>(output.size()), static_cast<uint32_t>(value.size())};
    output.append(value);
    return slice;
}

} // namespace

std::string_view ObjectDetailsSnapshot::text_view(PropertyTextSlice slice) const noexcept
{
    if (slice.offset > text.size() || slice.length > text.size() - slice.offset) {
        return {};
    }
    return std::string_view{text}.substr(slice.offset, slice.length);
}

bool build_inspection_details(std::span<const ObjectInspection> input,
    std::span<ObjectDetailsSnapshot> output, std::string& error)
{
    error.clear();
    if (input.size() != output.size()) {
        error = "Inspection presentation capacity mismatch";
        return false;
    }
    if (!validate_object_inspections(input, error)) { return false; }
    try {
        std::vector<ObjectDetailsSnapshot> staged(input.size());
        for (size_t i = 0; i < input.size(); ++i) {
            auto& view = staged[i];
            view.object = input[i].selection.object;
            view.external = true;
            std::string_view group;
            for (const auto& row : input[i].rows) {
                if (row.group != group) {
                    view.rows.push_back({.kind = ObjectDetailsRowKind::section,
                        .label = append_text(row.group, view.text)});
                    group = row.group;
                }
                view.rows.push_back({.label = append_text(row.label, view.text),
                    .value = append_text(row.value, view.text)});
            }
            view.status = ObjectDetailsStatus::ready;
        }
        std::ranges::move(staged, output.begin());
        return true;
    } catch (const std::exception& ex) {
        error = ex.what();
        return false;
    }
}

} // namespace nw::toolset
