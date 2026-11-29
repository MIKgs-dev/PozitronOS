#include "drivers/disk.h"
#include "drivers/ata.h"
#include "drivers/ahci.h"
#include "drivers/serial.h"
#include "lib/string.h"
#include "fs/vfs.h"
#include <stdio.h>

static disk_t disks[16];
static int disk_count = 0;
static uint8_t disk_initialized = 0;
static int usb_mount_seq = 0;

static uint32_t read_le32(const uint8_t* p) {
    return (uint32_t)p[0] |
           ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static uint64_t read_le64(const uint8_t* p) {
    return (uint64_t)read_le32(p) | ((uint64_t)read_le32(p + 4) << 32);
}

static int guid_is_zero(const uint8_t* guid) {
    for (int i = 0; i < 16; i++) {
        if (guid[i] != 0) return 0;
    }
    return 1;
}

static int disk_ahci_read(disk_t* disk, uint64_t lba, uint32_t count, void* buffer) {
    return ahci_read_sectors(disk->private_id, lba, count, buffer);
}

static int disk_ahci_write(disk_t* disk, uint64_t lba, uint32_t count, void* buffer) {
    return ahci_write_sectors(disk->private_id, lba, count, buffer);
}

static int disk_ahci_flush(disk_t* disk) {
    return ahci_flush_cache(disk->private_id);
}

static int disk_ata_read(disk_t* disk, uint64_t lba, uint32_t count, void* buffer) {
    ata_device_t* dev = (ata_device_t*)disk->private_data;
    return ata_read_sectors(dev, lba, count, buffer);
}

static int disk_ata_write(disk_t* disk, uint64_t lba, uint32_t count, void* buffer) {
    ata_device_t* dev = (ata_device_t*)disk->private_data;
    return ata_write_sectors(dev, lba, count, buffer);
}

static int disk_ata_flush(disk_t* disk) {
    ata_device_t* dev = (ata_device_t*)disk->private_data;
    return ata_flush_cache(dev);
}

void disk_format_raw_vol_name(const disk_t* disk, int part_index, char* out, unsigned int out_size) {
    if (!out || out_size == 0) return;
    out[0] = '\0';
    if (!disk) return;

    const char* prefix = "disk";
    if (disk->type == DISK_TYPE_USB) {
        prefix = "usb";
    }

    char base[32];
    snprintf(base, sizeof(base), "%s%u", prefix, disk->id);

    if (part_index >= 0) {
        snprintf(out, out_size, "%sp%d", base, part_index + 1);
    } else {
        snprintf(out, out_size, "%s", base);
    }
}

void disk_build_volumes(disk_t* disk) {
    if (!disk) return;

    memset(disk->volumes, 0, sizeof(disk->volumes));
    disk->volume_count = 0;

    if (disk->type == DISK_TYPE_ATAPI) {
        return;
    }

    if (disk->partition_count > 0) {
        int limit = disk->partition_count;
        if (limit > 16) limit = 16;

        for (int i = 0; i < limit; i++) {
            disk_volume_t* v = &disk->volumes[disk->volume_count];
            memset(v, 0, sizeof(*v));
            v->disk_id = disk->id;
            v->part_index = i;
            v->start_lba = disk->partitions[i].start_lba;
            v->sector_count = disk->partitions[i].sector_count;
            v->is_gpt = disk->partitions[i].is_gpt;
            v->bootable = disk->partitions[i].bootable;
            v->mounted = 0;
            v->has_label = 0;

            disk_format_raw_vol_name(disk, i, v->raw_name, sizeof(v->raw_name));
            v->label[0] = '\0';
            strncpy(v->display_name, v->raw_name, sizeof(v->display_name) - 1);
            v->display_name[sizeof(v->display_name) - 1] = '\0';

            disk->volume_count++;
        }
        return;
    }

    if (disk->sectors > 0) {
        disk_volume_t* v = &disk->volumes[0];
        memset(v, 0, sizeof(*v));
        v->disk_id = disk->id;
        v->part_index = -1;
        v->start_lba = 0;
        v->sector_count = disk->sectors;
        v->is_gpt = 0;
        v->bootable = 0;
        v->mounted = 0;
        v->has_label = 0;

        disk_format_raw_vol_name(disk, -1, v->raw_name, sizeof(v->raw_name));
        v->label[0] = '\0';
        strncpy(v->display_name, v->raw_name, sizeof(v->display_name) - 1);
        v->display_name[sizeof(v->display_name) - 1] = '\0';

        disk->volume_count = 1;
    }
}

static int disk_try_parse_gpt(disk_t* disk) {
    uint8_t gpt_hdr[512];
    if (disk->read(disk, 1, 1, gpt_hdr) != 0) {
        return 0;
    }

    if (memcmp(gpt_hdr, "EFI PART", 8) != 0) {
        return 0;
    }

    uint64_t part_lba = read_le64(gpt_hdr + 72);
    uint32_t num_entries = read_le32(gpt_hdr + 80);
    uint32_t entry_size = read_le32(gpt_hdr + 84);

    if (entry_size < 128 || entry_size > 512 || num_entries == 0) {
        return 0;
    }

    if (num_entries > 256) {
        num_entries = 256;
    }

    uint8_t sec[512];
    uint32_t entries_per_sec = 512 / entry_size;
    if (entries_per_sec == 0) return 0;

    disk->partition_count = 0;

    for (uint32_t i = 0; i < num_entries && disk->partition_count < 16; i++) {
        uint32_t sec_idx = i / entries_per_sec;
        uint32_t in_sec_off = (i % entries_per_sec) * entry_size;

        if (disk->read(disk, part_lba + sec_idx, 1, sec) != 0) {
            break;
        }

        const uint8_t* ent = sec + in_sec_off;
        if (guid_is_zero(ent)) {
            continue;
        }

        uint64_t first_lba = read_le64(ent + 32);
        uint64_t last_lba = read_le64(ent + 40);
        uint64_t attrs = read_le64(ent + 48);

        if (last_lba < first_lba) continue;

        uint64_t count = last_lba - first_lba + 1;
        disk_partition_t* p = &disk->partitions[disk->partition_count];
        memset(p, 0, sizeof(*p));
        p->type = 0x07;
        p->start_lba = first_lba;
        p->sector_count = count;
        p->is_gpt = 1;
        p->bootable = (attrs & (1ULL << 2)) ? 1 : 0;

        disk->partition_count++;

        serial_puts("[DISK] GPT Partition ");
        serial_puts_num(disk->partition_count - 1);
        serial_puts(": start=");
        serial_puts_num_ulong(p->start_lba);
        serial_puts(" size=");
        serial_puts_num_ulong(p->sector_count);
        serial_puts("\n");
    }

    return disk->partition_count > 0 ? 1 : 0;
}

static void disk_parse_partitions(disk_t* disk) {
    uint8_t mbr[512];

    disk->partition_count = 0;

    if (disk->type == DISK_TYPE_ATAPI) {
        serial_puts("[DISK] Skipping partition parse for ATAPI device\n");
        disk_build_volumes(disk);
        return;
    }

    if (disk->read(disk, 0, 1, mbr) != 0) {
        serial_puts("[DISK] Failed to read sector 0\n");
        disk_build_volumes(disk);
        return;
    }

    if (mbr[510] != 0x55 || mbr[511] != 0xAA) {
        serial_puts("[DISK] No MBR signature (possible superfloppy / raw VBR)\n");
        disk_build_volumes(disk);
        return;
    }

    int has_protective_gpt = 0;
    for (int i = 0; i < 4; i++) {
        uint8_t type = mbr[446 + i * 16 + 4];
        if (type == 0xEE) {
            has_protective_gpt = 1;
            break;
        }
    }

    if (has_protective_gpt && disk_try_parse_gpt(disk)) {
        serial_puts("[DISK] Parsed GPT partition table\n");
        disk_build_volumes(disk);
        return;
    }

    serial_puts("[DISK] Valid MBR found\n");

    for (int i = 0; i < 4 && disk->partition_count < 16; i++) {
        uint32_t offset = 446 + i * 16;
        uint8_t bootable = mbr[offset];
        uint8_t type = mbr[offset + 4];
        uint32_t start_lba = read_le32(mbr + offset + 8);
        uint32_t sector_count = read_le32(mbr + offset + 12);

        if (type != 0x00 && sector_count > 0) {
            disk_partition_t* p = &disk->partitions[disk->partition_count];
            memset(p, 0, sizeof(*p));
            p->type = type;
            p->start_lba = start_lba;
            p->sector_count = sector_count;
            p->bootable = (bootable == 0x80) ? 1 : 0;
            p->is_gpt = 0;
            disk->partition_count++;

            serial_puts("[DISK] Partition ");
            serial_puts_num(disk->partition_count - 1);
            serial_puts(": type=0x");
            serial_puts_num_hex(type);
            serial_puts(" start=");
            serial_puts_num_ulong(p->start_lba);
            serial_puts(" size=");
            serial_puts_num_ulong(p->sector_count);
            if (p->bootable) serial_puts(" BOOT");
            serial_puts("\n");
        }
    }

    disk_build_volumes(disk);
}

int disk_read_partition(disk_t* disk, int part_index, uint64_t lba, uint32_t count, void* buffer) {
    if (!disk || part_index < 0 || part_index >= disk->partition_count) return -1;

    uint64_t start = disk->partitions[part_index].start_lba;
    uint64_t size = disk->partitions[part_index].sector_count;
    uint64_t real_lba = start + lba;
    uint64_t part_end = start + size;

    if (real_lba < start || (uint64_t)count > size || real_lba + (uint64_t)count > part_end) {
        serial_puts("[DISK] Partition read out of bounds\n");
        return -1;
    }

    return disk->read(disk, real_lba, count, buffer);
}

int disk_write_partition(disk_t* disk, int part_index, uint64_t lba, uint32_t count, void* buffer) {
    if (!disk || part_index < 0 || part_index >= disk->partition_count) return -1;

    uint64_t start = disk->partitions[part_index].start_lba;
    uint64_t size = disk->partitions[part_index].sector_count;
    uint64_t real_lba = start + lba;
    uint64_t part_end = start + size;

    if (real_lba < start || (uint64_t)count > size || real_lba + (uint64_t)count > part_end) {
        serial_puts("[DISK] Partition write out of bounds\n");
        return -1;
    }

    return disk->write(disk, real_lba, count, buffer);
}

uint64_t disk_get_partition_offset(disk_t* disk, int part_index) {
    if (!disk || part_index < 0 || part_index >= disk->partition_count) return 0;
    return disk->partitions[part_index].start_lba;
}

int disk_find_partition_by_type(disk_t* disk, uint8_t type) {
    if (!disk) return -1;

    for (int i = 0; i < disk->partition_count; i++) {
        if (disk->partitions[i].type == type) {
            return i;
        }
    }

    return -1;
}

void disk_init(void) {
    if (disk_initialized) return;

    serial_puts("[DISK] Initializing disk subsystem...\n");

    disk_count = 0;
    memset(disks, 0, sizeof(disks));

    ata_init();

    int ata_devices = ata_get_device_count();
    for (int i = 0; i < ata_devices && disk_count < 16; i++) {
        ata_device_t* dev = ata_get_device(i);
        if (!dev || !dev->present) continue;

        disk_t* disk = &disks[disk_count];
        disk->id = (uint32_t)disk_count;
        disk->type = dev->type;
        disk->sectors = dev->sectors;
        disk->sector_size = dev->sector_size ? dev->sector_size : 512;
        disk->read = disk_ata_read;
        disk->write = disk_ata_write;
        disk->flush = disk_ata_flush;
        disk->private_data = dev;
        disk->private_id = i;
        disk->partition_offset = 0;
        disk->partition_count = 0;

        memcpy(disk->model, dev->model, 40);
        disk->model[40] = '\0';
        memcpy(disk->serial, dev->serial, 20);
        disk->serial[20] = '\0';

        disk_parse_partitions(disk);

        disk_count++;

        serial_puts("[DISK] Registered ATA disk: ");
        serial_puts(disk->model);
        serial_puts("\n");
    }

    ahci_init();

    int ahci_ports = ahci_get_port_count();
    for (int i = 0; i < ahci_ports && disk_count < 16; i++) {
        struct ahci_port* port = ahci_get_port(i);
        if (!port || !port->present) continue;

        disk_t* disk = &disks[disk_count];
        disk->id = (uint32_t)disk_count;
        disk->type = port->atapi ? DISK_TYPE_ATAPI : DISK_TYPE_AHCI;
        disk->sectors = port->sectors;
        disk->sector_size = port->sector_size ? port->sector_size : 512;
        disk->read = disk_ahci_read;
        disk->write = disk_ahci_write;
        disk->flush = disk_ahci_flush;
        disk->private_data = port;
        disk->private_id = i;
        disk->partition_offset = 0;
        disk->partition_count = 0;

        memcpy(disk->model, port->model, 40);
        disk->model[40] = '\0';
        memcpy(disk->serial, port->serial, 20);
        disk->serial[20] = '\0';

        disk_parse_partitions(disk);

        disk_count++;

        serial_puts("[DISK] Registered AHCI disk: ");
        serial_puts(disk->model);
        if (!port->atapi && disk->sectors > 0) {
            serial_puts(" (");
            serial_puts_num_ulong(disk->sectors / 2 / 1024);
            serial_puts(" MB)");
        }
        serial_puts("\n");
    }

    disk_initialized = 1;

    serial_puts("[DISK] Subsystem initialized, found ");
    serial_puts_num(disk_count);
    serial_puts(" disks\n");
}

int disk_register_device(const disk_t* dev) {
    if (!dev || !dev->read || disk_count >= 16) {
        return -1;
    }

    int idx = disk_count;
    disk_t* disk = &disks[idx];
    memset(disk, 0, sizeof(*disk));

    *disk = *dev;
    disk->id = (uint32_t)idx;
    disk->partition_offset = 0;
    disk->partition_count = 0;
    disk->volume_count = 0;
    disk->model[40] = '\0';
    disk->serial[20] = '\0';

    if (disk->sector_size == 0) {
        disk->sector_size = 512;
    }

    disk_parse_partitions(disk);
    disk_count++;

    serial_puts("[DISK] Registered disk ");
    serial_puts_num(idx);
    serial_puts(": ");
    serial_puts(disk->model[0] ? disk->model : "Unnamed");
    serial_puts("\n");

    if (disk->type == DISK_TYPE_USB && vfs_get_root_sb() != NULL) {
        char mp[32];
        snprintf(mp, sizeof(mp), "/mnt/usb%d", usb_mount_seq++);
    }

    return idx;
}

int disk_unregister_device(int index) {
    if (index < 0 || index >= disk_count) return -1;

    uint32_t target_id = disks[index].id;
    vfs_umount_by_disk(target_id);

    for (int i = index; i < disk_count - 1; i++) {
        disks[i] = disks[i + 1];
        disks[i].id = (uint32_t)i;
    }
    disk_count--;
    memset(&disks[disk_count], 0, sizeof(disk_t));

    if (disk_count == 0) {
        usb_mount_seq = 0;
    }

    return 0;
}

disk_t* disk_get(int index) {
    if (index < 0 || index >= disk_count) return NULL;
    return &disks[index];
}

int disk_get_count(void) {
    return disk_count;
}

int disk_get_volume_count(int disk_index) {
    disk_t* d = disk_get(disk_index);
    if (!d) return 0;
    return d->volume_count;
}

int disk_get_volume(int disk_index, int vol_index, disk_volume_t* out) {
    if (!out) return -1;
    disk_t* d = disk_get(disk_index);
    if (!d) return -1;
    if (vol_index < 0 || vol_index >= d->volume_count) return -1;

    memcpy(out, &d->volumes[vol_index], sizeof(disk_volume_t));
    return 0;
}

int disk_set_volume_mount_info(int disk_index, int vol_index,
                               const char* mountpoint, const char* fstype, const char* label) {
    disk_t* d = disk_get(disk_index);
    if (!d) return -1;
    if (vol_index < 0 || vol_index >= d->volume_count) return -1;

    disk_volume_t* v = &d->volumes[vol_index];
    v->mounted = 1;

    if (mountpoint) {
        strncpy(v->mountpoint, mountpoint, sizeof(v->mountpoint) - 1);
        v->mountpoint[sizeof(v->mountpoint) - 1] = '\0';
    }
    if (fstype) {
        strncpy(v->fstype, fstype, sizeof(v->fstype) - 1);
        v->fstype[sizeof(v->fstype) - 1] = '\0';
    }

    if (label && label[0] != '\0') {
        strncpy(v->label, label, sizeof(v->label) - 1);
        v->label[sizeof(v->label) - 1] = '\0';
        strncpy(v->display_name, v->label, sizeof(v->display_name) - 1);
        v->display_name[sizeof(v->display_name) - 1] = '\0';
        v->has_label = 1;
    } else {
        v->label[0] = '\0';
        strncpy(v->display_name, v->raw_name, sizeof(v->display_name) - 1);
        v->display_name[sizeof(v->display_name) - 1] = '\0';
        v->has_label = 0;
    }

    return 0;
}

int disk_clear_volume_mount_info(int disk_index, int vol_index) {
    disk_t* d = disk_get(disk_index);
    if (!d) return -1;
    if (vol_index < 0 || vol_index >= d->volume_count) return -1;

    disk_volume_t* v = &d->volumes[vol_index];
    v->mounted = 0;
    v->has_label = 0;
    v->label[0] = '\0';
    v->mountpoint[0] = '\0';
    v->fstype[0] = '\0';
    strncpy(v->display_name, v->raw_name, sizeof(v->display_name) - 1);
    v->display_name[sizeof(v->display_name) - 1] = '\0';
    return 0;
}

int disk_find_volume_by_mountpoint(const char* mountpoint, int* out_disk_idx, int* out_vol_idx) {
    if (!mountpoint || !mountpoint[0]) return -1;

    for (int di = 0; di < disk_count; di++) {
        disk_t* d = &disks[di];
        for (int vi = 0; vi < d->volume_count; vi++) {
            if (d->volumes[vi].mounted && strcmp(d->volumes[vi].mountpoint, mountpoint) == 0) {
                if (out_disk_idx) *out_disk_idx = di;
                if (out_vol_idx) *out_vol_idx = vi;
                return 0;
            }
        }
    }
    return -1;
}

void disk_dump_all(void) {
    serial_puts("\n=== DISKS ===\n");
    for (int i = 0; i < disk_count; i++) {
        disk_t* d = &disks[i];
        serial_puts("Disk ");
        serial_puts_num(i);
        serial_puts(": ");
        serial_puts(d->model);
        serial_puts("\n  Type: ");
        switch (d->type) {
            case DISK_TYPE_ATA: serial_puts("ATA"); break;
            case DISK_TYPE_ATAPI: serial_puts("ATAPI (CD/DVD)"); break;
            case DISK_TYPE_AHCI: serial_puts("AHCI (SATA)"); break;
            case DISK_TYPE_SATA: serial_puts("SATA"); break;
            case DISK_TYPE_USB: serial_puts("USB"); break;
            default: serial_puts("Unknown");
        }
        serial_puts("\n  Size: ");
        if (d->sectors > 0) {
            serial_puts_num_ulong(d->sectors);
            serial_puts(" sectors (");
            serial_puts_num_ulong(d->sectors / 2 / 1024);
            serial_puts(" MB)");
        } else {
            serial_puts("N/A (removable media)");
        }
        serial_puts("\n");
        if (d->serial[0]) {
            serial_puts("  Serial: ");
            serial_puts(d->serial);
            serial_puts("\n");
        }

        if (d->partition_count > 0) {
            serial_puts("  Partitions:\n");
            for (int p = 0; p < d->partition_count; p++) {
                serial_puts("    ");
                serial_puts_num(p);
                serial_puts(d->partitions[p].is_gpt ? ": GPT" : ": type=0x");
                if (!d->partitions[p].is_gpt) {
                    serial_puts_num_hex(d->partitions[p].type);
                }
                serial_puts(" start=");
                serial_puts_num_ulong(d->partitions[p].start_lba);
                serial_puts(" size=");
                serial_puts_num_ulong(d->partitions[p].sector_count);
                if (d->partitions[p].bootable) serial_puts(" BOOT");
                serial_puts("\n");
            }
        }
    }
    serial_puts("=============\n");
}