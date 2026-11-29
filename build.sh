#!/bin/bash

sudo umount main_system/mnt_system 2>/dev/null || true
sudo losetup -d /dev/loop0 2>/dev/null || true
sudo losetup -d /dev/loop1 2>/dev/null || true
rmdir main_system/mnt_system 2>/dev/null || true

mkdir -p saved_images

echo "Cleaning old saved images..."
rm -f saved_images/system.img

echo "Cleaning previous builds..."
rm -rf main_system/build
rm -f main_system/kernel.bin
rm -f main_system/system.img
rm -f pozitron.iso
rm -rf main_system/iso

mkdir -p main_system/build

echo ""
echo "Build fonts? (y/N)"
read -r build_fonts

if [ "$build_fonts" = "y" ] || [ "$build_fonts" = "Y" ]; then
    echo "Building fonts..."
    if [ -d "tools/fontgen" ] && [ -f "tools/fontgen/build_fonts.sh" ]; then
        ( cd tools/fontgen && ./build_fonts.sh )
        if [ $? -ne 0 ]; then
            echo "ERROR: Font build failed!"
            exit 1
        fi
    else
        echo "ERROR: tools/fontgen not found!"
        exit 1
    fi
else
    echo "Skipping fonts (using pre-built .pfont in rootfs)"
fi
echo ""

echo "Build drivers? (y/N)"
read -r build_drivers

if [ "$build_drivers" = "y" ] || [ "$build_drivers" = "Y" ]; then
    echo "Building drivers..."
    if [ -d "PozitronOS_DriverFramework" ] && [ -f "PozitronOS_DriverFramework/build_all_drivers.sh" ]; then
        cd PozitronOS_DriverFramework
        ./build_all_drivers.sh
        cd ..
    else
        echo "ERROR: Driver framework not found!"
        exit 1
    fi
else
    echo "Skipping drivers"
fi

echo ""

echo "1/8 [Kernel] Compiling kernel_enter..."
nasm -f elf32 main_system/src/boot/boot.asm -o main_system/build/boot.o

echo "2/8 [Kernel] Compiling .asm files..."
nasm -f elf32 main_system/src/core/gdt_asm.asm -o main_system/build/gdt_asm.o
nasm -f elf32 main_system/src/core/idt_asm.asm -o main_system/build/idt_asm.o
nasm -f elf32 main_system/src/core/isr_asm.asm -o main_system/build/isr_asm.o
nasm -f elf32 main_system/src/core/irq_asm.asm -o main_system/build/irq_asm.o

echo "3/8 [Kernel] Compiling C files..."
CFLAGS="-m32 -ffreestanding -w -O1 -Wall -I./main_system/include -I./main_system/include/usb"

ACPICA_DIR="main_system/src/drivers/acpica"
ACPICA_CACHE="main_system/acpica_cache"
ACPICA_STAMP="$ACPICA_CACHE/.stamp"
ACPICA_CFLAGS="$CFLAGS -O0 -DACPI_MACHINE_WIDTH=32 -DACPI_USE_SYSTEM_CLIBRARY -DACPI_USE_LOCAL_CACHE \
    -I$ACPICA_DIR/include \
    -I$ACPICA_DIR/include/platform"

mkdir -p "$ACPICA_CACHE"

ACPICA_OBJS=""
for dir in dispatcher events executer hardware namespace parser resources tables utilities; do
    for file in $ACPICA_DIR/components/$dir/*.c; do
        [ -e "$file" ] || continue
        basename=$(basename "$file" .c)
        case "$basename" in
            rsdump|rsdumpinfo) continue ;;
        esac
        ACPICA_OBJS="$ACPICA_OBJS $ACPICA_CACHE/acpica_${dir}_${basename}.o"
    done
done

NEED_ACPICA_BUILD=0
if [ ! -f "$ACPICA_STAMP" ]; then
    NEED_ACPICA_BUILD=1
else
    NEWEST_SRC=$(find "$ACPICA_DIR" -name '*.c' -o -name '*.h' | xargs stat -c %Y 2>/dev/null | sort -n | tail -1)
    STAMP_TIME=$(stat -c %Y "$ACPICA_STAMP")
    if [ -z "$NEWEST_SRC" ] || [ "$NEWEST_SRC" -gt "$STAMP_TIME" ]; then
        NEED_ACPICA_BUILD=1
    fi
fi

if [ "$NEED_ACPICA_BUILD" = "1" ]; then
    echo "   [ACPICA] Cache invalid or missing, rebuilding..."
    rm -f "$ACPICA_CACHE"/*.o
    rm -f "$ACPICA_STAMP"

    ACPICA_CMD_LIST="main_system/build/acpica_cmds.sh"
    : > "$ACPICA_CMD_LIST"

    for dir in dispatcher events executer hardware namespace parser resources tables utilities; do
        for file in $ACPICA_DIR/components/$dir/*.c; do
            [ -e "$file" ] || continue
            basename=$(basename "$file" .c)
            case "$basename" in
                rsdump|rsdumpinfo) continue ;;
            esac
            obj="$ACPICA_CACHE/acpica_${dir}_${basename}.o"
            printf 'gcc %s -c "%s" -o "%s"\n' "$ACPICA_CFLAGS" "$file" "$obj" >> "$ACPICA_CMD_LIST"
        done
    done

    JOBS=$(nproc 2>/dev/null || echo 4)
    echo "   [ACPICA] Compiling components with $JOBS jobs..."
    xargs -P "$JOBS" -n 1 -d '\n' sh -c 'eval "$0"' < "$ACPICA_CMD_LIST"
    touch "$ACPICA_STAMP"
    echo "   [ACPICA] Compiling components done"
else
    echo "   [ACPICA] Cache is fresh, skipping compilation"
fi

USB_STACK_DIR="main_system/src/drivers/usb"
USB_CACHE="main_system/usb_stack_cache"
USB_STAMP="$USB_CACHE/.stamp"
USB_STACK_CFLAGS="$CFLAGS -std=c99"

mkdir -p "$USB_CACHE"

USB_STACK_OBJS=""
while IFS= read -r -d '' src_file; do
    base_name=$(basename "$src_file" .c)
    case "$base_name" in
        usb_glue|usb) continue ;;
    esac
    rel_dir=$(dirname "${src_file#$USB_STACK_DIR/}")
    safe_prefix=$(echo "$rel_dir" | tr '/.' '__')
    USB_STACK_OBJS="$USB_STACK_OBJS $USB_CACHE/usb_${safe_prefix}_${base_name}.o"
done < <(find "$USB_STACK_DIR" -name "*.c" -print0)

NEED_USB_BUILD=0
if [ ! -f "$USB_STAMP" ]; then
    NEED_USB_BUILD=1
else
    NEWEST_USB_SRC=$(find "$USB_STACK_DIR" -maxdepth 3 \( -name '*.c' -o -name '*.h' \) ! -name 'usb_glue.c' ! -name 'usb.c' | xargs stat -c %Y 2>/dev/null | sort -n | tail -1)
    USB_STAMP_TIME=$(stat -c %Y "$USB_STAMP")
    if [ -z "$NEWEST_USB_SRC" ] || [ "$NEWEST_USB_SRC" -gt "$USB_STAMP_TIME" ]; then
        NEED_USB_BUILD=1
    fi
fi

if [ "$NEED_USB_BUILD" = "1" ]; then
    echo "   [USB Stack] Cache invalid or missing, rebuilding..."
    rm -f "$USB_CACHE"/*.o
    rm -f "$USB_STAMP"

    USB_CMD_LIST="main_system/build/usb_cmds.sh"
    : > "$USB_CMD_LIST"

    while IFS= read -r -d '' src_file; do
        base_name=$(basename "$src_file" .c)
        case "$base_name" in
            usb_glue|usb) continue ;;
        esac
        rel_dir=$(dirname "${src_file#$USB_STACK_DIR/}")
        safe_prefix=$(echo "$rel_dir" | tr '/.' '__')
        obj="$USB_CACHE/usb_${safe_prefix}_${base_name}.o"
        printf 'gcc %s -c "%s" -o "%s"\n' "$USB_STACK_CFLAGS" "$src_file" "$obj" >> "$USB_CMD_LIST"
    done < <(find "$USB_STACK_DIR" -name "*.c" -print0)

    JOBS=$(nproc 2>/dev/null || echo 4)
    echo "   [USB Stack] Compiling with $JOBS jobs..."
    xargs -P "$JOBS" -n 1 -d '\n' sh -c 'eval "$0"' < "$USB_CMD_LIST"
    touch "$USB_STAMP"
    echo "   [USB Stack] Compiling done"
else
    echo "   [USB Stack] Cache is fresh, skipping compilation"
fi

gcc $ACPICA_CFLAGS -c main_system/src/drivers/acpi/acpi_osl.c -o main_system/build/acpi_osl.o

gcc $CFLAGS -c main_system/src/kernel/main.c -o main_system/build/main.o
gcc $CFLAGS -c main_system/src/kernel/memory.c -o main_system/build/memory.o
gcc $CFLAGS -c main_system/src/kernel/multiboot.c -o main_system/build/multiboot.o
gcc $CFLAGS -c main_system/src/kernel/logo.c -o main_system/build/logo.o
gcc $CFLAGS -c main_system/src/kernel/paging.c -o main_system/build/paging.o
gcc $CFLAGS -c main_system/src/kernel/device.c -o main_system/build/device.o
gcc $CFLAGS -c main_system/src/kernel/callout.c -o main_system/build/callout.o
gcc $CFLAGS -c main_system/src/kernel/mutex.c -o main_system/build/mutex.o
gcc $CFLAGS -c main_system/src/kernel/notif.c -o main_system/build/notif.o
gcc $CFLAGS -c main_system/src/kernel/timer_utils.c -o main_system/build/timer_utils.o
gcc $CFLAGS -c main_system/src/kernel/semaphore.c -o main_system/build/semaphore.o
gcc $CFLAGS -c main_system/src/kernel/auth.c -o main_system/build/auth.o
gcc $CFLAGS -c main_system/src/kernel/lang.c -o main_system/build/lang.o
gcc $CFLAGS -c main_system/src/kernel/drivermgr.c -o main_system/build/drivermgr.o
gcc $CFLAGS -c main_system/src/kernel/syscall.c -o main_system/build/syscall.o
gcc $CFLAGS -c main_system/src/kernel/task.c -o main_system/build/task.o
gcc $CFLAGS -c main_system/src/kernel/session.c -o main_system/build/session.o
gcc $CFLAGS -c main_system/src/kernel/clipboard.c -o main_system/build/clipboard.o
gcc $CFLAGS -c main_system/src/kernel/cpu_id.c -o main_system/build/cpu_id.o
gcc $CFLAGS -c main_system/src/kernel/fs_watch.c -o main_system/build/fs_watch.o
gcc $CFLAGS -c main_system/src/kernel/fs_opbuf.c -o main_system/build/fs_opbuf.o
gcc $CFLAGS -c main_system/src/kernel/installer.c -o main_system/build/installer.o
gcc $CFLAGS -c main_system/src/kernel/installer_fs.c -o main_system/build/installer_fs.o
gcc $CFLAGS -c main_system/src/kernel/access.c -o main_system/build/access.o
gcc $CFLAGS -c main_system/src/kernel/keymap.c -o main_system/build/keymap.o

gcc $CFLAGS -c main_system/src/drivers/serial.c -o main_system/build/serial.o
gcc $CFLAGS -c main_system/src/drivers/vga.c -o main_system/build/vga.o
gcc $CFLAGS -c main_system/src/drivers/vesa.c -o main_system/build/vesa.o
gcc $CFLAGS -c main_system/src/drivers/keyboard.c -o main_system/build/keyboard.o
gcc $CFLAGS -c main_system/src/drivers/mouse.c -o main_system/build/mouse.o
gcc $CFLAGS -c main_system/src/drivers/timer.c -o main_system/build/timer.o
gcc $CFLAGS -c main_system/src/drivers/pic.c -o main_system/build/pic.o
gcc $CFLAGS -c main_system/src/drivers/ports.c -o main_system/build/ports.o
gcc $CFLAGS -c main_system/src/drivers/cursor.c -o main_system/build/cursor.o
gcc $CFLAGS -c main_system/src/drivers/cmos.c -o main_system/build/cmos.o
gcc $CFLAGS -c main_system/src/drivers/power.c -o main_system/build/power.o
gcc $CFLAGS -c main_system/src/hw/scanner.c -o main_system/build/scanner.o
gcc $CFLAGS -c main_system/src/drivers/pci.c -o main_system/build/pci.o
gcc $CFLAGS -c main_system/src/drivers/ata.c -o main_system/build/ata.o
gcc $CFLAGS -c main_system/src/drivers/ahci.c -o main_system/build/ahci.o
gcc $CFLAGS -c main_system/src/drivers/disk.c -o main_system/build/disk.o
gcc $ACPICA_CFLAGS -c main_system/src/drivers/acpi.c -o main_system/build/acpi.o
gcc $CFLAGS -c main_system/src/drivers/vlog.c -o main_system/build/vlog.o
gcc $CFLAGS -c main_system/src/drivers/audio.c -o main_system/build/audio.o
gcc $CFLAGS -c main_system/src/drivers/usb/usb_glue.c -o main_system/build/usb_glue.o
gcc $CFLAGS -c main_system/src/drivers/usb/usb.c -o main_system/build/usb.o

gcc $CFLAGS -c main_system/src/core/event.c -o main_system/build/event.o
gcc $CFLAGS -c main_system/src/core/gdt.c -o main_system/build/gdt.o
gcc $CFLAGS -c main_system/src/core/idt.c -o main_system/build/idt.o
gcc $CFLAGS -c main_system/src/core/isr.c -o main_system/build/isr.o
gcc $CFLAGS -c main_system/src/core/prt.c -o main_system/build/prt.o
gcc $CFLAGS -c main_system/src/core/cpu.c -o main_system/build/cpu.o

gcc $CFLAGS -c main_system/src/gui/core.c -o main_system/build/core.o
gcc $CFLAGS -c main_system/src/gui/wm.c -o main_system/build/wm.o
gcc $CFLAGS -c main_system/src/gui/wget.c -o main_system/build/wget.o
gcc $CFLAGS -c main_system/src/gui/taskbar.c -o main_system/build/taskbar.o
gcc $CFLAGS -c main_system/src/gui/start_menu.c -o main_system/build/start_menu.o
gcc $CFLAGS -c main_system/src/gui/shutdown.c -o main_system/build/shutdown.o
gcc $CFLAGS -c main_system/src/gui/setup.c -o main_system/build/setup.o
gcc $CFLAGS -c main_system/src/gui/login.c -o main_system/build/login.o
gcc $CFLAGS -c main_system/src/gui/icon.c -o main_system/build/icon.o
gcc $CFLAGS -c main_system/src/gui/theme.c -o main_system/build/theme.o
gcc $CFLAGS -c main_system/src/gui/font.c -o main_system/build/font.o
gcc $CFLAGS -c main_system/src/gui/font_registry.c -o main_system/build/font_registry.o

gcc $CFLAGS -c main_system/src/lib/string.c -o main_system/build/string.o
gcc $CFLAGS -c main_system/src/lib/mini_printf.c -o main_system/build/mini_printf.o
gcc $CFLAGS -c main_system/src/lib/math.c -o main_system/build/math.o
gcc $CFLAGS -c main_system/src/lib/bmp.c -o main_system/build/bmp.o
gcc $CFLAGS -c main_system/src/lib/sha256.c -o main_system/build/sha256.o
gcc $CFLAGS -c main_system/src/lib/pbkdf2.c -o main_system/build/pbkdf2.o

gcc $CFLAGS -c main_system/src/fs/vfs.c -o main_system/build/vfs.o
gcc $CFLAGS -c main_system/src/fs/ext2.c -o main_system/build/ext2.o
gcc $CFLAGS -c main_system/src/fs/fat32.c -o main_system/build/fat32.o
gcc $CFLAGS -c main_system/src/fs/exfat.c -o main_system/build/exfat.o
gcc $CFLAGS -c main_system/src/fs/ntfs.c -o main_system/build/ntfs.o

gcc $CFLAGS -c main_system/src/loader/elf.c -o main_system/build/elf.o
gcc $CFLAGS -c main_system/src/loader/elf_drv_loader.c -o main_system/build/elf_drv_loader.o

echo "4/8 [Kernel] Linking..."
ld -m elf_i386 -T main_system/linker.ld -Map=main_system/kernel.map -o main_system/build/kernel.bin \
    main_system/build/boot.o \
    main_system/build/main.o \
    main_system/build/memory.o \
    main_system/build/multiboot.o \
    main_system/build/logo.o \
    main_system/build/mutex.o \
    main_system/build/semaphore.o \
    main_system/build/auth.o \
    main_system/build/lang.o \
    main_system/build/drivermgr.o \
    main_system/build/callout.o \
    main_system/build/timer_utils.o \
    main_system/build/syscall.o \
    main_system/build/task.o \
    main_system/build/session.o \
    main_system/build/clipboard.o \
    main_system/build/fs_opbuf.o \
    main_system/build/cpu_id.o \
    main_system/build/fs_watch.o \
    main_system/build/access.o \
    main_system/build/keymap.o \
    main_system/build/device.o \
    main_system/build/gdt.o \
    main_system/build/gdt_asm.o \
    main_system/build/idt.o \
    main_system/build/idt_asm.o \
    main_system/build/isr.o \
    main_system/build/isr_asm.o \
    main_system/build/irq_asm.o \
    main_system/build/prt.o \
    main_system/build/cpu.o \
    main_system/build/serial.o \
    main_system/build/vga.o \
    main_system/build/pic.o \
    main_system/build/timer.o \
    main_system/build/keyboard.o \
    main_system/build/vlog.o \
    main_system/build/mouse.o \
    main_system/build/vesa.o \
    main_system/build/ports.o \
    main_system/build/cursor.o \
    main_system/build/audio.o \
    main_system/build/event.o \
    main_system/build/core.o \
    main_system/build/wm.o \
    main_system/build/theme.o \
    main_system/build/wget.o \
    main_system/build/taskbar.o \
    main_system/build/start_menu.o \
    main_system/build/login.o \
    main_system/build/icon.o \
    main_system/build/cmos.o \
    main_system/build/scanner.o \
    main_system/build/power.o \
    main_system/build/shutdown.o \
    main_system/build/string.o \
    main_system/build/math.o \
    main_system/build/bmp.o \
    main_system/build/sha256.o \
    main_system/build/pbkdf2.o \
    main_system/build/pci.o \
    main_system/build/paging.o \
    main_system/build/mini_printf.o \
    main_system/build/notif.o \
    main_system/build/ata.o \
    main_system/build/ahci.o \
    main_system/build/acpi.o \
    main_system/build/disk.o \
    main_system/build/ext2.o \
    main_system/build/fat32.o \
    main_system/build/exfat.o \
    main_system/build/vfs.o \
    main_system/build/ntfs.o \
    main_system/build/setup.o \
    main_system/build/elf.o \
    main_system/build/elf_drv_loader.o \
    main_system/build/installer.o \
    main_system/build/installer_fs.o \
    main_system/build/font.o \
    main_system/build/font_registry.o \
    main_system/build/acpi_osl.o \
    main_system/build/usb_glue.o \
    main_system/build/usb.o \
    $ACPICA_OBJS \
    $USB_STACK_OBJS \
    -nostdlib

cp main_system/build/kernel.bin main_system/

echo "5/8 [SystemIMG] Creating limine.conf..."
cat > main_system/Limine/limine.conf << 'EOF'
timeout:0
default_entry:0
graphics:yes

/PozitronOS
    protocol:multiboot1
    kernel_path:boot(1):/kernel.bin
EOF

echo "6/8 [SystemIMG] Creating system.img with Limine (FAT32 + EXT2)..."

SYSTEM_IMG_SIZE=128
FAT32_SIZE_MB=64

dd if=/dev/zero of=main_system/system.img bs=1M count=$SYSTEM_IMG_SIZE status=progress

LOOP_DEV=$(sudo losetup --find --show --partscan main_system/system.img)

sudo parted -s "$LOOP_DEV" mklabel msdos
sudo parted -s "$LOOP_DEV" mkpart primary fat32 1MiB ${FAT32_SIZE_MB}MiB
sudo parted -s "$LOOP_DEV" set 1 boot on
sudo parted -s "$LOOP_DEV" mkpart primary ${FAT32_SIZE_MB}MiB 100%

sleep 2
sudo partprobe "$LOOP_DEV"
sleep 2

sudo mkfs.fat -F32 -s 1 -f 2 -S 512 -n "LIMINE" "${LOOP_DEV}p1"
sudo mkfs.ext2 -F -L "PozitronOS" "${LOOP_DEV}p2"

mkdir -p main_system/mnt_system
sudo mount "${LOOP_DEV}p1" main_system/mnt_system

sudo mkdir -p main_system/mnt_system/EFI/BOOT
sudo cp main_system/kernel.bin main_system/mnt_system/
sudo cp main_system/Limine/limine.conf main_system/mnt_system/
sudo cp main_system/Limine/limine-bios.sys main_system/mnt_system/

sudo mkdir -p main_system/mnt_system/limine
sudo cp main_system/Limine/limine.conf main_system/mnt_system/limine/
sudo mkdir -p main_system/mnt_system/boot
sudo cp main_system/Limine/limine.conf main_system/mnt_system/boot/
sudo mkdir -p main_system/mnt_system/boot/limine
sudo cp main_system/Limine/limine.conf main_system/mnt_system/boot/limine/
sudo cp main_system/Limine/limine.conf main_system/mnt_system/EFI/BOOT/

if [ -f "main_system/Limine/BOOTX64.EFI" ]; then
    sudo cp main_system/Limine/BOOTX64.EFI main_system/mnt_system/EFI/BOOT/
fi

sync
sleep 1
sudo umount main_system/mnt_system

sudo mount "${LOOP_DEV}p2" main_system/mnt_system

if [ -d "main_system/rootfs" ]; then
    sudo cp -r main_system/rootfs/. main_system/mnt_system/
fi

echo "  Fixing permissions on rootfs..."
sudo chown -R 0:0 main_system/mnt_system
sudo find main_system/mnt_system -type d -exec chmod 0755 {} \;
sudo find main_system/mnt_system -type f -exec chmod 0644 {} \;

sudo chmod 0600 main_system/mnt_system/etc/passwd 2>/dev/null || true

sync
sudo umount main_system/mnt_system

echo "  Installing Limine..."
sudo main_system/Limine/limine bios-install --force "$LOOP_DEV"

if [ $? -ne 0 ]; then
    echo "  ERROR: Limine installation failed!"
    sudo losetup -d "$LOOP_DEV"
    exit 1
fi

MBR_SIG=$(sudo dd if="$LOOP_DEV" bs=512 count=1 2>/dev/null | tail -c 2 | hexdump -C)
if echo "$MBR_SIG" | grep -q "55 aa"; then
    echo "  MBR signature OK"
else
    echo "  ERROR: MBR signature missing!"
    sudo losetup -d "$LOOP_DEV"
    exit 1
fi

sudo losetup -d "$LOOP_DEV"
rmdir main_system/mnt_system 2>/dev/null || true

echo "  System image created: main_system/system.img ($SYSTEM_IMG_SIZE MB)"

echo "Saving fresh system.img to saved_images/"
cp main_system/system.img saved_images/system.img

echo "7/8 [ISO] Preparing ISO directory..."
mkdir -p main_system/iso/boot/grub
cp main_system/build/kernel.bin main_system/iso/boot/
cp main_system/system.img main_system/iso/boot/
cp main_system/grub/grub.cfg main_system/iso/boot/grub/

echo "   [PIFS] packing installer_fs.img..."
tools/mkpifs/mkpifs.sh main_system/rootfs main_system/iso/boot/installer_fs.img

echo "8/8 [ISO] Creating ISO with GRUB..."
grub-mkrescue -o pozitron.iso main_system/iso/

echo "Cleaning up..."
rm -f main_system/system.img
rm -rf main_system/iso
rm -rf main_system/build
rm -f main_system/kernel.bin

echo "Build complete!"