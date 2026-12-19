#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define VOICE_AUDIO_FRAME_MS              60u
#define VOICE_AUDIO_ENCODE_RATE_HZ        16000u
#define VOICE_AUDIO_PREFERRED_RATE_HZ     24000u
#define VOICE_AUDIO_FALLBACK_RATE_HZ      16000u
#define VOICE_AUDIO_MAX_PACKET_BYTES      1536u
#define VOICE_AUDIO_QUEUE_DEPTH           12u
#define VOICE_AUDIO_RING_BYTES            2880u
#define VOICE_AUDIO_WRITE_CHUNK_MS        20u
#define VOICE_AUDIO_DMA_MARGIN_MS         80u
/* Active Opus encode/decode runs on these tasks; keep C3 soft-float headroom. */
#define VOICE_AUDIO_TASK_STACK_BYTES      20480u

/* Pure helpers kept free of ESP-IDF headers so host tests can cover them. */

static inline uint32_t voice_audio_timestamp_advance(uint32_t timestamp_ms)
{
    return timestamp_ms + VOICE_AUDIO_FRAME_MS;
}

static inline uint8_t voice_audio_clamp_volume(uint8_t percent)
{
    return percent > 100u ? 100u : percent;
}

static inline bool voice_audio_is_supported_opus_rate(uint32_t sample_rate_hz)
{
    return sample_rate_hz == 8000u || sample_rate_hz == 12000u ||
           sample_rate_hz == 16000u || sample_rate_hz == 24000u ||
           sample_rate_hz == 48000u;
}

static inline size_t voice_audio_pcm_bytes_for_ms(uint32_t sample_rate_hz, uint32_t duration_ms)
{
    return (size_t)sample_rate_hz * (size_t)duration_ms / 1000u * sizeof(int16_t);
}

#ifdef __cplusplus
}
#endif
