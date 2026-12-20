#pragma once

// Host-side minimal in-memory NVS stub for the demo tests.
// The firmware build resolves the real ESP-IDF "nvs.h"; this header is only
// picked up when compiling on the host with -Itests/demo_stubs.
//
// The stub state uses weak definitions so that every translation unit
// including this header shares one instance once linked together
// (mirrors the single NVS runtime instance on the device).

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "esp_err.h" // demo_stubs: maps to demo_test_stubs.h

#ifndef ESP_ERR_INVALID_ARG
#define ESP_ERR_INVALID_ARG 0x102
#endif
#ifndef ESP_ERR_NVS_NOT_FOUND
#define ESP_ERR_NVS_NOT_FOUND 0x1101
#endif
#ifndef ESP_ERR_NVS_INVALID_LENGTH
#define ESP_ERR_NVS_INVALID_LENGTH 0x1103
#endif
#ifndef ESP_MAC_WIFI_STA
#define ESP_MAC_WIFI_STA 0
#endif

typedef enum { NVS_READONLY = 0, NVS_READWRITE = 1 } nvs_open_mode_t;
typedef uint32_t nvs_handle_t;

#define NVS_STUB_MAX_ENTRIES 8
#define NVS_STUB_KEY_MAX 16
#define NVS_STUB_VALUE_MAX 32

typedef struct {
    bool used;
    bool is_i32;
    char key[NVS_STUB_KEY_MAX];
    int32_t i32;
    char str[NVS_STUB_VALUE_MAX];
} nvs_stub_entry_t;

// Shared stub state (weak definitions merged at link time).
extern uint8_t nvs_stub_mac[6];
extern nvs_stub_entry_t nvs_stub_entries[NVS_STUB_MAX_ENTRIES];
uint8_t nvs_stub_mac[6] __attribute__((weak)) = { 0x24, 0x6F, 0x28, 0x7A, 0x12, 0x34 };
nvs_stub_entry_t nvs_stub_entries[NVS_STUB_MAX_ENTRIES] __attribute__((weak));

// Test helpers: reset the fake partition / choose the MAC esp_read_mac reports.
static inline void nvs_stub_reset(void)
{
    memset(nvs_stub_entries, 0, sizeof(nvs_stub_entries));
}

static inline void nvs_stub_set_mac(uint8_t b0, uint8_t b1, uint8_t b2,
                                    uint8_t b3, uint8_t b4, uint8_t b5)
{
    nvs_stub_mac[0] = b0;
    nvs_stub_mac[1] = b1;
    nvs_stub_mac[2] = b2;
    nvs_stub_mac[3] = b3;
    nvs_stub_mac[4] = b4;
    nvs_stub_mac[5] = b5;
}

static inline bool nvs_stub_copy(char *dst, size_t cap, const char *src)
{
    size_t i = 0;
    for (; src[i] != '\0'; ++i) {
        if (i + 1 >= cap) return false;
        dst[i] = src[i];
    }
    dst[i] = '\0';
    return true;
}

static inline nvs_stub_entry_t *nvs_stub_find(nvs_handle_t handle, const char *key)
{
    (void)handle;
    for (int i = 0; i < NVS_STUB_MAX_ENTRIES; ++i) {
        nvs_stub_entry_t *entry = &nvs_stub_entries[i];
        if (entry->used && strcmp(entry->key, key) == 0) return entry;
    }
    return NULL;
}

static inline nvs_stub_entry_t *nvs_stub_slot(const char *key)
{
    nvs_stub_entry_t *free_slot = NULL;
    for (int i = 0; i < NVS_STUB_MAX_ENTRIES; ++i) {
        nvs_stub_entry_t *entry = &nvs_stub_entries[i];
        if (entry->used && strcmp(entry->key, key) == 0) return entry;
        if (!entry->used && free_slot == NULL) free_slot = entry;
    }
    return free_slot;
}

static inline esp_err_t nvs_open(const char *name, nvs_open_mode_t mode,
                                 nvs_handle_t *out_handle)
{
    if (name == NULL || out_handle == NULL) return ESP_ERR_INVALID_ARG;
    (void)mode; // stub keeps a single global key map regardless of namespace
    *out_handle = 1;
    return ESP_OK;
}

static inline void nvs_close(nvs_handle_t handle)
{
    (void)handle;
}

static inline esp_err_t nvs_get_i32(nvs_handle_t handle, const char *key,
                                    int32_t *out_value)
{
    if (key == NULL || out_value == NULL) return ESP_ERR_INVALID_ARG;
    const nvs_stub_entry_t *entry = nvs_stub_find(handle, key);
    if (entry == NULL || !entry->is_i32) return ESP_ERR_NVS_NOT_FOUND;
    *out_value = entry->i32;
    return ESP_OK;
}

static inline esp_err_t nvs_set_i32(nvs_handle_t handle, const char *key,
                                    int32_t value)
{
    if (key == NULL) return ESP_ERR_INVALID_ARG;
    (void)handle;
    nvs_stub_entry_t *entry = nvs_stub_slot(key);
    if (entry == NULL) return ESP_ERR_NO_MEM;
    if (!nvs_stub_copy(entry->key, sizeof(entry->key), key)) {
        return ESP_ERR_INVALID_ARG;
    }
    entry->used = true;
    entry->is_i32 = true;
    entry->i32 = value;
    return ESP_OK;
}

static inline esp_err_t nvs_get_str(nvs_handle_t handle, const char *key,
                                    char *out_value, size_t *length)
{
    if (key == NULL || length == NULL) return ESP_ERR_INVALID_ARG;
    const nvs_stub_entry_t *entry = nvs_stub_find(handle, key);
    if (entry == NULL || entry->is_i32) return ESP_ERR_NVS_NOT_FOUND;
    size_t need = strlen(entry->str) + 1; // includes NUL, mirrors IDF semantics
    if (out_value == NULL || *length < need) {
        *length = need;
        return ESP_ERR_NVS_INVALID_LENGTH;
    }
    memcpy(out_value, entry->str, need);
    *length = need;
    return ESP_OK;
}

static inline esp_err_t nvs_set_str(nvs_handle_t handle, const char *key,
                                    const char *value)
{
    if (key == NULL || value == NULL) return ESP_ERR_INVALID_ARG;
    (void)handle;
    nvs_stub_entry_t *entry = nvs_stub_slot(key);
    if (entry == NULL) return ESP_ERR_NO_MEM;
    if (!nvs_stub_copy(entry->key, sizeof(entry->key), key)) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!nvs_stub_copy(entry->str, sizeof(entry->str), value)) {
        return ESP_ERR_INVALID_ARG;
    }
    entry->used = true;
    entry->is_i32 = false;
    return ESP_OK;
}

static inline esp_err_t nvs_commit(nvs_handle_t handle)
{
    (void)handle;
    return ESP_OK;
}

// esp_read_mac (real declaration lives in ESP-IDF esp_mac.h).
// The stub always reports the test-controllable nvs_stub_mac.
static inline esp_err_t esp_read_mac(uint8_t *mac, int type)
{
    if (mac == NULL) return ESP_ERR_INVALID_ARG;
    (void)type;
    memcpy(mac, nvs_stub_mac, 6);
    return ESP_OK;
}
