/* Minimal ring-3 startup stub for UCS /bin executables.
 * The kernel enters with RSP pointing at argc, argv[], NULL (SysV order).
 */

.code64
.intel_syntax noprefix

.section .text.entry, "ax"
.global _start
_start:
    cld
    xor rbp, rbp
    mov rdi, rsp
    and rsp, -16
    call main
    mov edi, eax
    mov eax, 2              /* SYS_EXIT */
    int 0x80
.Lhang:
    jmp .Lhang

.section .note.GNU-stack, "", @progbits
