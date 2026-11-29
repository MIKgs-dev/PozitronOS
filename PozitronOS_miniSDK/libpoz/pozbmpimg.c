#include "pozbmpimg.h"
#include "pozitron.h"
#include <stdint.h>
#include <stddef.h>

#define POZBMP_HDR_MAX 140

static int pozbmp_read_u16(const uint8_t* p) {
    return (int)p[0] | ((int)p[1] << 8);
}

static int32_t pozbmp_read_i32(const uint8_t* p) {
    return (int32_t)((uint32_t)p[0] | ((uint32_t)p[1] << 8) |
                     ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24));
}

static uint32_t pozbmp_read_u32(const uint8_t* p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static int pozbmp_mask_shift(uint32_t mask) {
    if (mask == 0) return -1;
    int shift = 0;
    while (!(mask & 1) && shift < 32) { mask >>= 1; shift++; }
    return shift;
}

static int pozbmp_mask_bits(uint32_t mask) {
    if (mask == 0) return 0;
    int bits = 0;
    while (mask) { bits += (mask & 1); mask >>= 1; }
    return bits;
}

static uint8_t pozbmp_scale_to_8(uint32_t v, int bits) {
    if (bits <= 0) return 0;
    if (bits >= 8) return (uint8_t)(v & 0xFF);
    uint32_t max_v = (1u << bits) - 1u;
    if (max_v == 0) return 0;
    return (uint8_t)((v * 255u) / max_v);
}

static uint32_t pozbmp_unpack_pixel(uint32_t raw, uint32_t rm, uint32_t gm,
                                    uint32_t bm, uint32_t am) {
    int rs = pozbmp_mask_shift(rm), gs = pozbmp_mask_shift(gm);
    int bs = pozbmp_mask_shift(bm), as = pozbmp_mask_shift(am);
    int rb = pozbmp_mask_bits(rm), gb = pozbmp_mask_bits(gm);
    int bb = pozbmp_mask_bits(bm), ab = pozbmp_mask_bits(am);

    uint8_t r = (rs >= 0 && rb > 0) ? pozbmp_scale_to_8((raw & rm) >> rs, rb) : 0;
    uint8_t g = (gs >= 0 && gb > 0) ? pozbmp_scale_to_8((raw & gm) >> gs, gb) : 0;
    uint8_t b = (bs >= 0 && bb > 0) ? pozbmp_scale_to_8((raw & bm) >> bs, bb) : 0;
    uint8_t a = (as >= 0 && ab > 0) ? pozbmp_scale_to_8((raw & am) >> as, ab) : 255;

    return ((uint32_t)a << 24) | ((uint32_t)r << 16) | ((uint32_t)g << 8) | b;
}

typedef struct { uint8_t blue, green, red, reserved; } pozbmp_color_quad;

pozbmp_t* pozbmp_load(const char* path) {
    if (!path || !path[0]) return NULL;

    int fd = pozitron_vfs_open(path, O_RDONLY);
    if (fd < 0) return NULL;

    uint8_t hdr[POZBMP_HDR_MAX];
    int n = pozitron_vfs_read(fd, hdr, sizeof(hdr));
    if (n < 54) {
        pozitron_vfs_close(fd);
        return NULL;
    }

    if (hdr[0] != 'B' || hdr[1] != 'M') {
        pozitron_vfs_close(fd);
        return NULL;
    }

    uint32_t bfOffBits = pozbmp_read_u32(hdr + 0x0A);
    uint32_t biSize    = pozbmp_read_u32(hdr + 0x0E);

    if (biSize < 12) {
        pozitron_vfs_close(fd);
        return NULL;
    }

    int32_t biWidth = 0, biHeight = 0;
    uint16_t biPlanes = 0, biBitCount = 0;
    uint32_t biCompression = 0;
    uint32_t biColorsUsed = 0;
    uint32_t rm = 0, gm = 0, bm = 0, am = 0;
    int masks_in_header = 0;

    if (biSize == 12) {
        biWidth    = pozbmp_read_u16(hdr + 0x12);
        biHeight   = pozbmp_read_u16(hdr + 0x14);
        biPlanes   = pozbmp_read_u16(hdr + 0x16);
        biBitCount = pozbmp_read_u16(hdr + 0x18);
        biCompression = 0;
    } else {
        biWidth       = pozbmp_read_i32(hdr + 0x12);
        biHeight      = pozbmp_read_i32(hdr + 0x16);
        biPlanes      = pozbmp_read_u16(hdr + 0x1A);
        biBitCount    = pozbmp_read_u16(hdr + 0x1C);
        biCompression = pozbmp_read_u32(hdr + 0x1E);
        biColorsUsed  = pozbmp_read_u32(hdr + 0x2E);

        if (biSize >= 108 && n >= 14 + 108) {
            rm = pozbmp_read_u32(hdr + 0x36);
            gm = pozbmp_read_u32(hdr + 0x3A);
            bm = pozbmp_read_u32(hdr + 0x3E);
            am = pozbmp_read_u32(hdr + 0x42);
            if (rm || gm || bm || am) masks_in_header = 1;
        }
    }

    if (biPlanes != 1) { pozitron_vfs_close(fd); return NULL; }
    if (biWidth <= 0 || biHeight == 0) { pozitron_vfs_close(fd); return NULL; }
    if (biWidth > POZBMP_MAX_DIM) { pozitron_vfs_close(fd); return NULL; }
    int32_t abs_h = biHeight < 0 ? -biHeight : biHeight;
    if (abs_h > POZBMP_MAX_DIM) { pozitron_vfs_close(fd); return NULL; }

    if (biBitCount != 1 && biBitCount != 4 && biBitCount != 8 &&
        biBitCount != 16 && biBitCount != 24 && biBitCount != 32) {
        pozitron_vfs_close(fd);
        return NULL;
    }
    if (biCompression == 1 || biCompression == 2) {
        pozitron_vfs_close(fd);
        return NULL;
    }
    if (biCompression != 0 && biCompression != 3) {
        pozitron_vfs_close(fd);
        return NULL;
    }

    if (biCompression == 3 && !masks_in_header) {
        uint8_t mb[16];
        uint32_t need = (biBitCount == 16) ? 12 : 16;
        if (biSize == 40 && biBitCount >= 16) {
            pozitron_vfs_lseek(fd, 14 + 40, 0);
            if (pozitron_vfs_read(fd, mb, (int)need) >= (int)need) {
                rm = pozbmp_read_u32(mb + 0);
                gm = pozbmp_read_u32(mb + 4);
                bm = pozbmp_read_u32(mb + 8);
                if (need >= 16) am = pozbmp_read_u32(mb + 12);
            }
        }
    }

    if (biCompression == 3 && !masks_in_header &&
        rm == 0 && gm == 0 && bm == 0) {
        if (biBitCount == 16) {
            rm = 0x7C00; gm = 0x03E0; bm = 0x001F; am = 0;
        } else if (biBitCount == 32) {
            rm = 0x00FF0000; gm = 0x0000FF00; bm = 0x000000FF; am = 0xFF000000;
        }
    }
    if (biCompression == 0) {
        if (biBitCount == 16) {
            rm = 0x7C00; gm = 0x03E0; bm = 0x001F; am = 0;
        } else if (biBitCount == 24) {
            rm = 0x00FF0000; gm = 0x0000FF00; bm = 0x000000FF; am = 0;
        } else if (biBitCount == 32) {
            rm = 0x00FF0000; gm = 0x0000FF00; bm = 0x000000FF; am = 0xFF000000;
        }
    }

    uint64_t pc64 = (uint64_t)(uint32_t)biWidth * (uint64_t)(uint32_t)abs_h;
    if (pc64 == 0 || pc64 > 0x40000000ULL) {
        pozitron_vfs_close(fd);
        return NULL;
    }
    uint32_t pixel_count = (uint32_t)pc64;

    uint64_t bytes64 = (uint64_t)pixel_count * sizeof(uint32_t);
    if (bytes64 > 0xFFFFFFF0ULL) {
        pozitron_vfs_close(fd);
        return NULL;
    }

    uint32_t* buffer = (uint32_t*)pozitron_malloc((uint32_t)bytes64);
    if (!buffer) { pozitron_vfs_close(fd); return NULL; }

    pozbmp_color_quad* palette = NULL;
    uint32_t palette_count = 0;

    if (biBitCount <= 8) {
        palette_count = (biColorsUsed > 0) ? biColorsUsed : (1u << biBitCount);
        if (palette_count > 256) palette_count = 256;

        palette = (pozbmp_color_quad*)pozitron_malloc(palette_count * sizeof(pozbmp_color_quad));
        if (!palette) {
            pozitron_free(buffer);
            pozitron_vfs_close(fd);
            return NULL;
        }

        uint32_t pal_offset = 14 + biSize;
        pozitron_vfs_lseek(fd, pal_offset, 0);

        if (biSize == 12) {
            uint8_t e[3];
            for (uint32_t i = 0; i < palette_count; i++) {
                if (pozitron_vfs_read(fd, e, 3) < 3) break;
                palette[i].blue = e[0];
                palette[i].green = e[1];
                palette[i].red = e[2];
                palette[i].reserved = 0;
            }
        } else {
            pozitron_vfs_read(fd, palette, (int)(palette_count * sizeof(pozbmp_color_quad)));
        }
    }

    int bytes_pp = (biBitCount + 7) / 8;
    int row_stride = (biWidth * bytes_pp + 3) & ~3;
    if (row_stride <= 0) {
        if (palette) pozitron_free(palette);
        pozitron_free(buffer);
        pozitron_vfs_close(fd);
        return NULL;
    }

    uint8_t* row_buffer = (uint8_t*)pozitron_malloc((uint32_t)row_stride);
    if (!row_buffer) {
        if (palette) pozitron_free(palette);
        pozitron_free(buffer);
        pozitron_vfs_close(fd);
        return NULL;
    }

    int flip = (biHeight > 0) ? 1 : 0;

    pozitron_vfs_lseek(fd, bfOffBits, 0);

    for (int y = 0; y < abs_h; y++) {
        int r = pozitron_vfs_read(fd, row_buffer, row_stride);
        if (r < row_stride) break;

        int target_y = flip ? (abs_h - 1 - y) : y;
        uint32_t* target_row = buffer + (uint32_t)target_y * (uint32_t)biWidth;

        if (biBitCount == 1) {
            for (int x = 0; x < biWidth; x++) {
                uint8_t byte = row_buffer[x / 8];
                int bit = 7 - (x % 8);
                int idx = (byte >> bit) & 1;
                pozbmp_color_quad pc = (idx < (int)palette_count) ? palette[idx] : (pozbmp_color_quad){0,0,0,0};
                target_row[x] = (0xFFu << 24) | ((uint32_t)pc.red << 16) |
                                ((uint32_t)pc.green << 8) | pc.blue;
            }
        } else if (biBitCount == 4) {
            for (int x = 0; x < biWidth; x++) {
                uint8_t byte = row_buffer[x / 2];
                int idx = (x & 1) ? (byte & 0x0F) : (byte >> 4);
                pozbmp_color_quad pc = (idx < (int)palette_count) ? palette[idx] : (pozbmp_color_quad){0,0,0,0};
                target_row[x] = (0xFFu << 24) | ((uint32_t)pc.red << 16) |
                                ((uint32_t)pc.green << 8) | pc.blue;
            }
        } else if (biBitCount == 8) {
            for (int x = 0; x < biWidth; x++) {
                int idx = row_buffer[x];
                pozbmp_color_quad pc = (idx < (int)palette_count) ? palette[idx] : (pozbmp_color_quad){0,0,0,0};
                target_row[x] = (0xFFu << 24) | ((uint32_t)pc.red << 16) |
                                ((uint32_t)pc.green << 8) | pc.blue;
            }
        } else if (biBitCount == 16) {
            for (int x = 0; x < biWidth; x++) {
                uint16_t raw = (uint16_t)row_buffer[x * 2] |
                               ((uint16_t)row_buffer[x * 2 + 1] << 8);
                target_row[x] = pozbmp_unpack_pixel(raw, rm, gm, bm, am);
            }
        } else if (biBitCount == 24) {
            for (int x = 0; x < biWidth; x++) {
                uint8_t b = row_buffer[x * 3 + 0];
                uint8_t g = row_buffer[x * 3 + 1];
                uint8_t r2 = row_buffer[x * 3 + 2];
                target_row[x] = (0xFFu << 24) | ((uint32_t)r2 << 16) |
                                ((uint32_t)g << 8) | (uint32_t)b;
            }
        } else if (biBitCount == 32) {
            for (int x = 0; x < biWidth; x++) {
                uint32_t raw = pozbmp_read_u32(row_buffer + x * 4);
                if (biCompression == 0) {
                    target_row[x] = raw;
                } else {
                    target_row[x] = pozbmp_unpack_pixel(raw, rm, gm, bm, am);
                }
            }
        }
    }

    if (palette) pozitron_free(palette);
    pozitron_free(row_buffer);
    pozitron_vfs_close(fd);

    pozbmp_t* img = (pozbmp_t*)pozitron_malloc(sizeof(pozbmp_t));
    if (!img) {
        pozitron_free(buffer);
        return NULL;
    }
    img->pixels = buffer;
    img->width  = biWidth;
    img->height = abs_h;
    return img;
}

void pozbmp_free(pozbmp_t* img) {
    if (!img) return;
    if (img->pixels) pozitron_free(img->pixels);
    pozitron_free(img);
}

void pozbmp_draw(pozbmp_t* img, uint32_t* fb, int fb_w, int fb_h,
                 int x, int y, int dst_size) {
    if (!img || !img->pixels || !fb) return;
    if (fb_w <= 0 || fb_h <= 0) return;
    if (img->width <= 0 || img->height <= 0) return;

    int src_w = img->width;
    int src_h = img->height;

    int dw = (dst_size > 0) ? dst_size : src_w;
    int dh = (dst_size > 0) ? dst_size : src_h;
    if (dw <= 0 || dh <= 0) return;

    if (x < 0 || y < 0) return;
    if (x + dw > fb_w || y + dh > fb_h) return;

    int no_scale = (src_w == dw && src_h == dh);

    for (int dy = 0; dy < dh; dy++) {
        int py = y + dy;
        if (py < 0 || py >= fb_h) continue;

        int sy = no_scale ? dy : (dy * src_h / dh);
        if (sy < 0) sy = 0;
        if (sy >= src_h) sy = src_h - 1;

        uint32_t* dst_row = fb + (uint32_t)py * (uint32_t)fb_w;
        const uint32_t* src_row = img->pixels + (uint32_t)sy * (uint32_t)src_w;

        for (int dx = 0; dx < dw; dx++) {
            int px = x + dx;
            if (px < 0 || px >= fb_w) continue;

            int sx = no_scale ? dx : (dx * src_w / dw);
            if (sx < 0) sx = 0;
            if (sx >= src_w) sx = src_w - 1;

            uint32_t color = src_row[sx];
            uint8_t a = (color >> 24) & 0xFF;

            if (a == 0) continue;

            if (a == 255) {
                dst_row[px] = color;
            } else {
                uint32_t bg = dst_row[px];
                uint8_t bg_a = (bg >> 24) & 0xFF;

                if (bg_a == 0) {
                    dst_row[px] = color;
                } else {
                    uint32_t sr = (color >> 16) & 0xFF;
                    uint32_t sg = (color >> 8)  & 0xFF;
                    uint32_t sb = color & 0xFF;
                    uint32_t br = (bg >> 16) & 0xFF;
                    uint32_t bgc = (bg >> 8)  & 0xFF;
                    uint32_t bb = bg & 0xFF;
                    uint32_t r = (sr * a + br * (255 - a)) / 255;
                    uint32_t g = (sg * a + bgc * (255 - a)) / 255;
                    uint32_t b = (sb * a + bb * (255 - a)) / 255;
                    dst_row[px] = (0xFFu << 24) | (r << 16) | (g << 8) | b;
                }
            }
        }
    }
}