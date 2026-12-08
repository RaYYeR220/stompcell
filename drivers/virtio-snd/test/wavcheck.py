#!/usr/bin/env python3
"""Check a recorded WAV for a sine tone: frequency, level, purity, glitches.

    wavcheck.py FILE.wav [--freq 1000] [--skip 0.2] [--json]

Python standard library only. The tone segment is the part of the file whose
level is within 6 dB of its loudest 50 ms block (leading/trailing silence is
ignored). Reported:
  freq      frequency from zero crossings over the tone segment
  level     RMS in dBFS
  purity    share of the signal power at --freq (Goertzel, 50 ms blocks), dB
            below 1.0 = 0 dB; a clean sine is about -0.0x dB
  glitches  samples whose second difference jumps beyond what a sine at that
            frequency and amplitude can produce (clicks, dropouts, repeats)
  gaps      runs of >= 1 ms of digital silence inside the tone segment
"""
import argparse
import json
import math
import struct
import sys
import wave


def read_mono(path):
    with wave.open(path, "rb") as w:
        ch, width, rate, n = w.getnchannels(), w.getsampwidth(), w.getframerate(), w.getnframes()
        raw = w.readframes(n)
    n = len(raw) // (ch * width)  # QEMU's wav backend may leave the header stale
    if width == 2:
        vals = struct.unpack("<%dh" % (n * ch), raw[: n * ch * 2])
        scale = 32768.0
    elif width == 4:
        vals = struct.unpack("<%di" % (n * ch), raw[: n * ch * 4])
        scale = 2147483648.0
    else:
        sys.exit("unsupported sample width %d" % width)
    left = [vals[i * ch] / scale for i in range(n)]
    return left, rate, ch


def goertzel(x, rate, f):
    k = 2.0 * math.cos(2.0 * math.pi * f / rate)
    s1 = s2 = 0.0
    for v in x:
        s1, s2 = v + k * s1 - s2, s1
    return (s1 * s1 + s2 * s2 - k * s1 * s2) * 2.0 / (len(x) * len(x))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("wav")
    ap.add_argument("--freq", type=float, default=1000.0)
    ap.add_argument("--skip", type=float, default=0.2, help="seconds trimmed at both ends of the tone")
    ap.add_argument("--json", action="store_true")
    a = ap.parse_args()

    x, rate, ch = read_mono(a.wav)
    blk = max(1, rate // 20)
    rms = [math.sqrt(sum(v * v for v in x[i : i + blk]) / blk) for i in range(0, len(x) - blk + 1, blk)]
    out = {"file": a.wav, "rate": rate, "channels": ch, "seconds": round(len(x) / rate, 3)}
    if not rms or max(rms) < 1e-4:
        out["tone"] = False
        print(json.dumps(out) if a.json else out)
        return 1
    loud = max(rms) / 2.0
    on = [i for i, r in enumerate(rms) if r >= loud]
    s0 = on[0] * blk + int(a.skip * rate)
    s1 = (on[-1] + 1) * blk - int(a.skip * rate)
    seg = x[s0:s1]
    out["tone_start_s"] = round(on[0] * blk / rate, 3)
    out["tone_seconds"] = round((on[-1] + 1 - on[0]) * blk / rate, 3)

    zc = sum(1 for i in range(1, len(seg)) if (seg[i - 1] < 0.0) != (seg[i] < 0.0))
    out["freq_hz"] = round(zc / 2.0 / (len(seg) / rate), 2)
    p = sum(v * v for v in seg) / len(seg)
    out["level_dbfs"] = round(10 * math.log10(p), 2)
    amp = math.sqrt(2 * p)

    ratios = []
    for i in range(0, len(seg) - blk + 1, blk):
        b = seg[i : i + blk]
        pb = sum(v * v for v in b) / len(b)
        if pb > 0:
            ratios.append(goertzel(b, rate, a.freq) / pb)
    out["purity_db"] = round(10 * math.log10(max(1e-12, sum(ratios) / len(ratios))), 3) if ratios else None
    out["worst_block_purity_db"] = round(10 * math.log10(max(1e-12, min(ratios))), 3) if ratios else None

    w = 2.0 * math.pi * a.freq / rate
    limit = 3.0 * amp * w * w + 4.0 / 32768.0
    glitches = [s0 + i for i in range(1, len(seg) - 1) if abs(seg[i + 1] - 2 * seg[i] + seg[i - 1]) > limit]
    out["glitches"] = len(glitches)
    out["first_glitches_s"] = [round(g / rate, 4) for g in glitches[:5]]
    gaps, run = 0, 0
    for v in seg:
        run = run + 1 if v == 0.0 else 0
        if run == rate // 1000:
            gaps += 1
    out["gaps"] = gaps
    print(json.dumps(out) if a.json else "\n".join("%-22s %s" % (k, v) for k, v in out.items()))
    return 0


if __name__ == "__main__":
    sys.exit(main())
