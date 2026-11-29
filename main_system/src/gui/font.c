#include "gui/font.h"
#include "drivers/vesa.h"
#include "drivers/serial.h"
#include "kernel/memory.h"
#include "fs/vfs.h"
#include "lib/string.h"

static int font_parse(pfont_t* font, const uint8_t* raw, uint32_t size) {
    if (size < sizeof(pfont_header_t)) return -1;

    pfont_header_t* hdr = (pfont_header_t*)raw;
    if (hdr->magic != PFONT_MAGIC || hdr->version != PFONT_VERSION) {
        serial_puts("[FONT] bad magic/version\n");
        return -1;
    }

    uint32_t glyph_bytes = hdr->glyph_count * sizeof(pfont_glyph_t);
    if (sizeof(pfont_header_t) + glyph_bytes + hdr->data_size != size) {
        serial_puts("[FONT] size mismatch\n");
        return -1;
    }

    font->glyphs = (pfont_glyph_t*)kmalloc(glyph_bytes);
    if (!font->glyphs) return -1;
    memcpy(font->glyphs, raw + sizeof(pfont_header_t), glyph_bytes);

    if (hdr->data_size) {
        font->data = (uint8_t*)kmalloc(hdr->data_size);
        if (!font->data) {
            kfree(font->glyphs);
            font->glyphs = NULL;
            return -1;
        }
        memcpy(font->data, raw + sizeof(pfont_header_t) + glyph_bytes, hdr->data_size);
    }

    font->hdr = *hdr;
    font->loaded = 1;
    return 0;
}

int font_load(pfont_t* font, const char* path) {
    if (!font || !path) return -1;
    memset(font, 0, sizeof(*font));

    struct vfs_file* f = NULL;
    if (vfs_open(path, FS_O_RDONLY, &f) != 0 || !f) {
        serial_puts("[FONT] cannot open: ");
        serial_puts(path);
        serial_puts("\n");
        return -1;
    }

    vfs_lseek(f, 0, 2);
    uint32_t size = f->f_pos;
    vfs_lseek(f, 0, 0);
    if (size < sizeof(pfont_header_t)) {
        vfs_close(f);
        return -1;
    }

    uint8_t* raw = (uint8_t*)kmalloc(size);
    if (!raw) { vfs_close(f); return -1; }
    uint32_t br = 0;
    if (vfs_read(f, raw, size, &br) != 0 || br != size) {
        kfree(raw);
        vfs_close(f);
        return -1;
    }
    vfs_close(f);

    int rc = font_parse(font, raw, size);
    kfree(raw);
    if (rc != 0) return rc;

    serial_puts("[FONT] Loaded ");
    serial_puts(path);
    serial_puts(" (");
    serial_puts_num(font->hdr.glyph_count);
    serial_puts(" glyphs, ");
    serial_puts_num(font->hdr.px_size);
    serial_puts("px)\n");
    return 0;
}

int font_load_from_memory(pfont_t* font, const void* data, uint32_t size) {
    if (!font || !data || size == 0) return -1;
    memset(font, 0, sizeof(*font));

    int rc = font_parse(font, (const uint8_t*)data, size);
    if (rc != 0) return rc;

    serial_puts("[FONT] Loaded from memory (");
    serial_puts_num(font->hdr.glyph_count);
    serial_puts(" glyphs, ");
    serial_puts_num(font->hdr.px_size);
    serial_puts("px)\n");
    return 0;
}

void font_unload(pfont_t* font) {
    if (!font) return;
    if (font->glyphs) kfree(font->glyphs);
    if (font->data) kfree(font->data);
    memset(font, 0, sizeof(*font));
}

const pfont_glyph_t* font_find_glyph(const pfont_t* font, uint32_t codepoint) {
    if (!font || !font->loaded) return NULL;
    int lo = 0;
    int hi = (int)font->hdr.glyph_count - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        uint32_t c = font->glyphs[mid].codepoint;
        if (c == codepoint) return &font->glyphs[mid];
        if (c < codepoint) lo = mid + 1;
        else hi = mid - 1;
    }
    return NULL;
}

static const char* utf8_decode(const char* s, uint32_t* cp) {
    if (!s || !*s) { *cp = 0; return s; }
    const uint8_t* p = (const uint8_t*)s;
    if (p[0] < 0x80) { *cp = p[0]; return s + 1; }
    if ((p[0] & 0xE0) == 0xC0 && p[1]) {
        *cp = ((uint32_t)(p[0] & 0x1Fu) << 6) | (uint32_t)(p[1] & 0x3Fu);
        return s + 2;
    }
    if ((p[0] & 0xF0) == 0xE0 && p[1] && p[2]) {
        *cp = ((uint32_t)(p[0] & 0x0Fu) << 12)
            | ((uint32_t)(p[1] & 0x3Fu) << 6)
            | (uint32_t)(p[2] & 0x3Fu);
        return s + 3;
    }
    if ((p[0] & 0xF8) == 0xF0 && p[1] && p[2] && p[3]) {
        *cp = 0xFFFD;
        return s + 4;
    }
    *cp = 0xFFFD;
    return s + 1;
}

int font_measure_text(pfont_t* font, const char* utf8) {
    if (!font || !font->loaded || !utf8) return 0;
    int w = 0;
    const char* p = utf8;
    while (*p) {
        uint32_t cp;
        p = utf8_decode(p, &cp);
        if (!cp) break;
        if (cp == '\n') continue;
        const pfont_glyph_t* g = font_find_glyph(font, cp);
        if (g) w += g->advance;
        else w += (int)font->hdr.px_size / 2;
    }
    return w;
}

static inline void blend_pixel(uint32_t x, uint32_t y, color_t fg, uint8_t a) {
    if (a == 0) return;
    if (a == 255) { vesa_put_pixel(x, y, fg); return; }
    color_t bg = vesa_get_pixel(x, y);
    uint32_t sr = (fg >> 16) & 0xFF;
    uint32_t sg = (fg >> 8) & 0xFF;
    uint32_t sb = fg & 0xFF;
    uint32_t br = (bg >> 16) & 0xFF;
    uint32_t bgc = (bg >> 8) & 0xFF;
    uint32_t bb = bg & 0xFF;
    uint32_t r = (sr * a + br * (255 - a)) / 255;
    uint32_t g = (sg * a + bgc * (255 - a)) / 255;
    uint32_t b = (sb * a + bb * (255 - a)) / 255;
    vesa_put_pixel(x, y, (r << 16) | (g << 8) | b);
}

static int draw_glyph(pfont_t* font, const pfont_glyph_t* g,
                      int32_t x, int32_t y, color_t fg) {
    int gx = x + g->bearing_x;
    int gy = y - g->bearing_y;
    const uint8_t* alpha = font->data + g->data_offset;
    uint32_t sw = vesa_get_width();
    uint32_t sh = vesa_get_height();
    for (uint32_t yy = 0; yy < g->height; yy++) {
        int py = gy + (int)yy;
        if (py < 0 || py >= (int)sh) continue;
        for (uint32_t xx = 0; xx < g->width; xx++) {
            int px = gx + (int)xx;
            if (px < 0 || px >= (int)sw) continue;
            uint8_t a = alpha[yy * g->width + xx];
            if (a) blend_pixel((uint32_t)px, (uint32_t)py, fg, a);
        }
    }
    return g->advance;
}

int font_draw_text(pfont_t* font, uint32_t x, uint32_t y,
                   const char* utf8, color_t fg) {
    if (!font || !font->loaded || !utf8) return 0;

    int32_t cx = (int32_t)x;
    int32_t cy = (int32_t)y + font->hdr.baseline;
    int32_t start_x = cx;

    const char* p = utf8;
    while (*p) {
        uint32_t cp;
        p = utf8_decode(p, &cp);
        if (cp == 0) break;
        if (cp == '\n') {
            cx = start_x;
            cy += (int32_t)font->hdr.line_height;
            continue;
        }
        if (cp == '\r' || cp == '\t') {
            cx += (int32_t)font->hdr.px_size / 2;
            continue;
        }
        const pfont_glyph_t* g = font_find_glyph(font, cp);
        if (!g) {
            cx += (int32_t)font->hdr.px_size / 2;
            continue;
        }
        draw_glyph(font, g, cx, cy, fg);
        cx += g->advance;
    }
    return cx - start_x;
}

int font_draw_text_bg(pfont_t* font, uint32_t x, uint32_t y,
                      const char* utf8, color_t fg, color_t bg) {
    if (!font || !font->loaded || !utf8) return 0;
    uint32_t w = (uint32_t)font_measure_text(font, utf8);
    uint32_t h = font->hdr.line_height;
    vesa_draw_rect(x, y, w, h, bg);
    return font_draw_text(font, x, y, utf8, fg);
}

int font_draw_char(pfont_t* font, uint32_t x, uint32_t y,
                   char c, color_t fg) {
    char buf[2] = { c, '\0' };
    return font_draw_text(font, x, y, buf, fg);
}

static inline void buf_blend_pixel(uint32_t* buf, int32_t w, int32_t h,
                                    int32_t x, int32_t y,
                                    color_t fg, uint8_t a) {
    if (a == 0) return;
    if (x < 0 || x >= w || y < 0 || y >= h) return;
    uint32_t off = (uint32_t)y * (uint32_t)w + (uint32_t)x;
    if (a == 255) { buf[off] = fg; return; }
    color_t bgc = buf[off];
    uint32_t sr = (fg >> 16) & 0xFF;
    uint32_t sg = (fg >> 8) & 0xFF;
    uint32_t sb = fg & 0xFF;
    uint32_t br = (bgc >> 16) & 0xFF;
    uint32_t bg2 = (bgc >> 8) & 0xFF;
    uint32_t bb = bgc & 0xFF;
    uint32_t r = (sr * a + br * (255 - a)) / 255;
    uint32_t g = (sg * a + bg2 * (255 - a)) / 255;
    uint32_t b = (sb * a + bb * (255 - a)) / 255;
    buf[off] = (r << 16) | (g << 8) | b;
}

int font_render_to_buffer(pfont_t* font, const char* utf8,
                          uint32_t* out_buf, int32_t buf_w, int32_t buf_h,
                          color_t fg, color_t bg) {
    if (!font || !font->loaded || !utf8 || !out_buf) return -1;
    if (buf_w <= 0 || buf_h <= 0) return -1;

    uint32_t total = (uint32_t)buf_w * (uint32_t)buf_h;
    for (uint32_t i = 0; i < total; i++) out_buf[i] = bg;

    int32_t cx = 0;
    int32_t cy = font->hdr.baseline;
    int32_t start_x = cx;

    const char* p = utf8;
    while (*p) {
        uint32_t cp;
        p = utf8_decode(p, &cp);
        if (cp == 0) break;
        if (cp == '\n') { cx = start_x; cy += (int32_t)font->hdr.line_height; continue; }
        if (cp == '\r' || cp == '\t') { cx += (int32_t)font->hdr.px_size / 2; continue; }

        const pfont_glyph_t* g = font_find_glyph(font, cp);
        if (!g) { cx += (int32_t)font->hdr.px_size / 2; continue; }

        int gx = cx + g->bearing_x;
        int gy = cy - g->bearing_y;
        const uint8_t* alpha = font->data + g->data_offset;

        for (uint32_t yy = 0; yy < g->height; yy++) {
            for (uint32_t xx = 0; xx < g->width; xx++) {
                uint8_t a = alpha[yy * g->width + xx];
                if (a) buf_blend_pixel(out_buf, buf_w, buf_h,
                                       gx + (int32_t)xx, gy + (int32_t)yy,
                                       fg, a);
            }
        }
        cx += g->advance;
    }
    return 0;
}