#include <ucs/pmm.h>
#include <ucs/types.h>
#include <ucs/string.h>
#include <ucs/kprintf.h>

#define MAX_FRAMES (PMM_MAX_PHYS_ADDR / UCS_PAGE_SIZE)

/* One bit per 4 KiB frame: 1 = used/reserved, 0 = free. */
static uint8_t pmm_bitmap[MAX_FRAMES / 8];
static uint64_t pmm_free_frames;
static uint64_t pmm_usable_bytes;
static uint64_t pmm_total_frames;
static uint64_t pmm_alloc_hint;

extern uint8_t __kernel_start[];
extern uint8_t __kernel_end[];

static inline bool frame_used(uint64_t frame)
{
    return (pmm_bitmap[frame >> 3] & (uint8_t)(1u << (frame & 7))) != 0;
}

static inline void frame_set_used(uint64_t frame)
{
    pmm_bitmap[frame >> 3] |= (uint8_t)(1u << (frame & 7));
}

static inline void frame_set_free(uint64_t frame)
{
    pmm_bitmap[frame >> 3] &= (uint8_t)~(1u << (frame & 7));
}

static void mark_usable_range(uint64_t start, uint64_t end)
{
    if (start >= PMM_MAX_PHYS_ADDR)
        return;
    if (end > PMM_MAX_PHYS_ADDR)
        end = PMM_MAX_PHYS_ADDR;
    if (end <= start)
        return;

    start = ALIGN_UP(start, UCS_PAGE_SIZE);
    end = ALIGN_DOWN(end, UCS_PAGE_SIZE);

    for (uint64_t addr = start; addr < end; addr += UCS_PAGE_SIZE) {
        uint64_t frame = addr / UCS_PAGE_SIZE;
        if (frame_used(frame)) {
            frame_set_free(frame);
            pmm_free_frames++;
        }
    }
}

static void reserve_range(uint64_t start, uint64_t end)
{
    if (end <= start || start >= PMM_MAX_PHYS_ADDR)
        return;
    if (end > PMM_MAX_PHYS_ADDR)
        end = PMM_MAX_PHYS_ADDR;

    start = ALIGN_DOWN(start, UCS_PAGE_SIZE);
    end = ALIGN_UP(end, UCS_PAGE_SIZE);

    for (uint64_t addr = start; addr < end; addr += UCS_PAGE_SIZE) {
        uint64_t frame = addr / UCS_PAGE_SIZE;
        if (frame < MAX_FRAMES && !frame_used(frame)) {
            frame_set_used(frame);
            if (pmm_free_frames > 0)
                pmm_free_frames--;
        }
    }
}

void pmm_init(const struct moonshine_bootinfo *bi)
{
    memset(pmm_bitmap, 0xFF, sizeof(pmm_bitmap));
    pmm_free_frames = 0;
    pmm_usable_bytes = 0;
    pmm_alloc_hint = 0;

    uint32_t count = bi->e820_count;
    if (count > MOONSHINE_E820_MAX)
        count = MOONSHINE_E820_MAX;

    for (uint32_t i = 0; i < count; i++) {
        const struct moonshine_e820_entry *e = &bi->e820[i];
        if (e->type != MOONSHINE_E820_USABLE)
            continue;

        uint64_t start = e->base;
        uint64_t length = e->length;
        if (start >= PMM_MAX_PHYS_ADDR)
            continue;
        if (length > PMM_MAX_PHYS_ADDR - start)
            length = PMM_MAX_PHYS_ADDR - start;

        pmm_usable_bytes += length;
        mark_usable_range(start, start + length);
    }

    /*
     * Reserve:
     *   - the low 1 MiB (BIOS, bootinfo, bootloader, boot page tables, VGA,
     *     EBDA, and the kernel's early page tables)
     *   - the kernel image including its BSS
     */
    reserve_range(0, 0x100000);

    uint64_t kernel_start = bi->kernel_phys;
    uint64_t kernel_end = kernel_start + bi->kernel_size;
    uint64_t bss_end = (uint64_t)(uintptr_t)__kernel_end;
    if (bss_end > kernel_end)
        kernel_end = bss_end;
    reserve_range(kernel_start, kernel_end);

    pmm_total_frames = pmm_usable_bytes / UCS_PAGE_SIZE;
    /* Start allocations at frame 1025 (> 1 MiB) so frame 1024
     * (physical address 0x400000, inside the identity-mapped low user
     * range) is not handed out before it is needed there by a user program.
     */
    pmm_alloc_hint = 1025;
}

uint64_t pmm_alloc_frame(void)
{
    for (int pass = 0; pass < 2; pass++) {
        uint64_t begin = (pass == 0) ? pmm_alloc_hint : 0;
        uint64_t end = (pass == 0) ? MAX_FRAMES : pmm_alloc_hint;

        for (uint64_t frame = begin; frame < end; frame++) {
            if (!frame_used(frame)) {
                frame_set_used(frame);
                if (pmm_free_frames > 0)
                    pmm_free_frames--;
                pmm_alloc_hint = (frame + 1 < MAX_FRAMES) ? frame + 1 : 0;

                uint64_t phys = frame * UCS_PAGE_SIZE;
                memset((void *)(uintptr_t)phys, 0, UCS_PAGE_SIZE);
                return phys;
            }
        }
    }
    return 0;
}

void pmm_free_frame(uint64_t phys)
{
    if (phys == 0 || (phys & (UCS_PAGE_SIZE - 1)) != 0)
        return;
    uint64_t frame = phys / UCS_PAGE_SIZE;
    if (frame >= MAX_FRAMES)
        return;
    if (frame_used(frame)) {
        frame_set_free(frame);
        pmm_free_frames++;
        if (frame < pmm_alloc_hint)
            pmm_alloc_hint = frame;
    }
}

void pmm_get_stats(struct pmm_stats *out)
{
    uint64_t free_bytes = pmm_free_frames * UCS_PAGE_SIZE;
    out->usable_bytes = pmm_usable_bytes;
    out->free_bytes = free_bytes;
    out->used_bytes = pmm_usable_bytes > free_bytes ? pmm_usable_bytes - free_bytes : 0;
    out->free_frames = pmm_free_frames;
    out->total_frames = pmm_total_frames;
}
