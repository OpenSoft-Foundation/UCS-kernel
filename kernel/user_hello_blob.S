/* Raw embedded user program image, built by user/hello.S. */
.section .rodata
.global user_hello_start
.global user_hello_end

user_hello_start:
.incbin "build/user_hello.bin"
user_hello_end:

.section .note.GNU-stack, "", @progbits
