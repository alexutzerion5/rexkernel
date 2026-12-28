#pragma once

#include <rex/types.h>

typedef struct pmm_stats {
    uintptr_t base_phys;
    size_t    total_frames;
    size_t    free_frames;
    size_t    used_frames;
} pmm_stats_t;

void      pmm_init(uintptr_t pool_start, size_t pool_bytes);
uintptr_t pmm_alloc_frame(void);
bool      pmm_free_frame(uintptr_t phys_addr);
void      pmm_get_stats(pmm_stats_t *out);
