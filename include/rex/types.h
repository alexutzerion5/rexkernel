#pragma once

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <stdarg.h>

typedef intptr_t ssize_t;

#define REX_CACHELINE_SIZE 64
#define REX_CACHE_ALIGNED  __attribute__((aligned(REX_CACHELINE_SIZE)))
#define REX_PAGE_SIZE      4096UL
#define REX_PAGE_SHIFT     12UL
#define REX_PAGE_MASK      (~(REX_PAGE_SIZE - 1UL))

#define REX_LIKELY(x)      __builtin_expect(!!(x), 1)
#define REX_UNLIKELY(x)    __builtin_expect(!!(x), 0)
#define REX_UNUSED(x)      ((void)(x))
#define REX_ARRAY_LEN(a)   (sizeof(a) / sizeof((a)[0]))

#define REX_ALIGN_UP(v, a)   (((uintptr_t)(v) + ((uintptr_t)(a) - 1UL)) & ~((uintptr_t)(a) - 1UL))
#define REX_ALIGN_DOWN(v, a) ((uintptr_t)(v) & ~((uintptr_t)(a) - 1UL))

static inline int rex_ctz64(uint64_t x) {
    return __builtin_ctzll(x);
}

static inline int rex_clz64(uint64_t x) {
    return __builtin_clzll(x);
}

static inline int rex_popcnt64(uint64_t x) {
    return __builtin_popcountll(x);
}

static inline void rex_compiler_barrier(void) {
    __asm__ volatile("" ::: "memory");
}

void  *kmemset(void *dst, int c, size_t n);
void  *kmemcpy(void *dst, const void *src, size_t n);
int    kmemcmp(const void *a, const void *b, size_t n);
size_t kstrlen(const char *s);
int    kstrcmp(const char *a, const char *b);
int    kstrncmp(const char *a, const char *b, size_t n);
char  *kstrcpy(char *dst, const char *src);
char  *kstrncpy(char *dst, const char *src, size_t n);
const char *kstrchr(const char *s, int c);
