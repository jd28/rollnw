#include "ObjectList.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <stdexcept>
#include <tuple>

namespace nw {

bool valid_object_list_selection(const ObjectListSelection& input) noexcept
{
    const bool owner_matches = (input.surface == ObjectListSurface::store_inventory && input.owner.type == ObjectType::store)
        || (input.surface == ObjectListSurface::encounter_spawns && input.owner.type == ObjectType::encounter)
        || (input.surface == ObjectListSurface::sound_resources && input.owner.type == ObjectType::sound)
        || (input.surface == ObjectListSurface::item_properties && input.owner.type == ObjectType::item);
    return input.owner.id != object_invalid && input.owner.version != ObjectHandle::max_version
        && owner_matches
        && !Language::to_string(input.language).empty()
        && input.first <= INT32_MAX && input.count > 0 && input.count <= object_list_page_limit;
}

bool validate_object_lists(std::span<const ObjectListPage> input, std::string& error)
{
    error.clear();
    try {
        const auto require = [](bool condition, const char* message) { if (!condition) { throw std::runtime_error(message); } };
        require(input.size() <= object_list_batch_limit, "Object list batch exceeds limit");
        size_t bytes = input.size_bytes();
        const auto account = [&](size_t count, size_t width) {
            require(count <= (object_list_bytes_limit - bytes) / width, "Object list storage exceeds limit");
            bytes += count * width;
        };
        std::vector<std::tuple<uint64_t, ObjectListSurface, LanguageID, uint32_t, uint32_t>> selections;
        for (const auto& page : input) {
            const auto& selection = page.selection;
            require(valid_object_list_selection(selection), "Invalid object list selection");
            selections.emplace_back(selection.owner.to_ull(), selection.surface, selection.language, selection.first, selection.count);
            require(page.total <= INT32_MAX && selection.first <= page.total, "Invalid object list range");
            require(page.rows.size() == std::min(selection.count, page.total - selection.first), "Object list page is incomplete");
            account(page.rows.capacity(), sizeof(ObjectListRow));
            const bool has_members = selection.surface == ObjectListSurface::store_inventory;
            const auto columns = object_list_columns(selection.surface);
            std::vector<uint64_t> members;
            for (const auto& row : page.rows) {
                require(selection.surface == ObjectListSurface::item_properties
                        ? (row.enabled_mask & 1) && !(row.enabled_mask & ~15u)
                        : row.enabled_mask == 0,
                    "Invalid object list cell availability");
                if (has_members) {
                    require(row.member.type == ObjectType::item && row.member.id != object_invalid
                            && row.member.version != ObjectHandle::max_version,
                        "Invalid object list member");
                    members.push_back(row.member.to_ull());
                } else {
                    require(row.member == ObjectHandle{}, "Unexpected value list member");
                }
                require(std::ranges::all_of(std::span{row.cells}.subspan(columns), [](const auto& text) { return text.empty(); }),
                    "Unexpected unused object list cells");
                for (const auto& text : row.cells) {
                    require(text.size() <= object_list_text_limit && text.find('\0') == text.npos, "Invalid object list text size or NUL");
                    account(text.capacity(), 1);
                    account(1, 1);
                    (void)nlohmann::json(text).dump(); // Existing strict UTF-8 validator.
                }
            }
            std::ranges::sort(members);
            require(std::ranges::adjacent_find(members) == members.end(), "Repeated object list member");
        }
        std::ranges::sort(selections);
        require(std::ranges::adjacent_find(selections) == selections.end(), "Repeated object list selection");
        return true;
    } catch (const std::exception& ex) {
        error = ex.what();
        return false;
    }
}

} // namespace nw
