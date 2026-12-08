#!/bin/bash
# Build the QEMU x86_64 QNX 8.0 image Stompcell runs on.
#
#   source ~/qnx800/qnxsdp-env.sh
#   scripts/make-image.sh <image-dir> [tick-hz]
#
# - mkqnximage: QEMU target with Python (for the bridge), slm and an ssh key
# - procnto -C <tick-hz>: the system tick. The default 1 kHz rounds every
#   timer to 1 ms, coarser than Stompcell's 1.33 ms block; 10 kHz gives
#   100 us timer granularity (see `sc-timerprobe`).
set -euo pipefail
img=${1:?image dir}
tick=${2:-10000}
: "${QNX_TARGET:?source qnxsdp-env.sh first}"
key=${SSH_IDENT:-$HOME/.ssh/id_ed25519.pub}
[ -f "$key" ] || ssh-keygen -q -t ed25519 -N "" -f "${key%.pub}"

mkdir -p "$img"
cd "$img"
force=()
[ -f output/options ] || [ -z "$(ls -A .)" ] || force=(--force)
mkqnximage --noprompt "${force[@]}" --type=qemu --arch=x86_64 --python=yes --slm=yes \
  --ssh-ident="$key" --cpu=4 --ram=2G --data-size=400 --hostname=stompcell --build

# Boot customization: raise the system tick, then rebuild the IFS the way
# mkqnximage does (from the image directory, output dir "output").
sed -i -E "s/procnto-smp-instr( -C [0-9]+)? -mr/procnto-smp-instr -C ${tick} -mr/" output/build/ifs.build
grep -q "procnto-smp-instr -C ${tick}" output/build/ifs.build
mkifs -o output output/build/ifs.build output/ifs.bin
echo "image ready in $img/output (procnto tick ${tick} Hz)"
