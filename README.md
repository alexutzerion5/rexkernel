# RexOS v0.4.0 / rexkernel

A bare-metal, multi-architecture operating system and Windows 11-class compositing desktop environment (**RexDE v3**) written from scratch in C23 and GAS assembly — targeting **x86_64** and **aarch64** (with an extensible HAL and `riscv64` porting contract), compiled with Clang 19 + LLD at `-Wall -Wextra -Werror` (zero warnings).

![RexOS v0.4.0 Desktop — SMP 4-Core, Intel E1000 TCP/IP, FAT32 Disk, Ring 3 ELF64](screenshots/rexos-v04-desktop.png)

![RexOS v0.4.0 UX — Live Start Menu Search & Acrylic Quick Settings Flyout](screenshots/rexos-v04-ux.png)

## What's in RexOS v0.4.0

### Core Kernel (`rexkernel`)
- **Multi-Arch Boot & HAL (`arch/x86_64/`, `arch/aarch64/`)**: Multiboot1 to 64-bit Long Mode, 64-bit GDT + TSS (`LTR`), 48-vector IDT, 8259 PIC remap + **100 Hz PIT IRQ0** preemptive timer, COM1 UART, `RDTSC`, CMOS RTC on `x86_64`; EL2->EL1 entry, `VBAR_EL1`, PL011 UART, `CNTVCT_EL0`, PL031 RTC on `aarch64`.
- **True Ring 3 (`CPL=3`) Userspace ELF64 (`kernel/user.c`, `kernel/elf.c`)**: Isolated user-accessible pages (`PTE_USER`), `IRETQ` entry into Ring 3 (`CS=0x23`, `SS=0x1B`), and dual-mode hardware `SYSCALL`/`SYSRET` (`SYS_WRITE`, `SYS_GETPID`, `SYS_EXIT`) — verified by an ELF64 userspace binary that checks its own `CS & 3 == 3`, invokes 3 hardware syscalls, and exits cleanly with code `42`.
- **ACPI MADT SMP Multi-Core Discovery (`kernel/acpi.c`)**: Parses ACPI RSDP -> RSDT/XSDT -> MADT (`APIC`) + CPUID topology to discover all CPUs under `-smp 4`, exposed via `/proc/cpuinfo`, `lscpu`, and Task Manager.
- **1 EB (`2^60` B) Memory Architecture (`kernel/pmm.c`, `kernel/slab.c`, `kernel/vmm.c`)**: O(1) 2-level bitmap PMM + 60-bit sparse multi-zone allocator (1 GiB huge pages up to 1 EB), 64-byte cache-line-aligned 8-class Slab allocator (16 B..2048 B), and 4-level/LA57-ready VMM.
- **Concurrency & Scheduling (`kernel/sched.c`, `kernel/ringbuf.c`)**: Ticket spinlocks, lock-free SPSC & Vyukov MPSC ring buffers, and O(1) 64-level priority-bitmap scheduler.

### Persistent Storage & Bootable ISO
- **ATA PIO Block Driver (`kernel/ata.c`)**: LBA28/LBA48 sector read/write/flush + `IDENTIFY` on `x86_64`, with a FAT32-formatted RAM-disk fallback when no IDE drive is attached (including `aarch64`).
- **FAT32 Filesystem (`kernel/fat32.c`)**: Full BPB/MBR parsing, FAT cluster allocation/freeing, 8.3 + LFN read, directory listing, file read/write/create/delete, and `mkdir`, mounted seamlessly at `/disk` inside VFS (`kernel/vfs.c`). Verified across two separate QEMU reboots + host `mtools`.
- **Bootable GRUB ISO (`build/rexos.iso`)**: Multiboot ISO built via `grub-mkrescue` offering both **RexDE Desktop** and **Self-Test & Benchmarks** entries.

### Real Networking (PCI + Intel E1000 + TCP/IP)
- **PCI Bus Enumerator (`kernel/pci.c`)**: `0xCF8`/`0xCFC` bus discovery & Bus Master enabling (`lspci`).
- **Intel E1000 NIC Driver (`kernel/e1000.c`)**: PCI `8086:100E` MMIO BAR0 driver, EEPROM/RAL0 MAC discovery, 32-entry RX/TX descriptor rings.
- **Network Stack (`kernel/net.c`)**: Ethernet II, ARP + cache, IPv4 + RFC 1071 checksum, ICMP Echo Request/Reply (`ping`), UDP + full DHCP client (`DISCOVER -> OFFER -> REQUEST -> ACK`), and TCP client (`httpget`).

### RexDE v3 — Windows 11-Class Compositing Desktop (`kernel/de.c`, `kernel/de_apps.c`)
- **16K-Ready Display Engine**: Live `1280x800x32bpp` Bochs VBE framebuffer with 64-bit stride & DPI scaling validated up to `15360x8640` (16K UHD, 8x DPI).
- **Windows 11 UX**: Baked anti-aliased TrueType fonts, procedural **Bloom** / **Midnight Slate** / **Warm Sunset** wallpapers, 2-pass separable Acrylic frosted-glass taskbar, **Live Start Menu Search** (filters apps & `/disk` FAT32 files in real time), **Quick Settings Acrylic flyout** (live E1000 IP, Dark/Light theme, Wallpaper, FAT32 status, Brightness & Volume sliders), **Desktop & File Explorer right-click context menus**, **Window Edge Snapping + translucent snap preview** (drag or `Alt+Left/Right/Up`), **Alt+Tab Acrylic window switcher**, and **Ctrl+C / Ctrl+V shared clipboard**.
- **7 Working Apps**: **Windows Terminal (`rexsh`)**, **File Explorer** (with live `/disk` FAT32, `+ File`, `+ Dir`, `Del`), **Task Manager** (4-core SMP bars, E1000 NIC, FAT32 disk, Ring 3 status, 1 EB RAM, Slab), **Notepad**, **Calculator**, **Paint**, and **Settings**.

## Build, Test & Run

```bash
# Build and run all 20 kernel & OS self-tests on both x86_64 (-smp 4) and aarch64
make clean && make test

# Create 34 MiB FAT32 disk image and verify real cross-reboot persistence across two QEMU boots
make disk
make test-disk

# Verify live Intel E1000 DHCP + ICMP ping + TCP HTTP GET in QEMU SLIRP
make test-net

# Build bootable GRUB ISO (build/rexos.iso) and verify QEMU CD-ROM boot
make iso
make test-iso

# Boot RexDE v3 interactively in QEMU (with FAT32 disk & E1000 NIC)
make run-gui-x86_64

# Capture live 1280x800 QEMU screenshots
make screenshot-x86_64
```
