#pragma once
#include <stdint.h>
#include "fs/vfs.h"
#include "drivers/disk.h"

#define FAT32_CLUSTER_FREE   0x00000000U
#define FAT32_CLUSTER_BAD    0x0FFFFFF7U
#define FAT32_CLUSTER_EOC    0x0FFFFFF8U
#define FAT32_CLUSTER_MASK   0x0FFFFFFFU

#define FAT32_ATTR_READ_ONLY 0x01
#define FAT32_ATTR_HIDDEN    0x02
#define FAT32_ATTR_SYSTEM    0x04
#define FAT32_ATTR_VOLUME_ID 0x08
#define FAT32_ATTR_DIRECTORY 0x10
#define FAT32_ATTR_ARCHIVE   0x20
#define FAT32_ATTR_LFN       0x0F

int fat32_init(void);
int fat32_mount(disk_t* disk, vfs_superblock_t** sb);