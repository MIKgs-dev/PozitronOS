#include "gui/start_menu.h"
#include "gui/gui.h"
#include "gui/shutdown.h"
#include "gui/font.h"
#include "drivers/vesa.h"
#include "drivers/serial.h"
#include "drivers/timer.h"
#include "kernel/memory.h"
#include "kernel/task.h"
#include "kernel/auth.h"
#include "kernel/lang.h"
#include "kernel/fs_watch.h"
#include "kernel/session.h"
#include "fs/vfs.h"
#include "loader/elf.h"
#include "lib/string.h"
#include "lib/bmp.h"
#include <stddef.h>

#define SM_MAX_ITEMS        128
#define SM_MAX_LEVELS       6
#define SM_NAME_MAX         64
#define SM_PATH_MAX         256

#define SM_WINDOW_W         260
#define SM_ITEM_H           24
#define SM_HEADER_H         SM_ITEM_H
#define SM_PADDING          2
#define SM_ICON_SIZE        16
#define SM_ICON_PAD         4
#define SM_ARROW_W          12

#define SM_USER_AVATAR_PAD  2
#define SM_USER_AVATAR_SIZE (SM_ITEM_H - SM_USER_AVATAR_PAD * 2)

#define SM_PWR_BTN_SIZE     22
#define SM_PWR_ICON_SIZE    16
#define SM_PWR_MARGIN       6
#define SM_PWR_GAP          6
#define SM_PWR_BAND_H       (SM_PWR_BTN_SIZE + SM_PWR_MARGIN * 2)

#define SM_FONT_PX          12
#define SM_FONT_LINE_H      15

#define SM_COL_BG           0xF0F0F0
#define SM_COL_BORDER       0x808080
#define SM_COL_ITEM_TXT     0x000000
#define SM_COL_ITEM_HOVER   0x989898
#define SM_COL_ITEM_HOVTXT  0xFFFFFF
#define SM_COL_ITEM_PRESS   0x505054
#define SM_COL_ARROW        0x404040
#define SM_COL_ARROW_HOV    0xFFFFFF
#define SM_COL_POWER_BG     0xE1E1E1
#define SM_COL_POWER_HOVER  0xD0D0D0
#define SM_COL_POWER_PRESS  0xC0C0C0
#define SM_COL_SEP          0xC0C0C0
#define SM_COL_EMPTY_TXT    0x707070
#define SM_COL_SCROLL_BG    0xE0E0E0
#define SM_COL_SCROLL_HOV   0xB0B0B0
#define SM_COL_SCROLL_PRS   0x909090
#define SM_COL_USER_TXT     0x202020
#define SM_COL_USER_AV_BG   0xD0D0D0

#define SM_ICON_POZ_PATH        "/PozitronOS/SysFiles/icons/poz_icon.bmp"
#define SM_ICON_FOLDER_PATH     "/PozitronOS/SysFiles/icons/folder_icon.bmp"
#define SM_ICON_POWER_PATH      "/PozitronOS/SysFiles/icons/power_icon.bmp"
#define SM_ICON_RESTART_PATH    "/PozitronOS/SysFiles/icons/restart_icon.bmp"
#define SM_ICON_LOGOUT_PATH     "/PozitronOS/SysFiles/icons/logout_icon.bmp"
#define SM_ICON_USER_DEFAULT    "/PozitronOS/SysFiles/icons/user_default_icon.bmp"

typedef struct {
    char name[SM_NAME_MAX];
    char full_path[SM_PATH_MAX];
    uint8_t is_dir;
} sm_item_t;

typedef struct {
    Window* window;
    int x, y, w, h;

    sm_item_t items[SM_MAX_ITEMS];
    int item_count;
    int hover_index;
    int pressed_index;
    int scroll_offset;

    uint8_t has_power;
    uint8_t has_scroll_arrows;
    int visible_items;

    uint32_t watch_id;
} sm_level_t;

typedef struct {
    uint8_t visible;
    char user_root[SM_PATH_MAX];

    sm_level_t levels[SM_MAX_LEVELS];
    int level_count;

    int power_hover;
    int power_pressed;
    int restart_hover;
    int restart_pressed;
    int logout_hover;
    int logout_pressed;
    int scroll_up_hover;
    int scroll_down_hover;
    int scroll_up_level;
    int scroll_down_level;

    uint32_t root_watch_id;
    uint8_t rescan_needed;
    uint8_t icons_loaded;

    uint32_t* icon_poz;
    uint32_t* icon_folder;
    uint32_t* icon_power;
    uint32_t* icon_restart;
    uint32_t* icon_logout;
    int icon_power_size;
    int icon_restart_size;
    int icon_logout_size;

    uint32_t* user_avatar;
    int user_avatar_size;
    char user_name[SM_NAME_MAX];
    uint32_t user_avatar_mtime;
    uint8_t user_avatar_loaded;
} sm_state_t;

static sm_state_t g_sm;

static int sm_power_icon_size_actual = 0;
static int sm_restart_icon_size_actual = 0;
static int sm_logout_icon_size_actual = 0;
static int sm_poz_icon_size_actual = 0;
static int sm_folder_icon_size_actual = 0;

static void sm_on_dir_change(const char* path, void* userdata) {
    (void)path;
    (void)userdata;
    g_sm.rescan_needed = 1;
}

static uint32_t* sm_scale_pixels(const uint32_t* src, int sw, int sh, int dw, int dh) {
    if (!src || sw <= 0 || sh <= 0 || dw <= 0 || dh <= 0) return NULL;
    uint32_t* dst = (uint32_t*)kmalloc((uint32_t)(dw * dh) * sizeof(uint32_t));
    if (!dst) return NULL;
    for (int y = 0; y < dh; y++) {
        int sy = y * sh / dh;
        if (sy >= sh) sy = sh - 1;
        for (int x = 0; x < dw; x++) {
            int sx = x * sw / dw;
            if (sx >= sw) sx = sw - 1;
            dst[y * dw + x] = src[sy * sw + sx];
        }
    }
    return dst;
}

static uint32_t* sm_load_scaled_icon(const char* path, int target_size, int* out_size) {
    int w = 0, h = 0;
    uint32_t* px = bmp_load(path, &w, &h);
    if (!px) { *out_size = 0; return NULL; }
    if (w == target_size && h == target_size) { *out_size = target_size; return px; }
    uint32_t* sc = sm_scale_pixels(px, w, h, target_size, target_size);
    kfree(px);
    *out_size = sc ? target_size : 0;
    return sc;
}

static void sm_load_icons(void) {
    if (g_sm.icons_loaded) return;
    g_sm.icon_poz = sm_load_scaled_icon(SM_ICON_POZ_PATH, SM_ICON_SIZE, &sm_poz_icon_size_actual);
    g_sm.icon_folder = sm_load_scaled_icon(SM_ICON_FOLDER_PATH, SM_ICON_SIZE, &sm_folder_icon_size_actual);
    g_sm.icon_power = sm_load_scaled_icon(SM_ICON_POWER_PATH, SM_PWR_ICON_SIZE, &sm_power_icon_size_actual);
    if (g_sm.icon_power) g_sm.icon_power_size = SM_PWR_ICON_SIZE;
    g_sm.icon_restart = sm_load_scaled_icon(SM_ICON_RESTART_PATH, SM_PWR_ICON_SIZE, &sm_restart_icon_size_actual);
    if (g_sm.icon_restart) g_sm.icon_restart_size = SM_PWR_ICON_SIZE;
    g_sm.icon_logout = sm_load_scaled_icon(SM_ICON_LOGOUT_PATH, SM_PWR_ICON_SIZE, &sm_logout_icon_size_actual);
    if (g_sm.icon_logout) g_sm.icon_logout_size = SM_PWR_ICON_SIZE;
    g_sm.icons_loaded = 1;
}

static void sm_free_user_avatar(void) {
    if (g_sm.user_avatar) {
        kfree(g_sm.user_avatar);
        g_sm.user_avatar = NULL;
    }
    g_sm.user_avatar_size = 0;
    g_sm.user_avatar_mtime = 0;
    g_sm.user_avatar_loaded = 0;
}

static void sm_build_avatar_path(const char* username, char* out, int out_size) {
    int pos = 0;
    const char* pfx = "/users/";
    while (*pfx && pos < out_size - 1) out[pos++] = *pfx++;
    const char* u = username;
    while (*u && pos < out_size - 32) out[pos++] = *u++;
    const char* sfx = "/avatar.bmp";
    while (*sfx && pos < out_size - 1) out[pos++] = *sfx++;
    out[pos] = '\0';
}

static int sm_load_user_avatar_internal(const char* username, uint32_t expect_mtime) {
    sm_free_user_avatar();
    if (!username || !username[0]) return -1;

    char path[SM_PATH_MAX];
    sm_build_avatar_path(username, path, sizeof(path));

    int w = 0, h = 0;
    uint32_t* px = bmp_load(path, &w, &h);
    if (!px) {
        w = 0; h = 0;
        px = bmp_load(SM_ICON_USER_DEFAULT, &w, &h);
        if (!px) return -1;
        g_sm.user_avatar_mtime = 0;
    } else {
        g_sm.user_avatar_mtime = expect_mtime;
    }

    if (w == SM_USER_AVATAR_SIZE && h == SM_USER_AVATAR_SIZE) {
        g_sm.user_avatar = px;
        g_sm.user_avatar_size = SM_USER_AVATAR_SIZE;
    } else {
        uint32_t* sc = sm_scale_pixels(px, w, h, SM_USER_AVATAR_SIZE, SM_USER_AVATAR_SIZE);
        kfree(px);
        if (sc) {
            g_sm.user_avatar = sc;
            g_sm.user_avatar_size = SM_USER_AVATAR_SIZE;
        } else {
            return -1;
        }
    }
    g_sm.user_avatar_loaded = 1;
    return 0;
}

static int sm_resolve_username_by_uid(uint32_t uid, char* out, int out_size) {
    if (uid == 0) return -1;
    int count = 0;
    char** users = auth_get_all_users(&count);
    if (!users) return -1;
    int found = 0;
    for (int i = 0; i < count; i++) {
        auth_user_t* u = auth_get_user(users[i]);
        if (u) {
            if (u->uid == uid) {
                int pos = 0;
                while (u->username[pos] && pos < out_size - 1) {
                    out[pos] = u->username[pos];
                    pos++;
                }
                out[pos] = '\0';
                found = 1;
            }
            auth_free_user(u);
        }
        kfree(users[i]);
        if (found) break;
    }
    kfree(users);
    return found ? 0 : -1;
}

static void sm_refresh_user_info(void) {
    const char* current = task_get_username();
    uint32_t uid = task_get_uid();

    char resolved[SM_NAME_MAX];
    resolved[0] = '\0';

    if (uid != 0) {
        if (sm_resolve_username_by_uid(uid, resolved, sizeof(resolved)) != 0) {
            resolved[0] = '\0';
        }
    }

    if (!resolved[0]) {
        if (!current) current = "";
        int pos = 0;
        while (current[pos] && pos < SM_NAME_MAX - 1) {
            resolved[pos] = current[pos];
            pos++;
        }
        resolved[pos] = '\0';
    }

    int name_changed = (strcmp(g_sm.user_name, resolved) != 0);
    if (name_changed) {
        int pos = 0;
        while (resolved[pos] && pos < SM_NAME_MAX - 1) {
            g_sm.user_name[pos] = resolved[pos];
            pos++;
        }
        g_sm.user_name[pos] = '\0';
    }

    char avatar_path[SM_PATH_MAX];
    sm_build_avatar_path(resolved, avatar_path, sizeof(avatar_path));

    struct vfs_inode* inode = NULL;
    uint32_t file_mtime = 0;
    int file_exists = 0;
    if (vfs_stat(avatar_path, &inode) == 0 && inode) {
        file_exists = 1;
        file_mtime = inode->i_mtime;
    }

    int avatar_changed = 0;
    if (!g_sm.user_avatar_loaded) avatar_changed = 1;
    else if (name_changed) avatar_changed = 1;
    else if (file_exists) {
        if (g_sm.user_avatar_mtime != file_mtime) avatar_changed = 1;
    } else {
        if (g_sm.user_avatar_mtime != 0) avatar_changed = 1;
    }

    if (avatar_changed) sm_load_user_avatar_internal(resolved, file_mtime);
}

static int sm_has_poz_extension(const char* name) {
    int len = 0;
    while (name[len]) len++;
    if (len < 4) return 0;
    if (name[len - 4] != '.') return 0;
    char a = name[len - 3], b = name[len - 2], c = name[len - 1];
    if (a >= 'A' && a <= 'Z') a = a - 'A' + 'a';
    if (b >= 'A' && b <= 'Z') b = b - 'A' + 'a';
    if (c >= 'A' && c <= 'Z') c = c - 'A' + 'a';
    return (a == 'p' && b == 'o' && c == 'z') ? 1 : 0;
}

static void sm_strip_poz_ext(char* name) {
    int len = 0;
    while (name[len]) len++;
    if (len >= 4 && name[len - 4] == '.') name[len - 4] = '\0';
}

static int sm_compare_items(const void* a, const void* b) {
    const sm_item_t* ia = (const sm_item_t*)a;
    const sm_item_t* ib = (const sm_item_t*)b;
    if (ia->is_dir != ib->is_dir) return (ib->is_dir) - (ia->is_dir);
    const char* pa = ia->name;
    const char* pb = ib->name;
    while (*pa && *pb && *pa == *pb) { pa++; pb++; }
    return (int)(unsigned char)*pa - (int)(unsigned char)*pb;
}

static void sm_sort_level(sm_level_t* lvl) {
    int n = lvl->item_count;
    for (int i = 0; i < n - 1; i++) {
        for (int j = 0; j < n - i - 1; j++) {
            if (sm_compare_items(&lvl->items[j], &lvl->items[j + 1]) > 0) {
                sm_item_t t = lvl->items[j];
                lvl->items[j] = lvl->items[j + 1];
                lvl->items[j + 1] = t;
            }
        }
    }
}

static void sm_build_path(char* out, int out_size, const char* dir, const char* name) {
    int pos = 0;
    while (dir[pos] && pos < out_size - 1) { out[pos] = dir[pos]; pos++; }
    if (pos > 0 && out[pos - 1] != '/' && pos < out_size - 1) out[pos++] = '/';
    int i = 0;
    while (name[i] && pos < out_size - 1) out[pos++] = name[i++];
    out[pos] = '\0';
}

static int sm_scan_dir_into(const char* dir_path, sm_level_t* lvl) {
    int old_hover = lvl->hover_index;
    int old_pressed = lvl->pressed_index;
    int old_scroll = lvl->scroll_offset;

    lvl->item_count = 0;
    if (!dir_path || !dir_path[0]) return -1;

    struct vfs_file* dir = NULL;
    if (vfs_open(dir_path, FS_O_RDONLY | FS_O_DIRECTORY, &dir) != 0 || !dir) return -1;

    struct vfs_dirent de;
    uint32_t br;
    while (vfs_readdir(dir, &de, &br) == 0 && br > 0) {
        if (lvl->item_count >= SM_MAX_ITEMS) break;
        if (strcmp(de.d_name, ".") == 0 || strcmp(de.d_name, "..") == 0) continue;

        int is_dir = (de.d_type == FS_DIRECTORY || de.d_type == 2);

        char full[SM_PATH_MAX];
        sm_build_path(full, sizeof(full), dir_path, de.d_name);

        if (is_dir) {
            sm_item_t* it = &lvl->items[lvl->item_count];
            int n = 0;
            while (de.d_name[n] && n < SM_NAME_MAX - 1) { it->name[n] = de.d_name[n]; n++; }
            it->name[n] = '\0';
            int p = 0;
            while (full[p] && p < SM_PATH_MAX - 1) { it->full_path[p] = full[p]; p++; }
            it->full_path[p] = '\0';
            it->is_dir = 1;
            lvl->item_count++;
        } else {
            if (!sm_has_poz_extension(de.d_name)) continue;
            sm_item_t* it = &lvl->items[lvl->item_count];
            int n = 0;
            while (de.d_name[n] && n < SM_NAME_MAX - 1) { it->name[n] = de.d_name[n]; n++; }
            it->name[n] = '\0';
            sm_strip_poz_ext(it->name);
            int p = 0;
            while (full[p] && p < SM_PATH_MAX - 1) { it->full_path[p] = full[p]; p++; }
            it->full_path[p] = '\0';
            it->is_dir = 0;
            lvl->item_count++;
        }
    }
    vfs_close(dir);

    sm_sort_level(lvl);

    lvl->hover_index = old_hover;
    lvl->pressed_index = old_pressed;
    lvl->scroll_offset = old_scroll;

    if (lvl->hover_index >= lvl->item_count) lvl->hover_index = -1;
    if (lvl->pressed_index >= lvl->item_count) lvl->pressed_index = -1;

    return lvl->item_count;
}

void start_menu_init_for_user(const char* username) {
    if (g_sm.root_watch_id) {
        fs_watch_remove(g_sm.root_watch_id);
        g_sm.root_watch_id = 0;
    }
    g_sm.user_root[0] = '\0';
    g_sm.rescan_needed = 0;
    g_sm.user_name[0] = '\0';
    sm_free_user_avatar();
    if (!username || !username[0]) return;

    int pos = 0;
    const char* pfx = "/users/";
    while (*pfx && pos < SM_PATH_MAX - 32) g_sm.user_root[pos++] = *pfx++;
    const char* u = username;
    while (*u && pos < SM_PATH_MAX - 16) g_sm.user_root[pos++] = *u++;
    const char* sfx = "/StartMenu";
    while (*sfx && pos < SM_PATH_MAX - 1) g_sm.user_root[pos++] = *sfx++;
    g_sm.user_root[pos] = '\0';

    pos = 0;
    while (username[pos] && pos < SM_NAME_MAX - 1) { g_sm.user_name[pos] = username[pos]; pos++; }
    g_sm.user_name[pos] = '\0';

    sm_load_user_avatar_internal(username, 0);

    uint32_t wid = 0;
    if (fs_watch_add_kernel(g_sm.user_root, sm_on_dir_change, NULL, &wid) == 0) {
        g_sm.root_watch_id = wid;
    }
}

static int sm_avail_h(void) {
    int h = (int)vesa_get_height() - TASKBAR_HEIGHT - 4;
    if (h < SM_ITEM_H) h = SM_ITEM_H;
    return h;
}

static void sm_compute_layout(sm_level_t* lvl) {
    int header_h = lvl->has_power ? SM_HEADER_H : 0;
    int extra = lvl->has_power ? (SM_PWR_BAND_H + 4) : 4;
    int total = lvl->item_count;
    int avail = sm_avail_h() - header_h - extra;
    int no_arrow_vis = avail / SM_ITEM_H;
    if (no_arrow_vis < 1) no_arrow_vis = 1;

    int vis;
    int arrows;
    if (total <= no_arrow_vis) {
        vis = total;
        arrows = 0;
    } else {
        int with_arrows_vis = (avail - 2 * SM_ITEM_H) / SM_ITEM_H;
        if (with_arrows_vis < 1) with_arrows_vis = 1;
        if (with_arrows_vis > total) with_arrows_vis = total;
        vis = with_arrows_vis;
        arrows = 1;
    }
    if (vis < 1 && total > 0) vis = 1;
    if (vis < 0) vis = 0;

    lvl->visible_items = vis;
    lvl->has_scroll_arrows = arrows;
    lvl->h = header_h + vis * SM_ITEM_H + extra + (arrows ? 2 * SM_ITEM_H : 0);
    if (lvl->h < header_h + SM_ITEM_H + extra) lvl->h = header_h + SM_ITEM_H + extra;

    int max_off = total - vis;
    if (max_off < 0) max_off = 0;
    if (lvl->scroll_offset > max_off) lvl->scroll_offset = max_off;
    if (lvl->scroll_offset < 0) lvl->scroll_offset = 0;
}

static void sm_place_root(void) {
    sm_level_t* root = &g_sm.levels[0];
    int screen_h = (int)vesa_get_height();
    int screen_w = (int)vesa_get_width();
    root->w = SM_WINDOW_W;
    sm_compute_layout(root);
    int max_h = (int)vesa_get_height() - TASKBAR_HEIGHT - 4;
    if (root->h > max_h) root->h = max_h;
    root->x = 2;
    root->y = screen_h - TASKBAR_HEIGHT - root->h - 2;
    if (root->y < 2) root->y = 2;
    if (root->y + root->h > screen_h - TASKBAR_HEIGHT - 2) {
        root->y = screen_h - TASKBAR_HEIGHT - root->h - 2;
        if (root->y < 2) {
            root->y = 2;
            root->h = screen_h - TASKBAR_HEIGHT - 4;
        }
    }
    if (root->x + root->w > screen_w - 2) root->x = screen_w - root->w - 2;
    if (root->x < 2) root->x = 2;
}

static int sm_level_header_h(const sm_level_t* lvl) {
    return lvl->has_power ? SM_HEADER_H : 0;
}

static int sm_level_item_at(const sm_level_t* lvl, int mx, int my) {
    int header_h = sm_level_header_h(lvl);
    int list_top = lvl->y + header_h + (lvl->has_scroll_arrows ? SM_ITEM_H : 0);
    int list_bottom;
    if (lvl->has_power) {
        list_bottom = lvl->y + lvl->h - SM_PWR_BAND_H - 4 - (lvl->has_scroll_arrows ? SM_ITEM_H : 0);
    } else {
        list_bottom = lvl->y + lvl->h - (lvl->has_scroll_arrows ? SM_ITEM_H : 0);
    }
    if (my < list_top || my >= list_bottom) return -1;
    if (mx < lvl->x + SM_PADDING || mx >= lvl->x + lvl->w - SM_PADDING) return -1;
    int idx = (my - list_top) / SM_ITEM_H + lvl->scroll_offset;
    if (idx < 0 || idx >= lvl->item_count) return -1;
    return idx;
}

static int sm_level_inside(const sm_level_t* lvl, int mx, int my) {
    return (mx >= lvl->x && mx < lvl->x + lvl->w &&
            my >= lvl->y && my < lvl->y + lvl->h) ? 1 : 0;
}

static int sm_level_scroll_up_hit(const sm_level_t* lvl, int mx, int my) {
    if (!lvl->has_scroll_arrows) return 0;
    int header_h = sm_level_header_h(lvl);
    int wy = lvl->y + header_h;
    return (mx >= lvl->x + SM_PADDING && mx < lvl->x + lvl->w - SM_PADDING &&
            my >= wy && my < wy + SM_ITEM_H) ? 1 : 0;
}

static int sm_level_scroll_down_hit(const sm_level_t* lvl, int mx, int my) {
    if (!lvl->has_scroll_arrows) return 0;
    int wy;
    if (lvl->has_power) {
        wy = lvl->y + lvl->h - SM_PWR_BAND_H - 4 - SM_ITEM_H;
    } else {
        wy = lvl->y + lvl->h - SM_ITEM_H;
    }
    return (mx >= lvl->x + SM_PADDING && mx < lvl->x + lvl->w - SM_PADDING &&
            my >= wy && my < wy + SM_ITEM_H) ? 1 : 0;
}

static void sm_power_btn_rect(int* out_px, int* out_py) {
    sm_level_t* root = &g_sm.levels[0];
    *out_px = root->x + root->w - SM_PWR_MARGIN - SM_PWR_BTN_SIZE;
    *out_py = root->y + root->h - SM_PWR_MARGIN - SM_PWR_BTN_SIZE;
}

static void sm_restart_btn_rect(int* out_px, int* out_py) {
    sm_level_t* root = &g_sm.levels[0];
    *out_px = root->x + root->w - SM_PWR_MARGIN - SM_PWR_BTN_SIZE - SM_PWR_GAP - SM_PWR_BTN_SIZE;
    *out_py = root->y + root->h - SM_PWR_MARGIN - SM_PWR_BTN_SIZE;
}

static void sm_logout_btn_rect(int* out_px, int* out_py) {
    sm_level_t* root = &g_sm.levels[0];
    *out_px = root->x + root->w - SM_PWR_MARGIN - SM_PWR_BTN_SIZE - SM_PWR_GAP - SM_PWR_BTN_SIZE
              - SM_PWR_GAP - SM_PWR_BTN_SIZE;
    *out_py = root->y + root->h - SM_PWR_MARGIN - SM_PWR_BTN_SIZE;
}

static int sm_power_hit(int mx, int my) {
    if (g_sm.level_count < 1) return 0;
    int px, py;
    sm_power_btn_rect(&px, &py);
    return (mx >= px && mx < px + SM_PWR_BTN_SIZE && my >= py && my < py + SM_PWR_BTN_SIZE) ? 1 : 0;
}

static int sm_restart_hit(int mx, int my) {
    if (g_sm.level_count < 1) return 0;
    int px, py;
    sm_restart_btn_rect(&px, &py);
    return (mx >= px && mx < px + SM_PWR_BTN_SIZE && my >= py && my < py + SM_PWR_BTN_SIZE) ? 1 : 0;
}

static int sm_logout_hit(int mx, int my) {
    if (g_sm.level_count < 1) return 0;
    int px, py;
    sm_logout_btn_rect(&px, &py);
    return (mx >= px && mx < px + SM_PWR_BTN_SIZE && my >= py && my < py + SM_PWR_BTN_SIZE) ? 1 : 0;
}

static void sm_unwatch_level(sm_level_t* lvl) {
    if (lvl->watch_id) {
        fs_watch_remove(lvl->watch_id);
        lvl->watch_id = 0;
    }
}

static void sm_watch_level(sm_level_t* lvl, const char* path) {
    sm_unwatch_level(lvl);
    if (!path || !path[0]) return;
    uint32_t wid = 0;
    if (fs_watch_add_kernel(path, sm_on_dir_change, NULL, &wid) == 0) {
        lvl->watch_id = wid;
    }
}

static void sm_close_levels_from(int from_index) {
    for (int i = from_index; i < g_sm.level_count; i++) {
        sm_unwatch_level(&g_sm.levels[i]);
        if (g_sm.levels[i].window && IS_VALID_WINDOW_PTR(g_sm.levels[i].window)) {
            wm_destroy_window(g_sm.levels[i].window);
        }
        g_sm.levels[i].window = NULL;
        g_sm.levels[i].item_count = 0;
        g_sm.levels[i].hover_index = -1;
        g_sm.levels[i].pressed_index = -1;
        g_sm.levels[i].scroll_offset = 0;
        g_sm.levels[i].has_scroll_arrows = 0;
        g_sm.levels[i].visible_items = 0;
    }
    if (from_index < g_sm.level_count) g_sm.level_count = from_index;
    if (g_sm.level_count < 0) g_sm.level_count = 0;
}

static int sm_open_level(int level_index, const char* dir_path) {
    if (level_index <= 0 || level_index >= SM_MAX_LEVELS) return -1;
    if (level_index > g_sm.level_count) return -1;

    sm_close_levels_from(level_index);

    sm_level_t* lvl = &g_sm.levels[level_index];
    lvl->has_power = 0;
    lvl->watch_id = 0;
    lvl->hover_index = -1;
    lvl->pressed_index = -1;
    lvl->scroll_offset = 0;

    int rc = sm_scan_dir_into(dir_path, lvl);
    if (rc <= 0) { lvl->item_count = 0; return -1; }

    if (g_sm.level_count <= level_index) g_sm.level_count = level_index + 1;

    sm_level_t* parent = &g_sm.levels[level_index - 1];
    if (!parent->window) return -1;

    int screen_w = (int)vesa_get_width();
    int screen_h = (int)vesa_get_height();
    int max_y = screen_h - TASKBAR_HEIGHT - 2;

    lvl->w = SM_WINDOW_W;
    sm_compute_layout(lvl);
    if (lvl->h > max_y - 2) lvl->h = max_y - 2;

    int anchor = parent->hover_index;
    if (anchor < 0) anchor = 0;

    int parent_header_h = sm_level_header_h(parent);
    int parent_list_top = parent->y + parent_header_h + (parent->has_scroll_arrows ? SM_ITEM_H : 0);
    int anchor_y = parent_list_top + (anchor - parent->scroll_offset) * SM_ITEM_H;

    int x = parent->x + parent->w - 2;
    int y = anchor_y;

    if (x + lvl->w > screen_w - 2) x = parent->x - lvl->w + 2;
    if (x < 2) x = 2;
    if (y + lvl->h > max_y) y = max_y - lvl->h;
    if (y < 2) y = 2;

    lvl->x = x;
    lvl->y = y;

    lvl->window = wm_create_window("",
                                   (uint32_t)lvl->x, (uint32_t)lvl->y,
                                   (uint32_t)lvl->w, (uint32_t)lvl->h,
                                   WINDOW_NO_TASKBAR | WINDOW_NO_FOCUS);
    if (!lvl->window) { lvl->item_count = 0; return -1; }

    lvl->window->x = lvl->x;
    lvl->window->y = lvl->y;
    lvl->window->closable = 0;
    lvl->window->minimizable = 0;
    lvl->window->maximizable = 0;
    lvl->window->movable = 0;
    lvl->window->resizable = 0;
    lvl->window->in_taskbar = 0;
    lvl->window->title_height = 0;
    lvl->window->has_titlebar = 0;
    lvl->window->visible = 1;
    lvl->window->focused = 0;
    lvl->window->needs_redraw = 1;

    sm_watch_level(lvl, dir_path);

    return 0;
}

static void sm_rescan_visible(void) {
    if (!g_sm.visible) return;
    int root_ok = 0;
    struct vfs_inode* tmp = NULL;
    if (g_sm.user_root[0] && vfs_stat(g_sm.user_root, &tmp) == 0) root_ok = 1;
    if (!root_ok) {
        start_menu_close();
        return;
    }

    char saved_user_root[SM_PATH_MAX];
    int p = 0;
    while (g_sm.user_root[p] && p < SM_PATH_MAX - 1) { saved_user_root[p] = g_sm.user_root[p]; p++; }
    saved_user_root[p] = '\0';

    start_menu_close();

    p = 0;
    while (saved_user_root[p] && p < SM_PATH_MAX - 1) { g_sm.user_root[p] = saved_user_root[p]; p++; }
    g_sm.user_root[p] = '\0';

    start_menu_create();
}

void start_menu_create(void) {
    if (g_sm.visible) {
        start_menu_close();
        return;
    }

    sm_load_icons();
    sm_refresh_user_info();

    g_sm.level_count = 0;
    g_sm.power_hover = 0;
    g_sm.power_pressed = 0;
    g_sm.restart_hover = 0;
    g_sm.restart_pressed = 0;
    g_sm.logout_hover = 0;
    g_sm.logout_pressed = 0;
    g_sm.scroll_up_hover = 0;
    g_sm.scroll_down_hover = 0;
    g_sm.scroll_up_level = -1;
    g_sm.scroll_down_level = -1;
    g_sm.rescan_needed = 0;

    sm_level_t* root = &g_sm.levels[0];
    root->has_power = 1;
    root->watch_id = 0;
    root->hover_index = -1;
    root->pressed_index = -1;
    root->scroll_offset = 0;
    root->has_scroll_arrows = 0;
    root->visible_items = 0;
    root->window = NULL;

    if (g_sm.user_root[0]) sm_scan_dir_into(g_sm.user_root, root);
    else                   root->item_count = 0;

    if (g_sm.user_root[0] && g_sm.root_watch_id == 0) {
        uint32_t wid = 0;
        if (fs_watch_add_kernel(g_sm.user_root, sm_on_dir_change, NULL, &wid) == 0) {
            g_sm.root_watch_id = wid;
        }
    }

    sm_place_root();

    root->window = wm_create_window("",
                                    (uint32_t)root->x, (uint32_t)root->y,
                                    (uint32_t)root->w, (uint32_t)root->h,
                                    WINDOW_NO_TASKBAR);
    if (!root->window) { root->item_count = 0; return; }

    root->window->x = root->x;
    root->window->y = root->y;
    root->window->closable = 0;
    root->window->minimizable = 0;
    root->window->maximizable = 0;
    root->window->movable = 0;
    root->window->resizable = 0;
    root->window->in_taskbar = 0;
    root->window->title_height = 0;
    root->window->has_titlebar = 0;
    root->window->visible = 1;
    root->window->focused = 1;
    root->window->needs_redraw = 1;

    g_sm.level_count = 1;
    g_sm.visible = 1;
}

void start_menu_close(void) {
    sm_close_levels_from(0);
    g_sm.visible = 0;
    g_sm.level_count = 0;
    g_sm.power_hover = 0;
    g_sm.power_pressed = 0;
    g_sm.restart_hover = 0;
    g_sm.restart_pressed = 0;
    g_sm.logout_hover = 0;
    g_sm.logout_pressed = 0;
    g_sm.scroll_up_hover = 0;
    g_sm.scroll_down_hover = 0;
    g_sm.scroll_up_level = -1;
    g_sm.scroll_down_level = -1;
    g_sm.rescan_needed = 0;
}

void start_menu_toggle(void) {
    if (g_sm.visible) start_menu_close();
    else              start_menu_create();
}

uint8_t start_menu_is_visible(void) {
    return g_sm.visible && (g_sm.level_count > 0) &&
           g_sm.levels[0].window != NULL &&
           IS_VALID_WINDOW_PTR(g_sm.levels[0].window);
}

Window* start_menu_get_window(void) {
    return (g_sm.level_count > 0) ? g_sm.levels[0].window : NULL;
}

int start_menu_owns_window(Window* window) {
    if (!window) return 0;
    for (int i = 0; i < g_sm.level_count; i++) {
        if (g_sm.levels[i].window == window) return 1;
    }
    return 0;
}

static void sm_draw_str(int x, int y, int max_w, const char* s, uint32_t fg, uint32_t bg) {
    (void)bg;
    if (!s) return;
    pfont_t* pf = (pfont_t*)font_active_for_size(SM_FONT_PX);
    if (!pf) {
        vesa_draw_text((uint32_t)x, (uint32_t)y, s, fg, bg);
        return;
    }

    int text_w = font_measure_text(pf, s);
    if (text_w <= max_w) {
        font_draw_active((uint32_t)x, (uint32_t)y, s, SM_FONT_PX, fg);
        return;
    }

    int ellipsis_w = font_measure_text(pf, "...");
    if (ellipsis_w >= max_w) {
        font_draw_active((uint32_t)x, (uint32_t)y, "...", SM_FONT_PX, fg);
        return;
    }

    int budget = max_w - ellipsis_w;
    char tmp[SM_NAME_MAX + 4];
    int n = 0;
    int used = 0;
    while (s[n] && used < budget && n < (int)sizeof(tmp) - 4) {
        char c = s[n];
        char cb[2] = { c, '\0' };
        int cw = font_measure_text(pf, cb);
        if (used + cw > budget) break;
        tmp[n] = c;
        used += cw;
        n++;
    }
    tmp[n++] = '.';
    tmp[n++] = '.';
    tmp[n++] = '.';
    tmp[n] = '\0';
    font_draw_active((uint32_t)x, (uint32_t)y, tmp, SM_FONT_PX, fg);
}

static void sm_draw_arrow_right(int x, int y, uint32_t color) {
    for (int i = 0; i < 4; i++) {
        vesa_draw_rect((uint32_t)(x + i), (uint32_t)(y + i), 1, (uint32_t)(7 - i * 2), color);
    }
}

static void sm_draw_arrow_up(int cx, int cy, uint32_t color) {
    for (int i = 0; i < 4; i++) {
        vesa_draw_rect((uint32_t)(cx - i), (uint32_t)(cy + i), (uint32_t)(2 * i + 1), 1, color);
    }
}

static void sm_draw_arrow_down(int cx, int cy, uint32_t color) {
    for (int i = 0; i < 4; i++) {
        vesa_draw_rect((uint32_t)(cx - i), (uint32_t)(cy - i), (uint32_t)(2 * i + 1), 1, color);
    }
}

static void sm_render_scroll_bar(sm_level_t* lvl, int is_up) {
    int wx = lvl->x;
    int ww = lvl->w;
    int header_h = sm_level_header_h(lvl);
    int wy;
    if (is_up) {
        wy = lvl->y + header_h;
    } else if (lvl->has_power) {
        wy = lvl->y + lvl->h - SM_PWR_BAND_H - 4 - SM_ITEM_H;
    } else {
        wy = lvl->y + lvl->h - SM_ITEM_H;
    }
    int rx = wx + SM_PADDING;
    int rw = ww - 2 * SM_PADDING;

    uint32_t bg;
    uint32_t fg;
    if (is_up) {
        if (g_sm.scroll_up_level >= 0 && g_sm.scroll_up_level < g_sm.level_count &&
            &g_sm.levels[g_sm.scroll_up_level] == lvl) {
            bg = SM_COL_SCROLL_PRS;
            fg = 0xFFFFFF;
        } else if (g_sm.scroll_up_hover) {
            bg = SM_COL_SCROLL_HOV;
            fg = 0x000000;
        } else {
            bg = SM_COL_SCROLL_BG;
            fg = 0x000000;
        }
    } else {
        if (g_sm.scroll_down_level >= 0 && g_sm.scroll_down_level < g_sm.level_count &&
            &g_sm.levels[g_sm.scroll_down_level] == lvl) {
            bg = SM_COL_SCROLL_PRS;
            fg = 0xFFFFFF;
        } else if (g_sm.scroll_down_hover) {
            bg = SM_COL_SCROLL_HOV;
            fg = 0x000000;
        } else {
            bg = SM_COL_SCROLL_BG;
            fg = 0x000000;
        }
    }

    vesa_draw_rect((uint32_t)rx, (uint32_t)wy, (uint32_t)rw, (uint32_t)SM_ITEM_H, bg);

    int cx = rx + rw / 2;
    int cy = wy + SM_ITEM_H / 2;
    if (is_up) sm_draw_arrow_up(cx, cy, fg);
    else       sm_draw_arrow_down(cx, cy, fg);
}

static void sm_render_user_header(sm_level_t* lvl) {
    int wx = lvl->x;
    int wy = lvl->y;
    int ww = lvl->w;

    vesa_draw_rect((uint32_t)wx, (uint32_t)wy, (uint32_t)ww, SM_HEADER_H, SM_COL_BG);

    int av_x = wx + SM_USER_AVATAR_PAD;
    int av_y = wy + SM_USER_AVATAR_PAD;

    if (g_sm.user_avatar && g_sm.user_avatar_size > 0) {
        vesa_draw_rect((uint32_t)av_x, (uint32_t)av_y,
                       SM_USER_AVATAR_SIZE, SM_USER_AVATAR_SIZE, SM_COL_USER_AV_BG);
        vesa_blit_alpha((uint32_t)av_x, (uint32_t)av_y,
                        g_sm.user_avatar, g_sm.user_avatar_size, g_sm.user_avatar_size);
    } else {
        vesa_draw_rect((uint32_t)av_x, (uint32_t)av_y,
                       SM_USER_AVATAR_SIZE, SM_USER_AVATAR_SIZE, SM_COL_USER_AV_BG);
    }

    vesa_draw_rect((uint32_t)av_x, (uint32_t)av_y, SM_USER_AVATAR_SIZE, 1, SM_COL_BORDER);
    vesa_draw_rect((uint32_t)av_x, (uint32_t)(av_y + SM_USER_AVATAR_SIZE - 1), SM_USER_AVATAR_SIZE, 1, SM_COL_BORDER);
    vesa_draw_rect((uint32_t)av_x, (uint32_t)av_y, 1, SM_USER_AVATAR_SIZE, SM_COL_BORDER);
    vesa_draw_rect((uint32_t)(av_x + SM_USER_AVATAR_SIZE - 1), (uint32_t)av_y, 1, SM_USER_AVATAR_SIZE, SM_COL_BORDER);

    const char* name = g_sm.user_name[0] ? g_sm.user_name : "User";
    int text_x = av_x + SM_USER_AVATAR_SIZE + 6;
    int text_max_w = (wx + ww - SM_PADDING) - text_x;
    int ty = wy + (SM_HEADER_H - SM_FONT_LINE_H) / 2;
    sm_draw_str(text_x, ty, text_max_w, name, SM_COL_USER_TXT, SM_COL_BG);

    vesa_draw_rect((uint32_t)wx, (uint32_t)(wy + SM_HEADER_H - 1), (uint32_t)ww, 1, SM_COL_SEP);
}

static void sm_render_pwr_btn(int px, int py, int hover, int pressed, uint32_t* icon, int icon_ok) {
    uint32_t bg;
    if (pressed)      bg = SM_COL_POWER_PRESS;
    else if (hover)   bg = SM_COL_POWER_HOVER;
    else              bg = SM_COL_POWER_BG;
    vesa_draw_rect((uint32_t)px, (uint32_t)py, SM_PWR_BTN_SIZE, SM_PWR_BTN_SIZE, bg);
    vesa_draw_rect((uint32_t)px, (uint32_t)py, SM_PWR_BTN_SIZE, 1, SM_COL_BORDER);
    vesa_draw_rect((uint32_t)px, (uint32_t)(py + SM_PWR_BTN_SIZE - 1), SM_PWR_BTN_SIZE, 1, SM_COL_BORDER);
    vesa_draw_rect((uint32_t)px, (uint32_t)py, 1, SM_PWR_BTN_SIZE, SM_COL_BORDER);
    vesa_draw_rect((uint32_t)(px + SM_PWR_BTN_SIZE - 1), (uint32_t)py, 1, SM_PWR_BTN_SIZE, SM_COL_BORDER);
    if (icon && icon_ok) {
        int ix = px + (SM_PWR_BTN_SIZE - SM_PWR_ICON_SIZE) / 2;
        int iy = py + (SM_PWR_BTN_SIZE - SM_PWR_ICON_SIZE) / 2;
        vesa_blit_alpha((uint32_t)ix, (uint32_t)iy, icon, SM_PWR_ICON_SIZE, SM_PWR_ICON_SIZE);
    }
}

static void sm_render_level(int level_index) {
    if (level_index < 0 || level_index >= g_sm.level_count) return;
    sm_level_t* lvl = &g_sm.levels[level_index];

    int wx = lvl->x;
    int wy = lvl->y;
    int ww = lvl->w;
    int wh = lvl->h;

    vesa_draw_rect((uint32_t)wx, (uint32_t)wy, (uint32_t)ww, (uint32_t)wh, SM_COL_BG);
    vesa_draw_rect((uint32_t)wx, (uint32_t)wy, (uint32_t)ww, 1, SM_COL_BORDER);
    vesa_draw_rect((uint32_t)wx, (uint32_t)(wy + wh - 1), (uint32_t)ww, 1, SM_COL_BORDER);
    vesa_draw_rect((uint32_t)wx, (uint32_t)wy, 1, (uint32_t)wh, SM_COL_BORDER);
    vesa_draw_rect((uint32_t)(wx + ww - 1), (uint32_t)wy, 1, (uint32_t)wh, SM_COL_BORDER);

    if (lvl->has_power) sm_render_user_header(lvl);

    int header_h = sm_level_header_h(lvl);
    int list_top = wy + header_h + (lvl->has_scroll_arrows ? SM_ITEM_H : 0);
    int list_bottom;
    if (lvl->has_power) {
        list_bottom = wy + wh - SM_PWR_BAND_H - 4 - (lvl->has_scroll_arrows ? SM_ITEM_H : 0);
    } else {
        list_bottom = wy + wh - (lvl->has_scroll_arrows ? SM_ITEM_H : 0);
    }
    int list_h = list_bottom - list_top;
    if (list_h < 0) list_h = 0;

    int max_visible = list_h / SM_ITEM_H;
    if (max_visible < 1) max_visible = 1;

    for (int i = 0; i < max_visible; i++) {
        int idx = lvl->scroll_offset + i;
        if (idx >= lvl->item_count) break;

        sm_item_t* it = &lvl->items[idx];
        int ry = list_top + i * SM_ITEM_H;
        int rx = wx + SM_PADDING;
        int rw = ww - 2 * SM_PADDING;

        uint32_t bg, fg, arrow_fg;
        if (idx == lvl->pressed_index) {
            bg = SM_COL_ITEM_PRESS;
            fg = SM_COL_ITEM_HOVTXT;
            arrow_fg = SM_COL_ARROW_HOV;
        } else if (idx == lvl->hover_index) {
            bg = SM_COL_ITEM_HOVER;
            fg = SM_COL_ITEM_HOVTXT;
            arrow_fg = SM_COL_ARROW_HOV;
        } else {
            bg = SM_COL_BG;
            fg = SM_COL_ITEM_TXT;
            arrow_fg = SM_COL_ARROW;
        }

        vesa_draw_rect((uint32_t)rx, (uint32_t)ry,
                       (uint32_t)rw, (uint32_t)SM_ITEM_H, bg);

        int icon_x = rx + SM_ICON_PAD;
        int icon_y = ry + (SM_ITEM_H - SM_ICON_SIZE) / 2;
        uint32_t* icon = it->is_dir ? g_sm.icon_folder : g_sm.icon_poz;
        int icon_ok = it->is_dir
                      ? (sm_folder_icon_size_actual == SM_ICON_SIZE)
                      : (sm_poz_icon_size_actual == SM_ICON_SIZE);
        if (icon && icon_ok) {
            vesa_blit_alpha((uint32_t)icon_x, (uint32_t)icon_y, icon, SM_ICON_SIZE, SM_ICON_SIZE);
        }

        int text_x = icon_x + SM_ICON_SIZE + 6;
        int text_max_w = rw - (SM_ICON_SIZE + 6 + SM_ICON_PAD) - (it->is_dir ? SM_ARROW_W + 4 : 0);
        int text_y = ry + (SM_ITEM_H - SM_FONT_LINE_H) / 2;
        sm_draw_str(text_x, text_y, text_max_w, it->name, fg, bg);

        if (it->is_dir) {
            int ax = rx + rw - SM_ARROW_W - 2;
            int ay = ry + (SM_ITEM_H - 8) / 2;
            sm_draw_arrow_right(ax, ay, arrow_fg);
        }
    }

    if (lvl->item_count == 0) {
        int ty = list_top + (SM_ITEM_H - SM_FONT_LINE_H) / 2;
        gui_draw_text((uint32_t)(wx + 8), (uint32_t)ty,
                      "start_menu.empty", SM_FONT_PX, SM_COL_EMPTY_TXT);
    }

    if (lvl->has_scroll_arrows) {
        sm_render_scroll_bar(lvl, 1);
        sm_render_scroll_bar(lvl, 0);
    }

    if (lvl->has_power) {
        vesa_draw_rect((uint32_t)wx, (uint32_t)(wy + wh - SM_PWR_BAND_H - 3),
                       (uint32_t)ww, 1, SM_COL_SEP);

        int ppx, ppy;
        sm_power_btn_rect(&ppx, &ppy);
        sm_render_pwr_btn(ppx, ppy, g_sm.power_hover, g_sm.power_pressed,
                          g_sm.icon_power, sm_power_icon_size_actual == SM_PWR_ICON_SIZE);

        int rpx, rpy;
        sm_restart_btn_rect(&rpx, &rpy);
        sm_render_pwr_btn(rpx, rpy, g_sm.restart_hover, g_sm.restart_pressed,
                          g_sm.icon_restart, sm_restart_icon_size_actual == SM_PWR_ICON_SIZE);

        int lpx, lpy;
        sm_logout_btn_rect(&lpx, &lpy);
        sm_render_pwr_btn(lpx, lpy, g_sm.logout_hover, g_sm.logout_pressed,
                          g_sm.icon_logout, sm_logout_icon_size_actual == SM_PWR_ICON_SIZE);
    }

    vesa_mark_dirty((uint32_t)(wx - 2), (uint32_t)(wy - 2),
                    (uint32_t)(ww + 4), (uint32_t)(wh + 4));
}

void start_menu_render(void) {
    if (!g_sm.visible) return;
    if (g_sm.rescan_needed) {
        sm_rescan_visible();
        if (!g_sm.visible) return;
    }
    for (int i = 0; i < g_sm.level_count; i++) {
        sm_render_level(i);
    }
}

int start_menu_handle_event(event_t* event) {
    if (!g_sm.visible || g_sm.level_count <= 0) return 0;
    if (!event) return 0;

    int mx = (int)event->data1;
    int my = (int)(event->data2 & 0xFFFF);
    uint32_t button = (event->data2 >> 16) & 0xFF;

    if (event->type == EVENT_MOUSE_MOVE) {
        int over_any = 0;
        for (int i = g_sm.level_count - 1; i >= 0; i--) {
            if (sm_level_inside(&g_sm.levels[i], mx, my)) { over_any = 1; break; }
        }
        if (!over_any) {
            for (int i = 0; i < g_sm.level_count; i++) g_sm.levels[i].hover_index = -1;
            g_sm.power_hover = 0;
            g_sm.restart_hover = 0;
            g_sm.logout_hover = 0;
            g_sm.scroll_up_hover = 0;
            g_sm.scroll_down_hover = 0;
            return 0;
        }

        for (int i = 0; i < g_sm.level_count; i++) {
            sm_level_t* lvl = &g_sm.levels[i];
            if (!sm_level_inside(lvl, mx, my)) {
                if (i != g_sm.level_count - 1) lvl->hover_index = -1;
                continue;
            }
            lvl->hover_index = sm_level_item_at(lvl, mx, my);
        }

        if (g_sm.level_count > 0) {
            sm_level_t* root = &g_sm.levels[0];
            g_sm.scroll_up_hover = sm_level_scroll_up_hit(root, mx, my);
            g_sm.scroll_down_hover = sm_level_scroll_down_hit(root, mx, my);
            g_sm.power_hover = sm_power_hit(mx, my);
            g_sm.restart_hover = sm_restart_hit(mx, my);
            g_sm.logout_hover = sm_logout_hit(mx, my);
        }
        return 1;
    }

    if (event->type == EVENT_MOUSE_CLICK && button == 0) {
        for (int i = g_sm.level_count - 1; i >= 0; i--) {
            sm_level_t* lvl = &g_sm.levels[i];
            if (!sm_level_inside(lvl, mx, my)) continue;

            if (sm_level_scroll_up_hit(lvl, mx, my)) { g_sm.scroll_up_level = i; return 1; }
            if (sm_level_scroll_down_hit(lvl, mx, my)) { g_sm.scroll_down_level = i; return 1; }

            if (i == 0) {
                if (sm_power_hit(mx, my)) { g_sm.power_pressed = 1; return 1; }
                if (sm_restart_hit(mx, my)) { g_sm.restart_pressed = 1; return 1; }
                if (sm_logout_hit(mx, my)) { g_sm.logout_pressed = 1; return 1; }
            }
            int idx = sm_level_item_at(lvl, mx, my);
            if (idx >= 0) lvl->pressed_index = idx;
            return 1;
        }
        start_menu_close();
        return 0;
    }

    if (event->type == EVENT_MOUSE_RELEASE && button == 0) {
        int consumed = 0;

        if (g_sm.scroll_up_level >= 0 && g_sm.scroll_up_level < g_sm.level_count) {
            sm_level_t* lvl = &g_sm.levels[g_sm.scroll_up_level];
            if (sm_level_scroll_up_hit(lvl, mx, my)) {
                if (lvl->scroll_offset > 0) lvl->scroll_offset--;
                lvl->window->needs_redraw = 1;
            }
            g_sm.scroll_up_level = -1;
            consumed = 1;
        }
        if (g_sm.scroll_down_level >= 0 && g_sm.scroll_down_level < g_sm.level_count) {
            sm_level_t* lvl = &g_sm.levels[g_sm.scroll_down_level];
            if (sm_level_scroll_down_hit(lvl, mx, my)) {
                int max_off = lvl->item_count - lvl->visible_items;
                if (max_off < 0) max_off = 0;
                if (lvl->scroll_offset < max_off) lvl->scroll_offset++;
                lvl->window->needs_redraw = 1;
            }
            g_sm.scroll_down_level = -1;
            consumed = 1;
        }

        if (g_sm.power_pressed) {
            g_sm.power_pressed = 0;
            if (sm_power_hit(mx, my)) {
                start_menu_close();
                shutdown_show_power_confirm();
            }
            consumed = 1;
        }
        if (g_sm.restart_pressed) {
            g_sm.restart_pressed = 0;
            if (sm_restart_hit(mx, my)) {
                start_menu_close();
                shutdown_show_reboot_confirm();
            }
            consumed = 1;
        }
        if (g_sm.logout_pressed) {
            g_sm.logout_pressed = 0;
            if (sm_logout_hit(mx, my)) {
                start_menu_close();
                session_request_logout();
            }
            consumed = 1;
        }

        for (int i = g_sm.level_count - 1; i >= 0; i--) {
            sm_level_t* lvl = &g_sm.levels[i];
            if (lvl->pressed_index < 0) continue;
            int idx = lvl->pressed_index;
            lvl->pressed_index = -1;
            int still_here = 0;
            if (sm_level_inside(lvl, mx, my)) {
                if (sm_level_item_at(lvl, mx, my) == idx) still_here = 1;
            }
            if (still_here && idx >= 0 && idx < lvl->item_count) {
                sm_item_t* it = &lvl->items[idx];
                if (it->is_dir) {
                    if (i + 1 < SM_MAX_LEVELS) {
                        sm_close_levels_from(i + 1);
                        sm_open_level(i + 1, it->full_path);
                    }
                } else {
                    char path[SM_PATH_MAX];
                    int p = 0;
                    while (it->full_path[p] && p < SM_PATH_MAX - 1) { path[p] = it->full_path[p]; p++; }
                    path[p] = '\0';
                    start_menu_close();
                    elf_load(path);
                }
            }
            consumed = 1;
            break;
        }

        return consumed;
    }

    if (event->type == EVENT_MOUSE_WHEEL) {
        for (int i = g_sm.level_count - 1; i >= 0; i--) {
            sm_level_t* lvl = &g_sm.levels[i];
            if (!sm_level_inside(lvl, mx, my)) continue;
            if (!lvl->has_scroll_arrows) return 1;
            int delta = (event->data2 & 0x80000000) ? 1 : -1;
            int max_off = lvl->item_count - lvl->visible_items;
            if (max_off < 0) max_off = 0;
            int new_off = lvl->scroll_offset + delta;
            if (new_off < 0) new_off = 0;
            if (new_off > max_off) new_off = max_off;
            if (new_off != lvl->scroll_offset) {
                lvl->scroll_offset = new_off;
                lvl->window->needs_redraw = 1;
            }
            return 1;
        }
        return 0;
    }

    for (int i = g_sm.level_count - 1; i >= 0; i--) {
        if (sm_level_inside(&g_sm.levels[i], mx, my)) return 1;
    }
    return 0;
}