/*
 * Pure C voice application state machine.
 *
 * This module contains no ESP-IDF, FreeRTOS or LVGL dependencies so it can be
 * compiled and exercised on the host.  It only updates a snapshot and returns
 * an action bitmask; the integration layer performs all I/O.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define VOICE_ACTIVATION_CODE_MAX 32
#define VOICE_ACTIVATION_HINT_MAX 64
#define VOICE_ERROR_MAX 96

typedef enum {
    VOICE_STATE_BOOT = 0,
    VOICE_STATE_PROVISIONING,
    VOICE_STATE_CONNECTING,
    VOICE_STATE_ACTIVATING,
    VOICE_STATE_IDLE,
    VOICE_STATE_LISTENING,
    VOICE_STATE_THINKING,
    VOICE_STATE_SPEAKING,
    VOICE_STATE_ERROR,
} voice_state_t;

typedef enum {
    VOICE_EVENT_BOOT_DONE = 0,
    VOICE_EVENT_WIFI_STATE,
    VOICE_EVENT_XIAOZHI_INFO,
    VOICE_EVENT_ACTIVATION_RESULT,
    VOICE_EVENT_ACTIVATION_TICK,
    VOICE_EVENT_SESSION,
    VOICE_EVENT_OK_CLICK,
    VOICE_EVENT_UP_CLICK,
    VOICE_EVENT_DOWN_CLICK,
    VOICE_EVENT_LONG_OK,
    VOICE_EVENT_TTS_STATE,
    VOICE_EVENT_AUDIO_PLAYBACK_DONE,
    VOICE_EVENT_ERROR,
    VOICE_EVENT_BATTERY,
} voice_state_event_type_t;

typedef enum {
    VOICE_WIFI_CONNECTING = 0,
    VOICE_WIFI_CONNECTED,
    VOICE_WIFI_PROVISIONING,
    VOICE_WIFI_PROVISIONING_SAVED,
    VOICE_WIFI_ERROR,
} voice_wifi_state_t;

typedef enum {
    VOICE_TTS_SPEECH_STARTED = 0,
    VOICE_TTS_SPEECH_STOPPED,
    VOICE_TTS_SENTENCE_START,
} voice_tts_state_t;

typedef enum {
    VOICE_SESSION_CONNECTED = 0,
    VOICE_SESSION_DISCONNECTED,
    VOICE_SESSION_ERROR,
} voice_session_state_t;

typedef struct {
    voice_state_event_type_t type;
    /* True when the device has unread parent messages (OK_CLICK in IDLE). */
    bool has_unread;
    union {
        struct {
            bool has_wifi_credentials;
            bool wifi_connected;
        } boot_done;
        voice_wifi_state_t wifi_state;
        struct {
            bool ok;
            bool has_activation_code;
            bool activation_challenge_required;
            char activation_code[VOICE_ACTIVATION_CODE_MAX];
            char activation_hint[VOICE_ACTIVATION_HINT_MAX];
            uint32_t activation_timeout_ms;
            char error[VOICE_ERROR_MAX];
        } xiaozhi_info;
        struct {
            bool ok;
            bool pending;
            char error[VOICE_ERROR_MAX];
        } activation_result;
        uint32_t activation_tick_seconds;
        voice_session_state_t session;
        voice_tts_state_t tts_state;
        struct {
            int soc;
            int mv;
        } battery;
        char error[VOICE_ERROR_MAX];
    } data;
} voice_state_event_t;

typedef struct {
    voice_state_t state;
    uint8_t volume;
    int battery_soc;
    int battery_mv;
    bool wifi_connected;
    bool session_connected;
    bool wifi_connect_failed;
    bool activation_challenge_required;
    char activation_code[VOICE_ACTIVATION_CODE_MAX];
    char activation_hint[VOICE_ACTIVATION_HINT_MAX];
    uint32_t activation_timeout_ms;
    uint32_t activation_remaining_s;
    char error[VOICE_ERROR_MAX];
} voice_state_snapshot_t;

typedef enum {
    VOICE_ACTION_NONE = 0,
    VOICE_ACTION_START_PROVISIONING = 1u << 0,
    VOICE_ACTION_STOP_PROVISIONING = 1u << 1,
    VOICE_ACTION_CONNECT_WIFI = 1u << 2,
    VOICE_ACTION_REQUEST_XIAOZHI_INFO = 1u << 3,
    VOICE_ACTION_START_CHAT = 1u << 4,
    VOICE_ACTION_STOP_CHAT = 1u << 5,
    VOICE_ACTION_START_LISTEN = 1u << 6,
    VOICE_ACTION_STOP_LISTEN = 1u << 7,
    VOICE_ACTION_ABORT_SPEAKING = 1u << 8,
    VOICE_ACTION_RETRY = 1u << 9,
    VOICE_ACTION_UPDATE_UI = 1u << 10,
    /* Volume changed (UP/DOWN click); integration calls voice_audio_set_volume(). */
    VOICE_ACTION_SET_VOLUME = 1u << 11,
    /* UP/DOWN in LISTENING cancelled the current turn without changing volume. */
    VOICE_ACTION_CANCEL_LISTEN = 1u << 14,
    /* Standby OK click with unread parent messages: replay the latest unread. */
    VOICE_ACTION_PLAY_MESSAGE = 1u << 12,
    /* Standby long OK: start a child voice reply recording. */
    VOICE_ACTION_START_RECORDING = 1u << 13,
} voice_action_t;

/*
 * Initialize the state to BOOT and reset the snapshot.  Either pointer may be
 * NULL; the function is safe to call with both.
 */
void voice_state_init(voice_state_t *state, voice_state_snapshot_t *snap);

/*
 * Handle one event.  Actions is always cleared first, then OR-ed with the
 * voice_action_t bits the integration layer should perform.  Invalid or
 * unknown events are ignored without modifying state.  The state machine
 * performs no I/O.
 */
void voice_state_handle(voice_state_t *state,
                        const voice_state_event_t *ev,
                        voice_state_snapshot_t *snap,
                        uint32_t *actions);

#ifdef __cplusplus
}
#endif
