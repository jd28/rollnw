# Smalls in VS Code

1. Open the command palette and choose **Extensions: Install from VSIX...**.
   Select your Smalls package. To create one, [build it locally](#run-locally).
2. Open a project folder and a `.smalls` file. Try [a short script](../../lib/nw/smalls/docs/index.md).
3. Hover over a function to see its signature or press **F12** to jump
   to its definition. [All language features](../smalls-lsp/protocol.md#capabilities)

## Language server binary

The extension checks `smalls.lsp.path` first, then the bundled platform
binary, a local `bin/smalls-lsp` and finally `PATH`. Run **Smalls: Restart
Language Server** after replacing the binary.

## Module search paths

If imports fail, set `smalls.modulePaths` to your package directories.
Relative paths resolve against each workspace folder. Absolute paths and
`${workspaceFolder}` also work. The extension checks configured paths,
workspace folders, the checkout's `lib/nw/smalls/scripts` and the bundled
standard library, in that order.

Changes apply automatically. Untrusted workspaces cannot override the
server executable or module paths. See [the extension source](src/extension.ts)
for discovery details.

## Run locally

With Node.js and npm installed, run these commands in a Linux checkout.

```sh
cmake --preset linux-dev
cmake --build build --target vscode-smalls-vsix
```

The VSIX appears in `tools/vscode-smalls`. Open that folder in VS Code
and press **F5** to launch an Extension Development Host.
