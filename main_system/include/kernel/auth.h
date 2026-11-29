#ifndef KERNEL_AUTH_H
#define KERNEL_AUTH_H

#include <stdint.h>

#define AUTH_MAX_USERNAME 32
#define AUTH_MAX_PASSWORD 128
#define AUTH_MAX_HOME 256
#define AUTH_MAX_SHELL 64
#define AUTH_MAX_HINT 256
#define AUTH_MAX_FULLNAME 128
#define AUTH_PASSWD_PATH "/etc/passwd"
#define AUTH_AVATAR_DIR  "/users"
#define AUTH_AVATAR_NAME "avatar.bmp"
#define AUTH_AVATAR_MAX_SIZE (16 * 1024 * 1024)

#define AUTH_GLOBAL_CONF_DIR "/PozitronOS/Sys32/confs"
#define AUTH_GLOBAL_THEME    AUTH_GLOBAL_CONF_DIR "/colors.conf"
#define AUTH_GLOBAL_ASSOC    AUTH_GLOBAL_CONF_DIR "/associations.conf"
#define AUTH_DEFAULT_TEMPLATE "/users/Default"

#define AUTH_SYS_CONF_PATH   AUTH_GLOBAL_CONF_DIR "/sys_conf.conf"

#define AUTH_ROLE_ADMIN 1000
#define AUTH_ROLE_USER  0
#define AUTH_ROLE_GUEST 65534

typedef enum {
    AUTH_OK = 0,
    AUTH_ERR_USER_NOT_FOUND = -1,
    AUTH_ERR_WRONG_PASSWORD = -2,
    AUTH_ERR_DISABLED = -3,
    AUTH_ERR_LOCKED = -4,
    AUTH_ERR_INTERNAL = -5,
    AUTH_ERR_NO_ACCESS = -6,
    AUTH_ERR_IO = -7,
    AUTH_ERR_BAD_IMAGE = -8,
    AUTH_ERR_EXISTS = -9
} auth_status_t;

typedef struct {
    char username[AUTH_MAX_USERNAME];
    char password_hash[128];
    uint32_t uid;
    uint32_t gid;
    char fullname[AUTH_MAX_FULLNAME];
    char hint[AUTH_MAX_HINT];
    char home[AUTH_MAX_HOME];
    char shell[AUTH_MAX_SHELL];
    uint8_t disabled;
    uint8_t locked;
    uint8_t autologin;
    uint32_t fail_count;
    uint32_t last_login;
    uint32_t creator_uid;
} auth_user_t;

int auth_init(void);
auth_user_t* auth_get_user(const char* username);
void auth_free_user(auth_user_t* user);
auth_status_t auth_verify(const char* username, const char* password);
auth_status_t auth_verify_with_lockout(const char* username, const char* password);
auth_status_t auth_change_password(const char* username, const char* old_password, const char* new_password);
auth_status_t auth_force_change_password(const char* username, const char* new_password);
auth_status_t auth_create_user(const char* username, const char* password,
                                const char* fullname, const char* hint,
                                const char* home, const char* shell,
                                uint32_t target_role);
auth_status_t auth_delete_user(const char* username, int delete_home);
auth_status_t auth_disable_user(const char* username, int disable);
int auth_is_disabled(const char* username);
auth_status_t auth_lock_user(const char* username);
auth_status_t auth_unlock_user(const char* username);
int auth_is_locked(const char* username);
void auth_reset_fail_count(const char* username);
char* auth_get_home(const char* username);
char* auth_get_shell(const char* username);
char* auth_get_hint(const char* username);
int auth_user_exists(const char* username);
char** auth_get_all_users(int* count);
int auth_create_home(const char* username);
const char* auth_hash_password(const char* password);
int auth_check_hash(const char* password, const char* hash);
auth_status_t auth_set_autologin(const char* username, int enabled);
int auth_is_autologin_enabled(const char* username);
char* auth_get_autologin_user(void);
void auth_clear_autologin(void);
int auth_has_autologin_user(void);
const char* auth_get_current_user(void);
uint32_t auth_get_current_uid(void);
uint32_t auth_get_current_gid(void);
void auth_set_current_user(const char* username, uint32_t uid, uint32_t gid);

auth_status_t auth_set_avatar(const char* username, const char* src_path);
auth_status_t auth_remove_avatar(const char* username);

auth_status_t auth_rename_user(const char* old_name, const char* new_name);
auth_status_t auth_set_role(const char* username, uint32_t target_role);

auth_status_t auth_save_last_user(const char* username);
char* auth_get_last_user(void);

#endif