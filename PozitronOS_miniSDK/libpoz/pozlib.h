#ifndef POZLIB_H
#define POZLIB_H

#include <stdint.h>
#include <stddef.h>
#include "pozitron.h"

#define POZ_FONT_W 8
#define POZ_FONT_H 8

extern const uint8_t poz_font8x8[95][8];

size_t poz_strlen(const char* s);
char*  poz_strcpy(char* d, const char* s);
char*  poz_strncpy(char* d, const char* s, size_t n);
char*  poz_strcat(char* d, const char* s);
int    poz_strcmp(const char* a, const char* b);
int    poz_strncmp(const char* a, const char* b, size_t n);
char*  poz_strchr(const char* s, int c);
char*  poz_strrchr(const char* s, int c);

void*  poz_memcpy(void* d, const void* s, size_t n);
void*  poz_memset(void* d, int c, size_t n);
void   poz_memmove(void* d, const void* s, size_t n);

void   poz_str_toupper(char* s);
void   poz_str_tolower(char* s);
void   poz_str_rtrim(char* s);

typedef struct {
    uint32_t* pixels;
    uint32_t  width;
    uint32_t  height;
} poz_fb_t;

int  poz_fb_alloc(poz_fb_t* fb, uint32_t w, uint32_t h);
void poz_fb_free(poz_fb_t* fb);
int  poz_fb_resize(poz_fb_t* fb, uint32_t w, uint32_t h);
void poz_fb_clear(poz_fb_t* fb, uint32_t color);

void poz_draw_pixel(poz_fb_t* fb, int x, int y, uint32_t color);
void poz_draw_rect(poz_fb_t* fb, int x, int y, int w, int h, uint32_t color);
void poz_draw_rect_outline(poz_fb_t* fb, int x, int y, int w, int h, uint32_t color);
void poz_draw_line(poz_fb_t* fb, int x0, int y0, int x1, int y1, uint32_t color);
void poz_draw_char(poz_fb_t* fb, int x, int y, char c, uint32_t color);
void poz_draw_string(poz_fb_t* fb, int x, int y, const char* s, uint32_t color, int max_chars);

void poz_draw_text_clipped(poz_fb_t* fb, int x, int y, int max_w,
                           const char* s, uint32_t color);

uint32_t poz_color_blend(uint32_t a, uint32_t b, uint8_t t);

int poz_utf8_encode(uint32_t cp, char out[4]);
int poz_utf8_decode_one(const char* s, uint32_t* out_cp, int* out_len);
int poz_utf8_strlen(const char* s);
int poz_utf8_byte_len(uint32_t cp);

int  poz_font_init(uint32_t px);
int  poz_font_line_height(void);
int  poz_font_space_width(void);

int  poz_text_width_utf8(const char* s);
int  poz_text_prefix_width_utf8(const char* s, int nbytes);
int  poz_text_measure_utf8(const char* s, int* out_w, int* out_h);

int  poz_draw_glyph_utf8(poz_fb_t* fb, int x, int y, uint32_t cp, uint32_t color);
int  poz_draw_text_utf8(poz_fb_t* fb, int x, int y, const char* s, uint32_t color);

void poz_draw_text_utf8_clipped(poz_fb_t* fb, int x, int y, int max_w,
                                const char* s, uint32_t color);

#endif