#pragma once

#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

#define MJ_SCORE_INITIAL 30000

// 昵称在 NVS 中的最大字符数(A-Z a-z 0-9,不含 NUL)。
#define MJ_NAME_STORE_MAX 8

// 读取记分与昵称;namespace "mahjong",键 "score"(i32)/"name"(str)。
// 首次调用(无键)时写入默认 MJ_SCORE_INITIAL 与 "MJ-XXXX"
// (MAC 末 2 字节 hex,esp_read_mac)并返回该值。
// name_cap 需能容纳读取到的字符串(含 NUL,最大 MJ_NAME_STORE_MAX + 1),
// 不足时返回 ESP_ERR_INVALID_ARG。
esp_err_t mj_store_load(int32_t *score, char *name, size_t name_cap);

// 保存记分与昵称;name 长度 1..MJ_NAME_STORE_MAX,仅 A-Z a-z 0-9。
esp_err_t mj_store_save(int32_t score, const char *name);
