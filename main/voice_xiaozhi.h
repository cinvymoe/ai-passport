#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define VOICE_XIAOZHI_ACTIVATION_CODE_MAX 32
#define VOICE_XIAOZHI_ACTIVATION_MESSAGE_MAX 64
#define VOICE_XIAOZHI_ERROR_MAX 96
#define VOICE_XIAOZHI_TEXT_MAX 192
#define VOICE_XIAOZHI_SOURCE_MAX 32
#define VOICE_XIAOZHI_MAX_OPUS_PACKET 2048

#define VOICE_XIAOZHI_ACTIVATION_POLL_MS 3000u
#define VOICE_XIAOZHI_ACTIVATION_TIMEOUT_MAX_MS 300000u

/* HTTP/TLS/WS peak measured ~3.5 KB used on device; 10 KB leaves margin. */
#define VOICE_XIAOZHI_DEFAULT_TASK_STACK 10240u
#define VOICE_XIAOZHI_DEFAULT_TASK_PRIORITY 5

typedef enum {
    VOICE_XIAOZHI_EVENT_INFO_DONE = 0,
    VOICE_XIAOZHI_EVENT_ACTIVATION_DONE,
    VOICE_XIAOZHI_EVENT_CONNECTED,
    VOICE_XIAOZHI_EVENT_DISCONNECTED,
    VOICE_XIAOZHI_EVENT_AUDIO_CHANNEL_OPENED,
    VOICE_XIAOZHI_EVENT_AUDIO_CHANNEL_CLOSED,
    VOICE_XIAOZHI_EVENT_SPEECH_STARTED,
    VOICE_XIAOZHI_EVENT_SPEECH_STOPPED,
    VOICE_XIAOZHI_EVENT_TTS_STATE,
    VOICE_XIAOZHI_EVENT_TEXT,
    VOICE_XIAOZHI_EVENT_AUDIO_OPUS,
    VOICE_XIAOZHI_EVENT_ERROR,
    VOICE_XIAOZHI_EVENT_SYSTEM_CMD,
    VOICE_XIAOZHI_EVENT_STT_REJECTED,
} voice_xiaozhi_event_type_t;

typedef enum {
    VOICE_XIAOZHI_TTS_START = 0,
    VOICE_XIAOZHI_TTS_STOP,
    VOICE_XIAOZHI_TTS_SENTENCE_START,
} voice_xiaozhi_tts_state_t;

typedef enum {
    VOICE_XIAOZHI_TEXT_USER = 0,
    VOICE_XIAOZHI_TEXT_ASSISTANT,
} voice_xiaozhi_text_role_t;

typedef struct {
    voice_xiaozhi_event_type_t type;
    bool ok;
    esp_err_t error_code;
    char error[VOICE_XIAOZHI_ERROR_MAX];
    char source[VOICE_XIAOZHI_SOURCE_MAX];

    bool has_activation_code;
    bool activation_challenge_required;
    char activation_code[VOICE_XIAOZHI_ACTIVATION_CODE_MAX];
    char activation_message[VOICE_XIAOZHI_ACTIVATION_MESSAGE_MAX];
    uint32_t activation_timeout_ms;

    voice_xiaozhi_tts_state_t tts_state;
    voice_xiaozhi_text_role_t text_role;
    char text[VOICE_XIAOZHI_TEXT_MAX];

    /* AUDIO_OPUS only; borrowed and valid only for the duration of on_event(). */
    const uint8_t *data;
    size_t len;
    int sample_rate;
    int channels;
    int frame_duration_ms;
    uint32_t timestamp_ms;
} voice_xiaozhi_event_t;

typedef void (*voice_xiaozhi_event_cb_t)(const voice_xiaozhi_event_t *event, void *ctx);

typedef struct {
    voice_xiaozhi_event_cb_t on_event;
    void *ctx;
    uint32_t task_stack_size; /* 0 -> VOICE_XIAOZHI_DEFAULT_TASK_STACK */
    int task_priority;        /* 0 -> VOICE_XIAOZHI_DEFAULT_TASK_PRIORITY */
} voice_xiaozhi_config_t;

/*
 * All lifecycle/audio commands are serialized on one internal FreeRTOS task.
 * Public functions only enqueue work and return immediately; command failures
 * are reported through on_event(). The caller must initialize NVS, esp_netif,
 * and the default event loop before voice_xiaozhi_init().
 */
esp_err_t voice_xiaozhi_init(const voice_xiaozhi_config_t *cfg);
esp_err_t voice_xiaozhi_deinit(void);

esp_err_t voice_xiaozhi_request_info(void);
esp_err_t voice_xiaozhi_start_activation_poll(void);
esp_err_t voice_xiaozhi_start_chat(void);
esp_err_t voice_xiaozhi_stop_chat(void);
esp_err_t voice_xiaozhi_open_audio_channel(void);
esp_err_t voice_xiaozhi_close_audio_channel(void);
esp_err_t voice_xiaozhi_start_listening(void);
esp_err_t voice_xiaozhi_stop_listening(void);
esp_err_t voice_xiaozhi_abort_speaking(void);
esp_err_t voice_xiaozhi_send_opus(const uint8_t *data, size_t len, uint32_t timestamp_ms);
bool voice_xiaozhi_is_audio_channel_open(void);

#ifdef __cplusplus
}
#endif
