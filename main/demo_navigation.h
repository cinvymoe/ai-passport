// main/demo_navigation.h —— 直进启动后的 app shell:唯一活动页 + 按键分发。
//
// 麻将是唯一应用(specs/mahjong-app-shell R1):没有菜单、没有 DEMOS 表、
// 没有 OK 长按回菜单钩子。本模块只维护"当前活动页",并把全部按键事件
// 原样转发给它。demo_entry_t 契约保留,页面自洽。
#pragma once

#include "demo.h"

typedef struct {
    const demo_entry_t *page;  // 当前活动页;NULL = 尚未进入(启动早期)
} demo_navigation_t;

// 记录活动页为空;启动早期按键全部丢弃。
void demo_navigation_init(demo_navigation_t *navigation);

// 直进入口:调用方持 LVGL 锁完成 page->enter() 后,把页面登记为活动页。
void demo_navigation_enter_page(demo_navigation_t *navigation, const demo_entry_t *page);

// 输入任务上下文调用:所有事件(含 OK 长按)原样转发给活动页 key 处理器。
// 没有退出路径 —— 页面切换/退出由页面自身语义决定,app shell 不拦截。
void demo_navigation_dispatch(demo_navigation_t *navigation, bsp_btn_t btn, bsp_btn_ev_t ev);
