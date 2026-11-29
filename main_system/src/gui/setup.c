#include "gui/setup.h"
#include "gui/gui.h"
#include "drivers/vesa.h"
#include "drivers/serial.h"
#include "drivers/timer.h"
#include "fs/vfs.h"
#include "kernel/memory.h"
#include "kernel/lang.h"
#include "kernel/keymap.h"
#include "drivers/keyboard.h"
#include "lib/string.h"
#include "lib/mini_printf.h"
#include "gui/login.h"
#include "kernel/auth.h"

#define SETUP_LANG_MAX 16

static Window* setup_window = NULL;
static Widget* autologin_checkbox = NULL;
static uint8_t setup_complete = 0;
static uint8_t setup_success = 0;

uint8_t setup_finished = 0;

static uint8_t autologin_enabled = 0;
static char entered_username[64];
static char entered_password[64];
static char entered_pcname[64];
static char entered_password_hint[128];

static lang_available_t available_langs[SETUP_LANG_MAX];
static int available_lang_count = 0;
static int selected_lang_index = 0;

typedef enum {
    STAGE_LANGUAGE,
    STAGE_WELCOME,
    STAGE_USER_INFO,
    STAGE_PASSWORD,
    STAGE_CONFIRM,
    STAGE_PROGRESS,
    STAGE_COMPLETE
} setup_stage_t;

static setup_stage_t current_stage = STAGE_LANGUAGE;

static Widget* welcome_next_btn = NULL;
static Widget* lang_dropdown = NULL;
static Widget* lang_next_btn = NULL;
static Widget* lang_title_lbl = NULL;
static Widget* lang_line1_lbl = NULL;
static Widget* lang_line2_lbl = NULL;
static Widget* lang_label_lbl = NULL;
static Widget* userinfo_pcname_input = NULL;
static Widget* userinfo_username_input = NULL;
static Widget* userinfo_next_btn = NULL;
static Widget* password_pass_input = NULL;
static Widget* password_confirm_input = NULL;
static Widget* password_hint_input = NULL;
static Widget* password_back_btn = NULL;
static Widget* password_next_btn = NULL;
static Widget* password_error_label = NULL;
static Widget* confirm_username_label = NULL;
static Widget* confirm_pcname_label = NULL;
static Widget* confirm_password_label = NULL;
static Widget* confirm_hint_label = NULL;
static Widget* confirm_back_btn = NULL;
static Widget* confirm_create_btn = NULL;
static Widget* progress_bar = NULL;
static Widget* progress_label = NULL;
static Widget* complete_continue_btn = NULL;

static void clear_window_widgets(void);
static int user_exists(const char* username);
static void update_progress(uint32_t percent, const char* status_key);
static void do_apply_settings(void);

static void create_language_stage(void);
static void create_welcome_stage(void);
static void create_user_info_stage(void);
static void create_password_stage(void);
static void create_confirm_stage(void);
static void create_progress_stage(void);
static void create_complete_stage(void);

static void on_language_next(Widget* btn, void* userdata);
static void on_welcome_next(Widget* btn, void* userdata);
static void on_userinfo_next(Widget* btn, void* userdata);
static void on_password_next(Widget* btn, void* userdata);
static void on_password_back(Widget* btn, void* userdata);
static void on_confirm_back(Widget* btn, void* userdata);
static void on_confirm_create(Widget* btn, void* userdata);
static void on_complete_continue(Widget* btn, void* userdata);

static void clear_window_widgets(void) {
    if (!setup_window) return;
    Widget* w = setup_window->first_widget;
    while (w) {
        Widget* next = w->next;
        wg_destroy_widget(w);
        w = next;
    }
    setup_window->first_widget = NULL;
    setup_window->last_widget = NULL;
    lang_title_lbl = NULL;
    lang_line1_lbl = NULL;
    lang_line2_lbl = NULL;
    lang_label_lbl = NULL;
    lang_dropdown = NULL;
    lang_next_btn = NULL;
}

static int user_exists(const char* username) {
    return auth_user_exists(username);
}

static void update_progress(uint32_t percent, const char* status_key) {
    if (progress_bar) {
        wg_set_progressbar_value(progress_bar, percent);
    }
    if (progress_label) {
        char text[256];
        snprintf(text, sizeof(text), "%s %d%%", L(status_key), percent);
        wg_set_text(progress_label, text);
    }
    if (setup_window) {
        setup_window->needs_redraw = 1;
        gui_render();
        if (vesa_is_double_buffer_enabled()) vesa_swap_buffers();
    }
}

static int find_available_lang_index(const char* code) {
    if (!code) return 0;
    for (int i = 0; i < available_lang_count; i++) {
        if (strcmp(available_langs[i].code, code) == 0) return i;
    }
    return 0;
}

static void setup_set_window_title(const char* new_title) {
    if (!setup_window || !new_title) return;
    if (setup_window->title) {
        kfree(setup_window->title);
        setup_window->title = NULL;
    }
    uint32_t len = (uint32_t)strlen(new_title);
    setup_window->title = (char*)kmalloc(len + 1);
    if (setup_window->title) {
        for (uint32_t i = 0; i < len; i++) setup_window->title[i] = new_title[i];
        setup_window->title[len] = '\0';
    }
    setup_window->needs_redraw = 1;
}

static void refresh_language_stage_texts(void) {
    if (setup_window) {
        setup_set_window_title(L("setup.title"));
    }
    if (lang_title_lbl) wg_set_text(lang_title_lbl, L("setup.lang.title"));
    if (lang_line1_lbl) wg_set_text(lang_line1_lbl, L("setup.lang.line1"));
    if (lang_line2_lbl) wg_set_text(lang_line2_lbl, L("setup.lang.line2"));
    if (lang_label_lbl) wg_set_text(lang_label_lbl, L("setup.lang.label"));
    if (lang_next_btn)  wg_set_text(lang_next_btn,  L("setup.btn.next"));
    if (setup_window) {
        setup_window->needs_redraw = 1;
    }
    gui_force_redraw();
    vesa_mark_dirty_all();
}

static void on_lang_dropdown_changed(Widget* dd, void* userdata) {
    (void)userdata;
    if (!dd || dd->type != WIDGET_DROPDOWN) return;
    uint32_t idx = wg_dropdown_get_selected(dd);
    if ((int)idx >= available_lang_count) return;

    const char* new_code = available_langs[idx].code;
    const char* cur_code = lang_code_str(lang_get());
    if (strcmp(new_code, cur_code) == 0) return;

    selected_lang_index = (int)idx;
    lang_set_code(new_code);
    lang_save_global(new_code);

    serial_puts("[SETUP] Language applied at runtime: ");
    serial_puts(new_code);
    serial_puts("\n");

    refresh_language_stage_texts();
}

static void create_language_stage(void) {
    clear_window_widgets();

    available_lang_count = lang_scan_available(available_langs, SETUP_LANG_MAX);
    if (available_lang_count <= 0) {
        available_langs[0].code[0] = 'e';
        available_langs[0].code[1] = 'n';
        available_langs[0].code[2] = '\0';
        strncpy(available_langs[0].display, "English", 31);
        available_langs[0].display[31] = '\0';
        available_lang_count = 1;
    }

    const char* current_code = lang_code_str(lang_get());
    selected_lang_index = find_available_lang_index(current_code);

    lang_title_lbl = wg_create_label_aligned(setup_window, L("setup.lang.title"),
                                             0.5f, 0.15f, TEXT_ALIGN_CENTER);
    lang_line1_lbl = wg_create_label_aligned(setup_window, L("setup.lang.line1"),
                                             0.5f, 0.25f, TEXT_ALIGN_CENTER);
    lang_line2_lbl = wg_create_label_aligned(setup_window, L("setup.lang.line2"),
                                             0.5f, 0.32f, TEXT_ALIGN_CENTER);

    lang_label_lbl = wg_create_label(setup_window, L("setup.lang.label"), 0.15f, 0.48f);

    lang_dropdown = wg_create_dropdown(setup_window, 0.38f, 0.46f, 0.52f, 0.08f, 4);
    if (lang_dropdown) {
        for (int i = 0; i < available_lang_count; i++) {
            wg_dropdown_add_item(lang_dropdown, available_langs[i].display,
                                 (void*)(uintptr_t)i);
        }
        wg_dropdown_set_selected(lang_dropdown, (uint32_t)selected_lang_index);
        lang_dropdown->on_change = on_lang_dropdown_changed;
    }

    lang_next_btn = wg_create_button(setup_window, L("setup.btn.next"),
                                     0.75f, 0.85f, 0.2f, 0.08f,
                                     on_language_next, NULL);
}

static void on_language_next(Widget* btn, void* userdata) {
    (void)btn;
    (void)userdata;
    current_stage = STAGE_WELCOME;
    create_welcome_stage();
}

static void create_welcome_stage(void) {
    clear_window_widgets();

    wg_create_label_aligned(setup_window, L("setup.welcome_title"), 0.5f, 0.25f, TEXT_ALIGN_CENTER);
    wg_create_label_aligned(setup_window, L("setup.welcome_line1"), 0.5f, 0.38f, TEXT_ALIGN_CENTER);
    wg_create_label_aligned(setup_window, L("setup.welcome_line2"), 0.5f, 0.45f, TEXT_ALIGN_CENTER);
    wg_create_label_aligned(setup_window, L("setup.welcome_line3"), 0.5f, 0.52f, TEXT_ALIGN_CENTER);

    welcome_next_btn = wg_create_button(setup_window, L("setup.btn.next"),
                                        0.75f, 0.85f, 0.2f, 0.08f,
                                        on_welcome_next, NULL);
}

static void on_welcome_next(Widget* btn, void* userdata) {
    (void)btn;
    (void)userdata;
    current_stage = STAGE_USER_INFO;
    create_user_info_stage();
}

static void create_user_info_stage(void) {
    clear_window_widgets();

    wg_create_label_aligned(setup_window, L("setup.userinfo.title"), 0.5f, 0.10f, TEXT_ALIGN_CENTER);

    wg_create_label(setup_window, L("setup.userinfo.pcname"), 0.12f, 0.25f);

    if (strlen(entered_pcname) == 0) {
        strncpy(entered_pcname, L("setup.userinfo.default_pcname"), sizeof(entered_pcname) - 1);
        entered_pcname[sizeof(entered_pcname) - 1] = '\0';
    }
    userinfo_pcname_input = wg_create_input(setup_window, 0.38f, 0.23f, 0.52f, 0.07f, entered_pcname);

    wg_create_label(setup_window, L("setup.userinfo.username"), 0.12f, 0.38f);

    userinfo_username_input = wg_create_input(setup_window, 0.38f, 0.36f, 0.52f, 0.07f, entered_username);

    userinfo_next_btn = wg_create_button(setup_window, L("setup.btn.next"),
                                         0.75f, 0.85f, 0.2f, 0.08f,
                                         on_userinfo_next, NULL);
    gui_set_focus(userinfo_username_input);
}

static void on_userinfo_next(Widget* btn, void* userdata) {
    (void)btn;
    (void)userdata;

    char* pcname = wg_input_get_text(userinfo_pcname_input);
    char* username = wg_input_get_text(userinfo_username_input);

    if (!pcname || strlen(pcname) == 0) return;
    if (!username || strlen(username) == 0) return;
    if (user_exists(username)) return;

    strcpy(entered_pcname, pcname);
    strcpy(entered_username, username);

    current_stage = STAGE_PASSWORD;
    create_password_stage();
}

static void create_password_stage(void) {
    clear_window_widgets();

    wg_create_label_aligned(setup_window, L("setup.password.title"), 0.5f, 0.10f, TEXT_ALIGN_CENTER);
    wg_create_label_aligned(setup_window, L("setup.password.line1"), 0.5f, 0.18f, TEXT_ALIGN_CENTER);

    wg_create_label(setup_window, L("setup.password.label"), 0.12f, 0.30f);
    password_pass_input = wg_create_input(setup_window, 0.38f, 0.28f, 0.52f, 0.07f, entered_password);
    wg_input_set_password_mode(password_pass_input, 1);

    wg_create_label(setup_window, L("setup.password.confirm"), 0.12f, 0.42f);
    password_confirm_input = wg_create_input(setup_window, 0.38f, 0.40f, 0.52f, 0.07f, "");
    wg_input_set_password_mode(password_confirm_input, 1);

    wg_create_label(setup_window, L("setup.password.hint"), 0.12f, 0.54f);
    password_hint_input = wg_create_input(setup_window, 0.38f, 0.52f, 0.52f, 0.07f, entered_password_hint);

    autologin_checkbox = wg_create_checkbox(setup_window,
        L("setup.autologin"),
        0.12f, 0.64f, 0);

    password_error_label = wg_create_label_aligned(setup_window, "", 0.5f, 0.72f, TEXT_ALIGN_CENTER);

    password_back_btn = wg_create_button(setup_window, L("setup.btn.back"),
                                         0.05f, 0.85f, 0.15f, 0.08f,
                                         on_password_back, NULL);
    password_next_btn = wg_create_button(setup_window, L("setup.btn.next"),
                                         0.75f, 0.85f, 0.2f, 0.08f,
                                         on_password_next, NULL);

    gui_set_focus(password_pass_input);
}

static void on_password_next(Widget* btn, void* userdata) {
    (void)btn;
    (void)userdata;

    char* pass = wg_input_get_text(password_pass_input);
    char* confirm = wg_input_get_text(password_confirm_input);
    char* hint = wg_input_get_text(password_hint_input);

    if (strcmp(pass, confirm) != 0) {
        wg_set_text(password_error_label, L("setup.passwords_mismatch"));
        return;
    }

    uint8_t autologin_checked = 0;
    if (autologin_checkbox) autologin_checked = wg_get_checkbox_state(autologin_checkbox);

    if (strlen(pass) == 0 && autologin_checked) autologin_enabled = 1;
    else autologin_enabled = 0;

    strcpy(entered_password, pass);
    strcpy(entered_password_hint, hint ? hint : "");

    current_stage = STAGE_CONFIRM;
    create_confirm_stage();
}

static void on_password_back(Widget* btn, void* userdata) {
    (void)btn;
    (void)userdata;
    current_stage = STAGE_USER_INFO;
    create_user_info_stage();
}

static void create_confirm_stage(void) {
    clear_window_widgets();

    wg_create_label_aligned(setup_window, L("setup.confirm.title"), 0.5f, 0.10f, TEXT_ALIGN_CENTER);
    wg_create_label_aligned(setup_window, L("setup.confirm.review"), 0.5f, 0.18f, TEXT_ALIGN_CENTER);

    char username_text[128];
    snprintf(username_text, sizeof(username_text), L("setup.confirm.username_fmt"), entered_username);
    confirm_username_label = wg_create_label(setup_window, username_text, 0.15f, 0.30f);

    char pcname_text[128];
    snprintf(pcname_text, sizeof(pcname_text), L("setup.confirm.pcname_fmt"), entered_pcname);
    confirm_pcname_label = wg_create_label(setup_window, pcname_text, 0.15f, 0.38f);

    char password_text[128];
    if (strlen(entered_password) > 0) {
        strncpy(password_text, L("setup.confirm.password_set"), sizeof(password_text) - 1);
    } else {
        strncpy(password_text, L("setup.confirm.password_none"), sizeof(password_text) - 1);
    }
    password_text[sizeof(password_text) - 1] = '\0';
    confirm_password_label = wg_create_label(setup_window, password_text, 0.15f, 0.46f);

    char hint_text[128];
    if (strlen(entered_password_hint) > 0) {
        snprintf(hint_text, sizeof(hint_text), L("setup.confirm.hint_fmt"), entered_password_hint);
    } else {
        strncpy(hint_text, L("setup.confirm.hint_none"), sizeof(hint_text) - 1);
        hint_text[sizeof(hint_text) - 1] = '\0';
    }
    confirm_hint_label = wg_create_label(setup_window, hint_text, 0.15f, 0.54f);

    char autologin_text[128];
    if (autologin_enabled) {
        strncpy(autologin_text, L("setup.confirm.autologin_on"), sizeof(autologin_text) - 1);
    } else {
        strncpy(autologin_text, L("setup.confirm.autologin_off"), sizeof(autologin_text) - 1);
    }
    autologin_text[sizeof(autologin_text) - 1] = '\0';
    wg_create_label(setup_window, autologin_text, 0.15f, 0.62f);

    confirm_back_btn = wg_create_button(setup_window, L("setup.btn.back"),
                                        0.05f, 0.85f, 0.15f, 0.08f,
                                        on_confirm_back, NULL);
    confirm_create_btn = wg_create_button(setup_window, L("setup.btn.create"),
                                          0.75f, 0.85f, 0.2f, 0.08f,
                                          on_confirm_create, NULL);
}

static void on_confirm_back(Widget* btn, void* userdata) {
    (void)btn;
    (void)userdata;
    current_stage = STAGE_PASSWORD;
    create_password_stage();
}

static void create_progress_stage(void) {
    clear_window_widgets();

    wg_create_label_aligned(setup_window, L("setup.progress.title"), 0.5f, 0.20f, TEXT_ALIGN_CENTER);
    progress_bar = wg_create_progressbar(setup_window, 0.15f, 0.40f, 0.70f, 0.08f, 0);
    progress_label = wg_create_label(setup_window, "", 0.30f, 0.55f);

    setup_window->needs_redraw = 1;
    gui_render();
    if (vesa_is_double_buffer_enabled()) vesa_swap_buffers();
}

static void do_apply_settings(void) {
    current_stage = STAGE_PROGRESS;
    create_progress_stage();

    update_progress(10, "setup.progress.create_user");

    char home[256];
    snprintf(home, sizeof(home), "/users/%s", entered_username);

    auth_status_t st = auth_create_user(
        entered_username,
        entered_password,
        entered_username,
        entered_password_hint,
        home,
        "/bin/desktop",
        AUTH_ROLE_ADMIN
    );

    if (st != AUTH_OK) {
        serial_puts("[SETUP] auth_create_user failed: ");
        serial_puts_num((int)st);
        serial_puts("\n");
        update_progress(0, "setup.progress.error_create_user");
        return;
    }

    serial_puts("[SETUP] User account created: ");
    serial_puts(entered_username);
    serial_puts("\n");

    update_progress(70, "setup.progress.config_autologin");
    if (autologin_enabled) auth_set_autologin(entered_username, 1);

    update_progress(90, "setup.progress.save_config");

    const char* cur_code = lang_code_str(lang_get());
    lang_save_global(cur_code);
    serial_puts("[SETUP] Language saved to sys_conf: ");
    serial_puts(cur_code);
    serial_puts("\n");

    char conf_path[] = "/PozitronOS/Sys32/confs/sys_conf.conf";
    char new_content[512];

    char* cur_pc = vfs_read_config(conf_path, "pcname");
    int need_rewrite = 1;
    if (cur_pc && strcmp(cur_pc, entered_pcname) == 0) need_rewrite = 0;
    if (cur_pc) kfree(cur_pc);

    if (need_rewrite) {
        char* cur_first = vfs_read_config(conf_path, "firstboot");
        char* cur_lang = vfs_read_config(conf_path, "lang");
        const char* first_val = cur_first ? cur_first : "0";
        const char* lang_val = cur_lang ? cur_lang : cur_code;

        snprintf(new_content, sizeof(new_content),
                 "firstboot=%s\npcname=%s\nlang=%s\n",
                 first_val, entered_pcname, lang_val);

        struct vfs_file* conf_file;
        if (vfs_open(conf_path, FS_O_WRONLY | FS_O_CREAT | FS_O_TRUNC, &conf_file) == 0) {
            uint32_t written;
            vfs_write(conf_file, new_content, strlen(new_content), &written);
            vfs_close(conf_file);
        }

        if (cur_first) kfree(cur_first);
        if (cur_lang) kfree(cur_lang);
    }

    update_progress(100, "setup.progress.complete");

    for (int i = 0; i < 500000; i++) asm volatile("nop");

    setup_success = 1;
    current_stage = STAGE_COMPLETE;
    create_complete_stage();
}

static void on_confirm_create(Widget* btn, void* userdata) {
    (void)btn;
    (void)userdata;
    do_apply_settings();
}

static void create_complete_stage(void) {
    clear_window_widgets();

    wg_create_label_aligned(setup_window, L("setup.complete.title"), 0.5f, 0.25f, TEXT_ALIGN_CENTER);
    wg_create_label_aligned(setup_window, L("setup.complete.line1"), 0.5f, 0.38f, TEXT_ALIGN_CENTER);
    wg_create_label_aligned(setup_window, L("setup.complete.line2"), 0.5f, 0.50f, TEXT_ALIGN_CENTER);

    complete_continue_btn = wg_create_button(setup_window, L("setup.btn.close"),
                                             0.40f, 0.75f, 0.20f, 0.10f,
                                             on_complete_continue, NULL);
}

static void on_complete_continue(Widget* btn, void* userdata) {
    (void)btn;
    (void)userdata;
    setup_complete = 1;
    setup_success = 1;
    wm_destroy_window(setup_window);
    setup_window = NULL;
}

void show_setup_window(void) {
    uint32_t screen_width = vesa_get_width();
    uint32_t screen_height = vesa_get_height();

    uint32_t win_width = 550;
    uint32_t win_height = 480;
    uint32_t win_x = (screen_width - win_width) / 2;
    uint32_t win_y = (screen_height - win_height) / 2;

    setup_window = wm_create_window(L("setup.title"),
                                    win_x, win_y, win_width, win_height,
                                    WINDOW_HAS_TITLE);

    if (!setup_window) {
        serial_puts("[SETUP] Failed to create window\n");
        return;
    }

    setup_window->closable = 0;
    setup_window->minimizable = 0;
    setup_window->maximizable = 0;
    setup_window->movable = 0;
    setup_window->in_taskbar = 0;

    current_stage = STAGE_LANGUAGE;
    setup_complete = 0;
    setup_success = 0;

    selected_lang_index = 0;
    available_lang_count = 0;

    memset(entered_username, 0, sizeof(entered_username));
    memset(entered_password, 0, sizeof(entered_password));
    memset(entered_pcname, 0, sizeof(entered_pcname));
    memset(entered_password_hint, 0, sizeof(entered_password_hint));

    create_language_stage();

    serial_puts("[SETUP] Window created\n");
}

uint8_t is_first_boot(void) {
    char* fstart = vfs_read_config("/PozitronOS/Sys32/confs/sys_conf.conf", "firstboot");
    if (fstart) {
        uint8_t result = (strcmp(fstart, "1") == 0);
        kfree(fstart);
        return result;
    }
    return 1;
}

uint8_t is_setup_complete(void) {
    return setup_complete && setup_success;
}

uint8_t is_autologin_enabled(void) {
    return auth_has_autologin_user();
}