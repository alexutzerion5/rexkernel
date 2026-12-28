#include <rex/pmm.h>
#include <rex/sync.h>

/*
 * O(1) 2-level hierarchical bitmap physical frame allocator (boot pool)
 * + Sparse 60-bit / 1 EB (2^60 bytes) multi-zone manager with 4K/2M/1G huge pages.
 */
#define PMM_L1_WORDS   64U
#define PMM_MAX_FRAMES (PMM_L1_WORDS * 64U)

typedef struct REX_CACHE_ALIGNED pmm_state {
    rex_spinlock_t lock;
    uintptr_t      base_phys;
    size_t         total_frames;
    size_t         free_frames;
    uint64_t       l0_summary;
    uint64_t       l1_bitmap[PMM_L1_WORDS];
    pmm_zone_t     zones[PMM_MAX_ZONES];
    size_t         zone_count;
    uint64_t       registered_bytes;
} pmm_state_t;

static pmm_state_t g_pmm;

void pmm_init(uintptr_t pool_start, size_t pool_bytes) {
    rex_spin_init(&g_pmm.lock);
    uintptr_t aligned_start = REX_ALIGN_UP(pool_start, REX_PAGE_SIZE);
    size_t lost = (size_t)(aligned_start - pool_start);
    size_t usable = (pool_bytes > lost) ? (pool_bytes - lost) : 0;
    size_t frames = usable >> REX_PAGE_SHIFT;
    if (frames > PMM_MAX_FRAMES) {
        frames = PMM_MAX_FRAMES;
    }

    g_pmm.base_phys        = aligned_start;
    g_pmm.total_frames     = frames;
    g_pmm.free_frames      = frames;
    g_pmm.l0_summary       = 0;
    g_pmm.zone_count       = 0;
    g_pmm.registered_bytes = 0;

    for (size_t i = 0; i < PMM_L1_WORDS; i++) {
        g_pmm.l1_bitmap[i] = 0;
    }
    for (size_t z = 0; z < PMM_MAX_ZONES; z++) {
        kmemset(&g_pmm.zones[z], 0, sizeof(g_pmm.zones[z]));
    }

    size_t full_words = frames / 64U;
    size_t rem_bits   = frames % 64U;

    for (size_t w = 0; w < full_words; w++) {
        g_pmm.l1_bitmap[w] = ~0ULL;
        g_pmm.l0_summary |= (1ULL << w);
    }
    if (rem_bits > 0 && full_words < PMM_L1_WORDS) {
        g_pmm.l1_bitmap[full_words] = (1ULL << rem_bits) - 1ULL;
        g_pmm.l0_summary |= (1ULL << full_words);
    }

    /* Register the active boot pool as Zone 0 */
    if (frames > 0) {
        pmm_register_zone((uint64_t)aligned_start, (uint64_t)frames * PMM_PAGE_4K,
                          PMM_PAGE_4K, PMM_ZONE_NORMAL);
    }
}

uintptr_t pmm_alloc_frame(void) {
    rex_spin_lock(&g_pmm.lock);
    uint64_t l0 = g_pmm.l0_summary;
    if (REX_UNLIKELY(l0 == 0)) {
        rex_spin_unlock(&g_pmm.lock);
        return 0;
    }

    int w = rex_ctz64(l0);
    uint64_t l1 = g_pmm.l1_bitmap[w];
    int b = rex_ctz64(l1);

    uint64_t new_l1 = l1 & ~(1ULL << b);
    g_pmm.l1_bitmap[w] = new_l1;
    if (new_l1 == 0) {
        g_pmm.l0_summary &= ~(1ULL << w);
    }
    g_pmm.free_frames--;
    if (g_pmm.zone_count > 0 && g_pmm.zones[0].free_pages > 0) {
        g_pmm.zones[0].free_pages--;
    }

    size_t idx = ((size_t)w << 6) | (size_t)b;
    uintptr_t phys = g_pmm.base_phys + (idx << REX_PAGE_SHIFT);
    rex_spin_unlock(&g_pmm.lock);
    return phys;
}

bool pmm_free_frame(uintptr_t phys_addr) {
    if (REX_UNLIKELY((phys_addr & (REX_PAGE_SIZE - 1UL)) != 0)) {
        return false;
    }
    if (REX_UNLIKELY(phys_addr < g_pmm.base_phys)) {
        return false;
    }
    size_t idx = (size_t)((phys_addr - g_pmm.base_phys) >> REX_PAGE_SHIFT);
    if (REX_UNLIKELY(idx >= g_pmm.total_frames)) {
        return false;
    }

    size_t w = idx >> 6;
    size_t b = idx & 63U;
    uint64_t mask = 1ULL << b;

    rex_spin_lock(&g_pmm.lock);
    if (REX_UNLIKELY((g_pmm.l1_bitmap[w] & mask) != 0)) {
        rex_spin_unlock(&g_pmm.lock);
        return false;
    }
    g_pmm.l1_bitmap[w] |= mask;
    g_pmm.l0_summary |= (1ULL << w);
    g_pmm.free_frames++;
    if (g_pmm.zone_count > 0 && g_pmm.zones[0].free_pages < g_pmm.zones[0].total_pages) {
        g_pmm.zones[0].free_pages++;
    }
    rex_spin_unlock(&g_pmm.lock);
    return true;
}

int pmm_register_zone(uint64_t base_phys, uint64_t length_bytes,
                      uint64_t page_size, uint32_t flags) {
    if (page_size != PMM_PAGE_4K && page_size != PMM_PAGE_2M && page_size != PMM_PAGE_1G) {
        return -1;
    }
    if (length_bytes == 0 || (base_phys & (page_size - 1ULL)) != 0 ||
        (length_bytes & (page_size - 1ULL)) != 0) {
        return -1;
    }
    if (base_phys >= PMM_MAX_PHYS_BYTES || length_bytes > PMM_MAX_PHYS_BYTES - base_phys) {
        return -1;
    }

    rex_spin_lock(&g_pmm.lock);
    if (g_pmm.zone_count >= PMM_MAX_ZONES) {
        rex_spin_unlock(&g_pmm.lock);
        return -1;
    }

    uint64_t end_phys = base_phys + length_bytes;
    for (size_t i = 0; i < g_pmm.zone_count; i++) {
        const pmm_zone_t *z = &g_pmm.zones[i];
        if (!z->active) continue;
        uint64_t z_end = z->base_phys + z->length_bytes;
        if (base_phys < z_end && end_phys > z->base_phys) {
            rex_spin_unlock(&g_pmm.lock);
            return -1; /* overlap */
        }
    }

    int id = (int)g_pmm.zone_count++;
    pmm_zone_t *nz   = &g_pmm.zones[id];
    nz->base_phys      = base_phys;
    nz->length_bytes   = length_bytes;
    nz->page_size      = page_size;
    nz->total_pages    = length_bytes / page_size;
    nz->free_pages     = nz->total_pages;
    nz->next_alloc_idx = 0;
    nz->flags          = flags;
    nz->active         = true;
    g_pmm.registered_bytes += length_bytes;
    rex_spin_unlock(&g_pmm.lock);
    return id;
}

const pmm_zone_t *pmm_find_zone(uint64_t phys_addr) {
    if (phys_addr >= PMM_MAX_PHYS_BYTES) return NULL;
    for (size_t i = 0; i < g_pmm.zone_count; i++) {
        const pmm_zone_t *z = &g_pmm.zones[i];
        if (!z->active) continue;
        if (phys_addr >= z->base_phys && (phys_addr - z->base_phys) < z->length_bytes) {
            return z;
        }
    }
    return NULL;
}

bool pmm_alloc_huge(int zone_id, uint64_t *out_phys) {
    if (zone_id < 0 || (size_t)zone_id >= g_pmm.zone_count || !out_phys) return false;
    rex_spin_lock(&g_pmm.lock);
    pmm_zone_t *z = &g_pmm.zones[zone_id];
    if (!z->active || z->free_pages == 0 || z->next_alloc_idx >= z->total_pages) {
        rex_spin_unlock(&g_pmm.lock);
        return false;
    }
    uint64_t phys = z->base_phys + z->next_alloc_idx * z->page_size;
    z->next_alloc_idx++;
    z->free_pages--;
    *out_phys = phys;
    rex_spin_unlock(&g_pmm.lock);
    return true;
}

bool pmm_free_huge(int zone_id, uint64_t phys_addr) {
    if (zone_id < 0 || (size_t)zone_id >= g_pmm.zone_count) return false;
    rex_spin_lock(&g_pmm.lock);
    pmm_zone_t *z = &g_pmm.zones[zone_id];
    if (!z->active || phys_addr < z->base_phys) {
        rex_spin_unlock(&g_pmm.lock);
        return false;
    }
    uint64_t off = phys_addr - z->base_phys;
    if (off >= z->length_bytes || (off & (z->page_size - 1ULL)) != 0) {
        rex_spin_unlock(&g_pmm.lock);
        return false;
    }
    if (z->free_pages >= z->total_pages) {
        rex_spin_unlock(&g_pmm.lock);
        return false;
    }
    z->free_pages++;
    if (z->next_alloc_idx > 0 && (off / z->page_size) == z->next_alloc_idx - 1ULL) {
        z->next_alloc_idx--;
    }
    rex_spin_unlock(&g_pmm.lock);
    return true;
}

size_t pmm_zone_count(void) {
    return g_pmm.zone_count;
}

const pmm_zone_t *pmm_get_zone(size_t idx) {
    if (idx >= g_pmm.zone_count) return NULL;
    return &g_pmm.zones[idx];
}

uint64_t pmm_total_addressable_bytes(void) {
    return PMM_MAX_PHYS_BYTES;
}

uint64_t pmm_total_registered_bytes(void) {
    return g_pmm.registered_bytes;
}

void pmm_get_stats(pmm_stats_t *out) {
    rex_spin_lock(&g_pmm.lock);
    out->base_phys             = g_pmm.base_phys;
    out->total_frames          = g_pmm.total_frames;
    out->free_frames           = g_pmm.free_frames;
    out->used_frames           = g_pmm.total_frames - g_pmm.free_frames;
    out->max_addressable_bytes = PMM_MAX_PHYS_BYTES;
    out->registered_zone_bytes = g_pmm.registered_bytes;
    out->zone_count            = g_pmm.zone_count;
    rex_spin_unlock(&g_pmm.lock);
}
