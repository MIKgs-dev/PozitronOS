#ifndef KERNEL_FS_OPBUF_H
#define KERNEL_FS_OPBUF_H

#include <stdint.h>

#define FS_OPBUF_MAX_ENTRIES  16

#define FS_OP_COPY  0
#define FS_OP_MOVE  1
#define FS_OP_DEL   2

void fs_opbuf_init(void);

int fs_opbuf_push(uint32_t op, const void* paths_blob,
                  uint32_t blob_size, uint32_t count);

int fs_opbuf_last(uint32_t* out_op, void* out_buf, uint32_t max_size,
                  uint32_t* out_count, uint32_t* out_blob_sz);

uint32_t fs_opbuf_count(void);

void fs_opbuf_clear(void);

void fs_opbuf_cleanup_by_pid(uint32_t pid);

#endif