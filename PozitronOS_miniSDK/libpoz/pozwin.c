#include "pozwin.h"

int pozwin_create(pozwin_t* w, const char* title,
                  int parent_id, int x, int y,
                  uint32_t width, uint32_t height) {
    if (!w) return -1;
    poz_memset(w, 0, sizeof(*w));
    w->parent_id = parent_id;
    w->result = POZWIN_RESULT_CANCEL;

    win_params_t wp;
    wp.title  = title;
    wp.x      = x;
    wp.y      = y;
    wp.width  = width;
    wp.height = height;
    wp.flags  = WINDOW_MOVABLE | WINDOW_HAS_TITLE | WINDOW_NO_TASKBAR;

    w->window_id = pozitron_create_window(&wp);
    if (w->window_id < 0) return -2;

    if (pozitron_enable_canvas(w->window_id) != 0) {
        pozitron_close_window(w->window_id);
        w->window_id = -1;
        return -3;
    }
    pozitron_enable_input(w->window_id, 1);

    window_info_t info;
    if (pozitron_get_window_info(w->window_id, &info) == 0) {
        w->width         = info.width;
        w->height        = info.height;
        w->title_height  = info.title_height;
        w->client_width  = info.client_width;
        w->client_height = info.client_height;
    } else {
        w->width         = width;
        w->height        = height;
        w->title_height  = 20;
        w->client_width  = width;
        w->client_height = height - 20;
    }

    if (poz_fb_alloc(&w->fb, w->client_width, w->client_height) != 0) {
        pozitron_close_window(w->window_id);
        w->window_id = -1;
        return -4;
    }

    if (parent_id > 0) {
        pozitron_window_set_modal(w->window_id, parent_id);
    }
    return 0;
}

int pozwin_destroy(pozwin_t* w) {
    if (!w) return -1;
    if (w->window_id > 0) {
        window_info_t info;
        if (pozitron_get_window_info(w->window_id, &info) == 0) {
            pozitron_dialog_close(w->window_id, &w->result, sizeof(int));
        }
        w->window_id = -1;
    }
    poz_fb_free(&w->fb);
    return 0;
}

void pozwin_blit(pozwin_t* w) {
    if (!w || w->window_id <= 0 || !w->fb.pixels) return;
    pozitron_blit(w->window_id, 0, 0,
                  (int)w->client_width, (int)w->client_height,
                  w->fb.pixels);
    pozitron_flush_window(w->window_id);
}

int pozwin_run_loop(pozwin_t* w) {
    if (!w || w->window_id <= 0) return POZWIN_RESULT_CANCEL;

    while (!w->done) {
        input_event_t ie;
        while (pozitron_poll_input(w->window_id, &ie)) {
            if (ie.type == POZ_EVENT_KEY_DOWN) {
                uint8_t k = ie.key.scancode;
                if (k == POZ_KEY_ESC) {
                    w->result = POZWIN_RESULT_CANCEL;
                    w->done = 1;
                    break;
                }
                if (k == POZ_KEY_ENTER) {
                    w->result = POZWIN_RESULT_OK;
                    w->done = 1;
                    break;
                }
            }
        }

        if (!w->done) {
            pozitron_msleep(16);
        }
    }

    int res = w->result;
    pozitron_dialog_close(w->window_id, &res, sizeof(int));
    w->window_id = -1;
    poz_fb_free(&w->fb);
    return res;
}