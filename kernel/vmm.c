#include <rex/vmm.h>

bool vmm_space_create(vmm_space_t *space) {
    if (!space) return false;
    uintptr_t root = hal_mmu_create_space();
    if (root == 0) return false;
    space->root_phys = root;
    return true;
}

bool vmm_map_page(vmm_space_t *space, uintptr_t virt, uintptr_t phys, uint64_t flags) {
    if (!space || space->root_phys == 0) return false;
    bool ok = hal_mmu_map(space->root_phys, virt, phys, flags);
    if (ok) {
        hal_mmu_flush_tlb(virt);
    }
    return ok;
}

bool vmm_unmap_page(vmm_space_t *space, uintptr_t virt) {
    if (!space || space->root_phys == 0) return false;
    bool ok = hal_mmu_unmap(space->root_phys, virt);
    if (ok) {
        hal_mmu_flush_tlb(virt);
    }
    return ok;
}

bool vmm_translate(const vmm_space_t *space, uintptr_t virt, uintptr_t *out_phys, uint64_t *out_flags) {
    if (!space || space->root_phys == 0) return false;
    return hal_mmu_translate(space->root_phys, virt, out_phys, out_flags);
}
