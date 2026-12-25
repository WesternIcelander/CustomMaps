#!/usr/bin/env bash
# Host test for src/playcheck.c (see playcheck_test.c). Usage (Git Bash): tests/host/playcheck.sh [CustomLevels dir]
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
project="$(cd "$here/../.." && pwd)"
maps="${1:-D:/Software/BSManager/SharedContent/SharedMaps/CustomLevels}"
mkdir -p "$project/build/host"
if command -v cygpath >/dev/null 2>&1; then
  pm="$(cygpath -m "$project")"; mm="$(cygpath -m "$maps")"; export MSYS_NO_PATHCONV=1
else
  pm="$project"; mm="$maps"
fi
docker run --rm -v "$pm:/p" -v "$mm:/maps:ro" -w /p ps4-goldhen-build bash -c \
  'clang -O2 -Wall -Wextra -Isrc -Itests/host/stub tests/host/playcheck_test.c tests/host/fsys_host.c src/playcheck.c src/json.c src/sha1.c -lpthread -o build/host/playcheck_test && build/host/playcheck_test /maps'
