# UCS Architecture

UCS is a freestanding x86_64 kernel with a custom BIOS bootloader, Moonshine.
The code is split into a portable kernel core (`kernel/*.c`, `kernel/include`,
`kernel/mm`, `kernel/drivers`, `kernel/lib`) and an architecture layer under
`kernel/arch/x86_64`. The build selects the architecture with
`make ARCH=x86_64`.

## Boot flow (Moonshine)

Moonshine is maintained as a **standalone repository** in `moonshine/` (with
its own `.git`, Makefile, tests and protocol documentation). UCS does not
compile any bootloader sources itself: the top-level Makefile invokes the
Moonshine build and consumes its artifacts.

- `MOONSHINE_DIR` selects the checkout (default `moonshine/`; it can point at
  a sibling checkout with `make MOONSHINE_DIR=../moonshine`).
- `make -C $(MOONSHINE_DIR) all` produces `build/stage1.bin` (512-byte MBR at
  LBA 0) and `build/stage2.bin` (at most 31 sectors at LBA 1..31).
- `$(MOONSHINE_DIR)/tools/mkimage.py` builds `../Builds/ucs.img` (shared
  non-Git output directory) from stage 1, stage 2 and the raw kernel binary
  at LBA 33, with a 512-byte image header at LBA 32.
- `$(MOONSHINE_DIR)/include` is on the kernel include path. The canonical
  boot protocol types and constants are in
  `moonshine/include/moonshine/bootinfo.h`; the kernel receives the bootinfo
  structure at `0x5000` in `RDI`.
- Stage 2 also uses VBE (`INT 10h`) before entering protected mode to select
  a 32-bit direct-color linear framebuffer mode (preferring 1024x768) and
  records its address, pitch, geometry, bit depth and RGB masks in the
  bootinfo framebuffer structure. If VBE is unavailable the structure stays
  zero and the kernel uses its VGA text fallback.

See [`moonshine/README.md`](../moonshine/README.md) and
[`moonshine/docs/PROTOCOL.md`](../moonshine/docs/PROTOCOL.md) for the full
disk layout, E820/bootinfo tables, paging setup and kernel entry state.

## Kernel entry and initialization

`kernel/arch/x86_64/entry.S` is linked first at `0x100000`. It clears the
kernel BSS, switches to the kernel's own 32 KiB BSS stack, and calls
`kernel_main(bootinfo)`.

The build generates `build/ucs_version.h` from the short Git commit ID so
unstable kernels identify themselves as `unstable-<commit-id>`; if Git is not
available, the version falls back to `unstable-unknown`. `GIT_COMMIT` and
`UCS_VERSION` can be overridden on the `make` command line.

Initialization order in `kernel/kernel.c`:

1. `console_init()` – COM1 serial and VGA text console initialization.
2. Validate `bootinfo`, save it, initialize the framebuffer console from
   `bi->framebuffer` (`fb_init`), and print boot/display/CPU details.
3. `cpu_init()` – CPUID vendor/brand/feature detection.
4. `pmm_init(bi)` – build the frame bitmap from E820, reserve low memory and
   the kernel image/BSS.
5. `vmm_init()` – inspect the current page tables; prepare high-half heap
   mappings.
6. `heap_init()` and a basic `kmalloc`/`kfree` smoke test.
7. `gdt_init()` – load the kernel GDT and TSS.
8. `idt_init()` – load the IDT with exception/IRQ/syscall gates.
9. `pic_init()`, `timer_init(100)`, `keyboard_init()`.
10. Unmask IRQ0 (timer) and IRQ1 (keyboard), enable interrupts (`sti`).
11. Initialize the filesystem and job queue. All boot diagnostics are printed
    before the UCS about banner (including the OpenSoft Foundation credit),
    which closes the boot log.
12. `shell_run()` – interactive shell; never expected to return.

## Memory map and paging

Moonshine identity-maps the first 4 GiB using 2 MiB huge pages, so the kernel
runs with paging enabled at low addresses while the kernel image is at
`0x100000`. The boot page-table region is `0x10000..0x16000` (PML4, PDPT and
four page directories).

- **Physical memory**: managed in 4 KiB frames (`kernel/mm/pmm.c`), using a
  bitmap covering up to 4 GiB (128 KiB bitmap). Frames for low 1 MiB, the
  boot page tables, the kernel image and BSS are reserved. `pmm_alloc_frame()`
  returns a zeroed frame.
- **Virtual memory**: `kernel/arch/x86_64/vmm.c` implements 4-level page-table
  walks. `vmm_map_page()` creates missing tables as needed and can split
  2 MiB huge pages into 4 KiB page tables to install fine-grained mappings.
  User mappings propagate the `VMM_USER` bit through all levels.
- **Kernel heap**: `kernel/mm/heap.c` manages a region starting at
  `VMM_HEAP_BASE = 0xffff800000000000` and bounded to 256 MiB. It backs the
  heap with newly allocated frames mapped into that higher-half range,
  growing in 64 KiB (or larger) chunks and maintaining a doubly linked list
  of blocks with coalescing on free. `kmalloc`, `kcalloc`, `kfree`.
- **Kernel image**: raw binary linked at `0x100000`, BSS cleared by
  `entry.S`. The actual loaded size is recorded in `bootinfo.kernel_size`.

## CPU, interrupts and exceptions

- **GDT/TSS** (`kernel/arch/x86_64/gdt.c`): null, kernel code `0x08`, kernel
  data `0x10`, user data `0x18` (selector `0x1B`), user code `0x20` (selector
  `0x23`), TSS `0x28`. The TSS holds `rsp0`, used by the CPU when taking an
  interrupt from ring 3.
- **IDT** (`kernel/arch/x86_64/idt.c`, `isr.S`): 256 entries; CPU exceptions
  0–31, PIC IRQs mapped to 32–47, and `int 0x80` at vector `0x80` with DPL 3.
  `isr.S` pushes a uniform `trap_frame_t` containing all general-purpose
  registers, vector number and error code (a dummy error code for vectors
  without one).
- **Dispatch**: exceptions print a diagnostic with vector name, error code
  and RIP/CS/RFLAGS/CR2 and halt (panic-style). IRQ handlers are called for
  timer, keyboard, and spurious IRQ7/IRQ15 detection. Unexpected interrupts
  halt with a message.
- **PIC** (`kernel/arch/x86_64/pic.c`): 8259A master/slave remapped to
  vectors 32–47, with IRQ masking helpers.
- **Timer** (`kernel/arch/x86_64/timer.c`): 8253/8254 channel 0 at 100 Hz;
  counts ticks, exposes uptime in ms and `timer_sleep_ms()` (busy-waits with
  `hlt` until the target tick; requires interrupts enabled).

## Devices and consoles

- **Framebuffer** (`kernel/drivers/framebuffer.c`, `font8x16.c`): VBE linear
  framebuffer text console driven by the bootinfo geometry. `fb_init()`
  validates the type, 32/24-bpp mode, pitch, resolution, RGB masks and that
  the buffer lies in the identity-mapped low 4 GiB; on success it clears the
  screen and exposes `fb_columns()`/`fb_rows()`. Glyphs from the embedded
  8x16 VGA bitmap font are rendered pixel-by-pixel, with newline, carriage
  return, backspace, tab, line wrap and scrolling. If validation fails the
  framebuffer stays inactive and the kernel console remains on VGA text.
- **VGA text** (`kernel/drivers/vga.c`): 80×25 text console at `0xB8000` with
  scrolling, cursor tracking, backspace/newline handling, and basic scrolling.
  It stays active as the framebuffer fallback and is mirrored alongside it.
- **Serial** (`kernel/drivers/serial.c`): COM1 (`0x3F8`) initialized to
  115200 8N1; polling transmit and non-blocking receive. COM1 is also wrapped
  as a generic driver named `"com1"` (blocking read + write) through the
  driver framework below.
- **Generic driver framework** (`kernel/include/ucs/driver.h`,
  `kernel/drivers/driver.c`): a common interface for device drivers. Each
  driver exposes a name, an optional private state pointer, and operations
  (`init`, `read`, `write`, `ioctl`, `cleanup`). Drivers are registered with
  `driver_register()`, looked up by name with `driver_lookup()`, initialized
  in bulk with `driver_init_all()`, and read/written through
  `driver_read()`/`driver_write()`. `driver_foreach()` iterates all registered
  drivers. This is the foundation for device nodes (`/dev/*`). The shell's
  `dev` command lists drivers and writes to them (`dev`, `dev write com1 ...`).
- **Virtual /dev filesystem** (`kernel/include/ucs/devfs.h`,
  `kernel/drivers/devfs.c`): exposes registered drivers as device nodes under
  `/dev`. `devfs_init()` populates `/dev` from currently registered drivers;
  `devfs_add_driver()` adds drivers registered later. `devfs_list()` lists
  `/dev` entries, `devfs_lookup()` finds a device by name, and
  `devfs_read()`/`devfs_write()` dispatch to the driver's ops. The shell's
  `ls /dev` lists device nodes and `cat /dev/<name>` reads from a device.
- **Console** (`kernel/console.c`): terminal abstraction used by the shell.
  Writes go to VGA, the framebuffer when active, and serial (with CRLF
  translation on serial); input polls the PS/2 keyboard buffer and COM1,
  sleeping with `hlt` when idle. `console_clear()` clears VGA and the
  framebuffer and sends the ANSI `ESC[2J ESC[H` sequence to the serial
  terminal. `console_columns()`/`console_rows()` report the active terminal
  size in characters: the framebuffer text grid when a VBE framebuffer is
  active (for example 128×48 for 1024×768×32), otherwise the fixed VGA 80×25.
  The shell publishes this as `$COLUMNS`/`$LINES` and `stty size`, and the
  kernel answers Linux `ioctl(TIOCGWINSZ)` so ring-3 programs such as Bash can
  query the terminal size.
- **PS/2 keyboard** (`kernel/drivers/keyboard.c`): IRQ1 scancode handling
  for set 1, shift/caps/ctrl state, ring buffer consumed by the console.
  Extended keys (arrows, Home/End, Delete) are translated into the ANSI/VT
  escape sequences a serial terminal would send, so the shell line editor is
  input-agnostic.
- **`kprintf`** (`kernel/lib/kprintf.c`): supports `%s`, `%c`, `%d`, `%u`,
  `%x`, `%lu`, `%lx`, `%p`, width/zero-padding for some forms, and `%%`.

## Ring 3 and system calls

`kernel/arch/x86_64/user.c` and `user_mode.S` implement a small embedded user
program (assembled from `user/hello.S`, linked at `0x400000`, embedded via
`kernel/user_hello_blob.S`).

- `user_run_embedded_hello()` allocates frames for the program image (one or
  more pages starting at `0x400000`) and two user stack pages ending at
  `0x800000`, maps them `PRESENT | WRITABLE | USER`, copies the image, and
  calls `user_mode_enter(entry, user_rsp)`.
- `user_mode_enter` saves the kernel callee-saved registers, saves the kernel
  RSP and RFLAGS (disabling interrupts during the transition), loads user
  data segments, pushes an `iretq` frame for CPL3 (SS `0x1B`, RSP, RFLAGS
  `0x202`, CS `0x23`, RIP), and executes `iretq`. It sets `rsp0` in the TSS to
  a dedicated 32 KiB kernel syscall stack before entering user mode.
- `int 0x80` enters `syscall_dispatch(trap_frame_t *)` in ring 0:
  - `rax=1` `SYS_WRITE(buf, len)`: validates `len <= 65536` and that every
    page of `[buf, buf+len)` is user-accessible (`vmm_user_range_ok`), then
    writes the buffer to the console; returns `len` or `-1`.
  - `rax=2` `SYS_EXIT(code)`: records the exit code and rewrites the trap
    frame to return to `user_mode_resume` at CPL0 with interrupts disabled.
  - Other numbers print a diagnostic and return `-1`.
- `user_mode_resume` reloads kernel data segments, restores the saved kernel
  stack, pops callee-saved registers, restores the saved kernel RFLAGS
  (`popfq`, re-enabling interrupts), and returns from `user_mode_enter()`.
  The caller then restores the TSS `rsp0`, unmaps and frees user frames, and
  returns the exit code (the demo exits with 42).

The kernel also executes static non-PIE ELF64 binaries from the system
filesystem (`user_exec_path()` in `user.c`):

- UCShell resolves a command that is not a builtin as `/bin/<command>`
  (or uses an explicit path containing `/`), reads it with `fs_read_file()`,
  and calls `user_exec_path(path, argc, argv)`.
- The ELF loader validates the ELF64 little-endian x86_64 ET_EXEC header and
  program headers, rejects PIE/dynamic executables and out-of-range or
  overlapping segments, maps each PT_LOAD segment into the current page table
  with `VMM_USER` permissions, copies `p_filesz` bytes, and zeroes `p_memsz`
  tails. Low user images may occupy 4 MiB up to the stack; high non-PIE
  images are permitted above 4 GiB below the non-canonical hole.
- A user stack is mapped below `0x800000` and populated with `argc`,
  `argv[]`, a terminating NULL, and an empty `envp[]`; the binary enters at
  the ELF entry point with a 16-byte-aligned stack.
- Binary output and exit use the same `int 0x80` ABI (`write`, `exit`).
  `user/bin/crt0.S` provides a tiny startup stub that passes the initial
  stack pointer to `main()` for freestanding C commands such as
  `user/bin/hello.c` (staged as `/bin/hello`).
- After `exit`, the kernel restores the TSS `rsp0`, unmaps and frees all
  user frames, and returns the exit code to the shell.

This remains a single-address-space, non-preemptive facility: there are no
processes, scheduler, fork/exec, or dynamic linker yet, and the current real
`/bin/bash` ELF is reported as unsupported until the Bash-UCS port provides a
static image and the corresponding syscall ABI.

## Shell

`kernel/shell.c` is the OS's primary interface: a terminal shell over
`console_getchar()` with a line editor and built-in commands. It runs in ring
0 with interrupts enabled.

Line editing:

- Buffer of 128 bytes with a separate cursor position and full-line redraws
  using only CR, BS and spaces (so VGA and serial terminals stay in sync).
- History of the last 16 non-duplicate commands; `Up`/`Down` browse history
  and restore the current draft.
- `Left`/`Right`/`Home`/`End`, `Delete`/`Backspace`, and `Ctrl+A` (home),
  `Ctrl+E` (end), `Ctrl+K` (kill to end), `Ctrl+U` (kill line), `Ctrl+W`
  (delete word), `Ctrl+L` (ANSI clear + redraw), and `Ctrl+C`.
- At the prompt, `Ctrl+C` cancels the input line. While a foreground command is
  running, `Ctrl+C` interrupts it (like a Linux shell's SIGINT); the
  interruptible wait polls both the PS/2 keyboard and serial input, flushes
  typed-ahead input on interrupt, and preserves normal type-ahead for the next
  prompt. This is currently cooperative, so commands such as `sleep` opt in.
- ANSI/VT escape-sequence parser handles CSI (`ESC [`) and SS3 (`ESC O`)
  cursor/editing sequences, including `ESC [ n ~` forms, with a short timer
  timeout for a lone ESC. CRLF input is accepted (the LF after CR is
  swallowed).
- The `history` command lists the history buffer; `clear` calls
  `console_clear()`.

The shell also supports basic directory navigation:

- `pwd` – print the current working directory
- `ls` – list files and folders in the current directory (`ls /`, `ls /bin`)
- `cd <path>` – change directory (e.g. `cd /bin`, `cd ..`)

This navigation is driven by the hierarchical system-partition filesystem in
`UCShell/kernel/fs.c`; directory entries and file data are read from disk
through the ATA PIO driver. The root directory is partition sector 0, and each
directory block holds up to 16 entries whose `start_sector` points either to
file data or to a child directory block. The standard 3-partition UCS image
uses `/bin` for system binaries such as `/bin/bash`; `tools/mkfs.py` writes the
staged `disk/` tree recursively into the system partition. `fs_read_file()`
loads a regular file from any directory into a `kmalloc` buffer for tools such
as `pkgman`.

`quit` writes to QEMU's `isa-debug-exit` port (`0xF4`) so automated tests and
`make run` can terminate QEMU; `reboot`, `halt`, and `poweroff` provide machine
control.

### Package manager (`pkgman`)

`pkgman/kernel/pkgman.c` (from the standalone `pkgman` repository, selected
with `PKGMAN_DIR`) is a native freestanding C port of Auro 1.6.1, exposed as
the `pkgman` shell command. The Makefile builds demo package sources from
`packages/` into `build/disk` with `tools/mkpkg.py`, and `tools/mkfs.py`
writes them into the system partition.

- `.keg`/`.aro` packages are ZIP archives with uncompressed (`ZIP_STORED`)
  entries. `pkgman` parses the central directory in memory, locates the
  optional top-level package folder via `keg-name.txt`, rejects absolute or
  `..` paths, and builds an install manifest mapping `data/`, `lib/`,
  `desktop/`, `icons/`, and root binaries to `/data`, `/lib`, `/desktop`,
  `/icons`, and `/bin`.
- `.ikeg`/`.iaro` descriptors are parsed by a small built-in JSON reader.
  Required `name` and `download-url` fields are enforced, dependencies are
  installed when absent (using configured repositories), and SHA-256 checksums
  are verified unless `--insecure`/`-I` is given. For offline UCS builds the
  descriptor may point `download-url` at a file on the system partition.
- Installed manifests and repository configuration live in the kernel heap for
  the current boot; the existing filesystem is read-only. Network-dependent
  commands (`get`, `repo`, `update`, and remote `download-url` values) report
  that networking is unavailable until the networking goal is implemented.
  `repo` and `add-repo`/`remove-repo` preserve Auro's repository syntax and
  validation.

## Portability notes

The intended porting boundary is:

- **Architecture layer** (`kernel/arch/<arch>/`): boot entry, paging/MMU,
  context switching, interrupts/IDT, timer, port I/O, CPU identification,
  user-mode transition, and the arch-specific linker script and headers.
- **Portable core**: kernel init/logic, `kprintf`/string libs, heap
  implementation over an arch-provided virtual region, PMM logic, shell,
  console layer and driver interfaces.

The x86_64-specific headers currently live in
`kernel/arch/x86_64/include/ucs/` (`io.h`, `cpu.h`, `gdt.h`, `idt.h`,
`pic.h`, `vmm.h`, `user.h`) and are found via `-I$(ARCH_DIR)/include` before
`-Ikernel/include`. When adding another architecture, implement the
equivalents of these interfaces plus `entry.S`, `isr.S`, the timer and MMU,
and update `ARCH_DIR`/linker script selection.

## Future work

- Kernel threads and a scheduler (round-robin over a run queue, context
  switch, idle thread).
- Process abstraction, ELF64 loader, and a proper syscall ABI with per-process
  address spaces (CR3 switching) and user pointer validation on every syscall.
- Block device / filesystem layer (the ATA PIO reader currently lives in the
  bootloader; the kernel has no disk driver yet).
- More drivers (APIC/IOAPIC, PCI enumeration, e1000, virtio).
- Writable filesystem storage for persistent `pkgman` manifests and package
  installation, plus networking so remote Auro repositories can be fetched.
- Unit tests in the kernel and CI-friendly automated QEMU tests.
