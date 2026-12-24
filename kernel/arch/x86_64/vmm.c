#include <ucs/vmm.h>
#include <ucs/types.h>
#include <ucs/pmm.h>
#include <ucs/io.h>
#include <ucs/kprintf.h>

static uint64_t kernel_pml4_phys;

static inline uint64_t *table_ptr(uint64_t entry)
{
    return (uint64_t *)(uintptr_t)(entry & VMM_ADDR_MASK);
}

static inline uint64_t *pml4_table(void)
{
    return table_ptr(read_cr3());
}

static inline void flush_tlb_all(void)
{
    write_cr3(read_cr3());
}

/* Split a 2 MiB huge page into a page table of 4 KiB pages. */
static int split_huge_pde(uint64_t *pde, uint64_t newer_user_flag)
{
    uint64_t huge = *pde;
    if ((huge & VMM_HUGE) == 0)
        return 0;
    if ((huge & VMM_PRESENT) == 0) {
        *pde = 0;
        return 0;
    }

    uint64_t frame = pmm_alloc_frame();
    if (frame == 0)
        return -1;

    uint64_t *pt = table_ptr(frame);
    uint64_t base = huge & 0x000FFFFFFFE00000ULL;
    uint64_t flags = (huge & (VMM_PRESENT | VMM_WRITABLE | VMM_USER |
                              VMM_PWT | VMM_PCD | VMM_GLOBAL)) | VMM_PRESENT;

    for (uint64_t i = 0; i < 512; i++)
        pt[i] = (base + i * UCS_PAGE_SIZE) | flags;

    *pde = (frame & VMM_ADDR_MASK) | VMM_PRESENT | VMM_WRITABLE |
           (huge & VMM_USER) | newer_user_flag;

    flush_tlb_all();
    return 0;
}

/*
 * Walk the page tables for virt. If create is true, allocate missing
 * intermediate tables. The USER bit is propagated to intermediate entries
 * when a user-accessible mapping is requested.
 */
static uint64_t *get_pte(uint64_t virt, bool create, bool user)
{
    uint64_t user_flag = user ? VMM_USER : 0;
    uint64_t *pml4 = pml4_table();

    uint64_t *entry = &pml4[(virt >> 39) & 0x1FF];
    if ((*entry & VMM_PRESENT) == 0) {
        if (!create)
            return NULL;
        uint64_t frame = pmm_alloc_frame();
        if (frame == 0)
            return NULL;
        *entry = (frame & VMM_ADDR_MASK) | VMM_PRESENT | VMM_WRITABLE | user_flag;
    } else if (user) {
        *entry |= VMM_USER;
    }

    uint64_t *pdpt = table_ptr(*entry);
    entry = &pdpt[(virt >> 30) & 0x1FF];
    if ((*entry & VMM_PRESENT) == 0) {
        if (!create)
            return NULL;
        uint64_t frame = pmm_alloc_frame();
        if (frame == 0)
            return NULL;
        *entry = (frame & VMM_ADDR_MASK) | VMM_PRESENT | VMM_WRITABLE | user_flag;
    } else if (*entry & VMM_HUGE) {
        /* 1 GiB pages are not used by the bootloader and not supported here. */
        return NULL;
    } else if (user) {
        *entry |= VMM_USER;
    }

    uint64_t *pd = table_ptr(*entry);
    entry = &pd[(virt >> 21) & 0x1FF];
    if (*entry & VMM_HUGE) {
        /* Huge pages are never user-accessible here; only split when asked
         * to create/map into this range. */
        if (!create)
            return NULL;
        if (split_huge_pde(entry, user_flag) != 0)
            return NULL;
    }
    if ((*entry & VMM_PRESENT) == 0) {
        if (!create)
            return NULL;
        uint64_t frame = pmm_alloc_frame();
        if (frame == 0)
            return NULL;
        *entry = (frame & VMM_ADDR_MASK) | VMM_PRESENT | VMM_WRITABLE | user_flag;
    } else if (user) {
        *entry |= VMM_USER;
    }

    uint64_t *pt = table_ptr(*entry);
    return &pt[(virt >> 12) & 0x1FF];
}

void vmm_init(void)
{
    kernel_pml4_phys = read_cr3() & VMM_ADDR_MASK;

    /* Make the kernel respect read-only pages (CR0.WP). */
    write_cr0(read_cr0() | (1ULL << 16));
}

uint64_t vmm_kernel_pml4(void)
{
    return kernel_pml4_phys;
}

int vmm_map_page(uint64_t virt, uint64_t phys, uint64_t flags)
{
    if ((virt & (UCS_PAGE_SIZE - 1)) != 0 || (phys & (UCS_PAGE_SIZE - 1)) != 0)
        return -1;

    uint64_t *pte = get_pte(virt, true, (flags & VMM_USER) != 0);
    if (!pte)
        return -1;

    *pte = (phys & VMM_ADDR_MASK) | (flags & ~VMM_ADDR_MASK) | VMM_PRESENT;
    invlpg(virt);
    return 0;
}

int vmm_unmap_page(uint64_t virt, uint64_t *old_phys)
{
    uint64_t *pte = get_pte(virt, false, false);
    if (!pte || (*pte & VMM_PRESENT) == 0)
        return -1;

    if (old_phys)
        *old_phys = *pte & VMM_ADDR_MASK;
    *pte = 0;
    invlpg(virt);
    return 0;
}

uint64_t vmm_get_phys(uint64_t virt)
{
    uint64_t *pml4 = pml4_table();
    uint64_t entry = pml4[(virt >> 39) & 0x1FF];
    if ((entry & VMM_PRESENT) == 0)
        return 0;

    uint64_t *pdpt = table_ptr(entry);
    entry = pdpt[(virt >> 30) & 0x1FF];
    if ((entry & VMM_PRESENT) == 0)
        return 0;
    if (entry & VMM_HUGE)
        return (entry & 0x000FFFFFC0000000ULL) | (virt & 0x3FFFFFFFULL);

    uint64_t *pd = table_ptr(entry);
    entry = pd[(virt >> 21) & 0x1FF];
    if ((entry & VMM_PRESENT) == 0)
        return 0;
    if (entry & VMM_HUGE)
        return (entry & 0x000FFFFFFFE00000ULL) | (virt & 0x1FFFFFULL);

    uint64_t *pt = table_ptr(entry);
    entry = pt[(virt >> 12) & 0x1FF];
    if ((entry & VMM_PRESENT) == 0)
        return 0;

    return (entry & VMM_ADDR_MASK) | (virt & (UCS_PAGE_SIZE - 1));
}

int vmm_user_range_ok(uint64_t virt, uint64_t len)
{
    if (len == 0)
        return 1;
    if (virt + len < virt)
        return 0;

    uint64_t start = ALIGN_DOWN(virt, UCS_PAGE_SIZE);
    uint64_t end = ALIGN_UP(virt + len, UCS_PAGE_SIZE);

    for (uint64_t addr = start; addr < end; addr += UCS_PAGE_SIZE) {
        uint64_t *pte = get_pte(addr, false, false);
        if (!pte || (*pte & (VMM_PRESENT | VMM_USER)) != (VMM_PRESENT | VMM_USER))
            return 0;
    }
    return 1;
}
