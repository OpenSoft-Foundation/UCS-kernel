/* Linux-style `syscall` instruction entry for ring 3 programs.
 *
 * The CPU loads RIP from LSTAR, CS/SS from STAR, clears RFLAGS per SFMASK,
 * and leaves RSP unchanged (we are still on the user stack). RCX receives
 * the return RIP and R11 the return RFLAGS, both clobbered per the Linux
 * x86-64 syscall ABI.
 *
 * The stub switches to a dedicated kernel stack, builds the same trap frame
 * layout as kernel/arch/x86_64/isr.S, calls syscall_dispatch(), and returns
 * to the user program with IRETQ (SYSRET is never used).
 */

.intel_syntax noprefix
.code64

.section .text
.global syscall_entry
.extern syscall_dispatch

syscall_entry:
    /* Save the user stack pointer, switch to the syscall kernel stack. */
    mov [rip + ucs_syscall_user_rsp], rsp
    lea rsp, [rip + ucs_syscall_stack_top]

    /* Build the trap frame: SS, RSP, RFLAGS, CS, RIP (CPU pushes these in
     * the reverse order on interrupts; push SS first so RIP lands lowest). */
    push 0x1b                       /* ss  = user data */
    push qword ptr [rip + ucs_syscall_user_rsp]   /* rsp = user rsp */
    push r11                        /* rflags = user rflags */
    push 0x23                       /* cs = user code */
    push rcx                        /* rip = user return address */

    push 1                          /* err_code: 1 = fast syscall (Linux ABI) */
    push 0x80                       /* int_no */

    push rax
    push rbx
    push rcx
    push rdx
    push rsi
    push rdi
    push rbp
    push r8
    push r9
    push r10
    push r11
    push r12
    push r13
    push r14
    push r15

    mov rdi, rsp
    mov rbp, rsp
    and rsp, -16                   /* align for the C call */
    call syscall_dispatch
    mov rsp, rbp

    pop r15
    pop r14
    pop r13
    pop r12
    pop r11
    pop r10
    pop r9
    pop r8
    pop rbp
    pop rdi
    pop rsi
    pop rdx
    pop rcx
    pop rbx
    pop rax

    add rsp, 16                    /* discard int_no + err_code */
    iretq

.section .bss
.align 4096
ucs_syscall_stack:
    .skip 8192
ucs_syscall_stack_top:
    .quad 0
ucs_syscall_user_rsp:
    .quad 0

.section .note.GNU-stack, "", @progbits
