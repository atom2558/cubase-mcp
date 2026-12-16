#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Checks analyze_audio against reference signals (EBU Tech 3341/3342 style).

    build/bin/Release/cubase-mcp-testhost 7799 &
    python3 tests/audio_test.py http://127.0.0.1:7799/mcp

Runs without Cubase: analyze_audio with 'file' does not need the host. Standard library only.
"""
import json
import math
import os
import struct
import sys
import tempfile
import urllib.request

URL = sys.argv[1] if len(sys.argv) > 1 else "http://127.0.0.1:7799/mcp"
DIR = tempfile.mkdtemp(prefix="cubase-mcp-audio-")
failures = 0


def analyze(**args):
    body = {"jsonrpc": "2.0", "id": 1, "method": "tools/call", "params": {"name": "analyze_audio", "arguments": args}}
    req = urllib.request.Request(URL, json.dumps(body).encode(), {"Content-Type": "application/json"})
    r = json.load(urllib.request.urlopen(req, timeout=120))["result"]
    if r.get("isError"):
        raise RuntimeError(r["content"][0]["text"])
    return r["structuredContent"]


def check(name, value, want, tol):
    global failures
    ok = value is not None and abs(value - want) <= tol
    failures += not ok
    print(f"{'ok  ' if ok else 'FAIL'} {name}: {value} (want {want} ± {tol})")


def check_true(name, cond, detail=""):
    global failures
    failures += not cond
    print(f"{'ok  ' if cond else 'FAIL'} {name} {detail}")


def sine(freq, dbfs, seconds, rate=48000, phase=0.0):
    a = 10 ** (dbfs / 20)
    return [a * math.sin(2 * math.pi * freq * i / rate + phase) for i in range(int(seconds * rate))]


def write(name, chans, rate=48000, kind="pcm24", mask=3):
    """kind: pcm16, pcm24, float32, ext24 (WAVE_FORMAT_EXTENSIBLE), aiff16, sowt16"""
    path = os.path.join(DIR, name)
    n, nch = len(chans[0]), len(chans)
    if kind.startswith(("aiff", "sowt")):
        little = kind.startswith("sowt")
        frames = b"".join(struct.pack("<h" if little else ">h", max(-32768, min(32767, round(chans[c][i] * 32768))))
                          for i in range(n) for c in range(nch))
        mant, exp = math.frexp(rate)  # 80-bit extended
        ext = struct.pack(">HQ", exp - 1 + 16383, int(mant * 2 ** 64))
        comm = struct.pack(">hIh", nch, n, 16) + ext + ((b"sowt" + b"\x00\x00") if little else b"")
        ssnd = struct.pack(">II", 0, 0) + frames
        body = (b"AIFC" if little else b"AIFF") + b"COMM" + struct.pack(">I", len(comm)) + comm + b"SSND" + struct.pack(">I", len(ssnd)) + ssnd
        open(path, "wb").write(b"FORM" + struct.pack(">I", len(body)) + body)
        return path
    if kind == "float32":
        tag, bits = 3, 32
        frames = b"".join(struct.pack("<f", chans[c][i]) for i in range(n) for c in range(nch))
    else:
        tag, bits = 1, (16 if kind == "pcm16" else 24)
        scale = 2 ** (bits - 1)
        out = bytearray()
        for i in range(n):
            for c in range(nch):
                v = max(-scale, min(scale - 1, round(chans[c][i] * scale)))
                out += v.to_bytes(bits // 8, "little", signed=True)
        frames = bytes(out)
    block = nch * bits // 8
    if kind == "ext24":
        fmt = struct.pack("<HHIIHHHHI", 0xFFFE, nch, rate, rate * block, block, bits, 22, bits, mask) + struct.pack("<H", 1) + b"\x00\x00\x00\x00\x10\x00\x80\x00\x00\xaa\x00\x38\x9b\x71"
    else:
        fmt = struct.pack("<HHIIHH", tag, nch, rate, rate * block, block, bits)
    body = b"WAVE" + b"fmt " + struct.pack("<I", len(fmt)) + fmt + b"data" + struct.pack("<I", len(frames)) + frames
    open(path, "wb").write(b"RIFF" + struct.pack("<I", len(body)) + body)
    return path


# 1. EBU 3341 case 1/2: stereo 1 kHz sine at -23 / -33 dBFS reads -23 / -33 LUFS
s23 = sine(1000, -23, 20)
p = write("sine-23.wav", [s23, s23])
r = analyze(file=p)
check("integrated -23 dBFS sine", r["loudness"]["integrated_lufs"], -23.0, 0.1)
check("peak", r["level"]["peak_dbfs"], -23.0, 0.1)
check("rms", r["level"]["rms_dbfs"], -26.0, 0.1)
check("crest", r["level"]["crest_db"], 3.0, 0.1)
check("correlation", r["stereo"]["correlation"], 1.0, 0.01)
check_true("not silent", not r["silent"])
s33 = sine(1000, -33, 20)
check("integrated -33 dBFS sine", analyze(file=write("sine-33.wav", [s33, s33]))["loudness"]["integrated_lufs"], -33.0, 0.1)

# 2. EBU 3341 case 3: gating (-36 / -23 / -36 dBFS for 10 / 60 / 10 s) reads -23 LUFS
g = sine(1000, -36, 10) + sine(1000, -23, 60) + sine(1000, -36, 10)
check("gated integrated", analyze(file=write("gate.wav", [g, g], kind="pcm16"))["loudness"]["integrated_lufs"], -23.0, 0.1)

# 3. EBU 3342 case 1: -20 then -30 dBFS for 20 s each -> loudness range 10 LU
l = sine(1000, -20, 20) + sine(1000, -30, 20)
check("loudness range", analyze(file=write("lra.wav", [l, l], kind="pcm16"))["loudness"]["range_lu"], 10.0, 1.0)

# 4. true peak: fs/4 sine at 45 deg phase, samples hit 0.707 of the amplitude
tp = sine(12000, -6.02, 2, phase=math.pi / 4)
r = analyze(file=write("tp.wav", [tp, tp], kind="float32"))
check("sample peak (fs/4, 45 deg)", r["level"]["peak_dbfs"], -9.03, 0.1)
check("true peak", r["level"]["true_peak_dbtp"], -6.02, 0.3)

# 5. the same signal in other file formats gives the same loudness
for kind in ("pcm16", "float32", "ext24", "aiff16", "sowt16"):
    s = sine(1000, -23, 5, rate=44100)
    v = analyze(file=write(f"fmt-{kind}.{'aif' if kind[:4] in ('aiff', 'sowt') else 'wav'}", [s, s], rate=44100, kind=kind))
    check(f"format {kind} @44.1k", v["loudness"]["integrated_lufs"], -23.0, 0.15)

# 6. silence, phase, clipping
z = [0.0] * 48000
r = analyze(file=write("silence.wav", [z, z]))
check_true("silence detected", r["silent"] and r["loudness"]["integrated_lufs"] is None, str(r["notes"]))
s = sine(440, -10, 2)
r = analyze(file=write("phase.wav", [s, [-x for x in s]]))
check("anti-phase correlation", r["stereo"]["correlation"], -1.0, 0.01)
check_true("anti-phase note", any("phase" in n for n in r["notes"]))
r = analyze(file=write("left.wav", [s23, [0.0] * len(s23)]))
check("left only: left rms", r["stereo"]["rms_dbfs_left"], -26.0, 0.1)
check_true("left only: right channel silent, balance undefined",
           r["stereo"]["rms_dbfs_right"] is None and r["stereo"]["balance_db"] is None, json.dumps(r["stereo"]))
c = [max(-1.0, min(1.0, 2 * x)) for x in sine(100, 0, 1)]
r = analyze(file=write("clip.wav", [c, c], kind="float32"))
check_true("clipping reported", r["level"]["clipped_samples"] > 0 and any("Clipping" in n for n in r["notes"]))
# 16 bit, clipped on the positive side only: +full scale is 32767/32768, below 1.0
pos = [min(1.0, 2 * x) if x > 0 else x for x in sine(100, 0, 1)]
r = analyze(file=write("clip16.wav", [pos, pos], kind="pcm16"))
check_true("16 bit: positive clipping counted", r["level"]["clipped_samples"] > 1000 and any("Clipping" in n for n in r["notes"]),
           json.dumps(r["level"]))
r = analyze(file=write("full16.wav", [[0.9999, -0.5] * 100, [0.0] * 200], kind="pcm16"))
check_true("16 bit: a sample below full scale is no clipping", r["level"]["clipped_samples"] == 0, json.dumps(r["level"]))

# 6b. surround weights by the channel mask (BS.1770-4): one channel at -23 dBFS reads -26 LUFS at weight 1.0 and
# 1.5 dB more at 1.41; LFE is not measured
def one_channel(name, nch, idx, mask):
    t = sine(1000, -23, 5)
    return analyze(file=write(name, [t if c == idx else [0.0] * len(t) for c in range(nch)], kind="ext24", mask=mask))["loudness"]["integrated_lufs"]
check("7.1 side left (weight 1.41)", one_channel("71-sl.wav", 8, 6, 0x63F), -24.5, 0.15)
check("7.1 back left (weight 1.0)", one_channel("71-bl.wav", 8, 4, 0x63F), -26.0, 0.15)
check("5.1 written with back channels: back left is the surround", one_channel("51-bl.wav", 6, 4, 0x3F), -24.5, 0.15)
check("5.1 with side channels: side right", one_channel("51-sr.wav", 6, 5, 0x60F), -24.5, 0.15)
check("quad (FL FR BL BR): back left is the surround", one_channel("quad-bl.wav", 4, 2, 0x33), -24.5, 0.15)
check_true("5.1: LFE is not measured", one_channel("51-lfe.wav", 6, 3, 0x3F) is None)
check("7.1 front centre", one_channel("71-c.wav", 8, 2, 0x63F), -26.0, 0.15)

# 7. spectrum: a 100 Hz sine lands in 'bass' at its RMS level
s = sine(100, -12, 4)
r = analyze(file=write("bass.wav", [s, s]))
bands = {b["band"]: b["level_db"] for b in r["spectrum"]["bands"]}
check("bass band level", bands["bass"], -15.0, 0.3)
check_true("bass dominates", all(v is None or v < bands["bass"] - 30 for k, v in bands.items() if k != "bass"), str(bands))
s = sine(3000, -12, 4)
check("centroid of 3 kHz sine", analyze(file=write("hm.wav", [s, s]))["spectrum"]["centroid_hz"], 3000, 30)

# 8. timeline and comparison
q = sine(1000, -30, 4) + sine(1000, -20, 4)
p1 = write("before.wav", [q, q])
r = analyze(file=p1, compare_to=p1)
check_true("identical with itself", r["compare"]["identical"] and r["compare"]["loudness_lu"] == 0, json.dumps(r["compare"]))
tl = r["timeline"]
check("timeline first piece", tl[0]["loudness_lufs"], -30.0, 0.2)
check("timeline last piece", tl[-1]["loudness_lufs"], -20.0, 0.2)
louder = [x * 2 for x in q]
r = analyze(file=write("after.wav", [louder, louder]), compare_to=p1)
check("compare: +6 dB", r["compare"]["loudness_lu"], 6.0, 0.1)
check("compare: difference level", r["compare"]["difference_db"], 0.0, 0.1)
check("compare: per-piece change", r["timeline"][0]["change_lu"], 6.0, 0.2)
check_true("compare: not identical", not r["compare"]["identical"])

# 9. errors
try:
    analyze(file=os.path.join(DIR, "missing.wav"))
    check_true("missing file is an error", False)
except RuntimeError as e:
    check_true("missing file is an error", "cannot open" in str(e), str(e))

# --- compare_reference (issue #18): known gain and EQ differences ---------------------------------
def compare_ref(**args):
    body = {"jsonrpc": "2.0", "id": 1, "method": "tools/call", "params": {"name": "compare_reference", "arguments": args}}
    req = urllib.request.Request(URL, json.dumps(body).encode(), {"Content-Type": "application/json"})
    r = json.load(urllib.request.urlopen(req, timeout=120))["result"]
    if r.get("isError"):
        raise RuntimeError(r["content"][0]["text"])
    return r["structuredContent"]


def tones(levels, seconds=6, rate=48000):
    """sum of sines: {freq: dBFS}"""
    parts = [sine(f, d, seconds, rate, phase=0.3 * k) for k, (f, d) in enumerate(levels.items())]
    return [sum(v) for v in zip(*parts)]


def band_diff(r, name):
    return next((b["difference_db"] for b in r["level_matched"]["tonal_balance"]["bands"] if b["band"] == name), None)


base = {40: -24, 100: -20, 400: -22, 1000: -22, 3000: -26, 5000: -28, 10000: -32}  # every band has its own tone
mixf = write("ref-mix.wav", [tones(base)] * 2)
quiet = write("ref-quiet.wav", [tones({f: d - 6 for f, d in base.items()})] * 2)
r = compare_ref(file=mixf, reference=quiet)
check("reference 6 dB quieter: loudness difference", r["raw"]["loudness_lu"], 6.0, 0.2)
check("gain only: no tonal difference in the bass", band_diff(r, "bass"), 0.0, 0.2)
check("gain only: no tonal difference in the mids", band_diff(r, "mid"), 0.0, 0.2)
check_true("gain only: no band singled out", "largest" not in r["level_matched"]["tonal_balance"])
check("gain only: crest factor equal", r["level_matched"]["dynamics"]["crest_db"]["difference"], 0.0, 0.2)
boosted = write("ref-bass.wav", [tones({**base, 100: -14})] * 2)
r = compare_ref(file=mixf, reference=boosted)
check("reference with 6 dB more bass: the mix has 6 dB less bass", band_diff(r, "bass"), -6.0, 0.5)
check("... the other bands stay at 0", band_diff(r, "mid"), 0.0, 0.3)
check_true("... and that is the largest tonal difference", r["level_matched"]["tonal_balance"].get("largest") == "bass",
           r["level_matched"]["tonal_balance"].get("largest", ""))
r441 = write("ref-441.wav", [tones(base, rate=44100)] * 2, rate=44100)
r = compare_ref(file=mixf, reference=r441)
check("44.1 kHz reference of the same signal: same loudness", r["raw"]["loudness_lu"], 0.0, 0.2)
check("... and the same tonal balance", band_diff(r, "bass"), 0.0, 0.3)
check_true("... the sample rates are named in limits", any("sample rates" in x for x in r["limits"]))
long = [v for v in [0.0] * (48000 * 4)] + tones(base, seconds=6)
r = compare_ref(file=mixf, reference=write("ref-offset.wav", [long, long]), reference_from=4, reference_to="0:10")
check("reference_from/to pick the excerpt", r["raw"]["loudness_lu"], 0.0, 0.2)
z = [0.0] * 48000 * 2
r = compare_ref(file=mixf, reference=write("ref-silent.wav", [z, z]))
check_true("silent reference: not comparable, with the reason", r["comparable"] is False and "silent" in r["why"], r.get("why", ""))
try:
    compare_ref(file=mixf, reference=quiet, reference_from=60)
    check_true("reference_from beyond the file is refused", False)
except RuntimeError as e:
    check_true("reference_from beyond the file is refused", "outside" in str(e), str(e)[:80])

print(f"\n{failures} failure(s)")
sys.exit(1 if failures else 0)
