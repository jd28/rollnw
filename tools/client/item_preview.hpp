#pragma once

#include "../ui/smalls_item_icons.hpp"
#include "object_document.hpp"

namespace Rml {
class ElementDocument;
}

namespace nw::toolset {
struct InventoryViewSnapshot;

// One displayed workbench owns one preview tree. The real Item and Creature
// are borrowed identities; neither can become owned by the mannequin.
struct ItemPreviewState {
    ObjectHandle item{};
    ObjectHandle source{};
    ObjectDocument mannequin;
    ItemIconTextureCache icons;
    std::string icon;
    std::string diagnostic;
    uint64_t mutation_epoch = 0;
    uint64_t resource_generation = 0;
    uint64_t service_generation = 0;
    uint64_t revision = 0;
    uint64_t inventory_publication = 0;
    uint64_t received_scene = 0; // Separate server Item viewport; never a native handle.
    int32_t gender = -1;
    int32_t displayed_gender = 0;
    bool armor = false;
    bool dirty = true;
    bool dragging = false;
    bool external = false;

    [[nodiscard]] ObjectHandle preview_object() const noexcept
    {
        return external ? ObjectHandle{} : armor ? mannequin.object()
                                                 : item;
    }
    [[nodiscard]] bool has_3d_preview() const noexcept
    {
        return external ? received_scene != 0 : preview_object().type != ObjectType::invalid;
    }
};

// Cold singleton refresh. Invalid/stale identities clear the preview. Errors
// are retained until inputs change; unchanged frames do no serialization work.
bool refresh_item_preview(ItemPreviewState& state, ObjectHandle item,
    ObjectHandle source, uint64_t mutation_epoch);
// One displayed preview consumes an already installed page batch. Copies only
// the selected generated source; cache pixels remain owned by the inventory.
// Caller retains/fences that page and cache, clearing on root invalidation.
// Published pixels have the page/cache lifetime, including across unrelated
// model-resource publications; a changed icon cache generation invalidates them.
// External identities never enter the native model or mannequin adapter.
bool refresh_inventory_item_preview(ItemPreviewState& state, ObjectHandle item,
    const InventoryViewSnapshot& inventory, const ItemIconTextureCache& cache,
    uint64_t publication);
// Sole visible preview over a received generated source. Same cache/service
// fences as inventory selection; caller retains the admitted source and pixels.
bool refresh_received_item_preview(ItemPreviewState& state, ObjectHandle item, ObjectHandle owner,
    std::string_view source, const ItemIconTextureCache& cache, uint64_t publication);
bool select_item_preview_gender(ItemPreviewState& state, ObjectHandle item, int32_t gender);
void hydrate_item_preview(Rml::ElementDocument* document, const ItemPreviewState& state);

} // namespace nw::toolset
