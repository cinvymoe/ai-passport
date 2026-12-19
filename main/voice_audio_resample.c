#include "voice_audio_resample.h"

size_t voice_audio_downsample_3_2(const int16_t *in, size_t in_samples,
                                  int16_t *out, size_t out_cap)
{
    if (!in || !out || in_samples < 3u || out_cap < 2u) {
        return 0;
    }

    size_t groups = in_samples / 3u;
    size_t max_groups = out_cap / 2u;
    if (groups > max_groups) {
        groups = max_groups;
    }

    for (size_t k = 0; k < groups; k++) {
        const int16_t *src = in + k * 3u;
        int16_t *dst = out + k * 2u;
        int32_t avg = ((int32_t)src[1] + (int32_t)src[2]) / 2;
        dst[0] = src[0];
        dst[1] = (int16_t)avg;
    }
    return groups * 2u;
}

size_t voice_audio_upsample_3_2(const int16_t *in, size_t in_samples,
                                int16_t *out, size_t out_cap)
{
    if (!in || !out || in_samples < 2u || out_cap < 3u) {
        return 0;
    }

    size_t groups = in_samples / 2u;
    size_t max_groups = out_cap / 3u;
    if (groups > max_groups) {
        groups = max_groups;
    }

    for (size_t k = 0; k < groups; k++) {
        int32_t x0 = in[k * 2u];
        int32_t x1 = in[k * 2u + 1u];
        int16_t *dst = out + k * 3u;
        dst[0] = (int16_t)x0;
        dst[1] = (int16_t)((2 * x0 + x1) / 3);
        dst[2] = (int16_t)((x0 + 2 * x1) / 3);
    }
    return groups * 3u;
}
