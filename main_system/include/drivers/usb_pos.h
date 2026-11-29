#ifndef USB_POS_H
#define USB_POS_H

#include <stdint.h>
#include <stdbool.h>
#include "kernel/mutex.h"
#include "tendril/tendril.h"

typedef struct usb_pos_hc {
    uint8_t bus;
    uint8_t dev;
    uint8_t func;
    uint8_t irq;
    bool is_io;
    uint32_t bar_base;
    uint32_t bar_size;
    mutex_t lock;
    struct tendril_hc *hc;
} usb_pos_hc_t;

void usb_init(void);
void usb_poll(void);

#endif