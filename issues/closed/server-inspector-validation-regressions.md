# Existing inspector and host-fixture regressions

> **Closed 2026-12-16.** Eleven inspector corrections passed. Both formerly outstanding Module tests passed with an owned loopback server on December 16. The [Module implementation evidence](server-module-authoring.md#implementation-evidence) supersedes the failed rename described below. [Platform checks](../server-client-plan.md#current-verification-limits) remain separate.

## Original record

Status: eleven inspector cases corrected; layout passes with loopback permission.
The remaining rename acceptance gap is tracked in [Module authoring](server-module-authoring.md).
Observed 2026-11-14 during the server-client structure cleanup.
These are not new failures caused by moving the three large translation units:
all 13 reproduce after restoring the exact pre-split source snapshots and CMake
source lists, rebuilding, and running the failing cases. The split sources were
then restored and rebuilt. No graphical/GPU execution was used.

## Observations

Eleven tests reject native Details rows with `Smalls object Details integer editor
is invalid`, or cannot find localized-text controls after that rejection. The
validation is in `tools/ui/smalls_object_properties.cpp`; do not weaken it to make
tests pass. Inspect profile field domains, initialized fixture values and editor
metadata together before choosing a correction.

Two host/module tests fail earlier: one temporary local server exits with code 1;
the other cannot canonicalize `build/tests/rollnw-client`. The server log is removed
with the fixture, so its underlying exit cause remains unverified. Preserve a log
on failure and verify fixture executable/stdlib discovery before attributing it
to transport or changing production behavior.

## Original failing cases (eleven inspector cases now pass)

- `ClientObjectEdits.ExistingLocStringRowsExposeExplicitStorageTargets`
- `ClientObjectEdits.PropsetLocStringEditReplacesTextRefAndRestoresUndoRedo`
- `ClientShellView.ModulePropertiesDefaultHiddenAndShareResizeWithoutChangingAreaVisibility`
- `ClientObjectWorkbench.ItemNamePreviewOpensLocalizedEditor`
- `ClientObjectWorkbench.ModuleNameRefreshesHomeDetailsAndSaves`
- `ClientObjectWorkbench.ItemNamePanelEditsStrrefAndMultilineGenderVariants`
- `ClientObjectWorkbench.ItemNameSourceChangeCommitsCurrentMultilineDraft`
- `ClientObjectWorkbench.ItemNameEscapeDiscardsMultilineDraft`
- `ClientObjectWorkbench.ItemNameEscapeRestoresStrrefPreview`
- `ClientObjectWorkbench.ItemNameSaveShortcutCommitsFocusedDraft`
- `ClientObjectWorkbench.ItemNameStrrefCommitsOnBlurAndPreviewFillsRow`
- `ClientObjectWorkbench.ItemNameStrrefInputEnforcesNumericBounds`
- `ClientObjectWorkbench.ItemNameSourceUsesStyledComboboxKeyboardPath`

## Evidence and completion gate

The 304-case cleanup run has 291 passes and these 13 pre-existing failures.
Evidence lives under `tmp/server-client-verification/structure-cleanup/`:
`verification-manifest.json`, `baseline-result.json`, `baseline.xml`, `baseline.log`,
`baseline-build.log` and `restored-build.log`. Separate batch logs/XML are in
`structure-cleanup-tests`, `structure-cleanup-remaining`,
`structure-cleanup-backend-wire` and `structure-cleanup-final`.

Close this issue only after the actual invalid row/host startup causes are
identified and all named tests pass with their assertions intact. These failures
remain acceptance gaps for editing; a successful mechanical refactor does not
close them.

## Inspector correction — Tier 1 plan (2026-11-14)

Input: native Details batches (up to 128 rows) validate reflected integer fields
against profile domains. The failing tests allocate zeroed Item propsets;
ItemStats.stack_size declares [1,65535]. The NWN item blueprint hook currently
initializes base-item visuals but does not initialize stack_size. First report
schema/field, row, actual value and bounds on rejection to confirm the cause.
Then initialize new-item authored defaults in the NWN profile and use that existing
profile batch hook in the relevant fixtures. Do not put NWN defaults in the pool,
clamp existing documents, or weaken inspector admission.

Platform/cost: Linux CPU/null-render tests; one extra scalar assignment per new
item if confirmed. Error formatting occurs only on rejection. Existing profile
batch initialization supplies the transform and ownership; no new production API.
The metadata is static, item values vary per object, and out-of-domain rows still
reject atomically. Plan B is to retain rejection and diagnose another actual row
if stack_size is not the failing input. Done: contextual rejection is verified;
new item Details and text/undo tests pass with original assertions, plus blueprint
creation regressions. Host/path failures remain a separate cause to investigate.


## Item initialization correction — verified (2026-11-14)

The contextual rejection confirmed the exact cause: `nwn1.propsets.ItemStats.stack_size`
was 0, outside its declared [1,65535] domain, with a valid target binding. Raw pool
allocation intentionally supplies zeroed state; it is not authored initialization.
The NWN new-item blueprint hook also omitted this nonzero authored default.

`nwn1/item.smalls::initialize_blueprint` now sets stack_size to 1. Relevant native
text fixtures use the existing `profile_initialize_blueprints` batch hook rather
than treating zeroed allocations as finished blueprints. The new-item publish test
also checks valid Details and stack_size=1 after saving and reloading. Existing
items are not clamped or rewritten; no NWN default was added to core storage.

Inspector integer rejection now reports owner, row, schema/field, element, value,
bounds and whether the target binding is valid. Validation and atomic rejection
remain intact. The raw-zero rejection was reproduced before fixture correction
in `tmp/server-client-verification/inspector-rejection-diagnostic/`.

Build passed at -j2. All 141 CPU/null-render checks pass: 67 ClientObjectEdits,
57 workbench/shell/command cases excluding the two separately open host cases,
and 17 ClientBlueprints. Exact test names and per-process XML/JSON are under
`tmp/server-client-verification/item-profile-defaults/verification-manifest.json`.
No runtime speed claim; no graphical or Windows validation.

Remaining open cases:

- `ClientShellView.ModulePropertiesDefaultHiddenAndShareResizeWithoutChangingAreaVisibility`
- `ClientObjectWorkbench.ModuleNameRefreshesHomeDetailsAndSaves`

The latter still assumes a synchronously opened, client-owned native Module after
`backend.open_project`; the current production path opens a server workspace.
Its intended Home/module rename acceptance must be migrated to the actual connected
path, not bypassed by adding a legacy local-open branch.

## Connected Home rename — Tier 1 correction (2026-11-14)

Direct reproduction identified the layout host failure as sandbox `socket()`
EPERM, not module data corruption. The approved headless runner outside the
sandbox passes that unchanged case. Keep loopback tests under that permission.

The remaining rename fixture assumes local synchronous module ownership and a
local Save command. Replace its setup with the real owned-server open, bounded
readiness/metadata pumping, Home record installation and the existing text control.
Submit through its capture/blur path, observe durable outcome and refreshed server
title, then verify personal undo/redo and native JSON after owned shutdown.
Inputs are one imported temporary module and one English name slot; no local
native-module mutation is allowed. Reuse BrowserHome, declared workbench bindings
and BrowserAuthoring; no alternate transport, mock reply or local-open fallback.

Linux CPU/null-render cost is one temporary child server and bounded loopback
batches. A 10-second deadline per async transition reports session/Home/authoring
failure; elapsed time alone never implies completion. Module/title data is owned
by existing snapshots. Done: the actual text control edits the server, Home title
refreshes, local undo/dirty state stays empty, server undo/redo works, and clean
shutdown materializes the new name. No GPU or Windows acceptance claim.


## Host investigation results (2026-11-14)

The unchanged layout case passes outside the socket-restricted sandbox; its exact
XML/JSON are in `tmp/server-client-verification/module-host-layout/`. A direct
server reproduction retained `/tmp/rollnw-module-fixture-server.log` showing
`socket()` EPERM and `Could not open loopback GNS listener`.

The renamed test still has its original name but now exercises the actual owned
server/Home path, received text, blur, durability, personal history and shutdown
save. It exposes a missing feature rather than a fixture-only path correction:
Module name/description write declarations and durable Module document support
are absent. See the active Tier 2 [implementation design](server-module-authoring.md).
The test remains red; no mock/local ownership path or disabled assertion hides it.
