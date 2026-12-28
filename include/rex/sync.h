#pragma once

#include <rex/types.h>
#include <rex/hal.h>

/* 64-byte cache-line-aligned fair ticket spinlock with Acquire/Release ordering */
typedef struct REX_CACHE_ALIGNED rex_spinlock {
    uint32_t next_ticket;
    uint32_t now_serving;
} rex_spinlock_t;

#define REX_SPINLOCK_INIT { .next_ticket = 0, .now_serving = 0 }

static inline void rex_spin_init(rex_spinlock_t *lk) {
    __atomic_store_n(&lk->next_ticket, 0, __ATOMIC_RELAXED);
    __atomic_store_n(&lk->now_serving, 0, __ATOMIC_RELAXED);
}

static inline void rex_spin_lock(rex_spinlock_t *lk) {
    uint32_t ticket = __atomic_fetch_add(&lk->next_ticket, 1, __ATOMIC_RELAXED);
    while (__atomic_load_n(&lk->now_serving, __ATOMIC_ACQUIRE) != ticket) {
        hal_cpu_relax();
    }
}

static inline bool rex_spin_trylock(rex_spinlock_t *lk) {
    uint32_t cur = __atomic_load_n(&lk->now_serving, __ATOMIC_RELAXED);
    return __atomic_compare_exchange_n(
        &lk->next_ticket, &cur, cur + 1, false,
        __ATOMIC_ACQUIRE, __ATOMIC_RELAXED
    );
}

static inline void rex_spin_unlock(rex_spinlock_t *lk) {
    uint32_t next = __atomic_load_n(&lk->now_serving, __ATOMIC_RELAXED) + 1;
    __atomic_store_n(&lk->now_serving, next, __ATOMIC_RELEASE);
}
