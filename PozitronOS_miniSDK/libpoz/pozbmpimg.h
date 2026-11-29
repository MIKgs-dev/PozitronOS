#ifndef POZBMPIMG_H
#define POZBMPIMG_H

#include <stdint.h>

#define POZBMP_MAX_DIM 8192

typedef struct {
    uint32_t* pixels;
    int width;
    int height;
} pozbmp_t;

pozbmp_t* pozbmp_load(const char* path);
void      pozbmp_free(pozbmp_t* img);
void      pozbmp_draw(pozbmp_t* img, uint32_t* fb, int fb_w, int fb_h,
                      int x, int y, int dst_size);

#endif