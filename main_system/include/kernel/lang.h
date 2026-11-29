#ifndef KERNEL_LANG_H
#define KERNEL_LANG_H

#include <stdint.h>

#define LANG_CODE_LEN  8
#define LANG_KEY_LEN   64
#define LANG_VAL_LEN   256
#define LANG_MAX_AVAILABLE 16

typedef enum {
    LANG_EN = 0,
    LANG_RU = 1,
    LANG_COUNT
} lang_code_t;

typedef struct {
    char code[LANG_CODE_LEN];
    char display[32];
} lang_available_t;

void lang_init(void);
void lang_load_global(void);
void lang_load_for_user(const char* username);

void lang_set_code(const char* code);
void lang_set(lang_code_t code);
lang_code_t lang_get(void);
const char* lang_code_str(lang_code_t code);
lang_code_t lang_code_from_str(const char* s);

int  lang_scan_available(lang_available_t* out, int max);
const char* lang_display_name_for_code(const char* code);
lang_code_t lang_code_from_available_index(int index);

int  lang_save_global(const char* code);

int  lang_register_memory(const char* code, const void* data, uint32_t size);

const char* L(const char* key);
const char* Lf(const char* key, ...);

#endif