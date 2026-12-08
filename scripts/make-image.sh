#!/bin/bash
# Build the QEMU x86_64 QNX 8.0 image Stompcell runs on, with Stompcell
# installed in /data/stompcell and started at boot by slm.
#
#   source ~/qnx800/qnxsdp-env.sh
#   scripts/make-image.sh [--secpol develop|secure] <image-dir> <qnx-build-dir> [tick-hz]
#
# - mkqnximage: QEMU target with Python (for the bridge), slm and an ssh key
# - data partition: Stompcell binaries, libasound, assets, tests, editor;
#   libasound also goes to /system/lib
# - slm: image/slm.custom starts spine (loop mode), stompcell-ctl, bridge
#   (SC_AUTOSTART=no leaves them out, for scripted renders and CI)
# - sound: io-snd with Stompcell's virtio-sound driver (drivers/virtio-snd)
#   in the IFS, started at boot (SC_SOUND=no leaves it out)
# - procnto -C <tick-hz>: the system tick. The default 1 kHz rounds every
#   timer to 1 ms, coarser than Stompcell's 1.33 ms block; 10 kHz gives
#   100 us timer granularity (see `sc-timerprobe`).
# - --secpol: QNX security policy (image/secpol, docs/security.md). Every
#   Stompcell process runs as its own type and the bridge as its own user.
#   "secure" enforces the policy; "develop" enforces it too but also runs
#   secpolgenerate, which lists every refusal and the rule that would allow
#   it in /dev/secpolgenerate/errors.
set -euo pipefail
secpol=no
if [ "${1:-}" = "--secpol" ]; then
  secpol=${2:?--secpol develop|secure}
  shift 2
fi
case "$secpol" in no | develop | secure) ;; *) echo "--secpol must be develop or secure" >&2; exit 2 ;; esac
img=$(realpath -m "${1:?image dir}")
build=$(realpath "${2:?QNX build dir (cmake -DCMAKE_TOOLCHAIN_FILE=cmake/qnx-x86_64.cmake)}")
tick=${3:-10000}
src=$(cd "$(dirname "$0")/.." && pwd)
: "${QNX_TARGET:?source qnxsdp-env.sh first}"
key=${SSH_IDENT:-$HOME/.ssh/id_ed25519.pub}
[ -f "$key" ] || ssh-keygen -q -t ed25519 -N "" -f "${key%.pub}"

mkdir -p "$img/local/snippets"
cd "$img"

# --- files for the data partition (mounted at /data) ----------------------
list=local/snippets/data_files.custom
{
  echo "# Stompcell"
  echo "[uid=0 gid=0 perms=0755]"
  for f in stompcell-spine stompcell-cell stompcell-ctl sc-render sc-timerprobe; do
    echo "stompcell/bin/$f=$build/$f"
  done
  echo "stompcell/bin/stompcell_bridge.py=$src/qnx/bridge/stompcell_bridge.py"
  for t in amp dsp conductor render; do echo "stompcell/tests/test_$t=$build/test_$t"; done
  echo "stompcell/lib/libasound.so.5=$QNX_TARGET/x86_64/lib/libasound.so.5"
  echo "[uid=0 gid=0 perms=0644]"
  (cd "$src" && find assets tests/data -type f ! -name '*.md') | while read -r f; do
    case "$f" in tests/data/*) echo "stompcell/$f=$src/$f" ;; *) echo "stompcell/$f=$src/$f" ;; esac
  done
  if [ -d "$src/web/dist" ]; then
    (cd "$src/web/dist" && find . -type f) | while read -r f; do echo "stompcell/web/${f#./}=$src/web/dist/${f#./}"; done
  fi
} > "$list"
[ -d "$src/web/dist" ] || echo "note: web/dist is missing, so the image will serve no site or board (run: node web/build.mjs)" >&2
# libasound also in /system/lib, on the default library path: slm starts the
# spine directly (no shell to set LD_LIBRARY_PATH; see image/slm.custom)
echo "lib/libasound.so.5=$QNX_TARGET/x86_64/lib/libasound.so.5" > local/snippets/system_files.custom
if [ "${SC_AUTOSTART:-yes}" = no ]; then
  : > local/snippets/slm.custom
else
  cp "$src/image/slm.custom" local/snippets/slm.custom
fi

# --- the bridge's user, and the security policy ----------------------------
echo "#define __STOMPCELL_ID__ 880" > local/snippets/uids.custom
policy=none
if [ "$secpol" != no ]; then
  echo "stompcell:x:__STOMPCELL_ID__:__STOMPCELL_ID__:Stompcell bridge:/data/stompcell:/system/bin/false" \
    > local/snippets/passwd_file.custom
  echo "stompcell:x:__STOMPCELL_ID__:" > local/snippets/group_file.custom
  # the QEMU system's own services first (they declare the types Stompcell's
  # rules refer to), then Stompcell's types
  policy=$img/local/stompcell.secpol
  cat "$src/image/secpol/base.secpol" "$src/image/secpol/stompcell.secpol" > "$policy"
else
  rm -f local/snippets/passwd_file.custom local/snippets/group_file.custom
fi

force=()
[ -f output/options ] || [ -z "$(ls -A . | grep -v local)" ] || force=(--force)
mkqnximage --noprompt "${force[@]}" --type=qemu --arch=x86_64 --python=yes --slm=yes \
  --ssh-ident="$key" --cpu=4 --ram=2G --data-size=400 --hostname=stompcell \
  --secpol="$secpol" --policy="$policy" --build

# --- boot customization: raise the system tick, rebuild the IFS -----------
sed -i -E "s/procnto-smp-instr( -C [0-9]+)? -mr/procnto-smp-instr -C ${tick} -mr/" output/build/ifs.build
grep -q "procnto-smp-instr -C ${tick}" output/build/ifs.build

# --- sound: io-snd with the virtio-sound driver, started at boot -----------
# (drivers/virtio-snd; QEMU needs -device virtio-sound-pci: qemu-run.sh --audio)
sound=no
if [ "${SC_SOUND:-yes}" != no ]; then
  export VSND_SRC="$src/drivers/virtio-snd" VSND_BUILD="$img/local/vsnd"
  make -s -C "$VSND_SRC" OUT="$VSND_BUILD"
  grep -q "virtio-snd: io-snd" output/build/ifs.build || cat "$VSND_SRC/virtio_snd.build" >> output/build/ifs.build
  sound=virtio-snd
fi
mkifs -o output output/build/ifs.build output/ifs.bin
echo "image ready in $img/output (procnto tick ${tick} Hz; Stompcell starts at boot; secpol ${secpol}; sound ${sound})"
