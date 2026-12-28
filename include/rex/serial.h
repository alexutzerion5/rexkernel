#pragma once

#include <rex/types.h>

void   kprintf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void   kvprintf(const char *fmt, va_list ap);
int    ksnprintf(char *buf, size_t cap, const char *fmt, ...) __attribute__((format(printf, 3, 4)));
int    kvsnprintf(char *buf, size_t cap, const char *fmt, va_list ap);
