#pragma once

#include "area_tile_edits.hpp"
#include "browser_authoring.hpp"

#include <nw/server/view_protocol.hpp>

namespace nw::toolset {

// One released gesture owns one visual lease. Correlate its outcome instead of
// treating an older committed edit as evidence that this preview should stay.
struct BrowserTilePreview {
    uint64_t publication = 0, resource_generation = 0, capture = 0;
    std::optional<server::WorkspaceRequest> submitted;
};
bool retain_browser_tile_preview(const BrowserAuthoring& authoring, BrowserTilePreview& preview);

// Received grid + explicit profile declarations -> owned queued assignments.
// <=10 declarations, 1..2048 sorted unique source rows, <=2048 changed fields.
// Publication is the displayed scene generation. No native reads or authority.
// Failure preserves output; a no-op succeeds with an empty rows buffer.
bool build_browser_tile_edits(const server::AreaViewSnapshot& source,
    std::span<const smalls::TileFieldDefinition> declarations, const AreaTileEditBatch& edits,
    uint64_t publication, BrowserTileEdit& output, std::string& error);

// Profile SET hooks on changed, explicitly targeted cells -> sorted unique
// removal targets. Received poses only; no native lookup. <=128 output members.
// Invalid/stale rows or excessive output preserve the previous output.
bool build_browser_tile_removals(const server::AreaViewSnapshot& source,
    const Tileset& tileset, std::span<const uint32_t> targets, const AreaTileEditBatch& edits,
    std::vector<server::WorkspaceAreaMemberGrant>& output, std::string& error);

} // namespace nw::toolset
