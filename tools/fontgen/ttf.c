#include "ttf.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

static uint16_t rd16(const uint8_t* p) { return (uint16_t)((p[0] << 8) | p[1]); }
static int16_t  rds16(const uint8_t* p) { return (int16_t)((p[0] << 8) | p[1]); }
static uint32_t rd32(const uint8_t* p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16)
         | ((uint32_t)p[2] << 8)  | (uint32_t)p[3];
}

static uint32_t ttf_find_table(ttf_font_t* f, const char* tag) {
    if (f->size < 12) return 0;
    uint16_t num_tables = rd16(f->data + 4);
    if (12u + 16u * num_tables > f->size) return 0;
    for (uint16_t i = 0; i < num_tables; i++) {
        const uint8_t* rec = f->data + 12 + i * 16;
        if (memcmp(rec, tag, 4) == 0) {
            uint32_t off = rd32(rec + 8);
            uint32_t len = rd32(rec + 12);
            if (off > f->size || off + len > f->size) return 0;
            return off;
        }
    }
    return 0;
}

int ttf_open(ttf_font_t* f, const uint8_t* data, uint32_t size) {
    memset(f, 0, sizeof(*f));
    if (size < 12) return -1;
    if (data[0] != 0x00 || data[1] != 0x01 || data[2] != 0x00 || data[3] != 0x00) {
        if (!(data[0] == 't' && data[1] == 'r' && data[2] == 'u' && data[3] == 'e'))
            return -2;
    }

    f->data = data;
    f->size = size;

    f->head_off = ttf_find_table(f, "head");
    f->hhea_off = ttf_find_table(f, "hhea");
    f->maxp_off = ttf_find_table(f, "maxp");
    f->glyf_off = ttf_find_table(f, "glyf");
    f->loca_off = ttf_find_table(f, "loca");
    f->cmap_off = ttf_find_table(f, "cmap");

    if (!f->head_off || !f->hhea_off || !f->maxp_off ||
        !f->glyf_off || !f->loca_off || !f->cmap_off) {
        return -3;
    }

    const uint8_t* head = f->data + f->head_off;
    f->units_per_em = rd16(head + 18);
    if (f->units_per_em == 0) return -4;
    f->xmin = rds16(head + 36);
    f->ymin = rds16(head + 38);
    f->xmax = rds16(head + 40);
    f->ymax = rds16(head + 42);

    const uint8_t* hhea = f->data + f->hhea_off;
    f->ascent  = rds16(hhea + 4);
    f->descent = rds16(hhea + 6);
    f->line_gap = rds16(hhea + 8);
    f->num_hmetrics = rd16(hhea + 34);

    const uint8_t* maxp = f->data + f->maxp_off;
    f->num_glyphs = rd16(maxp + 4);
    if (f->num_glyphs == 0) return -5;

    const uint8_t* cmap = f->data + f->cmap_off;
    uint16_t num_sub = rd16(cmap + 2);
    if (4u + 8u * num_sub > size) return -6;
    for (uint16_t i = 0; i < num_sub; i++) {
        const uint8_t* sub = cmap + 4 + i * 8;
        uint16_t platform = rd16(sub + 0);
        uint16_t encoding = rd16(sub + 2);
        uint32_t off      = rd32(sub + 4);
        if (off + 4 > size) continue;
        uint16_t format = rd16(cmap + off);
        if (format != 4) continue;
        int good = (platform == 3 && encoding == 1) || (platform == 0);
        if (!good) continue;
        f->cmap4_off = off;
        f->cmap4_seg_count = rd16(cmap + off + 6) / 2;
        break;
    }
    if (!f->cmap4_off) return -7;

    return 0;
}

int ttf_glyph_index(ttf_font_t* f, uint32_t cp, uint16_t* out_gid) {
    *out_gid = 0;
    if (cp > 0xFFFF) return -1;
    const uint8_t* c = f->data + f->cmap_off + f->cmap4_off;
    uint16_t seg_count = f->cmap4_seg_count;
    if (seg_count == 0) return -2;

    uint32_t end_arr   = 14;
    uint32_t start_arr = end_arr + seg_count * 2 + 2;
    uint32_t delta_arr = start_arr + seg_count * 2;
    uint32_t range_arr = delta_arr + seg_count * 2;

    if (range_arr + seg_count * 2 > f->size - (f->cmap_off + f->cmap4_off))
        return -3;

    for (uint16_t i = 0; i < seg_count; i++) {
        uint16_t end = rd16(c + end_arr + i * 2);
        if (cp > end) continue;
        uint16_t start = rd16(c + start_arr + i * 2);
        if (cp < start) return -4;
        int16_t  delta = (int16_t)rd16(c + delta_arr + i * 2);
        uint16_t ro    = rd16(c + range_arr + i * 2);
        uint16_t gid;
        if (ro == 0) {
            gid = (uint16_t)(cp + delta);
        } else {
            uint32_t ro_addr = range_arr + i * 2 + ro + (cp - start) * 2;
            if (ro_addr + 2 > f->size - (f->cmap_off + f->cmap4_off)) return -5;
            uint16_t g = rd16(c + ro_addr);
            gid = (g == 0) ? 0 : (uint16_t)(g + delta);
        }
        if (gid == 0) return -6;
        if (gid >= f->num_glyphs) return -7;
        *out_gid = gid;
        return 0;
    }
    return -4;
}

static void ttf_get_loca(ttf_font_t* f, uint16_t gid, uint32_t* out_off, uint32_t* out_len) {
    const uint8_t* loca = f->data + f->loca_off;
    int16_t fmt = rds16(f->data + f->head_off + 50);
    if (fmt == 0) {
        uint16_t a = rd16(loca + gid * 2);
        uint16_t b = rd16(loca + gid * 2 + 2);
        *out_off = (uint32_t)a * 2;
        *out_len = (uint32_t)(b - a) * 2;
    } else {
        uint32_t a = rd32(loca + gid * 4);
        uint32_t b = rd32(loca + gid * 4 + 4);
        *out_off = a;
        *out_len = b - a;
    }
}

int ttf_glyph_advance(ttf_font_t* f, uint16_t gid, int16_t* out_adv) {
    *out_adv = 0;
    if (gid >= f->num_glyphs) return -1;
    uint16_t idx = gid;
    if (idx >= f->num_hmetrics) idx = f->num_hmetrics - 1;
    const uint8_t* hmtx = f->data + ttf_find_table(f, "hmtx");
    if (!hmtx) return -2;
    *out_adv = rds16(hmtx + idx * 4);
    return 0;
}

int ttf_glyph_bbox(ttf_font_t* f, uint16_t gid,
                   int16_t* x0, int16_t* y0, int16_t* x1, int16_t* y1) {
    *x0 = *y0 = *x1 = *y1 = 0;
    if (gid >= f->num_glyphs) return -1;
    uint32_t off, len;
    ttf_get_loca(f, gid, &off, &len);
    if (len == 0) return 0;
    const uint8_t* g = f->data + f->glyf_off + off;
    if (len < 10) return -2;
    *x0 = rds16(g + 2);
    *y0 = rds16(g + 4);
    *x1 = rds16(g + 6);
    *y1 = rds16(g + 8);
    return 0;
}

int ttf_glyph_max_points(ttf_font_t* f, uint16_t gid) {
    uint32_t off, len;
    ttf_get_loca(f, gid, &off, &len);
    if (len < 10) return 4;
    const uint8_t* g = f->data + f->glyf_off + off;
    int16_t nc = rds16(g + 0);
    if (nc <= 0) return 1024;
    const uint8_t* end_pts = g + 10;
    uint16_t last_pt = rd16(end_pts + (nc - 1) * 2);
    return (int)last_pt * 8 + nc * 4 + 16;
}

static int decode_simple(ttf_font_t* f, const uint8_t* g, uint32_t len,
                         ttf_point_t* out, int cap) {
    (void)f;
    int16_t nc = rds16(g + 0);
    if (nc <= 0) return -1;
    const uint8_t* end_pts = g + 10;
    if (10u + (uint32_t)nc * 2u > len) return -1;
    int n_points = rd16(end_pts + (nc - 1) * 2) + 1;
    uint32_t ins_len = rd16(end_pts + nc * 2);
    uint32_t off = 10u + (uint32_t)nc * 2u + 2u + ins_len;
    if (off > len) return -1;

    uint8_t fs[4096];
    int16_t xs[4096], ys[4096];
    if (n_points > 4096) return -1;

    int i = 0;
    while (i < n_points) {
        if (off >= len) return -1;
        uint8_t fl = g[off++];
        fs[i++] = fl;
        if (fl & 0x08) {
            if (off >= len) return -1;
            uint8_t r = g[off++];
            while (r-- && i < n_points) fs[i++] = fl;
        }
    }

    int16_t x = 0;
    for (int j = 0; j < n_points; j++) {
        uint8_t fl = fs[j];
        if (fl & 0x02) {
            if (off >= len) return -1;
            uint8_t dx = g[off++];
            x += (fl & 0x10) ? (int16_t)dx : -(int16_t)dx;
        } else if (!(fl & 0x10)) {
            if (off + 2 > len) return -1;
            x += rds16(g + off);
            off += 2;
        }
        xs[j] = x;
    }
    int16_t y = 0;
    for (int j = 0; j < n_points; j++) {
        uint8_t fl = fs[j];
        if (fl & 0x04) {
            if (off >= len) return -1;
            uint8_t dy = g[off++];
            y += (fl & 0x20) ? (int16_t)dy : -(int16_t)dy;
        } else if (!(fl & 0x20)) {
            if (off + 2 > len) return -1;
            y += rds16(g + off);
            off += 2;
        }
        ys[j] = y;
    }

    int out_i = 0;
    int start = 0;
    for (int c = 0; c < nc; c++) {
        int end = rd16(end_pts + c * 2);
        if (end < start || end >= n_points) return -1;
        int count = end - start + 1;

        int first_on = -1;
        for (int j = 0; j < count; j++) {
            if (fs[start + j] & 0x01) { first_on = j; break; }
        }

        if (out_i >= cap - 1) return -1;

        if (first_on < 0) {
            int16_t mx = (int16_t)((xs[start + count - 1] + xs[start]) / 2);
            int16_t my = (int16_t)((ys[start + count - 1] + ys[start]) / 2);
            out[out_i++] = (ttf_point_t){ mx, my, TTF_CMD_MOVE };
        } else {
            out[out_i++] = (ttf_point_t){
                xs[start + first_on], ys[start + first_on], TTF_CMD_MOVE };
        }

        int idx = (first_on < 0) ? 0 : ((first_on + 1) % count);
        int remaining = (first_on < 0) ? count : (count - 1);

        while (remaining > 0) {
            int on = (fs[start + idx] & 0x01);
            if (on) {
                if (out_i + 2 > cap) return -1;
                out[out_i++] = (ttf_point_t){
                    xs[start + idx], ys[start + idx], TTF_CMD_LINE };
                idx = (idx + 1) % count;
                remaining--;
            } else {
                int next = (idx + 1) % count;
                int on2 = (fs[start + next] & 0x01);
                int16_t cx = xs[start + idx];
                int16_t cy = ys[start + idx];
                int16_t ex, ey;
                if (on2) {
                    ex = xs[start + next];
                    ey = ys[start + next];
                } else {
                    ex = (int16_t)((cx + xs[start + next]) / 2);
                    ey = (int16_t)((cy + ys[start + next]) / 2);
                }
                if (out_i + 3 > cap) return -1;
                out[out_i++] = (ttf_point_t){ cx, cy, TTF_CMD_QUAD };
                out[out_i++] = (ttf_point_t){ ex, ey, TTF_CMD_LINE };
                if (on2) {
                    idx = (next + 1) % count;
                    remaining -= 2;
                } else {
                    idx = next;
                    remaining -= 1;
                }
            }
        }

        if (out_i + 2 > cap) return -1;
        out[out_i++] = (ttf_point_t){ 0, 0, TTF_CMD_CLOSE };
        start = end + 1;
    }
    if (out_i + 1 > cap) return -1;
    out[out_i++] = (ttf_point_t){ 0, 0, TTF_CMD_END };
    return out_i;
}

static int ttf_glyph_outline_rec(ttf_font_t* f, uint16_t gid,
                                 ttf_point_t* out, int cap, int depth);

static void ttf_transform_outline(ttf_point_t* pts, int n,
                                  double a, double b, double c, double d,
                                  int dx, int dy) {
    for (int i = 0; i < n; i++) {
        if (pts[i].cmd == TTF_CMD_END || pts[i].cmd == TTF_CMD_CLOSE) continue;
        double x = (double)pts[i].x;
        double y = (double)pts[i].y;
        pts[i].x = (int16_t)lround(a * x + c * y + dx);
        pts[i].y = (int16_t)lround(b * x + d * y + dy);
    }
}

static int ttf_glyph_outline_composite(ttf_font_t* f, const uint8_t* g,
                                       uint32_t len, ttf_point_t* out,
                                       int cap, int depth) {
    if (depth > 8) return -1;

    int out_i = 0;
    uint32_t off = 10;
    int more = 1;

    while (more) {
        if (off + 4 > len) return -1;
        uint16_t flags = rd16(g + off); off += 2;
        uint16_t comp_gid = rd16(g + off); off += 2;

        int arg1 = 0, arg2 = 0;
        if (flags & 0x0001) {
            if (off + 4 > len) return -1;
            if (flags & 0x0002) { arg1 = rds16(g + off); arg2 = rds16(g + off + 2); }
            else { arg1 = rd16(g + off); arg2 = rd16(g + off + 2); }
            off += 4;
        } else {
            if (off + 2 > len) return -1;
            if (flags & 0x0002) { arg1 = (int8_t)g[off]; arg2 = (int8_t)g[off + 1]; }
            else { arg1 = (uint8_t)g[off]; arg2 = (uint8_t)g[off + 1]; }
            off += 2;
        }

        int has_transform = 0;
        double a = 1.0, b = 0.0, c = 0.0, d = 1.0;
        int dx = 0, dy = 0;

        if (flags & 0x0008) {
            if (off + 2 > len) return -1;
            a = d = (double)rds16(g + off) / 16384.0;
            off += 2;
            has_transform = 1;
        } else if (flags & 0x0040) {
            if (off + 4 > len) return -1;
            a = (double)rds16(g + off) / 16384.0;
            d = (double)rds16(g + off + 2) / 16384.0;
            off += 4;
            has_transform = 1;
        } else if (flags & 0x0080) {
            if (off + 8 > len) return -1;
            a = (double)rds16(g + off) / 16384.0;
            b = (double)rds16(g + off + 2) / 16384.0;
            c = (double)rds16(g + off + 4) / 16384.0;
            d = (double)rds16(g + off + 6) / 16384.0;
            off += 8;
            has_transform = 1;
        }

        if (flags & 0x0002) { dx = arg1; dy = arg2; }

        int sub_n = ttf_glyph_outline_rec(f, comp_gid, out + out_i,
                                          cap - out_i, depth + 1);
        if (sub_n < 0) return -1;

        if (has_transform || (flags & 0x0002)) {
            ttf_transform_outline(out + out_i, sub_n, a, b, c, d, dx, dy);
        }

        if (sub_n > 0 && out[out_i + sub_n - 1].cmd == TTF_CMD_END) {
            out_i += sub_n - 1;
        } else {
            out_i += sub_n;
        }

        more = (flags & 0x0020) ? 1 : 0;
    }

    if (out_i + 1 > cap) return -1;
    out[out_i++] = (ttf_point_t){ 0, 0, TTF_CMD_END };
    return out_i;
}

static int ttf_glyph_outline_rec(ttf_font_t* f, uint16_t gid,
                                 ttf_point_t* out, int cap, int depth) {
    if (gid >= f->num_glyphs) return -1;
    uint32_t off, len;
    ttf_get_loca(f, gid, &off, &len);
    if (len == 0) {
        if (cap < 1) return -1;
        out[0] = (ttf_point_t){ 0, 0, TTF_CMD_END };
        return 1;
    }
    const uint8_t* g = f->data + f->glyf_off + off;
    int16_t nc = rds16(g + 0);
    if (nc >= 0) return decode_simple(f, g, len, out, cap);
    return ttf_glyph_outline_composite(f, g, len, out, cap, depth);
}

int ttf_glyph_outline(ttf_font_t* f, uint16_t gid,
                      ttf_point_t* out, int cap) {
    return ttf_glyph_outline_rec(f, gid, out, cap, 0);
}