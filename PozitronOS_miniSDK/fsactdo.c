#include "pozitron.h"
#include "pozlib.h"
#include "pozwin.h"
#include "pozbmpimg.h"
#include <stdint.h>
#include <stddef.h>

#define actdo_malloc(sz)     pozitron_malloc(sz)
#define actdo_free(p)        pozitron_free(p)

#define PATH_MAX_LEN          512
#define MAX_FILES             256
#define FRAME_MS              16
#define COPY_CHUNK            4096
#define STARTUP_DELAY_MS      250

#define WIN_W                 460
#define WIN_H                 260

#define DLG_W                 380
#define DLG_H                 150

#define ACTDO_FONT_PX         12
#define ACTDO_GLYPH_CACHE_CAP 512

#define COL_BG                0xF0F0F0
#define COL_BORDER            0x808080
#define COL_TEXT              0x202020
#define COL_TEXT_DIM          0x707070

#define TRASH_DIR_NAME        ".trash"
#define TRASH_FILES_SUB       "files"
#define TRASH_INDEX_NAME      "index.db"

#define OP_GLYPH_PATH         "/PozitronOS/SysFiles/icons/file_folder.bmp"

#define GLOBAL_CONF_DIR       "/PozitronOS/Sys32/confs"
#define GLOBAL_THEME          GLOBAL_CONF_DIR "/colors.conf"

typedef struct {
    uint32_t  cp;
    int32_t   w;
    int32_t   h;
    int32_t   advance;
    uint32_t* px;
    uint8_t   valid;
    uint8_t   has_px;
} actdo_glyph_t;

static actdo_glyph_t g_actdo_glyphs[ACTDO_GLYPH_CACHE_CAP];
static uint32_t      g_actdo_glyph_count = 0;
static int32_t       g_actdo_line_h = 0;
static int32_t       g_actdo_space_w = 0;

static gui_theme_t g_ui_theme;
static int g_theme_watch_id = -1;
static char g_theme_conf_path[256];

static int g_window_id = -1;
static int g_have_window = 0;
static int g_cancel_requested = 0;
static int g_paused = 0;
static int g_hover_cancel = 0;
static int g_pressed_cancel = 0;
static int g_hover_pause = 0;
static int g_pressed_pause = 0;

static int g_total_files = 0;
static int g_done_files = 0;
static int g_failed_files = 0;
static int g_skipped_files = 0;

static uint32_t g_total_bytes = 0;
static uint32_t g_done_bytes = 0;

static uint32_t g_start_ms = 0;
static uint32_t g_elapsed_ms = 0;
static uint32_t g_paused_total_ms = 0;
static uint32_t g_pause_start_ms = 0;

static char g_current_name[256] = {0};
static char g_status_line[256] = {0};
static char g_op_title[64] = {0};

static int g_btn_w = 90;
static int g_btn_h = 24;
static int g_btn_cancel_x = 0, g_btn_cancel_y = 0;
static int g_btn_pause_x = 0,  g_btn_pause_y = 0;

static char g_trash_root[PATH_MAX_LEN];
static char g_trash_files[PATH_MAX_LEN];
static char g_trash_index[PATH_MAX_LEN];

static pozbmp_t* g_op_glyph = NULL;

static uint32_t* g_fb = NULL;
static uint32_t  g_fb_width  = 0;
static uint32_t  g_fb_height = 0;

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

static void subscribe_theme(void) {
    if (g_theme_watch_id >= 0) {
        pozitron_fs_watch_remove(g_theme_watch_id);
        g_theme_watch_id = -1;
    }
    if (g_window_id > 0 && g_theme_conf_path[0]) {
        g_theme_watch_id = pozitron_fs_watch_add(g_theme_conf_path, g_window_id);
    }
}

static void unsubscribe_theme(void) {
    if (g_theme_watch_id >= 0) {
        pozitron_fs_watch_remove(g_theme_watch_id);
        g_theme_watch_id = -1;
    }
}

static int actdo_realloc_fb(uint32_t w, uint32_t h) {
    if (w == 0 || h == 0) return -1;
    if (g_fb && w == g_fb_width && h == g_fb_height) return 0;
    if (w > 0x4000 || h > 0x4000) return -1;

    uint32_t bytes = w * h * sizeof(uint32_t);
    uint32_t* nb = (uint32_t*)actdo_malloc(bytes);
    if (!nb) return -1;

    if (g_fb) actdo_free(g_fb);
    g_fb = nb;
    g_fb_width = w;
    g_fb_height = h;
    return 0;
}

static inline uint32_t* fb_row(int y) { return g_fb + y * g_fb_width; }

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

static int actdo_utf8_decode_one(const char* s, uint32_t* out_cp, int* out_len) {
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

static int actdo_utf8_encode(uint32_t cp, char out[4]) {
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

static inline uint32_t actdo_pixel_coverage(uint32_t s) {
    uint32_t a = (s >> 24) & 0xFF;
    uint32_t r = (s >> 16) & 0xFF;
    uint32_t g = (s >>  8) & 0xFF;
    uint32_t b = (s      ) & 0xFF;
    uint32_t lum = r;
    if (g > lum) lum = g;
    if (b > lum) lum = b;
    return (a > lum) ? a : lum;
}

static actdo_glyph_t* actdo_glyph_lookup(uint32_t cp, int create) {
    for (uint32_t i = 0; i < g_actdo_glyph_count; i++) {
        if (g_actdo_glyphs[i].valid && g_actdo_glyphs[i].cp == cp) return &g_actdo_glyphs[i];
    }
    if (!create || g_actdo_glyph_count >= ACTDO_GLYPH_CACHE_CAP) return NULL;

    char utf8[8];
    int n = actdo_utf8_encode(cp, utf8);
    if (n <= 0) return NULL;
    utf8[n] = '\0';

    font_measure_t m;
    if (pozitron_font_measure(utf8, ACTDO_FONT_PX, &m) != 0 || m.width <= 0 || m.height <= 0) {
        return NULL;
    }

    actdo_glyph_t* g = &g_actdo_glyphs[g_actdo_glyph_count];
    poz_memset(g, 0, sizeof(*g));
    g->cp = cp;
    g->w = m.width;
    g->h = m.height;
    g->advance = m.width;

    uint32_t total = (uint32_t)g->w * (uint32_t)g->h;
    g->px = (uint32_t*)actdo_malloc(total * sizeof(uint32_t));
    if (g->px) {
        for (uint32_t i = 0; i < total; i++) g->px[i] = 0;
        if (pozitron_font_render_rgba(utf8, ACTDO_FONT_PX, 0x00FFFFFFu, 0x00000000u, g->px) == 0) {
            g->has_px = 1;
        } else {
            actdo_free(g->px);
            g->px = NULL;
        }
    }

    g->valid = 1;
    g_actdo_glyph_count++;
    return g;
}

static int32_t actdo_font_line_height(void) {
    if (g_actdo_line_h > 0) return g_actdo_line_h;
    font_measure_t m;
    if (pozitron_font_measure("Ag", ACTDO_FONT_PX, &m) == 0 && m.height > 0) {
        g_actdo_line_h = m.height;
    } else {
        g_actdo_line_h = ACTDO_FONT_PX + 2;
    }
    if (g_actdo_space_w <= 0) {
        actdo_glyph_t* sp = actdo_glyph_lookup(' ', 1);
        g_actdo_space_w = (sp && sp->advance > 0) ? sp->advance : (ACTDO_FONT_PX / 2);
        if (g_actdo_space_w <= 0) g_actdo_space_w = 4;
    }
    return g_actdo_line_h;
}

static int32_t actdo_font_space_width(void) {
    if (g_actdo_space_w > 0) return g_actdo_space_w;
    actdo_font_line_height();
    return g_actdo_space_w > 0 ? g_actdo_space_w : 4;
}

static int actdo_text_width(const char* s, int max_chars) {
    if (!s) return 0;
    int total = 0;
    int pos = 0;
    int cnt = 0;
    while (s[pos] && (max_chars < 0 || cnt < max_chars)) {
        uint32_t cp;
        int n;
        if (actdo_utf8_decode_one(s + pos, &cp, &n) <= 0 || n <= 0) break;
        actdo_glyph_t* g = actdo_glyph_lookup(cp, 1);
        total += (g && g->advance > 0) ? g->advance : actdo_font_space_width();
        pos += n;
        cnt++;
    }
    return total;
}

static void draw_glyph_to_buf(uint32_t* dst_buf, int buf_w, int buf_h,
                              int x, int y, uint32_t cp, uint32_t color) {
    if (!dst_buf || buf_w <= 0 || buf_h <= 0) return;
    actdo_glyph_t* g = actdo_glyph_lookup(cp, 1);
    if (!g || !g->valid || !g->has_px || !g->px) return;

    int lh = actdo_font_line_height();
    int sy_off = (g->h < lh) ? (lh - g->h) : 0;

    uint32_t cr = (color >> 16) & 0xFF;
    uint32_t cg = (color >>  8) & 0xFF;
    uint32_t cb = (color      ) & 0xFF;

    for (int py = 0; py < g->h; py++) {
        int yy = y + sy_off + py;
        if (yy < 0 || yy >= buf_h) continue;
        uint32_t* dst = dst_buf + yy * buf_w;
        const uint32_t* src = g->px + py * g->w;
        for (int px = 0; px < g->w; px++) {
            int xx = x + px;
            if (xx < 0 || xx >= buf_w) continue;
            uint32_t a = actdo_pixel_coverage(src[px]);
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

static void draw_string_to_buf(uint32_t* dst_buf, int buf_w, int buf_h,
                               int x, int y, const char* s, uint32_t color, int max_chars) {
    if (!dst_buf || !s) return;
    int cx = x;
    int pos = 0;
    int cnt = 0;
    while (s[pos] && (max_chars < 0 || cnt < max_chars)) {
        uint32_t cp;
        int n;
        if (actdo_utf8_decode_one(s + pos, &cp, &n) <= 0 || n <= 0) break;
        draw_glyph_to_buf(dst_buf, buf_w, buf_h, cx, y, cp, color);
        actdo_glyph_t* g = actdo_glyph_lookup(cp, 1);
        cx += (g && g->advance > 0) ? g->advance : actdo_font_space_width();
        pos += n;
        cnt++;
    }
}

static void app_draw_string(int x, int y, const char* s, uint32_t color, int max_chars) {
    draw_string_to_buf(g_fb, (int)g_fb_width, (int)g_fb_height, x, y, s, color, max_chars);
}

static void actdo_free_glyph_cache(void) {
    for (uint32_t i = 0; i < g_actdo_glyph_count; i++) {
        if (g_actdo_glyphs[i].px) {
            actdo_free(g_actdo_glyphs[i].px);
            g_actdo_glyphs[i].px = NULL;
        }
        g_actdo_glyphs[i].valid = 0;
        g_actdo_glyphs[i].has_px = 0;
    }
    g_actdo_glyph_count = 0;
}

static const char* basename_of(const char* path) {
    const char* last = path;
    for (const char* p = path; *p; p++) {
        if (*p == '/') last = p + 1;
    }
    return last;
}

static void join_path(char* out, int out_size, const char* dir, const char* name) {
    int pos = 0;
    while (dir[pos] && pos < out_size - 1) { out[pos] = dir[pos]; pos++; }
    if (pos > 0 && out[pos - 1] != '/' && pos < out_size - 1) out[pos++] = '/';
    int i = 0;
    while (name[i] && pos < out_size - 1) out[pos++] = name[i++];
    out[pos] = '\0';
}

static int path_exists(const char* path) {
    vfs_stat_t st;
    return pozitron_vfs_stat(path, &st) == 0;
}

static int is_directory(const char* path) {
    vfs_stat_t st;
    if (pozitron_vfs_stat(path, &st) != 0) return 0;
    return (st.st_mode & FS_DIRECTORY) ? 1 : 0;
}

static void scan_size(const char* path, int* files, uint32_t* bytes) {
    if (!path_exists(path)) return;

    if (!is_directory(path)) {
        vfs_stat_t st;
        if (pozitron_vfs_stat(path, &st) == 0) {
            if (files) (*files)++;
            if (bytes) *bytes += st.st_size;
        }
        return;
    }

    int fd = pozitron_vfs_open(path, O_RDONLY | O_DIRECTORY);
    if (fd < 0) return;

    pozitron_dirent_t de;
    while (pozitron_vfs_readdir(fd, &de) > 0) {
        if (poz_strcmp(de.d_name, ".") == 0 || poz_strcmp(de.d_name, "..") == 0) continue;
        char child[PATH_MAX_LEN];
        join_path(child, sizeof(child), path, de.d_name);
        scan_size(child, files, bytes);
    }
    pozitron_vfs_close(fd);
}

static int do_remove_recursive(const char* path);

static void draw_op_glyph(int x, int y) {
    if (!g_op_glyph) return;
    pozbmp_draw(g_op_glyph, g_fb, (int)g_fb_width, (int)g_fb_height, x, y, 32);
}

static uint32_t now_ms(void) {
    return pozitron_get_ticks() * 10;
}

static void actdo_pause_begin(void) {
    if (g_paused) return;
    g_paused = 1;
    g_pause_start_ms = now_ms();
    if (g_pause_start_ms == 0) g_pause_start_ms = 1;
}

static void actdo_pause_end(void) {
    if (!g_paused) return;
    g_paused = 0;
    uint32_t now = now_ms();
    if (g_pause_start_ms && now > g_pause_start_ms) {
        g_paused_total_ms += now - g_pause_start_ms;
    }
    g_pause_start_ms = 0;
}

static void actdo_draw(void) {
    if (!g_have_window || !g_fb) return;

    int W = (int)g_fb_width;
    int H = (int)g_fb_height;
    int lh = actdo_font_line_height();

    app_draw_rect(0, 0, W, H, COL_BG);
    app_draw_rect_outline(0, 0, W, H, COL_BORDER);

    draw_op_glyph(12, 14);

    int tx = 70;

    app_draw_string(tx, 14, g_op_title[0] ? g_op_title : "File operation", COL_TEXT, 40);

    int bar_x = tx;
    int bar_y = 48;
    int bar_w = W - tx - 12;
    int bar_h = 18;
    app_draw_rect(bar_x, bar_y, bar_w, bar_h, g_ui_theme.progressbar_bg);
    app_draw_rect_outline(bar_x, bar_y, bar_w, bar_h, COL_BORDER);

    int pct = 0;
    if (g_total_bytes > 0) {
        long long p = (long long)100 * g_done_bytes / g_total_bytes;
        if (p > 100) p = 100;
        pct = (int)p;
    } else if (g_total_files > 0) {
        long long p = (long long)100 * g_done_files / g_total_files;
        if (p > 100) p = 100;
        pct = (int)p;
    }
    int fill = bar_w * pct / 100;
    if (fill > 0) {
        app_draw_rect(bar_x + 1, bar_y + 1, fill - 1, bar_h - 2,
                      g_ui_theme.progressbar_fill);
        if (bar_h >= 6 && fill - 1 >= 1) {
            app_draw_rect(bar_x + 1, bar_y + 1, fill - 1, 1,
                          g_ui_theme.progressbar_fill_highlight);
            app_draw_rect(bar_x + 1, bar_y + bar_h - 2, fill - 1, 1,
                          g_ui_theme.progressbar_fill_shadow);
        }
    }

    {
        char line[16];
        pozitron_itoa(pct, line, 10);
        int k = (int)poz_strlen(line);
        line[k++] = '%'; line[k] = '\0';
        int tw = actdo_text_width(line, -1);
        app_draw_string(bar_x + (bar_w - tw) / 2, bar_y + (bar_h - lh) / 2, line, COL_TEXT, -1);
    }

    app_draw_string(tx, 76, "Current:", COL_TEXT_DIM, -1);
    app_draw_string(tx + actdo_text_width("Current:", -1) + 8, 76,
                    g_current_name[0] ? g_current_name : "(none)", COL_TEXT, 42);

    {
        char line[128];
        char nbuf[16];
        poz_strcpy(line, "Files: ");
        pozitron_itoa(g_done_files, nbuf, 10); poz_strcat(line, nbuf);
        poz_strcat(line, " / ");
        pozitron_itoa(g_total_files, nbuf, 10); poz_strcat(line, nbuf);
        poz_strcat(line, "   Skipped: ");
        pozitron_itoa(g_skipped_files, nbuf, 10); poz_strcat(line, nbuf);
        poz_strcat(line, "   Failed: ");
        pozitron_itoa(g_failed_files, nbuf, 10); poz_strcat(line, nbuf);
        app_draw_string(tx, 96, line, COL_TEXT, 60);
    }

    {
        char line[128];
        char nbuf[24];
        poz_strcpy(line, "Size: ");

        if (g_total_bytes >= 1024u * 1024u) {
            pozitron_itoa((int)(g_done_bytes / (1024u * 1024u)), nbuf, 10);
            poz_strcat(line, nbuf);
            poz_strcat(line, " / ");
            pozitron_itoa((int)(g_total_bytes / (1024u * 1024u)), nbuf, 10);
            poz_strcat(line, nbuf);
            poz_strcat(line, " MB");
        } else {
            pozitron_itoa((int)(g_done_bytes / 1024u), nbuf, 10);
            poz_strcat(line, nbuf);
            poz_strcat(line, " / ");
            pozitron_itoa((int)(g_total_bytes / 1024u), nbuf, 10);
            poz_strcat(line, nbuf);
            poz_strcat(line, " KB");
        }

        poz_strcat(line, "   Elapsed: ");
        {
            uint32_t sec = g_elapsed_ms / 1000;
            pozitron_itoa((int)sec, nbuf, 10);
            poz_strcat(line, nbuf);
            poz_strcat(line, "s");
        }

        if (g_total_bytes > 0 && g_done_bytes > 0 && g_elapsed_ms > 500) {
            uint32_t elapsed_sec = g_elapsed_ms / 1000;
            if (elapsed_sec == 0) elapsed_sec = 1;
            uint32_t speed = g_done_bytes / elapsed_sec;
            uint32_t remaining = (g_done_bytes < g_total_bytes)
                                 ? (g_total_bytes - g_done_bytes) : 0;
            uint32_t eta_sec = 0;
            if (speed > 0) eta_sec = remaining / speed;

            poz_strcat(line, "   ETA: ");
            pozitron_itoa((int)eta_sec, nbuf, 10);
            poz_strcat(line, nbuf);
            poz_strcat(line, "s");
        }

        app_draw_string(tx, 116, line, COL_TEXT, 60);
    }

    if (g_status_line[0]) {
        app_draw_string(tx, 136, g_status_line, COL_TEXT, 56);
    }

    g_btn_w = 90;
    g_btn_h = 24;
    g_btn_cancel_x = W - 12 - g_btn_w;
    g_btn_cancel_y = H - 12 - g_btn_h;
    g_btn_pause_x = g_btn_cancel_x - 8 - g_btn_w;
    g_btn_pause_y = g_btn_cancel_y;

    uint32_t pcol = g_ui_theme.window_button;
    if (g_pressed_pause) pcol = g_ui_theme.window_button_pressed;
    else if (g_hover_pause) pcol = g_ui_theme.window_button_hover;

    app_draw_rect(g_btn_pause_x, g_btn_pause_y, g_btn_w, g_btn_h, pcol);
    app_draw_rect_outline(g_btn_pause_x, g_btn_pause_y, g_btn_w, g_btn_h, COL_BORDER);

    const char* plbl = g_paused ? "Resume" : "Pause";
    int plw = actdo_text_width(plbl, -1);
    app_draw_string(g_btn_pause_x + (g_btn_w - plw) / 2,
                    g_btn_pause_y + (g_btn_h - lh) / 2, plbl, COL_TEXT, -1);

    uint32_t ccol = g_ui_theme.window_button;
    if (g_pressed_cancel) ccol = g_ui_theme.window_button_pressed;
    else if (g_hover_cancel) ccol = g_ui_theme.window_button_hover;

    app_draw_rect(g_btn_cancel_x, g_btn_cancel_y, g_btn_w, g_btn_h, ccol);
    app_draw_rect_outline(g_btn_cancel_x, g_btn_cancel_y, g_btn_w, g_btn_h, COL_BORDER);

    const char* clbl = "Cancel";
    int clw = actdo_text_width(clbl, -1);
    app_draw_string(g_btn_cancel_x + (g_btn_w - clw) / 2,
                    g_btn_cancel_y + (g_btn_h - lh) / 2, clbl, COL_TEXT, -1);

    pozitron_blit(g_window_id, 0, 0, W, H, g_fb);
    pozitron_flush_window(g_window_id);
}

static int hit_btn(int mx, int my, int bx, int by, int bw, int bh) {
    return (mx >= bx && mx < bx + bw && my >= by && my < by + bh);
}

static void actdo_poll_window(void) {
    if (!g_have_window) return;

    window_info_t wi;
    if (pozitron_get_window_info(g_window_id, &wi) != 0) {
        g_have_window = 0;
        return;
    }

    input_event_t ie;
    while (pozitron_poll_input(g_window_id, &ie)) {
        if (ie.type == POZ_EVENT_FS_CHANGE) {
            if (g_theme_watch_id >= 0 && (int)ie.fs.watch_id == g_theme_watch_id) {
                load_theme();
                actdo_draw();
            }
            continue;
        }
        if (ie.type == POZ_EVENT_MOUSE_MOVE) {
            int hov_c = hit_btn(ie.mouse.x, ie.mouse.y,
                                g_btn_cancel_x, g_btn_cancel_y, g_btn_w, g_btn_h);
            int hov_p = hit_btn(ie.mouse.x, ie.mouse.y,
                                g_btn_pause_x, g_btn_pause_y, g_btn_w, g_btn_h);
            int changed = 0;
            if (hov_c != g_hover_cancel) { g_hover_cancel = hov_c; changed = 1; }
            if (hov_p != g_hover_pause)  { g_hover_pause = hov_p;   changed = 1; }
            if (changed) actdo_draw();
        } else if (ie.type == POZ_EVENT_MOUSE_BUTTON) {
            int inside_c = hit_btn(ie.mouse.x, ie.mouse.y,
                                   g_btn_cancel_x, g_btn_cancel_y, g_btn_w, g_btn_h);
            int inside_p = hit_btn(ie.mouse.x, ie.mouse.y,
                                   g_btn_pause_x, g_btn_pause_y, g_btn_w, g_btn_h);
            if (pozitron_left_button(ie.mouse.buttons)) {
                if (inside_c) { g_pressed_cancel = 1; actdo_draw(); }
                if (inside_p) { g_pressed_pause = 1;  actdo_draw(); }
            } else {
                if (g_pressed_cancel && inside_c) {
                    g_cancel_requested = 1;
                    if (g_paused) {
                        g_paused = 0;
                        g_pause_start_ms = 0;
                    }
                }
                if (g_pressed_pause && inside_p) {
                    if (g_paused) actdo_pause_end();
                    else          actdo_pause_begin();
                }
                g_pressed_cancel = 0;
                g_pressed_pause = 0;
                actdo_draw();
            }
        } else if (ie.type == POZ_EVENT_KEY_DOWN) {
            if (ie.key.scancode == POZ_KEY_ESC) {
                g_cancel_requested = 1;
                if (g_paused) {
                    g_paused = 0;
                    g_pause_start_ms = 0;
                }
            } else if (ie.key.scancode == POZ_KEY_SPACE) {
                if (g_paused) actdo_pause_end();
                else          actdo_pause_begin();
                actdo_draw();
            }
        }
    }
}

static void actdo_set_current(const char* name) {
    poz_strncpy(g_current_name, name, sizeof(g_current_name) - 1);
    g_current_name[sizeof(g_current_name) - 1] = '\0';
}

static void actdo_tick(void) {
    uint32_t now = now_ms();
    uint32_t ref = (g_paused && g_pause_start_ms) ? g_pause_start_ms : now;
    if (ref >= g_start_ms) {
        uint32_t raw = ref - g_start_ms;
        if (raw >= g_paused_total_ms) g_elapsed_ms = raw - g_paused_total_ms;
        else                          g_elapsed_ms = 0;
    } else {
        g_elapsed_ms = 0;
    }
    if (!g_have_window) return;
    actdo_poll_window();
    actdo_draw();
}

static void actdo_wait_if_paused(void) {
    while (g_paused && !g_cancel_requested) {
        actdo_poll_window();
        actdo_draw();
        pozitron_msleep(FRAME_MS);
    }
}

static int do_remove_recursive(const char* path) {
    if (!path_exists(path)) return 0;

    if (!is_directory(path)) {
        return pozitron_vfs_unlink(path) == 0 ? 0 : -1;
    }

    int fd = pozitron_vfs_open(path, O_RDONLY | O_DIRECTORY);
    if (fd < 0) return -1;

    int rc = 0;
    pozitron_dirent_t de;
    while (pozitron_vfs_readdir(fd, &de) > 0) {
        if (poz_strcmp(de.d_name, ".") == 0 || poz_strcmp(de.d_name, "..") == 0) continue;

        char child[PATH_MAX_LEN];
        join_path(child, sizeof(child), path, de.d_name);

        if (de.d_type == FS_DIRECTORY || de.d_type == 2) {
            if (do_remove_recursive(child) != 0) { rc = -1; break; }
        } else {
            if (pozitron_vfs_unlink(child) != 0) { rc = -1; break; }
        }
    }
    pozitron_vfs_close(fd);

    if (rc == 0) {
        if (pozitron_vfs_rmdir(path) != 0) rc = -1;
    }
    return rc;
}

static int do_copy_file(const char* src, const char* dst, int replace) {
    if (g_cancel_requested) return -2;

    if (path_exists(dst)) {
        if (!replace) {
            g_skipped_files++;
            return 1;
        }
        pozitron_vfs_unlink(dst);
    }

    actdo_set_current(basename_of(src));
    actdo_tick();

    int fd_src = pozitron_vfs_open(src, O_RDONLY);
    if (fd_src < 0) return -1;

    int fd_dst = pozitron_vfs_open(dst, O_WRONLY | O_CREAT | O_TRUNC);
    if (fd_dst < 0) {
        pozitron_vfs_close(fd_src);
        return -1;
    }

    uint8_t* buf = (uint8_t*)actdo_malloc(COPY_CHUNK);
    if (!buf) {
        pozitron_vfs_close(fd_src);
        pozitron_vfs_close(fd_dst);
        pozitron_vfs_unlink(dst);
        return -1;
    }

    int rc = 0;
    while (!g_cancel_requested) {
        actdo_wait_if_paused();
        if (g_cancel_requested) break;

        int n = pozitron_vfs_read(fd_src, buf, COPY_CHUNK);
        if (n < 0) { rc = -1; break; }
        if (n == 0) break;

        int written = 0;
        while (written < n) {
            int w = pozitron_vfs_write(fd_dst, buf + written, n - written);
            if (w <= 0) { rc = -1; break; }
            written += w;
        }
        if (rc != 0) break;

        g_done_bytes += (uint32_t)n;
        actdo_tick();
    }

    if (g_cancel_requested) rc = -2;

    actdo_free(buf);
    pozitron_vfs_close(fd_src);
    pozitron_vfs_close(fd_dst);

    if (rc == -2 || rc == -1) {
        pozitron_vfs_unlink(dst);
    }

    return rc;
}

static int do_copy_dir(const char* src, const char* dst, int replace) {
    if (g_cancel_requested) return -2;

    int created = 0;
    if (!path_exists(dst)) {
        if (pozitron_vfs_mkdir(dst, 0755) != 0) {
            return -1;
        }
        created = 1;
    }

    int fd = pozitron_vfs_open(src, O_RDONLY | O_DIRECTORY);
    if (fd < 0) {
        if (created) pozitron_vfs_rmdir(dst);
        return -1;
    }

    int rc = 0;
    pozitron_dirent_t de;
    while (!g_cancel_requested && pozitron_vfs_readdir(fd, &de) > 0) {
        if (poz_strcmp(de.d_name, ".") == 0 || poz_strcmp(de.d_name, "..") == 0) continue;

        actdo_wait_if_paused();
        if (g_cancel_requested) { rc = -2; break; }

        char src_child[PATH_MAX_LEN];
        char dst_child[PATH_MAX_LEN];
        join_path(src_child, sizeof(src_child), src, de.d_name);
        join_path(dst_child, sizeof(dst_child), dst, de.d_name);

        if (de.d_type == FS_DIRECTORY || de.d_type == 2) {
            int r = do_copy_dir(src_child, dst_child, replace);
            if (r < 0) { rc = r; break; }
        } else {
            int r = do_copy_file(src_child, dst_child, replace);
            if (r == -2) { rc = -2; break; }
            if (r < 0) { rc = -1; break; }
        }
        actdo_tick();
    }

    pozitron_vfs_close(fd);

    if ((rc == -2 || rc == -1) && created) {
        do_remove_recursive(dst);
    }
    return rc;
}

static int do_move_item(const char* src, const char* dst) {
    if (g_cancel_requested) return -2;

    if (pozitron_vfs_rename(src, dst) == 0) {
        g_done_files++;
        actdo_tick();
        return 0;
    }

    int src_is_dir = is_directory(src);
    int r;
    if (src_is_dir) {
        r = do_copy_dir(src, dst, 0);
        if (r == 0) {
            if (do_remove_recursive(src) != 0) r = -1;
        }
    } else {
        r = do_copy_file(src, dst, 0);
        if (r == 0) {
            if (pozitron_vfs_unlink(src) != 0) r = -1;
        }
    }
    return r;
}

typedef struct {
    uint32_t op;
    int      count;
    char     paths[MAX_FILES][PATH_MAX_LEN];
} parsed_op_t;

static int parse_opbuf(parsed_op_t* po) {
    if (!po) return -1;

    int total = pozitron_fs_opbuf_count();
    if (total <= 0) return -1;

    char* blob = (char*)actdo_malloc(POZ_FS_OPBUF_MAX_BLOB);
    if (!blob) return -1;

    uint32_t op = 0;
    uint32_t cnt = 0;
    int n = pozitron_fs_opbuf_last(&op, blob, POZ_FS_OPBUF_MAX_BLOB, &cnt);
    if (n <= 0) {
        actdo_free(blob);
        return -1;
    }

    po->op = op;
    po->count = 0;

    int pos = 0;
    while (pos < n && po->count < MAX_FILES) {
        int len = (int)poz_strlen(blob + pos);
        if (len <= 0) break;
        if (len >= PATH_MAX_LEN) len = PATH_MAX_LEN - 1;
        poz_strncpy(po->paths[po->count], blob + pos, PATH_MAX_LEN - 1);
        po->paths[po->count][PATH_MAX_LEN - 1] = '\0';
        po->count++;
        pos += (int)poz_strlen(blob + pos) + 1;
    }

    actdo_free(blob);
    return 0;
}

static int trash_build_paths(void) {
    char username[64];
    if (pozitron_get_username(username, sizeof(username)) <= 0) {
        poz_strcpy(username, "Default");
    }

    poz_strcpy(g_trash_root, "/users/");
    poz_strcat(g_trash_root, username);
    poz_strcat(g_trash_root, "/" TRASH_DIR_NAME);

    poz_strcpy(g_trash_files, g_trash_root);
    poz_strcat(g_trash_files, "/" TRASH_FILES_SUB);

    poz_strcpy(g_trash_index, g_trash_root);
    poz_strcat(g_trash_index, "/" TRASH_INDEX_NAME);

    return 0;
}

static int trash_ensure_layout(void) {
    if (!path_exists(g_trash_root)) {
        if (pozitron_vfs_mkdir(g_trash_root, 0755) != 0) return -1;
    }
    if (!path_exists(g_trash_files)) {
        if (pozitron_vfs_mkdir(g_trash_files, 0755) != 0) return -1;
    }
    return 0;
}

static int trash_name_exists_in_index(const char* name) {
    int fd = pozitron_vfs_open(g_trash_index, O_RDONLY);
    if (fd < 0) return 0;

    char buf[4096];
    int n = pozitron_vfs_read(fd, buf, sizeof(buf) - 1);
    pozitron_vfs_close(fd);
    if (n <= 0) return 0;
    buf[n] = '\0';

    int name_len = (int)poz_strlen(name);
    char* p = buf;
    while (*p) {
        char* line_end = p;
        while (*line_end && *line_end != '\n') line_end++;
        if ((line_end - p) >= name_len && poz_strncmp(p, name, name_len) == 0) {
            if (p[name_len] == '\t') return 1;
        }
        if (*line_end == '\0') break;
        p = line_end + 1;
    }
    return 0;
}

static void trash_make_unique_name(const char* base, char* out, int out_size) {
    char candidate[PATH_MAX_LEN];
    poz_strncpy(candidate, base, sizeof(candidate) - 1);
    candidate[sizeof(candidate) - 1] = '\0';

    int attempt = 1;
    while (attempt < 1000) {
        char full[PATH_MAX_LEN];
        join_path(full, sizeof(full), g_trash_files, candidate);
        int fs_exists = path_exists(full);
        int idx_exists = trash_name_exists_in_index(candidate);
        if (!fs_exists && !idx_exists) {
            poz_strncpy(out, candidate, out_size - 1);
            out[out_size - 1] = '\0';
            return;
        }

        poz_strncpy(candidate, base, sizeof(candidate) - 1);
        candidate[sizeof(candidate) - 1] = '\0';
        poz_strcat(candidate, ".");
        char num[16];
        pozitron_itoa(attempt, num, 10);
        poz_strcat(candidate, num);
        attempt++;
    }
    poz_strncpy(out, base, out_size - 1);
    out[out_size - 1] = '\0';
}

static int trash_index_append(const char* trash_name, const char* orig_path) {
    int fd = pozitron_vfs_open(g_trash_index, O_WRONLY | O_CREAT | O_APPEND);
    if (fd < 0) {
        fd = pozitron_vfs_open(g_trash_index, O_WRONLY | O_CREAT | O_TRUNC);
        if (fd < 0) return -1;
    }

    char line[PATH_MAX_LEN * 2 + 32];
    int pos = 0;

    int nl = (int)poz_strlen(trash_name);
    for (int i = 0; i < nl && pos < (int)sizeof(line) - 2; i++) line[pos++] = trash_name[i];
    line[pos++] = '\t';

    int pl = (int)poz_strlen(orig_path);
    for (int i = 0; i < pl && pos < (int)sizeof(line) - 32; i++) line[pos++] = orig_path[i];
    line[pos++] = '\t';

    uint32_t ts = pozitron_get_ticks() * 10 / 1000;
    char num[16];
    pozitron_itoa((int)ts, num, 10);
    int numl = (int)poz_strlen(num);
    for (int i = 0; i < numl && pos < (int)sizeof(line) - 2; i++) line[pos++] = num[i];
    line[pos++] = '\n';

    pozitron_vfs_write(fd, line, (uint32_t)pos);
    pozitron_vfs_close(fd);
    return 0;
}

static int trash_move_one(const char* src, int is_dir) {
    if (g_cancel_requested) return -2;
    if (!path_exists(src)) return -1;

    char base[256];
    poz_strncpy(base, basename_of(src), sizeof(base) - 1);
    base[sizeof(base) - 1] = '\0';
    if (base[0] == '\0') {
        poz_strcpy(base, "unnamed");
    }

    char trash_name[PATH_MAX_LEN];
    trash_make_unique_name(base, trash_name, sizeof(trash_name));

    char dst[PATH_MAX_LEN];
    join_path(dst, sizeof(dst), g_trash_files, trash_name);

    actdo_set_current(base);
    actdo_tick();

    int r;
    if (is_dir) {
        r = do_copy_dir(src, dst, 0);
        if (r == 0) {
            if (do_remove_recursive(src) != 0) r = -1;
        }
    } else {
        r = do_copy_file(src, dst, 0);
        if (r == 0) {
            if (pozitron_vfs_unlink(src) != 0) r = -1;
        }
    }

    if (r == 0) {
        trash_index_append(trash_name, src);
    } else if (r == -1) {
        if (path_exists(dst)) {
            if (is_dir) do_remove_recursive(dst);
            else        pozitron_vfs_unlink(dst);
        }
    } else if (r == -2) {
        if (path_exists(dst)) {
            if (is_dir) do_remove_recursive(dst);
            else        pozitron_vfs_unlink(dst);
        }
    }

    return r;
}

static int do_trash_item(const char* src) {
    if (g_cancel_requested) return -2;
    if (!path_exists(src)) return -1;

    int is_dir = is_directory(src);
    return trash_move_one(src, is_dir);
}

static int trash_wipe_contents(void) {
    if (!path_exists(g_trash_files)) return 0;

    int fd = pozitron_vfs_open(g_trash_files, O_RDONLY | O_DIRECTORY);
    if (fd < 0) return -1;

    int rc = 0;
    pozitron_dirent_t de;
    while (!g_cancel_requested && pozitron_vfs_readdir(fd, &de) > 0) {
        if (poz_strcmp(de.d_name, ".") == 0 || poz_strcmp(de.d_name, "..") == 0) continue;

        actdo_wait_if_paused();
        if (g_cancel_requested) { rc = -2; break; }

        char child[PATH_MAX_LEN];
        join_path(child, sizeof(child), g_trash_files, de.d_name);

        actdo_set_current(de.d_name);
        actdo_tick();

        int r;
        if (de.d_type == FS_DIRECTORY || de.d_type == 2) {
            r = do_remove_recursive(child);
        } else {
            r = (pozitron_vfs_unlink(child) == 0) ? 0 : -1;
        }
        if (r < 0) { rc = r; break; }

        g_done_files++;
        actdo_tick();
    }
    pozitron_vfs_close(fd);
    return rc;
}

static int trash_index_clear(void) {
    int fd = pozitron_vfs_open(g_trash_index, O_WRONLY | O_CREAT | O_TRUNC);
    if (fd < 0) return -1;
    pozitron_vfs_close(fd);
    return 0;
}

static int trash_purge_all(void) {
    int rc = trash_wipe_contents();
    if (rc == 0 || rc == -2) {
        if (trash_index_clear() != 0 && rc == 0) rc = -1;
    }
    return rc;
}

static int trash_index_find(const char* trash_name, char* out_orig, int out_size) {
    int fd = pozitron_vfs_open(g_trash_index, O_RDONLY);
    if (fd < 0) return 0;

    char buf[8192];
    int n = pozitron_vfs_read(fd, buf, sizeof(buf) - 1);
    pozitron_vfs_close(fd);
    if (n <= 0) return 0;
    buf[n] = '\0';

    int name_len = (int)poz_strlen(trash_name);
    char* p = buf;
    while (*p) {
        char* line_end = p;
        while (*line_end && *line_end != '\n') line_end++;
        int line_len = (int)(line_end - p);
        if (line_len > name_len && poz_strncmp(p, trash_name, name_len) == 0 && p[name_len] == '\t') {
            char* orig = p + name_len + 1;
            char* orig_end = orig;
            while (orig_end < line_end && *orig_end != '\t') orig_end++;
            int orig_len = (int)(orig_end - orig);
            if (orig_len > 0 && orig_len < out_size) {
                for (int i = 0; i < orig_len; i++) out_orig[i] = orig[i];
                out_orig[orig_len] = '\0';
                return 1;
            }
            return 0;
        }
        if (*line_end == '\0') break;
        p = line_end + 1;
    }
    return 0;
}

static int restore_one(const char* trash_name) {
    if (!trash_name || !trash_name[0]) return -1;

    char orig[PATH_MAX_LEN];
    if (!trash_index_find(trash_name, orig, sizeof(orig))) return -1;

    char src[PATH_MAX_LEN];
    join_path(src, sizeof(src), g_trash_files, trash_name);
    if (!path_exists(src)) return -1;

    char parent[PATH_MAX_LEN];
    int slash = -1;
    for (int i = (int)poz_strlen(orig) - 1; i >= 0; i--) {
        if (orig[i] == '/') { slash = i; break; }
    }
    if (slash <= 0) return -1;
    for (int i = 0; i < slash && i < (int)sizeof(parent) - 1; i++) parent[i] = orig[i];
    parent[slash] = '\0';

    if (!path_exists(parent)) return -1;

    char target[PATH_MAX_LEN];
    if (path_exists(orig)) {
        char base[256];
        poz_strncpy(base, basename_of(orig), sizeof(base) - 1);
        base[sizeof(base) - 1] = '\0';
        char candidate[PATH_MAX_LEN];
        for (int attempt = 1; attempt < 1000; attempt++) {
            poz_strncpy(candidate, base, sizeof(candidate) - 1);
            candidate[sizeof(candidate) - 1] = '\0';
            poz_strcat(candidate, ".");
            char num[16];
            pozitron_itoa(attempt, num, 10);
            poz_strcat(candidate, num);
            join_path(target, sizeof(target), parent, candidate);
            if (!path_exists(target)) break;
        }
    } else {
        poz_strncpy(target, orig, sizeof(target) - 1);
        target[sizeof(target) - 1] = '\0';
    }

    actdo_set_current(trash_name);
    actdo_tick();

    if (pozitron_vfs_rename(src, target) == 0) {
        return 0;
    }

    int src_is_dir = is_directory(src);
    int r;
    if (src_is_dir) {
        r = do_copy_dir(src, target, 0);
        if (r == 0) {
            if (do_remove_recursive(src) != 0) r = -1;
        }
    } else {
        r = do_copy_file(src, target, 0);
        if (r == 0) {
            if (pozitron_vfs_unlink(src) != 0) r = -1;
        }
    }
    return r;
}

static void trash_stage_init(const char* title, const char* status) {
    g_op_title[0] = '\0';
    g_status_line[0] = '\0';
    if (title)  poz_strncpy(g_op_title, title, sizeof(g_op_title) - 1);
    if (status) poz_strncpy(g_status_line, status, sizeof(g_status_line) - 1);
    g_op_title[sizeof(g_op_title) - 1] = '\0';
    g_status_line[sizeof(g_status_line) - 1] = '\0';
}

static int show_replace_dialog(int parent_window_id, int conflict_count) {
    pozwin_t w;
    int r = pozwin_create(&w, "Replace files",
                          parent_window_id, 220, 220, DLG_W, DLG_H);
    if (r != 0) return 1;

    int btn_w = 90;
    int btn_h = 24;
    int ok_x  = (int)w.client_width / 2 - btn_w - 8;
    int can_x = (int)w.client_width / 2 + 8;
    int by    = (int)w.client_height - btn_h - 12;

    int hover = -1;
    int pressed = -1;
    int result = 1;

    char line1[128];
    poz_strcpy(line1, "Replace ");
    char nbuf[16];
    pozitron_itoa(conflict_count, nbuf, 10);
    poz_strcat(line1, nbuf);
    poz_strcat(line1, " existing file(s)?");

    char line2[128];
    poz_strcpy(line2, "OK = replace, Cancel = skip");

    int first = 1;

    for (;;) {
        int need = 0;

        window_info_t wi;
        if (pozitron_get_window_info(w.window_id, &wi) != 0) {
            result = 1;
            goto done;
        }

        input_event_t ie;
        while (pozitron_poll_input(w.window_id, &ie)) {
            if (ie.type == POZ_EVENT_MOUSE_MOVE) {
                int hb = -1;
                if (ie.mouse.x >= ok_x && ie.mouse.x < ok_x + btn_w &&
                    ie.mouse.y >= by && ie.mouse.y < by + btn_h) hb = 0;
                else if (ie.mouse.x >= can_x && ie.mouse.x < can_x + btn_w &&
                         ie.mouse.y >= by && ie.mouse.y < by + btn_h) hb = 1;
                if (hb != hover) { hover = hb; need = 1; }
            } else if (ie.type == POZ_EVENT_MOUSE_BUTTON) {
                if (pozwin_left(ie.mouse.buttons)) {
                    if (hover >= 0) { pressed = hover; need = 1; }
                } else {
                    if (pressed >= 0) {
                        if (pressed == 0) { result = 0; goto done; }
                        if (pressed == 1) { result = 1; goto done; }
                    }
                    pressed = -1;
                    need = 1;
                }
            } else if (ie.type == POZ_EVENT_KEY_DOWN) {
                if (ie.key.scancode == POZ_KEY_ENTER) { result = 0; goto done; }
                if (ie.key.scancode == POZ_KEY_ESC)   { result = 1; goto done; }
            }
        }

        if (need || first) {
            int bw = (int)w.client_width;
            int bh = (int)w.client_height;
            int lh = actdo_font_line_height();
            poz_fb_t* fb = &w.fb;

            poz_draw_rect(fb, 0, 0, bw, bh, COL_BG);
            poz_draw_rect_outline(fb, 0, 0, bw, bh, COL_BORDER);

            draw_string_to_buf(fb->pixels, bw, bh, 12, 24, line1, COL_TEXT, -1);
            draw_string_to_buf(fb->pixels, bw, bh, 12, 48, line2, COL_TEXT_DIM, -1);

            uint32_t ok_c  = g_ui_theme.window_button;
            uint32_t can_c = g_ui_theme.window_button;
            if (hover == 0) ok_c  = pressed == 0 ? g_ui_theme.window_button_pressed : g_ui_theme.window_button_hover;
            if (hover == 1) can_c = pressed == 1 ? g_ui_theme.window_button_pressed : g_ui_theme.window_button_hover;

            poz_draw_rect(fb, ok_x, by, btn_w, btn_h, ok_c);
            poz_draw_rect_outline(fb, ok_x, by, btn_w, btn_h, COL_BORDER);
            {
                int ok_w = actdo_text_width("OK", -1);
                draw_string_to_buf(fb->pixels, bw, bh,
                                   ok_x + (btn_w - ok_w) / 2, by + (btn_h - lh) / 2,
                                   "OK", COL_TEXT, -1);
            }

            poz_draw_rect(fb, can_x, by, btn_w, btn_h, can_c);
            poz_draw_rect_outline(fb, can_x, by, btn_w, btn_h, COL_BORDER);
            {
                int can_w = actdo_text_width("Cancel", -1);
                draw_string_to_buf(fb->pixels, bw, bh,
                                   can_x + (btn_w - can_w) / 2, by + (btn_h - lh) / 2,
                                   "Cancel", COL_TEXT, -1);
            }

            pozwin_blit(&w);
            first = 0;
        }

        pozitron_msleep(FRAME_MS);
    }

done:
    if (w.window_id > 0) {
        window_info_t wi;
        if (pozitron_get_window_info(w.window_id, &wi) == 0) {
            pozitron_dialog_close(w.window_id, &result, sizeof(int));
        }
        w.window_id = -1;
    }
    poz_fb_free(&w.fb);
    return result;
}

int main(int argc, char** argv) {
    if (argc < 2 || !argv[1] || !argv[1][0]) {
        pozitron_write("[FSACTDO] Usage: fsactdo <dest_dir>\n");
        return 1;
    }

    const char* dest_dir = argv[1];

    parsed_op_t po;
    if (parse_opbuf(&po) != 0 || po.count == 0) {
        pozitron_write("[FSACTDO] nothing to do\n");
        return 1;
    }

    int is_trash_op   = (po.op == POZ_FS_OP_TRASH);
    int is_purge_op   = (po.op == POZ_FS_OP_PURGE);
    int is_restore_op = (po.op == POZ_FS_OP_RESTORE);

    if (!is_trash_op && !is_purge_op && !is_restore_op) {
        vfs_stat_t st;
        if (pozitron_vfs_stat(dest_dir, &st) != 0 ||
            !(st.st_mode & FS_DIRECTORY)) {
            pozitron_write("[FSACTDO] dest is not a directory\n");
            return 1;
        }
    }

    trash_build_paths();

    {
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

        vfs_stat_t st;
        if (pozitron_vfs_stat(g_theme_conf_path, &st) != 0) {
            poz_strcpy(g_theme_conf_path, GLOBAL_THEME);
        }
    }

    if (is_trash_op || is_purge_op || is_restore_op) {
        if (trash_ensure_layout() != 0) {
            pozitron_show_notif(POZ_NOTIF_ERROR, "File operation",
                                "Cannot create trash directory");
            actdo_free_glyph_cache();
            return 1;
        }
    }

    int existing = 0;
    for (int i = 0; i < po.count; i++) {
        if (path_exists(po.paths[i])) existing++;
    }

    if (is_purge_op) {
        if (po.count == 0) {
            if (!path_exists(g_trash_files)) {
                pozitron_show_notif(POZ_NOTIF_INFO, "Trash", "Trash is already empty");
                actdo_free_glyph_cache();
                return 0;
            }
        }
    } else if (!is_restore_op) {
        if (existing == 0) {
            pozitron_show_notif(POZ_NOTIF_WARNING, "File operation",
                                "Source files no longer exist");
            actdo_free_glyph_cache();
            return 1;
        }
    }

    int conflict_count = 0;
    if (!is_trash_op && !is_purge_op && !is_restore_op) {
        for (int i = 0; i < po.count; i++) {
            if (!path_exists(po.paths[i])) continue;
            const char* name = basename_of(po.paths[i]);
            if (!name || !name[0]) continue;
            char dst[PATH_MAX_LEN];
            join_path(dst, sizeof(dst), dest_dir, name);
            if (path_exists(dst)) conflict_count++;
        }
    }

    win_params_t wp;
    if (is_trash_op)        wp.title = "Moving to trash";
    else if (is_purge_op)   wp.title = "Emptying trash";
    else if (is_restore_op) wp.title = "Restoring";
    else if (po.op == POZ_FS_OP_MOVE) wp.title = "Moving";
    else                    wp.title = "Copying";

    wp.x = 200;
    wp.y = 200;
    wp.width = WIN_W;
    wp.height = WIN_H;
    wp.flags = WINDOW_CLOSABLE | WINDOW_MOVABLE | WINDOW_HAS_TITLE;

    g_window_id = pozitron_create_window(&wp);
    if (g_window_id >= 0) {
        if (pozitron_enable_canvas(g_window_id) == 0) {
            window_info_t wi;
            if (pozitron_get_window_info(g_window_id, &wi) == 0) {
                if (actdo_realloc_fb(wi.client_width, wi.client_height) == 0) {
                    g_have_window = 1;
                }
            }
            pozitron_enable_input(g_window_id, 1);
        } else {
            pozitron_close_window(g_window_id);
            g_window_id = -1;
        }
    }

    if (g_have_window) {
        load_theme();
        subscribe_theme();
    } else {
        load_theme();
    }

    g_start_ms = now_ms();
    g_op_glyph = pozbmp_load(OP_GLYPH_PATH);
    trash_stage_init(wp.title, "");
    actdo_tick();

    int replace = 0;
    if (conflict_count > 0) {
        int dlg = show_replace_dialog(g_window_id, conflict_count);
        replace = (dlg == 0) ? 1 : 0;
    }

    g_total_files = 0;
    g_total_bytes = 0;
    if (is_purge_op) {
        if (path_exists(g_trash_files)) {
            scan_size(g_trash_files, &g_total_files, &g_total_bytes);
        }
    } else if (!is_restore_op) {
        for (int i = 0; i < po.count; i++) {
            if (path_exists(po.paths[i])) {
                scan_size(po.paths[i], &g_total_files, &g_total_bytes);
            }
        }
    }

    if (!is_purge_op && !is_restore_op && g_total_files == 0 && existing == 0) {
        pozitron_show_notif(POZ_NOTIF_WARNING, "File operation",
                            "Nothing to copy (empty sources)");
        if (g_have_window) {
            unsubscribe_theme();
            if (g_fb) { actdo_free(g_fb); g_fb = NULL; }
            pozitron_close_window(g_window_id);
        }
        if (g_op_glyph) { pozbmp_free(g_op_glyph); g_op_glyph = NULL; }
        actdo_free_glyph_cache();
        return 1;
    }

    g_done_files = 0;
    g_failed_files = 0;
    g_skipped_files = 0;
    g_done_bytes = 0;
    g_cancel_requested = 0;
    g_paused = 0;
    g_paused_total_ms = 0;
    g_pause_start_ms = 0;
    g_status_line[0] = '\0';

    if (is_trash_op) {
        poz_strcpy(g_op_title, "Moving to trash");
        poz_strcpy(g_status_line, "Trash operation in progress...");
    } else if (is_purge_op) {
        poz_strcpy(g_op_title, "Emptying trash");
        poz_strcpy(g_status_line, "Purge operation in progress...");
    } else if (is_restore_op) {
        poz_strcpy(g_op_title, "Restoring from trash");
        poz_strcpy(g_status_line, "Restore operation in progress...");
    } else if (po.op == POZ_FS_OP_MOVE) {
        poz_strcpy(g_op_title, "Moving files");
        poz_strcpy(g_status_line, "Move operation in progress...");
    } else {
        poz_strcpy(g_op_title, "Copying files");
        poz_strcpy(g_status_line, "Copy operation in progress...");
    }

    if (g_have_window) {
        for (int i = 0; i < STARTUP_DELAY_MS / FRAME_MS; i++) {
            actdo_poll_window();
            actdo_draw();
            pozitron_msleep(FRAME_MS);
        }
    } else {
        pozitron_msleep(STARTUP_DELAY_MS);
    }

    actdo_tick();

    if (is_purge_op && po.count == 0) {
        int r = trash_purge_all();
        if (r < 0) g_failed_files++;
        g_done_files = g_total_files;
    } else if (is_purge_op) {
        for (int i = 0; i < po.count && !g_cancel_requested; i++) {
            actdo_wait_if_paused();
            if (g_cancel_requested) break;

            const char* name = po.paths[i];
            char full[PATH_MAX_LEN];
            if (name[0] == '/') {
                poz_strncpy(full, name, sizeof(full) - 1);
                full[sizeof(full) - 1] = '\0';
            } else {
                join_path(full, sizeof(full), g_trash_files, name);
            }

            if (!path_exists(full)) {
                g_skipped_files++;
                continue;
            }

            actdo_set_current(basename_of(full));
            actdo_tick();

            int r;
            if (is_directory(full)) r = do_remove_recursive(full);
            else                    r = (pozitron_vfs_unlink(full) == 0) ? 0 : -1;

            if (r < 0) g_failed_files++;
            g_done_files++;
            actdo_tick();
        }
    } else if (is_restore_op) {
        for (int i = 0; i < po.count && !g_cancel_requested; i++) {
            actdo_wait_if_paused();
            if (g_cancel_requested) break;

            const char* name = basename_of(po.paths[i]);
            if (!name || !name[0]) { g_failed_files++; continue; }

            int r = restore_one(name);
            if (r < 0) g_failed_files++;
            g_done_files++;
            actdo_tick();
        }
    } else if (is_trash_op) {
        for (int i = 0; i < po.count && !g_cancel_requested; i++) {
            actdo_wait_if_paused();
            if (g_cancel_requested) break;

            const char* src = po.paths[i];
            if (!path_exists(src)) {
                g_failed_files++;
                continue;
            }

            int r = do_trash_item(src);

            if (r == -2) break;
            if (r < 0) g_failed_files++;
            g_done_files++;
            actdo_tick();
        }
    } else {
        for (int i = 0; i < po.count && !g_cancel_requested; i++) {
            actdo_wait_if_paused();
            if (g_cancel_requested) break;

            const char* src = po.paths[i];
            if (!path_exists(src)) {
                g_failed_files++;
                continue;
            }

            const char* name = basename_of(src);
            if (!name || !name[0]) { g_failed_files++; continue; }

            char dst[PATH_MAX_LEN];
            join_path(dst, sizeof(dst), dest_dir, name);

            if (poz_strcmp(src, dst) == 0) {
                g_skipped_files++;
                g_done_files++;
                continue;
            }

            int r;
            int src_is_dir = is_directory(src);

            if (po.op == POZ_FS_OP_COPY) {
                if (src_is_dir) r = do_copy_dir(src, dst, replace);
                else            r = do_copy_file(src, dst, replace);
            } else {
                if (src_is_dir) {
                    r = do_copy_dir(src, dst, replace);
                    if (r == 0) {
                        if (do_remove_recursive(src) != 0) r = -1;
                    }
                } else {
                    int cr = do_copy_file(src, dst, replace);
                    if (cr == 0) {
                        if (pozitron_vfs_unlink(src) != 0) r = -1;
                        else r = 0;
                    } else if (cr == 1) {
                        r = 1;
                    } else {
                        r = cr;
                    }
                }
            }

            if (r == -2) break;
            if (r < 0) g_failed_files++;
            g_done_files++;
            actdo_tick();
        }
    }

    if (g_cancel_requested) {
        poz_strcpy(g_status_line, "Cancelled.");
        pozitron_write("[FSACTDO] cancelled\n");
    } else {
        char line[128];
        char nbuf[16];
        poz_strcpy(line, "Done. Failed: ");
        pozitron_itoa(g_failed_files, nbuf, 10); poz_strcat(line, nbuf);
        poz_strcat(line, ", skipped: ");
        pozitron_itoa(g_skipped_files, nbuf, 10); poz_strcat(line, nbuf);
        poz_strcpy(g_status_line, line);
        pozitron_write("[FSACTDO] ");
        pozitron_write(line);
        pozitron_write("\n");
    }

    actdo_tick();

    if (po.op == POZ_FS_OP_MOVE && !g_cancel_requested && g_failed_files == 0) {
        pozitron_fs_opbuf_clear();
    }

    if (is_purge_op && !g_cancel_requested && po.count == 0) {
        trash_index_clear();
    }

    if (g_have_window) {
        for (int i = 0; i < 120; i++) {
            actdo_poll_window();
            actdo_draw();
            pozitron_msleep(FRAME_MS);
        }
        unsubscribe_theme();
        if (g_fb) { actdo_free(g_fb); g_fb = NULL; }
        pozitron_close_window(g_window_id);
    } else {
        unsubscribe_theme();
    }

    if (g_op_glyph) {
        pozbmp_free(g_op_glyph);
        g_op_glyph = NULL;
    }

    actdo_free_glyph_cache();

    pozitron_exit(0);
    return 0;
}