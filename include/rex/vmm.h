#pragma once

#include <rex/types.h>
#include <rex/hal.h>

#define VMM_PHYS_BITS      60U
#define VMM_MAX_PHYS_ADDR  (1ULL << 60)
#define VMM_LEVELS_LA57    5U

typedef struct vmm_caps {
    uint8_t  phys_bits;
    uint8_t  paging_levels;
    uint64_t max_ram_bytes;
    bool     supports_2m_huge;
    bool     supports_1g_huge;
    bool     supports_la57;
} vmm_caps_t;

typedef struct vmm_space {
    uintptr_t root_phys;
} vmm_space_t;

bool vmm_space_create(vmm_space_t *space);
bool vmm_map_page(vmm_space_t *space, uintptr_t virt, uintptr_t phys, uint64_t flags);
bool vmm_unmap_page(vmm_space_t *space, uintptr_t virt);
bool vmm_translate(const vmm_space_t *space, uintptr_t virt, uintptr_t *out_phys, uint64_t *out_flags);
void vmm_get_caps(vmm_caps_t *out);
bool vmm_va_indices_5lvl(uint64_t va, uint16_t out_idx[5]);
