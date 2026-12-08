#!/usr/bin/env python3
"""What does the warm copy buy? Compare renders of the same clip and the same
faults, played with different fallbacks, against a render with no faults.

    scripts/compare.py --ref ref.wav --faults "amp:kill@3.0 cab:hang@7.0 reverb:garbage@9.5-10.0" \
        same=run-same.wav dry=run-dry.wav mute=run-mute.wav [--json out.json]

For every run:
  dropouts     blocks (64 samples) at least 20 dB quieter than the same block
               of the reference, counted where the reference is above -50 dBFS;
               split into those inside the fault windows (caused by the
               injected faults) and elsewhere (late blocks when the machine
               stalled)
  level        level change over the fault windows, in dB (0 = unchanged)
  match        signal-to-difference ratio against the reference over the
               fault windows, in dB (higher = closer to the sound without faults)
  worst dip    the deepest level drop against the reference over any 50 ms,
               in dB, where the reference is above -40 dBFS
A fault window runs from the fault's start to 1 s after its end.
"""
import argparse
import json
import math
import sys
import wave

import numpy as np

BLOCK = 64
RATE = 48000


def read(path):
    """First channel of a 48 kHz PCM WAV (16, 24 or 32-bit integer) as floats."""
    with wave.open(path, "rb") as w:
        if w.getframerate() != RATE:
            sys.exit(f"{path}: need 48 kHz")
        raw = w.readframes(w.getnframes())
        width, ch = w.getsampwidth(), w.getnchannels()
    b = np.frombuffer(raw, np.uint8).reshape(-1, ch, width)[:, 0, :].astype(np.int32)
    v = sum(b[:, k] << (8 * k) for k in range(width))
    bits = 8 * width
    v = np.where(v >= 1 << (bits - 1), v - (1 << bits), v)
    return v.astype(np.float64) / float(1 << (bits - 1))


def windows(spec, n):
    mask = np.zeros(n, bool)
    for f in spec.split():
        t = f.split("@", 1)[1]
        a, _, b = t.partition("-")
        a = float(a)
        b = float(b) if b else a
        mask[int(a * RATE): min(n, int((b + 1.0) * RATE))] = True
    return mask


def db(x):
    return 10.0 * math.log10(x) if x > 0 else float("-inf")


def measure(ref, run, mask):
    n = min(len(ref), len(run))
    ref, run, mask = ref[:n], run[:n], mask[:n]
    nb = n // BLOCK
    rb = (ref[: nb * BLOCK].reshape(nb, BLOCK) ** 2).mean(1)
    xb = (run[: nb * BLOCK].reshape(nb, BLOCK) ** 2).mean(1)
    loud = rb > 10 ** (-50 / 10)
    drop = loud & (xb < rb * 10 ** (-20 / 10))
    bmask = mask[: nb * BLOCK].reshape(nb, BLOCK).any(1)
    dropouts = int(np.sum(drop))
    w = 2400 // BLOCK  # 50 ms in blocks
    rs = np.convolve(rb, np.ones(w), "valid")
    xs = np.convolve(xb, np.ones(w), "valid")
    ok = rs / w > 10 ** (-40 / 10)
    dip = float(np.min(xs[ok] / rs[ok])) if ok.any() else 1.0
    r, x = ref[mask], run[mask]
    diff = ((x - r) ** 2).sum()
    return {
        "worst_dip_db": round(db(max(dip, 1e-12)), 1),
        "dropouts": dropouts,
        "dropouts_in_fault_windows": int(np.sum(drop & bmask)),
        "dropouts_elsewhere": int(np.sum(drop & ~bmask)),
        "level_db": round(db((x ** 2).mean() / (r ** 2).mean()), 1),
        "match_db": round(db((r ** 2).sum() / diff), 1) if diff > 0 else None,
    }


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--ref", required=True)
    ap.add_argument("--faults", required=True)
    ap.add_argument("--json")
    ap.add_argument("runs", nargs="+", help="name=file.wav")
    a = ap.parse_args()
    ref = read(a.ref)
    mask = windows(a.faults, len(ref))
    out = {"faults": a.faults, "window_seconds": round(mask.sum() / RATE, 2), "runs": {}}
    for item in a.runs:
        name, path = item.split("=", 1)
        out["runs"][name] = measure(ref, read(path), mask)
    print(f"faults: {a.faults}   fault windows: {out['window_seconds']} s")
    print(f"{'fallback':10} {'dropouts':>9} {'in faults':>10} {'elsewhere':>10} {'worst dip':>10} {'level dB':>9} {'match dB':>9}")
    for name, m in out["runs"].items():
        match = "exact" if m["match_db"] is None else f"{m['match_db']:.1f}"
        print(f"{name:10} {m['dropouts']:9d} {m['dropouts_in_fault_windows']:10d} {m['dropouts_elsewhere']:10d} "
              f"{m['worst_dip_db']:10.1f} {m['level_db']:9.1f} {match:>9}")
    if a.json:
        with open(a.json, "w") as f:
            json.dump(out, f, indent=2)


if __name__ == "__main__":
    main()
