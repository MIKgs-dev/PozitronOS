#include "kernel/installer_fs.h"
#include "kernel/memory.h"
#include "kernel/lang.h"
#include "gui/font.h"
#include "drivers/serial.h"
#include "lib/string.h"

#define PIFS_VERSION 1u
#define INSTALLER_FS_MODULE_NAME "installer_fs.img"

typedef struct {
    uint32_t magic;
    uint32_t version;
    uint32_t count;
} __attribute__((packed)) pifs_header_t;

typedef struct {
    uint32_t mod_start;
    uint32_t mod_end;
    uint32_t string;
    uint32_t reserved;
} __attribute__((packed)) mb_module_t;

static int pifs_str_ends(const char* s, const char* suf) {
    if (!s || !suf) return 0;
    int sl = 0, sf = 0;
    while (s[sl]) sl++;
    while (suf[sf]) sf++;
    if (sf == 0 || sf > sl) return 0;
    for (int i = 0; i < sf; i++) {
        if (s[sl - sf + i] != suf[i]) return 0;
    }
    return 1;
}

static void extract_basename(const char* path, char* out, int out_size) {
    int last = -1;
    int len = 0;
    for (int i = 0; path[i]; i++) {
        if (path[i] == '/') last = i;
        len = i + 1;
    }
    int start = last + 1;
    int n = 0;
    for (int i = start; i < len && n < out_size - 1; i++) {
        out[n++] = path[i];
    }
    out[n] = '\0';
}

static void extract_dirname(const char* path, char* out, int out_size) {
    int last = -1;
    for (int i = 0; path[i]; i++) {
        if (path[i] == '/') last = i;
    }
    if (last <= 0) { out[0] = '\0'; return; }

    int start = last - 1;
    while (start >= 0 && path[start] != '/') start--;
    start++;

    int n = 0;
    for (int i = start; i < last && n < out_size - 1; i++) {
        out[n++] = path[i];
    }
    out[n] = '\0';
}

static int parse_px_from_name(const char* name, uint32_t* out_px) {
    const char* pfx = "font_";
    int i = 0;
    while (pfx[i] && name[i] == pfx[i]) i++;
    if (pfx[i] != '\0') return -1;

    uint32_t v = 0;
    int any = 0;
    while (name[i] >= '0' && name[i] <= '9') {
        v = v * 10 + (uint32_t)(name[i] - '0');
        any = 1;
        i++;
    }
    if (!any) return -1;
    if (strcmp(name + i, ".pfont") != 0) return -1;
    *out_px = v;
    return 0;
}

static int handle_lang_entry(const char* rel_path, const uint8_t* data, uint32_t size) {
    const char* base = NULL;
    for (int i = 0; rel_path[i]; i++) {
        if (rel_path[i] == '/') base = &rel_path[i + 1];
    }
    if (!base) base = rel_path;

    int nlen = 0;
    while (base[nlen]) nlen++;
    if (nlen < 6) return 0;
    if (strcmp(base + nlen - 5, ".lang") != 0) return 0;

    char code[LANG_CODE_LEN];
    int clen = nlen - 5;
    if (clen <= 0 || clen >= LANG_CODE_LEN) return 0;
    for (int i = 0; i < clen; i++) code[i] = base[i];
    code[clen] = '\0';

    if (lang_register_memory(code, data, size) == 0) {
        serial_puts("[INSTFS] lang registered: ");
        serial_puts(code);
        serial_puts("\n");
    }
    return 1;
}

static int handle_font_entry(const char* rel_path, const uint8_t* data, uint32_t size) {
    char base[128];
    extract_basename(rel_path, base, sizeof(base));

    uint32_t px = 0;
    if (parse_px_from_name(base, &px) != 0) return 0;

    char family[FONT_MAX_FAMILY_NAME];
    extract_dirname(rel_path, family, sizeof(family));
    if (family[0] == '\0') return 0;

    if (font_registry_register_memory(family, px, data, size) == 0) {
        serial_puts("[INSTFS] font registered: ");
        serial_puts(family);
        serial_puts("/");
        serial_puts(base);
        serial_puts("\n");
    }
    return 1;
}

static int process_pifs(const uint8_t* data, uint32_t size) {
    if (size < sizeof(pifs_header_t)) return -1;

    const pifs_header_t* h = (const pifs_header_t*)data;
    if (h->version != PIFS_VERSION) {
        serial_puts("[INSTFS] unsupported version\n");
        return -1;
    }
    if (h->magic != 0x53464950u) {
        serial_puts("[INSTFS] bad magic\n");
        return -1;
    }

    uint32_t off = sizeof(pifs_header_t);
    uint32_t lang_count = 0;
    uint32_t font_count = 0;

    for (uint32_t i = 0; i < h->count; i++) {
        if (off + 2 > size) return -1;
        uint16_t plen = (uint16_t)(data[off] | (data[off + 1] << 8));
        off += 2;
        if (off + plen > size || plen == 0 || plen > 255) return -1;

        char rel_path[256];
        for (uint16_t k = 0; k < plen; k++) rel_path[k] = (char)data[off + k];
        rel_path[plen] = '\0';
        off += plen;

        if (off + 4 > size) return -1;
        uint32_t dlen = (uint32_t)data[off] |
                        ((uint32_t)data[off + 1] << 8) |
                        ((uint32_t)data[off + 2] << 16) |
                        ((uint32_t)data[off + 3] << 24);
        off += 4;
        if (off + dlen > size) return -1;

        const uint8_t* payload = data + off;
        off += dlen;

        if (pifs_str_ends(rel_path, ".lang")) {
            if (handle_lang_entry(rel_path, payload, dlen)) lang_count++;
        } else if (pifs_str_ends(rel_path, ".pfont")) {
            if (handle_font_entry(rel_path, payload, dlen)) font_count++;
        }
    }

    serial_puts("[INSTFS] parsed: ");
    serial_puts_num(lang_count);
    serial_puts(" langs, ");
    serial_puts_num(font_count);
    serial_puts(" fonts\n");
    return 0;
}

static void dump_modules(multiboot_info_t* mb_info) {
    if (!mb_info || !(mb_info->flags & (1u << 3))) {
        serial_puts("[INSTFS] no modules from bootloader\n");
        return;
    }
    mb_module_t* mods = (mb_module_t*)(uintptr_t)mb_info->mods_addr;
    if (!mods) {
        serial_puts("[INSTFS] mods_addr null\n");
        return;
    }

    serial_puts("[INSTFS] mods_count=");
    serial_puts_num(mb_info->mods_count);
    serial_puts(" mods_addr=0x");
    serial_puts_num_hex(mb_info->mods_addr);
    serial_puts("\n");

    for (uint32_t i = 0; i < mb_info->mods_count; i++) {
        serial_puts("[INSTFS]   mod[");
        serial_puts_num(i);
        serial_puts("] start=0x");
        serial_puts_num_hex(mods[i].mod_start);
        serial_puts(" end=0x");
        serial_puts_num_hex(mods[i].mod_end);
        serial_puts(" size=");
        serial_puts_num((mods[i].mod_end - mods[i].mod_start) / 1024);
        serial_puts("KB string=0x");
        serial_puts_num_hex(mods[i].string);
        serial_puts(" name='");
        const char* name = (const char*)(uintptr_t)mods[i].string;
        if (name && name[0]) serial_puts(name);
        else serial_puts("<empty/null>");
        serial_puts("'\n");
    }
}

static int module_looks_like_pifs(uint32_t start, uint32_t end) {
    if (end <= start || (end - start) < 4) return 0;
    const uint8_t* p = (const uint8_t*)start;
    return (p[0] == 'P' && p[1] == 'I' && p[2] == 'F' && p[3] == 'S') ? 1 : 0;
}

static int find_installer_fs_module(multiboot_info_t* mb_info,
                                    uint32_t* out_start, uint32_t* out_end) {
    if (!mb_info || !(mb_info->flags & (1u << 3))) return -1;
    mb_module_t* mods = (mb_module_t*)(uintptr_t)mb_info->mods_addr;
    if (!mods) return -1;

    for (uint32_t i = 0; i < mb_info->mods_count; i++) {
        const char* name = (const char*)(uintptr_t)mods[i].string;
        if (name && name[0] && pifs_str_ends(name, INSTALLER_FS_MODULE_NAME)) {
            *out_start = mods[i].mod_start;
            *out_end = mods[i].mod_end;
            serial_puts("[INSTFS] matched by name: mod[");
            serial_puts_num(i);
            serial_puts("]\n");
            return 0;
        }
    }

    serial_puts("[INSTFS] name match failed, scanning by magic\n");
    for (uint32_t i = 0; i < mb_info->mods_count; i++) {
        if (module_looks_like_pifs(mods[i].mod_start, mods[i].mod_end)) {
            *out_start = mods[i].mod_start;
            *out_end = mods[i].mod_end;
            serial_puts("[INSTFS] magic match: mod[");
            serial_puts_num(i);
            serial_puts("]\n");
            return 0;
        }
    }

    return -2;
}

int installer_fs_load(multiboot_info_t* mb_info) {
    dump_modules(mb_info);

    uint32_t start = 0, end = 0;
    if (find_installer_fs_module(mb_info, &start, &end) != 0) {
        serial_puts("[INSTFS] module ");
        serial_puts(INSTALLER_FS_MODULE_NAME);
        serial_puts(" not found\n");
        return -1;
    }

    if (end <= start) {
        serial_puts("[INSTFS] empty module\n");
        return -1;
    }

    serial_puts("[INSTFS] loading module at 0x");
    serial_puts_num_hex(start);
    serial_puts(" - 0x");
    serial_puts_num_hex(end);
    serial_puts(" (");
    serial_puts_num((end - start) / 1024);
    serial_puts(" KB)\n");

    return process_pifs((const uint8_t*)start, end - start);
}