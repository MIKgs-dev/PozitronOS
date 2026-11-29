#pragma once
#include <stdint.h>
#include "fs/vfs.h"
#include "drivers/disk.h"

/*
 * ntfs.c — read-only NTFS driver (phase 1).
 *
 * Scope: mount, MFT bootstrap, attribute iteration (resident + non-resident),
 * data-run decoding, directory index enumeration ($INDEX_ROOT +
 * $INDEX_ALLOCATION), lookup, readdir, file read (resident + non-resident
 * $DATA, including sparse runs). No writing, no journal replay, no compression
 * decoding, no EFS, no ACLs — those are deferred to later phases (see the
 * accompanying report). i_size / f_pos are clamped to 32 bits because the
 * current VFS uses uint32_t; files larger than 4 GiB are truncated in the
 * reported size (the first 4 GiB remain readable).
 */
int ntfs_init(void);
int ntfs_mount(disk_t* disk, vfs_superblock_t** out_sb);
