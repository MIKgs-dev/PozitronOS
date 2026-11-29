#include "raster.h"
#include <stdlib.h>
#include <string.h>
#include <math.h>

typedef struct {
    double* x0;
    double* y0;
    double* x1;
    double* y1;
    int count;
    int cap;
} edges_t;

typedef struct { double x, y; } pt_t;

static int edges_add(edges_t* e, double x0, double y0, double x1, double y1) {
    if (e->count >= e->cap) {
        int nc = e->cap ? e->cap * 2 : 64;
        double* nx0 = realloc(e->x0, nc * sizeof(double));
        double* ny0 = realloc(e->y0, nc * sizeof(double));
        double* nx1 = realloc(e->x1, nc * sizeof(double));
        double* ny1 = realloc(e->y1, nc * sizeof(double));
        if (!nx0 || !ny0 || !nx1 || !ny1) {
            free(nx0); free(ny0); free(nx1); free(ny1);
            return -1;
        }
        e->x0 = nx0; e->y0 = ny0; e->x1 = nx1; e->y1 = ny1;
        e->cap = nc;
    }
    e->x0[e->count] = x0;
    e->y0[e->count] = y0;
    e->x1[e->count] = x1;
    e->y1[e->count] = y1;
    e->count++;
    return 0;
}

static void edges_free(edges_t* e) {
    free(e->x0);
    free(e->y0);
    free(e->x1);
    free(e->y1);
    memset(e, 0, sizeof(*e));
}

static int flatten_quad(edges_t* e, pt_t p0, pt_t p1, pt_t p2) {
    double dx = p2.x - p0.x;
    double dy = p2.y - p0.y;
    double len = sqrt(dx * dx + dy * dy);
    int n = (int)(len / 1.5);
    if (n < 8) n = 8;
    if (n > 64) n = 64;
    pt_t prev = p0;
    for (int i = 1; i <= n; i++) {
        double t = (double)i / n;
        double mt = 1.0 - t;
        pt_t q;
        q.x = mt * mt * p0.x + 2 * mt * t * p1.x + t * t * p2.x;
        q.y = mt * mt * p0.y + 2 * mt * t * p1.y + t * t * p2.y;
        if (edges_add(e, prev.x, prev.y, q.x, q.y) != 0) return -1;
        prev = q;
    }
    return 0;
}

int raster_glyph(ttf_font_t* f, uint16_t gid, uint32_t codepoint,
                 int px_size, int supersample, raster_glyph_t* out) {
    memset(out, 0, sizeof(*out));
    out->codepoint = codepoint;

    int16_t adv = 0;
    ttf_glyph_advance(f, gid, &adv);

    double scale = (double)px_size / (double)f->units_per_em;

    int max_pts = ttf_glyph_max_points(f, gid);
    ttf_point_t* pts = malloc(sizeof(ttf_point_t) * (size_t)max_pts);
    if (!pts) return -1;
    int n = ttf_glyph_outline(f, gid, pts, max_pts);
    if (n <= 0) {
        free(pts);
        out->advance = (int16_t)lround((double)adv * scale);
        return 1;
    }

    edges_t edges;
    memset(&edges, 0, sizeof(edges));

    pt_t cur = { 0, 0 };
    pt_t start = { 0, 0 };
    int have_start = 0;

    for (int i = 0; i < n; i++) {
        int cmd = pts[i].cmd;
        if (cmd == TTF_CMD_MOVE) {
            start.x = (double)pts[i].x * scale;
            start.y = (double)(-(pts[i].y)) * scale;
            cur = start;
            have_start = 1;
        } else if (cmd == TTF_CMD_LINE) {
            if (!have_start) continue;
            pt_t q;
            q.x = (double)pts[i].x * scale;
            q.y = (double)(-(pts[i].y)) * scale;
            if (edges_add(&edges, cur.x, cur.y, q.x, q.y) != 0) {
                free(pts);
                edges_free(&edges);
                return -1;
            }
            cur = q;
        } else if (cmd == TTF_CMD_QUAD) {
            if (!have_start) { i++; continue; }
            if (i + 1 >= n) break;
            pt_t ctrl, end;
            ctrl.x = (double)pts[i].x * scale;
            ctrl.y = (double)(-(pts[i].y)) * scale;
            end.x = (double)(pts[i + 1].x) * scale;
            end.y = (double)(-(pts[i + 1].y)) * scale;
            if (flatten_quad(&edges, cur, ctrl, end) != 0) {
                free(pts);
                edges_free(&edges);
                return -1;
            }
            cur = end;
            i++;
        } else if (cmd == TTF_CMD_CLOSE) {
            if (have_start) {
                edges_add(&edges, cur.x, cur.y, start.x, start.y);
            }
            have_start = 0;
        } else if (cmd == TTF_CMD_END) {
            break;
        }
    }
    free(pts);

    if (edges.count == 0) {
        edges_free(&edges);
        out->advance = (int16_t)lround((double)adv * scale);
        return 1;
    }

    double minx = 1e9, miny = 1e9, maxx = -1e9, maxy = -1e9;
    for (int i = 0; i < edges.count; i++) {
        if (edges.x0[i] < minx) minx = edges.x0[i];
        if (edges.y0[i] < miny) miny = edges.y0[i];
        if (edges.x1[i] < minx) minx = edges.x1[i];
        if (edges.y1[i] < miny) miny = edges.y1[i];
        if (edges.x0[i] > maxx) maxx = edges.x0[i];
        if (edges.y0[i] > maxy) maxy = edges.y0[i];
        if (edges.x1[i] > maxx) maxx = edges.x1[i];
        if (edges.y1[i] > maxy) maxy = edges.y1[i];
    }

    int bx = (int)floor(minx);
    int by = (int)floor(miny);
    int bbox_w = (int)ceil(maxx) - bx;
    int bbox_h = (int)ceil(maxy) - by;
    if (bbox_w <= 0 || bbox_h <= 0) {
        edges_free(&edges);
        out->advance = (int16_t)lround((double)adv * scale);
        return 1;
    }
    if (bbox_w > 512) bbox_w = 512;
    if (bbox_h > 512) bbox_h = 512;

    int ss = supersample < 1 ? 1 : (supersample > 4 ? 4 : supersample);
    int sw = bbox_w * ss;
    int sh = bbox_h * ss;

    for (int i = 0; i < edges.count; i++) {
        edges.x0[i] = (edges.x0[i] - bx) * ss;
        edges.x1[i] = (edges.x1[i] - bx) * ss;
        edges.y0[i] = (edges.y0[i] - by) * ss;
        edges.y1[i] = (edges.y1[i] - by) * ss;
    }

    uint8_t* acc = calloc((size_t)sw * sh, 1);
    if (!acc) { edges_free(&edges); return -1; }

    double* xints = malloc(sizeof(double) * 64);
    int cap_xints = 64;
    if (!xints) { free(acc); edges_free(&edges); return -1; }

    for (int sy = 0; sy < sh; sy++) {
        double yc = sy + 0.5;
        int nints = 0;
        for (int i = 0; i < edges.count; i++) {
            double y0 = edges.y0[i], y1 = edges.y1[i];
            double x0 = edges.x0[i], x1 = edges.x1[i];
            if (y0 == y1) continue;
            double ymin = y0 < y1 ? y0 : y1;
            double ymax = y0 < y1 ? y1 : y0;
            if (yc < ymin || yc >= ymax) continue;
            double t = (yc - y0) / (y1 - y0);
            double x = x0 + t * (x1 - x0);
            if (nints >= cap_xints) {
                cap_xints *= 2;
                double* nx = realloc(xints, sizeof(double) * cap_xints);
                if (!nx) { free(xints); free(acc); edges_free(&edges); return -1; }
                xints = nx;
            }
            xints[nints++] = x;
        }
        for (int a = 1; a < nints; a++) {
            double v = xints[a];
            int b = a - 1;
            while (b >= 0 && xints[b] > v) { xints[b + 1] = xints[b]; b--; }
            xints[b + 1] = v;
        }
        for (int k = 0; k + 1 < nints; k += 2) {
            double xa = xints[k];
            double xb = xints[k + 1];
            if (xb < 0 || xa > sw) continue;
            int ia = (int)ceil(xa - 0.5);
            int ib = (int)ceil(xb - 0.5);
            if (ia < 0) ia = 0;
            if (ib > sw) ib = sw;
            for (int sx = ia; sx < ib; sx++) {
                double pix_l = sx;
                double pix_r = sx + 1;
                double cov_l = (xa > pix_l) ? xa : pix_l;
                double cov_r = (xb < pix_r) ? xb : pix_r;
                double cov = cov_r - cov_l;
                if (cov <= 0) continue;
                int v = acc[sy * sw + sx] + (int)(cov * 255.0 + 0.5);
                if (v > 255) v = 255;
                acc[sy * sw + sx] = (uint8_t)v;
            }
        }
    }
    free(xints);
    edges_free(&edges);

    uint8_t* alpha = malloc((size_t)bbox_w * bbox_h);
    if (!alpha) { free(acc); return -1; }
    int total = ss * ss;
    for (int y = 0; y < bbox_h; y++) {
        for (int x = 0; x < bbox_w; x++) {
            int sum = 0;
            for (int yy = 0; yy < ss; yy++) {
                for (int xx = 0; xx < ss; xx++) {
                    sum += acc[(y * ss + yy) * sw + (x * ss + xx)];
                }
            }
            alpha[y * bbox_w + x] = (uint8_t)(sum / total);
        }
    }
    free(acc);

    out->advance = (int16_t)lround((double)adv * scale);
    out->bearing_x = (int16_t)bx;
    out->bearing_y = (int16_t)(-by);
    out->width = (uint16_t)bbox_w;
    out->height = (uint16_t)bbox_h;
    out->alpha = alpha;
    return 0;
}