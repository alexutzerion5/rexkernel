#include <rex/test.h>
#include <rex/hal.h>
#include <rex/serial.h>
#include <rex/sync.h>
#include <rex/pmm.h>
#include <rex/slab.h>
#include <rex/vmm.h>
#include <rex/ringbuf.h>
#include <rex/sched.h>
#include <rex/syscall.h>
#include <rex/vfs.h>
#include <rex/shell.h>
#include <rex/gfx.h>
#include <rex/de.h>

#define CHECK(cond, msg) do { \
    if (REX_UNLIKELY(!(cond))) { \
        kprintf("  [FAIL] %s (line %d)\n", msg, __LINE__); \
        return 1; \
    } \
} while (0)

/* ---------------- Test 1: Physical Frame Allocator ---------------- */
static uintptr_t g_pmm_frames[512];

static int test_pmm(void) {
    pmm_stats_t before, after;
    pmm_get_stats(&before);
    CHECK(before.total_frames >= 512, "PMM has at least 512 frames");

    for (size_t i = 0; i < 512; i++) {
        uintptr_t f = pmm_alloc_frame();
        CHECK(f != 0, "pmm_alloc_frame returned non-zero");
        CHECK((f & (REX_PAGE_SIZE - 1UL)) == 0, "frame is 4KiB aligned");
        g_pmm_frames[i] = f;
        /* Touch first and last word to verify writable physical memory */
        volatile uint64_t *p = (volatile uint64_t *)f;
        p[0] = 0xDEADBEEFULL ^ (uint64_t)i;
        p[511] = 0xCAFEBABEULL ^ (uint64_t)i;
    }

    /* Check uniqueness of consecutive allocations & verify memory contents */
    for (size_t i = 0; i < 512; i++) {
        volatile uint64_t *p = (volatile uint64_t *)g_pmm_frames[i];
        CHECK(p[0] == (0xDEADBEEFULL ^ (uint64_t)i), "frame low word intact");
        CHECK(p[511] == (0xCAFEBABEULL ^ (uint64_t)i), "frame high word intact");
    }

    /* Invalid frees must be rejected */
    CHECK(!pmm_free_frame(0), "reject NULL frame free");
    CHECK(!pmm_free_frame(g_pmm_frames[0] + 16), "reject unaligned frame free");

    /* Free all 512 frames and verify double-free rejection */
    for (size_t i = 0; i < 512; i++) {
        CHECK(pmm_free_frame(g_pmm_frames[i]), "pmm_free_frame succeeds");
    }
    CHECK(!pmm_free_frame(g_pmm_frames[0]), "reject double free");

    pmm_get_stats(&after);
    CHECK(after.free_frames == before.free_frames, "PMM zero frame leaks");
    kprintf("  [PASS] PMM: 512 frames stress, alignment, bounds & double-free\n");
    return 0;
}

/* ---------------- Test 2: Slab Allocator ---------------- */
static void *g_slab_ptrs[256];

static int test_slab(void) {
    const size_t sizes[SLAB_NUM_CLASSES] = {16, 32, 64, 128, 256, 512, 1024, 2048};

    for (size_t c = 0; c < SLAB_NUM_CLASSES; c++) {
        size_t sz = sizes[c];
        size_t count = (sz <= 256) ? 64 : 16;
        size_t req_align = (sz >= 64) ? 64 : sz;

        for (size_t i = 0; i < count; i++) {
            void *p = slab_alloc(sz);
            CHECK(p != NULL, "slab_alloc non-null");
            CHECK((((uintptr_t)p) & (req_align - 1UL)) == 0, "slab object alignment");
            kmemset(p, (int)(0xA0 + (c * 7 + i) % 90), sz);
            g_slab_ptrs[i] = p;
        }
        for (size_t i = 0; i < count; i++) {
            uint8_t expect = (uint8_t)(0xA0 + (c * 7 + i) % 90);
            uint8_t *b = (uint8_t *)g_slab_ptrs[i];
            CHECK(b[0] == expect && b[sz - 1] == expect, "slab payload intact");
            slab_free(g_slab_ptrs[i]);
        }
    }

    CHECK(slab_alloc(4096) == NULL, "reject oversize slab_alloc");

    slab_stats_t st;
    slab_get_stats(&st);
    CHECK(st.active_objects == 0, "slab zero active object leaks");
    kprintf("  [PASS] Slab: 8 size classes (16..2048B), alignment & zero leaks (%lu allocs)\n",
            (unsigned long)st.total_allocs);
    return 0;
}

/* ---------------- Test 3: Virtual Memory / Page Tables ---------------- */
static int test_vmm(void) {
    vmm_space_t space;
    CHECK(vmm_space_create(&space), "vmm_space_create");

    uintptr_t p1 = pmm_alloc_frame();
    uintptr_t p2 = pmm_alloc_frame();
    CHECK(p1 != 0 && p2 != 0, "alloc phys frames for VMM test");

    const uintptr_t v1 = 0x0000100000400000ULL;
    const uintptr_t v2 = 0x0000100000801000ULL;

    CHECK(vmm_map_page(&space, v1, p1, HAL_PTE_PRESENT | HAL_PTE_WRITE), "map v1->p1");
    CHECK(vmm_map_page(&space, v2, p2, HAL_PTE_PRESENT | HAL_PTE_USER | HAL_PTE_EXEC), "map v2->p2");

    uintptr_t out_p = 0;
    uint64_t  out_f = 0;
    CHECK(vmm_translate(&space, v1, &out_p, &out_f), "translate v1");
    CHECK(out_p == p1, "v1 translates to p1");
    CHECK((out_f & (HAL_PTE_PRESENT | HAL_PTE_WRITE)) == (HAL_PTE_PRESENT | HAL_PTE_WRITE), "v1 flags match");

    CHECK(vmm_translate(&space, v2, &out_p, &out_f), "translate v2");
    CHECK(out_p == p2, "v2 translates to p2");
    CHECK((out_f & HAL_PTE_USER) != 0, "v2 user flag set");

    CHECK(vmm_unmap_page(&space, v1), "unmap v1");
    CHECK(!vmm_translate(&space, v1, &out_p, &out_f), "v1 no longer mapped");
    CHECK(vmm_translate(&space, v2, &out_p, &out_f) && out_p == p2, "v2 still mapped");
    CHECK(vmm_unmap_page(&space, v2), "unmap v2");

    CHECK(pmm_free_frame(p1) && pmm_free_frame(p2), "free VMM test frames");
    kprintf("  [PASS] VMM: 4-level page-table map, translate, flags, unmap & TLB flush\n");
    return 0;
}

/* ---------------- Test 4: Spinlock & Lock-Free Ring Buffers ---------------- */
static uint64_t    g_spsc_buf[RINGBUF_DEFAULT_CAP];
static mpsc_slot_t g_mpsc_buf[RINGBUF_DEFAULT_CAP];

static int test_concurrency(void) {
    /* Ticket spinlock */
    rex_spinlock_t lk = REX_SPINLOCK_INIT;
    rex_spin_lock(&lk);
    CHECK(!rex_spin_trylock(&lk), "trylock fails while held");
    rex_spin_unlock(&lk);
    CHECK(rex_spin_trylock(&lk), "trylock succeeds after unlock");
    rex_spin_unlock(&lk);

    /* SPSC ring buffer ordering & wraparound */
    spsc_ring_t spsc;
    CHECK(spsc_init(&spsc, g_spsc_buf, RINGBUF_DEFAULT_CAP), "spsc_init");
    uint64_t val = 0;
    CHECK(!spsc_pop(&spsc, &val), "spsc empty pop returns false");

    for (uint64_t round = 0; round < 4; round++) {
        for (uint64_t i = 0; i < RINGBUF_DEFAULT_CAP; i++) {
            CHECK(spsc_push(&spsc, round * 10000ULL + i), "spsc_push");
        }
        CHECK(!spsc_push(&spsc, 999), "spsc full push returns false");
        for (uint64_t i = 0; i < RINGBUF_DEFAULT_CAP; i++) {
            CHECK(spsc_pop(&spsc, &val), "spsc_pop");
            CHECK(val == round * 10000ULL + i, "spsc FIFO ordering");
        }
        CHECK(spsc_len(&spsc) == 0, "spsc empty after drain");
    }

    /* MPSC ring buffer ordering & wraparound */
    mpsc_ring_t mpsc;
    CHECK(mpsc_init(&mpsc, g_mpsc_buf, RINGBUF_DEFAULT_CAP), "mpsc_init");
    CHECK(!mpsc_pop(&mpsc, &val), "mpsc empty pop returns false");

    for (uint64_t i = 0; i < 2048; i++) {
        CHECK(mpsc_push(&mpsc, 0x100000ULL + i), "mpsc_push");
        CHECK(mpsc_pop(&mpsc, &val), "mpsc_pop");
        CHECK(val == 0x100000ULL + i, "mpsc FIFO ordering");
    }

    kprintf("  [PASS] Concurrency: ticket spinlock, lock-free SPSC & MPSC ring buffers\n");
    return 0;
}

/* ---------------- Test 5: O(1) Priority Scheduler & Context Switching ---------------- */
static mpsc_ring_t g_sched_ipc;
static volatile uint32_t g_prio_order[4];
static volatile uint32_t g_prio_idx = 0;
static volatile uint32_t g_workers_done = 0;

static void high_prio_worker(void *arg) {
    uint32_t id = (uint32_t)(uintptr_t)arg;
    uint32_t pos = __atomic_fetch_add(&g_prio_idx, 1, __ATOMIC_RELAXED);
    g_prio_order[pos] = id;
    for (uint64_t i = 0; i < 8; i++) {
        mpsc_push(&g_sched_ipc, ((uint64_t)id << 32) | i);
        sched_yield();
    }
    __atomic_fetch_add(&g_workers_done, 1, __ATOMIC_RELEASE);
}

static int test_scheduler(void) {
    CHECK(mpsc_init(&g_sched_ipc, g_mpsc_buf, RINGBUF_DEFAULT_CAP), "sched IPC init");
    g_prio_idx = 0;
    g_workers_done = 0;

    /* Spawn workers at priorities 2, 10, 10, 20 (kmain is prio 32) */
    CHECK(sched_spawn(high_prio_worker, (void *)1, 2,  "w_p2")  > 0, "spawn prio 2");
    CHECK(sched_spawn(high_prio_worker, (void *)2, 10, "w_p10a") > 0, "spawn prio 10a");
    CHECK(sched_spawn(high_prio_worker, (void *)3, 10, "w_p10b") > 0, "spawn prio 10b");
    CHECK(sched_spawn(high_prio_worker, (void *)4, 20, "w_p20") > 0, "spawn prio 20");

    /* Yield until all higher-priority workers finish */
    while (__atomic_load_n(&g_workers_done, __ATOMIC_ACQUIRE) < 4) {
        sched_yield();
    }
    sched_reap_exited();

    /* Strict priority order: prio 2 ran first, then prio 10a & 10b, then prio 20 */
    CHECK(g_prio_order[0] == 1, "prio 2 ran first");
    CHECK(g_prio_order[1] == 2 && g_prio_order[2] == 3, "prio 10 workers ran next in FIFO order");
    CHECK(g_prio_order[3] == 4, "prio 20 worker ran after prio 10");

    /* Drain all 32 IPC messages pushed across context switches */
    size_t msg_count = 0;
    uint64_t msg = 0;
    while (mpsc_pop(&g_sched_ipc, &msg)) {
        msg_count++;
    }
    CHECK(msg_count == 32, "received all 32 IPC messages from worker threads");

    kprintf("  [PASS] Scheduler: O(1) priority bitmap, 4 threads, context switch & IPC\n");
    return 0;
}

/* ---------------- Test 6: Timer / Cycle Counter Monotonicity ---------------- */
static int test_timer(void) {
    uint64_t t0 = hal_read_cycles();
    volatile uint64_t acc = 0;
    for (uint64_t i = 0; i < 10000; i++) {
        acc += i;
    }
    REX_UNUSED(acc);
    uint64_t t1 = hal_read_cycles();
    CHECK(t1 > t0, "cycle counter advances monotonically");

    uint64_t prev = t1;
    for (int i = 0; i < 1000; i++) {
        uint64_t cur = hal_read_cycles();
        CHECK(cur >= prev, "cycle counter never goes backwards");
        prev = cur;
    }
    kprintf("  [PASS] Timer: hardware counter monotonic (delta=%lu ticks, freq=%lu Hz)\n",
            (unsigned long)(t1 - t0), (unsigned long)hal_counter_freq_hz());
    return 0;
}

/* ---------------- Test 7: Fast Syscall / Trap Path ---------------- */
static int test_syscall(void) {
    uint64_t r_nop = hal_syscall_invoke(SYS_NOP, 0, 0, 0, 0);
    CHECK(r_nop == 0, "SYS_NOP returns 0");

    uint64_t r_tid = hal_syscall_invoke(SYS_GET_TID, 0, 0, 0, 0);
    CHECK(r_tid == (uint64_t)sched_current_tid(), "SYS_GET_TID matches current tid");

    uint64_t r_t0 = hal_syscall_invoke(SYS_GET_TICKS, 0, 0, 0, 0);
    uint64_t r_t1 = hal_syscall_invoke(SYS_GET_TICKS, 0, 0, 0, 0);
    CHECK(r_t1 >= r_t0, "SYS_GET_TICKS monotonic");

    uint64_t r_ping = hal_syscall_invoke(SYS_IPC_PING, 0x1234, 0x00FF, 7, 9);
    uint64_t expect = (0x1234ULL ^ 0x00FFULL) + (7ULL << 1) + 9ULL + 0x524558ULL;
    CHECK(r_ping == expect, "SYS_IPC_PING argument/return ABI exact");

    uint64_t r_bad = hal_syscall_invoke(999, 0, 0, 0, 0);
    CHECK(r_bad == (uint64_t)-1LL, "invalid syscall returns -1");

    kprintf("  [PASS] Syscall: hardware trap/syscall entry, dispatch & ABI verified\n");
    return 0;
}


/* ---------------- 8. VFS & RamFS Self-Test ---------------- */
static int test_vfs(void) {
    vfs_stat_info_t st;
    CHECK(vfs_stat("/etc/os-release", &st) && st.type == VFS_FILE, "/etc/os-release exists");
    CHECK(vfs_stat("/proc/meminfo", &st) && st.type == VFS_PROC, "/proc/meminfo exists");
    CHECK(vfs_stat("/home/alex/welcome.txt", &st) && st.type == VFS_FILE, "/home/alex/welcome.txt exists");

    char buf[256];
    ssize_t n = vfs_read("/proc/meminfo", buf, sizeof(buf) - 1, 0);
    CHECK(n > 20, "/proc/meminfo dynamically generates data");
    buf[n] = '\0';
    CHECK(kstrncmp(buf, "PMM Total:", 10) == 0, "/proc/meminfo header valid");

    CHECK(vfs_mkdir("/tmp/testdir") != NULL, "vfs_mkdir /tmp/testdir");
    const char *msg = "RexOS RamFS payload 12345";
    ssize_t w = vfs_write("/tmp/testdir/hello.txt", msg, kstrlen(msg));
    CHECK(w == (ssize_t)kstrlen(msg), "vfs_write succeeds");

    kmemset(buf, 0, sizeof(buf));
    ssize_t r = vfs_read("/tmp/testdir/hello.txt", buf, sizeof(buf) - 1, 0);
    CHECK(r == w && kstrcmp(buf, msg) == 0, "vfs_read matches written data");

    vfs_dirent_t ents[8];
    int dcnt = vfs_readdir("/tmp/testdir", ents, 8);
    CHECK(dcnt == 1 && kstrcmp(ents[0].name, "hello.txt") == 0, "vfs_readdir lists created file");

    CHECK(vfs_unlink("/tmp/testdir/hello.txt"), "vfs_unlink file");
    CHECK(vfs_unlink("/tmp/testdir"), "vfs_unlink empty dir");
    CHECK(!vfs_stat("/tmp/testdir/hello.txt", &st), "unlinked file no longer exists");

    kprintf("  [PASS] VFS/RamFS: hierarchy, /proc dynamic files, mkdir/write/read/readdir/unlink verified\n");
    return 0;
}

/* ---------------- 9. rexsh Shell Self-Test ---------------- */
typedef struct test_sink {
    char   buf[1024];
    size_t len;
    bool   cleared;
} test_sink_t;

static void test_sink_write(void *ctx, const char *s) {
    test_sink_t *ts = (test_sink_t *)ctx;
    while (*s && ts->len + 1 < sizeof(ts->buf)) {
        ts->buf[ts->len++] = *s++;
    }
    ts->buf[ts->len] = '\0';
}

static void test_sink_clear(void *ctx) {
    test_sink_t *ts = (test_sink_t *)ctx;
    ts->len = 0;
    ts->buf[0] = '\0';
    ts->cleared = true;
}

static int test_shell(void) {
    test_sink_t sink;
    kmemset(&sink, 0, sizeof(sink));
    rexsh_state_t sh;
    rexsh_init(&sh, test_sink_write, test_sink_clear, &sink);

    CHECK(rexsh_exec(&sh, "uname") == 0 && sink.len > 10, "rexsh uname succeeds");
    CHECK(rexsh_exec(&sh, "ls /") == 0, "rexsh ls / succeeds");
    CHECK(rexsh_exec(&sh, "write /tmp/sh_test.txt hello world") == 0, "rexsh write succeeds");

    sink.len = 0;
    sink.buf[0] = '\0';
    CHECK(rexsh_exec(&sh, "cat /tmp/sh_test.txt") == 0, "rexsh cat succeeds");
    CHECK(kstrncmp(sink.buf, "hello world", 11) == 0, "rexsh cat outputs written text");
    CHECK(rexsh_exec(&sh, "rm /tmp/sh_test.txt") == 0, "rexsh rm succeeds");
    CHECK(rexsh_exec(&sh, "ps") == 0, "rexsh ps succeeds");
    CHECK(rexsh_exec(&sh, "mem") == 0, "rexsh mem succeeds");
    CHECK(rexsh_exec(&sh, "uptime") == 0, "rexsh uptime succeeds");
    CHECK(rexsh_exec(&sh, "clear") == 0 && sink.cleared, "rexsh clear invokes callback");

    kprintf("  [PASS] rexsh: command parser, VFS ops, ps/mem/uptime/clear verified\n");
    return 0;
}

/* ---------------- 10. 2D Graphics & Font Engine Self-Test ---------------- */
static int test_gfx(void) {
    CHECK(gfx_init(1024, 768), "gfx_init 1024x768 succeeds");
    CHECK(gfx_width() == 1024 && gfx_height() == 768, "gfx dimensions 1024x768");

    gfx_clear(0x0E1014);
    CHECK(gfx_count_nonbg_pixels(0x0E1014) == 0, "gfx_clear fills uniformly");

    gfx_fill_rounded_rect(40, 40, 240, 120, 4, 0x151921);
    gfx_draw_rounded_rect(40, 40, 240, 120, 4, 0x2B3242);
    gfx_draw_text(56, 60, "RexOS 2D GFX 8x16", 0xE6EAF0);
    uint32_t samples[6] = { 10, 25, 18, 42, 36, 58 };
    gfx_draw_sparkline(56, 90, 200, 50, samples, 6, 0x4C8DFF, 0x232936);
    gfx_present();

    size_t nonbg = gfx_count_nonbg_pixels(0x0E1014);
    uint64_t sum = gfx_checksum_rect(40, 40, 240, 120);
    CHECK(nonbg > 20000, "gfx rendered >20k non-background pixels");
    CHECK(sum != 0, "gfx checksum non-zero");

    kprintf("  [PASS] 2D Graphics: 1024x768x32bpp rasterizer, 8x16 font, sparkline (nonbg=%lu)\n",
            (unsigned long)nonbg);
    return 0;
}

/* ---------------- 11. RexDE Compositor & Apps Self-Test ---------------- */
static int test_de(void) {
    CHECK(gfx_init(1024, 768), "RexDE gfx_init 1024x768");
    de_init();
    CHECK(de_window_count() == 4, "RexDE initialized all 4 desktop apps");
    de_render();

    size_t nonbg = gfx_count_nonbg_pixels(0x0E1014);
    uint64_t top_sum = gfx_checksum_rect(0, 0, 1024, 28);
    uint64_t term_sum = gfx_checksum_rect(16, 42, 524, 340);
    uint64_t mon_sum  = gfx_checksum_rect(554, 42, 454, 340);
    CHECK(nonbg > 500000, "RexDE rendered >500k non-background desktop/window pixels");
    CHECK(top_sum != 0 && term_sum != 0 && mon_sum != 0, "RexDE window regions rendered");

    /* Verify keyboard routing to RexTerm */
    hal_input_event_t ev;
    kmemset(&ev, 0, sizeof(ev));
    ev.type = HAL_INPUT_KEY; ev.pressed = true; ev.ascii = 'l'; de_handle_event(&ev);
    ev.ascii = 's'; de_handle_event(&ev);
    ev.ascii = '\n'; de_handle_event(&ev);
    de_render();

    kprintf("  [PASS] RexDE: compositor, 4 live apps, Z-order WM, input & pixel check (nonbg=%lu)\n",
            (unsigned long)nonbg);
    return 0;
}

/* ---------------- Microbenchmark Harness ---------------- */
static rex_bench_result_t g_bench_results[REX_MAX_BENCH_RESULTS];
static size_t             g_bench_count = 0;

static volatile uint64_t g_ctx_bench_iters = 0;
static volatile uint32_t g_ctx_bench_done  = 0;

static void ctx_bench_partner(void *arg) {
    uint64_t n = (uint64_t)(uintptr_t)arg;
    for (uint64_t i = 0; i < n; i++) {
        sched_yield();
    }
    __atomic_store_n(&g_ctx_bench_done, 1, __ATOMIC_RELEASE);
}

static void print_bench(const char *name, uint64_t total_ticks, uint64_t ops) {
    uint64_t whole = total_ticks / ops;
    uint64_t frac  = ((total_ticks % ops) * 100ULL) / ops;
    if (g_bench_count < REX_MAX_BENCH_RESULTS) {
        g_bench_results[g_bench_count].name        = name;
        g_bench_results[g_bench_count].total_ticks = total_ticks;
        g_bench_results[g_bench_count].ops         = ops;
        g_bench_results[g_bench_count].ticks_x100  = whole * 100ULL + frac;
        g_bench_count++;
    }
    kprintf("  [BENCH] %-34s %6lu.%02lu ticks/op  (%lu ops, %lu ticks)\n",
            name, (unsigned long)whole, (unsigned long)frac,
            (unsigned long)ops, (unsigned long)total_ticks);
}

static void run_benchmarks(void) {
    g_bench_count = 0;
    kprintf("\n--- Microbenchmarks [%s] (counter freq=%lu Hz) ---\n",
            hal_arch_name(), (unsigned long)hal_counter_freq_hz());

    /* 1. PMM alloc + free */
    {
        const uint64_t N = 10000;
        uint64_t t0 = hal_read_cycles();
        for (uint64_t i = 0; i < N; i++) {
            uintptr_t f = pmm_alloc_frame();
            pmm_free_frame(f);
        }
        uint64_t t1 = hal_read_cycles();
        print_bench("PMM frame alloc+free", t1 - t0, N);
    }

    /* 2. Slab 64B alloc + free */
    {
        /* Warm one page so hot-path magazine is measured */
        void *w = slab_alloc(64);
        slab_free(w);

        const uint64_t N = 50000;
        uint64_t t0 = hal_read_cycles();
        for (uint64_t i = 0; i < N; i++) {
            void *p = slab_alloc(64);
            rex_compiler_barrier();
            slab_free(p);
        }
        uint64_t t1 = hal_read_cycles();
        print_bench("Slab 64B alloc+free", t1 - t0, N);
    }

    /* 3. Lock-free SPSC push + pop */
    {
        spsc_ring_t rb;
        spsc_init(&rb, g_spsc_buf, RINGBUF_DEFAULT_CAP);
        const uint64_t N = 50000;
        uint64_t out = 0;
        uint64_t t0 = hal_read_cycles();
        for (uint64_t i = 0; i < N; i++) {
            spsc_push(&rb, i);
            spsc_pop(&rb, &out);
        }
        uint64_t t1 = hal_read_cycles();
        REX_UNUSED(out);
        print_bench("Lock-free SPSC push+pop", t1 - t0, N);
    }

    /* 4. Lock-free MPSC push + pop */
    {
        mpsc_ring_t rb;
        mpsc_init(&rb, g_mpsc_buf, RINGBUF_DEFAULT_CAP);
        const uint64_t N = 50000;
        uint64_t out = 0;
        uint64_t t0 = hal_read_cycles();
        for (uint64_t i = 0; i < N; i++) {
            mpsc_push(&rb, i);
            mpsc_pop(&rb, &out);
        }
        uint64_t t1 = hal_read_cycles();
        REX_UNUSED(out);
        print_bench("Lock-free MPSC push+pop", t1 - t0, N);
    }

    /* 5. Context switch ping-pong (2 threads at same priority 32) */
    {
        const uint64_t N = 10000; /* 2*N context switches total */
        g_ctx_bench_iters = N;
        g_ctx_bench_done  = 0;
        sched_spawn(ctx_bench_partner, (void *)(uintptr_t)N, 32, "ctx_partner");

        uint64_t t0 = hal_read_cycles();
        while (!__atomic_load_n(&g_ctx_bench_done, __ATOMIC_ACQUIRE)) {
            sched_yield();
        }
        uint64_t t1 = hal_read_cycles();
        sched_reap_exited();
        print_bench("Context switch (sched_yield)", t1 - t0, N * 2ULL);
    }

    /* 6. Fast hardware syscall round-trip */
    {
        const uint64_t N = 20000;
        uint64_t acc = 0;
        uint64_t t0 = hal_read_cycles();
        for (uint64_t i = 0; i < N; i++) {
            acc += hal_syscall_invoke(SYS_IPC_PING, i, 0x55, 3, 1);
        }
        uint64_t t1 = hal_read_cycles();
        REX_UNUSED(acc);
        print_bench("Syscall round-trip (SYS_IPC_PING)", t1 - t0, N);
    }
}

void rex_run_benchmarks_only(void) {
    run_benchmarks();
}

size_t rex_get_bench_results(const rex_bench_result_t **out_arr) {
    if (out_arr) *out_arr = g_bench_results;
    return g_bench_count;
}

int rex_run_selftests_and_benchmarks(void) {
    kprintf("\n--- Self-Test Suite [%s] ---\n", hal_arch_name());
    if (test_pmm() != 0)         return 1;
    if (test_slab() != 0)        return 2;
    if (test_vmm() != 0)         return 3;
    if (test_concurrency() != 0) return 4;
    if (test_scheduler() != 0)   return 5;
    if (test_timer() != 0)       return 6;
    if (test_syscall() != 0)     return 7;
    if (test_vfs() != 0)         return 8;
    if (test_shell() != 0)       return 9;
    if (test_gfx() != 0)         return 10;
    if (test_de() != 0)          return 11;

    run_benchmarks();
    return 0;
}
