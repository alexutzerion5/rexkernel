# RISC-V 64 (riscv64) HAL Porting Guide

`rexkernel` isolates all architecture-specific logic behind `include/rex/hal.h`.
Zero files under `kernel/` contain architecture `#ifdef`s.

To add full `riscv64` support (QEMU `virt` machine, OpenSBI / S-mode):
1. `arch/riscv64/linker.ld`: Place kernel at `0x80200000` (standard OpenSBI S-mode payload address) with `_bss_start`, `_bss_end`, `_pmm_pool_start`, `_pmm_pool_end`.
2. `arch/riscv64/boot.S`: Set `sp`, clear `.bss`, install `stvec` pointing to trap vector, call `kmain`.
3. `arch/riscv64/entry.S`:
   - `hal_context_switch`: Save/restore `s0..s11, ra, sp`.
   - `stvec` trap handler: Check `scause == 8 || 9` (`ecall`), dispatch `rex_syscall_dispatch(a7, a0, a1, a2, a3)`, advance `sepc += 4`, `sret`.
4. `arch/riscv64/hal_riscv64.c`: Implement `hal_serial_putc` (NS16550A @ `0x10000000`), `hal_read_cycles` (`rdtime`/`rdcycle`), `hal_cpu_relax` (`pause`/`nop`), and `hal_exit` (SiFive Test Finisher @ `0x100000` or SBI SRST).
5. `arch/riscv64/mmu_riscv64.c`: Implement Sv48 4-level 4KB page tables + `sfence.vma`.
6. Add `build-riscv64` and `test-riscv64` targets to `Makefile` using `clang --target=riscv64-unknown-none-elf`.
