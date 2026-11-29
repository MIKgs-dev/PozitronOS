#include "tendril/tendril.h"
#include "tendril/msc.h"
#include "tendril/hid.h"
#include "drivers/usb_pos.h"
#include "drivers/pci.h"
#include "drivers/disk.h"
#include "drivers/keyboard.h"
#include "drivers/mouse.h"
#include "drivers/serial.h"
#include "drivers/timer.h"
#include "drivers/vesa.h"
#include "kernel/memory.h"
#include "kernel/paging.h"
#include "lib/string.h"
#include "fs/vfs.h"
#include <stdio.h>

#define MAX_USB_HCS 16
#define MAX_USB_LUNS 16
#define MAX_USB_KBDS 8
#define MAX_USB_MICE 8

typedef struct usb_lun_entry {
    bool active;
    struct tendril_msc_lun *lun;
    int disk_index;
    disk_t *disk_ptr;
} usb_lun_entry_t;

typedef struct usb_hid_dev_entry {
    bool active;
    bool is_keyboard;
    bool is_mouse;
    struct tendril_hid *hid;
} usb_hid_dev_entry_t;

static usb_pos_hc_t g_hcs[MAX_USB_HCS];
static size_t g_hc_count = 0;

static usb_lun_entry_t g_luns[MAX_USB_LUNS];
static usb_hid_dev_entry_t g_hid_devs[MAX_USB_KBDS + MAX_USB_MICE];
static size_t g_usb_kbd_count = 0;
static size_t g_usb_mouse_count = 0;

static bool g_msc_registered = false;
static bool g_hid_registered = false;

static uint8_t hid_usage_to_scancode(uint16_t usage) {
    static const uint8_t table[128] = {
        [0x04] = 0x1E,
        [0x05] = 0x30,
        [0x06] = 0x2E,
        [0x07] = 0x20,
        [0x08] = 0x12,
        [0x09] = 0x21,
        [0x0A] = 0x22,
        [0x0B] = 0x23,
        [0x0C] = 0x17,
        [0x0D] = 0x24,
        [0x0E] = 0x25,
        [0x0F] = 0x26,
        [0x10] = 0x32,
        [0x11] = 0x31,
        [0x12] = 0x18,
        [0x13] = 0x19,
        [0x14] = 0x10,
        [0x15] = 0x13,
        [0x16] = 0x1F,
        [0x17] = 0x14,
        [0x18] = 0x16,
        [0x19] = 0x2F,
        [0x1A] = 0x11,
        [0x1B] = 0x2D,
        [0x1C] = 0x15,
        [0x1D] = 0x2C,
        [0x1E] = 0x02,
        [0x1F] = 0x03,
        [0x20] = 0x04,
        [0x21] = 0x05,
        [0x22] = 0x06,
        [0x23] = 0x07,
        [0x24] = 0x08,
        [0x25] = 0x09,
        [0x26] = 0x0A,
        [0x27] = 0x0B,
        [0x28] = 0x1C,
        [0x29] = 0x01,
        [0x2A] = 0x0E,
        [0x2B] = 0x0F,
        [0x2C] = 0x39,
        [0x2D] = 0x0C,
        [0x2E] = 0x0D,
        [0x2F] = 0x1A,
        [0x30] = 0x1B,
        [0x31] = 0x2B,
        [0x33] = 0x27,
        [0x34] = 0x28,
        [0x35] = 0x29,
        [0x36] = 0x33,
        [0x37] = 0x34,
        [0x38] = 0x35,
        [0x39] = 0x3A,
        [0x3A] = 0x3B,
        [0x3B] = 0x3C,
        [0x3C] = 0x3D,
        [0x3D] = 0x3E,
        [0x3E] = 0x3F,
        [0x3F] = 0x40,
        [0x40] = 0x41,
        [0x41] = 0x42,
        [0x42] = 0x43,
        [0x43] = 0x44,
        [0x44] = 0x57,
        [0x45] = 0x58,
        [0x47] = 0x46,
        [0x49] = 0x52,
        [0x4A] = 0x47,
        [0x4B] = 0x49,
        [0x4C] = 0x53,
        [0x4D] = 0x4F,
        [0x4E] = 0x51,
        [0x4F] = 0x4D,
        [0x50] = 0x4B,
        [0x51] = 0x50,
        [0x52] = 0x48,
        [0x53] = 0x45,
        [0x54] = 0x35,
        [0x55] = 0x37,
        [0x56] = 0x4A,
        [0x57] = 0x4E,
        [0x58] = 0x1C,
        [0x59] = 0x4F,
        [0x5A] = 0x50,
        [0x5B] = 0x51,
        [0x5C] = 0x4B,
        [0x5D] = 0x4C,
        [0x5E] = 0x4D,
        [0x5F] = 0x47,
        [0x60] = 0x48,
        [0x61] = 0x49,
        [0x62] = 0x52,
        [0x63] = 0x53,
    };

    if (usage < 128) {
        return table[usage];
    }

    switch (usage) {
        case 0xE0:
        case 0xE4: return 0x1D;
        case 0xE1: return 0x2A;
        case 0xE5: return 0x36;
        case 0xE2:
        case 0xE6: return 0x38;
        case 0xE3: return 0x5B;
        case 0xE7: return 0x5C;
        default:   return 0;
    }
}

static void hid_on_attach(struct tendril_hid *hid) {
    if (!hid) return;

    uint32_t kinds = tendril_hid_kinds(hid);
    usb_hid_dev_entry_t *slot = NULL;
    for (size_t i = 0; i < MAX_USB_KBDS + MAX_USB_MICE; i++) {
        if (!g_hid_devs[i].active) {
            slot = &g_hid_devs[i];
            break;
        }
    }
    if (!slot) return;

    memset(slot, 0, sizeof(*slot));
    slot->active = true;
    slot->hid = hid;
    slot->is_keyboard = (kinds & TENDRIL_HID_KEYBOARD) != 0;
    slot->is_mouse = (kinds & (TENDRIL_HID_MOUSE | TENDRIL_HID_ABSOLUTE)) != 0;

    if (slot->is_keyboard) {
        g_usb_kbd_count++;
        usb_keyboard_set_connected(1);
        uint8_t mods = keyboard_get_modifiers();
        uint8_t leds = 0;
        if (mods & 0x08) leds |= TENDRIL_HID_LED_CAPS_LOCK;
        if (mods & 0x10) leds |= TENDRIL_HID_LED_NUM_LOCK;
        if (mods & 0x20) leds |= TENDRIL_HID_LED_SCROLL_LOCK;
        tendril_hid_set_leds(hid, leds);
        serial_puts("[USB HID] Attached keyboard\n");
    }

    if (slot->is_mouse) {
        g_usb_mouse_count++;
        usb_mouse_set_connected(1);
        serial_puts("[USB HID] Attached pointer\n");
    }

    tendril_hid_set_user(hid, slot);
}

static void hid_on_detach(struct tendril_hid *hid) {
    if (!hid) return;
    usb_hid_dev_entry_t *slot = (usb_hid_dev_entry_t *)tendril_hid_user(hid);
    if (!slot || !slot->active) return;

    if (slot->is_keyboard) {
        if (g_usb_kbd_count > 0) g_usb_kbd_count--;
        if (g_usb_kbd_count == 0) usb_keyboard_set_connected(0);
        serial_puts("[USB HID] Detached keyboard\n");
    }
    if (slot->is_mouse) {
        if (g_usb_mouse_count > 0) g_usb_mouse_count--;
        if (g_usb_mouse_count == 0) usb_mouse_set_connected(0);
        serial_puts("[USB HID] Detached pointer\n");
    }

    slot->active = false;
    slot->hid = NULL;
}

static void hid_on_key(struct tendril_hid *hid, uint16_t key, bool pressed, uint8_t modifiers) {
    (void)hid;
    (void)modifiers;

    uint8_t sc = hid_usage_to_scancode(key);
    if (sc == 0) return;

    uint8_t out_sc = pressed ? sc : (uint8_t)(sc | 0x80);
    usb_keyboard_input_scancode(out_sc);
}

static void hid_on_pointer(struct tendril_hid *hid, const struct tendril_hid_pointer_event *ev) {
    (void)hid;
    if (!ev) return;

    uint8_t btns = (uint8_t)(ev->buttons & 0x07);
    if (ev->absolute && ev->x_max > ev->x_min && ev->y_max > ev->y_min) {
        uint32_t w = vesa_get_width();
        uint32_t h = vesa_get_height();
        if (w == 0) w = 640;
        if (h == 0) h = 480;

        int32_t target_x = (int32_t)(((int64_t)(ev->x - ev->x_min) * (int64_t)(w - 1)) /
                                    (int64_t)(ev->x_max - ev->x_min));
        int32_t target_y = (int32_t)(((int64_t)(ev->y - ev->y_min) * (int64_t)(h - 1)) /
                                    (int64_t)(ev->y_max - ev->y_min));

        mouse_state_t cur = mouse_get_state();
        usb_mouse_input_report(target_x - cur.x, target_y - cur.y, btns);
        return;
    }

    usb_mouse_input_report(ev->dx, ev->dy, btns);
}

static const struct tendril_hid_callbacks g_hid_callbacks = {
    .attach = hid_on_attach,
    .detach = hid_on_detach,
    .report = NULL,
    .key = hid_on_key,
    .pointer = hid_on_pointer,
};

static void make_usb_name(char *buf, size_t buf_size, unsigned int slot) {
    if (!buf || buf_size < 5) return;
    buf[0] = 'u';
    buf[1] = 's';
    buf[2] = 'b';
    size_t pos = 3;
    if (slot == 0) {
        buf[pos++] = '0';
    } else {
        char tmp[16];
        int n = 0;
        while (slot > 0 && n < 15) {
            tmp[n++] = (char)('0' + (slot % 10));
            slot /= 10;
        }
        while (n > 0 && pos + 1 < buf_size) {
            buf[pos++] = tmp[--n];
        }
    }
    buf[pos] = '\0';
}

static int usb_disk_read(disk_t *d, uint64_t lba, uint32_t count, void *buf) {
    if (!d || !buf || count == 0) return -1;

    struct tendril_msc_lun *lun = (struct tendril_msc_lun *)d->private_data;
    if (!lun) return -1;

    if (!tendril_msc_present(lun)) {
        serial_puts("[USB MSC] read: medium not present\n");
        return -1;
    }

    int rc = tendril_msc_read(lun, lba, (size_t)count, buf);
    if (rc != TENDRIL_OK) {
        serial_puts("[USB MSC] read failed lba=");
        serial_puts_num((uint32_t)lba);
        serial_puts(" count=");
        serial_puts_num(count);
        serial_puts(" rc=");
        serial_puts_num((uint32_t)rc);
        serial_puts("\n");
        return -1;
    }
    return 0;
}

static int usb_disk_write(disk_t *d, uint64_t lba, uint32_t count, void *buf) {
    if (!d || !buf || count == 0) return -1;

    struct tendril_msc_lun *lun = (struct tendril_msc_lun *)d->private_data;
    if (!lun) return -1;

    if (!tendril_msc_present(lun)) {
        serial_puts("[USB MSC] write: medium not present\n");
        return -1;
    }

    if (tendril_msc_write_protected(lun)) {
        serial_puts("[USB MSC] write: medium is write-protected\n");
        return -1;
    }

    int rc = tendril_msc_write(lun, lba, (size_t)count, buf);
    if (rc != TENDRIL_OK) {
        serial_puts("[USB MSC] write failed lba=");
        serial_puts_num((uint32_t)lba);
        serial_puts(" count=");
        serial_puts_num(count);
        serial_puts(" rc=");
        serial_puts_num((uint32_t)rc);
        serial_puts("\n");
        return -1;
    }

    return 0;
}

static int usb_disk_flush(disk_t *d) {
    if (!d) return -1;

    struct tendril_msc_lun *lun = (struct tendril_msc_lun *)d->private_data;
    if (!lun) return -1;

    if (!tendril_msc_present(lun)) {
        return 0;
    }

    int rc = tendril_msc_flush(lun);
    if (rc != TENDRIL_OK) {
        serial_puts("[USB MSC] flush failed rc=");
        serial_puts_num((uint32_t)rc);
        serial_puts("\n");
        return -1;
    }

    return 0;
}

static void mount_usb_lun(size_t slot) {
    if (slot >= MAX_USB_LUNS) return;
    usb_lun_entry_t *entry = &g_luns[slot];
    if (!entry->active || !entry->lun || entry->disk_index < 0) return;

    if (vfs_mount_disk_volumes(entry->disk_index, "/mnt") != 0) {
        char dev_name[32];
        make_usb_name(dev_name, sizeof(dev_name), (unsigned int)slot);

        char mountpoint[64];
        snprintf(mountpoint, sizeof(mountpoint), "/mnt/%s", dev_name);

        if (vfs_mount_auto_disk(entry->disk_index, mountpoint) != 0) {
            serial_puts("[USB MSC] No supported FS mounted on ");
            serial_puts(mountpoint);
            serial_puts("\n");
        }
    }
}

static void unmount_usb_lun(usb_lun_entry_t *entry) {
    if (!entry || !entry->active) return;

    int removed_idx = entry->disk_index;
    if (removed_idx >= 0) {
        disk_unregister_device(removed_idx);
        for (size_t i = 0; i < MAX_USB_LUNS; i++) {
            if (g_luns[i].active && g_luns[i].disk_index > removed_idx) {
                g_luns[i].disk_index--;
            }
            if (g_luns[i].active && g_luns[i].disk_index >= 0) {
                g_luns[i].disk_ptr = disk_get(g_luns[i].disk_index);
            }
        }
    }

    entry->active = false;
    entry->lun = NULL;
    entry->disk_ptr = NULL;
    entry->disk_index = -1;
}

static void msc_on_attach(struct tendril_msc_lun *lun) {
    if (!lun) return;

    serial_puts("[USB MSC] Attached LUN ");
    serial_puts_num(tendril_msc_lun_number(lun));
    serial_puts(" blocks=");
    serial_puts_num((uint32_t)tendril_msc_blocks(lun));
    serial_puts(" blk_size=");
    serial_puts_num((uint32_t)tendril_msc_block_size(lun));
    serial_puts("\n");

    if (!tendril_msc_present(lun)) {
        serial_puts("[USB MSC] Medium not present\n");
        return;
    }

    size_t slot = MAX_USB_LUNS;
    for (size_t i = 0; i < MAX_USB_LUNS; i++) {
        if (!g_luns[i].active) {
            slot = i;
            break;
        }
    }
    if (slot == MAX_USB_LUNS) {
        serial_puts("[USB MSC] No free LUN slots\n");
        return;
    }

    disk_t d;
    memset(&d, 0, sizeof(d));
    d.type = DISK_TYPE_USB;
    d.sectors = tendril_msc_blocks(lun);
    d.sector_size = (uint32_t)tendril_msc_block_size(lun);
    if (d.sector_size == 0) d.sector_size = 512;
    make_usb_name(d.model, sizeof(d.model), (unsigned int)slot);
    d.read = usb_disk_read;
    d.write = usb_disk_write;
    d.flush = usb_disk_flush;
    d.private_data = lun;
    d.private_id = (int)slot;

    int idx = disk_register_device(&d);
    if (idx < 0) {
        serial_puts("[USB MSC] disk_register_device failed\n");
        return;
    }

    g_luns[slot].active = true;
    g_luns[slot].lun = lun;
    g_luns[slot].disk_index = idx;
    g_luns[slot].disk_ptr = disk_get(idx);
    tendril_msc_set_user(lun, &g_luns[slot]);

    mount_usb_lun(slot);
}

static void msc_on_detach(struct tendril_msc_lun *lun) {
    if (!lun) return;
    usb_lun_entry_t *entry = (usb_lun_entry_t *)tendril_msc_user(lun);
    if (entry && entry->active) {
        serial_puts("[USB MSC] Detached LUN\n");
        unmount_usb_lun(entry);
    }
}

static void msc_on_medium_changed(struct tendril_msc_lun *lun) {
    if (!lun) return;
    usb_lun_entry_t *entry = (usb_lun_entry_t *)tendril_msc_user(lun);
    bool present = tendril_msc_present(lun);

    serial_puts("[USB MSC] Medium changed\n");

    if (entry && entry->active) {
        unmount_usb_lun(entry);
    }

    if (present) {
        msc_on_attach(lun);
    }
}

static const struct tendril_msc_callbacks g_msc_callbacks = {
    .attach = msc_on_attach,
    .detach = msc_on_detach,
    .medium_changed = msc_on_medium_changed,
};

static void enable_pci_hc(uint8_t bus, uint8_t dev, uint8_t func) {
    uint16_t cmd = pci_read16(bus, dev, func, 0x04);
    cmd |= (1 << 0) | (1 << 1) | (1 << 2);
    pci_write16(bus, dev, func, 0x04, cmd);
}

static void map_mmio_region(uint32_t phys_base, uint32_t size) {
    if (!current_directory || size == 0) return;
    uint32_t start = phys_base & ~(PAGE_SIZE - 1);
    uint32_t end = (phys_base + size + PAGE_SIZE - 1) & ~(PAGE_SIZE - 1);
    uint32_t flags = PAGE_PRESENT | PAGE_WRITABLE | PAGE_CACHE_DISABLE;

    for (uint32_t addr = start; addr < end; addr += PAGE_SIZE) {
        paging_map_page(current_directory, addr, addr, flags);
    }
}

static void try_add_hc(uint8_t bus, uint8_t dev, uint8_t func, int hc_type) {
    if (g_hc_count >= MAX_USB_HCS) return;

    uint16_t vendor = pci_read16(bus, dev, func, 0x00);
    uint16_t device = pci_read16(bus, dev, func, 0x02);
    uint8_t irq = pci_read8(bus, dev, func, 0x3C);

    usb_pos_hc_t *ctx = &g_hcs[g_hc_count];
    memset(ctx, 0, sizeof(*ctx));
    ctx->bus = bus;
    ctx->dev = dev;
    ctx->func = func;
    ctx->irq = irq;

    enable_pci_hc(bus, dev, func);

    if (hc_type == TENDRIL_HC_UHCI) {
        uint32_t bar4 = pci_read32(bus, dev, func, 0x20);
        if ((bar4 & 0x1) == 0) {
            return;
        }
        ctx->is_io = true;
        ctx->bar_base = bar4 & ~0x3U;
        ctx->bar_size = 0x20;
    } else {
        uint32_t bar0_lo = pci_read32(bus, dev, func, 0x10);
        uint32_t bar0_hi = 0;
        uint8_t mem_type = (bar0_lo >> 1) & 0x3;
        if (mem_type == 0x2) {
            bar0_hi = pci_read32(bus, dev, func, 0x14);
        }
        uint64_t phys_bar = ((uint64_t)bar0_hi << 32) | (uint64_t)(bar0_lo & ~0xFU);
        if (phys_bar == 0 || phys_bar > 0xFFFFFFFFULL) {
            return;
        }

        ctx->is_io = false;
        ctx->bar_size = (hc_type == TENDRIL_HC_XHCI) ? 0x100000 : 0x1000;
        map_mmio_region((uint32_t)phys_bar, ctx->bar_size);
        ctx->bar_base = (uint32_t)phys_bar;
    }

    struct tendril_hc_config cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.type = hc_type;
    cfg.ctx = ctx;
    cfg.pci = true;
    cfg.irq = false;
    cfg.quirks = tendril_pci_hc_quirks(hc_type, vendor, device);

    int rc = tendril_hc_add(&cfg, &ctx->hc);
    if (rc != TENDRIL_OK) {
        serial_puts("[USB] tendril_hc_add failed for type=");
        serial_puts_num((uint32_t)hc_type);
        serial_puts(" rc=");
        serial_puts_num((uint32_t)rc);
        serial_puts("\n");
        return;
    }

    serial_puts("[USB] Added HC type=");
    serial_puts(tendril_hc_type_str(hc_type));
    serial_puts(" at PCI ");
    serial_puts_num_hex(bus);
    serial_puts(":");
    serial_puts_num_hex(dev);
    serial_puts(".");
    serial_puts_num_hex(func);
    serial_puts("\n");

    g_hc_count++;
}

void usb_init(void) {
    if (!g_msc_registered) {
        tendril_msc_register(&g_msc_callbacks);
        g_msc_registered = true;
    }
    if (!g_hid_registered) {
        tendril_hid_register(&g_hid_callbacks, TENDRIL_HID_BOOT_PROTOCOL);
        g_hid_registered = true;
    }

    for (uint16_t bus = 0; bus < 256; bus++) {
        for (uint8_t dev = 0; dev < 32; dev++) {
            uint16_t vendor = pci_read16((uint8_t)bus, dev, 0, 0x00);
            if (vendor == 0xFFFF) continue;

            uint8_t header = pci_read8((uint8_t)bus, dev, 0, 0x0E);
            uint8_t max_func = (header & 0x80) ? 8 : 1;

            for (uint8_t func = 0; func < max_func; func++) {
                vendor = pci_read16((uint8_t)bus, dev, func, 0x00);
                if (vendor == 0xFFFF) continue;

                uint8_t prog_if = pci_read8((uint8_t)bus, dev, func, 0x09);
                uint8_t subclass = pci_read8((uint8_t)bus, dev, func, 0x0A);
                uint8_t cls = pci_read8((uint8_t)bus, dev, func, 0x0B);
                uint32_t class_code = ((uint32_t)cls << 16) | ((uint32_t)subclass << 8) | prog_if;

                int hc_type = -1;
                if (tendril_pci_hc_type(class_code, &hc_type)) {
                    try_add_hc((uint8_t)bus, dev, func, hc_type);
                }
            }
        }
    }

    uint64_t deadline = timer_get_ns() + 4000000000ULL;
    while (timer_get_ns() < deadline) {
        bool all_ready = true;
        for (size_t i = 0; i < g_hc_count; i++) {
            if (g_hcs[i].hc) {
                tendril_hc_poll(g_hcs[i].hc);
                if (!tendril_hc_ready(g_hcs[i].hc)) {
                    all_ready = false;
                }
            }
        }
        if (all_ready && g_hc_count > 0) {
            break;
        }
        timer_sleep_ms(1);
    }
}

void usb_poll(void) {
    for (size_t i = 0; i < g_hc_count; i++) {
        if (g_hcs[i].hc) {
            tendril_hc_poll(g_hcs[i].hc);
        }
    }
}