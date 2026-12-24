/* Ring-3 entry and return trampoline for UCS.
 *
 * user_mode_enter(entry, user_rsp):
 *   - saves the kernel callee-saved register context
 *   - saves the current kernel RSP in ucs_saved_kernel_rsp
 *   - builds an IRETQ frame for CPL3 (code 0x23, data 0x1B)
 *   - drops to ring 3 at entry with the given user stack
 *
 * user_mode_resume:
 *   - target of the SYS_EXIT-modified trap frame
 *   - runs at CPL0 on the syscall stack; reloads kernel segments, switches
 *     back to the saved kernel stack, restores callee-saved registers and
 *     returns from user_mode_enter()
 */

.intel_syntax noprefix
.code64

.section .text
.global user_mode_enter
.global user_mode_resume

user_mode_enter:
    /* Save the caller's interrupt flag, then keep interrupts disabled through
     * the segment/stack transition. IRETQ loads the user RFLAGS atomically. */
    pushfq
    pop rax
    cli
    mov [rip + ucs_saved_kernel_rflags], rax

    push rbp
    push rbx
    push r12
    push r13
    push r14
    push r15

    mov [rip + ucs_saved_kernel_rsp], rsp

    /* IRETQ frame for CPL3: SS, RSP, RFLAGS, CS, RIP. */
    push 0x1b
    push rsi
    push 0x202
    push 0x23
    push rdi

    /* User data segments (base ignored in long mode). */
    mov ax, 0x1b
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax

    iretq

user_mode_resume:
    /* Called via IRETQ to CPL0 (kernel CS) after SYS_EXIT. */
    mov ax, 0x10
    mov ds, ax
    mov es, ax
    mov ss, ax
    xor ax, ax
    mov fs, ax
    mov gs, ax

    mov rsp, [rip + ucs_saved_kernel_rsp]

    pop r15
    pop r14
    pop r13
    pop r12
    pop rbx
    pop rbp

    /* Restore the kernel interrupt flag saved by user_mode_enter(). */
    push qword ptr [rip + ucs_saved_kernel_rflags]
    popfq
    ret

.section .bss
.align 8
ucs_saved_kernel_rsp:
    .quad 0
ucs_saved_kernel_rflags:
    .quad 0

.section .note.GNU-stack, "", @progbits
