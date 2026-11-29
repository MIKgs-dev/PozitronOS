#ifndef FONTGEN_TTF_H
#define FONTGEN_TTF_H

#include <stdint.h>
#include <stddef.h>

typedef struct {
    const uint8_t* data;
    uint32_t       size;
    uint32_t       units_per_em;
    int16_t        xmin, ymin, xmax, ymax;
    int16_t        ascent, descent, line_gap;
    uint16_t       num_hmetrics;
    uint32_t       num_glyphs;

    uint32_t       glyf_off,   glyf_len;
    uint32_t       loca_off,   loca_len;
    uint32_t       cmap_off,   cmap_len;
    uint32_t       head_off;
    uint32_t       hhea_off;
    uint32_t       maxp_off;

    uint32_t       cmap4_off;
    uint32_t       cmap4_seg_count;
} ttf_font_t;

int  ttf_open(ttf_font_t* f, const uint8_t* data, uint32_t size);
int  ttf_glyph_index(ttf_font_t* f, uint32_t codepoint, uint16_t* out_gid);
int  ttf_glyph_advance(ttf_font_t* f, uint16_t gid, int16_t* out_adv);
int  ttf_glyph_bbox(ttf_font_t* f, uint16_t gid,
                    int16_t* x0, int16_t* y0, int16_t* x1, int16_t* y1);

typedef enum {
    TTF_CMD_MOVE = 0,
    TTF_CMD_LINE = 1,
    TTF_CMD_QUAD = 2,
    TTF_CMD_CLOSE = 3,
    TTF_CMD_END = 4
} ttf_cmd_t;

typedef struct {
    int16_t  x, y;
    uint8_t  cmd;
} ttf_point_t;

int  ttf_glyph_outline(ttf_font_t* f, uint16_t gid,
                       ttf_point_t* out_points, int capacity);

int  ttf_glyph_max_points(ttf_font_t* f, uint16_t gid);

#endif