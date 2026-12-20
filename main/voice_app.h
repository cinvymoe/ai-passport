#pragma once

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Initialize the voice robot application and start its application task.
 * Must be called once from app_main().
 */
esp_err_t voice_app_start(void);

#ifdef __cplusplus
}
#endif
