#!/usr/bin/env bash
# Run `make <args>` for this project inside the ps4-goldhen-build image.
# Mounts the parent PS4 folder at /work, so SHARED=../Shared (the shared repo's working copy) also works.
# The image is defined in the shared submodule: external/goldhen-il2cpp-bridge/docker/Dockerfile.
# Usage (Git Bash or Linux): docker/build.sh [make targets/vars...]
set -euo pipefail

IMAGE=ps4-goldhen-build
here="$(cd "$(dirname "$0")" && pwd)"
project="$(cd "$here/.." && pwd)"
root="$(cd "$project/.." && pwd)"
name="$(basename "$project")"

# Git Bash: convert /d/... to D:/... for Docker, and stop MSYS rewriting /work paths.
if command -v cygpath >/dev/null 2>&1; then
  root="$(cygpath -m "$root")"
  export MSYS_NO_PATHCONV=1
fi

if ! docker image inspect "$IMAGE" >/dev/null 2>&1; then
  docker build -t "$IMAGE" "$project/external/goldhen-il2cpp-bridge/docker"
fi

exec docker run --rm -v "$root:/work" -w "/work/$name" "$IMAGE" make "$@"
