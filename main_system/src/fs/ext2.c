#include "fs/ext2.h"
#include "fs/vfs.h"
#include "kernel/memory.h"
#include "drivers/serial.h"
#include "drivers/disk.h"
#include "lib/string.h"
#include <stddef.h>

static vfs_file_operations_t ext2_fops;
static vfs_inode_operations_t ext2_iops;

#define EXT2_PARTITION_TYPE 0x83
#define EXT2_MAX_SYMLINK_DEPTH 8

static int ext2_validate_superblock(struct ext2_private* priv);
static int ext2_write_superblock(struct ext2_private* priv);
static int ext2_write_group_descs(struct ext2_private* priv);
static int ext2_validate_block(struct ext2_private* priv, uint32_t block);
static int ext2_validate_inode_no(struct ext2_private* priv, uint32_t ino);
static int ext2_validate_dir_entry(struct ext2_private* priv,
                                   struct ext2_dir_entry* e,
                                   uint32_t block_offset,
                                   uint32_t block_size);
static void ext2_free_all_blocks(struct ext2_private* priv,
                                 struct ext2_inode* inode);
static int ext2_dir_is_empty(struct ext2_private* priv,
                             struct ext2_inode* dir_inode);

static int ext2_disk_read(disk_t* disk, int part_index, uint64_t lba,
                          uint32_t count, void* buf) {
    int rc = disk_read_partition(disk, part_index, lba, count, buf);
    if (rc != 0) {
        serial_puts("[EXT2] Disk read ERROR: part=");
        serial_puts_num(part_index);
        serial_puts(" lba=");
        serial_puts_num_ulong(lba);
        serial_puts(" count=");
        serial_puts_num(count);
        serial_puts(" rc=");
        serial_puts_num(rc);
        serial_puts("\n");
        return -1;
    }
    return 0;
}

static int ext2_disk_write(disk_t* disk, int part_index, uint64_t lba,
                           uint32_t count, void* buf) {
    int rc = disk_write_partition(disk, part_index, lba, count, buf);
    if (rc != 0) {
        serial_puts("[EXT2] Disk write ERROR: part=");
        serial_puts_num(part_index);
        serial_puts(" lba=");
        serial_puts_num_ulong(lba);
        serial_puts(" count=");
        serial_puts_num(count);
        serial_puts(" rc=");
        serial_puts_num(rc);
        serial_puts("\n");
        return -1;
    }
    return 0;
}

static int ext2_read_block(struct ext2_private* priv, uint32_t block, void* buf) {
    if (priv->block_size == 0) return -1;
    uint32_t sectors = priv->block_size / 512;
    if (sectors == 0) return -1;
    if (ext2_validate_block(priv, block) != 0) return -1;
    uint64_t lba = (uint64_t)block * (uint64_t)sectors;
    return ext2_disk_read(priv->disk, priv->part_index, lba, sectors, buf);
}

static int ext2_write_block(struct ext2_private* priv, uint32_t block, void* buf) {
    if (priv->block_size == 0) return -1;
    uint32_t sectors = priv->block_size / 512;
    if (sectors == 0) return -1;
    if (ext2_validate_block(priv, block) != 0) return -1;
    uint64_t lba = (uint64_t)block * (uint64_t)sectors;
    return ext2_disk_write(priv->disk, priv->part_index, lba, sectors, buf);
}

static int ext2_validate_block(struct ext2_private* priv, uint32_t block) {
    if (block == 0) return -1;
    if (block >= priv->sb.s_blocks_count) {
        serial_puts("[EXT2] Invalid block ");
        serial_puts_num(block);
        serial_puts(" >= ");
        serial_puts_num(priv->sb.s_blocks_count);
        serial_puts("\n");
        return -1;
    }
    return 0;
}

static int ext2_validate_inode_no(struct ext2_private* priv, uint32_t ino) {
    if (ino == 0 || ino > priv->sb.s_inodes_count) return -1;
    return 0;
}

static int ext2_read_bitmap(struct ext2_private* priv, uint32_t group, int inode_bitmap) {
    if (group >= priv->groups_count) return -1;
    uint32_t block = inode_bitmap
        ? priv->groups[group].bg_inode_bitmap
        : priv->groups[group].bg_block_bitmap;
    return ext2_read_block(priv, block, priv->bitmap_buf);
}

static int ext2_write_bitmap(struct ext2_private* priv, uint32_t group, int inode_bitmap) {
    if (group >= priv->groups_count) return -1;
    uint32_t block = inode_bitmap
        ? priv->groups[group].bg_inode_bitmap
        : priv->groups[group].bg_block_bitmap;
    return ext2_write_block(priv, block, priv->bitmap_buf);
}

static int ext2_test_bit(uint8_t* bitmap, uint32_t bit) {
    return (bitmap[bit / 8] >> (bit % 8)) & 1;
}

static void ext2_set_bit(uint8_t* bitmap, uint32_t bit, int value) {
    if (value) {
        bitmap[bit / 8] |= (1 << (bit % 8));
    } else {
        bitmap[bit / 8] &= ~(1 << (bit % 8));
    }
}

static int ext2_write_inode(struct ext2_private* priv, uint32_t ino,
                            struct ext2_inode* inode) {
    if (ext2_validate_inode_no(priv, ino) != 0) return -1;
    uint32_t group = (ino - 1) / priv->inodes_per_group;
    uint32_t index = (ino - 1) % priv->inodes_per_group;
    if (group >= priv->groups_count) return -1;

    uint32_t table_block = priv->groups[group].bg_inode_table;
    uint32_t table_blocks = (priv->inodes_per_group * priv->inode_size
                             + priv->block_size - 1) / priv->block_size;
    uint32_t offset = index * priv->inode_size;
    uint32_t file_block = offset / priv->block_size;
    if (file_block >= table_blocks) return -1;

    uint32_t blk = table_block + file_block;
    if (ext2_read_block(priv, blk, priv->inode_buf) != 0) {
        serial_puts("[EXT2] write_inode: read block failed for ino ");
        serial_puts_num(ino);
        serial_puts("\n");
        return -1;
    }

    uint32_t in_block = offset % priv->block_size;
    if (in_block + sizeof(struct ext2_inode) > priv->block_size) {
        return -1;
    }

    memset(priv->inode_buf + in_block, 0, priv->inode_size);
    memcpy(priv->inode_buf + in_block, inode, sizeof(struct ext2_inode));

    if (ext2_write_block(priv, blk, priv->inode_buf) != 0) {
        serial_puts("[EXT2] write_inode: write block failed for ino ");
        serial_puts_num(ino);
        serial_puts("\n");
        return -1;
    }
    return 0;
}

int ext2_read_inode(struct ext2_private* priv, uint32_t ino,
                    struct ext2_inode* inode) {
    if (!priv || !inode) return -1;
    if (ext2_validate_inode_no(priv, ino) != 0) return -1;
    uint32_t group = (ino - 1) / priv->inodes_per_group;
    uint32_t index = (ino - 1) % priv->inodes_per_group;
    if (group >= priv->groups_count) return -1;

    uint32_t table_block = priv->groups[group].bg_inode_table;
    uint32_t table_blocks = (priv->inodes_per_group * priv->inode_size
                             + priv->block_size - 1) / priv->block_size;
    uint32_t offset = index * priv->inode_size;
    uint32_t file_block = offset / priv->block_size;
    if (file_block >= table_blocks) return -1;

    uint32_t blk = table_block + file_block;
    if (ext2_read_block(priv, blk, priv->inode_buf) != 0) {
        serial_puts("[EXT2] read_inode: read block failed for ino ");
        serial_puts_num(ino);
        serial_puts("\n");
        return -1;
    }

    uint32_t in_block = offset % priv->block_size;
    if (in_block + sizeof(struct ext2_inode) > priv->block_size) {
        return -1;
    }

    memcpy(inode, priv->inode_buf + in_block, sizeof(struct ext2_inode));
    return 0;
}

static uint32_t ext2_alloc_inode(struct ext2_private* priv, uint32_t group) {
    if (group >= priv->groups_count) return 0;
    if (ext2_read_bitmap(priv, group, 1) != 0) return 0;

    uint32_t start = 0;
    if (group == 0) {
        start = priv->sb.s_first_ino > 1 ? priv->sb.s_first_ino - 1 : 0;
    }

    for (uint32_t i = start; i < priv->inodes_per_group; i++) {
        uint32_t ino = group * priv->inodes_per_group + i + 1;
        if (ino > priv->sb.s_inodes_count) break;
        if (!ext2_test_bit(priv->bitmap_buf, i)) {
            ext2_set_bit(priv->bitmap_buf, i, 1);
            if (ext2_write_bitmap(priv, group, 1) != 0) return 0;

            struct ext2_inode zero_inode;
            memset(&zero_inode, 0, sizeof(zero_inode));
            if (ext2_write_inode(priv, ino, &zero_inode) != 0) {
                ext2_set_bit(priv->bitmap_buf, i, 0);
                ext2_write_bitmap(priv, group, 1);
                return 0;
            }

            if (priv->groups[group].bg_free_inodes_count > 0) {
                priv->groups[group].bg_free_inodes_count--;
            }
            if (priv->sb.s_free_inodes_count > 0) {
                priv->sb.s_free_inodes_count--;
            }
            return ino;
        }
    }
    return 0;
}

static void ext2_free_inode(struct ext2_private* priv, uint32_t inode) {
    if (ext2_validate_inode_no(priv, inode) != 0) return;
    uint32_t group = (inode - 1) / priv->inodes_per_group;
    uint32_t index = (inode - 1) % priv->inodes_per_group;
    if (group >= priv->groups_count) return;
    if (ext2_read_bitmap(priv, group, 1) != 0) return;

    if (ext2_test_bit(priv->bitmap_buf, index)) {
        ext2_set_bit(priv->bitmap_buf, index, 0);
        ext2_write_bitmap(priv, group, 1);
        priv->groups[group].bg_free_inodes_count++;
        priv->sb.s_free_inodes_count++;
    }

    struct ext2_inode zero_inode;
    memset(&zero_inode, 0, sizeof(zero_inode));
    ext2_write_inode(priv, inode, &zero_inode);
}

static uint32_t ext2_alloc_block(struct ext2_private* priv, uint32_t group) {
    if (group >= priv->groups_count) return 0;
    if (ext2_read_bitmap(priv, group, 0) != 0) return 0;

    for (uint32_t i = 0; i < priv->blocks_per_group; i++) {
        uint32_t block = group * priv->blocks_per_group
                         + i + priv->sb.s_first_data_block;
        if (block >= priv->sb.s_blocks_count) break;
        if (!ext2_test_bit(priv->bitmap_buf, i)) {
            ext2_set_bit(priv->bitmap_buf, i, 1);
            if (ext2_write_bitmap(priv, group, 0) != 0) return 0;
            if (priv->groups[group].bg_free_blocks_count > 0) {
                priv->groups[group].bg_free_blocks_count--;
            }
            if (priv->sb.s_free_blocks_count > 0) {
                priv->sb.s_free_blocks_count--;
            }
            return block;
        }
    }
    return 0;
}

static void ext2_free_block(struct ext2_private* priv, uint32_t block) {
    if (ext2_validate_block(priv, block) != 0) return;
    if (block < priv->sb.s_first_data_block) return;
    uint32_t group = (block - priv->sb.s_first_data_block)
                     / priv->blocks_per_group;
    uint32_t index = (block - priv->sb.s_first_data_block)
                     % priv->blocks_per_group;
    if (group >= priv->groups_count) return;
    if (ext2_read_bitmap(priv, group, 0) != 0) return;

    if (ext2_test_bit(priv->bitmap_buf, index)) {
        ext2_set_bit(priv->bitmap_buf, index, 0);
        ext2_write_bitmap(priv, group, 0);
        priv->groups[group].bg_free_blocks_count++;
        priv->sb.s_free_blocks_count++;
    }
}

static uint32_t ext2_count_indirect_blocks(struct ext2_private* priv,
                                           uint32_t block, int level) {
    if (block == 0) return 0;
    uint32_t total = 1;
    if (level <= 0) return total;

    uint32_t per = priv->block_size / 4;
    uint32_t* buf = (uint32_t*)priv->indirect_buf;
    if (ext2_read_block(priv, block, buf) != 0) return total;
    for (uint32_t i = 0; i < per; i++) {
        total += ext2_count_indirect_blocks(priv, buf[i], level - 1);
    }
    return total;
}

static void ext2_free_all_blocks(struct ext2_private* priv,
                                 struct ext2_inode* inode) {
    uint32_t per = priv->block_size / 4;

    for (int i = 0; i < EXT2_NDIR_BLOCKS; i++) {
        if (inode->i_block[i]) {
            ext2_free_block(priv, inode->i_block[i]);
            inode->i_block[i] = 0;
        }
    }

    if (inode->i_block[EXT2_IND_BLOCK]) {
        uint32_t* buf = (uint32_t*)priv->indirect_buf;
        if (ext2_read_block(priv, inode->i_block[EXT2_IND_BLOCK], buf) == 0) {
            for (uint32_t i = 0; i < per; i++) {
                if (buf[i]) ext2_free_block(priv, buf[i]);
            }
        }
        ext2_free_block(priv, inode->i_block[EXT2_IND_BLOCK]);
        inode->i_block[EXT2_IND_BLOCK] = 0;
    }

    if (inode->i_block[EXT2_DIND_BLOCK]) {
        uint32_t* l1 = (uint32_t*)priv->indirect_buf;
        if (ext2_read_block(priv, inode->i_block[EXT2_DIND_BLOCK], l1) == 0) {
            for (uint32_t i = 0; i < per; i++) {
                if (l1[i] == 0) continue;
                uint32_t* l2 = (uint32_t*)priv->indirect_buf2;
                if (ext2_read_block(priv, l1[i], l2) == 0) {
                    for (uint32_t j = 0; j < per; j++) {
                        if (l2[j]) ext2_free_block(priv, l2[j]);
                    }
                }
                ext2_free_block(priv, l1[i]);
            }
        }
        ext2_free_block(priv, inode->i_block[EXT2_DIND_BLOCK]);
        inode->i_block[EXT2_DIND_BLOCK] = 0;
    }

    if (inode->i_block[EXT2_TIND_BLOCK]) {
        uint32_t* l1 = (uint32_t*)priv->indirect_buf;
        if (ext2_read_block(priv, inode->i_block[EXT2_TIND_BLOCK], l1) == 0) {
            for (uint32_t i = 0; i < per; i++) {
                if (l1[i] == 0) continue;
                uint32_t* l2 = (uint32_t*)priv->indirect_buf2;
                if (ext2_read_block(priv, l1[i], l2) == 0) {
                    for (uint32_t j = 0; j < per; j++) {
                        if (l2[j] == 0) continue;
                        uint32_t* l3 = (uint32_t*)priv->indirect_buf3;
                        if (ext2_read_block(priv, l2[j], l3) == 0) {
                            for (uint32_t k = 0; k < per; k++) {
                                if (l3[k]) ext2_free_block(priv, l3[k]);
                            }
                        }
                        ext2_free_block(priv, l2[j]);
                    }
                }
                ext2_free_block(priv, l1[i]);
            }
        }
        ext2_free_block(priv, inode->i_block[EXT2_TIND_BLOCK]);
        inode->i_block[EXT2_TIND_BLOCK] = 0;
    }

    inode->i_blocks = 0;
    inode->i_size = 0;
}

static int ext2_read_block_from_inode(struct ext2_private* priv,
                                      struct ext2_inode* inode,
                                      uint32_t block_num, uint32_t* block) {
    *block = 0;
    uint32_t per = priv->block_size / 4;

    if (block_num < EXT2_NDIR_BLOCKS) {
        *block = inode->i_block[block_num];
        return 0;
    }
    block_num -= EXT2_NDIR_BLOCKS;

    if (block_num < per) {
        if (inode->i_block[EXT2_IND_BLOCK] == 0) return 0;
        uint32_t* buf = (uint32_t*)priv->indirect_buf;
        if (ext2_read_block(priv, inode->i_block[EXT2_IND_BLOCK], buf) != 0) return -1;
        *block = buf[block_num];
        return 0;
    }
    block_num -= per;

    if (block_num < per * per) {
        if (inode->i_block[EXT2_DIND_BLOCK] == 0) return 0;
        uint32_t* l1 = (uint32_t*)priv->indirect_buf;
        if (ext2_read_block(priv, inode->i_block[EXT2_DIND_BLOCK], l1) != 0) return -1;
        uint32_t i = block_num / per;
        if (l1[i] == 0) return 0;
        uint32_t* l2 = (uint32_t*)priv->indirect_buf2;
        if (ext2_read_block(priv, l1[i], l2) != 0) return -1;
        *block = l2[block_num % per];
        return 0;
    }
    block_num -= per * per;

    if (block_num < per * per * per) {
        if (inode->i_block[EXT2_TIND_BLOCK] == 0) return 0;
        uint32_t* l1 = (uint32_t*)priv->indirect_buf;
        if (ext2_read_block(priv, inode->i_block[EXT2_TIND_BLOCK], l1) != 0) return -1;
        uint32_t i = block_num / (per * per);
        if (l1[i] == 0) return 0;
        uint32_t* l2 = (uint32_t*)priv->indirect_buf2;
        if (ext2_read_block(priv, l1[i], l2) != 0) return -1;
        uint32_t j = (block_num % (per * per)) / per;
        if (l2[j] == 0) return 0;
        uint32_t* l3 = (uint32_t*)priv->indirect_buf3;
        if (ext2_read_block(priv, l2[j], l3) != 0) return -1;
        *block = l3[block_num % per];
        return 0;
    }
    return -1;
}

static int ext2_write_block_to_inode(struct ext2_private* priv,
                                     struct ext2_inode* inode,
                                     uint32_t block_num, uint32_t block) {
    uint32_t per = priv->block_size / 4;

    if (block_num < EXT2_NDIR_BLOCKS) {
        inode->i_block[block_num] = block;
        return 0;
    }
    block_num -= EXT2_NDIR_BLOCKS;

    if (block_num < per) {
        if (inode->i_block[EXT2_IND_BLOCK] == 0) {
            uint32_t nb = ext2_alloc_block(priv, 0);
            if (nb == 0) return -1;
            uint32_t* z = (uint32_t*)priv->indirect_buf;
            memset(z, 0, priv->block_size);
            if (ext2_write_block(priv, nb, z) != 0) {
                ext2_free_block(priv, nb);
                return -1;
            }
            inode->i_block[EXT2_IND_BLOCK] = nb;
            inode->i_blocks += priv->block_size / 512;
        }
        uint32_t* buf = (uint32_t*)priv->indirect_buf;
        if (ext2_read_block(priv, inode->i_block[EXT2_IND_BLOCK], buf) != 0) return -1;
        buf[block_num] = block;
        return ext2_write_block(priv, inode->i_block[EXT2_IND_BLOCK], buf);
    }
    block_num -= per;

    if (block_num < per * per) {
        if (inode->i_block[EXT2_DIND_BLOCK] == 0) {
            uint32_t nb = ext2_alloc_block(priv, 0);
            if (nb == 0) return -1;
            uint32_t* z = (uint32_t*)priv->indirect_buf;
            memset(z, 0, priv->block_size);
            if (ext2_write_block(priv, nb, z) != 0) {
                ext2_free_block(priv, nb);
                return -1;
            }
            inode->i_block[EXT2_DIND_BLOCK] = nb;
            inode->i_blocks += priv->block_size / 512;
        }
        uint32_t* l1 = (uint32_t*)priv->indirect_buf;
        if (ext2_read_block(priv, inode->i_block[EXT2_DIND_BLOCK], l1) != 0) return -1;
        uint32_t i = block_num / per;
        if (l1[i] == 0) {
            uint32_t nb = ext2_alloc_block(priv, 0);
            if (nb == 0) return -1;
            uint32_t* z = (uint32_t*)priv->indirect_buf2;
            memset(z, 0, priv->block_size);
            if (ext2_write_block(priv, nb, z) != 0) {
                ext2_free_block(priv, nb);
                return -1;
            }
            l1[i] = nb;
            inode->i_blocks += priv->block_size / 512;
            if (ext2_write_block(priv, inode->i_block[EXT2_DIND_BLOCK], l1) != 0) return -1;
        }
        uint32_t* l2 = (uint32_t*)priv->indirect_buf2;
        if (ext2_read_block(priv, l1[i], l2) != 0) return -1;
        l2[block_num % per] = block;
        return ext2_write_block(priv, l1[i], l2);
    }
    block_num -= per * per;

    if (block_num < per * per * per) {
        if (inode->i_block[EXT2_TIND_BLOCK] == 0) {
            uint32_t nb = ext2_alloc_block(priv, 0);
            if (nb == 0) return -1;
            uint32_t* z = (uint32_t*)priv->indirect_buf;
            memset(z, 0, priv->block_size);
            if (ext2_write_block(priv, nb, z) != 0) {
                ext2_free_block(priv, nb);
                return -1;
            }
            inode->i_block[EXT2_TIND_BLOCK] = nb;
            inode->i_blocks += priv->block_size / 512;
        }
        uint32_t* l1 = (uint32_t*)priv->indirect_buf;
        if (ext2_read_block(priv, inode->i_block[EXT2_TIND_BLOCK], l1) != 0) return -1;
        uint32_t i = block_num / (per * per);
        if (l1[i] == 0) {
            uint32_t nb = ext2_alloc_block(priv, 0);
            if (nb == 0) return -1;
            uint32_t* z = (uint32_t*)priv->indirect_buf2;
            memset(z, 0, priv->block_size);
            if (ext2_write_block(priv, nb, z) != 0) {
                ext2_free_block(priv, nb);
                return -1;
            }
            l1[i] = nb;
            inode->i_blocks += priv->block_size / 512;
            if (ext2_write_block(priv, inode->i_block[EXT2_TIND_BLOCK], l1) != 0) return -1;
        }
        uint32_t* l2 = (uint32_t*)priv->indirect_buf2;
        if (ext2_read_block(priv, l1[i], l2) != 0) return -1;
        uint32_t j = (block_num % (per * per)) / per;
        if (l2[j] == 0) {
            uint32_t nb = ext2_alloc_block(priv, 0);
            if (nb == 0) return -1;
            uint32_t* z = (uint32_t*)priv->indirect_buf3;
            memset(z, 0, priv->block_size);
            if (ext2_write_block(priv, nb, z) != 0) {
                ext2_free_block(priv, nb);
                return -1;
            }
            l2[j] = nb;
            inode->i_blocks += priv->block_size / 512;
            if (ext2_write_block(priv, l1[i], l2) != 0) return -1;
        }
        uint32_t* l3 = (uint32_t*)priv->indirect_buf3;
        if (ext2_read_block(priv, l2[j], l3) != 0) return -1;
        l3[block_num % per] = block;
        return ext2_write_block(priv, l2[j], l3);
    }
    return -1;
}

static void ext2_recalc_i_blocks(struct ext2_private* priv,
                                 struct ext2_inode* inode) {
    uint32_t total = 0;
    uint32_t per = priv->block_size / 4;

    for (int i = 0; i < EXT2_NDIR_BLOCKS; i++) {
        if (inode->i_block[i]) total++;
    }

    if (inode->i_block[EXT2_IND_BLOCK]) {
        total++;
        uint32_t* buf = (uint32_t*)priv->indirect_buf;
        if (ext2_read_block(priv, inode->i_block[EXT2_IND_BLOCK], buf) == 0) {
            for (uint32_t i = 0; i < per; i++) {
                if (buf[i]) total++;
            }
        }
    }

    if (inode->i_block[EXT2_DIND_BLOCK]) {
        total++;
        uint32_t* l1 = (uint32_t*)priv->indirect_buf;
        if (ext2_read_block(priv, inode->i_block[EXT2_DIND_BLOCK], l1) == 0) {
            for (uint32_t i = 0; i < per; i++) {
                if (l1[i] == 0) continue;
                total++;
                uint32_t* l2 = (uint32_t*)priv->indirect_buf2;
                if (ext2_read_block(priv, l1[i], l2) == 0) {
                    for (uint32_t j = 0; j < per; j++) {
                        if (l2[j]) total++;
                    }
                }
            }
        }
    }

    if (inode->i_block[EXT2_TIND_BLOCK]) {
        total++;
        uint32_t* l1 = (uint32_t*)priv->indirect_buf;
        if (ext2_read_block(priv, inode->i_block[EXT2_TIND_BLOCK], l1) == 0) {
            for (uint32_t i = 0; i < per; i++) {
                if (l1[i] == 0) continue;
                total++;
                uint32_t* l2 = (uint32_t*)priv->indirect_buf2;
                if (ext2_read_block(priv, l1[i], l2) == 0) {
                    for (uint32_t j = 0; j < per; j++) {
                        if (l2[j] == 0) continue;
                        total++;
                        uint32_t* l3 = (uint32_t*)priv->indirect_buf3;
                        if (ext2_read_block(priv, l2[j], l3) == 0) {
                            for (uint32_t k = 0; k < per; k++) {
                                if (l3[k]) total++;
                            }
                        }
                    }
                }
            }
        }
    }

    inode->i_blocks = total * (priv->block_size / 512);
}

static int ext2_read_data(struct ext2_private* priv, struct ext2_inode* inode,
                          uint32_t offset, void* buf, uint32_t size,
                          uint32_t* bytes_read) {
    *bytes_read = 0;
    if (offset >= inode->i_size) return 0;
    if (offset + size > inode->i_size) size = inode->i_size - offset;

    uint32_t block_num = offset / priv->block_size;
    uint32_t block_offset = offset % priv->block_size;
    uint32_t read = 0;

    while (read < size) {
        uint32_t block = 0;
        if (ext2_read_block_from_inode(priv, inode, block_num, &block) != 0) {
            *bytes_read = read;
            return -1;
        }
        uint32_t to_read = priv->block_size - block_offset;
        if (to_read > size - read) to_read = size - read;

        if (block == 0) {
            memset((uint8_t*)buf + read, 0, to_read);
        } else {
            if (ext2_read_block(priv, block, priv->block_buf) != 0) {
                *bytes_read = read;
                return -1;
            }
            memcpy((uint8_t*)buf + read, priv->block_buf + block_offset, to_read);
        }

        read += to_read;
        block_num++;
        block_offset = 0;
    }

    *bytes_read = read;
    return 0;
}

static int ext2_write_data(struct ext2_private* priv, struct ext2_inode* inode,
                           uint32_t offset, const void* buf, uint32_t size,
                           uint32_t* bytes_written) {
    *bytes_written = 0;
    uint32_t block_num = offset / priv->block_size;
    uint32_t block_offset = offset % priv->block_size;
    uint32_t written = 0;

    while (written < size) {
        uint32_t block = 0;
        if (ext2_read_block_from_inode(priv, inode, block_num, &block) != 0) {
            block = 0;
        }

        int new_block = (block == 0);
        if (new_block) {
            block = ext2_alloc_block(priv, 0);
            if (block == 0) {
                *bytes_written = written;
                return -1;
            }
            if (ext2_write_block_to_inode(priv, inode, block_num, block) != 0) {
                ext2_free_block(priv, block);
                *bytes_written = written;
                return -1;
            }
            inode->i_blocks += priv->block_size / 512;
        }

        uint32_t to_write = priv->block_size - block_offset;
        if (to_write > size - written) to_write = size - written;

        if (new_block && block_offset == 0 && to_write == priv->block_size) {
            memset(priv->block_buf, 0, priv->block_size);
        } else {
            if (ext2_read_block(priv, block, priv->block_buf) != 0) {
                *bytes_written = written;
                return -1;
            }
        }

        memcpy(priv->block_buf + block_offset, (const uint8_t*)buf + written, to_write);
        if (ext2_write_block(priv, block, priv->block_buf) != 0) {
            *bytes_written = written;
            return -1;
        }

        written += to_write;
        block_num++;
        block_offset = 0;

        if (offset + written > inode->i_size) {
            inode->i_size = offset + written;
        }
    }

    ext2_recalc_i_blocks(priv, inode);
    *bytes_written = written;
    return 0;
}

static int ext2_sync(struct vfs_superblock* sb) {
    struct ext2_private* priv = (struct ext2_private*)sb->private_data;
    if (!priv) return -1;
    if (ext2_write_superblock(priv) != 0) return -1;
    if (ext2_write_group_descs(priv) != 0) return -1;
    if (priv->disk && priv->disk->flush) return priv->disk->flush(priv->disk);
    return 0;
}

static int ext2_validate_dir_entry(struct ext2_private* priv,
                                   struct ext2_dir_entry* e,
                                   uint32_t block_offset,
                                   uint32_t block_size) {
    (void)priv;
    if (!e) return -1;
    if (e->rec_len < EXT2_DIR_ENTRY_HEADER_SIZE) return -1;
    if (e->rec_len & 3) return -1;
    if (e->rec_len > block_size - block_offset) return -1;
    if (e->name_len > e->rec_len - EXT2_DIR_ENTRY_HEADER_SIZE) return -1;
    if (e->name_len > 255) return -1;
    if (e->inode != 0 && e->inode > priv->sb.s_inodes_count) return -1;
    return 0;
}

static int ext2_dir_is_empty(struct ext2_private* priv,
                             struct ext2_inode* dir_inode) {
    uint32_t per = priv->block_size;
    uint32_t offset = 0;
    uint8_t* buf = priv->dir_buf;
    if (!buf) return -1;

    while (offset < dir_inode->i_size) {
        uint32_t block_num = offset / per;
        uint32_t block = 0;
        if (ext2_read_block_from_inode(priv, dir_inode, block_num, &block) != 0) {
            return -1;
        }
        if (block == 0) {
            offset = (block_num + 1) * per;
            continue;
        }
        if (ext2_read_block(priv, block, buf) != 0) return -1;

        uint32_t eo = 0;
        while (eo < per) {
            struct ext2_dir_entry* e = (struct ext2_dir_entry*)(buf + eo);
            if (ext2_validate_dir_entry(priv, e, eo, per) != 0) break;
            if (e->inode != 0) {
                if (!(e->name_len == 1 && e->name[0] == '.') &&
                    !(e->name_len == 2 && e->name[0] == '.' && e->name[1] == '.')) {
                    return 0;
                }
            }
            eo += e->rec_len;
        }
        offset = (block_num + 1) * per;
    }
    return 1;
}

static int ext2_lookup(vfs_inode_t* dir, const char* name, vfs_inode_t** result) {
    if (!dir || !name || !result) return -1;
    struct ext2_private* priv = (struct ext2_private*)dir->private_data;
    if (!priv) return -1;

    uint32_t name_len = strlen(name);
    if (name_len == 0 || name_len > 255) return -1;

    struct ext2_inode dir_inode;
    if (ext2_read_inode(priv, dir->i_ino, &dir_inode) != 0) return -1;

    uint8_t* buf = priv->dir_buf;
    if (!buf) return -1;
    uint32_t per = priv->block_size;

    uint32_t offset = 0;
    while (offset < dir_inode.i_size) {
        uint32_t block_num = offset / per;
        uint32_t block = 0;
        if (ext2_read_block_from_inode(priv, &dir_inode, block_num, &block) != 0) {
            return -1;
        }
        if (block == 0) {
            offset = (block_num + 1) * per;
            continue;
        }
        if (ext2_read_block(priv, block, buf) != 0) return -1;

        uint32_t eo = 0;
        while (eo < per) {
            struct ext2_dir_entry* e = (struct ext2_dir_entry*)(buf + eo);
            if (ext2_validate_dir_entry(priv, e, eo, per) != 0) break;
            if (e->inode != 0 && e->name_len == name_len &&
                strncmp(e->name, name, name_len) == 0) {

                struct ext2_inode file_inode;
                if (ext2_read_inode(priv, e->inode, &file_inode) != 0) return -1;

                vfs_inode_t* out = kmalloc(sizeof(vfs_inode_t));
                if (!out) return -1;
                memset(out, 0, sizeof(vfs_inode_t));

                out->i_ino = e->inode;

                uint32_t vfs_mode = 0;
                switch (file_inode.i_mode & EXT2_S_IFMT) {
                    case EXT2_S_IFREG:  vfs_mode |= FS_FILE; break;
                    case EXT2_S_IFDIR:  vfs_mode |= FS_DIRECTORY; break;
                    case EXT2_S_IFLNK:  vfs_mode |= FS_SYMLINK; break;
                    case EXT2_S_IFCHR:  vfs_mode |= FS_CHARDEV; break;
                    case EXT2_S_IFBLK:  vfs_mode |= FS_BLOCKDEV; break;
                    case EXT2_S_IFIFO:  vfs_mode |= FS_PIPE; break;
                    case EXT2_S_IFSOCK: vfs_mode |= FS_SOCKET; break;
                    default:            vfs_mode |= FS_FILE; break;
                }
                if (file_inode.i_mode & EXT2_S_IRUSR) vfs_mode |= FS_IRUSR;
                if (file_inode.i_mode & EXT2_S_IWUSR) vfs_mode |= FS_IWUSR;
                if (file_inode.i_mode & EXT2_S_IXUSR) vfs_mode |= FS_IXUSR;
                if (file_inode.i_mode & EXT2_S_IRGRP) vfs_mode |= FS_IRGRP;
                if (file_inode.i_mode & EXT2_S_IWGRP) vfs_mode |= FS_IWGRP;
                if (file_inode.i_mode & EXT2_S_IXGRP) vfs_mode |= FS_IXGRP;
                if (file_inode.i_mode & EXT2_S_IROTH) vfs_mode |= FS_IROTH;
                if (file_inode.i_mode & EXT2_S_IWOTH) vfs_mode |= FS_IWOTH;
                if (file_inode.i_mode & EXT2_S_IXOTH) vfs_mode |= FS_IXOTH;
                if (file_inode.i_mode & EXT2_S_ISUID) vfs_mode |= FS_ISUID;
                if (file_inode.i_mode & EXT2_S_ISGID) vfs_mode |= FS_ISGID;
                if (file_inode.i_mode & EXT2_S_ISVTX) vfs_mode |= FS_ISVTX;

                out->i_mode = vfs_mode;
                out->i_uid  = file_inode.i_uid;
                out->i_gid  = file_inode.i_gid;
                out->i_perm = (uint16_t)(file_inode.i_mode & 0x0FFF);
                out->i_size = file_inode.i_size;
                out->i_blocks = file_inode.i_blocks;
                out->i_nlink = file_inode.i_links_count;
                out->i_atime = file_inode.i_atime;
                out->i_mtime = file_inode.i_mtime;
                out->i_ctime = file_inode.i_ctime;
                out->private_data = priv;
                out->sb = dir->sb;
                out->fops = &ext2_fops;
                out->iops = &ext2_iops;

                *result = out;
                return 0;
            }
            eo += e->rec_len;
        }
        offset = (block_num + 1) * per;
    }
    return -1;
}

static int ext2_read(vfs_file_t* file, void* buf, uint32_t size, uint32_t* bytes_read) {
    if (!file || !buf || !bytes_read) return -1;
    struct ext2_private* priv = (struct ext2_private*)file->f_inode->private_data;
    if (!priv) return -1;

    struct ext2_inode inode;
    if (ext2_read_inode(priv, file->f_inode->i_ino, &inode) != 0) return -1;

    int ret = ext2_read_data(priv, &inode, file->f_pos, buf, size, bytes_read);
    if (ret == 0) file->f_pos += *bytes_read;
    return ret;
}

static int ext2_write(vfs_file_t* file, const void* buf, uint32_t size,
                      uint32_t* bytes_written) {
    if (!file || !buf || !bytes_written) return -1;
    struct ext2_private* priv = (struct ext2_private*)file->f_inode->private_data;
    if (!priv) return -1;

    struct ext2_inode inode;
    if (ext2_read_inode(priv, file->f_inode->i_ino, &inode) != 0) return -1;

    uint32_t write_pos = (file->f_flags & FS_O_APPEND) ? inode.i_size : file->f_pos;
    int ret = ext2_write_data(priv, &inode, write_pos, buf, size, bytes_written);
    if (*bytes_written > 0) {
        if (ext2_write_inode(priv, file->f_inode->i_ino, &inode) != 0) {
            return -1;
        }
        file->f_inode->i_size = inode.i_size;
        file->f_inode->i_blocks = inode.i_blocks;
    }
    if (ret == 0) file->f_pos += *bytes_written;
    return ret;
}

static int ext2_lseek(vfs_file_t* file, uint32_t offset, int whence) {
    if (!file) return -1;
    struct ext2_private* priv = (struct ext2_private*)file->f_inode->private_data;
    if (!priv) return -1;

    struct ext2_inode inode;
    if (ext2_read_inode(priv, file->f_inode->i_ino, &inode) != 0) return -1;

    int64_t new_pos;
    switch (whence) {
        case 0: new_pos = (int64_t)offset; break;
        case 1: new_pos = (int64_t)file->f_pos + (int64_t)(int32_t)offset; break;
        case 2: new_pos = (int64_t)inode.i_size + (int64_t)(int32_t)offset; break;
        default: return -1;
    }
    if (new_pos < 0) return -1;
    if ((uint64_t)new_pos > 0xFFFFFFFFULL) return -1;

    file->f_pos = (uint32_t)new_pos;
    return (int)file->f_pos;
}

static int ext2_readdir(vfs_file_t* file, void* dirent, uint32_t* bytes_read) {
    if (!file || !dirent || !bytes_read) return -1;
    struct vfs_dirent* dent = (struct vfs_dirent*)dirent;
    struct ext2_private* priv = (struct ext2_private*)file->f_inode->private_data;
    if (!priv) return -1;

    struct ext2_inode inode;
    if (ext2_read_inode(priv, file->f_inode->i_ino, &inode) != 0) return -1;

    file->f_inode->i_size = inode.i_size;
    file->f_inode->i_blocks = inode.i_blocks;
    file->f_inode->i_mtime = inode.i_mtime;

    uint8_t* buf = priv->dir_buf;
    if (!buf) return -1;
    uint32_t per = priv->block_size;

    uint32_t offset = file->f_pos;
    while (offset < inode.i_size) {
        uint32_t block_num = offset / per;
        uint32_t block_offset = offset % per;
        uint32_t block = 0;
        if (ext2_read_block_from_inode(priv, &inode, block_num, &block) != 0) {
            return -1;
        }
        if (block == 0) {
            offset = (block_num + 1) * per;
            continue;
        }
        if (ext2_read_block(priv, block, buf) != 0) return -1;

        uint32_t eo = block_offset;
        while (eo < per) {
            struct ext2_dir_entry* e = (struct ext2_dir_entry*)(buf + eo);
            if (ext2_validate_dir_entry(priv, e, eo, per) != 0) break;

            uint32_t next_abs = block_num * per + eo + e->rec_len;
            if (e->inode != 0) {
                dent->d_ino = e->inode;
                dent->d_type = e->file_type;
                dent->d_namelen = e->name_len;
                memcpy(dent->d_name, e->name, e->name_len);
                dent->d_name[e->name_len] = '\0';
                file->f_pos = next_abs;
                *bytes_read = sizeof(struct vfs_dirent);
                return 0;
            }
            eo += e->rec_len;
        }
        offset = (block_num + 1) * per;
    }

    *bytes_read = 0;
    return 0;
}

static int ext2_close(vfs_file_t* file) {
    if (!file) return -1;
    struct ext2_private* priv = (struct ext2_private*)file->f_inode->private_data;
    if (!priv) return -1;

    struct ext2_inode inode;
    if (ext2_read_inode(priv, file->f_inode->i_ino, &inode) == 0) {
        inode.i_size = file->f_inode->i_size;
        ext2_write_inode(priv, file->f_inode->i_ino, &inode);
    }
    return 0;
}

static uint32_t ext2_vfs_mode_to_ext2(uint32_t vfs_mode, uint16_t type_mask) {
    uint32_t m = type_mask;
    if (vfs_mode & FS_IRUSR) m |= EXT2_S_IRUSR;
    if (vfs_mode & FS_IWUSR) m |= EXT2_S_IWUSR;
    if (vfs_mode & FS_IXUSR) m |= EXT2_S_IXUSR;
    if (vfs_mode & FS_IRGRP) m |= EXT2_S_IRGRP;
    if (vfs_mode & FS_IWGRP) m |= EXT2_S_IWGRP;
    if (vfs_mode & FS_IXGRP) m |= EXT2_S_IXGRP;
    if (vfs_mode & FS_IROTH) m |= EXT2_S_IROTH;
    if (vfs_mode & FS_IWOTH) m |= EXT2_S_IWOTH;
    if (vfs_mode & FS_IXOTH) m |= EXT2_S_IXOTH;
    if (vfs_mode & FS_ISUID) m |= EXT2_S_ISUID;
    if (vfs_mode & FS_ISGID) m |= EXT2_S_ISGID;
    if (vfs_mode & FS_ISVTX) m |= EXT2_S_ISVTX;
    return m;
}

static int ext2_add_dir_entry_raw(struct ext2_private* priv,
                                  struct ext2_inode* parent_inode,
                                  uint32_t ino, const char* name,
                                  uint8_t file_type,
                                  int allow_merge) {
    uint32_t name_len = strlen(name);
    if (name_len == 0 || name_len > 255) return -1;

    uint32_t need = EXT2_DIR_ENTRY_HEADER_SIZE + name_len;
    if (need % 4) need += 4 - (need % 4);
    if (need < 8) need = 8;

    uint32_t per = priv->block_size;
    uint8_t* tb = priv->dir_buf;
    if (!tb) return -1;

    uint32_t num_blocks = (parent_inode->i_size + per - 1) / per;

    for (uint32_t b = 0; b < num_blocks; b++) {
        uint32_t blk = 0;
        if (ext2_read_block_from_inode(priv, parent_inode, b, &blk) != 0 || blk == 0) {
            continue;
        }
        if (ext2_read_block(priv, blk, tb) != 0) continue;

        uint32_t eo = 0;
        while (eo < per) {
            struct ext2_dir_entry* e = (struct ext2_dir_entry*)(tb + eo);
            if (ext2_validate_dir_entry(priv, e, eo, per) != 0) break;

            if (allow_merge && e->inode != 0 && e->name_len == name_len &&
                strncmp(e->name, name, name_len) == 0) {
                return -1;
            }

            if (e->inode == 0 && e->rec_len >= need) {
                uint32_t old_rec = e->rec_len;
                e->inode = ino;
                e->name_len = name_len;
                e->file_type = file_type;
                memcpy(e->name, name, name_len);
                e->rec_len = need;
                if (old_rec > need) {
                    struct ext2_dir_entry* next =
                        (struct ext2_dir_entry*)(tb + eo + need);
                    memset(next, 0, old_rec - need);
                    next->rec_len = old_rec - need;
                }
                if (ext2_write_block(priv, blk, tb) != 0) return -1;
                return 0;
            }

            if (e->inode != 0) {
                uint32_t real = EXT2_DIR_ENTRY_HEADER_SIZE + e->name_len;
                uint32_t aligned = (real + 3) & ~3;
                if (aligned < 8) aligned = 8;

                if (e->rec_len >= aligned + need) {
                    uint32_t old_rec = e->rec_len;
                    e->rec_len = aligned;

                    struct ext2_dir_entry* ne =
                        (struct ext2_dir_entry*)(tb + eo + aligned);
                    memset(ne, 0, old_rec - aligned);
                    ne->inode = ino;
                    ne->name_len = name_len;
                    ne->file_type = file_type;
                    memcpy(ne->name, name, name_len);
                    ne->rec_len = old_rec - aligned;

                    if (ext2_write_block(priv, blk, tb) != 0) return -1;
                    return 0;
                }
            }
            eo += e->rec_len;
        }
    }

    uint32_t new_block = ext2_alloc_block(priv, 0);
    if (new_block == 0) return -1;
    if (ext2_write_block_to_inode(priv, parent_inode, num_blocks, new_block) != 0) {
        ext2_free_block(priv, new_block);
        return -1;
    }
    memset(tb, 0, per);
    struct ext2_dir_entry* e = (struct ext2_dir_entry*)tb;
    e->inode = ino;
    e->name_len = name_len;
    e->file_type = file_type;
    memcpy(e->name, name, name_len);
    e->rec_len = per;

    if (ext2_write_block(priv, new_block, tb) != 0) {
        ext2_free_block(priv, new_block);
        return -1;
    }
    parent_inode->i_size += per;
    parent_inode->i_blocks += per / 512;
    return 0;
}

static int ext2_remove_dir_entry_raw(struct ext2_private* priv,
                                     struct ext2_inode* dir_inode,
                                     const char* name,
                                     uint32_t* out_ino) {
    uint32_t name_len = strlen(name);
    if (name_len == 0 || name_len > 255) return -1;

    uint32_t per = priv->block_size;
    uint8_t* tb = priv->dir_buf;
    if (!tb) return -1;

    uint32_t offset = 0;
    while (offset < dir_inode->i_size) {
        uint32_t block_num = offset / per;
        uint32_t block = 0;
        if (ext2_read_block_from_inode(priv, dir_inode, block_num, &block) != 0) {
            return -1;
        }
        if (block == 0) {
            offset = (block_num + 1) * per;
            continue;
        }
        if (ext2_read_block(priv, block, tb) != 0) return -1;

        uint32_t eo = 0;
        struct ext2_dir_entry* prev = NULL;
        while (eo < per) {
            struct ext2_dir_entry* e = (struct ext2_dir_entry*)(tb + eo);
            if (ext2_validate_dir_entry(priv, e, eo, per) != 0) break;

            if (e->inode != 0 && e->name_len == name_len &&
                strncmp(e->name, name, name_len) == 0) {
                if (out_ino) *out_ino = e->inode;
                if (prev) {
                    prev->rec_len += e->rec_len;
                } else {
                    e->inode = 0;
                }
                if (ext2_write_block(priv, block, tb) != 0) return -1;
                return 0;
            }
            prev = e;
            eo += e->rec_len;
        }
        offset = (block_num + 1) * per;
    }
    return -1;
}

static int ext2_create(vfs_inode_t* dir, const char* name, uint32_t mode,
                       vfs_inode_t** result) {
    if (!dir || !name || !result) return -1;
    struct ext2_private* priv = (struct ext2_private*)dir->private_data;
    if (!priv) return -1;

    struct ext2_inode parent_inode;
    if (ext2_read_inode(priv, dir->i_ino, &parent_inode) != 0) return -1;

    uint32_t ino = ext2_alloc_inode(priv, 0);
    if (ino == 0) return -1;

    struct ext2_inode new_inode;
    memset(&new_inode, 0, sizeof(new_inode));
    new_inode.i_mode = (uint16_t)ext2_vfs_mode_to_ext2(mode, EXT2_S_IFREG);
    new_inode.i_links_count = 1;

    if (ext2_write_inode(priv, ino, &new_inode) != 0) {
        ext2_free_inode(priv, ino);
        return -1;
    }

    if (ext2_add_dir_entry_raw(priv, &parent_inode, ino, name,
                               EXT2_FT_REG_FILE, 1) != 0) {
        ext2_free_inode(priv, ino);
        return -1;
    }

    if (ext2_write_inode(priv, dir->i_ino, &parent_inode) != 0) {
        ext2_free_inode(priv, ino);
        return -1;
    }

    vfs_inode_t* out = kmalloc(sizeof(vfs_inode_t));
    if (!out) {
        ext2_free_inode(priv, ino);
        return -1;
    }
    memset(out, 0, sizeof(vfs_inode_t));
    out->i_ino = ino;

    uint32_t vfs_mode = FS_FILE;
    if (mode & FS_IRUSR) vfs_mode |= FS_IRUSR;
    if (mode & FS_IWUSR) vfs_mode |= FS_IWUSR;
    if (mode & FS_IXUSR) vfs_mode |= FS_IXUSR;
    if (mode & FS_IRGRP) vfs_mode |= FS_IRGRP;
    if (mode & FS_IWGRP) vfs_mode |= FS_IWGRP;
    if (mode & FS_IXGRP) vfs_mode |= FS_IXGRP;
    if (mode & FS_IROTH) vfs_mode |= FS_IROTH;
    if (mode & FS_IWOTH) vfs_mode |= FS_IWOTH;
    if (mode & FS_IXOTH) vfs_mode |= FS_IXOTH;
    if (mode & FS_ISUID) vfs_mode |= FS_ISUID;
    if (mode & FS_ISGID) vfs_mode |= FS_ISGID;
    if (mode & FS_ISVTX) vfs_mode |= FS_ISVTX;

    out->i_mode = vfs_mode;
    out->private_data = priv;
    out->sb = dir->sb;
    out->fops = dir->fops;
    out->iops = dir->iops;

    dir->i_size = parent_inode.i_size;
    dir->i_blocks = parent_inode.i_blocks;

    if (dir->sb) {
        dir->sb->s_free_blocks = priv->sb.s_free_blocks_count;
        dir->sb->s_free_inodes = priv->sb.s_free_inodes_count;
    }
    if (dir->sb && dir->sb->sops && dir->sb->sops->sync) {
        dir->sb->sops->sync(dir->sb);
    }

    *result = out;
    return 0;
}

static int ext2_mkdir(vfs_inode_t* dir, const char* name, uint32_t mode) {
    if (!dir || !name) return -1;
    struct ext2_private* priv = (struct ext2_private*)dir->private_data;
    if (!priv) return -1;

    struct ext2_inode parent_inode;
    if (ext2_read_inode(priv, dir->i_ino, &parent_inode) != 0) return -1;

    uint32_t ino = ext2_alloc_inode(priv, 0);
    if (ino == 0) return -1;

    uint32_t block = ext2_alloc_block(priv, 0);
    if (block == 0) {
        ext2_free_inode(priv, ino);
        return -1;
    }

    struct ext2_inode new_inode;
    memset(&new_inode, 0, sizeof(new_inode));
    new_inode.i_mode = (uint16_t)ext2_vfs_mode_to_ext2(mode, EXT2_S_IFDIR);
    new_inode.i_links_count = 2;
    new_inode.i_size = priv->block_size;
    new_inode.i_blocks = priv->block_size / 512;
    new_inode.i_block[0] = block;

    uint8_t* nb = priv->block_buf;
    if (!nb) {
        ext2_free_block(priv, block);
        ext2_free_inode(priv, ino);
        return -1;
    }
    memset(nb, 0, priv->block_size);

    struct ext2_dir_entry* e = (struct ext2_dir_entry*)nb;
    e->inode = ino;
    e->name_len = 1;
    e->file_type = EXT2_FT_DIR;
    e->name[0] = '.';
    e->rec_len = 12;

    e = (struct ext2_dir_entry*)(nb + 12);
    e->inode = dir->i_ino;
    e->name_len = 2;
    e->file_type = EXT2_FT_DIR;
    e->name[0] = '.';
    e->name[1] = '.';
    e->rec_len = priv->block_size - 12;

    if (ext2_write_block(priv, block, nb) != 0) {
        ext2_free_block(priv, block);
        ext2_free_inode(priv, ino);
        return -1;
    }

    if (ext2_write_inode(priv, ino, &new_inode) != 0) {
        ext2_free_block(priv, block);
        ext2_free_inode(priv, ino);
        return -1;
    }

    if (ext2_add_dir_entry_raw(priv, &parent_inode, ino, name,
                               EXT2_FT_DIR, 1) != 0) {
        ext2_free_block(priv, block);
        ext2_free_inode(priv, ino);
        return -1;
    }

    parent_inode.i_links_count++;

    if (ext2_write_inode(priv, dir->i_ino, &parent_inode) != 0) {
        return -1;
    }

    dir->i_size = parent_inode.i_size;
    dir->i_blocks = parent_inode.i_blocks;

    if (dir->sb) {
        dir->sb->s_free_blocks = priv->sb.s_free_blocks_count;
        dir->sb->s_free_inodes = priv->sb.s_free_inodes_count;
    }
    if (dir->sb && dir->sb->sops && dir->sb->sops->sync) {
        dir->sb->sops->sync(dir->sb);
    }
    return 0;
}

static int ext2_unlink(vfs_inode_t* dir, const char* name) {
    if (!dir || !name) return -1;
    struct ext2_private* priv = (struct ext2_private*)dir->private_data;
    if (!priv) return -1;

    uint32_t nlen = strlen(name);
    if (nlen == 0 || nlen > 255) return -1;
    if (nlen == 1 && name[0] == '.') return -1;
    if (nlen == 2 && name[0] == '.' && name[1] == '.') return -1;
    if (dir->i_ino == EXT2_ROOT_INO && nlen == 2 &&
        name[0] == '.' && name[1] == '.') return -1;

    struct ext2_inode parent_inode;
    if (ext2_read_inode(priv, dir->i_ino, &parent_inode) != 0) return -1;

    uint32_t target_ino = 0;
    if (ext2_remove_dir_entry_raw(priv, &parent_inode, name, &target_ino) != 0) {
        return -1;
    }

    struct ext2_inode file_inode;
    if (ext2_read_inode(priv, target_ino, &file_inode) != 0) return -1;

    if ((file_inode.i_mode & EXT2_S_IFMT) == EXT2_S_IFDIR) {
        serial_puts("[EXT2] unlink: refusing to unlink a directory\n");
        return -1;
    }

    if (file_inode.i_links_count > 0) file_inode.i_links_count--;

    if (file_inode.i_links_count == 0) {
        ext2_free_all_blocks(priv, &file_inode);
        ext2_free_inode(priv, target_ino);
    } else {
        if (ext2_write_inode(priv, target_ino, &file_inode) != 0) return -1;
    }

    if (ext2_write_inode(priv, dir->i_ino, &parent_inode) != 0) return -1;

    dir->i_size = parent_inode.i_size;
    dir->i_blocks = parent_inode.i_blocks;

    if (dir->sb) {
        dir->sb->s_free_blocks = priv->sb.s_free_blocks_count;
        dir->sb->s_free_inodes = priv->sb.s_free_inodes_count;
    }
    if (dir->sb && dir->sb->sops && dir->sb->sops->sync) {
        dir->sb->sops->sync(dir->sb);
    }
    return 0;
}

static int ext2_rmdir(vfs_inode_t* dir, const char* name) {
    if (!dir || !name) return -1;
    struct ext2_private* priv = (struct ext2_private*)dir->private_data;
    if (!priv) return -1;

    uint32_t nlen = strlen(name);
    if (nlen == 0 || nlen > 255) return -1;
    if (nlen == 1 && name[0] == '.') return -1;
    if (nlen == 2 && name[0] == '.' && name[1] == '.') return -1;
    if (dir->i_ino == EXT2_ROOT_INO && nlen == 2 &&
        name[0] == '.' && name[1] == '.') return -1;

    struct ext2_inode parent_inode;
    if (ext2_read_inode(priv, dir->i_ino, &parent_inode) != 0) return -1;

    struct ext2_inode target_inode;
    vfs_inode_t* target = NULL;
    if (ext2_lookup(dir, name, &target) != 0) return -1;
    uint32_t target_ino = target->i_ino;
    vfs_free_inode(target);

    if (ext2_read_inode(priv, target_ino, &target_inode) != 0) return -1;
    if ((target_inode.i_mode & EXT2_S_IFMT) != EXT2_S_IFDIR) return -1;

    int empty = ext2_dir_is_empty(priv, &target_inode);
    if (empty != 1) {
        serial_puts("[EXT2] rmdir: directory not empty\n");
        return -1;
    }

    uint32_t removed_ino = 0;
    if (ext2_remove_dir_entry_raw(priv, &parent_inode, name, &removed_ino) != 0) {
        return -1;
    }
    if (removed_ino != target_ino) return -1;

    if (target_inode.i_links_count > 0) target_inode.i_links_count--;
    if (target_inode.i_links_count > 0) target_inode.i_links_count--;

    ext2_free_all_blocks(priv, &target_inode);
    ext2_free_inode(priv, target_ino);

    if (parent_inode.i_links_count > 0) parent_inode.i_links_count--;

    if (ext2_write_inode(priv, dir->i_ino, &parent_inode) != 0) return -1;

    dir->i_size = parent_inode.i_size;
    dir->i_blocks = parent_inode.i_blocks;

    if (dir->sb) {
        dir->sb->s_free_blocks = priv->sb.s_free_blocks_count;
        dir->sb->s_free_inodes = priv->sb.s_free_inodes_count;
    }
    if (dir->sb && dir->sb->sops && dir->sb->sops->sync) {
        dir->sb->sops->sync(dir->sb);
    }
    return 0;
}

static int ext2_link(struct vfs_inode* old_inode, struct vfs_inode* dir,
                     const char* name) {
    if (!old_inode || !dir || !name) return -1;
    struct ext2_private* priv = (struct ext2_private*)dir->private_data;
    if (!priv) return -1;

    struct ext2_inode file_inode;
    if (ext2_read_inode(priv, old_inode->i_ino, &file_inode) != 0) return -1;

    if ((file_inode.i_mode & EXT2_S_IFMT) == EXT2_S_IFDIR) {
        serial_puts("[EXT2] link: refusing to link a directory\n");
        return -1;
    }

    struct ext2_inode parent_inode;
    if (ext2_read_inode(priv, dir->i_ino, &parent_inode) != 0) return -1;

    if (ext2_add_dir_entry_raw(priv, &parent_inode, old_inode->i_ino, name,
                               EXT2_FT_REG_FILE, 1) != 0) {
        return -1;
    }

    file_inode.i_links_count++;
    if (ext2_write_inode(priv, old_inode->i_ino, &file_inode) != 0) return -1;

    if (ext2_write_inode(priv, dir->i_ino, &parent_inode) != 0) return -1;

    dir->i_size = parent_inode.i_size;
    dir->i_blocks = parent_inode.i_blocks;

    if (dir->sb && dir->sb->sops && dir->sb->sops->sync) {
        dir->sb->sops->sync(dir->sb);
    }
    return 0;
}

static int ext2_rename(vfs_inode_t* old_dir, const char* old_name,
                       vfs_inode_t* new_dir, const char* new_name) {
    if (!old_dir || !old_name || !new_dir || !new_name) return -1;
    struct ext2_private* priv = (struct ext2_private*)old_dir->private_data;
    if (!priv) return -1;

    if (old_dir->i_ino != new_dir->i_ino) {
        serial_puts("[EXT2_RENAME] cross-dir rename not supported\n");
        return -1;
    }

    uint32_t onlen = strlen(old_name);
    uint32_t nnlen = strlen(new_name);
    if (onlen == 0 || onlen > 255 || nnlen == 0 || nnlen > 255) return -1;

    struct ext2_inode parent_inode;
    if (ext2_read_inode(priv, old_dir->i_ino, &parent_inode) != 0) return -1;

    uint32_t target_ino = 0;
    if (ext2_remove_dir_entry_raw(priv, &parent_inode, old_name, &target_ino) != 0) {
        return -1;
    }

    struct ext2_inode file_inode;
    if (ext2_read_inode(priv, target_ino, &file_inode) != 0) {
        return -1;
    }

    uint8_t ft = EXT2_FT_REG_FILE;
    if ((file_inode.i_mode & EXT2_S_IFMT) == EXT2_S_IFDIR) ft = EXT2_FT_DIR;
    else if ((file_inode.i_mode & EXT2_S_IFMT) == EXT2_S_IFLNK) ft = EXT2_FT_SYMLINK;

    if (ext2_add_dir_entry_raw(priv, &parent_inode, target_ino, new_name, ft, 0) != 0) {
        ext2_add_dir_entry_raw(priv, &parent_inode, target_ino, old_name, ft, 0);
        return -1;
    }

    if (ext2_write_inode(priv, old_dir->i_ino, &parent_inode) != 0) return -1;

    old_dir->i_size = parent_inode.i_size;
    old_dir->i_blocks = parent_inode.i_blocks;

    if (old_dir->sb && old_dir->sb->sops && old_dir->sb->sops->sync) {
        old_dir->sb->sops->sync(old_dir->sb);
    }
    return 0;
}

static int ext2_truncate(vfs_inode_t* inode, uint32_t size) {
    if (!inode) return -1;
    if (size != 0) return -1;
    struct ext2_private* priv = (struct ext2_private*)inode->private_data;
    if (!priv) return -1;

    struct ext2_inode disk_inode;
    if (ext2_read_inode(priv, inode->i_ino, &disk_inode) != 0) return -1;
    ext2_free_all_blocks(priv, &disk_inode);
    disk_inode.i_size = 0;
    disk_inode.i_blocks = 0;
    if (ext2_write_inode(priv, inode->i_ino, &disk_inode) != 0) return -1;

    inode->i_size = 0;
    inode->i_blocks = 0;

    if (inode->sb && inode->sb->sops && inode->sb->sops->sync) {
        inode->sb->sops->sync(inode->sb);
    }
    return 0;
}

static int ext2_write_inode_vfs(struct vfs_superblock* sb, struct vfs_inode* inode) {
    if (!sb || !inode) return -1;
    struct ext2_private* priv = (struct ext2_private*)sb->private_data;
    if (!priv) return -1;

    struct ext2_inode ei;
    if (ext2_read_inode(priv, inode->i_ino, &ei) != 0) return -1;

    ei.i_uid = (uint16_t)inode->i_uid;
    ei.i_gid = (uint16_t)inode->i_gid;

    uint16_t type_bits = ei.i_mode & EXT2_S_IFMT;
    ei.i_mode = type_bits | (inode->i_perm & 0x0FFF);

    return ext2_write_inode(priv, inode->i_ino, &ei);
}

static vfs_file_operations_t ext2_fops = {
    .open = NULL,
    .read = ext2_read,
    .write = ext2_write,
    .lseek = ext2_lseek,
    .close = ext2_close,
    .readdir = ext2_readdir,
};

static vfs_inode_operations_t ext2_iops = {
    .lookup = ext2_lookup,
    .create = ext2_create,
    .mkdir = ext2_mkdir,
    .rmdir = ext2_rmdir,
    .unlink = ext2_unlink,
    .link = ext2_link,
    .rename = ext2_rename,
    .truncate = ext2_truncate,
};

static vfs_superblock_operations_t ext2_sops = {
    .read_inode = NULL,
    .write_inode = ext2_write_inode_vfs,
    .sync = ext2_sync,
};

static void ext2_cleanup_private(struct ext2_private* priv) {
    if (!priv) return;
    if (priv->groups) {
        kfree_dma_region(priv->groups, priv->groups_alloc_size);
        priv->groups = NULL;
    }
    if (priv->block_buf) { kfree_aligned(priv->block_buf); priv->block_buf = NULL; }
    if (priv->inode_buf) { kfree_aligned(priv->inode_buf); priv->inode_buf = NULL; }
    if (priv->bitmap_buf) { kfree_aligned(priv->bitmap_buf); priv->bitmap_buf = NULL; }
    if (priv->dir_buf) { kfree_aligned(priv->dir_buf); priv->dir_buf = NULL; }
    if (priv->indirect_buf) { kfree_aligned(priv->indirect_buf); priv->indirect_buf = NULL; }
    if (priv->indirect_buf2) { kfree_aligned(priv->indirect_buf2); priv->indirect_buf2 = NULL; }
    if (priv->indirect_buf3) { kfree_aligned(priv->indirect_buf3); priv->indirect_buf3 = NULL; }
}

static int ext2_validate_superblock(struct ext2_private* priv) {
    if (priv->sb.s_magic != EXT2_SUPER_MAGIC) return -1;
    if (priv->sb.s_log_block_size > 6) return -1;
    if (priv->sb.s_blocks_per_group == 0) return -1;
    if (priv->sb.s_inodes_per_group == 0) return -1;
    if (priv->sb.s_inodes_count == 0) return -1;
    if (priv->sb.s_blocks_count == 0) return -1;
    if (priv->sb.s_first_data_block > 1) return -1;

    uint32_t bs = 1024u << priv->sb.s_log_block_size;
    if (bs < 1024 || bs > 65536) return -1;

    uint32_t is;
    if (priv->sb.s_rev_level == 0) {
        is = 128u;
    } else {
        is = priv->sb.s_inode_size;
        if (is == 0) is = 128u;
    }
    if (is < sizeof(struct ext2_inode) || is > bs) return -1;
    if (is & (is - 1)) return -1;

    if (priv->sb.s_feature_incompat & 0x0040) return -1;
    if (priv->sb.s_feature_incompat & 0x0080) return -1;

    return 0;
}

static int ext2_write_superblock(struct ext2_private* priv) {
    uint8_t* buf = priv->block_buf;
    if (!buf) return -1;
    memset(buf, 0, priv->block_size);

    uint32_t sb_off = (priv->block_size == 1024) ? 0 : 1024;
    if (sb_off + sizeof(struct ext2_superblock) > priv->block_size) return -1;
    memcpy(buf + sb_off, &priv->sb, sizeof(struct ext2_superblock));

    uint32_t block = priv->sb.s_first_data_block;
    return ext2_write_block(priv, block, buf);
}

static int ext2_write_group_descs(struct ext2_private* priv) {
    if (!priv->groups) return -1;
    uint32_t gdt_start = priv->sb.s_first_data_block + 1;
    uint32_t per_block = priv->block_size / sizeof(struct ext2_group_desc);
    if (per_block == 0) return -1;

    uint8_t* buf = priv->block_buf;
    if (!buf) return -1;

    uint32_t total_blocks = (priv->groups_count + per_block - 1) / per_block;
    for (uint32_t b = 0; b < total_blocks; b++) {
        memset(buf, 0, priv->block_size);
        uint32_t first = b * per_block;
        uint32_t count = priv->groups_count - first;
        if (count > per_block) count = per_block;
        memcpy(buf, &priv->groups[first], count * sizeof(struct ext2_group_desc));
        if (ext2_write_block(priv, gdt_start + b, buf) != 0) return -1;
    }
    return 0;
}

static int ext2_mount(disk_t* disk, vfs_superblock_t** sb) {
    if (!disk || !sb) return -1;

    int part_index = disk_find_partition_by_type(disk, EXT2_PARTITION_TYPE);
    if (part_index < 0) {
        serial_puts("[EXT2] No ext2 partition found\n");
        return -1;
    }

    uint64_t part_size = disk->partitions[part_index].sector_count;
    if (part_size < 4) return -1;

    struct ext2_private* priv = kmalloc_aligned(sizeof(struct ext2_private), 1024);
    if (!priv) return -1;
    memset(priv, 0, sizeof(struct ext2_private));

    priv->disk = disk;
    priv->part_index = part_index;
    priv->part_offset = disk->partitions[part_index].start_lba;

    uint8_t* sb_buf = kmalloc_aligned(1024, 512);
    if (!sb_buf) {
        kfree_aligned(priv);
        return -1;
    }

    if (ext2_disk_read(disk, part_index, 2, 2, sb_buf) != 0) {
        serial_puts("[EXT2] Failed to read superblock\n");
        kfree_aligned(sb_buf);
        kfree_aligned(priv);
        return -1;
    }

    memcpy(&priv->sb, sb_buf, sizeof(struct ext2_superblock));

    if (ext2_validate_superblock(priv) != 0) {
        serial_puts("[EXT2] Invalid superblock parameters\n");
        kfree_aligned(sb_buf);
        kfree_aligned(priv);
        return -1;
    }

    priv->block_size = 1024u << priv->sb.s_log_block_size;
    priv->inode_size = (priv->sb.s_rev_level == 0)
                       ? 128u : priv->sb.s_inode_size;
    priv->blocks_per_group = priv->sb.s_blocks_per_group;
    priv->inodes_per_group = priv->sb.s_inodes_per_group;

    uint64_t total_blocks_u64 = (uint64_t)priv->sb.s_blocks_count;
    uint64_t part_blocks_u64 = part_size / (priv->block_size / 512);
    if (total_blocks_u64 > part_blocks_u64) {
        serial_puts("[EXT2] WARNING: fs larger than partition, clamping\n");
        priv->sb.s_blocks_count = (uint32_t)part_blocks_u64;
    }

    priv->groups_count = (priv->sb.s_blocks_count + priv->blocks_per_group - 1)
                         / priv->blocks_per_group;
    if (priv->groups_count == 0 || priv->groups_count > 65536) {
        kfree_aligned(sb_buf);
        kfree_aligned(priv);
        return -1;
    }

    uint32_t gdt_start = priv->sb.s_first_data_block + 1;
    uint32_t gdt_blocks = (priv->groups_count * sizeof(struct ext2_group_desc)
                           + priv->block_size - 1) / priv->block_size;
    priv->groups_alloc_size = gdt_blocks * priv->block_size;

    uint32_t groups_phys = 0;
    priv->groups = (struct ext2_group_desc*)
        kmalloc_dma_region(priv->groups_alloc_size, &groups_phys);
    if (!priv->groups) {
        kfree_aligned(sb_buf);
        kfree_aligned(priv);
        return -1;
    }
    memset(priv->groups, 0, priv->groups_alloc_size);

    for (uint32_t i = 0; i < gdt_blocks; i++) {
        uint64_t lba = (uint64_t)(gdt_start + i)
                       * (uint64_t)(priv->block_size / 512);
        uint8_t* dst = (uint8_t*)priv->groups + i * priv->block_size;
        if (ext2_disk_read(disk, part_index, lba,
                           priv->block_size / 512, dst) != 0) {
            ext2_cleanup_private(priv);
            kfree_aligned(sb_buf);
            kfree_aligned(priv);
            return -1;
        }
    }

    priv->block_buf = kmalloc_aligned(priv->block_size, priv->block_size);
    priv->inode_buf = kmalloc_aligned(priv->block_size, priv->block_size);
    priv->bitmap_buf = kmalloc_aligned(priv->block_size, priv->block_size);
    priv->dir_buf = kmalloc_aligned(priv->block_size, priv->block_size);
    priv->indirect_buf = kmalloc_aligned(priv->block_size, priv->block_size);
    priv->indirect_buf2 = kmalloc_aligned(priv->block_size, priv->block_size);
    priv->indirect_buf3 = kmalloc_aligned(priv->block_size, priv->block_size);

    if (!priv->block_buf || !priv->inode_buf || !priv->bitmap_buf ||
        !priv->dir_buf || !priv->indirect_buf ||
        !priv->indirect_buf2 || !priv->indirect_buf3) {
        ext2_cleanup_private(priv);
        kfree_aligned(sb_buf);
        kfree_aligned(priv);
        return -1;
    }

    vfs_superblock_t* super = kmalloc(sizeof(vfs_superblock_t));
    if (!super) {
        ext2_cleanup_private(priv);
        kfree_aligned(sb_buf);
        kfree_aligned(priv);
        return -1;
    }
    memset(super, 0, sizeof(vfs_superblock_t));
    super->s_magic = EXT2_SUPER_MAGIC;
    super->s_blocksize = priv->block_size;
    super->s_blocks = priv->sb.s_blocks_count;
    super->s_inodes = priv->sb.s_inodes_count;
    super->s_free_blocks = priv->sb.s_free_blocks_count;
    super->s_free_inodes = priv->sb.s_free_inodes_count;
    super->s_disk = disk;
    super->private_data = priv;
    super->sops = &ext2_sops;

    super->s_root = kmalloc(sizeof(vfs_inode_t));
    if (!super->s_root) {
        ext2_cleanup_private(priv);
        kfree(super);
        kfree_aligned(sb_buf);
        kfree_aligned(priv);
        return -1;
    }
    memset(super->s_root, 0, sizeof(vfs_inode_t));
    super->s_root->i_ino = EXT2_ROOT_INO;
    super->s_root->private_data = priv;
    super->s_root->sb = super;
    super->s_root->fops = &ext2_fops;
    super->s_root->iops = &ext2_iops;

    struct ext2_inode root_disk_inode;
    if (ext2_read_inode(priv, EXT2_ROOT_INO, &root_disk_inode) == 0) {
        uint32_t vfs_mode = FS_DIRECTORY;
        if (root_disk_inode.i_mode & EXT2_S_IRUSR) vfs_mode |= FS_IRUSR;
        if (root_disk_inode.i_mode & EXT2_S_IWUSR) vfs_mode |= FS_IWUSR;
        if (root_disk_inode.i_mode & EXT2_S_IXUSR) vfs_mode |= FS_IXUSR;
        if (root_disk_inode.i_mode & EXT2_S_IRGRP) vfs_mode |= FS_IRGRP;
        if (root_disk_inode.i_mode & EXT2_S_IWGRP) vfs_mode |= FS_IWGRP;
        if (root_disk_inode.i_mode & EXT2_S_IXGRP) vfs_mode |= FS_IXGRP;
        if (root_disk_inode.i_mode & EXT2_S_IROTH) vfs_mode |= FS_IROTH;
        if (root_disk_inode.i_mode & EXT2_S_IWOTH) vfs_mode |= FS_IWOTH;
        if (root_disk_inode.i_mode & EXT2_S_IXOTH) vfs_mode |= FS_IXOTH;
        super->s_root->i_mode = vfs_mode;
        super->s_root->i_uid  = root_disk_inode.i_uid;
        super->s_root->i_gid  = root_disk_inode.i_gid;
        super->s_root->i_perm = (uint16_t)(root_disk_inode.i_mode & 0x0FFF);
        super->s_root->i_size = root_disk_inode.i_size;
        super->s_root->i_blocks = root_disk_inode.i_blocks;
        super->s_root->i_nlink = root_disk_inode.i_links_count;
        super->s_root->i_atime = root_disk_inode.i_atime;
        super->s_root->i_mtime = root_disk_inode.i_mtime;
        super->s_root->i_ctime = root_disk_inode.i_ctime;
    } else {
        serial_puts("[EXT2] Failed to read root inode\n");
        ext2_cleanup_private(priv);
        kfree(super->s_root);
        kfree(super);
        kfree_aligned(sb_buf);
        kfree_aligned(priv);
        return -1;
    }

    *sb = super;
    kfree_aligned(sb_buf);

    serial_puts("[EXT2] Mounted: bs=");
    serial_puts_num(priv->block_size);
    serial_puts(" inodes=");
    serial_puts_num(priv->sb.s_inodes_count);
    serial_puts(" blocks=");
    serial_puts_num(priv->sb.s_blocks_count);
    serial_puts(" groups=");
    serial_puts_num(priv->groups_count);
    serial_puts("\n");
    return 0;
}

static int ext2_fmt_read_block(struct ext2_private* priv, uint32_t block, void* buf) {
    uint32_t sectors = priv->block_size / 512;
    uint64_t lba = (uint64_t)block * (uint64_t)sectors;
    return ext2_disk_read(priv->disk, priv->part_index, lba, sectors, buf);
}

static int ext2_fmt_write_block(struct ext2_private* priv, uint32_t block, void* buf) {
    uint32_t sectors = priv->block_size / 512;
    uint64_t lba = (uint64_t)block * (uint64_t)sectors;
    return ext2_disk_write(priv->disk, priv->part_index, lba, sectors, buf);
}

static int ext2_fmt_write_sb(struct ext2_private* priv, struct ext2_superblock* sb) {
    uint8_t* buf = priv->block_buf;
    if (!buf) return -1;
    memset(buf, 0, priv->block_size);
    uint32_t off = (priv->block_size == 1024) ? 0 : 1024;
    if (off + sizeof(struct ext2_superblock) > priv->block_size) return -1;
    memcpy(buf + off, sb, sizeof(struct ext2_superblock));
    return ext2_fmt_write_block(priv, sb->s_first_data_block, buf);
}

static int ext2_fmt_write_gdt(struct ext2_private* priv,
                              struct ext2_group_desc* groups,
                              uint32_t groups_count) {
    uint32_t gdt_start = priv->sb.s_first_data_block + 1;
    uint32_t per_block = priv->block_size / sizeof(struct ext2_group_desc);
    if (per_block == 0) return -1;

    uint8_t* buf = priv->block_buf;
    if (!buf) return -1;

    uint32_t total = (groups_count + per_block - 1) / per_block;
    for (uint32_t b = 0; b < total; b++) {
        memset(buf, 0, priv->block_size);
        uint32_t first = b * per_block;
        uint32_t count = groups_count - first;
        if (count > per_block) count = per_block;
        memcpy(buf, &groups[first], count * sizeof(struct ext2_group_desc));
        if (ext2_fmt_write_block(priv, gdt_start + b, buf) != 0) return -1;
    }
    return 0;
}

static int ext2_fmt_alloc_group_desc(struct ext2_private* priv,
                                     struct ext2_group_desc* g,
                                     uint32_t group,
                                     uint32_t* next_block,
                                     uint32_t total_blocks,
                                     uint32_t* block_bitmap_block,
                                     uint32_t* inode_bitmap_block,
                                     uint32_t* inode_table_block,
                                     uint32_t* inode_table_blocks) {
    uint32_t first = (group == 0) ? priv->sb.s_first_data_block
                                  : group * priv->blocks_per_group
                                    + priv->sb.s_first_data_block;
    uint32_t last = first + priv->blocks_per_group;
    if (last > total_blocks) last = total_blocks;

    uint32_t need = 1 + 1 + *inode_table_blocks;
    uint32_t span = (last > first) ? (last - first) : 0;
    if (span < need) return -1;

    uint32_t candidate = first;
    if (group == 0) {
        uint32_t gdt_blocks = (priv->groups_count
                               * sizeof(struct ext2_group_desc)
                               + priv->block_size - 1) / priv->block_size;
        candidate = priv->sb.s_first_data_block + 1 + gdt_blocks;
    }

    if (candidate + need > last) return -1;

    *block_bitmap_block = candidate;
    *inode_bitmap_block = candidate + 1;
    *inode_table_block  = candidate + 2;
    *next_block = candidate + need;

    g->bg_block_bitmap = *block_bitmap_block;
    g->bg_inode_bitmap = *inode_bitmap_block;
    g->bg_inode_table  = *inode_table_block;
    g->bg_free_blocks_count = 0;
    g->bg_free_inodes_count = 0;
    g->bg_used_dirs_count = 0;
    g->bg_pad = 0;
    memset(g->bg_reserved, 0, sizeof(g->bg_reserved));
    return 0;
}

int ext2_format(disk_t* disk) {
    if (!disk) return -1;

    int part_index = disk_find_partition_by_type(disk, EXT2_PARTITION_TYPE);
    if (part_index < 0) {
        serial_puts("[EXT2_FORMAT] No ext2 partition found\n");
        return -1;
    }

    uint64_t part_sectors = disk->partitions[part_index].sector_count;
    if (part_sectors < 2048) {
        serial_puts("[EXT2_FORMAT] Partition too small\n");
        return -1;
    }

    uint32_t block_size = 1024;
    uint32_t total_blocks = (uint32_t)(part_sectors / 2);
    if (part_sectors >= 16 * 1024 * 1024 / 512) {
        block_size = 4096;
        total_blocks = (uint32_t)(part_sectors / 8);
    } else if (part_sectors >= 4 * 1024 * 1024 / 512) {
        block_size = 2048;
        total_blocks = (uint32_t)(part_sectors / 4);
    }
    if (total_blocks == 0) return -1;

    uint32_t blocks_per_group = block_size * 8;
    if (blocks_per_group > 8192 * 8) blocks_per_group = 8192 * 8;

    uint32_t inodes_per_group = blocks_per_group / 4;
    if (inodes_per_group > 8192) inodes_per_group = 8192;
    if (inodes_per_group < 16) inodes_per_group = 16;

    uint32_t groups_count = (total_blocks + blocks_per_group - 1)
                            / blocks_per_group;
    if (groups_count == 0) return -1;

    uint32_t inode_size = 128;
    uint32_t inode_table_blocks = (inodes_per_group * inode_size
                                   + block_size - 1) / block_size;

    struct ext2_private priv;
    memset(&priv, 0, sizeof(priv));
    priv.disk = disk;
    priv.part_index = part_index;
    priv.part_offset = disk->partitions[part_index].start_lba;
    priv.block_size = block_size;
    priv.inode_size = inode_size;
    priv.blocks_per_group = blocks_per_group;
    priv.inodes_per_group = inodes_per_group;
    priv.groups_count = groups_count;

    uint32_t gdt_blocks = (groups_count * sizeof(struct ext2_group_desc)
                           + block_size - 1) / block_size;

    struct ext2_superblock sb;
    memset(&sb, 0, sizeof(sb));
    sb.s_inodes_count = groups_count * inodes_per_group;
    sb.s_blocks_count = total_blocks;
    sb.s_r_blocks_count = total_blocks / 20;
    sb.s_free_blocks_count = 0;
    sb.s_free_inodes_count = 0;
    sb.s_first_data_block = (block_size == 1024) ? 1 : 0;
    sb.s_log_block_size = (block_size == 1024) ? 0
                          : (block_size == 2048) ? 1 : 2;
    sb.s_log_frag_size = sb.s_log_block_size;
    sb.s_blocks_per_group = blocks_per_group;
    sb.s_frags_per_group = blocks_per_group;
    sb.s_inodes_per_group = inodes_per_group;
    sb.s_mtime = 0;
    sb.s_wtime = 0;
    sb.s_mnt_count = 0;
    sb.s_max_mnt_count = 0xFFFF;
    sb.s_magic = EXT2_SUPER_MAGIC;
    sb.s_state = 1;
    sb.s_errors = 1;
    sb.s_minor_rev_level = 0;
    sb.s_lastcheck = 0;
    sb.s_checkinterval = 0;
    sb.s_creator_os = 0;
    sb.s_rev_level = 0;
    sb.s_def_resuid = 0;
    sb.s_def_resgid = 0;
    sb.s_first_ino = 11;
    sb.s_inode_size = inode_size;
    sb.s_block_group_nr = 0;
    sb.s_feature_compat = 0;
    sb.s_feature_incompat = 0x0002;
    sb.s_feature_ro_compat = 0x0001;
    memcpy(sb.s_volume_name, "PozitronOS", 10);

    priv.sb = sb;

    priv.block_buf = kmalloc_aligned(block_size, block_size);
    priv.inode_buf = kmalloc_aligned(block_size, block_size);
    priv.bitmap_buf = kmalloc_aligned(block_size, block_size);
    priv.dir_buf = kmalloc_aligned(block_size, block_size);
    priv.indirect_buf = kmalloc_aligned(block_size, block_size);
    priv.indirect_buf2 = kmalloc_aligned(block_size, block_size);
    priv.indirect_buf3 = kmalloc_aligned(block_size, block_size);

    struct ext2_group_desc* groups = NULL;
    priv.groups_alloc_size = gdt_blocks * block_size;
    uint32_t groups_phys = 0;
    groups = (struct ext2_group_desc*)
        kmalloc_dma_region(priv.groups_alloc_size, &groups_phys);

    if (!priv.block_buf || !priv.inode_buf || !priv.bitmap_buf ||
        !priv.dir_buf || !priv.indirect_buf ||
        !priv.indirect_buf2 || !priv.indirect_buf3 || !groups) {
        ext2_cleanup_private(&priv);
        if (groups) kfree_dma_region(groups, priv.groups_alloc_size);
        serial_puts("[EXT2_FORMAT] Buffer allocation failed\n");
        return -1;
    }
    memset(groups, 0, priv.groups_alloc_size);
    priv.groups = groups;

    uint32_t next_block = sb.s_first_data_block + 1 + gdt_blocks;

    for (uint32_t g = 0; g < groups_count; g++) {
        uint32_t bb = 0, ib = 0, it = 0, nb = 0;
        if (ext2_fmt_alloc_group_desc(&priv, &groups[g], g, &nb,
                                      total_blocks, &bb, &ib, &it,
                                      &inode_table_blocks) != 0) {
            ext2_cleanup_private(&priv);
            kfree_dma_region(groups, priv.groups_alloc_size);
            serial_puts("[EXT2_FORMAT] GDT layout failed\n");
            return -1;
        }
        next_block = nb;
    }

    if (ext2_fmt_write_sb(&priv, &sb) != 0) goto fmt_fail;
    if (ext2_fmt_write_gdt(&priv, groups, groups_count) != 0) goto fmt_fail;

    for (uint32_t g = 0; g < groups_count; g++) {
        uint32_t first = (g == 0) ? sb.s_first_data_block
                                  : g * blocks_per_group + sb.s_first_data_block;
        uint32_t last = first + blocks_per_group;
        if (last > total_blocks) last = total_blocks;
        if (last <= first) continue;
        uint32_t span = last - first;

        uint32_t free_blocks = span;
        uint32_t free_inodes = inodes_per_group;
        uint32_t used_blocks = 0;

        uint8_t* bb = priv.bitmap_buf;
        uint8_t* ib = priv.inode_buf;
        memset(bb, 0, block_size);
        memset(ib, 0, block_size);

        if (g == 0) {
            for (uint32_t b = 0; b <= gdt_blocks; b++) {
                uint32_t bit = b;
                if (bit < blocks_per_group) {
                    ext2_set_bit(bb, bit, 1);
                    used_blocks++;
                }
            }
        }

        {
            uint32_t base = groups[g].bg_block_bitmap - first;
            ext2_set_bit(bb, base, 1); used_blocks++;
            base = groups[g].bg_inode_bitmap - first;
            ext2_set_bit(bb, base, 1); used_blocks++;
            base = groups[g].bg_inode_table - first;
            for (uint32_t i = 0; i < inode_table_blocks; i++) {
                ext2_set_bit(bb, base + i, 1); used_blocks++;
            }
        }

        if (g == 0) {
            uint32_t reserved = sb.s_first_ino - 1;
            if (reserved > inodes_per_group) reserved = inodes_per_group;
            for (uint32_t i = 0; i < reserved; i++) {
                ext2_set_bit(ib, i, 1);
                free_inodes--;
            }
        }

        if (g == 0) {
            if (ext2_test_bit(ib, 1)) {
                ext2_set_bit(ib, 1, 1);
            }
            free_inodes--;
        }

        free_blocks = span - used_blocks;
        if (free_inodes > inodes_per_group) free_inodes = inodes_per_group;

        groups[g].bg_free_blocks_count = (uint16_t)free_blocks;
        groups[g].bg_free_inodes_count = (uint16_t)free_inodes;
        groups[g].bg_used_dirs_count = 0;

        if (ext2_fmt_write_block(&priv, groups[g].bg_block_bitmap, bb) != 0)
            goto fmt_fail;
        memset(ib, 0, block_size);
        if (g == 0) {
            for (uint32_t i = 0; i < (sb.s_first_ino - 1) && i < inodes_per_group; i++) {
                ext2_set_bit(ib, i, 1);
            }
            ext2_set_bit(ib, 1, 1);
        }
        if (ext2_fmt_write_block(&priv, groups[g].bg_inode_bitmap, ib) != 0)
            goto fmt_fail;

        memset(priv.block_buf, 0, block_size);
        for (uint32_t i = 0; i < inode_table_blocks; i++) {
            if (ext2_fmt_write_block(&priv, groups[g].bg_inode_table + i,
                                     priv.block_buf) != 0) {
                goto fmt_fail;
            }
        }

        sb.s_free_blocks_count += free_blocks;
        sb.s_free_inodes_count += free_inodes;
    }

    {
        uint32_t root_group = 0;
        uint32_t root_block = 0;
        uint32_t per = block_size;

        uint32_t bb_block = groups[root_group].bg_block_bitmap;
        if (ext2_fmt_read_block(&priv, bb_block, priv.bitmap_buf) != 0)
            goto fmt_fail;

        for (uint32_t i = 0; i < blocks_per_group; i++) {
            uint32_t blk = root_group * blocks_per_group
                           + i + sb.s_first_data_block;
            if (blk >= total_blocks) break;
            if (!ext2_test_bit(priv.bitmap_buf, i)) {
                ext2_set_bit(priv.bitmap_buf, i, 1);
                root_block = blk;
                break;
            }
        }
        if (root_block == 0) goto fmt_fail;

        if (ext2_fmt_write_block(&priv, bb_block, priv.bitmap_buf) != 0)
            goto fmt_fail;

        memset(priv.block_buf, 0, per);
        struct ext2_dir_entry* e = (struct ext2_dir_entry*)priv.block_buf;
        e->inode = 2;
        e->name_len = 1;
        e->file_type = EXT2_FT_DIR;
        e->name[0] = '.';
        e->rec_len = 12;

        e = (struct ext2_dir_entry*)(priv.block_buf + 12);
        e->inode = 2;
        e->name_len = 2;
        e->file_type = EXT2_FT_DIR;
        e->name[0] = '.';
        e->name[1] = '.';
        e->rec_len = per - 12;

        if (ext2_fmt_write_block(&priv, root_block, priv.block_buf) != 0)
            goto fmt_fail;

        struct ext2_inode root;
        memset(&root, 0, sizeof(root));
        root.i_mode = EXT2_S_IFDIR | 0755;
        root.i_links_count = 2;
        root.i_size = per;
        root.i_blocks = per / 512;
        root.i_block[0] = root_block;

        if (ext2_write_inode(&priv, 2, &root) != 0) goto fmt_fail;

        groups[root_group].bg_free_blocks_count--;
        groups[root_group].bg_used_dirs_count++;
        sb.s_free_blocks_count--;
    }

    if (ext2_fmt_write_sb(&priv, &sb) != 0) goto fmt_fail;
    if (ext2_fmt_write_gdt(&priv, groups, groups_count) != 0) goto fmt_fail;

    if (disk->flush) disk->flush(disk);

    ext2_cleanup_private(&priv);
    kfree_dma_region(groups, priv.groups_alloc_size);

    serial_puts("[EXT2_FORMAT] Done: bs=");
    serial_puts_num(block_size);
    serial_puts(" blocks=");
    serial_puts_num(total_blocks);
    serial_puts(" groups=");
    serial_puts_num(groups_count);
    serial_puts("\n");
    return 0;

fmt_fail:
    ext2_cleanup_private(&priv);
    if (groups) kfree_dma_region(groups, priv.groups_alloc_size);
    serial_puts("[EXT2_FORMAT] FAILED\n");
    return -1;
}

int ext2_check(disk_t* disk) {
    if (!disk) return 0;
    int part = disk_find_partition_by_type(disk, EXT2_PARTITION_TYPE);
    if (part < 0) return 0;
    struct ext2_superblock sb;
    if (ext2_disk_read(disk, part, 2, 2, &sb) != 0) return 0;
    return (sb.s_magic == EXT2_SUPER_MAGIC) ? 1 : 0;
}

static vfs_filesystem_t ext2_fs = {
    .name = "ext2",
    .magic = EXT2_SUPER_MAGIC,
    .mount = ext2_mount,
};

void ext2_init(void) {
    vfs_register_fs(&ext2_fs);
}