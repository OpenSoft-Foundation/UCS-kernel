/* UCS x86_64 kernel entry point.
 *
 * Entered from Moonshine with:
 *   - long mode active, identity-mapped first 4 GiB
 *   - RDI = physical/virtual address of struct moonshine_bootinfo (0x5000)
 *   - flat binary loaded at 0x100000
 */

.intel_syntax noprefix
.code64

.section .text.entry, "ax"
.global _start
.extern kernel_main
.extern __bss_start
.extern __bss_end

_start:
    cli
    cld

    /* Preserve bootinfo pointer while clearing BSS (rep stosb clobbers rdi). */
    mov r12, rdi

    lea rdi, [rip + __bss_start]
    lea rcx, [rip + __bss_end]
    sub rcx, rdi
    xor eax, eax
    rep stosb

    lea rsp, [rip + boot_stack_top]
    xor ebp, ebp

    mov rdi, r12
    call kernel_main

.Lhalt:
    cli
    hlt
    jmp .Lhalt

.section .bss
.align 16
.global boot_stack_bottom
.global boot_stack_top
boot_stack_bottom:
    .skip 32768
boot_stack_top:

.section .note.GNU-stack, "", @progbits
