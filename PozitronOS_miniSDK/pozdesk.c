#include "pozitron.h"
#include "pozlib.h"
#include "pozbmpimg.h"
#include <stdint.h>
#include <stddef.h>

#define DK_FONT_PX         12
#define DK_GLYPH_CACHE_CAP 512

typedef struct {
    uint32_t  cp;
    int32_t   w;
    int32_t   h;
    int32_t   advance;
    uint32_t* px;
    uint8_t   valid;
    uint8_t   has_px;
} dk_glyph_t;

static dk_glyph_t g_dk_glyphs[DK_GLYPH_CACHE_CAP];
static uint32_t   g_dk_glyph_count = 0;
static int32_t    g_dk_line_h = 0;
static int32_t    g_dk_space_w = 0;

#define UNKNOWN_ICON_PATH "/PozitronOS/SysFiles/icons/unknown_icon.bmp"
#define ICON_DISPLAY_SIZE 64

static int app_atoi_simple(const char* s) {
    int sign = 1;
    int val = 0;
    if (*s == '-') { sign = -1; s++; }
    while (*s >= '0' && *s <= '9') {
        val = val * 10 + (*s - '0');
        s++;
    }
    return val * sign;
}

static int app_abs(int x) {
    return x < 0 ? -x : x;
}

#define desk_malloc(sz)     pozitron_malloc(sz)
#define desk_realloc(p, sz) pozitron_realloc(p, sz)
#define desk_free(p)        pozitron_free(p)

static uint32_t* g_fb = NULL;
static uint32_t  g_fb_width  = 0;
static uint32_t  g_fb_height = 0;

static int desk_realloc_fb(uint32_t w, uint32_t h) {
    if (w == 0 || h == 0) return -1;
    if (w > 0x4000 || h > 0x4000) return -1;
    if (g_fb && w == g_fb_width && h == g_fb_height) return 0;

    uint32_t new_bytes = w * h * sizeof(uint32_t);
    uint32_t* new_fb = (uint32_t*)desk_malloc(new_bytes);
    if (!new_fb) {
        pozitron_write("[DESK] desk_realloc_fb: malloc failed\n");
        return -1;
    }

    uint32_t* old_fb = g_fb;
    g_fb        = new_fb;
    g_fb_width  = w;
    g_fb_height = h;

    if (old_fb) desk_free(old_fb);

    return 0;
}

static inline uint32_t* fb_row(int y) {
    return g_fb + y * g_fb_width;
}

static void app_draw_rect(int x, int y, int w, int h, uint32_t color) {
    if (!g_fb) return;
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > (int)g_fb_width)  w = (int)g_fb_width  - x;
    if (y + h > (int)g_fb_height) h = (int)g_fb_height - y;
    if (w <= 0 || h <= 0) return;
    for (int row = 0; row < h; row++) {
        uint32_t* p = fb_row(y + row) + x;
        for (int col = 0; col < w; col++) p[col] = color;
    }
}

static void app_draw_rect_outline(int x, int y, int w, int h, uint32_t color) {
    app_draw_rect(x, y, w, 1, color);
    app_draw_rect(x, y + h - 1, w, 1, color);
    app_draw_rect(x, y, 1, h, color);
    app_draw_rect(x + w - 1, y, 1, h, color);
}

static int dk_utf8_decode_one(const char* s, uint32_t* out_cp, int* out_len) {
    const unsigned char* p = (const unsigned char*)s;
    if (!p || !p[0]) return 0;
    if (p[0] < 0x80) {
        if (out_cp) *out_cp = p[0];
        if (out_len) *out_len = 1;
        return 1;
    }
    if ((p[0] & 0xE0) == 0xC0) {
        if (!p[1] || (p[1] & 0xC0) != 0x80) return -1;
        if (out_cp) *out_cp = ((uint32_t)(p[0] & 0x1F) << 6) | (uint32_t)(p[1] & 0x3F);
        if (out_len) *out_len = 2;
        return 1;
    }
    if ((p[0] & 0xF0) == 0xE0) {
        if (!p[1] || !p[2] || (p[1] & 0xC0) != 0x80 || (p[2] & 0xC0) != 0x80) return -1;
        if (out_cp) {
            *out_cp = ((uint32_t)(p[0] & 0x0F) << 12) |
                      ((uint32_t)(p[1] & 0x3F) << 6) |
                      (uint32_t)(p[2] & 0x3F);
        }
        if (out_len) *out_len = 3;
        return 1;
    }
    if ((p[0] & 0xF8) == 0xF0) {
        if (!p[1] || !p[2] || !p[3] ||
            (p[1] & 0xC0) != 0x80 || (p[2] & 0xC0) != 0x80 || (p[3] & 0xC0) != 0x80) return -1;
        if (out_cp) {
            *out_cp = ((uint32_t)(p[0] & 0x07) << 18) |
                      ((uint32_t)(p[1] & 0x3F) << 12) |
                      ((uint32_t)(p[2] & 0x3F) << 6) |
                      (uint32_t)(p[3] & 0x3F);
        }
        if (out_len) *out_len = 4;
        return 1;
    }
    return -1;
}

static int dk_utf8_encode(uint32_t cp, char out[4]) {
    if (cp < 0x80) { out[0] = (char)cp; return 1; }
    if (cp < 0x800) {
        out[0] = (char)(0xC0 | (cp >> 6));
        out[1] = (char)(0x80 | (cp & 0x3F));
        return 2;
    }
    if (cp < 0x10000) {
        out[0] = (char)(0xE0 | (cp >> 12));
        out[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
        out[2] = (char)(0x80 | (cp & 0x3F));
        return 3;
    }
    if (cp < 0x110000) {
        out[0] = (char)(0xF0 | (cp >> 18));
        out[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
        out[2] = (char)(0x80 | ((cp >> 6) & 0x3F));
        out[3] = (char)(0x80 | (cp & 0x3F));
        return 4;
    }
    return 0;
}

static inline uint32_t dk_pixel_coverage(uint32_t s) {
    uint32_t a = (s >> 24) & 0xFF;
    uint32_t r = (s >> 16) & 0xFF;
    uint32_t g = (s >>  8) & 0xFF;
    uint32_t b = (s      ) & 0xFF;
    uint32_t lum = r;
    if (g > lum) lum = g;
    if (b > lum) lum = b;
    return (a > lum) ? a : lum;
}

static dk_glyph_t* dk_glyph_lookup(uint32_t cp, int create) {
    for (uint32_t i = 0; i < g_dk_glyph_count; i++) {
        if (g_dk_glyphs[i].valid && g_dk_glyphs[i].cp == cp) return &g_dk_glyphs[i];
    }
    if (!create || g_dk_glyph_count >= DK_GLYPH_CACHE_CAP) return NULL;

    char utf8[8];
    int n = dk_utf8_encode(cp, utf8);
    if (n <= 0) return NULL;
    utf8[n] = '\0';

    font_measure_t m;
    if (pozitron_font_measure(utf8, DK_FONT_PX, &m) != 0 || m.width <= 0 || m.height <= 0) {
        return NULL;
    }

    dk_glyph_t* gl = &g_dk_glyphs[g_dk_glyph_count];
    poz_memset(gl, 0, sizeof(*gl));
    gl->cp = cp;
    gl->w = m.width;
    gl->h = m.height;
    gl->advance = m.width;

    uint32_t total = (uint32_t)gl->w * (uint32_t)gl->h;
    gl->px = (uint32_t*)desk_malloc(total * sizeof(uint32_t));
    if (gl->px) {
        for (uint32_t i = 0; i < total; i++) gl->px[i] = 0;
        if (pozitron_font_render_rgba(utf8, DK_FONT_PX, 0x00FFFFFFu, 0x00000000u, gl->px) == 0) {
            gl->has_px = 1;
        } else {
            desk_free(gl->px);
            gl->px = NULL;
        }
    }

    gl->valid = 1;
    g_dk_glyph_count++;
    return gl;
}

static int32_t dk_font_line_height(void) {
    if (g_dk_line_h > 0) return g_dk_line_h;
    font_measure_t m;
    if (pozitron_font_measure("Ag", DK_FONT_PX, &m) == 0 && m.height > 0) {
        g_dk_line_h = m.height;
    } else {
        g_dk_line_h = DK_FONT_PX + 2;
    }
    if (g_dk_space_w <= 0) {
        dk_glyph_t* sp = dk_glyph_lookup(' ', 1);
        g_dk_space_w = (sp && sp->advance > 0) ? sp->advance : (DK_FONT_PX / 2);
        if (g_dk_space_w <= 0) g_dk_space_w = 4;
    }
    return g_dk_line_h;
}

static int32_t dk_font_space_width(void) {
    if (g_dk_space_w > 0) return g_dk_space_w;
    dk_font_line_height();
    return g_dk_space_w > 0 ? g_dk_space_w : 4;
}

static int dk_glyph_advance(uint32_t cp) {
    dk_glyph_t* gl = dk_glyph_lookup(cp, 1);
    if (gl && gl->advance > 0) return gl->advance;
    return dk_font_space_width();
}

static int dk_text_width_bytes(const char* s, int byte_len) {
    if (!s || byte_len <= 0) return 0;
    int total = 0;
    int pos = 0;
    while (pos < byte_len && s[pos]) {
        uint32_t cp;
        int n;
        if (dk_utf8_decode_one(s + pos, &cp, &n) <= 0 || n <= 0) break;
        if (pos + n > byte_len) break;
        total += dk_glyph_advance(cp);
        pos += n;
    }
    return total;
}

static void dk_free_glyph_cache(void) {
    for (uint32_t i = 0; i < g_dk_glyph_count; i++) {
        if (g_dk_glyphs[i].px) {
            desk_free(g_dk_glyphs[i].px);
            g_dk_glyphs[i].px = NULL;
        }
        g_dk_glyphs[i].valid = 0;
        g_dk_glyphs[i].has_px = 0;
    }
    g_dk_glyph_count = 0;
}

static void dk_glyph(int x, int y, uint32_t cp, uint32_t color) {
    if (!g_fb) return;
    dk_glyph_t* gl = dk_glyph_lookup(cp, 1);
    if (!gl || !gl->valid || !gl->has_px || !gl->px) return;

    int lh = dk_font_line_height();
    int sy_off = (gl->h < lh) ? (lh - gl->h) : 0;

    uint32_t cr = (color >> 16) & 0xFF;
    uint32_t cg = (color >>  8) & 0xFF;
    uint32_t cb = (color      ) & 0xFF;

    for (int py = 0; py < gl->h; py++) {
        int yy = y + sy_off + py;
        if (yy < 0 || yy >= (int)g_fb_height) continue;
        uint32_t* dst = fb_row(yy);
        const uint32_t* src = gl->px + py * gl->w;
        for (int px = 0; px < gl->w; px++) {
            int xx = x + px;
            if (xx < 0 || xx >= (int)g_fb_width) continue;
            uint32_t a = dk_pixel_coverage(src[px]);
            if (a == 0) continue;
            if (a >= 250) {
                dst[xx] = (cr << 16) | (cg << 8) | cb;
            } else {
                uint32_t d = dst[xx];
                uint32_t dr = (d >> 16) & 0xFF;
                uint32_t dg = (d >>  8) & 0xFF;
                uint32_t db = (d      ) & 0xFF;
                uint32_t r = (cr * a + dr * (255 - a)) / 255;
                uint32_t gg = (cg * a + dg * (255 - a)) / 255;
                uint32_t b = (cb * a + db * (255 - a)) / 255;
                dst[xx] = (r << 16) | (gg << 8) | b;
            }
        }
    }
}

static int dk_draw_run_bytes(int x, int y, const char* s, int byte_len, uint32_t color) {
    if (!s || byte_len <= 0) return 0;
    int cx = x;
    int pos = 0;
    int drawn_w = 0;
    while (pos < byte_len && s[pos]) {
        uint32_t cp;
        int n;
        if (dk_utf8_decode_one(s + pos, &cp, &n) <= 0 || n <= 0) break;
        if (pos + n > byte_len) break;
        dk_glyph(cx, y, cp, color);
        int adv = dk_glyph_advance(cp);
        cx += adv;
        drawn_w += adv;
        pos += n;
    }
    return drawn_w;
}

static void dk_draw_ellipsis(int x, int y, uint32_t color) {
    int adv = dk_glyph_advance('.');
    dk_glyph(x, y, '.', color);
    dk_glyph(x + adv, y, '.', color);
    dk_glyph(x + adv * 2, y, '.', color);
}

#define PATH_MAX_LEN       512
#define FRAME_MS           16
#define DOUBLE_CLICK_MS    1500
#define DRAG_THRESHOLD_PX  4
#define DELETE_CONFIRM_MS  3000
#define CURSOR_BLINK_MS    500

#define MAX_ENTRIES        256
#define MAX_GRID_COLS      64
#define MAX_GRID_ROWS      64

#define ICON_W             64
#define ICON_H             64
#define ICON_AREA_W        80
#define ICON_AREA_H        94
#define ICON_PAD_X         8
#define ICON_PAD_Y         8
#define LABEL_LINE_PAD     2

#define COL_SEL_TEXT       0xFFFFFFFF
#define COL_LABEL_BG       0xC0000000
#define COL_LABEL_TEXT     0xFFFFFFFF
#define COL_DROP_TARGET    0x80FFFF00
#define COL_DRAG_GHOST     0xA0FFFFFF
#define COL_LASSO          0x80404040
#define COL_LASSO_EDGE     0xFF606060
#define COL_DELETE_BG      0x80FF2020
#define COL_RENAME_BG      0xFFFFFFCC
#define COL_RENAME_TEXT    0xFF000000

#define GLOBAL_CONF_DIR    "/PozitronOS/Sys32/confs"
#define GLOBAL_THEME       GLOBAL_CONF_DIR "/colors.conf"
#define GLOBAL_ASSOC       GLOBAL_CONF_DIR "/associations.conf"

#define TRASH_ENTRY_NAME   "Trash"
#define TRASH_CONF_PREFIX  "!TRASH"

static char g_desk_conf_path[PATH_MAX_LEN];
static char g_assoc_path[PATH_MAX_LEN];
static char g_theme_conf_path[PATH_MAX_LEN];

static gui_theme_t g_ui_theme;
static int g_theme_watch_id = -1;

static void theme_fallback_defaults(gui_theme_t* t) {
    t->window_bg                   = 0xF0F0F0;
    t->window_title                = 0x3E3E42;
    t->window_title_active         = 0x3E3E42;
    t->window_title_text           = 0xFFFFFF;
    t->window_title_text_active    = 0xFFFFFF;
    t->window_border               = 0xD0D0D0;
    t->window_button               = 0xE1E1E1;
    t->window_button_hover         = 0xD0D0D0;
    t->window_button_pressed       = 0xC0C0C0;

    t->taskbar                     = 0x2D2D30;
    t->taskbar_highlight           = 0x3E3E42;
    t->taskbar_shadow              = 0x252526;
    t->taskbar_text                = 0xF1F1F1;
    t->taskbar_button              = 0x3E3E42;
    t->taskbar_button_hover        = 0x505054;
    t->taskbar_button_active       = 0x505054;

    t->accent                      = 0x989898;
    t->accent_dark                 = 0x505054;

    t->slider_track                = 0x808080;
    t->slider_fill                 = 0x989898;
    t->slider_handle               = 0xFFFFFF;
    t->checkbox                    = 0xFFFFFF;
    t->checkbox_checked            = 0x989898;
    t->progressbar_bg              = 0xCCCCCC;
    t->progressbar_fill            = 0x989898;
    t->input_bg                    = 0xFFFFFF;
    t->input_text                  = 0x000000;
    t->input_selection             = 0x989898;
    t->list_bg                     = 0xFFFFFF;
    t->list_text                   = 0x000000;
    t->list_selected               = 0x989898;
    t->list_hover                  = 0xE0E0E0;
    t->menubar_bg                  = 0xE0E0E0;
    t->menubar_text                = 0x000000;
    t->menubar_hover               = 0xC0C0C0;
    t->menubar_active              = 0x989898;
    t->scrollbar_track             = 0xCCCCCC;
    t->scrollbar_handle            = 0x808080;
    t->scrollbar_handle_hover      = 0x606060;
    t->scrollbar_button            = 0xE0E0E0;

    t->progressbar_fill_highlight  = 0xB0B0B0;
    t->progressbar_fill_shadow     = 0x707070;
}

static void load_theme(void) {
    if (pozitron_get_theme(&g_ui_theme) != 0) {
        theme_fallback_defaults(&g_ui_theme);
    }
}

static void subscribe_theme(int window_id) {
    if (g_theme_watch_id >= 0) {
        pozitron_fs_watch_remove(g_theme_watch_id);
        g_theme_watch_id = -1;
    }
    if (window_id > 0 && g_theme_conf_path[0]) {
        g_theme_watch_id = pozitron_fs_watch_add(g_theme_conf_path, window_id);
    }
}

static inline uint32_t col_sel_bg(void) {
    return 0xFF000000u | (g_ui_theme.accent & 0x00FFFFFFu);
}

static inline uint32_t col_hover_bg(void) {
    return 0x40000000u | (g_ui_theme.accent & 0x00FFFFFFu);
}

typedef struct {
    char name[256];
    char extension[16];
    uint8_t is_dir;
    uint8_t is_poz;
    uint8_t is_trash;
    int grid_x;
    int grid_y;
} desk_entry_t;

typedef struct {
    int window_id;
    uint32_t width, height, title_height;
    uint32_t client_width, client_height;

    char desktop_path[PATH_MAX_LEN];
    char username[64];

    desk_entry_t entries[MAX_ENTRIES];
    int entry_count;

    uint8_t selected[MAX_ENTRIES];
    int selected_count;
    int anchor_index;
    int selected_index;

    int hover_index;

    int pressed;
    int pressed_index;
    int press_x;
    int press_y;
    int drag_active;

    int drag_rel_dx[MAX_ENTRIES];
    int drag_rel_dy[MAX_ENTRIES];

    int drop_cell_x;
    int drop_cell_y;
    int drop_valid;

    int lasso_active;
    int lasso_start_x;
    int lasso_start_y;
    int lasso_cur_x;
    int lasso_cur_y;

    int pending_click;
    int pending_click_index;
    uint32_t pending_click_time;

    int renaming_index;
    char rename_buffer[256];
    int rename_length;
    uint8_t rename_cursor_visible;
    uint32_t rename_last_blink_ms;

    int pending_delete_active;
    uint32_t pending_delete_start_ms;
    uint8_t pending_delete_blink;
    uint32_t pending_delete_last_blink_ms;

    int watch_id;
    int assoc_watch_id;

    uint32_t last_width, last_height;
    int needs_layout_update;
} desk_state_t;

static desk_state_t g_desk;

#define MIME_MAX_ENTRIES 64

typedef struct {
    char ext[32];
    char viewer[256];
    char icon_path[256];
    pozbmp_t* icon;
    int icon_state;
} mime_entry_t;

static mime_entry_t g_mime[MIME_MAX_ENTRIES];
static int g_mime_count = 0;
static pozbmp_t* g_unknown_icon = NULL;
static int g_unknown_icon_loaded = 0;

static void load_unknown_icon(void) {
    if (g_unknown_icon_loaded) return;
    g_unknown_icon_loaded = 1;
    g_unknown_icon = pozbmp_load(UNKNOWN_ICON_PATH);
}

static pozbmp_t* get_mime_icon(mime_entry_t* m) {
    if (!m) return NULL;
    if (m->icon_state == 0) {
        m->icon_state = 1;
        if (m->icon_path[0]) {
            m->icon = pozbmp_load(m->icon_path);
        }
        if (!m->icon) {
            load_unknown_icon();
            m->icon_state = 2;
        }
    }
    if (m->icon) return m->icon;
    load_unknown_icon();
    return g_unknown_icon;
}

static void free_all_icons(void) {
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

static void load_mime_db(void) {
    free_all_icons();
    g_mime_count = 0;

    if (!g_assoc_path[0]) return;

    int fd = pozitron_vfs_open(g_assoc_path, O_RDONLY);
    if (fd < 0) {
        pozitron_write("[DESK] associations.conf not found\n");
        return;
    }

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
        while (*p && *p != ' ' && *p != '\t' && *p != '\n' && *p != '\r'
               && i < (int)sizeof(g_mime[g_mime_count].ext) - 1) {
            g_mime[g_mime_count].ext[i++] = *p++;
        }
        g_mime[g_mime_count].ext[i] = '\0';
        poz_str_tolower(g_mime[g_mime_count].ext);

        while (*p == ' ' || *p == '\t') p++;

        i = 0;
        while (*p && *p != ' ' && *p != '\t' && *p != '\n' && *p != '\r'
               && i < (int)sizeof(g_mime[g_mime_count].viewer) - 1) {
            g_mime[g_mime_count].viewer[i++] = *p++;
        }
        g_mime[g_mime_count].viewer[i] = '\0';
        poz_str_rtrim(g_mime[g_mime_count].viewer);

        while (*p == ' ' || *p == '\t') p++;

        i = 0;
        while (*p && *p != '\n' && *p != '\r'
               && i < (int)sizeof(g_mime[g_mime_count].icon_path) - 1) {
            g_mime[g_mime_count].icon_path[i++] = *p++;
        }
        g_mime[g_mime_count].icon_path[i] = '\0';
        poz_str_rtrim(g_mime[g_mime_count].icon_path);

        g_mime[g_mime_count].icon = NULL;
        g_mime[g_mime_count].icon_state = 0;

        if (g_mime[g_mime_count].ext[0]) {
            g_mime_count++;
        }

        while (*p && *p != '\n') p++;
        if (*p) p++;
    }

    char nbuf[16];
    pozitron_itoa(g_mime_count, nbuf, 10);
    pozitron_write("[DESK] Loaded ");
    pozitron_write(nbuf);
    pozitron_write(" associations\n");
}

static mime_entry_t* find_mime_for_ext(const char* ext_lower) {
    if (!ext_lower || !ext_lower[0]) return NULL;
    for (int k = 0; k < g_mime_count; k++) {
        if (poz_strcmp(g_mime[k].ext, ext_lower) == 0) return &g_mime[k];
    }
    return NULL;
}

static const char* get_viewer_for_ext(const char* ext) {
    mime_entry_t* m = find_mime_for_ext(ext);
    if (!m) return NULL;
    if (poz_strcmp(m->viewer, "-") == 0) return NULL;
    if (m->viewer[0] == '\0') return NULL;
    return m->viewer;
}

static const char* get_file_extension(const char* filename) {
    const char* dot = NULL;
    const char* p = filename;
    while (*p) { if (*p == '.') dot = p; p++; }
    if (dot && dot > filename) return dot + 1;
    return NULL;
}

static void format_extension(char* dest, const char* src, size_t max_len) {
    const char* ext = get_file_extension(src);
    if (ext) {
        poz_strncpy(dest, ext, max_len - 1);
        dest[max_len - 1] = '\0';
        poz_str_tolower(dest);
    } else {
        dest[0] = '\0';
    }
}

static int ext_is(const char* ext, const char* what) {
    return poz_strcmp(ext, what) == 0;
}

static int find_entry_by_name(const char* name) {
    for (int i = 0; i < g_desk.entry_count; i++) {
        if (poz_strcmp(g_desk.entries[i].name, name) == 0) return i;
    }
    return -1;
}

static int is_cell_occupied(int cx, int cy, int except_index) {
    for (int i = 0; i < g_desk.entry_count; i++) {
        if (i == except_index) continue;
        if (g_desk.entries[i].grid_x == cx && g_desk.entries[i].grid_y == cy) {
            return i;
        }
    }
    return -1;
}

static int max_cols_visible(void) {
    int avail_w = (int)g_desk.client_width - 2 * ICON_PAD_X;
    if (avail_w <= 0) return 1;
    int full = avail_w / ICON_AREA_W;
    int remainder = avail_w - full * ICON_AREA_W;
    if (remainder > ICON_AREA_W / 2) return full + 1;
    return full;
}

static int max_rows_visible(void) {
    int avail_h = (int)g_desk.client_height - 2 * ICON_PAD_Y;
    if (avail_h <= 0) return 1;
    int full = avail_h / ICON_AREA_H;
    int remainder = avail_h - full * ICON_AREA_H;
    if (remainder > ICON_AREA_H / 2) return full + 1;
    return full;
}

static int find_free_cell(int except_index, int* out_x, int* out_y) {
    int max_c = max_cols_visible();
    int max_r = max_rows_visible();
    for (int cy = 0; cy < max_r && cy < MAX_GRID_ROWS; cy++) {
        for (int cx = 0; cx < max_c && cx < MAX_GRID_COLS; cx++) {
            if (is_cell_occupied(cx, cy, except_index) < 0) {
                *out_x = cx;
                *out_y = cy;
                return 0;
            }
        }
    }
    return -1;
}

static void read_desk_conf(void) {
    if (!g_desk_conf_path[0]) return;

    int fd = pozitron_vfs_open(g_desk_conf_path, O_RDONLY);
    if (fd < 0) return;

    char buf[16384];
    int n = pozitron_vfs_read(fd, buf, sizeof(buf) - 1);
    pozitron_vfs_close(fd);
    if (n <= 0) return;
    buf[n] = '\0';

    char* p = buf;
    while (*p) {
        while (*p == ' ' || *p == '\t') p++;
        if (*p == '#' || *p == '\n' || *p == '\r' || *p == '\0') {
            while (*p && *p != '\n') p++;
            if (*p) p++;
            continue;
        }

        char* line_start = p;
        char* line_end = p;
        while (*line_end && *line_end != '\n' && *line_end != '\r') line_end++;

        char saved = *line_end;
        *line_end = '\0';

        int len = (int)poz_strlen(line_start);
        if (len > 0) {
            int is_trash_line = 0;
            if (len >= (int)poz_strlen(TRASH_CONF_PREFIX) &&
                poz_strncmp(line_start, TRASH_CONF_PREFIX, poz_strlen(TRASH_CONF_PREFIX)) == 0) {
                is_trash_line = 1;
            }

            if (is_trash_line) {
                const char* rest = line_start + poz_strlen(TRASH_CONF_PREFIX);
                while (*rest == ' ' || *rest == '\t') rest++;

                int last_space = -1;
                int second_last_space = -1;
                int rlen = (int)poz_strlen(rest);
                for (int i = rlen - 1; i >= 0; i--) {
                    if (rest[i] == ' ' || rest[i] == '\t') {
                        if (last_space < 0) last_space = i;
                        else if (second_last_space < 0) { second_last_space = i; break; }
                    }
                }

                if (last_space > 0 && second_last_space > 0) {
                    char display_buf[256];
                    int display_len = second_last_space;
                    if (display_len > 255) display_len = 255;
                    for (int i = 0; i < display_len; i++) display_buf[i] = rest[i];
                    display_buf[display_len] = '\0';
                    poz_str_rtrim(display_buf);

                    int gx = app_atoi_simple(rest + second_last_space + 1);
                    int gy = app_atoi_simple(rest + last_space + 1);

                    int idx = -1;
                    for (int i = 0; i < g_desk.entry_count; i++) {
                        if (g_desk.entries[i].is_trash) { idx = i; break; }
                    }
                    if (idx >= 0) {
                        if (display_buf[0]) {
                            poz_strncpy(g_desk.entries[idx].name, display_buf, sizeof(g_desk.entries[idx].name) - 1);
                            g_desk.entries[idx].name[sizeof(g_desk.entries[idx].name) - 1] = '\0';
                        }
                        g_desk.entries[idx].grid_x = gx;
                        g_desk.entries[idx].grid_y = gy;
                    }
                }
            } else {
                int last_space = -1;
                int second_last_space = -1;
                for (int i = len - 1; i >= 0; i--) {
                    if (line_start[i] == ' ' || line_start[i] == '\t') {
                        if (last_space < 0) last_space = i;
                        else if (second_last_space < 0) { second_last_space = i; break; }
                    }
                }

                if (last_space > 0 && second_last_space > 0) {
                    char name_buf[256];
                    int name_len = second_last_space;
                    if (name_len > 255) name_len = 255;
                    for (int i = 0; i < name_len; i++) name_buf[i] = line_start[i];
                    name_buf[name_len] = '\0';
                    poz_str_rtrim(name_buf);

                    int gx = app_atoi_simple(line_start + second_last_space + 1);
                    int gy = app_atoi_simple(line_start + last_space + 1);

                    int idx = find_entry_by_name(name_buf);
                    if (idx >= 0 && !g_desk.entries[idx].is_trash) {
                        g_desk.entries[idx].grid_x = gx;
                        g_desk.entries[idx].grid_y = gy;
                    }
                }
            }
        }

        *line_end = saved;
        p = line_end;
        if (*p) p++;
    }
}

static void write_desk_conf(void) {
    if (!g_desk_conf_path[0]) return;

    int fd = pozitron_vfs_open(g_desk_conf_path,
                                O_WRONLY | O_CREAT | O_TRUNC);
    if (fd < 0) return;

    const char* hdr = "# PozitronOS Desktop layout\n# Format: <name> <grid_x> <grid_y>\n";
    pozitron_vfs_write(fd, hdr, (uint32_t)poz_strlen(hdr));

    for (int i = 0; i < g_desk.entry_count; i++) {
        desk_entry_t* e = &g_desk.entries[i];
        if (e->is_trash) continue;

        char line[384];
        int pos = 0;
        int name_len = (int)poz_strlen(e->name);
        for (int j = 0; j < name_len && pos < (int)sizeof(line) - 32; j++) {
            line[pos++] = e->name[j];
        }
        line[pos++] = ' ';
        char num[16];
        pozitron_itoa(e->grid_x, num, 10);
        int nl = (int)poz_strlen(num);
        for (int j = 0; j < nl && pos < (int)sizeof(line) - 16; j++) line[pos++] = num[j];
        line[pos++] = ' ';
        pozitron_itoa(e->grid_y, num, 10);
        nl = (int)poz_strlen(num);
        for (int j = 0; j < nl && pos < (int)sizeof(line) - 2; j++) line[pos++] = num[j];
        line[pos++] = '\n';

        pozitron_vfs_write(fd, line, (uint32_t)pos);
    }

    for (int i = 0; i < g_desk.entry_count; i++) {
        desk_entry_t* e = &g_desk.entries[i];
        if (!e->is_trash) continue;

        char line[384];
        int pos = 0;
        const char* prefix = TRASH_CONF_PREFIX " ";
        int pl = (int)poz_strlen(prefix);
        for (int j = 0; j < pl; j++) line[pos++] = prefix[j];

        int name_len = (int)poz_strlen(e->name);
        for (int j = 0; j < name_len && pos < (int)sizeof(line) - 32; j++) {
            line[pos++] = e->name[j];
        }
        line[pos++] = ' ';
        char num[16];
        pozitron_itoa(e->grid_x, num, 10);
        int nl = (int)poz_strlen(num);
        for (int j = 0; j < nl && pos < (int)sizeof(line) - 16; j++) line[pos++] = num[j];
        line[pos++] = ' ';
        pozitron_itoa(e->grid_y, num, 10);
        nl = (int)poz_strlen(num);
        for (int j = 0; j < nl && pos < (int)sizeof(line) - 2; j++) line[pos++] = num[j];
        line[pos++] = '\n';

        pozitron_vfs_write(fd, line, (uint32_t)pos);
    }

    pozitron_vfs_close(fd);
}

static void desk_load_entries(void) {
    char old_selected_names[MAX_ENTRIES][256];
    int old_selected_count = 0;
    for (int i = 0; i < g_desk.entry_count && i < MAX_ENTRIES; i++) {
        if (g_desk.selected[i]) {
            poz_strncpy(old_selected_names[old_selected_count], g_desk.entries[i].name, 255);
            old_selected_count++;
        }
    }

    int anchor_name_valid = 0;
    char anchor_name[256];
    anchor_name[0] = '\0';
    if (g_desk.anchor_index >= 0 && g_desk.anchor_index < g_desk.entry_count) {
        poz_strncpy(anchor_name, g_desk.entries[g_desk.anchor_index].name, 255);
        anchor_name_valid = 1;
    }

    g_desk.entry_count = 0;

    int dir_fd = pozitron_vfs_open(g_desk.desktop_path, O_RDONLY | O_DIRECTORY);
    if (dir_fd < 0) {
        g_desk.selected_count = 0;
        g_desk.anchor_index = -1;
        g_desk.selected_index = -1;
        return;
    }

    pozitron_dirent_t dirent;
    while (pozitron_vfs_readdir(dir_fd, &dirent) > 0) {
        if (g_desk.entry_count >= MAX_ENTRIES) break;

        if (poz_strcmp(dirent.d_name, ".") == 0) continue;
        if (poz_strcmp(dirent.d_name, "..") == 0) continue;

        desk_entry_t* e = &g_desk.entries[g_desk.entry_count];
        int name_len = dirent.d_namelen;
        if (name_len > (int)sizeof(e->name) - 1) name_len = sizeof(e->name) - 1;
        for (int i = 0; i < name_len; i++) e->name[i] = dirent.d_name[i];
        e->name[name_len] = '\0';

        e->is_dir = (dirent.d_type == FS_DIRECTORY || dirent.d_type == 2);

        if (e->is_dir) {
            e->extension[0] = '\0';
            e->is_poz = 0;
        } else {
            format_extension(e->extension, e->name, sizeof(e->extension));
            e->is_poz = ext_is(e->extension, "poz");
        }

        e->is_trash = 0;
        e->grid_x = -1;
        e->grid_y = -1;

        g_desk.entry_count++;
    }
    pozitron_vfs_close(dir_fd);

    if (g_desk.entry_count < MAX_ENTRIES) {
        desk_entry_t* t = &g_desk.entries[g_desk.entry_count];
        poz_strcpy(t->name, TRASH_ENTRY_NAME);
        t->extension[0] = '\0';
        t->is_dir = 1;
        t->is_poz = 0;
        t->is_trash = 1;
        t->grid_x = -1;
        t->grid_y = -1;
        g_desk.entry_count++;
    }

    read_desk_conf();

    for (int i = 0; i < g_desk.entry_count; i++) {
        desk_entry_t* e = &g_desk.entries[i];

        int need_place = 0;
        if (e->grid_x < 0 || e->grid_y < 0) need_place = 1;
        if (e->grid_x >= max_cols_visible()) need_place = 1;
        if (e->grid_y >= max_rows_visible()) need_place = 1;

        if (need_place) {
            int nx, ny;
            if (find_free_cell(i, &nx, &ny) == 0) {
                e->grid_x = nx;
                e->grid_y = ny;
            } else {
                e->grid_x = 0;
                e->grid_y = 0;
            }
        } else {
            int conflict = is_cell_occupied(e->grid_x, e->grid_y, i);
            if (conflict >= 0) {
                int nx, ny;
                if (find_free_cell(i, &nx, &ny) == 0) {
                    e->grid_x = nx;
                    e->grid_y = ny;
                }
            }
        }
    }

    write_desk_conf();

    for (int i = 0; i < MAX_ENTRIES; i++) g_desk.selected[i] = 0;
    g_desk.selected_count = 0;

    for (int k = 0; k < old_selected_count; k++) {
        int idx = find_entry_by_name(old_selected_names[k]);
        if (idx >= 0 && !g_desk.selected[idx]) {
            g_desk.selected[idx] = 1;
            g_desk.selected_count++;
        }
    }

    if (anchor_name_valid) {
        g_desk.anchor_index = find_entry_by_name(anchor_name);
    } else {
        g_desk.anchor_index = -1;
    }

    g_desk.selected_index = -1;
    for (int i = 0; i < g_desk.entry_count; i++) {
        if (g_desk.selected[i]) { g_desk.selected_index = i; }
    }
}

static void icon_rect_by_grid(int gx, int gy, int* out_x, int* out_y, int* out_w, int* out_h) {
    *out_x = ICON_PAD_X + gx * ICON_AREA_W;
    *out_y = ICON_PAD_Y + gy * ICON_AREA_H;
    *out_w = ICON_AREA_W;
    *out_h = ICON_AREA_H;
}

static void icon_rect(int index, int* out_x, int* out_y, int* out_w, int* out_h) {
    if (index < 0 || index >= g_desk.entry_count) {
        *out_x = 0; *out_y = 0; *out_w = 0; *out_h = 0;
        return;
    }
    desk_entry_t* e = &g_desk.entries[index];
    icon_rect_by_grid(e->grid_x, e->grid_y, out_x, out_y, out_w, out_h);
}

static int hit_test_icon(int mx, int my) {
    for (int i = 0; i < g_desk.entry_count; i++) {
        int ix, iy, iw, ih;
        icon_rect(i, &ix, &iy, &iw, &ih);
        if (mx >= ix && mx < ix + iw && my >= iy && my < iy + ih) return i;
    }
    return -1;
}

static void mouse_to_cell(int mx, int my, int* out_cx, int* out_cy) {
    int cx = (mx - ICON_PAD_X) / ICON_AREA_W;
    int cy = (my - ICON_PAD_Y) / ICON_AREA_H;
    if (cx < 0) cx = 0;
    if (cy < 0) cy = 0;
    if (cx >= MAX_GRID_COLS) cx = MAX_GRID_COLS - 1;
    if (cy >= MAX_GRID_ROWS) cy = MAX_GRID_ROWS - 1;
    *out_cx = cx;
    *out_cy = cy;
}

static void draw_entry_icon(int index, int cx, int cy) {
    if (index < 0 || index >= g_desk.entry_count) return;
    desk_entry_t* e = &g_desk.entries[index];

    pozbmp_t* icon = NULL;

    if (e->is_trash) {
        mime_entry_t* m = find_mime_for_ext("trash");
        if (m) icon = get_mime_icon(m);
    } else if (e->is_dir) {
        mime_entry_t* m = find_mime_for_ext("dir");
        if (m) icon = get_mime_icon(m);
    } else if (e->is_poz) {
        mime_entry_t* m = find_mime_for_ext("poz");
        if (m) icon = get_mime_icon(m);
    } else {
        mime_entry_t* m = find_mime_for_ext(e->extension);
        if (m) icon = get_mime_icon(m);
    }

    if (!icon) {
        load_unknown_icon();
        icon = g_unknown_icon;
    }

    int draw_x = cx + (ICON_AREA_W - ICON_DISPLAY_SIZE) / 2;
    int draw_y = cy + (ICON_H - ICON_DISPLAY_SIZE) / 2;

    if (icon && icon->pixels) {
        pozbmp_draw(icon, g_fb, (int)g_fb_width, (int)g_fb_height,
                    draw_x, draw_y, ICON_DISPLAY_SIZE);
    }
}

static int dk_fit_bytes(const char* s, int max_px) {
    if (!s || max_px <= 0) return 0;
    int pos = 0;
    int used = 0;
    while (s[pos]) {
        uint32_t cp;
        int n;
        if (dk_utf8_decode_one(s + pos, &cp, &n) <= 0 || n <= 0) break;
        int adv = dk_glyph_advance(cp);
        if (used + adv > max_px) break;
        used += adv;
        pos += n;
    }
    return pos;
}

static void draw_label(int x, int y, int w, int h, const char* text,
                       uint32_t bg, uint32_t fg, int is_last_selected) {
    if (!text) return;
    int lh = dk_font_line_height();
    int row_h = lh + LABEL_LINE_PAD;
    int lines = h / row_h;
    if (lines < 1) lines = 1;
    if (w < 4) w = 4;

    int total_bytes = (int)poz_strlen(text);
    int total_px = dk_text_width_bytes(text, total_bytes);

    app_draw_rect(x, y, w, h, bg);

    if (is_last_selected) {
        int draw_bytes = total_bytes;
        int use_ellipsis = 0;
        if (total_px > w) {
            int ell_px = dk_glyph_advance('.') * 3;
            int avail_px = w - ell_px;
            if (avail_px < 0) avail_px = 0;
            draw_bytes = dk_fit_bytes(text, avail_px);
            use_ellipsis = 1;
        }

        int body_px = dk_text_width_bytes(text, draw_bytes);
        int ell_px = use_ellipsis ? (dk_glyph_advance('.') * 3) : 0;
        int text_w = body_px + ell_px;
        int text_x = x + (w - text_w) / 2;
        if (text_x < x) text_x = x;

        dk_draw_run_bytes(text_x, y + LABEL_LINE_PAD / 2, text, draw_bytes, fg);
        if (use_ellipsis) {
            dk_draw_ellipsis(text_x + body_px, y + LABEL_LINE_PAD / 2, fg);
        }
        return;
    }

    int start = 0;
    for (int ln = 0; ln < lines; ln++) {
        if (start >= total_bytes || !text[start]) break;

        int rem_bytes = total_bytes - start;
        int rem_px = dk_text_width_bytes(text + start, rem_bytes);
        int is_last_line = (ln == lines - 1);
        int use_ellipsis = 0;
        int cur_bytes = 0;

        if (rem_px <= w) {
            cur_bytes = rem_bytes;
        } else if (!is_last_line) {
            cur_bytes = dk_fit_bytes(text + start, w);
            if (cur_bytes <= 0) {
                uint32_t cp;
                int n;
                if (dk_utf8_decode_one(text + start, &cp, &n) > 0 && n > 0) cur_bytes = n;
                else break;
            }
        } else {
            int ell_px = dk_glyph_advance('.') * 3;
            int avail_px = w - ell_px;
            if (avail_px < 0) avail_px = 0;
            cur_bytes = dk_fit_bytes(text + start, avail_px);
            use_ellipsis = 1;
        }

        int body_px = dk_text_width_bytes(text + start, cur_bytes);
        int ell_px = use_ellipsis ? (dk_glyph_advance('.') * 3) : 0;
        int line_w = body_px + ell_px;
        int line_x = x + (w - line_w) / 2;
        if (line_x < x) line_x = x;
        int ty = y + ln * row_h + LABEL_LINE_PAD / 2;

        dk_draw_run_bytes(line_x, ty, text + start, cur_bytes, fg);
        if (use_ellipsis) {
            dk_draw_ellipsis(line_x + body_px, ty, fg);
        }

        start += cur_bytes;
    }
}

static void draw_rename_label(int x, int y, int w, const char* text, int cursor_bytes) {
    int lh = dk_font_line_height();
    int box_h = lh + 4;
    if (w < 4) w = 4;

    app_draw_rect(x, y, w, box_h, COL_RENAME_BG);
    app_draw_rect_outline(x, y, w, box_h, 0xFF808080);

    int inner_w = w - 4;
    if (inner_w < 1) inner_w = 1;
    int vis_bytes = dk_fit_bytes(text, inner_w);
    int text_x = x + 2;
    int ty = y + 2;

    dk_draw_run_bytes(text_x, ty, text, vis_bytes, COL_RENAME_TEXT);

    if (cursor_bytes >= 0 && g_desk.rename_cursor_visible) {
        int cb = cursor_bytes;
        if (cb > vis_bytes) cb = vis_bytes;
        int cx = text_x + dk_text_width_bytes(text, cb);
        if (cx >= x + 1 && cx < x + w - 1) {
            app_draw_rect(cx, y + 2, 1, box_h - 4, 0xFF000000);
        }
    }
}

static void render_desk(void) {
    if (!g_fb) return;
    if (g_fb_width != g_desk.client_width || g_fb_height != g_desk.client_height) {
        return;
    }

    int lh = dk_font_line_height();
    int row_h = lh + LABEL_LINE_PAD;

    for (uint32_t i = 0; i < g_fb_width * g_fb_height; i++) {
        g_fb[i] = 0x00000000;
    }

    if (g_desk.drag_active && g_desk.drop_valid) {
        for (int i = 0; i < g_desk.entry_count; i++) {
            if (!g_desk.selected[i]) continue;

            int tx = g_desk.drop_cell_x + g_desk.drag_rel_dx[i];
            int ty = g_desk.drop_cell_y + g_desk.drag_rel_dy[i];

            int ix, iy, iw, ih;
            icon_rect_by_grid(tx, ty, &ix, &iy, &iw, &ih);
            app_draw_rect(ix + 2, iy + 2, iw - 4, ih - 4, COL_DROP_TARGET);
        }
    }

    for (int i = 0; i < g_desk.entry_count; i++) {
        if (g_desk.drag_active && g_desk.selected[i]) continue;

        int ix, iy, iw, ih;
        icon_rect(i, &ix, &iy, &iw, &ih);

        desk_entry_t* e = &g_desk.entries[i];

        if (g_desk.pending_delete_active && g_desk.selected[i]) {
            app_draw_rect(ix + 2, iy + 2, iw - 4, ih - 4,
                          g_desk.pending_delete_blink ? COL_DELETE_BG : col_sel_bg());
        } else if (g_desk.selected[i]) {
            app_draw_rect(ix + 2, iy + 2, iw - 4, ih - 4, col_sel_bg());
        } else if (i == g_desk.hover_index) {
            app_draw_rect(ix + 2, iy + 2, iw - 4, ih - 4, col_hover_bg());
        }

        draw_entry_icon(i, ix, iy);

        int is_last_sel = (i == g_desk.selected_index);
        int label_w = iw - 8;
        if (label_w < 4) label_w = 4;
        int label_lines = 1;
        if (!is_last_sel) {
            int name_px = dk_text_width_bytes(e->name, (int)poz_strlen(e->name));
            if (name_px > label_w) {
                label_lines = 2;
            }
        }
        int label_h = label_lines * row_h;
        int label_y = iy + ICON_H + 4;

        uint32_t label_bg = g_desk.selected[i] ? col_sel_bg() : COL_LABEL_BG;
        uint32_t label_fg = g_desk.selected[i] ? COL_SEL_TEXT : COL_LABEL_TEXT;

        if (i == g_desk.renaming_index) {
            draw_rename_label(ix + 4, label_y, label_w,
                              g_desk.rename_buffer, g_desk.rename_length);
        } else {
            draw_label(ix + 4, label_y, label_w, label_h,
                       e->name, label_bg, label_fg, is_last_sel);
        }
    }

    if (g_desk.drag_active) {
        for (int i = 0; i < g_desk.entry_count; i++) {
            if (!g_desk.selected[i]) continue;

            int tx = g_desk.drop_cell_x + g_desk.drag_rel_dx[i];
            int ty = g_desk.drop_cell_y + g_desk.drag_rel_dy[i];

            if (tx < 0 || ty < 0) continue;
            if (tx >= max_cols_visible() || ty >= max_rows_visible()) continue;

            int ix, iy, iw, ih;
            icon_rect_by_grid(tx, ty, &ix, &iy, &iw, &ih);

            desk_entry_t* e = &g_desk.entries[i];
            int label_w = iw - 8;
            if (label_w < 4) label_w = 4;
            app_draw_rect(ix + 2, iy + 2, iw - 4, ih - 4, COL_DRAG_GHOST);
            draw_entry_icon(i, ix, iy);
            draw_label(ix + 4, iy + ICON_H + 4, label_w, row_h * 2,
                       e->name, COL_DRAG_GHOST, COL_LABEL_TEXT, 0);
        }
    }

    if (g_desk.lasso_active) {
        int lx1 = g_desk.lasso_start_x;
        int ly1 = g_desk.lasso_start_y;
        int lx2 = g_desk.lasso_cur_x;
        int ly2 = g_desk.lasso_cur_y;
        if (lx1 > lx2) { int t = lx1; lx1 = lx2; lx2 = t; }
        if (ly1 > ly2) { int t = ly1; ly1 = ly2; ly2 = t; }

        int lw = lx2 - lx1;
        int l_box_h = ly2 - ly1;
        if (lw > 1 && l_box_h > 1) {
            app_draw_rect_outline(lx1, ly1, lw, l_box_h, 0xFF606060);
            app_draw_rect_outline(lx1 + 1, ly1 + 1, lw - 2, l_box_h - 2, 0xFF606060);
        }
    }

    pozitron_blit(g_desk.window_id, 0, 0,
                  (int)g_desk.client_width, (int)g_desk.client_height, g_fb);
    pozitron_flush_window(g_desk.window_id);
}

static void build_full_path(const char* name, char* out, int out_size) {
    int pos = 0;
    while (g_desk.desktop_path[pos] && pos < out_size - 1) {
        out[pos] = g_desk.desktop_path[pos]; pos++;
    }
    if (pos > 0 && out[pos - 1] != '/' && pos < out_size - 1) out[pos++] = '/';
    int i = 0;
    while (name[i] && pos < out_size - 1) out[pos++] = name[i++];
    out[pos] = '\0';
}

static void spawn_viewer(const char* viewer_path, const char* file_path) {
    vfs_stat_t st;
    if (pozitron_vfs_stat(viewer_path, &st) != 0) {
        pozitron_show_notif(POZ_NOTIF_ERROR, "Pozitron Desktop", "Viewer not found");
        return;
    }

    const char* viewer_name = viewer_path;
    for (const char* q = viewer_path; *q; q++) {
        if (*q == '/') viewer_name = q + 1;
    }

    const char* argv[3];
    argv[0] = viewer_name;
    argv[1] = file_path;
    argv[2] = NULL;

    pozitron_create_args(viewer_path, 2, argv);
}

static void open_trash(void) {
    const char* explorer_path = "/PozitronOS/Sys32/pozexpl.poz";
    vfs_stat_t st;
    if (pozitron_vfs_stat(explorer_path, &st) != 0) {
        pozitron_show_notif(POZ_NOTIF_ERROR, "Pozitron Desktop",
                            "pozexpl.poz not found");
        return;
    }

    const char* argv[2];
    argv[0] = "pozexpl.poz";
    argv[1] = "trash:";

    pozitron_create_args(explorer_path, 2, argv);
}

static void open_entry(int index) {
    if (index < 0 || index >= g_desk.entry_count) return;

    desk_entry_t* e = &g_desk.entries[index];

    if (e->is_trash) {
        open_trash();
        return;
    }

    char full_path[PATH_MAX_LEN];
    build_full_path(e->name, full_path, sizeof(full_path));

    if (e->is_dir) {
        const char* dir_viewer = get_viewer_for_ext("dir");
        if (dir_viewer) {
            spawn_viewer(dir_viewer, full_path);
        } else {
            pozitron_show_notif(POZ_NOTIF_INFO, "Pozitron Desktop",
                                "No association for directories");
        }
        return;
    }

    if (e->is_poz) {
        pozitron_create(full_path);
        return;
    }

    const char* viewer_path = get_viewer_for_ext(e->extension);
    if (!viewer_path) {
        char msg[128];
        poz_strcpy(msg, "No association for .");
        if (e->extension[0]) poz_strcat(msg, e->extension);
        else poz_strcat(msg, "(none)");
        pozitron_show_notif(POZ_NOTIF_INFO, "Pozitron Desktop", msg);
        return;
    }

    spawn_viewer(viewer_path, full_path);
}

static void check_window_resize(void) {
    window_info_t info;
    if (pozitron_get_window_info(g_desk.window_id, &info) != 0) return;

    uint32_t nw = info.width;
    uint32_t nh = info.height;

    if (nw != g_desk.last_width || nh != g_desk.last_height) {
        g_desk.width = nw;
        g_desk.height = nh;
        g_desk.client_width = info.client_width;
        g_desk.client_height = info.client_height;
        g_desk.title_height = info.title_height;

        if (desk_realloc_fb(g_desk.client_width, g_desk.client_height) != 0) return;

        g_desk.last_width = nw;
        g_desk.last_height = nh;
        g_desk.needs_layout_update = 1;
    }
}

static void clear_selection(void) {
    for (int i = 0; i < MAX_ENTRIES; i++) g_desk.selected[i] = 0;
    g_desk.selected_count = 0;
    g_desk.selected_index = -1;
    g_desk.anchor_index = -1;
}

static void select_single(int idx) {
    clear_selection();
    if (idx >= 0 && idx < g_desk.entry_count) {
        g_desk.selected[idx] = 1;
        g_desk.selected_count = 1;
        g_desk.anchor_index = idx;
        g_desk.selected_index = idx;
    } else {
        g_desk.anchor_index = -1;
        g_desk.selected_index = -1;
    }
}

static void toggle_selection(int idx) {
    if (idx < 0 || idx >= g_desk.entry_count) return;
    if (g_desk.selected[idx]) {
        g_desk.selected[idx] = 0;
        g_desk.selected_count--;
        if (g_desk.selected_index == idx) {
            g_desk.selected_index = -1;
            for (int i = 0; i < g_desk.entry_count; i++) {
                if (g_desk.selected[i]) { g_desk.selected_index = i; }
            }
        }
    } else {
        g_desk.selected[idx] = 1;
        g_desk.selected_count++;
        g_desk.selected_index = idx;
    }
    g_desk.anchor_index = idx;
}

static void select_range(int idx) {
    if (idx < 0 || idx >= g_desk.entry_count) return;
    if (g_desk.anchor_index < 0 || g_desk.anchor_index >= g_desk.entry_count) {
        select_single(idx);
        return;
    }

    int a = g_desk.anchor_index;
    int b = idx;
    if (a > b) { int t = a; a = b; b = t; }

    clear_selection();
    for (int i = a; i <= b; i++) {
        g_desk.selected[i] = 1;
        g_desk.selected_count++;
    }
    g_desk.selected_index = idx;
}

static void select_all(void) {
    clear_selection();
    for (int i = 0; i < g_desk.entry_count; i++) {
        g_desk.selected[i] = 1;
        g_desk.selected_count++;
    }
    if (g_desk.entry_count > 0) {
        g_desk.anchor_index = 0;
        g_desk.selected_index = g_desk.entry_count - 1;
    }
}

static void start_drag_group(void) {
    int idx = g_desk.pressed_index;
    if (idx < 0 || idx >= g_desk.entry_count) return;

    for (int i = 0; i < g_desk.entry_count; i++) {
        if (g_desk.selected[i]) {
            g_desk.drag_rel_dx[i] = g_desk.entries[i].grid_x - g_desk.entries[idx].grid_x;
            g_desk.drag_rel_dy[i] = g_desk.entries[i].grid_y - g_desk.entries[idx].grid_y;
        } else {
            g_desk.drag_rel_dx[i] = 0;
            g_desk.drag_rel_dy[i] = 0;
        }
    }
}

static void finish_drag_group(void) {
    if (!g_desk.drop_valid) return;

    int max_c = max_cols_visible();
    int max_r = max_rows_visible();

    int all_fit = 1;
    for (int i = 0; i < g_desk.entry_count; i++) {
        if (!g_desk.selected[i]) continue;
        int tx = g_desk.drop_cell_x + g_desk.drag_rel_dx[i];
        int ty = g_desk.drop_cell_y + g_desk.drag_rel_dy[i];
        if (tx < 0 || ty < 0 || tx >= max_c || ty >= max_r) {
            all_fit = 0;
            break;
        }
    }
    if (!all_fit) return;

    int new_pos_x[MAX_ENTRIES];
    int new_pos_y[MAX_ENTRIES];
    int is_moving[MAX_ENTRIES];

    for (int i = 0; i < MAX_ENTRIES; i++) {
        new_pos_x[i] = g_desk.entries[i].grid_x;
        new_pos_y[i] = g_desk.entries[i].grid_y;
        is_moving[i] = 0;
    }

    for (int i = 0; i < g_desk.entry_count; i++) {
        if (!g_desk.selected[i]) continue;
        new_pos_x[i] = g_desk.drop_cell_x + g_desk.drag_rel_dx[i];
        new_pos_y[i] = g_desk.drop_cell_y + g_desk.drag_rel_dy[i];
        is_moving[i] = 1;
    }

    for (int i = 0; i < g_desk.entry_count; i++) {
        if (is_moving[i]) continue;

        int needs_move = 0;
        for (int j = 0; j < g_desk.entry_count; j++) {
            if (!is_moving[j]) continue;
            if (new_pos_x[j] == g_desk.entries[i].grid_x &&
                new_pos_y[j] == g_desk.entries[i].grid_y) {
                needs_move = 1;
                break;
            }
        }
        if (!needs_move) continue;

        int found = 0;
        for (int radius = 1; radius < MAX_GRID_COLS + MAX_GRID_ROWS && !found; radius++) {
            for (int dy = -radius; dy <= radius && !found; dy++) {
                for (int dx = -radius; dx <= radius && !found; dx++) {
                    if (app_abs(dx) + app_abs(dy) != radius) continue;
                    int nx = g_desk.entries[i].grid_x + dx;
                    int ny = g_desk.entries[i].grid_y + dy;
                    if (nx < 0 || ny < 0 || nx >= max_c || ny >= max_r) continue;

                    int occupied = 0;
                    for (int k = 0; k < g_desk.entry_count; k++) {
                        if (k == i) continue;
                        if (new_pos_x[k] == nx && new_pos_y[k] == ny) {
                            occupied = 1; break;
                        }
                    }
                    if (!occupied) {
                        new_pos_x[i] = nx;
                        new_pos_y[i] = ny;
                        found = 1;
                    }
                }
            }
        }
    }

    for (int i = 0; i < g_desk.entry_count; i++) {
        g_desk.entries[i].grid_x = new_pos_x[i];
        g_desk.entries[i].grid_y = new_pos_y[i];
    }

    write_desk_conf();
}

static void rename_begin(void) {
    if (g_desk.selected_count != 1) return;

    int idx = -1;
    for (int i = 0; i < g_desk.entry_count; i++) {
        if (g_desk.selected[i]) { idx = i; break; }
    }
    if (idx < 0) return;

    g_desk.renaming_index = idx;
    poz_strncpy(g_desk.rename_buffer, g_desk.entries[idx].name,
                sizeof(g_desk.rename_buffer) - 1);
    g_desk.rename_buffer[sizeof(g_desk.rename_buffer) - 1] = '\0';
    g_desk.rename_length = (int)poz_strlen(g_desk.rename_buffer);
    g_desk.rename_cursor_visible = 1;
    g_desk.rename_last_blink_ms = pozitron_get_ticks() * 10;
}

static void rename_commit(void) {
    if (g_desk.renaming_index < 0 ||
        g_desk.renaming_index >= g_desk.entry_count) {
        g_desk.renaming_index = -1;
        return;
    }
    if (g_desk.rename_length == 0) {
        g_desk.renaming_index = -1;
        return;
    }

    desk_entry_t* e = &g_desk.entries[g_desk.renaming_index];

    if (poz_strcmp(e->name, g_desk.rename_buffer) == 0) {
        g_desk.renaming_index = -1;
        return;
    }

    if (e->is_trash) {
        poz_strncpy(e->name, g_desk.rename_buffer, sizeof(e->name) - 1);
        e->name[sizeof(e->name) - 1] = '\0';
        g_desk.renaming_index = -1;
        write_desk_conf();
        return;
    }

    char old_path[PATH_MAX_LEN];
    char new_path[PATH_MAX_LEN];
    build_full_path(e->name, old_path, sizeof(old_path));
    build_full_path(g_desk.rename_buffer, new_path, sizeof(new_path));

    pozitron_vfs_rename(old_path, new_path);
    g_desk.renaming_index = -1;

    desk_load_entries();
}

static void rename_cancel(void) {
    g_desk.renaming_index = -1;
}

static void delete_start_or_confirm(void) {
    if (g_desk.selected_count == 0) return;

    int has_real = 0;
    for (int i = 0; i < g_desk.entry_count; i++) {
        if (!g_desk.selected[i]) continue;
        if (g_desk.entries[i].is_trash) continue;
        has_real = 1;
        break;
    }
    if (!has_real) return;

    uint32_t now = pozitron_get_ticks() * 10;

    if (!g_desk.pending_delete_active) {
        g_desk.pending_delete_active = 1;
        g_desk.pending_delete_start_ms = now;
        g_desk.pending_delete_blink = 1;
        g_desk.pending_delete_last_blink_ms = now;
        return;
    }

    if (now - g_desk.pending_delete_start_ms < DELETE_CONFIRM_MS) {
        uint32_t total = 0;
        int count = 0;
        char paths_buf[MAX_ENTRIES][PATH_MAX_LEN];

        for (int i = 0; i < g_desk.entry_count; i++) {
            if (!g_desk.selected[i]) continue;
            if (g_desk.entries[i].is_trash) continue;
            if (count >= MAX_ENTRIES) break;

            build_full_path(g_desk.entries[i].name, paths_buf[count], PATH_MAX_LEN);
            total += (uint32_t)poz_strlen(paths_buf[count]) + 1;
            count++;
        }

        g_desk.pending_delete_active = 0;

        if (count > 0) {
            char* blob = (char*)desk_malloc(total);
            if (blob) {
                uint32_t pos = 0;
                for (int i = 0; i < count; i++) {
                    int len = (int)poz_strlen(paths_buf[i]);
                    for (int k = 0; k < len; k++) blob[pos++] = paths_buf[i][k];
                    blob[pos++] = '\0';
                }

                pozitron_fs_opbuf_push(POZ_FS_OP_TRASH, blob, total, (uint32_t)count);
                desk_free(blob);

                vfs_stat_t st;
                if (pozitron_vfs_stat(FS_ACTDO_PATH, &st) == 0) {
                    const char* argv[2];
                    argv[0] = "fsactdo.poz";
                    argv[1] = "/";
                    pozitron_create_args(FS_ACTDO_PATH, 2, argv);
                }
            }
        }
    } else {
        g_desk.pending_delete_active = 0;
    }
}

static void desk_action_copy_or_cut(int is_cut) {
    if (g_desk.selected_count == 0) return;

    uint32_t total = 0;
    int count = 0;
    char paths_buf[MAX_ENTRIES][PATH_MAX_LEN];

    for (int i = 0; i < g_desk.entry_count; i++) {
        if (!g_desk.selected[i]) continue;
        if (count >= MAX_ENTRIES) break;
        if (g_desk.entries[i].is_trash) continue;

        build_full_path(g_desk.entries[i].name, paths_buf[count], PATH_MAX_LEN);
        total += (uint32_t)poz_strlen(paths_buf[count]) + 1;
        count++;
    }

    if (count == 0) return;

    char* blob = (char*)desk_malloc(total);
    if (!blob) return;

    uint32_t pos = 0;
    for (int i = 0; i < count; i++) {
        int len = (int)poz_strlen(paths_buf[i]);
        for (int k = 0; k < len; k++) blob[pos++] = paths_buf[i][k];
        blob[pos++] = '\0';
    }

    uint32_t op = is_cut ? POZ_FS_OP_MOVE : POZ_FS_OP_COPY;
    pozitron_fs_opbuf_push(op, blob, total, (uint32_t)count);
    desk_free(blob);
}

static void desk_action_paste(void) {
    if (pozitron_fs_opbuf_count() <= 0) {
        pozitron_show_notif(POZ_NOTIF_INFO, "Pozitron Desktop",
                            "Nothing to paste");
        return;
    }

    vfs_stat_t st;
    if (pozitron_vfs_stat(FS_ACTDO_PATH, &st) != 0) {
        pozitron_show_notif(POZ_NOTIF_ERROR, "Pozitron Desktop",
                            "fsactdo.poz not found");
        return;
    }

    const char* argv[2];
    argv[0] = "fsactdo.poz";
    argv[1] = g_desk.desktop_path;

    pozitron_create_args(FS_ACTDO_PATH, 2, argv);
}

static void build_paths(void) {
    int pos = 0;
    const char* pfx = "/users/";
    while (*pfx && pos < PATH_MAX_LEN - 1) g_desk_conf_path[pos++] = *pfx++;
    const char* u = g_desk.username;
    while (*u && pos < PATH_MAX_LEN - 32) g_desk_conf_path[pos++] = *u++;
    const char* sfx = "/conf/pozdesk.conf";
    while (*sfx && pos < PATH_MAX_LEN - 1) g_desk_conf_path[pos++] = *sfx++;
    g_desk_conf_path[pos] = '\0';

    pos = 0;
    pfx = "/users/";
    while (*pfx && pos < PATH_MAX_LEN - 1) g_assoc_path[pos++] = *pfx++;
    u = g_desk.username;
    while (*u && pos < PATH_MAX_LEN - 32) g_assoc_path[pos++] = *u++;
    sfx = "/conf/associations.conf";
    while (*sfx && pos < PATH_MAX_LEN - 1) g_assoc_path[pos++] = *sfx++;
    g_assoc_path[pos] = '\0';

    pos = 0;
    pfx = "/users/";
    while (*pfx && pos < PATH_MAX_LEN - 1) g_theme_conf_path[pos++] = *pfx++;
    u = g_desk.username;
    while (*u && pos < PATH_MAX_LEN - 32) g_theme_conf_path[pos++] = *u++;
    sfx = "/conf/colors.conf";
    while (*sfx && pos < PATH_MAX_LEN - 1) g_theme_conf_path[pos++] = *sfx++;
    g_theme_conf_path[pos] = '\0';

    vfs_stat_t st;
    if (pozitron_vfs_stat(g_assoc_path, &st) != 0) {
        pos = 0;
        const char* g = GLOBAL_ASSOC;
        while (*g && pos < PATH_MAX_LEN - 1) g_assoc_path[pos++] = *g++;
        g_assoc_path[pos] = '\0';
    }
    if (pozitron_vfs_stat(g_theme_conf_path, &st) != 0) {
        pos = 0;
        const char* g = GLOBAL_THEME;
        while (*g && pos < PATH_MAX_LEN - 1) g_theme_conf_path[pos++] = *g++;
        g_theme_conf_path[pos] = '\0';
    }
}

int main(int argc, char** argv) {
    (void)argc;
    (void)argv;

    g_desk.entry_count = 0;
    g_desk.selected_count = 0;
    g_desk.anchor_index = -1;
    g_desk.selected_index = -1;
    g_desk.hover_index = -1;

    g_desk.pressed = 0;
    g_desk.pressed_index = -1;
    g_desk.press_x = 0;
    g_desk.press_y = 0;
    g_desk.drag_active = 0;

    g_desk.drop_cell_x = -1;
    g_desk.drop_cell_y = -1;
    g_desk.drop_valid = 0;

    g_desk.lasso_active = 0;
    g_desk.lasso_start_x = 0;
    g_desk.lasso_start_y = 0;
    g_desk.lasso_cur_x = 0;
    g_desk.lasso_cur_y = 0;

    g_desk.pending_click = 0;
    g_desk.pending_click_index = -1;
    g_desk.pending_click_time = 0;

    g_desk.renaming_index = -1;
    g_desk.rename_buffer[0] = '\0';
    g_desk.rename_length = 0;
    g_desk.rename_cursor_visible = 1;
    g_desk.rename_last_blink_ms = 0;

    g_desk.pending_delete_active = 0;
    g_desk.pending_delete_start_ms = 0;
    g_desk.pending_delete_blink = 0;
    g_desk.pending_delete_last_blink_ms = 0;

    g_desk.watch_id = -1;
    g_desk.assoc_watch_id = -1;

    g_desk_conf_path[0] = '\0';
    g_assoc_path[0] = '\0';
    g_theme_conf_path[0] = '\0';

    for (int i = 0; i < MAX_ENTRIES; i++) {
        g_desk.selected[i] = 0;
        g_desk.drag_rel_dx[i] = 0;
        g_desk.drag_rel_dy[i] = 0;
    }

    g_desk.last_width = 0;
    g_desk.last_height = 0;
    g_desk.needs_layout_update = 0;
    g_desk.desktop_path[0] = '\0';
    g_desk.username[0] = '\0';

    if (pozitron_get_username(g_desk.username, sizeof(g_desk.username)) <= 0) {
        poz_strcpy(g_desk.username, "root");
    }

    poz_strcpy(g_desk.desktop_path, "/users/");
    poz_strcat(g_desk.desktop_path, g_desk.username);
    poz_strcat(g_desk.desktop_path, "/Desktop");

    build_paths();
    load_mime_db();

    win_params_t wp;
    wp.title = "Pozitron Desktop";
    wp.x = 0;
    wp.y = 0;
    wp.width = 4096;
    wp.height = 2160;
    wp.flags = WINDOW_TRANSPARENT | WINDOW_NO_TASKBAR;

    g_desk.window_id = pozitron_create_window(&wp);
    if (g_desk.window_id < 0) {
        pozitron_write("[DESK] window create failed\n");
        pozitron_exit(1);
    }

    if (pozitron_enable_canvas(g_desk.window_id) != 0) {
        pozitron_write("[DESK] canvas enable failed\n");
        pozitron_close_window(g_desk.window_id);
        pozitron_exit(1);
    }

    pozitron_enable_input(g_desk.window_id, 1);

    window_info_t info;
    if (pozitron_get_window_info(g_desk.window_id, &info) == 0) {
        g_desk.width = info.width;
        g_desk.height = info.height;
        g_desk.client_width = info.client_width;
        g_desk.client_height = info.client_height;
        g_desk.title_height = info.title_height;
        g_desk.last_width = info.width;
        g_desk.last_height = info.height;
    } else {
        g_desk.width = 1024;
        g_desk.height = 768;
        g_desk.client_width = 1024;
        g_desk.client_height = 768;
        g_desk.title_height = 0;
        g_desk.last_width = 1024;
        g_desk.last_height = 768;
    }

    if (desk_realloc_fb(g_desk.client_width, g_desk.client_height) != 0) {
        pozitron_write("[DESK] framebuffer alloc failed\n");
        pozitron_close_window(g_desk.window_id);
        pozitron_exit(1);
    }

    load_theme();
    subscribe_theme(g_desk.window_id);

    char watch_path[PATH_MAX_LEN];
    poz_strcpy(watch_path, g_desk.desktop_path);
    {
        int wl = (int)poz_strlen(watch_path);
        if (wl > 0 && watch_path[wl - 1] != '/') poz_strcat(watch_path, "/");
    }

    g_desk.watch_id = pozitron_fs_watch_add(watch_path, g_desk.window_id);
    if (g_desk.watch_id < 0) {
        pozitron_write("[DESK] fs_watch_add (dir) failed\n");
        g_desk.watch_id = -1;
    }

    g_desk.assoc_watch_id = pozitron_fs_watch_add(g_assoc_path, g_desk.window_id);
    if (g_desk.assoc_watch_id < 0) {
        pozitron_write("[DESK] fs_watch_add (assoc) failed\n");
        g_desk.assoc_watch_id = -1;
    }

    desk_load_entries();
    render_desk();

    int running = 1;
    uint32_t resize_check_counter = 0;

    while (running) {
        int need_redraw = 0;
        uint32_t now_ms = pozitron_get_ticks() * 10;

        resize_check_counter++;
        if (resize_check_counter >= 3) {
            resize_check_counter = 0;
            check_window_resize();
            if (g_desk.needs_layout_update) {
                g_desk.needs_layout_update = 0;
                need_redraw = 1;
            }
        }

        if (g_desk.pending_click &&
            (now_ms - g_desk.pending_click_time) >= DOUBLE_CLICK_MS) {
            g_desk.pending_click = 0;
            g_desk.pending_click_index = -1;
        }

        if (g_desk.renaming_index >= 0) {
            if (now_ms - g_desk.rename_last_blink_ms >= CURSOR_BLINK_MS) {
                g_desk.rename_cursor_visible = !g_desk.rename_cursor_visible;
                g_desk.rename_last_blink_ms = now_ms;
                need_redraw = 1;
            }
        }

        if (g_desk.pending_delete_active) {
            if (now_ms - g_desk.pending_delete_start_ms >= DELETE_CONFIRM_MS) {
                g_desk.pending_delete_active = 0;
                need_redraw = 1;
            } else if (now_ms - g_desk.pending_delete_last_blink_ms >= 250) {
                g_desk.pending_delete_blink = !g_desk.pending_delete_blink;
                g_desk.pending_delete_last_blink_ms = now_ms;
                need_redraw = 1;
            }
        }

        event_t ev;
        while (pozitron_poll_event(g_desk.window_id, &ev)) {
            if (ev.type == POZ_EVENT_BUTTON_CLICK) {
                running = 0;
                break;
            }
        }
        if (!running) break;

        input_event_t ie;
        while (pozitron_poll_input(g_desk.window_id, &ie)) {
            if (ie.type == POZ_EVENT_FS_CHANGE) {
                int wid = (int)ie.fs.watch_id;
                if (g_theme_watch_id >= 0 && wid == g_theme_watch_id) {
                    load_theme();
                    need_redraw = 1;
                    continue;
                }

                if (g_desk.assoc_watch_id >= 0 && wid == g_desk.assoc_watch_id) {
                    load_mime_db();
                    if (g_desk.assoc_watch_id >= 0) {
                        pozitron_fs_watch_remove(g_desk.assoc_watch_id);
                        g_desk.assoc_watch_id = -1;
                    }
                    g_desk.assoc_watch_id = pozitron_fs_watch_add(g_assoc_path, g_desk.window_id);
                    need_redraw = 1;
                    continue;
                }

                if (g_desk.watch_id >= 0 && wid == g_desk.watch_id) {
                    if (!g_desk.drag_active && !g_desk.pressed) {
                        desk_load_entries();
                        need_redraw = 1;
                    }
                    continue;
                }
                continue;
            }

            if (ie.type == POZ_EVENT_KEY_DOWN) {
                uint8_t  code = ie.key.scancode;
                uint8_t  mods = ie.key.modifiers;
                uint32_t cp   = ie.key.codepoint;

                if (g_desk.renaming_index >= 0) {
                    if (code == POZ_KEY_ENTER) {
                        rename_commit();
                        need_redraw = 1;
                    } else if (code == POZ_KEY_ESC) {
                        rename_cancel();
                        need_redraw = 1;
                    } else if (code == POZ_KEY_BACKSPACE) {
                        if (g_desk.rename_length > 0) {
                            g_desk.rename_length--;
                            g_desk.rename_buffer[g_desk.rename_length] = '\0';
                            need_redraw = 1;
                        }
                    } else if (cp >= 0x20 && cp != 0x7F) {
                        char bytes[4];
                        int n = dk_utf8_encode(cp, bytes);
                        if (n > 0 &&
                            g_desk.rename_length + n < (int)sizeof(g_desk.rename_buffer)) {
                            for (int b = 0; b < n; b++) {
                                g_desk.rename_buffer[g_desk.rename_length++] = bytes[b];
                            }
                            g_desk.rename_buffer[g_desk.rename_length] = '\0';
                            need_redraw = 1;
                        }
                    }
                    continue;
                }

                if (code == POZ_KEY_C && (mods & POZ_MOD_CTRL)) {
                    desk_action_copy_or_cut(0);
                    continue;
                }
                if (code == POZ_KEY_X && (mods & POZ_MOD_CTRL)) {
                    desk_action_copy_or_cut(1);
                    continue;
                }
                if (code == POZ_KEY_V && (mods & POZ_MOD_CTRL)) {
                    desk_action_paste();
                    continue;
                }

                if (code == POZ_KEY_F5) {
                    if (!g_desk.drag_active && !g_desk.pressed) {
                        desk_load_entries();
                        need_redraw = 1;
                    }
                    continue;
                }

                if (code == POZ_KEY_F2) {
                    rename_begin();
                    need_redraw = 1;
                    continue;
                }

                if (code == POZ_KEY_DELETE) {
                    delete_start_or_confirm();
                    need_redraw = 1;
                    continue;
                }

                if (code == POZ_KEY_A && (mods & POZ_MOD_CTRL)) {
                    select_all();
                    need_redraw = 1;
                    continue;
                }

                if (code == POZ_KEY_DOWN || code == POZ_KEY_UP ||
                    code == POZ_KEY_LEFT || code == POZ_KEY_RIGHT) {

                    int rows = max_rows_visible();
                    int cur = -1;
                    for (int i = 0; i < g_desk.entry_count; i++) {
                        if (g_desk.selected[i]) { cur = i; break; }
                    }
                    if (cur < 0 && g_desk.entry_count > 0) cur = 0;

                    int next = cur;
                    if (code == POZ_KEY_DOWN) {
                        if (cur < 0) next = 0;
                        else if (cur < g_desk.entry_count - 1) next = cur + 1;
                    } else if (code == POZ_KEY_UP) {
                        if (cur > 0) next = cur - 1;
                    } else if (code == POZ_KEY_RIGHT) {
                        if (cur >= 0) {
                            int n = cur + rows;
                            if (n < g_desk.entry_count) next = n;
                        }
                    } else if (code == POZ_KEY_LEFT) {
                        if (cur >= 0) {
                            int n = cur - rows;
                            if (n >= 0) next = n;
                        }
                    }

                    if (next != cur) {
                        select_single(next);
                        need_redraw = 1;
                    } else if (cur < 0 && g_desk.entry_count > 0) {
                        select_single(0);
                        need_redraw = 1;
                    }
                    continue;
                }

                if (code == POZ_KEY_ENTER) {
                    for (int i = 0; i < g_desk.entry_count; i++) {
                        if (g_desk.selected[i]) {
                            open_entry(i);
                            break;
                        }
                    }
                    continue;
                }
            }
            else if (ie.type == POZ_EVENT_MOUSE_MOVE) {
                int mx = ie.mouse.x;
                int my = ie.mouse.y;

                if (g_desk.pressed && !g_desk.drag_active &&
                    g_desk.pressed_index >= 0) {
                    int dx = mx - g_desk.press_x;
                    int dy = my - g_desk.press_y;
                    if (app_abs(dx) > DRAG_THRESHOLD_PX ||
                        app_abs(dy) > DRAG_THRESHOLD_PX) {
                        g_desk.drag_active = 1;
                        g_desk.pending_click = 0;
                        g_desk.pending_click_index = -1;

                        if (!g_desk.selected[g_desk.pressed_index]) {
                            select_single(g_desk.pressed_index);
                        }
                        start_drag_group();

                        int cx, cy;
                        mouse_to_cell(mx, my, &cx, &cy);
                        g_desk.drop_cell_x = cx;
                        g_desk.drop_cell_y = cy;
                        g_desk.drop_valid = 1;
                        need_redraw = 1;
                    }
                }

                if (g_desk.drag_active) {
                    int cx, cy;
                    mouse_to_cell(mx, my, &cx, &cy);
                    if (cx != g_desk.drop_cell_x || cy != g_desk.drop_cell_y) {
                        g_desk.drop_cell_x = cx;
                        g_desk.drop_cell_y = cy;
                        g_desk.drop_valid = 1;
                        need_redraw = 1;
                    }
                    continue;
                }

                if (g_desk.lasso_active) {
                    g_desk.lasso_cur_x = mx;
                    g_desk.lasso_cur_y = my;
                    need_redraw = 1;
                    continue;
                }

                int idx = hit_test_icon(mx, my);
                if (idx != g_desk.hover_index) {
                    g_desk.hover_index = idx;
                    need_redraw = 1;
                }
            }
            else if (ie.type == POZ_EVENT_MOUSE_BUTTON) {
                if (pozitron_left_button(ie.mouse.buttons)) {
                    if (g_desk.pressed) continue;

                    int mx = ie.mouse.x;
                    int my = ie.mouse.y;
                    int idx = hit_test_icon(mx, my);

                    uint8_t kbd = pozitron_get_key_state();

                    g_desk.pressed = 1;
                    g_desk.pressed_index = idx;
                    g_desk.press_x = mx;
                    g_desk.press_y = my;
                    g_desk.drag_active = 0;
                    g_desk.drop_valid = 0;

                    if (idx >= 0) {
                        if (kbd & POZ_MOD_CTRL) {
                            toggle_selection(idx);
                        } else if (kbd & POZ_MOD_SHIFT) {
                            select_range(idx);
                        } else {
                            if (!g_desk.selected[idx]) {
                                select_single(idx);
                            } else {
                                g_desk.anchor_index = idx;
                                g_desk.selected_index = idx;
                            }
                        }
                        need_redraw = 1;
                    } else {
                        if (!(kbd & POZ_MOD_CTRL) && !(kbd & POZ_MOD_SHIFT)) {
                            clear_selection();
                            g_desk.anchor_index = -1;
                            g_desk.selected_index = -1;
                        }
                        g_desk.lasso_active = 1;
                        g_desk.lasso_start_x = mx;
                        g_desk.lasso_start_y = my;
                        g_desk.lasso_cur_x = mx;
                        g_desk.lasso_cur_y = my;
                        need_redraw = 1;
                    }
                } else {
                    if (g_desk.pressed) {
                        int idx = g_desk.pressed_index;
                        if (g_desk.drag_active) {
                            finish_drag_group();
                        } else if (idx >= 0) {
                            uint32_t now_ms = pozitron_get_ticks() * 10;
                            if (g_desk.pending_click &&
                                g_desk.pending_click_index == idx &&
                                (now_ms - g_desk.pending_click_time) < DOUBLE_CLICK_MS) {
                                g_desk.pending_click = 0;
                                g_desk.pending_click_index = -1;
                                open_entry(idx);
                            } else {
                                g_desk.pending_click = 1;
                                g_desk.pending_click_index = idx;
                                g_desk.pending_click_time = now_ms;
                            }
                        }

                        if (g_desk.lasso_active) {
                            int lx1 = g_desk.lasso_start_x;
                            int ly1 = g_desk.lasso_start_y;
                            int lx2 = g_desk.lasso_cur_x;
                            int ly2 = g_desk.lasso_cur_y;
                            if (lx1 > lx2) { int t = lx1; lx1 = lx2; lx2 = t; }
                            if (ly1 > ly2) { int t = ly1; ly1 = ly2; ly2 = t; }

                            if (lx2 - lx1 > 2 && ly2 - ly1 > 2) {
                                for (int i = 0; i < g_desk.entry_count; i++) {
                                    int ix, iy, iw, ih;
                                    icon_rect(i, &ix, &iy, &iw, &ih);
                                    int icx = ix + iw / 2;
                                    int icy = iy + ih / 2;
                                    if (icx >= lx1 && icx <= lx2 &&
                                        icy >= ly1 && icy <= ly2) {
                                        if (!g_desk.selected[i]) {
                                            g_desk.selected[i] = 1;
                                            g_desk.selected_count++;
                                            g_desk.selected_index = i;
                                        }
                                    }
                                }
                            }
                        }

                        g_desk.pressed = 0;
                        g_desk.pressed_index = -1;
                        g_desk.drag_active = 0;
                        g_desk.drop_valid = 0;
                        g_desk.lasso_active = 0;
                        need_redraw = 1;
                    }
                }
            }
        }

        if (need_redraw) render_desk();

        pozitron_msleep(FRAME_MS);
    }

    if (g_desk.watch_id >= 0) {
        pozitron_fs_watch_remove(g_desk.watch_id);
        g_desk.watch_id = -1;
    }

    if (g_desk.assoc_watch_id >= 0) {
        pozitron_fs_watch_remove(g_desk.assoc_watch_id);
        g_desk.assoc_watch_id = -1;
    }

    if (g_theme_watch_id >= 0) {
        pozitron_fs_watch_remove(g_theme_watch_id);
        g_theme_watch_id = -1;
    }

    free_all_icons();
    dk_free_glyph_cache();

    if (g_fb) { desk_free(g_fb); g_fb = NULL; }

    pozitron_write("[DESK] closing\n");
    pozitron_close_window(g_desk.window_id);
    pozitron_exit(0);
    return 0;
}