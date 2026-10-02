/* mahjong_webconf.c —— T5:设置页网页配网实现(设计 D3/D4/D5)。
 *
 * 编译布局:纯逻辑(密码生成/QR 载荷/昵称校验/表单解析)无条件编译,
 * 供宿主测试(单 TU 并入,见 tests/test_mahjong_webconf.c)复用仓库
 * demo_stubs 的 __has_include 惯例;ESP-IDF 网络段(esp_wifi/httpd/dns)
 * 仅在检测到 esp_http_server.h 时编译。
 */
#include "mahjong_webconf.h"

#include <stdio.h>
#include <string.h>

/* ── 能力探测(仓库 __has_include 惯例,见 mahjong_store.c) ── */
#if defined(__has_include)
#if __has_include("esp_random.h")
#include "esp_random.h"
#define MJ_WEBCONF_HAS_RANDOM 1
#endif
#if __has_include("esp_http_server.h")
#define MJ_WEBCONF_HAS_NET 1
#endif
#endif

#include "webconf_page.h"

/* ═══════════════════ 纯逻辑段(宿主测试覆盖) ═══════════════════ */

/* [A-HJ-NP-Z2-9],32 个字符;2^32 % 32 == 0,取模无偏。 */
static const char k_password_charset[] = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789";

static uint32_t webconf_rand_u32(void)
{
#ifdef MJ_WEBCONF_HAS_RANDOM
    return esp_random(); /* 真机:HWRNG */
#else
    /* 无 esp_random.h 的环境(如未挂 stub 的宿主工具):确定性回退。 */
    static uint32_t s_state = 0x6D2B79F5u;
    s_state = s_state * 1664525u + 1013904223u;
    return s_state;
#endif
}

/* 会话状态:密码只在 RAM,stop 清零(机密纪律)。 */
static bool s_active;
static char s_ssid[MJ_WEBCONF_SSID_MAX + 1];  /* AP 身份(会话内不变) */
static char s_name[MJ_NAME_MAX_BYTES + 1];    /* 页面展示的昵称(保存后更新) */
static char s_password[MJ_WEBCONF_PASSWORD_LEN + 1];
static mj_webconf_save_fn s_save_hook;
static mj_webconf_saved_fn s_saved_cb;
static mj_webconf_codepoint_fn s_cp_pred;     /* D4 层②:NULL=仅结构校验 */

/* 生成每会话随机密码(10 位,无偏采样)。 */
static void webconf_generate_password(void)
{
    const size_t n = sizeof(k_password_charset) - 1;
    for (size_t i = 0; i < MJ_WEBCONF_PASSWORD_LEN; ++i) {
        s_password[i] = k_password_charset[webconf_rand_u32() % n];
    }
    s_password[MJ_WEBCONF_PASSWORD_LEN] = '\0';
}

/* 开启一次"纯会话":记录 SSID、刷新密码。宿主测试白盒驱动;
 * 真机由 mj_webconf_start() 在无线电操作前调用。 */
static void webconf_session_begin(const char *ssid)
{
    size_t n = 0;
    if (ssid != NULL) {
        while (ssid[n] != '\0' && n < MJ_WEBCONF_SSID_MAX) {
            s_ssid[n] = ssid[n];
            ++n;
        }
    }
    s_ssid[n] = '\0';

    size_t name_len = (n > MJ_NAME_MAX_BYTES) ? MJ_NAME_MAX_BYTES : n;
    memcpy(s_name, s_ssid, name_len);
    s_name[name_len] = '\0';

    webconf_generate_password();
    s_active = true;
}

/* 结束会话:清空全部凭据材料。 */
static void webconf_session_end(void)
{
    memset(s_password, 0, sizeof(s_password));
    memset(s_ssid, 0, sizeof(s_ssid));
    memset(s_name, 0, sizeof(s_name));
    s_active = false;
}

bool mj_webconf_nickname_valid(const char *name)
{
    /* 层①:结构校验(唯一事实源 mahjong_store.h,与 store 保存路径同源)。 */
    if (!mj_store_name_struct_valid(name)) return false;

    /* 层②:已注册码点谓词时逐码点判定(无字形即拒)。结构校验已保证
     * 全串良构 UTF-8,此处解码不会失败。 */
    if (s_cp_pred != NULL) {
        size_t len = strlen(name);
        for (size_t i = 0; i < len;) {
            uint32_t cp;
            size_t adv;
            /* 自防御:层①已保证良构,解码不应失败;显式拒绝而非忽略返回值,
             * 不依赖该不变式(消除假想 UB)。 */
            if (!mj_utf8_decode(name + i, len - i, &cp, &adv)) return false;
            if (!s_cp_pred(cp)) return false;
            i += adv;
        }
    }
    return true;
}

void mj_webconf_set_codepoint_predicate(mj_webconf_codepoint_fn pred)
{
    s_cp_pred = pred;
}

const char *mj_webconf_ap_password(void)
{
    return s_password;
}

void mj_webconf_qr_payload(char *buf, size_t len)
{
    if (buf == NULL || len == 0) return;
    if (!s_active) {
        buf[0] = '\0';
        return;
    }
    snprintf(buf, len, "WIFI:T:WPA;S:%s;P:%s;;", s_ssid, s_password);
}

void mj_webconf_set_save_hook(mj_webconf_save_fn hook)
{
    s_save_hook = hook;
}

void mj_webconf_set_on_nickname_saved(mj_webconf_saved_fn cb)
{
    s_saved_cb = cb;
}

/* 十六进制位:%XX 解码用;非法字符返回 -1。 */
static int webconf_hex_val(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
}

/* 从 urlencoded 表单体提取并解码 name 值。浏览器对中文昵称的表单体按
 * application/x-www-form-urlencoded 发送(UTF-8 字节 → %XX),故 %XX 必须
 * 解码;截断/非法 hex 即整体失败。'+' 不转义为空格:空格与裸 '+' 均不在
 * 白名单,交由昵称校验拒绝(合法 '+' 会被浏览器编码为 %2B,解码后还原)。 */
static bool webconf_extract_name(const char *body, char *out, size_t out_cap)
{
    if (body == NULL || out == NULL || out_cap == 0) return false;
    const char *p = strstr(body, "name=");
    if (p == NULL) return false;
    p += 5;
    size_t n = 0;
    while (p[n] != '\0' && p[n] != '&') {
        if (p[n] == '%') {
            int hi = webconf_hex_val(p[n + 1]);
            int lo = (hi >= 0) ? webconf_hex_val(p[n + 2]) : -1;
            if (hi < 0 || lo < 0) return false; /* 截断/非法编码(含 '\0' 终止) */
            n += 3;
        } else {
            ++n;
        }
    }
    /* 解码后写出(输出至多与原串等长:每 3 字节 %XX 收敛为 1 字节) */
    size_t o = 0;
    for (size_t i = 0; i < n;) {
        char c = p[i];
        if (c == '%') {
            int hi = webconf_hex_val(p[i + 1]);
            int lo = webconf_hex_val(p[i + 2]);
            out[o++] = (char)((hi << 4) | lo);
            i += 3;
        } else {
            out[o++] = c;
            ++i;
        }
        if (o >= out_cap) return false;
    }
    out[o] = '\0';
    return true;
}

/* ═══════════════════ ESP-IDF 网络段 ═══════════════════ */
#ifdef MJ_WEBCONF_HAS_NET

#include "dns_server.h"

#include "esp_check.h"
#include "esp_event.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_wifi.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "demo_radio.h"

static const char *TAG = "webconf";

#define MJ_AP_IP "192.168.4.1"
/* DHCP Option 114 的 URI 由应用持有(esp_netif 仅存指针)→ 静态字面量。 */
static const char k_captive_uri[] = "http://" MJ_AP_IP "/";

/* AP IP 等待:esp_wifi_start 后 netif 生效通常 <300 ms;上限 1 s。 */
#define MJ_AP_IP_WAIT_LOOPS 10
#define MJ_AP_IP_WAIT_MS 100

static httpd_handle_t s_httpd;
static dns_server_handle_t s_dns;
static esp_netif_t *s_ap_netif; /* 每次开机只创建一次,跨会话复用 */
static bool s_wifi_inited;
static bool s_wifi_started;

/* GET / 页面渲染缓冲:静态而非 httpd 栈(默认栈 4 KB;页面 ~1.4 KB
 * 放栈上太挤);单服务器单页面,会话生命周期内独占。
 * T4:页面含中文提示与 UTF-8 字节计数 JS,模板 ~1.4 KB;s_page 随之扩到
 * 1536(渲染上限 = 模板 + 15B 昵称 - 8B 占位符)。 */
static char s_page[1536];

_Static_assert(sizeof(WEBCONF_PAGE_HTML) + 32 <= sizeof(s_page),
               "s_page too small for WEBCONF_PAGE_HTML + nickname");

/* 把模板中的 __NICK__ 替换为当前昵称(截断安全)。 */
static const char *webconf_render_page(void)
{
    const char *tok = WEBCONF_PAGE_NICK_TOKEN;
    const size_t tok_len = strlen(tok);
    char *o = s_page;
    char *end = s_page + sizeof(s_page) - 1;
    for (const char *p = WEBCONF_PAGE_HTML; *p != '\0' && o < end;) {
        if (*p == tok[0] && strncmp(p, tok, tok_len) == 0) {
            for (const char *n = s_name; *n != '\0' && o < end;) {
                *o++ = *n++;
            }
            p += tok_len;
        } else {
            *o++ = *p++;
        }
    }
    *o = '\0';
    return s_page;
}

/* 探测路径/404 → 302 回 /(spec R2;302 而非示例的 303)。
 * Location 用绝对地址(spec R2 场景文本即 http://192.168.4.1/):定制
 * CNA/WebView 对相对 Location 的解析不可靠,会拿到无效门户 URL 卡加载。 */
static esp_err_t webconf_h_redirect(httpd_req_t *req)
{
    httpd_resp_set_status(req, "302 Found");
    httpd_resp_set_hdr(req, "Location", k_captive_uri);
    /* iOS CNA 需要响应体内容才识别 captive portal,不能只发头 */
    httpd_resp_send(req, "Redirect to the captive portal", HTTPD_RESP_USE_STRLEN);
    return ESP_OK;
}

static esp_err_t webconf_h_404(httpd_req_t *req, httpd_err_code_t err)
{
    (void)err;
    return webconf_h_redirect(req);
}

static esp_err_t webconf_send_page(httpd_req_t *req, const char *status, const char *body)
{
    httpd_resp_set_type(req, "text/html");
    httpd_resp_set_status(req, status);
    httpd_resp_send(req, body, HTTPD_RESP_USE_STRLEN);
    return ESP_OK;
}

static esp_err_t webconf_h_root(httpd_req_t *req)
{
    httpd_resp_set_type(req, "text/html");
    httpd_resp_send(req, webconf_render_page(), HTTPD_RESP_USE_STRLEN);
    return ESP_OK;
}

static esp_err_t webconf_h_save(httpd_req_t *req)
{
    /* 表单体:解码后 name ≤15 字节;原样编码最坏 15×3(%XX)+ "name=" +
     * 截断残留,96 字节封顶。超长一律拒绝。 */
    char body[96];
    if (req->content_len == 0 || req->content_len > sizeof(body) - 1) {
        return webconf_send_page(req, "400 Bad Request", WEBCONF_PAGE_ERROR);
    }
    size_t total = (size_t)req->content_len;
    size_t got = 0;
    while (got < total) {
        int r = httpd_req_recv(req, body + got, total - got);
        if (r <= 0) {
            return webconf_send_page(req, "400 Bad Request", WEBCONF_PAGE_ERROR);
        }
        got += (size_t)r;
    }
    body[got] = '\0';

    char name[16];
    if (!webconf_extract_name(body, name, sizeof(name)) ||
        !mj_webconf_nickname_valid(name)) {
        return webconf_send_page(req, "400 Bad Request", WEBCONF_PAGE_ERROR);
    }
    if (s_save_hook == NULL) {
        /* 未接持久化接缝:明确报错而非假装成功(见头文件 seam 契约) */
        return webconf_send_page(req, "503 Service Unavailable", WEBCONF_PAGE_ERROR_STORAGE);
    }
    if (!s_save_hook(name)) {
        return webconf_send_page(req, "500 Internal Server Error", WEBCONF_PAGE_ERROR_STORAGE);
    }

    /* 成功:更新页面展示名并通知 UI。此处是 httpd 任务,契约要求
     * saved 回调在 LVGL 锁外调用,锁由回调实现自取。 */
    memcpy(s_name, name, strlen(name) + 1);
    if (s_saved_cb != NULL) {
        s_saved_cb(name);
    }

    char page[512];
    snprintf(page, sizeof(page), WEBCONF_PAGE_SUCCESS, name);
    return webconf_send_page(req, "200 OK", page);
}

static const httpd_uri_t k_uri_root = { .uri = "/", .method = HTTP_GET, .handler = webconf_h_root };
static const httpd_uri_t k_uri_save = { .uri = "/save", .method = HTTP_POST, .handler = webconf_h_save };
static const httpd_uri_t k_uri_g204 = { .uri = "/generate_204", .method = HTTP_GET, .handler = webconf_h_redirect };
static const httpd_uri_t k_uri_hotspot = { .uri = "/hotspot-detect.html", .method = HTTP_GET, .handler = webconf_h_redirect };
static const httpd_uri_t k_uri_connect = { .uri = "/connecttest.txt", .method = HTTP_GET, .handler = webconf_h_redirect };
static const httpd_uri_t k_uri_redirect = { .uri = "/redirect", .method = HTTP_GET, .handler = webconf_h_redirect };

void mj_webconf_stop(void)
{
    if (s_httpd != NULL) {
        httpd_stop(s_httpd);
        s_httpd = NULL;
    }
    if (s_dns != NULL) {
        stop_dns_server(s_dns);
        s_dns = NULL;
    }
    if (s_wifi_started) {
        esp_wifi_stop();
        s_wifi_started = false;
    }
    if (s_wifi_inited) {
        esp_wifi_deinit();
        s_wifi_inited = false;
    }
    webconf_session_end(); /* 密码清零 */
    /* s_ap_netif 保留复用;钩子保留,由调用方决定重置 */
}

esp_err_t mj_webconf_start(const char *ssid)
{
    if (ssid == NULL || ssid[0] == '\0' || strlen(ssid) > MJ_WEBCONF_SSID_MAX) {
        return ESP_ERR_INVALID_ARG;
    }
    if (s_wifi_inited || s_httpd != NULL || s_dns != NULL) {
        return ESP_ERR_INVALID_STATE;
    }

    /* NVS/netif/事件循环复用 demo_radio 的一次性准备(设计 D5) */
    esp_err_t err = demo_radio_nvs_prepare();
    if (err == ESP_OK) err = demo_radio_network_prepare();
    if (err != ESP_OK) return err;

    webconf_session_begin(ssid); /* 每会话新密码(spec R1) */

    if (s_ap_netif == NULL) {
        s_ap_netif = esp_netif_create_default_wifi_ap();
        if (s_ap_netif == NULL) {
            err = ESP_ERR_NO_MEM;
            goto fail;
        }
    }

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    if ((err = esp_wifi_init(&cfg)) != ESP_OK) goto fail;
    s_wifi_inited = true;
    if ((err = esp_wifi_set_storage(WIFI_STORAGE_RAM)) != ESP_OK) goto fail;
    if ((err = esp_wifi_set_mode(WIFI_MODE_AP)) != ESP_OK) goto fail;

    wifi_config_t ap_config = { 0 };
    size_t ssid_len = strlen(s_ssid);
    memcpy((char *)ap_config.ap.ssid, s_ssid, ssid_len);
    ap_config.ap.ssid_len = ssid_len;
    memcpy((char *)ap_config.ap.password, s_password, sizeof(s_password));
    ap_config.ap.authmode = WIFI_AUTH_WPA2_PSK;
    ap_config.ap.max_connection = 4;
    if ((err = esp_wifi_set_config(WIFI_IF_AP, &ap_config)) != ESP_OK) goto fail;
    if ((err = esp_wifi_start()) != ESP_OK) goto fail;
    s_wifi_started = true;

    /* 等 AP netif 拿到 IP(默认 192.168.4.1),上限 ~1 s */
    esp_netif_ip_info_t ip_info = { 0 };
    for (int i = 0; i < MJ_AP_IP_WAIT_LOOPS; ++i) {
        if (esp_netif_get_ip_info(s_ap_netif, &ip_info) == ESP_OK &&
            ip_info.ip.addr != 0) {
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(MJ_AP_IP_WAIT_MS));
    }
    if (ip_info.ip.addr == 0) {
        err = ESP_ERR_TIMEOUT;
        goto fail;
    }

    /* DHCP Option 114(captive portal URI) */
    if (esp_netif_dhcps_stop(s_ap_netif) != ESP_OK) {
        ESP_LOGW(TAG, "dhcps_stop failed; continue");
    }
    err = esp_netif_dhcps_option(s_ap_netif, ESP_NETIF_OP_SET,
                                 ESP_NETIF_CAPTIVEPORTAL_URI,
                                 (char *)k_captive_uri, strlen(k_captive_uri));
    if (err != ESP_OK) goto fail;
    /* DHCP 服务器起不来 = 手机拿不到 IP,门户形同死页 → 走失败回滚 */
    if (esp_netif_dhcps_start(s_ap_netif) != ESP_OK) {
        ESP_LOGE(TAG, "dhcps_start failed");
        err = ESP_FAIL;
        goto fail;
    }

    /* 探测风暴期间压掉 httpd 解析噪声(官方示例同款) */
    esp_log_level_set("httpd_uri", ESP_LOG_ERROR);
    esp_log_level_set("httpd_txrx", ESP_LOG_ERROR);
    esp_log_level_set("httpd_parse", ESP_LOG_ERROR);

    httpd_config_t httpd_config = HTTPD_DEFAULT_CONFIG();
    httpd_config.lru_purge_enable = true;
    if ((err = httpd_start(&s_httpd, &httpd_config)) != ESP_OK) goto fail;
    /* 单个 URI 注册失败不致命:404 兜底仍会 302 回 / */
    httpd_register_uri_handler(s_httpd, &k_uri_root);
    httpd_register_uri_handler(s_httpd, &k_uri_save);
    httpd_register_uri_handler(s_httpd, &k_uri_g204);
    httpd_register_uri_handler(s_httpd, &k_uri_hotspot);
    httpd_register_uri_handler(s_httpd, &k_uri_connect);
    httpd_register_uri_handler(s_httpd, &k_uri_redirect);
    httpd_register_err_handler(s_httpd, HTTPD_404_NOT_FOUND, webconf_h_404);

    /* captive DNS:所有 A 查询 → AP IP */
    dns_server_config_t dns_config = DNS_SERVER_CONFIG_SINGLE("*", "WIFI_AP_DEF");
    s_dns = start_dns_server(&dns_config);
    if (s_dns == NULL) {
        err = ESP_ERR_NO_MEM;
        goto fail;
    }

    ESP_LOGI(TAG, "captive portal ready at http://%s/ (SSID omitted from log)", MJ_AP_IP);
    return ESP_OK;

fail:
    mj_webconf_stop(); /* 回滚到可重试状态 */
    return err;
}

#endif /* MJ_WEBCONF_HAS_NET */
