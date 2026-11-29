#include "fs/exfat.h"
#include "kernel/memory.h"
#include "drivers/serial.h"
#include "lib/string.h"
#include <stddef.h>

typedef struct __attribute__((packed)) {
    uint8_t  jmp_boot[3];
    uint8_t  fs_name[8];
    uint8_t  must_be_zero[53];
    uint64_t partition_offset;
    uint64_t volume_length;
    uint32_t fat_offset;
    uint32_t fat_length;
    uint32_t cluster_heap_offset;
    uint32_t cluster_count;
    uint32_t first_cluster_of_root_dir;
    uint32_t volume_serial_number;
    uint16_t fs_revision;
    uint16_t volume_flags;
    uint8_t  bytes_per_sector_shift;
    uint8_t  sectors_per_cluster_shift;
    uint8_t  number_of_fats;
    uint8_t  drive_select;
    uint8_t  percent_in_use;
    uint8_t  reserved[7];
    uint8_t  boot_sector_tail[390];
    uint16_t boot_signature;
} exfat_boot_sector_t;

typedef struct {
    disk_t*  disk;
    uint64_t part_lba;
    uint64_t part_sectors;

    uint32_t bytes_per_sector;
    uint32_t sectors_per_cluster;
    uint32_t cluster_size;
    uint32_t num_fats;
    uint32_t fat_start_lba;
    uint32_t fat_size_sectors;
    uint32_t data_start_lba;
    uint32_t total_clusters;
    uint32_t root_cluster;
    uint8_t  percent_in_use;

    uint32_t bitmap_cluster;
    uint32_t bitmap_size;
    uint8_t  bitmap_no_fat;
    uint32_t cached_bitmap_clus;
    int      bitmap_dirty;
    uint32_t next_free_hint;

    /* E-5: VolumeFlags from the boot sector; mounted_rw tracks whether we hold
     * the volume dirty bit so put_super can clear it on a clean unmount. */
    uint16_t volume_flags;
    uint8_t  mounted_rw;

    /* E-1/E-2: Up-case Table (root entry 0x82). Mandatory per the exFAT spec;
     * defines case-folding for NameHash and case-insensitive name matching. */
    uint16_t* upcase_table;
    uint32_t  upcase_table_len;
    uint8_t   upcase_loaded;

    uint8_t* sector_buf;
    uint8_t* fat_cache_buf;
    uint32_t fat_cache_sec;
    uint8_t* cluster_buf;
    uint8_t* io_cluster_buf;
    uint8_t* meta_cluster_buf;
    uint8_t* zero_cluster_buf;   /* dedicated zeroing buffer, not shared with io */
} exfat_sb_priv_t;

typedef struct {
    uint32_t cluster;
    uint32_t size;
    uint32_t entry_cluster;
    uint32_t stream_entry_offset;
    uint32_t file_entry_cluster;
    uint32_t file_entry_offset;
    uint8_t  sec_count;
    uint8_t  is_dir;
    uint8_t  is_root;
    uint8_t  no_fat_chain;
    char     name[256];
} exfat_inode_priv_t;

typedef struct {
    uint32_t dir_cluster;
    uint8_t  no_fat_chain;
    uint32_t byte_offset;
} exfat_dir_iter_t;

static uint32_t next_synthetic_ino = 200000;

static uint32_t alloc_ino(void) {
    return next_synthetic_ino++;
}

static uint32_t read_le32_ptr(const uint8_t* p) {
    return (uint32_t)p[0] |
           ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static uint16_t read_le16_ptr(const uint8_t* p) {
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static uint64_t read_le64_ptr(const uint8_t* p) {
    return (uint64_t)read_le32_ptr(p) |
           ((uint64_t)read_le32_ptr(p + 4) << 32);
}

static void write_le16_ptr(uint8_t* p, uint16_t v) {
    p[0] = (uint8_t)(v & 0xFF);
    p[1] = (uint8_t)((v >> 8) & 0xFF);
}

static void write_le32_ptr(uint8_t* p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFF);
    p[1] = (uint8_t)((v >> 8) & 0xFF);
    p[2] = (uint8_t)((v >> 16) & 0xFF);
    p[3] = (uint8_t)((v >> 24) & 0xFF);
}

static void write_le64_ptr(uint8_t* p, uint64_t v) {
    write_le32_ptr(p, (uint32_t)(v & 0xFFFFFFFFULL));
    write_le32_ptr(p + 4, (uint32_t)(v >> 32));
}

/* ==================== UTF-8 <-> UTF-16 Helpers ==================== */

static uint32_t utf8_decode_next(const char** str_ptr) {
    const uint8_t* s = (const uint8_t*)(*str_ptr);
    uint8_t c0 = s[0];
    if (c0 == 0) return 0;

    if (c0 < 0x80) {
        (*str_ptr) += 1;
        return (uint32_t)c0;
    }

    if ((c0 & 0xE0) == 0xC0) {
        uint8_t c1 = s[1];
        if ((c1 & 0xC0) == 0x80) {
            uint32_t cp = ((uint32_t)(c0 & 0x1F) << 6) | (uint32_t)(c1 & 0x3F);
            if (cp >= 0x80) {
                (*str_ptr) += 2;
                return cp;
            }
        }
        (*str_ptr) += 1;
        return 0xFFFD;
    }

    if ((c0 & 0xF0) == 0xE0) {
        uint8_t c1 = s[1];
        uint8_t c2 = (c1 != 0) ? s[2] : 0;
        if ((c1 & 0xC0) == 0x80 && (c2 & 0xC0) == 0x80) {
            uint32_t cp = ((uint32_t)(c0 & 0x0F) << 12) |
                          ((uint32_t)(c1 & 0x3F) << 6) |
                          (uint32_t)(c2 & 0x3F);
            if (cp >= 0x800 && !(cp >= 0xD800 && cp <= 0xDFFF)) {
                (*str_ptr) += 3;
                return cp;
            }
        }
        (*str_ptr) += 1;
        return 0xFFFD;
    }

    if ((c0 & 0xF8) == 0xF0) {
        uint8_t c1 = s[1];
        uint8_t c2 = (c1 != 0) ? s[2] : 0;
        uint8_t c3 = (c2 != 0) ? s[3] : 0;
        if ((c1 & 0xC0) == 0x80 && (c2 & 0xC0) == 0x80 && (c3 & 0xC0) == 0x80) {
            uint32_t cp = ((uint32_t)(c0 & 0x07) << 18) |
                          ((uint32_t)(c1 & 0x3F) << 12) |
                          ((uint32_t)(c2 & 0x3F) << 6) |
                          (uint32_t)(c3 & 0x3F);
            if (cp >= 0x10000 && cp <= 0x10FFFF) {
                (*str_ptr) += 4;
                return cp;
            }
        }
        (*str_ptr) += 1;
        return 0xFFFD;
    }

    (*str_ptr) += 1;
    return 0xFFFD;
}

static size_t utf8_encode_cp(uint32_t cp, char* dst, size_t max_bytes) {
    if (cp == 0 || max_bytes == 0) return 0;

    if (cp < 0x80) {
        if (max_bytes < 1) return 0;
        dst[0] = (char)cp;
        return 1;
    }
    if (cp < 0x800) {
        if (max_bytes < 2) return 0;
        dst[0] = (char)(0xC0 | (cp >> 6));
        dst[1] = (char)(0x80 | (cp & 0x3F));
        return 2;
    }
    if (cp <= 0xFFFF) {
        if (cp >= 0xD800 && cp <= 0xDFFF) cp = 0xFFFD;
        if (max_bytes < 3) return 0;
        dst[0] = (char)(0xE0 | (cp >> 12));
        dst[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
        dst[2] = (char)(0x80 | (cp & 0x3F));
        return 3;
    }
    if (cp <= 0x10FFFF) {
        if (max_bytes < 4) return 0;
        dst[0] = (char)(0xF0 | (cp >> 18));
        dst[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
        dst[2] = (char)(0x80 | ((cp >> 6) & 0x3F));
        dst[3] = (char)(0x80 | (cp & 0x3F));
        return 4;
    }
    return 0;
}

static size_t utf8_to_utf16_buf(const char* src, uint16_t* dst, size_t max_units) {
    if (!src || !dst || max_units == 0) return 0;
    const char* p = src;
    size_t count = 0;

    while (*p) {
        uint32_t cp = utf8_decode_next(&p);
        if (cp == 0) break;

        if (cp <= 0xFFFF) {
            if (count + 1 > max_units) break;
            dst[count++] = (uint16_t)cp;
        } else {
            if (count + 2 > max_units) break;
            cp -= 0x10000;
            dst[count++] = (uint16_t)(0xD800 + (cp >> 10));
            dst[count++] = (uint16_t)(0xDC00 + (cp & 0x3FF));
        }
    }
    return count;
}

static size_t utf16_to_utf8_buf(const uint16_t* src, size_t src_units, char* dst, size_t dst_size) {
    if (!dst || dst_size == 0) return 0;
    size_t out_pos = 0;

    for (size_t i = 0; i < src_units; i++) {
        uint16_t u1 = src[i];
        if (u1 == 0 || u1 == 0xFFFF) break;

        uint32_t cp = u1;
        if (u1 >= 0xD800 && u1 <= 0xDBFF) {
            if (i + 1 < src_units) {
                uint16_t u2 = src[i + 1];
                if (u2 >= 0xDC00 && u2 <= 0xDFFF) {
                    cp = 0x10000U + (((uint32_t)(u1 - 0xD800U) << 10) | (uint32_t)(u2 - 0xDC00U));
                    i++;
                } else {
                    cp = 0xFFFD;
                }
            } else {
                cp = 0xFFFD;
            }
        } else if (u1 >= 0xDC00 && u1 <= 0xDFFF) {
            cp = 0xFFFD;
        }

        size_t written = utf8_encode_cp(cp, dst + out_pos, (dst_size - 1) - out_pos);
        if (written == 0) break;
        out_pos += written;
    }

    dst[out_pos] = '\0';
    return out_pos;
}

static uint32_t unicode_to_upper(uint32_t ch) {
    if (ch >= 'a' && ch <= 'z') return ch - 'a' + 'A';
    if (ch >= 0x0430 && ch <= 0x044F) return ch - 0x020; // а..я -> А..Я
    if (ch == 0x0451) return 0x0401; // ё -> Ё
    if (ch >= 0x0450 && ch <= 0x045F) return ch - 0x050; // ѐ..џ -> Ѐ..Џ
    return ch;
}

static uint32_t unicode_to_lower(uint32_t ch) __attribute__((unused));
static uint32_t unicode_to_lower(uint32_t ch) {
    if (ch >= 'A' && ch <= 'Z') return ch - 'A' + 'a';
    if (ch >= 0x0410 && ch <= 0x042F) return ch + 0x020; // А..Я -> а..я
    if (ch == 0x0401) return 0x0451; // Ё -> ё
    if (ch >= 0x0400 && ch <= 0x040F) return ch + 0x050; // Ѐ..Џ -> ѐ..џ
    return ch;
}

static uint16_t utf16_to_upper(uint16_t ch) __attribute__((unused));
static uint16_t utf16_to_upper(uint16_t ch) {
    return (uint16_t)unicode_to_upper((uint32_t)ch);
}

/* E-1/E-2: fold a code point to upper case through the volume's Up-case Table
 * (root directory entry 0x82), which the exFAT spec mandates for NameHash
 * computation and case-insensitive name comparison. Falls back to the
 * hardcoded fold above when the table is not loaded or the code point is
 * outside the table range, so lookup still works on minimal/legacy volumes. */
static uint32_t exfat_upcase_cp(const exfat_sb_priv_t* priv, uint32_t cp) {
    if (priv && priv->upcase_loaded && priv->upcase_table &&
        cp < priv->upcase_table_len) {
        uint16_t up = priv->upcase_table[cp];
        if (up != 0) return (uint32_t)up;
    }
    return unicode_to_upper(cp);
}

static uint16_t exfat_utf16_to_upper(const exfat_sb_priv_t* priv, uint16_t ch) {
    return (uint16_t)exfat_upcase_cp(priv, (uint32_t)ch);
}

/* ================================================================= */

static uint64_t cluster_to_lba(const exfat_sb_priv_t* priv, uint32_t cluster) {
    return priv->part_lba + priv->data_start_lba +
           (uint64_t)(cluster - 2) * priv->sectors_per_cluster;
}

static int read_disk_sectors(exfat_sb_priv_t* priv, uint64_t abs_lba, uint32_t count, void* buf) {
    if (!priv || !priv->disk || !priv->disk->read) return -1;
    return priv->disk->read(priv->disk, abs_lba, count, buf);
}

static int write_disk_sectors(exfat_sb_priv_t* priv, uint64_t abs_lba, uint32_t count, const void* buf) {
    if (!priv || !priv->disk || !priv->disk->write) return -1;
    return priv->disk->write(priv->disk, abs_lba, count, (void*)buf);
}

static int read_cluster_buf(exfat_sb_priv_t* priv, uint32_t cluster, void* buf) {
    if (cluster < 2 || cluster >= priv->total_clusters + 2) return -1;
    uint64_t lba = cluster_to_lba(priv, cluster);
    return read_disk_sectors(priv, lba, priv->sectors_per_cluster, buf);
}

static int write_cluster_buf(exfat_sb_priv_t* priv, uint32_t cluster, const void* buf) {
    if (cluster < 2 || cluster >= priv->total_clusters + 2) return -1;
    uint64_t lba = cluster_to_lba(priv, cluster);
    return write_disk_sectors(priv, lba, priv->sectors_per_cluster, buf);
}

static int is_eoc_cluster(uint32_t val) {
    return (val >= 0xFFFFFFF8U || val == 0xFFFFFFFFU) ? 1 : 0;
}

static uint32_t fat_get_entry(exfat_sb_priv_t* priv, uint32_t cluster) {
    if (!priv || cluster < 2 || cluster >= priv->total_clusters + 2) {
        return 0xFFFFFFFFU;
    }

    uint32_t fat_offset = cluster * 4;
    uint32_t fat_sec = fat_offset / priv->bytes_per_sector;
    uint32_t sec_off = fat_offset % priv->bytes_per_sector;

    if (fat_sec >= priv->fat_size_sectors) return 0xFFFFFFFFU;

    if (priv->fat_cache_buf && priv->fat_cache_sec == fat_sec) {
        return read_le32_ptr(priv->fat_cache_buf + sec_off);
    }

    uint64_t lba = priv->part_lba + priv->fat_start_lba + fat_sec;
    uint8_t* target = priv->fat_cache_buf ? priv->fat_cache_buf : priv->sector_buf;
    if (read_disk_sectors(priv, lba, 1, target) != 0) {
        if (priv->fat_cache_buf) priv->fat_cache_sec = 0xFFFFFFFFU;
        return 0xFFFFFFFFU;
    }

    if (priv->fat_cache_buf) {
        priv->fat_cache_sec = fat_sec;
    }

    return read_le32_ptr(target + sec_off);
}

static int fat_set_entry(exfat_sb_priv_t* priv, uint32_t cluster, uint32_t val) {
    if (!priv || cluster < 2 || cluster >= priv->total_clusters + 2) return -1;

    uint32_t fat_offset = cluster * 4;
    uint32_t fat_sec = fat_offset / priv->bytes_per_sector;
    uint32_t sec_off = fat_offset % priv->bytes_per_sector;

    if (fat_sec >= priv->fat_size_sectors) return -1;
    priv->fat_cache_sec = 0xFFFFFFFFU;

    for (uint32_t f = 0; f < priv->num_fats; f++) {
        uint64_t lba = priv->part_lba + priv->fat_start_lba +
                       (uint64_t)f * priv->fat_size_sectors + fat_sec;
        if (read_disk_sectors(priv, lba, 1, priv->sector_buf) != 0) return -1;
        write_le32_ptr(priv->sector_buf + sec_off, val);
        if (write_disk_sectors(priv, lba, 1, priv->sector_buf) != 0) return -1;
    }

    return 0;
}

static uint32_t next_cluster_exfat(exfat_sb_priv_t* priv, uint32_t curr, uint8_t no_fat_chain) {
    if (curr < 2 || curr >= priv->total_clusters + 2) return 0xFFFFFFFFU;
    if (no_fat_chain) {
        uint32_t nxt = curr + 1;
        if (nxt >= priv->total_clusters + 2) return 0xFFFFFFFFU;
        return nxt;
    }
    return fat_get_entry(priv, curr);
}

static uint32_t chain_walk_clusters(exfat_sb_priv_t* priv, uint32_t start,
                                    uint8_t no_fat_chain, uint32_t cluster_idx) {
    uint32_t curr = start;
    for (uint32_t i = 0; i < cluster_idx; i++) {
        uint32_t nxt = next_cluster_exfat(priv, curr, no_fat_chain);
        if (is_eoc_cluster(nxt) || nxt < 2 || nxt >= priv->total_clusters + 2) {
            return 0;
        }
        curr = nxt;
    }
    return curr;
}

static int bitmap_flush(exfat_sb_priv_t* priv) {
    if (!priv || !priv->bitmap_dirty || priv->cached_bitmap_clus < 2) return 0;
    int rc = write_cluster_buf(priv, priv->cached_bitmap_clus, priv->meta_cluster_buf);
    if (rc == 0) priv->bitmap_dirty = 0;
    return rc;
}

static int bitmap_load_for_byte(exfat_sb_priv_t* priv, uint32_t byte_idx) {
    uint32_t c_idx = byte_idx / priv->cluster_size;
    uint32_t b_clus = chain_walk_clusters(priv, priv->bitmap_cluster, priv->bitmap_no_fat, c_idx);
    if (b_clus < 2) return -1;

    if (priv->cached_bitmap_clus == b_clus) {
        return 0;
    }

    if (bitmap_flush(priv) != 0) return -1;
    if (read_cluster_buf(priv, b_clus, priv->meta_cluster_buf) != 0) return -1;
    priv->cached_bitmap_clus = b_clus;
    return 0;
}

static int bitmap_get_bit(exfat_sb_priv_t* priv, uint32_t cluster) {
    if (!priv || priv->bitmap_cluster < 2 || cluster < 2 || cluster >= priv->total_clusters + 2) {
        return 1;
    }
    uint32_t bit_idx = cluster - 2;
    uint32_t byte_idx = bit_idx / 8;
    if (priv->bitmap_size > 0 && byte_idx >= priv->bitmap_size) return 1;

    if (bitmap_load_for_byte(priv, byte_idx) != 0) return 1;
    uint32_t off_in_clus = byte_idx % priv->cluster_size;
    uint8_t mask = (uint8_t)(1U << (bit_idx % 8));
    return (priv->meta_cluster_buf[off_in_clus] & mask) ? 1 : 0;
}

static int bitmap_set_bit(exfat_sb_priv_t* priv, uint32_t cluster, int used) {
    if (!priv || priv->bitmap_cluster < 2 || cluster < 2 || cluster >= priv->total_clusters + 2) {
        return -1;
    }
    uint32_t bit_idx = cluster - 2;
    uint32_t byte_idx = bit_idx / 8;
    if (priv->bitmap_size > 0 && byte_idx >= priv->bitmap_size) return -1;

    if (bitmap_load_for_byte(priv, byte_idx) != 0) return -1;
    uint32_t off_in_clus = byte_idx % priv->cluster_size;
    uint8_t mask = (uint8_t)(1U << (bit_idx % 8));

    if (used) {
        priv->meta_cluster_buf[off_in_clus] |= mask;
    } else {
        priv->meta_cluster_buf[off_in_clus] &= (uint8_t)(~mask);
    }
    priv->bitmap_dirty = 1;
    /* E-11: do not flush the whole bitmap cluster on every single-bit change.
     * The dirty buffer is written back on sync / unmount / cluster switch
     * (bitmap_load_for_byte). This avoids a full-cluster write per allocation. */
    return 0;
}

static void exfat_sync_percent_in_use(vfs_superblock_t* sb, exfat_sb_priv_t* priv) {
    if (!sb || !priv || priv->total_clusters == 0) return;
    uint32_t used = (priv->total_clusters >= sb->s_free_blocks)
                        ? (priv->total_clusters - sb->s_free_blocks)
                        : priv->total_clusters;
    uint8_t pct = (uint8_t)((used * 100U) / priv->total_clusters);
    if (pct > 100) pct = 100;
    if (pct != priv->percent_in_use) {
        priv->percent_in_use = pct;
        if (read_disk_sectors(priv, priv->part_lba, 1, priv->sector_buf) == 0) {
            priv->sector_buf[112] = pct;
            write_disk_sectors(priv, priv->part_lba, 1, priv->sector_buf);
        }
    }
}

static void exfat_update_free_stats(vfs_superblock_t* sb, exfat_sb_priv_t* priv, int delta_used) {
    if (delta_used > 0) {
        if (sb->s_free_blocks >= (uint32_t)delta_used) {
            sb->s_free_blocks -= (uint32_t)delta_used;
        } else {
            sb->s_free_blocks = 0;
        }
    } else if (delta_used < 0) {
        uint32_t freed = (uint32_t)(-delta_used);
        sb->s_free_blocks += freed;
        if (sb->s_free_blocks > priv->total_clusters) {
            sb->s_free_blocks = priv->total_clusters;
        }
    }
    sb->s_free_inodes = sb->s_free_blocks;
}

static int exfat_materialize_fat_chain(exfat_sb_priv_t* priv, uint32_t first_cluster, uint32_t byte_size) {
    if (!priv || first_cluster < 2) return 0;
    uint32_t num_clus = (byte_size + priv->cluster_size - 1) / priv->cluster_size;
    if (num_clus == 0) num_clus = 1;
    uint32_t max_c = priv->total_clusters + 2;

    for (uint32_t i = 0; i < num_clus; i++) {
        uint32_t c = first_cluster + i;
        if (c < 2 || c >= max_c) return -1;
        /* E-8: the clusters of a no_fat_chain file must be marked allocated in
         * the bitmap. Refuse to materialize a FAT chain over clusters the
         * bitmap says are free, which would create cross-links on an
         * inconsistent volume. */
        if (bitmap_get_bit(priv, c) == 0) return -1;
        uint32_t next_val = (i + 1 < num_clus) ? (c + 1) : 0xFFFFFFFFU;
        if (fat_set_entry(priv, c, next_val) != 0) return -1;
    }
    return 0;
}

static uint32_t exfat_alloc_cluster(vfs_superblock_t* sb, uint32_t prev_cluster,
                                    uint32_t prev_byte_size, uint8_t* prev_no_fat) {
    exfat_sb_priv_t* priv = (exfat_sb_priv_t*)sb->private_data;
    uint32_t max_c = priv->total_clusters + 2;
    uint32_t start_c = priv->next_free_hint;
    if (start_c < 2 || start_c >= max_c) start_c = 2;

    for (uint32_t pass = 0; pass < 2; pass++) {
        uint32_t begin = (pass == 0) ? start_c : 2;
        uint32_t end = (pass == 0) ? max_c : start_c;

        for (uint32_t c = begin; c < end; c++) {
            if (bitmap_get_bit(priv, c) == 0 && fat_get_entry(priv, c) == EXFAT_CLUSTER_FREE) {
                if (bitmap_set_bit(priv, c, 1) != 0) return 0;
                if (fat_set_entry(priv, c, 0xFFFFFFFFU) != 0) {
                    bitmap_set_bit(priv, c, 0);
                    return 0;
                }

                if (prev_cluster >= 2) {
                    uint32_t tail_c = prev_cluster;
                    if (prev_no_fat && *prev_no_fat) {
                        uint32_t num_clus = (prev_byte_size + priv->cluster_size - 1) / priv->cluster_size;
                        if (num_clus == 0) num_clus = 1;
                        if (exfat_materialize_fat_chain(priv, prev_cluster, prev_byte_size) != 0) {
                            bitmap_set_bit(priv, c, 0);
                            fat_set_entry(priv, c, EXFAT_CLUSTER_FREE);
                            return 0;
                        }
                        tail_c = prev_cluster + num_clus - 1;
                        *prev_no_fat = 0;
                    }
                    if (fat_set_entry(priv, tail_c, c) != 0) {
                        bitmap_set_bit(priv, c, 0);
                        fat_set_entry(priv, c, EXFAT_CLUSTER_FREE);
                        return 0;
                    }
                }

                /* dedicated zero buffer so a mid-write allocation does not
                 * clobber io_cluster_buf a caller may still need. */
                uint8_t* zb = priv->zero_cluster_buf ? priv->zero_cluster_buf : priv->io_cluster_buf;
                memset(zb, 0, priv->cluster_size);
                if (write_cluster_buf(priv, c, zb) != 0) return 0;

                priv->next_free_hint = (c + 1 < max_c) ? (c + 1) : 2;
                exfat_update_free_stats(sb, priv, 1);
                return c;
            }
        }
    }

    return 0;
}

static void exfat_free_chain_bounded(vfs_superblock_t* sb, uint32_t start_cluster,
                                     uint8_t no_fat_chain, uint32_t max_clusters) {
    exfat_sb_priv_t* priv = (exfat_sb_priv_t*)sb->private_data;
    uint32_t curr = start_cluster;
    uint32_t hops = 0;
    int freed = 0;

    while (curr >= 2 && curr < priv->total_clusters + 2 && hops < priv->total_clusters) {
        if (max_clusters > 0 && hops >= max_clusters) break;
        uint32_t nxt = next_cluster_exfat(priv, curr, no_fat_chain);
        bitmap_set_bit(priv, curr, 0);
        fat_set_entry(priv, curr, EXFAT_CLUSTER_FREE);
        freed++;
        if (curr < priv->next_free_hint || priv->next_free_hint < 2) {
            priv->next_free_hint = curr;
        }
        if (is_eoc_cluster(nxt) || nxt < 2 || nxt >= priv->total_clusters + 2) break;
        curr = nxt;
        hops++;
    }

    if (freed > 0) {
        exfat_update_free_stats(sb, priv, -freed);
    }
}

static void exfat_free_chain(vfs_superblock_t* sb, uint32_t start_cluster,
                             uint8_t no_fat_chain, uint32_t byte_size) {
    exfat_sb_priv_t* priv = (exfat_sb_priv_t*)sb->private_data;
    uint32_t max_c = 0;
    if (no_fat_chain) {
        max_c = (byte_size + priv->cluster_size - 1) / priv->cluster_size;
        if (max_c == 0) max_c = 1;
    }
    exfat_free_chain_bounded(sb, start_cluster, no_fat_chain, max_c);
}

static int name_matches_ci(const exfat_sb_priv_t* priv, const char* a, const char* b) {
    const char* pa = a;
    const char* pb = b;
    while (*pa && *pb) {
        uint32_t ua = exfat_upcase_cp(priv, utf8_decode_next(&pa));
        uint32_t ub = exfat_upcase_cp(priv, utf8_decode_next(&pb));
        if (ua != ub) return 0;
    }
    return (*pa == '\0' && *pb == '\0') ? 1 : 0;
}

static uint16_t exfat_set_checksum(const uint8_t* entries_bytes, uint32_t num_entries) {
    uint32_t nbytes = num_entries * 32U;
    uint16_t sum = 0;
    for (uint32_t i = 0; i < nbytes; i++) {
        if (i == 2 || i == 3) continue;
        sum = (uint16_t)(((sum & 1U) ? 0x8000U : 0U) + (sum >> 1U) + entries_bytes[i]);
    }
    return sum;
}

static uint16_t exfat_name_hash_u16(const exfat_sb_priv_t* priv,
                                    const uint16_t* u16_name, size_t u16_len) {
    uint16_t hash = 0;
    for (size_t i = 0; i < u16_len; i++) {
        uint16_t ch = exfat_utf16_to_upper(priv, u16_name[i]);
        hash = (uint16_t)(((hash & 1U) ? 0x8000U : 0U) + (hash >> 1U) + (ch & 0xFFU));
        hash = (uint16_t)(((hash & 1U) ? 0x8000U : 0U) + (hash >> 1U) + (ch >> 8U));
    }
    return hash;
}

static vfs_file_operations_t exfat_file_ops;
static vfs_file_operations_t exfat_dir_ops;
static vfs_inode_operations_t exfat_dir_iops;
static vfs_inode_operations_t exfat_file_iops;
static vfs_superblock_operations_t exfat_sb_ops;

static vfs_inode_t* exfat_new_inode(vfs_superblock_t* sb, uint32_t cluster,
                                    uint32_t size, uint32_t entry_cluster,
                                    uint32_t stream_entry_offset,
                                    uint32_t file_entry_cluster,
                                    uint32_t file_entry_offset,
                                    uint8_t sec_count,
                                    uint8_t is_dir, uint8_t is_root,
                                    uint8_t no_fat_chain, const char* name) {
    vfs_inode_t* inode = (vfs_inode_t*)kmalloc(sizeof(vfs_inode_t));
    exfat_inode_priv_t* priv = (exfat_inode_priv_t*)kmalloc(sizeof(exfat_inode_priv_t));
    if (!inode || !priv) {
        if (inode) kfree(inode);
        if (priv) kfree(priv);
        return NULL;
    }

    memset(inode, 0, sizeof(*inode));
    memset(priv, 0, sizeof(*priv));

    priv->cluster = cluster;
    priv->size = size;
    priv->entry_cluster = entry_cluster;
    priv->stream_entry_offset = stream_entry_offset;
    priv->file_entry_cluster = file_entry_cluster;
    priv->file_entry_offset = file_entry_offset;
    priv->sec_count = sec_count;
    priv->is_dir = is_dir ? 1 : 0;
    priv->is_root = is_root ? 1 : 0;
    priv->no_fat_chain = no_fat_chain ? 1 : 0;
    if (name) {
        strncpy(priv->name, name, sizeof(priv->name) - 1);
    }

    exfat_sb_priv_t* sb_priv = (exfat_sb_priv_t*)sb->private_data;

    inode->i_ino = is_root ? 2 : alloc_ino();
    inode->i_mode = is_dir ? (FS_DIRECTORY | 0755) : (FS_FILE | 0644);
    inode->i_perm = is_dir ? 0755 : 0644;
    inode->i_size = is_dir ? 0 : size;
    inode->i_blocks = (size + sb_priv->cluster_size - 1) / sb_priv->cluster_size;
    inode->i_nlink = is_dir ? 2 : 1;
    inode->private_data = priv;
    inode->sb = sb;
    inode->fops = is_dir ? &exfat_dir_ops : &exfat_file_ops;
    inode->iops = is_dir ? &exfat_dir_iops : &exfat_file_iops;

    return inode;
}

typedef struct {
    uint32_t cluster;
    uint32_t size;
    uint32_t entry_cluster;
    uint32_t stream_entry_offset;
    uint32_t file_entry_cluster;
    uint32_t file_entry_offset;
    uint8_t  sec_count;
    uint8_t  is_dir;
    uint8_t  no_fat_chain;
    char     name[256];
} exfat_parsed_item_t;

static int exfat_find_in_dir(exfat_sb_priv_t* priv, uint32_t dir_cluster,
                             uint8_t dir_no_fat, const char* target_name,
                             exfat_parsed_item_t* out_item) {
    if (!priv || dir_cluster < 2) return -1;

    uint32_t csize = priv->cluster_size;
    uint32_t curr = dir_cluster;
    uint32_t hops = 0;

    int in_set = 0;
    uint8_t expected_sec = 0;
    uint8_t seen_sec = 0;
    exfat_parsed_item_t cur_item;
    uint16_t name_u16[260];
    uint32_t name_u16_pos = 0;
    uint8_t expected_name_len = 0;
    memset(&cur_item, 0, sizeof(cur_item));
    memset(name_u16, 0, sizeof(name_u16));

    while (curr >= 2 && curr < priv->total_clusters + 2 && hops < priv->total_clusters) {
        if (read_cluster_buf(priv, curr, priv->cluster_buf) != 0) return -1;

        for (uint32_t off = 0; off + 32 <= csize; off += 32) {
            const uint8_t* raw = priv->cluster_buf + off;
            uint8_t etype = raw[0];

            if (etype == EXFAT_ENTRY_EOD) {
                return -1;
            }

            if ((etype & 0x80U) == 0) {
                in_set = 0;
                continue;
            }

            if (etype == EXFAT_ENTRY_FILE) {
                memset(&cur_item, 0, sizeof(cur_item));
                memset(name_u16, 0, sizeof(name_u16));
                name_u16_pos = 0;
                expected_name_len = 0;
                expected_sec = raw[1];
                seen_sec = 0;
                uint16_t attr = read_le16_ptr(raw + 4);
                cur_item.is_dir = (attr & EXFAT_ATTR_DIRECTORY) ? 1 : 0;
                cur_item.file_entry_cluster = curr;
                cur_item.file_entry_offset = off;
                cur_item.sec_count = expected_sec;
                in_set = 1;
                continue;
            }

            if (!in_set) continue;

            if (etype == EXFAT_ENTRY_STREAM) {
                seen_sec++;
                uint8_t sflags = raw[1];
                expected_name_len = raw[3];
                cur_item.no_fat_chain = (sflags & EXFAT_STREAM_NO_FAT_CHAIN) ? 1 : 0;
                cur_item.cluster = read_le32_ptr(raw + 20);
                /* E-3: ValidDataLength (offset 8) is the logical file size;
                 * DataLength (offset 24) is the allocated size and may be
                 * larger. Reading past VDL would return uninitialized data. */
                uint64_t vdl = read_le64_ptr(raw + 8);
                cur_item.size = (vdl > 0xFFFFFFFFULL) ? 0xFFFFFFFFU : (uint32_t)vdl;
                cur_item.entry_cluster = curr;
                cur_item.stream_entry_offset = off;
                continue;
            }

            if (etype == EXFAT_ENTRY_NAME) {
                seen_sec++;
                for (int i = 0; i < 15; i++) {
                    uint16_t ch = read_le16_ptr(raw + 2 + i * 2);
                    if (ch == 0) break;
                    if (expected_name_len > 0 && name_u16_pos >= expected_name_len) break;
                    if (name_u16_pos < 256) {
                        name_u16[name_u16_pos++] = ch;
                    }
                }

                if (seen_sec >= expected_sec) {
                    utf16_to_utf8_buf(name_u16, name_u16_pos, cur_item.name, sizeof(cur_item.name));
                    if (target_name && name_matches_ci(priv, cur_item.name, target_name)) {
                        if (out_item) *out_item = cur_item;
                        return 0;
                    }
                    in_set = 0;
                }
                continue;
            }

            seen_sec++;
            if (seen_sec >= expected_sec) {
                in_set = 0;
            }
        }

        hops++;
        uint32_t nxt = next_cluster_exfat(priv, curr, dir_no_fat);
        if (is_eoc_cluster(nxt) || nxt < 2 || nxt >= priv->total_clusters + 2) break;
        curr = nxt;
    }

    return -1;
}

static int exfat_update_stream_meta(vfs_superblock_t* sb, exfat_inode_priv_t* ipriv) {
    if (!sb || !ipriv || ipriv->entry_cluster < 2) return 0;
    exfat_sb_priv_t* priv = (exfat_sb_priv_t*)sb->private_data;
    if (read_cluster_buf(priv, ipriv->entry_cluster, priv->io_cluster_buf) != 0) return -1;
    if (ipriv->stream_entry_offset + 32 > priv->cluster_size) return -1;

    uint8_t* sraw = priv->io_cluster_buf + ipriv->stream_entry_offset;
    uint8_t sflags = sraw[1];
    if (ipriv->no_fat_chain) {
        sflags |= EXFAT_STREAM_NO_FAT_CHAIN;
    } else {
        sflags &= (uint8_t)(~EXFAT_STREAM_NO_FAT_CHAIN);
    }
    sraw[1] = sflags;

    write_le64_ptr(sraw + 8, (uint64_t)ipriv->size);
    write_le32_ptr(sraw + 20, ipriv->cluster);
    write_le64_ptr(sraw + 24, (uint64_t)ipriv->size);

    uint32_t fclus = (ipriv->file_entry_cluster >= 2) ? ipriv->file_entry_cluster : ipriv->entry_cluster;
    uint32_t foff  = (ipriv->file_entry_cluster >= 2)
                         ? ipriv->file_entry_offset
                         : ((ipriv->stream_entry_offset >= 32) ? (ipriv->stream_entry_offset - 32) : 0);

    if (fclus == ipriv->entry_cluster && foff + 32 <= priv->cluster_size) {
        uint8_t* fraw = priv->io_cluster_buf + foff;
        if (fraw[0] == EXFAT_ENTRY_FILE) {
            uint8_t sec_cnt = (ipriv->sec_count > 0) ? ipriv->sec_count : fraw[1];
            uint32_t num_entries = (uint32_t)sec_cnt + 1U;
            if (foff + num_entries * 32U <= priv->cluster_size) {
                uint16_t chk = exfat_set_checksum(fraw, num_entries);
                write_le16_ptr(fraw + 2, chk);
            }
        }
    } else if (fclus >= 2 && foff + 32 <= priv->cluster_size) {
        if (write_cluster_buf(priv, ipriv->entry_cluster, priv->io_cluster_buf) != 0) return -1;
        if (read_cluster_buf(priv, fclus, priv->cluster_buf) != 0) return -1;
        uint8_t* fraw = priv->cluster_buf + foff;
        if (fraw[0] == EXFAT_ENTRY_FILE) {
            uint8_t sec_cnt = (ipriv->sec_count > 0) ? ipriv->sec_count : fraw[1];
            uint32_t num_entries = (uint32_t)sec_cnt + 1U;
            uint8_t set_tmp[22 * 32];
            if (num_entries <= 22) {
                memset(set_tmp, 0, sizeof(set_tmp));
                uint32_t first_part = priv->cluster_size - foff;
                if (first_part > num_entries * 32U) first_part = num_entries * 32U;
                memcpy(set_tmp, fraw, first_part);
                if (first_part < num_entries * 32U) {
                    memcpy(set_tmp + first_part, priv->io_cluster_buf, num_entries * 32U - first_part);
                }
                uint16_t chk = exfat_set_checksum(set_tmp, num_entries);
                write_le16_ptr(fraw + 2, chk);
                return write_cluster_buf(priv, fclus, priv->cluster_buf);
            }
        }
        return 0;
    }

    return write_cluster_buf(priv, ipriv->entry_cluster, priv->io_cluster_buf);
}

static int exfat_write_entry_set(vfs_superblock_t* sb, exfat_inode_priv_t* dir_ipriv,
                                 const char* name, uint8_t is_dir,
                                 uint32_t first_cluster, uint32_t file_size,
                                 uint8_t no_fat_chain,
                                 uint32_t* out_file_clus, uint32_t* out_file_off,
                                 uint32_t* out_stream_clus, uint32_t* out_stream_off,
                                 uint8_t* out_sec_count) {
    exfat_sb_priv_t* priv = (exfat_sb_priv_t*)sb->private_data;
    if (!name || name[0] == '\0') return -1;

    uint16_t u16_name[256];
    size_t u16_len = utf8_to_utf16_buf(name, u16_name, 255);
    if (u16_len == 0 || u16_len > 255) return -1;

    uint8_t name_slots = (uint8_t)((u16_len + 14) / 15);
    uint8_t total_slots = (uint8_t)(2 + name_slots);

    uint8_t set_buf[22 * 32];
    memset(set_buf, 0, sizeof(set_buf));

    uint8_t* fentry = set_buf;
    fentry[0] = EXFAT_ENTRY_FILE;
    fentry[1] = (uint8_t)(1 + name_slots);
    write_le16_ptr(fentry + 4, is_dir ? EXFAT_ATTR_DIRECTORY : EXFAT_ATTR_ARCHIVE);

    uint8_t* sentry = set_buf + 32;
    sentry[0] = EXFAT_ENTRY_STREAM;
    sentry[1] = no_fat_chain ? EXFAT_STREAM_NO_FAT_CHAIN : 0;
    sentry[3] = (uint8_t)u16_len;
    write_le16_ptr(sentry + 4, exfat_name_hash_u16(priv, u16_name, u16_len));
    write_le64_ptr(sentry + 8, (uint64_t)file_size);
    write_le32_ptr(sentry + 20, first_cluster);
    write_le64_ptr(sentry + 24, (uint64_t)file_size);

    for (uint8_t k = 0; k < name_slots; k++) {
        uint8_t* nentry = set_buf + (2 + k) * 32;
        nentry[0] = EXFAT_ENTRY_NAME;
        for (int j = 0; j < 15; j++) {
            size_t idx = (size_t)k * 15 + (size_t)j;
            uint16_t ch = (idx < u16_len) ? u16_name[idx] : 0;
            write_le16_ptr(nentry + 2 + j * 2, ch);
        }
    }

    uint16_t chk = exfat_set_checksum(set_buf, total_slots);
    write_le16_ptr(fentry + 2, chk);

    uint32_t curr = dir_ipriv->cluster;
    uint32_t last_valid = dir_ipriv->cluster;
    uint32_t hops = 0;

    while (curr >= 2 && curr < priv->total_clusters + 2 && hops < priv->total_clusters) {
        last_valid = curr;
        if (read_cluster_buf(priv, curr, priv->io_cluster_buf) != 0) return -1;

        for (uint32_t off = 0; off + 32 <= priv->cluster_size; off += 32) {
            uint8_t etype = priv->io_cluster_buf[off];
            if (etype == EXFAT_ENTRY_EOD || (etype & 0x80U) == 0) {
                uint32_t avail_slots = (priv->cluster_size - off) / 32;
                if (avail_slots >= total_slots) {
                    int hit_eod = 0;
                    for (uint32_t s = 0; s < total_slots; s++) {
                        uint8_t cur_t = priv->io_cluster_buf[off + s * 32];
                        if (cur_t == EXFAT_ENTRY_EOD) hit_eod = 1;
                        if (cur_t != EXFAT_ENTRY_EOD && (cur_t & 0x80U) != 0) {
                            hit_eod = -1;
                            break;
                        }
                    }
                    if (hit_eod >= 0) {
                        memcpy(priv->io_cluster_buf + off, set_buf, (size_t)total_slots * 32);
                        if (hit_eod == 1 && off + (uint32_t)total_slots * 32 + 32 <= priv->cluster_size) {
                            priv->io_cluster_buf[off + (uint32_t)total_slots * 32] = EXFAT_ENTRY_EOD;
                        }
                        if (write_cluster_buf(priv, curr, priv->io_cluster_buf) != 0) return -1;
                        if (out_file_clus) *out_file_clus = curr;
                        if (out_file_off) *out_file_off = off;
                        if (out_stream_clus) *out_stream_clus = curr;
                        if (out_stream_off) *out_stream_off = off + 32;
                        if (out_sec_count) *out_sec_count = (uint8_t)(1 + name_slots);
                        return 0;
                    }
                }
            }
        }

        uint32_t nxt = next_cluster_exfat(priv, curr, dir_ipriv->no_fat_chain);
        if (is_eoc_cluster(nxt) || nxt < 2 || nxt >= priv->total_clusters + 2) break;
        curr = nxt;
        hops++;
    }

    uint8_t prev_no_fat = dir_ipriv->no_fat_chain;
    uint32_t new_c = exfat_alloc_cluster(sb, last_valid, dir_ipriv->size, &dir_ipriv->no_fat_chain);
    if (new_c < 2) return -1;
    /* E-4: the directory's stream-extension DataLength must grow by one cluster,
     * otherwise spec-compliant readers (Windows) stop at the old DataLength and
     * never see entries placed in the newly allocated cluster. */
    dir_ipriv->size += priv->cluster_size;
    exfat_update_stream_meta(sb, dir_ipriv);
    (void)prev_no_fat;

    memset(priv->io_cluster_buf, 0, priv->cluster_size);
    memcpy(priv->io_cluster_buf, set_buf, (size_t)total_slots * 32);
    if ((uint32_t)total_slots * 32 + 32 <= priv->cluster_size) {
        priv->io_cluster_buf[(uint32_t)total_slots * 32] = EXFAT_ENTRY_EOD;
    }

    if (write_cluster_buf(priv, new_c, priv->io_cluster_buf) != 0) return -1;

    if (out_file_clus) *out_file_clus = new_c;
    if (out_file_off) *out_file_off = 0;
    if (out_stream_clus) *out_stream_clus = new_c;
    if (out_stream_off) *out_stream_off = 32;
    if (out_sec_count) *out_sec_count = (uint8_t)(1 + name_slots);
    return 0;
}

static int exfat_iops_lookup(vfs_inode_t* dir, const char* name, vfs_inode_t** result) {
    if (!dir || !name || !result || !dir->sb || !dir->private_data) return -1;
    exfat_inode_priv_t* dpriv = (exfat_inode_priv_t*)dir->private_data;
    exfat_sb_priv_t* sb_priv = (exfat_sb_priv_t*)dir->sb->private_data;
    if (!dpriv->is_dir) return -1;

    exfat_parsed_item_t item;
    if (exfat_find_in_dir(sb_priv, dpriv->cluster, dpriv->no_fat_chain, name, &item) != 0) {
        return -1;
    }

    vfs_inode_t* child = exfat_new_inode(
        dir->sb, item.cluster, item.size, item.entry_cluster,
        item.stream_entry_offset, item.file_entry_cluster, item.file_entry_offset,
        item.sec_count, item.is_dir, 0, item.no_fat_chain, item.name
    );
    if (!child) return -1;

    *result = child;
    return 0;
}

static int exfat_iops_create(vfs_inode_t* dir, const char* name, uint32_t mode, vfs_inode_t** result) {
    (void)mode;
    if (!dir || !name || !result || !dir->sb || !dir->private_data) return -1;
    exfat_inode_priv_t* dpriv = (exfat_inode_priv_t*)dir->private_data;
    exfat_sb_priv_t* sb_priv = (exfat_sb_priv_t*)dir->sb->private_data;
    if (!dpriv->is_dir) return -1;

    exfat_parsed_item_t existing;
    if (exfat_find_in_dir(sb_priv, dpriv->cluster, dpriv->no_fat_chain, name, &existing) == 0) {
        return -1;
    }

    uint32_t f_clus = 0, f_off = 0;
    uint32_t s_clus = 0, s_off = 0;
    uint8_t sec_cnt = 0;
    if (exfat_write_entry_set(dir->sb, dpriv, name,
                              0, 0, 0, 0,
                              &f_clus, &f_off, &s_clus, &s_off, &sec_cnt) != 0) {
        return -1;
    }

    vfs_inode_t* child = exfat_new_inode(
        dir->sb, 0, 0, s_clus, s_off, f_clus, f_off, sec_cnt, 0, 0, 0, name
    );
    if (!child) return -1;

    *result = child;
    return 0;
}

static int exfat_iops_mkdir(vfs_inode_t* dir, const char* name, uint32_t mode) {
    (void)mode;
    if (!dir || !name || !dir->sb || !dir->private_data) return -1;
    exfat_inode_priv_t* dpriv = (exfat_inode_priv_t*)dir->private_data;
    exfat_sb_priv_t* sb_priv = (exfat_sb_priv_t*)dir->sb->private_data;
    if (!dpriv->is_dir) return -1;

    exfat_parsed_item_t existing;
    if (exfat_find_in_dir(sb_priv, dpriv->cluster, dpriv->no_fat_chain, name, &existing) == 0) {
        return -1;
    }

    uint8_t no_fat = 0;
    uint32_t d_clus = exfat_alloc_cluster(dir->sb, 0, 0, &no_fat);
    if (d_clus < 2) return -1;

    memset(sb_priv->io_cluster_buf, 0, sb_priv->cluster_size);
    sb_priv->io_cluster_buf[0] = EXFAT_ENTRY_EOD;
    if (write_cluster_buf(sb_priv, d_clus, sb_priv->io_cluster_buf) != 0) {
        exfat_free_chain(dir->sb, d_clus, no_fat, sb_priv->cluster_size);
        return -1;
    }

    if (exfat_write_entry_set(dir->sb, dpriv, name,
                              1, d_clus, sb_priv->cluster_size, no_fat,
                              NULL, NULL, NULL, NULL, NULL) != 0) {
        exfat_free_chain(dir->sb, d_clus, no_fat, sb_priv->cluster_size);
        return -1;
    }

    return 0;
}

static int exfat_dir_has_entries(exfat_sb_priv_t* priv, uint32_t dir_cluster, uint8_t dir_no_fat) {
    if (dir_cluster < 2) return 0;
    uint32_t curr = dir_cluster;
    uint32_t hops = 0;

    while (curr >= 2 && curr < priv->total_clusters + 2 && hops < priv->total_clusters) {
        if (read_cluster_buf(priv, curr, priv->cluster_buf) != 0) return 1;
        for (uint32_t off = 0; off + 32 <= priv->cluster_size; off += 32) {
            uint8_t etype = priv->cluster_buf[off];
            if (etype == EXFAT_ENTRY_EOD) return 0;
            if (etype == EXFAT_ENTRY_FILE) return 1;
        }
        hops++;
        uint32_t nxt = next_cluster_exfat(priv, curr, dir_no_fat);
        if (is_eoc_cluster(nxt) || nxt < 2 || nxt >= priv->total_clusters + 2) break;
        curr = nxt;
    }
    return 0;
}

static int exfat_delete_entry_set(exfat_sb_priv_t* priv, const exfat_parsed_item_t* item) {
    if (!priv || !item || item->file_entry_cluster < 2 || item->sec_count == 0) return -1;
    uint32_t total_slots = (uint32_t)item->sec_count + 1U;

    /* E-10: an entry set may span a cluster boundary. Walk the set slot by
     * slot across the directory's FAT chain, clearing the InUse bit (bit 7 of
     * the type byte) of each entry. */
    uint32_t curr = item->file_entry_cluster;
    uint32_t off = item->file_entry_offset;
    uint32_t hops = 0;
    uint32_t done = 0;

    while (curr >= 2 && curr < priv->total_clusters + 2 &&
           hops < priv->total_clusters && done < total_slots) {
        if (read_cluster_buf(priv, curr, priv->io_cluster_buf) != 0) return -1;
        int dirty = 0;
        while (off + 32 <= priv->cluster_size && done < total_slots) {
            priv->io_cluster_buf[off] &= (uint8_t)(~0x80U);
            dirty = 1;
            off += 32;
            done++;
        }
        if (dirty && write_cluster_buf(priv, curr, priv->io_cluster_buf) != 0) return -1;
        if (done >= total_slots) break;
        hops++;
        uint32_t nxt = next_cluster_exfat(priv, curr, 0);
        if (is_eoc_cluster(nxt) || nxt < 2 || nxt >= priv->total_clusters + 2) break;
        curr = nxt;
        off = 0;
    }
    return (done == total_slots) ? 0 : -1;
}

static int exfat_iops_unlink(vfs_inode_t* dir, const char* name) {
    if (!dir || !name || !dir->sb || !dir->private_data) return -1;
    exfat_inode_priv_t* dpriv = (exfat_inode_priv_t*)dir->private_data;
    exfat_sb_priv_t* priv = (exfat_sb_priv_t*)dir->sb->private_data;

    exfat_parsed_item_t item;
    if (exfat_find_in_dir(priv, dpriv->cluster, dpriv->no_fat_chain, name, &item) != 0) return -1;
    if (item.is_dir) return -1;

    if (exfat_delete_entry_set(priv, &item) != 0) return -1;
    if (item.cluster >= 2) {
        exfat_free_chain(dir->sb, item.cluster, item.no_fat_chain, item.size);
    }
    return 0;
}

static int exfat_iops_rmdir(vfs_inode_t* dir, const char* name) {
    if (!dir || !name || !dir->sb || !dir->private_data) return -1;
    exfat_inode_priv_t* dpriv = (exfat_inode_priv_t*)dir->private_data;
    exfat_sb_priv_t* priv = (exfat_sb_priv_t*)dir->sb->private_data;

    exfat_parsed_item_t item;
    if (exfat_find_in_dir(priv, dpriv->cluster, dpriv->no_fat_chain, name, &item) != 0) return -1;
    if (!item.is_dir) return -1;
    if (exfat_dir_has_entries(priv, item.cluster, item.no_fat_chain)) return -1;

    if (exfat_delete_entry_set(priv, &item) != 0) return -1;
    if (item.cluster >= 2) {
        exfat_free_chain(dir->sb, item.cluster, item.no_fat_chain, item.size);
    }
    return 0;
}

static int exfat_iops_link(vfs_inode_t* old_inode, vfs_inode_t* dir, const char* name) {
    if (!old_inode || !dir || !name || !dir->sb || !dir->private_data) return -1;
    exfat_inode_priv_t* dpriv = (exfat_inode_priv_t*)dir->private_data;
    exfat_inode_priv_t* ipriv = (exfat_inode_priv_t*)old_inode->private_data;
    if (!dpriv->is_dir || !ipriv) return -1;

    exfat_sb_priv_t* priv = (exfat_sb_priv_t*)dir->sb->private_data;
    exfat_parsed_item_t existing;
    if (exfat_find_in_dir(priv, dpriv->cluster, dpriv->no_fat_chain, name, &existing) == 0) {
        return -1;
    }

    uint32_t fclus = ipriv->is_dir ? ipriv->cluster : (ipriv->cluster >= 2 ? ipriv->cluster : 0);
    uint32_t fsize = ipriv->is_dir ? ipriv->size : old_inode->i_size;

    return exfat_write_entry_set(dir->sb, dpriv, name,
                                 ipriv->is_dir, fclus, fsize, ipriv->no_fat_chain,
                                 NULL, NULL, NULL, NULL, NULL);
}

static int exfat_iops_rename(vfs_inode_t* old_dir, const char* old_name,
                             vfs_inode_t* new_dir, const char* new_name) {
    if (!old_dir || !old_name || !new_dir || !new_name ||
        !old_dir->sb || !old_dir->private_data || !new_dir->private_data) {
        return -1;
    }

    exfat_inode_priv_t* odpriv = (exfat_inode_priv_t*)old_dir->private_data;
    exfat_inode_priv_t* ndpriv = (exfat_inode_priv_t*)new_dir->private_data;
    exfat_sb_priv_t* priv = (exfat_sb_priv_t*)old_dir->sb->private_data;
    if (!odpriv->is_dir || !ndpriv->is_dir) return -1;

    exfat_parsed_item_t item;
    if (exfat_find_in_dir(priv, odpriv->cluster, odpriv->no_fat_chain, old_name, &item) != 0) {
        return -1;
    }

    exfat_parsed_item_t dst_existing;
    if (exfat_find_in_dir(priv, ndpriv->cluster, ndpriv->no_fat_chain, new_name, &dst_existing) == 0) {
        return -1;
    }

    if (exfat_write_entry_set(new_dir->sb, ndpriv, new_name,
                              item.is_dir, item.cluster, item.size, item.no_fat_chain,
                              NULL, NULL, NULL, NULL, NULL) != 0) {
        return -1;
    }

    if (exfat_delete_entry_set(priv, &item) != 0) {
        return -1;
    }

    return 0;
}

static int exfat_iops_truncate(vfs_inode_t* inode, uint32_t size) {
    if (!inode || !inode->sb || !inode->private_data) return -1;
    exfat_inode_priv_t* ipriv = (exfat_inode_priv_t*)inode->private_data;
    exfat_sb_priv_t* priv = (exfat_sb_priv_t*)inode->sb->private_data;

    if (size == 0) {
        if (ipriv->cluster >= 2) {
            exfat_free_chain(inode->sb, ipriv->cluster, ipriv->no_fat_chain, ipriv->size);
            ipriv->cluster = 0;
        }
        ipriv->size = 0;
        ipriv->no_fat_chain = 0;
        inode->i_size = 0;
        inode->i_blocks = 0;
        exfat_update_stream_meta(inode->sb, ipriv);
        return 0;
    }

    if (size > inode->i_size) {
        /* E-9: extend the file with zero-filled clusters so ftruncate-to-larger
         * honours the POSIX/VFS contract instead of being a silent no-op. */
        uint32_t old_size = inode->i_size;
        uint32_t needed = (size + priv->cluster_size - 1) / priv->cluster_size;
        uint32_t have = (old_size == 0) ? 0
                        : (old_size + priv->cluster_size - 1) / priv->cluster_size;

        if (ipriv->no_fat_chain && ipriv->cluster >= 2 && have > 0) {
            if (exfat_materialize_fat_chain(priv, ipriv->cluster, old_size) != 0) return -1;
            ipriv->no_fat_chain = 0;
        }

        uint32_t tail = ipriv->cluster;
        uint32_t idx = 0;
        if (tail >= 2) {
            idx = 1;
            while (idx < have) {
                uint32_t nxt = next_cluster_exfat(priv, tail, 0);
                if (is_eoc_cluster(nxt) || nxt < 2) break;
                tail = nxt; idx++;
            }
        } else {
            uint32_t c = exfat_alloc_cluster(inode->sb, 0, 0, NULL);
            if (c < 2) return -1;
            ipriv->cluster = c;
            tail = c; idx = 1;
        }

        uint32_t old_in_tail = old_size % priv->cluster_size;
        if (old_size > 0 && old_in_tail != 0 &&
            read_cluster_buf(priv, tail, priv->io_cluster_buf) == 0) {
            memset(priv->io_cluster_buf + old_in_tail, 0, priv->cluster_size - old_in_tail);
            write_cluster_buf(priv, tail, priv->io_cluster_buf);
        }

        while (idx < needed) {
            uint32_t c = exfat_alloc_cluster(inode->sb, tail, ipriv->size, &ipriv->no_fat_chain);
            if (c < 2) {
                uint32_t got = idx * (uint32_t)priv->cluster_size;
                ipriv->size = got < size ? got : size;
                inode->i_size = ipriv->size;
                inode->i_blocks = idx;
                exfat_update_stream_meta(inode->sb, ipriv);
                return -1;
            }
            tail = c; idx++;
        }

        ipriv->size = size;
        inode->i_size = size;
        inode->i_blocks = needed;
        exfat_update_stream_meta(inode->sb, ipriv);
        return 0;
    }

    if (size == inode->i_size) return 0;

    uint32_t old_clusters = (inode->i_size + priv->cluster_size - 1) / priv->cluster_size;
    uint32_t keep_c = (size + priv->cluster_size - 1) / priv->cluster_size;

    if (ipriv->no_fat_chain) {
        if (exfat_materialize_fat_chain(priv, ipriv->cluster, inode->i_size) != 0) return -1;
        ipriv->no_fat_chain = 0;
    }

    uint32_t curr = ipriv->cluster;
    uint32_t idx = 1;
    while (curr >= 2 && idx < keep_c) {
        uint32_t nxt = next_cluster_exfat(priv, curr, 0);
        if (is_eoc_cluster(nxt) || nxt < 2) break;
        curr = nxt;
        idx++;
    }

    if (curr >= 2) {
        uint32_t tail = next_cluster_exfat(priv, curr, 0);
        fat_set_entry(priv, curr, 0xFFFFFFFFU);
        if (!is_eoc_cluster(tail) && tail >= 2) {
            uint32_t rem_c = (old_clusters > keep_c) ? (old_clusters - keep_c) : 0;
            exfat_free_chain_bounded(inode->sb, tail, 0, rem_c);
        }
    }

    ipriv->size = size;
    inode->i_size = size;
    inode->i_blocks = keep_c;
    exfat_update_stream_meta(inode->sb, ipriv);
    return 0;
}

static int exfat_file_open(vfs_inode_t* inode, vfs_file_t* file) {
    (void)inode;
    if (!file) return -1;
    file->f_pos = 0;
    return 0;
}

static int exfat_file_close(vfs_file_t* file) {
    (void)file;
    return 0;
}

static int exfat_file_lseek(vfs_file_t* file, uint32_t offset, int whence) {
    if (!file || !file->f_inode) return -1;
    uint32_t sz = file->f_inode->i_size;
    uint32_t new_pos = file->f_pos;

    if (whence == 0) {
        new_pos = offset;
    } else if (whence == 1) {
        new_pos = file->f_pos + offset;
    } else if (whence == 2) {
        new_pos = sz + offset;
    } else {
        return -1;
    }

    file->f_pos = new_pos;
    return 0;
}

static int exfat_file_read(vfs_file_t* file, void* buf, uint32_t size, uint32_t* bytes_read) {
    if (!file || !buf || !bytes_read || !file->f_inode) return -1;
    *bytes_read = 0;

    vfs_inode_t* inode = file->f_inode;
    exfat_inode_priv_t* ipriv = (exfat_inode_priv_t*)inode->private_data;
    exfat_sb_priv_t* priv = (exfat_sb_priv_t*)inode->sb->private_data;

    if (file->f_pos >= inode->i_size || size == 0 || ipriv->cluster < 2) {
        return 0;
    }

    uint32_t to_read = size;
    if (file->f_pos + to_read > inode->i_size) {
        to_read = inode->i_size - file->f_pos;
    }

    uint32_t csize = priv->cluster_size;
    uint32_t cluster_idx = file->f_pos / csize;
    uint32_t cluster_off = file->f_pos % csize;

    uint32_t curr = chain_walk_clusters(priv, ipriv->cluster, ipriv->no_fat_chain, cluster_idx);
    if (curr < 2) return -1;

    uint32_t done = 0;
    uint8_t* dst = (uint8_t*)buf;

    while (done < to_read) {
        if (curr < 2 || curr >= priv->total_clusters + 2) break;

        uint32_t rem = to_read - done;
        if (cluster_off == 0 && rem >= csize) {
            uint32_t run_start = curr;
            uint32_t run_clusters = 1;
            uint32_t max_whole = rem / csize;
            uint32_t nxt = next_cluster_exfat(priv, curr, ipriv->no_fat_chain);

            while (run_clusters < max_whole &&
                   !is_eoc_cluster(nxt) && nxt == curr + 1 &&
                   nxt < priv->total_clusters + 2) {
                run_clusters++;
                curr = nxt;
                nxt = next_cluster_exfat(priv, curr, ipriv->no_fat_chain);
            }

            uint64_t lba = cluster_to_lba(priv, run_start);
            uint32_t sec_cnt = run_clusters * priv->sectors_per_cluster;
            if (read_disk_sectors(priv, lba, sec_cnt, dst + done) != 0) return -1;

            done += run_clusters * csize;
            curr = nxt;
        } else {
            if (read_cluster_buf(priv, curr, priv->cluster_buf) != 0) return -1;

            uint32_t avail = csize - cluster_off;
            uint32_t chunk = rem;
            if (chunk > avail) chunk = avail;

            memcpy(dst + done, priv->cluster_buf + cluster_off, chunk);
            done += chunk;
            cluster_off = 0;
            curr = next_cluster_exfat(priv, curr, ipriv->no_fat_chain);
        }
    }

    file->f_pos += done;
    *bytes_read = done;
    return 0;
}

static int exfat_file_write(vfs_file_t* file, const void* buf, uint32_t size, uint32_t* bytes_written) {
    if (!file || !buf || !bytes_written || !file->f_inode) return -1;
    *bytes_written = 0;

    vfs_inode_t* inode = file->f_inode;
    exfat_inode_priv_t* ipriv = (exfat_inode_priv_t*)inode->private_data;
    exfat_sb_priv_t* priv = (exfat_sb_priv_t*)inode->sb->private_data;

    if (size == 0) return 0;

    if (file->f_flags & FS_O_APPEND) {
        file->f_pos = inode->i_size;
    }

    uint32_t csize = priv->cluster_size;
    uint32_t cluster_idx = file->f_pos / csize;
    uint32_t cluster_off = file->f_pos % csize;

    if (ipriv->cluster < 2) {
        ipriv->no_fat_chain = 0;
        uint32_t first_c = exfat_alloc_cluster(inode->sb, 0, 0, &ipriv->no_fat_chain);
        if (first_c < 2) return -1;
        ipriv->cluster = first_c;
    }

    uint32_t curr = ipriv->cluster;
    for (uint32_t i = 0; i < cluster_idx; i++) {
        uint32_t nxt = next_cluster_exfat(priv, curr, ipriv->no_fat_chain);
        if (is_eoc_cluster(nxt) || nxt < 2 || nxt >= priv->total_clusters + 2) {
            nxt = exfat_alloc_cluster(inode->sb, curr, ipriv->size, &ipriv->no_fat_chain);
            if (nxt < 2) return -1;
        }
        curr = nxt;
    }

    uint32_t done = 0;
    const uint8_t* src = (const uint8_t*)buf;

    while (done < size) {
        if (curr < 2 || curr >= priv->total_clusters + 2) {
            curr = exfat_alloc_cluster(inode->sb, 0, 0, &ipriv->no_fat_chain);
            if (curr < 2) return -1;
        }

        uint32_t rem = size - done;
        if (cluster_off == 0 && rem >= csize) {
            if (write_cluster_buf(priv, curr, src + done) != 0) return -1;
            done += csize;
        } else {
            if (read_cluster_buf(priv, curr, priv->io_cluster_buf) != 0) return -1;

            uint32_t avail = csize - cluster_off;
            uint32_t chunk = rem;
            if (chunk > avail) chunk = avail;

            memcpy(priv->io_cluster_buf + cluster_off, src + done, chunk);
            if (write_cluster_buf(priv, curr, priv->io_cluster_buf) != 0) return -1;

            done += chunk;
            cluster_off = 0;
        }

        if (done < size) {
            uint32_t nxt = next_cluster_exfat(priv, curr, ipriv->no_fat_chain);
            if (is_eoc_cluster(nxt) || nxt < 2 || nxt >= priv->total_clusters + 2) {
                nxt = exfat_alloc_cluster(inode->sb, curr, ipriv->size, &ipriv->no_fat_chain);
                if (nxt < 2) return -1;
            }
            curr = nxt;
        }
    }

    file->f_pos += done;
    if (file->f_pos > inode->i_size) {
        inode->i_size = file->f_pos;
        ipriv->size = inode->i_size;
    }
    inode->i_blocks = (inode->i_size + csize - 1) / csize;

    exfat_update_stream_meta(inode->sb, ipriv);

    *bytes_written = done;
    return 0;
}

static int exfat_dir_open(vfs_inode_t* inode, vfs_file_t* file) {
    if (!inode || !file || !inode->private_data) return -1;
    exfat_inode_priv_t* ipriv = (exfat_inode_priv_t*)inode->private_data;
    exfat_dir_iter_t* it = (exfat_dir_iter_t*)kmalloc(sizeof(exfat_dir_iter_t));
    if (!it) return -1;
    it->dir_cluster = ipriv->cluster;
    it->no_fat_chain = ipriv->no_fat_chain;
    it->byte_offset = 0;
    file->private_data = it;
    return 0;
}

static int exfat_dir_close(vfs_file_t* file) {
    if (file && file->private_data) {
        kfree(file->private_data);
        file->private_data = NULL;
    }
    return 0;
}

static int exfat_dir_readdir(vfs_file_t* file, void* dirent_ptr, uint32_t* bytes_read) {
    if (!file || !dirent_ptr || !bytes_read || !file->f_inode || !file->private_data) return -1;
    *bytes_read = 0;

    vfs_inode_t* dir = file->f_inode;
    exfat_sb_priv_t* priv = (exfat_sb_priv_t*)dir->sb->private_data;
    exfat_dir_iter_t* it = (exfat_dir_iter_t*)file->private_data;
    struct vfs_dirent* out = (struct vfs_dirent*)dirent_ptr;

    uint32_t csize = priv->cluster_size;
    int in_set = 0;
    uint8_t expected_sec = 0;
    uint8_t seen_sec = 0;
    exfat_parsed_item_t cur_item;
    uint16_t name_u16[260];
    uint32_t name_u16_pos = 0;
    uint8_t expected_name_len = 0;
    memset(&cur_item, 0, sizeof(cur_item));
    memset(name_u16, 0, sizeof(name_u16));

    while (1) {
        uint32_t cluster_idx = it->byte_offset / csize;
        uint32_t off_in_cluster = it->byte_offset % csize;

        uint32_t curr = chain_walk_clusters(priv, it->dir_cluster, it->no_fat_chain, cluster_idx);
        if (curr < 2) return 0;

        if (read_cluster_buf(priv, curr, priv->cluster_buf) != 0) return -1;

        while (off_in_cluster + 32 <= csize) {
            const uint8_t* raw = priv->cluster_buf + off_in_cluster;
            it->byte_offset += 32;
            off_in_cluster += 32;

            uint8_t etype = raw[0];
            if (etype == EXFAT_ENTRY_EOD) return 0;

            if ((etype & 0x80U) == 0) {
                in_set = 0;
                continue;
            }

            if (etype == EXFAT_ENTRY_FILE) {
                memset(&cur_item, 0, sizeof(cur_item));
                memset(name_u16, 0, sizeof(name_u16));
                name_u16_pos = 0;
                expected_name_len = 0;
                expected_sec = raw[1];
                seen_sec = 0;
                uint16_t attr = read_le16_ptr(raw + 4);
                cur_item.is_dir = (attr & EXFAT_ATTR_DIRECTORY) ? 1 : 0;
                in_set = 1;
                continue;
            }

            if (!in_set) continue;

            if (etype == EXFAT_ENTRY_STREAM) {
                seen_sec++;
                uint8_t sflags = raw[1];
                expected_name_len = raw[3];
                cur_item.no_fat_chain = (sflags & EXFAT_STREAM_NO_FAT_CHAIN) ? 1 : 0;
                cur_item.cluster = read_le32_ptr(raw + 20);
                /* E-3: ValidDataLength (offset 8) is the logical file size;
                 * DataLength (offset 24) is the allocated size and may be
                 * larger. Reading past VDL would return uninitialized data. */
                uint64_t vdl = read_le64_ptr(raw + 8);
                cur_item.size = (vdl > 0xFFFFFFFFULL) ? 0xFFFFFFFFU : (uint32_t)vdl;
                continue;
            }

            if (etype == EXFAT_ENTRY_NAME) {
                seen_sec++;
                for (int i = 0; i < 15; i++) {
                    uint16_t ch = read_le16_ptr(raw + 2 + i * 2);
                    if (ch == 0) break;
                    if (expected_name_len > 0 && name_u16_pos >= expected_name_len) break;
                    if (name_u16_pos < 256) {
                        name_u16[name_u16_pos++] = ch;
                    }
                }

                if (seen_sec >= expected_sec) {
                    memset(out, 0, sizeof(*out));
                    utf16_to_utf8_buf(name_u16, name_u16_pos, out->d_name, sizeof(out->d_name));
                    out->d_ino = cur_item.cluster ? cur_item.cluster : 1;
                    out->d_type = cur_item.is_dir ? FS_DIRECTORY : FS_FILE;
                    out->d_namelen = (uint8_t)strlen(out->d_name);
                    *bytes_read = sizeof(*out);
                    return 0;
                }
                continue;
            }

            seen_sec++;
            if (seen_sec >= expected_sec) {
                in_set = 0;
            }
        }
    }
}

static int exfat_get_label(vfs_superblock_t* sb, char* buf, size_t size) {
    if (!sb || !sb->private_data || !buf || size == 0) return -1;
    exfat_sb_priv_t* priv = (exfat_sb_priv_t*)sb->private_data;
    buf[0] = '\0';

    uint32_t curr = priv->root_cluster;
    uint32_t hops = 0;

    while (curr >= 2 && curr < priv->total_clusters + 2 && hops < priv->total_clusters) {
        if (read_cluster_buf(priv, curr, priv->cluster_buf) != 0) return -1;

        for (uint32_t off = 0; off + 32 <= priv->cluster_size; off += 32) {
            const uint8_t* raw = priv->cluster_buf + off;
            if (raw[0] == EXFAT_ENTRY_EOD) return 0;
            if (raw[0] == EXFAT_ENTRY_LABEL) {
                uint8_t len = raw[1];
                if (len > 11) len = 11;
                uint16_t ulabel[11];
                for (uint8_t i = 0; i < len; i++) {
                    ulabel[i] = read_le16_ptr(raw + 2 + i * 2);
                }
                utf16_to_utf8_buf(ulabel, len, buf, size);
                return 0;
            }
        }

        hops++;
        uint32_t nxt = next_cluster_exfat(priv, curr, 0);
        if (is_eoc_cluster(nxt) || nxt < 2 || nxt >= priv->total_clusters + 2) break;
        curr = nxt;
    }

    return 0;
}

static int exfat_set_label(vfs_superblock_t* sb, const char* label) {
    if (!sb || !sb->private_data) return -1;
    exfat_sb_priv_t* priv = (exfat_sb_priv_t*)sb->private_data;

    uint16_t ulabel[11];
    memset(ulabel, 0, sizeof(ulabel));
    uint8_t char_len = 0;
    if (label) {
        char_len = (uint8_t)utf8_to_utf16_buf(label, ulabel, 11);
    }

    uint32_t curr = priv->root_cluster;
    uint32_t last_valid = priv->root_cluster;
    uint32_t hops = 0;
    uint32_t free_clus = 0;
    uint32_t free_off = 0;
    int has_free = 0;
    int free_was_eod = 0;

    while (curr >= 2 && curr < priv->total_clusters + 2 && hops < priv->total_clusters) {
        last_valid = curr;
        if (read_cluster_buf(priv, curr, priv->io_cluster_buf) != 0) return -1;

        for (uint32_t off = 0; off + 32 <= priv->cluster_size; off += 32) {
            uint8_t* raw = priv->io_cluster_buf + off;
            uint8_t etype = raw[0];

            if (etype == EXFAT_ENTRY_EOD) {
                if (!has_free) {
                    free_clus = curr;
                    free_off = off;
                    has_free = 1;
                    free_was_eod = 1;
                }
                goto finish_exfat_label;
            }

            if ((etype & 0x80U) == 0) {
                if (!has_free) {
                    free_clus = curr;
                    free_off = off;
                    has_free = 1;
                    free_was_eod = 0;
                }
                continue;
            }

            if (etype == EXFAT_ENTRY_LABEL) {
                memset(raw, 0, 32);
                raw[0] = EXFAT_ENTRY_LABEL;
                raw[1] = char_len;
                for (uint8_t i = 0; i < char_len; i++) {
                    write_le16_ptr(raw + 2 + i * 2, ulabel[i]);
                }
                return write_cluster_buf(priv, curr, priv->io_cluster_buf);
            }
        }

        hops++;
        uint32_t nxt = next_cluster_exfat(priv, curr, 0);
        if (is_eoc_cluster(nxt) || nxt < 2 || nxt >= priv->total_clusters + 2) break;
        curr = nxt;
    }

finish_exfat_label:
    if (has_free) {
        if (read_cluster_buf(priv, free_clus, priv->io_cluster_buf) != 0) return -1;
        uint8_t* raw = priv->io_cluster_buf + free_off;
        memset(raw, 0, 32);
        raw[0] = EXFAT_ENTRY_LABEL;
        raw[1] = char_len;
        for (uint8_t i = 0; i < char_len; i++) {
            write_le16_ptr(raw + 2 + i * 2, ulabel[i]);
        }
        if (free_was_eod && free_off + 64 <= priv->cluster_size) {
            priv->io_cluster_buf[free_off + 32] = EXFAT_ENTRY_EOD;
        }
        return write_cluster_buf(priv, free_clus, priv->io_cluster_buf);
    }

    uint8_t root_no_fat = 0;
    uint32_t new_c = exfat_alloc_cluster(sb, last_valid, 0, &root_no_fat);
    if (new_c < 2) return -1;

    memset(priv->io_cluster_buf, 0, priv->cluster_size);
    priv->io_cluster_buf[0] = EXFAT_ENTRY_LABEL;
    priv->io_cluster_buf[1] = char_len;
    for (uint8_t i = 0; i < char_len; i++) {
        write_le16_ptr(priv->io_cluster_buf + 2 + i * 2, ulabel[i]);
    }
    if (priv->cluster_size >= 64) {
        priv->io_cluster_buf[32] = EXFAT_ENTRY_EOD;
    }
    return write_cluster_buf(priv, new_c, priv->io_cluster_buf);
}

static int exfat_sb_sync(vfs_superblock_t* sb) {
    if (!sb || !sb->private_data) return 0;
    exfat_sb_priv_t* priv = (exfat_sb_priv_t*)sb->private_data;
    bitmap_flush(priv);
    exfat_sync_percent_in_use(sb, priv);
    if (!sb->s_disk || !sb->s_disk->flush) return 0;
    return sb->s_disk->flush(sb->s_disk);
}

static void exfat_sb_put_super(vfs_superblock_t* sb) {
    if (!sb || !sb->private_data) return;
    exfat_sb_priv_t* priv = (exfat_sb_priv_t*)sb->private_data;
    bitmap_flush(priv);
    exfat_sync_percent_in_use(sb, priv);

    /* E-5: on a clean unmount, clear the VolumeDirty bit we set at mount. */
    if (priv->mounted_rw && read_disk_sectors(priv, priv->part_lba, 1, priv->sector_buf) == 0) {
        uint16_t vf = read_le16_ptr(priv->sector_buf + 106);
        if (vf & 0x0002U) {
            vf &= (uint16_t)(~0x0002U);
            write_le16_ptr(priv->sector_buf + 106, vf);
            write_disk_sectors(priv, priv->part_lba, 1, priv->sector_buf);
        }
    }

    if (priv->upcase_table) kfree(priv->upcase_table);          /* E-1/E-2 */
    if (priv->sector_buf) kfree(priv->sector_buf);
    if (priv->fat_cache_buf) kfree(priv->fat_cache_buf);
    if (priv->cluster_buf) kfree(priv->cluster_buf);
    if (priv->io_cluster_buf) kfree(priv->io_cluster_buf);
    if (priv->meta_cluster_buf) kfree(priv->meta_cluster_buf);
    if (priv->zero_cluster_buf) kfree(priv->zero_cluster_buf);
    kfree(priv);
    sb->private_data = NULL;
}

static vfs_file_operations_t exfat_file_ops = {
    .open = exfat_file_open,
    .read = exfat_file_read,
    .write = exfat_file_write,
    .lseek = exfat_file_lseek,
    .close = exfat_file_close,
    .readdir = NULL,
};

static vfs_file_operations_t exfat_dir_ops = {
    .open = exfat_dir_open,
    .read = NULL,
    .write = NULL,
    .lseek = NULL,
    .close = exfat_dir_close,
    .readdir = exfat_dir_readdir,
};

static vfs_inode_operations_t exfat_dir_iops = {
    .lookup = exfat_iops_lookup,
    .create = exfat_iops_create,
    .mkdir = exfat_iops_mkdir,
    .rmdir = exfat_iops_rmdir,
    .unlink = exfat_iops_unlink,
    .link = exfat_iops_link,
    .rename = exfat_iops_rename,
    .truncate = NULL,
};

static vfs_inode_operations_t exfat_file_iops = {
    .lookup = NULL,
    .create = NULL,
    .mkdir = NULL,
    .rmdir = NULL,
    .unlink = NULL,
    .link = NULL,
    .rename = NULL,
    .truncate = exfat_iops_truncate,
};

static vfs_superblock_operations_t exfat_sb_ops = {
    .read_inode = NULL,
    .write_inode = NULL,
    .sync = exfat_sb_sync,
    .put_super = exfat_sb_put_super,
    .get_label = exfat_get_label,
    .set_label = exfat_set_label,
};

static int is_valid_exfat_boot(const uint8_t sec[512]) {
    if (sec[510] != 0x55 || sec[511] != 0xAA) return 0;
    /* OEM name is informational per spec; kept as a fast secondary check. The
     * real identification is the boot signature plus geometric cross-checks. */
    if (memcmp(sec + 3, "EXFAT   ", 8) != 0) return 0;

    uint8_t bps_shift = sec[108];
    uint8_t spc_shift = sec[109];
    uint8_t nfats = sec[110];
    uint32_t fat_off = read_le32_ptr(sec + 80);
    uint32_t fat_len = read_le32_ptr(sec + 84);
    uint32_t heap_off = read_le32_ptr(sec + 88);
    uint32_t clus_cnt = read_le32_ptr(sec + 92);
    uint32_t root_c = read_le32_ptr(sec + 96);
    uint64_t vol_len = read_le64_ptr(sec + 72);

    if (bps_shift < 9 || bps_shift > 12) return 0;
    if (spc_shift > 25 - bps_shift) return 0;
    if (nfats == 0 || nfats > 2) return 0;
    if (heap_off == 0 || clus_cnt == 0 || root_c < 2 || root_c >= clus_cnt + 2) return 0;
    if (vol_len != 0 && (uint64_t)heap_off + ((uint64_t)clus_cnt << spc_shift) > vol_len) return 0;

    /* E-6: cross-validate FAT/heap layout so a corrupt boot sector cannot let
     * mount succeed with an inconsistent geometry. */
    if (fat_off == 0 || fat_len == 0) return 0;
    if ((uint64_t)fat_off + (uint64_t)fat_len > (uint64_t)heap_off) return 0;

    return 1;
}

static void exfat_locate_bitmap(exfat_sb_priv_t* priv) {
    if (!priv || priv->root_cluster < 2) return;
    uint32_t curr = priv->root_cluster;
    uint32_t hops = 0;

    while (curr >= 2 && curr < priv->total_clusters + 2 && hops < priv->total_clusters) {
        if (read_cluster_buf(priv, curr, priv->cluster_buf) != 0) break;
        for (uint32_t off = 0; off + 32 <= priv->cluster_size; off += 32) {
            const uint8_t* raw = priv->cluster_buf + off;
            if (raw[0] == EXFAT_ENTRY_EOD) return;
            if (raw[0] == EXFAT_ENTRY_BITMAP) {
                uint8_t bflags = raw[1];
                priv->bitmap_no_fat = (bflags & 0x01U) ? 1 : 0;
                priv->bitmap_cluster = read_le32_ptr(raw + 20);
                uint64_t bsz = read_le64_ptr(raw + 24);
                priv->bitmap_size = (bsz > 0xFFFFFFFFULL) ? 0xFFFFFFFFU : (uint32_t)bsz;
                return;
            }
        }
        hops++;
        uint32_t nxt = next_cluster_exfat(priv, curr, 0);
        if (is_eoc_cluster(nxt) || nxt < 2 || nxt >= priv->total_clusters + 2) break;
        curr = nxt;
    }
}

/* E-1/E-2: load the Up-case Table (root directory entry 0x82) into memory.
 * The exFAT spec mandates this table; it defines the case folding used for
 * NameHash computation and case-insensitive name matching. We load the full
 * table (capped at 128 KiB / 65536 entries); if it is absent on a minimal
 * volume, exfat_upcase_cp falls back to the hardcoded fold. */
static void exfat_locate_upcase_table(exfat_sb_priv_t* priv) {
    if (!priv || priv->root_cluster < 2) return;
    uint32_t curr = priv->root_cluster;
    uint32_t hops = 0;
    uint32_t up_clus = 0;
    uint64_t up_len = 0;

    while (curr >= 2 && curr < priv->total_clusters + 2 && hops < priv->total_clusters) {
        if (read_cluster_buf(priv, curr, priv->cluster_buf) != 0) break;
        for (uint32_t off = 0; off + 32 <= priv->cluster_size; off += 32) {
            const uint8_t* raw = priv->cluster_buf + off;
            if (raw[0] == EXFAT_ENTRY_EOD) { curr = 0; goto up_done; }
            if (raw[0] == EXFAT_ENTRY_UPCASE) {
                up_clus = read_le32_ptr(raw + 20);
                up_len = read_le64_ptr(raw + 24);
                goto up_done;
            }
        }
        hops++;
        uint32_t nxt = next_cluster_exfat(priv, curr, 0);
        if (is_eoc_cluster(nxt) || nxt < 2 || nxt >= priv->total_clusters + 2) break;
        curr = nxt;
    }
up_done:
    if (up_clus < 2 || up_len == 0) return;
    if (up_len > 0x40000ULL) up_len = 0x40000ULL;   /* cap 128 KiB */
    uint32_t entries = (uint32_t)(up_len / 2);
    if (entries == 0) return;
    uint16_t* tbl = (uint16_t*)kmalloc((size_t)entries * 2);
    if (!tbl) return;

    uint32_t read_bytes = 0;
    uint32_t c = up_clus;
    uint32_t hh = 0;
    uint32_t want_total = entries * 2;
    while (read_bytes < want_total && c >= 2 &&
           c < priv->total_clusters + 2 && hh < priv->total_clusters) {
        if (read_cluster_buf(priv, c, priv->io_cluster_buf) != 0) { kfree(tbl); return; }
        uint32_t want = want_total - read_bytes;
        if (want > priv->cluster_size) want = priv->cluster_size;
        memcpy((uint8_t*)tbl + read_bytes, priv->io_cluster_buf, want);
        read_bytes += want;
        hh++;
        uint32_t nxt = next_cluster_exfat(priv, c, 0);
        if (is_eoc_cluster(nxt) || nxt < 2 || nxt >= priv->total_clusters + 2) break;
        c = nxt;
    }

    /* byte-swap LE -> host in place (no-op on little-endian, correct on BE) */
    uint8_t* bytes = (uint8_t*)tbl;
    for (uint32_t i = 0; i < entries; i++) {
        tbl[i] = (uint16_t)((uint16_t)bytes[i * 2] | ((uint16_t)bytes[i * 2 + 1] << 8));
    }

    priv->upcase_table = tbl;
    priv->upcase_table_len = entries;
    priv->upcase_loaded = 1;
}

static uint32_t exfat_count_free_clusters(exfat_sb_priv_t* priv) {
    if (priv->bitmap_cluster >= 2 && priv->total_clusters > 0) {
        uint32_t max_bits = priv->total_clusters;
        uint32_t max_bytes = (max_bits + 7U) / 8U;
        if (priv->bitmap_size > 0 && priv->bitmap_size < max_bytes) {
            max_bytes = priv->bitmap_size;
        }

        uint32_t used = 0;
        uint32_t byte_idx = 0;
        uint32_t b_clus = priv->bitmap_cluster;
        uint32_t hops = 0;
        int hint_found = 0;

        while (byte_idx < max_bytes && b_clus >= 2 &&
               b_clus < priv->total_clusters + 2 && hops < priv->total_clusters) {
            if (read_cluster_buf(priv, b_clus, priv->meta_cluster_buf) != 0) break;

            uint32_t chunk = priv->cluster_size;
            if (byte_idx + chunk > max_bytes) chunk = max_bytes - byte_idx;

            for (uint32_t i = 0; i < chunk; i++) {
                uint8_t b = priv->meta_cluster_buf[i];
                uint32_t base_cluster = 2U + (byte_idx + i) * 8U;

                for (uint32_t bit = 0; bit < 8U; bit++) {
                    uint32_t c = base_cluster + bit;
                    if (c >= priv->total_clusters + 2) break;
                    if (b & (1U << bit)) {
                        used++;
                    } else if (!hint_found) {
                        priv->next_free_hint = c;
                        hint_found = 1;
                    }
                }
            }

            byte_idx += chunk;
            hops++;
            uint32_t nxt = next_cluster_exfat(priv, b_clus, priv->bitmap_no_fat);
            if (is_eoc_cluster(nxt) || nxt < 2 || nxt >= priv->total_clusters + 2) break;
            b_clus = nxt;
        }

        priv->cached_bitmap_clus = 0;
        return (priv->total_clusters >= used) ? (priv->total_clusters - used) : 0;
    }

    uint32_t used_est = (priv->percent_in_use <= 100)
                            ? (priv->total_clusters * priv->percent_in_use) / 100U
                            : 0U;
    return (priv->total_clusters >= used_est) ? (priv->total_clusters - used_est) : 0U;
}

int exfat_mount(disk_t* disk, vfs_superblock_t** out_sb) {
    if (!disk || !out_sb || !disk->read) return -1;

    uint8_t sec[512];
    uint64_t chosen_lba = 0;
    uint64_t chosen_sectors = disk->sectors;
    int found_boot = 0;

    for (int p = 0; p < disk->partition_count; p++) {
        uint8_t ptype = disk->partitions[p].type;
        if (ptype == 0x07 || ptype == 0x0B || ptype == 0x0C || disk->partitions[p].is_gpt) {
            uint64_t plba = disk->partitions[p].start_lba;
            if (disk->read(disk, plba, 1, sec) == 0 && is_valid_exfat_boot(sec)) {
                chosen_lba = plba;
                chosen_sectors = disk->partitions[p].sector_count
                                   ? disk->partitions[p].sector_count
                                   : read_le64_ptr(sec + 72);
                found_boot = 1;
                break;
            }
        }
    }

    if (!found_boot) {
        if (disk->read(disk, 0, 1, sec) == 0 && is_valid_exfat_boot(sec)) {
            chosen_lba = 0;
            chosen_sectors = disk->sectors ? disk->sectors : read_le64_ptr(sec + 72);
            found_boot = 1;
        }
    }

    if (!found_boot) return -1;

    exfat_sb_priv_t* priv = (exfat_sb_priv_t*)kmalloc(sizeof(exfat_sb_priv_t));
    vfs_superblock_t* sb = (vfs_superblock_t*)kmalloc(sizeof(vfs_superblock_t));
    if (!priv || !sb) {
        if (priv) kfree(priv);
        if (sb) kfree(sb);
        return -1;
    }

    memset(priv, 0, sizeof(*priv));
    memset(sb, 0, sizeof(*sb));

    uint8_t bps_shift = sec[108];
    uint8_t spc_shift = sec[109];

    priv->disk = disk;
    priv->part_lba = chosen_lba;
    priv->part_sectors = chosen_sectors;
    priv->bytes_per_sector = 1U << bps_shift;
    priv->sectors_per_cluster = 1U << spc_shift;
    priv->cluster_size = priv->bytes_per_sector * priv->sectors_per_cluster;
    priv->num_fats = sec[110];
    priv->fat_start_lba = read_le32_ptr(sec + 80);
    priv->fat_size_sectors = read_le32_ptr(sec + 84);
    priv->data_start_lba = read_le32_ptr(sec + 88);
    priv->total_clusters = read_le32_ptr(sec + 92);
    priv->root_cluster = read_le32_ptr(sec + 96);
    priv->percent_in_use = sec[112];
    priv->volume_flags = read_le16_ptr(sec + 106);   /* E-5 */
    priv->next_free_hint = 2;
    priv->fat_cache_sec = 0xFFFFFFFFU;

    priv->sector_buf = (uint8_t*)kmalloc(priv->bytes_per_sector);
    priv->fat_cache_buf = (uint8_t*)kmalloc(priv->bytes_per_sector);
    priv->cluster_buf = (uint8_t*)kmalloc(priv->cluster_size);
    priv->io_cluster_buf = (uint8_t*)kmalloc(priv->cluster_size);
    priv->meta_cluster_buf = (uint8_t*)kmalloc(priv->cluster_size);
    priv->zero_cluster_buf = (uint8_t*)kmalloc(priv->cluster_size);   /* E-11/zero */
    if (!priv->sector_buf || !priv->fat_cache_buf ||
        !priv->cluster_buf || !priv->io_cluster_buf || !priv->meta_cluster_buf ||
        !priv->zero_cluster_buf) {
        exfat_sb_put_super(sb);
        kfree(sb);
        return -1;
    }

    exfat_locate_bitmap(priv);
    exfat_locate_upcase_table(priv);   /* E-1/E-2 */
    uint32_t free_c = exfat_count_free_clusters(priv);

    /* E-5: mark the volume dirty while mounted for write so a crash leaves a
     * signal for the next fsck / Windows chkdsk. We always mount RW here. */
    if (read_disk_sectors(priv, priv->part_lba, 1, priv->sector_buf) == 0) {
        uint16_t vf = read_le16_ptr(priv->sector_buf + 106);
        if (!(vf & 0x0002U)) {
            vf |= 0x0002U;
            write_le16_ptr(priv->sector_buf + 106, vf);
            write_disk_sectors(priv, priv->part_lba, 1, priv->sector_buf);
        }
        priv->volume_flags = vf;
        priv->mounted_rw = 1;
    }

    sb->s_magic = 0x45584641U;
    sb->s_blocksize = priv->cluster_size;
    sb->s_blocks = priv->total_clusters;
    sb->s_inodes = priv->total_clusters;
    sb->s_free_blocks = free_c;
    sb->s_free_inodes = free_c;
    sb->s_disk = disk;
    sb->private_data = priv;
    sb->sops = &exfat_sb_ops;

    vfs_inode_t* root = exfat_new_inode(
        sb, priv->root_cluster, 0, 0, 0, 0, 0, 0, 1, 1, 0, "/"
    );
    if (!root) {
        exfat_sb_put_super(sb);
        kfree(sb);
        return -1;
    }

    sb->s_root = root;
    exfat_get_label(sb, sb->s_label, sizeof(sb->s_label));
    *out_sb = sb;
    return 0;
}

static vfs_filesystem_t exfat_fs = {
    .name = "exfat",
    .magic = 0x45584641U,
    .mount = exfat_mount,
};

int exfat_init(void) {
    return vfs_register_fs(&exfat_fs);
}