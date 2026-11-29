#include "lib/math.h"
#include <stdint.h>

static const double sin_tbl[] = {
    0.000000, 0.017452, 0.034899, 0.052336, 0.069756, 0.087156, 0.104528, 0.121869, 0.139173, 0.156434,
    0.173648, 0.190809, 0.207912, 0.224951, 0.241922, 0.258819, 0.275637, 0.292372, 0.309017, 0.325568,
    0.342020, 0.358368, 0.374607, 0.390731, 0.406737, 0.422618, 0.438371, 0.453990, 0.469472, 0.484810,
    0.500000, 0.515038, 0.529919, 0.544639, 0.559193, 0.573576, 0.587785, 0.601815, 0.615661, 0.629320,
    0.642788, 0.656059, 0.669131, 0.681998, 0.694658, 0.707107, 0.719340, 0.731354, 0.743145, 0.754710,
    0.766044, 0.777146, 0.788011, 0.798636, 0.809017, 0.819152, 0.829038, 0.838671, 0.848048, 0.857167,
    0.866025, 0.874620, 0.882948, 0.891007, 0.898794, 0.906308, 0.913545, 0.920505, 0.927184, 0.933580,
    0.939693, 0.945519, 0.951057, 0.956305, 0.961262, 0.965926, 0.970296, 0.974370, 0.978148, 0.981627,
    0.984808, 0.987688, 0.990268, 0.992546, 0.994522, 0.996195, 0.997564, 0.998630, 0.999391, 0.999848,
    1.000000
};

static int rad_to_idx(double rad) {
    double deg = rad * 180.0 / M_PI;
    int idx = (int)(deg + 0.5);
    if (idx < 0) idx = 0;
    if (idx > 90) idx = 180 - idx;
    if (idx < 0) idx = 0;
    if (idx > 90) idx = 90;
    return idx;
}

double sin(double x) {
    double rad = x;
    while (rad < 0) rad += 2 * M_PI;
    while (rad >= 2 * M_PI) rad -= 2 * M_PI;
    
    int quadrant = (int)(rad / (M_PI / 2));
    double angle = rad - quadrant * (M_PI / 2);
    
    int idx = rad_to_idx(angle);
    double result = sin_tbl[idx];
    
    switch (quadrant % 4) {
        case 0: return result;
        case 1: return result;
        case 2: return -result;
        case 3: return -result;
        default: return 0;
    }
}

double cos(double x) {
    return sin(x + M_PI / 2);
}

static uint32_t int_sqrt(uint32_t x) {
    if (x <= 1) return x;
    
    uint32_t result = 0;
    uint32_t bit = 1 << 30;
    
    while (bit > x) bit >>= 2;
    
    while (bit != 0) {
        if (x >= result + bit) {
            x -= result + bit;
            result = (result >> 1) + bit;
        } else {
            result >>= 1;
        }
        bit >>= 2;
    }
    return result;
}

double sqrt(double x) {
    if (x <= 0) return 0;
    return (double)int_sqrt((uint32_t)x);
}

float sinf(float x) {
    while (x > 3.14159f) x -= 2 * 3.14159f;
    while (x < -3.14159f) x += 2 * 3.14159f;
    
    float x2 = x * x;
    float x3 = x2 * x;
    float x5 = x3 * x2;
    float x7 = x5 * x2;
    return x - x3 / 6.0f + x5 / 120.0f - x7 / 5040.0f;
}

float cosf(float x) {
    return sinf(x + 3.14159f / 2.0f);
}

uint64_t __udivdi3(uint64_t a, uint64_t b) {
    if (b == 0) return 0;
    if (a < b) return 0;
    if ((a >> 32) == 0 && (b >> 32) == 0) {
        return (uint32_t)a / (uint32_t)b;
    }

    uint64_t q = 0;
    uint64_t r = 0;
    for (int i = 63; i >= 0; i--) {
        r = (r << 1) | ((a >> i) & 1ULL);
        if (r >= b) {
            r -= b;
            q |= (1ULL << i);
        }
    }
    return q;
}

uint64_t __umoddi3(uint64_t a, uint64_t b) {
    if (b == 0) return 0;
    if (a < b) return a;
    if ((a >> 32) == 0 && (b >> 32) == 0) {
        return (uint32_t)a % (uint32_t)b;
    }

    uint64_t r = 0;
    for (int i = 63; i >= 0; i--) {
        r = (r << 1) | ((a >> i) & 1ULL);
        if (r >= b) {
            r -= b;
        }
    }
    return r;
}

int64_t __divdi3(int64_t a, int64_t b) {
    bool neg = false;
    uint64_t ua = (a < 0) ? (uint64_t)(-(a + 1)) + 1ULL : (uint64_t)a;
    uint64_t ub = (b < 0) ? (uint64_t)(-(b + 1)) + 1ULL : (uint64_t)b;
    if ((a < 0) != (b < 0)) neg = true;
    uint64_t uq = __udivdi3(ua, ub);
    return neg ? (int64_t)(~uq + 1ULL) : (int64_t)uq;
}

int64_t __moddi3(int64_t a, int64_t b) {
    uint64_t ua = (a < 0) ? (uint64_t)(-(a + 1)) + 1ULL : (uint64_t)a;
    uint64_t ub = (b < 0) ? (uint64_t)(-(b + 1)) + 1ULL : (uint64_t)b;
    uint64_t ur = __umoddi3(ua, ub);
    return (a < 0) ? (int64_t)(~ur + 1ULL) : (int64_t)ur;
}