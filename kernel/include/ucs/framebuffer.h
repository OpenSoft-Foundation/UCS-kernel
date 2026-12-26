#pragma once

#include <stddef.h>
#include <stdint.h>
#include <moonshine/bootinfo.h>

void fb_init(const struct moonshine_framebuffer *info);
int fb_available(void);
void fb_clear(void);
void fb_putc(char c);
void fb_write(const char *s, size_t len);
int fb_columns(void);
int fb_rows(void);
