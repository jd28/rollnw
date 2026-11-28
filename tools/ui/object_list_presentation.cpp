#include "object_list_presentation.hpp"

#include <algorithm>

namespace nw::toolset {

bool build_object_list_presentations(std::span<const ObjectListPage> input,
    std::span<ObjectListPresentation> output, std::string& error)
{
    error.clear();
    if (input.size() != output.size()) {
        error = "Object list presentation capacity mismatch";
        return false;
    }
    if (!validate_object_lists(input, error)) { return false; }
    try {
        std::vector<ObjectListPresentation> staged(input.size());
        for (size_t i = 0; i < input.size(); ++i) {
            auto& page = staged[i];
            page.selection = input[i].selection;
            page.total = input[i].total;
            page.items.reserve(input[i].rows.size());
            const bool has_members = page.selection.surface == ObjectListSurface::store_inventory;
            const auto columns = object_list_columns(page.selection.surface);
            for (size_t j = 0; j < input[i].rows.size(); ++j) {
                const auto& row = input[i].rows[j];
                page.items.push_back({.key = std::to_string(has_members ? row.member.to_ull() : page.selection.first + j),
                    .cells = row.cells,
                    .cell_count = columns,
                    .enabled_mask = page.selection.surface == ObjectListSurface::item_properties
                        ? row.enabled_mask
                        : static_cast<uint8_t>((1u << columns) - 1)});
            }
        }
        std::ranges::move(staged, output.begin());
        return true;
    } catch (const std::exception& ex) {
        error = ex.what();
        return false;
    }
}

} // namespace nw::toolset
