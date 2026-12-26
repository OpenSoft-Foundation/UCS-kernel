#include <ucs/klog.h>
#include <ucs/kprintf.h>
#include <ucs/console.h>
#include <ucs/string.h>
#include <stdarg.h>
#include <stddef.h>

#define KLOG_SIZE (16 * 1024)  /* 16 KiB */
#define KLOG_LINE_MAX 128

static char klog_buf[KLOG_SIZE];
static size_t klog_len = 0;

int klog_init(void)
{
    klog_len = 0;
    return 0;
}

void klog_write(const char *s, size_t len)
{
    if (klog_len + len > KLOG_SIZE)
        len = KLOG_SIZE - klog_len;
    if (len == 0)
        return;
    memcpy(klog_buf + klog_len, s, len);
    klog_len += len;
}

void klog_printf(const char *fmt, ...)
{
    char buf[KLOG_LINE_MAX];
    va_list ap;
    va_start(ap, fmt);
    int n = kvsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (n < 0)
        return;
    klog_write(buf, (size_t)n);
}

void klog_dump(void)
{
    for (size_t i = 0; i < klog_len; i++)
        console_putc(klog_buf[i]);
}

void klog_clear(void)
{
    klog_len = 0;
}
