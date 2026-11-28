#include "ObjectInspection.hpp"

#include "../util/error_context.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <stdexcept>
#include <tuple>

namespace nw {
namespace {
void account(size_t& bytes, size_t count, size_t width)
{
    require_with_context(bytes <= object_inspection_bytes_limit
            && count <= (object_inspection_bytes_limit - bytes) / width,
        "Inspection storage exceeds limit");
    bytes += count * width;
}
void text(size_t& bytes, const std::string& value, size_t limit = object_inspection_text_limit)
{
    require_with_context(value.size() <= limit && value.find('\0') == value.npos, "Invalid inspection text size or NUL");
    account(bytes, value.capacity(), 1);
    account(bytes, 1, 1);
    try {
        (void)nlohmann::json(value).dump(); // Existing strict UTF-8 validator.
    } catch (const std::exception& ex) {
        throw std::runtime_error(error_with_context(ex.what()));
    }
}
void rows(size_t& bytes, const std::vector<ObjectInspectionRow>& input)
{
    require_with_context(input.size() <= object_inspection_rows_limit, "Inspection row count exceeds limit");
    account(bytes, input.capacity(), sizeof(ObjectInspectionRow));
    std::string_view previous;
    size_t presented = 0;
    for (size_t i = 0; i < input.size(); ++i) {
        ERRARE("[inspection] row {}", i);
        const auto& row = input[i];
        require_with_context(!row.group.empty() && !row.label.empty(), "Empty inspection group or label");
        presented += row.group == previous ? 1 : 2;
        require_with_context(presented <= object_inspection_rows_limit, "Inspection presentation exceeds row limit");
        previous = row.group;
        text(bytes, row.group);
        text(bytes, row.label);
        text(bytes, row.value);
    }
}
} // namespace

bool valid_object_inspection_selection(const ObjectInspectionSelection& input) noexcept
{
    const auto handle = input.object;
    bool supported = false;
    switch (handle.type) {
    case ObjectType::module:
    case ObjectType::area:
    case ObjectType::creature:
    case ObjectType::item:
    case ObjectType::trigger:
    case ObjectType::placeable:
    case ObjectType::door:
    case ObjectType::waypoint:
    case ObjectType::encounter:
    case ObjectType::store:
    case ObjectType::sound:
        supported = true;
        break;
    default:
        break;
    }
    return handle.id != object_invalid && handle.version != ObjectHandle::max_version
        && supported
        && (input.surface == ObjectInspectionSurface::details
            || (input.surface == ObjectInspectionSurface::creature_sheet && handle.type == ObjectType::creature))
        && !Language::to_string(input.language).empty();
}

bool valid_named_inspection_selection(const NamedInspectionSelection& input) noexcept
{
    return valid_object_inspection_selection({input.object, ObjectInspectionSurface::details, input.language})
        && !input.view.empty() && input.view.size() <= 256 && input.view.find('\0') == input.view.npos
        && (input.client == 1 || input.client == 2);
}

bool validate_object_inspections(std::span<const ObjectInspection> input, std::string& error)
{
    ERRARE("[inspection] validate batch {} limit {}", input.size(), object_inspection_batch_limit);
    error.clear();
    try {
        require_with_context(input.size() <= object_inspection_batch_limit, "Inspection batch exceeds limit");
        size_t bytes = input.size_bytes();
        std::vector<std::tuple<uint64_t, ObjectInspectionSurface, LanguageID>> keys;
        for (const auto& view : input) {
            ERRARE("[inspection] owner {} surface {}", view.selection.object.to_ull(), uint32_t(view.selection.surface));
            require_with_context(valid_object_inspection_selection(view.selection), "Invalid inspection selection");
            keys.emplace_back(view.selection.object.to_ull(), view.selection.surface, view.selection.language);
            rows(bytes, view.rows);
        }
        std::ranges::sort(keys);
        require_with_context(std::ranges::adjacent_find(keys) == keys.end(), "Repeated inspection selection");
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool validate_named_inspections(std::span<const NamedInspection> input, std::string& error)
{
    ERRARE("[inspection] validate named batch {} limit {}", input.size(), object_inspection_batch_limit);
    error.clear();
    try {
        require_with_context(input.size() <= object_inspection_batch_limit, "Inspection batch exceeds limit");
        size_t bytes = input.size_bytes();
        std::vector<std::tuple<uint64_t, std::string_view, uint8_t, LanguageID>> keys;
        for (const auto& view : input) {
            const auto& selection = view.selection;
            ERRARE("[inspection] owner {} view '{}' client {}", selection.object.to_ull(), std::string_view{selection.view}, uint32_t(selection.client));
            require_with_context(valid_named_inspection_selection(selection), "Invalid named inspection selection");
            keys.emplace_back(selection.object.to_ull(), selection.view, selection.client, selection.language);
            text(bytes, selection.view, 256);
            rows(bytes, view.rows);
        }
        std::ranges::sort(keys);
        require_with_context(std::ranges::adjacent_find(keys) == keys.end(), "Repeated named inspection selection");
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}
} // namespace nw
