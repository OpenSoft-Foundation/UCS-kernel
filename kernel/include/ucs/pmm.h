#pragma once

#include <stdint.h>
#include <moonshine/bootinfo.h>

#define PMM_MAX_PHYS_ADDR (4ULL * 1024 * 1024 * 1024)

struct pmm_stats {
    uint64_t usable_bytes;
    uint64_t free_bytes;
    uint64_t used_bytes;
    uint64_t free_frames;
    uint64_t total_frames;
};

void pmm_init(const struct moonshine_bootinfo *bi);
uint64_t pmm_alloc_frame(void);       /* returns 0 on failure; frame is zeroed */
void pmm_free_frame(uint64_t phys);
void pmm_get_stats(struct pmm_stats *out);
