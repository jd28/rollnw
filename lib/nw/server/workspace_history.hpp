#pragma once

#include "object_history.hpp"
#include "workspace_operations.hpp"

namespace nw::server {

// One prepared mixed edit owns one RNOP capture/encoding shared by checkpoint
// preparation and durable recovery. History payloads remain independent of journal
// truncation; they describe this live native lifetime, not restartable undo.
struct WorkspaceHistoryChanges {
    WorkspaceObjectOperations operations;
    std::string encoded_operations;
    std::vector<WorkspaceHistoryMutation> history;
};

// Pure preparation for one atomic batch: captures/encodes RNOP once, then emits
// the exact selected insertion/replacement, metadata rebases and removals. No-op
// batches return empty outputs. Existing primitive order is reused; localized and
// StrRef/plain-string columns retain their original effect order. No native/source/file writes.
// <=129 history mutations, <=64 MiB supplied before/after metadata plus inverse;
// metadata <=1 MiB/row, inverse <=32 MiB/row, RNOP <=4 MiB. Store additionally
// validates its resulting retained quotas. Failure preserves the entire output.
// Keep the prepared history's exclusive owner-thread interval through acceptance
// and publication. Owned output may outlive the token but cannot authorize edits.
bool prepare_workspace_history(smalls::Runtime& runtime, const PropsetBindings& propsets,
    const TextBindings& texts, std::span<const WorkspaceDocumentIdentities> identities,
    const ObjectHistory& history, const PreparedObjectHistory& prepared,
    WorkspaceHistoryChanges& output, std::string& error, const TileBindings* tiles = nullptr);

// Cold lifetime retirement: <=128 distinct existing logical references across
// streams, <=64 MiB metadata. Needs no native objects, source identities or Runtime;
// permits exact retirement after native eviction. Missing/duplicate references
// reject atomically. Publish native expiry only after durable retirement succeeds.
bool prepare_workspace_history_retirements(const ObjectHistory& history,
    std::span<const ObjectHistoryReference> input, std::vector<WorkspaceHistoryRetirement>& output,
    std::string& error);

// Stored encode-only envelopes (little endian, no native C++ layout):
// RNHS v1 events (116-byte fixed header):
//   magic("RNHS")/u16 version(1)/u16 zero;
//   u64 world/schema/runtime/stream/operation/transition;
//   u8 phase + 7 zero bytes;
//   13 u32 counts (primitives, localized, strrefs, strings, spatial, spawns,
//   variables, placements, tiles, memberships, arrays, dependencies, records);
//   then matching u64 active guards in exact partition order (primitives in
//   canonical order; other partitions in original effect order).
// RNHI v1 inverse (64-byte fixed header):
//   magic("RNHI")/u16 version(1)/u16 zero; u32 RNOP byte length;
//   13 u32 counts (same order as RNHS);
//   RNOP v1 bytes; then matching u64 before-version columns in exact partition
//   order. RNOP carries both value sides; after-version is before + 1.
// Runtime undo uses ObjectHistory and current grants/ledgers; these payloads must
// never be routed through recovery preparation as an undo authorization.

} // namespace nw::server
