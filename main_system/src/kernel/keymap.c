#include "kernel/keymap.h"
#include "kernel/memory.h"
#include "kernel/auth.h"
#include "kernel/task.h"
#include "drivers/serial.h"
#include "fs/vfs.h"
#include "lib/string.h"

#define KEYMAP_DIR       "/PozitronOS/Sys32/keymaps/"
#define KEYMAP_FILE_MAX  16384

typedef struct {
    char code[KEYMAP_CODE_LEN];
    char display[KEYMAP_DISPLAY_LEN];
    const uint8_t* data;
    uint32_t size;
} mem_kmap_t;

static keymap_t g_active;
static int g_active_loaded = 0;
static mem_kmap_t g_mem_kmap[8];
static int g_mem_kmap_count = 0;

static keymap_info_t g_cached_list[KEYMAP_MAX_ACTIVE];
static int g_cached_count = 0;

static void build_keymap_path(const char* code, char* out, int out_size) {
    int pos = 0;
    const char* dir = KEYMAP_DIR;
    while (*dir && pos < out_size - 8) out[pos++] = *dir++;
    const char* c = code;
    while (*c && pos < out_size - 6) out[pos++] = *c++;
    const char* ext = ".kmap";
    while (*ext && pos < out_size - 1) out[pos++] = *ext++;
    out[pos] = '\0';
}

static uint32_t utf8_first_codepoint(const char* s) {
    if (!s || !s[0]) return 0;
    const uint8_t* p = (const uint8_t*)s;
    if (p[0] == '\\' && p[1] == 's') return 0x20;
    if (p[0] == '\\' && p[1] == 't') return 0x09;
    if (p[0] < 0x80) return (uint32_t)p[0];
    if ((p[0] & 0xE0) == 0xC0 && p[1])
        return ((uint32_t)(p[0] & 0x1F) << 6) | (uint32_t)(p[1] & 0x3F);
    if ((p[0] & 0xF0) == 0xE0 && p[1] && p[2])
        return ((uint32_t)(p[0] & 0x0F) << 12) |
               ((uint32_t)(p[1] & 0x3F) << 6) |
               (uint32_t)(p[2] & 0x3F);
    return 0xFFFD;
}

static int parse_scancode(const char* s, uint32_t* out) {
    if (!s || !s[0]) return -1;
    uint32_t v = 0;
    if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
        int i = 2;
        if (!s[i]) return -1;
        while (s[i]) {
            char c = s[i];
            uint32_t nibble;
            if (c >= '0' && c <= '9') nibble = (uint32_t)(c - '0');
            else if (c >= 'a' && c <= 'f') nibble = (uint32_t)(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') nibble = (uint32_t)(c - 'A' + 10);
            else return -1;
            v = (v << 4) | nibble;
            i++;
        }
    } else {
        int i = 0;
        while (s[i] >= '0' && s[i] <= '9') {
            v = v * 10 + (uint32_t)(s[i] - '0');
            i++;
        }
        if (s[i]) return -1;
    }
    *out = v;
    return 0;
}

static int keymap_parse_buffer(keymap_t* km, const char* buf, uint32_t size,
                               const char* forced_code) {
    if (!km || !buf || size == 0) return -1;

    memset(km, 0, sizeof(*km));

    if (forced_code) {
        int i = 0;
        while (forced_code[i] && i < KEYMAP_CODE_LEN - 1) { km->code[i] = forced_code[i]; i++; }
        km->code[i] = '\0';
    }

    int loaded = 0;
    const char* line = buf;
    const char* end = buf + size;
    char linebuf[512];

    while (line < end) {
        const char* nl = line;
        while (nl < end && *nl != '\n') nl++;
        uint32_t llen = (uint32_t)(nl - line);
        if (llen >= sizeof(linebuf)) llen = sizeof(linebuf) - 1;
        for (uint32_t i = 0; i < llen; i++) linebuf[i] = line[i];
        linebuf[llen] = '\0';

        char* p = linebuf;
        while (*p == ' ' || *p == '\t') p++;
        if (*p == '#' || *p == ';' || *p == '\0') { if (nl >= end) break; line = nl + 1; continue; }

        char* eq = p;
        while (*eq && *eq != '=') eq++;
        if (*eq == '=') {
            *eq = '\0';
            char* ke = eq - 1;
            while (ke >= p && (*ke == ' ' || *ke == '\t')) { *ke = '\0'; ke--; }
            char* val = eq + 1;
            while (*val == ' ' || *val == '\t') val++;

            if (strcmp(p, "code") == 0 && !forced_code) {
                int i = 0;
                while (val[i] && val[i] != ' ' && val[i] != '\t' && i < KEYMAP_CODE_LEN - 1) {
                    km->code[i] = val[i]; i++;
                }
                km->code[i] = '\0';
            } else if (strcmp(p, "display") == 0) {
                int i = 0;
                while (val[i] && val[i] != '\r' && i < KEYMAP_DISPLAY_LEN - 1) {
                    km->display[i] = val[i]; i++;
                }
                km->display[i] = '\0';
            } else {
                uint32_t sc = 0;
                if (parse_scancode(p, &sc) == 0 && sc < 128) {
                    char* v = val;
                    char* toks[4] = {0};
                    int nt = 0;
                    while (*v && nt < 4) {
                        while (*v == ' ' || *v == '\t') v++;
                        if (!*v) break;
                        toks[nt++] = v;
                        while (*v && *v != ' ' && *v != '\t') v++;
                        if (*v) { *v = '\0'; v++; }
                    }
                    if (nt >= 1) km->map[sc][0].codepoint = utf8_first_codepoint(toks[0]);
                    if (nt >= 2) km->map[sc][1].codepoint = utf8_first_codepoint(toks[1]);
                    else km->map[sc][1].codepoint = km->map[sc][0].codepoint;
                    if (nt >= 3) km->map[sc][2].codepoint = utf8_first_codepoint(toks[2]);
                    if (nt >= 4) km->map[sc][3].codepoint = utf8_first_codepoint(toks[3]);
                    loaded++;
                }
            }
        }
        if (nl >= end) break;
        line = nl + 1;
    }

    if (!km->code[0]) {
        const char* c = "en";
        int i = 0;
        while (c[i] && i < KEYMAP_CODE_LEN - 1) { km->code[i] = c[i]; i++; }
        km->code[i] = '\0';
    }
    if (!km->display[0]) {
        int i = 0;
        while (km->code[i] && i < KEYMAP_DISPLAY_LEN - 1) { km->display[i] = km->code[i]; i++; }
        km->display[i] = '\0';
    }
    return loaded;
}

static int keymap_try_file(const char* code, keymap_t* out) {
    char path[128];
    build_keymap_path(code, path, sizeof(path));

    struct vfs_file* f = NULL;
    if (vfs_open(path, FS_O_RDONLY, &f) != 0 || !f) return -1;

    vfs_lseek(f, 0, 2);
    uint32_t sz = f->f_pos;
    vfs_lseek(f, 0, 0);
    if (sz == 0 || sz > KEYMAP_FILE_MAX) { vfs_close(f); return -1; }

    char* buf = (char*)kmalloc(sz + 1);
    if (!buf) { vfs_close(f); return -1; }
    uint32_t br = 0;
    if (vfs_read(f, buf, sz, &br) != 0 || br != sz) {
        kfree(buf);
        vfs_close(f);
        return -1;
    }
    vfs_close(f);
    buf[sz] = '\0';

    int n = keymap_parse_buffer(out, buf, sz, code);
    kfree(buf);
    if (n <= 0) return -1;

    serial_puts("[KEYMAP] loaded ");
    serial_puts(path);
    serial_puts(" (");
    serial_puts_num(n);
    serial_puts(" scancodes)\n");
    return 0;
}

static const mem_kmap_t* find_mem(const char* code) {
    if (!code) return NULL;
    for (int i = 0; i < g_mem_kmap_count; i++) {
        if (strcmp(g_mem_kmap[i].code, code) == 0) return &g_mem_kmap[i];
    }
    return NULL;
}

int keymap_register_memory(const char* code, const char* display,
                           const void* data, uint32_t size) {
    if (!code || !code[0] || !data || size == 0) return -1;
    if (g_mem_kmap_count >= (int)(sizeof(g_mem_kmap) / sizeof(g_mem_kmap[0]))) return -2;
    for (int i = 0; i < g_mem_kmap_count; i++) {
        if (strcmp(g_mem_kmap[i].code, code) == 0) {
            g_mem_kmap[i].data = (const uint8_t*)data;
            g_mem_kmap[i].size = size;
            if (display) {
                int k = 0;
                while (display[k] && k < KEYMAP_DISPLAY_LEN - 1) { g_mem_kmap[i].display[k] = display[k]; k++; }
                g_mem_kmap[i].display[k] = '\0';
            }
            return 0;
        }
    }
    int idx = g_mem_kmap_count;
    int i = 0;
    while (code[i] && i < KEYMAP_CODE_LEN - 1) { g_mem_kmap[idx].code[i] = code[i]; i++; }
    g_mem_kmap[idx].code[i] = '\0';
    i = 0;
    if (display) {
        while (display[i] && i < KEYMAP_DISPLAY_LEN - 1) { g_mem_kmap[idx].display[i] = display[i]; i++; }
    }
    g_mem_kmap[idx].display[i] = '\0';
    g_mem_kmap[idx].data = (const uint8_t*)data;
    g_mem_kmap[idx].size = size;
    g_mem_kmap_count++;
    return 0;
}

int keymap_load(const char* code) {
    if (!code || !code[0]) return -1;

    keymap_t tmp;
    if (keymap_try_file(code, &tmp) == 0) {
        g_active = tmp;
        g_active_loaded = 1;

        {
            serial_puts("[DBG-KM] loaded code=");
            serial_puts(tmp.code);
            serial_puts(" map[0x10][0]=");
            serial_puts_num(tmp.map[0x10][0].codepoint);
            serial_puts(" map[0x10][1]=");
            serial_puts_num(tmp.map[0x10][1].codepoint);
            serial_puts(" map[0x1E][0]=");
            serial_puts_num(tmp.map[0x1E][0].codepoint);
            serial_puts(" map[0x39][0]=");
            serial_puts_num(tmp.map[0x39][0].codepoint);
            serial_puts("\n");
        }

        return 0;
    }

    const mem_kmap_t* m = find_mem(code);
    if (m) {
        if (keymap_parse_buffer(&tmp, (const char*)m->data, m->size, code) > 0) {
            g_active = tmp;
            g_active_loaded = 1;
            serial_puts("[KEYMAP] loaded from memory: ");
            serial_puts(code);
            serial_puts("\n");
            return 0;
        }
    }

    serial_puts("[KEYMAP] failed to load: ");
    serial_puts(code);
    serial_puts("\n");
    return -1;
}

const keymap_t* keymap_get_active(void) {
    return g_active_loaded ? &g_active : NULL;
}

const char* keymap_get_active_code(void) {
    return g_active_loaded ? g_active.code : "en";
}

const char* keymap_get_active_display(void) {
    return g_active_loaded ? g_active.display : "en";
}

int keymap_load_display(const char* code, char* out, int out_size) {
    if (!out || out_size <= 0) return -1;
    out[0] = '\0';
    if (!code || !code[0]) return -1;

    int i = 0;
    const char* p = code;
    while (*p && i < out_size - 1) { out[i++] = *p++; }
    out[i] = '\0';

    char path[128];
    build_keymap_path(code, path, sizeof(path));

    struct vfs_file* f = NULL;
    if (vfs_open(path, FS_O_RDONLY, &f) != 0 || !f) {
        const mem_kmap_t* m = find_mem(code);
        if (m && m->display[0]) {
            i = 0;
            const char* d = m->display;
            while (*d && i < out_size - 1) { out[i++] = *d++; }
            out[i] = '\0';
            return 0;
        }
        return -1;
    }

    vfs_lseek(f, 0, 2);
    uint32_t sz = f->f_pos;
    vfs_lseek(f, 0, 0);
    if (sz == 0 || sz > KEYMAP_FILE_MAX) { vfs_close(f); return -1; }

    char* buf = (char*)kmalloc(sz + 1);
    if (!buf) { vfs_close(f); return -1; }
    uint32_t br = 0;
    if (vfs_read(f, buf, sz, &br) != 0 || br != sz) {
        kfree(buf); vfs_close(f); return -1;
    }
    vfs_close(f);
    buf[sz] = '\0';

    const char* line = buf;
    const char* end = buf + sz;
    while (line < end) {
        const char* nl = line;
        while (nl < end && *nl != '\n') nl++;
        uint32_t llen = (uint32_t)(nl - line);
        if (llen >= 2 && llen < 400) {
            char lb[400];
            for (uint32_t k = 0; k < llen; k++) lb[k] = line[k];
            lb[llen] = '\0';
            char* s = lb;
            while (*s == ' ' || *s == '\t') s++;
            if (strncmp(s, "display", 7) == 0) {
                char* eq = s + 7;
                while (*eq == ' ' || *eq == '\t') eq++;
                if (*eq == '=') {
                    eq++;
                    while (*eq == ' ' || *eq == '\t') eq++;
                    char* e = eq;
                    while (*e && *e != '\r' && *e != '\n') e++;
                    int n = (int)(e - eq);
                    if (n > out_size - 1) n = out_size - 1;
                    for (int k = 0; k < n; k++) out[k] = eq[k];
                    out[n] = '\0';
                    kfree(buf);
                    return 0;
                }
            }
        }
        if (nl >= end) break;
        line = nl + 1;
    }
    kfree(buf);
    return 0;
}

int keymap_scan_available(keymap_info_t* out, int max) {
    if (!out || max <= 0) return 0;

    int count = 0;

    struct vfs_file* d = NULL;
    if (vfs_open(KEYMAP_DIR, FS_O_RDONLY | FS_O_DIRECTORY, &d) == 0 && d) {
        struct vfs_dirent de;
        uint32_t br = 0;
        while (vfs_readdir(d, &de, &br) == 0 && br > 0) {
            if (count >= max) break;
            if (de.d_name[0] == '.') continue;
            if (de.d_type & FS_DIRECTORY) continue;
            int nlen = 0;
            while (de.d_name[nlen]) nlen++;
            if (nlen < 6) continue;
            if (strcmp(de.d_name + nlen - 5, ".kmap") != 0) continue;
            int clen = nlen - 5;
            if (clen <= 0 || clen >= KEYMAP_CODE_LEN) continue;
            char code[KEYMAP_CODE_LEN];
            for (int i = 0; i < clen; i++) code[i] = de.d_name[i];
            code[clen] = '\0';

            int dup = 0;
            for (int i = 0; i < count; i++) if (strcmp(out[i].code, code) == 0) { dup = 1; break; }
            if (dup) continue;

            int i = 0;
            while (code[i] && i < KEYMAP_CODE_LEN - 1) { out[count].code[i] = code[i]; i++; }
            out[count].code[i] = '\0';

            char disp[KEYMAP_DISPLAY_LEN];
            disp[0] = '\0';
            keymap_load_display(code, disp, sizeof(disp));
            i = 0;
            while (disp[i] && i < KEYMAP_DISPLAY_LEN - 1) { out[count].display[i] = disp[i]; i++; }
            out[count].display[i] = '\0';
            count++;
        }
        vfs_close(d);
    }

    for (int i = 0; i < g_mem_kmap_count && count < max; i++) {
        int dup = 0;
        for (int j = 0; j < count; j++) if (strcmp(out[j].code, g_mem_kmap[i].code) == 0) { dup = 1; break; }
        if (dup) continue;
        int k = 0;
        while (g_mem_kmap[i].code[k] && k < KEYMAP_CODE_LEN - 1) { out[count].code[k] = g_mem_kmap[i].code[k]; k++; }
        out[count].code[k] = '\0';
        k = 0;
        if (g_mem_kmap[i].display[0]) {
            while (g_mem_kmap[i].display[k] && k < KEYMAP_DISPLAY_LEN - 1) { out[count].display[k] = g_mem_kmap[i].display[k]; k++; }
        } else {
            k = 0;
            while (g_mem_kmap[i].code[k] && k < KEYMAP_DISPLAY_LEN - 1) { out[count].display[k] = g_mem_kmap[i].code[k]; k++; }
        }
        out[count].display[k] = '\0';
        count++;
    }

    return count;
}

void keymap_refresh_cache(void) {
    keymap_info_t tmp[KEYMAP_MAX_ACTIVE];
    int n = keymap_scan_available(tmp, KEYMAP_MAX_ACTIVE);
    if (n < 0) n = 0;
    if (n > KEYMAP_MAX_ACTIVE) n = KEYMAP_MAX_ACTIVE;
    for (int i = 0; i < n; i++) {
        g_cached_list[i] = tmp[i];
    }
    g_cached_count = n;
}

int keymap_get_cached(keymap_info_t* out, int max) {
    if (!out || max <= 0) return 0;
    if (g_cached_count <= 0) {
        keymap_refresh_cache();
    }
    int n = g_cached_count;
    if (n > max) n = max;
    for (int i = 0; i < n; i++) {
        out[i] = g_cached_list[i];
    }
    return n;
}

int keymap_next(void) {
    keymap_info_t list[KEYMAP_MAX_ACTIVE];
    int n = keymap_get_cached(list, KEYMAP_MAX_ACTIVE);
    if (n < 2) return -1;

    const char* cur = keymap_get_active_code();
    int idx = -1;
    for (int i = 0; i < n; i++) {
        if (strcmp(list[i].code, cur) == 0) { idx = i; break; }
    }
    int next = (idx < 0) ? 0 : (idx + 1) % n;

    if (keymap_load(list[next].code) != 0) return -1;
    serial_puts("[KEYMAP] switched to: ");
    serial_puts(list[next].code);
    serial_puts("\n");
    return 0;
}

int keymap_get_global_code(char* out, int out_size) {
    if (!out || out_size <= 0) return -1;
    out[0] = '\0';
    char* l = vfs_read_config(AUTH_SYS_CONF_PATH, "layout");
    if (!l) return 0;
    int n = 0;
    while (l[n] && n < out_size - 1) { out[n] = l[n]; n++; }
    out[n] = '\0';
    kfree(l);
    return (n > 0) ? 1 : 0;
}

int keymap_save_global(const char* code) {
    if (!code || !code[0]) return -1;

    char saved_user[32]; saved_user[0] = '\0';
    const char* cur = task_get_username();
    if (cur) { strncpy(saved_user, cur, 31); saved_user[31] = '\0'; }
    uint32_t saved_uid = task_get_uid();
    uint32_t saved_gid = task_get_gid();
    task_set_user("root", 0, 0);

    char* existing = NULL;
    uint32_t existing_size = 0;
    struct vfs_file* f = NULL;
    if (vfs_open(AUTH_SYS_CONF_PATH, FS_O_RDONLY, &f) == 0 && f) {
        vfs_lseek(f, 0, 2);
        existing_size = f->f_pos;
        vfs_lseek(f, 0, 0);
        if (existing_size > 0 && existing_size < 4096) {
            existing = (char*)kmalloc(existing_size + 1);
            if (existing) {
                uint32_t br = 0;
                if (vfs_read(f, existing, existing_size, &br) != 0 || br != existing_size) {
                    kfree(existing); existing = NULL;
                } else {
                    existing[existing_size] = '\0';
                }
            }
        }
        vfs_close(f);
    }

    char new_content[4096];
    int pos = 0, wrote = 0;
    int clen = (int)strlen(code);

    if (existing) {
        char* line = existing;
        while (*line) {
            char* nl = line;
            while (*nl && *nl != '\n') nl++;
            int len = (int)(nl - line);
            if (len > 0) {
                int is_ours = 0;
                if (len >= 7 && strncmp(line, "layout=", 7) == 0) is_ours = 1;
                if (is_ours) {
                    if (pos + 7 + clen + 1 < 4096) {
                        memcpy(new_content + pos, "layout=", 7); pos += 7;
                        memcpy(new_content + pos, code, clen); pos += clen;
                        new_content[pos++] = '\n';
                        wrote = 1;
                    }
                } else {
                    if (pos + len + 1 < 4096) {
                        memcpy(new_content + pos, line, len); pos += len;
                        new_content[pos++] = '\n';
                    }
                }
            }
            if (*nl == '\0') break;
            line = nl + 1;
        }
        kfree(existing);
    }

    if (!wrote) {
        if (pos + 7 + clen + 1 < 4096) {
            memcpy(new_content + pos, "layout=", 7); pos += 7;
            memcpy(new_content + pos, code, clen); pos += clen;
            new_content[pos++] = '\n';
        }
    }

    int ret = -1;
    if (vfs_open(AUTH_SYS_CONF_PATH, FS_O_WRONLY | FS_O_CREAT | FS_O_TRUNC, &f) == 0 && f) {
        uint32_t bw = 0;
        int wr = vfs_write(f, new_content, pos, &bw);
        vfs_close(f);
        ret = (wr == 0 && bw == (uint32_t)pos) ? 0 : -1;
    }

    task_set_user(saved_user[0] ? saved_user : "root", saved_uid, saved_gid);
    return ret;
}

int keymap_init(void) {
    char code[KEYMAP_CODE_LEN];
    code[0] = '\0';
    if (keymap_get_global_code(code, sizeof(code)) <= 0) {
        strcpy(code, "en");
    }
    if (keymap_load(code) != 0) {
        if (keymap_load("en") != 0) {
            serial_puts("[KEYMAP] ERROR: cannot load any keymap\n");
            return -1;
        }
    }
    keymap_refresh_cache();
    serial_puts("[KEYMAP] active: ");
    serial_puts(keymap_get_active_code());
    serial_puts(" (");
    serial_puts(keymap_get_active_display());
    serial_puts(")\n");
    return 0;
}