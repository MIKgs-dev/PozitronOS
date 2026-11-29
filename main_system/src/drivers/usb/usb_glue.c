#include "tendril/glue.h"
#include "tendril/tendril.h"
#include "drivers/usb_pos.h"
#include "kernel/memory.h"
#include "kernel/paging.h"
#include "kernel/ports.h"
#include "drivers/pci.h"
#include "drivers/timer.h"
#include "drivers/serial.h"
#include "drivers/vlog.h"
#include "lib/string.h"

void *tendril_glue_alloc(size_t size) {
    if (size == 0) return NULL;
    void *ptr = kmalloc((uint32_t)size);
    if (ptr) {
        memset(ptr, 0, size);
    }
    return ptr;
}

void tendril_glue_free(void *ptr, size_t size) {
    (void)size;
    if (ptr) {
        kfree(ptr);
    }
}

void *tendril_glue_dma_alloc(void *ctx, size_t size, size_t align, bool dma32, uint64_t *dma) {
    (void)ctx;
    if (size == 0 || !dma) return NULL;

    if (align < PAGE_SIZE) {
        align = PAGE_SIZE;
    }

    uint32_t alloc_size = PAGE_ALIGN((uint32_t)size);
    void *virt = kmalloc_aligned(alloc_size, (uint32_t)align);
    if (!virt) {
        return NULL;
    }

    memset(virt, 0, alloc_size);

    uint32_t first_phys = virt_to_phys(virt);
    if (first_phys == 0 || (dma32 && (uint64_t)first_phys + alloc_size > 0x100000000ULL)) {
        kfree_aligned(virt);
        return NULL;
    }

    for (uint32_t off = PAGE_SIZE; off < alloc_size; off += PAGE_SIZE) {
        uint32_t cur_phys = virt_to_phys((uint8_t *)virt + off);
        if (cur_phys != first_phys + off) {
            kfree_aligned(virt);
            return NULL;
        }
    }

    *dma = (uint64_t)first_phys;
    return virt;
}

void tendril_glue_dma_free(void *ctx, void *ptr, size_t size) {
    (void)ctx;
    (void)size;
    if (ptr) {
        kfree_aligned(ptr);
    }
}

size_t tendril_glue_dma_map(void *ctx, void *ptr, size_t size, int dir, uint64_t *dma) {
    (void)ctx;
    (void)dir;
    if (!ptr || size == 0 || !dma) return 0;

    uintptr_t vaddr = (uintptr_t)ptr;
    uint32_t first_phys = virt_to_phys((void *)vaddr);
    if (first_phys == 0) {
        return 0;
    }

    *dma = (uint64_t)first_phys;

    size_t mapped = 0;
    uintptr_t cur_vaddr = vaddr;
    uint32_t expected_phys = first_phys;

    while (mapped < size) {
        uint32_t page_off = cur_vaddr & (PAGE_SIZE - 1);
        size_t chunk = PAGE_SIZE - page_off;
        if (chunk > size - mapped) {
            chunk = size - mapped;
        }

        uint32_t cur_phys = virt_to_phys((void *)cur_vaddr);
        if (cur_phys == 0 || cur_phys != expected_phys) {
            break;
        }

        mapped += chunk;
        cur_vaddr += chunk;
        expected_phys += (uint32_t)chunk;
    }

    return mapped;
}

void tendril_glue_dma_unmap(void *ctx, void *ptr, size_t size, int dir, uint64_t dma) {
    (void)ctx;
    (void)ptr;
    (void)size;
    (void)dir;
    (void)dma;
    __asm__ volatile("" ::: "memory");
}

void tendril_glue_dma_barrier(void) {
    __asm__ volatile("mfence" ::: "memory");
}

uint16_t tendril_glue_read16(void *ctx, uint32_t offset) {
    usb_pos_hc_t *hc = (usb_pos_hc_t *)ctx;
    if (!hc) return 0xFFFF;

    if (hc->is_io) {
        return inw((uint16_t)(hc->bar_base + offset));
    }

    volatile uint16_t *reg = (volatile uint16_t *)(uintptr_t)(hc->bar_base + offset);
    uint16_t val = *reg;
    __asm__ volatile("lfence" ::: "memory");
    return val;
}

uint32_t tendril_glue_read32(void *ctx, uint32_t offset) {
    usb_pos_hc_t *hc = (usb_pos_hc_t *)ctx;
    if (!hc) return 0xFFFFFFFF;

    if (hc->is_io) {
        return inl((uint16_t)(hc->bar_base + offset));
    }

    volatile uint32_t *reg = (volatile uint32_t *)(uintptr_t)(hc->bar_base + offset);
    uint32_t val = *reg;
    __asm__ volatile("lfence" ::: "memory");
    return val;
}

void tendril_glue_write16(void *ctx, uint32_t offset, uint16_t value) {
    usb_pos_hc_t *hc = (usb_pos_hc_t *)ctx;
    if (!hc) return;

    if (hc->is_io) {
        outw((uint16_t)(hc->bar_base + offset), value);
        return;
    }

    __asm__ volatile("sfence" ::: "memory");
    volatile uint16_t *reg = (volatile uint16_t *)(uintptr_t)(hc->bar_base + offset);
    *reg = value;
}

void tendril_glue_write32(void *ctx, uint32_t offset, uint32_t value) {
    usb_pos_hc_t *hc = (usb_pos_hc_t *)ctx;
    if (!hc) return;

    if (hc->is_io) {
        outl((uint16_t)(hc->bar_base + offset), value);
        return;
    }

    __asm__ volatile("sfence" ::: "memory");
    volatile uint32_t *reg = (volatile uint32_t *)(uintptr_t)(hc->bar_base + offset);
    *reg = value;
}

uint8_t tendril_glue_pci_read8(void *ctx, uint16_t offset) {
    usb_pos_hc_t *hc = (usb_pos_hc_t *)ctx;
    if (!hc || offset > 0xFF) return 0xFF;
    return pci_read8(hc->bus, hc->dev, hc->func, (uint8_t)offset);
}

uint16_t tendril_glue_pci_read16(void *ctx, uint16_t offset) {
    usb_pos_hc_t *hc = (usb_pos_hc_t *)ctx;
    if (!hc || offset > 0xFF) return 0xFFFF;
    return pci_read16(hc->bus, hc->dev, hc->func, (uint8_t)offset);
}

uint32_t tendril_glue_pci_read32(void *ctx, uint16_t offset) {
    usb_pos_hc_t *hc = (usb_pos_hc_t *)ctx;
    if (!hc || offset > 0xFF) return 0xFFFFFFFF;
    return pci_read32(hc->bus, hc->dev, hc->func, (uint8_t)offset);
}

void tendril_glue_pci_write8(void *ctx, uint16_t offset, uint8_t value) {
    usb_pos_hc_t *hc = (usb_pos_hc_t *)ctx;
    if (!hc || offset > 0xFF) return;
    pci_write8(hc->bus, hc->dev, hc->func, (uint8_t)offset, value);
}

void tendril_glue_pci_write16(void *ctx, uint16_t offset, uint16_t value) {
    usb_pos_hc_t *hc = (usb_pos_hc_t *)ctx;
    if (!hc || offset > 0xFF) return;
    pci_write16(hc->bus, hc->dev, hc->func, (uint8_t)offset, value);
}

void tendril_glue_pci_write32(void *ctx, uint16_t offset, uint32_t value) {
    usb_pos_hc_t *hc = (usb_pos_hc_t *)ctx;
    if (!hc || offset > 0xFF) return;
    pci_write32(hc->bus, hc->dev, hc->func, (uint8_t)offset, value);
}

bool tendril_glue_pci_find_read8(
    void *ctx,
    uint16_t vendor,
    uint16_t device,
    uint16_t offset,
    uint8_t *value
) {
    (void)ctx;
    if (!value || offset > 0xFF) return false;

    for (uint16_t bus = 0; bus < 256; bus++) {
        for (uint8_t dev = 0; dev < 32; dev++) {
            uint16_t v = pci_read16((uint8_t)bus, dev, 0, 0x00);
            if (v == 0xFFFF) continue;

            uint8_t header = pci_read8((uint8_t)bus, dev, 0, 0x0E);
            uint8_t max_func = (header & 0x80) ? 8 : 1;

            for (uint8_t func = 0; func < max_func; func++) {
                v = pci_read16((uint8_t)bus, dev, func, 0x00);
                if (v == 0xFFFF) continue;

                uint16_t d = pci_read16((uint8_t)bus, dev, func, 0x02);
                if (v == vendor && d == device) {
                    *value = pci_read8((uint8_t)bus, dev, func, (uint8_t)offset);
                    return true;
                }
            }
        }
    }

    return false;
}

uint64_t tendril_glue_time_ns(void) {
    uint64_t ns = timer_get_ns();
    if (ns != 0) {
        return ns;
    }
    return (uint64_t)timer_get_ticks_ms() * 1000000ULL;
}

void tendril_glue_lock(void *ctx) {
    usb_pos_hc_t *hc = (usb_pos_hc_t *)ctx;
    if (!hc) return;

    uint32_t eflags;
    __asm__ volatile("pushfl; popl %0; cli" : "=r"(eflags) :: "memory");
    while (__sync_lock_test_and_set(&hc->lock.locked, 1)) {
        __asm__ volatile("pause" ::: "memory");
    }
    hc->lock.flags = eflags;
}

void tendril_glue_unlock(void *ctx) {
    usb_pos_hc_t *hc = (usb_pos_hc_t *)ctx;
    if (!hc) return;

    uint32_t eflags = hc->lock.flags;
    __sync_lock_release(&hc->lock.locked);
    if (eflags & 0x200) {
        __asm__ volatile("sti" ::: "memory");
    }
}

void tendril_glue_log(int level, const char *message) {
    if (!message) return;

    const char *prefix = "[USB] ";
    switch (level) {
        case TENDRIL_LOG_ERROR: prefix = "[USB ERROR] "; break;
        case TENDRIL_LOG_WARN:  prefix = "[USB WARN] ";  break;
        case TENDRIL_LOG_INFO:  prefix = "[USB INFO] ";  break;
        case TENDRIL_LOG_DEBUG: prefix = "[USB DEBUG] "; break;
        case TENDRIL_LOG_TRACE: prefix = "[USB TRACE] "; break;
    }

    serial_puts(prefix);
    serial_puts(message);
    serial_puts("\n");

    if (level <= TENDRIL_LOG_INFO && vlog_is_enabled()) {
        vlog_puts(prefix);
        vlog_puts(message);
        vlog_puts("\n");
    }
}