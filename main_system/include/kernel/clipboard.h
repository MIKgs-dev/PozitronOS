#ifndef KERNEL_CLIPBOARD_H
#define KERNEL_CLIPBOARD_H

#include <stdint.h>

#define CLIPBOARD_MAX_SIZE 65536

void clipboard_init(void);
int clipboard_set(const void* data, uint32_t size);
int clipboard_get(void* buf, uint32_t max_size);
uint32_t clipboard_size(void);
void clipboard_clear(void);
uint32_t clipboard_owner(void);

int  clipboard_watch_add(uint32_t window_id, uint32_t* out_id);
int  clipboard_watch_remove(uint32_t watch_id);
void clipboard_watch_cleanup_by_pid(uint32_t pid);
void clipboard_watch_cleanup_by_window(uint32_t window_id);

#endif