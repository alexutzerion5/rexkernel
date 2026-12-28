#include <rex/vfs.h>
#include <rex/fat32.h>
#include <rex/acpi.h>
#include <rex/pmm.h>
#include <rex/slab.h>
#include <rex/sched.h>
#include <rex/hal.h>
#include <rex/serial.h>
#include <rex/sync.h>

static vfs_node_t     g_nodes[VFS_MAX_NODES];
static vfs_node_t    *g_root = NULL;
static rex_spinlock_t g_vfs_lock;
static uint64_t       g_boot_cycles = 0;

static vfs_node_t *alloc_node(vfs_node_type_t type, const char *name, vfs_node_t *parent) {
    for (uint32_t i = 0; i < VFS_MAX_NODES; i++) {
        if (g_nodes[i].type == VFS_UNUSED) {
            vfs_node_t *n = &g_nodes[i];
            kmemset(n, 0, sizeof(*n));
            n->id     = i + 1;
            n->type   = type;
            n->parent = parent;
            kstrncpy(n->name, name, VFS_MAX_NAME - 1);
            n->name[VFS_MAX_NAME - 1] = '\0';

            if (parent) {
                /* Append at tail for deterministic directory order */
                if (!parent->first_child) {
                    parent->first_child = n;
                } else {
                    vfs_node_t *cur = parent->first_child;
                    while (cur->next_sibling) {
                        cur = cur->next_sibling;
                    }
                    cur->next_sibling = n;
                }
            }
            return n;
        }
    }
    return NULL;
}

static vfs_node_t *find_child(vfs_node_t *dir, const char *name, size_t len) {
    if (!dir || dir->type != VFS_DIR) return NULL;
    for (vfs_node_t *c = dir->first_child; c != NULL; c = c->next_sibling) {
        if (kstrlen(c->name) == len && kstrncmp(c->name, name, len) == 0) {
            return c;
        }
    }
    return NULL;
}

static vfs_node_t *resolve_locked(const char *path) {
    if (!path || !g_root) return NULL;
    if (path[0] == '\0') return NULL;
    if (path[0] == '/' && path[1] == '\0') return g_root;

    vfs_node_t *cur = g_root;
    const char *p = path;
    while (*p == '/') p++;

    while (*p != '\0') {
        const char *seg = p;
        while (*p != '\0' && *p != '/') p++;
        size_t len = (size_t)(p - seg);
        while (*p == '/') p++;

        if (len == 0 || (len == 1 && seg[0] == '.')) {
            continue;
        }
        if (len == 2 && seg[0] == '.' && seg[1] == '.') {
            if (cur->parent) cur = cur->parent;
            continue;
        }
        cur = find_child(cur, seg, len);
        if (!cur) return NULL;
    }
    return cur;
}

static bool split_parent_locked(const char *path, vfs_node_t **out_parent, char *out_name, size_t name_cap) {
    if (!path || path[0] != '/') return false;
    size_t len = kstrlen(path);
    while (len > 1 && path[len - 1] == '/') len--;
    if (len <= 1) return false;

    size_t slash = len - 1;
    while (slash > 0 && path[slash] != '/') slash--;

    size_t base_len = len - slash - 1;
    if (base_len == 0 || base_len >= name_cap) return false;
    kmemcpy(out_name, path + slash + 1, base_len);
    out_name[base_len] = '\0';

    if (slash == 0) {
        *out_parent = g_root;
        return true;
    }

    char parent_path[VFS_MAX_PATH];
    if (slash >= sizeof(parent_path)) return false;
    kmemcpy(parent_path, path, slash);
    parent_path[slash] = '\0';

    vfs_node_t *parent = resolve_locked(parent_path);
    if (!parent || parent->type != VFS_DIR) return false;
    *out_parent = parent;
    return true;
}


/* ---------------- /disk FAT32 mount dispatch ---------------- */
static bool is_disk_path(const char *path, const char **out_rel) {
    if (!path || !fat32_is_mounted()) return false;
    if (kstrcmp(path, "/disk") == 0 || kstrcmp(path, "/disk/") == 0) {
        if (out_rel) *out_rel = "/";
        return true;
    }
    if (kstrncmp(path, "/disk/", 6) == 0) {
        if (out_rel) *out_rel = path + 5; /* keeps leading '/' */
        return true;
    }
    return false;
}

/* ---------------- Dynamic /proc generators ---------------- */

static ssize_t proc_meminfo(char *buf, size_t cap) {
    pmm_stats_t ps;
    pmm_get_stats(&ps);
    slab_stats_t ss;
    slab_get_stats(&ss);

    size_t pos = 0;
    pos += (size_t)ksnprintf(buf + pos, (pos < cap) ? cap - pos : 0,
        "PMM Total:    %lu KiB (%lu frames)\n"
        "PMM Used:     %lu KiB (%lu frames)\n"
        "PMM Free:     %lu KiB (%lu frames)\n"
        "Slab Pages:   %lu (%lu KiB)\n"
        "Slab Active:  %lu objects (allocs=%lu frees=%lu)\n"
        "Classes:\n",
        (unsigned long)(ps.total_frames * 4UL), (unsigned long)ps.total_frames,
        (unsigned long)(ps.used_frames * 4UL),  (unsigned long)ps.used_frames,
        (unsigned long)(ps.free_frames * 4UL),  (unsigned long)ps.free_frames,
        (unsigned long)ss.pages_allocated, (unsigned long)(ss.pages_allocated * 4UL),
        (unsigned long)ss.active_objects,
        (unsigned long)ss.total_allocs, (unsigned long)ss.total_frees);

    for (int i = 0; i < SLAB_NUM_CLASSES; i++) {
        slab_class_stats_t cs;
        if (slab_get_class_stats(i, &cs)) {
            pos += (size_t)ksnprintf(buf + pos, (pos < cap) ? cap - pos : 0,
                "  %4luB: active=%-4lu pages=%-2lu allocs=%lu\n",
                (unsigned long)cs.obj_size,
                (unsigned long)cs.active_objects,
                (unsigned long)cs.pages_allocated,
                (unsigned long)cs.total_allocs);
        }
    }
    return (ssize_t)((pos < cap) ? pos : (cap > 0 ? cap - 1 : 0));
}

static const char *thread_state_str(thread_state_t st) {
    switch (st) {
    case THREAD_RUNNING: return "RUN";
    case THREAD_READY:   return "RDY";
    case THREAD_EXITED:  return "EXT";
    default:             return "---";
    }
}

static ssize_t proc_sched(char *buf, size_t cap) {
    sched_thread_info_t list[SCHED_MAX_THREADS];
    size_t n = sched_list_threads(list, SCHED_MAX_THREADS);
    size_t pos = 0;
    pos += (size_t)ksnprintf(buf + pos, (pos < cap) ? cap - pos : 0,
        "TID  PRIO  STATE  NAME\n");
    for (size_t i = 0; i < n; i++) {
        pos += (size_t)ksnprintf(buf + pos, (pos < cap) ? cap - pos : 0,
            "%-4u %-5u %-6s %s\n",
            list[i].tid, (unsigned)list[i].priority,
            thread_state_str(list[i].state), list[i].name);
    }
    return (ssize_t)((pos < cap) ? pos : (cap > 0 ? cap - 1 : 0));
}

static ssize_t proc_uptime(char *buf, size_t cap) {
    uint64_t now   = hal_read_cycles();
    uint64_t delta = (now >= g_boot_cycles) ? (now - g_boot_cycles) : 0;
    uint64_t freq  = hal_counter_freq_hz();
    uint64_t ms    = hal_uptime_ms();
    uint64_t secs  = ms / 1000;
    uint64_t rem   = ms % 1000;
    int n = ksnprintf(buf, cap,
        "uptime: %lu.%03lu s\n"
        "ticks:  %lu\n"
        "freq:   %lu Hz\n",
        (unsigned long)secs, (unsigned long)rem,
        (unsigned long)delta, (unsigned long)freq);
    return (ssize_t)((n >= 0 && (size_t)n < cap) ? (size_t)n : (cap > 0 ? cap - 1 : 0));
}


static ssize_t proc_cpuinfo(char *buf, size_t cap) {
    rex_smp_info_t smp;
    acpi_get_smp_info(&smp);
    size_t pos = 0;
    pos += (size_t)ksnprintf(buf + pos, (pos < cap) ? cap - pos : 0,
        "Vendor:     %s\n"
        "Model:      %s\n"
        "CPUs:       %u (ACPI=%s MADT=%s LAPIC=0x%08x)\n"
        "Timer IRQ0: %lu ticks (100 Hz)\n",
        smp.vendor, smp.brand,
        (unsigned)smp.cpu_count,
        smp.acpi_found ? "yes" : "no",
        smp.madt_found ? "yes" : "no",
        (unsigned)smp.lapic_phys,
        (unsigned long)hal_timer_ticks());
    for (uint32_t i = 0; i < smp.cpu_count && i < REX_MAX_CPUS; i++) {
        pos += (size_t)ksnprintf(buf + pos, (pos < cap) ? cap - pos : 0,
            "  cpu%u: apic_id=%u acpi_id=%u role=%s\n",
            (unsigned)i, (unsigned)smp.cpus[i].apic_id,
            (unsigned)smp.cpus[i].acpi_id,
            smp.cpus[i].is_bsp ? "BSP" : "AP");
    }
    return (ssize_t)((pos < cap) ? pos : (cap > 0 ? cap - 1 : 0));
}

static void register_proc_file(vfs_node_t *proc_dir, const char *name, vfs_proc_read_fn fn) {
    vfs_node_t *n = alloc_node(VFS_PROC, name, proc_dir);
    if (n) {
        n->proc_read = fn;
    }
}

static void seed_text_file(const char *path, const char *text) {
    vfs_create(path);
    vfs_write(path, text, kstrlen(text));
}

void vfs_init(void) {
    rex_spin_init(&g_vfs_lock);
    kmemset(g_nodes, 0, sizeof(g_nodes));
    g_boot_cycles = hal_read_cycles();

    g_root = alloc_node(VFS_DIR, "/", NULL);

    vfs_node_t *etc_dir  = alloc_node(VFS_DIR, "etc", g_root);
    vfs_node_t *proc_dir = alloc_node(VFS_DIR, "proc", g_root);
    vfs_node_t *home_dir = alloc_node(VFS_DIR, "home", g_root);
    vfs_node_t *alex_dir = alloc_node(VFS_DIR, "alex", home_dir);
    vfs_node_t *tmp_dir  = alloc_node(VFS_DIR, "tmp", g_root);
    vfs_node_t *disk_dir = alloc_node(VFS_DIR, "disk", g_root);
    REX_UNUSED(etc_dir);
    REX_UNUSED(alex_dir);
    REX_UNUSED(tmp_dir);
    REX_UNUSED(disk_dir);

    register_proc_file(proc_dir, "meminfo", proc_meminfo);
    register_proc_file(proc_dir, "sched",   proc_sched);
    register_proc_file(proc_dir, "uptime",  proc_uptime);
    register_proc_file(proc_dir, "cpuinfo", proc_cpuinfo);

    char os_rel[256];
    ksnprintf(os_rel, sizeof(os_rel),
        "NAME=\"RexOS\"\n"
        "VERSION=\"0.4.0\"\n"
        "KERNEL=\"rexkernel\"\n"
        "ARCH=\"%s\"\n"
        "DESKTOP=\"RexDE\"\n",
        hal_arch_name());
    seed_text_file("/etc/os-release", os_rel);
    seed_text_file("/etc/hostname", "rexos\n");

    seed_text_file("/home/alex/welcome.txt",
        "RexOS v0.4.0 on rexkernel\n"
        "--------------------------------------\n"
        "Windows 11-grade bare-metal multi-arch OS:\n"
        "  Targets: x86_64 + aarch64\n"
        "  Memory:  1 EB (2^60 B) sparse PMM + LA57 VMM\n"
        "  Display: 16K (15360x8640) 64-bit stride + DPI\n"
        "  Binaries: Native ELF64 loader & verifier\n"
        "  Clock:   CMOS RTC (x86_64) / PL031 (aarch64)\n"
        "  UI:      RexDE Acrylic compositor + 7 apps\n"
        "\n"
        "Type 'help' or 'date' in Terminal to explore.\n");

    seed_text_file("/home/alex/notes.txt",
        "Alex's RexOS Notes\n"
        "==================\n"
        "- Open File Explorer to browse /etc, /proc, /home/alex\n"
        "- Edit this note in Notepad and click Save to persist in VFS!\n"
        "- Try Settings to switch Dark/Light theme and Wallpapers.\n");

    seed_text_file("/home/alex/architecture.txt",
        "RexKernel Architecture Notes\n"
        "========================================\n"
        "1. Memory: 2-level bitmap PMM + 8-class slab\n"
        "   (16B..2048B), 64-byte cache-line aligned.\n"
        "2. Concurrency: Ticket spinlocks + Vyukov\n"
        "   MPSC & SPSC lock-free ring buffers.\n"
        "3. Scheduling: 64-level priority bitmap\n"
        "   with callee-saved GAS context switching.\n"
        "4. Graphics: Double-buffered 32-bit ARGB\n"
        "   framebuffer + RexDE compositor.\n");
}

vfs_node_t *vfs_resolve(const char *path) {
    rex_spin_lock(&g_vfs_lock);
    vfs_node_t *n = resolve_locked(path);
    rex_spin_unlock(&g_vfs_lock);
    return n;
}

vfs_node_t *vfs_mkdir(const char *path) {
    const char *rel = NULL;
    if (is_disk_path(path, &rel)) {
        return fat32_mkdir(rel) ? vfs_resolve("/disk") : NULL;
    }
    rex_spin_lock(&g_vfs_lock);
    vfs_node_t *existing = resolve_locked(path);
    if (existing) {
        rex_spin_unlock(&g_vfs_lock);
        return (existing->type == VFS_DIR) ? existing : NULL;
    }

    vfs_node_t *parent = NULL;
    char name[VFS_MAX_NAME];
    if (!split_parent_locked(path, &parent, name, sizeof(name))) {
        rex_spin_unlock(&g_vfs_lock);
        return NULL;
    }
    vfs_node_t *dir = alloc_node(VFS_DIR, name, parent);
    rex_spin_unlock(&g_vfs_lock);
    return dir;
}

vfs_node_t *vfs_create(const char *path) {
    const char *rel = NULL;
    if (is_disk_path(path, &rel)) {
        return (fat32_write(rel, "", 0) >= 0) ? vfs_resolve("/disk") : NULL;
    }
    rex_spin_lock(&g_vfs_lock);
    vfs_node_t *existing = resolve_locked(path);
    if (existing) {
        rex_spin_unlock(&g_vfs_lock);
        return (existing->type == VFS_FILE) ? existing : NULL;
    }

    vfs_node_t *parent = NULL;
    char name[VFS_MAX_NAME];
    if (!split_parent_locked(path, &parent, name, sizeof(name))) {
        rex_spin_unlock(&g_vfs_lock);
        return NULL;
    }
    vfs_node_t *f = alloc_node(VFS_FILE, name, parent);
    rex_spin_unlock(&g_vfs_lock);
    return f;
}

ssize_t vfs_write(const char *path, const void *buf, size_t len) {
    if (!path || (!buf && len > 0)) return -1;
    const char *rel = NULL;
    if (is_disk_path(path, &rel)) {
        return fat32_write(rel, buf, len);
    }
    if (len > VFS_MAX_FILE_DATA) len = VFS_MAX_FILE_DATA;

    rex_spin_lock(&g_vfs_lock);
    vfs_node_t *n = resolve_locked(path);
    if (!n) {
        vfs_node_t *parent = NULL;
        char name[VFS_MAX_NAME];
        if (!split_parent_locked(path, &parent, name, sizeof(name))) {
            rex_spin_unlock(&g_vfs_lock);
            return -1;
        }
        n = alloc_node(VFS_FILE, name, parent);
        if (!n) {
            rex_spin_unlock(&g_vfs_lock);
            return -1;
        }
    }
    if (n->type != VFS_FILE) {
        rex_spin_unlock(&g_vfs_lock);
        return -1;
    }

    if (!n->data && len > 0) {
        uintptr_t page = pmm_alloc_frame();
        if (page == 0) {
            rex_spin_unlock(&g_vfs_lock);
            return -1;
        }
        n->data     = (char *)page;
        n->capacity = REX_PAGE_SIZE;
    }

    if (len > 0) {
        kmemcpy(n->data, buf, len);
    }
    n->size = len;
    rex_spin_unlock(&g_vfs_lock);
    return (ssize_t)len;
}

ssize_t vfs_read(const char *path, void *buf, size_t len, size_t offset) {
    if (!path || !buf) return -1;
    const char *rel = NULL;
    if (is_disk_path(path, &rel)) {
        return fat32_read(rel, buf, len, offset);
    }

    rex_spin_lock(&g_vfs_lock);
    vfs_node_t *n = resolve_locked(path);
    if (!n || n->type == VFS_DIR) {
        rex_spin_unlock(&g_vfs_lock);
        return -1;
    }

    if (n->type == VFS_PROC) {
        vfs_proc_read_fn fn = n->proc_read;
        rex_spin_unlock(&g_vfs_lock);
        if (!fn) return 0;

        char tmp[1024];
        ssize_t total = fn(tmp, sizeof(tmp));
        if (total < 0) return -1;
        if (offset >= (size_t)total) return 0;
        size_t avail = (size_t)total - offset;
        size_t to_copy = (avail < len) ? avail : len;
        kmemcpy(buf, tmp + offset, to_copy);
        return (ssize_t)to_copy;
    }

    if (offset >= n->size || !n->data) {
        rex_spin_unlock(&g_vfs_lock);
        return 0;
    }
    size_t avail = n->size - offset;
    size_t to_copy = (avail < len) ? avail : len;
    kmemcpy(buf, n->data + offset, to_copy);
    rex_spin_unlock(&g_vfs_lock);
    return (ssize_t)to_copy;
}

bool vfs_unlink(const char *path) {
    const char *rel = NULL;
    if (is_disk_path(path, &rel)) {
        return fat32_unlink(rel);
    }
    rex_spin_lock(&g_vfs_lock);
    vfs_node_t *n = resolve_locked(path);
    if (!n || n == g_root || n->type == VFS_PROC) {
        rex_spin_unlock(&g_vfs_lock);
        return false;
    }
    if (n->type == VFS_DIR && n->first_child != NULL) {
        rex_spin_unlock(&g_vfs_lock);
        return false; /* non-empty dir */
    }

    /* Detach from parent's child list */
    vfs_node_t *p = n->parent;
    if (p) {
        vfs_node_t **pp = &p->first_child;
        while (*pp) {
            if (*pp == n) {
                *pp = n->next_sibling;
                break;
            }
            pp = &(*pp)->next_sibling;
        }
    }

    if (n->data) {
        pmm_free_frame((uintptr_t)n->data);
    }
    kmemset(n, 0, sizeof(*n));
    rex_spin_unlock(&g_vfs_lock);
    return true;
}

int vfs_readdir(const char *path, vfs_dirent_t *out, size_t max_entries) {
    if (!path || !out) return -1;
    const char *rel = NULL;
    if (is_disk_path(path, &rel)) {
        return fat32_readdir(rel, out, max_entries);
    }
    rex_spin_lock(&g_vfs_lock);
    vfs_node_t *dir = resolve_locked(path);
    if (!dir || dir->type != VFS_DIR) {
        rex_spin_unlock(&g_vfs_lock);
        return -1;
    }

    int count = 0;
    for (vfs_node_t *c = dir->first_child; c != NULL && (size_t)count < max_entries; c = c->next_sibling) {
        kstrncpy(out[count].name, c->name, VFS_MAX_NAME - 1);
        out[count].name[VFS_MAX_NAME - 1] = '\0';
        out[count].type = c->type;
        out[count].size = c->size;
        count++;
    }
    rex_spin_unlock(&g_vfs_lock);
    return count;
}

bool vfs_stat(const char *path, vfs_stat_info_t *out) {
    if (!path || !out) return false;
    const char *rel = NULL;
    if (is_disk_path(path, &rel)) {
        return fat32_stat(rel, out);
    }
    rex_spin_lock(&g_vfs_lock);
    vfs_node_t *n = resolve_locked(path);
    if (!n) {
        rex_spin_unlock(&g_vfs_lock);
        return false;
    }
    out->id   = n->id;
    out->type = n->type;
    out->size = n->size;
    size_t cc = 0;
    for (vfs_node_t *c = n->first_child; c != NULL; c = c->next_sibling) cc++;
    out->child_count = cc;
    rex_spin_unlock(&g_vfs_lock);
    return true;
}
