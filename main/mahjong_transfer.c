// main/mahjong_transfer.c —— 麻将近距划转的 ESP-NOW 传输层(任务 T4)。
// 广播信道 1;接收回调(esp_now 任务上下文)只做 rssi 提取、解码、入队,
// 用户回调统一由专属 worker 任务交付,保证无线电上下文非阻塞。
// 调用方(页面 start)须先完成 demo_radio_nvs_prepare() +
// demo_radio_network_prepare();本模块不重复初始化 NVS/netif。
#include "mahjong_transfer.h"

#include "esp_log.h"
#include "esp_now.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include <stdbool.h>
#include <stdint.h>

static const char *TAG = "mj_transfer";

#define MJ_XFER_QUEUE_DEPTH         4     /* 事件环容量(tasks.md 规定) */
#define MJ_XFER_RING_SLOTS          (MJ_XFER_QUEUE_DEPTH + 1)
                                          /* 多留 1 槽区分满/空,保持无锁 SPSC */
#define MJ_XFER_STACK_SIZE          5120  /* worker 栈 5 KB(tasks.md 规定) */
#define MJ_XFER_PRIORITY            4
#define MJ_TRANSFER_STOP_TIMEOUT_MS 2000  /* worker 退出握手超时,同 demo_audio */
#define MJ_FRAME_BUF_LEN            30    /* OFFER/COMMITTED 最大帧长(mahjong_proto.c) */
#define MJ_ADJUST_BUF_LEN           32    /* ADJUST 最大帧长(T3,mahjong_proto.c) */

#define WORKER_NOTIFY_EVENT 1
#define WORKER_NOTIFY_STOP  2

/* 深度 4 的事件环:单生产者(esp_now 接收回调,Wi-Fi 任务上下文)对
 * 单消费者(worker 任务)。head 仅由生产者写、tail 仅由消费者写,
 * 均为单个 volatile 字节的原子写,SPSC 无锁安全。 */
static mj_transfer_event_t s_ring[MJ_XFER_RING_SLOTS];
static volatile uint8_t s_ring_head;
static volatile uint8_t s_ring_tail;

static TaskHandle_t s_worker;
static SemaphoreHandle_t s_stopped;
static mj_transfer_cb_t s_cb;
static void *s_user;
static volatile bool s_active;

static bool s_wifi_inited;
static bool s_wifi_started;
static bool s_espnow_inited;
static bool s_recv_registered;
static bool s_send_registered;

/* 广播对端:send/adjust 两条发送路径共用 */
static const uint8_t s_broadcast[ESP_NOW_ETH_ALEN] = {
    0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
};

static void event_push(const mj_transfer_event_t *ev)
{
    uint8_t head = s_ring_head;
    uint8_t next = (uint8_t)((head + 1) % MJ_XFER_RING_SLOTS);
    if (next == s_ring_tail) {
        /* 环满:丢最新帧。满说明消费者(用户回调)已停顿,保住已入队
         * 事件的 FIFO 顺序更利于页面状态一致;且发送方 COMMITTED 会重发,
         * 丢失的最新帧可自愈。不选丢最旧:那需要生产者去动消费者的
         * tail 指针,会破坏上述无锁 SPSC 不变式。 */
        return;
    }
    s_ring[head] = *ev;
    s_ring_head = next;
}

static bool event_pop(mj_transfer_event_t *out)
{
    uint8_t tail = s_ring_tail;
    if (tail == s_ring_head) return false;
    *out = s_ring[tail];
    s_ring_tail = (uint8_t)((tail + 1) % MJ_XFER_RING_SLOTS);
    return true;
}

/* 交付当前缓冲的全部事件给用户回调。
 * host 测试注(demo_runtime 限制):完整任务运行只能由 STOP 通知驱动,
 * 事件交付可由测试直接调用本函数模拟 worker 出队(仿 audio 测试直调
 * record_and_play 的做法)。 */
static void mj_dispatch_pending(void)
{
    mj_transfer_cb_t cb = s_cb;
    void *user = s_user;
    mj_transfer_event_t ev;
    while (event_pop(&ev)) {
        if (cb) cb(&ev, user);
    }
}

/* esp_now 接收回调:运行在 Wi-Fi 任务上下文,只做短平快操作。
 * 停机竞态安全性依赖以下平台不变式(修改任一项须重审 stop 路径):
 * 单核 ESP32-C3;Wi-Fi 任务优先级高于 stop 调用者与 worker;
 * 本回调从不阻塞/让出,故相对 stop 侧为原子。 */
static void on_espnow_recv(const esp_now_recv_info_t *info,
                           const uint8_t *data, int len)
{
    if (!s_active || !s_worker || !info || !info->rx_ctrl || !data || len < 0) return;
    int8_t rssi = info->rx_ctrl->rssi;
    if (rssi >= 0) return; /* W1 审查 #4:rssi >= 0 视为无效测量,整帧丢弃 */
    mj_transfer_event_t ev;
    /* 按帧型分支解码(T3):先 OFFER/COMMITTED,再 ADJUST;都不合法即坏帧丢弃 */
    if (mj_frame_decode(data, (size_t)len, &ev.u.frame)) {
        ev.kind = MJ_XFER_FRAME;
    } else if (mj_proto_decode_adjust(data, (size_t)len, &ev.u.adjust)) {
        ev.kind = MJ_XFER_ADJUST;
    } else {
        return; /* 坏帧丢弃 */
    }
    ev.rssi_dbm = rssi;
    event_push(&ev);
    xTaskNotify(s_worker, WORKER_NOTIFY_EVENT, eSetValueWithOverwrite);
}

static void on_espnow_send(const esp_now_send_info_t *tx_info, esp_now_send_status_t status)
{
    /* 发送状态不参与协议可靠性(页面层用超时 + 重发兜底),仅留观测点。
     * IDF 5.5.3 形式:tx_info->des_addr 可用于区分目标(本模块只用广播,不读)。 */
    (void)tx_info;
    (void)status;
}

static void mj_worker(void *arg)
{
    (void)arg;
    for (;;) {
        uint32_t note = 0;
        if (xTaskNotifyWait(0, UINT32_MAX, &note, portMAX_DELAY) != pdTRUE) continue;
        if (note == WORKER_NOTIFY_STOP) break; /* 停机即退出,陈旧事件直接作废 */
        mj_dispatch_pending();
    }
    /* 与 demo_audio 相同的握手:先应答再驻留;此后不碰任何共享状态,
     * 句柄仍有效,由 stop 的持有者在收到应答后 vTaskDelete。 */
    xSemaphoreGive(s_stopped);
    for (;;) vTaskSuspend(NULL);
}

/* 逆序释放无线电资源;start 失败回滚与 stop 收尾共用。
 * 广播 peer 无需单独删除,esp_now_deinit 会移除全部 peer。 */
static void transfer_stack_stop(void)
{
    if (s_send_registered) {
        esp_now_unregister_send_cb();
        s_send_registered = false;
    }
    if (s_recv_registered) {
        esp_now_unregister_recv_cb();
        s_recv_registered = false;
    }
    if (s_espnow_inited) {
        esp_now_deinit();
        s_espnow_inited = false;
    }
    if (s_wifi_started) {
        esp_wifi_stop();
        s_wifi_started = false;
    }
    if (s_wifi_inited) {
        esp_wifi_deinit();
        s_wifi_inited = false;
    }
}

esp_err_t mj_transfer_start(mj_transfer_cb_t cb, void *user)
{
    if (s_active || s_worker) return ESP_ERR_INVALID_STATE;
    if (!cb) return ESP_ERR_INVALID_ARG;

    s_ring_head = s_ring_tail = 0;
    s_cb = cb;
    s_user = user;

    esp_err_t err;
    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    if ((err = esp_wifi_init(&cfg)) != ESP_OK) goto fail;
    s_wifi_inited = true;
    if ((err = esp_wifi_set_storage(WIFI_STORAGE_RAM)) != ESP_OK) goto fail;
    if ((err = esp_wifi_set_mode(WIFI_MODE_STA)) != ESP_OK) goto fail;
    /* IDF 真实语义:esp_wifi_set_channel 须在 esp_wifi_start 之后(设备实测事故修正) */
    if ((err = esp_wifi_start()) != ESP_OK) goto fail;
    if ((err = esp_wifi_set_channel(1, WIFI_SECOND_CHAN_NONE)) != ESP_OK) goto fail;
    s_wifi_started = true;
    if ((err = esp_now_init()) != ESP_OK) goto fail;
    s_espnow_inited = true;
    if ((err = esp_now_register_recv_cb(on_espnow_recv)) != ESP_OK) goto fail;
    s_recv_registered = true;
    if ((err = esp_now_register_send_cb(on_espnow_send)) != ESP_OK) goto fail;
    s_send_registered = true;

    esp_now_peer_info_t peer = {
        .peer_addr = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF },
        .ifidx = WIFI_IF_STA,
        .channel = 0,
        .encrypt = false,
    };
    if ((err = esp_now_add_peer(&peer)) != ESP_OK) goto fail;

    s_stopped = xSemaphoreCreateBinary();
    if (!s_stopped) {
        err = ESP_ERR_NO_MEM;
        goto fail;
    }
    if (xTaskCreate(mj_worker, "mj_xfer", MJ_XFER_STACK_SIZE, NULL,
                    MJ_XFER_PRIORITY, &s_worker) != pdPASS) {
        vSemaphoreDelete(s_stopped);
        s_stopped = NULL;
        err = ESP_ERR_NO_MEM;
        goto fail;
    }
    s_active = true;
    return ESP_OK;

fail:
    transfer_stack_stop();
    ESP_LOGE(TAG, "transfer 初始化失败: %s", esp_err_to_name(err));
    return err;
}

esp_err_t mj_transfer_stop(void)
{
    /* 以 s_worker 为幂等守卫:超时重试时 s_active 已为 false,但句柄
     * 仍需有效才能续做握手;完全停止后句柄为 NULL,即"未启动"。 */
    if (!s_worker) return ESP_ERR_INVALID_STATE;

    /* 先摘回调并清 active 位:此后到达的帧直接丢弃,不再触碰 worker。 */
    s_active = false;
    if (s_recv_registered) {
        esp_now_unregister_recv_cb();
        s_recv_registered = false;
    }
    if (s_send_registered) {
        esp_now_unregister_send_cb();
        s_send_registered = false;
    }

    /* worker 优雅退出:STOP 通知 + 二值信号量握手(参照 demo_audio)。 */
    xTaskNotify(s_worker, WORKER_NOTIFY_STOP, eSetValueWithOverwrite);
    if (!s_stopped ||
        xSemaphoreTake(s_stopped, pdMS_TO_TICKS(MJ_TRANSFER_STOP_TIMEOUT_MS)) != pdTRUE) {
        ESP_LOGE(TAG, "worker 退出握手超时;句柄保留,可重试 stop");
        return ESP_ERR_TIMEOUT;
    }
    vTaskDelete(s_worker);
    s_worker = NULL;
    vSemaphoreDelete(s_stopped);
    s_stopped = NULL;

    transfer_stack_stop();
    s_cb = NULL;
    s_user = NULL;
    return ESP_OK;
}

esp_err_t mj_transfer_send(const mj_frame_t *f)
{
    if (!s_active) return ESP_ERR_INVALID_STATE;
    if (!f) return ESP_ERR_INVALID_ARG;
    uint8_t buf[MJ_FRAME_BUF_LEN]; /* 30 字节栈缓冲:OFFER/COMMITTED 最大帧 */
    size_t len = mj_frame_encode(f, buf, sizeof(buf));
    if (len == 0) return ESP_ERR_INVALID_ARG;
    return esp_now_send(s_broadcast, buf, len);
}

esp_err_t mj_transfer_send_adjust(const mj_adjust_t *a)
{
    /* 与 mj_transfer_send 完全同路径:active 守卫 → NULL 守卫 → 编码 → 广播。
     * 编码在调用者上下文完成(页面任务/lv_timer),非阻塞;esp_now_send 仅入队。 */
    if (!s_active) return ESP_ERR_INVALID_STATE;
    if (!a) return ESP_ERR_INVALID_ARG;
    uint8_t buf[MJ_ADJUST_BUF_LEN]; /* 32 字节栈缓冲:ADJUST 最大帧 */
    size_t len = mj_proto_encode_adjust(a, buf, sizeof(buf));
    if (len == 0) return ESP_ERR_INVALID_ARG;
    return esp_now_send(s_broadcast, buf, len);
}
