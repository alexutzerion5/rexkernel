#include <rex/sched.h>
#include <rex/pmm.h>
#include <rex/serial.h>

/*
 * O(1) 64-level priority-bitmap scheduler.
 * ready_bitmap bit p is set iff prio_head[p] != NULL.
 * Highest-priority runnable thread is selected in O(1) via rex_ctz64(ready_bitmap).
 */

typedef struct prio_queue {
    rex_thread_t *head;
    rex_thread_t *tail;
} prio_queue_t;

static REX_CACHE_ALIGNED rex_thread_t g_threads[SCHED_MAX_THREADS];
static REX_CACHE_ALIGNED prio_queue_t g_queues[SCHED_NUM_PRIORITIES];
static uint64_t      g_ready_bitmap = 0;
static rex_thread_t *g_current      = NULL;
static size_t        g_runnable     = 0;

/* Static aligned stacks for worker threads (2 pages = 8 KiB each) */
static uint8_t g_stacks[SCHED_MAX_THREADS][SCHED_STACK_SIZE] __attribute__((aligned(16)));

static inline void rq_push_back(rex_thread_t *t) {
    prio_queue_t *q = &g_queues[t->priority];
    t->next = NULL;
    t->prev = q->tail;
    if (q->tail) {
        q->tail->next = t;
    } else {
        q->head = t;
        g_ready_bitmap |= (1ULL << t->priority);
    }
    q->tail = t;
    t->state = THREAD_READY;
    g_runnable++;
}

static inline rex_thread_t *rq_pop_highest(void) {
    if (REX_UNLIKELY(g_ready_bitmap == 0)) {
        return NULL;
    }
    int prio = rex_ctz64(g_ready_bitmap);
    prio_queue_t *q = &g_queues[prio];
    rex_thread_t *t = q->head;
    q->head = t->next;
    if (q->head) {
        q->head->prev = NULL;
    } else {
        q->tail = NULL;
        g_ready_bitmap &= ~(1ULL << prio);
    }
    t->next = NULL;
    t->prev = NULL;
    g_runnable--;
    return t;
}

static void thread_trampoline(void) {
    rex_thread_t *cur = g_current;
    if (cur && cur->entry) {
        cur->entry(cur->arg);
    }
    sched_exit();
}

void sched_init(void) {
    kmemset(g_threads, 0, sizeof(g_threads));
    kmemset(g_queues, 0, sizeof(g_queues));
    g_ready_bitmap = 0;
    g_runnable     = 0;

    /* Thread 0 is the boot/main kernel thread (lowest active priority 32 by default) */
    rex_thread_t *boot = &g_threads[0];
    boot->tid      = 0;
    boot->priority = 32;
    boot->state    = THREAD_RUNNING;
    boot->name     = "kmain";
    g_current      = boot;
}

int sched_spawn(thread_entry_t entry, void *arg, uint8_t priority, const char *name) {
    if (!entry || priority >= SCHED_NUM_PRIORITIES) {
        return -1;
    }

    int slot = -1;
    for (int i = 1; i < SCHED_MAX_THREADS; i++) {
        if (g_threads[i].state == THREAD_UNUSED) {
            slot = i;
            break;
        }
    }
    if (slot < 0) {
        return -1;
    }

    rex_thread_t *t = &g_threads[slot];
    kmemset(t, 0, sizeof(*t));
    t->tid        = (uint32_t)slot;
    t->priority   = priority;
    t->name       = name ? name : "worker";
    t->entry      = entry;
    t->arg        = arg;
    t->stack_base = (uintptr_t)&g_stacks[slot][0];

    uintptr_t stack_top = (uintptr_t)&g_stacks[slot][SCHED_STACK_SIZE];
    hal_context_init(&t->ctx, stack_top, thread_trampoline);

    rq_push_back(t);
    return slot;
}

void sched_yield(void) {
    rex_thread_t *prev = g_current;
    if (REX_UNLIKELY(!prev)) {
        return;
    }

    if (prev->state == THREAD_RUNNING) {
        rq_push_back(prev);
    }

    rex_thread_t *next = rq_pop_highest();
    if (!next || next == prev) {
        if (next) {
            next->state = THREAD_RUNNING;
        }
        return;
    }

    next->state = THREAD_RUNNING;
    g_current   = next;
    hal_context_switch(&prev->ctx, &next->ctx);
}

__attribute__((noreturn)) void sched_exit(void) {
    rex_thread_t *prev = g_current;
    prev->state = THREAD_EXITED;

    rex_thread_t *next = rq_pop_highest();
    if (REX_UNLIKELY(!next)) {
        kprintf("[SCHED] PANIC: no runnable thread left after thread %u exited\n", prev->tid);
        hal_exit(1);
    }

    next->state = THREAD_RUNNING;
    g_current   = next;
    hal_context_switch(&prev->ctx, &next->ctx);
    for (;;) {
        hal_cpu_relax();
    }
}

uint32_t sched_current_tid(void) {
    return g_current ? g_current->tid : 0;
}

size_t sched_runnable_count(void) {
    return g_runnable;
}

void sched_reap_exited(void) {
    for (int i = 1; i < SCHED_MAX_THREADS; i++) {
        if (g_threads[i].state == THREAD_EXITED) {
            g_threads[i].state = THREAD_UNUSED;
        }
    }
}

size_t sched_active_count(void) {
    size_t count = 0;
    for (int i = 0; i < SCHED_MAX_THREADS; i++) {
        if (g_threads[i].state == THREAD_RUNNING || g_threads[i].state == THREAD_READY) {
            count++;
        }
    }
    return count;
}

size_t sched_list_threads(sched_thread_info_t *out, size_t max_out) {
    if (!out || max_out == 0) return 0;
    size_t n = 0;
    for (int i = 0; i < SCHED_MAX_THREADS && n < max_out; i++) {
        if (g_threads[i].state != THREAD_UNUSED) {
            out[n].tid      = g_threads[i].tid;
            out[n].priority = g_threads[i].priority;
            out[n].state    = g_threads[i].state;
            out[n].name     = g_threads[i].name ? g_threads[i].name : "?";
            n++;
        }
    }
    return n;
}
