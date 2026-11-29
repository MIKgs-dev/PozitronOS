#include "kernel/clipboard.h"
#include "kernel/memory.h"
#include "kernel/task.h"
#include "drivers/serial.h"
#include "lib/string.h"
#include "gui/gui.h"
#include "core/event.h"

#define MAX_CLIP_WATCHES 32

static char*    g_clipboard = NULL;
static uint32_t g_clipboard_size = 0;
static uint32_t g_clipboard_owner = 0;

typedef struct {
    int in_use;
    uint32_t id;
    uint32_t owner_pid;
    uint32_t window_id;
} clip_watch_t;

static clip_watch_t g_clip_watches[MAX_CLIP_WATCHES];
static uint32_t g_next_clip_watch_id = 1;

void clipboard_init(void) {
    g_clipboard = NULL;
    g_clipboard_size = 0;
    g_clipboard_owner = 0;
    memset(g_clip_watches, 0, sizeof(g_clip_watches));
    g_next_clip_watch_id = 1;
    serial_puts("[CLIPBOARD] Initialized\n");
}

static void clipboard_notify_watchers(void) {
    for (int i = 0; i < MAX_CLIP_WATCHES; i++) {
        if (!g_clip_watches[i].in_use) continue;

        Window* win = gui_get_window_by_id(g_clip_watches[i].window_id);
        if (!win) {
            g_clip_watches[i].in_use = 0;
            continue;
        }

        input_event_t ev;
        memset(&ev, 0, sizeof(ev));
        ev.type = POZ_EVENT_CLIPBOARD_CHANGE;
        ev.window_id = g_clip_watches[i].window_id;
        ev.timestamp = 0;
        ev.fs.watch_id = g_clip_watches[i].id;   /* переиспользуем поле */
        wm_push_input_event(win, ev);
    }
}

int clipboard_set(const void* data, uint32_t size) {
    if (size > CLIPBOARD_MAX_SIZE) return -2;
    
    if (size == 0 || data == NULL) {
        if (g_clipboard) {
            kfree(g_clipboard);
            g_clipboard = NULL;
        }
        g_clipboard_size = 0;
        g_clipboard_owner = 0;
        clipboard_notify_watchers();
        return 0;
    }
    
    char* new_buf = (char*)kmalloc(size);
    if (!new_buf) return -3;
    
    const char* src = (const char*)data;
    for (uint32_t i = 0; i < size; i++) {
        new_buf[i] = src[i];
    }
    
    if (g_clipboard) {
        kfree(g_clipboard);
    }
    
    g_clipboard = new_buf;
    g_clipboard_size = size;
    
    task_t* task = task_get_current();
    g_clipboard_owner = task ? task->id : 0;

    clipboard_notify_watchers();
    
    return (int)size;
}

int clipboard_get(void* buf, uint32_t max_size) {
    if (!buf || max_size == 0) return -1;
    
    if (!g_clipboard || g_clipboard_size == 0) {
        return 0;
    }
    
    uint32_t to_copy = g_clipboard_size;
    if (to_copy > max_size) to_copy = max_size;
    
    char* dst = (char*)buf;
    for (uint32_t i = 0; i < to_copy; i++) {
        dst[i] = g_clipboard[i];
    }
    
    return (int)to_copy;
}

uint32_t clipboard_size(void) {
    return g_clipboard_size;
}

void clipboard_clear(void) {
    int had = (g_clipboard_size != 0);
    if (g_clipboard) {
        kfree(g_clipboard);
        g_clipboard = NULL;
    }
    g_clipboard_size = 0;
    g_clipboard_owner = 0;
    if (had) clipboard_notify_watchers();
}

uint32_t clipboard_owner(void) {
    return g_clipboard_owner;
}

/* ==================== clipboard watch ==================== */

int clipboard_watch_add(uint32_t window_id, uint32_t* out_id) {
    task_t* task = task_get_current();
    if (!task) return -1;

    /* если уже есть watch этого окна — вернуть существующий id */
    for (int i = 0; i < MAX_CLIP_WATCHES; i++) {
        if (g_clip_watches[i].in_use &&
            g_clip_watches[i].owner_pid == task->id &&
            g_clip_watches[i].window_id == window_id) {
            if (out_id) *out_id = g_clip_watches[i].id;
            return 0;
        }
    }

    int slot = -1;
    for (int i = 0; i < MAX_CLIP_WATCHES; i++) {
        if (!g_clip_watches[i].in_use) { slot = i; break; }
    }
    if (slot < 0) return -2;

    g_clip_watches[slot].in_use = 1;
    g_clip_watches[slot].id = g_next_clip_watch_id++;
    g_clip_watches[slot].owner_pid = task->id;
    g_clip_watches[slot].window_id = window_id;

    if (out_id) *out_id = g_clip_watches[slot].id;

    serial_puts("[CLIPBOARD] Watch added: id=");
    serial_puts_num(g_clip_watches[slot].id);
    serial_puts(" win=");
    serial_puts_num(window_id);
    serial_puts(" pid=");
    serial_puts_num(task->id);
    serial_puts("\n");
    return 0;
}

int clipboard_watch_remove(uint32_t watch_id) {
    task_t* task = task_get_current();
    if (!task) return -1;

    for (int i = 0; i < MAX_CLIP_WATCHES; i++) {
        if (g_clip_watches[i].in_use &&
            g_clip_watches[i].id == watch_id &&
            g_clip_watches[i].owner_pid == task->id) {
            g_clip_watches[i].in_use = 0;
            return 0;
        }
    }
    return -1;
}

void clipboard_watch_cleanup_by_pid(uint32_t pid) {
    if (pid == 0) return;
    for (int i = 0; i < MAX_CLIP_WATCHES; i++) {
        if (g_clip_watches[i].in_use && g_clip_watches[i].owner_pid == pid) {
            g_clip_watches[i].in_use = 0;
        }
    }
}

void clipboard_watch_cleanup_by_window(uint32_t window_id) {
    if (window_id == 0) return;
    for (int i = 0; i < MAX_CLIP_WATCHES; i++) {
        if (g_clip_watches[i].in_use && g_clip_watches[i].window_id == window_id) {
            g_clip_watches[i].in_use = 0;
        }
    }
}