#include "kernel/access.h"
#include "fs/vfs.h"
#include "lib/string.h"
#include <stddef.h>

static int perm_mask_for_op(int op) {
    int mask = 0;
    if (op & ACCESS_READ)  mask |= 4;
    if (op & ACCESS_WRITE) mask |= 2;
    if (op & ACCESS_EXEC)  mask |= 1;
    return mask;
}

static int check_bits(uint16_t perm_bits, int mask) {
    return ((perm_bits & mask) == mask) ? 0 : POZ_EPERM;
}

int can_access(struct vfs_inode* inode, uint32_t uid, uint32_t gid, int op) {
    if (!inode) return POZ_EPERM;
    if (uid == 0) return 0;

    int mask = perm_mask_for_op(op);
    if (mask == 0) return 0;

    if (uid == inode->i_uid) {
        return check_bits((inode->i_perm >> 6) & 7, mask);
    }
    if (gid != 0 && gid == inode->i_gid) {
        return check_bits((inode->i_perm >> 3) & 7, mask);
    }
    return check_bits(inode->i_perm & 7, mask);
}

int access_check_path(uint32_t uid, uint32_t gid, const char* path, int op) {
    if (!path || !path[0] || path[0] != '/') return POZ_EPERM;

    char buffer[256];
    uint32_t n = 0;
    while (path[n] && n < 255) { buffer[n] = path[n]; n++; }
    buffer[n] = '\0';

    uint32_t i = 0;
    while (buffer[i]) {
        while (buffer[i] == '/') i++;
        if (!buffer[i]) break;

        while (buffer[i] && buffer[i] != '/') i++;

        char saved = buffer[i];
        buffer[i] = '\0';

        struct vfs_inode* inode = NULL;
        if (vfs_stat(buffer, &inode) != 0) {
            buffer[i] = saved;
            return POZ_EPERM;
        }

        int is_final = (saved == '\0' ||
                        (saved == '/' && buffer[i + 1] == '\0'));

        int rc = can_access(inode, uid, gid,
                            is_final ? op : ACCESS_EXEC);

        buffer[i] = saved;

        if (rc != 0) return rc;
    }
    return 0;
}