#include "core/event.h"
#include "drivers/serial.h"
#include "drivers/timer.h"
#include "lib/mini_printf.h"
#include <stddef.h>

#define EVENT_QUEUE_SIZE 128

static event_t event_queue[EVENT_QUEUE_SIZE];
static uint32_t queue_head = 0;
static uint32_t queue_tail = 0;
static uint32_t queue_count = 0;

static inline uint32_t irq_save(void) {
    uint32_t flags;
    asm volatile("pushf; pop %0; cli" : "=r"(flags) :: "memory");
    return flags;
}

static inline void irq_restore(uint32_t flags) {
    if (flags & 0x200) {
        asm volatile("sti" ::: "memory");
    }
}

void event_init(void) {
    queue_head = 0;
    queue_tail = 0;
    queue_count = 0;
    serial_puts("[EVENT] Event system initialized\n");
}

void event_post(event_t event) {
    uint32_t flags = irq_save();
    event.timestamp = timer_get_ticks();

    if (queue_count >= EVENT_QUEUE_SIZE) {
        queue_head = (queue_head + 1) % EVENT_QUEUE_SIZE;
        queue_count--;
    }

    event_queue[queue_tail] = event;
    queue_tail = (queue_tail + 1) % EVENT_QUEUE_SIZE;
    queue_count++;

    irq_restore(flags);
}

int event_poll(event_t* event) {
    uint32_t flags = irq_save();
    int result = 0;
    if (queue_count > 0) {
        *event = event_queue[queue_head];
        queue_head = (queue_head + 1) % EVENT_QUEUE_SIZE;
        queue_count--;
        result = 1;
    }
    irq_restore(flags);
    return result;
}

int event_available(void) {
    uint32_t flags = irq_save();
    int available = (queue_count > 0);
    irq_restore(flags);
    return available;
}

void event_clear(void) {
    uint32_t flags = irq_save();
    queue_head = 0;
    queue_tail = 0;
    queue_count = 0;
    irq_restore(flags);
}