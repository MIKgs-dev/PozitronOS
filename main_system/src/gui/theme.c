#include "gui/theme.h"
#include "fs/vfs.h"
#include "kernel/memory.h"
#include "kernel/fs_watch.h"
#include "kernel/notif.h"
#include "drivers/serial.h"
#include "drivers/vesa.h"
#include "gui/gui.h"
#include "lib/string.h"
#include "lib/mini_printf.h"

gui_theme_t g_theme;

static uint32_t g_theme_watch_id = 0;
static char g_active_path[256] = THEME_GLOBAL_PATH;

#define THEME_FILE_MAX_SIZE (64 * 1024)

void theme_set_defaults(void) {
    g_theme.window_bg               = 0xF0F0F0;
    g_theme.window_title            = 0x989898;
    g_theme.window_title_active     = 0x3E3E42;
    g_theme.window_title_text       = 0x000000;
    g_theme.window_title_text_active= 0xFFFFFF;
    g_theme.window_border           = 0xD0D0D0;
    g_theme.window_button           = 0xE1E1E1;
    g_theme.window_button_hover     = 0xD0D0D0;
    g_theme.window_button_pressed   = 0xC0C0C0;

    g_theme.taskbar                 = 0x2D2D30;
    g_theme.taskbar_highlight       = 0x3E3E42;
    g_theme.taskbar_shadow          = 0x252526;
    g_theme.taskbar_text            = 0xF1F1F1;
    g_theme.taskbar_button          = 0x3E3E42;
    g_theme.taskbar_button_hover    = 0x505054;
    g_theme.taskbar_button_active   = 0x505054;

    g_theme.accent                  = 0x989898;
    g_theme.accent_dark             = 0x505054;

    g_theme.slider_track            = 0x808080;
    g_theme.slider_fill             = 0x989898;
    g_theme.slider_handle           = 0xFFFFFF;
    g_theme.checkbox                = 0xFFFFFF;
    g_theme.checkbox_checked        = 0x989898;
    g_theme.progressbar_bg          = 0xCCCCCC;
    g_theme.progressbar_fill        = 0x989898;
    g_theme.progressbar_fill_highlight = 0xB0B0B0;
    g_theme.progressbar_fill_shadow    = 0x707070;
    g_theme.input_bg                = 0xFFFFFF;
    g_theme.input_text              = 0x000000;
    g_theme.input_selection         = 0x989898;
    g_theme.list_bg                 = 0xFFFFFF;
    g_theme.list_text               = 0x000000;
    g_theme.list_selected           = 0x989898;
    g_theme.list_hover              = 0xE0E0E0;
    g_theme.menubar_bg              = 0xE0E0E0;
    g_theme.menubar_text            = 0x000000;
    g_theme.menubar_hover           = 0xC0C0C0;
    g_theme.menubar_active          = 0x989898;
    g_theme.scrollbar_track         = 0xCCCCCC;
    g_theme.scrollbar_handle        = 0x808080;
    g_theme.scrollbar_handle_hover  = 0x606060;
    g_theme.scrollbar_button        = 0xE0E0E0;
}

uint32_t theme_parse_hex(const char* s) {
    if (!s) return 0;
    while (*s == ' ' || *s == '\t') s++;
    if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) s += 2;
    if (s[0] == '#') s++;

    uint32_t v = 0;
    int digits = 0;
    while (digits < 8) {
        char c = s[digits];
        uint32_t nibble;
        if (c >= '0' && c <= '9') nibble = (uint32_t)(c - '0');
        else if (c >= 'a' && c <= 'f') nibble = (uint32_t)(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F') nibble = (uint32_t)(c - 'A' + 10);
        else break;
        v = (v << 4) | nibble;
        digits++;
    }
    if (digits == 0) return 0;
    return v & 0xFFFFFF;
}

typedef struct {
    const char* key;
    uint32_t* target;
} theme_entry_t;

static void theme_apply_kv(const char* key, const char* value) {
    if (!key || !value) return;

    theme_entry_t table[] = {
        { "window_bg",                 &g_theme.window_bg },
        { "window_title",              &g_theme.window_title },
        { "window_title_active",       &g_theme.window_title_active },
        { "window_title_text",         &g_theme.window_title_text },
        { "window_title_text_active",  &g_theme.window_title_text_active },
        { "window_border",             &g_theme.window_border },
        { "window_button",             &g_theme.window_button },
        { "window_button_hover",       &g_theme.window_button_hover },
        { "window_button_pressed",     &g_theme.window_button_pressed },

        { "taskbar",                   &g_theme.taskbar },
        { "taskbar_highlight",         &g_theme.taskbar_highlight },
        { "taskbar_shadow",            &g_theme.taskbar_shadow },
        { "taskbar_text",              &g_theme.taskbar_text },
        { "taskbar_button",            &g_theme.taskbar_button },
        { "taskbar_button_hover",      &g_theme.taskbar_button_hover },
        { "taskbar_button_active",     &g_theme.taskbar_button_active },

        { "accent",                    &g_theme.accent },
        { "accent_dark",               &g_theme.accent_dark },

        { "slider_track",              &g_theme.slider_track },
        { "slider_fill",               &g_theme.slider_fill },
        { "slider_handle",             &g_theme.slider_handle },
        { "checkbox",                  &g_theme.checkbox },
        { "checkbox_checked",          &g_theme.checkbox_checked },
        { "progressbar_bg",            &g_theme.progressbar_bg },
        { "progressbar_fill",          &g_theme.progressbar_fill },
        { "input_bg",                  &g_theme.input_bg },
        { "input_text",                &g_theme.input_text },
        { "input_selection",           &g_theme.input_selection },
        { "list_bg",                   &g_theme.list_bg },
        { "list_text",                 &g_theme.list_text },
        { "list_selected",             &g_theme.list_selected },
        { "list_hover",                &g_theme.list_hover },
        { "menubar_bg",                &g_theme.menubar_bg },
        { "menubar_text",              &g_theme.menubar_text },
        { "menubar_hover",             &g_theme.menubar_hover },
        { "menubar_active",            &g_theme.menubar_active },
        { "scrollbar_track",           &g_theme.scrollbar_track },
        { "scrollbar_handle",          &g_theme.scrollbar_handle },
        { "scrollbar_handle_hover",    &g_theme.scrollbar_handle_hover },
        { "scrollbar_button",          &g_theme.scrollbar_button },

        { "progressbar_fill_highlight", &g_theme.progressbar_fill_highlight },
        { "progressbar_fill_shadow",    &g_theme.progressbar_fill_shadow },
    };

    uint32_t n = sizeof(table) / sizeof(table[0]);
    for (uint32_t i = 0; i < n; i++) {
        if (strcmp(key, table[i].key) == 0) {
            *(table[i].target) = theme_parse_hex(value);
            return;
        }
    }
}

static void theme_parse_buffer(char* buf, uint32_t len) {
    uint32_t i = 0;
    while (i < len) {
        while (i < len && (buf[i] == '\n' || buf[i] == '\r')) i++;
        if (i >= len) break;

        uint32_t line_start = i;
        while (i < len && buf[i] != '\n' && buf[i] != '\r') i++;
        uint32_t line_end = i;

        if (line_end > line_start) {
            char saved = (line_end < len) ? buf[line_end] : '\0';
            buf[line_end] = '\0';

            char* s = buf + line_start;
            while (*s == ' ' || *s == '\t') s++;
            if (*s != '\0' && *s != '#' && *s != ';') {
                char* eq = strchr(s, '=');
                if (eq) {
                    *eq = '\0';
                    char* ke = eq - 1;
                    while (ke >= s && (*ke == ' ' || *ke == '\t')) { *ke = '\0'; ke--; }
                    char* val = eq + 1;
                    while (*val == ' ' || *val == '\t') val++;
                    theme_apply_kv(s, val);
                }
            }

            if (line_end < len) buf[line_end] = saved;
        }
    }
}

static int theme_parse_file(const char* path) {
    struct vfs_file* f = NULL;
    if (vfs_open(path, FS_O_RDONLY, &f) != 0) {
        return -1;
    }

    vfs_lseek(f, 0, 2);
    uint32_t size = f->f_pos;
    vfs_lseek(f, 0, 0);

    if (size == 0 || size > THEME_FILE_MAX_SIZE) {
        vfs_close(f);
        return -1;
    }

    char* buf = (char*)kmalloc(size + 1);
    if (!buf) {
        vfs_close(f);
        return -1;
    }

    uint32_t br = 0;
    if (vfs_read(f, buf, size, &br) != 0 || br != size) {
        kfree(buf);
        vfs_close(f);
        return -1;
    }
    vfs_close(f);

    buf[size] = '\0';
    theme_parse_buffer(buf, size);
    kfree(buf);
    return 0;
}

static void build_user_theme_path(const char* username, char* out, size_t out_size) {
    if (!username || !username[0]) {
        out[0] = '\0';
        return;
    }
    int pos = 0;
    const char* pfx = "/users/";
    while (*pfx && pos < (int)out_size - 1) out[pos++] = *pfx++;
    const char* u = username;
    while (*u && pos < (int)out_size - 1) out[pos++] = *u++;
    const char* sfx = "/conf/colors.conf";
    while (*sfx && pos < (int)out_size - 1) out[pos++] = *sfx++;
    out[pos] = '\0';
}

void theme_reload(void) {
    theme_set_defaults();

    if (g_active_path[0]) {
        if (theme_parse_file(g_active_path) == 0) {
            serial_puts("[THEME] Loaded ");
            serial_puts(g_active_path);
            serial_puts("\n");
            return;
        }
        serial_puts("[THEME] failed to load ");
        serial_puts(g_active_path);
        serial_puts(", using defaults\n");
    } else {
        serial_puts("[THEME] Loaded (defaults)\n");
    }
}

void theme_init(void) {
    strncpy(g_active_path, THEME_GLOBAL_PATH, sizeof(g_active_path) - 1);
    g_active_path[sizeof(g_active_path) - 1] = '\0';
    theme_reload();
}

void theme_load_for_user(const char* username) {
    char user_path[256];
    build_user_theme_path(username, user_path, sizeof(user_path));

    if (user_path[0]) {
        struct vfs_file* f = NULL;
        if (vfs_open(user_path, FS_O_RDONLY, &f) == 0) {
            vfs_close(f);
            strncpy(g_active_path, user_path, sizeof(g_active_path) - 1);
            g_active_path[sizeof(g_active_path) - 1] = '\0';
            theme_reload();
            return;
        }
    }

    strncpy(g_active_path, THEME_GLOBAL_PATH, sizeof(g_active_path) - 1);
    g_active_path[sizeof(g_active_path) - 1] = '\0';
    theme_reload();
}

const char* theme_get_active_path(void) {
    return g_active_path;
}

static void theme_on_file_changed(const char* path, void* userdata) {
    (void)path;
    (void)userdata;

    serial_puts("[THEME] colors.conf changed, reloading\n");
    theme_reload();

    if (g_active_path[0]) {
        uint32_t new_id = 0;
        if (fs_watch_add_kernel(g_active_path, theme_on_file_changed, NULL, &new_id) == 0) {
            g_theme_watch_id = new_id;
        } else {
            g_theme_watch_id = 0;
        }
    }

    gui_force_redraw();
    vesa_mark_dirty_all();
    notif_info("Theme", "colors.conf reloaded");
}

int theme_watch_register(void) {
    if (g_theme_watch_id) return 0;
    if (!g_active_path[0]) return -1;
    int ret = fs_watch_add_kernel(g_active_path, theme_on_file_changed, NULL,
                                  &g_theme_watch_id);
    if (ret != 0) {
        serial_puts("[THEME] Failed to watch colors.conf\n");
        g_theme_watch_id = 0;
        return -1;
    }
    serial_puts("[THEME] Watching ");
    serial_puts(g_active_path);
    serial_puts(" for changes\n");
    return 0;
}

void theme_watch_unregister(void) {
    if (g_theme_watch_id) {
        fs_watch_remove(g_theme_watch_id);
        g_theme_watch_id = 0;
    }
}