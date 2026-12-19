#include "voice_audio_ring.h"

#include <string.h>

bool voice_audio_ring_init(voice_audio_ring_t *ring, uint8_t *storage, size_t capacity)
{
    if (!ring || !storage || capacity == 0u) {
        return false;
    }
    ring->storage = storage;
    ring->capacity = capacity;
    ring->head = 0u;
    ring->count = 0u;
    return true;
}

void voice_audio_ring_reset(voice_audio_ring_t *ring)
{
    if (!ring) {
        return;
    }
    ring->head = 0u;
    ring->count = 0u;
}

size_t voice_audio_ring_count(const voice_audio_ring_t *ring)
{
    return ring ? ring->count : 0u;
}

size_t voice_audio_ring_space(const voice_audio_ring_t *ring)
{
    if (!ring || ring->count > ring->capacity) {
        return 0u;
    }
    return ring->capacity - ring->count;
}

size_t voice_audio_ring_write(voice_audio_ring_t *ring, const uint8_t *data, size_t len)
{
    if (!ring || !ring->storage || !data || len == 0u) {
        return 0u;
    }
    size_t space = voice_audio_ring_space(ring);
    size_t n = len < space ? len : space;
    if (n == 0u) {
        return 0u;
    }

    size_t tail = (ring->head + ring->count) % ring->capacity;
    size_t first = ring->capacity - tail;
    if (first > n) {
        first = n;
    }
    memcpy(ring->storage + tail, data, first);
    if (n > first) {
        memcpy(ring->storage, data + first, n - first);
    }
    ring->count += n;
    return n;
}

size_t voice_audio_ring_read(voice_audio_ring_t *ring, uint8_t *out, size_t len)
{
    if (!ring || !ring->storage || !out || len == 0u || ring->count == 0u) {
        return 0u;
    }
    size_t n = len < ring->count ? len : ring->count;
    size_t first = ring->capacity - ring->head;
    if (first > n) {
        first = n;
    }
    memcpy(out, ring->storage + ring->head, first);
    if (n > first) {
        memcpy(out + first, ring->storage, n - first);
    }
    ring->head = (ring->head + n) % ring->capacity;
    ring->count -= n;
    return n;
}

const uint8_t *voice_audio_ring_peek(const voice_audio_ring_t *ring, size_t *contiguous_len)
{
    if (contiguous_len) {
        *contiguous_len = 0u;
    }
    if (!ring || !ring->storage || ring->count == 0u) {
        return NULL;
    }
    size_t contiguous = ring->capacity - ring->head;
    if (contiguous > ring->count) {
        contiguous = ring->count;
    }
    if (contiguous_len) {
        *contiguous_len = contiguous;
    }
    return ring->storage + ring->head;
}

void voice_audio_ring_consume(voice_audio_ring_t *ring, size_t len)
{
    if (!ring || ring->count == 0u || len == 0u) {
        return;
    }
    if (len > ring->count) {
        len = ring->count;
    }
    ring->head = (ring->head + len) % ring->capacity;
    ring->count -= len;
}
