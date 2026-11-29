#pragma once
#include <stdint.h>
#include "fs/vfs.h"
#include "drivers/disk.h"

#define EXFAT_CLUSTER_FREE   0x00000000U
#define EXFAT_CLUSTER_BAD    0xFFFFFFF7U
#define EXFAT_CLUSTER_EOC    0xFFFFFFF8U

#define EXFAT_ATTR_READ_ONLY 0x01
#define EXFAT_ATTR_HIDDEN    0x02
#define EXFAT_ATTR_SYSTEM    0x04
#define EXFAT_ATTR_DIRECTORY 0x10
#define EXFAT_ATTR_ARCHIVE   0x20

#define EXFAT_ENTRY_EOD      0x00
#define EXFAT_ENTRY_BITMAP   0x81
#define EXFAT_ENTRY_UPCASE   0x82
#define EXFAT_ENTRY_LABEL    0x83
#define EXFAT_ENTRY_FILE     0x85
#define EXFAT_ENTRY_STREAM   0xC0
#define EXFAT_ENTRY_NAME     0xC1

#define EXFAT_STREAM_NO_FAT_CHAIN 0x02

int exfat_init(void);
int exfat_mount(disk_t* disk, vfs_superblock_t** out_sb);
