#pragma once

#include <stdbool.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * SoftAP + HTTP + minimal DNS captive portal used during Wi-Fi provisioning.
 *
 * The caller (voice_net) must initialize Wi-Fi before start. This module
 * switches to WIFI_MODE_APSTA, starts the SoftAP, and restores WIFI_MODE_STA
 * when stopped. It stops the Wi-Fi driver it started; the caller owns the
 * driver lifecycle and starts it again for STA connections.
 */

typedef esp_err_t (*voice_provisioning_save_cb_t)(const char *ssid,
                                                  const char *password,
                                                  void *ctx);
typedef void (*voice_provisioning_saved_cb_t)(void *ctx);

typedef struct {
    char ap_ssid[32];
    char ap_password[32]; /* empty = open AP, otherwise WPA2-PSK */
    char ap_url[48];      /* e.g. "http://192.168.4.1" */
    bool connect_failed;  /* show a connection-failure notice on the portal */
    voice_provisioning_save_cb_t save_cb; /* runs on HTTP server task */
    voice_provisioning_saved_cb_t saved_cb; /* runs on HTTP server task after 200 response */
    void *ctx;
} voice_provisioning_config_t;

esp_err_t voice_provisioning_start(const voice_provisioning_config_t *cfg);
esp_err_t voice_provisioning_stop(void);
bool voice_provisioning_is_active(void);
bool voice_provisioning_is_pending(void);

#ifdef __cplusplus
}
#endif
