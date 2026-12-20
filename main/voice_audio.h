#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    VOICE_AUDIO_EV_LISTEN_STARTED = 0,
    VOICE_AUDIO_EV_LISTEN_STOPPED,
    VOICE_AUDIO_EV_PLAYBACK_DONE,
    VOICE_AUDIO_EV_ERROR,
} voice_audio_event_t;

typedef struct {
    /* Called from the capture task with one 60 ms Opus frame. Must be non-blocking. */
    bool (*send_opus)(const uint8_t *data, size_t len, uint32_t timestamp_ms, void *ctx);
    /*
     * Called from an audio task; do lightweight work only. May be NULL.
     * Do not call voice_audio_start_listen()/voice_audio_stop_listen() from
     * LISTEN_* events synchronously (they wait for the same task); forward the
     * event to another task instead.
     */
    void (*on_event)(voice_audio_event_t ev, void *ctx);
    void *ctx;
    uint8_t initial_volume; /* 0..100, values above 100 are clamped */
} voice_audio_config_t;

/*
 * Initializes the BSP audio path at a fixed format (24 kHz mono 16-bit when
 * supported, otherwise 16 kHz mono 16-bit) and allocates the audio buffers and
 * synchronization objects. Opus encoder/decoder instances and the capture /
 * playback tasks are created lazily on first use and released again when a
 * listen/playback session ends, keeping RAM free while idle or provisioning.
 * The format is never changed at runtime. Call once after the scheduler is
 * running. Returns ESP_ERR_INVALID_STATE if already initialized.
 */
esp_err_t voice_audio_init(const voice_audio_config_t *cfg);

/*
 * Releases Opus state, tasks, buffers, queues and BSP codec objects. The module
 * can be initialized again afterwards. Returns ESP_ERR_INVALID_STATE if not
 * initialized and ESP_ERR_TIMEOUT if a task does not stop in time.
 */
esp_err_t voice_audio_deinit(void);

/*
 * Idempotent. Stops any in-flight playback and waits (bounded) for its task to
 * release decoder/stack resources before starting 16 kHz mono 60 ms Opus
 * capture and send_opus calls.
 */
esp_err_t voice_audio_start_listen(void);

/* Idempotent. Lets the in-flight frame finish, then emits LISTEN_STOPPED. */
esp_err_t voice_audio_stop_listen(void);

/*
 * Non-blocking: validates, copies the Opus packet, and enqueues it. The
 * decoder always outputs the fixed playback rate. sample_rate is metadata
 * and must be 0 or a supported Opus rate (8000/12000/16000/24000/48000).
 * Packets larger than 1536 bytes are rejected. Returns ESP_OK, ESP_ERR_INVALID_STATE,
 * ESP_ERR_INVALID_ARG, ESP_ERR_INVALID_SIZE, ESP_ERR_NO_MEM, or ESP_ERR_TIMEOUT
 * when the queue is full (the new packet is dropped and counted).
 */
esp_err_t voice_audio_play_opus(const uint8_t *data, size_t len, uint32_t sample_rate,
                                uint32_t timestamp_ms);

/*
 * Streaming PCM playback for parent-message TTS. The samples must already be
 * in the fixed playback format (mono 16-bit at voice_audio_get_playback_rate()).
 * play_pcm writes synchronously in small DMA-friendly chunks without creating
 * the Opus playback task, so it does not need a 24 KB task stack while HTTP/MP3
 * buffers are live. Call stream_begin() before the first chunk and stream_end()
 * after the last chunk (or on failure). Fails with ESP_ERR_INVALID_STATE after
 * an abort, so callers must stop the message stream when cancellation occurs.
 */
esp_err_t voice_audio_play_pcm(const int16_t *samples, size_t count);
void voice_audio_stream_begin(void);
void voice_audio_stream_end(void);
uint32_t voice_audio_get_playback_rate(void);

/* Drops queued and in-flight playback without blocking; suppresses PLAYBACK_DONE. */
void voice_audio_abort_playback(void);

/*
 * Non-blocking reap of an exited playback task and its stack. Safe to call
 * periodically from the application task so natural idle exits return heap
 * promptly without relying on the FreeRTOS IDLE task.
 */
void voice_audio_reap_playback(void);

/* Clamps to 0..100, stores the value, and applies it through BSP. */
void voice_audio_set_volume(uint8_t percent);

uint8_t voice_audio_get_volume(void);

bool voice_audio_is_listening(void);

bool voice_audio_is_playing(void);

/* Additive diagnostics (not required by the integration contract). */
typedef struct {
    uint32_t playback_rate_hz;
    uint32_t opus_in_size;
    uint32_t opus_out_size;
    uint32_t decode_buf_size;
    uint32_t capture_frames;
    uint32_t send_failures;
    uint32_t capture_read_errors;
    uint32_t encode_errors;
    uint32_t play_queued;
    uint32_t play_dropped;
    uint32_t play_decode_errors;
    uint32_t play_write_errors;
    uint32_t play_aborts;
    uint32_t capture_stack_hwm;   /* uxTaskGetStackHighWaterMark units, bytes on RISC-V */
    uint32_t playback_stack_hwm;  /* uxTaskGetStackHighWaterMark units, bytes on RISC-V */
    uint32_t heap_before_init;
    uint32_t heap_after_init;
    uint32_t enc_open_heap;
    uint32_t dec_open_heap;
} voice_audio_stats_t;

void voice_audio_get_stats(voice_audio_stats_t *out);

#ifdef __cplusplus
}
#endif
