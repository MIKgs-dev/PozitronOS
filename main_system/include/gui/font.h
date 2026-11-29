#ifndef GUI_FONT_H
#define GUI_FONT_H

#include <stdint.h>
#include "../kernel/types.h"
#include "../drivers/vesa.h"

#define PFONT_MAGIC    0x50464E54u
#define PFONT_VERSION  1u
#define PFONT_FLAG_ALPHA8  0x01

#define FONT_MAX_FAMILIES      16
#define FONT_MAX_SIZES         8
#define FONT_MAX_FAMILY_NAME   64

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
    pfont_header_t hdr;
    pfont_glyph_t* glyphs;
    uint8_t*       data;
    uint8_t        loaded;
} pfont_t;

typedef struct {
    char        name[FONT_MAX_FAMILY_NAME];
    pfont_t*    sizes[FONT_MAX_SIZES];
    uint32_t    px_sizes[FONT_MAX_SIZES];
    int         count;
    int         has_latin;
    int         has_cyrillic;
    int         has_greek;
} font_family_t;

int  font_load(pfont_t* font, const char* path);
int  font_load_from_memory(pfont_t* font, const void* data, uint32_t size);
void font_unload(pfont_t* font);

const pfont_glyph_t* font_find_glyph(const pfont_t* font, uint32_t codepoint);

int  font_draw_text(pfont_t* font, uint32_t x, uint32_t y,
                    const char* utf8, color_t fg);

int  font_draw_text_bg(pfont_t* font, uint32_t x, uint32_t y,
                       const char* utf8, color_t fg, color_t bg);

int  font_measure_text(pfont_t* font, const char* utf8);

static inline uint32_t font_line_height(const pfont_t* font) {
    return (font && font->loaded) ? font->hdr.line_height : 0;
}

static inline uint32_t font_px_size(const pfont_t* font) {
    return (font && font->loaded) ? font->hdr.px_size : 0;
}

int  font_registry_scan(const char* dir);
int  font_registry_register_memory(const char* family, uint32_t px,
                                   const void* data, uint32_t size);
int  font_family_count(void);
const font_family_t* font_family_get(int index);
const font_family_t* font_family_find(const char* name);

int  font_set_active(const char* family_name);
const font_family_t* font_get_active(void);

const pfont_t* font_active_for_size(uint32_t requested_px);
int  font_draw_active(uint32_t x, uint32_t y, const char* utf8,
                      uint32_t requested_px, color_t fg);

static inline uint32_t font_baseline_for(uint32_t px) {
    const pfont_t* pf = font_active_for_size(px);
    if (!pf) return px;
    return (uint32_t)pf->hdr.baseline;
}

int  font_draw_char(pfont_t* font, uint32_t x, uint32_t y,
                    char c, color_t fg);

int font_render_to_buffer(pfont_t* font, const char* utf8,
                          uint32_t* out_buf, int32_t buf_w, int32_t buf_h,
                          color_t fg, color_t bg);

#endif