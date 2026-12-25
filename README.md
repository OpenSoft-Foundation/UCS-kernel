# UCS (User Centered System)

**UCS** is a small, from-scratch operating system kernel for x86_64 with its
own bootloader, **Moonshine**. Moonshine is maintained as a **separate
repository** at [`moonshine`](https://GitHub.com/OpenSoft-Foundation/moonshine) and consumed by UCS as a
standalone build/protocol dependency. UCS is written in freestanding C and GNU
assembly (GAS, Intel syntax) and is designed around a portable kernel base
that keeps architecture-specific code under `kernel/arch/<arch>/`.

It boots on real PC hardware or QEMU from a raw disk image, enters 64-bit long
mode, brings up physical/virtual memory management, a kernel heap, interrupts,
the timer, PS/2 keyboard input, VGA text output and a serial console, and then
drops to an interactive kernel shell. A small embedded ring-3 program
demonstrates user mode and `int 0x80` system calls.

```
==============================================
  UCS 0.1.0 (x86_64)
  A small portable-base x86_64 kernel
  Bootloader: Moonshine
==============================================
ucs> info
```

UCS is a **terminal-first OS**: it boots straight to an interactive text
terminal, with no graphical desktop or display server. The same terminal is
mirrored to the VGA text screen and COM1 serial, so it works headless
(`make run` uses QEMU `-serial stdio -display none`) or on real hardware with
a serial console. The shell has an ANSI-aware line editor with command
history, cursor movement and editing keys, plus `clear` that erases both the
VGA screen and an ANSI serial terminal.

## Requirements

- GNU binutils (`as`, `ld`, `objcopy`)
- GCC (freestanding, `-m64`)
- Python 3
- QEMU (`qemu-system-x86_64`) for running and testing

No NASM is required; all assembly uses GNU `as`.

## Build and run

```sh
make               # build everything -> build/ucs.img
make kernel        # kernel ELF -> build/kernel.elf, raw binary -> build/kernel.bin
make boot          # build Moonshine through its own repo/Makefile
make user          # standalone ring-3 demo binary -> build/user_hello.bin
make run           # boot in QEMU (serial console on the terminal, no display)
make run-gui       # boot in QEMU with a display window plus serial output
make test          # automated boot / shell / memory / ring-3 / keyboard tests
make clean         # clean UCS build/ and the Moonshine checkout's build/
```

`MOONSHINE_DIR` defaults to `moonshine/` and can point at a checkout elsewhere
(for example `make MOONSHINE_DIR=../moonshine`):
`make -C moonshine test` runs Moonshine's own standalone checks.

`build/ucs.img` is a raw disk image (at least 4 MiB) that can be written to a
USB stick or drive, or booted directly by QEMU/SeaBIOS.

When running by hand, type `quit` in the UCS shell to exit QEMU via the
`isa-debug-exit` device (QEMU exits with status 1).

## What works

- **Moonshine bootloader** – two-stage BIOS bootloader maintained in its own
  repository at [`moonshine/`](moonshine/README.md):
  - Stage 1 (512-byte MBR) loads stage 2 using BIOS extended disk reads and
    jumps to it.
  - Stage 2 collects the E820 memory map, initializes the screen geometry
    fields, reads the kernel image from disk with ATA PIO, builds initial
    2 MiB identity page tables, switches through 32-bit protected mode with
    PAE into 64-bit long mode, and enters the kernel at `0x100000`.
  - Prints progress to both VGA text memory and COM1.
  - Ships its own Makefile, image builder (`tools/mkimage.py`), tests and
    protocol documentation (`docs/PROTOCOL.md`).
- **Boot protocol** – the canonical layout lives in
  `moonshine/include/moonshine/bootinfo.h`; a fixed `moonshine_bootinfo`
  structure at `0x5000` carries the E820 map, boot drive, kernel location and
  screen size.
- **CPU** – CPUID vendor/brand/feature detection.
- **Physical memory manager** – E820-driven bitmap frame allocator (4 KiB
  frames, zeroed on allocation), reserving low 1 MiB and the kernel image.
- **Virtual memory manager** – 4-level paging with page-table walking,
  mapping/unmapping, 2 MiB huge-page splitting, and per-page user permissions.
- **Kernel heap** – higher-half `kmalloc`/`kcalloc`/`kfree` at
  `0xffff800000000000` growing lazily from PMM frames.
- **Interrupts** – own GDT/TSS, IDT with exception and IRQ stubs, 8259 PIC
  remap and spurious-IRQ handling, general-purpose register save/restore.
- **Drivers** – 8253/8254 PIT timer at 100 Hz, PS/2 keyboard with scancode
  translation, COM1 serial (output and input), VGA text-mode console mirrored
  to serial.
- **Terminal shell** – line editor over serial and PS/2 keyboard with
  command history (`Up`/`Down`), cursor movement (`Left`/`Right`/`Home`/`End`),
  `Delete`, and Emacs-style keys (`Ctrl+A/E/K/U/W/L/C`). The PS/2 driver
  translates arrow/edit keys to ANSI sequences so both input paths behave the
  same. Commands: `help`, `info`, `mem`, `map`, `cpu`, `uptime`, `ticks`,
  `echo`, `sleep <ms>`, `heaptest`, `runuser`, `history`, `clear`, `version`,
  `ls`, `cd <path>`, `pwd`, `reboot`, `halt`, `poweroff`, `quit`.
- **Ring 3 + syscalls** – `runuser` maps an embedded user program at
  `0x400000` with a user stack, drops to CPL3 via `iretq`, handles
  `int 0x80` syscalls (`write`, `exit`), validates user buffers, and returns
  to the kernel shell with the exit code.
- **Panic / diagnostics** – formatted kernel `kprintf` and a serial/VGA panic
  path.

## Shell quick reference

| Command | Description |
| --- | --- |
| `help` | list commands |
| `info` | kernel, boot, CPU and memory summary |
| `mem` | physical allocator and heap statistics |
| `map` | print the E820 memory map |
| `cpu` | CPU vendor, brand, feature flags |
| `uptime` / `ticks` | timer uptime and tick count |
| `echo <text>` | print text |
| `sleep <ms>` | sleep using the timer interrupt |
| `heaptest` | exercise `kmalloc`/`kfree` and verify data |
| `runuser` | run the embedded ring-3 demo (exits with code 42) |
| `history` | show the command history buffer |
| `clear` | clear the VGA screen and send ANSI clear to the serial terminal |
| `version` | print kernel version |
| `ls` | list files and folders in the current directory |
| `cd <path>` | change the current directory (`cd /kernel`, `cd ..`) |
| `pwd` | print the current directory |
| `reboot` / `halt` / `poweroff` | machine control |
| `quit` | exit QEMU via `isa-debug-exit` |

## Source layout

```
moonshine/             Moonshine bootloader (own git repo: sources, Makefile,
                       include/moonshine/bootinfo.h, tools/mkimage.py, tests,
                       docs/PROTOCOL.md)
kernel/
  kernel.c             kernel entry, init sequence, panic
  console.c connection of VGA + serial + keyboard
  shell.c              interactive kernel shell
  lib/                 string/memory functions and kprintf
  drivers/             VGA text, serial, PS/2 keyboard
  mm/                  physical frame allocator and heap
  include/ucs/         portable kernel headers
  arch/x86_64/         x86_64-specific code and headers
user/                  embedded ring-3 demo program
tools/                 test_boot.py (automated QEMU tests)
docs/ARCHITECTURE.md   detailed design and memory map
```

See [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) for the kernel architecture,
memory map, interrupt model and portability notes. Boot flow, disk layout and
the bootinfo ABI are documented in
[moonshine/docs/PROTOCOL.md](moonshine/docs/PROTOCOL.md).

## Testing

`make test` runs `tools/test_boot.py`, which:

1. Boots `build/ucs.img` headless in QEMU, drives the shell over the serial
   console (help, info, E820 map, CPU features, heap test, ring-3 demo, timer
   sleep, echo), exercises terminal editing (Up-arrow history recall,
   backspace, Ctrl+U line kill, `history`, ANSI `clear`), and checks for
   expected output and absence of panics, exceptions or leaked escape
   sequences.
2. Boots headless with a QEMU monitor socket and injects keys through the
   emulated PS/2 keyboard using `sendkey`: runs `help`, types `echo kbdtst`,
   recalls it with the Up arrow, tests Backspace editing, and verifies the
   keyboard IRQ and ANSI key translation paths.
