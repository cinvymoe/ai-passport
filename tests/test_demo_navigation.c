// tests/test_demo_navigation.c —— app-shell R1「直进启动」契约。
//
// 麻将是唯一应用:固件上电直接进入麻将页,没有菜单、没有 DEMOS 表、
// 没有 OK 长按回菜单钩子。app shell(demo_navigation)只做两件事:
//   1. 记录唯一活动页(直进:boot 即 enter);
//   2. 把全部按键事件原样转发给活动页 key 处理器(含 OK 长按 —— 无任何
//      退出路径可触发)。
// main/main.c 的直进路径:LVGL 就绪后持锁 demo_mahjong_enter(),
// 锁外 demo_mahjong_start(),与本模块 enter_page 的调用点一一对应。
#include <assert.h>
#include <stdbool.h>
#include <stddef.h>

#include "demo_navigation.h"

static struct {
    int calls;
    bsp_btn_t btn;
    bsp_btn_ev_t ev;
} s_key;

static void fake_page_key(bsp_btn_t btn, bsp_btn_ev_t ev) {
    s_key.calls++;
    s_key.btn = btn;
    s_key.ev = ev;
}

// demo_entry_t 契约保持:enter/exit/key 必填,start/stop 可选。
// 宿主测试不触 UI,enter/exit/start/stop 置空只验证分发路径。
static const demo_entry_t k_mahjong_page = {
    .name = "Mahjong",
    .enter = NULL,
    .exit = NULL,
    .key = fake_page_key,
    .start = NULL,
    .stop = NULL,
};

int main(void) {
    demo_navigation_t nav;

    // 启动早期(页面尚未进入):任何事件都是安全 no-op,不炸机、无菜单可回。
    demo_navigation_init(&nav);
    assert(nav.page == NULL);
    demo_navigation_dispatch(&nav, BSP_BTN_OK, BSP_BTN_LONG);
    assert(s_key.calls == 0);

    // 直进契约:boot 即进入唯一页面,此后它一直是活动页。
    demo_navigation_enter_page(&nav, &k_mahjong_page);
    assert(nav.page == &k_mahjong_page);

    // 全部按键事件原样转发给页面 key —— 特别是 OK 长按:
    // 退出钩子已删除,长按必须送达页面且页面保持活动,不存在回菜单路径。
    static const struct {
        bsp_btn_t btn;
        bsp_btn_ev_t ev;
    } events[] = {
        { BSP_BTN_UP, BSP_BTN_CLICK },
        { BSP_BTN_DOWN, BSP_BTN_CLICK },
        { BSP_BTN_OK, BSP_BTN_CLICK },
        { BSP_BTN_OK, BSP_BTN_LONG },
        { BSP_BTN_UP, BSP_BTN_PRESS },
        { BSP_BTN_DOWN, BSP_BTN_DOUBLE },
    };
    for (size_t i = 0; i < sizeof(events) / sizeof(events[0]); i++) {
        demo_navigation_dispatch(&nav, events[i].btn, events[i].ev);
        assert(s_key.calls == (int)i + 1);
        assert(s_key.btn == events[i].btn);
        assert(s_key.ev == events[i].ev);
        assert(nav.page == &k_mahjong_page); // 无退出:页面始终活动
    }

    // 无 key 处理器的页面同样安全(不崩、不误发)。
    demo_entry_t silent = k_mahjong_page;
    silent.key = NULL;
    demo_navigation_enter_page(&nav, &silent);
    demo_navigation_dispatch(&nav, BSP_BTN_OK, BSP_BTN_LONG);
    assert(s_key.calls == 6);

    return 0;
}
