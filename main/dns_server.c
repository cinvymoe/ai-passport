/*
 * SPDX-FileCopyrightText: 2021-2023 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Unlicense OR CC0-1.0
 *
 * dns_server —— 移植自 ESP-IDF v5.5.3
 * examples/protocols/http_server/captive_portal/components/dns_server
 * (仓库依赖策略要求外部组件入树,零 esp-registry 依赖)。
 *
 * 相对示例的本地修改:
 *   1. 停止路径改为"接收超时 + 应答信号量":示例用 vTaskDelete 强杀任务,
 *      会遗留 UDP 套接字;配网会话反复进出,泄漏会耗尽 fd。
 *   2. 应答规则命中时读取 entry[i].ip(示例误读 entry[0])。
 *   3. 每包日志降为 DEBUG,避免探测风暴刷屏。
 *   4. 解答数按实际写入的 A 记录累计;非 A 查询(如 AAAA)返回 NOERROR
 *      且 ANCOUNT=0。示例把 qd_count 预置为解答数并预留解答区,未命中
 *      规则时留下全零伪解答,现代手机解析器可能判为畸形应答而重试。
 */

#include <sys/param.h>
#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <unistd.h>

#include "esp_log.h"
#include "esp_check.h"
#include "esp_netif.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"

#include "lwip/err.h"
#include "lwip/sockets.h"
#include "lwip/sys.h"
#include "lwip/netdb.h"

#include "dns_server.h"

#define DNS_PORT (53)
#define DNS_MAX_LEN (256)
#define DNS_RX_LEN (128)

/* recvfrom 轮询周期:决定 stop 的最大等待;200 ms 足够轻。 */
#define DNS_POLL_TIMEOUT_US (200 * 1000)

#define OPCODE_MASK (0x7800)
#define QR_FLAG (1 << 7)
#define QD_TYPE_A (0x0001)
#define ANS_TTL_SEC (300)

static const char *TAG = "webconf_dns";

// DNS Header Packet
typedef struct __attribute__((__packed__))
{
    uint16_t id;
    uint16_t flags;
    uint16_t qd_count;
    uint16_t an_count;
    uint16_t ns_count;
    uint16_t ar_count;
} dns_header_t;

// DNS Question Packet
typedef struct {
    uint16_t type;
    uint16_t class;
} dns_question_t;

// DNS Answer Packet
typedef struct __attribute__((__packed__))
{
    uint16_t ptr_offset;
    uint16_t type;
    uint16_t class;
    uint32_t ttl;
    uint16_t addr_len;
    uint32_t ip_addr;
} dns_answer_t;

// DNS server handle
struct dns_server_handle {
    volatile bool started;
    TaskHandle_t task;
    SemaphoreHandle_t done;   /* 任务退出前 give,stop 以此同步回收 */
    volatile int sock;        /* 任务持有;-1 表示已关闭 */
    int num_of_entries;
    dns_entry_pair_t entry[];
};

/*
    Parse the name from the packet from the DNS name format to a regular .-seperated name
    returns the pointer to the next part of the packet
*/
static char *parse_dns_name(char *raw_name, char *parsed_name, size_t parsed_name_max_len)
{
    char *label = raw_name;
    char *name_itr = parsed_name;
    int name_len = 0;

    do {
        int sub_name_len = *label;
        // (len + 1) since we are adding  a '.'
        name_len += (sub_name_len + 1);
        if (name_len > (int)parsed_name_max_len) {
            return NULL;
        }

        // Copy the sub name that follows the the label
        memcpy(name_itr, label + 1, sub_name_len);
        name_itr[sub_name_len] = '.';
        name_itr += (sub_name_len + 1);
        label += sub_name_len + 1;
    } while (*label != 0);

    // Terminate the final string, replacing the last '.'
    parsed_name[name_len - 1] = '\0';
    // Return pointer to first char after the name
    return label + 1;
}

// Parses the DNS request and prepares a DNS response with the IP of the softAP
static int parse_dns_request(char *req, size_t req_len, char *dns_reply, size_t dns_reply_max_len, dns_server_handle_t h)
{
    if (req_len > dns_reply_max_len) {
        return -1;
    }

    // Prepare the reply
    memset(dns_reply, 0, dns_reply_max_len);
    memcpy(dns_reply, req, req_len);

    // Endianess of NW packet different from chip
    dns_header_t *header = (dns_header_t *)dns_reply;
    ESP_LOGD(TAG, "DNS query with header id: 0x%X, flags: 0x%X, qd_count: %d",
             ntohs(header->id), ntohs(header->flags), ntohs(header->qd_count));

    // Not a standard query
    if ((header->flags & OPCODE_MASK) != 0) {
        return 0;
    }

    // Set question response flag
    header->flags |= QR_FLAG;

    uint16_t qd_count = ntohs(header->qd_count);
    /* 解答数按实际写入的 A 记录累计;非 A 查询(如 AAAA)保持空解答(NOERROR)。 */
    header->an_count = 0;

    int reply_len = req_len;
    if (reply_len > (int)dns_reply_max_len) {
        return -1;
    }

    // Pointer to current answer and question
    char *cur_ans_ptr = dns_reply + req_len;
    char *cur_qd_ptr = dns_reply + sizeof(dns_header_t);
    char name[128];

    // Respond to all questions based on configured rules
    for (int qd_i = 0; qd_i < qd_count; qd_i++) {
        char *name_end_ptr = parse_dns_name(cur_qd_ptr, name, sizeof(name));
        if (name_end_ptr == NULL) {
            ESP_LOGD(TAG, "Failed to parse DNS question: %s", cur_qd_ptr);
            return -1;
        }

        dns_question_t *question = (dns_question_t *)(name_end_ptr);
        uint16_t qd_type = ntohs(question->type);
        uint16_t qd_class = ntohs(question->class);

        ESP_LOGD(TAG, "Received type: %d | Class: %d | Question for: %s", qd_type, qd_class, name);

        if (qd_type == QD_TYPE_A) {
            esp_ip4_addr_t ip = { .addr = IPADDR_ANY };
            // Check the configured rules to decide whether to answer this question or not
            for (int i = 0; i < h->num_of_entries; ++i) {
                // check if the name either corresponds to the entry, or if we should answer to all queries ("*")
                if (strcmp(h->entry[i].name, "*") == 0 || strcmp(h->entry[i].name, name) == 0) {
                    if (h->entry[i].if_key) {
                        esp_netif_ip_info_t ip_info;
                        esp_netif_get_ip_info(esp_netif_get_handle_from_ifkey(h->entry[i].if_key), &ip_info);
                        ip.addr = ip_info.ip.addr;
                        break;
                    } else if (h->entry[i].ip.addr != IPADDR_ANY) {
                        ip.addr = h->entry[i].ip.addr;
                        break;
                    }
                }
            }
            // 无规则命中:该问题保持无解答(NOERROR),不写伪解答
            if (ip.addr != IPADDR_ANY) {
                if (reply_len + (int)sizeof(dns_answer_t) > (int)dns_reply_max_len) {
                    return -1;
                }
                dns_answer_t *answer = (dns_answer_t *)cur_ans_ptr;

                answer->ptr_offset = htons(0xC000 | (cur_qd_ptr - dns_reply));
                answer->type = htons(qd_type);
                answer->class = htons(qd_class);
                answer->ttl = htonl(ANS_TTL_SEC);
                answer->addr_len = htons(sizeof(ip.addr));
                answer->ip_addr = ip.addr;

                cur_ans_ptr += sizeof(dns_answer_t);
                reply_len += sizeof(dns_answer_t);
                header->an_count = htons((uint16_t)(ntohs(header->an_count) + 1));

                ESP_LOGD(TAG, "Answer with PTR offset: 0x%" PRIX16 " and IP 0x%" PRIX32, ntohs(answer->ptr_offset), ip.addr);
            }
        }

        /* 指向下一个问题(单问题查询只跑一轮) */
        cur_qd_ptr = name_end_ptr + sizeof(dns_question_t);
    }
    return reply_len;
}

/*
    Sets up a socket and listen for DNS queries,
    replies to all type A queries with the IP of the softAP.
    Exits within DNS_POLL_TIMEOUT_US after handle->started turns false.
*/
static void dns_server_task(void *pvParameters)
{
    dns_server_handle_t handle = pvParameters;

    int sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_IP);
    handle->sock = sock;
    if (sock < 0) {
        ESP_LOGE(TAG, "Unable to create socket: errno %d", errno);
        goto exit;
    }

    struct sockaddr_in dest_addr;
    dest_addr.sin_addr.s_addr = htonl(INADDR_ANY);
    dest_addr.sin_family = AF_INET;
    dest_addr.sin_port = htons(DNS_PORT);
    if (bind(sock, (struct sockaddr *)&dest_addr, sizeof(dest_addr)) < 0) {
        ESP_LOGE(TAG, "Socket unable to bind: errno %d", errno);
        goto exit;
    }

    struct timeval rx_tv = {
        .tv_sec = 0,
        .tv_usec = DNS_POLL_TIMEOUT_US,
    };
    setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &rx_tv, sizeof(rx_tv));

    char rx_buffer[DNS_RX_LEN];
    while (handle->started) {
        struct sockaddr_in6 source_addr; // Large enough for both IPv4 or IPv6
        socklen_t socklen = sizeof(source_addr);
        int len = recvfrom(sock, rx_buffer, sizeof(rx_buffer) - 1, 0, (struct sockaddr *)&source_addr, &socklen);
        if (len <= 0) {
            /* 接收超时或瞬时错误:回轮询头检查 started,不记录噪声日志 */
            continue;
        }
        // Null-terminate whatever we received and treat like a string...
        rx_buffer[len] = 0;

        char reply[DNS_MAX_LEN];
        int reply_len = parse_dns_request(rx_buffer, len, reply, DNS_MAX_LEN, handle);
        if (reply_len <= 0) {
            ESP_LOGD(TAG, "Failed to prepare a DNS reply");
            continue;
        }
        int err = sendto(sock, reply, reply_len, 0, (struct sockaddr *)&source_addr, sizeof(source_addr));
        if (err < 0) {
            ESP_LOGD(TAG, "Error occurred during sending: errno %d", errno);
        }
    }

exit:
    if (handle->sock >= 0) {
        shutdown(handle->sock, 0);
        close(handle->sock);
        handle->sock = -1;
    }
    xSemaphoreGive(handle->done);
    vTaskDelete(NULL);
}

dns_server_handle_t start_dns_server(dns_server_config_t *config)
{
    dns_server_handle_t handle = calloc(1, sizeof(struct dns_server_handle) + config->num_of_entries * sizeof(dns_entry_pair_t));
    ESP_RETURN_ON_FALSE(handle, NULL, TAG, "Failed to allocate dns server handle");

    handle->started = true;
    handle->sock = -1;
    handle->num_of_entries = config->num_of_entries;
    memcpy(handle->entry, config->item, config->num_of_entries * sizeof(dns_entry_pair_t));

    handle->done = xSemaphoreCreateBinary();
    if (handle->done == NULL) {
        free(handle);
        ESP_RETURN_ON_FALSE(false, NULL, TAG, "Failed to allocate dns stop semaphore");
    }

    if (xTaskCreate(dns_server_task, "dns_server", 4096, handle, 5, &handle->task) != pdPASS) {
        vSemaphoreDelete(handle->done);
        free(handle);
        ESP_RETURN_ON_FALSE(false, NULL, TAG, "Failed to create dns server task");
    }
    return handle;
}

void stop_dns_server(dns_server_handle_t handle)
{
    if (handle == NULL) {
        return;
    }
    handle->started = false;
    if (handle->sock >= 0) {
        /* 提前唤醒 recvfrom,不必等满轮询周期 */
        shutdown((int)handle->sock, 0);
    }
    if (xSemaphoreTake(handle->done, pdMS_TO_TICKS(2000)) != pdTRUE) {
        /* 兜底:与示例行为一致,强删任务(套接字可能遗留,正常路径不会走到) */
        ESP_LOGE(TAG, "dns_server task did not acknowledge stop; deleting");
        vTaskDelete(handle->task);
    }
    vSemaphoreDelete(handle->done);
    free(handle);
}
