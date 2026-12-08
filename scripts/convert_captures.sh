#!/bin/bash
# Convert NAM A2 captures (.nam, SlimmableContainer) into the two .namb files
# Stompcell loads: <name>.lite.namb (fallback inside the spine) and
# <name>.full.namb (the amp cell).
#
#   NAM2NAMB=/path/to/nam2namb scripts/convert_captures.sh <models-dir> [out-dir]
#
# nam2namb comes from https://github.com/tone-3000/nam-binary-loader (built
# against NeuralAmpModelerCore). The source models used for the bundled
# captures are listed in assets/SOURCES.md.
set -euo pipefail
src=${1:?models dir}
out=${2:-$(dirname "$0")/../assets/captures}
tool=${NAM2NAMB:-nam2namb}
mkdir -p "$out"
for f in "$src"/*.nam; do
  name=$(basename "$f" .nam)
  name=${name%-a2}
  if ! grep -q SlimmableContainer "$f"; then
    echo "skip $f (not an A2 SlimmableContainer)"
    continue
  fi
  "$tool" --slim 0.25 "$f" "$out/$name.lite.namb" 2>/dev/null
  "$tool" --slim 1.0 "$f" "$out/$name.full.namb" 2>/dev/null
  echo "$name: $(stat -c %s "$out/$name.lite.namb") B lite, $(stat -c %s "$out/$name.full.namb") B full"
done
