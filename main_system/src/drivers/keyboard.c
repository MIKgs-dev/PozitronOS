#include "drivers/keyboard.h"
#include "drivers/mouse.h"
#include "drivers/ports.h"
#include "drivers/vga.h"
#include "drivers/pic.h"
#include "drivers/serial.h"
#include "core/event.h"
#include "kernel/task.h"
#include "kernel/keymap.h"
#include "gui/gui.h"
#include "drivers/timer.h"
#include <stddef.h>
#include <stdint.h>

static keyboard_state_t kbd_state = {0};
static uint8_t keyboard_ready = 0;
static uint8_t ps2_kbd_present = 1;
static uint8_t usb_kbd_present = 0;
static uint32_t last_ps2_reinit_ms = 0;
static uint32_t last_leds_update_ms = 0;

#define KEYBOARD_QUEUE_SIZE 64
static keyboard_event_t keyboard_queue[KEYBOARD_QUEUE_SIZE];
static uint32_t keyboard_queue_head = 0;
static uint32_t keyboard_queue_tail = 0;
static uint32_t keyboard_queue_count = 0;

static uint8_t kbd_extended = 0;
static uint8_t layout_switch_pending = 0;
static volatile uint8_t layout_overlay_active = 0;
static volatile int overlay_target_idx = -1;
static volatile uint32_t layout_overlay_timestamp_ms = 0;

static volatile uint8_t pending_layout_toggle = 0;
static volatile uint8_t pending_leds_update = 0;
static volatile uint8_t pending_layout_commit = 0;
static volatile uint8_t pending_start_menu = 0;
static volatile uint8_t pending_ps2_reinit = 0;
static volatile uint8_t expecting_ps2_ack = 0;

static uint32_t irq_save(void) {
    uint32_t flags = 0;
    asm volatile("pushfl; popl %0; cli" : "=r"(flags) :: "memory");
    return flags;
}

static void irq_restore(uint32_t flags) {
    asm volatile("pushl %0; popfl" :: "r"(flags) : "memory", "cc");
}

void keyboard_queue_push(uint8_t scancode, uint32_t codepoint, uint8_t modifiers) {
    uint32_t flags = irq_save();
    if (keyboard_queue_count >= KEYBOARD_QUEUE_SIZE) {
        keyboard_queue_head = (keyboard_queue_head + 1) % KEYBOARD_QUEUE_SIZE;
        keyboard_queue_count--;
    }
    keyboard_queue[keyboard_queue_tail].scancode = scancode;
    keyboard_queue[keyboard_queue_tail].codepoint = codepoint;
    keyboard_queue[keyboard_queue_tail].modifiers = modifiers;
    keyboard_queue_tail = (keyboard_queue_tail + 1) % KEYBOARD_QUEUE_SIZE;
    keyboard_queue_count++;
    irq_restore(flags);
}

int keyboard_queue_pop(keyboard_event_t* event) {
    if (!event) return 0;
    uint32_t flags = irq_save();
    if (keyboard_queue_count == 0) {
        irq_restore(flags);
        return 0;
    }
    *event = keyboard_queue[keyboard_queue_head];
    keyboard_queue_head = (keyboard_queue_head + 1) % KEYBOARD_QUEUE_SIZE;
    keyboard_queue_count--;
    irq_restore(flags);
    return 1;
}

int keyboard_queue_available(void) {
    uint32_t flags = irq_save();
    int cnt = (int)keyboard_queue_count;
    irq_restore(flags);
    return cnt;
}

void keyboard_queue_clear(void) {
    uint32_t flags = irq_save();
    keyboard_queue_head = 0;
    keyboard_queue_tail = 0;
    keyboard_queue_count = 0;
    irq_restore(flags);
}

#define SCAN_ESC        0x01
#define SCAN_BACKSPACE  0x0E
#define SCAN_TAB        0x0F
#define SCAN_ENTER      0x1C
#define SCAN_LCTRL      0x1D
#define SCAN_LSHIFT     0x2A
#define SCAN_RSHIFT     0x36
#define SCAN_LALT       0x38
#define SCAN_CAPSLOCK   0x3A
#define SCAN_SPACE      0x39
#define SCAN_NUMLOCK    0x45
#define SCAN_SCROLLLOCK 0x46
#define SCAN_LWIN       0x5B
#define SCAN_RWIN       0x5C

static void keyboard_wait_write(void) {
    uint32_t timeout = 100000;
    while (--timeout) {
        if (!(inb(KEYBOARD_STATUS_PORT) & 0x02)) return;
        asm volatile("pause");
    }
}

static uint8_t keyboard_wait_read_timeout(uint32_t ms) {
    if (ms == 0) ms = 1;
    uint32_t start = timer_get_ticks();
    uint32_t timeout_ticks = (ms + 9) / 10;
    if (timeout_ticks == 0) timeout_ticks = 1;

    while ((timer_get_ticks() - start) <= timeout_ticks) {
        uint8_t st = inb(KEYBOARD_STATUS_PORT);
        if (st & 0x01) return inb(KEYBOARD_DATA_PORT);
        asm volatile("pause");
    }
    return 0;
}

static void keyboard_drain_output(void) {
    for (int i = 0; i < 32; i++) {
        uint8_t st = inb(KEYBOARD_STATUS_PORT);
        if (!(st & 0x01)) break;
        inb(KEYBOARD_DATA_PORT);
    }
}

static void keyboard_update_leds(void) {
    if (!ps2_kbd_present) return;

    uint32_t now = timer_get_ticks_ms();
    if ((now - last_leds_update_ms) < 40) {
        pending_leds_update = 1;
        return;
    }
    last_leds_update_ms = now;

    uint8_t led_byte = 0;
    uint32_t flags = irq_save();
    if (kbd_state.scrolllock) led_byte |= 1;
    if (kbd_state.numlock)     led_byte |= 2;
    if (kbd_state.caps)        led_byte |= 4;
    expecting_ps2_ack = 1;
    irq_restore(flags);

    keyboard_wait_write();
    outb(KEYBOARD_DATA_PORT, 0xED);
    keyboard_wait_read_timeout(15);

    keyboard_wait_write();
    outb(KEYBOARD_DATA_PORT, led_byte);
    keyboard_wait_read_timeout(15);

    flags = irq_save();
    expecting_ps2_ack = 0;
    irq_restore(flags);
}

static void keyboard_reinit_ps2_device(void) {
    uint32_t now = timer_get_ticks_ms();
    if ((now - last_ps2_reinit_ms) < 250) return;
    last_ps2_reinit_ms = now;

    uint32_t flags = irq_save();
    kbd_extended = 0;
    ps2_kbd_present = 1;
    expecting_ps2_ack = 1;
    irq_restore(flags);

    keyboard_wait_write();
    outb(KEYBOARD_STATUS_PORT, 0xAE);

    keyboard_wait_write();
    outb(KEYBOARD_DATA_PORT, 0xF4);
    keyboard_wait_read_timeout(20);

    flags = irq_save();
    expecting_ps2_ack = 0;
    irq_restore(flags);

    keyboard_update_leds();
}

static uint8_t scancode_is_printable(uint8_t key) {
    if (key >= 0x47 && key <= 0x53) {
        if (key == 0x4A || key == 0x4E) return 1;
        return kbd_state.numlock ? 1 : 0;
    }
    if (key >= 0x3B && key <= 0x44) return 0;
    if (key == SCAN_ESC) return 0;
    if (key == SCAN_BACKSPACE) return 0;
    if (key == SCAN_ENTER) return 0;
    if (key == SCAN_TAB) return 0;
    if (key == SCAN_LCTRL || key == SCAN_LALT) return 0;
    if (key == SCAN_LSHIFT || key == SCAN_RSHIFT) return 0;
    if (key == SCAN_CAPSLOCK || key == SCAN_NUMLOCK) return 0;
    if (key == SCAN_SCROLLLOCK) return 0;
    if (key == SCAN_LWIN || key == SCAN_RWIN) return 0;
    if (key >= 0x54) return 0;
    return 1;
}

static uint32_t kbd_toggle_case(uint32_t cp) {
    if (cp >= 0x41 && cp <= 0x5A) return cp + 0x20;
    if (cp >= 0x61 && cp <= 0x7A) return cp - 0x20;
    if (cp >= 0x410 && cp <= 0x42F) return cp + 0x20;
    if (cp >= 0x430 && cp <= 0x44F) return cp - 0x20;
    if (cp == 0x401) return 0x451;
    if (cp == 0x451) return 0x401;
    if (cp >= 0x391 && cp <= 0x3A9) return cp + 0x20;
    if (cp >= 0x3B1 && cp <= 0x3C9) return cp - 0x20;
    return cp;
}

static void post_layout_change(int shown) {
    event_t ev;
    ev.type = EVENT_LAYOUT_CHANGE;
    ev.timestamp = 0;
    ev.data1 = (uint32_t)shown;
    ev.data2 = 0;
    ev.layout.from_code[0] = '\0';
    ev.layout.to_code[0] = '\0';
    event_post(ev);
}

int keyboard_overlay_active(void) {
    uint32_t flags = irq_save();
    int active = (int)layout_overlay_active;
    irq_restore(flags);
    return active;
}

int keyboard_overlay_selected_index(void) {
    uint32_t flags = irq_save();
    int idx = layout_overlay_active ? overlay_target_idx : -1;
    irq_restore(flags);
    return idx;
}

int keyboard_overlay_list(char out[][KEYMAP_CODE_LEN], int max) {
    if (!out || max <= 0) return 0;
    keymap_info_t list[KEYMAP_MAX_ACTIVE];
    int n = keymap_get_cached(list, KEYMAP_MAX_ACTIVE);
    for (int i = 0; i < n && i < max; i++) {
        int k = 0;
        while (list[i].code[k] && k < KEYMAP_CODE_LEN - 1) { out[i][k] = list[i].code[k]; k++; }
        out[i][k] = '\0';
    }
    return n;
}

static void keyboard_commit_overlay(void) {
    keymap_info_t list[KEYMAP_MAX_ACTIVE];
    int n = keymap_get_cached(list, KEYMAP_MAX_ACTIVE);

    uint32_t flags = irq_save();
    int target = overlay_target_idx;
    overlay_target_idx = -1;
    layout_overlay_active = 0;
    layout_overlay_timestamp_ms = 0;
    kbd_state.super = 0;
    pending_start_menu = 0;
    pending_layout_commit = 0;
    irq_restore(flags);

    if (target >= 0 && target < n) {
        const char* chosen = list[target].code;
        if (chosen && chosen[0]) {
            int rc = keymap_load(chosen);
            serial_puts("[KBD] commit layout: ");
            serial_puts(chosen);
            serial_puts(rc == 0 ? " (OK)\n" : " (FAIL)\n");
        }
    }

    post_layout_change(0);
}

static void step_overlay_selection_in_memory(void) {
    keymap_info_t list[KEYMAP_MAX_ACTIVE];
    int n = keymap_get_cached(list, KEYMAP_MAX_ACTIVE);
    if (n < 2) return;

    uint32_t now = timer_get_ticks_ms();
    uint32_t flags = irq_save();
    int idx = overlay_target_idx;
    if (idx < 0 || idx >= n) {
        const char* cur = keymap_get_active_code();
        idx = 0;
        for (int i = 0; i < n; i++) {
            int same = 1;
            for (int j = 0; list[i].code[j] || cur[j]; j++) {
                if (list[i].code[j] != cur[j]) { same = 0; break; }
            }
            if (same) { idx = i; break; }
        }
    }

    idx = (idx + 1) % n;
    overlay_target_idx = idx;
    layout_overlay_active = 1;
    layout_overlay_timestamp_ms = now;
    uint8_t super_held = kbd_state.super;
    if (!super_held) {
        pending_layout_commit = 1;
    }
    irq_restore(flags);

    post_layout_change(1);
}

void keyboard_toggle_layout(void) {
    if (keymap_next() != 0) return;
    post_layout_change(0);
}

void keyboard_reload_keymap(void) {
    keymap_refresh_cache();
    serial_puts("[KBD] reload keymap cache\n");
}

static void keyboard_dispatch_scancode(uint8_t scancode, uint8_t from_ps2) {
    if (from_ps2) {
        ps2_kbd_present = 1;
        if (expecting_ps2_ack && (scancode == 0xFA || scancode == 0xFE || scancode == 0xEE)) {
            return;
        }
        /* 0xAA is also SCAN_LSHIFT | 0x80 (Left Shift release); only treat as BAT when not in extended sequence */
        if (!kbd_extended && (scancode == 0xFC || scancode == 0xFD)) {
            kbd_extended = 0;
            pending_ps2_reinit = 1;
            return;
        }
    }

    if (!expecting_ps2_ack && (scancode == 0xFA || scancode == 0xFE || scancode == 0xEE)) {
        return;
    }

    if (scancode == 0xE0) { kbd_extended = 1; return; }
    if (scancode == 0xE1) { kbd_extended = 0; return; }

    uint8_t is_extended = kbd_extended;
    kbd_extended = 0;

    uint8_t key = scancode & 0x7F;
    uint8_t released = scancode & 0x80;

    int swallow_codepoint = 0;

    if (!released) {
        if (is_extended && key == SCAN_LALT) {
            kbd_state.altgr = 1;
            layout_switch_pending = 0;
        } else if (!is_extended && key == SCAN_LALT) {
            kbd_state.alt = 1;
            layout_switch_pending = 0;
        } else if (is_extended && (key == SCAN_LWIN || key == SCAN_RWIN)) {
            kbd_state.super = 1;
            layout_switch_pending = 0;
        } else if (key == SCAN_LSHIFT || key == SCAN_RSHIFT) {
            kbd_state.shift = 1;
            layout_switch_pending = 0;
        } else if (key == SCAN_LCTRL) {
            kbd_state.ctrl = 1;
            layout_switch_pending = 0;
        } else if (key == SCAN_CAPSLOCK) {
            kbd_state.caps = !kbd_state.caps;
            pending_leds_update = 1;
        } else if (key == SCAN_NUMLOCK) {
            kbd_state.numlock = !kbd_state.numlock;
            pending_leds_update = 1;
        } else if (key == SCAN_SCROLLLOCK) {
            kbd_state.scrolllock = !kbd_state.scrolllock;
            pending_leds_update = 1;
        } else if (key == SCAN_SPACE && kbd_state.super) {
            pending_layout_toggle = 1;
            layout_switch_pending = 1;
            swallow_codepoint = 1;
        } else {
            layout_switch_pending = 0;
        }
    } else {
        if (is_extended && key == SCAN_LALT) {
            kbd_state.altgr = 0;
        } else if (!is_extended && key == SCAN_LALT) {
            kbd_state.alt = 0;
        } else if (is_extended && (key == SCAN_LWIN || key == SCAN_RWIN)) {
            kbd_state.super = 0;
            if (!layout_overlay_active && !layout_switch_pending && !pending_layout_toggle) {
                pending_start_menu = 1;
            }
            layout_switch_pending = 0;
        } else if (key == SCAN_LSHIFT || key == SCAN_RSHIFT) {
            kbd_state.shift = 0;
        } else if (key == SCAN_LCTRL) {
            kbd_state.ctrl = 0;
        }

        if ((layout_overlay_active || pending_layout_toggle) && !kbd_state.super) {
            layout_switch_pending = 0;
            pending_layout_commit = 1;
        }
    }

    uint32_t codepoint = 0;

    if (!released && !is_extended && !swallow_codepoint) {
        if (scancode_is_printable(key) && key < 128) {
            const keymap_t* km = keymap_get_active();
            if (km) {
                int level = 0;
                if (kbd_state.shift) level |= 1;
                if (kbd_state.altgr) level |= 2;
                codepoint = km->map[key][level].codepoint;
                if (codepoint && kbd_state.caps) codepoint = kbd_toggle_case(codepoint);
            }
        } else if (key == SCAN_ENTER) {
            codepoint = '\n';
        } else if (key == SCAN_TAB) {
            codepoint = '\t';
        } else if (key == SCAN_BACKSPACE) {
            codepoint = 0x08;
        }
    }

    uint8_t mods = (kbd_state.shift ? POZ_MOD_SHIFT : 0) |
                   (kbd_state.ctrl  ? POZ_MOD_CTRL  : 0) |
                   (kbd_state.alt   ? POZ_MOD_ALT   : 0) |
                   (kbd_state.altgr ? POZ_MOD_ALTGR : 0) |
                   (kbd_state.super ? POZ_MOD_SUPER : 0) |
                   (kbd_state.caps  ? POZ_MOD_CAPS  : 0) |
                   (kbd_state.numlock ? POZ_MOD_NUM : 0) |
                   (kbd_state.scrolllock ? POZ_MOD_SCROLL : 0);

    event_t event;
    event.type = released ? EVENT_KEY_RELEASE : EVENT_KEY_PRESS;
    event.data1 = key;
    event.data2 = mods;
    event.timestamp = 0;
    event.key.scancode = key;
    event.key.codepoint = codepoint;
    event.key.modifiers = mods;

    event_post(event);

    if (!released && (codepoint >= 0x20 || codepoint == 0x08 || codepoint == '\n' || codepoint == '\t')) {
        event_t text_event;
        text_event.type = EVENT_TEXT_INPUT;
        text_event.data1 = codepoint;
        text_event.data2 = 0;
        text_event.timestamp = 0;
        text_event.key.scancode = key;
        text_event.key.codepoint = codepoint;
        text_event.key.modifiers = mods;
        event_post(text_event);
        keyboard_queue_push(key, codepoint, mods);
    }
}

void usb_keyboard_input_scancode(uint8_t scancode) {
    uint32_t flags = irq_save();
    usb_kbd_present = 1;
    keyboard_dispatch_scancode(scancode, 0);
    irq_restore(flags);
}

void usb_keyboard_set_connected(uint8_t connected) {
    uint32_t flags = irq_save();
    usb_kbd_present = connected ? 1 : 0;
    irq_restore(flags);
}

void keyboard_process_pending(void) {
    uint8_t do_layout = 0;
    uint8_t do_leds = 0;
    uint8_t do_commit = 0;
    uint8_t do_menu = 0;
    uint8_t do_reinit = 0;

    uint32_t flags = irq_save();
    if (pending_layout_toggle) { do_layout = 1; pending_layout_toggle = 0; }
    if (pending_leds_update)   { do_leds = 1;   pending_leds_update = 0; }
    if (pending_layout_commit) { do_commit = 1; pending_layout_commit = 0; }
    if (pending_start_menu)    { do_menu = 1;   pending_start_menu = 0; }
    if (pending_ps2_reinit)    { do_reinit = 1; pending_ps2_reinit = 0; }
    irq_restore(flags);

    if (do_reinit) keyboard_reinit_ps2_device();
    if (do_leds) keyboard_update_leds();

    if (do_layout) {
        step_overlay_selection_in_memory();
    }

    uint32_t now = timer_get_ticks_ms();
    flags = irq_save();
    uint8_t overlay_on = layout_overlay_active;
    uint32_t overlay_ts = layout_overlay_timestamp_ms;
    uint8_t super_held = kbd_state.super;
    if (overlay_on && (!super_held || (overlay_ts > 0 && (now - overlay_ts) > 1500))) {
        do_commit = 1;
    }
    irq_restore(flags);

    if (do_commit && overlay_on) {
        keyboard_commit_overlay();
    } else if (do_commit) {
        flags = irq_save();
        overlay_target_idx = -1;
        layout_overlay_active = 0;
        layout_overlay_timestamp_ms = 0;
        kbd_state.super = 0;
        irq_restore(flags);
    }

    if (do_menu && !keyboard_overlay_active()) start_menu_toggle();
}

void keyboard_handler(registers_t* regs) {
    (void)regs;
    uint8_t status = inb(KEYBOARD_STATUS_PORT);
    if (!(status & 0x01)) {
        pic_send_eoi(1);
        return;
    }

    uint8_t scancode = inb(KEYBOARD_DATA_PORT);

    if (status & 0x20) {
        mouse_handler(regs);
        pic_send_eoi(1);
        return;
    }

    keyboard_dispatch_scancode(scancode, 1);
    pic_send_eoi(1);
}

void keyboard_init(void) {
    serial_puts("[KEYBOARD] Initializing...\n");
    irq_install_handler(1, keyboard_handler);
    uint32_t flags = irq_save();
    ps2_kbd_present = 1;
    usb_kbd_present = 0;
    kbd_state.shift = 0;
    kbd_state.ctrl = 0;
    kbd_state.alt = 0;
    kbd_state.altgr = 0;
    kbd_state.super = 0;
    kbd_state.caps = 0;
    kbd_state.numlock = 1;
    kbd_state.scrolllock = 0;
    kbd_extended = 0;
    layout_switch_pending = 0;
    layout_overlay_active = 0;
    overlay_target_idx = -1;
    layout_overlay_timestamp_ms = 0;
    pending_layout_toggle = 0;
    pending_leds_update = 0;
    pending_layout_commit = 0;
    pending_start_menu = 0;
    pending_ps2_reinit = 0;
    expecting_ps2_ack = 0;
    last_ps2_reinit_ms = 0;
    last_leds_update_ms = 0;
    keyboard_ready = 1;
    keyboard_queue_head = 0;
    keyboard_queue_tail = 0;
    keyboard_queue_count = 0;
    irq_restore(flags);
    keyboard_drain_output();
    serial_puts("[KEYBOARD] Initialized\n");
}

char keyboard_scancode_to_char(uint8_t scancode, keyboard_state_t state) {
    if (scancode >= 128) return 0;
    const keymap_t* km = keymap_get_active();
    if (!km) return 0;
    int level = 0;
    if (state.shift) level |= 1;
    if (state.altgr) level |= 2;
    uint32_t cp = km->map[scancode][level].codepoint;
    if (cp && state.caps) cp = kbd_toggle_case(cp);
    if (cp < 0x80) return (char)cp;
    return 0;
}

int keyboard_get_scancode(void) {
    while (!(inb(KEYBOARD_STATUS_PORT) & 0x01)) asm volatile("pause");
    return inb(KEYBOARD_DATA_PORT);
}

void keyboard_wait_for_key(void) {
    vga_puts("Press any key to continue...");
    while (inb(KEYBOARD_STATUS_PORT) & 0x01) inb(KEYBOARD_DATA_PORT);
    while (1) {
        if (inb(KEYBOARD_STATUS_PORT) & 0x01) {
            uint8_t sc = inb(KEYBOARD_DATA_PORT);
            if (!(sc & 0x80)) break;
        }
        asm volatile("hlt");
    }
    vga_puts("\n");
}

uint8_t keyboard_get_modifiers(void) {
    uint32_t flags = irq_save();
    uint8_t mods = 0;
    if (kbd_state.shift) mods |= 0x01;
    if (kbd_state.ctrl)  mods |= 0x02;
    if (kbd_state.alt)   mods |= 0x04;
    if (kbd_state.caps)  mods |= 0x08;
    if (kbd_state.numlock) mods |= 0x10;
    if (kbd_state.scrolllock) mods |= 0x20;
    if (kbd_state.super) mods |= 0x40;
    if (kbd_state.altgr) mods |= 0x80;
    irq_restore(flags);
    return mods;
}