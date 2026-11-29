#ifndef POZDIALOG_FILELIST_H
#define POZDIALOG_FILELIST_H

#include <stdint.h>
#include "pozlib.h"
#include "pozwin.h"

#define PFL_MAX_ENTRIES   128
#define PFL_PATH_MAX      512
#define PFL_NAME_MAX      256

#define PFL_MODE_OPEN     0
#define PFL_MODE_SAVE     1

#define PFL_ROW_HEIGHT    22
#define PFL_TOOLBAR_H     28
#define PFL_PATHBAR_H     24
#define PFL_NAMEBAR_H     28
#define PFL_BUTTON_H      24
#define PFL_BUTTON_W      90
#define PFL_PADDING       8

#define PFL_HIT_NONE       0
#define PFL_HIT_ROW        1
#define PFL_HIT_PATH       2
#define PFL_HIT_NAME       3
#define PFL_HIT_OK         4
#define PFL_HIT_CANCEL     5
#define PFL_HIT_UP         6
#define PFL_HIT_NEWFOLDER  7
#define PFL_HIT_NEWFILE    8
#define PFL_HIT_RENAME     9
#define PFL_HIT_SCROLLBAR  10

typedef struct {
    char     name[PFL_NAME_MAX];
    char     extension[16];
    uint8_t  is_dir;
    uint32_t size;
} pfl_entry_t;

typedef struct {
    char     path[PFL_PATH_MAX];
    pfl_entry_t entries[PFL_MAX_ENTRIES];
    int      entry_count;

    int      selected_index;
    int      hover_index;
    int      scroll_offset;
    int      visible_rows;

    int      renaming_index;
    char     rename_buffer[PFL_NAME_MAX];
    int      rename_len;
    int      rename_cur;

    uint8_t  path_focused;
    char     path_buffer[PFL_PATH_MAX];
    int      path_len;
    int      path_cur;

    uint8_t  name_focused;
    char     name_buffer[PFL_NAME_MAX];
    int      name_len;
    int      name_cur;

    int      mode;

    int      hover_tb;
    int      pressed_tb;
    int      hover_btn;
    int      pressed_btn;

    int      canvas_w;
    int      canvas_h;

    int      window_id;
    int      watch_dir_id;
    int      watch_assoc_id;
} pfl_state_t;

void pfl_init(pfl_state_t* s, int mode, const char* initial_dir,
              const char* default_name, int window_id);

void pfl_shutdown(pfl_state_t* s);

void pfl_subscribe_assoc(pfl_state_t* s);
void pfl_resubscribe_assoc(pfl_state_t* s);

int  pfl_load_dir(pfl_state_t* s, const char* path);

void pfl_render(pfl_state_t* s, poz_fb_t* fb, int show_buttons);

int  pfl_hit_test(pfl_state_t* s, int mx, int my, int* out_row);

int  pfl_handle_key(pfl_state_t* s, uint8_t scancode, uint8_t modifiers, uint32_t codepoint);

int  pfl_handle_click(pfl_state_t* s, int mx, int my, int double_click);

void pfl_handle_hover(pfl_state_t* s, int mx, int my);

void pfl_set_pressed(pfl_state_t* s, int hit);
void pfl_clear_pressed(pfl_state_t* s);

int  pfl_result_path(pfl_state_t* s, char* out, int out_size);

int  pfl_do_new_folder(pfl_state_t* s, int parent_window_id);
int  pfl_do_new_file(pfl_state_t* s, int parent_window_id);
int  pfl_do_rename(pfl_state_t* s, int parent_window_id);

void pfl_tick(pfl_state_t* s);

void pfl_reload_mime_db(void);

#endif