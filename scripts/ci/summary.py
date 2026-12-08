#!/usr/bin/env python3
"""Markdown summary of one QNX run (report.json + trace.csv + target.txt).

    scripts/ci/summary.py <run-dir> "<faults>" <preset> <clip>
"""
import csv
import json
import os
import sys

STAGES = ["gate", "amp", "cab", "delay", "reverb"]


def pct(values, p):
    v = sorted(values)
    return v[min(len(v) - 1, int(p * len(v)))] if v else 0


def main():
    d, faults, preset, clip = sys.argv[1], sys.argv[2], sys.argv[3], sys.argv[4]
    with open(os.path.join(d, "report.json")) as f:
        r = json.load(f)
    with open(os.path.join(d, "trace.csv")) as f:
        rows = list(csv.DictReader(f))
    target = open(os.path.join(d, "target.txt")).readline().strip()
    spine = [int(x["spine_us"]) for x in rows]
    print(f"### Stompcell on QNX 8.0 · `{clip}` through `{preset}` · faults: `{faults or 'none'}`")
    print()
    print(f"**{r['silent_blocks']} silent blocks** of {r['blocks']:,} ({r['seconds']:.1f} s). "
          f"Spine time per block p50 {pct(spine, .5)} µs, p99 {pct(spine, .99)} µs (block period 1,333 µs).")
    print()
    print("| cell | served by the cell | late | dead | garbage | benched | killed | processes |")
    print("|---|---|---|---|---|---|---|---|")
    for s in STAGES:
        st = r["stages"][s]
        print(f"| {s} | {st['ok']:,} | {st['late']} | {st['dead']} | {st['garbage']} | {st['benched']} | "
              f"{st['kills']} | {st['processes']} |")
    print()
    print(f"Target: `{target}` in QEMU/KVM on a GitHub-hosted runner. Timings are this virtual machine's, not a board's.")


if __name__ == "__main__":
    main()
