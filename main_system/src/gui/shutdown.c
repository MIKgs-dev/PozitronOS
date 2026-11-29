#include "gui/gui.h"
#include "drivers/vesa.h"
#include "drivers/serial.h"
#include "drivers/power.h"
#include "kernel/memory.h"
#include "kernel/task.h"
#include "kernel/auth.h"
#include "kernel/lang.h"
#include "kernel/fs_opbuf.h"
#include "kernel/callout.h"
#include "fs/vfs.h"
#include "drivers/disk.h"
#include "drivers/timer.h"
#include "gui/icon.h"
#include "gui/font.h"
#include "lib/string.h"
#include <stddef.h>

extern uint8_t start_menu_is_visible(void);
extern void start_menu_close(void);
extern void taskbar_remove_window(Window* window);

Window* original_windows[64];
uint32_t original_window_count = 0;

uint8_t shutdown_state = SHUTDOWN_STATE_IDLE;
uint8_t darken_level = 0;
uint8_t shutdown_immediate = 0;
uint8_t selected_action = 0;

#define SHUTDOWN_DIM_TARGET 50

static Window* shutdown_dialog = NULL;
static Window* prep_window = NULL;

static uint32_t prep_start_tick = 0;
static uint32_t prep_phase_tick = 0;
static uint32_t prep_phase = 0;
static uint8_t  prep_closing_sent = 0;
static uint32_t prep_close_sent_tick = 0;

static icon_t* prep_icon = NULL;
static const char* prep_status_key = "shutdown.status.wait_apps";
static uint32_t prep_progress_offset = 0;
static uint32_t prep_last_progress_tick = 0;

static uint8_t g_power_button_origin = 0;

#define PREP_MIN_TICKS               500
#define PREP_CLOSE_TIMEOUT_TICK      3000
#define PREP_ICON_W                  80
#define PREP_ICON_H                  44
#define PREP_WINDOW_W                400
#define PREP_WINDOW_H                200
#define PREP_PROGRESS_STEP           6
#define PREP_PROGRESS_INTERVAL_TICKS 2
#define PREP_PROGRESS_CHUNK_DIV      6
#define PREP_PROGRESS_CHUNK_MIN      24

#define PREP_PHASE_WAIT_APPS       0
#define PREP_PHASE_SAVE_LAST_USER  1
#define PREP_PHASE_SYNC            2
#define PREP_PHASE_UMOUNT_MNT      3
#define PREP_PHASE_UMOUNT_ROOT     4
#define PREP_PHASE_FINALIZE        5
#define PREP_PHASE_DONE            6

void hide_all_windows(void) {
    original_window_count = 0;
    Window* window = gui_state.first_window;
    while (window && original_window_count < 64) {
        if (IS_VALID_WINDOW_PTR(window) && window->visible) {
            original_windows[original_window_count] = window;
            original_window_count++;
            window->visible = 0;
            window->needs_redraw = 1;
        }
        window = window->next;
    }
    if (start_menu_is_visible()) start_menu_close();
}

static void restore_all_windows(void) {
    for (uint32_t i = 0; i < original_window_count; i++) {
        Window* window = original_windows[i];
        if (IS_VALID_WINDOW_PTR(window)) {
            window->visible = 1;
            window->needs_redraw = 1;
        }
    }
    original_window_count = 0;
}

void render_darken_effect(void) {
    if (shutdown_state == SHUTDOWN_STATE_IDLE || darken_level == 0) return;
    uint32_t screen_width = vesa_get_width();
    uint32_t screen_height = vesa_get_height();
    uint32_t* back_buffer = vesa_get_back_buffer();
    if (!back_buffer) return;
    uint32_t total = screen_width * screen_height;
    uint32_t level = darken_level;
    if (level > 100) level = 100;
    uint32_t keep = 255 - (level * 255) / 100;
    for (uint32_t i = 0; i < total; i++) {
        uint32_t c = back_buffer[i];
        uint32_t r = ((c >> 16) & 0xFF) * keep / 255;
        uint32_t g = ((c >>  8) & 0xFF) * keep / 255;
        uint32_t b = ( c        & 0xFF) * keep / 255;
        back_buffer[i] = (r << 16) | (g << 8) | b;
    }
    vesa_mark_dirty_all();
}

void render_prepare_window(void) {
    if (shutdown_state != SHUTDOWN_STATE_PREPARING) return;
    if (!prep_window || !IS_VALID_WINDOW_PTR(prep_window)) return;
    if (!prep_window->visible) return;

    Window* w = prep_window;

    vesa_draw_rect(w->x, w->y, w->width, w->height, WINDOW_BG_COLOR);

    if (w->has_titlebar) {
        vesa_draw_rect(w->x, w->y, w->width, w->title_height, WINDOW_TITLE_ACTIVE);

        if (w->title) {
            pfont_t* pf = (pfont_t*)font_active_for_size(16);
            if (pf) {
                int lh = (int)font_line_height(pf);
                int ty = w->y + (int)(w->title_height - lh) / 2;
                font_draw_active(w->x + 8, (uint32_t)ty, w->title, 16, WINDOW_TITLE_TEXT_ACTIVE);
            } else {
                uint32_t tx = w->x + 8;
                uint32_t ty = w->y + (w->title_height - 16) / 2;
                vesa_draw_text(tx, ty, w->title, WINDOW_TITLE_TEXT_ACTIVE, WINDOW_TITLE_ACTIVE);
            }
        }
    }

    vesa_draw_rect(w->x, w->y, w->width, 1, WINDOW_BORDER_COLOR);
    vesa_draw_rect(w->x, w->y + w->height - 1, w->width, 1, WINDOW_BORDER_COLOR);
    vesa_draw_rect(w->x, w->y, 1, w->height, WINDOW_BORDER_COLOR);
    vesa_draw_rect(w->x + w->width - 1, w->y, 1, w->height, WINDOW_BORDER_COLOR);

    uint32_t cx = w->x;
    uint32_t cy = w->y + w->title_height;
    uint32_t cw = w->width;

    if (prep_icon) {
        uint32_t ix = cx + 12;
        uint32_t iy = cy + 10;
        uint32_t iw = PREP_ICON_W;
        uint32_t ih = PREP_ICON_H;

        uint32_t tmp_size = iw * ih;
        uint32_t* tmp = (uint32_t*)kmalloc(tmp_size * sizeof(uint32_t));
        if (tmp) {
            uint32_t sw = (uint32_t)prep_icon->width;
            uint32_t sh = (uint32_t)prep_icon->height;
            for (uint32_t row = 0; row < ih; row++) {
                uint32_t sy = row * sh / ih;
                if (sy >= sh) sy = sh - 1;
                for (uint32_t col = 0; col < iw; col++) {
                    uint32_t sx = col * sw / iw;
                    if (sx >= sw) sx = sw - 1;
                    tmp[row * iw + col] = prep_icon->pixels[sy * sw + sx];
                }
            }
            vesa_blit_alpha(ix, iy, tmp, iw, ih);
            kfree(tmp);
        }
    }

    uint32_t pb_x = cx + 20;
    uint32_t pb_y = cy + 64;
    uint32_t pb_w = cw - 40;
    uint32_t pb_h = 18;
    uint32_t pb_border = 0x808080;
    uint32_t pb_bg = PROGRESSBAR_BG_COLOR;
    uint32_t pb_fill = PROGRESSBAR_FILL_COLOR;

    vesa_draw_rect(pb_x, pb_y, pb_w, pb_h, pb_bg);
    vesa_draw_rect(pb_x, pb_y, pb_w, 1, pb_border);
    vesa_draw_rect(pb_x, pb_y + pb_h - 1, pb_w, 1, pb_border);
    vesa_draw_rect(pb_x, pb_y, 1, pb_h, pb_border);
    vesa_draw_rect(pb_x + pb_w - 1, pb_y, 1, pb_h, pb_border);

    if (pb_w > 2 && pb_h > 2) {
        uint32_t inner_x = pb_x + 1;
        uint32_t inner_y = pb_y + 1;
        uint32_t inner_w = pb_w - 2;
        uint32_t inner_h = pb_h - 2;

        if (inner_w > 0 && inner_h > 0) {
            uint32_t chunk_w = inner_w / PREP_PROGRESS_CHUNK_DIV;
            if (chunk_w < PREP_PROGRESS_CHUNK_MIN) chunk_w = PREP_PROGRESS_CHUNK_MIN;
            if (chunk_w > inner_w) chunk_w = inner_w;

            int32_t pos = (int32_t)(prep_progress_offset % inner_w);
            int32_t chunk_x1 = (int32_t)inner_x + pos;
            int32_t chunk_x2 = chunk_x1 - (int32_t)inner_w;
            int32_t xs[2] = { chunk_x1, chunk_x2 };

            for (int k = 0; k < 2; k++) {
                int32_t cx_start = xs[k];
                int32_t cx_end = cx_start + (int32_t)chunk_w;
                if (cx_end <= (int32_t)inner_x) continue;
                if (cx_start >= (int32_t)(inner_x + inner_w)) continue;
                int32_t vis_start = cx_start < (int32_t)inner_x ? (int32_t)inner_x : cx_start;
                int32_t vis_end = cx_end > (int32_t)(inner_x + inner_w) ? (int32_t)(inner_x + inner_w) : cx_end;
                if (vis_end > vis_start) {
                    vesa_draw_rect((uint32_t)vis_start, inner_y,
                                   (uint32_t)(vis_end - vis_start), inner_h, pb_fill);
                }
            }
        }
    }

    {
        const char* status = L(prep_status_key);
        pfont_t* pf = (pfont_t*)font_active_for_size(16);
        if (pf) {
            int lh = (int)font_line_height(pf);
            int sw = font_measure_text(pf, status);
            int sx = (int)cx + ((int)cw - sw) / 2;
            int sy = (int)cy + 105;
            if (sx < (int)cx + 2) sx = (int)cx + 2;
            font_draw_active((uint32_t)sx, (uint32_t)sy, status, 16, 0x000000);
        } else {
            uint32_t text_y = cy + 105;
            uint32_t text_len = gui_strlen(status);
            uint32_t text_x = cx + (cw - text_len * 8) / 2;
            vesa_draw_text(text_x, text_y, status, 0x000000, WINDOW_BG_COLOR);
        }
    }

    vesa_mark_dirty(w->x - 5, w->y - 5, w->width + 10, w->height + 10);
}

static uint32_t get_darken_target(void) {
    switch (shutdown_state) {
        case SHUTDOWN_STATE_DIALOG:    return SHUTDOWN_DIM_TARGET;
        case SHUTDOWN_STATE_PREPARING: return SHUTDOWN_DIM_TARGET;
        case SHUTDOWN_STATE_CANCELING: return 0;
        case SHUTDOWN_STATE_CONFIRMING:return 100;
        case SHUTDOWN_STATE_IDLE:
        default:                       return 0;
    }
}

void update_shutdown_animation(void) {
    if (shutdown_state == SHUTDOWN_STATE_IDLE) return;

    static uint32_t last_update = 0;
    uint32_t current_time = timer_get_ticks();
    if (current_time - last_update < 5) return;
    last_update = current_time;

    uint32_t target = get_darken_target();

    if (darken_level < target) {
        uint32_t step = 2;
        if (darken_level + step > target) darken_level = (uint8_t)target;
        else                              darken_level = (uint8_t)(darken_level + step);
    } else if (darken_level > target) {
        if (darken_level >= 8) darken_level -= 8;
        else                   darken_level = 0;
        if (darken_level < target) darken_level = (uint8_t)target;
    }

    if (shutdown_state == SHUTDOWN_STATE_CANCELING) {
        if (darken_level == 0) {
            serial_puts("[SHUTDOWN] Cancel complete, restoring system...\n");
            restore_all_windows();
            shutdown_state = SHUTDOWN_STATE_IDLE;
            shutdown_dialog = NULL;
            if (gui_state.first_window) {
                gui_state.focused_window = gui_state.first_window;
                gui_state.first_window->focused = 1;
            }
            gui_force_redraw();
            vesa_mark_dirty_all();
        }
        return;
    }

    if (shutdown_state == SHUTDOWN_STATE_CONFIRMING) {
        if (darken_level >= 100 && !shutdown_immediate) {
            shutdown_immediate = 1;
            serial_puts("[SHUTDOWN] Complete black - calling action\n");
            for (int i = 0; i < 1000000; i++) asm volatile("nop");
            asm volatile("cli");
            if (selected_action == 1) shutdown_computer();
            else if (selected_action == 2) sys_acpi_reboot();
        }
    }
}

static void shutdown_cancel_callback(Widget* button, void* userdata) {
    (void)button;
    serial_puts("[SHUTDOWN] Cancelling shutdown\n");
    if (shutdown_state != SHUTDOWN_STATE_DIALOG) return;
    Window* dialog = (Window*)userdata;
    if (dialog && IS_VALID_WINDOW_PTR(dialog)) {
        wm_destroy_window(dialog);
        shutdown_dialog = NULL;
    }
    g_power_button_origin = 0;
    shutdown_state = SHUTDOWN_STATE_CANCELING;
}

void show_verification_dialog(void);

static void power_options_callback(Widget* button, void* userdata) {
    (void)button;
    uint32_t action = (uint32_t)userdata;
    if (action == 0) { shutdown_cancel_callback(button, shutdown_dialog); return; }
    selected_action = action;
    show_verification_dialog();
}

static void verification_back_callback(Widget* button, void* userdata) {
    (void)button;
    (void)userdata;
    if (g_power_button_origin) {
        g_power_button_origin = 0;
        if (shutdown_dialog && IS_VALID_WINDOW_PTR(shutdown_dialog)) {
            wm_destroy_window(shutdown_dialog);
            shutdown_dialog = NULL;
        }
        shutdown_state = SHUTDOWN_STATE_CANCELING;
        return;
    }
    shutdown_dialog_callback(NULL, NULL);
}

static void shutdown_confirm_callback(Widget* button, void* userdata) {
    (void)button;
    (void)userdata;
    if (shutdown_state != SHUTDOWN_STATE_DIALOG) return;
    if (shutdown_dialog && IS_VALID_WINDOW_PTR(shutdown_dialog)) {
        wm_destroy_window(shutdown_dialog);
        shutdown_dialog = NULL;
    }
    g_power_button_origin = 0;
    shutdown_prepare_begin();
}

void show_verification_dialog(void) {
    if (shutdown_dialog && IS_VALID_WINDOW_PTR(shutdown_dialog)) {
        wm_destroy_window(shutdown_dialog);
        shutdown_dialog = NULL;
    }

    uint32_t screen_width = vesa_get_width();
    uint32_t screen_height = vesa_get_height();

    uint32_t dialog_width = 400;
    uint32_t dialog_height = 150;
    uint32_t dialog_x = (screen_width - dialog_width) / 2;
    uint32_t dialog_y = (screen_height - dialog_height) / 2 - 50;

    shutdown_dialog = wm_create_window(L("shutdown.verification"),
                                      dialog_x, dialog_y,
                                      dialog_width, dialog_height,
                                      WINDOW_HAS_TITLE);
    if (!shutdown_dialog) return;

    shutdown_dialog->closable = 0;
    shutdown_dialog->minimizable = 0;
    shutdown_dialog->maximizable = 0;
    shutdown_dialog->in_taskbar = 0;
    shutdown_dialog->has_titlebar = 1;
    shutdown_dialog->title_height = 25;
    shutdown_dialog->visible = 1;
    shutdown_dialog->focused = 1;
    shutdown_dialog->needs_redraw = 1;

    if (selected_action == 1) {
        wg_create_label(shutdown_dialog, L("shutdown.confirm_shutdown_1"), 0.24f, 0.25f);
        wg_create_label(shutdown_dialog, L("shutdown.confirm_shutdown_2"), 0.23f, 0.45f);
    } else {
        wg_create_label(shutdown_dialog, L("shutdown.confirm_reboot_1"), 0.24f, 0.25f);
        wg_create_label(shutdown_dialog, L("shutdown.confirm_reboot_2"), 0.25f, 0.45f);
    }

    wg_create_button(shutdown_dialog, L("shutdown.btn.yes"), 0.25f, 0.70f, 0.2f, 0.2f, shutdown_confirm_callback, NULL);
    wg_create_button(shutdown_dialog, L("shutdown.btn.no"),  0.55f, 0.70f, 0.2f, 0.2f, verification_back_callback, NULL);

    wm_focus_window(shutdown_dialog);
    taskbar_remove_window(shutdown_dialog);
}

void shutdown_dialog_callback(Widget* button, void* userdata) {
    (void)button;
    (void)userdata;
    if (shutdown_state != SHUTDOWN_STATE_IDLE && shutdown_state != SHUTDOWN_STATE_DIALOG) return;
    g_power_button_origin = 0;

    if (shutdown_state == SHUTDOWN_STATE_IDLE) {
        darken_level = 0;
        shutdown_immediate = 0;
        original_window_count = 0;
    } else {
        if (shutdown_dialog && IS_VALID_WINDOW_PTR(shutdown_dialog)) {
            wm_destroy_window(shutdown_dialog);
            shutdown_dialog = NULL;
        }
    }

    uint32_t screen_width = vesa_get_width();
    uint32_t screen_height = vesa_get_height();

    uint32_t dialog_width = 400;
    uint32_t dialog_height = 150;
    uint32_t dialog_x = (screen_width - dialog_width) / 2;
    uint32_t dialog_y = (screen_height - dialog_height) / 2 - 50;

    shutdown_dialog = wm_create_window(L("shutdown.power_options"),
                                      dialog_x, dialog_y,
                                      dialog_width, dialog_height,
                                      WINDOW_HAS_TITLE);
    if (!shutdown_dialog) {
        restore_all_windows();
        shutdown_state = SHUTDOWN_STATE_IDLE;
        return;
    }

    shutdown_dialog->closable = 0;
    shutdown_dialog->minimizable = 0;
    shutdown_dialog->maximizable = 0;
    shutdown_dialog->in_taskbar = 0;
    shutdown_dialog->has_titlebar = 1;
    shutdown_dialog->title_height = 25;
    shutdown_dialog->visible = 1;
    shutdown_dialog->focused = 1;
    shutdown_dialog->needs_redraw = 1;

    wg_create_label(shutdown_dialog, L("shutdown.select_action"), 0.28f, 0.30f);

    wg_create_button(shutdown_dialog, L("shutdown.btn.shutdown"), 0.08f, 0.65f, 0.26f, 0.2f, power_options_callback, (void*)1);
    wg_create_button(shutdown_dialog, L("shutdown.btn.reboot"),   0.37f, 0.65f, 0.26f, 0.2f, power_options_callback, (void*)2);
    wg_create_button(shutdown_dialog, L("shutdown.btn.return"),   0.66f, 0.65f, 0.26f, 0.2f, power_options_callback, (void*)0);

    wm_focus_window(shutdown_dialog);
    taskbar_remove_window(shutdown_dialog);

    shutdown_state = SHUTDOWN_STATE_DIALOG;
}

uint8_t is_shutdown_mode_active(void) {
    return shutdown_state != SHUTDOWN_STATE_IDLE;
}

Window* get_shutdown_dialog(void) {
    if (shutdown_state == SHUTDOWN_STATE_DIALOG) return shutdown_dialog;
    if (shutdown_state == SHUTDOWN_STATE_PREPARING) return prep_window;
    return NULL;
}

uint8_t shutdown_is_preparing(void) {
    return shutdown_state == SHUTDOWN_STATE_PREPARING;
}

static void prep_set_status_key(const char* key) {
    if (!key) return;
    prep_status_key = key;
    if (prep_window) prep_window->needs_redraw = 1;
}

void shutdown_prepare_begin(void) {
    uint32_t screen_width = vesa_get_width();
    uint32_t screen_height = vesa_get_height();

    uint32_t dialog_width = PREP_WINDOW_W;
    uint32_t dialog_height = PREP_WINDOW_H;
    uint32_t dialog_x = (screen_width - dialog_width) / 2;
    uint32_t base_y = (screen_height - 150) / 2 - 50;
    uint32_t dialog_y = base_y;

    prep_start_tick = timer_get_ticks();
    prep_phase_tick = prep_start_tick;
    prep_phase = PREP_PHASE_WAIT_APPS;
    prep_closing_sent = 0;
    prep_close_sent_tick = 0;
    prep_progress_offset = 0;
    prep_last_progress_tick = timer_get_ticks();

    const char* title = (selected_action == 2)
        ? L("shutdown.preparing_reboot")
        : L("shutdown.preparing_shutdown");
    prep_window = wm_create_window(title,
                                   dialog_x, dialog_y,
                                   dialog_width, dialog_height,
                                   WINDOW_HAS_TITLE);
    if (!prep_window) {
        shutdown_state = SHUTDOWN_STATE_CONFIRMING;
        return;
    }

    prep_window->closable = 0;
    prep_window->minimizable = 0;
    prep_window->maximizable = 0;
    prep_window->movable = 0;
    prep_window->in_taskbar = 0;
    prep_window->has_titlebar = 1;
    prep_window->title_height = 25;
    prep_window->visible = 1;
    prep_window->focused = 1;
    prep_window->needs_redraw = 1;

    if (!prep_icon) {
        prep_icon = icon_load("/PozitronOS/SysFiles/icons/box_icon.bmp");
        if (!prep_icon) serial_puts("[SHUTDOWN] box_icon.bmp failed to load\n");
    }

    prep_set_status_key("shutdown.status.wait_apps");

    wm_focus_window(prep_window);
    taskbar_remove_window(prep_window);

    shutdown_state = SHUTDOWN_STATE_PREPARING;
}

static int any_user_process_alive(void) {
    task_t* head = task_list_head;
    if (!head) return 0;
    task_t* curr = head;
    do {
        if (curr->id != 0 && curr->state != TASK_STATE_DEAD) return 1;
        curr = curr->next;
    } while (curr != head);
    return 0;
}

static void send_close_requests_to_all(void) {
    Window* w = gui_state.first_window;
    while (w) {
        Window* next = w->next;
        if (IS_VALID_WINDOW_PTR(w) && w->owner_pid != 0 && w->owner_pid != 0xFFFFFFFF) {
            event_t ev;
            memset(&ev, 0, sizeof(ev));
            ev.type = POZ_EVENT_WINDOW_CLOSE_REQUEST;
            ev.data1 = w->id;
            ev.timestamp = timer_get_ticks();
            wm_post_to_window(w, ev);
        }
        w = next;
    }
}

static int kill_all_user_processes(void) {
    int killed = 0;
    task_t* head = task_list_head;
    if (!head) return 0;
    task_t* curr = head;
    do {
        task_t* next = curr->next;
        if (curr->id != 0 && curr->state != TASK_STATE_DEAD) {
            task_kill_by_pid(curr->id);
            killed++;
        }
        curr = next;
    } while (curr != head);
    return killed;
}

static int collect_mounts(char points[][128], int max_count) {
    int count = 0;
    for (int i = 0; i < max_count; i++) {
        mount_info_t mi;
        if (vfs_get_mount_info((uint32_t)i, &mi) != 0) break;
        int len = 0;
        while (mi.mountpoint[len] && len < 127) { points[count][len] = mi.mountpoint[len]; len++; }
        points[count][len] = '\0';
        count++;
    }
    return count;
}

static void sort_mounts_desc(char points[][128], int count) {
    for (int i = 0; i < count - 1; i++) {
        for (int j = 0; j < count - i - 1; j++) {
            int la = strlen(points[j]);
            int lb = strlen(points[j + 1]);
            if (la < lb) {
                char tmp[128];
                strcpy(tmp, points[j]);
                strcpy(points[j], points[j + 1]);
                strcpy(points[j + 1], tmp);
            }
        }
    }
}

static int is_root_mount(const char* p) {
    return (p[0] == '/' && p[1] == '\0');
}

void shutdown_prepare_step(void) {
    if (shutdown_state != SHUTDOWN_STATE_PREPARING) return;

    uint32_t now = timer_get_ticks();

    if (now - prep_last_progress_tick >= PREP_PROGRESS_INTERVAL_TICKS) {
        prep_progress_offset += PREP_PROGRESS_STEP;
        prep_last_progress_tick = now;
    }

    if (prep_phase == PREP_PHASE_WAIT_APPS) {
        if (!prep_closing_sent) {
            send_close_requests_to_all();
            prep_closing_sent = 1;
            prep_close_sent_tick = now;
            prep_set_status_key("shutdown.status.wait_apps");
        }
        if (!any_user_process_alive()) {
            prep_phase = PREP_PHASE_SAVE_LAST_USER;
            prep_phase_tick = now;
            return;
        }
        if (now - prep_close_sent_tick >= PREP_CLOSE_TIMEOUT_TICK) {
            serial_puts("[SHUTDOWN] Killing unresponsive processes\n");
            kill_all_user_processes();
            prep_close_sent_tick = now;
            prep_closing_sent = 0;
        }
        return;
    }

    if (prep_phase == PREP_PHASE_SAVE_LAST_USER) {
        prep_set_status_key("shutdown.status.saving");
        {
            const char* u = task_get_username();
            uint32_t uid = task_get_uid();
            if (u && u[0] && uid != 0) auth_save_last_user(u);
        }
        prep_phase = PREP_PHASE_SYNC;
        prep_phase_tick = now;
        return;
    }

    if (prep_phase == PREP_PHASE_SYNC) {
        prep_set_status_key("shutdown.status.syncing");
        vfs_superblock_t* root_sb = vfs_get_root_sb();
        if (root_sb && root_sb->sops && root_sb->sops->sync) root_sb->sops->sync(root_sb);
        disk_t* boot_disk = disk_get(0);
        if (boot_disk && boot_disk->flush) boot_disk->flush(boot_disk);
        prep_phase = PREP_PHASE_UMOUNT_MNT;
        prep_phase_tick = now;
        return;
    }

    if (prep_phase == PREP_PHASE_UMOUNT_MNT) {
        prep_set_status_key("shutdown.status.umount_mnt");
        char points[16][128];
        int count = collect_mounts(points, 16);
        sort_mounts_desc(points, count);
        for (int i = 0; i < count; i++) {
            if (is_root_mount(points[i])) continue;
            int r = vfs_umount(points[i]);
            if (r != 0) {
                serial_puts("[SHUTDOWN] umount failed for ");
                serial_puts(points[i]);
                serial_puts(", ignoring\n");
            }
        }
        prep_phase = PREP_PHASE_UMOUNT_ROOT;
        prep_phase_tick = now;
        return;
    }

    if (prep_phase == PREP_PHASE_UMOUNT_ROOT) {
        prep_set_status_key("shutdown.status.umount_root");
        int r = vfs_umount("/");
        if (r != 0) serial_puts("[SHUTDOWN] umount / failed, ignoring\n");
        prep_phase = PREP_PHASE_FINALIZE;
        prep_phase_tick = now;
        return;
    }

    if (prep_phase == PREP_PHASE_FINALIZE) {
        prep_set_status_key("shutdown.status.finalizing");
        fs_opbuf_clear();
        callout_stop_all();
        prep_phase = PREP_PHASE_DONE;
        prep_phase_tick = now;
        return;
    }

    if (prep_phase == PREP_PHASE_DONE) {
        if (now - prep_start_tick < PREP_MIN_TICKS) return;
        if (prep_window) {
            wm_destroy_window(prep_window);
            prep_window = NULL;
        }
        shutdown_immediate = 0;
        shutdown_state = SHUTDOWN_STATE_CONFIRMING;
        return;
    }
}

void force_reset_shutdown_state(void) {
    if (shutdown_state != SHUTDOWN_STATE_IDLE) {
        if (shutdown_dialog && IS_VALID_WINDOW_PTR(shutdown_dialog))
            wm_destroy_window(shutdown_dialog);
        if (prep_window && IS_VALID_WINDOW_PTR(prep_window))
            wm_destroy_window(prep_window);
        restore_all_windows();
        shutdown_state = SHUTDOWN_STATE_IDLE;
        shutdown_dialog = NULL;
        prep_window = NULL;
        darken_level = 0;
        shutdown_immediate = 0;
        g_power_button_origin = 0;
        gui_force_redraw();
        vesa_mark_dirty_all();
    }
}

void shutdown_show_power_confirm(void) {
    if (shutdown_state != SHUTDOWN_STATE_IDLE) return;
    if (shutdown_dialog && IS_VALID_WINDOW_PTR(shutdown_dialog)) return;
    serial_puts("[SHUTDOWN] Power button pressed -> confirmation\n");
    selected_action = 1;
    darken_level = 0;
    shutdown_immediate = 0;
    original_window_count = 0;
    g_power_button_origin = 1;
    show_verification_dialog();
    shutdown_state = SHUTDOWN_STATE_DIALOG;
}

void shutdown_show_reboot_confirm(void) {
    if (shutdown_state != SHUTDOWN_STATE_IDLE) return;
    if (shutdown_dialog && IS_VALID_WINDOW_PTR(shutdown_dialog)) return;
    serial_puts("[SHUTDOWN] Reboot requested -> confirmation\n");
    selected_action = 2;
    darken_level = 0;
    shutdown_immediate = 0;
    original_window_count = 0;
    g_power_button_origin = 1;
    show_verification_dialog();
    shutdown_state = SHUTDOWN_STATE_DIALOG;
}