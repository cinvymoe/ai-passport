#include "voice_xiaozhi.h"

#include <stdlib.h>
#include <string.h>

#include "esp_event.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "esp_xiaozhi_chat.h"
#include "esp_xiaozhi_info.h"
#include "esp_xiaozhi_protocol.h"

static const char *TAG = "voice_xiaozhi";

#define VOICE_XIAOZHI_CMD_QUEUE_DEPTH 16u
#define VOICE_XIAOZHI_INIT_TIMEOUT_MS 5000
#define VOICE_XIAOZHI_DEINIT_TIMEOUT_MS 20000
/*
 * Queue slots reserved for lifecycle commands.  Downlink audio may keep at
 * most four packets pending in the 16-entry queue; each packet is copied into
 * a heap event message, so a deeper audio backlog can consume tens of KB.
 */
#define VOICE_XIAOZHI_UPLINK_QUEUE_RESERVE 4u
#define VOICE_XIAOZHI_DOWNLINK_QUEUE_RESERVE 12u
#define VOICE_XIAOZHI_DOWNLINK_MIN_FREE_HEAP 16384u
#define VOICE_XIAOZHI_DOWNLINK_MIN_LARGEST_BLOCK 12288u
#define VOICE_XIAOZHI_UPLINK_MIN_FREE_HEAP 4096u

/* Manual stop matches OK_CLICK -> LISTENING -> OK_CLICK -> THINKING. */
#ifndef VOICE_XIAOZHI_LISTENING_MODE
#define VOICE_XIAOZHI_LISTENING_MODE ESP_XIAOZHI_CHAT_LISTENING_MODE_MANUAL
#endif

typedef enum {
    VOICE_XIAOZHI_CMD_INIT = 0,
    VOICE_XIAOZHI_CMD_DEINIT,
    VOICE_XIAOZHI_CMD_REQUEST_INFO,
    VOICE_XIAOZHI_CMD_START_ACTIVATION_POLL,
    VOICE_XIAOZHI_CMD_START_CHAT,
    VOICE_XIAOZHI_CMD_STOP_CHAT,
    VOICE_XIAOZHI_CMD_OPEN_AUDIO_CHANNEL,
    VOICE_XIAOZHI_CMD_CLOSE_AUDIO_CHANNEL,
    VOICE_XIAOZHI_CMD_START_LISTENING,
    VOICE_XIAOZHI_CMD_STOP_LISTENING,
    VOICE_XIAOZHI_CMD_ABORT_SPEAKING,
    VOICE_XIAOZHI_CMD_SEND_OPUS,
    VOICE_XIAOZHI_CMD_EVENT,
} voice_xiaozhi_cmd_t;

typedef struct {
    voice_xiaozhi_cmd_t cmd;
    bool has_event;
    uint32_t generation;
    TaskHandle_t notify_task;
} voice_xiaozhi_msg_t;

typedef struct {
    voice_xiaozhi_msg_t base;
    voice_xiaozhi_event_t event;
    void *payload;
    size_t payload_len;
} voice_xiaozhi_event_msg_t;

typedef struct {
    voice_xiaozhi_msg_t base;
    void *payload;
    size_t payload_len;
    uint32_t timestamp_ms;
} voice_xiaozhi_opus_msg_t;

static voice_xiaozhi_event_cb_t s_on_event;
static void *s_event_ctx;

static QueueHandle_t s_cmd_queue;
static SemaphoreHandle_t s_init_sem;
static TaskHandle_t s_task;
static volatile bool s_task_running;
static portMUX_TYPE s_api_mux = portMUX_INITIALIZER_UNLOCKED;
static volatile bool s_api_closing;
static uint32_t s_api_users;

static volatile bool s_audio_channel_open;
static volatile uint32_t s_session_generation;
static volatile bool s_transport_connected;
static volatile bool s_disconnect_emitted;
static volatile bool s_turn_downlink_allowed;
static volatile bool s_turn_tts_started;
static int64_t s_last_downlink_drop_log_ms;
static bool s_chat_initialized;
static bool s_chat_started;
static esp_xiaozhi_chat_handle_t s_chat_hd;
static esp_event_handler_instance_t s_event_instance;
static bool s_event_registered;
static esp_err_t s_init_result;
static esp_err_t s_deinit_result;
static void voice_xiaozhi_reap_resources(void);
static bool api_queue_acquire(void);
static void api_queue_release(void);

static esp_xiaozhi_chat_info_t s_info;
static bool s_info_valid;
static bool s_activation_poll_active;
static int64_t s_activation_deadline_ms;
static int64_t s_next_poll_ms;
static uint32_t s_activation_timeout_ms;

static int64_t now_ms(void)
{
    return esp_timer_get_time() / 1000;
}

static void copy_string(char *dst, size_t dst_size, const char *src)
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

static uint32_t clamp_activation_timeout_ms(int timeout_ms)
{
    if (timeout_ms <= 0) {
        return VOICE_XIAOZHI_ACTIVATION_TIMEOUT_MAX_MS;
    }
    if ((uint32_t)timeout_ms > VOICE_XIAOZHI_ACTIVATION_TIMEOUT_MAX_MS) {
        return VOICE_XIAOZHI_ACTIVATION_TIMEOUT_MAX_MS;
    }
    return (uint32_t)timeout_ms;
}

static uint32_t session_generation_current(void)
{
    return __atomic_load_n(&s_session_generation, __ATOMIC_RELAXED);
}

static uint32_t session_generation_next(void)
{
    return __atomic_add_fetch(&s_session_generation, 1u, __ATOMIC_RELAXED);
}

static bool is_session_lifecycle_event(voice_xiaozhi_event_type_t type)
{
    return type == VOICE_XIAOZHI_EVENT_CONNECTED ||
           type == VOICE_XIAOZHI_EVENT_DISCONNECTED ||
           type == VOICE_XIAOZHI_EVENT_AUDIO_CHANNEL_OPENED ||
           type == VOICE_XIAOZHI_EVENT_AUDIO_CHANNEL_CLOSED;
}

static bool turn_downlink_allowed_get(void)
{
    return __atomic_load_n(&s_turn_downlink_allowed, __ATOMIC_ACQUIRE);
}

static void turn_downlink_allowed_set(bool allowed)
{
    if (!allowed) {
        __atomic_store_n(&s_turn_tts_started, false, __ATOMIC_RELEASE);
    }
    __atomic_store_n(&s_turn_downlink_allowed, allowed, __ATOMIC_RELEASE);
}

static bool turn_tts_started_get(void)
{
    return __atomic_load_n(&s_turn_tts_started, __ATOMIC_ACQUIRE);
}

static void turn_tts_started_set(bool started)
{
    __atomic_store_n(&s_turn_tts_started, started, __ATOMIC_RELEASE);
}

static bool is_turn_blocked_event(const voice_xiaozhi_event_t *event)
{
    if (event == NULL) {
        return false;
    }
    switch (event->type) {
    case VOICE_XIAOZHI_EVENT_AUDIO_OPUS:
    case VOICE_XIAOZHI_EVENT_SPEECH_STARTED:
        return true;
    case VOICE_XIAOZHI_EVENT_TTS_STATE:
        return event->tts_state != VOICE_XIAOZHI_TTS_STOP;
    case VOICE_XIAOZHI_EVENT_TEXT:
        return event->text_role == VOICE_XIAOZHI_TEXT_ASSISTANT;
    default:
        return false;
    }
}

static bool is_tts_stop_event(const voice_xiaozhi_event_t *event)
{
    return event != NULL && event->type == VOICE_XIAOZHI_EVENT_TTS_STATE &&
           event->tts_state == VOICE_XIAOZHI_TTS_STOP;
}

static void log_downlink_drop(size_t payload_len)
{
    int64_t now = now_ms();
    if (now - s_last_downlink_drop_log_ms < 1000) {
        return;
    }
    s_last_downlink_drop_log_ms = now;
    ESP_LOGW(TAG,
             "drop downlink opus len=%u: free=%lu min=%lu largest=%lu",
             (unsigned)payload_len,
             (unsigned long)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
             (unsigned long)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
             (unsigned long)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
}

static bool downlink_queue_can_accept(size_t payload_len)
{
    if (!api_queue_acquire()) {
        return false;
    }
    QueueHandle_t queue = s_cmd_queue;
    UBaseType_t spaces = queue != NULL ? uxQueueSpacesAvailable(queue) : 0u;
    api_queue_release();
    if (spaces < VOICE_XIAOZHI_DOWNLINK_QUEUE_RESERVE) {
        return false;
    }
    if (heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) <
        VOICE_XIAOZHI_DOWNLINK_MIN_FREE_HEAP) {
        return false;
    }
    size_t need_largest = sizeof(voice_xiaozhi_event_msg_t) + payload_len + 256u;
    if (need_largest < VOICE_XIAOZHI_DOWNLINK_MIN_LARGEST_BLOCK) {
        need_largest = VOICE_XIAOZHI_DOWNLINK_MIN_LARGEST_BLOCK;
    }
    return heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) >= need_largest;
}

static bool uplink_queue_can_accept(void)
{
    if (!api_queue_acquire()) {
        return false;
    }
    QueueHandle_t queue = s_cmd_queue;
    UBaseType_t spaces = queue != NULL ? uxQueueSpacesAvailable(queue) : 0u;
    api_queue_release();
    if (spaces < VOICE_XIAOZHI_UPLINK_QUEUE_RESERVE) {
        return false;
    }
    return heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) >=
           VOICE_XIAOZHI_UPLINK_MIN_FREE_HEAP;
}

static void free_msg(voice_xiaozhi_msg_t *msg)
{
    if (msg == NULL) {
        return;
    }
    if (msg->cmd == VOICE_XIAOZHI_CMD_EVENT) {
        voice_xiaozhi_event_msg_t *event_msg = (voice_xiaozhi_event_msg_t *)msg;
        free(event_msg->payload);
        free(event_msg);
    } else if (msg->cmd == VOICE_XIAOZHI_CMD_SEND_OPUS) {
        voice_xiaozhi_opus_msg_t *opus_msg = (voice_xiaozhi_opus_msg_t *)msg;
        free(opus_msg->payload);
        free(opus_msg);
    } else {
        free(msg);
    }
}

static void clear_info(void)
{
    if (s_info_valid) {
        (void)esp_xiaozhi_chat_free_info(&s_info);
        s_info_valid = false;
    }
    memset(&s_info, 0, sizeof(s_info));
}

static void emit_event(voice_xiaozhi_event_t *event)
{
    if (s_on_event == NULL || event == NULL) {
        return;
    }
    if (event->type == VOICE_XIAOZHI_EVENT_ERROR) {
        if (event->source[0] == '\0') {
            copy_string(event->source, sizeof(event->source), "xiaozhi");
        }
        if (event->error[0] == '\0') {
            const char *name = (event->error_code != ESP_OK) ? esp_err_to_name(event->error_code) : "unknown";
            copy_string(event->error, sizeof(event->error), name != NULL ? name : "unknown");
        }
    }
    s_on_event(event, s_event_ctx);
}

static void emit_error_event(esp_err_t code, const char *source, const char *text)
{
    voice_xiaozhi_event_t event;
    memset(&event, 0, sizeof(event));
    event.type = VOICE_XIAOZHI_EVENT_ERROR;
    event.ok = false;
    event.error_code = code;
    copy_string(event.source, sizeof(event.source), source != NULL ? source : "voice_xiaozhi");
    if (text != NULL) {
        copy_string(event.error, sizeof(event.error), text);
    } else if (code != ESP_OK) {
        copy_string(event.error, sizeof(event.error), esp_err_to_name(code));
    } else {
        copy_string(event.error, sizeof(event.error), "error");
    }
    emit_event(&event);
}

static void emit_activation_done(bool ok, esp_err_t code, const char *text)
{
    voice_xiaozhi_event_t event;
    memset(&event, 0, sizeof(event));
    event.type = VOICE_XIAOZHI_EVENT_ACTIVATION_DONE;
    event.ok = ok;
    event.error_code = ok ? ESP_OK : code;
    if (!ok) {
        copy_string(event.source, sizeof(event.source), "activation");
        if (text != NULL) {
            copy_string(event.error, sizeof(event.error), text);
        } else if (code != ESP_OK) {
            copy_string(event.error, sizeof(event.error), esp_err_to_name(code));
        } else {
            copy_string(event.error, sizeof(event.error), "activation failed");
        }
    }
    emit_event(&event);
}

static bool api_queue_acquire(void)
{
    bool acquired = false;
    portENTER_CRITICAL(&s_api_mux);
    if (!s_api_closing && s_cmd_queue != NULL) {
        s_api_users++;
        acquired = true;
    }
    portEXIT_CRITICAL(&s_api_mux);
    return acquired;
}

static void api_queue_release(void)
{
    portENTER_CRITICAL(&s_api_mux);
    if (s_api_users > 0u) {
        s_api_users--;
    }
    portEXIT_CRITICAL(&s_api_mux);
}

static bool enqueue_event(const voice_xiaozhi_event_t *event, const uint8_t *audio, size_t audio_len)
{
    if (event == NULL) {
        return false;
    }
    voice_xiaozhi_event_msg_t *msg = calloc(1, sizeof(*msg));
    if (msg == NULL) {
        return false;
    }
    msg->base.cmd = VOICE_XIAOZHI_CMD_EVENT;
    msg->base.has_event = true;
    msg->base.generation = session_generation_current();
    msg->event = *event;
    msg->event.data = NULL;

    if (audio != NULL && audio_len > 0) {
        if (audio_len > VOICE_XIAOZHI_MAX_OPUS_PACKET) {
            free(msg);
            return false;
        }
        uint8_t *copy = malloc(audio_len);
        if (copy == NULL) {
            free(msg);
            return false;
        }
        memcpy(copy, audio, audio_len);
        msg->payload = copy;
        msg->payload_len = audio_len;
        msg->event.data = copy;
        msg->event.len = audio_len;
    }

    if (!api_queue_acquire()) {
        free(msg->payload);
        free(msg);
        return false;
    }
    QueueHandle_t queue = s_cmd_queue;
    voice_xiaozhi_msg_t *base = &msg->base;
    BaseType_t sent = xQueueSend(queue, &base, 0);
    api_queue_release();
    if (sent != pdTRUE) {
        free(msg->payload);
        free(msg);
        return false;
    }
    return true;
}

static void voice_xiaozhi_chat_event_cb(esp_xiaozhi_chat_event_t event, void *event_data, void *ctx)
{
    (void)ctx;
    voice_xiaozhi_event_t ev;
    memset(&ev, 0, sizeof(ev));

    switch (event) {
    case ESP_XIAOZHI_CHAT_EVENT_CHAT_ERROR:
        ev.type = VOICE_XIAOZHI_EVENT_ERROR;
        ev.ok = false;
        if (event_data != NULL) {
            const esp_xiaozhi_chat_error_info_t *err = (const esp_xiaozhi_chat_error_info_t *)event_data;
            ev.error_code = err->code;
            copy_string(ev.source, sizeof(ev.source), err->source != NULL ? err->source : "xiaozhi");
        } else {
            ev.error_code = ESP_FAIL;
            copy_string(ev.source, sizeof(ev.source), "xiaozhi");
        }
        break;
    case ESP_XIAOZHI_CHAT_EVENT_CHAT_TEXT: {
        if (event_data == NULL) {
            return;
        }
        const esp_xiaozhi_chat_text_data_t *text =
            (const esp_xiaozhi_chat_text_data_t *)event_data;
        const bool is_user = text->role == ESP_XIAOZHI_CHAT_TEXT_ROLE_USER;
        if (!is_user && !turn_downlink_allowed_get()) {
            return;
        }
        ev.type = VOICE_XIAOZHI_EVENT_TEXT;
        ev.text_role = is_user ? VOICE_XIAOZHI_TEXT_USER : VOICE_XIAOZHI_TEXT_ASSISTANT;
        copy_string(ev.text, sizeof(ev.text), text->text);
        if (is_user) {
            /*
             * Any user STT opens the reply path for this turn.  Do not gate on
             * a wake-word prefix: the persona is configured server-side.
             */
            turn_tts_started_set(false);
            turn_downlink_allowed_set(true);
            ESP_LOGI(TAG, "stt received len=%u", (unsigned)strlen(ev.text));
        }
        break;
    }
    case ESP_XIAOZHI_CHAT_EVENT_CHAT_TTS_STATE:
        if (event_data == NULL) {
            return;
        }
        {
            const esp_xiaozhi_chat_tts_state_t *tts =
                (const esp_xiaozhi_chat_tts_state_t *)event_data;
            if (tts->state == ESP_XIAOZHI_CHAT_TTS_STATE_STOP) {
                if (!turn_downlink_allowed_get() || !turn_tts_started_get()) {
                    return;
                }
                ev.type = VOICE_XIAOZHI_EVENT_TTS_STATE;
                ev.tts_state = VOICE_XIAOZHI_TTS_STOP;
                (void)enqueue_event(&ev, NULL, 0);
                return;
            }
            if (!turn_downlink_allowed_get()) {
                return;
            }
            if (tts->state == ESP_XIAOZHI_CHAT_TTS_STATE_SENTENCE_START) {
                ev.tts_state = VOICE_XIAOZHI_TTS_SENTENCE_START;
            } else if (tts->state == ESP_XIAOZHI_CHAT_TTS_STATE_START) {
                ev.tts_state = VOICE_XIAOZHI_TTS_START;
                turn_tts_started_set(true);
            } else {
                return;
            }
            if (tts->text != NULL) {
                copy_string(ev.text, sizeof(ev.text), tts->text);
            }
        }
        ev.type = VOICE_XIAOZHI_EVENT_TTS_STATE;
        break;
    case ESP_XIAOZHI_CHAT_EVENT_CHAT_SYSTEM_CMD:
        ev.type = VOICE_XIAOZHI_EVENT_SYSTEM_CMD;
        if (event_data != NULL) {
            copy_string(ev.text, sizeof(ev.text), (const char *)event_data);
        }
        break;
    case ESP_XIAOZHI_CHAT_EVENT_CHAT_SPEECH_STARTED:
    case ESP_XIAOZHI_CHAT_EVENT_CHAT_SPEECH_STOPPED:
    case ESP_XIAOZHI_CHAT_EVENT_CHAT_EMOJI:
    case ESP_XIAOZHI_CHAT_EVENT_CHAT_JSON:
    default:
        return;
    }

    (void)enqueue_event(&ev, NULL, 0);
}

static void voice_xiaozhi_packet_cb(const esp_xiaozhi_chat_audio_t *packet, void *ctx)
{
    (void)ctx;
    if (!turn_downlink_allowed_get()) {
        return;
    }
    if (packet == NULL || packet->payload == NULL || packet->payload_size == 0) {
        return;
    }
    if (!downlink_queue_can_accept(packet->payload_size)) {
        log_downlink_drop(packet->payload_size);
        return;
    }
    voice_xiaozhi_event_t ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = VOICE_XIAOZHI_EVENT_AUDIO_OPUS;
    ev.ok = true;
    ev.sample_rate = packet->sample_rate;
    ev.channels = packet->channels;
    ev.frame_duration_ms = packet->frame_duration;
    ev.timestamp_ms = packet->timestamp;
    (void)enqueue_event(&ev, packet->payload, packet->payload_size);
}

static void voice_xiaozhi_esp_event_handler(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    (void)base;
    (void)data;

    voice_xiaozhi_event_t ev;
    memset(&ev, 0, sizeof(ev));

    switch (id) {
    case ESP_XIAOZHI_CHAT_EVENT_CONNECTED:
        s_transport_connected = true;
        s_disconnect_emitted = false;
        turn_downlink_allowed_set(false);
        ESP_LOGI(TAG, "websocket connected");
        ev.type = VOICE_XIAOZHI_EVENT_CONNECTED;
        break;
    case ESP_XIAOZHI_CHAT_EVENT_DISCONNECTED:
        if (!s_transport_connected || s_disconnect_emitted) {
            return;
        }
        s_disconnect_emitted = true;
        s_transport_connected = false;
        turn_downlink_allowed_set(false);
        ESP_LOGW(TAG, "websocket disconnected");
        ev.type = VOICE_XIAOZHI_EVENT_DISCONNECTED;
        break;
    case ESP_XIAOZHI_CHAT_EVENT_AUDIO_CHANNEL_OPENED:
        ev.type = VOICE_XIAOZHI_EVENT_AUDIO_CHANNEL_OPENED;
        break;
    case ESP_XIAOZHI_CHAT_EVENT_AUDIO_CHANNEL_CLOSED:
        if (!s_transport_connected) {
            /* The transport-disconnect path already reports session loss. */
            return;
        }
        s_transport_connected = false;
        s_disconnect_emitted = true;
        turn_downlink_allowed_set(false);
        ev.type = VOICE_XIAOZHI_EVENT_AUDIO_CHANNEL_CLOSED;
        break;
    case ESP_XIAOZHI_CHAT_EVENT_SERVER_GOODBYE:
        /* The component also posts AUDIO_CHANNEL_CLOSED; avoid a duplicate. */
        return;
    case ESP_XIAOZHI_CHAT_EVENT_AUDIO_DATA_INCOMING:
    default:
        return;
    }

    (void)enqueue_event(&ev, NULL, 0);
}

static esp_err_t voice_xiaozhi_do_init(void)
{
    clear_info();
    (void)session_generation_next();
    s_transport_connected = false;
    s_disconnect_emitted = false;
    s_chat_started = false;
    s_audio_channel_open = false;
    s_activation_poll_active = false;
    turn_downlink_allowed_set(false);

    esp_xiaozhi_protocol_capabilities_t caps;
    memset(&caps, 0, sizeof(caps));
    caps.mcp = false;
    caps.mcp_20260728 = false;
    caps.udp_probe = false;
    caps.aec = false;
    caps.glyph_push = false;

    esp_err_t err = esp_xiaozhi_protocol_set_capabilities(&caps);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "set capabilities failed: %s", esp_err_to_name(err));
        return err;
    }

    esp_xiaozhi_chat_config_t config = ESP_XIAOZHI_CHAT_DEFAULT_CONFIG();
    config.audio_type = ESP_XIAOZHI_CHAT_AUDIO_TYPE_OPUS;
    config.audio_callback = NULL;
    config.audio_callback_ctx = NULL;
    config.event_callback = voice_xiaozhi_chat_event_cb;
    config.event_callback_ctx = NULL;
    config.packet_callback = voice_xiaozhi_packet_cb;
    config.packet_callback_ctx = NULL;
    config.mcp_engine = NULL;
    config.owns_mcp_engine = false;
    config.has_mqtt_config = false;
    config.has_websocket_config = true;

    s_chat_hd = 0;
    err = esp_xiaozhi_chat_init(&config, &s_chat_hd);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "chat init failed: %s", esp_err_to_name(err));
        s_chat_hd = 0;
        return err;
    }
    s_chat_initialized = true;

    err = esp_event_handler_instance_register(ESP_XIAOZHI_CHAT_EVENTS, ESP_EVENT_ANY_ID,
                                              voice_xiaozhi_esp_event_handler, NULL,
                                              &s_event_instance);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "event handler register failed: %s", esp_err_to_name(err));
        (void)esp_xiaozhi_chat_deinit(s_chat_hd);
        s_chat_hd = 0;
        s_chat_initialized = false;
        return err;
    }
    s_event_registered = true;
    ESP_LOGI(TAG, "initialized (WebSocket-only, Opus, capabilities minimal)");
    return ESP_OK;
}

static esp_err_t voice_xiaozhi_do_deinit(void)
{
    s_activation_poll_active = false;
    turn_downlink_allowed_set(false);
    (void)session_generation_next();
    s_transport_connected = false;
    s_disconnect_emitted = true;

    if (s_chat_initialized) {
        if (s_event_registered) {
            (void)esp_event_handler_instance_unregister(ESP_XIAOZHI_CHAT_EVENTS, ESP_EVENT_ANY_ID,
                                                        s_event_instance);
            s_event_registered = false;
            s_event_instance = NULL;
        }
        clear_info();

        esp_err_t err = ESP_FAIL;
        for (int attempt = 0; attempt < 3; attempt++) {
            err = esp_xiaozhi_chat_stop(s_chat_hd);
            if (err == ESP_OK) {
                break;
            }
            ESP_LOGW(TAG, "stop during deinit failed (attempt %d): %s", attempt + 1, esp_err_to_name(err));
            vTaskDelay(pdMS_TO_TICKS(100));
        }
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "deinit aborted: stop failed: %s", esp_err_to_name(err));
            return err;
        }
        err = esp_xiaozhi_chat_deinit(s_chat_hd);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "deinit failed: %s", esp_err_to_name(err));
            return err;
        }
        s_chat_initialized = false;
        s_chat_hd = 0;
    } else {
        clear_info();
    }
    s_chat_started = false;
    s_audio_channel_open = false;
    return ESP_OK;
}

static void voice_xiaozhi_handle_request_info(void)
{
    clear_info();

    voice_xiaozhi_event_t ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = VOICE_XIAOZHI_EVENT_INFO_DONE;

    if (!s_chat_initialized) {
        ev.ok = false;
        ev.error_code = ESP_ERR_INVALID_STATE;
        copy_string(ev.error, sizeof(ev.error), esp_err_to_name(ev.error_code));
        copy_string(ev.source, sizeof(ev.source), "get_info");
        emit_event(&ev);
        return;
    }

    esp_xiaozhi_chat_info_t info;
    memset(&info, 0, sizeof(info));
    esp_err_t err = esp_xiaozhi_chat_get_info(&info);
    if (err != ESP_OK) {
        (void)esp_xiaozhi_chat_free_info(&info);
        memset(&info, 0, sizeof(info));
        ev.ok = false;
        ev.error_code = err;
        copy_string(ev.error, sizeof(ev.error), esp_err_to_name(err));
        copy_string(ev.source, sizeof(ev.source), "get_info");
        emit_event(&ev);
        return;
    }

    ev.ok = true;
    ev.error_code = ESP_OK;
    bool needs_activation = info.has_activation_code || info.has_activation_challenge;
    ev.has_activation_code = info.has_activation_code;
    ev.activation_challenge_required = info.has_activation_challenge;
    ev.activation_timeout_ms = needs_activation ? clamp_activation_timeout_ms(info.activation_timeout_ms) : 0;
    copy_string(ev.activation_code, sizeof(ev.activation_code), info.activation_code);
    copy_string(ev.activation_message, sizeof(ev.activation_message), info.activation_message);

    if (needs_activation) {
        s_info = info;
        s_info_valid = true;
        memset(&info, 0, sizeof(info));
    } else {
        (void)esp_xiaozhi_chat_free_info(&info);
        memset(&info, 0, sizeof(info));
    }

    if (ev.has_activation_code) {
        ESP_LOGI(TAG, "activation required, code: %s", ev.activation_code);
    } else {
        ESP_LOGI(TAG, "device activated or already bound; info refreshed, websocket config stored");
    }
    emit_event(&ev);
}

static void voice_xiaozhi_handle_start_activation_poll(void)
{
    if (!s_chat_initialized) {
        emit_activation_done(false, ESP_ERR_INVALID_STATE, "chat not initialized");
        return;
    }
    if (s_activation_poll_active) {
        return;
    }
    if (!s_info_valid || !s_info.has_activation_code) {
        emit_activation_done(false, ESP_ERR_INVALID_STATE, "no activation code");
        return;
    }

    int64_t now = now_ms();
    s_activation_timeout_ms = clamp_activation_timeout_ms(s_info.activation_timeout_ms);
    s_activation_deadline_ms = now + (int64_t)s_activation_timeout_ms;
    s_next_poll_ms = now;
    s_activation_poll_active = true;
    ESP_LOGI(TAG, "activation polling started (v1, timeout %u ms, challenge present=%d)",
             (unsigned)s_activation_timeout_ms, s_info.has_activation_challenge ? 1 : 0);
}

static void voice_xiaozhi_activation_poll_step(void)
{
    if (!s_activation_poll_active) {
        return;
    }
    int64_t now = now_ms();
    if (now >= s_activation_deadline_ms) {
        s_activation_poll_active = false;
        clear_info();
        emit_activation_done(false, ESP_ERR_TIMEOUT, "activation timed out");
        return;
    }
    if (now < s_next_poll_ms) {
        return;
    }
    if (!s_chat_initialized || !s_info_valid) {
        s_activation_poll_active = false;
        clear_info();
        emit_activation_done(false, ESP_ERR_INVALID_STATE, "activation state lost");
        return;
    }

    /*
     * esp_xiaozhi 0.2.0's activation payload builder rejects info without a
     * challenge even for v1 POST {}. This firmware is fixed to v1 (no eFuse
     * serial/signing key), so synthesize an empty challenge on a shallow copy
     * and force the no-serial path: the component then sends
     * Activation-Version: 1, no Serial-Number, and POST body {}.
     */
    esp_xiaozhi_chat_info_t request_info = s_info;
    request_info.has_activation_challenge = true;
    request_info.activation_challenge = "";
    request_info.has_serial_number = false;
    request_info.serial_number = NULL;

    esp_err_t err = esp_xiaozhi_chat_activate(&request_info, NULL);
    if (err == ESP_OK) {
        s_activation_poll_active = false;
        clear_info();
        ESP_LOGI(TAG, "activation accepted by server (activated); refreshing device info");
        emit_activation_done(true, ESP_OK, NULL);
        return;
    }
    if (err == ESP_ERR_TIMEOUT) {
        s_next_poll_ms = now + (int64_t)VOICE_XIAOZHI_ACTIVATION_POLL_MS;
        return;
    }
    s_activation_poll_active = false;
    clear_info();
    emit_activation_done(false, err, esp_err_to_name(err));
}

static void voice_xiaozhi_handle_start_chat(void)
{
    if (!s_chat_initialized) {
        emit_error_event(ESP_ERR_INVALID_STATE, "start_chat", "chat not initialized");
        return;
    }
    if (s_chat_started) {
        return;
    }
    (void)session_generation_next();
    turn_downlink_allowed_set(false);
    s_audio_channel_open = false;
    s_transport_connected = false;
    s_disconnect_emitted = false;
    esp_err_t err = esp_xiaozhi_chat_start(s_chat_hd);
    if (err != ESP_OK) {
        emit_error_event(err, "start_chat", esp_err_to_name(err));
        return;
    }
    s_chat_started = true;
    ESP_LOGI(TAG, "chat start requested (session %lu)",
             (unsigned)session_generation_current());
}

static void voice_xiaozhi_handle_stop_chat(void)
{
    if (!s_chat_initialized) {
        emit_error_event(ESP_ERR_INVALID_STATE, "stop_chat", "chat not initialized");
        return;
    }
    s_activation_poll_active = false;
    turn_downlink_allowed_set(false);
    (void)session_generation_next();
    s_transport_connected = false;
    s_disconnect_emitted = true;
    esp_err_t err = esp_xiaozhi_chat_stop(s_chat_hd);
    if (err != ESP_OK) {
        /* Keep the handle so a later stop_chat() can retry. */
        emit_error_event(err, "stop_chat", esp_err_to_name(err));
        return;
    }
    s_chat_started = false;
    s_audio_channel_open = false;
    ESP_LOGI(TAG, "chat stopped (session %lu)",
             (unsigned)session_generation_current());
}

static void voice_xiaozhi_handle_open_audio_channel(void)
{
    if (!s_chat_initialized || !s_chat_started) {
        emit_error_event(ESP_ERR_INVALID_STATE, "open_audio_channel", "chat not started");
        return;
    }
    if (s_audio_channel_open) {
        return;
    }

    esp_xiaozhi_chat_audio_t audio;
    memset(&audio, 0, sizeof(audio));
    audio.format = "opus";
    audio.sample_rate = 16000;
    audio.channels = 1;
    audio.frame_duration = 60;

    esp_err_t err = esp_xiaozhi_chat_open_audio_channel(s_chat_hd, &audio, NULL, 0);
    if (err != ESP_OK) {
        emit_error_event(err, "open_audio_channel", esp_err_to_name(err));
        return;
    }
    s_audio_channel_open = true;
    ESP_LOGI(TAG, "hello complete; audio channel opened (session %lu)",
             (unsigned)session_generation_current());
}

static void voice_xiaozhi_handle_close_audio_channel(void)
{
    if (!s_chat_initialized) {
        emit_error_event(ESP_ERR_INVALID_STATE, "close_audio_channel", "chat not initialized");
        return;
    }
    if (!s_chat_started && !s_audio_channel_open) {
        return;
    }

    (void)session_generation_next();
    turn_downlink_allowed_set(false);
    s_transport_connected = false;
    s_disconnect_emitted = true;
    esp_err_t err = esp_xiaozhi_chat_close_audio_channel(s_chat_hd);
    if (err != ESP_OK) {
        emit_error_event(err, "close_audio_channel", esp_err_to_name(err));
        return;
    }
    s_audio_channel_open = false;

    /*
     * In WebSocket-only mode the component's close_audio_channel() stops the
     * transport but leaves transport_handle allocated, which makes a later
     * start_chat() fail with ESP_ERR_INVALID_STATE. Release it now so the next
     * start_chat() can run.
     */
    if (s_chat_started) {
        err = esp_xiaozhi_chat_stop(s_chat_hd);
        if (err != ESP_OK) {
            emit_error_event(err, "close_audio_channel", esp_err_to_name(err));
            return;
        }
        s_chat_started = false;
    }
    ESP_LOGI(TAG, "audio channel closed");
}

static void voice_xiaozhi_handle_start_listening(void)
{
    if (!s_chat_initialized || !s_chat_started) {
        emit_error_event(ESP_ERR_INVALID_STATE, "start_listening", "chat not started");
        return;
    }
    turn_downlink_allowed_set(false);
    esp_err_t err = esp_xiaozhi_chat_send_start_listening(s_chat_hd, VOICE_XIAOZHI_LISTENING_MODE);
    if (err != ESP_OK) {
        emit_error_event(err, "start_listening", esp_err_to_name(err));
    }
}

static void voice_xiaozhi_handle_stop_listening(void)
{
    if (!s_chat_initialized || !s_chat_started) {
        emit_error_event(ESP_ERR_INVALID_STATE, "stop_listening", "chat not started");
        return;
    }
    esp_err_t err = esp_xiaozhi_chat_send_stop_listening(s_chat_hd);
    if (err != ESP_OK) {
        emit_error_event(err, "stop_listening", esp_err_to_name(err));
    }
}

static void voice_xiaozhi_handle_abort_speaking(void)
{
    turn_downlink_allowed_set(false);
    if (!s_chat_initialized || !s_chat_started) {
        emit_error_event(ESP_ERR_INVALID_STATE, "abort_speaking", "chat not started");
        return;
    }
    esp_err_t err = esp_xiaozhi_chat_send_abort_speaking(
        s_chat_hd, ESP_XIAOZHI_CHAT_ABORT_SPEAKING_REASON_UNKNOWN);
    if (err != ESP_OK) {
        emit_error_event(err, "abort_speaking", esp_err_to_name(err));
    }
}

static void voice_xiaozhi_handle_send_opus(const voice_xiaozhi_opus_msg_t *msg)
{
    if (!s_chat_initialized || !s_chat_started) {
        emit_error_event(ESP_ERR_INVALID_STATE, "send_opus", "chat not started");
        return;
    }
    if (!s_audio_channel_open) {
        emit_error_event(ESP_ERR_INVALID_STATE, "send_opus", "audio channel closed");
        return;
    }
    if (msg->payload == NULL || msg->payload_len == 0) {
        return;
    }

    esp_xiaozhi_chat_audio_t packet;
    memset(&packet, 0, sizeof(packet));
    packet.format = "opus";
    packet.sample_rate = 16000;
    packet.channels = 1;
    packet.frame_duration = 60;
    packet.timestamp = msg->timestamp_ms;
    packet.payload = (uint8_t *)msg->payload;
    packet.payload_size = msg->payload_len;

    esp_err_t err = esp_xiaozhi_chat_send_audio_packet(s_chat_hd, &packet);
    if (err != ESP_OK) {
        emit_error_event(err, "send_opus", esp_err_to_name(err));
    }
}

static bool voice_xiaozhi_process_command(voice_xiaozhi_msg_t *msg)
{
    switch (msg->cmd) {
    case VOICE_XIAOZHI_CMD_INIT:
        s_init_result = voice_xiaozhi_do_init();
        xSemaphoreGive(s_init_sem);
        return true;
    case VOICE_XIAOZHI_CMD_REQUEST_INFO:
        voice_xiaozhi_handle_request_info();
        return true;
    case VOICE_XIAOZHI_CMD_START_ACTIVATION_POLL:
        voice_xiaozhi_handle_start_activation_poll();
        return true;
    case VOICE_XIAOZHI_CMD_START_CHAT:
        voice_xiaozhi_handle_start_chat();
        return true;
    case VOICE_XIAOZHI_CMD_STOP_CHAT:
        voice_xiaozhi_handle_stop_chat();
        return true;
    case VOICE_XIAOZHI_CMD_OPEN_AUDIO_CHANNEL:
        voice_xiaozhi_handle_open_audio_channel();
        return true;
    case VOICE_XIAOZHI_CMD_CLOSE_AUDIO_CHANNEL:
        voice_xiaozhi_handle_close_audio_channel();
        return true;
    case VOICE_XIAOZHI_CMD_START_LISTENING:
        voice_xiaozhi_handle_start_listening();
        return true;
    case VOICE_XIAOZHI_CMD_STOP_LISTENING:
        voice_xiaozhi_handle_stop_listening();
        return true;
    case VOICE_XIAOZHI_CMD_ABORT_SPEAKING:
        voice_xiaozhi_handle_abort_speaking();
        return true;
    case VOICE_XIAOZHI_CMD_SEND_OPUS:
        if (msg->generation != session_generation_current()) {
            return true;
        }
        voice_xiaozhi_handle_send_opus((const voice_xiaozhi_opus_msg_t *)msg);
        return true;
    default:
        return true;
    }
}

static void voice_xiaozhi_task(void *arg)
{
    (void)arg;

    for (;;) {
        voice_xiaozhi_msg_t *msg = NULL;
        if (xQueueReceive(s_cmd_queue, &msg, pdMS_TO_TICKS(50)) == pdTRUE && msg != NULL) {
            bool keep_running = true;
            TaskHandle_t deinit_waiter = NULL;
            if (msg->cmd == VOICE_XIAOZHI_CMD_DEINIT) {
                deinit_waiter = msg->notify_task;
                s_deinit_result = voice_xiaozhi_do_deinit();
                if (s_deinit_result == ESP_OK) {
                    /*
                     * Stop accepting queue users, drain pending messages and
                     * delete the queue from this task before it exits. The
                     * deinit caller is notified only after all of this, so it
                     * must never delete resources while this task can still
                     * call xQueueReceive().
                     */
                    portENTER_CRITICAL(&s_api_mux);
                    s_api_closing = true;
                    portEXIT_CRITICAL(&s_api_mux);
                    voice_xiaozhi_reap_resources();
                    s_task_running = false;
                    keep_running = false;
                }
            } else if (msg->cmd == VOICE_XIAOZHI_CMD_EVENT) {
                voice_xiaozhi_event_msg_t *event_msg = (voice_xiaozhi_event_msg_t *)msg;
                if (msg->has_event) {
                    uint32_t current = session_generation_current();
                    if (msg->generation != current) {
                        if (is_session_lifecycle_event(event_msg->event.type)) {
                            ESP_LOGI(TAG, "drop stale event type=%d (session %lu != %lu)",
                                     (int)event_msg->event.type,
                                     (unsigned)msg->generation,
                                     (unsigned)current);
                        } else {
                            ESP_LOGD(TAG, "drop stale event type=%d (session %lu != %lu)",
                                     (int)event_msg->event.type,
                                     (unsigned)msg->generation,
                                     (unsigned)current);
                        }
                    } else {
                        if (is_turn_blocked_event(&event_msg->event) &&
                            !turn_downlink_allowed_get()) {
                            ESP_LOGD(TAG, "drop stale turn event type=%d",
                                     (int)event_msg->event.type);
                        } else {
                            if (event_msg->event.type == VOICE_XIAOZHI_EVENT_AUDIO_CHANNEL_OPENED) {
                                s_audio_channel_open = true;
                            } else if (event_msg->event.type == VOICE_XIAOZHI_EVENT_AUDIO_CHANNEL_CLOSED ||
                                       event_msg->event.type == VOICE_XIAOZHI_EVENT_DISCONNECTED) {
                                s_audio_channel_open = false;
                            }
                            emit_event(&event_msg->event);
                            if (is_tts_stop_event(&event_msg->event)) {
                                turn_downlink_allowed_set(false);
                            }
                        }
                    }
                }
            } else {
                keep_running = voice_xiaozhi_process_command(msg);
            }
            free_msg(msg);
            if (!keep_running) {
                if (deinit_waiter != NULL) {
                    xTaskNotifyGive(deinit_waiter);
                }
                break;
            }
            if (deinit_waiter != NULL) {
                xTaskNotifyGive(deinit_waiter);
            }
        }
        if (s_activation_poll_active) {
            voice_xiaozhi_activation_poll_step();
        }
    }

    vTaskDelete(NULL);
}

static void voice_xiaozhi_reap_resources(void)
{
    portENTER_CRITICAL(&s_api_mux);
    s_api_closing = true;
    portEXIT_CRITICAL(&s_api_mux);
    for (;;) {
        portENTER_CRITICAL(&s_api_mux);
        uint32_t users = s_api_users;
        portEXIT_CRITICAL(&s_api_mux);
        if (users == 0u) {
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(1));
    }

    if (s_cmd_queue != NULL) {
        voice_xiaozhi_msg_t *pending = NULL;
        while (xQueueReceive(s_cmd_queue, &pending, 0) == pdTRUE) {
            if (pending != NULL) {
                free_msg(pending);
            }
        }
        vQueueDelete(s_cmd_queue);
        s_cmd_queue = NULL;
    }
    if (s_init_sem != NULL) {
        vSemaphoreDelete(s_init_sem);
        s_init_sem = NULL;
    }
    s_task = NULL;
    s_on_event = NULL;
    s_event_ctx = NULL;
    turn_downlink_allowed_set(false);
    s_last_downlink_drop_log_ms = 0;
    portENTER_CRITICAL(&s_api_mux);
    s_api_users = 0u;
    portEXIT_CRITICAL(&s_api_mux);
}

static bool voice_xiaozhi_ready(void)
{
    return s_task_running && !s_api_closing && s_cmd_queue != NULL;
}

static esp_err_t enqueue_simple_command(voice_xiaozhi_cmd_t cmd)
{
    if (!voice_xiaozhi_ready()) {
        return ESP_ERR_INVALID_STATE;
    }
    voice_xiaozhi_msg_t *msg = calloc(1, sizeof(*msg));
    if (msg == NULL) {
        return ESP_ERR_NO_MEM;
    }
    msg->cmd = cmd;
    if (!api_queue_acquire()) {
        free(msg);
        return ESP_ERR_INVALID_STATE;
    }
    QueueHandle_t queue = s_cmd_queue;
    BaseType_t sent = xQueueSend(queue, &msg, 0);
    api_queue_release();
    if (sent != pdTRUE) {
        free(msg);
        return ESP_ERR_TIMEOUT;
    }
    return ESP_OK;
}

esp_err_t voice_xiaozhi_init(const voice_xiaozhi_config_t *cfg)
{
    if (cfg == NULL || cfg->on_event == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (s_task_running) {
        return ESP_ERR_INVALID_STATE;
    }
    if (s_cmd_queue != NULL || s_init_sem != NULL) {
        voice_xiaozhi_reap_resources();
    }

    memset(&s_info, 0, sizeof(s_info));
    s_info_valid = false;
    s_activation_poll_active = false;
    s_chat_initialized = false;
    s_chat_started = false;
    s_chat_hd = 0;
    s_event_registered = false;
    s_event_instance = NULL;
    s_audio_channel_open = false;
    __atomic_store_n(&s_session_generation, 0u, __ATOMIC_RELAXED);
    s_transport_connected = false;
    s_disconnect_emitted = false;
    turn_downlink_allowed_set(false);
    s_last_downlink_drop_log_ms = 0;
    s_init_result = ESP_FAIL;
    s_deinit_result = ESP_FAIL;

    s_on_event = cfg->on_event;
    s_event_ctx = cfg->ctx;

    s_cmd_queue = xQueueCreate(VOICE_XIAOZHI_CMD_QUEUE_DEPTH, sizeof(voice_xiaozhi_msg_t *));
    s_init_sem = xSemaphoreCreateBinary();
    if (s_cmd_queue == NULL || s_init_sem == NULL) {
        voice_xiaozhi_reap_resources();
        return ESP_ERR_NO_MEM;
    }
    portENTER_CRITICAL(&s_api_mux);
    s_api_closing = false;
    s_api_users = 0u;
    portEXIT_CRITICAL(&s_api_mux);

    uint32_t stack_size = cfg->task_stack_size != 0 ? cfg->task_stack_size : VOICE_XIAOZHI_DEFAULT_TASK_STACK;
    if (stack_size < 4096) {
        stack_size = 4096;
    }
    int priority = cfg->task_priority > 0 ? cfg->task_priority : VOICE_XIAOZHI_DEFAULT_TASK_PRIORITY;

    s_task_running = true;
    if (xTaskCreate(voice_xiaozhi_task, "voice_xz", stack_size, NULL, priority, &s_task) != pdPASS) {
        s_task_running = false;
        voice_xiaozhi_reap_resources();
        return ESP_ERR_NO_MEM;
    }

    voice_xiaozhi_msg_t *init_msg = calloc(1, sizeof(*init_msg));
    if (init_msg == NULL) {
        vTaskDelete(s_task);
        s_task = NULL;
        s_task_running = false;
        voice_xiaozhi_reap_resources();
        return ESP_ERR_NO_MEM;
    }
    init_msg->cmd = VOICE_XIAOZHI_CMD_INIT;
    if (xQueueSend(s_cmd_queue, &init_msg, 0) != pdTRUE) {
        free(init_msg);
        vTaskDelete(s_task);
        s_task = NULL;
        s_task_running = false;
        voice_xiaozhi_reap_resources();
        return ESP_ERR_TIMEOUT;
    }

    if (xSemaphoreTake(s_init_sem, pdMS_TO_TICKS(VOICE_XIAOZHI_INIT_TIMEOUT_MS)) != pdTRUE) {
        ESP_LOGE(TAG, "init timed out");
        esp_err_t deinit_err = voice_xiaozhi_deinit();
        if (deinit_err != ESP_OK) {
            ESP_LOGW(TAG, "cleanup after init timeout failed: %s", esp_err_to_name(deinit_err));
        }
        return ESP_ERR_TIMEOUT;
    }

    esp_err_t err = s_init_result;
    if (err != ESP_OK) {
        esp_err_t deinit_err = voice_xiaozhi_deinit();
        if (deinit_err != ESP_OK) {
            ESP_LOGW(TAG, "cleanup after init failure failed: %s", esp_err_to_name(deinit_err));
        }
    }
    return err;
}

esp_err_t voice_xiaozhi_deinit(void)
{
    if (!s_task_running) {
        if (s_cmd_queue != NULL || s_init_sem != NULL) {
            voice_xiaozhi_reap_resources();
        }
        return ESP_OK;
    }
    if (s_cmd_queue == NULL) {
        return ESP_ERR_INVALID_STATE;
    }

    TaskHandle_t waiter = xTaskGetCurrentTaskHandle();
    (void)ulTaskNotifyTake(pdTRUE, 0);
    s_deinit_result = ESP_FAIL;

    voice_xiaozhi_msg_t *msg = calloc(1, sizeof(*msg));
    if (msg == NULL) {
        return ESP_ERR_NO_MEM;
    }
    msg->cmd = VOICE_XIAOZHI_CMD_DEINIT;
    msg->notify_task = waiter;
    if (!api_queue_acquire()) {
        free(msg);
        return ESP_ERR_INVALID_STATE;
    }
    QueueHandle_t queue = s_cmd_queue;
    BaseType_t sent = xQueueSend(queue, &msg, 0);
    api_queue_release();
    if (sent != pdTRUE) {
        free(msg);
        return ESP_ERR_TIMEOUT;
    }
    if (ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(VOICE_XIAOZHI_DEINIT_TIMEOUT_MS)) == 0) {
        ESP_LOGE(TAG, "deinit timed out");
        return ESP_ERR_TIMEOUT;
    }
    if (s_deinit_result != ESP_OK) {
        return s_deinit_result;
    }
    return ESP_OK;
}

esp_err_t voice_xiaozhi_request_info(void)
{
    return enqueue_simple_command(VOICE_XIAOZHI_CMD_REQUEST_INFO);
}

esp_err_t voice_xiaozhi_start_activation_poll(void)
{
    return enqueue_simple_command(VOICE_XIAOZHI_CMD_START_ACTIVATION_POLL);
}

esp_err_t voice_xiaozhi_start_chat(void)
{
    return enqueue_simple_command(VOICE_XIAOZHI_CMD_START_CHAT);
}

esp_err_t voice_xiaozhi_stop_chat(void)
{
    return enqueue_simple_command(VOICE_XIAOZHI_CMD_STOP_CHAT);
}

esp_err_t voice_xiaozhi_open_audio_channel(void)
{
    return enqueue_simple_command(VOICE_XIAOZHI_CMD_OPEN_AUDIO_CHANNEL);
}

esp_err_t voice_xiaozhi_close_audio_channel(void)
{
    return enqueue_simple_command(VOICE_XIAOZHI_CMD_CLOSE_AUDIO_CHANNEL);
}

esp_err_t voice_xiaozhi_start_listening(void)
{
    return enqueue_simple_command(VOICE_XIAOZHI_CMD_START_LISTENING);
}

esp_err_t voice_xiaozhi_stop_listening(void)
{
    return enqueue_simple_command(VOICE_XIAOZHI_CMD_STOP_LISTENING);
}

esp_err_t voice_xiaozhi_abort_speaking(void)
{
    turn_downlink_allowed_set(false);
    return enqueue_simple_command(VOICE_XIAOZHI_CMD_ABORT_SPEAKING);
}

esp_err_t voice_xiaozhi_send_opus(const uint8_t *data, size_t len, uint32_t timestamp_ms)
{
    if (!voice_xiaozhi_ready()) {
        return ESP_ERR_INVALID_STATE;
    }
    if (data == NULL || len == 0 || len > VOICE_XIAOZHI_MAX_OPUS_PACKET) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!s_audio_channel_open) {
        return ESP_ERR_INVALID_STATE;
    }
    if (!uplink_queue_can_accept()) {
        return ESP_ERR_TIMEOUT;
    }

    voice_xiaozhi_opus_msg_t *msg = calloc(1, sizeof(*msg));
    if (msg == NULL) {
        return ESP_ERR_NO_MEM;
    }
    uint8_t *copy = malloc(len);
    if (copy == NULL) {
        free(msg);
        return ESP_ERR_NO_MEM;
    }
    memcpy(copy, data, len);
    msg->base.cmd = VOICE_XIAOZHI_CMD_SEND_OPUS;
    msg->base.generation = session_generation_current();
    msg->payload = copy;
    msg->payload_len = len;
    msg->timestamp_ms = timestamp_ms;

    if (!api_queue_acquire()) {
        free(copy);
        free(msg);
        return ESP_ERR_INVALID_STATE;
    }
    QueueHandle_t queue = s_cmd_queue;
    voice_xiaozhi_msg_t *base = &msg->base;
    BaseType_t sent = xQueueSend(queue, &base, 0);
    api_queue_release();
    if (sent != pdTRUE) {
        free(copy);
        free(msg);
        return ESP_ERR_TIMEOUT;
    }
    return ESP_OK;
}

bool voice_xiaozhi_is_audio_channel_open(void)
{
    return s_audio_channel_open;
}
