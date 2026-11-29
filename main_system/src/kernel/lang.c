#include "kernel/lang.h"
#include "kernel/memory.h"
#include "kernel/auth.h"
#include "kernel/task.h"
#include "drivers/serial.h"
#include "fs/vfs.h"
#include "lib/string.h"
#include "lib/mini_printf.h"
#include <stdarg.h>

#define LANG_DIR         "/PozitronOS/Sys32/lang/"
#define LANG_FILE_MAX    32768

typedef struct {
    char key[LANG_KEY_LEN];
    char val[LANG_VAL_LEN];
} lang_entry_t;

static lang_entry_t* g_entries = NULL;
static int g_entry_count = 0;
static int g_entry_cap = 0;
static lang_code_t g_current_lang = LANG_EN;
static char g_current_code[LANG_CODE_LEN] = "en";
static char g_fmt_buf[512];

typedef struct {
    char code[LANG_CODE_LEN];
    const uint8_t* data;
    uint32_t size;
} mem_lang_t;

static mem_lang_t g_mem_lang[LANG_MAX_AVAILABLE];
static int g_mem_lang_count = 0;

static uint32_t lang_irq_save(void) {
    uint32_t flags = 0;
    asm volatile("pushfl; popl %0; cli" : "=r"(flags) :: "memory");
    return flags;
}

static void lang_irq_restore(uint32_t flags) {
    asm volatile("pushl %0; popfl" :: "r"(flags) : "memory", "cc");
}

static int find_entry_in_table(const lang_entry_t* table, int count, const char* key) {
    if (!table || count <= 0 || !key) return -1;
    int lo = 0;
    int hi = count - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        int cmp = strcmp(table[mid].key, key);
        if (cmp == 0) return mid;
        if (cmp < 0) lo = mid + 1;
        else hi = mid - 1;
    }
    return -1;
}

static int ensure_table_capacity(lang_entry_t** table, int count, int* cap) {
    if (count >= *cap) {
        int new_cap = (*cap > 0) ? (*cap * 2) : 128;
        lang_entry_t* ne = (lang_entry_t*)krealloc(*table,
                                (uint32_t)new_cap * sizeof(lang_entry_t));
        if (!ne) return -1;
        *table = ne;
        *cap = new_cap;
    }
    return 0;
}

static void trim_trailing(char* s) {
    int len = (int)strlen(s);
    while (len > 0) {
        char c = s[len - 1];
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
            s[--len] = '\0';
        } else break;
    }
}

static void set_entry_in_table(lang_entry_t** table, int* count, int* cap,
                               const char* key, const char* val) {
    int idx = find_entry_in_table(*table, *count, key);
    if (idx >= 0) {
        int vlen = (int)strlen(val);
        if (vlen >= LANG_VAL_LEN) vlen = LANG_VAL_LEN - 1;
        for (int i = 0; i < vlen; i++) (*table)[idx].val[i] = val[i];
        (*table)[idx].val[vlen] = '\0';
        return;
    }

    if (ensure_table_capacity(table, *count, cap) != 0) return;

    lang_entry_t* e = &(*table)[*count];
    memset(e, 0, sizeof(*e));

    int klen = (int)strlen(key);
    if (klen >= LANG_KEY_LEN) klen = LANG_KEY_LEN - 1;
    for (int i = 0; i < klen; i++) e->key[i] = key[i];
    e->key[klen] = '\0';

    int vlen = (int)strlen(val);
    if (vlen >= LANG_VAL_LEN) vlen = LANG_VAL_LEN - 1;
    for (int i = 0; i < vlen; i++) e->val[i] = val[i];
    e->val[vlen] = '\0';

    (*count)++;
}

static int parse_buffer_into_table(lang_entry_t** table, int* count, int* cap,
                                   const char* buf, uint32_t size) {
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
        if (*p != '\0' && *p != '#' && *p != ';') {
            char* eq = p;
            while (*eq && *eq != '=') eq++;
            if (*eq == '=') {
                *eq = '\0';
                char* ke = eq - 1;
                while (ke >= p && (*ke == ' ' || *ke == '\t')) { *ke = '\0'; ke--; }
                char* val = eq + 1;
                while (*val == ' ' || *val == '\t') val++;
                trim_trailing(val);
                if (p[0] != '\0') {
                    set_entry_in_table(table, count, cap, p, val);
                    loaded++;
                }
            }
        }

        if (nl >= end) break;
        line = nl + 1;
    }
    return loaded;
}

static void sort_table(lang_entry_t* table, int count) {
    if (!table || count <= 1) return;
    for (int i = 1; i < count; i++) {
        lang_entry_t tmp = table[i];
        int j = i - 1;
        while (j >= 0 && strcmp(table[j].key, tmp.key) > 0) {
            table[j + 1] = table[j];
            j--;
        }
        table[j + 1] = tmp;
    }
}

static void build_lang_path(const char* code, char* out, int out_size) {
    int pos = 0;
    const char* dir = LANG_DIR;
    while (*dir && pos < out_size - 8) out[pos++] = *dir++;
    const char* c = code;
    while (*c && pos < out_size - 6) out[pos++] = *c++;
    const char* ext = ".lang";
    while (*ext && pos < out_size - 1) out[pos++] = *ext++;
    out[pos] = '\0';
}

static const mem_lang_t* find_mem_lang(const char* code) {
    if (!code) return NULL;
    for (int i = 0; i < g_mem_lang_count; i++) {
        if (strcmp(g_mem_lang[i].code, code) == 0) return &g_mem_lang[i];
    }
    return NULL;
}

int lang_register_memory(const char* code, const void* data, uint32_t size) {
    if (!code || !code[0] || !data || size == 0) return -1;
    if (g_mem_lang_count >= LANG_MAX_AVAILABLE) return -2;

    for (int i = 0; i < g_mem_lang_count; i++) {
        if (strcmp(g_mem_lang[i].code, code) == 0) {
            g_mem_lang[i].data = (const uint8_t*)data;
            g_mem_lang[i].size = size;
            return 0;
        }
    }

    int idx = g_mem_lang_count;
    int pos = 0;
    while (code[pos] && pos < LANG_CODE_LEN - 1) {
        g_mem_lang[idx].code[pos] = code[pos];
        pos++;
    }
    g_mem_lang[idx].code[pos] = '\0';
    g_mem_lang[idx].data = (const uint8_t*)data;
    g_mem_lang[idx].size = size;
    g_mem_lang_count++;
    return 0;
}

static int lang_try_load_file_into_table(lang_entry_t** table, int* count, int* cap,
                                          const char* code) {
    char path[128];
    build_lang_path(code, path, sizeof(path));

    struct vfs_file* f = NULL;
    if (vfs_open(path, FS_O_RDONLY, &f) != 0 || !f) return -1;

    vfs_lseek(f, 0, 2);
    uint32_t sz = f->f_pos;
    vfs_lseek(f, 0, 0);
    if (sz == 0 || sz > LANG_FILE_MAX) {
        vfs_close(f);
        return -1;
    }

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

    int loaded = parse_buffer_into_table(table, count, cap, buf, sz);
    kfree(buf);

    serial_puts("[LANG] loaded ");
    serial_puts(path);
    serial_puts(" (");
    serial_puts_num(loaded);
    serial_puts(" entries)\n");
    return 0;
}

static int lang_load_code_into_table(lang_entry_t** table, int* count, int* cap,
                                     const char* code) {
    if (lang_try_load_file_into_table(table, count, cap, code) == 0) return 0;

    const mem_lang_t* m = find_mem_lang(code);
    if (!m || !m->data || m->size == 0) return -1;

    int loaded = parse_buffer_into_table(table, count, cap, (const char*)m->data, m->size);
    serial_puts("[LANG] loaded from memory: ");
    serial_puts(code);
    serial_puts(" (");
    serial_puts_num(loaded);
    serial_puts(" entries)\n");
    return (loaded > 0) ? 0 : -1;
}

static int lang_code_available(const char* code) {
    if (!code || !code[0]) return 0;
    if (find_mem_lang(code)) return 1;

    char path[128];
    build_lang_path(code, path, sizeof(path));
    struct vfs_file* f = NULL;
    if (vfs_open(path, FS_O_RDONLY, &f) != 0 || !f) return 0;
    vfs_close(f);
    return 1;
}

void lang_init(void) {
    char* l = vfs_read_config(AUTH_SYS_CONF_PATH, "lang");
    const char* code = "en";
    char code_buf[LANG_CODE_LEN];
    code_buf[0] = '\0';
    if (l) {
        strncpy(code_buf, l, LANG_CODE_LEN - 1);
        code_buf[LANG_CODE_LEN - 1] = '\0';
        kfree(l);
        code = code_buf;
    }
    lang_set_code(code);
}

void lang_load_global(void) {
    lang_init();
}

void lang_load_for_user(const char* username) {
    char code_buf[LANG_CODE_LEN];
    code_buf[0] = '\0';
    const char* code = lang_code_str(g_current_lang);

    if (username && username[0]) {
        char prefs[300];
        int pos = 0;
        const char* pfx = "/users/";
        while (*pfx && pos < 250) prefs[pos++] = *pfx++;
        const char* u = username;
        while (*u && pos < 270) prefs[pos++] = *u++;
        const char* sfx = "/conf/prefs.conf";
        while (*sfx && pos < 295) prefs[pos++] = *sfx++;
        prefs[pos] = '\0';

        char* v = vfs_read_config(prefs, "lang");
        if (v) {
            strncpy(code_buf, v, LANG_CODE_LEN - 1);
            code_buf[LANG_CODE_LEN - 1] = '\0';
            kfree(v);
            code = code_buf;
        }
    }

    lang_set_code(code);
}

void lang_set_code(const char* code) {
    if (!code || !code[0]) code = "en";

    if (!lang_code_available(code)) code = "en";

    lang_entry_t* new_entries = NULL;
    int new_count = 0;
    int new_cap = 0;

    lang_load_code_into_table(&new_entries, &new_count, &new_cap, "en");
    sort_table(new_entries, new_count);

    if (strcmp(code, "en") != 0) {
        lang_load_code_into_table(&new_entries, &new_count, &new_cap, code);
        sort_table(new_entries, new_count);
    }

    lang_code_t resolved_lang = LANG_EN;
    for (int i = 0; i < LANG_COUNT; i++) {
        if (strcmp(lang_code_str((lang_code_t)i), code) == 0) {
            resolved_lang = (lang_code_t)i;
            break;
        }
    }

    uint32_t flags = lang_irq_save();
    lang_entry_t* old_entries = g_entries;
    g_entries = new_entries;
    g_entry_count = new_count;
    g_entry_cap = new_cap;
    strncpy(g_current_code, code, LANG_CODE_LEN - 1);
    g_current_code[LANG_CODE_LEN - 1] = '\0';
    g_current_lang = resolved_lang;
    lang_irq_restore(flags);

    if (old_entries) {
        kfree(old_entries);
    }

    serial_puts("[LANG] active: ");
    serial_puts(g_current_code);
    serial_puts(" (");
    serial_puts_num(new_count);
    serial_puts(" keys)\n");
}

void lang_set(lang_code_t code) {
    if (code < 0 || code >= LANG_COUNT) code = LANG_EN;
    lang_set_code(lang_code_str(code));
}

lang_code_t lang_get(void) {
    uint32_t flags = lang_irq_save();
    lang_code_t cur = g_current_lang;
    lang_irq_restore(flags);
    return cur;
}

const char* lang_code_str(lang_code_t code) {
    switch (code) {
        case LANG_EN: return "en";
        case LANG_RU: return "ru";
        default: return "en";
    }
}

lang_code_t lang_code_from_str(const char* s) {
    if (!s) return LANG_EN;
    while (*s == ' ' || *s == '\t') s++;
    for (int i = 0; i < LANG_COUNT; i++) {
        const char* c = lang_code_str((lang_code_t)i);
        int n = 0;
        while (c[n] && s[n] && c[n] == s[n]) n++;
        if (c[n] == '\0') return (lang_code_t)i;
    }
    return LANG_EN;
}

const char* lang_display_name_for_code(const char* code) {
    static char fallback[32];
    if (!code || !code[0]) code = "en";

    if (strcmp(code, "en") == 0) return "English";
    if (strcmp(code, "ru") == 0) return "Русский";
    if (strcmp(code, "de") == 0) return "Deutsch";
    if (strcmp(code, "fr") == 0) return "Français";
    if (strcmp(code, "es") == 0) return "Español";
    if (strcmp(code, "it") == 0) return "Italiano";
    if (strcmp(code, "pt") == 0) return "Português";
    if (strcmp(code, "pl") == 0) return "Polski";
    if (strcmp(code, "uk") == 0) return "Українська";
    if (strcmp(code, "zh") == 0) return "中文";
    if (strcmp(code, "ja") == 0) return "日本語";

    int pos = 0;
    while (code[pos] && pos < 30) {
        char c = code[pos];
        if (c >= 'a' && c <= 'z') c = c - 'a' + 'A';
        fallback[pos] = c;
        pos++;
    }
    fallback[pos] = '\0';
    return fallback;
}

static void add_available(lang_available_t* out, int* count, int max,
                          const char* code) {
    if (*count >= max) return;
    for (int i = 0; i < *count; i++) {
        if (strcmp(out[i].code, code) == 0) return;
    }
    int pos = 0;
    while (code[pos] && pos < LANG_CODE_LEN - 1) {
        out[*count].code[pos] = code[pos];
        pos++;
    }
    out[*count].code[pos] = '\0';
    const char* disp = lang_display_name_for_code(code);
    pos = 0;
    while (disp[pos] && pos < 31) {
        out[*count].display[pos] = disp[pos];
        pos++;
    }
    out[*count].display[pos] = '\0';
    (*count)++;
}

int lang_scan_available(lang_available_t* out, int max) {
    if (!out || max <= 0) return 0;

    int count = 0;

    struct vfs_file* d = NULL;
    if (vfs_open(LANG_DIR, FS_O_RDONLY | FS_O_DIRECTORY, &d) == 0 && d) {
        struct vfs_dirent de;
        uint32_t br = 0;
        while (vfs_readdir(d, &de, &br) == 0 && br > 0) {
            if (count >= max) break;
            if (de.d_name[0] == '.') continue;
            if (de.d_type & FS_DIRECTORY) continue;

            int nlen = 0;
            while (de.d_name[nlen]) nlen++;
            if (nlen < 5) continue;
            if (strcmp(de.d_name + nlen - 5, ".lang") != 0) continue;

            char code[LANG_CODE_LEN];
            int clen = nlen - 5;
            if (clen <= 0 || clen >= LANG_CODE_LEN) continue;
            for (int i = 0; i < clen; i++) code[i] = de.d_name[i];
            code[clen] = '\0';

            add_available(out, &count, max, code);
        }
        vfs_close(d);
    }

    for (int i = 0; i < g_mem_lang_count; i++) {
        if (count >= max) break;
        add_available(out, &count, max, g_mem_lang[i].code);
    }

    if (count == 0) {
        strncpy(out[0].code, "en", LANG_CODE_LEN - 1);
        out[0].code[LANG_CODE_LEN - 1] = '\0';
        strncpy(out[0].display, "English", 31);
        out[0].display[31] = '\0';
        count = 1;
    }

    serial_puts("[LANG] scanned ");
    serial_puts_num(count);
    serial_puts(" available languages\n");
    return count;
}

lang_code_t lang_code_from_available_index(int index) {
    if (index < 0) return LANG_EN;
    const char* code = lang_code_str((lang_code_t)index);
    return lang_code_from_str(code);
}

int lang_save_global(const char* code) {
    if (!code || !code[0]) return -1;

    char saved_user[32];
    saved_user[0] = '\0';
    uint32_t saved_uid = 0;
    uint32_t saved_gid = 0;

    const char* cur = task_get_username();
    if (cur) {
        strncpy(saved_user, cur, 31);
        saved_user[31] = '\0';
    }
    saved_uid = task_get_uid();
    saved_gid = task_get_gid();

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
                    kfree(existing);
                    existing = NULL;
                } else {
                    existing[existing_size] = '\0';
                }
            }
        }
        vfs_close(f);
    }

    char new_content[4096];
    int pos = 0;
    int wrote = 0;
    int clen = (int)strlen(code);

    if (existing) {
        char* line = existing;
        while (*line) {
            char* nl = line;
            while (*nl && *nl != '\n') nl++;
            int len = (int)(nl - line);

            if (len > 0) {
                int is_ours = 0;
                if (len >= 5 && strncmp(line, "lang=", 5) == 0) is_ours = 1;

                if (is_ours) {
                    if (pos + 5 + clen + 1 < 4096) {
                        memcpy(new_content + pos, "lang=", 5); pos += 5;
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
        if (pos + 5 + clen + 1 < 4096) {
            memcpy(new_content + pos, "lang=", 5); pos += 5;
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

const char* L(const char* key) {
    if (!key) return "";
    uint32_t flags = lang_irq_save();
    int idx = find_entry_in_table(g_entries, g_entry_count, key);
    const char* res = (idx >= 0) ? g_entries[idx].val : key;
    lang_irq_restore(flags);
    return res;
}

const char* Lf(const char* key, ...) {
    const char* fmt = L(key);
    if (!fmt) return "";
    va_list args;
    va_start(args, key);
    vsnprintf(g_fmt_buf, sizeof(g_fmt_buf), fmt, args);
    va_end(args);
    return g_fmt_buf;
}