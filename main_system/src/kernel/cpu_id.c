#include "kernel/cpu_id.h"
#include "drivers/timer.h"
#include <stddef.h>

static inline void cpuid(uint32_t leaf, uint32_t subleaf,
                         uint32_t* a, uint32_t* b, uint32_t* c, uint32_t* d) {
    __asm__ volatile("cpuid"
                     : "=a"(*a), "=b"(*b), "=c"(*c), "=d"(*d)
                     : "a"(leaf), "c"(subleaf));
}

static inline void rdtsc64(uint64_t* out) {
    uint32_t lo, hi;
    __asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi));
    *out = ((uint64_t)hi << 32) | lo;
}

static void str_copy_n(char* dst, const char* src, uint32_t max) {
    uint32_t i = 0;
    if (!dst || max == 0) return;
    if (!src) { dst[0] = 0; return; }
    while (src[i] && i < max - 1) { dst[i] = src[i]; i++; }
    dst[i] = 0;
}

static void trim(char* s) {
    if (!s) return;
    char* p = s;
    while (*p == ' ' || *p == '\t') p++;
    if (p != s) {
        char* d = s;
        while (*p) *d++ = *p++;
        *d = 0;
    }
    int len = 0;
    while (s[len]) len++;
    while (len > 0 && (s[len-1] == ' ' || s[len-1] == '\t')) {
        s[--len] = 0;
    }
}

void cpu_get_brand_string(char* out, uint32_t max) {
    if (!out || max == 0) return;
    out[0] = 0;

    uint32_t a, b, c, d;
    cpuid(0x80000000, 0, &a, &b, &c, &d);
    if (a < 0x80000004) {
        return;
    }

    char tmp[49];
    uint32_t* p = (uint32_t*)tmp;
    for (uint32_t leaf = 0x80000002; leaf <= 0x80000004; leaf++) {
        cpuid(leaf, 0, &a, &b, &c, &d);
        *p++ = a;
        *p++ = b;
        *p++ = c;
        *p++ = d;
    }
    tmp[48] = 0;
    trim(tmp);

    str_copy_n(out, tmp, max);
}

uint32_t cpu_parse_freq_mhz(const char* brand) {
    if (!brand) return 0;

    const char* at = 0;
    for (const char* p = brand; *p; p++) {
        if (*p == '@') { at = p; break; }
    }
    if (!at) return 0;
    at++;
    while (*at == ' ' || *at == '\t') at++;

    uint32_t mhz = 0;
    int any = 0;
    while (*at >= '0' && *at <= '9') {
        mhz = mhz * 10 + (uint32_t)(*at - '0');
        any = 1;
        at++;
    }
    if (!any) return 0;

    uint32_t frac = 0;
    uint32_t frac_div = 1;
    if (*at == '.') {
        at++;
        while (*at >= '0' && *at <= '9') {
            frac = frac * 10 + (uint32_t)(*at - '0');
            frac_div *= 10;
            at++;
        }
    }

    while (*at == ' ' || *at == '\t') at++;

    if (*at == 'G' || *at == 'g') {
        mhz = mhz * 1000 + (frac * 1000) / frac_div;
    } else {
        mhz = mhz + frac / frac_div;
    }

    return mhz;
}

uint64_t cpu_measure_tsc_hz(void) {
    uint32_t a, b, c, d;
    cpuid(1, 0, &a, &b, &c, &d);
    if (!(d & (1u << 4))) return 0;

    uint32_t eflags;
    __asm__ volatile("pushf; pop %0" : "=r"(eflags));
    if (!(eflags & 0x200)) {
        return 0;
    }

    const uint32_t ticks_to_wait = 5;
    uint32_t t0 = timer_get_ticks();

    uint64_t tsc0, tsc1;
    rdtsc64(&tsc0);

    while ((uint32_t)(timer_get_ticks() - t0) < ticks_to_wait) {
        __asm__ volatile("hlt");
    }

    rdtsc64(&tsc1);
    uint64_t delta = tsc1 - tsc0;
    if (delta == 0) return 0;

    return (delta * 100ULL) / ticks_to_wait;
}

static cpu_id_info_t g_cpu_cache;
static int g_cpu_cache_valid = 0;

static void cpu_id_probe_internal(cpu_id_info_t* info);

void cpu_id_query(cpu_id_info_t* info) {
    if (!info) return;

    if (!g_cpu_cache_valid) {
        cpu_id_probe_internal(&g_cpu_cache);
        g_cpu_cache_valid = 1;
    }

    uint8_t* dst = (uint8_t*)info;
    const uint8_t* src = (const uint8_t*)&g_cpu_cache;
    for (uint32_t i = 0; i < sizeof(*info); i++) dst[i] = src[i];
}

static void cpu_id_probe_internal(cpu_id_info_t* info) {
    if (!info) return;

    uint8_t* p = (uint8_t*)info;
    for (uint32_t i = 0; i < sizeof(*info); i++) p[i] = 0;

    uint32_t a, b, c, d;
    cpuid(0, 0, &a, &b, &c, &d);
    *((uint32_t*)&info->vendor[0]) = b;
    *((uint32_t*)&info->vendor[4]) = c;
    *((uint32_t*)&info->vendor[8]) = d;
    info->vendor[12] = 0;

    cpuid(1, 0, &a, &b, &c, &d);

    uint32_t family = (a >> 8) & 0x0F;
    uint32_t model  = (a >> 4) & 0x0F;
    uint32_t ext_family = (a >> 20) & 0xFF;
    uint32_t ext_model  = (a >> 16) & 0x0F;

    if (family == 0x0F) family += ext_family;
    if (family == 0x06 || family == 0x0F) model += (ext_model << 4);

    info->family   = family;
    info->model    = model;
    info->stepping = a & 0x0F;
    info->features_edx = d;
    info->features_ecx = c;
    info->has_msr = (d & (1u << 5)) ? 1 : 0;
    info->has_tsc = (d & (1u << 4)) ? 1 : 0;

    cpuid(0x80000000, 0, &a, &b, &c, &d);
    if (a >= 0x80000001) {
        cpuid(0x80000001, 0, &a, &b, &c, &d);
        info->ext_features_edx = d;
        info->ext_features_ecx = c;
    }

    cpu_get_brand_string(info->brand, sizeof(info->brand));
    if (info->brand[0]) {
        info->has_brand = 1;
        info->freq_mhz = cpu_parse_freq_mhz(info->brand);
    }

    if (info->has_brand) {
        str_copy_n(info->name, info->brand, sizeof(info->name));
    } else {
        char* o = info->name;
        char* end = info->name + sizeof(info->name) - 1;

        #define PUT_CH(ch) do { if (o < end) *o++ = (ch); } while (0)
        #define PUT_U32(v) do { \
            char tmp[12]; int n = 0; uint32_t _v = (v); \
            if (_v == 0) { tmp[n++] = '0'; } \
            else { while (_v && n < 11) { tmp[n++] = '0' + (_v % 10); _v /= 10; } } \
            while (n > 0 && o < end) *o++ = tmp[--n]; \
        } while (0)

        const char* v = info->vendor;
        if (v[0] == 'G' && v[1] == 'e') { PUT_CH('I');PUT_CH('n');PUT_CH('t');PUT_CH('e');PUT_CH('l'); }
        else if (v[0] == 'A' && v[1] == 'u') { PUT_CH('A');PUT_CH('M');PUT_CH('D'); }
        else if (v[0] == 'C' && v[1] == 'e') { PUT_CH('V');PUT_CH('I');PUT_CH('A'); }
        else { for (int i = 0; v[i] && o < end - 12; i++) PUT_CH(v[i]); }

        PUT_CH(' ');PUT_CH('F');PUT_CH('a');PUT_CH('m');PUT_CH('i');PUT_CH('l');PUT_CH('y');PUT_CH(' ');
        PUT_U32(info->family);
        PUT_CH(' ');PUT_CH('M');PUT_CH('o');PUT_CH('d');PUT_CH('e');PUT_CH('l');PUT_CH(' ');
        PUT_U32(info->model);

        *o = 0;

        #undef PUT_CH
        #undef PUT_U32
    }

    if (info->has_tsc) {
        uint64_t hz = cpu_measure_tsc_hz();
        if (hz) info->tsc_khz = (uint32_t)(hz / 1000ULL);
    }
}