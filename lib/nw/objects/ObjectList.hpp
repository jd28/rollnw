#pragma once

#include "../i18n/Language.hpp"
#include "ObjectHandle.hpp"

#include <array>
#include <span>
#include <string>
#include <vector>

namespace nw {

constexpr size_t object_list_batch_limit = 16;
constexpr uint32_t object_list_page_limit = 128;
constexpr size_t object_list_text_limit = 16 * 1024;
constexpr size_t object_list_bytes_limit = 1024 * 1024;

enum class ObjectListSurface : uint8_t { store_inventory = 1,
    encounter_spawns = 2,
    sound_resources = 3,
    item_properties = 4 };

// Structural presentation width; labels and values remain selected-profile policy.
constexpr uint8_t object_list_columns(ObjectListSurface surface) noexcept
{
    switch (surface) {
    case ObjectListSurface::store_inventory:
    case ObjectListSurface::item_properties:
        return 4;
    case ObjectListSurface::encounter_spawns:
        return 3;
    case ObjectListSurface::sound_resources:
        return 1;
    default:
        return 0;
    }
}

struct ObjectListSelection {
    ObjectHandle owner{};
    ObjectListSurface surface = ObjectListSurface::store_inventory;
    LanguageID language = LanguageID::english;
    uint32_t first = 0, count = object_list_page_limit;
    bool operator==(const ObjectListSelection&) const = default;
};
struct ObjectListRow {
    ObjectHandle member{}; // Item for Store; canonical invalid handle for value rows.
    // Store inventory: category, display name, resource reference, stack size.
    // Encounter spawns: resource reference, CR, single-spawn, empty.
    // Sound resources: resource reference, then three empty cells.
    // Item properties: property, subtype, parameter, cost labels.
    // Profile-produced presentation cells, never edit targets. Value row identity
    // is selection.first + row index, scoped to owner/surface/source sequence.
    std::array<std::string, 4> cells;
    uint8_t enabled_mask = 0; // Surface 4 only: bit 0 required, bits 1..3 optional. Not edit permission.
    bool operator==(const ObjectListRow&) const = default;
};
struct ObjectListPage {
    ObjectListSelection selection;
    uint32_t total = 0;
    std::vector<ObjectListRow> rows;
    bool operator==(const ObjectListPage&) const = default;
};

// In-process contract v1. Owned pages survive source/service destruction. Caller
// establishes authority and fences all pages to one sequence; this validates
// syntax/budgets only, without native objects or a resource manager. Exact page
// length is min(count, total-first); first==total is a valid empty page.
// No implied grant follows a returned member/reference. Value duplicates retain
// distinct positions; unused cells must be empty. Invalid input preserves consumers.
bool valid_object_list_selection(const ObjectListSelection& input) noexcept;
bool validate_object_lists(std::span<const ObjectListPage> input, std::string& error);

} // namespace nw
