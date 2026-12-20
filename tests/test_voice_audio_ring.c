#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "voice_audio_ring.h"

int main(void)
{
    uint8_t storage[8] = {0};
    voice_audio_ring_t ring;
    size_t contiguous = 0;

    assert(!voice_audio_ring_init(NULL, storage, sizeof(storage)));
    assert(!voice_audio_ring_init(&ring, NULL, sizeof(storage)));
    assert(!voice_audio_ring_init(&ring, storage, 0u));
    assert(voice_audio_ring_init(&ring, storage, sizeof(storage)));
    assert(voice_audio_ring_count(&ring) == 0u);
    assert(voice_audio_ring_space(&ring) == 8u);
    assert(voice_audio_ring_peek(&ring, &contiguous) == NULL);
    assert(contiguous == 0u);
    assert(voice_audio_ring_read(&ring, storage, 1u) == 0u);

    const uint8_t first[] = {0, 1, 2, 3, 4};
    assert(voice_audio_ring_write(&ring, first, sizeof(first)) == 5u);
    assert(voice_audio_ring_count(&ring) == 5u);
    assert(voice_audio_ring_space(&ring) == 3u);
    const uint8_t *peek = voice_audio_ring_peek(&ring, &contiguous);
    assert(peek && contiguous == 5u && memcmp(peek, first, 5u) == 0);

    uint8_t out[16] = {0};
    assert(voice_audio_ring_read(&ring, out, 3u) == 3u);
    assert(memcmp(out, first, 3u) == 0);
    assert(voice_audio_ring_count(&ring) == 2u);
    peek = voice_audio_ring_peek(&ring, &contiguous);
    assert(peek && contiguous == 2u && peek[0] == 3u && peek[1] == 4u);

    /* Fill across the wrap boundary: 2 pending + 6 new = 8. */
    const uint8_t second[] = {6, 7, 8, 9, 10, 11};
    assert(voice_audio_ring_write(&ring, second, sizeof(second)) == 6u);
    assert(voice_audio_ring_count(&ring) == 8u);
    assert(voice_audio_ring_space(&ring) == 0u);
    assert(voice_audio_ring_write(&ring, second, sizeof(second)) == 0u);
    peek = voice_audio_ring_peek(&ring, &contiguous);
    assert(peek && contiguous == 5u);
    const uint8_t wrapped_head[] = {3, 4, 6, 7, 8};
    assert(memcmp(peek, wrapped_head, 5u) == 0);
    voice_audio_ring_consume(&ring, 5u);
    assert(voice_audio_ring_count(&ring) == 3u);
    peek = voice_audio_ring_peek(&ring, &contiguous);
    assert(peek && contiguous == 3u);
    const uint8_t wrapped_tail[] = {9, 10, 11};
    assert(memcmp(peek, wrapped_tail, 3u) == 0);
    assert(voice_audio_ring_read(&ring, out, sizeof(out)) == 3u);
    assert(memcmp(out, wrapped_tail, 3u) == 0);
    assert(voice_audio_ring_count(&ring) == 0u);
    assert(voice_audio_ring_peek(&ring, &contiguous) == NULL);

    /* Partial writes and wrapping reads. */
    voice_audio_ring_reset(&ring);
    const uint8_t seq[] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9};
    assert(voice_audio_ring_write(&ring, seq, sizeof(seq)) == 8u);
    assert(voice_audio_ring_read(&ring, out, 4u) == 4u);
    assert(memcmp(out, seq, 4u) == 0);
    assert(voice_audio_ring_write(&ring, seq + 6, 4u) == 4u);
    assert(voice_audio_ring_count(&ring) == 8u);
    assert(voice_audio_ring_read(&ring, out, sizeof(out)) == 8u);
    const uint8_t expected[] = {4, 5, 6, 7, 6, 7, 8, 9};
    assert(memcmp(out, expected, 8u) == 0);

    /* Consume clamps to available bytes; read clamps to count. */
    voice_audio_ring_reset(&ring);
    assert(voice_audio_ring_write(&ring, first, 4u) == 4u);
    assert(voice_audio_ring_read(&ring, out, 2u) == 2u);
    assert(voice_audio_ring_count(&ring) == 2u);
    voice_audio_ring_consume(&ring, 99u);
    assert(voice_audio_ring_count(&ring) == 0u);
    assert(voice_audio_ring_write(&ring, first, 4u) == 4u);
    assert(voice_audio_ring_read(&ring, out, 99u) == 4u);
    assert(memcmp(out, first, 4u) == 0);
    assert(voice_audio_ring_count(&ring) == 0u);

    /* Null and zero-length guards. */
    voice_audio_ring_reset(&ring);
    assert(voice_audio_ring_write(NULL, first, 1u) == 0u);
    assert(voice_audio_ring_write(&ring, NULL, 1u) == 0u);
    assert(voice_audio_ring_write(&ring, first, 0u) == 0u);
    assert(voice_audio_ring_read(NULL, out, 1u) == 0u);
    assert(voice_audio_ring_read(&ring, NULL, 1u) == 0u);
    assert(voice_audio_ring_peek(NULL, &contiguous) == NULL);
    voice_audio_ring_consume(NULL, 1u);
    voice_audio_ring_reset(NULL);
    assert(voice_audio_ring_count(NULL) == 0u);
    assert(voice_audio_ring_space(NULL) == 0u);

    printf("voice audio ring tests: PASS\n");
    return 0;
}
