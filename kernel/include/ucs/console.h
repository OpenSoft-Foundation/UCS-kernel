#pragma once

#include <stddef.h>

void console_init(void);
void console_clear(void);      /* clear framebuffer/VGA, ANSI clear serial */
void console_putc(char c);
void console_write(const char *s, size_t len);
void console_puts(const char *s);
int console_getchar(void);  /* blocking; requires interrupts enabled */

/* "console" input available without blocking, for shell/editor polling. */
int console_getchar_nonblock(void);
