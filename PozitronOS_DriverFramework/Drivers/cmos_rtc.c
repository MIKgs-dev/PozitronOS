#include <kernel/drivermgr.h>

#define CMOS_ADDR_PORT  0x70
#define CMOS_DATA_PORT  0x71

#define RTC_SECONDS     0x00
#define RTC_MINUTES     0x02
#define RTC_HOURS       0x04
#define RTC_WEEKDAY     0x06
#define RTC_DAY         0x07
#define RTC_MONTH       0x08
#define RTC_YEAR        0x09
#define RTC_CENTURY     0x32
#define RTC_STATUS_A    0x0A
#define RTC_STATUS_B    0x0B

#define RTC_UIP         0x80
#define RTC_DM          0x04
#define RTC_HM          0x02

static driver_module_t*    g_cmos_mod  = 0;
static driver_connector_t* g_cmos_conn = 0;
static void*               g_cmos_priv = 0;

static uint8_t cmos_read(driver_module_t* mod, uint8_t reg) {
    mod->api->outb(CMOS_ADDR_PORT, reg | 0x80);
    return mod->api->inb(CMOS_DATA_PORT);
}

static void cmos_write(driver_module_t* mod, uint8_t reg, uint8_t val) {
    mod->api->outb(CMOS_ADDR_PORT, reg | 0x80);
    mod->api->outb(CMOS_DATA_PORT, val);
}

static uint8_t bcd_to_bin(uint8_t b) { return (b & 0x0F) + ((b >> 4) * 10); }
static uint8_t bin_to_bcd(uint8_t b) { return ((b / 10) << 4) | (b % 10); }

typedef struct {
    int      has_century;
    uint32_t read_count;
} cmos_rtc_priv_t;

static int rtc_read_impl(void* priv_v, rtc_time_t* out) {
    cmos_rtc_priv_t* priv = (cmos_rtc_priv_t*)priv_v;
    driver_module_t* mod = g_cmos_mod;
    if (!mod || !out) return -1;

    uint8_t sec1, sec2, min, hour, day, mon, yr, wd;
    uint8_t century = 0;

    for (int attempt = 0; attempt < 10; attempt++) {
        sec1 = cmos_read(mod, RTC_SECONDS);

        if (cmos_read(mod, RTC_STATUS_A) & RTC_UIP) {
            mod->api->sleep_ms(1);
            continue;
        }

        min  = cmos_read(mod, RTC_MINUTES);
        hour = cmos_read(mod, RTC_HOURS);
        day  = cmos_read(mod, RTC_DAY);
        mon  = cmos_read(mod, RTC_MONTH);
        yr   = cmos_read(mod, RTC_YEAR);
        wd   = cmos_read(mod, RTC_WEEKDAY);
        if (priv && priv->has_century) {
            century = cmos_read(mod, RTC_CENTURY);
        }
        sec2 = cmos_read(mod, RTC_SECONDS);

        if (sec1 != sec2) continue;
        if (cmos_read(mod, RTC_STATUS_A) & RTC_UIP) continue;

        goto ok;
    }
    return -1;

ok:;
    uint8_t status_b = cmos_read(mod, RTC_STATUS_B);
    uint8_t dm = (status_b & RTC_DM) ? 1 : 0;
    uint8_t hm = (status_b & RTC_HM) ? 1 : 0;
    uint8_t is_pm = 0;

    if (!dm) {
        sec1 = bcd_to_bin(sec1);
        min  = bcd_to_bin(min);
        if (!hm) {
            is_pm = (hour & 0x80) ? 1 : 0;
            hour &= 0x7F;
        }
        hour = bcd_to_bin(hour);
        day  = bcd_to_bin(day);
        mon  = bcd_to_bin(mon);
        yr   = bcd_to_bin(yr);
        if (priv && priv->has_century) century = bcd_to_bin(century);
    } else {
        if (!hm) {
            is_pm = (hour & 0x80) ? 1 : 0;
            hour &= 0x7F;
        }
    }

    if (!hm) {
        if (is_pm && hour < 12) hour += 12;
        if (!is_pm && hour == 12) hour = 0;
    }

    uint16_t full_year;
    if (priv && priv->has_century && century > 0) {
        full_year = (uint16_t)(century * 100 + yr);
    } else {
        full_year = (uint16_t)(yr < 70 ? 2000 + yr : 1900 + yr);
    }

    out->seconds = sec1;
    out->minutes = min;
    out->hours   = hour;
    out->day     = day;
    out->month   = mon;
    out->year    = full_year;
    out->weekday = wd & 0x07;
    out->valid   = 1;
    if (priv) priv->read_count++;
    return 0;
}

static int rtc_write_impl(void* priv_v, const rtc_time_t* in) {
    cmos_rtc_priv_t* priv = (cmos_rtc_priv_t*)priv_v;
    driver_module_t* mod = g_cmos_mod;
    if (!mod || !in) return -1;

    uint8_t status_b = cmos_read(mod, RTC_STATUS_B);
    uint8_t dm = (status_b & RTC_DM) ? 1 : 0;
    uint8_t hm = (status_b & RTC_HM) ? 1 : 0;

    cmos_write(mod, RTC_STATUS_B, status_b | 0x80);

    uint8_t s  = in->seconds;
    uint8_t mi = in->minutes;
    uint8_t h  = in->hours;
    uint8_t d  = in->day;
    uint8_t mo = in->month;
    uint16_t y = in->year;
    uint8_t wd = in->weekday & 0x07;

    uint8_t yr2 = (uint8_t)(y % 100);
    uint8_t century = (uint8_t)(y / 100);

    if (!dm) {
        s  = bin_to_bcd(s);
        mi = bin_to_bcd(mi);
        if (!hm) {
            uint8_t h12 = h % 12;
            if (h12 == 0) h12 = 12;
            if (h >= 12) h12 |= 0x80;
            h = bin_to_bcd(h12);
        } else {
            h = bin_to_bcd(h);
        }
        d  = bin_to_bcd(d);
        mo = bin_to_bcd(mo);
        yr2 = bin_to_bcd(yr2);
        if (priv && priv->has_century) century = bin_to_bcd(century);
    } else {
        if (!hm) {
            uint8_t h12 = h % 12;
            if (h12 == 0) h12 = 12;
            if (h >= 12) h12 |= 0x80;
            h = h12;
        }
    }

    cmos_write(mod, RTC_SECONDS, s);
    cmos_write(mod, RTC_MINUTES, mi);
    cmos_write(mod, RTC_HOURS,   h);
    cmos_write(mod, RTC_WEEKDAY, wd);
    cmos_write(mod, RTC_DAY,     d);
    cmos_write(mod, RTC_MONTH,   mo);
    cmos_write(mod, RTC_YEAR,    yr2);
    if (priv && priv->has_century) {
        cmos_write(mod, RTC_CENTURY, century);
    }

    cmos_write(mod, RTC_STATUS_B, status_b & ~0x80);
    return 0;
}

static int cmos_init(driver_module_t* mod, const driver_api_t* api) {
    (void)mod; (void)api;
    return 0;
}

static int cmos_probe(driver_module_t* mod, hw_device_t* hw) {
    if (!hw) return -1;
    if (hw->type != DEV_RTC) return -1;

    mod->api->outb(CMOS_ADDR_PORT, RTC_STATUS_B | 0x80);
    uint8_t sb = mod->api->inb(CMOS_DATA_PORT);
    if (sb == 0xFF) return -1;

    return 0;
}

static int cmos_attach(driver_module_t* mod, hw_device_t* hw, driver_connector_t* conn) {
    const driver_api_t* api = mod->api;

    cmos_rtc_priv_t* priv = (cmos_rtc_priv_t*)api->kmalloc(sizeof(cmos_rtc_priv_t));
    if (!priv) return -1;
    api->memset(priv, 0, sizeof(*priv));

    uint8_t cb = cmos_read(mod, RTC_CENTURY);
    if (cb != 0xFF && (cb & 0xF0) <= 0x90 && (cb & 0x0F) <= 0x09) {
        priv->has_century = 1;
    } else {
        priv->has_century = 0;
    }

    g_cmos_mod  = mod;
    g_cmos_conn = conn;
    g_cmos_priv = priv;

    conn->type = DRV_TYPE_RTC;
    conn->name = "cmos_rtc";
    conn->device = hw;
    conn->private_data = priv;

    if (api->time_register(conn, rtc_read_impl, rtc_write_impl, priv) != 0) {
        api->error("[CMOS] time_register failed (already taken?)");
        api->kfree(priv);
        g_cmos_mod = 0; g_cmos_conn = 0; g_cmos_priv = 0;
        return -1;
    }

    mod->private_data = priv;

    rtc_time_t t;
    if (rtc_read_impl(priv, &t) == 0) {
        char buf[64];
        char* p = buf;
        #define PUT2(v) do { \
            *p++ = '0' + ((v) / 10) % 10; \
            *p++ = '0' + ((v) % 10); \
        } while (0)
        #define PUT4(v) do { \
            *p++ = '0' + ((v) / 1000) % 10; \
            *p++ = '0' + ((v) / 100) % 10; \
            *p++ = '0' + ((v) / 10) % 10; \
            *p++ = '0' + ((v) % 10); \
        } while (0)

        PUT4(t.year); *p++ = '-';
        PUT2(t.month); *p++ = '-';
        PUT2(t.day);   *p++ = ' ';
        PUT2(t.hours); *p++ = ':';
        PUT2(t.minutes); *p++ = ':';
        PUT2(t.seconds);
        *p = 0;

        api->log("[CMOS] %s (century=%d)", buf, priv->has_century);

        #undef PUT2
        #undef PUT4
    } else {
        api->log("[CMOS] attached, but first read failed");
    }
    return 0;
}

static int cmos_detach(driver_module_t* mod) {
    if (mod->private_data) {
        mod->api->kfree(mod->private_data);
        mod->private_data = 0;
    }
    g_cmos_mod = 0; g_cmos_conn = 0; g_cmos_priv = 0;
    return 0;
}

static int cmos_unload(driver_module_t* mod) {
    if (mod->active) cmos_detach(mod);
    return 0;
}

static void str_copy(char* dst, const char* src, int max_len) {
    int i;
    for (i = 0; i < max_len - 1 && src[i]; i++) dst[i] = src[i];
    dst[i] = 0;
}

__attribute__((section(".drv_meta"), used))
static const struct {
    uint32_t magic;
    uint32_t version;
    uint32_t type;
    uint16_t vendor_id;
    uint16_t device_id;
    uint8_t  class_code;
    uint8_t  subclass;
    char name[32];
    char version_str[16];
    char author[32];
} drv_meta = {
    .magic = 0x4452564C,
    .version = 1,
    .type = DRV_TYPE_RTC,
    .vendor_id = 0xFFFF,
    .device_id = 0xFFFF,
    .class_code = 0xFF,
    .subclass = 0xFF,
    .name = "cmos_rtc",
    .version_str = "1.0",
    .author = "PozitronOS Team",
};

__attribute__((section(".drv_module"), used))
static driver_module_t driver_module = {
    .magic = DRV_MAGIC,
    .api_version_major = DRV_API_VERSION_MAJOR,
    .api_version_minor = DRV_API_VERSION_MINOR,
    .api_version_patch = DRV_API_VERSION_PATCH,
    .name = "",
    .version = "",
    .author = "",
    .type = DRV_TYPE_RTC,
    .vendor_id = 0xFFFF,
    .device_id = 0xFFFF,
    .class_code = 0xFF,
    .subclass = 0xFF,
    .match_any_vendor = 1,
    .match_any_device = 1,
    .bus = DRV_BUS_ISA,
    .match_type = DEV_RTC,
    .device_name = "RTC/CMOS",
    .device_description = "MC146818 RTC & CMOS",
    .device_type = DEV_RTC,
    .state = DRV_STATE_LOADED,
    .refcount = 0,
    .loaded = 1,
    .active = 0,
    .private_data = 0,
    .init = cmos_init,
    .probe = cmos_probe,
    .attach = cmos_attach,
    .detach = cmos_detach,
    .unload = cmos_unload,
};

driver_module_t* driver_entry(const driver_api_t* api) {
    str_copy(driver_module.name, "cmos_rtc", 64);
    str_copy(driver_module.version, "1.0", 32);
    str_copy(driver_module.author, "PozitronOS Team", 64);
    driver_module.api = api;
    return &driver_module;
}