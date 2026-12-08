#!/bin/bash
# Fetch the QNX SDP for CI from a private repository (made with
# scripts/ci/pack-sdp.sh) and unpack it to ~/qnx800 and ~/.qnx (the licence).
# Without the secrets this step fails and nothing is downloaded.
set -euo pipefail
: "${QNX_SDP_REPO:?secret QNX_SDP_REPO is not set (runs from forks have no secrets)}"
: "${QNX_SDP_DEPLOY_KEY:?secret QNX_SDP_DEPLOY_KEY is not set}"
: "${QNX_SDP_KEY:?secret QNX_SDP_KEY is not set}"
work="$RUNNER_TEMP/sdp"
mkdir -p "$work" && chmod 700 "$work"
printf '%s\n' "$QNX_SDP_DEPLOY_KEY" > "$work/key" && chmod 600 "$work/key"
GIT_SSH_COMMAND="ssh -i $work/key -o IdentitiesOnly=yes -o StrictHostKeyChecking=accept-new" \
  git clone -q --depth 1 "git@github.com:$QNX_SDP_REPO.git" "$work/repo"
rm -f "$work/key"
cat "$work"/repo/sdp.tar.zst.gpg.part-* |
  gpg --batch --quiet --pinentry-mode loopback --passphrase-fd 3 --decrypt 3<<<"$QNX_SDP_KEY" |
  tar -I zstd -x -C "$HOME"
rm -rf "$work"
test -x "$HOME/qnx800/host/linux/x86_64/usr/bin/qcc"
echo "QNX SDP ready in ~/qnx800"
