# Changelog

All notable changes to Cubase MCP. Versions follow [Semantic Versioning](https://semver.org): the version
describes the MCP tool interface (tool names, parameters, results); support for new Cubase builds can come in any
release.

## [1.0.0] - 2026-12-15

First official release.

### Installation
- One-line installer (`install.sh`): downloads the release, verifies its SHA-256 checksum, installs the extension
  for the current user and moves an earlier copy (or the old `FlowMCPBridge.vst3`) to the Trash; `--uninstall`.
- `cubase-mcp-stdio`: a stdio bridge for clients that only start local servers as processes (Claude Desktop).
  It answers on its own while Cubase is not running and announces the tools once the extension is reachable.
- `cubase-mcp.mcpb`: MCP bundle for Claude Desktop and other MCPB clients (one click to install).
- Signed and notarized releases are listed in the official MCP Registry as `io.github.johannhartmann/cubase-mcp`.
- Release builds are made by GitHub Actions from a version tag. Every file is checked before publication
  (`scripts/verify_release.sh`: checksums, signatures, versions, the `.mcpb` checksum in `server.json`); a public
  release requires Developer ID signing and accepted notarization, otherwise the tag becomes a prerelease.

### Tools
- Notes and controllers: `get_notes`, `write_notes`, `edit_notes`, `quantize_notes`, `humanize_notes`,
  `get_controllers`, `write_controllers`.
- Tracks, parts and time: `add_track`, `update_track`, `create_part`, `edit_arrangement`, `update_events`,
  `edit_time`, `set_tempo`, `set_time_signature`, `get_markers`, `write_markers`, `import_audio`.
- Mixing: `get_mixer`, `set_mixer`, sends, side-chains, channel strip and EQ, automation, insert effects,
  instruments, plug-in parameters, MediaBay presets.
- Listening: `export_mix` (mix or stems), `analyze_audio` (loudness, true peak, spectrum, stereo, timeline,
  A/B), `compare_tracks` (masking per band), `quantize_audio` (audio timing).
- Long renders report progress and can be cancelled (closing the stream in 2026-07-28, `notifications/cancelled`
  before); a cancelled render stops in Cubase within about a second and leaves no file.
- MCP 2026-07-28 (stateless) and the handshake revisions 2024-11-05 to 2025-11-25 on one endpoint.
- Internals of Cubase are found at run time by their code, not by fixed addresses; `cubase_status` reports how.

### Musical context
- `get_selection`: the parts, audio events and MIDI notes selected in Cubase (with track and part ids) and the
  locators. What cannot be read (selected tracks, editor focus, range selection, cursor) is listed as unsupported,
  apart from an empty selection. `quantize_notes` and `humanize_notes` take the selected note ids; a note that has
  changed since is refused instead of widening the edit.
- `project_summary`: a bounded, deterministic summary of a large project (about a seventh of `project_overview` for
  60 tracks) with sections, tempo and meter changes, the key when the project has a key track (otherwise marked
  unknown, never guessed), tracks with content, selection and the active section.
- Menu bar companion `Cubase MCP.app` (optional; [docs/companion.md](docs/companion.md)): five connection states
  with advice, a setup walkthrough checked live, overview and a read-only connection test over HTTP and stdio;
  Activity with change sets and Revert (plan first); Access editing `access.json`; Connect (bundled MCPB for Claude
  Desktop, merging the bridge into Claude Desktop's configuration without touching other servers or registering
  twice, Claude Code command, HTTP and stdio configurations); Listen: render A, let the assistant change something,
  render B, synchronized looped A/B/B−A playback at matched loudness (never louder, files unchanged), Keep or
  Revert, records that survive a restart; Updates with rollback. Built with `swiftc` (`scripts/build_companion.sh`),
  core tested in CI, workflows tested against Cubase (`companion-live-test`), every page rendered in simulated
  states light and dark (`--snapshot`).
- Demo song: 16 bars in A minor with stock instruments, built through MCP in an empty project (no project file to
  ship), with prompts, expected results and how to take each back.
- `install.sh`: refuses while Cubase runs and when a system-wide copy exists, keeps the replaced version,
  `--rollback`, installs the companion to `~/Applications`, uninstall removes it too. `tests/installer_test.sh`
  (install, upgrade, rollback, forward, deferral, duplicate, interrupted download, broken archive, uninstall, versions
  of extension, bridge, app and MCPB after each) runs in CI and for releases.
- `cubase_status` reports the open project (`project`: open, id, name, tracks); `list_changes` the project of each set.
- The live suite checks that the project starts at 120 BPM (a leftover tempo made the audio checks fail).
- Change sets: `begin_changes` / `end_changes` name a group of changes, `list_changes` shows them per client with
  recovery kind and real undo counts (in memory, last 100 sets), `revert_changes` plans and then takes a set back:
  restores where the value is still what the set left (a value changed since is a conflict and stays), Cubase undo
  only when the project's content is exactly as the set left it and no later undo steps exist, otherwise deleting
  only the notes (found by id, or by content after undo/redo renumbered them), parts and tracks the set created. A
  set from another project is refused.
- Access modes in `~/Library/Application Support/cubase-mcp/access.json`: paused, observe, assist, full, per client
  (by name prefix), with consent for `run_command`, recording and `discard` in assist; a global pause that also
  cancels a running render. Enforced in the extension for HTTP and stdio; `cubase_status` reports the mode.
- `analyze_harmony`: chords per bar (or half bar, beat) estimated from the notes, with inversions, confidence and
  alternatives (C6 / Am7/C), and the key with candidates, ambiguity (relative keys) and modulations. Drum tracks
  are left out; too little material is reported as insufficient evidence. The chord and key signature tracks are
  returned apart.
- `analyze_timing`: offsets against the grid (ms and ticks), early/late, swing, velocity per grid step, for MIDI
  notes or the attacks of an audio track. `transfer_groove`: moves notes onto another track's groove with a strength
  (missing beats use the grid step's average; pitch and length stay), with a dry run and one undo step.
- `compare_reference`: a mix section against an excerpt of a reference file (independent ranges): raw loudness and
  peak differences, tonal balance matched by the median band difference (a gain change shows no tonal change),
  dynamics, stereo, and the limits of the comparison (no alignment, short or silent excerpts, sample rates).
- Positions after a tempo change no longer print as the last tick of the bar before (13.1.1.0, not 12.4.4.119).

### Events
- What happened in Cubase between two calls ([docs/events.md](docs/events.md)): `project.edited` (by the user in
  Cubase's window, with the tracks touched and the change sets that may conflict, or by another MCP client),
  `project.opened`, `project.closed`, `selection.changed`, `render.finished`. Edits by the user are detected from
  Cubase's own change notification; a client's edits are never taken for the user's.
- `mixer.changed` (faders, pan, mute, solo, inserts, sends, the channel EQ and the channel strip modules with their
  parameters changed by hand), `transport.started` / `transport.stopped` (by the user
  or a client), and the feature `events` in `diagnostics`.
- The companion listens to `events/stream`: Activity and Listen refresh at once, list your edits in Cubase and mark
  change sets you changed by hand since.
- `run_command` names the window it acted in, and `in: "project"` gives the focus to the project window first (after
  a project is opened the Pool has it, and Select All then selected in the Pool while reporting success).
- Every tool result carries `since_your_last_call` when something happened since the client's previous call.
- `get_events` and `wait_for_event` (returns on the first matching event; progress, cancellable).
- The MCP Events extension (`io.modelcontextprotocol/events`, SEP-3415) on the 2026-07-28 endpoint: `events/list`,
  `events/poll`, `events/stream`, also through `cubase-mcp-stdio`. `tests/events_test.py` covers all three ways.

### Recovery
- Every result of a change carries `recovery`: the undo steps the call actually recorded in Cubase (counted, also
  when a call fails half-way), the exact calls that restore mixer, send, EQ, strip, plug-in parameter, bypass,
  side-chain and locator values (which Cubase does not undo), or what was lost.
- Replacing or removing a loaded plug-in, strip module or instrument loses its settings and is refused unless the
  call passes `discard: true`. Loading the same plug-in again keeps it.
- The documentation no longer claims that every edit is one undo step.

### Robustness
The extension runs inside Cubase, so nothing a client sends may end or freeze Cubase:
- HTTP server: no exception leaves a connection thread (a malformed JSON-RPC field gets a 400 answer); no SIGPIPE
  when a client goes away mid-answer; at most 64 connections; the whole request must arrive within 30 s and a client
  that stops reading is dropped after 10 s; chunk sizes are checked; JSON nested deeper than 64 levels is refused;
  answers replace invalid UTF-8 instead of failing. Before Cubase unloads the extension, running connections are
  ended.
- Tool calls: an exception outside a handler becomes an error result; positions, grids and numbers must be finite
  (positions within 10^6 s); a render is at most four hours; automation ramps have at most 4096 steps and a call 20000
  points; `compare_tracks` takes at most 12 tracks; a note, part or marker id may appear only once per edit; a
  render of tracks that cannot be soloed fails instead of rendering the whole mix.
- The crash guard only catches faults of the guarded call on the main thread; a fault on another thread (audio
  engine, another plug-in) goes to the handler that was there before, so Cubase's crash report stays right.
- A wrong value type in `access.json` means observe, like a broken file. Audio files are read only as far as they
  are long, whatever their header claims. A host request that timed out before Cubase's main thread got to it is
  dropped instead of running later.
- Event watcher: exceptions are contained, the change hooks are thread-safe and stopping never waits for a lock held
  by a tool call. It holds a reference on the project it watches, so it can always take its change notification
  away again (also from a project that stays open in the background after a switch, or was closed meanwhile), and
  a new project can never be taken for the old one because it happens to get the same address.
- Debug tools run guarded; their handles say whether they hold a reference, borrowed ones are forgotten when the
  project changes, at most 1000 are kept, and everything they registered is removed before Cubase unloads the
  extension.
- `write_automation` checks its input before Cubase creates the automation lane: a refused call leaves no empty lane
  (which would have no undo step). Objects made for an edit that is then refused are released, and the preset
  loading paths look up every Cubase function before they allocate anything.
- The log (`~/Library/Logs/CubaseMCP.log`) is rotated at 10 MB and keeps one older file.
- `tests/robustness_test.py` sends malformed and hostile input to the test host (which, like Cubase, does not ignore
  SIGPIPE) and checks that it keeps answering.

### Compatibility and diagnostics
- `diagnostics`: per feature verified, untested or unavailable on the running Cubase build, with the reason and
  what to do; how the internals were found; tool call and failure counts. No project or track names, paths,
  musical content, arguments or error texts. `cubase_status` lists the feature states.
- [docs/compatibility.md](docs/compatibility.md): the checked builds with their evidence.
- The live suite and the agent evaluation refuse to run in anything but a new, empty scratch project.

### Contributing
- [CONTRIBUTING.md](CONTRIBUTING.md), issue forms for regressions, Cubase version reports and musical feature
  requests, [SECURITY.md](SECURITY.md).

### Tested with
- Cubase Pro 16.0.5, macOS 27 on Apple silicon.
- Agent evaluation with Claude Sonnet: 29 musician tasks, 52/52 runs of the first 26 and 3/3 of the musical-context
  tasks solved ([docs/evaluation.md](docs/evaluation.md)).
- Live suite: 211 checks in Cubase, including events; edits by hand, selection and project open and close checked as
  events ([docs/compatibility.md](docs/compatibility.md)).

[1.0.0]: https://github.com/johannhartmann/cubase-mcp/releases/tag/v1.0.0
