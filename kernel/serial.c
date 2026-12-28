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

int kstrcmp(const char *a, const char *b) {
    while (*a && (*a == *b)) {
        a++;
        b++;
    }
    return (int)(unsigned char)*a - (int)(unsigned char)*b;
}

int kstrncmp(const char *a, const char *b, size_t n) {
    while (n > 0 && *a && (*a == *b)) {
        a++;
        b++;
        n--;
    }
    if (n == 0) return 0;
    return (int)(unsigned char)*a - (int)(unsigned char)*b;
}

char *kstrcpy(char *dst, const char *src) {
    char *d = dst;
    while ((*d++ = *src++) != '\0') {}
    return dst;
}

char *kstrncpy(char *dst, const char *src, size_t n) {
    size_t i = 0;
    for (; i < n && src[i] != '\0'; i++) {
        dst[i] = src[i];
    }
    for (; i < n; i++) {
        dst[i] = '\0';
    }
    return dst;
}

const char *kstrchr(const char *s, int c) {
    char ch = (char)c;
    while (*s) {
        if (*s == ch) return s;
        s++;
    }
    return (ch == '\0') ? s : NULL;
}

void *memset(void *dst, int c, size_t n) { return kmemset(dst, c, n); }
void *memcpy(void *dst, const void *src, size_t n) { return kmemcpy(dst, src, n); }
int   memcmp(const void *a, const void *b, size_t n) { return kmemcmp(a, b, n); }

typedef struct fmt_sink {
    void (*putc)(void *ctx, char c);
    void *ctx;
    int   count;
} fmt_sink_t;

static inline void sink_putc(fmt_sink_t *s, char c) {
    s->putc(s->ctx, c);
    s->count++;
}

static inline void sink_puts(fmt_sink_t *s, const char *str) {
    while (*str) {
        sink_putc(s, *str++);
    }
}

static void emit_uint(fmt_sink_t *s, uint64_t val, unsigned base, bool upper, int width, char pad) {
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
        sink_putc(s, buf[--idx]);
    }
}

static void vformat(fmt_sink_t *s, const char *fmt, va_list ap) {
    for (const char *p = fmt; *p != '\0'; p++) {
        if (*p != '%') {
            sink_putc(s, *p);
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
            sink_putc(s, '%');
            break;
        case 'c': {
            char c = (char)va_arg(ap, int);
            sink_putc(s, c);
            break;
        }
        case 's': {
            const char *str = va_arg(ap, const char *);
            if (!str) str = "(null)";
            int len = (int)kstrlen(str);
            if (!left_align) {
                for (int i = len; i < width; i++) sink_putc(s, ' ');
            }
            sink_puts(s, str);
            if (left_align) {
                for (int i = len; i < width; i++) sink_putc(s, ' ');
            }
            break;
        }
        case 'd':
        case 'i': {
            int64_t v = is_long ? va_arg(ap, int64_t) : (int64_t)va_arg(ap, int);
            if (v < 0) {
                sink_putc(s, '-');
                emit_uint(s, (uint64_t)(-(v + 1)) + 1ULL, 10, false, width > 0 ? width - 1 : 0, pad);
            } else {
                emit_uint(s, (uint64_t)v, 10, false, width, pad);
            }
            break;
        }
        case 'u': {
            uint64_t v = is_long ? va_arg(ap, uint64_t) : (uint64_t)va_arg(ap, unsigned int);
            emit_uint(s, v, 10, false, width, pad);
            break;
        }
        case 'x':
        case 'X': {
            uint64_t v = is_long ? va_arg(ap, uint64_t) : (uint64_t)va_arg(ap, unsigned int);
            emit_uint(s, v, 16, *p == 'X', width, pad);
            break;
        }
        case 'p': {
            uintptr_t v = (uintptr_t)va_arg(ap, void *);
            sink_puts(s, "0x");
            emit_uint(s, (uint64_t)v, 16, false, 16, '0');
            break;
        }
        default:
            sink_putc(s, '%');
            sink_putc(s, *p);
            break;
        }
    }
}

static void serial_sink_putc(void *ctx, char c) {
    REX_UNUSED(ctx);
    hal_serial_putc(c);
}

void kvprintf(const char *fmt, va_list ap) {
    fmt_sink_t s = { .putc = serial_sink_putc, .ctx = NULL, .count = 0 };
    vformat(&s, fmt, ap);
}

void kprintf(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    kvprintf(fmt, ap);
    va_end(ap);
}

typedef struct buf_ctx {
    char  *buf;
    size_t cap;
    size_t pos;
} buf_ctx_t;

static void buf_sink_putc(void *ctx, char c) {
    buf_ctx_t *b = (buf_ctx_t *)ctx;
    if (b->cap > 0 && b->pos + 1 < b->cap) {
        b->buf[b->pos++] = c;
    }
}

int kvsnprintf(char *buf, size_t cap, const char *fmt, va_list ap) {
    buf_ctx_t bc = { .buf = buf, .cap = cap, .pos = 0 };
    fmt_sink_t s = { .putc = buf_sink_putc, .ctx = &bc, .count = 0 };
    vformat(&s, fmt, ap);
    if (cap > 0) {
        buf[bc.pos] = '\0';
    }
    return s.count;
}

int ksnprintf(char *buf, size_t cap, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int r = kvsnprintf(buf, cap, fmt, ap);
    va_end(ap);
    return r;
}
