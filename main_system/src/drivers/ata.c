#include "drivers/ata.h"
#include "drivers/serial.h"
#include "drivers/pci.h"
#include "kernel/ports.h"
#include "kernel/memory.h"
#include "drivers/timer.h"
#include "lib/string.h"
#include "kernel/timer_utils.h"

#define IDE_TIMEOUT          5000
#define IDE_PROBE_TIMEOUT    3000
#define CDROM_CDB_SIZE       12
#define MAX_MULTI_SECTORS    128

#define DELAY400NS \
    do { \
        inb(chan->iobase2 + ATA_CB_ASTAT); \
        inb(chan->iobase2 + ATA_CB_ASTAT); \
        inb(chan->iobase2 + ATA_CB_ASTAT); \
        inb(chan->iobase2 + ATA_CB_ASTAT); \
    } while (0)

static ata_device_t ata_devices[4];
static int ata_device_count = 0;
static uint8_t ata_initialized = 0;

static struct ata_channel* ata_channels[4];
static int ata_channel_count = 0;

static int await_ide(uint8_t mask, uint8_t flags, uint16_t base, uint16_t timeout_ms) {
    uint32_t end = timer_calc_ms(timeout_ms);
    for (;;) {
        uint8_t status = inb(base + ATA_CB_STAT);
        if (status == 0xFF) return -1;
        if ((status & mask) == flags) return status;
        if (timer_check_ms(end)) return -1;
        asm volatile("pause");
    }
}

static int await_not_bsy(uint16_t base) {
    return await_ide(ATA_CB_STAT_BSY, 0, base, IDE_TIMEOUT);
}

static int await_rdy(uint16_t base) {
    return await_ide(ATA_CB_STAT_RDY, ATA_CB_STAT_RDY, base, IDE_TIMEOUT);
}

static int pause_await_not_bsy(struct ata_channel* chan) {
    inb(chan->iobase2 + ATA_CB_ASTAT);
    return await_not_bsy(chan->iobase1);
}

static int ndelay_await_not_bsy(struct ata_channel* chan) {
    DELAY400NS;
    return await_not_bsy(chan->iobase1);
}

static void ata_reset_port(uint16_t iobase2) {
    outb(iobase2 + ATA_CB_DC, ATA_CB_DC_HD15 | ATA_CB_DC_NIEN | ATA_CB_DC_SRST);
    udelay(10);
    outb(iobase2 + ATA_CB_DC, ATA_CB_DC_HD15 | ATA_CB_DC_NIEN);
    mdelay(10);
}

static int ata_reset(ata_device_t* adrive) {
    struct ata_channel* chan = (struct ata_channel*)adrive->chan;
    uint8_t slave = adrive->slave;
    uint16_t iobase1 = chan->iobase1;
    uint16_t iobase2 = chan->iobase2;

    ata_reset_port(iobase2);

    int status = ndelay_await_not_bsy(chan);
    if (status < 0) return status;

    if (slave) {
        uint32_t end = timer_calc_ms(IDE_TIMEOUT);
        for (;;) {
            outb(iobase1 + ATA_CB_DH, ATA_CB_DH_DEV1);
            status = ndelay_await_not_bsy(chan);
            if (status < 0) return status;
            if (inb(iobase1 + ATA_CB_DH) == ATA_CB_DH_DEV1) break;
            if (timer_check_ms(end)) return -1;
        }
    } else {
        outb(iobase1 + ATA_CB_DH, ATA_CB_DH_DEV0);
        status = ndelay_await_not_bsy(chan);
        if (status < 0) return status;
    }

    for (int i = 0; i < 4; i++) inb(iobase2 + ATA_CB_ASTAT);

    return 0;
}

struct ata_pio_cmd {
    uint8_t feature;
    uint8_t sector_count;
    uint8_t lba_low;
    uint8_t lba_mid;
    uint8_t lba_high;
    uint8_t device;
    uint8_t command;
    uint8_t feature2;
    uint8_t sector_count2;
    uint8_t lba_low2;
    uint8_t lba_mid2;
    uint8_t lba_high2;
};

static int is_lba48_command(uint8_t cmd) {
    switch (cmd) {
        case ATA_CMD_READ_SECTORS_EXT:
        case ATA_CMD_WRITE_SECTORS_EXT:
        case ATA_CMD_READ_DMA_EXT:
        case ATA_CMD_WRITE_DMA_EXT:
        case ATA_CMD_FLUSH_CACHE_EXT:
            return 1;
        default:
            return 0;
    }
}

static int send_cmd(ata_device_t* adrive, struct ata_pio_cmd* cmd) {
    struct ata_channel* chan = (struct ata_channel*)adrive->chan;
    uint8_t slave = adrive->slave;
    uint16_t iobase1 = chan->iobase1;

    int status = await_not_bsy(iobase1);
    if (status < 0) return status;

    uint8_t newdh = ((cmd->device & ~ATA_CB_DH_DEV1) |
                     (slave ? ATA_CB_DH_DEV1 : ATA_CB_DH_DEV0));
    outb(iobase1 + ATA_CB_DH, newdh);
    DELAY400NS;

    status = await_not_bsy(iobase1);
    if (status < 0) return status;

    status = await_rdy(iobase1);
    if (status < 0) return status;

    if (is_lba48_command(cmd->command)) {
        outb(iobase1 + ATA_CB_FR, cmd->feature2);
        outb(iobase1 + ATA_CB_SC, cmd->sector_count2);
        outb(iobase1 + ATA_CB_SN, cmd->lba_low2);
        outb(iobase1 + ATA_CB_CL, cmd->lba_mid2);
        outb(iobase1 + ATA_CB_CH, cmd->lba_high2);
    }
    outb(iobase1 + ATA_CB_FR, cmd->feature);
    outb(iobase1 + ATA_CB_SC, cmd->sector_count);
    outb(iobase1 + ATA_CB_SN, cmd->lba_low);
    outb(iobase1 + ATA_CB_CL, cmd->lba_mid);
    outb(iobase1 + ATA_CB_CH, cmd->lba_high);
    outb(iobase1 + ATA_CB_CMD, cmd->command);

    return 0;
}

static int ata_wait_data(uint16_t iobase1) {
    int status = await_not_bsy(iobase1);
    if (status < 0) return status;

    if (status & ATA_CB_STAT_ERR) return -4;
    if (!(status & ATA_CB_STAT_DRQ)) return -5;
    return 0;
}

static int ata_pio_transfer(ata_device_t* adrive, int iswrite,
                             uint32_t sector_count, void* buffer) {
    struct ata_channel* chan = (struct ata_channel*)adrive->chan;
    uint16_t iobase1 = chan->iobase1;
    uint8_t* buf = (uint8_t*)buffer;
    uint32_t remaining = sector_count;

    while (remaining > 0) {
        int status = await_not_bsy(iobase1);
        if (status < 0) return status;

        if (status & ATA_CB_STAT_ERR) return -4;
        if (!(status & ATA_CB_STAT_DRQ)) return -5;

        if (iswrite) {
            for (uint32_t i = 0; i < 256; i++) {
                outw(iobase1 + ATA_CB_DATA, ((uint16_t*)buf)[i]);
            }
        } else {
            for (uint32_t i = 0; i < 256; i++) {
                ((uint16_t*)buf)[i] = inw(iobase1 + ATA_CB_DATA);
            }
        }

        buf += 512;
        remaining--;
    }

    int status = await_not_bsy(iobase1);
    if (status < 0) return status;

    return 0;
}

static int ata_set_multi_mode(ata_device_t* adrive, uint8_t sectors) {
    struct ata_channel* chan = (struct ata_channel*)adrive->chan;
    uint16_t iobase1 = chan->iobase1;
    uint16_t iobase2 = chan->iobase2;

    if (sectors == 0) sectors = 1;
    if (sectors > 128) sectors = 128;

    int status = await_not_bsy(iobase1);
    if (status < 0) return status;

    struct ata_pio_cmd cmd;
    memset(&cmd, 0, sizeof(cmd));
    cmd.sector_count = sectors;
    cmd.command = ATA_CMD_SET_MULTIPLE_MODE;
    cmd.device = ATA_CB_DH_LBA;

    outb(iobase2 + ATA_CB_DC, ATA_CB_DC_HD15 | ATA_CB_DC_NIEN);
    int ret = send_cmd(adrive, &cmd);
    if (ret == 0) {
        status = await_not_bsy(iobase1);
        if (status < 0 || (status & ATA_CB_STAT_ERR)) ret = -1;
    }
    outb(iobase2 + ATA_CB_DC, ATA_CB_DC_HD15);
    return ret;
}

static int ata_readwrite_multi(ata_device_t* adrive, uint64_t lba,
                                uint32_t count, void* buffer, int iswrite) {
    if (count == 0) return 0;

    struct ata_channel* chan = (struct ata_channel*)adrive->chan;
    uint16_t iobase1 = chan->iobase1;
    uint16_t iobase2 = chan->iobase2;

    uint32_t use_lba48 = (count > 256 || lba + count > (1ULL << 28));
    uint32_t sectors_per_cmd = adrive->multi_sectors;
    if (sectors_per_cmd == 0) sectors_per_cmd = 1;

    if (count < sectors_per_cmd) sectors_per_cmd = count;

    int use_multi_now = adrive->use_multi && sectors_per_cmd > 1;

    uint8_t read_multi_cmd  = use_lba48 ? ATA_CMD_READ_MULTIPLE_EXT  : ATA_CMD_READ_MULTIPLE;
    uint8_t write_multi_cmd = use_lba48 ? ATA_CMD_WRITE_MULTIPLE_EXT : ATA_CMD_WRITE_MULTIPLE;
    uint8_t read_cmd        = use_lba48 ? ATA_CMD_READ_SECTORS_EXT   : ATA_CMD_READ_SECTORS;
    uint8_t write_cmd       = use_lba48 ? ATA_CMD_WRITE_SECTORS_EXT  : ATA_CMD_WRITE_SECTORS;

    struct ata_pio_cmd cmd;
    memset(&cmd, 0, sizeof(cmd));

    if (use_multi_now) {
        cmd.command = iswrite ? write_multi_cmd : read_multi_cmd;
        cmd.sector_count = sectors_per_cmd & 0xFF;
    } else {
        cmd.command = iswrite ? write_cmd : read_cmd;
        cmd.sector_count = 1;
        sectors_per_cmd = 1;
    }

    if (use_lba48) {
        cmd.sector_count2 = (sectors_per_cmd >> 8) & 0xFF;
        cmd.lba_low2  = (lba >> 24) & 0xFF;
        cmd.lba_mid2  = (lba >> 32) & 0xFF;
        cmd.lba_high2 = (lba >> 40) & 0xFF;
    }
    cmd.lba_low  = lba & 0xFF;
    cmd.lba_mid  = (lba >> 8) & 0xFF;
    cmd.lba_high = (lba >> 16) & 0xFF;
    cmd.device = ((lba >> 24) & 0x0F) | ATA_CB_DH_LBA;

    outb(iobase2 + ATA_CB_DC, ATA_CB_DC_HD15 | ATA_CB_DC_NIEN);

    int ret = send_cmd(adrive, &cmd);
    if (ret == 0) {
        ret = ata_wait_data(iobase1);
        if (ret == 0) {
            ret = ata_pio_transfer(adrive, iswrite, sectors_per_cmd, buffer);
        }
    }

    outb(iobase2 + ATA_CB_DC, ATA_CB_DC_HD15);

    if (ret != 0 && use_multi_now) {
        serial_puts("[ATA] MULTI failed for LBA ");
        serial_puts_num_ulong(lba);
        serial_puts(", falling back to single-sector\n");
        adrive->use_multi = 0;

        return ata_readwrite_multi(adrive, lba, count, buffer, iswrite);
    }

    if (ret == 0 && !use_multi_now && adrive->multi_sectors > 1 && adrive->use_multi) {
    }

    return ret;
}

static int ata_readwrite(ata_device_t* adrive, uint64_t lba,
                         uint32_t count, void* buffer, int iswrite) {
    if (count == 0) return 0;

    static int multi_initialized = 0;
    if (!multi_initialized && adrive->use_multi && !adrive->atapi) {
        multi_initialized = 1;
        if (ata_set_multi_mode(adrive, adrive->multi_sectors) != 0) {
            serial_puts("[ATA] SET MULTIPLE MODE failed, using single-sector\n");
            adrive->use_multi = 0;
        }
    }

    uint32_t remaining = count;
    uint64_t offset = 0;
    uint8_t* buf = (uint8_t*)buffer;

    while (remaining > 0) {
        uint32_t chunk;
        if (adrive->use_multi) {
            chunk = adrive->multi_sectors;
            if (chunk == 0) chunk = 1;
            if (chunk > MAX_MULTI_SECTORS) chunk = MAX_MULTI_SECTORS;
        } else {
            chunk = 1;
        }
        if (chunk > remaining) chunk = remaining;

        int ret = ata_readwrite_multi(adrive, lba + offset, chunk,
                                      buf + offset * 512, iswrite);
        if (ret != 0) return ret;

        remaining -= chunk;
        offset += chunk;
    }

    return 0;
}

int ata_flush_cache(ata_device_t* dev) {
    if (!dev || !dev->present) return -1;

    struct ata_channel* chan = (struct ata_channel*)dev->chan;
    uint16_t iobase1 = chan->iobase1;

    int status = await_not_bsy(iobase1);
    if (status < 0) return status;

    struct ata_pio_cmd cmd;
    memset(&cmd, 0, sizeof(cmd));
    cmd.command = ATA_CMD_FLUSH_CACHE_EXT;

    outb(chan->iobase2 + ATA_CB_DC, ATA_CB_DC_HD15 | ATA_CB_DC_NIEN);

    int ret = send_cmd(dev, &cmd);
    if (ret < 0) {
        outb(chan->iobase2 + ATA_CB_DC, ATA_CB_DC_HD15);
        return ret;
    }

    status = await_not_bsy(iobase1);
    outb(chan->iobase2 + ATA_CB_DC, ATA_CB_DC_HD15);

    return status < 0 ? status : 0;
}

int atapi_cmd_data(ata_device_t* adrive, void* cdbcmd, uint16_t blocksize,
                   uint32_t count, void* buffer) {
    struct ata_channel* chan = (struct ata_channel*)adrive->chan;
    uint16_t iobase1 = chan->iobase1;
    uint16_t iobase2 = chan->iobase2;

    struct ata_pio_cmd cmd;
    memset(&cmd, 0, sizeof(cmd));
    cmd.lba_mid  = blocksize & 0xFF;
    cmd.lba_high = (blocksize >> 8) & 0xFF;
    cmd.command  = ATA_CMD_PACKET;

    outb(iobase2 + ATA_CB_DC, ATA_CB_DC_HD15 | ATA_CB_DC_NIEN);

    int ret = send_cmd(adrive, &cmd);
    if (ret == 0) {
        ret = ata_wait_data(iobase1);
        if (ret == 0) {
            uint16_t* cdb = (uint16_t*)cdbcmd;
            for (int i = 0; i < CDROM_CDB_SIZE / 2; i++) {
                outw(iobase1 + ATA_CB_DATA, cdb[i]);
            }

            int status = pause_await_not_bsy(chan);
            if (status >= 0 && blocksize && (status & ATA_CB_STAT_DRQ)) {
                ret = ata_pio_transfer(adrive, 0, count, buffer);
            } else if (status >= 0 && !(status & ATA_CB_STAT_ERR)) {
                ret = 0;
            } else {
                ret = -1;
            }
        }
    }

    outb(iobase2 + ATA_CB_DC, ATA_CB_DC_HD15);
    return ret;
}

static int send_ata_identity(ata_device_t* adrive, uint16_t* buffer, int command) {
    memset(buffer, 0, 512);

    struct ata_channel* chan = (struct ata_channel*)adrive->chan;
    uint16_t iobase1 = chan->iobase1;
    uint16_t iobase2 = chan->iobase2;

    int status = await_not_bsy(iobase1);
    if (status < 0) {
        serial_puts("[ATA]     pre-cmd BSY timeout\n");
        return status;
    }

    mdelay(50);

    struct ata_pio_cmd cmd;
    memset(&cmd, 0, sizeof(cmd));
    cmd.command = command;
    cmd.device = ATA_CB_DH_LBA;

    outb(iobase2 + ATA_CB_DC, ATA_CB_DC_HD15 | ATA_CB_DC_NIEN);

    int ret = send_cmd(adrive, &cmd);
    if (ret != 0) {
        serial_puts("[ATA]     send_cmd failed\n");
        outb(iobase2 + ATA_CB_DC, ATA_CB_DC_HD15);
        return ret;
    }

    mdelay(100);

    uint32_t end = timer_calc_ms(IDE_TIMEOUT);
    for (;;) {
        status = inb(iobase1 + ATA_CB_STAT);
        if (!(status & ATA_CB_STAT_BSY)) {
            if (status & ATA_CB_STAT_ERR) {
                serial_puts("[ATA]     ERR during IDENTIFY, status=0x");
                serial_puts_num_hex(status);
                serial_puts("\n");
                ret = -2;
                break;
            }
            if (status & ATA_CB_STAT_DRQ) break;
        }
        if (timer_check_ms(end)) {
            serial_puts("[ATA]     timeout waiting DRQ, status=0x");
            serial_puts_num_hex(status);
            serial_puts("\n");
            ret = -1;
            break;
        }
        asm volatile("pause");
    }

    if (ret == 0) {
        for (int i = 0; i < 256; i++) {
            buffer[i] = inw(iobase1 + ATA_CB_DATA);
        }
    }

    outb(iobase2 + ATA_CB_DC, ATA_CB_DC_HD15);
    return ret;
}

static void ata_fix_string(uint8_t* str, int len) {
    for (int i = 0; i < len; i += 2) {
        uint8_t tmp = str[i];
        str[i] = str[i + 1];
        str[i + 1] = tmp;
    }
    for (int i = len - 1; i >= 0 && str[i] == ' '; i--) str[i] = '\0';
}

static void init_atadrive(ata_device_t* adrive, struct ata_channel* chan,
                          uint8_t slave, uint16_t* buffer, int is_atapi) {
    adrive->chan = chan;
    adrive->slave = slave;
    adrive->present = 1;
    adrive->atapi = is_atapi;
    adrive->type = is_atapi ? ATA_DEV_ATAPI : ATA_DEV_ATA;
    adrive->sector_size = 512;

    memcpy(adrive->model, (uint8_t*)&buffer[27], 40);
    adrive->model[40] = '\0';
    ata_fix_string((uint8_t*)adrive->model, 40);

    memcpy(adrive->serial, (uint8_t*)&buffer[10], 20);
    adrive->serial[20] = '\0';
    ata_fix_string((uint8_t*)adrive->serial, 20);

    memcpy(adrive->firmware, (uint8_t*)&buffer[23], 8);
    adrive->firmware[8] = '\0';
    ata_fix_string((uint8_t*)adrive->firmware, 8);

    if (buffer[83] & (1 << 10)) {
        adrive->lba48_supported = 1;
        adrive->sectors = *(uint64_t*)&buffer[100];
    } else {
        adrive->lba48_supported = 0;
        adrive->sectors = *(uint32_t*)&buffer[60];
    }

    adrive->dma_supported = (buffer[63] & 0xFF00) ? 1 : 0;

    adrive->use_multi = 0;
    adrive->multi_sectors = 1;

    if (!is_atapi) {
        if (buffer[47] & (1 << 8)) {
            adrive->use_multi = 1;
            uint8_t max_multi = buffer[47] & 0xFF;
            if (max_multi == 0) max_multi = 1;
            if (max_multi > 128) max_multi = 128;
            adrive->multi_sectors = max_multi;
        }
    }
}

static int probe_device(struct ata_channel* chan, uint8_t slave,
                        uint16_t* buffer, int* is_atapi) {
    uint16_t iobase1 = chan->iobase1;

    serial_puts("[ATA] Probe ch=");
    serial_puts_num(chan->chanid);
    serial_puts(" slave=");
    serial_puts_num(slave);
    serial_puts("\n");

    outb(iobase1 + ATA_CB_DH, slave ? ATA_CB_DH_DEV1 : ATA_CB_DH_DEV0);
    DELAY400NS;

    ata_device_t probe_dev;
    memset(&probe_dev, 0, sizeof(probe_dev));
    probe_dev.chan = chan;
    probe_dev.slave = slave;
    probe_dev.atapi = 0;  /* уточним ниже по signature */

    if (ata_reset(&probe_dev) < 0) {
        serial_puts("[ATA]   reset failed\n");
        return -1;
    }

    outb(iobase1 + ATA_CB_DH, slave ? ATA_CB_DH_DEV1 : ATA_CB_DH_DEV0);
    DELAY400NS;

    uint8_t st = inb(iobase1 + ATA_CB_STAT);
    uint8_t cl = inb(iobase1 + ATA_CB_CL);
    uint8_t ch = inb(iobase1 + ATA_CB_CH);

    serial_puts("[ATA]   post-reset status=0x");
    serial_puts_num_hex(st);
    serial_puts(" cl=0x");
    serial_puts_num_hex(cl);
    serial_puts(" ch=0x");
    serial_puts_num_hex(ch);
    serial_puts("\n");

    if (st == 0xFF) {
        serial_puts("[ATA]   bus floating\n");
        return -1;
    }

    int looks_atapi = (cl == 0x14 && ch == 0xEB) ||
                      (cl == 0x69 && ch == 0x96) ||
                      (cl == 0x3C && ch == 0xC3);

    probe_dev.atapi = looks_atapi;

    if (looks_atapi && st == 0x00) {
        serial_puts("[ATA]   ATAPI detected, waking up...\n");
        mdelay(100);
    }

    int ret = send_ata_identity(&probe_dev, buffer, ATA_CMD_IDENTIFY_PACKET_DEVICE);
    serial_puts("[ATA]   IDENTIFY PACKET ret=");
    serial_puts_num(ret);
    serial_puts("\n");
    if (ret == 0) {
        *is_atapi = 1;
        return 0;
    }

    probe_dev.atapi = 0;
    ret = send_ata_identity(&probe_dev, buffer, ATA_CMD_IDENTIFY_DEVICE);
    serial_puts("[ATA]   IDENTIFY DEVICE ret=");
    serial_puts_num(ret);
    serial_puts("\n");
    if (ret == 0 && buffer[0] != 0) {
        *is_atapi = 0;
        return 0;
    }

    return -1;
}

static void ata_detect_channel(struct ata_channel* chan) {
    int didreset = 0;

    for (int slave = 0; slave <= 1; slave++) {
        uint16_t iobase1 = chan->iobase1;

        uint8_t newdh = slave ? ATA_CB_DH_DEV1 : ATA_CB_DH_DEV0;
        outb(iobase1 + ATA_CB_DH, newdh);
        DELAY400NS;

        if (!didreset) {
            ata_reset_port(chan->iobase2);
            ndelay_await_not_bsy(chan);
            didreset = 1;
        }

        uint8_t status = inb(iobase1 + ATA_CB_STAT);
        if (status == 0xFF) {
            serial_puts("[ATA] Channel ");
            serial_puts_num(chan->chanid);
            serial_puts(" dev=");
            serial_puts_num(slave);
            serial_puts(" floating\n");
            continue;
        }

        if (ata_device_count >= 4) break;

        uint16_t buffer[256];
        int is_atapi = 0;
        if (probe_device(chan, slave, buffer, &is_atapi) != 0) continue;

        ata_device_t* adrive = &ata_devices[ata_device_count];
        init_atadrive(adrive, chan, slave, buffer, is_atapi);
        ata_device_count++;

        serial_puts("[ATA] Found ");
        serial_puts(is_atapi ? "ATAPI: " : "ATA: ");
        serial_puts(adrive->model);
        if (!is_atapi) {
            serial_puts(" (");
            serial_puts_num_ulong(adrive->sectors / 2 / 1024);
            serial_puts(" MB)");
        }
        serial_puts("\n");
    }
}

static int powerup_await_non_bsy(uint16_t base) {
    uint8_t status;
    uint32_t end = timer_calc_ms(IDE_PROBE_TIMEOUT);

    for (;;) {
        status = inb(base + ATA_CB_STAT);
        if (status == 0xFF) return -1;
        if (!(status & ATA_CB_STAT_BSY)) break;
        if (timer_check_ms(end)) return -1;
        asm volatile("pause");
    }
    return status;
}

static void ata_init_channel(struct ata_pci_device* pci, int irq,
                             uint32_t port1, uint32_t port2, uint32_t master) {
    static int chanid = 0;

    struct ata_channel* chan = (struct ata_channel*)kmalloc(sizeof(struct ata_channel));
    if (!chan) {
        serial_puts("[ATA] Failed to allocate channel\n");
        return;
    }

    chan->chanid = chanid++;
    chan->irq = irq;
    chan->pci_bdf = pci ? (pci->bus << 8) | (pci->device << 3) | pci->function : -1;
    chan->pci_dev = pci;
    chan->iobase1 = port1;
    chan->iobase2 = port2;
    chan->iomaster = master;

    serial_puts("[ATA] Channel ");
    serial_puts_num(chan->chanid);
    serial_puts(": IO=0x");
    serial_puts_num_hex(port1);
    serial_puts(" CTRL=0x");
    serial_puts_num_hex(port2);
    serial_puts(" IRQ=");
    serial_puts_num(irq);
    serial_puts("\n");

    ata_reset_port(port2);

    int status = powerup_await_non_bsy(port1);
    if (status < 0) {
        serial_puts("[ATA] No devices on channel\n");
        kfree(chan);
        return;
    }

    if (ata_channel_count < 4) {
        ata_channels[ata_channel_count++] = chan;
    }

    ata_detect_channel(chan);
}

static void ata_scan_pci(void) {
    for (int bus = 0; bus < 256; bus++) {
        for (int dev = 0; dev < 32; dev++) {
            for (int func = 0; func < 8; func++) {
                uint16_t vendor = pci_read16(bus, dev, func, 0);
                if (vendor == 0xFFFF) continue;

                uint8_t class = pci_read8(bus, dev, func, 0x0B);
                uint8_t subclass = pci_read8(bus, dev, func, 0x0A);

                if (class == 0x01 && subclass == 0x01) {
                    uint8_t prog_if = pci_read8(bus, dev, func, 0x09);

                    serial_puts("[ATA] Found PCI IDE at ");
                    serial_puts_num(bus);
                    serial_puts(":");
                    serial_puts_num(dev);
                    serial_puts(".");
                    serial_puts_num(func);
                    serial_puts("\n");

                    pci_enable_bus_master(bus, dev, func);
                    pci_enable_io_space(bus, dev, func);

                    uint8_t pciirq = pci_read8(bus, dev, func, 0x3C);
                    int master = 0;

                    if (prog_if & 0x80) {
                        uint32_t bar4 = pci_read32(bus, dev, func, 0x20);
                        if (bar4 & 1) {
                            master = bar4 & 0xFFFC;
                        }
                    }

                    uint32_t port1, port2, irq1, port3, port4, irq2;

                    if (prog_if & 1) {
                        port1 = pci_read32(bus, dev, func, 0x10) & 0xFFFC;
                        port2 = pci_read32(bus, dev, func, 0x14) & 0xFFFC;
                        irq1 = pciirq;
                    } else {
                        port1 = PORT_ATA1_CMD_BASE;
                        port2 = PORT_ATA1_CTRL_BASE;
                        irq1 = 14;
                    }

                    if (prog_if & 4) {
                        port3 = pci_read32(bus, dev, func, 0x18) & 0xFFFC;
                        port4 = pci_read32(bus, dev, func, 0x1C) & 0xFFFC;
                        irq2 = pciirq;
                    } else {
                        port3 = PORT_ATA2_CMD_BASE;
                        port4 = PORT_ATA2_CTRL_BASE;
                        irq2 = 15;
                    }

                    struct ata_pci_device pci_dev;
                    pci_dev.bus = bus;
                    pci_dev.device = dev;
                    pci_dev.function = func;

                    ata_init_channel(&pci_dev, irq1, port1, port2, master);
                    ata_init_channel(&pci_dev, irq2, port3, port4, master ? master + 8 : 0);

                    return;
                }
            }
        }
    }

    serial_puts("[ATA] No PCI IDE found, trying legacy ports\n");
    ata_init_channel(NULL, 14, PORT_ATA1_CMD_BASE, PORT_ATA1_CTRL_BASE, 0);
    ata_init_channel(NULL, 15, PORT_ATA2_CMD_BASE, PORT_ATA2_CTRL_BASE, 0);
}

void ata_init(void) {
    if (ata_initialized) return;

    serial_puts("[ATA] Initializing ATA driver...\n");

    ata_device_count = 0;
    memset(ata_devices, 0, sizeof(ata_devices));
    memset(ata_channels, 0, sizeof(ata_channels));
    ata_channel_count = 0;

    int ata_controller_found = 0;
    for (int bus = 0; bus < 256; bus++) {
        for (int dev = 0; dev < 32; dev++) {
            for (int func = 0; func < 8; func++) {
                uint16_t vendor = pci_read16(bus, dev, func, 0);
                if (vendor == 0xFFFF) continue;

                uint8_t class = pci_read8(bus, dev, func, 0x0B);
                uint8_t subclass = pci_read8(bus, dev, func, 0x0A);

                if (class == 0x01 && subclass == 0x01) {
                    ata_controller_found = 1;
                    break;
                }
            }
            if (ata_controller_found) break;
        }
        if (ata_controller_found) break;
    }

    if (!ata_controller_found) {
        serial_puts("[ATA] No IDE controller found, skipping\n");
        ata_initialized = 1;
        return;
    }

    ata_scan_pci();

    if (ata_device_count == 0) {
        for (int i = 0; i < ata_channel_count; i++) {
            if (ata_channels[i]) {
                kfree(ata_channels[i]);
                ata_channels[i] = NULL;
            }
        }
        ata_channel_count = 0;
        serial_puts("[ATA] No ATA/ATAPI devices found\n");
    } else {
        serial_puts("[ATA] Initialization complete, found ");
        serial_puts_num(ata_device_count);
        serial_puts(" devices\n");
    }

    ata_initialized = 1;
}

int ata_read_sectors(ata_device_t* dev, uint64_t lba, uint32_t count, void* buffer) {
    if (!dev || !dev->present) return -1;
    if (count == 0) return 0;
    return ata_readwrite(dev, lba, count, buffer, 0);
}

int ata_write_sectors(ata_device_t* dev, uint64_t lba, uint32_t count, void* buffer) {
    if (!dev || !dev->present) return -1;
    if (count == 0) return 0;
    return ata_readwrite(dev, lba, count, buffer, 1);
}

ata_device_t* ata_get_device(int index) {
    if (index >= ata_device_count) return NULL;
    return &ata_devices[index];
}

int ata_get_device_count(void) {
    return ata_device_count;
}

void ata_dump_info(void) {
    serial_puts("\n=== ATA DEVICES ===\n");
    for (int i = 0; i < ata_device_count; i++) {
        ata_device_t* dev = &ata_devices[i];
        serial_puts("Device ");
        serial_puts_num(i);
        serial_puts(": ");
        serial_puts(dev->model);
        serial_puts("\n  Type: ");
        serial_puts(dev->atapi ? "ATAPI" : "ATA");
        serial_puts("\n  Size: ");
        serial_puts_num_ulong(dev->sectors);
        serial_puts(" sectors (");
        serial_puts_num_ulong(dev->sectors / 2 / 1024);
        serial_puts(" MB)\n");
        if (dev->serial[0]) {
            serial_puts("  Serial: ");
            serial_puts(dev->serial);
            serial_puts("\n");
        }
        serial_puts("  Firmware: ");
        serial_puts(dev->firmware);
        serial_puts("\n");
    }
    serial_puts("==================\n");
}