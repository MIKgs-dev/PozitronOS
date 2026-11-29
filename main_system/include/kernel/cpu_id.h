#ifndef KERNEL_CPU_ID_H
#define KERNEL_CPU_ID_H

#include <stdint.h>

typedef struct {
    char     vendor[16];       /* "GenuineIntel" / "AuthenticAMD" / "CentaurHauls" / ... */
    char     brand[64];        /* "Intel(R) Core(TM) i7-9700K CPU @ 3.60GHz", или "" */
    char     name[64];         /* brand, если есть; иначе "Intel Family 6 Model 13" */
    uint32_t family;
    uint32_t model;
    uint32_t stepping;
    uint32_t freq_mhz;         /* номинальная частота из brand string, 0 если нет */
    uint32_t tsc_khz;          /* измеренная частота TSC, 0 если замер не удался */
    uint32_t features_edx;     /* CPUID.1.EDX */
    uint32_t features_ecx;     /* CPUID.1.ECX */
    uint32_t ext_features_edx; /* CPUID.80000001.EDX (если поддерж.) */
    uint32_t ext_features_ecx; /* CPUID.80000001.ECX */
    uint8_t  has_brand;        /* 1 если brand string получена */
    uint8_t  has_tsc;          /* 1 если TSC доступен */
    uint8_t  has_msr;          /* 1 если MSR доступен (CPUID.1.EDX bit 5) */
    uint8_t  _pad;
} cpu_id_info_t;

void cpu_id_query(cpu_id_info_t* info);

void cpu_get_brand_string(char* out, uint32_t max);
uint32_t cpu_parse_freq_mhz(const char* brand);
uint64_t cpu_measure_tsc_hz(void);

#endif