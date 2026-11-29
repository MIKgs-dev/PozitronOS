#include "pozdialog.h"
#include "pozwin.h"
#include "pozbmpimg.h"

#define DLG_W 380
#define DLG_H 170
#define BTN_W 80
#define BTN_H 24
#define PAD   12
#define ICON_SIZE 32

#define ICON_INFO_PATH     "/PozitronOS/SysFiles/icons/info_icon.bmp"
#define ICON_WARNING_PATH  "/PozitronOS/SysFiles/icons/warning_icon.bmp"
#define ICON_ERROR_PATH    "/PozitronOS/SysFiles/icons/error_icon.bmp"
#define ICON_QUESTION_PATH "/PozitronOS/SysFiles/icons/question_icon.bmp"

static const uint32_t COL_BG      = 0xF0F0F0;
static const uint32_t COL_TEXT    = 0x202020;
static const uint32_t COL_BTN     = 0xE1E1E1;
static const uint32_t COL_BTN_HOV = 0xD0D0D0;
static const uint32_t COL_BTN_PRS = 0xC0C0C0;
static const uint32_t COL_BORDER  = 0x808080;

static void draw_confirm(pozwin_t* w, const char* message,
                         pozbmp_t* icon_img, int hover_btn, int pressed_btn) {
    if (!w || !w->fb.pixels) return;
    poz_fb_t* fb = &w->fb;
    int bw = (int)w->client_width;
    int bh = (int)w->client_height;

    int lh = poz_font_line_height();
    if (lh <= 0) lh = POZ_FONT_H;

    poz_fb_clear(fb, COL_BG);
    poz_draw_rect(fb, 0, 0, bw, bh, COL_BG);
    poz_draw_rect_outline(fb, 0, 0, bw, bh, COL_BORDER);

    int icon_x = PAD;
    int icon_y = 20;

    if (icon_img && icon_img->pixels) {
        pozbmp_draw(icon_img, fb->pixels, (int)fb->width, (int)fb->height,
                    icon_x, icon_y, ICON_SIZE);
    }

    int ok_x  = bw / 2 - BTN_W - 8;
    int can_x = bw / 2 + 8;
    int by    = bh - BTN_H - PAD;

    uint32_t ok_col  = COL_BTN;
    uint32_t can_col = COL_BTN;
    if (hover_btn == 0) ok_col  = pressed_btn == 0 ? COL_BTN_PRS : COL_BTN_HOV;
    if (hover_btn == 1) can_col = pressed_btn == 1 ? COL_BTN_PRS : COL_BTN_HOV;

    int btn_ty = by + (BTN_H - lh) / 2;
    if (btn_ty < by + 1) btn_ty = by + 1;

    poz_draw_rect(fb, ok_x, by, BTN_W, BTN_H, ok_col);
    poz_draw_rect_outline(fb, ok_x, by, BTN_W, BTN_H, COL_BORDER);
    {
        int lbl_w = poz_text_width_utf8("OK");
        int lx = ok_x + (BTN_W - lbl_w) / 2;
        if (lx < ok_x + 2) lx = ok_x + 2;
        poz_draw_text_utf8_clipped(fb, lx, btn_ty, BTN_W - 4, "OK", COL_TEXT);
    }

    poz_draw_rect(fb, can_x, by, BTN_W, BTN_H, can_col);
    poz_draw_rect_outline(fb, can_x, by, BTN_W, BTN_H, COL_BORDER);
    {
        int lbl_w = poz_text_width_utf8("Cancel");
        int lx = can_x + (BTN_W - lbl_w) / 2;
        if (lx < can_x + 2) lx = can_x + 2;
        poz_draw_text_utf8_clipped(fb, lx, btn_ty, BTN_W - 4, "Cancel", COL_TEXT);
    }

    if (message) {
        int msg_x = PAD + ICON_SIZE + 12;
        int msg_w = bw - msg_x - PAD;
        if (msg_w > 4) {
            poz_draw_text_utf8_clipped(fb, msg_x, 24, msg_w, message, COL_TEXT);
        }
    }
}

int poz_dialog_confirm(int parent_window_id,
                       const char* title, const char* message,
                       int type) {
    if (type < POZ_MSG_INFO || type > POZ_MSG_QUESTION) type = POZ_MSG_INFO;

    pozwin_t w;
    int r = pozwin_create(&w, title ? title : "Confirm",
                          parent_window_id, 200, 180, DLG_W, DLG_H);
    if (r != 0) return 0;

    const char* icon_path = ICON_INFO_PATH;
    if (type == POZ_MSG_WARNING) icon_path = ICON_WARNING_PATH;
    else if (type == POZ_MSG_ERROR) icon_path = ICON_ERROR_PATH;
    else if (type == POZ_MSG_QUESTION) icon_path = ICON_QUESTION_PATH;

    pozbmp_t* icon_img = pozbmp_load(icon_path);

    int btn_ok_x  = (int)w.client_width / 2 - BTN_W - 8;
    int btn_can_x = (int)w.client_width / 2 + 8;
    int btn_y     = (int)w.client_height - BTN_H - PAD;

    int hover_btn  = -1;
    int pressed_btn = -1;
    int result = 0;
    int first_frame = 1;

    for (;;) {
        int need = 0;

        window_info_t info;
        if (pozitron_get_window_info(w.window_id, &info) != 0) {
            result = 0;
            goto done;
        }

        input_event_t ie;
        while (pozitron_poll_input(w.window_id, &ie)) {
            if (ie.type == POZ_EVENT_MOUSE_MOVE) {
                int hb = -1;
                if (ie.mouse.x >= btn_ok_x && ie.mouse.x < btn_ok_x + BTN_W &&
                    ie.mouse.y >= btn_y   && ie.mouse.y < btn_y   + BTN_H) hb = 0;
                else if (ie.mouse.x >= btn_can_x && ie.mouse.x < btn_can_x + BTN_W &&
                         ie.mouse.y >= btn_y   && ie.mouse.y < btn_y   + BTN_H) hb = 1;
                if (hb != hover_btn) { hover_btn = hb; need = 1; }
            }
            else if (ie.type == POZ_EVENT_MOUSE_BUTTON) {
                if (pozwin_left(ie.mouse.buttons)) {
                    if (hover_btn >= 0) {
                        pressed_btn = hover_btn;
                        need = 1;
                    }
                } else {
                    if (pressed_btn >= 0) {
                        if (pressed_btn == 0) { result = 1; goto done; }
                        if (pressed_btn == 1) { result = 0; goto done; }
                    }
                    pressed_btn = -1;
                    need = 1;
                }
            }
            else if (ie.type == POZ_EVENT_KEY_DOWN) {
                uint8_t k = ie.key.scancode;
                if (k == POZ_KEY_ENTER) { result = 1; goto done; }
                if (k == POZ_KEY_ESC)   { result = 0; goto done; }
            }
        }

        if (need || first_frame) {
            draw_confirm(&w, message, icon_img, hover_btn, pressed_btn);
            pozwin_blit(&w);
            first_frame = 0;
        }
        pozitron_msleep(16);
    }

done:
    if (icon_img) {
        pozbmp_free(icon_img);
    }
    if (w.window_id > 0) {
        window_info_t info;
        if (pozitron_get_window_info(w.window_id, &info) == 0) {
            pozitron_dialog_close(w.window_id, &result, sizeof(int));
        }
        w.window_id = -1;
    }
    poz_fb_free(&w.fb);
    return result;
}