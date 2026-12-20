#include "voice_state.h"

#include <string.h>

#define VOICE_DEFAULT_VOLUME 70u
#define VOICE_VOLUME_STEP 10
#define VOICE_VOLUME_MAX 100

static void copy_text(char *dst, size_t dst_size, const char *src)
{
    if (dst == NULL || dst_size == 0) {
        return;
    }
    if (src == NULL) {
        dst[0] = '\0';
        return;
    }
    size_t i = 0;
    while (i + 1 < dst_size && src[i] != '\0') {
        dst[i] = src[i];
        i++;
    }
    dst[i] = '\0';
}

static void clear_activation(voice_state_snapshot_t *snap)
{
    snap->activation_challenge_required = false;
    snap->activation_code[0] = '\0';
    snap->activation_hint[0] = '\0';
    snap->activation_timeout_ms = 0;
    snap->activation_remaining_s = 0;
}

static void clear_error(voice_state_snapshot_t *snap)
{
    snap->error[0] = '\0';
}

static void set_state(voice_state_t *state, voice_state_snapshot_t *snap, voice_state_t next)
{
    *state = next;
    snap->state = next;
}

static void add_action(uint32_t *actions, uint32_t action)
{
    *actions |= action;
}

void voice_state_init(voice_state_t *state, voice_state_snapshot_t *snap)
{
    if (state != NULL) {
        *state = VOICE_STATE_BOOT;
    }
    if (snap != NULL) {
        memset(snap, 0, sizeof(*snap));
        snap->state = VOICE_STATE_BOOT;
        snap->volume = VOICE_DEFAULT_VOLUME;
        snap->battery_soc = -1;
        snap->battery_mv = -1;
    }
}

void voice_state_handle(voice_state_t *state,
                        const voice_state_event_t *ev,
                        voice_state_snapshot_t *snap,
                        uint32_t *actions)
{
    if (actions != NULL) {
        *actions = VOICE_ACTION_NONE;
    }
    if (state == NULL || snap == NULL) {
        return;
    }

    snap->state = *state;
    if (ev == NULL) {
        return;
    }

    switch (ev->type) {
    case VOICE_EVENT_BOOT_DONE:
        snap->session_connected = false;
        snap->wifi_connect_failed = false;
        snap->wifi_connected = ev->data.boot_done.has_wifi_credentials &&
                               ev->data.boot_done.wifi_connected;
        clear_activation(snap);
        clear_error(snap);
        if (!ev->data.boot_done.has_wifi_credentials) {
            set_state(state, snap, VOICE_STATE_PROVISIONING);
            add_action(actions, VOICE_ACTION_START_PROVISIONING | VOICE_ACTION_UPDATE_UI);
        } else if (!snap->wifi_connected) {
            set_state(state, snap, VOICE_STATE_CONNECTING);
            add_action(actions, VOICE_ACTION_CONNECT_WIFI | VOICE_ACTION_UPDATE_UI);
        } else {
            set_state(state, snap, VOICE_STATE_CONNECTING);
            add_action(actions, VOICE_ACTION_REQUEST_XIAOZHI_INFO | VOICE_ACTION_UPDATE_UI);
        }
        break;

    case VOICE_EVENT_WIFI_STATE:
        switch (ev->data.wifi_state) {
        case VOICE_WIFI_CONNECTING:
            snap->wifi_connected = false;
            snap->wifi_connect_failed = false;
            add_action(actions, VOICE_ACTION_UPDATE_UI);
            break;

        case VOICE_WIFI_CONNECTED:
            snap->wifi_connected = true;
            snap->wifi_connect_failed = false;
            if (*state == VOICE_STATE_ACTIVATING ||
                *state == VOICE_STATE_PROVISIONING ||
                *state == VOICE_STATE_IDLE ||
                *state == VOICE_STATE_LISTENING ||
                *state == VOICE_STATE_THINKING ||
                *state == VOICE_STATE_SPEAKING) {
                add_action(actions, VOICE_ACTION_UPDATE_UI);
            } else {
                clear_error(snap);
                set_state(state, snap, VOICE_STATE_CONNECTING);
                add_action(actions,
                           VOICE_ACTION_REQUEST_XIAOZHI_INFO | VOICE_ACTION_UPDATE_UI);
            }
            break;

        case VOICE_WIFI_PROVISIONING:
            snap->wifi_connected = false;
            snap->session_connected = false;
            clear_error(snap);
            set_state(state, snap, VOICE_STATE_PROVISIONING);
            add_action(actions, VOICE_ACTION_UPDATE_UI);
            break;

        case VOICE_WIFI_PROVISIONING_SAVED:
            snap->wifi_connected = false;
            snap->session_connected = false;
            snap->wifi_connect_failed = false;
            clear_activation(snap);
            clear_error(snap);
            set_state(state, snap, VOICE_STATE_CONNECTING);
            add_action(actions, VOICE_ACTION_STOP_PROVISIONING |
                                    VOICE_ACTION_CONNECT_WIFI |
                                    VOICE_ACTION_UPDATE_UI);
            break;

        case VOICE_WIFI_ERROR:
            snap->wifi_connect_failed = true;
            {
                bool had_session = snap->session_connected ||
                                   *state == VOICE_STATE_CONNECTING ||
                                   *state == VOICE_STATE_ACTIVATING ||
                                   *state == VOICE_STATE_IDLE ||
                                   *state == VOICE_STATE_LISTENING ||
                                   *state == VOICE_STATE_THINKING ||
                                   *state == VOICE_STATE_SPEAKING;
                if (had_session) {
                    add_action(actions, VOICE_ACTION_STOP_CHAT);
                }
            }
            snap->wifi_connected = false;
            snap->session_connected = false;
            clear_activation(snap);
            clear_error(snap);
            set_state(state, snap, VOICE_STATE_ERROR);
            copy_text(snap->error, sizeof(snap->error),
                      "Wi-Fi 连接失败，按 OK 重试");
            add_action(actions, VOICE_ACTION_UPDATE_UI);
            break;

        default:
            break;
        }
        break;

    case VOICE_EVENT_XIAOZHI_INFO:
        if (!ev->data.xiaozhi_info.ok) {
            clear_activation(snap);
            set_state(state, snap, VOICE_STATE_ERROR);
            copy_text(snap->error, sizeof(snap->error),
                      ev->data.xiaozhi_info.error[0] != '\0'
                          ? ev->data.xiaozhi_info.error
                          : "Xiaozhi info request failed");
            add_action(actions, VOICE_ACTION_UPDATE_UI);
        } else if (ev->data.xiaozhi_info.has_activation_code) {
            clear_error(snap);
            snap->activation_challenge_required =
                ev->data.xiaozhi_info.activation_challenge_required;
            copy_text(snap->activation_code, sizeof(snap->activation_code),
                      ev->data.xiaozhi_info.activation_code);
            copy_text(snap->activation_hint, sizeof(snap->activation_hint),
                      ev->data.xiaozhi_info.activation_hint);
            snap->activation_timeout_ms = ev->data.xiaozhi_info.activation_timeout_ms;
            snap->activation_remaining_s =
                (snap->activation_timeout_ms + 999u) / 1000u;
            set_state(state, snap, VOICE_STATE_ACTIVATING);
            add_action(actions, VOICE_ACTION_UPDATE_UI);
        } else {
            clear_activation(snap);
            clear_error(snap);
            set_state(state, snap, VOICE_STATE_CONNECTING);
            add_action(actions, VOICE_ACTION_START_CHAT | VOICE_ACTION_UPDATE_UI);
        }
        break;

    case VOICE_EVENT_ACTIVATION_RESULT:
        if (ev->data.activation_result.pending) {
            break;
        }
        if (ev->data.activation_result.ok) {
            clear_activation(snap);
            clear_error(snap);
            /*
             * Binding is not complete until the application fetches device
             * info again: the post-activation response carries the WebSocket
             * (or MQTT) configuration that the component persists before chat
             * transport can start.
             */
            set_state(state, snap, VOICE_STATE_CONNECTING);
            add_action(actions, VOICE_ACTION_REQUEST_XIAOZHI_INFO | VOICE_ACTION_UPDATE_UI);
        } else {
            set_state(state, snap, VOICE_STATE_ERROR);
            copy_text(snap->error, sizeof(snap->error),
                      ev->data.activation_result.error[0] != '\0'
                          ? ev->data.activation_result.error
                          : "Activation failed");
            add_action(actions, VOICE_ACTION_UPDATE_UI);
        }
        break;

    case VOICE_EVENT_ACTIVATION_TICK:
        if (*state == VOICE_STATE_ACTIVATING) {
            uint32_t step = ev->data.activation_tick_seconds;
            if (step == 0) {
                step = 1;
            }
            if (snap->activation_remaining_s > step) {
                snap->activation_remaining_s -= step;
                add_action(actions, VOICE_ACTION_UPDATE_UI);
            } else if (snap->activation_remaining_s != 0) {
                snap->activation_remaining_s = 0;
                add_action(actions, VOICE_ACTION_UPDATE_UI);
            }
        }
        break;

    case VOICE_EVENT_SESSION:
        switch (ev->data.session) {
        case VOICE_SESSION_CONNECTED:
            snap->session_connected = true;
            clear_error(snap);
            if (*state != VOICE_STATE_ACTIVATING) {
                set_state(state, snap, VOICE_STATE_IDLE);
            }
            add_action(actions, VOICE_ACTION_UPDATE_UI);
            break;

        case VOICE_SESSION_DISCONNECTED:
        case VOICE_SESSION_ERROR:
            snap->session_connected = false;
            if (*state == VOICE_STATE_ACTIVATING) {
                add_action(actions, VOICE_ACTION_UPDATE_UI);
            } else {
                clear_error(snap);
                set_state(state, snap, VOICE_STATE_CONNECTING);
                add_action(actions, VOICE_ACTION_START_CHAT | VOICE_ACTION_UPDATE_UI);
            }
            break;

        default:
            break;
        }
        break;

    case VOICE_EVENT_OK_CLICK:
        switch (*state) {
        case VOICE_STATE_IDLE:
            clear_error(snap);
            if (ev->has_unread) {
                add_action(actions, VOICE_ACTION_PLAY_MESSAGE | VOICE_ACTION_UPDATE_UI);
                break;
            }
            set_state(state, snap, VOICE_STATE_LISTENING);
            add_action(actions, VOICE_ACTION_START_LISTEN | VOICE_ACTION_UPDATE_UI);
            break;

        case VOICE_STATE_LISTENING:
            set_state(state, snap, VOICE_STATE_THINKING);
            add_action(actions, VOICE_ACTION_STOP_LISTEN | VOICE_ACTION_UPDATE_UI);
            break;

        case VOICE_STATE_SPEAKING:
            set_state(state, snap, VOICE_STATE_LISTENING);
            add_action(actions, VOICE_ACTION_ABORT_SPEAKING |
                                    VOICE_ACTION_START_LISTEN |
                                    VOICE_ACTION_UPDATE_UI);
            break;

        case VOICE_STATE_ERROR:
            clear_error(snap);
            set_state(state, snap, VOICE_STATE_CONNECTING);
            add_action(actions, VOICE_ACTION_RETRY | VOICE_ACTION_UPDATE_UI);
            break;

        default:
            break;
        }
        break;

    case VOICE_EVENT_UP_CLICK:
    case VOICE_EVENT_DOWN_CLICK: {
        int volume = snap->volume;
        if (volume > VOICE_VOLUME_MAX) {
            volume = VOICE_VOLUME_MAX;
        }
        if (ev->type == VOICE_EVENT_UP_CLICK) {
            volume += VOICE_VOLUME_STEP;
            if (volume > VOICE_VOLUME_MAX) {
                volume = VOICE_VOLUME_MAX;
            }
        } else {
            volume -= VOICE_VOLUME_STEP;
            if (volume < 0) {
                volume = 0;
            }
        }
        snap->volume = (uint8_t)volume;
        add_action(actions, VOICE_ACTION_UPDATE_UI | VOICE_ACTION_SET_VOLUME);
        break;
    }

    case VOICE_EVENT_LONG_OK: {
        if (*state == VOICE_STATE_IDLE) {
            clear_error(snap);
            add_action(actions, VOICE_ACTION_START_RECORDING | VOICE_ACTION_UPDATE_UI);
            break;
        }
        /* During a chat turn long OK is ignored. */
        if (*state == VOICE_STATE_LISTENING || *state == VOICE_STATE_THINKING ||
            *state == VOICE_STATE_SPEAKING) {
            break;
        }
        bool had_session = snap->session_connected ||
                           *state == VOICE_STATE_CONNECTING ||
                           *state == VOICE_STATE_ACTIVATING ||
                           *state == VOICE_STATE_ERROR;
        snap->session_connected = false;
        snap->wifi_connected = false;
        snap->wifi_connect_failed = false;
        clear_activation(snap);
        clear_error(snap);
        set_state(state, snap, VOICE_STATE_PROVISIONING);
        if (had_session) {
            add_action(actions, VOICE_ACTION_STOP_CHAT);
        }
        add_action(actions, VOICE_ACTION_START_PROVISIONING | VOICE_ACTION_UPDATE_UI);
        break;
    }

    case VOICE_EVENT_TTS_STATE:
        switch (ev->data.tts_state) {
        case VOICE_TTS_SPEECH_STARTED:
            if (*state == VOICE_STATE_THINKING ||
                *state == VOICE_STATE_LISTENING ||
                *state == VOICE_STATE_SPEAKING) {
                set_state(state, snap, VOICE_STATE_SPEAKING);
                add_action(actions, VOICE_ACTION_UPDATE_UI);
            }
            break;

        case VOICE_TTS_SPEECH_STOPPED:
            if (*state == VOICE_STATE_SPEAKING) {
                set_state(state, snap, VOICE_STATE_IDLE);
                add_action(actions, VOICE_ACTION_UPDATE_UI);
            }
            break;

        case VOICE_TTS_SENTENCE_START:
        default:
            break;
        }
        break;

    case VOICE_EVENT_AUDIO_PLAYBACK_DONE:
        if (*state == VOICE_STATE_SPEAKING) {
            set_state(state, snap, VOICE_STATE_IDLE);
            add_action(actions, VOICE_ACTION_UPDATE_UI);
        }
        break;

    case VOICE_EVENT_STT_REJECTED:
        /*
         * The prefix gate rejected this utterance.  The wrapper already
         * aborted the server turn and dropped its TTS/audio; return to idle
         * without treating it as a fatal error so the next OK works.
         */
        if (*state == VOICE_STATE_THINKING ||
            *state == VOICE_STATE_LISTENING ||
            *state == VOICE_STATE_SPEAKING) {
            clear_error(snap);
            set_state(state, snap, VOICE_STATE_IDLE);
            add_action(actions, VOICE_ACTION_UPDATE_UI);
        }
        break;

    case VOICE_EVENT_ERROR:
        set_state(state, snap, VOICE_STATE_ERROR);
        copy_text(snap->error, sizeof(snap->error),
                  ev->data.error[0] != '\0' ? ev->data.error : "Unknown error");
        add_action(actions, VOICE_ACTION_UPDATE_UI);
        break;

    case VOICE_EVENT_BATTERY:
        snap->battery_soc = ev->data.battery.soc;
        snap->battery_mv = ev->data.battery.mv;
        add_action(actions, VOICE_ACTION_UPDATE_UI);
        break;

    default:
        break;
    }
}
