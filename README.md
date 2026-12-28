# UCS (User Centered System)

**UCS** is a small, from-scratch operating system kernel for x86_64 with its
own bootloader, **Moonshine**, developed by the
[OpenSoft Foundation](https://github.com/OpenSoft-Foundation). Moonshine is
maintained as a **separate repository** at
[`moonshine`](https://github.com/OpenSoft-Foundation/moonshine) and consumed by
UCS as a standalone build/protocol dependency. UCS is written in freestanding
C and GNU assembly (GAS, Intel syntax) and is designed around a portable
kernel base that keeps architecture-specific code under `kernel/arch/<arch>/`.

It boots on real PC hardware or QEMU from a raw disk image, enters 64-bit long
mode, brings up physical/virtual memory management, a kernel heap, interrupts,
the timer, PS/2 keyboard input, a VBE linear-framebuffer text console (with
VGA text fallback) and a serial console, and then drops to an interactive
kernel shell. A small embedded ring-3 program demonstrates user mode and
`int 0x80` system calls.

```
Boot: [ OK ] CPU detected
...
Boot: [ OK ] kernel ready
==============================================
  UCS unstable-<commit-id> (x86_64)
  A small portable-base x86_64 kernel
  Bootloader: Moonshine
  An OpenSoft Foundation project
==============================================
UCS shell ready. Type 'help' for commands.
ucs> info
```

Unstable builds are named after the short Git commit ID (for example
`unstable-ff84f86`), generated into `build/ucs_version.h` at build time.
Override `GIT_COMMIT=...` or `UCS_VERSION=...` when building outside Git or
for a named release.

UCS is a **terminal-first OS**: it boots straight to an interactive text
terminal, with no graphical desktop or display server. The same terminal is
mirrored to the VBE linear framebuffer when available, the VGA text screen,
and COM1 serial, so it works headless (`make run` uses QEMU
`-serial stdio -display none`) or on real hardware with a serial console.
The shell has an ANSI-aware line editor with command history, cursor movement
and editing keys, plus `clear` that erases the framebuffer/VGA screen and
sends ANSI clear to a serial terminal.

## Requirements

- GNU binutils (`as`, `ld`, `objcopy`)
- GCC (freestanding, `-m64`)
- Python 3
- QEMU (`qemu-system-x86_64`) for running and testing

No NASM is required; all assembly uses GNU `as`.

## Build and run

```sh
make               # build everything -> ../Builds/ucs.img
make kernel        # kernel ELF -> build/kernel.elf, raw binary -> build/kernel.bin
make boot          # build Moonshine through its own repo/Makefile
make user          # standalone ring-3 demo binary -> build/user_hello.bin
make run           # boot in QEMU (serial console on the terminal, no display)
make run-tty       # alias for make run (terminal-only/SSH/CI sessions)
make run-headless  # alias for make run
make run-gui       # display window + serial if available; terminal fallback
make test          # automated boot / shell / memory / ring-3 / keyboard tests
make clean         # clean UCS build/, ../Builds/ucs.img, and Moonshine's build/
```

`MOONSHINE_DIR` defaults to `../moonshine` and can point at a checkout
elsewhere (for example `make MOONSHINE_DIR=../moonshine`):
`make -C moonshine test` runs Moonshine's own standalone checks. The other
external source modules use the same configurable-sibling convention:
`UCSHELL_DIR ?= ../UCShell`, `KADAVAR_DIR ?= ../Kadaver`, and
`PKGMAN_DIR ?= ../pkgman` (`pkgman` is optional; when its checkout is absent
the image builds without the `pkgman` shell command).

The sibling `UCS-Build-Tools` repository provides a curses disk-image builder
(`tools/mkimage_tui.py`) driven by an extensible module registry. Its bundled
required modules are `UCS-kernel`, `moonshine`, `UCShell`, and `Kadaver`;
additional modules can be added with JSON manifests via `--modules-dir` or
`UCS_BUILD_MODULES`.

`../Builds/ucs.img` (outside the git repository, in the shared sibling
`Builds/` directory) is a raw disk image (at least 4 MiB) that can be written
to a USB stick or drive, or booted directly by QEMU/SeaBIOS. Override the
output location with `BUILDS_DIR=...` or `IMAGE=...`.

When running by hand, type `quit` in the UCS shell to exit QEMU via the
`isa-debug-exit` device (QEMU exits with status 1).

## What works

- **Moonshine bootloader** – two-stage BIOS bootloader maintained in its own
  repository at [`moonshine/`](moonshine/README.md):
  - Stage 1 (512-byte MBR) loads stage 2 using BIOS extended disk reads and
    jumps to it.
  - Stage 2 collects the E820 memory map, initializes the screen geometry
    fields, selects a VBE 32-bit direct-color linear framebuffer (preferring
    1024x768, falling back cleanly if unavailable), reads the kernel image
    from disk with ATA PIO, builds initial 2 MiB identity page tables,
    switches through 32-bit protected mode with PAE into 64-bit long mode,
    and enters the kernel at `0x100000`.
  - Prints progress to both VGA text memory and COM1.
  - Ships its own Makefile, image builder (`tools/mkimage.py`), tests and
    protocol documentation (`docs/PROTOCOL.md`).
- **Boot protocol** – the canonical layout lives in
  `moonshine/include/moonshine/bootinfo.h`; a fixed `moonshine_bootinfo`
  structure at `0x5000` carries the E820 map, boot drive, kernel location,
  screen size, partition table and VBE framebuffer geometry.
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
  translation, COM1 serial (output and input), VBE linear-framebuffer console
  with an embedded 8x16 VGA font (falling back to VGA text mode), all mirrored
  to serial. The framebuffer console reports its detected resolution and text
  grid at boot (for example 1024x768x32 as 128x48 text). A generic driver
  framework (`kernel/include/ucs/driver.h`, `kernel/drivers/driver.c`) provides
  a common `init`/`read`/`write`/`ioctl` interface and a driver registry; COM1
  is wrapped as a generic driver named `"com1"`. A virtual `/dev` filesystem (`kernel/include/ucs/devfs.h`, `kernel/drivers/devfs.c`) exposes registered drivers as device nodes (for example `/dev/com1`), so `ls /dev` lists devices and `cat /dev/com1` reads from them. The shell's `dev` command lists drivers and writes to them (`dev`, `dev write com1 ...`). The active terminal size is tracked by `console_columns()`/`console_rows()`
  (framebuffer grid or fixed VGA 80x25) and published to the shell as
  `$COLUMNS`/`$LINES` and `stty size`; ring-3 programs can query it via
  `ioctl(TIOCGWINSZ)`.
- **Filesystem** – read-only hierarchical filesystem on the system partition
  with directory blocks and file data read through the ATA PIO driver. The
  standard 3-partition UCS image provides `/bin` for system binaries (for
  example `/bin/bash` and the example `/bin/hello`), plus root files such as
  `/motd` and package fixtures. UCShell resolves a command that is not a
  builtin as `/bin/<command>` (or an explicit path containing `/`) and runs
  it as a static ELF64 ring-3 program.
- **Terminal shell** – line editor over serial and PS/2 keyboard with
  command history (`Up`/`Down`), cursor movement (`Left`/`Right`/`Home`/`End`),
  `Delete`, and Emacs-style keys (`Ctrl+A/E/K/U/W/L/C`). `Ctrl+C` cancels the
  current input line at the prompt or interrupts the foreground command (for
  example, `sleep`). The PS/2 driver translates arrow/edit keys to ANSI
  sequences so both input paths behave the same. Commands: `help`, `info`,
  `mem`, `map`, `cpu`, `uptime`, `ticks`,
  `echo`, `sleep <ms>`, `heaptest`, `runuser`, `history`, `clear`, `version`,
  `ls`, `cd <path>`, `pwd`, `pkgman`, `reboot`, `halt`, `poweroff`, `quit`.
- **Package manager (`pkgman`)** – native freestanding C port of
  [Auro](https://github.com/EliCJonas/auro) 1.6.1, maintained as its own
  sibling `pkgman` repository (`PKGMAN_DIR`) and integrated as a UCShell
  command. It supports Auro's `install`, `remove`, `load`, `list`, `repo`,
  `add-repo`, `remove-repo`, `get`, `update`, `fixperms`, and `help` commands
  plus `--insecure`/`-I`. Packages are read from the system partition:
  `.keg`/`.aro` archives use the Auro ZIP layout with uncompressed
  (`ZIP_STORED`) entries and map `data/`, `lib/`, `desktop/`, `icons/`, and
  root binaries to `/data`, `/lib`, `/desktop`, `/icons`, and `/bin`.
  `.ikeg`/`.iaro` descriptors are parsed natively, dependencies are resolved
  when already installed, and SHA-256 checksums are verified. Installed
  manifests and repository configuration are kept in the kernel heap until
  UCS has a writable filesystem; network commands report that networking is
  not available yet.
- **Ring 3 + ELF execution** – UCShell runs commands found in `/bin` and
  explicit executable paths as static non-PIE ELF64 user programs. The
  kernel maps PT_LOAD segments and a user stack, passes `argc`/`argv` in
  SysV stack order, drops to CPL3 via `iretq`, handles `int 0x80` syscalls
  (`write`, `exit`), validates user buffers, and cleans up mappings on exit.
  `runuser` still runs the embedded flat-binary demo. `/bin/hello` is a
  small example command built from `user/bin/hello.c`; dynamically linked
  binaries such as the host-built `/bin/bash` currently staged on the disk
  are detected and rejected with a clear diagnostic while the static
  Bash-UCS port is still in progress.
- **Panic / diagnostics** – formatted kernel `kprintf` and a
  serial/VGA/framebuffer panic path.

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
| `clear` | clear the framebuffer/VGA screen and send ANSI clear to the serial terminal |
| `version` | print kernel version |
| `ls` | list files and folders in the current directory (`ls /`, `ls /bin`) |
| `cd <path>` | change the current directory (`cd /bin`, `cd ..`) |
| `pwd` | print the current directory |
| `<command> [args...]` | run a static ELF64 executable from `/bin/<command>` (or an explicit path) |
| `pkgman <command> ...` | package manager ported from Auro (`pkgman help` lists commands) |
| `reboot` / `halt` / `poweroff` | machine control |
| `quit` | exit QEMU via `isa-debug-exit` |

## Source layout

```
moonshine/             Moonshine bootloader (own git repo: sources, Makefile,
                       include/moonshine/bootinfo.h, tools/mkimage.py, tests,
                       docs/PROTOCOL.md)
kernel/
  kernel.c             kernel entry, init sequence, panic
  console.c            connection of VGA + framebuffer + serial + keyboard
  shell.c              interactive kernel shell
  lib/                 string/memory functions and kprintf
  drivers/             VGA text, framebuffer + 8x16 font, serial, PS/2 keyboard
  mm/                  physical frame allocator and heap
  include/ucs/         portable kernel headers
  arch/x86_64/         x86_64-specific code and headers
user/                  embedded ring-3 demo program and ELF /bin command sources
user/bin/              example /bin commands (hello) staged into the filesystem
disk/                  staged system-partition root; disk/bin holds system binaries
packages/              package sources built into .keg/.ikeg fixtures for pkgman
tools/                 test_boot.py, mkfs.py, mkpkg.py (automated tests and disk tools)
docs/ARCHITECTURE.md   detailed design and memory map
```

Shell, filesystem, jobs, package manager, and bootloader sources live in
their sibling repositories (`UCShell`, `Kadaver`, `pkgman`, `moonshine`); the
UCS Makefile compiles/invokes them from configurable directory variables.

See [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) for the kernel architecture,
memory map, interrupt model and portability notes. Boot flow, disk layout and
the bootinfo ABI are documented in
[moonshine/docs/PROTOCOL.md](moonshine/docs/PROTOCOL.md).

## Testing

`make test` runs `tools/test_boot.py`, which:

1. Boots `../Builds/ucs.img` headless in QEMU, drives the shell over the serial
   console (help, info, E820 map, CPU features, heap test, ring-3 demo, timer
   sleep, echo), exercises terminal editing (Up-arrow history recall,
   backspace, Ctrl+U line kill, `history`, ANSI `clear`), checks filesystem
   navigation and layout (`ls /`, `ls /bin`, `cat /motd`, `cd /bin`, `pwd`,
   `cd ..`), runs `/bin` ELF commands (`hello`, arguments, explicit paths),
   exercises `pkgman` (version/help, installing and removing `.keg`
   packages, loading a checksum-verified `.ikeg` descriptor with dependency
   handling, listing, and repository configuration), and checks for expected
   output and absence of panics, exceptions or leaked escape sequences. It
   also checks that boot diagnostics precede the UCS about banner and that the
   OpenSoft Foundation credit is shown.
2. Boots headless and starts a long `sleep`, sends `Ctrl+C` over serial,
   verifies the foreground command is interrupted, and runs another command.
3. Boots headless with a QEMU monitor socket and injects keys through the
   emulated PS/2 keyboard using `sendkey`: runs `help`, types `echo kbdtst`,
   recalls it with the Up arrow, tests Backspace editing and `Ctrl+C`
   foreground interruption, and verifies the keyboard IRQ and ANSI key
   translation paths.

## Credits

UCS and Moonshine are developed by the
[OpenSoft Foundation](https://github.com/OpenSoft-Foundation).

`pkgman` is a native C port of [Auro](https://github.com/EliCJonas/auro) by
Eli Jonas, used under the MIT License.
