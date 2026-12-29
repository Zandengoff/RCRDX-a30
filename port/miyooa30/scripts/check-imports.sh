#!/bin/sh
# Compare a user's librcrdx.so UND set with src/imports_a30.c.
set -eu
HERE="$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)"
SO="${1:-${RCR_LIB:-}}"
TABLE="$HERE/../src/imports_a30.c"
if [ -z "$SO" ] || [ ! -f "$SO" ]; then
    echo "usage: $0 /path/to/librcrdx.so" >&2
    exit 2
fi

tmp="${TMPDIR:-/tmp}/rcr-imports.$$"
trap 'rm -f "$tmp".*' EXIT
readelf -Ws "$SO" | awk '$7=="UND"{print $8}' | sed 's/@.*//' | grep -v '^$' | sort -u > "$tmp.so"
sed -n 's/^[[:space:]]*IMP("\([^"]*\)".*/\1/p' "$TABLE" | sort -u > "$tmp.table"

echo "so imports: $(wc -l < "$tmp.so")"
echo "table:      $(wc -l < "$tmp.table")"
missing=$(comm -23 "$tmp.so" "$tmp.table")
extra=$(comm -13 "$tmp.so" "$tmp.table")
if [ -n "$missing" ]; then echo "MISSING:"; echo "$missing"; exit 1; fi
if [ -n "$extra" ]; then echo "EXTRA:"; echo "$extra"; exit 1; fi
echo "import table matches"
