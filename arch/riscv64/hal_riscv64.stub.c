/*
 * Documented HAL interface stub for riscv64 (not compiled into x86_64/aarch64 builds).
 * Demonstrates exact contract required by include/rex/hal.h.
 */
#include <rex/hal.h>

#if defined(__riscv) && (__riscv_xlen == 64)

#define UART0_BASE 0x10000000UL
#define SIFIVE_TEST_FINISHER 0x00100000UL

const char *hal_arch_name(void) { return "riscv64"; }
void hal_init(void) { /* install stvec, init NS16550A */ }

void hal_serial_putc(char c) {
    volatile uint8_t *thr = (volatile uint8_t *)(UART0_BASE + 0);
    volatile uint8_t *lsr = (volatile uint8_t *)(UART0_BASE + 5);
    while ((*lsr & 0x20U) == 0) {}
    *thr = (uint8_t)c;
}

void hal_serial_puts(const char *s) {
    while (*s) hal_serial_putc(*s++);
}

uint64_t hal_read_cycles(void) {
    uint64_t v;
    __asm__ volatile("rdtime %0" : "=r"(v));
    return v;
}

uint64_t hal_counter_freq_hz(void) { return 10000000ULL; /* QEMU virt 10 MHz */ }
void hal_cpu_relax(void) { __asm__ volatile("nop" ::: "memory"); }
void hal_irq_disable(void) { __asm__ volatile("csrc sstatus, %0" :: "r"(2UL)); }
void hal_irq_enable(void)  { __asm__ volatile("csrs sstatus, %0" :: "r"(2UL)); }

__attribute__((noreturn)) void hal_exit(int code) {
    volatile uint32_t *finisher = (volatile uint32_t *)SIFIVE_TEST_FINISHER;
    *finisher = (code == 0) ? 0x5555U : ((uint32_t)code << 16) | 0x3333U;
    for (;;) { __asm__ volatile("wfi"); }
}

#endif
