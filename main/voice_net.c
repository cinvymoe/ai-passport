#include "voice_net.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "nvs.h"
#include "voice_net_parse.h"
#include "voice_provisioning.h"

static const char *TAG = "voice_net";

#define VOICE_NET_NVS_NS "voice_net"
#define VOICE_NET_KEY_SSID "ssid"
#define VOICE_NET_KEY_PASS "pass"

#define VOICE_NET_TASK_STACK 6144
#define VOICE_NET_TASK_PRIO 4
#define VOICE_NET_QUEUE_DEPTH 16
#define VOICE_NET_STA_MAX_ATTEMPTS 3
#define VOICE_NET_STA_RETRY_MS 2500
#define VOICE_NET_STA_BACKOFF_MS 10000
#define VOICE_NET_STA_RECONNECT_MS 3000
#define VOICE_NET_STA_TIMEOUT_MS 12000
#define VOICE_NET_SAVED_DELAY_MS 500

typedef enum {
    NET_MSG_START = 0,
    NET_MSG_START_PROV,
    NET_MSG_STOP_PROV,
    NET_MSG_CLEAR_CREDS,
    NET_MSG_PROV_SAVED,
    NET_MSG_WIFI_DISCONNECTED,
    NET_MSG_GOT_IP,
} net_msg_type_t;

typedef struct {
    uint8_t type;
    uint8_t reserved[3];
    uint32_t value;
} net_msg_t;

typedef enum {
    STA_IDLE = 0,
    STA_CONNECTING,
    STA_CONNECTED,
} sta_state_t;

static bool s_inited;
static voice_net_config_t s_cfg;
static esp_netif_t *s_sta_netif;
static bool s_wifi_initialized;
static bool s_wifi_started;
static QueueHandle_t s_queue;
static TaskHandle_t s_task;
static SemaphoreHandle_t s_lock;
static esp_event_handler_instance_t s_wifi_ev_inst;
static esp_event_handler_instance_t s_ip_ev_inst;

static volatile bool s_has_credentials;
static volatile bool s_connected;
static char s_ip[16];

static char s_cred_ssid[VOICE_NET_SSID_MAX + 1];
static char s_cred_pass[VOICE_NET_PASS_MAX + 1];
static char s_pending_ssid[VOICE_NET_SSID_MAX + 1];
static char s_pending_pass[VOICE_NET_PASS_MAX + 1];
static bool s_pending_save;

static bool s_prov_active;
static bool s_prov_saved_pending;
static int64_t s_prov_saved_at_us;

static sta_state_t s_sta_state;
static int s_attempt;
static int64_t s_retry_at_us;
static int64_t s_deadline_us;
static bool s_attempt_timed_out;
static uint32_t s_last_disconnect_reason;

static size_t bounded_strlen(const char *s, size_t cap)
{
    const char *end = (const char *)memchr(s, '\0', cap);
    return end != NULL ? (size_t)(end - s) : cap;
}

static void emit_event(voice_net_event_t ev, const char *detail)
{
    voice_net_event_cb_t cb = s_cfg.on_event;
    if (cb != NULL) {
        cb(ev, detail, s_cfg.ctx);
    }
}

static void set_connected(bool connected, uint32_t ip_addr)
{
    if (s_lock != NULL) {
        (void)xSemaphoreTake(s_lock, portMAX_DELAY);
    }
    s_connected = connected;
    if (connected) {
        esp_ip4_addr_t ip = { .addr = ip_addr };
        snprintf(s_ip, sizeof(s_ip), IPSTR, IP2STR(&ip));
    } else {
        s_ip[0] = '\0';
    }
    if (s_lock != NULL) {
        (void)xSemaphoreGive(s_lock);
    }
}

/* ------------------------------------------------------------------------- */
/* NVS credentials                                                           */
/* ------------------------------------------------------------------------- */

static bool load_credentials(void)
{
    nvs_handle_t h;
    esp_err_t err = nvs_open(VOICE_NET_NVS_NS, NVS_READONLY, &h);
    if (err != ESP_OK) {
        return false;
    }

    char ssid[VOICE_NET_SSID_MAX + 1];
    char pass[VOICE_NET_PASS_MAX + 1];
    memset(ssid, 0, sizeof(ssid));
    memset(pass, 0, sizeof(pass));

    size_t ssid_len = sizeof(ssid);
    err = nvs_get_str(h, VOICE_NET_KEY_SSID, ssid, &ssid_len);
    if (err != ESP_OK) {
        nvs_close(h);
        return false;
    }
    size_t pass_len = sizeof(pass);
    err = nvs_get_str(h, VOICE_NET_KEY_PASS, pass, &pass_len);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        pass[0] = '\0';
        err = ESP_OK;
    }
    nvs_close(h);
    if (err != ESP_OK) {
        return false;
    }

    size_t sl = bounded_strlen(ssid, sizeof(ssid));
    size_t pl = bounded_strlen(pass, sizeof(pass));
    if (sl >= sizeof(ssid) || pl >= sizeof(pass)) {
        return false;
    }
    if (voice_net_validate_credentials(ssid, sl, pass, pl) != NULL) {
        return false;
    }

    memcpy(s_cred_ssid, ssid, sl + 1);
    memcpy(s_cred_pass, pass, pl + 1);
    return true;
}

static esp_err_t nvs_save_credentials(const char *ssid, const char *password, void *ctx)
{
    (void)ctx;
    if (ssid == NULL || password == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    size_t sl = bounded_strlen(ssid, VOICE_NET_SSID_MAX + 1);
    size_t pl = bounded_strlen(password, VOICE_NET_PASS_MAX + 1);
    if (sl > VOICE_NET_SSID_MAX || pl > VOICE_NET_PASS_MAX) {
        return ESP_ERR_INVALID_ARG;
    }
    if (voice_net_validate_credentials(ssid, sl, password, pl) != NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    nvs_handle_t h;
    esp_err_t err = nvs_open(VOICE_NET_NVS_NS, NVS_READWRITE, &h);
    if (err != ESP_OK) {
        return err;
    }
    err = nvs_set_str(h, VOICE_NET_KEY_SSID, ssid);
    if (err == ESP_OK) {
        err = nvs_set_str(h, VOICE_NET_KEY_PASS, password);
    }
    if (err == ESP_OK) {
        err = nvs_commit(h);
    }
    nvs_close(h);
    return err;
}

static esp_err_t nvs_erase_credentials(void)
{
    nvs_handle_t h;
    esp_err_t err = nvs_open(VOICE_NET_NVS_NS, NVS_READWRITE, &h);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        return ESP_OK;
    }
    if (err != ESP_OK) {
        return err;
    }
    esp_err_t e = nvs_erase_key(h, VOICE_NET_KEY_SSID);
    if (e != ESP_OK && e != ESP_ERR_NVS_NOT_FOUND) {
        err = e;
    } else {
        err = ESP_OK;
    }
    if (err == ESP_OK) {
        e = nvs_erase_key(h, VOICE_NET_KEY_PASS);
        if (e != ESP_OK && e != ESP_ERR_NVS_NOT_FOUND) {
            err = e;
        }
    }
    if (err == ESP_OK) {
        err = nvs_commit(h);
    }
    nvs_close(h);
    return err;
}

static bool adopt_pending_credentials(void)
{
    if (!s_pending_save) {
        return false;
    }
    size_t sl = bounded_strlen(s_pending_ssid, sizeof(s_pending_ssid));
    size_t pl = bounded_strlen(s_pending_pass, sizeof(s_pending_pass));
    if (sl == 0 || sl >= sizeof(s_cred_ssid) || pl >= sizeof(s_cred_pass)) {
        return false;
    }
    memcpy(s_cred_ssid, s_pending_ssid, sl + 1);
    memcpy(s_cred_pass, s_pending_pass, pl + 1);
    s_has_credentials = true;
    return true;
}

static void emit_disconnect_failure(const char *prefix)
{
    char detail[48];
    snprintf(detail, sizeof(detail), "%s:reason=%u", prefix,
             (unsigned)s_last_disconnect_reason);
    emit_event(VOICE_NET_EV_DISCONNECTED, detail);
}

/* ------------------------------------------------------------------------- */
/* Wi-Fi event bridge (non-blocking, event loop task)                        */
/* ------------------------------------------------------------------------- */

static void wifi_event_handler(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    net_msg_t msg;
    memset(&msg, 0, sizeof(msg));
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        const wifi_event_sta_disconnected_t *ev = (const wifi_event_sta_disconnected_t *)data;
        msg.type = NET_MSG_WIFI_DISCONNECTED;
        msg.value = ev != NULL ? (uint32_t)ev->reason : 0;
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        const ip_event_got_ip_t *ev = (const ip_event_got_ip_t *)data;
        msg.type = NET_MSG_GOT_IP;
        msg.value = ev != NULL ? ev->ip_info.ip.addr : 0;
    } else {
        return;
    }
    if (s_queue != NULL) {
        (void)xQueueSend(s_queue, &msg, 0);
    }
}

/* ------------------------------------------------------------------------- */
/* STA connection state machine (worker task only)                           */
/* ------------------------------------------------------------------------- */

static void sta_attempt_failed(void)
{
    s_deadline_us = 0;
    if (s_attempt >= VOICE_NET_STA_MAX_ATTEMPTS) {
        int failed_attempts = s_attempt;
        s_retry_at_us = esp_timer_get_time() +
                        (int64_t)VOICE_NET_STA_BACKOFF_MS * 1000;
        s_attempt = 0;
        s_attempt_timed_out = false;
        set_connected(false, 0);
        ESP_LOGW(TAG,
                 "STA connect failed after %d attempts (last reason %u); "
                 "keeping credentials, retrying in %d ms",
                 failed_attempts, (unsigned)s_last_disconnect_reason,
                 VOICE_NET_STA_BACKOFF_MS);
        emit_disconnect_failure("connect_failed");
    } else {
        s_retry_at_us = esp_timer_get_time() + (int64_t)VOICE_NET_STA_RETRY_MS * 1000;
        ESP_LOGW(TAG, "STA attempt %d/%d failed (reason %u); retrying in %d ms",
                 s_attempt, VOICE_NET_STA_MAX_ATTEMPTS,
                 (unsigned)s_last_disconnect_reason, VOICE_NET_STA_RETRY_MS);
    }
}

static void sta_start_attempt(void)
{
    s_attempt++;
    s_attempt_timed_out = false;
    s_retry_at_us = 0;
    s_last_disconnect_reason = 0;

    wifi_config_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    size_t sl = strlen(s_cred_ssid);
    size_t pl = strlen(s_cred_pass);
    memcpy(cfg.sta.ssid, s_cred_ssid, sl);
    memcpy(cfg.sta.password, s_cred_pass, pl);
    cfg.sta.threshold.authmode = WIFI_AUTH_OPEN;
    cfg.sta.scan_method = WIFI_ALL_CHANNEL_SCAN;
    cfg.sta.sort_method = WIFI_CONNECT_AP_BY_SIGNAL;
    cfg.sta.pmf_cfg.capable = true;
    cfg.sta.pmf_cfg.required = false;

    esp_err_t err;
    if (!s_wifi_started) {
        err = esp_wifi_set_mode(WIFI_MODE_STA);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "wifi mode STA failed: %s", esp_err_to_name(err));
            sta_attempt_failed();
            return;
        }
        err = esp_wifi_set_config(WIFI_IF_STA, &cfg);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "wifi config failed: %s", esp_err_to_name(err));
            sta_attempt_failed();
            return;
        }
        err = esp_wifi_start();
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "wifi start failed: %s", esp_err_to_name(err));
            sta_attempt_failed();
            return;
        }
        s_wifi_started = true;
    } else {
        err = esp_wifi_set_config(WIFI_IF_STA, &cfg);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "wifi config failed: %s", esp_err_to_name(err));
            sta_attempt_failed();
            return;
        }
    }

    err = esp_wifi_connect();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "wifi connect failed: %s", esp_err_to_name(err));
        sta_attempt_failed();
        return;
    }
    s_deadline_us = esp_timer_get_time() + (int64_t)VOICE_NET_STA_TIMEOUT_MS * 1000;
    ESP_LOGI(TAG, "STA attempt %d/%d started", s_attempt, VOICE_NET_STA_MAX_ATTEMPTS);
}

static void sta_begin(void)
{
    s_attempt = 0;
    s_retry_at_us = 0;
    s_deadline_us = 0;
    s_attempt_timed_out = false;
    s_last_disconnect_reason = 0;
    s_sta_state = STA_CONNECTING;
    set_connected(false, 0);
    emit_event(VOICE_NET_EV_CONNECTING, "connecting");
    sta_start_attempt();
}

static void handle_sta_disconnected(uint32_t reason)
{
    s_last_disconnect_reason = reason;
    if (s_sta_state == STA_CONNECTING) {
        if (s_attempt_timed_out) {
            s_attempt_timed_out = false;
            return;
        }
        if (s_retry_at_us > 0) {
            /* Already waiting for the next retry; ignore stale events. */
            return;
        }
        ESP_LOGW(TAG, "STA disconnected while connecting (attempt %d, reason %u)",
                 s_attempt, (unsigned)reason);
        sta_attempt_failed();
    } else if (s_sta_state == STA_CONNECTED) {
        ESP_LOGW(TAG,
                 "STA disconnected (reason %u); keeping credentials, "
                 "reconnecting in %d ms",
                 (unsigned)reason, VOICE_NET_STA_RECONNECT_MS);
        s_sta_state = STA_CONNECTING;
        s_attempt = 0;
        s_retry_at_us = esp_timer_get_time() +
                        (int64_t)VOICE_NET_STA_RECONNECT_MS * 1000;
        s_deadline_us = 0;
        s_attempt_timed_out = false;
        set_connected(false, 0);
        emit_disconnect_failure("disconnected");
    }
}

static void handle_got_ip(uint32_t ip_addr)
{
    if (s_sta_state != STA_CONNECTING && s_sta_state != STA_CONNECTED) {
        return;
    }
    bool was_connected = s_connected;
    s_attempt = 0;
    s_retry_at_us = 0;
    s_deadline_us = 0;
    s_attempt_timed_out = false;
    s_last_disconnect_reason = 0;
    s_sta_state = STA_CONNECTED;
    set_connected(true, ip_addr);
    if (s_pending_save) {
        esp_err_t err = nvs_save_credentials(s_cred_ssid, s_cred_pass, NULL);
        if (err == ESP_OK) {
            ESP_LOGI(TAG, "credentials saved after STA connection");
        } else {
            ESP_LOGE(TAG, "save credentials after connect failed: %s",
                     esp_err_to_name(err));
        }
        memset(s_pending_ssid, 0, sizeof(s_pending_ssid));
        memset(s_pending_pass, 0, sizeof(s_pending_pass));
        s_pending_save = false;
    }
    if (!was_connected) {
        ESP_LOGI(TAG, "STA connected");
        emit_event(VOICE_NET_EV_CONNECTED, s_ip);
    }
}

/* ------------------------------------------------------------------------- */
/* Provisioning orchestration (worker task only)                             */
/* ------------------------------------------------------------------------- */

static esp_err_t prov_save_cb(const char *ssid, const char *password, void *ctx)
{
    (void)ctx;
    if (ssid == NULL || password == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    size_t sl = bounded_strlen(ssid, VOICE_NET_SSID_MAX + 1);
    size_t pl = bounded_strlen(password, VOICE_NET_PASS_MAX + 1);
    if (sl == 0 || sl > VOICE_NET_SSID_MAX || pl > VOICE_NET_PASS_MAX) {
        return ESP_ERR_INVALID_ARG;
    }
    if (voice_net_validate_credentials(ssid, sl, password, pl) != NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    memset(s_pending_ssid, 0, sizeof(s_pending_ssid));
    memset(s_pending_pass, 0, sizeof(s_pending_pass));
    memcpy(s_pending_ssid, ssid, sl);
    memcpy(s_pending_pass, password, pl);
    s_pending_save = true;
    ESP_LOGI(TAG, "credentials staged (ssid_len=%u pass_len=%u)",
             (unsigned)sl, (unsigned)pl);
    return ESP_OK;
}

static void prov_saved_cb(void *ctx)
{
    (void)ctx;
    if (s_queue == NULL) {
        return;
    }
    net_msg_t msg;
    memset(&msg, 0, sizeof(msg));
    msg.type = NET_MSG_PROV_SAVED;
    (void)xQueueSend(s_queue, &msg, 0);
}

static void stop_sta_for_prov(void)
{
    s_sta_state = STA_IDLE;
    s_retry_at_us = 0;
    s_deadline_us = 0;
    s_attempt = 0;
    s_attempt_timed_out = false;
    set_connected(false, 0);
    if (s_wifi_started) {
        (void)esp_wifi_disconnect();
        (void)esp_wifi_stop();
        s_wifi_started = false;
    }
}

static void start_provisioning_now(bool connect_failed)
{
    if (s_prov_active) {
        return;
    }
    stop_sta_for_prov();

    voice_provisioning_config_t pcfg;
    memset(&pcfg, 0, sizeof(pcfg));
    memcpy(pcfg.ap_ssid, s_cfg.ap_ssid, sizeof(pcfg.ap_ssid));
    memcpy(pcfg.ap_password, s_cfg.ap_password, sizeof(pcfg.ap_password));
    memcpy(pcfg.ap_url, s_cfg.ap_url, sizeof(pcfg.ap_url));
    pcfg.connect_failed = connect_failed;
    pcfg.save_cb = prov_save_cb;
    pcfg.saved_cb = prov_saved_cb;
    pcfg.ctx = NULL;

    esp_err_t err = voice_provisioning_start(&pcfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "provisioning start failed: %s", esp_err_to_name(err));
        emit_event(VOICE_NET_EV_ERROR, "provisioning_start_failed");
        return;
    }
    s_wifi_started = true;
    s_prov_active = true;
    s_prov_saved_pending = false;
    ESP_LOGI(TAG, "provisioning started (connect_failed=%d)", connect_failed ? 1 : 0);
    emit_event(VOICE_NET_EV_PROVISIONING_STARTED, s_cfg.ap_ssid);
}

static void finish_provisioning_saved(void)
{
    s_prov_saved_pending = false;
    s_prov_saved_at_us = 0;
    if (!s_prov_active) {
        return;
    }
    (void)voice_provisioning_stop();
    s_prov_active = false;
    s_wifi_started = false;

    bool loaded = adopt_pending_credentials();
    if (!loaded) {
        loaded = load_credentials();
        s_has_credentials = loaded;
    }
    if (!loaded) {
        ESP_LOGE(TAG, "credentials load failed after save");
        s_last_disconnect_reason = 0;
        emit_disconnect_failure("connect_failed");
        return;
    }
    emit_event(VOICE_NET_EV_PROVISIONING_SAVED, "saved");
    ESP_LOGI(TAG, "provisioning saved; starting STA");
    sta_begin();
}

static void handle_start(void)
{
    if (s_prov_active || s_prov_saved_pending) {
        return;
    }
    if (s_sta_state == STA_CONNECTED) {
        return;
    }
    if (!s_has_credentials) {
        ESP_LOGW(TAG, "connect requested without credentials; waiting for provisioning");
        return;
    }
    if (s_sta_state == STA_CONNECTING) {
        if (s_retry_at_us <= 0) {
            return;
        }
        ESP_LOGI(TAG, "retry requested; starting STA now (pending retry cancelled)");
        s_attempt = 0;
        s_retry_at_us = 0;
        sta_start_attempt();
        return;
    }
    sta_begin();
}

static void handle_start_prov(bool connect_failed)
{
    if (s_prov_active) {
        return;
    }
    s_prov_saved_pending = false;
    s_prov_saved_at_us = 0;
    if (s_sta_state != STA_IDLE) {
        stop_sta_for_prov();
    }
    start_provisioning_now(connect_failed);
}

static void handle_stop_prov(void)
{
    s_prov_saved_pending = false;
    s_prov_saved_at_us = 0;
    if (s_prov_active) {
        (void)voice_provisioning_stop();
        s_prov_active = false;
        s_wifi_started = false;
        if (s_pending_save) {
            if (!adopt_pending_credentials()) {
                ESP_LOGW(TAG, "pending credentials could not be adopted");
            }
        } else if (s_sta_state == STA_IDLE) {
            /* A save may have completed just before the stop request. */
            s_has_credentials = load_credentials();
        }
        ESP_LOGI(TAG, "provisioning stopped");
    }
}

static void handle_clear_creds(void)
{
    bool was_active = (s_sta_state != STA_IDLE) || s_prov_active;
    s_prov_saved_pending = false;
    s_prov_saved_at_us = 0;
    if (s_prov_active) {
        (void)voice_provisioning_stop();
        s_prov_active = false;
        s_wifi_started = false;
    }
    if (s_sta_state != STA_IDLE) {
        s_sta_state = STA_IDLE;
        s_retry_at_us = 0;
        s_deadline_us = 0;
        s_attempt = 0;
        s_attempt_timed_out = false;
        if (s_wifi_started) {
            (void)esp_wifi_disconnect();
        }
    }
    set_connected(false, 0);

    esp_err_t err = nvs_erase_credentials();
    memset(s_cred_ssid, 0, sizeof(s_cred_ssid));
    memset(s_cred_pass, 0, sizeof(s_cred_pass));
    memset(s_pending_ssid, 0, sizeof(s_pending_ssid));
    memset(s_pending_pass, 0, sizeof(s_pending_pass));
    s_pending_save = false;
    s_has_credentials = false;
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "clear credentials failed: %s", esp_err_to_name(err));
        emit_event(VOICE_NET_EV_ERROR, "nvs_clear_failed");
    }
    if (was_active) {
        emit_event(VOICE_NET_EV_DISCONNECTED, "cleared");
    }
}

static void handle_msg(const net_msg_t *msg)
{
    switch ((net_msg_type_t)msg->type) {
    case NET_MSG_START:
        handle_start();
        break;
    case NET_MSG_START_PROV:
        handle_start_prov(msg->value != 0);
        break;
    case NET_MSG_STOP_PROV:
        handle_stop_prov();
        break;
    case NET_MSG_CLEAR_CREDS:
        handle_clear_creds();
        break;
    case NET_MSG_PROV_SAVED:
        if (s_prov_active) {
            s_prov_saved_pending = true;
            s_prov_saved_at_us = esp_timer_get_time() +
                                 (int64_t)VOICE_NET_SAVED_DELAY_MS * 1000;
        }
        break;
    case NET_MSG_WIFI_DISCONNECTED:
        handle_sta_disconnected(msg->value);
        break;
    case NET_MSG_GOT_IP:
        handle_got_ip(msg->value);
        break;
    default:
        break;
    }
}

static void handle_timers(int64_t now_us)
{
    if (s_prov_saved_pending && now_us >= s_prov_saved_at_us) {
        finish_provisioning_saved();
    }
    if (s_sta_state == STA_CONNECTING) {
        if (s_retry_at_us > 0 && now_us >= s_retry_at_us) {
            sta_start_attempt();
        } else if (s_deadline_us > 0 && now_us >= s_deadline_us) {
            s_deadline_us = 0;
            (void)esp_wifi_disconnect();
            s_attempt_timed_out = true;
            sta_attempt_failed();
        }
    }
}

static TickType_t compute_wait_ticks(int64_t now_us)
{
    int64_t next_us = INT64_MAX;
    if (s_sta_state == STA_CONNECTING) {
        if (s_retry_at_us > 0 && s_retry_at_us < next_us) {
            next_us = s_retry_at_us;
        }
        if (s_deadline_us > 0 && s_deadline_us < next_us) {
            next_us = s_deadline_us;
        }
    }
    if (s_prov_saved_pending && s_prov_saved_at_us < next_us) {
        next_us = s_prov_saved_at_us;
    }
    if (next_us == INT64_MAX) {
        return portMAX_DELAY;
    }
    int64_t diff_us = next_us - now_us;
    if (diff_us <= 0) {
        return 0;
    }
    int64_t diff_ms = (diff_us + 999) / 1000;
    if (diff_ms > 60000) {
        diff_ms = 60000;
    }
    TickType_t ticks = pdMS_TO_TICKS((uint32_t)diff_ms);
    return ticks == 0 ? 1 : ticks;
}

static void net_task(void *arg)
{
    (void)arg;
    for (;;) {
        int64_t now = esp_timer_get_time();
        handle_timers(now);
        now = esp_timer_get_time();
        TickType_t wait = compute_wait_ticks(now);
        net_msg_t msg;
        if (xQueueReceive(s_queue, &msg, wait) == pdTRUE) {
            handle_msg(&msg);
        }
    }
}

/* ------------------------------------------------------------------------- */
/* Public API                                                                */
/* ------------------------------------------------------------------------- */

esp_err_t voice_net_init(const voice_net_config_t *cfg)
{
    if (cfg == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (s_inited) {
        return ESP_OK;
    }

    size_t ap_ssid_len = bounded_strlen(cfg->ap_ssid, sizeof(cfg->ap_ssid));
    size_t ap_pass_len = bounded_strlen(cfg->ap_password, sizeof(cfg->ap_password));
    size_t ap_url_len = bounded_strlen(cfg->ap_url, sizeof(cfg->ap_url));
    if (ap_ssid_len == 0 || ap_ssid_len >= sizeof(cfg->ap_ssid)) {
        return ESP_ERR_INVALID_ARG;
    }
    if (ap_pass_len != 0 && (ap_pass_len < 8 || ap_pass_len >= sizeof(cfg->ap_password))) {
        return ESP_ERR_INVALID_ARG;
    }
    if (ap_url_len == 0 || ap_url_len >= sizeof(cfg->ap_url)) {
        return ESP_ERR_INVALID_ARG;
    }

    esp_err_t err = esp_netif_init();
    if (err != ESP_OK) {
        return err;
    }
    err = esp_event_loop_create_default();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        return err;
    }

    s_sta_netif = esp_netif_create_default_wifi_sta();
    if (s_sta_netif == NULL) {
        return ESP_ERR_NO_MEM;
    }

    wifi_init_config_t wcfg = WIFI_INIT_CONFIG_DEFAULT();
    err = esp_wifi_init(&wcfg);
    if (err != ESP_OK) {
        esp_netif_destroy_default_wifi(s_sta_netif);
        s_sta_netif = NULL;
        return err;
    }
    s_wifi_initialized = true;

    err = esp_wifi_set_storage(WIFI_STORAGE_RAM);
    if (err == ESP_OK) {
        err = esp_wifi_set_mode(WIFI_MODE_STA);
    }
    if (err == ESP_OK) {
        err = esp_event_handler_instance_register(WIFI_EVENT,
                                                  WIFI_EVENT_STA_DISCONNECTED,
                                                  wifi_event_handler, NULL,
                                                  &s_wifi_ev_inst);
    }
    if (err == ESP_OK) {
        err = esp_event_handler_instance_register(IP_EVENT,
                                                  IP_EVENT_STA_GOT_IP,
                                                  wifi_event_handler, NULL,
                                                  &s_ip_ev_inst);
    }
    if (err != ESP_OK) {
        goto fail;
    }

    s_lock = xSemaphoreCreateMutex();
    s_queue = xQueueCreate(VOICE_NET_QUEUE_DEPTH, sizeof(net_msg_t));
    if (s_lock == NULL || s_queue == NULL) {
        err = ESP_ERR_NO_MEM;
        goto fail;
    }

    bool loaded = load_credentials();
    s_has_credentials = loaded;
    s_connected = false;
    s_ip[0] = '\0';

    memset(&s_cfg, 0, sizeof(s_cfg));
    s_cfg.on_event = cfg->on_event;
    s_cfg.ctx = cfg->ctx;
    memcpy(s_cfg.ap_ssid, cfg->ap_ssid, ap_ssid_len);
    memcpy(s_cfg.ap_password, cfg->ap_password, ap_pass_len);
    memcpy(s_cfg.ap_url, cfg->ap_url, ap_url_len);

    if (xTaskCreate(net_task, "voice_net", VOICE_NET_TASK_STACK, NULL,
                    VOICE_NET_TASK_PRIO, &s_task) != pdPASS) {
        err = ESP_ERR_NO_MEM;
        goto fail;
    }

    s_inited = true;
    return ESP_OK;

fail:
    if (s_ip_ev_inst != NULL) {
        (void)esp_event_handler_instance_unregister(IP_EVENT, IP_EVENT_STA_GOT_IP, s_ip_ev_inst);
        s_ip_ev_inst = NULL;
    }
    if (s_wifi_ev_inst != NULL) {
        (void)esp_event_handler_instance_unregister(WIFI_EVENT, WIFI_EVENT_STA_DISCONNECTED,
                                                    s_wifi_ev_inst);
        s_wifi_ev_inst = NULL;
    }
    if (s_queue != NULL) {
        vQueueDelete(s_queue);
        s_queue = NULL;
    }
    if (s_lock != NULL) {
        vSemaphoreDelete(s_lock);
        s_lock = NULL;
    }
    if (s_wifi_initialized) {
        (void)esp_wifi_deinit();
        s_wifi_initialized = false;
    }
    if (s_sta_netif != NULL) {
        esp_netif_destroy_default_wifi(s_sta_netif);
        s_sta_netif = NULL;
    }
    return err;
}

static esp_err_t send_msg(net_msg_type_t type, uint32_t value)
{
    if (!s_inited || s_queue == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    net_msg_t msg;
    memset(&msg, 0, sizeof(msg));
    msg.type = (uint8_t)type;
    msg.value = value;
    return xQueueSend(s_queue, &msg, 0) == pdTRUE ? ESP_OK : ESP_ERR_TIMEOUT;
}

bool voice_net_has_credentials(void)
{
    return s_inited && s_has_credentials;
}

esp_err_t voice_net_start(void)
{
    return send_msg(NET_MSG_START, 0);
}

esp_err_t voice_net_start_provisioning(void)
{
    return send_msg(NET_MSG_START_PROV, 0);
}

esp_err_t voice_net_start_provisioning_with_notice(bool connect_failed)
{
    return send_msg(NET_MSG_START_PROV, connect_failed ? 1u : 0u);
}

esp_err_t voice_net_stop_provisioning(void)
{
    return send_msg(NET_MSG_STOP_PROV, 0);
}

bool voice_net_is_connected(void)
{
    return s_connected;
}

esp_err_t voice_net_get_ip(char *buf, size_t len)
{
    if (buf == NULL || len == 0) {
        return ESP_ERR_INVALID_ARG;
    }
    if (s_lock == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    (void)xSemaphoreTake(s_lock, portMAX_DELAY);
    if (!s_connected) {
        (void)xSemaphoreGive(s_lock);
        return ESP_ERR_INVALID_STATE;
    }
    size_t n = strlen(s_ip);
    if (n + 1 > len) {
        (void)xSemaphoreGive(s_lock);
        return ESP_ERR_INVALID_SIZE;
    }
    memcpy(buf, s_ip, n + 1);
    (void)xSemaphoreGive(s_lock);
    return ESP_OK;
}

esp_err_t voice_net_clear_credentials(void)
{
    return send_msg(NET_MSG_CLEAR_CREDS, 0);
}
