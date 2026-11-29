#include "gui/gui.h"
#include "gui/font.h"
#include "gui/start_menu.h"
#include "drivers/vesa.h"
#include "drivers/serial.h"
#include "drivers/mouse.h"
#include "kernel/memory.h"
#include "kernel/lang.h"
#include "kernel/keymap.h"
#include "drivers/keyboard.h"
#include "drivers/cmos.h"
#include "drivers/timer.h"
#include "drivers/audio.h"
#include "kernel/notif.h"
#include "lib/string.h"
#include <stddef.h>
#include <stdio.h>

typedef struct {
    Window* window;
    uint32_t x, y, width, height;
    uint8_t pressed;
    uint8_t hover;
    uint8_t valid;
    char title[64];
} taskbar_button_t;

extern uint8_t taskbar_disabled;

static taskbar_button_t taskbar_buttons[MAX_TASKBAR_BUTTONS];
static uint32_t taskbar_button_count = 0;
static uint32_t taskbar_scroll_offset = 0;
static uint8_t taskbar_initialized = 0;

static uint8_t taskbar_needs_redraw = 1;

static uint32_t start_button_x = 0;
static uint32_t start_button_y = 0;
static uint8_t start_button_pressed = 0;
static uint8_t start_button_hover = 0;

static uint32_t scroll_left_button_x = 0;
static uint32_t scroll_right_button_x = 0;
static uint32_t scroll_button_y = 0;
static uint8_t scroll_left_pressed = 0;
static uint8_t scroll_right_pressed = 0;
static uint8_t scroll_left_hover = 0;
static uint8_t scroll_right_hover = 0;
static uint8_t scroll_buttons_visible = 0;

static uint32_t clock_button_x = 0;
static uint32_t clock_button_y = 0;
static uint32_t clock_button_width = 60;
static uint8_t clock_button_pressed = 0;
static uint8_t clock_button_hover = 0;
static char clock_text[16] = "00:00";
static char clock_text_full[16] = "00:00:00";
static char date_text[16] = "01.01.2000";

static Window* date_menu_window = NULL;
static uint8_t date_menu_visible = 0;

static uint32_t volume_button_x = 0;
static uint32_t volume_button_y = 0;
static uint8_t volume_button_pressed = 0;
static uint8_t volume_button_hover = 0;

static Window* volume_menu_window = NULL;
static uint8_t volume_menu_visible = 0;
static Widget* g_volume_menu_slider = NULL;
static Widget* g_volume_menu_label = NULL;

#define LAYOUT_IND_WIDTH   32
static uint32_t layout_button_x = 0;
static uint32_t layout_button_y = 0;
static uint8_t layout_button_pressed = 0;
static uint8_t layout_button_hover = 0;

static inline void taskbar_request_redraw(void) { taskbar_needs_redraw = 1; }

static inline uint8_t is_valid_button_index(uint32_t index) {
    return (index < MAX_TASKBAR_BUTTONS && 
            taskbar_buttons[index].valid && 
            taskbar_buttons[index].window != NULL);
}

static inline void safe_strncpy(char* dest, const char* src, size_t n) {
    if (!dest || !src || n == 0) return;
    size_t i;
    for (i = 0; i < n - 1 && src[i]; i++) dest[i] = src[i];
    dest[i] = '\0';
}

static void format_date_string_full(uint8_t day, uint8_t month, uint16_t year, char* buffer) {
    buffer[0] = '0' + (day / 10);
    buffer[1] = '0' + (day % 10);
    buffer[2] = '.';
    buffer[3] = '0' + (month / 10);
    buffer[4] = '0' + (month % 10);
    buffer[5] = '.';
    buffer[6] = '0' + (year / 1000);
    buffer[7] = '0' + ((year % 1000) / 100);
    buffer[8] = '0' + ((year % 100) / 10);
    buffer[9] = '0' + (year % 10);
    buffer[10] = '\0';
}

static void layout_short_code(const char* code, char* out) {
    if (!code) { out[0] = '?'; out[1] = '\0'; return; }
    char a = code[0];
    char b = code[1];
    if (a >= 'a' && a <= 'z') a = a - 'a' + 'A';
    if (b >= 'a' && b <= 'z') b = b - 'a' + 'A';
    out[0] = a ? a : '?';
    out[1] = b ? b : '\0';
    out[2] = '\0';
}

static uint32_t calculate_visible_button_count(void) {
    if (!gui_state.initialized) return 0;
    uint32_t screen_width = gui_state.screen_width;
    if (screen_width == 0) return 0;
    uint32_t available_width = screen_width - START_BUTTON_WIDTH - clock_button_width
                               - VOLUME_BUTTON_WIDTH - LAYOUT_IND_WIDTH - 20;
    if (scroll_buttons_visible) {
        available_width -= TASKBAR_SCROLL_BUTTON_WIDTH * 2 + TASKBAR_BUTTON_SPACING * 2;
    }
    return available_width / (TASKBAR_BUTTON_WIDTH + TASKBAR_BUTTON_SPACING);
}

static void update_time_from_rtc(void) {
    static uint32_t last_update_ticks = 0;
    uint32_t current_ticks = timer_get_ticks();
    if ((current_ticks - last_update_ticks) < 10) return;

    rtc_datetime_t datetime;
    cmos_read_datetime(&datetime);

    char new_clock[16];
    char new_clock_full[16];
    char new_date[16];

    new_clock[0] = '0' + (datetime.hours / 10);
    new_clock[1] = '0' + (datetime.hours % 10);
    new_clock[2] = ':';
    new_clock[3] = '0' + (datetime.minutes / 10);
    new_clock[4] = '0' + (datetime.minutes % 10);
    new_clock[5] = '\0';

    new_clock_full[0] = '0' + (datetime.hours / 10);
    new_clock_full[1] = '0' + (datetime.hours % 10);
    new_clock_full[2] = ':';
    new_clock_full[3] = '0' + (datetime.minutes / 10);
    new_clock_full[4] = '0' + (datetime.minutes % 10);
    new_clock_full[5] = ':';
    new_clock_full[6] = '0' + (datetime.seconds / 10);
    new_clock_full[7] = '0' + (datetime.seconds % 10);
    new_clock_full[8] = '\0';

    format_date_string_full(datetime.day, datetime.month, datetime.year, new_date);

    uint8_t changed = 0;
    if (strcmp(clock_text, new_clock) != 0) changed = 1;
    if (strcmp(clock_text_full, new_clock_full) != 0) changed = 1;
    if (strcmp(date_text, new_date) != 0) changed = 1;

    if (changed) {
        safe_strncpy(clock_text, new_clock, sizeof(clock_text));
        safe_strncpy(clock_text_full, new_clock_full, sizeof(clock_text_full));
        safe_strncpy(date_text, new_date, sizeof(date_text));
        taskbar_request_redraw();
    }

    last_update_ticks = current_ticks;
}

static void update_date_menu_time(void) {
    if (!date_menu_visible || !date_menu_window) return;
    static uint32_t last_update = 0;
    uint32_t current_ticks = timer_get_ticks();
    if ((current_ticks - last_update) >= 5) {
        rtc_datetime_t datetime;
        cmos_read_datetime(&datetime);
        char new_time[16];
        new_time[0] = '0' + (datetime.hours / 10);
        new_time[1] = '0' + (datetime.hours % 10);
        new_time[2] = ':';
        new_time[3] = '0' + (datetime.minutes / 10);
        new_time[4] = '0' + (datetime.minutes % 10);
        new_time[5] = ':';
        new_time[6] = '0' + (datetime.seconds / 10);
        new_time[7] = '0' + (datetime.seconds % 10);
        new_time[8] = '\0';
        Widget* widget = date_menu_window->first_widget;
        uint8_t updated = 0;
        while (widget) {
            if (widget->type == WIDGET_LABEL && widget->text) {
                uint8_t is_time_widget = 0;
                if (widget->text[2] == ':' && widget->text[5] == ':' && 
                    gui_strlen(widget->text) == 8) is_time_widget = 1;
                if (!is_time_widget && widget->userdata) {
                    char* stored = (char*)widget->userdata;
                    if (stored[2] == ':' && stored[5] == ':') is_time_widget = 1;
                }
                if (is_time_widget) {
                    if (widget->text) gui_strncpy(widget->text, new_time, 9);
                    else {
                        widget->text = (char*)kmalloc(9);
                        if (widget->text) gui_strncpy(widget->text, new_time, 9);
                    }
                    if (widget->userdata) gui_strncpy((char*)widget->userdata, new_time, 9);
                    widget->needs_redraw = 1;
                    updated = 1;
                }
            }
            widget = widget->next;
        }
        if (updated) {
            date_menu_window->needs_redraw = 1;
            vesa_mark_dirty(date_menu_window->x, date_menu_window->y,
                          date_menu_window->width, date_menu_window->height);
        }
        last_update = current_ticks;
    }
}

void taskbar_init(void) {
    if (taskbar_initialized) return;
    for (uint32_t i = 0; i < MAX_TASKBAR_BUTTONS; i++) {
        taskbar_buttons[i].window = NULL;
        taskbar_buttons[i].title[0] = '\0';
        taskbar_buttons[i].pressed = 0;
        taskbar_buttons[i].hover = 0;
        taskbar_buttons[i].valid = 0;
    }
    taskbar_button_count = 0;
    taskbar_scroll_offset = 0;
    taskbar_initialized = 1;
    taskbar_needs_redraw = 1;

    rtc_datetime_t datetime;
    cmos_read_datetime(&datetime);
    clock_text[0] = '0' + (datetime.hours / 10);
    clock_text[1] = '0' + (datetime.hours % 10);
    clock_text[2] = ':';
    clock_text[3] = '0' + (datetime.minutes / 10);
    clock_text[4] = '0' + (datetime.minutes % 10);
    clock_text[5] = '\0';
    format_date_string_full(datetime.day, datetime.month, datetime.year, date_text);
    serial_puts("[TASKBAR] Initialized\n");
}

void taskbar_add_window(Window* window) {
    if (!taskbar_initialized || !window) return;
    if (!IS_VALID_WINDOW_PTR(window)) return;
    if (!window->in_taskbar) return;
    for (uint32_t i = 0; i < MAX_TASKBAR_BUTTONS; i++) {
        if (is_valid_button_index(i) && taskbar_buttons[i].window &&
            taskbar_buttons[i].window->id == window->id) {
            taskbar_update_window(window);
            return;
        }
    }
    uint32_t free_slot = MAX_TASKBAR_BUTTONS;
    for (uint32_t i = 0; i < MAX_TASKBAR_BUTTONS; i++) {
        if (!taskbar_buttons[i].valid) { free_slot = i; break; }
    }
    if (free_slot == MAX_TASKBAR_BUTTONS) return;
    taskbar_button_t* btn = &taskbar_buttons[free_slot];
    btn->window = window;
    btn->pressed = 0;
    btn->hover = 0;
    btn->valid = 1;
    btn->width = TASKBAR_BUTTON_WIDTH;
    btn->height = TASKBAR_BUTTON_HEIGHT;
    if (window->title && window->title[0]) safe_strncpy(btn->title, window->title, sizeof(btn->title));
    else btn->title[0] = '\0';
    taskbar_button_count++;
    if (taskbar_button_count > 0) {
        uint32_t visible_count = calculate_visible_button_count();
        if (visible_count > 0 && free_slot >= taskbar_scroll_offset + visible_count)
            taskbar_scroll_offset = free_slot - visible_count + 1;
    }
    taskbar_request_redraw();
}

void taskbar_remove_window(Window* window) {
    if (!taskbar_initialized || !window) return;
    uint32_t found_index = MAX_TASKBAR_BUTTONS;
    uint32_t window_id = window->id;
    if (IS_VALID_WINDOW_PTR(window)) {
        for (uint32_t i = 0; i < MAX_TASKBAR_BUTTONS; i++) {
            if (taskbar_buttons[i].valid && taskbar_buttons[i].window == window) {
                found_index = i; break;
            }
        }
    }
    if (found_index == MAX_TASKBAR_BUTTONS && window_id != 0) {
        for (uint32_t i = 0; i < MAX_TASKBAR_BUTTONS; i++) {
            if (taskbar_buttons[i].valid && taskbar_buttons[i].window &&
                taskbar_buttons[i].window->id == window_id) { found_index = i; break; }
        }
    }
    if (found_index == MAX_TASKBAR_BUTTONS) return;
    taskbar_buttons[found_index].valid = 0;
    taskbar_buttons[found_index].window = NULL;
    taskbar_buttons[found_index].title[0] = '\0';
    taskbar_buttons[found_index].pressed = 0;
    taskbar_buttons[found_index].hover = 0;
    if (taskbar_button_count > 0) taskbar_button_count--;
    uint32_t visible_count = calculate_visible_button_count();
    if (taskbar_scroll_offset > 0 && taskbar_scroll_offset >= taskbar_button_count) {
        if (taskbar_button_count > visible_count) taskbar_scroll_offset = taskbar_button_count - visible_count;
        else taskbar_scroll_offset = 0;
    }
    taskbar_request_redraw();
}

void taskbar_update_window(Window* window) {
    if (!taskbar_initialized || !window) return;
    if (!IS_VALID_WINDOW_PTR(window)) return;
    for (uint32_t i = 0; i < MAX_TASKBAR_BUTTONS; i++) {
        if (is_valid_button_index(i) && taskbar_buttons[i].window &&
            taskbar_buttons[i].window->id == window->id) {
            char new_title[64];
            if (window->title && window->title[0])
                safe_strncpy(new_title, window->title, sizeof(new_title));
            else
                new_title[0] = '\0';

            if (strcmp(taskbar_buttons[i].title, new_title) != 0) {
                safe_strncpy(taskbar_buttons[i].title, new_title, sizeof(taskbar_buttons[i].title));
                taskbar_request_redraw();
            }
            break;
        }
    }
}

void taskbar_scroll_left(void) {
    if (taskbar_scroll_offset > 0) { taskbar_scroll_offset--; taskbar_request_redraw(); }
}
void taskbar_scroll_right(void) {
    uint32_t max_offset = taskbar_button_count > 0 ? taskbar_button_count - 1 : 0;
    uint32_t visible_count = calculate_visible_button_count();
    if (visible_count > 0 && taskbar_scroll_offset < max_offset) {
        if (taskbar_scroll_offset + visible_count < taskbar_button_count) {
            taskbar_scroll_offset++;
            taskbar_request_redraw();
        }
    }
}
uint32_t taskbar_get_scroll_offset(void) { return taskbar_scroll_offset; }
uint32_t taskbar_get_visible_button_count(void) { return calculate_visible_button_count(); }
uint32_t taskbar_get_total_button_count(void) { return taskbar_button_count; }

static void close_date_menu(void) {
    if (date_menu_window) {
        Widget* widget = date_menu_window->first_widget;
        while (widget) {
            if (widget->userdata) { kfree(widget->userdata); widget->userdata = NULL; }
            widget = widget->next;
        }
        if (IS_VALID_WINDOW_PTR(date_menu_window)) wm_destroy_window(date_menu_window);
        date_menu_window = NULL;
    }
    date_menu_visible = 0;
    clock_button_pressed = 0;
    taskbar_request_redraw();
}

static void create_date_menu(void) {
    if (date_menu_visible && date_menu_window) { close_date_menu(); return; }
    uint32_t screen_height = gui_state.screen_height;
    if (screen_height < TASKBAR_HEIGHT + 120) return;
    rtc_datetime_t datetime;
    cmos_read_datetime(&datetime);
    char time_str[16];
    time_str[0] = '0' + (datetime.hours / 10);
    time_str[1] = '0' + (datetime.hours % 10);
    time_str[2] = ':';
    time_str[3] = '0' + (datetime.minutes / 10);
    time_str[4] = '0' + (datetime.minutes % 10);
    time_str[5] = ':';
    time_str[6] = '0' + (datetime.seconds / 10);
    time_str[7] = '0' + (datetime.seconds % 10);
    time_str[8] = '\0';
    char full_date[32];
    format_date_string_full(datetime.day, datetime.month, datetime.year, full_date);
    uint32_t menu_x = clock_button_x - 60;
    uint32_t menu_y = screen_height - TASKBAR_HEIGHT - 120;
    if (menu_x < 2) menu_x = 2;
    if (menu_x > gui_state.screen_width - 180) menu_x = gui_state.screen_width - 180;
    date_menu_window = wm_create_window(L("taskbar.date_time"), menu_x, menu_y, 180, 120,
                                        WINDOW_MOVABLE | WINDOW_HAS_TITLE);
    if (!date_menu_window) return;
    date_menu_visible = 1;
    date_menu_window->closable = 0;
    date_menu_window->in_taskbar = 0;
    date_menu_window->minimizable = 0;
    date_menu_window->y = (int32_t)(screen_height - TASKBAR_HEIGHT - 120);
    taskbar_remove_window(date_menu_window);
    wg_create_label(date_menu_window, L("taskbar.current_time"), 0.1f, 0.25f);
    Widget* time_label = wg_create_label(date_menu_window, time_str, 0.1f, 0.40f);
    wg_create_label(date_menu_window, L("taskbar.date"), 0.1f, 0.6f);
    wg_create_label(date_menu_window, full_date, 0.1f, 0.75f);
    if (time_label) {
        char* stored_time = (char*)kmalloc(16);
        if (stored_time) { safe_strncpy(stored_time, time_str, 16); time_label->userdata = stored_time; }
    }
    wm_focus_window(date_menu_window);
    taskbar_request_redraw();
}
void date_menu_toggle(void) {
    if (date_menu_visible) close_date_menu();
    else {
        if (volume_menu_visible) { extern void volume_menu_force_close(void); volume_menu_force_close(); }
        create_date_menu();
    }
}
uint8_t date_menu_is_visible(void) { return date_menu_visible && (date_menu_window != NULL); }

static uint8_t volume_get_percent(void) {
    if (!audio_is_available()) return 0;
    uint8_t vol = audio_get_master_volume();
    return (uint8_t)(((uint32_t)vol * 100 + 127) / 255);
}

static void volume_slider_changed(Widget* slider, void* userdata) {
    (void)userdata;
    if (!slider) return;
    if (!audio_is_available()) return;
    uint32_t pct = wg_get_slider_value(slider);
    if (pct > 100) pct = 100;
    static uint32_t last_apply_ticks = 0;
    static uint32_t last_pct = 0xFFFFFFFF;
    uint32_t now = timer_get_ticks();
    if (pct == last_pct && (now - last_apply_ticks) < 5) return;
    if ((now - last_apply_ticks) < 5) return;
    last_apply_ticks = now;
    last_pct = pct;
    uint8_t vol = (uint8_t)((pct * 255 + 50) / 100);
    audio_set_master_volume(vol);
    if (g_volume_menu_label && g_volume_menu_label->text) {
        char buf[8];
        int n = (int)pct;
        int pos = 0;
        if (n >= 100) { buf[pos++] = '1'; buf[pos++] = '0'; buf[pos++] = '0'; }
        else {
            if (n >= 10) buf[pos++] = '0' + (n / 10);
            buf[pos++] = '0' + (n % 10);
        }
        buf[pos++] = '%';
        buf[pos] = '\0';
        wg_set_text(g_volume_menu_label, buf);
        taskbar_request_redraw();
    }
}

static void close_volume_menu(void) {
    if (volume_menu_window) {
        Widget* widget = volume_menu_window->first_widget;
        while (widget) {
            if (widget->userdata) { kfree(widget->userdata); widget->userdata = NULL; }
            widget = widget->next;
        }
        if (IS_VALID_WINDOW_PTR(volume_menu_window)) wm_destroy_window(volume_menu_window);
        volume_menu_window = NULL;
    }
    volume_menu_visible = 0;
    g_volume_menu_slider = NULL;
    g_volume_menu_label = NULL;
    volume_button_pressed = 0;
    taskbar_request_redraw();
}
void volume_menu_force_close(void) { close_volume_menu(); }

static void create_volume_menu(void) {
    if (volume_menu_visible && volume_menu_window) { close_volume_menu(); return; }
    uint32_t screen_width  = gui_state.screen_width;
    uint32_t screen_height = gui_state.screen_height;
    if (screen_height < TASKBAR_HEIGHT + VOLUME_MENU_HEIGHT) return;
    uint8_t pct = volume_get_percent();
    int32_t menu_x = (int32_t)volume_button_x + (int32_t)(VOLUME_BUTTON_WIDTH / 2) - (int32_t)(VOLUME_MENU_WIDTH / 2);
    int32_t menu_y = (int32_t)screen_height - TASKBAR_HEIGHT - VOLUME_MENU_HEIGHT;
    if (menu_x < 2) menu_x = 2;
    if (menu_x + VOLUME_MENU_WIDTH > screen_width - 2) menu_x = (int32_t)screen_width - VOLUME_MENU_WIDTH - 2;
    volume_menu_window = wm_create_window(L("taskbar.volume"), (uint32_t)menu_x, (uint32_t)menu_y,
                                          VOLUME_MENU_WIDTH, VOLUME_MENU_HEIGHT,
                                          WINDOW_MOVABLE | WINDOW_HAS_TITLE);
    if (!volume_menu_window) return;
    volume_menu_visible = 1;
    volume_menu_window->closable = 0;
    volume_menu_window->in_taskbar = 0;
    volume_menu_window->minimizable = 0;
    volume_menu_window->y = (int32_t)(screen_height - TASKBAR_HEIGHT - VOLUME_MENU_HEIGHT);
    volume_menu_window->x = menu_x;
    taskbar_remove_window(volume_menu_window);
    Widget* slider = wg_create_slider(volume_menu_window, 0.05f, 0.42f, 0.62f, 0.28f, 0, 100, (uint32_t)pct);
    if (slider) { slider->on_change = volume_slider_changed; slider->userdata = NULL; g_volume_menu_slider = slider; }
    char buf[8];
    int n = (int)pct;
    int pos = 0;
    if (n >= 100) { buf[pos++] = '1'; buf[pos++] = '0'; buf[pos++] = '0'; }
    else { if (n >= 10) buf[pos++] = '0' + (n / 10); buf[pos++] = '0' + (n % 10); }
    buf[pos++] = '%';
    buf[pos] = '\0';
    Widget* label = wg_create_label_aligned(volume_menu_window, buf, 0.74f, 0.42f,
                                             TEXT_ALIGN_LEFT | TEXT_ALIGN_MIDDLE);
    if (label) g_volume_menu_label = label;
    wm_focus_window(volume_menu_window);
    taskbar_request_redraw();
}
void volume_menu_toggle(void) {
    if (!audio_is_available()) { notif_warning(L("taskbar.volume"), L("taskbar.volume.no_device")); return; }
    if (volume_menu_visible) close_volume_menu();
    else { if (date_menu_visible) close_date_menu(); create_volume_menu(); }
}
uint8_t volume_menu_is_visible(void) { return volume_menu_visible && (volume_menu_window != NULL); }

static void update_taskbar_geometry(void) {
    if (!taskbar_initialized) return;
    uint32_t screen_width = gui_state.screen_width;
    uint32_t screen_height = gui_state.screen_height;
    if (screen_width == 0 || screen_height == 0) return;
    uint32_t taskbar_top = screen_height - TASKBAR_HEIGHT;
    start_button_x = 2;
    start_button_y = taskbar_top + 2;
    clock_button_x = screen_width - clock_button_width - 2;
    clock_button_y = taskbar_top + 2;
    volume_button_x = clock_button_x - VOLUME_BUTTON_WIDTH - 4;
    volume_button_y = taskbar_top + 2;
    layout_button_x = volume_button_x - LAYOUT_IND_WIDTH - 4;
    layout_button_y = taskbar_top + 2;

    uint32_t max_visible_buttons = (screen_width - START_BUTTON_WIDTH - clock_button_width
                                    - VOLUME_BUTTON_WIDTH - LAYOUT_IND_WIDTH - 24) /
                                  (TASKBAR_BUTTON_WIDTH + TASKBAR_BUTTON_SPACING);
    scroll_buttons_visible = (taskbar_button_count > max_visible_buttons);
    uint32_t first_button_x = START_BUTTON_WIDTH + 5;
    uint32_t visible_button_count = max_visible_buttons;
    if (scroll_buttons_visible) {
        scroll_left_button_x = first_button_x;
        scroll_right_button_x = layout_button_x - TASKBAR_SCROLL_BUTTON_WIDTH - 5;
        scroll_button_y = start_button_y;
        first_button_x += TASKBAR_SCROLL_BUTTON_WIDTH + TASKBAR_BUTTON_SPACING;
        visible_button_count = (scroll_right_button_x - first_button_x) / (TASKBAR_BUTTON_WIDTH + TASKBAR_BUTTON_SPACING);
    }
    if (taskbar_scroll_offset + visible_button_count > taskbar_button_count) {
        if (taskbar_button_count > visible_button_count) taskbar_scroll_offset = taskbar_button_count - visible_button_count;
        else taskbar_scroll_offset = 0;
    }
    uint32_t current_x = first_button_x;
    uint32_t buttons_placed = 0;
    for (uint32_t i = 0; i < MAX_TASKBAR_BUTTONS; i++) {
        if (is_valid_button_index(i)) { taskbar_buttons[i].x = 0; taskbar_buttons[i].y = 0; }
    }
    for (uint32_t i = taskbar_scroll_offset; i < MAX_TASKBAR_BUTTONS && buttons_placed < visible_button_count; i++) {
        if (!is_valid_button_index(i)) continue;
        taskbar_buttons[i].x = current_x;
        taskbar_buttons[i].y = start_button_y;
        taskbar_buttons[i].width = TASKBAR_BUTTON_WIDTH;
        taskbar_buttons[i].height = TASKBAR_BUTTON_HEIGHT;
        current_x += TASKBAR_BUTTON_WIDTH + TASKBAR_BUTTON_SPACING;
        buttons_placed++;
    }
}

uint8_t taskbar_find_button_at(uint32_t x, uint32_t y, Window** window) {
    if (!taskbar_initialized || !window) return 0;
    uint32_t screen_height = gui_state.screen_height;
    if (screen_height == 0) return 0;
    uint32_t taskbar_top = screen_height - TASKBAR_HEIGHT;
    if (y < taskbar_top) return 0;
    update_taskbar_geometry();
    if (x >= start_button_x && x < start_button_x + START_BUTTON_WIDTH &&
        y >= start_button_y && y < start_button_y + TASKBAR_BUTTON_HEIGHT) { *window = NULL; return 1; }
    if (x >= clock_button_x && x < clock_button_x + clock_button_width &&
        y >= clock_button_y && y < clock_button_y + TASKBAR_BUTTON_HEIGHT) { *window = (Window*)3; return 1; }
    if (x >= volume_button_x && x < volume_button_x + VOLUME_BUTTON_WIDTH &&
        y >= volume_button_y && y < volume_button_y + TASKBAR_BUTTON_HEIGHT) { *window = (Window*)4; return 1; }
    if (x >= layout_button_x && x < layout_button_x + LAYOUT_IND_WIDTH &&
        y >= layout_button_y && y < layout_button_y + TASKBAR_BUTTON_HEIGHT) { *window = (Window*)5; return 1; }
    if (scroll_buttons_visible) {
        if (x >= scroll_left_button_x && x < scroll_left_button_x + TASKBAR_SCROLL_BUTTON_WIDTH &&
            y >= scroll_button_y && y < scroll_button_y + TASKBAR_BUTTON_HEIGHT) { *window = (Window*)1; return 1; }
        if (x >= scroll_right_button_x && x < scroll_right_button_x + TASKBAR_SCROLL_BUTTON_WIDTH &&
            y >= scroll_button_y && y < scroll_button_y + TASKBAR_BUTTON_HEIGHT) { *window = (Window*)2; return 1; }
    }
    for (uint32_t i = 0; i < MAX_TASKBAR_BUTTONS; i++) {
        if (!is_valid_button_index(i)) continue;
        if (taskbar_buttons[i].x == 0) continue;
        if (x >= taskbar_buttons[i].x && x < taskbar_buttons[i].x + taskbar_buttons[i].width &&
            y >= taskbar_buttons[i].y && y < taskbar_buttons[i].y + taskbar_buttons[i].height) {
            Window* win = taskbar_buttons[i].window;
            if (!IS_VALID_WINDOW_PTR(win)) { taskbar_buttons[i].valid = 0; taskbar_buttons[i].window = NULL; return 0; }
            *window = win;
            return 1;
        }
    }
    return 0;
}

void taskbar_handle_event(event_t* event) {
    if (!taskbar_initialized || taskbar_disabled) return;
    if (!event) return;
    update_taskbar_geometry();
    uint32_t mx = event->data1;
    uint32_t my = event->data2 & 0xFFFF;
    uint32_t button = (event->data2 >> 16) & 0xFF;

    if (event->type == EVENT_MOUSE_CLICK && button == 0) {
        Window* clicked_window = NULL;
        if (taskbar_find_button_at(mx, my, &clicked_window)) {
            if (clicked_window == NULL) { start_button_pressed = 1; start_menu_toggle(); taskbar_request_redraw(); }
            else if (clicked_window == (Window*)1) { scroll_left_pressed = 1; taskbar_scroll_left(); }
            else if (clicked_window == (Window*)2) { scroll_right_pressed = 1; taskbar_scroll_right(); }
            else if (clicked_window == (Window*)3) { clock_button_pressed = 1; date_menu_toggle(); }
            else if (clicked_window == (Window*)4) { volume_button_pressed = 1; volume_menu_toggle(); }
            else if (clicked_window == (Window*)5) { layout_button_pressed = 1; keyboard_toggle_layout(); taskbar_request_redraw(); }
            else {
                if (!IS_VALID_WINDOW_PTR(clicked_window)) {
                    for (uint32_t i = 0; i < MAX_TASKBAR_BUTTONS; i++) {
                        if (taskbar_buttons[i].window == clicked_window) {
                            taskbar_buttons[i].valid = 0;
                            taskbar_buttons[i].window = NULL;
                            taskbar_buttons[i].title[0] = '\0';
                        }
                    }
                    taskbar_request_redraw();
                    return;
                }
                for (uint32_t i = 0; i < MAX_TASKBAR_BUTTONS; i++) {
                    if (is_valid_button_index(i) && taskbar_buttons[i].window &&
                        taskbar_buttons[i].window->id == clicked_window->id) {
                        taskbar_buttons[i].pressed = 1;
                        taskbar_request_redraw();
                        if (clicked_window->minimized) wm_restore_window(clicked_window);
                        else {
                            if (clicked_window->focused) wm_minimize_window(clicked_window);
                            else wm_focus_window(clicked_window);
                        }
                        return;
                    }
                }
            }
        }
    }
    else if (event->type == EVENT_MOUSE_WHEEL) {
        if (scroll_buttons_visible) {
            int32_t delta = (event->data2 & 0x80000000) ? -1 : 1;
            if (delta > 0) taskbar_scroll_right();
            else taskbar_scroll_left();
        }
    }
    else if (event->type == EVENT_MOUSE_RELEASE) {
        if (button == 0) {
            uint8_t changed = 0;
            if (start_button_pressed) { start_button_pressed = 0; changed = 1; }
            if (scroll_left_pressed) { scroll_left_pressed = 0; changed = 1; }
            if (scroll_right_pressed) { scroll_right_pressed = 0; changed = 1; }
            if (clock_button_pressed) { clock_button_pressed = 0; changed = 1; }
            if (volume_button_pressed) { volume_button_pressed = 0; changed = 1; }
            if (layout_button_pressed) { layout_button_pressed = 0; changed = 1; }
            for (uint32_t i = 0; i < MAX_TASKBAR_BUTTONS; i++) {
                if (taskbar_buttons[i].valid && taskbar_buttons[i].pressed) {
                    taskbar_buttons[i].pressed = 0;
                    changed = 1;
                }
            }
            if (changed) taskbar_request_redraw();
        }
    }
    else if (event->type == EVENT_MOUSE_MOVE) {
        uint32_t screen_height = gui_state.screen_height;
        uint32_t taskbar_top = screen_height - TASKBAR_HEIGHT;
        start_button_y = taskbar_top + 2;
        scroll_button_y = start_button_y;
        clock_button_y = start_button_y;
        volume_button_y = start_button_y;
        layout_button_y = start_button_y;
        update_taskbar_geometry();

        uint8_t changed = 0;

        uint8_t new_start_hover = (mx >= start_button_x && mx < start_button_x + START_BUTTON_WIDTH &&
                                   my >= start_button_y && my < start_button_y + TASKBAR_BUTTON_HEIGHT) ? 1 : 0;
        if (new_start_hover != start_button_hover) { start_button_hover = new_start_hover; changed = 1; }

        uint8_t new_clock_hover = (mx >= clock_button_x && mx < clock_button_x + clock_button_width &&
                                   my >= clock_button_y && my < clock_button_y + TASKBAR_BUTTON_HEIGHT) ? 1 : 0;
        if (new_clock_hover != clock_button_hover) { clock_button_hover = new_clock_hover; changed = 1; }

        uint8_t new_volume_hover = (mx >= volume_button_x && mx < volume_button_x + VOLUME_BUTTON_WIDTH &&
                                    my >= volume_button_y && my < volume_button_y + TASKBAR_BUTTON_HEIGHT) ? 1 : 0;
        if (new_volume_hover != volume_button_hover) { volume_button_hover = new_volume_hover; changed = 1; }

        uint8_t new_layout_hover = (mx >= layout_button_x && mx < layout_button_x + LAYOUT_IND_WIDTH &&
                                    my >= layout_button_y && my < layout_button_y + TASKBAR_BUTTON_HEIGHT) ? 1 : 0;
        if (new_layout_hover != layout_button_hover) { layout_button_hover = new_layout_hover; changed = 1; }

        if (scroll_buttons_visible) {
            uint8_t new_sl = (mx >= scroll_left_button_x && mx < scroll_left_button_x + TASKBAR_SCROLL_BUTTON_WIDTH &&
                              my >= scroll_button_y && my < scroll_button_y + TASKBAR_BUTTON_HEIGHT) ? 1 : 0;
            if (new_sl != scroll_left_hover) { scroll_left_hover = new_sl; changed = 1; }
            uint8_t new_sr = (mx >= scroll_right_button_x && mx < scroll_right_button_x + TASKBAR_SCROLL_BUTTON_WIDTH &&
                              my >= scroll_button_y && my < scroll_button_y + TASKBAR_BUTTON_HEIGHT) ? 1 : 0;
            if (new_sr != scroll_right_hover) { scroll_right_hover = new_sr; changed = 1; }
        }

        for (uint32_t i = 0; i < MAX_TASKBAR_BUTTONS; i++) {
            if (!is_valid_button_index(i)) continue;
            if (taskbar_buttons[i].x == 0) {
                if (taskbar_buttons[i].hover) { taskbar_buttons[i].hover = 0; changed = 1; }
                continue;
            }
            uint8_t new_hover = (mx >= taskbar_buttons[i].x && mx < taskbar_buttons[i].x + taskbar_buttons[i].width &&
                                 my >= taskbar_buttons[i].y && my < taskbar_buttons[i].y + taskbar_buttons[i].height) ? 1 : 0;
            if (new_hover != taskbar_buttons[i].hover) { taskbar_buttons[i].hover = new_hover; changed = 1; }
        }

        if (changed) taskbar_request_redraw();
    }
}

static void draw_volume_icon(uint32_t button_x, uint32_t button_y, uint32_t color) {
    uint32_t cx = button_x + (VOLUME_BUTTON_WIDTH / 2);
    uint32_t cy = button_y + (TASKBAR_BUTTON_HEIGHT / 2);
    vesa_draw_rect(cx - 6, cy - 2, 3, 5, color);
    vesa_draw_rect(cx - 3, cy - 3, 1, 7, color);
    vesa_draw_rect(cx - 2, cy - 4, 1, 9, color);
    vesa_draw_rect(cx - 1, cy - 5, 1, 11, color);
    uint8_t available = audio_is_available();
    uint8_t vol = available ? audio_get_master_volume() : 0;
    uint8_t waves = 0;
    if (available && vol > 0) {
        if (vol < 64) waves = 1;
        else if (vol < 128) waves = 2;
        else if (vol < 192) waves = 3;
        else waves = 4;
    }
    for (uint8_t w = 0; w < waves; w++) {
        uint32_t dist = 2 + w * 2;
        uint32_t wx = cx + dist;
        uint32_t h = dist + 1;
        vesa_draw_rect(wx, cy - h, 1, 1, color);
        vesa_draw_rect(wx, cy - h + 1, 1, 1, color);
        vesa_draw_rect(wx, cy, 1, 1, color);
        vesa_draw_rect(wx, cy + h - 1, 1, 1, color);
        vesa_draw_rect(wx, cy + h, 1, 1, color);
    }
    if (!available || vol == 0) {
        uint32_t cross_color = 0xFF4040;
        vesa_draw_line(cx + 2, cy - 3, cx + 8, cy + 3, cross_color);
        vesa_draw_line(cx + 8, cy - 3, cx + 2, cy + 3, cross_color);
    }
}

void taskbar_render(void) {
    if (!taskbar_initialized || taskbar_disabled) return;
    uint32_t screen_width = gui_state.screen_width;
    uint32_t screen_height = gui_state.screen_height;
    if (screen_width == 0 || screen_height == 0) return;
    uint32_t taskbar_top = screen_height - TASKBAR_HEIGHT;
    update_taskbar_geometry();
    update_time_from_rtc();
    if (date_menu_visible) update_date_menu_time();

    vesa_draw_rect(0, taskbar_top, screen_width, TASKBAR_HEIGHT, TASKBAR_COLOR);
    vesa_draw_rect(0, taskbar_top, screen_width, 1, TASKBAR_SHADOW);
    vesa_draw_rect(0, taskbar_top + 1, screen_width, 1, TASKBAR_HIGHLIGHT);

    uint32_t start_color;
    if (start_button_pressed) start_color = TASKBAR_BUTTON_ACTIVE;
    else if (start_button_hover) start_color = TASKBAR_BUTTON_HOVER;
    else if (start_menu_is_visible()) start_color = TASKBAR_BUTTON_ACTIVE;
    else start_color = TASKBAR_BUTTON_COLOR;

    vesa_draw_rect(start_button_x, start_button_y, START_BUTTON_WIDTH, TASKBAR_BUTTON_HEIGHT, start_color);
    uint32_t start_border = start_button_pressed ? GUI_ACCENT_DARK : TASKBAR_HIGHLIGHT;
    vesa_draw_rect(start_button_x, start_button_y, START_BUTTON_WIDTH, 1, start_border);
    vesa_draw_rect(start_button_x, start_button_y + TASKBAR_BUTTON_HEIGHT - 1, START_BUTTON_WIDTH, 1, start_border);
    vesa_draw_rect(start_button_x, start_button_y, 1, TASKBAR_BUTTON_HEIGHT, start_border);
    vesa_draw_rect(start_button_x + START_BUTTON_WIDTH - 1, start_button_y, 1, TASKBAR_BUTTON_HEIGHT, start_border);
    gui_draw_text(start_button_x + 8, start_button_y + 4, "taskbar.start", 16, TASKBAR_TEXT_COLOR);

    if (scroll_buttons_visible) {
        uint32_t left_color = scroll_left_pressed ? TASKBAR_BUTTON_ACTIVE :
                             (scroll_left_hover ? TASKBAR_BUTTON_HOVER : TASKBAR_BUTTON_COLOR);
        vesa_draw_rect(scroll_left_button_x, scroll_button_y, TASKBAR_SCROLL_BUTTON_WIDTH, TASKBAR_BUTTON_HEIGHT, left_color);
        uint32_t arrow_left_x = scroll_left_button_x + 7;
        uint32_t arrow_left_y = scroll_button_y + 10;
        for (uint8_t i = 0; i < 5; i++)
            vesa_draw_rect(arrow_left_x + 4 - i, arrow_left_y + i, 1, 5 - i * 2, TASKBAR_TEXT_COLOR);

        uint32_t right_color = scroll_right_pressed ? TASKBAR_BUTTON_ACTIVE :
                              (scroll_right_hover ? TASKBAR_BUTTON_HOVER : TASKBAR_BUTTON_COLOR);
        vesa_draw_rect(scroll_right_button_x, scroll_button_y, TASKBAR_SCROLL_BUTTON_WIDTH, TASKBAR_BUTTON_HEIGHT, right_color);
        uint32_t arrow_right_x = scroll_right_button_x + 7;
        uint32_t arrow_right_y = scroll_button_y + 10;
        for (uint8_t i = 0; i < 5; i++)
            vesa_draw_rect(arrow_right_x + i, arrow_right_y + i, 1, 5 - i * 2, TASKBAR_TEXT_COLOR);

        vesa_draw_rect(scroll_left_button_x, scroll_button_y, TASKBAR_SCROLL_BUTTON_WIDTH, 1, TASKBAR_HIGHLIGHT);
        vesa_draw_rect(scroll_left_button_x, scroll_button_y + TASKBAR_BUTTON_HEIGHT - 1, TASKBAR_SCROLL_BUTTON_WIDTH, 1, TASKBAR_HIGHLIGHT);
        vesa_draw_rect(scroll_left_button_x, scroll_button_y, 1, TASKBAR_BUTTON_HEIGHT, TASKBAR_HIGHLIGHT);
        vesa_draw_rect(scroll_left_button_x + TASKBAR_SCROLL_BUTTON_WIDTH - 1, scroll_button_y, 1, TASKBAR_BUTTON_HEIGHT, TASKBAR_HIGHLIGHT);
        vesa_draw_rect(scroll_right_button_x, scroll_button_y, TASKBAR_SCROLL_BUTTON_WIDTH, 1, TASKBAR_HIGHLIGHT);
        vesa_draw_rect(scroll_right_button_x, scroll_button_y + TASKBAR_BUTTON_HEIGHT - 1, TASKBAR_SCROLL_BUTTON_WIDTH, 1, TASKBAR_HIGHLIGHT);
        vesa_draw_rect(scroll_right_button_x, scroll_button_y, 1, TASKBAR_BUTTON_HEIGHT, TASKBAR_HIGHLIGHT);
        vesa_draw_rect(scroll_right_button_x + TASKBAR_SCROLL_BUTTON_WIDTH - 1, scroll_button_y, 1, TASKBAR_BUTTON_HEIGHT, TASKBAR_HIGHLIGHT);
    }

    if (taskbar_button_count > 0) {
        for (uint32_t i = 0; i < MAX_TASKBAR_BUTTONS; i++) {
            if (!is_valid_button_index(i)) continue;
            if (taskbar_buttons[i].x == 0) continue;
            Window* win = taskbar_buttons[i].window;
            if (!IS_VALID_WINDOW_PTR(win)) { taskbar_buttons[i].valid = 0; taskbar_buttons[i].window = NULL; continue; }
            uint32_t btn_color;
            if (taskbar_buttons[i].pressed) btn_color = TASKBAR_BUTTON_ACTIVE;
            else if (taskbar_buttons[i].hover) btn_color = TASKBAR_BUTTON_HOVER;
            else if (win->focused && !win->minimized) btn_color = TASKBAR_BUTTON_ACTIVE;
            else if (win->minimized) btn_color = 0x252526;
            else btn_color = TASKBAR_BUTTON_COLOR;
            vesa_draw_rect(taskbar_buttons[i].x, taskbar_buttons[i].y, taskbar_buttons[i].width, taskbar_buttons[i].height, btn_color);
            uint32_t btn_border = taskbar_buttons[i].pressed ? GUI_ACCENT_DARK : TASKBAR_HIGHLIGHT;
            vesa_draw_rect(taskbar_buttons[i].x, taskbar_buttons[i].y, taskbar_buttons[i].width, 1, btn_border);
            vesa_draw_rect(taskbar_buttons[i].x, taskbar_buttons[i].y + taskbar_buttons[i].height - 1, taskbar_buttons[i].width, 1, btn_border);
            vesa_draw_rect(taskbar_buttons[i].x, taskbar_buttons[i].y, 1, taskbar_buttons[i].height, btn_border);
            vesa_draw_rect(taskbar_buttons[i].x + taskbar_buttons[i].width - 1, taskbar_buttons[i].y, 1, taskbar_buttons[i].height, btn_border);
            if (taskbar_buttons[i].title[0]) {
                uint32_t max_chars = (TASKBAR_BUTTON_WIDTH - 10) / 8;
                if (max_chars < 3) max_chars = 3;
                char display_text[64];
                safe_strncpy(display_text, taskbar_buttons[i].title, max_chars + 1);
                uint32_t title_len = 0;
                while (taskbar_buttons[i].title[title_len]) title_len++;
                if (max_chars < title_len && max_chars >= 3) {
                    display_text[max_chars - 1] = '.';
                    display_text[max_chars - 2] = '.';
                    display_text[max_chars - 3] = '.';
                    display_text[max_chars] = '\0';
                }
                uint32_t text_color = TASKBAR_TEXT_COLOR;
                if (win->minimized) text_color = 0x888888;
                font_draw_active(taskbar_buttons[i].x + 5, taskbar_buttons[i].y + 4, display_text, 16, text_color);
            }
        }
    }

    {
        uint32_t color;
        if (layout_button_pressed) color = TASKBAR_BUTTON_ACTIVE;
        else if (layout_button_hover) color = TASKBAR_BUTTON_HOVER;
        else color = TASKBAR_BUTTON_COLOR;
        vesa_draw_rect(layout_button_x, layout_button_y, LAYOUT_IND_WIDTH, TASKBAR_BUTTON_HEIGHT, color);
        uint32_t bdr = layout_button_pressed ? GUI_ACCENT_DARK : TASKBAR_HIGHLIGHT;
        vesa_draw_rect(layout_button_x, layout_button_y, LAYOUT_IND_WIDTH, 1, bdr);
        vesa_draw_rect(layout_button_x, layout_button_y + TASKBAR_BUTTON_HEIGHT - 1, LAYOUT_IND_WIDTH, 1, bdr);
        vesa_draw_rect(layout_button_x, layout_button_y, 1, TASKBAR_BUTTON_HEIGHT, bdr);
        vesa_draw_rect(layout_button_x + LAYOUT_IND_WIDTH - 1, layout_button_y, 1, TASKBAR_BUTTON_HEIGHT, bdr);

        char short_code[4];
        layout_short_code(keymap_get_active_code(), short_code);
        pfont_t* pf = (pfont_t*)font_active_for_size(16);
        if (pf) {
            int lh = (int)font_line_height(pf);
            int ty = (int)layout_button_y + (int)(TASKBAR_BUTTON_HEIGHT - lh) / 2;
            if (ty < (int)layout_button_y + 1) ty = (int)layout_button_y + 1;
            int tw = font_measure_text(pf, short_code);
            int tx = (int)layout_button_x + (int)(LAYOUT_IND_WIDTH - tw) / 2;
            font_draw_active((uint32_t)tx, (uint32_t)ty, short_code, 16, TASKBAR_TEXT_COLOR);
        }
    }

    uint32_t volume_color;
    if (volume_button_pressed) volume_color = TASKBAR_BUTTON_ACTIVE;
    else if (volume_button_hover) volume_color = TASKBAR_BUTTON_HOVER;
    else if (volume_menu_is_visible()) volume_color = TASKBAR_BUTTON_ACTIVE;
    else volume_color = TASKBAR_BUTTON_COLOR;
    vesa_draw_rect(volume_button_x, volume_button_y, VOLUME_BUTTON_WIDTH, TASKBAR_BUTTON_HEIGHT, volume_color);
    uint32_t volume_border = volume_button_pressed ? GUI_ACCENT_DARK : TASKBAR_HIGHLIGHT;
    vesa_draw_rect(volume_button_x, volume_button_y, VOLUME_BUTTON_WIDTH, 1, volume_border);
    vesa_draw_rect(volume_button_x, volume_button_y + TASKBAR_BUTTON_HEIGHT - 1, VOLUME_BUTTON_WIDTH, 1, volume_border);
    vesa_draw_rect(volume_button_x, volume_button_y, 1, TASKBAR_BUTTON_HEIGHT, volume_border);
    vesa_draw_rect(volume_button_x + VOLUME_BUTTON_WIDTH - 1, volume_button_y, 1, TASKBAR_BUTTON_HEIGHT, volume_border);
    draw_volume_icon(volume_button_x, volume_button_y, TASKBAR_TEXT_COLOR);

    uint32_t clock_color;
    if (clock_button_pressed) clock_color = TASKBAR_BUTTON_ACTIVE;
    else if (clock_button_hover) clock_color = TASKBAR_BUTTON_HOVER;
    else if (date_menu_is_visible()) clock_color = TASKBAR_BUTTON_ACTIVE;
    else clock_color = TASKBAR_BUTTON_COLOR;
    vesa_draw_rect(clock_button_x, clock_button_y, clock_button_width, TASKBAR_BUTTON_HEIGHT, clock_color);
    uint32_t clock_border = clock_button_pressed ? GUI_ACCENT_DARK : TASKBAR_HIGHLIGHT;
    vesa_draw_rect(clock_button_x, clock_button_y, clock_button_width, 1, clock_border);
    vesa_draw_rect(clock_button_x, clock_button_y + TASKBAR_BUTTON_HEIGHT - 1, clock_button_width, 1, clock_border);
    vesa_draw_rect(clock_button_x, clock_button_y, 1, TASKBAR_BUTTON_HEIGHT, clock_border);
    vesa_draw_rect(clock_button_x + clock_button_width - 1, clock_button_y, 1, TASKBAR_BUTTON_HEIGHT, clock_border);
    {
        const pfont_t* cpf = font_active_for_size(16);
        int cw = cpf ? font_measure_text((pfont_t*)cpf, clock_text) : 40;
        uint32_t time_x = clock_button_x + (clock_button_width - cw) / 2;
        font_draw_active(time_x, clock_button_y + 4, clock_text, 16, TASKBAR_TEXT_COLOR);
    }

    if (scroll_buttons_visible && taskbar_button_count > 0) {
        uint32_t visible_count = calculate_visible_button_count();
        if (visible_count > 0 && taskbar_button_count > visible_count) {
            uint32_t indicator_width = 200;
            uint32_t indicator_height = 4;
            uint32_t indicator_x = (screen_width - indicator_width) / 2;
            uint32_t indicator_y = screen_height - 4;
            vesa_draw_rect(indicator_x, indicator_y, indicator_width, indicator_height, 0x505054);
            uint32_t slider_width = (indicator_width * visible_count) / taskbar_button_count;
            if (slider_width < 20) slider_width = 20;
            uint32_t max_offset = taskbar_button_count - visible_count;
            if (max_offset > 0) {
                uint32_t slider_pos = (indicator_width - slider_width) * taskbar_scroll_offset / max_offset;
                vesa_draw_rect(indicator_x + slider_pos, indicator_y, slider_width, indicator_height, GUI_ACCENT_DARK);
                vesa_draw_rect(indicator_x, indicator_y + indicator_height, indicator_width, 1, 0x252526);
            }
        }
    }

    if (taskbar_needs_redraw) {
        vesa_mark_dirty(0, taskbar_top, screen_width, TASKBAR_HEIGHT);
        taskbar_needs_redraw = 0;
    }
}

void taskbar_enable(void) {
    if (taskbar_initialized) {
        taskbar_disabled = 0;
        update_taskbar_geometry();
        taskbar_request_redraw();
        vesa_mark_dirty(0, gui_state.screen_height - TASKBAR_HEIGHT,
                        gui_state.screen_width, TASKBAR_HEIGHT);
    }
}
void taskbar_disable(void) {
    if (taskbar_initialized) {
        taskbar_disabled = 1;
        vesa_draw_rect(0, gui_state.screen_height - TASKBAR_HEIGHT,
                       gui_state.screen_width, TASKBAR_HEIGHT, 0x000000);
        vesa_mark_dirty(0, gui_state.screen_height - TASKBAR_HEIGHT,
                        gui_state.screen_width, TASKBAR_HEIGHT);
    }
}