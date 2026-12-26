#pragma once

#include <ucs/idt.h>

/* Handles int 0x80 (SYS_WRITE=1, SYS_EXIT=2); called from isr_dispatch(). */
void syscall_dispatch(trap_frame_t *tf);

/* Load the embedded ring-3 demo program, run it, and return its exit code. */
int user_run_embedded_hello(void);

/* Load and execute a static ELF64 binary from the system filesystem.
 * Arguments are copied onto the new user stack in SysV order
 * (argc, argv[], NULL, NULL). Returns the program's exit code, or -1 if the
 * file could not be loaded or started. Errors are reported on the console. */
int user_exec_path(const char *path, int argc, char **argv);
