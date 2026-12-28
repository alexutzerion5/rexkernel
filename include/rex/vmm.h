#pragma once

#include <rex/types.h>
#include <rex/hal.h>

typedef struct vmm_space {
    uintptr_t root_phys;
} vmm_space_t;

bool vmm_space_create(vmm_space_t *space);
bool vmm_map_page(vmm_space_t *space, uintptr_t virt, uintptr_t phys, uint64_t flags);
bool vmm_unmap_page(vmm_space_t *space, uintptr_t virt);
bool vmm_translate(const vmm_space_t *space, uintptr_t virt, uintptr_t *out_phys, uint64_t *out_flags);
