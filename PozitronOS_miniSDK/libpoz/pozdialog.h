#ifndef POZDIALOG_H
#define POZDIALOG_H

#include <stdint.h>
#include "pozitron.h"

#define POZ_MSG_INFO      0
#define POZ_MSG_WARNING   1
#define POZ_MSG_ERROR     2
#define POZ_MSG_QUESTION  3

int   poz_dialog_confirm(int parent_window_id,
                         const char* title, const char* message,
                         int type);
char* poz_dialog_prompt(int parent_window_id,
                        const char* title, const char* initial);
void  poz_dialog_message(int parent_window_id,
                         pozitron_notif_t type,
                         const char* title, const char* message);

char* poz_dialog_save_as(int parent_window_id,
                         const char* initial_dir,
                         const char* default_name);
char* poz_dialog_open_file(int parent_window_id,
                           const char* initial_dir);

#endif