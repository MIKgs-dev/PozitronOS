#include "kernel/fs_opbuf.h"
#include "kernel/memory.h"
#include "kernel/task.h"
#include "drivers/serial.h"
#include "lib/string.h"

typedef struct {
    int      in_use;
    uint32_t seq;
    uint32_t op;
    uint32_t owner_pid;
    uint32_t count;
    uint32_t blob_size;
    char*    blob;
} fs_opbuf_entry_t;

static fs_opbuf_entry_t g_entries[FS_OPBUF_MAX_ENTRIES];
static uint32_t g_next_seq = 1;
static uint32_t g_in_use_count = 0;

void fs_opbuf_init(void) {
    memset(g_entries, 0, sizeof(g_entries));
    g_next_seq = 1;
    g_in_use_count = 0;
    serial_puts("[FS_OPBUF] Initialized\n");
}

static void fs_opbuf_entry_free(fs_opbuf_entry_t* e) {
    if (!e) return;
    if (e->blob) {
        kfree(e->blob);
        e->blob = NULL;
    }
    e->in_use = 0;
    e->seq = 0;
    e->op = 0;
    e->owner_pid = 0;
    e->count = 0;
    e->blob_size = 0;
    if (g_in_use_count > 0) g_in_use_count--;
}

static fs_opbuf_entry_t* fs_opbuf_find_oldest(void) {
    fs_opbuf_entry_t* oldest = NULL;
    uint32_t oldest_seq = 0xFFFFFFFFu;
    for (int i = 0; i < FS_OPBUF_MAX_ENTRIES; i++) {
        if (!g_entries[i].in_use) continue;
        if (g_entries[i].seq < oldest_seq) {
            oldest_seq = g_entries[i].seq;
            oldest = &g_entries[i];
        }
    }
    return oldest;
}

static fs_opbuf_entry_t* fs_opbuf_find_free_slot(void) {
    for (int i = 0; i < FS_OPBUF_MAX_ENTRIES; i++) {
        if (!g_entries[i].in_use) return &g_entries[i];
    }
    return NULL;
}

static fs_opbuf_entry_t* fs_opbuf_find_latest(void) {
    fs_opbuf_entry_t* latest = NULL;
    uint32_t latest_seq = 0;
    for (int i = 0; i < FS_OPBUF_MAX_ENTRIES; i++) {
        if (!g_entries[i].in_use) continue;
        if (g_entries[i].seq >= latest_seq) {
            latest_seq = g_entries[i].seq;
            latest = &g_entries[i];
        }
    }
    return latest;
}

int fs_opbuf_push(uint32_t op, const void* paths_blob,
                  uint32_t blob_size, uint32_t count) {
    if (!paths_blob || blob_size == 0) return -1;
    if (blob_size > 65536) return -2;
    if (count == 0) return -3;

    task_t* task = task_get_current();
    uint32_t pid = task ? task->id : 0;

    fs_opbuf_entry_t* slot = fs_opbuf_find_free_slot();
    if (!slot) {
        slot = fs_opbuf_find_oldest();
        if (!slot) return -4;
        fs_opbuf_entry_free(slot);
    }

    char* buf = (char*)kmalloc(blob_size);
    if (!buf) return -5;

    const char* src = (const char*)paths_blob;
    for (uint32_t i = 0; i < blob_size; i++) buf[i] = src[i];

    slot->in_use = 1;
    slot->seq = g_next_seq++;
    slot->op = op;
    slot->owner_pid = pid;
    slot->count = count;
    slot->blob_size = blob_size;
    slot->blob = buf;
    g_in_use_count++;

    serial_puts("[FS_OPBUF] Push op=");
    serial_puts_num(op);
    serial_puts(" count=");
    serial_puts_num(count);
    serial_puts(" size=");
    serial_puts_num(blob_size);
    serial_puts(" seq=");
    serial_puts_num(slot->seq);
    serial_puts(" total=");
    serial_puts_num(g_in_use_count);
    serial_puts("\n");

    return 0;
}

int fs_opbuf_last(uint32_t* out_op, void* out_buf, uint32_t max_size,
                  uint32_t* out_count, uint32_t* out_blob_sz) {
    fs_opbuf_entry_t* e = fs_opbuf_find_latest();
    if (!e) return 0;

    if (out_op) *out_op = e->op;
    if (out_count) *out_count = e->count;
    if (out_blob_sz) *out_blob_sz = e->blob_size;

    if (!out_buf || max_size == 0) {
        return (int)e->blob_size;
    }

    uint32_t to_copy = e->blob_size;
    if (to_copy > max_size) to_copy = max_size;

    char* dst = (char*)out_buf;
    for (uint32_t i = 0; i < to_copy; i++) dst[i] = e->blob[i];

    return (int)to_copy;
}

uint32_t fs_opbuf_count(void) {
    return g_in_use_count;
}

void fs_opbuf_clear(void) {
    for (int i = 0; i < FS_OPBUF_MAX_ENTRIES; i++) {
        if (g_entries[i].in_use) fs_opbuf_entry_free(&g_entries[i]);
    }
    serial_puts("[FS_OPBUF] Cleared\n");
}

void fs_opbuf_cleanup_by_pid(uint32_t pid) {
    if (pid == 0) return;
    for (int i = 0; i < FS_OPBUF_MAX_ENTRIES; i++) {
        if (g_entries[i].in_use && g_entries[i].owner_pid == pid) {
            fs_opbuf_entry_free(&g_entries[i]);
        }
    }
}