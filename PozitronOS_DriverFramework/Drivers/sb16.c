#include <kernel/drivermgr.h>

#define SB16_BASE_DEFAULT   0x220

#define SB16_REG_MIXER      0x04
#define SB16_REG_MIXER_DATA 0x05
#define SB16_REG_DSP_RESET  0x06
#define SB16_REG_DSP_READ   0x0A
#define SB16_REG_DSP_WRITE  0x0C
#define SB16_REG_DSP_STATUS 0x0E
#define SB16_REG_DSP_ACK16  0x0F

#define SB_DSP4_IRQSETUP    0x80
#define SB_DSP4_DMASETUP    0x81
#define SB_DSP4_IRQSTATUS   0x82
#define SB_DSP4_MASTER_DEV  0x30
#define SB_DSP4_PCM_DEV     0x18

#define SB_IRQSETUP_IRQ9    0x01
#define SB_IRQSETUP_IRQ5    0x02
#define SB_IRQSETUP_IRQ7    0x04
#define SB_IRQSETUP_IRQ10   0x08

#define SB_DMASETUP_DMA1    0x02
#define SB_DMASETUP_DMA5    0x20

#define SB_DSP_DMA8_OFF     0xD0
#define SB_DSP_DMA8_ON      0xD4
#define SB_DSP_DMA16_OFF    0xD5
#define SB_DSP_DMA16_ON     0xD6
#define SB_DSP_SAMPLE_RATE_IN  0x41
#define SB_DSP_SAMPLE_RATE_OUT 0x42
#define SB_DSP4_OUT8        0xC0
#define SB_DSP4_OUT16       0xB0
#define SB_DSP_SPEAKER_ON   0xD1
#define SB_DSP_SPEAKER_OFF  0xD3
#define SB_DSP_GET_VERSION  0xE1
#define SB_DSP_CAUSE_IRQ    0xF2

#define SB_DSP4_MODE_UNS_MONO    0x00
#define SB_DSP4_MODE_SIGN_MONO   0x10
#define SB_DSP4_MODE_UNS_STEREO  0x20
#define SB_DSP4_MODE_SIGN_STEREO 0x30

#define DMA1_MASK_REG       0x0A
#define DMA1_MODE_REG       0x0B
#define DMA1_CLEAR_FF       0x0C
#define DMA_MODE_SINGLE     0x40
#define DMA_MODE_INC        0x00
#define DMA_MODE_READ       0x48
#define DMA_MODE_AUTO       0x10

#define DMA2_MASK_REG       0xD4
#define DMA2_MODE_REG       0xD6
#define DMA2_CLEAR_FF       0xD8
#define DMA2_CH5_ADDR       0xC4
#define DMA2_CH5_COUNT      0xC6
#define DMA2_CH5_PAGE       0x8B

#define SB16_NUM_PERIODS     4
#define SB16_PERIOD_SIZE     4096
#define SB16_DMA_BUFFER_SIZE (SB16_NUM_PERIODS * SB16_PERIOD_SIZE)
#define SB16_DMA_RAW_SIZE    (SB16_DMA_BUFFER_SIZE + 0x20000)
#define SB16_DMA_ALIGN       0x20000

#define SB16_MAX_RATE_16     44100
#define SB16_MAX_RATE_8      22050
#define SB16_MIN_RATE        4000

static const uint8_t sb16_irq_list[]  = {5, 9, 10, 7};
static const uint8_t sb16_irq_masks[] = {
    SB_IRQSETUP_IRQ5, SB_IRQSETUP_IRQ9, SB_IRQSETUP_IRQ10, SB_IRQSETUP_IRQ7
};
#define SB16_IRQ_COUNT 4

typedef struct {
    uint16_t base;
    uint8_t  irq;
    uint8_t  dma8;
    uint8_t  dma16;
    uint8_t  version_major;
    uint8_t  version_minor;
    uint8_t  has_mixer;
    uint8_t  speaker_on;

    void*    dma_virt;
    uint32_t dma_phys;
    void*    dma_raw_virt;
    uint32_t dma_raw_phys;
    uint32_t dma_raw_size;

    driver_connector_t* conn;

    uint32_t actual_rate;
    uint8_t  is_stereo;
    uint8_t  is_16bit;
    uint8_t  volume;

    volatile uint32_t submit_count;
    volatile uint32_t done_count;
    volatile uint32_t irq_count;
    volatile uint8_t  running;
} sb16_priv_t;

static sb16_priv_t* g_sb16 = 0;
static const driver_api_t* g_sb16_api = 0;

static inline void sb16_write(sb16_priv_t* p, uint16_t reg, uint8_t v) {
    g_sb16_api->outb(p->base + reg, v);
}
static inline uint8_t sb16_read(sb16_priv_t* p, uint16_t reg) {
    return g_sb16_api->inb(p->base + reg);
}

static int sb16_wait_write(sb16_priv_t* p, uint32_t ms) {
    uint32_t start = g_sb16_api->get_ticks();
    while (g_sb16_api->get_ticks() - start < ms) {
        if (!(sb16_read(p, SB16_REG_DSP_STATUS) & 0x80)) return 0;
        g_sb16_api->sleep_ms(1);
    }
    return -1;
}
static int sb16_wait_read(sb16_priv_t* p, uint32_t ms) {
    uint32_t start = g_sb16_api->get_ticks();
    while (g_sb16_api->get_ticks() - start < ms) {
        if (sb16_read(p, SB16_REG_DSP_STATUS) & 0x80) return 0;
        g_sb16_api->sleep_ms(1);
    }
    return -1;
}
static int sb16_dsp_write(sb16_priv_t* p, uint8_t v) {
    if (sb16_wait_write(p, 100) != 0) return -1;
    sb16_write(p, SB16_REG_DSP_WRITE, v);
    return 0;
}
static int sb16_dsp_read(sb16_priv_t* p, uint8_t* out) {
    if (sb16_wait_read(p, 100) != 0) return -1;
    *out = sb16_read(p, SB16_REG_DSP_READ);
    return 0;
}

static int sb16_dsp_reset(sb16_priv_t* p) {
    sb16_write(p, SB16_REG_DSP_RESET, 1);
    g_sb16_api->sleep_ms(10);
    sb16_write(p, SB16_REG_DSP_RESET, 0);
    g_sb16_api->sleep_ms(10);
    uint8_t v = 0;
    if (sb16_dsp_read(p, &v) != 0) return -1;
    return (v == 0xAA) ? 0 : -1;
}

static int sb16_get_version(sb16_priv_t* p) {
    if (sb16_dsp_write(p, SB_DSP_GET_VERSION) != 0) return -1;
    uint8_t maj = 0, min = 0;
    if (sb16_dsp_read(p, &maj) != 0) return -1;
    if (sb16_dsp_read(p, &min) != 0) return -1;
    p->version_major = maj;
    p->version_minor = min;
    p->has_mixer = (maj >= 3) ? 1 : 0;
    return 0;
}

static void sb16_mixer_write(sb16_priv_t* p, uint8_t reg, uint8_t v) {
    sb16_write(p, SB16_REG_MIXER, reg);
    g_sb16_api->sleep_us(10);
    sb16_write(p, SB16_REG_MIXER_DATA, v);
    g_sb16_api->sleep_us(10);
}
static void sb16_mixer_read(sb16_priv_t* p, uint8_t reg, uint8_t* out) {
    sb16_write(p, SB16_REG_MIXER, reg);
    g_sb16_api->sleep_us(10);
    *out = sb16_read(p, SB16_REG_MIXER_DATA);
    g_sb16_api->sleep_us(10);
}

static void sb16_dma_program_8(sb16_priv_t* p, uint32_t addr, uint32_t count, uint8_t auto_init) {
    uint8_t ch = p->dma8 & 0x03;
    uint16_t addr_port  = 0x00 + ch * 2;
    uint16_t count_port = 0x01 + ch * 2;
    uint8_t  page_port  = (ch == 0) ? 0x87 : (ch == 1) ? 0x83 : (ch == 2) ? 0x81 : 0x82;

    g_sb16_api->outb(DMA1_MASK_REG, 0x04 | ch);
    g_sb16_api->outb(DMA1_CLEAR_FF, 0x00);

    uint8_t mode = DMA_MODE_READ | DMA_MODE_INC | (auto_init ? DMA_MODE_AUTO : DMA_MODE_SINGLE);
    g_sb16_api->outb(DMA1_MODE_REG, mode | ch);

    g_sb16_api->outb(addr_port, (uint8_t)(addr & 0xFF));
    g_sb16_api->outb(addr_port, (uint8_t)((addr >> 8) & 0xFF));
    g_sb16_api->outb(page_port, (uint8_t)((addr >> 16) & 0xFF));

    uint16_t n = (uint16_t)(count - 1);
    g_sb16_api->outb(count_port, (uint8_t)(n & 0xFF));
    g_sb16_api->outb(count_port, (uint8_t)((n >> 8) & 0xFF));

    g_sb16_api->outb(DMA1_MASK_REG, ch);
}

static void sb16_dma_program_16(sb16_priv_t* p, uint32_t addr, uint32_t bytes, uint8_t auto_init) {
    uint8_t ch = p->dma16 & 0x03;

    g_sb16_api->outb(DMA2_MASK_REG, 0x04 | ch);
    g_sb16_api->outb(DMA2_CLEAR_FF, 0x00);

    uint8_t mode = DMA_MODE_READ | DMA_MODE_INC | (auto_init ? DMA_MODE_AUTO : DMA_MODE_SINGLE);
    g_sb16_api->outb(DMA2_MODE_REG, mode | ch);

    uint32_t a = addr >> 1;
    g_sb16_api->outb(DMA2_CH5_ADDR, (uint8_t)(a & 0xFF));
    g_sb16_api->outb(DMA2_CH5_ADDR, (uint8_t)((a >> 8) & 0xFF));
    g_sb16_api->outb(DMA2_CH5_PAGE, (uint8_t)((addr >> 16) & 0xFF));

    uint16_t n = (uint16_t)((bytes / 2) - 1);
    g_sb16_api->outb(DMA2_CH5_COUNT, (uint8_t)(n & 0xFF));
    g_sb16_api->outb(DMA2_CH5_COUNT, (uint8_t)((n >> 8) & 0xFF));

    g_sb16_api->outb(DMA2_MASK_REG, ch);
}

static int sb16_setup_rate(sb16_priv_t* p, uint32_t rate) {
    if (sb16_dsp_write(p, SB_DSP_SAMPLE_RATE_IN) != 0) return -1;
    if (sb16_dsp_write(p, (uint8_t)(rate >> 8)) != 0) return -1;
    if (sb16_dsp_write(p, (uint8_t)(rate & 0xFF)) != 0) return -1;
    if (sb16_dsp_write(p, SB_DSP_SAMPLE_RATE_OUT) != 0) return -1;
    if (sb16_dsp_write(p, (uint8_t)(rate >> 8)) != 0) return -1;
    if (sb16_dsp_write(p, (uint8_t)(rate & 0xFF)) != 0) return -1;
    p->actual_rate = rate;
    return 0;
}

static void sb16_speaker_on(sb16_priv_t* p)  { sb16_dsp_write(p, SB_DSP_SPEAKER_ON);  p->speaker_on = 1; }
static void sb16_speaker_off(sb16_priv_t* p) { sb16_dsp_write(p, SB_DSP_SPEAKER_OFF); p->speaker_on = 0; }

static uint32_t sb16_normalize_rate(uint32_t rate, uint8_t is_16bit) {
    uint32_t max = is_16bit ? SB16_MAX_RATE_16 : SB16_MAX_RATE_8;
    if (rate < SB16_MIN_RATE) rate = SB16_MIN_RATE;
    if (rate > max) rate = max;
    return rate;
}

static void sb16_halt_dma(sb16_priv_t* p) {
    if (p->is_16bit) {
        sb16_dsp_write(p, SB_DSP_DMA16_OFF);
    } else {
        sb16_dsp_write(p, SB_DSP_DMA8_OFF);
    }
    p->running = 0;
}

static int sb16_trigger(sb16_priv_t* p, uint8_t on) {
    if (on && p->running) return 0;
    if (!on && !p->running) return 0;

    uint8_t cmd;
    if (p->is_16bit) cmd = on ? SB_DSP_DMA16_ON : SB_DSP_DMA16_OFF;
    else             cmd = on ? SB_DSP_DMA8_ON  : SB_DSP_DMA8_OFF;
    if (sb16_dsp_write(p, cmd) != 0) return -1;
    p->running = on ? 1 : 0;
    return 0;
}

static void sb16_irq_handler(void* data) {
    sb16_priv_t* p = (sb16_priv_t*)data;
    if (!p) return;

    if (p->is_16bit) {
        (void)sb16_read(p, SB16_REG_DSP_ACK16);
    } else {
        (void)sb16_read(p, SB16_REG_DSP_STATUS);
    }

    if (p->has_mixer) {
        uint8_t st = 0;
        sb16_mixer_read(p, SB_DSP4_IRQSTATUS, &st);
    }

    p->irq_count++;
    p->done_count++;
    p->running = 0;

    if (p->conn && p->conn->audio_period_done) {
        p->conn->audio_period_done(p->conn->private_data);
    }
}

static int sb16_autodetect_irq(sb16_priv_t* p, const driver_api_t* api) {
    for (int i = 0; i < SB16_IRQ_COUNT; i++) {
        uint8_t irq = sb16_irq_list[i];
        uint8_t mask = sb16_irq_masks[i];

        api->log("[SB16] probing IRQ %d...", (int)irq);

        if (p->has_mixer) {
            sb16_mixer_write(p, SB_DSP4_IRQSETUP, mask);
        }

        if (api->irq_register(irq, sb16_irq_handler, p) != 0) {
            api->log("[SB16] IRQ %d register failed", (int)irq);
            continue;
        }

        p->irq_count = 0;
        p->is_16bit = 0;
        sb16_speaker_on(p);
        if (sb16_dsp_write(p, SB_DSP_CAUSE_IRQ) != 0) {
            api->log("[SB16] IRQ %d: CAUSE_IRQ dsp_write failed", (int)irq);
            api->irq_unregister(irq);
            sb16_speaker_off(p);
            continue;
        }
        sb16_speaker_off(p);
        g_sb16_api->sleep_ms(20);

        if (p->irq_count > 0) {
            p->irq = irq;
            api->log("[SB16] IRQ %d works", (int)irq);
            return 0;
        }
        api->log("[SB16] IRQ %d: no interrupt received", (int)irq);
        api->irq_unregister(irq);
    }
    return -1;
}

static void sb16_apply_volume(sb16_priv_t* p) {
    if (!p->has_mixer) return;
    uint32_t steps = (uint32_t)(0x1F - (p->volume * 0x1F) / 255);
    if (steps > 0x1F) steps = 0x1F;
    uint8_t v = (uint8_t)steps;
    sb16_mixer_write(p, SB_DSP4_MASTER_DEV, (v & 0x1F) | ((v & 0x1F) << 4));
    sb16_mixer_write(p, SB_DSP4_PCM_DEV, (v & 0x1F) | ((v & 0x1F) << 4));
}

static void sb16_set_volume(uint8_t vol) {
    if (!g_sb16) return;
    g_sb16->volume = vol;
    sb16_apply_volume(g_sb16);
}

static int sb16_conn_query_formats(void* priv,
                                   audio_format_capability_t* out,
                                   uint32_t max_entries,
                                   uint32_t* out_count) {
    (void)priv;
    if (!out || max_entries < 4) {
        if (out_count) *out_count = 4;
        return -1;
    }

    out[0].fmt.rate = SB16_MAX_RATE_16;
    out[0].fmt.channels = 2;
    out[0].fmt.layout = AUDIO_CHANNEL_STEREO;
    out[0].fmt.sample_format = AUDIO_SAMPLE_S16;
    out[0].fmt.bits = 16;
    out[0].min_rate = SB16_MIN_RATE;
    out[0].max_rate = SB16_MAX_RATE_16;
    out[0].continuous_rate = 1;

    out[1].fmt.rate = SB16_MAX_RATE_16;
    out[1].fmt.channels = 1;
    out[1].fmt.layout = AUDIO_CHANNEL_MONO;
    out[1].fmt.sample_format = AUDIO_SAMPLE_S16;
    out[1].fmt.bits = 16;
    out[1].min_rate = SB16_MIN_RATE;
    out[1].max_rate = SB16_MAX_RATE_16;
    out[1].continuous_rate = 1;

    out[2].fmt.rate = SB16_MAX_RATE_8;
    out[2].fmt.channels = 2;
    out[2].fmt.layout = AUDIO_CHANNEL_STEREO;
    out[2].fmt.sample_format = AUDIO_SAMPLE_U8;
    out[2].fmt.bits = 8;
    out[2].min_rate = SB16_MIN_RATE;
    out[2].max_rate = SB16_MAX_RATE_8;
    out[2].continuous_rate = 1;

    out[3].fmt.rate = SB16_MAX_RATE_8;
    out[3].fmt.channels = 1;
    out[3].fmt.layout = AUDIO_CHANNEL_MONO;
    out[3].fmt.sample_format = AUDIO_SAMPLE_U8;
    out[3].fmt.bits = 8;
    out[3].min_rate = SB16_MIN_RATE;
    out[3].max_rate = SB16_MAX_RATE_8;
    out[3].continuous_rate = 1;

    if (out_count) *out_count = 4;
    return 0;
}

static int sb16_conn_open_ex(void* priv, const audio_format_t* request, audio_format_t* actual) {
    sb16_priv_t* p = (sb16_priv_t*)priv;
    if (!p || !request || !actual) return -1;

    uint8_t is_stereo = (request->channels == 2) ? 1 : 0;
    uint8_t is_16bit  = (request->bits == 16) ? 1 : 0;

    if (request->channels != 1 && request->channels != 2) return -1;
    if (request->bits != 8 && request->bits != 16) return -1;

    p->is_stereo = is_stereo;
    p->is_16bit = is_16bit;

    sb16_halt_dma(p);
    g_sb16_api->memset(p->dma_virt, 0, SB16_DMA_BUFFER_SIZE);
    sb16_speaker_on(p);

    uint32_t normalized = sb16_normalize_rate(request->rate, is_16bit);
    if (sb16_setup_rate(p, normalized) != 0) {
        sb16_speaker_off(p);
        return -1;
    }
    p->actual_rate = normalized;

    p->submit_count = 0;
    p->done_count = 0;
    p->irq_count = 0;
    p->running = 0;

    actual->rate = p->actual_rate;
    actual->channels = is_stereo ? 2 : 1;
    actual->layout = is_stereo ? AUDIO_CHANNEL_STEREO : AUDIO_CHANNEL_MONO;
    actual->sample_format = is_16bit ? AUDIO_SAMPLE_S16 : AUDIO_SAMPLE_U8;
    actual->bits = is_16bit ? 16 : 8;
    return 0;
}

static int sb16_conn_open(void* priv, uint32_t rate, uint8_t channels, uint8_t bits) {
    audio_format_t req;
    req.rate = rate;
    req.channels = channels;
    req.layout = (channels == 2) ? AUDIO_CHANNEL_STEREO : AUDIO_CHANNEL_MONO;
    req.sample_format = (bits == 16) ? AUDIO_SAMPLE_S16 : AUDIO_SAMPLE_U8;
    req.bits = bits;
    audio_format_t actual;
    return sb16_conn_open_ex(priv, &req, &actual);
}

static int sb16_conn_submit(void* priv, const void* data, uint32_t size) {
    sb16_priv_t* p = (sb16_priv_t*)priv;
    if (!p || !data) return -1;
    if (size != SB16_PERIOD_SIZE) return -1;

    if (p->running) {
        return -1;
    }

    uint32_t slot = p->submit_count % SB16_NUM_PERIODS;
    uint8_t* dst = (uint8_t*)p->dma_virt + slot * SB16_PERIOD_SIZE;
    const uint8_t* src = (const uint8_t*)data;
    for (uint32_t i = 0; i < size; i++) dst[i] = src[i];

    uint32_t phys = p->dma_phys + slot * SB16_PERIOD_SIZE;
    uint32_t count = p->is_16bit ? (SB16_PERIOD_SIZE / 2) - 1 : SB16_PERIOD_SIZE - 1;

    uint8_t format;
    if (p->is_16bit) {
        format = p->is_stereo ? SB_DSP4_MODE_SIGN_STEREO : SB_DSP4_MODE_SIGN_MONO;
        sb16_dma_program_16(p, phys, SB16_PERIOD_SIZE, 0);
        if (sb16_dsp_write(p, SB_DSP4_OUT16) != 0) return -1;
        if (sb16_dsp_write(p, format) != 0) return -1;
        if (sb16_dsp_write(p, (uint8_t)(count & 0xFF)) != 0) return -1;
        if (sb16_dsp_write(p, (uint8_t)((count >> 8) & 0xFF)) != 0) return -1;
    } else {
        format = p->is_stereo ? SB_DSP4_MODE_UNS_STEREO : SB_DSP4_MODE_UNS_MONO;
        sb16_dma_program_8(p, phys, SB16_PERIOD_SIZE, 0);
        if (sb16_dsp_write(p, SB_DSP4_OUT8) != 0) return -1;
        if (sb16_dsp_write(p, format) != 0) return -1;
        if (sb16_dsp_write(p, (uint8_t)(count & 0xFF)) != 0) return -1;
        if (sb16_dsp_write(p, (uint8_t)((count >> 8) & 0xFF)) != 0) return -1;
    }

    p->submit_count++;

    if (sb16_trigger(p, 1) != 0) return -1;
    return 0;
}

static void sb16_conn_close(void* priv) {
    sb16_priv_t* p = (sb16_priv_t*)priv;
    if (!p) return;
    sb16_halt_dma(p);
    sb16_speaker_off(p);
}

static uint32_t sb16_conn_get_period_bytes(void* priv) {
    (void)priv;
    return SB16_PERIOD_SIZE;
}

static uint32_t sb16_conn_get_num_periods(void* priv) {
    (void)priv;
    return SB16_NUM_PERIODS;
}

static uint32_t sb16_conn_get_buffer_alignment(void* priv) {
    (void)priv;
    return SB16_DMA_ALIGN;
}

static int sb16_init(driver_module_t* mod, const driver_api_t* api) {
    (void)mod;
    g_sb16_api = api;
    api->log("[SB16] init");
    return 0;
}

static int sb16_probe(driver_module_t* mod, hw_device_t* hw) {
    if (!hw || hw->type != DEV_AUDIO_SB16 || hw->bus != BUS_ISA) return -1;
    uint16_t base = hw->isa.ports[0] ? hw->isa.ports[0] : SB16_BASE_DEFAULT;
    mod->api->outb(base + SB16_REG_DSP_RESET, 0);
    if (mod->api->inb(base + SB16_REG_DSP_STATUS) == 0xFF) return -1;
    hw->driver_data = (void*)(uint32_t)base;
    return 0;
}

static int sb16_attach(driver_module_t* mod, hw_device_t* hw, driver_connector_t* conn) {
    const driver_api_t* api = mod->api;
    if (!api) return -1;

    sb16_priv_t* p = (sb16_priv_t*)api->kmalloc(sizeof(sb16_priv_t));
    if (!p) return -1;
    api->memset(p, 0, sizeof(*p));

    p->base = (uint16_t)(uint32_t)hw->driver_data;
    if (!p->base) p->base = SB16_BASE_DEFAULT;
    p->dma8 = 1;
    p->dma16 = 5;
    p->volume = 0x80;
    p->conn = conn;

    g_sb16 = p;

    if (sb16_dsp_reset(p) != 0) {
        api->error("[SB16] reset failed");
        goto fail;
    }
    if (sb16_get_version(p) != 0) {
        api->error("[SB16] version failed");
        goto fail;
    }
    api->log("[SB16] DSP %d.%d mixer=%d",
             (int)p->version_major, (int)p->version_minor, (int)p->has_mixer);

    uint32_t raw_phys = 0;
    void* raw = api->dma_alloc(SB16_DMA_RAW_SIZE, &raw_phys);
    if (!raw) {
        api->error("[SB16] dma alloc failed");
        goto fail;
    }

    uint32_t misalign = raw_phys & (SB16_DMA_ALIGN - 1);
    uint32_t off = misalign ? (SB16_DMA_ALIGN - misalign) : 0;
    if (off + SB16_DMA_BUFFER_SIZE > SB16_DMA_RAW_SIZE) {
        api->error("[SB16] dma alignment overflow");
        api->dma_free(raw, SB16_DMA_RAW_SIZE);
        goto fail;
    }

    p->dma_raw_virt = raw;
    p->dma_raw_phys = raw_phys;
    p->dma_raw_size = SB16_DMA_RAW_SIZE;
    p->dma_virt = (void*)((uint32_t)raw + off);
    p->dma_phys = raw_phys + off;

    if (p->dma_phys & (SB16_DMA_ALIGN - 1)) {
        api->error("[SB16] dma align failed");
        goto fail_dma;
    }

    if (p->has_mixer) {
        sb16_mixer_write(p, SB_DSP4_MASTER_DEV, 0);
        sb16_mixer_write(p, SB_DSP4_PCM_DEV, 0);
    }

    if (sb16_autodetect_irq(p, api) != 0) {
        api->error("[SB16] no IRQ found");
        goto fail_dma;
    }

    sb16_dsp_reset(p);
    sb16_get_version(p);
    if (p->has_mixer) {
        uint8_t m = 0;
        switch (p->irq) {
            case 5:  m = SB_IRQSETUP_IRQ5;  break;
            case 9:  m = SB_IRQSETUP_IRQ9;  break;
            case 10: m = SB_IRQSETUP_IRQ10; break;
            case 7:  m = SB_IRQSETUP_IRQ7;  break;
        }
        sb16_mixer_write(p, SB_DSP4_IRQSETUP, m);
        sb16_mixer_write(p, SB_DSP4_DMASETUP, SB_DMASETUP_DMA1 | SB_DMASETUP_DMA5);
    }

    sb16_speaker_off(p);
    sb16_apply_volume(p);

    conn->type = DRV_TYPE_AUDIO;
    conn->name = "sb16";
    conn->device = hw;
    conn->private_data = p;
    conn->audio_query_formats = sb16_conn_query_formats;
    conn->audio_open_ex = sb16_conn_open_ex;
    conn->audio_open = sb16_conn_open;
    conn->audio_submit = sb16_conn_submit;
    conn->audio_close = sb16_conn_close;
    conn->audio_get_period_bytes = sb16_conn_get_period_bytes;
    conn->audio_get_num_periods = sb16_conn_get_num_periods;
    conn->audio_get_buffer_alignment = sb16_conn_get_buffer_alignment;
    conn->audio_set_volume = sb16_set_volume;
    conn->audio_stop = 0;

    mod->private_data = p;
    api->log("[SB16] Attached OK (IRQ %d, DMA8=%d, DMA16=%d)",
             (int)p->irq, (int)p->dma8, (int)p->dma16);
    return 0;

fail_dma:
    api->dma_free(p->dma_raw_virt, p->dma_raw_size);
fail:
    api->kfree(p);
    g_sb16 = 0;
    return -1;
}

static int sb16_detach(driver_module_t* mod) {
    if (!mod->api) return 0;
    sb16_priv_t* p = (sb16_priv_t*)mod->private_data;
    if (!p) return 0;
    sb16_halt_dma(p);
    sb16_speaker_off(p);
    if (p->irq) mod->api->irq_unregister(p->irq);
    if (p->dma_raw_virt) mod->api->dma_free(p->dma_raw_virt, p->dma_raw_size);
    mod->api->kfree(p);
    mod->private_data = 0;
    g_sb16 = 0;
    return 0;
}

static int sb16_unload(driver_module_t* mod) {
    if (mod->active) sb16_detach(mod);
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
    .vendor_id = 0xFFFF, .device_id = 0xFFFF,
    .class_code = 0xFF, .subclass = 0xFF,
    .name = "sb16", .version_str = "1.3", .author = "PozitronOS Team",
};

__attribute__((section(".drv_module"), used))
static driver_module_t driver_module = {
    .magic = DRV_MAGIC,
    .api_version_major = DRV_API_VERSION_MAJOR,
    .api_version_minor = DRV_API_VERSION_MINOR,
    .api_version_patch = DRV_API_VERSION_PATCH,
    .name = "", .version = "", .author = "",
    .type = DRV_TYPE_AUDIO,
    .vendor_id = 0xFFFF, .device_id = 0xFFFF,
    .class_code = 0xFF, .subclass = 0xFF,
    .match_any_vendor = 1, .match_any_device = 1,
    .bus = DRV_BUS_ISA,
    .match_type = DEV_AUDIO_SB16,
    .device_name = "Creative Sound Blaster 16",
    .device_description = "Creative SB16 Audio",
    .device_type = DEV_AUDIO_SB16,
    .state = DRV_STATE_LOADED, .refcount = 0, .loaded = 1, .active = 0,
    .private_data = 0,
    .init = sb16_init, .probe = sb16_probe,
    .attach = sb16_attach, .detach = sb16_detach, .unload = sb16_unload,
};

driver_module_t* driver_entry(const driver_api_t* api) {
    str_copy(driver_module.name, "sb16", 64);
    str_copy(driver_module.version, "1.3", 32);
    str_copy(driver_module.author, "PozitronOS Team", 64);
    driver_module.api = api;
    return &driver_module;
}