#pragma once

#include "workspace_authoring.hpp"
#include "workspace_protocol.hpp"

#include <span>
#include <string>

namespace nw::server {

// Cold owner-thread batch transform for Area and Blueprint file/catalog lifecycle
// operations (area.create, area.delete, blueprint.create/save_as/update,
// blueprint.references scan/apply/cancel/restore, and preview test actor in
// rollnw.json). Flushes dirty authoring documents before mutating catalog
// topology, refreshes the module container/registry once per batch, updates
// BrowserCatalog and CatalogViews, and broadcasts resource_patch revisions to
// connected peers. Out-of-range, colliding, or stale inputs reject explicitly
// with rollback and leave catalog/filesystem unchanged.
bool execute_workspace_lifecycles(WorkspaceAuthoring& owner,
    std::span<const WorkspaceLifecycleRequest> input,
    std::span<WorkspaceLifecycleReply> output,
    std::string& error);

} // namespace nw::server
