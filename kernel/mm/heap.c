#include <ucs/heap.h>
#include <ucs/pmm.h>
#include <ucs/vmm.h>
#include <ucs/types.h>
#include <ucs/string.h>
#include <ucs/kprintf.h>

#define HEAP_MAGIC   0x48534355u   /* "UCSH" */
#define HEAP_MIN_GROW (64ULL * 1024)

struct heap_block {
    size_t size;              /* payload size in bytes */
    struct heap_block *next;
    struct heap_block *prev;
    uint32_t used;
    uint32_t magic;
} __attribute__((aligned(16)));

static struct heap_block *heap_head;
static struct heap_block *heap_tail;
static uint64_t heap_mapped;

void heap_init(void)
{
    heap_head = NULL;
    heap_tail = NULL;
    heap_mapped = 0;
}

static int heap_add_region(uint64_t bytes)
{
    bytes = ALIGN_UP(bytes, UCS_PAGE_SIZE);
    uint64_t limit = VMM_HEAP_LIMIT - VMM_HEAP_BASE;
    if (bytes == 0 || heap_mapped + bytes > limit)
        return -1;

    uint64_t old_end = VMM_HEAP_BASE + heap_mapped;
    uint64_t pages = bytes / UCS_PAGE_SIZE;

    for (uint64_t i = 0; i < pages; i++) {
        uint64_t frame = pmm_alloc_frame();
        if (frame == 0)
            return -1;
        if (vmm_map_page(old_end + i * UCS_PAGE_SIZE, frame,
                         VMM_PRESENT | VMM_WRITABLE) != 0) {
            pmm_free_frame(frame);
            return -1;
        }
    }

    struct heap_block *blk = (struct heap_block *)(uintptr_t)old_end;
    blk->size = bytes - sizeof(struct heap_block);
    blk->next = NULL;
    blk->prev = heap_tail;
    blk->used = 0;
    blk->magic = HEAP_MAGIC;

    heap_mapped += bytes;

    if (heap_tail) {
        heap_tail->next = blk;
        heap_tail = blk;
    } else {
        heap_head = heap_tail = blk;
    }

    /* Merge with the previous block if it is free. */
    if (blk->prev && !blk->prev->used) {
        struct heap_block *prev = blk->prev;
        prev->size += sizeof(struct heap_block) + blk->size;
        prev->next = NULL;
        heap_tail = prev;
    }

    return 0;
}

void *kmalloc(size_t size)
{
    if (size == 0)
        return NULL;

    size = ALIGN_UP(size, 16);
    uint64_t limit = VMM_HEAP_LIMIT - VMM_HEAP_BASE;
    if (size > limit - sizeof(struct heap_block))
        return NULL;

    for (;;) {
        for (struct heap_block *blk = heap_head; blk; blk = blk->next) {
            if (blk->used || blk->size < size)
                continue;

            /* Split if the remainder can hold a header and 16 bytes. */
            if (blk->size >= size + sizeof(struct heap_block) + 16) {
                struct heap_block *nb =
                    (struct heap_block *)((uint8_t *)(blk + 1) + size);
                nb->size = blk->size - size - sizeof(struct heap_block);
                nb->next = blk->next;
                nb->prev = blk;
                nb->used = 0;
                nb->magic = HEAP_MAGIC;

                if (nb->next)
                    nb->next->prev = nb;
                else
                    heap_tail = nb;

                blk->next = nb;
                blk->size = size;
            }

            blk->used = 1;
            return (void *)(blk + 1);
        }

        uint64_t needed = ALIGN_UP(size + sizeof(struct heap_block), UCS_PAGE_SIZE);
        uint64_t grow = needed > HEAP_MIN_GROW ? needed : HEAP_MIN_GROW;
        if (heap_mapped + grow > limit) {
            if (limit - heap_mapped < needed)
                return NULL;
            grow = needed;
        }
        if (heap_add_region(grow) != 0)
            return NULL;
    }
}

void *kcalloc(size_t count, size_t size)
{
    if (count != 0 && size > SIZE_MAX / count)
        return NULL;
    size_t total = count * size;
    void *ptr = kmalloc(total);
    if (ptr)
        memset(ptr, 0, total);
    return ptr;
}

void kfree(void *ptr)
{
    if (!ptr)
        return;

    struct heap_block *blk = ((struct heap_block *)ptr) - 1;
    if (blk->magic != HEAP_MAGIC) {
        kprintf("heap: kfree(%p): invalid block\n", ptr);
        return;
    }
    if (!blk->used) {
        kprintf("heap: kfree(%p): double free\n", ptr);
        return;
    }

    blk->used = 0;

    /* Coalesce with the following free block(s). */
    while (blk->next && !blk->next->used) {
        struct heap_block *next = blk->next;
        blk->size += sizeof(struct heap_block) + next->size;
        blk->next = next->next;
        if (blk->next)
            blk->next->prev = blk;
        else
            heap_tail = blk;
    }

    /* Coalesce with the previous block if it is free. */
    if (blk->prev && !blk->prev->used) {
        struct heap_block *prev = blk->prev;
        prev->size += sizeof(struct heap_block) + blk->size;
        prev->next = blk->next;
        if (prev->next)
            prev->next->prev = prev;
        else
            heap_tail = prev;
    }
}

void heap_get_stats(struct heap_stats *out)
{
    uint64_t used = 0;
    uint64_t free_bytes = 0;
    uint64_t blocks = 0;

    for (struct heap_block *blk = heap_head; blk; blk = blk->next) {
        blocks++;
        if (blk->used)
            used += blk->size;
        else
            free_bytes += blk->size;
    }

    out->mapped_bytes = heap_mapped;
    out->used_bytes = used;
    out->free_bytes = free_bytes;
    out->blocks = blocks;
}
