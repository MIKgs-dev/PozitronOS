#!/bin/bash
set -e

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
cd "$SCRIPT_DIR"

SRC_DIR="$SCRIPT_DIR/fonts_src"
OUT_BASE="$SCRIPT_DIR/../../main_system/rootfs/PozitronOS/SysFiles/fonts"
FONT_SIZES="${FONT_SIZES:-12,16,20}"
SUPERSAMPLE="${FONT_SUPERSAMPLE:-4}"
CHARSET="latin,latin1,latinext-a,cyrillic,punct,arrows,symbols,tech,shapes"

if [ ! -d "$SRC_DIR" ]; then
    echo "[fonts] ERROR: $SRC_DIR not found. Create it and put .ttf files there."
    exit 1
fi

TTF_COUNT=$(find "$SRC_DIR" -maxdepth 1 -type f -iname "*.ttf" 2>/dev/null | wc -l)
if [ "$TTF_COUNT" -eq 0 ]; then
    echo "[fonts] ERROR: no .ttf files in $SRC_DIR"
    echo "[fonts] Put TTF fonts (e.g. DejaVuSans.ttf) there and rerun."
    exit 1
fi

echo "[fonts] Cleaning $OUT_BASE (all subdirs)..."
if [ -d "$OUT_BASE" ]; then
    find "$OUT_BASE" -mindepth 1 -maxdepth 1 -exec rm -rf {} +
fi
mkdir -p "$OUT_BASE"

echo "[fonts] Compiling fontgen..."
gcc -O2 -std=c99 -Wall -Wextra \
    ttf.c raster.c pfont_write.c main.c \
    -lm -o fontgen
if [ $? -ne 0 ]; then
    echo "[fonts] ERROR: fontgen compilation failed"
    exit 1
fi

IFS=',' read -ra SIZES <<< "$FONT_SIZES"
PROBE_SIZE="${SIZES[0]}"

for ttf_path in "$SRC_DIR"/*.ttf; do
    [ -e "$ttf_path" ] || continue
    ttf_file="$(basename "$ttf_path")"
    family="${ttf_file%.ttf}"
    out_dir="$OUT_BASE/$family"

    echo ""
    echo "[fonts] === $ttf_file -> $family/ ==="
    mkdir -p "$out_dir"

    echo "[fonts]   probing coverage at ${PROBE_SIZE}px..."
    probe_out=$(./fontgen \
        -i "$ttf_path" \
        -o /tmp/_probe.pfont \
        -s "$PROBE_SIZE" \
        --charset "$CHARSET" \
        --supersample "$SUPERSAMPLE" 2>&1)
    probe_rc=$?
    if [ $probe_rc -ne 0 ]; then
        echo "[fonts]   ERROR: probe failed"
        echo "$probe_out"
        exit 1
    fi
    coverage_line=$(echo "$probe_out" | grep '^coverage:' | head -1)
    has_latin=$(echo "$coverage_line" | sed -n 's/.*latin=\([0-9]\).*/\1/p')
    has_cyrillic=$(echo "$coverage_line" | sed -n 's/.*cyrillic=\([0-9]\).*/\1/p')
    has_greek=$(echo "$coverage_line" | sed -n 's/.*greek=\([0-9]\).*/\1/p')
    echo "[fonts]   coverage: latin=${has_latin:-0} cyrillic=${has_cyrillic:-0} greek=${has_greek:-0}"
    rm -f /tmp/_probe.pfont

    for size in "${SIZES[@]}"; do
        out_file="$out_dir/font_${size}.pfont"
        echo "[fonts]   ${size}px -> $out_file"
        ./fontgen \
            -i "$ttf_path" \
            -o "$out_file" \
            -s "$size" \
            --charset "$CHARSET" \
            --supersample "$SUPERSAMPLE"
        if [ $? -ne 0 ]; then
            echo "[fonts]   ERROR: failed at ${size}px"
            exit 1
        fi
    done

    echo "[fonts]   writing meta.conf..."
    {
        echo "family=$family"
        echo "style=Regular"
        echo "source=$ttf_file"
        echo "sizes=$FONT_SIZES"
        echo "charset=$CHARSET"
        echo "supersample=$SUPERSAMPLE"
        echo "has_latin=${has_latin:-0}"
        echo "has_cyrillic=${has_cyrillic:-0}"
        echo "has_greek=${has_greek:-0}"
    } > "$out_dir/meta.conf"
done

echo ""
echo "[fonts] Compiling test_render..."
if gcc -O2 -std=c99 -Wall -Wextra pfont_read.c test_render.c -o test_render; then
    first_sample=""
    for d in "$OUT_BASE"/*/; do
        [ -d "$d" ] || continue
        first_sample=$(find "$d" -maxdepth 1 -name "font_16.pfont" 2>/dev/null | head -1)
        if [ -n "$first_sample" ]; then
            break
        fi
    done
    if [ -n "$first_sample" ]; then
        echo "[fonts] Rendering preview from $first_sample"
        ./test_render "$first_sample" "$SCRIPT_DIR/test_render.bmp"
        echo "[fonts] Preview: $SCRIPT_DIR/test_render.bmp"
    fi
else
    echo "[fonts] WARNING: test_render build failed (non-critical)"
fi

echo ""
echo "[fonts] Done. Families in $OUT_BASE:"
ls -1 "$OUT_BASE"