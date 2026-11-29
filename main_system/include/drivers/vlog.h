#ifndef DRIVERS_VLOG_H
#define DRIVERS_VLOG_H

#include <stdint.h>

void vlog_init(void);

void vlog_enable(int enable);
int  vlog_is_enabled(void);

void vlog_putc(char c);
void vlog_puts(const char* str);

void vlog_clear(void);

#endif