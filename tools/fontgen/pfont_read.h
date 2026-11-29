#ifndef PFONT_READ_H
#define PFONT_READ_H

#include "pfont.h"
#include <stdint.h>

typedef struct {
    pfont_header_t hdr;
    pfont_glyph_t* glyphs;
    uint8_t* data;
} loaded_font_t;

int  pfont_load(const char* path, loaded_font_t* out);
void pfont_unload(loaded_font_t* f);
const pfont_glyph_t* pfont_find(const loaded_font_t* f, uint32_t cp);

#endif