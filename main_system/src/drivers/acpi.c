#include "drivers/acpi.h"
#include "kernel/memory.h"
#include "kernel/paging.h"
#include "kernel/types.h"
#include "drivers/serial.h"
#include "drivers/power.h"
#include "core/event.h"
#include "lib/string.h"
#include <acpi.h>

extern page_directory_t* kernel_directory;

static int acpi_is_ready = 0;
static uint8_t g_power_button_fixed_installed = 0;
static uint8_t g_power_button_gpe_count = 0;

#define ACPI_MAX_GPE_HANDLERS 8

typedef struct {
    ACPI_HANDLE gpe_device;
    UINT32      gpe_number;
    uint8_t     is_power_button;
    uint8_t     is_used;
} acpi_gpe_slot_t;

static acpi_gpe_slot_t g_gpe_slots[ACPI_MAX_GPE_HANDLERS];

static void acpi_log_status(const char* prefix, ACPI_STATUS status) {
    serial_puts(prefix);
    serial_puts(": ");
    serial_puts(AcpiFormatException(status));
    serial_puts("\n");
}

static void power_button_signal(void) {
    event_t ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = EVENT_POWER_BUTTON;
    ev.data1 = 0;
    ev.data2 = 0;
    ev.timestamp = 0;
    event_post(ev);
}

static UINT32 power_button_fixed_handler(void* ctx) {
    (void)ctx;
    serial_puts("[ACPI] Power button (fixed event)\n");
    power_button_signal();
    return ACPI_INTERRUPT_HANDLED;
}

static UINT32 power_button_gpe_handler(ACPI_HANDLE device, UINT32 gpe_number,
                                       void* ctx) {
    (void)ctx;
    serial_puts("[ACPI] Power button (GPE ");
    serial_puts_num(gpe_number);
    serial_puts(")\n");

    if (device) {
        AcpiEvaluateObject(device, (char*)"_Lxx", NULL, NULL);
    }

    power_button_signal();

    return ACPI_INTERRUPT_HANDLED;
}

static UINT32 generic_gpe_handler(ACPI_HANDLE device, UINT32 gpe_number,
                                  void* ctx) {
    (void)ctx;
    (void)gpe_number;

    if (device) {
        AcpiEvaluateObject(device, (char*)"_Lxx", NULL, NULL);
        AcpiEvaluateObject(device, (char*)"_Exx", NULL, NULL);
    }

    return ACPI_INTERRUPT_HANDLED;
}

static acpi_gpe_slot_t* gpe_find_free_slot(void) {
    for (int i = 0; i < ACPI_MAX_GPE_HANDLERS; i++) {
        if (!g_gpe_slots[i].is_used) return &g_gpe_slots[i];
    }
    return NULL;
}

static int gpe_slot_exists(ACPI_HANDLE dev, UINT32 num) {
    for (int i = 0; i < ACPI_MAX_GPE_HANDLERS; i++) {
        if (g_gpe_slots[i].is_used &&
            g_gpe_slots[i].gpe_device == dev &&
            g_gpe_slots[i].gpe_number == num) {
            return 1;
        }
    }
    return 0;
}

static int acpi_register_gpe(ACPI_HANDLE dev, UINT32 num, int is_pb) {
    if (gpe_slot_exists(dev, num)) return 0;

    acpi_gpe_slot_t* slot = gpe_find_free_slot();
    if (!slot) {
        serial_puts("[ACPI] No free GPE slot\n");
        return -1;
    }

    ACPI_GPE_HANDLER handler = is_pb ? power_button_gpe_handler
                                     : generic_gpe_handler;

    ACPI_STATUS st = AcpiInstallGpeHandler(dev, num,
                                           ACPI_GPE_LEVEL_TRIGGERED,
                                           handler, NULL);
    if (ACPI_FAILURE(st)) {
        st = AcpiInstallGpeHandler(dev, num,
                                   ACPI_GPE_EDGE_TRIGGERED,
                                   handler, NULL);
    }
    if (ACPI_FAILURE(st)) {
        serial_puts("[ACPI] AcpiInstallGpeHandler failed for GPE ");
        serial_puts_num(num);
        serial_puts(": ");
        serial_puts(AcpiFormatException(st));
        serial_puts("\n");
        return -1;
    }

    st = AcpiEnableGpe(dev, num);
    if (ACPI_FAILURE(st)) {
        serial_puts("[ACPI] AcpiEnableGpe failed for GPE ");
        serial_puts_num(num);
        serial_puts(": ");
        serial_puts(AcpiFormatException(st));
        serial_puts("\n");
        AcpiRemoveGpeHandler(dev, num, handler);
        return -1;
    }

    slot->gpe_device = dev;
    slot->gpe_number = num;
    slot->is_power_button = is_pb ? 1 : 0;
    slot->is_used = 1;

    if (is_pb) g_power_button_gpe_count++;

    serial_puts("[ACPI] GPE ");
    serial_puts_num(num);
    serial_puts(" registered");
    if (is_pb) serial_puts(" (power button)");
    serial_puts("\n");

    return 0;
}

static UINT32 acpi_get_gpe_from_prw(ACPI_HANDLE dev,
                                    UINT32* out_num,
                                    ACPI_HANDLE* out_gpe_dev) {
    ACPI_BUFFER buf;
    buf.Length = ACPI_ALLOCATE_BUFFER;
    buf.Pointer = NULL;

    ACPI_STATUS st = AcpiEvaluateObject(dev, (char*)"_PRW", NULL, &buf);
    if (ACPI_FAILURE(st) || !buf.Pointer) {
        if (buf.Pointer) AcpiOsFree(buf.Pointer);
        return AE_NOT_FOUND;
    }

    ACPI_OBJECT* obj = (ACPI_OBJECT*)buf.Pointer;
    UINT32 result = AE_NOT_FOUND;

    if (obj->Type == ACPI_TYPE_PACKAGE && obj->Package.Count >= 2) {
        ACPI_OBJECT* gpe_obj = &obj->Package.Elements[0];
        ACPI_OBJECT* sys_obj = &obj->Package.Elements[1];

        if (sys_obj->Type == ACPI_TYPE_INTEGER) {
            UINT32 sys_state = (UINT32)sys_obj->Integer.Value;
            if (sys_state == 0 || sys_state == 3 || sys_state == 4) {
                if (gpe_obj->Type == ACPI_TYPE_INTEGER) {
                    *out_num = (UINT32)gpe_obj->Integer.Value;
                    *out_gpe_dev = NULL;
                    result = AE_OK;
                } else if (gpe_obj->Type == ACPI_TYPE_PACKAGE &&
                           gpe_obj->Package.Count >= 2) {
                    ACPI_OBJECT* dev_obj = &gpe_obj->Package.Elements[0];
                    ACPI_OBJECT* num_obj = &gpe_obj->Package.Elements[1];

                    if (num_obj->Type == ACPI_TYPE_INTEGER) {
                        *out_num = (UINT32)num_obj->Integer.Value;

                        if (dev_obj->Type == ACPI_TYPE_LOCAL_REFERENCE) {
                            *out_gpe_dev = dev_obj->Reference.Handle;
                        } else {
                            *out_gpe_dev = NULL;
                        }
                        result = AE_OK;
                    }
                }
            }
        }
    }

    AcpiOsFree(buf.Pointer);
    return result;
}

static void acpi_scan_gpe_from_prw(void) {
    ACPI_HANDLE pwr_btn = NULL;

    ACPI_STATUS st = AcpiGetHandle(NULL, (char*)"\\_SB.PWRB", &pwr_btn);
    if (ACPI_SUCCESS(st) && pwr_btn) {
        UINT32 num = 0;
        ACPI_HANDLE gpe_dev = NULL;

        if (ACPI_SUCCESS(acpi_get_gpe_from_prw(pwr_btn, &num, &gpe_dev))) {
            acpi_register_gpe(gpe_dev, num, 1);
        } else {
            serial_puts("[ACPI] \\_SB.PWRB has no usable _PRW\n");
        }
    } else {
        serial_puts("[ACPI] \\_SB.PWRB not found in namespace\n");
    }
}

static void acpi_scan_prw_recursive(ACPI_HANDLE parent, int depth) {
    if (!parent || depth > 6) return;

    ACPI_HANDLE child = NULL;
    ACPI_HANDLE next = NULL;

    while (ACPI_SUCCESS(AcpiGetNextObject(ACPI_TYPE_ANY, parent, child, &next))) {
        ACPI_OBJECT_TYPE t = ACPI_TYPE_ANY;
        AcpiGetType(next, &t);

        if (t == ACPI_TYPE_DEVICE || t == ACPI_TYPE_THERMAL) {
            UINT32 num = 0;
            ACPI_HANDLE gpe_dev = NULL;

            if (ACPI_SUCCESS(acpi_get_gpe_from_prw(next, &num, &gpe_dev))) {
                int is_pb = 0;

                ACPI_HANDLE pwr_btn = NULL;
                if (ACPI_SUCCESS(AcpiGetHandle(NULL, (char*)"\\_SB.PWRB", &pwr_btn))
                    && pwr_btn == next) {
                    is_pb = 1;
                }

                acpi_register_gpe(gpe_dev, num, is_pb);
            }
        }

        acpi_scan_prw_recursive(next, depth + 1);
        child = next;
    }
}

static void acpi_install_sci_gpe_paths(void) {
    memset(g_gpe_slots, 0, sizeof(g_gpe_slots));
    g_power_button_gpe_count = 0;

    serial_puts("[ACPI] Scanning _PRW for GPEs...\n");
    acpi_scan_gpe_from_prw();

    ACPI_HANDLE sb = NULL;
    if (ACPI_SUCCESS(AcpiGetHandle(NULL, (char*)"\\_SB", &sb)) && sb) {
        acpi_scan_prw_recursive(sb, 0);
    }

    serial_puts("[ACPI] GPE registration complete (");
    serial_puts_num(g_power_button_gpe_count);
    serial_puts(" power-button GPEs)\n");
}

int acpi_init(void) {
    ACPI_STATUS status;

    uint32_t phys_bios = 0x000E0000;
    uint32_t virt_bios = 0x000E0000;
    for (int i = 0; i < 32; i++) {
        paging_map_page(kernel_directory, virt_bios + (i * PAGE_SIZE),
                        phys_bios + (i * PAGE_SIZE), PAGE_PRESENT | PAGE_WRITABLE);
    }

    serial_puts("[ACPI] Initializing subsystem...\n");
    status = AcpiInitializeSubsystem();
    if (ACPI_FAILURE(status)) {
        acpi_log_status("[ACPI] AcpiInitializeSubsystem failed", status);
        return 0;
    }

    serial_puts("[ACPI] Initializing tables...\n");
    status = AcpiInitializeTables(NULL, 0, FALSE);
    if (ACPI_FAILURE(status)) {
        acpi_log_status("[ACPI] AcpiInitializeTables failed", status);
        AcpiTerminate();
        return 0;
    }

    serial_puts("[ACPI] Loading tables (DSDT/SSDT)...\n");
    status = AcpiLoadTables();
    if (ACPI_FAILURE(status)) {
        acpi_log_status("[ACPI] AcpiLoadTables failed", status);
        AcpiTerminate();
        return 0;
    }

    ACPI_TABLE_HEADER* dsdt = NULL;
    status = AcpiGetTable(ACPI_SIG_DSDT, 0, &dsdt);
    if (ACPI_FAILURE(status) || !dsdt) {
        serial_puts("[ACPI] CRITICAL: DSDT not found or invalid. Disabling ACPI.\n");
        AcpiTerminate();
        return 0;
    }

    serial_puts("[ACPI] Enabling subsystem (ACPI mode, GPE, namespace)...\n");
    status = AcpiEnableSubsystem(ACPI_FULL_INITIALIZATION);
    if (ACPI_FAILURE(status)) {
        acpi_log_status("[ACPI] AcpiEnableSubsystem failed", status);
        AcpiTerminate();
        return 0;
    }

    serial_puts("[ACPI] Initializing namespace objects...\n");
    status = AcpiInitializeObjects(ACPI_FULL_INITIALIZATION);
    if (ACPI_FAILURE(status)) {
        acpi_log_status("[ACPI] AcpiInitializeObjects failed", status);
        AcpiTerminate();
        return 0;
    }

    serial_puts("[ACPI] Installing power button fixed handler...\n");
    status = AcpiInstallFixedEventHandler(ACPI_EVENT_POWER_BUTTON,
                                          power_button_fixed_handler, NULL);
    if (ACPI_FAILURE(status)) {
        if (status == AE_ALREADY_EXISTS) {
            serial_puts("[ACPI] Fixed power button is already handled by firmware\n");
        } else {
            acpi_log_status("[ACPI] AcpiInstallFixedEventHandler failed", status);
        }
        g_power_button_fixed_installed = 0;
    } else {
        g_power_button_fixed_installed = 1;
        serial_puts("[ACPI] Fixed power button handler installed\n");
    }

    acpi_install_sci_gpe_paths();

    acpi_is_ready = 1;
    serial_puts("[ACPI] ACPI ready for command\n");
    return 1;
}

void acpi_poweroff(void) {
    if (!acpi_is_ready) {
        serial_puts("[ACPI] Poweroff requested, but ACPI is not ready\n");
        while (1) { asm volatile("hlt"); }
    }

    serial_puts("[ACPI] Entering S5 sleep state...\n");
    ACPI_STATUS status = AcpiEnterSleepStatePrep(ACPI_STATE_S5);
    if (ACPI_FAILURE(status)) {
        acpi_log_status("[ACPI] AcpiEnterSleepStatePrep failed", status);
    }

    status = AcpiEnterSleepState(ACPI_STATE_S5);
    if (ACPI_FAILURE(status)) {
        acpi_log_status("[ACPI] AcpiEnterSleepState failed", status);
    }

    for (volatile int i = 0; i < 10000000; i++);
    while (1) { asm volatile("hlt"); }
}

void acpi_reboot(void) {
    if (!acpi_is_ready) {
        serial_puts("[ACPI] Reboot requested, but ACPI is not ready\n");
        while (1) { asm volatile("hlt"); }
    }

    serial_puts("[ACPI] Executing system reboot...\n");
    ACPI_STATUS status = AcpiReset();
    if (ACPI_FAILURE(status)) {
        acpi_log_status("[ACPI] AcpiReset failed", status);
    }

    for (volatile int i = 0; i < 10000000; i++);
    while (1) { asm volatile("hlt"); }
}