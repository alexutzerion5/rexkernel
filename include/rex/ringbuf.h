#pragma once

#include <rex/types.h>

#define RINGBUF_DEFAULT_CAP 1024U /* must be power of two */

/* Lock-free Single-Producer Single-Consumer ring buffer (64B padded) */
typedef struct spsc_ring {
    REX_CACHE_ALIGNED uint64_t head; /* written by producer */
    REX_CACHE_ALIGNED uint64_t tail; /* written by consumer */
    uint64_t mask;
    uint64_t *slots;
} spsc_ring_t;

bool spsc_init(spsc_ring_t *rb, uint64_t *backing, size_t capacity_pow2);
bool spsc_push(spsc_ring_t *rb, uint64_t value);
bool spsc_pop(spsc_ring_t *rb, uint64_t *out_value);
size_t spsc_len(const spsc_ring_t *rb);

/* Lock-free Multi-Producer Single-Consumer bounded ring buffer (Vyukov) */
typedef struct mpsc_slot {
    uint64_t seq;
    uint64_t data;
} mpsc_slot_t;

typedef struct mpsc_ring {
    REX_CACHE_ALIGNED uint64_t enqueue_pos;
    REX_CACHE_ALIGNED uint64_t dequeue_pos;
    uint64_t mask;
    mpsc_slot_t *slots;
} mpsc_ring_t;

bool mpsc_init(mpsc_ring_t *rb, mpsc_slot_t *backing, size_t capacity_pow2);
bool mpsc_push(mpsc_ring_t *rb, uint64_t value);
bool mpsc_pop(mpsc_ring_t *rb, uint64_t *out_value);
