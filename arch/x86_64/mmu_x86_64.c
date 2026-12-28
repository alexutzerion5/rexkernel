#include <rex/hal.h>
#include <rex/pmm.h>
#include <rex/types.h>

/* x86_64 4-level paging bits */
#define X86_PTE_P    (1ULL << 0)
#define X86_PTE_W    (1ULL << 1)
#define X86_PTE_U    (1ULL << 2)
#define X86_PTE_PCD  (1ULL << 4)
#define X86_PTE_NX   (1ULL << 63)
#define X86_ADDR_MASK 0x000FFFFFFFFFF000ULL

static uintptr_t alloc_zero_table(void) {
    uintptr_t frame = pmm_alloc_frame();
    if (frame != 0) {
        kmemset((void *)frame, 0, REX_PAGE_SIZE);
    }
    return frame;
}

uintptr_t hal_mmu_create_space(void) {
    return alloc_zero_table();
}

static uint64_t *walk_table(uintptr_t root_phys, uintptr_t virt, bool create) {
    uint64_t *tbl = (uint64_t *)root_phys;
    const unsigned shifts[3] = {39, 30, 21};

    for (int level = 0; level < 3; level++) {
        size_t idx = (virt >> shifts[level]) & 0x1FFUL;
        uint64_t entry = tbl[idx];
        if ((entry & X86_PTE_P) == 0) {
            if (!create) return NULL;
            uintptr_t next = alloc_zero_table();
            if (next == 0) return NULL;
            entry = (uint64_t)next | X86_PTE_P | X86_PTE_W | X86_PTE_U;
            tbl[idx] = entry;
        }
        tbl = (uint64_t *)(uintptr_t)(entry & X86_ADDR_MASK);
    }

    size_t pt_idx = (virt >> 12) & 0x1FFUL;
    return &tbl[pt_idx];
}

bool hal_mmu_map(uintptr_t root_phys, uintptr_t virt, uintptr_t phys, uint64_t flags) {
    if ((virt & 0xFFFUL) != 0 || (phys & 0xFFFUL) != 0) return false;
    uint64_t *pte = walk_table(root_phys, virt, true);
    if (!pte) return false;

    uint64_t val = (uint64_t)(phys & X86_ADDR_MASK) | X86_PTE_P;
    if (flags & HAL_PTE_WRITE)  val |= X86_PTE_W;
    if (flags & HAL_PTE_USER)   val |= X86_PTE_U;
    if (flags & HAL_PTE_DEVICE) val |= X86_PTE_PCD;
    if (!(flags & HAL_PTE_EXEC)) val |= X86_PTE_NX;

    *pte = val;
    return true;
}

bool hal_mmu_unmap(uintptr_t root_phys, uintptr_t virt) {
    if ((virt & 0xFFFUL) != 0) return false;
    uint64_t *pte = walk_table(root_phys, virt, false);
    if (!pte || (*pte & X86_PTE_P) == 0) return false;
    *pte = 0;
    return true;
}

bool hal_mmu_translate(uintptr_t root_phys, uintptr_t virt, uintptr_t *out_phys, uint64_t *out_flags) {
    uint64_t *pte = walk_table(root_phys, virt, false);
    if (!pte || (*pte & X86_PTE_P) == 0) return false;
    uint64_t val = *pte;
    if (out_phys) {
        *out_phys = (uintptr_t)(val & X86_ADDR_MASK) | (virt & 0xFFFUL);
    }
    if (out_flags) {
        uint64_t f = HAL_PTE_PRESENT;
        if (val & X86_PTE_W)   f |= HAL_PTE_WRITE;
        if (val & X86_PTE_U)   f |= HAL_PTE_USER;
        if (val & X86_PTE_PCD) f |= HAL_PTE_DEVICE;
        if (!(val & X86_PTE_NX)) f |= HAL_PTE_EXEC;
        *out_flags = f;
    }
    return true;
}

void hal_mmu_flush_tlb(uintptr_t virt) {
    __asm__ volatile("invlpg (%0)" :: "r"(virt) : "memory");
}
