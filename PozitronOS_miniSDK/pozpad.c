#include "pozitron.h"
#include "pozlib.h"
#include "pozdialog.h"
#include "pozbmpimg.h"
#include <stdint.h>
#include <stddef.h>

#define pad_malloc(sz)     pozitron_malloc(sz)
#define pad_realloc(p, sz) pozitron_realloc(p, sz)
#define pad_free(p)        pozitron_free(p)

static uint32_t* g_fb = NULL;
static uint32_t  g_fb_width  = 0;
static uint32_t  g_fb_height = 0;

static int pad_realloc_fb(uint32_t w, uint32_t h) {
    if (w == 0 || h == 0) return -1;
    if (g_fb && w == g_fb_width && h == g_fb_height) return 0;
    if (w > 0x4000 || h > 0x4000) return -1;

    uint32_t new_bytes = w * h * sizeof(uint32_t);
    uint32_t* new_fb = (uint32_t*)pad_malloc(new_bytes);
    if (!new_fb) return -1;

    if (g_fb) pad_free(g_fb);

    g_fb        = new_fb;
    g_fb_width  = w;
    g_fb_height = h;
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

#define FONT_PX 12

typedef struct {
    uint32_t cp;
    int32_t  w;
    int32_t  h;
    int32_t  advance;
    uint32_t* px;
    uint8_t  valid;
    uint8_t  has_px;
} pad_glyph_t;

#define GLYPH_CACHE_CAP 512

static pad_glyph_t g_glyphs[GLYPH_CACHE_CAP];
static uint32_t    g_glyph_count = 0;
static int32_t     g_font_line_h = 0;
static int32_t     g_font_space_w = 0;

static int pad_utf8_decode_one(const char* s, uint32_t* out_cp, int* out_len) {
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

static int pad_utf8_encode(uint32_t cp, char out[4]) {
    if (cp < 0x80) {
        out[0] = (char)cp;
        return 1;
    }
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

static int pad_utf8_prev_len(const char* s, int byte_pos) {
    if (!s || byte_pos <= 0) return 0;
    int start = byte_pos - 1;
    while (start > 0 && (((const unsigned char*)s)[start] & 0xC0) == 0x80) {
        start--;
    }
    uint32_t cp;
    int len;
    if (pad_utf8_decode_one(s + start, &cp, &len) > 0 && len > 0 && start + len <= byte_pos) {
        return len;
    }
    return byte_pos - start;
}

static int pad_utf8_next_len(const char* s, int byte_pos, int max_len) {
    if (!s || byte_pos < 0 || byte_pos >= max_len) return 0;
    uint32_t cp;
    int len;
    if (pad_utf8_decode_one(s + byte_pos, &cp, &len) > 0 && len > 0 && byte_pos + len <= max_len) {
        return len;
    }
    return 1;
}

static int pad_utf8_char_count(const char* s, int byte_len) {
    if (!s || byte_len <= 0) return 0;
    int pos = 0;
    int cnt = 0;
    while (pos < byte_len) {
        int step = pad_utf8_next_len(s, pos, byte_len);
        if (step <= 0) step = 1;
        pos += step;
        cnt++;
    }
    return cnt;
}

static inline uint32_t pad_pixel_coverage(uint32_t s) {
    uint32_t a = (s >> 24) & 0xFF;
    uint32_t r = (s >> 16) & 0xFF;
    uint32_t g = (s >>  8) & 0xFF;
    uint32_t b = (s      ) & 0xFF;
    uint32_t lum = r;
    if (g > lum) lum = g;
    if (b > lum) lum = b;
    return (a > lum) ? a : lum;
}

static pad_glyph_t* pad_glyph_lookup(uint32_t cp, int create) {
    for (uint32_t i = 0; i < g_glyph_count; i++) {
        if (g_glyphs[i].valid && g_glyphs[i].cp == cp) return &g_glyphs[i];
    }
    if (!create) return NULL;
    if (g_glyph_count >= GLYPH_CACHE_CAP) return NULL;

    char utf8[8];
    int n = pad_utf8_encode(cp, utf8);
    if (n <= 0) return NULL;
    utf8[n] = '\0';

    font_measure_t m;
    if (pozitron_font_measure(utf8, FONT_PX, &m) != 0 || m.width <= 0 || m.height <= 0) {
        return NULL;
    }

    pad_glyph_t* g = &g_glyphs[g_glyph_count];
    poz_memset(g, 0, sizeof(*g));
    g->cp = cp;
    g->w = m.width;
    g->h = m.height;
    g->advance = m.width;

    uint32_t total = (uint32_t)g->w * (uint32_t)g->h;
    g->px = (uint32_t*)pad_malloc(total * sizeof(uint32_t));
    if (g->px) {
        for (uint32_t i = 0; i < total; i++) g->px[i] = 0;
        if (pozitron_font_render_rgba(utf8, FONT_PX, 0x00FFFFFFu, 0x00000000u, g->px) == 0) {
            g->has_px = 1;
        } else {
            pad_free(g->px);
            g->px = NULL;
        }
    }

    g->valid = 1;
    g_glyph_count++;
    return g;
}

static int32_t pad_font_line_height(void) {
    if (g_font_line_h > 0) return g_font_line_h;
    font_measure_t m;
    if (pozitron_font_measure("Ag", FONT_PX, &m) == 0 && m.height > 0) {
        g_font_line_h = m.height;
    } else {
        g_font_line_h = FONT_PX + 2;
    }
    if (g_font_space_w <= 0) {
        pad_glyph_t* sp = pad_glyph_lookup(' ', 1);
        if (sp && sp->advance > 0) g_font_space_w = sp->advance;
        else g_font_space_w = FONT_PX / 2 > 0 ? FONT_PX / 2 : 4;
    }
    return g_font_line_h;
}

static int32_t pad_font_space_width(void) {
    if (g_font_space_w > 0) return g_font_space_w;
    pad_font_line_height();
    return g_font_space_w > 0 ? g_font_space_w : 4;
}

static int pad_line_advance(const char* s, int32_t max_bytes) {
    if (!s) return 0;
    int32_t total = 0;
    int32_t pos = 0;
    while (s[pos] && (max_bytes < 0 || pos < max_bytes)) {
        uint32_t cp;
        int n;
        if (pad_utf8_decode_one(s + pos, &cp, &n) <= 0) break;
        pad_glyph_t* g = pad_glyph_lookup(cp, 1);
        if (g && g->advance > 0) total += g->advance;
        else total += pad_font_space_width();
        pos += n;
    }
    return total;
}

static int pad_advance_prefix(const char* s, int32_t nbytes) {
    if (!s || nbytes <= 0) return 0;
    return pad_line_advance(s, nbytes);
}

static void app_draw_text_glyph(int x, int y, uint32_t cp, uint32_t color) {
    if (!g_fb) return;
    pad_glyph_t* g = pad_glyph_lookup(cp, 1);
    if (!g || !g->valid || !g->has_px || !g->px) return;

    int sy_off = pad_font_line_height() - g->h;
    if (sy_off < 0) sy_off = 0;

    uint32_t cr = (color >> 16) & 0xFF;
    uint32_t cg = (color >>  8) & 0xFF;
    uint32_t cb = (color      ) & 0xFF;

    for (int py = 0; py < g->h; py++) {
        int yy = y + sy_off + py;
        if (yy < 0 || yy >= (int)g_fb_height) continue;
        uint32_t* dst = fb_row(yy);
        const uint32_t* src = g->px + py * g->w;
        for (int px = 0; px < g->w; px++) {
            int xx = x + px;
            if (xx < 0 || xx >= (int)g_fb_width) continue;
            uint32_t a = pad_pixel_coverage(src[px]);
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

static int app_draw_string_utf8(int x, int y, const char* str, uint32_t color, int max_chars) {
    if (!str) return x;
    int cx = x;
    int count = 0;
    int pos = 0;
    while (str[pos] && (max_chars < 0 || count < max_chars)) {
        uint32_t cp;
        int n;
        if (pad_utf8_decode_one(str + pos, &cp, &n) <= 0) break;
        app_draw_text_glyph(cx, y, cp, color);
        pad_glyph_t* g = pad_glyph_lookup(cp, 1);
        int adv = (g && g->advance > 0) ? g->advance : pad_font_space_width();
        cx += adv;
        pos += n;
        count++;
    }
    return cx;
}

#define PATH_MAX_LEN       512
#define TOOLBAR_HEIGHT     28
#define TOOLBAR_BTN_H      22
#define TOOLBAR_BTN_GAP    6
#define TOOLBAR_PADDING    6
#define LINE_HEIGHT        16
#define STATUS_BAR_HEIGHT  20
#define LEFT_MARGIN        4
#define GUTTER_WIDTH       48
#define MIN_WINDOW_WIDTH   320
#define MIN_WINDOW_HEIGHT  200

#define CURSOR_BLINK_MS    500
#define FRAME_MS           16
#define STATUS_MSG_MS      6000

#define INITIAL_LINES_CAP  64

#define SEL_BG_COLOR       0x264F78
#define TEXT_COLOR         0xD4D4D4
#define CURSOR_COLOR       0xFFFFFF
#define GUTTER_TEXT_COLOR  0x707088
#define GUTTER_BG_COLOR    0x252532
#define EDITOR_BG_COLOR    0x1E1E28
#define STATUS_BG_COLOR    0x2A2A38
#define STATUS_TEXT_COLOR  0xAAAAAA

#define TB_BG_COLOR        0x2A2A38
#define TB_BG_BORDER       0x3A3A4A
#define TB_BTN_COLOR       0x3A3A48
#define TB_BTN_HOVER       0x4A4A5A
#define TB_BTN_PRESS       0x1F6FB2
#define TB_BTN_BORDER      0x4A4A5A
#define TB_BTN_TEXT        0xE0E0E0

typedef struct {
    int window_id;
    uint32_t width, height, title_height;
    uint32_t client_width, client_height;

    char file_path[PATH_MAX_LEN];
    int  has_file;

    char**   lines;
    uint32_t* line_lens;
    uint32_t  line_count;
    uint32_t  lines_cap;

    int  cursor_row;
    int  cursor_col;
    int  scroll_row;
    int  scroll_x_px;

    int  sel_anchor_row;
    int  sel_anchor_col;
    int  has_selection;

    int  dragging;

    int  modified;

    uint8_t  cursor_visible;
    uint32_t last_cursor_toggle_ms;

    char     status_msg[PATH_MAX_LEN + 64];
    uint32_t status_msg_until_ms;

    uint32_t last_width, last_height;
    int      needs_layout_update;

    int      tb_hover;
    int      tb_pressed;
} pad_state_t;

static pad_state_t g_pad;
static uint32_t    g_frame_counter = 0;

#define TB_NEW      0
#define TB_OPEN     1
#define TB_SAVE     2
#define TB_SAVE_AS  3
#define TB_COUNT    4

static const char* tb_label(int id) {
    switch (id) {
        case TB_NEW:     return "New";
        case TB_OPEN:    return "Open";
        case TB_SAVE:    return "Save";
        case TB_SAVE_AS: return "Save As";
    }
    return "";
}

static int tb_width(int id) {
    const char* lbl = tb_label(id);
    int w = pad_line_advance(lbl, -1) + 16;
    if (w < 40) w = 40;
    return w;
}

static int tb_x(int id) {
    int x = TOOLBAR_PADDING;
    for (int i = 0; i < id; i++) x += tb_width(i) + TOOLBAR_BTN_GAP;
    return x;
}

static int tb_hit(int mx, int my) {
    if (my < TOOLBAR_PADDING || my >= TOOLBAR_PADDING + TOOLBAR_BTN_H) return -1;
    for (int i = 0; i < TB_COUNT; i++) {
        int x = tb_x(i);
        int w = tb_width(i);
        if (mx >= x && mx < x + w) return i;
    }
    return -1;
}

static inline int text_area_y(void) { return TOOLBAR_HEIGHT; }

static inline int text_area_h(void) {
    int h = (int)g_pad.client_height - TOOLBAR_HEIGHT - STATUS_BAR_HEIGHT;
    if (h < LINE_HEIGHT) h = LINE_HEIGHT;
    return h;
}

static inline int visible_lines(void) {
    int n = text_area_h() / LINE_HEIGHT;
    if (n < 1) n = 1;
    return n;
}

static inline int text_start_x(void) {
    return GUTTER_WIDTH + LEFT_MARGIN;
}

static inline int text_area_w(void) {
    int w = (int)g_fb_width - text_start_x() - 4;
    if (w < 1) w = 1;
    return w;
}

static int pad_clamp_byte_col(uint32_t row, int col) {
    if (row >= g_pad.line_count) return 0;
    int len = (int)g_pad.line_lens[row];
    if (col <= 0) return 0;
    if (col >= len) return len;
    const char* s = g_pad.lines[row];
    int pos = 0;
    while (pos < len) {
        int step = pad_utf8_next_len(s, pos, len);
        if (step <= 0) step = 1;
        if (col < pos + step) {
            return (col - pos < pos + step - col) ? pos : (pos + step);
        }
        pos += step;
    }
    return len;
}

static void pad_set_status_msg(const char* msg) {
    poz_strncpy(g_pad.status_msg, msg, sizeof(g_pad.status_msg) - 1);
    g_pad.status_msg[sizeof(g_pad.status_msg) - 1] = '\0';
    g_pad.status_msg_until_ms = g_frame_counter * FRAME_MS + STATUS_MSG_MS;
}

static void pad_clear_selection(void) {
    g_pad.has_selection = 0;
    g_pad.sel_anchor_row = g_pad.cursor_row;
    g_pad.sel_anchor_col = g_pad.cursor_col;
}

static void pad_get_selection(int* out_r0, int* out_c0, int* out_r1, int* out_c1) {
    if (!g_pad.has_selection) {
        *out_r0 = *out_r1 = g_pad.cursor_row;
        *out_c0 = *out_c1 = g_pad.cursor_col;
        return;
    }
    int ar = g_pad.sel_anchor_row;
    int ac = g_pad.sel_anchor_col;
    int cr = g_pad.cursor_row;
    int cc = g_pad.cursor_col;

    if (ar < cr || (ar == cr && ac <= cc)) {
        *out_r0 = ar; *out_c0 = ac;
        *out_r1 = cr; *out_c1 = cc;
    } else {
        *out_r0 = cr; *out_c0 = cc;
        *out_r1 = ar; *out_c1 = ac;
    }
}

static int pad_ensure_lines_cap(uint32_t needed) {
    if (needed <= g_pad.lines_cap) return 0;

    uint32_t new_cap = g_pad.lines_cap ? g_pad.lines_cap : INITIAL_LINES_CAP;
    while (new_cap < needed) new_cap *= 2;

    char** nl = (char**)pad_malloc(new_cap * sizeof(char*));
    if (!nl) return -1;

    uint32_t* nlen = (uint32_t*)pad_malloc(new_cap * sizeof(uint32_t));
    if (!nlen) {
        pad_free(nl);
        return -1;
    }

    if (g_pad.lines) {
        poz_memcpy(nl, g_pad.lines, g_pad.line_count * sizeof(char*));
        pad_free(g_pad.lines);
    }
    if (g_pad.line_lens) {
        poz_memcpy(nlen, g_pad.line_lens, g_pad.line_count * sizeof(uint32_t));
        pad_free(g_pad.line_lens);
    }

    g_pad.lines     = nl;
    g_pad.line_lens = nlen;
    g_pad.lines_cap = new_cap;
    return 0;
}

static int pad_insert_blank_row(uint32_t row) {
    if (pad_ensure_lines_cap(g_pad.line_count + 1) != 0) return -1;

    if (row < g_pad.line_count) {
        poz_memmove(&g_pad.lines[row + 1], &g_pad.lines[row],
                    (g_pad.line_count - row) * sizeof(char*));
        poz_memmove(&g_pad.line_lens[row + 1], &g_pad.line_lens[row],
                    (g_pad.line_count - row) * sizeof(uint32_t));
    }

    char* nl = (char*)pad_malloc(1);
    if (!nl) return -1;
    nl[0] = '\0';

    g_pad.lines[row] = nl;
    g_pad.line_lens[row] = 0;
    g_pad.line_count++;
    return 0;
}

static void pad_remove_row(uint32_t row) {
    if (row >= g_pad.line_count) return;
    pad_free(g_pad.lines[row]);

    if (row < g_pad.line_count - 1) {
        poz_memmove(&g_pad.lines[row], &g_pad.lines[row + 1],
                    (g_pad.line_count - row - 1) * sizeof(char*));
        poz_memmove(&g_pad.line_lens[row], &g_pad.line_lens[row + 1],
                    (g_pad.line_count - row - 1) * sizeof(uint32_t));
    }
    g_pad.line_count--;
}

static void pad_free_all(void) {
    if (g_pad.lines) {
        for (uint32_t i = 0; i < g_pad.line_count; i++) {
            pad_free(g_pad.lines[i]);
        }
        pad_free(g_pad.lines);
        g_pad.lines = NULL;
    }
    if (g_pad.line_lens) {
        pad_free(g_pad.line_lens);
        g_pad.line_lens = NULL;
    }
    g_pad.line_count = 0;
    g_pad.lines_cap = 0;
}

static int pad_init_empty(void) {
    pad_free_all();

    if (pad_ensure_lines_cap(1) != 0) return -1;
    if (pad_insert_blank_row(0) != 0) return -1;

    g_pad.cursor_row = 0;
    g_pad.cursor_col = 0;
    g_pad.scroll_row = 0;
    g_pad.scroll_x_px = 0;
    g_pad.modified   = 0;
    g_pad.has_file   = 0;
    g_pad.file_path[0] = '\0';
    g_pad.dragging = 0;
    pad_clear_selection();
    return 0;
}

static void pad_update_title(void) {
    char title[128];
    int pos = 0;
    const char* base = "PozPad";
    while (*base && pos < (int)sizeof(title) - 1) title[pos++] = *base++;
    if (g_pad.modified && pos < (int)sizeof(title) - 1) title[pos++] = ' ';
    if (g_pad.modified && pos < (int)sizeof(title) - 1) title[pos++] = '*';
    if (g_pad.has_file) {
        const char* p = " - ";
        while (*p && pos < (int)sizeof(title) - 1) title[pos++] = *p++;
        int i = 0;
        while (g_pad.file_path[i] && pos < (int)sizeof(title) - 1) {
            title[pos++] = g_pad.file_path[i++];
        }
    } else {
        const char* p = " - <new file>";
        while (*p && pos < (int)sizeof(title) - 1) title[pos++] = *p++;
    }
    title[pos] = '\0';
    pozitron_set_window_title(g_pad.window_id, title);
}

static int pad_load_file(const char* path) {
    int fd = pozitron_vfs_open(path, O_RDONLY);
    if (fd < 0) return -1;

    vfs_stat_t st;
    uint32_t fsize = 0;
    if (pozitron_vfs_stat(path, &st) == 0) fsize = st.st_size;

    if (fsize == 0) {
        fsize = 4096;
    }

    uint32_t cap = fsize + 1;
    if (cap < 4096) cap = 4096;

    char* tmp = (char*)pad_malloc(cap + 1);
    if (!tmp) {
        pozitron_vfs_close(fd);
        return -1;
    }

    int total = pozitron_vfs_read(fd, tmp, cap);
    pozitron_vfs_close(fd);
    if (total < 0) { pad_free(tmp); return -1; }
    if ((uint32_t)total >= cap) total = cap - 1;
    tmp[total] = '\0';

    pad_free_all();
    if (pad_ensure_lines_cap(INITIAL_LINES_CAP) != 0) {
        pad_free(tmp);
        return -1;
    }

    uint32_t line_start = 0;
    uint32_t i = 0;
    while (i <= (uint32_t)total) {
        if (i == (uint32_t)total || tmp[i] == '\n') {
            uint32_t len = i - line_start;
            if (len > 0 && tmp[line_start + len - 1] == '\r') len--;

            if (pad_ensure_lines_cap(g_pad.line_count + 1) != 0) {
                pad_free(tmp);
                return -1;
            }

            char* nl = (char*)pad_malloc(len + 1);
            if (!nl) { pad_free(tmp); return -1; }

            for (uint32_t k = 0; k < len; k++) nl[k] = tmp[line_start + k];
            nl[len] = '\0';

            g_pad.lines[g_pad.line_count] = nl;
            g_pad.line_lens[g_pad.line_count] = len;
            g_pad.line_count++;

            line_start = i + 1;
        }
        i++;
    }

    pad_free(tmp);

    poz_strncpy(g_pad.file_path, path, PATH_MAX_LEN - 1);
    g_pad.file_path[PATH_MAX_LEN - 1] = '\0';
    g_pad.has_file = 1;

    g_pad.cursor_row = 0;
    g_pad.cursor_col = 0;
    g_pad.scroll_row = 0;
    g_pad.scroll_x_px = 0;
    g_pad.modified   = 0;
    g_pad.dragging = 0;
    pad_clear_selection();
    return 0;
}

static int pad_save_file(void) {
    if (!g_pad.has_file) return -1;

    int fd = pozitron_vfs_open(g_pad.file_path,
                                O_WRONLY | O_CREAT | O_TRUNC);
    if (fd < 0) return -1;

    for (uint32_t i = 0; i < g_pad.line_count; i++) {
        if (g_pad.line_lens[i] > 0) {
            pozitron_vfs_write(fd, g_pad.lines[i], g_pad.line_lens[i]);
        }
        if (i < g_pad.line_count - 1) {
            pozitron_vfs_write(fd, "\n", 1);
        }
    }

    pozitron_vfs_close(fd);
    g_pad.modified = 0;
    pad_update_title();
    return 0;
}

static void pad_delete_range(int r0, int c0, int r1, int c1) {
    if (r0 > r1 || (r0 == r1 && c0 > c1)) {
        int t;
        t = r0; r0 = r1; r1 = t;
        t = c0; c0 = c1; c1 = t;
    }

    c0 = pad_clamp_byte_col((uint32_t)r0, c0);
    c1 = pad_clamp_byte_col((uint32_t)r1, c1);

    if (r0 == r1) {
        uint32_t len = g_pad.line_lens[r0];
        if (c0 < 0) c0 = 0;
        if (c1 > (int)len) c1 = (int)len;
        if (c0 >= c1) return;

        uint32_t new_len = len - (uint32_t)(c1 - c0);
        char* nb = (char*)pad_realloc(g_pad.lines[r0], new_len + 1);
        if (!nb) return;

        for (uint32_t i = (uint32_t)c0; i < new_len; i++) {
            nb[i] = nb[i + (c1 - c0)];
        }
        nb[new_len] = '\0';

        g_pad.lines[r0] = nb;
        g_pad.line_lens[r0] = new_len;

        g_pad.cursor_row = r0;
        g_pad.cursor_col = c0;
        g_pad.modified = 1;
        return;
    }

    uint32_t first_len = g_pad.line_lens[r0];
    uint32_t last_len = g_pad.line_lens[r1];
    if (c0 < 0) c0 = 0;
    if (c0 > (int)first_len) c0 = (int)first_len;
    if (c1 < 0) c1 = 0;
    if (c1 > (int)last_len) c1 = (int)last_len;

    uint32_t merged_len = (uint32_t)c0 + (last_len - (uint32_t)c1);
    char* merged = (char*)pad_malloc(merged_len + 1);
    if (!merged) return;

    for (int i = 0; i < c0; i++) merged[i] = g_pad.lines[r0][i];
    for (uint32_t i = 0; i < last_len - (uint32_t)c1; i++) {
        merged[(uint32_t)c0 + i] = g_pad.lines[r1][(uint32_t)c1 + i];
    }
    merged[merged_len] = '\0';

    pad_free(g_pad.lines[r0]);
    g_pad.lines[r0] = merged;
    g_pad.line_lens[r0] = merged_len;

    uint32_t to_remove = (uint32_t)(r1 - r0);
    for (uint32_t i = 0; i < to_remove; i++) {
        pad_remove_row((uint32_t)(r0 + 1));
    }

    g_pad.cursor_row = r0;
    g_pad.cursor_col = c0;
    g_pad.modified = 1;
}

static void pad_delete_selection_if_any(void) {
    if (!g_pad.has_selection) return;

    int r0, c0, r1, c1;
    pad_get_selection(&r0, &c0, &r1, &c1);

    if (r0 == r1 && c0 == c1) {
        pad_clear_selection();
        return;
    }

    pad_delete_range(r0, c0, r1, c1);
    pad_clear_selection();
}

static void pad_insert_utf8(const char* src, int slen) {
    if (!src || slen <= 0) return;
    if (g_pad.has_selection) {
        pad_delete_selection_if_any();
    }

    uint32_t row = (uint32_t)g_pad.cursor_row;
    int col_i = pad_clamp_byte_col(row, g_pad.cursor_col);
    uint32_t col = (uint32_t)col_i;
    uint32_t len = g_pad.line_lens[row];
    if (col > len) col = len;

    char* nb = (char*)pad_realloc(g_pad.lines[row], len + (uint32_t)slen + 1);
    if (!nb) return;

    for (uint32_t i = len + 1; i > col; i--) {
        nb[i - 1 + (uint32_t)slen] = nb[i - 1];
    }
    for (int i = 0; i < slen; i++) {
        nb[col + (uint32_t)i] = src[i];
    }
    nb[len + (uint32_t)slen] = '\0';

    g_pad.lines[row] = nb;
    g_pad.line_lens[row] = len + (uint32_t)slen;
    g_pad.cursor_col = (int)col + slen;
    g_pad.modified = 1;
}

static void pad_insert_char(char c) {
    pad_insert_utf8(&c, 1);
}

static void pad_backspace(void) {
    if (g_pad.has_selection) {
        pad_delete_selection_if_any();
        return;
    }

    uint32_t row = (uint32_t)g_pad.cursor_row;
    int col_i = pad_clamp_byte_col(row, g_pad.cursor_col);

    if (col_i > 0) {
        int del_len = pad_utf8_prev_len(g_pad.lines[row], col_i);
        if (del_len <= 0) del_len = 1;
        if (del_len > col_i) del_len = col_i;

        int start_byte = col_i - del_len;
        uint32_t len = g_pad.line_lens[row];
        uint32_t new_len = len - (uint32_t)del_len;

        for (uint32_t i = (uint32_t)start_byte; i < new_len; i++) {
            g_pad.lines[row][i] = g_pad.lines[row][i + (uint32_t)del_len];
        }
        g_pad.lines[row][new_len] = '\0';

        char* nb = (char*)pad_realloc(g_pad.lines[row], new_len + 1);
        if (nb) g_pad.lines[row] = nb;
        g_pad.line_lens[row] = new_len;
        g_pad.cursor_col = start_byte;
        g_pad.modified = 1;
        return;
    }

    if (row == 0) return;

    uint32_t prev = row - 1;
    uint32_t prev_len = g_pad.line_lens[prev];
    uint32_t cur_len  = g_pad.line_lens[row];

    char* merged = (char*)pad_realloc(g_pad.lines[prev], prev_len + cur_len + 1);
    if (!merged) return;

    for (uint32_t i = 0; i < cur_len; i++) {
        merged[prev_len + i] = g_pad.lines[row][i];
    }
    merged[prev_len + cur_len] = '\0';

    g_pad.lines[prev] = merged;
    g_pad.line_lens[prev] = prev_len + cur_len;

    pad_remove_row(row);

    g_pad.cursor_row = (int)prev;
    g_pad.cursor_col = (int)prev_len;
    g_pad.modified = 1;
}

static void pad_newline(void) {
    if (g_pad.has_selection) {
        pad_delete_selection_if_any();
    }

    uint32_t row = (uint32_t)g_pad.cursor_row;
    uint32_t col = (uint32_t)pad_clamp_byte_col(row, g_pad.cursor_col);
    uint32_t len = g_pad.line_lens[row];
    if (col > len) col = len;

    uint32_t tail_len = len - col;
    char* tail = (char*)pad_malloc(tail_len + 1);
    if (!tail) return;
    for (uint32_t i = 0; i < tail_len; i++) tail[i] = g_pad.lines[row][col + i];
    tail[tail_len] = '\0';

    char* newcur = (char*)pad_realloc(g_pad.lines[row], col + 1);
    if (!newcur) { pad_free(tail); return; }
    newcur[col] = '\0';
    g_pad.lines[row] = newcur;
    g_pad.line_lens[row] = col;

    if (pad_ensure_lines_cap(g_pad.line_count + 1) != 0) {
        pad_free(tail);
        return;
    }

    if (row + 1 < g_pad.line_count) {
        poz_memmove(&g_pad.lines[row + 2], &g_pad.lines[row + 1],
                    (g_pad.line_count - row - 1) * sizeof(char*));
        poz_memmove(&g_pad.line_lens[row + 2], &g_pad.line_lens[row + 1],
                    (g_pad.line_count - row - 1) * sizeof(uint32_t));
    }

    g_pad.lines[row + 1] = tail;
    g_pad.line_lens[row + 1] = tail_len;
    g_pad.line_count++;

    g_pad.cursor_row = (int)row + 1;
    g_pad.cursor_col = 0;
    g_pad.modified = 1;
}

static int pad_px_to_byte_col_on_row(uint32_t row, int target_px) {
    if (row >= g_pad.line_count || target_px <= 0) return 0;
    const char* s = g_pad.lines[row];
    int len = (int)g_pad.line_lens[row];
    int consumed = 0;
    int pos = 0;
    while (pos < len) {
        uint32_t cp;
        int n;
        if (pad_utf8_decode_one(s + pos, &cp, &n) <= 0 || n <= 0) break;
        pad_glyph_t* g = pad_glyph_lookup(cp, 1);
        int adv = (g && g->advance > 0) ? g->advance : pad_font_space_width();
        if (target_px < consumed + adv / 2) return pos;
        consumed += adv;
        pos += n;
        if (target_px < consumed) return pos;
    }
    return len;
}

static void pad_move_up(int extend_sel) {
    if (g_pad.cursor_row == 0) return;
    if (!extend_sel && g_pad.has_selection) {
        int r0, c0, r1, c1;
        pad_get_selection(&r0, &c0, &r1, &c1);
        g_pad.cursor_row = r0;
        g_pad.cursor_col = pad_clamp_byte_col((uint32_t)r0, c0);
        pad_clear_selection();
        return;
    }
    if (extend_sel && !g_pad.has_selection) {
        g_pad.sel_anchor_row = g_pad.cursor_row;
        g_pad.sel_anchor_col = pad_clamp_byte_col((uint32_t)g_pad.cursor_row, g_pad.cursor_col);
        g_pad.has_selection = 1;
    }
    int cur_px = pad_advance_prefix(g_pad.lines[g_pad.cursor_row],
                                    pad_clamp_byte_col((uint32_t)g_pad.cursor_row, g_pad.cursor_col));
    g_pad.cursor_row--;
    g_pad.cursor_col = pad_px_to_byte_col_on_row((uint32_t)g_pad.cursor_row, cur_px);
}

static void pad_move_down(int extend_sel) {
    if ((uint32_t)g_pad.cursor_row >= g_pad.line_count - 1) return;
    if (!extend_sel && g_pad.has_selection) {
        int r0, c0, r1, c1;
        pad_get_selection(&r0, &c0, &r1, &c1);
        g_pad.cursor_row = r1;
        g_pad.cursor_col = pad_clamp_byte_col((uint32_t)r1, c1);
        pad_clear_selection();
        return;
    }
    if (extend_sel && !g_pad.has_selection) {
        g_pad.sel_anchor_row = g_pad.cursor_row;
        g_pad.sel_anchor_col = pad_clamp_byte_col((uint32_t)g_pad.cursor_row, g_pad.cursor_col);
        g_pad.has_selection = 1;
    }
    int cur_px = pad_advance_prefix(g_pad.lines[g_pad.cursor_row],
                                    pad_clamp_byte_col((uint32_t)g_pad.cursor_row, g_pad.cursor_col));
    g_pad.cursor_row++;
    g_pad.cursor_col = pad_px_to_byte_col_on_row((uint32_t)g_pad.cursor_row, cur_px);
}

static void pad_move_left(int extend_sel) {
    if (!extend_sel && g_pad.has_selection) {
        int r0, c0, r1, c1;
        pad_get_selection(&r0, &c0, &r1, &c1);
        g_pad.cursor_row = r0;
        g_pad.cursor_col = pad_clamp_byte_col((uint32_t)r0, c0);
        pad_clear_selection();
        return;
    }
    if (extend_sel && !g_pad.has_selection) {
        g_pad.sel_anchor_row = g_pad.cursor_row;
        g_pad.sel_anchor_col = pad_clamp_byte_col((uint32_t)g_pad.cursor_row, g_pad.cursor_col);
        g_pad.has_selection = 1;
    }
    int col_i = pad_clamp_byte_col((uint32_t)g_pad.cursor_row, g_pad.cursor_col);
    if (col_i > 0) {
        int step = pad_utf8_prev_len(g_pad.lines[g_pad.cursor_row], col_i);
        if (step <= 0) step = 1;
        g_pad.cursor_col = col_i - step;
    } else if (g_pad.cursor_row > 0) {
        g_pad.cursor_row--;
        g_pad.cursor_col = (int)g_pad.line_lens[g_pad.cursor_row];
    }
}

static void pad_move_right(int extend_sel) {
    if (!extend_sel && g_pad.has_selection) {
        int r0, c0, r1, c1;
        pad_get_selection(&r0, &c0, &r1, &c1);
        g_pad.cursor_row = r1;
        g_pad.cursor_col = pad_clamp_byte_col((uint32_t)r1, c1);
        pad_clear_selection();
        return;
    }
    if (extend_sel && !g_pad.has_selection) {
        g_pad.sel_anchor_row = g_pad.cursor_row;
        g_pad.sel_anchor_col = pad_clamp_byte_col((uint32_t)g_pad.cursor_row, g_pad.cursor_col);
        g_pad.has_selection = 1;
    }
    int len = (int)g_pad.line_lens[g_pad.cursor_row];
    int col_i = pad_clamp_byte_col((uint32_t)g_pad.cursor_row, g_pad.cursor_col);
    if (col_i < len) {
        int step = pad_utf8_next_len(g_pad.lines[g_pad.cursor_row], col_i, len);
        if (step <= 0) step = 1;
        g_pad.cursor_col = col_i + step;
    } else if ((uint32_t)g_pad.cursor_row < g_pad.line_count - 1) {
        g_pad.cursor_row++;
        g_pad.cursor_col = 0;
    }
}

static void pad_move_home(int extend_sel) {
    if (!extend_sel && g_pad.has_selection) {
        int r0, c0, r1, c1;
        pad_get_selection(&r0, &c0, &r1, &c1);
        g_pad.cursor_row = r0;
        g_pad.cursor_col = 0;
        pad_clear_selection();
        return;
    }
    if (extend_sel && !g_pad.has_selection) {
        g_pad.sel_anchor_row = g_pad.cursor_row;
        g_pad.sel_anchor_col = pad_clamp_byte_col((uint32_t)g_pad.cursor_row, g_pad.cursor_col);
        g_pad.has_selection = 1;
    }
    g_pad.cursor_col = 0;
}

static void pad_move_end(int extend_sel) {
    if (!extend_sel && g_pad.has_selection) {
        int r0, c0, r1, c1;
        pad_get_selection(&r0, &c0, &r1, &c1);
        g_pad.cursor_row = r1;
        g_pad.cursor_col = (int)g_pad.line_lens[r1];
        pad_clear_selection();
        return;
    }
    if (extend_sel && !g_pad.has_selection) {
        g_pad.sel_anchor_row = g_pad.cursor_row;
        g_pad.sel_anchor_col = pad_clamp_byte_col((uint32_t)g_pad.cursor_row, g_pad.cursor_col);
        g_pad.has_selection = 1;
    }
    g_pad.cursor_col = (int)g_pad.line_lens[g_pad.cursor_row];
}

static void pad_scroll_follow(void) {
    int vis = visible_lines();
    int view_w = text_area_w();
    int space_w = pad_font_space_width();

    if (g_pad.cursor_row < g_pad.scroll_row) {
        g_pad.scroll_row = g_pad.cursor_row;
    } else if (g_pad.cursor_row >= g_pad.scroll_row + vis) {
        g_pad.scroll_row = g_pad.cursor_row - vis + 1;
    }
    if (g_pad.scroll_row < 0) g_pad.scroll_row = 0;
    if ((uint32_t)g_pad.scroll_row > g_pad.line_count - vis &&
        g_pad.line_count > (uint32_t)vis) {
        g_pad.scroll_row = (int)g_pad.line_count - vis;
    }

    int cur_px = pad_advance_prefix(g_pad.lines[g_pad.cursor_row],
                                    pad_clamp_byte_col((uint32_t)g_pad.cursor_row, g_pad.cursor_col));
    if (cur_px < g_pad.scroll_x_px) {
        g_pad.scroll_x_px = cur_px;
    } else if (cur_px > g_pad.scroll_x_px + view_w - space_w) {
        g_pad.scroll_x_px = cur_px - (view_w - space_w);
    }
    if (g_pad.scroll_x_px < 0) g_pad.scroll_x_px = 0;
}

static void pad_select_all(void) {
    g_pad.sel_anchor_row = 0;
    g_pad.sel_anchor_col = 0;
    g_pad.cursor_row = (int)g_pad.line_count - 1;
    g_pad.cursor_col = (int)g_pad.line_lens[g_pad.line_count - 1];
    g_pad.has_selection = 1;
    pad_scroll_follow();
}

static void pad_copy_selection_to_clipboard(int do_cut) {
    if (!g_pad.has_selection) return;
    int r0, c0, r1, c1;
    pad_get_selection(&r0, &c0, &r1, &c1);
    c0 = pad_clamp_byte_col((uint32_t)r0, c0);
    c1 = pad_clamp_byte_col((uint32_t)r1, c1);
    if (r0 == r1 && c0 == c1) return;

    uint32_t total = 0;
    if (r0 == r1) {
        total = (uint32_t)(c1 - c0);
    } else {
        total = g_pad.line_lens[r0] - (uint32_t)c0;
        for (int rr = r0 + 1; rr < r1; rr++) {
            total += 1 + g_pad.line_lens[rr];
        }
        total += 1 + (uint32_t)c1;
    }
    if (total == 0) return;

    char* buf = (char*)pad_malloc(total + 1);
    if (!buf) return;

    uint32_t pos = 0;
    if (r0 == r1) {
        for (int i = c0; i < c1; i++) buf[pos++] = g_pad.lines[r0][i];
    } else {
        for (uint32_t i = (uint32_t)c0; i < g_pad.line_lens[r0]; i++)
            buf[pos++] = g_pad.lines[r0][i];
        buf[pos++] = '\n';
        for (int rr = r0 + 1; rr < r1; rr++) {
            for (uint32_t i = 0; i < g_pad.line_lens[rr]; i++)
                buf[pos++] = g_pad.lines[rr][i];
            buf[pos++] = '\n';
        }
        for (int i = 0; i < c1; i++) buf[pos++] = g_pad.lines[r1][i];
    }
    buf[pos] = '\0';

    pozitron_set_clipboard(buf, pos);
    pad_free(buf);

    if (do_cut) {
        pad_delete_selection_if_any();
    }
}

static void pad_paste_from_clipboard(void) {
    int size = pozitron_clipboard_size();
    if (size <= 0) return;
    if (size > 1024 * 1024) size = 1024 * 1024;

    char* buf = (char*)pad_malloc((uint32_t)size + 1);
    if (!buf) return;

    int got = pozitron_get_clipboard(buf, (uint32_t)size);
    if (got <= 0) {
        pad_free(buf);
        return;
    }
    buf[got] = '\0';

    if (g_pad.has_selection) {
        pad_delete_selection_if_any();
    }

    int i = 0;
    while (i < got) {
        char c = buf[i];
        if (c == '\n') {
            pad_newline();
            i++;
        } else if (c == '\r') {
            i++;
        } else {
            uint32_t cp;
            int step;
            if (pad_utf8_decode_one(buf + i, &cp, &step) > 0 && step > 0 && i + step <= got) {
                pad_insert_utf8(buf + i, step);
                i += step;
            } else {
                pad_insert_char(c);
                i++;
            }
        }
    }

    pad_free(buf);
    pad_scroll_follow();
}

static void pad_mouse_to_cursor(int mx, int my, int* out_row, int* out_col) {
    int area_y = text_area_y();
    int vis = visible_lines();
    int tx = text_start_x();

    if (my < area_y) my = area_y;
    int row_in_view = (my - area_y) / LINE_HEIGHT;
    if (row_in_view < 0) row_in_view = 0;
    if (row_in_view >= vis) row_in_view = vis - 1;

    int new_row = g_pad.scroll_row + row_in_view;
    if (new_row < 0) new_row = 0;
    if ((uint32_t)new_row >= g_pad.line_count)
        new_row = (int)g_pad.line_count - 1;

    int col = 0;
    if (mx > tx) {
        int target_px = (mx - tx) + g_pad.scroll_x_px;
        col = pad_px_to_byte_col_on_row((uint32_t)new_row, target_px);
    }
    int line_len = (int)g_pad.line_lens[new_row];
    if (col < 0) col = 0;
    if (col > line_len) col = line_len;

    *out_row = new_row;
    *out_col = col;
}

static void pad_drag_begin(int mx, int my) {
    int r, c;
    pad_mouse_to_cursor(mx, my, &r, &c);
    g_pad.cursor_row = r;
    g_pad.cursor_col = c;
    g_pad.sel_anchor_row = r;
    g_pad.sel_anchor_col = c;
    g_pad.has_selection = 0;
    g_pad.dragging = 1;
}

static void pad_drag_update(int mx, int my) {
    if (!g_pad.dragging) return;
    int r, c;
    pad_mouse_to_cursor(mx, my, &r, &c);
    g_pad.cursor_row = r;
    g_pad.cursor_col = c;
    if (r != g_pad.sel_anchor_row || c != g_pad.sel_anchor_col) {
        g_pad.has_selection = 1;
    } else {
        g_pad.has_selection = 0;
    }
}

static void pad_drag_end(void) {
    if (!g_pad.dragging) return;
    g_pad.dragging = 0;
    if (g_pad.sel_anchor_row == g_pad.cursor_row &&
        g_pad.sel_anchor_col == g_pad.cursor_col) {
        g_pad.has_selection = 0;
    }
}

static void render_toolbar(void) {
    app_draw_rect(0, 0, g_fb_width, TOOLBAR_HEIGHT, TB_BG_COLOR);
    app_draw_rect(0, TOOLBAR_HEIGHT - 1, g_fb_width, 1, TB_BG_BORDER);

    int lh = pad_font_line_height();

    for (int i = 0; i < TB_COUNT; i++) {
        int bx = tb_x(i);
        int bw = tb_width(i);
        int by = TOOLBAR_PADDING;
        int bh = TOOLBAR_BTN_H;

        uint32_t col = TB_BTN_COLOR;
        if (g_pad.tb_pressed == i) col = TB_BTN_PRESS;
        else if (g_pad.tb_hover == i) col = TB_BTN_HOVER;

        app_draw_rect(bx, by, bw, bh, col);
        app_draw_rect_outline(bx, by, bw, bh, TB_BTN_BORDER);

        const char* lbl = tb_label(i);
        int lw = pad_line_advance(lbl, -1);
        int lx = bx + (bw - lw) / 2;
        if (lx < bx + 2) lx = bx + 2;
        int ly = by + (bh - lh) / 2;
        if (ly < by + 1) ly = by + 1;
        app_draw_string_utf8(lx, ly, lbl, TB_BTN_TEXT, -1);
    }
}

static void render_pad(void) {
    if (!g_fb) return;

    int vis = visible_lines();
    int area_y = text_area_y();
    int area_h = text_area_h();
    int lh = pad_font_line_height();

    app_draw_rect(0, 0, g_fb_width, g_fb_height, EDITOR_BG_COLOR);
    app_draw_rect(0, area_y, g_fb_width, area_h, EDITOR_BG_COLOR);
    app_draw_rect(0, area_y, GUTTER_WIDTH, area_h, GUTTER_BG_COLOR);

    int sel_r0 = 0, sel_c0 = 0, sel_r1 = 0, sel_c1 = 0;
    int has_sel = 0;
    if (g_pad.has_selection) {
        pad_get_selection(&sel_r0, &sel_c0, &sel_r1, &sel_c1);
        sel_c0 = pad_clamp_byte_col((uint32_t)sel_r0, sel_c0);
        sel_c1 = pad_clamp_byte_col((uint32_t)sel_r1, sel_c1);
        if (sel_r0 != sel_r1 || sel_c0 != sel_c1) has_sel = 1;
    }

    int tx = text_start_x();
    int space_w = pad_font_space_width();
    int max_px = text_area_w();
    int sc_px = g_pad.scroll_x_px;
    if (sc_px < 0) sc_px = 0;

    for (int i = 0; i < vis; i++) {
        int row = g_pad.scroll_row + i;
        if (row < 0 || (uint32_t)row >= g_pad.line_count) break;

        int y = area_y + i * LINE_HEIGHT;

        {
            char num[16];
            pozitron_itoa(row + 1, num, 10);
            int nw = pad_line_advance(num, -1);
            int nx = GUTTER_WIDTH - nw - 6;
            if (nx < 2) nx = 2;
            app_draw_string_utf8(nx, y + (LINE_HEIGHT - lh) / 2, num, GUTTER_TEXT_COLOR, -1);
        }

        uint32_t len = g_pad.line_lens[row];

        if (has_sel && row >= sel_r0 && row <= sel_r1) {
            int col_start = 0;
            int col_end = (int)len;
            if (row == sel_r0) col_start = sel_c0;
            if (row == sel_r1) col_end = sel_c1;
            if (col_start < 0) col_start = 0;
            if (col_end > (int)len) col_end = (int)len;

            int px_start = pad_advance_prefix(g_pad.lines[row], col_start);
            int px_end = pad_advance_prefix(g_pad.lines[row], col_end);
            int vis_start = px_start - sc_px;
            int vis_end = px_end - sc_px;
            if (vis_start < 0) vis_start = 0;
            if (vis_end > max_px) vis_end = max_px;

            if (vis_end > vis_start) {
                app_draw_rect(tx + vis_start,
                              y + 2,
                              vis_end - vis_start,
                              LINE_HEIGHT - 4,
                              SEL_BG_COLOR);
            }
        }

        const char* src = g_pad.lines[row];
        int pos = 0;
        int px = 0;
        while (pos < (int)len) {
            uint32_t cp;
            int n;
            if (pad_utf8_decode_one(src + pos, &cp, &n) <= 0 || n <= 0) {
                pos++;
                continue;
            }
            pad_glyph_t* g = pad_glyph_lookup(cp, 1);
            int adv = (g && g->advance > 0) ? g->advance : space_w;
            int draw_x = tx + px - sc_px;
            if (draw_x + adv > tx && draw_x < tx + max_px) {
                app_draw_text_glyph(draw_x, y + (LINE_HEIGHT - lh) / 2, cp, TEXT_COLOR);
            }
            px += adv;
            pos += n;
        }
    }

    if (g_pad.cursor_visible) {
        int cur_vis_row = g_pad.cursor_row - g_pad.scroll_row;
        if (cur_vis_row >= 0 && cur_vis_row < vis &&
            (uint32_t)g_pad.cursor_row < g_pad.line_count) {
            int clamped_col = pad_clamp_byte_col((uint32_t)g_pad.cursor_row, g_pad.cursor_col);
            int cur_px = pad_advance_prefix(g_pad.lines[g_pad.cursor_row], clamped_col);
            int cur_vis_px = cur_px - sc_px;
            if (cur_vis_px >= 0 && cur_vis_px <= max_px) {
                int cx = tx + cur_vis_px;
                int cy = area_y + cur_vis_row * LINE_HEIGHT + 3;
                app_draw_rect(cx, cy, 1, LINE_HEIGHT - 5, CURSOR_COLOR);
            }
        }
    }

    render_toolbar();

    {
        int sy = (int)g_pad.client_height - STATUS_BAR_HEIGHT;
        app_draw_rect(0, sy, g_fb_width, STATUS_BAR_HEIGHT, STATUS_BG_COLOR);
        app_draw_rect(0, sy, g_fb_width, 1, 0x505068);

        uint32_t now_ms = g_frame_counter * FRAME_MS;
        int show_temp = (g_pad.status_msg[0] != '\0') &&
                        ((int32_t)(now_ms - g_pad.status_msg_until_ms) < 0);

        if (show_temp) {
            app_draw_string_utf8(8, sy + (STATUS_BAR_HEIGHT - lh) / 2, g_pad.status_msg, 0xDDDDF0, -1);
        } else {
            int disp_col = 0;
            if ((uint32_t)g_pad.cursor_row < g_pad.line_count) {
                int bcol = pad_clamp_byte_col((uint32_t)g_pad.cursor_row, g_pad.cursor_col);
                disp_col = pad_utf8_char_count(g_pad.lines[g_pad.cursor_row], bcol);
            }

            char status[160];
            char nbuf[16];
            poz_strcpy(status, "Ln ");
            pozitron_itoa(g_pad.cursor_row + 1, nbuf, 10);
            poz_strcat(status, nbuf);
            poz_strcat(status, "  Col ");
            pozitron_itoa(disp_col + 1, nbuf, 10);
            poz_strcat(status, nbuf);
            poz_strcat(status, "   |  Lines ");
            pozitron_itoa((int)g_pad.line_count, nbuf, 10);
            poz_strcat(status, nbuf);
            if (has_sel) {
                int n_sel = 0;
                if (sel_r0 == sel_r1) {
                    n_sel = pad_utf8_char_count(g_pad.lines[sel_r0] + sel_c0, sel_c1 - sel_c0);
                } else {
                    n_sel = pad_utf8_char_count(g_pad.lines[sel_r0] + sel_c0, (int)g_pad.line_lens[sel_r0] - sel_c0);
                    for (int rr = sel_r0 + 1; rr < sel_r1; rr++) {
                        n_sel += 1 + pad_utf8_char_count(g_pad.lines[rr], (int)g_pad.line_lens[rr]);
                    }
                    n_sel += 1 + pad_utf8_char_count(g_pad.lines[sel_r1], sel_c1);
                }
                poz_strcat(status, "   |  Sel ");
                pozitron_itoa(n_sel, nbuf, 10);
                poz_strcat(status, nbuf);
            } else {
                poz_strcat(status, "   |  Ctrl+S=save  Ctrl+C/V/X/A");
            }

            app_draw_string_utf8(8, sy + (STATUS_BAR_HEIGHT - lh) / 2, status, STATUS_TEXT_COLOR, -1);
        }
    }

    pozitron_blit(g_pad.window_id, 0, 0,
                  (int)g_pad.client_width, (int)g_pad.client_height, g_fb);
    pozitron_flush_window(g_pad.window_id);
}

static void check_window_resize(void) {
    window_info_t info;
    if (pozitron_get_window_info(g_pad.window_id, &info) != 0) return;

    uint32_t nw = info.width;
    uint32_t nh = info.height;
    if (nw < MIN_WINDOW_WIDTH)  nw = MIN_WINDOW_WIDTH;
    if (nh < MIN_WINDOW_HEIGHT) nh = MIN_WINDOW_HEIGHT;

    if (nw != g_pad.last_width || nh != g_pad.last_height) {
        g_pad.width = nw;
        g_pad.height = nh;
        g_pad.client_width = info.client_width;
        g_pad.client_height = info.client_height;
        g_pad.title_height = info.title_height;

        if (pad_realloc_fb(g_pad.client_width, g_pad.client_height) != 0) {
            static int warned = 0;
            if (!warned) {
                warned = 1;
                pozitron_show_notif(POZ_NOTIF_ERROR, "PozPad",
                                    "Framebuffer alloc failed");
            }
            return;
        }

        g_pad.last_width = nw;
        g_pad.last_height = nh;
        g_pad.needs_layout_update = 1;
    }
}

static void pad_do_save_as(int parent_window_id) {
    char cwd[PATH_MAX_LEN];
    if (pozitron_vfs_getcwd(cwd, PATH_MAX_LEN) != 0) {
        poz_strcpy(cwd, "/");
    }

    const char* default_name = "untitled.txt";
    if (g_pad.has_file) {
        const char* slash = 0;
        for (const char* p = g_pad.file_path; *p; p++) {
            if (*p == '/') slash = p;
        }
        if (slash && slash[1]) default_name = slash + 1;
    }

    char* path = poz_dialog_save_as(parent_window_id, cwd, default_name);
    if (!path || !path[0]) {
        if (path) pozitron_free(path);
        return;
    }

    poz_strncpy(g_pad.file_path, path, PATH_MAX_LEN - 1);
    g_pad.file_path[PATH_MAX_LEN - 1] = '\0';
    g_pad.has_file = 1;
    pozitron_free(path);

    if (pad_save_file() == 0) {
        char msg[PATH_MAX_LEN + 16];
        poz_strcpy(msg, "Saved: ");
        poz_strcat(msg, g_pad.file_path);
        pad_set_status_msg(msg);
    } else {
        poz_dialog_message(g_pad.window_id, POZ_NOTIF_ERROR, "PozPad", "Save failed");
    }
}

static void pad_do_open(int parent_window_id) {
    char cwd[PATH_MAX_LEN];
    if (pozitron_vfs_getcwd(cwd, PATH_MAX_LEN) != 0) {
        poz_strcpy(cwd, "/");
    }

    char* path = poz_dialog_open_file(parent_window_id, cwd);
    if (!path || !path[0]) {
        if (path) pozitron_free(path);
        return;
    }

    if (pad_load_file(path) == 0) {
        pad_update_title();
        char msg[PATH_MAX_LEN + 16];
        poz_strcpy(msg, "Opened: ");
        poz_strcat(msg, path);
        pad_set_status_msg(msg);
    } else {
        poz_dialog_message(g_pad.window_id, POZ_NOTIF_ERROR, "PozPad", "Open failed");
    }
    pozitron_free(path);
}

static void pad_do_save(int parent_window_id) {
    if (!g_pad.has_file) {
        pad_do_save_as(parent_window_id);
        return;
    }
    if (pad_save_file() == 0) {
        char msg[PATH_MAX_LEN + 16];
        poz_strcpy(msg, "Saved: ");
        poz_strcat(msg, g_pad.file_path);
        pad_set_status_msg(msg);
    } else {
        poz_dialog_message(g_pad.window_id, POZ_NOTIF_ERROR, "PozPad", "Save failed");
    }
}

static void pad_do_new(int parent_window_id) {
    if (g_pad.modified) {
        int ok = poz_dialog_confirm(parent_window_id, "PozPad",
                                    "Discard unsaved changes?",
                                    POZ_MSG_WARNING);
        if (!ok) return;
    }
    pad_init_empty();
    pad_update_title();
}

static void pad_toolbar_action(int id, int parent_window_id) {
    switch (id) {
        case TB_NEW:     pad_do_new(parent_window_id); break;
        case TB_OPEN:    pad_do_open(parent_window_id); break;
        case TB_SAVE:    pad_do_save(parent_window_id); break;
        case TB_SAVE_AS: pad_do_save_as(parent_window_id); break;
    }
}

int main(int argc, char** argv) {
    if (argc < 0 || argc > 1024) { argc = 0; argv = NULL; }

    poz_memset(g_glyphs, 0, sizeof(g_glyphs));
    g_glyph_count = 0;
    g_font_line_h = 0;
    g_font_space_w = 0;

    g_pad.lines     = NULL;
    g_pad.line_lens = NULL;
    g_pad.line_count = 0;
    g_pad.lines_cap = 0;
    g_pad.cursor_row = 0;
    g_pad.cursor_col = 0;
    g_pad.scroll_row = 0;
    g_pad.scroll_x_px = 0;
    g_pad.sel_anchor_row = 0;
    g_pad.sel_anchor_col = 0;
    g_pad.has_selection = 0;
    g_pad.dragging = 0;
    g_pad.modified   = 0;
    g_pad.has_file   = 0;
    g_pad.file_path[0] = '\0';
    g_pad.cursor_visible = 1;
    g_pad.last_cursor_toggle_ms = 0;
    g_pad.status_msg[0] = '\0';
    g_pad.status_msg_until_ms = 0;
    g_pad.last_width = 0;
    g_pad.last_height = 0;
    g_pad.needs_layout_update = 0;
    g_pad.tb_hover = -1;
    g_pad.tb_pressed = -1;

    win_params_t wp;
    wp.title = "PozPad";
    wp.x = 100;
    wp.y = 80;
    wp.width = 700;
    wp.height = 500;
    wp.flags = WINDOW_CLOSABLE | WINDOW_MOVABLE | WINDOW_RESIZABLE |
               WINDOW_HAS_TITLE | WINDOW_MINIMIZABLE | WINDOW_MAXIMIZABLE;

    g_pad.window_id = pozitron_create_window(&wp);
    if (g_pad.window_id < 0) {
        pozitron_write("[pad] window create failed\n");
        pozitron_exit(1);
    }
    if (pozitron_enable_canvas(g_pad.window_id) != 0) {
        pozitron_write("[pad] canvas enable failed\n");
        pozitron_close_window(g_pad.window_id);
        pozitron_exit(1);
    }
    pozitron_enable_input(g_pad.window_id, 1);

    window_info_t info;
    if (pozitron_get_window_info(g_pad.window_id, &info) == 0) {
        g_pad.width = info.width;
        g_pad.height = info.height;
        g_pad.client_width = info.client_width;
        g_pad.client_height = info.client_height;
        g_pad.title_height = info.title_height;
        g_pad.last_width = info.width;
        g_pad.last_height = info.height;
    } else {
        g_pad.width = 700;
        g_pad.height = 500;
        g_pad.client_width = 700;
        g_pad.client_height = 480;
        g_pad.title_height = 20;
        g_pad.last_width = 700;
        g_pad.last_height = 500;
    }

    if (pad_realloc_fb(g_pad.client_width, g_pad.client_height) != 0) {
        pozitron_write("[pad] framebuffer alloc failed\n");
        pozitron_close_window(g_pad.window_id);
        pozitron_exit(1);
    }

    pad_font_line_height();

    if (argc >= 2 && argv && argv[1] && argv[1][0]) {
        if (pad_load_file(argv[1]) != 0) {
            pozitron_write("[pad] load failed, empty buffer\n");
            pad_init_empty();
        }
    } else {
        pad_init_empty();
    }

    pad_update_title();
    render_pad();

    int running = 1;
    uint32_t resize_check_counter = 0;

    while (running) {
        int need_redraw = 0;

        resize_check_counter++;
        if (resize_check_counter >= 3) {
            resize_check_counter = 0;
            check_window_resize();
            if (g_pad.needs_layout_update) {
                g_pad.needs_layout_update = 0;
                need_redraw = 1;
            }
        }

        {
            uint32_t now = g_frame_counter * FRAME_MS;
            if (now - g_pad.last_cursor_toggle_ms >= CURSOR_BLINK_MS) {
                g_pad.cursor_visible = !g_pad.cursor_visible;
                g_pad.last_cursor_toggle_ms = now;
                need_redraw = 1;
            }
            if (g_pad.status_msg[0] != '\0' &&
                (int32_t)(now - g_pad.status_msg_until_ms) >= 0) {
                g_pad.status_msg[0] = '\0';
                need_redraw = 1;
            }
        }

        input_event_t ie;
        while (pozitron_poll_input(g_pad.window_id, &ie)) {
            if (ie.type == POZ_EVENT_MOUSE_MOVE) {
                if (g_pad.dragging) {
                    if (pozitron_left_button(ie.mouse.buttons)) {
                        pad_drag_update(ie.mouse.x, ie.mouse.y);
                        need_redraw = 1;
                    } else {
                        pad_drag_end();
                        need_redraw = 1;
                    }
                } else {
                    int th = tb_hit(ie.mouse.x, ie.mouse.y);
                    if (th != g_pad.tb_hover) {
                        g_pad.tb_hover = th;
                        need_redraw = 1;
                    }
                }
            }
            else if (ie.type == POZ_EVENT_MOUSE_BUTTON) {
                if (pozitron_left_button(ie.mouse.buttons)) {
                    int th = tb_hit(ie.mouse.x, ie.mouse.y);
                    if (th >= 0) {
                        g_pad.tb_pressed = th;
                        need_redraw = 1;
                    } else {
                        pad_drag_begin(ie.mouse.x, ie.mouse.y);
                        need_redraw = 1;
                    }
                } else {
                    if (g_pad.tb_pressed >= 0) {
                        int id = g_pad.tb_pressed;
                        g_pad.tb_pressed = -1;
                        int th = tb_hit(ie.mouse.x, ie.mouse.y);
                        if (th == id) {
                            pad_toolbar_action(id, g_pad.window_id);
                        }
                        need_redraw = 1;
                    } else {
                        pad_drag_end();
                        need_redraw = 1;
                    }
                }
            }
            else if (ie.type == POZ_EVENT_KEY_DOWN) {
                uint8_t  code = ie.key.scancode;
                uint8_t  mods = ie.key.modifiers;
                uint32_t cp   = ie.key.codepoint;

                int shift = (mods & POZ_MOD_SHIFT) ? 1 : 0;
                int ctrl  = (mods & POZ_MOD_CTRL) ? 1 : 0;

                if (code == POZ_KEY_O && ctrl) {
                    pad_do_open(g_pad.window_id);
                    need_redraw = 1;
                    continue;
                }

                if (code == POZ_KEY_S && ctrl) {
                    if (shift) {
                        pad_do_save_as(g_pad.window_id);
                    } else {
                        pad_do_save(g_pad.window_id);
                    }
                    need_redraw = 1;
                    continue;
                }

                if (code == POZ_KEY_N && ctrl) {
                    pad_do_new(g_pad.window_id);
                    need_redraw = 1;
                    continue;
                }

                if (code == POZ_KEY_A && ctrl) {
                    pad_select_all();
                    need_redraw = 1;
                    continue;
                }
                if (code == POZ_KEY_C && ctrl) {
                    pad_copy_selection_to_clipboard(0);
                    need_redraw = 1;
                    continue;
                }
                if (code == POZ_KEY_X && ctrl) {
                    pad_copy_selection_to_clipboard(1);
                    need_redraw = 1;
                    continue;
                }
                if (code == POZ_KEY_V && ctrl) {
                    pad_paste_from_clipboard();
                    need_redraw = 1;
                    continue;
                }

                if (code == POZ_KEY_ESC) {
                    if (g_pad.has_selection) {
                        pad_clear_selection();
                        need_redraw = 1;
                    }
                    continue;
                }

                if (code == POZ_KEY_ENTER) {
                    pad_newline();
                    pad_scroll_follow();
                    need_redraw = 1;
                    continue;
                }
                if (code == POZ_KEY_BACKSPACE) {
                    pad_backspace();
                    pad_scroll_follow();
                    need_redraw = 1;
                    continue;
                }
                if (code == POZ_KEY_TAB) {
                    pad_insert_utf8("    ", 4);
                    pad_scroll_follow();
                    need_redraw = 1;
                    continue;
                }
                if (code == POZ_KEY_UP) {
                    pad_move_up(shift);
                    pad_scroll_follow();
                    need_redraw = 1;
                    continue;
                }
                if (code == POZ_KEY_DOWN) {
                    pad_move_down(shift);
                    pad_scroll_follow();
                    need_redraw = 1;
                    continue;
                }
                if (code == POZ_KEY_LEFT) {
                    pad_move_left(shift);
                    pad_scroll_follow();
                    need_redraw = 1;
                    continue;
                }
                if (code == POZ_KEY_RIGHT) {
                    pad_move_right(shift);
                    pad_scroll_follow();
                    need_redraw = 1;
                    continue;
                }

                if (code == POZ_KEY_HOME) {
                    pad_move_home(shift);
                    pad_scroll_follow();
                    need_redraw = 1;
                    continue;
                }
                if (code == POZ_KEY_END) {
                    pad_move_end(shift);
                    pad_scroll_follow();
                    need_redraw = 1;
                    continue;
                }

                if (code == POZ_KEY_PAGEUP) {
                    int vis = visible_lines();
                    int cur_px = pad_advance_prefix(g_pad.lines[g_pad.cursor_row],
                                                    pad_clamp_byte_col((uint32_t)g_pad.cursor_row, g_pad.cursor_col));
                    if (g_pad.cursor_row >= vis) g_pad.cursor_row -= vis;
                    else g_pad.cursor_row = 0;
                    g_pad.cursor_col = pad_px_to_byte_col_on_row((uint32_t)g_pad.cursor_row, cur_px);
                    g_pad.scroll_row -= vis;
                    if (g_pad.scroll_row < 0) g_pad.scroll_row = 0;
                    pad_clear_selection();
                    pad_scroll_follow();
                    need_redraw = 1;
                    continue;
                }
                if (code == POZ_KEY_PAGEDOWN) {
                    int vis = visible_lines();
                    int cur_px = pad_advance_prefix(g_pad.lines[g_pad.cursor_row],
                                                    pad_clamp_byte_col((uint32_t)g_pad.cursor_row, g_pad.cursor_col));
                    g_pad.cursor_row += vis;
                    if ((uint32_t)g_pad.cursor_row >= g_pad.line_count)
                        g_pad.cursor_row = (int)g_pad.line_count - 1;
                    g_pad.cursor_col = pad_px_to_byte_col_on_row((uint32_t)g_pad.cursor_row, cur_px);
                    g_pad.scroll_row += vis;
                    pad_clear_selection();
                    pad_scroll_follow();
                    need_redraw = 1;
                    continue;
                }

                if (!ctrl && cp >= 0x20 && cp != 0x7F) {
                    char bytes[4];
                    int n = pad_utf8_encode(cp, bytes);
                    if (n > 0) {
                        pad_insert_utf8(bytes, n);
                    }
                    pad_scroll_follow();
                    need_redraw = 1;
                    continue;
                }
            }
        }

        event_t ev;
        while (pozitron_poll_event(g_pad.window_id, &ev)) {
            if (ev.type == POZ_EVENT_WINDOW_CLOSE_REQUEST ||
                ev.type == POZ_EVENT_BUTTON_CLICK) {
                if (g_pad.modified) {
                    int ok = poz_dialog_confirm(g_pad.window_id,
                            "PozPad", "Discard unsaved changes?",
                            POZ_MSG_WARNING);
                    if (!ok) {
                        continue;
                    }
                }
                running = 0;
                break;
            }
        }
        if (!running) break;

        if (need_redraw) render_pad();

        g_frame_counter++;
        pozitron_msleep(FRAME_MS);
    }

    pad_free_all();
    for (uint32_t i = 0; i < g_glyph_count; i++) {
        if (g_glyphs[i].px) pad_free(g_glyphs[i].px);
    }
    g_glyph_count = 0;
    if (g_fb) { pad_free(g_fb); g_fb = NULL; }

    pozitron_write("[pad] closing\n");
    pozitron_close_window(g_pad.window_id);
    pozitron_exit(0);
    return 0;
}