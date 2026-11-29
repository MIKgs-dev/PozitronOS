#include "drivers/vlog.h"
#include "drivers/vesa.h"
#include "drivers/serial.h"
#include "lib/string.h"

#define VLOG_COLOR_BG   0x000000
#define VLOG_COLOR_FG   0xFFFFFF
#define VLOG_COLOR_ERR  0xFF4444

#define VLOG_CHAR_W     8
#define VLOG_CHAR_H     16
#define VLOG_PAD_X      4
#define VLOG_PAD_Y      4

static int      vlog_enabled = 0;
static int      vlog_initialized = 0;
static uint32_t vlog_cols = 0;
static uint32_t vlog_rows = 0;
static uint32_t vlog_cx = 0;
static uint32_t vlog_cy = 0;
static uint32_t vlog_fg = VLOG_COLOR_FG;

static void vlog_flush(void) {
    if (vesa_is_double_buffer_enabled()) {
        vesa_swap_buffers();
    }
}

void vlog_init(void) {
    if (!vesa_is_double_buffer_enabled() && !vesa_get_framebuffer()) {
        return;
    }

    uint32_t w = vesa_get_width();
    uint32_t h = vesa_get_height();

    vlog_cols = (w - VLOG_PAD_X * 2) / VLOG_CHAR_W;
    vlog_rows = (h - VLOG_PAD_Y * 2) / VLOG_CHAR_H;

    if (vlog_cols == 0 || vlog_rows == 0) return;

    vlog_cx = 0;
    vlog_cy = 0;
    vlog_initialized = 1;
}

int vlog_is_enabled(void) {
    return vlog_enabled && vlog_initialized;
}

void vlog_enable(int enable) {
    vlog_enabled = enable ? 1 : 0;
    if (vlog_enabled && vlog_initialized) {
        vlog_clear();
    }
}

void vlog_clear(void) {
    if (!vlog_initialized) return;

    uint32_t w = vesa_get_width();
    uint32_t h = vesa_get_height();

    vesa_draw_rect(0, 0, w, h, VLOG_COLOR_BG);
    vlog_cx = 0;
    vlog_cy = 0;
    vlog_flush();
}

static void vlog_scroll(void) {
    uint32_t w = vesa_get_width();
    uint32_t h = vesa_get_height();
    (void)h;

    uint32_t text_h = vlog_rows * VLOG_CHAR_H;
    uint32_t y_start = VLOG_PAD_Y;
    uint32_t y_end   = VLOG_PAD_Y + text_h;

    for (uint32_t y = y_start; y < y_end - VLOG_CHAR_H; y++) {
        for (uint32_t x = VLOG_PAD_X; x < w - VLOG_PAD_X; x++) {
            color_t c = vesa_get_pixel(x, y + VLOG_CHAR_H);
            vesa_put_pixel(x, y, c);
        }
    }

    vesa_draw_rect(VLOG_PAD_X, y_end - VLOG_CHAR_H,
                   w - VLOG_PAD_X * 2, VLOG_CHAR_H, VLOG_COLOR_BG);

    if (vlog_cy > 0) vlog_cy--;
}

static void vlog_newline(void) {
    vlog_cx = 0;
    vlog_cy++;
    if (vlog_cy >= vlog_rows) {
        vlog_scroll();
        vlog_cy = vlog_rows - 1;
    }
}

void vlog_putc(char c) {
    if (!vlog_is_enabled()) return;

    if (c == '\n') {
        vlog_newline();
        vlog_flush();
        return;
    }
    if (c == '\r') {
        vlog_cx = 0;
        return;
    }
    if (c == '\t') {
        uint32_t next = (vlog_cx + 4) & ~3;
        while (vlog_cx < next) {
            vlog_putc(' ');
        }
        return;
    }

    if (vlog_cx >= vlog_cols) {
        vlog_newline();
    }

    uint32_t px = VLOG_PAD_X + vlog_cx * VLOG_CHAR_W;
    uint32_t py = VLOG_PAD_Y + vlog_cy * VLOG_CHAR_H;

    vesa_draw_char(px, py, (uint16_t)(uint8_t)c, vlog_fg, VLOG_COLOR_BG);

    vlog_cx++;
}

void vlog_puts(const char* str) {
    if (!str) return;
    while (*str) {
        vlog_putc(*str++);
    }
    vlog_flush();
}