#include <ucs/kprintf.h>
#include <ucs/console.h>
#include <ucs/string.h>
#include <stdint.h>

struct out_stream {
    char *buf;
    size_t size;
    size_t pos;
};

static void out_char(struct out_stream *o, char c)
{
    if (o->size > 0 && o->pos + 1 < o->size)
        o->buf[o->pos] = c;
    o->pos++;
}

static void out_str(struct out_stream *o, const char *s, size_t len)
{
    for (size_t i = 0; i < len; i++)
        out_char(o, s[i]);
}

static int is_digit(char c)
{
    return c >= '0' && c <= '9';
}

enum length_mod {
    LEN_INT,
    LEN_LONG,
    LEN_LONGLONG,
    LEN_SIZE,
};

static unsigned long long fetch_unsigned(va_list *ap, enum length_mod len)
{
    switch (len) {
    case LEN_LONG:
        return va_arg(*ap, unsigned long);
    case LEN_LONGLONG:
        return va_arg(*ap, unsigned long long);
    case LEN_SIZE:
        return (unsigned long long)va_arg(*ap, size_t);
    case LEN_INT:
    default:
        return (unsigned long long)va_arg(*ap, unsigned int);
    }
}

static long long fetch_signed(va_list *ap, enum length_mod len)
{
    switch (len) {
    case LEN_LONG:
        return va_arg(*ap, long);
    case LEN_LONGLONG:
        return va_arg(*ap, long long);
    case LEN_SIZE:
        return (long long)va_arg(*ap, size_t);
    case LEN_INT:
    default:
        return (long long)va_arg(*ap, int);
    }
}

int kvsnprintf(char *buf, size_t size, const char *fmt, va_list ap)
{
    struct out_stream o = { .buf = buf, .size = size, .pos = 0 };
    va_list args;
    va_copy(args, ap);

    while (*fmt) {
        char c = *fmt++;
        if (c != '%') {
            out_char(&o, c);
            continue;
        }
        if (!*fmt) {
            out_char(&o, '%');
            break;
        }

        int left = 0;
        int zero = 0;
        for (;;) {
            if (*fmt == '-') {
                left = 1;
                fmt++;
            } else if (*fmt == '0') {
                zero = 1;
                fmt++;
            } else {
                break;
            }
        }

        int width = 0;
        while (is_digit(*fmt)) {
            width = width * 10 + (*fmt - '0');
            fmt++;
        }

        enum length_mod len = LEN_INT;
        if (*fmt == 'l') {
            fmt++;
            if (*fmt == 'l') {
                len = LEN_LONGLONG;
                fmt++;
            } else {
                len = LEN_LONG;
            }
        } else if (*fmt == 'z') {
            len = LEN_SIZE;
            fmt++;
        }

        char spec = *fmt++;
        char tmp[32];
        const char *prefix = "";
        int prefix_len = 0;
        const char *body = tmp;
        int body_len = 0;
        char sign = 0;

        switch (spec) {
        case '%':
            out_char(&o, '%');
            continue;

        case 'c': {
            char ch = (char)va_arg(args, int);
            tmp[0] = ch;
            body = tmp;
            body_len = 1;
            break;
        }

        case 's': {
            const char *s = va_arg(args, const char *);
            if (!s)
                s = "(null)";
            body = s;
            body_len = (int)strnlen(s, 1u << 20);
            break;
        }

        case 'd':
        case 'i': {
            long long v = fetch_signed(&args, len);
            unsigned long long uv;
            if (v < 0) {
                sign = '-';
                uv = (unsigned long long)(-(v + 1)) + 1ULL;
            } else {
                sign = '+';
                uv = (unsigned long long)v;
            }
            int n = 0;
            do {
                tmp[sizeof(tmp) - 1 - n++] = (char)('0' + (uv % 10));
                uv /= 10;
            } while (uv);
            body = &tmp[sizeof(tmp) - n];
            body_len = n;
            /* For positive signed numbers, only show sign when explicitly requested?
             * Standard printf has no '+' unless flagged; we don't support '+', so
             * hide the '+' marker we used internally. */
            if (sign == '+')
                sign = 0;
            break;
        }

        case 'u':
        case 'x':
        case 'X': {
            unsigned long long v = fetch_unsigned(&args, len);
            unsigned base = (spec == 'u') ? 10u : 16u;
            const char *digits = (spec == 'X') ? "0123456789ABCDEF" : "0123456789abcdef";
            int n = 0;
            do {
                tmp[sizeof(tmp) - 1 - n++] = digits[v % base];
                v /= base;
            } while (v);
            body = &tmp[sizeof(tmp) - n];
            body_len = n;
            break;
        }

        case 'p': {
            uint64_t v = (uint64_t)(uintptr_t)va_arg(args, void *);
            const char *digits = "0123456789abcdef";
            for (int i = 0; i < 16; i++)
                tmp[i] = digits[(v >> (60 - 4 * i)) & 0xFULL];
            body = tmp;
            body_len = 16;
            prefix = "0x";
            prefix_len = 2;
            zero = 1;
            width = 16;
            break;
        }

        default:
            out_char(&o, '%');
            out_char(&o, spec);
            continue;
        }

        int total = prefix_len + (sign ? 1 : 0) + body_len;
        int pad = width > total ? width - total : 0;

        if (!left && pad > 0 && !zero) {
            for (int i = 0; i < pad; i++)
                out_char(&o, ' ');
        }
        if (prefix_len)
            out_str(&o, prefix, (size_t)prefix_len);
        if (sign)
            out_char(&o, sign);
        if (!left && pad > 0 && zero) {
            for (int i = 0; i < pad; i++)
                out_char(&o, '0');
        }
        out_str(&o, body, (size_t)body_len);
        if (left && pad > 0) {
            for (int i = 0; i < pad; i++)
                out_char(&o, ' ');
        }
    }

    va_end(args);
    if (size > 0)
        buf[o.pos < size ? o.pos : size - 1] = '\0';
    return (int)o.pos;
}

int ksnprintf(char *buf, size_t size, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int n = kvsnprintf(buf, size, fmt, ap);
    va_end(ap);
    return n;
}

int kprintf(const char *fmt, ...)
{
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    int n = kvsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    console_write(buf, strnlen(buf, sizeof(buf)));
    return n;
}
