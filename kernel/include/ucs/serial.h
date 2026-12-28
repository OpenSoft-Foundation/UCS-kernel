#pragma once

#include <stddef.h>
#include <stdint.h>

struct driver;   /* forward declared in <ucs/driver.h> */

void serial_init(void);
void serial_putc(char c);
void serial_write(const char *s, size_t len);
int serial_getc_nonblock(void);   /* -1 if none */

/* Generic driver wrapper for COM1 serial ("com1"), defined in serial.c. */
extern struct driver serial_driver;
