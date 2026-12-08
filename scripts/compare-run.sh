#!/bin/bash
# What the warm copy is worth, measured on a running QNX target: render the
# demo riff with the same three faults three times, with each fallback
# (same = Stompcell, dry = bypass the failed stage, mute = nothing), plus a
# reference render with no faults, then compare (scripts/compare.py).
#
#   scripts/compare-run.sh <out-dir> [ssh-port]        (default port 2222)
#
# Needs Stompcell installed in /data/stompcell on the target (make-image.sh
# or deploy.sh), and ffmpeg + python3 with numpy on the host.
set -euo pipefail
out=$(realpath -m "${1:?output dir}")
port=${2:-2222}
here=$(cd "$(dirname "$0")/.." && pwd)
FAULTS="amp:kill@3.0 cab:hang@7.0 reverb:garbage@9.5-10.0"
CLIP=riff-clean
PRESET=crunch
R=/data/stompcell
SSH=(ssh -p "$port" -o StrictHostKeyChecking=no -o UserKnownHostsFile=/dev/null -o LogLevel=ERROR root@localhost)
SCP=(scp -q -P "$port" -o StrictHostKeyChecking=no -o UserKnownHostsFile=/dev/null -o LogLevel=ERROR)
mkdir -p "$out"
tmp=$(mktemp -d)

# an image that boots into the engine already runs a spine: stop it (the
# renders below need the channel name); harmless on an image without it
"${SSH[@]}" 'slmctl "stop stompcell-spine" > /dev/null 2>&1; true'

fault_args=""
for f in $FAULTS; do fault_args="$fault_args --fault $f"; done
common="--preset assets/presets/$PRESET.preset --assets $R/assets"

"${SSH[@]}" "cd $R && mkdir -p runs && LD_LIBRARY_PATH=$R/lib bin/sc-render --in assets/di/$CLIP.wav --out runs/ref.wav $common --report runs/ref.json"
"${SCP[@]}" root@localhost:$R/runs/ref.wav "$tmp/"
for m in same dry mute; do
  "${SSH[@]}" "cd $R && LD_LIBRARY_PATH=$R/lib bin/stompcell-spine --render assets/di/$CLIP.wav runs/$m.wav $common \
    --cell $R/bin/stompcell-cell $fault_args --fallback $m --report runs/$m.json --trace runs/$m.csv" | head -1
  mkdir -p "$out/$m"
  "${SCP[@]}" root@localhost:$R/runs/$m.wav "$tmp/"
  "${SCP[@]}" root@localhost:$R/runs/$m.json "$out/$m/report.json"
  "${SCP[@]}" root@localhost:$R/runs/$m.csv "$out/$m/trace.csv"
  ffmpeg -loglevel error -y -i "$tmp/$m.wav" -ac 1 -b:a 128k "$out/$m/output.mp3"
done
"${SSH[@]}" "uname -a; grep -E 'clock_freq|clock_prio' /proc/config; pidin info | head -3" > "$out/target.txt"
python3 "$here/scripts/compare.py" --ref "$tmp/ref.wav" --faults "$FAULTS" \
  same="$tmp/same.wav" dry="$tmp/dry.wav" mute="$tmp/mute.wav" --json "$out/compare.json"
rm -rf "$tmp"
