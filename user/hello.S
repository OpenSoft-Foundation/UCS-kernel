/* Embedded ring-3 demo program for UCS.
 * Linked at 0x400000; uses int 0x80 for write(1) and exit(2).
 */

.code64
.intel_syntax noprefix

.section .text.entry, "ax"
.global _start
_start:
    /* write(1, msg, msg_end - msg) -- our syscall 1 takes (buf, len). */
    lea rdi, [rip + msg]
    mov rsi, msg_end - msg
    mov rax, 1
    int 0x80

    /* exit(42) */
    mov rdi, 42
    mov rax, 2
    int 0x80

.Lhang:
    jmp .Lhang

.section .rodata
msg:
    .ascii "Hello from ring 3 (UCS user mode)!\n"
msg_end:

.section .note.GNU-stack, "", @progbits
