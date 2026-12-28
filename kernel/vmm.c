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

void vmm_get_caps(vmm_caps_t *out) {
    if (!out) return;
    out->phys_bits        = VMM_PHYS_BITS;
    out->paging_levels    = VMM_LEVELS_LA57;
    out->max_ram_bytes    = VMM_MAX_PHYS_ADDR;
    out->supports_2m_huge = true;
    out->supports_1g_huge = true;
    out->supports_la57    = true;
}

bool vmm_va_indices_5lvl(uint64_t va, uint16_t out_idx[5]) {
    if (!out_idx) return false;
    out_idx[0] = (uint16_t)((va >> 48) & 0x1FFULL); /* PML5 */
    out_idx[1] = (uint16_t)((va >> 39) & 0x1FFULL); /* PML4 */
    out_idx[2] = (uint16_t)((va >> 30) & 0x1FFULL); /* PDPT */
    out_idx[3] = (uint16_t)((va >> 21) & 0x1FFULL); /* PD   */
    out_idx[4] = (uint16_t)((va >> 12) & 0x1FFULL); /* PT   */
    return true;
}
