#include <ucs/gdt.h>
#include <ucs/types.h>
#include <ucs/string.h>
#include <ucs/io.h>

struct gdt_ptr {
    uint16_t limit;
    uint64_t base;
} PACKED;

/* x86_64 Task State Segment. Offsets here are architectural. */
struct tss64 {
    uint32_t reserved0;
    uint64_t rsp0;
    uint64_t rsp1;
    uint64_t rsp2;
    uint64_t reserved1;
    uint64_t ist[7];
    uint64_t reserved2;
    uint16_t reserved3;
    uint16_t iomap_base;
} PACKED;

static uint64_t gdt[7] __attribute__((aligned(16)));
static struct tss64 tss __attribute__((aligned(16)));
static struct gdt_ptr gdtr;

extern uint8_t boot_stack_top[];

static void gdt_reload(void)
{
    __asm__ volatile(
        "pushq $0x08\n\t"
        "leaq 1f(%%rip), %%rax\n\t"
        "pushq %%rax\n\t"
        "lretq\n\t"
        "1:\n\t"
        "movw $0x10, %%ax\n\t"
        "movw %%ax, %%ds\n\t"
        "movw %%ax, %%es\n\t"
        "movw %%ax, %%ss\n\t"
        "movw $0x00, %%ax\n\t"
        "movw %%ax, %%fs\n\t"
        "movw %%ax, %%gs\n\t"
        :
        :
        : "rax", "memory");
}

void gdt_init(void)
{
    memset(&tss, 0, sizeof(tss));
    tss.rsp0 = (uint64_t)boot_stack_top;
    tss.iomap_base = (uint16_t)sizeof(tss);

    gdt[0] = 0x0000000000000000ULL;   /* null */
    gdt[1] = 0x00AF9A000000FFFFULL;   /* 0x08 kernel 64-bit code */
    gdt[2] = 0x00CF92000000FFFFULL;   /* 0x10 kernel data */
    gdt[3] = 0x00CFF2000000FFFFULL;   /* 0x18 user data (DPL 3) */
    gdt[4] = 0x00AFFA000000FFFFULL;   /* 0x20 user 64-bit code (DPL 3) */

    uint64_t base = (uint64_t)&tss;
    uint64_t limit = sizeof(tss) - 1;
    gdt[5] = (limit & 0xFFFFULL)
           | ((base & 0xFFFFFFULL) << 16)
           | (0x89ULL << 40)                    /* present, 64-bit TSS available */
           | (((limit >> 16) & 0xFULL) << 48)
           | (((base >> 24) & 0xFFULL) << 56);
    gdt[6] = (base >> 32) & 0xFFFFFFFFULL;

    gdtr.limit = (uint16_t)(sizeof(gdt) - 1);
    gdtr.base = (uint64_t)gdt;
    __asm__ volatile("lgdt %0" : : "m"(gdtr) : "memory");

    gdt_reload();

    uint16_t tss_sel = GDT_TSS;
    __asm__ volatile("ltr %0" : : "m"(tss_sel) : "memory");
}

void tss_set_rsp0(uint64_t rsp0)
{
    tss.rsp0 = rsp0;
}

uint64_t tss_get_rsp0(void)
{
    return tss.rsp0;
}
