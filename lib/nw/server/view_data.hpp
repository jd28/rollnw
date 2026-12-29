#pragma once

#include "../objects/Area.hpp"
#include "../objects/ObjectComponentSystem.hpp"
#include "../objects/ObjectDisplay.hpp"

#include <array>
#include <string>
#include <vector>

namespace nw::server {

constexpr size_t view_batch_limit = 16;
constexpr size_t view_bytes_limit = 16 * 1024 * 1024;
constexpr size_t view_cells_limit = 65536;
constexpr size_t view_objects_limit = 4096;
constexpr size_t view_models_limit = 16384;
constexpr size_t view_points_limit = 65536;

struct ViewRange {
    uint32_t first = 0, count = 0;
    bool operator==(const ViewRange&) const = default;
};
struct ViewModel {
    bool operator==(const ViewModel&) const = default;
    std::string model, plt_texture, attach_to, attach_from;
    int32_t kind = 0, slot = -1, part = 0, source_part = 0, model_part = 0;
    uint32_t flags = 0, plt_color_mask = 0;
    PltColors plt_colors{};
};
struct ViewObject {
    bool operator==(const ViewObject&) const = default;
    ObjectHandle object{};
    glm::vec3 position{0.0f}, orientation{0.0f}, scale{1.0f};
    ViewRange models, lights;
    int32_t appearance = -1, body_variant = 0, ground_rotation = 0;
    uint32_t base_plt_color_mask = 0;
    PltColors base_plt_colors{};
    std::string hold_animation;
};
struct ViewToolsetObject {
    bool operator==(const ViewToolsetObject&) const = default;
    uint32_t object = 0; // Index into ViewArea::objects, not another identity.
    ViewRange points, spawns;
    uint32_t sound = UINT32_MAX;
    float highlight_height = 0.0f;
    std::string visual_error;
};
struct ViewToolset {
    bool operator==(const ViewToolset&) const = default;
    std::vector<ViewToolsetObject> objects; // Sparse, increasing object indices.
    std::vector<glm::vec3> points;
    std::vector<ObjectSpawnPoint> spawns;
    std::vector<ObjectSoundDisplay> sounds;
};

// Selected object display rows; no tile grid or area environment. All ranges
// index these owned buffers. Shared by game and toolset membership updates.
struct ViewObjectRows {
    std::vector<ViewObject> objects;
    std::vector<ViewModel> models;
    std::vector<ObjectVisualLight> lights;
    ViewToolset toolset;
    bool operator==(const ViewObjectRows&) const = default;
};

// Shared game/toolset display values. The authority chooses authorized interest;
// inclusion here never grants permission to see a hidden object or edit it.
// Every string is owned. Native pointers, document IDs, storage and personal
// history do not enter these rows. Asset resolution follows complete decoding.
struct ViewArea {
    bool operator==(const ViewArea&) const = default;
    ObjectHandle area{};
    int32_t width = 0, height = 0;
    AreaFlags flags = AreaFlags::none;
    AreaWeather weather;
    std::vector<WeatherKey> weather_track;
    std::string tileset;
    std::vector<AreaTile> tiles;
    std::vector<ViewObject> objects;
    std::vector<ViewModel> models;
    std::vector<ObjectVisualLight> lights;
    std::vector<uint8_t> interaction_flags; // Optional, parallel to objects (nw::object_interact_*); empty retains v1/v2 wire bytes.
    ViewToolset toolset;                    // Optional, separately requested/authorized extension.
    std::vector<std::string> item_names;    // Optional game display names in ground item order.
};

struct WorkspaceInventorySelection {
    ObjectHandle owner{}; // Creature, Item or Placeable.
    uint8_t page = 0;
    bool operator==(const WorkspaceInventorySelection&) const = default;
};
struct WorkspaceInventoryCell {
    ObjectHandle item{};
    uint32_t source_index = 0; // Absolute index in the owner's native inventory.
    uint8_t row = 0, column = 0, width = 0, height = 0;
    bool infinite = false;
    bool operator==(const WorkspaceInventoryCell&) const = default;
};
struct WorkspaceInventoryPage {
    uint64_t world = 0;
    WorkspaceInventorySelection selection;
    uint8_t page_count = 0, row_count = 0, column_count = 0; // All zero: no native grid, selection 0 and no cells.
    std::array<ObjectHandle, 18> equipment{};                // Only Creature owners populate slots.
    std::vector<WorkspaceInventoryCell> items;               // Selected page, native source order.
    bool operator==(const WorkspaceInventoryPage&) const = default;
};

struct WorkspaceItemIconLayer {
    std::string resource, fallback; // Owned copies; native Resrefs borrow the string service.
    PltColors plt_colors{};
    int32_t part = 0;
    uint8_t flags = 0;
};
struct WorkspaceItemIcon {
    ObjectHandle item{};
    ViewRange layers; // Index range into WorkspaceItemIcons::layers.
};
struct WorkspaceItemIcons {
    uint64_t world = 0;
    uint8_t variant = 0;
    std::vector<WorkspaceItemIcon> items;
    std::vector<WorkspaceItemIconLayer> layers;
};

} // namespace nw::server
