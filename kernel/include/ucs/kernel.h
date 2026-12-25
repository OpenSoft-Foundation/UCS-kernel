#pragma once

#include <ucs/types.h>
#include <moonshine/bootinfo.h>

#if defined(__has_include)
# if __has_include(<ucs_version.h>)
#  include <ucs_version.h>
# endif
#endif

#define UCS_NAME    "UCS"
#ifndef UCS_VERSION
#define UCS_VERSION "unstable-unknown"
#endif
#ifndef UCS_GIT_COMMIT
#define UCS_GIT_COMMIT "unknown"
#endif
#define UCS_CREDIT  "OpenSoft Foundation"
#define UCS_BANNER  "UCS " UCS_VERSION " (x86_64)"

const struct moonshine_bootinfo *kernel_bootinfo(void);
void panic(const char *fmt, ...) NORETURN;
const char *kernel_hostname(void);
int kernel_set_hostname(const char *name);
