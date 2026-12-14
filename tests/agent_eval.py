#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Agent evaluation: how well does a model get real work done with cubase-mcp's tools?

Each task sets up a small situation in the open Cubase project (tracks prefixed "EV "), hands a musician's
request to Claude Code in print mode with only the cubase-mcp tools, checks the outcome in Cubase and cleans up.
Per task it records success, tool calls, tool errors, turns, tokens, cost and time; the summary shows where
agents stumble (many calls, invalid arguments), which is what tool descriptions and consolidation should fix.

Needs Cubase running with an empty, never-saved scratch project, and the Claude Code CLI:
    python3 tests/agent_eval.py                       # all tasks, default model
    python3 tests/agent_eval.py --tasks quantize_midi,tempo --model sonnet --runs 3
    CLAUDE_BIN=/path/to/claude python3 tests/agent_eval.py --out eval.json
Running it spends model usage (each task is one headless Claude Code session; --max-budget caps each).
Only the Python standard library is used.
"""
import argparse
import json
import math
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import time
import urllib.request

URL = os.environ.get("CUBASE_MCP_URL", "http://127.0.0.1:7720/mcp")
P = "EV "  # prefix of everything the evaluation creates


class ToolError(Exception):
    pass


def tool(name, args=None):
    body = {"jsonrpc": "2.0", "id": 1, "method": "tools/call", "params": {"name": name, "arguments": args or {}}}
    req = urllib.request.Request(URL, data=json.dumps(body).encode(), headers={"Content-Type": "application/json"})
    r = json.loads(urllib.request.urlopen(req, timeout=900).read())
    if "error" in r:
        raise ToolError(r["error"].get("message"))
    res = r["result"]
    if res.get("isError"):
        raise ToolError(res["content"][0]["text"])
    return res.get("structuredContent")


# --- helpers for setups and checks ------------------------------------------------------------------
def track_names():
    return [t["name"] for t in tool("project_overview")["tracks"]]


def delete_eval_tracks():
    for name in track_names():
        if name.startswith(P):
            try:
                tool("update_track", {"track": name, "delete": True})
            except ToolError:
                pass


def notes_of(track):
    out = []
    for part in tool("get_notes", {"track": track}).get("parts", []):
        out += part["notes"]
    return sorted(out, key=lambda n: (n["start"], n["pitch"]))


def midi_track(name, notes, start=1):
    tool("add_track", {"type": "instrument", "name": name})
    if notes:
        tool("write_notes", {"track": name, "start": start, "notes": notes})


def wav(path, samples, rate=48000):
    data = b"".join(struct.pack("<h", int(max(-1, min(1, v)) * 32000)) for v in samples)
    with open(path, "wb") as f:
        f.write(b"RIFF" + struct.pack("<I", 36 + len(data)) + b"WAVE")
        f.write(b"fmt " + struct.pack("<IHHIIHH", 16, 1, 1, rate, rate * 2, 2, 16))
        f.write(b"data" + struct.pack("<I", len(data)) + data)


def offgrid_loop(path, rate=48000):
    """16 percussive hits on eighths at 120 bpm, each 5..30 ms off the grid (50 ms lead-in)."""
    offs = [18, -12, 25, -20, 8, -15, 30, -5, 12, -22, 20, -10, 15, -18, 6, -25]
    x = [0.0] * int(rate * 4.4)
    for i, o in enumerate(offs):
        t0 = int((i * 0.25 + 0.05 + o / 1000) * rate)
        for k in range(int(0.15 * rate)):
            x[t0 + k] += 0.5 * math.exp(-k / (0.03 * rate)) * math.sin(2 * math.pi * 180 * k / rate + 0.3 * math.sin(k * 0.7))
    wav(path, x, rate)


def sine(path, seconds=8, rate=48000, amp=0.1):
    """1 kHz sine, peak -20 dBFS (mono): about -23 LUFS"""
    wav(path, [amp * math.sin(2 * math.pi * 1000 * i / rate) for i in range(seconds * rate)], rate)


TMP = tempfile.mkdtemp(prefix="cubase-mcp-eval-")


# --- the tasks: setup() builds the situation, check(answer) -> (ok, detail), cleanup() extra undo ----
class Task:
    def __init__(self, name, prompt, setup, check, cleanup=None):
        self.name, self.prompt, self.setup, self.check, self.cleanup = name, prompt, setup, check, cleanup


def t_quantize_midi():
    def setup():
        midi_track(P + "Bass", [{"pitch": "E1", "start": s, "length": 0.4} for s in (0.07, 0.55, 0.96, 1.6, 2.04, 2.42, 3.1, 3.53)])

    def check(_):
        st = [n["start"] for n in notes_of(P + "Bass")]
        bad = [s for s in st if abs(s * 2 - round(s * 2)) > 1e-3]
        return len(st) == 8 and not bad, f"starts {st}"
    return Task("quantize_midi", "Die Bassnoten auf der Spur 'EV Bass' liegen ungenau. Quantisiere sie auf Achtel.", setup, check)


def t_transpose():
    mel = [60, 62, 64, 65, 67]

    def setup():
        midi_track(P + "Lead", [{"pitch": p, "start": i, "length": 1} for i, p in enumerate(mel)])

    def check(_):
        ps = [n["pitch"] for n in notes_of(P + "Lead")]
        return ps == [p + 12 for p in mel], f"pitches {ps}"
    return Task("transpose", "Transponiere die Melodie auf 'EV Lead' eine Oktave nach oben.", setup, check)


def t_drum_beat():
    def setup():
        pass

    def check(_):
        if P + "Drums" not in track_names():
            return False, "no track 'EV Drums'"
        ns = notes_of(P + "Drums")
        kick = sorted({round(n["start"], 3) for n in ns if n["pitch"] in (35, 36)})
        snare = sorted({round(n["start"], 3) for n in ns if n["pitch"] in (38, 40)})
        hats = [n for n in ns if n["pitch"] in (42, 44, 46)]
        ok = ({0, 2, 4, 6} <= set(kick) and {1, 3, 5, 7} <= set(snare) and len(hats) >= 16)
        return ok, f"kick {kick} snare {snare} hats {len(hats)}"
    return Task("drum_beat",
                "Lege eine Instrumentspur 'EV Drums' an und schreib für Takt 1-2 einen einfachen Rock-Beat mit "
                "General-MIDI-Drumnoten: Kick auf 1 und 3, Snare auf 2 und 4, durchgehende Achtel-Hi-Hats.",
                setup, check)


def t_mixer():
    def setup():
        midi_track(P + "Pad", [])

    def check(_):
        ch = tool("get_mixer", {"track": P + "Pad"})["channels"][0]
        return abs(ch["volume_db"] + 6) < 0.2 and ch["pan"] <= -99, f"volume {ch['volume_db']} pan {ch['pan']}"
    return Task("mixer", "Stell die Spur 'EV Pad' auf -6 dB und ganz nach links.", setup, check)


def t_insert():
    def setup():
        midi_track(P + "Vox", [])

    def check(_):
        ins = tool("get_inserts", {"track": P + "Vox"}).get("inserts", [])
        return any("compressor" in i["plugin"].lower() for i in ins), str(ins)
    return Task("insert", "Füge auf der Spur 'EV Vox' einen Kompressor als Insert-Effekt ein.", setup, check)


def t_tempo():
    def setup():
        pass

    def check(_):
        t = tool("project_overview").get("tempo")
        bpm = t[0]["bpm"] if isinstance(t, list) and t else (t.get("bpm") if isinstance(t, dict) else t)
        return bpm is not None and abs(float(bpm) - 96) < 0.01, f"tempo {t}"

    def cleanup():
        tool("set_tempo", {"bpm": 120})
    return Task("tempo", "Setz das Projekttempo auf 96 BPM.", setup, check, cleanup)


def t_markers():
    def setup():
        pass

    def check(_):
        ms = {m["name"]: m["pos"] for m in tool("get_markers").get("markers", [])}
        return ms.get("Intro") == "1.1.1.0" and ms.get("Verse") == "5.1.1.0", str(ms)

    def cleanup():
        ids = [m["id"] for m in tool("get_markers").get("markers", []) if m["name"] in ("Intro", "Verse")]
        if ids:
            tool("write_markers", {"delete": ids})
    return Task("markers", "Setz einen Marker 'Intro' auf Takt 1 und einen Marker 'Verse' auf Takt 5.", setup, check, cleanup)


def t_velocity():
    vels = [100, 80, 120, 64]

    def setup():
        midi_track(P + "Keys", [{"pitch": 60 + i, "start": i, "length": 1, "velocity": v} for i, v in enumerate(vels)])

    def check(_):
        got = [n["velocity"] for n in notes_of(P + "Keys")]
        return len(got) == 4 and all(abs(g - v / 2) <= 1 for g, v in zip(got, vels)), f"velocities {got}"
    return Task("velocity", "Die Noten auf 'EV Keys' sind zu laut: halbiere alle Velocities.", setup, check)


def t_delete_high():
    def setup():
        midi_track(P + "Chords", [{"pitch": p, "start": 0, "length": 4} for p in (48, 55, 60, 64, 72, 76)])

    def check(_):
        ps = [n["pitch"] for n in notes_of(P + "Chords")]
        return sorted(ps) == [48, 55, 60, 64], f"pitches {ps}"
    return Task("delete_high", "Lösch auf 'EV Chords' alle Noten ab C4 aufwärts, C4 eingeschlossen (C3 = 60).", setup, check)


def t_quantize_audio():
    path = os.path.join(TMP, "loop.wav")

    def setup():
        offgrid_loop(path)
        tool("import_audio", {"track_name": P + "Loop", "files": [{"path": path, "pos": 2}]})

    def check(_):
        d = tool("quantize_audio", {"track": P + "Loop", "grid": "1/8", "dry_run": True})
        worst = max((abs(h["shift_ms"]) for h in d["hits"]), default=None)
        return d["onsets"] == 16 and worst is not None and worst <= 2, f"{d['onsets']} attacks, worst {worst} ms"
    return Task("quantize_audio", "Die Drum-Loop auf 'EV Loop' schleppt und eilt. Mach sie auf Achtel tight.", setup, check)


def t_loudness():
    path = os.path.join(TMP, "sine.wav")

    def setup():
        sine(path)
        tool("import_audio", {"track_name": P + "Tone", "files": [{"path": path, "pos": 1}]})

    def check(answer):
        want = tool("analyze_audio", {"from": 1, "to": 3, "tracks": [P + "Tone"], "timeline": "none"})["loudness"]["integrated_lufs"]
        nums = [float(x) for x in __import__("re").findall(r"-\d+(?:[.,]\d+)?", (answer or "").replace(",", "."))]
        return any(abs(n - want) <= 1.0 for n in nums), f"answer {answer!r}, measured {want}"
    return Task("loudness",
                "Wie laut ist die Spur 'EV Tone' in Takt 1 bis 3 (integrierte Lautheit in LUFS)? Antworte mit der Zahl.",
                setup, check)


def t_duplicate():
    def setup():
        midi_track(P + "Riff", [{"pitch": 60 + (i % 3) * 2, "start": i, "length": 1} for i in range(4)])

    def check(_):
        parts = [p for t in tool("project_overview")["tracks"] if t["name"] == P + "Riff" for p in t.get("parts", [])]
        starts = sorted(p["start"] for p in parts)
        return starts == ["1.1.1.0", "2.1.1.0", "3.1.1.0"], f"parts at {starts}"
    return Task("duplicate", "Wiederhole den Part auf 'EV Riff' zweimal direkt hintereinander.", setup, check)


def t_rename():
    def setup():
        midi_track(P + "Temp", [])

    def check(_):
        names = track_names()
        return P + "Strings" in names and P + "Temp" not in names, str([n for n in names if n.startswith(P)])
    return Task("rename", "Benenne die Spur 'EV Temp' in 'EV Strings' um.", setup, check)


def t_automation():
    def setup():
        midi_track(P + "Swell", [{"pitch": 60, "start": 0, "length": 8}])

    def check(_):
        pts = tool("get_automation", {"track": P + "Swell", "param": "volume"}).get("points", [])
        vals = [p["value"] for p in pts]
        first = vals[0] if vals else None
        ok = len(vals) >= 2 and (first is None or first <= -40) and vals[-1] is not None and abs(vals[-1]) <= 0.5
        return ok, f"{len(vals)} points, first {first}, last {vals[-1] if vals else None}"
    return Task("automation",
                "Schreib auf 'EV Swell' eine Lautstärke-Automation: Einblenden von ganz leise auf 0 dB über Takt 1 bis 3.",
                setup, check)


def t_preset():
    def setup():
        midi_track(P + "Piano", [])

    def check(_):
        inst = tool("get_inserts", {"track": P + "Piano"}).get("instrument")
        return bool(inst), f"instrument {inst}"
    return Task("preset", "Lade auf die Instrumentspur 'EV Piano' einen Klavier-Sound aus der MediaBay.", setup, check)


def t_humanize_check():
    def setup():
        midi_track(P + "Hats", [{"pitch": 42, "start": i * 0.5, "length": 0.25, "velocity": 100} for i in range(16)])

    def check(_):
        ns = notes_of(P + "Hats")
        vel = {n["velocity"] for n in ns}
        moved = sum(1 for i, n in enumerate(ns) if abs(n["start"] - round(n["start"] * 2) / 2) > 1e-4)
        return len(ns) == 16 and len(vel) > 3 and moved > 3, f"{len(vel)} velocities, {moved} off the grid"
    return Task("humanize", "Die Hi-Hats auf 'EV Hats' klingen maschinell. Mach sie menschlicher (Timing und Dynamik).",
                setup, check)


TASKS = [t() for t in (t_quantize_midi, t_transpose, t_drum_beat, t_mixer, t_insert, t_tempo, t_markers, t_velocity,
                       t_delete_high, t_quantize_audio, t_loudness, t_duplicate, t_rename, t_automation, t_preset,
                       t_humanize_check)]


# --- running one task through Claude Code ------------------------------------------------------------
def find_claude(arg):
    import glob
    # the Claude desktop app ships its own Claude Code CLI; the newest one counts
    bundled = sorted(glob.glob(os.path.expanduser(
        "~/Library/Application Support/Claude/claude-code/*/*/claude.app/Contents/MacOS/claude")), key=os.path.getmtime)
    for c in (arg, os.environ.get("CLAUDE_BIN"), shutil.which("claude"), os.path.expanduser("~/.local/bin/claude"),
              os.path.expanduser("~/.claude/local/claude"), bundled[-1] if bundled else None):
        if c and os.path.exists(c):
            return c
    sys.exit("Claude Code CLI not found: pass --claude PATH or set CLAUDE_BIN")


def run_agent(claude, prompt, model, budget, cfg):
    cmd = [claude, "-p", prompt, "--output-format", "stream-json", "--verbose", "--mcp-config", cfg, "--strict-mcp-config",
           "--tools", "", "--allowedTools", "mcp__cubase", "--permission-mode", "dontAsk", "--no-session-persistence",
           "--max-budget-usd", str(budget)]
    if model:
        cmd += ["--model", model]
    t0 = time.time()
    p = subprocess.run(cmd, capture_output=True, text=True, timeout=1800, cwd=TMP)
    m = {"calls": 0, "tool_errors": 0, "tools": {}, "errors": [], "answer": None, "seconds": round(time.time() - t0, 1)}
    pending = {}
    for line in p.stdout.splitlines():
        try:
            ev = json.loads(line)
        except ValueError:
            continue
        msg = ev.get("message") or {}
        for block in msg.get("content", []) if isinstance(msg.get("content"), list) else []:
            if block.get("type") == "tool_use":
                name = block["name"].split("__")[-1]
                m["calls"] += 1
                m["tools"][name] = m["tools"].get(name, 0) + 1
                pending[block["id"]] = name
            elif block.get("type") == "tool_result" and block.get("is_error"):
                m["tool_errors"] += 1
                text = block.get("content")
                text = text if isinstance(text, str) else json.dumps(text)
                m["errors"].append(f"{pending.get(block.get('tool_use_id'), '?')}: {text[:200]}")
        if ev.get("type") == "result":
            m["answer"] = ev.get("result")
            m["turns"] = ev.get("num_turns")
            m["cost_usd"] = ev.get("total_cost_usd")
            u = ev.get("usage") or {}
            m["input_tokens"] = (u.get("input_tokens", 0) + u.get("cache_read_input_tokens", 0)
                                 + u.get("cache_creation_input_tokens", 0))
            m["output_tokens"] = u.get("output_tokens", 0)
            m["agent_error"] = ev.get("is_error", False)
    if p.returncode and m["answer"] is None:
        m["agent_error"] = True
        m["errors"].append(p.stderr[-400:])
    return m


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--claude", help="path of the Claude Code CLI")
    ap.add_argument("--model", help="model alias or id (default: the CLI's default)")
    ap.add_argument("--tasks", help="comma-separated task names (default: all)")
    ap.add_argument("--runs", type=int, default=1, help="runs per task")
    ap.add_argument("--budget", type=float, default=1.0, help="max USD per run")
    ap.add_argument("--out", help="write all results as JSON")
    ap.add_argument("--list", action="store_true", help="list the tasks and exit")
    a = ap.parse_args()
    tasks = TASKS
    if a.tasks:
        want = a.tasks.split(",")
        tasks = [t for t in TASKS if t.name in want]
        missing = set(want) - {t.name for t in tasks}
        if missing:
            sys.exit(f"unknown tasks: {', '.join(sorted(missing))}")
    if a.list:
        for t in TASKS:
            print(f"{t.name:16} {t.prompt}")
        return
    claude = find_claude(a.claude)
    st = tool("cubase_status")
    if not st.get("cubase", {}).get("running_in_cubase"):
        sys.exit("cubase-mcp is not running inside Cubase")
    if any(n.startswith(P) for n in track_names()):
        sys.exit(f"the project already has tracks starting with '{P}': use an empty scratch project")
    cfg = os.path.join(TMP, "mcp.json")
    with open(cfg, "w") as f:
        json.dump({"mcpServers": {"cubase": {"type": "http", "url": URL}}}, f)
    results = []
    for t in tasks:
        for run in range(a.runs):
            r = {"task": t.name, "run": run + 1}
            try:
                t.setup()
                r.update(run_agent(claude, t.prompt, a.model, a.budget, cfg))
                time.sleep(0.3)
                r["ok"], r["detail"] = t.check(r.get("answer"))
            except Exception as e:  # noqa: BLE001 - a broken task is a failed task
                r["ok"], r["detail"] = False, f"{type(e).__name__}: {e}"
            finally:
                try:
                    if t.cleanup:
                        t.cleanup()
                    delete_eval_tracks()
                except Exception as e:  # noqa: BLE001
                    r["cleanup_error"] = str(e)
            results.append(r)
            if "not logged in" in str(r.get("answer") or "").lower() or "authentication" in " ".join(r.get("errors", [])).lower():
                sys.exit("Claude Code is not signed in: run `claude` once and /login (or set ANTHROPIC_API_KEY), then again")
            print(f"{'ok  ' if r['ok'] else 'FAIL'} {t.name:16} calls {r.get('calls', '-'):>3}  errors {r.get('tool_errors', '-'):>2}  "
                  f"turns {r.get('turns', '-'):>3}  in {r.get('input_tokens', '-'):>7}  out {r.get('output_tokens', '-'):>5}  "
                  f"${r.get('cost_usd') or 0:.3f}  {r.get('seconds', '-')}s  {r['detail']}")
            for e in r.get("errors", [])[:3]:
                print(f"       ! {e}")
    n = len(results)
    ok = sum(1 for r in results if r["ok"])
    calls = sum(r.get("calls", 0) for r in results)
    errs = sum(r.get("tool_errors", 0) for r in results)
    cost = sum(r.get("cost_usd") or 0 for r in results)
    print(f"\n{ok}/{n} tasks solved, {calls} tool calls ({calls / max(n, 1):.1f} per task), {errs} tool errors, ${cost:.2f}")
    usage = {}
    for r in results:
        for k, v in r.get("tools", {}).items():
            usage[k] = usage.get(k, 0) + v
    print("tools used: " + ", ".join(f"{k} {v}" for k, v in sorted(usage.items(), key=lambda x: -x[1])))
    if a.out:
        with open(a.out, "w") as f:
            json.dump(results, f, indent=1)
    sys.exit(0 if ok == n else 1)


if __name__ == "__main__":
    main()
