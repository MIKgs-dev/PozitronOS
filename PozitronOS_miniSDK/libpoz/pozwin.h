#ifndef POZWIN_H
#define POZWIN_H

#include <stdint.h>
#include "pozlib.h"
#include "pozitron.h"

#define POZWIN_RESULT_CANCEL 0
#define POZWIN_RESULT_OK     1

typedef struct {
    int      window_id;
    int      parent_id;
    uint32_t width, height;
    uint32_t title_height;
    uint32_t client_width, client_height;
    poz_fb_t fb;
    int      done;
    int      result;
} pozwin_t;

int  pozwin_create(pozwin_t* w, const char* title,
                   int parent_id, int x, int y,
                   uint32_t width, uint32_t height);

int  pozwin_destroy(pozwin_t* w);

void pozwin_blit(pozwin_t* w);

int  pozwin_run_loop(pozwin_t* w);

static inline int pozwin_left(uint8_t b)  { return b & 0x01; }
static inline int pozwin_right(uint8_t b) { return b & 0x02; }

#endif