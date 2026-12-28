CC      := clang
LD      := ld.lld
OBJCOPY := llvm-objcopy

COMMON_CFLAGS := -std=c23 -ffreestanding -fno-builtin -fno-stack-protector \
                 -fno-pie -fno-pic -O2 -Wall -Wextra -Werror -Iinclude

# x86_64 flags: disable red-zone (kernel/interrupt safety) & use kernel/small code model
X86_CFLAGS  := $(COMMON_CFLAGS) --target=x86_64-unknown-none-elf -mno-red-zone -mcmodel=small
X86_ASFLAGS := $(X86_CFLAGS)

# aarch64 flags: strict alignment safe, general regs / standard EL1
ARM_CFLAGS  := $(COMMON_CFLAGS) --target=aarch64-unknown-none-elf -mgeneral-regs-only -mstrict-align
ARM_ASFLAGS := $(ARM_CFLAGS)

KERNEL_SRCS := \
	kernel/main.c \
	kernel/serial.c \
	kernel/pmm.c \
	kernel/slab.c \
	kernel/vmm.c \
	kernel/ringbuf.c \
	kernel/sched.c \
	kernel/syscall.c \
	kernel/vfs.c \
	kernel/shell.c \
	kernel/gfx.c \
	kernel/font8x16.c \
	kernel/fonts_aa.c \
	kernel/elf.c \
	kernel/de_icons.c \
	kernel/de_apps.c \
	kernel/de.c \
	kernel/selftest.c

X86_ASM_SRCS := arch/x86_64/boot.S arch/x86_64/entry.S
X86_C_SRCS   := arch/x86_64/hal_x86_64.c arch/x86_64/mmu_x86_64.c $(KERNEL_SRCS)

ARM_ASM_SRCS := arch/aarch64/boot.S arch/aarch64/entry.S
ARM_C_SRCS   := arch/aarch64/hal_aarch64.c arch/aarch64/mmu_aarch64.c $(KERNEL_SRCS)

BUILD_DIR := build
X86_OBJ_DIR := $(BUILD_DIR)/obj-x86_64
ARM_OBJ_DIR := $(BUILD_DIR)/obj-aarch64

X86_OBJS := $(patsubst %.S,$(X86_OBJ_DIR)/%.o,$(X86_ASM_SRCS)) \
            $(patsubst %.c,$(X86_OBJ_DIR)/%.o,$(X86_C_SRCS))

ARM_OBJS := $(patsubst %.S,$(ARM_OBJ_DIR)/%.o,$(ARM_ASM_SRCS)) \
            $(patsubst %.c,$(ARM_OBJ_DIR)/%.o,$(ARM_C_SRCS))

X86_ELF64 := $(BUILD_DIR)/rexkernel-x86_64.elf64
X86_ELF   := $(BUILD_DIR)/rexkernel-x86_64.elf
ARM_ELF   := $(BUILD_DIR)/rexkernel-aarch64.elf

.PHONY: all build-x86_64 build-aarch64 build-gui-x86_64 test-x86_64 test-aarch64 test screenshot-x86_64 run-gui-x86_64 clean

all: build-x86_64 build-aarch64

$(X86_OBJ_DIR)/%.o: %.S
	@mkdir -p $(dir $@)
	$(CC) $(X86_ASFLAGS) -c $< -o $@

$(X86_OBJ_DIR)/%.o: %.c
	@mkdir -p $(dir $@)
	$(CC) $(X86_CFLAGS) -c $< -o $@

$(ARM_OBJ_DIR)/%.o: %.S
	@mkdir -p $(dir $@)
	$(CC) $(ARM_ASFLAGS) -c $< -o $@

$(ARM_OBJ_DIR)/%.o: %.c
	@mkdir -p $(dir $@)
	$(CC) $(ARM_CFLAGS) -c $< -o $@

$(X86_ELF64): $(X86_OBJS) arch/x86_64/linker.ld
	@mkdir -p $(BUILD_DIR)
	$(LD) -T arch/x86_64/linker.ld -nostdlib --gc-sections -o $@ $(X86_OBJS)

$(X86_ELF): $(X86_ELF64)
	$(OBJCOPY) -O elf32-i386 $< $@

$(ARM_ELF): $(ARM_OBJS) arch/aarch64/linker.ld
	@mkdir -p $(BUILD_DIR)
	$(LD) -T arch/aarch64/linker.ld -nostdlib --gc-sections -o $@ $(ARM_OBJS)

build-x86_64: $(X86_ELF)

build-aarch64: $(ARM_ELF)

test-x86_64: build-x86_64
	@set +e; \
	timeout 30 qemu-system-x86_64 \
		-machine q35 -cpu max -m 256M \
		-nographic -no-reboot \
		-device isa-debug-exit,iobase=0xf4,iosize=0x04 \
		-kernel $(X86_ELF); \
	rc=$$?; \
	if [ "$$rc" -eq 1 ]; then exit 0; else echo "QEMU x86_64 exited with unexpected code $$rc"; exit 1; fi

test-aarch64: build-aarch64
	@timeout 30 qemu-system-aarch64 \
		-machine virt -cpu cortex-a72 -m 256M \
		-nographic -no-reboot \
		-semihosting-config enable=on,target=native \
		-kernel $(ARM_ELF)

test: test-x86_64 test-aarch64

clean:
	rm -rf $(BUILD_DIR)

# Interactive / Screenshot GUI build (REX_GUI_MODE=1)
X86_GUI_OBJ_DIR := $(BUILD_DIR)/obj-x86_64-gui
X86_GUI_OBJS    := $(patsubst %.S,$(X86_GUI_OBJ_DIR)/%.o,$(X86_ASM_SRCS)) \
                   $(patsubst %.c,$(X86_GUI_OBJ_DIR)/%.o,$(X86_C_SRCS))
X86_GUI_ELF64   := $(BUILD_DIR)/rexos-gui-x86_64.elf64
X86_GUI_ELF     := $(BUILD_DIR)/rexos-gui-x86_64.elf

$(X86_GUI_OBJ_DIR)/%.o: %.S
	@mkdir -p $(dir $@)
	$(CC) $(X86_ASFLAGS) -DREX_GUI_MODE=1 -c $< -o $@

$(X86_GUI_OBJ_DIR)/%.o: %.c
	@mkdir -p $(dir $@)
	$(CC) $(X86_CFLAGS) -DREX_GUI_MODE=1 -c $< -o $@

$(X86_GUI_ELF64): $(X86_GUI_OBJS) arch/x86_64/linker.ld
	@mkdir -p $(BUILD_DIR)
	$(LD) -T arch/x86_64/linker.ld -nostdlib --gc-sections -o $@ $(X86_GUI_OBJS)

$(X86_GUI_ELF): $(X86_GUI_ELF64)
	$(OBJCOPY) -O elf32-i386 $< $@

build-gui-x86_64: $(X86_GUI_ELF)

screenshot-x86_64: build-gui-x86_64
	@mkdir -p screenshots
	@python3 tools/capture_screenshot.py $(X86_GUI_ELF) screenshots/rexos-desktop.png screenshots/rexos-startmenu.png

run-gui-x86_64: build-gui-x86_64
	qemu-system-x86_64 -machine q35 -cpu max -m 256M -vga std -serial stdio -kernel $(X86_GUI_ELF)
