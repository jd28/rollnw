# Closed issues

These records preserve completed work and its verification history. They were
archived for the refactor on 2026-09-17 after the user accepted manual testing.
Later completed work records its own date and verification limits.

## Archived 2026-12-28

- [Markdown documentation migration](readme-style-docs-migration.md) maps the retired library guides to their replacements.

## Archived 2026-12-18

- [Missing PERSPACE policy](nav-missing-perspace-policy.md) records the stock table audit and the shared NWN1 clearance rule for custom appearances.

## Archived 2026-12-16

The [roadmap](../../ROADMAP.md) records completion of the first four phases.
The server records below cover Linux CPU and headless acceptance.
The [live plan](../server-client-plan.md) retains graphical, Windows and
hosted CI checks. Earlier next steps in the archived notes describe their
original checkpoints.

| Issue | Completion evidence |
| --- | --- |
| [Core and NWN profile isolation](nwn-profile-core-isolation.md) | The core and viewer link without NWN1 symbols. The alternate profile boots without NWN assets and all 29 CTest targets passed. The roadmap retains the second-profile catalog review. |
| [Lifecycle events, conversations and journals](phase3-events-and-conversations.md) | The Phase 3 baseline passed all 29 CTest targets. The narrative design retains the separate plot, co-op and authoring work. |
| [Physics backend selection](physics-engine-evaluation.md) | Both candidates passed 70 parity tests. The project selected Jolt and removed the Box3D spike. Camera hull behavior remains separate. |
| [Alternative equipment proficiencies](nwn1-equipment-proficiency-alternatives.md) | The base-item requirements regression covers single, multiple and missing proficiencies. Slot checks remain independent. |
| [Ground item pickup and equipment preview](runtime-world-placement.md) | The preview transfer loop and hover passed headless and GPU tests. Timed equipment animation and persistence were outside the preview scope. |
| [Incremental area refresh](rollnw-client-incremental-area-refresh.md) | Edit, undo and preview tests verified retained particles, camera and model identity. The full-area rebuild path was removed. |
| [Desktop edit transition measurement](rollnw-client-area-edit-transition-measurement.md) | The matched desktop runs measured edits and undo through presentation submission and checked restored state. Physical display latency was outside the timing interval. |
| [Retained item preview palettes](rollnw-client-item-preview-palette-refresh.md) | Matched color edits and undo produced zero mannequin reloads. The file-loaded scene follow-up also closed. |
| [Server and client structure cleanup](server-client-maintenance.md) | The plan split, source reorganization and batch admission cleanup passed the recorded checks. The live plan retains the historical verifier limitation. |
| [Inspector and Module regressions](server-inspector-validation-regressions.md) | Eleven inspector corrections passed. Both formerly outstanding Module tests passed with an owned loopback server on December 16. |
| [Module text authoring](server-module-authoring.md) | Home rename, undo and redo, two-client conflicts, clean shutdown and crash replay passed against a real host. |
| [Scalar variable authoring](server-variable-authoring.md) | All five connected controls, peer history and nested recovery passed. The roadmap marks Phase 0 complete. |
| [Area and blueprint lifecycle](server-lifecycle-authoring.md) | Protocol and peer tests cover create, delete, reference updates and preview actor changes. The command ledger passed. |
| [Appearance and item properties](server-appearance-authoring.md) | Connected selectors, appearance edits, item properties, two-client publication and crash recovery passed. |
| [Inventory and Store authoring](server-inventory-authoring.md) | Grid, equipment and Store edits passed placement, removal, history, crash recovery and peer tests. Store reordering remains separate. |
| [Source-backed record preparation](server-resource-record-preparation.md) | Encounter blueprint drops passed the production two-client test with exact saved area JSON and unchanged source data. |
| [Received Encounter controls](server-encounter-collection-authoring.md) | Single Spawn and Remove passed connected history, checkpoint, peer and crash tests. Blueprint drops are covered separately. |
| [Sound resource editing](server-sound-collection-authoring.md) | Received Add, Remove, ordering, selector and drag tests passed alongside peer and crash recovery checks. |
| [Class editing](server-class-authoring.md) | Connected level and lifecycle edits, spell cleanup, restart and two-client history passed after the storage cutover. |
| [Reflected record collections](server-record-collection-authoring.md) | Connected spell controls, peer history and recovery passed. The spellbook cutover removed the specialized live storage. |
| [Spellbook storage migration](server-spellbook-storage-cutover.md) | The profile record store replaced native ability storage. The plan records 270 passing cases and the follow-up journal recovery checks. |
| [Connected terrain editing](server-terrain-authoring.md) | Tile painting, grouped erase, history, retained updates and real-host crash recovery passed. |
| [Area object insertion](server-object-insertion.md) | Connected placement, duplication, polygon controls, door snapping, two-client publication and restart tests passed. |
| [Retained viewport and workbench refresh](server-in-place-refresh.md) | Headless tests cover retained scenes, selection, nested navigation and interrupted refresh. The inventory work resolved the standalone reference issue. |
| [Creature feat collections](server-collection-authoring.md) | Received Feats edits, console routing, two-client admission and crash recovery passed. Reflected records and the spellbook cutover retired the specialized ability path. |

## Earlier closures

| Issue | Completion evidence |
| --- | --- |
| [macOS Developer ID signing and notarization](macos-signing-and-notarization.md) | Closed 2026-12-05: Developer ID Application certificate and App Store Connect API key configured in `macos-signing` environment; `macos-tools-sign` dry-run on `main` passed Hardened Runtime signing, `validate_tool_packages.cmake`, and Apple notarization (`Accepted`); `smalls-lsp-darwin-arm64` signing wired in `.github/workflows/vscode-extension.yml`. |
| [Replace vendored Taskflow with a minimal fixed worker pool](replace-taskflow-worker-pool.md) | Closed 2026-12-02: Replaced `external/taskflow-4.1.0` (70 headers) with `nw::BatchWorkerPool` (`lib/nw/util/BatchWorkerPool.{hpp,cpp}`), migrated `SceneParticleUpdates`, and verified with `BatchWorkerPool.*` and renderer particle tests. |
| [Server simulation plan](server-simulation-plan.md) | Closed 2026-12-02: Milestones 0–4 landed on `main` via PR #130 (`78814355d`) — 60 Hz `SimClock`, `SimWorld`, deterministic `DiceRng`/combat scheduler, `AreaSpatialIndex`, batch Detour navigation + door tile rebuilds, `RNSC`/`RNSP`/`RNSE` gameplay wire codecs, gas-bounded Smalls scripts/triggers/effects/incremental GC, and `rollnw_server_simulation_benchmark` (10/10 serial capacity scenarios pass `p99 <= 12 ms` gate; see [baselines](../server-simulation-baselines.md)). Client live-gameplay UI integration and cross-process portals remain separate follow-up milestones. |
| [Spatial queries](spatial-queries.md) | Closed 2026-12-02: Per-area sorted-X `AreaSpatialIndex` (`lib/nw/objects/AreaSpatialIndex.{hpp,cpp}`), differential oracle tests (`tests/spatial_queries.cpp`), Smalls `core.area` bindings, and `benchmarks/spatial.cpp` landed on `main` via PR #130 (`78814355d`). Downstream combat consumers remain tracked in [blocked combat subsystems](../nwn1-combat-blocked-subsystems.md). |
| [`load_config!` early-call corruption](smalls-load-config-early-call-corruption.md) | Closed 2026-12-02 (fixed 2026-11-18): Root cause fixed in `ResourceManager` so queries during the `module_pre_load`..`module_post_load` rebuild gap no longer poison cached lookups; verified against the original reproducer. |
| [Shader toolchain migration: DXC to Slang](shader-toolchain-slang-migration.md) | Closed 2026-11-25: Phases A, B, and C complete and landed on `main` (DXC removed, Slang 2026.22.1 pinned per platform). Linux Vulkan SPIR-V 1.6 reached parity with DXC (22/28 corpus renders byte-identical, 6 within 1 LSB on <=3 bytes); macOS Apple Silicon Metal 3 MSL verified via `RenderGfx*` (21/21), `Render*:ClientGfx*` (443 passing, 0 Metal failures under `MTL_DEBUG_LAYER=1`), `mudl`, and interactive `rollnw-client` module rendering on Apple M5. Optional Phase D authoring improvements remain out of scope; `particle_corpus` and `spell_corpus` module-backed corpus runs remain unverified. |
| [Arena/memory-safety audit](arena-memory-safety-audit.md) | All five findings fixed 2026-11-18: ObjectPool/Module live-slot destruction plus three destructor-ordering fixes and a new `ObjectArray` handle walk, `TypedHandlePool`/`RuntimeObjectPool` `for_each_live()` cleanup, `Dialog` off the arena, and `Palette`'s depth-1-only recursion. Verified by 399 Object/Module/Area/Creature tests, a combined 499-test filter, 122 HandlePool tests, and Dialog tests under both normal and ASan/UBSan builds -- ASan caught three leaks the plain run could not see. Limit: build-sequence step 6, a standing leak-detection regression (counting allocator or CI ASan guard), was never built; coverage is one-off sanitizer runs at each fix. The `StaticDialog` shared read-only tree is deliberately deferred until a conversation engine exists to share across. |
| [NWN1 combat rules completion](nwn1-combat-rules-completion.md) | Every ledger item the engine layer can express, plus four correctness bugs found during the work (attack counts under-counted at every tier, Flurry a strict downgrade, vulnerability clamped in three places, flat-footed never set). Required new engine capability: hit-point damage application, a status-effect vocabulary, and the `commit_attack_damage` policy hook. Full suite 1847 passing with 12 new regressions. Automated only, no in-client or real-game-data verification; the two save-or-die rules are pinned at the rule-function level, not end-to-end, and effect durations remain inert engine-wide. Three blocked items stay active in [blocked combat subsystems](../nwn1-combat-blocked-subsystems.md). |
| [Off-screen billboard batches](render-perf-particle-culling.md) | 340 tests, 14,880 matched frame pairs and 16 clean validation captures; player particle CPU 0.388 → 0.096 ms. Frame tails and full gameplay acceptance remain open. |
| [File-loaded Item palette retention](rollnw-client-file-item-palette-refresh.md) | Snapshot/mapping retention; nine focused graphics tests and 1,288 replay actions, including exact undo and ownership. |
| [Gameplay runtime baseline](gameplay-runtime-baseline.md) | Complete host-frame/fixed-step instrumentation; 17 CLI checks, four viewer checks, 24 hardware area runs and 45 component cases. Gameplay budget/coverage follow-ups remain in the active cluster. |
| [Zero-color Forward+ lights](forward-plus-zero-lights.md) | Exact-zero filtering; 16 focused checks and matched hardware/capture controls. Image variability limits remain recorded. |
| [Shared live model textures](model-texture-sharing.md) | Ownership/variant checks and 152 distinct tests; populated max-city load 1292.579 -> 371.803 ms. No frame-rate gain claimed. |
| [Area frame CPU reductions](area-frame-cpu-cost.md) | 48 checks, 3,960 paired counter comparisons and 12 clean validation captures; max-city host frame 8.232 -> 7.569 ms. |
| [Retained model poses](retained-model-poses.md) | 121 checks and 3,240 paired counter comparisons; combined image/validation requirements completed with retained shadow groups. |
| [Retained static shadow groups](retained-shadow-groups.md) | 122 checks, 11,880 paired counter comparisons and 32 clean validation captures; pose/group combined host frame 7.485 -> 6.714 ms, with image limits recorded. |
| [Dynamic shadow surface ranges](render-perf-shadow-surface-ranges.md) | 165 tests, 5,400 paired frames and 32 clean validation captures; matched max-city host 7.296 -> 6.865 ms. |
| [Storage descriptor reuse](render-perf-storage-descriptors.md) | 176 tests, 23,400 advancing frame pairs and 32 clean validation captures; longer matched max-city host 6.560 -> 6.099 ms. Outdoor p95 regression remains open in RP-08. |
| [Placed inventory item editing](rollnw-client-placed-inventory-item-editing.md) | Shared Item editing and nested navigation retain Area ownership, history and persistence; 166 affected regressions and 36 later icon/template regressions passed. Desktop interaction and icon appearance remain unverified. |
| [Shared Item workbench preview](rollnw-client-shared-item-preview.md) | Isolated armor and non-armor previews, appearance refresh and source/Area preservation have recorded regression and inspected rendering evidence. Full desktop interaction remains unverified; checkpoints retain detailed limits. |
| [Client release demo](rollnw-client-release-demo.md) | User accepted the already-published area-editing demo on 2026-09-30. Overview and area-editing videos are linked from the READMEs; the historical release checklist does not imply missing authoring features. |
| [Gfx resource submission and lifetime hardening](nw-gfx-resource-submission-hardening.md) | Batch uploads, truthful context/attachment contracts and bind-failure rejection; 420 affected cases verified across broad/focused runs, 100 frame-counter comparisons and five pixel-identical captures. Linux Radeon measurements retained; upload completion investigation remains active. |
| [Client main refactor](client-main-refactor.md) | Implementation, supported automated validation and user manual acceptance. |
| [Desktop validation](client-main-refactor-desktop-validation.md) | User tested the refactor and reported that all looks good; detailed coverage was not itemized. |
| [Sound slider ownership](client-sound-slider-owner.md) | Replacement-owner regression and focused normal/sanitized checks passed after repair. |
| [Browser selection highlight](client-browser-selection-rebuild.md) | Rebuild regression and focused normal/sanitized checks passed after repair. |
| [Scrollbar lifetime](client-rml-scrollbar-lifetime.md) | Independent lifetime regression and the 51-case normal/sanitized matrix passed after repair. |
| [CLI package paths](client-cli-package-paths.md) | Imports from four launch directories, service/module recreation, two desktop project opens, full CTest, and 45 affected ASan/UBSan cases passed on Linux. |
| [Area eraser and placement Output](client-area-eraser-and-placement-output.md) | Complete group/door erasure, atomic undo/redo and door lifetime, persistent placement errors, and stable palette rows passed the 2,270-test Release suite and eight focused ASan/UBSan cases on Linux. Manual interaction remains unverified. |
| [Area map regeneration](rollnw-client-area-map-regeneration.md) | Creation and save write derived maps; successful saves invalidate the exact RmlUi texture while failures preserve the CAF and warn. The 15 focused and 509 client tests passed on Linux; user visual inspection passed. |
| [Object workbench and property surfaces](rollnw-client-object-workbench-and-property-surfaces.md) | Shared live state and transactions, bounded lists, managed edits, and persistence have recorded regression evidence. Latest Encounter/Sound removal, selection feedback, and tab ordering passed focused checks; desktop interaction remains unverified. Inventory, Encounter, and spell feature follow-ups remain active and linked from the closure record. |

The [refactor checkpoint log](client-main-refactor-progress.md) retains the
sequence of changes, actual test counts and coverage limits. Earlier entries
describe the state at their checkpoint; the final acceptance entry records
completion. Skipped GPU tests remain recorded as skipped.

The [native-dialog SDK shutdown follow-up](../client-native-dialog-sdk-shutdown.md)
remains active.

The rendering reports above belong to the active
[rendering performance overhaul](../rendering-performance-overhaul.md) cluster.
Their closure does not mark the remaining gameplay performance work complete.
