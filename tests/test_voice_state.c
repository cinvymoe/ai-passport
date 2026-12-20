#include "voice_state.h"

#include <stdio.h>
#include <string.h>

#define CHECK(cond)                                                           \
    do {                                                                      \
        if (!(cond)) {                                                        \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);   \
            return false;                                                     \
        }                                                                     \
    } while (0)

typedef struct {
    voice_state_t state;
    voice_state_snapshot_t snap;
} fixture_t;

static void fixture_init(fixture_t *f)
{
    memset(f, 0, sizeof(*f));
    voice_state_init(&f->state, &f->snap);
}

static uint32_t send_event(fixture_t *f, const voice_state_event_t *ev)
{
    uint32_t actions = 0xFFFFFFFFu;
    voice_state_handle(&f->state, ev, &f->snap, &actions);
    return actions;
}

static uint32_t send_type(fixture_t *f, voice_state_event_type_t type)
{
    voice_state_event_t ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = type;
    return send_event(f, &ev);
}

static uint32_t boot(fixture_t *f, bool has_credentials, bool wifi_connected)
{
    voice_state_event_t ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = VOICE_EVENT_BOOT_DONE;
    ev.data.boot_done.has_wifi_credentials = has_credentials;
    ev.data.boot_done.wifi_connected = wifi_connected;
    return send_event(f, &ev);
}

static uint32_t wifi(fixture_t *f, voice_wifi_state_t wifi_state)
{
    voice_state_event_t ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = VOICE_EVENT_WIFI_STATE;
    ev.data.wifi_state = wifi_state;
    return send_event(f, &ev);
}

static uint32_t info(fixture_t *f, bool ok, bool has_code, const char *code,
                     const char *hint, uint32_t timeout_ms, const char *error,
                     bool challenge)
{
    voice_state_event_t ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = VOICE_EVENT_XIAOZHI_INFO;
    ev.data.xiaozhi_info.ok = ok;
    ev.data.xiaozhi_info.has_activation_code = has_code;
    ev.data.xiaozhi_info.activation_challenge_required = challenge;
    if (code != NULL) {
        snprintf(ev.data.xiaozhi_info.activation_code,
                 sizeof(ev.data.xiaozhi_info.activation_code), "%s", code);
    }
    if (hint != NULL) {
        snprintf(ev.data.xiaozhi_info.activation_hint,
                 sizeof(ev.data.xiaozhi_info.activation_hint), "%s", hint);
    }
    ev.data.xiaozhi_info.activation_timeout_ms = timeout_ms;
    if (error != NULL) {
        snprintf(ev.data.xiaozhi_info.error, sizeof(ev.data.xiaozhi_info.error), "%s", error);
    }
    return send_event(f, &ev);
}

static uint32_t activation(fixture_t *f, bool ok, bool pending, const char *error)
{
    voice_state_event_t ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = VOICE_EVENT_ACTIVATION_RESULT;
    ev.data.activation_result.ok = ok;
    ev.data.activation_result.pending = pending;
    if (error != NULL) {
        snprintf(ev.data.activation_result.error, sizeof(ev.data.activation_result.error), "%s", error);
    }
    return send_event(f, &ev);
}

static uint32_t tick(fixture_t *f, uint32_t seconds)
{
    voice_state_event_t ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = VOICE_EVENT_ACTIVATION_TICK;
    ev.data.activation_tick_seconds = seconds;
    return send_event(f, &ev);
}

static uint32_t session(fixture_t *f, voice_session_state_t s)
{
    voice_state_event_t ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = VOICE_EVENT_SESSION;
    ev.data.session = s;
    return send_event(f, &ev);
}

static uint32_t tts(fixture_t *f, voice_tts_state_t s)
{
    voice_state_event_t ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = VOICE_EVENT_TTS_STATE;
    ev.data.tts_state = s;
    return send_event(f, &ev);
}

static uint32_t error_event(fixture_t *f, const char *text)
{
    voice_state_event_t ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = VOICE_EVENT_ERROR;
    if (text != NULL) {
        snprintf(ev.data.error, sizeof(ev.data.error), "%s", text);
    }
    return send_event(f, &ev);
}

static uint32_t battery(fixture_t *f, int soc, int mv)
{
    voice_state_event_t ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = VOICE_EVENT_BATTERY;
    ev.data.battery.soc = soc;
    ev.data.battery.mv = mv;
    return send_event(f, &ev);
}

static bool reach_idle(fixture_t *f)
{
    fixture_init(f);
    CHECK(boot(f, true, false) ==
          (VOICE_ACTION_CONNECT_WIFI | VOICE_ACTION_UPDATE_UI));
    CHECK(wifi(f, VOICE_WIFI_CONNECTED) ==
          (VOICE_ACTION_REQUEST_XIAOZHI_INFO | VOICE_ACTION_UPDATE_UI));
    CHECK(info(f, true, false, NULL, NULL, 0, NULL, false) ==
          (VOICE_ACTION_START_CHAT | VOICE_ACTION_UPDATE_UI));
    CHECK(session(f, VOICE_SESSION_CONNECTED) == VOICE_ACTION_UPDATE_UI);
    CHECK(f->state == VOICE_STATE_IDLE);
    CHECK(f->snap.session_connected);
    CHECK(f->snap.wifi_connected);
    return true;
}

static bool test_init_defaults(void)
{
    fixture_t f;
    fixture_init(&f);
    CHECK(f.state == VOICE_STATE_BOOT);
    CHECK(f.snap.state == VOICE_STATE_BOOT);
    CHECK(f.snap.volume == 70);
    CHECK(f.snap.battery_soc == -1);
    CHECK(f.snap.battery_mv == -1);
    CHECK(!f.snap.wifi_connected);
    CHECK(!f.snap.session_connected);
    CHECK(f.snap.activation_code[0] == '\0');
    CHECK(f.snap.activation_hint[0] == '\0');
    CHECK(f.snap.activation_timeout_ms == 0);
    CHECK(f.snap.activation_remaining_s == 0);
    CHECK(f.snap.error[0] == '\0');

    voice_state_init(NULL, NULL);
    return true;
}

static bool test_boot_no_credentials(void)
{
    fixture_t f;
    fixture_init(&f);
    uint32_t actions = boot(&f, false, false);
    CHECK(f.state == VOICE_STATE_PROVISIONING);
    CHECK(f.snap.state == VOICE_STATE_PROVISIONING);
    CHECK(actions == (VOICE_ACTION_START_PROVISIONING | VOICE_ACTION_UPDATE_UI));
    CHECK(!f.snap.wifi_connected);
    return true;
}

static bool test_boot_with_credentials(void)
{
    fixture_t f;
    fixture_init(&f);
    uint32_t actions = boot(&f, true, false);
    CHECK(f.state == VOICE_STATE_CONNECTING);
    CHECK(actions == (VOICE_ACTION_CONNECT_WIFI | VOICE_ACTION_UPDATE_UI));
    CHECK(!f.snap.wifi_connected);

    fixture_init(&f);
    actions = boot(&f, true, true);
    CHECK(f.state == VOICE_STATE_CONNECTING);
    CHECK(actions == (VOICE_ACTION_REQUEST_XIAOZHI_INFO | VOICE_ACTION_UPDATE_UI));
    CHECK(f.snap.wifi_connected);
    CHECK(!f.snap.wifi_connect_failed);

    /* No credentials wins even if the stale wifi flag was set. */
    fixture_init(&f);
    actions = boot(&f, false, true);
    CHECK(f.state == VOICE_STATE_PROVISIONING);
    CHECK(actions == (VOICE_ACTION_START_PROVISIONING | VOICE_ACTION_UPDATE_UI));
    CHECK(!f.snap.wifi_connected);
    return true;
}

static bool test_wifi_transitions(void)
{
    fixture_t f;
    const char *wifi_error = "Wi-Fi 连接失败，按 OK 重试";
    fixture_init(&f);
    (void)boot(&f, true, false);

    uint32_t actions = wifi(&f, VOICE_WIFI_CONNECTED);
    CHECK(f.state == VOICE_STATE_CONNECTING);
    CHECK(actions == (VOICE_ACTION_REQUEST_XIAOZHI_INFO | VOICE_ACTION_UPDATE_UI));
    CHECK(f.snap.wifi_connected);
    CHECK(!f.snap.wifi_connect_failed);

    /* A second CONNECTED while already connecting is not a state change. */
    actions = wifi(&f, VOICE_WIFI_CONNECTED);
    CHECK(f.state == VOICE_STATE_CONNECTING);
    CHECK(actions == (VOICE_ACTION_REQUEST_XIAOZHI_INFO | VOICE_ACTION_UPDATE_UI));

    /* A failed connection enters ERROR and never forces provisioning. */
    actions = wifi(&f, VOICE_WIFI_ERROR);
    CHECK(f.state == VOICE_STATE_ERROR);
    CHECK(actions == (VOICE_ACTION_STOP_CHAT | VOICE_ACTION_UPDATE_UI));
    CHECK((actions & VOICE_ACTION_START_PROVISIONING) == 0);
    CHECK(!f.snap.wifi_connected);
    CHECK(f.snap.wifi_connect_failed);
    CHECK(strcmp(f.snap.error, wifi_error) == 0);

    /* Repeated background failures in ERROR only refresh the UI. */
    actions = wifi(&f, VOICE_WIFI_ERROR);
    CHECK(f.state == VOICE_STATE_ERROR);
    CHECK(actions == VOICE_ACTION_UPDATE_UI);
    CHECK(f.snap.wifi_connect_failed);

    /* Explicit provisioning events still drive the provisioning screens. */
    actions = wifi(&f, VOICE_WIFI_PROVISIONING);
    CHECK(f.state == VOICE_STATE_PROVISIONING);
    CHECK(actions == VOICE_ACTION_UPDATE_UI);
    CHECK(!f.snap.wifi_connected);
    CHECK(f.snap.wifi_connect_failed);

    actions = wifi(&f, VOICE_WIFI_PROVISIONING_SAVED);
    CHECK(f.state == VOICE_STATE_CONNECTING);
    CHECK(actions == (VOICE_ACTION_STOP_PROVISIONING |
                      VOICE_ACTION_CONNECT_WIFI | VOICE_ACTION_UPDATE_UI));
    CHECK(!f.snap.wifi_connected);
    CHECK(!f.snap.wifi_connect_failed);

    /* Connecting update only refreshes UI. */
    actions = wifi(&f, VOICE_WIFI_CONNECTING);
    CHECK(f.state == VOICE_STATE_CONNECTING);
    CHECK(actions == VOICE_ACTION_UPDATE_UI);
    CHECK(!f.snap.wifi_connect_failed);

    /* Wi-Fi CONNECTED during an active session must not restart info/chat. */
    CHECK(reach_idle(&f));
    actions = wifi(&f, VOICE_WIFI_CONNECTED);
    CHECK(f.state == VOICE_STATE_IDLE);
    CHECK(actions == VOICE_ACTION_UPDATE_UI);

    /* A failed connection during a session tears it down into ERROR. */
    actions = wifi(&f, VOICE_WIFI_ERROR);
    CHECK(f.state == VOICE_STATE_ERROR);
    CHECK(actions == (VOICE_ACTION_STOP_CHAT | VOICE_ACTION_UPDATE_UI));
    CHECK((actions & VOICE_ACTION_START_PROVISIONING) == 0);
    CHECK(f.snap.wifi_connect_failed);
    CHECK(!f.snap.session_connected);
    CHECK(!f.snap.wifi_connected);
    CHECK(strcmp(f.snap.error, wifi_error) == 0);

    /* OK in ERROR retries with retained credentials, without provisioning. */
    actions = send_type(&f, VOICE_EVENT_OK_CLICK);
    CHECK(f.state == VOICE_STATE_CONNECTING);
    CHECK(actions == (VOICE_ACTION_RETRY | VOICE_ACTION_UPDATE_UI));
    CHECK((actions & VOICE_ACTION_START_PROVISIONING) == 0);
    CHECK(f.snap.error[0] == '\0');
    CHECK(f.snap.wifi_connect_failed);

    /* Background reconnect from ERROR resumes normally. */
    fixture_init(&f);
    (void)boot(&f, true, false);
    (void)wifi(&f, VOICE_WIFI_CONNECTED);
    (void)wifi(&f, VOICE_WIFI_ERROR);
    CHECK(f.state == VOICE_STATE_ERROR);
    actions = wifi(&f, VOICE_WIFI_CONNECTED);
    CHECK(f.state == VOICE_STATE_CONNECTING);
    CHECK(actions == (VOICE_ACTION_REQUEST_XIAOZHI_INFO | VOICE_ACTION_UPDATE_UI));
    CHECK(f.snap.wifi_connected);
    CHECK(!f.snap.wifi_connect_failed);
    CHECK(f.snap.error[0] == '\0');

    /* A failed connection while SPEAKING tears down chat and enters ERROR. */
    fixture_init(&f);
    CHECK(reach_idle(&f));
    (void)send_type(&f, VOICE_EVENT_OK_CLICK);
    CHECK(tts(&f, VOICE_TTS_SPEECH_STARTED) == VOICE_ACTION_UPDATE_UI);
    CHECK(f.state == VOICE_STATE_SPEAKING);
    actions = wifi(&f, VOICE_WIFI_ERROR);
    CHECK(f.state == VOICE_STATE_ERROR);
    CHECK(actions == (VOICE_ACTION_STOP_CHAT | VOICE_ACTION_UPDATE_UI));
    CHECK((actions & VOICE_ACTION_START_PROVISIONING) == 0);
    CHECK(f.snap.wifi_connect_failed);
    CHECK(!f.snap.wifi_connected);
    CHECK(!f.snap.session_connected);
    CHECK(strcmp(f.snap.error, wifi_error) == 0);

    /* Long OK still explicitly enters provisioning. */
    actions = send_type(&f, VOICE_EVENT_LONG_OK);
    CHECK(f.state == VOICE_STATE_PROVISIONING);
    CHECK(actions == (VOICE_ACTION_STOP_CHAT |
                      VOICE_ACTION_START_PROVISIONING | VOICE_ACTION_UPDATE_UI));
    CHECK(!f.snap.wifi_connect_failed);
    CHECK(f.snap.error[0] == '\0');
    return true;
}

static bool test_info_requires_activation(void)
{
    fixture_t f;
    fixture_init(&f);
    (void)boot(&f, true, true);

    uint32_t actions = info(&f, true, true, "123456", "Scan the QR code", 180000,
                            NULL, false);
    CHECK(f.state == VOICE_STATE_ACTIVATING);
    CHECK(f.snap.state == VOICE_STATE_ACTIVATING);
    CHECK(actions == VOICE_ACTION_UPDATE_UI);
    CHECK(strcmp(f.snap.activation_code, "123456") == 0);
    CHECK(strcmp(f.snap.activation_hint, "Scan the QR code") == 0);
    CHECK(f.snap.activation_timeout_ms == 180000);
    CHECK(f.snap.activation_remaining_s == 180);
    CHECK(!f.snap.activation_challenge_required);

    /* Wi-Fi CONNECTED while activating only updates the snapshot. */
    actions = wifi(&f, VOICE_WIFI_CONNECTED);
    CHECK(f.state == VOICE_STATE_ACTIVATING);
    CHECK(actions == VOICE_ACTION_UPDATE_UI);

    /* Rounding: 1 ms timeout still shows 1 second. */
    fixture_init(&f);
    (void)boot(&f, true, true);
    (void)info(&f, true, true, "ABC", "hint", 1, NULL, false);
    CHECK(f.state == VOICE_STATE_ACTIVATING);
    CHECK(f.snap.activation_remaining_s == 1);
    CHECK(f.snap.activation_timeout_ms == 1);

    /* Zero timeout stays zero seconds, but state is still ACTIVATING. */
    fixture_init(&f);
    (void)boot(&f, true, true);
    (void)info(&f, true, true, "ZERO", NULL, 0, NULL, false);
    CHECK(f.state == VOICE_STATE_ACTIVATING);
    CHECK(f.snap.activation_remaining_s == 0);
    CHECK(f.snap.activation_hint[0] == '\0');
    return true;
}

static bool test_info_no_activation_and_error(void)
{
    fixture_t f;
    fixture_init(&f);
    (void)boot(&f, true, true);

    uint32_t actions = info(&f, true, false, NULL, NULL, 0, NULL, false);
    CHECK(f.state == VOICE_STATE_CONNECTING);
    CHECK(actions == (VOICE_ACTION_START_CHAT | VOICE_ACTION_UPDATE_UI));
    CHECK(f.snap.activation_code[0] == '\0');
    CHECK(f.snap.activation_remaining_s == 0);

    fixture_init(&f);
    (void)boot(&f, true, true);
    actions = info(&f, false, false, NULL, NULL, 0, "bootstrap 500", false);
    CHECK(f.state == VOICE_STATE_ERROR);
    CHECK(actions == VOICE_ACTION_UPDATE_UI);
    CHECK(strcmp(f.snap.error, "bootstrap 500") == 0);

    /* Error with empty text gets a useful fallback. */
    fixture_init(&f);
    (void)boot(&f, true, true);
    actions = info(&f, false, false, NULL, NULL, 0, "", false);
    CHECK(f.state == VOICE_STATE_ERROR);
    CHECK(actions == VOICE_ACTION_UPDATE_UI);
    CHECK(strcmp(f.snap.error, "Xiaozhi info request failed") == 0);

    /* Challenge flag is preserved for UI/integration. */
    fixture_init(&f);
    (void)boot(&f, true, true);
    (void)info(&f, true, true, "CODE", "hint", 60000, NULL, true);
    CHECK(f.state == VOICE_STATE_ACTIVATING);
    CHECK(f.snap.activation_challenge_required);
    return true;
}

static bool test_activation_result(void)
{
    fixture_t f;
    fixture_init(&f);
    (void)boot(&f, true, true);
    (void)info(&f, true, true, "123456", "hint", 60000, NULL, false);

    uint32_t actions = activation(&f, false, true, "pending");
    CHECK(f.state == VOICE_STATE_ACTIVATING);
    CHECK(actions == VOICE_ACTION_NONE);
    CHECK(strcmp(f.snap.activation_code, "123456") == 0);

    actions = activation(&f, true, false, NULL);
    CHECK(f.state == VOICE_STATE_CONNECTING);
    CHECK(actions == (VOICE_ACTION_REQUEST_XIAOZHI_INFO | VOICE_ACTION_UPDATE_UI));
    CHECK(f.snap.activation_code[0] == '\0');
    CHECK(f.snap.activation_remaining_s == 0);
    CHECK(!f.snap.activation_challenge_required);

    /* Binding response has no activation; refreshed info yields WS config. */
    actions = info(&f, true, false, NULL, NULL, 0, NULL, false);
    CHECK(f.state == VOICE_STATE_CONNECTING);
    CHECK(actions == (VOICE_ACTION_START_CHAT | VOICE_ACTION_UPDATE_UI));

    fixture_init(&f);
    (void)boot(&f, true, true);
    (void)info(&f, true, true, "123456", "hint", 60000, NULL, false);
    actions = activation(&f, false, false, "expired");
    CHECK(f.state == VOICE_STATE_ERROR);
    CHECK(actions == VOICE_ACTION_UPDATE_UI);
    CHECK(strcmp(f.snap.error, "expired") == 0);

    fixture_init(&f);
    (void)boot(&f, true, true);
    (void)info(&f, true, true, "123456", "hint", 60000, NULL, false);
    actions = activation(&f, false, false, "");
    CHECK(f.state == VOICE_STATE_ERROR);
    CHECK(strcmp(f.snap.error, "Activation failed") == 0);
    return true;
}

static bool test_activation_tick(void)
{
    fixture_t f;
    fixture_init(&f);
    (void)boot(&f, true, true);
    (void)info(&f, true, true, "123456", "hint", 5000, NULL, false);
    CHECK(f.snap.activation_remaining_s == 5);

    uint32_t actions = tick(&f, 1);
    CHECK(f.snap.activation_remaining_s == 4);
    CHECK(actions == VOICE_ACTION_UPDATE_UI);
    CHECK(f.state == VOICE_STATE_ACTIVATING);

    actions = tick(&f, 0); /* zero means one second */
    CHECK(f.snap.activation_remaining_s == 3);
    CHECK(actions == VOICE_ACTION_UPDATE_UI);

    actions = tick(&f, 100);
    CHECK(f.snap.activation_remaining_s == 0);
    CHECK(actions == VOICE_ACTION_UPDATE_UI);

    actions = tick(&f, 1);
    CHECK(f.snap.activation_remaining_s == 0);
    CHECK(actions == VOICE_ACTION_NONE);

    /* Ticks outside ACTIVATING do nothing. */
    CHECK(reach_idle(&f));
    actions = tick(&f, 1);
    CHECK(actions == VOICE_ACTION_NONE);
    CHECK(f.state == VOICE_STATE_IDLE);
    return true;
}

static bool test_session(void)
{
    fixture_t f;
    fixture_init(&f);
    CHECK(reach_idle(&f));

    uint32_t actions = session(&f, VOICE_SESSION_DISCONNECTED);
    CHECK(f.state == VOICE_STATE_CONNECTING);
    CHECK(actions == (VOICE_ACTION_START_CHAT | VOICE_ACTION_UPDATE_UI));
    CHECK(!f.snap.session_connected);

    actions = session(&f, VOICE_SESSION_ERROR);
    CHECK(f.state == VOICE_STATE_CONNECTING);
    CHECK(actions == (VOICE_ACTION_START_CHAT | VOICE_ACTION_UPDATE_UI));
    CHECK(!f.snap.session_connected);

    actions = session(&f, VOICE_SESSION_CONNECTED);
    CHECK(f.state == VOICE_STATE_IDLE);
    CHECK(actions == VOICE_ACTION_UPDATE_UI);
    CHECK(f.snap.session_connected);

    /* A session event while ACTIVATING must not skip activation. */
    fixture_init(&f);
    (void)boot(&f, true, true);
    (void)info(&f, true, true, "123456", "hint", 60000, NULL, false);
    actions = session(&f, VOICE_SESSION_CONNECTED);
    CHECK(f.state == VOICE_STATE_ACTIVATING);
    CHECK(actions == VOICE_ACTION_UPDATE_UI);
    actions = session(&f, VOICE_SESSION_DISCONNECTED);
    CHECK(f.state == VOICE_STATE_ACTIVATING);
    CHECK(actions == VOICE_ACTION_UPDATE_UI);
    CHECK(!f.snap.session_connected);
    return true;
}

static bool test_ok_click(void)
{
    fixture_t f;
    fixture_init(&f);
    CHECK(reach_idle(&f));

    uint32_t actions = send_type(&f, VOICE_EVENT_OK_CLICK);
    CHECK(f.state == VOICE_STATE_LISTENING);
    CHECK(actions == (VOICE_ACTION_START_LISTEN | VOICE_ACTION_UPDATE_UI));

    actions = send_type(&f, VOICE_EVENT_OK_CLICK);
    CHECK(f.state == VOICE_STATE_THINKING);
    CHECK(actions == (VOICE_ACTION_STOP_LISTEN | VOICE_ACTION_UPDATE_UI));

    /* TTS start from THINKING enters SPEAKING. */
    actions = tts(&f, VOICE_TTS_SPEECH_STARTED);
    CHECK(f.state == VOICE_STATE_SPEAKING);
    CHECK(actions == VOICE_ACTION_UPDATE_UI);

    actions = send_type(&f, VOICE_EVENT_OK_CLICK);
    CHECK(f.state == VOICE_STATE_LISTENING);
    CHECK(actions == (VOICE_ACTION_ABORT_SPEAKING |
                      VOICE_ACTION_START_LISTEN | VOICE_ACTION_UPDATE_UI));
    /* The interrupted listen starts cleanly and can still be volume-cancelled. */
    actions = send_type(&f, VOICE_EVENT_UP_CLICK);
    CHECK(f.state == VOICE_STATE_IDLE);
    CHECK(f.snap.volume == 70);
    CHECK(actions == (VOICE_ACTION_CANCEL_LISTEN | VOICE_ACTION_UPDATE_UI));

    /* OK in ERROR retries and clears the error. */
    fixture_init(&f);
    (void)error_event(&f, "boom");
    CHECK(f.state == VOICE_STATE_ERROR);
    actions = send_type(&f, VOICE_EVENT_OK_CLICK);
    CHECK(f.state == VOICE_STATE_CONNECTING);
    CHECK(actions == (VOICE_ACTION_RETRY | VOICE_ACTION_UPDATE_UI));
    CHECK(f.snap.error[0] == '\0');

    /* OK in other states is ignored. */
    fixture_init(&f);
    CHECK(send_type(&f, VOICE_EVENT_OK_CLICK) == VOICE_ACTION_NONE);
    CHECK(f.state == VOICE_STATE_BOOT);

    fixture_init(&f);
    (void)boot(&f, true, false);
    CHECK(send_type(&f, VOICE_EVENT_OK_CLICK) == VOICE_ACTION_NONE);
    CHECK(f.state == VOICE_STATE_CONNECTING);
    return true;
}

static bool test_tts_and_playback(void)
{
    fixture_t f;
    fixture_init(&f);
    CHECK(reach_idle(&f));

    /* TTS start is ignored in IDLE. */
    uint32_t actions = tts(&f, VOICE_TTS_SPEECH_STARTED);
    CHECK(f.state == VOICE_STATE_IDLE);
    CHECK(actions == VOICE_ACTION_NONE);

    /* LISTENING -> SPEAKING is allowed. */
    (void)send_type(&f, VOICE_EVENT_OK_CLICK);
    CHECK(f.state == VOICE_STATE_LISTENING);
    actions = tts(&f, VOICE_TTS_SPEECH_STARTED);
    CHECK(f.state == VOICE_STATE_SPEAKING);
    CHECK(actions == VOICE_ACTION_UPDATE_UI);

    /* Sentence start does not change state. */
    actions = tts(&f, VOICE_TTS_SENTENCE_START);
    CHECK(f.state == VOICE_STATE_SPEAKING);
    CHECK(actions == VOICE_ACTION_NONE);

    /* Speech stop returns to IDLE. */
    actions = tts(&f, VOICE_TTS_SPEECH_STOPPED);
    CHECK(f.state == VOICE_STATE_IDLE);
    CHECK(actions == VOICE_ACTION_UPDATE_UI);

    /* Speech stop outside SPEAKING is ignored. */
    actions = tts(&f, VOICE_TTS_SPEECH_STOPPED);
    CHECK(f.state == VOICE_STATE_IDLE);
    CHECK(actions == VOICE_ACTION_NONE);

    /* AUDIO_PLAYBACK_DONE also ends SPEAKING. */
    fixture_init(&f);
    CHECK(reach_idle(&f));
    (void)send_type(&f, VOICE_EVENT_OK_CLICK);
    (void)tts(&f, VOICE_TTS_SPEECH_STARTED);
    CHECK(f.state == VOICE_STATE_SPEAKING);
    actions = send_type(&f, VOICE_EVENT_AUDIO_PLAYBACK_DONE);
    CHECK(f.state == VOICE_STATE_IDLE);
    CHECK(actions == VOICE_ACTION_UPDATE_UI);

    /* AUDIO_PLAYBACK_DONE outside SPEAKING is ignored. */
    actions = send_type(&f, VOICE_EVENT_AUDIO_PLAYBACK_DONE);
    CHECK(f.state == VOICE_STATE_IDLE);
    CHECK(actions == VOICE_ACTION_NONE);
    return true;
}

static bool test_volume(void)
{
    fixture_t f;
    fixture_init(&f);
    CHECK(f.snap.volume == 70);

    uint32_t actions = send_type(&f, VOICE_EVENT_UP_CLICK);
    CHECK(f.snap.volume == 80);
    CHECK(actions == (VOICE_ACTION_UPDATE_UI | VOICE_ACTION_SET_VOLUME));
    CHECK(f.state == VOICE_STATE_BOOT);

    actions = send_type(&f, VOICE_EVENT_DOWN_CLICK);
    CHECK(f.snap.volume == 70);
    CHECK(actions == (VOICE_ACTION_UPDATE_UI | VOICE_ACTION_SET_VOLUME));

    /* Clamp at 100. */
    for (int i = 0; i < 5; i++) {
        (void)send_type(&f, VOICE_EVENT_UP_CLICK);
    }
    CHECK(f.snap.volume == 100);
    actions = send_type(&f, VOICE_EVENT_UP_CLICK);
    CHECK(f.snap.volume == 100);
    CHECK(actions == (VOICE_ACTION_UPDATE_UI | VOICE_ACTION_SET_VOLUME));

    /* Clamp at 0. */
    for (int i = 0; i < 12; i++) {
        (void)send_type(&f, VOICE_EVENT_DOWN_CLICK);
    }
    CHECK(f.snap.volume == 0);
    actions = send_type(&f, VOICE_EVENT_DOWN_CLICK);
    CHECK(f.snap.volume == 0);
    CHECK(actions == (VOICE_ACTION_UPDATE_UI | VOICE_ACTION_SET_VOLUME));

    /* Volume works in every state, including PROVISIONING. */
    fixture_init(&f);
    (void)boot(&f, false, false);
    (void)send_type(&f, VOICE_EVENT_UP_CLICK);
    CHECK(f.state == VOICE_STATE_PROVISIONING);
    CHECK(f.snap.volume == 80);
    return true;
}

static bool test_listen_cancel(void)
{
    fixture_t f;
    fixture_init(&f);
    CHECK(reach_idle(&f));

    /* UP in LISTENING cancels without changing volume. */
    uint32_t actions = send_type(&f, VOICE_EVENT_OK_CLICK);
    CHECK(f.state == VOICE_STATE_LISTENING);
    CHECK(actions == (VOICE_ACTION_START_LISTEN | VOICE_ACTION_UPDATE_UI));
    actions = send_type(&f, VOICE_EVENT_UP_CLICK);
    CHECK(f.state == VOICE_STATE_IDLE);
    CHECK(f.snap.volume == 70);
    CHECK(actions == (VOICE_ACTION_CANCEL_LISTEN | VOICE_ACTION_UPDATE_UI));
    CHECK((actions & VOICE_ACTION_SET_VOLUME) == 0);

    /* DOWN in LISTENING also cancels, clears stale error, and keeps volume. */
    actions = send_type(&f, VOICE_EVENT_OK_CLICK);
    CHECK(f.state == VOICE_STATE_LISTENING);
    snprintf(f.snap.error, sizeof(f.snap.error), "%s", "stale error");
    actions = send_type(&f, VOICE_EVENT_DOWN_CLICK);
    CHECK(f.state == VOICE_STATE_IDLE);
    CHECK(f.snap.volume == 70);
    CHECK(f.snap.error[0] == '\0');
    CHECK(actions == (VOICE_ACTION_CANCEL_LISTEN | VOICE_ACTION_UPDATE_UI));
    CHECK((actions & VOICE_ACTION_SET_VOLUME) == 0);

    /* Non-LISTENING states keep adjusting volume. */
    actions = send_type(&f, VOICE_EVENT_UP_CLICK);
    CHECK(f.state == VOICE_STATE_IDLE);
    CHECK(f.snap.volume == 80);
    CHECK(actions == (VOICE_ACTION_UPDATE_UI | VOICE_ACTION_SET_VOLUME));

    /* A new OK after cancel starts a fresh listen with unchanged volume. */
    actions = send_type(&f, VOICE_EVENT_OK_CLICK);
    CHECK(f.state == VOICE_STATE_LISTENING);
    CHECK(actions == (VOICE_ACTION_START_LISTEN | VOICE_ACTION_UPDATE_UI));
    actions = send_type(&f, VOICE_EVENT_DOWN_CLICK);
    CHECK(f.state == VOICE_STATE_IDLE);
    CHECK(f.snap.volume == 80);
    CHECK(actions == (VOICE_ACTION_CANCEL_LISTEN | VOICE_ACTION_UPDATE_UI));
    CHECK((actions & VOICE_ACTION_SET_VOLUME) == 0);
    return true;
}

static bool test_long_ok(void)
{
    fixture_t f;
    fixture_init(&f);

    /* From BOOT there is no chat to stop. */
    uint32_t actions = send_type(&f, VOICE_EVENT_LONG_OK);
    CHECK(f.state == VOICE_STATE_PROVISIONING);
    CHECK(actions == (VOICE_ACTION_START_PROVISIONING | VOICE_ACTION_UPDATE_UI));

    /* From IDLE, long OK starts a child voice reply recording. */
    CHECK(reach_idle(&f));
    actions = send_type(&f, VOICE_EVENT_LONG_OK);
    CHECK(f.state == VOICE_STATE_IDLE);
    CHECK(actions == (VOICE_ACTION_START_RECORDING | VOICE_ACTION_UPDATE_UI));
    CHECK(f.snap.session_connected);
    CHECK(f.snap.wifi_connected);

    /* During a chat turn long OK is ignored. */
    (void)send_type(&f, VOICE_EVENT_OK_CLICK);
    CHECK(f.state == VOICE_STATE_LISTENING);
    actions = send_type(&f, VOICE_EVENT_LONG_OK);
    CHECK(f.state == VOICE_STATE_LISTENING);
    CHECK(actions == VOICE_ACTION_NONE);
    (void)send_type(&f, VOICE_EVENT_OK_CLICK);
    CHECK(f.state == VOICE_STATE_THINKING);
    actions = send_type(&f, VOICE_EVENT_LONG_OK);
    CHECK(f.state == VOICE_STATE_THINKING);
    CHECK(actions == VOICE_ACTION_NONE);
    (void)tts(&f, VOICE_TTS_SPEECH_STARTED);
    CHECK(f.state == VOICE_STATE_SPEAKING);
    actions = send_type(&f, VOICE_EVENT_LONG_OK);
    CHECK(f.state == VOICE_STATE_SPEAKING);
    CHECK(actions == VOICE_ACTION_NONE);

    /* From ACTIVATING, clear activation state and stop chat. */
    fixture_init(&f);
    (void)boot(&f, true, true);
    (void)info(&f, true, true, "123456", "hint", 60000, NULL, false);
    actions = send_type(&f, VOICE_EVENT_LONG_OK);
    CHECK(f.state == VOICE_STATE_PROVISIONING);
    CHECK(actions == (VOICE_ACTION_STOP_CHAT |
                      VOICE_ACTION_START_PROVISIONING | VOICE_ACTION_UPDATE_UI));
    CHECK(f.snap.activation_code[0] == '\0');
    CHECK(f.snap.activation_remaining_s == 0);

    /* From ERROR, stop chat and clear error. */
    fixture_init(&f);
    (void)error_event(&f, "boom");
    actions = send_type(&f, VOICE_EVENT_LONG_OK);
    CHECK(f.state == VOICE_STATE_PROVISIONING);
    CHECK(actions == (VOICE_ACTION_STOP_CHAT |
                      VOICE_ACTION_START_PROVISIONING | VOICE_ACTION_UPDATE_UI));
    CHECK(f.snap.error[0] == '\0');
    return true;
}

static bool test_ok_click_unread_message(void)
{
    fixture_t f;
    fixture_init(&f);
    CHECK(reach_idle(&f));

    voice_state_event_t ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = VOICE_EVENT_OK_CLICK;
    ev.has_unread = true;
    uint32_t actions = send_event(&f, &ev);
    CHECK(f.state == VOICE_STATE_IDLE);
    CHECK(actions == (VOICE_ACTION_PLAY_MESSAGE | VOICE_ACTION_UPDATE_UI));

    /* Without unread messages OK click keeps the xiaozhi chat path. */
    memset(&ev, 0, sizeof(ev));
    ev.type = VOICE_EVENT_OK_CLICK;
    actions = send_event(&f, &ev);
    CHECK(f.state == VOICE_STATE_LISTENING);
    CHECK(actions == (VOICE_ACTION_START_LISTEN | VOICE_ACTION_UPDATE_UI));
    return true;
}

static bool test_action_bits_unique(void)
{
    const uint32_t bits[] = {
        VOICE_ACTION_START_PROVISIONING,
        VOICE_ACTION_STOP_PROVISIONING,
        VOICE_ACTION_CONNECT_WIFI,
        VOICE_ACTION_REQUEST_XIAOZHI_INFO,
        VOICE_ACTION_START_CHAT,
        VOICE_ACTION_STOP_CHAT,
        VOICE_ACTION_START_LISTEN,
        VOICE_ACTION_STOP_LISTEN,
        VOICE_ACTION_ABORT_SPEAKING,
        VOICE_ACTION_RETRY,
        VOICE_ACTION_UPDATE_UI,
        VOICE_ACTION_SET_VOLUME,
        VOICE_ACTION_CANCEL_LISTEN,
        VOICE_ACTION_PLAY_MESSAGE,
        VOICE_ACTION_START_RECORDING,
    };
    for (size_t i = 0; i < sizeof(bits) / sizeof(bits[0]); i++) {
        CHECK(bits[i] != 0u);
        for (size_t j = i + 1; j < sizeof(bits) / sizeof(bits[0]); j++) {
            CHECK((bits[i] & bits[j]) == 0u);
        }
    }
    return true;
}

static bool test_battery_and_error(void)
{
    fixture_t f;
    fixture_init(&f);
    CHECK(reach_idle(&f));

    uint32_t actions = battery(&f, 87, 4021);
    CHECK(f.state == VOICE_STATE_IDLE);
    CHECK(f.snap.state == VOICE_STATE_IDLE);
    CHECK(f.snap.battery_soc == 87);
    CHECK(f.snap.battery_mv == 4021);
    CHECK(actions == VOICE_ACTION_UPDATE_UI);

    actions = battery(&f, -1, -1);
    CHECK(f.state == VOICE_STATE_IDLE);
    CHECK(f.snap.battery_soc == -1);
    CHECK(f.snap.battery_mv == -1);
    CHECK(actions == VOICE_ACTION_UPDATE_UI);

    /* Error from IDLE goes to ERROR; empty text gets a fallback. */
    actions = error_event(&f, "wifi lost");
    CHECK(f.state == VOICE_STATE_ERROR);
    CHECK(actions == VOICE_ACTION_UPDATE_UI);
    CHECK(strcmp(f.snap.error, "wifi lost") == 0);

    fixture_init(&f);
    (void)error_event(&f, NULL);
    CHECK(f.state == VOICE_STATE_ERROR);
    CHECK(strcmp(f.snap.error, "Unknown error") == 0);

    /* An error event while SPEAKING still goes to ERROR. */
    fixture_init(&f);
    CHECK(reach_idle(&f));
    (void)send_type(&f, VOICE_EVENT_OK_CLICK);
    (void)tts(&f, VOICE_TTS_SPEECH_STARTED);
    (void)error_event(&f, "transport");
    CHECK(f.state == VOICE_STATE_ERROR);
    return true;
}

static bool test_invalid_inputs(void)
{
    fixture_t f;
    fixture_init(&f);
    (void)boot(&f, true, true);
    (void)info(&f, true, true, "123456", "hint", 60000, NULL, false);

    voice_state_event_t ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = (voice_state_event_type_t)999;

    uint32_t actions = 0xFFFFFFFFu;
    voice_state_handle(&f.state, &ev, &f.snap, &actions);
    CHECK(actions == VOICE_ACTION_NONE);
    CHECK(f.state == VOICE_STATE_ACTIVATING);
    CHECK(strcmp(f.snap.activation_code, "123456") == 0);

    /* NULL event clears actions and leaves the state alone. */
    actions = 0xFFFFFFFFu;
    voice_state_handle(&f.state, NULL, &f.snap, &actions);
    CHECK(actions == VOICE_ACTION_NONE);
    CHECK(f.state == VOICE_STATE_ACTIVATING);

    /* Unknown enum values in known event types are ignored. */
    memset(&ev, 0, sizeof(ev));
    ev.type = VOICE_EVENT_WIFI_STATE;
    ev.data.wifi_state = (voice_wifi_state_t)999;
    actions = 0xFFFFFFFFu;
    voice_state_handle(&f.state, &ev, &f.snap, &actions);
    CHECK(actions == VOICE_ACTION_NONE);
    CHECK(f.state == VOICE_STATE_ACTIVATING);

    memset(&ev, 0, sizeof(ev));
    ev.type = VOICE_EVENT_SESSION;
    ev.data.session = (voice_session_state_t)999;
    actions = 0xFFFFFFFFu;
    voice_state_handle(&f.state, &ev, &f.snap, &actions);
    CHECK(actions == VOICE_ACTION_NONE);

    memset(&ev, 0, sizeof(ev));
    ev.type = VOICE_EVENT_TTS_STATE;
    ev.data.tts_state = (voice_tts_state_t)999;
    actions = 0xFFFFFFFFu;
    voice_state_handle(&f.state, &ev, &f.snap, &actions);
    CHECK(actions == VOICE_ACTION_NONE);

    /* NULL state or snapshot must not crash; actions is still cleared. */
    actions = 0xFFFFFFFFu;
    voice_state_handle(NULL, &ev, &f.snap, &actions);
    CHECK(actions == VOICE_ACTION_NONE);
    actions = 0xFFFFFFFFu;
    voice_state_handle(&f.state, &ev, NULL, &actions);
    CHECK(actions == VOICE_ACTION_NONE);
    actions = 0xFFFFFFFFu;
    voice_state_handle(&f.state, &ev, &f.snap, NULL);
    CHECK(f.state == VOICE_STATE_ACTIVATING);

    /* Truncation of long strings must keep the buffers terminated. */
    fixture_init(&f);
    (void)boot(&f, true, true);
    char long_code[200];
    memset(long_code, 'A', sizeof(long_code) - 1);
    long_code[sizeof(long_code) - 1] = '\0';
    (void)info(&f, true, true, long_code, long_code, 60000, NULL, false);
    CHECK(strlen(f.snap.activation_code) == VOICE_ACTIVATION_CODE_MAX - 1);
    CHECK(strlen(f.snap.activation_hint) == VOICE_ACTIVATION_HINT_MAX - 1);

    char long_error[200];
    memset(long_error, 'E', sizeof(long_error) - 1);
    long_error[sizeof(long_error) - 1] = '\0';
    (void)error_event(&f, long_error);
    CHECK(strlen(f.snap.error) == VOICE_ERROR_MAX - 1);
    return true;
}

typedef struct {
    const char *name;
    bool (*fn)(void);
} test_case_t;

int main(void)
{
    static const test_case_t tests[] = {
        {"init_defaults", test_init_defaults},
        {"boot_no_credentials", test_boot_no_credentials},
        {"boot_with_credentials", test_boot_with_credentials},
        {"wifi_transitions", test_wifi_transitions},
        {"info_requires_activation", test_info_requires_activation},
        {"info_no_activation_and_error", test_info_no_activation_and_error},
        {"activation_result", test_activation_result},
        {"activation_tick", test_activation_tick},
        {"session", test_session},
        {"ok_click", test_ok_click},
        {"tts_and_playback", test_tts_and_playback},
        {"volume", test_volume},
        {"listen_cancel", test_listen_cancel},
        {"long_ok", test_long_ok},
        {"ok_click_unread_message", test_ok_click_unread_message},
        {"action_bits_unique", test_action_bits_unique},
        {"battery_and_error", test_battery_and_error},
        {"invalid_inputs", test_invalid_inputs},
    };

    size_t failed = 0;
    for (size_t i = 0; i < sizeof(tests) / sizeof(tests[0]); i++) {
        if (!tests[i].fn()) {
            fprintf(stderr, "test %s FAILED\n", tests[i].name);
            failed++;
        } else {
            printf("ok %s\n", tests[i].name);
        }
    }

    if (failed != 0) {
        fprintf(stderr, "%zu test(s) failed\n", failed);
        return 1;
    }
    printf("All %zu voice_state tests passed\n", sizeof(tests) / sizeof(tests[0]));
    return 0;
}
