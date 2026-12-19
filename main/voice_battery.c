#include "voice_battery.h"

#include <stdbool.h>

#include "bsp_battery.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "voice_battery";

#define VOICE_BATTERY_TASK_STACK 3072
#define VOICE_BATTERY_TASK_PRIO 3
#define VOICE_BATTERY_PERIOD_MS 8000

static TaskHandle_t s_task;
static voice_battery_cb_t s_cb;
static void *s_ctx;
static volatile int s_soc = -1;
static volatile int s_mv = -1;
static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;

static void battery_task(void *arg)
{
    (void)arg;
    esp_err_t err = bsp_battery_init();
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "bsp_battery_init failed: %s (sampling will report -1)",
                 esp_err_to_name(err));
    }

    for (;;) {
        int soc = bsp_battery_soc();
        int mv = bsp_battery_mv();
        if (soc < 0 || soc > 100) {
            soc = -1;
        }
        if (mv < 0) {
            mv = -1;
        }
        s_soc = soc;
        s_mv = mv;

        voice_battery_cb_t cb;
        void *ctx;
        taskENTER_CRITICAL(&s_lock);
        cb = s_cb;
        ctx = s_ctx;
        taskEXIT_CRITICAL(&s_lock);
        if (cb != NULL) {
            cb(soc, mv, ctx);
        }

        vTaskDelay(pdMS_TO_TICKS(VOICE_BATTERY_PERIOD_MS));
    }
}

esp_err_t voice_battery_init(voice_battery_cb_t cb, void *ctx)
{
    taskENTER_CRITICAL(&s_lock);
    s_cb = cb;
    s_ctx = ctx;
    bool running = (s_task != NULL);
    taskEXIT_CRITICAL(&s_lock);
    if (running) {
        return ESP_OK;
    }

    if (xTaskCreate(battery_task, "voice_battery", VOICE_BATTERY_TASK_STACK, NULL,
                    VOICE_BATTERY_TASK_PRIO, &s_task) != pdPASS) {
        s_task = NULL;
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

int voice_battery_last_soc(void)
{
    return s_soc;
}

int voice_battery_last_mv(void)
{
    return s_mv;
}
