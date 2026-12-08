#!/usr/bin/env python3
"""Compare a live duplex run with an offline render of the same input.

    duplexcheck.py LOOP4.wav DI.wav RENDER.wav

LOOP4.wav: a 4-channel 16-bit recording where channel 1 is what was fed into
the guest's input and channel 3 is what came back from its output, on the
same clock (see README.md, "How it was tested"). DI.wav: the clip that was
fed, RENDER.wav: `stompcell-spine --render` of that clip with the same
preset (both 16-bit; first channel used).

Reports the round trip from input to output, how closely the output follows
the render in 250 ms windows (each window finds its own lag, so samples
dropped or inserted by an xrun show up as steps in the timeline), and, as a
contrast, how much the output resembles the dry input. Needs numpy.
"""
import sys
import wave

import numpy as np

RATE = 48000


def load(path):
    with wave.open(path, "rb") as w:
        ch, n = w.getnchannels(), w.getnframes()
        if w.getsampwidth() != 2:
            sys.exit("%s: 16-bit PCM expected (convert with sox -b 16)" % path)
        raw = w.readframes(n)
    a = np.frombuffer(raw[: len(raw) // (2 * ch) * 2 * ch], dtype="<i2").astype(np.float64) / 32768.0
    return a.reshape(-1, ch)


def locate(sig, ref):
    n = 1 << int(np.ceil(np.log2(len(sig) + len(ref))))
    c = np.fft.irfft(np.fft.rfft(sig, n) * np.conj(np.fft.rfft(ref, n)), n)[: len(sig)]
    return int(np.argmax(c))


def ncorr(a, b):
    return float(np.dot(a, b) / (np.linalg.norm(a) * np.linalg.norm(b) + 1e-12))


def main():
    if len(sys.argv) != 4:
        sys.exit(__doc__)
    loop, di, rnd = load(sys.argv[1]), load(sys.argv[2])[:, 0], load(sys.argv[3])[:, 0]
    fed, out = loop[:, 0], loop[:, 2]
    k_in = locate(fed, di)
    k_out = locate(out, rnd[:RATE])  # the first second pins where the render starts
    print("recording %.2f s; clip fed at %.3f s; render found in the output at %.3f s" % (len(out) / RATE, k_in / RATE, k_out / RATE))
    print("round trip input -> output: %d samples = %.2f ms" % (k_out - k_in, (k_out - k_in) * 1000.0 / RATE))

    W, S = RATE // 4, RATE // 50
    lag, rows = 0, []
    for i in range(0, len(rnd) - W, W):
        ref = rnd[i : i + W]
        if np.sqrt(np.mean(ref ** 2)) < 1e-3:
            continue
        lo = k_out + i + lag - S
        seg = out[max(lo, 0) : lo + W + 2 * S]
        if len(seg) < W + 2 * S:
            break
        c, j = max((ncorr(seg[j : j + W], ref), j) for j in range(0, 2 * S + 1))
        lag += j - S
        here = out[k_out + i + lag : k_out + i + lag + W]
        rows.append((i / RATE, lag, c, abs(ncorr(here, di[i : i + W]))))
    cs = np.array([r[2] for r in rows])
    steps = [(t, l - l0) for (t, l, _, _), (_, l0, _, _) in zip(rows[1:], rows[:-1]) if l != l0]
    print("250 ms windows: %d; correlation with the render: median %.4f, min %.4f, %d below 0.95"
          % (len(rows), np.median(cs), cs.min(), int(np.sum(cs < 0.95))))
    print("timeline steps (samples dropped/inserted): %d%s"
          % (len(steps), (" at " + ", ".join("%.2f s (%+d)" % s for s in steps)) if steps else ""))
    print("for contrast, correlation of the output with the dry input: median %.3f" % np.median([r[3] for r in rows]))


if __name__ == "__main__":
    main()
