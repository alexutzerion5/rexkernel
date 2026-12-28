#pragma once

#include <rex/types.h>
#include <rex/hal.h>

#define SCHED_MAX_THREADS    64
#define SCHED_NUM_PRIORITIES 64  /* 0 = highest, 63 = lowest */
#define SCHED_STACK_SIZE     8192

typedef enum thread_state {
    THREAD_UNUSED   = 0,
    THREAD_READY    = 1,
    THREAD_RUNNING  = 2,
    THREAD_EXITED   = 3,
} thread_state_t;

typedef void (*thread_entry_t)(void *arg);

typedef struct REX_CACHE_ALIGNED rex_thread {
    hal_context_t     ctx;
    uint32_t          tid;
    uint8_t           priority;
    thread_state_t    state;
    const char       *name;
    thread_entry_t    entry;
    void             *arg;
    uintptr_t         stack_base;
    struct rex_thread *next;
    struct rex_thread *prev;
} rex_thread_t;

typedef struct sched_thread_info {
    uint32_t       tid;
    uint8_t        priority;
    thread_state_t state;
    const char    *name;
} sched_thread_info_t;

void     sched_init(void);
int      sched_spawn(thread_entry_t entry, void *arg, uint8_t priority, const char *name);
void     sched_yield(void);
__attribute__((noreturn)) void sched_exit(void);
uint32_t sched_current_tid(void);
size_t   sched_runnable_count(void);
size_t   sched_active_count(void);
size_t   sched_list_threads(sched_thread_info_t *out, size_t max_out);
void     sched_reap_exited(void);
