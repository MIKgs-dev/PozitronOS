#ifndef BMP_H
#define BMP_H

#include <stdint.h>

#define BMP_BI_RGB        0
#define BMP_BI_RLE8       1
#define BMP_BI_RLE4       2
#define BMP_BI_BITFIELDS  3

#pragma pack(push, 1)

typedef struct __attribute__((packed)) {
    uint16_t type;
    uint32_t size;
    uint16_t reserved1;
    uint16_t reserved2;
    uint32_t offset;
} BMPHeader;

typedef struct __attribute__((packed)) {
    uint32_t size;
    int32_t  width;
    int32_t  height;
    uint16_t planes;
    uint16_t bpp;
    uint32_t compression;
    uint32_t image_size;
    int32_t  x_ppm;
    int32_t  y_ppm;
    uint32_t colors_used;
    uint32_t colors_important;
} BMPInfoHeader;

typedef struct __attribute__((packed)) {
    BMPInfoHeader hdr;
    uint32_t red_mask;
    uint32_t green_mask;
    uint32_t blue_mask;
    uint32_t alpha_mask;
    uint32_t cs_type;
    uint8_t  endpoints[36];
    uint32_t gamma_red;
    uint32_t gamma_green;
    uint32_t gamma_blue;
} BMPV4Header;

typedef struct __attribute__((packed)) {
    BMPV4Header v4;
    uint32_t intent;
    uint32_t profile_data;
    uint32_t profile_size;
    uint32_t reserved;
} BMPV5Header;

typedef struct __attribute__((packed)) {
    uint8_t  blue;
    uint8_t  green;
    uint8_t  red;
    uint8_t  reserved;
} BMPColorQuad;

#pragma pack(pop)

uint32_t* bmp_load(const char* path, int* width, int* height);

#endif