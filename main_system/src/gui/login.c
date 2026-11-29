#include "gui/login.h"
#include "gui/gui.h"
#include "gui/shutdown.h"
#include "drivers/vesa.h"
#include "drivers/serial.h"
#include "drivers/timer.h"
#include "kernel/auth.h"
#include "kernel/memory.h"
#include "kernel/lang.h"
#include "kernel/keymap.h"
#include "drivers/keyboard.h"
#include "lib/string.h"
#include "lib/mini_printf.h"
#include "lib/bmp.h"

#define AVATAR_SIZE 48
#define AVATAR_X_PAD 16
#define AVATAR_Y_PAD 12
#define DEFAULT_AVATAR_PATH "/PozitronOS/SysFiles/icons/user_default_icon.bmp"

#define POWER_BTN_SIZE        42
#define POWER_BTN_ICON_SIZE   30
#define POWER_BTN_MARGIN      12
#define POWER_BTN_GAP         8
#define POWER_ICON_PATH       "/PozitronOS/SysFiles/icons/power_icon.bmp"
#define RESTART_ICON_PATH     "/PozitronOS/SysFiles/icons/restart_icon.bmp"

static Window* login_window = NULL;
static Widget* avatar_widget = NULL;
static Widget* username_input = NULL;
static Widget* password_input = NULL;
static Widget* login_button = NULL;
static Widget* error_label = NULL;
static Widget* hint_label = NULL;
static uint8_t login_locked = 0;
static uint8_t attempts = 0;
static char current_hint[256];
static char login_result[128];

static uint32_t* g_avatar_pixels = NULL;
static int g_avatar_size = 0;
static char g_avatar_user[64];

static uint32_t* g_power_icon = NULL;
static uint32_t* g_restart_icon = NULL;
static int g_power_btn_x = 0;
static int g_power_btn_y = 0;
static int g_restart_btn_x = 0;
static int g_restart_btn_y = 0;
static uint8_t g_power_hover = 0;
static uint8_t g_power_pressed = 0;
static uint8_t g_restart_hover = 0;
static uint8_t g_restart_pressed = 0;

static int str_len_safe(const char* s) {
    int n = 0;
    if (!s) return 0;
    while (s[n]) n++;
    return n;
}

static void copy_str_safe(char* d, const char* s, int n) {
    if (!d || n <= 0) return;
    int i = 0;
    if (s) { while (s[i] && i < n - 1) { d[i] = s[i]; i++; } }
    d[i] = '\0';
}

static void free_avatar(void) {
    if (g_avatar_pixels) {
        kfree(g_avatar_pixels);
        g_avatar_pixels = NULL;
    }
    g_avatar_size = 0;
    g_avatar_user[0] = '\0';
}

static uint32_t* scale_pixels(const uint32_t* src, int sw, int sh, int dw, int dh) {
    if (!src || sw <= 0 || sh <= 0 || dw <= 0 || dh <= 0) return NULL;
    uint32_t* dst = (uint32_t*)kmalloc((uint32_t)(dw * dh) * sizeof(uint32_t));
    if (!dst) return NULL;
    for (int y = 0; y < dh; y++) {
        int sy = y * sh / dh;
        if (sy >= sh) sy = sh - 1;
        for (int x = 0; x < dw; x++) {
            int sx = x * sw / dw;
            if (sx >= sw) sx = sw - 1;
            dst[y * dw + x] = src[sy * sw + sx];
        }
    }
    return dst;
}

static uint32_t* scale_avatar(const uint32_t* src, int sw, int sh, int dst_size) {
    return scale_pixels(src, sw, sh, dst_size, dst_size);
}

static void load_avatar_for_user(const char* username) {
    if (!username) username = "";
    if (strcmp(g_avatar_user, username) == 0 && (g_avatar_pixels || g_avatar_user[0])) return;

    free_avatar();

    char path[256];
    int pos = 0;
    const char* pfx = "/users/";
    while (*pfx && pos < 200) path[pos++] = *pfx++;
    const char* u = username;
    while (*u && pos < 200) path[pos++] = *u++;
    const char* sfx = "/avatar.bmp";
    while (*sfx && pos < 250) path[pos++] = *sfx++;
    path[pos] = '\0';

    int w = 0, h = 0;
    uint32_t* pixels = NULL;

    if (username[0]) pixels = bmp_load(path, &w, &h);
    if (!pixels) {
        w = 0; h = 0;
        pixels = bmp_load(DEFAULT_AVATAR_PATH, &w, &h);
    }
    if (!pixels) {
        copy_str_safe(g_avatar_user, username, sizeof(g_avatar_user));
        return;
    }

    if (w == AVATAR_SIZE && h == AVATAR_SIZE) {
        g_avatar_pixels = pixels;
        g_avatar_size = AVATAR_SIZE;
    } else {
        uint32_t* scaled = scale_avatar(pixels, w, h, AVATAR_SIZE);
        kfree(pixels);
        if (scaled) {
            g_avatar_pixels = scaled;
            g_avatar_size = AVATAR_SIZE;
        }
    }
    copy_str_safe(g_avatar_user, username, sizeof(g_avatar_user));

    if (avatar_widget) {
        avatar_widget->needs_redraw = 1;
        if (login_window) login_window->needs_redraw = 1;
    }
}

static void avatar_widget_draw(Widget* w) {
    if (!w || !g_avatar_pixels || g_avatar_size <= 0) return;
    int x = (int)w->x;
    int y = (int)w->y;
    vesa_blit_alpha(x, y, g_avatar_pixels, g_avatar_size, g_avatar_size);
    vesa_draw_rect(x, y, g_avatar_size, 1, 0x808080);
    vesa_draw_rect(x, y + g_avatar_size - 1, g_avatar_size, 1, 0x808080);
    vesa_draw_rect(x, y, 1, g_avatar_size, 0x808080);
    vesa_draw_rect(x + g_avatar_size - 1, y, 1, g_avatar_size, 0x808080);
}

static void load_power_icons(void) {
    if (g_power_icon) { kfree(g_power_icon); g_power_icon = NULL; }
    if (g_restart_icon) { kfree(g_restart_icon); g_restart_icon = NULL; }

    int w = 0, h = 0;
    uint32_t* p = bmp_load(POWER_ICON_PATH, &w, &h);
    if (p) {
        if (w == POWER_BTN_ICON_SIZE && h == POWER_BTN_ICON_SIZE) g_power_icon = p;
        else {
            g_power_icon = scale_pixels(p, w, h, POWER_BTN_ICON_SIZE, POWER_BTN_ICON_SIZE);
            kfree(p);
        }
    }
    w = 0; h = 0;
    uint32_t* r = bmp_load(RESTART_ICON_PATH, &w, &h);
    if (r) {
        if (w == POWER_BTN_ICON_SIZE && h == POWER_BTN_ICON_SIZE) g_restart_icon = r;
        else {
            g_restart_icon = scale_pixels(r, w, h, POWER_BTN_ICON_SIZE, POWER_BTN_ICON_SIZE);
            kfree(r);
        }
    }
}

static void free_power_icons(void) {
    if (g_power_icon) { kfree(g_power_icon); g_power_icon = NULL; }
    if (g_restart_icon) { kfree(g_restart_icon); g_restart_icon = NULL; }
}

static void layout_power_buttons(void) {
    int sh = (int)vesa_get_height();
    g_power_btn_x = POWER_BTN_MARGIN;
    g_power_btn_y = sh - POWER_BTN_MARGIN - POWER_BTN_SIZE;
    g_restart_btn_x = g_power_btn_x + POWER_BTN_SIZE + POWER_BTN_GAP;
    g_restart_btn_y = g_power_btn_y;
}

static void draw_power_button(int x, int y, uint8_t hover, uint8_t pressed, uint32_t* icon) {
    uint32_t bg;
    if (pressed)      bg = WINDOW_BUTTON_PRESSED;
    else if (hover)   bg = WINDOW_BUTTON_HOVER;
    else              bg = WINDOW_BUTTON_COLOR;

    vesa_draw_rect((uint32_t)x, (uint32_t)y, POWER_BTN_SIZE, POWER_BTN_SIZE, bg);
    vesa_draw_rect((uint32_t)x, (uint32_t)y, POWER_BTN_SIZE, 1, WINDOW_BORDER_COLOR);
    vesa_draw_rect((uint32_t)x, (uint32_t)(y + POWER_BTN_SIZE - 1), POWER_BTN_SIZE, 1, WINDOW_BORDER_COLOR);
    vesa_draw_rect((uint32_t)x, (uint32_t)y, 1, POWER_BTN_SIZE, WINDOW_BORDER_COLOR);
    vesa_draw_rect((uint32_t)(x + POWER_BTN_SIZE - 1), (uint32_t)y, 1, POWER_BTN_SIZE, WINDOW_BORDER_COLOR);

    if (icon) {
        int ix = x + (POWER_BTN_SIZE - POWER_BTN_ICON_SIZE) / 2;
        int iy = y + (POWER_BTN_SIZE - POWER_BTN_ICON_SIZE) / 2;
        vesa_blit_alpha((uint32_t)ix, (uint32_t)iy, icon, POWER_BTN_ICON_SIZE, POWER_BTN_ICON_SIZE);
    }
}

static void draw_power_buttons(void) {
    if (!login_window || login_window->id == 0) return;
    layout_power_buttons();
    draw_power_button(g_power_btn_x,   g_power_btn_y,   g_power_hover,   g_power_pressed,   g_power_icon);
    draw_power_button(g_restart_btn_x, g_restart_btn_y, g_restart_hover, g_restart_pressed, g_restart_icon);
}

static void mark_power_buttons_dirty(void) {
    layout_power_buttons();
    int sx = g_power_btn_x - 2;
    int sy = g_power_btn_y - 2;
    int ex = g_restart_btn_x + POWER_BTN_SIZE + 2;
    int ey = g_power_btn_y + POWER_BTN_SIZE + 2;
    if (sx < 0) sx = 0;
    if (sy < 0) sy = 0;
    vesa_mark_dirty((uint32_t)sx, (uint32_t)sy,
                    (uint32_t)(ex - sx), (uint32_t)(ey - sy));
}

static void erase_power_buttons(void) {
    layout_power_buttons();
    int sx = g_power_btn_x - 2;
    int sy = g_power_btn_y - 2;
    int ex = g_restart_btn_x + POWER_BTN_SIZE + 2;
    int ey = g_power_btn_y + POWER_BTN_SIZE + 2;
    if (sx < 0) sx = 0;
    if (sy < 0) sy = 0;

    vesa_hide_cursor();

    mark_power_buttons_dirty();

        if (vesa_is_background_cached()) {
        vesa_restore_background_dirty();
    } else {
        vesa_draw_rect((uint32_t)sx, (uint32_t)sy,
                       (uint32_t)(ex - sx), (uint32_t)(ey - sy), 0xC0C0C0);
    }

    if (vesa_is_double_buffer_enabled()) vesa_update_dirty();

    vesa_show_cursor();
    vesa_cursor_update();
}

static int hit_test_power_button(int mx, int my) {
    if (mx >= g_power_btn_x && mx < g_power_btn_x + POWER_BTN_SIZE &&
        my >= g_power_btn_y && my < g_power_btn_y + POWER_BTN_SIZE) return 0;
    if (mx >= g_restart_btn_x && mx < g_restart_btn_x + POWER_BTN_SIZE &&
        my >= g_restart_btn_y && my < g_restart_btn_y + POWER_BTN_SIZE) return 1;
    return -1;
}

static void refresh_login_frame(void) {
    vesa_hide_cursor();
    if (vesa_is_background_cached()) vesa_restore_background_dirty();
    draw_power_buttons();
    mark_power_buttons_dirty();
    // Everything restored from the background cache has to be repainted,
    // otherwise those rects stay blank until the next frame (flicker).
    gui_force_redraw();
    if (login_window) login_window->needs_redraw = 1;
    gui_render();
    vesa_show_cursor();
    vesa_cursor_update();
    if (vesa_is_double_buffer_enabled()) vesa_update_dirty();
}

static void do_login(void) {
    if (login_locked) return;

    char* username = wg_input_get_text(username_input);
    char* password = wg_input_get_text(password_input);

    if (!username || str_len_safe(username) == 0) {
        wg_set_text(error_label, L("login.err.empty_username"));
        return;
    }

    load_avatar_for_user(username);
    wg_set_text(login_button, L("login.verifying"));
    refresh_login_frame();

    auth_status_t status = auth_verify_with_lockout(username, password);

    if (status == AUTH_OK) {
        serial_puts("[LOGIN] Login successful\n");
        copy_str_safe(login_result, username, sizeof(login_result));

        auth_user_t* user = auth_get_user(username);
        if (user) {
            auth_set_current_user(user->username, user->uid, user->gid);
            auth_free_user(user);
        }
        wm_destroy_window(login_window);
        login_window = NULL;
        return;
    }

    attempts++;
    wg_set_text(login_button, L("login.button"));

    switch (status) {
        case AUTH_ERR_USER_NOT_FOUND:
            wg_set_text(error_label, L("login.err.user_not_found"));
            break;
        case AUTH_ERR_WRONG_PASSWORD:
            wg_set_text(error_label, L("login.err.wrong_password"));
            {
                char* hint = auth_get_hint(username);
                if (hint && str_len_safe(hint) > 0) {
                    snprintf(current_hint, sizeof(current_hint),
                             L("login.hint_fmt"), hint);
                    wg_set_text(hint_label, current_hint);
                    kfree(hint);
                }
            }
            break;
        case AUTH_ERR_LOCKED:
            wg_set_text(error_label, L("login.err.locked"));
            login_locked = 1;
            break;
        default:
            wg_set_text(error_label, L("login.err.generic"));
            break;
    }

    wg_input_set_text(password_input, "");
    gui_set_focus(password_input);

    if (attempts >= 5 && !login_locked) {
        login_locked = 1;
        wg_set_text(error_label, L("login.err.attempts_locked"));
        wg_set_text(login_button, L("login.locked"));
    }

    refresh_login_frame();
}

static void on_login_click(Widget* btn, void* userdata) {
    (void)btn;
    (void)userdata;
    do_login();
}

static void on_username_key(Widget* w, event_t* ev) {
    (void)w;
    if (ev->type == EVENT_KEY_PRESS && ev->key.scancode == 0x1C) {
        char* username = wg_input_get_text(username_input);
        if (username && str_len_safe(username) > 0) load_avatar_for_user(username);
        gui_set_focus(password_input);
    }
}

static void on_password_key(Widget* w, event_t* ev) {
    (void)w;
    if (ev->type == EVENT_KEY_PRESS && ev->key.scancode == 0x1C) do_login();
}

char* show_login_screen(const char* prefill_username, const char* autologin_username) {
    if (autologin_username && str_len_safe(autologin_username) > 0) {
        if (auth_is_autologin_enabled(autologin_username)) {
            auth_user_t* user = auth_get_user(autologin_username);
            if (user && !user->disabled && !user->locked) {
                int len = str_len_safe(autologin_username);
                char* result = (char*)kmalloc(len + 1);
                if (result) {
                    copy_str_safe(result, autologin_username, len + 1);
                    serial_puts("[LOGIN] Auto-login successful for: ");
                    serial_puts(autologin_username);
                    serial_puts("\n");
                    auth_set_current_user(user->username, user->uid, user->gid);
                    auth_free_user(user);
                    return result;
                }
                auth_free_user(user);
            } else if (user) {
                serial_puts("[LOGIN] Auto-login failed: user is locked or disabled\n");
                auth_set_autologin(autologin_username, 0);
                auth_free_user(user);
            } else {
                serial_puts("[LOGIN] Auto-login failed: user not found\n");
                auth_set_autologin(autologin_username, 0);
            }
        }
    }

    uint32_t screen_width = vesa_get_width();
    uint32_t screen_height = vesa_get_height();

    uint32_t win_width = 400;
    uint32_t win_height = 260;
    uint32_t win_x = (screen_width - win_width) / 2;
    uint32_t win_y = (screen_height - win_height) / 2;

    login_result[0] = '\0';
    login_locked = 0;
    attempts = 0;
    g_power_hover = 0;
    g_power_pressed = 0;
    g_restart_hover = 0;
    g_restart_pressed = 0;
    avatar_widget = NULL;
    free_avatar();

    int window_created = 0;

    login_window = wm_create_window(L("login.title"),
                                    win_x, win_y, win_width, win_height,
                                    WINDOW_HAS_TITLE);
    if (!login_window) return NULL;

    window_created = 1;

    login_window->closable = 0;
    login_window->minimizable = 0;
    login_window->maximizable = 0;
    login_window->movable = 0;
    login_window->in_taskbar = 0;

    avatar_widget = wg_create_label(login_window, "", 0.0f, 0.0f);
    if (avatar_widget) {
        float rel_x = (float)AVATAR_X_PAD / (float)login_window->width;
        float rel_y = ((float)login_window->title_height + (float)AVATAR_Y_PAD)
                      / (float)login_window->height;
        float rel_w = (float)AVATAR_SIZE / (float)login_window->width;
        float rel_h = (float)AVATAR_SIZE / (float)login_window->height;
        wg_set_relative_position(avatar_widget, rel_x, rel_y, rel_w, rel_h);
        avatar_widget->can_focus = 0;
        avatar_widget->draw = avatar_widget_draw;
        avatar_widget->needs_redraw = 1;
    }

    wg_create_label(login_window, L("login.username"), 0.15f, 0.38f);
    username_input = wg_create_input(login_window, 0.40f, 0.36f, 0.50f, 0.08f, "");

    wg_create_label(login_window, L("login.password"), 0.15f, 0.50f);
    password_input = wg_create_input(login_window, 0.40f, 0.48f, 0.50f, 0.08f, "");
    wg_input_set_password_mode(password_input, 1);

    hint_label = wg_create_label_aligned(login_window, "", 0.5f, 0.60f, TEXT_ALIGN_CENTER);
    error_label = wg_create_label_aligned(login_window, "", 0.5f, 0.67f, TEXT_ALIGN_CENTER);

    login_button = wg_create_button(login_window, L("login.button"),
                                    0.35f, 0.78f, 0.30f, 0.12f,
                                    on_login_click, NULL);

    username_input->handle_event = on_username_key;
    password_input->handle_event = on_password_key;

    if (prefill_username && str_len_safe(prefill_username) > 0) {
        wg_input_set_text(username_input, prefill_username);
        gui_set_focus(password_input);
    } else {
        gui_set_focus(username_input);
    }

    load_avatar_for_user(prefill_username ? prefill_username : "");
    load_power_icons();
    layout_power_buttons();

    serial_puts("[LOGIN] Window created\n");

    while (login_window && login_window->id != 0) {
        update_shutdown_animation();
        shutdown_prepare_step();

        event_t event;
        while (event_poll(&event)) {
            uint8_t handled = 0;
            if (!is_shutdown_mode_active()) {
                if (event.type == EVENT_MOUSE_MOVE) {
                    int mx = (int)event.data1;
                    int my = (int)(event.data2 & 0xFFFF);
                    int hit = hit_test_power_button(mx, my);
                    g_power_hover = (hit == 0);
                    g_restart_hover = (hit == 1);
                } else if (event.type == EVENT_MOUSE_CLICK) {
                    uint32_t button = (event.data2 >> 16) & 0xFF;
                    if (button == 0) {
                        int mx = (int)event.data1;
                        int my = (int)(event.data2 & 0xFFFF);
                        int hit = hit_test_power_button(mx, my);
                        if (hit == 0) { g_power_pressed = 1; handled = 1; }
                        else if (hit == 1) { g_restart_pressed = 1; handled = 1; }
                    }
                } else if (event.type == EVENT_MOUSE_RELEASE) {
                    uint32_t button = (event.data2 >> 16) & 0xFF;
                    if (button == 0) {
                        int mx = (int)event.data1;
                        int my = (int)(event.data2 & 0xFFFF);
                        int hit = hit_test_power_button(mx, my);
                        if (g_power_pressed) { handled = 1; g_power_pressed = 0; if (hit == 0) shutdown_show_power_confirm(); }
                        else if (g_restart_pressed) { handled = 1; g_restart_pressed = 0; if (hit == 1) shutdown_show_reboot_confirm(); }
                    }
                }
            }
            if (!handled) gui_handle_event(&event);
        }

        keyboard_process_pending();
        refresh_login_frame();
        asm volatile("hlt");
    }

            if (window_created) {
                erase_power_buttons();
            }

    free_power_icons();
    free_avatar();

    avatar_widget = NULL;
    username_input = NULL;
    password_input = NULL;
    login_button = NULL;
    hint_label = NULL;
    error_label = NULL;

    if (login_result[0]) {
        int len = str_len_safe(login_result);
        char* result = (char*)kmalloc(len + 1);
        if (result) copy_str_safe(result, login_result, len + 1);
        login_result[0] = '\0';
        return result;
    }

    return NULL;
}