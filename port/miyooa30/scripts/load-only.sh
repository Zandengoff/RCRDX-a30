#!/bin/sh
# Host-side loader smoke test under qemu-arm. Requires the user's own
# libRCRDX.so in the directory given.
set -eu
HERE="$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)"
PORT="$(CDPATH= cd -- "$HERE/.." && pwd)"
GAME_DIR="${1:-${RCR_GAME_DIR:-}}"
BIN="${RCR_A30_BIN:-$PORT/build/a30/rcr_a30}"

if [ -z "$GAME_DIR" ] || [ ! -f "$GAME_DIR/libRCRDX.so" ]; then
    echo "usage: $0 /path/to/folder-containing-libRCRDX.so" >&2
    exit 2
fi
[ -x "$BIN" ] || { echo "missing $BIN; run port/miyooa30/build.sh" >&2; exit 2; }

exec docker run --rm \
  -v "$GAME_DIR":/game:ro \
  -v "$BIN":/rcr_a30:ro \
  -e RCR_LOAD_ONLY_JNI \
  -e RCR_LOAD_ONLY_NOINIT \
  a30-toolchain:latest bash -lc '
    export RCR_DIR=/game RCR_LOAD_ONLY=1 RCR_LOG=/tmp/rcr-load.log
    export RCR_LOAD_ONLY_JNI="${RCR_LOAD_ONLY_JNI:-1}"
    export LD_LIBRARY_PATH=/workspace/miyooa30/usr/lib:/workspace/miyooa30/usr/miyoo/lib
    qemu-arm-static -L /opt/a30sysroot /rcr_a30
    rc=$?
    echo "--- log ---"
    cat /tmp/rcr-load.log 2>/dev/null || true
    exit $rc
  '
