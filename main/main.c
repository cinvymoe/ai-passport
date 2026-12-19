#include "esp_err.h"
#include "esp_log.h"
#include "voice_app.h"

static const char *TAG = "main";

void app_main(void)
{
    esp_err_t err = voice_app_start();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "voice app start failed: %s", esp_err_to_name(err));
    }
}
