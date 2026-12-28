#include <rex/hal.h>
#include <rex/pmm.h>
#include <rex/types.h>

/* AArch64 4-level 4KB granule translation table descriptors */
#define A64_DESC_VALID   (1ULL << 0)
#define A64_DESC_TABLE   (3ULL << 0) /* L0..L2 table descriptor */
#define A64_DESC_PAGE    (3ULL << 0) /* L3 page descriptor */
#define A64_PTE_AF       (1ULL << 10)
#define A64_PTE_SH_INNER (3ULL << 8)
#define A64_PTE_AP_USER  (1ULL << 6)
#define A64_PTE_AP_RO    (1ULL << 7)
#define A64_PTE_ATTR_DEV (1ULL << 2)
#define A64_PTE_PXN      (1ULL << 53)
#define A64_PTE_UXN      (1ULL << 54)
#define A64_ADDR_MASK    0x0000FFFFFFFFF000ULL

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
        if ((entry & A64_DESC_VALID) == 0) {
            if (!create) return NULL;
            uintptr_t next = alloc_zero_table();
            if (next == 0) return NULL;
            entry = (uint64_t)next | A64_DESC_TABLE;
            tbl[idx] = entry;
        }
        tbl = (uint64_t *)(uintptr_t)(entry & A64_ADDR_MASK);
    }

    size_t l3_idx = (virt >> 12) & 0x1FFUL;
    return &tbl[l3_idx];
}

bool hal_mmu_map(uintptr_t root_phys, uintptr_t virt, uintptr_t phys, uint64_t flags) {
    if ((virt & 0xFFFUL) != 0 || (phys & 0xFFFUL) != 0) return false;
    uint64_t *pte = walk_table(root_phys, virt, true);
    if (!pte) return false;

    uint64_t val = (uint64_t)(phys & A64_ADDR_MASK) | A64_DESC_PAGE | A64_PTE_AF | A64_PTE_SH_INNER;
    if (!(flags & HAL_PTE_WRITE)) val |= A64_PTE_AP_RO;
    if (flags & HAL_PTE_USER)     val |= A64_PTE_AP_USER;
    if (flags & HAL_PTE_DEVICE)   val |= A64_PTE_ATTR_DEV;
    if (!(flags & HAL_PTE_EXEC))  val |= (A64_PTE_PXN | A64_PTE_UXN);

    *pte = val;
    return true;
}

bool hal_mmu_unmap(uintptr_t root_phys, uintptr_t virt) {
    if ((virt & 0xFFFUL) != 0) return false;
    uint64_t *pte = walk_table(root_phys, virt, false);
    if (!pte || (*pte & A64_DESC_VALID) == 0) return false;
    *pte = 0;
    return true;
}

bool hal_mmu_translate(uintptr_t root_phys, uintptr_t virt, uintptr_t *out_phys, uint64_t *out_flags) {
    uint64_t *pte = walk_table(root_phys, virt, false);
    if (!pte || (*pte & A64_DESC_VALID) == 0) return false;
    uint64_t val = *pte;
    if (out_phys) {
        *out_phys = (uintptr_t)(val & A64_ADDR_MASK) | (virt & 0xFFFUL);
    }
    if (out_flags) {
        uint64_t f = HAL_PTE_PRESENT;
        if (!(val & A64_PTE_AP_RO))  f |= HAL_PTE_WRITE;
        if (val & A64_PTE_AP_USER)   f |= HAL_PTE_USER;
        if (val & A64_PTE_ATTR_DEV)  f |= HAL_PTE_DEVICE;
        if (!(val & A64_PTE_PXN))    f |= HAL_PTE_EXEC;
        *out_flags = f;
    }
    return true;
}

void hal_mmu_flush_tlb(uintptr_t virt) {
    uint64_t page = (uint64_t)(virt >> 12);
    __asm__ volatile(
        "dsb ishst\n"
        "tlbi vaae1is, %0\n"
        "dsb ish\n"
        "isb"
        :: "r"(page) : "memory"
    );
}
