// main/app_power_idle.c —— 空闲入睡纯判定(无 IDF 依赖,主机测试直接编译)。
#include "app_power.h"

bool app_power_should_sleep(uint32_t idle_ms, uint32_t timeout_ms,
                            bool veto, bool key_pressed) {
    return idle_ms >= timeout_ms && !veto && !key_pressed;
}
