#include "voice_message.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_audio_dec.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_mp3_dec.h"
#include "esp_random.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "nvs.h"
#include "voice_audio.h"
#include "voice_net.h"

static const char *TAG = "voice_msg";

#define VOICE_MESSAGE_NVS_NAMESPACE "voice_msg"
#define VOICE_MESSAGE_NVS_KEY_DEVICE_ID "device_id"
#define VOICE_MESSAGE_NVS_KEY_TOKEN "token"
#define VOICE_MESSAGE_NVS_KEY_BOUND "bound"
#define VOICE_MESSAGE_NVS_KEY_PARENT_COUNT "parent_count"

/*
 * Field HWM with the original 7168 B stack was 3484 B free (~3684 B peak),
 * including HTTP polling and message handling. Keep ~2.4 KB headroom for
 * future HTTP/PCM call depth while releasing 1 KB of resident heap.
 */
#define VOICE_MESSAGE_TASK_STACK 6144u
#define VOICE_MESSAGE_TASK_PRIORITY 4
#define VOICE_MESSAGE_LOOP_MS 100u
#define VOICE_MESSAGE_HTTP_TIMEOUT_MS 8000
#define VOICE_MESSAGE_UPLOAD_TIMEOUT_MS 15000
#define VOICE_MESSAGE_POLL_PERIOD_MS 3000
#define VOICE_MESSAGE_BIND_POLL_PERIOD_MS 2000
#define VOICE_MESSAGE_BOUND_STATUS_REFRESH_MS 30000
#define VOICE_MESSAGE_RETRY_PERIOD_MS 3000
#define VOICE_MESSAGE_BOUND_NOTICE_MS 3000
#define VOICE_MESSAGE_PLAY_RETRY_MS 5000
#define VOICE_MESSAGE_PLAY_WAIT_MS 30000
#define VOICE_MESSAGE_REMIND_PERIOD_MS 2000
#define VOICE_MESSAGE_HTTP_SMALL_BUF_SIZE 2048u
#define VOICE_MESSAGE_HTTP_BODY_MAX 65536u
#define VOICE_MESSAGE_TOKEN_MAX 160u
#define VOICE_MESSAGE_BOUNDARY "----AIPassportMsgBoundary"
#define VOICE_MESSAGE_PLAY_INPUT_CAP 2048u
#define VOICE_MESSAGE_PLAY_PCM_CAP 4608u
#define VOICE_MESSAGE_PLAY_RESAMPLE_SAMPLES 2304u
#define VOICE_MESSAGE_PLAY_CHUNK_SAMPLES 960u
#define VOICE_MESSAGE_MP3_WARMUP_PCM_SAMPLES 1152u

enum {
    MSG_CMD_START_RECORD = 1u << 0,
    MSG_CMD_STOP_RECORD = 1u << 1,
    MSG_CMD_RETRY_UPLOAD = 1u << 2,
    MSG_CMD_DISCARD_RECORD = 1u << 3,
    MSG_CMD_REPLAY_LATEST = 1u << 4,
};

static voice_message_config_t s_cfg;
static bool s_initialized;
static TaskHandle_t s_task;
static SemaphoreHandle_t s_status_mutex;
static portMUX_TYPE s_rec_mux = portMUX_INITIALIZER_UNLOCKED;
static portMUX_TYPE s_cmd_mux = portMUX_INITIALIZER_UNLOCKED;
static volatile uint32_t s_commands;
static bool s_stop_requested;

static char s_device_id[VOICE_MESSAGE_DEVICE_ID_LEN + 1u];
static char s_token[VOICE_MESSAGE_TOKEN_MAX];
static bool s_registered;
static bool s_bound;
static int32_t s_parent_count;
static bool s_bound_notice;
static int64_t s_bound_notice_until_ms;
static char s_bind_code[VOICE_MESSAGE_BIND_CODE_LEN + 1u];
static char s_qr_uri[VOICE_MESSAGE_QR_URI_MAX];
static int64_t s_bind_code_expire_ms;
static voice_message_queue_t s_queue;
static bool s_playing;
static int32_t s_playing_id;
static bool s_uploading;
static bool s_upload_failed;
static char s_error[96];
static bool s_wifi_connected;
static bool s_idle;
static bool s_replay_latest;
static voice_message_play_retry_t s_play_retry;
static int64_t s_next_poll_ms;
static int64_t s_next_bind_poll_ms;
static int64_t s_next_bind_code_ms;
static int64_t s_next_retry_ms;
static int64_t s_next_read_retry_ms;
static int64_t s_next_play_retry_ms;
static int64_t s_next_remind_ms;
static bool s_was_online;

static voice_message_status_t s_status;

/* Recording state shared with the audio capture callback (protected by s_rec_mux). */
static bool s_rec_session;
static bool s_rec_stopping;
static bool s_rec_limit_reached;
static uint8_t *s_ogg_buf;
static voice_message_ogg_t s_ogg;
static voice_message_record_t s_rec;

static int64_t now_ms(void)
{
    return esp_timer_get_time() / 1000;
}

static void log_play_heap(const char *what)
{
    ESP_LOGI(TAG, "%s: free=%lu min=%lu largest=%lu", what,
             (unsigned long)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
             (unsigned long)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
             (unsigned long)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
}

static char *http_small_buf_alloc(void)
{
    char *buf = (char *)heap_caps_malloc(VOICE_MESSAGE_HTTP_SMALL_BUF_SIZE,
                                         MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (buf == NULL) {
        ESP_LOGW(TAG, "small HTTP response buffer allocation failed");
    }
    return buf;
}

static void emit_event(voice_message_event_t ev, const char *detail)
{
    const voice_message_event_cb_t cb = s_cfg.on_event;
    if (cb != NULL) {
        cb(ev, detail, s_cfg.ctx);
    }
}

static void refresh_status(void)
{
    voice_message_status_t st;
    memset(&st, 0, sizeof(st));
    const int64_t now = now_ms();
    st.initialized = s_initialized;
    st.registered = s_registered;
    st.wifi_connected = s_wifi_connected;
    st.bound = s_bound;
    st.bound_notice = s_bound_notice;
    st.parent_count = s_parent_count;
    strlcpy(st.bind_code, s_bind_code, sizeof(st.bind_code));
    strlcpy(st.qr_uri, s_qr_uri, sizeof(st.qr_uri));
    if (!s_bound && s_bind_code[0] != '\0' && s_bind_code_expire_ms > now) {
        st.bind_code_remaining_s = (uint32_t)((s_bind_code_expire_ms - now) / 1000);
    }
    st.unread_count = voice_message_queue_unread(&s_queue);
    st.queued_count = (int32_t)s_queue.count;
    if (st.queued_count <= 0 && st.unread_count > 0) {
        st.unread_count = 0;
    }
    portENTER_CRITICAL(&s_rec_mux);
    st.recording = s_rec_session && s_rec.state == VOICE_MESSAGE_REC_RECORDING && !s_rec_stopping;
    st.recording_ms = voice_message_record_elapsed_ms(&s_rec);
    portEXIT_CRITICAL(&s_rec_mux);
    st.uploading = s_uploading;
    st.upload_failed = s_upload_failed;
    st.playing = s_playing;
    st.playing_id = s_playing_id;
    strlcpy(st.error, s_error, sizeof(st.error));

    if (s_status_mutex != NULL) {
        xSemaphoreTake(s_status_mutex, portMAX_DELAY);
        s_status = st;
        xSemaphoreGive(s_status_mutex);
    }
}

static void notify_update(void)
{
    refresh_status();
    emit_event(VOICE_MESSAGE_EV_UPDATE, NULL);
}

static void submit_command(uint32_t cmd)
{
    taskENTER_CRITICAL(&s_cmd_mux);
    s_commands |= cmd;
    taskEXIT_CRITICAL(&s_cmd_mux);
    if (s_task != NULL) {
        xTaskNotifyGive(s_task);
    }
}

static void nvs_save_str(const char *key, const char *value)
{
    nvs_handle_t handle;
    esp_err_t err = nvs_open(VOICE_MESSAGE_NVS_NAMESPACE, NVS_READWRITE, &handle);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "nvs open failed for %s: %s", key, esp_err_to_name(err));
        return;
    }
    err = nvs_set_str(handle, key, value);
    if (err == ESP_OK) err = nvs_commit(handle);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "nvs save %s failed: %s", key, esp_err_to_name(err));
    }
    nvs_close(handle);
}

static void nvs_save_u8(const char *key, uint8_t value)
{
    nvs_handle_t handle;
    esp_err_t err = nvs_open(VOICE_MESSAGE_NVS_NAMESPACE, NVS_READWRITE, &handle);
    if (err != ESP_OK) return;
    err = nvs_set_u8(handle, key, value);
    if (err == ESP_OK) err = nvs_commit(handle);
    nvs_close(handle);
}

static void nvs_save_i32(const char *key, int32_t value)
{
    nvs_handle_t handle;
    esp_err_t err = nvs_open(VOICE_MESSAGE_NVS_NAMESPACE, NVS_READWRITE, &handle);
    if (err != ESP_OK) return;
    err = nvs_set_i32(handle, key, value);
    if (err == ESP_OK) err = nvs_commit(handle);
    nvs_close(handle);
}

static void nvs_load_identity(void)
{
    s_device_id[0] = '\0';
    s_token[0] = '\0';
    s_bound = false;
    s_parent_count = 0;

    nvs_handle_t handle;
    if (nvs_open(VOICE_MESSAGE_NVS_NAMESPACE, NVS_READONLY, &handle) == ESP_OK) {
        size_t len = sizeof(s_device_id);
        if (nvs_get_str(handle, VOICE_MESSAGE_NVS_KEY_DEVICE_ID, s_device_id, &len) != ESP_OK) {
            s_device_id[0] = '\0';
        }
        len = sizeof(s_token);
        if (nvs_get_str(handle, VOICE_MESSAGE_NVS_KEY_TOKEN, s_token, &len) != ESP_OK) {
            s_token[0] = '\0';
        }
        uint8_t bound = 0;
        if (nvs_get_u8(handle, VOICE_MESSAGE_NVS_KEY_BOUND, &bound) == ESP_OK) {
            s_bound = bound != 0;
        }
        int32_t parents = 0;
        if (nvs_get_i32(handle, VOICE_MESSAGE_NVS_KEY_PARENT_COUNT, &parents) == ESP_OK) {
            s_parent_count = parents;
        }
        nvs_close(handle);
    }

    if (!voice_message_valid_device_id(s_device_id)) {
        const uint64_t rnd = ((uint64_t)esp_random() << 32) | (uint64_t)esp_random();
        if (voice_message_format_device_id(rnd, s_device_id, sizeof(s_device_id))) {
            nvs_save_str(VOICE_MESSAGE_NVS_KEY_DEVICE_ID, s_device_id);
        }
    }
    s_registered = s_token[0] != '\0';
}

static bool http_write_all(esp_http_client_handle_t client, const void *data, size_t len)
{
    const uint8_t *p = (const uint8_t *)data;
    size_t off = 0;
    while (off < len) {
        const int n = esp_http_client_write(client, (const char *)p + off, (int)(len - off));
        if (n <= 0) {
            return false;
        }
        off += (size_t)n;
    }
    return true;
}

static bool http_read_body(esp_http_client_handle_t client, char *out, size_t out_size,
                           int64_t header_len)
{
    if (out == NULL || out_size == 0) return true;
    out[0] = '\0';
    if (!voice_message_http_body_fits(header_len, out_size)) {
        return false;
    }
    size_t len = 0;
    bool failed = false;
    while (len + 1u < out_size) {
        const int r = esp_http_client_read(client, out + len, (int)(out_size - 1u - len));
        if (r < 0) {
            failed = true;
            break;
        }
        if (r == 0) break;
        len += (size_t)r;
    }
    if (!failed && !voice_message_http_body_complete(len, header_len)) {
        failed = true;
    }
    if (!failed && header_len < 0 && len + 1u >= out_size) {
        char extra = 0;
        const int r = esp_http_client_read(client, &extra, 1);
        if (r > 0) failed = true;
        else if (r < 0) failed = true;
    }
    if (failed) {
        out[0] = '\0';
        return false;
    }
    out[len] = '\0';
    return true;
}

static esp_err_t http_json_request(bool post, const char *path, const char *body, bool auth,
                                   char *out, size_t out_size, int *status_out)
{
    if (status_out != NULL) *status_out = 0;
    char url[128];
    snprintf(url, sizeof(url), "%s%s", VOICE_MESSAGE_SERVER_URL, path);
    const esp_http_client_config_t config = {
        .url = url,
        .method = post ? HTTP_METHOD_POST : HTTP_METHOD_GET,
        .timeout_ms = VOICE_MESSAGE_HTTP_TIMEOUT_MS,
        .buffer_size = 1024,
        .buffer_size_tx = 512,
    };
    esp_http_client_handle_t client = esp_http_client_init(&config);
    if (client == NULL) return ESP_ERR_NO_MEM;

    if (auth && s_token[0] != '\0') {
        char header[VOICE_MESSAGE_TOKEN_MAX + 16u];
        snprintf(header, sizeof(header), "Bearer %s", s_token);
        esp_http_client_set_header(client, "Authorization", header);
    }
    if (post) {
        esp_http_client_set_header(client, "Content-Type", "application/json");
    }

    const size_t body_len = body != NULL ? strlen(body) : 0u;
    esp_err_t err = esp_http_client_open(client, (int)body_len);
    if (err == ESP_OK && body_len > 0 && !http_write_all(client, body, body_len)) {
        err = ESP_FAIL;
    }
    if (err == ESP_OK) {
        const int64_t header_len = esp_http_client_fetch_headers(client);
        const int status = esp_http_client_get_status_code(client);
        if (status_out != NULL) *status_out = status;
        if (out != NULL && out_size > 0) {
            if (!http_read_body(client, out, out_size, header_len)) {
                ESP_LOGW(TAG, "response truncated or too large for %s (len %ld, buf %u)",
                         path, (long)header_len, (unsigned)out_size);
                err = ESP_ERR_INVALID_SIZE;
            }
        }
    }
    esp_http_client_close(client);
    esp_http_client_cleanup(client);
    return err;
}

static esp_err_t http_json_request_alloc(bool post, const char *path, const char *body, bool auth,
                                         char **out, size_t max_bytes, int *status_out)
{
    if (status_out != NULL) *status_out = 0;
    if (out != NULL) *out = NULL;
    char url[128];
    snprintf(url, sizeof(url), "%s%s", VOICE_MESSAGE_SERVER_URL, path);
    const esp_http_client_config_t config = {
        .url = url,
        .method = post ? HTTP_METHOD_POST : HTTP_METHOD_GET,
        .timeout_ms = VOICE_MESSAGE_HTTP_TIMEOUT_MS,
        .buffer_size = 1024,
        .buffer_size_tx = 512,
    };
    esp_http_client_handle_t client = esp_http_client_init(&config);
    if (client == NULL) return ESP_ERR_NO_MEM;

    if (auth && s_token[0] != '\0') {
        char header[VOICE_MESSAGE_TOKEN_MAX + 16u];
        snprintf(header, sizeof(header), "Bearer %s", s_token);
        esp_http_client_set_header(client, "Authorization", header);
    }
    if (post) {
        esp_http_client_set_header(client, "Content-Type", "application/json");
    }

    const size_t body_len = body != NULL ? strlen(body) : 0u;
    esp_err_t err = esp_http_client_open(client, (int)body_len);
    if (err == ESP_OK && body_len > 0 && !http_write_all(client, body, body_len)) {
        err = ESP_FAIL;
    }
    if (err == ESP_OK) {
        const int64_t header_len = esp_http_client_fetch_headers(client);
        const int status = esp_http_client_get_status_code(client);
        if (status_out != NULL) *status_out = status;
        if (out != NULL) {
            size_t cap = 0;
            if (header_len >= 0) {
                if (!voice_message_http_body_fits(header_len, max_bytes)) {
                    ESP_LOGW(TAG, "response too large for %s (len %ld, cap %u)", path,
                             (long)header_len, (unsigned)max_bytes);
                    err = ESP_ERR_INVALID_SIZE;
                } else {
                    cap = (size_t)header_len + 1u;
                }
            } else {
                cap = 1024u < max_bytes ? 1024u : max_bytes;
            }
            if (err == ESP_OK && cap == 0) {
                err = ESP_ERR_INVALID_SIZE;
            }
            if (err == ESP_OK) {
                char *buf = malloc(cap);
                if (buf == NULL) {
                    err = ESP_ERR_NO_MEM;
                } else {
                    size_t len = 0;
                    while (err == ESP_OK) {
                        if (len + 1u >= cap) {
                            if (header_len >= 0 && (int64_t)len >= header_len) {
                                break;
                            }
                            if (cap >= max_bytes) {
                                char extra = 0;
                                const int r = esp_http_client_read(client, &extra, 1);
                                if (r > 0) {
                                    ESP_LOGW(TAG, "response exceeds %u bytes for %s",
                                             (unsigned)max_bytes, path);
                                    err = ESP_ERR_INVALID_SIZE;
                                } else if (r < 0) {
                                    err = ESP_FAIL;
                                }
                                break;
                            }
                            size_t new_cap = cap * 2u;
                            if (new_cap > max_bytes) new_cap = max_bytes;
                            char *grown = realloc(buf, new_cap);
                            if (grown == NULL) {
                                err = ESP_ERR_NO_MEM;
                                break;
                            }
                            buf = grown;
                            cap = new_cap;
                            continue;
                        }
                        const int r = esp_http_client_read(client, buf + len,
                                                           (int)(cap - 1u - len));
                        if (r < 0) {
                            err = ESP_FAIL;
                            break;
                        }
                        if (r == 0) break;
                        len += (size_t)r;
                    }
                    if (err == ESP_OK &&
                        !voice_message_http_body_complete(len, header_len)) {
                        ESP_LOGW(TAG, "response truncated for %s (%u/%ld bytes)", path,
                                 (unsigned)len, (long)header_len);
                        err = ESP_ERR_INVALID_SIZE;
                    }
                    if (err == ESP_OK) {
                        buf[len] = '\0';
                        *out = buf;
                    } else {
                        free(buf);
                    }
                }
            }
        }
    }
    esp_http_client_close(client);
    esp_http_client_cleanup(client);
    return err;
}

static void handle_unauthorized(void)
{
    ESP_LOGW(TAG, "device token rejected, re-registering");
    s_token[0] = '\0';
    s_registered = false;
    nvs_save_str(VOICE_MESSAGE_NVS_KEY_TOKEN, "");
    s_next_retry_ms = now_ms();
    notify_update();
}

static void do_register(void)
{
    char body[160];
    snprintf(body, sizeof(body), "{\"device_id\":\"%s\",\"name\":\"橙小伴\"}", s_device_id);
    char token[VOICE_MESSAGE_TOKEN_MAX];
    char id[VOICE_MESSAGE_DEVICE_ID_LEN + 1u];
    char *resp = http_small_buf_alloc();
    if (resp == NULL) {
        s_next_retry_ms = now_ms() + VOICE_MESSAGE_RETRY_PERIOD_MS;
        return;
    }
    int status = 0;
    const esp_err_t err = http_json_request(true, "/api/device/register", body, false,
                                            resp, VOICE_MESSAGE_HTTP_SMALL_BUF_SIZE, &status);
    const bool registered = err == ESP_OK && (status == 200 || status == 201) &&
                            voice_message_parse_register(resp, token, sizeof(token),
                                                         id, sizeof(id)) == 0 &&
                            token[0] != '\0';
    free(resp);
    if (registered) {
        strlcpy(s_token, token, sizeof(s_token));
        s_registered = true;
        nvs_save_str(VOICE_MESSAGE_NVS_KEY_TOKEN, s_token);
        ESP_LOGI(TAG, "device registered (http %d), token stored in NVS", status);
        notify_update();
        return;
    }
    ESP_LOGW(TAG, "device register failed (http %d, err %s)", status, esp_err_to_name(err));
    s_next_retry_ms = now_ms() + VOICE_MESSAGE_RETRY_PERIOD_MS;
}

static void do_request_bind_code(void)
{
    char *resp = http_small_buf_alloc();
    if (resp == NULL) {
        s_next_bind_code_ms = now_ms() + VOICE_MESSAGE_RETRY_PERIOD_MS;
        return;
    }
    int status = 0;
    const esp_err_t err = http_json_request(true, "/api/device/bind-code", NULL, true,
                                            resp, VOICE_MESSAGE_HTTP_SMALL_BUF_SIZE, &status);
    if (status == 401) {
        free(resp);
        handle_unauthorized();
        return;
    }
    char code[VOICE_MESSAGE_BIND_CODE_LEN + 1u];
    int32_t expires_in = 0;
    const bool issued = err == ESP_OK && status == 200 &&
                        voice_message_parse_bind_code(resp, code, sizeof(code),
                                                      &expires_in) == 0;
    free(resp);
    if (issued) {
        const int64_t now = now_ms();
        if (expires_in <= 0 || expires_in > (int32_t)VOICE_MESSAGE_BIND_TTL_S) {
            expires_in = (int32_t)VOICE_MESSAGE_BIND_TTL_S;
        }
        strlcpy(s_bind_code, code, sizeof(s_bind_code));
        voice_message_format_bind_uri(s_bind_code, s_qr_uri, sizeof(s_qr_uri));
        s_bind_code_expire_ms = now + (int64_t)expires_in * 1000;
        s_next_bind_poll_ms = now;
        ESP_LOGI(TAG, "bind code issued (valid %ld s)", (long)expires_in);
        notify_update();
        return;
    }
    ESP_LOGW(TAG, "bind code request failed (http %d, err %s)", status, esp_err_to_name(err));
    s_next_bind_code_ms = now_ms() + VOICE_MESSAGE_RETRY_PERIOD_MS;
}

static void do_poll_bind_status(void)
{
    char *resp = http_small_buf_alloc();
    if (resp == NULL) {
        s_next_bind_poll_ms = now_ms() +
            (s_bound ? VOICE_MESSAGE_BOUND_STATUS_REFRESH_MS
                     : VOICE_MESSAGE_BIND_POLL_PERIOD_MS);
        return;
    }
    int status = 0;
    const esp_err_t err = http_json_request(false, "/api/device/bind-status", NULL, true,
                                            resp, VOICE_MESSAGE_HTTP_SMALL_BUF_SIZE, &status);
    if (status == 401) {
        free(resp);
        handle_unauthorized();
        return;
    }
    const int64_t now = now_ms();
    s_next_bind_poll_ms = now + (s_bound ? VOICE_MESSAGE_BOUND_STATUS_REFRESH_MS
                                         : VOICE_MESSAGE_BIND_POLL_PERIOD_MS);
    if (err != ESP_OK || status != 200) {
        free(resp);
        return;
    }
    bool bound = false;
    int32_t parent_count = 0;
    const int parse_rc = voice_message_parse_bind_status(resp, &bound, &parent_count);
    free(resp);
    if (parse_rc != 0) {
        return;
    }
    if (bound) {
        const bool was_bound = s_bound;
        const bool count_changed = s_parent_count != parent_count;
        s_bound = true;
        s_parent_count = parent_count;
        s_bind_code[0] = '\0';
        s_qr_uri[0] = '\0';
        s_bind_code_expire_ms = 0;
        if (!was_bound) {
            nvs_save_u8(VOICE_MESSAGE_NVS_KEY_BOUND, 1u);
            nvs_save_i32(VOICE_MESSAGE_NVS_KEY_PARENT_COUNT, parent_count);
            s_bound_notice = true;
            s_bound_notice_until_ms = now + VOICE_MESSAGE_BOUND_NOTICE_MS;
            s_next_poll_ms = 0;
            ESP_LOGI(TAG, "device bound (parents=%ld)", (long)parent_count);
            notify_update();
        } else if (count_changed) {
            nvs_save_i32(VOICE_MESSAGE_NVS_KEY_PARENT_COUNT, parent_count);
            ESP_LOGI(TAG, "parent count updated: %ld", (long)parent_count);
            notify_update();
        }
    } else if (s_bound) {
        s_bound = false;
        s_parent_count = 0;
        s_bind_code[0] = '\0';
        s_qr_uri[0] = '\0';
        s_bind_code_expire_ms = 0;
        s_next_bind_code_ms = 0;
        s_next_bind_poll_ms = now;
        s_next_poll_ms = 0;
        nvs_save_u8(VOICE_MESSAGE_NVS_KEY_BOUND, 0u);
        nvs_save_i32(VOICE_MESSAGE_NVS_KEY_PARENT_COUNT, 0);
        ESP_LOGW(TAG, "device unbound by server");
        notify_update();
    }
}

static void do_poll_messages(void)
{
    char *body = NULL;
    int status = 0;
    const esp_err_t err = http_json_request_alloc(false, "/api/device/messages?unread=1", NULL,
                                                  true, &body, VOICE_MESSAGE_HTTP_BODY_MAX, &status);
    if (status == 401) {
        free(body);
        handle_unauthorized();
        return;
    }
    if (err != ESP_OK || status != 200 || body == NULL) {
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "unread request failed (http %d, err %s)", status, esp_err_to_name(err));
        }
        free(body);
        return;
    }
    const size_t body_len = strlen(body);
    voice_message_item_t *items = (voice_message_item_t *)heap_caps_malloc(
        sizeof(*items) * VOICE_MESSAGE_QUEUE_CAP, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (items == NULL) {
        ESP_LOGW(TAG, "unread item buffer allocation failed");
        free(body);
        return;
    }
    size_t count = 0;
    int32_t unread = 0;
    const int parse_rc = voice_message_parse_unread(body, items, VOICE_MESSAGE_QUEUE_CAP,
                                                   &count, &unread);
    free(body);
    if (parse_rc != 0) {
        free(items);
        ESP_LOGW(TAG, "unread response parse failed (%u bytes)", (unsigned)body_len);
        return;
    }
    if (count == 0 && unread > 0) {
        ESP_LOGW(TAG, "unread_count %ld without messages; ignoring count", (long)unread);
        unread = 0;
    }
    const bool changed = voice_message_queue_apply_unread(&s_queue, items, count, unread);
    free(items);
    if (changed) {
        voice_message_play_retry_reset(&s_play_retry);
        s_next_play_retry_ms = 0;
        ESP_LOGI(TAG, "unread updated: %ld (queued %u)",
                 (long)voice_message_queue_unread(&s_queue), (unsigned)s_queue.count);
        notify_update();
    }
}

static void do_confirm_pending_read(void)
{
    int32_t id = 0;
    if (!voice_message_queue_pending_read(&s_queue, &id)) {
        return;
    }
    char path[VOICE_MESSAGE_URL_MAX];
    if (!voice_message_format_read_path(id, path, sizeof(path))) return;
    char *resp = http_small_buf_alloc();
    if (resp == NULL) {
        s_next_read_retry_ms = now_ms() + VOICE_MESSAGE_RETRY_PERIOD_MS;
        return;
    }
    int status = 0;
    const esp_err_t err = http_json_request(true, path, NULL, true,
                                            resp, VOICE_MESSAGE_HTTP_SMALL_BUF_SIZE, &status);
    if (status == 401) {
        free(resp);
        handle_unauthorized();
        return;
    }
    const bool confirmed = err == ESP_OK && (status == 200 || status == 204);
    free(resp);
    if (confirmed) {
        voice_message_queue_read_confirmed(&s_queue, id);
        s_next_read_retry_ms = 0;
        notify_update();
    } else {
        s_next_read_retry_ms = now_ms() + VOICE_MESSAGE_RETRY_PERIOD_MS;
    }
}

static bool send_pcm_chunks(const int16_t *pcm, size_t count)
{
    size_t sent = 0;
    while (sent < count) {
        size_t chunk = count - sent;
        if (chunk > VOICE_MESSAGE_PLAY_CHUNK_SAMPLES) {
            chunk = VOICE_MESSAGE_PLAY_CHUNK_SAMPLES;
        }
        const esp_err_t err = voice_audio_play_pcm(pcm + sent, chunk);
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "PCM send failed: %s sample=%u/%u free=%lu min=%lu largest=%lu",
                     esp_err_to_name(err), (unsigned)sent, (unsigned)count,
                     (unsigned long)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
                     (unsigned long)heap_caps_get_minimum_free_size(
                         MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
                     (unsigned long)heap_caps_get_largest_free_block(
                         MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
            return false;
        }
        sent += chunk;
    }
    return true;
}

/* Four silent MPEG2 Layer III frames (48 kbps, 24 kHz, mono, 144 bytes each)
 * used to force the decoder's lazy PVMP3 initialisation before HTTP and stream
 * buffers consume the largest free heap block. */
static const uint8_t s_mp3_warmup_frames[576] = {
    0xff, 0xf3, 0x64, 0xc4, 0x00, 0x00, 0x00, 0x03, 0x48, 0x00, 0x00, 0x00,
    0x00, 0x4c, 0x41, 0x4d, 0x45, 0x55, 0x55, 0x55, 0x4c, 0x41, 0x4d, 0x45,
    0x33, 0x2e, 0x31, 0x30, 0x30, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55,
    0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55,
    0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55,
    0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55,
    0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55,
    0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55,
    0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55,
    0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55,
    0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55,
    0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55,
    0xff, 0xf3, 0x64, 0xc4, 0x7c, 0x00, 0x00, 0x03, 0x48, 0x00, 0x00, 0x00,
    0x00, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x4c, 0x41, 0x4d, 0x45,
    0x33, 0x2e, 0x31, 0x30, 0x30, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55,
    0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55,
    0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55,
    0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55,
    0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55,
    0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55,
    0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55,
    0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55,
    0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55,
    0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55,
    0xff, 0xf3, 0x64, 0xc4, 0x7c, 0x00, 0x00, 0x03, 0x48, 0x00, 0x00, 0x00,
    0x00, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x4c, 0x41, 0x4d, 0x45,
    0x33, 0x2e, 0x31, 0x30, 0x30, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55,
    0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55,
    0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55,
    0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55,
    0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55,
    0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55,
    0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55,
    0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55,
    0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55,
    0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55,
    0xff, 0xf3, 0x64, 0xc4, 0x7c, 0x00, 0x00, 0x03, 0x48, 0x00, 0x00, 0x00,
    0x00, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x4c, 0x41, 0x4d, 0x45,
    0x33, 0x2e, 0x31, 0x30, 0x30, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55,
    0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55,
    0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55,
    0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55,
    0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55,
    0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55,
    0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55,
    0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55,
    0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55,
    0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55,
};

static bool warm_up_mp3_decoder(void *dec)
{
    int16_t pcm[VOICE_MESSAGE_MP3_WARMUP_PCM_SAMPLES];
    size_t offset = 0;
    while (offset + 4u <= sizeof(s_mp3_warmup_frames)) {
        voice_message_mp3_frame_t frame;
        const int idx = voice_message_mp3_find_frame(s_mp3_warmup_frames,
                                                      sizeof(s_mp3_warmup_frames),
                                                      offset, &frame);
        if (idx < 0) {
            break;
        }
        offset = (size_t)idx;
        if (offset + frame.frame_bytes > sizeof(s_mp3_warmup_frames)) {
            break;
        }
        esp_audio_dec_in_raw_t raw;
        memset(&raw, 0, sizeof(raw));
        raw.buffer = (uint8_t *)(uintptr_t)(s_mp3_warmup_frames + offset);
        raw.len = frame.frame_bytes;
        esp_audio_dec_out_frame_t out;
        memset(&out, 0, sizeof(out));
        out.buffer = (uint8_t *)(void *)pcm;
        out.len = (uint32_t)sizeof(pcm);
        esp_audio_dec_info_t info;
        memset(&info, 0, sizeof(info));
        const esp_audio_err_t err = esp_mp3_dec_decode(dec, &raw, &out, &info);
        if (err == ESP_AUDIO_ERR_OK && out.decoded_size > 0u) {
            (void)esp_mp3_dec_reset(dec);
            return true;
        }
        if (err == ESP_AUDIO_ERR_MEM_LACK) {
            break;
        }
        offset += frame.frame_bytes;
    }
    return false;
}

/* Returns 1 when PCM was queued, 0 when the frame could not be decoded, and
 * -1 when playback itself failed and the whole stream must stop. */
static int decode_and_play_frame(void *dec, const uint8_t *frame_data,
                                 const voice_message_mp3_frame_t *frame,
                                 uint8_t **pcm_out_ptr, size_t *pcm_cap_ptr,
                                 int16_t **resampled_ptr,
                                 uint32_t playback_rate, bool *any_pcm)
{
    esp_audio_dec_in_raw_t raw;
    memset(&raw, 0, sizeof(raw));
    raw.buffer = (uint8_t *)frame_data;
    raw.len = frame->frame_bytes;
    esp_audio_dec_out_frame_t out;
    memset(&out, 0, sizeof(out));
    out.buffer = *pcm_out_ptr;
    out.len = (uint32_t)*pcm_cap_ptr;
    esp_audio_dec_info_t info;
    memset(&info, 0, sizeof(info));

    esp_audio_err_t derr = esp_mp3_dec_decode(dec, &raw, &out, &info);
    if (derr == ESP_AUDIO_ERR_BUFF_NOT_ENOUGH && out.needed_size > *pcm_cap_ptr) {
        uint8_t *grown = (uint8_t *)realloc(*pcm_out_ptr, out.needed_size);
        if (grown == NULL) {
            ESP_LOGE(TAG, "PCM buffer grow failed: needed=%u free=%lu min=%lu largest=%lu",
                     (unsigned)out.needed_size,
                     (unsigned long)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
                     (unsigned long)heap_caps_get_minimum_free_size(
                         MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
                     (unsigned long)heap_caps_get_largest_free_block(
                         MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
            return -1;
        }
        *pcm_out_ptr = grown;
        *pcm_cap_ptr = out.needed_size;
        memset(&out, 0, sizeof(out));
        out.buffer = grown;
        out.len = (uint32_t)*pcm_cap_ptr;
        memset(&raw, 0, sizeof(raw));
        raw.buffer = (uint8_t *)frame_data;
        raw.len = frame->frame_bytes;
        memset(&info, 0, sizeof(info));
        derr = esp_mp3_dec_decode(dec, &raw, &out, &info);
    }
    if (derr != ESP_AUDIO_ERR_OK || out.decoded_size < 2u) {
        return 0;
    }
    const uint32_t sample_rate = info.sample_rate != 0 ? info.sample_rate : frame->sample_rate;
    const uint8_t channels = info.channel != 0 ? info.channel : frame->channels;
    const uint8_t bits = info.bits_per_sample != 0 ? info.bits_per_sample : 16u;
    if (bits != 16u) return 0;

    int16_t *samples = (int16_t *)(void *)(*pcm_out_ptr);
    size_t sample_count = out.decoded_size / 2u;
    size_t mono_count = 0;
    if (channels == 1u) {
        if (sample_count > VOICE_MESSAGE_PLAY_RESAMPLE_SAMPLES) {
            sample_count = VOICE_MESSAGE_PLAY_RESAMPLE_SAMPLES;
        }
        mono_count = sample_count;
    } else {
        size_t frames = sample_count / 2u;
        if (frames > VOICE_MESSAGE_PLAY_RESAMPLE_SAMPLES) {
            frames = VOICE_MESSAGE_PLAY_RESAMPLE_SAMPLES;
        }
        for (size_t i = 0; i < frames; i++) {
            const int32_t mixed = ((int32_t)samples[i * 2u] + (int32_t)samples[i * 2u + 1u]) / 2;
            samples[i] = (int16_t)mixed;
        }
        mono_count = frames;
    }
    if (mono_count == 0u) return 0;

    const int16_t *pcm = samples;
    size_t pcm_count = mono_count;
    if (sample_rate != playback_rate && sample_rate != 0u) {
        if (*resampled_ptr == NULL) {
            *resampled_ptr =
                (int16_t *)malloc(VOICE_MESSAGE_PLAY_RESAMPLE_SAMPLES * sizeof(int16_t));
            if (*resampled_ptr == NULL) {
                ESP_LOGE(TAG, "PCM resample allocation failed: free=%lu min=%lu largest=%lu",
                         (unsigned long)heap_caps_get_free_size(MALLOC_CAP_INTERNAL |
                                                                MALLOC_CAP_8BIT),
                         (unsigned long)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL |
                                                                        MALLOC_CAP_8BIT),
                         (unsigned long)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL |
                                                                         MALLOC_CAP_8BIT));
                return -1;
            }
        }
        pcm_count = voice_message_resample_mono16(pcm, mono_count, sample_rate, playback_rate,
                                                  *resampled_ptr,
                                                  VOICE_MESSAGE_PLAY_RESAMPLE_SAMPLES);
        pcm = *resampled_ptr;
    }
    if (pcm_count > 0u) {
        if (!send_pcm_chunks(pcm, pcm_count)) return -1;
        *any_pcm = true;
    }
    return 1;
}

static void do_play_message(int32_t id)
{
    const uint32_t playback_rate = voice_audio_get_playback_rate();
    char path[VOICE_MESSAGE_URL_MAX];
    char url[128];
    char header[VOICE_MESSAGE_TOKEN_MAX + 16u];
    esp_http_client_config_t config;
    esp_http_client_handle_t client = NULL;
    uint8_t *http_in = NULL;
    size_t pcm_cap = VOICE_MESSAGE_PLAY_PCM_CAP;
    uint8_t *pcm_out = NULL;
    int16_t *resampled = NULL;
    void *dec = NULL;
    bool ok = false;
    bool any_pcm = false;
    bool stream_started = false;
    int status = 0;
    uint32_t total_bytes = 0;

    if (playback_rate == 0u) return;

    s_playing = true;
    s_playing_id = id;
    s_error[0] = '\0';
    notify_update();
    ESP_LOGI(TAG, "playing message %ld", (long)id);

    if (!voice_message_format_audio_path(id, path, sizeof(path))) {
        s_playing = false;
        s_playing_id = 0;
        notify_update();
        return;
    }
    snprintf(url, sizeof(url), "%s%s", VOICE_MESSAGE_SERVER_URL, path);

    /* Initialise PVMP3 before allocating HTTP/stream buffers so its ~28 KB of
     * lazy-init allocations get the largest free heap block instead of failing
     * with ret 10 after a fragmented heap. */
    if (esp_mp3_dec_open(NULL, 0, &dec) != ESP_AUDIO_ERR_OK || dec == NULL) {
        ESP_LOGE(TAG, "mp3 decoder open failed");
        log_play_heap("mp3 decoder open failed");
        goto cleanup;
    }
    if (!warm_up_mp3_decoder(dec)) {
        ESP_LOGE(TAG, "mp3 decoder warmup failed");
        log_play_heap("mp3 decoder warmup failed");
        goto cleanup;
    }
    ESP_LOGI(TAG, "mp3 decoder ready (heap free=%lu min=%lu largest=%lu)",
             (unsigned long)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
             (unsigned long)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
             (unsigned long)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));

    pcm_out = (uint8_t *)malloc(pcm_cap);
    http_in = (uint8_t *)malloc(VOICE_MESSAGE_PLAY_INPUT_CAP);
    if (http_in == NULL || pcm_out == NULL) {
        ESP_LOGE(TAG, "playback buffer allocation failed: pcm_out=%s http_in=%s free=%lu min=%lu largest=%lu",
                 pcm_out ? "ok" : "null", http_in ? "ok" : "null",
                 (unsigned long)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
                 (unsigned long)heap_caps_get_minimum_free_size(
                     MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
                 (unsigned long)heap_caps_get_largest_free_block(
                     MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
        goto cleanup;
    }
    log_play_heap("playback buffers allocated");

    memset(&config, 0, sizeof(config));
    config.url = url;
    config.method = HTTP_METHOD_GET;
    config.timeout_ms = VOICE_MESSAGE_HTTP_TIMEOUT_MS;
    config.buffer_size = 1024;
    config.buffer_size_tx = 512;
    client = esp_http_client_init(&config);
    if (client == NULL) {
        ESP_LOGE(TAG, "http client init failed");
        log_play_heap("http client init failed");
        goto cleanup;
    }
    snprintf(header, sizeof(header), "Bearer %s", s_token);
    esp_http_client_set_header(client, "Authorization", header);
    if (esp_http_client_open(client, 0) != ESP_OK) {
        ESP_LOGW(TAG, "audio download open failed for message %ld", (long)id);
        log_play_heap("audio download open failed");
        goto cleanup;
    }
    if (esp_http_client_fetch_headers(client) < 0) {
        ESP_LOGW(TAG, "audio download headers failed for message %ld", (long)id);
        log_play_heap("audio download headers failed");
        goto cleanup;
    }
    status = esp_http_client_get_status_code(client);
    if (status == 401) {
        handle_unauthorized();
        goto cleanup;
    }
    if (status != 200) {
        ESP_LOGW(TAG, "audio download http %d for message %ld", status, (long)id);
        log_play_heap("audio download http error");
        goto cleanup;
    }

    log_play_heap("PCM stream starting");
    voice_audio_stream_begin();
    stream_started = true;
    size_t in_len = 0;
    bool read_failed = false;
    bool play_failed = false;
    for (;;) {
        if (in_len >= VOICE_MESSAGE_PLAY_INPUT_CAP) {
            in_len = 0;
        }
        const int r = esp_http_client_read(client, (char *)http_in + in_len,
                                           (int)(VOICE_MESSAGE_PLAY_INPUT_CAP - in_len));
        if (r < 0) {
            read_failed = true;
            break;
        }
        if (r == 0) break;
        in_len += (size_t)r;
        total_bytes += (uint32_t)r;

        size_t pos = 0;
        while (in_len - pos >= 4u) {
            voice_message_mp3_frame_t frame;
            const int idx = voice_message_mp3_find_frame(http_in, in_len, pos, &frame);
            if (idx < 0) {
                pos = in_len > 3u ? in_len - 3u : 0u;
                break;
            }
            const size_t frame_pos = (size_t)idx;
            if (frame_pos + frame.frame_bytes > in_len) {
                pos = frame_pos;
                break;
            }
            const int decoded = decode_and_play_frame(dec, http_in + frame_pos, &frame,
                                                      &pcm_out, &pcm_cap, &resampled,
                                                      playback_rate, &any_pcm);
            if (decoded < 0) {
                play_failed = true;
                break;
            }
            if (decoded == 0) {
                /* False sync or damaged frame: rescan from the next byte. */
                pos = frame_pos + 1u;
                continue;
            }
            pos = frame_pos + frame.frame_bytes;
        }
        if (pos > 0u) {
            memmove(http_in, http_in + pos, in_len - pos);
            in_len -= pos;
        }
        if (play_failed) break;
    }

    if (read_failed || play_failed || !any_pcm) {
        ESP_LOGW(TAG,
                 "audio decode failed for message %ld (bytes=%lu, pcm=%d, read=%d, play=%d) "
                 "free=%lu min=%lu largest=%lu",
                 (long)id, (unsigned long)total_bytes, any_pcm ? 1 : 0, read_failed ? 1 : 0,
                 play_failed ? 1 : 0,
                 (unsigned long)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
                 (unsigned long)heap_caps_get_minimum_free_size(
                     MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
                 (unsigned long)heap_caps_get_largest_free_block(
                     MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
        goto cleanup;
    }

    voice_audio_stream_end();
    stream_started = false;
    const int64_t wait_start = now_ms();
    while (voice_audio_is_playing() &&
           (now_ms() - wait_start) < VOICE_MESSAGE_PLAY_WAIT_MS) {
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    if (voice_audio_is_playing()) {
        ESP_LOGW(TAG, "playback drain timeout for message %ld", (long)id);
        goto cleanup;
    }
    ok = true;

cleanup:
    if (client != NULL) {
        esp_http_client_close(client);
        esp_http_client_cleanup(client);
    }
    if (dec != NULL) esp_mp3_dec_close(dec);
    if (stream_started) {
        voice_audio_stream_end();
        voice_audio_abort_playback();
    } else if (!ok && any_pcm) {
        voice_audio_abort_playback();
    }
    free(http_in);
    free(pcm_out);
    free(resampled);

    if (ok) {
        voice_message_play_retry_reset(&s_play_retry);
        if (voice_message_queue_mark_read(&s_queue, id)) {
            char read_path[VOICE_MESSAGE_URL_MAX];
            if (voice_message_format_read_path(id, read_path, sizeof(read_path))) {
                char *resp = http_small_buf_alloc();
                if (resp == NULL) {
                    s_next_read_retry_ms = now_ms() + VOICE_MESSAGE_RETRY_PERIOD_MS;
                } else {
                    int read_status = 0;
                    const esp_err_t rerr = http_json_request(true, read_path, NULL, true,
                                                             resp,
                                                             VOICE_MESSAGE_HTTP_SMALL_BUF_SIZE,
                                                             &read_status);
                    free(resp);
                    if (read_status == 401) {
                        handle_unauthorized();
                    } else if (rerr == ESP_OK && (read_status == 200 || read_status == 204)) {
                        voice_message_queue_read_confirmed(&s_queue, id);
                    } else {
                        s_next_read_retry_ms = now_ms() + VOICE_MESSAGE_RETRY_PERIOD_MS;
                    }
                }
            }
        }
        s_next_play_retry_ms = 0;
        s_playing = false;
        s_playing_id = 0;
        refresh_status();
        emit_event(VOICE_MESSAGE_EV_PLAY_DONE, NULL);
        emit_event(VOICE_MESSAGE_EV_UPDATE, NULL);
    } else {
        strlcpy(s_error, "语音暂未就绪", sizeof(s_error));
        if (voice_message_play_retry_on_failure(&s_play_retry, id)) {
            s_next_play_retry_ms = now_ms() + VOICE_MESSAGE_PLAY_RETRY_MS;
        } else {
            s_next_play_retry_ms = INT64_MAX;
            ESP_LOGW(TAG, "auto replay paused for message %ld until user replay", (long)id);
        }
        s_playing = false;
        s_playing_id = 0;
        notify_update();
    }
}

static bool upload_recording(void)
{
    if (s_ogg_buf == NULL) return false;
    s_uploading = true;
    s_upload_failed = false;
    s_error[0] = '\0';
    portENTER_CRITICAL(&s_rec_mux);
    voice_message_record_uploading(&s_rec);
    const size_t ogg_size = voice_message_ogg_size(&s_ogg);
    portEXIT_CRITICAL(&s_rec_mux);
    notify_update();

    const char *part_fmt =
        "--" VOICE_MESSAGE_BOUNDARY "\r\n"
        "Content-Disposition: form-data; name=\"audio\"; filename=\"reply.ogg\"\r\n"
        "Content-Type: audio/ogg\r\n"
        "\r\n";
    const char *trailer = "\r\n--" VOICE_MESSAGE_BOUNDARY "--\r\n";
    const size_t part_len = strlen(part_fmt);
    const size_t trailer_len = strlen(trailer);
    const size_t total_len = part_len + ogg_size + trailer_len;

    char url[128];
    snprintf(url, sizeof(url), "%s/api/device/messages", VOICE_MESSAGE_SERVER_URL);
    const esp_http_client_config_t config = {
        .url = url,
        .method = HTTP_METHOD_POST,
        .timeout_ms = VOICE_MESSAGE_UPLOAD_TIMEOUT_MS,
        .buffer_size = 1024,
        .buffer_size_tx = 1024,
    };
    esp_http_client_handle_t client = esp_http_client_init(&config);
    bool ok = false;
    int status = 0;
    if (client != NULL) {
        char header[VOICE_MESSAGE_TOKEN_MAX + 16u];
        snprintf(header, sizeof(header), "Bearer %s", s_token);
        esp_http_client_set_header(client, "Authorization", header);
        esp_http_client_set_header(client, "Content-Type",
                                   "multipart/form-data; boundary=" VOICE_MESSAGE_BOUNDARY);
        esp_err_t err = esp_http_client_open(client, (int)total_len);
        if (err == ESP_OK) {
            if (http_write_all(client, part_fmt, part_len) &&
                http_write_all(client, s_ogg_buf, ogg_size) &&
                http_write_all(client, trailer, trailer_len)) {
                const int64_t header_len = esp_http_client_fetch_headers(client);
                if (header_len >= 0) {
                    status = esp_http_client_get_status_code(client);
                    if (status == 200 || status == 201) {
                        char *resp = http_small_buf_alloc();
                        if (resp != NULL) {
                            (void)http_read_body(client, resp,
                                                 VOICE_MESSAGE_HTTP_SMALL_BUF_SIZE,
                                                 header_len);
                            int32_t upload_id = 0;
                            (void)voice_message_parse_upload(resp, &upload_id);
                            free(resp);
                        }
                        ok = true;
                    }
                }
            }
        }
        esp_http_client_close(client);
        esp_http_client_cleanup(client);
    }

    if (ok) {
        ESP_LOGI(TAG, "child voice uploaded (ogg bytes=%u)", (unsigned)ogg_size);
        free(s_ogg_buf);
        s_ogg_buf = NULL;
        portENTER_CRITICAL(&s_rec_mux);
        voice_message_record_reset(&s_rec);
        portEXIT_CRITICAL(&s_rec_mux);
        s_uploading = false;
        s_upload_failed = false;
        s_error[0] = '\0';
        voice_message_queue_clear_unread(&s_queue);
        s_next_poll_ms = 0;
        refresh_status();
        emit_event(VOICE_MESSAGE_EV_UPLOAD_DONE, NULL);
        emit_event(VOICE_MESSAGE_EV_UPDATE, NULL);
        return true;
    }

    if (status == 401) {
        handle_unauthorized();
    }
    ESP_LOGW(TAG, "child voice upload failed (http %d, ogg bytes=%u)",
             status, (unsigned)ogg_size);
    portENTER_CRITICAL(&s_rec_mux);
    voice_message_record_failed(&s_rec);
    portEXIT_CRITICAL(&s_rec_mux);
    s_uploading = false;
    s_upload_failed = true;
    strlcpy(s_error, "发送失败，按 OK 重试", sizeof(s_error));
    refresh_status();
    emit_event(VOICE_MESSAGE_EV_UPLOAD_DONE, s_error);
    emit_event(VOICE_MESSAGE_EV_UPDATE, NULL);
    return false;
}

static void do_start_recording(void)
{
    if (s_playing || s_uploading) {
        ESP_LOGW(TAG, "start recording ignored while busy");
        return;
    }
    bool rec_active = false;
    portENTER_CRITICAL(&s_rec_mux);
    rec_active = s_rec_session;
    portEXIT_CRITICAL(&s_rec_mux);
    if (rec_active) {
        ESP_LOGW(TAG, "start recording ignored: already recording");
        return;
    }
    if (voice_audio_get_playback_rate() == 0u) {
        s_upload_failed = true;
        strlcpy(s_error, "音频未就绪", sizeof(s_error));
        notify_update();
        return;
    }
    if (voice_audio_is_listening()) {
        ESP_LOGW(TAG, "start recording ignored: audio listen already active");
        return;
    }

    /* Drop any previous failed/ready reply buffer before starting a new one. */
    if (s_ogg_buf != NULL) {
        free(s_ogg_buf);
        s_ogg_buf = NULL;
    }
    uint8_t *buf = (uint8_t *)malloc(VOICE_MESSAGE_OGG_MAX_BYTES);
    if (buf == NULL) {
        s_upload_failed = true;
        strlcpy(s_error, "录音失败，请重试", sizeof(s_error));
        notify_update();
        return;
    }
    const uint32_t serial = (uint32_t)esp_random();

    portENTER_CRITICAL(&s_rec_mux);
    voice_message_record_init(&s_rec);
    voice_message_record_start(&s_rec);
    s_ogg_buf = buf;
    const bool ogg_ok = voice_message_ogg_init(&s_ogg, buf, VOICE_MESSAGE_OGG_MAX_BYTES, serial);
    s_rec_limit_reached = false;
    s_rec_stopping = false;
    s_rec_session = ogg_ok;
    portEXIT_CRITICAL(&s_rec_mux);

    if (!ogg_ok) {
        free(buf);
        portENTER_CRITICAL(&s_rec_mux);
        s_ogg_buf = NULL;
        voice_message_record_reset(&s_rec);
        portEXIT_CRITICAL(&s_rec_mux);
        s_upload_failed = true;
        strlcpy(s_error, "录音失败，请重试", sizeof(s_error));
        notify_update();
        return;
    }

    s_upload_failed = false;
    s_error[0] = '\0';
    const esp_err_t err = voice_audio_start_listen();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "voice_audio_start_listen failed: %s", esp_err_to_name(err));
        portENTER_CRITICAL(&s_rec_mux);
        s_rec_session = false;
        s_rec_stopping = false;
        s_rec_limit_reached = false;
        voice_message_record_reset(&s_rec);
        s_ogg_buf = NULL;
        portEXIT_CRITICAL(&s_rec_mux);
        free(buf);
        s_upload_failed = true;
        strlcpy(s_error, "无法开始录音", sizeof(s_error));
        notify_update();
        return;
    }
    ESP_LOGI(TAG, "recording started (max %u ms)", (unsigned)VOICE_MESSAGE_RECORD_MAX_MS);
    notify_update();
}

static void do_stop_recording(void)
{
    bool was_active = false;
    portENTER_CRITICAL(&s_rec_mux);
    if (s_rec_session && !s_rec_stopping &&
        s_rec.state == VOICE_MESSAGE_REC_RECORDING) {
        s_rec_stopping = true;
        was_active = true;
    }
    portEXIT_CRITICAL(&s_rec_mux);
    if (!was_active) return;

    const esp_err_t err = voice_audio_stop_listen();
    bool failed = false;
    size_t ogg_size = 0;
    portENTER_CRITICAL(&s_rec_mux);
    s_rec_session = false;
    s_rec_stopping = false;
    s_rec_limit_reached = false;
    const bool ogg_ok = err == ESP_OK && voice_message_ogg_finish(&s_ogg) && !s_ogg.failed;
    if (s_rec.state == VOICE_MESSAGE_REC_RECORDING) {
        voice_message_record_finish(&s_rec);
    }
    ogg_size = ogg_ok ? voice_message_ogg_size(&s_ogg) : 0u;
    failed = !ogg_ok || ogg_size == 0u;
    portEXIT_CRITICAL(&s_rec_mux);

    if (err != ESP_OK) {
        ESP_LOGW(TAG, "voice_audio_stop_listen returned %s", esp_err_to_name(err));
    }
    if (failed) {
        ESP_LOGW(TAG, "recording failed (ogg bytes=%u)", (unsigned)ogg_size);
        free(s_ogg_buf);
        s_ogg_buf = NULL;
        portENTER_CRITICAL(&s_rec_mux);
        voice_message_record_failed(&s_rec);
        portEXIT_CRITICAL(&s_rec_mux);
        s_uploading = false;
        s_upload_failed = true;
        strlcpy(s_error, "录音失败，请重试", sizeof(s_error));
        refresh_status();
        emit_event(VOICE_MESSAGE_EV_UPLOAD_DONE, s_error);
        emit_event(VOICE_MESSAGE_EV_UPDATE, NULL);
        return;
    }
    ESP_LOGI(TAG, "recording finished (ogg bytes=%u), uploading", (unsigned)ogg_size);
    (void)upload_recording();
}

static void do_retry_upload(void)
{
    bool retryable = false;
    portENTER_CRITICAL(&s_rec_mux);
    retryable = s_rec.state == VOICE_MESSAGE_REC_FAILED && s_ogg_buf != NULL;
    portEXIT_CRITICAL(&s_rec_mux);
    if (retryable) {
        (void)upload_recording();
        return;
    }
    /* No usable audio buffer (for example the microphone failed to start). */
    uint8_t *stale = NULL;
    portENTER_CRITICAL(&s_rec_mux);
    if (s_ogg_buf != NULL) {
        stale = s_ogg_buf;
        s_ogg_buf = NULL;
    }
    voice_message_record_reset(&s_rec);
    portEXIT_CRITICAL(&s_rec_mux);
    free(stale);
    s_upload_failed = false;
    s_error[0] = '\0';
    notify_update();
}

static void do_discard_recording(void)
{
    bool recording = false;
    portENTER_CRITICAL(&s_rec_mux);
    recording = s_rec_session;
    portEXIT_CRITICAL(&s_rec_mux);
    if (recording) {
        return;
    }
    uint8_t *stale = NULL;
    portENTER_CRITICAL(&s_rec_mux);
    if (s_ogg_buf != NULL) {
        stale = s_ogg_buf;
        s_ogg_buf = NULL;
    }
    voice_message_record_reset(&s_rec);
    portEXIT_CRITICAL(&s_rec_mux);
    free(stale);
    s_upload_failed = false;
    s_uploading = false;
    s_error[0] = '\0';
    notify_update();
}

static void process_commands(void)
{
    uint32_t cmds;
    taskENTER_CRITICAL(&s_cmd_mux);
    cmds = s_commands;
    s_commands = 0;
    const voice_message_rec_cmd_t rec_cmd = voice_message_record_command_resolve(
        (cmds & MSG_CMD_START_RECORD) != 0u, (cmds & MSG_CMD_STOP_RECORD) != 0u,
        &s_stop_requested);
    taskEXIT_CRITICAL(&s_cmd_mux);
    if (cmds == 0u) return;

    if (rec_cmd == VOICE_MESSAGE_REC_CMD_STOP) {
        do_stop_recording();
    } else if (rec_cmd == VOICE_MESSAGE_REC_CMD_START) {
        do_start_recording();
    }
    if (cmds & MSG_CMD_RETRY_UPLOAD) {
        do_retry_upload();
    }
    if (cmds & MSG_CMD_DISCARD_RECORD) {
        do_discard_recording();
    }
    if (cmds & MSG_CMD_REPLAY_LATEST) {
        voice_message_play_retry_reset(&s_play_retry);
        s_next_play_retry_ms = 0;
        s_replay_latest = true;
        s_next_poll_ms = 0;
    }
}

static void message_task(void *arg)
{
    (void)arg;
    for (;;) {
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(VOICE_MESSAGE_LOOP_MS));
        process_commands();

        bool limit = false;
        bool active = false;
        bool busy = false;
        portENTER_CRITICAL(&s_rec_mux);
        limit = s_rec_limit_reached;
        active = s_rec_session && !s_rec_stopping &&
                 s_rec.state == VOICE_MESSAGE_REC_RECORDING;
        busy = s_rec_session || s_rec.state == VOICE_MESSAGE_REC_UPLOADING;
        portEXIT_CRITICAL(&s_rec_mux);
        if (limit && active) {
            do_stop_recording();
            continue;
        }

        const int64_t now = now_ms();
        if (s_bound_notice && now >= s_bound_notice_until_ms) {
            s_bound_notice = false;
            notify_update();
        }
        if (!s_bound && s_bind_code[0] != '\0' && now >= s_bind_code_expire_ms) {
            s_bind_code[0] = '\0';
            s_qr_uri[0] = '\0';
            s_next_bind_code_ms = 0;
            notify_update();
        }
        if (busy || s_playing || s_uploading) {
            continue;
        }

        if (!voice_net_is_connected()) {
            s_was_online = false;
            continue;
        }
        if (!s_was_online) {
            s_was_online = true;
            s_next_poll_ms = 0;
            s_next_bind_poll_ms = 0;
            s_next_bind_code_ms = 0;
            s_next_retry_ms = 0;
            s_next_read_retry_ms = 0;
        }

        if (!s_registered) {
            if (now >= s_next_retry_ms) {
                do_register();
            }
            if (!s_registered) continue;
        }

        if (s_bound) {
            if (now >= s_next_bind_poll_ms) {
                do_poll_bind_status();
                if (!s_bound) continue;
            }
        } else {
            if (s_bind_code[0] == '\0' || now >= s_bind_code_expire_ms) {
                if (now >= s_next_bind_code_ms) {
                    do_request_bind_code();
                }
            }
            if (s_bound) {
                /* Bound during bind-code request or poll; fall through to message poll. */
            } else {
                if (now >= s_next_bind_poll_ms) {
                    do_poll_bind_status();
                }
                continue;
            }
        }

        if (voice_message_queue_has_pending_read(&s_queue) &&
            now >= s_next_read_retry_ms) {
            do_confirm_pending_read();
        }
        if (now >= s_next_poll_ms) {
            do_poll_messages();
            s_next_poll_ms = now_ms() + VOICE_MESSAGE_POLL_PERIOD_MS;
        }
        if (!s_registered) continue;

        if (!s_idle || s_upload_failed || s_playing || s_rec_session) {
            continue;
        }
        if (now < s_next_play_retry_ms) continue;
        const uint32_t rate = voice_audio_get_playback_rate();
        if (rate == 0u) {
            if (now >= s_next_remind_ms) {
                s_next_remind_ms = now + VOICE_MESSAGE_REMIND_PERIOD_MS;
                notify_update();
            }
            continue;
        }
        const voice_message_item_t *pick = NULL;
        if (s_replay_latest) {
            pick = voice_message_queue_latest_unread(&s_queue);
            s_replay_latest = false;
        } else {
            pick = voice_message_queue_oldest_unread(&s_queue);
        }
        if (pick != NULL) {
            const int32_t id = pick->id;
            do_play_message(id);
        }
    }
}

esp_err_t voice_message_init(const voice_message_config_t *cfg)
{
    if (s_initialized) return ESP_OK;
    memset(&s_cfg, 0, sizeof(s_cfg));
    if (cfg != NULL) s_cfg = *cfg;
    s_status_mutex = xSemaphoreCreateMutex();
    if (s_status_mutex == NULL) return ESP_ERR_NO_MEM;
    voice_message_queue_init(&s_queue);
    voice_message_record_init(&s_rec);
    s_commands = 0;
    s_playing = false;
    s_playing_id = 0;
    s_uploading = false;
    s_upload_failed = false;
    s_error[0] = '\0';
    s_bound_notice = false;
    s_bind_code[0] = '\0';
    s_qr_uri[0] = '\0';
    s_bind_code_expire_ms = 0;
    s_was_online = false;
    s_idle = false;
    s_replay_latest = false;
    voice_message_play_retry_reset(&s_play_retry);
    s_next_poll_ms = 0;
    s_next_bind_poll_ms = 0;
    s_next_bind_code_ms = 0;
    s_next_retry_ms = 0;
    s_next_read_retry_ms = 0;
    s_next_play_retry_ms = 0;
    s_next_remind_ms = 0;
    s_stop_requested = false;
    s_rec_session = false;
    s_rec_stopping = false;
    s_rec_limit_reached = false;
    s_ogg_buf = NULL;
    nvs_load_identity();
    s_initialized = true;
    refresh_status();
    const BaseType_t created = xTaskCreate(message_task, "voice_msg",
                                           VOICE_MESSAGE_TASK_STACK, NULL,
                                           VOICE_MESSAGE_TASK_PRIORITY, &s_task);
    if (created != pdPASS) {
        s_initialized = false;
        s_task = NULL;
        vSemaphoreDelete(s_status_mutex);
        s_status_mutex = NULL;
        return ESP_ERR_NO_MEM;
    }
    ESP_LOGI(TAG, "parent message worker started (HTTP polling, stack %u, heap free %lu)",
             (unsigned)VOICE_MESSAGE_TASK_STACK,
             (unsigned long)esp_get_free_heap_size());
    return ESP_OK;
}

void voice_message_set_wifi_connected(bool connected)
{
    if (!s_initialized) return;
    s_wifi_connected = connected;
    if (connected) {
        s_next_poll_ms = 0;
        s_next_bind_poll_ms = 0;
        s_next_bind_code_ms = 0;
        s_next_retry_ms = 0;
        if (s_task != NULL) xTaskNotifyGive(s_task);
    }
    refresh_status();
}

void voice_message_set_idle(bool idle)
{
    if (!s_initialized) return;
    s_idle = idle;
    if (idle && s_task != NULL) {
        xTaskNotifyGive(s_task);
    }
}

bool voice_message_get_status(voice_message_status_t *out)
{
    if (out == NULL) return false;
    memset(out, 0, sizeof(*out));
    if (!s_initialized || s_status_mutex == NULL) return false;
    xSemaphoreTake(s_status_mutex, portMAX_DELAY);
    *out = s_status;
    xSemaphoreGive(s_status_mutex);
    portENTER_CRITICAL(&s_rec_mux);
    out->recording = s_rec_session && s_rec.state == VOICE_MESSAGE_REC_RECORDING &&
                     !s_rec_stopping;
    out->recording_ms = voice_message_record_elapsed_ms(&s_rec);
    portEXIT_CRITICAL(&s_rec_mux);
    return true;
}

bool voice_message_has_unread(void)
{
    if (!s_initialized || s_status_mutex == NULL) return false;
    xSemaphoreTake(s_status_mutex, portMAX_DELAY);
    const bool unread = s_status.unread_count > 0 && s_status.queued_count > 0;
    xSemaphoreGive(s_status_mutex);
    return unread;
}

bool voice_message_recording_active(void)
{
    if (!s_initialized) return false;
    bool active = false;
    portENTER_CRITICAL(&s_rec_mux);
    active = s_rec_session && s_rec.state == VOICE_MESSAGE_REC_RECORDING &&
             !s_rec_stopping;
    portEXIT_CRITICAL(&s_rec_mux);
    return active;
}

uint32_t voice_message_recording_elapsed_ms(void)
{
    if (!s_initialized) return 0u;
    uint32_t elapsed = 0;
    portENTER_CRITICAL(&s_rec_mux);
    elapsed = voice_message_record_elapsed_ms(&s_rec);
    portEXIT_CRITICAL(&s_rec_mux);
    return elapsed;
}

esp_err_t voice_message_start_recording(void)
{
    if (!s_initialized) return ESP_ERR_INVALID_STATE;
    taskENTER_CRITICAL(&s_cmd_mux);
    s_commands |= MSG_CMD_START_RECORD;
    taskEXIT_CRITICAL(&s_cmd_mux);
    if (s_task != NULL) xTaskNotifyGive(s_task);
    return ESP_OK;
}

void voice_message_stop_recording(void)
{
    if (!s_initialized) return;
    taskENTER_CRITICAL(&s_cmd_mux);
    s_stop_requested = true;
    s_commands |= MSG_CMD_STOP_RECORD;
    taskEXIT_CRITICAL(&s_cmd_mux);
    if (s_task != NULL) xTaskNotifyGive(s_task);
}

void voice_message_retry_upload(void)
{
    if (!s_initialized) return;
    submit_command(MSG_CMD_RETRY_UPLOAD);
}

void voice_message_discard_recording(void)
{
    if (!s_initialized) return;
    submit_command(MSG_CMD_DISCARD_RECORD);
}

void voice_message_replay_latest(void)
{
    if (!s_initialized) return;
    submit_command(MSG_CMD_REPLAY_LATEST);
}

bool voice_message_capture_opus(const uint8_t *data, size_t len, uint32_t timestamp_ms)
{
    (void)timestamp_ms;
    if (!s_initialized) return false;
    bool swallowed = false;
    bool add_ogg = false;
    portENTER_CRITICAL(&s_rec_mux);
    swallowed = s_rec_session;
    if (s_rec_session && !s_rec_stopping &&
        s_rec.state == VOICE_MESSAGE_REC_RECORDING && s_ogg_buf != NULL &&
        data != NULL && len > 0u) {
        if (!voice_message_record_add_frame(&s_rec, len)) {
            s_rec_limit_reached = true;
        } else {
            add_ogg = true;
            if (voice_message_record_should_auto_stop(&s_rec)) {
                s_rec_limit_reached = true;
            }
        }
    }
    portEXIT_CRITICAL(&s_rec_mux);
    if (add_ogg && !voice_message_ogg_add_frame(&s_ogg, data, len)) {
        portENTER_CRITICAL(&s_rec_mux);
        s_ogg.failed = true;
        s_rec_limit_reached = true;
        portEXIT_CRITICAL(&s_rec_mux);
    }
    return swallowed;
}

uint32_t voice_message_get_stack_hwm(void)
{
    if (s_task == NULL) return 0u;
    return (uint32_t)uxTaskGetStackHighWaterMark(s_task);
}
