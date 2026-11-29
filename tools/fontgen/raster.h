#ifndef FONTGEN_RASTER_H
#define FONTGEN_RASTER_H

#include <stdint.h>
#include "ttf.h"

typedef struct {
    uint32_t codepoint;
    int16_t  advance;
    int16_t  bearing_x;
    int16_t  bearing_y;
    uint16_t width;
    uint16_t height;
    uint8_t* alpha;
} raster_glyph_t;

int raster_glyph(ttf_font_t* f, uint16_t gid,
                 uint32_t codepoint,
                 int px_size, int supersample,
                 raster_glyph_t* out);

#endif