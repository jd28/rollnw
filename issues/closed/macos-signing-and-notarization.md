# macOS Developer ID signing and notarization

Status: **Closed 2026-12-05** — Apple Developer Program enrollment activated,
Developer ID Application certificate and App Store Connect API notarization key
provisioned in the `macos-signing` GitHub Actions environment, and `macos-tools-sign`
dry-run on `main` passed end-to-end (Hardened Runtime signing, strict signature
and timestamp verification, `validate_tool_packages.cmake` execution, and
`xcrun notarytool submit --wait` `Accepted`).

## Completed deliverables

- `.github/workflows/ci.yml`: `macos-tools-sign` job imports the Developer ID
  Application `.p12` into an ephemeral keychain on `macos-15`, signs all bundled
  `*.dylib` files (`libSDL3.0.dylib`, `libslang*.dylib`,
  `libGameNetworkingSockets.dylib`) and all six executables (`rollnw-client`,
  `rollnw-server`, `mudl`, `smalls`, `smalls-lsp`, `smalls-datagen`) with
  `--options runtime --timestamp`, verifies strict signatures and timestamps,
  re-runs `scripts/ci/validate_tool_packages.cmake` under Hardened Runtime, and
  notarizes via `xcrun notarytool submit --wait`.
- `.github/workflows/vscode-extension.yml`: `sign-macos-binary` job reuses the
  same `macos-signing` environment to sign, verify, smoke-check (`--version`),
  and notarize `smalls-lsp-darwin-arm64` on `main` / `vscode-smalls/*` tags when
  `MACOS_SIGNING_ENABLED == 'true'` (or via `workflow_dispatch` `sign_macos: true`),
  and `package` explicitly downloads `smalls-lsp-darwin-arm64-signed` when signing ran.

## Verification & operational notes

- Verified on `macos-15` CI via `workflow_dispatch` (`sign_macos: true`) on `main`:
  all bundled dylibs and all 6 executables passed `codesign --verify --strict`,
  `validate_tool_packages.cmake` passed under Hardened Runtime with no relaxed
  entitlements, and `notarytool` returned `Accepted`.
- Gatekeeper launch check on a quarantined Apple Silicon download remains a
  recommended manual smoke test on first signed release.
- Repository variable `MACOS_SIGNING_ENABLED=true` enables automatic signing on
  releases (`ci.yml`) and `main`/tag extension builds (`vscode-extension.yml`).
