#ifndef SYSCALL_H
#define SYSCALL_H

#include "core/isr.h"
#include <stdint.h>
#include "gui/gui.h"
#include "gui/theme.h"
#include "core/event.h"
#include "fs/vfs.h"
#include "drivers/cmos.h"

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
} keymap_list_entry_t;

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
    uint32_t d_ino;
    uint8_t  d_type;
    uint8_t  d_namelen;
    char     d_name[256];
} user_dirent_t;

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
    uint32_t index;
    uint32_t type;
    uint32_t start_lba;
    uint32_t sector_count;
    uint8_t  bootable;
    uint8_t  _pad[3];
} disk_part_info_t;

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

#define POWER_ACTION_SHUTDOWN 1
#define POWER_ACTION_REBOOT   2

void syscall_handler(registers_t* r);

#endif