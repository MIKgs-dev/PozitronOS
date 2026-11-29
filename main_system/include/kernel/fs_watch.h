#ifndef KERNEL_FS_WATCH_H
#define KERNEL_FS_WATCH_H

#include <stdint.h>

typedef void (*fs_watch_kernel_cb_t)(const char* path, void* userdata);

void fs_watch_init(void);
int fs_watch_add(const char* path, uint32_t window_id, uint32_t* out_id);
int fs_watch_add_kernel(const char* path, fs_watch_kernel_cb_t cb, void* userdata, uint32_t* out_id);
int fs_watch_remove(uint32_t watch_id);
void fs_watch_cleanup_by_pid(uint32_t pid);
void fs_watch_cleanup_by_window(uint32_t window_id);
void fs_watch_notify_dir_change(uint32_t dir_inode_ino);
void fs_watch_notify_file_change(uint32_t file_inode_ino);

#endif