#include <rex/hal.h>
#include <rex/serial.h>
#include <rex/types.h>

/* QEMU virt PL011 UART base */
#define PL011_BASE  0x09000000UL
#define PL011_DR    (*(volatile uint32_t *)(PL011_BASE + 0x00))
#define PL011_FR    (*(volatile uint32_t *)(PL011_BASE + 0x18))
#define PL011_FR_TXFF (1U << 5)

/* QEMU virt PL031 RTC base */
#define PL031_BASE  0x09010000UL
#define PL031_DR    (*(volatile uint32_t *)(PL031_BASE + 0x00))

typedef struct aarch64_exc_frame {
    uint64_t x[30];
    uint64_t lr;
    uint64_t elr;
    uint64_t esr;
    uint64_t far;
} aarch64_exc_frame_t;

static uint64_t g_boot_cycles = 0;

void aarch64_exception_handler(aarch64_exc_frame_t *f) {
    kprintf("\n[EXC aarch64] esr=0x%lx (EC=0x%lx) elr=0x%lx far=0x%lx lr=0x%lx\n",
            (unsigned long)f->esr, (unsigned long)((f->esr >> 26) & 0x3F),
            (unsigned long)f->elr, (unsigned long)f->far, (unsigned long)f->lr);
    kprintf("  x0=0x%lx x1=0x%lx x2=0x%lx x3=0x%lx\n",
            (unsigned long)f->x[0], (unsigned long)f->x[1],
            (unsigned long)f->x[2], (unsigned long)f->x[3]);
    hal_exit(1);
}

const char *hal_arch_name(void) {
    return "aarch64";
}

void hal_init(void) {
    g_boot_cycles = hal_read_cycles();
}

void hal_serial_putc(char c) {
    if (c == '\n') {
        while (PL011_FR & PL011_FR_TXFF) {}
        PL011_DR = '\r';
    }
    while (PL011_FR & PL011_FR_TXFF) {}
    PL011_DR = (uint32_t)(uint8_t)c;
}

void hal_serial_puts(const char *s) {
    while (*s) {
        hal_serial_putc(*s++);
    }
}

uint64_t hal_read_cycles(void) {
    uint64_t cnt;
    __asm__ volatile("isb\nmrs %0, cntvct_el0" : "=r"(cnt) :: "memory");
    return cnt;
}

uint64_t hal_counter_freq_hz(void) {
    uint64_t freq;
    __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(freq));
    return freq;
}

uint64_t hal_timer_ticks(void) {
    return hal_uptime_ms() / 10ULL;
}

uint64_t hal_uptime_ms(void) {
    uint64_t freq = hal_counter_freq_hz();
    if (freq == 0) return 0;
    uint64_t now = hal_read_cycles();
    uint64_t delta = (now >= g_boot_cycles) ? (now - g_boot_cycles) : 0;
    return (delta / freq) * 1000ULL + ((delta % freq) * 1000ULL) / freq;
}

static bool is_leap_year(uint32_t y) {
    return ((y % 4U == 0) && (y % 100U != 0)) || (y % 400U == 0);
}

bool hal_rtc_read(hal_rtc_time_t *out) {
    if (!out) return false;
    uint64_t sec = (uint64_t)PL031_DR;
    out->second = (uint8_t)(sec % 60ULL);
    sec /= 60ULL;
    out->minute = (uint8_t)(sec % 60ULL);
    sec /= 60ULL;
    out->hour   = (uint8_t)(sec % 24ULL);
    uint64_t days = sec / 24ULL;

    uint32_t year = 1970U;
    for (;;) {
        uint64_t dy = is_leap_year(year) ? 366ULL : 365ULL;
        if (days < dy) break;
        days -= dy;
        year++;
    }
    static const uint8_t mdays[12] = {31,28,31,30,31,30,31,31,30,31,30,31};
    uint32_t month = 0;
    for (; month < 12U; month++) {
        uint64_t dm = mdays[month];
        if (month == 1U && is_leap_year(year)) dm = 29ULL;
        if (days < dm) break;
        days -= dm;
    }
    out->year  = (uint16_t)year;
    out->month = (uint8_t)(month + 1U);
    out->day   = (uint8_t)(days + 1U);
    return true;
}

void hal_cpu_relax(void) {
    __asm__ volatile("yield" ::: "memory");
}

void hal_irq_disable(void) {
    __asm__ volatile("msr daifset, #2" ::: "memory");
}

void hal_irq_enable(void) {
    __asm__ volatile("msr daifclr, #2" ::: "memory");
}

bool hal_irq_save(void) {
    uint64_t daif;
    __asm__ volatile("mrs %0, daif\nmsr daifset, #2" : "=r"(daif) :: "memory");
    return (daif & (1ULL << 7)) == 0;
}

void hal_irq_restore(bool state) {
    if (state) {
        hal_irq_enable();
    }
}

void hal_context_init(hal_context_t *ctx, uintptr_t stack_top, void (*trampoline)(void)) {
    kmemset(ctx, 0, sizeof(*ctx));
    ctx->sp = (uint64_t)(stack_top & ~15UL);
    ctx->lr = (uint64_t)(uintptr_t)trampoline;
}

uint64_t hal_syscall_invoke(uint64_t num, uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3) {
    register uint64_t x0 __asm__("x0") = a0;
    register uint64_t x1 __asm__("x1") = a1;
    register uint64_t x2 __asm__("x2") = a2;
    register uint64_t x3 __asm__("x3") = a3;
    register uint64_t x8 __asm__("x8") = num;
    __asm__ volatile(
        "svc #0"
        : "+r"(x0)
        : "r"(x1), "r"(x2), "r"(x3), "r"(x8)
        : "x4", "x5", "x6", "x7", "x9", "x10", "x11", "x12", "x13", "x14", "x15", "memory"
    );
    return x0;
}

__attribute__((noreturn)) void hal_exit(int code) {
    uint64_t params[2] = {
        0x20026ULL,
        (uint64_t)(code == 0 ? 0 : 1),
    };
    register uint64_t x0 __asm__("x0") = 0x20ULL;
    register uint64_t x1 __asm__("x1") = (uint64_t)(uintptr_t)params;
    __asm__ volatile("hlt #0xf000" :: "r"(x0), "r"(x1) : "memory");
    for (;;) {
        __asm__ volatile("wfe");
    }
}

/* ---------------- Offscreen Framebuffer & Input HAL (aarch64) ---------------- */
static uint32_t      g_fb_offscreen[HAL_FB_MAX_W * HAL_FB_MAX_H] __attribute__((aligned(64)));
static hal_fb_info_t g_fb_info;

bool hal_fb_init(uint32_t width, uint32_t height, hal_fb_info_t *out) {
    if (width == 0 || width > HAL_FB_MAX_W) width = HAL_FB_MAX_W;
    if (height == 0 || height > HAL_FB_MAX_H) height = HAL_FB_MAX_H;
    g_fb_info.addr          = g_fb_offscreen;
    g_fb_info.width         = width;
    g_fb_info.height        = height;
    g_fb_info.pitch         = width * 4U;
    g_fb_info.pitch_bytes   = (uint64_t)width * 4ULL;
    g_fb_info.fb_size_bytes = g_fb_info.pitch_bytes * (uint64_t)height;
    g_fb_info.scale_x100    = hal_fb_recommended_scale(width, height);
    g_fb_info.bpp           = 32;
    g_fb_info.is_hardware   = false;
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

void hal_input_init(void) {}

bool hal_input_poll(hal_input_event_t *out) {
    REX_UNUSED(out);
    return false;
}
