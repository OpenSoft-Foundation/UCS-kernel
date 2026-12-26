#include <ucs/cpu.h>
#include <ucs/types.h>
#include <ucs/string.h>
#include <ucs/io.h>
#include <ucs/kprintf.h>

static struct cpu_info cpu_information;

static inline void cpuid_leaf(uint32_t leaf, uint32_t subleaf,
                              uint32_t *eax, uint32_t *ebx,
                              uint32_t *ecx, uint32_t *edx)
{
    __asm__ volatile("cpuid"
                     : "=a"(*eax), "=b"(*ebx), "=c"(*ecx), "=d"(*edx)
                     : "a"(leaf), "c"(subleaf));
}

static void cpuid_raw(uint32_t leaf, uint32_t *a, uint32_t *b, uint32_t *c, uint32_t *d)
{
    __asm__ volatile("cpuid" : "=a"(*a), "=b"(*b), "=c"(*c), "=d"(*d) : "a"(leaf));
}

void cpu_init(void)
{
    memset(&cpu_information, 0, sizeof(cpu_information));

    uint32_t a, b, c, d;
    cpuid_raw(0, &a, &b, &c, &d);
    cpu_information.max_basic_leaf = a;

    uint32_t *vendor = (uint32_t *)cpu_information.vendor;
    vendor[0] = b;
    vendor[1] = d;
    vendor[2] = c;
    cpu_information.vendor[12] = '\0';

    cpuid_leaf(1, 0, &a, &b, &c, &d);
    cpu_information.features_ecx = c;
    cpu_information.features_edx = d;

    cpuid_raw(0x80000000u, &a, &b, &c, &d);
    cpu_information.max_ext_leaf = a;
    if (a >= 0x80000004u) {
        uint32_t *brand = (uint32_t *)cpu_information.brand;
        for (uint32_t leaf = 0x80000002u; leaf <= 0x80000004u; leaf++) {
            cpuid_raw(leaf, &a, &b, &c, &d);
            brand[(leaf - 0x80000002u) * 4 + 0] = a;
            brand[(leaf - 0x80000002u) * 4 + 1] = b;
            brand[(leaf - 0x80000002u) * 4 + 2] = c;
            brand[(leaf - 0x80000002u) * 4 + 3] = d;
        }
        cpu_information.brand[48] = '\0';
    } else {
        strcpy(cpu_information.brand, "unknown");
    }

    if (cpu_information.max_ext_leaf >= 0x80000001u) {
        cpuid_raw(0x80000001u, &a, &b, &c, &d);
        cpu_information.ext_features_edx = d;
    }

    /* Enable SSE/SSE2 for user and kernel code:
     *   CR0: EM=0 (SSE available), TS=0, MP=1
     *   CR4: OSFXSR=1, OSXMMEXCPT=1 (preserve XMM/YMM on exceptions)
     * Without OSFXSR, SSE instructions raise #UD even in ring 3. */
    {
        uint64_t cr0 = read_cr0();
        cr0 &= ~((1ULL << 4) | (1ULL << 3));   /* EM=0, TS=0 */
        cr0 |= (1ULL << 1);                     /* MP=1 */
        write_cr0(cr0);
        uint64_t cr4 = read_cr4();
        cr4 |= (1ULL << 9) | (1ULL << 10);    /* OSFXSR | OSXMMEXCPT */
        write_cr4(cr4);
    }
}

const struct cpu_info *cpu_get_info(void)
{
    return &cpu_information;
}

void cpu_idle(void)
{
    __asm__ volatile("hlt");
}

void cpu_irq_disable(void)
{
    __asm__ volatile("cli" : : : "memory");
}

void cpu_halt_forever(void)
{
    for (;;) {
        cli();
        hlt();
    }
}

void cpu_reboot(void)
{
    cli();
    /* Pulse the 8042 reset line. */
    for (int i = 0; i < 1000; i++) {
        if ((inb(0x64) & 0x02) == 0)
            break;
    }
    outb(0x64, 0xFE);
    /* Fallback: triple fault. */
    struct { uint16_t limit; uint64_t base; } PACKED null_idt = {0, 0};
    __asm__ volatile("lidt %0" : : "m"(null_idt));
    __asm__ volatile("int $3");
    cpu_halt_forever();
}

void cpu_debug_exit(uint32_t code)
{
    /* QEMU isa-debug-exit (if present): writing v makes QEMU exit with
     * status (v << 1) | 1. Passing 0 yields host exit status 1. */
    outb(0xF4, (uint8_t)code);
}

void cpu_poweroff(void)
{
    cli();
    /* Common ACPI PM1a_CNT ports used by QEMU/Bochs and some chipsets. */
    outw(0x604, 0x2000);
    outw(0xB004, 0x2000);
    cpu_halt_forever();
}
