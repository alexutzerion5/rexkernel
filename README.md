# rexkernel

A zero-bloat, bare-metal multi-architecture kernel built from scratch in **C23 + hand-tuned assembly**, targeting **x86_64** and **aarch64 (ARM64)** with an extensible Hardware Abstraction Layer (HAL) ready for additional architectures (including a documented `riscv64` stub).

## Architecture & Performance Design

- **Strict HAL Separation (`include/rex/hal.h`)**: Zero architecture `#ifdef`s in `kernel/`. Architecture backends (`arch/x86_64/`, `arch/aarch64/`, and `arch/riscv64/` stub) implement boot, interrupts/exceptions, 4-level MMU/paging, callee-saved context switching, hardware cycle counters, fast syscall entry, serial UART, and clean VM exit.
- **O(1) Physical Memory Manager (`kernel/pmm.c`)**: 2-level hierarchical 64-bit bitmap (`__builtin_ctzll`) managing 4 KiB frames with strictly O(1) allocation/deallocation, alignment validation, bounds checks, and double-free detection.
- **Cache-Line-Aligned Slab/Magazine Allocator (`kernel/slab.c`)**: 8 power-of-2 size classes (`16B..2048B`), 64-byte aligned per-class caches and page headers for O(1) `slab_alloc`/`slab_free` without false sharing or external lookup tables.
- **4-Level Virtual Memory Abstraction (`kernel/vmm.c`, `arch/*/mmu_*.c`)**:
  - `x86_64`: 4-level paging (PML4 -> PDPT -> PD -> PT) + `invlpg`.
  - `aarch64`: 4-level 4 KiB granule translation tables (L0 -> L1 -> L2 -> L3) + `tlbi vaae1is`.
- **Lock-Free Concurrency & Zero-Copy IPC (`kernel/ringbuf.c`, `include/rex/sync.h`)**:
  - 64-byte cache-line-padded lock-free **SPSC** and **MPSC** (Vyukov) ring buffers with explicit `Acquire`/`Release` atomic ordering.
  - Fair 64-byte aligned **ticket spinlock** with `pause` (`x86_64`) / `yield` (`aarch64`) CPU hints.
- **O(1) Priority-Bitmap Scheduler (`kernel/sched.c`)**: 64 priority levels selected in a single `ctz64` instruction, intrusive O(1) FIFO runqueues, and minimal assembly `hal_context_switch` saving only callee-saved registers (64 bytes = 1 cache line on `x86_64`; `stp`/`ldp` pairs on `aarch64`).
- **Fast Hardware Syscall & Trap Paths**:
  - `x86_64`: `IA32_STAR`/`IA32_LSTAR`/`IA32_FMASK` hardware `SYSCALL` entry + 32-vector IDT with full register dumps on fault.
  - `aarch64`: 2 KiB-aligned EL1 vector table (`VBAR_EL1`) with fast `ESR_EL1.EC == 0x15` (`SVC #0`) dispatch path + full fault register dump.

## Directory Layout

```text
rexkernel/
├── Makefile
├── README.md
├── include/rex/          # Arch-independent headers & HAL contract
├── kernel/               # Core kernel (PMM, Slab, VMM, RingBuf, Sched, Syscall, Self-Tests)
└── arch/
    ├── x86_64/           # Multiboot1 -> 64-bit long mode, GDT/IDT, COM1, RDTSC, SYSCALL, 4-level MMU
    ├── aarch64/          # QEMU virt EL1, VBAR_EL1, PL011 UART, CNTVCT_EL0, SVC, 4KB-granule MMU
    └── riscv64/          # Porting guide & documented HAL stub
```

## Toolchain & Build Commands

Built with **Clang 19 + LLD 19** (`-std=c23 -ffreestanding -O2 -Wall -Wextra -Werror`) and tested in **QEMU 10**.

```bash
make build-x86_64   # Cross-compile x86_64 kernel (build/rexkernel-x86_64.elf)
make build-aarch64  # Cross-compile aarch64 kernel (build/rexkernel-aarch64.elf)
make test-x86_64    # Boot x86_64 in QEMU, run self-tests & RDTSC benchmarks
make test-aarch64   # Boot aarch64 in QEMU virt, run self-tests & CNTVCT_EL0 benchmarks
make test           # Build & verify both architectures end-to-end
make clean          # Remove build artifacts
```

## Observed QEMU Self-Test & Microbenchmark Results

All 7 kernel self-test suites (PMM, Slab, VMM, Concurrency, O(1) Scheduler, Timer Monotonicity, Hardware Syscall) pass on both architectures and exit with status `0`.

| Benchmark | x86_64 (`RDTSC` ticks/op, 1.0 GHz nominal) | aarch64 (`CNTVCT_EL0` ticks/op, 62.5 MHz) |
|---|---:|---:|
| PMM frame alloc+free (10k ops) | ~186.12 | ~5.83 |
| Slab 64B alloc+free (50k ops) | ~156.19 | ~6.04 |
| Lock-free SPSC push+pop (50k ops) | ~98.93 | ~6.42 |
| Lock-free MPSC push+pop (50k ops) | ~155.67 | ~5.32 |
| Context switch `sched_yield` (20k ops) | ~155.25 | ~4.15 |
| Hardware syscall round-trip `SYS_IPC_PING` (20k ops) | ~334.92 | ~68.39 |

*(Measured under QEMU TCG emulation; note `aarch64` `CNTVCT_EL0` runs at 62.5 MHz — 16 ns/tick — while `x86_64` `RDTSC` ticks at ~1 GHz nominal.)*
