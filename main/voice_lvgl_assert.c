#include "voice_lvgl_assert.h"

#include <stdbool.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_system.h"

static const char *TAG = "voice_lvgl";
static volatile bool s_assert_active;

void voice_lvgl_assert_fail(const char *file, int line)
{
    if (s_assert_active) {
        esp_restart();
    }
    s_assert_active = true;
    ESP_LOGE(TAG,
             "LVGL assert at %s:%d; heap free=%lu min=%lu largest=%lu; restarting",
             file != NULL ? file : "unknown", line,
             (unsigned long)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
             (unsigned long)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
             (unsigned long)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
    esp_restart();
}
