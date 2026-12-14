# cubase-mcp

An [MCP](https://modelcontextprotocol.io) server that runs **inside Cubase Pro 16** and edits the open project
live: read and write MIDI notes, create and rename tracks, insert or cut out sections, render a range to an
audio file to listen to it, and undo. It is built for an iterative loop:

> edit a section → render it and listen → change it → undo what got worse

Every edit is one named undo step in Cubase and appears in Cubase's editors immediately.

cubase-mcp is a VST3 plug-in that Cubase loads as an extension. It drives Cubase's own internal project and
edit interfaces, worked out by reverse engineering ([docs/internals.md](docs/internals.md)). It does not script
the UI, needs no MIDI Remote scripts and opens no dialogs.

> **Status:** experimental. Tested with Cubase Pro 16.0.5 on macOS (Apple Silicon). The internal interfaces are
> undocumented and may change with any Cubase update. Save your project before you let an agent loose on it.
> The internals are not pinned to that build: cubase-mcp recognizes the code it needs at run time and follows
> methods that moved; only what cannot be found unambiguously is refused. `cubase_status` shows how each was
> found ([docs/robustness.md](docs/robustness.md)).

## What it can do

| Tool | What it does |
|---|---|
| `project_overview` | Tempo map, time signatures, all tracks with their parts |
| `get_notes` | Notes of a track, optionally in a range: pitch, position, length, velocity |
| `write_notes` | Write notes; `replace` rewrites a section; creates or extends parts as needed |
| `edit_notes` | Change pitch, velocity, position or length of notes; delete notes |
| `get_controllers`, `write_controllers` | MIDI CC, pitchbend and aftertouch of a track |
| `quantize_notes`, `humanize_notes` | Quantize (with strength and swing) or humanize notes in a range |
| `quantize_audio` | Tighten an audio track: find the attacks in what it plays, slice its audio events there and move the slices to a grid (or only report the timing) |
| `add_track`, `update_track` | Add (MIDI, instrument, audio, folder, group or FX channel), rename, move into folders or delete tracks |
| `get_mixer`, `set_mixer` | Volume, pan, mute, solo and output routing (to groups or buses) of tracks and groups, audible right away |
| `list_plugins`, `get_inserts`, `set_insert`, `set_instrument` | Insert effects and instruments: load, bypass, remove |
| `list_presets`, `load_preset` | Browse the MediaBay's instrument and effect presets (factory content and your own); load a sound onto an instrument track or an effect setting into an insert slot |
| `get_plugin_params`, `set_plugin_params` | Read and set plug-in parameters (values or text such as `-12` dB or `On`) |
| `get_sends`, `set_send` | Sends to group/FX channels: destination, level, pre/post, on/off |
| `set_sidechain` | Feed a compressor's or gate's side-chain (insert or channel-strip module) from other tracks, e.g. kick ducks bass |
| `get_automation`, `write_automation` | Read and write volume, pan and mute automation (read switched on) |
| `get_markers`, `write_markers` | Markers and cycle markers (song sections) |
| `edit_time` | Insert time, cut a section out, or clear it, across all tracks |
| `create_part`, `edit_arrangement` | Create empty (named) MIDI parts; move, copy, duplicate, split or delete MIDI parts and audio events |
| `update_events` | Rename and trim parts and audio events; mute; volume, fade-in/out, pitch (transpose, fine-tune) and realtime time stretch of audio events |
| `set_tempo`, `set_time_signature` | Tempo of the song or a section; time signature changes |
| `get_channel_strip`, `set_channel_eq`, `set_channel_strip` | Channel EQ, gate, compressor, saturation, limiter |
| `import_audio` | New audio track with WAV/AIFF files at given positions |
| `export_mix` | Render a range of the mix (or of some tracks: a stem) to a file to listen to |
| `analyze_audio` | Render and measure a range: loudness (LUFS, range), true peak, RMS, frequency bands, stereo image, per-bar timeline; A/B comparison with an earlier render |
| `compare_tracks` | Render each of several tracks alone and compare them per frequency band: who leads which band, where tracks mask each other |
| `locators`, `transport` | Locators; play/stop/record/cycle; read and move the project cursor |
| `get_chords_and_keys` | Chord track and key signature events |
| `undo` | Undo or redo edit steps |
| `run_command`, `list_commands` | Any Cubase command from the Key Commands catalogue (quantize, split, …) |

Full reference with all parameters: [docs/tools.md](docs/tools.md).

Positions are bars (`9`, `9.5`), `"bar.beat.sixteenth.tick"` (`"5.3.1.0"`) or seconds (`"12.5s"`); note starts
and lengths are beats; pitches are MIDI numbers or names (C3 = 60). Example `write_notes` call:

```json
{
  "track": "Bass",
  "start": 9,
  "mode": "replace",
  "length": 4,
  "notes": [
    {"pitch": "C2", "start": 0,   "length": 1},
    {"pitch": "G1", "start": 1,   "length": 0.5},
    {"pitch": "A#1", "start": 1.5, "length": 0.5, "velocity": 90},
    {"pitch": "F1", "start": 2,   "length": 2}
  ]
}
```

## Requirements

- Cubase Pro 16 on macOS with Apple Silicon
- To build: CMake 3.25 or newer, Ninja, Xcode Command Line Tools

## Build

```bash
git clone --recurse-submodules https://github.com/johannhartmann/cubase-mcp.git
```

```bash
cd cubase-mcp
```

```bash
cmake -S . -B build -G Ninja
```

```bash
cmake --build build
```

This builds `build/VST3/Release/CubaseMCP.vst3` and `build/bin/Release/cubase-mcp-testhost`.

## Install

```bash
cp -R build/VST3/Release/CubaseMCP.vst3 ~/Library/Audio/Plug-Ins/VST3/
```

Start Cubase, open the right zone and activate **Cubase MCP** as an extension (it is listed among the project
plug-ins). Cubase loads it at every start from then on. The server listens on
`http://127.0.0.1:7720/mcp`; set `CUBASE_MCP_PORT` for the Cubase process to use another port.

Versions before 0.6.0 were installed as `FlowMCPBridge.vst3`. Delete that bundle when you install
`CubaseMCP.vst3`: both contain the same plug-in class.

## Connect a client

The endpoint speaks MCP's Streamable HTTP transport in both protocol eras: the stateless revision 2026-07-28
(`server/discover`, version and standard headers per request) and the `initialize` handshake of 2024-11-05 to
2025-11-25. Renders (`export_mix`, `analyze_audio`, `compare_tracks`, `quantize_audio`) report progress when the
request carries a progress token (the answer then becomes an SSE stream of `notifications/progress`, ending with the
result), and they can be cancelled: in 2026-07-28 by closing the response stream, before that by
`notifications/cancelled`. A cancelled render stops in Cubase within about a second and leaves no file behind. With
Claude Code:

```bash
claude mcp add --scope user --transport http cubase-mcp http://127.0.0.1:7720/mcp
```

Any other MCP client that supports Streamable HTTP can use the same URL. Cubase has to be running with the
extension active; `cubase_status` reports whether the extension is connected.

## Development

The MCP server can run without Cubase in a test host that answers "not connected" for everything that needs
Cubase:

```bash
build/bin/Release/cubase-mcp-testhost 7799 &
```

```bash
python3 tests/protocol_test.py http://127.0.0.1:7799/mcp
```

```bash
python3 tests/audio_test.py http://127.0.0.1:7799/mcp
```

`audio_test.py` checks `analyze_audio` against reference signals (EBU Tech 3341/3342 loudness, true peak, file formats,
spectrum, comparison).

In Cubase, with an empty scratch project open, the live suite checks every editing tool by what it does to the sound
(after each Cubase update):

```bash
python3 tests/live_test.py
```

The agent evaluation measures how well a model gets musicians' requests done with the tools: 16 tasks
(quantize, transpose, write a beat, mix, effects, markers, automation, presets, audio quantize, loudness ...),
each set up in the scratch project, handed to Claude Code in print mode with only the cubase-mcp tools, and
checked in Cubase. It reports success, tool calls, tool errors, tokens and cost per task; use it before changing
tool descriptions or merging tools. It needs a signed-in Claude Code CLI and spends model usage:

```bash
python3 tests/agent_eval.py --list
```

```bash
python3 tests/agent_eval.py --model sonnet --out eval.json
```

The protocol test also runs against the real extension (`http://127.0.0.1:7720/mcp`). After changing tools,
regenerate the reference:

```bash
CUBASE_MCP_DEBUG=1 build/bin/Release/cubase-mcp-testhost 7799 &
```

```bash
python3 scripts/gen_tool_docs.py http://127.0.0.1:7799/mcp > docs/tools.md
```

How the pieces fit together: [docs/architecture.md](docs/architecture.md). Cubase internals and the
reverse-engineering tools: [docs/internals.md](docs/internals.md), [docs/re/](docs/re/).

## Troubleshooting

- **Log:** `~/Library/Logs/CubaseMCP.log` (requests, tool calls, errors).
- **`not connected` / host not available:** the extension is not active in Cubase.
- **Connection refused:** Cubase is not running, the extension is not loaded, or another process uses port 7720
  (see the log).
- **403 Forbidden:** the request came with a non-local `Host` or `Origin` header. The server only accepts local
  requests, so web pages cannot drive Cubase.

## Security

The server listens on 127.0.0.1 only and rejects requests from web pages (DNS-rebinding protection). It has no
authentication: any local process can edit the open project. The debug tools that can call arbitrary code in
Cubase are off by default ([docs/internals.md](docs/internals.md#8-debug-tools)).

## License

Apache License 2.0, see [LICENSE](LICENSE) and [NOTICE](NOTICE).

Cubase and VST are trademarks of Steinberg Media Technologies GmbH. This project is not affiliated with or
endorsed by Steinberg or Yamaha.
