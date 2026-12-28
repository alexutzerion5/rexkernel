#include <rex/pmm.h>
#include <rex/sync.h>

/*
 * O(1) 2-level hierarchical bitmap physical frame allocator.
 * L0 has 64 bits; each bit summarizes one 64-bit L1 word -> 4096 frames = 16 MiB.
 * A bit = 1 means FREE, bit = 0 means USED.
 * Allocation is two ctz64 instructions + two bit flips (strictly O(1), no scans).
 */
#define PMM_L1_WORDS  64U
#define PMM_MAX_FRAMES (PMM_L1_WORDS * 64U)

typedef struct REX_CACHE_ALIGNED pmm_state {
    rex_spinlock_t lock;
    uintptr_t      base_phys;
    size_t         total_frames;
    size_t         free_frames;
    uint64_t       l0_summary;
    uint64_t       l1_bitmap[PMM_L1_WORDS];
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

    g_pmm.base_phys    = aligned_start;
    g_pmm.total_frames = frames;
    g_pmm.free_frames  = frames;
    g_pmm.l0_summary   = 0;

    for (size_t i = 0; i < PMM_L1_WORDS; i++) {
        g_pmm.l1_bitmap[i] = 0;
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
        /* Double-free detected */
        rex_spin_unlock(&g_pmm.lock);
        return false;
    }
    g_pmm.l1_bitmap[w] |= mask;
    g_pmm.l0_summary |= (1ULL << w);
    g_pmm.free_frames++;
    rex_spin_unlock(&g_pmm.lock);
    return true;
}

void pmm_get_stats(pmm_stats_t *out) {
    rex_spin_lock(&g_pmm.lock);
    out->base_phys    = g_pmm.base_phys;
    out->total_frames = g_pmm.total_frames;
    out->free_frames  = g_pmm.free_frames;
    out->used_frames  = g_pmm.total_frames - g_pmm.free_frames;
    rex_spin_unlock(&g_pmm.lock);
}
