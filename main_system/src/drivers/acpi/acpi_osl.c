#include <acpi.h>
#include "drivers/acpi.h"
#include "kernel/memory.h"
#include "kernel/paging.h"
#include "kernel/types.h"
#include "drivers/pic.h"
#include "drivers/timer.h"
#include "drivers/serial.h"
#include "lib/mini_printf.h"
#include "drivers/pci.h"
#include "lib/string.h"
#include <stdarg.h>

#define OSL_ACPI_VIRT_BASE   0x70000000
#define OSL_SLOT_COUNT       32
#define OSL_SLOT_SIZE        (256 * 1024)
#define OSL_POOL_START       0x7F000000

extern uint32_t acpi_tables_phys_addr;
extern uint32_t acpi_tables_size;
extern page_directory_t* kernel_directory;

typedef struct {
    uint32_t virt_addr;
    uint32_t phys_addr;
    uint32_t pages;
    int      is_used;
} osl_slot_t;

static osl_slot_t osl_slots[OSL_SLOT_COUNT];
static int osl_slots_ready = 0;

typedef struct {
    volatile uint32_t lock;
} osl_spinlock_t;

typedef struct {
    volatile int count;
    int max_units;
} osl_semaphore_t;

static void osl_slots_init(void) {
    if (osl_slots_ready) return;
    for (int i = 0; i < OSL_SLOT_COUNT; i++) {
        osl_slots[i].virt_addr = OSL_POOL_START + (uint32_t)i * OSL_SLOT_SIZE;
        osl_slots[i].pages = 0;
        osl_slots[i].is_used = 0;
    }
    osl_slots_ready = 1;
}

ACPI_STATUS AcpiOsInitialize(void) {
    return AE_OK;
}

ACPI_STATUS AcpiOsTerminate(void) {
    return AE_OK;
}

ACPI_PHYSICAL_ADDRESS AcpiOsGetRootPointer(void) {
    uint16_t ebda_seg = *(volatile uint16_t*)0x040E;
    uint32_t ebda_phys = (uint32_t)ebda_seg << 4;
    if (ebda_phys >= 0x80000 && ebda_phys < 0xA0000) {
        volatile uint8_t* p = (volatile uint8_t*)ebda_phys;
        for (uint32_t i = 0; i < 1024; i += 16) {
            if (p[i]=='R'&&p[i+1]=='S'&&p[i+2]=='D'&&p[i+3]==' '&&
                p[i+4]=='P'&&p[i+5]=='T'&&p[i+6]=='R'&&p[i+7]==' ') {
                return (ACPI_PHYSICAL_ADDRESS)(ebda_phys + i);
            }
        }
    }
    volatile uint8_t* b = (volatile uint8_t*)0x000E0000;
    for (uint32_t i = 0; i < 0x20000; i += 16) {
        if (b[i]=='R'&&b[i+1]=='S'&&b[i+2]=='D'&&b[i+3]==' '&&
            b[i+4]=='P'&&b[i+5]=='T'&&b[i+6]=='R'&&b[i+7]==' ') {
            return (ACPI_PHYSICAL_ADDRESS)(0x000E0000 + i);
        }
    }
    return 0;
}

ACPI_STATUS AcpiOsPredefinedOverride(const ACPI_PREDEFINED_NAMES* InitVal, ACPI_STRING* NewVal) {
    (void)InitVal;
    if (!NewVal) return AE_BAD_PARAMETER;
    *NewVal = NULL;
    return AE_OK;
}

ACPI_STATUS AcpiOsTableOverride(ACPI_TABLE_HEADER* ExistingTable, ACPI_TABLE_HEADER** NewTable) {
    (void)ExistingTable;
    if (!NewTable) return AE_BAD_PARAMETER;
    *NewTable = NULL;
    return AE_OK;
}

ACPI_STATUS AcpiOsPhysicalTableOverride(ACPI_TABLE_HEADER* ExistingTable,
                                         ACPI_PHYSICAL_ADDRESS* NewAddress,
                                         UINT32* NewTableLength) {
    (void)ExistingTable; (void)NewAddress; (void)NewTableLength;
    return AE_SUPPORT;
}

void* AcpiOsAllocate(ACPI_SIZE Size) {
    return kmalloc((uint32_t)Size);
}

void AcpiOsFree(void* Memory) {
    if (Memory) kfree(Memory);
}

void* AcpiOsMapMemory(ACPI_PHYSICAL_ADDRESS Where, ACPI_SIZE Length) {
    uint32_t phys = (uint32_t)Where;

    if (acpi_tables_size > 0 && phys >= acpi_tables_phys_addr &&
        phys < (acpi_tables_phys_addr + acpi_tables_size)) {
        uint32_t len = (uint32_t)Length;
        if (len == 0) len = 1;
        void* buf = kmalloc(len);
        if (!buf) {
            return NULL;
        }
        volatile uint8_t* src = (volatile uint8_t*)(uint32_t)phys;
        uint8_t* dst = (uint8_t*)buf;
        for (uint32_t i = 0; i < len; i++) dst[i] = src[i];
        return buf;
    }

    if (phys < 0x100000) {
        return (void*)phys;
    }

    osl_slots_init();

    int slot_idx = -1;
    for (int i = 0; i < OSL_SLOT_COUNT; i++) {
        if (!osl_slots[i].is_used) { slot_idx = i; break; }
    }
    if (slot_idx < 0) return NULL;

    uint32_t phys_page = phys & 0xFFFFF000u;
    uint32_t offset    = phys & 0x00000FFFu;
    uint32_t pages     = ((uint32_t)Length + offset + 4095u) / 4096u;

    if (pages * 4096u > OSL_SLOT_SIZE) return NULL;

    uint32_t virt = osl_slots[slot_idx].virt_addr;

    for (uint32_t i = 0; i < pages; i++) {
        paging_map_page(kernel_directory, virt + i * 4096u,
                        phys_page + i * 4096u, PAGE_PRESENT | PAGE_WRITABLE);
    }

    osl_slots[slot_idx].phys_addr = phys_page;
    osl_slots[slot_idx].pages = pages;
    osl_slots[slot_idx].is_used = 1;

    return (void*)(virt + offset);
}

void AcpiOsUnmapMemory(void* LogicalAddress, ACPI_SIZE Size) {
    (void)Size;
    uint32_t virt = (uint32_t)LogicalAddress;

    if (virt < 0x100000) return;

    for (int i = 0; i < OSL_SLOT_COUNT; i++) {
        if (!osl_slots[i].is_used) continue;
        if (virt >= osl_slots[i].virt_addr &&
            virt < osl_slots[i].virt_addr + OSL_SLOT_SIZE) {
            for (uint32_t j = 0; j < osl_slots[i].pages; j++) {
                paging_unmap_page(kernel_directory,
                                  osl_slots[i].virt_addr + j * 4096u);
            }
            osl_slots[i].is_used = 0;
            osl_slots[i].pages = 0;
            asm volatile("mov %%cr3, %%eax; mov %%eax, %%cr3" ::: "eax", "memory");
            return;
        }
    }
}

ACPI_STATUS AcpiOsGetPhysicalAddress(void* LogicalAddress, ACPI_PHYSICAL_ADDRESS* PhysicalAddress) {
    if (!PhysicalAddress) return AE_BAD_PARAMETER;
    uint32_t virt = (uint32_t)LogicalAddress;
    uint32_t phys = paging_get_physical(kernel_directory, virt);
    if (phys == 0 && virt >= 0x100000) return AE_BAD_ADDRESS;
    *PhysicalAddress = (ACPI_PHYSICAL_ADDRESS)phys;
    return AE_OK;
}

ACPI_STATUS AcpiOsCreateLock(ACPI_SPINLOCK* OutHandle) {
    if (!OutHandle) return AE_BAD_PARAMETER;
    osl_spinlock_t* l = kmalloc(sizeof(osl_spinlock_t));
    if (!l) return AE_NO_MEMORY;
    l->lock = 0;
    *OutHandle = (ACPI_SPINLOCK)l;
    return AE_OK;
}

void AcpiOsDeleteLock(ACPI_SPINLOCK Handle) {
    if (Handle) kfree((void*)Handle);
}

ACPI_CPU_FLAGS AcpiOsAcquireLock(ACPI_SPINLOCK Handle) {
    osl_spinlock_t* l = (osl_spinlock_t*)Handle;
    ACPI_CPU_FLAGS flags;
    asm volatile("pushf; pop %0" : "=rm"(flags) :: "memory");
    if (l && l->lock == 0) {
        asm volatile("cli" ::: "memory");
    }
    if (l) l->lock++;
    return flags;
}

void AcpiOsReleaseLock(ACPI_SPINLOCK Handle, ACPI_CPU_FLAGS Flags) {
    (void)Flags;
    osl_spinlock_t* l = (osl_spinlock_t*)Handle;
    if (!l) return;
    if (--l->lock == 0) {
        asm volatile("sti" ::: "memory");
    }
}

ACPI_STATUS AcpiOsCreateSemaphore(UINT32 MaxUnits, UINT32 InitialUnits, ACPI_SEMAPHORE* OutHandle) {
    if (!OutHandle) return AE_BAD_PARAMETER;
    osl_semaphore_t* s = kmalloc(sizeof(osl_semaphore_t));
    if (!s) return AE_NO_MEMORY;
    if (MaxUnits == 0xFFFFFFFFu) MaxUnits = 0x7FFFFFFFu;
    if (InitialUnits > MaxUnits) InitialUnits = MaxUnits;
    s->count = (int)InitialUnits;
    s->max_units = (int)MaxUnits;
    *OutHandle = (ACPI_SEMAPHORE)s;
    return AE_OK;
}

ACPI_STATUS AcpiOsDeleteSemaphore(ACPI_SEMAPHORE Handle) {
    if (!Handle) return AE_BAD_PARAMETER;
    kfree((void*)Handle);
    return AE_OK;
}

ACPI_STATUS AcpiOsWaitSemaphore(ACPI_SEMAPHORE Handle, UINT32 Units, UINT16 Timeout) {
    osl_semaphore_t* s = (osl_semaphore_t*)Handle;
    if (!s) return AE_BAD_PARAMETER;
    if (Units == 0) return AE_OK;
    if (Units > (UINT32)s->max_units) return AE_BAD_PARAMETER;

    uint32_t start = timer_get_ticks();

    while (s->count < (int)Units) {
        if (Timeout == 0) return AE_TIME;
        if (Timeout != 0xFFFF && (timer_get_ticks() - start) >= (uint32_t)Timeout) {
            return AE_TIME;
        }
        asm volatile("pause");
    }
    s->count -= (int)Units;
    return AE_OK;
}

ACPI_STATUS AcpiOsSignalSemaphore(ACPI_SEMAPHORE Handle, UINT32 Units) {
    osl_semaphore_t* s = (osl_semaphore_t*)Handle;
    if (!s) return AE_BAD_PARAMETER;
    if (Units == 0) return AE_OK;
    if ((s->count + (int)Units) > s->max_units) return AE_LIMIT;
    s->count += (int)Units;
    return AE_OK;
}

ACPI_THREAD_ID AcpiOsGetThreadId(void) {
    return (ACPI_THREAD_ID)1;
}

ACPI_STATUS AcpiOsExecute(ACPI_EXECUTE_TYPE Type, ACPI_OSD_EXEC_CALLBACK Function, void* Context) {
    (void)Type;
    if (Function) Function(Context);
    return AE_OK;
}

void AcpiOsWaitEventsComplete(void) {
}

void AcpiOsSleep(UINT64 Milliseconds) {
    timer_sleep_ms((uint32_t)Milliseconds);
}

void AcpiOsStall(UINT32 Microseconds) {
    for (volatile uint32_t i = 0; i < Microseconds * 50u; i++) {
        asm volatile("nop");
    }
}

ACPI_STATUS AcpiOsReadPort(ACPI_IO_ADDRESS Address, UINT32* Value, UINT32 Width) {
    if (!Value) return AE_BAD_PARAMETER;
    switch (Width) {
        case 8:  *Value = (UINT32)inb((uint16_t)Address); return AE_OK;
        case 16: *Value = (UINT32)inw((uint16_t)Address); return AE_OK;
        case 32: *Value = inl((uint16_t)Address);         return AE_OK;
        default: return AE_BAD_PARAMETER;
    }
}

ACPI_STATUS AcpiOsWritePort(ACPI_IO_ADDRESS Address, UINT32 Value, UINT32 Width) {
    switch (Width) {
        case 8:  outb((uint16_t)Address, (uint8_t)Value);  return AE_OK;
        case 16: outw((uint16_t)Address, (uint16_t)Value); return AE_OK;
        case 32: outl((uint16_t)Address, Value);           return AE_OK;
        default: return AE_BAD_PARAMETER;
    }
}

ACPI_STATUS AcpiOsReadMemory(ACPI_PHYSICAL_ADDRESS Address, UINT64* Value, UINT32 Width) {
    if (!Value) return AE_BAD_PARAMETER;
    volatile uint8_t* p = (volatile uint8_t*)(uint32_t)Address;
    switch (Width) {
        case 8:  *Value = *(volatile uint8_t*)p;  return AE_OK;
        case 16: *Value = *(volatile uint16_t*)p; return AE_OK;
        case 32: *Value = *(volatile uint32_t*)p; return AE_OK;
        case 64: {
            uint32_t lo = *(volatile uint32_t*)p;
            uint32_t hi = *(volatile uint32_t*)(p + 4);
            *Value = ((UINT64)hi << 32) | lo;
            return AE_OK;
        }
        default: return AE_BAD_PARAMETER;
    }
}

ACPI_STATUS AcpiOsWriteMemory(ACPI_PHYSICAL_ADDRESS Address, UINT64 Value, UINT32 Width) {
    volatile uint8_t* p = (volatile uint8_t*)(uint32_t)Address;
    switch (Width) {
        case 8:  *(volatile uint8_t*)p  = (uint8_t)Value;  return AE_OK;
        case 16: *(volatile uint16_t*)p = (uint16_t)Value; return AE_OK;
        case 32: *(volatile uint32_t*)p = (uint32_t)Value; return AE_OK;
        case 64: {
            *(volatile uint32_t*)p       = (uint32_t)Value;
            *(volatile uint32_t*)(p + 4) = (uint32_t)(Value >> 32);
            return AE_OK;
        }
        default: return AE_BAD_PARAMETER;
    }
}

ACPI_STATUS AcpiOsReadPciConfiguration(ACPI_PCI_ID* PciId, UINT32 Reg, UINT64* Value, UINT32 Width) {
    if (!PciId || !Value) return AE_BAD_PARAMETER;
    uint8_t bus = (uint8_t)PciId->Bus;
    uint8_t dev = (uint8_t)PciId->Device;
    uint8_t fn  = (uint8_t)PciId->Function;
    switch (Width) {
        case 8:  *Value = (UINT64)pci_read8 (bus, dev, fn, (uint8_t)Reg); return AE_OK;
        case 16: *Value = (UINT64)pci_read16(bus, dev, fn, (uint8_t)Reg); return AE_OK;
        case 32: *Value = (UINT64)pci_read32(bus, dev, fn, (uint8_t)Reg); return AE_OK;
        case 64: {
            uint32_t lo = pci_read32(bus, dev, fn, (uint8_t)Reg);
            uint32_t hi = pci_read32(bus, dev, fn, (uint8_t)(Reg + 4));
            *Value = ((UINT64)hi << 32) | lo;
            return AE_OK;
        }
        default: return AE_BAD_PARAMETER;
    }
}

ACPI_STATUS AcpiOsWritePciConfiguration(ACPI_PCI_ID* PciId, UINT32 Reg, UINT64 Value, UINT32 Width) {
    if (!PciId) return AE_BAD_PARAMETER;
    uint8_t bus = (uint8_t)PciId->Bus;
    uint8_t dev = (uint8_t)PciId->Device;
    uint8_t fn  = (uint8_t)PciId->Function;
    switch (Width) {
        case 8:  pci_write8 (bus, dev, fn, (uint8_t)Reg, (uint8_t)Value);  return AE_OK;
        case 16: pci_write16(bus, dev, fn, (uint8_t)Reg, (uint16_t)Value); return AE_OK;
        case 32: pci_write32(bus, dev, fn, (uint8_t)Reg, (uint32_t)Value); return AE_OK;
        case 64: {
            pci_write32(bus, dev, fn, (uint8_t)Reg,       (uint32_t)Value);
            pci_write32(bus, dev, fn, (uint8_t)(Reg + 4), (uint32_t)(Value >> 32));
            return AE_OK;
        }
        default: return AE_BAD_PARAMETER;
    }
}

static ACPI_OSD_HANDLER osl_sci_routine = NULL;
static void* osl_sci_ctx = NULL;
static uint8_t osl_sci_irq = 0;
static uint8_t osl_sci_installed = 0;

static void osl_sci_bridge(registers_t* r) {
    (void)r;
    if (osl_sci_routine) {
        osl_sci_routine(osl_sci_ctx);
    }
    pic_send_eoi(osl_sci_irq);
}

ACPI_STATUS AcpiOsInstallInterruptHandler(UINT32 InterruptNumber, ACPI_OSD_HANDLER ServiceRoutine, void* Context) {
    if (InterruptNumber >= 16) return AE_BAD_PARAMETER;
    osl_sci_routine = ServiceRoutine;
    osl_sci_ctx = Context;
    osl_sci_irq = (uint8_t)InterruptNumber;
    irq_install_handler(osl_sci_irq, osl_sci_bridge);
    osl_sci_installed = 1;
    return AE_OK;
}

ACPI_STATUS AcpiOsRemoveInterruptHandler(UINT32 InterruptNumber, ACPI_OSD_HANDLER ServiceRoutine) {
    (void)InterruptNumber; (void)ServiceRoutine;
    if (osl_sci_installed) {
        irq_uninstall_handler(osl_sci_irq);
        osl_sci_installed = 0;
    }
    osl_sci_routine = NULL;
    osl_sci_ctx = NULL;
    return AE_OK;
}

UINT64 AcpiOsGetTimer(void) {
    static UINT64 calibrated = 0;
    static UINT64 tsc_per_100ns = 0;

    uint32_t lo, hi;
    asm volatile("rdtsc" : "=a"(lo), "=d"(hi));
    UINT64 tsc = ((UINT64)hi << 32) | lo;

    if (!calibrated) {
        uint32_t t0 = timer_get_ticks();
        while (timer_get_ticks() == t0) asm volatile("pause");
        UINT64 tsc0;
        asm volatile("rdtsc" : "=a"(lo), "=d"(hi));
        tsc0 = ((UINT64)hi << 32) | lo;

        uint32_t target = t0 + 3;
        while (timer_get_ticks() < target) asm volatile("pause");

        asm volatile("rdtsc" : "=a"(lo), "=d"(hi));
        UINT64 tsc1 = ((UINT64)hi << 32) | lo;

        UINT64 delta = tsc1 - tsc0;
        tsc_per_100ns = delta / 200000u;
        if (tsc_per_100ns == 0) tsc_per_100ns = 1;
        calibrated = 1;
    }

    return (tsc / tsc_per_100ns) * 100u;
}

ACPI_STATUS AcpiOsSignal(UINT32 Function, void* Info) {
    (void)Function; (void)Info;
    return AE_OK;
}

ACPI_STATUS AcpiOsEnterSleep(UINT8 SleepState, UINT32 RegaValue, UINT32 RegbValue) {
    (void)SleepState; (void)RegaValue; (void)RegbValue;
    return AE_OK;
}

void AcpiOsVprintf(const char* Format, va_list Args) {
    char buf[512];
    char* out = buf;
    const char* p = Format;
    while (*p && out < buf + 500) {
        if (*p != '%') { *out++ = *p++; continue; }
        p++;
        if (*p == '%') { *out++ = '%'; p++; continue; }
        int prec = -1;
        int width = 0;
        while (*p == '-' || *p == '0' || *p == '+' || *p == ' ' || *p == '#') p++;
        while (*p >= '0' && *p <= '9') { width = width * 10 + (*p - '0'); p++; }
        if (*p == '.') { p++; prec = 0; while (*p >= '0' && *p <= '9') { prec = prec * 10 + (*p - '0'); p++; } }
        if (*p == 'l') { p++; if (*p == 'l') p++; }
        if (*p == 's') {
            char* s = va_arg(Args, char*);
            int n = (prec >= 0) ? prec : (s ? 80 : 0);
            if (s) {
                for (int i = 0; i < n; i++) {
                    char c = s[i];
                    if (c == 0) {
                        if (prec < 0) break;
                        c = ' ';
                    }
                    if (out < buf + 500) *out++ = c;
                }
            }
            p++;
            continue;
        }
        if (*p == 'X' || *p == 'x') {
            unsigned int v = va_arg(Args, unsigned int);
            int n = (prec > 0) ? prec : 1;
            char tmp[16]; int k = 0;
            const char* hx = (*p == 'X') ? "0123456789ABCDEF" : "0123456789abcdef";
            if (v == 0) tmp[k++] = '0';
            else while (v) { tmp[k++] = hx[v & 0xF]; v >>= 4; }
            while (k < n) tmp[k++] = '0';
            while (k < width) { *out++ = '0'; width--; }
            while (k) *out++ = tmp[--k];
            p++;
            continue;
        }
        if (*p == 'd' || *p == 'i') {
            int v = va_arg(Args, int);
            if (v < 0) { *out++ = '-'; v = -v; }
            char tmp[16]; int k = 0;
            if (v == 0) tmp[k++] = '0';
            else while (v) { tmp[k++] = '0' + v % 10; v /= 10; }
            while (k < prec) tmp[k++] = '0';
            while (k) *out++ = tmp[--k];
            p++;
            continue;
        }
        *out++ = '%'; if (*p) *out++ = *p++;
    }
    *out = 0;
    serial_puts(buf);
}

void AcpiOsPrintf(const char* Format, ...) {
    va_list ap;
    va_start(ap, Format);
    AcpiOsVprintf(Format, ap);
    va_end(ap);
}

void AcpiOsRedirectOutput(void* Destination) {
    (void)Destination;
}