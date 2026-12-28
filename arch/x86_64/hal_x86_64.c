#include <rex/hal.h>
#include <rex/serial.h>
#include <rex/types.h>

#define COM1_PORT      0x3F8
#define DEBUG_EXIT_IO  0xF4

#define MSR_EFER       0xC0000080U
#define MSR_STAR       0xC0000081U
#define MSR_LSTAR      0xC0000082U
#define MSR_FMASK      0xC0000084U

static inline void outb(uint16_t port, uint8_t val) {
    __asm__ volatile("outb %0, %1" :: "a"(val), "Nd"(port));
}

static inline uint8_t inb(uint16_t port) {
    uint8_t ret;
    __asm__ volatile("inb %1, %0" : "=a"(ret) : "Nd"(port));
    return ret;
}

static inline void wrmsr(uint32_t msr, uint64_t val) {
    uint32_t lo = (uint32_t)val;
    uint32_t hi = (uint32_t)(val >> 32);
    __asm__ volatile("wrmsr" :: "c"(msr), "a"(lo), "d"(hi));
}

static inline uint64_t rdmsr(uint32_t msr) {
    uint32_t lo, hi;
    __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(msr));
    return ((uint64_t)hi << 32) | lo;
}

/* ---------------- IDT ---------------- */
typedef struct __attribute__((packed)) idt_entry {
    uint16_t offset_lo;
    uint16_t selector;
    uint8_t  ist;
    uint8_t  type_attr;
    uint16_t offset_mid;
    uint32_t offset_hi;
    uint32_t zero;
} idt_entry_t;

typedef struct __attribute__((packed)) idt_ptr {
    uint16_t limit;
    uint64_t base;
} idt_ptr_t;

typedef struct x86_exc_frame {
    uint64_t rax, rbx, rcx, rdx, rsi, rdi, rbp;
    uint64_t r8, r9, r10, r11, r12, r13, r14, r15;
    uint64_t vector, err_code;
    uint64_t rip, cs, rflags, rsp, ss;
} x86_exc_frame_t;

extern uint64_t isr_stub_table[32];
extern void x86_64_syscall_entry(void);

static idt_entry_t g_idt[256] __attribute__((aligned(16)));

static void idt_set_gate(int vec, uint64_t handler, uint8_t flags) {
    g_idt[vec].offset_lo  = (uint16_t)(handler & 0xFFFF);
    g_idt[vec].selector   = 0x08;
    g_idt[vec].ist        = 0;
    g_idt[vec].type_attr  = flags;
    g_idt[vec].offset_mid = (uint16_t)((handler >> 16) & 0xFFFF);
    g_idt[vec].offset_hi  = (uint32_t)((handler >> 32) & 0xFFFFFFFF);
    g_idt[vec].zero       = 0;
}

void x86_64_exception_handler(x86_exc_frame_t *f) {
    uint64_t cr2 = 0;
    __asm__ volatile("mov %%cr2, %0" : "=r"(cr2));
    kprintf("\n[EXC x86_64] vector=%lu err=0x%lx rip=0x%lx cs=0x%lx rflags=0x%lx cr2=0x%lx\n",
            (unsigned long)f->vector, (unsigned long)f->err_code,
            (unsigned long)f->rip, (unsigned long)f->cs,
            (unsigned long)f->rflags, (unsigned long)cr2);
    kprintf("  rax=0x%lx rbx=0x%lx rcx=0x%lx rdx=0x%lx\n",
            (unsigned long)f->rax, (unsigned long)f->rbx,
            (unsigned long)f->rcx, (unsigned long)f->rdx);
    kprintf("  rsi=0x%lx rdi=0x%lx rbp=0x%lx rsp=0x%lx\n",
            (unsigned long)f->rsi, (unsigned long)f->rdi,
            (unsigned long)f->rbp, (unsigned long)f->rsp);
    hal_exit(1);
}

static void serial_init(void) {
    outb(COM1_PORT + 1, 0x00); /* disable interrupts */
    outb(COM1_PORT + 3, 0x80); /* enable DLAB */
    outb(COM1_PORT + 0, 0x01); /* 115200 baud */
    outb(COM1_PORT + 1, 0x00);
    outb(COM1_PORT + 3, 0x03); /* 8N1 */
    outb(COM1_PORT + 2, 0xC7); /* enable FIFO */
    outb(COM1_PORT + 4, 0x0B); /* IRQs enabled, RTS/DSR set */
}

static void idt_init(void) {
    kmemset(g_idt, 0, sizeof(g_idt));
    for (int i = 0; i < 32; i++) {
        idt_set_gate(i, isr_stub_table[i], 0x8E); /* 64-bit interrupt gate */
    }
    idt_ptr_t ptr = {
        .limit = (uint16_t)(sizeof(g_idt) - 1),
        .base  = (uint64_t)(uintptr_t)&g_idt[0],
    };
    __asm__ volatile("lidt %0" :: "m"(ptr));
}

static void syscall_msr_init(void) {
    uint64_t efer = rdmsr(MSR_EFER);
    wrmsr(MSR_EFER, efer | 1ULL); /* IA32_EFER.SCE = 1 */
    /* STAR[47:32] = kernel CS (0x08), STAR[63:48] = user CS base (0x10) */
    uint64_t star = (0x0008ULL << 32) | (0x0010ULL << 48);
    wrmsr(MSR_STAR, star);
    wrmsr(MSR_LSTAR, (uint64_t)(uintptr_t)x86_64_syscall_entry);
    wrmsr(MSR_FMASK, 0x200ULL); /* mask IF on syscall entry */
}

const char *hal_arch_name(void) {
    return "x86_64";
}

void hal_init(void) {
    serial_init();
    idt_init();
    syscall_msr_init();
}

void hal_serial_putc(char c) {
    if (c == '\n') {
        while ((inb(COM1_PORT + 5) & 0x20) == 0) {}
        outb(COM1_PORT, '\r');
    }
    while ((inb(COM1_PORT + 5) & 0x20) == 0) {}
    outb(COM1_PORT, (uint8_t)c);
}

void hal_serial_puts(const char *s) {
    while (*s) {
        hal_serial_putc(*s++);
    }
}

uint64_t hal_read_cycles(void) {
    uint32_t lo, hi;
    __asm__ volatile("lfence\nrdtsc" : "=a"(lo), "=d"(hi) :: "memory");
    return ((uint64_t)hi << 32) | lo;
}

uint64_t hal_counter_freq_hz(void) {
    /* Nominal TSC frequency reporting (QEMU TCG/KVM RDTSC ticks) */
    return 1000000000ULL;
}

void hal_cpu_relax(void) {
    __asm__ volatile("pause" ::: "memory");
}

void hal_irq_disable(void) {
    __asm__ volatile("cli" ::: "memory");
}

void hal_irq_enable(void) {
    __asm__ volatile("sti" ::: "memory");
}

bool hal_irq_save(void) {
    uint64_t rflags;
    __asm__ volatile("pushfq; pop %0; cli" : "=r"(rflags) :: "memory");
    return (rflags & 0x200ULL) != 0;
}

void hal_irq_restore(bool state) {
    if (state) {
        hal_irq_enable();
    }
}

void hal_context_init(hal_context_t *ctx, uintptr_t stack_top, void (*trampoline)(void)) {
    kmemset(ctx, 0, sizeof(*ctx));
    /* System V AMD64 ABI expects RSP % 16 == 8 on function entry (as if CALL pushed RIP) */
    ctx->rsp = (uint64_t)((stack_top & ~15UL) - 8UL);
    ctx->rip = (uint64_t)(uintptr_t)trampoline;
}

uint64_t hal_syscall_invoke(uint64_t num, uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3) {
    uint64_t ret;
    register uint64_t r10 __asm__("r10") = a3;
    __asm__ volatile(
        "syscall"
        : "=a"(ret)
        : "a"(num), "D"(a0), "S"(a1), "d"(a2), "r"(r10)
        : "rcx", "r11", "memory"
    );
    return ret;
}

__attribute__((noreturn)) void hal_exit(int code) {
    /* QEMU isa-debug-exit exits with ((val << 1) | 1): code 0 -> exit 1 (PASS) */
    outb(DEBUG_EXIT_IO, (uint8_t)(code == 0 ? 0 : 1));
    for (;;) {
        __asm__ volatile("cli; hlt");
    }
}
