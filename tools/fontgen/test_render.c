#include "pfont_read.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

static int save_bmp(const char* path, int w, int h, const uint32_t* pixels) {
    FILE* fp = fopen(path, "wb");
    if (!fp) return -1;

    uint32_t row_size = (uint32_t)w * 4;
    uint32_t pixel_data_size = row_size * (uint32_t)h;
    uint32_t file_size = 14 + 40 + pixel_data_size;

    uint8_t hdr[14] = {
        'B', 'M',
        (uint8_t)(file_size),
        (uint8_t)(file_size >> 8),
        (uint8_t)(file_size >> 16),
        (uint8_t)(file_size >> 24),
        0, 0, 0, 0,
        54, 0, 0, 0
    };
    fwrite(hdr, 1, 14, fp);

    uint8_t info[40] = {0};
    info[0] = 40;
    info[4] = (uint8_t)(w);
    info[5] = (uint8_t)(w >> 8);
    info[6] = (uint8_t)(w >> 16);
    info[7] = (uint8_t)(w >> 24);
    info[8] = (uint8_t)(h);
    info[9] = (uint8_t)(h >> 8);
    info[10] = (uint8_t)(h >> 16);
    info[11] = (uint8_t)(h >> 24);
    info[12] = 1;
    info[14] = 32;
    info[20] = (uint8_t)(pixel_data_size);
    info[21] = (uint8_t)(pixel_data_size >> 8);
    info[22] = (uint8_t)(pixel_data_size >> 16);
    info[23] = (uint8_t)(pixel_data_size >> 24);
    fwrite(info, 1, 40, fp);

    for (int y = h - 1; y >= 0; y--) {
        for (int x = 0; x < w; x++) {
            uint32_t c = pixels[y * w + x];
            uint8_t b = (uint8_t)(c & 0xFF);
            uint8_t g = (uint8_t)((c >> 8) & 0xFF);
            uint8_t r = (uint8_t)((c >> 16) & 0xFF);
            uint8_t a = (uint8_t)((c >> 24) & 0xFF);
            fputc(b, fp);
            fputc(g, fp);
            fputc(r, fp);
            fputc(a, fp);
        }
    }
    fclose(fp);
    return 0;
}

static int draw_line(loaded_font_t* f, uint32_t* px, int W, int H,
                     int x, int y, const char* utf8, uint32_t color) {
    const uint8_t* p = (const uint8_t*)utf8;
    int cx = x;
    while (*p) {
        uint32_t cp;
        if (*p < 0x80) {
            cp = *p++;
        } else if ((*p & 0xE0) == 0xC0 && p[1]) {
            cp = ((uint32_t)(p[0] & 0x1F) << 6) | (uint32_t)(p[1] & 0x3F);
            p += 2;
        } else if ((*p & 0xF0) == 0xE0 && p[1] && p[2]) {
            cp = ((uint32_t)(p[0] & 0x0F) << 12)
               | ((uint32_t)(p[1] & 0x3F) << 6)
               | (uint32_t)(p[2] & 0x3F);
            p += 3;
        } else if ((*p & 0xF8) == 0xF0 && p[1] && p[2] && p[3]) {
            cp = 0xFFFD;
            p += 4;
        } else {
            p++;
            continue;
        }

        const pfont_glyph_t* g = pfont_find(f, cp);
        if (!g) { cx += (int)f->hdr.px_size / 2; continue; }

        int gx = cx + g->bearing_x;
        int gy = y - g->bearing_y;
        const uint8_t* alpha = f->data + g->data_offset;
        uint8_t r = (color >> 16) & 0xFF;
        uint8_t gg = (color >> 8) & 0xFF;
        uint8_t b = color & 0xFF;
        for (int yy = 0; yy < g->height; yy++) {
            int py = gy + yy;
            if (py < 0 || py >= H) continue;
            for (int xx = 0; xx < g->width; xx++) {
                int pxx = gx + xx;
                if (pxx < 0 || pxx >= W) continue;
                uint8_t a = alpha[yy * g->width + xx];
                if (!a) continue;
                uint32_t dst = px[py * W + pxx];
                uint32_t dr = (dst >> 16) & 0xFF;
                uint32_t dg = (dst >> 8) & 0xFF;
                uint32_t db = dst & 0xFF;
                uint32_t nr = (r * a + dr * (255 - a)) / 255;
                uint32_t ng = (gg * a + dg * (255 - a)) / 255;
                uint32_t nb = (b * a + db * (255 - a)) / 255;
                px[py * W + pxx] = 0xFF000000 | (nr << 16) | (ng << 8) | nb;
            }
        }
        cx += g->advance;
    }
    return cx;
}

int main(int argc, char** argv) {
    if (argc < 3) {
        fprintf(stderr, "usage: test_render <font.pfont> <out.bmp>\n");
        return 1;
    }
    loaded_font_t f;
    if (pfont_load(argv[1], &f) != 0) {
        fprintf(stderr, "cannot load %s\n", argv[1]);
        return 1;
    }
    printf("loaded %s: %u glyphs, %u px, line_height=%u baseline=%d\n",
           argv[1], f.hdr.glyph_count, f.hdr.px_size,
           f.hdr.line_height, f.hdr.baseline);

    int W = 900;
    int H = 200;
    uint32_t* px = malloc(sizeof(uint32_t) * W * H);
    if (!px) { pfont_unload(&f); return 1; }
    for (int i = 0; i < W * H; i++) px[i] = 0xFFFFFFFF;

    int y = f.hdr.baseline + 5;
    draw_line(&f, px, W, H, 10, y,
              "Hello, World! The quick brown fox jumps over the lazy dog 0123456789",
              0xFF000000);
    y += f.hdr.line_height + 4;
    draw_line(&f, px, W, H, 10, y,
              "Привет, мир! Съешь ещё этих мягких французских булок, да выпей чаю.",
              0xFF000000);
    y += f.hdr.line_height + 4;
    draw_line(&f, px, W, H, 10, y,
              "ЙЁЙ ёж щука «кавычки» — тире … многоточие ①②③ € £ ¥",
              0xFF000000);
    y += f.hdr.line_height + 4;
    draw_line(&f, px, W, H, 10, y,
              "Symbols: ← ↑ → ↓ ☀ ☁ ☂ ★ ☆ ■ □ ▲ ▶ ⌚ ⏰",
              0xFF000000);

    save_bmp(argv[2], W, H, px);
    free(px);
    pfont_unload(&f);
    printf("wrote %s (%dx%d)\n", argv[2], W, H);
    return 0;
}