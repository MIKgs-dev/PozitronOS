#include "pozdialog.h"
#include "pozwin.h"
#include "pozdialog_filelist.h"

#define SA_W 500
#define SA_H 400
#define SA_FRAME_MS 16

char* poz_dialog_save_as(int parent_window_id,
                         const char* initial_dir,
                         const char* default_name) {
    pozwin_t* w = (pozwin_t*)pozitron_malloc(sizeof(pozwin_t));
    if (!w) return NULL;

    int r = pozwin_create(w, "Save As",
                          parent_window_id, 200, 150, SA_W, SA_H);
    if (r != 0) {
        pozitron_free(w);
        return NULL;
    }

    if (!w->fb.pixels || w->fb.width == 0 || w->fb.height == 0) {
        r = 0;
        pozitron_dialog_close(w->window_id, &r, sizeof(int));
        poz_fb_free(&w->fb);
        pozitron_free(w);
        return NULL;
    }

    pfl_state_t* st = (pfl_state_t*)pozitron_malloc(sizeof(pfl_state_t));
    if (!st) {
        r = 0;
        pozitron_dialog_close(w->window_id, &r, sizeof(int));
        poz_fb_free(&w->fb);
        pozitron_free(w);
        return NULL;
    }
    pfl_init(st, PFL_MODE_SAVE,
             (initial_dir && initial_dir[0]) ? initial_dir : "/",
             default_name,
             w->window_id);
    pfl_subscribe_assoc(st);

    char* out = NULL;
    int result = 0;
    int first_frame = 1;
    int last_hover_x = -1, last_hover_y = -1;
    uint32_t last_click_ticks = 0;
    int last_click_index = -1;
    int mouse_was_down = 0;

    for (;;) {
        int need = 0;

        window_info_t wi;
        if (pozitron_get_window_info(w->window_id, &wi) != 0) {
            result = 0;
            goto done;
        }

        if (!w->fb.pixels || w->fb.width == 0 || w->fb.height == 0) {
            result = 0;
            goto done;
        }

        input_event_t ie;
        while (pozitron_poll_input(w->window_id, &ie)) {
            if (ie.type == POZ_EVENT_FS_CHANGE) {
                if ((int)ie.fs.watch_id == st->watch_dir_id) {
                    if (st->renaming_index < 0) {
                        pfl_load_dir(st, st->path);
                        need = 1;
                    }
                } else if ((int)ie.fs.watch_id == st->watch_assoc_id) {
                    pfl_reload_mime_db();
                    pfl_resubscribe_assoc(st);
                    need = 1;
                }
                continue;
            }

            if (ie.type == POZ_EVENT_MOUSE_MOVE) {
                if (ie.mouse.x != last_hover_x || ie.mouse.y != last_hover_y) {
                    pfl_handle_hover(st, ie.mouse.x, ie.mouse.y);
                    last_hover_x = ie.mouse.x;
                    last_hover_y = ie.mouse.y;
                    need = 1;
                }
            }
            else if (ie.type == POZ_EVENT_MOUSE_BUTTON) {
                if (pozwin_left(ie.mouse.buttons)) {
                    mouse_was_down = 1;
                    int row = -1;
                    int hit = pfl_hit_test(st, ie.mouse.x, ie.mouse.y, &row);
                    pfl_set_pressed(st, hit);
                    need = 1;
                } else {
                    if (mouse_was_down) {
                        mouse_was_down = 0;
                        int row = -1;
                        int hit = pfl_hit_test(st, ie.mouse.x, ie.mouse.y, &row);
                        pfl_clear_pressed(st);

                        uint32_t ts = ie.timestamp;
                        int double_click = 0;
                        if (hit == PFL_HIT_ROW && row == last_click_index &&
                            (ts - last_click_ticks) < 400) {
                            double_click = 1;
                            last_click_index = -1;
                        } else {
                            last_click_index = (hit == PFL_HIT_ROW) ? row : -1;
                            last_click_ticks = ts;
                        }

                        int r2 = pfl_handle_click(st, ie.mouse.x, ie.mouse.y, double_click);
                        if (r2 == 2) { result = 1; goto done; }
                        if (r2 == -1) { result = 0; goto done; }
                        if (r2 == 3) {
                            int tb_hit = pfl_hit_test(st, ie.mouse.x, ie.mouse.y, NULL);
                            if (tb_hit == PFL_HIT_NEWFOLDER)
                                pfl_do_new_folder(st, w->window_id);
                            else if (tb_hit == PFL_HIT_NEWFILE)
                                pfl_do_new_file(st, w->window_id);
                            else if (tb_hit == PFL_HIT_RENAME)
                                pfl_do_rename(st, w->window_id);
                        }
                        need = 1;
                    }
                }
            }
            else if (ie.type == POZ_EVENT_KEY_DOWN) {
                int k = pfl_handle_key(st, ie.key.scancode, ie.key.modifiers,
                                       ie.key.codepoint);
                if (k == 2) { result = 1; goto done; }
                if (k == -1) { result = 0; goto done; }
                need = 1;
            }
        }

        if (need || first_frame) {
            pfl_render(st, &w->fb, 1);
            pozwin_blit(w);
            first_frame = 0;
        }
        pozitron_msleep(SA_FRAME_MS);
    }

done:
    if (result) {
        char path[PFL_PATH_MAX];
        if (pfl_result_path(st, path, sizeof(path)) == 0) {
            int len = 0;
            while (path[len]) len++;
            out = (char*)pozitron_malloc((uint32_t)len + 1);
            if (out) {
                for (int i = 0; i < len; i++) out[i] = path[i];
                out[len] = '\0';
            }
        }
    }
    pfl_shutdown(st);
    pozitron_dialog_close(w->window_id, &result, sizeof(int));
    w->window_id = -1;
    poz_fb_free(&w->fb);
    pozitron_free(st);
    pozitron_free(w);
    return out;
}