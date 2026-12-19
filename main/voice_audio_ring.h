#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint8_t *storage;
    size_t capacity;
    size_t head;
    size_t count;
} voice_audio_ring_t;

bool voice_audio_ring_init(voice_audio_ring_t *ring, uint8_t *storage, size_t capacity);
void voice_audio_ring_reset(voice_audio_ring_t *ring);
size_t voice_audio_ring_count(const voice_audio_ring_t *ring);
size_t voice_audio_ring_space(const voice_audio_ring_t *ring);
size_t voice_audio_ring_write(voice_audio_ring_t *ring, const uint8_t *data, size_t len);
size_t voice_audio_ring_read(voice_audio_ring_t *ring, uint8_t *out, size_t len);
const uint8_t *voice_audio_ring_peek(const voice_audio_ring_t *ring, size_t *contiguous_len);
void voice_audio_ring_consume(voice_audio_ring_t *ring, size_t len);

#ifdef __cplusplus
}
#endif
