/* mahjong_webconf.h —— T5:设置页网页配网(SoftAP + captive portal)。
 *
 * 使用契约(与设计 D3/D4/D5 对齐):
 *   进入 SETTINGS:调用方先 mj_transfer_stop()(停 ESP-NOW 传输层),
 *   再调 mj_webconf_start(当前昵称)。模块按序完成
 *   esp_wifi_init → AP 模式 → WPA2 SoftAP(SSID=昵称,每会话新随机密码)
 *   → captive DNS(所有 A 查询 → 192.168.4.1)→ DHCP Option 114
 *   → httpd(:80,单页昵称表单 + 探测路径 302)。
 *   只监听 80 端口明文 HTTP,从不重定向 HTTPS(443 不监听,连接直接失败,
 *   手机据此回落到 192.168.4.1 手动路径)。
 *   退出 SETTINGS:mj_webconf_stop() 停 httpd/DNS 并 esp_wifi_stop+deinit;
 *   之后调用方可 mj_transfer_start() 恢复传输层。
 *
 * 阻塞性:mj_webconf_start() 在调用者上下文完成带界的有线序列
 * (esp_wifi_start + AP IP 等待,最坏约 1.5 s,与 mj_transfer_start 同模式);
 * HTTP 服务与 DNS 各自运行在独立任务中,绝不占用按键回调/LVGL 任务时间片。
 *
 * 机密纪律:AP 密码仅存在于本模块 RAM,stop 时清零;任何日志不得输出
 * 密码与昵称。
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

#include "mahjong_store.h" /* MJ_NAME_MAX_BYTES:昵称字节上限的唯一事实源 */

/* demo_stubs 宿主测试未定义该宏;值与 esp_err.h 一致。 */
#ifndef ESP_ERR_INVALID_ARG
#define ESP_ERR_INVALID_ARG 0x102
#endif

/* AP 密码:每会话随机 10 位,字符集 [A-HJ-NP-Z2-9](去易混 0/O/1/I)。 */
#define MJ_WEBCONF_PASSWORD_LEN 10

/* SSID 上限 = ESP-IDF SSID 长度上限;调用方传入的昵称(UTF-8 ≤15 字节,
 * 见 mahjong_store.h)天然满足,且不含 ';'、'"' 等 WIFI QR 转义字符。 */
#define MJ_WEBCONF_SSID_MAX 32

/* ── 纯逻辑(宿主测试覆盖,零 ESP-IDF 依赖) ── */

/* 昵称规则(D4 修订版,与 mj_store_name_struct_valid 同源):
 * 结构层 = 良构 UTF-8、1..MJ_NAME_MAX_BYTES、[A-Za-z0-9-] ∪ U+4E00-U+9FFF;
 * 叠加层② = 已注册码点谓词时逐码点判定(字形有无,见下)。 */
bool mj_webconf_nickname_valid(const char *name);

/* 码点字形谓词(D4 层②):POST /save 校验在结构层之上逐码点调用 pred,
 * 任一码点被拒即整个昵称按非法输入拒绝(NVS 不变、返回错误页)。
 * 页面层实现以 lv_font_get_glyph_dsc 查 app_font_cjk_20 的 cmap。
 * 默认 NULL = 仅结构校验。谓词运行于 httpd 任务,实现内部若触 LVGL
 * 必须自行 bsp_lvgl_lock()。 */
typedef bool (*mj_webconf_codepoint_fn)(uint32_t cp);
void mj_webconf_set_codepoint_predicate(mj_webconf_codepoint_fn pred);

/* 当前会话 AP 密码(10 字符,始终 NUL 结尾)。start 前返回空串。 */
const char *mj_webconf_ap_password(void);

/* 组装 "WIFI:T:WPA;S:<ssid>;P:<pass>;;" 到 buf(截断安全,始终 NUL 结尾)。
 * 无活动会话时写入空串;buf==NULL 或 len==0 为 no-op。 */
void mj_webconf_qr_payload(char *buf, size_t len);

/* ── 解耦接缝(seam) ── */

/* 持久化接缝:POST /save 通过昵称校验(结构+谓词)后,在 httpd 任务中调用
 * hook(name),返回 true 表示已持久化。推荐注册
 * "mj_store_save(当前分数, name)"(由设置页持有当前分数)。
 * 未注册时 /save 返回"存储不可用"错误页,不改动任何数据。 */
typedef bool (*mj_webconf_save_fn)(const char *name);
void mj_webconf_set_save_hook(mj_webconf_save_fn hook);

/* 屏上刷新接缝:保存成功后由 httpd 任务调用(在 LVGL 锁外!)——
 * 回调实现内部访问 LVGL 对象前必须自行 bsp_lvgl_lock()。 */
typedef void (*mj_webconf_saved_fn)(const char *name);
void mj_webconf_set_on_nickname_saved(mj_webconf_saved_fn cb);

/* ── 生命周期(ESP-IDF 侧) ── */

/* 启动一次配网会话(语义详见文件头注释)。
 * 返回 ESP_ERR_INVALID_ARG(ssid 空或超长)/ ESP_ERR_INVALID_STATE(已在运行)
 * 或底层 esp_wifi/netif/httpd/dns 错误;失败时内部已回滚到可重试状态。 */
esp_err_t mj_webconf_start(const char *ssid);

/* 停止配网会话:httpd + DNS 停止 → esp_wifi_stop + deinit,密码清零。
 * 幂等;钩子(save/saved)保留,由调用方决定是否重置。 */
void mj_webconf_stop(void);
