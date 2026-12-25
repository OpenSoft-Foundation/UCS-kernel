# UCS + Moonshine build system
#
# Requirements: GNU as, GNU ld, gcc, objcopy, python3, qemu-system-x86_64

CC        := gcc
LD        := ld
AS        := as
OBJCOPY   := objcopy
PYTHON    := python3
QEMU      := qemu-system-x86_64

ARCH      ?= x86_64
ARCH_DIR  := kernel/arch/$(ARCH)

BUILD     := build
IMAGE     := $(BUILD)/ucs.img

# Moonshine is maintained as a separate repository (see moonshine/README.md).
# Point MOONSHINE_DIR at any checkout of it; UCS consumes its build outputs
# and its canonical boot protocol header.
MOONSHINE_DIR ?= ../moonshine

# UCShell is maintained as a separate repository for its shell and filesystem
# implementation. Point UCSHELL_DIR at any checkout of it.
UCSHELL_DIR ?= /home/ecjonas/Projects/UCS/UCShell

# Kadaver is the systemd-like jobs system repository.
# Point KADAVAR_DIR at any checkout of it.
KADAVAR_DIR ?= /home/ecjonas/Projects/UCS/Kadaver

MOONSHINE_STAGE1 := $(MOONSHINE_DIR)/build/stage1.bin
MOONSHINE_STAGE2 := $(MOONSHINE_DIR)/build/stage2.bin
MOONSHINE_MKIMAGE := $(MOONSHINE_DIR)/tools/mkimage.py

CFLAGS    := -std=gnu11 -m64 -ffreestanding -fno-builtin \
             -fno-stack-protector -fno-pic -fno-pie \
             -mno-red-zone -mno-mmx -mno-sse -mno-sse2 \
             -mcmodel=small -O2 -Wall -Wextra \
             -fno-asynchronous-unwind-tables -fno-unwind-tables \
             -fno-tree-loop-distribute-patterns \
             -I$(ARCH_DIR)/include -I$(MOONSHINE_DIR)/include -Ikernel/include \
             -I$(KADAVAR_DIR)/kernel/include -I$(UCSHELL_DIR)/kernel/include

ASFLAGS   := --64

KERNEL_LDFLAGS := -m elf_x86_64 -nostdlib -z noexecstack --build-id=none \
                  -T $(ARCH_DIR)/linker.ld

KERNEL_C_SRCS := \
	kernel/kernel.c \
	kernel/console.c \
	kernel/lib/string.c \
	kernel/lib/kprintf.c \
	$(ARCH_DIR)/gdt.c \
	$(ARCH_DIR)/idt.c \
	$(ARCH_DIR)/pic.c \
	$(ARCH_DIR)/cpu.c \
	$(ARCH_DIR)/timer.c \
	$(ARCH_DIR)/vmm.c \
	$(ARCH_DIR)/user.c \
	kernel/drivers/vga.c \
	kernel/drivers/serial.c \
	kernel/drivers/keyboard.c \
	kernel/drivers/ata.c \
	kernel/mm/pmm.c \
	kernel/mm/heap.c

KERNEL_S_SRCS := \
	$(ARCH_DIR)/entry.S \
	$(ARCH_DIR)/isr.S \
	$(ARCH_DIR)/user_mode.S \
	kernel/user_hello_blob.S

KERNEL_OBJS := \
	$(patsubst kernel/%.c,$(BUILD)/kernel/%.o,$(KERNEL_C_SRCS)) \
	$(patsubst kernel/%.S,$(BUILD)/kernel/%.o,$(KERNEL_S_SRCS)) \
	$(BUILD)/kernel/shell.o \
	$(BUILD)/kernel/fs.o \
	$(BUILD)/kernel/jobs.o

# UCShell (shell + filesystem) and Kadaver (jobs) are maintained in separate
# repositories; UCS compiles them from UCSHELL_DIR / KADAVAR_DIR.
$(BUILD)/kernel/shell.o: $(UCSHELL_DIR)/kernel/shell.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/kernel/fs.o: $(UCSHELL_DIR)/kernel/fs.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/kernel/jobs.o: $(KADAVAR_DIR)/kernel/jobs.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

QEMU_FLAGS := -drive format=raw,file=$(IMAGE) -m 128M -no-reboot \
              -device isa-debug-exit,iobase=0xf4,iosize=0x04

.PHONY: all image kernel boot user run run-gui test clean FORCE

all: image

image: $(IMAGE)

kernel: $(BUILD)/kernel.bin

# Build Moonshine through its own standalone build system.
boot: $(MOONSHINE_STAGE1) $(MOONSHINE_STAGE2)

user: $(BUILD)/user_hello.bin

# Ring-3 demo program, linked at 0x400000 and embedded into the kernel.
$(BUILD)/user_hello.o: user/hello.S
	@mkdir -p $(BUILD)
	$(AS) $(ASFLAGS) -o $@ $<

$(BUILD)/user_hello.bin: $(BUILD)/user_hello.o user/linker.ld
	$(LD) -m elf_x86_64 -T user/linker.ld -o $@ $(BUILD)/user_hello.o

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
	$(MAKE) -C $(MOONSHINE_DIR) all
	@touch $@

$(MOONSHINE_STAGE1) $(MOONSHINE_STAGE2): $(BUILD)/moonshine.stamp
	@test -f $@ || { echo "Moonshine build did not produce $@" >&2; exit 1; }

$(IMAGE): $(MOONSHINE_STAGE1) $(MOONSHINE_STAGE2) $(BUILD)/kernel.bin $(MOONSHINE_MKIMAGE)
	$(PYTHON) $(MOONSHINE_MKIMAGE) \
		--stage1 $(MOONSHINE_STAGE1) \
		--stage2 $(MOONSHINE_STAGE2) \
		--kernel $(BUILD)/kernel.bin \
		--output $@ \
		--partition --kernel-part 1 --sys-part 2 --user-part 3
	$(PYTHON) tools/mkfs.py $@ disk

# Terminal-only (serial) run; works without a display.
# 'quit' exits QEMU with status 1 via isa-debug-exit, so ignore it here.
run: $(IMAGE)
	-$(QEMU) $(QEMU_FLAGS) -display none -serial stdio -monitor none

# Graphical QEMU window plus serial mirror on the terminal.
run-gui: $(IMAGE)
	-$(QEMU) $(QEMU_FLAGS) -serial stdio

# Automated boot and shell smoke test.
test: $(IMAGE)
	$(PYTHON) tools/test_boot.py $(IMAGE)

clean:
	rm -rf $(BUILD)
	$(MAKE) -C $(MOONSHINE_DIR) clean

# Marker for rules that must run on every invocation (e.g. Moonshine submake).
FORCE:
