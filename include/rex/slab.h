#pragma once

#include <rex/types.h>

#define SLAB_NUM_CLASSES 8
#define SLAB_MIN_SIZE    16UL
#define SLAB_MAX_SIZE    2048UL

typedef struct slab_stats {
    size_t active_objects;
    size_t total_allocs;
    size_t total_frees;
    size_t pages_allocated;
} slab_stats_t;

typedef struct slab_class_stats {
    size_t obj_size;
    size_t active_objects;
    size_t total_allocs;
    size_t total_frees;
    size_t pages_allocated;
} slab_class_stats_t;

void  slab_init(void);
void *slab_alloc(size_t size);
void  slab_free(void *ptr);
void  slab_get_stats(slab_stats_t *out);
bool  slab_get_class_stats(int cls, slab_class_stats_t *out);
