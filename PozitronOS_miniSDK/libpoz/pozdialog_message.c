#include "pozdialog.h"

void poz_dialog_message(int parent_window_id,
                        pozitron_notif_t type,
                        const char* title, const char* message) {
    (void)parent_window_id;
    if (!title || !message) return;
    pozitron_show_notif(type, title, message);
}