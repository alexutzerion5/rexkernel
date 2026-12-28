#include <rex/syscall.h>
#include <rex/hal.h>
#include <rex/sched.h>

static uint64_t sys_nop(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3) {
    REX_UNUSED(a0); REX_UNUSED(a1); REX_UNUSED(a2); REX_UNUSED(a3);
    return 0;
}

static uint64_t sys_get_ticks(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3) {
    REX_UNUSED(a0); REX_UNUSED(a1); REX_UNUSED(a2); REX_UNUSED(a3);
    return hal_read_cycles();
}

static uint64_t sys_get_tid(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3) {
    REX_UNUSED(a0); REX_UNUSED(a1); REX_UNUSED(a2); REX_UNUSED(a3);
    return (uint64_t)sched_current_tid();
}

static uint64_t sys_yield(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3) {
    REX_UNUSED(a0); REX_UNUSED(a1); REX_UNUSED(a2); REX_UNUSED(a3);
    sched_yield();
    return 0;
}

static uint64_t sys_ipc_ping(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3) {
    return (a0 ^ a1) + (a2 << 1) + a3 + 0x524558ULL;
}

typedef uint64_t (*syscall_fn_t)(uint64_t, uint64_t, uint64_t, uint64_t);

static REX_CACHE_ALIGNED syscall_fn_t g_syscall_table[SYS_MAX] = {
    [SYS_NOP]       = sys_nop,
    [SYS_GET_TICKS] = sys_get_ticks,
    [SYS_GET_TID]   = sys_get_tid,
    [SYS_YIELD]     = sys_yield,
    [SYS_IPC_PING]  = sys_ipc_ping,
};

void syscall_init(void) {
    /* Table is statically initialized and cache-line aligned */
}

uint64_t rex_syscall_dispatch(uint64_t num, uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3) {
    if (REX_UNLIKELY(num >= SYS_MAX)) {
        return (uint64_t)-1LL;
    }
    return g_syscall_table[num](a0, a1, a2, a3);
}
