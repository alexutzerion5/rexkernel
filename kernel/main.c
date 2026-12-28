#include <rex/types.h>
#include <rex/hal.h>
#include <rex/serial.h>
#include <rex/pmm.h>
#include <rex/slab.h>
#include <rex/sched.h>
#include <rex/syscall.h>
#include <rex/vfs.h>
#include <rex/blk.h>
#include <rex/fat32.h>
#include <rex/pci.h>
#include <rex/net.h>
#include <rex/acpi.h>
#include <rex/user.h>
#include <rex/gfx.h>
#include <rex/de.h>
#include <rex/test.h>

/* Linker-provided physical memory pool symbols */
extern char _pmm_pool_start[];
extern char _pmm_pool_end[];

#if defined(REX_GUI_MODE) && (REX_GUI_MODE == 1)
static void gui_telem_worker(void *arg) {
    REX_UNUSED(arg);
    for (;;) { sched_yield(); }
}

static void gui_idle_worker(void *arg) {
    REX_UNUSED(arg);
    for (;;) { sched_yield(); }
}
#endif

void kmain(void) {
    hal_init();

    kprintf("\n========================================================\n");
    kprintf("  REXOS v0.4.0 / REXKERNEL  [%s]  Bare-Metal OS + RexDE\n", hal_arch_name());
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
    kprintf("[INIT] VFS/RamFS: mounted / (/etc, /proc, /home/alex, /tmp, /disk)\n");

    if (blk_init()) {
        blk_info_t bi;
        blk_get_info(&bi);
        kprintf("[INIT] Block: %s (%s, %lu sectors, %lu KiB)\n",
                bi.model, bi.is_ramdisk ? "RAM-Disk" : "ATA PIO",
                (unsigned long)bi.sector_count,
                (unsigned long)((bi.sector_count * BLK_SECTOR_SIZE) / 1024ULL));
        if (fat32_mount()) {
            fat32_info_t fi;
            fat32_get_info(&fi);
            kprintf("[INIT] FAT32: mounted /disk label='%s' (%u clusters, %lu KiB)\n",
                    fi.label, fi.total_clusters, (unsigned long)(fi.volume_bytes / 1024ULL));
        } else {
            kprintf("[INIT] FAT32: no valid FAT32 volume found on block device\n");
        }
    }

    acpi_init();
    {
        rex_smp_info_t smp;
        acpi_get_smp_info(&smp);
        kprintf("[INIT] SMP/ACPI: %u CPU(s) [%s] (MADT=%s LAPIC=0x%08x)\n",
                (unsigned)smp.cpu_count, smp.vendor,
                smp.madt_found ? "yes" : "no", (unsigned)smp.lapic_phys);
    }

    pci_init();
    kprintf("[INIT] PCI: enumerated %lu devices\n", (unsigned long)pci_device_count());

    if (net_init()) {
        net_info_t ni;
        net_get_info(&ni);
        char ip_s[20], gw_s[20];
        net_format_ip(ni.ip, ip_s, sizeof(ip_s));
        net_format_ip(ni.gateway, gw_s, sizeof(gw_s));
        kprintf("[INIT] Net: Intel E1000 MAC=%02x:%02x:%02x:%02x:%02x:%02x DHCP=%s IP=%s GW=%s\n",
                ni.mac[0], ni.mac[1], ni.mac[2], ni.mac[3], ni.mac[4], ni.mac[5],
                ni.dhcp_ok ? "OK" : "NONE", ip_s, gw_s);
    } else {
        kprintf("[INIT] Net: no E1000 NIC detected\n");
    }

#if defined(REX_GUI_MODE) && (REX_GUI_MODE == 1)
    /* Run Ring 3 ELF64 demo & populate live benchmark table before launching desktop */
    {
        user_exec_result_t ures;
        if (user_run_ring3_elf_demo(&ures)) {
            kprintf("[INIT] Ring3: ELF64 pid=%u CPL=3 exit=%d syscalls=%lu\n",
                    (unsigned)ures.pid, ures.exit_code, (unsigned long)ures.syscall_count);
        }
    }
    rex_run_benchmarks_only();

    gfx_init(1280, 800);
    kprintf("[INIT] Framebuffer: %ux%ux32bpp (hardware=%s)\n",
            gfx_width(), gfx_height(), gfx_is_hardware() ? "Bochs-VBE" : "offscreen");

    hal_input_init();
    sched_spawn(gui_telem_worker, NULL, 40, "rex_telem");
    sched_spawn(gui_idle_worker,  NULL, 63, "rex_idle");
    de_init();
    de_render();
    kprintf("[REXDE] READY\n");

    de_run_loop();
#else
    int rc = rex_run_selftests_and_benchmarks();
    if (rc == 0) {
        kprintf("\n[REXKERNEL] ALL TESTS PASSED (exit=0)\n");
    } else {
        kprintf("\n[REXKERNEL] SELF-TEST FAILED (rc=%d)\n", rc);
    }

    hal_exit(rc);
#endif
}
