#!/bin/bash
# Copy a QNX build, the assets and the test data to a running target.
#
#   scripts/deploy.sh <build-dir> [ssh-port]      (default port 2222 = qemu-run.sh)
set -euo pipefail
build=${1:?build dir}
port=${2:-2222}
root=/data/stompcell
here=$(cd "$(dirname "$0")/.." && pwd)
SSH=(ssh -p "$port" -o StrictHostKeyChecking=no -o UserKnownHostsFile=/dev/null -o LogLevel=ERROR root@localhost)
SCP=(scp -q -P "$port" -o StrictHostKeyChecking=no -o UserKnownHostsFile=/dev/null -o LogLevel=ERROR)

"${SSH[@]}" "mkdir -p $root/bin $root/tests/data $root/assets $root/web $root/runs"
"${SCP[@]}" "$build"/stompcell-spine "$build"/stompcell-cell "$build"/stompcell-ctl "$build"/sc-render root@localhost:$root/bin/
"${SCP[@]}" "$build"/test_amp "$build"/test_dsp "$build"/test_conductor "$build"/test_render root@localhost:$root/tests/
"${SCP[@]}" "$here"/tests/data/* root@localhost:$root/tests/data/
"${SCP[@]}" -r "$here"/assets/captures "$here"/assets/irs "$here"/assets/di "$here"/assets/presets root@localhost:$root/assets/
"${SCP[@]}" "$here"/qnx/bridge/stompcell_bridge.py root@localhost:$root/bin/
echo "deployed to $root"
