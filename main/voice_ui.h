#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    VOICE_UI_SCREEN_BOOT = 0,
    VOICE_UI_SCREEN_PROVISIONING,
    VOICE_UI_SCREEN_CONNECTING,
    VOICE_UI_SCREEN_ACTIVATING,
    VOICE_UI_SCREEN_IDLE,
    VOICE_UI_SCREEN_LISTENING,
    VOICE_UI_SCREEN_THINKING,
    VOICE_UI_SCREEN_SPEAKING,
    VOICE_UI_SCREEN_ERROR,
    VOICE_UI_SCREEN_BIND,
    VOICE_UI_SCREEN_BOUND,
    VOICE_UI_SCREEN_UNREAD,
    VOICE_UI_SCREEN_RECORDING,
    VOICE_UI_SCREEN_PLAYING,
    VOICE_UI_SCREEN_SENDING,
    VOICE_UI_SCREEN_MSG_ERROR,
} voice_ui_screen_t;

typedef struct {
    voice_ui_screen_t screen;
    uint8_t volume;                  /* 0..100 */
    int battery_soc;                 /* -1 unknown: no number is drawn */
    bool wifi_connected;
    bool wifi_connect_failed;        /* provisioning hint shows connection failure */
    char status[64];                 /* short UTF-8 status line */
    char detail[96];                 /* hint/error text; fixed charset or ASCII */
    char activation_code[32];        /* ASCII activation code */
    char activation_hint[64];        /* e.g. "打开 xiaozhi.me 绑定设备" */
    uint32_t activation_remaining_s; /* countdown seconds; 0 hides the label */
    char ap_ssid[32];                /* provisioning hotspot SSID (ASCII) */
    char ap_password[32];            /* provisioning hotspot password (ASCII, may be empty) */
    char ap_url[48];                 /* provisioning page URL (ASCII) */
    char bind_code[8];               /* 6-digit parent binding code (ASCII) */
    char qr_uri[48];                 /* QR payload: aipassport://bind?code=... */
    int32_t parent_count;            /* bound parent count for the bound screen */
    int32_t unread_count;            /* unread parent message count for the unread screen */
} voice_ui_model_t;

/*
 * Create the voice UI once, after bsp_lvgl_init() and from the application task.
 * Returns ESP_ERR_TIMEOUT if the LVGL lock cannot be taken, ESP_ERR_NO_MEM if
 * widgets cannot be allocated.
 */
esp_err_t voice_ui_init(void);

/*
 * Release the currently loaded state or message page without creating a
 * replacement page. Used before heavy audio teardown/allocation during state
 * transitions so UI allocations cannot sit in the middle of codec/stack setup.
 */
void voice_ui_release_page(void);

/*
 * Apply a model snapshot. Safe to call from any non-LVGL task before init
 * (returns immediately) and after init. Internally takes bsp_lvgl_lock() for up
 * to 200 ms and only updates existing widgets. Never call from an LVGL callback.
 */
void voice_ui_apply(const voice_ui_model_t *model);

#ifdef __cplusplus
}
#endif
