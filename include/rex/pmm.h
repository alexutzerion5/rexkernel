#pragma once

#include <rex/types.h>

/* 1 EB (2^60 bytes = 1024 PB) sparse physical address space support */
#define PMM_MAX_PHYS_BITS   60U
#define PMM_MAX_PHYS_BYTES  (1ULL << 60)
#define PMM_PAGE_4K         (4096ULL)
#define PMM_PAGE_2M         (2ULL * 1024ULL * 1024ULL)
#define PMM_PAGE_1G         (1024ULL * 1024ULL * 1024ULL)
#define PMM_MAX_ZONES       64U

#define PMM_ZONE_NORMAL     (1U << 0)
#define PMM_ZONE_HUGE_2M    (1U << 1)
#define PMM_ZONE_HUGE_1G    (1U << 2)
#define PMM_ZONE_SPARSE     (1U << 3)

typedef struct pmm_zone {
    uint64_t base_phys;
    uint64_t length_bytes;
    uint64_t page_size;
    uint64_t total_pages;
    uint64_t free_pages;
    uint64_t next_alloc_idx;
    uint32_t flags;
    bool     active;
} pmm_zone_t;

typedef struct pmm_stats {
    uintptr_t base_phys;
    size_t    total_frames;
    size_t    free_frames;
    size_t    used_frames;
    uint64_t  max_addressable_bytes;
    uint64_t  registered_zone_bytes;
    size_t    zone_count;
} pmm_stats_t;

void              pmm_init(uintptr_t pool_start, size_t pool_bytes);
uintptr_t         pmm_alloc_frame(void);
bool              pmm_free_frame(uintptr_t phys_addr);
void              pmm_get_stats(pmm_stats_t *out);

/* Sparse multi-zone 60-bit / 1 EB PMM API */
int               pmm_register_zone(uint64_t base_phys, uint64_t length_bytes,
                                    uint64_t page_size, uint32_t flags);
const pmm_zone_t *pmm_find_zone(uint64_t phys_addr);
bool              pmm_alloc_huge(int zone_id, uint64_t *out_phys);
bool              pmm_free_huge(int zone_id, uint64_t phys_addr);
size_t            pmm_zone_count(void);
const pmm_zone_t *pmm_get_zone(size_t idx);
uint64_t          pmm_total_addressable_bytes(void);
uint64_t          pmm_total_registered_bytes(void);
