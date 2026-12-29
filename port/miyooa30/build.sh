#!/bin/sh
# Build the A30 host inside the shared toolchain image.
set -eu
HERE="$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)"
ROOT="$(CDPATH= cd -- "$HERE/../.." && pwd)"
IMAGE="${A30_IMAGE:-a30-toolchain:latest}"
OUT="${A30_BUILD_DIR:-$HERE/build/a30}"

command -v docker >/dev/null 2>&1 || { echo "docker not found" >&2; exit 2; }
docker image inspect "$IMAGE" >/dev/null 2>&1 || {
  echo "missing Docker image '$IMAGE'; see port/miyooa30/README.md" >&2
  exit 2
}

mkdir -p "$OUT"
exec docker run --rm \
  --user "$(id -u):$(id -g)" \
  -e HOME=/tmp \
  -v "$ROOT":/src \
  -v "$OUT":/builddir \
  -w /src \
  "$IMAGE" \
  bash -lc 'cd /src/port/miyooa30 && make -j"$(nproc)" OUT=/builddir'
