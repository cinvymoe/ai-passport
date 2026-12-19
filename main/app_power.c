// main/app_power.c —— 应用空闲监控与深度睡眠执行(IDF 侧)。
// 空闲判定纯逻辑在 app_power_idle.c;本文件只做巡检、装配与已验证的关机顺序。
//
// 线程模型:
//   - esp_timer 周期回调(shared esp_timer task)只做有界判定,命中则通知 worker;
//   - worker 任务串行执行关机顺序;任何失败路径直接 esp_restart(),绝不重试 ——
//     输入闸门已关或按键驱动已释放之后,重试只会让按键死锁在黑屏上。
#include "app_power.h"

#include "bsp_audio.h"
#include "bsp_battery.h"
#include "bsp_button.h"
#include "bsp_display.h"
#include "bsp_i2c.h"
#include "bsp_pins.h"

#include "esp_log.h"
#include "esp_sleep.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "app_power";

#define APP_POWER_POLL_PERIOD_US (1000ULL * 1000ULL)  // 1 s 巡检周期
#define APP_POWER_STACK_SIZE     3072
#define APP_POWER_TASK_PRIO      3

static const app_power_config_t *s_cfg;
static TaskHandle_t s_worker;
static esp_timer_handle_t s_timer;
static volatile uint64_t s_last_activity_us;

static void power_worker(void *arg);

void app_power_activity_reset(void) {
    s_last_activity_us = (uint64_t)esp_timer_get_time();
}

// 最近一次活跃距现在的毫秒数。
static uint32_t idle_ms_now(void) {
    return (uint32_t)(((uint64_t)esp_timer_get_time() - s_last_activity_us) / 1000ULL);
}

// esp_timer 共享任务上下文:只做有界判定与通知,严禁阻塞(同 button-callback 纪律)。
static void power_poll(void *arg) {
    (void)arg;
    const app_power_config_t *cfg = s_cfg;
    if (!cfg || !s_worker) return;
    bool veto = cfg->busy();
    bool held = cfg->key_pressed();
    if (app_power_should_sleep(idle_ms_now(), cfg->idle_timeout_ms, veto, held)) {
        xTaskNotifyGive(s_worker);
    }
}

void app_power_start(const app_power_config_t *cfg) {
    if (!cfg || !cfg->busy || !cfg->teardown || !cfg->key_pressed) {
        ESP_LOGE(TAG, "app_power 配置不完整,空闲巡检未启动");
        return;
    }
    s_cfg = cfg;
    s_last_activity_us = (uint64_t)esp_timer_get_time();

    if (xTaskCreate(power_worker, "app_power", APP_POWER_STACK_SIZE,
                    NULL, APP_POWER_TASK_PRIO, &s_worker) != pdPASS) {
        s_worker = NULL;
        ESP_LOGE(TAG, "app_power 任务创建失败,空闲巡检未启动");
        return;
    }

    const esp_timer_create_args_t timer_args = {
        .callback = power_poll,
        .name = "app_power_poll",
    };
    if (esp_timer_create(&timer_args, &s_timer) != ESP_OK) {
        s_timer = NULL;
        ESP_LOGE(TAG, "巡检定时器创建失败,空闲巡检未启动");
        return;
    }
    esp_timer_start_periodic(s_timer, APP_POWER_POLL_PERIOD_US);
    ESP_LOGI(TAG, "空闲巡检已启动:%lu ms 无操作自动深睡",
             (unsigned long)cfg->idle_timeout_ms);
}

static void power_worker(void *arg) {
    (void)arg;
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        const app_power_config_t *cfg = s_cfg;
        if (!cfg) continue;
        // 重读三条件:通知从回调到 worker 有延迟,期间可能又有按键/配网激活。
        bool veto = cfg->busy();
        bool held = cfg->key_pressed();
        if (!app_power_should_sleep(idle_ms_now(), cfg->idle_timeout_ms, veto, held)) {
            continue;
        }
        // 关机顺序即契约(R5,tests/test_deep_sleep_contract.py 断言):
        // teardown → 电量计 → 音频 suspend → I2S 引脚 → 共享 I2C → LVGL 锁 →
        // LCD → 按键 pad 交接 → 武装 GPIO 唤醒 → 深睡。
        if (cfg->teardown() != 0) {
            ESP_LOGE(TAG, "入睡收尾失败,重启恢复");
            esp_restart();
        }
        bsp_battery_sleep();
        bsp_audio_sleep();
        bsp_audio_prepare_deep_sleep();
        bsp_i2c_prepare_deep_sleep();
        // 加锁等待当前 flush 完成,阻止 LVGL 在 LCD 关闭后再刷屏;
        // 锁持续持有直至深睡(锁随深睡湮灭,同 demo_low_power.c:101-111)。
        if (!bsp_lvgl_lock(1000)) {
            ESP_LOGE(TAG, "LVGL 锁获取失败,重启恢复");
            esp_restart();
        }
        bsp_display_prepare_deep_sleep();
        int level = -1;
        if (bsp_button_prepare_deep_sleep(&level) != ESP_OK) {
            ESP_LOGE(TAG, "按键 pad 交接失败,重启恢复");
            esp_restart();
        }
        ESP_LOGI(TAG, "深睡 pad 交接电平=%d", level);  // 0=交接窗口内按键按下,立即唤醒属预期(D4)
        esp_deep_sleep_enable_gpio_wakeup(1ULL << BSP_BTN_GPIO, ESP_GPIO_WAKEUP_GPIO_LOW);
        esp_deep_sleep_start();
        // 从 deep-sleep 准备接口返回后总线已不可在本次运行中恢复。
        ESP_LOGE(TAG, "esp_deep_sleep_start 意外返回,重启恢复");
        esp_restart();
    }
}
