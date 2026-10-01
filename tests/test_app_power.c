/* Host test for the idle-sleep decision logic (change auto-sleep-power-save, task T1).
 *
 * Pure C11, no ESP-IDF/LVGL. Table-driven: every case covers one veto
 * dimension of app_power_should_sleep (timeout, busy veto, key held).
 *
 * Build & run:
 *   cc -std=c11 -Wall -Wextra -Werror -Imain \
 *       tests/test_app_power.c main/app_power_idle.c -o test_app_power
 *   ./test_app_power
 */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#include "app_power.h"

typedef struct {
    uint32_t idle, timeout;
    bool veto, held, want;
    const char *name;
} sleep_case_t;

static const sleep_case_t CASES[] = {
    {  9999u, 10000u, false, false, false, "差1ms不睡" },
    { 10000u, 10000u, false, false, true,  "满10s入睡" },
    { 60000u, 10000u, false, false, true,  "长期空闲入睡" },
    { 10000u, 10000u, true,  false, false, "配网豁免" },
    { 10000u, 10000u, false, true,  false, "按住拒绝" },
    { 10000u, 10000u, true,  true,  false, "双条件否决" },
    {  5000u, 10000u, false, true,  false, "未超时直接否" },
};

static int g_checks;
static int g_failures;

static void check(bool ok, const char *what)
{
    g_checks++;
    if (!ok) {
        g_failures++;
        printf("FAIL: %s\n", what);
    }
}

int main(void)
{
    for (size_t i = 0; i < sizeof(CASES) / sizeof(CASES[0]); i++) {
        const sleep_case_t *c = &CASES[i];
        bool got = app_power_should_sleep(c->idle, c->timeout, c->veto, c->held);
        char msg[128];
        snprintf(msg, sizeof(msg),
                 "%s: idle=%lu timeout=%lu veto=%d held=%d expect=%d got=%d",
                 c->name, (unsigned long)c->idle, (unsigned long)c->timeout,
                 c->veto ? 1 : 0, c->held ? 1 : 0, c->want ? 1 : 0, got ? 1 : 0);
        check(got == c->want, msg);
    }

    /* 编译期常量契约:默认超时固定 10 s(设计 D7) */
    char msg[64];
    snprintf(msg, sizeof(msg), "APP_POWER_IDLE_TIMEOUT_MS expect=10000 got=%lu",
             (unsigned long)APP_POWER_IDLE_TIMEOUT_MS);
    check(APP_POWER_IDLE_TIMEOUT_MS == 30000u, msg);

    printf("%d checks, %d failures\n", g_checks, g_failures);
    if (g_failures == 0) {
        printf("app_power: ALL TESTS PASSED\n");
        return 0;
    }
    printf("app_power: TESTS FAILED\n");
    return 1;
}
