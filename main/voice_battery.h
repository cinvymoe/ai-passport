#pragma once

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef void (*voice_battery_cb_t)(int soc, int mv, void *ctx);

/* Starts a worker task that initializes the BSP battery driver, samples
 * immediately, then every ~8 s. The call does not block on I2C; init or
 * sampling failures are reported as -1. Repeated calls update cb/ctx. */
esp_err_t voice_battery_init(voice_battery_cb_t cb, void *ctx);

/* Last sampled values, or -1 when unknown. */
int voice_battery_last_soc(void);
int voice_battery_last_mv(void);

#ifdef __cplusplus
}
#endif
