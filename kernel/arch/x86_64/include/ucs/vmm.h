#pragma once

#include <stdint.h>

#define VMM_PRESENT  (1ULL << 0)
#define VMM_WRITABLE (1ULL << 1)
#define VMM_USER     (1ULL << 2)
#define VMM_PWT      (1ULL << 3)
#define VMM_PCD      (1ULL << 4)
#define VMM_ACCESSED (1ULL << 5)
#define VMM_DIRTY    (1ULL << 6)
#define VMM_HUGE     (1ULL << 7)
#define VMM_GLOBAL   (1ULL << 8)
#define VMM_NX       (1ULL << 63)

#define VMM_ADDR_MASK 0x000FFFFFFFFFF000ULL

/* Address space layout (all identity mapped by Moonshine for 0..4 GiB). */
#define VMM_USER_BASE   0x0000000000400000ULL
#define VMM_HEAP_BASE   0xFFFF800000000000ULL
#define VMM_HEAP_LIMIT  (VMM_HEAP_BASE + 256ULL * 1024 * 1024)

void vmm_init(void);
uint64_t vmm_kernel_pml4(void);

/* Returns 0 on success, -1 on failure. */
int vmm_map_page(uint64_t virt, uint64_t phys, uint64_t flags);
int vmm_unmap_page(uint64_t virt, uint64_t *old_phys);
uint64_t vmm_get_phys(uint64_t virt);

/* True if every page touched by [virt, virt+len) is present and user-accessible. */
int vmm_user_range_ok(uint64_t virt, uint64_t len);
