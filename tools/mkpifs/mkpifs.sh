#!/bin/bash
# mkpifs.sh <rootfs> <out.img>
# Packs *.lang and *.pfont into a simple PIFS container.
# Format (all integers little-endian):
#   "PIFS"            4 bytes
#   version           u32
#   count             u32
#   repeated count:
#     path_len        u16
#     path            utf-8, no NUL
#     data_len        u32
#     data            raw bytes

set -e

ROOT="$1"
OUT="$2"

if [ -z "$ROOT" ] || [ -z "$OUT" ]; then
    echo "[mkpifs] usage: mkpifs.sh <rootfs> <out.img>" >&2
    exit 1
fi

if [ ! -d "$ROOT" ]; then
    echo "[mkpifs] ERROR: $ROOT is not a directory" >&2
    exit 1
fi

OUT_DIR="$(dirname "$OUT")"
if [ "$OUT_DIR" != "." ] && [ ! -d "$OUT_DIR" ]; then
    mkdir -p "$OUT_DIR"
fi

FILES=()
while IFS= read -r -d '' f; do
    FILES+=("$f")
done < <(
    {
        find "$ROOT/PozitronOS/Sys32/lang"     -type f -name '*.lang'  -print0 2>/dev/null
        find "$ROOT/PozitronOS/SysFiles/fonts" -type f -name '*.pfont' -print0 2>/dev/null
    } | sort -z
)

COUNT=${#FILES[@]}
echo "[mkpifs] entries: $COUNT"

# Little-endian byte writers.
# NOTE: single backslash in printf format => real byte output.
byte()   { printf "\\x$(printf '%02x' $(( $1 & 0xFF )))"; }
u16le()  {
    local v=$1
    byte $((  v        & 0xFF ))
    byte $(( (v >>  8) & 0xFF ))
}
u32le()  {
    local v=$1
    byte $((  v        & 0xFF ))
    byte $(( (v >>  8) & 0xFF ))
    byte $(( (v >> 16) & 0xFF ))
    byte $(( (v >> 24) & 0xFF ))
}

TMP="${OUT}.tmp"
: > "$TMP"

printf 'PIFS' >> "$TMP"
u32le 1       >> "$TMP"
u32le "$COUNT" >> "$TMP"

idx=0
for f in "${FILES[@]}"; do
    idx=$((idx + 1))
    rel="${f#$ROOT/}"
    rel="${rel//\\//}"

    plen=$(printf '%s' "$rel" | wc -c)
    dlen=$(wc -c < "$f")

    if [ "$plen" -gt 65535 ]; then
        echo "[mkpifs] WARN: path too long, skip: $rel" >&2
        continue
    fi

    u16le "$plen"  >> "$TMP"
    printf '%s' "$rel" >> "$TMP"
    u32le "$dlen"  >> "$TMP"
    cat "$f"       >> "$TMP"

    echo "[mkpifs]   + $rel ($dlen bytes)"
done

mv "$TMP" "$OUT"
echo "[mkpifs] wrote $OUT: $COUNT entries"