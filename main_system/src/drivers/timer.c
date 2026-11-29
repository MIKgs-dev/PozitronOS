#include "drivers/timer.h"
#include "kernel/ports.h"
#include "drivers/vga.h"
#include "drivers/pic.h"
#include "drivers/serial.h"
#include "core/event.h"
#include "kernel/callout.h"
#include "kernel/task.h"

static uint32_t timer_ticks = 0;

static uint64_t g_tsc_per_us = 0;
static int      g_tsc_calibrated = 0;
static int      g_tsc_invariant = 0;

#define TSC_HISTORY_SIZE 512
#define TSC_HISTORY_MASK (TSC_HISTORY_SIZE - 1)
static uint64_t g_tsc_history[TSC_HISTORY_SIZE];
static uint32_t g_tsc_hist_head = 0;

#define TSC_RECAL_INTERVAL 3000

static inline uint64_t rdtsc_ordered(void) {
    uint32_t lo, hi;
    asm volatile("lfence; rdtsc" : "=a"(lo), "=d"(hi) :: "memory");
    return ((uint64_t)hi << 32) | lo;
}

int timer_tsc_is_invariant(void) {
    return g_tsc_invariant;
}

static int cpu_check_invariant_tsc(void) {
    uint32_t eax, ebx, ecx, edx;

    asm volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0x80000000));
    if (eax < 0x80000007) return 0;

    asm volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0x80000007));

    int nonstop = (edx >> 8) & 1;
    int invariant = (edx >> 4) & 1;

    return (nonstop || invariant) ? 1 : 0;
}

void timer_init(uint32_t frequency) {
    irq_install_handler(0, timer_handler);

    uint32_t divisor = 1193180 / frequency;

    outb(PIT_COMMAND, PIT_MODE3);

    outb(PIT_CHANNEL0, (uint8_t)(divisor & 0xFF));
    outb(PIT_CHANNEL0, (uint8_t)((divisor >> 8) & 0xFF));

    serial_puts("[TIMER] Initialized at ");
    serial_puts_num(frequency);
    serial_puts(" Hz\n");
}

void timer_handler(registers_t* regs) {
    (void)regs;

    uint64_t now_tsc = rdtsc_ordered();
    g_tsc_history[g_tsc_hist_head] = now_tsc;
    g_tsc_hist_head = (g_tsc_hist_head + 1) & TSC_HISTORY_MASK;

    timer_ticks++;

    if (g_tsc_calibrated && !g_tsc_invariant &&
        (timer_ticks % TSC_RECAL_INTERVAL) == 0) {

        const uint32_t N = TSC_HISTORY_SIZE - 1;
        uint32_t idx_old = g_tsc_hist_head;

        uint64_t old_tsc = g_tsc_history[g_tsc_hist_head];

        if (now_tsc > old_tsc) {
            uint64_t delta_tsc = now_tsc - old_tsc;
            uint64_t delta_us = (uint64_t)N * 10000ULL;

            uint64_t new_per_us = delta_tsc / delta_us;

            if (new_per_us > 0) {
                uint64_t lo = g_tsc_per_us / 2;
                uint64_t hi = g_tsc_per_us * 2;
                if (new_per_us >= lo && new_per_us <= hi) {
                    g_tsc_per_us = new_per_us;
                }
            }
        }
    }

    callout_process(timer_ticks);

    task_update_timers();

    if (timer_ticks % 10 == 0) {
        event_t event;
        event.type = EVENT_TIMER_TICK;
        event.data1 = timer_ticks;
        event.data2 = 0;
        event_post(event);
    }

    pic_send_eoi(0);
}

uint32_t timer_get_ticks(void) {
    return timer_ticks;
}

uint32_t timer_get_ticks_ms(void) {
    return timer_get_ticks() * 10;
}

void timer_wait(uint32_t ticks) {
    uint32_t end_ticks = timer_ticks + ticks;
    while (timer_ticks < end_ticks) {
        asm volatile ("hlt");
    }
}

void timer_calibrate_tsc(void) {
    serial_puts("[TSC] Calibrating...\n");

    g_tsc_invariant = cpu_check_invariant_tsc();
    if (g_tsc_invariant) {
        serial_puts("[TSC] CPU has Nonstop/Invariant TSC, recalibration disabled\n");
    } else {
        serial_puts("[TSC] CPU TSC may drift, periodic recalibration enabled\n");
    }

    uint32_t start_ticks = timer_get_ticks();
    while (timer_get_ticks() == start_ticks) {
        asm volatile("pause");
    }

    uint64_t tsc_start = rdtsc_ordered();

    uint32_t target = start_ticks + 10;
    while (timer_get_ticks() < target) {
        asm volatile("pause");
    }

    uint64_t tsc_end = rdtsc_ordered();
    uint64_t tsc_delta = tsc_end - tsc_start;

    g_tsc_per_us = tsc_delta / 100000ULL;
    if (g_tsc_per_us == 0) g_tsc_per_us = 1;

    g_tsc_calibrated = 1;

    for (int i = 0; i < TSC_HISTORY_SIZE; i++) {
        g_tsc_history[i] = 0;
    }
    g_tsc_hist_head = 0;

    serial_puts("[TSC] Calibrated: ");
    serial_puts_num((uint32_t)g_tsc_per_us);
    serial_puts(" ticks/us\n");
}

uint64_t timer_get_tsc(void) {
    return rdtsc_ordered();
}

uint32_t timer_get_tsc_freq(void) {
    return (uint32_t)g_tsc_per_us;
}

uint64_t timer_get_ns(void) {
    if (!g_tsc_calibrated) return 0;
    uint64_t tsc = rdtsc_ordered();
    return (tsc * 1000ULL) / g_tsc_per_us;
}

void timer_sleep_ms(uint32_t milliseconds) {
    if (milliseconds == 0) return;

    if (milliseconds < 10) {
        timer_sleep_us(milliseconds * 1000);
        return;
    }

    uint32_t ticks = milliseconds / 10;
    if (ticks < 1) ticks = 1;
    uint32_t start = timer_get_ticks();
    while (timer_get_ticks() - start < ticks) {
        asm volatile("pause");
    }
}

void timer_sleep_us(uint32_t microseconds) {
    if (microseconds == 0) return;

    if (g_tsc_calibrated) {
        uint64_t target = (uint64_t)microseconds * g_tsc_per_us;
        uint64_t start = rdtsc_ordered();
        while (rdtsc_ordered() - start < target) {
            asm volatile("pause");
        }
        return;
    }

    for (volatile uint32_t i = 0; i < microseconds * 10; i++) {
        asm volatile("nop");
    }
}