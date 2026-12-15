# Architecture

cubase-mcp is a VST3 plug-in that Cubase loads as an **extension** (a "project plug-in"). It runs an MCP server
inside the Cubase process and edits the open project through Cubase's own internal interfaces. The edits are
the same ones Cubase's editors make, so every change is undoable and shows up in the UI at once.

```
 MCP client (Claude, ...)                                Cubase process
 ───────────────────────          ┌──────────────────────────────────────────────────────────┐
  POST /mcp  (JSON-RPC)  ───────► │ mcp_server.cpp   HTTP + JSON-RPC (server thread)         │
                                  │      │                                                   │
                                  │ tools.cpp        tool table: schemas, hints, handlers    │
                                  │      │                                                   │
                                  │      ├─► project_api.cpp ──► internal project model      │
                                  │      │     (tracks, parts, notes, edit transactions)     │
                                  │      ├─► host_bridge.cpp ──► projectplugin.bundle        │
                                  │      │     (export mix, locators, transport, tempo map)  │
                                  │      └─► introspect.cpp  ──► command manager, debugging  │
                                  │                                                          │
                                  │ plugin.cpp       VST3 entry; gets the host context       │
                                  └──────────────────────────────────────────────────────────┘
```

## Components

| File | Role |
|---|---|
| `source/plugin.cpp` | VST3 factory and plug-in class (category `"Project Plugin Audio Class"`). In `initialize` it receives the host context, registers it, takes `IProjectPluginHost` from it and starts the MCP server. It is an audio effect with stereo pass-through, which is how Cubase hosts project plug-ins. |
| `source/mcp_server.cpp` | MCP Streamable HTTP transport on `127.0.0.1:7720/mcp`: one POST carries one JSON-RPC message (or, before 2025-06-18, a batch) and gets a JSON response; a `tools/call` with a progress token switches to an SSE response on its first progress report (`notifications/progress`, then the result). Cancellation: a closed response stream (2026-07-28) or `notifications/cancelled` (earlier revisions) sets the call's cancel flag (`Tools::CallContext`). No GET stream, no sessions. Serves both protocol eras on one endpoint: 2026-07-28 requests (version in `_meta`, `MCP-Protocol-Version`/`Mcp-Method`/`Mcp-Name` checked against the body, `server/discover`, `resultType` and cache hints, -32020/-32022 errors) and the `initialize` handshake of 2024-11-05 to 2025-11-25. Validates `Host` and `Origin`, handles chunked bodies. |
| `source/tools.cpp` | The tool table: name, title, description, JSON Schema, annotations and handler for each tool. It converts between musical positions and seconds and turns handler exceptions into `isError` results. |
| `source/project_api.cpp` | Musical API on Cubase's internal project model: reads the track/part/note tree and writes through edit transactions. Holds the tempo/time-signature map (`TimeMap`) and pitch names. |
| `source/host_bridge.cpp` | Requests to Cubase's `projectplugin.bundle` service (`IProjectPluginHost::request`, JSON in and out). Used for `ExportMix`, `Locators`, `Transport`, `CreateTracks` (audio import) and `GetMusicalTrack` (tempo, signatures, chords, keys). |
| `source/introspect.cpp` | Calls into Cubase objects with a crash guard (`runGuarded`), the Cubase command manager (`run_command`) and the debug tool `debug_inspect`. |
| `source/stdio_bridge.cpp` | `cubase-mcp-stdio`, a separate program for clients that only start local servers as processes (Claude Desktop, `.mcpb`). It reads JSON-RPC lines from stdin, POSTs each on its own thread (with the 2026-07-28 headers or the negotiated version) and writes the JSON answer or the SSE events to stdout. `notifications/cancelled` for a 2026-07-28 request closes its HTTP stream; for the handshake era it is forwarded. While nothing listens on the port it answers `initialize` itself with an empty tool list and sends `notifications/tools/list_changed` once the extension is reachable. |
| `source/projectplugin_iface.h` | Reconstructed declarations of the project plug-in interfaces. |

## Threading

Cubase's object model is single-threaded. The HTTP server accepts connections on its own thread and handles
each request on a short-lived worker thread. Everything that touches Cubase runs on the **main thread**:

- `project_api` and `introspect` run their work through `onMain` (a synchronous dispatch to the main queue)
  inside `runGuarded`, which also catches `SIGSEGV`/`SIGBUS` raised by a bad call and turns it into an error.
- `host_bridge` posts the request to the main queue and waits for Cubase's callback (with a timeout).

A tool call therefore blocks its HTTP request until Cubase has done the work. Typical calls take about 15 ms;
`export_mix` takes as long as the render.

During a render Cubase's main thread runs the export loop, which pumps its progress dialog but not the main
dispatch queue. Run loop timers in the common modes do fire there, so `macui.cpp` reaches the main thread through
such a timer (`runOnMainAnyMode`). A `RenderWatch` thread beside each render reports progress from the growing WAV
file (Cubase writes the header first, then the samples in order: fraction = data bytes / (seconds × byte rate); the
file is the `audiopreview*` file among the process's open files, since Cubase names its path only at the end) and,
once the call is cancelled, presses the cancel button of the export dialog: the one window that became visible
after the render started, with exactly one button in its accessibility tree (`accessibilityPerformPress`, in
process, so no accessibility permission and no dependence on the button's language).

## Edits and undo

Every editing tool builds one `IProjectEdit` transaction, adds its changes (insert, remove, set start/end,
set velocity, rename, insert or delete time) and commits it with a label such as `MCP: Noten schreiben`. Cubase
records this as one undo step, so `undo` (the `Edit/Undo` command) takes back a whole tool call.
`write_notes` that has to create a part first uses two steps: the part, then the notes.

Pitch has no undoable setter in Cubase. `edit_notes` therefore replaces a note whose pitch or timing changes: it
removes the old note and inserts a new one in the same transaction. The new note has a new id.

## Ids

Tracks, parts and notes are addressed by ids such as `trk_7a0fe12a28`, `prt_...` and `note_...`. An id is
derived from the address of the object's interface in memory. It is stable while the object exists and is
re-resolved on every call by walking the project tree, so a stale id never dereferences freed memory; it just
fails with "unknown id". After undo, re-read ids. Tracks can also be addressed by 1-based index or exact name.

## Time

Cubase's internal times are seconds. The tools speak bars and beats:

- `TimeMap` is built for each call from the tempo track and the signature track (`GetMusicalTrack`), with
  tempo changes and time-signature changes.
- Input positions: bar number, `"bar.beat.sixteenth.tick"` (120 ticks per sixteenth, as in Cubase's display)
  or `"<seconds>s"`.
- Output positions use `bar.beat.sixteenth.tick`; note starts and lengths are beats (quarter notes).
- Pitch names follow Cubase: C3 = 60.

## Security

- The server listens on the loopback interface only.
- Requests with a non-local `Host` header or a non-local `Origin` (including `null`) are rejected with 403. This
  protects against DNS rebinding: a web page in a browser cannot drive Cubase through the local port.
- There is no authentication: every local process can use the endpoint, as with other local MCP servers.
- The debug tools (`debug_inspect`, `raw_request`) can call arbitrary code in Cubase. They are off unless
  `CUBASE_MCP_DEBUG=1` is set for the Cubase process or the file
  `~/Library/Application Support/cubase-mcp/debug` exists.

## Testing

`cubase-mcp-testhost` runs the same MCP server code with Cubase stubbed out. `tests/protocol_test.py` checks the
transport, the JSON-RPC handling, the tool list and the error paths against it, or against the real extension
in Cubase. `tests/stdio_test.py` checks the stdio bridge in both protocol eras and with no server running.
`scripts/gen_tool_docs.py` generates [tools.md](tools.md) from `tools/list`.
The editing tools themselves need a running Cubase: `tests/live_test.py` checks them there by what they do to the
sound. CI (GitHub Actions) runs everything that needs no Cubase on every push; see [release.md](release.md).
