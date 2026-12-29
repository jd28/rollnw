# rollnw | server

For a local game or a single editor, [open the project in the client](../client/README.md).
The client starts and stops its own server. Run `rollnw-server` separately
to connect several clients or keep a session running after one leaves.

## Start a local game

Use an [imported project](../client/docs/editing.md#command-line-import)
and a matching client and server build. The standalone host listens on
`127.0.0.1`. This example skips credentials for local testing.

```sh
rollnw-server --module ./example-project --mode live --bypass-authentication
```

Leave that terminal open. In the client choose **Play → Join Server**,
enter `127.0.0.1:5121` and click **Connect**.

## Choose a mode

| Mode | Use it for | Session limit |
| --- | --- | --- |
| `edit` (default) | Edit the same project with separate selections and undo histories | 8 editors |
| `preview` | Test gameplay in a separate simulation | 8 players |
| `live` | Run a game with optional [checkpoints](DEVELOPMENT.md#live-checkpoints) | 256 players |

These are configuration limits. Actual capacity depends on your workload.

## More tasks

- [Build a standalone server, prepare navigation or connect editors](DEVELOPMENT.md#build-and-run)
- [Configure access](DEVELOPMENT.md#configured-read-only-admission)
- [Check supported edits](../../issues/server-editor-coverage.md)
- [Watch the collaborative editing demo](https://youtu.be/RPTEqQSBILA)
- [Read the server roadmap](../../issues/rollnw-server-live-world-architecture.md)
