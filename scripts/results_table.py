#!/usr/bin/env python3
"""Render the results of the recorded QNX runs as Markdown and write them into
README.md between the `<!-- results:begin -->` and `<!-- results:end -->` markers.

    python3 scripts/results_table.py            # update README.md in place
    python3 scripts/results_table.py --print    # print the table only

Every number comes from results/<run>/report.json and trace.csv.
"""
import csv
import json
import os
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
RUNS = [("qnx-qemu-fault-run", "faults injected"), ("qnx-qemu-clean-run", "no faults")]
STAGES = ["gate", "amp", "cab", "delay", "reverb"]


def pct(values, p):
    v = sorted(values)
    return v[min(len(v) - 1, int(p * len(v)))] if v else 0


def load(run):
    d = os.path.join(ROOT, "results", run)
    with open(os.path.join(d, "report.json")) as f:
        report = json.load(f)
    with open(os.path.join(d, "trace.csv")) as f:
        rows = list(csv.DictReader(f))
    return report, rows


def table():
    out = []
    for run, label in RUNS:
        report, rows = load(run)
        spine = [int(r["spine_us"]) for r in rows]
        wake = [int(r["wake_us"]) for r in rows]
        out.append(f"**{run}** ({label}): {report['blocks']:,} blocks = {report['seconds']:.1f} s, "
                   f"**{report['silent_blocks']} silent blocks**, {report['scrubbed']} samples scrubbed. "
                   f"Spine time per block p50 {pct(spine, .5)} µs, p99 {pct(spine, .99)} µs "
                   f"(block period 1,333 µs); block start delay p50 {pct(wake, .5)} µs, p99 {pct(wake, .99)} µs.")
        out.append("")
        out.append("| cell | served by the cell | late | dead | garbage | benched | killed | processes | round trip p50 / p99 |")
        out.append("|---|---|---|---|---|---|---|---|---|")
        for s in STAGES:
            st = report["stages"][s]
            rtt = [int(r["rtt_" + s]) for r in rows if int(r["rtt_" + s]) > 0]
            out.append(f"| {s} | {st['ok']:,} | {st['late']} | {st['dead']} | {st['garbage']} | {st['benched']} | "
                       f"{st['kills']} | {st['processes']} | {pct(rtt, .5)} / {pct(rtt, .99)} µs |")
        if report.get("faults"):
            faults = ", ".join(f"{x['stage']} {x['kind']} at {x['at']:.1f} s" for x in report["faults"])
            out.append("")
            out.append(f"Faults: {faults}.")
        out.append("")
    return "\n".join(out).rstrip() + "\n"


def comparison():
    path = os.path.join(ROOT, "results", "qnx-qemu-compare", "compare.json")
    if not os.path.exists(path):
        return ""
    with open(path) as f:
        c = json.load(f)
    names = {"same": "**Stompcell** (warm copy of the same stage)", "dry": "dry bypass (the failed stage is skipped)",
             "mute": "no fallback (the failed stage plays nothing)"}
    out = ["**What the warm copy is worth** (`results/qnx-qemu-compare`, `scripts/compare-run.sh`): the same clip and the "
           f"same three faults (`{c['faults']}`), rendered on QNX three times with a different fallback, against a render "
           "with no faults. A dropout is a 1.33 ms block at least 20 dB quieter than the same block without faults; the "
           "fault windows run from each fault to 1 s after it.", "",
           "| fallback | dropouts in the fault windows | dropouts elsewhere (VM stalls) | worst 50 ms dip | match to the fault-free sound |",
           "|---|---|---|---|---|"]
    for k in ("same", "dry", "mute"):
        m = c["runs"][k]
        dip = "silence" if m["worst_dip_db"] <= -100 else f"{m['worst_dip_db']} dB"
        out.append(f"| {names[k]} | {m['dropouts_in_fault_windows']:,} | {m['dropouts_elsewhere']:,} | {dip} | {m['match_db']} dB |")
    out.append("")
    return "\n".join(out) + "\n"


def main():
    t = comparison() + table()
    if "--print" in sys.argv:
        print(t)
        return
    path = os.path.join(ROOT, "README.md")
    with open(path, encoding="utf-8") as f:
        text = f.read()
    a, b = "<!-- results:begin -->", "<!-- results:end -->"
    if a not in text or b not in text:
        sys.exit("README.md has no results markers")
    head, rest = text.split(a, 1)
    _, tail = rest.split(b, 1)
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        f.write(head + a + "\n" + t + b + tail)


if __name__ == "__main__":
    main()
