#!/bin/bash

if [ $# -ne 2 ]; then
    echo "Usage: $0 <source.c> <output.poz>"
    exit 1
fi

SOURCE="$1"
OUTPUT="$2"

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
LIBPOZ_DIR="$SCRIPT_DIR/libpoz"
LIBPOZ_A="/tmp/libpoz.a"
LINKER_SCRIPT="$SCRIPT_DIR/link.ld"

if [ ! -f "$LINKER_SCRIPT" ]; then
    echo "[ERROR] Linker script not found: $LINKER_SCRIPT"
    exit 1
fi

CFLAGS="-m32 -ffreestanding -nostdlib \
    -fno-pic -fno-stack-protector -fno-builtin \
    -fno-asynchronous-unwind-tables \
    -fno-exceptions \
    -I$SCRIPT_DIR/include -I$LIBPOZ_DIR"

mkdir -p /tmp/pozlib_objs
rm -f /tmp/pozlib_objs/*.o
rm -f "$LIBPOZ_A"

LIBPOZ_OBJS=""
if [ -d "$LIBPOZ_DIR" ]; then
    for src in "$LIBPOZ_DIR"/*.c; do
        [ -e "$src" ] || continue
        base=$(basename "$src" .c)
        obj="/tmp/pozlib_objs/${base}.o"

        gcc $CFLAGS -c "$src" -o "$obj"
        if [ $? -ne 0 ]; then
            echo "[LIBPOZ COMPILE FAILED] $src"
            exit 1
        fi
        LIBPOZ_OBJS="$LIBPOZ_OBJS $obj"
    done
fi

if [ -n "$LIBPOZ_OBJS" ]; then
    ar rcs "$LIBPOZ_A" $LIBPOZ_OBJS
fi

gcc $CFLAGS -c "$SOURCE" -o /tmp/prog.o
if [ $? -ne 0 ]; then
    echo "[COMPILE FAILED]"
    exit 1
fi

gcc -m32 -ffreestanding -nostdlib \
    -fno-pic -fno-stack-protector -fno-builtin \
    -fno-asynchronous-unwind-tables \
    -c "$SCRIPT_DIR/crt/crt0.c" -o /tmp/crt0.o
if [ $? -ne 0 ]; then
    echo "[CRT0 COMPILE FAILED]"
    exit 1
fi

GCC_LIB=$(gcc -m32 -print-libgcc-file-name 2>/dev/null)

LIBPOZ_LINK=""
if [ -f "$LIBPOZ_A" ]; then
    LIBPOZ_LINK="$LIBPOZ_A"
fi

LD_OUT=$(ld -m elf_i386 \
    -static \
    --nmagic \
    --no-warn-rwx-segments \
    -T "$LINKER_SCRIPT" \
    /tmp/crt0.o /tmp/prog.o $LIBPOZ_LINK "$GCC_LIB" \
    -o "$OUTPUT" 2>&1)
LD_RC=$?

if [ $LD_RC -ne 0 ]; then
    echo "[LINK FAILED]"
    echo "$LD_OUT"
    rm -f /tmp/prog.o /tmp/crt0.o
    exit 1
fi

echo "$LD_OUT" | grep -v "LOAD segment with RWX permissions"

strip --strip-all "$OUTPUT" 2>/dev/null

rm -f /tmp/prog.o /tmp/crt0.o

echo "Built: $OUTPUT"