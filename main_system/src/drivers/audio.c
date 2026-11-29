#include "drivers/audio.h"
#include "drivers/serial.h"
#include "kernel/memory.h"
#include "lib/string.h"
#include "drivers/timer.h"
#include <stdarg.h>
#include "lib/mini_printf.h"

static audio_device_t g_audio;
static uint8_t g_audio_init_done = 0;

static void audio_zero(audio_device_t* a) {
    uint8_t* p = (uint8_t*)a;
    for (uint32_t i = 0; i < sizeof(*a); i++) p[i] = 0;
}

static inline uint32_t audio_min_u32(uint32_t a, uint32_t b) { return a < b ? a : b; }

static inline int16_t audio_clamp_s16(int32_t v) {
    if (v > 32767) return 32767;
    if (v < -32768) return -32768;
    return (int16_t)v;
}

static inline int32_t audio_sample_to_s16(const uint8_t* data, uint32_t idx,
                                          audio_sample_format_t fmt) {
    switch (fmt) {
        case AUDIO_SAMPLE_U8:  return ((int32_t)data[idx] - 128) << 8;
        case AUDIO_SAMPLE_S8:  return ((int32_t)(int8_t)data[idx]) << 8;
        case AUDIO_SAMPLE_U16: { uint16_t v; memcpy(&v, data + idx * 2, 2); return (int32_t)v - 32768; }
        case AUDIO_SAMPLE_S16: { int16_t v;  memcpy(&v, data + idx * 2, 2); return v; }
        case AUDIO_SAMPLE_U24: {
            uint32_t v = data[idx * 3] | (data[idx * 3 + 1] << 8) | (data[idx * 3 + 2] << 16);
            return (int32_t)(v >> 8) - 32768;
        }
        case AUDIO_SAMPLE_S24: {
            int32_t v = data[idx * 3] | (data[idx * 3 + 1] << 8) | (data[idx * 3 + 2] << 16);
            if (v & 0x800000) v |= 0xFF000000;
            return v >> 8;
        }
        case AUDIO_SAMPLE_U32: { uint32_t v; memcpy(&v, data + idx * 4, 4); return (int32_t)(v >> 16) - 32768; }
        case AUDIO_SAMPLE_S32: { int32_t v;  memcpy(&v, data + idx * 4, 4); return v >> 16; }
        case AUDIO_SAMPLE_F32: { float f;    memcpy(&f, data + idx * 4, 4); return audio_clamp_s16((int32_t)(f * 32767.0f)); }
        default: return 0;
    }
}

static inline void audio_write_s16(uint8_t* out, uint32_t idx, int16_t v,
                                   audio_sample_format_t fmt) {
    switch (fmt) {
        case AUDIO_SAMPLE_U8: out[idx] = (uint8_t)(((int32_t)v >> 8) + 128); break;
        case AUDIO_SAMPLE_S8: out[idx] = (uint8_t)(int8_t)(v >> 8); break;
        case AUDIO_SAMPLE_U16: { uint16_t u = (uint16_t)((int32_t)v + 32768); memcpy(out + idx * 2, &u, 2); break; }
        case AUDIO_SAMPLE_S16: memcpy(out + idx * 2, &v, 2); break;
        case AUDIO_SAMPLE_U24: {
            uint32_t u = ((uint32_t)((int32_t)v + 32768)) << 8;
            out[idx * 3] = (uint8_t)u; out[idx * 3 + 1] = (uint8_t)(u >> 8); out[idx * 3 + 2] = (uint8_t)(u >> 16);
            break;
        }
        case AUDIO_SAMPLE_S24: {
            int32_t s = (int32_t)v << 8;
            out[idx * 3] = (uint8_t)s; out[idx * 3 + 1] = (uint8_t)(s >> 8); out[idx * 3 + 2] = (uint8_t)(s >> 16);
            break;
        }
        case AUDIO_SAMPLE_U32: { uint32_t u = ((uint32_t)((int32_t)v + 32768)) << 16; memcpy(out + idx * 4, &u, 4); break; }
        case AUDIO_SAMPLE_S32: { int32_t s = (int32_t)v << 16; memcpy(out + idx * 4, &s, 4); break; }
        case AUDIO_SAMPLE_F32: { float f = (float)v / 32767.0f; memcpy(out + idx * 4, &f, 4); break; }
        default: break;
    }
}

static inline uint32_t audio_bytes_per_sample(audio_sample_format_t fmt) {
    switch (fmt) {
        case AUDIO_SAMPLE_U8: case AUDIO_SAMPLE_S8: return 1;
        case AUDIO_SAMPLE_U16: case AUDIO_SAMPLE_S16: return 2;
        case AUDIO_SAMPLE_U24: case AUDIO_SAMPLE_S24: return 3;
        case AUDIO_SAMPLE_U32: case AUDIO_SAMPLE_S32: case AUDIO_SAMPLE_F32: return 4;
        default: return 2;
    }
}

/* Сколько HW-фреймов в одном HW-периоде */
static inline uint32_t audio_hw_frames_per_period(void) {
    uint32_t hw_bps = audio_bytes_per_sample(g_audio.hw_format.sample_format);
    uint32_t hw_frame = g_audio.hw_format.channels * hw_bps;
    if (hw_frame == 0) return 0;
    return g_audio.period_bytes / hw_frame;
}

/* Сколько USER-байт одного стрима нужно для одного HW-периода */
static inline uint32_t audio_stream_bytes_per_period(struct audio_stream* s) {
    if (s->rate == 0 || s->channels == 0) return 0;
    uint32_t hw_rate = g_audio.hw_format.rate ? g_audio.hw_format.rate : 1;
    uint32_t hw_frames = audio_hw_frames_per_period();
    if (hw_frames == 0) return 0;

    /* src_frames = round(hw_frames * s->rate / hw_rate), минимум 1 */
    uint32_t src_frames = (hw_frames * s->rate + hw_rate - 1) / hw_rate;
    if (src_frames == 0) src_frames = 1;

    uint32_t bps = audio_bytes_per_sample(s->sample_format);
    uint32_t bytes = src_frames * s->channels * bps;
    if (bytes == 0) bytes = 1;
    return bytes;
}

uint32_t audio_get_min_period(int handle) {
    if (g_audio.magic != AUDIO_MAGIC) return 0;
    if (handle < 0 || handle >= AUDIO_MAX_STREAMS) return 0;
    struct audio_stream* s = &g_audio.streams[handle];
    if (!s->in_use) return 0;
    return audio_stream_bytes_per_period(s);
}

void audio_init(void) {
    if (g_audio_init_done) return;
    audio_zero(&g_audio);
    g_audio.volume = 0x80;
    g_audio.active_stream = 0xFF;
    g_audio_init_done = 1;
    serial_puts("[AUDIO] Subsystem initialized\n");
}

int audio_is_available(void) { return (g_audio.magic == AUDIO_MAGIC) ? 1 : 0; }

static void audio_period_done_cb(void* priv) { (void)priv; audio_period_done(); }

static int audio_validate_connector(driver_connector_t* conn) {
    if (!conn) return -1;
    if (!conn->audio_submit) return -1;
    if (!conn->audio_close) return -1;
    if (!conn->audio_get_period_bytes) return -1;
    if (!conn->audio_get_num_periods) return -1;
    if (!conn->audio_open && !conn->audio_open_ex) return -1;
    return 0;
}

static int audio_mixer_can_accept(const audio_format_t* req) {
    if (!req) return 0;
    if (req->channels != 1 && req->channels != 2) return 0;
    if (req->rate < 4000 || req->rate > 192000) return 0;
    switch (req->sample_format) {
        case AUDIO_SAMPLE_U8:
        case AUDIO_SAMPLE_S8:
        case AUDIO_SAMPLE_U16:
        case AUDIO_SAMPLE_S16:
            return 1;
        default:
            return 0;
    }
}

static int audio_hw_output_format(driver_connector_t* conn, audio_format_t* out) {
    audio_format_capability_t caps[16];
    uint32_t count = 0;
    uint32_t max = sizeof(caps) / sizeof(caps[0]);

    if (conn->audio_query_formats) {
        if (conn->audio_query_formats(conn->private_data, caps, max, &count) != 0) return -1;
        if (count == 0) return -1;
        *out = caps[0].fmt;
    } else {
        out->rate = 44100;
        out->channels = 2;
        out->layout = AUDIO_CHANNEL_STEREO;
        out->sample_format = AUDIO_SAMPLE_S16;
        out->bits = 16;
    }

    out->rate = 44100;
    return 0;
}

int audio_register_device(driver_connector_t* conn) {
    if (audio_validate_connector(conn) != 0) {
        serial_puts("[AUDIO] Connector invalid or missing callbacks\n");
        return -1;
    }
    if (g_audio.magic == AUDIO_MAGIC) {
        serial_puts("[AUDIO] Device already registered\n");
        return -1;
    }

    uint32_t period_bytes = conn->audio_get_period_bytes(conn->private_data);
    uint32_t num_periods  = conn->audio_get_num_periods(conn->private_data);
    if (period_bytes == 0 || num_periods < 2 || period_bytes > 8192) {
        serial_puts("[AUDIO] Invalid period config\n");
        return -1;
    }

    audio_format_t hw_fmt;
    if (audio_hw_output_format(conn, &hw_fmt) != 0) {
        serial_puts("[AUDIO] Cannot determine HW output format\n");
        return -1;
    }

    uint32_t ring_size = period_bytes * num_periods;

    g_audio.magic = AUDIO_MAGIC;
    g_audio.conn = conn;
    g_audio.priv = conn->private_data;
    g_audio.period_bytes = period_bytes;
    g_audio.num_periods = num_periods;
    g_audio.ring_size = ring_size;
    g_audio.hw_format = hw_fmt;
    g_audio.buffer_alignment = conn->audio_get_buffer_alignment
        ? conn->audio_get_buffer_alignment(conn->private_data) : 4;
    g_audio.device_periods_ready = 0;
    g_audio.device_periods_free = num_periods;
    g_audio.mix_pending = 0;

    g_audio.mix_buf = (uint8_t*)kmalloc_aligned(period_bytes, 64);
    if (!g_audio.mix_buf) {
        serial_puts("[AUDIO] Cannot allocate mix buffer\n");
        audio_zero(&g_audio);
        return -1;
    }
    memset(g_audio.mix_buf, 0, period_bytes);

    for (int i = 0; i < AUDIO_MAX_STREAMS; i++) {
        g_audio.streams[i].in_use = 0;
        g_audio.streams[i].ring = 0;
        g_audio.streams[i].waiting_task = 0;
    }

    conn->audio_period_done = audio_period_done_cb;

    if (conn->audio_set_volume) conn->audio_set_volume(g_audio.volume);

    serial_puts("[AUDIO] Device registered (");
    serial_puts_num(period_bytes); serial_puts(" x "); serial_puts_num(num_periods);
    serial_puts("), hw="); serial_puts_num(hw_fmt.rate);
    serial_puts(" Hz ch="); serial_puts_num(hw_fmt.channels);
    serial_puts(" bits="); serial_puts_num(hw_fmt.bits);
    serial_puts(" fmt="); serial_puts_num((uint32_t)hw_fmt.sample_format);
    serial_puts(" hw_frames/period=");
    serial_puts_num(audio_hw_frames_per_period());
    serial_puts("\n");

    return 0;
}

static void audio_free_stream(struct audio_stream* s) {
    if (s->ring) { kfree(s->ring); s->ring = 0; }
    s->in_use = 0;
    s->running = 0;
    s->owner_pid = 0;
    s->ring_rd = 0;
    s->ring_wr = 0;
    s->periods_ready = 0;
    s->periods_free = 0;
    s->resample_pos = 0;
    s->resample_step = 0;
    s->waiting_task = 0;
}

int audio_unregister_device(driver_connector_t* conn) {
    if (!conn || g_audio.magic != AUDIO_MAGIC) return -1;
    if (g_audio.conn != conn) return -1;

    for (int i = 0; i < AUDIO_MAX_STREAMS; i++) {
        if (g_audio.streams[i].in_use) audio_free_stream(&g_audio.streams[i]);
    }

    if (g_audio.mix_buf) { kfree_aligned(g_audio.mix_buf); g_audio.mix_buf = 0; }

    conn->audio_period_done = 0;
    audio_zero(&g_audio);
    g_audio.volume = 0x80;
    g_audio.active_stream = 0xFF;
    return 0;
}

static int audio_alloc_handle(uint32_t pid) {
    for (int i = 0; i < AUDIO_MAX_STREAMS; i++) {
        if (!g_audio.streams[i].in_use) {
            struct audio_stream* s = &g_audio.streams[i];
            uint8_t* ring = (uint8_t*)kmalloc(g_audio.ring_size);
            if (!ring) return -1;
            memset(ring, 0, g_audio.ring_size);

            s->in_use = 1;
            s->running = 0;
            s->owner_pid = pid;
            s->ring = ring;
            s->ring_rd = 0;
            s->ring_wr = 0;
            s->periods_ready = 0;
            s->periods_free = g_audio.num_periods;
            s->resample_pos = 0;
            s->resample_step = 0;
            s->waiting_task = 0;
            s->stream_volume = 0x80;
            return i;
        }
    }
    return -1;
}

static void audio_update_resample(struct audio_stream* s) {
    uint32_t hw_rate = g_audio.hw_format.rate;
    if (s->rate == 0 || hw_rate == 0) { s->resample_step = 0x10000; return; }
    s->resample_step = (uint32_t)(((uint64_t)s->rate << 16) / hw_rate);
}

int audio_open_ex(uint32_t rate, uint8_t channels, uint8_t bits, audio_format_t* actual_out) {
    if (g_audio.magic != AUDIO_MAGIC) return -1;
    if (!actual_out) return -1;

    audio_format_t req;
    req.rate = rate;
    req.channels = channels;
    req.layout = (channels == 2) ? AUDIO_CHANNEL_STEREO : AUDIO_CHANNEL_MONO;
    req.sample_format = (bits == 16) ? AUDIO_SAMPLE_S16 : AUDIO_SAMPLE_U8;
    req.bits = bits;

    if (!audio_mixer_can_accept(&req)) {
        serial_puts("[AUDIO] Format not supported by mixer\n");
        return -2;
    }

    task_t* task = task_get_current();
    uint32_t pid = task ? task->id : 0;

    int h = audio_alloc_handle(pid);
    if (h < 0) return -4;

    struct audio_stream* s = &g_audio.streams[h];
    s->rate = req.rate;
    s->channels = req.channels;
    s->bits = req.bits;
    s->sample_format = req.sample_format;
    s->layout = req.layout;
    audio_update_resample(s);

    if (g_audio.active_stream == 0xFF) {
        audio_format_t hw_actual;
        int open_ok = -1;
        if (g_audio.conn->audio_open_ex) {
            open_ok = g_audio.conn->audio_open_ex(g_audio.priv, &g_audio.hw_format, &hw_actual);
        } else if (g_audio.conn->audio_open) {
            open_ok = g_audio.conn->audio_open(g_audio.priv,
                                               g_audio.hw_format.rate,
                                               g_audio.hw_format.channels,
                                               g_audio.hw_format.bits);
        }
        if (open_ok != 0) {
            audio_free_stream(s);
            return -5;
        }
        g_audio.active_stream = (uint8_t)h;

        g_audio.device_periods_ready = 0;
        g_audio.device_periods_free = g_audio.num_periods;
    }

    *actual_out = req;

    serial_puts("[AUDIO] Stream ");
    serial_puts_num(h);
    serial_puts(" opened by PID ");
    serial_puts_num(pid);
    serial_puts(": ");
    serial_puts_num(rate);
    serial_puts(" Hz, ch=");
    serial_puts_num(channels);
    serial_puts(" bits=");
    serial_puts_num(bits);
    serial_puts(" (src_bytes/period=");
    serial_puts_num(audio_stream_bytes_per_period(s));
    serial_puts(")\n");

    return h;
}

int audio_open(uint32_t rate, uint8_t channels, uint8_t bits) {
    audio_format_t actual;
    return audio_open_ex(rate, channels, bits, &actual);
}

/* Читаем из ring ровно N user-байт с кольцевым переходом */
static void audio_read_stream_bytes(struct audio_stream* s, uint8_t* out, uint32_t bytes) {
    if (bytes == 0) return;
    uint32_t ring_size = g_audio.ring_size;
    uint32_t pos = s->ring_rd % ring_size;
    uint32_t first = ring_size - pos;
    if (first > bytes) first = bytes;

    for (uint32_t i = 0; i < first; i++) out[i] = s->ring[pos + i];
    if (bytes > first) {
        uint32_t rest = bytes - first;
        for (uint32_t i = 0; i < rest; i++) out[first + i] = s->ring[i];
    }
}

static void audio_mix_stream_into(struct audio_stream* s, const uint8_t* src,
                                  uint32_t src_frames) {
    audio_format_t* hw = &g_audio.hw_format;

    uint32_t hw_bps   = audio_bytes_per_sample(hw->sample_format);
    uint32_t hw_frame = hw->channels * hw_bps;
    if (hw_frame == 0) return;
    uint32_t hw_frames = g_audio.period_bytes / hw_frame;

    if (src_frames == 0) src_frames = 1;

    uint32_t step = s->resample_step ? s->resample_step : 0x10000;
    uint32_t pos = s->resample_pos;

    int32_t vol = s->stream_volume;
    int32_t vol_mul = (int32_t)((uint32_t)g_audio.volume * (uint32_t)vol) / 255;

    uint32_t src_bps = audio_bytes_per_sample(s->sample_format);
    (void)src_bps;

    for (uint32_t f = 0; f < hw_frames; f++) {
        uint32_t src_idx = pos >> 16;
        uint32_t frac    = pos & 0xFFFF;

        if (src_idx >= src_frames) { src_idx = src_frames - 1; frac = 0; }

        int32_t l0 = 0, r0 = 0, l1 = 0, r1 = 0;
        uint32_t base0 = src_idx * s->channels;
        if (s->channels == 1) {
            l0 = audio_sample_to_s16(src, base0, s->sample_format); r0 = l0;
        } else {
            l0 = audio_sample_to_s16(src, base0, s->sample_format);
            r0 = audio_sample_to_s16(src, base0 + 1, s->sample_format);
        }

        if (src_idx + 1 < src_frames) {
            uint32_t base1 = (src_idx + 1) * s->channels;
            if (s->channels == 1) {
                l1 = audio_sample_to_s16(src, base1, s->sample_format); r1 = l1;
            } else {
                l1 = audio_sample_to_s16(src, base1, s->sample_format);
                r1 = audio_sample_to_s16(src, base1 + 1, s->sample_format);
            }
        } else {
            l1 = l0; r1 = r0;
        }

        int32_t l = l0 + (int32_t)(((int64_t)(l1 - l0) * (int32_t)frac) >> 16);
        int32_t r = r0 + (int32_t)(((int64_t)(r1 - r0) * (int32_t)frac) >> 16);

        if (hw->channels == 1) { l = (l + r) / 2; r = l; }

        int32_t out_l = (l * vol_mul) / 255;
        int32_t out_r = (r * vol_mul) / 255;

        for (uint32_t ch = 0; ch < hw->channels && ch < 2; ch++) {
            uint32_t hw_sample_idx = f * hw->channels + ch;
            int32_t cur = audio_sample_to_s16(g_audio.mix_buf, hw_sample_idx, hw->sample_format);
            int32_t add = (ch == 0) ? out_l : out_r;
            int32_t sum = cur + add;
            int16_t clipped = audio_clamp_s16(sum);
            audio_write_s16(g_audio.mix_buf, hw_sample_idx, clipped, hw->sample_format);
        }

        pos += step;
    }

    /* Сколько именно исходных фреймов реально "съели" — pos >> 16 */
    uint32_t consumed = pos >> 16;
    if (consumed > src_frames) consumed = src_frames;
    s->resample_pos = pos - (consumed << 16);
    /* Возвращаем остаток, если pos ушёл за границу */
    (void)consumed;
}

static void audio_mix_period(void) {
    memset(g_audio.mix_buf, 0, g_audio.period_bytes);

    static uint8_t tmp[8192];

    for (int i = 0; i < AUDIO_MAX_STREAMS; i++) {
        struct audio_stream* s = &g_audio.streams[i];
        if (!s->in_use) continue;
        if (s->periods_ready == 0) continue;

        uint32_t src_bytes = audio_stream_bytes_per_period(s);
        if (src_bytes > sizeof(tmp)) src_bytes = sizeof(tmp);
        if (src_bytes == 0) { s->periods_ready--; s->periods_free++; continue; }

        /* Предел: сколько у нас реально записано в ring */
        uint32_t used = s->ring_wr - s->ring_rd;
        if (src_bytes > used) src_bytes = used;
        if (src_bytes == 0) { s->periods_ready--; s->periods_free++; continue; }

        audio_read_stream_bytes(s, tmp, src_bytes);

        uint32_t src_bps = audio_bytes_per_sample(s->sample_format);
        uint32_t src_frame_bytes = s->channels * src_bps;
        uint32_t src_frames = src_frame_bytes ? (src_bytes / src_frame_bytes) : 0;

        audio_mix_stream_into(s, tmp, src_frames);

        s->ring_rd += src_bytes;
        s->periods_ready--;
        s->periods_free++;
    }
}

static int audio_device_has_any_ready(void) {
    for (int i = 0; i < AUDIO_MAX_STREAMS; i++) {
        struct audio_stream* s = &g_audio.streams[i];
        if (s->in_use && s->periods_ready > 0) return 1;
    }
    return 0;
}

void audio_mixer_poll(void) {
    if (g_audio.magic != AUDIO_MAGIC) return;

    while (g_audio.device_periods_free > 0 && audio_device_has_any_ready()) {
        audio_mix_period();

        if (g_audio.conn->audio_submit(g_audio.priv, g_audio.mix_buf, g_audio.period_bytes) != 0) break;

        g_audio.device_periods_ready++;
        g_audio.device_periods_free--;

        for (int i = 0; i < AUDIO_MAX_STREAMS; i++) {
            struct audio_stream* s = &g_audio.streams[i];
            if (s->in_use && s->waiting_task && s->waiting_task->state == TASK_STATE_SLEEPING) {
                if (s->periods_free > 0) { task_wakeup(s->waiting_task); s->waiting_task = 0; }
            }
        }
    }

    g_audio.mix_pending = 0;
}

static void audio_try_wakeup(struct audio_stream* s) {
    if (s->waiting_task && s->waiting_task->state == TASK_STATE_SLEEPING) {
        task_wakeup(s->waiting_task);
        s->waiting_task = 0;
    }
}

int audio_write(int handle, const void* data, uint32_t size) {
    if (g_audio.magic != AUDIO_MAGIC) return -1;
    if (handle < 0 || handle >= AUDIO_MAX_STREAMS) return -1;

    struct audio_stream* s = &g_audio.streams[handle];
    if (!s->in_use) return -1;
    if (!data || size == 0) return 0;

    task_t* task = task_get_current();
    uint32_t pid = task ? task->id : 0;
    if (pid != s->owner_pid) return -2;

    uint32_t ring_size = g_audio.ring_size;
    uint8_t* src = (uint8_t*)data;
    uint32_t remaining = size;
    uint32_t total_written = 0;

    uint32_t src_bytes_per_period = audio_stream_bytes_per_period(s);
    if (src_bytes_per_period == 0) src_bytes_per_period = 1;

    while (remaining > 0) {
        /* Правильно считаем used с учётом возможного переполнения кольца */
        uint32_t wr = s->ring_wr % ring_size;
        uint32_t rd = s->ring_rd % ring_size;
        uint32_t used = (s->ring_wr >= s->ring_rd)
                        ? (s->ring_wr - s->ring_rd)
                        : (ring_size - s->ring_rd + s->ring_wr);
        if (used > ring_size) used = ring_size;

        uint32_t avail = ring_size - used;

        if (avail == 0) {
            s->waiting_task = task;
            task->sleep_ticks = 1;
            task->state = TASK_STATE_SLEEPING;
            asm volatile("int $0x20");
            task = task_get_current();
            if (!s->in_use) return -1;
            continue;
        }

        uint32_t chunk = audio_min_u32(remaining, avail);
        uint32_t first = ring_size - wr;
        if (first > chunk) first = chunk;

        for (uint32_t i = 0; i < first; i++) s->ring[wr + i] = src[i];
        if (chunk > first) {
            for (uint32_t i = 0; i < chunk - first; i++) s->ring[i] = src[first + i];
        }

        s->ring_wr += chunk;
        src += chunk;
        remaining -= chunk;
        total_written += chunk;

        /* Пересчитываем сколько периодов готово в USER-БАЙТАХ */
        uint32_t used_now = s->ring_wr - s->ring_rd;
        uint32_t ready_periods = used_now / src_bytes_per_period;
        if (ready_periods > g_audio.num_periods) ready_periods = g_audio.num_periods;

        if (ready_periods > s->periods_ready) {
            s->periods_ready = ready_periods;
        }
        if (s->periods_ready <= g_audio.num_periods) {
            s->periods_free = g_audio.num_periods - s->periods_ready;
        } else {
            s->periods_free = 0;
        }
    }

    return (int)total_written;
}

int audio_get_free(int handle) {
    if (g_audio.magic != AUDIO_MAGIC) return -1;
    if (handle < 0 || handle >= AUDIO_MAX_STREAMS) return -1;

    struct audio_stream* s = &g_audio.streams[handle];
    if (!s->in_use) return -1;

    task_t* task = task_get_current();
    uint32_t pid = task ? task->id : 0;
    if (pid != s->owner_pid) return -2;

    uint32_t ring_size = g_audio.ring_size;
    uint32_t used = (s->ring_wr >= s->ring_rd)
                    ? (s->ring_wr - s->ring_rd)
                    : (ring_size - s->ring_rd + s->ring_wr);
    if (used >= ring_size) return 0;
    return (int)(ring_size - used);
}

void audio_period_done(void) {
    if (g_audio.magic != AUDIO_MAGIC) return;
    if (g_audio.device_periods_ready > 0) g_audio.device_periods_ready--;
    if (g_audio.device_periods_free < g_audio.num_periods) g_audio.device_periods_free++;
    g_audio.mix_pending = 1;

    /* Разбудить все ожидающие задачи — mixer точно готов принять ещё данные */
    for (int i = 0; i < AUDIO_MAX_STREAMS; i++) {
        struct audio_stream* s = &g_audio.streams[i];
        if (s->in_use && s->waiting_task && s->waiting_task->state == TASK_STATE_SLEEPING) {
            if (s->periods_free > 0) { task_wakeup(s->waiting_task); s->waiting_task = 0; }
        }
    }
}

static void audio_do_close(int handle) {
    if (handle < 0 || handle >= AUDIO_MAX_STREAMS) return;
    struct audio_stream* s = &g_audio.streams[handle];
    if (!s->in_use) return;

    audio_try_wakeup(s);
    audio_free_stream(s);

    int any_left = 0;
    for (int i = 0; i < AUDIO_MAX_STREAMS; i++) {
        if (g_audio.streams[i].in_use) { any_left = 1; break; }
    }

    if (!any_left && g_audio.active_stream != 0xFF) {
        if (g_audio.conn->audio_close) g_audio.conn->audio_close(g_audio.priv);
        g_audio.active_stream = 0xFF;

        g_audio.device_periods_ready = 0;
        g_audio.device_periods_free = g_audio.num_periods;
    }

    serial_puts("[AUDIO] Stream "); serial_puts_num(handle); serial_puts(" closed\n");
}

int audio_close(int handle) {
    if (g_audio.magic != AUDIO_MAGIC) return -1;
    if (handle < 0 || handle >= AUDIO_MAX_STREAMS) return -1;

    struct audio_stream* s = &g_audio.streams[handle];
    if (!s->in_use) return -1;

    task_t* task = task_get_current();
    uint32_t pid = task ? task->id : 0;
    if (pid != s->owner_pid) return -2;

    audio_do_close(handle);
    return 0;
}

void audio_close_for_pid(uint32_t pid) {
    if (g_audio.magic != AUDIO_MAGIC) return;

    for (int i = 0; i < AUDIO_MAX_STREAMS; i++) {
        if (g_audio.streams[i].in_use && g_audio.streams[i].owner_pid == pid) {
            serial_puts("[AUDIO] Force-closing stream "); serial_puts_num(i);
            serial_puts(" owned by dead PID "); serial_puts_num(pid); serial_puts("\n");
            audio_do_close(i);
        }
    }
}

int audio_set_stream_volume(int handle, uint8_t vol) {
    if (g_audio.magic != AUDIO_MAGIC) return -1;
    if (handle < 0 || handle >= AUDIO_MAX_STREAMS) return -1;
    struct audio_stream* s = &g_audio.streams[handle];
    if (!s->in_use) return -1;
    task_t* task = task_get_current();
    uint32_t pid = task ? task->id : 0;
    if (pid != s->owner_pid) return -2;
    s->stream_volume = vol;
    return 0;
}

int audio_get_stream_volume(int handle) {
    if (g_audio.magic != AUDIO_MAGIC) return -1;
    if (handle < 0 || handle >= AUDIO_MAX_STREAMS) return -1;
    if (!g_audio.streams[handle].in_use) return -1;
    return g_audio.streams[handle].stream_volume;
}

void audio_set_master_volume(uint8_t vol) {
    if (g_audio.magic != AUDIO_MAGIC) return;
    g_audio.volume = vol;
    if (g_audio.conn && g_audio.conn->audio_set_volume) g_audio.conn->audio_set_volume(vol);
}

uint8_t audio_get_master_volume(void) {
    if (g_audio.magic != AUDIO_MAGIC) return 0;
    return g_audio.volume;
}