#ifndef KERNEL_ACCESS_H
#define KERNEL_ACCESS_H

#include <stdint.h>
#include "fs/vfs.h"

#define POZ_EPERM   (-13)
#define POZ_EACCES  (-13)

#define ACCESS_READ   (1 << 0)
#define ACCESS_WRITE  (1 << 1)
#define ACCESS_EXEC   (1 << 2)

int can_access(struct vfs_inode* inode, uint32_t uid, uint32_t gid, int op);
int access_check_path(uint32_t uid, uint32_t gid, const char* path, int op);

#endif