/* Mahjong near-field ESP-NOW transfer (task T4).
 *
 * Broadcast-only transport for mj_frame_t payloads between two nearby
 * devices. The page (demo start) must call demo_radio_nvs_prepare() and
 * demo_radio_network_prepare() BEFORE mj_transfer_start(); this module owns
 * the Wi-Fi STA radio (RAM storage, channel 1) and ESP-NOW for its lifetime
 * and tears everything down in mj_transfer_stop().
 *
 * Receive path: the ESP-NOW recv callback (Wi-Fi task context) only decodes
 * and enqueues the frame; a dedicated worker task delivers events to the
 * user callback, so user code never runs in radio context.
 */
#pragma once
#include "esp_err.h"
#include "mahjong_proto.h"

/* One decoded inbound frame plus the receive-side RSSI measurement. */
typedef struct {
    mj_frame_t frame;     /* 已解码 */
    int8_t     rssi_dbm;  /* 收帧时接收端测得 */
} mj_transfer_event_t;

/* Called from the transfer worker task (never radio/LVGL context).
 * Keep the callback non-blocking; hand work to the page's own queue. */
typedef void (*mj_transfer_cb_t)(const mj_transfer_event_t *ev, void *user);

/* Bring up Wi-Fi STA + ESP-NOW and the receive worker. Idempotence guard:
 * repeated calls without an intervening mj_transfer_stop() return
 * ESP_ERR_INVALID_STATE. cb must be non-NULL. */
esp_err_t mj_transfer_start(mj_transfer_cb_t cb, void *user);

/* Stop the worker (semaphore handshake, bounded by
 * MJ_TRANSFER_STOP_TIMEOUT_MS) and tear down ESP-NOW and the radio.
 * Returns ESP_ERR_INVALID_STATE when not started, ESP_ERR_TIMEOUT if the
 * worker fails to acknowledge in time (state is kept; retry is safe). */
esp_err_t mj_transfer_stop(void);

/* Encode f and broadcast it to FF:FF:FF:FF:FF:FF. Returns the esp_err_t
 * from esp_now_send(); ESP_ERR_INVALID_STATE when not started,
 * ESP_ERR_INVALID_ARG for NULL/undecodable frames. */
esp_err_t mj_transfer_send(const mj_frame_t *f);
