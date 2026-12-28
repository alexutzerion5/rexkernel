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
            /* Enable Memory Space + Bus Master */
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
        g_fb_info.width       = width;
        g_fb_info.height      = height;
        g_fb_info.pitch       = width * 4U;
        g_fb_info.bpp         = 32;
        g_fb_info.is_hardware = true;
    } else {
        g_fb_info.addr        = g_fb_fallback;
        g_fb_info.width       = width;
        g_fb_info.height      = height;
        g_fb_info.pitch       = width * 4U;
        g_fb_info.bpp         = 32;
        g_fb_info.is_hardware = false;
    }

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
    /* Flush any pending PS/2 bytes */
    for (int i = 0; i < 32 && (inb(PS2_STATUS) & 0x01); i++) {
        (void)inb(PS2_DATA);
    }
    /* Enable auxiliary mouse device */
    ps2_wait_write();
    outb(PS2_CMD, 0xA8);
    ps2_mouse_write(0xF6); /* set defaults */
    ps2_wait_read(); (void)inb(PS2_DATA);
    ps2_mouse_write(0xF4); /* enable data reporting */
    ps2_wait_read(); (void)inb(PS2_DATA);
    g_mouse_cycle = 0;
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
        /* Auxiliary PS/2 mouse byte */
        if (g_mouse_cycle == 0 && (data & 0x08) == 0) {
            return false; /* resync */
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

    /* Keyboard scancode */
    if (data == 0x2A || data == 0x36) { g_shift_down = true;  return false; }
    if (data == 0xAA || data == 0xB6) { g_shift_down = false; return false; }

    bool released = (data & 0x80) != 0;
    uint8_t sc    = data & 0x7F;
    out->type     = HAL_INPUT_KEY;
    out->scancode = sc;
    out->pressed  = !released;
    out->ascii    = released ? 0 : scancode_to_ascii(sc, g_shift_down);
    return true;
}
