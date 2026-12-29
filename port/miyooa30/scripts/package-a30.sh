#!/bin/sh
# Build the A30PORTS release folder and zip. Game files are never packaged.
set -eu
HERE="$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)"
PORT="$(CDPATH= cd -- "$HERE/.." && pwd)"
ROOT="$(CDPATH= cd -- "$PORT/../.." && pwd)"
NAME="Retro City Rampage DX"
OUT="$PORT/dist/$NAME"
BIN="${RCR_A30_BIN:-$PORT/build/a30/rcr_a30}"
SETUP_BIN="${RCR_SETUP_BIN:-$PORT/build/a30/rcrsetup}"

[ -x "$BIN" ] || { echo "missing $BIN; run port/miyooa30/build.sh first" >&2; exit 2; }
[ -x "$SETUP_BIN" ] || { echo "missing $SETUP_BIN; run port/miyooa30/build.sh first" >&2; exit 2; }
mkdir -p "$OUT"
cp "$BIN" "$OUT/rcr_a30"
cp "$SETUP_BIN" "$OUT/rcrsetup"
cp "$PORT/launcher/Retro City Rampage DX.sh" "$PORT/dist/Retro City Rampage DX.sh"
cp "$ROOT/README.md" "$OUT/README.md"
cp "$ROOT/NOTICE.md" "$OUT/NOTICE.md"
chmod +x "$OUT/rcr_a30" "$OUT/rcrsetup" "$PORT/dist/Retro City Rampage DX.sh"

if command -v zip >/dev/null 2>&1; then
  rm -f "$PORT/dist/Retro-City-Rampage-DX-A30.zip"
  (cd "$PORT/dist" && zip -qr -n .apk:.obb "Retro-City-Rampage-DX-A30.zip" \
      "Retro City Rampage DX.sh" "$NAME" -x '*.apk' '*.obb' '*.log' '*.zip')
  echo "packaged: $PORT/dist/Retro-City-Rampage-DX-A30.zip"
else
  echo "packaged: $PORT/dist/Retro City Rampage DX.sh -> $OUT (zip not installed)"
fi
