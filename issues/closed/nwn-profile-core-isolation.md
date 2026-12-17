# Isolate the NWN profile from the native core

> **Closed 2026-12-16.** The core and viewer link without NWN1 symbols. The alternate profile boots without NWN assets and all 29 CTest targets passed. The roadmap retains the second-profile catalog review. See the [roadmap](../../ROADMAP.md).

## Original record

Status: open. Tier 2 architecture migration.

## Problem and scope

Native engine consumers still interpret NWN schemas or call NWN profile code.
The goal is a native core that builds, initializes, and exercises its systems
without linking the NWN profile or loading NWN data, while preserving the NWN
import, authoring, and runtime workflows.

This issue captures the architecture review of the `server` branch on
2026-10-28. Some cited server paths and contracts are ahead of `main`; reconcile
the inventory against the implementation branch before beginning work.

ASSUMPTION: isolation means removing profile interpretation and dependencies
from native consumers, not providing arbitrary object types, equipment layouts,
or terrain systems. This determines the migration boundary.

## Observed data and platform

- Existing C++ engine, owner-thread mutation, process-wide kernel, and Smalls VM.
- Inputs are legacy GFF documents, native component/propset archives, selected
  profile configuration, and live object identities. Outputs are native owned
  component rows, profile-owned propsets, and copied consumer projections.
- The common supported case remains NWN content. Object batches vary in size;
  exact lifecycle batch distributions have not been measured. No throughput or
  latency improvement is claimed by this migration.
- Profile schemas and source interpretation change independently of consumer
  layouts. Object state changes during loading, editing, and gameplay; published
  native facts must have explicit invalidation and refresh boundaries.
- Read source archives and profile state; write runtime components, requested
  views, and explicitly requested archive exports. Runtime preparation must not
  write source documents or implicitly traverse unrelated inventories.

## Current boundary violations

- `objects/Item.cpp`: lifecycle and deserialization call
  `nwn1::materialize_item_native_components` directly.
- `objects/*.cpp`: NWN GFF interpretation, compatibility fields, name previews,
  inventory conversion, and player history are embedded in native object code.
- `gameplay/actions.cpp`: action commits migrated on 2026-12-03 to validated
  selected-profile hooks (`profile_equip_item`, `profile_unequip_item`,
  `profile_publish_equipment_changes`, `profile_snapshot_ability_use`,
  `profile_check_defensive_casting`, `profile_check_cast_interruption`,
  `profile_execute_ability_impact`) and `combat::provoke_aoo_casting`; see the
  milestone 3 partial evidence below.
- `nav/NavGeometry.cpp`: door obstacle state is read from the named
  `nwn1.propsets.DoorState` schema.
- Server display capture and shared sound rows were migrated on 2026-10-29;
  see the milestone 4 evidence below. Legacy preview consumers still invoke
  profile helpers and remain part of the wider dependency inventory.
- `smalls/native/core_creature.cpp`: the core ABI calls NWN body-part assembly.
- `kernel/Rules.hpp`: native fact tables coexist with profile-shaped catalogs
  and rule-domain limits; classify by actual consumers before moving them.
- `smalls/runtime.hpp`: blueprint initialization includes race, class, and
  base-item inputs. Audit this contract as well as explicitly named dependencies.
- `lib/nw/CMakeLists.txt`: core and NWN adapter sources share the library target.

## Target ownership and dependency contract

Application composition selects the profile and adapters. NWN profile and source
adapters may depend on the native core; the core must not depend on them.

| Data or transform | Owner |
|---|---|
| NWN GFF object interpretation and export | NWN compatibility adapter |
| Rules, eligibility, progression, appearance resolution | Selected profile |
| Ownership, occupancy, spatial invariants, resolved visuals | Native systems |
| NWN model and walkmesh interpretation | Explicit source adapters |
| Wire encoding, rendering, path queries | Profile-independent consumers |

Batch boundary: live object identity rows plus loaded profile state produce
validated native component rows and parallel status rows. Input borrows end at
return; accepted components own their data. No VM pointers or propset references
cross into retained native storage. Stale identities, malformed batches, invalid
ranges, and missing required hooks reject explicitly. Each boundary documents
whether atomicity is per object or whole batch; no implicit partial success.

Profile selection is a true process-lifetime configuration singleton. Data
transforms remain plural; singular entry points use a batch of size one.
Existing object pointers may be borrowed during lifecycle/conversion calls
because current APIs require them, but must not become retained consumer state.
Document any remaining pointer-heavy hot path and why indexed rows are insufficient.

## Migration milestones

### 1. Inventory and guard the dependency boundary

Trace current readers, writers, initialization order, and error behavior for
each dependency. Record its destination and enforcement rule. Add checks for
forbidden includes, calls, and hardcoded schema/module names in designated core
paths. Checks supplement compilation and semantic review; name matching alone
does not establish isolation.

Gate: every observed dependency has an owner and migration destination.
Cost: inspection and build-check maintenance; small relative to later stages.

### 2. Consolidate native preparation behind selected-profile hooks

Start with items. Reuse the runtime's validated profile-hook mechanism for a
batch preparation stage after propset loading and before dependent native
instantiation. Inventory layout must exist before inventory contents instantiate;
moving preparation to the existing post-instantiation callback is insufficient.

Consolidate repeated preparation across load/instantiate into one defined stage.
Retain explicit refresh operations for subsequent edits. Required preparation
failure prevents successful instantiation and cleans up the failed load.

Gate: native item lifecycle has no NWN calls; GFF and native archive inputs yield
equivalent native components. Test ordering, repeated calls, and failed preparation.
Cost: moderate lifecycle integration; ordering and partial-failure regressions
are the principal risks.

### 3. Remove profile interpretation from actions and navigation

Keep timing, storage validation, and ownership commits native. Selected-profile
operations supply equipment eligibility and post-commit rule updates. Reuse
existing equipment prepare/apply boundaries. Preserve explicit committed status
when a notification fails after mutation; do not imply rollback.

Have profile/adapters supply resolved door obstacle-state rows. Navigation must
consume prepared geometry and state without loading profile modules or looking
up propset fields.

Gate: action and navigation consumers contain no NWN policy calls or propset
interpretation; ownership, timing, rejection, and door-transition checks pass.
Cost: moderate cross-system integration and regression tests.

### 4. Make display capture consume prepared projections

Move ground rotation, marker resolution, sound display facts, and requested-name
interpretation into profile projection producers. Consumers receive copied,
owned rows. Move shared types only after checking that their fields express real
consumer needs; renaming a profile type is not isolation.

Gate: capture uses prepared inputs, retains its lifetime and bounds guarantees,
and does not instantiate objects, traverse stock, or implicitly load documents.
Preserve wire meaning or deliberately version changed contracts.
Cost: moderate producer/caller migration and protocol compatibility checking.

### 5. Extract compatibility conversion from native objects

Move NWN object conversion bodies into adapter translation units. Generic GFF
parsing can remain reusable without interpreting NWN object fields. Dispatch
formats at loading boundaries:

```text
NWN archive -> NWN adapter -> native components + profile propsets
native archive -> component/propset reader -> the same runtime stores
```

Compatibility-facing convenience entry points may remain while callers migrate,
but must not force the core target to link NWN converters.

Gate: existing object-family round trips and propset parity pass; native archive
loading does not require NWN converters.
Cost: broad code movement and substantial regression checking; likely the largest
stage by touched surface.

### 6. Audit semantic dependencies and split build targets

Classify Rules catalogs, native ABI helpers, blueprint defaults, and rule limits
from their actual consumers. Keep native addressing/geometry facts native; move
NWN interpretation, body assembly, and profile-only limits to their owners.
Do not duplicate runtime ownership to preserve old access patterns.

Separate core, NWN profile, and compatibility/source-adapter targets once the
dependency direction permits it. Application targets compose required features.

Gate: a small test profile supplies different policy and prepared visual data
without NWN catalogs. Core builds and links with NWN targets excluded.
Cost: depends on the consumer inventory; potentially larger than explicit-call
cleanup. Estimate after milestone 1 rather than inventing a schedule.

## Simplification and exclusions

Reuse existing hooks, native mutation APIs, and row protocols. Resolve policy
once at publication/preparation boundaries instead of making consumers repeat
schema lookups. Do not introduce a general plugin framework, property bag,
replacement object system, or speculative capability matrix.

Retain current object categories, 18-slot equipment storage, tiled areas, and
single-world kernel ownership for this migration. They remain documented engine
constraints, not proof of a fully game-neutral engine. Changing them requires
separate workload evidence and migration plans. Offline asset compilation is
also separate work.

Keep intermediate stages buildable. If extraction requires broad unrelated
rewrites, retain an explicit adapter boundary temporarily and record the remaining
dependency here rather than silently broadening the migration.

## Final verification and acceptance

- [x] Core and viewer targets build and link with NWN profile and compatibility targets excluded (`nw-core`, `nw-nav`, `nw-gameplay`, `nw-server`, `nw-render`, `nw-render-viewer`, `smalls`, `smalls-lsp`, and `nw_core_isolation_test`; verified zero `nwn1::` symbols via `nm -C`).
- [x] A minimal test profile boots without NWN assets (`include_install = false`, `include_user = false`) and exercises object preparation (`prepare_items`), native JSON serialization & file-name preview, door state discovery (`door_state_propset`), explicit GFF rejection, and `SimRuntime` stepping (`core_nwn1_isolation_contracts`).
- [x] NWN import/export parity and representative module workflows remain intact (`29/29` `ctest --preset default` passing).
- [x] Invalid rows, stale identities, missing hooks, and preparation failures have
      explicit tested outcomes; post-commit failures preserve truthful status.
- [x] Native consumers in core (`nw-core`, `nw-nav`, `nw-gameplay`, `nw-server`) do not interpret profile schemas or source-format policy (enforced by `tests/profile_display_boundary.cmake`).
- [x] Batch ownership, lifetime, range, atomicity, and invalidation contracts exist.
- [x] Remaining pointer-heavy hot paths have written justifications.
- [x] No speculative generality or unmeasured performance claims were introduced.
- [x] Remaining design questions are recorded as explicit open follow-ups below (`ProfileBlueprintInitialization` / `kernel/Rules.hpp` catalog audit when a second authored genre requires custom blueprint forms).

The milestones above remain the migration record; the evidence sections below
document each completed stage through full build/link isolation and shim
retirement.

## Milestone 4 evidence — 2026-10-29

Implemented on `server`, based on `b6627c612`. The consolidated
[server plan](../server-client-evidence/history/013-selected-profile-display-producers-2026-10-29.md#legacy-selected-profile-display-producers--2026-10-29)
records the contracts, cost, measurements and evidence artifacts.

- `server/workspace_views.cpp` now prepares item pose, marker, sound and requested
  creature-name batches through validated selected-profile hooks. It interprets
  no NWN propsets or modules. Shared sound/marker layouts are core consumer facts;
  NWN producers live in `smalls/scripts/nwn1/display.smalls` and its data spec.
- Runtime validates result count/type/ranges and stages owned output before
  publication. Presence lookup is a bounded batch operation that never creates
  propsets. Requested authored text is bounded before copying. Existing wire
  version and successful fixture values remain unchanged.
- An alternate profile imports only core modules, loads no NWN resource
  containers and supplies distinct values for all four producers. Tests cover
  lifetime past service shutdown, restart, missing/malformed hooks, invalid
  results/identities, bounds and missing propsets. A lexical boundary check
  guards the migrated sources; it supplements these semantic checks.
- Linux Release client/server builds pass at `-j2`; 159 test executions pass
  across native, protocol, browser, transport and real CAF suites, plus the
  boundary guard. Two default-run optional corpus checks are skipped; the view
  corpus check passes separately against The Awakening's installed dependencies.

Remaining: native lifecycle, navigation (`NavGeometry.cpp`), compatibility extraction,
legacy preview callers, semantic catalog audit and separate build targets.
No full engine isolation, GPU/graphical parity or Windows runtime claim is made.

## Milestone 3 partial evidence (actions & server simulation runtime) — 2026-12-03

Implemented on `server-sim-hardening`, based on `nwn1-combat-subsystems` (`2bd6cc96c`):

- `lib/nw/gameplay/actions.cpp`, `lib/nw/server/sim_runtime.cpp`, and
  `lib/nw/server/sim_triggers.cpp` no longer include `nw/profiles/nwn1/*` or
  hardcode `"nwn1.ability"`, `"nwn1.combat"`, `"nwn1.propsets.CreatureDescriptor"`,
  or `"nwn1.propsets.TriggerState"`.
- `nw::smalls::Runtime` validates optional selected-profile gameplay hooks once
  at startup (`equip_item`, `unequip_item`, `publish_equipment_changes`,
  `resolve_ability_policy`, `snapshot_ability_use`, `check_defensive_casting`,
  `check_cast_interruption`, `execute_ability_impact`, `creature_heartbeat_propset`,
  `trigger_scripts_propset`) and caches descriptor propset `TypeID` + `Resref`
  field offsets for zero-string-lookup batch reads (`profile_creature_heartbeats`,
  `profile_trigger_scripts`).
- `nw::combat` exposes compiled selected-profile hooks (`resolve_attack_ranges` /
  `resolve_attack_range`, `has_movement_aoo_policy`, `provoke_aoo_movement`,
  `provoke_aoo_casting`) with explicit server fallback when hooks are absent.
- `tests/profile_display_boundary.cmake` now guards `lib/nw/gameplay/actions.{hpp,cpp}`,
  `lib/nw/server/sim_runtime.{hpp,cpp}`, and `lib/nw/server/sim_triggers.cpp`
  against `nwn1` includes/references.
- `SimProfileIsolation.AlternateProfileDrivesActionsHeartbeatsAndSimRuntimeWithoutNwn1`
  boots a synthetic non-`nwn1` profile (`include_install = false`,
  `include_user = false`) and exercises `equip_item`, `attack_target` (with
  custom 3.75 m reach), `use_ability`, creature heartbeats, and `SimRuntime`
  with `nwn1.propsets.CreatureDescriptor` and `nwn1.ability` absent.

Remaining in Milestone 3: `lib/nw/nav/NavGeometry.cpp` still reads
`nwn1.propsets.DoorState` directly.

## Milestones 1, 2, 3 (nav/authoring), 5 & 6 link-boundary evidence — 2026-12-05

Implemented on `core-nwn1-isolation` (based on `main` `75c7b7563`):

- **Milestone 2 (Item preparation & deleted shim):** Added optional selected-profile
  batch hook `prepare_items(array!(object)): bool` (`Runtime::profile_prepare_items`)
  and wired `nwn1/profile.smalls`. Migrated `lib/nw/objects/Item.cpp`,
  `tools/client/blueprint_edits.cpp`, and `tools/client/blueprint_references.cpp`
  onto `profile_prepare_items`, and deleted `lib/nw/profiles/nwn1/item_materialization.{hpp,cpp}`.
- **Milestone 3 completion (Nav & server authoring):** Added startup-cached
  `door_state_propset(): string` (`Runtime::profile_door_open_states`),
  `can_equip_item_for_authoring`, `door_hook_type`, and
  `door_hook_type_for_appearance` hooks. Removed `"nwn1.propsets.DoorState"` from
  `lib/nw/nav/NavGeometry.cpp` and `"nwn1.item"` from
  `lib/nw/server/workspace_authoring.cpp`.
- **Generic tiled-area promotion to `nw-core`:** Promoted 5 profile-agnostic
  tiled-area/terrain modules out of `lib/nw/profiles/nwn1/` into core:
  `lib/nw/objects/AreaRegions.{hpp,cpp}`, `AreaDoorHooks.{hpp,cpp}`,
  `AreaTileValidation.{hpp,cpp}`, `AreaDuplication.{hpp,cpp}`, and
  `lib/nw/smalls/native/core_terrain.cpp` (`register_core_terrain`).
- **Milestones 5 & 6 (Flat adapter protocol & CMake link split):**
  - Added fixed-capacity flat C-function-pointer registry
    `nw::ProfileNativeSupport` / `nw::LegacyGffCompatHooks` in
    `lib/nw/kernel/ProfileNativeSupport.{hpp,cpp}` (zero virtuals, zero heap
    allocation, explicit idempotent bootstrap registration via
    `nwn1::register_profile_support()`).
  - Moved native JSON object header & file-name preview into core
    `lib/nw/serialization/component_propset_json.{hpp,cpp}`.
  - Decoupled all 12 `lib/nw/objects/*.cpp` files, `lib/nw/server/catalog_blueprints.cpp`,
    `lib/nw/smalls/runtime.cpp` (`spellbook_migration`), and
    `lib/nw/smalls/native/core_creature.cpp` (`body_part_catalog`).
  - Fixed `lib/nw/kernel/Config.cpp` and `lib/nw/kernel/Strings.cpp` so
    `include_install = false` neither probes nor asserts an NWN installation.
  - Split `lib/nw/CMakeLists.txt` into `nw-core` (STATIC, zero `profiles/nwn1`
    sources) and `nw-compat-nwn1` (STATIC, optional legacy NWN1 format/asset
    compatibility), with `nw` as an `INTERFACE` umbrella. Pointed `nw-nav`,
    `nw-gameplay`, `nw-server`, `nw-render`, `smalls`, and `smalls-lsp` directly
    at `nw-core`.
- **Verification:**
  - `nm -C build/tests/nw_core_isolation_test build/lib/nw/libnw-core.a | rg 'nwn1::'`
    reports **zero** `nwn1::` symbols.
  - Standalone `nw_core_isolation_test` (`core_nwn1_isolation_contracts`, linking
    only `nw-core`, `nw-nav`, `nw-gameplay`, `nw-server`, `GTest::gtest_main`)
    boots a synthetic profile with zero NWN assets and passes in `0.01 s`.
  - `tests/profile_display_boundary.cmake` expanded to guard all decoupled core
    objects, `NavGeometry`, `workspace_authoring`, `catalog_blueprints`,
    `runtime.cpp`, `core_creature.cpp`, `core_terrain.cpp`, `ProfileNativeSupport`,
    `component_propset_json`, and promoted `Area*` files.
  - `./scripts/ci/preflight.sh --static-only`: all checks passed.
  - `cmake --build --preset default` (GCC Release, Linux) + `ctest --preset default`:
    **29/29 passed** (`100%`). Windows MSVC and macOS AppleClang CI runs remain
    unverified locally until pushed.
- **Open follow-up (explicitly deferred, non-blocking for link isolation):**
  1. Generalize `ProfileBlueprintInitialization` (`race`/`class_id`/`base_item`
     fields in `runtime.hpp`) and audit NWN-shaped catalogs in `kernel/Rules.hpp`
     when a second authored genre profile requires custom blueprint creation forms.

## Shim retirement & `lib/nw/profiles/` deletion evidence — 2026-12-06

Implemented on `core-nwn1-isolation`:

- **Deleted remaining C++ profile shims:**
  - `animation.{hpp,cpp}`: inlined single-caller creature action timing helper into
    `tools/client/preview_session.cpp`.
  - `toolset_visual.{hpp,cpp}`: added core batch/singular display readers
    (`nw::read_marker_displays`, `nw::read_sound_displays`, `nw::read_sound_display`,
    `nw::ObjectSoundDisplayBatchStats`) in `lib/nw/objects/ObjectDisplay.hpp` +
    `lib/nw/smalls/profile_displays.cpp` and optional selected-profile hook
    `replace_sound_radius` (`Runtime::profile_replace_sound_radius`) exported by
    `nwn1/profile.smalls`. Migrated `lib/nw/render/viewer/*`, `tools/client/*`,
    and tests; removed `nw-compat-nwn1` from `nw-render-viewer` in
    `lib/nw/render/CMakeLists.txt`.
  - `scriptbridge.{hpp,cpp}`: migrated `tools/client/` callers onto `Runtime`
    selected-profile hooks / `execute_script`; moved test/benchmark convenience
    wrappers into header-only `tests/nwn1_script_test_helpers.hpp`.
- **Deleted `lib/nw/profiles/`:** moved the remaining 18 pure NWN1 GFF/asset
  compatibility units to `lib/nw/compat/nwn1/` (`nw-compat-nwn1`), updated all
  includes and `CMakeLists.txt`, and extended `tests/profile_display_boundary.cmake`
  to guard against `compat/` in addition to `profiles/`.
- **Verification:**
  - `nm -C build/tests/nw_core_isolation_test build/lib/nw/libnw-core.a build/lib/nw/render/libnw-render-viewer.a | rg 'nwn1::'`
    reports **zero** `nwn1::` symbols.
  - `rg -n 'profiles/nwn1' lib/ tools/ tests/ benchmarks/ fuzz/ tests_ext/ CMakeLists.txt`
    reports **zero** matches and `lib/nw/profiles/` does not exist.
  - `./scripts/ci/preflight.sh --static-only`: all checks passed.
  - `cmake --build --preset default` (GCC Release, Linux, zero warnings in modified/added
    files) + `ctest --preset default -j4`: **29/29 passed** (`100%`). Windows MSVC
    and macOS AppleClang CI runs remain unverified locally until pushed.
