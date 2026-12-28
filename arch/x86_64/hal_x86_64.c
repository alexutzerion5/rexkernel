#include <rex/hal.h>
#include <rex/serial.h>
#include <rex/types.h>

#define COM1_PORT      0x3F8
#define DEBUG_EXIT_IO  0xF4
#define CMOS_ADDR_PORT 0x70
#define CMOS_DATA_PORT 0x71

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

static uint64_t g_boot_cycles = 0;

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

extern uint64_t isr_stub_table[48];
extern uint64_t boot_pml4[512];
extern uint64_t boot_pdpt[512];
extern uint64_t boot_pd[2048];

static volatile uint64_t g_timer_ticks = 0;

/* ---------------- 64-bit GDT + TSS (for Ring 3 IRETQ/SYSCALL & IRQ0 from Ring 3) ---------------- */
typedef struct __attribute__((packed)) tss64 {
    uint32_t reserved0;
    uint64_t rsp0;
    uint64_t rsp1;
    uint64_t rsp2;
    uint64_t reserved1;
    uint64_t ist[7];
    uint64_t reserved2;
    uint16_t reserved3;
    uint16_t iomap_base;
} tss64_t;

typedef struct __attribute__((packed)) gdt_ptr64 {
    uint16_t limit;
    uint64_t base;
} gdt_ptr64_t;

static uint64_t g_gdt[7] __attribute__((aligned(16)));
static tss64_t  g_tss __attribute__((aligned(16)));
static uint8_t  g_tss_rsp0_stack[16384] __attribute__((aligned(16)));

static void gdt_tss_init(void) {
    kmemset(&g_tss, 0, sizeof(g_tss));
    g_tss.rsp0       = (uint64_t)(uintptr_t)&g_tss_rsp0_stack[sizeof(g_tss_rsp0_stack)];
    g_tss.iomap_base = (uint16_t)sizeof(g_tss);

    g_gdt[0] = 0x0000000000000000ULL; /* 0x00: null */
    g_gdt[1] = 0x00AF9A000000FFFFULL; /* 0x08: kernel 64-bit code */
    g_gdt[2] = 0x00AF92000000FFFFULL; /* 0x10: kernel 64-bit data */
    g_gdt[3] = 0x00AFF2000000FFFFULL; /* 0x18: user 64-bit data (0x1B) */
    g_gdt[4] = 0x00AFFA000000FFFFULL; /* 0x20: user 64-bit code (0x23) */

    /* 0x28..0x30: 16-byte 64-bit Available TSS descriptor */
    uint64_t base  = (uint64_t)(uintptr_t)&g_tss;
    uint64_t limit = sizeof(g_tss) - 1ULL;
    g_gdt[5] = (limit & 0xFFFFULL) |
               ((base & 0xFFFFFFULL) << 16) |
               (0x89ULL << 40) |
               (((limit >> 16) & 0xFULL) << 48) |
               (((base >> 24) & 0xFFULL) << 56);
    g_gdt[6] = (base >> 32) & 0xFFFFFFFFULL;

    gdt_ptr64_t ptr = {
        .limit = (uint16_t)(sizeof(g_gdt) - 1),
        .base  = (uint64_t)(uintptr_t)&g_gdt[0],
    };
    __asm__ volatile("lgdt %0" :: "m"(ptr) : "memory");
    __asm__ volatile(
        "mov $0x10, %%ax\n"
        "mov %%ax, %%ds\n"
        "mov %%ax, %%es\n"
        "mov %%ax, %%ss\n"
        "mov %%ax, %%fs\n"
        "mov %%ax, %%gs\n"
        "pushq $0x08\n"
        "lea 1f(%%rip), %%rax\n"
        "pushq %%rax\n"
        "lretq\n"
        "1:\n"
        ::: "rax", "memory"
    );
    uint16_t tss_sel = 0x28U;
    __asm__ volatile("ltr %0" :: "r"(tss_sel) : "memory");
}

void x86_64_allow_user_region(uintptr_t addr) {
    /* Grant U/S bit (0x04) on PML4[0], PDPT[addr>>30], and the 2 MiB PD entry for addr */
    boot_pml4[0] |= 0x04ULL;
    size_t pdpt_idx = (size_t)((addr >> 30) & 0x3ULL);
    size_t pd_idx   = (size_t)((addr >> 21) & 0x7FFULL);
    boot_pdpt[pdpt_idx] |= 0x04ULL;
    boot_pd[pd_idx]     |= 0x04ULL;
    /* Reload CR3 to guarantee full TLB flush of the 2 MiB mapping */
    uint64_t cr3;
    __asm__ volatile("mov %%cr3, %0" : "=r"(cr3));
    __asm__ volatile("mov %0, %%cr3" :: "r"(cr3) : "memory");
}

/* ---------------- 8259 PIC Remap + 100 Hz PIT Timer (IRQ0 -> vector 32) ---------------- */
static void pic_init(void) {
    outb(0x20, 0x11);
    outb(0xA0, 0x11);
    outb(0x21, 32);   /* Master PIC -> vectors 32..39 */
    outb(0xA1, 40);   /* Slave PIC  -> vectors 40..47 */
    outb(0x21, 0x04);
    outb(0xA1, 0x02);
    outb(0x21, 0x01);
    outb(0xA1, 0x01);
    /* Unmask IRQ0 (PIT timer) only; mask all others */
    outb(0x21, 0xFE);
    outb(0xA1, 0xFF);
}

static void pit_init(uint32_t hz) {
    uint32_t div = 1193182U / hz;
    outb(0x43, 0x36); /* Channel 0, lo/hi byte, mode 3 square wave */
    outb(0x40, (uint8_t)(div & 0xFFU));
    outb(0x40, (uint8_t)((div >> 8) & 0xFFU));
}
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
    /* Hardware IRQs (vectors 32..47) */
    if (f->vector >= 32ULL && f->vector < 48ULL) {
        if (f->vector == 32ULL) {
            g_timer_ticks++;
        }
        if (f->vector >= 40ULL) {
            outb(0xA0, 0x20);
        }
        outb(0x20, 0x20);
        return;
    }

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
    outb(COM1_PORT + 1, 0x00);
    outb(COM1_PORT + 3, 0x80);
    outb(COM1_PORT + 0, 0x01);
    outb(COM1_PORT + 1, 0x00);
    outb(COM1_PORT + 3, 0x03);
    outb(COM1_PORT + 2, 0xC7);
    outb(COM1_PORT + 4, 0x0B);
}

static void idt_init(void) {
    kmemset(g_idt, 0, sizeof(g_idt));
    for (int i = 0; i < 48; i++) {
        idt_set_gate(i, isr_stub_table[i], 0x8E);
    }
    idt_ptr_t ptr = {
        .limit = (uint16_t)(sizeof(g_idt) - 1),
        .base  = (uint64_t)(uintptr_t)&g_idt[0],
    };
    __asm__ volatile("lidt %0" :: "m"(ptr));
}

static void syscall_msr_init(void) {
    uint64_t efer = rdmsr(MSR_EFER);
    wrmsr(MSR_EFER, efer | 1ULL);
    uint64_t star = (0x0008ULL << 32) | (0x0010ULL << 48);
    wrmsr(MSR_STAR, star);
    wrmsr(MSR_LSTAR, (uint64_t)(uintptr_t)x86_64_syscall_entry);
    wrmsr(MSR_FMASK, 0x200ULL);
}

const char *hal_arch_name(void) {
    return "x86_64";
}

void hal_init(void) {
    serial_init();
    gdt_tss_init();
    idt_init();
    pic_init();
    pit_init(100U);
    syscall_msr_init();
    g_boot_cycles = hal_read_cycles();
    hal_irq_enable();
}

uint64_t hal_timer_ticks(void) {
    return g_timer_ticks;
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
    return 1000000000ULL;
}

uint64_t hal_uptime_ms(void) {
    uint64_t freq = hal_counter_freq_hz();
    if (freq == 0) return 0;
    uint64_t now = hal_read_cycles();
    uint64_t delta = (now >= g_boot_cycles) ? (now - g_boot_cycles) : 0;
    return (delta / freq) * 1000ULL + ((delta % freq) * 1000ULL) / freq;
}

/* ---------------- CMOS RTC (0x70 / 0x71) ---------------- */
static uint8_t cmos_read(uint8_t reg) {
    outb(CMOS_ADDR_PORT, reg);
    return inb(CMOS_DATA_PORT);
}

static uint8_t bcd_to_bin(uint8_t v) {
    return (uint8_t)((v & 0x0FU) + ((v >> 4) * 10U));
}

bool hal_rtc_read(hal_rtc_time_t *out) {
    if (!out) return false;
    for (int i = 0; i < 10000; i++) {
        if ((cmos_read(0x0A) & 0x80U) == 0) break;
    }
    uint8_t sec   = cmos_read(0x00);
    uint8_t min   = cmos_read(0x02);
    uint8_t hour  = cmos_read(0x04);
    uint8_t day   = cmos_read(0x07);
    uint8_t month = cmos_read(0x08);
    uint8_t year  = cmos_read(0x09);
    uint8_t reg_b = cmos_read(0x0B);

    bool is_pm = (hour & 0x80U) != 0;
    if ((reg_b & 0x04U) == 0) {
        sec   = bcd_to_bin(sec);
        min   = bcd_to_bin(min);
        hour  = bcd_to_bin(hour & 0x7FU);
        day   = bcd_to_bin(day);
        month = bcd_to_bin(month);
        year  = bcd_to_bin(year);
    } else {
        hour &= 0x7FU;
    }
    if ((reg_b & 0x02U) == 0 && is_pm) {
        hour = (uint8_t)((hour + 12U) % 24U);
    }

    out->year   = (uint16_t)(2000U + year);
    out->month  = (month >= 1 && month <= 12) ? month : 1;
    out->day    = (day >= 1 && day <= 31) ? day : 1;
    out->hour   = (hour < 24) ? hour : 0;
    out->minute = (min < 60) ? min : 0;
    out->second = (sec < 60) ? sec : 0;
    return true;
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
    outb(DEBUG_EXIT_IO, (uint8_t)(code == 0 ? 0 : 1));
    for (;;) {
        __asm__ volatile("cli; hlt");
    }
}

/* ---------------- PCI + Bochs VBE Framebuffer & PS/2 Input ---------------- */

static inline void outw(uint16_t port, uint16_t val) {
    __asm__ volatile("outw %0, %1" :: "a"(val), "Nd"(port));
}

static inline uint16_t inw(uint16_t port) {
    uint16_t ret;
    __asm__ volatile("inw %1, %0" : "=a"(ret) : "Nd"(port));
    return ret;
}

static inline void outl(uint16_t port, uint32_t val) {
    __asm__ volatile("outl %0, %1" :: "a"(val), "Nd"(port));
}

static inline uint32_t inl(uint16_t port) {
    uint32_t ret;
    __asm__ volatile("inl %1, %0" : "=a"(ret) : "Nd"(port));
    return ret;
}

#define PCI_CFG_ADDR 0x0CF8
#define PCI_CFG_DATA 0x0CFC

static uint32_t pci_read32(uint8_t bus, uint8_t slot, uint8_t func, uint8_t off) {
    uint32_t addr = (1U << 31) | ((uint32_t)bus << 16) | ((uint32_t)slot << 11) |
                    ((uint32_t)func << 8) | (off & 0xFCU);
    outl(PCI_CFG_ADDR, addr);
    return inl(PCI_CFG_DATA);
}

static void pci_write32(uint8_t bus, uint8_t slot, uint8_t func, uint8_t off, uint32_t val) {
    uint32_t addr = (1U << 31) | ((uint32_t)bus << 16) | ((uint32_t)slot << 11) |
                    ((uint32_t)func << 8) | (off & 0xFCU);
    outl(PCI_CFG_ADDR, addr);
    outl(PCI_CFG_DATA, val);
}

#define VBE_DISPI_IOPORT_INDEX 0x01CE
#define VBE_DISPI_IOPORT_DATA  0x01CF
#define VBE_DISPI_INDEX_ID          0x0
#define VBE_DISPI_INDEX_XRES        0x1
#define VBE_DISPI_INDEX_YRES        0x2
#define VBE_DISPI_INDEX_BPP         0x3
#define VBE_DISPI_INDEX_ENABLE      0x4
#define VBE_DISPI_INDEX_BANK        0x5
#define VBE_DISPI_INDEX_VIRT_WIDTH  0x6
#define VBE_DISPI_INDEX_VIRT_HEIGHT 0x7
#define VBE_DISPI_INDEX_X_OFFSET    0x8
#define VBE_DISPI_INDEX_Y_OFFSET    0x9
#define VBE_DISPI_ENABLED           0x01
#define VBE_DISPI_LFB_ENABLED       0x40

static inline void vbe_write(uint16_t idx, uint16_t val) {
    outw(VBE_DISPI_IOPORT_INDEX, idx);
    outw(VBE_DISPI_IOPORT_DATA, val);
}

static inline uint16_t vbe_read(uint16_t idx) {
    outw(VBE_DISPI_IOPORT_INDEX, idx);
    return inw(VBE_DISPI_IOPORT_DATA);
}

static uint32_t      g_fb_fallback[HAL_FB_MAX_W * HAL_FB_MAX_H] __attribute__((aligned(64)));
static hal_fb_info_t g_fb_info;

static uintptr_t find_bochs_vga_lfb(void) {
    for (uint8_t slot = 0; slot < 32; slot++) {
        uint32_t id = pci_read32(0, slot, 0, 0x00);
        uint16_t vendor = (uint16_t)(id & 0xFFFFU);
        uint16_t device = (uint16_t)(id >> 16);
        if ((vendor == 0x1234 && device == 0x1111) || (vendor == 0x80EE && device == 0xBEEF)) {
            uint32_t cmd = pci_read32(0, slot, 0, 0x04);
            pci_write32(0, slot, 0, 0x04, cmd | 0x06U);
            uint32_t bar0 = pci_read32(0, slot, 0, 0x10);
            uintptr_t lfb = (uintptr_t)(bar0 & ~0x0FU);
            if (lfb != 0 && lfb < 0x100000000ULL) {
                return lfb;
            }
        }
    }
    return 0;
}

bool hal_fb_init(uint32_t width, uint32_t height, hal_fb_info_t *out) {
    if (width == 0 || width > HAL_FB_MAX_W) width = HAL_FB_MAX_W;
    if (height == 0 || height > HAL_FB_MAX_H) height = HAL_FB_MAX_H;

    uintptr_t lfb = find_bochs_vga_lfb();
    uint16_t vbe_id = vbe_read(VBE_DISPI_INDEX_ID);

    if (lfb != 0 && (vbe_id & 0xFFF0U) == 0xB0C0U) {
        vbe_write(VBE_DISPI_INDEX_ENABLE, 0);
        vbe_write(VBE_DISPI_INDEX_XRES, (uint16_t)width);
        vbe_write(VBE_DISPI_INDEX_YRES, (uint16_t)height);
        vbe_write(VBE_DISPI_INDEX_BPP, 32);
        vbe_write(VBE_DISPI_INDEX_VIRT_WIDTH, (uint16_t)width);
        vbe_write(VBE_DISPI_INDEX_VIRT_HEIGHT, (uint16_t)height);
        vbe_write(VBE_DISPI_INDEX_X_OFFSET, 0);
        vbe_write(VBE_DISPI_INDEX_Y_OFFSET, 0);
        vbe_write(VBE_DISPI_INDEX_ENABLE, VBE_DISPI_ENABLED | VBE_DISPI_LFB_ENABLED);

        g_fb_info.addr        = (uint32_t *)lfb;
        g_fb_info.is_hardware = true;
    } else {
        g_fb_info.addr        = g_fb_fallback;
        g_fb_info.is_hardware = false;
    }

    g_fb_info.width         = width;
    g_fb_info.height        = height;
    g_fb_info.pitch         = width * 4U;
    g_fb_info.pitch_bytes   = (uint64_t)width * 4ULL;
    g_fb_info.fb_size_bytes = g_fb_info.pitch_bytes * (uint64_t)height;
    g_fb_info.scale_x100    = hal_fb_recommended_scale(width, height);
    g_fb_info.bpp           = 32;

    if (out) *out = g_fb_info;
    return true;
}

void hal_fb_present(const uint32_t *backbuffer, uint32_t width, uint32_t height) {
    if (!g_fb_info.addr || !backbuffer) return;
    uint32_t w = (width < g_fb_info.width) ? width : g_fb_info.width;
    uint32_t h = (height < g_fb_info.height) ? height : g_fb_info.height;
    size_t qwords = ((size_t)w * (size_t)h) / 2UL;
    const uint64_t *src = (const uint64_t *)backbuffer;
    uint64_t       *dst = (uint64_t *)g_fb_info.addr;
    for (size_t i = 0; i < qwords; i++) {
        dst[i] = src[i];
    }
}

/* PS/2 Keyboard & Mouse Polling Driver */
#define PS2_DATA   0x60
#define PS2_STATUS 0x64
#define PS2_CMD    0x64

static bool    g_shift_down = false;
static bool    g_ctrl_down  = false;
static bool    g_alt_down   = false;
static bool    g_ext_prefix = false;
static uint8_t g_mouse_cycle = 0;
static uint8_t g_mouse_pkt[3];

static void ps2_wait_write(void) {
    for (int i = 0; i < 10000; i++) {
        if ((inb(PS2_STATUS) & 0x02) == 0) return;
    }
}

static void ps2_wait_read(void) {
    for (int i = 0; i < 10000; i++) {
        if ((inb(PS2_STATUS) & 0x01) != 0) return;
    }
}

static void ps2_mouse_write(uint8_t val) {
    ps2_wait_write();
    outb(PS2_CMD, 0xD4);
    ps2_wait_write();
    outb(PS2_DATA, val);
}

void hal_input_init(void) {
    for (int i = 0; i < 32 && (inb(PS2_STATUS) & 0x01); i++) {
        (void)inb(PS2_DATA);
    }
    ps2_wait_write();
    outb(PS2_CMD, 0xA8);
    ps2_mouse_write(0xF6);
    ps2_wait_read(); (void)inb(PS2_DATA);
    ps2_mouse_write(0xF4);
    ps2_wait_read(); (void)inb(PS2_DATA);
    g_mouse_cycle = 0;
    g_ext_prefix  = false;
}

static char scancode_to_ascii(uint8_t sc, bool shift) {
    static const char map_lo[128] = {
        0, 27, '1','2','3','4','5','6','7','8','9','0','-','=', '\b',
        '\t','q','w','e','r','t','y','u','i','o','p','[',']','\n', 0,
        'a','s','d','f','g','h','j','k','l',';','\'','`', 0, '\\',
        'z','x','c','v','b','n','m',',','.','/', 0, '*', 0, ' ',
    };
    static const char map_hi[128] = {
        0, 27, '!','@','#','$','%','^','&','*','(',')','_','+', '\b',
        '\t','Q','W','E','R','T','Y','U','I','O','P','{','}','\n', 0,
        'A','S','D','F','G','H','J','K','L',':','"','~', 0, '|',
        'Z','X','C','V','B','N','M','<','>','?', 0, '*', 0, ' ',
    };
    if (sc >= 128) return 0;
    return shift ? map_hi[sc] : map_lo[sc];
}

bool hal_input_poll(hal_input_event_t *out) {
    if (!out) return false;
    uint8_t st = inb(PS2_STATUS);
    if ((st & 0x01) == 0) {
        return false;
    }
    uint8_t data = inb(PS2_DATA);
    kmemset(out, 0, sizeof(*out));

    if (st & 0x20) {
        if (g_mouse_cycle == 0 && (data & 0x08) == 0) {
            return false;
        }
        g_mouse_pkt[g_mouse_cycle++] = data;
        if (g_mouse_cycle == 3) {
            g_mouse_cycle = 0;
            out->type    = HAL_INPUT_MOUSE;
            out->buttons = g_mouse_pkt[0] & 0x07;
            out->dx      = (int16_t)(int8_t)g_mouse_pkt[1];
            out->dy      = (int16_t)(-(int8_t)g_mouse_pkt[2]);
            return true;
        }
        return false;
    }

    if (data == 0xE0) {
        g_ext_prefix = true;
        return false;
    }

    bool ext = g_ext_prefix;
    g_ext_prefix = false;

    if (!ext && (data == 0x2A || data == 0x36)) { g_shift_down = true;  return false; }
    if (!ext && (data == 0xAA || data == 0xB6)) { g_shift_down = false; return false; }
    if (data == 0x1D) { g_ctrl_down = true;  return false; }
    if (data == 0x9D) { g_ctrl_down = false; return false; }
    if (data == 0x38) { g_alt_down  = true;  }
    if (data == 0xB8) { g_alt_down  = false; }

    bool released = (data & 0x80) != 0;
    uint8_t sc    = data & 0x7F;
    out->type     = HAL_INPUT_KEY;
    out->scancode = sc;
    out->pressed  = !released;
    out->extended = ext;
    out->ctrl     = g_ctrl_down;
    out->alt      = g_alt_down;
    out->ascii    = (released || ext) ? 0 : scancode_to_ascii(sc, g_shift_down);
    return true;
}
