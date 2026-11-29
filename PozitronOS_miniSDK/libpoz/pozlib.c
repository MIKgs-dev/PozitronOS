#include "pozlib.h"

const uint8_t poz_font8x8[95][8] = {
    {0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00},
    {0x18,0x3C,0x3C,0x18,0x18,0x00,0x18,0x00},
    {0x36,0x36,0x00,0x00,0x00,0x00,0x00,0x00},
    {0x36,0x36,0x7F,0x36,0x7F,0x36,0x36,0x00},
    {0x0C,0x3E,0x03,0x1E,0x30,0x1F,0x0C,0x00},
    {0x00,0x63,0x66,0x0C,0x18,0x33,0x63,0x00},
    {0x1C,0x36,0x1C,0x3E,0x6B,0x6B,0x37,0x00},
    {0x18,0x18,0x18,0x00,0x00,0x00,0x00,0x00},
    {0x0C,0x18,0x30,0x30,0x30,0x18,0x0C,0x00},
    {0x30,0x18,0x0C,0x0C,0x0C,0x18,0x30,0x00},
    {0x00,0x66,0x3C,0xFF,0x3C,0x66,0x00,0x00},
    {0x00,0x18,0x18,0x7E,0x18,0x18,0x00,0x00},
    {0x00,0x00,0x00,0x00,0x00,0x18,0x18,0x30},
    {0x00,0x00,0x00,0x7E,0x00,0x00,0x00,0x00},
    {0x00,0x00,0x00,0x00,0x00,0x18,0x18,0x00},
    {0x03,0x06,0x0C,0x18,0x30,0x60,0x40,0x00},
    {0x3E,0x63,0x67,0x6F,0x7B,0x63,0x3E,0x00},
    {0x0C,0x1C,0x0C,0x0C,0x0C,0x0C,0x3E,0x00},
    {0x3E,0x63,0x06,0x1C,0x30,0x63,0x7F,0x00},
    {0x3E,0x63,0x06,0x1C,0x06,0x63,0x3E,0x00},
    {0x0E,0x1E,0x36,0x66,0x7F,0x06,0x0F,0x00},
    {0x7F,0x60,0x7C,0x06,0x06,0x63,0x3E,0x00},
    {0x1C,0x30,0x60,0x7C,0x63,0x63,0x3E,0x00},
    {0x7F,0x63,0x06,0x0C,0x18,0x18,0x18,0x00},
    {0x3E,0x63,0x63,0x3E,0x63,0x63,0x3E,0x00},
    {0x3E,0x63,0x63,0x3E,0x03,0x06,0x3C,0x00},
    {0x00,0x18,0x18,0x00,0x00,0x18,0x18,0x00},
    {0x00,0x18,0x18,0x00,0x00,0x18,0x18,0x30},
    {0x0C,0x18,0x30,0x60,0x30,0x18,0x0C,0x00},
    {0x00,0x00,0x7E,0x00,0x7E,0x00,0x00,0x00},
    {0x30,0x18,0x0C,0x03,0x0C,0x18,0x30,0x00},
    {0x3E,0x63,0x06,0x0C,0x18,0x00,0x18,0x00},
    {0x3E,0x63,0x6F,0x6B,0x6F,0x60,0x3E,0x00},
    {0x18,0x3C,0x66,0x66,0x7E,0x66,0x66,0x00},
    {0x7C,0x66,0x66,0x7C,0x66,0x66,0x7C,0x00},
    {0x3C,0x66,0x60,0x60,0x60,0x66,0x3C,0x00},
    {0x78,0x6C,0x66,0x66,0x66,0x6C,0x78,0x00},
    {0x7E,0x60,0x60,0x78,0x60,0x60,0x7E,0x00},
    {0x7E,0x60,0x60,0x78,0x60,0x60,0x60,0x00},
    {0x3C,0x66,0x60,0x6E,0x66,0x66,0x3B,0x00},
    {0x66,0x66,0x66,0x7E,0x66,0x66,0x66,0x00},
    {0x3C,0x18,0x18,0x18,0x18,0x18,0x3C,0x00},
    {0x1E,0x0C,0x0C,0x0C,0x0C,0x6C,0x38,0x00},
    {0x66,0x6C,0x78,0x70,0x78,0x6C,0x66,0x00},
    {0x60,0x60,0x60,0x60,0x60,0x60,0x7E,0x00},
    {0x63,0x77,0x7F,0x6B,0x63,0x63,0x63,0x00},
    {0x66,0x76,0x7E,0x7E,0x6E,0x66,0x66,0x00},
    {0x3C,0x66,0x66,0x66,0x66,0x66,0x3C,0x00},
    {0x7C,0x66,0x66,0x7C,0x60,0x60,0x60,0x00},
    {0x3C,0x66,0x66,0x66,0x66,0x3C,0x0E,0x00},
    {0x7C,0x66,0x66,0x7C,0x78,0x6C,0x66,0x00},
    {0x3E,0x63,0x60,0x3E,0x03,0x63,0x3E,0x00},
    {0x7E,0x18,0x18,0x18,0x18,0x18,0x18,0x00},
    {0x66,0x66,0x66,0x66,0x66,0x66,0x3C,0x00},
    {0x66,0x66,0x66,0x66,0x66,0x3C,0x18,0x00},
    {0x63,0x63,0x63,0x6B,0x7F,0x77,0x63,0x00},
    {0x63,0x63,0x36,0x1C,0x36,0x63,0x63,0x00},
    {0x66,0x66,0x66,0x3C,0x18,0x18,0x18,0x00},
    {0x7F,0x06,0x0C,0x18,0x30,0x60,0x7F,0x00},
    {0x3C,0x30,0x30,0x30,0x30,0x30,0x3C,0x00},
    {0x40,0x20,0x10,0x08,0x04,0x02,0x01,0x00},
    {0x3C,0x0C,0x0C,0x0C,0x0C,0x0C,0x3C,0x00},
    {0x10,0x38,0x6C,0xC6,0x00,0x00,0x00,0x00},
    {0x00,0x00,0x00,0x00,0x00,0x00,0x00,0xFF},
    {0x30,0x18,0x0C,0x00,0x00,0x00,0x00,0x00},
    {0x00,0x00,0x3C,0x06,0x3E,0x66,0x3B,0x00},
    {0x60,0x60,0x7C,0x66,0x66,0x66,0x7C,0x00},
    {0x00,0x00,0x3C,0x66,0x60,0x66,0x3C,0x00},
    {0x06,0x06,0x3E,0x66,0x66,0x66,0x3B,0x00},
    {0x00,0x00,0x3C,0x66,0x7E,0x60,0x3C,0x00},
    {0x0E,0x18,0x3E,0x18,0x18,0x18,0x18,0x00},
    {0x00,0x00,0x3B,0x66,0x66,0x3E,0x06,0x3C},
    {0x60,0x60,0x7C,0x66,0x66,0x66,0x66,0x00},
    {0x18,0x00,0x38,0x18,0x18,0x18,0x3C,0x00},
    {0x06,0x00,0x06,0x06,0x06,0x66,0x3C,0x00},
    {0x60,0x60,0x66,0x6C,0x78,0x6C,0x66,0x00},
    {0x38,0x18,0x18,0x18,0x18,0x18,0x3C,0x00},
    {0x00,0x00,0x66,0x7F,0x7F,0x6B,0x63,0x00},
    {0x00,0x00,0x7C,0x66,0x66,0x66,0x66,0x00},
    {0x00,0x00,0x3C,0x66,0x66,0x66,0x3C,0x00},
    {0x00,0x00,0x7C,0x66,0x66,0x7C,0x60,0x60},
    {0x00,0x00,0x3B,0x66,0x66,0x3E,0x06,0x06},
    {0x00,0x00,0x7C,0x66,0x60,0x60,0x60,0x00},
    {0x00,0x00,0x3E,0x60,0x3C,0x06,0x7C,0x00},
    {0x18,0x18,0x7E,0x18,0x18,0x18,0x0E,0x00},
    {0x00,0x00,0x66,0x66,0x66,0x66,0x3B,0x00},
    {0x00,0x00,0x66,0x66,0x66,0x3C,0x18,0x00},
    {0x00,0x00,0x63,0x6B,0x7F,0x77,0x63,0x00},
    {0x00,0x00,0x63,0x36,0x1C,0x36,0x63,0x00},
    {0x00,0x00,0x66,0x66,0x3E,0x06,0x3C,0x00},
    {0x00,0x00,0x7E,0x0C,0x18,0x30,0x7E,0x00},
    {0x0E,0x18,0x18,0x70,0x18,0x18,0x0E,0x00},
    {0x18,0x18,0x18,0x00,0x18,0x18,0x18,0x00},
    {0x70,0x18,0x18,0x0E,0x18,0x18,0x70,0x00},
    {0x3B,0x6E,0x00,0x00,0x00,0x00,0x00,0x00}
};

size_t poz_strlen(const char* s) {
    size_t n = 0;
    if (!s) return 0;
    while (s[n]) n++;
    return n;
}

char* poz_strcpy(char* d, const char* s) {
    if (!d || !s) return d;
    char* p = d;
    while (*s) *p++ = *s++;
    *p = '\0';
    return d;
}

char* poz_strncpy(char* d, const char* s, size_t n) {
    if (!d || !s || n == 0) return d;
    size_t i;
    for (i = 0; i < n && s[i]; i++) d[i] = s[i];
    for (; i < n; i++) d[i] = '\0';
    return d;
}

char* poz_strcat(char* d, const char* s) {
    if (!d || !s) return d;
    char* p = d;
    while (*p) p++;
    while (*s) *p++ = *s++;
    *p = '\0';
    return d;
}

int poz_strcmp(const char* a, const char* b) {
    if (!a || !b) return (a == b) ? 0 : (a ? 1 : -1);
    while (*a && (*a == *b)) { a++; b++; }
    return (int)(unsigned char)*a - (int)(unsigned char)*b;
}

int poz_strncmp(const char* a, const char* b, size_t n) {
    if (!a || !b || n == 0) return 0;
    while (n > 0 && *a && (*a == *b)) { a++; b++; n--; }
    if (n == 0) return 0;
    return (int)(unsigned char)*a - (int)(unsigned char)*b;
}

char* poz_strchr(const char* s, int c) {
    if (!s) return NULL;
    while (*s) {
        if (*s == (char)c) return (char*)s;
        s++;
    }
    if ((char)c == '\0') return (char*)s;
    return NULL;
}

char* poz_strrchr(const char* s, int c) {
    if (!s) return NULL;
    const char* last = NULL;
    while (*s) {
        if (*s == (char)c) last = s;
        s++;
    }
    if ((char)c == '\0') return (char*)s;
    return (char*)last;
}

void* poz_memcpy(void* d, const void* s, size_t n) {
    if (!d || !s) return d;
    uint8_t* dd = (uint8_t*)d;
    const uint8_t* ss = (const uint8_t*)s;
    for (size_t i = 0; i < n; i++) dd[i] = ss[i];
    return d;
}

void* poz_memset(void* d, int c, size_t n) {
    if (!d) return d;
    uint8_t* dd = (uint8_t*)d;
    for (size_t i = 0; i < n; i++) dd[i] = (uint8_t)c;
    return d;
}

void poz_memmove(void* d, const void* s, size_t n) {
    if (!d || !s || n == 0) return;
    uint8_t* dd = (uint8_t*)d;
    const uint8_t* ss = (const uint8_t*)s;
    if (dd == ss) return;
    if (dd < ss) {
        for (size_t i = 0; i < n; i++) dd[i] = ss[i];
    } else {
        for (size_t i = n; i > 0; i--) dd[i - 1] = ss[i - 1];
    }
}

void poz_str_toupper(char* s) {
    if (!s) return;
    while (*s) {
        if (*s >= 'a' && *s <= 'z') *s = *s - 'a' + 'A';
        s++;
    }
}

void poz_str_tolower(char* s) {
    if (!s) return;
    while (*s) {
        if (*s >= 'A' && *s <= 'Z') *s = *s - 'A' + 'a';
        s++;
    }
}

void poz_str_rtrim(char* s) {
    if (!s) return;
    int len = (int)poz_strlen(s);
    while (len > 0) {
        char c = s[len - 1];
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
            s[--len] = '\0';
        } else break;
    }
}

int poz_fb_alloc(poz_fb_t* fb, uint32_t w, uint32_t h) {
    if (!fb) return -1;
    if (w == 0 || h == 0) return -1;
    if (w > 0x4000 || h > 0x4000) return -1;

    uint32_t bytes = w * h * sizeof(uint32_t);
    uint32_t* px = (uint32_t*)pozitron_malloc(bytes);
    if (!px) return -1;

    if (fb->pixels) pozitron_free(fb->pixels);

    fb->pixels = px;
    fb->width  = w;
    fb->height = h;
    return 0;
}

void poz_fb_free(poz_fb_t* fb) {
    if (!fb) return;
    if (fb->pixels) pozitron_free(fb->pixels);
    fb->pixels = NULL;
    fb->width = 0;
    fb->height = 0;
}

int poz_fb_resize(poz_fb_t* fb, uint32_t w, uint32_t h) {
    if (!fb) return -1;
    if (fb->pixels && fb->width == w && fb->height == h) return 0;
    return poz_fb_alloc(fb, w, h);
}

void poz_fb_clear(poz_fb_t* fb, uint32_t color) {
    if (!fb || !fb->pixels) return;
    uint32_t total = fb->width * fb->height;
    for (uint32_t i = 0; i < total; i++) fb->pixels[i] = color;
}

void poz_draw_pixel(poz_fb_t* fb, int x, int y, uint32_t color) {
    if (!fb || !fb->pixels) return;
    if (x < 0 || y < 0 || x >= (int)fb->width || y >= (int)fb->height) return;
    fb->pixels[y * fb->width + x] = color;
}

void poz_draw_rect(poz_fb_t* fb, int x, int y, int w, int h, uint32_t color) {
    if (!fb || !fb->pixels) return;
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > (int)fb->width)  w = (int)fb->width  - x;
    if (y + h > (int)fb->height) h = (int)fb->height - y;
    if (w <= 0 || h <= 0) return;

    for (int row = 0; row < h; row++) {
        uint32_t* p = fb->pixels + (y + row) * fb->width + x;
        for (int col = 0; col < w; col++) p[col] = color;
    }
}

void poz_draw_rect_outline(poz_fb_t* fb, int x, int y, int w, int h, uint32_t color) {
    poz_draw_rect(fb, x, y, w, 1, color);
    poz_draw_rect(fb, x, y + h - 1, w, 1, color);
    poz_draw_rect(fb, x, y, 1, h, color);
    poz_draw_rect(fb, x + w - 1, y, 1, h, color);
}

void poz_draw_line(poz_fb_t* fb, int x0, int y0, int x1, int y1, uint32_t color) {
    int dx = x1 > x0 ? x1 - x0 : x0 - x1;
    int dy = y1 > y0 ? y1 - y0 : y0 - y1;
    int sx = x0 < x1 ? 1 : -1;
    int sy = y0 < y1 ? 1 : -1;
    int err = dx - dy;

    while (1) {
        poz_draw_pixel(fb, x0, y0, color);
        if (x0 == x1 && y0 == y1) break;
        int e2 = 2 * err;
        if (e2 > -dy) { err -= dy; x0 += sx; }
        if (e2 <  dx) { err += dx; y0 += sy; }
    }
}

void poz_draw_char(poz_fb_t* fb, int x, int y, char c, uint32_t color) {
    if (!fb || !fb->pixels) return;
    if (c < 32 || c > 126) c = '?';
    const uint8_t* glyph = poz_font8x8[c - 32];
    for (int py = 0; py < POZ_FONT_H; py++) {
        uint8_t row = glyph[py];
        int yy = y + py;
        if (yy < 0 || yy >= (int)fb->height) continue;
        uint32_t* p = fb->pixels + yy * fb->width;
        for (int px = 0; px < POZ_FONT_W; px++) {
            if (row & (0x80 >> px)) {
                int xx = x + px;
                if (xx >= 0 && xx < (int)fb->width) p[xx] = color;
            }
        }
    }
}

void poz_draw_string(poz_fb_t* fb, int x, int y, const char* s, uint32_t color, int max_chars) {
    if (!fb || !s) return;
    int cx = x, n = 0;
    while (*s && (max_chars < 0 || n < max_chars)) {
        poz_draw_char(fb, cx, y, *s, color);
        cx += POZ_FONT_W;
        s++;
        n++;
    }
}

void poz_draw_text_clipped(poz_fb_t* fb, int x, int y, int max_w,
                           const char* s, uint32_t color) {
    if (!fb || !s || max_w <= 0) return;
    int max_chars = max_w / POZ_FONT_W;
    if (max_chars < 1) max_chars = 1;
    uint32_t len = (uint32_t)poz_strlen(s);

    if ((int)len <= max_chars) {
        poz_draw_string(fb, x, y, s, color, -1);
        return;
    }

    char tmp[256];
    int copy = max_chars - 3;
    if (copy < 0) copy = 0;
    if (copy > 255) copy = 255;
    for (int i = 0; i < copy; i++) tmp[i] = s[i];
    for (int i = 0; i < 3; i++) tmp[copy + i] = '.';
    tmp[copy + 3] = '\0';
    poz_draw_string(fb, x, y, tmp, color, -1);
}

uint32_t poz_color_blend(uint32_t a, uint32_t b, uint8_t t) {
    uint32_t ar = (a >> 16) & 0xFF, ag = (a >> 8) & 0xFF, ab = a & 0xFF;
    uint32_t br = (b >> 16) & 0xFF, bg = (b >> 8) & 0xFF, bb = b & 0xFF;
    uint32_t r = (ar * (255 - t) + br * t) / 255;
    uint32_t g = (ag * (255 - t) + bg * t) / 255;
    uint32_t bl = (ab * (255 - t) + bb * t) / 255;
    return (r << 16) | (g << 8) | bl;
}

/* ---------- UTF-8 helpers ---------- */

int poz_utf8_encode(uint32_t cp, char out[4]) {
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

int poz_utf8_decode_one(const char* s, uint32_t* out_cp, int* out_len) {
    if (!s || !out_cp || !out_len) return -1;
    const unsigned char* p = (const unsigned char*)s;
    if (!p[0]) return 0;
    if (p[0] < 0x80) { *out_cp = p[0]; *out_len = 1; return 1; }
    if ((p[0] & 0xE0) == 0xC0) {
        if ((p[1] & 0xC0) != 0x80) return -1;
        *out_cp = ((uint32_t)(p[0] & 0x1F) << 6) | (uint32_t)(p[1] & 0x3F);
        *out_len = 2; return 1;
    }
    if ((p[0] & 0xF0) == 0xE0) {
        if ((p[1] & 0xC0) != 0x80 || (p[2] & 0xC0) != 0x80) return -1;
        *out_cp = ((uint32_t)(p[0] & 0x0F) << 12) |
                  ((uint32_t)(p[1] & 0x3F) << 6) |
                  (uint32_t)(p[2] & 0x3F);
        *out_len = 3; return 1;
    }
    if ((p[0] & 0xF8) == 0xF0) {
        if ((p[1] & 0xC0) != 0x80 || (p[2] & 0xC0) != 0x80 || (p[3] & 0xC0) != 0x80) return -1;
        *out_cp = ((uint32_t)(p[0] & 0x07) << 18) |
                  ((uint32_t)(p[1] & 0x3F) << 12) |
                  ((uint32_t)(p[2] & 0x3F) << 6) |
                  (uint32_t)(p[3] & 0x3F);
        *out_len = 4; return 1;
    }
    return -1;
}

int poz_utf8_strlen(const char* s) {
    if (!s) return 0;
    int n = 0;
    int pos = 0;
    while (s[pos]) {
        uint32_t cp;
        int l;
        if (poz_utf8_decode_one(s + pos, &cp, &l) <= 0) break;
        pos += l;
        n++;
    }
    return n;
}

int poz_utf8_byte_len(uint32_t cp) {
    if (cp < 0x80) return 1;
    if (cp < 0x800) return 2;
    if (cp < 0x10000) return 3;
    if (cp < 0x110000) return 4;
    return 0;
}

/* ---------- System font 12px cache / renderer ---------- */

#define POZ_GLYPH_CACHE_CAP 1024

typedef struct {
    uint32_t  cp;
    int32_t   w;
    int32_t   h;
    int32_t   advance;
    uint32_t* px;
    uint8_t   valid;
    uint8_t   has_px;
} poz_glyph_t;

static poz_glyph_t g_glyphs[POZ_GLYPH_CACHE_CAP];
static int         g_glyph_count = 0;
static uint32_t    g_font_px     = 0;
static int32_t     g_line_h      = 0;
static int32_t     g_space_w     = 0;

static poz_glyph_t* poz_glyph_lookup(uint32_t cp, int create) {
    for (int i = 0; i < g_glyph_count; i++) {
        if (g_glyphs[i].valid && g_glyphs[i].cp == cp) return &g_glyphs[i];
    }
    if (!create) return NULL;
    if (g_glyph_count >= POZ_GLYPH_CACHE_CAP) return NULL;

    uint32_t px_sz = (g_font_px > 0) ? g_font_px : 12;
    poz_glyph_t* g = &g_glyphs[g_glyph_count];
    poz_memset(g, 0, sizeof(*g));
    g->cp = cp;

    char utf8[8];
    int n = poz_utf8_encode(cp, utf8);
    if (n <= 0) return NULL;
    utf8[n] = '\0';

    font_measure_t m;
    if (pozitron_font_measure(utf8, px_sz, &m) != 0 || m.width <= 0 || m.height <= 0) {
        return NULL;
    }

    g->w = m.width;
    g->h = m.height;
    g->advance = m.width;

    uint32_t total = (uint32_t)g->w * (uint32_t)g->h;
    g->px = (uint32_t*)pozitron_malloc(total * sizeof(uint32_t));
    if (g->px) {
        for (uint32_t i = 0; i < total; i++) g->px[i] = 0;
        if (pozitron_font_render_rgba(utf8, px_sz,
                                      0x00FFFFFFu, 0x00000000u,
                                      g->px) == 0) {
            g->has_px = 1;
        } else {
            pozitron_free(g->px);
            g->px = NULL;
        }
    }

    g->valid = 1;
    g_glyph_count++;
    return g;
}

int poz_font_init(uint32_t px) {
    if (g_font_px == px && g_line_h > 0) return 0;

    for (int i = 0; i < g_glyph_count; i++) {
        if (g_glyphs[i].px) pozitron_free(g_glyphs[i].px);
        g_glyphs[i].px = NULL;
    }
    poz_memset(g_glyphs, 0, sizeof(g_glyphs));
    g_glyph_count = 0;
    g_line_h = 0;
    g_space_w = 0;
    g_font_px = (px > 0) ? px : 12;

    font_measure_t m;
    if (pozitron_font_measure("Ag", g_font_px, &m) == 0 && m.height > 0) {
        g_line_h = m.height;
    } else {
        g_line_h = (int32_t)g_font_px + 2;
    }
    return 0;
}

int poz_font_line_height(void) {
    if (g_line_h <= 0) poz_font_init(12);
    return g_line_h;
}

int poz_font_space_width(void) {
    if (g_space_w > 0) return g_space_w;
    if (g_line_h <= 0) poz_font_init(12);
    poz_glyph_t* sp = poz_glyph_lookup(' ', 1);
    if (sp && sp->advance > 0) {
        g_space_w = sp->advance;
    } else {
        g_space_w = (int32_t)g_font_px / 2 > 0 ? (int32_t)g_font_px / 2 : 4;
    }
    return g_space_w;
}

int poz_text_width_utf8(const char* s) {
    if (!s) return 0;
    if (g_line_h <= 0) poz_font_init(12);
    int total = 0;
    int pos = 0;
    while (s[pos]) {
        uint32_t cp;
        int l;
        if (poz_utf8_decode_one(s + pos, &cp, &l) <= 0) break;
        poz_glyph_t* g = poz_glyph_lookup(cp, 1);
        total += (g && g->advance > 0) ? g->advance : poz_font_space_width();
        pos += l;
    }
    return total;
}

int poz_text_prefix_width_utf8(const char* s, int nbytes) {
    if (!s || nbytes <= 0) return 0;
    if (g_line_h <= 0) poz_font_init(12);
    int total = 0;
    int pos = 0;
    while (s[pos] && pos < nbytes) {
        uint32_t cp;
        int l;
        if (poz_utf8_decode_one(s + pos, &cp, &l) <= 0) break;
        if (pos + l > nbytes) break;
        poz_glyph_t* g = poz_glyph_lookup(cp, 1);
        total += (g && g->advance > 0) ? g->advance : poz_font_space_width();
        pos += l;
    }
    return total;
}

int poz_text_measure_utf8(const char* s, int* out_w, int* out_h) {
    if (out_w) *out_w = poz_text_width_utf8(s);
    if (out_h) *out_h = poz_font_line_height();
    return 0;
}

static inline uint32_t poz_pixel_coverage(uint32_t s) {
    uint32_t a = (s >> 24) & 0xFF;
    uint32_t r = (s >> 16) & 0xFF;
    uint32_t g = (s >>  8) & 0xFF;
    uint32_t b = (s      ) & 0xFF;
    uint32_t lum = r;
    if (g > lum) lum = g;
    if (b > lum) lum = b;
    return (a > lum) ? a : lum;
}

static void poz_glyph_blend(poz_fb_t* fb, int x, int y,
                            const poz_glyph_t* g, uint32_t color) {
    if (!fb || !fb->pixels || !g || !g->px || !g->has_px) return;

    uint32_t cr = (color >> 16) & 0xFF;
    uint32_t cg = (color >>  8) & 0xFF;
    uint32_t cb = (color      ) & 0xFF;

    int lh = poz_font_line_height();
    int base_y = (g->h < lh) ? (y + lh - g->h) : y;

    for (int py = 0; py < g->h; py++) {
        int yy = base_y + py;
        if (yy < 0 || yy >= (int)fb->height) continue;
        uint32_t* dst_row = fb->pixels + yy * fb->width;
        const uint32_t* src_row = g->px + py * g->w;
        for (int px = 0; px < g->w; px++) {
            int xx = x + px;
            if (xx < 0 || xx >= (int)fb->width) continue;
            uint32_t a = poz_pixel_coverage(src_row[px]);
            if (a == 0) continue;
            if (a >= 250) {
                dst_row[xx] = (cr << 16) | (cg << 8) | cb;
            } else {
                uint32_t d = dst_row[xx];
                uint32_t dr = (d >> 16) & 0xFF;
                uint32_t dg = (d >>  8) & 0xFF;
                uint32_t db = (d      ) & 0xFF;
                uint32_t r = (cr * a + dr * (255 - a)) / 255;
                uint32_t gg = (cg * a + dg * (255 - a)) / 255;
                uint32_t b = (cb * a + db * (255 - a)) / 255;
                dst_row[xx] = (r << 16) | (gg << 8) | b;
            }
        }
    }
}

int poz_draw_glyph_utf8(poz_fb_t* fb, int x, int y, uint32_t cp, uint32_t color) {
    if (!fb || !fb->pixels) return 0;
    if (g_line_h <= 0) poz_font_init(12);
    poz_glyph_t* g = poz_glyph_lookup(cp, 1);
    if (!g || !g->valid) return poz_font_space_width();
    if (g->has_px && g->px) {
        poz_glyph_blend(fb, x, y, g, color);
    }
    return (g->advance > 0) ? g->advance : poz_font_space_width();
}

int poz_draw_text_utf8(poz_fb_t* fb, int x, int y, const char* s, uint32_t color) {
    if (!fb || !s) return x;
    if (g_line_h <= 0) poz_font_init(12);
    int cx = x;
    int pos = 0;
    while (s[pos]) {
        uint32_t cp;
        int l;
        if (poz_utf8_decode_one(s + pos, &cp, &l) <= 0) break;
        int adv = poz_draw_glyph_utf8(fb, cx, y, cp, color);
        if (adv <= 0) adv = poz_font_space_width();
        cx += adv;
        pos += l;
    }
    return cx;
}

void poz_draw_text_utf8_clipped(poz_fb_t* fb, int x, int y, int max_w,
                                const char* s, uint32_t color) {
    if (!fb || !s || max_w <= 0) return;
    if (g_line_h <= 0) poz_font_init(12);

    int full_w = poz_text_width_utf8(s);
    if (full_w <= max_w) {
        poz_draw_text_utf8(fb, x, y, s, color);
        return;
    }

    int ell_w = poz_text_width_utf8("...");
    int limit_w = max_w - ell_w;
    if (limit_w < 1) limit_w = 1;

    int cx = x;
    int pos = 0;
    int consumed = 0;
    while (s[pos]) {
        uint32_t cp;
        int l;
        if (poz_utf8_decode_one(s + pos, &cp, &l) <= 0) break;
        poz_glyph_t* g = poz_glyph_lookup(cp, 1);
        int adv = (g && g->advance > 0) ? g->advance : poz_font_space_width();
        if (consumed + adv > limit_w) break;
        int drawn = poz_draw_glyph_utf8(fb, cx, y, cp, color);
        if (drawn <= 0) drawn = poz_font_space_width();
        cx += drawn;
        consumed += adv;
        pos += l;
    }
    poz_draw_text_utf8(fb, cx, y, "...", color);
}