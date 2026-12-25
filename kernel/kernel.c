#include <ucs/kernel.h>
#include <moonshine/bootinfo.h>
#include <ucs/console.h>
#include <ucs/kprintf.h>
#include <ucs/string.h>
#include <ucs/cpu.h>
#include <ucs/gdt.h>
#include <ucs/idt.h>
#include <ucs/pic.h>
#include <ucs/timer.h>
#include <ucs/keyboard.h>
#include <ucs/pmm.h>
#include <ucs/vmm.h>
#include <ucs/heap.h>
#include <ucs/shell.h>
#include <ucs/fs.h>
#include <ucs/jobs.h>
#include <stdarg.h>

static const struct moonshine_bootinfo *g_bootinfo;
static char g_hostname[64] = "ucs";

const struct moonshine_bootinfo *kernel_bootinfo(void)
{
    return g_bootinfo;
}

const char *kernel_hostname(void)
{
    return g_hostname;
}

int kernel_set_hostname(const char *name)
{
    if (!name || !name[0])
        return -1;
    size_t i = 0;
    while (name[i] && i < sizeof(g_hostname) - 1) {
        g_hostname[i] = name[i];
        i++;
    }
    g_hostname[i] = '\0';
    return 0;
}

void panic(const char *fmt, ...)
{
    cpu_irq_disable();
    console_puts("\n*** UCS PANIC: ");

    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    kvsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);

    console_puts(buf);
    console_puts("\nSystem halted.\n");
    cpu_halt_forever();
}

static void boot_heap_smoke_test(void)
{
    unsigned char *p = kmalloc(128);
    if (!p)
        panic("heap smoke test: kmalloc failed");

    for (size_t i = 0; i < 128; i++)
        p[i] = (unsigned char)(i ^ 0x5A);
    for (size_t i = 0; i < 128; i++) {
        if (p[i] != (unsigned char)(i ^ 0x5A))
            panic("heap smoke test: memory mismatch");
    }
    kfree(p);
}

static void kernel_print_about(void)
{
    kprintf("\n==============================================\n");
    kprintf("  %s\n", UCS_BANNER);
    kprintf("  A small portable-base x86_64 kernel\n");
    kprintf("  Bootloader: Moonshine\n");
    kprintf("  An %s project\n", UCS_CREDIT);
    kprintf("==============================================\n");
}

void kernel_main(const struct moonshine_bootinfo *bi)
{
    console_init();

    if (bi != (const struct moonshine_bootinfo *)(uintptr_t)MOONSHINE_BOOTINFO_ADDR ||
        bi->magic != MOONSHINE_BOOTINFO_MAGIC ||
        bi->version != MOONSHINE_BOOTINFO_VERSION) {
        panic("invalid bootinfo (magic=0x%x version=%u)",
              bi ? bi->magic : 0, bi ? bi->version : 0);
    }
    g_bootinfo = bi;

    kprintf("Bootinfo: drive=0x%x, E820 entries=%u, kernel=%p (%lu bytes)\n",
            bi->boot_drive, bi->e820_count,
            (void *)(uintptr_t)bi->kernel_phys, bi->kernel_size);
    kprintf("CPU:      detecting...\n");
    cpu_init();
    const struct cpu_info *cpu = cpu_get_info();
    kprintf("CPU:      %s %s\n", cpu->vendor, cpu->brand);
    kprintf("Boot: [ OK ] CPU detected\n");

    kprintf("Memory:   physical frame allocator...\n");
    pmm_init(bi);
    vmm_init();
    heap_init();
    kprintf("Boot: [ OK ] memory manager ready\n");

    struct pmm_stats ps;
    pmm_get_stats(&ps);
    kprintf("Memory:   usable %lu MiB, free %lu MiB (%lu frames)\n",
            ps.usable_bytes >> 20, ps.free_bytes >> 20, ps.free_frames);
    boot_heap_smoke_test();
    kprintf("Heap:     online at %p (smoke test passed)\n",
            (void *)(uintptr_t)VMM_HEAP_BASE);
    kprintf("Boot: [ OK ] heap online\n");

    gdt_init();
    kprintf("GDT/TSS:  loaded (kernel code 0x%x, TSS 0x%x)\n",
            GDT_KERNEL_CODE, GDT_TSS);
    kprintf("Boot: [ OK ] GDT/TSS loaded\n");

    idt_init();
    pic_init();
    timer_init(100);
    keyboard_init();

    pic_unmask(PIC_IRQ_TIMER);
    pic_unmask(PIC_IRQ_KEYBOARD);

    kprintf("IDT/PIC:  ready, timer at %u Hz\n", timer_hz());
    kprintf("Input:    PS/2 keyboard + COM1 serial\n");
    kprintf("Boot: [ OK ] IDT/PIC/timer/keyboard ready\n");
    kprintf("\n");

    interrupts_enable();
    kprintf("Interrupts enabled.\n");

    fs_init();
    kprintf("Boot: [ OK ] filesystem initialized\n");

    job_queue_init(&job_queue);
    job_queue_add(&job_queue, job_startup, NULL, 0xFFFFFFFFu);   // run once immediately
    job_queue_add(&job_queue, job_heartbeat, (void *)(uintptr_t)6000, 6000); // every ~60 sec
    kprintf("Boot: [ OK ] job queue initialized\n");
    kprintf("Hostname: %s\n", g_hostname);
    kprintf("Boot: [ OK ] kernel ready\n");

    /* Boot diagnostics come first; the UCS about banner closes the boot log. */
    kernel_print_about();

    shell_run();

    panic("shell returned unexpectedly");
}
