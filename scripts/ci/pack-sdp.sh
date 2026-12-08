#!/bin/bash
# Pack the parts of an installed QNX SDP 8.0 that CI needs (host tools, the
# x86_64 target, mkqnximage's QEMU support, your licence) into one encrypted
# archive. Store it somewhere private (e.g. a release asset of a private
# repository) and set the secrets QNX_SDP_URL, QNX_SDP_TOKEN and QNX_SDP_KEY.
#
#   scripts/ci/pack-sdp.sh <out.tar.zst.gpg>      (asks for the passphrase)
#
# The SDP is licensed to you: keep the archive private and the key secret.
set -euo pipefail
out=$(realpath -m "${1:?output file}")
cd "$HOME"
[ -d qnx800/host ] && [ -d .qnx/license ] || { echo "need ~/qnx800 and ~/.qnx/license"; exit 1; }
tar -c \
  --exclude='qnx800/target/qnx/aarch64le' --exclude='qnx800/target/qnx/armle-v7' \
  --exclude='*.debug' --exclude='qnx800/.qnx-cache' \
  qnx800/qnxsdp-env.sh qnx800/host qnx800/target .qnx/license |
  zstd -T0 -10 -q |
  gpg --batch --symmetric --cipher-algo AES256 --pinentry-mode loopback -o "$out"
ls -lh "$out"
