#pragma once

#include <stddef.h>
#include <stdint.h>

struct heap_stats {
    uint64_t mapped_bytes;
    uint64_t used_bytes;
    uint64_t free_bytes;
    uint64_t blocks;
};

void heap_init(void);
void *kmalloc(size_t size);
void *kcalloc(size_t count, size_t size);
void kfree(void *ptr);
void heap_get_stats(struct heap_stats *out);
