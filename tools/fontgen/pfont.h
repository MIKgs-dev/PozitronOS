#ifndef PFONT_H
#define PFONT_H

#include <stdint.h>

#define PFONT_MAGIC    0x50464E54u
#define PFONT_VERSION  1u
#define PFONT_FLAG_ALPHA8  0x01

#pragma pack(push, 1)

typedef struct {
    uint32_t magic;
    uint32_t version;
    uint32_t px_size;
    uint32_t line_height;
    int32_t  baseline;
    uint32_t glyph_count;
    uint32_t flags;
    uint32_t data_size;
} pfont_header_t;

typedef struct {
    uint32_t codepoint;
    int16_t  advance;
    int16_t  bearing_x;
    int16_t  bearing_y;
    uint16_t width;
    uint16_t height;
    uint32_t data_offset;
} pfont_glyph_t;

#pragma pack(pop)

typedef struct {
    pfont_glyph_t g;
    uint8_t* alpha;
} built_glyph_t;

int pfont_write(const char* path,
                int px_size, int line_height, int baseline,
                built_glyph_t* glyphs, int n);

#endif