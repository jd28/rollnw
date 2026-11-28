#pragma once

#include "../i18n/Language.hpp"
#include "ObjectHandle.hpp"

#include <span>
#include <string>
#include <vector>

namespace nw {

constexpr size_t object_inspection_batch_limit = 16;
constexpr size_t object_inspection_rows_limit = 128; // Includes inserted group headings.
constexpr size_t object_inspection_text_limit = 16 * 1024;
constexpr size_t object_inspection_bytes_limit = 1024 * 1024;

enum class ObjectInspectionSurface : uint8_t { details,
    creature_sheet };

struct ObjectInspectionSelection {
    ObjectHandle object{};
    ObjectInspectionSurface surface = ObjectInspectionSurface::details;
    LanguageID language = LanguageID::english;
    bool operator==(const ObjectInspectionSelection&) const = default;
};
struct ObjectInspectionRow {
    std::string group, label, value;
    bool operator==(const ObjectInspectionRow&) const = default;
};
struct ObjectInspection {
    ObjectInspectionSelection selection;
    std::vector<ObjectInspectionRow> rows;
    bool operator==(const ObjectInspection&) const = default;
};

// Profile-selected information, using the same read-only row vocabulary.
// Names are explicit profile keys, not native feature IDs. Client is exactly
// one audience (1=game, 2=toolset), never a permission grant.
struct NamedInspectionSelection {
    ObjectHandle object{};
    std::string view;
    uint8_t client = 1;
    LanguageID language = LanguageID::english;
    bool operator==(const NamedInspectionSelection&) const = default;
};
struct NamedInspection {
    NamedInspectionSelection selection;
    std::vector<ObjectInspectionRow> rows;
    bool operator==(const NamedInspection&) const = default;
};

// Owned read-only presentation data, not a native replica or edit target. No
// propset/field/TextRef indices. Syntax/budget checks only: callers establish
// authority, freshness and language-resource readiness before publication.
// Duplicate selections, malformed UTF-8/NUL, unknown tags and exceeded bounds
// reject without mutation. Native objects/services are never consulted.
bool valid_object_inspection_selection(const ObjectInspectionSelection& input) noexcept;
bool validate_object_inspections(std::span<const ObjectInspection> input, std::string& error);
// Same row/batch/storage bounds; view names additionally require 1..256 UTF-8
// bytes without NUL. Syntax only: host checks declaration, scope and generation.
bool valid_named_inspection_selection(const NamedInspectionSelection& input) noexcept;
bool validate_named_inspections(std::span<const NamedInspection> input, std::string& error);

} // namespace nw
