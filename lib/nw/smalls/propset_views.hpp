#pragma once

#include "propset_snapshot.hpp"

#include <optional>

namespace nw {
enum class ObjectTextStorage : uint8_t;
enum class AreaTileField : uint8_t;
}

namespace nw::smalls {

constexpr size_t propset_views_limit = 256;
constexpr size_t propset_views_bytes_limit = 1024 * 1024;

enum class PropsetClient : uint8_t { game = 1,
    toolset = 2,
    shared = 3 };

// Profile-owned information needs, not permissions or a second storage schema.
// Strings identify existing propset fields; shared fields are declared once.
struct PropsetViewField {
    std::string schema, field;
    PropsetClient clients = PropsetClient::shared;
    uint32_t maximum = propset_snapshot_array_limit;
    bool operator==(const PropsetViewField&) const = default;
};
struct PropsetViewDefinition {
    std::string name;
    std::vector<PropsetViewField> fields;
    uint8_t presentation_clients = 0; // 0 none, 1 game, 2 toolset, 3 both; not permission.
    bool operator==(const PropsetViewDefinition&) const = default;
};

// Explicit eligibility for raw native-domain assignment, without a required
// profile callback or dependent authored write. Never an object permission.
struct PropsetAssignmentDefinition {
    std::string schema, field;
    int32_t minimum = INT32_MIN, maximum = INT32_MAX;
    bool operator==(const PropsetAssignmentDefinition&) const = default;
};

struct TileIntegerDomain {
    int32_t minimum = INT32_MIN, maximum = INT32_MAX;
    bool operator==(const TileIntegerDomain&) const = default;
};
// Cold profile input. Native storage selectors never appear in public metadata.
struct TileFieldDefinition {
    std::string schema, field;
    AreaTileField storage = static_cast<AreaTileField>(255);
    std::optional<TileIntegerDomain> domain;
};
// Explicit native authored-text eligibility, never a read key or owner grant.
// Schema/field names are required only for scalar propset TextRef storage.
struct TextAssignmentDefinition {
    std::string name;
    ObjectTextStorage storage{};
    std::string schema, field;
    bool operator==(const TextAssignmentDefinition&) const = default;
};

// Generation-local authored read sources. These are not edit eligibility or
// peer grants. A source index is meaningful only with its Runtime generation.
struct ProfileTextSource {
    std::string schema, field;
    ObjectTextStorage storage{};
    ObjectType object_type = ObjectType::invalid;
    TypeID propset_type{};
    uint32_t field_index = UINT32_MAX;
};

// <=256 unique named views, <=4096 field rows total, <=1 MiB owned capacity.
// Empty batch is valid; empty views, invalid text/masks/bounds and duplicates
// within a view reject. No Runtime, native objects or permissions are consulted.
bool validate_propset_views(std::span<const PropsetViewDefinition> input, std::string& error);

// 0..4096 unique schema/field pairs; identifiers contain 1..256 UTF-8 bytes
// without NUL. Rows and string capacities total <=1 MiB. No field lookup,
// native mutation or permission is implied; the host binds exported names.
bool validate_propset_assignments(std::span<const PropsetAssignmentDefinition> input, std::string& error);

// 0..4096 unique named declarations, <=1 MiB owned rows/string capacities.
// Names use 1..256 strict UTF-8 bytes without NUL. Direct storage forbids
// schema/field names. Native reflection and alias checks belong to compilation.
bool validate_text_assignments(std::span<const TextAssignmentDefinition> input, std::string& error);

} // namespace nw::smalls
