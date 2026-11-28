#pragma once

#include "../../objects/ObjectHandle.hpp"
#include "../../resources/assets.hpp"

#include <span>
#include <vector>

namespace nw {
struct Area;
struct Gff;
}

namespace nwn1 {

// Legacy file coordinates only; never runtime identities or wire fields.
enum class AreaGffCollection : uint8_t {
    root,
    creatures,
    doors,
    encounters,
    items,
    placeables,
    sounds,
    stores,
    triggers,
    waypoints,
    inventory,
    equipment,
    store_armor,
    store_miscellaneous,
    store_potions,
    store_rings,
    store_weapons,
};
struct AreaGffObject {
    nw::Resref resref;
    uint32_t parent = UINT32_MAX, index = 0;
    nw::ObjectType type = nw::ObjectType::invalid;
    AreaGffCollection collection = AreaGffCollection::root;
    uint16_t x = 0, y = 0;
    bool infinite = false;
};
struct AreaGffLayout {
    std::vector<AreaGffObject> objects; // Breadth-first, one Area root.
    int32_t width = 0, height = 0;
};
struct AreaGffSources {
    const nw::Gff* area = nullptr;
    const nw::Gff* instances = nullptr;
    const nw::Gff* comments = nullptr;
    std::string_view path; // Optional diagnostic name, borrowed for preflight.
};
struct AreaGffLimits {
    uint32_t objects = 0, depth = 0, placed = 0, tiles = 0, entries = 0, payload_bytes = 0;
};

// Cold owner-thread batch, <=4 roots, aligned output. Sources are immutable
// borrows for the call. Object, table-work and encoded payload budgets apply across the batch;
// placed/tile/depth limits apply per Area. No native objects are allocated.
// Missing required data, invalid tables, cycles/shared ownership, reference-only
// children, invalid coordinates/slots/buckets and exceeded bounds reject.
// Atomic output owns its rows and remains valid after releasing the GFFs.
bool preflight_area_gff_objects(std::span<const AreaGffSources> input,
    AreaGffLimits limits, std::span<AreaGffLayout> output, std::string& error);

// Compare preflight outputs with unchanged live Areas on the kernel owner
// thread. Checks complete ownership, not every property value. No mutation.
bool check_area_gff_objects(std::span<const AreaGffLayout> layouts,
    std::span<const nw::Area* const> areas, std::string& error);

struct BlueprintGffSource {
    const nw::Gff* blueprint = nullptr;
    std::string_view path;
};
struct BlueprintGffLimits {
    uint32_t references = 0, entries = 0, payload_bytes = 0;
    bool operator==(const BlueprintGffLimits&) const = default;
};

// <=64 immutable blueprint GFF borrows, aligned owned reference vectors. Bounds
// apply across the batch. Validates tables before reading ownership fields; no
// native objects are allocated. References retain duplicates and native order:
// inventory, equipment slot, normalized Store bucket. Empty equipment is absent;
// malformed/inline ownership, invalid slots/coordinates and exceeded budgets
// reject atomically. Remaining budgets are consumed only on success, so successive
// batches share one bound. Caller bounds source reads; not full property validation.
bool read_blueprint_gff_references(std::span<const BlueprintGffSource> input,
    BlueprintGffLimits& limits, std::span<std::vector<nw::Resref>> output, std::string& error);

} // namespace nwn1
