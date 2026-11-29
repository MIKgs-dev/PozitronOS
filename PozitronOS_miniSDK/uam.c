#include "pozitron.h"
#include "pozlib.h"
#include "pozbmpimg.h"
#include "pozdialog.h"
#include <stdint.h>
#include <stddef.h>

#define UAM_FRAME_MS        16

#define UAM_PATH_MAX        512
#define UAM_NAME_MAX        64
#define UAM_PASS_MAX        128
#define UAM_HINT_MAX        256

#define DEF_W               720
#define DEF_H               480

#define ICON_SIZE           64

#define UAM_FONT_PX         12
#define UAM_GLYPH_CACHE_CAP 512

static const uint32_t C_BG        = 0xE8E8E8;
static const uint32_t C_PANEL     = 0xF4F4F4;
static const uint32_t C_BORDER    = 0x808080;
static const uint32_t C_TEXT      = 0x202020;
static const uint32_t C_TEXT_DIM  = 0x707070;
static const uint32_t C_HEADER    = 0xE0E0E0;
static const uint32_t C_ROW_ALT   = 0xEEEEEE;
static const uint32_t C_INPUT_BG  = 0xFFFFFF;
static const uint32_t C_INPUT_BOR = 0x606060;
static const uint32_t C_CURSOR    = 0x000000;
static const uint32_t C_DANGER    = 0xC04040;
static const uint32_t C_AVATAR_BG = 0xD0D0D0;

typedef struct {
    uint32_t  cp;
    int32_t   w;
    int32_t   h;
    int32_t   advance;
    uint32_t* px;
    uint8_t   valid;
    uint8_t   has_px;
} uam_glyph_t;

static uam_glyph_t g_uam_glyphs[UAM_GLYPH_CACHE_CAP];
static uint32_t    g_uam_glyph_count = 0;
static int32_t     g_uam_line_h = 0;
static int32_t     g_uam_space_w = 0;

static gui_theme_t g_ui_theme;
static int g_theme_watch_id = -1;
static char g_theme_conf_path[256];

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
    if (pozitron_get_theme(&g_ui_theme) != 0) theme_fallback_defaults(&g_ui_theme);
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

static void build_theme_path(void) {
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
        poz_strcpy(g_theme_conf_path, "/PozitronOS/Sys32/confs/colors.conf");
    }
}

typedef enum {
    ROLE_USER  = 0,
    ROLE_ADMIN = 1,
    ROLE_GUEST = 2
} role_enum_t;

static uint32_t role_to_uid(role_enum_t r) {
    switch (r) {
        case ROLE_ADMIN: return POZ_AUTH_ROLE_ADMIN;
        case ROLE_GUEST: return POZ_AUTH_ROLE_GUEST;
        default:         return POZ_AUTH_ROLE_USER;
    }
}

static role_enum_t uid_to_role(uint32_t uid) {
    if (uid == POZ_AUTH_ROLE_ADMIN) return ROLE_ADMIN;
    if (uid == POZ_AUTH_ROLE_GUEST) return ROLE_GUEST;
    return ROLE_USER;
}

static const char* role_name(role_enum_t r) {
    switch (r) {
        case ROLE_ADMIN: return "admin";
        case ROLE_GUEST: return "guest";
        default:         return "user";
    }
}

typedef enum {
    SCREEN_LIST = 0,
    SCREEN_NEW,
    SCREEN_PROPS,
    SCREEN_PASSWORD,
    SCREEN_AVATAR
} screen_enum_t;

typedef struct {
    int window_id;
    uint32_t width, height, title_height;
    uint32_t client_width, client_height;

    screen_enum_t screen;

    int    me_uid;
    char   me_username[UAM_NAME_MAX];

    poz_auth_user_t users[64];
    int    user_count;
    int    sel_index;
    int    hover_row;
    int    scroll_offset;

    char   new_username[UAM_NAME_MAX];
    int    new_username_len;
    int    new_username_cur;
    char   new_password[UAM_PASS_MAX];
    int    new_password_len;
    int    new_password_cur;
    char   new_confirm[UAM_PASS_MAX];
    int    new_confirm_len;
    int    new_confirm_cur;
    char   new_hint[UAM_HINT_MAX];
    int    new_hint_len;
    int    new_hint_cur;
    role_enum_t new_role;
    int    new_focus;
    int    new_err;

    char   pwd_old[UAM_PASS_MAX];
    int    pwd_old_len, pwd_old_cur;
    char   pwd_new[UAM_PASS_MAX];
    int    pwd_new_len, pwd_new_cur;
    char   pwd_confirm[UAM_PASS_MAX];
    int    pwd_confirm_len, pwd_confirm_cur;
    int    pwd_focus;
    int    pwd_err;
    int    pwd_need_old;

    pozbmp_t* avatar_img;

    char   props_rename[UAM_NAME_MAX];
    int    props_rename_len, props_rename_cur;
    int    props_rename_focus;
    role_enum_t props_role;
    int    props_err;
    int    props_autologin;

    uint32_t last_w, last_h;
    int    needs_redraw;
} uam_state_t;

static uam_state_t g;

static uint32_t* g_fb = NULL;
static uint32_t  g_fb_w = 0, g_fb_h = 0;

static int uam_realloc_fb(uint32_t w, uint32_t h) {
    if (w == 0 || h == 0 || w > 0x4000 || h > 0x4000) return -1;
    if (g_fb && w == g_fb_w && h == g_fb_h) return 0;
    uint32_t* nf = (uint32_t*)pozitron_malloc(w * h * sizeof(uint32_t));
    if (!nf) return -1;
    if (g_fb) pozitron_free(g_fb);
    g_fb = nf;
    g_fb_w = w;
    g_fb_h = h;
    return 0;
}

static inline uint32_t* fb_row(int y) { return g_fb + y * g_fb_w; }

static void d_rect(int x, int y, int w, int h, uint32_t color) {
    if (!g_fb) return;
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > (int)g_fb_w)  w = (int)g_fb_w  - x;
    if (y + h > (int)g_fb_h)  h = (int)g_fb_h  - y;
    if (w <= 0 || h <= 0) return;
    for (int r = 0; r < h; r++) {
        uint32_t* p = fb_row(y + r) + x;
        for (int cc = 0; cc < w; cc++) p[cc] = color;
    }
}

static void d_outline(int x, int y, int w, int h, uint32_t color) {
    d_rect(x, y, w, 1, color);
    d_rect(x, y + h - 1, w, 1, color);
    d_rect(x, y, 1, h, color);
    d_rect(x + w - 1, y, 1, h, color);
}

static int uam_utf8_decode_one(const char* s, uint32_t* out_cp, int* out_len) {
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

static int uam_utf8_encode(uint32_t cp, char out[4]) {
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

static inline uint32_t uam_pixel_coverage(uint32_t s) {
    uint32_t a = (s >> 24) & 0xFF;
    uint32_t r = (s >> 16) & 0xFF;
    uint32_t g = (s >>  8) & 0xFF;
    uint32_t b = (s      ) & 0xFF;
    uint32_t lum = r;
    if (g > lum) lum = g;
    if (b > lum) lum = b;
    return (a > lum) ? a : lum;
}

static uam_glyph_t* uam_glyph_lookup(uint32_t cp, int create) {
    for (uint32_t i = 0; i < g_uam_glyph_count; i++) {
        if (g_uam_glyphs[i].valid && g_uam_glyphs[i].cp == cp) return &g_uam_glyphs[i];
    }
    if (!create || g_uam_glyph_count >= UAM_GLYPH_CACHE_CAP) return NULL;

    char utf8[8];
    int n = uam_utf8_encode(cp, utf8);
    if (n <= 0) return NULL;
    utf8[n] = '\0';

    font_measure_t m;
    if (pozitron_font_measure(utf8, UAM_FONT_PX, &m) != 0 || m.width <= 0 || m.height <= 0) {
        return NULL;
    }

    uam_glyph_t* gl = &g_uam_glyphs[g_uam_glyph_count];
    poz_memset(gl, 0, sizeof(*gl));
    gl->cp = cp;
    gl->w = m.width;
    gl->h = m.height;
    gl->advance = m.width;

    uint32_t total = (uint32_t)gl->w * (uint32_t)gl->h;
    gl->px = (uint32_t*)pozitron_malloc(total * sizeof(uint32_t));
    if (gl->px) {
        for (uint32_t i = 0; i < total; i++) gl->px[i] = 0;
        if (pozitron_font_render_rgba(utf8, UAM_FONT_PX, 0x00FFFFFFu, 0x00000000u, gl->px) == 0) {
            gl->has_px = 1;
        } else {
            pozitron_free(gl->px);
            gl->px = NULL;
        }
    }

    gl->valid = 1;
    g_uam_glyph_count++;
    return gl;
}

static int32_t uam_font_line_height(void) {
    if (g_uam_line_h > 0) return g_uam_line_h;
    font_measure_t m;
    if (pozitron_font_measure("Ag", UAM_FONT_PX, &m) == 0 && m.height > 0) {
        g_uam_line_h = m.height;
    } else {
        g_uam_line_h = UAM_FONT_PX + 2;
    }
    if (g_uam_space_w <= 0) {
        uam_glyph_t* sp = uam_glyph_lookup(' ', 1);
        g_uam_space_w = (sp && sp->advance > 0) ? sp->advance : (UAM_FONT_PX / 2);
        if (g_uam_space_w <= 0) g_uam_space_w = 4;
    }
    return g_uam_line_h;
}

static int32_t uam_font_space_width(void) {
    if (g_uam_space_w > 0) return g_uam_space_w;
    uam_font_line_height();
    return g_uam_space_w > 0 ? g_uam_space_w : 4;
}

static int uam_text_prefix_width(const char* s, int max_bytes, int max_chars) {
    if (!s) return 0;
    int total = 0;
    int pos = 0;
    int cnt = 0;
    while (s[pos] && (max_bytes < 0 || pos < max_bytes) && (max_chars < 0 || cnt < max_chars)) {
        uint32_t cp;
        int n;
        if (uam_utf8_decode_one(s + pos, &cp, &n) <= 0 || n <= 0) break;
        if (max_bytes >= 0 && pos + n > max_bytes) break;
        uam_glyph_t* gl = uam_glyph_lookup(cp, 1);
        total += (gl && gl->advance > 0) ? gl->advance : uam_font_space_width();
        pos += n;
        cnt++;
    }
    return total;
}

static int uam_text_width(const char* s, int max_chars) {
    return uam_text_prefix_width(s, -1, max_chars);
}

static void uam_free_glyph_cache(void) {
    for (uint32_t i = 0; i < g_uam_glyph_count; i++) {
        if (g_uam_glyphs[i].px) {
            pozitron_free(g_uam_glyphs[i].px);
            g_uam_glyphs[i].px = NULL;
        }
        g_uam_glyphs[i].valid = 0;
        g_uam_glyphs[i].has_px = 0;
    }
    g_uam_glyph_count = 0;
}

static void d_glyph(int x, int y, uint32_t cp, uint32_t color) {
    if (!g_fb) return;
    uam_glyph_t* gl = uam_glyph_lookup(cp, 1);
    if (!gl || !gl->valid || !gl->has_px || !gl->px) return;

    int lh = uam_font_line_height();
    int sy_off = (gl->h < lh) ? (lh - gl->h) : 0;

    uint32_t cr = (color >> 16) & 0xFF;
    uint32_t cg = (color >>  8) & 0xFF;
    uint32_t cb = (color      ) & 0xFF;

    for (int py = 0; py < gl->h; py++) {
        int yy = y + sy_off + py;
        if (yy < 0 || yy >= (int)g_fb_h) continue;
        uint32_t* dst = fb_row(yy);
        const uint32_t* src = gl->px + py * gl->w;
        for (int px = 0; px < gl->w; px++) {
            int xx = x + px;
            if (xx < 0 || xx >= (int)g_fb_w) continue;
            uint32_t a = uam_pixel_coverage(src[px]);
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

static void d_str(int x, int y, const char* s, uint32_t color, int maxc) {
    if (!s) return;
    int cx = x;
    int pos = 0;
    int cnt = 0;
    while (s[pos] && (maxc < 0 || cnt < maxc)) {
        uint32_t cp;
        int n;
        if (uam_utf8_decode_one(s + pos, &cp, &n) <= 0 || n <= 0) break;
        d_glyph(cx, y, cp, color);
        uam_glyph_t* gl = uam_glyph_lookup(cp, 1);
        cx += (gl && gl->advance > 0) ? gl->advance : uam_font_space_width();
        pos += n;
        cnt++;
    }
}

static int inside(int px, int py, int x, int y, int w, int h) {
    return px >= x && px < x + w && py >= y && py < y + h;
}

static void draw_button(int x, int y, int w, int h, const char* label,
                        int hover, int pressed, int disabled, uint32_t fg) {
    uint32_t bg;
    if (disabled)      bg = g_ui_theme.window_button;
    else if (pressed)  bg = g_ui_theme.window_button_pressed;
    else if (hover)    bg = g_ui_theme.window_button_hover;
    else               bg = g_ui_theme.window_button;
    d_rect(x, y, w, h, bg);
    d_outline(x, y, w, h, C_BORDER);
    int lh = uam_font_line_height();
    int lw = uam_text_width(label, -1);
    int lx = x + (w - lw) / 2;
    if (lx < x + 2) lx = x + 2;
    int ly = y + (h - lh) / 2;
    if (ly < y + 1) ly = y + 1;
    d_str(lx, ly, label, disabled ? C_TEXT_DIM : fg, -1);
}

static void draw_input(int x, int y, int w, int h,
                       const char* buf, int len, int cur, int focus, int show_cur) {
    d_rect(x, y, w, h, C_INPUT_BG);
    d_outline(x, y, w, h, focus ? g_ui_theme.accent : C_INPUT_BOR);

    int lh = uam_font_line_height();
    int inner_w = w - 8;
    if (inner_w < 4) inner_w = 4;
    if (cur < 0) cur = 0;
    if (cur > len) cur = len;

    int cur_px = uam_text_prefix_width(buf, cur, -1);
    int scroll_px = 0;
    if (cur_px > inner_w) scroll_px = cur_px - inner_w;

    int tx = x + 4 - scroll_px;
    int ty = y + (h - lh) / 2;
    if (ty < y + 1) ty = y + 1;

    d_str(tx, ty, buf, C_TEXT, -1);

    if (focus && show_cur) {
        int cx = x + 4 + (cur_px - scroll_px);
        if (cx >= x + 2 && cx < x + w - 2) {
            d_rect(cx, y + 3, 1, h - 6, C_CURSOR);
        }
    }
}

static void draw_checkbox(int x, int y, const char* label, int checked, int enabled) {
    d_rect(x, y, 16, 16, C_INPUT_BG);
    d_outline(x, y, 16, 16, enabled ? C_INPUT_BOR : C_TEXT_DIM);
    if (checked) {
        d_rect(x + 3, y + 3, 10, 10, g_ui_theme.checkbox_checked);
    }
    int lh = uam_font_line_height();
    d_str(x + 22, y + (16 - lh) / 2, label, enabled ? C_TEXT : C_TEXT_DIM, -1);
}

static void input_insert(char* buf, int* len, int* cur, int cap, char c) {
    if (*len >= cap - 1) return;
    for (int i = *len; i > *cur; i--) buf[i] = buf[i - 1];
    buf[*cur] = c;
    (*len)++;
    (*cur)++;
    buf[*len] = '\0';
}

static void input_insert_codepoint(char* buf, int* len, int* cur, int cap, uint32_t cp) {
    char bytes[4];
    int n = poz_utf8_encode(cp, bytes);
    if (n <= 0) return;
    if (*len + n >= cap) return;
    for (int b = 0; b < n; b++) {
        input_insert(buf, len, cur, cap, bytes[b]);
    }
}

static void input_backspace(char* buf, int* len, int* cur) {
    if (*cur <= 0) return;
    for (int i = *cur - 1; i < *len - 1; i++) buf[i] = buf[i + 1];
    (*len)--;
    (*cur)--;
    buf[*len] = '\0';
}

static void reload_users(void) {
    g.user_count = 0;
    g.sel_index = -1;
    g.scroll_offset = 0;
    for (int i = 0; i < 64; i++) {
        poz_auth_user_t u;
        if (pozitron_auth_get_user_list(i, &u) != 0) break;
        g.users[g.user_count++] = u;
    }
    if (g.user_count > 0) g.sel_index = 0;
}

static void load_avatar_for_selected(void) {
    if (g.avatar_img) { pozbmp_free(g.avatar_img); g.avatar_img = NULL; }
    if (g.sel_index < 0 || g.sel_index >= g.user_count) return;
    poz_auth_user_t* u = &g.users[g.sel_index];

    char path[UAM_PATH_MAX];
    poz_strcpy(path, u->home);
    poz_strcat(path, "/avatar.bmp");

    vfs_stat_t st;
    if (pozitron_vfs_stat(path, &st) == 0) {
        g.avatar_img = pozbmp_load(path);
    }
}

static void load_default_avatar(void) {
    if (g.avatar_img) { pozbmp_free(g.avatar_img); g.avatar_img = NULL; }
    g.avatar_img = pozbmp_load("/PozitronOS/SysFiles/icons/user_default_icon.bmp");
}

static void draw_avatar_preview(int x, int y) {
    d_rect(x, y, ICON_SIZE, ICON_SIZE, C_AVATAR_BG);
    if (g.avatar_img && g.avatar_img->pixels) {
        pozbmp_draw(g.avatar_img, g_fb, (int)g_fb_w, (int)g_fb_h, x, y, ICON_SIZE);
    }
    d_outline(x, y, ICON_SIZE, ICON_SIZE, C_BORDER);
}

static void draw_toolbar(void) {
    d_rect(0, 0, (int)g_fb_w, 32, C_PANEL);
    d_outline(0, 0, (int)g_fb_w, 32, C_BORDER);

    int can_create = (g.me_uid == 0 || g.me_uid == POZ_AUTH_ROLE_ADMIN);

    draw_button(8, 4, 90, 24, "Refresh", 0, 0, 0, C_TEXT);
    draw_button(104, 4, 110, 24, "New User", 0, 0, !can_create, C_TEXT);

    const char* title = "User Account Manager";
    int lh = uam_font_line_height();
    int tw = uam_text_width(title, -1);
    d_str((int)g_fb_w - tw - 12, (32 - lh) / 2, title, C_TEXT_DIM, -1);
}

static int list_top(void) { return 36; }
static int list_bottom(void) { return (int)g_fb_h - 92; }
static int row_h(void) { return 24; }

static void draw_list(void) {
    int top = list_top();
    int bot = list_bottom();
    int x = 8;
    int w = (int)g_fb_w - 16;
    int lh = uam_font_line_height();

    d_rect(x, top, w, 22, C_HEADER);
    d_outline(x, top, w, 22, C_BORDER);
    int hy = top + (22 - lh) / 2;
    d_str(x + 8,        hy, "Name", C_TEXT, -1);
    d_str(x + w - 280,  hy, "UID", C_TEXT, -1);
    d_str(x + w - 220,  hy, "Role", C_TEXT, -1);
    d_str(x + w - 140,  hy, "Status", C_TEXT, -1);
    d_str(x + w - 60,   hy, "Auto", C_TEXT, -1);

    int rows_h = bot - (top + 22) - 4;
    int rows = rows_h / row_h();
    if (rows < 1) rows = 1;

    if (g.sel_index >= 0) {
        if (g.sel_index < g.scroll_offset) g.scroll_offset = g.sel_index;
        else if (g.sel_index >= g.scroll_offset + rows) g.scroll_offset = g.sel_index - rows + 1;
    }
    if (g.scroll_offset < 0) g.scroll_offset = 0;
    int max_off = g.user_count - rows;
    if (max_off < 0) max_off = 0;
    if (g.scroll_offset > max_off) g.scroll_offset = max_off;

    d_rect(x, top + 22, w, rows_h, g_ui_theme.list_bg);
    d_outline(x, top + 22, w, rows_h, C_BORDER);

    for (int i = 0; i < rows; i++) {
        int idx = g.scroll_offset + i;
        if (idx >= g.user_count) break;
        poz_auth_user_t* u = &g.users[idx];
        int ry = top + 22 + i * row_h();
        int ty = ry + (row_h() - lh) / 2;

        uint32_t bg = (idx & 1) ? C_ROW_ALT : g_ui_theme.list_bg;
        uint32_t fg = g_ui_theme.list_text;
        if (idx == g.sel_index) { bg = g_ui_theme.list_selected; fg = 0xFFFFFF; }
        else if (idx == g.hover_row) { bg = g_ui_theme.list_hover; }

        d_rect(x + 1, ry + 1, w - 2, row_h() - 2, bg);

        d_str(x + 8, ty, u->username, fg, 24);

        char nbuf[16];
        pozitron_itoa((int)u->uid, nbuf, 10);
        d_str(x + w - 280, ty, nbuf, fg, -1);

        d_str(x + w - 220, ty, role_name(uid_to_role(u->uid)), fg, -1);

        const char* st = u->locked ? "locked" : (u->disabled ? "disabled" : "active");
        d_str(x + w - 140, ty, st, fg, -1);

        d_str(x + w - 60, ty, u->autologin ? "yes" : "no", fg, -1);
    }

    if (g.user_count > rows) {
        int sb_x = x + w - 8;
        int sb_y = top + 22;
        int sb_h = rows_h;
        d_rect(sb_x, sb_y, 8, sb_h, g_ui_theme.scrollbar_track);
        int thumb_h = sb_h * rows / g.user_count;
        if (thumb_h < 16) thumb_h = 16;
        int thumb_y = sb_y;
        if (max_off > 0) thumb_y = sb_y + (sb_h - thumb_h) * g.scroll_offset / max_off;
        d_rect(sb_x + 1, thumb_y, 6, thumb_h, g_ui_theme.scrollbar_handle);
    }
}

static int is_self(poz_auth_user_t* u) {
    if (!u) return 0;
    return poz_strcmp(u->username, g.me_username) == 0;
}

static int can_delete_user(poz_auth_user_t* u) {
    if (!u) return 0;
    if (u->uid == 0) return 0;
    if (g.me_uid == 0) return 1;
    if (g.me_uid == POZ_AUTH_ROLE_ADMIN) {
        if (u->uid == POZ_AUTH_ROLE_ADMIN) return 0;
        return 1;
    }
    if (g.me_uid == POZ_AUTH_ROLE_GUEST) return is_self(u) ? 1 : 0;
    return 0;
}

static int can_change_password(poz_auth_user_t* u) {
    if (!u) return 0;
    if (u->uid == 0) return 0;
    if (g.me_uid == 0) return 1;
    if (is_self(u)) return 1;
    if (g.me_uid == POZ_AUTH_ROLE_ADMIN) {
        if (u->uid == POZ_AUTH_ROLE_ADMIN) return 0;
        return 1;
    }
    return 0;
}

static int can_change_avatar(poz_auth_user_t* u) {
    if (!u) return 0;
    if (u->uid == 0) return 0;
    if (g.me_uid == 0) return 1;
    if (is_self(u)) return 1;
    if (g.me_uid == POZ_AUTH_ROLE_ADMIN) {
        if (u->uid == POZ_AUTH_ROLE_ADMIN) return 0;
        return 1;
    }
    return 0;
}

static int can_edit_props(poz_auth_user_t* u) {
    if (!u) return 0;
    if (u->uid == 0) return 0;
    if (g.me_uid == 0) return 1;
    if (is_self(u)) return 1;
    if (g.me_uid == POZ_AUTH_ROLE_ADMIN) {
        if (u->uid == POZ_AUTH_ROLE_ADMIN) return 0;
        return 1;
    }
    return 0;
}

static void draw_action_bar(void) {
    int y = (int)g_fb_h - 88;
    int h = 80;
    d_rect(0, y, (int)g_fb_w, h, C_PANEL);
    d_outline(0, y, (int)g_fb_w, h, C_BORDER);

    if (g.sel_index < 0 || g.sel_index >= g.user_count) {
        d_str(12, y + 12, "No user selected", C_TEXT_DIM, -1);
        return;
    }
    poz_auth_user_t* u = &g.users[g.sel_index];
    int can_props = can_edit_props(u);
    int can_pw = can_change_password(u);
    int can_av = can_change_avatar(u);
    int can_del = can_delete_user(u);

    char line[256];
    poz_strcpy(line, "Selected: ");
    poz_strcat(line, u->username);
    poz_strcat(line, "  (uid=");
    char nbuf[16];
    pozitron_itoa((int)u->uid, nbuf, 10);
    poz_strcat(line, nbuf);
    poz_strcat(line, ", ");
    poz_strcat(line, role_name(uid_to_role(u->uid)));
    poz_strcat(line, ")");
    d_str(12, y + 6, line, C_TEXT, -1);

    int bx = 8;
    draw_button(bx, y + 30, 80, 24, "Props", 0, 0, !can_props, C_TEXT);
    bx += 86;
    draw_button(bx, y + 30, 90, 24, "Password", 0, 0, !can_pw, C_TEXT);
    bx += 96;
    draw_button(bx, y + 30, 84, 24, "Avatar", 0, 0, !can_av, C_TEXT);
    bx += 90;
    draw_button(bx, y + 30, 90, 24, "Delete", 0, 0, !can_del, C_TEXT);
}

static void draw_list_screen(void) {
    d_rect(0, 0, (int)g_fb_w, (int)g_fb_h, C_BG);
    draw_toolbar();
    draw_list();
    draw_action_bar();
}

static void draw_new_screen(void) {
    d_rect(0, 0, (int)g_fb_w, (int)g_fb_h, C_BG);

    d_str(12, 10, "New User", C_TEXT, -1);
    d_rect(8, 26, (int)g_fb_w - 16, 1, C_BORDER);

    int lx = 12;
    int fy = 50;

    d_str(lx, fy, "Username:", C_TEXT, -1);
    draw_input(lx + 100, fy - 4, 300, 22, g.new_username, g.new_username_len,
               g.new_username_cur, g.new_focus == 0, 1);
    fy += 30;

    d_str(lx, fy, "Password:", C_TEXT, -1);
    draw_input(lx + 100, fy - 4, 300, 22, g.new_password, g.new_password_len,
               g.new_password_cur, g.new_focus == 1, 1);
    fy += 30;

    d_str(lx, fy, "Confirm:", C_TEXT, -1);
    draw_input(lx + 100, fy - 4, 300, 22, g.new_confirm, g.new_confirm_len,
               g.new_confirm_cur, g.new_focus == 2, 1);
    fy += 30;

    d_str(lx, fy, "Hint:", C_TEXT, -1);
    draw_input(lx + 100, fy - 4, 300, 22, g.new_hint, g.new_hint_len,
               g.new_hint_cur, g.new_focus == 3, 1);
    fy += 30;

    d_str(lx, fy, "Role:", C_TEXT, -1);
    draw_button(lx + 100, fy - 4, 120, 22, role_name(g.new_role), 0, 0, 0, C_TEXT);
    fy += 34;

    if (g.new_err) d_str(lx, fy, "Check username and passwords match", C_DANGER, -1);

    draw_button(12, (int)g_fb_h - 34, 90, 24, "Cancel", 0, 0, 0, C_TEXT);
    draw_button((int)g_fb_w - 102, (int)g_fb_h - 34, 90, 24, "Create", 0, 0, 0, C_TEXT);
}

static void draw_props_screen(void) {
    d_rect(0, 0, (int)g_fb_w, (int)g_fb_h, C_BG);

    if (g.sel_index < 0 || g.sel_index >= g.user_count) {
        d_str(12, 12, "No user", C_TEXT, -1);
        draw_button(12, (int)g_fb_h - 34, 90, 24, "Back", 0, 0, 0, C_TEXT);
        return;
    }
    poz_auth_user_t* u = &g.users[g.sel_index];
    int self = is_self(u);

    d_str(12, 10, "Properties", C_TEXT, -1);
    d_rect(8, 26, (int)g_fb_w - 16, 1, C_BORDER);

    int lx = 12;
    int fy = 46;

    d_str(lx, fy, "Username:", C_TEXT, -1);
    draw_input(lx + 100, fy - 4, 300, 22, g.props_rename, g.props_rename_len,
               g.props_rename_cur, g.props_rename_focus, 1);
    fy += 32;

    d_str(lx, fy, "Role:", C_TEXT, -1);
    draw_button(lx + 100, fy - 4, 120, 22, role_name(g.props_role), 0, 0, 0, C_TEXT);
    fy += 32;

    if (self && u->password_hash[0] == '\0') {
        draw_checkbox(lx, fy, "Auto-login (no password)", g.props_autologin, 1);
    } else if (self) {
        d_str(lx, fy, "Auto-login: disabled (password set)", C_TEXT_DIM, -1);
    }
    fy += 26;

    if (g.props_err) d_str(lx, fy, "Cannot apply (hierarchy / name conflict)", C_DANGER, -1);

    draw_button(12, (int)g_fb_h - 34, 90, 24, "Back", 0, 0, 0, C_TEXT);
    draw_button(110, (int)g_fb_h - 34, 100, 24, "Password", 0, 0, 0, C_TEXT);
    draw_button(216, (int)g_fb_h - 34, 90, 24, "Avatar", 0, 0, 0, C_TEXT);
    draw_button((int)g_fb_w - 102, (int)g_fb_h - 34, 90, 24, "Apply", 0, 0, 0, C_TEXT);
}

static void draw_password_screen(void) {
    d_rect(0, 0, (int)g_fb_w, (int)g_fb_h, C_BG);

    if (g.sel_index < 0 || g.sel_index >= g.user_count) {
        draw_button(12, (int)g_fb_h - 34, 90, 24, "Back", 0, 0, 0, C_TEXT);
        return;
    }
    poz_auth_user_t* u = &g.users[g.sel_index];

    d_str(12, 10, g.pwd_need_old ? "Change Password" : "Set Password", C_TEXT, -1);
    char t[128];
    poz_strcpy(t, "User: ");
    poz_strcat(t, u->username);
    d_str(12, 24, t, C_TEXT_DIM, -1);
    d_rect(8, 38, (int)g_fb_w - 16, 1, C_BORDER);

    int lx = 12;
    int fy = 56;

    if (g.pwd_need_old) {
        d_str(lx, fy, "Old password:", C_TEXT, -1);
        draw_input(lx + 120, fy - 4, 300, 22, g.pwd_old, g.pwd_old_len,
                   g.pwd_old_cur, g.pwd_focus == 0, 1);
        fy += 30;
    }

    d_str(lx, fy, "New password:", C_TEXT, -1);
    draw_input(lx + 120, fy - 4, 300, 22, g.pwd_new, g.pwd_new_len,
               g.pwd_new_cur, g.pwd_focus == (g.pwd_need_old ? 1 : 0), 1);
    fy += 30;

    d_str(lx, fy, "Confirm:", C_TEXT, -1);
    draw_input(lx + 120, fy - 4, 300, 22, g.pwd_confirm, g.pwd_confirm_len,
               g.pwd_confirm_cur, g.pwd_focus == (g.pwd_need_old ? 2 : 1), 1);
    fy += 32;

    if (g.pwd_err) d_str(lx, fy, "Passwords mismatch or wrong old password", C_DANGER, -1);

    draw_button(12, (int)g_fb_h - 34, 90, 24, "Back", 0, 0, 0, C_TEXT);
    draw_button((int)g_fb_w - 102, (int)g_fb_h - 34, 90, 24, "Apply", 0, 0, 0, C_TEXT);
}

static void draw_avatar_screen(void) {
    d_rect(0, 0, (int)g_fb_w, (int)g_fb_h, C_BG);

    if (g.sel_index < 0 || g.sel_index >= g.user_count) {
        draw_button(12, (int)g_fb_h - 34, 90, 24, "Back", 0, 0, 0, C_TEXT);
        return;
    }
    poz_auth_user_t* u = &g.users[g.sel_index];

    d_str(12, 10, "Avatar", C_TEXT, -1);
    char t[128];
    poz_strcpy(t, "User: ");
    poz_strcat(t, u->username);
    d_str(12, 24, t, C_TEXT_DIM, -1);
    d_rect(8, 38, (int)g_fb_w - 16, 1, C_BORDER);

    int px = ((int)g_fb_w - ICON_SIZE) / 2;
    int py = 60;
    draw_avatar_preview(px, py);

    draw_button(12, (int)g_fb_h - 34, 90, 24, "Back", 0, 0, 0, C_TEXT);
    draw_button(110, (int)g_fb_h - 34, 90, 24, "Set", 0, 0, 0, C_TEXT);
    draw_button(206, (int)g_fb_h - 34, 100, 24, "Delete", 0, 0, 0, C_TEXT);
}

static void render(void) {
    if (!g_fb) return;
    switch (g.screen) {
        case SCREEN_NEW:      draw_new_screen(); break;
        case SCREEN_PROPS:    draw_props_screen(); break;
        case SCREEN_PASSWORD: draw_password_screen(); break;
        case SCREEN_AVATAR:   draw_avatar_screen(); break;
        default:              draw_list_screen(); break;
    }
    pozitron_blit(g.window_id, 0, 0, (int)g.client_width, (int)g.client_height, g_fb);
    pozitron_flush_window(g.window_id);
}

static void screen_reset_new(void) {
    g.new_username[0] = '\0'; g.new_username_len = 0; g.new_username_cur = 0;
    g.new_password[0] = '\0'; g.new_password_len = 0; g.new_password_cur = 0;
    g.new_confirm[0] = '\0'; g.new_confirm_len = 0; g.new_confirm_cur = 0;
    g.new_hint[0] = '\0'; g.new_hint_len = 0; g.new_hint_cur = 0;
    g.new_role = ROLE_USER;
    g.new_focus = 0;
    g.new_err = 0;
}

static void do_create_user(void) {
    if (poz_strcmp(g.new_password, g.new_confirm) != 0) { g.new_err = 1; return; }
    int st = pozitron_auth_create_user(g.new_username, g.new_password, g.new_hint,
                                       role_to_uid(g.new_role));
    if (st != 0) { g.new_err = 1; return; }
    reload_users();
    g.screen = SCREEN_LIST;
}

static void do_delete_selected(void) {
    if (g.sel_index < 0 || g.sel_index >= g.user_count) return;
    poz_auth_user_t* u = &g.users[g.sel_index];
    if (!can_delete_user(u)) return;

    char msg[160];
    poz_strcpy(msg, "Delete user '");
    poz_strcat(msg, u->username);
    poz_strcat(msg, "' and home directory?");

    if (!poz_dialog_confirm(g.window_id, "Confirm delete", msg, POZ_MSG_WARNING)) return;

    pozitron_auth_delete_user(u->username, 1);
    reload_users();
}

static void open_password_screen(void) {
    if (g.sel_index < 0 || g.sel_index >= g.user_count) return;
    if (!can_change_password(&g.users[g.sel_index])) return;
    poz_auth_user_t* u = &g.users[g.sel_index];

    g.pwd_need_old = (u->password_hash[0] != '\0');

    g.pwd_old[0] = '\0'; g.pwd_old_len = 0; g.pwd_old_cur = 0;
    g.pwd_new[0] = '\0'; g.pwd_new_len = 0; g.pwd_new_cur = 0;
    g.pwd_confirm[0] = '\0'; g.pwd_confirm_len = 0; g.pwd_confirm_cur = 0;
    g.pwd_focus = 0;
    g.pwd_err = 0;
    g.screen = SCREEN_PASSWORD;
}

static void do_apply_password(void) {
    if (poz_strcmp(g.pwd_new, g.pwd_confirm) != 0 || g.pwd_new_len == 0) {
        g.pwd_err = 1;
        return;
    }
    poz_auth_user_t* u = &g.users[g.sel_index];
    const char* old_ptr = g.pwd_need_old ? g.pwd_old : NULL;
    int st = pozitron_auth_set_user_password(u->username, old_ptr, g.pwd_new);
    if (st != 0) { g.pwd_err = 1; return; }
    g.screen = SCREEN_PROPS;
}

static void open_avatar_screen(void) {
    if (g.sel_index < 0 || g.sel_index >= g.user_count) return;
    if (!can_change_avatar(&g.users[g.sel_index])) return;
    load_avatar_for_selected();
    if (!g.avatar_img) load_default_avatar();
    g.screen = SCREEN_AVATAR;
}

static void do_set_avatar(void) {
    if (g.sel_index < 0 || g.sel_index >= g.user_count) return;
    char* path = poz_dialog_open_file(g.window_id, "/users");
    if (!path || !path[0]) { if (path) pozitron_free(path); return; }
    poz_auth_user_t* u = &g.users[g.sel_index];
    pozitron_auth_set_avatar(u->username, path);
    pozitron_free(path);
    load_avatar_for_selected();
    if (!g.avatar_img) load_default_avatar();
}

static void do_remove_avatar(void) {
    if (g.sel_index < 0 || g.sel_index >= g.user_count) return;
    poz_auth_user_t* u = &g.users[g.sel_index];
    pozitron_auth_remove_avatar(u->username);
    load_avatar_for_selected();
    if (!g.avatar_img) load_default_avatar();
}

static void open_props_screen(void) {
    if (g.sel_index < 0 || g.sel_index >= g.user_count) return;
    poz_auth_user_t* u = &g.users[g.sel_index];
    if (!can_edit_props(u)) return;
    poz_strncpy(g.props_rename, u->username, UAM_NAME_MAX - 1);
    g.props_rename[UAM_NAME_MAX - 1] = '\0';
    g.props_rename_len = (int)poz_strlen(g.props_rename);
    g.props_rename_cur = g.props_rename_len;
    g.props_rename_focus = 1;
    g.props_role = uid_to_role(u->uid);
    g.props_err = 0;
    g.props_autologin = u->autologin;
    g.screen = SCREEN_PROPS;
}

static void do_apply_props(void) {
    if (g.sel_index < 0 || g.sel_index >= g.user_count) return;
    poz_auth_user_t* u = &g.users[g.sel_index];
    g.props_err = 0;

    if (poz_strcmp(u->username, g.props_rename) != 0) {
        int st = pozitron_auth_rename_user(u->username, g.props_rename);
        if (st != 0) { g.props_err = 1; return; }
    }

    if (uid_to_role(u->uid) != g.props_role) {
        int st = pozitron_auth_set_role(g.props_rename, role_to_uid(g.props_role));
        if (st != 0) { g.props_err = 1; return; }
    }

    if (is_self(u) && u->password_hash[0] == '\0') {
        if (u->autologin != g.props_autologin) {
            pozitron_auth_set_autologin(g.props_rename, g.props_autologin ? 1 : 0);
        }
    }

    reload_users();
    g.screen = SCREEN_LIST;
}

static void handle_list_click(int mx, int my, int dbl) {
    if (inside(mx, my, 8, 4, 90, 24)) { reload_users(); return; }
    if (inside(mx, my, 104, 4, 110, 24)) {
        if (g.me_uid == 0 || g.me_uid == POZ_AUTH_ROLE_ADMIN) {
            screen_reset_new();
            g.screen = SCREEN_NEW;
        }
        return;
    }

    int top = list_top();
    int bot = list_bottom();
    if (mx >= 8 && mx < (int)g_fb_w - 8 && my >= top + 22 && my < bot) {
        int row = (my - (top + 22)) / row_h();
        int idx = g.scroll_offset + row;
        if (idx >= 0 && idx < g.user_count) {
            g.sel_index = idx;
            if (dbl) open_props_screen();
        }
        return;
    }

    int ay = (int)g_fb_h - 88;
    int bx = 8;
    if (inside(mx, my, bx, ay + 30, 80, 24)) { open_props_screen(); return; }
    bx += 86;
    if (inside(mx, my, bx, ay + 30, 90, 24)) { open_password_screen(); return; }
    bx += 96;
    if (inside(mx, my, bx, ay + 30, 84, 24)) { open_avatar_screen(); return; }
    bx += 90;
    if (inside(mx, my, bx, ay + 30, 90, 24)) { do_delete_selected(); return; }
}

static void handle_new_click(int mx, int my) {
    int lx = 12;
    int fy = 50;
    if (inside(mx, my, lx + 100, fy - 4, 300, 22)) { g.new_focus = 0; return; } fy += 30;
    if (inside(mx, my, lx + 100, fy - 4, 300, 22)) { g.new_focus = 1; return; } fy += 30;
    if (inside(mx, my, lx + 100, fy - 4, 300, 22)) { g.new_focus = 2; return; } fy += 30;
    if (inside(mx, my, lx + 100, fy - 4, 300, 22)) { g.new_focus = 3; return; } fy += 30;
    if (inside(mx, my, lx + 100, fy - 4, 120, 22)) {
        if (g.me_uid == 0) {
            g.new_role = (role_enum_t)((g.new_role + 1) % 3);
        } else {
            g.new_role = (g.new_role == ROLE_USER) ? ROLE_GUEST : ROLE_USER;
        }
        return;
    }
    if (inside(mx, my, 12, (int)g_fb_h - 34, 90, 24)) { g.screen = SCREEN_LIST; return; }
    if (inside(mx, my, (int)g_fb_w - 102, (int)g_fb_h - 34, 90, 24)) { do_create_user(); return; }
}

static void handle_props_click(int mx, int my) {
    if (inside(mx, my, 12 + 100, 46 - 4, 300, 22)) { g.props_rename_focus = 1; return; }
    if (inside(mx, my, 12 + 100, 46 - 4 + 32, 120, 22)) {
        if (g.me_uid == 0) {
            g.props_role = (role_enum_t)((g.props_role + 1) % 3);
        } else {
            if (g.props_role == ROLE_USER) g.props_role = ROLE_GUEST;
            else if (g.props_role == ROLE_GUEST) g.props_role = ROLE_USER;
        }
        return;
    }
    if (g.sel_index >= 0 && g.sel_index < g.user_count) {
        poz_auth_user_t* u = &g.users[g.sel_index];
        if (is_self(u) && u->password_hash[0] == '\0') {
            if (inside(mx, my, 12, 46 + 64, 16, 16)) {
                g.props_autologin = !g.props_autologin;
                return;
            }
        }
    }
    if (inside(mx, my, 12, (int)g_fb_h - 34, 90, 24)) { g.screen = SCREEN_LIST; return; }
    if (inside(mx, my, 110, (int)g_fb_h - 34, 100, 24)) { open_password_screen(); return; }
    if (inside(mx, my, 216, (int)g_fb_h - 34, 90, 24)) { open_avatar_screen(); return; }
    if (inside(mx, my, (int)g_fb_w - 102, (int)g_fb_h - 34, 90, 24)) { do_apply_props(); return; }
}

static void handle_password_click(int mx, int my) {
    int fy = 56;
    if (g.pwd_need_old) {
        if (inside(mx, my, 12 + 120, fy - 4, 300, 22)) { g.pwd_focus = 0; return; }
        fy += 30;
    }
    if (inside(mx, my, 12 + 120, fy - 4, 300, 22)) { g.pwd_focus = g.pwd_need_old ? 1 : 0; return; }
    fy += 30;
    if (inside(mx, my, 12 + 120, fy - 4, 300, 22)) { g.pwd_focus = g.pwd_need_old ? 2 : 1; return; }
    if (inside(mx, my, 12, (int)g_fb_h - 34, 90, 24)) { g.screen = SCREEN_PROPS; return; }
    if (inside(mx, my, (int)g_fb_w - 102, (int)g_fb_h - 34, 90, 24)) { do_apply_password(); return; }
}

static void handle_avatar_click(int mx, int my) {
    if (inside(mx, my, 12, (int)g_fb_h - 34, 90, 24)) { g.screen = SCREEN_PROPS; return; }
    if (inside(mx, my, 110, (int)g_fb_h - 34, 90, 24)) { do_set_avatar(); return; }
    if (inside(mx, my, 206, (int)g_fb_h - 34, 100, 24)) { do_remove_avatar(); return; }
}

static void handle_key(input_event_t* ie) {
    uint8_t  code = ie->key.scancode;
    uint32_t cp   = ie->key.codepoint;

    if (g.screen == SCREEN_LIST) {
        if (code == POZ_KEY_UP) { if (g.sel_index > 0) g.sel_index--; g.needs_redraw = 1; }
        else if (code == POZ_KEY_DOWN) { if (g.sel_index < g.user_count - 1) g.sel_index++; g.needs_redraw = 1; }
        else if (code == POZ_KEY_ENTER) open_props_screen();
        else if (code == POZ_KEY_DELETE) do_delete_selected();
        else if (code == POZ_KEY_F5) reload_users();
        return;
    }

    if (g.screen == SCREEN_NEW) {
        if (code == POZ_KEY_ESC) { g.screen = SCREEN_LIST; return; }
        if (code == POZ_KEY_TAB) { g.new_focus = (g.new_focus + 1) % 4; return; }
        char* buf = NULL; int* len = NULL; int* cur = NULL; int cap = 0;
        switch (g.new_focus) {
            case 0: buf = g.new_username; len = &g.new_username_len; cur = &g.new_username_cur; cap = UAM_NAME_MAX; break;
            case 1: buf = g.new_password; len = &g.new_password_len; cur = &g.new_password_cur; cap = UAM_PASS_MAX; break;
            case 2: buf = g.new_confirm;  len = &g.new_confirm_len;  cur = &g.new_confirm_cur;  cap = UAM_PASS_MAX; break;
            case 3: buf = g.new_hint;     len = &g.new_hint_len;     cur = &g.new_hint_cur;     cap = UAM_HINT_MAX; break;
        }
        if (code == POZ_KEY_BACKSPACE) { input_backspace(buf, len, cur); g.needs_redraw = 1; return; }
        if (code == POZ_KEY_LEFT) { if (*cur > 0) (*cur)--; g.needs_redraw = 1; return; }
        if (code == POZ_KEY_RIGHT) { if (*cur < *len) (*cur)++; g.needs_redraw = 1; return; }
        if (code == POZ_KEY_ENTER) { do_create_user(); g.needs_redraw = 1; return; }
        if (cp >= 0x20 && cp != 0x7F) {
            input_insert_codepoint(buf, len, cur, cap, cp);
            g.needs_redraw = 1;
        }
        return;
    }

    if (g.screen == SCREEN_PROPS) {
        if (code == POZ_KEY_ESC) { g.screen = SCREEN_LIST; return; }
        if (g.props_rename_focus) {
            if (code == POZ_KEY_BACKSPACE) { input_backspace(g.props_rename, &g.props_rename_len, &g.props_rename_cur); g.needs_redraw = 1; return; }
            if (code == POZ_KEY_LEFT) { if (g.props_rename_cur > 0) g.props_rename_cur--; g.needs_redraw = 1; return; }
            if (code == POZ_KEY_RIGHT) { if (g.props_rename_cur < g.props_rename_len) g.props_rename_cur++; g.needs_redraw = 1; return; }
            if (code == POZ_KEY_ENTER) { do_apply_props(); g.needs_redraw = 1; return; }
            if (cp >= 0x20 && cp != 0x7F) {
                input_insert_codepoint(g.props_rename, &g.props_rename_len, &g.props_rename_cur, UAM_NAME_MAX, cp);
                g.needs_redraw = 1;
            }
        }
        return;
    }

    if (g.screen == SCREEN_PASSWORD) {
        if (code == POZ_KEY_ESC) { g.screen = SCREEN_PROPS; return; }
        int nf = g.pwd_need_old ? 3 : 2;
        if (code == POZ_KEY_TAB) { g.pwd_focus = (g.pwd_focus + 1) % nf; return; }

        char* buf = NULL; int* len = NULL; int* cur = NULL;
        if (g.pwd_need_old) {
            switch (g.pwd_focus) {
                case 0: buf = g.pwd_old;     len = &g.pwd_old_len;     cur = &g.pwd_old_cur; break;
                case 1: buf = g.pwd_new;     len = &g.pwd_new_len;     cur = &g.pwd_new_cur; break;
                case 2: buf = g.pwd_confirm; len = &g.pwd_confirm_len; cur = &g.pwd_confirm_cur; break;
            }
        } else {
            switch (g.pwd_focus) {
                case 0: buf = g.pwd_new;     len = &g.pwd_new_len;     cur = &g.pwd_new_cur; break;
                case 1: buf = g.pwd_confirm; len = &g.pwd_confirm_len; cur = &g.pwd_confirm_cur; break;
            }
        }
        if (code == POZ_KEY_BACKSPACE) { input_backspace(buf, len, cur); g.needs_redraw = 1; return; }
        if (code == POZ_KEY_LEFT) { if (*cur > 0) (*cur)--; g.needs_redraw = 1; return; }
        if (code == POZ_KEY_RIGHT) { if (*cur < *len) (*cur)++; g.needs_redraw = 1; return; }
        if (code == POZ_KEY_ENTER) { do_apply_password(); g.needs_redraw = 1; return; }
        if (cp >= 0x20 && cp != 0x7F) {
            input_insert_codepoint(buf, len, cur, UAM_PASS_MAX, cp);
            g.needs_redraw = 1;
        }
        return;
    }

    if (g.screen == SCREEN_AVATAR) {
        if (code == POZ_KEY_ESC) { g.screen = SCREEN_PROPS; return; }
        return;
    }
}

static void check_resize(void) {
    window_info_t wi;
    if (pozitron_get_window_info(g.window_id, &wi) != 0) return;
    if (wi.width == g.last_w && wi.height == g.last_h) return;
    g.width = wi.width; g.height = wi.height;
    g.client_width = wi.client_width;
    g.client_height = wi.client_height;
    if (uam_realloc_fb(g.client_width, g.client_height) != 0) return;
    g.last_w = wi.width; g.last_h = wi.height;
    g.needs_redraw = 1;
}

static void update_hover(int mx, int my) {
    int new_hov = -1;
    if (g.screen == SCREEN_LIST) {
        int top = list_top();
        int bot = list_bottom();
        if (mx >= 8 && mx < (int)g_fb_w - 8 && my >= top + 22 && my < bot) {
            int row = (my - (top + 22)) / row_h();
            int idx = g.scroll_offset + row;
            if (idx >= 0 && idx < g.user_count) new_hov = idx;
        }
    }
    if (new_hov != g.hover_row) { g.hover_row = new_hov; g.needs_redraw = 1; }
}

int main(int argc, char** argv) {
    (void)argc; (void)argv;

    poz_memset(&g, 0, sizeof(g));
    g.window_id = -1;
    g.sel_index = -1;
    g.hover_row = -1;

    char uname[64];
    if (pozitron_get_username(uname, sizeof(uname)) > 0) {
        poz_strncpy(g.me_username, uname, UAM_NAME_MAX - 1);
    }
    g.me_uid = pozitron_get_uid();

    build_theme_path();

    win_params_t wp;
    wp.title = "User Account Manager";
    wp.x = 80;
    wp.y = 80;
    wp.width = DEF_W;
    wp.height = DEF_H;
    wp.flags = WINDOW_CLOSABLE | WINDOW_MOVABLE | WINDOW_RESIZABLE |
               WINDOW_HAS_TITLE | WINDOW_MINIMIZABLE | WINDOW_MAXIMIZABLE;
    g.window_id = pozitron_create_window(&wp);
    if (g.window_id < 0) return 1;
    if (pozitron_enable_canvas(g.window_id) != 0) {
        pozitron_close_window(g.window_id);
        return 1;
    }
    pozitron_enable_input(g.window_id, 1);

    window_info_t wi;
    if (pozitron_get_window_info(g.window_id, &wi) == 0) {
        g.width = wi.width; g.height = wi.height;
        g.client_width = wi.client_width;
        g.client_height = wi.client_height;
        g.last_w = wi.width; g.last_h = wi.height;
    } else {
        g.client_width = DEF_W;
        g.client_height = DEF_H - 20;
    }
    if (uam_realloc_fb(g.client_width, g.client_height) != 0) {
        pozitron_close_window(g.window_id);
        return 1;
    }

    load_theme();
    subscribe_theme(g.window_id);

    reload_users();
    render();

    int running = 1;
    uint32_t resize_chk = 0;
    uint32_t last_click_time = 0;
    int last_click_row = -1;

    while (running) {
        int need = 0;

        resize_chk++;
        if (resize_chk >= 4) {
            resize_chk = 0;
            check_resize();
            if (g.needs_redraw) { g.needs_redraw = 0; need = 1; }
        }

        event_t ev;
        while (pozitron_poll_event(g.window_id, &ev)) {
            if (ev.type == POZ_EVENT_WINDOW_CLOSE_REQUEST ||
                ev.type == POZ_EVENT_BUTTON_CLICK) {
                running = 0; break;
            }
        }
        if (!running) break;

        input_event_t ie;
        while (pozitron_poll_input(g.window_id, &ie)) {
            if (ie.type == POZ_EVENT_FS_CHANGE) {
                if (g_theme_watch_id >= 0 && (int)ie.fs.watch_id == g_theme_watch_id) {
                    load_theme();
                    need = 1;
                }
                continue;
            }
            if (ie.type == POZ_EVENT_MOUSE_MOVE) {
                update_hover(ie.mouse.x, ie.mouse.y);
                if (g.needs_redraw) { g.needs_redraw = 0; need = 1; }
            } else if (ie.type == POZ_EVENT_MOUSE_BUTTON) {
                if (pozitron_left_button(ie.mouse.buttons)) {
                    uint32_t now = ie.timestamp;
                    int dbl = 0;
                    if (g.screen == SCREEN_LIST) {
                        int top = list_top();
                        int bot = list_bottom();
                        if (ie.mouse.x >= 8 && ie.mouse.x < (int)g_fb_w - 8 &&
                            ie.mouse.y >= top + 22 && ie.mouse.y < bot) {
                            int row = (ie.mouse.y - (top + 22)) / row_h();
                            int idx = g.scroll_offset + row;
                            if (idx >= 0 && idx < g.user_count) {
                                if (idx == last_click_row && (now - last_click_time) < 400) {
                                    dbl = 1;
                                    last_click_row = -1;
                                } else {
                                    last_click_row = idx;
                                    last_click_time = now;
                                }
                            }
                        }
                    }
                    switch (g.screen) {
                        case SCREEN_LIST:     handle_list_click(ie.mouse.x, ie.mouse.y, dbl); break;
                        case SCREEN_NEW:      handle_new_click(ie.mouse.x, ie.mouse.y); break;
                        case SCREEN_PROPS:    handle_props_click(ie.mouse.x, ie.mouse.y); break;
                        case SCREEN_PASSWORD: handle_password_click(ie.mouse.x, ie.mouse.y); break;
                        case SCREEN_AVATAR:   handle_avatar_click(ie.mouse.x, ie.mouse.y); break;
                    }
                    need = 1;
                }
            } else if (ie.type == POZ_EVENT_KEY_DOWN) {
                handle_key(&ie);
                need = 1;
            }
        }

        if (need) render();
        pozitron_msleep(UAM_FRAME_MS);
    }

    if (g.avatar_img) { pozbmp_free(g.avatar_img); g.avatar_img = NULL; }
    if (g_fb) { pozitron_free(g_fb); g_fb = NULL; }
    uam_free_glyph_cache();
    if (g_theme_watch_id >= 0) pozitron_fs_watch_remove(g_theme_watch_id);
    pozitron_write("[UAM] closing\n");
    pozitron_close_window(g.window_id);
    pozitron_exit(0);
    return 0;
}