#pragma once

#include <stddef.h>
#include <stdint.h>

void serial_init(void);
void serial_putc(char c);
void serial_write(const char *s, size_t len);
int serial_getc_nonblock(void);   /* -1 if none */
