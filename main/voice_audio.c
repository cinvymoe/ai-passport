#include "voice_audio.h"

#include "voice_audio_policy.h"
#include "voice_audio_resample.h"
#include "voice_audio_ring.h"

#include "bsp_audio.h"
#include "esp_audio_dec.h"
#include "esp_audio_enc.h"
#include "esp_audio_types.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_opus_dec.h"
#include "esp_opus_enc.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include <stdlib.h>
#include <string.h>

#define VOICE_AUDIO_CAPTURE_TASK_PRIORITY   7
#define VOICE_AUDIO_PLAYBACK_TASK_PRIORITY  6
#define VOICE_AUDIO_LISTEN_START_TIMEOUT_MS 1000u
#define VOICE_AUDIO_LISTEN_STOP_TIMEOUT_MS  2000u
#define VOICE_AUDIO_CTRL_LOCK_TIMEOUT_MS    1000u
#define VOICE_AUDIO_RETRY_DELAY_MS          20u
#define VOICE_AUDIO_WRITE_RETRY_DELAY_MS    10u
#define VOICE_AUDIO_PLAY_LOCK_TIMEOUT_MS    20u
#define VOICE_AUDIO_PLAYBACK_IDLE_EXIT_MS   100u
#define VOICE_AUDIO_DEINIT_WAIT_MS          1000u
#define VOICE_AUDIO_OPUS_OUT_CAPACITY       1280u
#define VOICE_AUDIO_DECODER_MIN_FREE_HEAP   32768u
#define VOICE_AUDIO_DECODER_MIN_LARGEST     24576u
#define VOICE_AUDIO_PLAY_PACKET_HEADROOM    4096u
#define VOICE_AUDIO_PLAY_TASK_HEADROOM      2048u
#define VOICE_AUDIO_PLAYBACK_LISTEN_STOP_WAIT_MS 1000u
#define VOICE_AUDIO_PLAYBACK_STOP_TIMEOUT_MS 800u
#define VOICE_AUDIO_PLAYBACK_STOP_POLL_MS   10u

static const char *TAG = "voice_audio";

typedef struct {
    uint32_t len;
    uint32_t sample_rate;
    uint32_t timestamp_ms;
    uint32_t generation;
    uint32_t kind; /* 0 = Opus, 1 = PCM16 mono at the fixed playback rate */
    uint8_t data[];
} voice_audio_packet_t;

#define VOICE_AUDIO_PACKET_OPUS 0u
#define VOICE_AUDIO_PACKET_PCM  1u

static voice_audio_config_t s_cfg;
static bool s_initialized;
static bool s_deinitializing;
static uint8_t s_volume;

static uint32_t s_playback_rate;
static size_t s_capture_bytes; /* 0 in 16 kHz fallback mode (direct read into s_opus_in) */
static size_t s_decode_bytes;
static size_t s_write_chunk_bytes;

static void *s_enc;
static void *s_dec;
static uint8_t *s_opus_in;
static size_t s_opus_in_size;
static uint8_t *s_opus_out;
static size_t s_opus_out_size;
static uint8_t *s_capture_buf;
static uint8_t *s_decode_buf;
static uint8_t *s_ring_storage;
static voice_audio_ring_t s_ring;

static QueueHandle_t s_play_queue;
static SemaphoreHandle_t s_ctrl_mutex;
static SemaphoreHandle_t s_play_lock;
static SemaphoreHandle_t s_listen_started_sem;
static SemaphoreHandle_t s_listen_stopped_sem;
static SemaphoreHandle_t s_playback_exited_sem;
static TaskHandle_t s_capture_task;
static TaskHandle_t s_playback_task;
static StaticTask_t s_capture_tcb;
static uint8_t *s_capture_stack;
static StaticTask_t s_playback_tcb;
static uint8_t *s_playback_stack;
static voice_audio_playback_phase_t s_playback_phase;

static portMUX_TYPE s_state_mux = portMUX_INITIALIZER_UNLOCKED;
static volatile bool s_listen_running;
static volatile bool s_listen_resources_busy;
static volatile bool s_listen_stop_requested;
static volatile bool s_play_active;
static volatile bool s_stream_active;
static volatile bool s_pcm_writer_active;
static volatile uint32_t s_play_generation;

static voice_audio_stats_t s_stats;

static void stats_add(uint32_t *counter)
{
    portENTER_CRITICAL(&s_state_mux);
    (*counter)++;
    portEXIT_CRITICAL(&s_state_mux);
}

static void emit_event(voice_audio_event_t ev)
{
    if (s_cfg.on_event) {
        s_cfg.on_event(ev, s_cfg.ctx);
    }
}

static uint32_t heap_internal_free(void)
{
    return (uint32_t)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
}

static uint32_t heap_internal_min(void)
{
    return (uint32_t)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
}

static uint32_t heap_internal_largest(void)
{
    return (uint32_t)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
}

static void log_heap(const char *what)
{
    ESP_LOGI(TAG, "%s heap: free=%lu min=%lu largest=%lu", what,
             (unsigned long)heap_internal_free(),
             (unsigned long)heap_internal_min(),
             (unsigned long)heap_internal_largest());
}

static void log_playback_heap(const char *what)
{
    ESP_LOGI(TAG, "%s: free=%lu min=%lu largest=%lu", what,
             (unsigned long)heap_internal_free(),
             (unsigned long)heap_internal_min(),
             (unsigned long)heap_internal_largest());
}

static void playback_request_stop(void)
{
    portENTER_CRITICAL(&s_state_mux);
    s_play_generation++;
    s_play_active = false;
    s_stream_active = false;
    portEXIT_CRITICAL(&s_state_mux);

    voice_audio_packet_t *pkt = NULL;
    while (s_play_queue && xQueueReceive(s_play_queue, &pkt, 0) == pdTRUE) {
        free(pkt);
    }
}

typedef struct {
    bool reaped;
    uint32_t hwm;
    uint32_t free_before;
    uint32_t free_after;
    uint32_t min_free;
    uint32_t largest_before;
    uint32_t largest_after;
} playback_reap_info_t;

static bool pcm_writer_is_active(void)
{
    bool active = false;
    portENTER_CRITICAL(&s_state_mux);
    active = s_pcm_writer_active;
    portEXIT_CRITICAL(&s_state_mux);
    return active;
}

static uint8_t *alloc_playback_stack(void)
{
    return (uint8_t *)heap_caps_aligned_alloc(
        portBYTE_ALIGNMENT, VOICE_AUDIO_PLAYBACK_TASK_STACK_BYTES,
        MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
}

static void free_playback_stack(void)
{
    free(s_playback_stack);
    s_playback_stack = NULL;
}

static void log_playback_reap(const playback_reap_info_t *info)
{
    if (!info || !info->reaped) {
        return;
    }
    ESP_LOGI(TAG,
             "playback stack freed: hwm=%lu free=%lu->%lu min=%lu largest=%lu->%lu",
             (unsigned long)info->hwm,
             (unsigned long)info->free_before,
             (unsigned long)info->free_after,
             (unsigned long)info->min_free,
             (unsigned long)info->largest_before,
             (unsigned long)info->largest_after);
}

/*
 * Called with s_play_lock held. Synchronously deletes a parked playback task
 * and frees its stack into usable internal heap before any caller proceeds.
 */
static void reap_playback_task_locked(playback_reap_info_t *info)
{
    if (info) {
        memset(info, 0, sizeof(*info));
    }
    if (!voice_audio_playback_needs_reap(s_playback_phase)) {
        return;
    }

    uint32_t free_before = heap_internal_free();
    uint32_t largest_before = heap_internal_largest();
    uint32_t hwm = s_stats.playback_stack_hwm;
    TaskHandle_t dead = s_playback_task;

    if (dead != NULL) {
        /* On unicore ESP32-C3, deleting another task cleans up its TCB/TLS synchronously. */
        vTaskDelete(dead);
        s_playback_task = NULL;
    }
    free_playback_stack();
    s_playback_phase = voice_audio_playback_on_reap(s_playback_phase);

    if (info) {
        info->reaped = true;
        info->hwm = hwm;
        info->free_before = free_before;
        info->free_after = heap_internal_free();
        info->min_free = heap_internal_min();
        info->largest_before = largest_before;
        info->largest_after = heap_internal_largest();
    }
}

void voice_audio_reap_playback(void)
{
    if (!s_initialized || !s_play_lock) {
        return;
    }
    playback_reap_info_t info = {0};
    if (xSemaphoreTake(s_play_lock, 0) != pdTRUE) {
        return;
    }
    reap_playback_task_locked(&info);
    xSemaphoreGive(s_play_lock);
    log_playback_reap(&info);
}

/*
 * Stops playback and synchronously deletes its task and frees the playback
 * stack before the caller allocates Opus encoder/capture resources. Must be
 * called without s_ctrl_mutex or s_play_lock held.
 */
static esp_err_t stop_playback_for_listen(void)
{
    playback_reap_info_t reap_info = {0};
    bool need_wait = false;

    if (xSemaphoreTake(s_play_lock, pdMS_TO_TICKS(VOICE_AUDIO_PLAYBACK_STOP_TIMEOUT_MS)) != pdTRUE) {
        ESP_LOGE(TAG,
                 "playback stop lock timeout: free=%lu min=%lu largest=%lu",
                 (unsigned long)heap_internal_free(),
                 (unsigned long)heap_internal_min(),
                 (unsigned long)heap_internal_largest());
        return ESP_ERR_TIMEOUT;
    }

    reap_playback_task_locked(&reap_info);
    if (voice_audio_playback_is_alive(s_playback_phase)) {
        s_playback_phase = voice_audio_playback_on_stop_request(s_playback_phase);
        need_wait = true;
    }
    xSemaphoreGive(s_play_lock);
    log_playback_reap(&reap_info);

    if (need_wait) {
        playback_request_stop();
        ESP_LOGI(TAG,
                 "playback stop wait: free=%lu min=%lu largest=%lu",
                 (unsigned long)heap_internal_free(),
                 (unsigned long)heap_internal_min(),
                 (unsigned long)heap_internal_largest());

        TickType_t start = xTaskGetTickCount();
        TickType_t timeout = pdMS_TO_TICKS(VOICE_AUDIO_PLAYBACK_STOP_TIMEOUT_MS);
        for (;;) {
            (void)xSemaphoreTake(s_playback_exited_sem,
                                 pdMS_TO_TICKS(VOICE_AUDIO_PLAYBACK_STOP_POLL_MS));
            bool alive = false;
            if (xSemaphoreTake(s_play_lock, pdMS_TO_TICKS(VOICE_AUDIO_PLAY_LOCK_TIMEOUT_MS)) ==
                pdTRUE) {
                reap_playback_task_locked(&reap_info);
                alive = voice_audio_playback_is_alive(s_playback_phase);
                xSemaphoreGive(s_play_lock);
                log_playback_reap(&reap_info);
            } else {
                alive = true;
            }
            if (!alive && !pcm_writer_is_active()) {
                break;
            }
            if ((xTaskGetTickCount() - start) >= timeout) {
                ESP_LOGE(TAG,
                         "playback task did not stop before listen: free=%lu min=%lu largest=%lu",
                         (unsigned long)heap_internal_free(),
                         (unsigned long)heap_internal_min(),
                         (unsigned long)heap_internal_largest());
                return ESP_ERR_TIMEOUT;
            }
        }
        return ESP_OK;
    }

    if (pcm_writer_is_active()) {
        playback_request_stop();
        ESP_LOGI(TAG,
                 "playback stop wait (pcm): free=%lu min=%lu largest=%lu",
                 (unsigned long)heap_internal_free(),
                 (unsigned long)heap_internal_min(),
                 (unsigned long)heap_internal_largest());
        TickType_t start = xTaskGetTickCount();
        TickType_t timeout = pdMS_TO_TICKS(VOICE_AUDIO_PLAYBACK_STOP_TIMEOUT_MS);
        while (pcm_writer_is_active()) {
            if ((xTaskGetTickCount() - start) >= timeout) {
                ESP_LOGE(TAG,
                         "PCM playback did not stop before listen: free=%lu min=%lu largest=%lu",
                         (unsigned long)heap_internal_free(),
                         (unsigned long)heap_internal_min(),
                         (unsigned long)heap_internal_largest());
                return ESP_ERR_TIMEOUT;
            }
            vTaskDelay(pdMS_TO_TICKS(VOICE_AUDIO_PLAYBACK_STOP_POLL_MS));
        }
    }
    return ESP_OK;
}

static uint8_t *alloc_capture_stack(void)
{
    return (uint8_t *)heap_caps_aligned_alloc(
        portBYTE_ALIGNMENT, VOICE_AUDIO_CAPTURE_TASK_STACK_BYTES,
        MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
}

static void free_capture_stack(void)
{
    free(s_capture_stack);
    s_capture_stack = NULL;
}

/* Called with s_ctrl_mutex held. */
static void close_encoder_locked(void)
{
    if (s_enc == NULL) {
        return;
    }
    esp_opus_enc_close(s_enc);
    s_enc = NULL;
    s_opus_out_size = 0u;
    log_heap("encoder closed");
}

/* Called with s_ctrl_mutex held. */
static esp_err_t open_encoder_locked(void)
{
    if (s_enc != NULL) {
        return ESP_OK;
    }

    esp_opus_enc_config_t enc_cfg = ESP_OPUS_ENC_CONFIG_DEFAULT();
    enc_cfg.sample_rate = ESP_AUDIO_SAMPLE_RATE_16K;
    enc_cfg.channel = ESP_AUDIO_MONO;
    enc_cfg.bits_per_sample = ESP_AUDIO_BIT16;
    enc_cfg.bitrate = 16000;
    enc_cfg.frame_duration = ESP_OPUS_ENC_FRAME_DURATION_60_MS;
    enc_cfg.application_mode = ESP_OPUS_ENC_APPLICATION_VOIP;
    enc_cfg.complexity = 0;
    enc_cfg.enable_fec = false;
    enc_cfg.enable_dtx = false;
    enc_cfg.enable_vbr = false;

    esp_audio_err_t aerr = esp_opus_enc_open(&enc_cfg, sizeof(enc_cfg), &s_enc);
    if (aerr != ESP_AUDIO_ERR_OK || s_enc == NULL) {
        ESP_LOGE(TAG, "opus encoder open failed: %d", (int)aerr);
        s_enc = NULL;
        return ESP_FAIL;
    }

    int in_size = 0;
    int out_size = 0;
    aerr = esp_opus_enc_get_frame_size(s_enc, &in_size, &out_size);
    if (aerr != ESP_AUDIO_ERR_OK || in_size <= 0 || out_size <= 0 ||
        (size_t)in_size != s_opus_in_size ||
        (size_t)out_size > VOICE_AUDIO_OPUS_OUT_CAPACITY) {
        ESP_LOGE(TAG, "opus encoder frame size invalid: in=%d out=%d cap=%u", in_size,
                 out_size, (unsigned)VOICE_AUDIO_OPUS_OUT_CAPACITY);
        close_encoder_locked();
        return ESP_ERR_INVALID_SIZE;
    }

    s_opus_out_size = (size_t)out_size;
    s_stats.opus_in_size = (uint32_t)in_size;
    s_stats.opus_out_size = (uint32_t)out_size;
    s_stats.enc_open_heap = (uint32_t)esp_get_free_heap_size();
    ESP_LOGI(TAG, "encoder opened in=%d out=%d heap=%lu min=%lu largest=%lu", in_size,
             out_size, (unsigned long)s_stats.enc_open_heap,
             (unsigned long)heap_internal_min(),
             (unsigned long)heap_internal_largest());
    return ESP_OK;
}

static esp_err_t open_decoder(void)
{
    if (s_dec != NULL) {
        return ESP_OK;
    }

    esp_opus_dec_cfg_t dec_cfg = ESP_OPUS_DEC_CONFIG_DEFAULT();
    dec_cfg.sample_rate = s_playback_rate;
    dec_cfg.channel = ESP_AUDIO_MONO;
    dec_cfg.frame_duration = ESP_OPUS_DEC_FRAME_DURATION_INVALID;
    dec_cfg.self_delimited = false;
    dec_cfg.enable_plc = true;

    esp_audio_err_t aerr = esp_opus_dec_open(&dec_cfg, sizeof(dec_cfg), &s_dec);
    if (aerr != ESP_AUDIO_ERR_OK || s_dec == NULL) {
        ESP_LOGE(TAG, "opus decoder open failed: %d", (int)aerr);
        s_dec = NULL;
        return ESP_FAIL;
    }
    s_stats.dec_open_heap = (uint32_t)esp_get_free_heap_size();
    ESP_LOGI(TAG, "decoder opened rate=%lu heap=%lu min=%lu largest=%lu",
             (unsigned long)s_playback_rate, (unsigned long)s_stats.dec_open_heap,
             (unsigned long)heap_internal_min(),
             (unsigned long)heap_internal_largest());
    return ESP_OK;
}

static void close_decoder(void)
{
    if (s_dec == NULL) {
        return;
    }
    (void)esp_opus_dec_close(s_dec);
    s_dec = NULL;
    log_heap("decoder closed");
}

/*
 * Called with s_play_lock held.  Return ESP_ERR_NO_MEM before creating the
 * playback stack or opening the decoder when the largest internal block cannot
 * satisfy the allocation.  This turns late-stream heap exhaustion into a
 * controlled playback error instead of letting LVGL assert on its next redraw.
 */
static esp_err_t playback_preflight_locked(size_t len, bool *opened_decoder)
{
    *opened_decoder = false;
    const size_t packet_bytes = sizeof(voice_audio_packet_t) + len;
    const uint32_t free_heap = heap_internal_free();
    const uint32_t largest = heap_internal_largest();

    if (voice_audio_playback_can_start(s_playback_phase)) {
        if (s_dec == NULL) {
            if (free_heap < VOICE_AUDIO_DECODER_MIN_FREE_HEAP ||
                largest < VOICE_AUDIO_DECODER_MIN_LARGEST) {
                ESP_LOGE(TAG,
                         "playback preflight failed before decoder: free=%lu min=%lu "
                         "largest=%lu len=%u need_free=%u need_largest=%u",
                         (unsigned long)free_heap, (unsigned long)heap_internal_min(),
                         (unsigned long)largest, (unsigned)len,
                         (unsigned)VOICE_AUDIO_DECODER_MIN_FREE_HEAP,
                         (unsigned)VOICE_AUDIO_DECODER_MIN_LARGEST);
                return ESP_ERR_NO_MEM;
            }
            if (open_decoder() != ESP_OK) {
                ESP_LOGE(TAG,
                         "playback preflight decoder open failed: free=%lu min=%lu largest=%lu",
                         (unsigned long)heap_internal_free(),
                         (unsigned long)heap_internal_min(),
                         (unsigned long)heap_internal_largest());
                return ESP_ERR_NO_MEM;
            }
            *opened_decoder = true;
        }

        const uint32_t free_after = heap_internal_free();
        const uint32_t largest_after = heap_internal_largest();
        const uint32_t need_free = (uint32_t)(VOICE_AUDIO_PLAYBACK_TASK_STACK_BYTES +
                                              packet_bytes + VOICE_AUDIO_PLAY_PACKET_HEADROOM);
        const uint32_t need_largest = (uint32_t)(VOICE_AUDIO_PLAYBACK_TASK_STACK_BYTES +
                                                 VOICE_AUDIO_PLAY_TASK_HEADROOM);
        if (free_after < need_free || largest_after < need_largest) {
            ESP_LOGE(TAG,
                     "playback preflight failed before task: free=%lu min=%lu largest=%lu "
                     "len=%u need_free=%u need_largest=%u stack=%u",
                     (unsigned long)free_after, (unsigned long)heap_internal_min(),
                     (unsigned long)largest_after, (unsigned)len,
                     (unsigned)need_free, (unsigned)need_largest,
                     (unsigned)VOICE_AUDIO_PLAYBACK_TASK_STACK_BYTES);
            return ESP_ERR_NO_MEM;
        }
        return ESP_OK;
    }

    const uint32_t need_free = (uint32_t)(packet_bytes + VOICE_AUDIO_PLAY_PACKET_HEADROOM);
    const uint32_t need_largest = (uint32_t)(packet_bytes + 512u);
    if (free_heap < need_free || largest < need_largest) {
        ESP_LOGE(TAG,
                 "playback preflight failed before queue: free=%lu min=%lu largest=%lu "
                 "len=%u need_free=%u need_largest=%u",
                 (unsigned long)free_heap, (unsigned long)heap_internal_min(),
                 (unsigned long)largest, (unsigned)len,
                 (unsigned)need_free, (unsigned)need_largest);
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

static void capture_task(void *arg)
{
    (void)arg;
    bool error_reported = false;
    uint32_t timestamp_ms = (uint32_t)(esp_timer_get_time() / 1000);

    s_listen_running = true;
    xSemaphoreGive(s_listen_started_sem);
    emit_event(VOICE_AUDIO_EV_LISTEN_STARTED);

    while (!s_listen_stop_requested) {
        esp_err_t read_err;
        if (s_capture_buf) {
            read_err = bsp_audio_read(s_capture_buf, s_capture_bytes);
        } else {
            read_err = bsp_audio_read(s_opus_in, s_opus_in_size);
        }
        if (read_err != ESP_OK) {
            stats_add(&s_stats.capture_read_errors);
            if (!error_reported) {
                error_reported = true;
                ESP_LOGE(TAG, "capture read failed: %s", esp_err_to_name(read_err));
                emit_event(VOICE_AUDIO_EV_ERROR);
            }
            vTaskDelay(pdMS_TO_TICKS(VOICE_AUDIO_RETRY_DELAY_MS));
            continue;
        }

        if (s_capture_buf) {
            size_t produced = voice_audio_downsample_3_2(
                (const int16_t *)s_capture_buf, s_capture_bytes / sizeof(int16_t),
                (int16_t *)s_opus_in, s_opus_in_size / sizeof(int16_t));
            if (produced != s_opus_in_size / sizeof(int16_t)) {
                stats_add(&s_stats.encode_errors);
                timestamp_ms = voice_audio_timestamp_advance(timestamp_ms);
                continue;
            }
        }

        esp_audio_enc_in_frame_t in_frame = {
            .buffer = s_opus_in,
            .len = (uint32_t)s_opus_in_size,
        };
        esp_audio_enc_out_frame_t out_frame = {
            .buffer = s_opus_out,
            .len = (uint32_t)s_opus_out_size,
        };
        esp_audio_err_t enc_err = esp_opus_enc_process(s_enc, &in_frame, &out_frame);
        if (enc_err != ESP_AUDIO_ERR_OK || out_frame.encoded_bytes == 0u ||
            out_frame.encoded_bytes > s_opus_out_size) {
            stats_add(&s_stats.encode_errors);
            if (!error_reported) {
                error_reported = true;
                emit_event(VOICE_AUDIO_EV_ERROR);
            }
            timestamp_ms = voice_audio_timestamp_advance(timestamp_ms);
            continue;
        }

        error_reported = false;
        stats_add(&s_stats.capture_frames);

        bool sent = false;
        if (s_cfg.send_opus) {
            sent = s_cfg.send_opus(s_opus_out, out_frame.encoded_bytes, timestamp_ms,
                                   s_cfg.ctx);
        }
        if (!sent) {
            stats_add(&s_stats.send_failures);
        }
        timestamp_ms = voice_audio_timestamp_advance(timestamp_ms);
    }

    s_listen_running = false;
    s_stats.capture_stack_hwm = (uint32_t)uxTaskGetStackHighWaterMark(NULL);
    ESP_LOGI(TAG, "capture stopped frames=%lu errors=%lu stack hwm=%u",
             (unsigned long)s_stats.capture_frames,
             (unsigned long)s_stats.capture_read_errors,
             (unsigned)s_stats.capture_stack_hwm);
    emit_event(VOICE_AUDIO_EV_LISTEN_STOPPED);
    xSemaphoreGive(s_listen_stopped_sem);
    vTaskDelete(NULL);
}

/*
 * Ends the current playback task if no new packet is pending. The task closes
 * the decoder, marks itself EXITED under s_play_lock, and parks so a caller
 * deletes it and frees s_playback_stack synchronously instead of waiting on
 * the FreeRTOS IDLE task.
 */
static void playback_park_forever(void)
{
    for (;;) {
        (void)ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    }
}

static bool playback_try_exit(uint32_t generation)
{
    close_decoder();
    s_play_active = false;
    s_stats.playback_stack_hwm = (uint32_t)uxTaskGetStackHighWaterMark(NULL);

    if (xSemaphoreTake(s_play_lock, portMAX_DELAY) != pdTRUE) {
        return false;
    }
    bool should_exit = s_deinitializing ||
                       s_playback_phase == VOICE_AUDIO_PLAYBACK_STOPPING ||
                       (uxQueueMessagesWaiting(s_play_queue) == 0u &&
                        s_play_generation == generation);
    if (should_exit) {
        s_playback_phase = voice_audio_playback_on_task_exit(s_playback_phase);
        xSemaphoreGive(s_playback_exited_sem);
    }
    xSemaphoreGive(s_play_lock);

    if (!should_exit) {
        return false;
    }
    playback_park_forever();
    return true;
}

static void playback_task(void *arg)
{
    (void)arg;
    voice_audio_packet_t *current = NULL;
    size_t current_offset = 0;
    bool active = false;
    bool error_reported = false;
    uint32_t generation = s_play_generation;

    for (;;) {
        if (s_deinitializing) {
            break;
        }

        uint32_t now_generation = s_play_generation;
        if (now_generation != generation) {
            generation = now_generation;
            voice_audio_ring_reset(&s_ring);
            if (current) {
                free(current);
                current = NULL;
                current_offset = 0;
            }
            active = false;
            if (playback_try_exit(generation)) {
                return;
            }
            continue;
        }

        if (voice_audio_ring_count(&s_ring) > 0u) {
            size_t seg_len = 0;
            const uint8_t *seg = voice_audio_ring_peek(&s_ring, &seg_len);
            if (!seg || seg_len == 0u) {
                voice_audio_ring_reset(&s_ring);
                continue;
            }
            size_t chunk = seg_len < s_write_chunk_bytes ? seg_len : s_write_chunk_bytes;
            if (s_play_generation != generation) {
                continue;
            }
            esp_err_t write_err = bsp_audio_write(seg, chunk);
            if (write_err != ESP_OK) {
                stats_add(&s_stats.play_write_errors);
                if (!error_reported) {
                    error_reported = true;
                    emit_event(VOICE_AUDIO_EV_ERROR);
                }
                vTaskDelay(pdMS_TO_TICKS(VOICE_AUDIO_WRITE_RETRY_DELAY_MS));
            } else {
                error_reported = false;
            }
            voice_audio_ring_consume(&s_ring, chunk);
            continue;
        }

        if (current) {
            if (s_play_generation != generation) {
                continue;
            }
            if (current->kind == VOICE_AUDIO_PACKET_PCM) {
                size_t remaining = current->len - current_offset;
                size_t written = voice_audio_ring_write(&s_ring, current->data + current_offset,
                                                        remaining);
                current_offset += written;
                if (current_offset >= current->len) {
                    free(current);
                    current = NULL;
                    current_offset = 0;
                } else if (written == 0u) {
                    vTaskDelay(1);
                }
                continue;
            }
            if (open_decoder() != ESP_OK) {
                stats_add(&s_stats.play_decode_errors);
                if (!error_reported) {
                    error_reported = true;
                    emit_event(VOICE_AUDIO_EV_ERROR);
                }
                free(current);
                current = NULL;
                current_offset = 0;
                continue;
            }
            esp_audio_dec_in_raw_t raw = {
                .buffer = current->data + current_offset,
                .len = current->len - (uint32_t)current_offset,
                .consumed = 0u,
                .frame_recover = ESP_AUDIO_DEC_RECOVERY_NONE,
            };
            esp_audio_dec_out_frame_t out = {
                .buffer = s_decode_buf,
                .len = (uint32_t)s_decode_bytes,
                .needed_size = 0u,
                .decoded_size = 0u,
            };
            esp_audio_dec_info_t info = {0};
            esp_audio_err_t dec_err = esp_opus_dec_decode(s_dec, &raw, &out, &info);
            if (dec_err == ESP_AUDIO_ERR_OK && raw.consumed > 0u && out.decoded_size > 0u &&
                out.decoded_size <= s_decode_bytes) {
                current_offset += raw.consumed;
                if (current_offset >= current->len) {
                    free(current);
                    current = NULL;
                    current_offset = 0;
                }
                if (s_play_generation != generation) {
                    continue;
                }
                size_t written = voice_audio_ring_write(&s_ring, s_decode_buf, out.decoded_size);
                if (written != out.decoded_size) {
                    stats_add(&s_stats.play_write_errors);
                    voice_audio_ring_reset(&s_ring);
                }
            } else {
                stats_add(&s_stats.play_decode_errors);
                (void)esp_opus_dec_reset(s_dec);
                free(current);
                current = NULL;
                current_offset = 0;
            }
            continue;
        }

        if (active) {
            voice_audio_packet_t *pkt = NULL;
            if (xQueueReceive(s_play_queue, &pkt, 0) == pdTRUE) {
                if (pkt) {
                    if (pkt->generation != generation) {
                        stats_add(&s_stats.play_dropped);
                        free(pkt);
                    } else {
                        current = pkt;
                        current_offset = 0;
                    }
                }
                continue;
            }

            bool interrupted = false;
            TickType_t start = xTaskGetTickCount();
            TickType_t margin = pdMS_TO_TICKS(VOICE_AUDIO_DMA_MARGIN_MS);
            while ((xTaskGetTickCount() - start) < margin) {
                if (s_play_generation != generation) {
                    interrupted = true;
                    break;
                }
                if (xQueueReceive(s_play_queue, &pkt, pdMS_TO_TICKS(5)) == pdTRUE) {
                    if (pkt) {
                        if (pkt->generation != generation) {
                            stats_add(&s_stats.play_dropped);
                            free(pkt);
                        } else {
                            current = pkt;
                            current_offset = 0;
                        }
                    }
                    interrupted = true;
                    break;
                }
            }
            if (interrupted) {
                continue;
            }

            if (s_stream_active) {
                /* A streamed TTS download may pause between PCM chunks. */
                continue;
            }

            portENTER_CRITICAL(&s_state_mux);
            if (s_play_generation != generation) {
                portEXIT_CRITICAL(&s_state_mux);
                continue;
            }
            active = false;
            s_play_active = false;
            portEXIT_CRITICAL(&s_state_mux);

            emit_event(VOICE_AUDIO_EV_PLAYBACK_DONE);

            /* Keep the task briefly for the next sentence, then release RAM. */
            if (xQueueReceive(s_play_queue, &pkt, pdMS_TO_TICKS(VOICE_AUDIO_PLAYBACK_IDLE_EXIT_MS)) ==
                pdTRUE) {
                if (pkt) {
                    if (pkt->generation != generation) {
                        stats_add(&s_stats.play_dropped);
                        free(pkt);
                    } else {
                        active = true;
                        s_play_active = true;
                        current = pkt;
                        current_offset = 0;
                    }
                }
                continue;
            }
            if (playback_try_exit(generation)) {
                return;
            }
            continue;
        }

        voice_audio_packet_t *pkt = NULL;
        if (xQueueReceive(s_play_queue, &pkt, pdMS_TO_TICKS(VOICE_AUDIO_PLAYBACK_IDLE_EXIT_MS)) !=
            pdTRUE) {
            if (playback_try_exit(generation)) {
                return;
            }
            continue;
        }
        if (!pkt) {
            continue;
        }

        bool stale = false;
        portENTER_CRITICAL(&s_state_mux);
        if (pkt->generation != s_play_generation) {
            stale = true;
        } else {
            active = true;
            s_play_active = true;
            generation = s_play_generation;
        }
        portEXIT_CRITICAL(&s_state_mux);
        if (stale) {
            stats_add(&s_stats.play_dropped);
            free(pkt);
            continue;
        }
        current = pkt;
        current_offset = 0;
    }

    if (current) {
        free(current);
    }
    close_decoder();
    voice_audio_ring_reset(&s_ring);
    s_play_active = false;
    s_stats.playback_stack_hwm = (uint32_t)uxTaskGetStackHighWaterMark(NULL);
    if (xSemaphoreTake(s_play_lock, portMAX_DELAY) == pdTRUE) {
        s_playback_phase = voice_audio_playback_on_task_exit(s_playback_phase);
        xSemaphoreGive(s_playback_exited_sem);
        xSemaphoreGive(s_play_lock);
    }
    playback_park_forever();
}

static void cleanup_partial(void)
{
    if (s_capture_task) {
        vTaskDelete(s_capture_task);
        s_capture_task = NULL;
    }
    free_capture_stack();
    if (s_playback_task) {
        vTaskDelete(s_playback_task);
        s_playback_task = NULL;
    }
    free_playback_stack();
    close_encoder_locked();
    close_decoder();
    if (s_play_queue) {
        voice_audio_packet_t *pkt = NULL;
        while (xQueueReceive(s_play_queue, &pkt, 0) == pdTRUE) {
            free(pkt);
        }
        vQueueDelete(s_play_queue);
        s_play_queue = NULL;
    }
    if (s_ctrl_mutex) {
        vSemaphoreDelete(s_ctrl_mutex);
        s_ctrl_mutex = NULL;
    }
    if (s_play_lock) {
        vSemaphoreDelete(s_play_lock);
        s_play_lock = NULL;
    }
    if (s_listen_started_sem) {
        vSemaphoreDelete(s_listen_started_sem);
        s_listen_started_sem = NULL;
    }
    if (s_listen_stopped_sem) {
        vSemaphoreDelete(s_listen_stopped_sem);
        s_listen_stopped_sem = NULL;
    }
    if (s_playback_exited_sem) {
        vSemaphoreDelete(s_playback_exited_sem);
        s_playback_exited_sem = NULL;
    }
    free(s_opus_in);
    s_opus_in = NULL;
    s_opus_in_size = 0u;
    free(s_opus_out);
    s_opus_out = NULL;
    s_opus_out_size = 0u;
    free(s_capture_buf);
    s_capture_buf = NULL;
    s_capture_bytes = 0u;
    free(s_decode_buf);
    s_decode_buf = NULL;
    s_decode_bytes = 0u;
    free(s_ring_storage);
    s_ring_storage = NULL;
    memset(&s_ring, 0, sizeof(s_ring));
    s_play_active = false;
    s_playback_phase = VOICE_AUDIO_PLAYBACK_IDLE;
    s_stream_active = false;
    s_pcm_writer_active = false;
    s_listen_running = false;
    s_listen_resources_busy = false;
    s_listen_stop_requested = false;
    (void)bsp_audio_sleep();
}

esp_err_t voice_audio_init(const voice_audio_config_t *cfg)
{
    if (!cfg) {
        return ESP_ERR_INVALID_ARG;
    }
    if (s_initialized) {
        return ESP_ERR_INVALID_STATE;
    }

    memset(&s_stats, 0, sizeof(s_stats));
    memset(&s_ring, 0, sizeof(s_ring));
    s_cfg = *cfg;
    s_volume = voice_audio_clamp_volume(cfg->initial_volume);
    s_deinitializing = false;
    s_listen_running = false;
    s_listen_resources_busy = false;
    s_listen_stop_requested = false;
    s_play_active = false;
    s_stream_active = false;
    s_pcm_writer_active = false;
    s_play_generation = 0u;
    s_enc = NULL;
    s_dec = NULL;
    s_opus_in = NULL;
    s_opus_out = NULL;
    s_capture_buf = NULL;
    s_decode_buf = NULL;
    s_ring_storage = NULL;
    s_capture_stack = NULL;
    s_playback_stack = NULL;
    s_play_queue = NULL;
    s_ctrl_mutex = NULL;
    s_play_lock = NULL;
    s_listen_started_sem = NULL;
    s_listen_stopped_sem = NULL;
    s_playback_exited_sem = NULL;
    s_capture_task = NULL;
    s_playback_task = NULL;
    s_playback_phase = VOICE_AUDIO_PLAYBACK_IDLE;

    s_stats.heap_before_init = (uint32_t)esp_get_free_heap_size();

    esp_err_t err = bsp_audio_init();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "bsp_audio_init failed: %s", esp_err_to_name(err));
        return err;
    }
    err = bsp_audio_wake();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "bsp_audio_wake failed: %s", esp_err_to_name(err));
        return err;
    }

    err = bsp_audio_set_format(VOICE_AUDIO_PREFERRED_RATE_HZ, 16, 1);
    if (err == ESP_OK) {
        s_playback_rate = VOICE_AUDIO_PREFERRED_RATE_HZ;
    } else {
        ESP_LOGW(TAG, "24 kHz format failed (%s), falling back to 16 kHz", esp_err_to_name(err));
        err = bsp_audio_set_format(VOICE_AUDIO_FALLBACK_RATE_HZ, 16, 1);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "audio format init failed: %s", esp_err_to_name(err));
            return err;
        }
        s_playback_rate = VOICE_AUDIO_FALLBACK_RATE_HZ;
    }
    bsp_audio_set_volume(s_volume);
    s_stats.playback_rate_hz = s_playback_rate;

    s_opus_in_size = voice_audio_pcm_bytes_for_ms(VOICE_AUDIO_ENCODE_RATE_HZ, VOICE_AUDIO_FRAME_MS);
    s_opus_out_size = 0u;
    s_decode_bytes = voice_audio_pcm_bytes_for_ms(s_playback_rate, VOICE_AUDIO_FRAME_MS);
    s_write_chunk_bytes = voice_audio_pcm_bytes_for_ms(s_playback_rate,
                                                       VOICE_AUDIO_WRITE_CHUNK_MS);
    s_capture_bytes = (s_playback_rate == VOICE_AUDIO_PREFERRED_RATE_HZ)
                          ? voice_audio_pcm_bytes_for_ms(s_playback_rate,
                                                         VOICE_AUDIO_FRAME_MS)
                          : 0u;
    s_stats.decode_buf_size = (uint32_t)s_decode_bytes;

    s_opus_in = malloc(s_opus_in_size);
    s_opus_out = malloc(VOICE_AUDIO_OPUS_OUT_CAPACITY);
    s_decode_buf = malloc(s_decode_bytes);
    s_ring_storage = malloc(VOICE_AUDIO_RING_BYTES);
    if (s_capture_bytes > 0u) {
        s_capture_buf = malloc(s_capture_bytes);
    }
    if (!s_opus_in || !s_opus_out || !s_decode_buf || !s_ring_storage ||
        (s_capture_bytes > 0u && !s_capture_buf)) {
        ESP_LOGE(TAG, "audio buffer allocation failed");
        cleanup_partial();
        return ESP_ERR_NO_MEM;
    }
    if (!voice_audio_ring_init(&s_ring, s_ring_storage, VOICE_AUDIO_RING_BYTES)) {
        cleanup_partial();
        return ESP_FAIL;
    }

    s_play_queue = xQueueCreate(VOICE_AUDIO_QUEUE_DEPTH, sizeof(voice_audio_packet_t *));
    s_ctrl_mutex = xSemaphoreCreateMutex();
    s_play_lock = xSemaphoreCreateMutex();
    s_listen_started_sem = xSemaphoreCreateBinary();
    s_listen_stopped_sem = xSemaphoreCreateBinary();
    s_playback_exited_sem = xSemaphoreCreateBinary();
    if (!s_play_queue || !s_ctrl_mutex || !s_play_lock || !s_listen_started_sem ||
        !s_listen_stopped_sem || !s_playback_exited_sem) {
        ESP_LOGE(TAG, "audio sync allocation failed");
        cleanup_partial();
        return ESP_ERR_NO_MEM;
    }

    s_stats.heap_after_init = (uint32_t)esp_get_free_heap_size();
    s_initialized = true;
    ESP_LOGI(TAG, "ready rate=%u heap=%u (lazy codecs/tasks)", (unsigned)s_playback_rate,
             (unsigned)s_stats.heap_after_init);
    return ESP_OK;
}

esp_err_t voice_audio_deinit(void)
{
    if (!s_initialized) {
        return ESP_OK;
    }
    s_deinitializing = true;

    esp_err_t err = voice_audio_stop_listen();
    if (err != ESP_OK) {
        s_deinitializing = false;
        return err;
    }

    playback_reap_info_t reap_info = {0};
    bool playback_alive = false;
    if (s_play_lock) {
        if (xSemaphoreTake(s_play_lock, pdMS_TO_TICKS(100)) != pdTRUE) {
            s_deinitializing = false;
            return ESP_ERR_TIMEOUT;
        }
        reap_playback_task_locked(&reap_info);
        if (voice_audio_playback_is_alive(s_playback_phase)) {
            s_playback_phase = voice_audio_playback_on_stop_request(s_playback_phase);
            playback_alive = true;
        }
        xSemaphoreGive(s_play_lock);
        log_playback_reap(&reap_info);
    }
    portENTER_CRITICAL(&s_state_mux);
    s_play_generation++;
    s_play_active = false;
    s_stream_active = false;
    portEXIT_CRITICAL(&s_state_mux);
    voice_audio_packet_t *pkt = NULL;
    while (s_play_queue && xQueueReceive(s_play_queue, &pkt, 0) == pdTRUE) {
        free(pkt);
    }
    if (playback_alive) {
        if (xSemaphoreTake(s_playback_exited_sem, pdMS_TO_TICKS(VOICE_AUDIO_DEINIT_WAIT_MS)) !=
            pdTRUE) {
            ESP_LOGE(TAG, "playback task did not stop");
            s_deinitializing = false;
            return ESP_ERR_TIMEOUT;
        }
        if (xSemaphoreTake(s_play_lock, pdMS_TO_TICKS(100)) == pdTRUE) {
            reap_playback_task_locked(&reap_info);
            xSemaphoreGive(s_play_lock);
            log_playback_reap(&reap_info);
        }
    }
    TickType_t writer_start = xTaskGetTickCount();
    for (;;) {
        portENTER_CRITICAL(&s_state_mux);
        bool writer_active = s_pcm_writer_active;
        portEXIT_CRITICAL(&s_state_mux);
        if (!writer_active) {
            break;
        }
        if ((xTaskGetTickCount() - writer_start) >= pdMS_TO_TICKS(VOICE_AUDIO_DEINIT_WAIT_MS)) {
            ESP_LOGE(TAG, "PCM playback did not stop");
            s_deinitializing = false;
            return ESP_ERR_TIMEOUT;
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }

    close_encoder_locked();
    close_decoder();
    if (s_play_queue) {
        while (xQueueReceive(s_play_queue, &pkt, 0) == pdTRUE) {
            free(pkt);
        }
        vQueueDelete(s_play_queue);
        s_play_queue = NULL;
    }
    if (s_ctrl_mutex) {
        vSemaphoreDelete(s_ctrl_mutex);
        s_ctrl_mutex = NULL;
    }
    if (s_play_lock) {
        vSemaphoreDelete(s_play_lock);
        s_play_lock = NULL;
    }
    if (s_listen_started_sem) {
        vSemaphoreDelete(s_listen_started_sem);
        s_listen_started_sem = NULL;
    }
    if (s_listen_stopped_sem) {
        vSemaphoreDelete(s_listen_stopped_sem);
        s_listen_stopped_sem = NULL;
    }
    if (s_playback_exited_sem) {
        vSemaphoreDelete(s_playback_exited_sem);
        s_playback_exited_sem = NULL;
    }
    free(s_opus_in);
    s_opus_in = NULL;
    s_opus_in_size = 0u;
    free(s_opus_out);
    s_opus_out = NULL;
    s_opus_out_size = 0u;
    free(s_capture_buf);
    s_capture_buf = NULL;
    s_capture_bytes = 0u;
    free(s_decode_buf);
    s_decode_buf = NULL;
    s_decode_bytes = 0u;
    free(s_ring_storage);
    s_ring_storage = NULL;
    memset(&s_ring, 0, sizeof(s_ring));
    s_listen_running = false;
    s_listen_resources_busy = false;
    s_listen_stop_requested = false;
    s_play_active = false;
    s_playback_phase = VOICE_AUDIO_PLAYBACK_IDLE;
    free_playback_stack();
    s_pcm_writer_active = false;

    esp_err_t sleep_err = bsp_audio_sleep();
    if (sleep_err != ESP_OK) {
        ESP_LOGW(TAG, "bsp_audio_sleep failed: %s", esp_err_to_name(sleep_err));
    }
    s_initialized = false;
    s_deinitializing = false;
    log_heap("released");
    return ESP_OK;
}

esp_err_t voice_audio_start_listen(void)
{
    if (!s_initialized || s_deinitializing || !s_ctrl_mutex) {
        return ESP_ERR_INVALID_STATE;
    }
    esp_err_t err = stop_playback_for_listen();
    if (err != ESP_OK) {
        return err;
    }
    if (xSemaphoreTake(s_ctrl_mutex, pdMS_TO_TICKS(VOICE_AUDIO_CTRL_LOCK_TIMEOUT_MS)) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }

    if (s_listen_resources_busy) {
        ESP_LOGI(TAG,
                 "listen waits for previous stop: free=%lu min=%lu largest=%lu",
                 (unsigned long)heap_internal_free(),
                 (unsigned long)heap_internal_min(),
                 (unsigned long)heap_internal_largest());
        if (xSemaphoreTake(s_listen_stopped_sem,
                           pdMS_TO_TICKS(VOICE_AUDIO_PLAYBACK_LISTEN_STOP_WAIT_MS)) != pdTRUE) {
            ESP_LOGE(TAG, "previous capture task still stopping");
            xSemaphoreGive(s_ctrl_mutex);
            return ESP_ERR_TIMEOUT;
        }
        vTaskDelay(pdMS_TO_TICKS(1));
        close_encoder_locked();
        free_capture_stack();
        s_capture_task = NULL;
        s_listen_resources_busy = false;
    }

    if (s_capture_task != NULL) {
        if (s_listen_running && !s_listen_stop_requested) {
            xSemaphoreGive(s_ctrl_mutex);
            return ESP_OK;
        }
        s_listen_stop_requested = true;
        if (xSemaphoreTake(s_listen_stopped_sem, pdMS_TO_TICKS(200)) != pdTRUE) {
            s_listen_resources_busy = true;
            ESP_LOGE(TAG, "stale capture task did not stop");
            xSemaphoreGive(s_ctrl_mutex);
            return ESP_ERR_TIMEOUT;
        }
        vTaskDelay(pdMS_TO_TICKS(1));
        close_encoder_locked();
        free_capture_stack();
        s_capture_task = NULL;
    }

    uint32_t heap_before_encoder = heap_internal_free();
    err = open_encoder_locked();
    uint32_t heap_after_encoder = heap_internal_free();
    if (err == ESP_OK) {
        uint32_t stack_free_before = heap_internal_free();
        uint32_t stack_largest_before = heap_internal_largest();
        s_capture_stack = alloc_capture_stack();
        ESP_LOGI(TAG,
                 "capture stack alloc: size=%u free_before=%lu largest_before=%lu free_after=%lu largest_after=%lu",
                 (unsigned)VOICE_AUDIO_CAPTURE_TASK_STACK_BYTES,
                 (unsigned long)stack_free_before,
                 (unsigned long)stack_largest_before,
                 (unsigned long)heap_internal_free(),
                 (unsigned long)heap_internal_largest());
        if (s_capture_stack == NULL) {
            ESP_LOGW(TAG,
                     "capture stack alloc after encoder failed: free=%lu min=%lu largest=%lu; retry before encoder",
                     (unsigned long)heap_internal_free(),
                     (unsigned long)heap_internal_min(),
                     (unsigned long)heap_internal_largest());
            close_encoder_locked();
            err = ESP_ERR_NO_MEM;
        }
    } else {
        ESP_LOGW(TAG,
                 "listen encoder open failed: %s free=%lu min=%lu largest=%lu stack=%u; retry with capture stack first",
                 esp_err_to_name(err),
                 (unsigned long)heap_before_encoder,
                 (unsigned long)heap_internal_min(),
                 (unsigned long)heap_internal_largest(),
                 (unsigned)VOICE_AUDIO_CAPTURE_TASK_STACK_BYTES);
    }
    if (err != ESP_OK) {
        close_encoder_locked();
        free_capture_stack();
        uint32_t stack_free_before = heap_internal_free();
        uint32_t stack_largest_before = heap_internal_largest();
        s_capture_stack = alloc_capture_stack();
        ESP_LOGI(TAG,
                 "capture stack alloc retry: size=%u free_before=%lu largest_before=%lu free_after=%lu largest_after=%lu",
                 (unsigned)VOICE_AUDIO_CAPTURE_TASK_STACK_BYTES,
                 (unsigned long)stack_free_before,
                 (unsigned long)stack_largest_before,
                 (unsigned long)heap_internal_free(),
                 (unsigned long)heap_internal_largest());
        if (s_capture_stack != NULL) {
            heap_before_encoder = heap_internal_free();
            err = open_encoder_locked();
            heap_after_encoder = heap_internal_free();
            if (err != ESP_OK) {
                ESP_LOGE(TAG,
                         "listen encoder open after stack alloc failed: %s free=%lu min=%lu largest=%lu stack=%u",
                         esp_err_to_name(err),
                         (unsigned long)heap_internal_free(),
                         (unsigned long)heap_internal_min(),
                         (unsigned long)heap_internal_largest(),
                         (unsigned)VOICE_AUDIO_CAPTURE_TASK_STACK_BYTES);
                free_capture_stack();
            }
        } else {
            ESP_LOGE(TAG,
                     "capture stack allocation failed: %s free=%lu min=%lu largest=%lu stack=%u",
                     esp_err_to_name(ESP_ERR_NO_MEM),
                     (unsigned long)heap_internal_free(),
                     (unsigned long)heap_internal_min(),
                     (unsigned long)heap_internal_largest(),
                     (unsigned)VOICE_AUDIO_CAPTURE_TASK_STACK_BYTES);
            err = ESP_ERR_NO_MEM;
        }
    }
    if (err != ESP_OK) {
        close_encoder_locked();
        free_capture_stack();
        xSemaphoreGive(s_ctrl_mutex);
        return err;
    }

    while (xSemaphoreTake(s_listen_started_sem, 0) == pdTRUE) {
    }
    while (xSemaphoreTake(s_listen_stopped_sem, 0) == pdTRUE) {
    }
    s_listen_stop_requested = false;
    s_capture_task = xTaskCreateStatic(capture_task, "va_capture",
                                       VOICE_AUDIO_CAPTURE_TASK_STACK_BYTES, NULL,
                                       VOICE_AUDIO_CAPTURE_TASK_PRIORITY,
                                       (StackType_t *)s_capture_stack, &s_capture_tcb);
    if (s_capture_task == NULL) {
        ESP_LOGE(TAG,
                 "capture task create failed: %s stack=%u before=%lu after_encoder=%lu free=%lu min=%lu largest=%lu",
                 esp_err_to_name(ESP_ERR_NO_MEM),
                 (unsigned)VOICE_AUDIO_CAPTURE_TASK_STACK_BYTES,
                 (unsigned long)heap_before_encoder,
                 (unsigned long)heap_after_encoder,
                 (unsigned long)heap_internal_free(),
                 (unsigned long)heap_internal_min(),
                 (unsigned long)heap_internal_largest());
        free_capture_stack();
        close_encoder_locked();
        xSemaphoreGive(s_ctrl_mutex);
        return ESP_ERR_NO_MEM;
    }
    if (xSemaphoreTake(s_listen_started_sem,
                       pdMS_TO_TICKS(VOICE_AUDIO_LISTEN_START_TIMEOUT_MS)) != pdTRUE) {
        s_listen_stop_requested = true;
        if (xSemaphoreTake(s_listen_stopped_sem,
                           pdMS_TO_TICKS(VOICE_AUDIO_LISTEN_STOP_TIMEOUT_MS)) == pdTRUE) {
            vTaskDelay(pdMS_TO_TICKS(1));
            close_encoder_locked();
            s_capture_task = NULL;
            free_capture_stack();
        } else {
            s_listen_resources_busy = true;
        }
        ESP_LOGE(TAG, "listen start timeout free=%lu min=%lu largest=%lu",
                 (unsigned long)heap_internal_free(),
                 (unsigned long)heap_internal_min(),
                 (unsigned long)heap_internal_largest());
        xSemaphoreGive(s_ctrl_mutex);
        return ESP_ERR_TIMEOUT;
    }
    ESP_LOGI(TAG,
             "listen start heap: before=%lu after_encoder=%lu free=%lu min=%lu largest=%lu stack=%u",
             (unsigned long)heap_before_encoder, (unsigned long)heap_after_encoder,
             (unsigned long)heap_internal_free(),
             (unsigned long)heap_internal_min(),
             (unsigned long)heap_internal_largest(),
             (unsigned)VOICE_AUDIO_CAPTURE_TASK_STACK_BYTES);
    xSemaphoreGive(s_ctrl_mutex);
    return ESP_OK;
}

esp_err_t voice_audio_stop_listen(void)
{
    if (!s_initialized || !s_ctrl_mutex) {
        return ESP_ERR_INVALID_STATE;
    }
    if (xSemaphoreTake(s_ctrl_mutex, pdMS_TO_TICKS(VOICE_AUDIO_CTRL_LOCK_TIMEOUT_MS)) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }
    if (s_capture_task == NULL) {
        close_encoder_locked();
        free_capture_stack();
        s_listen_resources_busy = false;
        xSemaphoreGive(s_ctrl_mutex);
        return ESP_OK;
    }
    s_listen_stop_requested = true;
    if (xSemaphoreTake(s_listen_stopped_sem,
                       pdMS_TO_TICKS(VOICE_AUDIO_LISTEN_STOP_TIMEOUT_MS)) != pdTRUE) {
        s_listen_resources_busy = true;
        ESP_LOGE(TAG, "listen stop timeout");
        xSemaphoreGive(s_ctrl_mutex);
        return ESP_ERR_TIMEOUT;
    }
    vTaskDelay(pdMS_TO_TICKS(1));
    close_encoder_locked();
    s_capture_task = NULL;
    s_listen_resources_busy = false;
    free_capture_stack();
    xSemaphoreGive(s_ctrl_mutex);
    return ESP_OK;
}

esp_err_t voice_audio_play_opus(const uint8_t *data, size_t len, uint32_t sample_rate,
                                uint32_t timestamp_ms)
{
    if (!s_initialized || s_deinitializing || !s_play_queue) {
        return ESP_ERR_INVALID_STATE;
    }
    if (!data || len == 0u) {
        return ESP_ERR_INVALID_ARG;
    }
    if (len > VOICE_AUDIO_MAX_PACKET_BYTES) {
        stats_add(&s_stats.play_dropped);
        return ESP_ERR_INVALID_SIZE;
    }
    if (sample_rate != 0u && !voice_audio_is_supported_opus_rate(sample_rate)) {
        stats_add(&s_stats.play_dropped);
        return ESP_ERR_INVALID_ARG;
    }

    if (xSemaphoreTake(s_play_lock, pdMS_TO_TICKS(VOICE_AUDIO_PLAY_LOCK_TIMEOUT_MS)) != pdTRUE) {
        stats_add(&s_stats.play_dropped);
        return ESP_ERR_TIMEOUT;
    }
    if (!s_initialized || s_deinitializing) {
        xSemaphoreGive(s_play_lock);
        stats_add(&s_stats.play_dropped);
        return ESP_ERR_INVALID_STATE;
    }

    playback_reap_info_t reap_info = {0};
    reap_playback_task_locked(&reap_info);
    if (!voice_audio_playback_accepts_packets(s_playback_phase)) {
        xSemaphoreGive(s_play_lock);
        log_playback_reap(&reap_info);
        stats_add(&s_stats.play_dropped);
        return ESP_ERR_INVALID_STATE;
    }

    bool opened_decoder = false;
    esp_err_t preflight_err = playback_preflight_locked(len, &opened_decoder);
    if (preflight_err != ESP_OK) {
        if (opened_decoder) {
            close_decoder();
        }
        xSemaphoreGive(s_play_lock);
        log_playback_reap(&reap_info);
        stats_add(&s_stats.play_dropped);
        return preflight_err;
    }

    voice_audio_packet_t *pkt = malloc(sizeof(*pkt) + len);
    if (!pkt) {
        if (opened_decoder) {
            close_decoder();
        }
        xSemaphoreGive(s_play_lock);
        log_playback_reap(&reap_info);
        stats_add(&s_stats.play_dropped);
        return ESP_ERR_NO_MEM;
    }
    pkt->len = (uint32_t)len;
    pkt->sample_rate = sample_rate;
    pkt->timestamp_ms = timestamp_ms;
    pkt->kind = VOICE_AUDIO_PACKET_OPUS;
    portENTER_CRITICAL(&s_state_mux);
    pkt->generation = s_play_generation;
    portEXIT_CRITICAL(&s_state_mux);
    memcpy(pkt->data, data, len);

    bool created_task = false;
    if (voice_audio_playback_can_start(s_playback_phase)) {
        while (xSemaphoreTake(s_playback_exited_sem, 0) == pdTRUE) {
        }
        s_playback_stack = alloc_playback_stack();
        if (s_playback_stack != NULL) {
            s_playback_task = xTaskCreateStatic(
                playback_task, "va_playback", VOICE_AUDIO_PLAYBACK_TASK_STACK_BYTES, NULL,
                VOICE_AUDIO_PLAYBACK_TASK_PRIORITY, (StackType_t *)s_playback_stack,
                &s_playback_tcb);
        }
        if (s_playback_stack == NULL || s_playback_task == NULL) {
            s_playback_task = NULL;
            free_playback_stack();
            ESP_LOGE(TAG,
                     "playback task create failed: %s stack=%u free=%lu min=%lu largest=%lu",
                     esp_err_to_name(ESP_ERR_NO_MEM),
                     (unsigned)VOICE_AUDIO_PLAYBACK_TASK_STACK_BYTES,
                     (unsigned long)heap_internal_free(),
                     (unsigned long)heap_internal_min(),
                     (unsigned long)heap_internal_largest());
            if (opened_decoder) {
                close_decoder();
            }
            xSemaphoreGive(s_play_lock);
            log_playback_reap(&reap_info);
            stats_add(&s_stats.play_dropped);
            free(pkt);
            return ESP_ERR_NO_MEM;
        }
        s_playback_phase = voice_audio_playback_on_create(s_playback_phase);
        created_task = true;
    }
    bool queued = (xQueueSend(s_play_queue, &pkt, 0) == pdTRUE);
    xSemaphoreGive(s_play_lock);
    log_playback_reap(&reap_info);
    if (created_task) {
        ESP_LOGI(TAG,
                 "playback task created heap: free=%lu min=%lu largest=%lu stack=%u",
                 (unsigned long)heap_internal_free(),
                 (unsigned long)heap_internal_min(),
                 (unsigned long)heap_internal_largest(),
                 (unsigned)VOICE_AUDIO_PLAYBACK_TASK_STACK_BYTES);
    }
    log_playback_heap("playback enqueue");
    if (!queued) {
        stats_add(&s_stats.play_dropped);
        free(pkt);
        return ESP_ERR_TIMEOUT;
    }
    stats_add(&s_stats.play_queued);
    return ESP_OK;
}

esp_err_t voice_audio_play_pcm(const int16_t *samples, size_t count)
{
    if (!s_initialized || s_deinitializing || !s_play_queue) {
        return ESP_ERR_INVALID_STATE;
    }
    if (!samples || count == 0u) {
        return ESP_ERR_INVALID_ARG;
    }
    if (count > SIZE_MAX / sizeof(int16_t)) {
        return ESP_ERR_INVALID_SIZE;
    }
    const size_t len = count * sizeof(int16_t);
    uint32_t generation = 0u;
    portENTER_CRITICAL(&s_state_mux);
    if (!s_stream_active || s_deinitializing) {
        portEXIT_CRITICAL(&s_state_mux);
        log_playback_heap("PCM playback rejected: stream inactive");
        return ESP_ERR_INVALID_STATE;
    }
    generation = s_play_generation;
    s_pcm_writer_active = true;
    portEXIT_CRITICAL(&s_state_mux);

    const uint8_t *bytes = (const uint8_t *)samples;
    size_t offset = 0u;
    esp_err_t result = ESP_OK;
    while (offset < len) {
        portENTER_CRITICAL(&s_state_mux);
        const bool cancelled =
            !s_stream_active || s_deinitializing || s_play_generation != generation;
        portEXIT_CRITICAL(&s_state_mux);
        if (cancelled) {
            result = ESP_ERR_INVALID_STATE;
            break;
        }
        size_t chunk = len - offset;
        if (s_write_chunk_bytes > 0u && chunk > s_write_chunk_bytes) {
            chunk = s_write_chunk_bytes;
        }
        esp_err_t werr = ESP_FAIL;
        for (int attempt = 0; attempt < 3; attempt++) {
            werr = bsp_audio_write(bytes + offset, chunk);
            if (werr == ESP_OK) {
                break;
            }
            stats_add(&s_stats.play_write_errors);
            if (attempt < 2) {
                vTaskDelay(pdMS_TO_TICKS(VOICE_AUDIO_WRITE_RETRY_DELAY_MS));
            }
        }
        if (werr != ESP_OK) {
            ESP_LOGW(TAG, "PCM write failed: %s free=%lu min=%lu largest=%lu",
                     esp_err_to_name(werr), (unsigned long)heap_internal_free(),
                     (unsigned long)heap_internal_min(),
                     (unsigned long)heap_internal_largest());
            emit_event(VOICE_AUDIO_EV_ERROR);
            result = ESP_FAIL;
            break;
        }
        offset += chunk;
    }

    portENTER_CRITICAL(&s_state_mux);
    s_pcm_writer_active = false;
    if (!s_stream_active) {
        s_play_active = false;
    }
    portEXIT_CRITICAL(&s_state_mux);
    if (result == ESP_OK) {
        stats_add(&s_stats.play_queued);
    } else {
        log_playback_heap(result == ESP_ERR_INVALID_STATE ? "PCM playback cancelled"
                                                          : "PCM playback failed");
    }
    return result;
}

void voice_audio_stream_begin(void)
{
    if (!s_initialized || s_deinitializing) {
        return;
    }
    voice_audio_reap_playback();
    portENTER_CRITICAL(&s_state_mux);
    s_stream_active = true;
    s_play_active = true;
    portEXIT_CRITICAL(&s_state_mux);
    log_playback_heap("PCM stream begin");
}

void voice_audio_stream_end(void)
{
    if (!s_initialized) {
        return;
    }
    bool was_active = false;
    portENTER_CRITICAL(&s_state_mux);
    was_active = s_stream_active;
    s_stream_active = false;
    if (!s_pcm_writer_active) {
        s_play_active = false;
    }
    portEXIT_CRITICAL(&s_state_mux);
    if (was_active) {
        log_playback_heap("PCM stream end");
    }
}

uint32_t voice_audio_get_playback_rate(void)
{
    return s_initialized ? s_playback_rate : 0u;
}

void voice_audio_abort_playback(void)
{
    if (!s_initialized || !s_play_queue) {
        return;
    }
    playback_request_stop();
    stats_add(&s_stats.play_aborts);
}

void voice_audio_set_volume(uint8_t percent)
{
    uint8_t clamped = voice_audio_clamp_volume(percent);
    s_volume = clamped;
    if (s_initialized) {
        bsp_audio_set_volume(clamped);
    }
}

uint8_t voice_audio_get_volume(void)
{
    return s_volume;
}

bool voice_audio_is_listening(void)
{
    return s_initialized && s_listen_running;
}

bool voice_audio_is_playing(void)
{
    if (!s_initialized || !s_play_queue) {
        return false;
    }
    if (s_play_active) {
        return true;
    }
    return uxQueueMessagesWaiting(s_play_queue) > 0u;
}

void voice_audio_get_stats(voice_audio_stats_t *out)
{
    if (!out) {
        return;
    }
    memset(out, 0, sizeof(*out));
    if (!s_initialized) {
        return;
    }
    portENTER_CRITICAL(&s_state_mux);
    *out = s_stats;
    portEXIT_CRITICAL(&s_state_mux);
}
