#include "pozitron.h"
#include "pozlib.h"
#include "pozbmpimg.h"
#include <stdint.h>
#include <stddef.h>

#define FM_FONT_PX         12
#define FM_GLYPH_CACHE_CAP 512

typedef struct {
    uint32_t  cp;
    int32_t   w;
    int32_t   h;
    int32_t   advance;
    uint32_t* px;
    uint8_t   valid;
    uint8_t   has_px;
} fm_glyph_t;

static fm_glyph_t g_fm_glyphs[FM_GLYPH_CACHE_CAP];
static uint32_t   g_fm_glyph_count = 0;
static int32_t    g_fm_line_h = 0;
static int32_t    g_fm_space_w = 0;

#define UNKNOWN_ICON_PATH "/PozitronOS/SysFiles/icons/unknown_icon.bmp"
#define DISK_ICON_PATH    "/PozitronOS/SysFiles/icons/disk_icon.bmp"
#define ICON_DISPLAY_SIZE 16

#define GLOBAL_CONF_DIR  "/PozitronOS/Sys32/confs"
#define GLOBAL_THEME     GLOBAL_CONF_DIR "/colors.conf"
#define GLOBAL_ASSOC     GLOBAL_CONF_DIR "/associations.conf"

static gui_theme_t g_ui_theme;
static int g_theme_watch_id = -1;
static char g_theme_conf_path[256];
static char g_assoc_path[256];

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

static const char* get_file_extension(const char* filename) {
    const char* dot = NULL;
    const char* p = filename;
    while (*p) { if (*p == '.') dot = p; p++; }
    if (dot && dot > filename) return dot + 1;
    return NULL;
}

static int is_executable_file(const char* filename) {
    const char* ext = get_file_extension(filename);
    if (!ext) return 0;
    if (ext[0] == 'p' || ext[0] == 'P') {
        if ((ext[1] == 'o' || ext[1] == 'O') &&
            (ext[2] == 'z' || ext[2] == 'Z') && ext[3] == '\0') return 1;
    }
    return 0;
}

static void format_extension(char* dest, const char* src, size_t max_len) {
    const char* ext = get_file_extension(src);
    if (ext) {
        poz_strncpy(dest, ext, max_len - 1);
        dest[max_len - 1] = '\0';
        poz_str_toupper(dest);
    } else {
        dest[0] = '\0';
    }
}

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
        pozitron_write("[FM] associations.conf not found\n");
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
    pozitron_write("[FM] Loaded ");
    pozitron_write(nbuf);
    pozitron_write(" associations\n");
}

static const char* get_viewer_for_file(const char* filename) {
    const char* ext = get_file_extension(filename);
    if (!ext) return NULL;

    char ext_lower[32];
    int i = 0;
    while (ext[i] && i < (int)sizeof(ext_lower) - 1) {
        char c = ext[i];
        if (c >= 'A' && c <= 'Z') c = c - 'A' + 'a';
        ext_lower[i] = c;
        i++;
    }
    ext_lower[i] = '\0';

    for (int k = 0; k < g_mime_count; k++) {
        if (poz_strcmp(g_mime[k].ext, ext_lower) == 0) {
            if (poz_strcmp(g_mime[k].viewer, "-") == 0) return NULL;
            if (g_mime[k].viewer[0] == '\0') return NULL;
            return g_mime[k].viewer;
        }
    }
    return NULL;
}

static mime_entry_t* find_mime_for_ext(const char* ext_lower) {
    if (!ext_lower || !ext_lower[0]) return NULL;
    for (int k = 0; k < g_mime_count; k++) {
        if (poz_strcmp(g_mime[k].ext, ext_lower) == 0) return &g_mime[k];
    }
    return NULL;
}

static mime_entry_t* find_mime_for_dir(void) {
    return find_mime_for_ext("dir");
}

static uint32_t* g_fb = NULL;
static uint32_t  g_fb_width  = 0;
static uint32_t  g_fb_height = 0;

static int fm_realloc_fb(uint32_t w, uint32_t h) {
    if (w == 0 || h == 0) return -1;
    if (w > 0x4000 || h > 0x4000) return -1;
    if (g_fb && w == g_fb_width && h == g_fb_height) return 0;

    uint32_t new_size = w * h * sizeof(uint32_t);
    uint32_t* new_fb = (uint32_t*)pozitron_malloc(new_size);
    if (!new_fb) {
        pozitron_write("[FM] fm_realloc_fb: malloc failed\n");
        return -1;
    }

    uint32_t* old_fb = g_fb;
    g_fb = new_fb;
    g_fb_width = w;
    g_fb_height = h;

    if (old_fb) pozitron_free(old_fb);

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

static int fm_utf8_decode_one(const char* s, uint32_t* out_cp, int* out_len) {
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

static int fm_utf8_encode(uint32_t cp, char out[4]) {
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

static inline uint32_t fm_pixel_coverage(uint32_t s) {
    uint32_t a = (s >> 24) & 0xFF;
    uint32_t r = (s >> 16) & 0xFF;
    uint32_t g = (s >>  8) & 0xFF;
    uint32_t b = (s      ) & 0xFF;
    uint32_t lum = r;
    if (g > lum) lum = g;
    if (b > lum) lum = b;
    return (a > lum) ? a : lum;
}

static fm_glyph_t* fm_glyph_lookup(uint32_t cp, int create) {
    for (uint32_t i = 0; i < g_fm_glyph_count; i++) {
        if (g_fm_glyphs[i].valid && g_fm_glyphs[i].cp == cp) return &g_fm_glyphs[i];
    }
    if (!create || g_fm_glyph_count >= FM_GLYPH_CACHE_CAP) return NULL;

    char utf8[8];
    int n = fm_utf8_encode(cp, utf8);
    if (n <= 0) return NULL;
    utf8[n] = '\0';

    font_measure_t m;
    if (pozitron_font_measure(utf8, FM_FONT_PX, &m) != 0 || m.width <= 0 || m.height <= 0) {
        return NULL;
    }

    fm_glyph_t* gl = &g_fm_glyphs[g_fm_glyph_count];
    poz_memset(gl, 0, sizeof(*gl));
    gl->cp = cp;
    gl->w = m.width;
    gl->h = m.height;
    gl->advance = m.width;

    uint32_t total = (uint32_t)gl->w * (uint32_t)gl->h;
    gl->px = (uint32_t*)pozitron_malloc(total * sizeof(uint32_t));
    if (gl->px) {
        for (uint32_t i = 0; i < total; i++) gl->px[i] = 0;
        if (pozitron_font_render_rgba(utf8, FM_FONT_PX, 0x00FFFFFFu, 0x00000000u, gl->px) == 0) {
            gl->has_px = 1;
        } else {
            pozitron_free(gl->px);
            gl->px = NULL;
        }
    }

    gl->valid = 1;
    g_fm_glyph_count++;
    return gl;
}

static int32_t fm_font_line_height(void) {
    if (g_fm_line_h > 0) return g_fm_line_h;
    font_measure_t m;
    if (pozitron_font_measure("Ag", FM_FONT_PX, &m) == 0 && m.height > 0) {
        g_fm_line_h = m.height;
    } else {
        g_fm_line_h = FM_FONT_PX + 2;
    }
    if (g_fm_space_w <= 0) {
        fm_glyph_t* sp = fm_glyph_lookup(' ', 1);
        g_fm_space_w = (sp && sp->advance > 0) ? sp->advance : (FM_FONT_PX / 2);
        if (g_fm_space_w <= 0) g_fm_space_w = 4;
    }
    return g_fm_line_h;
}

static int32_t fm_font_space_width(void) {
    if (g_fm_space_w > 0) return g_fm_space_w;
    fm_font_line_height();
    return g_fm_space_w > 0 ? g_fm_space_w : 4;
}

static int fm_text_width(const char* s, int maxc) {
    if (!s) return 0;
    int total = 0;
    int pos = 0;
    int cnt = 0;
    while (s[pos] && (maxc < 0 || cnt < maxc)) {
        uint32_t cp;
        int n;
        if (fm_utf8_decode_one(s + pos, &cp, &n) <= 0 || n <= 0) break;
        fm_glyph_t* gl = fm_glyph_lookup(cp, 1);
        total += (gl && gl->advance > 0) ? gl->advance : fm_font_space_width();
        pos += n;
        cnt++;
    }
    return total;
}

static int fm_text_width_clipped(const char* s, int max_px) {
    if (!s || max_px <= 0) return 0;
    int total = 0;
    int pos = 0;
    while (s[pos]) {
        uint32_t cp;
        int n;
        if (fm_utf8_decode_one(s + pos, &cp, &n) <= 0 || n <= 0) break;
        fm_glyph_t* gl = fm_glyph_lookup(cp, 1);
        int adv = (gl && gl->advance > 0) ? gl->advance : fm_font_space_width();
        if (total + adv > max_px) break;
        total += adv;
        pos += n;
    }
    return total;
}

static void fm_free_glyph_cache(void) {
    for (uint32_t i = 0; i < g_fm_glyph_count; i++) {
        if (g_fm_glyphs[i].px) {
            pozitron_free(g_fm_glyphs[i].px);
            g_fm_glyphs[i].px = NULL;
        }
        g_fm_glyphs[i].valid = 0;
        g_fm_glyphs[i].has_px = 0;
    }
    g_fm_glyph_count = 0;
}

static void fm_glyph(int x, int y, uint32_t cp, uint32_t color) {
    if (!g_fb) return;
    fm_glyph_t* gl = fm_glyph_lookup(cp, 1);
    if (!gl || !gl->valid || !gl->has_px || !gl->px) return;

    int lh = fm_font_line_height();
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
            uint32_t a = fm_pixel_coverage(src[px]);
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

static void app_draw_string_clipped(int x, int y, const char* str, uint32_t color, int max_px) {
    if (!str || max_px <= 0) return;
    int cx = x;
    int pos = 0;
    int used = 0;
    while (str[pos]) {
        uint32_t cp;
        int n;
        if (fm_utf8_decode_one(str + pos, &cp, &n) <= 0 || n <= 0) break;
        fm_glyph_t* gl = fm_glyph_lookup(cp, 1);
        int adv = (gl && gl->advance > 0) ? gl->advance : fm_font_space_width();
        if (used + adv > max_px) break;
        fm_glyph(cx, y, cp, color);
        cx += adv;
        used += adv;
        pos += n;
    }
}

static void app_draw_string(int x, int y, const char* str, uint32_t color, int max_chars) {
    if (!str) return;
    int cx = x;
    int pos = 0;
    int cnt = 0;
    while (str[pos] && (max_chars < 0 || cnt < max_chars)) {
        uint32_t cp;
        int n;
        if (fm_utf8_decode_one(str + pos, &cp, &n) <= 0 || n <= 0) break;
        fm_glyph(cx, y, cp, color);
        fm_glyph_t* gl = fm_glyph_lookup(cp, 1);
        cx += (gl && gl->advance > 0) ? gl->advance : fm_font_space_width();
        pos += n;
        cnt++;
    }
}

#define MAX_ENTRIES 128
#define PATH_MAX_LEN 256
#define ROW_HEIGHT 22
#define ROW_PADDING 1
#define ROW_INTERACTIVE_HEIGHT (ROW_HEIGHT - ROW_PADDING * 2)
#define MIN_WINDOW_WIDTH 200
#define MIN_WINDOW_HEIGHT 150

#define VIEW_FILES    0
#define VIEW_DEVICES  1
#define VIEW_TRASH    2
#define MAX_DISKS 16

#define ACTION_UP       0
#define ACTION_NEWFILE  1
#define ACTION_NEWDIR   2
#define ACTION_RENAME   3
#define ACTION_DELETE   4
#define ACTION_REFRESH  5
#define ACTION_COUNT    6

#define ACTION_TRASH_DELETE      0
#define ACTION_TRASH_DELETE_ALL  1
#define ACTION_TRASH_RESTORE     2
#define ACTION_TRASH_RESTORE_ALL 3
#define ACTION_TRASH_REFRESH     4
#define ACTION_TRASH_COUNT       5

#define DELETE_CONFIRM_MS 3000
#define BLINK_PERIOD_MS 250
#define BLINK_COLOR_ON   0xFF4444
#define BLINK_COLOR_OFF  0xFFFFFF
#define CURSOR_BLINK_MS 500
#define FRAME_MS 15

#define LASSO_THRESHOLD_PX 4

#define TOP_PANEL_Y 5
#define TOP_PANEL_HEIGHT 26
#define STATUS_BAR_HEIGHT 20
#define STATUS_BAR_PADDING 5

#define TRASH_VIRTUAL_PATH "trash:"

typedef struct {
    char name[256];
    char extension[16];
    uint8_t is_dir;
    uint32_t size;
} file_entry_t;

typedef struct {
    int window_id;
    uint32_t width, height, title_height;
    uint32_t client_width, client_height;

    char current_path[PATH_MAX_LEN];
    char trash_path[PATH_MAX_LEN];
    char entered_volume_root[PATH_MAX_LEN];
    uint8_t entered_from_devices;
    file_entry_t entries[MAX_ENTRIES];
    int entry_count;

    uint8_t selected[MAX_ENTRIES];
    int selected_count;
    int selected_index;
    int anchor_index;

    int hover_index;
    int scroll_offset;

    int pressed;
    int press_x;
    int press_y;
    int lasso_active;
    int lasso_start_x;
    int lasso_start_y;
    int lasso_cur_x;
    int lasso_cur_y;
    int lasso_additive;

    int view_mode;
    int device_count;

    uint32_t last_click_time;
    int last_click_index;

    int pending_delete_index;
    uint32_t pending_delete_start_ms;
    uint8_t blink_state;
    uint32_t last_blink_toggle_ms;

    int renaming_index;
    char rename_buffer[256];
    int rename_length;
    uint8_t cursor_visible;
    uint32_t last_cursor_toggle_ms;

    int watch_assoc_id;
    int watch_dir_id;

    uint32_t last_width, last_height;
    int needs_layout_update;
} fm_state_t;

static fm_state_t g_fm = {
    .width = 460, .height = 320, .title_height = 20,
    .client_width = 460, .client_height = 300,
    .entered_from_devices = 0,
    .selected_index = -1, .anchor_index = -1,
    .hover_index = -1, .scroll_offset = 0,
    .pressed = 0, .press_x = 0, .press_y = 0,
    .lasso_active = 0,
    .view_mode = VIEW_FILES, .device_count = 0,
    .last_click_time = 0, .last_click_index = -1,
    .pending_delete_index = -1, .pending_delete_start_ms = 0,
    .blink_state = 0, .last_blink_toggle_ms = 0,
    .renaming_index = -1, .rename_length = 0,
    .cursor_visible = 1, .last_cursor_toggle_ms = 0,
    .watch_assoc_id = -1, .watch_dir_id = -1,
    .last_width = 0, .last_height = 0, .needs_layout_update = 0
};

static char g_select_file_on_load[256] = {0};

static void normalize_dir_path(char* p) {
    if (!p || !p[0]) return;
    size_t len = poz_strlen(p);
    while (len > 1 && p[len - 1] == '/') {
        p[--len] = '\0';
    }
}

static int path_is_within_or_equal(const char* path, const char* root) {
    if (!path || !root || !root[0]) return 0;
    size_t rlen = poz_strlen(root);
    if (rlen == 1 && root[0] == '/') return path[0] == '/';
    if (poz_strncmp(path, root, rlen) != 0) return 0;
    return (path[rlen] == '\0' || path[rlen] == '/');
}

static void clear_volume_entry_context(void) {
    g_fm.entered_from_devices = 0;
    g_fm.entered_volume_root[0] = '\0';
}

static void set_volume_entry_context(const char* mountpoint) {
    if (!mountpoint || !mountpoint[0]) {
        clear_volume_entry_context();
        return;
    }
    poz_strncpy(g_fm.entered_volume_root, mountpoint, sizeof(g_fm.entered_volume_root) - 1);
    g_fm.entered_volume_root[sizeof(g_fm.entered_volume_root) - 1] = '\0';
    normalize_dir_path(g_fm.entered_volume_root);
    g_fm.entered_from_devices = 1;
}

static void build_paths(void) {
    char username[64];
    if (pozitron_get_username(username, sizeof(username)) <= 0) {
        poz_strcpy(username, "Default");
    }

    int pos = 0;
    const char* pfx = "/users/";
    while (*pfx && pos < 200) g_theme_conf_path[pos++] = *pfx++;
    const char* u = username;
    while (*u && pos < 200) g_theme_conf_path[pos++] = *u++;
    const char* sfx = "/conf/colors.conf";
    while (*sfx && pos < 255) g_theme_conf_path[pos++] = *sfx++;
    g_theme_conf_path[pos] = '\0';

    pos = 0;
    pfx = "/users/";
    while (*pfx && pos < 200) g_assoc_path[pos++] = *pfx++;
    u = username;
    while (*u && pos < 200) g_assoc_path[pos++] = *u++;
    sfx = "/conf/associations.conf";
    while (*sfx && pos < 255) g_assoc_path[pos++] = *sfx++;
    g_assoc_path[pos] = '\0';

    vfs_stat_t st;
    if (pozitron_vfs_stat(g_theme_conf_path, &st) != 0) {
        poz_strcpy(g_theme_conf_path, GLOBAL_THEME);
    }
    if (pozitron_vfs_stat(g_assoc_path, &st) != 0) {
        poz_strcpy(g_assoc_path, GLOBAL_ASSOC);
    }
}

static void subscribe_assoc(void) {
    if (g_fm.watch_assoc_id >= 0) {
        pozitron_fs_watch_remove(g_fm.watch_assoc_id);
        g_fm.watch_assoc_id = -1;
    }
    if (g_assoc_path[0]) {
        g_fm.watch_assoc_id = pozitron_fs_watch_add(g_assoc_path, g_fm.window_id);
    }
}

static void unsubscribe_dir(void) {
    if (g_fm.watch_dir_id >= 0) {
        pozitron_fs_watch_remove(g_fm.watch_dir_id);
        g_fm.watch_dir_id = -1;
    }
}

static void subscribe_dir(const char* path) {
    unsubscribe_dir();
    if (!path || !path[0]) return;

    char dir_path[PATH_MAX_LEN];
    poz_strncpy(dir_path, path, sizeof(dir_path) - 1);
    dir_path[sizeof(dir_path) - 1] = '\0';

    int len = (int)poz_strlen(dir_path);
    if (len == 0 || dir_path[len - 1] != '/') {
        if (len < (int)sizeof(dir_path) - 1) {
            dir_path[len] = '/';
            dir_path[len + 1] = '\0';
        }
    }

    g_fm.watch_dir_id = pozitron_fs_watch_add(dir_path, g_fm.window_id);
}

static void build_trash_path(void) {
    char username[64];
    if (pozitron_get_username(username, sizeof(username)) <= 0) {
        poz_strcpy(username, "Default");
    }
    poz_strcpy(g_fm.trash_path, "/users/");
    poz_strcat(g_fm.trash_path, username);
    poz_strcat(g_fm.trash_path, "/.trash/files");
}

static inline int get_visible_rows(void) {
    int available_h = (int)g_fm.client_height - TOP_PANEL_HEIGHT - STATUS_BAR_HEIGHT - STATUS_BAR_PADDING * 2;
    if (available_h < ROW_HEIGHT) return 1;
    return available_h / ROW_HEIGHT;
}

static inline int get_list_y(void) { return TOP_PANEL_Y + TOP_PANEL_HEIGHT + 4; }

static inline int get_status_y(void) {
    int list_y = get_list_y();
    int visible_rows = get_visible_rows();
    int list_h = visible_rows * ROW_HEIGHT;
    int status_y = list_y + list_h + STATUS_BAR_PADDING;
    if (status_y + STATUS_BAR_HEIGHT > (int)g_fm.client_height) {
        status_y = (int)g_fm.client_height - STATUS_BAR_HEIGHT - 2;
    }
    return status_y;
}

static inline int is_trash_mode(void) {
    return g_fm.view_mode == VIEW_TRASH;
}

static inline int get_action_button_count(void) {
    return is_trash_mode() ? ACTION_TRASH_COUNT : ACTION_COUNT;
}

static inline int get_action_button_width(int action) {
    if (is_trash_mode()) {
        switch (action) {
            case ACTION_TRASH_DELETE:      return 60;
            case ACTION_TRASH_DELETE_ALL:  return 84;
            case ACTION_TRASH_RESTORE:     return 82;
            case ACTION_TRASH_RESTORE_ALL: return 96;
            case ACTION_TRASH_REFRESH:     return 66;
            default:                       return 0;
        }
    }
    switch (action) {
        case ACTION_UP:       return 30;
        case ACTION_NEWFILE:  return 76;
        case ACTION_NEWDIR:   return 90;
        case ACTION_RENAME:   return 66;
        case ACTION_DELETE:   return 60;
        case ACTION_REFRESH:  return 66;
        default:              return 0;
    }
}

static inline const char* get_action_button_text(int action) {
    if (is_trash_mode()) {
        switch (action) {
            case ACTION_TRASH_DELETE:      return "Delete";
            case ACTION_TRASH_DELETE_ALL:  return "Delete All";
            case ACTION_TRASH_RESTORE:     return "Restore";
            case ACTION_TRASH_RESTORE_ALL: return "Restore All";
            case ACTION_TRASH_REFRESH:     return "Refresh";
            default:                       return "";
        }
    }
    switch (action) {
        case ACTION_UP:       return "..";
        case ACTION_NEWFILE:  return "New File";
        case ACTION_NEWDIR:   return "New Folder";
        case ACTION_RENAME:   return "Rename";
        case ACTION_DELETE:   return "Delete";
        case ACTION_REFRESH:  return "Refresh";
        default:              return "";
    }
}

static inline int get_action_button_x(int action) {
    int x = 8;
    for (int i = 0; i < action; i++) x += get_action_button_width(i) + 4;
    return x;
}

static inline int hit_test_action_button(int mx, int my) {
    if (my < TOP_PANEL_Y + 3 || my > TOP_PANEL_Y + 23) return -1;
    int cnt = get_action_button_count();
    for (int a = 0; a < cnt; a++) {
        int bx = get_action_button_x(a);
        int bw = get_action_button_width(a);
        if (mx >= bx && mx < bx + bw) return a;
    }
    return -1;
}

static inline int get_row_from_mouse(int mx, int my) {
    int list_y = get_list_y();
    if (mx < 5 || mx > (int)g_fm.client_width - 10) return -1;
    int relative_y = my - list_y - ROW_HEIGHT;
    if (relative_y < 0) return -1;
    int max_y = get_visible_rows() * ROW_HEIGHT;
    if (relative_y >= max_y) return -1;
    int clicked_row = relative_y / ROW_HEIGHT;
    int within_row = relative_y % ROW_HEIGHT;
    if (within_row < ROW_PADDING || within_row >= ROW_HEIGHT - ROW_PADDING) return -1;
    return clicked_row;
}

static inline int point_in_list_area(int mx, int my) {
    int list_y = get_list_y();
    int list_h = get_visible_rows() * ROW_HEIGHT;
    if (mx < 5 || mx > (int)g_fm.client_width - 10) return 0;
    if (my < list_y || my >= list_y + list_h) return 0;
    return 1;
}

static void clear_selection(void) {
    for (int i = 0; i < MAX_ENTRIES; i++) g_fm.selected[i] = 0;
    g_fm.selected_count = 0;
    g_fm.selected_index = -1;
    g_fm.anchor_index = -1;
}

static void select_single(int idx) {
    clear_selection();
    if (idx >= 0 && idx < g_fm.entry_count) {
        g_fm.selected[idx] = 1;
        g_fm.selected_count = 1;
        g_fm.selected_index = idx;
        g_fm.anchor_index = idx;
    }
}

static void select_toggle(int idx) {
    if (idx < 0 || idx >= g_fm.entry_count) return;
    if (g_fm.selected[idx]) {
        g_fm.selected[idx] = 0;
        if (g_fm.selected_count > 0) g_fm.selected_count--;
    } else {
        g_fm.selected[idx] = 1;
        g_fm.selected_count++;
    }
    g_fm.selected_index = idx;
    g_fm.anchor_index = idx;
}

static void select_range_keep_anchor(int idx) {
    if (idx < 0 || idx >= g_fm.entry_count) return;
    if (g_fm.anchor_index < 0 || g_fm.anchor_index >= g_fm.entry_count) {
        select_single(idx);
        return;
    }

    int anchor = g_fm.anchor_index;
    int a = anchor;
    int b = idx;
    if (a > b) { int t = a; a = b; b = t; }

    for (int i = 0; i < MAX_ENTRIES; i++) g_fm.selected[i] = 0;
    g_fm.selected_count = 0;

    for (int i = a; i <= b; i++) {
        g_fm.selected[i] = 1;
        g_fm.selected_count++;
    }
    g_fm.selected_index = idx;
}

static void select_all(void) {
    clear_selection();
    for (int i = 0; i < g_fm.entry_count; i++) {
        g_fm.selected[i] = 1;
        g_fm.selected_count++;
    }
    if (g_fm.entry_count > 0) {
        g_fm.anchor_index = 0;
        g_fm.selected_index = g_fm.entry_count - 1;
    }
}

static void apply_lasso_selection(int lx1, int ly1, int lx2, int ly2, int additive) {
    int list_y = get_list_y();
    int visible_rows = get_visible_rows();

    if (lx1 > lx2) { int t = lx1; lx1 = lx2; lx2 = t; }
    if (ly1 > ly2) { int t = ly1; ly1 = ly2; ly2 = t; }

    if (!additive) {
        for (int i = 0; i < MAX_ENTRIES; i++) g_fm.selected[i] = 0;
        g_fm.selected_count = 0;
    }

    for (int i = 0; i < visible_rows; i++) {
        int idx = g_fm.scroll_offset + i;
        if (idx >= g_fm.entry_count) break;

        int row_y = list_y + ((i + 1) * ROW_HEIGHT);
        int row_x1 = 6;
        int row_x2 = (int)g_fm.client_width - 6;
        int row_y1 = row_y;
        int row_y2 = row_y + ROW_HEIGHT;

        int intersect = !(row_x2 < lx1 || row_x1 > lx2 ||
                          row_y2 < ly1 || row_y1 > ly2);

        if (intersect) {
            if (!g_fm.selected[idx]) {
                g_fm.selected[idx] = 1;
                g_fm.selected_count++;
            }
        } else if (!additive) {
            if (g_fm.selected[idx]) {
                g_fm.selected[idx] = 0;
                if (g_fm.selected_count > 0) g_fm.selected_count--;
            }
        }
    }

    g_fm.selected_index = -1;
}

static void load_directory(const char* path) {
    g_fm.entry_count = 0;
    g_fm.hover_index = -1;
    g_fm.scroll_offset = 0;
    g_fm.pending_delete_index = -1;
    g_fm.renaming_index = -1;
    g_fm.rename_length = 0;
    g_fm.rename_buffer[0] = '\0';
    g_fm.pressed = 0;
    g_fm.lasso_active = 0;
    clear_selection();

    const char* read_path = path;
    if (g_fm.view_mode == VIEW_TRASH) {
        build_trash_path();
        read_path = g_fm.trash_path;
    }

    int dir_fd = pozitron_vfs_open(read_path, O_RDONLY | O_DIRECTORY);
    if (dir_fd < 0) return;

    pozitron_dirent_t dirent;
    while (pozitron_vfs_readdir(dir_fd, &dirent) > 0) {
        if (g_fm.entry_count >= MAX_ENTRIES) break;
        if (poz_strcmp(dirent.d_name, ".") == 0) continue;
        if (poz_strcmp(dirent.d_name, "..") == 0) continue;

        file_entry_t* entry = &g_fm.entries[g_fm.entry_count];
        int name_len = dirent.d_namelen;
        if (name_len > (int)sizeof(entry->name) - 1) name_len = sizeof(entry->name) - 1;
        for (int i = 0; i < name_len; i++) entry->name[i] = dirent.d_name[i];
        entry->name[name_len] = '\0';

        entry->is_dir = (dirent.d_type == FS_DIRECTORY || dirent.d_type == 2);
        if (entry->is_dir) entry->extension[0] = '\0';
        else format_extension(entry->extension, entry->name, sizeof(entry->extension));
        entry->size = 0;

        if (!entry->is_dir) {
            char full_item_path[PATH_MAX_LEN];
            poz_strcpy(full_item_path, read_path);
            size_t len = poz_strlen(full_item_path);
            if (len > 0 && full_item_path[len - 1] != '/') poz_strcat(full_item_path, "/");
            poz_strcat(full_item_path, dirent.d_name);

            vfs_stat_t stat_buf;
            if (pozitron_vfs_stat(full_item_path, &stat_buf) == 0)
                entry->size = stat_buf.st_size;
        }
        g_fm.entry_count++;
    }
    pozitron_vfs_close(dir_fd);

    if (g_select_file_on_load[0] != '\0') {
        for (int i = 0; i < g_fm.entry_count; i++) {
            if (poz_strcmp(g_fm.entries[i].name, g_select_file_on_load) == 0) {
                select_single(i);

                int visible_rows = get_visible_rows();
                if (i < g_fm.scroll_offset) {
                    g_fm.scroll_offset = i;
                } else if (i >= g_fm.scroll_offset + visible_rows) {
                    g_fm.scroll_offset = i - visible_rows + 1;
                    if (g_fm.scroll_offset < 0) g_fm.scroll_offset = 0;
                }
                break;
            }
        }
        g_select_file_on_load[0] = '\0';
    } else {
        if (g_fm.entry_count > 0) {
            select_single(0);
        }
    }
}

static int find_mount_for_disk(int disk_id, char* out_mountpoint, int out_size) {
    mount_info_t mi;
    int i = 0;
    while (pozitron_mount_list(i, &mi) == 0) {
        if ((int)mi.disk_id == disk_id) {
            int len = 0;
            while (mi.mountpoint[len] && len < out_size - 1) {
                out_mountpoint[len] = mi.mountpoint[len]; len++;
            }
            out_mountpoint[len] = '\0';
            return 1;
        }
        i++;
    }
    return 0;
}

#define MAX_VOLUMES 64

typedef struct {
    int disk_id;
    int vol_index;
    disk_vol_info_t info;
} vol_item_t;

static vol_item_t g_volumes[MAX_VOLUMES];
static int g_volume_count = 0;

static int find_mount_for_volume(int disk_id, int vol_index, char* out_mountpoint, int out_size) {
    disk_vol_info_t vinfo;
    if (pozitron_disk_get_vol(disk_id, vol_index, &vinfo) == 0 && vinfo.mounted && vinfo.mountpoint[0]) {
        int len = 0;
        while (vinfo.mountpoint[len] && len < out_size - 1) {
            out_mountpoint[len] = vinfo.mountpoint[len];
            len++;
        }
        out_mountpoint[len] = '\0';
        return 1;
    }

    mount_info_t mi;
    int i = 0;
    while (pozitron_mount_list(i, &mi) == 0) {
        if ((int)mi.disk_id == disk_id && mi.mountpoint[0]) {
            int len = 0;
            while (mi.mountpoint[len] && len < out_size - 1) {
                out_mountpoint[len] = mi.mountpoint[len];
                len++;
            }
            out_mountpoint[len] = '\0';
            return 1;
        }
        i++;
    }
    return 0;
}

static int fm_has_non_space_char(const char* s) {
    if (!s) return 0;
    for (int i = 0; s[i]; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c > ' ') return 1;
    }
    return 0;
}

static void fm_trim_trailing_spaces(char* s) {
    if (!s) return;
    int len = (int)poz_strlen(s);
    while (len > 0 && (unsigned char)s[len - 1] <= ' ') {
        s[--len] = '\0';
    }
}

static void load_devices(void) {
    g_fm.entry_count = 0;
    g_fm.hover_index = -1;
    g_fm.scroll_offset = 0;
    g_fm.device_count = 0;
    g_volume_count = 0;
    g_fm.pending_delete_index = -1;
    g_fm.renaming_index = -1;
    g_fm.rename_length = 0;
    g_fm.rename_buffer[0] = '\0';
    g_fm.pressed = 0;
    g_fm.lasso_active = 0;
    clear_volume_entry_context();
    clear_selection();

    int count = pozitron_disk_get_count();
    if (count < 0) count = 0;
    if (count > MAX_DISKS) count = MAX_DISKS;

    for (int i = 0; i < count && g_fm.entry_count < MAX_ENTRIES; i++) {
        disk_info_t info;
        if (pozitron_disk_get_info(i, &info) != 0) continue;

        const char* tname = "Unknown";
        switch (info.type) {
            case POZ_DISK_TYPE_ATA:   tname = "ATA";   break;
            case POZ_DISK_TYPE_ATAPI: tname = "ATAPI"; break;
            case POZ_DISK_TYPE_SATA:  tname = "SATA";  break;
            case POZ_DISK_TYPE_AHCI:  tname = "AHCI";  break;
            case POZ_DISK_TYPE_USB:   tname = "USB";   break;
        }

        int v_idx = 0;
        int added_vol = 0;
        disk_vol_info_t vinfo;
        while (g_volume_count < MAX_VOLUMES && g_fm.entry_count < MAX_ENTRIES &&
               pozitron_disk_get_vol(i, v_idx, &vinfo) == 0) {
            file_entry_t* e = &g_fm.entries[g_fm.entry_count];
            char label_buf[128];
            const char* vname = poz_vol_name(&vinfo);

            if (vname && fm_has_non_space_char(vname)) {
                poz_strncpy(label_buf, vname, sizeof(label_buf) - 1);
                label_buf[sizeof(label_buf) - 1] = '\0';
                fm_trim_trailing_spaces(label_buf);

                if (label_buf[0] != '\0') {
                    poz_strncpy(e->name, label_buf, sizeof(e->name) - 1);
                } else {
                    poz_strncpy(e->name, vinfo.raw_name, sizeof(e->name) - 1);
                }
            } else {
                poz_strncpy(e->name, vinfo.raw_name, sizeof(e->name) - 1);
            }
            e->name[sizeof(e->name) - 1] = '\0';

            if (vinfo.fstype[0]) {
                poz_strncpy(e->extension, vinfo.fstype, sizeof(e->extension) - 1);
                e->extension[sizeof(e->extension) - 1] = '\0';
                poz_str_toupper(e->extension);
            } else {
                poz_strncpy(e->extension, tname, sizeof(e->extension) - 1);
                e->extension[sizeof(e->extension) - 1] = '\0';
            }

            e->is_dir = 1;
            uint64_t v_sectors = ((uint64_t)vinfo.sector_count_hi << 32) | (uint64_t)vinfo.sector_count_lo;
            uint32_t sec_sz = info.sector_size ? info.sector_size : 512;
            e->size = (uint32_t)((v_sectors * (uint64_t)sec_sz) / (1024ULL * 1024ULL));

            g_volumes[g_volume_count].disk_id = i;
            g_volumes[g_volume_count].vol_index = v_idx;
            g_volumes[g_volume_count].info = vinfo;
            g_volume_count++;

            g_fm.entry_count++;
            g_fm.device_count++;
            added_vol = 1;
            v_idx++;
        }

        if (!added_vol && g_fm.entry_count < MAX_ENTRIES) {
            file_entry_t* e = &g_fm.entries[g_fm.entry_count];
            int n = 0;
            while (info.model[n] && n < 255) { e->name[n] = info.model[n]; n++; }
            e->name[n] = '\0';
            if (n == 0) {
                poz_strcpy(e->name, "Disk ");
                char num[8]; pozitron_itoa(i, num, 10); poz_strcat(e->name, num);
            }
            poz_strncpy(e->extension, tname, sizeof(e->extension) - 1);
            e->extension[sizeof(e->extension) - 1] = '\0';
            e->is_dir = 1;
            e->size = poz_disk_size_mb(&info);

            if (g_volume_count < MAX_VOLUMES) {
                poz_memset(&g_volumes[g_volume_count], 0, sizeof(vol_item_t));
                g_volumes[g_volume_count].disk_id = i;
                g_volumes[g_volume_count].vol_index = -1;
                g_volume_count++;
            }

            g_fm.entry_count++;
            g_fm.device_count++;
        }
    }

    if (g_fm.entry_count > 0) select_single(0);
}

static void update_title(void) {
    char title_buf[PATH_MAX_LEN + 32];
    if (g_fm.view_mode == VIEW_DEVICES) {
        poz_strcpy(title_buf, "Pozitron Explorer - My Computer");
    } else if (g_fm.view_mode == VIEW_TRASH) {
        poz_strcpy(title_buf, "Pozitron Explorer - Trash");
    } else {
        poz_strcpy(title_buf, "Pozitron Explorer - ");
        poz_strcat(title_buf, g_fm.current_path);
    }
    pozitron_set_window_title(g_fm.window_id, title_buf);
}

static void refresh_directory(void) {
    if (g_fm.view_mode == VIEW_DEVICES) load_devices();
    else if (g_fm.view_mode == VIEW_TRASH) load_directory(TRASH_VIRTUAL_PATH);
    else load_directory(g_fm.current_path);
    update_title();
}

static void navigate_up(void) {
    if (g_fm.view_mode == VIEW_TRASH) return;
    if (g_fm.view_mode == VIEW_DEVICES) return;

    normalize_dir_path(g_fm.current_path);

    if (g_fm.entered_from_devices) {
        normalize_dir_path(g_fm.entered_volume_root);
        if (!g_fm.entered_volume_root[0] ||
            !path_is_within_or_equal(g_fm.current_path, g_fm.entered_volume_root)) {
            clear_volume_entry_context();
        } else if (poz_strcmp(g_fm.current_path, g_fm.entered_volume_root) == 0) {
            clear_volume_entry_context();
            g_fm.view_mode = VIEW_DEVICES;
            load_devices();
            update_title();
            unsubscribe_dir();
            return;
        }
    }

    size_t len = poz_strlen(g_fm.current_path);
    if (len <= 1 && g_fm.current_path[0] == '/') {
        clear_volume_entry_context();
        g_fm.view_mode = VIEW_DEVICES;
        load_devices();
        update_title();
        unsubscribe_dir();
        return;
    }
    if (g_fm.current_path[len - 1] == '/' && len > 1) {
        g_fm.current_path[len - 1] = '\0'; len--;
    }
    int i = (int)len - 1;
    while (i >= 0 && g_fm.current_path[i] != '/') i--;
    if (i <= 0) poz_strcpy(g_fm.current_path, "/");
    else g_fm.current_path[i] = '\0';
    pozitron_vfs_chdir(g_fm.current_path);
    load_directory(g_fm.current_path);
    update_title();
    subscribe_dir(g_fm.current_path);
}

static void navigate_to(const char* folder_name) {
    if (!folder_name || !folder_name[0]) return;
    if (g_fm.view_mode == VIEW_TRASH) return;
    if (poz_strcmp(folder_name, "..") == 0) { navigate_up(); return; }
    size_t len = poz_strlen(g_fm.current_path);
    if (len > 0 && g_fm.current_path[len - 1] != '/') poz_strcat(g_fm.current_path, "/");
    poz_strcat(g_fm.current_path, folder_name);
    normalize_dir_path(g_fm.current_path);
    if (g_fm.entered_from_devices &&
        !path_is_within_or_equal(g_fm.current_path, g_fm.entered_volume_root)) {
        clear_volume_entry_context();
    }
    pozitron_vfs_chdir(g_fm.current_path);
    load_directory(g_fm.current_path);
    update_title();
    subscribe_dir(g_fm.current_path);
}

static void build_full_path(const char* name, char* out, int out_size) {
    if (!out || out_size <= 0) return;
    if (!name) { out[0] = '\0'; return; }
    if (g_fm.view_mode == VIEW_TRASH) {
        poz_strncpy(out, name, out_size - 1);
        out[out_size - 1] = '\0';
        return;
    }
    int pos = 0;
    while (g_fm.current_path[pos] && pos < out_size - 1) {
        out[pos] = g_fm.current_path[pos]; pos++;
    }
    if (pos > 0 && out[pos - 1] != '/' && pos < out_size - 1) out[pos++] = '/';
    int i = 0;
    while (name[i] && pos < out_size - 1) out[pos++] = name[i++];
    out[pos] = '\0';
}

static void make_unique_name(const char* base, int is_dir, char* out, int out_size) {
    char full[PATH_MAX_LEN];
    for (int attempt = 0; attempt < 100; attempt++) {
        if (attempt == 0) {
            poz_strncpy(out, base, out_size - 1); out[out_size - 1] = '\0';
        } else {
            poz_strncpy(out, base, out_size - 1); out[out_size - 1] = '\0';
            poz_strcat(out, "_");
            char num[8]; pozitron_itoa(attempt, num, 10); poz_strcat(out, num);
        }
        build_full_path(out, full, sizeof(full));
        vfs_stat_t st;
        if (pozitron_vfs_stat(full, &st) != 0) return;
        (void)is_dir;
    }
}

static void action_new_file(void) {
    if (g_fm.view_mode != VIEW_FILES) return;
    char name[64];
    make_unique_name("newfile", 0, name, sizeof(name));
    char full[PATH_MAX_LEN];
    build_full_path(name, full, sizeof(full));
    int fd = pozitron_vfs_create(full);
    if (fd >= 0) {
        pozitron_vfs_close(fd);
        refresh_directory();
    }
}

static void action_new_folder(void) {
    if (g_fm.view_mode != VIEW_FILES) return;
    char name[64];
    make_unique_name("newfolder", 1, name, sizeof(name));
    char full[PATH_MAX_LEN];
    build_full_path(name, full, sizeof(full));
    if (pozitron_vfs_mkdir(full, 0755) == 0) {
        refresh_directory();
    }
}

extern uint32_t g_frame_counter;

static int selection_contains_dotdot(void) {
    for (int i = 0; i < g_fm.entry_count; i++) {
        if (!g_fm.selected[i]) continue;
        if (poz_strcmp(g_fm.entries[i].name, "..") == 0) return 1;
    }
    return 0;
}

static void run_fsactdo(uint32_t op) {
    (void)op;
    vfs_stat_t st;
    if (pozitron_vfs_stat(FS_ACTDO_PATH, &st) != 0) {
        pozitron_show_notif(POZ_NOTIF_ERROR, "Pozitron Explorer",
                            "fsactdo.poz not found");
        return;
    }
    const char* argv[2];
    argv[0] = "fsactdo.poz";
    argv[1] = "/";
    pozitron_create_args(FS_ACTDO_PATH, 2, argv);
}

static void action_delete(void) {
    if (g_fm.view_mode == VIEW_DEVICES) return;
    if (g_fm.entry_count <= 0 || g_fm.selected_count <= 0) return;
    if (selection_contains_dotdot()) return;

    uint32_t now = g_frame_counter * FRAME_MS;

    if (g_fm.pending_delete_index != -2) {
        g_fm.pending_delete_index = -2;
        g_fm.pending_delete_start_ms = now;
        g_fm.blink_state = 1;
        g_fm.last_blink_toggle_ms = now;
        return;
    }

    if (now - g_fm.pending_delete_start_ms >= DELETE_CONFIRM_MS) {
        g_fm.pending_delete_index = -1;
        return;
    }

    uint32_t total = 0;
    int count = 0;
    char paths_buf[MAX_ENTRIES][PATH_MAX_LEN];

    for (int i = 0; i < g_fm.entry_count; i++) {
        if (!g_fm.selected[i]) continue;
        if (count >= MAX_ENTRIES) break;
        if (poz_strcmp(g_fm.entries[i].name, "..") == 0) continue;

        if (g_fm.view_mode == VIEW_TRASH) {
            poz_strncpy(paths_buf[count], g_fm.entries[i].name, PATH_MAX_LEN - 1);
            paths_buf[count][PATH_MAX_LEN - 1] = '\0';
        } else {
            build_full_path(g_fm.entries[i].name, paths_buf[count], PATH_MAX_LEN);
        }
        total += (uint32_t)poz_strlen(paths_buf[count]) + 1;
        count++;
    }

    if (count == 0) {
        g_fm.pending_delete_index = -1;
        return;
    }

    char* blob = (char*)pozitron_malloc(total);
    if (!blob) {
        g_fm.pending_delete_index = -1;
        return;
    }

    uint32_t pos = 0;
    for (int i = 0; i < count; i++) {
        int len = (int)poz_strlen(paths_buf[i]);
        for (int k = 0; k < len; k++) blob[pos++] = paths_buf[i][k];
        blob[pos++] = '\0';
    }

    uint32_t op = is_trash_mode() ? POZ_FS_OP_PURGE : POZ_FS_OP_TRASH;
    pozitron_fs_opbuf_push(op, blob, total, (uint32_t)count);
    pozitron_free(blob);

    g_fm.pending_delete_index = -1;

    run_fsactdo(op);

    refresh_directory();
}

static void action_restore(void) {
    if (!is_trash_mode()) return;
    if (g_fm.entry_count <= 0 || g_fm.selected_count <= 0) return;

    uint32_t total = 0;
    int count = 0;
    char paths_buf[MAX_ENTRIES][PATH_MAX_LEN];

    for (int i = 0; i < g_fm.entry_count; i++) {
        if (!g_fm.selected[i]) continue;
        if (count >= MAX_ENTRIES) break;

        poz_strncpy(paths_buf[count], g_fm.entries[i].name, PATH_MAX_LEN - 1);
        paths_buf[count][PATH_MAX_LEN - 1] = '\0';
        total += (uint32_t)poz_strlen(paths_buf[count]) + 1;
        count++;
    }

    if (count == 0) return;

    char* blob = (char*)pozitron_malloc(total);
    if (!blob) return;

    uint32_t pos = 0;
    for (int i = 0; i < count; i++) {
        int len = (int)poz_strlen(paths_buf[i]);
        for (int k = 0; k < len; k++) blob[pos++] = paths_buf[i][k];
        blob[pos++] = '\0';
    }

    pozitron_fs_opbuf_push(POZ_FS_OP_RESTORE, blob, total, (uint32_t)count);
    pozitron_free(blob);

    run_fsactdo(POZ_FS_OP_RESTORE);

    refresh_directory();
}

static void action_delete_all(void) {
    if (!is_trash_mode()) return;

    pozitron_fs_opbuf_push(POZ_FS_OP_PURGE, NULL, 0, 0);
    run_fsactdo(POZ_FS_OP_PURGE);
    refresh_directory();
}

static void action_restore_all(void) {
    if (!is_trash_mode()) return;

    build_trash_path();

    int dfd = pozitron_vfs_open(g_fm.trash_path, O_RDONLY | O_DIRECTORY);
    if (dfd < 0) return;

    char names[MAX_ENTRIES][256];
    int count = 0;

    pozitron_dirent_t de;
    while (pozitron_vfs_readdir(dfd, &de) > 0) {
        if (count >= MAX_ENTRIES) break;
        if (poz_strcmp(de.d_name, ".") == 0) continue;
        if (poz_strcmp(de.d_name, "..") == 0) continue;

        int nl = de.d_namelen;
        if (nl > 255) nl = 255;
        for (int i = 0; i < nl; i++) names[count][i] = de.d_name[i];
        names[count][nl] = '\0';
        count++;
    }
    pozitron_vfs_close(dfd);

    if (count == 0) {
        pozitron_show_notif(POZ_NOTIF_INFO, "Pozitron Explorer",
                            "Trash is empty");
        return;
    }

    uint32_t total = 0;
    for (int i = 0; i < count; i++) {
        total += (uint32_t)poz_strlen(names[i]) + 1;
    }

    char* blob = (char*)pozitron_malloc(total);
    if (!blob) return;

    uint32_t pos = 0;
    for (int i = 0; i < count; i++) {
        int len = (int)poz_strlen(names[i]);
        for (int k = 0; k < len; k++) blob[pos++] = names[i][k];
        blob[pos++] = '\0';
    }

    pozitron_fs_opbuf_push(POZ_FS_OP_RESTORE, blob, total, (uint32_t)count);
    pozitron_free(blob);

    run_fsactdo(POZ_FS_OP_RESTORE);
    refresh_directory();
}

static void rename_insert_codepoint(uint32_t cp) {
    if (g_fm.renaming_index < 0 || g_fm.renaming_index >= g_fm.entry_count) return;
    if (g_fm.rename_length < 0) g_fm.rename_length = 0;
    if (g_fm.rename_length >= (int)sizeof(g_fm.rename_buffer) - 1) return;

    char bytes[4];
    int n = fm_utf8_encode(cp, bytes);
    if (n <= 0) return;
    if (g_fm.rename_length + n >= (int)sizeof(g_fm.rename_buffer)) return;
    for (int b = 0; b < n; b++) {
        g_fm.rename_buffer[g_fm.rename_length++] = bytes[b];
    }
    g_fm.rename_buffer[g_fm.rename_length] = '\0';
}

static void action_rename_begin(void) {
    if (g_fm.view_mode != VIEW_FILES) return;
    if (g_fm.entry_count <= 0 || g_fm.selected_count != 1) return;

    int idx = -1;
    for (int i = 0; i < g_fm.entry_count; i++) {
        if (g_fm.selected[i]) { idx = i; break; }
    }
    if (idx < 0 || idx >= g_fm.entry_count) return;

    file_entry_t* sel = &g_fm.entries[idx];
    if (poz_strcmp(sel->name, "..") == 0) return;

    g_fm.renaming_index = idx;
    poz_strncpy(g_fm.rename_buffer, sel->name, sizeof(g_fm.rename_buffer) - 1);
    g_fm.rename_buffer[sizeof(g_fm.rename_buffer) - 1] = '\0';
    g_fm.rename_length = (int)poz_strlen(g_fm.rename_buffer);
    g_fm.cursor_visible = 1;
    g_fm.last_cursor_toggle_ms = g_frame_counter * FRAME_MS;
    g_fm.pending_delete_index = -1;
}

static void action_rename_commit(void) {
    if (g_fm.renaming_index < 0 || g_fm.renaming_index >= g_fm.entry_count) {
        g_fm.renaming_index = -1;
        g_fm.rename_length = 0;
        g_fm.rename_buffer[0] = '\0';
        return;
    }
    if (g_fm.rename_length <= 0 || g_fm.rename_buffer[0] == '\0') {
        g_fm.renaming_index = -1;
        g_fm.rename_length = 0;
        g_fm.rename_buffer[0] = '\0';
        return;
    }

    g_fm.rename_buffer[(g_fm.rename_length < (int)sizeof(g_fm.rename_buffer))
                           ? g_fm.rename_length
                           : ((int)sizeof(g_fm.rename_buffer) - 1)] = '\0';

    file_entry_t* sel = &g_fm.entries[g_fm.renaming_index];

    if (poz_strcmp(sel->name, g_fm.rename_buffer) == 0) {
        g_fm.renaming_index = -1;
        g_fm.rename_length = 0;
        g_fm.rename_buffer[0] = '\0';
        return;
    }

    char old_path[PATH_MAX_LEN];
    char new_path[PATH_MAX_LEN];
    build_full_path(sel->name, old_path, sizeof(old_path));
    build_full_path(g_fm.rename_buffer, new_path, sizeof(new_path));

    pozitron_vfs_rename(old_path, new_path);
    g_fm.renaming_index = -1;
    g_fm.rename_length = 0;
    g_fm.rename_buffer[0] = '\0';
    refresh_directory();
}

static void action_rename_cancel(void) {
    g_fm.renaming_index = -1;
    g_fm.rename_length = 0;
    g_fm.rename_buffer[0] = '\0';
}

static void draw_entry_icon(int x, int y, int size, file_entry_t* entry) {
    if (!entry) return;
    pozbmp_t* icon = NULL;

    if (g_fm.view_mode == VIEW_DEVICES) {
        static pozbmp_t* g_disk_icon = NULL;
        static int g_disk_icon_loaded = 0;
        if (!g_disk_icon_loaded) {
            g_disk_icon_loaded = 1;
            g_disk_icon = pozbmp_load(DISK_ICON_PATH);
        }
        icon = g_disk_icon;
    } else if (entry->is_dir) {
        mime_entry_t* m = find_mime_for_dir();
        if (m) icon = get_mime_icon(m);
    } else {
        const char* ext = get_file_extension(entry->name);
        if (ext) {
            char ext_lower[32];
            int i = 0;
            while (ext[i] && i < (int)sizeof(ext_lower) - 1) {
                char c = ext[i];
                if (c >= 'A' && c <= 'Z') c = c - 'A' + 'a';
                ext_lower[i] = c;
                i++;
            }
            ext_lower[i] = '\0';
            mime_entry_t* m = find_mime_for_ext(ext_lower);
            if (m) icon = get_mime_icon(m);
        }
    }

    if (!icon) {
        load_unknown_icon();
        icon = g_unknown_icon;
    }

    if (icon && icon->pixels) {
        pozbmp_draw(icon, g_fb, (int)g_fb_width, (int)g_fb_height, x, y, size);
    }
}

static void render_gui(void) {
    if (!g_fb) return;
    if (g_fb_width != g_fm.client_width || g_fb_height != g_fm.client_height) {
        if (fm_realloc_fb(g_fm.client_width, g_fm.client_height) != 0) {
            return;
        }
    }

    int lh = fm_font_line_height();
    int visible_rows = get_visible_rows();
    int list_y = get_list_y();
    int status_y = get_status_y();

    app_draw_rect(0, 0, g_fb_width, g_fb_height, 0xC0C0C0);

    app_draw_rect(5, TOP_PANEL_Y, g_fm.client_width - 10, TOP_PANEL_HEIGHT, 0xE0E0E0);
    app_draw_rect_outline(5, TOP_PANEL_Y, g_fm.client_width - 10, TOP_PANEL_HEIGHT, 0x808080);

    int btn_ty = TOP_PANEL_Y + 3 + (20 - lh) / 2;
    if (btn_ty < TOP_PANEL_Y + 4) btn_ty = TOP_PANEL_Y + 4;

    int btn_count = get_action_button_count();
    for (int a = 0; a < btn_count; a++) {
        int bx = get_action_button_x(a);
        int bw = get_action_button_width(a);
        if (bx + bw > (int)g_fm.client_width - 10) break;

        app_draw_rect(bx, TOP_PANEL_Y + 3, bw, 20, 0xD4D0C8);
        app_draw_rect_outline(bx, TOP_PANEL_Y + 3, bw, 20, 0x404040);

        const char* txt = get_action_button_text(a);
        int text_w = fm_text_width(txt, -1);
        int tx = bx + (bw - text_w) / 2;
        if (tx < bx + 2) tx = bx + 2;
        app_draw_string_clipped(tx, btn_ty, txt, 0x000000, bw - 4);
    }

    int last_btn_x = 8;
    for (int a = 0; a < btn_count; a++) {
        last_btn_x = get_action_button_x(a) + get_action_button_width(a);
    }
    int path_start = last_btn_x + 8;
    if (path_start < 8) path_start = 8;
    int max_path_px = (int)g_fm.client_width - path_start - 16;
    if (max_path_px > 0) {
        const char* path_str;
        if (g_fm.view_mode == VIEW_DEVICES) path_str = "My Computer";
        else if (g_fm.view_mode == VIEW_TRASH) path_str = "Trash";
        else path_str = g_fm.current_path;
        app_draw_string_clipped(path_start, btn_ty, path_str, 0x000000, max_path_px);
    }

    int list_h = visible_rows * ROW_HEIGHT;
    app_draw_rect(5, list_y, g_fm.client_width - 10, list_h, 0xFFFFFF);
    app_draw_rect_outline(5, list_y, g_fm.client_width - 10, list_h, 0x808080);

    int hdr_ty = list_y + ((ROW_HEIGHT - 1) - lh) / 2;
    if (hdr_ty < list_y + 1) hdr_ty = list_y + 1;

    app_draw_rect(6, list_y, g_fm.client_width - 12, ROW_HEIGHT - 1, 0xE8E8E8);
    if (g_fm.view_mode == VIEW_DEVICES)
        app_draw_string(32, hdr_ty, "Device", 0x000000, -1);
    else if (g_fm.view_mode == VIEW_TRASH)
        app_draw_string(32, hdr_ty, "Trash item", 0x000000, -1);
    else
        app_draw_string(32, hdr_ty, "Name", 0x000000, -1);

    int ext_x = (int)g_fm.client_width - 142; if (ext_x < 32) ext_x = 32;
    app_draw_string_clipped(ext_x, hdr_ty, "Type", 0x000000, 36);
    int size_x = (int)g_fm.client_width - 90; if (size_x < 32) size_x = 32;
    app_draw_string_clipped(size_x, hdr_ty, "Size", 0x000000, 82);

    for (int i = 0; i < visible_rows; i++) {
        int idx = g_fm.scroll_offset + i;
        if (idx < 0 || idx >= g_fm.entry_count) break;

        file_entry_t* entry = &g_fm.entries[idx];
        int row_y = list_y + ((i + 1) * ROW_HEIGHT);
        int row_ty = row_y + ROW_PADDING + (ROW_INTERACTIVE_HEIGHT - lh) / 2;
        if (row_ty < row_y + ROW_PADDING) row_ty = row_y + ROW_PADDING;

        uint32_t bg_color = 0xFFFFFF;
        uint32_t text_color = 0x000000;

        int is_sel = g_fm.selected[idx];
        int is_cursor = (idx == g_fm.selected_index);

        if (idx == g_fm.renaming_index) {
            bg_color = 0xFFFFCC;
            text_color = 0x000000;
        } else if (g_fm.pending_delete_index == -2 && is_sel) {
            bg_color = g_fm.blink_state ? BLINK_COLOR_ON : BLINK_COLOR_OFF;
            text_color = g_fm.blink_state ? 0xFFFFFF : 0x000000;
        } else if (is_sel) {
            bg_color = g_ui_theme.list_selected;
            text_color = 0xFFFFFF;
        } else if (idx == g_fm.hover_index) {
            bg_color = g_ui_theme.list_hover;
        }

        app_draw_rect(6, row_y + ROW_PADDING,
                      g_fm.client_width - 12, ROW_INTERACTIVE_HEIGHT, bg_color);

        if (is_sel && is_cursor && g_fm.selected_count > 1) {
            app_draw_rect_outline(6, row_y + ROW_PADDING,
                                  g_fm.client_width - 12, ROW_INTERACTIVE_HEIGHT, 0x000000);
        }

        int icon_y = row_y + (ROW_HEIGHT - ICON_DISPLAY_SIZE) / 2;
        draw_entry_icon(12, icon_y, ICON_DISPLAY_SIZE, entry);

        int name_max_px = (ext_x - 8) - 32;
        if (name_max_px < 1) name_max_px = 1;

        if (idx == g_fm.renaming_index) {
            app_draw_string_clipped(32, row_ty, g_fm.rename_buffer, text_color, name_max_px);
            if (g_fm.cursor_visible) {
                int cursor_x = 32 + fm_text_width_clipped(g_fm.rename_buffer, name_max_px);
                int cur_y = row_y + ROW_PADDING + 2;
                int cur_h = ROW_INTERACTIVE_HEIGHT - 4;
                if (cur_h < 4) cur_h = 4;
                app_draw_rect(cursor_x, cur_y, 1, cur_h, 0x000000);
            }
        } else {
            app_draw_string_clipped(32, row_ty, entry->name, text_color, name_max_px);
        }

        int ext_max_px = (size_x - 4) - ext_x;
        if (ext_max_px < 1) ext_max_px = 1;
        if (g_fm.view_mode == VIEW_DEVICES) {
            app_draw_string_clipped(ext_x, row_ty, entry->extension, text_color, ext_max_px);
        } else {
            if (!entry->is_dir && entry->extension[0] != '\0') {
                app_draw_string_clipped(ext_x, row_ty, entry->extension, text_color, ext_max_px);
            } else if (entry->is_dir) {
                app_draw_string_clipped(ext_x, row_ty, "DIR", text_color, ext_max_px);
            }
        }

        if (g_fm.client_width > 200) {
            int size_max_px = ((int)g_fm.client_width - 10) - size_x;
            if (size_max_px < 1) size_max_px = 1;
            if (g_fm.view_mode == VIEW_DEVICES) {
                if (entry->size > 0) {
                    char size_str[24];
                    pozitron_itoa(entry->size, size_str, 10);
                    poz_strcat(size_str, " MB");
                    app_draw_string_clipped(size_x, row_ty, size_str, text_color, size_max_px);
                } else {
                    app_draw_string_clipped(size_x, row_ty, "N/A", text_color, size_max_px);
                }
            } else if (!entry->is_dir) {
                char size_str[16];
                pozitron_itoa(entry->size, size_str, 10);
                poz_strcat(size_str, " B");
                app_draw_string_clipped(size_x, row_ty, size_str, text_color, size_max_px);
            }
        }
    }

    if (g_fm.lasso_active) {
        int lx1 = g_fm.lasso_start_x;
        int ly1 = g_fm.lasso_start_y;
        int lx2 = g_fm.lasso_cur_x;
        int ly2 = g_fm.lasso_cur_y;
        if (lx1 > lx2) { int t = lx1; lx1 = lx2; lx2 = t; }
        if (ly1 > ly2) { int t = ly1; ly1 = ly2; ly2 = t; }
        int lw = lx2 - lx1;
        int l_box_h = ly2 - ly1;
        if (lw > 1 && l_box_h > 1) {
            app_draw_rect_outline(lx1, ly1, lw, l_box_h, 0x404040);
        }
    }

    app_draw_rect(5, status_y, g_fm.client_width - 10, STATUS_BAR_HEIGHT, 0xD4D0C8);
    app_draw_rect_outline(5, status_y, g_fm.client_width - 10, STATUS_BAR_HEIGHT, 0x808080);

    char status_str[128];
    if (g_fm.renaming_index >= 0) {
        poz_strcpy(status_str, "Rename: type new name | ENTER to apply | ESC to cancel");
    } else {
        char nbuf[16];
        pozitron_itoa(g_fm.selected_count, nbuf, 10);
        poz_strcpy(status_str, nbuf);
        if (g_fm.view_mode == VIEW_DEVICES) {
            poz_strcat(status_str, " of ");
            pozitron_itoa(g_fm.entry_count, nbuf, 10);
            poz_strcat(status_str, nbuf);
            poz_strcat(status_str, " devices");
        } else if (g_fm.view_mode == VIEW_TRASH) {
            poz_strcat(status_str, " of ");
            pozitron_itoa(g_fm.entry_count, nbuf, 10);
            poz_strcat(status_str, nbuf);
            poz_strcat(status_str, " in trash");
        } else {
            poz_strcat(status_str, " of ");
            pozitron_itoa(g_fm.entry_count, nbuf, 10);
            poz_strcat(status_str, nbuf);
            poz_strcat(status_str, " selected");
        }
        if (g_fm.pending_delete_index == -2) {
            if (is_trash_mode()) poz_strcat(status_str, " | DELETE again to purge");
            else                 poz_strcat(status_str, " | DELETE again for trash");
        }
    }
    int st_ty = status_y + (STATUS_BAR_HEIGHT - lh) / 2;
    if (st_ty < status_y + 1) st_ty = status_y + 1;
    app_draw_string_clipped(10, st_ty, status_str, 0x333333, (int)g_fm.client_width - 20);

    pozitron_blit(g_fm.window_id, 0, 0,
                  (int)g_fm.client_width, (int)g_fm.client_height,
                  g_fb);

    pozitron_flush_window(g_fm.window_id);
}

static void execute_index(int idx) {
    if (g_fm.entry_count <= 0 || idx < 0 || idx >= g_fm.entry_count) return;

    if (g_fm.view_mode == VIEW_TRASH) return;

    if (g_fm.view_mode == VIEW_DEVICES) {
        if (idx < 0 || idx >= g_volume_count) return;

        int disk_id = g_volumes[idx].disk_id;
        int vol_index = g_volumes[idx].vol_index;

        char mountpoint[128];
        if (find_mount_for_volume(disk_id, vol_index, mountpoint, sizeof(mountpoint))) {
            g_fm.view_mode = VIEW_FILES;
            poz_strcpy(g_fm.current_path, mountpoint);
            normalize_dir_path(g_fm.current_path);
            set_volume_entry_context(g_fm.current_path);
            pozitron_vfs_chdir(g_fm.current_path);
            load_directory(g_fm.current_path);
            update_title();
            subscribe_dir(g_fm.current_path);
            return;
        }

        char dev_str[8]; pozitron_itoa(disk_id, dev_str, 10);
        char auto_mount[64];
        poz_strcpy(auto_mount, "/mnt/auto_");
        char num[8]; pozitron_itoa(idx, num, 10); poz_strcat(auto_mount, num);

        pozitron_vfs_mkdir(auto_mount, 0755);
        int r = pozitron_mount(dev_str, auto_mount, "ext2");
        if (r != 0) return;
        g_fm.view_mode = VIEW_FILES;
        poz_strcpy(g_fm.current_path, auto_mount);
        normalize_dir_path(g_fm.current_path);
        set_volume_entry_context(g_fm.current_path);
        pozitron_vfs_chdir(g_fm.current_path);
        load_directory(g_fm.current_path);
        update_title();
        subscribe_dir(g_fm.current_path);
        return;
    }

    file_entry_t* selected = &g_fm.entries[idx];

    if (selected->is_dir) {
        navigate_to(selected->name);
        return;
    }

    char file_path[PATH_MAX_LEN];
    build_full_path(selected->name, file_path, sizeof(file_path));

    if (is_executable_file(selected->name)) {
        pozitron_create(file_path);
        return;
    }

    const char* viewer_path = get_viewer_for_file(selected->name);

    if (!viewer_path) {
        char msg[128];
        poz_strcpy(msg, "No association for .");
        const char* ext = get_file_extension(selected->name);
        if (ext) {
            int i = 0;
            int len = (int)poz_strlen(msg);
            while (ext[i] && i < 40 && len < (int)sizeof(msg) - 1) {
                msg[len++] = ext[i++];
            }
            msg[len] = '\0';
        } else {
            poz_strcat(msg, "(none)");
        }

        pozitron_show_notif(POZ_NOTIF_INFO,
                            "Pozitron Explorer",
                            msg);
        return;
    }

    vfs_stat_t st;
    if (pozitron_vfs_stat(viewer_path, &st) != 0) {
        char msg[256];
        poz_strcpy(msg, "Viewer not found: ");
        poz_strcat(msg, viewer_path);
        pozitron_show_notif(POZ_NOTIF_ERROR,
                            "Pozitron Explorer",
                            msg);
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

static void execute_selected(void) {
    if (is_trash_mode() || g_fm.entry_count <= 0) return;
    if (g_fm.selected_count == 1) {
        for (int i = 0; i < g_fm.entry_count; i++) {
            if (g_fm.selected[i]) { execute_index(i); return; }
        }
    } else if (g_fm.selected_count == 0 &&
               g_fm.selected_index >= 0 && g_fm.selected_index < g_fm.entry_count) {
        execute_index(g_fm.selected_index);
    }
}

static void action_copy_or_cut(int is_cut) {
    if (g_fm.view_mode != VIEW_FILES) return;
    if (g_fm.entry_count <= 0 || g_fm.selected_count <= 0) return;

    uint32_t total = 0;
    int count = 0;
    char paths_buf[MAX_ENTRIES][PATH_MAX_LEN];

    for (int i = 0; i < g_fm.entry_count; i++) {
        if (!g_fm.selected[i]) continue;
        if (count >= MAX_ENTRIES) break;
        if (poz_strcmp(g_fm.entries[i].name, "..") == 0) continue;

        build_full_path(g_fm.entries[i].name, paths_buf[count], PATH_MAX_LEN);
        total += (uint32_t)poz_strlen(paths_buf[count]) + 1;
        count++;
    }

    if (count == 0) return;

    char* blob = (char*)pozitron_malloc(total);
    if (!blob) return;

    uint32_t pos = 0;
    for (int i = 0; i < count; i++) {
        int len = (int)poz_strlen(paths_buf[i]);
        for (int k = 0; k < len; k++) blob[pos++] = paths_buf[i][k];
        blob[pos++] = '\0';
    }

    uint32_t op = is_cut ? POZ_FS_OP_MOVE : POZ_FS_OP_COPY;
    pozitron_fs_opbuf_push(op, blob, total, (uint32_t)count);
    pozitron_free(blob);
}

static void action_paste(void) {
    if (g_fm.view_mode != VIEW_FILES) return;

    if (pozitron_fs_opbuf_count() <= 0) {
        pozitron_show_notif(POZ_NOTIF_INFO, "Pozitron Explorer",
                            "Nothing to paste");
        return;
    }

    vfs_stat_t st;
    if (pozitron_vfs_stat(FS_ACTDO_PATH, &st) != 0) {
        pozitron_show_notif(POZ_NOTIF_ERROR, "Pozitron Explorer",
                            "fsactdo.poz not found");
        return;
    }

    const char* argv[2];
    argv[0] = "fsactdo.poz";
    argv[1] = g_fm.current_path;

    pozitron_create_args(FS_ACTDO_PATH, 2, argv);
}

static void check_window_resize(void) {
    window_info_t win_info;
    if (pozitron_get_window_info(g_fm.window_id, &win_info) != 0) return;

    uint32_t new_width = win_info.width;
    uint32_t new_height = win_info.height;

    if (new_width != g_fm.last_width || new_height != g_fm.last_height) {
        if (new_width < MIN_WINDOW_WIDTH) new_width = MIN_WINDOW_WIDTH;
        if (new_height < MIN_WINDOW_HEIGHT) new_height = MIN_WINDOW_HEIGHT;

        uint32_t nw = win_info.client_width;
        uint32_t nh = win_info.client_height;

        if (fm_realloc_fb(nw, nh) != 0) {
            pozitron_show_notif(POZ_NOTIF_ERROR,
                                "Pozitron Explorer",
                                "Out of memory for framebuffer");
            g_fm.last_width = new_width;
            g_fm.last_height = new_height;
            return;
        }

        g_fm.width = new_width;
        g_fm.height = new_height;
        g_fm.client_width = nw;
        g_fm.client_height = nh;
        g_fm.title_height = win_info.title_height;
        g_fm.needs_layout_update = 1;

        int visible_rows = get_visible_rows();
        if (g_fm.scroll_offset + visible_rows > g_fm.entry_count && g_fm.scroll_offset > 0) {
            g_fm.scroll_offset = g_fm.entry_count - visible_rows;
            if (g_fm.scroll_offset < 0) g_fm.scroll_offset = 0;
        }
        if (g_fm.selected_index >= 0) {
            if (g_fm.selected_index < g_fm.scroll_offset) g_fm.scroll_offset = g_fm.selected_index;
            else if (g_fm.selected_index >= g_fm.scroll_offset + visible_rows)
                g_fm.scroll_offset = g_fm.selected_index - visible_rows + 1;
        }

        g_fm.last_width = new_width;
        g_fm.last_height = new_height;
    }
}

uint32_t g_frame_counter = 0;

int main(int argc, char** argv) {
    if (argc < 0 || argc > 1024) { argc = 0; argv = NULL; }

    clear_volume_entry_context();

    win_params_t wp;
    wp.title = "Pozitron Explorer";
    wp.x = 60;
    wp.y = 70;
    wp.width = g_fm.width;
    wp.height = g_fm.height;
    wp.flags = WINDOW_CLOSABLE | WINDOW_MOVABLE | WINDOW_RESIZABLE |
               WINDOW_HAS_TITLE | WINDOW_MINIMIZABLE | WINDOW_MAXIMIZABLE;

    g_fm.window_id = pozitron_create_window(&wp);
    if (g_fm.window_id < 0) {
        pozitron_write("[FM Error] Window error!\n");
        pozitron_exit(1);
    }

    if (pozitron_enable_canvas(g_fm.window_id) != 0) {
        pozitron_write("[FM Error] Canvas fail!\n");
        pozitron_close_window(g_fm.window_id);
        pozitron_exit(1);
    }

    pozitron_enable_input(g_fm.window_id, 1);

    window_info_t init_info;
    if (pozitron_get_window_info(g_fm.window_id, &init_info) == 0) {
        g_fm.width = init_info.width;
        g_fm.height = init_info.height;
        g_fm.client_width = init_info.client_width;
        g_fm.client_height = init_info.client_height;
        g_fm.title_height = init_info.title_height;
        g_fm.last_width = init_info.width;
        g_fm.last_height = init_info.height;
    }

    if (fm_realloc_fb(g_fm.client_width, g_fm.client_height) != 0) {
        pozitron_write("[FM Error] Framebuffer alloc failed!\n");
        pozitron_close_window(g_fm.window_id);
        pozitron_exit(1);
    }

    build_paths();
    load_theme();
    subscribe_theme(g_fm.window_id);

    int start_in_trash = 0;

    if (argc >= 2 && argv && argv[1] && argv[1][0]) {
        const char* arg = argv[1];

        if (poz_strcmp(arg, TRASH_VIRTUAL_PATH) == 0) {
            start_in_trash = 1;
            g_fm.view_mode = VIEW_TRASH;
            build_trash_path();
            poz_strcpy(g_fm.current_path, g_fm.trash_path);
        } else {
            vfs_stat_t st;
            if (pozitron_vfs_stat(arg, &st) == 0) {
                int is_dir = (st.st_mode & FS_DIRECTORY) ? 1 : 0;

                if (is_dir) {
                    poz_strcpy(g_fm.current_path, arg);
                    normalize_dir_path(g_fm.current_path);
                    pozitron_vfs_chdir(g_fm.current_path);
                } else {
                    int last_slash = -1;
                    int i;
                    for (i = 0; arg[i]; i++) {
                        if (arg[i] == '/') last_slash = i;
                    }

                    if (last_slash >= 0) {
                        char dir_only[PATH_MAX_LEN];
                        int j = 0;
                        for (i = 0; i < last_slash && j < PATH_MAX_LEN - 1; i++) {
                            dir_only[j++] = arg[i];
                        }
                        dir_only[j] = '\0';
                        if (j == 0) {
                            dir_only[0] = '/';
                            dir_only[1] = '\0';
                        }
                        poz_strcpy(g_fm.current_path, dir_only);
                        normalize_dir_path(g_fm.current_path);
                        pozitron_vfs_chdir(g_fm.current_path);
                    } else {
                        if (pozitron_vfs_getcwd(g_fm.current_path, PATH_MAX_LEN) != 0)
                            poz_strcpy(g_fm.current_path, "/");
                        normalize_dir_path(g_fm.current_path);
                    }

                    const char* fname = arg + last_slash + 1;
                    poz_strncpy(g_select_file_on_load, fname, sizeof(g_select_file_on_load) - 1);
                    g_select_file_on_load[sizeof(g_select_file_on_load) - 1] = '\0';
                }
            } else {
                if (pozitron_vfs_getcwd(g_fm.current_path, PATH_MAX_LEN) != 0)
                    poz_strcpy(g_fm.current_path, "/");
                normalize_dir_path(g_fm.current_path);
            }
        }
    } else {
        if (pozitron_vfs_getcwd(g_fm.current_path, PATH_MAX_LEN) != 0)
            poz_strcpy(g_fm.current_path, "/");
        normalize_dir_path(g_fm.current_path);
    }

    load_mime_db();

    if (start_in_trash) {
        load_directory(TRASH_VIRTUAL_PATH);
    } else {
        load_directory(g_fm.current_path);
    }
    update_title();

    subscribe_assoc();
    if (g_fm.view_mode == VIEW_FILES) {
        subscribe_dir(g_fm.current_path);
    } else if (g_fm.view_mode == VIEW_TRASH) {
        subscribe_dir(g_fm.trash_path);
    }

    event_t ev;
    input_event_t ie;

    render_gui();

    int running = 1;
    uint32_t resize_check_counter = 0;

    while (running) {
        int need_redraw = 0;

        resize_check_counter++;
        if (resize_check_counter >= 3) {
            resize_check_counter = 0;
            check_window_resize();
            if (g_fm.needs_layout_update) {
                g_fm.needs_layout_update = 0;
                need_redraw = 1;
            }
        }

        {
            uint32_t now = g_frame_counter * FRAME_MS;
            if (g_fm.pending_delete_index == -2) {
                if (now - g_fm.pending_delete_start_ms >= DELETE_CONFIRM_MS) {
                    g_fm.pending_delete_index = -1;
                    need_redraw = 1;
                } else if (now - g_fm.last_blink_toggle_ms >= BLINK_PERIOD_MS) {
                    g_fm.blink_state = !g_fm.blink_state;
                    g_fm.last_blink_toggle_ms = now;
                    need_redraw = 1;
                }
            }

            if (g_fm.renaming_index >= 0) {
                if (now - g_fm.last_cursor_toggle_ms >= CURSOR_BLINK_MS) {
                    g_fm.cursor_visible = !g_fm.cursor_visible;
                    g_fm.last_cursor_toggle_ms = now;
                    need_redraw = 1;
                }
            }
        }

        while (pozitron_poll_input(g_fm.window_id, &ie)) {
            int visible_rows = get_visible_rows();

            if (ie.type == POZ_EVENT_FS_CHANGE) {
                if (g_theme_watch_id >= 0 && (int)ie.fs.watch_id == g_theme_watch_id) {
                    load_theme();
                    need_redraw = 1;
                    continue;
                }
                if ((int)ie.fs.watch_id == g_fm.watch_assoc_id) {
                    load_mime_db();
                    if (g_fm.watch_assoc_id >= 0) {
                        pozitron_fs_watch_remove(g_fm.watch_assoc_id);
                        g_fm.watch_assoc_id = -1;
                    }
                    if (g_assoc_path[0]) {
                        g_fm.watch_assoc_id = pozitron_fs_watch_add(g_assoc_path, g_fm.window_id);
                    }
                    need_redraw = 1;
                    continue;
                }
                if ((int)ie.fs.watch_id == g_fm.watch_dir_id) {
                    if (g_fm.renaming_index < 0 && !g_fm.lasso_active && !g_fm.pressed) {
                        refresh_directory();
                        need_redraw = 1;
                    }
                    continue;
                }
                continue;
            }

            if (ie.type == POZ_EVENT_MOUSE_MOVE) {
                if (g_fm.renaming_index >= 0) continue;

                int mx = ie.mouse.x;
                int my = ie.mouse.y;

                if (g_fm.pressed && !g_fm.lasso_active) {
                    int dx = mx - g_fm.press_x;
                    int dy = my - g_fm.press_y;
                    int adx = dx < 0 ? -dx : dx;
                    int ady = dy < 0 ? -dy : dy;
                    if (adx > LASSO_THRESHOLD_PX || ady > LASSO_THRESHOLD_PX) {
                        g_fm.lasso_active = 1;
                        g_fm.lasso_start_x = g_fm.press_x;
                        g_fm.lasso_start_y = g_fm.press_y;
                        g_fm.lasso_cur_x = mx;
                        g_fm.lasso_cur_y = my;
                        need_redraw = 1;
                    }
                }

                if (g_fm.lasso_active) {
                    if (!pozitron_left_button(ie.mouse.buttons)) {
                        g_fm.pressed = 0;
                        g_fm.lasso_active = 0;
                        need_redraw = 1;
                        continue;
                    }
                    g_fm.lasso_cur_x = mx;
                    g_fm.lasso_cur_y = my;

                    int lx1 = g_fm.lasso_start_x;
                    int ly1 = g_fm.lasso_start_y;
                    int lx2 = g_fm.lasso_cur_x;
                    int ly2 = g_fm.lasso_cur_y;
                    if (lx1 > lx2) { int t = lx1; lx1 = lx2; lx2 = t; }
                    if (ly1 > ly2) { int t = ly1; ly1 = ly2; ly2 = t; }

                    apply_lasso_selection(lx1, ly1, lx2, ly2, g_fm.lasso_additive);
                    need_redraw = 1;
                    continue;
                }

                int clicked_row = get_row_from_mouse(mx, my);
                if (clicked_row >= 0) {
                    int hover = g_fm.scroll_offset + clicked_row;
                    if (hover >= 0 && hover < g_fm.entry_count) {
                        if (hover != g_fm.hover_index) {
                            g_fm.hover_index = hover;
                            need_redraw = 1;
                        }
                    } else if (g_fm.hover_index != -1) {
                        g_fm.hover_index = -1;
                        need_redraw = 1;
                    }
                } else if (g_fm.hover_index != -1) {
                    g_fm.hover_index = -1;
                    need_redraw = 1;
                }
                continue;
            }

            if (ie.type == POZ_EVENT_MOUSE_BUTTON) {
                int mx = ie.mouse.x;
                int my = ie.mouse.y;
                uint8_t kbd = pozitron_get_key_state();
                int shift = (kbd & POZ_MOD_SHIFT) ? 1 : 0;
                int ctrl  = (kbd & POZ_MOD_CTRL)  ? 1 : 0;

                if (pozitron_left_button(ie.mouse.buttons)) {
                    if (g_fm.pressed) continue;

                    if (g_fm.renaming_index >= 0) {
                        action_rename_commit();
                        need_redraw = 1;
                        continue;
                    }

                    int action = hit_test_action_button(mx, my);
                    if (action >= 0) {
                        if (is_trash_mode()) {
                            switch (action) {
                                case ACTION_TRASH_DELETE:      action_delete(); need_redraw = 1; break;
                                case ACTION_TRASH_DELETE_ALL:  action_delete_all(); need_redraw = 1; break;
                                case ACTION_TRASH_RESTORE:     action_restore(); need_redraw = 1; break;
                                case ACTION_TRASH_RESTORE_ALL: action_restore_all(); need_redraw = 1; break;
                                case ACTION_TRASH_REFRESH:     refresh_directory(); need_redraw = 1; break;
                            }
                        } else {
                            switch (action) {
                                case ACTION_UP:      navigate_up(); need_redraw = 1; break;
                                case ACTION_NEWFILE: action_new_file(); need_redraw = 1; break;
                                case ACTION_NEWDIR:  action_new_folder(); need_redraw = 1; break;
                                case ACTION_RENAME:  action_rename_begin(); need_redraw = 1; break;
                                case ACTION_DELETE:  action_delete(); need_redraw = 1; break;
                                case ACTION_REFRESH: refresh_directory(); need_redraw = 1; break;
                            }
                        }
                        continue;
                    }

                    if (point_in_list_area(mx, my)) {
                        int clicked_row = get_row_from_mouse(mx, my);
                        int clicked_index = -1;
                        if (clicked_row >= 0) {
                            int tmp = g_fm.scroll_offset + clicked_row;
                            if (tmp >= 0 && tmp < g_fm.entry_count) clicked_index = tmp;
                        }

                        if (clicked_index >= 0) {
                            uint32_t now = ie.timestamp;

                            if (clicked_index == g_fm.last_click_index &&
                                (now - g_fm.last_click_time) < 400) {
                                select_single(clicked_index);
                                execute_index(clicked_index);
                                g_fm.last_click_index = -1;
                                need_redraw = 1;
                            } else {
                                if (ctrl) {
                                    select_toggle(clicked_index);
                                } else if (shift) {
                                    select_range_keep_anchor(clicked_index);
                                } else {
                                    if (!g_fm.selected[clicked_index] || g_fm.selected_count > 1) {
                                        select_single(clicked_index);
                                    } else {
                                        g_fm.anchor_index = clicked_index;
                                        g_fm.selected_index = clicked_index;
                                    }
                                }
                                g_fm.last_click_index = clicked_index;
                                g_fm.last_click_time = now;
                                g_fm.pending_delete_index = -1;
                                need_redraw = 1;
                            }
                        } else {
                            g_fm.pressed = 1;
                            g_fm.press_x = mx;
                            g_fm.press_y = my;
                            g_fm.lasso_additive = ctrl;
                            g_fm.lasso_active = 0;

                            if (!ctrl) {
                                clear_selection();
                            }
                            g_fm.pending_delete_index = -1;
                            need_redraw = 1;
                        }
                    }
                } else {
                    if (g_fm.pressed || g_fm.lasso_active) {
                        g_fm.pressed = 0;
                        g_fm.lasso_active = 0;
                        need_redraw = 1;
                    }
                }
                continue;
            }

            if (ie.type == POZ_EVENT_KEY_DOWN) {
                uint8_t  code = ie.key.scancode;
                uint8_t  mods = ie.key.modifiers;
                uint32_t cp   = ie.key.codepoint;

                int shift = (mods & POZ_MOD_SHIFT) ? 1 : 0;
                int ctrl  = (mods & POZ_MOD_CTRL)  ? 1 : 0;

                if (g_fm.renaming_index >= 0) {
                    if (code == POZ_KEY_ENTER) {
                        action_rename_commit();
                        need_redraw = 1;
                    } else if (code == POZ_KEY_ESC) {
                        action_rename_cancel();
                        need_redraw = 1;
                    } else if (code == POZ_KEY_BACKSPACE) {
                        if (g_fm.rename_length > 0 &&
                            g_fm.rename_length < (int)sizeof(g_fm.rename_buffer)) {
                            g_fm.rename_length--;
                            g_fm.rename_buffer[g_fm.rename_length] = '\0';
                            need_redraw = 1;
                        }
                    } else if (!ctrl && cp >= 0x20 && cp != 0x7F) {
                        rename_insert_codepoint(cp);
                        need_redraw = 1;
                    }
                    continue;
                }

                if (code == POZ_KEY_C && ctrl) {
                    action_copy_or_cut(0);
                    continue;
                }
                if (code == POZ_KEY_X && ctrl) {
                    action_copy_or_cut(1);
                    continue;
                }
                if (code == POZ_KEY_V && ctrl) {
                    action_paste();
                    continue;
                }
                if (code == POZ_KEY_A && ctrl) {
                    select_all();
                    need_redraw = 1;
                    continue;
                }
                if (code == POZ_KEY_N && ctrl) {
                    action_new_file();
                    need_redraw = 1;
                    continue;
                }
                if (code == POZ_KEY_F && ctrl) {
                    action_new_folder();
                    need_redraw = 1;
                    continue;
                }

                if (code == POZ_KEY_ESC) {
                    if (g_fm.pending_delete_index == -2) {
                        g_fm.pending_delete_index = -1;
                        need_redraw = 1;
                    } else if (g_fm.selected_count > 1) {
                        if (g_fm.selected_index >= 0 && g_fm.selected_index < g_fm.entry_count) {
                            select_single(g_fm.selected_index);
                        } else {
                            clear_selection();
                        }
                        need_redraw = 1;
                    } else {
                        clear_selection();
                        need_redraw = 1;
                    }
                    continue;
                }

                if (code == POZ_KEY_DOWN) {
                    if (g_fm.entry_count > 0) {
                        int next = -1;
                        if (g_fm.selected_index < 0) next = 0;
                        else if (g_fm.selected_index < g_fm.entry_count - 1) next = g_fm.selected_index + 1;

                        if (next >= 0 && next < g_fm.entry_count) {
                            if (shift) {
                                if (g_fm.anchor_index < 0 || g_fm.anchor_index >= g_fm.entry_count) {
                                    g_fm.anchor_index = (g_fm.selected_index >= 0 && g_fm.selected_index < g_fm.entry_count)
                                                            ? g_fm.selected_index : next;
                                }
                                int target = (g_fm.selected_index >= 0) ? (g_fm.selected_index + 1) : next;
                                if (target >= 0 && target < g_fm.entry_count) {
                                    select_range_keep_anchor(target);
                                    if (target >= g_fm.scroll_offset + visible_rows) {
                                        g_fm.scroll_offset = target - visible_rows + 1;
                                    }
                                    if (g_fm.scroll_offset < 0) g_fm.scroll_offset = 0;
                                }
                            } else {
                                select_single(next);
                                if (next >= g_fm.scroll_offset + visible_rows) {
                                    g_fm.scroll_offset = next - visible_rows + 1;
                                }
                                if (g_fm.scroll_offset < 0) g_fm.scroll_offset = 0;
                            }
                            g_fm.pending_delete_index = -1;
                            need_redraw = 1;
                        }
                    }
                    continue;
                }

                if (code == POZ_KEY_UP) {
                    if (g_fm.entry_count > 0) {
                        int next = -1;
                        if (g_fm.selected_index < 0) next = 0;
                        else if (g_fm.selected_index > 0) next = g_fm.selected_index - 1;

                        if (next >= 0 && next < g_fm.entry_count) {
                            if (shift) {
                                if (g_fm.anchor_index < 0 || g_fm.anchor_index >= g_fm.entry_count) {
                                    g_fm.anchor_index = (g_fm.selected_index >= 0 && g_fm.selected_index < g_fm.entry_count)
                                                            ? g_fm.selected_index : next;
                                }
                                int target = (g_fm.selected_index > 0) ? (g_fm.selected_index - 1) : next;
                                if (target >= 0 && target < g_fm.entry_count) {
                                    select_range_keep_anchor(target);
                                    if (target < g_fm.scroll_offset) g_fm.scroll_offset = target;
                                    if (g_fm.scroll_offset < 0) g_fm.scroll_offset = 0;
                                }
                            } else {
                                select_single(next);
                                if (next < g_fm.scroll_offset) g_fm.scroll_offset = next;
                                if (g_fm.scroll_offset < 0) g_fm.scroll_offset = 0;
                            }
                            g_fm.pending_delete_index = -1;
                            need_redraw = 1;
                        }
                    }
                    continue;
                }

                if (code == POZ_KEY_ENTER) {
                    execute_selected();
                    g_fm.pending_delete_index = -1;
                    need_redraw = 1;
                    continue;
                }

                if (code == POZ_KEY_BACKSPACE) {
                    navigate_up();
                    g_fm.pending_delete_index = -1;
                    need_redraw = 1;
                    continue;
                }

                if (code == POZ_KEY_DELETE) {
                    action_delete();
                    need_redraw = 1;
                    continue;
                }

                if (code == POZ_KEY_F2) {
                    action_rename_begin();
                    need_redraw = 1;
                    continue;
                }

                if (code == POZ_KEY_F5) {
                    refresh_directory();
                    need_redraw = 1;
                    continue;
                }
            }

            if (ie.type == POZ_EVENT_MOUSE_WHEEL) {
                if (g_fm.renaming_index >= 0) continue;
                if (ie.mouse.wheel < 0) {
                    if (g_fm.scroll_offset + visible_rows < g_fm.entry_count) {
                        g_fm.scroll_offset++;
                        need_redraw = 1;
                    }
                } else if (ie.mouse.wheel > 0) {
                    if (g_fm.scroll_offset > 0) {
                        g_fm.scroll_offset--;
                        need_redraw = 1;
                    }
                }
                continue;
            }
        }

        while (pozitron_poll_event(g_fm.window_id, &ev)) {
            if (ev.type == POZ_EVENT_WINDOW_CLOSE_REQUEST ||
                ev.type == POZ_EVENT_BUTTON_CLICK) {
                running = 0;
                break;
            }
        }
        if (!running) break;

        if (need_redraw) render_gui();

        g_frame_counter++;
        pozitron_msleep(FRAME_MS);
    }

    unsubscribe_dir();
    if (g_fm.watch_assoc_id >= 0) {
        pozitron_fs_watch_remove(g_fm.watch_assoc_id);
        g_fm.watch_assoc_id = -1;
    }
    if (g_theme_watch_id >= 0) {
        pozitron_fs_watch_remove(g_theme_watch_id);
        g_theme_watch_id = -1;
    }

    free_all_icons();
    fm_free_glyph_cache();
    if (g_fb) {
        pozitron_free(g_fb);
        g_fb = NULL;
    }

    pozitron_write("Closing Pozitron Explorer...");
    pozitron_close_window(g_fm.window_id);
    pozitron_exit(0);
    return 0;
}