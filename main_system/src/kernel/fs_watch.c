#include "kernel/fs_watch.h"
#include "kernel/memory.h"
#include "kernel/task.h"
#include "drivers/serial.h"
#include "lib/string.h"
#include "gui/gui.h"
#include "core/event.h"

#define MAX_WATCHES 64

typedef struct {
    int in_use;
    uint32_t id;
    uint32_t owner_pid;
    uint32_t window_id;
    uint32_t inode_ino;
    int is_dir;
    char path[256];
    fs_watch_kernel_cb_t kernel_cb;
    void* kernel_userdata;
    int is_kernel;
} fs_watch_t;

static fs_watch_t g_watches[MAX_WATCHES];
static uint32_t g_next_watch_id = 1;

void fs_watch_init(void) {
    memset(g_watches, 0, sizeof(g_watches));
    g_next_watch_id = 1;
    serial_puts("[FS_WATCH] Initialized\n");
}

int fs_watch_add(const char* path, uint32_t window_id, uint32_t* out_id) {
    if (!path || !path[0]) return -1;

    task_t* task = task_get_current();
    if (!task) return -1;
    uint32_t pid = task->id;

    for (int i = 0; i < MAX_WATCHES; i++) {
        if (g_watches[i].in_use && !g_watches[i].is_kernel &&
            g_watches[i].owner_pid == pid &&
            strcmp(g_watches[i].path, path) == 0) {
            *out_id = g_watches[i].id;
            return 0;
        }
    }

    int slot = -1;
    for (int i = 0; i < MAX_WATCHES; i++) {
        if (!g_watches[i].in_use) {
            slot = i;
            break;
        }
    }
    if (slot < 0) return -2;

    int is_dir = (path[strlen(path) - 1] == '/');

    char lookup_path[256];
    strncpy(lookup_path, path, 255);
    lookup_path[255] = '\0';
    if (is_dir && strlen(lookup_path) > 1) {
        size_t l = strlen(lookup_path);
        if (l > 0 && lookup_path[l - 1] == '/') lookup_path[l - 1] = '\0';
    }

    struct vfs_inode* inode = NULL;
    if (vfs_stat(lookup_path, &inode) != 0) {
        return -3;
    }

    if (is_dir && !(inode->i_mode & FS_DIRECTORY)) return -4;
    if (!is_dir && (inode->i_mode & FS_DIRECTORY)) return -4;

    g_watches[slot].in_use = 1;
    g_watches[slot].id = g_next_watch_id++;
    g_watches[slot].owner_pid = pid;
    g_watches[slot].window_id = window_id;
    g_watches[slot].inode_ino = inode->i_ino;
    g_watches[slot].is_dir = is_dir;
    g_watches[slot].kernel_cb = NULL;
    g_watches[slot].kernel_userdata = NULL;
    g_watches[slot].is_kernel = 0;
    strncpy(g_watches[slot].path, path, 255);
    g_watches[slot].path[255] = '\0';

    *out_id = g_watches[slot].id;

    serial_puts("[FS_WATCH] Added: ");
    serial_puts(path);
    serial_puts(" (pid=");
    serial_puts_num(pid);
    serial_puts(", id=");
    serial_puts_num(g_watches[slot].id);
    serial_puts(")\n");

    return 0;
}

int fs_watch_add_kernel(const char* path, fs_watch_kernel_cb_t cb, void* userdata,
                        uint32_t* out_id) {
    if (!path || !path[0] || !cb) return -1;

    for (int i = 0; i < MAX_WATCHES; i++) {
        if (g_watches[i].in_use && g_watches[i].is_kernel &&
            strcmp(g_watches[i].path, path) == 0) {
            if (out_id) *out_id = g_watches[i].id;
            return 0;
        }
    }

    int slot = -1;
    for (int i = 0; i < MAX_WATCHES; i++) {
        if (!g_watches[i].in_use) {
            slot = i;
            break;
        }
    }
    if (slot < 0) return -2;

    int is_dir = (path[strlen(path) - 1] == '/');

    char lookup_path[256];
    strncpy(lookup_path, path, 255);
    lookup_path[255] = '\0';
    if (is_dir && strlen(lookup_path) > 1) {
        size_t l = strlen(lookup_path);
        if (l > 0 && lookup_path[l - 1] == '/') lookup_path[l - 1] = '\0';
    }

    struct vfs_inode* inode = NULL;
    if (vfs_stat(lookup_path, &inode) != 0) {
        return -3;
    }

    if (is_dir && !(inode->i_mode & FS_DIRECTORY)) return -4;
    if (!is_dir && (inode->i_mode & FS_DIRECTORY)) return -4;

    g_watches[slot].in_use = 1;
    g_watches[slot].id = g_next_watch_id++;
    g_watches[slot].owner_pid = 0;
    g_watches[slot].window_id = 0;
    g_watches[slot].inode_ino = inode->i_ino;
    g_watches[slot].is_dir = is_dir;
    g_watches[slot].kernel_cb = cb;
    g_watches[slot].kernel_userdata = userdata;
    g_watches[slot].is_kernel = 1;
    strncpy(g_watches[slot].path, path, 255);
    g_watches[slot].path[255] = '\0';

    if (out_id) *out_id = g_watches[slot].id;

    serial_puts("[FS_WATCH] Kernel watch added: ");
    serial_puts(path);
    serial_puts(" (id=");
    serial_puts_num(g_watches[slot].id);
    serial_puts(")\n");

    return 0;
}

int fs_watch_remove(uint32_t watch_id) {
    if (watch_id == 0) return -1;

    for (int i = 0; i < MAX_WATCHES; i++) {
        if (!g_watches[i].in_use || g_watches[i].id != watch_id) continue;

        if (g_watches[i].is_kernel) {
            g_watches[i].in_use = 0;
            g_watches[i].kernel_cb = NULL;
            g_watches[i].kernel_userdata = NULL;
            return 0;
        }

        task_t* task = task_get_current();
        if (!task) return -1;
        if (g_watches[i].owner_pid == task->id) {
            g_watches[i].in_use = 0;
            return 0;
        }
        return -1;
    }
    return -1;
}

void fs_watch_cleanup_by_pid(uint32_t pid) {
    if (pid == 0) return;
    for (int i = 0; i < MAX_WATCHES; i++) {
        if (g_watches[i].in_use && !g_watches[i].is_kernel &&
            g_watches[i].owner_pid == pid) {
            g_watches[i].in_use = 0;
        }
    }
}

void fs_watch_cleanup_by_window(uint32_t window_id) {
    if (window_id == 0) return;
    for (int i = 0; i < MAX_WATCHES; i++) {
        if (g_watches[i].in_use && !g_watches[i].is_kernel &&
            g_watches[i].window_id == window_id) {
            g_watches[i].in_use = 0;
        }
    }
}

static void fs_watch_fire(uint32_t watch_index) {
    fs_watch_t* w = &g_watches[watch_index];

    if (w->is_kernel) {
        if (w->kernel_cb) {
            w->kernel_cb(w->path, w->kernel_userdata);
        }
        return;
    }

    Window* win = gui_get_window_by_id(w->window_id);
    if (!win) {
        w->in_use = 0;
        return;
    }

    input_event_t ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = POZ_EVENT_FS_CHANGE;
    ev.window_id = w->window_id;
    ev.timestamp = 0;
    ev.fs.watch_id = w->id;
    wm_push_input_event(win, ev);
}

void fs_watch_notify_dir_change(uint32_t dir_inode_ino) {
    for (int i = 0; i < MAX_WATCHES; i++) {
        if (g_watches[i].in_use && g_watches[i].is_dir &&
            g_watches[i].inode_ino == dir_inode_ino) {
            fs_watch_fire(i);
        }
    }
}

void fs_watch_notify_file_change(uint32_t file_inode_ino) {
    for (int i = 0; i < MAX_WATCHES; i++) {
        if (g_watches[i].in_use && !g_watches[i].is_dir &&
            g_watches[i].inode_ino == file_inode_ino) {
            fs_watch_fire(i);
        }
    }
}