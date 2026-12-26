#include <ucs/console.h>
#include <ucs/serial.h>
#include <ucs/vga.h>
#include <ucs/framebuffer.h>
#include <ucs/keyboard.h>
#include <ucs/cpu.h>

void console_init(void)
{
    serial_init();
    vga_init();
}

void console_clear(void)
{
    vga_clear();
    fb_clear();
    /* ANSI erase-display + cursor-home for serial terminals. */
    static const char ansi_clear[] = "\x1b[2J\x1b[H";
    serial_write(ansi_clear, sizeof(ansi_clear) - 1);
}

void console_putc(char c)
{
    if (c == '\n')
        serial_putc('\r');
    serial_putc(c);
    vga_putc(c);
    fb_putc(c);
}

void console_write(const char *s, size_t len)
{
    for (size_t i = 0; i < len; i++)
        console_putc(s[i]);
}

void console_puts(const char *s)
{
    while (*s)
        console_putc(*s++);
}

int console_getchar_nonblock(void)
{
    int c = keyboard_getc();
    if (c >= 0)
        return c;
    return serial_getc_nonblock();
}

int console_getchar(void)
{
    for (;;) {
        int c = console_getchar_nonblock();
        if (c >= 0)
            return c;
        cpu_idle();
    }
}

int console_columns(void)
{
    if (fb_available())
        return fb_columns();
    return vga_columns();
}

int console_rows(void)
{
    if (fb_available())
        return fb_rows();
    return vga_rows();
}
