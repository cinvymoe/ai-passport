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
    /* Field logs across short and 5,034-packet multi-round TTS show ~8,028 B
     * peak playback stack usage; 16,384 B keeps >8 KB headroom. */
    assert(VOICE_AUDIO_PLAYBACK_TASK_STACK_BYTES == 16384u);
    assert(VOICE_AUDIO_PLAYBACK_TASK_STACK_BYTES >= 8028u + 6144u);

    /* Playback task lifecycle state machine. */
    voice_audio_playback_phase_t p = VOICE_AUDIO_PLAYBACK_IDLE;
    assert(!voice_audio_playback_is_alive(p));
    assert(!voice_audio_playback_needs_reap(p));
    assert(voice_audio_playback_can_start(p));
    assert(voice_audio_playback_accepts_packets(p));

    /* Natural idle exit: IDLE -> RUNNING -> EXITED -> IDLE. */
    p = voice_audio_playback_on_create(p);
    assert(p == VOICE_AUDIO_PLAYBACK_RUNNING);
    assert(voice_audio_playback_is_alive(p));
    assert(!voice_audio_playback_needs_reap(p));
    assert(!voice_audio_playback_can_start(p));
    assert(voice_audio_playback_accepts_packets(p));

    p = voice_audio_playback_on_task_exit(p);
    assert(p == VOICE_AUDIO_PLAYBACK_EXITED);
    assert(!voice_audio_playback_is_alive(p));
    assert(voice_audio_playback_needs_reap(p));
    assert(!voice_audio_playback_can_start(p));
    assert(!voice_audio_playback_accepts_packets(p));

    p = voice_audio_playback_on_reap(p);
    assert(p == VOICE_AUDIO_PLAYBACK_IDLE);

    /* Interrupt stop: IDLE -> RUNNING -> STOPPING -> EXITED -> IDLE. */
    p = voice_audio_playback_on_create(p);
    p = voice_audio_playback_on_stop_request(p);
    assert(p == VOICE_AUDIO_PLAYBACK_STOPPING);
    assert(voice_audio_playback_is_alive(p));
    assert(!voice_audio_playback_needs_reap(p));
    assert(!voice_audio_playback_can_start(p));
    assert(!voice_audio_playback_accepts_packets(p));

    p = voice_audio_playback_on_task_exit(p);
    assert(p == VOICE_AUDIO_PLAYBACK_EXITED);
    assert(voice_audio_playback_needs_reap(p));

    p = voice_audio_playback_on_reap(p);
    assert(p == VOICE_AUDIO_PLAYBACK_IDLE);

    /* Invalid / idempotent transitions stay in their safe state. */
    assert(voice_audio_playback_on_stop_request(VOICE_AUDIO_PLAYBACK_IDLE) ==
           VOICE_AUDIO_PLAYBACK_IDLE);
    assert(voice_audio_playback_on_stop_request(VOICE_AUDIO_PLAYBACK_EXITED) ==
           VOICE_AUDIO_PLAYBACK_EXITED);
    assert(voice_audio_playback_on_task_exit(VOICE_AUDIO_PLAYBACK_IDLE) ==
           VOICE_AUDIO_PLAYBACK_IDLE);
    assert(voice_audio_playback_on_reap(VOICE_AUDIO_PLAYBACK_RUNNING) ==
           VOICE_AUDIO_PLAYBACK_RUNNING);
    assert(voice_audio_playback_on_reap(VOICE_AUDIO_PLAYBACK_STOPPING) ==
           VOICE_AUDIO_PLAYBACK_STOPPING);
    assert(voice_audio_playback_on_create(VOICE_AUDIO_PLAYBACK_STOPPING) ==
           VOICE_AUDIO_PLAYBACK_STOPPING);
    assert(voice_audio_playback_on_create(VOICE_AUDIO_PLAYBACK_EXITED) ==
           VOICE_AUDIO_PLAYBACK_EXITED);

    printf("voice audio policy tests: PASS\n");
    return 0;
}
