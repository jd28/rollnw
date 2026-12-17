# Server-owned Area & Blueprint lifecycle — Family 4

> **Closed 2026-12-16.** Protocol and peer tests cover create, delete, reference updates and preview actor changes. The command ledger passed. [Platform checks](../server-client-plan.md#current-verification-limits) remain separate.

## Original record

Updated 2026-11-27. Tier 2. **Implemented and verified on Linux CPU/headless network tests; graphical GPU and Windows runtime acceptance remain open.**

Parent: [server-client plan](../server-client-plan.md).

## Framing, data, and cost

- **Problem:** Move Area creation/deletion, Blueprint creation/save-as/update, Blueprint reference scanning/apply/cancel/conflict-preserving restore, and project `preview.test_actor` persistence from client-local filesystem mutations onto the authoritative server without introducing protocol version sprawl or breaking live catalog IDs/subscriptions.
- **Platform:** Single mutable kernel/VM owner on the server (`nw-server` / `rollnw-server`), GNS reliable streams (`protocol: "browser"` v1 + `protocol: "workspace"` v1), and native JSON project directories on disk.
- **Data & layout:**
  - Catalog topology uses **append-only dense IDs** (`1..N`) and explicit `"deleted"` tombstones (`size == 0`, `startup == false`) carried inside `browser_protocol` v1 `resource_patch` (`added` and `removed` optional fields). Existing catalog IDs for unrelated open tabs, `CatalogViews` roots, `ViewSubscriptions`, and `WorkspaceAuthoring` documents never renumber.
  - Lifecycle commands travel as bounded flat-row batches (`WorkspaceLifecycleRequest` / `WorkspaceLifecycleReply`, max 4 rows per batch) on `protocol: "workspace"` v1 (`lifecycle_request` / `lifecycle_reply`), keeping top-level JSON object key counts strictly `<= 11` (matching `detail::read_json`'s key-count bound).
  - Blueprint reference staging persists per-operation manifests and `.before`/`.after` snapshots with XXH3-128 content fingerprints under `.rollnw/operations/blueprints/<op_id>` for atomic rollback and conflict-preserving restore.
- **Cost:** All lifecycle actions are cold, user-initiated operations (not per-frame). Before any topology change, the server flushes dirty workspace documents (`checkpoint_workspace_authoring`), writes/deletes files atomically, calls `ResourceManager::refresh_module_resources()`, rebinds `BrowserCatalog::container` and `StaticDirectoryKey*` pointers (`rebind_browser_catalog_container`), evicts deleted/replaced roots while synchronizing `resource_generation` (`evict_workspace_authoring_documents` / `evict_catalog_documents`), and broadcasts one `resource_patch` revision barrier to all connected peers.

## Simplification pass

- **No catalog ID renumbering:** Append-only IDs + `"deleted"` tombstones removed the need for whole-catalog snapshots, tab remapping, or subscription teardown on unrelated create/delete operations.
- **Single protocol v1:** Extending `browser` v1 `resource_patch` and `workspace` v1 directly avoided any unshipped version bump or compatibility adapter.
- **Reuse existing server authority:** Dirty-document checkpointing, `refresh_module_resources()`, `rebind_browser_catalog_container()`, and the existing `resource_patch` / `revision_ack` barrier are shared across all 10 lifecycle actions.

## Batch transform contract

- **Entry point:** `nw::server::execute_workspace_lifecycles(WorkspaceAuthoring&, std::span<const WorkspaceLifecycleRequest>, std::span<WorkspaceLifecycleReply>, std::string&)` (`lib/nw/server/workspace_lifecycle.{hpp,cpp}`).
- **Actions (`WorkspaceLifecycleKind`):**
  1. `create_areas`: validates unique ResRef, `2..32` tile dimensions, flat ground tile topology from `kernel::tilesets()`, writes CAF JSON atomically, refreshes resman, appends CAF + derived `.tiles` rows, broadcasts `added`.
  2. `delete_areas`: verifies exact live catalog ID + `expected_path` containment, evicts live document root, removes CAF + derived map PNG, tombstones CAF + `.tiles` rows (`format="deleted"`, `size=0`), broadcasts `removed`.
  3. `create_blueprints`: validates ResRef uniqueness, type-specific fields (Creature race/class, Item base item), calls `runtime().profile_initialize_blueprints(...)`, writes blueprint JSON atomically, appends catalog row, broadcasts `added`.
  4. `save_as_blueprints`: validates live server `ObjectHandle`, lossless nested item preservation, strips instance UUID/placement, writes new blueprint JSON, appends catalog row, broadcasts `added`.
  5. `update_blueprints`: validates live server `ObjectHandle`, lossless nested item preservation, updates target blueprint JSON atomically, evicts stale standalone root, broadcasts `patches`.
  6. `scan_blueprint_references`: freezes source blueprint + closure, scans module or selected Area CAF, stages `.before`/`.after` + `manifest.json` with XXH3-128 fingerprints under `.rollnw/operations/blueprints/<op_id>`, returns `operation_id`, `instances`, `covered`, `reference_uses`, and affected paths.
  7. `apply_blueprint_references`: verifies source + every target file still matches staged fingerprints, writes updated files atomically (preserving instance UUIDs and placement location/scale), refreshes resman, evicts affected roots, broadcasts `patches`.
  8. `cancel_blueprint_references`: rejects completed/recovery operations; removes uncommitted `"ready"` staging directory.
  9. `restore_blueprint_references`: supports explicit or latest restorable `operation_id`; rejects with `"Recovery conflict"` if any target file has subsequent edits (`current != before && current != after`), otherwise restores `.before` bytes atomically and broadcasts `patches`.
  10. `set_preview_test_actor`: validates live `.utc.json` catalog entry inside module root and updates `rollnw.json` `preview.test_actor` atomically.
- **Explicit out-of-range / error behavior:**
  - Rejected without mutation when `transport.toolset_text_authoring == false` (`"forbidden"`), stale `world`/`catalog_generation`/`content_revision`, invalid UTF-8/control chars, path traversal (`..`, absolute paths, symlinks), duplicate ResRefs, missing/tombstoned catalog IDs, or non-`.utc` preview actor paths.
  - Tombstoned `"deleted"` catalog resources reject `read_catalog_resources` and `serve_browser_requests`, are skipped by client tree/area lists, and automatically close any matching open client tabs.

## Verification (2026-11-27, Linux CPU/headless)

- `ServerBrowserProtocol.ResourcePatchTopologyAddedRemovedAndDeletedFormatRoundTrip` (`rollnw_browser_test`): **PASS**
- `WorkspaceProtocol.LifecycleRequestsAndRepliesRoundTripAndRejectMalformed` (`rollnw_workspace_protocol_test`): **PASS**
- `WorkspaceLifecyclePeer.AreaCreateAndDeleteBroadcastCatalogTopologyAndEnforceTombstones` (`rollnw_workspace_transport_test`): **PASS**
- `WorkspaceLifecyclePeer.BlueprintCreateSaveAsUpdateAndValidationBroadcastToPeers` (`rollnw_workspace_transport_test`): **PASS**
- `WorkspaceLifecyclePeer.BlueprintReferencesScanCancelApplyAndConflictPreservingRestore` (`rollnw_workspace_transport_test`): **PASS**
- `WorkspaceLifecyclePeer.PreviewTestActorUpdatesManifestAndRejectsInvalidPaths` (`rollnw_workspace_transport_test`): **PASS**
- `ClientLifecycleCommandBus.ServerAuthoringFlagAllowsLifecycleCommandsUnderReadOnly` (`rollnw_test`): **PASS**
- `python3 issues/server-editor-audit.py --check-ledger`: **130/130 static commands PASS**

**Unverified:** Interactive graphical GPU client workflows (blocked on Linux desktop-freeze constraint) and Windows runtime execution.
