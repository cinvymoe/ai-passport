#include "mahjong_store.h"

#include <stdio.h>
#include <string.h>

#include "nvs.h"
#if defined(__has_include)
#if __has_include("esp_mac.h")
#include "esp_mac.h" // ESP-IDF 5.x: esp_read_mac / ESP_MAC_WIFI_STA
#endif
#endif

#define MJ_STORE_NAMESPACE "mahjong"
#define MJ_STORE_KEY_SCORE "score"
#define MJ_STORE_KEY_NAME "name"

static bool mj_store_name_valid(const char *name)
{
    size_t len = strlen(name);
    if (len < 1 || len > MJ_NAME_STORE_MAX) return false;
    for (size_t i = 0; i < len; ++i) {
        char c = name[i];
        if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
              (c >= '0' && c <= '9'))) return false;
    }
    return true;
}

// "MJ-XXXX":STA MAC 末 2 字节 hex;MAC 读取失败时退化为 "MJ-0000"。
static void mj_store_default_name(char *name, size_t cap)
{
    uint8_t mac[6] = { 0 };
    if (esp_read_mac(mac, ESP_MAC_WIFI_STA) != ESP_OK) {
        mac[4] = 0;
        mac[5] = 0;
    }
    snprintf(name, cap, "MJ-%02X%02X", mac[4], mac[5]);
}

// 无键(任一键缺失,含损坏)时自愈:写回默认分数与默认名,并回填输出。
static esp_err_t mj_store_write_defaults(nvs_handle_t handle, char *name,
                                         size_t name_cap)
{
    char default_name[MJ_NAME_STORE_MAX + 1];
    mj_store_default_name(default_name, sizeof(default_name));

    size_t needed = strlen(default_name) + 1;
    if (name_cap < needed) return ESP_ERR_INVALID_ARG;

    esp_err_t err = nvs_set_i32(handle, MJ_STORE_KEY_SCORE, MJ_SCORE_INITIAL);
    if (err == ESP_OK) err = nvs_set_str(handle, MJ_STORE_KEY_NAME, default_name);
    if (err == ESP_OK) err = nvs_commit(handle);
    if (err != ESP_OK) return err;

    memcpy(name, default_name, needed);
    return ESP_OK;
}

esp_err_t mj_store_load(int32_t *score, char *name, size_t name_cap)
{
    if (score == NULL || name == NULL || name_cap == 0) {
        return ESP_ERR_INVALID_ARG;
    }

    nvs_handle_t handle;
    esp_err_t err = nvs_open(MJ_STORE_NAMESPACE, NVS_READWRITE, &handle);
    if (err != ESP_OK) return err;

    int32_t stored_score = 0;
    char stored_name[MJ_NAME_STORE_MAX + 1];
    size_t stored_len = sizeof(stored_name);
    bool have_score = (nvs_get_i32(handle, MJ_STORE_KEY_SCORE, &stored_score) == ESP_OK);
    bool have_name = (nvs_get_str(handle, MJ_STORE_KEY_NAME, stored_name, &stored_len) == ESP_OK);

    if (!have_score || !have_name) {
        err = mj_store_write_defaults(handle, name, name_cap);
        if (err == ESP_OK) *score = MJ_SCORE_INITIAL;
    } else {
        size_t needed = strlen(stored_name) + 1;
        if (name_cap < needed) {
            nvs_close(handle);
            return ESP_ERR_INVALID_ARG;
        }
        memcpy(name, stored_name, needed);
        *score = stored_score;
        err = ESP_OK;
    }

    nvs_close(handle);
    return err;
}

esp_err_t mj_store_save(int32_t score, const char *name)
{
    if (name == NULL || !mj_store_name_valid(name)) return ESP_ERR_INVALID_ARG;

    nvs_handle_t handle;
    esp_err_t err = nvs_open(MJ_STORE_NAMESPACE, NVS_READWRITE, &handle);
    if (err != ESP_OK) return err;

    err = nvs_set_i32(handle, MJ_STORE_KEY_SCORE, score);
    if (err == ESP_OK) err = nvs_set_str(handle, MJ_STORE_KEY_NAME, name);
    if (err == ESP_OK) err = nvs_commit(handle);

    nvs_close(handle);
    return err;
}
