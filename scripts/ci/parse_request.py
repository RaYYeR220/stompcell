#!/usr/bin/env python3
"""Turn a run request (an issue comment or a workflow input, in $REQUEST) into
validated options for scripts/ci/qnx-run.sh, printed as GitHub step outputs.

    /stompcell amp:kill@4.2 cab:hang@7 reverb:garbage@9.5-10 preset=lead clip=riff-heavy

Only known stages, fault kinds, presets and clips are accepted, at most four
faults, all inside the 12 s clip. Anything else is ignored and reported.
"""
import os
import re
import sys

STAGES = ("gate", "amp", "cab", "delay", "reverb")
KINDS = ("kill", "crash", "hang", "late", "garbage")
PRESETS = ("clean", "crunch", "lead")
CLIPS = ("riff-clean", "riff-crunch", "riff-heavy")
FAULT = re.compile(r"^(%s):(%s)@(\d{1,2}(?:\.\d{1,3})?)(?:-(\d{1,2}(?:\.\d{1,3})?))?$" % ("|".join(STAGES), "|".join(KINDS)))
SECONDS = 12.0


def parse(text):
    words = text.split()
    if words and words[0] == "/stompcell":
        words = words[1:]
    faults, ignored = [], []
    preset, clip = "crunch", "riff-clean"
    for w in words[:16]:
        m = FAULT.match(w)
        if m:
            a = float(m.group(3))
            b = float(m.group(4)) if m.group(4) else None
            if a < SECONDS and (b is None or a < b <= SECONDS) and len(faults) < 4:
                faults.append(w)
                continue
        elif w.startswith("preset=") and w[7:] in PRESETS:
            preset = w[7:]
            continue
        elif w.startswith("clip=") and w[5:] in CLIPS:
            clip = w[5:]
            continue
        ignored.append(w)
    return faults, preset, clip, ignored


def main():
    faults, preset, clip, ignored = parse(os.environ.get("REQUEST", ""))
    print("faults=" + " ".join(faults))
    print("preset=" + preset)
    print("clip=" + clip)
    if ignored:
        print("ignored: " + " ".join(re.sub(r"[^\w:@.=-]", "?", w)[:40] for w in ignored), file=sys.stderr)


if __name__ == "__main__":
    main()
