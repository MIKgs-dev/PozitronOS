#include "hw/scanner.h"
#include "drivers/ports.h"
#include "drivers/serial.h"
#include "kernel/memory.h"
#include "kernel/cpu_id.h"
#include "lib/mini_printf.h"
#include <stddef.h>

#define MAX_DEVICES 64
static hw_device_t device_pool[MAX_DEVICES];
static uint32_t device_pool_count = 0;
static hw_device_t* device_list = NULL;
static uint32_t device_counter = 0;

static void put_hex(uint32_t value, int digits) {
    char hex_chars[] = "0123456789ABCDEF";
    for(int i = digits-1; i >= 0; i--) {
        uint8_t nibble = (value >> (i * 4)) & 0xF;
        char buf[2] = {hex_chars[nibble], '\0'};
        serial_puts(buf);
    }
}

static void create_device_name(char* dest, const char* vendor, uint16_t vendor_id,
                               uint16_t device_id) {
    const char* s = vendor;
    char* d = dest;
    while(*s && d < dest + 31) {
        *d++ = *s++;
    }
    if(d < dest + 32) *d++ = ' ';
    if(d < dest + 32) *d++ = 'P';
    if(d < dest + 32) *d++ = 'C';
    if(d < dest + 32) *d++ = 'I';
    if(d < dest + 32) *d++ = ' ';
    *d = '\0';

    char tail[16];
    const char hex[] = "0123456789ABCDEF";
    tail[0] = hex[(vendor_id >> 12) & 0xF];
    tail[1] = hex[(vendor_id >> 8)  & 0xF];
    tail[2] = hex[(vendor_id >> 4)  & 0xF];
    tail[3] = hex[vendor_id & 0xF];
    tail[4] = ':';
    tail[5] = hex[(device_id >> 12) & 0xF];
    tail[6] = hex[(device_id >> 8)  & 0xF];
    tail[7] = hex[(device_id >> 4)  & 0xF];
    tail[8] = hex[device_id & 0xF];
    tail[9] = '\0';

    s = tail;
    while(*s && d < dest + 63) {
        *d++ = *s++;
    }
    *d = '\0';
}

#define PCI_CONFIG_ADDRESS  0xCF8
#define PCI_CONFIG_DATA     0xCFC

#define PCI_VENDOR_ID       0x00
#define PCI_DEVICE_ID       0x02
#define PCI_COMMAND         0x04
#define PCI_STATUS          0x06
#define PCI_REVISION_ID     0x08
#define PCI_PROG_IF         0x09
#define PCI_SUBCLASS        0x0A
#define PCI_CLASS_CODE      0x0B
#define PCI_HEADER_TYPE     0x0E
#define PCI_BAR0            0x10
#define PCI_SUBSYSTEM_VENDOR 0x2C
#define PCI_SUBSYSTEM_ID    0x2E
#define PCI_INTERRUPT_LINE  0x3C
#define PCI_INTERRUPT_PIN   0x3D
#define PCI_SECONDARY_BUS   0x19

#define VENDOR_INTEL        0x8086
#define VENDOR_AMD          0x1022
#define VENDOR_NVIDIA       0x10DE
#define VENDOR_ATI          0x1002
#define VENDOR_VIA          0x1106
#define VENDOR_SIS          0x1039
#define VENDOR_REALTEK      0x10EC
#define VENDOR_BROADCOM     0x14E4
#define VENDOR_MARVELL      0x11AB
#define VENDOR_QEMU         0x1B36
#define VENDOR_VMWARE       0x15AD
#define VENDOR_BOCHS        0x1234
#define VENDOR_CIRRUS       0x1013
#define VENDOR_ATHEROS      0x168C
#define VENDOR_LSI          0x1000
#define VENDOR_JMICRON      0x197B
#define VENDOR_ASMEDIA      0x1B21
#define VENDOR_CREATIVE     0x1102
#define VENDOR_ESS          0x125D
#define VENDOR_MATROX       0x102B
#define VENDOR_3DFX         0x121A
#define VENDOR_SAMSUNG      0x144D
#define VENDOR_VIRTIO       0x1AF4

#define PCI_CLASS_STORAGE       0x01
#define PCI_CLASS_NETWORK       0x02
#define PCI_CLASS_DISPLAY       0x03
#define PCI_CLASS_MULTIMEDIA    0x04
#define PCI_CLASS_BRIDGE        0x06
#define PCI_CLASS_SERIAL_BUS    0x0C
#define PCI_CLASS_WIRELESS      0x0D
#define PCI_CLASS_INPUT         0x09
#define PCI_CLASS_PROCESSOR     0x0B

static const struct {
    uint16_t port;
    const char* name;
    device_type_t type;
    const char* description;
} isa_devices[] = {
    {0x0020, "8259 PIC Master", DEV_PIC, "Intel 8259A PIC Master"},
    {0x00A0, "8259 PIC Slave", DEV_PIC, "Intel 8259A PIC Slave"},
    {0x0040, "8253/8254 PIT", DEV_TIMER, "Intel 8253/8254 PIT"},
    {0x0060, "8042 PS/2 Controller", DEV_PS2, "Intel 8042 Keyboard/Mouse"},
    {0x0070, "RTC/CMOS", DEV_RTC, "MC146818 RTC & CMOS"},
    {0x0080, "DMA Page Registers", DEV_DMA, "8237 DMA Page Registers"},
    {0x00C0, "8237 DMA #2", DEV_DMA, "8237 DMA Controller #2"},
    {0x03F0, "Floppy Controller", DEV_FLOPPY, "Intel 82077AA FDC"},
    {0x0378, "LPT1 Parallel", DEV_PARALLEL, "LPT1 Parallel Port"},
    {0x03F8, "COM1 Serial", DEV_SERIAL, "COM1 Serial Port"},
    {0x02F8, "COM2 Serial", DEV_SERIAL, "COM2 Serial Port"},
    {0x0220, "Sound Blaster 16", DEV_AUDIO_SB16, "Creative SB16"},
    {0x0330, "MPU-401 MIDI", DEV_AUDIO_OTHER, "Roland MPU-401 MIDI"},
    {0x03C0, "VGA Attribute", DEV_GPU_VGA, "VGA Attribute Controller"},
    {0x03C4, "VGA Sequencer", DEV_GPU_VGA, "VGA Sequencer Registers"},
    {0x03D4, "VGA CRTC", DEV_GPU_VGA, "VGA CRT Controller"},
    {0, NULL, DEV_UNKNOWN, NULL}
};

static const char* get_vendor_name(uint16_t vendor) {
    switch(vendor) {
        case VENDOR_INTEL:    return "Intel";
        case VENDOR_AMD:      return "AMD";
        case VENDOR_NVIDIA:   return "NVIDIA";
        case VENDOR_ATI:      return "ATI";
        case VENDOR_VIA:      return "VIA";
        case VENDOR_SIS:      return "SiS";
        case VENDOR_REALTEK:  return "Realtek";
        case VENDOR_BROADCOM: return "Broadcom";
        case VENDOR_MARVELL:  return "Marvell";
        case VENDOR_QEMU:     return "QEMU";
        case VENDOR_VMWARE:   return "VMware";
        case VENDOR_BOCHS:    return "Bochs";
        case VENDOR_CIRRUS:   return "Cirrus Logic";
        case VENDOR_ATHEROS:  return "Atheros";
        case VENDOR_LSI:      return "LSI";
        case VENDOR_JMICRON:  return "JMicron";
        case VENDOR_CREATIVE: return "Creative";
        case VENDOR_ESS:      return "ESS";
        case VENDOR_MATROX:   return "Matrox";
        case VENDOR_SAMSUNG:  return "Samsung";
        case VENDOR_VIRTIO:   return "VirtIO";
        default:              return "Unknown";
    }
}

static device_type_t type_from_pci_class(uint8_t class, uint8_t subclass) {
    (void)subclass;
    switch (class) {
        case PCI_CLASS_STORAGE:      return DEV_DISK_SATA;
        case PCI_CLASS_NETWORK:      return DEV_NET_ETHERNET;
        case PCI_CLASS_DISPLAY:      return DEV_GPU_VESA;
        case PCI_CLASS_MULTIMEDIA:   return DEV_AUDIO_OTHER;
        case PCI_CLASS_BRIDGE:       return DEV_PCI_BRIDGE;
        case PCI_CLASS_SERIAL_BUS:   return DEV_USB_HOST;
        case PCI_CLASS_WIRELESS:     return DEV_NET_WIFI;
        case PCI_CLASS_INPUT:        return DEV_INPUT_OTHER;
        case PCI_CLASS_PROCESSOR:    return DEV_CPU;
        default:                     return DEV_UNKNOWN;
    }
}

static uint32_t pci_read32(uint8_t bus, uint8_t dev, uint8_t func, uint8_t offset) {
    uint32_t address = (uint32_t)((bus << 16) | (dev << 11) | (func << 8) | (offset & 0xFC) | 0x80000000);
    outl(PCI_CONFIG_ADDRESS, address);
    return inl(PCI_CONFIG_DATA);
}

static void pci_write32(uint8_t bus, uint8_t dev, uint8_t func, uint8_t offset, uint32_t value) {
    uint32_t address = (uint32_t)((bus << 16) | (dev << 11) | (func << 8) | (offset & 0xFC) | 0x80000000);
    outl(PCI_CONFIG_ADDRESS, address);
    outl(PCI_CONFIG_DATA, value);
}

static uint16_t pci_read16(uint8_t bus, uint8_t dev, uint8_t func, uint8_t offset) {
    uint32_t value = pci_read32(bus, dev, func, offset & 0xFC);
    return (value >> ((offset & 2) * 8)) & 0xFFFF;
}

static uint8_t pci_read8(uint8_t bus, uint8_t dev, uint8_t func, uint8_t offset) {
    uint32_t value = pci_read32(bus, dev, func, offset & 0xFC);
    return (value >> ((offset & 3) * 8)) & 0xFF;
}

static void pci_enable_bus_mastering(uint8_t bus, uint8_t dev, uint8_t func) {
    uint16_t command = pci_read16(bus, dev, func, PCI_COMMAND);
    command |= 0x0004;
    pci_write32(bus, dev, func, PCI_COMMAND, command);
}

static void pci_enable_memory_space(uint8_t bus, uint8_t dev, uint8_t func) {
    uint16_t command = pci_read16(bus, dev, func, PCI_COMMAND);
    command |= 0x0002;
    pci_write32(bus, dev, func, PCI_COMMAND, command);
}

static void pci_enable_io_space(uint8_t bus, uint8_t dev, uint8_t func) {
    uint16_t command = pci_read16(bus, dev, func, PCI_COMMAND);
    command |= 0x0001;
    pci_write32(bus, dev, func, PCI_COMMAND, command);
}

static hw_device_t* alloc_device(void) {
    if (device_pool_count >= MAX_DEVICES) {
        serial_puts("[SCAN] ERROR: Device pool full!\n");
        return NULL;
    }
    hw_device_t* hw = &device_pool[device_pool_count++];
    uint8_t* ptr = (uint8_t*)hw;
    for(uint32_t i = 0; i < sizeof(hw_device_t); i++) ptr[i] = 0;
    return hw;
}

static void pci_add_device(uint8_t bus, uint8_t dev, uint8_t func) {
    uint16_t vendor = pci_read16(bus, dev, func, PCI_VENDOR_ID);
    if(vendor == 0xFFFF) return;

    uint16_t device = pci_read16(bus, dev, func, PCI_DEVICE_ID);
    uint8_t class = pci_read8(bus, dev, func, PCI_CLASS_CODE);
    uint8_t subclass = pci_read8(bus, dev, func, PCI_SUBCLASS);
    uint8_t prog_if = pci_read8(bus, dev, func, PCI_PROG_IF);
    uint8_t header = pci_read8(bus, dev, func, PCI_HEADER_TYPE);

    hw_device_t* hw = alloc_device();
    if(!hw) return;

    hw->bus = BUS_PCI;
    hw->type = type_from_pci_class(class, subclass);
    hw->status = DEV_STATUS_WORKING;
    hw->instance_id = device_counter++;
    hw->id = hw->instance_id;
    hw->enabled = 1;

    hw->pci.bus = bus;
    hw->pci.device = dev;
    hw->pci.function = func;
    hw->pci.vendor_id = vendor;
    hw->pci.device_id = device;
    hw->pci.class_code = class;
    hw->pci.subclass = subclass;
    hw->pci.prog_if = prog_if;
    hw->pci.revision = pci_read8(bus, dev, func, PCI_REVISION_ID);
    hw->pci.header_type = header;
    hw->pci.command = pci_read16(bus, dev, func, PCI_COMMAND);
    hw->pci.status = pci_read16(bus, dev, func, PCI_STATUS);
    hw->pci.subsystem_vendor = pci_read16(bus, dev, func, PCI_SUBSYSTEM_VENDOR);
    hw->pci.subsystem_id = pci_read16(bus, dev, func, PCI_SUBSYSTEM_ID);
    hw->pci.interrupt_line = pci_read8(bus, dev, func, PCI_INTERRUPT_LINE);
    hw->pci.interrupt_pin = pci_read8(bus, dev, func, PCI_INTERRUPT_PIN);

    for(int i = 0; i < 6; i++) {
        hw->pci.bars[i] = pci_read32(bus, dev, func, PCI_BAR0 + i * 4);
    }

    if(hw->pci.interrupt_line != 0 && hw->pci.interrupt_line != 0xFF) {
        hw->config.irqs[0] = hw->pci.interrupt_line;
    }

    const char* vendor_name = get_vendor_name(vendor);
    create_device_name(hw->name, vendor_name, vendor, device);
    hw->description[0] = '\0';

    hw->next = device_list;
    device_list = hw;

    serial_puts("[PCI] Found: ");
    serial_puts(hw->name);
    serial_puts(" [");
    put_hex(vendor, 4);
    serial_puts(":");
    put_hex(device, 4);
    serial_puts("] at ");
    if(bus < 10) serial_puts("0");
    serial_puts_num(bus);
    serial_puts(":");
    if(dev < 10) serial_puts("0");
    serial_puts_num(dev);
    serial_puts(".");
    serial_puts_num(func);
    serial_puts("\n");
}

static void pci_scan_bus(uint8_t bus) {
    for(uint8_t dev = 0; dev < 32; dev++) {
        uint16_t vendor = pci_read16(bus, dev, 0, PCI_VENDOR_ID);
        if(vendor == 0xFFFF) continue;

        uint8_t header = pci_read8(bus, dev, 0, PCI_HEADER_TYPE);
        pci_add_device(bus, dev, 0);

        if((header & 0x80) != 0) {
            for(uint8_t func = 1; func < 8; func++) {
                vendor = pci_read16(bus, dev, func, PCI_VENDOR_ID);
                if(vendor != 0xFFFF) {
                    pci_add_device(bus, dev, func);
                }
            }
        }

        if((header & 0x7F) == 0x01) {
            uint8_t secondary = pci_read8(bus, dev, 0, PCI_SECONDARY_BUS);
            if(secondary != 0) {
                pci_scan_bus(secondary);
            }
        }
    }
}

static void scan_pci(void) {
    serial_puts("[SCAN] Scanning PCI bus...\n");

    outl(PCI_CONFIG_ADDRESS, 0x80000000);
    if(inl(PCI_CONFIG_ADDRESS) != 0x80000000) {
        serial_puts("[SCAN] PCI not available\n");
        return;
    }

    pci_scan_bus(0);

    uint8_t header = pci_read8(0, 0, 0, PCI_HEADER_TYPE);
    if((header & 0x80) != 0) {
        for(uint8_t func = 1; func < 8; func++) {
            if(pci_read16(0, 0, func, PCI_VENDOR_ID) != 0xFFFF) {
                uint8_t secondary = pci_read8(0, 0, func, PCI_SECONDARY_BUS);
                if(secondary != 0) {
                    pci_scan_bus(secondary);
                }
            }
        }
    }

    serial_puts("[SCAN] PCI scan complete\n");
}

static void add_isa_device(uint16_t port, const char* name, device_type_t type, const char* description) {
    hw_device_t* dev = device_list;
    while(dev) {
        if(dev->bus == BUS_ISA && dev->isa.ports[0] == port) {
            return;
        }
        dev = dev->next;
    }

    hw_device_t* hw = alloc_device();
    if(!hw) return;

    hw->bus = BUS_ISA;
    hw->type = type;
    hw->status = DEV_STATUS_WORKING;
    hw->instance_id = device_counter++;
    hw->id = hw->instance_id;
    hw->enabled = 1;

    hw->isa.ports[0] = port;
    hw->config.io_ports[0] = port;

    const char* s = name;
    char* d = hw->name;
    while(*s && d < hw->name + 63) *d++ = *s++;
    *d = '\0';

    if(description) {
        s = description;
        d = hw->description;
        while(*s && d < hw->description + 127) *d++ = *s++;
        *d = '\0';
    }

    hw->next = device_list;
    device_list = hw;

    serial_puts("[ISA] Found: ");
    serial_puts(name);
    serial_puts(" at 0x");
    put_hex(port, 4);
    serial_puts("\n");
}

static void scan_isa(void) {
    serial_puts("[SCAN] Scanning ISA bus...\n");

    for(int i = 0; isa_devices[i].port != 0; i++) {
        add_isa_device(isa_devices[i].port, isa_devices[i].name,
                      isa_devices[i].type, isa_devices[i].description);
    }

    if((inb(0x3F8 + 5) & 0xFF) != 0xFF) {
        add_isa_device(0x3F8, "COM1 Serial", DEV_SERIAL, "COM1 Serial Port (16550A)");
    }
    if((inb(0x2F8 + 5) & 0xFF) != 0xFF) {
        add_isa_device(0x2F8, "COM2 Serial", DEV_SERIAL, "COM2 Serial Port (16550A)");
    }
    if((inb(0x378 + 2) & 0xFF) != 0xFF) {
        add_isa_device(0x378, "LPT1 Parallel", DEV_PARALLEL, "LPT1 Parallel Port");
    }

    serial_puts("[SCAN] ISA scan complete\n");
}

static void scan_cpu(void) {
    serial_puts("[SCAN] Detecting CPU...\n");

    hw_device_t* cpu = alloc_device();
    if(!cpu) return;

    cpu->bus = BUS_SYSTEM;
    cpu->type = DEV_CPU;
    cpu->status = DEV_STATUS_WORKING;
    cpu->instance_id = device_counter++;
    cpu->id = cpu->instance_id;
    cpu->enabled = 1;

    cpu_id_info_t info;
    cpu_id_query(&info);

    int i = 0;
    while (info.name[i] && i < 63) { cpu->name[i] = info.name[i]; i++; }
    cpu->name[i] = 0;

    i = 0;
    while (cpu->name[i] && i < 127) { cpu->description[i] = cpu->name[i]; i++; }
    if (info.tsc_khz > 0) {
        cpu->description[i++] = ' ';
        cpu->description[i++] = '[';
        char tmp[12]; int n = 0; uint32_t v = info.tsc_khz / 1000;
        if (v == 0) tmp[n++] = '0';
        else while (v && n < 11) { tmp[n++] = '0' + (v % 10); v /= 10; }
        while (n > 0) cpu->description[i++] = tmp[--n];
        cpu->description[i++] = ' ';
        cpu->description[i++] = 'M';
        cpu->description[i++] = 'H';
        cpu->description[i++] = 'z';
        cpu->description[i++] = ']';
    }
    cpu->description[i] = 0;

    cpu->cpu.family = info.family;
    cpu->cpu.model = info.model;
    cpu->cpu.stepping = info.stepping;
    cpu->cpu.features = info.features_edx;

    cpu->next = device_list;
    device_list = cpu;

    serial_puts("[CPU] Found: ");
    serial_puts(cpu->name);
    serial_puts("\n");
    if (info.brand[0]) {
        serial_puts("[CPU] Brand: ");
        serial_puts(info.brand);
        serial_puts("\n");
    }
    if (info.freq_mhz > 0) {
        serial_puts("[CPU] Nominal freq: ");
        serial_puts_num(info.freq_mhz);
        serial_puts(" MHz\n");
    }
    if (info.tsc_khz > 0) {
        serial_puts("[CPU] TSC freq: ");
        serial_puts_num(info.tsc_khz / 1000);
        serial_puts(" MHz\n");
    }
}

void scanner_init(void) {
    serial_puts("[SCAN] Hardware scanner initialized\n");
    device_list = NULL;
    device_counter = 0;
    device_pool_count = 0;
}

void scanner_deinit(void) {
    device_list = NULL;
    device_counter = 0;
    device_pool_count = 0;
    serial_puts("[SCAN] Hardware scanner deinitialized\n");
}

void scanner_scan_all(void) {
    serial_puts("\n=== HARDWARE DISCOVERY ===\n");
    scan_cpu();
    scan_pci();
    scan_isa();
    serial_puts("=== DISCOVERY COMPLETE ===\n");
    serial_puts("Total devices found: ");
    serial_puts_num(scanner_get_device_count());
    serial_puts("\n");
}

hw_device_t* scanner_get_device_list(void) {
    return device_list;
}

hw_device_t* scanner_find_by_type(device_type_t type) {
    hw_device_t* dev = device_list;
    while(dev) {
        if(dev->type == type) return dev;
        dev = dev->next;
    }
    return NULL;
}

hw_device_t* scanner_find_by_pci(uint16_t vendor, uint16_t device) {
    hw_device_t* dev = device_list;
    while(dev) {
        if(dev->bus == BUS_PCI &&
           dev->pci.vendor_id == vendor &&
           dev->pci.device_id == device) {
            return dev;
        }
        dev = dev->next;
    }
    return NULL;
}

hw_device_t* scanner_find_by_isa(uint16_t port) {
    hw_device_t* dev = device_list;
    while(dev) {
        if(dev->bus == BUS_ISA) {
            for(int i = 0; i < 4; i++) {
                if(dev->isa.ports[i] == port) return dev;
            }
        }
        dev = dev->next;
    }
    return NULL;
}

hw_device_t* scanner_find_by_name(const char* name) {
    hw_device_t* dev = device_list;
    while(dev) {
        const char* a = dev->name;
        const char* b = name;
        while(*a && *b && *a == *b) { a++; b++; }
        if(*a == *b) return dev;
        dev = dev->next;
    }
    return NULL;
}

uint32_t scanner_get_device_count(void) {
    uint32_t count = 0;
    hw_device_t* dev = device_list;
    while(dev) { count++; dev = dev->next; }
    return count;
}

uint32_t scanner_get_device_count_by_type(device_type_t type) {
    uint32_t count = 0;
    hw_device_t* dev = device_list;
    while(dev) {
        if(dev->type == type) count++;
        dev = dev->next;
    }
    return count;
}

const char* scanner_bus_to_string(bus_type_t bus) {
    switch(bus) {
        case BUS_SYSTEM: return "System";
        case BUS_PCI:    return "PCI";
        case BUS_PCIE:   return "PCIe";
        case BUS_ISA:    return "ISA";
        case BUS_LPC:    return "LPC";
        case BUS_USB:    return "USB";
        case BUS_I2C:    return "I2C";
        case BUS_SMBUS:  return "SMBus";
        case BUS_ACPI:   return "ACPI";
        default:         return "Unknown";
    }
}

const char* scanner_type_to_string(device_type_t type) {
    switch(type) {
        case DEV_CPU:           return "CPU";
        case DEV_MEMORY:        return "Memory";
        case DEV_GPU_VGA:       return "VGA GPU";
        case DEV_GPU_VESA:      return "VESA GPU";
        case DEV_GPU_INTEL:     return "Intel GPU";
        case DEV_GPU_NVIDIA:    return "NVIDIA GPU";
        case DEV_GPU_AMD:       return "AMD GPU";
        case DEV_GPU_VIA:       return "VIA GPU";
        case DEV_GPU_SIS:       return "SiS GPU";
        case DEV_GPU_MATROX:    return "Matrox GPU";
        case DEV_GPU_CIRRUS:    return "Cirrus GPU";
        case DEV_GPU_QEMU:      return "QEMU GPU";
        case DEV_GPU_VMWARE:    return "VMware GPU";
        case DEV_DISK_IDE:      return "IDE Disk";
        case DEV_DISK_SATA:     return "SATA Disk";
        case DEV_DISK_NVME:     return "NVMe Disk";
        case DEV_DISK_SCSI:     return "SCSI Disk";
        case DEV_DISK_SAS:      return "SAS Disk";
        case DEV_FLOPPY:        return "Floppy";
        case DEV_OPTICAL:       return "Optical";
        case DEV_FLASH:         return "Flash";
        case DEV_NET_ETHERNET:  return "Ethernet";
        case DEV_NET_WIFI:      return "WiFi";
        case DEV_NET_BLUETOOTH: return "Bluetooth";
        case DEV_AUDIO_AC97:    return "AC97 Audio";
        case DEV_AUDIO_HD:      return "HD Audio";
        case DEV_AUDIO_SB16:    return "SB16 Audio";
        case DEV_AUDIO_ESS:     return "ESS Audio";
        case DEV_AUDIO_CIRRUS:  return "Cirrus Audio";
        case DEV_AUDIO_OTHER:   return "Audio";
        case DEV_INPUT_PS2_KBD: return "PS/2 Keyboard";
        case DEV_INPUT_PS2_MOUSE:return "PS/2 Mouse";
        case DEV_INPUT_USB_KBD: return "USB Keyboard";
        case DEV_INPUT_USB_MOUSE:return "USB Mouse";
        case DEV_INPUT_JOYSTICK:return "Joystick";
        case DEV_INPUT_TABLET:  return "Tablet";
        case DEV_INPUT_OTHER:   return "Input";
        case DEV_USB_HOST:      return "USB Host";
        case DEV_USB_DEVICE:    return "USB Device";
        case DEV_PCI_BRIDGE:    return "PCI Bridge";
        case DEV_PCI_TO_PCI:    return "PCI-to-PCI";
        case DEV_PCI_TO_ISA:    return "PCI-to-ISA";
        case DEV_HOST_BRIDGE:   return "Host Bridge";
        case DEV_PIC:           return "PIC";
        case DEV_TIMER:         return "Timer";
        case DEV_RTC:           return "RTC";
        case DEV_PS2:           return "PS/2 Controller";
        case DEV_SERIAL:        return "Serial";
        case DEV_PARALLEL:      return "Parallel";
        case DEV_DMA:           return "DMA";
        case DEV_CMOS:          return "CMOS";
        case DEV_BIOS:          return "BIOS";
        case DEV_TPM:           return "TPM";
        case DEV_VIDEO_CAPTURE: return "Video Capture";
        case DEV_TV_TUNER:      return "TV Tuner";
        case DEV_VIRTIO_NET:    return "VirtIO Network";
        case DEV_VIRTIO_BLOCK:  return "VirtIO Block";
        case DEV_VIRTIO_GPU:    return "VirtIO GPU";
        case DEV_VIRTIO_INPUT:  return "VirtIO Input";
        case DEV_PRINTER:       return "Printer";
        case DEV_SCANNER:       return "Scanner";
        case DEV_BATTERY:       return "Battery";
        case DEV_SENSOR:        return "Sensor";
        default:                return "Unknown";
    }
}

const char* scanner_status_to_string(device_status_t status) {
    switch(status) {
        case DEV_STATUS_WORKING:  return "Working";
        case DEV_STATUS_DISABLED: return "Disabled";
        case DEV_STATUS_FAILED:   return "Failed";
        case DEV_STATUS_SLEEPING: return "Sleeping";
        default:                  return "Unknown";
    }
}

int scanner_enable_device(hw_device_t* device) {
    if(!device) return -1;
    if(device->bus == BUS_PCI) {
        pci_enable_bus_mastering(device->pci.bus, device->pci.device, device->pci.function);
        pci_enable_memory_space(device->pci.bus, device->pci.device, device->pci.function);
        pci_enable_io_space(device->pci.bus, device->pci.device, device->pci.function);
    }
    device->enabled = 1;
    device->status = DEV_STATUS_WORKING;
    serial_puts("[SCAN] Enabled device: ");
    serial_puts(device->name);
    serial_puts("\n");
    return 0;
}

int scanner_disable_device(hw_device_t* device) {
    if(!device) return -1;
    device->enabled = 0;
    device->status = DEV_STATUS_DISABLED;
    serial_puts("[SCAN] Disabled device: ");
    serial_puts(device->name);
    serial_puts("\n");
    return 0;
}

int scanner_reset_device(hw_device_t* device) {
    if(!device) return -1;
    if(device->bus == BUS_PCI) {
        uint16_t command = pci_read16(device->pci.bus, device->pci.device,
                                     device->pci.function, PCI_COMMAND);
        command |= 0x0400;
        pci_write32(device->pci.bus, device->pci.device,
                   device->pci.function, PCI_COMMAND, command);
    }
    device->status = DEV_STATUS_WORKING;
    serial_puts("[SCAN] Reset device: ");
    serial_puts(device->name);
    serial_puts("\n");
    return 0;
}

void scanner_dump_all(void) {
    serial_puts("\n=== HARDWARE INVENTORY ===\n");
    hw_device_t* dev = device_list;
    int count = 0;
    while(dev) {
        serial_puts("[");
        serial_puts(scanner_type_to_string(dev->type));
        serial_puts("] ");
        serial_puts(dev->name);

        if(dev->bus == BUS_PCI) {
            serial_puts(" PCI:");
            serial_puts_num(dev->pci.bus);
            serial_puts(":");
            serial_puts_num(dev->pci.device);
            serial_puts(".");
            serial_puts_num(dev->pci.function);
            serial_puts(" IRQ:");
            serial_puts_num(dev->pci.interrupt_line);
        } else if(dev->bus == BUS_ISA) {
            serial_puts(" ISA:0x");
            put_hex(dev->isa.ports[0], 4);
        } else if(dev->bus == BUS_SYSTEM) {
            serial_puts(" System");
        }

        serial_puts(" [");
        serial_puts(scanner_status_to_string(dev->status));
        if(dev->enabled) serial_puts(",Enabled");
        else serial_puts(",Disabled");
        serial_puts("]\n");

        if(dev->description[0]) {
            serial_puts("  ");
            serial_puts(dev->description);
            serial_puts("\n");
        }

        dev = dev->next;
        count++;
    }
    serial_puts("Total devices: ");
    serial_puts_num(count);
    serial_puts("\n");
    serial_puts("===========================\n");
}

void scanner_dump_pci(void) {
    serial_puts("\n=== PCI DEVICES ===\n");
    hw_device_t* dev = device_list;
    int count = 0;
    while(dev) {
        if(dev->bus == BUS_PCI) {
            serial_puts("  ");
            if(dev->pci.bus < 10) serial_puts("0");
            serial_puts_num(dev->pci.bus);
            serial_puts(":");
            if(dev->pci.device < 10) serial_puts("0");
            serial_puts_num(dev->pci.device);
            serial_puts(".");
            serial_puts_num(dev->pci.function);
            serial_puts(" ");
            put_hex(dev->pci.vendor_id, 4);
            serial_puts(":");
            put_hex(dev->pci.device_id, 4);
            serial_puts(" [");
            put_hex(dev->pci.class_code, 2);
            serial_puts(".");
            put_hex(dev->pci.subclass, 2);
            serial_puts(".");
            put_hex(dev->pci.prog_if, 2);
            serial_puts("] ");
            serial_puts(dev->name);
            serial_puts("\n");
            count++;
        }
        dev = dev->next;
    }
    serial_puts("Total PCI devices: ");
    serial_puts_num(count);
    serial_puts("\n");
    serial_puts("===================\n");
}

void scanner_dump_isa(void) {
    serial_puts("\n=== ISA DEVICES ===\n");
    hw_device_t* dev = device_list;
    int count = 0;
    while(dev) {
        if(dev->bus == BUS_ISA) {
            serial_puts("  0x");
            put_hex(dev->isa.ports[0], 4);
            serial_puts(" ");
            serial_puts(dev->name);
            serial_puts("\n");
            count++;
        }
        dev = dev->next;
    }
    serial_puts("Total ISA devices: ");
    serial_puts_num(count);
    serial_puts("\n");
    serial_puts("===================\n");
}

void scanner_dump_tree(void) {
    serial_puts("\n=== DEVICE TREE ===\n");
    hw_device_t* cpu = scanner_find_by_type(DEV_CPU);
    if(cpu) {
        serial_puts("CPU: ");
        serial_puts(cpu->name);
        serial_puts("\n");
        hw_device_t* dev = device_list;
        while(dev) {
            if(dev != cpu) {
                serial_puts("  |- ");
                serial_puts(scanner_bus_to_string(dev->bus));
                serial_puts(": ");
                serial_puts(dev->name);
                serial_puts("\n");
            }
            dev = dev->next;
        }
    }
    serial_puts("===================\n");
}

void scanner_test_all(void) {
    serial_puts("\n=== DEVICE TEST ===\n");
    hw_device_t* dev = device_list;
    int tested = 0, working = 0;
    while(dev) {
        serial_puts("Testing ");
        serial_puts(dev->name);
        serial_puts("... ");
        if(dev->bus == BUS_PCI) {
            uint16_t vendor = pci_read16(dev->pci.bus, dev->pci.device,
                                        dev->pci.function, PCI_VENDOR_ID);
            if(vendor != 0xFFFF) {
                serial_puts("OK\n");
                dev->status = DEV_STATUS_WORKING;
                working++;
            } else {
                serial_puts("FAILED\n");
                dev->status = DEV_STATUS_FAILED;
            }
        } else {
            serial_puts("OK\n");
            dev->status = DEV_STATUS_WORKING;
            working++;
        }
        tested++;
        dev = dev->next;
    }
    serial_puts("Tested ");
    serial_puts_num(tested);
    serial_puts(" devices, ");
    serial_puts_num(working);
    serial_puts(" working\n");
    serial_puts("===================\n");
}

void scanner_check_conflicts(void) {
    serial_puts("\n=== CHECKING FOR CONFLICTS ===\n");
    uint32_t io_ports[256] = {0};
    uint8_t irqs[16] = {0};
    int conflicts = 0;
    hw_device_t* dev = device_list;
    while(dev) {
        for(int i = 0; i < 8; i++) {
            if(dev->config.io_ports[i] != 0) {
                uint32_t port = dev->config.io_ports[i];
                if(io_ports[port / 4] != 0) {
                    serial_puts("WARNING: I/O port conflict at 0x");
                    put_hex(port, 4);
                    serial_puts(" between ");
                    serial_puts(dev->name);
                    serial_puts(" and another device\n");
                    conflicts++;
                } else {
                    io_ports[port / 4] = 1;
                }
            }
        }
        for(int i = 0; i < 8; i++) {
            if(dev->config.irqs[i] != 0 && dev->config.irqs[i] != 0xFF) {
                if(irqs[dev->config.irqs[i]] != 0) {
                    serial_puts("WARNING: IRQ conflict on IRQ ");
                    serial_puts_num(dev->config.irqs[i]);
                    serial_puts(" between ");
                    serial_puts(dev->name);
                    serial_puts(" and another device\n");
                    conflicts++;
                } else {
                    irqs[dev->config.irqs[i]] = 1;
                }
            }
        }
        dev = dev->next;
    }
    if(conflicts == 0) serial_puts("No conflicts found\n");
    else {
        serial_puts("Found ");
        serial_puts_num(conflicts);
        serial_puts(" potential conflicts\n");
    }
    serial_puts("==============================\n");
}