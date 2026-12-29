# UCS + Moonshine build system
#
# Requirements: GNU as, GNU ld, gcc, objcopy, python3, qemu-system-x86_64

# Target is x86_64. On x86_64 hosts use the native toolchain; on other hosts
# default to the x86_64 cross-toolchain (for example gcc-x86-64-linux-gnu /
# binutils-x86-64-linux-gnu on Debian/Ubuntu). Override CROSS_COMPILE as needed.
HOST_ARCH := $(shell uname -m)
ifneq ($(filter x86_64 amd64,$(HOST_ARCH)),)
CROSS_COMPILE ?=
else
CROSS_COMPILE ?= x86_64-linux-gnu-
endif

CC        := $(CROSS_COMPILE)gcc
LD        := $(CROSS_COMPILE)ld
AS        := $(CROSS_COMPILE)as
OBJCOPY   := $(CROSS_COMPILE)objcopy
PYTHON    := python3
QEMU      ?= qemu-system-x86_64

ARCH      ?= x86_64
ARCH_DIR  := kernel/arch/$(ARCH)

BUILD     := build
# Final disk images live in a sibling, non-Git Builds/ directory.
BUILDS_DIR ?= ../Builds
IMAGE     ?= $(BUILDS_DIR)/ucs.img

# Unstable builds are named after the source commit ID. Override GIT_COMMIT
# or UCS_VERSION explicitly for non-git builds or release builds.
GIT_COMMIT ?= $(shell git rev-parse --short HEAD 2>/dev/null || echo unknown)
ifeq ($(strip $(GIT_COMMIT)),)
GIT_COMMIT := unknown
endif
UCS_VERSION ?= unstable-$(GIT_COMMIT)
VERSION_HEADER := $(BUILD)/ucs_version.h

# Moonshine is maintained as a separate repository (see moonshine/README.md).
# Point MOONSHINE_DIR at any checkout of it; UCS consumes its build outputs
# and its canonical boot protocol header.
MOONSHINE_DIR ?= ../moonshine

# UCShell is maintained as a separate repository for its shell and filesystem
# implementation. Point UCSHELL_DIR at any checkout of it.
UCSHELL_DIR ?= ../UCShell

# Kadaver is the systemd-like jobs system repository.
# Point KADAVAR_DIR at any checkout of it.
KADAVAR_DIR ?= ../Kadaver

# pkgman is the native package manager module repository.
# Point PKGMAN_DIR at any checkout of it. When the checkout is absent the
# image is built without the optional pkgman shell command.
PKGMAN_DIR ?= ../pkgman
HAVE_PKGMAN := $(if $(wildcard $(PKGMAN_DIR)/kernel/pkgman.c),1,)

MOONSHINE_STAGE1 := $(MOONSHINE_DIR)/build/stage1.bin
MOONSHINE_STAGE2 := $(MOONSHINE_DIR)/build/stage2.bin
MOONSHINE_MKIMAGE := $(MOONSHINE_DIR)/tools/mkimage.py

# System-disk staging: copy disk/ and build the pkgman demo packages into
# build/disk before mkfs.py writes the system partition.
DISK_STAGE := $(BUILD)/disk
DISK_STAMP := $(BUILD)/disk.stamp
DISK_SOURCE_FILES := $(shell find disk -type f 2>/dev/null)
DISK_SOURCE_DIRS := $(shell find disk -type d 2>/dev/null)
PKG_SOURCE_FILES := $(shell find packages -type f 2>/dev/null)
PKG_SOURCE_DIRS := $(shell find packages -type d 2>/dev/null)

# Pin to baseline x86-64: some distro GCC builds (e.g. Ubuntu amd64v3
# packages) default to x86-64-v3 and emit BMI2/AVX instructions that older
# CPUs (and QEMU's default qemu64 model) do not support.
CFLAGS    := -std=gnu11 -m64 -march=x86-64 -mtune=generic \
             -ffreestanding -fno-builtin \
             -U_FORTIFY_SOURCE \
             -fno-stack-protector -fno-pic -fno-pie \
             -mno-red-zone -mno-mmx -mno-sse -mno-sse2 \
             -mcmodel=small -O2 -Wall -Wextra \
             -fno-asynchronous-unwind-tables -fno-unwind-tables \
             -fno-tree-loop-distribute-patterns \
             -I$(ARCH_DIR)/include -I$(MOONSHINE_DIR)/include -Ikernel/include \
             -I$(KADAVAR_DIR)/kernel/include -I$(UCSHELL_DIR)/kernel/include \
             $(if $(HAVE_PKGMAN),-I$(PKGMAN_DIR)/kernel/include -DUCS_WITH_PKGMAN=1) \
             -I$(BUILD)

ASFLAGS   := --64

# User-space /bin commands are static ET_EXEC ELF64 binaries linked at
# 0x400000. They use the small int 0x80 write/exit ABI implemented by the
# kernel (user/bin/crt0.S calls main(argc/argv stack pointer) and exits).
USER_BIN_CFLAGS := -std=gnu11 -m64 -march=x86-64 -mtune=generic \
                   -ffreestanding -fno-builtin \
                   -fno-stack-protector -fno-pic -fno-pie \
                   -mno-red-zone -mno-mmx -mno-sse -mno-sse2 \
                   -O2 -Wall -Wextra
USER_BIN_LDFLAGS := -m elf_x86_64 -nostdlib --build-id=none -T user/user.ld
USER_BIN_NAMES := hello
USER_BINS := $(addprefix $(BUILD)/bin/,$(USER_BIN_NAMES))

KERNEL_LDFLAGS := -m elf_x86_64 -nostdlib -z noexecstack --build-id=none \
                  -T $(ARCH_DIR)/linker.ld

KERNEL_C_SRCS := \
	kernel/kernel.c \
	kernel/console.c \
	kernel/lib/string.c \
	kernel/lib/kprintf.c \
	kernel/lib/klog.c \
	$(ARCH_DIR)/gdt.c \
	$(ARCH_DIR)/idt.c \
	$(ARCH_DIR)/pic.c \
	$(ARCH_DIR)/cpu.c \
	$(ARCH_DIR)/timer.c \
	$(ARCH_DIR)/vmm.c \
	$(ARCH_DIR)/user.c \
	kernel/drivers/vga.c \
	kernel/drivers/framebuffer.c \
	kernel/drivers/font8x16.c \
	kernel/drivers/driver.c \
	kernel/drivers/devfs.c \
	kernel/drivers/pci.c \
	kernel/drivers/virtio_net.c \
	kernel/drivers/net.c \
	kernel/drivers/serial.c \
	kernel/drivers/keyboard.c \
	kernel/drivers/ata.c \
	kernel/mm/pmm.c \
	kernel/mm/heap.c

KERNEL_S_SRCS := \
	$(ARCH_DIR)/entry.S \
	$(ARCH_DIR)/isr.S \
	$(ARCH_DIR)/user_mode.S \
	$(ARCH_DIR)/syscall_entry.S \
	kernel/user_hello_blob.S

KERNEL_OBJS := \
	$(patsubst kernel/%.c,$(BUILD)/kernel/%.o,$(KERNEL_C_SRCS)) \
	$(patsubst kernel/%.S,$(BUILD)/kernel/%.o,$(KERNEL_S_SRCS)) \
	$(BUILD)/kernel/shell.o \
	$(BUILD)/kernel/fs.o \
	$(BUILD)/kernel/jobs.o

ifneq ($(HAVE_PKGMAN),)
KERNEL_OBJS += $(BUILD)/kernel/pkgman.o
endif

# Generate the version header from the current commit ID. Rewrite it only when
# its contents change so unchanged builds do not trigger needless rebuilds.
$(VERSION_HEADER): FORCE
	@mkdir -p $(dir $@)
	@{ \
		echo '/* Generated by the UCS Makefile. Do not edit. */'; \
		echo '#pragma once'; \
		printf '#define UCS_GIT_COMMIT "%s"\n' '$(GIT_COMMIT)'; \
		printf '#define UCS_VERSION "%s"\n' '$(UCS_VERSION)'; \
	} > $@.tmp
	@cmp -s $@.tmp $@ || mv $@.tmp $@
	@rm -f $@.tmp

$(KERNEL_OBJS): $(VERSION_HEADER)

# UCShell (shell + filesystem), Kadaver (jobs) and pkgman (package manager)
# are maintained in separate repositories; UCS compiles them from
# UCSHELL_DIR / KADAVAR_DIR / PKGMAN_DIR.
$(BUILD)/kernel/shell.o: $(UCSHELL_DIR)/kernel/shell.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/kernel/pkgman.o: $(PKGMAN_DIR)/kernel/pkgman.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/kernel/fs.o: $(UCSHELL_DIR)/kernel/fs.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/kernel/jobs.o: $(KADAVAR_DIR)/kernel/jobs.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

QEMU_FLAGS ?= -drive format=raw,file=$(IMAGE) -m 128M -no-reboot \
              -device isa-debug-exit,iobase=0xf4,iosize=0x04

# Serial console on the current terminal, with no graphical output or monitor.
# This works over SSH, in CI, and on systems without X11/Wayland.
QEMU_TERMINAL_FLAGS ?= -display none -serial stdio -monitor none
# Graphical QEMU window plus serial mirror on the terminal.
QEMU_GRAPHICAL_FLAGS ?= -serial stdio -monitor none

.PHONY: all image kernel boot user run run-tty run-headless run-gui test clean FORCE
.DEFAULT_GOAL := all

all: image

image: $(IMAGE)

kernel: $(BUILD)/kernel.bin

# Build Moonshine through its own standalone build system.
boot: $(MOONSHINE_STAGE1) $(MOONSHINE_STAGE2)

user: $(BUILD)/user_hello.bin $(USER_BINS)

# Ring-3 demo program, linked at 0x400000 and embedded into the kernel.
$(BUILD)/user_hello.o: user/hello.S
	@mkdir -p $(BUILD)
	$(AS) $(ASFLAGS) -o $@ $<

$(BUILD)/user_hello.bin: $(BUILD)/user_hello.o user/linker.ld
	$(LD) -m elf_x86_64 -T user/linker.ld -o $@ $(BUILD)/user_hello.o

# /bin command binaries staged onto the system partition.
$(BUILD)/bin/crt0.o: user/bin/crt0.S
	@mkdir -p $(dir $@)
	$(AS) $(ASFLAGS) -o $@ $<

$(BUILD)/bin/%.o: user/bin/%.c
	@mkdir -p $(dir $@)
	$(CC) $(USER_BIN_CFLAGS) -c $< -o $@

$(BUILD)/bin/%: $(BUILD)/bin/crt0.o $(BUILD)/bin/%.o user/user.ld
	@mkdir -p $(dir $@)
	$(LD) $(USER_BIN_LDFLAGS) -o $@ $(BUILD)/bin/crt0.o $(BUILD)/bin/$*.o

$(BUILD)/kernel/user_hello_blob.o: $(BUILD)/user_hello.bin

$(BUILD)/kernel/%.o: kernel/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/kernel/%.o: $(KADAVAR_DIR)/kernel/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/kernel/%.o: kernel/%.S
	@mkdir -p $(dir $@)
	$(AS) $(ASFLAGS) -o $@ $<

$(BUILD)/kernel.elf: $(KERNEL_OBJS) $(ARCH_DIR)/linker.ld
	@mkdir -p $(BUILD)
	$(LD) $(KERNEL_LDFLAGS) -o $@ $(KERNEL_OBJS)

$(BUILD)/kernel.bin: $(BUILD)/kernel.elf
	$(OBJCOPY) -O binary $< $@

$(BUILD)/moonshine.stamp: FORCE
	@mkdir -p $(BUILD)
	$(MAKE) -C $(MOONSHINE_DIR) all \
		AS="$(AS)" LD="$(LD)" CROSS_COMPILE="$(CROSS_COMPILE)"
	@touch $@

$(MOONSHINE_STAGE1) $(MOONSHINE_STAGE2): $(BUILD)/moonshine.stamp
	@test -f $@ || { echo "Moonshine build did not produce $@" >&2; exit 1; }

$(DISK_STAMP): tools/mkpkg.py $(DISK_SOURCE_FILES) $(DISK_SOURCE_DIRS) \
               $(PKG_SOURCE_FILES) $(PKG_SOURCE_DIRS) $(USER_BINS)
	@mkdir -p $(BUILD)
	rm -rf $(DISK_STAGE)
	mkdir -p $(DISK_STAGE)/bin
	cp -a disk/. $(DISK_STAGE)/
	cp -a $(USER_BINS) $(DISK_STAGE)/bin/
	$(PYTHON) tools/mkpkg.py packages/libdemo --out-dir $(DISK_STAGE) \
		--version 1.0 --description "UCS libdemo dependency package"
	$(PYTHON) tools/mkpkg.py packages/demo --out-dir $(DISK_STAGE) \
		--version 1.0 --description "UCS demo package" --deps libdemo
	@touch $@

$(IMAGE): $(MOONSHINE_STAGE1) $(MOONSHINE_STAGE2) $(BUILD)/kernel.bin \
          $(MOONSHINE_MKIMAGE) tools/mkfs.py $(DISK_STAMP)
	@mkdir -p $(dir $@)
	$(PYTHON) $(MOONSHINE_MKIMAGE) \
		--stage1 $(MOONSHINE_STAGE1) \
		--stage2 $(MOONSHINE_STAGE2) \
		--kernel $(BUILD)/kernel.bin \
		--output $@ \
		--partition --kernel-part 1 --sys-part 2 --user-part 3
	$(PYTHON) tools/mkfs.py $@ $(DISK_STAGE)

# Terminal-only (serial) run; works without a display server.
# 'quit' exits QEMU with status 1 via isa-debug-exit, so ignore it here.
run: $(IMAGE)
	-$(QEMU) $(QEMU_FLAGS) $(QEMU_TERMINAL_FLAGS)

# Explicit aliases for terminal-only environments/scripts.
run-tty: run
run-headless: run

# Graphical QEMU window plus serial mirror. If no display server is available
# (for example, an SSH or console-only session), fall back to terminal mode.
run-gui: $(IMAGE)
ifeq ($(strip $(DISPLAY)$(WAYLAND_DISPLAY)),)
	@echo "No graphical display detected; using terminal mode (serial on stdio)." >&2
	-$(QEMU) $(QEMU_FLAGS) $(QEMU_TERMINAL_FLAGS)
else
	-$(QEMU) $(QEMU_FLAGS) $(QEMU_GRAPHICAL_FLAGS)
endif

# Automated boot and shell smoke test.
test: $(IMAGE)
	$(PYTHON) tools/test_boot.py $(IMAGE) --expected-version "$(UCS_VERSION)"

clean:
	rm -rf $(BUILD)
	rm -f $(IMAGE)
	$(MAKE) -C $(MOONSHINE_DIR) clean

# Marker for rules that must run on every invocation (e.g. Moonshine submake).
FORCE:
