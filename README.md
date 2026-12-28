# RexOS & RexKernel

**RexOS** is a zero-bloat, bare-metal multi-architecture operating system built from scratch in freestanding C23 and hand-tuned GAS assembly on top of **rexkernel**, featuring the **RexDE** compositing desktop environment.

![RexOS + RexDE running bare-metal on x86_64 in QEMU](screenshots/rexde-x86_64.png)

## Architecture & Subsystems

### Multi-Architecture Kernel (`rexkernel`)
- **`x86_64` (`arch/x86_64/`)**: Multiboot1 to 64-bit long mode with 4 GiB 2 MiB-page identity map, GDT/IDT, COM1 UART, `RDTSC`, `LSTAR` `SYSCALL`, PCI BAR0 + Bochs VBE DISPI `1024x768x32bpp` linear framebuffer driver, and PS/2 keyboard & mouse polling drivers.
- **`aarch64` (`arch/aarch64/`)**: EL2→EL1 entry, 2 KiB `VBAR_EL1` vector table, PL011 UART, `CNTVCT_EL0`, fast `SVC #0` syscall path, and unified `1024x768x32bpp` framebuffer HAL.
- **`riscv64` (`arch/riscv64/`)**: Documented HAL porting contract and stub for clean future bring-up.

### Core OS Services (`kernel/`)
- **Memory Management**:
  - `pmm.c`: O(1) 2-level hierarchical bitmap physical frame allocator (4 KiB frames).
  - `slab.c`: 64-byte cache-line-aligned slab allocator across 8 power-of-2 size classes (`16 B .. 2048 B`) with per-class live telemetry.
  - `vmm.c`: 4-level page-table mapping, translation, flags, unmapping, and TLB invalidation (`invlpg` / `tlbi vaae1is`).
- **Concurrency & Scheduling**:
  - `include/rex/sync.h`: Fair 64-byte-aligned ticket spinlocks (`Acquire`/`Release` + `pause`/`yield`).
  - `ringbuf.c`: Lock-free SPSC and Vyukov MPSC ring buffers.
  - `sched.c`: O(1) 64-level priority-bitmap scheduler (`__builtin_ctzll`) with callee-saved assembly context switching.
- **Hierarchical VFS & RamFS (`vfs.c`)**:
  - Full in-memory tree supporting directories, regular files, and dynamic `/proc` virtual files (`/proc/meminfo`, `/proc/sched`, `/proc/uptime`, `/etc/os-release`, `/etc/hostname`, `/home/alex/welcome.txt`, `/home/alex/architecture.txt`).
- **Interactive Kernel Shell — `rexsh` (`shell.c`)**:
  - Pluggable output sink (serial UART or `RexTerm` GUI window) with commands: `help`, `uname`, `version`, `pwd`, `cd`, `ls`, `cat`, `write`, `mkdir`, `rm`, `ps`, `mem`, `uptime`, `bench`, `echo`, `hexdump`, `clear`.

### 2D Graphics & `RexDE` Compositing Desktop (`gfx.c`, `font8x16.c`, `de.c`)
- Double-buffered 32-bit ARGB rasterizer with 64-bit blits, clipping rectangles, hairline borders, rounded rectangles, alpha-blended drop shadows, sparklines, and a crisp 8×16 monospace ASCII bitmap font.
- Z-ordered window manager with top status bar (live PMM, thread count, uptime), minimal bottom dock, draggable windows, mouse cursor rendering, and keyboard routing.
- **4 Live Built-in Apps**:
  1. **RexTerm**: Live terminal backed by `rexsh` (pre-runs `uname`, `ls /`, `cat /etc/os-release`, `ps`, and accepts live keyboard input).
  2. **System Monitor**: Live PMM usage bar, 8-class Slab breakdown, live scheduler thread table, and hardware-counter telemetry sparkline.
  3. **File Explorer**: Live RamFS/VFS browser across `/`, `/etc`, `/proc`, and `/home/alex` with live file preview.
  4. **Kernel Benchmarks**: Live hardware-counter (`RDTSC` / `CNTVCT_EL0`) latency results and relative bars.

## Build, Test & Run

### Prerequisites
- `clang` (C23), `ld.lld`, `llvm-objcopy`, `make`
- `qemu-system-x86_64`, `qemu-system-aarch64`
- `python3` + `Pillow` (for `make screenshot-x86_64`)

### Commands
```bash
make test               # Build & run all 11 self-tests + microbenchmarks on x86_64 and aarch64
make test-x86_64        # Run x86_64 QEMU test suite only
make test-aarch64       # Run aarch64 QEMU test suite only
make screenshot-x86_64  # Boot RexDE in QEMU (-vga std) and capture screenshots/rexde-x86_64.png
make run-gui-x86_64     # Launch RexOS + RexDE interactively in QEMU
```

## Observed QEMU Microbenchmarks

Measured under QEMU TCG emulation (`make clean && make test`; `x86_64` `RDTSC` at 1.0 GHz nominal, `aarch64` `CNTVCT_EL0` at 62.5 MHz):

| Benchmark | `x86_64` (ticks/op) | `aarch64` (ticks/op) | Ops |
| --- | ---: | ---: | ---: |
| PMM frame alloc + free | 156.52 | 5.95 | 10,000 |
| Slab 64B alloc + free | 158.94 | 5.71 | 50,000 |
| Lock-free SPSC push + pop | 101.23 | 4.22 | 50,000 |
| Lock-free MPSC push + pop | 124.97 | 5.08 | 50,000 |
| Context switch (`sched_yield`) | 185.40 | 4.19 | 20,000 |
| Syscall round-trip (`SYS_IPC_PING`) | 643.27 | 58.87 | 20,000 |

All 11 self-tests pass on both `x86_64` and `aarch64` with zero compiler warnings (`-Wall -Wextra -Werror`) and exit code `0`.
