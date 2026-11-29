#include "pozdialog_filelist.h"
#include "pozdialog.h"
#include "pozbmpimg.h"

#define UNKNOWN_ICON_PATH "/PozitronOS/SysFiles/icons/unknown_icon.bmp"
#define GLOBAL_CONF_DIR   "/PozitronOS/Sys32/confs"
#define GLOBAL_ASSOC      GLOBAL_CONF_DIR "/associations.conf"
#define MIME_MAX_ENTRIES  64
#define ICON_DISPLAY_SIZE 16

static const uint32_t PFL_COL_BG          = 0xF0F0F0;
static const uint32_t PFL_COL_TEXT        = 0x202020;
static const uint32_t PFL_COL_TEXT_DIM    = 0x707070;
static const uint32_t PFL_COL_BORDER      = 0x808080;
static const uint32_t PFL_COL_LIST_BG     = 0xFFFFFF;
static const uint32_t PFL_COL_ROW_SEL     = 0x989898;
static const uint32_t PFL_COL_ROW_SEL_TXT = 0xFFFFFF;
static const uint32_t PFL_COL_ROW_HOVER   = 0xE6E6FA;
static const uint32_t PFL_COL_ROW_RENAME  = 0xFFFFCC;
static const uint32_t PFL_COL_BTN         = 0xE1E1E1;
static const uint32_t PFL_COL_BTN_HOV     = 0xD0D0D0;
static const uint32_t PFL_COL_BTN_PRS     = 0xC0C0C0;
static const uint32_t PFL_COL_INPUT_BG    = 0xFFFFFF;
static const uint32_t PFL_COL_INPUT_BORD  = 0x606060;
static const uint32_t PFL_COL_INPUT_FOCUS = 0x989898;
static const uint32_t PFL_COL_CURSOR      = 0x000000;
static const uint32_t PFL_COL_SCROLL_TRK  = 0xD0D0D0;
static const uint32_t PFL_COL_SCROLL_HND  = 0x808080;

static char g_assoc_path[256];

typedef struct {
    char ext[32];
    char viewer[256];
    char icon_path[256];
    pozbmp_t* icon;
    int icon_state;
} pfl_mime_t;

static pfl_mime_t g_mime[MIME_MAX_ENTRIES];
static int g_mime_count = 0;
static pozbmp_t* g_unknown_icon = NULL;
static int g_unknown_icon_loaded = 0;

static void pfl_load_unknown_icon(void) {
    if (g_unknown_icon_loaded) return;
    g_unknown_icon_loaded = 1;
    g_unknown_icon = pozbmp_load(UNKNOWN_ICON_PATH);
}

static pozbmp_t* pfl_get_mime_icon(pfl_mime_t* m) {
    if (!m) return NULL;
    if (m->icon_state == 0) {
        m->icon_state = 1;
        if (m->icon_path[0]) {
            m->icon = pozbmp_load(m->icon_path);
        }
        if (!m->icon) {
            pfl_load_unknown_icon();
            m->icon_state = 2;
        }
    }
    if (m->icon) return m->icon;
    pfl_load_unknown_icon();
    return g_unknown_icon;
}

static void pfl_free_all_icons(void) {
    for (int i = 0; i < g_mime_count; i++) {
        if (g_mime[i].icon) {
            pozbmp_free(g_mime[i].icon);
            g_mime[i].icon = NULL;
        }
        g_mime[i].icon_state = 0;
    }
    if (g_unknown_icon) {
        pozbmp_free(g_unknown_icon);
        g_unknown_icon = NULL;
    }
    g_unknown_icon_loaded = 0;
}

static void pfl_build_paths(void) {
    char username[64];
    if (pozitron_get_username(username, sizeof(username)) <= 0) {
        poz_strcpy(username, "Default");
    }
    int pos = 0;
    const char* pfx = "/users/";
    while (*pfx && pos < 200) g_assoc_path[pos++] = *pfx++;
    const char* u = username;
    while (*u && pos < 200) g_assoc_path[pos++] = *u++;
    const char* sfx = "/conf/associations.conf";
    while (*sfx && pos < 255) g_assoc_path[pos++] = *sfx++;
    g_assoc_path[pos] = '\0';

    vfs_stat_t st;
    if (pozitron_vfs_stat(g_assoc_path, &st) != 0) {
        poz_strcpy(g_assoc_path, GLOBAL_ASSOC);
    }
}

static void pfl_load_mime_db(void) {
    pfl_free_all_icons();
    g_mime_count = 0;

    if (!g_assoc_path[0]) return;

    int fd = pozitron_vfs_open(g_assoc_path, O_RDONLY);
    if (fd < 0) return;

    char buf[16384];
    int n = pozitron_vfs_read(fd, buf, sizeof(buf) - 1);
    pozitron_vfs_close(fd);
    if (n <= 0) return;
    buf[n] = '\0';

    char* p = buf;
    while (*p && g_mime_count < MIME_MAX_ENTRIES) {
        while (*p == ' ' || *p == '\t') p++;
        if (*p == '#' || *p == '\n' || *p == '\r' || *p == '\0') {
            while (*p && *p != '\n') p++;
            if (*p) p++;
            continue;
        }

        int i = 0;
        while (*p && *p != ' ' && *p != '\t' && *p != '\n' && *p != '\r' && i < (int)sizeof(g_mime[g_mime_count].ext) - 1)
            g_mime[g_mime_count].ext[i++] = *p++;
        g_mime[g_mime_count].ext[i] = '\0';
        poz_str_tolower(g_mime[g_mime_count].ext);

        while (*p == ' ' || *p == '\t') p++;
        i = 0;
        while (*p && *p != ' ' && *p != '\t' && *p != '\n' && *p != '\r' && i < (int)sizeof(g_mime[g_mime_count].viewer) - 1)
            g_mime[g_mime_count].viewer[i++] = *p++;
        g_mime[g_mime_count].viewer[i] = '\0';
        poz_str_rtrim(g_mime[g_mime_count].viewer);

        while (*p == ' ' || *p == '\t') p++;
        i = 0;
        while (*p && *p != '\n' && *p != '\r' && i < (int)sizeof(g_mime[g_mime_count].icon_path) - 1)
            g_mime[g_mime_count].icon_path[i++] = *p++;
        g_mime[g_mime_count].icon_path[i] = '\0';
        poz_str_rtrim(g_mime[g_mime_count].icon_path);

        g_mime[g_mime_count].icon = NULL;
        g_mime[g_mime_count].icon_state = 0;

        if (g_mime[g_mime_count].ext[0]) g_mime_count++;

        while (*p && *p != '\n') p++;
        if (*p) p++;
    }
}

static pfl_mime_t* pfl_find_mime(const char* ext_lower) {
    if (!ext_lower || !ext_lower[0]) return NULL;
    for (int k = 0; k < g_mime_count; k++) {
        if (poz_strcmp(g_mime[k].ext, ext_lower) == 0) return &g_mime[k];
    }
    return NULL;
}

static void pfl_format_ext(char* dst, int dst_size, const char* name) {
    const char* dot = 0;
    const char* p = name;
    while (*p) { if (*p == '.') dot = p; p++; }
    if (!dot || dot <= name) { dst[0] = '\0'; return; }
    dot++;
    int i = 0;
    while (dot[i] && i < dst_size - 1) {
        char c = dot[i];
        if (c >= 'A' && c <= 'Z') c = c - 'A' + 'a';
        dst[i] = c;
        i++;
    }
    dst[i] = '\0';
}

static void pfl_draw_entry_icon(poz_fb_t* fb, int x, int y, pfl_entry_t* entry) {
    pozbmp_t* icon = NULL;

    if (entry->is_dir) {
        pfl_mime_t* m = pfl_find_mime("dir");
        if (m) icon = pfl_get_mime_icon(m);
    } else {
        pfl_mime_t* m = pfl_find_mime(entry->extension);
        if (m) icon = pfl_get_mime_icon(m);
    }

    if (!icon) {
        pfl_load_unknown_icon();
        icon = g_unknown_icon;
    }

    if (icon && icon->pixels) {
        pozbmp_draw(icon, fb->pixels, (int)fb->width, (int)fb->height,
                    x, y, ICON_DISPLAY_SIZE);
    }
}

static void pfl_copy_str(char* dst, const char* src, int dst_size) {
    int i = 0;
    if (!dst || dst_size <= 0) return;
    if (src) {
        while (src[i] && i < dst_size - 1) { dst[i] = src[i]; i++; }
    }
    dst[i] = '\0';
}

static int pfl_str_len(const char* s) {
    int n = 0;
    if (!s) return 0;
    while (s[n]) n++;
    return n;
}

static int pfl_str_cmp(const char* a, const char* b) {
    if (!a || !b) return 0;
    while (*a && *a == *b) { a++; b++; }
    return (int)(unsigned char)*a - (int)(unsigned char)*b;
}

static void pfl_sanitize_path(char* p) {
    int len = pfl_str_len(p);
    if (len == 0) { p[0] = '/'; p[1] = '\0'; return; }
    if (p[len - 1] != '/' && len < PFL_PATH_MAX - 1) {
        p[len] = '/'; p[len + 1] = '\0';
    }
}

static void pfl_join_path(const char* dir, const char* name, char* out, int out_size) {
    int pos = 0;
    if (!out || out_size <= 0) return;
    if (dir) {
        while (dir[pos] && pos < out_size - 1) { out[pos] = dir[pos]; pos++; }
    }
    if (pos > 0 && out[pos - 1] != '/' && pos < out_size - 1) out[pos++] = '/';
    if (name) {
        int i = 0;
        while (name[i] && pos < out_size - 1) out[pos++] = name[i++];
    }
    out[pos] = '\0';
}

static void pfl_parent_dir(const char* path, char* out, int out_size) {
    int len = pfl_str_len(path);
    if (len <= 1) { out[0] = '/'; out[1] = '\0'; return; }
    if (path[len - 1] == '/') len--;
    while (len > 0 && path[len - 1] != '/') len--;
    if (len == 0) { out[0] = '/'; out[1] = '\0'; return; }
    int i = 0;
    while (i < len && i < out_size - 1) { out[i] = path[i]; i++; }
    out[i] = '\0';
}

static void pfl_set_path(pfl_state_t* s, const char* path) {
    pfl_copy_str(s->path, path, PFL_PATH_MAX);
    pfl_sanitize_path(s->path);
    pfl_copy_str(s->path_buffer, s->path, PFL_PATH_MAX);
    s->path_len = pfl_str_len(s->path_buffer);
    s->path_cur = s->path_len;
}

static void pfl_set_name(pfl_state_t* s, const char* name) {
    pfl_copy_str(s->name_buffer, name, PFL_NAME_MAX);
    s->name_len = pfl_str_len(s->name_buffer);
    s->name_cur = s->name_len;
}

static int pfl_entry_cmp(const void* a, const void* b) {
    const pfl_entry_t* ea = (const pfl_entry_t*)a;
    const pfl_entry_t* eb = (const pfl_entry_t*)b;
    if (ea->is_dir != eb->is_dir) return eb->is_dir - ea->is_dir;
    return pfl_str_cmp(ea->name, eb->name);
}

static void pfl_sort_entries(pfl_state_t* s) {
    int n = s->entry_count;
    for (int i = 0; i < n - 1; i++) {
        for (int j = 0; j < n - i - 1; j++) {
            if (pfl_entry_cmp(&s->entries[j], &s->entries[j + 1]) > 0) {
                pfl_entry_t tmp = s->entries[j];
                s->entries[j] = s->entries[j + 1];
                s->entries[j + 1] = tmp;
            }
        }
    }
}

void pfl_subscribe_assoc(pfl_state_t* s) {
    if (!s) return;
    if (s->watch_assoc_id >= 0) {
        pozitron_fs_watch_remove(s->watch_assoc_id);
    }
    if (g_assoc_path[0]) {
        s->watch_assoc_id = pozitron_fs_watch_add(g_assoc_path, s->window_id);
    } else {
        s->watch_assoc_id = -1;
    }
}

void pfl_resubscribe_assoc(pfl_state_t* s) {
    if (!s) return;
    if (s->watch_assoc_id >= 0) {
        pozitron_fs_watch_remove(s->watch_assoc_id);
        s->watch_assoc_id = -1;
    }
    if (s->window_id > 0 && g_assoc_path[0]) {
        s->watch_assoc_id = pozitron_fs_watch_add(g_assoc_path, s->window_id);
    }
}

void pfl_reload_mime_db(void) {
    pfl_load_mime_db();
}

void pfl_init(pfl_state_t* s, int mode, const char* initial_dir,
              const char* default_name, int window_id) {
    poz_memset(s, 0, sizeof(*s));
    s->mode = mode;
    s->selected_index = -1;
    s->hover_index = -1;
    s->scroll_offset = 0;
    s->renaming_index = -1;
    s->path_focused = 0;
    s->name_focused = 0;
    s->hover_tb = -1;
    s->pressed_tb = -1;
    s->hover_btn = -1;
    s->pressed_btn = -1;
    s->canvas_w = 0;
    s->canvas_h = 0;
    s->window_id = window_id;
    s->watch_dir_id = -1;
    s->watch_assoc_id = -1;

    pfl_build_paths();
    pfl_load_mime_db();

    const char* dir = initial_dir;
    if (!dir || !dir[0]) dir = "/";

    pfl_set_path(s, dir);
    pfl_load_dir(s, s->path);

    if (mode == PFL_MODE_SAVE) {
        pfl_set_name(s, default_name ? default_name : "");
        s->name_focused = 1;
    } else {
        pfl_set_name(s, "");
    }
}

void pfl_shutdown(pfl_state_t* s) {
    if (!s) return;
    if (s->watch_dir_id >= 0) {
        pozitron_fs_watch_remove(s->watch_dir_id);
        s->watch_dir_id = -1;
    }
    if (s->watch_assoc_id >= 0) {
        pozitron_fs_watch_remove(s->watch_assoc_id);
        s->watch_assoc_id = -1;
    }
    pfl_free_all_icons();
}

int pfl_load_dir(pfl_state_t* s, const char* path) {
    if (!s) return -1;
    s->entry_count = 0;
    s->selected_index = -1;
    s->hover_index = -1;
    s->scroll_offset = 0;

    char clean[PFL_PATH_MAX];
    pfl_copy_str(clean, path, PFL_PATH_MAX);
    pfl_sanitize_path(clean);

    int fd = pozitron_vfs_open(clean, O_RDONLY | O_DIRECTORY);
    if (fd < 0) {
        if (pfl_str_cmp(clean, "/") != 0) {
            return pfl_load_dir(s, "/");
        }
        return -1;
    }

    pozitron_dirent_t de;
    while (pozitron_vfs_readdir(fd, &de) > 0) {
        if (s->entry_count >= PFL_MAX_ENTRIES) break;
        if (pfl_str_cmp(de.d_name, ".") == 0) continue;

        pfl_entry_t* e = &s->entries[s->entry_count];
        poz_memset(e, 0, sizeof(*e));

        int n = de.d_namelen;
        if (n > PFL_NAME_MAX - 1) n = PFL_NAME_MAX - 1;
        for (int i = 0; i < n; i++) e->name[i] = de.d_name[i];
        e->name[n] = '\0';

        e->is_dir = (de.d_type == FS_DIRECTORY || de.d_type == 2);

        if (!e->is_dir) {
            pfl_format_ext(e->extension, sizeof(e->extension), e->name);
            char full[PFL_PATH_MAX];
            pfl_join_path(clean, e->name, full, PFL_PATH_MAX);
            vfs_stat_t st;
            if (pozitron_vfs_stat(full, &st) == 0) e->size = st.st_size;
        }

        s->entry_count++;
    }
    pozitron_vfs_close(fd);

    pfl_sort_entries(s);
    pfl_copy_str(s->path, clean, PFL_PATH_MAX);
    pfl_sanitize_path(s->path);

    if (s->watch_dir_id >= 0) {
        pozitron_fs_watch_remove(s->watch_dir_id);
        s->watch_dir_id = -1;
    }
    if (s->window_id > 0) {
        char watch_path[PFL_PATH_MAX];
        pfl_copy_str(watch_path, s->path, PFL_PATH_MAX);
        pfl_sanitize_path(watch_path);
        s->watch_dir_id = pozitron_fs_watch_add(watch_path, s->window_id);
    }

    return 0;
}

static void pfl_draw_button(poz_fb_t* fb, int x, int y, int w, int h,
                            const char* label, int hover, int pressed) {
    uint32_t bg = pressed ? PFL_COL_BTN_PRS : (hover ? PFL_COL_BTN_HOV : PFL_COL_BTN);
    poz_draw_rect(fb, x, y, w, h, bg);
    poz_draw_rect_outline(fb, x, y, w, h, PFL_COL_BORDER);

    int label_w = poz_text_width_utf8(label);
    int tx = x + (w - label_w) / 2;
    int ty = y + (h - poz_font_line_height()) / 2;
    if (tx < x + 2) tx = x + 2;
    if (ty < y + 1) ty = y + 1;
    poz_draw_text_utf8_clipped(fb, tx, ty, w - 4, label, PFL_COL_TEXT);
}

static void pfl_draw_input(poz_fb_t* fb, int x, int y, int w, int h,
                           const char* buf, int len, int cur, int focused, int show_cursor) {
    poz_draw_rect(fb, x, y, w, h, PFL_COL_INPUT_BG);
    poz_draw_rect_outline(fb, x, y, w, h, focused ? PFL_COL_INPUT_FOCUS : PFL_COL_INPUT_BORD);

    int inner_w = w - 8;
    if (inner_w < 4) inner_w = 4;

    int cur_px = poz_text_prefix_width_utf8(buf, cur);
    int total_px = poz_text_width_utf8(buf);

    int scroll_px = 0;
    if (cur_px > inner_w) {
        scroll_px = cur_px - inner_w;
    }

    int tx = x + 4 - scroll_px;
    int ty = y + (h - poz_font_line_height()) / 2;
    if (ty < y + 1) ty = y + 1;

    poz_draw_text_utf8(fb, tx, ty, buf, PFL_COL_TEXT);

    if (focused && show_cursor) {
        int cx = x + 4 + (cur_px - scroll_px);
        if (cx >= x + 2 && cx < x + w - 2) {
            poz_draw_rect(fb, cx, y + 3, 1, h - 6, PFL_COL_CURSOR);
        }
    }
    (void)total_px;
    (void)len;
}

void pfl_render(pfl_state_t* s, poz_fb_t* fb, int show_buttons) {
    if (!s || !fb || !fb->pixels) return;
    int W = (int)fb->width;
    int H = (int)fb->height;
    s->canvas_w = W;
    s->canvas_h = H;

    int lh = poz_font_line_height();
    if (lh <= 0) lh = 12;

    poz_fb_clear(fb, PFL_COL_BG);

    int tb_y = 4;
    int tb_h = PFL_TOOLBAR_H;
    int bx = PFL_PADDING;

    pfl_draw_button(fb, bx, tb_y, 48, tb_h - 4, "Up",
                    s->hover_tb == PFL_HIT_UP, s->pressed_tb == PFL_HIT_UP);
    bx += 52;
    pfl_draw_button(fb, bx, tb_y, 80, tb_h - 4, "New Folder",
                    s->hover_tb == PFL_HIT_NEWFOLDER, s->pressed_tb == PFL_HIT_NEWFOLDER);
    bx += 84;
    pfl_draw_button(fb, bx, tb_y, 70, tb_h - 4, "New File",
                    s->hover_tb == PFL_HIT_NEWFILE, s->pressed_tb == PFL_HIT_NEWFILE);
    bx += 74;
    pfl_draw_button(fb, bx, tb_y, 64, tb_h - 4, "Rename",
                    s->hover_tb == PFL_HIT_RENAME, s->pressed_tb == PFL_HIT_RENAME);

    int pb_y = tb_y + tb_h + 2;
    int pb_h = PFL_PATHBAR_H;
    pfl_draw_input(fb, PFL_PADDING, pb_y, W - 2 * PFL_PADDING, pb_h,
                   s->path_buffer, s->path_len, s->path_cur,
                   s->path_focused, 1);

    int name_y = H - PFL_PADDING - PFL_BUTTON_H - PFL_NAMEBAR_H - 4;
    int name_h = PFL_NAMEBAR_H;
    int list_y = pb_y + pb_h + 4;
    int list_h = name_y - list_y - 4;
    if (list_h < PFL_ROW_HEIGHT) list_h = PFL_ROW_HEIGHT;

    poz_draw_rect(fb, PFL_PADDING, list_y, W - 2 * PFL_PADDING, list_h, PFL_COL_LIST_BG);
    poz_draw_rect_outline(fb, PFL_PADDING, list_y, W - 2 * PFL_PADDING, list_h, PFL_COL_BORDER);

    int header_h = 18;
    poz_draw_rect(fb, PFL_PADDING + 1, list_y + 1, W - 2 * PFL_PADDING - 2, header_h, 0xE8E8E8);
    poz_draw_text_utf8_clipped(fb, PFL_PADDING + 30, list_y + 1 + (header_h - lh) / 2,
                               W - 200, "Name", PFL_COL_TEXT);
    poz_draw_text_utf8_clipped(fb, W - 150, list_y + 1 + (header_h - lh) / 2,
                               60, "Type", PFL_COL_TEXT);
    poz_draw_text_utf8_clipped(fb, W - 80, list_y + 1 + (header_h - lh) / 2,
                               60, "Size", PFL_COL_TEXT);

    int rows_area_y = list_y + 1 + header_h;
    int rows_area_h = list_h - header_h - 2;
    if (rows_area_h < PFL_ROW_HEIGHT) rows_area_h = PFL_ROW_HEIGHT;
    s->visible_rows = rows_area_h / PFL_ROW_HEIGHT;
    if (s->visible_rows < 1) s->visible_rows = 1;

    if (s->selected_index >= 0) {
        if (s->selected_index < s->scroll_offset) s->scroll_offset = s->selected_index;
        else if (s->selected_index >= s->scroll_offset + s->visible_rows)
            s->scroll_offset = s->selected_index - s->visible_rows + 1;
    }
    if (s->scroll_offset < 0) s->scroll_offset = 0;
    int max_off = s->entry_count - s->visible_rows;
    if (max_off < 0) max_off = 0;
    if (s->scroll_offset > max_off) s->scroll_offset = max_off;

    int sb_w = 12;
    int list_inner_x = PFL_PADDING + 1;
    int list_inner_w = W - 2 * PFL_PADDING - 2 - sb_w;
    int need_scroll = (s->entry_count > s->visible_rows);

    for (int i = 0; i < s->visible_rows; i++) {
        int idx = s->scroll_offset + i;
        if (idx < 0 || idx >= s->entry_count) break;
        pfl_entry_t* e = &s->entries[idx];

        int ry = rows_area_y + i * PFL_ROW_HEIGHT;
        uint32_t row_bg = PFL_COL_LIST_BG;
        uint32_t txt_col = PFL_COL_TEXT;

        if (idx == s->renaming_index) {
            row_bg = PFL_COL_ROW_RENAME;
        } else if (idx == s->selected_index) {
            row_bg = PFL_COL_ROW_SEL;
            txt_col = PFL_COL_ROW_SEL_TXT;
        } else if (idx == s->hover_index) {
            row_bg = PFL_COL_ROW_HOVER;
        }

        poz_draw_rect(fb, list_inner_x, ry, list_inner_w, PFL_ROW_HEIGHT - 1, row_bg);

        int icon_y = ry + (PFL_ROW_HEIGHT - ICON_DISPLAY_SIZE) / 2;
        pfl_draw_entry_icon(fb, list_inner_x + 4, icon_y, e);

        int name_x = list_inner_x + 26;
        int name_w = list_inner_w - 26 - 150;
        if (name_w < 40) name_w = 40;

        if (idx == s->renaming_index) {
            pfl_draw_input(fb, name_x, ry + 1, name_w, PFL_ROW_HEIGHT - 3,
                           s->rename_buffer, s->rename_len, s->rename_cur, 1, 1);
        } else {
            poz_draw_text_utf8_clipped(fb, name_x, ry + (PFL_ROW_HEIGHT - lh) / 2,
                                       name_w, e->name, txt_col);
        }

        int type_x = list_inner_x + list_inner_w - 140;
        if (type_x < name_x + name_w) type_x = name_x + name_w;
        poz_draw_text_utf8_clipped(fb, type_x, ry + (PFL_ROW_HEIGHT - lh) / 2,
                                   60, e->is_dir ? "<DIR>" : e->extension, txt_col);

        int size_x = list_inner_x + list_inner_w - 70;
        if (size_x < type_x + 60) size_x = type_x + 60;
        char sz[24];
        if (e->is_dir) {
            sz[0] = '-'; sz[1] = '\0';
        } else {
            pozitron_itoa((int)e->size, sz, 10);
            int l = pfl_str_len(sz);
            if (l < 22) { sz[l] = ' '; sz[l + 1] = 'B'; sz[l + 2] = '\0'; }
        }
        poz_draw_text_utf8_clipped(fb, size_x, ry + (PFL_ROW_HEIGHT - lh) / 2,
                                   66, sz, txt_col);
    }

    if (need_scroll) {
        int sb_x = W - PFL_PADDING - sb_w - 1;
        int sb_y = rows_area_y;
        int sb_h = rows_area_h;
        poz_draw_rect(fb, sb_x, sb_y, sb_w, sb_h, PFL_COL_SCROLL_TRK);

        int thumb_h = sb_h * s->visible_rows / s->entry_count;
        if (thumb_h < 16) thumb_h = 16;
        int thumb_y = sb_y;
        if (max_off > 0) {
            thumb_y = sb_y + (sb_h - thumb_h) * s->scroll_offset / max_off;
        }
        poz_draw_rect(fb, sb_x + 2, thumb_y, sb_w - 4, thumb_h, PFL_COL_SCROLL_HND);
    }

    int nb_y = name_y;
    int nb_h = name_h;
    int name_lbl_w = 60;
    poz_draw_text_utf8_clipped(fb, PFL_PADDING, nb_y + (nb_h - lh) / 2,
                               name_lbl_w, "Name:", PFL_COL_TEXT);
    pfl_draw_input(fb, PFL_PADDING + name_lbl_w, nb_y,
                   W - 2 * PFL_PADDING - name_lbl_w, nb_h,
                   s->name_buffer, s->name_len, s->name_cur,
                   s->name_focused, 1);

    if (show_buttons) {
        int btn_y = H - PFL_PADDING - PFL_BUTTON_H;
        int ok_x = W - PFL_PADDING - PFL_BUTTON_W;
        int can_x = ok_x - 8 - PFL_BUTTON_W;
        pfl_draw_button(fb, can_x, btn_y, PFL_BUTTON_W, PFL_BUTTON_H, "Cancel",
                        s->hover_btn == PFL_HIT_CANCEL, s->pressed_btn == PFL_HIT_CANCEL);
        pfl_draw_button(fb, ok_x, btn_y, PFL_BUTTON_W, PFL_BUTTON_H,
                        (s->mode == PFL_MODE_SAVE) ? "Save" : "Open",
                        s->hover_btn == PFL_HIT_OK, s->pressed_btn == PFL_HIT_OK);
    }
}

static int pfl_point_in(int px, int py, int x, int y, int w, int h) {
    return (px >= x && px < x + w && py >= y && py < y + h);
}

int pfl_hit_test(pfl_state_t* s, int mx, int my, int* out_row) {
    if (!s) return PFL_HIT_NONE;
    if (out_row) *out_row = -1;

    int W = s->canvas_w > 0 ? s->canvas_w : 500;
    int H = s->canvas_h > 0 ? s->canvas_h : 400;

    int tb_y = 4;
    int tb_h = PFL_TOOLBAR_H;
    int bx = PFL_PADDING;

    if (pfl_point_in(mx, my, bx, tb_y, 48, tb_h - 4)) return PFL_HIT_UP;
    bx += 52;
    if (pfl_point_in(mx, my, bx, tb_y, 80, tb_h - 4)) return PFL_HIT_NEWFOLDER;
    bx += 84;
    if (pfl_point_in(mx, my, bx, tb_y, 70, tb_h - 4)) return PFL_HIT_NEWFILE;
    bx += 74;
    if (pfl_point_in(mx, my, bx, tb_y, 64, tb_h - 4)) return PFL_HIT_RENAME;

    int pb_y = tb_y + tb_h + 2;
    if (pfl_point_in(mx, my, PFL_PADDING, pb_y, W - 2 * PFL_PADDING, PFL_PATHBAR_H))
        return PFL_HIT_PATH;

    int name_y = H - PFL_PADDING - PFL_BUTTON_H - PFL_NAMEBAR_H - 4;
    if (pfl_point_in(mx, my, PFL_PADDING, name_y, W - 2 * PFL_PADDING, PFL_NAMEBAR_H))
        return PFL_HIT_NAME;

    int btn_y = H - PFL_PADDING - PFL_BUTTON_H;
    int ok_x = W - PFL_PADDING - PFL_BUTTON_W;
    int can_x = ok_x - 8 - PFL_BUTTON_W;
    if (pfl_point_in(mx, my, ok_x, btn_y, PFL_BUTTON_W, PFL_BUTTON_H)) return PFL_HIT_OK;
    if (pfl_point_in(mx, my, can_x, btn_y, PFL_BUTTON_W, PFL_BUTTON_H)) return PFL_HIT_CANCEL;

    int list_y = pb_y + PFL_PATHBAR_H + 4;
    int list_h = name_y - list_y - 4;
    int header_h = 18;
    int rows_area_y = list_y + 1 + header_h;
    int rows_area_h = list_h - header_h - 2;
    int list_inner_x = PFL_PADDING + 1;
    int list_inner_w = W - 2 * PFL_PADDING - 2 - 12;

    if (pfl_point_in(mx, my, list_inner_x, rows_area_y, list_inner_w, rows_area_h)) {
        int row = (my - rows_area_y) / PFL_ROW_HEIGHT;
        if (row >= 0 && row < s->visible_rows) {
            int idx = s->scroll_offset + row;
            if (idx >= 0 && idx < s->entry_count) {
                if (out_row) *out_row = idx;
                return PFL_HIT_ROW;
            }
        }
        return PFL_HIT_ROW;
    }

    return PFL_HIT_NONE;
}

static void pfl_path_insert_char(pfl_state_t* s, char c) {
    if (s->path_len >= PFL_PATH_MAX - 1) return;
    for (int i = s->path_len; i > s->path_cur; i--) {
        s->path_buffer[i] = s->path_buffer[i - 1];
    }
    s->path_buffer[s->path_cur] = c;
    s->path_len++;
    s->path_cur++;
    s->path_buffer[s->path_len] = '\0';
}

static void pfl_path_backspace(pfl_state_t* s) {
    if (s->path_cur <= 0) return;
    for (int i = s->path_cur - 1; i < s->path_len - 1; i++) {
        s->path_buffer[i] = s->path_buffer[i + 1];
    }
    s->path_len--;
    s->path_cur--;
    s->path_buffer[s->path_len] = '\0';
}

static void pfl_name_insert_char(pfl_state_t* s, char c) {
    if (s->name_len >= PFL_NAME_MAX - 1) return;
    for (int i = s->name_len; i > s->name_cur; i--) {
        s->name_buffer[i] = s->name_buffer[i - 1];
    }
    s->name_buffer[s->name_cur] = c;
    s->name_len++;
    s->name_cur++;
    s->name_buffer[s->name_len] = '\0';
}

static void pfl_name_backspace(pfl_state_t* s) {
    if (s->name_cur <= 0) return;
    for (int i = s->name_cur - 1; i < s->name_len - 1; i++) {
        s->name_buffer[i] = s->name_buffer[i + 1];
    }
    s->name_len--;
    s->name_cur--;
    s->name_buffer[s->name_len] = '\0';
}

static void pfl_rename_insert_char(pfl_state_t* s, char c) {
    if (s->rename_len >= PFL_NAME_MAX - 1) return;
    for (int i = s->rename_len; i > s->rename_cur; i--) {
        s->rename_buffer[i] = s->rename_buffer[i - 1];
    }
    s->rename_buffer[s->rename_cur] = c;
    s->rename_len++;
    s->rename_cur++;
    s->rename_buffer[s->rename_len] = '\0';
}

static void pfl_rename_backspace(pfl_state_t* s) {
    if (s->rename_cur <= 0) return;
    for (int i = s->rename_cur - 1; i < s->rename_len - 1; i++) {
        s->rename_buffer[i] = s->rename_buffer[i + 1];
    }
    s->rename_len--;
    s->rename_cur--;
    s->rename_buffer[s->rename_len] = '\0';
}

static int pfl_commit_rename(pfl_state_t* s) {
    if (s->renaming_index < 0 || s->renaming_index >= s->entry_count) return -1;
    if (s->rename_len == 0) { s->renaming_index = -1; return -1; }

    pfl_entry_t* e = &s->entries[s->renaming_index];
    if (pfl_str_cmp(e->name, s->rename_buffer) == 0) {
        s->renaming_index = -1;
        return 0;
    }
    char old_full[PFL_PATH_MAX], new_full[PFL_PATH_MAX];
    pfl_join_path(s->path, e->name, old_full, PFL_PATH_MAX);
    pfl_join_path(s->path, s->rename_buffer, new_full, PFL_PATH_MAX);
    pozitron_vfs_rename(old_full, new_full);
    s->renaming_index = -1;
    pfl_load_dir(s, s->path);
    return 0;
}

static int pfl_insert_codepoint_to_path(pfl_state_t* s, uint32_t cp) {
    char bytes[4];
    int n = poz_utf8_encode(cp, bytes);
    if (n <= 0) return 0;
    if (s->path_len + n >= PFL_PATH_MAX) return 0;
    for (int i = 0; i < n; i++) pfl_path_insert_char(s, bytes[i]);
    return 1;
}

static int pfl_insert_codepoint_to_name(pfl_state_t* s, uint32_t cp) {
    char bytes[4];
    int n = poz_utf8_encode(cp, bytes);
    if (n <= 0) return 0;
    if (s->name_len + n >= PFL_NAME_MAX) return 0;
    for (int i = 0; i < n; i++) pfl_name_insert_char(s, bytes[i]);
    return 1;
}

static int pfl_insert_codepoint_to_rename(pfl_state_t* s, uint32_t cp) {
    char bytes[4];
    int n = poz_utf8_encode(cp, bytes);
    if (n <= 0) return 0;
    if (s->rename_len + n >= PFL_NAME_MAX) return 0;
    for (int i = 0; i < n; i++) pfl_rename_insert_char(s, bytes[i]);
    return 1;
}

int pfl_handle_key(pfl_state_t* s, uint8_t scancode, uint8_t modifiers, uint32_t codepoint) {
    (void)modifiers;

    if (s->renaming_index >= 0) {
        if (scancode == POZ_KEY_ENTER) { return pfl_commit_rename(s) == 0 ? 1 : -1; }
        if (scancode == POZ_KEY_ESC) { s->renaming_index = -1; return 1; }
        if (scancode == POZ_KEY_BACKSPACE) { pfl_rename_backspace(s); return 1; }
        if (scancode == POZ_KEY_LEFT) { if (s->rename_cur > 0) { s->rename_cur--; } return 1; }
        if (scancode == POZ_KEY_RIGHT) { if (s->rename_cur < s->rename_len) { s->rename_cur++; } return 1; }
        if (scancode == POZ_KEY_HOME) { s->rename_cur = 0; return 1; }
        if (scancode == POZ_KEY_END) { s->rename_cur = s->rename_len; return 1; }
        if (codepoint >= 0x20 && codepoint != 0x7F) {
            if (pfl_insert_codepoint_to_rename(s, codepoint)) return 1;
        }
        return 0;
    }

    if (s->path_focused) {
        if (scancode == POZ_KEY_ENTER) {
            char newpath[PFL_PATH_MAX];
            pfl_copy_str(newpath, s->path_buffer, PFL_PATH_MAX);
            if (pfl_load_dir(s, newpath) == 0) {
                pfl_set_path(s, s->path);
                s->path_focused = 0;
                return 1;
            }
            return 0;
        }
        if (scancode == POZ_KEY_ESC) {
            pfl_set_path(s, s->path);
            s->path_focused = 0;
            return 1;
        }
        if (scancode == POZ_KEY_BACKSPACE) { pfl_path_backspace(s); return 1; }
        if (scancode == POZ_KEY_LEFT) { if (s->path_cur > 0) s->path_cur--; return 1; }
        if (scancode == POZ_KEY_RIGHT) { if (s->path_cur < s->path_len) s->path_cur++; return 1; }
        if (scancode == POZ_KEY_HOME) { s->path_cur = 0; return 1; }
        if (scancode == POZ_KEY_END) { s->path_cur = s->path_len; return 1; }
        if (codepoint >= 0x20 && codepoint != 0x7F) {
            if (pfl_insert_codepoint_to_path(s, codepoint)) return 1;
        }
        return 0;
    }

    if (s->name_focused) {
        if (scancode == POZ_KEY_ENTER) { return 2; }
        if (scancode == POZ_KEY_ESC) {
            if (s->mode == PFL_MODE_SAVE) { s->name_focused = 0; return 1; }
            return -1;
        }
        if (scancode == POZ_KEY_BACKSPACE) { pfl_name_backspace(s); return 1; }
        if (scancode == POZ_KEY_LEFT) { if (s->name_cur > 0) s->name_cur--; return 1; }
        if (scancode == POZ_KEY_RIGHT) { if (s->name_cur < s->name_len) s->name_cur++; return 1; }
        if (scancode == POZ_KEY_HOME) { s->name_cur = 0; return 1; }
        if (scancode == POZ_KEY_END) { s->name_cur = s->name_len; return 1; }
        if (codepoint >= 0x20 && codepoint != 0x7F) {
            if (pfl_insert_codepoint_to_name(s, codepoint)) return 1;
        }
        return 0;
    }

    if (scancode == POZ_KEY_UP) {
        if (s->selected_index > 0) s->selected_index--;
        return 1;
    }
    if (scancode == POZ_KEY_DOWN) {
        if (s->selected_index < s->entry_count - 1) s->selected_index++;
        return 1;
    }
    if (scancode == POZ_KEY_ENTER) {
        if (s->selected_index >= 0 && s->selected_index < s->entry_count) {
            pfl_entry_t* e = &s->entries[s->selected_index];
            if (e->is_dir) {
                char newpath[PFL_PATH_MAX];
                pfl_join_path(s->path, e->name, newpath, PFL_PATH_MAX);
                if (pfl_load_dir(s, newpath) == 0) {
                    pfl_set_path(s, s->path);
                    s->name_focused = (s->mode == PFL_MODE_SAVE);
                }
                return 1;
            } else {
                pfl_set_name(s, e->name);
                return 2;
            }
        }
        return 0;
    }
    if (scancode == POZ_KEY_ESC) return -1;
    if (scancode == POZ_KEY_BACKSPACE) {
        char parent[PFL_PATH_MAX];
        pfl_parent_dir(s->path, parent, PFL_PATH_MAX);
        if (pfl_load_dir(s, parent) == 0) pfl_set_path(s, s->path);
        return 1;
    }

    return 0;
}

int pfl_handle_click(pfl_state_t* s, int mx, int my, int double_click) {
    int row = -1;
    int hit = pfl_hit_test(s, mx, my, &row);

    switch (hit) {
        case PFL_HIT_PATH:
            s->path_focused = 1;
            s->name_focused = 0;
            s->path_cur = s->path_len;
            return 1;
        case PFL_HIT_NAME:
            s->name_focused = 1;
            s->path_focused = 0;
            s->name_cur = s->name_len;
            return 1;
        case PFL_HIT_UP: {
            char parent[PFL_PATH_MAX];
            pfl_parent_dir(s->path, parent, PFL_PATH_MAX);
            if (pfl_load_dir(s, parent) == 0) pfl_set_path(s, s->path);
            return 1;
        }
        case PFL_HIT_ROW: {
            if (row < 0) return 0;
            s->selected_index = row;
            pfl_entry_t* e = &s->entries[row];
            if (double_click) {
                if (e->is_dir) {
                    char newpath[PFL_PATH_MAX];
                    pfl_join_path(s->path, e->name, newpath, PFL_PATH_MAX);
                    if (pfl_load_dir(s, newpath) == 0) {
                        pfl_set_path(s, s->path);
                        s->name_focused = (s->mode == PFL_MODE_SAVE);
                    }
                    return 1;
                } else {
                    pfl_set_name(s, e->name);
                    return 2;
                }
            } else {
                if (!e->is_dir && s->mode == PFL_MODE_SAVE) {
                    pfl_set_name(s, e->name);
                }
            }
            return 1;
        }
        case PFL_HIT_OK: {
            if (s->name_len > 0) return 2;
            if (s->selected_index >= 0 && s->selected_index < s->entry_count) {
                pfl_entry_t* e = &s->entries[s->selected_index];
                if (!e->is_dir) { pfl_set_name(s, e->name); return 2; }
            }
            return 0;
        }
        case PFL_HIT_CANCEL:
            return -1;
        case PFL_HIT_NEWFOLDER:
        case PFL_HIT_NEWFILE:
        case PFL_HIT_RENAME:
            return 3;
        default:
            return 0;
    }
}

void pfl_handle_hover(pfl_state_t* s, int mx, int my) {
    if (!s) return;
    int row = -1;
    int hit = pfl_hit_test(s, mx, my, &row);

    if (hit == PFL_HIT_ROW) s->hover_index = row;
    else s->hover_index = -1;

    s->hover_tb = -1;
    s->hover_btn = -1;

    switch (hit) {
        case PFL_HIT_UP:
        case PFL_HIT_NEWFOLDER:
        case PFL_HIT_NEWFILE:
        case PFL_HIT_RENAME:
            s->hover_tb = hit;
            break;
        case PFL_HIT_OK:
        case PFL_HIT_CANCEL:
            s->hover_btn = hit;
            break;
        default:
            break;
    }
}

void pfl_set_pressed(pfl_state_t* s, int hit) {
    if (!s) return;
    switch (hit) {
        case PFL_HIT_UP:
        case PFL_HIT_NEWFOLDER:
        case PFL_HIT_NEWFILE:
        case PFL_HIT_RENAME:
            s->pressed_tb = hit;
            break;
        case PFL_HIT_OK:
        case PFL_HIT_CANCEL:
            s->pressed_btn = hit;
            break;
        default:
            break;
    }
}

void pfl_clear_pressed(pfl_state_t* s) {
    if (!s) return;
    s->pressed_tb = -1;
    s->pressed_btn = -1;
}

int pfl_result_path(pfl_state_t* s, char* out, int out_size) {
    if (!s || !out || out_size <= 0) return -1;
    if (s->name_len == 0) return -1;

    if (s->name_buffer[0] == '/') {
        pfl_copy_str(out, s->name_buffer, out_size);
        return 0;
    }

    pfl_join_path(s->path, s->name_buffer, out, out_size);
    return 0;
}

int pfl_do_new_folder(pfl_state_t* s, int parent_window_id) {
    char* name = poz_dialog_prompt(parent_window_id, "New folder name", "newfolder");
    if (!name) return -1;

    char full[PFL_PATH_MAX];
    pfl_join_path(s->path, name, full, PFL_PATH_MAX);
    int r = pozitron_vfs_mkdir(full, 0755);
    pozitron_free(name);
    if (r == 0) pfl_load_dir(s, s->path);
    return r;
}

int pfl_do_new_file(pfl_state_t* s, int parent_window_id) {
    char* name = poz_dialog_prompt(parent_window_id, "New file name", "newfile");
    if (!name) return -1;

    char full[PFL_PATH_MAX];
    pfl_join_path(s->path, name, full, PFL_PATH_MAX);
    int fd = pozitron_vfs_create(full);
    if (fd >= 0) pozitron_vfs_close(fd);
    pozitron_free(name);
    if (fd >= 0) { pfl_load_dir(s, s->path); return 0; }
    return -1;
}

int pfl_do_rename(pfl_state_t* s, int parent_window_id) {
    if (s->selected_index < 0 || s->selected_index >= s->entry_count) return -1;
    pfl_entry_t* e = &s->entries[s->selected_index];

    char* name = poz_dialog_prompt(parent_window_id, "Rename", e->name);
    if (!name) return -1;

    char old_full[PFL_PATH_MAX], new_full[PFL_PATH_MAX];
    pfl_join_path(s->path, e->name, old_full, PFL_PATH_MAX);
    pfl_join_path(s->path, name, new_full, PFL_PATH_MAX);
    int r = pozitron_vfs_rename(old_full, new_full);
    pozitron_free(name);
    if (r == 0) pfl_load_dir(s, s->path);
    return r;
}

void pfl_tick(pfl_state_t* s) {
    (void)s;
}