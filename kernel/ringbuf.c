#include <rex/ringbuf.h>
#include <rex/hal.h>

static inline bool is_pow2(size_t n) {
    return n >= 2 && (n & (n - 1)) == 0;
}

bool spsc_init(spsc_ring_t *rb, uint64_t *backing, size_t capacity_pow2) {
    if (!rb || !backing || !is_pow2(capacity_pow2)) {
        return false;
    }
    __atomic_store_n(&rb->head, 0, __ATOMIC_RELAXED);
    __atomic_store_n(&rb->tail, 0, __ATOMIC_RELAXED);
    rb->mask  = (uint64_t)(capacity_pow2 - 1);
    rb->slots = backing;
    return true;
}

bool spsc_push(spsc_ring_t *rb, uint64_t value) {
    uint64_t head = __atomic_load_n(&rb->head, __ATOMIC_RELAXED);
    uint64_t tail = __atomic_load_n(&rb->tail, __ATOMIC_ACQUIRE);
    if (REX_UNLIKELY((head - tail) > rb->mask)) {
        return false; /* full */
    }
    rb->slots[head & rb->mask] = value;
    __atomic_store_n(&rb->head, head + 1, __ATOMIC_RELEASE);
    return true;
}

bool spsc_pop(spsc_ring_t *rb, uint64_t *out_value) {
    uint64_t tail = __atomic_load_n(&rb->tail, __ATOMIC_RELAXED);
    uint64_t head = __atomic_load_n(&rb->head, __ATOMIC_ACQUIRE);
    if (REX_UNLIKELY(tail == head)) {
        return false; /* empty */
    }
    *out_value = rb->slots[tail & rb->mask];
    __atomic_store_n(&rb->tail, tail + 1, __ATOMIC_RELEASE);
    return true;
}

size_t spsc_len(const spsc_ring_t *rb) {
    uint64_t head = __atomic_load_n(&rb->head, __ATOMIC_ACQUIRE);
    uint64_t tail = __atomic_load_n(&rb->tail, __ATOMIC_ACQUIRE);
    return (size_t)(head - tail);
}

bool mpsc_init(mpsc_ring_t *rb, mpsc_slot_t *backing, size_t capacity_pow2) {
    if (!rb || !backing || !is_pow2(capacity_pow2)) {
        return false;
    }
    for (size_t i = 0; i < capacity_pow2; i++) {
        __atomic_store_n(&backing[i].seq, (uint64_t)i, __ATOMIC_RELAXED);
        backing[i].data = 0;
    }
    __atomic_store_n(&rb->enqueue_pos, 0, __ATOMIC_RELAXED);
    __atomic_store_n(&rb->dequeue_pos, 0, __ATOMIC_RELAXED);
    rb->mask  = (uint64_t)(capacity_pow2 - 1);
    rb->slots = backing;
    return true;
}

bool mpsc_push(mpsc_ring_t *rb, uint64_t value) {
    uint64_t pos = __atomic_load_n(&rb->enqueue_pos, __ATOMIC_RELAXED);
    for (;;) {
        mpsc_slot_t *slot = &rb->slots[pos & rb->mask];
        uint64_t seq = __atomic_load_n(&slot->seq, __ATOMIC_ACQUIRE);
        int64_t diff = (int64_t)seq - (int64_t)pos;
        if (diff == 0) {
            if (__atomic_compare_exchange_n(
                    &rb->enqueue_pos, &pos, pos + 1, true,
                    __ATOMIC_RELAXED, __ATOMIC_RELAXED)) {
                slot->data = value;
                __atomic_store_n(&slot->seq, pos + 1, __ATOMIC_RELEASE);
                return true;
            }
        } else if (diff < 0) {
            return false; /* full */
        } else {
            pos = __atomic_load_n(&rb->enqueue_pos, __ATOMIC_RELAXED);
            hal_cpu_relax();
        }
    }
}

bool mpsc_pop(mpsc_ring_t *rb, uint64_t *out_value) {
    uint64_t pos = __atomic_load_n(&rb->dequeue_pos, __ATOMIC_RELAXED);
    mpsc_slot_t *slot = &rb->slots[pos & rb->mask];
    uint64_t seq = __atomic_load_n(&slot->seq, __ATOMIC_ACQUIRE);
    int64_t diff = (int64_t)seq - (int64_t)(pos + 1);
    if (diff < 0) {
        return false; /* empty */
    }
    *out_value = slot->data;
    __atomic_store_n(&slot->seq, pos + rb->mask + 1, __ATOMIC_RELEASE);
    __atomic_store_n(&rb->dequeue_pos, pos + 1, __ATOMIC_RELAXED);
    return true;
}
