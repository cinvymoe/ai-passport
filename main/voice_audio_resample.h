#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * 3:2 polyphase resamplers for mono 16-bit PCM.
 *
 * Downsample: 3 input samples -> 2 output samples (24 kHz -> 16 kHz).
 *   out[2k]     = in[3k]
 *   out[2k + 1] = (in[3k + 1] + in[3k + 2]) / 2
 *
 * Upsample: 2 input samples -> 3 output samples (16 kHz -> 24 kHz).
 *   out[3k]     = in[2k]
 *   out[3k + 1] = (2 * in[2k] + in[2k + 1]) / 3
 *   out[3k + 2] = (in[2k] + 2 * in[2k + 1]) / 3
 *
 * Only complete groups are produced. Input and output buffers must not overlap.
 * Returns the number of output samples written.
 */
size_t voice_audio_downsample_3_2(const int16_t *in, size_t in_samples,
                                  int16_t *out, size_t out_cap);
size_t voice_audio_upsample_3_2(const int16_t *in, size_t in_samples,
                                int16_t *out, size_t out_cap);

#ifdef __cplusplus
}
#endif
