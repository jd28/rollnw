# Release process

To check a packaged tool, run it with `--version` or `--build-info`.
For release notes, choose a snapshot.

- [2026.12.08](releases/2026.12.08.md)
- [2026.10.24](releases/2026.10.24.md)
- [2026.09.28](releases/2026.09.28.md)
- [2026.09.27](releases/2026.09.27.md)

[Prepare a distribution](#preparing-a-distribution) · [VS Code extension](#vs-code-extension) · [Verify packages](#verification)

## Versioning

rollnw's library lives at HEAD. A Git revision identifies library source; a
`YYYY.MM.DD[.N]` tag identifies a distribution snapshot; each executable's numeric
`tools/*/VERSION.txt` identifies its next tool release. The existing CMake project
number is legacy metadata, not another compatibility promise. Snapshots are not
LTS branches: fixes land on `main`, and users update to a newer revision.

Keep `main` buildable and test changes through the actual library consumers.
Document public source/behavior changes and migrations in release notes. Do not
promise cross-revision C++ ABI compatibility. Persisted project formats are a
separate contract: incompatible format changes need explicit version/migration
handling, not merely a tool version bump.

## Checking a branch

Open a pull request to start automatic checks. A newer run of the same
workflow on that PR cancels the older one. Pushing a feature branch
without a PR leaves CI idle.

The Linux, Windows and macOS tool packages are built and verified on
qualifying pushes to `main`, published releases and manual CI runs.
To check packaging before merging, select the pushed branch under
**Actions → CI → Run workflow** or run the following from that branch.

```sh
gh workflow run ci.yml --ref "$(git branch --show-current)"
```

## Preparing a distribution

Before preparing a release, build and run the **complete test suite twice**:
once with `ROLLNW_BUILD_RENDERER=ON` and once with `ROLLNW_BUILD_RENDERER=OFF`,
using separate build directories. Build all configured test dependencies and
run CTest without a test-name or GoogleTest filter. The renderer-enabled run
must have a working graphics environment and the required assets; skipped
graphics tests do not satisfy this gate. Focused regressions and graphics smoke
checks are useful during development but do not replace either full run.
Record both configurations and their results, and resolve failures before
declaring the release prepared. The final release commit must also pass CI
before tagging or publication.

Use a checkout with full history and all release tags. Set numeric tool versions
first. Components are `0..65535`, without leading zeroes, to fit Windows version
resources. A newly approved tool version must exceed its versions in ancestor
release manifests. This conservative rule includes changes inherited from the
library and bundled scripts. During `0.x`, call out incompatible changes in the
release notes; a number alone is not sufficient migration guidance.
Before post-release development, advance affected tools to their next planned
numeric versions. The build supplies the development suffix; do not put it back
in the VERSION.txt files. Keep the `.txt` extension: extensionless `VERSION`
shadows the C++ `<version>` header on case-insensitive filesystems.

For example, to approve just mudl and the client in a dated snapshot:

```sh
cmake -DROLLNW_RELEASE_TAG=2026.09.08 \
  '-DROLLNW_RELEASE_TOOLS=mudl;rollnw-client' \
  -P scripts/ci/prepare_release.cmake
```

This writes `release.json`; it does not commit, tag, push, or publish. Review and
commit the manifest, VERSION.txt changes, and release notes. Tag that exact commit.
Do not move published tags or replace their assets. A correction uses a new date
tag (or `.2`, `.3`, etc.) and new versions for newly approved tools.

An explicitly empty `-DROLLNW_RELEASE_TOOLS=` prepares a snapshot with no stable
tool approvals. Unselected tools remain visibly developmental, even when bundled
in a dated distribution. List each tool explicitly. Approval is
never inferred from a tool name, a directory change, or an optimized build.

For a local reproduction of an approved tagged build, configure with:

```sh
cmake --preset ci-linux-tools-package -DROLLNW_RELEASE_TAG=2026.09.08
cmake --build --preset ci-linux-tools-package \
  --target mudl rollnw-client rollnw-server smalls smalls-lsp smalls-datagen
```

When reusing that build directory for development, configure with
`-DROLLNW_RELEASE_TAG=` to clear the cached release request.

Stable identity requires all of the following: a clean Git checkout (including
untracked files/submodule changes), full history, the exact tag at HEAD, a
matching schema-1 manifest, matching tool versions, and no reused ancestor
release version. Invalid input fails configuration/build. Fetch all tags before
preparing or reproducing a release; a non-shallow clone can still be missing tags.

The dated GitHub **release-published** event starts the existing package workflow.
Package jobs depend on the test/sanitizer gates, and asset publication also waits
for the renderer/client smoke job. They build the tagged revision,
extract the packages, and run every included executable's `--version` and
`--build-info` against its packaged build record before uploading. The final job
archives those same verified install trees and attaches assets plus SHA256SUMS.
Creating a Git tag alone does not publish these distribution assets. The release
entry may be visible while its builds run; successful asset publication is gated.

When `WINDOWS_SIGNING_ENABLED` is `true`, CI signs and timestamps Windows
executables and DLLs with Azure Artifact Signing before creating the release ZIP.
Signature verification must pass before assets are published.

When `MACOS_SIGNING_ENABLED` is `true`, CI signs and timestamps the macOS arm64
executables and bundled dylibs (`libSDL3`, `libslang*`) with Hardened Runtime
using the Developer ID Application certificate in the `macos-signing` GitHub
environment (`APPLE_DEVELOPER_ID_CERT_B64`, `APPLE_DEVELOPER_ID_CERT_PASSWORD`),
re-runs package validation, and notarizes the package via `xcrun notarytool`
(`APPLE_NOTARY_KEY_B64`, `APPLE_NOTARY_KEY_ID`, `APPLE_NOTARY_ISSUER_ID`).
You can dry-run signing on `main` without publishing a release via the
`sign_macos` `workflow_dispatch` input.

## VS Code extension

The extension keeps its own `tools/vscode-smalls/package.json` version. Prepare
its matching tag with exactly the LSP approval:

```sh
cmake -DROLLNW_RELEASE_TAG=vscode-smalls/0.0.2 \
  -DROLLNW_RELEASE_TOOLS=smalls-lsp \
  -P scripts/ci/prepare_release.cmake
```

Commit and tag as above. The existing extension workflow builds and verifies
each native LSP binary, bundles its build record beside it, and checks the VSIX
contains matching records for all platforms and the extension package version.
This workflow produces a VSIX artifact; it does **not** publish to Marketplace.
The other tools do not become releases as a side effect of an extension tag.

## Identity data contract

`cmake/BuildIdentity.cmake` transforms the six numeric VERSION.txt
files, one checkout identity, the extension package version, and an optional
release approval into build-owned headers, Windows resources, and
`tool_versions/build-identity.json`. `release.json` contains exactly `schema`
(number `1`), `tag` (string), and `tools` (object mapping approved tool names to
exact numeric versions). The initial empty manifest approves nothing.

The generated record has schema `1`, full `revision`, `source_state`
(`clean`, `dirty`, or `unknown`), `release_tag`, `snapshot` (date tag or empty),
`extension_version`, and a `tools` object. Each tool entry includes those source
fields plus `tool`, `base_version`, `version`, and `channel` (`development` or
`release`). `--build-info` emits that tool entry. The record covers all six
identities. The package list determines which executables must be present.
Linux x64, Windows x64 and macOS arm64 packages include all six tools.

Examples of generated versions:

- Known development revision: `0.5.0-dev+g<12-character-revision>`.
- Locally changed source: the same version with `.dirty` appended.
- Source archive without Git: `0.5.0-dev+unknown`.
- Explicitly approved release: `0.5.0`, with revision retained in build info.

Git-less source archives can build but cannot certify a release. A tag without
`ROLLNW_RELEASE_TAG` still builds as development. The build refreshes identities
once before dependent targets compile and preserves timestamps when bytes match.
There are no runtime Git calls, date-clock stamping, library API additions, or
implicit network fetches. Do not edit source while building a release. For bug
reports, retain the packaged build record and checksums; `.dirty` is a warning,
not a reproducible description of local edits.

## Verification

```sh
ctest --test-dir build --output-on-failure \
  -R '^(build-identity|(rollnw-client|rollnw-server|mudl|smalls|smalls-lsp|smalls-datagen)-version)$'
cmake -DPACKAGE_ROOT=/path/to/extracted/package \
  '-DTOOLS=mudl;rollnw-client;rollnw-server;smalls;smalls-lsp;smalls-datagen' \
  -P scripts/ci/validate_tool_packages.cmake
```

Fixture tests create isolated Git repositories and compile/install small probes
to cover development, dirty, archive, release, incremental refresh, manifest and
version errors, and independent extension releases. They do not create tags in
the working repository or exercise external publication services.
