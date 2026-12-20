/*
 * Application event queue payload shared by the voice app integration layer.
 *
 * The voice app task receives app_event_t items from buttons, battery, Wi-Fi
 * provisioning, the Xiaozhi client wrapper and the audio playback path.  The
 * state machine itself stays pure C (see voice_state.h); this header only
 * defines the queue envelope used to feed it and the UI.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define APP_EVENT_ERROR_MAX 96
#define APP_EVENT_ACTIVATION_CODE_MAX 32
#define APP_EVENT_ACTIVATION_MESSAGE_MAX 64
#define APP_EVENT_TEXT_MAX 192

typedef enum {
    APP_EVENT_BOOT_DONE = 0,
    APP_EVENT_BUTTON,
    APP_EVENT_WIFI_STATE,
    APP_EVENT_XIAOZHI_INFO,
    APP_EVENT_ACTIVATION_RESULT,
    APP_EVENT_ACTIVATION_TICK,
    APP_EVENT_SESSION,
    APP_EVENT_AUDIO_CHANNEL,
    APP_EVENT_TTS_STATE,
    APP_EVENT_AUDIO_PLAYBACK_DONE,
    APP_EVENT_BATTERY,
    APP_EVENT_ERROR,
    APP_EVENT_TEXT,
    APP_EVENT_STT_REJECTED,
    APP_EVENT_MSG_UPDATE,
    APP_EVENT_MSG_PLAY_DONE,
    APP_EVENT_MSG_UPLOAD_DONE,
} app_event_type_t;

typedef enum {
    APP_BUTTON_UP_CLICK = 0,
    APP_BUTTON_DOWN_CLICK,
    APP_BUTTON_OK_CLICK,
    APP_BUTTON_OK_LONG,
    APP_BUTTON_OK_RELEASE,
} app_button_action_t;

typedef enum {
    APP_WIFI_CONNECTING = 0,
    APP_WIFI_CONNECTED,
    APP_WIFI_PROVISIONING,
    APP_WIFI_PROVISIONING_SAVED,
    APP_WIFI_ERROR,
} app_wifi_state_t;

typedef enum {
    APP_TTS_SPEECH_STARTED = 0,
    APP_TTS_SPEECH_STOPPED,
    APP_TTS_SENTENCE_START,
} app_tts_state_t;

typedef enum {
    APP_TEXT_ROLE_USER = 0,
    APP_TEXT_ROLE_ASSISTANT,
} app_text_role_t;

typedef struct {
    app_event_type_t type;
    union {
        struct {
            bool has_wifi_credentials;
            bool wifi_connected;
        } boot_done;
        app_button_action_t button;
        app_wifi_state_t wifi_state;
        struct {
            bool ok;
            bool has_activation_code;
            bool activation_challenge_required;
            char activation_code[APP_EVENT_ACTIVATION_CODE_MAX];
            char activation_message[APP_EVENT_ACTIVATION_MESSAGE_MAX];
            uint32_t activation_timeout_ms;
            char error[APP_EVENT_ERROR_MAX];
        } xiaozhi_info;
        struct {
            bool ok;
            bool pending;
            char error[APP_EVENT_ERROR_MAX];
        } activation_result;
        uint32_t activation_tick_seconds;
        bool session_connected;
        bool audio_channel_open;
        app_tts_state_t tts_state;
        struct {
            int soc;
            int mv;
        } battery;
        char error[APP_EVENT_ERROR_MAX];
        struct {
            app_text_role_t role;
            char text[APP_EVENT_TEXT_MAX];
        } text;
        struct {
            bool ok;
            char error[APP_EVENT_ERROR_MAX];
        } msg_upload;
    } data;
} app_event_t;

#ifdef __cplusplus
}
#endif
