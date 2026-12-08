#!/bin/bash
# Fetch the QNX SDP for CI from a private location and unpack it to
# ~/qnx800 and ~/.qnx (the licence). The archive is made with
# scripts/ci/pack-sdp.sh and encrypted; without the secrets this step fails
# and nothing else is downloaded.
set -euo pipefail
: "${QNX_SDP_URL:?secret QNX_SDP_URL is not set (runs from forks have no secrets)}"
: "${QNX_SDP_KEY:?secret QNX_SDP_KEY is not set}"
auth=()
[ -n "${QNX_SDP_TOKEN:-}" ] && auth=(-H "Authorization: Bearer $QNX_SDP_TOKEN")
curl -fsSL --retry 3 "${auth[@]}" -H "Accept: application/octet-stream" "$QNX_SDP_URL" -o "$RUNNER_TEMP/sdp.tar.zst.gpg"
gpg --batch --quiet --pinentry-mode loopback --passphrase-fd 3 --decrypt "$RUNNER_TEMP/sdp.tar.zst.gpg" 3<<<"$QNX_SDP_KEY" |
  tar -I zstd -x -C "$HOME"
rm -f "$RUNNER_TEMP/sdp.tar.zst.gpg"
test -x "$HOME/qnx800/host/linux/x86_64/usr/bin/qcc"
echo "QNX SDP ready in ~/qnx800"
