// main/app_power.h —— 应用空闲休眠:纯判定 + 运行时装配接口。
#pragma once
#include <stdbool.h>
#include <stdint.h>

// 用户给定固定 30 s(设计 D7,编译期常量)
#define APP_POWER_IDLE_TIMEOUT_MS 30000u

// 纯判定(实现于 app_power_idle.c,主机测试直接编译):
// 空闲满超时、无豁免、无按键按住三者同时成立才允许入睡。
bool app_power_should_sleep(uint32_t idle_ms, uint32_t timeout_ms,
                            bool veto, bool key_pressed);

// 运行时装配(实现于 app_power.c,IDF 环境;后续任务添加实现)。
typedef struct {
    uint32_t idle_timeout_ms;      // 巡检判定超时,传 APP_POWER_IDLE_TIMEOUT_MS
    bool (*busy)(void);            // 运行时豁免:demo_mahjong_busy(配网激活)
    int (*teardown)(void);         // 入睡前页面收尾:demo_mahjong_stop 包装,0=成功
    bool (*key_pressed)(void);     // 按住判定:bsp_button_is_pressed
} app_power_config_t;

void app_power_start(const app_power_config_t *cfg);   // 建 esp_timer 巡检 + worker
void app_power_activity_reset(void);                   // on_key 内刷新活跃时间戳
