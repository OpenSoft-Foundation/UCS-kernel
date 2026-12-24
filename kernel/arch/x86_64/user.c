#include <ucs/user.h>
#include <ucs/types.h>
#include <ucs/string.h>
#include <ucs/kprintf.h>
#include <ucs/console.h>
#include <ucs/pmm.h>
#include <ucs/vmm.h>
#include <ucs/gdt.h>

#define USER_PROGRAM_BASE 0x400000ULL
#define USER_STACK_TOP    0x800000ULL
#define USER_STACK_PAGES  2ULL
#define USER_STACK_BASE   (USER_STACK_TOP - USER_STACK_PAGES * UCS_PAGE_SIZE)
#define USER_MAX_MAPPINGS 64

#define SYS_WRITE 1
#define SYS_EXIT  2

extern const uint8_t user_hello_start[];
extern const uint8_t user_hello_end[];
extern uint8_t boot_stack_top[];

extern void user_mode_enter(uint64_t entry, uint64_t user_rsp);
extern void user_mode_resume(void);

/* Dedicated kernel stack used when the CPU takes int 0x80 from ring 3. */
static uint8_t user_syscall_stack[32768] __attribute__((aligned(16)));

static uint64_t user_mapped_virt[USER_MAX_MAPPINGS];
static uint64_t user_mapped_count;
static volatile uint64_t user_exit_code;
static volatile bool user_active;

static int map_user_page(uint64_t virt)
{
    if (user_mapped_count >= USER_MAX_MAPPINGS)
        return -1;

    uint64_t frame = pmm_alloc_frame();
    if (frame == 0)
        return -1;
    if (vmm_map_page(virt, frame, VMM_PRESENT | VMM_WRITABLE | VMM_USER) != 0) {
        pmm_free_frame(frame);
        return -1;
    }
    user_mapped_virt[user_mapped_count++] = virt;
    return 0;
}

static void cleanup_user_mappings(void)
{
    for (uint64_t i = 0; i < user_mapped_count; i++) {
        uint64_t phys = 0;
        if (vmm_unmap_page(user_mapped_virt[i], &phys) == 0 && phys != 0)
            pmm_free_frame(phys);
    }
    user_mapped_count = 0;
}

void syscall_dispatch(trap_frame_t *tf)
{
    uint64_t number = tf->rax;

    if (!user_active) {
        kprintf("user: syscall %lu from inactive context\n", number);
        tf->rax = (uint64_t)-1;
        return;
    }

    switch (number) {
    case SYS_WRITE: {
        uint64_t buf = tf->rdi;
        uint64_t len = tf->rsi;
        if (len > 65536 || !vmm_user_range_ok(buf, len)) {
            tf->rax = (uint64_t)-1;
            break;
        }
        console_write((const char *)(uintptr_t)buf, (size_t)len);
        tf->rax = len;
        break;
    }

    case SYS_EXIT: {
        uint64_t code = tf->rdi;
        user_exit_code = code;
        kprintf("user: exit(%lu)\n", code);

        /* Return to CPL0 at user_mode_resume(), which restores the kernel
         * stack and returns from user_mode_enter(). IF is cleared so no
         * interrupt can arrive while SS is still transitioning. */
        tf->rax = 0;
        tf->rip = (uint64_t)(uintptr_t)user_mode_resume;
        tf->cs = GDT_KERNEL_CODE;
        tf->rflags = 0x002;
        tf->rsp = 0;
        tf->ss = GDT_KERNEL_DATA;
        break;
    }

    default:
        kprintf("user: unknown syscall %lu\n", number);
        tf->rax = (uint64_t)-1;
        break;
    }
}

int user_run_embedded_hello(void)
{
    size_t size = (size_t)(user_hello_end - user_hello_start);
    if (size == 0 || size > 1024 * 1024) {
        kprintf("user: invalid embedded image size %lu\n", (unsigned long)size);
        return -1;
    }

    user_mapped_count = 0;

    uint64_t program_pages = (size + UCS_PAGE_SIZE - 1) / UCS_PAGE_SIZE;
    for (uint64_t i = 0; i < program_pages; i++) {
        if (map_user_page(USER_PROGRAM_BASE + i * UCS_PAGE_SIZE) != 0) {
            kprintf("user: failed to map program page %lu\n", i);
            cleanup_user_mappings();
            return -1;
        }
        uint64_t offset = i * UCS_PAGE_SIZE;
        size_t chunk = size - offset;
        if (chunk > UCS_PAGE_SIZE)
            chunk = UCS_PAGE_SIZE;
        memcpy((void *)(uintptr_t)(USER_PROGRAM_BASE + offset),
               user_hello_start + offset, chunk);
    }

    for (uint64_t i = 0; i < USER_STACK_PAGES; i++) {
        if (map_user_page(USER_STACK_BASE + i * UCS_PAGE_SIZE) != 0) {
            kprintf("user: failed to map stack page %lu\n", i);
            cleanup_user_mappings();
            return -1;
        }
    }

    kprintf("user: entering ring 3 at %p, stack %p, image %lu bytes\n",
            (void *)(uintptr_t)USER_PROGRAM_BASE,
            (void *)(uintptr_t)USER_STACK_TOP, (unsigned long)size);

    user_exit_code = 0;
    user_active = true;

    tss_set_rsp0((uint64_t)(uintptr_t)(user_syscall_stack + sizeof(user_syscall_stack)));
    user_mode_enter(USER_PROGRAM_BASE, USER_STACK_TOP);

    user_active = false;
    tss_set_rsp0((uint64_t)(uintptr_t)boot_stack_top);

    cleanup_user_mappings();
    return (int)user_exit_code;
}
