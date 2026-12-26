#pragma once

#include <stdarg.h>
#include <stddef.h>

int kvsnprintf(char *buf, size_t size, const char *fmt, va_list ap);
int ksnprintf(char *buf, size_t size, const char *fmt, ...);

/* Formatted output to the kernel console (serial + VGA + framebuffer). */
int kprintf(const char *fmt, ...);
