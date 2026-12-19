#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include "voice_audio_resample.h"

#define RATE_24K_FRAME_SAMPLES 1440u
#define RATE_16K_FRAME_SAMPLES 960u

int main(void)
{
    int16_t *in = malloc(RATE_24K_FRAME_SAMPLES * sizeof(int16_t));
    int16_t *out = malloc(RATE_24K_FRAME_SAMPLES * sizeof(int16_t));
    assert(in && out);

    /* 1440 -> 960 samples (24 kHz -> 16 kHz) and 960 -> 1440 (16 kHz -> 24 kHz). */
    for (size_t i = 0; i < RATE_24K_FRAME_SAMPLES; i++) {
        in[i] = (int16_t)(i - 720);
    }
    assert(voice_audio_downsample_3_2(in, RATE_24K_FRAME_SAMPLES, out,
                                      RATE_24K_FRAME_SAMPLES) == RATE_16K_FRAME_SAMPLES);
    for (size_t k = 0; k < RATE_16K_FRAME_SAMPLES / 2u; k++) {
        int32_t s0 = (int32_t)(3u * k) - 720;
        int32_t s1 = (int32_t)(3u * k + 1u) - 720;
        int32_t s2 = (int32_t)(3u * k + 2u) - 720;
        assert(out[2u * k] == (int16_t)s0);
        assert(out[2u * k + 1u] == (int16_t)((s1 + s2) / 2));
    }

    assert(voice_audio_upsample_3_2(out, RATE_16K_FRAME_SAMPLES, in,
                                    RATE_24K_FRAME_SAMPLES) == RATE_24K_FRAME_SAMPLES);

    /* Constant DC signal is preserved by both directions. */
    for (size_t i = 0; i < RATE_24K_FRAME_SAMPLES; i++) {
        in[i] = 1234;
    }
    assert(voice_audio_downsample_3_2(in, RATE_24K_FRAME_SAMPLES, out,
                                      RATE_24K_FRAME_SAMPLES) == RATE_16K_FRAME_SAMPLES);
    for (size_t i = 0; i < RATE_16K_FRAME_SAMPLES; i++) {
        assert(out[i] == 1234);
    }
    for (size_t i = 0; i < RATE_16K_FRAME_SAMPLES; i++) {
        in[i] = -4321;
    }
    assert(voice_audio_upsample_3_2(in, RATE_16K_FRAME_SAMPLES, out,
                                    RATE_24K_FRAME_SAMPLES) == RATE_24K_FRAME_SAMPLES);
    for (size_t i = 0; i < RATE_24K_FRAME_SAMPLES; i++) {
        assert(out[i] == -4321);
    }

    /* Explicit small vectors. */
    const int16_t down_in[] = {0, 10, 20, 30, 40, 50};
    int16_t down_out[4] = {0};
    assert(voice_audio_downsample_3_2(down_in, 6u, down_out, 4u) == 4u);
    assert(down_out[0] == 0 && down_out[1] == 15 && down_out[2] == 30 && down_out[3] == 45);

    const int16_t up_in[] = {0, 30, 60, 90};
    int16_t up_out[6] = {0};
    assert(voice_audio_upsample_3_2(up_in, 4u, up_out, 6u) == 6u);
    assert(up_out[0] == 0 && up_out[1] == 10 && up_out[2] == 20);
    assert(up_out[3] == 60 && up_out[4] == 70 && up_out[5] == 80);

    /* Extremes do not overflow. */
    const int16_t max_in[] = {32767, 32767, 32767, 32767};
    const int16_t min_in[] = {-32768, -32768, -32768, -32768};
    int16_t ext_out[6] = {0};
    assert(voice_audio_downsample_3_2(max_in, 4u, ext_out, 6u) == 2u);
    assert(ext_out[0] == 32767 && ext_out[1] == 32767);
    assert(voice_audio_upsample_3_2(max_in, 4u, ext_out, 6u) == 6u);
    for (size_t i = 0; i < 6u; i++) {
        assert(ext_out[i] == 32767);
    }
    assert(voice_audio_downsample_3_2(min_in, 4u, ext_out, 6u) == 2u);
    assert(ext_out[0] == -32768 && ext_out[1] == -32768);
    assert(voice_audio_upsample_3_2(min_in, 4u, ext_out, 6u) == 6u);
    for (size_t i = 0; i < 6u; i++) {
        assert(ext_out[i] == -32768);
    }

    /* Incomplete groups and capacity limits. */
    assert(voice_audio_downsample_3_2(down_in, 2u, down_out, 4u) == 0u);
    assert(voice_audio_downsample_3_2(down_in, 5u, down_out, 4u) == 2u);
    assert(voice_audio_downsample_3_2(down_in, 6u, down_out, 1u) == 0u);
    assert(voice_audio_downsample_3_2(down_in, 6u, down_out, 3u) == 2u);
    assert(voice_audio_upsample_3_2(up_in, 1u, up_out, 6u) == 0u);
    assert(voice_audio_upsample_3_2(up_in, 3u, up_out, 6u) == 3u);
    assert(voice_audio_upsample_3_2(up_in, 4u, up_out, 2u) == 0u);
    assert(voice_audio_upsample_3_2(up_in, 4u, up_out, 5u) == 3u);

    /* Null pointers and zero length. */
    assert(voice_audio_downsample_3_2(NULL, 6u, down_out, 4u) == 0u);
    assert(voice_audio_downsample_3_2(down_in, 6u, NULL, 4u) == 0u);
    assert(voice_audio_downsample_3_2(down_in, 0u, down_out, 4u) == 0u);
    assert(voice_audio_upsample_3_2(NULL, 4u, up_out, 6u) == 0u);
    assert(voice_audio_upsample_3_2(up_in, 4u, NULL, 6u) == 0u);
    assert(voice_audio_upsample_3_2(up_in, 0u, up_out, 6u) == 0u);

    free(in);
    free(out);
    printf("voice audio resample tests: PASS\n");
    return 0;
}
