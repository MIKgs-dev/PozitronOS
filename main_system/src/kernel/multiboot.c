#include "kernel/multiboot.h"
#include "drivers/serial.h"
#include "drivers/vesa.h"
#include <stddef.h>

#define MB_MEMORY_TYPE_ACPI_RECLAIMABLE 3

typedef struct {
    uint32_t size;
    uint32_t base_addr_low;
    uint32_t base_addr_high;
    uint32_t length_low;
    uint32_t length_high;
    uint32_t type;
} __attribute__((packed)) mb_mmap_entry_t;

typedef struct {
    uint32_t mod_start;
    uint32_t mod_end;
    uint32_t string;
    uint32_t reserved;
} __attribute__((packed)) mb_module_t;

extern uint32_t acpi_tables_phys_addr;
extern uint32_t acpi_tables_size;

static int mb_str_ends_with(const char* s, const char* suffix) {
    if (!s || !suffix) return 0;
    uint32_t sl = 0, sf = 0;
    while (s[sl]) sl++;
    while (suffix[sf]) sf++;
    if (sf == 0 || sf > sl) return 0;
    for (uint32_t i = 0; i < sf; i++) {
        if (s[sl - sf + i] != suffix[i]) return 0;
    }
    return 1;
}

static int mb_str_contains(const char* s, const char* needle) {
    if (!s || !needle || !needle[0]) return 0;
    for (uint32_t i = 0; s[i]; i++) {
        uint32_t j = 0;
        while (s[i + j] && needle[j] && s[i + j] == needle[j]) j++;
        if (!needle[j]) return 1;
    }
    return 0;
}

void multiboot_extract_acpi_layout(multiboot_info_t* mb_info) {
    if (!mb_info || !(mb_info->flags & (1 << 5))) {
        serial_puts("[ACPI] No memory map flags from bootloader!\n");
        return;
    }

    uint32_t mmap_addr = mb_info->mmap_addr;
    uint32_t mmap_length = mb_info->mmap_length;
    uint32_t processed = 0;

    while (processed < mmap_length) {
        mb_mmap_entry_t* entry = (mb_mmap_entry_t*)(uintptr_t)(mmap_addr + processed);
        
        if (entry->type == MB_MEMORY_TYPE_ACPI_RECLAIMABLE) {
            acpi_tables_phys_addr = entry->base_addr_low;
            acpi_tables_size = entry->length_low;

            serial_puts("[ACPI] ACPI region found\n");
            serial_puts("          Phys Base: 0x");
            serial_puts_num_hex(acpi_tables_phys_addr);
            serial_puts(", Size: ");
            serial_puts_num(acpi_tables_size / 1024);
            serial_puts(" KB\n");
            return;
        }

        processed += entry->size + 4;
    }

    serial_puts("[ACPI] WARNING: ACPI Reclaimable region not found in memory map!\n");
}

int multiboot_check(uint32_t magic) {
    if (magic == MULTIBOOT_BOOTLOADER_MAGIC) {
        serial_puts("[MB] Multiboot 1 detected\n");
        return 1;
    }
    if (magic == MULTIBOOT2_BOOTLOADER_MAGIC) {
        serial_puts("[MB] Multiboot 2 detected\n");
        return 2;
    }
    
    serial_puts("[MB] ERROR: Invalid multiboot magic: 0x");
    serial_puts_num_hex(magic);
    serial_puts("\n");
    return 0;
}

void* multiboot_get_framebuffer(multiboot_info_t* mb_info) {
    if (!mb_info) return NULL;
    
    if (!(mb_info->flags & (1 << 12))) {
        serial_puts("[MB] No framebuffer info from GRUB\n");
        return NULL;
    }
    
    serial_puts("[MB] Framebuffer from GRUB:\n");
    serial_puts("  Addr: 0x");
    serial_puts_num_hex((uint32_t)mb_info->framebuffer_addr);
    serial_puts("\n");
    serial_puts("  Size: ");
    serial_puts_num(mb_info->framebuffer_width);
    serial_puts("x");
    serial_puts_num(mb_info->framebuffer_height);
    serial_puts("x");
    serial_puts_num(mb_info->framebuffer_bpp);
    serial_puts("\n");
    serial_puts("  Pitch: ");
    serial_puts_num(mb_info->framebuffer_pitch);
    serial_puts("\n");
    
    return (void*)(uintptr_t)mb_info->framebuffer_addr;
}

void multiboot_get_resolution(multiboot_info_t* mb_info, uint32_t* width, uint32_t* height, uint32_t* bpp) {
    if (!mb_info || !(mb_info->flags & (1 << 12))) {
        if (width) *width = 1024;
        if (height) *height = 768;
        if (bpp) *bpp = 32;
        return;
    }
    
    if (width) *width = mb_info->framebuffer_width;
    if (height) *height = mb_info->framebuffer_height;
    if (bpp) *bpp = mb_info->framebuffer_bpp;
}

void multiboot_dump_info(multiboot_info_t* mb_info) {
    if (!mb_info) {
        serial_puts("[MB] No multiboot info\n");
        return;
    }
    
    serial_puts("\n=== MULTIBOOT INFORMATION ===\n");
    serial_puts("Flags: 0x");
    serial_puts_num_hex(mb_info->flags);
    serial_puts("\n");
    
    if (mb_info->flags & (1 << 0)) {
        serial_puts("Memory: ");
        serial_puts_num(mb_info->mem_lower);
        serial_puts("KB lower, ");
        serial_puts_num(mb_info->mem_upper);
        serial_puts("KB upper\n");
    }
    
    if (mb_info->flags & (1 << 1)) {
        serial_puts("Boot device: 0x");
        serial_puts_num_hex(mb_info->boot_device);
        serial_puts("\n");
    }
    
    if (mb_info->flags & (1 << 2)) {
        serial_puts("Command line: ");
        if (mb_info->cmdline) {
            serial_puts((char*)(uintptr_t)mb_info->cmdline);
        }
        serial_puts("\n");
    }
    
    if (mb_info->flags & (1 << 3)) {
        serial_puts("Modules: ");
        serial_puts_num(mb_info->mods_count);
        serial_puts(" at 0x");
        serial_puts_num_hex(mb_info->mods_addr);
        serial_puts("\n");
    }
    
    if (mb_info->flags & (1 << 4)) {
        serial_puts("ELF symbols\n");
    }
    
    if (mb_info->flags & (1 << 5)) {
        serial_puts("Memory map: ");
        serial_puts_num(mb_info->mmap_length);
        serial_puts(" bytes at 0x");
        serial_puts_num_hex(mb_info->mmap_addr);
        serial_puts("\n");
    }
    
    if (mb_info->flags & (1 << 6)) {
        serial_puts("Drives info\n");
    }
    
    if (mb_info->flags & (1 << 7)) {
        serial_puts("Config table\n");
    }
    
    if (mb_info->flags & (1 << 8)) {
        serial_puts("Boot loader name: ");
        if (mb_info->boot_loader_name) {
            serial_puts((char*)(uintptr_t)mb_info->boot_loader_name);
        }
        serial_puts("\n");
    }
    
    if (mb_info->flags & (1 << 9)) {
        serial_puts("APM table\n");
    }
    
    if (mb_info->flags & (1 << 10)) {
        serial_puts("VBE info\n");
    }
    
    if (mb_info->flags & (1 << 11)) {
        serial_puts("Framebuffer info (legacy)\n");
    }
    
    if (mb_info->flags & (1 << 12)) {
        serial_puts("Framebuffer info:\n");
        serial_puts("  Addr: 0x");
        serial_puts_num_hex((uint32_t)mb_info->framebuffer_addr);
        serial_puts("\n");
        serial_puts("  Size: ");
        serial_puts_num(mb_info->framebuffer_width);
        serial_puts("x");
        serial_puts_num(mb_info->framebuffer_height);
        serial_puts("\n");
        serial_puts("  BPP: ");
        serial_puts_num(mb_info->framebuffer_bpp);
        serial_puts("\n");
        serial_puts("  Pitch: ");
        serial_puts_num(mb_info->framebuffer_pitch);
        serial_puts("\n");
    }
    
    serial_puts("================================\n\n");
}

int multiboot_get_module(multiboot_info_t* mb_info, uint32_t index,
                         uint32_t* out_start, uint32_t* out_end) {
    if (!mb_info) return -1;
    if (!(mb_info->flags & (1u << 3))) return -2;
    if (index >= mb_info->mods_count) return -3;

    mb_module_t* mods = (mb_module_t*)(uintptr_t)mb_info->mods_addr;
    if (!mods) return -4;

    if (out_start) *out_start = mods[index].mod_start;
    if (out_end)   *out_end   = mods[index].mod_end;
    return 0;
}

int multiboot_detect_installer_mode(multiboot_info_t* mb_info) {
    if (!mb_info) return 0;

    if ((mb_info->flags & (1u << 2)) && mb_info->cmdline) {
        const char* cmd = (const char*)(uintptr_t)mb_info->cmdline;
        if (mb_str_contains(cmd, "installer")) {
            serial_puts("[MB] Installer mode detected via cmdline\n");
            return 1;
        }
    }

    if ((mb_info->flags & (1u << 3)) && mb_info->mods_count > 0) {
        mb_module_t* mods = (mb_module_t*)(uintptr_t)mb_info->mods_addr;
        if (mods) {
            for (uint32_t i = 0; i < mb_info->mods_count; i++) {
                const char* name = (const char*)(uintptr_t)mods[i].string;
                if (name && mb_str_ends_with(name, "system.img")) {
                    serial_puts("[MB] Installer mode detected via system.img module\n");
                    return 1;
                }
            }
        }
    }

    return 0;
}