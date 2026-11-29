#ifndef KERNEL_KEYMAP_H
#define KERNEL_KEYMAP_H

#include <stdint.h>

#define KEYMAP_CODE_LEN    8
#define KEYMAP_DISPLAY_LEN 32
#define KEYMAP_MAX_ACTIVE  2

typedef struct {
    uint32_t codepoint;
} kmap_level_t;

typedef struct {
    char code[KEYMAP_CODE_LEN];
    char display[KEYMAP_DISPLAY_LEN];
    kmap_level_t map[128][4];
} keymap_t;

typedef struct {
    char code[KEYMAP_CODE_LEN];
    char display[KEYMAP_DISPLAY_LEN];
} keymap_info_t;

int  keymap_init(void);
int  keymap_load(const char* code);
int  keymap_next(void);
int  keymap_scan_available(keymap_info_t* out, int max);

const keymap_t* keymap_get_active(void);
const char* keymap_get_active_code(void);
const char* keymap_get_active_display(void);

int  keymap_load_display(const char* code, char* out, int out_size);

int  keymap_register_memory(const char* code, const char* display,
                            const void* data, uint32_t size);

int  keymap_save_global(const char* code);
int  keymap_get_global_code(char* out, int out_size);

void keymap_refresh_cache(void);
int keymap_get_cached(keymap_info_t* out, int max);

#endif