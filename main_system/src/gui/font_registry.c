#include "gui/font.h"
#include "drivers/serial.h"
#include "kernel/memory.h"
#include "fs/vfs.h"
#include "lib/string.h"

static font_family_t g_families[FONT_MAX_FAMILIES];
static int g_family_count = 0;
static int g_active_index = -1;

int font_family_count(void) {
    return g_family_count;
}

const font_family_t* font_family_get(int index) {
    if (index < 0 || index >= g_family_count) return NULL;
    return &g_families[index];
}

const font_family_t* font_family_find(const char* name) {
    if (!name) return NULL;
    for (int i = 0; i < g_family_count; i++) {
        if (strcmp(g_families[i].name, name) == 0) return &g_families[i];
    }
    return NULL;
}

const font_family_t* font_get_active(void) {
    if (g_active_index < 0 || g_active_index >= g_family_count) return NULL;
    return &g_families[g_active_index];
}

static void build_size_path(const char* family_dir, uint32_t px,
                            char* out, size_t out_size) {
    size_t pos = 0;
    const char* p = family_dir;
    while (*p && pos < out_size - 1) out[pos++] = *p++;
    const char* mid = "/font_";
    while (*mid && pos < out_size - 1) out[pos++] = *mid++;
    char num[12];
    int n = 0;
    if (px == 0) {
        num[n++] = '0';
    } else {
        char tmp[12];
        int t = 0;
        uint32_t v = px;
        while (v > 0) { tmp[t++] = '0' + (v % 10); v /= 10; }
        for (int i = t - 1; i >= 0; i--) num[n++] = tmp[i];
    }
    for (int i = 0; i < n && pos < out_size - 1; i++) out[pos++] = num[i];
    const char* ext = ".pfont";
    while (*ext && pos < out_size - 1) out[pos++] = *ext++;
    out[pos] = '\0';
}

static int parse_sizes(const char* path, uint32_t* out, int max) {
    struct vfs_file* f = NULL;
    if (vfs_open(path, FS_O_RDONLY, &f) != 0 || !f) return 0;

    char buf[512];
    uint32_t br = 0;
    vfs_read(f, buf, sizeof(buf) - 1, &br);
    vfs_close(f);
    buf[br] = '\0';

    int count = 0;
    char* p = buf;
    while (*p && count < max) {
        char* nl = p;
        while (*nl && *nl != '\n') nl++;
        char saved = *nl;
        *nl = '\0';

        if (strncmp(p, "sizes=", 6) == 0) {
            char* q = p + 6;
            while (*q && count < max) {
                while (*q == ' ' || *q == '\t') q++;
                if (*q < '0' || *q > '9') break;
                uint32_t v = 0;
                while (*q >= '0' && *q <= '9') { v = v * 10 + (uint32_t)(*q - '0'); q++; }
                out[count++] = v;
                if (*q == ',') q++;
                else break;
            }
        }
        *nl = saved;
        if (saved == '\0') break;
        p = nl + 1;
    }
    return count;
}

static void detect_family_coverage(font_family_t* fam) {
    for (int s = 0; s < fam->count; s++) {
        pfont_t* pf = fam->sizes[s];
        for (uint32_t g = 0; g < pf->hdr.glyph_count; g++) {
            uint32_t cp = pf->glyphs[g].codepoint;
            if (cp >= 0x0041 && cp <= 0x007A) fam->has_latin = 1;
            if (cp >= 0x0410 && cp <= 0x044F) fam->has_cyrillic = 1;
            if (cp >= 0x0391 && cp <= 0x03C9) fam->has_greek = 1;
        }
    }
}

static font_family_t* get_or_create_family(const char* name) {
    font_family_t* fam = NULL;
    for (int i = 0; i < g_family_count; i++) {
        if (strcmp(g_families[i].name, name) == 0) { fam = &g_families[i]; break; }
    }
    if (!fam) {
        if (g_family_count >= FONT_MAX_FAMILIES) return NULL;
        fam = &g_families[g_family_count];
        memset(fam, 0, sizeof(*fam));
        int nlen = 0;
        while (name[nlen] && nlen < FONT_MAX_FAMILY_NAME - 1) {
            fam->name[nlen] = name[nlen];
            nlen++;
        }
        fam->name[nlen] = '\0';
        g_family_count++;
    }
    return fam;
}

int font_registry_register_memory(const char* family, uint32_t px,
                                   const void* data, uint32_t size) {
    if (!family || !family[0] || px == 0 || !data || size == 0) return -1;

    font_family_t* fam = get_or_create_family(family);
    if (!fam) return -2;
    if (fam->count >= FONT_MAX_SIZES) return -3;

    for (int i = 0; i < fam->count; i++) {
        if (fam->px_sizes[i] == px) return 0;
    }

    pfont_t* pf = (pfont_t*)kmalloc(sizeof(pfont_t));
    if (!pf) return -4;

    if (font_load_from_memory(pf, data, size) != 0) {
        kfree(pf);
        return -5;
    }

    fam->sizes[fam->count] = pf;
    fam->px_sizes[fam->count] = px;
    fam->count++;

    detect_family_coverage(fam);

    serial_puts("[FONT] registered family ");
    serial_puts(family);
    serial_puts(", ");
    serial_puts_num(px);
    serial_puts("px\n");

    if (g_active_index < 0) {
        font_set_active(fam->name);
    }
    return 0;
}

int font_registry_scan(const char* dir) {
    g_family_count = 0;
    g_active_index = -1;

    if (!dir || !dir[0]) return -1;

    struct vfs_file* d = NULL;
    if (vfs_open(dir, FS_O_RDONLY | FS_O_DIRECTORY, &d) != 0 || !d) {
        serial_puts("[FONT] registry: cannot open ");
        serial_puts(dir);
        serial_puts("\n");
        return -1;
    }

    struct vfs_dirent de;
    uint32_t br = 0;

    while (vfs_readdir(d, &de, &br) == 0 && br > 0) {
        if (g_family_count >= FONT_MAX_FAMILIES) break;
        if (de.d_name[0] == '.') continue;

        char family_dir[256];
        size_t pos = 0;
        while (dir[pos] && pos < 200) { family_dir[pos] = dir[pos]; pos++; }
        if (pos > 0 && family_dir[pos - 1] != '/' && pos < 255) family_dir[pos++] = '/';
        int i = 0;
        while (de.d_name[i] && pos < 255) family_dir[pos++] = de.d_name[i++];
        family_dir[pos] = '\0';

        struct vfs_inode* inode = NULL;
        if (vfs_stat(family_dir, &inode) != 0 || !inode) continue;
        if (!(inode->i_mode & FS_DIRECTORY)) continue;

        font_family_t* fam = &g_families[g_family_count];
        memset(fam, 0, sizeof(*fam));

        int nlen = 0;
        while (de.d_name[nlen] && nlen < FONT_MAX_FAMILY_NAME - 1) {
            fam->name[nlen] = de.d_name[nlen];
            nlen++;
        }
        fam->name[nlen] = '\0';

        char meta_path[280];
        pos = 0;
        while (family_dir[pos] && pos < 250) { meta_path[pos] = family_dir[pos]; pos++; }
        const char* mc = "/meta.conf";
        i = 0;
        while (mc[i] && pos < 278) meta_path[pos++] = mc[i++];
        meta_path[pos] = '\0';

        uint32_t sizes[FONT_MAX_SIZES];
        int n_sizes = parse_sizes(meta_path, sizes, FONT_MAX_SIZES);
        if (n_sizes == 0) {
            sizes[0] = 12;
            sizes[1] = 16;
            sizes[2] = 20;
            n_sizes = 3;
        }

        for (int s = 0; s < n_sizes; s++) {
            char fpath[300];
            build_size_path(family_dir, sizes[s], fpath, sizeof(fpath));
            pfont_t* pf = (pfont_t*)kmalloc(sizeof(pfont_t));
            if (!pf) continue;
            if (font_load(pf, fpath) != 0) {
                kfree(pf);
                continue;
            }
            fam->sizes[fam->count] = pf;
            fam->px_sizes[fam->count] = sizes[s];
            fam->count++;
        }

        if (fam->count == 0) continue;

        detect_family_coverage(fam);

        serial_puts("[FONT] family ");
        serial_puts(fam->name);
        serial_puts(": ");
        serial_puts_num(fam->count);
        serial_puts(" sizes, latin=");
        serial_puts_num(fam->has_latin);
        serial_puts(" cyrillic=");
        serial_puts_num(fam->has_cyrillic);
        serial_puts(" greek=");
        serial_puts_num(fam->has_greek);
        serial_puts("\n");

        g_family_count++;
    }

    vfs_close(d);

    serial_puts("[FONT] registry: ");
    serial_puts_num(g_family_count);
    serial_puts(" families\n");

    if (g_family_count > 0) {
        font_set_active(g_families[0].name);
    }

    return g_family_count;
}

int font_set_active(const char* family_name) {
    const font_family_t* fam = font_family_find(family_name);
    if (!fam) return -1;
    for (int i = 0; i < g_family_count; i++) {
        if (&g_families[i] == fam) {
            g_active_index = i;
            serial_puts("[FONT] Active family: ");
            serial_puts(fam->name);
            serial_puts("\n");
            return 0;
        }
    }
    return -1;
}

const pfont_t* font_active_for_size(uint32_t requested_px) {
    if (g_active_index < 0 || g_active_index >= g_family_count) return NULL;
    const font_family_t* fam = &g_families[g_active_index];
    if (fam->count == 0) return NULL;

    const pfont_t* best = NULL;
    uint32_t best_px = 0;
    int found_ge = 0;

    for (int i = 0; i < fam->count; i++) {
        uint32_t p = fam->px_sizes[i];
        if (p >= requested_px) {
            if (!found_ge || p < best_px) {
                best = fam->sizes[i];
                best_px = p;
                found_ge = 1;
            }
        }
    }
    if (found_ge) return best;

    uint32_t max_px = 0;
    for (int i = 0; i < fam->count; i++) {
        if (fam->px_sizes[i] > max_px) {
            max_px = fam->px_sizes[i];
            best = fam->sizes[i];
        }
    }
    return best;
}

int font_draw_active(uint32_t x, uint32_t y, const char* utf8,
                     uint32_t requested_px, color_t fg) {
    const pfont_t* pf = font_active_for_size(requested_px);
    if (!pf) return 0;
    return font_draw_text((pfont_t*)pf, x, y, utf8, fg);
}