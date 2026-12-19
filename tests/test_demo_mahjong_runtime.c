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
/* demo_runtime.c 自上游基线起为 demo 页面补齐了一批 LVGL 强定义桩;
 * 本测试用 mj_page_stubs.h 的弱定义 + 本文件强定义接管同一批符号。
 * 单 TU 内先改名 demo_runtime.c 的定义,避免同名重定义;改名后的副本
 * 随 --gc-sections 消除。lv_label_set_text 仍由本文件强定义接管,
 * 以记录"每对象文本"支撑 R6/R7/R8 文案断言。 */
#define lv_label_set_text          mjrt_dr_lv_label_set_text
#define lv_color_hex               mjrt_dr_lv_color_hex
#define lv_obj_create              mjrt_dr_lv_obj_create
#define lv_label_create            mjrt_dr_lv_label_create
#define lv_obj_set_size            mjrt_dr_lv_obj_set_size
#define lv_obj_set_width           mjrt_dr_lv_obj_set_width
#define lv_obj_set_style_radius    mjrt_dr_lv_obj_set_style_radius
#define lv_obj_set_style_bg_color  mjrt_dr_lv_obj_set_style_bg_color
#define lv_obj_set_style_border_width mjrt_dr_lv_obj_set_style_border_width
#define lv_obj_set_style_text_color mjrt_dr_lv_obj_set_style_text_color
#define lv_obj_set_style_text_align mjrt_dr_lv_obj_set_style_text_align
#define lv_obj_set_style_text_font mjrt_dr_lv_obj_set_style_text_font
#define lv_obj_center              mjrt_dr_lv_obj_center
#define lv_obj_align               mjrt_dr_lv_obj_align
#define lv_obj_delete              mjrt_dr_lv_obj_delete
#define lv_screen_load             mjrt_dr_lv_screen_load
#define lv_timer_create            mjrt_dr_lv_timer_create
#define lv_timer_delete            mjrt_dr_lv_timer_delete
#include "demo_stubs/demo_runtime.c"
#undef lv_label_set_text
#undef lv_color_hex
#undef lv_obj_create
#undef lv_label_create
#undef lv_obj_set_size
#undef lv_obj_set_width
#undef lv_obj_set_style_radius
#undef lv_obj_set_style_bg_color
#undef lv_obj_set_style_border_width
#undef lv_obj_set_style_text_color
#undef lv_obj_set_style_text_align
#undef lv_obj_set_style_text_font
#undef lv_obj_center
#undef lv_obj_align
#undef lv_obj_delete
#undef lv_screen_load
#undef lv_timer_create
#undef lv_timer_delete

#define lv_obj_create               mjrt_shadow_lv_obj_create
#define lv_label_create             mjrt_shadow_lv_label_create
#define lv_obj_add_state            mjrt_shadow_lv_obj_add_state
#define lv_obj_remove_state         mjrt_shadow_lv_obj_remove_state
#define lv_obj_set_style_text_color mjrt_shadow_lv_obj_set_style_text_color
#define lv_obj_set_style_text_font  mjrt_shadow_lv_obj_set_style_text_font
#define lv_font_get_glyph_dsc       mjrt_shadow_lv_font_get_glyph_dsc
#include "demo_stubs/mj_page_stubs.h"
#undef lv_obj_create
#undef lv_label_create
#undef lv_obj_add_state
#undef lv_obj_remove_state
#undef lv_obj_set_style_text_color
#undef lv_obj_set_style_text_font
#undef lv_font_get_glyph_dsc

/* 强定义原型:保证随后并入的 demo_mahjong.c 调用点可见(-Werror 下隐式声明即错) */
lv_obj_t *lv_obj_create(lv_obj_t *parent);
lv_obj_t *lv_label_create(lv_obj_t *parent);
void lv_obj_add_state(lv_obj_t *object, int state);
void lv_obj_remove_state(lv_obj_t *object, int state);
void lv_obj_set_style_text_color(lv_obj_t *object, uint32_t color, int selector);
void lv_obj_set_style_text_font(lv_obj_t *object, const lv_font_t *font, int selector);
bool lv_font_get_glyph_dsc(const lv_font_t *font, lv_font_glyph_dsc_t *dsc_out,
                           uint32_t letter, uint32_t next_letter);
void lv_obj_invalidate(lv_obj_t *object); /* 宿主桩未覆盖的 LVGL API,T4 起页面使用 */
void lv_label_set_text(lv_obj_t *object, const char *text); /* T2:每对象文本记录 */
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

/* T4:每对象字体记录(R9 三处昵称面字体句柄断言)+ 可控 CJK 字形集
 * (D4 层②谓词/sanitize 的字形判据注入;空集=无任何 CJK 字形)。 */
static const lv_font_t *mjrt_obj_font[MJRT_OBJ_POOL];
void lv_obj_set_style_text_font(lv_obj_t *object, const lv_font_t *font, int selector)
{
    (void)selector;
    mjrt_obj_font[mjrt_obj_idx(object)] = font;
}
static const lv_font_t *mjrt_font_of(const lv_obj_t *o)
{
    return mjrt_obj_font[mjrt_obj_idx(o)];
}

static uint32_t mjrt_cjk_glyphs[32];
static unsigned mjrt_cjk_glyph_n;
static void mjrt_set_cjk_glyphs(const char *utf8chars)
{
    mjrt_cjk_glyph_n = 0;
    for (const char *p = utf8chars; *p != '\0';) {
        uint32_t cp;
        size_t adv;
        assert(mj_utf8_decode(p, strlen(p), &cp, &adv));
        assert(mjrt_cjk_glyph_n < sizeof(mjrt_cjk_glyphs) / sizeof(mjrt_cjk_glyphs[0]));
        mjrt_cjk_glyphs[mjrt_cjk_glyph_n++] = cp;
        p += adv;
    }
}
bool lv_font_get_glyph_dsc(const lv_font_t *font, lv_font_glyph_dsc_t *dsc_out,
                           uint32_t letter, uint32_t next_letter)
{
    (void)font; (void)dsc_out; (void)next_letter;
    for (unsigned i = 0; i < mjrt_cjk_glyph_n; i++) {
        if (mjrt_cjk_glyphs[i] == letter) return true;
    }
    return false;
}

static bool mjrt_focused(const lv_obj_t *o)
{
    return (mjrt_obj_state[mjrt_obj_idx(o)] & LV_STATE_FOCUSED) != 0;
}
static unsigned mjrt_inval_of(const lv_obj_t *o)
{
    return mjrt_obj_inval[mjrt_obj_idx(o)];
}

/* T2:每对象文本记录(替代 demo_runtime 的全局 test_status 单槽;
 * test_status 语义保持——仍写"最后一次"文本,既有用例不受影响)。 */
static char mjrt_obj_text[MJRT_OBJ_POOL][40];
static unsigned mjrt_text_seq[MJRT_OBJ_POOL];
static unsigned mjrt_text_clock;

void lv_label_set_text(lv_obj_t *object, const char *text)
{
    snprintf(test_status, sizeof(test_status), "%s", text);
    unsigned idx = mjrt_obj_idx(object);
    snprintf(mjrt_obj_text[idx], sizeof(mjrt_obj_text[idx]), "%s", text ? text : "");
    mjrt_text_seq[idx] = ++mjrt_text_clock;
}

/* 自 marker 之后是否有对象被写入 text(建页期文案断言;对象池不回收,须按时序过滤) */
static bool mjrt_text_seen_since(const char *text, unsigned marker)
{
    for (unsigned i = 0; i < mjrt_obj_n; i++) {
        if (mjrt_text_seq[i] > marker && strcmp(mjrt_obj_text[i], text) == 0) return true;
    }
    return false;
}

/* T4/R9:按文本定位对象并取其字体句柄(弹窗对端名 label 未存 s_ui,
 * 以时序过滤+文本匹配定位);找不到返回 NULL。 */
static const lv_font_t *mjrt_font_of_text(const char *text, unsigned marker)
{
    for (unsigned i = 0; i < mjrt_obj_n; i++) {
        if (mjrt_text_seq[i] > marker && strcmp(mjrt_obj_text[i], text) == 0) {
            return mjrt_obj_font[i];
        }
    }
    return NULL;
}

/* ───────────── esp_wifi 桩实现(存活断言,仿 wifi runtime 测试) ───────────── */
static bool mjrt_wifi_live, mjrt_wifi_running;
static unsigned mjwc_order, mjwc_wifi_init_order; /* T6:进入/退出设置的全局顺序检查 */

esp_err_t esp_wifi_init(const wifi_init_config_t *cfg) {
    (void)cfg;
    assert(!mjrt_wifi_live);
    mjrt_wifi_live = true;
    mjwc_wifi_init_order = ++mjwc_order; /* STA 重启时间线(退出设置顺序断言用) */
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

/* ───────────── mj_webconf 桩(T6:进入/退出序列与回调注册捕获) ─────────────
 * webconf 模块不并入本 TU;这里以桩固化页面↔模块契约:
 *   - start 前传输层必须已拆除(断言真实 transfer 状态 s_active == false);
 *   - start 被调时"正在开启"UI 必须已先画好(T6 修正案 1);
 *   - stop 必须先于传输层 STA 重启(顺序序号)。
 * QR 组件同文件提供桩:捕获 payload 与创建次数。 */
static bool mjwc_started, mjwc_saw_opening;
static int mjwc_starts, mjwc_qr_creates;
static char mjwc_started_ssid[16];
static esp_err_t mjwc_start_result = ESP_OK;
static bool (*mjwc_save_fn)(const char *);
static void (*mjwc_saved_cb)(const char *);
static bool (*mjwc_cp_pred)(uint32_t); /* T4:D4 层②谓词注册捕获 */
static char mjwc_qr_data[96];
static unsigned mjwc_stop_order;

esp_err_t mj_webconf_start(const char *ssid)
{
    assert(!mjwc_started && ssid && ssid[0]);
    /* 顺序契约 1:进入设置先 mj_transfer_stop(真实 transfer 状态为证) */
    assert(!s_active);
    /* 顺序契约 2(T6 修正案 1):opening 界面先于 start 完成出现 */
    mjwc_saw_opening = (s_set_phase == SET_OPENING) && s_ui.set_state != NULL;
    snprintf(mjwc_started_ssid, sizeof(mjwc_started_ssid), "%s", ssid);
    mjwc_starts++; /* 计失败重试 */
    if (mjwc_start_result != ESP_OK) return mjwc_start_result;
    mjwc_started = true;
    return ESP_OK;
}

void mj_webconf_stop(void)
{
    assert(mjwc_started);
    mjwc_started = false;
    mjwc_stop_order = ++mjwc_order;
}

void mj_webconf_qr_payload(char *buf, size_t len)
{
    snprintf(buf, len, "WIFI:T:WPA;S:%s;P:TESTPW12345;;", mjwc_started_ssid);
}

void mj_webconf_set_save_hook(bool (*fn)(const char *)) { mjwc_save_fn = fn; }
void mj_webconf_set_on_nickname_saved(void (*cb)(const char *)) { mjwc_saved_cb = cb; }
void mj_webconf_set_codepoint_predicate(bool (*pred)(uint32_t)) { mjwc_cp_pred = pred; }

/* ───────────── lv_qrcode 桩(宿主桩 lvgl.h 无此组件) ───────────── */
lv_obj_t *lv_qrcode_create(lv_obj_t *parent) { mjwc_qr_creates++; return lv_obj_create(parent); }
void lv_qrcode_set_size(lv_obj_t *obj, int32_t size) { (void)obj; assert(size > 0 && size <= 200); }
void lv_qrcode_set_dark_color(lv_obj_t *obj, uint32_t color) { (void)obj; (void)color; }
void lv_qrcode_set_light_color(lv_obj_t *obj, uint32_t color) { (void)obj; (void)color; }
void lv_qrcode_set_data(lv_obj_t *obj, const char *data)
{
    (void)obj;
    snprintf(mjwc_qr_data, sizeof(mjwc_qr_data), "%s", data);
}
void lv_qrcode_set_quiet_zone(lv_obj_t *obj, bool enable) { (void)obj; assert(enable); }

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
    /* T6:webconf 会话与 QR 画布不越生命周期 */
    assert(!mjwc_started && !s_webconf_active);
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
    char stored_name[MJ_NAME_MAX_BYTES + 1];
    unsigned sends_before;

    /* ── 0) 视觉稿几何(给分流程 2026-10):台账 (12,36) 216 宽,行高 40、合计 44;
     *        五行/四行台账底不越发送钮 (12,286);发送钮贴底;值右缘+右三角不出卡 ── */
    assert(MJ_ROW_H >= 40);                                /* spec R5 行高下限 */
    assert(MJ_LEDGER_Y + MJ_LEDGER_H(5) <= MJ_SEND_BTN_Y); /* 五行台账 246 高 */
    assert(MJ_LEDGER_Y + MJ_LEDGER_H(4) <= MJ_SEND_BTN_Y); /* 四行(番≥5 隐符行) 206 高 */
    assert(MJ_SEND_BTN_Y + MJ_SEND_BTN_H <= MJ_SCREEN_H);  /* 发送按钮底边 ≤320 */
    assert(MJ_VALUE_EDGE + MJ_CHEV_GAP + MJ_CHEV_W
           <= MJ_LEDGER_X + MJ_LEDGER_W - MJ_BORDER_W);    /* 值右缘 x=200+三角在卡内 */
    /* 标题点组(荣和·圆点·自摸)右端不侵入值列(值列最左 MJ_VALUE_X) */
    assert(MJ_TITLE_X + 2 * mj_text_width_px(MJT_RON) + 2 * MJ_DOT_GAP + MJ_DOT_SIZE
           <= MJ_VALUE_X);

    /* ── 0b) R6 文本完整性:纯值(视觉稿去尖括号)与标题按 app_font_20
     *        实测上界标定;返回 chip/重置行文案不溢出 ── */
    assert(MJ_ROW_W == MJ_LEDGER_W - 2 * MJ_BORDER_W);
    assert(mj_text_width_px(MJT_OPP_PARENT) == 40);          /* 对方 */
    assert(mj_text_width_px(MJT_ME_PARENT) == 40);           /* 我方 */
    assert(mj_text_width_px(MJT_RON) <= MJ_VALUE_W);         /* 值:荣和 40px */
    assert(mj_text_width_px(MJT_TSUMO) <= MJ_VALUE_W);       /* 值:自摸 */
    assert(mj_text_width_px("110") <= MJ_VALUE_W);           /* 值:最长数值 36px */
    assert(mj_text_width_px(MJT_PARENT) <= MJ_VALUE_W);
    assert(mj_text_width_px(MJT_CHILD) <= MJ_VALUE_W);
    assert(mj_text_width_px(MJT_BACK) <= MJ_BACK_BTN_W - 2); /* R8:返回 chip 内不溢出 */
    assert(mj_text_width_px(MJT_RESET_TO) == 100);           /* R5:重置30000 上界 */
    assert(mj_text_width_px(MJT_RESET) + mj_text_width_px(MJT_RESET_TO)
           + 2 * MJ_COMP_PAD_X + 8 <= 214);                  /* R5:重置行标题+值不溢出 */

    /* ── 1) 生命周期:enter/start/stop/exit 后句柄全归零;重复 start/stop 幂等 ── */
    nvs_stub_reset();
    nvs_stub_set_mac(0x24, 0x6F, 0x28, 0x7A, 0xAB, 0xCD);
    mjrt_boot();
    assert(s_score == MJ_SCORE_INITIAL);            /* 首次 load 自愈默认 30000 */
    /* 默认名 "MJ-ABCD" 经 sanitize_name 规整(D4:'-' 放行,连字符原样上屏) */
    assert(strcmp(s_name, "MJ-ABCD") == 0);
    /* 1c) D4 修订版 sanitize(UTF-8 感知):大小写/'-' 保留;非法 ASCII→'0';
     *     有字形 CJK 原样保留(字形集注入);无字形码点→'0';码点边界截断 ≤15B */
    mjrt_set_cjk_glyphs("东风一号五个汉字");
    snprintf(s_name, sizeof(s_name), "%s", "Cinvy");
    sanitize_name();
    assert(strcmp(s_name, "Cinvy") == 0);               /* 大小写混合原样保留 */
    snprintf(s_name, sizeof(s_name), "%s", "MJ-1A2B");
    sanitize_name();
    assert(strcmp(s_name, "MJ-1A2B") == 0);             /* 默认名连字符保留 */
    snprintf(s_name, sizeof(s_name), "%s", "Ab c#9");
    sanitize_name();
    assert(strcmp(s_name, "Ab0c09") == 0);              /* 非法字符 → '0' */
    snprintf(s_name, sizeof(s_name), "%s", "东风一号");
    sanitize_name();
    assert(strcmp(s_name, "东风一号") == 0);             /* 有字形 CJK 原样(12B) */
    snprintf(s_name, sizeof(s_name), "%s", "东风ABC");
    sanitize_name();
    assert(strcmp(s_name, "东风ABC") == 0);             /* 混合 ASCII+CJK */
    snprintf(s_name, sizeof(s_name), "%s", "风龜A");    /* 龜 U+9F9C:字形集外 */
    sanitize_name();
    assert(strcmp(s_name, "风0A") == 0);                /* 无字形码点 → '0' */
    snprintf(s_name, sizeof(s_name), "%s", "五个汉字五"); /* 5 汉字 = 15B 恰满 */
    sanitize_name();
    assert(strcmp(s_name, "五个汉字五") == 0);           /* 15B 边界原样保留 */
    snprintf(s_name, sizeof(s_name), "%s", "\xe4\xb8" "A"); /* 东 截断为 2B */
    sanitize_name();
    assert(strcmp(s_name, "00A") == 0);                 /* 非良构字节 → '0' */
    snprintf(s_name, sizeof(s_name), "%s", "MJ-ABCD");  /* 恢复 NVS 一致态 */
    /* T4/R9:HOME 昵称 label 字体句柄 = CJK 字体;其余 UI 文本字体不动 */
    assert(mjrt_font_of(s_ui.home_name) == &app_font_cjk_20);
    assert(mjrt_font_of(s_ui.home_batt) == &app_font_20);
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
    /* D4 修订:'-' 在保存校验放行(兜底已删),默认名原样落盘、屏上不变 */
    assert(strcmp(stored_name, "MJ-ABCD") == 0);
    assert(strcmp(s_name, "MJ-ABCD") == 0);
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

    /* ── 8b) R6/R8:给分页左上返回 chip;焦点序列 返回→选择行→发送;
     *        调整页返回 chip 文案/焦点行为一致(MJT_IGNORE 已删除)。
     *        与向量 A 共节一次启动(宿主信号量池按创建计费,不加新 boot)。 ── */
    nvs_stub_reset();
    mjrt_boot();
    assert(s_score == MJ_SCORE_INITIAL);
    unsigned m = mjrt_text_clock;
    mjrt_key(BSP_BTN_OK);                            /* → COMPUTE */
    assert(s_state == PG_COMPUTE);
    assert(s_ui.comp_back);                          /* 返回 chip 存在 */
    assert(mjrt_text_seen_since(MJT_BACK, m));       /* 给分页渲染"返回" */
    assert(s_focus_cnt == (int)s_comp_rows + 2);     /* chip + 可见行 + 发送 */
    assert(s_focus_objs[0] == s_ui.comp_back);       /* 焦点序列首位=返回 */
    assert(s_focus_idx == 1);                        /* 默认焦点=首行(非 chip) */
    assert(mjrt_focused(s_focus_objs[1]) && !mjrt_focused(s_ui.comp_back));
    mjrt_key(BSP_BTN_UP);                            /* 首行 UP → 返回 chip */
    assert(s_focus_idx == 0 && mjrt_focused(s_ui.comp_back));
    assert(!mjrt_focused(s_focus_objs[1]));
    mjrt_key(BSP_BTN_DOWN);                          /* chip DOWN → 回首行 */
    assert(s_focus_idx == 1 && mjrt_focused(s_focus_objs[1]));
    mjrt_key(BSP_BTN_UP); mjrt_key(BSP_BTN_OK);      /* chip OK → HOME */
    assert(s_state == PG_HOME);
    m = mjrt_text_clock;
    mjrt_key(BSP_BTN_DOWN); mjrt_key(BSP_BTN_OK);    /* → ADJUST */
    assert(s_state == PG_ADJUST);
    assert(mjrt_text_seen_since(MJT_BACK, m));       /* 调整页渲染"返回"(非"忽略") */
    assert(s_focus_idx == 1);                        /* 默认焦点=首个调整项 */
    mjrt_key(BSP_BTN_UP);                            /* → 返回 chip */
    assert(s_focus_idx == 0);
    mjrt_key(BSP_BTN_OK);                            /* chip OK → HOME */
    assert(s_state == PG_HOME);

    /* ── 8c) 焦点修复:给分页发送钮加入 UP/DOWN 循环。不锁定任何行,
     *        首行 DOWN 直抵发送钮,OK 进入 SENDING;发送钮 UP 回末行、
     *        DOWN 回绕返回 chip。(复用 8b 启动,不加新 boot。) ── */
    mjrt_key(BSP_BTN_OK);                            /* HOME 给分 → COMPUTE */
    assert(s_state == PG_COMPUTE && s_comp_rows == 5);
    assert(s_focus_idx == 1);                        /* 默认焦点=首行 */
    for (int i = 0; i < (int)s_comp_rows; i++) mjrt_key(BSP_BTN_DOWN);
    assert(s_focus_idx == (int)s_comp_rows + 1);     /* 未经任何锁定直抵发送钮 */
    assert(mjrt_focused(s_ui.comp_send) && !mjrt_focused(s_ui.comp_back));
    mjrt_key(BSP_BTN_OK);                            /* 发送钮 OK → SENDING */
    assert(s_state == PG_SENDING && s_send_phase == SEND_WAIT);
    assert(s_offer_frame.amount > 0);                /* 当前选择即时算分可发 */
    mjrt_key(BSP_BTN_OK);                            /* SEND_WAIT 任意键取消 → COMPUTE */
    assert(s_state == PG_COMPUTE);                   /* (phase 残留到下次发送才重置) */
    assert(s_focus_idx == 1);                        /* 取消回页默认焦点回首行 */
    for (int i = 0; i < (int)s_comp_rows; i++) mjrt_key(BSP_BTN_DOWN);
    assert(s_focus_idx == (int)s_comp_rows + 1);     /* 再次直抵发送钮 */
    mjrt_key(BSP_BTN_UP);                            /* 发送钮 UP → 末行 */
    assert(s_focus_idx == (int)s_comp_rows && !mjrt_focused(s_ui.comp_send));
    mjrt_key(BSP_BTN_DOWN);                          /* 末行 DOWN → 发送钮 */
    assert(s_focus_idx == (int)s_comp_rows + 1);
    mjrt_key(BSP_BTN_DOWN);                          /* 发送钮 DOWN → 回绕返回 chip */
    assert(s_focus_idx == 0 && mjrt_focused(s_ui.comp_back));
    mjrt_key(BSP_BTN_UP);                            /* chip UP → 回绕发送钮 */
    assert(s_focus_idx == (int)s_comp_rows + 1 && mjrt_focused(s_ui.comp_send));
    mjrt_key(BSP_BTN_DOWN);                          /* 发送钮 DOWN → 回绕返回 chip */
    mjrt_key(BSP_BTN_OK);                            /* chip OK → HOME(复原向量 A 起点) */
    assert(s_state == PG_HOME);

    /* ── 8) 算分集成向量 A:4番30符 子荣和 = 7700,COMPUTE→SENDING→COMMITTED 扣分 ── */
    mjrt_key(BSP_BTN_OK);                            /* HOME 给分 → COMPUTE */
    assert(s_state == PG_COMPUTE && s_comp_rows == 5);
    mjrt_key(BSP_BTN_OK);                            /* 番行进入调值 */
    assert(s_value_mode);
    mjrt_key(BSP_BTN_DOWN); mjrt_key(BSP_BTN_DOWN); mjrt_key(BSP_BTN_DOWN);
    assert(s_han == 4);
    mjrt_key(BSP_BTN_OK);                            /* 锁定 → 符行 */
    assert(!s_value_mode && s_focus_idx == 2 && s_comp_rows == 5);
    for (int i = 0; i < 4; i++) {                    /* 符/和了/对方/我方锁定直通 */
        mjrt_key(BSP_BTN_OK); mjrt_key(BSP_BTN_OK);
    }
    assert(s_focus_idx == (int)s_comp_rows + 1);     /* 焦点移交发送按钮(行 +1 为返回 chip) */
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
    assert(!s_value_mode && s_focus_idx == 2);
    for (int i = 0; i < 3; i++) {                    /* 和了/对方/我方锁定直通 */
        mjrt_key(BSP_BTN_OK); mjrt_key(BSP_BTN_OK);
    }
    assert(s_focus_idx == (int)s_comp_rows + 1);
    mjrt_key(BSP_BTN_OK);                            /* → SENDING */
    assert(s_state == PG_SENDING);
    assert(s_offer_frame.amount == 8000);            /* 档位查表:子荣和满贯 */

    /* ── 9c) R7:发送中任意键(UP/DOWN/OK)取消——与超时同一拆除路径回给分页;
     *        取消后迟到 COMMITTED 忽略、本机分数不变、选择模型保留。
     *        超时回归复用本节 SENDING 起点(宿主信号量池按创建计费,不加新 boot)。 ── */
    {
        int32_t score_before = s_score;
        sends_before = mjrt_sends;
        unsigned m = mjrt_text_clock;
        uint32_t stale_tid = 0;                      /* 9d:最后一次取消的 tid */
        cb_send_timeout_tick(NULL);                      /* 超时定时器到期 */
        mjrt_pump();                                     /* 消化 MJ_EV_SEND_TIMEOUT */
        assert(s_state == PG_SENDING && s_send_phase == SEND_TIMEOUT);
        assert(!s_t_offer && !s_t_timeout && !s_t_breathe);
        assert(s_score == score_before);                 /* 超时未扣分 */
        assert(mjrt_text_seen_since(MJT_TIMEOUT, m));    /* 超时文案上屏 */
        assert(mjrt_sends == sends_before);              /* 拆除后无补发 */
        mjrt_key(BSP_BTN_OK);                            /* 超时页任意键 → HOME */
        assert(s_state == PG_HOME);

        static const bsp_btn_t k_cancel_keys[3] = { BSP_BTN_OK, BSP_BTN_UP, BSP_BTN_DOWN };
        for (int round = 0; round < 3; round++) {
            mjrt_key(BSP_BTN_OK);                        /* → COMPUTE */
            mjrt_key(BSP_BTN_OK);                        /* 番行调值 */
            mjrt_key(BSP_BTN_DOWN);                      /* 番 1→2(验证模型保留) */
            mjrt_key(BSP_BTN_OK);                        /* 锁定 → 符行 */
            for (int i = 0; i < 4; i++) {                /* 直通至发送按钮 */
                mjrt_key(BSP_BTN_OK); mjrt_key(BSP_BTN_OK);
            }
            assert(s_focus_idx == (int)s_comp_rows + 1);
            mjrt_key(BSP_BTN_OK);                        /* → SENDING */
            assert(s_state == PG_SENDING && s_send_phase == SEND_WAIT);
            assert(s_t_offer && s_t_timeout && s_t_breathe);
            uint32_t tid = s_offer_frame.tid;
            int32_t amount = s_offer_frame.amount;
            score_before = s_score;

            mjrt_key(k_cancel_keys[round]);              /* 任意键取消 */
            assert(s_state == PG_COMPUTE);               /* 回给分页 */
            assert(!s_t_offer && !s_t_timeout && !s_t_breathe); /* 超时同一拆除 */
            assert(s_score == score_before);             /* 本机分数不变 */
            assert(s_han == 2);                          /* 选择模型保留 */
            assert(mj_store_load(&stored_score, stored_name,
                                 sizeof(stored_name)) == ESP_OK);
            assert(stored_score == score_before);        /* NVS 不变式保持 */

            /* 取消后迟到的 COMMITTED:无进行中尝试,忽略且分数不变 */
            mj_frame_t late = {
                .type = MJ_FRAME_COMMITTED,
                .tid = tid, .amount = amount, .name = "PEER",
            };
            mjrt_inject(&late, -40);
            assert(s_state == PG_COMPUTE && s_score == score_before);
            stale_tid = tid;                         /* 供 9d minor#2 向量使用 */

            mjrt_key(BSP_BTN_UP); mjrt_key(BSP_BTN_OK);  /* 返回 chip → HOME */
            assert(s_state == PG_HOME);
        }

        /* ── 9d) W1 审查 minor#2:取消 → 立即再进 SEND_WAIT(新 tid)→
         *        旧 tid 的迟到 COMMITTED 注入 → tid 不匹配被忽略:
         *        SEND_WAIT 保持、分数不变;新 tid COMMITTED 照常受理(对照)。 ── */
        {
            mjrt_key(BSP_BTN_OK);                    /* HOME → COMPUTE */
            mjrt_key(BSP_BTN_OK);                    /* 番行调值 */
            mjrt_key(BSP_BTN_DOWN);                  /* 番 1→2 */
            mjrt_key(BSP_BTN_OK);                    /* 锁定 → 符行 */
            for (int i = 0; i < 4; i++) {
                mjrt_key(BSP_BTN_OK); mjrt_key(BSP_BTN_OK); /* 直通发送钮 */
            }
            mjrt_key(BSP_BTN_OK);                    /* → SENDING(新 tid) */
            assert(s_state == PG_SENDING && s_send_phase == SEND_WAIT);
            assert(s_offer_frame.tid != stale_tid);  /* 新尝试换新 tid */
            int32_t score_before2 = s_score;

            mj_frame_t stale = {
                .type = MJ_FRAME_COMMITTED,
                .tid = stale_tid, .amount = 7700, .name = "PEER",
            };
            mjrt_inject(&stale, -40);                /* 旧 tid 迟到帧 */
            assert(s_state == PG_SENDING && s_send_phase == SEND_WAIT);
            assert(!s_commit_seen);                  /* 未受理 */
            assert(s_score == score_before2);        /* 分数不变 */

            mj_frame_t fresh = {
                .type = MJ_FRAME_COMMITTED,
                .tid = s_offer_frame.tid, .amount = s_offer_frame.amount,
                .name = "PEER",
            };
            mjrt_inject(&fresh, -40);                /* 对照:新 tid 受理 */
            assert(s_send_phase == SEND_SUCCESS);
            assert(s_score == score_before2 - s_offer_frame.amount);
        }
    }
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
        strcpy(a.name, "东风一号");                     /* R9:对端中文昵称 */

        unsigned m_popup = mjrt_text_clock;
        mjrt_inject_adjust(&a, -70);                 /* -70 远距:提醒无 RSSI 门控 */
        assert(s_ui.popup);                          /* 弹窗可见 */
        assert(s_adj_popup.tid == 0x5A5A && s_adj_popup.delta == -1000);
        assert(strcmp(s_adj_popup.name, "东风一号") == 0);
        assert(s_score == MJ_SCORE_INITIAL);         /* 提醒不改本机分数 */
        assert(strcmp(test_status, "当前分数29000分") == 0); /* 末次上屏文本=分数行 */
        /* T4/R9:弹窗对端名 label 字体句柄 = CJK 字体 */
        assert(mjrt_font_of_text("东风一号", m_popup) == &app_font_cjk_20);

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

    /* ── 13) T6:SETTINGS 网页配网(挂靠本启动:宿主信号量池按创建计费,
     *        全文件只允许本节多出传输重启;进入序列/QR 页/重置保留/
     *        退出序列/昵称刷新/失败重试) ── */
    {
        /* 进入序列一:传输层存活时进入设置 → 页面先试 mj_transfer_stop。
         * 宿主桩 take 即败(stop 超时分支)→ 错误页 + 状态保持可重试:
         * 恰好验证"stop 先于配网"与超时不静默吞掉的设备语义。 */
        mjrt_key(BSP_BTN_UP);                           /* 回 HOME 顶部(弹窗测试后焦点任意) */
        while (s_focus_idx != 2) mjrt_key(BSP_BTN_DOWN);
        assert(s_focus_idx == 2);
        mjrt_key(BSP_BTN_OK);                           /* → SETTINGS(stop 超时) */
        assert(s_state == PG_SETTINGS && s_set_phase == SET_ERROR);
        assert(!mjwc_started);                          /* 未起配网 */
        /* stop 超时:s_active 已摘(帧丢弃),worker 句柄保留可重试(transfer 契约) */
        assert(s_transfer_started && s_worker && mjrt_wifi_live);

        /* 宿主协议:传输层停止由测试线程完成(与 mjrt_stop_drain 同法)。 */
        assert(mj_transfer_stop() == ESP_ERR_TIMEOUT);
        test_run_worker(s_worker);
        assert(mj_transfer_stop() == ESP_OK);
        s_transfer_started = false;

        /* 重试 → QR 就绪页:opening 先画(桩内断言)、start 前传输层已拆
         * (桩内断言)、SSID=昵称 */
        mjrt_key(BSP_BTN_OK);                           /* 焦点在重试 */
        assert(s_state == PG_SETTINGS && s_set_phase == SET_READY);
        assert(mjwc_saw_opening);                       /* 修正案 1:正在开启先于 start */
        assert(strcmp(mjwc_started_ssid, s_name) == 0);
        assert(!s_active && !mjrt_wifi_live);
        assert(mjwc_save_fn && mjwc_saved_cb && mjwc_cp_pred); /* 接缝已注册(含 T4 谓词) */
        assert(mjwc_qr_creates >= 1);
        assert(strncmp(mjwc_qr_data, "WIFI:T:WPA;S:", 12) == 0);
        assert(strstr(mjwc_qr_data, mjwc_started_ssid) != NULL);
        assert(s_focus_idx == 0);                       /* 默认焦点=返回(防误触重置) */
        /* T4/R9:设置页昵称行字体句柄 = CJK 字体 */
        assert(mjrt_font_of(s_ui.set_name) == &app_font_cjk_20);

        /* 重置分数入口(R5)与二次确认保留:焦点 1=重置 */
        mjrt_key(BSP_BTN_DOWN);
        assert(s_focus_idx == 1);
        mjrt_key(BSP_BTN_OK);                           /* 进入二次确认(红闪) */
        assert(s_reset_confirm && s_t_blink);
        mjrt_key(BSP_BTN_OK);                           /* 再 OK = 执行重置 */
        assert(!s_reset_confirm && !s_t_blink);
        assert(s_score == MJ_SCORE_INITIAL);
        assert(mj_store_load(&stored_score, stored_name,
                             sizeof(stored_name)) == ESP_OK);
        assert(stored_score == MJ_SCORE_INITIAL);       /* R6:重置确认持久化 */

        /* 网页保存昵称(R3):save 钩子保分数只写昵称;saved 回调经
         * MJ_EV_REFRESH 持锁刷新屏上昵称标签。 */
        assert(mjwc_save_fn("LUCKY7"));
        assert(mj_store_load(&stored_score, stored_name,
                             sizeof(stored_name)) == ESP_OK);
        assert(stored_score == MJ_SCORE_INITIAL &&
               strcmp(stored_name, "LUCKY7") == 0);
        mjwc_saved_cb("LUCKY7");                        /* httpd 任务上下文模拟 */
        test_run_worker(s_page_task);                   /* 页面任务消化 REFRESH */
        assert(strcmp(s_name, "LUCKY7") == 0);
        assert(strcmp(test_status, "LUCKY7") == 0);     /* SETTINGS 昵称标签已刷 */

        /* 退出序列:webconf_stop 先于 STA 重启;传输层恢复;回 HOME */
        assert(mjwc_started);
        mjrt_key(BSP_BTN_UP);                           /* 焦点 → 返回 */
        assert(s_focus_idx == 0);
        mjrt_key(BSP_BTN_OK);                           /* 退出设置 */
        assert(s_state == PG_HOME);
        assert(!mjwc_started && !s_webconf_active);
        assert(s_active && mjrt_wifi_live);             /* 传输层已恢复 */
        assert(mjwc_stop_order != 0 &&
               mjwc_stop_order < mjwc_wifi_init_order); /* 顺序契约 */

        /* 失败重试:webconf_start 失败 → 错误页(默认焦点=重试)→ 重试成功。
         * 同一次启动续做:先按宿主协议停传输层,聚焦 start 失败分支。 */
        assert(mj_transfer_stop() == ESP_ERR_TIMEOUT);
        test_run_worker(s_worker);
        assert(mj_transfer_stop() == ESP_OK);
        s_transfer_started = false;

        mjwc_start_result = ESP_FAIL;
        mjrt_key(BSP_BTN_DOWN); mjrt_key(BSP_BTN_DOWN);
        assert(s_focus_idx == 2);
        mjrt_key(BSP_BTN_OK);                           /* → SETTINGS(start 失败) */
        assert(s_state == PG_SETTINGS && s_set_phase == SET_ERROR);
        assert(!s_active);
        assert(s_focus_idx == 1);                       /* 默认焦点=重试 */
        mjwc_start_result = ESP_OK;
        mjrt_key(BSP_BTN_OK);                           /* 重试 */
        assert(s_set_phase == SET_READY && s_focus_idx == 0);
        mjrt_key(BSP_BTN_OK);                           /* 返回 → HOME */
        assert(s_state == PG_HOME && s_active && mjrt_wifi_live);
    }
    mjrt_shutdown();

    puts("mahjong page runtime tests: PASS");
    return 0;
}
