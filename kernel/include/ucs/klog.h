#pragma once

#include <stdarg.h>
#include <stddef.h>

/* Kernel log buffer API */
int klog_init(void);
void klog_write(const char *s, size_t len);
void klog_printf(const char *fmt, ...);
void klog_dump(void);
void klog_clear(void);
