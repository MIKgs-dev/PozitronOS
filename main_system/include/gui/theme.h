#ifndef GUI_THEME_H
#define GUI_THEME_H

#include <stdint.h>

#define THEME_GLOBAL_PATH "/PozitronOS/Sys32/confs/colors.conf"

typedef struct {
    uint32_t window_bg;
    uint32_t window_title;
    uint32_t window_title_active;
    uint32_t window_title_text;
    uint32_t window_title_text_active;
    uint32_t window_border;
    uint32_t window_button;
    uint32_t window_button_hover;
    uint32_t window_button_pressed;

    uint32_t taskbar;
    uint32_t taskbar_highlight;
    uint32_t taskbar_shadow;
    uint32_t taskbar_text;
    uint32_t taskbar_button;
    uint32_t taskbar_button_hover;
    uint32_t taskbar_button_active;

    uint32_t accent;
    uint32_t accent_dark;

    uint32_t slider_track;
    uint32_t slider_fill;
    uint32_t slider_handle;
    uint32_t checkbox;
    uint32_t checkbox_checked;
    uint32_t progressbar_bg;
    uint32_t progressbar_fill;
    uint32_t input_bg;
    uint32_t input_text;
    uint32_t input_selection;
    uint32_t list_bg;
    uint32_t list_text;
    uint32_t list_selected;
    uint32_t list_hover;
    uint32_t menubar_bg;
    uint32_t menubar_text;
    uint32_t menubar_hover;
    uint32_t menubar_active;
    uint32_t scrollbar_track;
    uint32_t scrollbar_handle;
    uint32_t scrollbar_handle_hover;
    uint32_t scrollbar_button;

    uint32_t progressbar_fill_highlight;
    uint32_t progressbar_fill_shadow;
} gui_theme_t;

extern gui_theme_t g_theme;

void theme_set_defaults(void);
void theme_init(void);
void theme_load_for_user(const char* username);
void theme_reload(void);
const char* theme_get_active_path(void);
int  theme_watch_register(void);
void theme_watch_unregister(void);
uint32_t theme_parse_hex(const char* s);

#endif