#include "drivers/ahci.h"
#include "drivers/serial.h"
#include "drivers/pci.h"
#include "drivers/timer.h"
#include "kernel/ports.h"
#include "kernel/memory.h"
#include "lib/string.h"
#include "kernel/timer_utils.h"

#ifndef readl
#define readl(addr) (*(volatile uint32_t*)(addr))
#define writel(addr, val) (*(volatile uint32_t*)(addr) = (val))
#endif

#define AHCI_TIMEOUT_NORMAL   30000
#define AHCI_TIMEOUT_FLUSH    60000
#define AHCI_RESET_TIMEOUT    5000
#define AHCI_LINK_TIMEOUT     2000
#define AHCI_ENGINE_TIMEOUT   2000
#define AHCI_FIS_TIMEOUT      2000
#define AHCI_HOST_RESET_TMO   5000

static struct ahci_port ahci_ports[32];
static int ahci_port_count = 0;
static uint8_t ahci_initialized = 0;
static uint32_t ahci_iobase = 0;
static uint32_t ahci_caps = 0;
static uint32_t ahci_cap2 = 0;
static uint32_t ahci_version = 0;
static uint32_t ahci_ports_impl = 0;
static uint32_t ahci_saved_port_map = 0;
static int ahci_combined_mode = 0;

static void ahci_delay(void) {
    io_wait();
    io_wait();
    io_wait();
}

static uint32_t ahci_readl(uint32_t reg) {
    return readl((void*)(uintptr_t)(ahci_iobase + reg));
}

static void ahci_writel(uint32_t reg, uint32_t val) {
    writel((void*)(uintptr_t)(ahci_iobase + reg), val);
    ahci_delay();
}

static uint32_t ahci_port_readl(uint32_t pnr, uint32_t reg) {
    return ahci_readl(0x100 + pnr * 0x80 + reg);
}

static void ahci_port_writel(uint32_t pnr, uint32_t reg, uint32_t val) {
    ahci_writel(0x100 + pnr * 0x80 + reg, val);
}

static int ahci_wait_register(uint32_t pnr, uint32_t reg,
                              uint32_t mask, uint32_t val,
                              uint32_t timeout_ms) {
    uint32_t end = timer_calc_ms(timeout_ms);
    for (;;) {
        uint32_t tmp;
        if (pnr == 0xFFFFFFFF)
            tmp = ahci_readl(reg);
        else
            tmp = ahci_port_readl(pnr, reg);
        if ((tmp & mask) == val)
            return 0;
        if (timer_check_ms(end))
            return -1;
        ahci_delay();
        asm volatile("pause");
    }
}

static int ahci_wait_clear_busy(struct ahci_port* port, uint32_t timeout_ms) {
    uint32_t end = timer_calc_ms(timeout_ms);
    for (;;) {
        uint32_t tf = ahci_port_readl(port->pnr, PORT_TFDATA);
        if (!(tf & ATA_CB_STAT_BSY))
            return 0;
        if (timer_check_ms(end))
            return -1;
        ahci_delay();
        asm volatile("pause");
    }
}

static int ahci_wait_cmd_complete(struct ahci_port* port, uint32_t timeout_ms) {
    uint32_t end = timer_calc_ms(timeout_ms);
    for (;;) {
        uint32_t ci = ahci_port_readl(port->pnr, PORT_CMD_ISSUE);
        if (!(ci & 1))
            return 0;
        if (timer_check_ms(end))
            return -1;
        ahci_delay();
        asm volatile("pause");
    }
}

static void ahci_enable_ahci(void) {
    uint32_t tmp = ahci_readl(HOST_CTL);
    if (tmp & HOST_CTL_AHCI_EN)
        return;
    for (int i = 0; i < 5; i++) {
        tmp |= HOST_CTL_AHCI_EN;
        ahci_writel(HOST_CTL, tmp);
        tmp = ahci_readl(HOST_CTL);
        if (tmp & HOST_CTL_AHCI_EN)
            return;
        mdelay(10);
    }
    serial_puts("[AHCI] WARNING: AHCI_EN did not latch\n");
}

/* Возвращает 0 при успехе, -1 при таймауте. Не фатально. */
static int ahci_stop_engine(uint32_t pnr) {
    uint32_t tmp = ahci_port_readl(pnr, PORT_CMD);
    if ((tmp & (PORT_CMD_START | PORT_CMD_LIST_ON)) == 0)
        return 0;
    if (tmp == 0xFFFFFFFF)
        return -1;
    tmp &= ~PORT_CMD_START;
    ahci_port_writel(pnr, PORT_CMD, tmp);
    if (ahci_wait_register(pnr, PORT_CMD, PORT_CMD_LIST_ON,
                           PORT_CMD_LIST_ON, AHCI_ENGINE_TIMEOUT) != 0)
        return -1;
    return 0;
}

static void ahci_start_engine(uint32_t pnr) {
    uint32_t tmp = ahci_port_readl(pnr, PORT_CMD);
    tmp |= PORT_CMD_START;
    ahci_port_writel(pnr, PORT_CMD, tmp);
    (void)ahci_port_readl(pnr, PORT_CMD);
}

static int ahci_stop_fis_rx(uint32_t pnr) {
    uint32_t tmp = ahci_port_readl(pnr, PORT_CMD);
    tmp &= ~PORT_CMD_FIS_RX;
    ahci_port_writel(pnr, PORT_CMD, tmp);
    if (ahci_wait_register(pnr, PORT_CMD, PORT_CMD_FIS_ON,
                           PORT_CMD_FIS_ON, AHCI_FIS_TIMEOUT) != 0)
        return -1;
    return 0;
}

static void ahci_start_fis_rx(uint32_t pnr) {
    uint32_t tmp = ahci_port_readl(pnr, PORT_CMD);
    tmp |= PORT_CMD_FIS_RX;
    ahci_port_writel(pnr, PORT_CMD, tmp);
    (void)ahci_port_readl(pnr, PORT_CMD);
}

static void ahci_port_clear_pending_irq(uint32_t pnr) {
    uint32_t tmp = ahci_port_readl(pnr, PORT_SCR_ERR);
    ahci_port_writel(pnr, PORT_SCR_ERR, tmp);
    tmp = ahci_port_readl(pnr, PORT_IRQ_STAT);
    if (tmp)
        ahci_port_writel(pnr, PORT_IRQ_STAT, tmp);
    ahci_writel(HOST_IRQ_STAT, 1 << pnr);
}

static void sata_prep_readwrite(struct sata_cmd_fis* fis, uint64_t lba,
                                uint32_t count, int iswrite) {
    uint8_t command;
    memset(fis, 0, sizeof(*fis));
    if (count >= (1 << 8) || lba + count >= (1ULL << 28)) {
        fis->sector_count2 = count >> 8;
        fis->lba_low2 = (lba >> 24) & 0xFF;
        fis->lba_mid2 = (lba >> 32) & 0xFF;
        fis->lba_high2 = (lba >> 40) & 0xFF;
        lba &= 0xFFFFFF;
        command = iswrite ? ATA_CMD_WRITE_DMA_EXT : ATA_CMD_READ_DMA_EXT;
    } else {
        command = iswrite ? ATA_CMD_WRITE_DMA : ATA_CMD_READ_DMA;
    }
    fis->feature = 1;
    fis->command = command;
    fis->sector_count = count;
    fis->lba_low = lba & 0xFF;
    fis->lba_mid = (lba >> 8) & 0xFF;
    fis->lba_high = (lba >> 16) & 0xFF;
    fis->device = ((lba >> 24) & 0x0F) | ATA_CB_DH_LBA;
}

static int ahci_command(struct ahci_port* port, int iswrite, int isatapi,
                        void* buffer, uint32_t bsize, int is_flush) {
    uint32_t val, status, flags, intbits;
    struct ahci_cmd* cmd = port->cmd;
    struct ahci_fis* fis = port->fis;
    struct ahci_list* list = port->list;
    uint32_t pnr = port->pnr;
    uint32_t timeout = is_flush ? AHCI_TIMEOUT_FLUSH : AHCI_TIMEOUT_NORMAL;
    uint32_t phys_addr, cmd_phys;

    cmd->fis.reg = 0x27;
    cmd->fis.pmp_type = 1 << 7;
    if (buffer && bsize > 0) {
        phys_addr = virt_to_phys(buffer);
        if (phys_addr == 0) return -1;
        cmd->prdt[0].base = phys_addr;
        cmd->prdt[0].baseu = 0;
        cmd->prdt[0].flags = bsize - 1;
    }
    flags = (1 << 16) | (iswrite ? (1 << 6) : 0) | (isatapi ? (1 << 5) : 0) | (5 << 0);
    list[0].flags = flags;
    list[0].bytes = 0;
    cmd_phys = virt_to_phys(cmd);
    list[0].base = cmd_phys;
    list[0].baseu = 0;
    asm volatile("sfence" : : : "memory");
    ahci_delay();
    intbits = ahci_port_readl(pnr, PORT_IRQ_STAT);
    if (intbits) ahci_port_writel(pnr, PORT_IRQ_STAT, intbits);
    ahci_port_writel(pnr, PORT_SCR_ACT, 1);
    ahci_port_writel(pnr, PORT_CMD_ISSUE, 1);
    ahci_delay();
    if (ahci_wait_cmd_complete(port, timeout) != 0) return -1;
    uint32_t end_act = timer_calc_ms(1000);
    while (1) {
        if (ahci_port_readl(pnr, PORT_SCR_ACT) == 0) break;
        if (timer_check_ms(end_act)) break;
        ahci_delay();
    }
    if (!is_flush) {
        if (ahci_wait_clear_busy(port, timeout) != 0) return -1;
    }
    ahci_delay();
    status = fis->rfis[2];
    if (status & ATA_CB_STAT_ERR) {
        val = ahci_port_readl(pnr, PORT_CMD);
        ahci_port_writel(pnr, PORT_CMD, val & ~PORT_CMD_START);
        uint32_t end = timer_calc_ms(AHCI_RESET_TIMEOUT);
        while (1) {
            val = ahci_port_readl(pnr, PORT_CMD);
            if ((val & PORT_CMD_LIST_ON) == 0) break;
            if (timer_check_ms(end)) break;
            ahci_delay();
        }
        val = ahci_port_readl(pnr, PORT_SCR_ERR);
        ahci_port_writel(pnr, PORT_SCR_ERR, val);
        val = ahci_port_readl(pnr, PORT_IRQ_STAT);
        ahci_port_writel(pnr, PORT_IRQ_STAT, val);
        val = ahci_port_readl(pnr, PORT_CMD);
        ahci_port_writel(pnr, PORT_CMD, val | PORT_CMD_START);
        return -1;
    }
    asm volatile("sfence" : : : "memory");
    return 0;
}

static int ahci_flush_command(struct ahci_port* port) {
    struct sata_cmd_fis fis;
    memset(&fis, 0, sizeof(fis));
    fis.command = ATA_CMD_FLUSH_CACHE_EXT;
    memcpy(&port->cmd->fis, &fis, sizeof(fis));
    port->list[0].flags = (1 << 16) | (5 << 0);
    port->list[0].base = virt_to_phys(port->cmd);
    return ahci_command(port, 0, 0, NULL, 0, 1);
}

static void ata_fix_string(uint8_t* str, int len) {
    for (int i = 0; i < len; i += 2) {
        uint8_t tmp = str[i]; str[i] = str[i + 1]; str[i + 1] = tmp;
    }
    for (int i = len - 1; i >= 0 && str[i] == ' '; i--) str[i] = '\0';
}

static void ahci_free_port_resources(struct ahci_port* port) {
    if (!port) return;
    if (port->cmd) { kfree(port->cmd); port->cmd = NULL; }
    if (port->list) { kfree(port->list); port->list = NULL; }
    if (port->fis) { kfree(port->fis); port->fis = NULL; }
}

/* Проверка ICH6 combined mode (квирк из Linux) */
static int ahci_check_ich6_combined(uint8_t bus, uint8_t dev, uint8_t func) {
    uint16_t vendor = pci_read16(bus, dev, func, 0);
    uint16_t device = pci_read16(bus, dev, func, 2);
    if (vendor != 0x8086) return 0;
    if (device != 0x2652 && device != 0x2653) return 0;

    uint8_t map = pci_read8(bus, dev, func, 0x90);
    if (map & 0x3) {
        serial_puts("[AHCI] ICH6 in COMBINED MODE (MAP=0x");
        serial_puts_num_hex(map);
        serial_puts("), AHCI cannot work. Skipping.\n");
        return 1;
    }
    return 0;
}

static int ahci_save_initial_config(void) {
    ahci_enable_ahci();
    ahci_caps = ahci_readl(HOST_CAP);
    ahci_version = ahci_readl(HOST_VERSION);
    if ((ahci_version >> 16) > 1 ||
        ((ahci_version >> 16) == 1 && (ahci_version & 0xFFFF) >= 0x200))
        ahci_cap2 = ahci_readl(0x24);
    else
        ahci_cap2 = 0;

    uint32_t port_map = ahci_readl(HOST_PORTS_IMPL);
    uint32_t max_ports = (ahci_caps & 0x1F) + 1;

    if (port_map) {
        uint32_t map_ports = 0;
        for (int i = 0; i < 32; i++)
            if (port_map & (1U << i)) map_ports++;
        if (map_ports > max_ports) {
            serial_puts("[AHCI] PI too large, ignoring\n");
            port_map = 0;
        }
    }
    if (!port_map && ahci_version < 0x10300) {
        port_map = (max_ports >= 32) ? 0xFFFFFFFF : ((1U << max_ports) - 1);
        serial_puts("[AHCI] Forcing PI from CAP.NP\n");
    }
    ahci_saved_port_map = port_map;
    ahci_ports_impl = port_map;

    serial_puts("[AHCI] CAP=0x"); serial_puts_num_hex(ahci_caps);
    serial_puts(" CAP2=0x"); serial_puts_num_hex(ahci_cap2);
    serial_puts(" VER=0x"); serial_puts_num_hex(ahci_version);
    serial_puts(" PI=0x"); serial_puts_num_hex(ahci_ports_impl);
    serial_puts(" max_ports="); serial_puts_num(max_ports);
    serial_puts("\n");

    if (ahci_caps == 0xFFFFFFFF || ahci_version == 0xFFFFFFFF) {
        serial_puts("[AHCI] ERROR: controller reads 0xFFFFFFFF\n");
        return -1;
    }
    return 0;
}

/* Возвращает 0 всегда — сброс опционален */
static int ahci_reset_controller(void) {
    if (ahci_combined_mode) {
        serial_puts("[AHCI] Combined mode, skipping global reset\n");
        return 0;
    }

    ahci_enable_ahci();
    uint32_t tmp = ahci_readl(HOST_CTL);
    if (tmp & HOST_CTL_RESET) {
        serial_puts("[AHCI] HOST_RESET already set, waiting\n");
    } else {
        ahci_writel(HOST_CTL, tmp | HOST_CTL_RESET);
        (void)ahci_readl(HOST_CTL);
    }
    if (ahci_wait_register(0xFFFFFFFF, HOST_CTL, HOST_CTL_RESET,
                           HOST_CTL_RESET, AHCI_HOST_RESET_TMO) != 0) {
        serial_puts("[AHCI] Reset timeout, continuing WITHOUT reset\n");
    } else {
        serial_puts("[AHCI] Reset OK\n");
    }
    ahci_enable_ahci();
    ahci_writel(HOST_PORTS_IMPL, ahci_saved_port_map);
    (void)ahci_readl(HOST_PORTS_IMPL);
    return 0;
}

static int ahci_port_setup(uint32_t pnr) {
    uint32_t cmd, stat, tf;
    uint16_t buffer[256];
    struct ahci_port* port = &ahci_ports[ahci_port_count];
    int rc;
    uint32_t phys_addr;

    port->pnr = pnr;
    port->present = 0;
    port->ctrl = NULL;
    port->cmd = NULL;
    port->list = NULL;
    port->fis = NULL;

    /* ФОЛБЭК 1: пытаемся остановить engine, но не падаем */
    if (ahci_stop_engine(pnr) != 0) {
        serial_puts("[AHCI] Port "); serial_puts_num(pnr);
        serial_puts(": engine stop failed, continuing anyway\n");
    }

    /* ФОЛБЭК 2: пытаемся остановить FIS RX, но не падаем */
    if (ahci_stop_fis_rx(pnr) != 0) {
        serial_puts("[AHCI] Port "); serial_puts_num(pnr);
        serial_puts(": FIS RX stop failed, continuing anyway\n");
    }

    /* ФОЛБЭК 3: если и это не помогло — ведём себя как старый драйвер */
    ahci_port_clear_pending_irq(pnr);

    cmd = ahci_port_readl(pnr, PORT_CMD);
    cmd |= PORT_CMD_SPIN_UP;
    ahci_port_writel(pnr, PORT_CMD, cmd);

    uint32_t end = timer_calc_ms(AHCI_LINK_TIMEOUT);
    for (;;) {
        stat = ahci_port_readl(pnr, PORT_SCR_STAT);
        if (stat == 0xFFFFFFFF) {
            serial_puts("[AHCI] Port "); serial_puts_num(pnr);
            serial_puts(": SCR_STAT=0xFFFFFFFF\n");
            return -1;
        }
        if ((stat & 0x07) == 0x03) break;
        if (timer_check_ms(end)) {
            serial_puts("[AHCI] Port "); serial_puts_num(pnr);
            serial_puts(": link timeout, SStatus=0x");
            serial_puts_num_hex(stat); serial_puts("\n");
            return -1;
        }
        ahci_delay();
        asm volatile("pause");
    }

    uint32_t err = ahci_port_readl(pnr, PORT_SCR_ERR);
    if (err) ahci_port_writel(pnr, PORT_SCR_ERR, err);

    end = timer_calc_ms(AHCI_TIMEOUT_NORMAL);
    for (;;) {
        tf = ahci_port_readl(pnr, PORT_TFDATA);
        if (!(tf & (ATA_CB_STAT_BSY | ATA_CB_STAT_DRQ))) break;
        if (timer_check_ms(end)) return -1;
        ahci_delay();
        asm volatile("pause");
    }

    struct ahci_cmd* ahci_cmd = (struct ahci_cmd*)kmalloc_aligned(256, 256);
    struct ahci_list* ahci_list = (struct ahci_list*)kmalloc_aligned(1024, 1024);
    struct ahci_fis* ahci_fis = (struct ahci_fis*)kmalloc_aligned(256, 256);
    if (!ahci_cmd || !ahci_list || !ahci_fis) {
        if (ahci_cmd) kfree(ahci_cmd);
        if (ahci_list) kfree(ahci_list);
        if (ahci_fis) kfree(ahci_fis);
        return -1;
    }
    memset(ahci_cmd, 0, 256);
    memset(ahci_list, 0, 1024);
    memset(ahci_fis, 0, 256);
    port->cmd = ahci_cmd;
    port->list = ahci_list;
    port->fis = ahci_fis;

    phys_addr = virt_to_phys(ahci_list);
    ahci_port_writel(pnr, PORT_LST_ADDR, phys_addr);
    ahci_port_writel(pnr, PORT_LST_ADDR_HI, 0);
    phys_addr = virt_to_phys(ahci_fis);
    ahci_port_writel(pnr, PORT_FIS_ADDR, phys_addr);
    ahci_port_writel(pnr, PORT_FIS_ADDR_HI, 0);

    ahci_start_fis_rx(pnr);
    ahci_start_engine(pnr);

    struct sata_cmd_fis fis;
    memset(&fis, 0, sizeof(fis));
    fis.command = ATA_CMD_IDENTIFY_DEVICE;
    fis.device = ATA_CB_DH_LBA;
    memcpy(&ahci_cmd->fis, &fis, sizeof(fis));

    ahci_cmd->prdt[0].base = virt_to_phys(buffer);
    ahci_cmd->prdt[0].flags = sizeof(buffer) - 1;
    ahci_list[0].flags = (1 << 16) | (5 << 0);
    ahci_list[0].base = virt_to_phys(ahci_cmd);

    rc = ahci_command(port, 0, 0, buffer, sizeof(buffer), 0);
    if (rc != 0) {
        memset(&fis, 0, sizeof(fis));
        fis.command = ATA_CMD_IDENTIFY_PACKET_DEVICE;
        memcpy(&ahci_cmd->fis, &fis, sizeof(fis));
        rc = ahci_command(port, 0, 1, buffer, sizeof(buffer), 0);
        if (rc != 0) {
            ahci_free_port_resources(port);
            return -1;
        }
        port->atapi = 1;
    } else {
        port->atapi = 0;
    }

    port->present = 1;
    port->sector_size = port->atapi ? CDROM_SECTOR_SIZE : DISK_SECTOR_SIZE;

    memcpy(port->model, (uint8_t*)&buffer[27], 40);
    port->model[40] = '\0';
    ata_fix_string((uint8_t*)port->model, 40);
    memcpy(port->serial, (uint8_t*)&buffer[10], 20);
    port->serial[20] = '\0';
    ata_fix_string((uint8_t*)port->serial, 20);
    memcpy(port->firmware, (uint8_t*)&buffer[23], 8);
    port->firmware[8] = '\0';
    ata_fix_string((uint8_t*)port->firmware, 8);

    if (!port->atapi) {
        if (buffer[83] & (1 << 10)) {
            port->lba48_supported = 1;
            port->sectors = *(uint64_t*)&buffer[100];
        } else {
            port->lba48_supported = 0;
            port->sectors = *(uint32_t*)&buffer[60];
        }
    } else {
        port->sectors = 0;
    }
    return 0;
}

static void ahci_cleanup_ports(void) {
    for (int i = 0; i < ahci_port_count; i++) {
        ahci_free_port_resources(&ahci_ports[i]);
        memset(&ahci_ports[i], 0, sizeof(struct ahci_port));
    }
    ahci_port_count = 0;
}

static void ahci_scan_pci(void) {
    for (int bus = 0; bus < 256; bus++) {
        for (int dev = 0; dev < 32; dev++) {
            for (int func = 0; func < 8; func++) {
                uint16_t vendor = pci_read16(bus, dev, func, 0);
                if (vendor == 0xFFFF) continue;
                uint8_t class = pci_read8(bus, dev, func, 0x0B);
                uint8_t subclass = pci_read8(bus, dev, func, 0x0A);
                uint8_t prog_if = pci_read8(bus, dev, func, 0x09);
                if (class == 0x01 && subclass == 0x06 && prog_if == 0x01) {
                    pci_enable_bus_master(bus, dev, func);
                    pci_enable_memory_space(bus, dev, func);

                    if (ahci_check_ich6_combined(bus, dev, func)) {
                        ahci_combined_mode = 1;
                        return;
                    }

                    uint32_t bar5 = pci_read32(bus, dev, func, 0x24);
                    ahci_iobase = bar5 & 0xFFFFFFF0;
                    serial_puts("[AHCI] Found at "); serial_puts_num(bus);
                    serial_puts(":"); serial_puts_num(dev);
                    serial_puts("."); serial_puts_num(func);
                    serial_puts(" ABAR=0x"); serial_puts_num_hex(ahci_iobase);
                    serial_puts("\n");
                    if (ahci_iobase == 0 || ahci_iobase == 0xFFFFFFF0) {
                        serial_puts("[AHCI] invalid ABAR\n"); return;
                    }
                    if (ahci_save_initial_config() != 0) return;
                    ahci_reset_controller();

                    uint32_t max_ports = (ahci_caps & 0x1F) + 1;
                    if (max_ports > 32) max_ports = 32;
                    for (uint32_t pnr = 0; pnr < max_ports && ahci_port_count < 32; pnr++) {
                        if (!(ahci_ports_impl & (1U << pnr))) continue;
                        uint32_t ssts = ahci_port_readl(pnr, PORT_SCR_STAT);
                        if (ssts == 0xFFFFFFFF) continue;
                        if ((ssts & 0x0F) != 0x03) continue;
                        if (ahci_port_setup(pnr) == 0) ahci_port_count++;
                    }
                    return;
                }
            }
        }
    }
}

static int ahci_check_pci_present(void) {
    for (int bus = 0; bus < 256; bus++) {
        for (int dev = 0; dev < 32; dev++) {
            for (int func = 0; func < 8; func++) {
                if (pci_read16(bus, dev, func, 0) == 0xFFFF) continue;
                if (pci_read8(bus, dev, func, 0x0B) == 0x01 &&
                    pci_read8(bus, dev, func, 0x0A) == 0x06 &&
                    pci_read8(bus, dev, func, 0x09) == 0x01)
                    return 1;
            }
        }
    }
    return 0;
}

void ahci_init(void) {
    if (ahci_initialized) return;
    if (!ahci_check_pci_present()) { ahci_initialized = 1; return; }
    ahci_port_count = 0;
    memset(ahci_ports, 0, sizeof(ahci_ports));
    ahci_scan_pci();
    ahci_initialized = 1;
    if (ahci_port_count == 0) ahci_cleanup_ports();
}

int ahci_read_sectors(int port, uint64_t lba, uint32_t count, void* buffer) {
    if (port < 0 || port >= ahci_port_count) return -1;
    struct ahci_port* p = &ahci_ports[port];
    if (!p->present || p->atapi || count == 0) return (count == 0) ? 0 : -1;
    struct sata_cmd_fis fis;
    sata_prep_readwrite(&fis, lba, count, 0);
    memcpy(&p->cmd->fis, &fis, sizeof(fis));
    return ahci_command(p, 0, 0, buffer, count * p->sector_size, 0);
}

int ahci_write_sectors(int port, uint64_t lba, uint32_t count, void* buffer) {
    if (port < 0 || port >= ahci_port_count) return -1;
    struct ahci_port* p = &ahci_ports[port];
    if (!p->present || p->atapi || count == 0) return (count == 0) ? 0 : -1;
    struct sata_cmd_fis fis;
    sata_prep_readwrite(&fis, lba, count, 1);
    memcpy(&p->cmd->fis, &fis, sizeof(fis));
    return ahci_command(p, 1, 0, buffer, count * p->sector_size, 0);
}

int ahci_flush_cache(int port) {
    if (port < 0 || port >= ahci_port_count) return -1;
    struct ahci_port* p = &ahci_ports[port];
    if (!p->present || p->atapi) return -1;
    return ahci_flush_command(p);
}

int ahci_get_port_count(void) { return ahci_port_count; }

void ahci_dump_info(void) {
    serial_puts("\n=== AHCI DEVICES ===\n");
    for (int i = 0; i < ahci_port_count; i++) {
        struct ahci_port* p = &ahci_ports[i];
        serial_puts("Port "); serial_puts_num(i);
        serial_puts(": "); serial_puts(p->model);
        serial_puts("\n  Type: "); serial_puts(p->atapi ? "ATAPI" : "ATA");
        if (!p->atapi) {
            serial_puts("\n  Size: "); serial_puts_num_ulong(p->sectors);
            serial_puts(" sectors\n");
        }
        serial_puts("\n");
    }
    serial_puts("==================\n");
}

struct ahci_port* ahci_get_port(int index) {
    if (index >= ahci_port_count) return NULL;
    return &ahci_ports[index];
}