#!/bin/bash

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
PROJECT_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"
DRIVERS_SRC="$SCRIPT_DIR/Drivers"
DRIVERS_DST="$PROJECT_ROOT/main_system/rootfs/PozitronOS/Sys32/Sysdriv"
INCLUDE_PATH="$PROJECT_ROOT/main_system/include"
LINKER_SCRIPT="$SCRIPT_DIR/linker.ld"

RED='\033[0;31m'
GREEN='\033[0;32m'
YELLOW='\033[1;33m'
BLUE='\033[0;34m'
NC='\033[0m'

log_info() { echo -e "${BLUE}[INFO]${NC} $1"; }
log_ok() { echo -e "${GREEN}[OK]${NC} $1"; }
log_error() { echo -e "${RED}[ERROR]${NC} $1"; }
log_warn() { echo -e "${YELLOW}[WARN]${NC} $1"; }

if [ ! -d "$DRIVERS_SRC" ]; then
    log_error "Drivers source directory not found: $DRIVERS_SRC"
    exit 1
fi

if [ ! -f "$LINKER_SCRIPT" ]; then
    log_error "Linker script not found: $LINKER_SCRIPT"
    exit 1
fi

mkdir -p "$DRIVERS_DST"

log_info "Cleaning old drivers from $DRIVERS_DST"
rm -f "$DRIVERS_DST"/*.drv

CFLAGS="-m32 -ffreestanding -nostdlib \
    -fno-pic -fno-stack-protector -fno-builtin \
    -fno-asynchronous-unwind-tables \
    -fno-exceptions -fno-leading-underscore \
    -fno-common \
    -I$INCLUDE_PATH \
    -w -O2"

# ld с подавлением всех предупреждений.
# База каждого драйвера задаётся отдельно через -Ttext, поэтому в LDFLAGS её нет.
LDFLAGS="-m elf_i386 -static --nmagic -T $LINKER_SCRIPT"

# ---- Слоты драйверов ----
# 0x400000 — после kernel code (kernel bounds ~0x101000–0x21D649) и
# до heap ядра (0x1000000). Каждый драйвер — свой слот 64 КБ.
# Диапазон 0x400000–0x1000000 = 12 МБ → 192 слота.
DRV_BASE_FIRST=$((0x400000))
DRV_SLOT_SIZE=$((0x10000))     # 64 КБ

log_info "=========================================="
log_info "Building drivers for PozitronOS"
log_info "=========================================="
log_info "Source:      $DRIVERS_SRC"
log_info "Destination: $DRIVERS_DST"
log_info "Include:     $INCLUDE_PATH"
log_info "Slots:       base=0x$(printf '%X' $DRV_BASE_FIRST), size=0x$(printf '%X' $DRV_SLOT_SIZE) ($((DRV_SLOT_SIZE / 1024)) KB)"
log_info ""

TOTAL=0
SUCCESS=0
FAILED=0
DRV_INDEX=0
ERRORS=""

for source in "$DRIVERS_SRC"/*.c; do
    if [ ! -f "$source" ]; then
        continue
    fi

    TOTAL=$((TOTAL + 1))
    filename=$(basename "$source" .c)
    output="$DRIVERS_DST/$filename.drv"
    DRV_BASE=$((DRV_BASE_FIRST + DRV_INDEX * DRV_SLOT_SIZE))
    DRV_INDEX=$((DRV_INDEX + 1))

    log_info "Building $filename (slot base=0x$(printf '%X' $DRV_BASE))..."

    # Компиляция — ошибки в файл, чтобы не мусорить
    if ! gcc $CFLAGS -c "$source" -o "/tmp/$filename.o" 2>/dev/null; then
        log_error "Failed to compile $filename"
        ERROR_MSG=$(gcc $CFLAGS -c "$source" -o "/tmp/$filename.o" 2>&1 >/dev/null)
        ERRORS="$ERRORS
=== COMPILATION ERROR: $filename ===
$ERROR_MSG
"
        FAILED=$((FAILED + 1))
        rm -f "/tmp/$filename.o"
        continue
    fi

    # Линковка с уникальным -Ttext для каждого драйвера
    if ! ld $LDFLAGS -Ttext=$DRV_BASE "/tmp/$filename.o" -o "$output" 2>/dev/null; then
        log_error "Failed to link $filename"
        ERROR_MSG=$(ld $LDFLAGS -Ttext=$DRV_BASE "/tmp/$filename.o" -o "$output" 2>&1 >/dev/null)
        ERRORS="$ERRORS
=== LINKER ERROR: $filename ===
$ERROR_MSG
"
        FAILED=$((FAILED + 1))
        rm -f "/tmp/$filename.o"
        continue
    fi

    # Убираем мусорные секции (тихо)
    strip --strip-all "$output" 2>/dev/null
    objcopy -R .eh_frame -R .comment -R .eh_frame_hdr -R .got -R .got.plt "$output" 2>/dev/null

    rm -f "/tmp/$filename.o"
    SUCCESS=$((SUCCESS + 1))
    log_ok "$filename.drv built (0x$(printf '%X' $DRV_BASE))"
done

log_info ""
log_info "=========================================="
log_info "Build summary:"
log_info "  Total:   $TOTAL"
log_info "  Success: $SUCCESS"
log_info "  Failed:  $FAILED"
log_info "  Slots used: $DRV_INDEX / 192"
log_info "=========================================="

if [ -n "$ERRORS" ]; then
    log_error "ERRORS FOUND:"
    echo ""
    echo "$ERRORS"
    echo ""
    exit 1
elif [ $TOTAL -eq 0 ]; then
    log_warn "No drivers found to build"
    exit 0
else
    log_ok "All drivers built successfully!"
    exit 0
fi