#!/usr/bin/env bash
# Host test for the library scan (src/maphash.c, json.c, sha1.c): hashes every map in a CustomLevels folder in C and
# compares with tools/maphash.js (itself checked against SongCore's cache). Runs the C part in the build image.
# Usage (Git Bash): tests/host/run.sh [CustomLevels dir]
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
project="$(cd "$here/../.." && pwd)"
maps="${1:-D:/Software/BSManager/SharedContent/SharedMaps/CustomLevels}"
out="$project/build/host"
mkdir -p "$out"
if command -v cygpath >/dev/null 2>&1; then
  pm="$(cygpath -m "$project")"; mm="$(cygpath -m "$maps")"; export MSYS_NO_PATHCONV=1
else
  pm="$project"; mm="$maps"
fi
docker run --rm -v "$pm:/p" -v "$mm:/maps:ro" -w /p ps4-goldhen-build bash -c \
  'clang -O2 -Wall -Wextra -Isrc tests/host/maphash_test.c tests/host/fsys_host.c src/maphash.c src/json.c src/sha1.c -o build/host/maphash_test && build/host/maphash_test /maps' \
  | sed 's|  /maps/|  |' | sort -k2 > "$out/c.txt"
( cd "$maps" && for d in */; do printf '%s\0' "$mm/${d%/}"; done ) | xargs -0 node "$pm/tools/maphash.js" \
  | LC_ALL=C sed 's|  .*/\([^/]*\)$|  \1|' | sort -k2 > "$out/js.txt" || true
echo "C: $(wc -l < "$out/c.txt") maps, JS: $(wc -l < "$out/js.txt") maps"
if diff "$out/js.txt" "$out/c.txt" > "$out/diff.txt"; then echo "PASS: identical"; else echo "FAIL:"; head -20 "$out/diff.txt"; exit 1; fi
