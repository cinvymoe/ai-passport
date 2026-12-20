#pragma once

#include <stdbool.h>
#include <stddef.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    VOICE_NET_EV_CONNECTING = 0,        /* STA is connecting */
    VOICE_NET_EV_CONNECTED,             /* STA got IP; detail = IP string */
    VOICE_NET_EV_DISCONNECTED,          /* STA disconnected/failed; detail = connect_failed:reason=N or disconnected:reason=N */
    VOICE_NET_EV_PROVISIONING_STARTED,  /* SoftAP + HTTP + DNS started; detail = ap_ssid */
    VOICE_NET_EV_PROVISIONING_SAVED,    /* credentials saved, AP stopping, STA will connect */
    VOICE_NET_EV_ERROR,                 /* error; detail = short ASCII reason */
} voice_net_event_t;

typedef void (*voice_net_event_cb_t)(voice_net_event_t ev, const char *detail, void *ctx);

typedef struct {
    voice_net_event_cb_t on_event;
    void *ctx;
    char ap_ssid[32];      /* e.g. "AIPassport-XXXX"; do not use a device serial number */
    char ap_password[32];  /* >= 8 chars for WPA2, or empty for an open AP */
    char ap_url[48];       /* e.g. "http://192.168.4.1" */
} voice_net_config_t;

/*
 * Call after nvs_flash_init(). Copies the configuration and loads credentials
 * from NVS namespace "voice_net" (keys "ssid", "pass"). Does not start Wi-Fi.
 * Event callbacks are delivered from the internal worker task.
 */
esp_err_t voice_net_init(const voice_net_config_t *cfg);

bool voice_net_has_credentials(void);

/*
 * Non-blocking. With credentials: connect STA, or cancel a pending retry delay
 * and connect immediately. Without credentials: no-op (use the provisioning API).
 */
esp_err_t voice_net_start(void);

/* Non-blocking. Starts SoftAP + HTTP + DNS captive portal; repeated calls are safe. */
esp_err_t voice_net_start_provisioning(void);

/*
 * Non-blocking. Like voice_net_start_provisioning(), but passes connect_failed
 * to the portal so it can show a retry banner after a failed STA connection.
 */
esp_err_t voice_net_start_provisioning_with_notice(bool connect_failed);

/* Non-blocking request. Stops HTTP/DNS/SoftAP and returns to pure STA mode. */
esp_err_t voice_net_stop_provisioning(void);

bool voice_net_is_connected(void);

/* Returns ESP_ERR_INVALID_STATE when not connected, ESP_ERR_INVALID_SIZE if buf is too small. */
esp_err_t voice_net_get_ip(char *buf, size_t len);

/*
 * Explicit erase of the app-owned credentials and disconnect; runs on the worker
 * task. Runtime connection failures never call this automatically.
 */
esp_err_t voice_net_clear_credentials(void);

#ifdef __cplusplus
}
#endif
