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
	kernel/ata.c \
	kernel/fat32.c \
	kernel/pci.c \
	kernel/e1000.c \
	kernel/net.c \
	kernel/acpi.c \
	kernel/user.c \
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

.PHONY: all build-x86_64 build-aarch64 build-gui-x86_64 test-x86_64 test-aarch64 test disk test-disk iso test-iso test-net screenshot-x86_64 run-gui-x86_64 clean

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
		-machine q35 -cpu max -smp 4 -m 256M \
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

screenshot-x86_64: build-gui-x86_64 disk
	@mkdir -p screenshots
	@python3 tools/capture_screenshot.py $(X86_GUI_ELF) screenshots/rexos-v04-desktop.png screenshots/rexos-v04-ux.png $(DISK_IMG)

run-gui-x86_64: build-gui-x86_64
	qemu-system-x86_64 -machine q35 -cpu max -m 256M -vga std -serial stdio -kernel $(X86_GUI_ELF)

DISK_IMG      := $(BUILD_DIR)/rexos-disk.img
DISK_TEST_IMG := $(BUILD_DIR)/rexos-disk-test.img
ISO_IMG       := $(BUILD_DIR)/rexos.iso
MKFS_FAT      := $(shell which mkfs.fat 2>/dev/null || echo /usr/sbin/mkfs.fat)

disk:
	@mkdir -p $(BUILD_DIR)
	dd if=/dev/zero of=$(DISK_IMG) bs=1M count=34 status=none
	$(MKFS_FAT) -F 32 -s 1 -n REXOSDISK $(DISK_IMG) >/dev/null
	@printf "Welcome to RexOS v0.4.0 Persistent FAT32 Disk!\nMounted automatically at /disk via ATA PIO.\n" > $(BUILD_DIR)/_readme.txt
	@printf "RexOS Persistent Notes\n======================\nFiles saved here survive full VM reboots.\n" > $(BUILD_DIR)/_notes.txt
	mcopy -i $(DISK_IMG) $(BUILD_DIR)/_readme.txt ::/README.TXT
	mcopy -i $(DISK_IMG) $(BUILD_DIR)/_notes.txt ::/NOTES.TXT
	@rm -f $(BUILD_DIR)/_readme.txt $(BUILD_DIR)/_notes.txt
	@echo "[DISK] Created 34 MiB FAT32 disk image: $(DISK_IMG)"

test-disk: build-x86_64
	@mkdir -p $(BUILD_DIR)
	@rm -f $(DISK_TEST_IMG)
	dd if=/dev/zero of=$(DISK_TEST_IMG) bs=1M count=34 status=none
	$(MKFS_FAT) -F 32 -s 1 -n REXOSDISK $(DISK_TEST_IMG) >/dev/null
	@printf "RexOS FAT32 Persistence Test Disk\n" > $(BUILD_DIR)/_readme.txt
	mcopy -i $(DISK_TEST_IMG) $(BUILD_DIR)/_readme.txt ::/README.TXT
	@rm -f $(BUILD_DIR)/_readme.txt
	@echo "=== FAT32 Cross-Reboot Persistence Test: BOOT 1 (Write) ==="
	@set +e; \
	out1=$$(timeout 30 qemu-system-x86_64 \
		-machine pc -cpu max -m 256M \
		-nographic -no-reboot \
		-device isa-debug-exit,iobase=0xf4,iosize=0x04 \
		-drive file=$(DISK_TEST_IMG),format=raw,if=ide \
		-kernel $(X86_ELF)); \
	rc=$$?; \
	echo "$$out1" | grep -E "Block:|FAT32:|DISK-BOOT1|ALL TESTS PASSED|FAIL"; \
	if [ "$$rc" -ne 1 ]; then echo "Boot 1 unexpected exit $$rc"; exit 1; fi; \
	echo "$$out1" | grep -q "DISK-BOOT1.*ATA PIO" || { echo "Boot 1 missing ATA PIO write"; exit 1; }
	@echo "=== FAT32 Cross-Reboot Persistence Test: BOOT 2 (Read & Verify) ==="
	@set +e; \
	out2=$$(timeout 30 qemu-system-x86_64 \
		-machine pc -cpu max -m 256M \
		-nographic -no-reboot \
		-device isa-debug-exit,iobase=0xf4,iosize=0x04 \
		-drive file=$(DISK_TEST_IMG),format=raw,if=ide \
		-kernel $(X86_ELF)); \
	rc=$$?; \
	echo "$$out2" | grep -E "Block:|FAT32:|DISK-BOOT2|ALL TESTS PASSED|FAIL"; \
	if [ "$$rc" -ne 1 ]; then echo "Boot 2 unexpected exit $$rc"; exit 1; fi; \
	echo "$$out2" | grep -q "DISK-BOOT2.*ATA PIO" || { echo "Boot 2 missing ATA PIO verify"; exit 1; }
	@echo "=== Host mtools verification of PERSIST.TXT on FAT32 image ==="
	@mtype -i $(DISK_TEST_IMG) ::/PERSIST.TXT | grep -q "REXOS-PERSIST-V04-STAMP-987654321"
	@echo "[PASS] Cross-reboot FAT32 persistence + host mtools readback verified!"

iso: build-gui-x86_64 build-x86_64
	@rm -rf $(BUILD_DIR)/isodir
	@mkdir -p $(BUILD_DIR)/isodir/boot/grub
	cp $(X86_GUI_ELF) $(BUILD_DIR)/isodir/boot/rexos-gui.elf
	cp $(X86_ELF)     $(BUILD_DIR)/isodir/boot/rexos-test.elf
	@printf 'set timeout=1\nset default=0\n\nmenuentry "RexOS v0.4.0 (RexDE Desktop)" {\n    multiboot /boot/rexos-gui.elf\n    boot\n}\n\nmenuentry "RexOS v0.4.0 (Self-Test & Benchmarks)" {\n    multiboot /boot/rexos-test.elf\n    boot\n}\n' > $(BUILD_DIR)/isodir/boot/grub/grub.cfg
	grub-mkrescue -o $(ISO_IMG) $(BUILD_DIR)/isodir 2>/dev/null
	@ls -lh $(ISO_IMG)

test-iso: iso
	@echo "=== Booting $(ISO_IMG) in QEMU ==="
	@set +e; \
	out=$$(timeout 15 qemu-system-x86_64 \
		-machine pc -cpu max -m 256M \
		-display none -serial stdio -no-reboot \
		-cdrom $(ISO_IMG) -boot d 2>/dev/null); \
	echo "$$out" | head -n 25; \
	echo "$$out" | grep -q "REXOS" && echo "$$out" | grep -q "\[REXDE\] READY" && echo "[PASS] Bootable ISO verified in QEMU!"

test-net: build-x86_64
	@echo "=== Live E1000 Networking Test (DHCP + ICMP Ping + TCP HTTP GET) ==="
	@set +e; \
	rm -rf $(BUILD_DIR)/http_test && mkdir -p $(BUILD_DIR)/http_test; \
	printf "REXOS-TCP-HTTP-OK-V04\n" > $(BUILD_DIR)/http_test/index.html; \
	python3 -m http.server 18080 --bind 127.0.0.1 --directory $(BUILD_DIR)/http_test >/dev/null 2>&1 & \
	HTTP_PID=$$!; \
	sleep 0.5; \
	out=$$(timeout 30 qemu-system-x86_64 \
		-machine pc -cpu max -m 256M \
		-nographic -no-reboot \
		-device isa-debug-exit,iobase=0xf4,iosize=0x04 \
		-netdev user,id=n0 -device e1000,netdev=n0 \
		-kernel $(X86_ELF)); \
	rc=$$?; \
	kill $$HTTP_PID 2>/dev/null || true; \
	wait $$HTTP_PID 2>/dev/null || true; \
	echo "$$out" | grep -E "PCI:|Net:|NET-DHCP|NET-PING|NET-HTTP|REXOS-TCP-HTTP|PASS.*Network|ALL TESTS PASSED|FAIL"; \
	if [ "$$rc" -ne 1 ]; then echo "QEMU net test unexpected exit $$rc"; exit 1; fi; \
	echo "$$out" | grep -q "NET-DHCP.*10\.0\.2\.15" || { echo "Missing DHCP 10.0.2.15"; exit 1; }; \
	echo "$$out" | grep -q "NET-PING.*10\.0\.2\.2" || { echo "Missing ICMP reply from 10.0.2.2"; exit 1; }; \
	echo "$$out" | grep -q "REXOS-TCP-HTTP-OK-V04" || { echo "Missing TCP HTTP response payload"; exit 1; }; \
	echo "[PASS] Live E1000 DHCP + ICMP + TCP HTTP GET verified in QEMU!"
