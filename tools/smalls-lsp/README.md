# Smalls language server

For completion, diagnostics and navigation in VS Code, [install the Smalls
extension](../vscode-smalls/README.md). It starts the server for you.

For another editor with Language Server Protocol support, configure it to
start `smalls-lsp` over standard input and output for `.smalls` files.
Pass `-I` for each directory that directly contains source files.

## Run locally

From a Linux checkout, build the binary with these commands.

```sh
cmake --preset linux-dev
cmake --build build --target smalls-lsp
```

The executable is `build/tools/smalls-lsp/smalls-lsp`. For example, add
`-I lib/nw/smalls/scripts/core` when launching from the checkout root.

[Module search paths](protocol.md#module-search-path) · [Supported features](protocol.md#capabilities) · [Position encoding](protocol.md#position-encoding)

If the editor reports unresolved imports, pass the folder containing
the package's source files. For example, `core.array` comes from
`core/array.smalls`, so the package directory is `core`.

For client implementations, see [transport and error handling](protocol.md).
