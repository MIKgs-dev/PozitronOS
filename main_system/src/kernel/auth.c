#include "kernel/auth.h"
#include "kernel/memory.h"
#include "drivers/serial.h"
#include "drivers/timer.h"
#include "fs/vfs.h"
#include "lib/string.h"
#include "lib/mini_printf.h"
#include "lib/sha256.h"
#include "lib/pbkdf2.h"
#include "kernel/task.h"

#define AUTH_MAX_LINE 768
#define AUTH_MAX_FAIL_COUNT 5

#define PBKDF2_ITERATIONS   10000
#define PBKDF2_SALT_LEN     16
#define PBKDF2_HASH_LEN     32
#define PBKDF2_PREFIX       "pbkdf2"

typedef struct {
    char username[AUTH_MAX_USERNAME];
    uint32_t uid;
    uint32_t gid;
} auth_saved_task_t;

static void auth_elevate(auth_saved_task_t* s) {
    const char* u = task_get_username();
    if (u) {
        strncpy(s->username, u, AUTH_MAX_USERNAME - 1);
        s->username[AUTH_MAX_USERNAME - 1] = '\0';
    } else {
        s->username[0] = '\0';
    }
    s->uid = task_get_uid();
    s->gid = task_get_gid();
    task_set_user("root", 0, 0);
}

static void auth_restore(auth_saved_task_t* s) {
    task_set_user(s->username[0] ? s->username : "root", s->uid, s->gid);
}

static uint32_t rng_state = 0;

static uint32_t rng_next(void) {
    if (rng_state == 0) {
        rng_state = timer_get_ticks() ^ 0xA5A5A5A5;
        if (rng_state == 0) rng_state = 0x12345678;
    }
    rng_state ^= rng_state << 13;
    rng_state ^= rng_state >> 17;
    rng_state ^= rng_state << 5;
    return rng_state;
}

static void random_bytes(uint8_t* out, size_t len) {
    for (size_t i = 0; i < len; i++) out[i] = (uint8_t)(rng_next() & 0xFF);
}

static void bytes_to_hex(const uint8_t* in, size_t len, char* out) {
    static const char hex[] = "0123456789abcdef";
    for (size_t i = 0; i < len; i++) {
        out[i * 2]     = hex[(in[i] >> 4) & 0xF];
        out[i * 2 + 1] = hex[in[i] & 0xF];
    }
    out[len * 2] = '\0';
}

static int hex_nibble(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static int hex_to_bytes(const char* in, uint8_t* out, size_t out_len) {
    size_t n = strlen(in);
    if (n != out_len * 2) return -1;
    for (size_t i = 0; i < out_len; i++) {
        int hi = hex_nibble(in[i * 2]);
        int lo = hex_nibble(in[i * 2 + 1]);
        if (hi < 0 || lo < 0) return -1;
        out[i] = (uint8_t)((hi << 4) | lo);
    }
    return 0;
}

static uint32_t hash_djb2_legacy(const char* str) {
    uint32_t hash = 5381;
    int c;
    while ((c = *str++)) hash = ((hash << 5) + hash) + c;
    return hash;
}

static int is_legacy_djb2(const char* stored) {
    if (!stored) return 0;
    size_t n = strlen(stored);
    if (n != 8) return 0;
    for (size_t i = 0; i < n; i++) {
        if (hex_nibble(stored[i]) < 0) return 0;
    }
    return 1;
}

static int parse_pbkdf2(const char* stored,
                        uint32_t* iterations,
                        char* salt_hex, size_t salt_hex_size,
                        char* hash_hex, size_t hash_hex_size) {
    if (!stored) return -1;
    const char* p = stored;
    size_t plen = strlen(PBKDF2_PREFIX);
    if (strncmp(p, PBKDF2_PREFIX, plen) != 0) return -1;
    if (p[plen] != '$') return -1;
    p += plen + 1;

    uint32_t iter = 0;
    while (*p >= '0' && *p <= '9') { iter = iter * 10 + (uint32_t)(*p - '0'); p++; }
    if (iter == 0) return -1;
    if (*p != '$') return -1;
    p++;

    const char* s_start = p;
    while (*p && *p != '$') p++;
    if (*p != '$') return -1;
    size_t s_len = (size_t)(p - s_start);
    if (s_len == 0 || s_len >= salt_hex_size) return -1;
    for (size_t i = 0; i < s_len; i++) salt_hex[i] = s_start[i];
    salt_hex[s_len] = '\0';
    p++;

    const char* h_start = p;
    while (*p && *p != '$' && *p != ':') p++;
    size_t h_len = (size_t)(p - h_start);
    if (h_len == 0 || h_len >= hash_hex_size) return -1;
    for (size_t i = 0; i < h_len; i++) hash_hex[i] = h_start[i];
    hash_hex[h_len] = '\0';

    *iterations = iter;
    return 0;
}

const char* auth_hash_password(const char* password) {
    static char out[128];
    if (!password) { out[0] = '\0'; return out; }

    uint8_t salt[PBKDF2_SALT_LEN];
    random_bytes(salt, sizeof(salt));

    uint8_t derived[PBKDF2_HASH_LEN];
    if (pbkdf2_hmac_sha256((const uint8_t*)password, strlen(password),
                           salt, sizeof(salt),
                           PBKDF2_ITERATIONS,
                           derived, sizeof(derived)) != 0) {
        out[0] = '\0';
        return out;
    }

    char salt_hex[PBKDF2_SALT_LEN * 2 + 1];
    char hash_hex[PBKDF2_HASH_LEN * 2 + 1];
    bytes_to_hex(salt, sizeof(salt), salt_hex);
    bytes_to_hex(derived, sizeof(derived), hash_hex);

    sprintf(out, "%s$%u$%s$%s", PBKDF2_PREFIX, (unsigned)PBKDF2_ITERATIONS,
            salt_hex, hash_hex);
    return out;
}

int auth_check_hash(const char* password, const char* stored) {
    if (!password || !stored || !stored[0]) return 0;

    if (is_legacy_djb2(stored)) {
        uint32_t h = hash_djb2_legacy(password);
        char buf[9];
        const char hex[] = "0123456789ABCDEF";
        for (int i = 0; i < 8; i++) { buf[7 - i] = hex[h & 0xF]; h >>= 4; }
        buf[8] = '\0';
        return strcmp(buf, stored) == 0;
    }

    uint32_t iterations = 0;
    char salt_hex[PBKDF2_SALT_LEN * 2 + 1];
    char hash_hex[PBKDF2_HASH_LEN * 2 + 1];
    if (parse_pbkdf2(stored, &iterations, salt_hex, sizeof(salt_hex),
                     hash_hex, sizeof(hash_hex)) != 0) return 0;

    uint8_t salt[PBKDF2_SALT_LEN];
    uint8_t expected[PBKDF2_HASH_LEN];
    if (hex_to_bytes(salt_hex, salt, sizeof(salt)) != 0) return 0;
    if (hex_to_bytes(hash_hex, expected, sizeof(expected)) != 0) return 0;

    uint8_t derived[PBKDF2_HASH_LEN];
    if (pbkdf2_hmac_sha256((const uint8_t*)password, strlen(password),
                           salt, sizeof(salt),
                           iterations,
                           derived, sizeof(derived)) != 0) return 0;

    uint8_t diff = 0;
    for (size_t i = 0; i < sizeof(derived); i++) diff |= derived[i] ^ expected[i];
    return diff == 0;
}

static int parse_passwd_line(char* line, auth_user_t* user) {
    if (!line || !user) return -1;

    char* token = line;
    char* end;
    memset(user, 0, sizeof(auth_user_t));

    end = strchr(token, ':'); if (!end) return -1; *end = '\0';
    strncpy(user->username, token, AUTH_MAX_USERNAME - 1); token = end + 1;

    end = strchr(token, ':'); if (!end) return -1; *end = '\0';
    strncpy(user->password_hash, token, sizeof(user->password_hash) - 1); token = end + 1;

    end = strchr(token, ':'); if (!end) return -1; *end = '\0';
    user->uid = atoi(token); token = end + 1;

    end = strchr(token, ':'); if (!end) return -1; *end = '\0';
    user->gid = atoi(token); token = end + 1;

    end = strchr(token, ':'); if (!end) return -1; *end = '\0';
    strncpy(user->fullname, token, AUTH_MAX_FULLNAME - 1); token = end + 1;

    end = strchr(token, ':'); if (!end) return -1; *end = '\0';
    strncpy(user->hint, token, AUTH_MAX_HINT - 1); token = end + 1;

    end = strchr(token, ':'); if (!end) return -1; *end = '\0';
    strncpy(user->home, token, AUTH_MAX_HOME - 1); token = end + 1;

    end = strchr(token, ':'); if (!end) return -1; *end = '\0';
    strncpy(user->shell, token, AUTH_MAX_SHELL - 1); token = end + 1;

    end = strchr(token, ':');
    if (end) {
        *end = '\0';
        char* flags = token;
        token = end + 1;
        user->disabled = (strchr(flags, 'D') != NULL);
        user->locked = (strchr(flags, 'L') != NULL);
        user->autologin = (strchr(flags, 'A') != NULL);
        user->creator_uid = (uint32_t)atoi(token);
    } else {
        user->creator_uid = 0;
    }
    return 0;
}

static void format_passwd_line(auth_user_t* user, char* out, int out_size) {
    (void)out_size;
    char flags[4] = {0};
    int fi = 0;
    if (user->disabled) flags[fi++] = 'D';
    if (user->locked) flags[fi++] = 'L';
    if (user->autologin) flags[fi++] = 'A';
    flags[fi] = '\0';

    sprintf(out, "%s:%s:%d:%d:%s:%s:%s:%s:%s:%u\n",
            user->username, user->password_hash, user->uid, user->gid,
            user->fullname, user->hint, user->home, user->shell, flags,
            (unsigned)user->creator_uid);
}

static char* read_entire_file(const char* path, uint32_t* size) {
    auth_saved_task_t saved;
    auth_elevate(&saved);

    struct vfs_file* file;
    if (vfs_open(path, FS_O_RDONLY, &file) != 0) {
        auth_restore(&saved);
        return NULL;
    }

    vfs_lseek(file, 0, 2);
    uint32_t file_size = file->f_pos;
    vfs_lseek(file, 0, 0);

    if (file_size > 65536) { vfs_close(file); auth_restore(&saved); return NULL; }

    if (file_size == 0) {
        char* empty = (char*)kmalloc(1);
        if (empty) empty[0] = '\0';
        if (size) *size = 0;
        vfs_close(file);
        auth_restore(&saved);
        return empty;
    }

    char* content = (char*)kmalloc(file_size + 1);
    if (!content) { vfs_close(file); auth_restore(&saved); return NULL; }

    uint32_t br;
    if (vfs_read(file, content, file_size, &br) != 0 || br != file_size) {
        kfree(content);
        vfs_close(file);
        auth_restore(&saved);
        return NULL;
    }
    content[file_size] = '\0';
    vfs_close(file);

    if (size) *size = file_size;
    auth_restore(&saved);
    return content;
}

static int write_entire_file(const char* path, const char* content, uint32_t size) {
    auth_saved_task_t saved;
    auth_elevate(&saved);

    struct vfs_file* file;
    if (vfs_open(path, FS_O_WRONLY | FS_O_CREAT | FS_O_TRUNC, &file) != 0) {
        auth_restore(&saved);
        return -1;
    }
    uint32_t written;
    int ret = vfs_write(file, content, size, &written);
    vfs_close(file);
    auth_restore(&saved);
    return (ret == 0 && written == size) ? 0 : -1;
}

static int find_user_in_passwd(const char* username, auth_user_t* out_user) {
    if (!username || !out_user) return -1;

    char uname[AUTH_MAX_USERNAME];
    strncpy(uname, username, AUTH_MAX_USERNAME - 1);
    uname[AUTH_MAX_USERNAME - 1] = '\0';

    uint32_t file_size;
    char* content = read_entire_file(AUTH_PASSWD_PATH, &file_size);
    if (!content) return -1;

    char* line = strtok(content, "\n");
    int found = 0;

    while (line) {
        char* colon = strchr(line, ':');
        if (colon) {
            *colon = '\0';
            if (strcmp(line, uname) == 0) {
                *colon = ':';
                if (parse_passwd_line(line, out_user) == 0) found = 1;
                break;
            }
        }
        line = strtok(NULL, "\n");
    }

    kfree(content);
    return found ? 0 : -1;
}

static int update_user_in_passwd(auth_user_t* user) {
    if (!user) return -1;

    char uname[AUTH_MAX_USERNAME];
    strncpy(uname, user->username, AUTH_MAX_USERNAME - 1);
    uname[AUTH_MAX_USERNAME - 1] = '\0';

    uint32_t file_size;
    char* content = read_entire_file(AUTH_PASSWD_PATH, &file_size);
    if (!content) return -1;

    char* new_content = NULL;
    uint32_t new_size = 0;
    char* line = strtok(content, "\n");
    int found = 0;

    while (line) {
        char* colon = strchr(line, ':');
        if (colon) {
            *colon = '\0';
            if (strcmp(line, uname) == 0) {
                char new_line[AUTH_MAX_LINE];
                format_passwd_line(user, new_line, AUTH_MAX_LINE);
                uint32_t len = strlen(new_line);
                char* tmp = (char*)krealloc(new_content, new_size + len + 1);
                if (!tmp) { kfree(content); return -1; }
                new_content = tmp;
                memcpy(new_content + new_size, new_line, len);
                new_size += len;
                found = 1;
            } else {
                *colon = ':';
                uint32_t len = strlen(line) + 1;
                char* tmp = (char*)krealloc(new_content, new_size + len + 1);
                if (!tmp) { kfree(content); return -1; }
                new_content = tmp;
                memcpy(new_content + new_size, line, len);
                new_content[new_size + len - 1] = '\n';
                new_size += len;
            }
        }
        line = strtok(NULL, "\n");
    }

    if (!found) {
        char new_line[AUTH_MAX_LINE];
        format_passwd_line(user, new_line, AUTH_MAX_LINE);
        uint32_t len = strlen(new_line);
        char* tmp = (char*)krealloc(new_content, new_size + len + 1);
        if (tmp) {
            new_content = tmp;
            memcpy(new_content + new_size, new_line, len);
            new_size += len;
        }
    }

    kfree(content);
    if (!new_content) return -1;

    int ret = write_entire_file(AUTH_PASSWD_PATH, new_content, new_size);
    kfree(new_content);
    return ret;
}

static int remove_user_from_passwd(const char* username) {
    if (!username) return -1;

    char uname[AUTH_MAX_USERNAME];
    strncpy(uname, username, AUTH_MAX_USERNAME - 1);
    uname[AUTH_MAX_USERNAME - 1] = '\0';

    uint32_t file_size;
    char* content = read_entire_file(AUTH_PASSWD_PATH, &file_size);
    if (!content) return -1;

    char* new_content = NULL;
    uint32_t new_size = 0;
    char* line = strtok(content, "\n");
    int found = 0;

    while (line) {
        char* colon = strchr(line, ':');
        if (colon) {
            *colon = '\0';
            if (strcmp(line, uname) != 0) {
                *colon = ':';
                uint32_t len = strlen(line) + 1;
                char* tmp = (char*)krealloc(new_content, new_size + len + 1);
                if (!tmp) { kfree(content); if (new_content) kfree(new_content); return -1; }
                new_content = tmp;
                memcpy(new_content + new_size, line, len);
                new_content[new_size + len - 1] = '\n';
                new_size += len;
            } else {
                found = 1;
            }
        }
        line = strtok(NULL, "\n");
    }

    kfree(content);

    if (!found) { if (new_content) kfree(new_content); return -1; }

    int ret = write_entire_file(AUTH_PASSWD_PATH, new_content ? new_content : "", new_size);
    if (new_content) kfree(new_content);
    return ret;
}

static void copy_file_raw(const char* src, const char* dst) {
    auth_saved_task_t saved;
    auth_elevate(&saved);

    struct vfs_file* fsrc = NULL;
    if (vfs_open(src, FS_O_RDONLY, &fsrc) != 0) { auth_restore(&saved); return; }

    vfs_lseek(fsrc, 0, 2);
    uint32_t size = fsrc->f_pos;
    vfs_lseek(fsrc, 0, 0);
    if (size == 0 || size > 1024 * 1024) { vfs_close(fsrc); auth_restore(&saved); return; }

    uint8_t* buf = (uint8_t*)kmalloc(size);
    if (!buf) { vfs_close(fsrc); auth_restore(&saved); return; }

    uint32_t br = 0;
    if (vfs_read(fsrc, buf, size, &br) != 0 || br != size) {
        kfree(buf); vfs_close(fsrc); auth_restore(&saved); return;
    }
    vfs_close(fsrc);

    struct vfs_file* fdst = NULL;
    if (vfs_open(dst, FS_O_WRONLY | FS_O_CREAT | FS_O_TRUNC, &fdst) != 0) {
        kfree(buf); auth_restore(&saved); return;
    }
    uint32_t bw = 0;
    vfs_write(fdst, buf, size, &bw);
    vfs_close(fdst);
    kfree(buf);

    auth_restore(&saved);
}

static int chown_inode_at(const char* path, uint32_t uid, uint32_t gid, uint16_t perm) {
    struct vfs_inode* inode = NULL;
    if (vfs_stat(path, &inode) != 0 || !inode) return -1;
    inode->i_uid  = uid;
    inode->i_gid  = gid;
    inode->i_perm = perm;
    if (inode->sb && inode->sb->sops && inode->sb->sops->write_inode) {
        return inode->sb->sops->write_inode(inode->sb, inode);
    }
    return -1;
}

static int auth_chown_tree(const char* path, uint32_t uid, uint32_t gid) {
    if (!path) return -1;
    struct vfs_inode* inode = NULL;
    if (vfs_stat(path, &inode) != 0 || !inode) return -1;

    if (inode->i_mode & FS_DIRECTORY) {
        chown_inode_at(path, uid, gid, 0755);
        struct vfs_file* dir = NULL;
        if (vfs_open(path, FS_O_RDONLY | FS_O_DIRECTORY, &dir) != 0) return -1;
        struct vfs_dirent de;
        uint32_t br;
        char child[256];
        while (vfs_readdir(dir, &de, &br) == 0 && br > 0) {
            if (strcmp(de.d_name, ".") == 0 || strcmp(de.d_name, "..") == 0) continue;
            int pos = 0;
            while (path[pos] && pos < 200) { child[pos] = path[pos]; pos++; }
            if (pos > 0 && child[pos - 1] != '/' && pos < 255) child[pos++] = '/';
            int k = 0;
            while (de.d_name[k] && pos < 255) child[pos++] = de.d_name[k++];
            child[pos] = '\0';
            auth_chown_tree(child, uid, gid);
        }
        vfs_close(dir);
    } else {
        chown_inode_at(path, uid, gid, 0644);
    }
    return 0;
}

static int auth_remove_tree_internal(const char* path) {
    if (!path) return -1;
    struct vfs_inode* inode = NULL;
    if (vfs_stat(path, &inode) != 0 || !inode) return -1;

    if (inode->i_mode & FS_DIRECTORY) {
        struct vfs_file* dir = NULL;
        if (vfs_open(path, FS_O_RDONLY | FS_O_DIRECTORY, &dir) != 0) return -1;
        struct vfs_dirent de;
        uint32_t br;
        char child[256];
        while (vfs_readdir(dir, &de, &br) == 0 && br > 0) {
            if (strcmp(de.d_name, ".") == 0 || strcmp(de.d_name, "..") == 0) continue;
            int pos = 0;
            while (path[pos] && pos < 200) { child[pos] = path[pos]; pos++; }
            if (pos > 0 && child[pos - 1] != '/' && pos < 255) child[pos++] = '/';
            int k = 0;
            while (de.d_name[k] && pos < 255) child[pos++] = de.d_name[k++];
            child[pos] = '\0';
            auth_remove_tree_internal(child);
        }
        vfs_close(dir);
        return vfs_rmdir(path);
    } else {
        return vfs_unlink(path);
    }
}

static int auth_remove_tree(const char* path) {
    if (!path) return -1;
    return auth_remove_tree_internal(path);
}

static uint32_t auth_max_user_uid(void) {
    int count = 0;
    char** users = auth_get_all_users(&count);
    uint32_t max_uid = 0;
    for (int i = 0; i < count; i++) {
        auth_user_t* u = auth_get_user(users[i]);
        if (u) {
            if (u->uid >= 1001 && u->uid < 65534 && u->uid > max_uid) max_uid = u->uid;
            auth_free_user(u);
        }
        kfree(users[i]);
    }
    if (users) kfree(users);
    return max_uid;
}

static int auth_has_admin_except(const char* exclude) {
    int count = 0;
    char** users = auth_get_all_users(&count);
    int found = 0;
    for (int i = 0; i < count; i++) {
        if (exclude && strcmp(users[i], exclude) == 0) { kfree(users[i]); continue; }
        auth_user_t* u = auth_get_user(users[i]);
        if (u) {
            if (u->uid == AUTH_ROLE_ADMIN) found = 1;
            auth_free_user(u);
        }
        kfree(users[i]);
        if (found) break;
    }
    if (users) kfree(users);
    return found;
}

int auth_init(void) {
    serial_puts("[AUTH] Initializing authentication system\n");

    auth_saved_task_t saved;
    auth_elevate(&saved);

    struct vfs_file* file;
    if (vfs_open(AUTH_PASSWD_PATH, FS_O_RDONLY, &file) != 0) {
        serial_puts("[AUTH] /etc/passwd not found, creating empty\n");
        vfs_open(AUTH_PASSWD_PATH, FS_O_WRONLY | FS_O_CREAT, &file);
        if (file) vfs_close(file);

        struct vfs_inode* inode = NULL;
        if (vfs_stat(AUTH_PASSWD_PATH, &inode) == 0 && inode) {
            inode->i_uid = 0;
            inode->i_gid = 0;
            inode->i_perm = 0600;
            if (inode->sb && inode->sb->sops && inode->sb->sops->write_inode) {
                inode->sb->sops->write_inode(inode->sb, inode);
            }
        }
    } else {
        vfs_close(file);
    }

    auth_restore(&saved);

    rng_state = timer_get_ticks() ^ 0xA5A5A5A5;
    if (rng_state == 0) rng_state = 0x12345678;
    random_bytes((uint8_t*)&rng_state, sizeof(rng_state));

    return 0;
}

auth_user_t* auth_get_user(const char* username) {
    if (!username) return NULL;
    auth_user_t* user = (auth_user_t*)kmalloc(sizeof(auth_user_t));
    if (!user) return NULL;
    if (find_user_in_passwd(username, user) == 0) return user;
    kfree(user);
    return NULL;
}

void auth_free_user(auth_user_t* user) {
    if (user) kfree(user);
}

auth_status_t auth_verify(const char* username, const char* password) {
    if (!username || !password) return AUTH_ERR_INTERNAL;

    auth_user_t* user = auth_get_user(username);
    if (!user) return AUTH_ERR_USER_NOT_FOUND;

    if (user->disabled) { auth_free_user(user); return AUTH_ERR_DISABLED; }
    if (user->locked)   { auth_free_user(user); return AUTH_ERR_LOCKED; }

    int ok;
    if (!user->password_hash[0]) ok = 1;
    else ok = auth_check_hash(password, user->password_hash);

    if (ok && is_legacy_djb2(user->password_hash)) {
        const char* new_hash = auth_hash_password(password);
        if (new_hash && new_hash[0]) {
            strncpy(user->password_hash, new_hash, sizeof(user->password_hash) - 1);
            update_user_in_passwd(user);
        }
    }

    auth_free_user(user);
    return ok ? AUTH_OK : AUTH_ERR_WRONG_PASSWORD;
}

auth_status_t auth_verify_with_lockout(const char* username, const char* password) {
    if (!username || !password) return AUTH_ERR_INTERNAL;

    auth_user_t* user = auth_get_user(username);
    if (!user) return AUTH_ERR_USER_NOT_FOUND;

    if (user->disabled) { auth_free_user(user); return AUTH_ERR_DISABLED; }
    if (user->locked)   { auth_free_user(user); return AUTH_ERR_LOCKED; }

    int ok;
    if (!user->password_hash[0]) ok = 1;
    else ok = auth_check_hash(password, user->password_hash);

    if (ok) {
        user->fail_count = 0;
        user->last_login = timer_get_ticks();
        if (is_legacy_djb2(user->password_hash)) {
            const char* new_hash = auth_hash_password(password);
            if (new_hash && new_hash[0]) {
                strncpy(user->password_hash, new_hash, sizeof(user->password_hash) - 1);
            }
        }
        update_user_in_passwd(user);
        auth_free_user(user);
        return AUTH_OK;
    }

    user->fail_count++;
    if (user->fail_count >= AUTH_MAX_FAIL_COUNT) {
        user->locked = 1;
        serial_puts("[AUTH] User "); serial_puts(username); serial_puts(" has been locked\n");
    }
    update_user_in_passwd(user);
    auth_free_user(user);
    return AUTH_ERR_WRONG_PASSWORD;
}

auth_status_t auth_change_password(const char* username, const char* old_password, const char* new_password) {
    if (!username || !new_password) return AUTH_ERR_INTERNAL;
    if (strlen(new_password) == 0) return AUTH_ERR_INTERNAL;

    auth_status_t status;
    if (!old_password) status = AUTH_OK;
    else status = auth_verify(username, old_password);
    if (status != AUTH_OK) return status;

    return auth_force_change_password(username, new_password);
}

auth_status_t auth_force_change_password(const char* username, const char* new_password) {
    if (!username || !new_password) return AUTH_ERR_INTERNAL;

    auth_user_t* user = auth_get_user(username);
    if (!user) return AUTH_ERR_USER_NOT_FOUND;

    const char* new_hash = auth_hash_password(new_password);
    if (!new_hash || !new_hash[0]) { auth_free_user(user); return AUTH_ERR_INTERNAL; }
    strncpy(user->password_hash, new_hash, sizeof(user->password_hash) - 1);

    int ret = update_user_in_passwd(user);
    auth_free_user(user);

    return ret == 0 ? AUTH_OK : AUTH_ERR_INTERNAL;
}

int auth_user_exists(const char* username) {
    auth_user_t* user = auth_get_user(username);
    if (user) { auth_free_user(user); return 1; }
    return 0;
}

auth_status_t auth_create_user(const char* username, const char* password,
                                const char* fullname, const char* hint,
                                const char* home, const char* shell,
                                uint32_t target_role) {
    if (!username || !username[0]) return AUTH_ERR_INTERNAL;
    if (strlen(username) >= AUTH_MAX_USERNAME) return AUTH_ERR_INTERNAL;

    for (uint32_t i = 0; username[i]; i++) {
        if (username[i] == ':' || username[i] == '/' || username[i] == '\n') {
            return AUTH_ERR_INTERNAL;
        }
    }

    if (auth_user_exists(username)) return AUTH_ERR_EXISTS;

    uint32_t caller_uid = task_get_uid();

    uint32_t new_uid;
    if (target_role == AUTH_ROLE_ADMIN) {
        if (caller_uid != 0) return AUTH_ERR_NO_ACCESS;
        if (auth_has_admin_except(NULL)) return AUTH_ERR_EXISTS;
        new_uid = AUTH_ROLE_ADMIN;
    } else if (target_role == AUTH_ROLE_GUEST) {
        if (caller_uid != 0 && caller_uid != AUTH_ROLE_ADMIN &&
            caller_uid < 1001) return AUTH_ERR_NO_ACCESS;
        if (caller_uid == AUTH_ROLE_GUEST) return AUTH_ERR_NO_ACCESS;
        new_uid = AUTH_ROLE_GUEST;
    } else {
        if (caller_uid == AUTH_ROLE_GUEST) return AUTH_ERR_NO_ACCESS;
        uint32_t max_uid = auth_max_user_uid();
        new_uid = (max_uid >= 1001) ? (max_uid + 1) : 1001;
        if (new_uid == AUTH_ROLE_ADMIN || new_uid == AUTH_ROLE_GUEST) new_uid++;
    }

    char home_buf[AUTH_MAX_HOME];
    if (home && home[0]) {
        strncpy(home_buf, home, AUTH_MAX_HOME - 1);
        home_buf[AUTH_MAX_HOME - 1] = '\0';
    } else {
        sprintf(home_buf, "/users/%s", username);
    }

    auth_saved_task_t saved;
    auth_elevate(&saved);

    if (vfs_mkdir_p(home_buf, 0755) != 0) {
        auth_restore(&saved);
        return AUTH_ERR_IO;
    }

    int template_ok = 0;
    {
        struct vfs_inode* tmpl = NULL;
        if (vfs_stat(AUTH_DEFAULT_TEMPLATE, &tmpl) == 0 && tmpl) template_ok = 1;
    }
    if (template_ok) {
        vfs_copy_dir(AUTH_DEFAULT_TEMPLATE, home_buf);
    } else {
        const char* subdirs[] = { "Desktop", "Documents", "Downloads", "Music",
                                  "Pictures", "ProgData", "Programs", "Videos" };
        char sub[512];
        for (int i = 0; i < 8; i++) { sprintf(sub, "%s/%s", home_buf, subdirs[i]); vfs_mkdir_p(sub, 0755); }
    }

    char conf_dir[AUTH_MAX_HOME + 8];
    sprintf(conf_dir, "%s/conf", home_buf);
    vfs_mkdir_p(conf_dir, 0755);

    char theme_dst[AUTH_MAX_HOME + 32];
    sprintf(theme_dst, "%s/colors.conf", conf_dir);
    copy_file_raw(AUTH_GLOBAL_THEME, theme_dst);

    char assoc_dst[AUTH_MAX_HOME + 32];
    sprintf(assoc_dst, "%s/associations.conf", conf_dir);
    copy_file_raw(AUTH_GLOBAL_ASSOC, assoc_dst);

    auth_chown_tree(home_buf, new_uid, new_uid);

    auth_user_t user;
    memset(&user, 0, sizeof(user));
    strncpy(user.username, username, AUTH_MAX_USERNAME - 1);
    if (password && password[0]) {
        const char* h = auth_hash_password(password);
        strncpy(user.password_hash, h, sizeof(user.password_hash) - 1);
    } else {
        user.password_hash[0] = '\0';
    }
    user.uid = new_uid;
    user.gid = new_uid;
    strncpy(user.fullname, fullname ? fullname : username, AUTH_MAX_FULLNAME - 1);
    strncpy(user.hint, hint ? hint : "", AUTH_MAX_HINT - 1);
    strncpy(user.home, home_buf, AUTH_MAX_HOME - 1);
    strncpy(user.shell, shell ? shell : "/bin/desktop", AUTH_MAX_SHELL - 1);
    user.creator_uid = caller_uid;

    if (update_user_in_passwd(&user) != 0) {
        auth_remove_tree(home_buf);
        auth_restore(&saved);
        return AUTH_ERR_IO;
    }

    auth_restore(&saved);

    serial_puts("[AUTH] Created user ");
    serial_puts(username);
    serial_puts(" (uid=");
    serial_puts_num(new_uid);
    serial_puts(")\n");

    return AUTH_OK;
}

auth_status_t auth_delete_user(const char* username, int delete_home) {
    if (!username || !username[0]) return AUTH_ERR_INTERNAL;

    char uname[AUTH_MAX_USERNAME];
    strncpy(uname, username, AUTH_MAX_USERNAME - 1);
    uname[AUTH_MAX_USERNAME - 1] = '\0';

    auth_user_t* user = auth_get_user(uname);
    if (!user) return AUTH_ERR_USER_NOT_FOUND;

    uint32_t caller_uid = task_get_uid();

    if (user->uid == 0) { auth_free_user(user); return AUTH_ERR_NO_ACCESS; }
    if (caller_uid == AUTH_ROLE_GUEST) { auth_free_user(user); return AUTH_ERR_NO_ACCESS; }

    if (caller_uid != 0 && caller_uid != AUTH_ROLE_ADMIN) {
        if (user->uid == AUTH_ROLE_ADMIN) { auth_free_user(user); return AUTH_ERR_NO_ACCESS; }
        if (user->creator_uid != caller_uid) { auth_free_user(user); return AUTH_ERR_NO_ACCESS; }
    }

    if (user->uid == AUTH_ROLE_ADMIN) {
        if (!auth_has_admin_except(uname)) { auth_free_user(user); return AUTH_ERR_NO_ACCESS; }
    }

    char home_buf[AUTH_MAX_HOME];
    strncpy(home_buf, user->home, AUTH_MAX_HOME - 1);
    home_buf[AUTH_MAX_HOME - 1] = '\0';
    auth_free_user(user);

    auth_saved_task_t saved;
    auth_elevate(&saved);

    if (remove_user_from_passwd(uname) != 0) {
        auth_restore(&saved);
        return AUTH_ERR_IO;
    }

    if (delete_home && home_buf[0]) auth_remove_tree(home_buf);

    auth_restore(&saved);

    serial_puts("[AUTH] Deleted user ");
    serial_puts(uname);
    serial_puts("\n");

    return AUTH_OK;
}

auth_status_t auth_rename_user(const char* old_name, const char* new_name) {
    if (!old_name || !old_name[0] || !new_name || !new_name[0]) return AUTH_ERR_INTERNAL;
    if (strlen(new_name) >= AUTH_MAX_USERNAME) return AUTH_ERR_INTERNAL;

    for (uint32_t i = 0; new_name[i]; i++) {
        if (new_name[i] == ':' || new_name[i] == '/' || new_name[i] == '\n') return AUTH_ERR_INTERNAL;
    }

    if (strcmp(old_name, new_name) == 0) return AUTH_OK;

    char old_uname[AUTH_MAX_USERNAME];
    strncpy(old_uname, old_name, AUTH_MAX_USERNAME - 1);
    old_uname[AUTH_MAX_USERNAME - 1] = '\0';

    char new_uname[AUTH_MAX_USERNAME];
    strncpy(new_uname, new_name, AUTH_MAX_USERNAME - 1);
    new_uname[AUTH_MAX_USERNAME - 1] = '\0';

    auth_user_t* user = auth_get_user(old_uname);
    if (!user) return AUTH_ERR_USER_NOT_FOUND;

    if (auth_user_exists(new_uname)) { auth_free_user(user); return AUTH_ERR_EXISTS; }

    if (user->uid == 0) { auth_free_user(user); return AUTH_ERR_NO_ACCESS; }

    uint32_t caller_uid = task_get_uid();
    int is_self = (strcmp(task_get_username(), old_uname) == 0);

    if (caller_uid == AUTH_ROLE_GUEST) {
        if (!is_self) { auth_free_user(user); return AUTH_ERR_NO_ACCESS; }
    } else if (caller_uid == AUTH_ROLE_ADMIN) {
        if (user->uid == AUTH_ROLE_ADMIN && !is_self) {
            auth_free_user(user);
            return AUTH_ERR_NO_ACCESS;
        }
    } else if (caller_uid != 0) {
        if (!is_self) { auth_free_user(user); return AUTH_ERR_NO_ACCESS; }
    }

    char old_home[AUTH_MAX_HOME];
    strncpy(old_home, user->home, AUTH_MAX_HOME - 1);
    old_home[AUTH_MAX_HOME - 1] = '\0';

    char new_home[AUTH_MAX_HOME];
    sprintf(new_home, "/users/%s", new_uname);

    auth_saved_task_t saved;
    auth_elevate(&saved);

    int home_moved = 0;
    {
        struct vfs_inode* old_inode = NULL;
        if (vfs_stat(old_home, &old_inode) == 0 && old_inode) {
            if (vfs_rename(old_home, new_home) != 0) {
                auth_restore(&saved);
                auth_free_user(user);
                return AUTH_ERR_IO;
            }
            home_moved = 1;
        }
    }

    strncpy(user->username, new_uname, AUTH_MAX_USERNAME - 1);
    user->username[AUTH_MAX_USERNAME - 1] = '\0';
    strncpy(user->home, new_home, AUTH_MAX_HOME - 1);
    user->home[AUTH_MAX_HOME - 1] = '\0';

    if (remove_user_from_passwd(old_uname) != 0) {
        if (home_moved) vfs_rename(new_home, old_home);
        auth_restore(&saved);
        auth_free_user(user);
        return AUTH_ERR_IO;
    }

    if (update_user_in_passwd(user) != 0) {
        if (home_moved) vfs_rename(new_home, old_home);
        auth_restore(&saved);
        auth_free_user(user);
        return AUTH_ERR_IO;
    }

    auth_restore(&saved);
    auth_free_user(user);

    serial_puts("[AUTH] Renamed user ");
    serial_puts(old_uname);
    serial_puts(" -> ");
    serial_puts(new_uname);
    serial_puts("\n");

    return AUTH_OK;
}

auth_status_t auth_set_role(const char* username, uint32_t target_role) {
    if (!username || !username[0]) return AUTH_ERR_INTERNAL;
    if (target_role != AUTH_ROLE_ADMIN && target_role != AUTH_ROLE_GUEST) target_role = AUTH_ROLE_USER;

    char uname[AUTH_MAX_USERNAME];
    strncpy(uname, username, AUTH_MAX_USERNAME - 1);
    uname[AUTH_MAX_USERNAME - 1] = '\0';

    auth_user_t* user = auth_get_user(uname);
    if (!user) return AUTH_ERR_USER_NOT_FOUND;

    if (user->uid == 0) { auth_free_user(user); return AUTH_ERR_NO_ACCESS; }

    uint32_t old_uid = user->uid;
    uint32_t caller_uid = task_get_uid();
    int is_self = (strcmp(task_get_username(), uname) == 0);

    if (caller_uid == AUTH_ROLE_GUEST) { auth_free_user(user); return AUTH_ERR_NO_ACCESS; }

    if (target_role == AUTH_ROLE_USER && old_uid >= 1001 && old_uid < 65534) {
        auth_free_user(user);
        return AUTH_OK;
    }

    uint32_t new_uid;
    if (target_role == AUTH_ROLE_ADMIN) {
        if (caller_uid != 0) { auth_free_user(user); return AUTH_ERR_NO_ACCESS; }
        if (auth_has_admin_except(uname)) { auth_free_user(user); return AUTH_ERR_EXISTS; }
        new_uid = AUTH_ROLE_ADMIN;
    } else if (target_role == AUTH_ROLE_GUEST) {
        if (caller_uid != 0 && caller_uid != AUTH_ROLE_ADMIN) {
            if (!is_self) { auth_free_user(user); return AUTH_ERR_NO_ACCESS; }
        }
        new_uid = AUTH_ROLE_GUEST;
    } else {
        uint32_t max_uid = auth_max_user_uid();
        new_uid = (max_uid >= 1001) ? (max_uid + 1) : 1001;
        if (new_uid == AUTH_ROLE_ADMIN || new_uid == AUTH_ROLE_GUEST) new_uid++;
    }

    if (old_uid == new_uid) { auth_free_user(user); return AUTH_OK; }

    if (caller_uid == AUTH_ROLE_ADMIN) {
        if (old_uid == AUTH_ROLE_ADMIN && !is_self) { auth_free_user(user); return AUTH_ERR_NO_ACCESS; }
        if (is_self && old_uid == AUTH_ROLE_ADMIN && new_uid != AUTH_ROLE_ADMIN) {
            auth_free_user(user);
            return AUTH_ERR_NO_ACCESS;
        }
    }

    char home_buf[AUTH_MAX_HOME];
    strncpy(home_buf, user->home, AUTH_MAX_HOME - 1);
    home_buf[AUTH_MAX_HOME - 1] = '\0';
    auth_free_user(user);

    auth_saved_task_t saved;
    auth_elevate(&saved);

    if (auth_chown_tree(home_buf, new_uid, new_uid) != 0) {
        auth_restore(&saved);
        return AUTH_ERR_IO;
    }

    user = auth_get_user(uname);
    if (!user) { auth_restore(&saved); return AUTH_ERR_USER_NOT_FOUND; }

    user->uid = new_uid;
    user->gid = new_uid;

    int ret = update_user_in_passwd(user);
    auth_free_user(user);

    auth_restore(&saved);

    if (ret != 0) return AUTH_ERR_IO;

    serial_puts("[AUTH] Role changed for ");
    serial_puts(uname);
    serial_puts(" -> uid=");
    serial_puts_num(new_uid);
    serial_puts("\n");

    return AUTH_OK;
}

int auth_create_home(const char* username) {
    if (!username) return -1;

    char uname[AUTH_MAX_USERNAME];
    strncpy(uname, username, AUTH_MAX_USERNAME - 1);
    uname[AUTH_MAX_USERNAME - 1] = '\0';

    auth_saved_task_t saved;
    auth_elevate(&saved);

    char user_path[256];
    sprintf(user_path, "/users/%s", uname);

    int ret = 0;
    if (vfs_mkdir_p(user_path, 0755) != 0) { ret = -1; goto done; }
    if (vfs_copy_dir(AUTH_DEFAULT_TEMPLATE, user_path) != 0) { ret = -1; goto done; }

done:
    auth_restore(&saved);
    return ret;
}

char** auth_get_all_users(int* count) {
    if (!count) return NULL;

    uint32_t file_size;
    char* content = read_entire_file(AUTH_PASSWD_PATH, &file_size);
    if (!content) { *count = 0; return NULL; }

    char** users = NULL;
    int user_count = 0;
    char* line = strtok(content, "\n");

    while (line) {
        char* colon = strchr(line, ':');
        if (colon) {
            *colon = '\0';
            if (strcmp(line, "Default") != 0) {
                char** new_users = (char**)krealloc(users, (user_count + 1) * sizeof(char*));
                if (new_users) {
                    users = new_users;
                    users[user_count] = (char*)kmalloc(strlen(line) + 1);
                    if (users[user_count]) { strcpy(users[user_count], line); user_count++; }
                }
            }
        }
        line = strtok(NULL, "\n");
    }

    kfree(content);
    *count = user_count;
    return users;
}

char* auth_get_home(const char* username) {
    auth_user_t* user = auth_get_user(username);
    if (!user) return NULL;
    char* home = (char*)kmalloc(strlen(user->home) + 1);
    if (home) strcpy(home, user->home);
    auth_free_user(user);
    return home;
}

char* auth_get_shell(const char* username) {
    auth_user_t* user = auth_get_user(username);
    if (!user) return NULL;
    char* shell = (char*)kmalloc(strlen(user->shell) + 1);
    if (shell) strcpy(shell, user->shell);
    auth_free_user(user);
    return shell;
}

char* auth_get_hint(const char* username) {
    auth_user_t* user = auth_get_user(username);
    if (!user) return NULL;
    char* hint = (char*)kmalloc(strlen(user->hint) + 1);
    if (hint) strcpy(hint, user->hint);
    auth_free_user(user);
    return hint;
}

int auth_is_disabled(const char* username) {
    auth_user_t* user = auth_get_user(username);
    if (!user) return 0;
    int r = user->disabled;
    auth_free_user(user);
    return r;
}

int auth_is_locked(const char* username) {
    auth_user_t* user = auth_get_user(username);
    if (!user) return 0;
    int r = user->locked;
    auth_free_user(user);
    return r;
}

auth_status_t auth_disable_user(const char* username, int disable) {
    auth_user_t* user = auth_get_user(username);
    if (!user) return AUTH_ERR_USER_NOT_FOUND;
    user->disabled = disable ? 1 : 0;
    int ret = update_user_in_passwd(user);
    auth_free_user(user);
    return ret == 0 ? AUTH_OK : AUTH_ERR_INTERNAL;
}

auth_status_t auth_lock_user(const char* username) {
    auth_user_t* user = auth_get_user(username);
    if (!user) return AUTH_ERR_USER_NOT_FOUND;
    user->locked = 1;
    int ret = update_user_in_passwd(user);
    auth_free_user(user);
    return ret == 0 ? AUTH_OK : AUTH_ERR_INTERNAL;
}

auth_status_t auth_unlock_user(const char* username) {
    auth_user_t* user = auth_get_user(username);
    if (!user) return AUTH_ERR_USER_NOT_FOUND;
    user->locked = 0;
    user->fail_count = 0;
    int ret = update_user_in_passwd(user);
    auth_free_user(user);
    return ret == 0 ? AUTH_OK : AUTH_ERR_INTERNAL;
}

void auth_reset_fail_count(const char* username) {
    auth_user_t* user = auth_get_user(username);
    if (!user) return;
    user->fail_count = 0;
    update_user_in_passwd(user);
    auth_free_user(user);
}

auth_status_t auth_set_autologin(const char* username, int enabled) {
    if (!username) return AUTH_ERR_INTERNAL;

    char uname[AUTH_MAX_USERNAME];
    strncpy(uname, username, AUTH_MAX_USERNAME - 1);
    uname[AUTH_MAX_USERNAME - 1] = '\0';

    auth_user_t* user = auth_get_user(uname);
    if (!user) return AUTH_ERR_USER_NOT_FOUND;

    user->autologin = enabled ? 1 : 0;

    if (enabled) {
        int count = 0;
        char** all_users = auth_get_all_users(&count);
        if (all_users) {
            for (int i = 0; i < count; i++) {
                if (strcmp(all_users[i], uname) != 0) {
                    auth_user_t* other = auth_get_user(all_users[i]);
                    if (other) {
                        if (other->autologin) { other->autologin = 0; update_user_in_passwd(other); }
                        auth_free_user(other);
                    }
                }
                kfree(all_users[i]);
            }
            kfree(all_users);
        }
    }

    int ret = update_user_in_passwd(user);
    auth_free_user(user);
    return ret == 0 ? AUTH_OK : AUTH_ERR_INTERNAL;
}

int auth_is_autologin_enabled(const char* username) {
    if (!username) return 0;
    auth_user_t* user = auth_get_user(username);
    if (!user) return 0;
    int r = user->autologin;
    auth_free_user(user);
    return r;
}

char* auth_get_autologin_user(void) {
    int count = 0;
    char** all_users = auth_get_all_users(&count);
    if (!all_users) return NULL;
    char* autologin_user = NULL;
    for (int i = 0; i < count; i++) {
        auth_user_t* user = auth_get_user(all_users[i]);
        if (user) {
            if (user->autologin) {
                autologin_user = (char*)kmalloc(strlen(user->username) + 1);
                if (autologin_user) strcpy(autologin_user, user->username);
                auth_free_user(user);
                break;
            }
            auth_free_user(user);
        }
        kfree(all_users[i]);
    }
    kfree(all_users);
    return autologin_user;
}

void auth_clear_autologin(void) {
    int count = 0;
    char** all_users = auth_get_all_users(&count);
    if (!all_users) return;
    for (int i = 0; i < count; i++) {
        auth_user_t* user = auth_get_user(all_users[i]);
        if (user) {
            if (user->autologin) { user->autologin = 0; update_user_in_passwd(user); }
            auth_free_user(user);
        }
        kfree(all_users[i]);
    }
    kfree(all_users);
}

int auth_has_autologin_user(void) {
    int count = 0;
    char** all_users = auth_get_all_users(&count);
    if (!all_users) return 0;
    int found = 0;
    for (int i = 0; i < count; i++) {
        auth_user_t* user = auth_get_user(all_users[i]);
        if (user) {
            if (user->autologin) { found = 1; auth_free_user(user); break; }
            auth_free_user(user);
        }
        kfree(all_users[i]);
    }
    kfree(all_users);
    return found;
}

const char* auth_get_current_user(void) { return task_get_username(); }
uint32_t auth_get_current_uid(void)    { return task_get_uid(); }
uint32_t auth_get_current_gid(void)    { return task_get_gid(); }

void auth_set_current_user(const char* username, uint32_t uid, uint32_t gid) {
    task_set_user(username, uid, gid);
}

static void build_avatar_path(const char* username, char* out, size_t out_size) {
    size_t pos = 0;
    const char* pfx = AUTH_AVATAR_DIR "/";
    while (*pfx && pos < out_size - 1) out[pos++] = *pfx++;
    const char* u = username;
    while (*u && pos < out_size - 1) out[pos++] = *u++;
    out[pos++] = '/';
    const char* nm = AUTH_AVATAR_NAME;
    while (*nm && pos < out_size - 1) out[pos++] = *nm++;
    out[pos] = '\0';
}

auth_status_t auth_set_avatar(const char* username, const char* src_path) {
    if (!username || !src_path) return AUTH_ERR_INTERNAL;

    char uname[AUTH_MAX_USERNAME];
    strncpy(uname, username, AUTH_MAX_USERNAME - 1);
    uname[AUTH_MAX_USERNAME - 1] = '\0';

    char src_buf[AUTH_MAX_HOME];
    strncpy(src_buf, src_path, AUTH_MAX_HOME - 1);
    src_buf[AUTH_MAX_HOME - 1] = '\0';

    if (!auth_user_exists(uname)) return AUTH_ERR_USER_NOT_FOUND;

    auth_saved_task_t saved;
    auth_elevate(&saved);

    struct vfs_file* src = NULL;
    if (vfs_open(src_buf, FS_O_RDONLY, &src) != 0 || !src) {
        auth_restore(&saved);
        return AUTH_ERR_IO;
    }

    vfs_lseek(src, 0, 2);
    uint32_t src_size = src->f_pos;
    vfs_lseek(src, 0, 0);

    if (src_size < 54 || src_size > AUTH_AVATAR_MAX_SIZE) {
        vfs_close(src);
        auth_restore(&saved);
        return AUTH_ERR_BAD_IMAGE;
    }

    uint8_t* buf = (uint8_t*)kmalloc(src_size);
    if (!buf) { vfs_close(src); auth_restore(&saved); return AUTH_ERR_INTERNAL; }

    uint32_t bytes_read = 0;
    if (vfs_read(src, buf, src_size, &bytes_read) != 0 || bytes_read != src_size) {
        kfree(buf); vfs_close(src); auth_restore(&saved);
        return AUTH_ERR_IO;
    }
    vfs_close(src);

    if (buf[0] != 'B' || buf[1] != 'M') {
        kfree(buf); auth_restore(&saved);
        return AUTH_ERR_BAD_IMAGE;
    }

    char dst_path[AUTH_MAX_HOME + 64];
    build_avatar_path(uname, dst_path, sizeof(dst_path));

    struct vfs_file* dst = NULL;
    if (vfs_open(dst_path, FS_O_WRONLY | FS_O_CREAT | FS_O_TRUNC, &dst) != 0 || !dst) {
        kfree(buf); auth_restore(&saved);
        return AUTH_ERR_IO;
    }

    uint32_t written = 0;
    int wr = vfs_write(dst, buf, src_size, &written);
    vfs_close(dst);
    kfree(buf);

    auth_user_t* u = auth_get_user(uname);
    if (u) {
        chown_inode_at(dst_path, u->uid, u->gid, 0644);
        auth_free_user(u);
    }

    auth_restore(&saved);

    if (wr != 0 || written != src_size) return AUTH_ERR_IO;
    return AUTH_OK;
}

auth_status_t auth_remove_avatar(const char* username) {
    if (!username) return AUTH_ERR_INTERNAL;

    char uname[AUTH_MAX_USERNAME];
    strncpy(uname, username, AUTH_MAX_USERNAME - 1);
    uname[AUTH_MAX_USERNAME - 1] = '\0';

    if (!auth_user_exists(uname)) return AUTH_ERR_USER_NOT_FOUND;

    auth_saved_task_t saved;
    auth_elevate(&saved);

    char path[AUTH_MAX_HOME + 64];
    build_avatar_path(uname, path, sizeof(path));

    struct vfs_inode* inode = NULL;
    if (vfs_stat(path, &inode) != 0) {
        auth_restore(&saved);
        return AUTH_OK;
    }

    int r = vfs_unlink(path);
    auth_restore(&saved);
    return r == 0 ? AUTH_OK : AUTH_ERR_IO;
}

auth_status_t auth_save_last_user(const char* username) {
    if (!username || !username[0]) return AUTH_ERR_INTERNAL;

    char uname[AUTH_MAX_USERNAME];
    strncpy(uname, username, AUTH_MAX_USERNAME - 1);
    uname[AUTH_MAX_USERNAME - 1] = '\0';

    if (strlen(uname) >= AUTH_MAX_USERNAME) return AUTH_ERR_INTERNAL;
    if (!auth_user_exists(uname)) return AUTH_ERR_USER_NOT_FOUND;

    auth_saved_task_t saved;
    auth_elevate(&saved);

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

    if (existing) {
        char* line = existing;
        while (*line) {
            char* nl = line;
            while (*nl && *nl != '\n') nl++;
            int len = (int)(nl - line);

            if (len > 0) {
                int is_ours = 0;
                if (len >= 10 && strncmp(line, "last_user=", 10) == 0) is_ours = 1;

                if (is_ours) {
                    int ulen = (int)strlen(uname);
                    if (pos + 10 + ulen + 1 < 4096) {
                        memcpy(new_content + pos, "last_user=", 10); pos += 10;
                        memcpy(new_content + pos, uname, ulen);   pos += ulen;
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
        int ulen = (int)strlen(uname);
        if (pos + 10 + ulen + 1 < 4096) {
            memcpy(new_content + pos, "last_user=", 10); pos += 10;
            memcpy(new_content + pos, uname, ulen);   pos += ulen;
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

    auth_restore(&saved);
    return ret == 0 ? AUTH_OK : AUTH_ERR_IO;
}

char* auth_get_last_user(void) {
    auth_saved_task_t saved;
    auth_elevate(&saved);

    char* result = NULL;

    struct vfs_file* f = NULL;
    if (vfs_open(AUTH_SYS_CONF_PATH, FS_O_RDONLY, &f) == 0 && f) {
        vfs_lseek(f, 0, 2);
        uint32_t sz = f->f_pos;
        vfs_lseek(f, 0, 0);
        if (sz > 0 && sz < 4096) {
            char* buf = (char*)kmalloc(sz + 1);
            if (buf) {
                uint32_t br = 0;
                if (vfs_read(f, buf, sz, &br) == 0 && br == sz) {
                    buf[sz] = '\0';
                    char* line = buf;
                    while (*line) {
                        char* nl = line;
                        while (*nl && *nl != '\n') nl++;
                        int len = (int)(nl - line);
                        if (len >= 10 && strncmp(line, "last_user=", 10) == 0) {
                            int vlen = len - 10;
                            result = (char*)kmalloc(vlen + 1);
                            if (result) {
                                memcpy(result, line + 10, vlen);
                                result[vlen] = '\0';
                            }
                            break;
                        }
                        if (*nl == '\0') break;
                        line = nl + 1;
                    }
                }
                kfree(buf);
            }
        }
        vfs_close(f);
    }

    auth_restore(&saved);
    return result;
}