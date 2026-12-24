#pragma once

#include <ucs/idt.h>

/* Handles int 0x80 (SYS_WRITE=1, SYS_EXIT=2); called from isr_dispatch(). */
void syscall_dispatch(trap_frame_t *tf);

/* Load the embedded ring-3 demo program, run it, and return its exit code. */
int user_run_embedded_hello(void);
