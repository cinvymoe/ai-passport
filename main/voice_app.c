#include "voice_app.h"

#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "app_events.h"
#include "bsp_display.h"
#include "esp_err.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "nvs_flash.h"
#include "voice_audio.h"
#include "voice_battery.h"
#include "voice_input.h"
#include "voice_message.h"
#include "voice_net.h"
#include "voice_state.h"
#include "voice_ui.h"
#include "voice_xiaozhi.h"

#define VOICE_APP_QUEUE_DEPTH 8u
#define VOICE_APP_TASK_STACK 6144u
#define VOICE_APP_TASK_PRIORITY 5
#define VOICE_APP_RECEIVE_TIMEOUT_MS 200
#define VOICE_APP_STATS_PERIOD_MS 30000
#define VOICE_APP_THINKING_TIMEOUT_MS 20000u
#define VOICE_APP_INITIAL_VOLUME 70u

/* Fixed provisioning AP password. Never log or repeat it outside this source. */
#define VOICE_AP_PASSWORD "aipassport"
#define VOICE_AP_URL "http://192.168.4.1"

static const char *TAG = "voice_app";

static QueueHandle_t s_queue;
static TaskHandle_t s_app_task;
static voice_state_t s_state;
static voice_state_snapshot_t s_snap;
static char s_ap_ssid[32];
static char s_ap_password[32];
static char s_ap_url[48];
static int64_t s_tick_anchor_ms;
static int64_t s_thinking_anchor_ms;
static volatile bool s_accept_downlink;
static bool s_listen_pending;
static bool s_tts_stop_pending;
static bool s_started;
static bool s_audio_ready;
static bool s_xiaozhi_ready;
static uint32_t s_event_drops;
static int s_last_battery_soc = -2;
static int s_last_battery_mv = -2;

static int64_t now_ms(void)
{
    return esp_timer_get_time() / 1000;
}

static void copy_text(char *dst, size_t cap, const char *src)
{
    if (dst == NULL || cap == 0) {
        return;
    }
    if (src == NULL) {
        dst[0] = '\0';
        return;
    }
    (void)snprintf(dst, cap, "%s", src);
}

static const char *state_name(voice_state_t state)
{
    switch (state) {
    case VOICE_STATE_BOOT:
        return "BOOT";
    case VOICE_STATE_PROVISIONING:
        return "PROVISIONING";
    case VOICE_STATE_CONNECTING:
        return "CONNECTING";
    case VOICE_STATE_ACTIVATING:
        return "ACTIVATING";
    case VOICE_STATE_IDLE:
        return "IDLE";
    case VOICE_STATE_LISTENING:
        return "LISTENING";
    case VOICE_STATE_THINKING:
        return "THINKING";
    case VOICE_STATE_SPEAKING:
        return "SPEAKING";
    case VOICE_STATE_ERROR:
        return "ERROR";
    default:
        return "UNKNOWN";
    }
}

static const char *reset_reason_name(esp_reset_reason_t reason)
{
    switch (reason) {
    case ESP_RST_POWERON:
        return "poweron";
    case ESP_RST_EXT:
        return "external";
    case ESP_RST_SW:
        return "software";
    case ESP_RST_PANIC:
        return "panic";
    case ESP_RST_INT_WDT:
        return "interrupt-wdt";
    case ESP_RST_TASK_WDT:
        return "task-wdt";
    case ESP_RST_WDT:
        return "wdt";
    case ESP_RST_DEEPSLEEP:
        return "deepsleep";
    case ESP_RST_BROWNOUT:
        return "brownout";
    case ESP_RST_SDIO:
        return "sdio";
    case ESP_RST_USB:
        return "usb";
    case ESP_RST_JTAG:
        return "jtag";
    case ESP_RST_EFUSE:
        return "efuse";
    case ESP_RST_PWR_GLITCH:
        return "power-glitch";
    case ESP_RST_CPU_LOCKUP:
        return "cpu-lockup";
    case ESP_RST_UNKNOWN:
    default:
        return "unknown";
    }
}

static bool post_event(const app_event_t *ev)
{
    if (s_queue == NULL || ev == NULL) {
        return false;
    }
    if (xQueueSend(s_queue, ev, 0) != pdTRUE) {
        __atomic_add_fetch(&s_event_drops, 1u, __ATOMIC_RELAXED);
        return false;
    }
    return true;
}

static void post_errorf(const char *fmt, ...)
{
    char text[APP_EVENT_ERROR_MAX];
    va_list args;

    va_start(args, fmt);
    (void)vsnprintf(text, sizeof(text), fmt, args);
    va_end(args);

    app_event_t ev = {0};
    ev.type = APP_EVENT_ERROR;
    copy_text(ev.data.error, sizeof(ev.data.error), text);
    (void)post_event(&ev);
}

static bool audio_send_opus(const uint8_t *data, size_t len, uint32_t timestamp_ms, void *ctx)
{
    (void)ctx;
    if (voice_message_capture_opus(data, len, timestamp_ms)) {
        return true;
    }
    if (!s_xiaozhi_ready) {
        return false;
    }
    return voice_xiaozhi_send_opus(data, len, timestamp_ms) == ESP_OK;
}

static void input_cb(voice_input_event_t ev, void *ctx)
{
    (void)ctx;
    app_event_t out = {0};
    out.type = APP_EVENT_BUTTON;
    switch (ev) {
    case VOICE_INPUT_EV_OK_CLICK:
        out.data.button = APP_BUTTON_OK_CLICK;
        break;
    case VOICE_INPUT_EV_OK_LONG:
        out.data.button = APP_BUTTON_OK_LONG;
        break;
    case VOICE_INPUT_EV_OK_RELEASE:
        out.data.button = APP_BUTTON_OK_RELEASE;
        break;
    case VOICE_INPUT_EV_UP_CLICK:
        out.data.button = APP_BUTTON_UP_CLICK;
        break;
    case VOICE_INPUT_EV_DOWN_CLICK:
        out.data.button = APP_BUTTON_DOWN_CLICK;
        break;
    default:
        return;
    }
    (void)post_event(&out);
}

static void msg_cb(voice_message_event_t ev, const char *detail, void *ctx)
{
    (void)ctx;
    app_event_t out = {0};
    switch (ev) {
    case VOICE_MESSAGE_EV_UPDATE:
        out.type = APP_EVENT_MSG_UPDATE;
        break;
    case VOICE_MESSAGE_EV_PLAY_DONE:
        out.type = APP_EVENT_MSG_PLAY_DONE;
        break;
    case VOICE_MESSAGE_EV_UPLOAD_DONE:
        out.type = APP_EVENT_MSG_UPLOAD_DONE;
        out.data.msg_upload.ok = (detail == NULL);
        if (detail != NULL) {
            copy_text(out.data.msg_upload.error, sizeof(out.data.msg_upload.error), detail);
        }
        break;
    default:
        return;
    }
    (void)post_event(&out);
}

static void battery_cb(int soc, int mv, void *ctx)
{
    (void)ctx;
    app_event_t out = {0};
    out.type = APP_EVENT_BATTERY;
    out.data.battery.soc = soc;
    out.data.battery.mv = mv;
    (void)post_event(&out);
}

static void audio_cb(voice_audio_event_t ev, void *ctx)
{
    (void)ctx;
    if (ev == VOICE_AUDIO_EV_PLAYBACK_DONE) {
        app_event_t out = {0};
        out.type = APP_EVENT_AUDIO_PLAYBACK_DONE;
        (void)post_event(&out);
    } else if (ev == VOICE_AUDIO_EV_ERROR) {
        /*
         * Capture read errors are retried inside the capture task while
         * listening; surface playback failures so a reply cannot remain stuck
         * in THINKING/SPEAKING after the decoder or write path failed.
         */
        if (s_audio_ready && voice_audio_is_listening()) {
            return;
        }
        if (s_snap.state == VOICE_STATE_THINKING || s_snap.state == VOICE_STATE_SPEAKING) {
            post_errorf("audio: playback error");
        }
    }
}

static void net_cb(voice_net_event_t ev, const char *detail, void *ctx)
{
    (void)ctx;
    app_event_t out = {0};

    switch (ev) {
    case VOICE_NET_EV_CONNECTING:
        out.type = APP_EVENT_WIFI_STATE;
        out.data.wifi_state = APP_WIFI_CONNECTING;
        break;
    case VOICE_NET_EV_CONNECTED:
        out.type = APP_EVENT_WIFI_STATE;
        out.data.wifi_state = APP_WIFI_CONNECTED;
        break;
    case VOICE_NET_EV_PROVISIONING_STARTED:
        out.type = APP_EVENT_WIFI_STATE;
        out.data.wifi_state = APP_WIFI_PROVISIONING;
        break;
    case VOICE_NET_EV_PROVISIONING_SAVED:
        out.type = APP_EVENT_WIFI_STATE;
        out.data.wifi_state = APP_WIFI_PROVISIONING_SAVED;
        break;
    case VOICE_NET_EV_DISCONNECTED:
        if (detail == NULL || strcmp(detail, "cleared") == 0) {
            return;
        }
        out.type = APP_EVENT_WIFI_STATE;
        out.data.wifi_state = APP_WIFI_ERROR;
        break;
    case VOICE_NET_EV_ERROR:
        if (detail != NULL && strcmp(detail, "credentials_load_failed") == 0) {
            out.type = APP_EVENT_WIFI_STATE;
            out.data.wifi_state = APP_WIFI_ERROR;
            break;
        }
        post_errorf("net: %s", detail != NULL ? detail : "error");
        return;
    default:
        return;
    }
    (void)post_event(&out);
}

static void xiaozhi_cb(const voice_xiaozhi_event_t *ev, void *ctx)
{
    (void)ctx;
    if (ev == NULL) {
        return;
    }

    app_event_t out = {0};

    switch (ev->type) {
    case VOICE_XIAOZHI_EVENT_AUDIO_OPUS:
        if (!s_accept_downlink || !s_audio_ready || ev->data == NULL || ev->len == 0) {
            return;
        }
        esp_err_t play_err = voice_audio_play_opus(
            ev->data, ev->len, ev->sample_rate > 0 ? (uint32_t)ev->sample_rate : 0u,
            ev->timestamp_ms);
        if (play_err == ESP_ERR_NO_MEM) {
            ESP_LOGE(TAG, "playback rejected: no heap headroom");
            post_errorf("audio: playback rejected: %s", esp_err_to_name(play_err));
        } else if (play_err != ESP_OK) {
            ESP_LOGW(TAG, "playback dropped: %s", esp_err_to_name(play_err));
        }
        return;

    case VOICE_XIAOZHI_EVENT_INFO_DONE:
        out.type = APP_EVENT_XIAOZHI_INFO;
        out.data.xiaozhi_info.ok = ev->ok;
        out.data.xiaozhi_info.has_activation_code = ev->has_activation_code;
        out.data.xiaozhi_info.activation_challenge_required = ev->activation_challenge_required;
        copy_text(out.data.xiaozhi_info.activation_code,
                  sizeof(out.data.xiaozhi_info.activation_code), ev->activation_code);
        copy_text(out.data.xiaozhi_info.activation_message,
                  sizeof(out.data.xiaozhi_info.activation_message), ev->activation_message);
        out.data.xiaozhi_info.activation_timeout_ms = ev->activation_timeout_ms;
        copy_text(out.data.xiaozhi_info.error,
                  sizeof(out.data.xiaozhi_info.error), ev->error);
        (void)post_event(&out);
        return;

    case VOICE_XIAOZHI_EVENT_ACTIVATION_DONE:
        out.type = APP_EVENT_ACTIVATION_RESULT;
        out.data.activation_result.ok = ev->ok;
        out.data.activation_result.pending = false;
        copy_text(out.data.activation_result.error,
                  sizeof(out.data.activation_result.error), ev->error);
        (void)post_event(&out);
        return;

    case VOICE_XIAOZHI_EVENT_CONNECTED:
        out.type = APP_EVENT_SESSION;
        out.data.session_connected = true;
        (void)post_event(&out);
        return;

    case VOICE_XIAOZHI_EVENT_DISCONNECTED:
        out.type = APP_EVENT_SESSION;
        out.data.session_connected = false;
        (void)post_event(&out);
        return;

    case VOICE_XIAOZHI_EVENT_AUDIO_CHANNEL_OPENED:
        out.type = APP_EVENT_AUDIO_CHANNEL;
        out.data.audio_channel_open = true;
        (void)post_event(&out);
        return;

    case VOICE_XIAOZHI_EVENT_AUDIO_CHANNEL_CLOSED:
        s_accept_downlink = false;
        out.type = APP_EVENT_AUDIO_CHANNEL;
        out.data.audio_channel_open = false;
        (void)post_event(&out);
        return;

    case VOICE_XIAOZHI_EVENT_TTS_STATE:
        if (ev->tts_state == VOICE_XIAOZHI_TTS_START) {
            s_accept_downlink = true;
            out.data.tts_state = APP_TTS_SPEECH_STARTED;
        } else if (ev->tts_state == VOICE_XIAOZHI_TTS_STOP) {
            s_accept_downlink = false;
            out.data.tts_state = APP_TTS_SPEECH_STOPPED;
        } else if (ev->tts_state == VOICE_XIAOZHI_TTS_SENTENCE_START) {
            out.data.tts_state = APP_TTS_SENTENCE_START;
        } else {
            return;
        }
        out.type = APP_EVENT_TTS_STATE;
        (void)post_event(&out);
        return;

    case VOICE_XIAOZHI_EVENT_ERROR:
        if (ev->source[0] != '\0' && strcmp(ev->source, "send_opus") == 0) {
            return;
        }
        if (ev->source[0] != '\0' && strcmp(ev->source, "abort_speaking") == 0) {
            ESP_LOGW(TAG, "abort speaking ignored: %s",
                     ev->error[0] != '\0' ? ev->error : esp_err_to_name(ev->error_code));
            return;
        }
        post_errorf("xiaozhi: %s: %s",
                    ev->source[0] != '\0' ? ev->source : "error",
                    ev->error[0] != '\0' ? ev->error : esp_err_to_name(ev->error_code));
        return;

    case VOICE_XIAOZHI_EVENT_TEXT:
        ESP_LOGI(TAG, "text %s len=%u",
                 ev->text_role == VOICE_XIAOZHI_TEXT_USER ? "user" : "assistant",
                 (unsigned)strlen(ev->text));
        return;

    default:
        /* legacy SPEECH_*, SYSTEM_CMD and unknown events are not used. */
        return;
    }
}

static void refresh_ui(void)
{
    voice_ui_model_t model = {0};

    switch (s_snap.state) {
    case VOICE_STATE_BOOT:
        model.screen = VOICE_UI_SCREEN_BOOT;
        break;
    case VOICE_STATE_PROVISIONING:
        model.screen = VOICE_UI_SCREEN_PROVISIONING;
        break;
    case VOICE_STATE_CONNECTING:
        model.screen = VOICE_UI_SCREEN_CONNECTING;
        break;
    case VOICE_STATE_ACTIVATING:
        model.screen = VOICE_UI_SCREEN_ACTIVATING;
        break;
    case VOICE_STATE_IDLE:
        model.screen = VOICE_UI_SCREEN_IDLE;
        break;
    case VOICE_STATE_LISTENING:
        model.screen = VOICE_UI_SCREEN_LISTENING;
        break;
    case VOICE_STATE_THINKING:
        model.screen = VOICE_UI_SCREEN_THINKING;
        break;
    case VOICE_STATE_SPEAKING:
        model.screen = VOICE_UI_SCREEN_SPEAKING;
        break;
    case VOICE_STATE_ERROR:
        model.screen = VOICE_UI_SCREEN_ERROR;
        break;
    default:
        model.screen = VOICE_UI_SCREEN_BOOT;
        break;
    }

    model.volume = s_snap.volume;
    model.battery_soc = s_snap.battery_soc;
    model.wifi_connected = s_snap.wifi_connected;
    model.wifi_connect_failed = s_snap.wifi_connect_failed;

    if (s_snap.state == VOICE_STATE_PROVISIONING) {
        copy_text(model.ap_ssid, sizeof(model.ap_ssid), s_ap_ssid);
        copy_text(model.ap_password, sizeof(model.ap_password), s_ap_password);
        copy_text(model.ap_url, sizeof(model.ap_url), s_ap_url);
    } else if (s_snap.state == VOICE_STATE_ACTIVATING) {
        copy_text(model.activation_code, sizeof(model.activation_code), s_snap.activation_code);
        copy_text(model.activation_hint, sizeof(model.activation_hint), "xiaozhi.me");
        model.activation_remaining_s = s_snap.activation_remaining_s;
    } else if (s_snap.state == VOICE_STATE_ERROR) {
        copy_text(model.detail, sizeof(model.detail), s_snap.error);
    }

    if (s_snap.state == VOICE_STATE_IDLE) {
        voice_message_status_t msg = {0};
        if (voice_message_get_status(&msg)) {
            copy_text(model.bind_code, sizeof(model.bind_code), msg.bind_code);
            copy_text(model.qr_uri, sizeof(model.qr_uri), msg.qr_uri);
            model.parent_count = msg.parent_count;
            model.unread_count = msg.unread_count;
            if (msg.recording) {
                model.screen = VOICE_UI_SCREEN_RECORDING;
            } else if (msg.upload_failed) {
                model.screen = VOICE_UI_SCREEN_MSG_ERROR;
                copy_text(model.detail, sizeof(model.detail), msg.error);
            } else if (msg.playing) {
                model.screen = VOICE_UI_SCREEN_PLAYING;
            } else if (msg.uploading) {
                model.screen = VOICE_UI_SCREEN_SENDING;
            } else if (msg.bound_notice) {
                model.screen = VOICE_UI_SCREEN_BOUND;
            } else if (!msg.bound && msg.bind_code[0] != '\0') {
                model.screen = VOICE_UI_SCREEN_BIND;
            } else if (msg.unread_count > 0) {
                model.screen = VOICE_UI_SCREEN_UNREAD;
            }
        }
    }

    voice_ui_apply(&model);
}

static void log_task_hwm(const char *name)
{
    TaskHandle_t task = xTaskGetHandle(name);
    if (task == NULL) {
        ESP_LOGI(TAG, "stack %s hwm=na", name);
        return;
    }
    ESP_LOGI(TAG, "stack %s hwm=%lu", name,
             (unsigned long)uxTaskGetStackHighWaterMark(task));
}

static void log_stage_heap(const char *stage)
{
    ESP_LOGI(TAG, "heap after %s: free=%lu min=%lu largest=%lu", stage,
             (unsigned long)esp_get_free_heap_size(),
             (unsigned long)esp_get_minimum_free_heap_size(),
             (unsigned long)heap_caps_get_largest_free_block(
                 MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
}

static void log_diagnostics(void)
{
    ESP_LOGI(TAG, "heap free=%lu min=%lu largest=%lu",
             (unsigned long)esp_get_free_heap_size(),
             (unsigned long)esp_get_minimum_free_heap_size(),
             (unsigned long)heap_caps_get_largest_free_block(
                 MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));

    voice_audio_stats_t st = {0};
    voice_audio_get_stats(&st);
    ESP_LOGI(TAG,
             "audio rate=%lu frames=%lu send_fail=%lu read_err=%lu enc_err=%lu play_q=%lu drop=%lu dec_err=%lu write_err=%lu aborts=%lu cap_hwm=%lu play_hwm=%lu",
             (unsigned long)st.playback_rate_hz,
             (unsigned long)st.capture_frames,
             (unsigned long)st.send_failures,
             (unsigned long)st.capture_read_errors,
             (unsigned long)st.encode_errors,
             (unsigned long)st.play_queued,
             (unsigned long)st.play_dropped,
             (unsigned long)st.play_decode_errors,
             (unsigned long)st.play_write_errors,
             (unsigned long)st.play_aborts,
             (unsigned long)st.capture_stack_hwm,
             (unsigned long)st.playback_stack_hwm);
    ESP_LOGI(TAG, "audio heap init_before=%lu init_after=%lu enc_open=%lu dec_open=%lu",
             (unsigned long)st.heap_before_init,
             (unsigned long)st.heap_after_init,
             (unsigned long)st.enc_open_heap,
             (unsigned long)st.dec_open_heap);
    ESP_LOGI(TAG, "modules ready audio=%d xiaozhi=%d", (int)s_audio_ready,
             (int)s_xiaozhi_ready);
    ESP_LOGI(TAG, "stack voice_app hwm=%lu",
             (unsigned long)uxTaskGetStackHighWaterMark(NULL));
    log_task_hwm("voice_xz");
    log_task_hwm("voice_net");
    log_task_hwm("voice_input");
    log_task_hwm("voice_battery");
    log_task_hwm("voice_msg");
    ESP_LOGI(TAG, "events dropped=%lu",
             (unsigned long)__atomic_load_n(&s_event_drops, __ATOMIC_RELAXED));
}

static esp_err_t ensure_xiaozhi_ready(void)
{
    if (s_xiaozhi_ready) {
        return ESP_OK;
    }
    log_stage_heap("xiaozhi pre");

    voice_xiaozhi_config_t cfg = {0};
    cfg.on_event = xiaozhi_cb;
    cfg.ctx = NULL;
    cfg.task_stack_size = 0;
    cfg.task_priority = 0;
    esp_err_t err = voice_xiaozhi_init(&cfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "xiaozhi init failed: %s", esp_err_to_name(err));
        post_errorf("app: xiaozhi init failed: %s", esp_err_to_name(err));
        return err;
    }
    s_xiaozhi_ready = true;
    ESP_LOGI(TAG, "xiaozhi ready");
    log_stage_heap("xiaozhi");
    return ESP_OK;
}

static esp_err_t ensure_audio_ready(void)
{
    if (s_audio_ready) {
        return ESP_OK;
    }
    log_stage_heap("audio pre");

    voice_audio_config_t cfg = {0};
    cfg.send_opus = audio_send_opus;
    cfg.on_event = audio_cb;
    cfg.ctx = NULL;
    cfg.initial_volume = s_snap.volume;
    esp_err_t err = voice_audio_init(&cfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "audio init failed: %s", esp_err_to_name(err));
        post_errorf("app: audio init failed: %s", esp_err_to_name(err));
        return err;
    }
    s_audio_ready = true;
    ESP_LOGI(TAG, "audio ready");
    log_stage_heap("audio");
    return ESP_OK;
}

static esp_err_t release_audio_xiaozhi_for_provisioning(void)
{
    s_accept_downlink = false;
    s_listen_pending = false;
    s_tts_stop_pending = false;

    if (s_xiaozhi_ready) {
        esp_err_t err = voice_xiaozhi_deinit();
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "xiaozhi release failed: %s", esp_err_to_name(err));
            return err;
        }
        s_xiaozhi_ready = false;
        ESP_LOGI(TAG, "xiaozhi released");
    }
    if (s_audio_ready) {
        esp_err_t err = voice_audio_deinit();
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "audio release failed: %s", esp_err_to_name(err));
            return err;
        }
        s_audio_ready = false;
        ESP_LOGI(TAG, "audio released");
    }
    log_stage_heap("audio/xiaozhi release");
    return ESP_OK;
}

static void dispatch_state_event(const voice_state_event_t *sev);
static void execute_actions(uint32_t actions);

static bool start_listening_now(void)
{
    if (s_snap.state != VOICE_STATE_LISTENING) {
        return true;
    }
    s_listen_pending = false;
    s_accept_downlink = false;
    if (!s_xiaozhi_ready || !s_audio_ready) {
        s_listen_pending = true;
        ESP_LOGW(TAG, "listen pending: modules not ready");
        return true;
    }

    esp_err_t err = voice_xiaozhi_start_listening();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "listen start request failed: %s", esp_err_to_name(err));
        post_errorf("xiaozhi: start_listening: %s", esp_err_to_name(err));
        return false;
    }
    err = voice_audio_start_listen();
    if (err != ESP_OK) {
        esp_err_t rollback = voice_xiaozhi_stop_listening();
        if (rollback != ESP_OK) {
            ESP_LOGW(TAG, "listen rollback failed: %s", esp_err_to_name(rollback));
        }
        ESP_LOGE(TAG, "audio listen start failed: %s", esp_err_to_name(err));
        post_errorf("audio: listen start failed: %s", esp_err_to_name(err));
        return false;
    }
    ESP_LOGI(TAG, "listen start");
    log_stage_heap("listen start");
    return true;
}

static void stop_session_for_reconnect(void)
{
    s_accept_downlink = false;
    s_listen_pending = false;
    s_tts_stop_pending = false;
    if (s_audio_ready) {
        voice_audio_abort_playback();
        if (voice_audio_is_listening()) {
            (void)voice_audio_stop_listen();
        }
    }
    if (s_xiaozhi_ready) {
        (void)voice_xiaozhi_stop_chat();
    }
}

static void dispatch_session(voice_session_state_t session)
{
    voice_state_event_t sev = {0};
    sev.type = VOICE_EVENT_SESSION;
    sev.data.session = session;
    dispatch_state_event(&sev);
}

static void dispatch_tts(voice_tts_state_t tts)
{
    voice_state_event_t sev = {0};
    sev.type = VOICE_EVENT_TTS_STATE;
    sev.data.tts_state = tts;
    dispatch_state_event(&sev);
}

static void execute_actions(uint32_t actions)
{
    if (actions & VOICE_ACTION_STOP_PROVISIONING) {
        esp_err_t err = voice_net_stop_provisioning();
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "stop provisioning failed: %s", esp_err_to_name(err));
        } else {
            log_stage_heap("provisioning stop");
        }
    }

    if (actions & VOICE_ACTION_STOP_CHAT) {
        s_accept_downlink = false;
        s_listen_pending = false;
        s_tts_stop_pending = false;
        if (s_audio_ready) {
            voice_audio_abort_playback();
            if (voice_audio_is_listening()) {
                (void)voice_audio_stop_listen();
            }
        }
        if (s_xiaozhi_ready) {
            esp_err_t err = voice_xiaozhi_stop_chat();
            if (err != ESP_OK) {
                ESP_LOGW(TAG, "stop chat failed: %s", esp_err_to_name(err));
            }
        }
    }

    if (actions & VOICE_ACTION_START_PROVISIONING) {
        log_stage_heap("provisioning pre");
        esp_err_t release_err = release_audio_xiaozhi_for_provisioning();
        if (release_err != ESP_OK) {
            ESP_LOGE(TAG, "module release failed: %s", esp_err_to_name(release_err));
            post_errorf("app: module release failed: %s", esp_err_to_name(release_err));
        } else {
            esp_err_t err = voice_net_start_provisioning_with_notice(
                s_snap.wifi_connect_failed);
            if (err != ESP_OK) {
                ESP_LOGE(TAG, "start provisioning failed: %s", esp_err_to_name(err));
                post_errorf("app: start provisioning failed: %s", esp_err_to_name(err));
            } else {
                log_stage_heap("provisioning start");
            }
        }
    }

    if (actions & VOICE_ACTION_CONNECT_WIFI) {
        esp_err_t err = voice_net_start();
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "connect wifi failed: %s", esp_err_to_name(err));
            post_errorf("app: connect wifi failed: %s", esp_err_to_name(err));
        }
    }

    if (actions & VOICE_ACTION_REQUEST_XIAOZHI_INFO) {
        if (ensure_xiaozhi_ready() == ESP_OK) {
            esp_err_t err = voice_xiaozhi_request_info();
            if (err != ESP_OK) {
                ESP_LOGE(TAG, "request info failed: %s", esp_err_to_name(err));
                post_errorf("app: request info failed: %s", esp_err_to_name(err));
            }
        }
    }

    if (actions & VOICE_ACTION_START_CHAT) {
        if (ensure_xiaozhi_ready() == ESP_OK && ensure_audio_ready() == ESP_OK) {
            esp_err_t err = voice_xiaozhi_start_chat();
            if (err != ESP_OK) {
                ESP_LOGE(TAG, "start chat failed: %s", esp_err_to_name(err));
                post_errorf("app: start chat failed: %s", esp_err_to_name(err));
            } else {
                err = voice_xiaozhi_open_audio_channel();
                if (err != ESP_OK) {
                    ESP_LOGE(TAG, "open audio channel failed: %s", esp_err_to_name(err));
                    post_errorf("app: open audio channel failed: %s", esp_err_to_name(err));
                }
            }
        }
    }

    if (actions & VOICE_ACTION_PLAY_MESSAGE) {
        if (ensure_audio_ready() == ESP_OK) {
            voice_message_replay_latest();
        } else {
            ESP_LOGW(TAG, "audio init failed for message playback");
        }
    }

    if (actions & VOICE_ACTION_START_RECORDING) {
        if (ensure_audio_ready() == ESP_OK) {
            esp_err_t err = voice_message_start_recording();
            if (err != ESP_OK) {
                ESP_LOGW(TAG, "start recording failed: %s", esp_err_to_name(err));
            }
        } else {
            ESP_LOGW(TAG, "audio init failed for recording");
        }
    }

    if (actions & VOICE_ACTION_STOP_LISTEN) {
        s_listen_pending = false;
        if (s_xiaozhi_ready && voice_xiaozhi_is_audio_channel_open()) {
            esp_err_t err = voice_xiaozhi_stop_listening();
            if (err != ESP_OK) {
                ESP_LOGW(TAG, "stop listening request failed: %s", esp_err_to_name(err));
                post_errorf("xiaozhi: stop_listening: %s", esp_err_to_name(err));
            }
        }
        if (s_audio_ready) {
            esp_err_t err = voice_audio_stop_listen();
            if (err != ESP_OK) {
                ESP_LOGW(TAG, "audio stop listen failed: %s", esp_err_to_name(err));
            }
        }
        ESP_LOGI(TAG, "listen stop");
        log_stage_heap("listen stop");
    }

    if (actions & VOICE_ACTION_CANCEL_LISTEN) {
        s_listen_pending = false;
        s_accept_downlink = false;
        s_tts_stop_pending = false;
        if (s_audio_ready) {
            esp_err_t err = voice_audio_stop_listen();
            if (err != ESP_OK) {
                ESP_LOGW(TAG, "audio stop listen failed: %s", esp_err_to_name(err));
            }
        }
        if (s_xiaozhi_ready && voice_xiaozhi_is_audio_channel_open()) {
            esp_err_t err = voice_xiaozhi_abort_speaking();
            if (err != ESP_OK) {
                ESP_LOGW(TAG, "abort speaking request failed: %s", esp_err_to_name(err));
            }
        }
        ESP_LOGI(TAG, "listen cancel");
        log_stage_heap("listen cancel");
    }

    if (actions & VOICE_ACTION_ABORT_SPEAKING) {
        s_accept_downlink = false;
        s_tts_stop_pending = false;
        if (s_audio_ready) {
            voice_audio_abort_playback();
        }
        if (s_xiaozhi_ready && voice_xiaozhi_is_audio_channel_open()) {
            esp_err_t err = voice_xiaozhi_abort_speaking();
            if (err != ESP_OK) {
                ESP_LOGW(TAG, "abort speaking request failed: %s", esp_err_to_name(err));
            }
        }
        ESP_LOGI(TAG, "abort speaking");
    }

    bool skip_ui_update = false;

    if (actions & VOICE_ACTION_START_LISTEN) {
        /* Release the previous state/message page before stopping playback and
         * allocating the Opus encoder/capture stack; create the listening page
         * only afterwards via VOICE_ACTION_UPDATE_UI so UI widgets cannot sit
         * between teardown and the large contiguous audio allocations. */
        voice_ui_release_page();
        if (s_xiaozhi_ready && s_audio_ready &&
            voice_xiaozhi_is_audio_channel_open()) {
            if (!start_listening_now()) {
                skip_ui_update = true;
            }
        } else {
            s_listen_pending = true;
            ESP_LOGI(TAG, "listen pending audio channel");
        }
    }

    if (actions & VOICE_ACTION_RETRY) {
        ESP_LOGI(TAG, "retry");
        if (voice_net_is_connected()) {
            if (ensure_xiaozhi_ready() == ESP_OK) {
                esp_err_t err = voice_xiaozhi_request_info();
                if (err != ESP_OK) {
                    ESP_LOGE(TAG, "retry info failed: %s", esp_err_to_name(err));
                    post_errorf("app: retry info failed: %s", esp_err_to_name(err));
                }
            }
        } else if (voice_net_has_credentials()) {
            esp_err_t err = voice_net_start();
            if (err != ESP_OK) {
                ESP_LOGE(TAG, "retry wifi failed: %s", esp_err_to_name(err));
                post_errorf("app: retry wifi failed: %s", esp_err_to_name(err));
            }
        } else {
            esp_err_t release_err = release_audio_xiaozhi_for_provisioning();
            if (release_err != ESP_OK) {
                ESP_LOGE(TAG, "module release failed: %s", esp_err_to_name(release_err));
                post_errorf("app: module release failed: %s", esp_err_to_name(release_err));
            } else {
                esp_err_t err = voice_net_start_provisioning_with_notice(
                    s_snap.wifi_connect_failed);
                if (err != ESP_OK) {
                    ESP_LOGE(TAG, "retry provisioning failed: %s", esp_err_to_name(err));
                    post_errorf("app: retry provisioning failed: %s", esp_err_to_name(err));
                }
            }
        }
    }

    if (actions & VOICE_ACTION_SET_VOLUME) {
        if (s_audio_ready) {
            voice_audio_set_volume(s_snap.volume);
        }
        ESP_LOGI(TAG, "volume %u", (unsigned)s_snap.volume);
    }

    if ((actions & VOICE_ACTION_UPDATE_UI) && !skip_ui_update) {
        refresh_ui();
    }
}

static void dispatch_state_event(const voice_state_event_t *sev)
{
    voice_state_t prev = s_state;
    uint32_t actions = 0;

    voice_state_handle(&s_state, sev, &s_snap, &actions);

    if (s_snap.state != prev) {
        ESP_LOGI(TAG, "state %s -> %s", state_name(prev), state_name(s_snap.state));
        if (s_snap.state == VOICE_STATE_ERROR) {
            ESP_LOGE(TAG, "state error: %s",
                     s_snap.error[0] != '\0' ? s_snap.error : "unknown");
        }
        if (s_snap.state == VOICE_STATE_ACTIVATING) {
            s_tick_anchor_ms = now_ms();
        } else {
            s_tick_anchor_ms = 0;
        }
        if (s_snap.state == VOICE_STATE_THINKING) {
            s_thinking_anchor_ms = now_ms();
        } else {
            s_thinking_anchor_ms = 0;
        }
        voice_message_set_idle(s_snap.state == VOICE_STATE_IDLE);
    }

    execute_actions(actions);
}

static void handle_boot_done(const app_event_t *ev)
{
    if (s_snap.state != VOICE_STATE_BOOT) {
        return;
    }
    voice_state_event_t sev = {0};
    sev.type = VOICE_EVENT_BOOT_DONE;
    sev.data.boot_done.has_wifi_credentials = ev->data.boot_done.has_wifi_credentials;
    sev.data.boot_done.wifi_connected = ev->data.boot_done.wifi_connected;
    log_stage_heap("boot");
    dispatch_state_event(&sev);
}

static void handle_button(const app_event_t *ev)
{
    voice_state_event_t sev = {0};
    voice_message_status_t msg = {0};
    (void)voice_message_get_status(&msg);

    if (ev->data.button == APP_BUTTON_OK_RELEASE) {
        ESP_LOGI(TAG, "button OK release: %s", msg.recording ? "stop recording" : "cancel pending start");
        voice_message_stop_recording();
        return;
    }

    switch (ev->data.button) {
    case APP_BUTTON_OK_CLICK:
        if (s_snap.state == VOICE_STATE_IDLE) {
            if (msg.recording || msg.uploading || msg.playing) {
                return;
            }
            if (msg.upload_failed) {
                ESP_LOGI(TAG, "button OK: retry upload");
                voice_message_retry_upload();
                return;
            }
            sev.has_unread = voice_message_has_unread();
        }
        sev.type = VOICE_EVENT_OK_CLICK;
        ESP_LOGI(TAG, "button OK");
        break;
    case APP_BUTTON_OK_LONG:
        if (s_snap.state == VOICE_STATE_IDLE &&
            (msg.recording || msg.uploading || msg.playing)) {
            return;
        }
        sev.type = VOICE_EVENT_LONG_OK;
        ESP_LOGI(TAG, "button OK long");
        break;
    case APP_BUTTON_UP_CLICK:
        sev.type = VOICE_EVENT_UP_CLICK;
        break;
    case APP_BUTTON_DOWN_CLICK:
        sev.type = VOICE_EVENT_DOWN_CLICK;
        break;
    default:
        return;
    }
    dispatch_state_event(&sev);
}

static void handle_wifi_state(const app_event_t *ev)
{
    voice_state_event_t sev = {0};
    sev.type = VOICE_EVENT_WIFI_STATE;

    switch (ev->data.wifi_state) {
    case APP_WIFI_CONNECTING:
        sev.data.wifi_state = VOICE_WIFI_CONNECTING;
        voice_message_set_wifi_connected(false);
        break;
    case APP_WIFI_CONNECTED: {
        sev.data.wifi_state = VOICE_WIFI_CONNECTED;
        voice_message_set_wifi_connected(true);
        char ip[32] = {0};
        if (voice_net_get_ip(ip, sizeof(ip)) == ESP_OK) {
            ESP_LOGI(TAG, "wifi connected ip=%s", ip);
        } else {
            ESP_LOGI(TAG, "wifi connected");
        }
        log_stage_heap("wifi connected");
        break;
    }
    case APP_WIFI_PROVISIONING:
        sev.data.wifi_state = VOICE_WIFI_PROVISIONING;
        ESP_LOGI(TAG, "provisioning AP ready SSID=%s", s_ap_ssid);
        log_stage_heap("provisioning AP");
        break;
    case APP_WIFI_PROVISIONING_SAVED:
        sev.data.wifi_state = VOICE_WIFI_PROVISIONING_SAVED;
        ESP_LOGI(TAG, "provisioning credentials saved");
        log_stage_heap("provisioning saved");
        break;
    case APP_WIFI_ERROR:
        sev.data.wifi_state = VOICE_WIFI_ERROR;
        voice_message_set_wifi_connected(false);
        s_accept_downlink = false;
        s_listen_pending = false;
        s_tts_stop_pending = false;
        ESP_LOGW(TAG, "wifi connection lost; keeping credentials and retrying");
        log_stage_heap("wifi error");
        break;
    default:
        return;
    }

    dispatch_state_event(&sev);
}

static void handle_xiaozhi_info(const app_event_t *ev)
{
    if (s_snap.state != VOICE_STATE_CONNECTING) {
        return;
    }

    voice_state_event_t sev = {0};
    sev.type = VOICE_EVENT_XIAOZHI_INFO;
    sev.data.xiaozhi_info.ok = ev->data.xiaozhi_info.ok;
    sev.data.xiaozhi_info.has_activation_code = ev->data.xiaozhi_info.has_activation_code;
    sev.data.xiaozhi_info.activation_challenge_required =
        ev->data.xiaozhi_info.activation_challenge_required;
    copy_text(sev.data.xiaozhi_info.activation_code,
              sizeof(sev.data.xiaozhi_info.activation_code),
              ev->data.xiaozhi_info.activation_code);
    copy_text(sev.data.xiaozhi_info.activation_hint,
              sizeof(sev.data.xiaozhi_info.activation_hint),
              ev->data.xiaozhi_info.activation_message);
    sev.data.xiaozhi_info.activation_timeout_ms =
        ev->data.xiaozhi_info.activation_timeout_ms;
    copy_text(sev.data.xiaozhi_info.error,
              sizeof(sev.data.xiaozhi_info.error),
              ev->data.xiaozhi_info.error);

    log_stage_heap("xiaozhi info");
    dispatch_state_event(&sev);

    if (s_snap.state == VOICE_STATE_ACTIVATING) {
        if (s_snap.activation_challenge_required) {
            ESP_LOGI(TAG, "activation required (v1 request; challenge field present)");
        } else {
            ESP_LOGI(TAG, "activation required");
        }
        esp_err_t err = voice_xiaozhi_start_activation_poll();
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "activation poll start failed: %s", esp_err_to_name(err));
            post_errorf("app: activation poll start failed: %s", esp_err_to_name(err));
        }
    } else if (s_snap.state == VOICE_STATE_ERROR) {
        s_accept_downlink = false;
    }
}

static void handle_activation_result(const app_event_t *ev)
{
    if (s_snap.state != VOICE_STATE_ACTIVATING) {
        return;
    }

    voice_state_event_t sev = {0};
    sev.type = VOICE_EVENT_ACTIVATION_RESULT;
    sev.data.activation_result.ok = ev->data.activation_result.ok;
    sev.data.activation_result.pending = ev->data.activation_result.pending;
    copy_text(sev.data.activation_result.error,
              sizeof(sev.data.activation_result.error),
              ev->data.activation_result.error);

    if (sev.data.activation_result.ok) {
        ESP_LOGI(TAG, "activation complete; refreshing device info before chat");
    } else {
        ESP_LOGE(TAG, "activation failed: %s",
                 sev.data.activation_result.error[0] != '\0'
                     ? sev.data.activation_result.error
                     : "unknown");
    }
    dispatch_state_event(&sev);
}

static void handle_session(const app_event_t *ev)
{
    if (ev->data.session_connected) {
        if (s_snap.state == VOICE_STATE_CONNECTING) {
            ESP_LOGI(TAG, "session connected");
            log_stage_heap("session");
            dispatch_session(VOICE_SESSION_CONNECTED);
        } else {
            ESP_LOGI(TAG, "session connected event ignored in state %s",
                     state_name(s_snap.state));
        }
        return;
    }

    if (s_snap.state == VOICE_STATE_BOOT || s_snap.state == VOICE_STATE_PROVISIONING ||
        s_snap.state == VOICE_STATE_ERROR) {
        return;
    }
    if (s_snap.state == VOICE_STATE_ACTIVATING) {
        dispatch_session(VOICE_SESSION_DISCONNECTED);
        return;
    }
    if (s_snap.state == VOICE_STATE_CONNECTING || s_snap.state == VOICE_STATE_IDLE ||
        s_snap.state == VOICE_STATE_LISTENING || s_snap.state == VOICE_STATE_THINKING ||
        s_snap.state == VOICE_STATE_SPEAKING) {
        ESP_LOGW(TAG, "session disconnected in state %s", state_name(s_snap.state));
        stop_session_for_reconnect();
        dispatch_session(VOICE_SESSION_DISCONNECTED);
    }
}

static void handle_audio_channel(const app_event_t *ev)
{
    if (ev->data.audio_channel_open) {
        ESP_LOGI(TAG, "audio channel opened");
        if (s_snap.state == VOICE_STATE_LISTENING && s_listen_pending) {
            (void)start_listening_now();
        }
        return;
    }

    ESP_LOGI(TAG, "audio channel closed (state %s)", state_name(s_snap.state));
    s_listen_pending = false;
    if (s_audio_ready && voice_audio_is_listening()) {
        (void)voice_audio_stop_listen();
    }
    if (s_snap.state == VOICE_STATE_IDLE || s_snap.state == VOICE_STATE_LISTENING ||
        s_snap.state == VOICE_STATE_THINKING || s_snap.state == VOICE_STATE_SPEAKING) {
        stop_session_for_reconnect();
        dispatch_session(VOICE_SESSION_DISCONNECTED);
    }
}

static void handle_tts_state(const app_event_t *ev)
{
    switch (ev->data.tts_state) {
    case APP_TTS_SPEECH_STARTED:
        if (s_snap.state != VOICE_STATE_LISTENING &&
            s_snap.state != VOICE_STATE_THINKING &&
            s_snap.state != VOICE_STATE_SPEAKING) {
            s_accept_downlink = false;
            return;
        }
        s_tts_stop_pending = false;
        s_listen_pending = false;
        if (s_audio_ready && voice_audio_is_listening()) {
            esp_err_t err = voice_audio_stop_listen();
            if (err != ESP_OK) {
                ESP_LOGE(TAG, "tts start: stop listen failed: %s", esp_err_to_name(err));
                post_errorf("audio: stop listen failed: %s", esp_err_to_name(err));
                return;
            }
        }
        s_accept_downlink = true;
        ESP_LOGI(TAG, "tts start");
        log_stage_heap("tts start");
        dispatch_tts(VOICE_TTS_SPEECH_STARTED);
        break;

    case APP_TTS_SPEECH_STOPPED:
        if (s_snap.state != VOICE_STATE_SPEAKING) {
            return;
        }
        s_accept_downlink = false;
        if (s_audio_ready && voice_audio_is_playing()) {
            s_tts_stop_pending = true;
            ESP_LOGI(TAG, "tts stop (waiting playback)");
            log_stage_heap("tts stop pending");
            return;
        }
        ESP_LOGI(TAG, "tts stop");
        log_stage_heap("tts stop");
        dispatch_tts(VOICE_TTS_SPEECH_STOPPED);
        break;

    case APP_TTS_SENTENCE_START:
        ESP_LOGI(TAG, "tts sentence");
        break;

    default:
        break;
    }
}

static void handle_playback_done(void)
{
    if (s_snap.state != VOICE_STATE_SPEAKING) {
        return;
    }
    if (s_tts_stop_pending) {
        s_tts_stop_pending = false;
        ESP_LOGI(TAG, "tts stop");
        log_stage_heap("tts stop deferred");
    }
    log_stage_heap("playback done");
    voice_state_event_t sev = {0};
    sev.type = VOICE_EVENT_AUDIO_PLAYBACK_DONE;
    dispatch_state_event(&sev);
}

static void handle_battery(const app_event_t *ev)
{
    int soc = ev->data.battery.soc;
    int mv = ev->data.battery.mv;

    if (soc != s_last_battery_soc || mv != s_last_battery_mv) {
        s_last_battery_soc = soc;
        s_last_battery_mv = mv;
        ESP_LOGI(TAG, "battery soc=%d mv=%d", soc, mv);
    }

    voice_state_event_t sev = {0};
    sev.type = VOICE_EVENT_BATTERY;
    sev.data.battery.soc = soc;
    sev.data.battery.mv = mv;
    dispatch_state_event(&sev);
}

static void handle_app_error(const app_event_t *ev)
{
    const char *text = ev->data.error;
    if (text[0] == '\0') {
        text = "app: unknown error";
    }

    ESP_LOGE(TAG, "error: %s", text);

    bool wifi_lost = strncmp(text, "wifi:", 5) == 0;
    if (wifi_lost) {
        if (s_snap.state == VOICE_STATE_PROVISIONING) {
            return;
        }
        s_accept_downlink = false;
        s_listen_pending = false;
        s_tts_stop_pending = false;
        voice_state_event_t wifi = {0};
        wifi.type = VOICE_EVENT_WIFI_STATE;
        wifi.data.wifi_state = VOICE_WIFI_ERROR;
        dispatch_state_event(&wifi);
        return;
    }

    if (s_snap.state == VOICE_STATE_ERROR) {
        return;
    }

    if ((s_snap.state == VOICE_STATE_PROVISIONING || s_snap.state == VOICE_STATE_BOOT) &&
        (strncmp(text, "xiaozhi:", 8) == 0 || strncmp(text, "audio:", 6) == 0)) {
        return;
    }
    if (s_snap.state != VOICE_STATE_ACTIVATING) {
        stop_session_for_reconnect();
    }
    s_accept_downlink = false;

    voice_state_event_t sev = {0};
    sev.type = VOICE_EVENT_ERROR;
    copy_text(sev.data.error, sizeof(sev.data.error), text);
    dispatch_state_event(&sev);
}

static void handle_app_event(const app_event_t *ev)
{
    switch (ev->type) {
    case APP_EVENT_BOOT_DONE:
        handle_boot_done(ev);
        break;
    case APP_EVENT_BUTTON:
        handle_button(ev);
        break;
    case APP_EVENT_WIFI_STATE:
        handle_wifi_state(ev);
        break;
    case APP_EVENT_XIAOZHI_INFO:
        handle_xiaozhi_info(ev);
        break;
    case APP_EVENT_ACTIVATION_RESULT:
        handle_activation_result(ev);
        break;
    case APP_EVENT_ACTIVATION_TICK: {
        voice_state_event_t sev = {0};
        sev.type = VOICE_EVENT_ACTIVATION_TICK;
        sev.data.activation_tick_seconds = ev->data.activation_tick_seconds;
        dispatch_state_event(&sev);
        break;
    }
    case APP_EVENT_SESSION:
        handle_session(ev);
        break;
    case APP_EVENT_AUDIO_CHANNEL:
        handle_audio_channel(ev);
        break;
    case APP_EVENT_TTS_STATE:
        handle_tts_state(ev);
        break;
    case APP_EVENT_AUDIO_PLAYBACK_DONE:
        handle_playback_done();
        break;
    case APP_EVENT_BATTERY:
        handle_battery(ev);
        break;
    case APP_EVENT_ERROR:
        handle_app_error(ev);
        break;
    case APP_EVENT_MSG_UPDATE: {
        voice_message_status_t msg = {0};
        if (voice_message_get_status(&msg) && s_snap.state == VOICE_STATE_IDLE &&
            msg.unread_count > 0 && !msg.playing && !msg.uploading &&
            !msg.recording && !msg.upload_failed) {
            (void)ensure_audio_ready();
        }
        refresh_ui();
        break;
    }
    case APP_EVENT_MSG_PLAY_DONE:
        refresh_ui();
        break;
    case APP_EVENT_MSG_UPLOAD_DONE:
        if (ev->data.msg_upload.ok) {
            ESP_LOGI(TAG, "message upload ok");
        } else {
            ESP_LOGW(TAG, "message upload failed: %s",
                     ev->data.msg_upload.error[0] != '\0' ? ev->data.msg_upload.error : "unknown");
        }
        refresh_ui();
        break;
    default:
        break;
    }
}

static void app_task(void *arg)
{
    (void)arg;
    app_event_t ev;
    int64_t last_stats_ms = now_ms();

    log_diagnostics();

    for (;;) {
        if (xQueueReceive(s_queue, &ev, pdMS_TO_TICKS(VOICE_APP_RECEIVE_TIMEOUT_MS)) == pdTRUE) {
            handle_app_event(&ev);
        }
        if (s_audio_ready) {
            voice_audio_reap_playback();
        }

        int64_t now = now_ms();
        if (s_snap.state == VOICE_STATE_ACTIVATING) {
            if (s_tick_anchor_ms == 0) {
                s_tick_anchor_ms = now;
            }
            int64_t elapsed = now - s_tick_anchor_ms;
            if (elapsed >= 1000) {
                uint32_t step = (uint32_t)(elapsed / 1000);
                s_tick_anchor_ms += (int64_t)step * 1000;
                voice_state_event_t sev = {0};
                sev.type = VOICE_EVENT_ACTIVATION_TICK;
                sev.data.activation_tick_seconds = step;
                dispatch_state_event(&sev);
            }
        } else {
            s_tick_anchor_ms = 0;
        }

        if (s_snap.state == VOICE_STATE_THINKING) {
            if (s_thinking_anchor_ms == 0) {
                s_thinking_anchor_ms = now;
            }
            if (now - s_thinking_anchor_ms >= (int64_t)VOICE_APP_THINKING_TIMEOUT_MS) {
                s_thinking_anchor_ms = now;
                ESP_LOGW(TAG, "thinking timeout after %u ms",
                         (unsigned)VOICE_APP_THINKING_TIMEOUT_MS);
                post_errorf("thinking timeout");
            }
        } else {
            s_thinking_anchor_ms = 0;
        }

        if (now - last_stats_ms >= VOICE_APP_STATS_PERIOD_MS) {
            last_stats_ms = now;
            log_diagnostics();
        }
    }
}

static esp_err_t init_nvs(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_LOGW(TAG, "nvs init: %s, erasing", esp_err_to_name(err));
        err = nvs_flash_erase();
        if (err == ESP_OK) {
            err = nvs_flash_init();
        }
    }
    return err;
}

static esp_err_t init_ap_config(void)
{
    uint8_t mac[6] = {0};
    esp_err_t err = esp_read_mac(mac, ESP_MAC_WIFI_STA);
    if (err != ESP_OK) {
        return err;
    }
    (void)snprintf(s_ap_ssid, sizeof(s_ap_ssid), "AIPassport-%02X%02X", mac[4], mac[5]);
    copy_text(s_ap_password, sizeof(s_ap_password), VOICE_AP_PASSWORD);
    copy_text(s_ap_url, sizeof(s_ap_url), VOICE_AP_URL);
    return ESP_OK;
}

esp_err_t voice_app_start(void)
{
    if (s_started) {
        return ESP_ERR_INVALID_STATE;
    }
    s_started = true;

    ESP_LOGI(TAG, "voice robot start");
    esp_reset_reason_t reset_reason = esp_reset_reason();
    ESP_LOGI(TAG, "reset reason=%s (%d)",
             reset_reason_name(reset_reason), (int)reset_reason);

    s_queue = xQueueCreate(VOICE_APP_QUEUE_DEPTH, sizeof(app_event_t));
    if (s_queue == NULL) {
        s_started = false;
        ESP_LOGE(TAG, "event queue allocation failed");
        return ESP_ERR_NO_MEM;
    }
    log_stage_heap("queue");

    voice_state_init(&s_state, &s_snap);
    s_snap.volume = VOICE_APP_INITIAL_VOLUME;
    s_audio_ready = false;
    s_xiaozhi_ready = false;

    esp_err_t err = init_ap_config();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "MAC read failed: %s", esp_err_to_name(err));
        return err;
    }

    err = init_nvs();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "nvs init failed: %s", esp_err_to_name(err));
        return err;
    }
    ESP_LOGI(TAG, "nvs ready");
    log_stage_heap("nvs");

    err = bsp_display_init();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "display init failed: %s", esp_err_to_name(err));
        return err;
    }
    if (bsp_lvgl_init() == NULL) {
        ESP_LOGE(TAG, "lvgl init failed");
        return ESP_FAIL;
    }
    bsp_display_backlight(100);
    ESP_LOGI(TAG, "display ready");
    log_stage_heap("display");

    err = voice_ui_init();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "ui init failed: %s", esp_err_to_name(err));
        return err;
    }
    ESP_LOGI(TAG, "ui ready");
    log_stage_heap("ui");

    {
        voice_net_config_t cfg = {0};
        cfg.on_event = net_cb;
        cfg.ctx = NULL;
        copy_text(cfg.ap_ssid, sizeof(cfg.ap_ssid), s_ap_ssid);
        copy_text(cfg.ap_password, sizeof(cfg.ap_password), s_ap_password);
        copy_text(cfg.ap_url, sizeof(cfg.ap_url), s_ap_url);
        err = voice_net_init(&cfg);
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "net init failed: %s", esp_err_to_name(err));
        return err;
    }
    ESP_LOGI(TAG, "net ready");
    log_stage_heap("net");

    {
        voice_message_config_t mcfg = {0};
        mcfg.on_event = msg_cb;
        mcfg.ctx = NULL;
        err = voice_message_init(&mcfg);
    }
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "message init failed: %s", esp_err_to_name(err));
    } else {
        ESP_LOGI(TAG, "message ready");
    }
    log_stage_heap("message");

    err = voice_input_init(input_cb, NULL);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "input init failed: %s", esp_err_to_name(err));
        return err;
    }
    ESP_LOGI(TAG, "input ready");
    log_stage_heap("input");

    err = voice_battery_init(battery_cb, NULL);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "battery init failed: %s", esp_err_to_name(err));
    } else {
        ESP_LOGI(TAG, "battery ready");
    }
    log_stage_heap("battery");

    {
        app_event_t boot = {0};
        boot.type = APP_EVENT_BOOT_DONE;
        boot.data.boot_done.has_wifi_credentials = voice_net_has_credentials();
        boot.data.boot_done.wifi_connected = voice_net_is_connected();
        (void)post_event(&boot);
    }

    if (xTaskCreate(app_task, "voice_app", VOICE_APP_TASK_STACK, NULL,
                    VOICE_APP_TASK_PRIORITY, &s_app_task) != pdPASS) {
        ESP_LOGE(TAG, "app task creation failed");
        return ESP_ERR_NO_MEM;
    }
    ESP_LOGI(TAG, "app task started");
    log_stage_heap("app task");
    return ESP_OK;
}
