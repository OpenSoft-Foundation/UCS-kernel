#pragma once

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

typedef uint64_t phys_addr_t;
typedef uint64_t virt_addr_t;

#define UCS_PAGE_SIZE 4096ULL
#define UCS_PAGE_MASK (~(UCS_PAGE_SIZE - 1ULL))

#define ALIGN_UP(x, a)   (((x) + ((a) - 1ULL)) & ~((a) - 1ULL))
#define ALIGN_DOWN(x, a) ((x) & ~((a) - 1ULL))
#define ARRAY_LEN(a)     (sizeof(a) / sizeof((a)[0]))

#define PACKED           __attribute__((packed))
#define NORETURN         __attribute__((noreturn))
#define UNUSED(x)        ((void)(x))
