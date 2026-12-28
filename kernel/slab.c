#include <rex/slab.h>
#include <rex/pmm.h>
#include <rex/sync.h>

/*
 * Cache-line-aligned per-size-class slab/magazine allocator.
 * Size classes: 16, 32, 64, 128, 256, 512, 1024, 2048 bytes.
 * Each 4 KiB slab page carries a 64-byte header at offset 0 so slab_free(ptr)
 * finds its owning cache in O(1) via (ptr & REX_PAGE_MASK) without a lookup table.
 * Objects start at offset 64, guaranteeing 64-byte alignment for >=64B classes
 * and natural power-of-2 alignment for 16B and 32B classes.
 */

#define SLAB_MAGIC 0x524558534C414231ULL /* "REXSLAB1" */

typedef struct slab_obj_node {
    struct slab_obj_node *next;
} slab_obj_node_t;

typedef struct REX_CACHE_ALIGNED slab_page_hdr {
    uint64_t magic;
    uint32_t class_idx;
    uint32_t obj_size;
    uint64_t _pad[6];
} slab_page_hdr_t;

_Static_assert(sizeof(slab_page_hdr_t) == 64, "slab_page_hdr_t must be 64 bytes");

typedef struct REX_CACHE_ALIGNED slab_cache {
    rex_spinlock_t   lock;
    slab_obj_node_t *freelist;
    size_t           obj_size;
    size_t           active_objs;
    size_t           total_allocs;
    size_t           total_frees;
    size_t           pages;
} slab_cache_t;

static slab_cache_t g_caches[SLAB_NUM_CLASSES];

static inline int size_to_class(size_t size) {
    if (size <= 16)   return 0;
    if (size <= 32)   return 1;
    if (size <= 64)   return 2;
    if (size <= 128)  return 3;
    if (size <= 256)  return 4;
    if (size <= 512)  return 5;
    if (size <= 1024) return 6;
    if (size <= 2048) return 7;
    return -1;
}

void slab_init(void) {
    for (int i = 0; i < SLAB_NUM_CLASSES; i++) {
        rex_spin_init(&g_caches[i].lock);
        g_caches[i].freelist     = NULL;
        g_caches[i].obj_size     = SLAB_MIN_SIZE << i;
        g_caches[i].active_objs  = 0;
        g_caches[i].total_allocs = 0;
        g_caches[i].total_frees  = 0;
        g_caches[i].pages        = 0;
    }
}

static bool slab_refill_locked(int cls) {
    uintptr_t page = pmm_alloc_frame();
    if (REX_UNLIKELY(page == 0)) {
        return false;
    }

    slab_cache_t *c = &g_caches[cls];
    slab_page_hdr_t *hdr = (slab_page_hdr_t *)page;
    hdr->magic     = SLAB_MAGIC;
    hdr->class_idx = (uint32_t)cls;
    hdr->obj_size  = (uint32_t)c->obj_size;

    size_t step = c->obj_size;
    /* Objects begin at page + 64 (or page + step if step > 64 for strict alignment) */
    size_t start_off = (step > sizeof(slab_page_hdr_t)) ? step : sizeof(slab_page_hdr_t);
    /* For 2048B class, 1 object fits at offset 2048 (header is at offset 0). */
    for (size_t off = start_off; off + step <= REX_PAGE_SIZE; off += step) {
        slab_obj_node_t *node = (slab_obj_node_t *)(page + off);
        node->next = c->freelist;
        c->freelist = node;
    }

    c->pages++;
    return c->freelist != NULL;
}

void *slab_alloc(size_t size) {
    int cls = size_to_class(size);
    if (REX_UNLIKELY(cls < 0)) {
        return NULL;
    }

    slab_cache_t *c = &g_caches[cls];
    rex_spin_lock(&c->lock);
    if (REX_UNLIKELY(c->freelist == NULL)) {
        if (!slab_refill_locked(cls)) {
            rex_spin_unlock(&c->lock);
            return NULL;
        }
    }

    slab_obj_node_t *obj = c->freelist;
    c->freelist = obj->next;
    c->active_objs++;
    c->total_allocs++;
    rex_spin_unlock(&c->lock);
    return (void *)obj;
}

void slab_free(void *ptr) {
    if (REX_UNLIKELY(ptr == NULL)) {
        return;
    }
    uintptr_t page = (uintptr_t)ptr & REX_PAGE_MASK;
    slab_page_hdr_t *hdr = (slab_page_hdr_t *)page;
    if (REX_UNLIKELY(hdr->magic != SLAB_MAGIC || hdr->class_idx >= SLAB_NUM_CLASSES)) {
        return;
    }

    slab_cache_t *c = &g_caches[hdr->class_idx];
    rex_spin_lock(&c->lock);
    slab_obj_node_t *node = (slab_obj_node_t *)ptr;
    node->next = c->freelist;
    c->freelist = node;
    c->active_objs--;
    c->total_frees++;
    rex_spin_unlock(&c->lock);
}

void slab_get_stats(slab_stats_t *out) {
    out->active_objects  = 0;
    out->total_allocs    = 0;
    out->total_frees     = 0;
    out->pages_allocated = 0;
    for (int i = 0; i < SLAB_NUM_CLASSES; i++) {
        rex_spin_lock(&g_caches[i].lock);
        out->active_objects  += g_caches[i].active_objs;
        out->total_allocs    += g_caches[i].total_allocs;
        out->total_frees     += g_caches[i].total_frees;
        out->pages_allocated += g_caches[i].pages;
        rex_spin_unlock(&g_caches[i].lock);
    }
}

bool slab_get_class_stats(int cls, slab_class_stats_t *out) {
    if (cls < 0 || cls >= SLAB_NUM_CLASSES || !out) {
        return false;
    }
    slab_cache_t *c = &g_caches[cls];
    rex_spin_lock(&c->lock);
    out->obj_size        = c->obj_size;
    out->active_objects  = c->active_objs;
    out->total_allocs    = c->total_allocs;
    out->total_frees     = c->total_frees;
    out->pages_allocated = c->pages;
    rex_spin_unlock(&c->lock);
    return true;
}
