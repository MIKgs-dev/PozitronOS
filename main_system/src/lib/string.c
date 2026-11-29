#include <stddef.h>
#include <stdint.h>

void* memset(void* ptr, int value, size_t num) {
    unsigned char* p = (unsigned char*)ptr;
    for (size_t i = 0; i < num; i++) {
        p[i] = (unsigned char)value;
    }
    return ptr;
}

void* memcpy(void* dest, const void* src, size_t num) {
    unsigned char* d = (unsigned char*)dest;
    const unsigned char* s = (const unsigned char*)src;
    for (size_t i = 0; i < num; i++) {
        d[i] = s[i];
    }
    return dest;
}

void* memmove(void* dest, const void* src, size_t num) {
    unsigned char* d = (unsigned char*)dest;
    const unsigned char* s = (const unsigned char*)src;
    
    if (d < s) {
        for (size_t i = 0; i < num; i++) {
            d[i] = s[i];
        }
    } else if (d > s) {
        for (size_t i = num; i > 0; i--) {
            d[i - 1] = s[i - 1];
        }
    }
    return dest;
}

int memcmp(const void* ptr1, const void* ptr2, size_t num) {
    const unsigned char* p1 = (const unsigned char*)ptr1;
    const unsigned char* p2 = (const unsigned char*)ptr2;
    
    for (size_t i = 0; i < num; i++) {
        if (p1[i] != p2[i]) {
            return (int)p1[i] - (int)p2[i];
        }
    }
    return 0;
}

void fast_memcpy(void* dst, const void* src, uint32_t bytes) {
    if (!dst || !src || bytes == 0) return;
    
    if ((((uintptr_t)dst) & 3) == 0 && (((uintptr_t)src) & 3) == 0) {
        uint32_t* d32 = (uint32_t*)dst;
        const uint32_t* s32 = (const uint32_t*)src;
        uint32_t words = bytes / 4;
        uint32_t tail = bytes & 3;
        
        if (words > 0) {
            asm volatile (
                "rep movsl\n"
                : "+D" (d32), "+S" (s32), "+c" (words)
                :
                : "memory"
            );
        }
        
        if (tail > 0) {
            uint8_t* d8 = (uint8_t*)d32;
            const uint8_t* s8 = (const uint8_t*)s32;
            for (uint32_t i = 0; i < tail; i++) d8[i] = s8[i];
        }
    } else {
        uint8_t* d8 = (uint8_t*)dst;
        const uint8_t* s8 = (const uint8_t*)src;
        asm volatile (
            "rep movsb\n"
            : "+D" (d8), "+S" (s8), "+c" (bytes)
            :
            : "memory"
        );
    }
}

size_t strlen(const char* str) {
    size_t len = 0;
    while (str[len] != '\0') {
        len++;
    }
    return len;
}

char* strcpy(char* dest, const char* src) {
    char* d = dest;
    while ((*d++ = *src++) != '\0');
    return dest;
}

char* strncpy(char* dest, const char* src, size_t num) {
    char* d = dest;
    
    for (size_t i = 0; i < num; i++) {
        if ((*d = *src) != '\0') {
            src++;
        }
        d++;
    }
    return dest;
}

char* strcat(char* dest, const char* src) {
    char* d = dest;
    
    while (*d != '\0') {
        d++;
    }
    
    while ((*d++ = *src++) != '\0');
    
    return dest;
}

char* strncat(char* dest, const char* src, size_t num) {
    char* d = dest;
    
    while (*d != '\0') {
        d++;
    }
    
    for (size_t i = 0; i < num; i++) {
        if ((*d = *src) == '\0') {
            break;
        }
        d++;
        src++;
    }
    
    *d = '\0';
    return dest;
}

int strcmp(const char* str1, const char* str2) {
    while (*str1 && (*str1 == *str2)) {
        str1++;
        str2++;
    }
    return *(const unsigned char*)str1 - *(const unsigned char*)str2;
}

int strncmp(const char* str1, const char* str2, size_t num) {
    if (num == 0) return 0;
    
    while (--num && *str1 && (*str1 == *str2)) {
        str1++;
        str2++;
    }
    return *(const unsigned char*)str1 - *(const unsigned char*)str2;
}

char* strchr(const char* str, int ch) {
    while (*str != '\0') {
        if (*str == (char)ch) {
            return (char*)str;
        }
        str++;
    }
    
    if (ch == '\0') {
        return (char*)str;
    }
    
    return NULL;
}

char* strrchr(const char* str, int ch) {
    const char* last = NULL;
    
    while (*str != '\0') {
        if (*str == (char)ch) {
            last = str;
        }
        str++;
    }
    
    if (ch == '\0') {
        return (char*)str;
    }
    
    return (char*)last;
}

size_t strspn(const char* str1, const char* str2) {
    size_t count = 0;
    
    while (*str1 != '\0') {
        const char* c = str2;
        while (*c != '\0') {
            if (*str1 == *c) {
                break;
            }
            c++;
        }
        
        if (*c == '\0') {
            return count;
        }
        
        count++;
        str1++;
    }
    
    return count;
}

size_t strcspn(const char* str1, const char* str2) {
    size_t count = 0;
    
    while (*str1 != '\0') {
        const char* c = str2;
        while (*c != '\0') {
            if (*str1 == *c) {
                return count;
            }
            c++;
        }
        
        count++;
        str1++;
    }
    
    return count;
}

char* strpbrk(const char* str1, const char* str2) {
    while (*str1 != '\0') {
        const char* c = str2;
        while (*c != '\0') {
            if (*str1 == *c) {
                return (char*)str1;
            }
            c++;
        }
        str1++;
    }
    
    return NULL;
}

char* strstr(const char* haystack, const char* needle) {
    if (!*needle) return (char*)haystack;
    
    for (; *haystack; haystack++) {
        const char* h = haystack;
        const char* n = needle;
        
        while (*h && *n && *h == *n) {
            h++;
            n++;
        }
        
        if (!*n) return (char*)haystack;
    }
    
    return NULL;
}

void* memrev(void* ptr, size_t num) {
    unsigned char* p = (unsigned char*)ptr;
    unsigned char temp;
    
    for (size_t i = 0; i < num / 2; i++) {
        temp = p[i];
        p[i] = p[num - 1 - i];
        p[num - 1 - i] = temp;
    }
    
    return ptr;
}

void* memchr(const void* ptr, int value, size_t num) {
    const unsigned char* p = (const unsigned char*)ptr;
    
    for (size_t i = 0; i < num; i++) {
        if (p[i] == (unsigned char)value) {
            return (void*)(p + i);
        }
    }
    
    return NULL;
}

int memcasecmp(const void* ptr1, const void* ptr2, size_t num) {
    const unsigned char* p1 = (const unsigned char*)ptr1;
    const unsigned char* p2 = (const unsigned char*)ptr2;
    
    for (size_t i = 0; i < num; i++) {
        unsigned char c1 = p1[i];
        unsigned char c2 = p2[i];
        
        if (c1 >= 'A' && c1 <= 'Z') c1 += 32;
        if (c2 >= 'A' && c2 <= 'Z') c2 += 32;
        
        if (c1 != c2) {
            return (int)c1 - (int)c2;
        }
    }
    
    return 0;
}

static void reverse_string(char* str, size_t length) {
    size_t start = 0;
    size_t end = length - 1;
    
    while (start < end) {
        char temp = str[start];
        str[start] = str[end];
        str[end] = temp;
        start++;
        end--;
    }
}

char* itoa(int value, char* str, int base) {
    if (base < 2 || base > 36) {
        *str = '\0';
        return str;
    }
    
    int i = 0;
    int is_negative = 0;
    
    if (value == 0) {
        str[i++] = '0';
        str[i] = '\0';
        return str;
    }
    
    if (value < 0 && base == 10) {
        is_negative = 1;
        value = -value;
    }
    
    while (value != 0) {
        int remainder = value % base;
        if (remainder > 9) {
            str[i++] = (remainder - 10) + 'a';
        } else {
            str[i++] = remainder + '0';
        }
        value = value / base;
    }
    
    if (is_negative) {
        str[i++] = '-';
    }
    
    str[i] = '\0';
    
    reverse_string(str, i);
    
    return str;
}

int atoi(const char* str) {
    int result = 0;
    int sign = 1;
    int i = 0;
    
    while (str[i] == ' ' || str[i] == '\t' || str[i] == '\n') {
        i++;
    }
    
    if (str[i] == '-') {
        sign = -1;
        i++;
    } else if (str[i] == '+') {
        i++;
    }
    
    while (str[i] >= '0' && str[i] <= '9') {
        result = result * 10 + (str[i] - '0');
        i++;
    }
    
    return result * sign;
}

char* strtok(char* str, const char* delim) {
    static char* last = NULL;
    char* start;
    
    if (str) last = str;
    if (!last || *last == '\0') return NULL;
    
    start = last;
    while (*start && strchr(delim, *start)) start++;
    if (*start == '\0') {
        last = NULL;
        return NULL;
    }
    
    char* end = start;
    while (*end && !strchr(delim, *end)) end++;
    
    if (*end) {
        *end = '\0';
        last = end + 1;
    } else {
        last = NULL;
    }
    
    return start;
}

char* strtok_r(char* str, const char* delim, char** saveptr) {
    char* token;

    if (str == NULL) {
        str = *saveptr;
    }

    if (str == NULL || *str == '\0') {
        *saveptr = NULL;
        return NULL;
    }

    while (*str != '\0') {
        const char* d = delim;
        int is_delim = 0;
        while (*d != '\0') {
            if (*str == *d) {
                is_delim = 1;
                break;
            }
            d++;
        }
        if (!is_delim) {
            break;
        }
        str++;
    }

    if (*str == '\0') {
        *saveptr = NULL;
        return NULL;
    }

    token = str;

    while (*str != '\0') {
        const char* d = delim;
        int is_delim = 0;
        while (*d != '\0') {
            if (*str == *d) {
                is_delim = 1;
                break;
            }
            d++;
        }
        if (is_delim) {
            *str = '\0';
            *saveptr = str + 1;
            return token;
        }
        str++;
    }

    *saveptr = NULL;
    return token;
}

int toupper(int c) {
    if (c >= 'a' && c <= 'z') return c - ('a' - 'A');
    return c;
}

int tolower(int c) {
    if (c >= 'A' && c <= 'Z') return c + ('a' - 'A');
    return c;
}