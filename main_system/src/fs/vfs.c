#include "fs/vfs.h"
#include "fs/ext2.h"
#include "fs/fat32.h"
#include "fs/exfat.h"
#include "fs/ntfs.h"
#include "kernel/memory.h"
#include "drivers/serial.h"
#include "lib/string.h"
#include "kernel/notif.h"
#include "kernel/task.h"
#include "kernel/access.h"
#include "kernel/fs_watch.h"
#include <stddef.h>
#include <stdio.h>

#define MAX_MOUNTS 16
#define MAX_FILESYSTEMS 8
#define MAX_OPEN_FILES 64

#define VFS_MAGIC_FAT32 0x46333220U
#define VFS_MAGIC_EXFAT 0x45584641U

typedef struct vfs_mount {
    char mountpoint[256];
    char device[32];
    char fstype[16];
    uint32_t disk_id;
    struct vfs_superblock* sb;
    struct vfs_mount* next;
} vfs_mount_t;

typedef struct {
    disk_t* parent;
    uint64_t start_lba;
    uint64_t sector_count;
} vfs_vol_slice_t;

static int vfs_slice_read(disk_t* slice_disk, uint64_t lba, uint32_t count, void* buffer);

typedef struct {
    char username[32];
    uint32_t uid;
    uint32_t gid;
} vfs_saved_user_t;

static vfs_filesystem_t* filesystems[MAX_FILESYSTEMS];
static int fs_count = 0;

static vfs_mount_t* mounts = NULL;
static struct vfs_file* open_files[MAX_OPEN_FILES];
static int open_file_count = 0;

static vfs_mount_t* root_mount = NULL;

static int vfs_inode_ignores_perms(const struct vfs_inode* inode) {
    if (!inode || !inode->sb) return 0;
    uint32_t m = inode->sb->s_magic;
    return (m == VFS_MAGIC_FAT32 || m == VFS_MAGIC_EXFAT) ? 1 : 0;
}

static int vfs_check_access(const struct vfs_inode* inode, uint32_t uid, uint32_t gid, int mask) {
    if (vfs_inode_ignores_perms(inode)) {
        return 0;
    }
    return can_access((struct vfs_inode*)inode, uid, gid, mask);
}

static int path_matches_mount(const char* path, const char* mp) {
    int mp_len = strlen(mp);
    if (mp_len == 0) return 0;

    if (strcmp(mp, "/") == 0) {
        return (path[0] == '/') ? 1 : 0;
    }

    if (strncmp(path, mp, mp_len) != 0) return 0;
    char next = path[mp_len];
    return (next == '\0' || next == '/') ? 1 : 0;
}

static vfs_mount_t* find_mount(const char* path) {
    if (!path) return root_mount;

    vfs_mount_t* m = mounts;
    vfs_mount_t* best = NULL;
    int best_len = -1;

    while (m) {
        if (path_matches_mount(path, m->mountpoint)) {
            int len = strlen(m->mountpoint);
            if (len > best_len) {
                best = m;
                best_len = len;
            }
        }
        m = m->next;
    }

    return best ? best : root_mount;
}

void vfs_free_inode(struct vfs_inode* inode) {
    if (!inode) return;
    if (inode->sb && inode->sb->s_root == inode) {
        return;
    }
    if (!inode->sb && inode->i_ino == EXT2_ROOT_INO) {
        return;
    }
    kfree(inode);
}

static int vfs_op_from_flags(int flags) {
    int acc = 0;
    int mode = flags & 0x0003;
    if (mode == FS_O_RDWR) {
        acc = ACCESS_READ | ACCESS_WRITE;
    } else if (mode == FS_O_WRONLY) {
        acc = ACCESS_WRITE;
    } else {
        acc = ACCESS_READ;
    }
    if (flags & (FS_O_TRUNC | FS_O_APPEND)) {
        acc |= ACCESS_WRITE;
    }
    return acc;
}

static int path_walk(const char* path, struct vfs_inode** result) {
    if (!path || !result) return -1;

    vfs_mount_t* m = find_mount(path);
    if (!m || !m->sb || !m->sb->s_root) return -1;

    struct vfs_inode* current = m->sb->s_root;
    const char* rel = path;

    if (strcmp(m->mountpoint, "/") != 0) {
        int mp_len = strlen(m->mountpoint);
        rel = path + mp_len;
    }

    char buffer[256];
    char* token;
    char* saveptr = NULL;

    while (*rel == '/') rel++;
    if (*rel == '\0') {
        *result = current;
        return 0;
    }

    strncpy(buffer, rel, sizeof(buffer) - 1);
    buffer[sizeof(buffer) - 1] = '\0';

    token = strtok_r(buffer, "/", &saveptr);
    while (token) {
        if (!current->iops || !current->iops->lookup) return -1;

        struct vfs_inode* next_inode = NULL;
        if (current->iops->lookup(current, token, &next_inode) != 0) return -1;

        current = next_inode;
        token = strtok_r(NULL, "/", &saveptr);
    }

    *result = current;
    return 0;
}

int vfs_init(void) {
    serial_puts("[VFS] Initializing...\n");

    mounts = NULL;
    open_file_count = 0;
    root_mount = NULL;

    memset(filesystems, 0, sizeof(filesystems));
    memset(open_files, 0, sizeof(open_files));
    fs_count = 0;

    ext2_init();
    fat32_init();
    exfat_init();
    ntfs_init();

    serial_puts("[VFS] Initialized\n");
    return 0;
}

int vfs_register_fs(vfs_filesystem_t* fs) {
    if (!fs) return -1;

    if (fs_count >= MAX_FILESYSTEMS) {
        notif_printf(NOTIF_ERROR, "VFS", "FS registry full! Cannot register: %s", fs->name);
        return -1;
    }

    for (int i = 0; i < fs_count; i++) {
        if (strcmp(filesystems[i]->name, fs->name) == 0) return -1;
    }

    filesystems[fs_count++] = fs;

    serial_puts("[VFS] Registered filesystem: ");
    serial_puts(fs->name);
    serial_puts("\n");

    return 0;
}

vfs_filesystem_t* vfs_get_fs(const char* name) {
    for (int i = 0; i < fs_count; i++) {
        if (strcmp(filesystems[i]->name, name) == 0) return filesystems[i];
    }
    return NULL;
}

int vfs_mount(const char* device, const char* mountpoint, const char* fstype) {
    vfs_filesystem_t* fs;
    vfs_mount_t* m;
    disk_t* disk;
    int disk_idx;

    if (!device || !mountpoint || !fstype) return -1;

    fs = vfs_get_fs(fstype);
    if (!fs) {
        notif_printf(NOTIF_ERROR, "VFS", "Unknown filesystem type: %s", fstype);
        return -1;
    }

    disk_idx = atoi(device);
    disk = disk_get(disk_idx);
    if (!disk) {
        notif_printf(NOTIF_ERROR, "VFS", "Disk device %s not found", device);
        return -1;
    }

    m = kmalloc(sizeof(vfs_mount_t));
    if (!m) {
        notif_error("VFS", "Kernel memory allocation failed for mount structure");
        return -1;
    }

    {
        vfs_mount_t* it = mounts;
        while (it) {
            if (strcmp(it->mountpoint, mountpoint) == 0) {
                notif_printf(NOTIF_WARNING, "VFS", "Mountpoint %s already in use",
                             mountpoint);
                kfree(m);
                return -1;
            }
            it = it->next;
        }
    }

    memset(m, 0, sizeof(vfs_mount_t));
    strncpy(m->mountpoint, mountpoint, sizeof(m->mountpoint) - 1);
    strncpy(m->device, device, sizeof(m->device) - 1);
    strncpy(m->fstype, fstype, sizeof(m->fstype) - 1);
    m->disk_id = (uint32_t)disk_idx;

    if (fs->mount(disk, &m->sb) != 0) {
        kfree(m);
        return -1;
    }

    if (m->sb && m->sb->sops && m->sb->sops->get_label) {
        m->sb->sops->get_label(m->sb, m->sb->s_label, sizeof(m->sb->s_label));
    }

    m->next = mounts;
    mounts = m;

    if (strcmp(mountpoint, "/") == 0) {
        root_mount = m;
        serial_puts("[VFS] Root filesystem mounted\n");
    }

    serial_puts("[VFS] Mounted ");
    serial_puts(fstype);
    serial_puts(" on ");
    serial_puts(mountpoint);
    serial_puts("\n");

    return 0;
}

int vfs_umount(const char* mountpoint) {
    vfs_mount_t* m = mounts;
    vfs_mount_t* prev = NULL;

    if (!mountpoint) return -1;
    if (strcmp(mountpoint, "/") == 0) {
        notif_error("VFS", "Cannot unmount root filesystem");
        return -1;
    }

    while (m) {
        if (strcmp(m->mountpoint, mountpoint) == 0) {
            for (int i = 0; i < open_file_count; i++) {
                if (open_files[i]->f_inode && open_files[i]->f_inode->sb == m->sb) {
                    notif_printf(NOTIF_WARNING, "VFS",
                                 "Cannot unmount %s: files still open", mountpoint);
                    return -1;
                }
            }

            int v_disk_idx = -1;
            int v_vol_idx = -1;
            if (disk_find_volume_by_mountpoint(mountpoint, &v_disk_idx, &v_vol_idx) == 0) {
                disk_clear_volume_mount_info(v_disk_idx, v_vol_idx);
            }

            if (prev) {
                prev->next = m->next;
            } else {
                mounts = m->next;
            }

            if (m->sb && m->sb->sops && m->sb->sops->sync) {
                m->sb->sops->sync(m->sb);
            }

            if (m->sb && m->sb->sops && m->sb->sops->put_super) {
                m->sb->sops->put_super(m->sb);
                m->sb->private_data = NULL;
            } else if (m->sb && m->sb->private_data && strcmp(m->fstype, "ext2") == 0) {
                kfree_aligned(m->sb->private_data);
                m->sb->private_data = NULL;
            }

            if (m->sb && m->sb->s_root) {
                kfree(m->sb->s_root);
                m->sb->s_root = NULL;
            }
            if (m->sb && m->sb->s_disk && m->sb->s_disk->read == vfs_slice_read) {
                if (m->sb->s_disk->private_data) {
                    kfree(m->sb->s_disk->private_data);
                }
                kfree(m->sb->s_disk);
                m->sb->s_disk = NULL;
            }
            if (m->sb) {
                kfree(m->sb);
                m->sb = NULL;
            }

            kfree(m);
            return 0;
        }
        prev = m;
        m = m->next;
    }

    notif_printf(NOTIF_WARNING, "VFS", "Mountpoint not found: %s", mountpoint);
    return -1;
}

int vfs_get_fs_count(void) {
    return fs_count;
}

const char* vfs_get_fs_name(int index) {
    if (index < 0 || index >= fs_count || !filesystems[index]) return NULL;
    return filesystems[index]->name;
}

static void vfs_elevate_root(vfs_saved_user_t* saved) {
    const char* u = task_get_username();
    if (u) {
        strncpy(saved->username, u, sizeof(saved->username) - 1);
        saved->username[sizeof(saved->username) - 1] = '\0';
    } else {
        saved->username[0] = '\0';
    }
    saved->uid = task_get_uid();
    saved->gid = task_get_gid();
    task_set_user("root", 0, 0);
}

static void vfs_restore_user(const vfs_saved_user_t* saved) {
    task_set_user(saved->username[0] ? saved->username : "root", saved->uid, saved->gid);
}

static int vfs_slice_read(disk_t* slice_disk, uint64_t lba, uint32_t count, void* buffer) {
    vfs_vol_slice_t* sl = (vfs_vol_slice_t*)slice_disk->private_data;
    if (!sl || !sl->parent || !sl->parent->read) return -1;
    if (lba + (uint64_t)count > sl->sector_count) return -1;
    return sl->parent->read(sl->parent, sl->start_lba + lba, count, buffer);
}

static int vfs_slice_write(disk_t* slice_disk, uint64_t lba, uint32_t count, void* buffer) {
    vfs_vol_slice_t* sl = (vfs_vol_slice_t*)slice_disk->private_data;
    if (!sl || !sl->parent || !sl->parent->write) return -1;
    if (lba + (uint64_t)count > sl->sector_count) return -1;
    return sl->parent->write(sl->parent, sl->start_lba + lba, count, buffer);
}

static int vfs_slice_flush(disk_t* slice_disk) {
    vfs_vol_slice_t* sl = (vfs_vol_slice_t*)slice_disk->private_data;
    if (!sl || !sl->parent || !sl->parent->flush) return 0;
    return sl->parent->flush(sl->parent);
}

int vfs_mount_volume(int disk_idx, int vol_index, const char* mountpoint, const char* fstype) {
    if (disk_idx < 0 || !mountpoint || !fstype) return -1;

    disk_t* disk = disk_get(disk_idx);
    if (!disk) return -1;

    disk_volume_t vol;
    if (disk_get_volume(disk_idx, vol_index, &vol) != 0) return -1;

    vfs_filesystem_t* fs = vfs_get_fs(fstype);
    if (!fs || !fs->mount) return -1;

    {
        vfs_mount_t* it = mounts;
        while (it) {
            if (strcmp(it->mountpoint, mountpoint) == 0) {
                return -1;
            }
            it = it->next;
        }
    }

    vfs_vol_slice_t* sl = (vfs_vol_slice_t*)kmalloc(sizeof(vfs_vol_slice_t));
    if (!sl) return -1;
    memset(sl, 0, sizeof(*sl));
    sl->parent = disk;
    sl->start_lba = vol.start_lba;
    sl->sector_count = vol.sector_count;

    disk_t* vdisk = (disk_t*)kmalloc(sizeof(disk_t));
    if (!vdisk) {
        kfree(sl);
        return -1;
    }
    memset(vdisk, 0, sizeof(*vdisk));
    *vdisk = *disk;
    vdisk->sectors = vol.sector_count;
    vdisk->partition_offset = vol.start_lba;
    vdisk->partition_count = 0;
    vdisk->volume_count = 0;
    vdisk->private_data = sl;
    vdisk->private_id = vol_index;
    vdisk->read = vfs_slice_read;
    vdisk->write = vfs_slice_write;
    vdisk->flush = vfs_slice_flush;

    vfs_mount_t* m = (vfs_mount_t*)kmalloc(sizeof(vfs_mount_t));
    if (!m) {
        kfree(vdisk);
        kfree(sl);
        return -1;
    }
    memset(m, 0, sizeof(*m));
    strncpy(m->mountpoint, mountpoint, sizeof(m->mountpoint) - 1);
    strncpy(m->device, vol.raw_name, sizeof(m->device) - 1);
    strncpy(m->fstype, fstype, sizeof(m->fstype) - 1);
    m->disk_id = (uint32_t)disk_idx;

    if (fs->mount(vdisk, &m->sb) != 0) {
        kfree(m);
        kfree(vdisk);
        kfree(sl);
        return -1;
    }

    if (m->sb) {
        m->sb->s_disk = vdisk;
        if (m->sb->sops && m->sb->sops->get_label) {
            if (m->sb->sops->get_label(m->sb, m->sb->s_label, sizeof(m->sb->s_label)) != 0) {
                m->sb->s_label[0] = '\0';
            }
        }
    }

    disk_set_volume_mount_info(disk_idx, vol_index, mountpoint, fstype,
                               m->sb ? m->sb->s_label : NULL);

    m->next = mounts;
    mounts = m;

    serial_puts("[VFS] Mounted volume ");
    serial_puts(vol.display_name);
    serial_puts(" (");
    serial_puts(vol.raw_name);
    serial_puts(") on ");
    serial_puts(mountpoint);
    serial_puts("\n");

    return 0;
}

int vfs_mount_disk_volumes(int disk_idx, const char* base_dir) {
    vfs_saved_user_t saved;
    disk_t* disk = disk_get(disk_idx);
    if (!disk) return -1;

    const char* root_dir = (base_dir && base_dir[0]) ? base_dir : "/mnt";

    vfs_elevate_root(&saved);

    if (!vfs_exists(root_dir)) {
        vfs_mkdir_p(root_dir, 0755);
    }

    int mounted_any = 0;
    int vcount = disk_get_volume_count(disk_idx);
    int fs_total = vfs_get_fs_count();

    for (int vi = 0; vi < vcount; vi++) {
        disk_volume_t vol;
        if (disk_get_volume(disk_idx, vi, &vol) != 0) continue;

        char mp[256];
        snprintf(mp, sizeof(mp), "%s/%s", root_dir, vol.raw_name);

        if (!vfs_exists(mp)) {
            vfs_mkdir_p(mp, 0755);
        }

        for (int fi = 0; fi < fs_total; fi++) {
            const char* fs_name = vfs_get_fs_name(fi);
            if (!fs_name) continue;
            if (vfs_mount_volume(disk_idx, vi, mp, fs_name) == 0) {
                mounted_any++;
                break;
            }
        }
    }

    vfs_restore_user(&saved);
    return (mounted_any > 0) ? 0 : -1;
}

int vfs_mount_auto_disk(int disk_idx, const char* mountpoint) {
    if (disk_idx < 0 || !mountpoint) return -1;
    disk_t* d = disk_get(disk_idx);
    if (!d) return -1;

    if (d->volume_count > 0) {
        return vfs_mount_disk_volumes(disk_idx, "/mnt");
    }

    char dev_str[16];
    vfs_saved_user_t saved;

    vfs_elevate_root(&saved);

    if (!vfs_exists("/mnt")) {
        vfs_mkdir_p("/mnt", 0755);
    }
    if (!vfs_exists(mountpoint)) {
        vfs_mkdir_p(mountpoint, 0755);
    }

    snprintf(dev_str, sizeof(dev_str), "%d", disk_idx);

    int mounted = -1;
    int count = vfs_get_fs_count();
    for (int i = 0; i < count; i++) {
        const char* fs_name = vfs_get_fs_name(i);
        if (!fs_name) continue;
        if (vfs_mount(dev_str, mountpoint, fs_name) == 0) {
            mounted = 0;
            break;
        }
    }

    vfs_restore_user(&saved);
    return mounted;
}

int vfs_umount_by_disk(uint32_t disk_id) {
    int unmounted = 0;
    vfs_mount_t* m = mounts;
    while (m) {
        vfs_mount_t* next = m->next;
        if (m->disk_id == disk_id && strcmp(m->mountpoint, "/") != 0) {
            char mp_copy[256];
            strncpy(mp_copy, m->mountpoint, sizeof(mp_copy) - 1);
            mp_copy[sizeof(mp_copy) - 1] = '\0';
            if (vfs_umount(mp_copy) == 0) {
                unmounted++;
            }
        }
        m = next;
    }
    return unmounted;
}

int vfs_get_volume_label(const char* path, char* buf, size_t size) {
    if (!path || !buf || size == 0) return -1;
    buf[0] = '\0';

    vfs_mount_t* m = find_mount(path);
    if (!m || !m->sb) return -1;

    if (m->sb->sops && m->sb->sops->get_label) {
        int rc = m->sb->sops->get_label(m->sb, m->sb->s_label, sizeof(m->sb->s_label));
        if (rc != 0) {
            m->sb->s_label[0] = '\0';
        }
    }

    if (m->sb->s_label[0] != '\0') {
        strncpy(buf, m->sb->s_label, size - 1);
        buf[size - 1] = '\0';
        return 0;
    }

    int v_disk_idx = -1;
    int v_vol_idx = -1;
    if (disk_find_volume_by_mountpoint(m->mountpoint, &v_disk_idx, &v_vol_idx) == 0) {
        disk_volume_t vol;
        if (disk_get_volume(v_disk_idx, v_vol_idx, &vol) == 0 && vol.raw_name[0] != '\0') {
            strncpy(buf, vol.raw_name, size - 1);
            buf[size - 1] = '\0';
            return 0;
        }
    }

    if (m->device[0] != '\0') {
        strncpy(buf, m->device, size - 1);
        buf[size - 1] = '\0';
        return 0;
    }

    return 0;
}

int vfs_set_volume_label(const char* path, const char* label) {
    if (!path) return -1;

    vfs_mount_t* m = find_mount(path);
    if (!m || !m->sb || !m->sb->sops || !m->sb->sops->set_label) return -1;

    int rc = m->sb->sops->set_label(m->sb, label ? label : "");
    if (rc == 0) {
        if (m->sb->sops->get_label) {
            m->sb->sops->get_label(m->sb, m->sb->s_label, sizeof(m->sb->s_label));
        } else {
            strncpy(m->sb->s_label, label ? label : "", sizeof(m->sb->s_label) - 1);
            m->sb->s_label[sizeof(m->sb->s_label) - 1] = '\0';
        }
        if (m->sb->sops->sync) {
            m->sb->sops->sync(m->sb);
        }
    }
    return rc;
}

int vfs_open(const char* path, int flags, struct vfs_file** file) {
    struct vfs_inode* inode;
    struct vfs_file* f;
    int ret;

    if (!path || !file) return -1;

    if (open_file_count >= MAX_OPEN_FILES) {
        notif_printf(NOTIF_WARNING, "VFS", "Max open files reached (%d). Cannot open: %s", MAX_OPEN_FILES, path);
        return -1;
    }

    uint32_t cur_uid = task_get_uid();
    uint32_t cur_gid = task_get_gid();

    if (path_walk(path, &inode) != 0) {
        if (!(flags & FS_O_CREAT)) return -1;

        char dir_path[256];
        char name[256];
        struct vfs_inode* parent;

        vfs_path_split(path, dir_path, name);

        if (path_walk(dir_path, &parent) != 0) return -1;
        if (!parent->iops || !parent->iops->create) return -1;

        if (vfs_check_access(parent, cur_uid, cur_gid, ACCESS_WRITE | ACCESS_EXEC) != 0) {
            return POZ_EPERM;
        }

        if (parent->iops->create(parent, name, FS_IRUSR | FS_IWUSR, &inode) != 0) {
            notif_printf(NOTIF_ERROR, "VFS Open", "Failed to create file: %s", path);
            return -1;
        }

        inode->i_uid  = cur_uid;
        inode->i_gid  = cur_gid;
        inode->i_perm = 0600;

        if (inode->sb && inode->sb->sops && inode->sb->sops->write_inode) {
            inode->sb->sops->write_inode(inode->sb, inode);
        }

        if (parent->sb && parent->sb->sops && parent->sb->sops->sync) {
            parent->sb->sops->sync(parent->sb);
        }

        fs_watch_notify_dir_change(parent->i_ino);
    } else {
        int acc = vfs_op_from_flags(flags);
        if (vfs_check_access(inode, cur_uid, cur_gid, acc) != 0) {
            return POZ_EPERM;
        }
    }

    f = kmalloc(sizeof(struct vfs_file));
    if (!f) return -1;

    memset(f, 0, sizeof(struct vfs_file));
    f->f_flags = flags;
    f->f_inode = inode;
    f->fops = inode->fops;
    f->f_pos = 0;

    if (flags & FS_O_TRUNC && inode->iops && inode->iops->truncate) {
        inode->iops->truncate(inode, 0);
        if (inode->sb && inode->sb->sops && inode->sb->sops->sync) {
            inode->sb->sops->sync(inode->sb);
        }
        fs_watch_notify_file_change(inode->i_ino);
    }

    if (f->fops && f->fops->open) {
        ret = f->fops->open(inode, f);
        if (ret != 0) {
            kfree(f);
            return ret;
        }
    }

    open_files[open_file_count++] = f;
    *file = f;

    return 0;
}

int vfs_close(struct vfs_file* file) {
    int i;
    int ret = 0;

    if (!file) return -1;

    if (file->fops && file->fops->close) {
        ret = file->fops->close(file);
    }

    if (file->f_flags & (FS_O_WRONLY | FS_O_RDWR | FS_O_CREAT | FS_O_TRUNC | FS_O_APPEND)) {
        if (file->f_inode && file->f_inode->sb && file->f_inode->sb->sops && file->f_inode->sb->sops->sync) {
            file->f_inode->sb->sops->sync(file->f_inode->sb);
        }
    }

    for (i = 0; i < open_file_count; i++) {
        if (open_files[i] == file) {
            open_files[i] = open_files[--open_file_count];
            break;
        }
    }

    kfree(file);
    return ret;
}

int vfs_read(struct vfs_file* file, void* buf, uint32_t size, uint32_t* bytes_read) {
    if (!file || !buf || !bytes_read) return -1;
    if (!file->fops || !file->fops->read) return -1;

    if (vfs_check_access(file->f_inode, task_get_uid(), task_get_gid(), ACCESS_READ) != 0) {
        return POZ_EPERM;
    }

    return file->fops->read(file, buf, size, bytes_read);
}

int vfs_write(struct vfs_file* file, const void* buf, uint32_t size, uint32_t* bytes_written) {
    if (!file || !buf || !bytes_written) return -1;
    if (!file->fops || !file->fops->write) return -1;

    if (vfs_check_access(file->f_inode, task_get_uid(), task_get_gid(), ACCESS_WRITE) != 0) {
        return POZ_EPERM;
    }

    int ret = file->fops->write(file, buf, size, bytes_written);

    if (ret == 0 && file->f_inode) {
        fs_watch_notify_file_change(file->f_inode->i_ino);
    }

    return ret;
}

int vfs_lseek(struct vfs_file* file, uint32_t offset, int whence) {
    if (!file) return -1;
    if (!file->fops || !file->fops->lseek) return -1;

    return file->fops->lseek(file, offset, whence);
}

int vfs_readdir(struct vfs_file* file, struct vfs_dirent* dirent, uint32_t* bytes_read) {
    if (!file || !dirent || !bytes_read) return -1;
    if (!file->fops || !file->fops->readdir) return -1;

    if (vfs_check_access(file->f_inode, task_get_uid(), task_get_gid(), ACCESS_READ) != 0) {
        return POZ_EPERM;
    }

    return file->fops->readdir(file, dirent, bytes_read);
}

int vfs_stat(const char* path, struct vfs_inode** inode) {
    if (!path || !inode) return -1;
    return path_walk(path, inode);
}

int vfs_mkdir(const char* path, uint32_t mode) {
    struct vfs_inode* parent;
    struct vfs_inode* existing;
    char dir[256];
    char name[256];
    int ret;

    if (!path) return -1;

    if (vfs_stat(path, &existing) == 0) {
        if (existing->i_mode & FS_DIRECTORY) {
            return 0;
        }
        return -3;
    }

    vfs_path_split(path, dir, name);

    if (path_walk(dir, &parent) != 0) return -1;
    if (!parent->iops || !parent->iops->mkdir) return -1;

    uint32_t cur_uid = task_get_uid();
    uint32_t cur_gid = task_get_gid();

    if (vfs_check_access(parent, cur_uid, cur_gid, ACCESS_WRITE | ACCESS_EXEC) != 0) {
        return POZ_EPERM;
    }

    ret = parent->iops->mkdir(parent, name, mode | FS_DIRECTORY);

    if (ret == 0) {
        struct vfs_inode* new_inode = NULL;
        if (vfs_stat(path, &new_inode) == 0 && new_inode) {
            new_inode->i_uid  = cur_uid;
            new_inode->i_gid  = cur_gid;
            new_inode->i_perm = (uint16_t)(mode & 0x0FFF);
            if (new_inode->sb && new_inode->sb->sops && new_inode->sb->sops->write_inode) {
                new_inode->sb->sops->write_inode(new_inode->sb, new_inode);
            }
        }

        if (parent->sb && parent->sb->sops && parent->sb->sops->sync) {
            parent->sb->sops->sync(parent->sb);
        }

        if (parent->sb && parent->sb->s_disk && parent->sb->s_disk->flush) {
            parent->sb->s_disk->flush(parent->sb->s_disk);
        }
        fs_watch_notify_dir_change(parent->i_ino);
    }

    return ret;
}

int vfs_mkdir_p(const char* path, uint32_t mode) {
    char tmp[256];
    char* p = NULL;
    size_t len;

    if (!path) return -1;

    sprintf(tmp, "%s", path);
    len = strlen(tmp);

    if (len > 0 && tmp[len - 1] == '/') {
        tmp[len - 1] = '\0';
    }

    for (p = tmp + 1; *p; p++) {
        if (*p == '/') {
            *p = '\0';
            if (!vfs_exists(tmp)) {
                if (vfs_mkdir(tmp, mode) != 0) {
                    notif_printf(NOTIF_ERROR, "VFS", "mkdir -p failed to create sub-dir: %s", tmp);
                    return -1;
                }
            }
            *p = '/';
        }
    }

    if (!vfs_exists(tmp)) {
        if (vfs_mkdir(tmp, mode) != 0) {
            notif_printf(NOTIF_ERROR, "VFS", "mkdir -p failed to create endpoint: %s", tmp);
            return -1;
        }
    }

    if (root_mount && root_mount->sb && root_mount->sb->sops && root_mount->sb->sops->sync) {
        root_mount->sb->sops->sync(root_mount->sb);
    }
    if (root_mount && root_mount->sb && root_mount->sb->s_disk && root_mount->sb->s_disk->flush) {
        root_mount->sb->s_disk->flush(root_mount->sb->s_disk);
    }

    return 0;
}

int vfs_rmdir(const char* path) {
    struct vfs_inode* parent;
    struct vfs_inode* target;
    char dir[256];
    char name[256];
    int ret;

    if (!path) return -1;

    if (vfs_stat(path, &target) != 0) {
        return -2;
    }

    if (!(target->i_mode & FS_DIRECTORY)) {
        return -4;
    }

    vfs_path_split(path, dir, name);

    if (path_walk(dir, &parent) != 0) return -1;
    if (!parent->iops || !parent->iops->rmdir) return -1;

    if (vfs_check_access(parent, task_get_uid(), task_get_gid(), ACCESS_WRITE | ACCESS_EXEC) != 0) {
        return POZ_EPERM;
    }

    ret = parent->iops->rmdir(parent, name);

    if (ret == 0) {
        if (parent->sb && parent->sb->sops && parent->sb->sops->sync) {
            parent->sb->sops->sync(parent->sb);
        }
        fs_watch_notify_dir_change(parent->i_ino);
    }

    return ret;
}

int vfs_unlink(const char* path) {
    struct vfs_inode* parent;
    struct vfs_inode* existing;
    char dir[256];
    char name[256];
    int ret;

    if (!path) return -1;

    if (vfs_stat(path, &existing) != 0) {
        return -2;
    }

    if (existing->i_mode & FS_DIRECTORY) {
        return -5;
    }

    vfs_path_split(path, dir, name);

    if (path_walk(dir, &parent) != 0) return -1;
    if (!parent->iops || !parent->iops->unlink) return -1;

    if (vfs_check_access(parent, task_get_uid(), task_get_gid(), ACCESS_WRITE | ACCESS_EXEC) != 0) {
        return POZ_EPERM;
    }

    ret = parent->iops->unlink(parent, name);

    if (ret == 0) {
        if (parent->sb && parent->sb->sops && parent->sb->sops->sync) {
            parent->sb->sops->sync(parent->sb);
        }
        fs_watch_notify_dir_change(parent->i_ino);
        fs_watch_notify_file_change(existing->i_ino);
    }

    return ret;
}

int vfs_exists(const char* path) {
    struct vfs_inode* inode;
    if (vfs_stat(path, &inode) == 0) {
        return 1;
    }
    return 0;
}

int vfs_copy_file(const char* src, const char* dst) {
    struct vfs_file* f_src = NULL;
    struct vfs_file* f_dst = NULL;
    uint8_t buffer[4096];
    uint32_t bytes_read, bytes_written;
    int ret = -1;

    if (!src || !dst) return -1;

    if (vfs_open(src, FS_O_RDONLY, &f_src) != 0) {
        notif_printf(NOTIF_ERROR, "VFS", "Cannot open source file: %s", src);
        goto cleanup;
    }
    if (vfs_open(dst, FS_O_WRONLY | FS_O_CREAT, &f_dst) != 0) {
        notif_printf(NOTIF_ERROR, "VFS", "Cannot create destination file: %s", dst);
        goto cleanup;
    }

    while (1) {
        if (vfs_read(f_src, buffer, sizeof(buffer), &bytes_read) != 0) {
            notif_error("VFS", "Read error occurred during copying");
            break;
        }
        if (bytes_read == 0) break;
        if (vfs_write(f_dst, buffer, bytes_read, &bytes_written) != 0) {
            notif_error("VFS", "Write error occurred during copying");
            break;
        }
        if (bytes_written != bytes_read) {
            notif_error("VFS", "Disk write mismatch (possibly disk full)");
            break;
        }
    }

    ret = 0;

cleanup:
    if (f_src) vfs_close(f_src);
    if (f_dst) vfs_close(f_dst);
    return ret;
}

int vfs_copy_dir(const char* src, const char* dst) {
    struct vfs_file* dir = NULL;
    struct vfs_dirent dirent;
    uint32_t bytes_read;
    char src_path[512];
    char dst_path[512];
    int ret = -1;

    if (!src || !dst) return -1;

    if (vfs_open(src, FS_O_RDONLY | FS_O_DIRECTORY, &dir) != 0) {
        notif_printf(NOTIF_ERROR, "VFS", "Failed to open source directory: %s", src);
        return -1;
    }
    if (vfs_mkdir(dst, 0755) != 0 && !vfs_exists(dst)) {
        notif_printf(NOTIF_ERROR, "VFS", "Failed to create target directory: %s", dst);
        vfs_close(dir);
        return -1;
    }

    while (vfs_readdir(dir, &dirent, &bytes_read) == 0 && bytes_read > 0) {
        if (strcmp(dirent.d_name, ".") == 0 || strcmp(dirent.d_name, "..") == 0) {
            continue;
        }

        sprintf(src_path, "%s/%s", src, dirent.d_name);
        sprintf(dst_path, "%s/%s", dst, dirent.d_name);

        if (dirent.d_type == EXT2_FT_DIR || dirent.d_type == FS_DIRECTORY) {
            if (vfs_copy_dir(src_path, dst_path) != 0) goto cleanup;
        } else {
            if (vfs_copy_file(src_path, dst_path) != 0) goto cleanup;
        }
    }

    ret = 0;

cleanup:
    vfs_close(dir);
    return ret;
}

int vfs_copy_template(const char* src, const char* dst) {
    int ret = vfs_copy_dir(src, dst);
    if (ret != 0) {
        notif_printf(NOTIF_WARNING, "VFS", "Template deploy failed from %s to %s", src, dst);
    }
    return ret;
}

int vfs_write_config(const char* path, const char* key, const char* value) {
    struct vfs_file* file = NULL;
    char line[256];
    uint32_t written;
    int ret = -1;

    if (!path || !key || !value) return -1;

    if (vfs_open(path, FS_O_WRONLY | FS_O_CREAT, &file) != 0) {
        notif_printf(NOTIF_ERROR, "VFS", "Failed to open config for writing: %s", path);
        goto cleanup;
    }

    sprintf(line, "%s=%s\n", key, value);
    if (vfs_write(file, line, strlen(line), &written) != 0) goto cleanup;

    ret = 0;

cleanup:
    if (file) vfs_close(file);
    return ret;
}

char* vfs_read_config(const char* path, const char* key) {
    struct vfs_file* file = NULL;
    char line[512];
    char* result = NULL;
    uint32_t bytes_read;
    uint32_t key_len;

    if (!path || !key) return NULL;

    if (vfs_open(path, FS_O_RDONLY, &file) != 0) {
        return NULL;
    }

    key_len = strlen(key);

    uint32_t file_offset = 0;
    uint32_t file_size = 0;
    vfs_lseek(file, 0, 2);
    file_size = file->f_pos;
    vfs_lseek(file, 0, 0);

    while (file_offset < file_size) {
        memset(line, 0, sizeof(line));

        uint32_t chunk = sizeof(line) - 1;
        if (file_offset + chunk > file_size) chunk = file_size - file_offset;

        if (vfs_read(file, line, chunk, &bytes_read) != 0 || bytes_read == 0) break;
        line[bytes_read] = '\0';

        char* ptr = line;
        while (*ptr) {
            char* nl = strchr(ptr, '\n');

            if (nl) *nl = '\0';

            if (strncmp(ptr, key, key_len) == 0 && ptr[key_len] == '=') {
                const char* value = ptr + key_len + 1;
                uint32_t val_len = strlen(value);
                result = (char*)kmalloc(val_len + 1);
                if (result) {
                    strcpy(result, value);
                }
                vfs_close(file);
                return result;
            }

            if (nl) {
                ptr = nl + 1;
            } else {
                break;
            }
        }

        file_offset += bytes_read;
        vfs_lseek(file, file_offset, 0);
    }

    vfs_close(file);
    return NULL;
}

void vfs_path_split(const char* path, char* dir, char* name) {
    const char* last_slash;
    int len;

    if (!path || !dir || !name) return;

    last_slash = strrchr(path, '/');

    if (!last_slash) {
        dir[0] = '.';
        dir[1] = '\0';
        strcpy(name, path);
        return;
    }

    len = last_slash - path;
    if (len == 0) {
        dir[0] = '/';
        dir[1] = '\0';
    } else {
        strncpy(dir, path, len);
        dir[len] = '\0';
    }

    strcpy(name, last_slash + 1);
}

int vfs_path_walk(const char* path, struct vfs_inode* start, struct vfs_inode** result) {
    struct vfs_inode* current = start;
    char buffer[256];
    char* token;
    char* saveptr = NULL;

    if (!path || !result) return -1;
    if (!start) return -1;

    if (*path == '\0') {
        *result = current;
        return 0;
    }

    if (*path == '/') path++;
    if (*path == '\0') {
        *result = current;
        return 0;
    }

    strncpy(buffer, path, sizeof(buffer) - 1);
    buffer[sizeof(buffer) - 1] = '\0';

    token = strtok_r(buffer, "/", &saveptr);
    while (token) {
        if (!current->iops || !current->iops->lookup) return -1;

        struct vfs_inode* next_inode = NULL;
        if (current->iops->lookup(current, token, &next_inode) != 0) return -1;

        current = next_inode;
        token = strtok_r(NULL, "/", &saveptr);
    }

    *result = current;
    return 0;
}

int vfs_rename(const char* old_path, const char* new_path) {
    struct vfs_inode* old_parent;
    struct vfs_inode* new_parent;
    struct vfs_inode* old_inode;
    struct vfs_inode* new_inode;
    char old_dir[256], old_name[256];
    char new_dir[256], new_name[256];
    int ret = -1;

    if (!old_path || !new_path) return -1;

    if (vfs_stat(old_path, &old_inode) != 0) return -2;

    if (vfs_stat(new_path, &new_inode) == 0) {
        if (new_inode->i_mode & FS_DIRECTORY) return -4;
        if (vfs_unlink(new_path) != 0) return -1;
    }

    vfs_path_split(old_path, old_dir, old_name);
    vfs_path_split(new_path, new_dir, new_name);

    if (vfs_stat(old_dir, &old_parent) != 0) return -1;
    if (vfs_stat(new_dir, &new_parent) != 0) return -1;

    if (!(old_parent->i_mode & FS_DIRECTORY) || !(new_parent->i_mode & FS_DIRECTORY)) return -1;
    if (!old_parent->iops) return -1;

    uint32_t cur_uid = task_get_uid();
    uint32_t cur_gid = task_get_gid();

    if (vfs_check_access(old_parent, cur_uid, cur_gid, ACCESS_WRITE | ACCESS_EXEC) != 0) {
        return POZ_EPERM;
    }
    if (vfs_check_access(new_parent, cur_uid, cur_gid, ACCESS_WRITE | ACCESS_EXEC) != 0) {
        return POZ_EPERM;
    }

    if (old_parent->iops->rename) {
        ret = old_parent->iops->rename(old_parent, old_name, new_parent, new_name);
        if (ret == 0) {
            if (old_parent->sb && old_parent->sb->sops && old_parent->sb->sops->sync) {
                old_parent->sb->sops->sync(old_parent->sb);
            }
            if (new_parent != old_parent && new_parent->sb && new_parent->sb->sops && new_parent->sb->sops->sync) {
                new_parent->sb->sops->sync(new_parent->sb);
            }
            fs_watch_notify_dir_change(old_parent->i_ino);
            if (old_parent != new_parent) fs_watch_notify_dir_change(new_parent->i_ino);
            if (old_inode) fs_watch_notify_file_change(old_inode->i_ino);
            return 0;
        }
    }

    if (old_parent == new_parent) {
        if (old_parent->iops->unlink(old_parent, old_name) != 0) return -1;
        fs_watch_notify_dir_change(old_parent->i_ino);
        if (old_parent->iops->link(old_inode, old_parent, new_name) != 0) {
            old_parent->iops->link(old_inode, old_parent, old_name);
            return -1;
        }
        if (old_parent->sb && old_parent->sb->sops && old_parent->sb->sops->sync) {
            old_parent->sb->sops->sync(old_parent->sb);
        }
        fs_watch_notify_dir_change(old_parent->i_ino);
        return 0;
    }

    if (new_parent->iops->link(old_inode, new_parent, new_name) != 0) return -1;
    fs_watch_notify_dir_change(new_parent->i_ino);
    if (old_parent->iops->unlink(old_parent, old_name) != 0) {
        new_parent->iops->unlink(new_parent, new_name);
        return -1;
    }
    if (old_parent->sb && old_parent->sb->sops && old_parent->sb->sops->sync) {
        old_parent->sb->sops->sync(old_parent->sb);
    }
    fs_watch_notify_dir_change(old_parent->i_ino);
    return 0;
}

struct vfs_inode* vfs_find_inode(uint32_t ino) {
    for (int i = 0; i < open_file_count; i++) {
        if (open_files[i]->f_inode && open_files[i]->f_inode->i_ino == ino) {
            return open_files[i]->f_inode;
        }
    }
    return NULL;
}

int vfs_is_inode_in_use(uint32_t ino, uint32_t exclude_pid) {
    task_t* curr = task_list_head;
    if (!curr) return 0;

    do {
        if (curr->id != exclude_pid) {
            for (int i = 0; i < MAX_PROCESS_FILES; i++) {
                if (curr->file_table[i] &&
                    curr->file_table[i]->f_inode &&
                    curr->file_table[i]->f_inode->i_ino == ino) {
                    return 1;
                }
            }
        }
        curr = curr->next;
    } while (curr != task_list_head);

    return 0;
}

int vfs_get_mount_info(uint32_t index, mount_info_t* out) {
    if (!out) return -1;

    vfs_mount_t* m = mounts;
    uint32_t i = 0;
    while (m) {
        if (i == index) {
            memset(out, 0, sizeof(mount_info_t));
            strncpy(out->mountpoint, m->mountpoint, 127);
            strncpy(out->device, m->device, 31);
            strncpy(out->fstype, m->fstype, 15);
            out->disk_id = m->disk_id;
            out->is_root = (strcmp(m->mountpoint, "/") == 0) ? 1 : 0;
            return 0;
        }
        i++;
        m = m->next;
    }
    return -1;
}

int vfs_get_sb_info(uint32_t index, vfs_sb_info_t* out) {
    if (!out) return -1;

    vfs_mount_t* m = mounts;
    uint32_t i = 0;
    while (m) {
        if (i == index) {
            memset(out, 0, sizeof(vfs_sb_info_t));
            strncpy(out->mountpoint, m->mountpoint, 127);
            strncpy(out->fstype, m->fstype, 15);

            if (m->sb) {
                out->blocksize   = m->sb->s_blocksize;
                out->blocks      = m->sb->s_blocks;
                out->inodes      = m->sb->s_inodes;
                out->free_blocks = m->sb->s_free_blocks;
                out->free_inodes = m->sb->s_free_inodes;
                out->valid = 1;
            }
            return 0;
        }
        i++;
        m = m->next;
    }
    return -1;
}

struct vfs_superblock* vfs_get_root_sb(void) {
    if (root_mount) return root_mount->sb;
    return NULL;
}
