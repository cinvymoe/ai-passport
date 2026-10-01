// main/demo.h —— 页面实现的统一接口。
// demo_entry_t 契约保留,页面自洽:enter/exit 持 LVGL 锁创建/删除页面;
// key 由输入任务调用,函数自行缩短 LVGL 锁范围;start/stop 在锁外启停慢服务,
// stop 必须先于删页面停掉全部 producer(任务/定时器/回调)。
#pragma once

#include "bsp_button.h"

typedef struct {
    const char *name;
    void (*enter)(void);                          // 持 LVGL 锁创建并载入页面
    void (*exit)(void);                           // lifecycle stop 成功后,持 LVGL 锁删除页面
    void (*key)(bsp_btn_t btn, bsp_btn_ev_t ev);  // lifecycle task 调用;函数自行缩短 LVGL 锁范围
    esp_err_t (*start)(void);                     // 可选:页面创建后,不持 LVGL 锁启动慢服务
    esp_err_t (*stop)(void);                      // 可选:删页面前,不持 LVGL 锁停止 producer
} demo_entry_t;

// 麻将记分页(唯一应用;定义在 demo_mahjong.c)
void demo_mahjong_enter(void); void demo_mahjong_exit(void);
void demo_mahjong_key(bsp_btn_t btn, bsp_btn_ev_t ev);
esp_err_t demo_mahjong_start(void); esp_err_t demo_mahjong_stop(void);
bool demo_mahjong_busy(void);   // 配网流程激活期间为真(app_power 豁免依据)
