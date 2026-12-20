#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"
#include "voice_message_core.h"

/*
 * Parent-message relay client for the ESP32-C3 (no PSRAM).
 *
 * Transport choice: HTTP polling with esp_http_client instead of a second
 * persistent WebSocket client. The device already keeps one WebSocket open for
 * xiaozhi; a second WS task/socket/RX buffer plus ping timer would consume
 * scarce internal RAM for little benefit on a 3 s polling cadence. Polling
 * reuses the existing Wi-Fi/lwIP stack, starts no extra socket when idle, and
 * naturally backfills unread messages after boot or Wi-Fi reconnect.
 */

#ifndef VOICE_MESSAGE_SERVER_URL
#define VOICE_MESSAGE_SERVER_URL "http://180.76.225.4:18080"
#endif

typedef enum {
    VOICE_MESSAGE_EV_UPDATE = 0,   /* bind code / bound / unread / status changed */
    VOICE_MESSAGE_EV_PLAY_DONE,    /* one message finished playing and was marked read */
    VOICE_MESSAGE_EV_UPLOAD_DONE,  /* detail == NULL on success, error text on failure */
} voice_message_event_t;

typedef void (*voice_message_event_cb_t)(voice_message_event_t ev, const char *detail, void *ctx);

typedef struct {
    voice_message_event_cb_t on_event;
    void *ctx;
} voice_message_config_t;

typedef struct {
    bool initialized;
    bool registered;
    bool wifi_connected;
    bool bound;
    bool bound_notice;
    int32_t parent_count;
    char bind_code[VOICE_MESSAGE_BIND_CODE_LEN + 1u];
    char qr_uri[VOICE_MESSAGE_QR_URI_MAX];
    uint32_t bind_code_remaining_s;
    int32_t unread_count;
    int32_t queued_count;
    bool recording;
    uint32_t recording_ms;
    bool uploading;
    bool upload_failed;
    bool playing;
    int32_t playing_id;
    char error[96];
} voice_message_status_t;

esp_err_t voice_message_init(const voice_message_config_t *cfg);

/* Called from the app task when Wi-Fi connectivity or standby state changes. */
void voice_message_set_wifi_connected(bool connected);
void voice_message_set_idle(bool idle);

bool voice_message_get_status(voice_message_status_t *out);
bool voice_message_has_unread(void);

/* Child voice reply controls (non-blocking; work runs in the worker task). */
bool voice_message_recording_active(void);
uint32_t voice_message_recording_elapsed_ms(void);
esp_err_t voice_message_start_recording(void);
void voice_message_stop_recording(void);
void voice_message_retry_upload(void);
void voice_message_discard_recording(void);

/* Ask the worker to replay the latest unread message (standby OK click). */
void voice_message_replay_latest(void);

/* Called from voice_audio's send_opus callback (capture task). Returns true
 * while a parent-message recording owns the microphone stream. */
bool voice_message_capture_opus(const uint8_t *data, size_t len, uint32_t timestamp_ms);

uint32_t voice_message_get_stack_hwm(void);
