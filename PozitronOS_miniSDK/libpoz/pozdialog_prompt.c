#include "pozdialog.h"
#include "pozwin.h"

#define PDLG_W 400
#define PDLG_H 170
#define PBTN_W 80
#define PBTN_H 24
#define PPAD   12
#define P_INPUT_MAX 200

static const uint32_t P_COL_BG      = 0xF0F0F0;
static const uint32_t P_COL_TEXT    = 0x202020;
static const uint32_t P_COL_BTN     = 0xE1E1E1;
static const uint32_t P_COL_BTN_HOV = 0xD0D0D0;
static const uint32_t P_COL_BTN_PRS = 0xC0C0C0;
static const uint32_t P_COL_BORDER  = 0x808080;
static const uint32_t P_COL_INPUT   = 0xFFFFFF;
static const uint32_t P_COL_IN_BORD = 0x606060;
static const uint32_t P_COL_CURSOR  = 0x000000;

typedef struct {
    char     buf[P_INPUT_MAX + 1];
    int      len;
    int      cur;
    int      hover_btn;
    int      pressed_btn;
    int      ok_x, ok_y;
    int      can_x, can_y;
} prompt_ctx_t;

static void prompt_draw(pozwin_t* w, prompt_ctx_t* c, int show_cursor) {
    if (!w || !w->fb.pixels) return;
    poz_fb_t* fb = &w->fb;
    int bw = (int)w->client_width;
    int bh = (int)w->client_height;

    int lh = poz_font_line_height();
    if (lh <= 0) lh = POZ_FONT_H;

    poz_fb_clear(fb, P_COL_BG);
    poz_draw_rect_outline(fb, 0, 0, bw, bh, P_COL_BORDER);

    int in_x = PPAD;
    int in_y = 48;
    int in_w = bw - 2 * PPAD;
    int in_h = 22;
    poz_draw_rect(fb, in_x, in_y, in_w, in_h, P_COL_INPUT);
    poz_draw_rect_outline(fb, in_x, in_y, in_w, in_h, P_COL_IN_BORD);

    int inner_w = in_w - 8;
    if (inner_w < 4) inner_w = 4;

    int cur_px = poz_text_prefix_width_utf8(c->buf, c->cur);
    int scroll_px = 0;
    if (cur_px > inner_w) scroll_px = cur_px - inner_w;

    int tx = in_x + 4 - scroll_px;
    int ty = in_y + (in_h - lh) / 2;
    if (ty < in_y + 1) ty = in_y + 1;

    poz_draw_text_utf8(fb, tx, ty, c->buf, P_COL_TEXT);

    if (show_cursor) {
        int cx = in_x + 4 + (cur_px - scroll_px);
        if (cx >= in_x + 2 && cx < in_x + in_w - 2) {
            poz_draw_rect(fb, cx, in_y + 3, 1, in_h - 6, P_COL_CURSOR);
        }
    }

    uint32_t ok_col  = P_COL_BTN;
    uint32_t can_col = P_COL_BTN;
    if (c->hover_btn == 0) ok_col  = c->pressed_btn == 0 ? P_COL_BTN_PRS : P_COL_BTN_HOV;
    if (c->hover_btn == 1) can_col = c->pressed_btn == 1 ? P_COL_BTN_PRS : P_COL_BTN_HOV;

    int btn_ty = c->ok_y + (PBTN_H - lh) / 2;
    if (btn_ty < c->ok_y + 1) btn_ty = c->ok_y + 1;

    poz_draw_rect(fb, c->ok_x, c->ok_y, PBTN_W, PBTN_H, ok_col);
    poz_draw_rect_outline(fb, c->ok_x, c->ok_y, PBTN_W, PBTN_H, P_COL_BORDER);
    {
        int lbl_w = poz_text_width_utf8("OK");
        int lx = c->ok_x + (PBTN_W - lbl_w) / 2;
        if (lx < c->ok_x + 2) lx = c->ok_x + 2;
        poz_draw_text_utf8_clipped(fb, lx, btn_ty, PBTN_W - 4, "OK", P_COL_TEXT);
    }

    poz_draw_rect(fb, c->can_x, c->can_y, PBTN_W, PBTN_H, can_col);
    poz_draw_rect_outline(fb, c->can_x, c->can_y, PBTN_W, PBTN_H, P_COL_BORDER);
    {
        int lbl_w = poz_text_width_utf8("Cancel");
        int lx = c->can_x + (PBTN_W - lbl_w) / 2;
        if (lx < c->can_x + 2) lx = c->can_x + 2;
        poz_draw_text_utf8_clipped(fb, lx, btn_ty, PBTN_W - 4, "Cancel", P_COL_TEXT);
    }
}

static int hit_btn(int mx, int my, int x, int y) {
    return (mx >= x && mx < x + PBTN_W && my >= y && my < y + PBTN_H) ? 1 : 0;
}

char* poz_dialog_prompt(int parent_window_id,
                        const char* title, const char* initial) {
    pozwin_t w;
    int r = pozwin_create(&w, title ? title : "Input",
                          parent_window_id, 220, 200, PDLG_W, PDLG_H);
    if (r != 0) return NULL;

    prompt_ctx_t c;
    poz_memset(&c, 0, sizeof(c));
    if (initial) {
        int l = (int)poz_strlen(initial);
        if (l > P_INPUT_MAX) l = P_INPUT_MAX;
        for (int i = 0; i < l; i++) c.buf[i] = initial[i];
        c.buf[l] = '\0';
        c.len = l;
        c.cur = l;
    }
    c.hover_btn = -1;
    c.pressed_btn = -1;
    c.ok_x  = (int)w.client_width / 2 - PBTN_W - 8;
    c.ok_y  = (int)w.client_height - PBTN_H - PPAD;
    c.can_x = (int)w.client_width / 2 + 8;
    c.can_y = c.ok_y;

    int show_cursor = 1;
    uint32_t blink_at = pozitron_get_ticks();

    char* out = NULL;
    int result = 0;

    for (;;) {
        int need = 0;

        window_info_t win_info;
        if (pozitron_get_window_info(w.window_id, &win_info) != 0) {
            result = 0;
            goto done;
        }

        uint32_t now = pozitron_get_ticks();
        if (now - blink_at >= 50) {
            show_cursor = !show_cursor;
            blink_at = now;
            need = 1;
        }

        input_event_t ie;
        while (pozitron_poll_input(w.window_id, &ie)) {
            if (ie.type == POZ_EVENT_MOUSE_MOVE) {
                int hb = -1;
                if (hit_btn(ie.mouse.x, ie.mouse.y, c.ok_x,  c.ok_y))  hb = 0;
                else if (hit_btn(ie.mouse.x, ie.mouse.y, c.can_x, c.can_y)) hb = 1;
                if (hb != c.hover_btn) { c.hover_btn = hb; need = 1; }
            }
            else if (ie.type == POZ_EVENT_MOUSE_BUTTON) {
                if (pozwin_left(ie.mouse.buttons)) {
                    if (c.hover_btn >= 0) {
                        c.pressed_btn = c.hover_btn;
                        need = 1;
                    }
                } else {
                    if (c.pressed_btn >= 0) {
                        if (c.pressed_btn == 0) { result = 1; goto done; }
                        if (c.pressed_btn == 1) { result = 0; goto done; }
                    }
                    c.pressed_btn = -1;
                    need = 1;
                }
            }
            else if (ie.type == POZ_EVENT_KEY_DOWN) {
                uint8_t  k  = ie.key.scancode;
                uint32_t cp = ie.key.codepoint;
                if (k == POZ_KEY_ENTER)  { result = 1; goto done; }
                if (k == POZ_KEY_ESC)    { result = 0; goto done; }
                if (k == POZ_KEY_BACKSPACE) {
                    if (c.cur > 0) {
                        for (int i = c.cur - 1; i < c.len - 1; i++)
                            c.buf[i] = c.buf[i + 1];
                        c.len--;
                        c.cur--;
                        c.buf[c.len] = '\0';
                        need = 1;
                    }
                }
                else if (k == POZ_KEY_LEFT)  { if (c.cur > 0) { c.cur--; need = 1; } }
                else if (k == POZ_KEY_RIGHT) { if (c.cur < c.len) { c.cur++; need = 1; } }
                else if (k == POZ_KEY_HOME)  { c.cur = 0; need = 1; }
                else if (k == POZ_KEY_END)   { c.cur = c.len; need = 1; }
                else if (cp >= 0x20 && cp != 0x7F) {
                    char bytes[4];
                    int n = poz_utf8_encode(cp, bytes);
                    if (n > 0 && c.len + n <= P_INPUT_MAX) {
                        for (int i = c.len; i > c.cur; i--) c.buf[i] = c.buf[i - 1];
                        for (int b = 0; b < n; b++) {
                            for (int i = c.len + b; i > c.cur + b; i--)
                                c.buf[i] = c.buf[i - 1];
                            c.buf[c.cur + b] = bytes[b];
                        }
                        c.len += n;
                        c.cur += n;
                        c.buf[c.len] = '\0';
                        need = 1;
                    }
                }
            }
        }

        if (need) {
            prompt_draw(&w, &c, show_cursor);
            pozwin_blit(&w);
        }
        pozitron_msleep(16);
    }

done:
    if (result && c.len > 0) {
        out = (char*)pozitron_malloc((uint32_t)c.len + 1);
        if (out) {
            for (int i = 0; i < c.len; i++) out[i] = c.buf[i];
            out[c.len] = '\0';
        }
    }
    if (w.window_id > 0) {
        window_info_t win_info;
        if (pozitron_get_window_info(w.window_id, &win_info) == 0) {
            pozitron_dialog_close(w.window_id, &result, sizeof(int));
        }
        w.window_id = -1;
    }
    poz_fb_free(&w.fb);
    return out;
}