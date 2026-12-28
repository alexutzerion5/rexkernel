#pragma once

#include <rex/types.h>

/* Architecture-independent page flags */
#define HAL_PTE_PRESENT  (1ULL << 0)
#define HAL_PTE_WRITE    (1ULL << 1)
#define HAL_PTE_USER     (1ULL << 2)
#define HAL_PTE_EXEC     (1ULL << 3)
#define HAL_PTE_DEVICE   (1ULL << 4)

/* Opaque per-architecture callee-saved CPU context, cache-line aligned */
#if defined(__x86_64__)
typedef struct REX_CACHE_ALIGNED hal_context {
    uint64_t rbx;
    uint64_t rbp;
    uint64_t r12;
    uint64_t r13;
    uint64_t r14;
    uint64_t r15;
    uint64_t rsp;
    uint64_t rip;
} hal_context_t;
#elif defined(__aarch64__)
typedef struct REX_CACHE_ALIGNED hal_context {
    uint64_t x19;
    uint64_t x20;
    uint64_t x21;
    uint64_t x22;
    uint64_t x23;
    uint64_t x24;
    uint64_t x25;
    uint64_t x26;
    uint64_t x27;
    uint64_t x28;
    uint64_t fp;   /* x29 */
    uint64_t lr;   /* x30 */
    uint64_t sp;
    uint64_t _pad[3];
} hal_context_t;
#else
typedef struct REX_CACHE_ALIGNED hal_context {
    uint64_t regs[16];
} hal_context_t;
#endif

/* Architecture identification */
const char *hal_arch_name(void);

/* Early platform init (serial, CPU tables, interrupts, syscall MSRs/vectors) */
void hal_init(void);

/* Serial UART I/O */
void hal_serial_putc(char c);
void hal_serial_puts(const char *s);

/* Hardware cycle/tick counter */
uint64_t hal_read_cycles(void);
uint64_t hal_counter_freq_hz(void);

/* CPU hints & interrupt control */
void hal_cpu_relax(void);
void hal_irq_disable(void);
void hal_irq_enable(void);
bool hal_irq_save(void);
void hal_irq_restore(bool state);

/* Minimal assembly context switching */
void hal_context_init(hal_context_t *ctx, uintptr_t stack_top, void (*trampoline)(void));
void hal_context_switch(hal_context_t *old_ctx, const hal_context_t *new_ctx);

/* Fast hardware syscall invocation (used by kernel self-test / ABI bench) */
uint64_t hal_syscall_invoke(uint64_t num, uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3);

/* MMU / Page-table HAL */
uintptr_t hal_mmu_create_space(void);
bool      hal_mmu_map(uintptr_t root_phys, uintptr_t virt, uintptr_t phys, uint64_t flags);
bool      hal_mmu_unmap(uintptr_t root_phys, uintptr_t virt);
bool      hal_mmu_translate(uintptr_t root_phys, uintptr_t virt, uintptr_t *out_phys, uint64_t *out_flags);
void      hal_mmu_flush_tlb(uintptr_t virt);

/* Clean VM shutdown / exit with status code (0 = pass, non-zero = fail) */
__attribute__((noreturn)) void hal_exit(int code);
