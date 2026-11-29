#include "pozitron.h"
#include "pozlib.h"
#include <stdint.h>
#include <stddef.h>

#define PM_FONT_PX         12
#define PM_GLYPH_CACHE_CAP 512
#define PM_MAX_AUDIO_BYTES (64u * 1024u * 1024u)

typedef struct {
    uint32_t  cp;
    int32_t   w;
    int32_t   h;
    int32_t   advance;
    uint32_t* px;
    uint8_t   valid;
    uint8_t   has_px;
} pm_glyph_t;

static pm_glyph_t g_pm_glyphs[PM_GLYPH_CACHE_CAP];
static uint32_t   g_pm_glyph_count = 0;
static int32_t    g_pm_line_h = 0;
static int32_t    g_pm_space_w = 0;

static uint32_t* g_fb = 0;
static uint32_t g_fb_w = 0, g_fb_h = 0;

static int pm_realloc_fb(uint32_t w, uint32_t h) {
    if (w == 0 || h == 0 || w > 0x4000 || h > 0x4000) return -1;
    if (g_fb && w == g_fb_w && h == g_fb_h) return 0;
    uint32_t* nf = (uint32_t*)pozitron_malloc(w * h * 4);
    if (!nf) return -1;
    if (g_fb) pozitron_free(g_fb);
    g_fb = nf; g_fb_w = w; g_fb_h = h;
    return 0;
}

static inline uint32_t* fbr(int y) { return g_fb + y * g_fb_w; }

static void pm_rect(int x, int y, int w, int h, uint32_t c) {
    if (!g_fb) return;
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > (int)g_fb_w) w = (int)g_fb_w - x;
    if (y + h > (int)g_fb_h) h = (int)g_fb_h - y;
    if (w <= 0 || h <= 0) return;
    for (int r = 0; r < h; r++) {
        uint32_t* p = fbr(y + r) + x;
        for (int cc = 0; cc < w; cc++) p[cc] = c;
    }
}

static void pm_outline(int x, int y, int w, int h, uint32_t c) {
    pm_rect(x, y, w, 1, c);
    pm_rect(x, y + h - 1, w, 1, c);
    pm_rect(x, y, 1, h, c);
    pm_rect(x + w - 1, y, 1, h, c);
}

static int pm_utf8_decode_one(const char* s, uint32_t* out_cp, int* out_len) {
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

static int pm_utf8_encode(uint32_t cp, char out[4]) {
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

static inline uint32_t pm_pixel_coverage(uint32_t s) {
    uint32_t a = (s >> 24) & 0xFF;
    uint32_t r = (s >> 16) & 0xFF;
    uint32_t g = (s >>  8) & 0xFF;
    uint32_t b = (s      ) & 0xFF;
    uint32_t lum = r;
    if (g > lum) lum = g;
    if (b > lum) lum = b;
    return (a > lum) ? a : lum;
}

static pm_glyph_t* pm_glyph_lookup(uint32_t cp, int create) {
    for (uint32_t i = 0; i < g_pm_glyph_count; i++) {
        if (g_pm_glyphs[i].valid && g_pm_glyphs[i].cp == cp) return &g_pm_glyphs[i];
    }
    if (!create || g_pm_glyph_count >= PM_GLYPH_CACHE_CAP) return NULL;

    char utf8[8];
    int n = pm_utf8_encode(cp, utf8);
    if (n <= 0) return NULL;
    utf8[n] = '\0';

    font_measure_t m;
    if (pozitron_font_measure(utf8, PM_FONT_PX, &m) != 0 || m.width <= 0 || m.height <= 0) {
        return NULL;
    }

    pm_glyph_t* gl = &g_pm_glyphs[g_pm_glyph_count];
    poz_memset(gl, 0, sizeof(*gl));
    gl->cp = cp;
    gl->w = m.width;
    gl->h = m.height;
    gl->advance = m.width;

    uint32_t total = (uint32_t)gl->w * (uint32_t)gl->h;
    gl->px = (uint32_t*)pozitron_malloc(total * sizeof(uint32_t));
    if (gl->px) {
        for (uint32_t i = 0; i < total; i++) gl->px[i] = 0;
        if (pozitron_font_render_rgba(utf8, PM_FONT_PX, 0x00FFFFFFu, 0x00000000u, gl->px) == 0) {
            gl->has_px = 1;
        } else {
            pozitron_free(gl->px);
            gl->px = NULL;
        }
    }

    gl->valid = 1;
    g_pm_glyph_count++;
    return gl;
}

static int32_t pm_font_line_height(void) {
    if (g_pm_line_h > 0) return g_pm_line_h;
    font_measure_t m;
    if (pozitron_font_measure("Ag", PM_FONT_PX, &m) == 0 && m.height > 0) {
        g_pm_line_h = m.height;
    } else {
        g_pm_line_h = PM_FONT_PX + 2;
    }
    if (g_pm_space_w <= 0) {
        pm_glyph_t* sp = pm_glyph_lookup(' ', 1);
        g_pm_space_w = (sp && sp->advance > 0) ? sp->advance : (PM_FONT_PX / 2);
        if (g_pm_space_w <= 0) g_pm_space_w = 4;
    }
    return g_pm_line_h;
}

static int32_t pm_font_space_width(void) {
    if (g_pm_space_w > 0) return g_pm_space_w;
    pm_font_line_height();
    return g_pm_space_w > 0 ? g_pm_space_w : 4;
}

static int pm_text_width(const char* s, int maxc) {
    if (!s) return 0;
    int total = 0;
    int pos = 0;
    int cnt = 0;
    while (s[pos] && (maxc < 0 || cnt < maxc)) {
        uint32_t cp;
        int n;
        if (pm_utf8_decode_one(s + pos, &cp, &n) <= 0 || n <= 0) break;
        pm_glyph_t* gl = pm_glyph_lookup(cp, 1);
        total += (gl && gl->advance > 0) ? gl->advance : pm_font_space_width();
        pos += n;
        cnt++;
    }
    return total;
}

static void pm_free_glyph_cache(void) {
    for (uint32_t i = 0; i < g_pm_glyph_count; i++) {
        if (g_pm_glyphs[i].px) {
            pozitron_free(g_pm_glyphs[i].px);
            g_pm_glyphs[i].px = NULL;
        }
        g_pm_glyphs[i].valid = 0;
        g_pm_glyphs[i].has_px = 0;
    }
    g_pm_glyph_count = 0;
}

static void pm_glyph(int x, int y, uint32_t cp, uint32_t color) {
    if (!g_fb) return;
    pm_glyph_t* gl = pm_glyph_lookup(cp, 1);
    if (!gl || !gl->valid || !gl->has_px || !gl->px) return;

    int lh = pm_font_line_height();
    int sy_off = (gl->h < lh) ? (lh - gl->h) : 0;

    uint32_t cr = (color >> 16) & 0xFF;
    uint32_t cg = (color >>  8) & 0xFF;
    uint32_t cb = (color      ) & 0xFF;

    for (int py = 0; py < gl->h; py++) {
        int yy = y + sy_off + py;
        if (yy < 0 || yy >= (int)g_fb_h) continue;
        uint32_t* dst = fbr(yy);
        const uint32_t* src = gl->px + py * gl->w;
        for (int px = 0; px < gl->w; px++) {
            int xx = x + px;
            if (xx < 0 || xx >= (int)g_fb_w) continue;
            uint32_t a = pm_pixel_coverage(src[px]);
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

static void pm_str(int x, int y, const char* s, uint32_t col, int maxc) {
    if (!s) return;
    int cx = x;
    int pos = 0;
    int cnt = 0;
    while (s[pos] && (maxc < 0 || cnt < maxc)) {
        uint32_t cp;
        int n;
        if (pm_utf8_decode_one(s + pos, &cp, &n) <= 0 || n <= 0) break;
        pm_glyph(cx, y, cp, col);
        pm_glyph_t* gl = pm_glyph_lookup(cp, 1);
        cx += (gl && gl->advance > 0) ? gl->advance : pm_font_space_width();
        pos += n;
        cnt++;
    }
}

#define FMT_WAV   0
#define FMT_AIFF  1
#define FMT_AU    2

typedef struct {
    uint8_t  type;
    uint16_t channels;
    uint32_t rate;
    uint16_t bits;
    uint16_t block_align;
    uint32_t byte_rate;
    uint32_t data_offset;
    uint32_t data_size;
} pm_fmt_t;

static uint32_t r32le(const uint8_t* p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }
static uint16_t r16le(const uint8_t* p) { return (uint16_t)p[0] | ((uint16_t)p[1] << 8); }
static uint32_t r32be(const uint8_t* p) { return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | (uint32_t)p[3]; }
static uint16_t r16be(const uint8_t* p) { return ((uint16_t)p[0] << 8) | (uint16_t)p[1]; }

static uint32_t read_ext80(const uint8_t* p) {
    uint16_t e = r16be(p);
    uint64_t m = 0;
    for (int i = 0; i < 8; i++) m = (m << 8) | p[2 + i];
    if (e == 0 && m == 0) return 0;
    int shift = (int)e - 16383 - 31;
    uint32_t hi = (uint32_t)(m >> 32);
    if (shift >= 0) {
        if (shift > 31) return 0;
        return hi << shift;
    } else {
        if (shift < -31) return 0;
        return hi >> (-shift);
    }
}

static int pm_fmt_validate(pm_fmt_t* f) {
    if (f->channels != 1 && f->channels != 2) return -1;
    if (f->bits != 8 && f->bits != 16) return -1;
    if (f->rate < 4000 || f->rate > 192000) return -1;
    f->block_align = f->channels * (f->bits / 8);
    f->byte_rate = f->rate * f->block_align;
    return 0;
}

static int skip_bytes(int fd, uint32_t cur_pos, uint32_t n) {
    return pozitron_vfs_lseek(fd, cur_pos + n, 0);
}

static int parse_wav(int fd, pm_fmt_t* out) {
    uint8_t hdr[12];
    if (pozitron_vfs_read(fd, hdr, 12) != 12) return -1;
    if (hdr[0] != 'R' || hdr[1] != 'I' || hdr[2] != 'F' || hdr[3] != 'F') return -2;
    if (hdr[8] != 'W' || hdr[9] != 'A' || hdr[10] != 'V' || hdr[11] != 'E') return -2;

    poz_memset(out, 0, sizeof(*out));
    out->type = FMT_WAV;

    int got_fmt = 0;
    uint32_t pos = 12;

    while (1) {
        uint8_t ch[8];
        if (pozitron_vfs_read(fd, ch, 8) != 8) return -3;
        uint32_t sz = r32le(ch + 4);
        if (ch[0] == 'f' && ch[1] == 'm' && ch[2] == 't' && ch[3] == ' ') {
            if (sz < 16 || sz > 128) return -4;
            uint8_t fb[128];
            if (pozitron_vfs_read(fd, fb, sz) != (int)sz) return -5;
            uint16_t afmt = r16le(fb + 0);
            if (afmt != 1) return -10;
            out->channels = r16le(fb + 2);
            out->rate     = r32le(fb + 4);
            out->bits     = r16le(fb + 14);
            got_fmt = 1;
            pos += 8 + sz;
            if (sz & 1) {
                if (skip_bytes(fd, pos, 1) < 0) return -11;
                pos += 1;
            }
        } else if (ch[0] == 'd' && ch[1] == 'a' && ch[2] == 't' && ch[3] == 'a') {
            if (!got_fmt) return -6;
            out->data_size = sz;
            out->data_offset = pos + 8;
            return pm_fmt_validate(out);
        } else {
            uint32_t to_skip = sz + (sz & 1);
            if (skip_bytes(fd, pos + 8, to_skip) < 0) return -11;
            pos += 8 + to_skip;
        }
    }
}

static int parse_aiff(int fd, pm_fmt_t* out) {
    uint8_t hdr[12];
    if (pozitron_vfs_read(fd, hdr, 12) != 12) return -1;
    if (hdr[0] != 'F' || hdr[1] != 'O' || hdr[2] != 'R' || hdr[3] != 'M') return -2;
    if (hdr[8] != 'A' || hdr[9] != 'I' || hdr[10] != 'F' || hdr[11] != 'F') return -2;

    poz_memset(out, 0, sizeof(*out));
    out->type = FMT_AIFF;

    int got_comm = 0;
    uint32_t pos = 12;

    while (1) {
        uint8_t ch[8];
        if (pozitron_vfs_read(fd, ch, 8) != 8) return -3;
        uint32_t sz = r32be(ch + 4);
        if (ch[0] == 'C' && ch[1] == 'O' && ch[2] == 'M' && ch[3] == 'M') {
            if (sz < 18) return -4;
            uint8_t fb[32];
            uint32_t to_read = sz < sizeof(fb) ? sz : sizeof(fb);
            if (pozitron_vfs_read(fd, fb, to_read) != (int)to_read) return -5;
            out->channels = r16be(fb + 0);
            out->rate     = read_ext80(fb + 8);
            out->bits     = r16be(fb + 14);
            got_comm = 1;
            pos += 8 + sz;
            if (sz & 1) {
                if (skip_bytes(fd, pos, 1) < 0) return -11;
                pos += 1;
            }
        } else if (ch[0] == 'S' && ch[1] == 'S' && ch[2] == 'N' && ch[3] == 'D') {
            if (!got_comm) return -6;
            uint8_t ss[8];
            if (pozitron_vfs_read(fd, ss, 8) != 8) return -7;
            uint32_t snd_offset = r32be(ss + 0);
            out->data_offset = pos + 8 + 8 + snd_offset;
            if (sz >= 8) {
                out->data_size = sz - 8 - snd_offset;
            } else {
                out->data_size = 0;
            }
            return pm_fmt_validate(out);
        } else {
            uint32_t to_skip = sz + (sz & 1);
            if (skip_bytes(fd, pos + 8, to_skip) < 0) return -11;
            pos += 8 + to_skip;
        }
    }
}

static int parse_au(int fd, pm_fmt_t* out) {
    uint8_t hdr[24];
    if (pozitron_vfs_read(fd, hdr, 24) != 24) return -1;
    if (hdr[0] != '.' || hdr[1] != 's' || hdr[2] != 'n' || hdr[3] != 'd') return -2;

    poz_memset(out, 0, sizeof(*out));
    out->type = FMT_AU;

    uint32_t data_offset = r32be(hdr + 4);
    uint32_t data_size   = r32be(hdr + 8);
    uint32_t encoding    = r32be(hdr + 12);
    uint32_t rate        = r32be(hdr + 16);
    uint32_t channels    = r32be(hdr + 20);

    out->channels = (uint16_t)channels;
    out->rate     = rate;
    if (encoding == 2)      out->bits = 8;
    else if (encoding == 3) out->bits = 16;
    else return -10;

    out->data_offset = data_offset;
    out->data_size = data_size;
    return pm_fmt_validate(out);
}

static int pm_detect(int fd, const char* path, pm_fmt_t* out, uint8_t* is_be) {
    uint8_t magic[12];
    int n = pozitron_vfs_read(fd, magic, 12);
    if (n < 12) return -1;
    pozitron_vfs_lseek(fd, 0, 0);
    *is_be = 0;

    if (magic[0] == 'R' && magic[1] == 'I' && magic[2] == 'F' && magic[3] == 'F'
        && magic[8] == 'W' && magic[9] == 'A' && magic[10] == 'V' && magic[11] == 'E') {
        return parse_wav(fd, out);
    }
    if (magic[0] == 'F' && magic[1] == 'O' && magic[2] == 'R' && magic[3] == 'M'
        && magic[8] == 'A' && magic[9] == 'I' && magic[10] == 'F' && magic[11] == 'F') {
        int r = parse_aiff(fd, out);
        if (r == 0) *is_be = 1;
        return r;
    }
    if (magic[0] == '.' && magic[1] == 's' && magic[2] == 'n' && magic[3] == 'd') {
        int r = parse_au(fd, out);
        if (r == 0) *is_be = 1;
        return r;
    }
    (void)path;
    return -100;
}

#define PATH_MAX_LEN    512
#define FRAME_MS        16
#define MIN_W           420
#define MIN_H           260
#define DEF_W           620
#define DEF_H           300

#define TOPBAR_H     34
#define STATUSBAR_H  20
#define LOAD_CHUNK   8192

#define C_BG        0xC0C0C0
#define C_TOPBAR    0xE0E0E0
#define C_PROGRESS  0x4A90E2
#define C_PROGBG    0x9E9E9E
#define C_BTN       0xD4D0C8
#define C_BTN_HOVER 0xE6E2DA
#define C_BTN_PRESS 0xB0ACA4
#define C_TEXT      0x000000
#define C_STATUS    0xD4D0C8

typedef struct {
    int window_id;
    uint32_t width, height, title_height, client_width, client_height;

    char file_path[PATH_MAX_LEN];
    pm_fmt_t fmt;
    uint8_t is_big_endian;
    uint8_t loaded;

    uint8_t* pcm_data;
    uint32_t pcm_size;
    uint32_t pcm_pos;

    int audio_handle;
    uint8_t playing, paused, loop;
    uint8_t volume;
    uint32_t min_period;

    int  hover_btn, pressed_btn;
    uint8_t dragging_seek;

    uint32_t last_width, last_height;
    int      needs_layout_update;
    char     error_msg[128];
} pm_state_t;

static pm_state_t g_pm;
static uint32_t g_frame = 0;

#define BTN_BACK   0
#define BTN_PLAY   1
#define BTN_STOP   2
#define BTN_FWD    3
#define BTN_LOOP   4
#define BTN_VOLM   5
#define BTN_VOLP   6
#define BTN_CNT    7

#define BTN_W 64
#define BTN_H 32
#define BTN_GAP 8

static int btn_x(int i) {
    int total = BTN_CNT * BTN_W + (BTN_CNT - 1) * BTN_GAP;
    int start = ((int)g_pm.client_width - total) / 2;
    if (start < 10) start = 10;
    return start + i * (BTN_W + BTN_GAP);
}

static int btn_y(void) {
    int h = (int)g_pm.client_height - STATUSBAR_H;
    int y = h - BTN_H - 10;
    if (y < (int)TOPBAR_H + 60) y = (int)TOPBAR_H + 60;
    return y;
}

static const char* btn_label(int i) {
    switch (i) {
        case BTN_BACK:  return "-5s";
        case BTN_PLAY:  return g_pm.playing ? "Pause" : "Play";
        case BTN_STOP:  return "Stop";
        case BTN_FWD:   return "+5s";
        case BTN_LOOP:  return g_pm.loop ? "Loop:ON" : "Loop:OFF";
        case BTN_VOLM:  return "Vol-";
        case BTN_VOLP:  return "Vol+";
    }
    return "";
}

static void pm_close_audio(void) {
    if (g_pm.audio_handle >= 0) {
        pozitron_audio_close(g_pm.audio_handle);
        g_pm.audio_handle = -1;
    }
    g_pm.playing = 0;
    g_pm.paused = 0;
    g_pm.min_period = 0;
}

static int pm_open_audio(void) {
    if (g_pm.audio_handle >= 0) return 0;
    int h = pozitron_audio_open(g_pm.fmt.rate, (uint8_t)g_pm.fmt.channels,
                                (uint8_t)g_pm.fmt.bits);
    if (h < 0) {
        poz_strcpy(g_pm.error_msg, "audio_open failed");
        return -1;
    }
    g_pm.audio_handle = h;
    pozitron_audio_set_volume(h, g_pm.volume);
    g_pm.min_period = (uint32_t)pozitron_audio_min_period(h);
    if (g_pm.min_period == 0) g_pm.min_period = g_pm.fmt.block_align;
    return 0;
}

static uint32_t pm_feed_audio(uint32_t max_bytes) {
    if (g_pm.audio_handle < 0 || !g_pm.playing || !g_pm.pcm_data || g_pm.pcm_size == 0) return 0;
    if (g_pm.min_period == 0) return 0;

    uint32_t total = 0;
    while (total < max_bytes) {
        int free_bytes = pozitron_audio_free(g_pm.audio_handle);
        if (free_bytes <= 0) break;
        if ((uint32_t)free_bytes < g_pm.min_period) break;

        uint32_t room = (uint32_t)free_bytes;
        if (room > (max_bytes - total)) room = max_bytes - total;

        uint32_t to_send = (room / g_pm.min_period) * g_pm.min_period;
        if (to_send == 0) break;

        if (g_pm.pcm_pos >= g_pm.pcm_size) {
            if (g_pm.loop) {
                g_pm.pcm_pos = 0;
                continue;
            }
            g_pm.playing = 0;
            break;
        }

        uint32_t avail = g_pm.pcm_size - g_pm.pcm_pos;
        if (to_send > avail) to_send = avail;
        uint32_t ba = g_pm.fmt.block_align;
        if (ba > 1) to_send = (to_send / ba) * ba;
        if (to_send == 0) {
            g_pm.pcm_pos = g_pm.pcm_size;
            continue;
        }

        int w = pozitron_audio_write(g_pm.audio_handle,
                                     g_pm.pcm_data + g_pm.pcm_pos, to_send);
        if (w <= 0) break;
        g_pm.pcm_pos += (uint32_t)w;
        total += (uint32_t)w;
    }
    return total;
}

static void pm_close_stream(void) {
    pm_close_audio();
    if (g_pm.pcm_data) {
        pozitron_free(g_pm.pcm_data);
        g_pm.pcm_data = NULL;
    }
    g_pm.pcm_size = 0;
    g_pm.pcm_pos = 0;
    g_pm.loaded = 0;
    g_pm.file_path[0] = '\0';
}

static int pm_load_all_pcm(int fd, const pm_fmt_t* fmt, uint8_t is_be) {
    vfs_stat_t st;
    uint32_t file_sz = 0;
    if (pozitron_vfs_stat(g_pm.file_path, &st) == 0 && st.st_size > fmt->data_offset) {
        file_sz = st.st_size - fmt->data_offset;
    }

    uint32_t target_sz = fmt->data_size;
    if (target_sz == 0 || target_sz == 0xFFFFFFFFu) {
        target_sz = file_sz;
    } else if (file_sz > 0 && target_sz > file_sz) {
        target_sz = file_sz;
    }

    if (target_sz == 0 || target_sz > PM_MAX_AUDIO_BYTES) {
        return -1;
    }

    uint8_t* buf = (uint8_t*)pozitron_malloc(target_sz);
    if (!buf) return -2;

    uint32_t read_total = 0;
    while (read_total < target_sz) {
        uint32_t want = target_sz - read_total;
        if (want > LOAD_CHUNK) want = LOAD_CHUNK;
        int got = pozitron_vfs_read(fd, buf + read_total, want);
        if (got < 0) {
            pozitron_free(buf);
            return -3;
        }
        if (got == 0) break;
        read_total += (uint32_t)got;
    }

    if (read_total == 0) {
        pozitron_free(buf);
        return -4;
    }

    if (is_be && fmt->bits == 16) {
        uint32_t n = read_total & ~1u;
        for (uint32_t i = 0; i < n; i += 2) {
            uint8_t t = buf[i];
            buf[i] = buf[i + 1];
            buf[i + 1] = t;
        }
    }

    g_pm.pcm_data = buf;
    g_pm.pcm_size = read_total;
    g_pm.pcm_pos = 0;
    g_pm.loaded = 1;
    return 0;
}

static int pm_open_stream(const char* path) {
    pm_close_stream();
    poz_strncpy(g_pm.file_path, path, PATH_MAX_LEN - 1);
    g_pm.file_path[PATH_MAX_LEN - 1] = '\0';
    g_pm.error_msg[0] = '\0';

    int fd = pozitron_vfs_open(path, O_RDONLY);
    if (fd < 0) {
        poz_strcpy(g_pm.error_msg, "Cannot open file");
        return -1;
    }

    pm_fmt_t fmt;
    uint8_t be = 0;
    int r = pm_detect(fd, path, &fmt, &be);
    if (r != 0) {
        pozitron_vfs_close(fd);
        if (r == -10) poz_strcpy(g_pm.error_msg, "Unsupported codec (PCM U8/S16 only)");
        else if (r == -100) poz_strcpy(g_pm.error_msg, "Unknown format");
        else poz_strcpy(g_pm.error_msg, "Corrupt audio header");
        return -2;
    }

    if (pozitron_vfs_lseek(fd, fmt.data_offset, 0) < 0) {
        pozitron_vfs_close(fd);
        poz_strcpy(g_pm.error_msg, "lseek to data failed");
        return -3;
    }

    g_pm.fmt = fmt;
    g_pm.is_big_endian = be;

    int lr = pm_load_all_pcm(fd, &fmt, be);
    pozitron_vfs_close(fd);

    if (lr != 0) {
        poz_strcpy(g_pm.error_msg,
                   (lr == -2) ? "Out of memory loading track" : "Cannot load audio into memory");
        return -4;
    }

    pm_open_audio();
    return 0;
}

static uint32_t pm_total_ms(void) {
    if (!g_pm.loaded || g_pm.fmt.byte_rate == 0 || g_pm.pcm_size == 0) return 0;
    return (uint32_t)(((uint64_t)g_pm.pcm_size * 1000) / g_pm.fmt.byte_rate);
}

static uint32_t pm_current_ms(void) {
    if (!g_pm.loaded || g_pm.fmt.byte_rate == 0) return 0;
    return (uint32_t)(((uint64_t)g_pm.pcm_pos * 1000) / g_pm.fmt.byte_rate);
}

static void fmt_time(char* out, uint32_t ms) {
    uint32_t s = ms / 1000;
    uint32_t h = s / 3600, m = (s / 60) % 60, sec = s % 60;
    int p = 0;
    if (h) { out[p++] = '0' + (h / 10); out[p++] = '0' + (h % 10); out[p++] = ':'; }
    out[p++] = '0' + (m / 10); out[p++] = '0' + (m % 10); out[p++] = ':';
    out[p++] = '0' + (sec / 10); out[p++] = '0' + (sec % 10); out[p] = 0;
}

static void pm_seek_abs(uint32_t ms) {
    if (!g_pm.loaded || !g_pm.pcm_data || g_pm.fmt.byte_rate == 0) return;
    uint64_t bytes = ((uint64_t)ms * g_pm.fmt.byte_rate) / 1000;
    if (bytes > g_pm.pcm_size) bytes = g_pm.pcm_size;
    uint32_t ba = g_pm.fmt.block_align;
    if (ba > 1) bytes = (bytes / ba) * ba;
    g_pm.pcm_pos = (uint32_t)bytes;
}

static void pm_seek_rel(int32_t delta_ms) {
    uint32_t cur = pm_current_ms();
    int64_t n = (int64_t)cur + delta_ms;
    if (n < 0) n = 0;
    pm_seek_abs((uint32_t)n);
}

static void pm_set_volume(int delta) {
    int v = (int)g_pm.volume + delta;
    if (v < 0) v = 0;
    if (v > 255) v = 255;
    g_pm.volume = (uint8_t)v;
    if (g_pm.audio_handle >= 0) pozitron_audio_set_volume(g_pm.audio_handle, g_pm.volume);
}

static void action_play_pause(void) {
    if (!g_pm.loaded || !g_pm.pcm_data || g_pm.pcm_size == 0) return;
    if (g_pm.audio_handle < 0) {
        if (pm_open_audio() != 0) return;
    }
    if (g_pm.pcm_pos >= g_pm.pcm_size) {
        pm_seek_abs(0);
    }
    g_pm.playing = !g_pm.playing;
    if (!g_pm.playing) g_pm.paused = 1;
    else g_pm.paused = 0;
}

static void action_stop(void) {
    g_pm.playing = 0;
    g_pm.paused = 0;
    g_pm.pcm_pos = 0;
    if (g_pm.audio_handle >= 0) {
        pozitron_audio_close(g_pm.audio_handle);
        g_pm.audio_handle = -1;
        pm_open_audio();
    }
}

static void action_loop_toggle(void) { g_pm.loop = !g_pm.loop; }

static void check_resize(void) {
    window_info_t wi;
    if (pozitron_get_window_info(g_pm.window_id, &wi) != 0) return;
    uint32_t nw = wi.width, nh = wi.height;
    if (nw < MIN_W) nw = MIN_W;
    if (nh < MIN_H) nh = MIN_H;
    if (nw == g_pm.last_width && nh == g_pm.last_height) return;
    g_pm.width = nw; g_pm.height = nh;
    g_pm.client_width = wi.client_width;
    g_pm.client_height = wi.client_height;
    g_pm.title_height = wi.title_height;
    if (pm_realloc_fb(g_pm.client_width, g_pm.client_height) != 0) return;
    g_pm.last_width = nw; g_pm.last_height = nh;
    g_pm.needs_layout_update = 1;
}

static void draw_btn(int i, int pressed, int hover) {
    int x = btn_x(i), y = btn_y();
    uint32_t bg = pressed ? C_BTN_PRESS : (hover ? C_BTN_HOVER : C_BTN);
    pm_rect(x, y, BTN_W, BTN_H, bg);
    pm_outline(x, y, BTN_W, BTN_H, 0x404040);
    const char* lbl = btn_label(i);
    int lh = pm_font_line_height();
    int lw = pm_text_width(lbl, -1);
    int lx = x + (BTN_W - lw) / 2;
    if (lx < x + 2) lx = x + 2;
    int ly = y + (BTN_H - lh) / 2;
    if (ly < y + 1) ly = y + 1;
    pm_str(lx, ly, lbl, C_TEXT, -1);
}

static void render(void) {
    if (!g_fb) return;
    int lh = pm_font_line_height();
    pm_rect(0, 0, g_fb_w, g_fb_h, C_BG);

    pm_rect(0, 0, g_fb_w, TOPBAR_H, C_TOPBAR);
    pm_outline(0, 0, g_fb_w, TOPBAR_H, 0x808080);
    const char* name = g_pm.file_path[0] ? g_pm.file_path : "<no file>";
    for (const char* q = name; *q; q++) if (*q == '/') name = q + 1;
    pm_str(8, (TOPBAR_H - lh) / 2, name, C_TEXT, -1);

    int prog_y = TOPBAR_H + 30, prog_h = 24, prog_x = 20;
    int prog_w = (int)g_pm.client_width - 40;
    if (prog_w < 100) prog_w = 100;
    int ty = prog_y + (prog_h - lh) / 2;
    if (ty < prog_y + 1) ty = prog_y + 1;

    if (g_pm.loaded) {
        uint32_t total = pm_total_ms(), cur = pm_current_ms();
        int fill = 0;
        if (total > 0) fill = (int)((uint64_t)prog_w * cur / total);
        if (fill < 0) fill = 0;
        if (fill > prog_w) fill = prog_w;
        pm_rect(prog_x, prog_y, prog_w, prog_h, C_PROGBG);
        pm_rect(prog_x, prog_y, fill, prog_h, C_PROGRESS);
        pm_outline(prog_x, prog_y, prog_w, prog_h, 0x404040);
        char t[32], cs[16], ts[16];
        fmt_time(cs, cur); fmt_time(ts, total);
        int p = 0;
        for (int i = 0; cs[i]; i++) t[p++] = cs[i];
        t[p++] = ' '; t[p++] = '/'; t[p++] = ' ';
        for (int i = 0; ts[i]; i++) t[p++] = ts[i];
        t[p] = 0;
        pm_str(prog_x + 4, ty, t, C_TEXT, -1);
    } else {
        pm_rect(prog_x, prog_y, prog_w, prog_h, C_PROGBG);
        pm_outline(prog_x, prog_y, prog_w, prog_h, 0x404040);
        pm_str(prog_x + 4, ty, "--:-- / --:--", C_TEXT, -1);
    }

    if (g_pm.loaded) {
        char info[128];
        int p = 0;
        const char* fmt_name = (g_pm.fmt.type == FMT_WAV) ? "WAV" :
                               (g_pm.fmt.type == FMT_AIFF) ? "AIFF" : "AU";
        for (int i = 0; fmt_name[i]; i++) info[p++] = fmt_name[i];
        info[p++] = ' '; info[p++] = '|'; info[p++] = ' ';
        const char* ch = g_pm.fmt.channels == 2 ? "stereo" : "mono";
        for (int i = 0; ch[i]; i++) info[p++] = ch[i];
        info[p++] = ' ';
        char num[16];
        pozitron_itoa((int)g_pm.fmt.rate, num, 10);
        for (int i = 0; num[i]; i++) info[p++] = num[i];
        info[p++] = 'H'; info[p++] = 'z'; info[p++] = ' ';
        pozitron_itoa((int)g_pm.fmt.bits, num, 10);
        for (int i = 0; num[i]; i++) info[p++] = num[i];
        info[p++] = 'b'; info[p++] = 'i'; info[p++] = 't';
        info[p] = 0;
        pm_str(prog_x, prog_y + prog_h + 8, info, 0x444444, -1);
    }

    for (int i = 0; i < BTN_CNT; i++) draw_btn(i, i == g_pm.pressed_btn, i == g_pm.hover_btn);

    int sy = (int)g_pm.client_height - STATUSBAR_H;
    pm_rect(0, sy, g_fb_w, STATUSBAR_H, C_STATUS);
    pm_rect(0, sy, g_fb_w, 1, 0x808080);
    char st[160]; int p = 0;
    if (g_pm.error_msg[0]) {
        for (int i = 0; g_pm.error_msg[i] && p < 150; i++) st[p++] = g_pm.error_msg[i];
    } else {
        const char* s = g_pm.playing ? "Playing" : (g_pm.paused ? "Paused" : "Stopped");
        for (int i = 0; s[i]; i++) st[p++] = s[i];
        st[p++] = ' '; st[p++] = '|'; st[p++] = ' ';
        s = g_pm.loop ? "Loop" : "NoLoop";
        for (int i = 0; s[i]; i++) st[p++] = s[i];
        st[p++] = ' '; st[p++] = '|'; st[p++] = ' ';
        s = "Vol ";
        for (int i = 0; s[i]; i++) st[p++] = s[i];
        char vs[8]; int vp = (int)g_pm.volume * 100 / 255;
        pozitron_itoa(vp, vs, 10);
        for (int i = 0; vs[i]; i++) st[p++] = vs[i];
        st[p++] = '%';
    }
    st[p] = 0;
    int sty = sy + (STATUSBAR_H - lh) / 2;
    if (sty < sy + 1) sty = sy + 1;
    pm_str(8, sty, st, C_TEXT, -1);

    pozitron_blit(g_pm.window_id, 0, 0, (int)g_pm.client_width, (int)g_pm.client_height, g_fb);
    pozitron_flush_window(g_pm.window_id);
}

static int hit_btn(int mx, int my) {
    int y = btn_y();
    if (my < y || my >= y + BTN_H) return -1;
    for (int i = 0; i < BTN_CNT; i++) {
        int x = btn_x(i);
        if (mx >= x && mx < x + BTN_W) return i;
    }
    return -1;
}

static int hit_progress(int mx, int my) {
    int py = TOPBAR_H + 30, ph = 24, px = 20;
    int pw = (int)g_pm.client_width - 40;
    if (pw < 100) pw = 100;
    return (mx >= px && mx < px + pw && my >= py && my < py + ph);
}

static void handle_click(int mx, int my) {
    int b = hit_btn(mx, my);
    if (b >= 0) {
        switch (b) {
            case BTN_BACK: pm_seek_rel(-5000); break;
            case BTN_PLAY: action_play_pause(); break;
            case BTN_STOP: action_stop(); break;
            case BTN_FWD:  pm_seek_rel(+5000); break;
            case BTN_LOOP: action_loop_toggle(); break;
            case BTN_VOLM: pm_set_volume(-15); break;
            case BTN_VOLP: pm_set_volume(+15); break;
        }
        return;
    }
    if (hit_progress(mx, my) && g_pm.loaded) {
        int px = 20;
        int pw = (int)g_pm.client_width - 40;
        if (pw < 100) pw = 100;
        int rel = mx - px;
        if (rel < 0) rel = 0;
        if (rel > pw) rel = pw;
        uint32_t total = pm_total_ms();
        pm_seek_abs((uint32_t)((uint64_t)total * rel / pw));
        g_pm.dragging_seek = 1;
    }
}

static void handle_drag(int mx) {
    if (!g_pm.dragging_seek || !g_pm.loaded) return;
    int px = 20;
    int pw = (int)g_pm.client_width - 40;
    if (pw < 100) pw = 100;
    int rel = mx - px;
    if (rel < 0) rel = 0;
    if (rel > pw) rel = pw;
    uint32_t total = pm_total_ms();
    pm_seek_abs((uint32_t)((uint64_t)total * rel / pw));
}

int main(int argc, char** argv) {
    poz_memset(&g_pm, 0, sizeof(g_pm));
    g_pm.window_id = -1;
    g_pm.audio_handle = -1;
    g_pm.volume = 0xC0;
    g_pm.hover_btn = -1;
    g_pm.pressed_btn = -1;

    if (!pozitron_audio_available()) {
        pozitron_show_notif(POZ_NOTIF_ERROR, "PozMusic", "No audio device");
        return 1;
    }

    win_params_t wp;
    wp.title = "PozMusic";
    wp.x = 120; wp.y = 100;
    wp.width = DEF_W; wp.height = DEF_H;
    wp.flags = WINDOW_CLOSABLE | WINDOW_MOVABLE | WINDOW_RESIZABLE |
               WINDOW_HAS_TITLE | WINDOW_MINIMIZABLE | WINDOW_MAXIMIZABLE;
    g_pm.window_id = pozitron_create_window(&wp);
    if (g_pm.window_id < 0) return 1;
    if (pozitron_enable_canvas(g_pm.window_id) != 0) {
        pozitron_close_window(g_pm.window_id);
        return 1;
    }
    pozitron_enable_input(g_pm.window_id, 1);

    window_info_t wi;
    if (pozitron_get_window_info(g_pm.window_id, &wi) == 0) {
        g_pm.width = wi.width; g_pm.height = wi.height;
        g_pm.client_width = wi.client_width;
        g_pm.client_height = wi.client_height;
        g_pm.title_height = wi.title_height;
        g_pm.last_width = wi.width; g_pm.last_height = wi.height;
    } else {
        g_pm.width = DEF_W; g_pm.height = DEF_H;
        g_pm.client_width = DEF_W; g_pm.client_height = DEF_H - 20;
        g_pm.title_height = 20;
    }
    if (pm_realloc_fb(g_pm.client_width, g_pm.client_height) != 0) {
        pozitron_close_window(g_pm.window_id);
        return 1;
    }

    if (argc >= 2 && argv && argv[1] && argv[1][0]) {
        if (pm_open_stream(argv[1]) == 0) {
            char title[300];
            poz_strcpy(title, "PozMusic - ");
            const char* fn = argv[1];
            for (const char* q = argv[1]; *q; q++) if (*q == '/') fn = q + 1;
            poz_strcat(title, fn);
            pozitron_set_window_title(g_pm.window_id, title);
        }
    } else {
        poz_strcpy(g_pm.error_msg, "No file (open .wav/.aiff/.au via associations)");
    }

    render();

    int running = 1;
    uint32_t resize_chk = 0;

    while (running) {
        int need = 0;

        if (g_pm.playing && g_pm.min_period > 0) {
            uint32_t total_fed = 0;
            while (total_fed < 64 * 1024) {
                uint32_t n = pm_feed_audio(64 * 1024);
                if (n == 0) break;
                total_fed += n;
            }
            need = 1;
        }

        resize_chk++;
        if (resize_chk >= 3) {
            resize_chk = 0;
            check_resize();
            if (g_pm.needs_layout_update) { g_pm.needs_layout_update = 0; need = 1; }
        }

        event_t ev;
        while (pozitron_poll_event(g_pm.window_id, &ev)) {
            if (ev.type == POZ_EVENT_WINDOW_CLOSE_REQUEST ||
                ev.type == POZ_EVENT_BUTTON_CLICK) { running = 0; break; }
        }
        if (!running) break;

        input_event_t ie;
        while (pozitron_poll_input(g_pm.window_id, &ie)) {
            if (ie.type == POZ_EVENT_MOUSE_MOVE) {
                int b = hit_btn(ie.mouse.x, ie.mouse.y);
                if (b != g_pm.hover_btn) { g_pm.hover_btn = b; need = 1; }
                if (g_pm.dragging_seek) { handle_drag(ie.mouse.x); need = 1; }
            } else if (ie.type == POZ_EVENT_MOUSE_BUTTON) {
                if (pozitron_left_button(ie.mouse.buttons)) {
                    handle_click(ie.mouse.x, ie.mouse.y);
                    need = 1;
                } else {
                    g_pm.dragging_seek = 0;
                    g_pm.pressed_btn = -1;
                    need = 1;
                }
            } else if (ie.type == POZ_EVENT_MOUSE_WHEEL) {
                if (ie.mouse.wheel > 0) pm_set_volume(-10);
                else if (ie.mouse.wheel < 0) pm_set_volume(+10);
                need = 1;
            } else if (ie.type == POZ_EVENT_KEY_DOWN) {
                uint8_t c = ie.key.scancode;
                if (c == POZ_KEY_ESC) { action_stop(); need = 1; }
                else if (c == POZ_KEY_SPACE) { action_play_pause(); need = 1; }
                else if (c == POZ_KEY_LEFT) { pm_seek_rel(-5000); need = 1; }
                else if (c == POZ_KEY_RIGHT) { pm_seek_rel(+5000); need = 1; }
                else if (c == POZ_KEY_UP) { pm_set_volume(+15); need = 1; }
                else if (c == POZ_KEY_DOWN) { pm_set_volume(-15); need = 1; }
                else if (c == POZ_KEY_L) { action_loop_toggle(); need = 1; }
                else if (c == POZ_KEY_S) { action_stop(); need = 1; }
            }
        }

        if (need) render();
        g_frame++;
        pozitron_msleep(FRAME_MS);
    }

    pm_close_stream();
    if (g_fb) { pozitron_free(g_fb); g_fb = 0; }
    pm_free_glyph_cache();
    pozitron_close_window(g_pm.window_id);
    pozitron_exit(0);
    return 0;
}