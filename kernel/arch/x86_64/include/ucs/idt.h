#pragma once

#include <stdint.h>

/* Layout must match the push order in kernel/arch/x86_64/isr.S. */
struct trap_frame {
    uint64_t r15, r14, r13, r12, r11, r10, r9, r8;
    uint64_t rbp, rdi, rsi, rdx, rcx, rbx, rax;
    uint64_t int_no, err_code;
    uint64_t rip, cs, rflags, rsp, ss;
};

typedef struct trap_frame trap_frame_t;

void idt_init(void);
void interrupts_enable(void);
