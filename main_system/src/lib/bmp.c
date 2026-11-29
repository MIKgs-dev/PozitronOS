#include "lib/bmp.h"
#include "fs/vfs.h"
#include "kernel/memory.h"
#include "drivers/serial.h"
#include <stddef.h>

#define BMP_MAX_DIM 8192

static int bmp_read_u16(const uint8_t* p) {
    return (int)p[0] | ((int)p[1] << 8);
}

static int32_t bmp_read_i32(const uint8_t* p) {
    return (int32_t)((uint32_t)p[0] | ((uint32_t)p[1] << 8) |
                     ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24));
}

static uint32_t bmp_read_u32(const uint8_t* p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static int bmp_mask_shift(uint32_t mask) {
    if (mask == 0) return -1;
    int shift = 0;
    while (!(mask & 1) && shift < 32) { mask >>= 1; shift++; }
    return shift;
}

static int bmp_mask_bits(uint32_t mask) {
    if (mask == 0) return 0;
    int bits = 0;
    while (mask) { bits += (mask & 1); mask >>= 1; }
    return bits;
}

static uint8_t bmp_scale_to_8(uint32_t v, int bits) {
    if (bits <= 0) return 0;
    if (bits >= 8) return (uint8_t)(v & 0xFF);
    uint32_t max_v = (1u << bits) - 1u;
    if (max_v == 0) return 0;
    return (uint8_t)((v * 255u) / max_v);
}

static uint32_t bmp_unpack_pixel(uint32_t raw, uint32_t rm, uint32_t gm,
                                 uint32_t bm, uint32_t am) {
    int rs = bmp_mask_shift(rm), gs = bmp_mask_shift(gm);
    int bs = bmp_mask_shift(bm), as = bmp_mask_shift(am);
    int rb = bmp_mask_bits(rm), gb = bmp_mask_bits(gm);
    int bb = bmp_mask_bits(bm), ab = bmp_mask_bits(am);

    uint8_t r = (rs >= 0 && rb > 0) ? bmp_scale_to_8((raw & rm) >> rs, rb) : 0;
    uint8_t g = (gs >= 0 && gb > 0) ? bmp_scale_to_8((raw & gm) >> gs, gb) : 0;
    uint8_t b = (bs >= 0 && bb > 0) ? bmp_scale_to_8((raw & bm) >> bs, bb) : 0;
    uint8_t a = (as >= 0 && ab > 0) ? bmp_scale_to_8((raw & am) >> as, ab) : 255;

    return ((uint32_t)a << 24) | ((uint32_t)r << 16) | ((uint32_t)g << 8) | b;
}

uint32_t* bmp_load(const char* path, int* width, int* height) {
    if (!path || !width || !height) return NULL;
    *width = 0;
    *height = 0;

    struct vfs_file* file = NULL;
    uint32_t bytes_read = 0;

    if (vfs_open(path, FS_O_RDONLY, &file) != 0) {
        serial_puts("[BMP] cannot open: ");
        serial_puts(path);
        serial_puts("\n");
        return NULL;
    }

    vfs_lseek(file, 0, 2);
    uint32_t file_size = file->f_pos;
    vfs_lseek(file, 0, 0);

    if (file_size < 54) {
        serial_puts("[BMP] file too small\n");
        vfs_close(file);
        return NULL;
    }

    uint8_t hdr[124 + 16];
    uint32_t read_size = sizeof(hdr);
    if (read_size > file_size) read_size = file_size;
    if (vfs_read(file, hdr, read_size, &bytes_read) != 0 || bytes_read < 54) {
        serial_puts("[BMP] header read failed\n");
        vfs_close(file);
        return NULL;
    }

    if (hdr[0] != 'B' || hdr[1] != 'M') {
        serial_puts("[BMP] not a BMP\n");
        vfs_close(file);
        return NULL;
    }

    uint32_t bfOffBits = bmp_read_u32(hdr + 0x0A);
    uint32_t biSize    = bmp_read_u32(hdr + 0x0E);

    if (biSize < 12) {
        serial_puts("[BMP] bad biSize\n");
        vfs_close(file);
        return NULL;
    }

    int32_t biWidth     = 0;
    int32_t biHeight    = 0;
    uint16_t biPlanes   = 0;
    uint16_t biBitCount = 0;
    uint32_t biCompression = 0;
    uint32_t biSizeImage = 0;
    uint32_t biColorsUsed = 0;

    uint32_t rm = 0, gm = 0, bm = 0, am = 0;
    int masks_in_header = 0;

    if (biSize == 12) {
        biWidth     = bmp_read_u16(hdr + 0x12);
        biHeight    = bmp_read_u16(hdr + 0x14);
        biPlanes    = bmp_read_u16(hdr + 0x16);
        biBitCount  = bmp_read_u16(hdr + 0x18);
        biCompression = BMP_BI_RGB;
    } else {
        biWidth      = bmp_read_i32(hdr + 0x12);
        biHeight     = bmp_read_i32(hdr + 0x16);
        biPlanes     = bmp_read_u16(hdr + 0x1A);
        biBitCount   = bmp_read_u16(hdr + 0x1C);
        biCompression = bmp_read_u32(hdr + 0x1E);
        biSizeImage  = bmp_read_u32(hdr + 0x22);
        biColorsUsed = bmp_read_u32(hdr + 0x2E);

        if (biSize >= 108 && bytes_read >= 14 + 108) {
            rm = bmp_read_u32(hdr + 0x36);
            gm = bmp_read_u32(hdr + 0x3A);
            bm = bmp_read_u32(hdr + 0x3E);
            am = bmp_read_u32(hdr + 0x42);
            if (rm || gm || bm || am) masks_in_header = 1;
        }
    }

    if (biPlanes != 1) {
        serial_puts("[BMP] bad planes\n");
        vfs_close(file);
        return NULL;
    }

    if (biWidth <= 0 || biHeight == 0) {
        serial_puts("[BMP] bad dimensions\n");
        vfs_close(file);
        return NULL;
    }
    if (biWidth > BMP_MAX_DIM) biWidth = BMP_MAX_DIM;
    int32_t abs_h = biHeight < 0 ? -biHeight : biHeight;
    if (abs_h > BMP_MAX_DIM) abs_h = BMP_MAX_DIM;

    if (biBitCount != 1 && biBitCount != 4 && biBitCount != 8 &&
        biBitCount != 16 && biBitCount != 24 && biBitCount != 32) {
        serial_puts("[BMP] unsupported bpp\n");
        vfs_close(file);
        return NULL;
    }

    if (biCompression == BMP_BI_RLE8 || biCompression == BMP_BI_RLE4) {
        serial_puts("[BMP] RLE not supported\n");
        vfs_close(file);
        return NULL;
    }
    if (biCompression != BMP_BI_RGB && biCompression != BMP_BI_BITFIELDS) {
        serial_puts("[BMP] unsupported compression\n");
        vfs_close(file);
        return NULL;
    }

    if (biCompression == BMP_BI_BITFIELDS && !masks_in_header) {
        uint8_t mb[16];
        uint32_t need = (biBitCount == 16) ? 12 : 16;
        if (biSize == 40 && biBitCount >= 16) {
            uint32_t pos = 14 + 40;
            vfs_lseek(file, pos, 0);
            if (vfs_read(file, mb, need, &bytes_read) == 0 && bytes_read >= need) {
                rm = bmp_read_u32(mb + 0);
                gm = bmp_read_u32(mb + 4);
                bm = bmp_read_u32(mb + 8);
                if (need >= 16) am = bmp_read_u32(mb + 12);
            }
        }
    }

    if (biCompression == BMP_BI_BITFIELDS && !masks_in_header &&
        rm == 0 && gm == 0 && bm == 0) {
        if (biBitCount == 16) {
            rm = 0x7C00; gm = 0x03E0; bm = 0x001F; am = 0;
        } else if (biBitCount == 32) {
            rm = 0x00FF0000; gm = 0x0000FF00; bm = 0x000000FF; am = 0xFF000000;
        }
    }

    if (biCompression == BMP_BI_RGB) {
        if (biBitCount == 16) {
            rm = 0x7C00; gm = 0x03E0; bm = 0x001F; am = 0;
        } else if (biBitCount == 24) {
            rm = 0x00FF0000; gm = 0x0000FF00; bm = 0x000000FF; am = 0;
        } else if (biBitCount == 32) {
            rm = 0x00FF0000; gm = 0x0000FF00; bm = 0x000000FF; am = 0xFF000000;
        }
    }

    int flip = (biHeight > 0) ? 1 : 0;

    uint32_t pixel_count = (uint32_t)biWidth * (uint32_t)abs_h;
    uint32_t* buffer = (uint32_t*)kmalloc(pixel_count * sizeof(uint32_t));
    if (!buffer) {
        serial_puts("[BMP] out of memory\n");
        vfs_close(file);
        return NULL;
    }

    uint32_t palette_count = 0;
    BMPColorQuad* palette = NULL;

    if (biBitCount <= 8) {
        if (biColorsUsed > 0) palette_count = biColorsUsed;
        else                  palette_count = 1u << biBitCount;
        if (palette_count > 256) palette_count = 256;

        palette = (BMPColorQuad*)kmalloc(palette_count * sizeof(BMPColorQuad));
        if (!palette) {
            kfree(buffer);
            vfs_close(file);
            return NULL;
        }

        uint32_t pal_offset = 14 + biSize;
        if (biSize == 12) pal_offset = 14 + 12;
        vfs_lseek(file, pal_offset, 0);

        if (biSize == 12) {
            uint8_t entry[3];
            for (uint32_t i = 0; i < palette_count; i++) {
                if (vfs_read(file, entry, 3, &bytes_read) != 0 || bytes_read < 3) break;
                palette[i].blue  = entry[0];
                palette[i].green = entry[1];
                palette[i].red   = entry[2];
                palette[i].reserved = 0;
            }
        } else {
            vfs_read(file, palette, palette_count * sizeof(BMPColorQuad), &bytes_read);
        }
    }

    int bytes_pp = (biBitCount + 7) / 8;
    int row_stride = (biWidth * bytes_pp + 3) & ~3;

    uint8_t* row_buffer = (uint8_t*)kmalloc(row_stride);
    if (!row_buffer) {
        if (palette) kfree(palette);
        kfree(buffer);
        vfs_close(file);
        return NULL;
    }

    vfs_lseek(file, bfOffBits, 0);

    for (int y = 0; y < abs_h; y++) {
        int r = vfs_read(file, row_buffer, row_stride, &bytes_read);
        if (r != 0 || bytes_read < (uint32_t)row_stride) break;

        int target_y = flip ? (abs_h - 1 - y) : y;
        uint32_t* target_row = buffer + (uint32_t)target_y * (uint32_t)biWidth;

        if (biBitCount == 1) {
            for (int x = 0; x < biWidth; x++) {
                uint8_t byte = row_buffer[x / 8];
                int bit = 7 - (x % 8);
                int idx = (byte >> bit) & 1;
                BMPColorQuad pc = (idx < (int)palette_count) ? palette[idx] : (BMPColorQuad){0,0,0,0};
                target_row[x] = (0xFFu << 24) | ((uint32_t)pc.red << 16) |
                                ((uint32_t)pc.green << 8) | pc.blue;
            }
        } else if (biBitCount == 4) {
            for (int x = 0; x < biWidth; x++) {
                uint8_t byte = row_buffer[x / 2];
                int idx = (x & 1) ? (byte & 0x0F) : (byte >> 4);
                BMPColorQuad pc = (idx < (int)palette_count) ? palette[idx] : (BMPColorQuad){0,0,0,0};
                target_row[x] = (0xFFu << 24) | ((uint32_t)pc.red << 16) |
                                ((uint32_t)pc.green << 8) | pc.blue;
            }
        } else if (biBitCount == 8) {
            for (int x = 0; x < biWidth; x++) {
                int idx = row_buffer[x];
                BMPColorQuad pc = (idx < (int)palette_count) ? palette[idx] : (BMPColorQuad){0,0,0,0};
                target_row[x] = (0xFFu << 24) | ((uint32_t)pc.red << 16) |
                                ((uint32_t)pc.green << 8) | pc.blue;
            }
        } else if (biBitCount == 16) {
            for (int x = 0; x < biWidth; x++) {
                uint16_t raw = (uint16_t)row_buffer[x * 2] |
                               ((uint16_t)row_buffer[x * 2 + 1] << 8);
                target_row[x] = bmp_unpack_pixel(raw, rm, gm, bm, am);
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
                uint32_t raw = bmp_read_u32(row_buffer + x * 4);
                if (biCompression == BMP_BI_RGB) {
                    target_row[x] = raw;
                } else {
                    target_row[x] = bmp_unpack_pixel(raw, rm, gm, bm, am);
                }
            }
        }
    }

    if (palette) kfree(palette);
    kfree(row_buffer);
    vfs_close(file);

    *width = biWidth;
    *height = abs_h;
    return buffer;
}