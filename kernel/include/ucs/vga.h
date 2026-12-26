#pragma once

#include <stddef.h>
#include <stdint.h>

void vga_init(void);
void vga_clear(void);
void vga_putc(char c);
void vga_write(const char *s, size_t len);
void vga_set_attr(uint8_t attr);
uint8_t vga_get_attr(void);

/* Fixed VGA text console geometry (80 columns x 25 rows). */
int vga_columns(void);
int vga_rows(void);
