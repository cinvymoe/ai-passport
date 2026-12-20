#pragma once

#ifdef __cplusplus
extern "C" {
#endif

void voice_lvgl_assert_fail(const char *file, int line);

#ifdef __cplusplus
}
#endif

/*
 * lv_conf_internal.h includes this header through
 * CONFIG_LV_ASSERT_HANDLER_INCLUDE when LV_ASSERT_HANDLER has not been defined
 * yet.  Replace the default `while (1);` so an allocation failure logs once and
 * restarts instead of holding the LVGL lock until the task watchdog fires.
 */
#undef LV_ASSERT_HANDLER
#define LV_ASSERT_HANDLER voice_lvgl_assert_fail(__FILE__, __LINE__);
