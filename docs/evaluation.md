# Agent evaluation

`tests/agent_eval.py` hands 16 musician requests to Claude Code (print mode, only the cubase-mcp tools) and
checks the outcome in Cubase. Results are single runs; repeat with `--runs` before drawing fine conclusions.

## 2026-12-14, Claude Sonnet, cubase-mcp 0.6.0

| Run | Solved | Tool calls | Calls per task | Tool errors | Cost |
|---|---|---|---|---|---|
| 1 | 15/16 | 49 | 3.1 | 0 | $0.54 |
| 2 (after the fixes below) | 16/16 | 38 | 2.4 | 0 | $0.41 |

What run 1 showed:

- `delete_high` failed because of the task: "above C4" does not include C4, and the agent asked about it. The
  prompt now says "C4 included".
- `drum_beat` took 13 calls: the agent loaded Groove Agent kits on its own, rendered, heard silence and tried
  another kit. Groove Agent loads its samples in the background for about 15 s after `load_preset`; a render in
  that time is silent. `load_preset` / `set_instrument` now say so, and `analyze_audio` / `compare_tracks` add a
  hint when a render is silent within 30 s of loading an instrument.

Every task starts with about 23k input tokens per turn (Claude Code's system prompt plus the tool list); the
tool list itself is about 14k tokens.
