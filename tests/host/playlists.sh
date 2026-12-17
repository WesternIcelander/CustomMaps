#!/usr/bin/env bash
# Host test for src/playlists.c: reads a Playlists folder in the build image and prints each playlist.
# Usage (Git Bash): tests/host/playlists.sh [Playlists dir]
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
project="$(cd "$here/../.." && pwd)"
dir="${1:-D:/Software/BSManager/SharedContent/Playlists}"
mkdir -p "$project/build/host"
if command -v cygpath >/dev/null 2>&1; then
  pm="$(cygpath -m "$project")"; dm="$(cygpath -m "$dir")"; export MSYS_NO_PATHCONV=1
else
  pm="$project"; dm="$dir"
fi
docker run --rm -v "$pm:/p" -v "$dm:/pl:ro" -w /p ps4-goldhen-build bash -c \
  "clang -O2 -Wall -Wextra -Isrc -DCM_PLAYLISTS_DIR='\"/pl\"' tests/host/playlists_test.c tests/host/fsys_host.c src/playlists.c src/json.c src/sha1.c -o build/host/playlists_test && build/host/playlists_test"
