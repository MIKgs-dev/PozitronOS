#ifndef POZITRON_H
#define POZITRON_H

#include <stdint.h>
#include <stddef.h>

#define SYS_EXIT                   1
#define SYS_SERIAL_WRITE           2
#define SYS_CREATE_WINDOW          3
#define SYS_CLOSE_WINDOW           4
#define SYS_SET_WINDOW_TITLE       5
#define SYS_MSLEEP                 6
#define SYS_CREATE_LABEL           7
#define SYS_SET_WIDGET_TEXT        8
#define SYS_CREATE_BUTTON          9
#define SYS_POLL_EVENT             10
#define SYS_POWER_CONTROL          11
#define SYS_VFS_OPEN               12
#define SYS_VFS_READ               13
#define SYS_VFS_CLOSE              14
#define SYS_VFS_WRITE              15
#define SYS_SHOW_NOTIF             16
#define SYS_ENABLE_CANVAS          17
#define SYS_DISABLE_CANVAS         18
#define SYS_DRAW_PIXEL             19
#define SYS_DRAW_RECT              20
#define SYS_FLUSH_WINDOW           21
#define SYS_CANVAS_FILL            22
#define SYS_GET_WINDOW_INFO        23
#define SYS_DRAW_BLOCK_2x2         24
#define SYS_DRAW_BLOCK_4x4         25
#define SYS_DRAW_BLOCK_8x8         26
#define SYS_DRAW_BLOCK             27
#define SYS_ENABLE_INPUT           28
#define SYS_POLL_INPUT             29
#define SYS_WAIT_INPUT             30
#define SYS_VFS_STAT               31
#define SYS_VFS_LSEEK              32
#define SYS_VFS_READDIR            33
#define SYS_VFS_MKDIR              34
#define SYS_VFS_RMDIR              35
#define SYS_VFS_UNLINK             36
#define SYS_VFS_RENAME             37
#define SYS_VFS_CHDIR              38
#define SYS_VFS_GETCWD             39
#define SYS_VFS_SYMLINK            40
#define SYS_PROC_EXEC              41
#define SYS_PROC_CREATE            42
#define SYS_PROC_GET_PID           43
#define SYS_PROC_KILL              44
#define SYS_VFS_FREE_INODE         45
#define SYS_DISK_GET_COUNT         46
#define SYS_DISK_GET_INFO          47
#define SYS_DISK_GET_PART          48
#define SYS_MOUNT                  49
#define SYS_UMOUNT                 50
#define SYS_MOUNT_LIST             51
#define SYS_GET_TICKS              52
#define SYS_GET_TIME               53
#define SYS_RANDOM                 54
#define SYS_GET_MOUSE_POS          55
#define SYS_INPUT_GET_KEY_STATE    56
#define SYS_GET_USERNAME           57
#define SYS_GET_UID                58
#define SYS_PROC_LIST              59
#define SYS_MEM_GET_STATS          60
#define SYS_VFS_GET_FS_STAT        61
#define SYS_PCI_ENUM               62
#define SYS_DEVICE_LIST            63
#define SYS_DEVICE_GET_INFO        64
#define SYS_SET_CLIPBOARD          65
#define SYS_GET_CLIPBOARD          66
#define SYS_CLIPBOARD_SIZE         67
#define SYS_CPU_INFO               68
#define SYS_GUI_BLIT               69
#define SYS_BRK                    70
#define SYS_GET_TSC_LO             71
#define SYS_GET_TSC_HI             72
#define SYS_GET_TSC_FREQ           73
#define SYS_MSLEEP_US              74
#define SYS_PROC_CREATE_ARGS       75
#define SYS_FS_WATCH_ADD           76
#define SYS_FS_WATCH_REMOVE        77
#define SYS_AUDIO_OPEN             78
#define SYS_AUDIO_WRITE            79
#define SYS_AUDIO_CLOSE            80
#define SYS_AUDIO_FREE             81
#define SYS_AUDIO_AVAIL            82
#define SYS_AUDIO_SET_VOL          83
#define SYS_AUDIO_GET_VOL          84
#define SYS_AUDIO_MIN_PERIOD       85
#define SYS_DIALOG_WAIT            86
#define SYS_DIALOG_CLOSE           87
#define SYS_WINDOW_SET_MODAL       88
#define SYS_CLIPBOARD_WATCH_ADD    89
#define SYS_CLIPBOARD_WATCH_REMOVE 90
#define SYS_FS_OPBUF_PUSH          91
#define SYS_FS_OPBUF_LAST          92
#define SYS_FS_OPBUF_COUNT         93
#define SYS_FS_OPBUF_CLEAR         94
#define SYS_GET_THEME              95
#define SYS_AUTH_SET_AVATAR        96
#define SYS_AUTH_REMOVE_AVATAR     97
#define SYS_AUTH_CREATE_USER       98
#define SYS_AUTH_DELETE_USER       99
#define SYS_AUTH_GET_USER_LIST     100
#define SYS_AUTH_SET_USER_FLAGS    101
#define SYS_AUTH_SET_USER_PASSWORD 102
#define SYS_AUTH_GET_USER_INFO     103
#define SYS_AUTH_RENAME_USER       104
#define SYS_AUTH_SET_ROLE          105
#define SYS_AUTH_SET_AUTOLOGIN     106
#define SYS_LANG_GET               107
#define SYS_LANG_SET               108
#define SYS_LANG_LIST              109
#define SYS_LANG_COUNT             110
#define SYS_FONT_GET_ACTIVE        111
#define SYS_FONT_MEASURE           112
#define SYS_FONT_RENDER_RGBA       113
#define SYS_KEYMAP_GET_ACTIVE      114
#define SYS_KEYMAP_SET_ACTIVE      115
#define SYS_KEYMAP_SAVE_ACTIVE     116
#define SYS_KEYMAP_LIST            117
#define SYS_KEYMAP_COUNT           118
#define SYS_DISK_GET_VOL           119

#define POZ_DIALOG_RESULT_MAX 256
#define POZ_DIALOG_CANCELLED 0
#define POZ_DIALOG_OK        1

#define POWER_ACTION_SHUTDOWN 1
#define POWER_ACTION_REBOOT   2

#define WINDOW_CLOSABLE    0x01
#define WINDOW_MOVABLE     0x02
#define WINDOW_RESIZABLE   0x04
#define WINDOW_HAS_TITLE   0x08
#define WINDOW_MINIMIZABLE 0x10
#define WINDOW_MAXIMIZABLE 0x20
#define WINDOW_NO_TASKBAR  0x40
#define WINDOW_TRANSPARENT 0x80

#define POZ_TEXT_ALIGN_LEFT    0x00
#define POZ_TEXT_ALIGN_CENTER  0x01
#define POZ_TEXT_ALIGN_RIGHT   0x02
#define POZ_TEXT_ALIGN_TOP     0x00
#define POZ_TEXT_ALIGN_MIDDLE  0x04
#define POZ_TEXT_ALIGN_BOTTOM  0x08

#define O_RDONLY         0x0001
#define O_WRONLY         0x0002
#define O_RDWR           0x0003
#define O_CREAT          0x0100
#define O_TRUNC          0x0200
#define O_APPEND         0x0400
#define O_DIRECTORY      0x1000

#define POZ_EPERM   (-13)
#define POZ_EACCES  (-13)

#define FS_FILE        0x01
#define FS_DIRECTORY   0x02
#define FS_CHARDEV     0x03
#define FS_BLOCKDEV    0x04
#define FS_PIPE        0x05
#define FS_SYMLINK     0x06
#define FS_MOUNTPOINT  0x07
#define FS_SOCKET      0x08

#define POZ_EVENT_BUTTON_CLICK 9
#define POZ_EVENT_FS_CHANGE    105
#define POZ_EVENT_CLIPBOARD_CHANGE 106
#define POZ_EVENT_WINDOW_CLOSE_REQUEST 200

#define FS_ACTDO_PATH "/PozitronOS/Sys32/fsactdo.poz"

#define POZ_FS_OP_COPY      0
#define POZ_FS_OP_MOVE      1
#define POZ_FS_OP_DEL       2
#define POZ_FS_OP_TRASH     3
#define POZ_FS_OP_PURGE     4
#define POZ_FS_OP_RESTORE   5

#define POZ_FS_OPBUF_MAX_BLOB 65536

#define POZ_KEY_ESC          0x01
#define POZ_KEY_1            0x02
#define POZ_KEY_2            0x03
#define POZ_KEY_3            0x04
#define POZ_KEY_4            0x05
#define POZ_KEY_5            0x06
#define POZ_KEY_6            0x07
#define POZ_KEY_7            0x08
#define POZ_KEY_8            0x09
#define POZ_KEY_9            0x0A
#define POZ_KEY_0            0x0B
#define POZ_KEY_MINUS        0x0C
#define POZ_KEY_EQUAL        0x0D
#define POZ_KEY_BACKSPACE    0x0E
#define POZ_KEY_TAB          0x0F
#define POZ_KEY_Q            0x10
#define POZ_KEY_W            0x11
#define POZ_KEY_E            0x12
#define POZ_KEY_R            0x13
#define POZ_KEY_T            0x14
#define POZ_KEY_Y            0x15
#define POZ_KEY_U            0x16
#define POZ_KEY_I            0x17
#define POZ_KEY_O            0x18
#define POZ_KEY_P            0x19
#define POZ_KEY_LBRACKET     0x1A
#define POZ_KEY_RBRACKET     0x1B
#define POZ_KEY_ENTER        0x1C
#define POZ_KEY_LCTRL        0x1D
#define POZ_KEY_A            0x1E
#define POZ_KEY_S            0x1F
#define POZ_KEY_D            0x20
#define POZ_KEY_F            0x21
#define POZ_KEY_G            0x22
#define POZ_KEY_H            0x23
#define POZ_KEY_J            0x24
#define POZ_KEY_K            0x25
#define POZ_KEY_L            0x26
#define POZ_KEY_SEMICOLON    0x27
#define POZ_KEY_QUOTE        0x28
#define POZ_KEY_BACKTICK     0x29
#define POZ_KEY_LSHIFT       0x2A
#define POZ_KEY_BACKSLASH    0x2B
#define POZ_KEY_Z            0x2C
#define POZ_KEY_X            0x2D
#define POZ_KEY_C            0x2E
#define POZ_KEY_V            0x2F
#define POZ_KEY_B            0x30
#define POZ_KEY_N            0x31
#define POZ_KEY_M            0x32
#define POZ_KEY_COMMA        0x33
#define POZ_KEY_DOT          0x34
#define POZ_KEY_SLASH        0x35
#define POZ_KEY_RSHIFT       0x36
#define POZ_KEY_KP_STAR      0x37
#define POZ_KEY_LALT         0x38
#define POZ_KEY_SPACE        0x39
#define POZ_KEY_CAPSLOCK     0x3A
#define POZ_KEY_F1           0x3B
#define POZ_KEY_F2           0x3C
#define POZ_KEY_F3           0x3D
#define POZ_KEY_F4           0x3E
#define POZ_KEY_F5           0x3F
#define POZ_KEY_F6           0x40
#define POZ_KEY_F7           0x41
#define POZ_KEY_F8           0x42
#define POZ_KEY_F9           0x43
#define POZ_KEY_F10          0x44
#define POZ_KEY_NUMLOCK      0x45
#define POZ_KEY_SCROLLLOCK   0x46
#define POZ_KEY_HOME         0x47
#define POZ_KEY_KP_7         0x47
#define POZ_KEY_UP           0x48
#define POZ_KEY_KP_8         0x48
#define POZ_KEY_PAGEUP       0x49
#define POZ_KEY_KP_9         0x49
#define POZ_KEY_KP_MINUS     0x4A
#define POZ_KEY_LEFT         0x4B
#define POZ_KEY_KP_4         0x4B
#define POZ_KEY_KP_5         0x4C
#define POZ_KEY_RIGHT        0x4D
#define POZ_KEY_KP_6         0x4D
#define POZ_KEY_KP_PLUS      0x4E
#define POZ_KEY_END          0x4F
#define POZ_KEY_KP_1         0x4F
#define POZ_KEY_DOWN         0x50
#define POZ_KEY_KP_2         0x50
#define POZ_KEY_PAGEDOWN     0x51
#define POZ_KEY_KP_3         0x51
#define POZ_KEY_INSERT       0x52
#define POZ_KEY_KP_0         0x52
#define POZ_KEY_DELETE       0x53
#define POZ_KEY_KP_DOT       0x53
#define POZ_KEY_F11          0x57
#define POZ_KEY_F12          0x58

#define POZ_IS_KEY_PRESSED(scancode, key)  ((scancode) == (key))
#define POZ_KEY_RELEASED(scancode)         ((scancode) & 0x80)
#define POZ_KEY_CODE(scancode)             ((scancode) & 0x7F)

#define POZ_AUTH_MAX_USERNAME 32
#define POZ_AUTH_MAX_PASSWORD 128
#define POZ_AUTH_MAX_HOME 256
#define POZ_AUTH_MAX_SHELL 64
#define POZ_AUTH_MAX_HINT 256
#define POZ_AUTH_MAX_FULLNAME 128

#define POZ_AUTH_ROLE_ADMIN 1000
#define POZ_AUTH_ROLE_USER  0
#define POZ_AUTH_ROLE_GUEST 65534

typedef struct {
    const char* title;
    uint32_t x;
    uint32_t y;
    uint32_t width;
    uint32_t height;
    uint8_t flags;
} win_params_t;

typedef struct {
    uint32_t window_id;
    const char* text;
    float rel_x;
    float rel_y;
    uint8_t align;
} label_params_t;

typedef struct {
    uint32_t window_id;
    const char* text;
    float rel_x;
    float rel_y;
    float rel_width;
    float rel_height;
    uint8_t align;
} button_params_t;

typedef struct {
    uint32_t type;
    uint32_t data1;
    uint32_t data2;
    uint32_t timestamp;
    union {
        struct {
            uint32_t x, y;
            uint32_t delta;
            uint8_t button;
        } mouse;
        struct {
            uint8_t scancode;
            uint8_t modifiers;
            uint32_t codepoint;
        } key;
        struct {
            uint32_t from_id;
            uint32_t to_id;
        } focus;
        struct {
            uint32_t window_id;
            uint32_t widget_id;
        } target;
        struct {
            char from_code[8];
            char to_code[8];
        } layout;
    };
} event_t;

typedef enum {
    POZ_NOTIF_INFO = 0,
    POZ_NOTIF_WARNING,
    POZ_NOTIF_ERROR
} pozitron_notif_t;

typedef enum {
    POZ_DISK_TYPE_NONE  = 0,
    POZ_DISK_TYPE_ATA   = 1,
    POZ_DISK_TYPE_ATAPI = 2,
    POZ_DISK_TYPE_SATA  = 3,
    POZ_DISK_TYPE_AHCI  = 4,
    POZ_DISK_TYPE_USB   = 5
} poz_disk_type_t;

typedef struct {
    uint32_t disk_id;
    int32_t  part_index;
    uint32_t start_lba_lo;
    uint32_t start_lba_hi;
    uint32_t sector_count_lo;
    uint32_t sector_count_hi;
    uint8_t  is_gpt;
    uint8_t  bootable;
    uint8_t  mounted;
    uint8_t  has_label;
    char     raw_name[32];
    char     label[32];
    char     display_name[32];
    char     mountpoint[128];
    char     fstype[16];
} disk_vol_info_t;

typedef struct {
    char     code[8];
    char     display[32];
    uint32_t index;
    uint32_t count;
} keymap_list_entry_t;

typedef struct {
    uint32_t window_id;
    int32_t x, y;
    uint32_t width, height;
    uint32_t client_width;
    uint32_t client_height;
    uint8_t is_visible;
    uint8_t is_minimized;
    uint8_t is_maximized;
    uint8_t is_focused;
    uint8_t has_titlebar;
    uint32_t title_height;
} window_info_t;

typedef struct {
    char     code[8];
    char     display[32];
    uint32_t index;
    uint32_t count;
} lang_list_entry_t;

typedef struct {
    char     family[64];
    uint32_t size_count;
    uint32_t sizes[8];
} font_info_t;

typedef struct {
    int32_t  width;
    int32_t  height;
} font_measure_t;

typedef struct {
    uint32_t type;
    uint32_t window_id;
    uint32_t timestamp;
    union {
        struct {
            uint8_t scancode;
            uint8_t modifiers;
            uint32_t codepoint;
        } key;
        struct {
            int32_t x;
            int32_t y;
            int32_t delta_x;
            int32_t delta_y;
            uint8_t buttons;
            int8_t wheel;
        } mouse;
        struct {
            uint32_t watch_id;
        } fs;
    };
} input_event_t;

typedef struct {
    uint32_t d_ino;
    uint8_t  d_type;
    uint8_t  d_namelen;
    char     d_name[256];
} pozitron_dirent_t;

typedef struct {
    uint32_t st_ino;
    uint32_t st_size;
    uint32_t st_mode;
    uint8_t  st_type;
    uint32_t st_nlink;
    uint32_t st_atime;
    uint32_t st_mtime;
    uint32_t st_ctime;
} vfs_stat_t;

typedef struct {
    uint32_t id;
    uint32_t type;
    uint32_t sectors_lo;
    uint32_t sectors_hi;
    uint32_t sector_size;
    uint32_t partition_count;
    uint8_t  is_removable;
    uint8_t  has_media;
    uint8_t  _pad[2];
    char     model[41];
    char     serial[21];
    char     _pad2[2];
} disk_info_t;

typedef struct {
    uint32_t index;
    uint32_t type;
    uint32_t start_lba;
    uint32_t sector_count;
    uint8_t  bootable;
    uint8_t  _pad[3];
} disk_part_info_t;

typedef struct {
    char     mountpoint[128];
    char     device[32];
    char     fstype[16];
    uint32_t disk_id;
    uint8_t  is_root;
    uint8_t  _pad[3];
} mount_info_t;

typedef struct {
    uint8_t  seconds;
    uint8_t  minutes;
    uint8_t  hours;
    uint8_t  weekday;
    uint8_t  day;
    uint8_t  month;
    uint16_t year;
    uint8_t  is_pm;
    uint8_t  is_24h;
} rtc_datetime_t;

typedef struct {
    uint32_t pid;
    uint8_t  state;
    uint8_t  _pad[3];
    uint32_t uid;
    uint32_t gid;
    char     username[32];
    char     cwd[256];
} proc_info_t;

typedef struct {
    uint32_t total_memory;
    uint32_t available_memory;
    uint32_t dma_memory;
    uint32_t largest_block;
    uint32_t heap_size;
    uint32_t heap_used;
    uint32_t heap_free;
    uint32_t fragmentation;
} mem_stats_t;

typedef struct {
    char     mountpoint[128];
    char     fstype[16];
    uint32_t blocksize;
    uint32_t blocks;
    uint32_t inodes;
    uint32_t free_blocks;
    uint32_t free_inodes;
    uint8_t  valid;
    uint8_t  _pad[3];
} vfs_sb_info_t;

typedef struct {
    uint8_t  bus;
    uint8_t  device;
    uint8_t  func;
    uint8_t  _pad;
    uint16_t vendor_id;
    uint16_t device_id;
    uint8_t  class_code;
    uint8_t  subclass;
    uint8_t  prog_if;
    uint8_t  revision;
} pci_device_info_t;

typedef struct {
    uint32_t bus;
    uint32_t type;
    uint32_t status;
    uint32_t instance_id;
    char     name[64];
    char     description[128];
    uint16_t vendor_id;
    uint16_t device_id;
    uint8_t  irq;
    uint8_t  _pad[3];
} device_info_t;

typedef struct {
    char     vendor[16];
    char     brand[64];
    char     name[64];
    uint32_t family;
    uint32_t model;
    uint32_t stepping;
    uint32_t freq_mhz;
    uint32_t tsc_khz;
    uint32_t features_edx;
    uint32_t features_ecx;
    uint32_t ext_features_edx;
    uint32_t ext_features_ecx;
    uint8_t  has_brand;
    uint8_t  has_tsc;
    uint8_t  has_msr;
    uint8_t  _pad;
} cpu_info_t;

typedef struct {
    char username[POZ_AUTH_MAX_USERNAME];
    char password_hash[128];
    uint32_t uid;
    uint32_t gid;
    char fullname[POZ_AUTH_MAX_FULLNAME];
    char hint[POZ_AUTH_MAX_HINT];
    char home[POZ_AUTH_MAX_HOME];
    char shell[POZ_AUTH_MAX_SHELL];
    uint8_t disabled;
    uint8_t locked;
    uint8_t autologin;
    uint32_t fail_count;
    uint32_t last_login;
    uint32_t creator_uid;
} poz_auth_user_t;

typedef struct {
    uint32_t window_bg;
    uint32_t window_title;
    uint32_t window_title_active;
    uint32_t window_title_text;
    uint32_t window_title_text_active;
    uint32_t window_border;
    uint32_t window_button;
    uint32_t window_button_hover;
    uint32_t window_button_pressed;

    uint32_t taskbar;
    uint32_t taskbar_highlight;
    uint32_t taskbar_shadow;
    uint32_t taskbar_text;
    uint32_t taskbar_button;
    uint32_t taskbar_button_hover;
    uint32_t taskbar_button_active;

    uint32_t accent;
    uint32_t accent_dark;

    uint32_t slider_track;
    uint32_t slider_fill;
    uint32_t slider_handle;
    uint32_t checkbox;
    uint32_t checkbox_checked;
    uint32_t progressbar_bg;
    uint32_t progressbar_fill;
    uint32_t input_bg;
    uint32_t input_text;
    uint32_t input_selection;
    uint32_t list_bg;
    uint32_t list_text;
    uint32_t list_selected;
    uint32_t list_hover;
    uint32_t menubar_bg;
    uint32_t menubar_text;
    uint32_t menubar_hover;
    uint32_t menubar_active;
    uint32_t scrollbar_track;
    uint32_t scrollbar_handle;
    uint32_t scrollbar_handle_hover;
    uint32_t scrollbar_button;

    uint32_t progressbar_fill_highlight;
    uint32_t progressbar_fill_shadow;
} gui_theme_t;

#define POZ_PI 3.14159265359f
#define POZ_PI_2 1.57079632679f
#define POZ_PI_4 0.7853981634f

#define sin poz_sin
#define cos poz_cos
#define sqrt poz_sqrt
#define atan2 poz_atan2
#define fabs poz_fabs

#define POZ_EVENT_KEY_DOWN    100
#define POZ_EVENT_KEY_UP      101
#define POZ_EVENT_MOUSE_MOVE  102
#define POZ_EVENT_MOUSE_BUTTON 103
#define POZ_EVENT_MOUSE_WHEEL 104

#define POZ_MOD_SHIFT   0x01
#define POZ_MOD_CTRL    0x02
#define POZ_MOD_ALT     0x04
#define POZ_MOD_CAPS    0x08
#define POZ_MOD_NUM     0x10
#define POZ_MOD_SUPER   0x20
#define POZ_MOD_SCROLL  0x40
#define POZ_MOD_ALTGR   0x80

#define DISK_TYPE_ATA    1
#define DISK_TYPE_ATAPI  2
#define DISK_TYPE_AHCI   3
#define DISK_TYPE_SATA   4
#define DISK_TYPE_USB    5

static inline float poz_fabs(float x) {
    return (x < 0) ? -x : x;
}

static inline float poz_sin(float x) {
    while (x > 3.14159265359f) x -= 6.28318530718f;
    while (x < -3.14159265359f) x += 6.28318530718f;
    float x2 = x * x;
    float x3 = x2 * x;
    float x5 = x3 * x2;
    float x7 = x5 * x2;
    float x9 = x7 * x2;
    return x - x3/6.0f + x5/120.0f - x7/5040.0f + x9/362880.0f;
}

static inline float poz_cos(float x) {
    return poz_sin(x + 1.57079632679f);
}

static inline float poz_sqrt(float x) {
    if (x <= 0) return 0;
    float guess = x;
    float prev = 0;
    int iter = 0;
    while (poz_fabs(guess - prev) > 0.001f && iter < 20) {
        prev = guess;
        guess = (guess + x / guess) / 2;
        iter++;
    }
    return guess;
}

static inline float poz_atan2(float y, float x) {
    if (x == 0 && y == 0) return 0;
    float angle;
    float abs_y = poz_fabs(y);
    float abs_x = poz_fabs(x);
    if (abs_x > abs_y) {
        float ratio = abs_y / abs_x;
        angle = 0.7853981634f * ratio - ratio * (ratio - 1) * (0.2447f + 0.0663f * ratio);
    } else {
        float ratio = abs_x / abs_y;
        angle = 1.57079632679f - 0.7853981634f * ratio + ratio * (ratio - 1) * (0.2447f + 0.0663f * ratio);
    }
    if (x < 0 && y >= 0) angle = 3.14159265359f - angle;
    if (x < 0 && y < 0) angle = -3.14159265359f + angle;
    if (x >= 0 && y < 0) angle = -angle;
    return angle;
}

static inline int poz_abs(int value) {
    return value < 0 ? -value : value;
}

static inline char* pozitron_itoa(int value, char* str, int base) {
    if (base < 2 || base > 36) { *str = '\0'; return str; }
    char* ptr = str, *ptr1 = str, tmp_char;
    int tmp_value;
    do {
        tmp_value = value;
        value /= base;
        *ptr++ = "zyxwvutsrqponmlkjihgfedcba9876543210123456789abcdefghijklmnopqrstuvwxyz"[35 + (tmp_value - value * base)];
    } while (value);
    if (tmp_value < 0) *ptr++ = '-';
    *ptr-- = '\0';
    while (ptr1 < ptr) {
        tmp_char = *ptr;
        *ptr-- = *ptr1;
        *ptr1++ = tmp_char;
    }
    return str;
}

static inline char* pozitron_ftoa(float value, char* str, int precision) {
    char* ptr = str;
    if (value < 0) {
        *ptr++ = '-';
        value = -value;
    }
    int32_t ipart = (int32_t)value;
    pozitron_itoa(ipart, ptr, 10);
    while (*ptr) ptr++;
    if (precision > 0) {
        *ptr++ = '.';
        float fpart = value - (float)ipart;
        for (int i = 0; i < precision; i++) fpart *= 10.0f;
        int32_t ifpart = (int32_t)(fpart + 0.5f);
        char f_buf[16];
        pozitron_itoa(ifpart, f_buf, 10);
        int f_len = 0;
        while (f_buf[f_len]) f_len++;
        for (int i = 0; i < (precision - f_len); i++) *ptr++ = '0';
        char* f_ptr = f_buf;
        while (*f_ptr) *ptr++ = *f_ptr++;
    }
    *ptr = '\0';
    return str;
}

static inline float pozitron_atof(const char* s) {
    float rez = 0.0f;
    float fact = 1.0f;
    int point_seen = 0;
    if (*s == '-') { fact = -1.0f; s++; }
    for (int c = *s; c; c = *++s) {
        if (c == '.') { point_seen = 1; continue; }
        int d = c - '0';
        if (d >= 0 && d <= 9) {
            if (point_seen) fact /= 10.0f;
            rez = rez * 10.0f + (float)d;
        }
    }
    return rez * fact;
}

static inline int syscall0(int num) {
    int ret;
    asm volatile("int $0x80" : "=a"(ret) : "a"(num) : "memory", "cc");
    return ret;
}

static inline int syscall1(int num, int arg1) {
    int ret;
    asm volatile("int $0x80" : "=a"(ret) : "a"(num), "b"(arg1) : "memory", "cc");
    return ret;
}

static inline int syscall2(int num, int arg1, int arg2) {
    int ret;
    asm volatile("int $0x80" : "=a"(ret) : "a"(num), "b"(arg1), "c"(arg2) : "memory", "cc");
    return ret;
}

static inline int syscall3(int num, int arg1, int arg2, int arg3) {
    int ret;
    asm volatile("int $0x80" : "=a"(ret) : "a"(num), "b"(arg1), "c"(arg2), "d"(arg3) : "memory", "cc");
    return ret;
}

static inline int syscall4(int num, int arg1, int arg2, int arg3, int arg4) {
    int ret;
    asm volatile("int $0x80" : "=a"(ret) : "a"(num), "b"(arg1), "c"(arg2), "d"(arg3), "S"(arg4) : "memory", "cc");
    return ret;
}

static inline int syscall5(int num, int arg1, int arg2, int arg3, int arg4, int arg5) {
    int ret;
    asm volatile("int $0x80" : "=a"(ret) : "a"(num), "b"(arg1), "c"(arg2), "d"(arg3), "S"(arg4), "D"(arg5) : "memory", "cc");
    return ret;
}

static inline void pozitron_exit(int code) {
    syscall1(SYS_EXIT, code);
    while(1);
}

static inline int pozitron_write(const char* str) {
    int len = 0;
    while(str[len]) len++;
    return syscall2(SYS_SERIAL_WRITE, (int)str, len);
}

static inline int pozitron_create_window(win_params_t* params) {
    return syscall1(SYS_CREATE_WINDOW, (int)params);
}

static inline int pozitron_close_window(int window_id) {
    return syscall1(SYS_CLOSE_WINDOW, window_id);
}

static inline int pozitron_set_window_title(int window_id, const char* title) {
    return syscall2(SYS_SET_WINDOW_TITLE, window_id, (int)title);
}

static inline int pozitron_msleep(uint32_t ms) {
    return syscall1(SYS_MSLEEP, (int)ms);
}

static inline int pozitron_create_label(label_params_t* params) {
    return syscall1(SYS_CREATE_LABEL, (int)params);
}

static inline int pozitron_set_widget_text(int widget_id, const char* text) {
    return syscall2(SYS_SET_WIDGET_TEXT, widget_id, (int)text);
}

static inline int pozitron_create_button(button_params_t* params) {
    return syscall1(SYS_CREATE_BUTTON, (int)params);
}

static inline int pozitron_poll_event(int window_id, event_t* event) {
    return syscall2(SYS_POLL_EVENT, window_id, (int)event);
}

static inline int pozitron_power_control(uint32_t action) {
    return syscall1(SYS_POWER_CONTROL, (int)action);
}

static inline void pozitron_shutdown(void) {
    pozitron_power_control(POWER_ACTION_SHUTDOWN);
    while(1);
}

static inline void pozitron_reboot(void) {
    pozitron_power_control(POWER_ACTION_REBOOT);
    while(1);
}

static inline int pozitron_vfs_open(const char* path, int flags) {
    return syscall2(SYS_VFS_OPEN, (int)path, flags);
}

static inline int pozitron_vfs_read(int fd, void* buf, uint32_t size) {
    return syscall3(SYS_VFS_READ, fd, (int)buf, (int)size);
}

static inline int pozitron_vfs_write(int fd, const void* buf, uint32_t size) {
    return syscall3(SYS_VFS_WRITE, fd, (int)buf, (int)size);
}

static inline int pozitron_vfs_close(int fd) {
    return syscall1(SYS_VFS_CLOSE, fd);
}

static inline int pozitron_vfs_create(const char* path) {
    return pozitron_vfs_open(path, O_WRONLY | O_CREAT | O_TRUNC);
}

static inline int pozitron_show_notif(pozitron_notif_t type, const char* title, const char* message) {
    return syscall3(SYS_SHOW_NOTIF, (int)type, (int)title, (int)message);
}

static inline int pozitron_enable_canvas(int window_id) {
    return syscall1(SYS_ENABLE_CANVAS, window_id);
}

static inline int pozitron_disable_canvas(int window_id) {
    return syscall1(SYS_DISABLE_CANVAS, window_id);
}

static inline int pozitron_draw_pixel(int window_id, int x, int y, uint32_t color) {
    return syscall3(SYS_DRAW_PIXEL, window_id, (x << 16) | (y & 0xFFFF), color);
}

static inline int pozitron_draw_rect(int window_id, int x, int y, int w, int h, uint32_t color) {
    uint32_t packed = (x & 0xFF) | ((y & 0xFF) << 8) | ((w & 0xFF) << 16) | ((h & 0xFF) << 24);
    return syscall3(SYS_DRAW_RECT, window_id, packed, color);
}

static inline int pozitron_flush_window(int window_id) {
    return syscall1(SYS_FLUSH_WINDOW, window_id);
}

static inline int pozitron_canvas_fill(int window_id, uint32_t color) {
    return syscall2(SYS_CANVAS_FILL, window_id, color);
}

static inline int pozitron_get_window_info(int window_id, window_info_t* info) {
    return syscall2(SYS_GET_WINDOW_INFO, window_id, (int)info);
}

static inline int pozitron_draw_block_2x2(int window_id, int x, int y, uint32_t color) {
    return syscall3(SYS_DRAW_BLOCK_2x2, window_id, (x << 16) | (y & 0xFFFF), color);
}

static inline int pozitron_draw_block_4x4(int window_id, int x, int y, uint32_t color) {
    return syscall3(SYS_DRAW_BLOCK_4x4, window_id, (x << 16) | (y & 0xFFFF), color);
}

static inline int pozitron_draw_block_8x8(int window_id, int x, int y, uint32_t color) {
    return syscall3(SYS_DRAW_BLOCK_8x8, window_id, (x << 16) | (y & 0xFFFF), color);
}

static inline int pozitron_draw_block(int window_id, int x, int y, int w, int h, uint32_t color) {
    uint32_t packed = (x & 0xFF) | ((y & 0xFF) << 8) | ((w & 0xFF) << 16) | ((h & 0xFF) << 24);
    return syscall3(SYS_DRAW_BLOCK, window_id, packed, color);
}

static inline int pozitron_enable_input(int window_id, uint8_t enable) {
    return syscall2(SYS_ENABLE_INPUT, window_id, enable);
}

static inline int pozitron_poll_input(int window_id, input_event_t* event) {
    return syscall2(SYS_POLL_INPUT, window_id, (int)event);
}

static inline int pozitron_wait_input(int window_id, input_event_t* event, uint32_t timeout_ms) {
    return syscall3(SYS_WAIT_INPUT, window_id, (int)event, timeout_ms);
}

static inline uint8_t pozitron_is_shift(uint8_t mods) { return mods & POZ_MOD_SHIFT; }
static inline uint8_t pozitron_is_ctrl(uint8_t mods)  { return mods & POZ_MOD_CTRL; }
static inline uint8_t pozitron_is_alt(uint8_t mods)   { return mods & POZ_MOD_ALT; }
static inline uint8_t pozitron_is_caps(uint8_t mods)   { return mods & POZ_MOD_CAPS; }
static inline uint8_t pozitron_is_num(uint8_t mods)    { return mods & POZ_MOD_NUM; }
static inline uint8_t pozitron_is_scroll(uint8_t mods) { return mods & POZ_MOD_SCROLL; }
static inline uint8_t pozitron_left_button(uint8_t buttons)   { return buttons & 0x01; }
static inline uint8_t pozitron_right_button(uint8_t buttons)  { return buttons & 0x02; }
static inline uint8_t pozitron_middle_button(uint8_t buttons) { return buttons & 0x04; }
static inline uint8_t pozitron_is_super(uint8_t mods)  { return mods & POZ_MOD_SUPER; }
static inline uint8_t pozitron_is_altgr(uint8_t mods)  { return mods & POZ_MOD_ALTGR; }

static inline int pozitron_vfs_stat(const char* path, vfs_stat_t* stat) {
    return syscall2(SYS_VFS_STAT, (int)path, (int)stat);
}

static inline int pozitron_vfs_lseek(int fd, uint32_t offset, int whence) {
    return syscall3(SYS_VFS_LSEEK, fd, offset, whence);
}

static inline int pozitron_vfs_readdir(int fd, pozitron_dirent_t* dirent) {
    return syscall2(SYS_VFS_READDIR, fd, (int)dirent);
}

static inline int pozitron_vfs_mkdir(const char* path, uint32_t mode) {
    return syscall2(SYS_VFS_MKDIR, (int)path, mode);
}

static inline int pozitron_vfs_rmdir(const char* path) {
    return syscall1(SYS_VFS_RMDIR, (int)path);
}

static inline int pozitron_vfs_unlink(const char* path) {
    return syscall1(SYS_VFS_UNLINK, (int)path);
}

static inline int pozitron_vfs_rename(const char* old_path, const char* new_path) {
    return syscall2(SYS_VFS_RENAME, (int)old_path, (int)new_path);
}

static inline int pozitron_vfs_chdir(const char* path) {
    return syscall1(SYS_VFS_CHDIR, (int)path);
}

static inline int pozitron_vfs_getcwd(char* buf, uint32_t size) {
    return syscall2(SYS_VFS_GETCWD, (int)buf, size);
}

static inline int pozitron_exec(const char* path) {
    return syscall1(SYS_PROC_EXEC, (int)path);
}

static inline int pozitron_create(const char* path) {
    return syscall1(SYS_PROC_CREATE, (int)path);
}

static inline int pozitron_getpid(void) {
    return syscall0(SYS_PROC_GET_PID);
}

static inline int pozitron_kill(int pid) {
    return syscall1(SYS_PROC_KILL, pid);
}

static inline int pozitron_vfs_free_inode(uint32_t ino) {
    return syscall1(SYS_VFS_FREE_INODE, ino);
}

static inline int pozitron_disk_get_count(void) {
    return syscall0(SYS_DISK_GET_COUNT);
}

static inline int pozitron_disk_get_info(int index, disk_info_t* info) {
    return syscall2(SYS_DISK_GET_INFO, index, (int)info);
}

static inline int pozitron_disk_get_part(int disk_index, int part_index, disk_part_info_t* info) {
    return syscall3(SYS_DISK_GET_PART, disk_index, part_index, (int)info);
}

static inline uint64_t poz_disk_sectors(const disk_info_t* info) {
    return ((uint64_t)info->sectors_hi << 32) | (uint64_t)info->sectors_lo;
}

static inline uint32_t poz_disk_size_mb(const disk_info_t* info) {
    uint64_t bytes = poz_disk_sectors(info) * (uint64_t)info->sector_size;
    return (uint32_t)(bytes / (1024ULL * 1024ULL));
}

static inline int pozitron_mount(const char* device, const char* mountpoint, const char* fstype) {
    return syscall3(SYS_MOUNT, (int)device, (int)mountpoint, (int)fstype);
}

static inline int pozitron_umount(const char* mountpoint) {
    return syscall1(SYS_UMOUNT, (int)mountpoint);
}

static inline int pozitron_mount_list(int index, mount_info_t* info) {
    return syscall2(SYS_MOUNT_LIST, index, (int)info);
}

static inline const char* poz_disk_type_name(uint32_t type) {
    switch (type) {
        case POZ_DISK_TYPE_ATA:   return "ATA";
        case POZ_DISK_TYPE_ATAPI: return "ATAPI";
        case POZ_DISK_TYPE_SATA:  return "SATA";
        case POZ_DISK_TYPE_AHCI:  return "AHCI";
        case POZ_DISK_TYPE_USB:   return "USB";
        default:                  return "Unknown";
    }
}

static inline uint32_t pozitron_get_ticks(void) {
    return (uint32_t)syscall0(SYS_GET_TICKS);
}

static inline int pozitron_get_time(rtc_datetime_t* time) {
    return syscall1(SYS_GET_TIME, (int)time);
}

static inline int pozitron_random(void) {
    return syscall0(SYS_RANDOM);
}

static inline int pozitron_get_mouse_pos(int* x, int* y) {
    int packed = syscall0(SYS_GET_MOUSE_POS);
    if (x) *x = (int16_t)(packed & 0xFFFF);
    if (y) *y = (int16_t)((packed >> 16) & 0xFFFF);
    return 0;
}

static inline uint8_t pozitron_get_key_state(void) {
    return (uint8_t)syscall0(SYS_INPUT_GET_KEY_STATE);
}

static inline int pozitron_get_username(char* buf, uint32_t size) {
    return syscall2(SYS_GET_USERNAME, (int)buf, (int)size);
}

static inline int pozitron_get_uid(void) {
    return syscall0(SYS_GET_UID);
}

static inline int pozitron_proc_list(int index, proc_info_t* info) {
    return syscall2(SYS_PROC_LIST, index, (int)info);
}

static inline int pozitron_mem_get_stats(mem_stats_t* stats) {
    return syscall1(SYS_MEM_GET_STATS, (int)stats);
}

static inline int pozitron_vfs_get_fs_stat(int index, vfs_sb_info_t* info) {
    return syscall2(SYS_VFS_GET_FS_STAT, index, (int)info);
}

static inline int pozitron_pci_enum(int index, pci_device_info_t* info) {
    return syscall2(SYS_PCI_ENUM, index, (int)info);
}

static inline int pozitron_device_list(int index, device_info_t* info) {
    return syscall2(SYS_DEVICE_LIST, index, (int)info);
}

static inline int pozitron_device_get_info(int index, device_info_t* info) {
    return syscall2(SYS_DEVICE_GET_INFO, index, (int)info);
}

static inline int pozitron_set_clipboard(const void* data, uint32_t size) {
    return syscall2(SYS_SET_CLIPBOARD, (int)data, (int)size);
}

static inline int pozitron_get_clipboard(void* buf, uint32_t max_size) {
    return syscall2(SYS_GET_CLIPBOARD, (int)buf, (int)max_size);
}

static inline int pozitron_clipboard_size(void) {
    return syscall0(SYS_CLIPBOARD_SIZE);
}

static inline int pozitron_cpu_info(cpu_info_t* info) {
    return syscall1(SYS_CPU_INFO, (int)info);
}

static inline int pozitron_blit(int window_id, int x, int y, int w, int h, const uint32_t* pixels) {
    return syscall5(SYS_GUI_BLIT, window_id, x, y, (w << 16) | (h & 0xFFFF), (int)pixels);
}

static inline int pozitron_brk(void* new_brk) {
    return syscall1(SYS_BRK, (int)new_brk);
}

#define POZ_HEAP_INITIAL   (64 * 1024)
#define POZ_HEAP_MIN_GROW  (64 * 1024)
#define POZ_ALIGN          8

typedef struct poz_block {
    uint32_t size;
    struct poz_block* next;
    struct poz_block* prev;
    uint8_t  free;
    uint8_t  _pad[3];
} poz_block_t;

#define POZ_HDR_SIZE  ((sizeof(poz_block_t) + POZ_ALIGN - 1) & ~(POZ_ALIGN - 1))

extern poz_block_t* g_poz_heap;

void* pozitron_malloc(uint32_t size);
void  pozitron_free(void* ptr);
void* pozitron_realloc(void* ptr, uint32_t new_size);

static inline uint64_t pozitron_get_tsc(void) {
    uint32_t lo, hi, hi2;
    do {
        hi  = (uint32_t)syscall0(SYS_GET_TSC_HI);
        lo  = (uint32_t)syscall0(SYS_GET_TSC_LO);
        hi2 = (uint32_t)syscall0(SYS_GET_TSC_HI);
    } while (hi != hi2);
    return ((uint64_t)hi << 32) | (uint64_t)lo;
}

static inline uint32_t pozitron_get_tsc_freq(void) {
    return (uint32_t)syscall0(SYS_GET_TSC_FREQ);
}

static inline uint64_t pozitron_get_ns(void) {
    uint64_t tsc = pozitron_get_tsc();
    uint32_t freq = pozitron_get_tsc_freq();
    if (freq == 0) return 0;
    return (tsc * 1000ULL) / (uint64_t)freq;
}

static inline int pozitron_msleep_us(uint32_t us) {
    return syscall1(SYS_MSLEEP_US, (int)us);
}

static inline int pozitron_create_args(const char* path, int argc, const char** argv) {
    return syscall3(SYS_PROC_CREATE_ARGS, (int)path, argc, (int)argv);
}

static inline int pozitron_fs_watch_add(const char* path, int window_id) {
    return syscall2(SYS_FS_WATCH_ADD, (int)path, window_id);
}

static inline int pozitron_fs_watch_remove(int watch_id) {
    return syscall1(SYS_FS_WATCH_REMOVE, watch_id);
}

static inline int pozitron_clipboard_watch_add(int window_id) {
    return syscall1(SYS_CLIPBOARD_WATCH_ADD, window_id);
}

static inline int pozitron_clipboard_watch_remove(int watch_id) {
    return syscall1(SYS_CLIPBOARD_WATCH_REMOVE, watch_id);
}

static inline int pozitron_audio_available(void) {
    return syscall0(SYS_AUDIO_AVAIL);
}

static inline int pozitron_audio_open(uint32_t rate, uint8_t channels, uint8_t bits) {
    return syscall3(SYS_AUDIO_OPEN, (int)rate, (int)channels, (int)bits);
}

static inline int pozitron_audio_write(int handle, const void* data, uint32_t size) {
    return syscall3(SYS_AUDIO_WRITE, handle, (int)data, (int)size);
}

static inline int pozitron_audio_close(int handle) {
    return syscall1(SYS_AUDIO_CLOSE, handle);
}

static inline int pozitron_audio_free(int handle) {
    return syscall1(SYS_AUDIO_FREE, handle);
}

static inline int pozitron_audio_set_volume(int handle, uint8_t vol) {
    return syscall2(SYS_AUDIO_SET_VOL, handle, (int)vol);
}

static inline int pozitron_audio_get_volume(int handle) {
    return syscall1(SYS_AUDIO_GET_VOL, handle);
}

static inline int pozitron_audio_min_period(int handle) {
    return syscall1(SYS_AUDIO_MIN_PERIOD, handle);
}

static inline int pozitron_window_set_modal(int window_id, int parent_id) {
    return syscall2(SYS_WINDOW_SET_MODAL, window_id, parent_id);
}

static inline int pozitron_dialog_wait(int window_id, void* result, uint32_t size) {
    return syscall3(SYS_DIALOG_WAIT, window_id, (int)result, (int)size);
}

static inline int pozitron_dialog_close(int window_id, const void* result, uint32_t size) {
    return syscall3(SYS_DIALOG_CLOSE, window_id, (int)result, (int)size);
}

static inline int pozitron_fs_opbuf_push(uint32_t op, const void* paths_blob,
                                         uint32_t blob_size, uint32_t count) {
    return syscall4(SYS_FS_OPBUF_PUSH, (int)op, (int)paths_blob,
                    (int)blob_size, (int)count);
}

static inline int pozitron_fs_opbuf_last(uint32_t* out_op,
                                         void* out_buf, uint32_t max_size,
                                         uint32_t* out_count) {
    return syscall4(SYS_FS_OPBUF_LAST, (int)out_op, (int)out_buf,
                    (int)max_size, (int)out_count);
}

static inline int pozitron_fs_opbuf_count(void) {
    return syscall0(SYS_FS_OPBUF_COUNT);
}

static inline int pozitron_fs_opbuf_clear(void) {
    return syscall0(SYS_FS_OPBUF_CLEAR);
}

static inline int pozitron_get_theme(gui_theme_t* out) {
    return syscall1(SYS_GET_THEME, (int)out);
}

static inline int pozitron_auth_set_avatar(const char* username, const char* src_path) {
    return syscall2(SYS_AUTH_SET_AVATAR, (int)username, (int)src_path);
}

static inline int pozitron_auth_remove_avatar(const char* username) {
    return syscall1(SYS_AUTH_REMOVE_AVATAR, (int)username);
}

static inline int pozitron_auth_create_user(const char* username, const char* password,
                                             const char* hint, uint32_t target_role) {
    return syscall4(SYS_AUTH_CREATE_USER, (int)username, (int)password, (int)hint, (int)target_role);
}

static inline int pozitron_auth_delete_user(const char* username, int delete_home) {
    return syscall2(SYS_AUTH_DELETE_USER, (int)username, delete_home);
}

static inline int pozitron_auth_get_user_list(int index, poz_auth_user_t* out) {
    return syscall2(SYS_AUTH_GET_USER_LIST, index, (int)out);
}

static inline int pozitron_auth_set_user_flags(const char* username, uint32_t flags) {
    return syscall2(SYS_AUTH_SET_USER_FLAGS, (int)username, (int)flags);
}

static inline int pozitron_auth_set_user_password(const char* username,
                                                   const char* old_password,
                                                   const char* new_password) {
    return syscall3(SYS_AUTH_SET_USER_PASSWORD, (int)username, (int)old_password, (int)new_password);
}

static inline int pozitron_auth_get_user_info(const char* username, poz_auth_user_t* out) {
    return syscall2(SYS_AUTH_GET_USER_INFO, (int)username, (int)out);
}

static inline int pozitron_auth_rename_user(const char* old_name, const char* new_name) {
    return syscall2(SYS_AUTH_RENAME_USER, (int)old_name, (int)new_name);
}

static inline int pozitron_auth_set_role(const char* username, uint32_t target_role) {
    return syscall2(SYS_AUTH_SET_ROLE, (int)username, (int)target_role);
}

static inline int pozitron_auth_set_autologin(const char* username, uint32_t enabled) {
    return syscall2(SYS_AUTH_SET_AUTOLOGIN, (int)username, (int)enabled);
}

static inline int pozitron_lang_get(char* buf, uint32_t size) {
    return syscall2(SYS_LANG_GET, (int)buf, (int)size);
}

static inline int pozitron_lang_set(const char* code) {
    return syscall1(SYS_LANG_SET, (int)code);
}

static inline int pozitron_lang_count(void) {
    return syscall0(SYS_LANG_COUNT);
}

static inline int pozitron_lang_list(int index, lang_list_entry_t* out) {
    return syscall2(SYS_LANG_LIST, index, (int)out);
}

static inline int pozitron_font_get_active(font_info_t* out) {
    return syscall1(SYS_FONT_GET_ACTIVE, (int)out);
}

static inline int pozitron_font_measure(const char* utf8, uint32_t px, font_measure_t* out) {
    return syscall3(SYS_FONT_MEASURE, (int)utf8, (int)px, (int)out);
}

static inline int pozitron_font_render_rgba(const char* utf8, uint32_t px,
                                             uint32_t fg, uint32_t bg,
                                             uint32_t* out_pixels) {
    return syscall5(SYS_FONT_RENDER_RGBA, (int)utf8, (int)px,
                    (int)fg, (int)bg, (int)out_pixels);
}

static inline int pozitron_keymap_get_active(char* buf, uint32_t size) {
    return syscall2(SYS_KEYMAP_GET_ACTIVE, (int)buf, (int)size);
}

static inline int pozitron_keymap_set_active(const char* code) {
    return syscall1(SYS_KEYMAP_SET_ACTIVE, (int)code);
}

static inline int pozitron_keymap_save_active(void) {
    return syscall0(SYS_KEYMAP_SAVE_ACTIVE);
}

static inline int pozitron_keymap_count(void) {
    return syscall0(SYS_KEYMAP_COUNT);
}

static inline int pozitron_keymap_list(int index, keymap_list_entry_t* out) {
    return syscall2(SYS_KEYMAP_LIST, index, (int)out);
}

static inline int pozitron_disk_get_vol(int disk_index, int vol_index, disk_vol_info_t* info) {
    return syscall3(SYS_DISK_GET_VOL, disk_index, vol_index, (int)info);
}

static inline const char* poz_vol_name(const disk_vol_info_t* vol) {
    if (!vol) return "";
    if (vol->label[0] != '\0') return vol->label;
    if (vol->display_name[0] != '\0') return vol->display_name;
    return vol->raw_name;
}

#endif