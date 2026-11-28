#pragma once

#include "../objects/ObjectHandle.hpp"

#include <string>
#include <vector>

namespace nw::server {

constexpr size_t object_text_fields_limit = 128;
constexpr size_t object_text_limit = 16 * 1024;
constexpr size_t object_text_rows_limit = 4096;
constexpr size_t object_text_bytes_limit = 1024 * 1024;

// Shared property identities, independent of the requesting UI or persistence
// policy. These numeric codes also retain workspace protocol v1 compatibility.
enum class ObjectTextField : uint8_t { area_name = 1,
    creature_first_name = 2,
    creature_last_name = 3 };

struct ObjectTextRow {
    ObjectHandle object{};
    ObjectTextField field = ObjectTextField::area_name;
    uint64_t version = 0; // Expected in commands, authoritative in snapshots/effects.
    uint32_t language = 0;
    bool feminine = false;
    bool present = true;
    std::string text;
    bool operator==(const ObjectTextRow&) const = default;
};
struct ObjectStrrefRow {
    ObjectHandle object{};
    ObjectTextField field = ObjectTextField::area_name;
    uint64_t version = 0;
    uint32_t strref = UINT32_MAX;
    bool operator==(const ObjectStrrefRow&) const = default;
};
// Syntax only. Live-object resolution, target scope, ownership, capabilities and
// game rules remain authoritative admission checks, including console callers.
inline bool valid_object_text_field(ObjectHandle object, ObjectTextField field)
{
    if (object.id == object_invalid || object.version == ObjectHandle::max_version) { return false; }
    if (field == ObjectTextField::area_name) { return object.type == ObjectType::area; }
    if (field == ObjectTextField::creature_first_name || field == ObjectTextField::creature_last_name) { return object.type == ObjectType::creature; }
    return false;
}

} // namespace nw::server
