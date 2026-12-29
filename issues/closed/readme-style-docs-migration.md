# README-Style Docs Migration

## Closed 2026-12-28

The [documentation site](../../docs/README.md) now builds from Markdown.
The legacy Sphinx tree and Read the Docs configuration have been retired.
The sections below preserve the original migration plan and acceptance criteria.

| Former topic | Current guide |
| --- | --- |
| Getting started and platform builds | [Project overview](../../README.md) and [build instructions](../../docs/build.md) |
| Library usage and kernel | [C++ library](../../lib/nw/README.md) and [module loading](../../lib/nw/docs/kernel.md) |
| Compatibility, file formats and resources | [Resource lookup](../../lib/nw/docs/resources.md) and [format readers](../../lib/nw/docs/formats.md) |
| Encoding and serialization | [Text and localization](../../lib/nw/docs/text.md) and [GFF and JSON](../../lib/nw/docs/serialization.md) |
| Runtime objects and rules | [Objects](../../lib/nw/docs/objects.md) and [game rules](../../lib/nw/docs/rules.md) |
| Scripts and rendering | [NWScript](../../lib/nw/docs/script.md), [Smalls](../../lib/nw/smalls/docs/index.md) and [renderer](../../lib/nw/render/README.md) |

The direct and CMake builds produced identical sites. The seven C++ guide
examples passed independent syntax checks against the Linux test build.
The Smalls example compiled and ran. The link check covered local pages,
fragments and assets. External sites and other platforms were outside the check.

## Data

The repository currently has two documentation styles:

- Local Markdown docs near the code, such as `README.md`,
  `lib/nw/gfx/README.md`, `lib/nw/render/README.md`, and `tools/mudl/README.md`.
- Older Sphinx/RST docs under `docs/`, including getting-started pages and
  structure notes for formats, i18n, kernel, objects, resources, rules, script,
  and serialization.

The old `docs/structure/model.rst` page was removed after its renderer-facing
content moved to `lib/nw/render/README.md` and `lib/nw/render/docs/*.md`.

## Direction

Prefer README-style Markdown docs located at the subsystem that owns the data or
tooling being described.

Each remaining RST page should be migrated only after it has a clear owner:

- build and usage notes: root `README.md` or a root-level `docs/*.md` Markdown
  page
- format notes: resource/content-format owner docs
- i18n, resources, objects, rules, script, and serialization: local subsystem
  README/docs files
- generated website index/navigation: remove only after all linked content has
  a replacement

## Migration Rule

Do not delete an RST page until the useful current content has a Markdown target.
Stale or obsolete text can be dropped instead of ported, but the deletion should
say where the live replacement is.

## Verification

For each migration slice:

- run a reference scan for removed page names and old ReadTheDocs URLs
- run `git diff --check`
- if the Sphinx tree still exists, make sure removed pages are also removed from
  `docs/index.rst` toctrees

## Generated Site Rendering

Resolved 2026-07-08:

- Generated HTML uses build-time Pygments highlighting, including a local
  Smalls lexer for `smalls` fenced code blocks.
- The docs Smalls lexer is intentionally presentation-only, but its keyword,
  literal, string, and operator surface is aligned with
  `lib/nw/smalls/Lexer.cpp`.
- Highlighting uses Pygments' built-in `zenburn` style. Pygments does not ship
  `wombat`, and `zenburn` is the closest muted dark style available without
  adding a custom theme file.
- Markdown table rendering is covered by the docs site test fixture and
  verified against the generated site output.

## Do Not Carry Forward

- Renderer or runtime policy in the old Sphinx `structure/` pages.
- Duplicated docs that must be updated in both RST and Markdown.
- ReadTheDocs links as the only source of current subsystem truth.
