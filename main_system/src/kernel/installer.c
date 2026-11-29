#include "kernel/installer.h"
#include "gui/gui.h"
#include "gui/font.h"
#include "drivers/vesa.h"
#include "drivers/serial.h"
#include "drivers/disk.h"
#include "drivers/acpi.h"
#include "drivers/timer.h"
#include "kernel/memory.h"
#include "kernel/multiboot_util.h"
#include "drivers/mouse.h"
#include "kernel/paging.h"
#include "kernel/notif.h"
#include "kernel/lang.h"
#include "lib/string.h"
#include "lib/mini_printf.h"
#include "drivers/keyboard.h"
#include <stdint.h>
#include <stddef.h>

#define INSTALLER_TARGET_FPS 30
#define INSTALLER_FRAME_MS   (1000 / INSTALLER_TARGET_FPS)
#define INSTALLER_LANG_MAX   16

static uint8_t installer_running = 1;
static uint32_t system_img_start = 0;
static uint32_t system_img_end = 0;
static uint32_t system_img_size = 0;

static uint8_t reboot_countdown_active = 0;
static uint32_t reboot_countdown = 15;
static uint32_t reboot_countdown_tick = 0;
static Widget* reboot_countdown_label = NULL;
static Widget* reboot_countdown_progress = NULL;

static Window* main_window = NULL;
static Widget* progress_bar = NULL;
static Widget* status_label = NULL;
static uint32_t selected_disk = 0;
static uint8_t installing = 0;

static lang_available_t installer_langs[INSTALLER_LANG_MAX];
static int installer_lang_count = 0;
static int installer_lang_index = 0;

typedef enum {
    STAGE_LANGUAGE,
    STAGE_WELCOME,
    STAGE_SELECT_DISK,
    STAGE_INSTALLING,
    STAGE_COMPLETE
} installer_stage_t;

static installer_stage_t current_stage = STAGE_LANGUAGE;

static void installer_relax(void) {
    for (volatile int i = 0; i < 100; i++) asm volatile("nop");
}

static void installer_clear_widgets(void) {
    if (!main_window) return;
    Widget* w = main_window->first_widget;
    while (w) {
        Widget* next = w->next;
        wg_destroy_widget(w);
        w = next;
    }
    main_window->first_widget = NULL;
    main_window->last_widget = NULL;
    progress_bar = NULL;
    status_label = NULL;
    reboot_countdown_label = NULL;
    reboot_countdown_progress = NULL;
}

static void installer_set_window_title(const char* new_title) {
    if (!main_window || !new_title) return;
    if (main_window->title) {
        kfree(main_window->title);
        main_window->title = NULL;
    }
    uint32_t len = (uint32_t)strlen(new_title);
    main_window->title = (char*)kmalloc(len + 1);
    if (main_window->title) {
        for (uint32_t i = 0; i < len; i++) main_window->title[i] = new_title[i];
        main_window->title[len] = '\0';
    }
    main_window->needs_redraw = 1;
}

static void installer_render(void) {
    if (!main_window) return;
    main_window->needs_redraw = 1;
    vesa_mark_dirty((uint32_t)main_window->x, (uint32_t)main_window->y,
                    main_window->width, main_window->height);
    vesa_hide_cursor();
    if (vesa_is_background_cached()) vesa_restore_background_dirty();
    gui_render();
    vesa_mark_dirty((uint32_t)main_window->x, (uint32_t)main_window->y,
                    main_window->width, main_window->height);
    vesa_show_cursor();
    vesa_cursor_update();
    if (vesa_is_double_buffer_enabled()) vesa_update_dirty();
}

static Widget* lang_title_lbl = NULL;
static Widget* lang_line1_lbl = NULL;
static Widget* lang_line2_lbl = NULL;
static Widget* lang_label_lbl = NULL;
static Widget* lang_dropdown  = NULL;
static Widget* lang_next_btn  = NULL;

static void refresh_language_stage_texts(void) {
    if (main_window) installer_set_window_title(L("installer.title"));
    if (lang_title_lbl) wg_set_text(lang_title_lbl, L("installer.lang.title"));
    if (lang_line1_lbl) wg_set_text(lang_line1_lbl, L("installer.lang.line1"));
    if (lang_line2_lbl) wg_set_text(lang_line2_lbl, L("installer.lang.line2"));
    if (lang_label_lbl) wg_set_text(lang_label_lbl, L("installer.lang.label"));
    if (lang_next_btn)  wg_set_text(lang_next_btn,  L("setup.btn.next"));
    if (main_window) main_window->needs_redraw = 1;
    gui_force_redraw();
    vesa_mark_dirty_all();
}

static void on_lang_dropdown_changed(Widget* dd, void* userdata) {
    (void)userdata;
    if (!dd || dd->type != WIDGET_DROPDOWN) return;
    uint32_t idx = wg_dropdown_get_selected(dd);
    if ((int)idx >= installer_lang_count) return;

    const char* new_code = installer_langs[idx].code;
    const char* cur_code = lang_code_str(lang_get());
    if (strcmp(new_code, cur_code) == 0) return;

    installer_lang_index = (int)idx;
    lang_set_code(new_code);
    serial_puts("[INSTALLER] Language applied: ");
    serial_puts(new_code);
    serial_puts("\n");

    refresh_language_stage_texts();
}

static void on_language_next(Widget* btn, void* userdata);
static void on_welcome_install(Widget* btn, void* userdata);

static void create_language_stage(void) {
    installer_clear_widgets();
    installer_set_window_title(L("installer.title"));

    installer_lang_count = lang_scan_available(installer_langs, INSTALLER_LANG_MAX);
    if (installer_lang_count <= 0) {
        installer_langs[0].code[0] = 'e';
        installer_langs[0].code[1] = 'n';
        installer_langs[0].code[2] = '\0';
        strncpy(installer_langs[0].display, "English", 31);
        installer_langs[0].display[31] = '\0';
        installer_lang_count = 1;
    }

    const char* cur = lang_code_str(lang_get());
    installer_lang_index = 0;
    for (int i = 0; i < installer_lang_count; i++) {
        if (strcmp(installer_langs[i].code, cur) == 0) { installer_lang_index = i; break; }
    }

    lang_title_lbl = wg_create_label_aligned(main_window, L("installer.lang.title"), 0.5f, 0.15f, TEXT_ALIGN_CENTER);
    lang_line1_lbl = wg_create_label_aligned(main_window, L("installer.lang.line1"), 0.5f, 0.25f, TEXT_ALIGN_CENTER);
    lang_line2_lbl = wg_create_label_aligned(main_window, L("installer.lang.line2"), 0.5f, 0.32f, TEXT_ALIGN_CENTER);

    lang_label_lbl = wg_create_label(main_window, L("installer.lang.label"), 0.15f, 0.48f);

    lang_dropdown = wg_create_dropdown(main_window, 0.38f, 0.46f, 0.52f, 0.08f, 4);
    if (lang_dropdown) {
        for (int i = 0; i < installer_lang_count; i++) {
            wg_dropdown_add_item(lang_dropdown, installer_langs[i].display, (void*)(uintptr_t)i);
        }
        wg_dropdown_set_selected(lang_dropdown, (uint32_t)installer_lang_index);
        lang_dropdown->on_change = on_lang_dropdown_changed;
    }

    lang_next_btn = wg_create_button(main_window, L("setup.btn.next"),
                                     0.75f, 0.85f, 0.2f, 0.08f,
                                     on_language_next, NULL);

    installer_render();
}

static void on_language_next(Widget* btn, void* userdata) {
    (void)btn;
    (void)userdata;
    current_stage = STAGE_WELCOME;
    installer_clear_widgets();
    lang_title_lbl = NULL;
    lang_line1_lbl = NULL;
    lang_line2_lbl = NULL;
    lang_label_lbl = NULL;
    lang_dropdown = NULL;
    lang_next_btn = NULL;

    wg_create_label_aligned(main_window, L("installer.welcome_title"), 0.5f, 0.25f, TEXT_ALIGN_CENTER);
    wg_create_label_aligned(main_window, L("installer.welcome_line1"), 0.5f, 0.45f, TEXT_ALIGN_CENTER);
    wg_create_label_aligned(main_window, L("installer.welcome_line2"), 0.5f, 0.52f, TEXT_ALIGN_CENTER);
    wg_create_button(main_window, L("installer.btn.install"),
                     0.35f, 0.75f, 0.3f, 0.08f, on_welcome_install, NULL);

    installer_render();
}

/* ============================== WELCOME / DISK STAGE ============================== */

static void on_select_disk(Widget* btn, void* userdata);
static void on_back_to_welcome(Widget* btn, void* userdata);
static void on_start_installation(Widget* btn, void* userdata);

static void on_welcome_install(Widget* btn, void* userdata) {
    (void)btn;
    (void)userdata;
    current_stage = STAGE_SELECT_DISK;
    installer_clear_widgets();

    wg_create_label_aligned(main_window, L("installer.select_disk"), 0.5f, 0.10f, TEXT_ALIGN_CENTER);

    int disk_count_total = disk_get_count();
    int disk_index = 0;
    float button_y = 0.18f;
    float button_height = 0.08f;
    uint32_t required_mb = system_img_size / 1024 / 1024;

    for (int i = 0; i < disk_count_total; i++) {
        disk_t* d = disk_get(i);
        if (d->type == DISK_TYPE_ATAPI) continue;

        if (disk_index == 0) selected_disk = i;

        uint64_t disk_size_bytes = d->sectors * d->sector_size;
        uint32_t disk_size_mb = (uint32_t)(disk_size_bytes / 1024 / 1024);
        uint32_t disk_size_gb = disk_size_mb / 1024;

        char button_text[256];
        int pos = 0;
        const char* pfx = "[SATA] ";
        while (*pfx && pos < 200) button_text[pos++] = *pfx++;
        const char* model = d->model;
        while (*model && pos < 200) button_text[pos++] = *model++;
        button_text[pos++] = ' ';
        button_text[pos++] = '(';

        char num[16];
        if (disk_size_gb >= 1) {
            sprintf(num, "%d", (int)disk_size_gb);
            int n = 0; while (num[n] && pos < 220) button_text[pos++] = num[n++];
            button_text[pos++] = ' '; button_text[pos++] = 'G'; button_text[pos++] = 'B';
        } else {
            sprintf(num, "%d", (int)disk_size_mb);
            int n = 0; while (num[n] && pos < 220) button_text[pos++] = num[n++];
            button_text[pos++] = ' '; button_text[pos++] = 'M'; button_text[pos++] = 'B';
        }

        if (disk_size_mb < required_mb) {
            const char* sm = " - TOO SMALL!";
            while (*sm && pos < 230) button_text[pos++] = *sm++;
        }
        button_text[pos++] = ')';
        button_text[pos] = '\0';

        wg_create_button(main_window, button_text, 0.1f, button_y, 0.8f, button_height,
                         on_select_disk, (void*)(uintptr_t)i);

        disk_index++;
        button_y += button_height + 0.02f;
    }

    if (disk_index == 0) {
        wg_create_label_aligned(main_window, L("installer.no_disks"), 0.5f, 0.35f, TEXT_ALIGN_CENTER);
        wg_create_label_aligned(main_window, L("installer.no_disks_line2"), 0.5f, 0.43f, TEXT_ALIGN_CENTER);
    }

    wg_create_button(main_window, L("installer.btn.back"), 0.05f, 0.88f, 0.2f, 0.07f,
                     on_back_to_welcome, NULL);

    wg_create_button(main_window, L("installer.btn.install"), 0.7f, 0.88f, 0.25f, 0.07f,
                     on_start_installation, NULL);

    installer_render();
}

static void on_select_disk(Widget* btn, void* userdata) {
    (void)btn;
    if (installing) return;

    uint32_t disk_index = (uint32_t)(uintptr_t)userdata;
    selected_disk = disk_index;

    disk_t* d = disk_get(selected_disk);
    uint64_t disk_size_bytes = d->sectors * d->sector_size;
    uint32_t disk_size_mb = (uint32_t)(disk_size_bytes / 1024 / 1024);
    uint32_t required_mb = system_img_size / 1024 / 1024;

    if (main_window && main_window->first_widget) {
        Widget* w = main_window->first_widget;
        while (w) {
            if (w->type == WIDGET_LABEL && w->text && w->text[0] == 'S' && w->text[1] == 'e') {
                char new_text[128];
                if (disk_size_mb >= required_mb) {
                    sprintf(new_text, "Selected: Disk %d (%d MB) - OK", selected_disk, disk_size_mb);
                } else {
                    sprintf(new_text, "Selected: Disk %d (%d MB) - TOO SMALL!", selected_disk, disk_size_mb);
                }
                wg_set_text(w, new_text);
                break;
            }
            w = w->next;
        }
    }

    if (main_window) main_window->needs_redraw = 1;
}

static void on_back_to_welcome(Widget* btn, void* userdata) {
    (void)btn;
    (void)userdata;
    current_stage = STAGE_WELCOME;
    installer_clear_widgets();

    wg_create_label_aligned(main_window, L("installer.welcome_title"), 0.5f, 0.25f, TEXT_ALIGN_CENTER);
    wg_create_label_aligned(main_window, L("installer.welcome_line1"), 0.5f, 0.45f, TEXT_ALIGN_CENTER);
    wg_create_label_aligned(main_window, L("installer.welcome_line2"), 0.5f, 0.52f, TEXT_ALIGN_CENTER);
    wg_create_button(main_window, L("installer.btn.install"),
                     0.35f, 0.75f, 0.3f, 0.08f, on_welcome_install, NULL);

    installer_render();
}

/* ============================== INSTALLING ============================== */

static int prepare_disk(disk_t* target) {
    serial_puts("[INSTALLER] Clearing MBR and boot area (first 2 MB)...\n");

    if (status_label) wg_set_text(status_label, L("installer.preparing"));
    if (progress_bar) wg_set_progressbar_value(progress_bar, 5);
    installer_render();

    uint32_t clear_size = 2 * 1024 * 1024;
    uint8_t* zero_buffer = (uint8_t*)kmalloc_aligned(clear_size, 512);
    if (!zero_buffer) {
        serial_puts("[INSTALLER] WARNING: Failed to allocate buffer, skipping clear\n");
        return 0;
    }
    memset(zero_buffer, 0, clear_size);

    uint32_t sectors_to_clear = clear_size / target->sector_size;

    int result = disk_write(target, 0, sectors_to_clear, zero_buffer);
    if (result < 0) {
        serial_puts("[INSTALLER] WARNING: Failed to clear boot area, continuing anyway\n");
    }

    kfree_aligned(zero_buffer);

    if (target->flush) {
        target->flush(target);
        for (int i = 0; i < 100; i++) installer_relax();
    }

    if (progress_bar) wg_set_progressbar_value(progress_bar, 10);
    installer_render();
    return 0;
}

static void update_install_progress(uint32_t current, uint32_t total) {
    if (!progress_bar) return;

    uint32_t percent = (current * 100) / total;
    wg_set_progressbar_value(progress_bar, percent);

    if (status_label) {
        char status[64];
        snprintf(status, sizeof(status), L("installer.writing_fmt"), (int)percent);
        wg_set_text(status_label, status);
    }

    if (percent % 10 == 0 && percent > 0) {
        serial_puts("[INSTALLER] Progress: ");
        serial_puts_num(percent);
        serial_puts("%\n");
    }
}

static void reboot_now_callback(Widget* button, void* userdata) {
    (void)button;
    (void)userdata;
    serial_puts("[INSTALLER] User requested immediate reboot\n");
    acpi_reboot();
}

static void shutdown_now_callback(Widget* button, void* userdata) {
    (void)button;
    (void)userdata;
    serial_puts("[INSTALLER] User requested immediate shutdown\n");
    acpi_poweroff();
}

static void completion_message(void) {
    installer_clear_widgets();

    wg_create_label_aligned(main_window, L("installer.complete_title"),
                            0.5f, 0.25f, TEXT_ALIGN_CENTER);

    reboot_countdown_progress = wg_create_progressbar(main_window,
                                                     0.1f, 0.40f, 0.8f, 0.06f, 0);

    reboot_countdown_label = wg_create_label_aligned(main_window,
        L("installer.restart_in_fmt"),
        0.5f, 0.50f, TEXT_ALIGN_CENTER);
    if (reboot_countdown_label) {
        char buf[128];
        snprintf(buf, sizeof(buf), L("installer.restart_in_fmt"), 15);
        wg_set_text(reboot_countdown_label, buf);
    }

    wg_create_button(main_window, L("installer.btn.restart_now"),
                     0.55f, 0.85f, 0.20f, 0.07f,
                     reboot_now_callback, NULL);
    wg_create_button(main_window, L("installer.btn.shutdown_now"),
                     0.77f, 0.85f, 0.20f, 0.07f,
                     shutdown_now_callback, NULL);

    installer_render();

    reboot_countdown = 15;
    reboot_countdown_tick = timer_get_ticks();
    reboot_countdown_active = 1;
    current_stage = STAGE_COMPLETE;
}

static void on_start_installation(Widget* btn, void* userdata) {
    (void)btn;
    (void)userdata;

    if (installing) return;
    if (selected_disk >= (uint32_t)disk_get_count()) return;

    disk_t* target = disk_get(selected_disk);
    if (!target || target->type == DISK_TYPE_ATAPI) return;

    uint64_t disk_size_bytes = target->sectors * target->sector_size;
    if (disk_size_bytes < system_img_size) {
        if (status_label) wg_set_text(status_label, L("installer.too_small"));
        notif_error(L("installer.title"), L("installer.too_small"));
        return;
    }

    installing = 1;
    current_stage = STAGE_INSTALLING;
    installer_clear_widgets();

    wg_create_label_aligned(main_window, L("installer.installing"), 0.5f, 0.20f, TEXT_ALIGN_CENTER);
    progress_bar = wg_create_progressbar(main_window, 0.1f, 0.35f, 0.8f, 0.06f, 0);
    status_label = wg_create_label(main_window, L("installer.preparing"), 0.1f, 0.45f);

    installer_render();

    if (prepare_disk(target) != 0) {
        serial_puts("[INSTALLER] WARNING: Disk preparation had issues\n");
    }

    if (target->type == DISK_TYPE_ATA) {
        if (status_label) wg_set_text(status_label, L("installer.disk_ata_slow_msg"));
        notif_warning(L("installer.disk_ata_slow"), L("installer.disk_ata_slow_msg"));
    }

    uint8_t* img = (uint8_t*)system_img_start;
    uint32_t sectors = system_img_size / 512;

    uint32_t write_sectors_per_block = 4096;
    uint32_t total_write_blocks = (sectors + write_sectors_per_block - 1) / write_sectors_per_block;

    for (uint32_t block = 0; block < total_write_blocks; block++) {
        uint32_t start_sector = block * write_sectors_per_block;
        uint32_t sectors_to_write = write_sectors_per_block;

        if (start_sector + sectors_to_write > sectors) {
            sectors_to_write = sectors - start_sector;
        }
        if (sectors_to_write == 0) break;

        disk_write(target, start_sector, sectors_to_write, img + start_sector * 512);
        update_install_progress(block + 1, total_write_blocks);
        installer_render();

        if ((block + 1) % 8 == 0 || block == total_write_blocks - 1) {
            if (target->flush) target->flush(target);
            for (int i = 0; i < 500; i++) installer_relax();
        }
    }

    if (target->flush) {
        for (int i = 0; i < 5; i++) {
            target->flush(target);
            for (int j = 0; j < 100; j++) installer_relax();
        }
    }

    uint8_t verify_mbr[512] __attribute__((aligned(512)));
    if (disk_read(target, 0, 1, verify_mbr) == 0) {
        if (verify_mbr[510] != 0x55 || verify_mbr[511] != 0xAA) {
            verify_mbr[510] = 0x55;
            verify_mbr[511] = 0xAA;
            disk_write(target, 0, 1, verify_mbr);
        }
    }

    if (progress_bar) wg_set_progressbar_value(progress_bar, 100);
    if (status_label) wg_set_text(status_label, L("installer.complete_title"));
    installer_render();

    completion_message();
}

static void update_reboot_countdown(void) {
    if (!reboot_countdown_active) return;
    if (current_stage != STAGE_COMPLETE) return;

    uint32_t current_tick = timer_get_ticks();
    uint32_t elapsed_ticks = current_tick - reboot_countdown_tick;

    if (elapsed_ticks >= 100) {
        uint32_t seconds_passed = elapsed_ticks / 100;
        reboot_countdown_tick += seconds_passed * 100;

        if (seconds_passed >= reboot_countdown) {
            reboot_countdown = 0;
            reboot_countdown_active = 0;
            if (reboot_countdown_label) wg_set_text(reboot_countdown_label, L("installer.restart_in_fmt"));
            if (reboot_countdown_progress) wg_set_progressbar_value(reboot_countdown_progress, 0);
            installer_render();
            for (volatile int i = 0; i < 500000; i++) asm volatile("nop");
            acpi_reboot();
            return;
        }

        reboot_countdown -= seconds_passed;

        if (reboot_countdown_label) {
            char buf[128];
            if (reboot_countdown == 1) {
                wg_set_text(reboot_countdown_label, L("installer.restart_in_1"));
            } else {
                snprintf(buf, sizeof(buf), L("installer.restart_in_fmt"), (int)reboot_countdown);
                wg_set_text(reboot_countdown_label, buf);
            }
        }
        if (reboot_countdown_progress) {
            uint32_t se = 15 - reboot_countdown;
            wg_set_progressbar_value(reboot_countdown_progress, (se * 100) / 15);
        }
        if (main_window) main_window->needs_redraw = 1;
    }
}

/* ============================== INIT / LOOP ============================== */

static void create_installer_window(void) {
    uint32_t screen_width = vesa_get_width();
    uint32_t screen_height = vesa_get_height();

    uint32_t win_width = 650;
    uint32_t win_height = 500;
    uint32_t win_x = (screen_width - win_width) / 2;
    uint32_t win_y = (screen_height - win_height) / 2;

    if (win_x + win_width > screen_width) win_x = 0;
    if (win_y + win_height > screen_height) win_y = 0;

    main_window = wm_create_window(L("installer.title"),
                                   win_x, win_y, win_width, win_height,
                                   WINDOW_HAS_TITLE);
    if (!main_window) {
        serial_puts("[INSTALLER] ERROR: Failed to create window\n");
        return;
    }
    main_window->closable = 0;
    main_window->movable = 0;
}

static void handle_keyboard_events(event_t* event) {
    if (!event) return;
    if (event->type == EVENT_KEY_PRESS) {
        if (event->data1 == 0x0F) {
            if (event->data2 & 0x02) gui_focus_prev();
            else                     gui_focus_next();
        }
    }
}

void installer_run(multiboot_info_t* mb_info) {
    uint32_t start = 0, end = 0;

    int found = 0;
    if (mb_info) {
        for (uint32_t i = 0; i < mb_info->mods_count; i++) {
            if (multiboot_get_module(mb_info, i, &start, &end) == 0) {
                found = 1;
                break;
            }
        }
    }

    if (!found || end <= start) {
        serial_puts("[INSTALLER] No system image loaded!\n");
        return;
    }

    system_img_start = start;
    system_img_end = end;
    system_img_size = end - start;

    serial_puts("[INSTALLER] System image: ");
    serial_puts_num(system_img_size / 1024);
    serial_puts(" KB\n");

    uint32_t img_start_page = system_img_start & ~0xFFF;
    uint32_t img_end_page = (system_img_end + 0xFFF) & ~0xFFF;
    for (uint32_t addr = img_start_page; addr < img_end_page; addr += PAGE_SIZE) {
        paging_map_page(current_directory, addr, addr, PAGE_PRESENT | PAGE_WRITABLE);
    }

    create_installer_window();
    if (!main_window) return;

    current_stage = STAGE_LANGUAGE;
    create_language_stage();

    serial_puts("\n=== INSTALLER READY ===\n");

    installer_render();

    while (installer_running) {
        static uint32_t last_frame_time = 0;
        uint32_t now = timer_get_ticks_ms();

        asm volatile("sti");

        event_t event;
        while (event_poll(&event)) {
            gui_handle_event(&event);
            handle_keyboard_events(&event);
        }

        mouse_update();

        keyboard_process_pending();

        if (now - last_frame_time >= INSTALLER_FRAME_MS) {
            update_reboot_countdown();

            vesa_hide_cursor();

            if (vesa_is_background_cached()) {
                vesa_restore_background_dirty();
            }

            gui_render();
            notif_update();
            notif_render();

            if (main_window) {
                vesa_mark_dirty((uint32_t)(main_window->x - 5), (uint32_t)(main_window->y - 5),
                                main_window->width + 10, main_window->height + 10);
            }

            vesa_show_cursor();
            vesa_cursor_update();

            if (vesa_is_double_buffer_enabled()) {
                vesa_update_dirty();
            }

            last_frame_time = now;
        }

        if (!event_available()) {
            asm volatile("hlt");
        }
    }
}