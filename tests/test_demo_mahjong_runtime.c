// tests/test_demo_mahjong_runtime.c —— T6b:麻将页面 runtime 测试。
// 结构严格仿 tests/test_demo_wifi_runtime.c / test_demo_audio_runtime.c:
// 单 TU 并入 demo_runtime.c、页面桩与 main 下源;esp_wifi/esp_now 以带
// 存活断言的桩实现覆盖(本文件);测试静态名一律用 mjrt_ 前缀,避免与
// demo_runtime.c(test_*)、demo_mahjong.c(s_*)、mahjong_transfer.c(s_active)
// 的静态名合并。
//
// T4(W2)增补:R3 焦点迁移 / R2 电量指示断言需要可观察的对象态、重绘调用、
// 文字色与可区分的对象句柄。mj_page_stubs.h 内相关函数为弱定义——经宏改名
// 后由本文件强定义接管全部调用点(单 TU,改名后的弱定义随 --gc-sections 消除)。
#include "demo_stubs/demo_runtime.c"

#define lv_obj_create               mjrt_shadow_lv_obj_create
#define lv_label_create             mjrt_shadow_lv_label_create
#define lv_obj_add_state            mjrt_shadow_lv_obj_add_state
#define lv_obj_remove_state         mjrt_shadow_lv_obj_remove_state
#define lv_obj_set_style_text_color mjrt_shadow_lv_obj_set_style_text_color
#include "demo_stubs/mj_page_stubs.h"
#undef lv_obj_create
#undef lv_label_create
#undef lv_obj_add_state
#undef lv_obj_remove_state
#undef lv_obj_set_style_text_color

/* 强定义原型:保证随后并入的 demo_mahjong.c 调用点可见(-Werror 下隐式声明即错) */
lv_obj_t *lv_obj_create(lv_obj_t *parent);
lv_obj_t *lv_label_create(lv_obj_t *parent);
void lv_obj_add_state(lv_obj_t *object, int state);
void lv_obj_remove_state(lv_obj_t *object, int state);
void lv_obj_set_style_text_color(lv_obj_t *object, uint32_t color, int selector);
void lv_obj_invalidate(lv_obj_t *object); /* 宿主桩未覆盖的 LVGL API,T4 起页面使用 */
int bsp_battery_soc(void);                /* R2:宿主无电量计,返回值由用例注入 */

#include "../main/mahjong_score.c"
#include "../main/mahjong_proto.c"
#include "../main/mahjong_store.c"
#include "../main/mahjong_transfer.c"
#include "../main/demo_mahjong.c"

#include <assert.h>
#include <stdio.h>
#include <string.h>

/* ───────────── T4 强定义 LVGL/电量桩:对象池 + 状态/重绘/颜色记录 ───────────── */
#define MJRT_OBJ_POOL 1024
static lv_obj_t mjrt_obj_pool[MJRT_OBJ_POOL];
static unsigned mjrt_obj_n;
static unsigned mjrt_obj_state[MJRT_OBJ_POOL]; /* LV_STATE_* 位集 */
static unsigned mjrt_obj_inval[MJRT_OBJ_POOL]; /* 最后一次 invalidate 的序号 */
static unsigned mjrt_inval_seq;
static uint32_t mjrt_last_text_color;
static lv_obj_t *mjrt_last_color_obj;
static int mjrt_batt_soc = 73; /* R2 用例注入的电量百分比(-1=读失败) */

static unsigned mjrt_obj_idx(const lv_obj_t *o)
{
    for (unsigned i = 0; i < mjrt_obj_n; i++) {
        if (&mjrt_obj_pool[i] == o) return i;
    }
    assert(!"LVGL 对象未出自测试对象池");
    return 0;
}

lv_obj_t *lv_obj_create(lv_obj_t *parent)
{
    (void)parent;
    assert(mjrt_obj_n < MJRT_OBJ_POOL);
    return &mjrt_obj_pool[mjrt_obj_n++];
}
lv_obj_t *lv_label_create(lv_obj_t *parent) { return lv_obj_create(parent); }
void lv_obj_add_state(lv_obj_t *object, int state)
{
    mjrt_obj_state[mjrt_obj_idx(object)] |= (unsigned)state;
}
void lv_obj_remove_state(lv_obj_t *object, int state)
{
    mjrt_obj_state[mjrt_obj_idx(object)] &= ~(unsigned)state;
}
void lv_obj_invalidate(lv_obj_t *object)
{
    mjrt_obj_inval[mjrt_obj_idx(object)] = ++mjrt_inval_seq;
}
void lv_obj_set_style_text_color(lv_obj_t *object, uint32_t color, int selector)
{
    (void)selector;
    mjrt_last_text_color = color;
    mjrt_last_color_obj = object;
}
int bsp_battery_soc(void) { return mjrt_batt_soc; }

static bool mjrt_focused(const lv_obj_t *o)
{
    return (mjrt_obj_state[mjrt_obj_idx(o)] & LV_STATE_FOCUSED) != 0;
}
static unsigned mjrt_inval_of(const lv_obj_t *o)
{
    return mjrt_obj_inval[mjrt_obj_idx(o)];
}

/* ───────────── esp_wifi 桩实现(存活断言,仿 wifi runtime 测试) ───────────── */
static bool mjrt_wifi_live, mjrt_wifi_running;

esp_err_t esp_wifi_init(const wifi_init_config_t *cfg) {
    (void)cfg;
    assert(!mjrt_wifi_live);
    mjrt_wifi_live = true;
    return ESP_OK;
}
esp_err_t esp_wifi_deinit(void) {
    assert(mjrt_wifi_live && !mjrt_wifi_running);
    mjrt_wifi_live = false;
    return ESP_OK;
}
esp_err_t esp_wifi_set_storage(int storage) { (void)storage; assert(mjrt_wifi_live); return ESP_OK; }
esp_err_t esp_wifi_set_mode(int mode) { (void)mode; assert(mjrt_wifi_live); return ESP_OK; }
esp_err_t esp_wifi_set_channel(uint8_t primary, wifi_second_chan_t second) {
    (void)primary; (void)second;
    assert(mjrt_wifi_live);
    /* 对齐真实 IDF:未 start 前设信道返回 ESP_ERR_WIFI_NOT_STARTED(事故回归防线) */
#ifndef ESP_ERR_WIFI_NOT_STARTED
#define ESP_ERR_WIFI_NOT_STARTED 0x3001 /* esp_err.h: ESP_ERR_WIFI_BASE(0x3000)+1 */
#endif
    if (!mjrt_wifi_running) return ESP_ERR_WIFI_NOT_STARTED;
    return ESP_OK;
}
esp_err_t esp_wifi_start(void) {
    assert(mjrt_wifi_live && !mjrt_wifi_running);
    mjrt_wifi_running = true;
    return ESP_OK;
}
esp_err_t esp_wifi_stop(void) { assert(mjrt_wifi_running); mjrt_wifi_running = false; return ESP_OK; }

/* ───────────── esp_now 桩实现(存活 + 收发捕获) ───────────── */
static bool mjrt_espnow_live, mjrt_peer_live;
static esp_now_recv_cb_t mjrt_recv_cb;
static esp_now_send_cb_t mjrt_send_cb;
static unsigned mjrt_sends;
static mj_frame_t mjrt_last_sent;
static bool mjrt_last_was_adjust;      /* T3:最后一次发送是否为 ADJUST 帧 */
static mj_adjust_t mjrt_last_sent_adjust;

esp_err_t esp_now_init(void) {
    assert(!mjrt_espnow_live && mjrt_wifi_running);
    mjrt_espnow_live = true;
    return ESP_OK;
}
esp_err_t esp_now_deinit(void) {
    assert(mjrt_espnow_live);
    mjrt_espnow_live = false;
    mjrt_peer_live = false;
    mjrt_recv_cb = NULL;
    mjrt_send_cb = NULL;
    return ESP_OK;
}
esp_err_t esp_now_register_recv_cb(esp_now_recv_cb_t cb) {
    assert(mjrt_espnow_live && !mjrt_recv_cb);
    mjrt_recv_cb = cb;
    return ESP_OK;
}
esp_err_t esp_now_unregister_recv_cb(void) {
    assert(mjrt_espnow_live && mjrt_recv_cb);
    mjrt_recv_cb = NULL;
    return ESP_OK;
}
esp_err_t esp_now_register_send_cb(esp_now_send_cb_t cb) {
    assert(mjrt_espnow_live && !mjrt_send_cb);
    mjrt_send_cb = cb;
    return ESP_OK;
}
esp_err_t esp_now_unregister_send_cb(void) {
    assert(mjrt_espnow_live && mjrt_send_cb);
    mjrt_send_cb = NULL;
    return ESP_OK;
}
esp_err_t esp_now_add_peer(const esp_now_peer_info_t *peer) {
    assert(mjrt_espnow_live && !mjrt_peer_live);
    for (int i = 0; i < 6; i++) assert(peer->peer_addr[i] == 0xFF);
    mjrt_peer_live = true;
    return ESP_OK;
}
esp_err_t esp_now_del_peer(const uint8_t *peer_addr) {
    (void)peer_addr;
    assert(mjrt_peer_live);
    mjrt_peer_live = false;
    return ESP_OK;
}
esp_err_t esp_now_send(const uint8_t *peer_addr, const uint8_t *data, size_t len) {
    (void)peer_addr;
    /* T3:ADJUST 最大帧 32 字节;两种编解码按帧型分支解码 */
    assert(mjrt_espnow_live && mjrt_peer_live && data && len > 0 && len <= 32);
    mjrt_last_was_adjust = !mj_frame_decode(data, len, &mjrt_last_sent);
    if (mjrt_last_was_adjust) {
        assert(mj_proto_decode_adjust(data, len, &mjrt_last_sent_adjust));
    }
    mjrt_sends++;
    return ESP_OK;
}

/* ───────────── 测试驱动小工具 ───────────── */
static wifi_pkt_rx_ctrl_t mjrt_rx;
static esp_now_recv_info_t mjrt_info = { .src_addr = NULL, .des_addr = NULL,
                                         .rx_ctrl = &mjrt_rx };

/* transfer 环 → 页面回调 → 页面队列;页面任务出队消化后停在空队列。 */
static void mjrt_pump(void)
{
    mj_dispatch_pending();
    test_run_worker(s_page_task);
}

static void mjrt_inject(const mj_frame_t *frame, int8_t rssi)
{
    uint8_t buf[30];
    size_t len = mj_frame_encode(frame, buf, sizeof(buf));
    assert(len > 0);
    mjrt_rx.rssi = rssi;
    assert(mjrt_recv_cb);
    mjrt_recv_cb(&mjrt_info, buf, (int)len);
    mjrt_pump();
}

/* T3:注入 ADJUST 提醒帧(32 字节布局,经 recv 回调走真实解码路径) */
static void mjrt_inject_adjust(const mj_adjust_t *a, int8_t rssi)
{
    uint8_t buf[32];
    size_t len = mj_proto_encode_adjust(a, buf, sizeof(buf));
    assert(len > 0);
    mjrt_rx.rssi = rssi;
    assert(mjrt_recv_cb);
    mjrt_recv_cb(&mjrt_info, buf, (int)len);
    mjrt_pump();
}

static void mjrt_key(bsp_btn_t btn)
{
    demo_mahjong_key(btn, BSP_BTN_CLICK); /* 仅入队 */
    test_run_worker(s_page_task);
}

/* stop 需要两个串行握手(页面任务 QUIT、transfer worker STOP);
 * demo_runtime 无法在宿主自动调度,按 audio 测试范式手动驱动。 */
static void mjrt_stop_drain(void)
{
    esp_err_t err = demo_mahjong_stop(); /* 投 MJ_EV_QUIT,等待页面应答 */
    if (err == ESP_ERR_TIMEOUT) {
        test_run_worker(s_page_task);    /* 页面任务消费 QUIT、应答、驻留 */
        err = demo_mahjong_stop();
    }
    if (err == ESP_ERR_TIMEOUT) {
        assert(s_worker);                /* 页面已清,卡在 transfer 握手 */
        test_run_worker(s_worker);       /* transfer worker 应答 STOP */
        err = demo_mahjong_stop();
    }
    assert(err == ESP_OK);
}

static void mjrt_assert_clean(void)
{
    /* 页面句柄归零 */
    assert(!s_queue && !s_page_task && !s_page_stopped);
    assert(!s_page_active && !s_page_done && !s_transfer_started);
    /* esp_now/esp_wifi 桩句柄均归零(= 均已 deinit) */
    assert(!mjrt_wifi_live && !mjrt_wifi_running);
    assert(!mjrt_espnow_live && !mjrt_peer_live);
    assert(!mjrt_recv_cb && !mjrt_send_cb);
    /* transfer 模块内部句柄归零 */
    assert(!s_active && !s_worker && !s_stopped);
    assert(!s_wifi_inited && !s_wifi_started && !s_espnow_inited);
    assert(!s_recv_registered && !s_send_registered);
    /* UI 遗留:定时器停尽、无屏无弹窗 */
    assert(!s_t_offer && !s_t_timeout && !s_t_return && !s_t_commit);
    assert(!s_t_flash && !s_t_blink && !s_t_breathe && !s_t_battery);
    assert(!s_scr && !s_ui.popup);
}

/* enter → start(并驱动 REFRESH):返回后 score 为 NVS 中的值 */
static void mjrt_boot(void)
{
    demo_mahjong_enter();
    assert(s_state == PG_HOME && s_scr);
    assert(demo_mahjong_start() == ESP_OK);
    assert(s_queue && s_page_task && s_page_active && s_worker && s_active);
    assert(mjrt_wifi_live && mjrt_wifi_running && mjrt_espnow_live && mjrt_peer_live);
    test_run_worker(s_page_task);
}

static void mjrt_shutdown(void)
{
    mjrt_stop_drain();
    demo_mahjong_exit();
    mjrt_assert_clean();
}

int main(void)
{
    int32_t stored_score;
    char stored_name[MJ_NAME_STORE_MAX + 1];
    unsigned sends_before;

    /* ── 0) R5 布局常量:行高 ≥40px;行不重叠;五行/四行布局应付条与发送按钮均在 240×320 内 ── */
    assert(MJ_ROW_H >= 40);                                /* spec R5 行高下限 */
    assert(MJ_ROW_STEP >= MJ_ROW_H);                       /* 行卡不重叠 */
    assert(MJ_ROWS_Y + 4 * MJ_ROW_STEP + MJ_ROW_H <= MJ_PAY_Y); /* 五行末行 → 应付条 */
    assert(MJ_ROWS_Y + 3 * MJ_ROW_STEP + MJ_ROW_H <= MJ_PAY_Y); /* 四行(番≥5 隐符行) */
    assert(MJ_PAY_Y + MJ_PAY_H <= MJ_SEND_BTN_Y);          /* 应付条不压发送按钮 */
    assert(MJ_SEND_BTN_Y + MJ_SEND_BTN_H <= MJ_SCREEN_H);  /* 发送按钮底边 ≤320 */

    /* ── 1) 生命周期:enter/start/stop/exit 后句柄全归零;重复 start/stop 幂等 ── */
    nvs_stub_reset();
    nvs_stub_set_mac(0x24, 0x6F, 0x28, 0x7A, 0xAB, 0xCD);
    mjrt_boot();
    assert(s_score == MJ_SCORE_INITIAL);            /* 首次 load 自愈默认 30000 */
    /* 默认名 "MJ-ABCD" 经 sanitize_name 规整('−' 不在 A-Z 0-9 集合) */
    assert(strcmp(s_name, "MJ0ABCD") == 0);
    assert(demo_mahjong_start() == ESP_ERR_INVALID_STATE); /* 重复 start 幂等 */

    /* ── 1b) R3:HOME 焦点金框随 UP/DOWN 迁移,旧/新焦点同帧 lv_obj_invalidate ── */
    {
        lv_obj_t *give = s_focus_objs[0];
        lv_obj_t *adjust = s_focus_objs[1];
        lv_obj_t *settings = s_focus_objs[2];
        assert(mjrt_focused(give) && !mjrt_focused(adjust) && !mjrt_focused(settings));
        unsigned seq0 = mjrt_inval_seq;
        mjrt_key(BSP_BTN_DOWN);                        /* 给分 → 调整 */
        assert(s_focus_idx == 1);
        assert(!mjrt_focused(give) && mjrt_focused(adjust) && !mjrt_focused(settings));
        assert(mjrt_inval_of(give) > seq0);            /* 旧焦点已 inval */
        assert(mjrt_inval_of(adjust) > seq0);          /* 新焦点已 inval */
        seq0 = mjrt_inval_seq;
        mjrt_key(BSP_BTN_UP);                          /* 调整 → 给分 */
        assert(s_focus_idx == 0 && mjrt_focused(give) && !mjrt_focused(adjust));
        assert(mjrt_inval_of(give) > seq0 && mjrt_inval_of(adjust) > seq0);
        mjrt_key(BSP_BTN_UP);                          /* 回绕 → 设置 */
        assert(s_focus_idx == 2 && mjrt_focused(settings) && !mjrt_focused(give));
        mjrt_key(BSP_BTN_DOWN);                        /* 回绕 → 给分 */
        assert(s_focus_idx == 0 && mjrt_focused(give) && !mjrt_focused(settings));
    }

    /* ── 2) 桩注入 OFFER(rssi=-13,贴近)连续 5 帧:贴近即给,直接入账(免确认) ── */
    mj_frame_t offer = {
        .type = MJ_FRAME_OFFER, .tid = 0x1111, .amount = 1000, .name = "PEER",
    };
    sends_before = mjrt_sends;
    for (int i = 0; i < MJ_GATE_STREAK_N; i++) mjrt_inject(&offer, -13);
    assert(!s_ui.popup && s_popup_tid == 0x1111);   /* 无弹窗,已直入账 */
    assert(s_score == MJ_SCORE_INITIAL + 1000);
    assert(mj_store_load(&stored_score, stored_name,
                         sizeof(stored_name)) == ESP_OK);
    assert(stored_score == MJ_SCORE_INITIAL + 1000); /* 已持久化 */
    assert(s_t_commit);
    cb_commit_tick(NULL); cb_commit_tick(NULL); cb_commit_tick(NULL);
    assert(mjrt_sends == sends_before + 3);          /* 桩 send 计数 ×3 */
    assert(mjrt_last_sent.type == MJ_FRAME_COMMITTED);
    assert(mjrt_last_sent.tid == 0x1111 && mjrt_last_sent.amount == 1000);
    assert(!s_t_commit);                             /* ×3 发完自毁 */

    /* ── 4) 同 tid 二次 OFFER(连续 5 帧贴近):去重,不重复入账 ── */
    for (int i = 0; i < MJ_GATE_STREAK_N; i++) mjrt_inject(&offer, -13);
    assert(!s_ui.popup && s_score == MJ_SCORE_INITIAL + 1000);

    /* ── 5) rssi=-70:未达贴近阈值(-15),不入账 ── */
    mj_frame_t offer_far = {
        .type = MJ_FRAME_OFFER, .tid = 0x2222, .amount = 500, .name = "PEER",
    };
    mjrt_inject(&offer_far, -70);
    assert(!s_ui.popup && s_score == MJ_SCORE_INITIAL + 1000);

    /* ── 6) 完整 stop/exit:句柄全归零;重复 stop 幂等 ── */
    mjrt_stop_drain();
    demo_mahjong_exit();
    mjrt_assert_clean();
    assert(demo_mahjong_stop() == ESP_OK); /* 二次 stop 空操作,仍 ESP_OK */
    mjrt_assert_clean();

    /* ── 7) stop 后再 enter/start 可用;store 保留上次入账 ── */
    mjrt_boot();
    assert(s_score == MJ_SCORE_INITIAL + 1000);     /* NVS 持久化生效 */
    mjrt_shutdown();

    /* ── 7b) R2:HOME 电量指示——文本/颜色/边界/读失败;定时器随页面生灭 ── */
    mjrt_boot();
    assert(s_t_battery);                            /* build_home 创建 5s 刷新定时器 */
    mjrt_batt_soc = 73;  cb_battery_tick(NULL);
    assert(strcmp(test_status, "73%") == 0);
    assert(mjrt_last_text_color == (uint32_t)MJ_COL_TEXT);
    assert(mjrt_last_color_obj == s_ui.home_batt);
    mjrt_batt_soc = 15;  cb_battery_tick(NULL);     /* <20% 红 */
    assert(strcmp(test_status, "15%") == 0);
    assert(mjrt_last_text_color == (uint32_t)MJ_COL_RED);
    mjrt_batt_soc = 0;   cb_battery_tick(NULL);     /* 边界:0% 仍红 */
    assert(strcmp(test_status, "0%") == 0 && mjrt_last_text_color == (uint32_t)MJ_COL_RED);
    mjrt_batt_soc = 20;  cb_battery_tick(NULL);     /* 边界:20% 恢复默认色 */
    assert(strcmp(test_status, "20%") == 0 && mjrt_last_text_color == (uint32_t)MJ_COL_TEXT);
    mjrt_batt_soc = 100; cb_battery_tick(NULL);
    assert(strcmp(test_status, "100%") == 0 && mjrt_last_text_color == (uint32_t)MJ_COL_TEXT);
    mjrt_batt_soc = -1;  cb_battery_tick(NULL);     /* 读失败显示 -- */
    assert(strcmp(test_status, "--") == 0 && mjrt_last_text_color == (uint32_t)MJ_COL_TEXT);
    mjrt_key(BSP_BTN_OK);                           /* 给分 → COMPUTE:离开 HOME */
    assert(s_state == PG_COMPUTE && !s_t_battery);  /* 定时器在页面销毁前回收 */
    mjrt_shutdown();

    /* ── 8) 算分集成向量 A:4番30符 子荣和 = 7700,COMPUTE→SENDING→COMMITTED 扣分 ── */
    nvs_stub_reset();
    mjrt_boot();
    assert(s_score == MJ_SCORE_INITIAL);
    mjrt_key(BSP_BTN_OK);                            /* HOME 给分 → COMPUTE */
    assert(s_state == PG_COMPUTE && s_comp_rows == 5);
    mjrt_key(BSP_BTN_OK);                            /* 番行进入调值 */
    assert(s_value_mode);
    mjrt_key(BSP_BTN_DOWN); mjrt_key(BSP_BTN_DOWN); mjrt_key(BSP_BTN_DOWN);
    assert(s_han == 4);
    mjrt_key(BSP_BTN_OK);                            /* 锁定 → 符行 */
    assert(!s_value_mode && s_focus_idx == 1 && s_comp_rows == 5);
    for (int i = 0; i < 4; i++) {                    /* 符/和了/对方/我方锁定直通 */
        mjrt_key(BSP_BTN_OK); mjrt_key(BSP_BTN_OK);
    }
    assert(s_focus_idx == (int)s_comp_rows);         /* 焦点移交发送按钮 */
    assert(s_han == 4 && s_fu == 30 && s_win == MJ_WIN_RON);
    mjrt_key(BSP_BTN_OK);                            /* → SENDING */
    assert(s_state == PG_SENDING && s_send_phase == SEND_WAIT);
    assert(s_offer_frame.type == MJ_FRAME_OFFER);
    assert(s_offer_frame.amount == 7700);            /* 30符4番子荣和页面路径算分 */

    sends_before = mjrt_sends;
    cb_offer_tick(NULL);                             /* 200ms 周期广播一拍 */
    assert(mjrt_sends == sends_before + 1);
    assert(mjrt_last_sent.tid == s_offer_frame.tid && mjrt_last_sent.amount == 7700);

    mj_frame_t commit = {
        .type = MJ_FRAME_COMMITTED,
        .tid = s_offer_frame.tid, .amount = 7700, .name = "PEER",
    };
    mjrt_inject(&commit, -40);                       /* 本 tid 首个 COMMITTED */
    assert(s_send_phase == SEND_SUCCESS);
    assert(s_score == MJ_SCORE_INITIAL - 7700);      /* 扣分 */
    assert(mj_store_load(&stored_score, stored_name,
                         sizeof(stored_name)) == ESP_OK);
    assert(stored_score == MJ_SCORE_INITIAL - 7700); /* 扣分已持久化 */
    mjrt_shutdown();

    /* ── 9) 算分集成向量 B(满贯档位):5番荣和子 = 8000,符行隐藏 ── */
    nvs_stub_reset();
    mjrt_boot();
    assert(s_score == MJ_SCORE_INITIAL);
    mjrt_key(BSP_BTN_OK);                            /* → COMPUTE */
    mjrt_key(BSP_BTN_OK);                            /* 番行调值 */
    assert(s_value_mode);
    for (int i = 0; i < 4; i++) mjrt_key(BSP_BTN_DOWN); /* 1 → 5 */
    assert(s_han == 5 && s_comp_rows == 4);          /* 符行整行隐藏 */
    mjrt_key(BSP_BTN_OK);                            /* 锁定 → 和了行 */
    assert(!s_value_mode && s_focus_idx == 1);
    for (int i = 0; i < 3; i++) {                    /* 和了/对方/我方锁定直通 */
        mjrt_key(BSP_BTN_OK); mjrt_key(BSP_BTN_OK);
    }
    assert(s_focus_idx == (int)s_comp_rows);
    mjrt_key(BSP_BTN_OK);                            /* → SENDING */
    assert(s_state == PG_SENDING);
    assert(s_offer_frame.amount == 8000);            /* 档位查表:子荣和满贯 */
    mjrt_shutdown();

    /* ── 10) R5/R6 页面级证据:ADJUST -1000 持久化;SETTINGS 重置确认回 30000 ── */
    nvs_stub_reset();
    mjrt_boot();
    assert(s_score == MJ_SCORE_INITIAL);
    mjrt_key(BSP_BTN_DOWN);                          /* HOME 焦点 → 调整 */
    assert(s_focus_idx == 1);
    mjrt_key(BSP_BTN_OK);                            /* → ADJUST,默认焦点 +1000 */
    assert(s_state == PG_ADJUST && s_focus_idx == 1);
    mjrt_key(BSP_BTN_DOWN);                          /* 焦点 → -1000 */
    assert(s_focus_idx == 2);
    mjrt_key(BSP_BTN_OK);                            /* 执行 -1000(允许负分前先验证正值路径) */
    assert(s_score == MJ_SCORE_INITIAL - 1000);
    assert(mj_store_load(&stored_score, stored_name,
                         sizeof(stored_name)) == ESP_OK);
    assert(stored_score == MJ_SCORE_INITIAL - 1000); /* R5:调整即持久化 */
    mjrt_key(BSP_BTN_UP); mjrt_key(BSP_BTN_UP);      /* 焦点 → 返回键 */
    assert(s_focus_idx == 0);
    mjrt_key(BSP_BTN_OK);                            /* → HOME */
    assert(s_state == PG_HOME && s_focus_idx == 0);
    mjrt_key(BSP_BTN_DOWN); mjrt_key(BSP_BTN_DOWN);  /* 焦点 → 设置 */
    assert(s_focus_idx == 2);
    mjrt_key(BSP_BTN_OK);                            /* → SETTINGS */
    assert(s_state == PG_SETTINGS && s_focus_idx == 1);
    mjrt_key(BSP_BTN_DOWN);                          /* 焦点 → 重置行 */
    assert(s_focus_idx == 2);
    mjrt_key(BSP_BTN_OK);                            /* 进入二次确认(红闪) */
    assert(s_reset_confirm && s_t_blink);
    mjrt_key(BSP_BTN_OK);                            /* 再 OK = 执行重置 */
    assert(!s_reset_confirm && !s_t_blink);
    assert(s_score == MJ_SCORE_INITIAL);
    assert(mj_store_load(&stored_score, stored_name,
                         sizeof(stored_name)) == ESP_OK);
    assert(stored_score == MJ_SCORE_INITIAL);        /* R6:重置确认持久化 */
    mjrt_shutdown();

    /* ── 11) R-ADJ2:ADJUST 确认即本地生效 + 非阻塞广播(新 tid/delta/新分/昵称) ── */
    nvs_stub_reset();
    mjrt_boot();
    assert(s_score == MJ_SCORE_INITIAL);
    mjrt_key(BSP_BTN_DOWN);                          /* HOME 焦点 → 调整 */
    mjrt_key(BSP_BTN_OK);                            /* → ADJUST,默认 +1000 */
    assert(s_state == PG_ADJUST);
    mjrt_key(BSP_BTN_DOWN);                          /* 焦点 → -1000 */
    sends_before = mjrt_sends;
    mjrt_key(BSP_BTN_OK);                            /* 执行 -1000 */
    assert(s_score == MJ_SCORE_INITIAL - 1000);      /* 本地先生效 */
    assert(mj_store_load(&stored_score, stored_name,
                         sizeof(stored_name)) == ESP_OK);
    assert(stored_score == MJ_SCORE_INITIAL - 1000); /* 持久化不变式保持 */
    assert(mjrt_sends == sends_before + 1);          /* 恰好一帧 ADJUST 广播 */
    assert(mjrt_last_was_adjust);
    assert(mjrt_last_sent_adjust.delta == -1000);
    assert(mjrt_last_sent_adjust.score == MJ_SCORE_INITIAL - 1000); /* 调整后新分 */
    assert(mjrt_last_sent_adjust.tid != 0);
    assert(strcmp(mjrt_last_sent_adjust.name, s_name) == 0);
    {
        uint16_t first_tid = mjrt_last_sent_adjust.tid;
        mjrt_key(BSP_BTN_UP);                        /* 焦点 → +1000 */
        sends_before = mjrt_sends;
        mjrt_key(BSP_BTN_OK);                        /* 执行 +1000 */
        assert(s_score == MJ_SCORE_INITIAL);
        assert(mjrt_sends == sends_before + 1);
        assert(mjrt_last_was_adjust && mjrt_last_sent_adjust.delta == 1000);
        assert(mjrt_last_sent_adjust.score == MJ_SCORE_INITIAL);
        assert(mjrt_last_sent_adjust.tid != first_tid); /* 每次确认换新 tid */
    }
    mjrt_shutdown();
    /* 传输层停止:发送 ADJUST 返回错误且无帧出去(页面层据此静默跳过) */
    {
        mj_adjust_t a = { .tid = 1, .delta = -1, .score = 2, .name = "X" };
        mjrt_last_was_adjust = false;                /* 清捕获,验证无新帧 */
        assert(mj_transfer_send_adjust(&a) == ESP_ERR_INVALID_STATE);
        assert(mjrt_sends == sends_before + 1);
        assert(!mjrt_last_was_adjust);               /* 无任何帧出去 */
    }

    /* ── 12) R-ADJ3:收 ADJUST → 模态提醒弹窗(不门控 RSSI/不改分/去重/任意键关) ── */
    nvs_stub_reset();
    mjrt_boot();
    assert(s_score == MJ_SCORE_INITIAL);
    {
        char buf[48];
        /* 弹窗文案纯函数:± 号显式 */
        adjust_delta_text(-1000, buf, sizeof(buf));
        assert(strcmp(buf, "对方调整-1000分") == 0);
        adjust_delta_text(1000, buf, sizeof(buf));
        assert(strcmp(buf, "对方调整+1000分") == 0);
        adjust_score_text(29000, buf, sizeof(buf));
        assert(strcmp(buf, "当前分数29000分") == 0);
    }
    {
        mj_frame_t offer_late = {
            .type = MJ_FRAME_OFFER, .tid = 0x3333, .amount = 500, .name = "PEER",
        };
        mj_adjust_t a = { .tid = 0x5A5A, .delta = -1000, .score = 29000 };
        strcpy(a.name, "MJ-1A2B");

        mjrt_inject_adjust(&a, -70);                 /* -70 远距:提醒无 RSSI 门控 */
        assert(s_ui.popup);                          /* 弹窗可见 */
        assert(s_adj_popup.tid == 0x5A5A && s_adj_popup.delta == -1000);
        assert(strcmp(s_adj_popup.name, "MJ-1A2B") == 0);
        assert(s_score == MJ_SCORE_INITIAL);         /* 提醒不改本机分数 */
        assert(strcmp(test_status, "当前分数29000分") == 0); /* 末次上屏文本=分数行 */

        /* 弹窗期间 OFFER 全弃(既有 :1218 语义对提醒弹窗同样生效) */
        for (int i = 0; i < MJ_GATE_STREAK_N; i++) mjrt_inject(&offer_late, -13);
        assert(s_score == MJ_SCORE_INITIAL && !s_t_commit);

        mjrt_key(BSP_BTN_UP);                        /* 任意键(UP)关闭 */
        assert(!s_ui.popup);
        mjrt_inject_adjust(&a, -70);                 /* 同 tid 二次:去重不再弹 */
        assert(!s_ui.popup);

        mj_adjust_t b = { .tid = 0x5A5B, .delta = 100, .score = 31000 };
        strcpy(b.name, "MJ-1A2B");
        mjrt_inject_adjust(&b, -20);                 /* 新 tid 再弹 */
        assert(s_ui.popup);
        mjrt_key(BSP_BTN_DOWN);                      /* 任意键(DOWN)关闭 */
        assert(!s_ui.popup);

        /* 弹窗关闭后重发的 OFFER 照常受理(既有门控语义不受影响) */
        for (int i = 0; i < MJ_GATE_STREAK_N; i++) mjrt_inject(&offer_late, -13);
        assert(s_score == MJ_SCORE_INITIAL + 500);
        assert(s_t_commit);
    }
    mjrt_shutdown();

    puts("mahjong page runtime tests: PASS");
    return 0;
}
