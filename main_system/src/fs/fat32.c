#include "fs/fat32.h"
#include "kernel/memory.h"
#include "drivers/serial.h"
#include "lib/string.h"
#include <stddef.h>
#include <stdio.h>

typedef struct __attribute__((packed)) {
    uint8_t  jmp_boot[3];
    uint8_t  oem_name[8];
    uint16_t bytes_per_sector;
    uint8_t  sectors_per_cluster;
    uint16_t reserved_sector_count;
    uint8_t  num_fats;
    uint16_t root_entry_count;
    uint16_t total_sectors_16;
    uint8_t  media_type;
    uint16_t fat_size_16;
    uint16_t sectors_per_track;
    uint16_t num_heads;
    uint32_t hidden_sectors;
    uint32_t total_sectors_32;

    uint32_t fat_size_32;
    uint16_t ext_flags;
    uint16_t fs_version;
    uint32_t root_cluster;
    uint16_t fs_info;
    uint16_t backup_boot_sector;
    uint8_t  reserved[12];
    uint8_t  drive_number;
    uint8_t  reserved1;
    uint8_t  boot_sig;
    uint32_t volume_id;
    uint8_t  volume_label[11];
    uint8_t  fs_type[8];
} fat32_bpb_t;

typedef struct __attribute__((packed)) {
    uint8_t  name[11];
    uint8_t  attr;
    uint8_t  nt_res;
    uint8_t  crt_time_tenth;
    uint16_t crt_time;
    uint16_t crt_date;
    uint16_t lst_acc_date;
    uint16_t fst_clus_hi;
    uint16_t wrt_time;
    uint16_t wrt_date;
    uint16_t fst_clus_lo;
    uint32_t file_size;
} fat32_dirent_raw_t;

typedef struct __attribute__((packed)) {
    uint8_t  order;
    uint16_t name1[5];
    uint8_t  attr;
    uint8_t  type;
    uint8_t  checksum;
    uint16_t name2[6];
    uint16_t fst_clus_lo;
    uint16_t name3[2];
} fat32_lfn_raw_t;

typedef struct {
    disk_t*  disk;
    uint64_t part_lba;
    uint64_t part_sectors;

    uint32_t bytes_per_sector;
    uint32_t sectors_per_cluster;
    uint32_t cluster_size;
    uint32_t reserved_sectors;
    uint32_t num_fats;
    uint32_t fat_size_sectors;
    uint32_t fat_start_lba;
    uint32_t data_start_lba;
    uint32_t total_clusters;
    uint32_t root_cluster;
    uint32_t fsinfo_lba;
    uint32_t next_free_hint;

    uint8_t* sector_buf;
    uint8_t* fat_cache_buf;
    uint32_t fat_cache_sec;
    uint8_t* cluster_buf;
    uint8_t* io_cluster_buf;
    uint8_t* zero_cluster_buf;   /* F-11: dedicated zeroing buffer, not shared with io */
} fat32_sb_priv_t;

typedef struct {
    uint32_t cluster;
    uint32_t parent_cluster;
    uint32_t entry_cluster;
    uint32_t entry_offset;
    uint8_t  is_dir;
    uint8_t  is_root;
    char     name[256];
} fat32_inode_priv_t;

typedef struct {
    uint32_t dir_cluster;
    uint32_t byte_offset;
} fat32_dir_iter_t;

static uint32_t next_synthetic_ino = 100000;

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

static void write_le32_ptr(uint8_t* p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFF);
    p[1] = (uint8_t)((v >> 8) & 0xFF);
    p[2] = (uint8_t)((v >> 16) & 0xFF);
    p[3] = (uint8_t)((v >> 24) & 0xFF);
}

static void write_le16_ptr(uint8_t* p, uint16_t v) {
    p[0] = (uint8_t)(v & 0xFF);
    p[1] = (uint8_t)((v >> 8) & 0xFF);
}

static uint32_t utf8_decode_one(const char* s, size_t* advance) {
    const uint8_t* p = (const uint8_t*)s;
    if (!p || p[0] == 0) {
        if (advance) *advance = 0;
        return 0;
    }

    if (p[0] < 0x80) {
        if (advance) *advance = 1;
        return (uint32_t)p[0];
    }

    if ((p[0] & 0xE0) == 0xC0 && (p[1] & 0xC0) == 0x80) {
        uint32_t cp = ((uint32_t)(p[0] & 0x1F) << 6) |
                      (uint32_t)(p[1] & 0x3F);
        if (cp >= 0x80) {
            if (advance) *advance = 2;
            return cp;
        }
    }

    if ((p[0] & 0xF0) == 0xE0 && (p[1] & 0xC0) == 0x80 && (p[2] & 0xC0) == 0x80) {
        uint32_t cp = ((uint32_t)(p[0] & 0x0F) << 12) |
                      ((uint32_t)(p[1] & 0x3F) << 6) |
                      (uint32_t)(p[2] & 0x3F);
        if (cp >= 0x800 && !(cp >= 0xD800 && cp <= 0xDFFF)) {
            if (advance) *advance = 3;
            return cp;
        }
    }

    if ((p[0] & 0xF8) == 0xF0 && (p[1] & 0xC0) == 0x80 &&
        (p[2] & 0xC0) == 0x80 && (p[3] & 0xC0) == 0x80) {
        uint32_t cp = ((uint32_t)(p[0] & 0x07) << 18) |
                      ((uint32_t)(p[1] & 0x3F) << 12) |
                      ((uint32_t)(p[2] & 0x3F) << 6) |
                      (uint32_t)(p[3] & 0x3F);
        if (cp >= 0x10000 && cp <= 0x10FFFF) {
            if (advance) *advance = 4;
            return cp;
        }
    }

    if (advance) *advance = 1;
    return 0xFFFD;
}

static size_t utf8_to_utf16_buf(const char* utf8, uint16_t* dst, size_t max_u16) {
    if (!utf8 || !dst || max_u16 == 0) return 0;
    size_t pos = 0;
    size_t count = 0;

    while (utf8[pos] != '\0' && count < max_u16) {
        size_t adv = 0;
        uint32_t cp = utf8_decode_one(utf8 + pos, &adv);
        if (adv == 0 || cp == 0) break;
        pos += adv;

        if (cp <= 0xFFFF) {
            if (cp >= 0xD800 && cp <= 0xDFFF) cp = (uint32_t)'_';
            dst[count++] = (uint16_t)cp;
        } else if (cp <= 0x10FFFF) {
            if (count + 2 > max_u16) break;
            uint32_t v = cp - 0x10000;
            dst[count++] = (uint16_t)(0xD800 + ((v >> 10) & 0x3FF));
            dst[count++] = (uint16_t)(0xDC00 + (v & 0x3FF));
        }
    }

    return count;
}

static size_t utf16_to_utf8_buf(const uint16_t* src, size_t src_len, char* dst, size_t dst_cap) {
    if (!dst || dst_cap == 0) return 0;
    size_t out_pos = 0;
    size_t i = 0;

    while (i < src_len && out_pos + 1 < dst_cap) {
        uint16_t w1 = src[i];
        if (w1 == 0x0000 || w1 == 0xFFFF) break;

        uint32_t cp = w1;
        size_t step = 1;

        if (w1 >= 0xD800 && w1 <= 0xDBFF) {
            if (i + 1 < src_len && src[i + 1] >= 0xDC00 && src[i + 1] <= 0xDFFF) {
                uint16_t w2 = src[i + 1];
                cp = 0x10000 + ((((uint32_t)(w1 - 0xD800)) << 10) | (uint32_t)(w2 - 0xDC00));
                step = 2;
            } else {
                cp = 0xFFFD;
            }
        } else if (w1 >= 0xDC00 && w1 <= 0xDFFF) {
            cp = 0xFFFD;
        }

        if (cp < 0x80) {
            if (out_pos + 1 >= dst_cap) break;
            dst[out_pos++] = (char)cp;
        } else if (cp < 0x800) {
            if (out_pos + 2 >= dst_cap) break;
            dst[out_pos++] = (char)(0xC0 | ((cp >> 6) & 0x1F));
            dst[out_pos++] = (char)(0x80 | (cp & 0x3F));
        } else if (cp <= 0xFFFF) {
            if (out_pos + 3 >= dst_cap) break;
            dst[out_pos++] = (char)(0xE0 | ((cp >> 12) & 0x0F));
            dst[out_pos++] = (char)(0x80 | ((cp >> 6) & 0x3F));
            dst[out_pos++] = (char)(0x80 | (cp & 0x3F));
        } else {
            if (out_pos + 4 >= dst_cap) break;
            dst[out_pos++] = (char)(0xF0 | ((cp >> 18) & 0x07));
            dst[out_pos++] = (char)(0x80 | ((cp >> 12) & 0x3F));
            dst[out_pos++] = (char)(0x80 | ((cp >> 6) & 0x3F));
            dst[out_pos++] = (char)(0x80 | (cp & 0x3F));
        }

        i += step;
    }

    dst[out_pos] = '\0';
    return out_pos;
}

static uint32_t cp_to_lower(uint32_t cp) {
    if (cp >= 'A' && cp <= 'Z') return cp - 'A' + 'a';
    if (cp >= 0x0410 && cp <= 0x042F) return cp + 0x020; // А..Я -> а..я
    if (cp == 0x0401) return 0x0451; // Ё -> ё
    return cp;
}

static uint32_t cp_to_upper(uint32_t cp) {
    if (cp >= 'a' && cp <= 'z') return cp - 'a' + 'A';
    if (cp >= 0x0430 && cp <= 0x044F) return cp - 0x020; // а..я -> А..Я
    if (cp == 0x0451) return 0x0401; // ё -> Ё
    return cp;
}

static uint64_t cluster_to_lba(const fat32_sb_priv_t* priv, uint32_t cluster) {
    return priv->part_lba + priv->data_start_lba +
           (uint64_t)(cluster - 2) * priv->sectors_per_cluster;
}

static int read_disk_sectors(fat32_sb_priv_t* priv, uint64_t abs_lba, uint32_t count, void* buf) {
    if (!priv || !priv->disk || !priv->disk->read) return -1;
    return priv->disk->read(priv->disk, abs_lba, count, buf);
}

static int write_disk_sectors(fat32_sb_priv_t* priv, uint64_t abs_lba, uint32_t count, const void* buf) {
    if (!priv || !priv->disk || !priv->disk->write) return -1;
    return priv->disk->write(priv->disk, abs_lba, count, (void*)buf);
}

static int read_cluster_to(fat32_sb_priv_t* priv, uint32_t cluster, void* buf) {
    if (cluster < 2 || cluster >= priv->total_clusters + 2) return -1;
    uint64_t lba = cluster_to_lba(priv, cluster);
    return read_disk_sectors(priv, lba, priv->sectors_per_cluster, buf);
}

static int write_cluster_from(fat32_sb_priv_t* priv, uint32_t cluster, const void* buf) {
    if (cluster < 2 || cluster >= priv->total_clusters + 2) return -1;
    uint64_t lba = cluster_to_lba(priv, cluster);
    return write_disk_sectors(priv, lba, priv->sectors_per_cluster, buf);
}

static void fsinfo_sync_state(fat32_sb_priv_t* priv, uint32_t free_clusters) {
    if (!priv || !priv->sector_buf || priv->fsinfo_lba == 0 || priv->fsinfo_lba == 0xFFFF) {
        return;
    }
    uint64_t lba = priv->part_lba + priv->fsinfo_lba;

    int sigs_ok = 0;
    if (read_disk_sectors(priv, lba, 1, priv->sector_buf) == 0) {
        if (read_le32_ptr(priv->sector_buf + 0) == 0x41615252U &&
            read_le32_ptr(priv->sector_buf + 484) == 0x61417272U &&
            read_le32_ptr(priv->sector_buf + 508) == 0xAA550000U) {
            sigs_ok = 1;
        }
    }

    if (!sigs_ok) {
        /* F-6: FSInfo signatures missing or corrupt — rebuild the sector from
         * scratch so the on-disk free count does not silently go stale and
         * chkdsk / Windows see a consistent FSInfo structure. */
        memset(priv->sector_buf, 0, priv->bytes_per_sector);
        write_le32_ptr(priv->sector_buf + 0,   0x41615252U);
        write_le32_ptr(priv->sector_buf + 484, 0x61417272U);
        write_le32_ptr(priv->sector_buf + 508, 0xAA550000U);
    }

    write_le32_ptr(priv->sector_buf + 488, free_clusters);
    if (priv->next_free_hint >= 2 && priv->next_free_hint < priv->total_clusters + 2) {
        write_le32_ptr(priv->sector_buf + 492, priv->next_free_hint);
    }
    write_disk_sectors(priv, lba, 1, priv->sector_buf);
}

static uint32_t fat_get_entry(fat32_sb_priv_t* priv, uint32_t cluster) {
    if (!priv || cluster < 2) return FAT32_CLUSTER_EOC;
    uint32_t fat_offset = cluster * 4;
    uint32_t fat_sec = fat_offset / priv->bytes_per_sector;
    uint32_t sec_off = fat_offset % priv->bytes_per_sector;

    if (fat_sec >= priv->fat_size_sectors) return FAT32_CLUSTER_EOC;

    if (priv->fat_cache_buf && priv->fat_cache_sec == fat_sec) {
        return read_le32_ptr(priv->fat_cache_buf + sec_off) & FAT32_CLUSTER_MASK;
    }

    /* F-3: try FAT copy 0 first; on I/O failure fall back to copies 1..num_fats-1
     * so a single bad sector in one FAT does not lose the cluster chain. */
    uint8_t* target = priv->fat_cache_buf ? priv->fat_cache_buf : priv->sector_buf;
    int got = -1;
    for (uint32_t f = 0; f < priv->num_fats; f++) {
        uint64_t lba = priv->part_lba + priv->fat_start_lba +
                       (uint64_t)f * priv->fat_size_sectors + fat_sec;
        if (read_disk_sectors(priv, lba, 1, target) == 0) { got = (int)f; break; }
    }
    if (got < 0) {
        if (priv->fat_cache_buf) priv->fat_cache_sec = 0xFFFFFFFFU;
        return FAT32_CLUSTER_EOC;
    }

    if (priv->fat_cache_buf) {
        priv->fat_cache_sec = fat_sec;
    }

    return read_le32_ptr(target + sec_off) & FAT32_CLUSTER_MASK;
}

static int fat_set_entry(fat32_sb_priv_t* priv, uint32_t cluster, uint32_t val) {
    if (!priv || cluster < 2) return -1;
    uint32_t fat_offset = cluster * 4;
    uint32_t fat_sec = fat_offset / priv->bytes_per_sector;
    uint32_t sec_off = fat_offset % priv->bytes_per_sector;

    if (fat_sec >= priv->fat_size_sectors) return -1;

    uint32_t masked_val = val & FAT32_CLUSTER_MASK;
    priv->fat_cache_sec = 0xFFFFFFFFU;

    for (uint32_t f = 0; f < priv->num_fats; f++) {
        uint64_t lba = priv->part_lba + priv->fat_start_lba +
                       (uint64_t)f * priv->fat_size_sectors + fat_sec;
        if (read_disk_sectors(priv, lba, 1, priv->sector_buf) != 0) return -1;
        uint32_t orig = read_le32_ptr(priv->sector_buf + sec_off);
        uint32_t updated = (orig & 0xF0000000U) | masked_val;
        write_le32_ptr(priv->sector_buf + sec_off, updated);
        if (write_disk_sectors(priv, lba, 1, priv->sector_buf) != 0) return -1;
    }

    return 0;
}

static uint32_t fat_alloc_cluster(vfs_superblock_t* sb, uint32_t prev_cluster) {
    fat32_sb_priv_t* priv = (fat32_sb_priv_t*)sb->private_data;
    uint32_t max_c = priv->total_clusters + 2;
    uint32_t start_c = priv->next_free_hint;
    if (start_c < 2 || start_c >= max_c) start_c = 2;

    for (uint32_t pass = 0; pass < 2; pass++) {
        uint32_t begin = (pass == 0) ? start_c : 2;
        uint32_t end = (pass == 0) ? max_c : start_c;

        for (uint32_t c = begin; c < end; c++) {
            if (fat_get_entry(priv, c) == FAT32_CLUSTER_FREE) {
                if (fat_set_entry(priv, c, 0x0FFFFFFFU) != 0) return 0;
                if (prev_cluster >= 2) {
                    if (fat_set_entry(priv, prev_cluster, c) != 0) return 0;
                }

                /* F-11: use the dedicated zero_cluster_buf so a mid-write
                 * allocation does not clobber io_cluster_buf contents a
                 * caller may still need. */
                uint8_t* zb = priv->zero_cluster_buf ? priv->zero_cluster_buf : priv->io_cluster_buf;
                memset(zb, 0, priv->cluster_size);
                if (write_cluster_from(priv, c, zb) != 0) return 0;

                priv->next_free_hint = (c + 1 < max_c) ? (c + 1) : 2;
                if (sb->s_free_blocks > 0) sb->s_free_blocks--;
                fsinfo_sync_state(priv, sb->s_free_blocks);
                return c;
            }
        }
    }

    return 0;
}

static void fat_free_chain(vfs_superblock_t* sb, uint32_t start_cluster) {
    fat32_sb_priv_t* priv = (fat32_sb_priv_t*)sb->private_data;
    uint32_t curr = start_cluster;
    uint32_t hops = 0;
    uint32_t max_c = priv->total_clusters + 2;

    /* F-2: bound by the real volume extent, not FAT32_CLUSTER_BAD, so a corrupt
     * chain cannot walk into huge garbage cluster numbers. */
    while (curr >= 2 && curr < max_c && hops < priv->total_clusters) {
        uint32_t next = fat_get_entry(priv, curr);
        if (fat_set_entry(priv, curr, FAT32_CLUSTER_FREE) == 0) {
            sb->s_free_blocks++;
            if (curr < priv->next_free_hint || priv->next_free_hint < 2) {
                priv->next_free_hint = curr;
            }
        }
        if (next >= max_c) break;   /* EOC / bad / out-of-range: stop */
        curr = next;
        hops++;
    }
    fsinfo_sync_state(priv, sb->s_free_blocks);
}

static uint8_t lfn_checksum(const uint8_t* short_name) {
    uint8_t sum = 0;
    for (int i = 0; i < 11; i++) {
        sum = (uint8_t)(((sum & 1) ? 0x80 : 0) + (sum >> 1) + short_name[i]);
    }
    return sum;
}

static void short_to_name_with_case(const uint8_t raw_name[11], uint8_t nt_res, char* out) {
    int pos = 0;
    int base_end = 8;
    while (base_end > 0 && raw_name[base_end - 1] == ' ') base_end--;

    int base_lower = (nt_res & 0x08) ? 1 : 0;
    int ext_lower  = (nt_res & 0x10) ? 1 : 0;

    for (int i = 0; i < base_end; i++) {
        char c = (char)raw_name[i];
        if (base_lower && c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
        out[pos++] = c;
    }

    int ext_end = 11;
    while (ext_end > 8 && raw_name[ext_end - 1] == ' ') ext_end--;

    if (ext_end > 8) {
        out[pos++] = '.';
        for (int i = 8; i < ext_end; i++) {
            char c = (char)raw_name[i];
            if (ext_lower && c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
            out[pos++] = c;
        }
    }

    out[pos] = '\0';
}

static void short_to_name(const uint8_t raw_name[11], char* out) {
    short_to_name_with_case(raw_name, 0x18, out);
}

static uint8_t compute_nt_res_flags(const char* name) {
    if (!name || !name[0]) return 0;
    const char* dot = strrchr(name, '.');
    size_t base_end = dot ? (size_t)(dot - name) : strlen(name);
    size_t ext_start = (dot && dot[1]) ? (size_t)((dot + 1) - name) : strlen(name);

    size_t base_chars = 0;
    int base_has_alpha = 0, base_all_lower = 1, base_all_upper = 1;
    for (size_t i = 0; i < base_end; ) {
        size_t adv = 0;
        uint32_t cp = utf8_decode_one(name + i, &adv);
        if (adv == 0 || cp == 0) break;
        i += adv;
        base_chars++;
        if (cp == ' ' || cp == '.' || cp >= 0x80) return 0;
        if (cp >= 'a' && cp <= 'z') { base_has_alpha = 1; base_all_upper = 0; }
        else if (cp >= 'A' && cp <= 'Z') { base_has_alpha = 1; base_all_lower = 0; }
    }

    size_t ext_chars = 0;
    int ext_has_alpha = 0, ext_all_lower = 1, ext_all_upper = 1;
    for (size_t i = ext_start; name[i]; ) {
        size_t adv = 0;
        uint32_t cp = utf8_decode_one(name + i, &adv);
        if (adv == 0 || cp == 0) break;
        i += adv;
        ext_chars++;
        if (cp == ' ' || cp == '.' || cp >= 0x80) return 0;
        if (cp >= 'a' && cp <= 'z') { ext_has_alpha = 1; ext_all_upper = 0; }
        else if (cp >= 'A' && cp <= 'Z') { ext_has_alpha = 1; ext_all_lower = 0; }
    }

    if (base_chars == 0 || base_chars > 8 || ext_chars > 3) return 0;
    if ((base_has_alpha && !base_all_lower && !base_all_upper) ||
        (ext_has_alpha && !ext_all_lower && !ext_all_upper)) {
        return 0;
    }

    uint8_t flags = 0;
    if (base_has_alpha && base_all_lower) flags |= 0x08;
    if (ext_has_alpha && ext_all_lower)   flags |= 0x10;
    return flags;
}

static int name_matches_ci(const char* a, const char* b) {
    size_t ia = 0, ib = 0;
    while (a[ia] != '\0' && b[ib] != '\0') {
        size_t ad_a = 0, ad_b = 0;
        uint32_t ca = cp_to_lower(utf8_decode_one(a + ia, &ad_a));
        uint32_t cb = cp_to_lower(utf8_decode_one(b + ib, &ad_b));
        if (ca != cb) return 0;
        ia += ad_a;
        ib += ad_b;
    }
    return (a[ia] == '\0' && b[ib] == '\0') ? 1 : 0;
}

static int needs_lfn(const char* name) {
    if (!name || !name[0]) return 0;
    if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0) return 0;

    const char* dot = strrchr(name, '.');
    size_t base_end = dot ? (size_t)(dot - name) : strlen(name);
    size_t ext_start = (dot && dot[1]) ? (size_t)((dot + 1) - name) : strlen(name);

    size_t base_chars = 0;
    for (size_t i = 0; i < base_end; ) {
        size_t adv = 0;
        uint32_t cp = utf8_decode_one(name + i, &adv);
        if (adv == 0 || cp == 0) break;
        i += adv;
        base_chars++;
        if (cp == ' ' || (cp >= 'a' && cp <= 'z') || (cp >= 'A' && cp <= 'Z') || cp >= 0x80) return 1;
    }

    size_t ext_chars = 0;
    for (size_t i = ext_start; name[i]; ) {
        size_t adv = 0;
        uint32_t cp = utf8_decode_one(name + i, &adv);
        if (adv == 0 || cp == 0) break;
        i += adv;
        ext_chars++;
        if (cp == ' ' || (cp >= 'a' && cp <= 'z') || (cp >= 'A' && cp <= 'Z') || cp >= 0x80) return 1;
    }

    if (base_chars == 0 || base_chars > 8 || ext_chars > 3) return 1;
    return 0;
}

static int build_83_name(const char* name, int idx_hint, uint8_t out[11]) {
    if (!name || !name[0]) return -1;
    if (strcmp(name, ".") == 0) {
        memset(out, ' ', 11);
        out[0] = '.';
        return 0;
    }
    if (strcmp(name, "..") == 0) {
        memset(out, ' ', 11);
        out[0] = '.';
        out[1] = '.';
        return 0;
    }

    memset(out, ' ', 11);

    const char* dot = strrchr(name, '.');
    size_t base_end = dot ? (size_t)(dot - name) : strlen(name);
    size_t ext_start = (dot && dot[1]) ? (size_t)((dot + 1) - name) : strlen(name);

    uint8_t base_codes[256];
    int base_len = 0;
    for (size_t i = 0; i < base_end && base_len < 255; ) {
        size_t adv = 0;
        uint32_t cp = cp_to_upper(utf8_decode_one(name + i, &adv));
        if (adv == 0 || cp == 0) break;
        i += adv;
        if (cp == ' ' || cp == '.') continue;
        if (cp >= 0x80 || cp < 0x20 || cp == '"' || cp == '*' || cp == '+' ||
            cp == ',' || cp == '/' || cp == ':' || cp == ';' || cp == '<' ||
            cp == '=' || cp == '>' || cp == '?' || cp == '\\' || cp == '[' ||
            cp == ']' || cp == '|') {
            base_codes[base_len++] = (uint8_t)'_';
        } else {
            base_codes[base_len++] = (uint8_t)cp;
        }
    }
    if (base_len <= 0) base_len = 1;

    char suffix[16] = {0};
    int suffix_len = 0;
    if (idx_hint > 0) {
        snprintf(suffix, sizeof(suffix), "~%d", idx_hint);
        suffix_len = (int)strlen(suffix);
    }

    int copy_base = base_len;
    if (copy_base + suffix_len > 8) {
        copy_base = 8 - suffix_len;
        if (copy_base < 1) copy_base = 1;
    }

    int pos = 0;
    for (int i = 0; i < copy_base; i++) {
        uint8_t c = (i < base_len && base_codes[i] != 0) ? base_codes[i] : (uint8_t)'_';
        out[pos++] = c;
    }
    for (int i = 0; i < suffix_len && pos < 8; i++) {
        out[pos++] = (uint8_t)suffix[i];
    }

    if (ext_start < strlen(name)) {
        int epos = 8;
        for (size_t i = ext_start; name[i] && epos < 11; ) {
            size_t adv = 0;
            uint32_t cp = cp_to_upper(utf8_decode_one(name + i, &adv));
            if (adv == 0 || cp == 0) break;
            i += adv;
            if (cp == ' ' || cp == '.') continue;
            if (cp >= 0x80 || cp < 0x20 || cp == '"' || cp == '*' || cp == '+' ||
                cp == ',' || cp == '/' || cp == ':' || cp == ';' || cp == '<' ||
                cp == '=' || cp == '>' || cp == '?' || cp == '\\' || cp == '[' ||
                cp == ']' || cp == '|') {
                out[epos++] = (uint8_t)'_';
            } else {
                out[epos++] = (uint8_t)cp;
            }
        }
    }

    return 0;
}

static vfs_file_operations_t fat32_file_ops;
static vfs_file_operations_t fat32_dir_ops;
static vfs_inode_operations_t fat32_dir_iops;
static vfs_inode_operations_t fat32_file_iops;
static vfs_superblock_operations_t fat32_sb_ops;

static vfs_inode_t* fat32_new_inode(vfs_superblock_t* sb, uint32_t cluster,
                                    uint32_t parent_cluster, uint32_t entry_cluster,
                                    uint32_t entry_offset, uint32_t size,
                                    uint8_t is_dir, uint8_t is_root, const char* name) {
    vfs_inode_t* inode = (vfs_inode_t*)kmalloc(sizeof(vfs_inode_t));
    fat32_inode_priv_t* priv = (fat32_inode_priv_t*)kmalloc(sizeof(fat32_inode_priv_t));
    if (!inode || !priv) {
        if (inode) kfree(inode);
        if (priv) kfree(priv);
        return NULL;
    }

    memset(inode, 0, sizeof(*inode));
    memset(priv, 0, sizeof(*priv));

    priv->cluster = cluster;
    priv->parent_cluster = parent_cluster;
    priv->entry_cluster = entry_cluster;
    priv->entry_offset = entry_offset;
    priv->is_dir = is_dir ? 1 : 0;
    priv->is_root = is_root ? 1 : 0;
    if (name) {
        strncpy(priv->name, name, sizeof(priv->name) - 1);
    }

    fat32_sb_priv_t* sb_priv = (fat32_sb_priv_t*)sb->private_data;

    inode->i_ino = is_root ? 2 : alloc_ino();
    inode->i_mode = is_dir ? (FS_DIRECTORY | 0755) : (FS_FILE | 0644);
    inode->i_perm = is_dir ? 0755 : 0644;
    inode->i_size = is_dir ? 0 : size;
    inode->i_blocks = (size + sb_priv->cluster_size - 1) / sb_priv->cluster_size;
    inode->i_nlink = is_dir ? 2 : 1;
    inode->private_data = priv;
    inode->sb = sb;
    inode->fops = is_dir ? &fat32_dir_ops : &fat32_file_ops;
    inode->iops = is_dir ? &fat32_dir_iops : &fat32_file_iops;

    return inode;
}

static int dir_walk_cluster_bytes(vfs_superblock_t* sb, uint32_t dir_cluster,
                                  int (*cb)(vfs_superblock_t* sb, uint32_t cur_cluster,
                                            uint32_t off_in_cluster, uint8_t* raw, void* ctx),
                                  void* ctx) {
    fat32_sb_priv_t* priv = (fat32_sb_priv_t*)sb->private_data;
    uint32_t curr = dir_cluster;
    uint32_t hops = 0;
    uint32_t max_c = priv->total_clusters + 2;

    while (curr >= 2 && curr < max_c && hops < priv->total_clusters) {
        if (read_cluster_to(priv, curr, priv->cluster_buf) != 0) return -1;

        for (uint32_t off = 0; off + 32 <= priv->cluster_size; off += 32) {
            uint8_t* raw = priv->cluster_buf + off;
            int rc = cb(sb, curr, off, raw, ctx);
            if (rc != 0) return rc;
        }

        hops++;
        uint32_t next = fat_get_entry(priv, curr);
        if (next >= max_c || next < 2) break;
        curr = next;
    }

    return 0;
}

typedef struct {
    const char* target_name;
    int found;
    uint32_t out_cluster;
    uint32_t out_size;
    uint8_t out_is_dir;
    uint32_t out_entry_cluster;
    uint32_t out_entry_offset;
    uint32_t out_lfn_start_cluster;
    uint32_t out_lfn_start_offset;
    uint32_t out_lfn_slots;
    char out_name[256];

    uint16_t lfn_u16[264];
    size_t lfn_u16_len;
    uint8_t lfn_expected_chk;
    uint8_t lfn_last_seq;     /* F-4: seq of the 0x40 (last) entry, to verify contiguity */
    int lfn_active;
    uint32_t lfn_start_cluster;
    uint32_t lfn_start_offset;
    uint32_t lfn_slots;
} lookup_ctx_t;

static void lfn_reset_ctx(lookup_ctx_t* ctx) {
    ctx->lfn_active = 0;
    ctx->lfn_slots = 0;
    ctx->lfn_u16_len = 0;
    memset(ctx->lfn_u16, 0, sizeof(ctx->lfn_u16));
}

static int lookup_cb(vfs_superblock_t* sb, uint32_t cur_cluster,
                     uint32_t off_in_cluster, uint8_t* raw, void* vctx) {
    (void)sb;
    lookup_ctx_t* ctx = (lookup_ctx_t*)vctx;

    if (raw[0] == 0x00) {
        lfn_reset_ctx(ctx);
        return 1;
    }

    if (raw[0] == 0xE5) {
        lfn_reset_ctx(ctx);
        return 0;
    }

    uint8_t attr = raw[11];
    if ((attr & FAT32_ATTR_LFN) == FAT32_ATTR_LFN) {
        const fat32_lfn_raw_t* lfn = (const fat32_lfn_raw_t*)raw;
        uint8_t seq = lfn->order & 0x1F;
        if (seq == 0 || seq > 20) {
            lfn_reset_ctx(ctx);
            return 0;
        }

        if (lfn->order & 0x40) {
            lfn_reset_ctx(ctx);
            ctx->lfn_expected_chk = lfn->checksum;
            ctx->lfn_active = 1;
            ctx->lfn_start_cluster = cur_cluster;
            ctx->lfn_start_offset = off_in_cluster;
            ctx->lfn_slots = 1;
            ctx->lfn_last_seq = seq;   /* F-4: highest seq in the chain */
        } else if (!ctx->lfn_active || lfn->checksum != ctx->lfn_expected_chk) {
            lfn_reset_ctx(ctx);
            return 0;
        } else {
            /* F-4: LFN entries must arrive in strictly descending seq order:
             * after the 0x40 entry (seq=N) the next must be N-1, then N-2, ... 1.
             * expected = lfn_last_seq - lfn_slots (slots already counted). */
            uint8_t expected_seq = (uint8_t)(ctx->lfn_last_seq - ctx->lfn_slots);
            if (seq != expected_seq) {
                lfn_reset_ctx(ctx);
                return 0;
            }
            ctx->lfn_slots++;
        }

        uint16_t chars[13];
        for (int i = 0; i < 5; i++) chars[i] = read_le16_ptr((const uint8_t*)&lfn->name1[i]);
        for (int i = 0; i < 6; i++) chars[5 + i] = read_le16_ptr((const uint8_t*)&lfn->name2[i]);
        for (int i = 0; i < 2; i++) chars[11 + i] = read_le16_ptr((const uint8_t*)&lfn->name3[i]);

        size_t base_idx = (size_t)(seq - 1) * 13;
        for (int i = 0; i < 13 && base_idx + (size_t)i < 260; i++) {
            uint16_t ch = chars[i];
            if (ch == 0x0000 || ch == 0xFFFF) break;
            ctx->lfn_u16[base_idx + (size_t)i] = ch;
            if (base_idx + (size_t)i + 1 > ctx->lfn_u16_len) {
                ctx->lfn_u16_len = base_idx + (size_t)i + 1;
            }
        }
        return 0;
    }

    const fat32_dirent_raw_t* de = (const fat32_dirent_raw_t*)raw;
    if (de->attr & FAT32_ATTR_VOLUME_ID) {
        lfn_reset_ctx(ctx);
        return 0;
    }

    char short_buf[32];
    short_to_name_with_case(de->name, de->nt_res, short_buf);

    char lfn_utf8[256];
    lfn_utf8[0] = '\0';
    int valid_lfn = 0;
    if (ctx->lfn_active && ctx->lfn_u16_len > 0 &&
        lfn_checksum(de->name) == ctx->lfn_expected_chk) {
        utf16_to_utf8_buf(ctx->lfn_u16, ctx->lfn_u16_len, lfn_utf8, sizeof(lfn_utf8));
        if (lfn_utf8[0] != '\0') valid_lfn = 1;
    }

    char effective_name[256];
    if (valid_lfn) {
        strncpy(effective_name, lfn_utf8, sizeof(effective_name) - 1);
        effective_name[sizeof(effective_name) - 1] = '\0';
    } else {
        strncpy(effective_name, short_buf, sizeof(effective_name) - 1);
        effective_name[sizeof(effective_name) - 1] = '\0';
    }

    if (name_matches_ci(effective_name, ctx->target_name) ||
        name_matches_ci(short_buf, ctx->target_name)) {
        uint32_t hi = read_le16_ptr((const uint8_t*)&de->fst_clus_hi);
        uint32_t lo = read_le16_ptr((const uint8_t*)&de->fst_clus_lo);
        ctx->out_cluster = (hi << 16) | lo;
        ctx->out_size = read_le32_ptr((const uint8_t*)&de->file_size);
        ctx->out_is_dir = (de->attr & FAT32_ATTR_DIRECTORY) ? 1 : 0;
        ctx->out_entry_cluster = cur_cluster;
        ctx->out_entry_offset = off_in_cluster;
        if (valid_lfn) {
            ctx->out_lfn_start_cluster = ctx->lfn_start_cluster;
            ctx->out_lfn_start_offset = ctx->lfn_start_offset;
            ctx->out_lfn_slots = ctx->lfn_slots;
        } else {
            ctx->out_lfn_start_cluster = cur_cluster;
            ctx->out_lfn_start_offset = off_in_cluster;
            ctx->out_lfn_slots = 0;
        }
        strncpy(ctx->out_name, effective_name, sizeof(ctx->out_name) - 1);
        ctx->out_name[sizeof(ctx->out_name) - 1] = '\0';
        ctx->found = 1;
        return 1;
    }

    lfn_reset_ctx(ctx);
    return 0;
}

static int fat32_iops_lookup(vfs_inode_t* dir, const char* name, vfs_inode_t** result) {
    if (!dir || !name || !result || !dir->sb || !dir->private_data) return -1;
    fat32_inode_priv_t* dpriv = (fat32_inode_priv_t*)dir->private_data;
    if (!dpriv->is_dir) return -1;

    lookup_ctx_t ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.target_name = name;

    dir_walk_cluster_bytes(dir->sb, dpriv->cluster, lookup_cb, &ctx);
    if (!ctx.found) return -1;

    uint32_t first_c = ctx.out_cluster;
    if (first_c == 0 && ctx.out_is_dir) {
        first_c = ((fat32_sb_priv_t*)dir->sb->private_data)->root_cluster;
    }

    vfs_inode_t* child = fat32_new_inode(
        dir->sb,
        first_c,
        dpriv->cluster,
        ctx.out_entry_cluster,
        ctx.out_entry_offset,
        ctx.out_size,
        ctx.out_is_dir,
        0,
        ctx.out_name
    );
    if (!child) return -1;

    *result = child;
    return 0;
}

static int update_dirent_meta(vfs_superblock_t* sb, uint32_t entry_cluster,
                              uint32_t entry_offset, uint32_t first_cluster, uint32_t size) {
    if (entry_cluster < 2) return 0;
    fat32_sb_priv_t* priv = (fat32_sb_priv_t*)sb->private_data;
    if (read_cluster_to(priv, entry_cluster, priv->io_cluster_buf) != 0) return -1;
    if (entry_offset + 32 > priv->cluster_size) return -1;

    uint8_t* raw = priv->io_cluster_buf + entry_offset;
    write_le16_ptr(raw + 20, (uint16_t)((first_cluster >> 16) & 0xFFFF));
    write_le16_ptr(raw + 26, (uint16_t)(first_cluster & 0xFFFF));
    write_le32_ptr(raw + 28, size);

    return write_cluster_from(priv, entry_cluster, priv->io_cluster_buf);
}

static void fill_lfn_entry(uint8_t* dst, int seq_1based, int is_last,
                           uint8_t chk, const uint16_t* u16_chars, size_t u16_len) {
    memset(dst, 0xFF, 32);
    uint8_t order = (uint8_t)seq_1based;
    if (is_last) order |= 0x40;
    dst[0] = order;
    dst[11] = FAT32_ATTR_LFN;
    dst[12] = 0;
    dst[13] = chk;
    dst[26] = 0;
    dst[27] = 0;

    uint16_t chars[13];
    size_t base = (size_t)(seq_1based - 1) * 13;
    for (int i = 0; i < 13; i++) {
        size_t idx = base + (size_t)i;
        if (idx < u16_len) {
            chars[i] = u16_chars[idx];
        } else if (idx == u16_len) {
            chars[i] = 0x0000;
        } else {
            chars[i] = 0xFFFF;
        }
    }

    for (int i = 0; i < 5; i++) write_le16_ptr(dst + 1 + i * 2, chars[i]);
    for (int i = 0; i < 6; i++) write_le16_ptr(dst + 14 + i * 2, chars[5 + i]);
    for (int i = 0; i < 2; i++) write_le16_ptr(dst + 28 + i * 2, chars[11 + i]);
}

static int alloc_dir_slot_and_write(vfs_superblock_t* sb, uint32_t dir_cluster,
                                    const char* name, uint8_t attr,
                                    uint32_t first_cluster, uint32_t file_size,
                                    uint32_t* out_entry_cluster, uint32_t* out_entry_offset) {
    fat32_sb_priv_t* priv = (fat32_sb_priv_t*)sb->private_data;
    if (!name || !name[0]) return -1;

    uint16_t u16_chars[260];
    size_t u16_len = utf8_to_utf16_buf(name, u16_chars, 255);
    if (u16_len == 0 || u16_len > 255) return -1;

    uint8_t sname[11];
    int found_unique = 0;
    int used_attempt = 0;
    /* F-8: spec allows the short-name numeric suffix "~N" up to N=999999.
     * Normal cases resolve in 1-2 attempts; the bound below is well above any
     * realistic collision count while staying under the spec maximum. */
    for (int attempt = 0; attempt < 100000; attempt++) {
        if (build_83_name(name, attempt, sname) != 0) return -1;
        char probe[32];
        short_to_name(sname, probe);
        lookup_ctx_t lctx;
        memset(&lctx, 0, sizeof(lctx));
        lctx.target_name = probe;
        dir_walk_cluster_bytes(sb, dir_cluster, lookup_cb, &lctx);
        if (!lctx.found) {
            found_unique = 1;
            used_attempt = attempt;
            break;
        }
    }
    if (!found_unique) return -1;

    uint32_t lfn_count = needs_lfn(name) ? (uint32_t)((u16_len + 12) / 13) : 0;
    if (lfn_count > 20) return -1;
    uint32_t total_slots = lfn_count + 1;
    uint8_t chk = lfn_checksum(sname);
    uint8_t nt_res = (used_attempt == 0) ? compute_nt_res_flags(name) : 0;

    uint8_t slots_buf[21 * 32];
    memset(slots_buf, 0, sizeof(slots_buf));
    for (uint32_t i = 0; i < lfn_count; i++) {
        int seq = (int)(lfn_count - i);
        int is_last = (i == 0) ? 1 : 0;
        fill_lfn_entry(slots_buf + i * 32, seq, is_last, chk, u16_chars, u16_len);
    }
    uint8_t* sraw = slots_buf + lfn_count * 32;
    memcpy(sraw, sname, 11);
    sraw[11] = attr;
    sraw[12] = nt_res;
    write_le16_ptr(sraw + 20, (uint16_t)((first_cluster >> 16) & 0xFFFF));
    write_le16_ptr(sraw + 26, (uint16_t)(first_cluster & 0xFFFF));
    write_le32_ptr(sraw + 28, file_size);

    uint32_t curr = dir_cluster;
    uint32_t last_valid = dir_cluster;
    uint32_t hops = 0;
    uint32_t max_c = priv->total_clusters + 2;

    while (curr >= 2 && curr < max_c && hops < priv->total_clusters) {
        last_valid = curr;
        if (read_cluster_to(priv, curr, priv->io_cluster_buf) != 0) return -1;

        for (uint32_t off = 0; off + total_slots * 32 <= priv->cluster_size; off += 32) {
            int ok = 1;
            int hit_eod = 0;
            for (uint32_t s = 0; s < total_slots; s++) {
                uint8_t b0 = priv->io_cluster_buf[off + s * 32];
                if (b0 == 0x00) hit_eod = 1;
                if (b0 != 0x00 && b0 != 0xE5) {
                    ok = 0;
                    break;
                }
            }
            if (ok) {
                memcpy(priv->io_cluster_buf + off, slots_buf, total_slots * 32);
                if (hit_eod && off + (total_slots + 1) * 32 <= priv->cluster_size) {
                    priv->io_cluster_buf[off + total_slots * 32] = 0x00;
                }
                if (write_cluster_from(priv, curr, priv->io_cluster_buf) != 0) return -1;
                if (out_entry_cluster) *out_entry_cluster = curr;
                if (out_entry_offset) *out_entry_offset = off + lfn_count * 32;
                return 0;
            }
        }

        uint32_t next = fat_get_entry(priv, curr);
        if (next >= max_c || next < 2) break;
        curr = next;
        hops++;
    }

    uint32_t new_c = fat_alloc_cluster(sb, last_valid);
    if (new_c < 2) return -1;

    memset(priv->io_cluster_buf, 0, priv->cluster_size);
    memcpy(priv->io_cluster_buf, slots_buf, total_slots * 32);
    if (write_cluster_from(priv, new_c, priv->io_cluster_buf) != 0) return -1;

    if (out_entry_cluster) *out_entry_cluster = new_c;
    if (out_entry_offset) *out_entry_offset = lfn_count * 32;
    return 0;
}

static int fat32_iops_create(vfs_inode_t* dir, const char* name, uint32_t mode, vfs_inode_t** result) {
    (void)mode;
    if (!dir || !name || !result || !dir->sb || !dir->private_data) return -1;
    fat32_inode_priv_t* dpriv = (fat32_inode_priv_t*)dir->private_data;
    if (!dpriv->is_dir) return -1;

    vfs_inode_t* existing = NULL;
    if (fat32_iops_lookup(dir, name, &existing) == 0) {
        vfs_free_inode(existing);
        return -1;
    }

    uint32_t e_clus = 0;
    uint32_t e_off = 0;
    if (alloc_dir_slot_and_write(dir->sb, dpriv->cluster, name,
                                 FAT32_ATTR_ARCHIVE, 0, 0, &e_clus, &e_off) != 0) {
        return -1;
    }

    vfs_inode_t* child = fat32_new_inode(
        dir->sb, 0, dpriv->cluster, e_clus, e_off, 0, 0, 0, name
    );
    if (!child) return -1;

    *result = child;
    return 0;
}

static int fat32_iops_mkdir(vfs_inode_t* dir, const char* name, uint32_t mode) {
    (void)mode;
    if (!dir || !name || !dir->sb || !dir->private_data) return -1;
    fat32_inode_priv_t* dpriv = (fat32_inode_priv_t*)dir->private_data;
    if (!dpriv->is_dir) return -1;

    vfs_inode_t* existing = NULL;
    if (fat32_iops_lookup(dir, name, &existing) == 0) {
        vfs_free_inode(existing);
        return -1;
    }

    uint32_t dir_clus = fat_alloc_cluster(dir->sb, 0);
    if (dir_clus < 2) return -1;

    fat32_sb_priv_t* priv = (fat32_sb_priv_t*)dir->sb->private_data;
    memset(priv->io_cluster_buf, 0, priv->cluster_size);

    uint8_t* dot = priv->io_cluster_buf;
    memset(dot, ' ', 11);
    dot[0] = '.';
    dot[11] = FAT32_ATTR_DIRECTORY;
    write_le16_ptr(dot + 20, (uint16_t)((dir_clus >> 16) & 0xFFFF));
    write_le16_ptr(dot + 26, (uint16_t)(dir_clus & 0xFFFF));

    uint32_t parent_c = dpriv->is_root ? 0 : dpriv->cluster;
    uint8_t* dotdot = priv->io_cluster_buf + 32;
    memset(dotdot, ' ', 11);
    dotdot[0] = '.';
    dotdot[1] = '.';
    dotdot[11] = FAT32_ATTR_DIRECTORY;
    write_le16_ptr(dotdot + 20, (uint16_t)((parent_c >> 16) & 0xFFFF));
    write_le16_ptr(dotdot + 26, (uint16_t)(parent_c & 0xFFFF));

    if (write_cluster_from(priv, dir_clus, priv->io_cluster_buf) != 0) {
        fat_free_chain(dir->sb, dir_clus);
        return -1;
    }

    uint32_t e_clus = 0;
    uint32_t e_off = 0;
    if (alloc_dir_slot_and_write(dir->sb, dpriv->cluster, name,
                                 FAT32_ATTR_DIRECTORY, dir_clus, 0, &e_clus, &e_off) != 0) {
        fat_free_chain(dir->sb, dir_clus);
        return -1;
    }

    return 0;
}

typedef struct {
    int has_non_dot;
} dir_empty_ctx_t;

static int dir_empty_cb(vfs_superblock_t* sb, uint32_t cur_cluster,
                        uint32_t off_in_cluster, uint8_t* raw, void* vctx) {
    (void)sb;
    (void)cur_cluster;
    (void)off_in_cluster;
    dir_empty_ctx_t* ctx = (dir_empty_ctx_t*)vctx;

    if (raw[0] == 0x00) return 1;
    if (raw[0] == 0xE5) return 0;

    uint8_t attr = raw[11];
    if ((attr & FAT32_ATTR_LFN) == FAT32_ATTR_LFN) return 0;
    if (attr & FAT32_ATTR_VOLUME_ID) return 0;

    const fat32_dirent_raw_t* de = (const fat32_dirent_raw_t*)raw;
    if (de->name[0] == '.' && (de->name[1] == ' ' || (de->name[1] == '.' && de->name[2] == ' '))) {
        return 0;
    }

    ctx->has_non_dot = 1;
    return 1;
}

static int mark_entry_and_lfn_deleted(vfs_superblock_t* sb, uint32_t dir_cluster,
                                      const lookup_ctx_t* item) {
    if (!item || item->out_entry_cluster < 2) return -1;
    fat32_sb_priv_t* priv = (fat32_sb_priv_t*)sb->private_data;

    if (item->out_lfn_slots == 0 ||
        (item->out_lfn_start_cluster == item->out_entry_cluster &&
         item->out_lfn_start_offset + item->out_lfn_slots * 32 <= item->out_entry_offset)) {
        if (read_cluster_to(priv, item->out_entry_cluster, priv->io_cluster_buf) != 0) return -1;
        if (item->out_entry_offset + 32 > priv->cluster_size) return -1;
        priv->io_cluster_buf[item->out_entry_offset] = 0xE5;
        return write_cluster_from(priv, item->out_entry_cluster, priv->io_cluster_buf);
    }

    uint32_t curr = dir_cluster;
    uint32_t hops = 0;
    int active = 0;
    uint32_t remaining = item->out_lfn_slots + 1;
    uint32_t max_c = priv->total_clusters + 2;

    while (curr >= 2 && curr < max_c && hops < priv->total_clusters && remaining > 0) {
        if (read_cluster_to(priv, curr, priv->io_cluster_buf) != 0) return -1;
        int dirty = 0;

        for (uint32_t off = 0; off + 32 <= priv->cluster_size && remaining > 0; off += 32) {
            if (!active) {
                if (curr == item->out_lfn_start_cluster && off == item->out_lfn_start_offset) {
                    active = 1;
                } else {
                    continue;
                }
            }
            priv->io_cluster_buf[off] = 0xE5;
            dirty = 1;
            remaining--;
        }

        if (dirty && write_cluster_from(priv, curr, priv->io_cluster_buf) != 0) return -1;
        hops++;
        uint32_t next = fat_get_entry(priv, curr);
        if (next >= max_c || next < 2) break;
        curr = next;
    }

    return 0;
}

static int fat32_iops_unlink(vfs_inode_t* dir, const char* name) {
    if (!dir || !name || !dir->sb || !dir->private_data) return -1;
    fat32_inode_priv_t* dpriv = (fat32_inode_priv_t*)dir->private_data;

    lookup_ctx_t ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.target_name = name;
    dir_walk_cluster_bytes(dir->sb, dpriv->cluster, lookup_cb, &ctx);
    if (!ctx.found || ctx.out_is_dir) return -1;

    if (mark_entry_and_lfn_deleted(dir->sb, dpriv->cluster, &ctx) != 0) return -1;

    if (ctx.out_cluster >= 2) {
        fat_free_chain(dir->sb, ctx.out_cluster);
    }

    return 0;
}

static int fat32_iops_rmdir(vfs_inode_t* dir, const char* name) {
    if (!dir || !name || !dir->sb || !dir->private_data) return -1;
    fat32_inode_priv_t* dpriv = (fat32_inode_priv_t*)dir->private_data;

    lookup_ctx_t ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.target_name = name;
    dir_walk_cluster_bytes(dir->sb, dpriv->cluster, lookup_cb, &ctx);
    if (!ctx.found || !ctx.out_is_dir) return -1;

    dir_empty_ctx_t ectx = {0};
    dir_walk_cluster_bytes(dir->sb, ctx.out_cluster, dir_empty_cb, &ectx);
    if (ectx.has_non_dot) return -1;

    if (mark_entry_and_lfn_deleted(dir->sb, dpriv->cluster, &ctx) != 0) return -1;

    if (ctx.out_cluster >= 2) {
        fat_free_chain(dir->sb, ctx.out_cluster);
    }

    return 0;
}

static int fat32_iops_link(vfs_inode_t* old_inode, vfs_inode_t* dir, const char* name) {
    if (!old_inode || !dir || !name || !dir->sb || !dir->private_data) return -1;
    fat32_inode_priv_t* dpriv = (fat32_inode_priv_t*)dir->private_data;
    fat32_inode_priv_t* ipriv = (fat32_inode_priv_t*)old_inode->private_data;
    if (!dpriv->is_dir || !ipriv) return -1;

    uint8_t attr = ipriv->is_dir ? FAT32_ATTR_DIRECTORY : FAT32_ATTR_ARCHIVE;
    uint32_t fclus = ipriv->is_dir ? ipriv->cluster : (ipriv->cluster >= 2 ? ipriv->cluster : 0);
    uint32_t fsize = ipriv->is_dir ? 0 : old_inode->i_size;

    uint32_t e_clus = 0;
    uint32_t e_off = 0;
    if (alloc_dir_slot_and_write(dir->sb, dpriv->cluster, name,
                                 attr, fclus, fsize, &e_clus, &e_off) != 0) {
        return -1;
    }

    if (ipriv->is_dir && fclus >= 2) {
        fat32_sb_priv_t* priv = (fat32_sb_priv_t*)dir->sb->private_data;
        if (read_cluster_to(priv, fclus, priv->io_cluster_buf) == 0) {
            uint8_t* dotdot = priv->io_cluster_buf + 32;
            if (dotdot[0] == '.' && dotdot[1] == '.') {
                uint32_t pclus = dpriv->is_root ? 0 : dpriv->cluster;
                write_le16_ptr(dotdot + 20, (uint16_t)((pclus >> 16) & 0xFFFF));
                write_le16_ptr(dotdot + 26, (uint16_t)(pclus & 0xFFFF));
                write_cluster_from(priv, fclus, priv->io_cluster_buf);
            }
        }
    }

    return 0;
}

static int fat32_iops_rename(vfs_inode_t* old_dir, const char* old_name,
                             vfs_inode_t* new_dir, const char* new_name) {
    if (!old_dir || !old_name || !new_dir || !new_name ||
        !old_dir->sb || !old_dir->private_data || !new_dir->private_data) {
        return -1;
    }

    fat32_inode_priv_t* odpriv = (fat32_inode_priv_t*)old_dir->private_data;
    fat32_inode_priv_t* ndpriv = (fat32_inode_priv_t*)new_dir->private_data;
    if (!odpriv->is_dir || !ndpriv->is_dir) return -1;

    lookup_ctx_t ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.target_name = old_name;
    dir_walk_cluster_bytes(old_dir->sb, odpriv->cluster, lookup_cb, &ctx);
    if (!ctx.found) return -1;

    if (mark_entry_and_lfn_deleted(old_dir->sb, odpriv->cluster, &ctx) != 0) {
        return -1;
    }

    uint8_t attr = ctx.out_is_dir ? FAT32_ATTR_DIRECTORY : FAT32_ATTR_ARCHIVE;
    uint32_t fclus = ctx.out_cluster;
    uint32_t fsize = ctx.out_is_dir ? 0 : ctx.out_size;

    uint32_t new_e_clus = 0;
    uint32_t new_e_off = 0;
    if (alloc_dir_slot_and_write(new_dir->sb, ndpriv->cluster, new_name,
                                 attr, fclus, fsize, &new_e_clus, &new_e_off) != 0) {
        return -1;
    }

    if (ctx.out_is_dir && fclus >= 2 && odpriv->cluster != ndpriv->cluster) {
        fat32_sb_priv_t* priv = (fat32_sb_priv_t*)old_dir->sb->private_data;
        if (read_cluster_to(priv, fclus, priv->io_cluster_buf) == 0) {
            uint8_t* dotdot = priv->io_cluster_buf + 32;
            if (dotdot[0] == '.' && dotdot[1] == '.') {
                uint32_t pclus = ndpriv->is_root ? 0 : ndpriv->cluster;
                write_le16_ptr(dotdot + 20, (uint16_t)((pclus >> 16) & 0xFFFF));
                write_le16_ptr(dotdot + 26, (uint16_t)(pclus & 0xFFFF));
                write_cluster_from(priv, fclus, priv->io_cluster_buf);
            }
        }
    }

    return 0;
}

static int fat32_iops_truncate(vfs_inode_t* inode, uint32_t size) {
    if (!inode || !inode->sb || !inode->private_data) return -1;
    fat32_inode_priv_t* ipriv = (fat32_inode_priv_t*)inode->private_data;
    fat32_sb_priv_t* priv = (fat32_sb_priv_t*)inode->sb->private_data;
    uint32_t max_c = priv->total_clusters + 2;

    if (size == 0) {
        if (ipriv->cluster >= 2) {
            fat_free_chain(inode->sb, ipriv->cluster);
            ipriv->cluster = 0;
        }
        inode->i_size = 0;
        inode->i_blocks = 0;
        update_dirent_meta(inode->sb, ipriv->entry_cluster, ipriv->entry_offset, 0, 0);
        return 0;
    }

    uint32_t needed_clusters = (size + priv->cluster_size - 1) / priv->cluster_size;

    if (size > inode->i_size) {
        /* F-1: extend the file with zero-filled clusters so ftruncate-to-larger
         * honours the POSIX/VFS contract instead of being a silent no-op. */
        uint32_t old_size = inode->i_size;
        uint32_t tail_cluster = ipriv->cluster;
        uint32_t tail_idx = 0;

        if (tail_cluster < 2) {
            uint32_t c = fat_alloc_cluster(inode->sb, 0);
            if (c < 2) return -1;
            ipriv->cluster = c;
            tail_cluster = c;
            tail_idx = 0;
        } else {
            uint32_t curr = ipriv->cluster;
            uint32_t hops = 0;
            while (hops < priv->total_clusters) {
                uint32_t next = fat_get_entry(priv, curr);
                if (next < 2 || next >= max_c) break;
                curr = next;
                hops++;
            }
            tail_cluster = curr;
            tail_idx = hops;
        }

        /* zero the gap inside the existing tail cluster (old EOF -> cluster end) */
        uint32_t old_in_tail = old_size % priv->cluster_size;
        if (old_size > 0 && old_in_tail != 0 &&
            read_cluster_to(priv, tail_cluster, priv->io_cluster_buf) == 0) {
            memset(priv->io_cluster_buf + old_in_tail, 0, priv->cluster_size - old_in_tail);
            write_cluster_from(priv, tail_cluster, priv->io_cluster_buf);
        }

        /* allocate and link additional clusters (fat_alloc_cluster zeroes them) */
        while (tail_idx + 1 < needed_clusters) {
            uint32_t c = fat_alloc_cluster(inode->sb, tail_cluster);
            if (c < 2) {
                /* allocation failed mid-extend: commit what we have so far */
                uint32_t got = (uint32_t)((tail_idx + 1) * (uint64_t)priv->cluster_size);
                inode->i_size = got < size ? got : size;
                inode->i_blocks = tail_idx + 1;
                update_dirent_meta(inode->sb, ipriv->entry_cluster, ipriv->entry_offset,
                                   ipriv->cluster, inode->i_size);
                return -1;
            }
            tail_cluster = c;
            tail_idx++;
        }

        inode->i_size = size;
        inode->i_blocks = needed_clusters;
        update_dirent_meta(inode->sb, ipriv->entry_cluster, ipriv->entry_offset, ipriv->cluster, size);
        return 0;
    }

    if (size == inode->i_size) return 0;

    /* shrink: walk to the keep-th cluster, set EOC, free the tail */
    uint32_t keep_clusters = needed_clusters;
    uint32_t curr = ipriv->cluster;
    uint32_t idx = 1;

    while (curr >= 2 && curr < max_c && idx < keep_clusters) {
        uint32_t next = fat_get_entry(priv, curr);
        if (next < 2 || next >= max_c) break;
        curr = next;
        idx++;
    }

    if (curr >= 2 && curr < max_c) {
        uint32_t tail = fat_get_entry(priv, curr);
        fat_set_entry(priv, curr, 0x0FFFFFFFU);
        if (tail >= 2 && tail < max_c) {
            fat_free_chain(inode->sb, tail);
        }
    }

    inode->i_size = size;
    inode->i_blocks = keep_clusters;
    update_dirent_meta(inode->sb, ipriv->entry_cluster, ipriv->entry_offset, ipriv->cluster, size);
    return 0;
}

static int fat32_file_open(vfs_inode_t* inode, vfs_file_t* file) {
    (void)inode;
    if (!file) return -1;
    file->f_pos = 0;
    return 0;
}

static int fat32_file_close(vfs_file_t* file) {
    (void)file;
    return 0;
}

static int fat32_file_lseek(vfs_file_t* file, uint32_t offset, int whence) {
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

static int fat32_file_read(vfs_file_t* file, void* buf, uint32_t size, uint32_t* bytes_read) {
    if (!file || !buf || !bytes_read || !file->f_inode) return -1;
    *bytes_read = 0;

    vfs_inode_t* inode = file->f_inode;
    fat32_inode_priv_t* ipriv = (fat32_inode_priv_t*)inode->private_data;
    fat32_sb_priv_t* priv = (fat32_sb_priv_t*)inode->sb->private_data;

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

    uint32_t curr = ipriv->cluster;
    uint32_t max_c = priv->total_clusters + 2;
    for (uint32_t i = 0; i < cluster_idx; i++) {
        if (curr < 2 || curr >= max_c) return -1;
        curr = fat_get_entry(priv, curr);
    }

    uint32_t done = 0;
    uint8_t* dst = (uint8_t*)buf;

    while (done < to_read) {
        if (curr < 2 || curr >= max_c) break;

        uint32_t rem = to_read - done;
        if (cluster_off == 0 && rem >= csize) {
            uint32_t run_start = curr;
            uint32_t run_clusters = 1;
            uint32_t max_whole = rem / csize;
            uint32_t next = fat_get_entry(priv, curr);

            while (run_clusters < max_whole &&
                   next == curr + 1 && next < max_c) {
                run_clusters++;
                curr = next;
                next = fat_get_entry(priv, curr);
            }

            /* F-12: chunk the disk read so a long contiguous run does not exceed
             * the disk driver's per-request sector limit. 256 sectors (128 KiB
             * at 512 B/sector) is a safe bound for typical USB stack drivers. */
            uint64_t lba = cluster_to_lba(priv, run_start);
            uint32_t total_sec = run_clusters * priv->sectors_per_cluster;
            uint32_t done_sec = 0;
            while (done_sec < total_sec) {
                uint32_t chunk_sec = total_sec - done_sec;
                if (chunk_sec > 256) chunk_sec = 256;
                if (read_disk_sectors(priv, lba + done_sec, chunk_sec,
                                      dst + done + done_sec * priv->bytes_per_sector) != 0)
                    return -1;
                done_sec += chunk_sec;
            }

            done += run_clusters * csize;
            curr = next;
        } else {
            if (read_cluster_to(priv, curr, priv->cluster_buf) != 0) return -1;

            uint32_t avail = csize - cluster_off;
            uint32_t chunk = rem;
            if (chunk > avail) chunk = avail;

            memcpy(dst + done, priv->cluster_buf + cluster_off, chunk);
            done += chunk;
            cluster_off = 0;
            curr = fat_get_entry(priv, curr);
        }
    }

    file->f_pos += done;
    *bytes_read = done;
    return 0;
}

static int fat32_file_write(vfs_file_t* file, const void* buf, uint32_t size, uint32_t* bytes_written) {
    if (!file || !buf || !bytes_written || !file->f_inode) return -1;
    *bytes_written = 0;

    vfs_inode_t* inode = file->f_inode;
    fat32_inode_priv_t* ipriv = (fat32_inode_priv_t*)inode->private_data;
    fat32_sb_priv_t* priv = (fat32_sb_priv_t*)inode->sb->private_data;

    if (size == 0) return 0;

    if (file->f_flags & FS_O_APPEND) {
        file->f_pos = inode->i_size;
    }

    uint32_t csize = priv->cluster_size;
    uint32_t cluster_idx = file->f_pos / csize;
    uint32_t cluster_off = file->f_pos % csize;

    if (ipriv->cluster < 2) {
        uint32_t first_c = fat_alloc_cluster(inode->sb, 0);
        if (first_c < 2) return -1;
        ipriv->cluster = first_c;
    }

    uint32_t curr = ipriv->cluster;
    uint32_t prev_c = 0;
    for (uint32_t i = 0; i < cluster_idx; i++) {
        prev_c = curr;
        uint32_t next = fat_get_entry(priv, curr);
        if (next < 2 || next >= priv->total_clusters + 2) {
            next = fat_alloc_cluster(inode->sb, curr);
            if (next < 2) return -1;
        }
        curr = next;
    }

    uint32_t done = 0;
    const uint8_t* src = (const uint8_t*)buf;

    while (done < size) {
        if (curr < 2 || curr >= priv->total_clusters + 2) {
            curr = fat_alloc_cluster(inode->sb, prev_c);
            if (curr < 2) return -1;
        }

        uint32_t rem = size - done;
        if (cluster_off == 0 && rem >= csize) {
            if (write_cluster_from(priv, curr, src + done) != 0) return -1;
            done += csize;
        } else {
            if (read_cluster_to(priv, curr, priv->io_cluster_buf) != 0) return -1;

            uint32_t avail = csize - cluster_off;
            uint32_t chunk = rem;
            if (chunk > avail) chunk = avail;

            memcpy(priv->io_cluster_buf + cluster_off, src + done, chunk);
            if (write_cluster_from(priv, curr, priv->io_cluster_buf) != 0) return -1;

            done += chunk;
            cluster_off = 0;
        }

        prev_c = curr;
        if (done < size) {
            uint32_t next = fat_get_entry(priv, curr);
            if (next < 2 || next >= priv->total_clusters + 2) {
                next = fat_alloc_cluster(inode->sb, curr);
                if (next < 2) return -1;
            }
            curr = next;
        }
    }

    file->f_pos += done;
    if (file->f_pos > inode->i_size) {
        inode->i_size = file->f_pos;
    }
    inode->i_blocks = (inode->i_size + csize - 1) / csize;

    update_dirent_meta(inode->sb, ipriv->entry_cluster, ipriv->entry_offset,
                       ipriv->cluster, inode->i_size);

    *bytes_written = done;
    return 0;
}

static int fat32_dir_open(vfs_inode_t* inode, vfs_file_t* file) {
    if (!inode || !file || !inode->private_data) return -1;
    fat32_inode_priv_t* ipriv = (fat32_inode_priv_t*)inode->private_data;
    fat32_dir_iter_t* it = (fat32_dir_iter_t*)kmalloc(sizeof(fat32_dir_iter_t));
    if (!it) return -1;
    it->dir_cluster = ipriv->cluster;
    it->byte_offset = 0;
    file->private_data = it;
    return 0;
}

static int fat32_dir_close(vfs_file_t* file) {
    if (file && file->private_data) {
        kfree(file->private_data);
        file->private_data = NULL;
    }
    return 0;
}

static int fat32_dir_readdir(vfs_file_t* file, void* dirent_ptr, uint32_t* bytes_read) {
    if (!file || !dirent_ptr || !bytes_read || !file->f_inode || !file->private_data) return -1;
    *bytes_read = 0;

    vfs_inode_t* dir = file->f_inode;
    fat32_sb_priv_t* priv = (fat32_sb_priv_t*)dir->sb->private_data;
    fat32_dir_iter_t* it = (fat32_dir_iter_t*)file->private_data;
    struct vfs_dirent* out = (struct vfs_dirent*)dirent_ptr;

    uint32_t csize = priv->cluster_size;
    uint16_t lfn_u16[264];
    size_t lfn_u16_len = 0;
    uint8_t lfn_chk = 0;
    int lfn_valid = 0;
    memset(lfn_u16, 0, sizeof(lfn_u16));

    while (1) {
        uint32_t cluster_idx = it->byte_offset / csize;
        uint32_t off_in_cluster = it->byte_offset % csize;

        uint32_t curr = it->dir_cluster;
        for (uint32_t i = 0; i < cluster_idx; i++) {
            if (curr < 2 || curr >= priv->total_clusters + 2) return 0;
            curr = fat_get_entry(priv, curr);
        }

        if (curr < 2 || curr >= priv->total_clusters + 2) return 0;
        if (read_cluster_to(priv, curr, priv->cluster_buf) != 0) return -1;

        while (off_in_cluster + 32 <= csize) {
            uint8_t* raw = priv->cluster_buf + off_in_cluster;
            it->byte_offset += 32;
            off_in_cluster += 32;

            if (raw[0] == 0x00) return 0;
            if (raw[0] == 0xE5) {
                lfn_valid = 0;
                lfn_u16_len = 0;
                memset(lfn_u16, 0, sizeof(lfn_u16));
                continue;
            }

            uint8_t attr = raw[11];
            if ((attr & FAT32_ATTR_LFN) == FAT32_ATTR_LFN) {
                const fat32_lfn_raw_t* lfn = (const fat32_lfn_raw_t*)raw;
                uint8_t seq = lfn->order & 0x1F;
                if (seq >= 1 && seq <= 20) {
                    if (lfn->order & 0x40) {
                        memset(lfn_u16, 0, sizeof(lfn_u16));
                        lfn_u16_len = 0;
                        lfn_chk = lfn->checksum;
                        lfn_valid = 1;
                    } else if (!lfn_valid || lfn->checksum != lfn_chk) {
                        lfn_valid = 0;
                        lfn_u16_len = 0;
                    }

                    if (lfn_valid) {
                        uint16_t chars[13];
                        for (int i = 0; i < 5; i++) chars[i] = read_le16_ptr((const uint8_t*)&lfn->name1[i]);
                        for (int i = 0; i < 6; i++) chars[5 + i] = read_le16_ptr((const uint8_t*)&lfn->name2[i]);
                        for (int i = 0; i < 2; i++) chars[11 + i] = read_le16_ptr((const uint8_t*)&lfn->name3[i]);

                        size_t base_idx = (size_t)(seq - 1) * 13;
                        for (int i = 0; i < 13 && base_idx + (size_t)i < 260; i++) {
                            uint16_t ch = chars[i];
                            if (ch == 0x0000 || ch == 0xFFFF) break;
                            lfn_u16[base_idx + (size_t)i] = ch;
                            if (base_idx + (size_t)i + 1 > lfn_u16_len) {
                                lfn_u16_len = base_idx + (size_t)i + 1;
                            }
                        }
                    }
                }
                continue;
            }

            const fat32_dirent_raw_t* de = (const fat32_dirent_raw_t*)raw;
            if (de->attr & FAT32_ATTR_VOLUME_ID) {
                lfn_valid = 0;
                lfn_u16_len = 0;
                memset(lfn_u16, 0, sizeof(lfn_u16));
                continue;
            }

            char short_buf[32];
            short_to_name_with_case(de->name, de->nt_res, short_buf);

            char lfn_utf8[256];
            lfn_utf8[0] = '\0';
            int use_lfn = 0;
            if (lfn_valid && lfn_u16_len > 0 && lfn_checksum(de->name) == lfn_chk) {
                utf16_to_utf8_buf(lfn_u16, lfn_u16_len, lfn_utf8, sizeof(lfn_utf8));
                if (lfn_utf8[0] != '\0') use_lfn = 1;
            }

            memset(out, 0, sizeof(*out));
            if (use_lfn) {
                strncpy(out->d_name, lfn_utf8, sizeof(out->d_name) - 1);
            } else {
                strncpy(out->d_name, short_buf, sizeof(out->d_name) - 1);
            }
            out->d_name[sizeof(out->d_name) - 1] = '\0';

            uint32_t hi = read_le16_ptr((const uint8_t*)&de->fst_clus_hi);
            uint32_t lo = read_le16_ptr((const uint8_t*)&de->fst_clus_lo);
            uint32_t fclus = (hi << 16) | lo;

            out->d_ino = fclus ? fclus : 1;
            out->d_type = (de->attr & FAT32_ATTR_DIRECTORY) ? FS_DIRECTORY : FS_FILE;
            out->d_namelen = (uint8_t)strlen(out->d_name);
            *bytes_read = sizeof(*out);
            return 0;
        }
    }
}

static int fat32_get_label(vfs_superblock_t* sb, char* buf, size_t size) {
    if (!sb || !sb->private_data || !buf || size == 0) return -1;
    fat32_sb_priv_t* priv = (fat32_sb_priv_t*)sb->private_data;
    buf[0] = '\0';

    uint32_t curr = priv->root_cluster;
    uint32_t hops = 0;
    while (curr >= 2 && curr < priv->total_clusters + 2 && hops < priv->total_clusters) {
        if (read_cluster_to(priv, curr, priv->cluster_buf) != 0) break;

        for (uint32_t off = 0; off + 32 <= priv->cluster_size; off += 32) {
            const uint8_t* raw = priv->cluster_buf + off;
            if (raw[0] == 0x00) goto check_bpb;
            if (raw[0] == 0xE5) continue;
            uint8_t attr = raw[11];
            if ((attr & FAT32_ATTR_LFN) == FAT32_ATTR_LFN) continue;
            if (attr & FAT32_ATTR_VOLUME_ID) {
                int end = 11;
                while (end > 0 && raw[end - 1] == ' ') end--;
                size_t copy_len = (size_t)end;
                if (copy_len >= size) copy_len = size - 1;
                memcpy(buf, raw, copy_len);
                buf[copy_len] = '\0';
                return 0;
            }
        }
        hops++;
        curr = fat_get_entry(priv, curr);
    }

check_bpb:
    if (read_disk_sectors(priv, priv->part_lba, 1, priv->sector_buf) == 0) {
        const fat32_bpb_t* bpb = (const fat32_bpb_t*)priv->sector_buf;
        if (memcmp(bpb->volume_label, "NO NAME    ", 11) != 0) {
            int end = 11;
            while (end > 0 && bpb->volume_label[end - 1] == ' ') end--;
            size_t copy_len = (size_t)end;
            if (copy_len >= size) copy_len = size - 1;
            memcpy(buf, bpb->volume_label, copy_len);
            buf[copy_len] = '\0';
        }
    }
    return 0;
}

static int fat32_set_label(vfs_superblock_t* sb, const char* label) {
    if (!sb || !sb->private_data) return -1;
    fat32_sb_priv_t* priv = (fat32_sb_priv_t*)sb->private_data;

    uint8_t formatted[11];
    memset(formatted, ' ', 11);
    int is_empty = 1;
    if (label) {
        /* F-7: the FAT volume label field is in the OEM codepage, not UTF-8.
         * Decode the UTF-8 input to code points, keep ASCII printable (upper
         * cased), and replace anything outside that range with '_' so we never
         * store raw multi-byte UTF-8 in the 11-byte OEM field. */
        int pos = 0;
        size_t i = 0;
        while (label[i] && pos < 11) {
            size_t adv = 0;
            uint32_t cp = utf8_decode_one(label + i, &adv);
            if (adv == 0 || cp == 0) break;
            i += adv;
            uint8_t c;
            if (cp >= 'a' && cp <= 'z') c = (uint8_t)(cp - 'a' + 'A');
            else if (cp >= 0x20 && cp <= 0x7E) c = (uint8_t)cp;
            else c = (uint8_t)'_';
            if (c != ' ') is_empty = 0;
            formatted[pos++] = c;
        }
    }

    if (read_disk_sectors(priv, priv->part_lba, 1, priv->sector_buf) == 0) {
        fat32_bpb_t* bpb = (fat32_bpb_t*)priv->sector_buf;
        if (is_empty) {
            memcpy(bpb->volume_label, "NO NAME    ", 11);
        } else {
            memcpy(bpb->volume_label, formatted, 11);
        }
        write_disk_sectors(priv, priv->part_lba, 1, priv->sector_buf);
        uint16_t backup_sec = read_le16_ptr((const uint8_t*)&bpb->backup_boot_sector);
        if (backup_sec > 0 && backup_sec != 0xFFFF && backup_sec < priv->reserved_sectors) {
            write_disk_sectors(priv, priv->part_lba + backup_sec, 1, priv->sector_buf);
        }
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
        if (read_cluster_to(priv, curr, priv->io_cluster_buf) != 0) return -1;

        for (uint32_t off = 0; off + 32 <= priv->cluster_size; off += 32) {
            uint8_t* raw = priv->io_cluster_buf + off;
            if (raw[0] == 0x00) {
                if (!has_free) {
                    free_clus = curr;
                    free_off = off;
                    has_free = 1;
                    free_was_eod = 1;
                }
                goto finish_root_scan;
            }
            if (raw[0] == 0xE5) {
                if (!has_free) {
                    free_clus = curr;
                    free_off = off;
                    has_free = 1;
                    free_was_eod = 0;
                }
                continue;
            }
            uint8_t attr = raw[11];
            if ((attr & FAT32_ATTR_LFN) == FAT32_ATTR_LFN) continue;
            if (attr & FAT32_ATTR_VOLUME_ID) {
                if (is_empty) {
                    raw[0] = 0xE5;
                } else {
                    memcpy(raw, formatted, 11);
                    raw[11] = FAT32_ATTR_VOLUME_ID;
                }
                return write_cluster_from(priv, curr, priv->io_cluster_buf);
            }
        }
        hops++;
        curr = fat_get_entry(priv, curr);
    }

finish_root_scan:
    if (is_empty) return 0;

    if (has_free) {
        if (read_cluster_to(priv, free_clus, priv->io_cluster_buf) != 0) return -1;
        uint8_t* raw = priv->io_cluster_buf + free_off;
        memset(raw, 0, 32);
        memcpy(raw, formatted, 11);
        raw[11] = FAT32_ATTR_VOLUME_ID;
        if (free_was_eod && free_off + 64 <= priv->cluster_size) {
            priv->io_cluster_buf[free_off + 32] = 0x00;
        }
        return write_cluster_from(priv, free_clus, priv->io_cluster_buf);
    }

    uint32_t new_c = fat_alloc_cluster(sb, last_valid);
    if (new_c < 2) return -1;

    memset(priv->io_cluster_buf, 0, priv->cluster_size);
    memcpy(priv->io_cluster_buf, formatted, 11);
    priv->io_cluster_buf[11] = FAT32_ATTR_VOLUME_ID;
    return write_cluster_from(priv, new_c, priv->io_cluster_buf);
}

static int fat32_sb_sync(vfs_superblock_t* sb) {
    if (!sb || !sb->s_disk || !sb->s_disk->flush) return 0;
    return sb->s_disk->flush(sb->s_disk);
}

static void fat32_sb_put_super(vfs_superblock_t* sb) {
    if (!sb || !sb->private_data) return;
    fat32_sb_priv_t* priv = (fat32_sb_priv_t*)sb->private_data;
    if (priv->sector_buf) kfree(priv->sector_buf);
    if (priv->fat_cache_buf) kfree(priv->fat_cache_buf);
    if (priv->cluster_buf) kfree(priv->cluster_buf);
    if (priv->io_cluster_buf) kfree(priv->io_cluster_buf);
    if (priv->zero_cluster_buf) kfree(priv->zero_cluster_buf);   /* F-11 */
    kfree(priv);
    sb->private_data = NULL;
}

static vfs_file_operations_t fat32_file_ops = {
    .open = fat32_file_open,
    .read = fat32_file_read,
    .write = fat32_file_write,
    .lseek = fat32_file_lseek,
    .close = fat32_file_close,
    .readdir = NULL,
};

static vfs_file_operations_t fat32_dir_ops = {
    .open = fat32_dir_open,
    .read = NULL,
    .write = NULL,
    .lseek = NULL,
    .close = fat32_dir_close,
    .readdir = fat32_dir_readdir,
};

static vfs_inode_operations_t fat32_dir_iops = {
    .lookup = fat32_iops_lookup,
    .create = fat32_iops_create,
    .mkdir = fat32_iops_mkdir,
    .rmdir = fat32_iops_rmdir,
    .unlink = fat32_iops_unlink,
    .link = fat32_iops_link,
    .rename = fat32_iops_rename,
    .truncate = NULL,
};

static vfs_inode_operations_t fat32_file_iops = {
    .lookup = NULL,
    .create = NULL,
    .mkdir = NULL,
    .rmdir = NULL,
    .unlink = NULL,
    .link = NULL,
    .rename = NULL,
    .truncate = fat32_iops_truncate,
};

static vfs_superblock_operations_t fat32_sb_ops = {
    .read_inode = NULL,
    .write_inode = NULL,
    .sync = fat32_sb_sync,
    .put_super = fat32_sb_put_super,
    .get_label = fat32_get_label,
    .set_label = fat32_set_label,
};

static int is_valid_fat32_boot(const uint8_t sec[512], uint32_t* out_total_sectors) {
    if (sec[510] != 0x55 || sec[511] != 0xAA) return 0;

    const fat32_bpb_t* bpb = (const fat32_bpb_t*)sec;
    uint16_t bps = read_le16_ptr((const uint8_t*)&bpb->bytes_per_sector);
    uint8_t spc = bpb->sectors_per_cluster;
    uint16_t rsvd = read_le16_ptr((const uint8_t*)&bpb->reserved_sector_count);
    uint8_t nfats = bpb->num_fats;
    uint16_t root_cnt = read_le16_ptr((const uint8_t*)&bpb->root_entry_count);
    uint16_t fsz16 = read_le16_ptr((const uint8_t*)&bpb->fat_size_16);
    uint32_t fsz32 = read_le32_ptr((const uint8_t*)&bpb->fat_size_32);
    uint16_t tot16 = read_le16_ptr((const uint8_t*)&bpb->total_sectors_16);
    uint32_t tot32 = read_le32_ptr((const uint8_t*)&bpb->total_sectors_32);

    if (bps != 512 && bps != 1024 && bps != 2048 && bps != 4096) return 0;
    if (spc == 0 || (spc & (spc - 1)) != 0) return 0;
    if (rsvd == 0 || nfats == 0 || root_cnt != 0 || fsz16 != 0 || fsz32 == 0) return 0;

    uint32_t tot = tot16 ? (uint32_t)tot16 : tot32;
    uint64_t meta_sectors = (uint64_t)rsvd + (uint64_t)nfats * (uint64_t)fsz32;
    if (tot == 0 || (uint64_t)tot <= meta_sectors) return 0;

    uint32_t data_sectors = tot - (uint32_t)meta_sectors;
    uint32_t clusters = data_sectors / spc;
    if (clusters < 65525U) return 0;

    /* F-5: validate root_cluster — it must address a real data cluster, else a
     * corrupt BPB would let mount "succeed" and then read/write garbage LBAs. */
    uint32_t root_cluster = read_le32_ptr((const uint8_t*)&bpb->root_cluster);
    if (root_cluster < 2 || root_cluster >= clusters + 2) return 0;

    if (out_total_sectors) *out_total_sectors = tot;
    return 1;
}

static uint32_t read_fsinfo_free_and_hint(fat32_sb_priv_t* priv) {
    if (!priv || !priv->sector_buf || priv->fsinfo_lba == 0 || priv->fsinfo_lba == 0xFFFF) {
        return 0xFFFFFFFFU;
    }

    uint64_t lba = priv->part_lba + priv->fsinfo_lba;
    if (read_disk_sectors(priv, lba, 1, priv->sector_buf) != 0) {
        return 0xFFFFFFFFU;
    }

    if (read_le32_ptr(priv->sector_buf + 0) != 0x41615252U ||
        read_le32_ptr(priv->sector_buf + 484) != 0x61417272U ||
        read_le32_ptr(priv->sector_buf + 508) != 0xAA550000U) {
        return 0xFFFFFFFFU;
    }

    uint32_t hint = read_le32_ptr(priv->sector_buf + 492);
    if (hint >= 2 && hint < priv->total_clusters + 2) {
        priv->next_free_hint = hint;
    }

    uint32_t free_cnt = read_le32_ptr(priv->sector_buf + 488);
    if (free_cnt != 0xFFFFFFFFU && free_cnt <= priv->total_clusters) {
        return free_cnt;
    }

    return 0xFFFFFFFFU;
}

static uint32_t count_free_clusters(fat32_sb_priv_t* priv) {
    uint32_t fsinfo_free = read_fsinfo_free_and_hint(priv);
    if (fsinfo_free != 0xFFFFFFFFU) {
        return fsinfo_free;
    }

    if (!priv || !priv->sector_buf || priv->bytes_per_sector < 4) return 0;

    uint32_t free_c = 0;
    uint32_t max_c = priv->total_clusters + 2;
    uint32_t entries_per_sec = priv->bytes_per_sector / 4;
    uint32_t cluster = 0;
    int first_free_set = 0;

    for (uint32_t fat_sec = 0; fat_sec < priv->fat_size_sectors; fat_sec++) {
        uint64_t lba = priv->part_lba + priv->fat_start_lba + fat_sec;
        if (read_disk_sectors(priv, lba, 1, priv->sector_buf) != 0) break;

        for (uint32_t i = 0; i < entries_per_sec; i++, cluster++) {
            if (cluster < 2) continue;
            if (cluster >= max_c) return free_c;

            uint32_t entry = read_le32_ptr(priv->sector_buf + i * 4) & FAT32_CLUSTER_MASK;
            if (entry == FAT32_CLUSTER_FREE) {
                if (!first_free_set) {
                    priv->next_free_hint = cluster;
                    first_free_set = 1;
                }
                free_c++;
            }
        }
    }

    return free_c;
}

int fat32_mount(disk_t* disk, vfs_superblock_t** out_sb) {
    if (!disk || !out_sb || !disk->read) return -1;

    uint8_t sec[512];
    uint64_t chosen_lba = 0;
    uint64_t chosen_sectors = disk->sectors;
    int found_boot = 0;
    uint32_t bpb_tot = 0;

    for (int p = 0; p < disk->partition_count; p++) {
        uint8_t ptype = disk->partitions[p].type;
        if (ptype == 0x0B || ptype == 0x0C || disk->partitions[p].is_gpt) {
            uint64_t plba = disk->partitions[p].start_lba;
            if (disk->read(disk, plba, 1, sec) == 0 && is_valid_fat32_boot(sec, &bpb_tot)) {
                chosen_lba = plba;
                chosen_sectors = disk->partitions[p].sector_count ? disk->partitions[p].sector_count : bpb_tot;
                found_boot = 1;
                break;
            }
        }
    }

    if (!found_boot) {
        if (disk->read(disk, 0, 1, sec) == 0 && is_valid_fat32_boot(sec, &bpb_tot)) {
            chosen_lba = 0;
            chosen_sectors = disk->sectors ? disk->sectors : bpb_tot;
            found_boot = 1;
        }
    }

    if (!found_boot) return -1;

    const fat32_bpb_t* bpb = (const fat32_bpb_t*)sec;

    fat32_sb_priv_t* priv = (fat32_sb_priv_t*)kmalloc(sizeof(fat32_sb_priv_t));
    vfs_superblock_t* sb = (vfs_superblock_t*)kmalloc(sizeof(vfs_superblock_t));
    if (!priv || !sb) {
        if (priv) kfree(priv);
        if (sb) kfree(sb);
        return -1;
    }

    memset(priv, 0, sizeof(*priv));
    memset(sb, 0, sizeof(*sb));

    priv->disk = disk;
    priv->part_lba = chosen_lba;
    priv->part_sectors = chosen_sectors;
    priv->bytes_per_sector = read_le16_ptr((const uint8_t*)&bpb->bytes_per_sector);
    priv->sectors_per_cluster = bpb->sectors_per_cluster;
    priv->cluster_size = priv->bytes_per_sector * priv->sectors_per_cluster;
    priv->reserved_sectors = read_le16_ptr((const uint8_t*)&bpb->reserved_sector_count);
    priv->num_fats = bpb->num_fats;
    priv->fat_size_sectors = read_le32_ptr((const uint8_t*)&bpb->fat_size_32);
    priv->fat_start_lba = priv->reserved_sectors;
    priv->data_start_lba = priv->reserved_sectors + priv->num_fats * priv->fat_size_sectors;
    priv->root_cluster = read_le32_ptr((const uint8_t*)&bpb->root_cluster);
    priv->fsinfo_lba = read_le16_ptr((const uint8_t*)&bpb->fs_info);
    /* F-5: fsinfo_lba must lie within the reserved region; if not, treat the
     * FSInfo as absent rather than risk writing outside the reserved area. */
    if (priv->fsinfo_lba != 0xFFFF && priv->fsinfo_lba != 0 &&
        priv->fsinfo_lba >= priv->reserved_sectors) {
        priv->fsinfo_lba = 0xFFFF;
    }
    priv->next_free_hint = 2;
    priv->fat_cache_sec = 0xFFFFFFFFU;

    uint32_t data_sectors = (bpb_tot > priv->data_start_lba) ? (bpb_tot - priv->data_start_lba) : 0;
    priv->total_clusters = data_sectors / priv->sectors_per_cluster;

    priv->sector_buf = (uint8_t*)kmalloc(priv->bytes_per_sector);
    priv->fat_cache_buf = (uint8_t*)kmalloc(priv->bytes_per_sector);
    priv->cluster_buf = (uint8_t*)kmalloc(priv->cluster_size);
    priv->io_cluster_buf = (uint8_t*)kmalloc(priv->cluster_size);
    priv->zero_cluster_buf = (uint8_t*)kmalloc(priv->cluster_size);   /* F-11 */
    if (!priv->sector_buf || !priv->fat_cache_buf ||
        !priv->cluster_buf || !priv->io_cluster_buf || !priv->zero_cluster_buf) {
        fat32_sb_put_super(sb);
        kfree(sb);
        return -1;
    }

    sb->s_magic = 0x46333220U;
    sb->s_blocksize = priv->cluster_size;
    sb->s_blocks = priv->total_clusters;
    sb->s_inodes = priv->total_clusters;
    sb->s_free_blocks = count_free_clusters(priv);
    sb->s_free_inodes = sb->s_free_blocks;
    sb->s_disk = disk;
    sb->private_data = priv;
    sb->sops = &fat32_sb_ops;

    vfs_inode_t* root = fat32_new_inode(
        sb, priv->root_cluster, priv->root_cluster, 0, 0, 0, 1, 1, "/"
    );
    if (!root) {
        fat32_sb_put_super(sb);
        kfree(sb);
        return -1;
    }

    sb->s_root = root;
    fat32_get_label(sb, sb->s_label, sizeof(sb->s_label));
    *out_sb = sb;
    return 0;
}

static vfs_filesystem_t fat32_fs = {
    .name = "fat32",
    .magic = 0x46333220U,
    .mount = fat32_mount,
};

int fat32_init(void) {
    return vfs_register_fs(&fat32_fs);
}