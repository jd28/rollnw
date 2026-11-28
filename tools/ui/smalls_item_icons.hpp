#pragma once

#include "rml_generated_texture.hpp"

#include <nw/objects/ObjectHandle.hpp>

#include <span>
#include <string>
#include <vector>

namespace nw {
struct ObjectItemIconLayer;
}
namespace nw::server {
struct WorkspaceItemIcons;
}

namespace nw::toolset {

struct ItemIconTextureCache {
    uint64_t resource_generation = 0;
    std::vector<RmlGeneratedTexture> textures;
    // Owned source names still referenced by retained external presentations.
    // Preserve their existing pixels across composition/registry publication;
    // the owner releases these names when those immutable rows are retired.
    std::vector<std::string> retained_sources;
};

// Sources are aligned one-for-one with items. Empty sources mean the
// materialized Smalls protocol or its resources could not provide an icon.
struct ItemIconBatch {
    std::vector<std::string> sources;
    uint32_t missing_count = 0;
    bool protocol_valid = true;
    std::string diagnostic;
};

// Resolved display batch: one layer count per item, with contiguous layers in
// item order. Counts are 0..6 and sum exactly to layers.size(); zero means the
// item has no icon rows. Invalid structure rejects before changing output/cache.
// Resources come from the already installed ResourceManager. No object lookup.
bool build_item_icon_images(std::span<const uint8_t> layer_counts,
    std::span<const ObjectItemIconLayer> layers, ItemIconTextureCache& cache,
    ItemIconBatch& output, std::string& error);

// Complete server-selected layer batch; converts only names/layout, then uses
// the same local resource compositor. Invalid structure preserves cache/output.
bool build_item_icon_images(const server::WorkspaceItemIcons& icons,
    ItemIconTextureCache& cache, ItemIconBatch& output, std::string& error);

// Local-object adapter; the resolved overload owns all image composition.
void build_item_icon_images(
    uint8_t variant,
    std::span<const ObjectHandle> items,
    ItemIconTextureCache& cache,
    ItemIconBatch& output);

} // namespace nw::toolset
