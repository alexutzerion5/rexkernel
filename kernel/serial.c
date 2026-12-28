#include <rex/serial.h>
#include <rex/hal.h>
#include <rex/types.h>

void *kmemset(void *dst, int c, size_t n) {
    uint8_t *p = (uint8_t *)dst;
    uint8_t v = (uint8_t)c;
    while (n--) {
        *p++ = v;
    }
    return dst;
}

void *kmemcpy(void *dst, const void *src, size_t n) {
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    while (n--) {
        *d++ = *s++;
    }
    return dst;
}

int kmemcmp(const void *a, const void *b, size_t n) {
    const uint8_t *pa = (const uint8_t *)a;
    const uint8_t *pb = (const uint8_t *)b;
    while (n--) {
        if (*pa != *pb) {
            return (int)*pa - (int)*pb;
        }
        pa++;
        pb++;
    }
    return 0;
}

size_t kstrlen(const char *s) {
    size_t n = 0;
    while (s[n] != '\0') {
        n++;
    }
    return n;
}

void *memset(void *dst, int c, size_t n) { return kmemset(dst, c, n); }
void *memcpy(void *dst, const void *src, size_t n) { return kmemcpy(dst, src, n); }
int   memcmp(const void *a, const void *b, size_t n) { return kmemcmp(a, b, n); }

static void emit_uint(uint64_t val, unsigned base, bool upper, int width, char pad) {
    char buf[32];
    const char *digits = upper ? "0123456789ABCDEF" : "0123456789abcdef";
    int idx = 0;
    if (val == 0) {
        buf[idx++] = '0';
    } else {
        while (val > 0) {
            buf[idx++] = digits[val % base];
            val /= base;
        }
    }
    while (idx < width) {
        buf[idx++] = pad;
    }
    while (idx > 0) {
        hal_serial_putc(buf[--idx]);
    }
}

void kvprintf(const char *fmt, va_list ap) {
    for (const char *p = fmt; *p != '\0'; p++) {
        if (*p != '%') {
            hal_serial_putc(*p);
            continue;
        }
        p++;
        if (*p == '\0') break;

        bool left_align = false;
        char pad = ' ';
        while (*p == '-' || *p == '0') {
            if (*p == '-') left_align = true;
            if (*p == '0') pad = '0';
            p++;
        }
        int width = 0;
        while (*p >= '0' && *p <= '9') {
            width = width * 10 + (*p - '0');
            p++;
        }

        bool is_long = false;
        if (*p == 'l') {
            is_long = true;
            p++;
            if (*p == 'l') p++;
        } else if (*p == 'z') {
            is_long = true;
            p++;
        }

        switch (*p) {
        case '%':
            hal_serial_putc('%');
            break;
        case 'c': {
            char c = (char)va_arg(ap, int);
            hal_serial_putc(c);
            break;
        }
        case 's': {
            const char *s = va_arg(ap, const char *);
            if (!s) s = "(null)";
            int len = (int)kstrlen(s);
            if (!left_align) {
                for (int i = len; i < width; i++) hal_serial_putc(' ');
            }
            hal_serial_puts(s);
            if (left_align) {
                for (int i = len; i < width; i++) hal_serial_putc(' ');
            }
            break;
        }
        case 'd':
        case 'i': {
            int64_t v = is_long ? va_arg(ap, int64_t) : (int64_t)va_arg(ap, int);
            if (v < 0) {
                hal_serial_putc('-');
                emit_uint((uint64_t)(-(v + 1)) + 1ULL, 10, false, width > 0 ? width - 1 : 0, pad);
            } else {
                emit_uint((uint64_t)v, 10, false, width, pad);
            }
            break;
        }
        case 'u': {
            uint64_t v = is_long ? va_arg(ap, uint64_t) : (uint64_t)va_arg(ap, unsigned int);
            emit_uint(v, 10, false, width, pad);
            break;
        }
        case 'x':
        case 'X': {
            uint64_t v = is_long ? va_arg(ap, uint64_t) : (uint64_t)va_arg(ap, unsigned int);
            emit_uint(v, 16, *p == 'X', width, pad);
            break;
        }
        case 'p': {
            uintptr_t v = (uintptr_t)va_arg(ap, void *);
            hal_serial_puts("0x");
            emit_uint((uint64_t)v, 16, false, 16, '0');
            break;
        }
        default:
            hal_serial_putc('%');
            hal_serial_putc(*p);
            break;
        }
    }
}

void kprintf(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    kvprintf(fmt, ap);
    va_end(ap);
}
