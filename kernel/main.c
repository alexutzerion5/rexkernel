#include <rex/types.h>
#include <rex/hal.h>
#include <rex/serial.h>
#include <rex/pmm.h>
#include <rex/slab.h>
#include <rex/sched.h>
#include <rex/syscall.h>
#include <rex/vfs.h>
#include <rex/test.h>

/* Linker-provided physical memory pool symbols */
extern char _pmm_pool_start[];
extern char _pmm_pool_end[];

void kmain(void) {
    hal_init();

    kprintf("\n========================================================\n");
    kprintf("  REXKERNEL v0.1.0  [%s]  Zero-Bloat Multi-Arch Kernel\n", hal_arch_name());
    kprintf("========================================================\n");

    uintptr_t pool_start = (uintptr_t)_pmm_pool_start;
    uintptr_t pool_end   = (uintptr_t)_pmm_pool_end;
    size_t    pool_bytes = (pool_end > pool_start) ? (size_t)(pool_end - pool_start) : 0;

    pmm_init(pool_start, pool_bytes);
    pmm_stats_t ps;
    pmm_get_stats(&ps);
    kprintf("[INIT] PMM: base=%p frames=%lu (%lu KiB)\n",
            (void *)ps.base_phys, (unsigned long)ps.total_frames,
            (unsigned long)(ps.total_frames * 4UL));

    slab_init();
    kprintf("[INIT] Slab: %d size classes (%luB..%luB), 64B cache-line aligned\n",
            SLAB_NUM_CLASSES, (unsigned long)SLAB_MIN_SIZE, (unsigned long)SLAB_MAX_SIZE);

    syscall_init();
    sched_init();
    kprintf("[INIT] Scheduler: O(1) %d-level priority bitmap ready\n", SCHED_NUM_PRIORITIES);

    vfs_init();
    kprintf("[INIT] VFS/RamFS: mounted / (/etc, /proc, /home/alex, /tmp)\n");

    int rc = rex_run_selftests_and_benchmarks();
    if (rc == 0) {
        kprintf("\n[REXKERNEL] ALL TESTS PASSED (exit=0)\n");
    } else {
        kprintf("\n[REXKERNEL] SELF-TEST FAILED (rc=%d)\n", rc);
    }

    hal_exit(rc);
}
