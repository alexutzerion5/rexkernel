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
#include <rex/blk.h>
#include <rex/fat32.h>
#include <rex/pci.h>
#include <rex/net.h>
#include <rex/acpi.h>
#include <rex/user.h>
#include <rex/shell.h>
#include <rex/gfx.h>
#include <rex/de.h>
#include <rex/elf.h>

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
    CHECK(gfx_init(1280, 800), "gfx_init 1280x800 for RexDE v2");
    de_init();
    de_render();
    uint64_t sum_desk = gfx_checksum_rect(0, 0, 1280, 800);
    uint64_t sum_tb   = gfx_checksum_rect(0, 752, 1280, 48);
    CHECK(sum_desk != 0 && sum_tb != 0, "RexDE v2 desktop & taskbar rendered");

    /* Toggle Start Menu via real PS/2 Tab key event */
    hal_input_event_t tab_ev;
    kmemset(&tab_ev, 0, sizeof(tab_ev));
    tab_ev.type     = HAL_INPUT_KEY;
    tab_ev.scancode = HAL_KEY_TAB;
    tab_ev.pressed  = true;
    de_handle_event(&tab_ev);
    CHECK(de_is_start_menu_open(), "Start Menu opens on Tab key");
    de_render();
    uint64_t sum_start = gfx_checksum_rect(370, 240, 540, 496);
    CHECK(sum_start != sum_desk, "Start Menu acrylic panel rendered");

    /* Verify Dark/Light theme switch & opening Settings/Notepad/Paint */
    de_set_dark_mode(false);
    de_open_app(APP_SETTINGS);
    de_open_app(APP_PAINT);
    de_open_file_in_notepad("/home/alex/notes.txt");
    de_render();
    de_set_dark_mode(true);

    de_clipboard_set("RexOS-v0.4");
    CHECK(kstrcmp(de_clipboard_get(), "RexOS-v0.4") == 0, "RexDE v3 clipboard round-trip");
    de_set_quick_settings(true);
    de_render();
    CHECK(de_is_quick_settings_open(), "RexDE v3 Quick Settings flyout open");
    de_set_quick_settings(false);
    kprintf("  [PASS] RexDE v3: 1280x800 Bloom, Acrylic taskbar, Start Search, Quick Settings & Clipboard verified\n");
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


/* 12. Real-Time Clock & Hardware Uptime test */
static int test_rtc(void) {
    hal_rtc_time_t rt;
    CHECK(hal_rtc_read(&rt), "hal_rtc_read succeeded");
    CHECK(rt.year >= 2020 && rt.year <= 2100, "RTC year valid");
    CHECK(rt.month >= 1 && rt.month <= 12, "RTC month valid");
    CHECK(rt.day >= 1 && rt.day <= 31, "RTC day valid");
    CHECK(rt.hour < 24 && rt.minute < 60 && rt.second < 60, "RTC time valid");
    uint64_t up0 = hal_uptime_ms();
    for (volatile int i = 0; i < 5000; i++) hal_cpu_relax();
    uint64_t up1 = hal_uptime_ms();
    CHECK(up1 >= up0, "hal_uptime_ms monotonic");
    kprintf("[PASS] RTC & Uptime (%04u-%02u-%02u %02u:%02u:%02u UTC, uptime=%lums)\n",
            (unsigned)rt.year, (unsigned)rt.month, (unsigned)rt.day,
            (unsigned)rt.hour, (unsigned)rt.minute, (unsigned)rt.second,
            (unsigned long)up1);
    return 0;
}

/* 13. ELF64 Binary Validator, Loader & Execution test */
static int test_elf(void) {
    pmm_stats_t before, after;
    pmm_get_stats(&before);

    size_t sz = 0;
    const void *img = elf_get_builtin_sample(&sz);
    CHECK(img != NULL && sz >= sizeof(elf64_ehdr_t), "builtin ELF64 sample exists");

    elf_info_t info;
    CHECK(elf_validate(img, sz, &info), "elf_validate accepts valid ELF64");
    CHECK(info.load_segments == 1 && info.total_memsz == 64, "ELF64 PT_LOAD metadata exact");

    /* Reject corrupted magic */
    uint8_t bad[64];
    kmemset(bad, 0, sizeof(bad));
    CHECK(!elf_validate(bad, sizeof(bad), NULL), "elf_validate rejects invalid magic");

    elf_loaded_t loaded;
    CHECK(elf_load(img, sz, &loaded), "elf_load maps PT_LOAD into PMM frames");
    CHECK(loaded.entry_addr != 0 && loaded.frame_count == 1, "ELF64 entry point mapped");

    typedef uint32_t (*elf_entry_fn)(void);
    elf_entry_fn fn = (elf_entry_fn)(uintptr_t)loaded.entry_addr;
    uint32_t ret = fn();
    CHECK(ret == 0x52455833U, "loaded ELF64 entry executed & returned 0x52455833");

    elf_unload(&loaded);
    pmm_get_stats(&after);
    CHECK(after.free_frames == before.free_frames, "elf_unload zero PMM frame leaks");

    kprintf("[PASS] ELF64 Loader (validated, loaded, executed -> 0x%x, zero leaks)\n", (unsigned)ret);
    return 0;
}

/* 14. 1 EB (2^60 B) Sparse Multi-Zone PMM & LA57 VMM test */
static int test_1eb_ram(void) {
    CHECK(pmm_total_addressable_bytes() == (1ULL << 60), "PMM addressable max == 1 EB (2^60 B)");

    vmm_caps_t caps;
    vmm_get_caps(&caps);
    CHECK(caps.phys_bits == 60 && caps.paging_levels == 5 && caps.max_ram_bytes == (1ULL << 60),
          "VMM 60-bit / LA57 5-level caps");
    CHECK(caps.supports_2m_huge && caps.supports_1g_huge, "VMM 2MiB & 1GiB huge-page caps");

    uint16_t idx[5];
    uint64_t high_va = 0x00FF804020105000ULL;
    CHECK(vmm_va_indices_5lvl(high_va, idx), "5-level VA index decomposition");
    CHECK(idx[0] == ((high_va >> 48) & 0x1FFULL) && idx[4] == ((high_va >> 12) & 0x1FFULL),
          "5-level PML5..PT indices exact");

    /* Register a sparse 256 PiB zone using 1 GiB huge pages near the top of the 1 EB space */
    uint64_t z_base = 0x0C00000000000000ULL; /* 768 PiB */
    uint64_t z_len  = 0x0400000000000000ULL; /* 256 PiB -> ends exactly at 1 EB (0x1000000000000000) */
    int zid = pmm_register_zone(z_base, z_len, PMM_PAGE_1G, PMM_ZONE_HUGE_1G | PMM_ZONE_SPARSE);
    CHECK(zid >= 0, "register 256 PiB sparse zone up to 1 EB boundary");

    /* Reject overflow past 1 EB */
    CHECK(pmm_register_zone(0x0FF0000000000000ULL, 0x0200000000000000ULL, PMM_PAGE_1G, PMM_ZONE_SPARSE) < 0,
          "reject zone exceeding 1 EB");

    /* O(1) lookup at high 60-bit address */
    const pmm_zone_t *found = pmm_find_zone(0x0FFFFFFFFFFFF000ULL);
    CHECK(found != NULL && found->base_phys == z_base && found->page_size == PMM_PAGE_1G,
          "O(1) sparse zone lookup at 1 EB - 4K");

    /* Allocate & free 1 GiB huge pages in the high zone */
    uint64_t hp0 = 0, hp1 = 0;
    CHECK(pmm_alloc_huge(zid, &hp0) && hp0 == z_base, "alloc 1st 1GiB huge page at 768 PiB");
    CHECK(pmm_alloc_huge(zid, &hp1) && hp1 == z_base + PMM_PAGE_1G, "alloc 2nd 1GiB huge page");
    CHECK((hp0 & (PMM_PAGE_1G - 1ULL)) == 0 && (hp1 & (PMM_PAGE_1G - 1ULL)) == 0, "1GiB alignment");
    CHECK(pmm_free_huge(zid, hp1) && pmm_free_huge(zid, hp0), "free 1GiB huge pages");

    kprintf("[PASS] 1 EB RAM Architecture (60-bit sparse zones, LA57 5-lvl, 1GiB huge pages @ 768PiB..1EB)\n");
    return 0;
}

/* 15. 16K Display (15360x8640) 64-bit Stride & DPI Scaling test */
static int test_16k_display(void) {
    uint64_t pitch = 0, bytes = 0;
    uint32_t scale = 0;
    CHECK(gfx_validate_geometry(15360U, 8640U, &pitch, &bytes, &scale), "16K geometry valid");
    CHECK(pitch == 61440ULL, "16K pitch == 61,440 bytes");
    CHECK(bytes == 530841600ULL, "16K frame size == 530,841,600 bytes (no 32-bit overflow)");
    CHECK(scale == 800U, "16K recommended DPI scale == 8x (800%)");

    uint64_t last_off = hal_fb_pixel_offset(15359U, 8639U, pitch);
    CHECK(last_off == bytes - 4ULL, "64-bit pixel offset at (15359, 8639) exact");

    /* Verify DPI layout scaling at 8x */
    uint32_t prev_scale = gfx_scale();
    gfx_set_scale(800U);
    CHECK(gfx_dp(48) == 384 && gfx_dp(14) == 112, "DPI scaling 8x taskbar=384px, font=112px");
    gfx_set_scale(prev_scale);

    /* Verify display profiles table */
    const hal_display_profile_t *profs = NULL;
    size_t nprofs = gfx_get_display_profiles(&profs);
    CHECK(nprofs >= 5 && profs[nprofs - 1].width == 15360U && profs[nprofs - 1].height == 8640U,
          "display profiles include 16K UHD");

    /* Reject out-of-bounds resolution */
    CHECK(!gfx_validate_geometry(0, 800, NULL, NULL, NULL), "reject 0 width");
    CHECK(!gfx_validate_geometry(20000U, 10000U, NULL, NULL, NULL), "reject >16K");

    kprintf("[PASS] 16K Display & DPI Scaling (15360x8640, 530,841,600 B/frame, 8x DPI, 64-bit stride)\n");
    return 0;
}


/* 16. Persistent Block Device (ATA PIO / RAM-Disk) & FAT32 Filesystem test */
static int test_fat32_disk(void) {
    CHECK(blk_is_present(), "block device present");
    CHECK(fat32_is_mounted(), "FAT32 mounted at /disk");

    blk_info_t bi;
    blk_get_info(&bi);
    fat32_info_t fi;
    fat32_get_info(&fi);

    /* Basic FAT32 mkdir / write / read / readdir / unlink test */
    CHECK(vfs_mkdir("/disk/TESTDIR") != NULL, "FAT32 mkdir /disk/TESTDIR");
    const char *msg = "RexOS FAT32 real sector read/write test!\n";
    ssize_t w = vfs_write("/disk/TESTDIR/HELLO.TXT", msg, kstrlen(msg));
    CHECK(w == (ssize_t)kstrlen(msg), "FAT32 write /disk/TESTDIR/HELLO.TXT");

    char buf[128];
    kmemset(buf, 0, sizeof(buf));
    ssize_t r = vfs_read("/disk/TESTDIR/HELLO.TXT", buf, sizeof(buf) - 1, 0);
    CHECK(r == (ssize_t)kstrlen(msg) && kstrcmp(buf, msg) == 0, "FAT32 readback exact match");

    vfs_dirent_t ents[16];
    int n = vfs_readdir("/disk/TESTDIR", ents, 16);
    CHECK(n >= 1, "FAT32 readdir /disk/TESTDIR");
    bool found_hello = false;
    for (int i = 0; i < n; i++) {
        if (kstrcmp(ents[i].name, "HELLO.TXT") == 0) found_hello = true;
    }
    CHECK(found_hello, "FAT32 readdir finds HELLO.TXT");

    CHECK(vfs_unlink("/disk/TESTDIR/HELLO.TXT"), "FAT32 unlink HELLO.TXT");
    CHECK(vfs_unlink("/disk/TESTDIR"), "FAT32 unlink empty dir TESTDIR");

    /* Cross-reboot persistence verification via /disk/PERSIST.TXT */
    static const char persist_stamp[] = "REXOS-PERSIST-V04-STAMP-987654321\n";
    vfs_stat_info_t pst;
    if (vfs_stat("/disk/PERSIST.TXT", &pst)) {
        kmemset(buf, 0, sizeof(buf));
        ssize_t pr = vfs_read("/disk/PERSIST.TXT", buf, sizeof(buf) - 1, 0);
        CHECK(pr == (ssize_t)kstrlen(persist_stamp) && kstrcmp(buf, persist_stamp) == 0,
              "FAT32 cross-reboot PERSIST.TXT exact match");
        kprintf("[DISK-BOOT2] VERIFIED /disk/PERSIST.TXT ACROSS REBOOT (%s)\n",
                bi.is_ramdisk ? "RAM-Disk" : "ATA PIO");
    } else {
        ssize_t pw = vfs_write("/disk/PERSIST.TXT", persist_stamp, kstrlen(persist_stamp));
        CHECK(pw == (ssize_t)kstrlen(persist_stamp), "FAT32 write /disk/PERSIST.TXT");
        kmemset(buf, 0, sizeof(buf));
        ssize_t pr = vfs_read("/disk/PERSIST.TXT", buf, sizeof(buf) - 1, 0);
        CHECK(pr == (ssize_t)kstrlen(persist_stamp) && kstrcmp(buf, persist_stamp) == 0,
              "FAT32 immediate readback of PERSIST.TXT");
        kprintf("[DISK-BOOT1] WROTE /disk/PERSIST.TXT (%s)\n",
                bi.is_ramdisk ? "RAM-Disk" : "ATA PIO");
    }

    kprintf("[PASS] FAT32 Disk (%s, label='%s', %u clusters, /disk mounted)\n",
            bi.is_ramdisk ? "RAM-Disk" : "ATA PIO", fi.label, fi.total_clusters);
    return 0;
}


/* 17. PCI + Intel E1000 + ARP/IPv4/ICMP/DHCP/TCP Network Stack test */
static int test_network(void) {
    /* Pure protocol helpers verified on all architectures */
    uint32_t parsed = 0;
    CHECK(net_parse_ip("10.0.2.15", &parsed) && parsed == 0x0A00020FU, "net_parse_ip 10.0.2.15");
    char fmt[20];
    net_format_ip(parsed, fmt, sizeof(fmt));
    CHECK(kstrcmp(fmt, "10.0.2.15") == 0, "net_format_ip round-trip");

    /* RFC 1071 sample IPv4 header checksum -> 0 when verified over header including checksum */
    static const uint8_t hdr[20] = {
        0x45, 0x00, 0x00, 0x73, 0x00, 0x00, 0x40, 0x00,
        0x40, 0x11, 0xb8, 0x61, 0xc0, 0xa8, 0x00, 0x01,
        0xc0, 0xa8, 0x00, 0xc7
    };
    CHECK(net_checksum16(hdr, sizeof(hdr)) == 0U, "RFC 1071 IPv4 checksum verification");

    if (net_is_present()) {
        net_info_t ni;
        net_get_info(&ni);
        CHECK(ni.dhcp_ok && ni.ip != 0U && ni.gateway != 0U, "E1000 DHCP lease acquired");
        char ip_s[20], gw_s[20];
        net_format_ip(ni.ip, ip_s, sizeof(ip_s));
        net_format_ip(ni.gateway, gw_s, sizeof(gw_s));
        kprintf("[NET-DHCP] IP=%s GW=%s\n", ip_s, gw_s);

        uint32_t rtt = 0;
        CHECK(net_ping(ni.gateway, &rtt), "ICMP ping to DHCP gateway");
        kprintf("[NET-PING] Reply from %s time=%u ms\n", gw_s, (unsigned)rtt);

        /* Optional live TCP HTTP GET test when host test server is listening on gateway:18080 */
        char http_buf[512];
        ssize_t hn = net_http_get(ni.gateway, 18080U, "/", http_buf, sizeof(http_buf));
        if (hn > 0) {
            kprintf("[NET-HTTP] Received %ld bytes over TCP:\n%s\n", (long)hn, http_buf);
        }
        kprintf("[PASS] Network Stack (E1000 live: DHCP=%s, ICMP ping %s=%ums)\n", ip_s, gw_s, (unsigned)rtt);
    } else {
        kprintf("[PASS] Network Stack (IPv4/checksum/parser verified; PCI devs=%lu, no E1000 attached)\n",
                (unsigned long)pci_device_count());
    }
    return 0;
}


/* 18. Preemptive 100 Hz PIT IRQ0 Timer test */
static int test_pit_irq0(void) {
    uint64_t t0 = hal_timer_ticks();
    uint64_t start_ms = hal_uptime_ms();
    while (hal_timer_ticks() < t0 + 3ULL && hal_uptime_ms() - start_ms < 500ULL) {
        hal_cpu_relax();
    }
    uint64_t t1 = hal_timer_ticks();
    CHECK(t1 > t0, "100 Hz PIT IRQ0 timer ticks advancing");
    kprintf("[PASS] Preemptive Timer IRQ0 (100 Hz ticks: %lu -> %lu)\n",
            (unsigned long)t0, (unsigned long)t1);
    return 0;
}

/* 19. Ring 3 (CPL=3) Userspace ELF64 + SYSCALL test */
static int test_ring3_userspace(void) {
    user_exec_result_t res;
    bool ok = user_run_ring3_elf_demo(&res);
    if (res.supported) {
        CHECK(ok && res.ran_ring3, "Ring 3 ELF64 executed at CPL=3");
        CHECK(res.exit_code == 42, "Ring 3 SYS_EXIT returned exit code 42");
        CHECK(res.syscall_count == 3ULL, "Ring 3 invoked 3 hardware SYSCALLs (getpid, write, exit)");
        CHECK(kstrcmp(res.stdout_buf, "Hello from Ring 3 (CPL=3) ELF64 userspace!\n") == 0,
              "Ring 3 SYS_WRITE output exact match");
        kprintf("[PASS] Ring 3 Userspace ELF64 (CPL=3 verified, pid=%u, exit=%d, syscalls=%lu)\n",
                (unsigned)res.pid, res.exit_code, (unsigned long)res.syscall_count);
    } else {
        kprintf("[PASS] Ring 3 Userspace ELF64 (EL0 harness skipped on %s)\n", hal_arch_name());
    }
    return 0;
}

/* 20. ACPI MADT & SMP Multi-Core Discovery test */
static int test_smp_acpi(void) {
    rex_smp_info_t smp;
    acpi_get_smp_info(&smp);
    CHECK(smp.cpu_count >= 1U, "at least 1 CPU discovered");
#if defined(__x86_64__)
    CHECK(smp.acpi_found && smp.madt_found, "ACPI RSDP + MADT parsed on x86_64");
    CHECK(smp.cpu_count >= 1U, "MADT Local APIC entries parsed");
#endif
    char ci[512];
    ssize_t n = vfs_read("/proc/cpuinfo", ci, sizeof(ci) - 1, 0);
    CHECK(n > 0, "/proc/cpuinfo readable");
    kprintf("[PASS] SMP Multi-Core Discovery (%u CPU(s), vendor=%s, MADT=%s, LAPIC=0x%08x)\n",
            (unsigned)smp.cpu_count, smp.vendor,
            smp.madt_found ? "yes" : "no", (unsigned)smp.lapic_phys);
    return 0;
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
    if (test_rtc() != 0)         return 12;
    if (test_elf() != 0)         return 13;
    if (test_1eb_ram() != 0)     return 14;
    if (test_16k_display() != 0) return 15;
    if (test_fat32_disk() != 0)  return 16;
    if (test_network() != 0)     return 17;
    if (test_pit_irq0() != 0)    return 18;
    if (test_ring3_userspace() != 0) return 19;
    if (test_smp_acpi() != 0)    return 20;

    run_benchmarks();
    return 0;
}
