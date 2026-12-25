#pragma once

#include <ucs/types.h>
#include <moonshine/bootinfo.h>

#define UCS_NAME    "UCS"
#define UCS_VERSION "0.2.0"
#define UCS_BANNER  "UCS " UCS_VERSION " (x86_64)"

const struct moonshine_bootinfo *kernel_bootinfo(void);
void panic(const char *fmt, ...) NORETURN;
const char *kernel_hostname(void);
int kernel_set_hostname(const char *name);
