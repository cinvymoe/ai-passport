#include "voice_provisioning.h"

#include <errno.h>
#include <stdint.h>
#include <string.h>

#include "esp_err.h"
#include "esp_event.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "esp_wifi_default.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lwip/inet.h"
#include "lwip/sockets.h"
#include "voice_net_parse.h"
#include "voice_web_page.h"

static const char *TAG = "voice_prov";

#define VOICE_PROV_BODY_MAX 511
#define VOICE_PROV_DNS_PORT 53
#define VOICE_PROV_DNS_RX_LEN 256
#define VOICE_PROV_DNS_TX_LEN 320
#define VOICE_PROV_DNS_NAME_MAX 256
#define VOICE_PROV_DNS_TTL 300
#define VOICE_PROV_DNS_POLL_US (200 * 1000)
#define VOICE_PROV_DNS_STACK 3072

typedef struct {
    char ap_ssid[32];
    char ap_password[32];
    char ap_url[48];
    voice_provisioning_save_cb_t save_cb;
    voice_provisioning_saved_cb_t saved_cb;
    void *ctx;
} prov_config_copy_t;

static prov_config_copy_t s_cfg;
static char s_redirect_url[64];
static char s_body[VOICE_PROV_BODY_MAX + 1];
static bool s_active;
static bool s_save_pending;
static bool s_wifi_started;
static esp_netif_t *s_ap_netif;
static httpd_handle_t s_httpd;

typedef struct {
    volatile bool running;
    volatile int sock;
    TaskHandle_t task;
    SemaphoreHandle_t done;
} dns_state_t;

static dns_state_t s_dns = {
    .running = false,
    .sock = -1,
    .task = NULL,
    .done = NULL,
};

/* ------------------------------------------------------------------------- */
/* HTTP handlers                                                             */
/* ------------------------------------------------------------------------- */

static esp_err_t send_html(httpd_req_t *req, const char *status, const char *html)
{
    if (status != NULL) {
        httpd_resp_set_status(req, status);
    }
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_send(req, html, HTTPD_RESP_USE_STRLEN);
}

static esp_err_t send_redirect(httpd_req_t *req)
{
    httpd_resp_set_status(req, "302 Found");
    httpd_resp_set_hdr(req, "Location", s_redirect_url);
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    /* Keep a small body for iOS Captive Network Assistant. */
    return httpd_resp_send(req, "<html><body>Redirect to the setup page</body></html>",
                           HTTPD_RESP_USE_STRLEN);
}

static esp_err_t index_handler(httpd_req_t *req)
{
    return send_html(req, "200 OK", VOICE_WEB_PAGE_INDEX_HTML);
}

static esp_err_t probe_handler(httpd_req_t *req)
{
    return send_redirect(req);
}

static esp_err_t not_found_handler(httpd_req_t *req, httpd_err_code_t err)
{
    (void)err;
    return send_redirect(req);
}

static esp_err_t save_handler(httpd_req_t *req)
{
    if (s_save_pending) {
        return send_html(req, "409 Conflict", VOICE_WEB_PAGE_BUSY_HTML);
    }
    if (req->content_len == 0 || req->content_len > VOICE_PROV_BODY_MAX) {
        return send_html(req, "400 Bad Request", VOICE_WEB_PAGE_ERROR_HTML);
    }

    size_t received = 0;
    int timeouts = 0;
    while (received < req->content_len) {
        int r = httpd_req_recv(req, s_body + received, req->content_len - received);
        if (r == HTTPD_SOCK_ERR_TIMEOUT) {
            if (++timeouts > 3) {
                memset(s_body, 0, sizeof(s_body));
                return send_html(req, "400 Bad Request", VOICE_WEB_PAGE_ERROR_HTML);
            }
            continue;
        }
        if (r <= 0) {
            memset(s_body, 0, sizeof(s_body));
            return send_html(req, "400 Bad Request", VOICE_WEB_PAGE_ERROR_HTML);
        }
        received += (size_t)r;
    }
    s_body[received] = '\0';

    voice_net_form_t form;
    voice_net_parse_result_t parsed = voice_net_form_parse(s_body, received, &form);
    memset(s_body, 0, sizeof(s_body));
    if (parsed != VOICE_NET_PARSE_OK || !form.has_ssid) {
        memset(&form, 0, sizeof(form));
        ESP_LOGW(TAG, "save rejected: bad form");
        return send_html(req, "400 Bad Request", VOICE_WEB_PAGE_ERROR_HTML);
    }

    const char *pass = form.has_pass ? form.pass : "";
    const char *reason = voice_net_validate_credentials(form.ssid, strlen(form.ssid),
                                                        pass, strlen(pass));
    if (reason != NULL) {
        memset(&form, 0, sizeof(form));
        ESP_LOGW(TAG, "save rejected: %s", reason);
        return send_html(req, "400 Bad Request", VOICE_WEB_PAGE_ERROR_HTML);
    }
    if (s_cfg.save_cb == NULL) {
        memset(&form, 0, sizeof(form));
        ESP_LOGE(TAG, "save failed: no save callback");
        return send_html(req, "500 Internal Server Error", VOICE_WEB_PAGE_ERROR_HTML);
    }

    esp_err_t err = s_cfg.save_cb(form.ssid, pass, s_cfg.ctx);
    memset(&form, 0, sizeof(form));
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "save failed: %s", esp_err_to_name(err));
        return send_html(req, "500 Internal Server Error", VOICE_WEB_PAGE_ERROR_HTML);
    }

    s_save_pending = true;
    voice_provisioning_saved_cb_t saved_cb = s_cfg.saved_cb;
    void *ctx = s_cfg.ctx;
    ESP_LOGI(TAG, "credentials saved");

    esp_err_t send_err = send_html(req, "200 OK", VOICE_WEB_PAGE_SUCCESS_HTML);
    if (send_err != ESP_OK) {
        ESP_LOGW(TAG, "success page send failed: %s", esp_err_to_name(send_err));
    }
    if (saved_cb != NULL) {
        saved_cb(ctx);
    }
    return ESP_OK;
}

static const httpd_uri_t s_http_handlers[] = {
    { .uri = "/", .method = HTTP_GET, .handler = index_handler },
    { .uri = "/save", .method = HTTP_POST, .handler = save_handler },
    { .uri = "/generate_204", .method = HTTP_GET, .handler = probe_handler },
    { .uri = "/gen_204", .method = HTTP_GET, .handler = probe_handler },
    { .uri = "/hotspot-detect.html", .method = HTTP_GET, .handler = probe_handler },
    { .uri = "/library/test/success.html", .method = HTTP_GET, .handler = probe_handler },
    { .uri = "/ncsi.txt", .method = HTTP_GET, .handler = probe_handler },
    { .uri = "/connecttest.txt", .method = HTTP_GET, .handler = probe_handler },
    { .uri = "/redirect", .method = HTTP_GET, .handler = probe_handler },
    { .uri = "/canonical.html", .method = HTTP_GET, .handler = probe_handler },
    { .uri = "/success.txt", .method = HTTP_GET, .handler = probe_handler },
    { .uri = "/fwlink/", .method = HTTP_GET, .handler = probe_handler },
    { .uri = "/kindle-wifi/wifistub.html", .method = HTTP_GET, .handler = probe_handler },
    { .uri = "/mobile/status.php", .method = HTTP_GET, .handler = probe_handler },
    { .uri = "/captiveportal", .method = HTTP_GET, .handler = probe_handler },
};

/* ------------------------------------------------------------------------- */
/* Minimal DNS responder (UDP 53)                                            */
/* ------------------------------------------------------------------------- */

static bool dns_parse_qname(const uint8_t *pkt, size_t pkt_len, size_t off,
                            uint8_t *out, size_t out_cap,
                            size_t *out_len, size_t *next_off)
{
    size_t cur = off;
    size_t end = 0;
    size_t out_n = 0;
    size_t jumps = 0;
    bool jumped = false;

    while (true) {
        if (cur >= pkt_len) {
            return false;
        }
        uint8_t b = pkt[cur];
        if (b == 0) {
            if (out_n + 1 > out_cap) {
                return false;
            }
            out[out_n++] = 0;
            if (!jumped) {
                end = cur + 1;
            }
            break;
        }
        if ((b & 0xC0) == 0xC0) {
            if (cur + 1 >= pkt_len) {
                return false;
            }
            uint16_t ptr = (uint16_t)(((uint16_t)(b & 0x3F) << 8) | pkt[cur + 1]);
            if (ptr >= pkt_len || ++jumps > 16) {
                return false;
            }
            if (!jumped) {
                end = cur + 2;
                jumped = true;
            }
            cur = ptr;
            continue;
        }
        if ((b & 0xC0) != 0) {
            return false; /* reserved label type */
        }
        size_t label_len = b;
        if (cur + 1 + label_len > pkt_len) {
            return false;
        }
        if (out_n + 1 + label_len + 1 > out_cap) {
            return false;
        }
        out[out_n++] = (uint8_t)label_len;
        memcpy(out + out_n, pkt + cur + 1, label_len);
        out_n += label_len;
        cur += 1 + label_len;
    }

    *out_len = out_n;
    *next_off = end;
    return true;
}

static bool dns_build_reply(const uint8_t *rx, size_t rx_len,
                            uint8_t *tx, size_t tx_cap, size_t *tx_len)
{
    if (rx_len < 12) {
        return false;
    }
    uint16_t qflags = (uint16_t)(((uint16_t)rx[2] << 8) | rx[3]);
    uint16_t qdcount = (uint16_t)(((uint16_t)rx[4] << 8) | rx[5]);
    if ((qflags & 0x8000u) != 0 || ((qflags >> 11) & 0x0Fu) != 0 || qdcount != 1) {
        return false;
    }

    uint8_t qname[VOICE_PROV_DNS_NAME_MAX];
    size_t qname_len = 0;
    size_t after_name = 0;
    if (!dns_parse_qname(rx, rx_len, 12, qname, sizeof(qname), &qname_len, &after_name)) {
        return false;
    }
    if (after_name + 4 > rx_len) {
        return false;
    }
    uint16_t qtype = (uint16_t)(((uint16_t)rx[after_name] << 8) | rx[after_name + 1]);
    uint16_t qclass = (uint16_t)(((uint16_t)rx[after_name + 2] << 8) | rx[after_name + 3]);

    bool answer_a = (qtype == 1 && qclass == 1);
    size_t need = 12 + qname_len + 4 + (answer_a ? 16 : 0);
    if (need > tx_cap) {
        return false;
    }

    memset(tx, 0, 12);
    tx[0] = rx[0];
    tx[1] = rx[1];
    uint16_t rflags = (uint16_t)(0x8000u | (qflags & 0x0100u) | 0x0080u);
    tx[2] = (uint8_t)(rflags >> 8);
    tx[3] = (uint8_t)(rflags & 0xFFu);
    tx[4] = 0;
    tx[5] = 1;
    tx[6] = 0;
    tx[7] = answer_a ? 1 : 0;

    size_t off = 12;
    memcpy(tx + off, qname, qname_len);
    off += qname_len;
    tx[off++] = (uint8_t)(qtype >> 8);
    tx[off++] = (uint8_t)(qtype & 0xFFu);
    tx[off++] = (uint8_t)(qclass >> 8);
    tx[off++] = (uint8_t)(qclass & 0xFFu);

    if (answer_a) {
        tx[off++] = 0xC0;
        tx[off++] = 0x0C; /* pointer to question name */
        tx[off++] = 0x00;
        tx[off++] = 0x01; /* A */
        tx[off++] = 0x00;
        tx[off++] = 0x01; /* IN */
        tx[off++] = (uint8_t)(VOICE_PROV_DNS_TTL >> 24);
        tx[off++] = (uint8_t)(VOICE_PROV_DNS_TTL >> 16);
        tx[off++] = (uint8_t)(VOICE_PROV_DNS_TTL >> 8);
        tx[off++] = (uint8_t)(VOICE_PROV_DNS_TTL & 0xFFu);
        tx[off++] = 0x00;
        tx[off++] = 0x04; /* rdlength */
        tx[off++] = 192;
        tx[off++] = 168;
        tx[off++] = 4;
        tx[off++] = 1;
    }

    *tx_len = off;
    return true;
}

static void dns_task(void *arg)
{
    (void)arg;
    static uint8_t rx[VOICE_PROV_DNS_RX_LEN];
    static uint8_t tx[VOICE_PROV_DNS_TX_LEN];

    while (s_dns.running) {
        struct sockaddr_in from;
        socklen_t from_len = sizeof(from);
        ssize_t n = recvfrom(s_dns.sock, rx, sizeof(rx), 0,
                             (struct sockaddr *)&from, &from_len);
        if (n < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) {
                continue;
            }
            if (!s_dns.running) {
                break;
            }
            vTaskDelay(pdMS_TO_TICKS(20));
            continue;
        }
        if (n > 0) {
            size_t reply_len = 0;
            if (dns_build_reply(rx, (size_t)n, tx, sizeof(tx), &reply_len)) {
                (void)sendto(s_dns.sock, tx, reply_len, 0,
                             (struct sockaddr *)&from, from_len);
            }
        }
    }

    s_dns.task = NULL;
    xSemaphoreGive(s_dns.done);
    vTaskDelete(NULL);
}

static void dns_stop(void)
{
    if (s_dns.task != NULL) {
        s_dns.running = false;
        if (xSemaphoreTake(s_dns.done, pdMS_TO_TICKS(1500)) != pdTRUE) {
            ESP_LOGW(TAG, "DNS task stop timeout");
            /* Closing the socket is a last resort to unblock recvfrom(). */
            if (s_dns.sock >= 0) {
                close(s_dns.sock);
                s_dns.sock = -1;
            }
            if (xSemaphoreTake(s_dns.done, pdMS_TO_TICKS(1000)) != pdTRUE) {
                ESP_LOGE(TAG, "DNS task did not stop; keeping sync objects");
                return;
            }
        }
        s_dns.task = NULL;
    }
    if (s_dns.sock >= 0) {
        close(s_dns.sock);
        s_dns.sock = -1;
    }
    if (s_dns.done != NULL) {
        vSemaphoreDelete(s_dns.done);
        s_dns.done = NULL;
    }
    s_dns.running = false;
}

static size_t bounded_strlen(const char *s, size_t cap)
{
    const char *end = (const char *)memchr(s, '\0', cap);
    return end != NULL ? (size_t)(end - s) : cap;
}

static esp_err_t dns_start(void)
{
    dns_stop();

    s_dns.done = xSemaphoreCreateBinary();
    if (s_dns.done == NULL) {
        ESP_LOGE(TAG, "dns semaphore create failed: %s", esp_err_to_name(ESP_ERR_NO_MEM));
        return ESP_ERR_NO_MEM;
    }
    int fd = socket(AF_INET, SOCK_DGRAM, IPPROTO_IP);
    if (fd < 0) {
        ESP_LOGE(TAG, "dns socket failed: errno=%d", errno);
        vSemaphoreDelete(s_dns.done);
        s_dns.done = NULL;
        return ESP_FAIL;
    }

    int reuse = 1;
    (void)setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));
    struct timeval tv;
    tv.tv_sec = 0;
    tv.tv_usec = VOICE_PROV_DNS_POLL_US;
    (void)setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(VOICE_PROV_DNS_PORT);
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        int bind_errno = errno;
        ESP_LOGE(TAG, "dns bind port %d failed: errno=%d", VOICE_PROV_DNS_PORT, bind_errno);
        close(fd);
        vSemaphoreDelete(s_dns.done);
        s_dns.done = NULL;
        return ESP_FAIL;
    }

    s_dns.sock = fd;
    s_dns.running = true;
    if (xTaskCreate(dns_task, "voice_dns", VOICE_PROV_DNS_STACK, NULL, 4, &s_dns.task) != pdPASS) {
        s_dns.running = false;
        s_dns.task = NULL;
        close(fd);
        s_dns.sock = -1;
        vSemaphoreDelete(s_dns.done);
        s_dns.done = NULL;
        ESP_LOGE(TAG, "dns task create failed: %s", esp_err_to_name(ESP_ERR_NO_MEM));
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

/* ------------------------------------------------------------------------- */
/* Start / stop                                                              */
/* ------------------------------------------------------------------------- */

static void provisioning_cleanup(void)
{
    if (s_httpd != NULL) {
        esp_err_t stop_err = httpd_stop(s_httpd);
        if (stop_err != ESP_OK) {
            ESP_LOGW(TAG, "httpd stop failed: %s", esp_err_to_name(stop_err));
        }
        s_httpd = NULL;
    }
    dns_stop();
    if (s_wifi_started) {
        esp_err_t stop_err = esp_wifi_stop();
        if (stop_err != ESP_OK) {
            ESP_LOGW(TAG, "wifi stop failed: %s", esp_err_to_name(stop_err));
        }
        s_wifi_started = false;
    }
    if (s_ap_netif != NULL) {
        esp_netif_destroy_default_wifi(s_ap_netif);
        s_ap_netif = NULL;
    }
    esp_err_t mode_err = esp_wifi_set_mode(WIFI_MODE_STA);
    if (mode_err != ESP_OK) {
        ESP_LOGW(TAG, "wifi restore STA mode failed: %s", esp_err_to_name(mode_err));
    }
    memset(s_body, 0, sizeof(s_body));
    s_active = false;
    s_save_pending = false;
}

static esp_err_t copy_config(const voice_provisioning_config_t *cfg)
{
    if (cfg == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    size_t ssid_len = bounded_strlen(cfg->ap_ssid, sizeof(cfg->ap_ssid));
    size_t pass_len = bounded_strlen(cfg->ap_password, sizeof(cfg->ap_password));
    size_t url_len = bounded_strlen(cfg->ap_url, sizeof(cfg->ap_url));
    if (ssid_len == 0 || ssid_len >= sizeof(cfg->ap_ssid)) {
        return ESP_ERR_INVALID_ARG;
    }
    if (pass_len != 0 && (pass_len < 8 || pass_len >= sizeof(cfg->ap_password))) {
        return ESP_ERR_INVALID_ARG;
    }
    if (url_len == 0 || url_len >= sizeof(cfg->ap_url) ||
        url_len >= sizeof(s_redirect_url) - 1) {
        return ESP_ERR_INVALID_ARG;
    }

    memset(&s_cfg, 0, sizeof(s_cfg));
    memcpy(s_cfg.ap_ssid, cfg->ap_ssid, ssid_len);
    memcpy(s_cfg.ap_password, cfg->ap_password, pass_len);
    memcpy(s_cfg.ap_url, cfg->ap_url, url_len);
    s_cfg.save_cb = cfg->save_cb;
    s_cfg.saved_cb = cfg->saved_cb;
    s_cfg.ctx = cfg->ctx;

    memcpy(s_redirect_url, cfg->ap_url, url_len);
    if (s_redirect_url[url_len - 1] != '/') {
        s_redirect_url[url_len++] = '/';
    }
    s_redirect_url[url_len] = '\0';
    return ESP_OK;
}

esp_err_t voice_provisioning_start(const voice_provisioning_config_t *cfg)
{
    const char *step = "config";

    if (s_active) {
        ESP_LOGW(TAG, "provisioning already active: %s", esp_err_to_name(ESP_ERR_INVALID_STATE));
        return ESP_ERR_INVALID_STATE;
    }
    esp_err_t err = copy_config(cfg);
    if (err != ESP_OK) {
        goto fail;
    }

    esp_log_level_set("httpd_uri", ESP_LOG_ERROR);
    esp_log_level_set("httpd_txrx", ESP_LOG_ERROR);
    esp_log_level_set("httpd_parse", ESP_LOG_ERROR);

    s_ap_netif = esp_netif_create_default_wifi_ap();
    if (s_ap_netif == NULL) {
        err = ESP_ERR_NO_MEM;
        step = "create AP netif";
        goto fail;
    }

    step = "set wifi mode APSTA";
    err = esp_wifi_set_mode(WIFI_MODE_APSTA);
    if (err != ESP_OK) {
        goto fail;
    }

    wifi_config_t ap_cfg;
    memset(&ap_cfg, 0, sizeof(ap_cfg));
    size_t ssid_len = strlen(s_cfg.ap_ssid);
    size_t pass_len = strlen(s_cfg.ap_password);
    memcpy(ap_cfg.ap.ssid, s_cfg.ap_ssid, ssid_len);
    ap_cfg.ap.ssid_len = (uint8_t)ssid_len;
    if (pass_len > 0) {
        memcpy(ap_cfg.ap.password, s_cfg.ap_password, pass_len);
        ap_cfg.ap.authmode = WIFI_AUTH_WPA2_PSK;
    } else {
        ap_cfg.ap.authmode = WIFI_AUTH_OPEN;
    }
    ap_cfg.ap.channel = 1;
    ap_cfg.ap.max_connection = 4;
    ap_cfg.ap.pmf_cfg.required = false;
    step = "set AP wifi config";
    err = esp_wifi_set_config(WIFI_IF_AP, &ap_cfg);
    if (err != ESP_OK) {
        goto fail;
    }

    esp_netif_ip_info_t ip_info;
    memset(&ip_info, 0, sizeof(ip_info));
    step = "parse AP IP address";
    err = esp_netif_str_to_ip4("192.168.4.1", &ip_info.ip);
    if (err != ESP_OK) {
        goto fail;
    }
    step = "parse AP netmask";
    err = esp_netif_str_to_ip4("255.255.255.0", &ip_info.netmask);
    if (err != ESP_OK) {
        goto fail;
    }
    step = "parse AP gateway";
    err = esp_netif_str_to_ip4("192.168.4.1", &ip_info.gw);
    if (err != ESP_OK) {
        goto fail;
    }

    esp_err_t dhcps_stop_err = esp_netif_dhcps_stop(s_ap_netif);
    if (dhcps_stop_err != ESP_OK && dhcps_stop_err != ESP_ERR_ESP_NETIF_DHCP_ALREADY_STOPPED) {
        ESP_LOGW(TAG, "dhcp server stop failed: %s", esp_err_to_name(dhcps_stop_err));
    }
    step = "set AP IP info";
    err = esp_netif_set_ip_info(s_ap_netif, &ip_info);
    if (err != ESP_OK) {
        goto fail;
    }
    step = "set captive portal URI";
    err = esp_netif_dhcps_option(s_ap_netif, ESP_NETIF_OP_SET,
                                 ESP_NETIF_CAPTIVEPORTAL_URI,
                                 s_redirect_url, strlen(s_redirect_url));
    if (err != ESP_OK) {
        goto fail;
    }
    step = "start DHCP server";
    err = esp_netif_dhcps_start(s_ap_netif);
    if (err != ESP_OK && err != ESP_ERR_ESP_NETIF_DHCP_ALREADY_STARTED) {
        goto fail;
    }

    step = "start wifi";
    err = esp_wifi_start();
    if (err != ESP_OK) {
        goto fail;
    }
    s_wifi_started = true;

    step = "start DNS server";
    err = dns_start();
    if (err != ESP_OK) {
        goto fail;
    }

    httpd_config_t http_cfg = HTTPD_DEFAULT_CONFIG();
    http_cfg.server_port = 80;
    http_cfg.stack_size = 4096;
    http_cfg.max_uri_handlers = 16;
    http_cfg.max_open_sockets = 4;
    http_cfg.lru_purge_enable = true;
    step = "start HTTP server";
    err = httpd_start(&s_httpd, &http_cfg);
    if (err != ESP_OK) {
        s_httpd = NULL;
        goto fail;
    }
    step = "register URI handler";
    for (size_t i = 0; i < sizeof(s_http_handlers) / sizeof(s_http_handlers[0]); i++) {
        err = httpd_register_uri_handler(s_httpd, &s_http_handlers[i]);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "register uri failed: %s: %s", s_http_handlers[i].uri,
                     esp_err_to_name(err));
            goto fail;
        }
    }
    step = "register 404 handler";
    err = httpd_register_err_handler(s_httpd, HTTPD_404_NOT_FOUND, not_found_handler);
    if (err != ESP_OK) {
        goto fail;
    }

    s_save_pending = false;
    s_active = true;
    ESP_LOGI(TAG, "provisioning started");
    return ESP_OK;

fail:
    ESP_LOGE(TAG, "provisioning start failed at %s: %s", step, esp_err_to_name(err));
    provisioning_cleanup();
    memset(&s_cfg, 0, sizeof(s_cfg));
    return err;
}

esp_err_t voice_provisioning_stop(void)
{
    provisioning_cleanup();
    memset(&s_cfg, 0, sizeof(s_cfg));
    return ESP_OK;
}

bool voice_provisioning_is_active(void)
{
    return s_active;
}

bool voice_provisioning_is_pending(void)
{
    return s_save_pending;
}
