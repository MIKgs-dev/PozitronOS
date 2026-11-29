#include "drivers/serial.h"
#include "drivers/vga.h"
#include "drivers/pic.h"
#include "drivers/timer.h"
#include "drivers/keyboard.h"
#include "drivers/mouse.h"
#include "drivers/cmos.h"
#include "core/gdt.h"
#include "core/idt.h"
#include "core/isr.h"
#include "core/event.h"
#include "drivers/vesa.h"
#include "kernel/memory.h"
#include "gui/gui.h"
#include "gui/theme.h"
#include "gui/setup.h"
#include "hw/scanner.h"
#include "drivers/power.h"
#include "gui/shutdown.h"
#include "kernel/multiboot_util.h"
#include "kernel/logo.h"
#include "kernel/installer.h"
#include "kernel/installer_fs.h"
#include "stddef.h"
#include "lib/string.h"
#include "kernel/auth.h"
#include "gui/login.h"
#include "gui/font.h"
#include "kernel/paging.h"
#include "kernel/device.h"
#include "kernel/notif.h"
#include "drivers/ahci.h"
#include "drivers/ata.h"
#include "drivers/disk.h"
#include "drivers/acpi.h"
#include "fs/vfs.h"
#include "kernel/drivermgr.h"
#include "kernel/syscall.h"
#include "loader/elf.h"
#include "kernel/task.h"
#include "kernel/session.h"
#include "core/cpu.h"
#include "lib/math.h"
#include "kernel/clipboard.h"
#include "kernel/fs_watch.h"
#include "drivers/vlog.h"
#include "drivers/audio.h"
#include "kernel/fs_opbuf.h"
#include "kernel/lang.h"
#include "kernel/keymap.h"
#include "drivers/usb_pos.h"

static uint8_t system_running = 1;
uint8_t taskbar_disabled = 1;

extern void check_stack_overflow(void);

#define TARGET_FPS 60
#define FRAME_TIME_MS (1000 / TARGET_FPS)

#define VLOG_BOOT_THRESHOLD 3
#define VLOG_CMOS_REG       0x38

static void handle_keyboard_events(event_t* event) {
    if (!event) return;

    if (event->type == EVENT_KEY_PRESS) {
        switch (event->data1) {
            case 0x3B:
                elf_load("/PozitronOS/Sys32/pozexpl.poz");
                break;
            default:
                break;
        }
    }
}

void start_desktop(const char* username) {
    serial_puts("[DESKTOP] Starting desktop for user: ");
    serial_puts(username);
    serial_puts("\n");

    taskbar_disabled = 0;
    taskbar_init();

    theme_load_for_user(username);
    theme_watch_unregister();
    theme_watch_register();

    start_menu_init_for_user(username);

    vesa_set_wallpaper("/PozitronOS/SysFiles/wallpapers/wallpaper.bmp");

    //elf_load("/PozitronOS/Sys32/pozdesk.poz");
}

static void session_teardown(void) {
    serial_puts("[SESSION] Tearing down session\n");

    {
        char resolved[64];
        resolved[0] = '\0';
        uint32_t uid = task_get_uid();
        if (uid != 0) {
            int count = 0;
            char** users = auth_get_all_users(&count);
            if (users) {
                for (int i = 0; i < count; i++) {
                    auth_user_t* u = auth_get_user(users[i]);
                    if (u) {
                        if (u->uid == uid) {
                            int p = 0;
                            while (u->username[p] && p < 63) {
                                resolved[p] = u->username[p];
                                p++;
                            }
                            resolved[p] = '\0';
                        }
                        auth_free_user(u);
                    }
                    kfree(users[i]);
                    if (resolved[0]) break;
                }
                kfree(users);
            }
        }
        if (!resolved[0]) {
            const char* u = task_get_username();
            if (u) {
                int p = 0;
                while (u[p] && p < 63) { resolved[p] = u[p]; p++; }
                resolved[p] = '\0';
            }
        }
        if (resolved[0]) {
            auth_save_last_user(resolved);
        }
    }

    task_kill_all_users();
    task_reap();
    task_reap();

    taskbar_disable();

    vfs_superblock_t* root_sb = vfs_get_root_sb();
    if (root_sb && root_sb->sops && root_sb->sops->sync) {
        root_sb->sops->sync(root_sb);
    }
    disk_t* boot_disk = disk_get(0);
    if (boot_disk && boot_disk->flush) {
        boot_disk->flush(boot_disk);
    }

    vesa_free_background_cache();
    vesa_cache_background();
    vesa_restore_background();
    vesa_mark_dirty_all();

    if (gui_state.initialized) {
        gui_force_redraw();
        vesa_mark_dirty_all();
    }
}

static char* session_do_login(int allow_autologin) {
    taskbar_disabled = 1;

    const char* autologin = NULL;
    char* autologin_owned = NULL;

    if (allow_autologin) {
        autologin_owned = auth_get_autologin_user();
        autologin = autologin_owned;
    }

    char* last_user = auth_get_last_user();
    const char* prefill = last_user;

    char* u = show_login_screen(prefill, autologin);

    if (autologin_owned) kfree(autologin_owned);
    if (last_user)      kfree(last_user);
    return u;
}

static uint8_t setup_done_cb(void) {
    return is_setup_complete();
}

static uint8_t logout_requested_cb(void) {
    return (uint8_t)session_is_logout_requested();
}

static void run_main_loop(uint8_t (*should_stop)(void)) {
    uint32_t last_frame_time = 0;

    while (!should_stop() && system_running) {
        task_reap();
        audio_mixer_poll();
        shutdown_prepare_step();

        usb_poll();

        uint32_t now = timer_get_ticks_ms();

        asm volatile("sti");

        event_t event;
        while (event_poll(&event)) {
            if (event.type == EVENT_POWER_BUTTON) {
                if (!is_shutdown_mode_active()) {
                    shutdown_show_power_confirm();
                }
                continue;
            }

            gui_handle_event(&event);
            handle_keyboard_events(&event);
        }

        mouse_update();

        keyboard_process_pending();

        if (now - last_frame_time >= FRAME_TIME_MS) {
            vesa_hide_cursor();

            if (is_shutdown_mode_active()) {
                update_shutdown_animation();
            }

            notif_update();

            if (vesa_is_background_cached()) {
                if (is_shutdown_mode_active()) {
                    vesa_restore_background();
                    vesa_mark_dirty_all();
                } else {
                    vesa_restore_background_dirty();
                }
            }

            gui_render();
            notif_render();

            vesa_show_cursor();
            vesa_cursor_update();

            if (vesa_is_double_buffer_enabled()) {
                vesa_update_dirty();
            }

            last_frame_time = now;
        }

        asm volatile("cli");
        if (!event_available()) {
            asm volatile("sti; hlt");
        } else {
            asm volatile("sti");
        }
    }
}

void kernel_main(uint32_t magic, multiboot_info_t* mb_info) {
    int installer_mode = multiboot_detect_installer_mode(mb_info);

    multiboot_dump_info(mb_info);
    multiboot_extract_acpi_layout(mb_info);
    memory_init_multiboot(mb_info);
    extern uint32_t stack_guard;
    stack_guard = 0xDEADBEEF;

    serial_init();
    vga_init();
    vga_puts("\n");

    if (installer_mode) {
        serial_puts("[BOOT] Installer mode\n");
        vga_puts("[INFO] INSTALLER MODE\n");
    }

    gdt_init();
    vga_puts("[ OK ] GDT OK\n");
    idt_init();
    vga_puts("[ OK ] IDT OK\n");
    pic_init();
    vga_puts("[ OK ] PIC OK\n");
    isr_init();
    vga_puts("[ OK ] ISR OK\n");
    asm volatile("sti");

    timer_init(100);
    vga_puts("[ OK ] TIMER OK\n");

    cpu_init();
    vga_puts("[ OK ] CPU OK\n");

    memory_init();
    memory_dump();
    vga_puts("[ OK ] MEMORY ALLOCATION SYSTEM OK\n");
    debug_heap_layout();

    cmos_init();

    if(!vesa_init(mb_info)) {
        vga_puts("[ERROR] VBE/VESA INITIALISATION FAILED\n");
    } else {
        vga_puts("[ OK ] VBE/VESA OK\n");
    }
    vesa_enable_double_buffer();

    uint8_t boot_count = cmos_read_register(VLOG_CMOS_REG);
    int     debug_boot = 0;

    if (boot_count == 0xFF) boot_count = 0;

    if (boot_count >= VLOG_BOOT_THRESHOLD) {
        debug_boot = 1;
        cmos_write_register(VLOG_CMOS_REG, 0x00);
    } else {
        cmos_write_register(VLOG_CMOS_REG, boot_count + 1);
    }

    if (debug_boot) {
        vlog_init();
        vlog_enable(1);
        vlog_puts("[VLOG] Debug console active\n");
    } else {
        show_boot_logo(!installer_mode);
        boot_progress = 15;
        if (!installer_mode) update_boot_progress();
    }

    if (!debug_boot && !installer_mode) {
        vlog_init();
    }

    scanner_init();
    vga_puts("[INFO] SCANNING HARDWARE START\n");
    scanner_scan_all();
    scanner_dump_all();
    vga_puts("[ OK ] SCANNING HARDWARE FINISH\n");

    paging_init();

    uint32_t kernel_cr3;
    asm volatile("mov %%cr3, %0" : "=r"(kernel_cr3));

    boot_progress = 25;
    if (!installer_mode) update_boot_progress();

    if (acpi_init()) {
        serial_puts("[ACPI] ACPI subsystem is active\n");
    } else {
        serial_puts("[ACPI] ACPI subsystem is DISABLED due to firmware errors\n");
    }
    asm volatile("sti");
    timer_calibrate_tsc();

    device_init();
    notif_init();

    boot_progress = 40;
    if (!installer_mode) update_boot_progress();

    disk_init();

    if (installer_mode) {
        theme_set_defaults();
        uint32_t sw = vesa_get_width();
        uint32_t sh = vesa_get_height();

        if (installer_fs_load(mb_info) != 0) {
            serial_puts("[BOOT] WARNING: installer_fs module missing — text may be missing\n");
        }
        lang_set_code("en");

        vesa_cache_background();
        vesa_init_dirty();
        vesa_mark_dirty_all();
        vesa_cursor_init();
        vesa_cursor_set_visible(1);
        event_init();
        mouse_init();
        keyboard_init();
        gui_init(sw, sh);
        taskbar_init();
        taskbar_disabled = 1;
        installer_run(mb_info);
        while (1) asm volatile("hlt");
    }

    if (debug_boot) {
    } else {
        vlog_init();
    }

    task_init(kernel_cr3);

    clipboard_init();
    fs_opbuf_init();
    fs_watch_init();
    session_init();

    vfs_init();

    disk_t* boot_disk = disk_get(0);
    if (boot_disk) {
        int ext2_part = disk_find_partition_by_type(boot_disk, 0x83);
        if (ext2_part >= 0) {
            if (vfs_mount("0", "/", "ext2") != 0) {
                serial_puts("[VFS] WARNING: Failed to mount ext2 rootfs\n");
                notif_error("VFS", "CRITICAL: Failed to mount Ext2 root filesystem on disk 0.");
            } else {
                serial_puts("[VFS] Root filesystem mounted successfully\n");
                vfs_mkdir_p("/mnt", 0755);
                if (boot_disk->volume_count > 0) {
                    disk_set_volume_mount_info(0, ext2_part, "/", "ext2",
                                               vfs_get_root_sb() ? vfs_get_root_sb()->s_label : NULL);
                }
                vfs_mount_disk_volumes(0, "/mnt");
            }
        } else {
            notif_error("VFS", "CRITICAL: No valid Ext2 partition detected.");
        }
    } else {
        notif_error("VFS", "CRITICAL: Boot disk 0 is missing or corrupted.");
    }

    usb_init();

    audio_init();
    theme_init();

    drvman_init();
    drvman_set_path("/PozitronOS/Sys32/Sysdriv/");
    drvman_scan();
    drvman_autoprobe();
    drvman.dump();

    boot_progress = 50;
    update_boot_progress();

    auth_init();

    lang_init();
    font_registry_scan("/PozitronOS/SysFiles/fonts");
    keymap_init();

    boot_progress = 60;
    update_boot_progress();

    uint32_t screen_width = vesa_get_width();
    uint32_t screen_height = vesa_get_height();

    vesa_cache_background();
    vesa_init_dirty();
    vesa_mark_dirty_all();
    vesa_cursor_init();
    vesa_cursor_set_visible(1);
    boot_progress = 70;
    update_boot_progress();

    boot_progress = 90;
    update_boot_progress();

    event_init();
    mouse_init();
    keyboard_init();

    boot_progress = 100;
    update_boot_progress();

    if (!debug_boot) {
        fade_out_boot_logo();
    }

    if (vesa_is_background_cached() && !debug_boot) {
        vesa_restore_background();
    }

    gui_init(screen_width, screen_height);
    taskbar_init();
    theme_watch_register();

    if (is_first_boot()) {
        taskbar_disabled = 1;
        show_setup_window();

        if (!is_setup_complete()) {
            run_main_loop(setup_done_cb);
        }

        if (!is_setup_complete()) {
            serial_puts("[SYSTEM] Setup did not complete, halting\n");
            while (1) asm volatile("hlt");
        }

        serial_puts("[SETUP] Setup finished, proceeding to login\n");
    }

    serial_puts("\n=== SYSTEM READY ===\n");

    cmos_write_register(VLOG_CMOS_REG, 0x00);

    int run = 1;
    int first_login = 1;

    while (run) {
        char* username = session_do_login(first_login);
        first_login = 0;

        if (!username) {
            notif_warning("Login", "Login cancelled or authentication failed.");
            run = 0;
            break;
        }

        session_clear_logout_request();

        start_desktop(username);
        kfree(username);

        if (!debug_boot) {
            gui_render();
            vesa_cursor_update();
            if (vesa_is_double_buffer_enabled()) {
                vesa_swap_buffers();
            }
        }

        serial_puts("[SESSION] Desktop started\n");

        run_main_loop(logout_requested_cb);

        if (session_is_logout_requested()) {
            session_teardown();
            session_clear_logout_request();
        } else {
            run = 0;
        }
    }

    serial_puts("[SYSTEM] Main loop exited\n");
    while (1) asm volatile("hlt");
}