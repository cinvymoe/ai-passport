#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "esp_err.h"

#define MJ_SCORE_INITIAL 30000

// 昵称 UTF-8 字节上限(D4 修订版;协议 name 段 16 字节含 NUL,
// ≤5 个汉字 = 15 字节,或 15 字节 ASCII)。
#define MJ_NAME_MAX_BYTES 15

/* ── 昵称规则(D4 修订版,store/webconf 共享的唯一事实源) ──
 * 结构层(本头文件,宿主可测):良构 UTF-8、总字节 1..MJ_NAME_MAX_BYTES、
 * 逐码点 ∈ [A-Za-z0-9-] ∪ U+4E00-U+9FFF。
 * 字形精确校验(层②,页面层):见 mahjong_webconf.h 码点谓词;
 * 显示规整(层③):见 demo_mahjong.c sanitize_name。 */

// 严格 UTF-8 解码:良构序列返回 true 并输出码点与字节数。
// 拒绝:截断、超长编码(C0/C1 头、E0 后 80-9F、F0 后 80-8F)、
// 代理区(ED 后 A0-BF)、>U+10FFFF(F4 后 90+、F5-F7 头)。
static inline bool mj_utf8_decode(const char *s, size_t len,
                                  uint32_t *cp, size_t *adv)
{
    if (len == 0 || s == NULL) return false;
    const uint8_t *u = (const uint8_t *)s;
    uint8_t c0 = u[0];
    if (c0 < 0x80) {
        *cp = c0;
        *adv = 1;
        return true;
    }
    if (c0 < 0xC2) return false; /* 续字节误作首字节,或超长头 C0/C1 */
    if (c0 < 0xE0) {             /* 2 字节 */
        if (len < 2 || (u[1] & 0xC0) != 0x80) return false;
        *cp = ((uint32_t)(c0 & 0x1Fu) << 6) | (u[1] & 0x3Fu);
        *adv = 2;
        return true;
    }
    if (c0 < 0xF0) {             /* 3 字节 */
        uint8_t lo = (c0 == 0xE0) ? 0xA0 : 0x80; /* E0 拒超长 */
        uint8_t hi = (c0 == 0xED) ? 0x9F : 0xBF; /* ED 拒代理区 */
        if (len < 3 || u[1] < lo || u[1] > hi || (u[2] & 0xC0) != 0x80) {
            return false;
        }
        *cp = ((uint32_t)(c0 & 0x0Fu) << 12) | ((uint32_t)(u[1] & 0x3Fu) << 6) |
              (u[2] & 0x3Fu);
        *adv = 3;
        return true;
    }
    if (c0 < 0xF5) {             /* 4 字节(F5-F7 头 > U+10FFFF) */
        uint8_t lo = (c0 == 0xF0) ? 0x90 : 0x80; /* F0 拒超长 */
        uint8_t hi = (c0 == 0xF4) ? 0x8F : 0xBF; /* F4 拒 >U+10FFFF */
        if (len < 4 || u[1] < lo || u[1] > hi) return false;
        for (int i = 2; i < 4; ++i) {
            if ((u[i] & 0xC0) != 0x80) return false;
        }
        *cp = ((uint32_t)(c0 & 0x07u) << 18) | ((uint32_t)(u[1] & 0x3Fu) << 12) |
              ((uint32_t)(u[2] & 0x3Fu) << 6) | (u[3] & 0x3Fu);
        *adv = 4;
        return true;
    }
    return false;
}

// 昵称码点白名单(结构层):ASCII [A-Za-z0-9-] 或 CJK 统一表意区
// U+4E00-U+9FFF(字形有无由页面层谓词按字体 cmap 判定)。
static inline bool mj_name_codepoint_ok(uint32_t cp)
{
    if (cp < 0x80u) {
        return (cp >= 'A' && cp <= 'Z') || (cp >= 'a' && cp <= 'z') ||
               (cp >= '0' && cp <= '9') || cp == '-';
    }
    return cp >= 0x4E00u && cp <= 0x9FFFu;
}

// 昵称结构校验(D4 层①):良构 UTF-8、总字节 1..MJ_NAME_MAX_BYTES、
// 逐码点白名单。mj_store_save 与 webconf save 路径共用。
static inline bool mj_store_name_struct_valid(const char *name)
{
    if (name == NULL) return false;
    size_t len = strlen(name);
    if (len < 1 || len > MJ_NAME_MAX_BYTES) return false;
    for (size_t i = 0; i < len;) {
        uint32_t cp;
        size_t adv;
        if (!mj_utf8_decode(name + i, len - i, &cp, &adv)) return false;
        if (!mj_name_codepoint_ok(cp)) return false;
        i += adv;
    }
    return true;
}

// 读取记分与昵称;namespace "mahjong",键 "score"(i32)/"name"(str)。
// 首次调用(无键)时写入默认 MJ_SCORE_INITIAL 与 "MJ-XXXX"
// (MAC 末 2 字节 hex,esp_read_mac)并返回该值。
// name_cap 需能容纳读取到的字符串(含 NUL,最大 MJ_NAME_MAX_BYTES + 1),
// 不足时返回 ESP_ERR_INVALID_ARG。
esp_err_t mj_store_load(int32_t *score, char *name, size_t name_cap);

// 保存记分与昵称;name 需通过 mj_store_name_struct_valid(UTF-8 ≤15 字节,
// [A-Za-z0-9-] 或 U+4E00-U+9FFF 码点)。
esp_err_t mj_store_save(int32_t score, const char *name);
