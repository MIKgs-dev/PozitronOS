#include <kernel/drivermgr.h>

#define AC97_VENDOR_INTEL   0x8086
#define AC97_DEVICE_82801AA 0x2415

#define AC97_NAM_SIZE       256
#define AC97_NABM_SIZE      64

#define NAM_RESET           0x00
#define NAM_MASTER_VOL      0x02
#define NAM_PCM_OUT_VOL     0x18
#define NAM_EXT_ID          0x28
#define NAM_EXT_CTRL        0x2A
#define NAM_EXT_STATUS      0x2C
#define NAM_PCM_RATE        0x2C

#define NABM_PO_BASE        0x10
#define PO_BDBAR            0x00
#define PO_CIV              0x04
#define PO_LVI              0x05
#define PO_SR               0x06
#define PO_PICB             0x08
#define PO_PIV              0x0A
#define PO_CR               0x0B

#define PO_CR_RPBM          (1 << 0)
#define PO_CR_RR            (1 << 1)
#define PO_CR_LVBIE         (1 << 2)
#define PO_CR_IOCE          (1 << 4)

#define PO_SR_DCH           (1 << 0)
#define PO_SR_CELV          (1 << 1)
#define PO_SR_LVBCI         (1 << 2)
#define PO_SR_BCIS          (1 << 3)
#define PO_SR_FIFOERR       (1 << 4)

#define GLOB_CNT            0x2C
#define GLOB_STA            0x30
#define GLOB_CNT_COLD       (1 << 1)
#define GLOB_CNT_WARM       (1 << 2)
#define GLOB_STA_READY      (1 << 8)

#define AC97_NUM_BDL        4
#define AC97_PERIOD_BYTES   4096
#define AC97_TOTAL_BYTES    (AC97_NUM_BDL * AC97_PERIOD_BYTES)

#define AC97_MIN_RATE       8000
#define AC97_MAX_RATE       48000

#define AC97_RESET_SPIN     10000
#define AC97_HALT_SPIN      10000
#define AC97_RR_SPIN        10000

typedef struct {
    uint32_t addr;
    uint16_t len;
    uint16_t flags;
} __attribute__((packed)) ac97_bdl_t;

typedef struct {
    uint8_t use_mmio;

    uint16_t nam_port;
    uint16_t nabm_port;
    volatile uint8_t* nam;
    volatile uint8_t* nabm;

    uint8_t irq;
    uint8_t bus, dev, func;

    void* bdl_virt;
    uint32_t bdl_phys;
    void* buf_virt;
    uint32_t buf_phys;

    driver_connector_t* conn;

    volatile uint32_t submit_count;
    volatile uint32_t done_count;
    volatile uint8_t running;

    uint32_t rate;
    uint8_t channels;
    uint8_t bits;

    uint8_t volume;
} ac97_priv_t;

static ac97_priv_t* g_ac97 = 0;
static const driver_api_t* g_api = 0;

static inline void nam_write16(ac97_priv_t* p, uint16_t reg, uint16_t v) {
    if (p->use_mmio) {
        *(volatile uint16_t*)(p->nam + reg) = v;
    } else {
        g_api->outw(p->nam_port + reg, v);
    }
}
static inline uint16_t nam_read16(ac97_priv_t* p, uint16_t reg) {
    if (p->use_mmio) {
        return *(volatile uint16_t*)(p->nam + reg);
    }
    return g_api->inw(p->nam_port + reg);
}
static inline void nabm_write8(ac97_priv_t* p, uint16_t reg, uint8_t v) {
    if (p->use_mmio) {
        *(volatile uint8_t*)(p->nabm + reg) = v;
    } else {
        g_api->outb(p->nabm_port + reg, v);
    }
}
static inline uint8_t nabm_read8(ac97_priv_t* p, uint16_t reg) {
    if (p->use_mmio) {
        return *(volatile uint8_t*)(p->nabm + reg);
    }
    return g_api->inb(p->nabm_port + reg);
}
static inline void nabm_write16(ac97_priv_t* p, uint16_t reg, uint16_t v) {
    if (p->use_mmio) {
        *(volatile uint16_t*)(p->nabm + reg) = v;
    } else {
        g_api->outw(p->nabm_port + reg, v);
    }
}
static inline uint16_t nabm_read16(ac97_priv_t* p, uint16_t reg) {
    if (p->use_mmio) {
        return *(volatile uint16_t*)(p->nabm + reg);
    }
    return g_api->inw(p->nabm_port + reg);
}
static inline void nabm_write32(ac97_priv_t* p, uint16_t reg, uint32_t v) {
    if (p->use_mmio) {
        *(volatile uint32_t*)(p->nabm + reg) = v;
    } else {
        g_api->outl(p->nabm_port + reg, v);
    }
}
static inline uint32_t nabm_read32(ac97_priv_t* p, uint16_t reg) {
    if (p->use_mmio) {
        return *(volatile uint32_t*)(p->nabm + reg);
    }
    return g_api->inl(p->nabm_port + reg);
}

static void ac97_port_delay(ac97_priv_t* p) {
    if (p->use_mmio) {
        (void)nam_read16(p, NAM_RESET);
    } else {
        (void)g_api->inb(0x80);
    }
}

static int ac97_detect_mmio(ac97_priv_t* p) {
    if (!p->nam || !p->nabm) return 0;
    uint16_t reset = *(volatile uint16_t*)(p->nam + NAM_RESET);
    uint16_t ext_id = *(volatile uint16_t*)(p->nam + NAM_EXT_ID);
    uint16_t master = *(volatile uint16_t*)(p->nam + NAM_MASTER_VOL);
    if (reset == 0xFFFF && ext_id == 0xFFFF && master == 0xFFFF) return 0;
    if (reset == 0 && ext_id == 0 && master == 0) return 0;
    return 1;
}

static int ac97_detect_io(ac97_priv_t* p) {
    p->use_mmio = 0;
    uint32_t glob_sta = nabm_read32(p, GLOB_STA);
    if (glob_sta == 0xFFFFFFFF) return 0;
    if (glob_sta & GLOB_STA_READY) return 1;
    nabm_write32(p, GLOB_CNT, GLOB_CNT_COLD);
    g_api->sleep_ms(50);
    nabm_write32(p, GLOB_CNT, 0);
    g_api->sleep_ms(50);
    glob_sta = nabm_read32(p, GLOB_STA);
    if (glob_sta == 0xFFFFFFFF) return 0;
    if (glob_sta == 0) return 0;
    return 1;
}

static int ac97_codec_reset(ac97_priv_t* p) {
    nam_write16(p, NAM_RESET, 0);

    for (int i = 0; i < AC97_RESET_SPIN; i++) {
        uint16_t ext_id = nam_read16(p, NAM_EXT_ID);
        if (ext_id != 0x0000 && ext_id != 0xFFFF) return 0;
        ac97_port_delay(p);
    }
    return -1;
}

static int ac97_codec_ready(ac97_priv_t* p) {
    uint16_t ext_id = nam_read16(p, NAM_EXT_ID);
    if (ext_id == 0xFFFF) return 0;
    if (ext_id == 0x0000) return 0;
    return 1;
}

static void ac97_bus_reset(ac97_priv_t* p) {
    nabm_write32(p, GLOB_CNT, GLOB_CNT_COLD);
    g_api->sleep_ms(50);
    nabm_write32(p, GLOB_CNT, 0);
    g_api->sleep_ms(50);
    nabm_write32(p, GLOB_CNT, (1 << 0));
    g_api->sleep_ms(10);
}

static int ac97_set_rate(ac97_priv_t* p, uint32_t rate) {
    if (rate < AC97_MIN_RATE) rate = AC97_MIN_RATE;
    if (rate > AC97_MAX_RATE) rate = AC97_MAX_RATE;

    uint16_t v = nam_read16(p, NAM_EXT_CTRL);
    v |= (1 << 0);
    nam_write16(p, NAM_EXT_CTRL, v);

    uint16_t r = 0;
    switch (rate) {
        case 8000:  r = 0x1F40; break;
        case 11025: r = 0x2B11; break;
        case 16000: r = 0x3E80; break;
        case 22050: r = 0x5622; break;
        case 32000: r = 0x7D00; break;
        case 44100: r = 0xAC44; break;
        case 48000: r = 0xBB80; break;
        default:    r = 0xAC44; rate = 44100; break;
    }
    nam_write16(p, NAM_PCM_RATE, r);
    p->rate = rate;
    return 0;
}

static int ac97_validate_format(const audio_format_t* req) {
    if (!req) return -1;
    if (req->bits != 16) return -1;
    if (req->channels != 2) return -1;
    if (req->rate < AC97_MIN_RATE || req->rate > AC97_MAX_RATE) return -1;
    return 0;
}

static void ac97_fill_bdl(ac97_priv_t* p) {
    ac97_bdl_t* bdl = (ac97_bdl_t*)p->bdl_virt;
    for (int i = 0; i < AC97_NUM_BDL; i++) {
        bdl[i].addr = p->buf_phys + i * AC97_PERIOD_BYTES;
        bdl[i].len = (uint16_t)(AC97_PERIOD_BYTES / 4);
        bdl[i].flags = 0x8000;  /* IOC (Interrupt On Completion) на каждом BDL */
    }
}

static void ac97_clear_sr(ac97_priv_t* p) {
    nabm_write8(p, NABM_PO_BASE + PO_SR,
                PO_SR_DCH | PO_SR_CELV | PO_SR_LVBCI | PO_SR_BCIS | PO_SR_FIFOERR);
}

static int ac97_program_po(ac97_priv_t* p) {
    nabm_write8(p, NABM_PO_BASE + PO_CR, PO_CR_RR);

    int rr_cleared = 0;
    for (int i = 0; i < AC97_RR_SPIN; i++) {
        if ((nabm_read8(p, NABM_PO_BASE + PO_CR) & PO_CR_RR) == 0) {
            rr_cleared = 1;
            break;
        }
        ac97_port_delay(p);
    }
    if (!rr_cleared) return -1;

    nabm_write8(p, NABM_PO_BASE + PO_CR, 0);
    ac97_clear_sr(p);
    nabm_write32(p, NABM_PO_BASE + PO_BDBAR, p->bdl_phys);
    nabm_write8(p, NABM_PO_BASE + PO_CIV, 0);
    
    nabm_write8(p, NABM_PO_BASE + PO_LVI, AC97_NUM_BDL - 1); 
    
    return 0;
}

static int ac97_halt_po(ac97_priv_t* p) {
    nabm_write8(p, NABM_PO_BASE + PO_CR, 0);

    int stopped = 0;
    for (int i = 0; i < AC97_HALT_SPIN; i++) {
        if ((nabm_read8(p, NABM_PO_BASE + PO_CR) & PO_CR_RPBM) == 0) {
            stopped = 1;
            break;
        }
        ac97_port_delay(p);
    }

    nabm_write8(p, NABM_PO_BASE + PO_CIV, 0);
    nabm_write8(p, NABM_PO_BASE + PO_LVI, 0);
    ac97_clear_sr(p);
    p->running = 0;
    return stopped ? 0 : -1;
}

static void ac97_start_po(ac97_priv_t* p) {
    if (p->running) return;
    nabm_write8(p, NABM_PO_BASE + PO_CR, PO_CR_RPBM | PO_CR_IOCE | PO_CR_LVBIE);
    p->running = 1;
}

static void ac97_irq_handler(void* data) {
    ac97_priv_t* p = (ac97_priv_t*)data;
    if (!p) return;

    uint8_t sr8 = nabm_read8(p, NABM_PO_BASE + PO_SR);
    uint32_t sr32 = nabm_read32(p, NABM_PO_BASE + PO_SR);

    uint8_t sr = sr8;
    if (sr == 0 && sr32 != 0 && sr32 != 0xFFFFFFFF) {
        sr = (uint8_t)(sr32 & 0xFF);
    }

    if (sr & (PO_SR_BCIS | PO_SR_LVBCI)) {
        nabm_write8(p, NABM_PO_BASE + PO_SR, sr & (PO_SR_BCIS | PO_SR_LVBCI | PO_SR_FIFOERR));
        p->done_count++;
        if (p->conn && p->conn->audio_period_done) {
            p->conn->audio_period_done(p->conn->private_data);
        }
    }
    if (sr & PO_SR_FIFOERR) {
        nabm_write8(p, NABM_PO_BASE + PO_SR, PO_SR_FIFOERR);
    }
}

/*
 * AC97 hardware volume: 0x00 = 0 dB (max), 0x1F = mute, шкала НЕЛИНЕЙНАЯ (dB).
 * Программный миксер в audio.c уже регулирует громкость через vol_mul.
 * Поэтому держим железо AC97 ВСЕГДА на максимуме (0x0000),
 * а громкость меняем программно.
 */
static void ac97_apply_volume(ac97_priv_t* p) {
    if (!p) return;
    nam_write16(p, NAM_MASTER_VOL, 0x0000);
    nam_write16(p, NAM_PCM_OUT_VOL, 0x0000);
}

static int ac97_conn_query_formats(void* priv,
                                   audio_format_capability_t* out,
                                   uint32_t max_entries,
                                   uint32_t* out_count) {
    (void)priv;
    if (!out || max_entries < 1) {
        if (out_count) *out_count = 1;
        return -1;
    }
    audio_format_capability_t* cap = &out[0];
    cap->fmt.rate = AC97_MAX_RATE;
    cap->fmt.channels = 2;
    cap->fmt.layout = AUDIO_CHANNEL_STEREO;
    cap->fmt.sample_format = AUDIO_SAMPLE_S16;
    cap->fmt.bits = 16;
    cap->min_rate = AC97_MIN_RATE;
    cap->max_rate = AC97_MAX_RATE;
    cap->continuous_rate = 1;
    if (out_count) *out_count = 1;
    return 0;
}

static int ac97_conn_open_ex(void* priv, const audio_format_t* request, audio_format_t* actual) {
    ac97_priv_t* p = (ac97_priv_t*)priv;
    if (!p || !request || !actual) return -1;
    if (ac97_validate_format(request) != 0) return -1;

    ac97_halt_po(p);

    if (ac97_codec_reset(p) != 0) {
        g_api->error("[AC97] codec did not respond to reset");
        return -1;
    }

    if (ac97_set_rate(p, request->rate) != 0) return -1;

    p->channels = 2;
    p->bits = 16;

    ac97_apply_volume(p);

    uint32_t glob_cnt = nabm_read32(p, GLOB_CNT);
    if (!(glob_cnt & 1)) {
        glob_cnt |= 1;
        nabm_write32(p, GLOB_CNT, glob_cnt);
    }

    if (ac97_program_po(p) != 0) {
        g_api->error("[AC97] program_po failed");
        return -1;
    }

    p->submit_count = 0;
    p->done_count = 0;
    p->running = 0;

    actual->rate = p->rate;
    actual->channels = 2;
    actual->layout = AUDIO_CHANNEL_STEREO;
    actual->sample_format = AUDIO_SAMPLE_S16;
    actual->bits = 16;
    return 0;
}

static int ac97_conn_open(void* priv, uint32_t rate, uint8_t channels, uint8_t bits) {
    audio_format_t req;
    req.rate = rate;
    req.channels = channels;
    req.layout = (channels == 2) ? AUDIO_CHANNEL_STEREO : AUDIO_CHANNEL_MONO;
    req.sample_format = (bits == 16) ? AUDIO_SAMPLE_S16 : AUDIO_SAMPLE_U8;
    req.bits = bits;
    audio_format_t actual;
    return ac97_conn_open_ex(priv, &req, &actual);
}

static int ac97_conn_submit(void* priv, const void* data, uint32_t size) {
    ac97_priv_t* p = (ac97_priv_t*)priv;
    if (!p || !data) return -1;
    if (size != AC97_PERIOD_BYTES) return -1;

    uint32_t slot = p->submit_count % AC97_NUM_BDL;
    uint8_t* dst = (uint8_t*)p->buf_virt + slot * AC97_PERIOD_BYTES;
    const uint8_t* src = (const uint8_t*)data;
    for (uint32_t i = 0; i < size; i++) dst[i] = src[i];

    p->submit_count++;

    uint8_t lvi = (uint8_t)((p->submit_count - 1) % AC97_NUM_BDL);
    nabm_write8(p, NABM_PO_BASE + PO_LVI, lvi);

    if (!p->running) {
        ac97_start_po(p);
    }
    return 0;
}

static void ac97_conn_close(void* priv) {
    ac97_priv_t* p = (ac97_priv_t*)priv;
    if (!p) return;
    ac97_halt_po(p);
}

static uint32_t ac97_conn_get_period_bytes(void* priv) {
    (void)priv;
    return AC97_PERIOD_BYTES;
}

static uint32_t ac97_conn_get_num_periods(void* priv) {
    (void)priv;
    return AC97_NUM_BDL;
}

static uint32_t ac97_conn_get_buffer_alignment(void* priv) {
    (void)priv;
    return 4;
}

static void ac97_set_volume(uint8_t vol) {
    if (!g_ac97) return;
    g_ac97->volume = vol;
    /* Громкость — программно в audio.c. AC97-регистры всегда max. */
}

static int ac97_init(driver_module_t* mod, const driver_api_t* api) {
    (void)mod;
    g_api = api;
    api->log("[AC97] init");
    return 0;
}

static int ac97_probe(driver_module_t* mod, hw_device_t* hw) {
    (void)mod;
    if (!hw || hw->bus != BUS_PCI) return -1;
    if (hw->pci.vendor_id != AC97_VENDOR_INTEL) return -1;
    if (hw->pci.device_id != AC97_DEVICE_82801AA) return -1;
    return 0;
}

static int ac97_attach(driver_module_t* mod, hw_device_t* hw, driver_connector_t* conn) {
    const driver_api_t* api = mod->api;
    if (!api) return -1;

    ac97_priv_t* p = (ac97_priv_t*)api->kmalloc(sizeof(ac97_priv_t));
    if (!p) return -1;
    api->memset(p, 0, sizeof(*p));

    p->bus = hw->pci.bus;
    p->dev = hw->pci.device;
    p->func = hw->pci.function;
    p->irq = (uint8_t)(api->pci_read(p->bus, p->dev, p->func, 0x3C, 1) & 0xFF);
    p->volume = 0x80;
    p->conn = conn;

    api->pci_enable_memory_space(p->bus, p->dev, p->func);
    api->pci_enable_io_space(p->bus, p->dev, p->func);
    api->pci_enable_bus_master(p->bus, p->dev, p->func);

    uint32_t bar0_raw = api->pci_read(p->bus, p->dev, p->func, 0x10, 4);
    uint32_t bar1_raw = api->pci_read(p->bus, p->dev, p->func, 0x14, 4);
    if (bar0_raw == 0 || bar1_raw == 0 || bar0_raw == 0xFFFFFFFF || bar1_raw == 0xFFFFFFFF) {
        api->error("[AC97] invalid BARs");
        goto fail;
    }

    uint8_t bar0_is_io = (bar0_raw & 1) ? 1 : 0;
    uint8_t bar1_is_io = (bar1_raw & 1) ? 1 : 0;

    if (bar0_is_io != bar1_is_io) {
        api->error("[AC97] mixed BAR types");
        goto fail;
    }

    if (bar0_is_io) {
        p->nam_port  = (uint16_t)(bar0_raw & ~0x3);
        p->nabm_port = (uint16_t)(bar1_raw & ~0x3);
        p->nam = 0;
        p->nabm = 0;
        p->use_mmio = 0;
        api->log("[AC97] Legacy I/O mode: NAM=%u NABM=%u IRQ=%u",
                 (unsigned)p->nam_port, (unsigned)p->nabm_port, (unsigned)p->irq);

        if (!ac97_detect_io(p)) {
            api->error("[AC97] I/O mode: controller not responding");
            goto fail;
        }
    } else {
        p->nam_port  = 0;
        p->nabm_port = 0;
        p->nam  = (volatile uint8_t*)api->mmio_map(bar0_raw & 0xFFFFFFF0, AC97_NAM_SIZE);
        p->nabm = (volatile uint8_t*)api->mmio_map(bar1_raw & 0xFFFFFFF0, AC97_NABM_SIZE);
        if (!p->nam || !p->nabm) {
            api->error("[AC97] mmio_map failed");
            goto fail;
        }
        p->use_mmio = 1;
        api->log("[AC97] MMIO mode: NAM=%u NABM=%u IRQ=%u",
                 (unsigned)(bar0_raw & 0xFFFFFFF0), (unsigned)(bar1_raw & 0xFFFFFFF0), (unsigned)p->irq);

        if (!ac97_detect_mmio(p)) {
            p->use_mmio = 0;
            p->nam_port  = (uint16_t)(bar0_raw & ~0x3);
            p->nabm_port = (uint16_t)(bar1_raw & ~0x3);
            p->nam = 0;
            p->nabm = 0;

            if (!ac97_detect_io(p)) {
                api->error("[AC97] neither MMIO nor I/O responded");
                goto fail;
            }
            api->log("[AC97] Using I/O fallback: NAM=%u NABM=%u",
                     (unsigned)p->nam_port, (unsigned)p->nabm_port);
        }
    }

    ac97_bus_reset(p);

    if (ac97_codec_reset(p) != 0) {
        api->error("[AC97] codec did not respond after reset");
        goto fail;
    }

    void* bdl_virt = api->dma_alloc(sizeof(ac97_bdl_t) * AC97_NUM_BDL, &p->bdl_phys);
    if (!bdl_virt) {
        api->error("[AC97] BDL alloc failed");
        goto fail;
    }
    p->bdl_virt = bdl_virt;

    void* buf_virt = api->dma_alloc(AC97_TOTAL_BYTES, &p->buf_phys);
    if (!buf_virt) {
        api->error("[AC97] buf alloc failed");
        goto fail_bdl;
    }
    p->buf_virt = buf_virt;
    api->memset(buf_virt, 0, AC97_TOTAL_BYTES);
    api->memset(bdl_virt, 0, sizeof(ac97_bdl_t) * AC97_NUM_BDL);

    ac97_fill_bdl(p);

    if (api->irq_register(p->irq, ac97_irq_handler, p) != 0) {
        api->error("[AC97] IRQ register failed");
        goto fail_buf;
    }

    g_ac97 = p;

    conn->type = DRV_TYPE_AUDIO;
    conn->name = "ac97";
    conn->device = hw;
    conn->private_data = p;
    conn->audio_query_formats = ac97_conn_query_formats;
    conn->audio_open_ex = ac97_conn_open_ex;
    conn->audio_open = ac97_conn_open;
    conn->audio_submit = ac97_conn_submit;
    conn->audio_close = ac97_conn_close;
    conn->audio_get_period_bytes = ac97_conn_get_period_bytes;
    conn->audio_get_num_periods = ac97_conn_get_num_periods;
    conn->audio_get_buffer_alignment = ac97_conn_get_buffer_alignment;
    conn->audio_set_volume = ac97_set_volume;
    conn->audio_stop = 0;

    uint8_t pin = (uint8_t)(api->pci_read(p->bus, p->dev, p->func, 0x3D, 1) & 0xFF);
    api->log("[AC97] Interrupt Line=%u Pin=%u", (unsigned)p->irq, (unsigned)pin);

    mod->private_data = p;
    api->log("[AC97] Attached OK (%s mode, HW vol=max, SW mixer)", p->use_mmio ? "MMIO" : "I/O");
    return 0;

fail_buf:
    api->dma_free(p->buf_virt, AC97_TOTAL_BYTES);
fail_bdl:
    api->dma_free(p->bdl_virt, sizeof(ac97_bdl_t) * AC97_NUM_BDL);
fail:
    api->kfree(p);
    return -1;
}

static int ac97_detach(driver_module_t* mod) {
    if (!mod->api) return 0;
    ac97_priv_t* p = (ac97_priv_t*)mod->private_data;
    if (!p) return 0;
    ac97_halt_po(p);
    if (p->irq) mod->api->irq_unregister(p->irq);
    if (p->buf_virt) mod->api->dma_free(p->buf_virt, AC97_TOTAL_BYTES);
    if (p->bdl_virt) mod->api->dma_free(p->bdl_virt, sizeof(ac97_bdl_t) * AC97_NUM_BDL);
    mod->api->kfree(p);
    mod->private_data = 0;
    g_ac97 = 0;
    return 0;
}

static int ac97_unload(driver_module_t* mod) {
    if (mod->active) ac97_detach(mod);
    return 0;
}

static void str_copy(char* d, const char* s, int n) {
    int i; for (i = 0; i < n - 1 && s[i]; i++) d[i] = s[i]; d[i] = 0;
}

__attribute__((section(".drv_meta"), used))
static const struct {
    uint32_t magic, version, type;
    uint16_t vendor_id, device_id;
    uint8_t class_code, subclass;
    char name[32], version_str[16], author[32];
} drv_meta = {
    .magic = 0x4452564C, .version = 1, .type = DRV_TYPE_AUDIO,
    .vendor_id = AC97_VENDOR_INTEL, .device_id = AC97_DEVICE_82801AA,
    .class_code = 0x04, .subclass = 0x01,
    .name = "ac97", .version_str = "2.2", .author = "PozitronOS Team",
};

__attribute__((section(".drv_module"), used))
static driver_module_t driver_module = {
    .magic = DRV_MAGIC,
    .api_version_major = DRV_API_VERSION_MAJOR,
    .api_version_minor = DRV_API_VERSION_MINOR,
    .api_version_patch = DRV_API_VERSION_PATCH,
    .name = "", .version = "", .author = "",
    .type = DRV_TYPE_AUDIO,
    .vendor_id = AC97_VENDOR_INTEL, .device_id = AC97_DEVICE_82801AA,
    .class_code = 0xFF, .subclass = 0xFF,
    .match_any_vendor = 0, .match_any_device = 0,
    .bus = DRV_BUS_PCI,
    .match_type = DEV_UNKNOWN,
    .device_name = "Intel 82801AA AC'97",
    .device_description = "Intel AC'97 Audio Controller",
    .device_type = DEV_AUDIO_AC97,
    .state = DRV_STATE_LOADED, .refcount = 0, .loaded = 1, .active = 0,
    .private_data = 0,
    .init = ac97_init, .probe = ac97_probe,
    .attach = ac97_attach, .detach = ac97_detach, .unload = ac97_unload,
};

driver_module_t* driver_entry(const driver_api_t* api) {
    str_copy(driver_module.name, "ac97", 64);
    str_copy(driver_module.version, "2.2", 32);
    str_copy(driver_module.author, "PozitronOS Team", 64);
    driver_module.api = api;
    return &driver_module;
}