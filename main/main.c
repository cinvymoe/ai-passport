// main/main.c —— 麻将记分器固件入口:BSP/LVGL 初始化 + 直进麻将页 + 按键分发。
//
// 直进契约(specs/mahjong-app-shell R1):没有菜单、没有 DEMOS 表、没有
// OK 长按回菜单钩子;上电即麻将 HOME,此后所有按键事件原样转发给活动页。
#include "bsp_i2c.h"
#include "bsp_display.h"
#include "bsp_button.h"
#include "bsp_battery.h"
#include "bsp_pins.h"      // 错误日志里要打印 BSP_LCD_* 引脚号
#include "demo.h"
#include "demo_navigation.h"
#include "key_guard.h"
#include "app_power.h"
#include "lvgl.h"
#include "esp_log.h"
#include "esp_sleep.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"

static const char *TAG = "main";

#define INPUT_QUEUE_DEPTH 8

typedef struct {
    bsp_btn_t btn;
    bsp_btn_ev_t event;
} input_event_t;

// 唯一页面。demo_entry_t 契约保留:页面自洽(enter/exit/key/start/stop)。
static const demo_entry_t s_mahjong_page = {
    .name = "Mahjong",
    .enter = demo_mahjong_enter,
    .exit = demo_mahjong_exit,
    .key = demo_mahjong_key,
    .start = demo_mahjong_start,
    .stop = demo_mahjong_stop,
};

static demo_navigation_t s_navigation;
static QueueHandle_t s_input_queue;
static TaskHandle_t s_input_task;
static volatile bool s_input_ready;

static void input_task(void *arg) {
    (void)arg;
    input_event_t input;
    for (;;) {
        if (xQueueReceive(s_input_queue, &input, portMAX_DELAY) == pdTRUE) {
            demo_navigation_dispatch(&s_navigation, input.btn, input.event);
        }
    }
}

static esp_err_t input_dispatch_init(void) {
    s_input_queue = xQueueCreate(INPUT_QUEUE_DEPTH, sizeof(input_event_t));
    if (!s_input_queue) return ESP_ERR_NO_MEM;
    if (xTaskCreate(input_task, "app_input", 4096, NULL, 5, &s_input_task) != pdPASS) {
        vQueueDelete(s_input_queue);
        s_input_queue = NULL;
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

static void input_dispatch_deinit(void) {
    s_input_ready = false;
    if (s_input_task) {
        vTaskDelete(s_input_task);
        s_input_task = NULL;
    }
    if (s_input_queue) {
        vQueueDelete(s_input_queue);
        s_input_queue = NULL;
    }
}

// Waking from deep sleep by key reboots the chip while that key is still held: the
// button component starts a few hundred milliseconds later, registers a press that
// is already down, and grades it a long press once it has been down for its
// threshold (500 ms here), so an unintended action fires almost immediately. Drop
// key actions until that press comes up; the deadline is only a safety net so a
// stuck key cannot leave the pad dead. The state machine lives in key_guard.h so it
// can be unit-tested without the rest of the demo.
#define KEY_GUARD_MAX_US (10LL * 1000 * 1000)
static key_guard_t s_key_guard;

// 仅入睡路径调用:先关闸再收尾,防止 teardown 期间 input_task 再向已删除的页面队列投递。
static void input_dispatch_suspend(void) {
    s_input_ready = false;
    if (s_input_queue) xQueueReset(s_input_queue);
}

// 入睡专用收尾(main.c 内,可访问静态输入派发状态):
static int sleep_teardown(void) {
    input_dispatch_suspend();
    return demo_mahjong_stop() == ESP_OK ? 0 : -1;   // demo_mahjong_stop: demo_mahjong.c:1768
}

// 装配表:空闲满 10 s、无配网豁免、无按键按住三者同时成立才允许入睡。
static const app_power_config_t s_power_cfg = {
    .idle_timeout_ms = APP_POWER_IDLE_TIMEOUT_MS,
    .busy = demo_mahjong_busy,
    .teardown = sleep_teardown,
    .key_pressed = bsp_button_is_pressed,
};

// button callbacks run on the shared esp_timer task; enqueue only and return immediately.
static void on_key(bsp_btn_t btn, bsp_btn_ev_t ev, void *user) {
    (void)user;
    app_power_activity_reset();  // 任何按键都算活跃,先于入队闸门判断
    // Consume the guard before the readiness check: a release can arrive after the
    // post-init voltage sample but before input dispatch is ready, and dropping it
    // here would leave the guard armed to swallow the next real press.
    const bool was_armed = s_key_guard.armed;
    if (key_guard_consume(&s_key_guard, ev == BSP_BTN_RELEASE, esp_timer_get_time())) {
        // The release and the deadline both arrive on this task; log the disarm
        // transition once it happens.
        if (was_armed && !s_key_guard.armed) {
            ESP_LOGI(TAG, "唤醒键已松手,按键恢复响应");
        }
        return;
    }
    if (!s_input_ready || !s_input_queue) return;
    const input_event_t input = { .btn = btn, .event = ev };
    (void)xQueueSend(s_input_queue, &input, 0);
}

// 直进麻将页,复刻原菜单 ENTER 路径的锁纪律:
// enter() 持 LVGL 锁创建页面;start() 在锁外启动慢服务。
static void enter_mahjong(void) {
    if (!bsp_lvgl_lock(1000)) {
        ESP_LOGE(TAG, "LVGL 锁获取失败,麻将页未进入");
        return;
    }
    demo_navigation_enter_page(&s_navigation, &s_mahjong_page);
    demo_mahjong_enter();
    bsp_lvgl_unlock();

    s_input_ready = true;  // 页面就绪后才放行按键入队

    esp_err_t e = demo_mahjong_start();
    if (e != ESP_OK) {
        ESP_LOGE(TAG, "麻将页启动失败: %s", esp_err_to_name(e));
    }

    // 页面与慢服务全部就绪后才开始空闲巡检,避免启动阶段被误判空闲。
    app_power_start(&s_power_cfg);
}

void app_main(void) {
    ESP_LOGI(TAG, "FoloToy AI Passport 麻将记分器启动");
    const uint32_t wake_causes = esp_sleep_get_wakeup_causes();
    if (wake_causes & ~(1u << ESP_SLEEP_WAKEUP_UNDEFINED)) {
        ESP_LOGI(TAG, "休眠唤醒原因位图: 0x%02x", (unsigned)wake_causes);
    }
    // 按键唤醒时,那颗键在整个启动期间还按着。先挡住它的动作(见 on_key)。
    if (wake_causes & (1u << ESP_SLEEP_WAKEUP_GPIO)) {
        key_guard_arm(&s_key_guard, esp_timer_get_time(), KEY_GUARD_MAX_US);
        ESP_LOGI(TAG, "按键唤醒:先屏蔽按键动作,直到那颗键松手");
    }

    bsp_i2c_init();
    bsp_i2c_scan();

    // 电量计:HOME 右上角百分比的数据源(spec R2)。芯片不应答时容忍失败,
    // bsp_battery_soc() 此后返回 -1,UI 显示 "--"。
    esp_err_t batt_err = bsp_battery_init();
    if (batt_err != ESP_OK) {
        ESP_LOGW(TAG, "电量计初始化失败: %s(HOME 电量将显示 --)",
                 esp_err_to_name(batt_err));
    }

    // 屏幕是本应用的 UI 载体,失败就没有页面可言 —— 打清楚日志后退出。
    if (bsp_display_init() != ESP_OK || !bsp_lvgl_init()) {
        ESP_LOGE(TAG, "显示/LVGL 初始化失败,应用无法继续。"
                      "检查 SPI 接线(MOSI=%d SCLK=%d CS=%d DC=%d BL=%d)",
                 BSP_LCD_MOSI, BSP_LCD_SCLK, BSP_LCD_CS, BSP_LCD_DC, BSP_LCD_BL);
        return;
    }
    bsp_display_backlight(100);

    demo_navigation_init(&s_navigation);

    esp_err_t input_err = input_dispatch_init();
    esp_err_t button_err = input_err == ESP_OK
                         ? bsp_button_init(on_key, NULL)
                         : ESP_ERR_INVALID_STATE;
    if (input_err != ESP_OK) {
        ESP_LOGE(TAG, "按键事件任务创建失败: %s", esp_err_to_name(input_err));
    } else if (button_err != ESP_OK) {
        ESP_LOGE(TAG, "按键初始化失败: %s", esp_err_to_name(button_err));
        input_dispatch_deinit();
    } else if (s_key_guard.armed) {
        // 若唤醒键在按键驱动启动前就已松手,组件不会产生 release 事件,守卫会一直
        // 拦到兜底。初始化完成后按真实电压同步一次:已松手立即撤防。
        const bool released = bsp_button_read_mv() >= BSP_BTN_MV_RELEASED_MIN;
        key_guard_sync_released(&s_key_guard, released);
        if (!s_key_guard.armed) {
            ESP_LOGI(TAG, "唤醒键在按键驱动启动前已松手,提前撤防");
        }
    }

    enter_mahjong();
}
