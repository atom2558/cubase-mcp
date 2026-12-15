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
- Listed in the official MCP Registry as `io.github.johannhartmann/cubase-mcp`.
- Release builds are made by GitHub Actions; Developer ID signing and notarization are used when the certificate
  is configured.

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

### Tested with
- Cubase Pro 16.0.5, macOS 27 on Apple silicon.
- Agent evaluation: 26 musician tasks, 52/52 runs solved with Claude Sonnet ([docs/evaluation.md](docs/evaluation.md)).

[1.0.0]: https://github.com/johannhartmann/cubase-mcp/releases/tag/v1.0.0
