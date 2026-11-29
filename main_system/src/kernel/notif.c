#include <kernel/notif.h>
#include <kernel/memory.h>
#include <drivers/serial.h>
#include <drivers/timer.h>
#include <drivers/vesa.h>
#include <drivers/mouse.h>
#include <gui/gui.h>
#include <gui/shutdown.h>
#include <gui/font.h>
#include <kernel/lang.h>
#include <lib/string.h>
#include <stdarg.h>
#include <lib/mini_printf.h>

#define NOTIF_WIDTH     300
#define NOTIF_HEIGHT    80
#define NOTIF_PADDING   10
#define NOTIF_BAR_WIDTH 6
#define NOTIF_MAX_COUNT 16
#define NOTIF_LIFETIME  1800
#define NOTIF_MOVE_STEPS 10

#define COLOR_INFO      0x808080
#define COLOR_WARNING   0xFF8000
#define COLOR_ERROR     0xFF0000
#define COLOR_BG        0xF0F0F0
#define COLOR_BORDER    0x404040
#define COLOR_TEXT      0x000000
#define COLOR_CLOSE     0x666666
#define COLOR_MODAL_BG  0xEAEAEA

typedef struct {
    notif_t notifs[NOTIF_MAX_COUNT];
    uint32_t next_id;
    uint32_t count;
    uint8_t initialized;
    uint8_t gui_ready;
    uint32_t screen_w;
    uint32_t screen_h;

    uint8_t mouse_down;
    int clicked_index;
    uint8_t clicked_body;

    uint8_t modal_active;
    notif_t modal_source;
    int modal_src_index;
    uint32_t modal_freeze_tick;

    uint32_t modal_x, modal_y, modal_w, modal_h;
    uint32_t modal_btn_x, modal_btn_y, modal_btn_w, modal_btn_h;

    int32_t prev_y[NOTIF_MAX_COUNT];
    uint32_t prev_id[NOTIF_MAX_COUNT];
    uint8_t prev_modal_active;
    uint32_t prev_modal_x, prev_modal_y, prev_modal_w, prev_modal_h;
} notif_sys_t;

static notif_sys_t notif = {0};

static uint32_t notif_get_color(notif_type_t type) {
    switch (type) {
        case NOTIF_INFO:    return COLOR_INFO;
        case NOTIF_WARNING: return COLOR_WARNING;
        case NOTIF_ERROR:   return COLOR_ERROR;
        default:            return COLOR_INFO;
    }
}

static const char* notif_get_type_string(notif_type_t type) {
    switch (type) {
        case NOTIF_INFO:    return L("notif.info");
        case NOTIF_WARNING: return L("notif.warning");
        case NOTIF_ERROR:   return L("notif.error");
        default:            return "?";
    }
}

static void notif_mark_dirty_y(int32_t y) {
    uint32_t nx = notif.screen_w - NOTIF_WIDTH - NOTIF_PADDING;
    int32_t ny = y;
    int32_t nh = NOTIF_HEIGHT;
    if (ny < 0) { nh += ny; ny = 0; }
    if (nh <= 0) return;
    vesa_mark_dirty(nx, (uint32_t)ny, NOTIF_WIDTH, (uint32_t)nh);
}

static int notif_check_close(const notif_t* n, uint32_t mx, uint32_t my) {
    uint32_t x = notif.screen_w - NOTIF_WIDTH - NOTIF_PADDING;
    uint32_t close_x = x + NOTIF_WIDTH - 20;
    int32_t close_y = n->current_y + 5;
    return (mx >= close_x && mx < close_x + 15 &&
            (int32_t)my >= close_y && (int32_t)my < close_y + 15);
}

static int notif_check_body(const notif_t* n, uint32_t mx, uint32_t my) {
    uint32_t x = notif.screen_w - NOTIF_WIDTH - NOTIF_PADDING;
    return (mx >= x && mx < x + NOTIF_WIDTH &&
            (int32_t)my >= n->current_y &&
            (int32_t)my < n->current_y + NOTIF_HEIGHT);
}

static inline int notif_is_on_screen(const notif_t* n) {
    return (n->current_y < (int32_t)notif.screen_h &&
            n->current_y + NOTIF_HEIGHT > 0);
}

static void notif_invalidate_under(void) {
    if (notif.gui_ready) gui_force_redraw();
}

static void notif_recalc_targets(void) {
    uint32_t start_y = notif.screen_h - NOTIF_HEIGHT - NOTIF_PADDING - 30;
    int visible_count = 0;
    for (int i = 0; i < NOTIF_MAX_COUNT; i++) {
        if (notif.notifs[i].id == 0) continue;
        int target_y = start_y - visible_count * (NOTIF_HEIGHT + NOTIF_PADDING);
        if (notif.notifs[i].current_y != target_y && !notif.notifs[i].moving) {
            notif.notifs[i].moving = 1;
            notif.notifs[i].move_start_y = notif.notifs[i].current_y;
            notif.notifs[i].target_y = target_y;
            notif.notifs[i].move_step = 0;
        }
        visible_count++;
    }
}

static void notif_remove(int index) {
    if (index < 0 || index >= NOTIF_MAX_COUNT) return;
    if (notif.notifs[index].id == 0) return;

    if (notif.modal_active) {
        if (notif.modal_src_index == index) {
            notif.modal_active = 0;
            notif_invalidate_under();
            vesa_mark_dirty(notif.modal_x, notif.modal_y,
                            notif.modal_w, notif.modal_h);
        } else if (notif.modal_src_index > index) {
            notif.modal_src_index--;
        }
    }

    for (int i = 0; i < NOTIF_MAX_COUNT; i++) {
        if (notif.notifs[i].id == 0) continue;
        notif_mark_dirty_y(notif.notifs[i].current_y);
    }

    for (int i = index; i < NOTIF_MAX_COUNT - 1; i++) notif.notifs[i] = notif.notifs[i + 1];
    memset(&notif.notifs[NOTIF_MAX_COUNT - 1], 0, sizeof(notif_t));
    if (notif.count > 0) notif.count--;

    notif_invalidate_under();
    notif_recalc_targets();

    for (int i = 0; i < NOTIF_MAX_COUNT; i++) {
        if (notif.notifs[i].id == 0) continue;
        notif_mark_dirty_y(notif.notifs[i].current_y);
    }
}

static void notif_draw_one(notif_t* n) {
    if (!notif_is_on_screen(n)) return;

    int32_t top    = n->current_y;
    int32_t bottom = n->current_y + NOTIF_HEIGHT;
    if (top < 0) top = 0;
    if (bottom > (int32_t)notif.screen_h) bottom = (int32_t)notif.screen_h;
    if (bottom <= top) return;
    uint32_t y = (uint32_t)top;
    uint32_t h = (uint32_t)(bottom - top);

    uint32_t x = notif.screen_w - NOTIF_WIDTH - NOTIF_PADDING;
    uint32_t color = notif_get_color(n->type);

    vesa_draw_rect(x, y, NOTIF_WIDTH, h, COLOR_BG);
    vesa_draw_rect(x, y, NOTIF_BAR_WIDTH, h, color);

    vesa_draw_rect(x, y, NOTIF_WIDTH, 1, COLOR_BORDER);
    if (n->current_y + NOTIF_HEIGHT <= (int32_t)notif.screen_h)
        vesa_draw_rect(x, (uint32_t)(n->current_y + NOTIF_HEIGHT - 1),
                       NOTIF_WIDTH, 1, COLOR_BORDER);
    vesa_draw_rect(x, y, 1, h, COLOR_BORDER);
    vesa_draw_rect(x + NOTIF_WIDTH - 1, y, 1, h, COLOR_BORDER);

    uint32_t text_x = x + NOTIF_BAR_WIDTH + 8;
    if (n->current_y + 10 >= 0)
        font_draw_active(text_x, (uint32_t)(n->current_y + 10), n->title, 12, color);

    char msg[64];
    strncpy(msg, n->message, 63);
    msg[63] = '\0';
    if (strlen(msg) > 35) {
        msg[32] = '.'; msg[33] = '.'; msg[34] = '.'; msg[35] = '\0';
    }
    if (n->current_y + 30 >= 0)
        font_draw_active(text_x, (uint32_t)(n->current_y + 30), msg, 12, COLOR_TEXT);

    uint32_t close_x = x + NOTIF_WIDTH - 20;
    if (n->current_y + 5 >= 0) {
        uint32_t close_y = (uint32_t)(n->current_y + 5);
        vesa_draw_line(close_x, close_y, close_x + 10, close_y + 10, COLOR_CLOSE);
        vesa_draw_line(close_x + 10, close_y, close_x, close_y + 10, COLOR_CLOSE);
    }

    notif_mark_dirty_y(n->current_y);
}

static void notif_draw_all(void) {
    for (int i = 0; i < NOTIF_MAX_COUNT; i++) {
        if (notif.notifs[i].id == 0) continue;
        notif_draw_one(&notif.notifs[i]);
    }
}

static void notif_open_modal(int index) {
    notif.modal_active = 1;
    notif.modal_source = notif.notifs[index];
    notif.modal_src_index = index;
    notif.modal_freeze_tick = timer_get_ticks();

    const char* title_str = L("notif.details");
    char src_buf[NOTIF_MAX_MSG + 32];
    char msg_buf[NOTIF_MAX_MSG + 32];
    char lvl_buf[NOTIF_MAX_MSG + 32];
    snprintf(src_buf, sizeof(src_buf), L("notif.source_fmt"), notif.modal_source.title);
    snprintf(msg_buf, sizeof(msg_buf), L("notif.message_fmt"), notif.modal_source.message);
    snprintf(lvl_buf, sizeof(lvl_buf), L("notif.level_fmt"),
             notif_get_type_string(notif.modal_source.type));
    const char* source_str  = src_buf;
    const char* message_str = msg_buf;
    const char* level_str   = lvl_buf;

    pfont_t* pf = (pfont_t*)font_active_for_size(12);
    uint32_t max_chars = 0;
    if (pf) {
        int tw = font_measure_text(pf, title_str);
        int sw = font_measure_text(pf, source_str);
        int mw = font_measure_text(pf, message_str);
        int lw = font_measure_text(pf, level_str);
        if (sw > tw) tw = sw;
        if (mw > tw) tw = mw;
        if (lw > tw) tw = lw;
        max_chars = (uint32_t)tw;
    } else {
        uint32_t tl = strlen(title_str);
        uint32_t sl = strlen(source_str);
        uint32_t ml = strlen(message_str);
        uint32_t ll = strlen(level_str);
        if (sl > tl) tl = sl;
        if (ml > tl) tl = ml;
        if (ll > tl) tl = ll;
        max_chars = tl * 8;
    }

    notif.modal_w = max_chars + 40;
    if (notif.modal_w < 350) notif.modal_w = 350;
    if (notif.modal_w > notif.screen_w - 40) notif.modal_w = notif.screen_w - 40;
    notif.modal_h = 160;
    notif.modal_x = (notif.screen_w - notif.modal_w) / 2;
    notif.modal_y = (notif.screen_h - notif.modal_h) / 2;
    notif.modal_btn_w = 80;
    notif.modal_btn_h = 24;
    notif.modal_btn_x = notif.modal_x + (notif.modal_w - notif.modal_btn_w) / 2;
    notif.modal_btn_y = notif.modal_y + notif.modal_h - 35;

    notif_invalidate_under();
    vesa_mark_dirty(notif.modal_x, notif.modal_y, notif.modal_w, notif.modal_h);
}

static void notif_draw_modal(void) {
    if (!notif.modal_active) return;

    vesa_draw_rect(notif.modal_x, notif.modal_y, notif.modal_w, notif.modal_h, COLOR_MODAL_BG);
    vesa_draw_rect(notif.modal_x, notif.modal_y, notif.modal_w, 25,
                   notif_get_color(notif.modal_source.type));

    vesa_draw_rect(notif.modal_x, notif.modal_y, notif.modal_w, 1, COLOR_BORDER);
    vesa_draw_rect(notif.modal_x, notif.modal_y + notif.modal_h - 1, notif.modal_w, 1, COLOR_BORDER);
    vesa_draw_rect(notif.modal_x, notif.modal_y, 1, notif.modal_h, COLOR_BORDER);
    vesa_draw_rect(notif.modal_x + notif.modal_w - 1, notif.modal_y, 1, notif.modal_h, COLOR_BORDER);

    font_draw_active(notif.modal_x + 10, notif.modal_y + 5, L("notif.details"),
                     12, 0xFFFFFF);

    char buf[NOTIF_MAX_MSG + 32];
    snprintf(buf, sizeof(buf), L("notif.source_fmt"), notif.modal_source.title);
    font_draw_active(notif.modal_x + 15, notif.modal_y + 40, buf, 12, COLOR_TEXT);
    snprintf(buf, sizeof(buf), L("notif.message_fmt"), notif.modal_source.message);
    font_draw_active(notif.modal_x + 15, notif.modal_y + 60, buf, 12, COLOR_TEXT);
    snprintf(buf, sizeof(buf), L("notif.level_fmt"), notif_get_type_string(notif.modal_source.type));
    font_draw_active(notif.modal_x + 15, notif.modal_y + 80, buf, 12, COLOR_TEXT);

    vesa_draw_rect(notif.modal_btn_x, notif.modal_btn_y,
                   notif.modal_btn_w, notif.modal_btn_h, 0xD0D0D0);
    vesa_draw_rect(notif.modal_btn_x, notif.modal_btn_y, notif.modal_btn_w, 1, 0x707070);
    vesa_draw_rect(notif.modal_btn_x, notif.modal_btn_y + notif.modal_btn_h - 1,
                   notif.modal_btn_w, 1, 0x707070);
    vesa_draw_rect(notif.modal_btn_x, notif.modal_btn_y, 1, notif.modal_btn_h, 0x707070);
    vesa_draw_rect(notif.modal_btn_x + notif.modal_btn_w - 1, notif.modal_btn_y,
                   1, notif.modal_btn_h, 0x707070);
    font_draw_active(notif.modal_btn_x + 20, notif.modal_btn_y + 5, L("notif.btn.close"),
                     12, COLOR_TEXT);

    vesa_mark_dirty(notif.modal_x, notif.modal_y, notif.modal_w, notif.modal_h);
}

static void notif_handle_clicks(void) {
    if (is_shutdown_mode_active()) return;
    mouse_state_t mouse = mouse_get_state();
    uint32_t mx = (uint32_t)mouse.x;
    uint32_t my = (uint32_t)mouse.y;

    if (notif.modal_active) {
        if (mouse.buttons & 1) {
            if (!notif.mouse_down) notif.mouse_down = 1;
        } else {
            if (notif.mouse_down) {
                if (mx >= notif.modal_btn_x && mx < notif.modal_btn_x + notif.modal_btn_w &&
                    my >= notif.modal_btn_y && my < notif.modal_btn_y + notif.modal_btn_h) {
                    notif.modal_active = 0;
                    vesa_mark_dirty(notif.modal_x, notif.modal_y, notif.modal_w, notif.modal_h);
                    notif_invalidate_under();
                    if (notif.modal_src_index >= 0 &&
                        notif.modal_src_index < NOTIF_MAX_COUNT &&
                        notif.notifs[notif.modal_src_index].id == notif.modal_source.id) {
                        uint32_t duration = timer_get_ticks() - notif.modal_freeze_tick;
                        notif.notifs[notif.modal_src_index].created_tick += duration;
                    }
                }
                notif.mouse_down = 0;
            }
        }
        return;
    }

    if (mouse.buttons & 1) {
        if (!notif.mouse_down) {
            notif.mouse_down = 1;
            notif.clicked_index = -1;
            notif.clicked_body = 0;
            for (int i = 0; i < NOTIF_MAX_COUNT; i++) {
                notif_t* n = &notif.notifs[i];
                if (n->id == 0 || !notif_is_on_screen(n)) continue;
                if (notif_check_close(n, mx, my))      { notif.clicked_index = i; notif.clicked_body = 0; break; }
                else if (notif_check_body(n, mx, my))  { notif.clicked_index = i; notif.clicked_body = 1; break; }
            }
        }
    } else {
        if (notif.mouse_down && notif.clicked_index >= 0) {
            int found_close = -1;
            int found_body  = -1;
            for (int i = 0; i < NOTIF_MAX_COUNT; i++) {
                notif_t* n = &notif.notifs[i];
                if (n->id == 0 || !notif_is_on_screen(n)) continue;
                if (notif_check_close(n, mx, my))      { found_close = i; break; }
                else if (notif_check_body(n, mx, my))  { found_body = i; break; }
            }
            if (!notif.clicked_body && found_close == notif.clicked_index) {
                notif_remove(found_close);
            } else if (notif.clicked_body && found_body == notif.clicked_index) {
                notif_open_modal(found_body);
            }
        }
        notif.mouse_down = 0;
        notif.clicked_index = -1;
        notif.clicked_body = 0;
    }
}

void notif_init(void) {
    memset(&notif, 0, sizeof(notif_sys_t));
    notif.initialized = 1;
    notif.next_id = 1;
    notif.clicked_index = -1;
    notif.screen_w = vesa_get_width();
    notif.screen_h = vesa_get_height();
    for (int i = 0; i < NOTIF_MAX_COUNT; i++) notif.prev_y[i] = -1;
    serial_puts("[NOTIF] System initialized\n");
}

void notif_info(const char* title, const char* message) {
    notif_printf(NOTIF_INFO, title, "%s", message);
}

void notif_warning(const char* title, const char* message) {
    notif_printf(NOTIF_WARNING, title, "%s", message);
}

void notif_error(const char* title, const char* message) {
    notif_printf(NOTIF_ERROR, title, "%s", message);
}

void notif_printf(notif_type_t type, const char* title, const char* format, ...) {
    if (!notif.initialized || !title || !format) return;

    asm volatile("cli");

    int slot = -1;
    for (int i = 0; i < NOTIF_MAX_COUNT; i++) {
        if (notif.notifs[i].id == 0) { slot = i; break; }
    }

    if (slot < 0) {
        for (int i = 0; i < NOTIF_MAX_COUNT; i++) {
            if (notif.notifs[i].id != 0 && (!notif.modal_active || notif.modal_src_index != i)) {
                notif_remove(i);
                break;
            }
        }
        for (int i = 0; i < NOTIF_MAX_COUNT; i++) {
            if (notif.notifs[i].id == 0) { slot = i; break; }
        }
        if (slot < 0) { asm volatile("sti"); return; }
    }

    notif_t* n = &notif.notifs[slot];
    memset(n, 0, sizeof(notif_t));
    n->type = type;
    n->created_tick = timer_get_ticks();
    n->id = notif.next_id++;

    uint32_t start_y = notif.screen_h - NOTIF_HEIGHT - NOTIF_PADDING - 30;
    int visible_count = 0;
    for (int i = 0; i < slot; i++) {
        if (notif.notifs[i].id != 0) visible_count++;
    }
    n->current_y = start_y - visible_count * (NOTIF_HEIGHT + NOTIF_PADDING);
    n->target_y = n->current_y;

    strncpy(n->title, title, NOTIF_MAX_TITLE - 1);
    n->title[NOTIF_MAX_TITLE - 1] = '\0';

    va_list args;
    va_start(args, format);
    vsnprintf(n->message, sizeof(n->message), format, args);
    va_end(args);
    n->message[NOTIF_MAX_MSG - 1] = '\0';

    notif.count++;

    notif_invalidate_under();
    notif_mark_dirty_y(n->current_y);

    asm volatile("sti");

    serial_puts("[NOTIF] ");
    serial_puts(title);
    serial_puts(": ");
    serial_puts(n->message);
    serial_puts("\n");
}

void notif_update(void) {
    if (!notif.initialized) return;
    if (!notif.gui_ready) {
        if (gui_state.initialized) {
            notif.gui_ready = 1;
            notif.screen_w = vesa_get_width();
            notif.screen_h = vesa_get_height();
            notif_recalc_targets();
        } else {
            return;
        }
    }

    notif_handle_clicks();
    uint32_t current_tick = timer_get_ticks();

    for (int i = 0; i < NOTIF_MAX_COUNT; i++) {
        if (notif.notifs[i].id == 0) continue;
        notif_t* n = &notif.notifs[i];
        if (n->moving) {
            int32_t old_y = n->current_y;
            n->move_step++;
            if (n->move_step >= NOTIF_MOVE_STEPS) {
                n->moving = 0;
                n->current_y = n->target_y;
            } else {
                float t = (float)n->move_step / NOTIF_MOVE_STEPS;
                n->current_y = n->move_start_y + (int32_t)((n->target_y - n->move_start_y) * t);
            }
            if (old_y != n->current_y) {
                notif_invalidate_under();
                notif_mark_dirty_y(old_y);
                notif_mark_dirty_y(n->current_y);
            }
        }
        if (notif.modal_active && notif.modal_src_index == i) continue;
        if (!n->moving && current_tick - n->created_tick >= NOTIF_LIFETIME) {
            notif_remove(i);
            i--;
        }
    }
}

void notif_render(void) {
    if (is_shutdown_mode_active()) return;

    for (int i = 0; i < NOTIF_MAX_COUNT; i++) {
        if (notif.prev_id[i] != 0) {
            notif_mark_dirty_y(notif.prev_y[i]);
        }
    }
    if (notif.prev_modal_active) {
        vesa_mark_dirty(notif.prev_modal_x, notif.prev_modal_y,
                        notif.prev_modal_w, notif.prev_modal_h);
    }

    if (notif.count > 0) notif_draw_all();
    if (notif.modal_active) notif_draw_modal();

    for (int i = 0; i < NOTIF_MAX_COUNT; i++) {
        notif.prev_id[i] = notif.notifs[i].id;
        notif.prev_y[i]  = notif.notifs[i].current_y;
    }
    notif.prev_modal_active = notif.modal_active;
    if (notif.modal_active) {
        notif.prev_modal_x = notif.modal_x;
        notif.prev_modal_y = notif.modal_y;
        notif.prev_modal_w = notif.modal_w;
        notif.prev_modal_h = notif.modal_h;
    }
}