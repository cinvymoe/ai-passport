#pragma once

#include <stdbool.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    VOICE_INPUT_EV_OK_CLICK = 0,
    VOICE_INPUT_EV_OK_LONG,
    VOICE_INPUT_EV_OK_RELEASE,
    VOICE_INPUT_EV_UP_CLICK,
    VOICE_INPUT_EV_DOWN_CLICK,
} voice_input_event_t;

typedef void (*voice_input_cb_t)(voice_input_event_t ev, void *ctx);

/* Registers the BSP button callback and starts a small worker task that
 * delivers decoded key events. BSP callbacks only enqueue; the callback runs
 * on the voice_input worker task. Repeated calls update cb/ctx. */
esp_err_t voice_input_init(voice_input_cb_t cb, void *ctx);

#ifdef __cplusplus
}
#endif
