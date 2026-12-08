#!/bin/bash
# Pack the parts of an installed QNX SDP 8.0 that CI needs (host tools, the
# x86_64 target, mkqnximage's QEMU support, your licence) into an encrypted
# archive, split into 95 MB parts so a private git repository can hold it.
#
#   scripts/ci/pack-sdp.sh <out-dir> <passphrase-file>
#
# Commit <out-dir>/sdp.tar.zst.gpg.part-* to a PRIVATE repository, add a
# read-only deploy key to it, and set these secrets on the repository that
# runs the workflow: QNX_SDP_REPO (owner/name), QNX_SDP_DEPLOY_KEY (the deploy
# key's private half) and QNX_SDP_KEY (the passphrase). scripts/ci/fetch-sdp.sh
# reverses it. The SDP is licensed to you: keep the archive private and the
# passphrase secret.
set -euo pipefail
out=$(realpath -m "${1:?output dir}")
keyfile=$(realpath "${2:?passphrase file}")
mkdir -p "$out"
cd "$HOME"
[ -d qnx800/host ] && [ -d .qnx/license ] || { echo "need ~/qnx800 and ~/.qnx/license"; exit 1; }
rm -f "$out"/sdp.tar.zst.gpg.part-*
tar -c \
  --exclude='qnx800/target/qnx/aarch64le' --exclude='qnx800/target/qnx/armle-v7' \
  --exclude='qnx800/host/linux/x86_64/usr/lib/gcc/aarch64-unknown-nto-qnx8.0.0' \
  --exclude='qnx800/host/linux/x86_64/usr/bin/aarch64-unknown-nto-qnx8.0.0-*' \
  --exclude='*.debug' --exclude='*.sym' --exclude='qnx800/.qnx-cache' \
  qnx800/qnxsdp-env.sh qnx800/host qnx800/target .qnx/license |
  zstd -T0 -12 -q |
  gpg --batch --symmetric --cipher-algo AES256 --pinentry-mode loopback --passphrase-file "$keyfile" |
  split -b 95M -d -a 3 - "$out/sdp.tar.zst.gpg.part-"
ls -lh "$out"
