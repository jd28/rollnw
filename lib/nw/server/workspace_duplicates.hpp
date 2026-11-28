#pragma once

#include "workspace_insertions.hpp"

namespace nw::server {
// 1..128 unique captured members in one Area. Caller first authorizes both source
// and destination and pins the accepted sources for an exclusive owner interval.
// Rechecks exact capture; regenerates UUIDs, reconstructs and applies profile
// placement to detached copies, and preserves source extensions in final archives.
// <=4 MiB RNOP, <=100000 owned nodes, native instance formats only. No membership,
// history, scope grant or durable acceptance. Failure preserves previous output.
// Admission must still check destination collisions, insertion policy and budgets.
bool prepare_workspace_area_duplicates(ObjectManager&, uint64_t world,
    const WorkspaceCheckpointSources&, std::span<const WorkspaceAreaMemberArchive>,
    PreparedWorkspaceInsertions&, std::string& error, AdmissionFailure* failure = nullptr);
} // namespace nw::server
