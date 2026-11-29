#include "fs/ntfs.h"
#include "kernel/memory.h"
#include "drivers/serial.h"
#include "lib/string.h"
#include <stddef.h>
#include <stdio.h>

/* ===================== NTFS on-disk constants ===================== */

#define NTFS_OEM_NAME        "NTFS    "
#define NTFS_BOOT_MAGIC0     0x55
#define NTFS_BOOT_MAGIC1     0xAA

#define NTFS_ATTR_STD_INFO       0x10U
#define NTFS_ATTR_LIST           0x20U
#define NTFS_ATTR_FILE_NAME      0x30U
#define NTFS_ATTR_VOLUME_LABEL   0x60U
#define NTFS_ATTR_VOLUME_INFO    0x70U
#define NTFS_ATTR_DATA           0x80U
#define NTFS_ATTR_INDEX_ROOT     0x90U
#define NTFS_ATTR_INDEX_ALLOC    0xA0U
#define NTFS_ATTR_BITMAP         0xB0U
#define NTFS_ATTR_END            0xFFFFFFFFU

#define NTFS_MFT_REC_FLAG_INUSE  0x01U
#define NTFS_MFT_REC_FLAG_DIR    0x02U

#define NTFS_IDX_ENTRY_NODE      0x01U   /* has subnode pointer */
#define NTFS_IDX_ENTRY_END       0x02U   /* last entry in the node */

/* Well-known MFT record numbers. */
#define NTFS_MFT_REC_MFT         0U
#define NTFS_MFT_REC_MFTMIRR     1U
#define NTFS_MFT_REC_LOGFILE     2U
#define NTFS_MFT_REC_VOLUME      3U
#define NTFS_MFT_REC_ROOT        5U

/* ===================== Types ===================== */

typedef struct {
    uint64_t vcn;       /* starting VCN of this run */
    int64_t  lcn;       /* starting LCN; -1 == sparse (no allocation) */
    uint64_t length;    /* number of clusters in this run */
} ntfs_run_t;

typedef struct {
    disk_t*  disk;
    uint64_t part_lba;
    uint64_t part_sectors;

    uint32_t bytes_per_sector;
    uint32_t sectors_per_cluster;
    uint32_t cluster_size;

    uint64_t mft_lba;          /* absolute LBA of the first MFT record */
    uint32_t mft_record_size;  /* bytes per MFT record (usually 1024) */

    /* Parsed $DATA runs of the $MFT record itself, so any MFT record can be
     * located by its record number. */
    ntfs_run_t* mft_runs;
    uint32_t    mft_run_count;
    uint64_t    mft_total_vcn; /* highest VCN+1 covered by mft_runs */

    uint8_t* sector_buf;       /* bytes_per_sector */
    uint8_t* mft_buf;          /* mft_record_size */
    uint8_t* cluster_buf;      /* cluster_size */
    uint8_t* io_cluster_buf;   /* cluster_size */
} ntfs_sb_priv_t;

typedef struct {
    uint64_t mft_ref;          /* MFT record number (low 48 bits) */
    uint32_t size;             /* logical size, clamped to UINT32_MAX */
    uint8_t  is_dir;
    uint8_t  is_root;
    char     name[256];
} ntfs_inode_priv_t;

/* Parsed $DATA of an opened file (resident or non-resident). */
typedef struct {
    uint8_t     is_resident;
    uint8_t*    resident_data;   /* malloc'd copy of resident $DATA value */
    uint32_t    resident_len;
    ntfs_run_t* runs;
    uint32_t    run_count;
    uint64_t    real_size;       /* logical file size from $DATA */
} ntfs_data_t;

/* Collected directory index entry. */
typedef struct {
    uint64_t mft_ref;
    uint8_t  is_dir;
    char     name[256];
    uint8_t  name_len;
} ntfs_dirent_t;

/* Directory iteration state, built on dir open. */
typedef struct {
    ntfs_dirent_t* entries;
    uint32_t       count;
    uint32_t       pos;
} ntfs_dir_iter_t;

/* ===================== LE helpers ===================== */

static uint16_t read_le16(const uint8_t* p) {
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}
static uint32_t read_le32(const uint8_t* p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static uint64_t read_le64(const uint8_t* p) {
    return (uint64_t)read_le32(p) | ((uint64_t)read_le32(p + 4) << 32);
}
static void write_le16(uint8_t* p, uint16_t v) {
    p[0] = (uint8_t)(v & 0xFF);
    p[1] = (uint8_t)((v >> 8) & 0xFF);
}

/* ===================== Disk I/O ===================== */

static int ntfs_read_sectors(ntfs_sb_priv_t* priv, uint64_t lba, uint32_t cnt, void* buf) {
    if (!priv || !priv->disk || !priv->disk->read) return -1;
    return priv->disk->read(priv->disk, lba, cnt, buf);
}

static int ntfs_read_cluster(ntfs_sb_priv_t* priv, int64_t lcn, void* buf) {
    if (lcn < 0) return -1;   /* sparse */
    uint64_t lba = priv->part_lba + (uint64_t)lcn * priv->sectors_per_cluster;
    return ntfs_read_sectors(priv, lba, priv->sectors_per_cluster, buf);
}

/* ===================== Fixup application =====================
 * NTFS records (MFT FILE records, INDX index blocks) are split into
 * sector-sized chunks; the last two bytes of each chunk are replaced by an
 * update-sequence number while the record is on disk, with the original bytes
 * stored in the fixup array. On read we must restore them. */
static void ntfs_apply_fixups(uint8_t* buf, uint32_t buf_size, uint32_t sector_size) {
    if (buf_size < 8 || sector_size == 0 || buf_size % sector_size != 0) return;
    uint16_t fixup_off = read_le16(buf + 4);
    uint16_t fixup_cnt = read_le16(buf + 6);
    uint32_t num_sectors = buf_size / sector_size;
    if (fixup_cnt != num_sectors + 1U) return;
    if ((uint32_t)fixup_off + 2U + num_sectors * 2U > buf_size) return;
    const uint8_t* fa = buf + fixup_off;
    for (uint32_t i = 0; i < num_sectors; i++) {
        uint8_t* p = buf + (i + 1U) * sector_size - 2U;
        /* best-effort: restore original bytes regardless of seq validation */
        write_le16(p, read_le16(fa + 2U + i * 2U));
    }
}

/* ===================== Data-run decoding =====================
 * Non-resident attribute data runs are a packed sequence:
 *   header byte = (offset_size << 4) | length_size
 *   length = length_size LE bytes
 *   offset = offset_size LE bytes (signed, relative to previous run's LCN)
 * A header of 0 ends the list. The first offset is absolute (relative to LCN 0).
 */
static int ntfs_parse_runs(const uint8_t* p, const uint8_t* end,
                           ntfs_run_t** out_runs, uint32_t* out_count) {
    if (!p || !end || p >= end) return -1;

    /* First pass: count runs. */
    uint32_t count = 0;
    const uint8_t* q = p;
    while (q < end) {
        uint8_t hdr = *q;
        if (hdr == 0) break;
        uint8_t len_sz = (uint8_t)(hdr & 0x0F);
        uint8_t off_sz = (uint8_t)((hdr >> 4) & 0x0F);
        if (len_sz == 0) break;
        uint32_t step = 1U + len_sz + off_sz;
        if ((uint64_t)(q - p) + step > (uint64_t)(end - p)) return -1;
        count++;
        q += step;
    }

    if (count == 0) { *out_runs = NULL; *out_count = 0; return 0; }

    ntfs_run_t* runs = (ntfs_run_t*)kmalloc(sizeof(ntfs_run_t) * count);
    if (!runs) return -1;

    uint32_t i = 0;
    int64_t prev_lcn = 0;
    uint64_t vcn = 0;
    q = p;
    while (q < end && i < count) {
        uint8_t hdr = *q;
        if (hdr == 0) break;
        uint8_t len_sz = (uint8_t)(hdr & 0x0F);
        uint8_t off_sz = (uint8_t)((hdr >> 4) & 0x0F);
        if (len_sz == 0) break;
        q++;

        uint64_t length = 0;
        for (uint8_t b = 0; b < len_sz; b++) length |= (uint64_t)(*q++) << (8 * b);

        int64_t lcn = 0;
        if (off_sz == 0) {
            lcn = -1;   /* sparse run: no physical offset */
        } else {
            uint64_t uoff = 0;
            for (uint8_t b = 0; b < off_sz; b++) uoff |= (uint64_t)(*q++) << (8 * b);
            /* sign-extend */
            if (uoff & (1ULL << (off_sz * 8 - 1))) {
                uoff |= ~0ULL << (off_sz * 8);
            }
            int64_t delta = (int64_t)uoff;
            if (prev_lcn == -1) {
                /* previous was sparse; this offset is absolute */
                lcn = delta;
            } else {
                lcn = prev_lcn + delta;
            }
        }

        runs[i].vcn = vcn;
        runs[i].lcn = lcn;
        runs[i].length = length;
        vcn += length;
        prev_lcn = lcn;
        i++;
    }

    *out_runs = runs;
    *out_count = i;
    return 0;
}

/* Map a byte offset within an attribute's data to disk clusters and read them.
 * start_vcn is the VCN at which `runs` begins (usually 0 for file $DATA). */
static int ntfs_read_run_data(ntfs_sb_priv_t* priv, const ntfs_run_t* runs,
                              uint32_t run_count, uint64_t start_vcn,
                              uint64_t offset, uint32_t want, void* out) {
    if (!priv || !runs || want == 0) return -1;
    uint8_t* dst = (uint8_t*)out;
    uint64_t want_vcn = offset / priv->cluster_size;
    uint32_t off_in_clus = (uint32_t)(offset % priv->cluster_size);
    uint64_t cur_vcn = start_vcn;
    uint32_t done = 0;

    for (uint32_t r = 0; r < run_count && done < want; r++) {
        uint64_t run_start_vcn = cur_vcn;
        uint64_t run_end_vcn = cur_vcn + runs[r].length;
        cur_vcn = run_end_vcn;

        if (want_vcn >= run_end_vcn) continue;
        if (want_vcn < run_start_vcn) break;

        uint64_t vcn_in_run = want_vcn - run_start_vcn;
        int64_t lcn = runs[r].lcn;
        if (lcn < 0) {
            /* sparse: the region has no physical data, read as zeros */
            uint64_t clusters_left = runs[r].length - vcn_in_run;
            while (done < want && clusters_left > 0) {
                uint32_t avail = priv->cluster_size - (done == 0 ? off_in_clus : 0);
                uint32_t chunk = want - done;
                if (chunk > avail) chunk = avail;
                memset(dst + done, 0, chunk);
                done += chunk;
                off_in_clus = 0;
                want_vcn++;
                vcn_in_run++;
                clusters_left--;
            }
        } else {
            int64_t lcn_cur = lcn + (int64_t)vcn_in_run;
            uint64_t clusters_left = runs[r].length - vcn_in_run;
            while (done < want && clusters_left > 0) {
                if (ntfs_read_cluster(priv, lcn_cur, priv->io_cluster_buf) != 0) return -1;
                uint32_t avail = priv->cluster_size - (done == 0 ? off_in_clus : 0);
                uint32_t chunk = want - done;
                if (chunk > avail) chunk = avail;
                uint32_t src_off = (done == 0) ? off_in_clus : 0;
                memcpy(dst + done, priv->io_cluster_buf + src_off, chunk);
                done += chunk;
                off_in_clus = 0;
                want_vcn++;
                lcn_cur++;
                vcn_in_run++;
                clusters_left--;
            }
        }
    }

    return (done == want) ? 0 : -1;
}

/* ===================== MFT record access ===================== */

/* Locate and read a raw MFT record by record number. The buffer must be at
 * least mft_record_size bytes. Fixups are applied. */
static int ntfs_read_mft_record(ntfs_sb_priv_t* priv, uint64_t rec_num, uint8_t* buf) {
    if (!priv || !priv->mft_runs || priv->mft_record_size == 0) return -1;
    uint64_t byte_off = rec_num * (uint64_t)priv->mft_record_size;
    uint32_t want = priv->mft_record_size;
    if (ntfs_read_run_data(priv, priv->mft_runs, priv->mft_run_count, 0,
                           byte_off, want, buf) != 0) {
        return -1;
    }
    if (read_le32(buf) != 0x454C4946U /* "FILE" */) return -1;
    ntfs_apply_fixups(buf, want, priv->bytes_per_sector);
    return 0;
}

/* ===================== Attribute iteration =====================
 * Iterate attributes in an MFT record, calling cb for each. Stops when cb
 * returns nonzero or $END is reached. Only attributes in the base record are
 * seen (no $ATTRIBUTE_LIST chasing — large files with external attributes are
 * not supported in this phase). */
typedef struct {
    uint32_t type;
    uint8_t  non_resident;
    const uint8_t* value;     /* resident value pointer, or run pointer */
    uint32_t value_len;       /* resident value length */
    uint64_t real_size;       /* non-resident real size */
    uint64_t alloc_size;      /* non-resident allocated size */
    uint64_t start_vcn;       /* non-resident starting VCN */
} ntfs_attr_t;

static int ntfs_iter_attrs(const uint8_t* rec, uint32_t rec_size,
                           int (*cb)(const ntfs_attr_t* a, void* ctx), void* ctx) {
    if (!rec || rec_size < 48) return -1;
    uint16_t first_off = read_le16(rec + 20);
    if (first_off >= rec_size) return -1;
    uint32_t pos = first_off;
    while (pos + 16 <= rec_size) {
        uint32_t type = read_le32(rec + pos);
        if (type == NTFS_ATTR_END) break;
        uint32_t len = read_le32(rec + pos + 4);
        if (len < 16 || len > rec_size - pos) break;
        uint8_t non_res = rec[pos + 8];
        ntfs_attr_t a;
        memset(&a, 0, sizeof(a));
        a.type = type;
        a.non_resident = non_res;
        if (non_res == 0) {
            uint32_t val_len = read_le32(rec + pos + 16);
            uint16_t val_off = read_le16(rec + pos + 20);
            if ((uint32_t)val_off + val_len > len) break;
            a.value = rec + pos + val_off;
            a.value_len = val_len;
            a.real_size = val_len;
        } else {
            a.start_vcn = read_le64(rec + pos + 16);
            uint64_t end_vcn = read_le64(rec + pos + 24);
            uint16_t run_off = read_le16(rec + pos + 32);
            a.real_size = read_le64(rec + pos + 48);
            a.alloc_size = read_le64(rec + pos + 40);
            (void)end_vcn;
            if ((uint32_t)run_off + 1 <= len) {
                a.value = rec + pos + run_off;   /* packed runs */
                a.value_len = len - run_off;     /* upper bound for run parsing */
            }
        }
        int rc = cb(&a, ctx);
        if (rc != 0) return rc;
        pos += len;
    }
    return 0;
}

/* Find the first attribute of a given type. */
typedef struct {
    uint32_t want_type;
    const ntfs_attr_t* found;
} attr_find_ctx_t;

static int find_attr_cb(const ntfs_attr_t* a, void* vctx) {
    attr_find_ctx_t* c = (attr_find_ctx_t*)vctx;
    if (a->type == c->want_type) { c->found = a; return 1; }
    return 0;
}

static const ntfs_attr_t* ntfs_find_attr(const uint8_t* rec, uint32_t rec_size, uint32_t type) {
    attr_find_ctx_t c = { type, NULL };
    ntfs_iter_attrs(rec, rec_size, find_attr_cb, &c);
    return c.found;
}

/* ===================== $FILE_NAME / directory index ===================== */

/* Decode a UTF-16LE name into UTF-8. */
static void utf16le_to_utf8(const uint8_t* src, uint32_t nchars, char* dst, size_t dst_cap) {
    if (!dst || dst_cap == 0) return;
    size_t out = 0;
    for (uint32_t i = 0; i < nchars && out + 4 < dst_cap; i++) {
        uint16_t w = read_le16(src + i * 2);
        if (w == 0) break;
        if (w < 0x80) {
            dst[out++] = (char)w;
        } else if (w < 0x800) {
            dst[out++] = (char)(0xC0 | (w >> 6));
            dst[out++] = (char)(0x80 | (w & 0x3F));
        } else {
            dst[out++] = (char)(0xE0 | (w >> 12));
            dst[out++] = (char)(0x80 | ((w >> 6) & 0x3F));
            dst[out++] = (char)(0x80 | (w & 0x3F));
        }
    }
    if (out >= dst_cap) out = dst_cap - 1;
    dst[out] = '\0';
}

static int ntfs_utf8_eq_ci(const char* a, const char* b) {
    /* simple ASCII case-insensitive compare; NTFS names are typically Win32. */
    while (*a && *b) {
        char ca = *a, cb = *b;
        if (ca >= 'a' && ca <= 'z') ca -= 32;
        if (cb >= 'a' && cb <= 'z') cb -= 32;
        if (ca != cb) return 0;
        a++; b++;
    }
    return (*a == '\0' && *b == '\0') ? 1 : 0;
}

/* Parse one INDEX_ENTRY. entry points at the start of the entry; returns the
 * entry's MFT reference, name (UTF-8), and is_dir flag via out. Returns 0 if
 * the entry holds a real file name (not END), -1 if it's END/no key. */
static int ntfs_parse_index_entry(const uint8_t* entry, uint32_t node_base,
                                  ntfs_dirent_t* out) {
    if (!entry) return -1;
    uint16_t key_len = read_le16(entry + 10);
    uint16_t flags = read_le16(entry + 12);
    if (flags & NTFS_IDX_ENTRY_END) return -1;
    if (key_len < 66) return -1;   /* need at least the FILE_NAME header */

    /* For a directory index entry, the first 8 bytes are the file reference of
     * the file this entry describes (low 48 bits = MFT record number). The key
     * (a $FILE_NAME value) begins at entry+16. */
    out->mft_ref = read_le64(entry + 0) & 0x0000FFFFFFFFFFFFULL;
    const uint8_t* fn = entry + 16;
    uint8_t name_len = fn[64];          /* UTF-16 chars */
    (void)fn[65];                       /* namespace */
    if (name_len == 0) return -1;

    out->name_len = name_len;
    utf16le_to_utf8(fn + 66, name_len, out->name, sizeof(out->name));
    out->is_dir = 0;   /* resolved lazily from the child MFT record */
    (void)node_base;
    return 0;
}

/* Enumerate all directory entries from $INDEX_ROOT + $INDEX_ALLOCATION of the
 * MFT record `rec`. Caller-provided callback receives each entry. */
typedef int (*ntfs_dirent_cb)(const ntfs_dirent_t* de, void* ctx);

static int ntfs_enumerate_index(ntfs_sb_priv_t* priv, const uint8_t* rec,
                                uint32_t rec_size, ntfs_dirent_cb cb, void* ctx) {
    const ntfs_attr_t* root_attr = ntfs_find_attr(rec, rec_size, NTFS_ATTR_INDEX_ROOT);
    if (!root_attr || !root_attr->value || root_attr->value_len < 32) return -1;

    /* $INDEX_ROOT value layout:
     *   0: attr_type(u32)  4: collation(u32)  8: bytes_per_block(u32)
     *  12: clusters_per_block(u8)  13: pad[3]
     *  16: index header { entries_offset(u32), index_size(u32),
     *                      allocated_size(u32), flags(u8), pad[3] }
     *  entries begin at 16 + entries_offset
     */
    const uint8_t* root_val = root_attr->value;
    uint32_t entries_off = read_le32(root_val + 16);
    uint32_t idx_size = read_le32(root_val + 20);
    (void)idx_size;
    uint32_t entries_base = 16U + entries_off;
    if (entries_base >= root_attr->value_len) return -1;

    /* iterate entries in $INDEX_ROOT */
    uint32_t pos = entries_base;
    while (pos + 16 <= root_attr->value_len) {
        const uint8_t* e = root_val + pos;
        uint16_t e_len = read_le16(e + 8);
        uint16_t flags = read_le16(e + 12);
        if (e_len < 16 || pos + e_len > root_attr->value_len) break;
        if (!(flags & NTFS_IDX_ENTRY_END)) {
            ntfs_dirent_t de;
            memset(&de, 0, sizeof(de));
            if (ntfs_parse_index_entry(e, 0, &de) == 0) {
                int rc = cb(&de, ctx);
                if (rc != 0) return rc;
            }
        }
        if (flags & NTFS_IDX_ENTRY_END) break;
        pos += e_len;
    }

    /* If the index has a $INDEX_ALLOCATION (large directory), walk every
     * index block and collect leaf entries. */
    const ntfs_attr_t* alloc_attr = ntfs_find_attr(rec, rec_size, NTFS_ATTR_INDEX_ALLOC);
    if (alloc_attr && alloc_attr->non_resident && alloc_attr->value) {
        ntfs_run_t* runs = NULL;
        uint32_t run_count = 0;
        if (ntfs_parse_runs(alloc_attr->value,
                            alloc_attr->value + alloc_attr->value_len,
                            &runs, &run_count) == 0 && runs) {
            for (uint32_t r = 0; r < run_count; r++) {
                if (runs[r].lcn < 0) continue;
                for (uint64_t c = 0; c < runs[r].length; c++) {
                    int64_t lcn = runs[r].lcn + (int64_t)c;
                    if (ntfs_read_cluster(priv, lcn, priv->io_cluster_buf) != 0) continue;
                    /* INDX block: apply fixups, then parse entries. */
                    if (read_le32(priv->io_cluster_buf) != 0x58444E49U /* "INDX" */) continue;
                    ntfs_apply_fixups(priv->io_cluster_buf, priv->cluster_size, priv->bytes_per_sector);
                    uint32_t ih_off = read_le32(priv->io_cluster_buf + 24);  /* entries_offset within index header */
                    uint32_t ih_base = 24U + ih_off;
                    if (ih_base >= priv->cluster_size) continue;
                    uint32_t ip = ih_base;
                    while (ip + 16 <= priv->cluster_size) {
                        const uint8_t* e = priv->io_cluster_buf + ip;
                        uint16_t e_len = read_le16(e + 8);
                        uint16_t flags = read_le16(e + 12);
                        if (e_len < 16 || ip + e_len > priv->cluster_size) break;
                        if (!(flags & NTFS_IDX_ENTRY_END)) {
                            ntfs_dirent_t de;
                            memset(&de, 0, sizeof(de));
                            if (ntfs_parse_index_entry(e, 0, &de) == 0) {
                                int rc = cb(&de, ctx);
                                if (rc != 0) { kfree(runs); return rc; }
                            }
                        }
                        if (flags & NTFS_IDX_ENTRY_END) break;
                        ip += e_len;
                    }
                }
            }
            kfree(runs);
        }
    }

    return 0;
}

/* ===================== Build file $DATA descriptor ===================== */

static ntfs_data_t* ntfs_build_data(ntfs_sb_priv_t* priv, const uint8_t* rec, uint32_t rec_size) {
    (void)priv;
    const ntfs_attr_t* data = ntfs_find_attr(rec, rec_size, NTFS_ATTR_DATA);
    if (!data) return NULL;   /* empty file / directory has no $DATA */

    ntfs_data_t* d = (ntfs_data_t*)kmalloc(sizeof(ntfs_data_t));
    if (!d) return NULL;
    memset(d, 0, sizeof(*d));
    d->real_size = data->real_size;

    if (!data->non_resident) {
        /* resident $DATA: copy the value bytes */
        if (data->value_len == 0) {
            d->is_resident = 1;
            d->resident_data = NULL;
            d->resident_len = 0;
            return d;
        }
        uint8_t* copy = (uint8_t*)kmalloc(data->value_len);
        if (!copy) { kfree(d); return NULL; }
        memcpy(copy, data->value, data->value_len);
        d->is_resident = 1;
        d->resident_data = copy;
        d->resident_len = data->value_len;
        return d;
    }

    /* non-resident $DATA: decode runs */
    if (!data->value) { kfree(d); return NULL; }
    if (ntfs_parse_runs(data->value, data->value + data->value_len,
                        &d->runs, &d->run_count) != 0) {
        kfree(d); return NULL;
    }
    d->is_resident = 0;
    return d;
}

static void ntfs_free_data(ntfs_data_t* d) {
    if (!d) return;
    if (d->resident_data) kfree(d->resident_data);
    if (d->runs) kfree(d->runs);
    kfree(d);
}

/* Read a child MFT record and derive is_dir + size for an inode. */
static int ntfs_stat_record(ntfs_sb_priv_t* priv, uint64_t mft_ref,
                            uint8_t* is_dir, uint32_t* size,
                            char* name_out, size_t name_cap) {
    (void)name_out; (void)name_cap;
    if (ntfs_read_mft_record(priv, mft_ref, priv->mft_buf) != 0) return -1;
    uint16_t flags = read_le16(priv->mft_buf + 22);
    *is_dir = (flags & NTFS_MFT_REC_FLAG_DIR) ? 1 : 0;

    /* file size = real size of $DATA (0 for directories / empty files) */
    uint64_t rsize = 0;
    const ntfs_attr_t* data = ntfs_find_attr(priv->mft_buf, priv->mft_record_size, NTFS_ATTR_DATA);
    if (data) rsize = data->real_size;
    *size = (rsize > 0xFFFFFFFFULL) ? 0xFFFFFFFFU : (uint32_t)rsize;
    return 0;
}

/* ===================== VFS inode construction ===================== */

static vfs_file_operations_t ntfs_file_ops;
static vfs_file_operations_t ntfs_dir_ops;
static vfs_inode_operations_t ntfs_dir_iops;
static vfs_inode_operations_t ntfs_file_iops;
static vfs_superblock_operations_t ntfs_sb_ops;

static uint32_t ntfs_next_ino = 300000;
static uint32_t ntfs_alloc_ino(void) { return ntfs_next_ino++; }

static vfs_inode_t* ntfs_new_inode(vfs_superblock_t* sb, uint64_t mft_ref,
                                   uint32_t size, uint8_t is_dir, uint8_t is_root,
                                   const char* name) {
    vfs_inode_t* inode = (vfs_inode_t*)kmalloc(sizeof(vfs_inode_t));
    ntfs_inode_priv_t* priv = (ntfs_inode_priv_t*)kmalloc(sizeof(ntfs_inode_priv_t));
    if (!inode || !priv) {
        if (inode) kfree(inode);
        if (priv) kfree(priv);
        return NULL;
    }
    memset(inode, 0, sizeof(*inode));
    memset(priv, 0, sizeof(*priv));
    priv->mft_ref = mft_ref;
    priv->size = size;
    priv->is_dir = is_dir ? 1 : 0;
    priv->is_root = is_root ? 1 : 0;
    if (name) {
        strncpy(priv->name, name, sizeof(priv->name) - 1);
    }
    inode->i_ino = is_root ? 2 : ntfs_alloc_ino();
    inode->i_mode = is_dir ? (FS_DIRECTORY | 0755) : (FS_FILE | 0644);
    inode->i_perm = is_dir ? 0755 : 0644;
    inode->i_size = is_dir ? 0 : size;
    inode->i_blocks = (size + ((ntfs_sb_priv_t*)sb->private_data)->cluster_size - 1) /
                      ((ntfs_sb_priv_t*)sb->private_data)->cluster_size;
    inode->i_nlink = is_dir ? 2 : 1;
    inode->private_data = priv;
    inode->sb = sb;
    inode->fops = is_dir ? &ntfs_dir_ops : &ntfs_file_ops;
    inode->iops = is_dir ? &ntfs_dir_iops : &ntfs_file_iops;
    return inode;
}

/* ===================== Lookup ===================== */

typedef struct {
    const char* target;
    uint64_t    out_mft_ref;
    uint8_t     out_found;
    char        out_name[256];
} lookup_ctx_t;

static int lookup_dirent_cb(const ntfs_dirent_t* de, void* vctx) {
    lookup_ctx_t* c = (lookup_ctx_t*)vctx;
    if (ntfs_utf8_eq_ci(de->name, c->target)) {
        c->out_found = 1;
        c->out_mft_ref = de->mft_ref;
        strncpy(c->out_name, de->name, sizeof(c->out_name) - 1);
        return 1;
    }
    return 0;
}

static int ntfs_iops_lookup(vfs_inode_t* dir, const char* name, vfs_inode_t** result) {
    if (!dir || !name || !result || !dir->sb || !dir->private_data) return -1;
    ntfs_inode_priv_t* dpriv = (ntfs_inode_priv_t*)dir->private_data;
    if (!dpriv->is_dir) return -1;
    ntfs_sb_priv_t* priv = (ntfs_sb_priv_t*)dir->sb->private_data;

    if (ntfs_read_mft_record(priv, dpriv->mft_ref, priv->mft_buf) != 0) return -1;
    lookup_ctx_t ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.target = name;
    if (ntfs_enumerate_index(priv, priv->mft_buf, priv->mft_record_size,
                             lookup_dirent_cb, &ctx) != 0 && !ctx.out_found) {
        return -1;
    }
    if (!ctx.out_found) return -1;

    uint8_t is_dir = 0;
    uint32_t size = 0;
    if (ntfs_stat_record(priv, ctx.out_mft_ref, &is_dir, &size, NULL, 0) != 0) return -1;

    vfs_inode_t* child = ntfs_new_inode(dir->sb, ctx.out_mft_ref, size, is_dir, 0, ctx.out_name);
    if (!child) return -1;
    *result = child;
    return 0;
}

/* ===================== Directory open / readdir ===================== */

typedef struct {
    ntfs_dirent_t* items;
    uint32_t count;
    uint32_t cap;
} collect_ctx_t;

static int collect_dirent_cb(const ntfs_dirent_t* de, void* vctx) {
    collect_ctx_t* c = (collect_ctx_t*)vctx;
    if (c->count >= c->cap) {
        uint32_t ncap = c->cap ? c->cap * 2 : 16;
        ntfs_dirent_t* n = (ntfs_dirent_t*)kmalloc(sizeof(ntfs_dirent_t) * ncap);
        if (!n) return -1;
        if (c->items) {
            memcpy(n, c->items, sizeof(ntfs_dirent_t) * c->count);
            kfree(c->items);
        }
        c->items = n;
        c->cap = ncap;
    }
    c->items[c->count++] = *de;
    return 0;
}

static int ntfs_dir_open(vfs_inode_t* inode, vfs_file_t* file) {
    if (!inode || !file || !inode->sb || !inode->private_data) return -1;
    ntfs_inode_priv_t* ipriv = (ntfs_inode_priv_t*)inode->private_data;
    ntfs_sb_priv_t* priv = (ntfs_sb_priv_t*)inode->sb->private_data;

    if (ntfs_read_mft_record(priv, ipriv->mft_ref, priv->mft_buf) != 0) return -1;

    collect_ctx_t c;
    memset(&c, 0, sizeof(c));
    if (ntfs_enumerate_index(priv, priv->mft_buf, priv->mft_record_size,
                             collect_dirent_cb, &c) != 0) {
        if (c.items) kfree(c.items);
        return -1;
    }
    /* resolve is_dir for each entry */
    for (uint32_t i = 0; i < c.count; i++) {
        uint8_t isd = 0;
        uint32_t sz = 0;
        if (ntfs_stat_record(priv, c.items[i].mft_ref, &isd, &sz, NULL, 0) == 0) {
            c.items[i].is_dir = isd;
        }
    }

    ntfs_dir_iter_t* it = (ntfs_dir_iter_t*)kmalloc(sizeof(ntfs_dir_iter_t));
    if (!it) { if (c.items) kfree(c.items); return -1; }
    it->entries = c.items;
    it->count = c.count;
    it->pos = 0;
    file->private_data = it;
    file->f_pos = 0;
    return 0;
}

static int ntfs_dir_close(vfs_file_t* file) {
    if (file && file->private_data) {
        ntfs_dir_iter_t* it = (ntfs_dir_iter_t*)file->private_data;
        if (it->entries) kfree(it->entries);
        kfree(it);
        file->private_data = NULL;
    }
    return 0;
}

static int ntfs_dir_readdir(vfs_file_t* file, void* dirent_ptr, uint32_t* bytes_read) {
    if (!file || !dirent_ptr || !bytes_read || !file->private_data) return -1;
    *bytes_read = 0;
    ntfs_dir_iter_t* it = (ntfs_dir_iter_t*)file->private_data;
    if (it->pos >= it->count) return 0;
    struct vfs_dirent* out = (struct vfs_dirent*)dirent_ptr;
    ntfs_dirent_t* de = &it->entries[it->pos++];
    memset(out, 0, sizeof(*out));
    out->d_ino = (uint32_t)de->mft_ref;
    out->d_type = de->is_dir ? FS_DIRECTORY : FS_FILE;
    strncpy(out->d_name, de->name, sizeof(out->d_name) - 1);
    out->d_namelen = (uint8_t)strlen(out->d_name);
    *bytes_read = sizeof(*out);
    return 0;
}

/* ===================== File open / read ===================== */

static int ntfs_file_open(vfs_inode_t* inode, vfs_file_t* file) {
    if (!inode || !file || !inode->sb || !inode->private_data) return -1;
    ntfs_inode_priv_t* ipriv = (ntfs_inode_priv_t*)inode->private_data;
    ntfs_sb_priv_t* priv = (ntfs_sb_priv_t*)inode->sb->private_data;

    if (ntfs_read_mft_record(priv, ipriv->mft_ref, priv->mft_buf) != 0) return -1;
    ntfs_data_t* d = ntfs_build_data(priv, priv->mft_buf, priv->mft_record_size);
    if (!d) {
        /* no $DATA: empty file; represent as resident zero-length */
        d = (ntfs_data_t*)kmalloc(sizeof(ntfs_data_t));
        if (!d) return -1;
        memset(d, 0, sizeof(*d));
        d->is_resident = 1;
        d->real_size = 0;
    }
    file->private_data = d;
    file->f_pos = 0;
    return 0;
}

static int ntfs_file_close(vfs_file_t* file) {
    if (file && file->private_data) {
        ntfs_free_data((ntfs_data_t*)file->private_data);
        file->private_data = NULL;
    }
    return 0;
}

static int ntfs_file_lseek(vfs_file_t* file, uint32_t offset, int whence) {
    if (!file || !file->f_inode) return -1;
    uint32_t sz = file->f_inode->i_size;
    uint32_t np = file->f_pos;
    if (whence == 0) np = offset;
    else if (whence == 1) np = file->f_pos + offset;
    else if (whence == 2) np = sz + offset;
    else return -1;
    file->f_pos = np;
    return 0;
}

static int ntfs_file_read(vfs_file_t* file, void* buf, uint32_t size, uint32_t* bytes_read) {
    if (!file || !buf || !bytes_read || !file->f_inode || !file->private_data) return -1;
    *bytes_read = 0;
    ntfs_inode_priv_t* ipriv = (ntfs_inode_priv_t*)file->f_inode->private_data;
    ntfs_sb_priv_t* priv = (ntfs_sb_priv_t*)file->f_inode->sb->private_data;
    ntfs_data_t* d = (ntfs_data_t*)file->private_data;

    /* logical size = real_size clamped to the inode's i_size (32-bit VFS) */
    uint32_t logical = (uint32_t)((d->real_size > 0xFFFFFFFFULL) ? 0xFFFFFFFFU : d->real_size);
    if (logical > ipriv->size) logical = ipriv->size;
    if (file->f_pos >= logical || size == 0) return 0;

    uint32_t want = size;
    if ((uint64_t)file->f_pos + want > logical) want = logical - file->f_pos;

    if (d->is_resident) {
        uint32_t avail = d->resident_len - file->f_pos;
        if (avail == 0) return 0;
        uint32_t chunk = want;
        if (chunk > avail) chunk = avail;
        if (d->resident_data) {
            memcpy(buf, d->resident_data + file->f_pos, chunk);
        } else {
            memset(buf, 0, chunk);
        }
        file->f_pos += chunk;
        *bytes_read = chunk;
        return 0;
    }

    /* non-resident: read via runs */
    uint8_t* dst = (uint8_t*)buf;
    uint32_t done = 0;
    while (done < want) {
        uint32_t chunk = want - done;
        if (chunk > priv->cluster_size) chunk = priv->cluster_size;
        uint32_t got = 0;
        /* ntfs_read_run_data reads exactly `chunk` bytes from offset f_pos+done */
        if (ntfs_read_run_data(priv, d->runs, d->run_count, 0,
                               (uint64_t)file->f_pos + done, chunk, dst + done) != 0) {
            break;
        }
        got = chunk;
        done += got;
    }
    file->f_pos += done;
    *bytes_read = done;
    return 0;
}

/* ===================== Superblock ops ===================== */

static int ntfs_sb_sync(vfs_superblock_t* sb) {
    if (!sb || !sb->s_disk || !sb->s_disk->flush) return 0;
    return sb->s_disk->flush(sb->s_disk);
}

static void ntfs_sb_put_super(vfs_superblock_t* sb) {
    if (!sb || !sb->private_data) return;
    ntfs_sb_priv_t* priv = (ntfs_sb_priv_t*)sb->private_data;
    if (priv->mft_runs) kfree(priv->mft_runs);
    if (priv->sector_buf) kfree(priv->sector_buf);
    if (priv->mft_buf) kfree(priv->mft_buf);
    if (priv->cluster_buf) kfree(priv->cluster_buf);
    if (priv->io_cluster_buf) kfree(priv->io_cluster_buf);
    kfree(priv);
    sb->private_data = NULL;
}

static int ntfs_get_label(vfs_superblock_t* sb, char* buf, size_t size) {
    if (!sb || !sb->private_data || !buf || size == 0) return -1;
    ntfs_sb_priv_t* priv = (ntfs_sb_priv_t*)sb->private_data;
    buf[0] = '\0';
    if (ntfs_read_mft_record(priv, NTFS_MFT_REC_VOLUME, priv->mft_buf) != 0) return 0;
    const ntfs_attr_t* label = ntfs_find_attr(priv->mft_buf, priv->mft_record_size, NTFS_ATTR_VOLUME_LABEL);
    if (label && label->value && label->value_len >= 2) {
        uint32_t nchars = label->value_len / 2;
        utf16le_to_utf8(label->value, nchars, buf, size);
    }
    return 0;
}

static int ntfs_set_label(vfs_superblock_t* sb, const char* label) {
    (void)sb; (void)label;
    return -1;   /* read-only driver */
}

/* ===================== Boot sector validation ===================== */

static int ntfs_is_valid_boot(const uint8_t sec[512], uint16_t* bps, uint8_t* spc_raw,
                              int8_t* clusters_per_mft) {
    if (sec[510] != NTFS_BOOT_MAGIC0 || sec[511] != NTFS_BOOT_MAGIC1) return 0;
    if (memcmp(sec + 3, NTFS_OEM_NAME, 8) != 0) return 0;
    uint16_t b = read_le16(sec + 0x0B);
    if (b != 512 && b != 1024 && b != 4096) return 0;
    *bps = b;
    *spc_raw = sec[0x0D];
    *clusters_per_mft = (int8_t)sec[0x40];
    if (*spc_raw == 0) return 0;
    return 1;
}

/* ===================== Mount ===================== */

int ntfs_mount(disk_t* disk, vfs_superblock_t** out_sb) {
    if (!disk || !out_sb || !disk->read) return -1;

    {
        char dbg[64];
        snprintf(dbg, sizeof(dbg), "[NTFS] mount probe: %d partitions\n", disk->partition_count);
        serial_puts(dbg);
    }

    uint8_t sec[512];
    uint64_t chosen_lba = 0;
    int found = 0;
    uint16_t bps = 0;
    uint8_t spc_raw = 0;
    int8_t cpmr = 0;

    for (int p = 0; p < disk->partition_count; p++) {
        uint8_t ptype = disk->partitions[p].type;
        if (ptype == 0x07 || disk->partitions[p].is_gpt) {
            uint64_t plba = disk->partitions[p].start_lba;
            if (disk->read(disk, plba, 1, sec) != 0) {
                char dbg[96];
                snprintf(dbg, sizeof(dbg), "[NTFS] part %d type=0x%02x LBA=%llu: read failed\n",
                         p, ptype, (unsigned long long)plba);
                serial_puts(dbg);
            } else if (ntfs_is_valid_boot(sec, &bps, &spc_raw, &cpmr)) {
                chosen_lba = plba;
                found = 1;
                break;
            } else {
                char dbg[96];
                snprintf(dbg, sizeof(dbg), "[NTFS] part %d type=0x%02x LBA=%llu: boot probe failed\n",
                         p, ptype, (unsigned long long)plba);
                serial_puts(dbg);
            }
        }
    }
    if (!found) {
        if (disk->read(disk, 0, 1, sec) == 0 &&
            ntfs_is_valid_boot(sec, &bps, &spc_raw, &cpmr)) {
            chosen_lba = 0;
            found = 1;
        }
    }
    if (!found) {
        serial_puts("[NTFS] mount: no valid NTFS boot sector on disk\n");
        return -1;
    }
    {
        char dbg[96];
        snprintf(dbg, sizeof(dbg), "[NTFS] boot OK: LBA=%llu bps=%u spc=%u\n",
                 (unsigned long long)chosen_lba, bps, spc_raw);
        serial_puts(dbg);
    }

    ntfs_sb_priv_t* priv = (ntfs_sb_priv_t*)kmalloc(sizeof(ntfs_sb_priv_t));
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
    priv->part_sectors = disk->sectors;
    priv->bytes_per_sector = bps;
    int8_t spc_s = (int8_t)spc_raw;
    if (spc_s < 0) priv->sectors_per_cluster = 1U << (-spc_s);
    else priv->sectors_per_cluster = spc_raw;
    priv->cluster_size = priv->bytes_per_sector * priv->sectors_per_cluster;

    if (cpmr < 0) priv->mft_record_size = 1U << (-cpmr);
    else priv->mft_record_size = (uint32_t)cpmr * priv->cluster_size;
    if (priv->mft_record_size == 0) { kfree(priv); kfree(sb); return -1; }

    /* MFT logical cluster number (offset 0x30, int64 in sectors? No: it is the
     * LCN of the first cluster of $MFT, as a 64-bit signed cluster number). */
    int64_t mft_lcn = (int64_t)read_le64(sec + 0x30);
    priv->mft_lba = priv->part_lba + (uint64_t)mft_lcn * priv->sectors_per_cluster;

    priv->sector_buf = (uint8_t*)kmalloc(priv->bytes_per_sector);
    priv->mft_buf = (uint8_t*)kmalloc(priv->mft_record_size);
    priv->cluster_buf = (uint8_t*)kmalloc(priv->cluster_size);
    priv->io_cluster_buf = (uint8_t*)kmalloc(priv->cluster_size);
    if (!priv->sector_buf || !priv->mft_buf ||
        !priv->cluster_buf || !priv->io_cluster_buf) {
        ntfs_sb_put_super(sb);
        kfree(sb);
        return -1;
    }

    /* Bootstrap: read record 0 ($MFT) directly from mft_lba, parse its
     * non-resident $DATA to get the run list covering the whole MFT. */
    if (ntfs_read_sectors(priv, priv->mft_lba,
                          priv->mft_record_size / priv->bytes_per_sector,
                          priv->mft_buf) != 0) {
        ntfs_sb_put_super(sb);
        kfree(sb);
        return -1;
    }
    if (read_le32(priv->mft_buf) != 0x454C4946U /* "FILE" */) {
        ntfs_sb_put_super(sb);
        kfree(sb);
        return -1;
    }
    ntfs_apply_fixups(priv->mft_buf, priv->mft_record_size, priv->bytes_per_sector);

    const ntfs_attr_t* mft_data = ntfs_find_attr(priv->mft_buf, priv->mft_record_size, NTFS_ATTR_DATA);
    if (!mft_data || !mft_data->non_resident || !mft_data->value) {
        ntfs_sb_put_super(sb);
        kfree(sb);
        return -1;
    }
    if (ntfs_parse_runs(mft_data->value, mft_data->value + mft_data->value_len,
                        &priv->mft_runs, &priv->mft_run_count) != 0) {
        ntfs_sb_put_super(sb);
        kfree(sb);
        return -1;
    }
    priv->mft_total_vcn = 0;
    for (uint32_t i = 0; i < priv->mft_run_count; i++) priv->mft_total_vcn += priv->mft_runs[i].length;

    sb->s_magic = 0x4E544653U; /* "NTFS" */
    sb->s_blocksize = priv->cluster_size;
    sb->s_blocks = (uint32_t)(priv->mft_total_vcn & 0xFFFFFFFFU);
    sb->s_inodes = 0;
    sb->s_disk = disk;
    sb->private_data = priv;
    sb->sops = &ntfs_sb_ops;

    /* Root directory = MFT record 5. */
    uint8_t root_is_dir = 0;
    uint32_t root_size = 0;
    if (ntfs_stat_record(priv, NTFS_MFT_REC_ROOT, &root_is_dir, &root_size, NULL, 0) != 0) {
        ntfs_sb_put_super(sb);
        kfree(sb);
        return -1;
    }
    vfs_inode_t* root = ntfs_new_inode(sb, NTFS_MFT_REC_ROOT, root_size, root_is_dir, 1, "/");
    if (!root) {
        ntfs_sb_put_super(sb);
        kfree(sb);
        return -1;
    }
    sb->s_root = root;
    ntfs_get_label(sb, sb->s_label, sizeof(sb->s_label));
    *out_sb = sb;
    return 0;
}

/* ===================== Static op tables ===================== */

static vfs_file_operations_t ntfs_file_ops = {
    .open = ntfs_file_open,
    .read = ntfs_file_read,
    .write = NULL,
    .lseek = ntfs_file_lseek,
    .close = ntfs_file_close,
    .readdir = NULL,
};

static vfs_file_operations_t ntfs_dir_ops = {
    .open = ntfs_dir_open,
    .read = NULL,
    .write = NULL,
    .lseek = NULL,
    .close = ntfs_dir_close,
    .readdir = ntfs_dir_readdir,
};

static vfs_inode_operations_t ntfs_dir_iops = {
    .lookup = ntfs_iops_lookup,
    .create = NULL,
    .mkdir = NULL,
    .rmdir = NULL,
    .unlink = NULL,
    .link = NULL,
    .rename = NULL,
    .truncate = NULL,
};

static vfs_inode_operations_t ntfs_file_iops = {
    .lookup = NULL,
    .create = NULL,
    .mkdir = NULL,
    .rmdir = NULL,
    .unlink = NULL,
    .link = NULL,
    .rename = NULL,
    .truncate = NULL,
};

static vfs_superblock_operations_t ntfs_sb_ops = {
    .read_inode = NULL,
    .write_inode = NULL,
    .sync = ntfs_sb_sync,
    .put_super = ntfs_sb_put_super,
    .get_label = ntfs_get_label,
    .set_label = ntfs_set_label,
};

/* ===================== Registration ===================== */

static vfs_filesystem_t ntfs_fs = {
    .name = "ntfs",
    .magic = 0x4E544653U,
    .mount = ntfs_mount,
};

int ntfs_init(void) {
    return vfs_register_fs(&ntfs_fs);
}
