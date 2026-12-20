#include <assert.h>
#include <stdint.h>
#include <stdio.h>

#include "voice_audio_policy.h"

int main(void)
{
    /* Timestamp advances by one 60 ms frame and wraps modulo 2^32. */
    assert(voice_audio_timestamp_advance(0u) == 60u);
    assert(voice_audio_timestamp_advance(1000u) == 1060u);
    assert(voice_audio_timestamp_advance(0xFFFFFFE0u) == 0x1Cu);

    /* Volume is clamped to 0..100. */
    assert(voice_audio_clamp_volume(0u) == 0u);
    assert(voice_audio_clamp_volume(42u) == 42u);
    assert(voice_audio_clamp_volume(100u) == 100u);
    assert(voice_audio_clamp_volume(101u) == 100u);
    assert(voice_audio_clamp_volume(255u) == 100u);

    /* Supported Opus sample rates. */
    assert(voice_audio_is_supported_opus_rate(8000u));
    assert(voice_audio_is_supported_opus_rate(12000u));
    assert(voice_audio_is_supported_opus_rate(16000u));
    assert(voice_audio_is_supported_opus_rate(24000u));
    assert(voice_audio_is_supported_opus_rate(48000u));
    assert(!voice_audio_is_supported_opus_rate(0u));
    assert(!voice_audio_is_supported_opus_rate(11025u));
    assert(!voice_audio_is_supported_opus_rate(22050u));
    assert(!voice_audio_is_supported_opus_rate(32000u));
    assert(!voice_audio_is_supported_opus_rate(44100u));
    assert(!voice_audio_is_supported_opus_rate(96000u));

    /* Mono 16-bit PCM byte counts. */
    assert(voice_audio_pcm_bytes_for_ms(24000u, 60u) == 2880u);
    assert(voice_audio_pcm_bytes_for_ms(16000u, 60u) == 1920u);
    assert(voice_audio_pcm_bytes_for_ms(24000u, 20u) == 960u);
    assert(voice_audio_pcm_bytes_for_ms(16000u, 20u) == 640u);
    assert(voice_audio_pcm_bytes_for_ms(24000u, 80u) == 3840u);

    /* Slice constants stay aligned with the implementation contract. */
    assert(VOICE_AUDIO_FRAME_MS == 60u);
    assert(VOICE_AUDIO_ENCODE_RATE_HZ == 16000u);
    assert(VOICE_AUDIO_MAX_PACKET_BYTES <= 2048u);
    assert(VOICE_AUDIO_QUEUE_DEPTH >= 12u && VOICE_AUDIO_QUEUE_DEPTH <= 20u);
    /* C3 soft-float Opus/SILK uses ~24 KB; 26,112 B keeps ~2 KB margin and
     * still fits the 26,624 B largest block seen after reconnect fragmentation. */
    assert(VOICE_AUDIO_CAPTURE_TASK_STACK_BYTES == 26112u);
    assert(VOICE_AUDIO_PLAYBACK_TASK_STACK_BYTES >= 24576u);

    printf("voice audio policy tests: PASS\n");
    return 0;
}
