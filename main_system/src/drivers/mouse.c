#include "drivers/mouse.h"
#include "drivers/ports.h"
#include "drivers/serial.h"
#include "drivers/pic.h"
#include "drivers/timer.h"
#include "core/event.h"
#include "drivers/vesa.h"
#include <stddef.h>
#include <stdint.h>

typedef struct {
    mouse_state_t public;
    uint8_t cycle;
    uint8_t packet[3];
    uint32_t screen_width;
    uint32_t screen_height;
    uint8_t initialized;
    uint8_t ps2_present;
    uint8_t usb_present;
    uint32_t last_ps2_rx_ms;
    uint32_t last_reconnect_ms;
} mouse_private_t;

static mouse_private_t mouse = {0};

static int ps2_wait_write(void) {
    uint32_t timeout = 100000;
    while (timeout--) {
        if ((inb(0x64) & 0x02) == 0) return 0;
        asm volatile("pause");
    }
    return -1;
}

static int ps2_wait_read(void) {
    uint32_t timeout = 100000;
    while (timeout--) {
        if ((inb(0x64) & 0x01) != 0) return 0;
        asm volatile("pause");
    }
    return -1;
}

static void ps2_aux_write(uint8_t value) {
    if (ps2_wait_write() != 0) return;
    outb(0x64, 0xD4);
    if (ps2_wait_write() != 0) return;
    outb(0x60, value);
}

static uint8_t ps2_aux_read_byte(void) {
    if (ps2_wait_read() != 0) return 0;
    return inb(0x60);
}

static void mouse_reinit_ps2_device(void) {
    mouse.cycle = 0;

    if (ps2_wait_write() == 0) outb(0x64, 0xA8);

    if (ps2_wait_write() == 0) outb(0x64, 0x20);
    if (ps2_wait_read() == 0) {
        uint8_t config = inb(0x60);
        config |= 0x02;
        config &= ~0x20;
        if (ps2_wait_write() == 0) outb(0x64, 0x60);
        if (ps2_wait_write() == 0) outb(0x60, config);
    }

    ps2_aux_write(0xF5);
    ps2_aux_read_byte();

    ps2_aux_write(0xF6);
    ps2_aux_read_byte();

    ps2_aux_write(0xF4);
    uint8_t ack = ps2_aux_read_byte();
    mouse.ps2_present = (ack == 0xFA || ack == 0xAA) ? 1 : mouse.ps2_present;
}

static void mouse_emit_delta(int32_t dx, int32_t dy, uint8_t buttons) {
    uint8_t old_buttons = mouse.public.buttons;

    int32_t new_x = mouse.public.x + dx;
    int32_t new_y = mouse.public.y + dy;

    if (new_x < 0) new_x = 0;
    if (new_y < 0) new_y = 0;
    if (new_x >= (int32_t)mouse.screen_width) new_x = (int32_t)mouse.screen_width - 1;
    if (new_y >= (int32_t)mouse.screen_height) new_y = (int32_t)mouse.screen_height - 1;

    mouse.public.x = new_x;
    mouse.public.y = new_y;
    mouse.public.dx = (int8_t)(dx < -128 ? -128 : (dx > 127 ? 127 : dx));
    mouse.public.dy = (int8_t)(dy < -128 ? -128 : (dy > 127 ? 127 : dy));
    mouse.public.buttons = buttons & 0x07;

    vesa_set_cursor_pos(mouse.public.x, mouse.public.y);

    if (dx != 0 || dy != 0) {
        event_t move_event;
        move_event.type = EVENT_MOUSE_MOVE;
        move_event.data1 = (uint32_t)mouse.public.x;
        move_event.data2 = (uint32_t)mouse.public.y;
        event_post(move_event);
    }

    uint8_t button_changes = mouse.public.buttons ^ old_buttons;
    if (button_changes) {
        for (int i = 0; i < 3; i++) {
            uint8_t mask = (uint8_t)(1 << i);
            if (button_changes & mask) {
                event_t click_event;
                click_event.type = (mouse.public.buttons & mask) ? EVENT_MOUSE_CLICK : EVENT_MOUSE_RELEASE;
                click_event.data1 = (uint32_t)mouse.public.x;
                click_event.data2 = (uint32_t)mouse.public.y | (uint32_t)(i << 16);
                event_post(click_event);
            }
        }
    }
}

void mouse_init(void) {
    serial_puts("[MOUSE] Initializing PS/2 mouse...\n");

    mouse.screen_width = vesa_get_width();
    mouse.screen_height = vesa_get_height();
    if (mouse.screen_width == 0) mouse.screen_width = 640;
    if (mouse.screen_height == 0) mouse.screen_height = 480;

    mouse.public.x = (int32_t)(mouse.screen_width / 2);
    mouse.public.y = (int32_t)(mouse.screen_height / 2);
    mouse.public.buttons = 0;
    mouse.public.dx = 0;
    mouse.public.dy = 0;
    mouse.cycle = 0;
    mouse.ps2_present = 1;
    mouse.usb_present = 0;
    mouse.last_ps2_rx_ms = timer_get_ticks_ms();
    mouse.last_reconnect_ms = 0;

    mouse_reinit_ps2_device();
    irq_install_handler(12, mouse_handler);

    mouse.initialized = 1;
    serial_puts("[MOUSE] PS/2 mouse initialized\n");
}

static void mouse_process_byte(uint8_t data) {
    uint32_t now = timer_get_ticks_ms();

    if (mouse.cycle > 0 && (now - mouse.last_ps2_rx_ms) > 50) {
        mouse.cycle = 0;
    }
    mouse.last_ps2_rx_ms = now;
    mouse.ps2_present = 1;

    if (mouse.cycle == 0 && (data == 0xAA || data == 0xFC)) {
        mouse.cycle = 0;
        if (data == 0xAA && (now - mouse.last_reconnect_ms) > 250) {
            mouse.last_reconnect_ms = now;
            ps2_aux_write(0xF4);
        }
        return;
    }

    if (mouse.cycle == 0 && !(data & 0x08)) {
        return;
    }

    mouse.packet[mouse.cycle++] = data;

    if (mouse.cycle != 3) return;
    mouse.cycle = 0;

    if (!(mouse.packet[0] & 0x08)) return;

    uint8_t buttons = mouse.packet[0] & 0x07;

    int32_t dx = (int32_t)mouse.packet[1];
    if (mouse.packet[0] & 0x10) dx -= 256;

    int32_t dy = (int32_t)mouse.packet[2];
    if (mouse.packet[0] & 0x20) dy -= 256;
    dy = -dy;

    mouse_emit_delta(dx, dy, buttons);
}

void mouse_handler(registers_t* regs) {
    (void)regs;

    for (int iter = 0; iter < 64; iter++) {
        uint8_t status = inb(0x64);
        if (!(status & 0x01)) break;

        uint8_t data = inb(0x60);

        if (!(status & 0x20)) {
            mouse.cycle = 0;
            continue;
        }

        if (status & 0x40) {
            mouse.cycle = 0;
            continue;
        }

        mouse_process_byte(data);
    }

    pic_send_eoi(12);
}

void usb_mouse_input_report(int32_t dx, int32_t dy, uint8_t buttons) {
    if (!mouse.initialized) {
        mouse.screen_width = vesa_get_width();
        mouse.screen_height = vesa_get_height();
        if (mouse.screen_width == 0) mouse.screen_width = 640;
        if (mouse.screen_height == 0) mouse.screen_height = 480;
        mouse.public.x = (int32_t)(mouse.screen_width / 2);
        mouse.public.y = (int32_t)(mouse.screen_height / 2);
        mouse.initialized = 1;
    }
    mouse.usb_present = 1;
    mouse_emit_delta(dx, dy, buttons);
}

void usb_mouse_set_connected(uint8_t connected) {
    mouse.usb_present = connected ? 1 : 0;
}

void mouse_update(void) {
    if (!mouse.initialized) return;

    uint32_t now = timer_get_ticks_ms();
    if (mouse.ps2_present && (now - mouse.last_ps2_rx_ms) > 1000) {
        uint8_t st = inb(0x64);
        if ((st & 0x01) && (st & 0x20)) {
            mouse.cycle = 0;
            uint8_t data = inb(0x60);
            mouse_process_byte(data);
        }
    }
}

mouse_state_t mouse_get_state(void) { return mouse.public; }

void mouse_get_position(int32_t* x, int32_t* y) {
    if (x) *x = mouse.public.x;
    if (y) *y = mouse.public.y;
}

uint8_t mouse_get_buttons(void) { return mouse.public.buttons; }

void mouse_set_position(uint32_t x, uint32_t y) {
    mouse.public.x = (int32_t)x;
    mouse.public.y = (int32_t)y;
    vesa_set_cursor_pos(x, y);
}

void mouse_clamp_to_screen(uint32_t width, uint32_t height) {
    mouse.screen_width = width;
    mouse.screen_height = height;
    if (mouse.public.x < 0) mouse.public.x = 0;
    if (mouse.public.y < 0) mouse.public.y = 0;
    if (mouse.public.x >= (int32_t)width) mouse.public.x = (int32_t)width - 1;
    if (mouse.public.y >= (int32_t)height) mouse.public.y = (int32_t)height - 1;
}