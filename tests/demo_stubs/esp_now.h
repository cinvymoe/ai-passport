#pragma once

// Minimal ESP-NOW boundary for host tests of main/mahjong_transfer.c (T4).
// Mirrors the subset of the ESP-IDF 5.5 esp_now.h API the module uses; the
// generic esp_err_t/FreeRTOS/log surface forwards to demo_test_stubs.h like
// the esp_wifi.h stub. Implementations live in the test TUs, not here.
#include "demo_test_stubs.h"

#ifndef ESP_ERR_INVALID_ARG
#define ESP_ERR_INVALID_ARG 0x102
#endif

#define ESP_NOW_ETH_ALEN 6

/* Radio metadata carried with every frame (IDF 5.5 esp_wifi types, trimmed
 * to what the transfer module reads). */
typedef struct {
    int8_t rssi; /* dBm, measured by the receiver */
} esp_wifi_action_frame_recv_info_t;

typedef struct {
    const uint8_t *src_addr;                    /* sender MAC */
    esp_wifi_action_frame_recv_info_t *rx_ctrl; /* radio metadata (rssi) */
} esp_now_recv_info_t;

typedef enum {
    ESP_NOW_SEND_SUCCESS = 0,
    ESP_NOW_SEND_FAIL,
} esp_now_send_status_t;

/* IDF 5.5 callback shapes: recv passes the rx info plus data/len; send keeps
 * the classic (mac, status) form. */
typedef void (*esp_now_recv_cb_t)(const esp_now_recv_info_t *info,
                                  const uint8_t *data, int len);
typedef void (*esp_now_send_cb_t)(const uint8_t *mac_addr,
                                  esp_now_send_status_t status);

/* Wi-Fi bits the module needs that demo_test_stubs.h does not declare. */
typedef int wifi_interface_t;
typedef int wifi_second_chan_t;
#define WIFI_IF_STA 0
#define WIFI_SECOND_CHAN_NONE 0
esp_err_t esp_wifi_set_channel(uint8_t primary, wifi_second_chan_t second);

typedef struct {
    uint8_t peer_addr[ESP_NOW_ETH_ALEN];
    wifi_interface_t ifidx;
    uint8_t channel;
    bool encrypt;
} esp_now_peer_info_t;

esp_err_t esp_now_init(void);
esp_err_t esp_now_deinit(void);
esp_err_t esp_now_register_recv_cb(esp_now_recv_cb_t cb);
esp_err_t esp_now_unregister_recv_cb(void);
esp_err_t esp_now_register_send_cb(esp_now_send_cb_t cb);
esp_err_t esp_now_unregister_send_cb(void);
esp_err_t esp_now_add_peer(const esp_now_peer_info_t *peer);
esp_err_t esp_now_del_peer(const uint8_t *peer_addr);
esp_err_t esp_now_send(const uint8_t *peer_addr, const uint8_t *data, size_t len);
