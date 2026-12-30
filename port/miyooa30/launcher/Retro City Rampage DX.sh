#!/bin/sh
# Retro City Rampage DX -- Miyoo A30 (spruceOS) launcher.
#
# Layout, both items in /mnt/SDCARD/Roms/A30PORTS/:
#   Retro City Rampage DX.sh
#   Retro City Rampage DX/
#     rcr_a30
#     rcrsetup
#     libRCRDX.so              (from your own APK, lib/armeabi-v7a/)
#     assets/                  (gamedata_ios.bfp, audio_*.bap, ...)
#     banner.png               (menu artwork source; optional)
#
# First run needs your own:
#   *.apk  (Retro City Rampage DX, com.vblank.RCRDX, armeabi-v7a build)
ROOT="$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)"
GAMEDIR="$ROOT/Retro City Rampage DX"
cd "$GAMEDIR" || exit 1

LOG="${RCR_LOG:-/tmp/rcr.log}"
[ -f "$LOG" ] && mv -f "$LOG" "$LOG.prev"
: > "$LOG"
exec >>"$LOG" 2>&1

say() {
    echo "$*"
    echo "$*" >/dev/tty1 2>/dev/null || true
}
fail() {
    say ""
    say "Retro City Rampage DX -- $*"
    say "See $LOG"
    sleep 10
    exit 1
}

echo "=== launcher start: $(date) ==="
echo "pwd=$(pwd)"
echo "rcr_a30: $(ls -l ./rcr_a30 2>/dev/null)"

# Menu icon: prefer a prepared PNG beside the launcher; otherwise the host
# crops the APK's banner art on first start (rcr_icon_ensure).
ICON_SRC="$ROOT/Retro City Rampage DX.png"
ICON_DST="$ROOT/Imgs/Retro City Rampage DX.png"
if [ ! -s "$ICON_DST" ] && [ -s "$ICON_SRC" ]; then
    mkdir -p "$ROOT/Imgs"
    cp -f "$ICON_SRC" "$ICON_DST"
fi

# ── Runtime environment ───────────────────────────────────────────────────
export HOME="$GAMEDIR"
export RCR_DIR="$GAMEDIR"
export RCR_LOG="$LOG"
export LD_LIBRARY_PATH="$GAMEDIR:/usr/miyoo/lib:/usr/miyoo/lib/sdl2:/usr/lib:${LD_LIBRARY_PATH:-}"
export SDL_VIDEODRIVER="${SDL_VIDEODRIVER:-mali}"
export SDL_AUDIODRIVER="${SDL_AUDIODRIVER:-alsa,dsp}"
export MALLOC_ARENA_MAX="${MALLOC_ARENA_MAX:-2}"
export A30_ROTATE="${A30_ROTATE:-90}"
export A30_DEPTH24="${A30_DEPTH24:-1}"

for d in /usr/lib /usr/miyoo/lib /usr/miyoo/lib/sdl2; do
    [ -z "${SDL_VIDEO_GL_DRIVER:-}" ] && [ -e "$d/libGLESv2.so" ] && export SDL_VIDEO_GL_DRIVER="$d/libGLESv2.so"
    [ -z "${SDL_VIDEO_EGL_DRIVER:-}" ] && [ -e "$d/libEGL.so" ] && export SDL_VIDEO_EGL_DRIVER="$d/libEGL.so"
done

# ── First-run data extraction ─────────────────────────────────────────────
if [ ! -f libRCRDX.so ] || [ ! -f assets/gamedata_ios.bfp ]; then
    APK=""
    for f in ./*; do
        [ -f "$f" ] || continue
        case "$f" in
            *.[aA][pP][kK]) APK="$f"; break ;;
        esac
    done
    [ -n "$APK" ] || fail "missing the game APK (Retro City Rampage DX, armeabi-v7a build)"

    FREE_KB=$(df -k . | awk 'NR==2 {print $4}')
    if [ -n "$FREE_KB" ] && [ "$FREE_KB" -lt 200000 ]; then
        fail "not enough free space: need about 200 MB for the extracted data"
    fi

    # The firmware has no usable unzip, so setup performs the extraction with
    # its own streaming ZIP reader and draws progress on the panel.
    say "Retro City Rampage DX -- first-run setup"
    say "Extracting the APK (about 15 MB archive)."
    [ -x ./rcrsetup ] || fail "rcrsetup is missing from the port folder"
    RCR_SETUP_APK="$APK" ./rcrsetup || \
        fail "setup failed; check the APK version (needs lib/armeabi-v7a)"

    [ -f libRCRDX.so ] || fail "APK did not contain lib/armeabi-v7a/libRCRDX.so (arm64-only?)"
    [ -f assets/gamedata_ios.bfp ] || fail "APK assets did not produce gamedata_ios.bfp"

    rm -f "$APK"
    say "Setup complete."
fi

if [ ! -f libRCRDX.so ]; then
    fail "libRCRDX.so is missing; copy it from the APK's lib/armeabi-v7a/"
fi

# Keep the stock stick daemon in analog mode for a single-stick game.
killall -q -USR1 joystickinput 2>/dev/null || true

say "Starting Retro City Rampage DX..."
[ -x ./rcr_a30 ] || chmod +x ./rcr_a30 2>/dev/null || true
echo "=== game starting: $(date) ==="
./rcr_a30
ret=$?
echo "=== game exited: $(date) status=$ret ==="
[ "$ret" -ge 128 ] && echo "=== terminated by signal $((ret - 128)) ==="
sync
killall -q -USR1 joystickinput 2>/dev/null || true
exit "$ret"