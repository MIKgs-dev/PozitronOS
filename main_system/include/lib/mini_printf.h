#ifndef MINI_PRINTF_H
#define MINI_PRINTF_H

#include <stdarg.h>

int sprintf(char* str, const char* format, ...);
int vsprintf(char* str, const char* format, va_list args);
int vsnprintf(char* str, unsigned int size, const char* format, va_list args);
int snprintf(char* str, unsigned int size, const char* format, ...);

#endif