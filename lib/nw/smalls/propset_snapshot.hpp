#pragma once

#include "../objects/ObjectAreaModuleEdits.hpp"
#include "../objects/ObjectItemPropertyEdits.hpp"
#include "../objects/ObjectItemVisualEdits.hpp"
#include "ScriptHeap.hpp"
#include "types.hpp"

#include <array>
#include <span>
#include <string>
#include <vector>

namespace nw::smalls {

inline constexpr uint32_t propset_snapshot_fields_limit = 128;
inline constexpr uint32_t propset_bindings_fields_limit = 4096;
inline constexpr uint32_t propset_snapshot_objects_limit = 16;
inline constexpr uint32_t propset_snapshot_page_limit = 128;
inline constexpr uint32_t propset_edit_elements_limit = propset_snapshot_fields_limit * propset_snapshot_page_limit;
inline constexpr uint32_t propset_snapshot_array_limit = 65536;
inline constexpr size_t propset_snapshot_bytes_limit = 1024 * 1024;

enum class PropsetPrimitive : uint8_t { integer,
    real,
    boolean,
    resref };
enum class PropsetFieldShape : uint8_t { scalar,
    fixed_array,
    dynamic_array,
    record_array };

enum class PropsetNativeStorage : uint8_t {
    propset = 0,
    item_visuals = 1,
    item_properties = 2,
    area_fields = 3,
    module_fields = 4,
};

inline constexpr std::string_view item_visuals_schema_name = "core.item.ItemVisuals";
inline constexpr std::string_view item_properties_schema_name = "core.item.ItemProperties";
inline constexpr std::string_view item_properties_field_name = "entries";
inline constexpr std::string_view item_properties_record_schema_name = "core.item.ItemProperty";
inline constexpr std::string_view area_fields_schema_name = "core.area.AreaFields";
inline constexpr std::string_view module_fields_schema_name = "core.module.ModuleFields";

struct PropsetFieldRequest {
    TypeID schema = invalid_type_id;
    uint32_t field = 0;
    PropsetNativeStorage native_storage = PropsetNativeStorage::propset;
};

bool resolve_native_propset_field(std::string_view schema, std::string_view field, PropsetFieldRequest& output) noexcept;

// Local descriptions, not a wire schema. Names and newtype identities are owned.
struct PropsetFieldDescription {
    TypeID schema = invalid_type_id;
    uint32_t field = 0;
    PropsetNativeStorage native_storage = PropsetNativeStorage::propset;
    TypeID field_type = invalid_type_id;
    TypeID element_type = invalid_type_id;
    TypeID storage_type = invalid_type_id;
    std::string schema_name;
    std::string field_name;
    std::string type_name;
    std::string element_name;
    PropsetPrimitive primitive = PropsetPrimitive::integer;
    PropsetFieldShape shape = PropsetFieldShape::scalar;
    uint32_t extent = 1; // 0 for dynamic arrays; live length belongs to the snapshot.
};

class PropsetFieldBindings {
public:
    std::span<const PropsetFieldDescription> fields() const noexcept { return fields_; }
    // Process-local Runtime identity. Never a negotiated/wire generation.
    uint64_t generation() const noexcept { return generation_; }

private:
    friend struct Runtime;
    uint64_t generation_ = 0;
    std::vector<PropsetFieldDescription> fields_;
};

struct PropsetFieldSelection {
    ObjectHandle owner;
    uint32_t binding = 0;
    uint32_t first = 0;
    uint32_t count = 1;
};

struct PropsetSnapshotField {
    ObjectHandle owner;
    uint32_t binding = 0;
    PropsetPrimitive primitive = PropsetPrimitive::integer;
    bool present = false;
    uint32_t total = 0;
    uint32_t first = 0;
    uint32_t offset = 0; // Index into the buffer selected by primitive.
    uint32_t count = 0;

    bool operator==(const PropsetSnapshotField&) const = default;
};

// Owns all values; survives object/Runtime destruction. An unselected field has
// no row. An absent propset has present=false; an empty page has present=true.
struct PropsetSnapshot {
    std::vector<PropsetSnapshotField> fields;
    std::vector<int32_t> integers;
    std::vector<float> reals;
    std::vector<uint8_t> booleans;
    std::vector<std::string> resources;
};

struct PropsetHeader;
struct Runtime;

// Ready only after complete authoritative validation. Replacement values are
// owned; native destinations are borrowed for one exclusive synchronous kernel
// owner-thread interval through publish/discard. No scripts, GC, object/schema/
// array/service changes or independently outstanding preparation may interleave
// that interval. Same-output replacement is allowed and preserves it on failure.
// Inputs and bindings need not outlive prepare. Moves transfer readiness and
// discard is inert; neither operation dereferences borrowed destinations.
class PreparedPropsetFields {
public:
    PreparedPropsetFields() = default;
    PreparedPropsetFields(const PreparedPropsetFields&) = delete;
    PreparedPropsetFields& operator=(const PreparedPropsetFields&) = delete;
    PreparedPropsetFields(PreparedPropsetFields&& other) noexcept;
    PreparedPropsetFields& operator=(PreparedPropsetFields&& other) noexcept;
    bool ready() const noexcept { return ready_; }

private:
    friend struct Runtime;
    struct Destination {
        PropsetHeader* header = nullptr;
        std::span<uint8_t> values;
        std::span<const uint8_t> replacement;
        std::span<const uint32_t> elements; // Empty for a contiguous destination.
        uint32_t field = 0;
        uint32_t stride = 0;
    };
    const Runtime* runtime_ = nullptr;
    uint64_t generation_ = 0;
    bool ready_ = false;
    uint32_t count_ = 0;
    std::array<Destination, propset_snapshot_fields_limit> destinations_{};
    std::vector<int32_t> integers_;
    std::vector<float> reals_;
    std::vector<uint8_t> booleans_;
    std::vector<uint32_t> elements_;
    PreparedObjectItemVisualFields item_visuals_;
    bool has_item_visuals_ = false;
    PreparedObjectAreaModuleFields area_module_;
    bool has_area_module_ = false;
};

// Whole flat-array replacements under the same exclusive interval as
// PreparedPropsetFields. Existing component nodes/HeapPtr aliases are retained.
// Owned buffers may outlive the Runtime; destruction never accesses destinations.
class PreparedPropsetArrays {
public:
    PreparedPropsetArrays() = default;
    PreparedPropsetArrays(const PreparedPropsetArrays&) = delete;
    PreparedPropsetArrays& operator=(const PreparedPropsetArrays&) = delete;
    PreparedPropsetArrays(PreparedPropsetArrays&& other) noexcept;
    PreparedPropsetArrays& operator=(PreparedPropsetArrays&& other) noexcept;
    bool ready() const noexcept { return ready_; }

private:
    friend struct Runtime;
    struct Destination {
        PropsetHeader* header = nullptr;
        HeapPtr array{};
        uint32_t field = 0, count = 0;
        std::vector<uint8_t> bytes;
    };
    const Runtime* runtime_ = nullptr;
    uint64_t generation_ = 0;
    bool ready_ = false;
    std::vector<Destination> destinations_;
    PreparedObjectItemPropertyArrays item_properties_;
    bool has_item_properties_ = false;
};

} // namespace nw::smalls
