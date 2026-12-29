#!/bin/sh
# Check the built A30 binaries against host-side expectations.
set -eu
HERE="$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)"
if [ "$#" -gt 0 ]; then
    BINS="$*"
else
    BINS="$HERE/../build/a30/rcr_a30 $HERE/../build/a30/rcrsetup"
fi

fail=0
for BIN in $BINS; do
    [ -f "$BIN" ] || { echo "missing $BIN" >&2; exit 2; }
    echo "== $BIN =="
    file "$BIN" | grep -q 'ELF 32-bit LSB.*ARM' || { echo "not a 32-bit ARM ELF"; fail=1; }
    max=$(readelf --version-info "$BIN" | grep -o 'GLIBC_[0-9.]*' | sort -Vu | tail -1)
    echo "glibc floor: ${max:-none}"
    if [ -n "$max" ]; then
        highest=$(printf '%s\nGLIBC_2.23\n' "$max" | sort -V | tail -1)
        if [ "$highest" != "GLIBC_2.23" ]; then
            echo "glibc floor above 2.23"; fail=1
        fi
    fi
    if readelf -d "$BIN" | grep -q 'libstdc++'; then echo "host links libstdc++"; fail=1; fi
    if readelf -d "$BIN" | grep -qE 'NEEDED.*\[(/(workspace|src|home|builddir|opt)|\.\.?/)'; then
        echo "absolute build path in DT_NEEDED"; fail=1
    fi
    echo "DT_NEEDED:"
    readelf -d "$BIN" | awk '/NEEDED/{print "  "$NF}'
done
[ "$fail" -eq 0 ] || exit 1
echo "check OK: $BINS"
