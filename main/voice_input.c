#include "voice_input.h"

#include <string.h>

#include "bsp_button.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"

static const char *TAG = "voice_input";

#define VOICE_INPUT_QUEUE_DEPTH 8
/* Event forwarding peak measured ~0.5 KB used on device. */
#define VOICE_INPUT_TASK_STACK 2048
#define VOICE_INPUT_TASK_PRIO 4

static QueueHandle_t s_queue;
static TaskHandle_t s_task;
static voice_input_cb_t s_cb;
static void *s_ctx;
static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;

/* Runs on the shared BSP/esp_timer task: bounded enqueue only. */
static void button_cb(bsp_btn_t btn, bsp_btn_ev_t ev, void *user)
{
    (void)user;
    voice_input_event_t out;
    switch (btn) {
    case BSP_BTN_OK:
        if (ev == BSP_BTN_CLICK) {
            out = VOICE_INPUT_EV_OK_CLICK;
        } else if (ev == BSP_BTN_LONG) {
            out = VOICE_INPUT_EV_OK_LONG;
        } else if (ev == BSP_BTN_RELEASE) {
            out = VOICE_INPUT_EV_OK_RELEASE;
        } else {
            return;
        }
        break;
    case BSP_BTN_UP:
        if (ev != BSP_BTN_CLICK) {
            return;
        }
        out = VOICE_INPUT_EV_UP_CLICK;
        break;
    case BSP_BTN_DOWN:
        if (ev != BSP_BTN_CLICK) {
            return;
        }
        out = VOICE_INPUT_EV_DOWN_CLICK;
        break;
    default:
        return;
    }
    QueueHandle_t q = s_queue;
    if (q != NULL) {
        (void)xQueueSend(q, &out, 0);
    }
}

static void input_task(void *arg)
{
    (void)arg;
    voice_input_event_t ev;
    for (;;) {
        if (xQueueReceive(s_queue, &ev, portMAX_DELAY) != pdTRUE) {
            continue;
        }
        voice_input_cb_t cb;
        void *ctx;
        taskENTER_CRITICAL(&s_lock);
        cb = s_cb;
        ctx = s_ctx;
        taskEXIT_CRITICAL(&s_lock);
        if (cb != NULL) {
            cb(ev, ctx);
        }
    }
}

esp_err_t voice_input_init(voice_input_cb_t cb, void *ctx)
{
    taskENTER_CRITICAL(&s_lock);
    s_cb = cb;
    s_ctx = ctx;
    bool running = (s_task != NULL);
    taskEXIT_CRITICAL(&s_lock);
    if (running) {
        return ESP_OK;
    }

    if (s_queue == NULL) {
        s_queue = xQueueCreate(VOICE_INPUT_QUEUE_DEPTH, sizeof(voice_input_event_t));
        if (s_queue == NULL) {
            return ESP_ERR_NO_MEM;
        }
    }

    if (xTaskCreate(input_task, "voice_input", VOICE_INPUT_TASK_STACK, NULL,
                    VOICE_INPUT_TASK_PRIO, &s_task) != pdPASS) {
        vQueueDelete(s_queue);
        s_queue = NULL;
        return ESP_ERR_NO_MEM;
    }

    esp_err_t err = bsp_button_init(button_cb, NULL);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "bsp_button_init failed: %s", esp_err_to_name(err));
        vTaskDelete(s_task);
        s_task = NULL;
        vQueueDelete(s_queue);
        s_queue = NULL;
        return err;
    }
    ESP_LOGI(TAG, "input ready");
    return ESP_OK;
}
