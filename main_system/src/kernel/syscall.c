#include "kernel/syscall.h"
#include "drivers/serial.h"
#include "drivers/vga.h"
#include "kernel/memory.h"
#include "kernel/task.h"
#include "drivers/timer.h"
#include "drivers/keyboard.h"
#include "drivers/acpi.h"
#include "gui/gui.h"
#include "lib/string.h"
#include "kernel/timer_utils.h"
#include "gui/shutdown.h"
#include "fs/vfs.h"
#include "kernel/notif.h"
#include "core/event.h"
#include "loader/elf.h"
#include "drivers/disk.h"
#include "drivers/mouse.h"
#include "kernel/auth.h"
#include "hw/scanner.h"
#include "drivers/pci.h"
#include "kernel/clipboard.h"
#include "kernel/cpu_id.h"
#include "kernel/fs_watch.h"
#include "kernel/fs_opbuf.h"
#include "drivers/audio.h"
#include "kernel/access.h"
#include "lib/mini_printf.h"
#include "gui/font.h"
#include "kernel/lang.h"
#include "kernel/keymap.h"

extern void show_verification_dialog(void);
extern uint8_t shutdown_state;
extern uint8_t selected_action;
extern uint8_t darken_level;
extern uint8_t shutdown_immediate;
extern uint32_t original_window_count;
extern void hide_all_windows(void);

static void show_validation_error(const char* msg, uint32_t pid) {
    char title[32];
    char message[128];
    
    int i = 0;
    const char* p = "PID ";
    while (*p && i < 28) title[i++] = *p++;
    
    char pid_buf[16];
    if (pid == 0) {
        pid_buf[0] = '0';
        pid_buf[1] = '\0';
    } else {
        int num = pid;
        int pos = 0;
        char temp[16];
        while (num > 0) {
            temp[pos++] = '0' + (num % 10);
            num /= 10;
        }
        int j = 0;
        while (pos > 0) pid_buf[j++] = temp[--pos];
        pid_buf[j] = '\0';
    }
    
    p = pid_buf;
    while (*p && i < 30) title[i++] = *p++;
    title[i] = '\0';
    
    i = 0;
    p = "Invalid pointer: ";
    while (*p && i < 120) message[i++] = *p++;
    p = msg;
    while (*p && i < 120) message[i++] = *p++;
    message[i] = '\0';
    
    notif_error(title, message);
}

#define VALIDATE_PTR(ptr, size, msg) \
    if (!validate_user_buffer((const void*)(ptr), (size))) { \
        task_t* task = task_get_current(); \
        uint32_t pid = task ? task->id : 0; \
        serial_puts("[SECURITY ALERT] PID "); \
        serial_puts_num(pid); \
        serial_puts(" killed: " msg "\n"); \
        serial_puts("  Address: 0x"); \
        serial_puts_hex((uint32_t)(ptr)); \
        serial_puts("\n"); \
        show_validation_error(msg, pid); \
        if (task) { \
            wm_destroy_windows_by_pid(task->id); \
        } \
        task_exit(); \
        return -1; \
    }

static void serial_puts_hex(uint32_t value) {
    const char hex_chars[] = "0123456789ABCDEF";
    for (int i = 28; i >= 0; i -= 4) {
        serial_write(hex_chars[(value >> i) & 0xF]);
    }
}

static int validate_user_string(const char* path, uint32_t max_len) {
    if (!path) return 0;
    
    uint32_t len = 0;
    while (len < max_len) {
        if (!validate_user_buffer((const void*)(path + len), 1)) {
            return 0;
        }
        
        if (path[len] == '\0') {
            return 1; 
        }
        len++;
    }
    
    return 0;
}

#define VALIDATE_STR(ptr, max_size, msg) \
    if (!validate_user_string((const char*)(ptr), (max_size))) { \
        task_t* task = task_get_current(); \
        uint32_t pid = task ? task->id : 0; \
        serial_puts("[SECURITY ALERT] PID "); \
        serial_puts_num(pid); \
        serial_puts(" killed: " msg "\n"); \
        serial_puts("  String pointer: 0x"); \
        serial_puts_hex((uint32_t)(ptr)); \
        serial_puts("\n"); \
        show_validation_error(msg, pid); \
        if (task) { \
            wm_destroy_windows_by_pid(task->id); \
        } \
        task_exit(); \
        return -1; \
    }

static int syscall_exit(int code) {
    serial_puts("[SYSCALL] Exit with code ");
    serial_puts_num(code);
    serial_puts("\n");
    
    task_exit();
    return 0;
}

static int syscall_serial_write(const char* str, int len) {
    if (!str || len <= 0) return -1;
    if (len > 4096) len = 4096;
    
    VALIDATE_PTR(str, len, "invalid buffer in syscall_write");

    int actual_len = 0;
    for(int i = 0; i < len; i++) {
        if (str[i] == '\0') break; 
        if(str[i] == '\n') {
            serial_write('\r');
            vga_putchar('\n');
        } else {
            serial_write(str[i]);
            vga_putchar(str[i]);
        }
        actual_len++;
    }
    return actual_len;
}

static int syscall_create_window(uint32_t params_ptr) {
    if (!params_ptr) return 0;
    
    VALIDATE_PTR(params_ptr, sizeof(win_params_t), "invalid params_ptr in syscall_create_window");

    win_params_t* p = (win_params_t*)params_ptr;

    if (p->title) {
        VALIDATE_STR(p->title, 128, "invalid title string in syscall_create_window");
    }

    uint8_t user_flags = p->flags;

    if (user_flags & 0x02) {
        user_flags |= 0x08;
    }

    Window* win = wm_create_window(p->title, p->x, p->y, p->width, p->height, user_flags);
    
    if (!win) return 0;

    task_t* task = task_get_current();
    win->owner_pid = task ? task->id : 0;

    win->orig_movable = win->movable;
    win->orig_resizable = win->resizable;

    win->needs_redraw = 1;
    
    if (win->in_taskbar) {
        taskbar_update_window(win);
    }

    return win->id;
}

static int syscall_close_window(uint32_t window_id) {
    Window* win = gui_get_window_by_id(window_id);
    
    if (!win) return -1;
    
    task_t* task = task_get_current();
    uint32_t pid = task ? task->id : 0;
    
    if (win->owner_pid != pid) {
        serial_puts("[SYSCALL] WARNING: Process ");
        serial_puts_num(pid);
        serial_puts(" tried to close window ");
        serial_puts_num(window_id);
        serial_puts(" owned by PID ");
        serial_puts_num(win->owner_pid);
        serial_puts("\n");
        return -2;
    }
    
    wm_close_window(win);
    return 0;
}

static int syscall_set_window_title(uint32_t window_id, const char* title) {
    Window* win = gui_get_window_by_id(window_id);
    
    if (!win) return -1;
    
    task_t* task = task_get_current();
    uint32_t pid = task ? task->id : 0;
    
    if (win->owner_pid != pid) {
        serial_puts("[SYSCALL] WARNING: Process ");
        serial_puts_num(pid);
        serial_puts(" tried to set title of window ");
        serial_puts_num(window_id);
        serial_puts(" owned by PID ");
        serial_puts_num(win->owner_pid);
        serial_puts("\n");
        return -2;
    }
    
    if (!title) return -3;
    
    VALIDATE_STR(title, 128, "invalid title string in syscall_set_window_title");
    
    if (win->title) {
        kfree(win->title);
        win->title = NULL;
    }
    
    uint32_t len = 0;
    while (title[len] && len < 127) len++;
    
    win->title = (char*)kmalloc(len + 1);
    if (!win->title) return -4;
    
    for (uint32_t i = 0; i < len; i++) {
        win->title[i] = title[i];
    }
    win->title[len] = '\0';
    
    if (win->in_taskbar) {
        taskbar_update_window(win);
    }
    
    win->needs_redraw = 1;
    return 0;
}

static int syscall_msleep(uint32_t ms) {
    task_t* task = task_get_current();
    if (!task) return -1;
    if (ms == 0) return 0;

    uint32_t ticks = (ms + 9) / 10; 
    
    task->sleep_ticks = ticks;
    task->state = TASK_STATE_SLEEPING;

    asm volatile("int $0x20"); 

    return 0;
}

static int syscall_create_label(uint32_t params_ptr) {
    if (!params_ptr) return -1;

    VALIDATE_PTR(params_ptr, sizeof(label_params_t), "invalid params_ptr in syscall_create_label");

    label_params_t* p = (label_params_t*)params_ptr;

    Window* win = gui_get_window_by_id(p->window_id);
    if (!win) return -1;

    task_t* task = task_get_current();
    uint32_t pid = task ? task->id : 0;
    
    if (task && win->owner_pid != pid) {
        serial_puts("[SYSCALL] WARNING: PID ");
        serial_puts_num(pid);
        serial_puts(" tried to add label to foreign window!\n");
        return -2;
    }

    if (!p->text) return -3;
    
    VALIDATE_STR(p->text, 128, "invalid text pointer in syscall_create_label");

    uint32_t len = 0;
    while (p->text[len] && len < 127) len++;

    char* kernel_text = (char*)kmalloc(len + 1);
    if (!kernel_text) return -4;

    for (uint32_t i = 0; i < len; i++) {
        kernel_text[i] = p->text[i];
    }
    kernel_text[len] = '\0';

    Widget* lbl = NULL;
    
    if (p->align != 0) {
        lbl = wg_create_label_aligned(win, kernel_text, p->rel_x, p->rel_y, p->align);
    } else {
        lbl = wg_create_label(win, kernel_text, p->rel_x, p->rel_y);
    }

    kfree(kernel_text);

    if (!lbl) return -5;

    win->needs_redraw = 1;
    return lbl->id;
}

int sys_set_widget_text(uint32_t widget_id, const char* user_text) {
    if (!user_text) return -1;

    VALIDATE_STR(user_text, 256, "invalid user_text pointer in sys_set_widget_text");

    Widget* widget = gui_get_widget_by_id(widget_id);
    if (!widget) return -2;

    Window* win = widget->parent_window;
    task_t* task = task_get_current();
    uint32_t pid = task ? task->id : 0;
    
    if (win && task && win->owner_pid != pid) {
        return -3;
    }
    
    uint32_t len = 0;
    while (user_text[len] && len < 255) {
        len++;
    }

    char* kernel_text = (char*)kmalloc(len + 1);
    if (!kernel_text) return -4;

    for (uint32_t i = 0; i < len; i++) {
        kernel_text[i] = user_text[i];
    }
    kernel_text[len] = '\0';
    wg_set_text(widget, kernel_text);
    kfree(kernel_text);
    return 0;
}

void kernel_button_redirect_callback(Widget* widget, void* userdata) {
    event_t ev;
    ev.type = 9;
    ev.target.window_id = widget->parent_window->id;
    ev.target.widget_id = widget->id;
    ev.timestamp = timer_get_ticks();
    
    wm_post_to_window(widget->parent_window, ev);
}

int sys_create_button(button_params_t* u_params) {
    if (!u_params) return -1;
    
    VALIDATE_PTR(u_params, sizeof(button_params_t), "invalid u_params pointer in sys_create_button");
    
    if (u_params->text) {
        VALIDATE_STR(u_params->text, 128, "invalid button text pointer in sys_create_button");
    }
    
    Window* win = gui_get_window_by_id(u_params->window_id);
    if (!win) return -2;
    
    Widget* btn = wg_create_button_aligned(
        win, 
        u_params->text, 
        u_params->rel_x, 
        u_params->rel_y, 
        u_params->rel_width, 
        u_params->rel_height, 
        u_params->align,
        kernel_button_redirect_callback,
        NULL
    );
    
    if (!btn) return -3;
    
    return btn->id;
}

int sys_poll_event(int window_id, event_t* u_event) {
    Window* win = gui_get_window_by_id(window_id);
    if (!win || !u_event) return 0;
    
    task_t* task = task_get_current();
    uint32_t pid = task ? task->id : 0;
    
    if (win->owner_pid != pid) return 0; 
    
    VALIDATE_PTR(u_event, sizeof(event_t), "invalid u_event pointer in sys_poll_event");
    
    asm volatile("cli");
    int result = 0;
    if (win->win_event_count > 0) {
        *u_event = win->win_events[win->win_event_head];
        win->win_event_head = (win->win_event_head + 1) % WIN_EVENT_QUEUE_SIZE;
        win->win_event_count--;
        result = 1;
    }
    return result;
}

static int syscall_power_control(uint32_t action) {
    task_t* task = task_get_current();
    uint32_t pid = task ? task->id : 0;
    
    serial_puts("[POWER] Process ");
    serial_puts_num(pid);
    serial_puts(" invoked UI power control, action: ");
    serial_puts_num(action);
    serial_puts("\n");

    if (is_shutdown_mode_active()) {
        return -4; 
    }

    if (action == POWER_ACTION_SHUTDOWN || action == POWER_ACTION_REBOOT) {
        selected_action = action;
        
        darken_level = 0;
        shutdown_immediate = 0;
        original_window_count = 0;
        
        show_verification_dialog();
        
        shutdown_state = 1; 
        
        return 0;
    } 
    
    return -1;
}

static int syscall_vfs_open(const char* path, int flags) {
    if (!path) return -1;
    
    VALIDATE_STR(path, 256, "invalid path pointer in syscall_vfs_open");

    task_t* task = task_get_current();
    if (!task) return -1;

    int fd = -1;
    for (int i = 0; i < MAX_PROCESS_FILES; i++) {
        if (task->file_table[i] == NULL) {
            fd = i;
            break;
        }
    }
    if (fd == -1) return -2;

    struct vfs_file* file = NULL;
    int ret = vfs_open(path, flags, &file);
    if (ret != 0 || !file) return (ret != 0) ? ret : -3;

    task->file_table[fd] = file;
    return fd;
}

static int syscall_vfs_read(int fd, void* user_buf, uint32_t size) {
    if (!user_buf || size == 0) return -1;
    if (fd < 0 || fd >= MAX_PROCESS_FILES) return -2;

    task_t* task = task_get_current();
    if (!task) return -1;

    struct vfs_file* file = task->file_table[fd];
    if (!file) return -3;

    if (file->f_inode && (file->f_inode->i_mode & FS_DIRECTORY)) {
        serial_puts("[SYSCALL] ERROR: Attempt to read directory as file (fd ");
        serial_puts_num(fd);
        serial_puts(")\n");
        return -5;
    }

    VALIDATE_PTR(user_buf, size, "invalid user buffer in syscall_vfs_read");

    asm volatile("cli");
    uint32_t bytes_read = 0;
    int ret = vfs_read(file, user_buf, size, &bytes_read);

    if (ret != 0) return (ret == POZ_EPERM) ? POZ_EPERM : -4;

    return (int)bytes_read;
}

static int syscall_vfs_write(int fd, const void* user_buf, uint32_t size) {
    if (!user_buf || size == 0) return -1;
    if (fd < 0 || fd >= MAX_PROCESS_FILES) return -2;

    task_t* task = task_get_current();
    if (!task) return -1;

    struct vfs_file* file = task->file_table[fd];
    if (!file) return -3;

    if (file->f_inode && (file->f_inode->i_mode & FS_DIRECTORY)) {
        serial_puts("[SYSCALL] ERROR: Attempt to write to directory (fd ");
        serial_puts_num(fd);
        serial_puts(")\n");
        return -5;
    }

    VALIDATE_PTR(user_buf, size, "invalid user buffer in syscall_vfs_write");

    asm volatile("cli");
    uint32_t bytes_written = 0;
    int ret = vfs_write(file, user_buf, size, &bytes_written);

    if (ret != 0) return (ret == POZ_EPERM) ? POZ_EPERM : -4;

    return (int)bytes_written;
}

static int syscall_vfs_close(int fd) {
    if (fd < 0 || fd >= MAX_PROCESS_FILES) return -2;
    
    task_t* task = task_get_current();
    if (!task) return -1;
    
    struct vfs_file* file = task->file_table[fd];
    if (!file) return -3;
    
    asm volatile("cli");
    vfs_close(file);
    
    task->file_table[fd] = NULL;
    return 0;
}

static int syscall_show_notif(uint32_t type, const char* title, const char* message) {
    if (type > NOTIF_ERROR) {
        return -1;
    }

    if (!title || !message) return -2;

    VALIDATE_STR(title, NOTIF_MAX_TITLE, "invalid title string in syscall_show_notif");
    VALIDATE_STR(message, NOTIF_MAX_MSG, "invalid message string in syscall_show_notif");

    switch (type) {
        case NOTIF_INFO:
            notif_info(title, message);
            break;
        case NOTIF_WARNING:
            notif_warning(title, message);
            break;
        case NOTIF_ERROR:
            notif_error(title, message);
            break;
        default:
            return -1;
    }

    return 0;
}

static int syscall_enable_canvas(uint32_t window_id) {
    Window* win = gui_get_window_by_id(window_id);
    if (!win) return -1;
    
    task_t* task = task_get_current();
    uint32_t pid = task ? task->id : 0;
    
    if (win->owner_pid != pid) return -2;
    if (win->canvas_enabled) return 0;
    
    uint32_t cw = win->width;
    uint32_t ch = win->height - win->title_height;
    win->canvas_capacity = cw * ch;
    
    win->canvas_back = (uint32_t*)kmalloc(win->canvas_capacity * sizeof(uint32_t));
    if (!win->canvas_back) return -5;
    
    win->canvas_front = (uint32_t*)kmalloc(win->canvas_capacity * sizeof(uint32_t));
    if (!win->canvas_front) {
        kfree(win->canvas_back);
        win->canvas_back = NULL;
        return -5;
    }
    
    win->canvas_width = cw;
    win->canvas_height = ch;
    
    for (uint32_t i = 0; i < win->canvas_capacity; i++) {
        win->canvas_back[i] = 0x00000000;
        win->canvas_front[i] = 0x00000000;
    }
    
    win->canvas_enabled = 1;
    win->canvas_swap_pending = 0;
    
    return 0;
}

static int syscall_disable_canvas(uint32_t window_id) {
    Window* win = gui_get_window_by_id(window_id);
    if (!win) return -1;
    
    task_t* task = task_get_current();
    uint32_t pid = task ? task->id : 0;
    
    if (win->owner_pid != pid) return -2;
    if (!win->canvas_enabled) return 0;
    
    if (win->canvas_back) {
        kfree(win->canvas_back);
        win->canvas_back = NULL;
    }
    if (win->canvas_front) {
        kfree(win->canvas_front);
        win->canvas_front = NULL;
    }
    
    win->canvas_width = 0;
    win->canvas_height = 0;
    win->canvas_capacity = 0;
    win->canvas_enabled = 0;
    win->canvas_swap_pending = 0;
    
    return 0;
}

static int syscall_draw_pixel(uint32_t window_id, uint32_t xy_packed, uint32_t color) {
    int x = (xy_packed >> 16) & 0xFFFF;
    int y = xy_packed & 0xFFFF;
    
    Window* win = gui_get_window_by_id(window_id);
    if (!win) return -1;
    
    task_t* task = task_get_current();
    uint32_t pid = task ? task->id : 0;
    
    if (win->owner_pid != pid) return -2;
    if (!win->canvas_enabled || !win->canvas_back) return -3;
    
    if (x < 0 || x >= (int32_t)win->canvas_width || 
        y < 0 || y >= (int32_t)win->canvas_height) return -4;
    
    win->canvas_back[y * win->canvas_width + x] = color;
    
    return 0;
}

static int syscall_draw_rect(uint32_t window_id, uint32_t packed, uint32_t color) {
    int x = packed & 0xFF;
    int y = (packed >> 8) & 0xFF;
    int w = (packed >> 16) & 0xFF;
    int h = (packed >> 24) & 0xFF;
    
    Window* win = gui_get_window_by_id(window_id);
    if (!win) return -1;
    
    task_t* task = task_get_current();
    uint32_t pid = task ? task->id : 0;
    
    if (win->owner_pid != pid) return -2;
    if (!win->canvas_enabled || !win->canvas_back) return -3;
    
    int start_x = (x < 0) ? 0 : x;
    int start_y = (y < 0) ? 0 : y;
    int end_x = (x + w > win->canvas_width) ? win->canvas_width : x + w;
    int end_y = (y + h > win->canvas_height) ? win->canvas_height : y + h;
    
    if (start_x >= end_x || start_y >= end_y) return -4;
    
    for (int row = start_y; row < end_y; row++) {
        uint32_t* row_ptr = win->canvas_back + row * win->canvas_width + start_x;
        for (int col = start_x; col < end_x; col++) {
            row_ptr[col - start_x] = color;
        }
    }
    
    return 0;
}

static int syscall_canvas_fill(uint32_t window_id, uint32_t color) {
    Window* win = gui_get_window_by_id(window_id);
    if (!win) return -1;
    
    task_t* task = task_get_current();
    uint32_t pid = task ? task->id : 0;
    
    if (win->owner_pid != pid) return -2;
    if (!win->canvas_enabled || !win->canvas_back) return -3;
    
    uint32_t total_pixels = win->canvas_width * win->canvas_height;
    for (uint32_t i = 0; i < total_pixels; i++) {
        win->canvas_back[i] = color;
    }
    
    return 0;
}

static int syscall_flush_window(uint32_t window_id) {
    Window* win = gui_get_window_by_id(window_id);
    if (!win) return -1;
    
    task_t* task = task_get_current();
    uint32_t pid = task ? task->id : 0;
    
    if (win->owner_pid != pid) return -2;
    if (!win->canvas_enabled || !win->canvas_back || !win->canvas_front) return -3;
    
    uint32_t* tmp = win->canvas_front;
    win->canvas_front = win->canvas_back;
    win->canvas_back = tmp;
    
    win->canvas_swap_pending = 1;
    win->needs_redraw = 1;
    
    vesa_mark_dirty(win->x, win->y + win->title_height, 
                    win->width, win->height);
    
    return 0;
}

static int syscall_get_window_info(uint32_t window_id, window_info_t* user_info) {
    if (!user_info) return -1;
    
    VALIDATE_PTR(user_info, sizeof(window_info_t), "invalid user_info pointer in syscall_get_window_info");
    
    Window* win = gui_get_window_by_id(window_id);
    if (!win) return -1;
    
    window_info_t info;
    info.window_id = win->id;
    info.x = win->x;
    info.y = win->y;
    info.width = win->width;
    info.height = win->height;
    info.client_width = win->width;
    info.client_height = win->height - win->title_height;
    info.is_visible = win->visible;
    info.is_minimized = win->minimized;
    info.is_maximized = win->maximized;
    info.is_focused = win->focused;
    info.has_titlebar = win->has_titlebar;
    info.title_height = win->title_height;
    
    asm volatile("cli");
    uint8_t* dst = (uint8_t*)user_info;
    uint8_t* src = (uint8_t*)&info;
    for (uint32_t i = 0; i < sizeof(window_info_t); i++) {
        dst[i] = src[i];
    }
    
    return 0;
}

static int syscall_draw_block_2x2(uint32_t window_id, uint32_t xy_packed, uint32_t color) {
    int x = (xy_packed >> 16) & 0xFFFF;
    int y = xy_packed & 0xFFFF;
    
    Window* win = gui_get_window_by_id(window_id);
    if (!win) return -1;
    
    task_t* task = task_get_current();
    uint32_t pid = task ? task->id : 0;
    
    if (win->owner_pid != pid) return -2;
    if (!win->canvas_enabled || !win->canvas_back) return -3;
    
    if (x < 0 || x + 2 > (int32_t)win->canvas_width || 
        y < 0 || y + 2 > (int32_t)win->canvas_height) return -4;
    
    uint32_t idx = y * win->canvas_width + x;
    win->canvas_back[idx] = color;
    win->canvas_back[idx + 1] = color;
    win->canvas_back[idx + win->canvas_width] = color;
    win->canvas_back[idx + win->canvas_width + 1] = color;
    
    return 0;
}

static int syscall_draw_block_4x4(uint32_t window_id, uint32_t xy_packed, uint32_t color) {
    int x = (xy_packed >> 16) & 0xFFFF;
    int y = xy_packed & 0xFFFF;
    
    Window* win = gui_get_window_by_id(window_id);
    if (!win) return -1;
    
    task_t* task = task_get_current();
    uint32_t pid = task ? task->id : 0;
    
    if (win->owner_pid != pid) return -2;
    if (!win->canvas_enabled || !win->canvas_back) return -3;
    
    if (x < 0 || x + 4 > (int32_t)win->canvas_width || 
        y < 0 || y + 4 > (int32_t)win->canvas_height) return -4;
    
    for (int dy = 0; dy < 4; dy++) {
        uint32_t* row = win->canvas_back + (y + dy) * win->canvas_width + x;
        for (int dx = 0; dx < 4; dx++) {
            row[dx] = color;
        }
    }
    
    return 0;
}

static int syscall_draw_block_8x8(uint32_t window_id, uint32_t xy_packed, uint32_t color) {
    int x = (xy_packed >> 16) & 0xFFFF;
    int y = xy_packed & 0xFFFF;
    
    Window* win = gui_get_window_by_id(window_id);
    if (!win) return -1;
    
    task_t* task = task_get_current();
    uint32_t pid = task ? task->id : 0;
    
    if (win->owner_pid != pid) return -2;
    if (!win->canvas_enabled || !win->canvas_back) return -3;
    
    if (x < 0 || x + 8 > (int32_t)win->canvas_width || 
        y < 0 || y + 8 > (int32_t)win->canvas_height) return -4;
    
    for (int dy = 0; dy < 8; dy++) {
        uint32_t* row = win->canvas_back + (y + dy) * win->canvas_width + x;
        for (int dx = 0; dx < 8; dx++) {
            row[dx] = color;
        }
    }
    
    return 0;
}

static int syscall_draw_block(uint32_t window_id, uint32_t params_packed, uint32_t color) {
    int x = params_packed & 0xFF;
    int y = (params_packed >> 8) & 0xFF;
    int w = (params_packed >> 16) & 0xFF;
    int h = (params_packed >> 24) & 0xFF;
    
    if (w == 0 || h == 0) return 0;
    if (w > 16 || h > 16) return -5;
    
    Window* win = gui_get_window_by_id(window_id);
    if (!win) return -1;
    
    task_t* task = task_get_current();
    uint32_t pid = task ? task->id : 0;
    
    if (win->owner_pid != pid) return -2;
    if (!win->canvas_enabled || !win->canvas_back) return -3;
    
    if (x < 0 || x + w > (int32_t)win->canvas_width || 
        y < 0 || y + h > (int32_t)win->canvas_height) return -4;
    
    for (int dy = 0; dy < h; dy++) {
        uint32_t* row = win->canvas_back + (y + dy) * win->canvas_width + x;
        for (int dx = 0; dx < w; dx++) {
            row[dx] = color;
        }
    }
    
    return 0;
}

static int syscall_enable_input(uint32_t window_id, uint8_t enable) {
    Window* win = gui_get_window_by_id(window_id);
    if (!win) return -1;
    
    task_t* task = task_get_current();
    uint32_t pid = task ? task->id : 0;
    
    if (win->owner_pid != pid) return -2;
    win->input_enabled = enable ? 1 : 0;
    return 0;
}

static int syscall_poll_input(uint32_t window_id, input_event_t* user_event) {
    Window* win = gui_get_window_by_id(window_id);
    if (!win || !user_event) return 0;
    
    task_t* task = task_get_current();
    uint32_t pid = task ? task->id : 0;
    
    if (win->owner_pid != pid) return -1;
    
    VALIDATE_PTR(user_event, sizeof(input_event_t), "invalid user_event pointer");
    
    asm volatile("cli");
    int result = 0;
    if (win->input_count > 0) {
        *user_event = win->input_queue[win->input_head];
        win->input_head = (win->input_head + 1) % 128;
        win->input_count--;
        result = 1;
    }
    return result;
}

static int syscall_wait_input(uint32_t window_id, input_event_t* user_event, uint32_t timeout_ms) {
    Window* win = gui_get_window_by_id(window_id);
    if (!win || !user_event) return -1;
    
    task_t* task = task_get_current();
    uint32_t pid = task ? task->id : 0;
    
    if (win->owner_pid != pid) return -2;
    
    VALIDATE_PTR(user_event, sizeof(input_event_t), "invalid user_event pointer");
    
    uint32_t start_ticks = timer_get_ticks();
    uint32_t timeout_ticks = timeout_ms / 10;
    
    while (1) {
        asm volatile("cli");
        if (win->input_count > 0) {
            *user_event = win->input_queue[win->input_head];
            win->input_head = (win->input_head + 1) % 128;
            win->input_count--;
            return 1;
        }
        
        if (timeout_ms > 0) {
            uint32_t current_ticks = timer_get_ticks();
            if (current_ticks - start_ticks >= timeout_ticks) {
                return 0;
            }
        }
        
        asm volatile("hlt");
    }
}

static int syscall_vfs_stat(const char* path, vfs_stat_t* user_stat) {
    if (!path || !user_stat) return -1;
    
    VALIDATE_STR(path, 256, "invalid path in vfs_stat");
    VALIDATE_PTR(user_stat, sizeof(vfs_stat_t), "invalid stat buffer");
    
    struct vfs_inode* inode;
    if (vfs_stat(path, &inode) != 0) {
        return -2;
    }
    
    vfs_stat_t stat;
    stat.st_ino = inode->i_ino;
    stat.st_mode = inode->i_mode;
    stat.st_nlink = inode->i_nlink;
    stat.st_atime = inode->i_atime;
    stat.st_mtime = inode->i_mtime;
    stat.st_ctime = inode->i_ctime;
    
    if (inode->i_mode & FS_DIRECTORY) {
        stat.st_size = 0;
        stat.st_type = FS_DIRECTORY;
    } else {
        stat.st_size = inode->i_size;
        stat.st_type = FS_FILE;
    }
    
    asm volatile("cli");
    memcpy(user_stat, &stat, sizeof(vfs_stat_t));
    
    return 0;
}

static int syscall_vfs_lseek(int fd, uint32_t offset, int whence) {
    if (fd < 0 || fd >= MAX_PROCESS_FILES) return -2;

    task_t* task = task_get_current();
    if (!task) return -1;

    struct vfs_file* file = task->file_table[fd];
    if (!file) return -3;
    
    return vfs_lseek(file, offset, whence);
}

static int syscall_vfs_readdir(int fd, user_dirent_t* user_dirent) {
    if (!user_dirent) return -1;
    if (fd < 0 || fd >= MAX_PROCESS_FILES) return -2;

    task_t* task = task_get_current();
    if (!task) return -1;

    struct vfs_file* file = task->file_table[fd];
    if (!file) return -3;
    if (!(file->f_flags & FS_O_DIRECTORY)) return -4;
    
    VALIDATE_PTR(user_dirent, sizeof(user_dirent_t), "invalid dirent buffer");
    
    struct vfs_dirent dirent;
    uint32_t bytes_read;
    
    int rd = vfs_readdir(file, &dirent, &bytes_read);
    if (rd == POZ_EPERM) return POZ_EPERM;
    if (rd != 0 || bytes_read == 0) {
        return 0;
    }
    
    asm volatile("cli");
    user_dirent->d_ino = dirent.d_ino;
    user_dirent->d_type = dirent.d_type;
    user_dirent->d_namelen = dirent.d_namelen;
    
    uint32_t name_len = dirent.d_namelen;
    if (name_len > 255) name_len = 255;
    for (uint32_t i = 0; i < name_len; i++) {
        user_dirent->d_name[i] = dirent.d_name[i];
    }
    user_dirent->d_name[name_len] = '\0';
    
    return 1;
}

static int syscall_vfs_mkdir(const char* path, uint32_t mode) {
    if (!path) return -1;
    VALIDATE_STR(path, 256, "invalid path in mkdir");
    return vfs_mkdir(path, mode | FS_DIRECTORY);
}

static int syscall_vfs_rmdir(const char* path) {
    if (!path) return -1;
    VALIDATE_STR(path, 256, "invalid path in rmdir");   
    return vfs_rmdir(path);
}

static int syscall_vfs_unlink(const char* path) {
    if (!path) return -1;
    VALIDATE_STR(path, 256, "invalid path in unlink");
    return vfs_unlink(path);
}

static int syscall_vfs_rename(const char* old_path, const char* new_path) {
    if (!old_path || !new_path) return -1;
    VALIDATE_STR(old_path, 256, "invalid old path in rename");
    VALIDATE_STR(new_path, 256, "invalid new path in rename");
    return vfs_rename(old_path, new_path);
}

static int syscall_vfs_chdir(const char* path) {
    if (!path) return -1;
    VALIDATE_STR(path, 256, "invalid path in chdir");
    
    task_t* task = task_get_current();
    if (!task) return -1;
    
    struct vfs_inode* inode;
    if (vfs_stat(path, &inode) != 0) return -2;
    if (!(inode->i_mode & FS_DIRECTORY)) return -3;

    if (can_access(inode, task_get_uid(), task_get_gid(), ACCESS_EXEC) != 0) {
        return POZ_EPERM;
    }
    
    strncpy(task->cwd, path, 255);
    task->cwd[255] = '\0';
    
    return 0;
}

static int syscall_vfs_getcwd(char* user_buf, uint32_t size) {
    if (!user_buf) return -1;
    if (size < 2) return -2;
    
    VALIDATE_PTR(user_buf, size, "invalid buffer in getcwd");
    
    task_t* task = task_get_current();
    if (!task) return -1;
    
    uint32_t len = strlen(task->cwd) + 1;
    if (len > size) return -3;
    
    asm volatile("cli");
    strncpy(user_buf, task->cwd, size);
    return len;
}

static int syscall_proc_exec(const char* path) {
    if (!path) return -1;
    
    VALIDATE_STR(path, 256, "invalid exec path");
    
    task_t* current_task = task_get_current();
    if (!current_task) {
        serial_puts("[PROC_EXEC] No current task!\n");
        return -1;
    }

    if (current_task->id == 0) {
        serial_puts("[SYS_PROC_EXEC] Kernel cannot be replaced!\n");
        notif_error("Security Alert", "User process attempted to replace kernel!");
        return -5;
    }
    
    uint32_t old_pid = current_task->id;
    
    serial_puts("[PROC_EXEC] Process ");
    serial_puts_num(old_pid);
    serial_puts(" executing: ");
    serial_puts(path);
    serial_puts("\n");
    
    wm_destroy_windows_by_pid(old_pid);
    
    int new_pid = elf_load(path);
    
    if (new_pid <= 0) {
        serial_puts("[PROC_EXEC] Failed to load: ");
        serial_puts(path);
        serial_puts("\n");
        return -1;
    }
    
    task_exit();
    
    return 0;
}

static int syscall_proc_create(const char* path) {
    if (!path) return -1;
    
    VALIDATE_STR(path, 256, "invalid spawn path");
    
    task_t* current_task = task_get_current();
    if (!current_task) {
        serial_puts("[PROC_CREATE] No current task!\n");
        return -1;
    }
    
    serial_puts("[PROC_CREATE] Process ");
    serial_puts_num(current_task->id);
    serial_puts(" spawning: ");
    serial_puts(path);
    serial_puts("\n");
    
    int new_pid = elf_load(path);
    
    if (new_pid <= 0) {
        serial_puts("[PROC_CREATE] Failed to spawn: ");
        serial_puts(path);
        serial_puts("\n");
        return -1;
    }
    
    return new_pid;
}

static int syscall_get_pid(void) {
    task_t* task = task_get_current();
    if (!task) {
        serial_puts("[SYS_PROC_GET_PID] No current task!\n");
        return -1;
    }
    
    return task->id;
}

static int syscall_kill(int pid) {
    if (pid <= 0) {
        serial_puts("[SYS_PROC_KILL] Invalid PID: ");
        serial_puts_num(pid);
        serial_puts("\n");
        return -1;
    }

    if (pid == 0) {
        serial_puts("[SYS_PROC_KILL] Attempt to kill kernel (PID 0) blocked!\n");
        notif_error("Security Alert", "User process attempted to kill kernel!");
        return -4;
    }
    
    task_t* current = task_get_current();
    if (!current) {
        serial_puts("[SYS_PROC_KILL] kill: No current task!\n");
        return -1;
    }
    
    if (pid == current->id) {
        serial_puts("[SYS_PROC_KILL] kill: Cannot kill self with this syscall!\n");
        return -2;
    }
    
    serial_puts("[SYS_PROC_KILL] kill: Process ");
    serial_puts_num(current->id);
    serial_puts(" killing PID ");
    serial_puts_num(pid);
    serial_puts("\n");
    
    task_t* curr = task_list_head;
    int found = 0;
    do {
        if (curr->id == pid && curr->state != TASK_STATE_DEAD) {
            found = 1;
            break;
        }
        curr = curr->next;
    } while (curr != task_list_head);
    
    if (!found) {
        serial_puts("[SYS_PROC_KILL] Process with PID ");
        serial_puts_num(pid);
        serial_puts(" not found or already dead\n");
        return -3;
    }

    uint32_t caller_uid = task_get_uid();
    if (caller_uid != 0 && caller_uid != 1000) {
        task_t* victim = task_list_head;
        int victim_uid = -1;
        do {
            if (victim->id == pid) { victim_uid = (int)victim->uid; break; }
            victim = victim->next;
        } while (victim != task_list_head);
        if (victim_uid < 0 || (uint32_t)victim_uid != caller_uid) {
            return -6;
        }
    }
    
    task_kill_by_pid(pid);
    
    return 0;
}

static int syscall_vfs_free_inode(uint32_t ino) {
    task_t* task = task_get_current();
    uint32_t pid = task ? task->id : 0;
    
    if (ino == 0) {
        serial_puts("[SYSCALL] ERROR: Cannot free root inode (0)\n");
        return -1;
    }
    
    struct vfs_inode* inode = vfs_find_inode(ino);
    if (!inode) {
        serial_puts("[SYSCALL] Inode not found: ");
        serial_puts_num(ino);
        serial_puts("\n");
        return -2;
    }
    
    if (vfs_is_inode_in_use(ino, pid)) {
        serial_puts("[SYSCALL] Inode is in use by another process\n");
        return -3;
    }
    
    if (task) {
        for (int i = 0; i < MAX_PROCESS_FILES; i++) {
            if (task->file_table[i] && task->file_table[i]->f_inode == inode) {
                vfs_close(task->file_table[i]);
                task->file_table[i] = NULL;
            }
        }
    }
    
    vfs_free_inode(inode);
    
    return 0;
}

static int syscall_disk_get_count(void) {
    return disk_get_count();
}

static int syscall_disk_get_info(uint32_t index, disk_info_t* user_info) {
    if (!user_info) return -1;
    VALIDATE_PTR(user_info, sizeof(disk_info_t), "invalid disk_info buffer");

    disk_t* d = disk_get(index);
    if (!d) return -2;

    disk_info_t info;
    memset(&info, 0, sizeof(info));
    info.id              = d->id;
    info.type            = d->type;
    info.sectors_lo      = (uint32_t)(d->sectors & 0xFFFFFFFF);
    info.sectors_hi      = (uint32_t)(d->sectors >> 32);
    info.sector_size     = d->sector_size;
    info.partition_count = d->partition_count;
    info.is_removable    = (d->type == DISK_TYPE_ATAPI) ? 1 : 0;
    info.has_media       = (d->sectors > 0) ? 1 : 0;

    for (int i = 0; i < 40; i++) info.model[i] = d->model[i];
    info.model[40] = '\0';
    for (int i = 0; i < 20; i++) info.serial[i] = d->serial[i];
    info.serial[20] = '\0';

    asm volatile("cli");
    memcpy(user_info, &info, sizeof(disk_info_t));
    return 0;
}

static int syscall_disk_get_part(uint32_t disk_index, uint32_t part_index, disk_part_info_t* user_info) {
    if (!user_info) return -1;
    VALIDATE_PTR(user_info, sizeof(disk_part_info_t), "invalid part_info buffer");

    disk_t* d = disk_get(disk_index);
    if (!d) return -2;
    if ((int)part_index >= d->partition_count) return -3;

    disk_part_info_t info;
    memset(&info, 0, sizeof(info));
    info.index        = part_index;
    info.type         = d->partitions[part_index].type;
    info.start_lba    = d->partitions[part_index].start_lba;
    info.sector_count = d->partitions[part_index].sector_count;
    info.bootable     = d->partitions[part_index].bootable ? 1 : 0;

    asm volatile("cli");
    memcpy(user_info, &info, sizeof(disk_part_info_t));
    return 0;
}

static int syscall_mount(const char* device, const char* mountpoint, const char* fstype) {
    if (!device || !mountpoint || !fstype) return -1;

    VALIDATE_STR(device, 32, "invalid device in mount");
    VALIDATE_STR(mountpoint, 128, "invalid mountpoint in mount");
    VALIDATE_STR(fstype, 16, "invalid fstype in mount");

    return vfs_mount(device, mountpoint, fstype);
}

static int syscall_umount(const char* mountpoint) {
    if (!mountpoint) return -1;
    VALIDATE_STR(mountpoint, 128, "invalid mountpoint in umount");
    return vfs_umount(mountpoint);
}

static int syscall_mount_list(uint32_t index, mount_info_t* user_info) {
    if (!user_info) return -1;
    VALIDATE_PTR(user_info, sizeof(mount_info_t), "invalid mount_info buffer");
    
    asm volatile("cli");
    int ret = vfs_get_mount_info(index, user_info);
    return ret;
}

static int syscall_get_ticks(void) {
    return (int)timer_get_ticks();
}

static int syscall_get_time(rtc_datetime_t* user_time) {
    if (!user_time) return -1;
    VALIDATE_PTR(user_time, sizeof(rtc_datetime_t), "invalid time buffer in syscall_get_time");
    
    rtc_datetime_t t;
    cmos_read_datetime(&t);
    
    asm volatile("cli");
    memcpy(user_time, &t, sizeof(rtc_datetime_t));
    return 0;
}

static int syscall_random(void) {
    static uint32_t seed = 0;
    
    uint32_t t = timer_get_ticks();
    task_t* task = task_get_current();
    uint32_t pid = task ? task->id : 0;
    uint32_t addr = (uint32_t)&seed;
    
    if (seed == 0) {
        seed = t ^ (pid << 16) ^ addr ^ 0xDEADBEEF;
        if (seed == 0) seed = 0x12345678;
    }
    
    seed ^= seed << 13;
    seed ^= seed >> 17;
    seed ^= seed << 5;
    
    return (int)(seed & 0x7FFFFFFF);
}

static int syscall_get_mouse_pos(void) {
    int32_t x = 0, y = 0;
    mouse_get_position(&x, &y);
    
    uint32_t packed = ((uint32_t)(x & 0xFFFF)) | (((uint32_t)(y & 0xFFFF)) << 16);
    return (int)packed;
}

static int syscall_get_username(char* user_buf, uint32_t size) {
    if (!user_buf) return -1;
    if (size < 2) return -2;
    
    VALIDATE_PTR(user_buf, size, "invalid username buffer");
    
    const char* username = task_get_username();
    if (!username) username = "root";
    
    uint32_t len = 0;
    while (username[len] && len < size - 1) len++;
    
    asm volatile("cli");
    for (uint32_t i = 0; i < len; i++) {
        user_buf[i] = username[i];
    }
    user_buf[len] = '\0';
    
    return (int)len;
}

static int syscall_get_uid(void) {
    return (int)task_get_uid();
}

static int syscall_input_get_key_state(void) {
    return (int)keyboard_get_modifiers();
}

static int syscall_proc_list(uint32_t index, proc_info_t* user_info) {
    if (!user_info) return -1;
    VALIDATE_PTR(user_info, sizeof(proc_info_t), "invalid proc_info buffer");
    
    if (!task_list_head) return -2;
    
    task_t* curr = task_list_head;
    uint32_t i = 0;
    
    do {
        if (i == index) {
            proc_info_t info;
            memset(&info, 0, sizeof(info));
            info.pid = curr->id;
            info.state = curr->state;
            info.uid = curr->uid;
            info.gid = curr->gid;
            
            int n = 0;
            while (curr->username[n] && n < 31) { info.username[n] = curr->username[n]; n++; }
            info.username[n] = '\0';
            
            n = 0;
            while (curr->cwd[n] && n < 255) { info.cwd[n] = curr->cwd[n]; n++; }
            info.cwd[n] = '\0';
            
            asm volatile("cli");
            memcpy(user_info, &info, sizeof(proc_info_t));
            return 0;
        }
        i++;
        curr = curr->next;
    } while (curr != task_list_head);
    
    return -1;
}

static int syscall_mem_get_stats(mem_stats_t* user_stats) {
    if (!user_stats) return -1;
    VALIDATE_PTR(user_stats, sizeof(mem_stats_t), "invalid mem_stats buffer");
    
    memory_info_t m = get_memory_info();
    
    mem_stats_t s;
    memset(&s, 0, sizeof(s));
    s.total_memory     = m.total_memory;
    s.available_memory = m.available_memory;
    s.dma_memory       = m.dma_memory;
    s.largest_block    = m.largest_block;
    s.heap_size        = m.heap_size;
    s.heap_used        = m.heap_used;
    s.heap_free        = m.heap_free;
    s.fragmentation    = m.fragmentation;
    
    asm volatile("cli");
    memcpy(user_stats, &s, sizeof(mem_stats_t));
    return 0;
}

static int syscall_vfs_get_fs_stat(uint32_t index, vfs_sb_info_t* user_info) {
    if (!user_info) return -1;
    VALIDATE_PTR(user_info, sizeof(vfs_sb_info_t), "invalid fs_stat buffer");
    
    asm volatile("cli");
    int ret = vfs_get_sb_info(index, user_info);
    return ret;
}

static int syscall_pci_enum(uint32_t index, pci_device_info_t* user_info) {
    if (!user_info) return -1;
    VALIDATE_PTR(user_info, sizeof(pci_device_info_t), "invalid pci_info buffer");
    
    uint32_t found = 0;
    for (uint16_t bus = 0; bus < 256; bus++) {
        for (uint8_t dev = 0; dev < 32; dev++) {
            for (uint8_t func = 0; func < 8; func++) {
                uint16_t vendor = pci_read16(bus, dev, func, 0);
                if (vendor == 0xFFFF) {
                    if (func == 0) break;
                    continue;
                }
                
                if (found == index) {
                    pci_device_info_t info;
                    memset(&info, 0, sizeof(info));
                    info.bus = (uint8_t)bus;
                    info.device = dev;
                    info.func = func;
                    info.vendor_id = vendor;
                    info.device_id = pci_read16(bus, dev, func, 2);
                    info.revision = pci_read8(bus, dev, func, 8);
                    info.prog_if = pci_read8(bus, dev, func, 9);
                    info.subclass = pci_read8(bus, dev, func, 10);
                    info.class_code = pci_read8(bus, dev, func, 11);
                    
                    asm volatile("cli");
                    memcpy(user_info, &info, sizeof(pci_device_info_t));
                    return 0;
                }
                found++;
            }
        }
    }
    return -1;
}

static int syscall_device_list(uint32_t index, device_info_t* user_info) {
    if (!user_info) return -1;
    VALIDATE_PTR(user_info, sizeof(device_info_t), "invalid device_info buffer");
    
    hw_device_t* dev = scanner_get_device_list();
    uint32_t i = 0;
    
    while (dev) {
        if (i == index) {
            device_info_t info;
            memset(&info, 0, sizeof(info));
            info.bus = dev->bus;
            info.type = dev->type;
            info.status = dev->status;
            info.instance_id = dev->instance_id;
            
            int n = 0;
            while (dev->name[n] && n < 63) { info.name[n] = dev->name[n]; n++; }
            info.name[n] = '\0';
            
            n = 0;
            while (dev->description[n] && n < 127) { info.description[n] = dev->description[n]; n++; }
            info.description[n] = '\0';
            
            if (dev->bus == BUS_PCI) {
                info.vendor_id = dev->pci.vendor_id;
                info.device_id = dev->pci.device_id;
                info.irq = dev->pci.interrupt_line;
            }
            
            asm volatile("cli");
            memcpy(user_info, &info, sizeof(device_info_t));
            return 0;
        }
        i++;
        dev = dev->next;
    }
    return -1;
}

static int syscall_device_get_info(uint32_t index, device_info_t* user_info) {
    return syscall_device_list(index, user_info);
}

static int syscall_set_clipboard(const void* user_data, uint32_t size) {
    if (size > CLIPBOARD_MAX_SIZE) return -2;
    if (size == 0) {
        clipboard_clear();
        return 0;
    }
    if (!user_data) return -1;
    
    VALIDATE_PTR(user_data, size, "invalid clipboard buffer");
    
    return clipboard_set(user_data, size);
}

static int syscall_get_clipboard(void* user_buf, uint32_t max_size) {
    if (!user_buf || max_size == 0) return -1;
    
    VALIDATE_PTR(user_buf, max_size, "invalid clipboard buffer");
    
    return clipboard_get(user_buf, max_size);
}

static int syscall_clipboard_size(void) {
    return (int)clipboard_size();
}

static int syscall_cpu_info(cpu_info_t* user_info) {
    if (!user_info) return -1;
    VALIDATE_PTR(user_info, sizeof(cpu_info_t), "invalid cpu_info buffer");

    cpu_info_t info;
    memset(&info, 0, sizeof(info));

    cpu_id_info_t k;
    cpu_id_query(&k);

    for (int i = 0; i < 16; i++) info.vendor[i] = k.vendor[i];
    for (int i = 0; i < 64; i++) info.brand[i]  = k.brand[i];
    for (int i = 0; i < 64; i++) info.name[i]   = k.name[i];

    info.family           = k.family;
    info.model            = k.model;
    info.stepping         = k.stepping;
    info.freq_mhz         = k.freq_mhz;
    info.tsc_khz          = k.tsc_khz;
    info.features_edx     = k.features_edx;
    info.features_ecx     = k.features_ecx;
    info.ext_features_edx = k.ext_features_edx;
    info.ext_features_ecx = k.ext_features_ecx;
    info.has_brand        = k.has_brand;
    info.has_tsc          = k.has_tsc;
    info.has_msr          = k.has_msr;
    info._pad             = 0;

    asm volatile("cli");
    memcpy(user_info, &info, sizeof(cpu_info_t));
    return 0;
}

static int syscall_gui_blit(uint32_t window_id, int32_t x, int32_t y,
                            uint32_t wh_packed, const uint32_t* user_pixels) {
    int32_t w = (wh_packed >> 16) & 0xFFFF;
    int32_t h = wh_packed & 0xFFFF;

    if (w <= 0 || h <= 0) return -1;
    if (!user_pixels) return -1;

    if (w > 4096 || h > 4096) return -2;
    if ((uint64_t)w * (uint64_t)h > 4 * 1024 * 1024) return -2;

    Window* win = gui_get_window_by_id(window_id);
    if (!win) return -3;

    task_t* task = task_get_current();
    uint32_t pid = task ? task->id : 0;
    if (win->owner_pid != pid) return -4;

    if (!win->canvas_enabled || !win->canvas_back) return -5;

    if (x < 0 || y < 0) return -6;
    if (x + w > (int32_t)win->canvas_width) return -6;
    if (y + h > (int32_t)win->canvas_height) return -6;

    uint32_t size_bytes = (uint32_t)w * (uint32_t)h * sizeof(uint32_t);
    VALIDATE_PTR(user_pixels, size_bytes, "invalid blit buffer");

    asm volatile("cli");

    for (int32_t row = 0; row < h; row++) {
        uint32_t* dst = win->canvas_back + (y + row) * win->canvas_width + x;
        const uint32_t* src = user_pixels + row * w;

        uint32_t count = (uint32_t)w;
        __asm__ volatile(
            "rep movsl"
            : "+D"(dst), "+S"(src), "+c"(count)
            :
            : "memory"
        );
    }

    return 0;
}

static int syscall_brk(uint32_t new_brk) {
    task_t* task = task_get_current();
    if (!task) return -1;
    if (task->brk_max == 0) return -1;
    
    if (new_brk == 0) return (int)task->brk_end;
    if (new_brk < task->brk_start) return -1;
    if (new_brk > task->brk_max) return -1;
    
    uint32_t old_brk = task->brk_end;
    
    if (new_brk > old_brk) {
        uint32_t start_page = old_brk & ~(PAGE_SIZE - 1);
        uint32_t end_page = new_brk & ~(PAGE_SIZE - 1);
        
        asm volatile("cli");
        
        page_directory_t* dir = (page_directory_t*)task->page_directory;
        
        for (uint32_t vaddr = start_page; vaddr <= end_page; vaddr += PAGE_SIZE) {
            uint32_t dir_idx = vaddr / PAGE_SIZE / 1024;
            uint32_t table_idx = (vaddr / PAGE_SIZE) % 1024;
            
            if (dir->entries[dir_idx] & PAGE_PRESENT) {
                page_table_t* table = (page_table_t*)(dir->entries[dir_idx] & 0xFFFFF000);
                if (table->entries[table_idx] & PAGE_PRESENT) {
                    continue;
                }
            }
            
            uint32_t phys = alloc_frame();
            if (!phys) {
                task->brk_end = vaddr;
                return -1;
            }
            memset((void*)phys, 0, PAGE_SIZE);
            
            if (!(dir->entries[dir_idx] & PAGE_PRESENT)) {
                page_table_t* new_table = (page_table_t*)kmalloc_aligned(sizeof(page_table_t), PAGE_SIZE);
                if (!new_table) {
                    free_frame(phys);
                    task->brk_end = vaddr;
                    return -1;
                }
                memset(new_table, 0, sizeof(page_table_t));
                dir->entries[dir_idx] = (uint32_t)new_table | PAGE_PRESENT | PAGE_WRITABLE | PAGE_USER;
            }
            
            page_table_t* table = (page_table_t*)(dir->entries[dir_idx] & 0xFFFFF000);
            table->entries[table_idx] = phys | PAGE_PRESENT | PAGE_WRITABLE | PAGE_USER;
        }
    }
    
    task->brk_end = new_brk;
    return (int)new_brk;
}

static int syscall_get_tsc_lo(void) {
    return (int)(timer_get_tsc() & 0xFFFFFFFF);
}

static int syscall_get_tsc_hi(void) {
    return (int)((timer_get_tsc() >> 32) & 0xFFFFFFFF);
}

static int syscall_get_tsc_freq(void) {
    return (int)timer_get_tsc_freq();
}

static int syscall_msleep_us(uint32_t us) {
    if (us == 0) return 0;

    if (us >= 10000) {
        uint32_t ms = us / 1000;
        if (ms == 0) ms = 1;
        return syscall_msleep(ms);
    }

    timer_sleep_us(us);
    return 0;
}

static int syscall_proc_create_args(const char* path, int argc, const char** argv) {
    if (!path) return -1;

    VALIDATE_STR(path, 256, "invalid spawn path");

    task_t* current_task = task_get_current();
    if (!current_task) {
        serial_puts("[PROC_CREATE_ARGS] No current task!\n");
        return -1;
    }

    if (argc < 0) argc = 0;
    if (argc > 32) argc = 32;

    static char kargv_buf[32][256];
    static const char* kargv_ptr[33];

    int kargc = 0;

    if (argc > 0 && argv != NULL) {
        VALIDATE_PTR(argv, (uint32_t)(sizeof(uint32_t) * argc), "invalid argv array");

        for (int i = 0; i < argc; i++) {
            uint32_t user_arg;
            memcpy(&user_arg, (uint8_t*)argv + i * sizeof(uint32_t), sizeof(uint32_t));

            if (user_arg == 0) break;

            const char* arg = (const char*)user_arg;
            VALIDATE_STR(arg, 256, "invalid argv[i]");

            int len = 0;
            while (arg[len] && len < 255) {
                kargv_buf[i][len] = arg[len];
                len++;
            }
            kargv_buf[i][len] = '\0';
            kargv_ptr[i] = kargv_buf[i];
            kargc++;
        }
    }
    kargv_ptr[kargc] = NULL;

    serial_puts("[PROC_CREATE_ARGS] Process ");
    serial_puts_num(current_task->id);
    serial_puts(" spawning: ");
    serial_puts(path);
    if (kargc > 0) {
        serial_puts(" with ");
        serial_puts_num(kargc);
        serial_puts(" args");
    }
    serial_puts("\n");

    int new_pid = elf_load_with_args(path, kargc, kargv_ptr);

    if (new_pid <= 0) {
        serial_puts("[PROC_CREATE_ARGS] Failed to spawn: ");
        serial_puts(path);
        serial_puts("\n");
        return -1;
    }

    return new_pid;
}

static int syscall_fs_watch_add(const char* path, int window_id) {
    if (!path) return -1;

    VALIDATE_STR(path, 256, "invalid path in fs_watch_add");

    uint32_t out_id = 0;
    int ret = fs_watch_add(path, (uint32_t)window_id, &out_id);
    if (ret != 0) return ret;

    return (int)out_id;
}

static int syscall_fs_watch_remove(int watch_id) {
    if (watch_id <= 0) return -1;
    return fs_watch_remove((uint32_t)watch_id);
}

static int syscall_audio_open(uint32_t rate, uint8_t channels, uint8_t bits) {
    task_t* task = task_get_current();
    if (!task) return -1;
    return audio_open(rate, channels, bits);
}

static int syscall_audio_write(int handle, const void* user_buf, uint32_t size) {
    task_t* task = task_get_current();
    if (!task) return -1;
    if (!user_buf || size == 0) return -1;
    if (size > 65536) size = 65536;
    VALIDATE_PTR(user_buf, size, "invalid buffer in syscall_audio_write");
    return audio_write(handle, user_buf, size);
}

static int syscall_audio_close(int handle) {
    task_t* task = task_get_current();
    if (!task) return -1;
    return audio_close(handle);
}

static int syscall_audio_free(int handle) {
    task_t* task = task_get_current();
    if (!task) return -1;
    return audio_get_free(handle);
}

static int syscall_audio_avail(void) {
    return audio_is_available() ? 1 : 0;
}

static int syscall_audio_set_vol(int handle, uint8_t vol) {
    task_t* task = task_get_current();
    if (!task) return -1;
    return audio_set_stream_volume(handle, vol);
}

static int syscall_audio_get_vol(int handle) {
    task_t* task = task_get_current();
    if (!task) return -1;
    return audio_get_stream_volume(handle);
}

static int syscall_audio_min_period(int handle) {
    task_t* task = task_get_current();
    if (!task) return -1;
    return (int)audio_get_min_period(handle);
}

static int syscall_dialog_wait(uint32_t window_id, void* user_result, uint32_t user_size) {
    if (!user_result || user_size == 0) return -1;
    if (user_size > DIALOG_RESULT_MAX) user_size = DIALOG_RESULT_MAX;

    VALIDATE_PTR(user_result, user_size, "invalid dialog result buffer");

    Window* win = gui_get_window_by_id(window_id);
    if (!win) return -2;

    task_t* task = task_get_current();
    if (!task) return -3;
    if (win->owner_pid != task->id) return -4;

    while (1) {
        asm volatile("cli");
        if (!win->visible || win->id == 0) {
            asm volatile("sti");
            return -5;
        }
        if (win->dialog_has_result) {
            uint32_t copy = win->dialog_result_size;
            if (copy > user_size) copy = user_size;

            uint8_t* dst = (uint8_t*)user_result;
            for (uint32_t i = 0; i < copy; i++) dst[i] = win->dialog_result[i];
            win->dialog_has_result = 0;
            asm volatile("sti");
            return (int)copy;
        }
        asm volatile("sti");
        asm volatile("hlt");
    }
}

static int syscall_dialog_close(uint32_t window_id, const void* user_result, uint32_t user_size) {
    Window* win = gui_get_window_by_id(window_id);
    if (!win) return -1;

    task_t* task = task_get_current();
    if (!task) return -2;
    if (win->owner_pid != task->id) return -3;

    if (user_result && user_size > 0) {
        if (user_size > DIALOG_RESULT_MAX) user_size = DIALOG_RESULT_MAX;
        VALIDATE_PTR(user_result, user_size, "invalid dialog result buffer");

        const uint8_t* src = (const uint8_t*)user_result;
        for (uint32_t i = 0; i < user_size; i++) win->dialog_result[i] = src[i];
        win->dialog_result_size = user_size;
        win->dialog_has_result = 1;
    }

    wm_close_window(win);
    return 0;
}

static int syscall_window_set_modal(uint32_t window_id, uint32_t parent_id) {
    Window* win = gui_get_window_by_id(window_id);
    if (!win) return -1;

    task_t* task = task_get_current();
    if (!task) return -2;
    if (win->owner_pid != task->id) return -3;

    if (parent_id != 0) {
        Window* parent = gui_get_window_by_id(parent_id);
        if (!parent) return -4;
        if (parent->owner_pid != task->id) return -5;
    }
    return wm_set_modal(window_id, parent_id);
}

static int syscall_clipboard_watch_add(uint32_t window_id) {
    Window* win = gui_get_window_by_id(window_id);
    if (!win) return -1;

    task_t* task = task_get_current();
    if (!task) return -2;
    if (win->owner_pid != task->id) return -3;

    uint32_t out_id = 0;
    int ret = clipboard_watch_add(window_id, &out_id);
    if (ret != 0) return ret;

    return (int)out_id;
}

static int syscall_clipboard_watch_remove(int watch_id) {
    if (watch_id <= 0) return -1;
    return clipboard_watch_remove((uint32_t)watch_id);
}

static int syscall_fs_opbuf_push(uint32_t op,
                                 const void* user_blob,
                                 uint32_t blob_size,
                                 uint32_t count) {
    if (!user_blob || blob_size == 0) return -1;
    if (blob_size > 65536) return -2;
    if (count == 0 || count > 4096) return -3;

    VALIDATE_PTR(user_blob, blob_size, "invalid fs_opbuf blob");

    return fs_opbuf_push(op, user_blob, blob_size, count);
}

static int syscall_fs_opbuf_last(uint32_t* user_op,
                                 void* user_buf,
                                 uint32_t max_size,
                                 uint32_t* user_count) {
    if (!user_buf || max_size == 0) return -1;
    if (user_op) VALIDATE_PTR(user_op, sizeof(uint32_t), "invalid out_op");
    if (user_count) VALIDATE_PTR(user_count, sizeof(uint32_t), "invalid out_count");
    VALIDATE_PTR(user_buf, max_size, "invalid fs_opbuf out buffer");

    uint32_t k_op = 0;
    uint32_t k_count = 0;
    int n = fs_opbuf_last(&k_op, user_buf, max_size, &k_count, NULL);
    if (n <= 0) return n;

    if (user_op) *user_op = k_op;
    if (user_count) *user_count = k_count;
    return n;
}

static int syscall_fs_opbuf_count(void) {
    return (int)fs_opbuf_count();
}

static int syscall_fs_opbuf_clear(void) {
    fs_opbuf_clear();
    return 0;
}

static int syscall_get_theme(gui_theme_t* user_theme) {
    if (!user_theme) return -1;

    VALIDATE_PTR(user_theme, sizeof(gui_theme_t), "invalid theme buffer in syscall_get_theme");

    asm volatile("cli");
    memcpy(user_theme, &g_theme, sizeof(gui_theme_t));
    return 0;
}

static int syscall_auth_set_avatar(const char* username, const char* src_path) {
    if (!username || !src_path) return -1;

    VALIDATE_STR(username, AUTH_MAX_USERNAME, "invalid username in auth_set_avatar");
    VALIDATE_STR(src_path, 256, "invalid src_path in auth_set_avatar");

    task_t* task = task_get_current();
    if (!task) return -2;

    if (task->uid != 0 && strcmp(task->username, username) != 0) {
        return AUTH_ERR_NO_ACCESS;
    }

    auth_status_t st = auth_set_avatar(username, src_path);
    return (int)st;
}

static int syscall_auth_remove_avatar(const char* username) {
    if (!username) return -1;

    VALIDATE_STR(username, AUTH_MAX_USERNAME, "invalid username in auth_remove_avatar");

    task_t* task = task_get_current();
    if (!task) return -2;

    if (task->uid != 0 && strcmp(task->username, username) != 0) {
        return AUTH_ERR_NO_ACCESS;
    }

    auth_status_t st = auth_remove_avatar(username);
    return (int)st;
}

static int syscall_auth_create_user(const char* username, const char* password,
                                     const char* hint, uint32_t target_role) {
    if (!username || !password || !hint) return -1;

    VALIDATE_STR(username, AUTH_MAX_USERNAME, "invalid username in auth_create_user");
    VALIDATE_STR(password, AUTH_MAX_PASSWORD, "invalid password in auth_create_user");
    VALIDATE_STR(hint, AUTH_MAX_HINT, "invalid hint in auth_create_user");

    uint32_t caller = task_get_uid();
    if (caller != 0 && caller != 1000) {
        if (caller < 1001 || caller >= 65534) return -6;
        if (target_role == 1000) return -6;
    }

    char home[AUTH_MAX_HOME];
    sprintf(home, "/users/%s", username);

    return (int)auth_create_user(username, password, username, hint,
                                  home, "/bin/desktop", target_role);
}

static int syscall_auth_delete_user(const char* username, uint32_t delete_home) {
    if (!username) return -1;

    VALIDATE_STR(username, AUTH_MAX_USERNAME, "invalid username in auth_delete_user");

    uint32_t caller = task_get_uid();
    if (caller != 0 && caller != 1000 && (caller < 1001 || caller >= 65534)) {
        return -6;
    }

    return (int)auth_delete_user(username, (int)delete_home);
}

static int syscall_auth_get_user_list(uint32_t index, auth_user_t* user_out) {
    if (!user_out) return -1;

    VALIDATE_PTR(user_out, sizeof(auth_user_t), "invalid user_out in auth_get_user_list");

    int count = 0;
    char** users = auth_get_all_users(&count);
    if (!users || (int)index >= count) {
        if (users) {
            for (int i = 0; i < count; i++) kfree(users[i]);
            kfree(users);
        }
        return -1;
    }

    auth_user_t* u = auth_get_user(users[index]);
    for (int i = 0; i < count; i++) kfree(users[i]);
    kfree(users);

    if (!u) return -1;

    asm volatile("cli");
    memcpy(user_out, u, sizeof(auth_user_t));
    asm volatile("sti");

    auth_free_user(u);
    return 0;
}

static int syscall_auth_set_user_flags(const char* username, uint32_t flags) {
    if (!username) return -1;

    VALIDATE_STR(username, AUTH_MAX_USERNAME, "invalid username in auth_set_user_flags");

    uint32_t caller = task_get_uid();
    if (caller != 0 && caller != 1000) return -6;

    auth_user_t* u = auth_get_user(username);
    if (!u) return -1;

    u->disabled = (flags & 0x01) ? 1 : 0;
    u->locked   = (flags & 0x02) ? 1 : 0;

    auth_status_t st = auth_disable_user(username, u->disabled);
    if (st != AUTH_OK) {
        auth_free_user(u);
        return (int)st;
    }
    if (u->locked) {
        auth_lock_user(username);
    } else {
        auth_unlock_user(username);
    }
    auth_free_user(u);
    return 0;
}

static int syscall_auth_set_user_password(const char* username, const char* old_password,
                                          const char* new_password) {
    if (!username || !new_password) return -1;

    VALIDATE_STR(username, AUTH_MAX_USERNAME, "invalid username in auth_set_user_password");
    if (old_password) {
        VALIDATE_STR(old_password, AUTH_MAX_PASSWORD, "invalid old_password");
    }
    VALIDATE_STR(new_password, AUTH_MAX_PASSWORD, "invalid new_password");

    uint32_t caller = task_get_uid();
    if (caller != 0 && caller != 1000) {
        const char* cur = task_get_username();
        if (!cur || strcmp(cur, username) != 0) return -6;
        if (!old_password) return -6;
        return (int)auth_change_password(username, old_password, new_password);
    }

    return (int)auth_force_change_password(username, new_password);
}

static int syscall_auth_get_user_info(const char* username, auth_user_t* user_out) {
    if (!username || !user_out) return -1;

    VALIDATE_STR(username, AUTH_MAX_USERNAME, "invalid username in auth_get_user_info");
    VALIDATE_PTR(user_out, sizeof(auth_user_t), "invalid user_out in auth_get_user_info");

    auth_user_t* u = auth_get_user(username);
    if (!u) return -1;

    asm volatile("cli");
    memcpy(user_out, u, sizeof(auth_user_t));
    asm volatile("sti");

    auth_free_user(u);
    return 0;
}

static int syscall_auth_rename_user(const char* old_name, const char* new_name) {
    if (!old_name || !new_name) return -1;

    VALIDATE_STR(old_name, AUTH_MAX_USERNAME, "invalid old_name in auth_rename_user");
    VALIDATE_STR(new_name, AUTH_MAX_USERNAME, "invalid new_name in auth_rename_user");

    uint32_t caller = task_get_uid();
    if (caller == 65534) {
        const char* cur = task_get_username();
        if (!cur || strcmp(cur, old_name) != 0) return -6;
    }

    return (int)auth_rename_user(old_name, new_name);
}

static int syscall_auth_set_role(const char* username, uint32_t target_role) {
    if (!username) return -1;

    VALIDATE_STR(username, AUTH_MAX_USERNAME, "invalid username in auth_set_role");

    uint32_t caller = task_get_uid();
    if (caller == 65534) return -6;
    if (target_role == AUTH_ROLE_ADMIN && caller != 0) return -6;

    return (int)auth_set_role(username, target_role);
}

static int syscall_auth_set_autologin(const char* username, uint32_t enabled) {
    if (!username) return -1;

    VALIDATE_STR(username, AUTH_MAX_USERNAME, "invalid username in auth_set_autologin");

    task_t* task = task_get_current();
    if (!task) return -2;

    if (task->uid != 0 && strcmp(task->username, username) != 0) return -6;

    if (enabled) {
        auth_user_t* u = auth_get_user(username);
        if (!u) return -1;
        int has_pwd = (u->password_hash[0] != '\0');
        auth_free_user(u);
        if (has_pwd) return -7;
    }

    return (int)auth_set_autologin(username, (int)enabled);
}

static int syscall_lang_get(char* user_buf, uint32_t size) {
    const char* code = lang_code_str(lang_get());
    if (!code) code = "en";

    uint32_t len = (uint32_t)strlen(code);
    if (!user_buf || size == 0) return (int)len;
    VALIDATE_PTR(user_buf, size, "invalid buffer in lang_get");
    if (len >= size) len = size - 1;

    asm volatile("cli");
    for (uint32_t i = 0; i < len; i++) user_buf[i] = code[i];
    user_buf[len] = '\0';
    asm volatile("sti");
    return (int)len;
}

static int syscall_lang_set(const char* user_code) {
    if (!user_code) return -1;
    VALIDATE_STR(user_code, LANG_CODE_LEN, "invalid code in lang_set");

    char code_buf[LANG_CODE_LEN];
    int n = 0;
    while (user_code[n] && n < LANG_CODE_LEN - 1) {
        code_buf[n] = user_code[n];
        n++;
    }
    code_buf[n] = '\0';

    if (lang_save_global(code_buf) != 0) return -1;
    lang_set_code(code_buf);

    serial_puts("[SYSCALL] System language changed to: ");
    serial_puts(code_buf);
    serial_puts("\n");
    return 0;
}

static int syscall_lang_count(void) {
    lang_available_t tmp[LANG_MAX_AVAILABLE];
    return lang_scan_available(tmp, LANG_MAX_AVAILABLE);
}

static int syscall_lang_list(uint32_t index, lang_list_entry_t* user_out) {
    if (!user_out) return -1;
    VALIDATE_PTR(user_out, sizeof(lang_list_entry_t), "invalid out in lang_list");

    lang_available_t all[LANG_MAX_AVAILABLE];
    int n = lang_scan_available(all, LANG_MAX_AVAILABLE);
    if ((int)index >= n) return -1;

    lang_list_entry_t info;
    memset(&info, 0, sizeof(info));
    int i = 0;
    while (all[index].code[i] && i < 7) { info.code[i] = all[index].code[i]; i++; }
    info.code[i] = '\0';
    i = 0;
    while (all[index].display[i] && i < 31) { info.display[i] = all[index].display[i]; i++; }
    info.display[i] = '\0';
    info.index = index;
    info.count = (uint32_t)n;

    asm volatile("cli");
    memcpy(user_out, &info, sizeof(info));
    asm volatile("sti");
    return 0;
}

static int syscall_font_get_active(font_info_t* user_out) {
    if (!user_out) return -1;
    VALIDATE_PTR(user_out, sizeof(font_info_t), "invalid out in font_get_active");

    const font_family_t* fam = font_get_active();
    if (!fam) return -2;

    font_info_t info;
    memset(&info, 0, sizeof(info));
    int i = 0;
    while (fam->name[i] && i < 63) { info.family[i] = fam->name[i]; i++; }
    info.family[i] = '\0';
    info.size_count = (uint32_t)fam->count;
    for (int k = 0; k < fam->count && k < 8; k++) {
        info.sizes[k] = fam->px_sizes[k];
    }

    asm volatile("cli");
    memcpy(user_out, &info, sizeof(info));
    asm volatile("sti");
    return 0;
}

static int syscall_font_measure(const char* user_utf8, uint32_t px,
                                font_measure_t* user_out) {
    if (!user_utf8 || !user_out) return -1;
    VALIDATE_STR(user_utf8, 512, "invalid utf8 in font_measure");
    VALIDATE_PTR(user_out, sizeof(font_measure_t), "invalid out in font_measure");

    pfont_t* pf = (pfont_t*)font_active_for_size(px);
    if (!pf) return -2;

    font_measure_t m;
    m.width  = (int32_t)font_measure_text(pf, user_utf8);
    m.height = (int32_t)pf->hdr.line_height;

    asm volatile("cli");
    memcpy(user_out, &m, sizeof(m));
    asm volatile("sti");
    return 0;
}

static int syscall_font_render_rgba(const char* user_utf8, uint32_t px,
                                    uint32_t fg, uint32_t bg,
                                    uint32_t* user_out) {
    if (!user_utf8) return -1;
    VALIDATE_STR(user_utf8, 512, "invalid utf8 in font_render_rgba");

    pfont_t* pf = (pfont_t*)font_active_for_size(px);
    if (!pf) return -2;

    int w = font_measure_text(pf, user_utf8);
    int h = (int)pf->hdr.line_height;
    if (w <= 0 || h <= 0) return 0;

    if ((uint64_t)w * (uint64_t)h > 4 * 1024 * 1024) return -3;

    if (!user_out) {
        return (int)((((uint32_t)w & 0xFFFF) << 16) | ((uint32_t)h & 0xFFFF));
    }

    uint32_t total = (uint32_t)w * (uint32_t)h;
    VALIDATE_PTR(user_out, total * sizeof(uint32_t), "invalid out in font_render_rgba");

    asm volatile("cli");
    int rc = font_render_to_buffer(pf, user_utf8, user_out, w, h, fg, bg);
    asm volatile("sti");
    return rc;
}

static int syscall_keymap_get_active(char* user_buf, uint32_t size) {
    const char* code = keymap_get_active_code();
    if (!code) code = "en";

    uint32_t len = (uint32_t)strlen(code);
    if (!user_buf || size == 0) return (int)len;
    VALIDATE_PTR(user_buf, size, "invalid buffer in keymap_get_active");
    if (len >= size) len = size - 1;

    asm volatile("cli");
    for (uint32_t i = 0; i < len; i++) user_buf[i] = code[i];
    user_buf[len] = '\0';
    asm volatile("sti");
    return (int)len;
}

static int syscall_keymap_set_active(const char* user_code) {
    if (!user_code) return -1;
    VALIDATE_STR(user_code, KEYMAP_CODE_LEN, "invalid code in keymap_set_active");

    task_t* task = task_get_current();
    uint32_t uid = task ? task->uid : 0;
    if (uid != 0) return POZ_EPERM;

    char code_buf[KEYMAP_CODE_LEN];
    int n = 0;
    while (user_code[n] && n < KEYMAP_CODE_LEN - 1) {
        code_buf[n] = user_code[n];
        n++;
    }
    code_buf[n] = '\0';

    if (keymap_load(code_buf) != 0) return -2;
    return 0;
}

static int syscall_keymap_save_active(void) {
    task_t* task = task_get_current();
    uint32_t uid = task ? task->uid : 0;
    if (uid != 0) return POZ_EPERM;

    const char* code = keymap_get_active_code();
    if (!code) return -1;
    if (keymap_save_global(code) != 0) return -2;
    return 0;
}

static int syscall_keymap_count(void) {
    keymap_info_t tmp[8];
    return keymap_scan_available(tmp, 8);
}

static int syscall_keymap_list(uint32_t index, keymap_list_entry_t* user_out) {
    if (!user_out) return -1;
    VALIDATE_PTR(user_out, sizeof(keymap_list_entry_t), "invalid out in keymap_list");

    keymap_info_t all[8];
    int n = keymap_scan_available(all, 8);
    if ((int)index >= n) return -1;

    keymap_list_entry_t info;
    memset(&info, 0, sizeof(info));
    int i = 0;
    while (all[index].code[i] && i < 7) { info.code[i] = all[index].code[i]; i++; }
    info.code[i] = '\0';
    i = 0;
    while (all[index].display[i] && i < 31) { info.display[i] = all[index].display[i]; i++; }
    info.display[i] = '\0';
    info.index = index;
    info.count = (uint32_t)n;

    asm volatile("cli");
    memcpy(user_out, &info, sizeof(info));
    asm volatile("sti");
    return 0;
}

static int syscall_disk_get_vol(uint32_t disk_index, uint32_t vol_index, disk_vol_info_t* user_info) {
    if (!user_info) return -1;
    VALIDATE_PTR(user_info, sizeof(disk_vol_info_t), "invalid vol_info buffer");

    disk_volume_t vol;
    if (disk_get_volume((int)disk_index, (int)vol_index, &vol) != 0) return -2;

    disk_vol_info_t info;
    memset(&info, 0, sizeof(info));
    info.disk_id = vol.disk_id;
    info.part_index = (int32_t)vol.part_index;
    info.start_lba_lo = (uint32_t)(vol.start_lba & 0xFFFFFFFFULL);
    info.start_lba_hi = (uint32_t)(vol.start_lba >> 32);
    info.sector_count_lo = (uint32_t)(vol.sector_count & 0xFFFFFFFFULL);
    info.sector_count_hi = (uint32_t)(vol.sector_count >> 32);
    info.is_gpt = vol.is_gpt;
    info.bootable = vol.bootable;
    info.mounted = vol.mounted;
    info.has_label = vol.has_label;

    strncpy(info.raw_name, vol.raw_name, sizeof(info.raw_name) - 1);
    info.raw_name[sizeof(info.raw_name) - 1] = '\0';

    strncpy(info.label, vol.label, sizeof(info.label) - 1);
    info.label[sizeof(info.label) - 1] = '\0';

    if (vol.label[0] != '\0') {
        strncpy(info.display_name, vol.label, sizeof(info.display_name) - 1);
        info.display_name[sizeof(info.display_name) - 1] = '\0';
    } else {
        strncpy(info.display_name, vol.raw_name, sizeof(info.display_name) - 1);
        info.display_name[sizeof(info.display_name) - 1] = '\0';
    }

    strncpy(info.mountpoint, vol.mountpoint, sizeof(info.mountpoint) - 1);
    info.mountpoint[sizeof(info.mountpoint) - 1] = '\0';

    strncpy(info.fstype, vol.fstype, sizeof(info.fstype) - 1);
    info.fstype[sizeof(info.fstype) - 1] = '\0';

    asm volatile("cli");
    memcpy(user_info, &info, sizeof(disk_vol_info_t));
    return 0;
}

void syscall_handler(registers_t* r) {
    uint32_t syscall_num = r->eax;
    int ret = -1;
    
    switch(syscall_num) {
        case SYS_EXIT:
            ret = syscall_exit(r->ebx);
            break;
        case SYS_SERIAL_WRITE:
            ret = syscall_serial_write((const char*)r->ebx, r->ecx);
            break;
        case SYS_CREATE_WINDOW:
            ret = syscall_create_window(r->ebx);
            break;
        case SYS_CLOSE_WINDOW:
            ret = syscall_close_window(r->ebx);
            break;
        case SYS_SET_WINDOW_TITLE:
            ret = syscall_set_window_title(r->ebx, (const char*)r->ecx);
            break;
        case SYS_MSLEEP:
            ret = syscall_msleep(r->ebx);
            break;
        case SYS_CREATE_LABEL:
            ret = syscall_create_label(r->ebx);
            break;
        case SYS_SET_WIDGET_TEXT:
            ret = sys_set_widget_text(r->ebx, (const char*)r->ecx);
            break;
        case SYS_CREATE_BUTTON:
            ret = sys_create_button((button_params_t*)r->ebx);
            break;
        case SYS_POLL_EVENT:
            ret = sys_poll_event((int)r->ebx, (event_t*)r->ecx);
            break;
        case SYS_POWER_CONTROL:
            ret = syscall_power_control(r->ebx);
            break;
        case SYS_VFS_OPEN:
            ret = syscall_vfs_open((const char*)r->ebx, r->ecx);
            break;
        case SYS_VFS_READ:
            ret = syscall_vfs_read(r->ebx, (void*)r->ecx, r->edx);
            break;
        case SYS_VFS_WRITE:
            ret = syscall_vfs_write(r->ebx, (const void*)r->ecx, r->edx);
            break;
        case SYS_VFS_CLOSE:
            ret = syscall_vfs_close(r->ebx);
            break;
        case SYS_SHOW_NOTIF:
            ret = syscall_show_notif(r->ebx, (const char*)r->ecx, (const char*)r->edx);
            break;
        case SYS_ENABLE_CANVAS:
            ret = syscall_enable_canvas(r->ebx);
            break;
        case SYS_DISABLE_CANVAS:
            ret = syscall_disable_canvas(r->ebx);
            break;
        case SYS_DRAW_PIXEL:
            ret = syscall_draw_pixel(r->ebx, r->ecx, r->edx);
            break;
        case SYS_DRAW_RECT:
            ret = syscall_draw_rect(r->ebx, r->ecx, r->edx);
            break;
        case SYS_FLUSH_WINDOW:
            ret = syscall_flush_window(r->ebx);
            break;
        case SYS_CANVAS_FILL:
            ret = syscall_canvas_fill(r->ebx, r->ecx);
            break;
        case SYS_GET_WINDOW_INFO:
            ret = syscall_get_window_info(r->ebx, (window_info_t*)r->ecx);
            break;
        case SYS_DRAW_BLOCK_2x2:
            ret = syscall_draw_block_2x2(r->ebx, r->ecx, r->edx);
            break;
        case SYS_DRAW_BLOCK_4x4:
            ret = syscall_draw_block_4x4(r->ebx, r->ecx, r->edx);
            break;
        case SYS_DRAW_BLOCK_8x8:
            ret = syscall_draw_block_8x8(r->ebx, r->ecx, r->edx);
            break;
        case SYS_DRAW_BLOCK:
            ret = syscall_draw_block(r->ebx, r->ecx, r->edx);
            break;
        case SYS_ENABLE_INPUT:
            ret = syscall_enable_input(r->ebx, (uint8_t)r->ecx);
            break;
        case SYS_POLL_INPUT:
            ret = syscall_poll_input(r->ebx, (input_event_t*)r->ecx);
            break;
        case SYS_WAIT_INPUT:
            ret = syscall_wait_input(r->ebx, (input_event_t*)r->ecx, r->edx);
            break;
        case SYS_VFS_STAT:
            ret = syscall_vfs_stat((const char*)r->ebx, (vfs_stat_t*)r->ecx);
            break;
        case SYS_VFS_LSEEK:
            ret = syscall_vfs_lseek(r->ebx, r->ecx, r->edx);
            break;
        case SYS_VFS_READDIR:
            ret = syscall_vfs_readdir(r->ebx, (user_dirent_t*)r->ecx);
            break;
        case SYS_VFS_MKDIR:
            ret = syscall_vfs_mkdir((const char*)r->ebx, r->ecx);
            break;
        case SYS_VFS_RMDIR:
            ret = syscall_vfs_rmdir((const char*)r->ebx);
            break;
        case SYS_VFS_UNLINK:
            ret = syscall_vfs_unlink((const char*)r->ebx);
            break;
        case SYS_VFS_RENAME:
            ret = syscall_vfs_rename((const char*)r->ebx, (const char*)r->ecx);
            break;
        case SYS_VFS_CHDIR:
            ret = syscall_vfs_chdir((const char*)r->ebx);
            break;
        case SYS_VFS_GETCWD:
            ret = syscall_vfs_getcwd((char*)r->ebx, r->ecx);
            break;
        case SYS_PROC_EXEC:
            ret = syscall_proc_exec((const char*)r->ebx);
            break;
        case SYS_PROC_CREATE:
            ret = syscall_proc_create((const char*)r->ebx);
            break;
        case SYS_PROC_GET_PID:
            ret = syscall_get_pid();
            break;
        case SYS_PROC_KILL:
            ret = syscall_kill(r->ebx);
            break;
        case SYS_VFS_FREE_INODE:
            ret = syscall_vfs_free_inode(r->ebx);
            break;
        case SYS_DISK_GET_COUNT:
            ret = syscall_disk_get_count();
            break;
        case SYS_DISK_GET_INFO:
            ret = syscall_disk_get_info(r->ebx, (disk_info_t*)r->ecx);
            break;
        case SYS_DISK_GET_PART:
            ret = syscall_disk_get_part(r->ebx, r->ecx, (disk_part_info_t*)r->edx);
            break;
        case SYS_MOUNT:
            ret = syscall_mount((const char*)r->ebx, (const char*)r->ecx, (const char*)r->edx);
            break;
        case SYS_UMOUNT:
            ret = syscall_umount((const char*)r->ebx);
            break;
        case SYS_MOUNT_LIST:
            ret = syscall_mount_list(r->ebx, (mount_info_t*)r->ecx);
            break;
        case SYS_GET_TICKS:
            ret = syscall_get_ticks();
            break;
        case SYS_GET_TIME:
            ret = syscall_get_time((rtc_datetime_t*)r->ebx);
            break;
        case SYS_RANDOM:
            ret = syscall_random();
            break;
        case SYS_GET_MOUSE_POS:
            ret = syscall_get_mouse_pos();
            break;
        case SYS_INPUT_GET_KEY_STATE:
            ret = syscall_input_get_key_state();
            break;
        case SYS_GET_USERNAME:
            ret = syscall_get_username((char*)r->ebx, r->ecx);
            break;
        case SYS_GET_UID:
            ret = syscall_get_uid();
            break;
        case SYS_PROC_LIST:
            ret = syscall_proc_list(r->ebx, (proc_info_t*)r->ecx);
            break;
        case SYS_MEM_GET_STATS:
            ret = syscall_mem_get_stats((mem_stats_t*)r->ebx);
            break;
        case SYS_VFS_GET_FS_STAT:
            ret = syscall_vfs_get_fs_stat(r->ebx, (vfs_sb_info_t*)r->ecx);
            break;
        case SYS_PCI_ENUM:
            ret = syscall_pci_enum(r->ebx, (pci_device_info_t*)r->ecx);
            break;
        case SYS_DEVICE_LIST:
            ret = syscall_device_list(r->ebx, (device_info_t*)r->ecx);
            break;
        case SYS_DEVICE_GET_INFO:
            ret = syscall_device_get_info(r->ebx, (device_info_t*)r->ecx);
            break;
        case SYS_SET_CLIPBOARD:
            ret = syscall_set_clipboard((const void*)r->ebx, r->ecx);
            break;
        case SYS_GET_CLIPBOARD:
            ret = syscall_get_clipboard((void*)r->ebx, r->ecx);
            break;
        case SYS_CLIPBOARD_SIZE:
            ret = syscall_clipboard_size();
            break;
        case SYS_CPU_INFO:
            ret = syscall_cpu_info((cpu_info_t*)r->ebx);
            break;
        case SYS_GUI_BLIT:
            ret = syscall_gui_blit(r->ebx, (int32_t)r->ecx, (int32_t)r->edx, r->esi, (const uint32_t*)r->edi);
            break;
        case SYS_BRK:
            ret = syscall_brk(r->ebx);
            break;
        case SYS_GET_TSC_LO:
            ret = syscall_get_tsc_lo();
            break;
        case SYS_GET_TSC_HI:
            ret = syscall_get_tsc_hi();
            break;
        case SYS_GET_TSC_FREQ:
            ret = syscall_get_tsc_freq();
            break;
        case SYS_MSLEEP_US:
            ret = syscall_msleep_us(r->ebx);
            break;
        case SYS_PROC_CREATE_ARGS:
            ret = syscall_proc_create_args((const char*)r->ebx, (int)r->ecx, (const char**)r->edx);
            break;
        case SYS_FS_WATCH_ADD:
            ret = syscall_fs_watch_add((const char*)r->ebx, r->ecx);
            break;
        case SYS_FS_WATCH_REMOVE:
            ret = syscall_fs_watch_remove(r->ebx);
            break;
        case SYS_AUDIO_OPEN:
            ret = syscall_audio_open(r->ebx, (uint8_t)r->ecx, (uint8_t)r->edx);
            break;
        case SYS_AUDIO_WRITE:
            ret = syscall_audio_write((int)r->ebx, (const void*)r->ecx, r->edx);
            break;
        case SYS_AUDIO_CLOSE:
            ret = syscall_audio_close((int)r->ebx);
            break;
        case SYS_AUDIO_FREE:
            ret = syscall_audio_free((int)r->ebx);
            break;
        case SYS_AUDIO_AVAIL:
            ret = syscall_audio_avail();
            break;
        case SYS_AUDIO_SET_VOL:
            ret = syscall_audio_set_vol((int)r->ebx, (uint8_t)r->ecx);
            break;
        case SYS_AUDIO_GET_VOL:
            ret = syscall_audio_get_vol((int)r->ebx);
            break;
        case SYS_AUDIO_MIN_PERIOD:
            ret = syscall_audio_min_period((int)r->ebx);
            break;
        case SYS_DIALOG_WAIT:
            ret = syscall_dialog_wait(r->ebx, (void*)r->ecx, r->edx);
            break;
        case SYS_DIALOG_CLOSE:
            ret = syscall_dialog_close(r->ebx, (const void*)r->ecx, r->edx);
            break;
        case SYS_WINDOW_SET_MODAL:
            ret = syscall_window_set_modal(r->ebx, r->ecx);
            break;
        case SYS_CLIPBOARD_WATCH_ADD:
            ret = syscall_clipboard_watch_add(r->ebx);
            break;
        case SYS_CLIPBOARD_WATCH_REMOVE:
            ret = syscall_clipboard_watch_remove(r->ebx);
            break;
        case SYS_FS_OPBUF_PUSH:
            ret = syscall_fs_opbuf_push(r->ebx, (const void*)r->ecx,
                                        r->edx, r->esi);
            break;
        case SYS_FS_OPBUF_LAST:
            ret = syscall_fs_opbuf_last((uint32_t*)r->ebx,
                                        (void*)r->ecx,
                                        r->edx,
                                        (uint32_t*)r->esi);
            break;
        case SYS_FS_OPBUF_COUNT:
            ret = syscall_fs_opbuf_count();
            break;
        case SYS_FS_OPBUF_CLEAR:
            ret = syscall_fs_opbuf_clear();
            break;
        case SYS_GET_THEME:
            ret = syscall_get_theme((gui_theme_t*)r->ebx);
            break;
        case SYS_AUTH_SET_AVATAR:
            ret = syscall_auth_set_avatar((const char*)r->ebx, (const char*)r->ecx);
            break;
        case SYS_AUTH_REMOVE_AVATAR:
            ret = syscall_auth_remove_avatar((const char*)r->ebx);
            break;
        case SYS_AUTH_CREATE_USER:
            ret = syscall_auth_create_user((const char*)r->ebx, (const char*)r->ecx,
                                            (const char*)r->edx, r->esi);
            break;
        case SYS_AUTH_DELETE_USER:
            ret = syscall_auth_delete_user((const char*)r->ebx, r->ecx);
            break;
        case SYS_AUTH_GET_USER_LIST:
            ret = syscall_auth_get_user_list(r->ebx, (auth_user_t*)r->ecx);
            break;
        case SYS_AUTH_SET_USER_FLAGS:
            ret = syscall_auth_set_user_flags((const char*)r->ebx, r->ecx);
            break;
        case SYS_AUTH_SET_USER_PASSWORD:
            ret = syscall_auth_set_user_password((const char*)r->ebx, (const char*)r->ecx,
                                                  (const char*)r->edx);
            break;
        case SYS_AUTH_GET_USER_INFO:
            ret = syscall_auth_get_user_info((const char*)r->ebx, (auth_user_t*)r->ecx);
            break;
        case SYS_AUTH_RENAME_USER:
            ret = syscall_auth_rename_user((const char*)r->ebx, (const char*)r->ecx);
            break;
        case SYS_AUTH_SET_ROLE:
            ret = syscall_auth_set_role((const char*)r->ebx, r->ecx);
            break;
        case SYS_AUTH_SET_AUTOLOGIN:
            ret = syscall_auth_set_autologin((const char*)r->ebx, r->ecx);
            break;
        case SYS_LANG_GET:
            ret = syscall_lang_get((char*)r->ebx, r->ecx);
            break;
        case SYS_LANG_SET:
            ret = syscall_lang_set((const char*)r->ebx);
            break;
        case SYS_LANG_LIST:
            ret = syscall_lang_list(r->ebx, (lang_list_entry_t*)r->ecx);
            break;
        case SYS_LANG_COUNT:
            ret = syscall_lang_count();
            break;
        case SYS_FONT_GET_ACTIVE:
            ret = syscall_font_get_active((font_info_t*)r->ebx);
            break;
        case SYS_FONT_MEASURE:
            ret = syscall_font_measure((const char*)r->ebx, r->ecx, (font_measure_t*)r->edx);
            break;
        case SYS_FONT_RENDER_RGBA:
            ret = syscall_font_render_rgba((const char*)r->ebx, r->ecx,
                                           r->edx, r->esi, (uint32_t*)r->edi);
            break;
        case SYS_KEYMAP_GET_ACTIVE:
            ret = syscall_keymap_get_active((char*)r->ebx, r->ecx);
            break;
        case SYS_KEYMAP_SET_ACTIVE:
            ret = syscall_keymap_set_active((const char*)r->ebx);
            break;
        case SYS_KEYMAP_SAVE_ACTIVE:
            ret = syscall_keymap_save_active();
            break;
        case SYS_KEYMAP_LIST:
            ret = syscall_keymap_list(r->ebx, (keymap_list_entry_t*)r->ecx);
            break;
        case SYS_KEYMAP_COUNT:
            ret = syscall_keymap_count();
            break;
        case SYS_DISK_GET_VOL:
            ret = syscall_disk_get_vol(r->ebx, r->ecx, (disk_vol_info_t*)r->edx);
            break;
        default:
            serial_puts("[SYSCALL] Unknown syscall: ");
            serial_puts_num(syscall_num);
            serial_puts("\n");
            break;
    }
    
    r->eax = ret;
}