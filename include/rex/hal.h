#pragma once

#include <rex/types.h>

/* Architecture-independent page table flags */
#define HAL_PTE_PRESENT  (1ULL << 0)
#define HAL_PTE_WRITE    (1ULL << 1)
#define HAL_PTE_USER     (1ULL << 2)
#define HAL_PTE_EXEC     (1ULL << 3)
#define HAL_PTE_DEVICE   (1ULL << 4)

/* Saved callee-saved CPU context for O(1) assembly context switching */
#if defined(__x86_64__)
typedef struct hal_context {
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
typedef struct hal_context {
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
    uint64_t x29; /* fp */
    uint64_t lr;  /* x30 */
    uint64_t sp;
} hal_context_t;
#else
#error "Unsupported architecture: implement hal_context_t for this target"
#endif

const char *hal_arch_name(void);
void        hal_init(void);

/* Serial console */
void        hal_serial_putc(char c);
void        hal_serial_puts(const char *s);

/* High-resolution monotonic hardware counter */
uint64_t    hal_read_cycles(void);
uint64_t    hal_counter_freq_hz(void);
uint64_t    hal_uptime_ms(void);
uint64_t    hal_timer_ticks(void);
void        hal_cpu_relax(void);

/* Real-Time Clock (CMOS RTC on x86_64, PL031 RTC on aarch64) */
typedef struct hal_rtc_time {
    uint16_t year;
    uint8_t  month;
    uint8_t  day;
    uint8_t  hour;
    uint8_t  minute;
    uint8_t  second;
} hal_rtc_time_t;

bool        hal_rtc_read(hal_rtc_time_t *out);

/* Interrupt control */
void        hal_irq_disable(void);
void        hal_irq_enable(void);
bool        hal_irq_save(void);
void        hal_irq_restore(bool state);

/* Context switching */
void        hal_context_init(hal_context_t *ctx, uintptr_t stack_top, void (*trampoline)(void));
void        hal_context_switch(hal_context_t *prev, const hal_context_t *next);

/* MMU / 4-level page tables (with 60-bit / LA57 metadata support) */
uintptr_t   hal_mmu_create_space(void);
bool        hal_mmu_map(uintptr_t root_phys, uintptr_t virt, uintptr_t phys, uint64_t flags);
bool        hal_mmu_unmap(uintptr_t root_phys, uintptr_t virt);
bool        hal_mmu_translate(uintptr_t root_phys, uintptr_t virt, uintptr_t *out_phys, uint64_t *out_flags);
void        hal_mmu_flush_tlb(uintptr_t virt);

/* Syscall hardware invocation */
uint64_t    hal_syscall_invoke(uint64_t num, uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3);

/* Linear Framebuffer (1280x800 QEMU live buffer; 64-bit stride up to 16K 15360x8640) */
#define HAL_FB_MAX_W      1280U
#define HAL_FB_MAX_H      800U
#define HAL_FB_ARCH_MAX_W 15360U
#define HAL_FB_ARCH_MAX_H 8640U

typedef struct hal_display_profile {
    const char *name;
    uint32_t    width;
    uint32_t    height;
    uint32_t    scale_x100;
    uint64_t    frame_bytes;
} hal_display_profile_t;

typedef struct hal_fb_info {
    uint32_t *addr;
    uint32_t  width;
    uint32_t  height;
    uint32_t  pitch;
    uint64_t  pitch_bytes;
    uint64_t  fb_size_bytes;
    uint32_t  scale_x100;
    uint32_t  bpp;
    bool      is_hardware;
} hal_fb_info_t;

bool        hal_fb_init(uint32_t width, uint32_t height, hal_fb_info_t *out);
void        hal_fb_present(const uint32_t *backbuffer, uint32_t width, uint32_t height);

static inline uint64_t hal_fb_pixel_offset(uint32_t x, uint32_t y, uint64_t pitch_bytes) {
    return (uint64_t)y * pitch_bytes + (uint64_t)x * 4ULL;
}

static inline uint32_t hal_fb_recommended_scale(uint32_t width, uint32_t height) {
    if (width >= 15360U || height >= 8640U) return 800U; /* 16K UHD -> 8x */
    if (width >= 7680U  || height >= 4320U) return 400U; /* 8K UHD  -> 4x */
    if (width >= 3840U  || height >= 2160U) return 200U; /* 4K UHD  -> 2x */
    if (width >= 2560U  || height >= 1440U) return 150U; /* QHD     -> 1.5x */
    return 100U;                                         /* HD/FHD  -> 1x */
}

/* Input events (PS/2 keyboard & mouse on x86_64) */
typedef enum hal_input_type {
    HAL_INPUT_NONE  = 0,
    HAL_INPUT_KEY   = 1,
    HAL_INPUT_MOUSE = 2,
} hal_input_type_t;

#define HAL_KEY_ESC    0x01U
#define HAL_KEY_TAB    0x0FU
#define HAL_KEY_UP     0x48U
#define HAL_KEY_DOWN   0x50U
#define HAL_KEY_LEFT   0x4BU
#define HAL_KEY_RIGHT  0x4DU
#define HAL_KEY_DEL    0x53U
#define HAL_KEY_SUPER  0x5BU
#define HAL_KEY_F2     0x3CU
#define HAL_KEY_F3     0x3DU
#define HAL_KEY_LALT   0x38U
#define HAL_KEY_LCTRL  0x1DU

typedef struct hal_input_event {
    hal_input_type_t type;
    uint8_t          scancode;
    char             ascii;
    bool             pressed;
    bool             extended;
    bool             ctrl;
    bool             alt;
    int16_t          dx;
    int16_t          dy;
    uint8_t          buttons; /* bit 0: left, bit 1: right, bit 2: middle */
} hal_input_event_t;

void        hal_input_init(void);
bool        hal_input_poll(hal_input_event_t *out);

/* Clean VM shutdown / exit with status code */
__attribute__((noreturn)) void hal_exit(int code);
