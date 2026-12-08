#!/bin/bash
# Build Stompcell with qcc, build a QNX 8.0 QEMU image with it, boot it under
# KVM, render a DI clip through the five cell processes while injecting
# faults, and collect the results in <out-dir>.
#
#   FAULTS="amp:kill@3.0 cab:hang@7.0" PRESET=crunch CLIP=riff-clean scripts/ci/qnx-run.sh <out-dir>
set -euo pipefail
out=$(realpath -m "${1:?output dir}")
src=$(cd "$(dirname "$0")/../.." && pwd)
FAULTS=${FAULTS:-}
PRESET=${PRESET:-crunch}
CLIP=${CLIP:-riff-clean}
mkdir -p "$out"

set +u; source "$HOME/qnx800/qnxsdp-env.sh" > /dev/null; set -u
build="$RUNNER_TEMP/qnx-build"
cmake -S "$src" -B "$build" -G Ninja -DCMAKE_TOOLCHAIN_FILE="$src/cmake/qnx-x86_64.cmake" -DCMAKE_BUILD_TYPE=Release
cmake --build "$build"

node "$src/web/build.mjs" > /dev/null
img="$RUNNER_TEMP/image"
SC_AUTOSTART=no "$src/scripts/make-image.sh" "$img" "$build"
"$src/scripts/qemu-run.sh" "$img"

SSH=(ssh -p 2222 -o StrictHostKeyChecking=no -o UserKnownHostsFile=/dev/null -o LogLevel=ERROR root@localhost)
SCP=(scp -q -P 2222 -o StrictHostKeyChecking=no -o UserKnownHostsFile=/dev/null -o LogLevel=ERROR)
R=/data/stompcell

"${SSH[@]}" "uname -a; grep -E 'clock_freq|clock_prio' /proc/config; pidin info | head -3" > "$out/target.txt"
"${SSH[@]}" "cd $R/tests && for t in test_*; do ./\$t > /tmp/\$t.log 2>&1 && echo \"\$t ok\" || { echo \"\$t FAILED\"; cat /tmp/\$t.log; }; done" | tee "$out/tests.txt"
! grep -q FAILED "$out/tests.txt"

fault_args=""
for f in $FAULTS; do fault_args="$fault_args --fault $f"; done
"${SSH[@]}" "cd $R && mkdir -p runs && LD_LIBRARY_PATH=$R/lib bin/stompcell-spine --render assets/di/$CLIP.wav runs/out.wav \
  --preset assets/presets/$PRESET.preset --assets $R/assets --cell $R/bin/stompcell-cell \
  $fault_args --report runs/report.json --trace runs/trace.csv" | tee "$out/spine.txt"
"${SCP[@]}" root@localhost:$R/runs/report.json root@localhost:$R/runs/trace.csv root@localhost:$R/runs/out.wav "$out/"
ffmpeg -loglevel error -y -i "$out/out.wav" -ac 1 -b:a 128k "$out/output.mp3"
kill "$(cat "$img/output/qemu.pid")" 2>/dev/null || true

python3 "$src/scripts/ci/summary.py" "$out" "$FAULTS" "$PRESET" "$CLIP" > "$out/summary.md"
cat "$out/summary.md"
