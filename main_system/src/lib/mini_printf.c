#include <stdarg.h>
#include <stdint.h>

#define SIGN    1
#define LEFT    2
#define PLUS    4
#define SPACE   8
#define ZEROPAD 16
#define SMALL   32
#define SPECIAL 64

#define FIELD_WIDTH_MAX ((1 << 23) - 1)
#define PRECISION_MAX   ((1 << 15) - 1)
#define INT_MAX         2147483647

struct printf_spec {
    unsigned char flags;
    unsigned char base;
    short         precision;
    int           field_width;
};

static const char hex_asc_upper[] = "0123456789ABCDEF";
static const char hex_asc_lower[] = "0123456789abcdef";

static inline int is_digit(char c) { return c >= '0' && c <= '9'; }
static inline int is_alpha(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }

static int skip_atoi(const char** s) {
    int i = 0;
    do {
        i = i * 10 + *((*s)++) - '0';
    } while (is_digit(**s));
    return i;
}

static char* put_dec(char* buf, unsigned long long n) {
    char tmp[24];
    int i = 0;
    if (n == 0) { *buf++ = '0'; return buf; }
    while (n > 0) { tmp[i++] = '0' + (n % 10); n /= 10; }
    for (int j = 0; j < i; j++) *buf++ = tmp[j];
    return buf;
}

static char* number(char* buf, char* end, unsigned long long num, struct printf_spec spec) {
    char tmp[24];
    char sign;
    char locase;
    int need_pfx = ((spec.flags & SPECIAL) && spec.base != 10);
    int i;
    int is_zero = (num == 0);
    int field_width = spec.field_width;
    int precision = spec.precision;

    locase = (spec.flags & SMALL);
    if (spec.flags & LEFT) spec.flags &= ~ZEROPAD;
    sign = 0;
    if (spec.flags & SIGN) {
        if ((long long)num < 0) {
            sign = '-';
            num = -(long long)num;
            field_width--;
        } else if (spec.flags & PLUS) {
            sign = '+';
            field_width--;
        } else if (spec.flags & SPACE) {
            sign = ' ';
            field_width--;
        }
    }
    if (need_pfx) {
        if (spec.base == 16) field_width -= 2;
        else if (!is_zero) field_width--;
    }

    i = 0;
    if (num < (unsigned)spec.base) {
        tmp[i++] = hex_asc_upper[num] | locase;
    } else if (spec.base != 10) {
        int mask = spec.base - 1;
        int shift = (spec.base == 16) ? 4 : 3;
        do {
            tmp[i++] = hex_asc_upper[(unsigned char)num & mask] | locase;
            num >>= shift;
        } while (num);
    } else {
        char* p = put_dec(tmp, num);
        i = p - tmp;
    }

    if (i > precision) precision = i;
    field_width -= precision;

    if (!(spec.flags & (ZEROPAD | LEFT))) {
        while (--field_width >= 0) { if (buf < end) *buf = ' '; ++buf; }
    }
    if (sign) { if (buf < end) *buf = sign; ++buf; }
    if (need_pfx) {
        if (spec.base == 16 || !is_zero) { if (buf < end) *buf = '0'; ++buf; }
        if (spec.base == 16) { if (buf < end) *buf = ('X' | locase); ++buf; }
    }
    if (!(spec.flags & LEFT)) {
        char c = ' ' + (spec.flags & ZEROPAD);
        while (--field_width >= 0) { if (buf < end) *buf = c; ++buf; }
    }
    while (i <= --precision) { if (buf < end) *buf = '0'; ++buf; }
    while (--i >= 0) { if (buf < end) *buf = tmp[i]; ++buf; }
    while (--field_width >= 0) { if (buf < end) *buf = ' '; ++buf; }
    return buf;
}

static void move_right(char* buf, char* end, unsigned len, unsigned spaces) {
    unsigned size;
    if (buf >= end) return;
    size = end - buf;
    if (size <= spaces) {
        while (size--) *buf++ = ' ';
        return;
    }
    if (len) {
        if (len > size - spaces) len = size - spaces;
        for (int i = (int)len - 1; i >= 0; i--) buf[i + spaces] = buf[i];
    }
    while (spaces--) *buf++ = ' ';
}

static char* widen_string(char* buf, int n, char* end, struct printf_spec spec) {
    unsigned spaces;
    if (n >= spec.field_width) return buf;
    spaces = spec.field_width - n;
    if (!(spec.flags & LEFT)) {
        move_right(buf - n, end, n, spaces);
        return buf + spaces;
    }
    while (spaces--) { if (buf < end) *buf = ' '; ++buf; }
    return buf;
}

static char* string_nocheck(char* buf, char* end, const char* s, struct printf_spec spec) {
    int len = 0;
    int lim = spec.precision;
    while (lim--) {
        char c = *s++;
        if (!c) break;
        if (buf < end) *buf = c;
        ++buf;
        ++len;
    }
    return widen_string(buf, len, end, spec);
}

static int format_decode(const char* fmt, struct printf_spec* spec, int* qualifier) {
    const char* start = fmt;
    char flag;

    *qualifier = 0;
    spec->flags = 0;
    spec->field_width = -1;
    spec->precision = -1;
    spec->base = 10;

    for (; *fmt; fmt++) if (*fmt == '%') break;
    if (fmt != start || !*fmt) return fmt - start;

    do {
        flag = 0;
        switch (*++fmt) {
            case '-': flag = LEFT; break;
            case '+': flag = PLUS; break;
            case ' ': flag = SPACE; break;
            case '0': flag = ZEROPAD; break;
            case '#': flag = SPECIAL; break;
        }
        spec->flags |= flag;
    } while (flag);

    if (is_digit(*fmt)) {
        int w = skip_atoi(&fmt);
        spec->field_width = (w > FIELD_WIDTH_MAX) ? FIELD_WIDTH_MAX : w;
    } else if (*fmt == '*') {
        fmt++;
    }

    if (*fmt == '.') {
        fmt++;
        if (is_digit(*fmt)) {
            int p = skip_atoi(&fmt);
            spec->precision = (p > PRECISION_MAX) ? PRECISION_MAX : p;
        } else if (*fmt == '*') {
            fmt++;
        }
    }

    switch (*fmt) {
        case 'l': *qualifier = 1; fmt++; if (*fmt == 'l') { *qualifier = 2; fmt++; } break;
        case 'h': *qualifier = -1; fmt++; if (*fmt == 'h') { *qualifier = -2; fmt++; } break;
        case 'z': *qualifier = 3; fmt++; break;
        case 't': *qualifier = 4; fmt++; break;
    }

    switch (*fmt) {
        case 'c': *qualifier = 100; fmt++; break;
        case 's': *qualifier = 101; fmt++; break;
        case 'p': *qualifier = 102; fmt++; break;
        case '%': *qualifier = 103; fmt++; break;
        case 'd': case 'i': spec->flags |= SIGN; spec->base = 10; *qualifier = 200; fmt++; break;
        case 'u': spec->base = 10; *qualifier = 200; fmt++; break;
        case 'x': spec->flags |= SMALL; spec->base = 16; *qualifier = 200; fmt++; break;
        case 'X': spec->base = 16; *qualifier = 200; fmt++; break;
        case 'o': spec->base = 8; *qualifier = 200; fmt++; break;
        default: *qualifier = 0; break;
    }
    return fmt - start;
}

static unsigned long long convert_num_spec(unsigned int val, int size, struct printf_spec spec) {
    unsigned int shift = 32 - size * 8;
    val <<= shift;
    if (!(spec.flags & SIGN)) return val >> shift;
    return (unsigned long long)((int)val >> shift);
}

int vsnprintf(char* buf, unsigned int size, const char* fmt_str, va_list args) {
    char* str = buf;
    char* end = buf + size;
    struct printf_spec spec;
    const char* fmt = fmt_str;

    if (size == 0) { end = buf; }
    if (end < buf) { end = (char*)0xFFFFFFFF; size = (unsigned int)(end - buf); }

    while (*fmt) {
        const char* old_fmt = fmt;
        int qualifier;
        int read = format_decode(fmt, &spec, &qualifier);

        if (read == 0) {
            if (str < end) *str = *fmt;
            str++;
            fmt++;
            continue;
        }

        fmt += read;

        if (qualifier == 0) {
            int copy = fmt - old_fmt;
            if (str < end) {
                int c = copy;
                if (c > end - str) c = end - str;
                for (int i = 0; i < c; i++) str[i] = old_fmt[i];
            }
            str += copy;
            continue;
        }

        switch (qualifier) {
            case 100: {
                char c = (char)va_arg(args, int);
                if (!(spec.flags & LEFT)) while (--spec.field_width > 0) { if (str < end) *str = ' '; ++str; }
                if (str < end) *str = c; ++str;
                while (--spec.field_width > 0) { if (str < end) *str = ' '; ++str; }
                break;
            }
            case 101: {
                const char* s = va_arg(args, const char*);
                if (!s) s = "(null)";
                str = string_nocheck(str, end, s, spec);
                break;
            }
            case 102: {
                unsigned long long v = (unsigned long long)(uintptr_t)va_arg(args, void*);
                struct printf_spec ps = spec;
                ps.base = 16;
                ps.flags |= SMALL;
                if (ps.field_width == -1) { ps.field_width = 8; ps.flags |= ZEROPAD; }
                if (ps.precision == -1) ps.precision = 1;
                str = number(str, end, v, ps);
                break;
            }
            case 103:
                if (str < end) *str = '%'; ++str;
                break;
            case 200: {
                unsigned long long num;
                int sz = (qualifier == 2 || qualifier == 3 || qualifier == 4) ? 8 : (qualifier == 1 ? 4 : 4);
                if (qualifier == -2) sz = 1;
                else if (qualifier == -1) sz = 2;
                if (qualifier == 2) num = va_arg(args, unsigned long long);
                else if (qualifier == 1) num = va_arg(args, unsigned long);
                else if (qualifier == 3) num = va_arg(args, unsigned int);
                else if (qualifier == 4) num = va_arg(args, unsigned int);
                else if (qualifier == -2) num = (unsigned char)va_arg(args, int);
                else if (qualifier == -1) num = (unsigned short)va_arg(args, int);
                else num = convert_num_spec(va_arg(args, unsigned int), sz, spec);
                str = number(str, end, num, spec);
                break;
            }
        }
    }

    if (size > 0) {
        if (str < end) *str = '\0';
        else end[-1] = '\0';
    }
    return (int)(str - buf);
}

int vsprintf(char* buf, const char* fmt, va_list args) {
    return vsnprintf(buf, INT_MAX, fmt, args);
}

int snprintf(char* buf, unsigned int size, const char* fmt, ...) {
    va_list args;
    va_start(args, fmt);
    int i = vsnprintf(buf, size, fmt, args);
    va_end(args);
    return i;
}

int sprintf(char* buf, const char* fmt, ...) {
    va_list args;
    va_start(args, fmt);
    int i = vsprintf(buf, fmt, args);
    va_end(args);
    return i;
}

static const unsigned short ctype_b_data[256] = {
    [' '] = 0x20, ['0'] = 0x08, ['1'] = 0x08, ['2'] = 0x08, ['3'] = 0x08,
    ['4'] = 0x08, ['5'] = 0x08, ['6'] = 0x08, ['7'] = 0x08, ['8'] = 0x08, ['9'] = 0x08,
    ['A'] = 0x01, ['B'] = 0x01, ['C'] = 0x01, ['D'] = 0x01, ['E'] = 0x01, ['F'] = 0x01,
    ['a'] = 0x02, ['b'] = 0x02, ['c'] = 0x02, ['d'] = 0x02, ['e'] = 0x02, ['f'] = 0x02
};

const unsigned short **__ctype_b_loc(void) {
    static const unsigned short *p = ctype_b_data;
    return &p;
}

static const int ctype_tolower_data[256] = { [0 ... 255] = 0 };
const int **__ctype_tolower_loc(void) {
    static const int *p = ctype_tolower_data;
    return &p;
}

const int **__ctype_toupper_loc(void) {
    static const int *p = ctype_tolower_data;
    return &p;
}