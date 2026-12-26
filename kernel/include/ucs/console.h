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

/* Active terminal dimensions in characters. Backed by the framebuffer text
 * grid when a VBE framebuffer is active, otherwise the fixed VGA 80x25 text
 * console. Serial has no real geometry; callers should use the video
 * dimensions above. Returns 0 if not yet initialized. */
int console_columns(void);
int console_rows(void);
