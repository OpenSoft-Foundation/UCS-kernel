#include <ucs/idt.h>
#include <ucs/types.h>
#include <ucs/string.h>
#include <ucs/io.h>
#include <ucs/gdt.h>
#include <ucs/pic.h>
#include <ucs/timer.h>
#include <ucs/keyboard.h>
#include <ucs/kprintf.h>
#include <ucs/kernel.h>
#include <ucs/user.h>

struct idt_entry {
    uint16_t offset_low;
    uint16_t selector;
    uint8_t ist;
    uint8_t type_attr;
    uint16_t offset_mid;
    uint32_t offset_high;
    uint32_t zero;
} PACKED;

struct idt_ptr {
    uint16_t limit;
    uint64_t base;
} PACKED;

static struct idt_entry idt[256] __attribute__((aligned(16)));
static struct idt_ptr idtr;

extern uint64_t isr_stub_table[48];
extern void isr_default(void);
extern void isr_syscall(void);

static void idt_set_gate(int vector, uint64_t handler, uint8_t type_attr)
{
    idt[vector].offset_low = (uint16_t)(handler & 0xFFFF);
    idt[vector].selector = GDT_KERNEL_CODE;
    idt[vector].ist = 0;
    idt[vector].type_attr = type_attr;
    idt[vector].offset_mid = (uint16_t)((handler >> 16) & 0xFFFF);
    idt[vector].offset_high = (uint32_t)((handler >> 32) & 0xFFFFFFFF);
    idt[vector].zero = 0;
}

void idt_init(void)
{
    memset(idt, 0, sizeof(idt));

    for (int i = 0; i < 48; i++)
        idt_set_gate(i, isr_stub_table[i], 0x8E);   /* interrupt gate, DPL 0 */

    /* Syscall vector, callable from ring 3. Handler is wired up for later. */
    idt_set_gate(0x80, (uint64_t)(uintptr_t)isr_syscall, 0xEE);

    for (int i = 48; i < 256; i++) {
        if (i != 0x80)
            idt_set_gate(i, (uint64_t)(uintptr_t)isr_default, 0x8E);
    }

    idtr.limit = (uint16_t)(sizeof(idt) - 1);
    idtr.base = (uint64_t)idt;
    __asm__ volatile("lidt %0" : : "m"(idtr) : "memory");
}

void interrupts_enable(void)
{
    sti();
}

static const char *const exception_names[32] = {
    "#DE divide error", "#DB debug", "NMI", "#BP breakpoint",
    "#OF overflow", "#BR bound range", "#UD invalid opcode", "#NM device not available",
    "#DF double fault", "coprocessor segment overrun", "#TS invalid TSS", "#NP segment not present",
    "#SS stack-segment fault", "#GP general protection", "#PF page fault", "reserved",
    "#MF x87 FPU error", "#AC alignment check", "#MC machine check", "#XM SIMD FP error",
    "#VE virtualization", "#CP control protection", "reserved", "reserved",
    "reserved", "reserved", "reserved", "reserved",
    "#HV hypervisor injection", "#VC VMM communication", "#SX security", "reserved",
};

static void irq_dispatch(trap_frame_t *tf)
{
    uint8_t irq = (uint8_t)(tf->int_no - 32);

    /* Spurious IRQ7 / IRQ15 detection via the PIC in-service register. */
    if (irq == 7) {
        outb(0x20, 0x0B);
        if ((inb(0x20) & 0x80) == 0)
            return;
    } else if (irq == 15) {
        outb(0xA0, 0x0B);
        if ((inb(0xA0) & 0x80) == 0) {
            outb(0x20, 0x20);   /* EOI to master only */
            return;
        }
    }

    switch (irq) {
    case PIC_IRQ_TIMER:
        timer_on_irq();
        break;
    case PIC_IRQ_KEYBOARD:
        keyboard_on_irq();
        break;
    default:
        kprintf("UCS: unhandled IRQ %u\n", (unsigned)irq);
        break;
    }

    pic_send_eoi(irq);
}

void isr_dispatch(trap_frame_t *tf)
{
    if (tf->int_no < 32) {
        kprintf("\n*** EXCEPTION %lu: %s (err=0x%lx)\n",
                tf->int_no, exception_names[tf->int_no], tf->err_code);
        kprintf("    rip=%p cs=0x%lx rflags=%p rsp=%p ss=0x%lx\n",
                (void *)(uintptr_t)tf->rip, tf->cs,
                (void *)(uintptr_t)tf->rflags,
                (void *)(uintptr_t)tf->rsp, tf->ss);
        if (tf->int_no == 14)
            kprintf("    faulting address (cr2)=%p\n", (void *)(uintptr_t)read_cr2());
        kprintf("    rax=%p rbx=%p rcx=%p rdx=%p\n",
                (void *)(uintptr_t)tf->rax, (void *)(uintptr_t)tf->rbx,
                (void *)(uintptr_t)tf->rcx, (void *)(uintptr_t)tf->rdx);
        kprintf("    rsi=%p rdi=%p rbp=%p\n",
                (void *)(uintptr_t)tf->rsi, (void *)(uintptr_t)tf->rdi,
                (void *)(uintptr_t)tf->rbp);
        panic("unhandled CPU exception");
    }

    if (tf->int_no >= 32 && tf->int_no < 48) {
        irq_dispatch(tf);
        return;
    }

    if (tf->int_no == 0x80) {
        syscall_dispatch(tf);
        return;
    }

    kprintf("UCS: unexpected interrupt vector %lu\n", tf->int_no);
}
