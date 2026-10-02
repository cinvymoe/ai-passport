// main/demo_mahjong.c —— 日本麻将记分与近距划转页面(任务 T6;T2 实测打磨:
// 给分页文本完整性与左上返回、发送中任意键取消、子页统一返回 chip、重置文案适配)。
//
// 深色牌桌风独立 UI(240×320),不复用 demo 测试菜单的视觉壳。
// 状态机:HOME / COMPUTE / SENDING(等待·取消·成功·超时)/ 接收弹窗 / ADJUST / SETTINGS。
// 子页页头统一(R8):左上 返回 chip 64×28(焦点首位)+ 页标题右对齐;
// 给分页为一张台账卡(视觉稿 2026-10:行高 40、合计 44、值右缘钉 x=200,
// 焦点行三层叠加,宿主断言守护像素上界)。
//
// 线程模型(契约):
//   - 按键回调(demo_mahjong_key,main 输入任务上下文)仅入队;
//   - mj_transfer 回调(T4 worker 任务上下文)仅把帧+rssi 入队,严禁碰 LVGL/阻塞;
//   - 本页面专属任务 mj_page_task 消费事件队列,串行驱动状态机;
//   - SETTINGS 配网序列(传输停止/配网启停,阻塞级)整段在页面任务执行,
//     按键/LVGL 任务不受阻塞;网页保存回调(httpd 任务)只写信箱+投递事件;
//   - UI 更新一律持 bsp_lvgl_lock 短临界区;NVS 保存等慢操作在锁外完成;
//   - lv_timer 只做两件事:非阻塞广播(mj_transfer_send)与投递超时/返回事件;
//     纯视觉刷新(呼吸条/闪烁)直接在 LVGL 上下文完成,不触碰页面状态;
//   - stop 先让页面任务应答退出,再持锁停尽全部 lv_timer/关弹窗,
//     最后拆配网(如残留)与 mj_transfer_stop;删屏前保证无任何定时器/任务可达 UI。
//
// 字体契约:全部文案用 app_font_20;大数字/负号/亲/子/分 用 app_font_40。
// app_font_40 不含 '+'(0x2B 不在其码点清单),弹窗金额的 '+' 由 20 号字标签承担。
#include "demo.h"
#include "demo_radio.h"
#include "bsp_display.h"
#include "bsp_battery.h"
#include "mahjong_score.h"
#include "mahjong_proto.h"
#include "mahjong_store.h"
#include "mahjong_transfer.h"
#include "mahjong_webconf.h"
#include "mahjong_text.h"

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lvgl.h"
#include <stdio.h>
#include <string.h>

// esp_random.h 为 ESP-IDF 5.x 头;宿主测试(-Itests/demo_stubs)没有该头,
// 此时自行声明(与 mahjong_store.c 对 esp_mac.h 的处理一致)。
#if defined(__has_include)
#if __has_include("esp_random.h")
#include "esp_random.h"
#define MJ_HAS_ESP_RANDOM_H 1
#endif
#endif
#if !defined(MJ_HAS_ESP_RANDOM_H)
uint32_t esp_random(void);
#endif

// 宿主桩(lv_font_t 为不透明结构)没有 LV_FONT_DECLARE;设备侧 lvgl.h 已定义。
#ifndef LV_FONT_DECLARE
#define LV_FONT_DECLARE(font_name) extern const lv_font_t font_name
#endif
LV_FONT_DECLARE(app_font_20);
LV_FONT_DECLARE(app_font_40);
/* T4/D6:全量 GB2312 昵称字体(HOME/SETTINGS/弹窗昵称行 + 保存谓词字形判据) */
LV_FONT_DECLARE(app_font_cjk_20);

// 宿主桩 lvgl.h 没有 lv_qrcode(设备侧 CONFIG_LV_USE_QRCODE=y 时 lvgl.h 已有
// 同型声明;此处仅为宿主编译补原型,配色按桩惯例用 uint32_t 承载)。
#ifndef LV_USE_QRCODE
lv_obj_t *lv_qrcode_create(lv_obj_t *parent);
void lv_qrcode_set_size(lv_obj_t *obj, int32_t size);
void lv_qrcode_set_dark_color(lv_obj_t *obj, uint32_t color);
void lv_qrcode_set_light_color(lv_obj_t *obj, uint32_t color);
void lv_qrcode_set_data(lv_obj_t *obj, const char *data);
void lv_qrcode_set_quiet_zone(lv_obj_t *obj, bool enable);
#endif

/* 独立于 mahjong_transfer.c 的 TAG:runtime 测试会把两个源并作一个 TU 编译 */
static const char *MJ_TAG = "demo_mahjong";

/* ───────────────────────── 调色与布局(设计冻结) ───────────────────────── */

#define MJ_COL_BG       0x1A1F2B
#define MJ_COL_CARD     0x232A3A
#define MJ_COL_CARD_HI  0x2B3448   /* 焦点:卡片亮一档 */
#define MJ_COL_BORDER   0x313B52
#define MJ_COL_GOLD     0xD9A441
#define MJ_COL_GREEN    0x4CAF7D
#define MJ_COL_RED      0xE06055
#define MJ_COL_TEXT     0xF2F4F8
#define MJ_COL_DIM      0x8A93A8
#define MJ_COL_ON_GOLD  0x1A1F2B   /* 金底按钮上的深色文字/焦点描边 */

#define MJ_SCREEN_W     240
#define MJ_SCREEN_H     320
#define MJ_MARGIN       12
#define MJ_GAP          8
#define MJ_RADIUS       8
#define MJ_BORDER_W     1
#define MJ_BTN_H        44
/* COMPUTE 台账卡(视觉稿 2026-10 给分流程):五张散卡+独立应付条收进一张
 * 216 宽整卡 (12,36);参数行高 40、合计行高 44,卡高 = 上下边框 2 + 可见行×40 + 44
 * (五行 246,番≥5 隐符行 206);发送钮 (12,286) 216×34 不变。 */
#define MJ_LEDGER_X     MJ_MARGIN
#define MJ_LEDGER_Y     36                    /* 台账卡顶(页头 4..32 之下) */
#define MJ_LEDGER_W     216
#define MJ_ROW_H        40                    /* 参数行高 */
#define MJ_SUM_H        44                    /* 合计行高 */
#define MJ_LEDGER_H(rows) (2 * MJ_BORDER_W + (rows) * MJ_ROW_H + MJ_SUM_H)
#define MJ_ROW_W        (MJ_LEDGER_W - 2 * MJ_BORDER_W)   /* 214 卡内容宽 */
#define MJ_SEND_BTN_Y   286                   /* COMPUTE 发送按钮 y(286+34=320 贴底) */
#define MJ_SEND_BTN_H   34
/* HOME 信息层级(spec R4):标题/电量行 → 昵称醒目位 → 分数主视觉 → 三菜单项 */
#define MJ_MENU_Y       182                   /* HOME 首个菜单 y(182/228/274,末项底 314) */
#define MJ_MENU_H       40
#define MJ_MENU_STEP    (MJ_MENU_H + 6)
#define MJ_BATTERY_MS   5000                  /* HOME 电量刷新周期(spec R2 ≤5s) */
#define MJ_FOCUS_MS     150                   /* 焦点样式过渡 */
#define MJ_UI_LOCK_MS   250
#define MJ_STOP_TIMEOUT_MS 2000
#define MJ_QUEUE_DEPTH  8
#define MJ_GATE_STREAK_N 5                    /* 连续达标帧数(5Hz≈1 秒贴住) */
#define MJ_PAGE_STACK   4096
#define MJ_PAGE_PRIO    5
#define MJ_OPA_COVER    255
#define MJ_OPA_MASK     179                   /* 弹窗遮罩黑 70% */
#define MJ_OPA_BREATHE  80                    /* 呼吸条低相位 */

/* SETTINGS 网页配网页(T6):QR 152×152 留白居中;240 宽 - 152 = 88 边距 */
#define MJ_QR_SIZE      152
#define MJ_QR_BUF       96                    /* WIFI:T:WPA;S:≤8;P:10;; 最坏 ~40 字符 */
#define MJ_SET_NAME_Y   36                    /* 昵称行 y(页头 4..32 之下,36..60) */
#define MJ_SET_QR_Y     64                    /* QR 顶(64..216) */
#define MJ_SET_URL_Y    220                   /* 192.168.4.1 兜底文本 y(220..244) */
#define MJ_SET_RESET_Y  252                   /* 重置行 y(252..292) */

/* 子页统一页头(R8 单一返回组件):左上 返回 chip(T4 卡片/焦点语言),
 * 页标题弱化色、右缘对齐页右边距;三个子页(给分/调整/设置)尺寸/位置/焦点行为一致。 */
#define MJ_BACK_BTN_W      64                 /* 返回 chip 宽("返回" 40px + 两侧留白) */
#define MJ_BACK_BTN_H      28
#define MJ_BACK_BTN_X      MJ_MARGIN
#define MJ_BACK_BTN_Y      4                  /* chip 4..32;页标题与之垂直居中对齐 */
#define MJ_HEADER_TITLE_Y  6

/* COMPUTE 行内布局(视觉稿 01/02):标题左 14;值 20px 右对齐、右缘钉在屏幕
 * x=200(浏览/聚焦/调值切换不跳动);值两侧 6×10 实心小三角距值 8,仅焦点行可见。
 * 行间分隔线 1px 左右内缩 14;合计行上方贯通线全宽。焦点行三层叠加:亮底 +
 * 上下 1px 金内边线 + 左竖条 4×24(行内 (3,8) 圆角 2)。
 * 最长标题点组(荣和·圆点·自摸)右端 x=110,值列最左 x=139,不冲突(宿主断言)。 */
#define MJ_SEP_N        (MJR_COUNT - 1)       /* 行间分隔线上限(五行 4 条) */
#define MJ_SEP_X        14
#define MJ_SEP_W        (MJ_ROW_W - 2 * MJ_SEP_X)              /* 186 */
#define MJ_TITLE_X      14
#define MJ_DOT_SIZE     4                     /* 和了行圆点(视觉稿 .dot) */
#define MJ_DOT_GAP      6
#define MJ_VALUE_EDGE   200                   /* 值文本右缘(屏幕 x) */
#define MJ_VALUE_R_OFF  (MJ_LEDGER_X + MJ_BORDER_W + MJ_ROW_W - MJ_VALUE_EDGE) /* 27 */
#define MJ_VALUE_W      48                    /* 值列固定宽(荣和 40 + 余量) */
#define MJ_VALUE_X      (MJ_ROW_W - MJ_VALUE_R_OFF - MJ_VALUE_W)               /* 139 */
#define MJ_CHEV_W       6                     /* 小三角 6×10(闭合折线 3 宽画实心) */
#define MJ_CHEV_H       10
#define MJ_CHEV_GAP     8                     /* 距值 8px */
#define MJ_CHEV_L_X     (MJ_ROW_W - MJ_VALUE_R_OFF - MJ_CHEV_GAP - MJ_CHEV_W)  /* 173 */
#define MJ_CHEV_R_X     (MJ_ROW_W - MJ_VALUE_R_OFF + MJ_CHEV_GAP)              /* 195 */
#define MJ_CHEV_Y       ((MJ_ROW_H - MJ_CHEV_H) / 2)                           /* 15 */
#define MJ_FBAR_X       3                     /* 焦点左竖条(行内坐标) */
#define MJ_FBAR_Y       8
#define MJ_FBAR_W       4
#define MJ_FBAR_H       24
#define MJ_SUM_AMT_W    176                   /* 合计金额列宽(40px 数字+分) */
/* SETTINGS 重置行沿用:值列右内边距与左内边距上界(宿主断言守护) */
#define MJ_COMP_VALUE_PAD_R 18
#define MJ_COMP_PAD_X       10

/* 文本像素宽上界(纯函数,宿主可测;app_font_20 实测标定):
 * CJK 全宽字形 advance 恒为 20px;ASCII 按字形分档取整上界
 * (空格 4.5→5,()/-. / ≤7.9→8,数字/<>/+ 11.2→12,其余 ≤18.9→19 覆盖 @%%)。
 * 纯 CJK 串上界=实测值;布局常量据此预留,设备实际渲染只会更窄。 */
static int mj_text_width_px(const char *s)
{
    int w = 0;
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        if ((*p & 0xC0) == 0x80) continue;                    /* UTF-8 续字节:整字只计一次 */
        if (*p >= 0x80)                    w += 20;           /* CJK 全宽 */
        else if (*p == ' ')                w += 5;
        else if (*p == '(' || *p == ')' || *p == '-' ||
                 *p == '.' || *p == '/')   w += 8;
        else if (*p >= '0' && *p <= '9')   w += 12;
        else if (*p == '<' || *p == '>' || *p == '+') w += 12;
        else                               w += 19;           /* 其余 ASCII 最宽上界 */
    }
    return w;
}

/* ───────────────────────── 页面事件桥 ───────────────────────── */

typedef enum {
    MJ_EV_KEY = 0,       /* 按键(仅 CLICK;长按由 main 统一拦截回菜单) */
    MJ_EV_FRAME,         /* mj_transfer 收帧(帧+rssi) */
    MJ_EV_QUIT,          /* stop 唤醒页面任务退出 */
    MJ_EV_REFRESH,       /* store_load 后刷新 HOME 分数/昵称 */
    MJ_EV_SEND_TIMEOUT,  /* SENDING 10s 超时(lv_timer 投递) */
    MJ_EV_SEND_DONE,     /* SENDING 成功 1.5s 自动回 HOME(lv_timer 投递) */
} mj_ev_type_t;

typedef struct {
    mj_ev_type_t type;
    bsp_btn_t btn;
    bsp_btn_ev_t bev;
    mj_transfer_event_t frame;
} mj_page_event_t;

/* ───────────────────────── 页面状态 ───────────────────────── */

typedef enum { PG_HOME = 0, PG_COMPUTE, PG_SENDING, PG_ADJUST, PG_SETTINGS } pg_state_t;
typedef enum { SEND_WAIT = 0, SEND_SUCCESS, SEND_TIMEOUT } send_phase_t;
/* SETTINGS 子相位(T6):正在开启 → 二维码页 / 失败重试页 */
typedef enum { SET_OPENING = 0, SET_READY, SET_ERROR } settings_phase_t;

/* COMPUTE 逻辑行 */
enum { MJR_HAN = 0, MJR_FU, MJR_WIN, MJR_OPP, MJR_ME, MJR_COUNT };

static const uint16_t MJ_FU_CHOICES[] = { 20, 25, 30, 40, 50, 60, 70, 80, 90, 100, 110 };
#define MJ_FU_CHOICE_N (sizeof(MJ_FU_CHOICES) / sizeof(MJ_FU_CHOICES[0]))

static QueueHandle_t s_queue;
static TaskHandle_t s_page_task;
static SemaphoreHandle_t s_page_stopped;
static volatile bool s_page_active;  /* 页面任务存活标志(命名避开 transfer 的 s_active,同一测试 TU 会合并)*/
static bool s_page_done;              /* 页面任务已应答退出 */
static bool s_transfer_started;       /* mj_transfer_start 成功守卫 */

static pg_state_t s_state;
static send_phase_t s_send_phase;

/* 分数与昵称(页面任务私有;UI 刷新持锁读取) */
static int32_t s_score;
static char s_name[MJ_NAME_MAX_BYTES + 1]; /* UTF-8 昵称(≤15 字节 + NUL) */

/* COMPUTE 模型(页面任务私有) */
static uint8_t s_han;
static uint16_t s_fu;
static mj_win_t s_win;
static bool s_opp_parent;
static bool s_me_parent;
static bool s_value_mode;             /* true=调值态,false=浏览态 */
static uint8_t s_comp_rows;           /* 可见行数(番≥5 时符行隐藏) */

/* SENDING */
static mj_frame_t s_offer_frame;      /* 200ms 周期广播的 OFFER */
static bool s_commit_seen;            /* 本 tid 首个 COMMITTED 已受理 */
static mj_frame_t s_commit_frame;     /* 弹窗确认后的 COMMITTED×3 */
static int s_commit_left;

/* SETTINGS(T6 网页配网;8 格昵称编辑器已移除,昵称只经网页修改) */
static settings_phase_t s_set_phase;
static bool s_webconf_active;         /* mj_webconf_start 成功守卫 */
static bool s_reset_confirm;
static bool s_blink_red;
static char s_name_incoming[MJ_NAME_MAX_BYTES + 1]; /* saved_cb→页面任务 昵称信箱 */

/* 焦点(LVGL 状态 + 过渡驱动;comp_refresh 每次重建) */
#define MJ_FOCUS_MAX 9
static lv_obj_t *s_focus_objs[MJ_FOCUS_MAX];
static int s_focus_cnt;
static int s_focus_idx;

/* ───────────────────────── UI 对象登记 ───────────────────────── */

static lv_obj_t *s_scr;               /* 当前屏根 */
static struct {
    /* HOME */
    lv_obj_t *home_score;
    lv_obj_t *home_name;
    lv_obj_t *home_batt;              /* 右上角电量百分比(R2) */
    /* COMPUTE */
    lv_obj_t *comp_ledger;            /* 台账卡(参数行+合计行的公共父对象) */
    lv_obj_t *comp_row[MJR_COUNT];    /* 参数行容器(台账卡子对象,符行隐藏用 flag) */
    lv_obj_t *comp_title[MJR_COUNT];  /* 行标题(和了行=「荣和」label) */
    lv_obj_t *comp_tsumo;             /* 和了行「自摸」label(与荣和以圆点相隔) */
    lv_obj_t *comp_dot;               /* 和了行 4px 圆点(焦点提亮) */
    lv_obj_t *comp_sep[MJR_COUNT - 1];/* 行间分隔线(左右内缩 14) */
    lv_obj_t *comp_sep_full;          /* 合计行上方贯通分隔线 */
    lv_obj_t *comp_fline_top;         /* 焦点行上金线(首行时压台账上边框避免双线) */
    lv_obj_t *comp_fline_bot;         /* 焦点行下金线 */
    lv_obj_t *comp_sum;               /* 合计行容器(应付标题+金额) */
    lv_obj_t *comp_bar[MJR_COUNT];    /* 焦点行左侧金竖条 4×24 */
    lv_obj_t *comp_value[MJR_COUNT];
    lv_obj_t *comp_chev_l[MJR_COUNT]; /* 值左小三角 ◀(仅焦点行可见) */
    lv_obj_t *comp_chev_r[MJR_COUNT]; /* 值右小三角 ▶ */
    lv_obj_t *comp_send;
    lv_obj_t *comp_pay;               /* 合计行金额(数字+分,40px) */
    lv_obj_t *comp_back;              /* 左上返回 chip(R8 统一组件) */
    /* SENDING */
    lv_obj_t *send_amount;
    lv_obj_t *send_bar[3];
    lv_obj_t *send_mark[2];           /* 结果图形:绿勾/红叉(两段圆角线段) */
    lv_obj_t *send_wait;
    lv_obj_t *send_closer;
    lv_obj_t *send_result;
    /* ADJUST */
    lv_obj_t *adj_score;
    /* SETTINGS */
    lv_obj_t *set_name;               /* 当前昵称(网页保存后即时刷新) */
    lv_obj_t *set_state;              /* 正在开启 / 开启失败 状态行 */
    lv_obj_t *set_qr;                 /* lv_qrcode(WIFI:T:WPA 载荷) */
    lv_obj_t *set_url;                /* 192.168.4.1 兜底 */
    lv_obj_t *set_reset_val;
    /* 接收弹窗遮罩根 */
    lv_obj_t *popup;
} s_ui;

/* 弹窗业务数据(页面任务私有) */
static uint32_t s_popup_tid;
static int32_t s_popup_amount;
static mj_adjust_t s_adj_popup;       /* ADJUST 提醒弹窗数据(T3;页面任务私有) */
/* 持续性门控:同一 tid 连续达标帧计数(用户标定:阈值-15 + 连续 5 帧 ≈ 贴住 1 秒) */
static uint32_t s_gate_streak_tid;
static uint8_t s_gate_streak;

/* ───────────────────────── lv_timer 登记簿 ───────────────────────── */

static lv_timer_t *s_t_offer;    /* 200ms OFFER 广播 */
static lv_timer_t *s_t_timeout;  /* 10s 未确认 */
static lv_timer_t *s_t_return;   /* 成功 1.5s 回 HOME */
static lv_timer_t *s_t_commit;   /* COMMITTED×3 @100ms */
static lv_timer_t *s_t_flash;    /* ADJUST 分数闪 400ms */
static lv_timer_t *s_t_blink;    /* 重置二次确认红闪 300ms */
static lv_timer_t *s_t_breathe;  /* 呼吸条 300ms */
static lv_timer_t *s_t_battery;  /* HOME 电量刷新 5s(R2) */
static uint8_t s_breathe_phase;

/* 全部 lv_timer 的删除必须在持锁区完成(删屏前停尽,见 stop/exit/切屏) */
static void timer_kill(lv_timer_t **t)
{
    if (*t) {
        lv_timer_delete(*t);
        *t = NULL;
    }
}

static void timers_delete_all(void)
{
    timer_kill(&s_t_offer);
    timer_kill(&s_t_timeout);
    timer_kill(&s_t_return);
    timer_kill(&s_t_commit);
    timer_kill(&s_t_flash);
    timer_kill(&s_t_blink);
    timer_kill(&s_t_breathe);
    timer_kill(&s_t_battery);
}

/* 前置声明(定义在后、先被引用的静态函数) */
static void build_sending(void);
static void go_home(void);
static void mj_transfer_cb(const mj_transfer_event_t *ev, void *user);
static void cb_offer_tick(lv_timer_t *timer);
static void cb_send_timeout_tick(lv_timer_t *timer);
static void cb_return_tick(lv_timer_t *timer);
static void cb_commit_tick(lv_timer_t *timer);
static void cb_flash_tick(lv_timer_t *timer);
static void cb_blink_tick(lv_timer_t *timer);
static void cb_breathe_tick(lv_timer_t *timer);
static void cb_battery_tick(lv_timer_t *timer);

/* ───────────────────────── 样式表(静态,enter 时初始化一次) ───────────────────────── */

static lv_style_transition_dsc_t st_trans;
static lv_style_t st_card;        /* 普通卡:深底+1px 边框,文字 TEXT/20 号 */
static lv_style_t st_card_focus;  /* 焦点:金边框+亮一档 */
static lv_style_t st_gold;        /* 金底主按钮:深色文字 */
static lv_style_t st_gold_focus;  /* 金底按钮焦点:深色描边(金底上金边不可见) */
static bool s_styles_ready;

static const lv_style_prop_t k_focus_props[] = {
    LV_STYLE_BG_COLOR, LV_STYLE_BORDER_COLOR, (lv_style_prop_t)0,
};

static void styles_init(void)
{
    if (s_styles_ready) return;
    lv_style_transition_dsc_init(&st_trans, k_focus_props, lv_anim_path_linear,
                                 MJ_FOCUS_MS, 0, 0);

    lv_style_init(&st_card);
    lv_style_set_bg_color(&st_card, lv_color_hex(MJ_COL_CARD));
    lv_style_set_bg_opa(&st_card, MJ_OPA_COVER);
    lv_style_set_border_color(&st_card, lv_color_hex(MJ_COL_BORDER));
    lv_style_set_border_width(&st_card, MJ_BORDER_W);
    lv_style_set_radius(&st_card, MJ_RADIUS);
    lv_style_set_text_color(&st_card, lv_color_hex(MJ_COL_TEXT));
    lv_style_set_text_font(&st_card, &app_font_20);
    lv_style_set_transition(&st_card, &st_trans);

    lv_style_init(&st_card_focus);
    lv_style_set_bg_color(&st_card_focus, lv_color_hex(MJ_COL_CARD_HI));
    lv_style_set_border_color(&st_card_focus, lv_color_hex(MJ_COL_GOLD));
    lv_style_set_transition(&st_card_focus, &st_trans);

    lv_style_init(&st_gold);
    lv_style_set_bg_color(&st_gold, lv_color_hex(MJ_COL_GOLD));
    lv_style_set_bg_opa(&st_gold, MJ_OPA_COVER);
    lv_style_set_border_color(&st_gold, lv_color_hex(MJ_COL_GOLD));
    lv_style_set_border_width(&st_gold, MJ_BORDER_W);
    lv_style_set_radius(&st_gold, MJ_RADIUS);
    lv_style_set_text_color(&st_gold, lv_color_hex(MJ_COL_ON_GOLD));
    lv_style_set_text_font(&st_gold, &app_font_20);
    lv_style_set_transition(&st_gold, &st_trans);

    lv_style_init(&st_gold_focus);
    lv_style_set_border_color(&st_gold_focus, lv_color_hex(MJ_COL_ON_GOLD));
    lv_style_set_transition(&st_gold_focus, &st_trans);

    s_styles_ready = true;
}

/* ───────────────────────── 构建小工具(全部持锁调用) ───────────────────────── */

static lv_obj_t *screen_new(void)
{
    lv_obj_t *scr = lv_obj_create(NULL);
    lv_obj_set_size(scr, MJ_SCREEN_W, MJ_SCREEN_H);
    lv_obj_set_style_bg_color(scr, lv_color_hex(MJ_COL_BG), 0);
    lv_obj_set_style_bg_opa(scr, MJ_OPA_COVER, 0);
    lv_obj_set_style_border_width(scr, 0, 0);
    lv_obj_set_style_radius(scr, 0, 0);
    return scr;
}

static lv_obj_t *card_new(lv_obj_t *parent, int x, int y, int w, int h,
                          bool gold, bool focusable)
{
    lv_obj_t *c = lv_obj_create(parent);
    lv_obj_align(c, LV_ALIGN_TOP_LEFT, x, y);
    lv_obj_set_size(c, w, h);
    lv_obj_clear_flag(c, LV_OBJ_FLAG_SCROLLABLE); /* 内容按设计恰合尺寸,禁滚动防滚动条/自滚偏移 */
    lv_obj_add_style(c, gold ? &st_gold : &st_card, 0);
    if (focusable) {
        lv_obj_add_style(c, gold ? &st_gold_focus : &st_card_focus, LV_STATE_FOCUSED);
    }
    return c;
}

static lv_obj_t *label_new(lv_obj_t *parent, const char *txt, uint32_t color,
                           int align, int x, int y, bool big)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_obj_set_style_text_font(l, big ? &app_font_40 : &app_font_20, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(color), 0);
    if (align >= 0) lv_obj_align(l, align, x, y);
    if (txt) lv_label_set_text(l, txt);
    return l;
}

/* 图元点集(lv_line 闭合折线/双线段;点相对对象原点):
 * 小三角 6×10,3 宽圆头闭合折线画出实心观感(视觉稿 .chev);
 * 绿勾/红叉两段 4 宽圆头线段,建在屏根 (0,0),点即屏幕坐标(视觉稿 05/06)。 */
static const lv_point_precise_t MJ_PTS_CHEV_L[] = {
    { MJ_CHEV_W, 0 }, { MJ_CHEV_W, MJ_CHEV_H }, { 0, MJ_CHEV_H / 2 }, { MJ_CHEV_W, 0 },
};
static const lv_point_precise_t MJ_PTS_CHEV_R[] = {
    { 0, 0 }, { 0, MJ_CHEV_H }, { MJ_CHEV_W, MJ_CHEV_H / 2 }, { 0, 0 },
};
static const lv_point_precise_t MJ_PTS_CHECK_A[] = { { 108, 132 }, { 115, 139 } };
static const lv_point_precise_t MJ_PTS_CHECK_B[] = { { 115, 139 }, { 132, 125 } };
static const lv_point_precise_t MJ_PTS_CROSS_A[] = { { 107, 127 }, { 133, 153 } };
static const lv_point_precise_t MJ_PTS_CROSS_B[] = { { 133, 127 }, { 107, 153 } };
#define MJ_PTS_CHEV_N   4                     /* 小三角闭合折线点数 */
#define MJ_PTS_STROKE_N 2                     /* 勾/叉单笔线段点数 */

/* 线段图元(小三角/勾/叉):点集外置( LVGL 不拷贝),锚点=点集 bbox 左上角 */
static lv_obj_t *line_new(lv_obj_t *parent, const lv_point_precise_t *pts, uint32_t n,
                          int x, int y, uint32_t color, int width)
{
    lv_obj_t *l = lv_line_create(parent);
    lv_line_set_points(l, pts, n);
    lv_obj_set_style_line_color(l, lv_color_hex(color), 0);
    lv_obj_set_style_line_width(l, width, 0);
    lv_obj_set_style_line_rounded(l, 1, 0);
    lv_obj_align(l, LV_ALIGN_TOP_LEFT, x, y);
    return l;
}

/* 裸容器(主题默认样式免疫):视觉稿绝对坐标布局的前提是脱离默认主题的
 * pad/边框/底色——统一在此清零;选中高亮等由调用方/comp_refresh 再覆盖。 */
static lv_obj_t *box_new(lv_obj_t *parent, int x, int y, int w, int h,
                         uint32_t bg, uint8_t opa)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_align(o, LV_ALIGN_TOP_LEFT, x, y);
    lv_obj_set_size(o, w, h);
    lv_obj_clear_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_pad_all(o, 0, 0);
    lv_obj_set_style_border_width(o, 0, 0);
    lv_obj_set_style_radius(o, 0, 0);
    lv_obj_set_style_bg_color(o, lv_color_hex(bg), 0);
    lv_obj_set_style_bg_opa(o, opa, 0);
    return o;
}

/* 统一子页页头(R8/D2 单一返回组件):左上 返回 chip(64×28,T4 卡片/焦点语言,
 * 给分/调整/设置三页尺寸/位置/焦点行为一致);页标题弱化色、右缘对齐页右边距
 * (纯 CJK 标题像素上界=实测宽,右对齐精确)。返回 chip 对象,调用方编入焦点表首位。 */
static lv_obj_t *mj_header_new(lv_obj_t *parent, const char *title)
{
    lv_obj_t *back = card_new(parent, MJ_BACK_BTN_X, MJ_BACK_BTN_Y,
                              MJ_BACK_BTN_W, MJ_BACK_BTN_H, false, true);
    lv_obj_t *lbl = label_new(back, MJT_BACK, MJ_COL_TEXT, -1, 0, 0, false);
    lv_obj_center(lbl);

    int tw = mj_text_width_px(title);
    lv_obj_t *t = label_new(parent, title, MJ_COL_DIM, LV_ALIGN_TOP_LEFT,
                            MJ_SCREEN_W - MJ_MARGIN - tw, MJ_HEADER_TITLE_Y, false);
    lv_obj_set_width(t, tw);
    return back;
}

static void focus_apply(void)
{
    for (int i = 0; i < s_focus_cnt; i++) {
        if (i == s_focus_idx) lv_obj_add_state(s_focus_objs[i], LV_STATE_FOCUSED);
        else lv_obj_remove_state(s_focus_objs[i], LV_STATE_FOCUSED);
    }
}

/* 焦点迁移(spec R3):旧焦点去 FOCUSED、新焦点加 FOCUSED,两者同帧 invalidate。
 * 样式系统本可自愈重绘,显式 inval 是契约行为(宿主测试可断言)。 */
static void focus_switch(int old_idx, int new_idx)
{
    if (old_idx != new_idx && old_idx >= 0 && old_idx < s_focus_cnt) {
        lv_obj_remove_state(s_focus_objs[old_idx], LV_STATE_FOCUSED);
        lv_obj_invalidate(s_focus_objs[old_idx]);
    }
    if (new_idx >= 0 && new_idx < s_focus_cnt) {
        lv_obj_add_state(s_focus_objs[new_idx], LV_STATE_FOCUSED);
        lv_obj_invalidate(s_focus_objs[new_idx]);
    }
}

static void focus_setup(lv_obj_t *const *objs, int cnt, int idx)
{
    s_focus_cnt = cnt > MJ_FOCUS_MAX ? MJ_FOCUS_MAX : cnt;
    for (int i = 0; i < s_focus_cnt; i++) s_focus_objs[i] = objs[i];
    s_focus_idx = idx;
    focus_apply();
}

static void focus_move_wrap(int dir, int cycle_end)
{
    /* cycle_end:参与循环的条目数(发送按钮等尾部条目只在指定路径进入) */
    if (cycle_end <= 0) return;
    int old_idx = s_focus_idx;
    if (s_focus_idx >= cycle_end) s_focus_idx = 0;
    s_focus_idx = (s_focus_idx + dir + cycle_end) % cycle_end;
    focus_switch(old_idx, s_focus_idx);
}

/* 焦点移动是纯 UI 操作:持短锁封装,供页面任务直接调用 */
static void ui_focus_move(int dir, int cycle_end)
{
    if (!bsp_lvgl_lock(MJ_UI_LOCK_MS)) return;
    focus_move_wrap(dir, cycle_end);
    bsp_lvgl_unlock();
}

/* 切屏:删旧屏并清空全部旧屏对象登记(持锁调用) */
static void show_screen(lv_obj_t *scr)
{
    if (s_scr) lv_obj_delete(s_scr);
    memset(&s_ui, 0, sizeof(s_ui));
    s_scr = scr;
    lv_screen_load(scr);
}

/* ───────────────────────── 业务小工具 ───────────────────────── */

/* D4 层②字形谓词(httpd 任务经 webconf 校验调用):ASCII 由结构层白名单
 * 保证,这里直放;CJK 码点以 app_font_cjk_20 的 cmap 为准——字体无字形的
 * 码点(GBK 扩展、生僻区)按非法输入拒绝,不会上屏缺字。LVGL 非线程安全:
 * cmap 查询持 bsp_lvgl_lock 短临界区(与页面任务互斥);拿锁失败按拒绝
 * 处理(降级安全)。 */
static bool demo_name_glyph_ok(uint32_t cp)
{
    if (cp < 0x80u) return true;
    lv_font_glyph_dsc_t dsc;
    if (!bsp_lvgl_lock(MJ_UI_LOCK_MS)) return false;
    bool ok = lv_font_get_glyph_dsc(&app_font_cjk_20, &dsc, cp, 0);
    bsp_lvgl_unlock();
    return ok;
}

/* 记分/昵称落盘(D4 接缝):昵称合法性已由保存路径保证(store 结构校验 +
 * webconf 字形谓词;'-' 与字体内 CJK 均合法),直接落盘;失败仅记错误日志,
 * 不改动屏上昵称(T2 的 '-'→'0' 重试兜底随 D4 修订移除)。 */
static void save_or_log(void)
{
    esp_err_t err = mj_store_save(s_score, s_name);
    if (err != ESP_OK) {
        ESP_LOGE(MJ_TAG, "分数保存失败: %s", esp_err_to_name(err));
    }
}

/* 载入后规整昵称(D4 层③,UTF-8 感知遍历):合法 ASCII 原样保留,其余
 * ASCII 字节 → '0';有字形的 CJK 整码点保留原文,无字形/非良构码点 → '0';
 * 总长截断到 ≤MJ_NAME_MAX_BYTES(码点边界,不给协议 name 段留截断风险)。
 * 只管显示路径;保存合法性由 store 结构校验 + webconf 谓词保证。
 * 调用点:demo_mahjong_start(store 载入后,不持 LVGL 锁);谓词内部自取短锁。 */
static void sanitize_name(void)
{
    const size_t len = strlen(s_name);
    size_t out = 0;
    size_t i = 0;
    while (i < len) {
        uint32_t cp;
        size_t adv;
        if (!mj_utf8_decode(s_name + i, len - i, &cp, &adv)) {
            s_name[out++] = '0'; /* 非良构字节:替换单个 '0',字节推进 */
            i += 1;
            continue;
        }
        bool keep = mj_name_codepoint_ok(cp) &&
                    (cp < 0x80u || demo_name_glyph_ok(cp));
        if (keep && out + adv <= MJ_NAME_MAX_BYTES) {
            if (out != i) memmove(s_name + out, s_name + i, adv);
            out += adv;
        } else if (!keep) {
            s_name[out++] = '0'; /* 非法/无字形:整码点替换为一个 '0' */
        }
        /* keep 但放不下:码点边界截断(丢弃) */
        i += adv;
    }
    s_name[out] = '\0';
}

static void post_event(const mj_page_event_t *e)
{
    if (s_queue) (void)xQueueSend(s_queue, e, 0);
}

/* 当前各屏分数标签统一刷新(持锁调用;允许部分为 NULL) */
static void ui_refresh_score(void)
{
    char buf[24];
    snprintf(buf, sizeof(buf), "%ld%s", (long)s_score, MJT_SCORE_UNIT);
    if (s_ui.home_score) lv_label_set_text(s_ui.home_score, buf);
    if (s_ui.adj_score) lv_label_set_text(s_ui.adj_score, buf);
    if (s_ui.send_result) lv_label_set_text(s_ui.send_result, buf);
}

/* HOME 右上角电量(LVGL 上下文;spec R2:读失败 "--",<20% 红) */
static void ui_refresh_battery(void)
{
    if (!s_ui.home_batt) return;
    int soc = bsp_battery_soc();
    if (soc < 0) {
        lv_label_set_text(s_ui.home_batt, "--");
    } else {
        char buf[16]; /* %d%% 最坏 12 字符,留足避免 format-truncation */
        snprintf(buf, sizeof(buf), "%d%%", soc);
        lv_label_set_text(s_ui.home_batt, buf);
    }
    lv_obj_set_style_text_color(s_ui.home_batt,
                                lv_color_hex((soc >= 0 && soc < 20) ? MJ_COL_RED
                                                                    : MJ_COL_TEXT), 0);
}

/* ───────────────────────── HOME ───────────────────────── */

static void build_home(void)
{
    timers_delete_all();
    show_screen(screen_new());

    /* 顶行:标题(左,弱化)+ 电量百分比(右,R2;右对齐固定宽,右缘对齐页边距) */
    label_new(s_scr, MJT_APP_TITLE, MJ_COL_DIM, LV_ALIGN_TOP_LEFT, MJ_MARGIN, 10, false);
    s_ui.home_batt = label_new(s_scr, "--", MJ_COL_TEXT, LV_ALIGN_TOP_LEFT, 168, 10, false);
    lv_obj_set_width(s_ui.home_batt, 60);
    lv_obj_set_style_text_align(s_ui.home_batt, LV_TEXT_ALIGN_RIGHT, 0);

    /* 昵称醒目位(R4):分数卡上方居中,亮色;T4/D6 换 CJK 字体(中文名原样上屏) */
    s_ui.home_name = label_new(s_scr, s_name, MJ_COL_TEXT, LV_ALIGN_TOP_MID, 0, 38, false);
    lv_obj_set_style_text_font(s_ui.home_name, &app_font_cjk_20, 0);

    /* 分数主视觉:216×104 大卡,app_font_40 金色居中 */
    lv_obj_t *card = card_new(s_scr, MJ_MARGIN, 70, 216, 104, false, false);
    char buf[24];
    snprintf(buf, sizeof(buf), "%ld%s", (long)s_score, MJT_SCORE_UNIT);
    s_ui.home_score = label_new(card, buf, MJ_COL_GOLD, LV_ALIGN_CENTER, 0, 0, true);

    /* 三菜单项(D6/R3):统一深卡 + 金框焦点;焦点指示全靠 LV_STATE_FOCUSED,
     * 不再给"给分"静态金底(静态金底正是"焦点不移动"观感的根源)。 */
    static const char *const entries[3] = { MJT_GIVE, MJT_ADJUST, MJT_SETTINGS };
    lv_obj_t *focus[MJ_FOCUS_MAX];
    for (int i = 0; i < 3; i++) {
        int y = MJ_MENU_Y + i * MJ_MENU_STEP;
        lv_obj_t *btn = card_new(s_scr, MJ_MARGIN, y, 216, MJ_MENU_H, false, true);
        lv_obj_t *lbl = label_new(btn, entries[i], MJ_COL_TEXT, -1, 0, 0, false);
        lv_obj_center(lbl);
        focus[i] = btn;
    }
    focus_setup(focus, 3, 0);

    /* 电量(R2):建页即刷一次,此后 5s 周期刷;定时器由 timers_delete_all 统一回收 */
    ui_refresh_battery();
    s_t_battery = lv_timer_create(cb_battery_tick, MJ_BATTERY_MS, NULL);
    s_state = PG_HOME;
}

/* ───────────────────────── COMPUTE ───────────────────────── */

static uint8_t comp_slot_of(uint8_t logical)
{
    /* 番≥5:符(MJR_FU)整行隐藏,其余顺序前移 */
    if (s_han >= 5) {
        switch (logical) {
        case MJR_HAN: return 0;
        case MJR_WIN: return 1;
        case MJR_OPP: return 2;
        case MJR_ME:  return 3;
        default:      return 0xFF; /* 隐藏 */
        }
    }
    return logical;
}

static const char *comp_row_title(uint8_t logical)
{
    /* 行标签只用冻结常量;和了行不走本表(标题由「荣和+圆点+自摸」拼成,
     * 视觉稿:单一字重下斜杠显脏,改 4px 圆点分隔) */
    switch (logical) {
    case MJR_HAN: return MJT_HAN;
    case MJR_FU:  return MJT_FU;
    case MJR_OPP: return MJT_OPP_PARENT;
    case MJR_ME:  return MJT_ME_PARENT;
    default:      return MJT_RON;
    }
}

static void comp_value_text(uint8_t logical, char *buf, size_t cap)
{
    /* 视觉稿:可编辑值去尖括号,只留纯值;两侧改 6×10 小三角(仅焦点行) */
    switch (logical) {
    case MJR_HAN: snprintf(buf, cap, "%u", (unsigned)s_han); break;
    case MJR_FU:  snprintf(buf, cap, "%u", (unsigned)s_fu); break;
    case MJR_WIN: snprintf(buf, cap, "%s", s_win == MJ_WIN_RON ? MJT_RON : MJT_TSUMO); break;
    case MJR_OPP: snprintf(buf, cap, "%s", s_opp_parent ? MJT_PARENT : MJT_CHILD); break;
    default:      snprintf(buf, cap, "%s", s_me_parent ? MJT_PARENT : MJT_CHILD); break;
    }
}

/* 焦点槽位 → 逻辑行(comp_key 与呼吸回调共用);无行返回 MJR_COUNT */
static uint8_t comp_logical_of_focus(void)
{
    uint8_t logical = MJR_COUNT;
    if (s_focus_idx >= 1 && s_focus_idx <= (int)s_comp_rows) {
        for (uint8_t l = 0; l < MJR_COUNT; l++) {
            if (comp_slot_of(l) == (uint8_t)(s_focus_idx - 1)) logical = l;
        }
    }
    return logical;
}

/* 行序重建 + 焦点表 + 焦点三层视觉/值/应付刷新(持锁调用)
 * 焦点序列(R6/R8):0=返回 chip,1..s_comp_rows=可见行,末位=发送按钮。
 * 行不再是独立 focusable 卡:选中观感(亮底/上下金线/左竖条/标题提亮/小三角)
 * 全部由本函数手工绘制,LV_STATE_FOCUSED 样式只落在返回 chip 与发送钮上。 */
static void comp_refresh(void)
{
    bool on_send = (s_focus_idx == (int)s_comp_rows + 1);

    /* 台账几何随可见行数收缩;分隔线/合计行随之上移,发送钮位置不动 */
    lv_obj_set_size(s_ui.comp_ledger, MJ_LEDGER_W, MJ_LEDGER_H(s_comp_rows));
    for (int i = 0; i < MJ_SEP_N; i++) {
        if (i < (int)s_comp_rows - 1) {
            lv_obj_clear_flag(s_ui.comp_sep[i], LV_OBJ_FLAG_HIDDEN);
            lv_obj_align(s_ui.comp_sep[i], LV_ALIGN_TOP_LEFT,
                         MJ_SEP_X, (i + 1) * MJ_ROW_H);
        } else {
            lv_obj_add_flag(s_ui.comp_sep[i], LV_OBJ_FLAG_HIDDEN);
        }
    }
    lv_obj_align(s_ui.comp_sep_full, LV_ALIGN_TOP_LEFT, 0, s_comp_rows * MJ_ROW_H);
    lv_obj_align(s_ui.comp_sum, LV_ALIGN_TOP_LEFT, 0, s_comp_rows * MJ_ROW_H);

    /* 重建焦点表:返回 chip 首位,可见行按槽位序,发送按钮末位(符行随番显隐) */
    lv_obj_t *focus[MJ_FOCUS_MAX];
    focus[0] = s_ui.comp_back;
    for (uint8_t logical = 0; logical < MJR_COUNT; logical++) {
        uint8_t slot = comp_slot_of(logical);
        if (slot >= s_comp_rows) {
            lv_obj_add_flag(s_ui.comp_row[logical], LV_OBJ_FLAG_HIDDEN);
            continue;
        }
        lv_obj_clear_flag(s_ui.comp_row[logical], LV_OBJ_FLAG_HIDDEN);
        lv_obj_align(s_ui.comp_row[logical], LV_ALIGN_TOP_LEFT, 0, slot * MJ_ROW_H);
        focus[slot + 1] = s_ui.comp_row[logical];
    }
    focus[s_comp_rows + 1] = s_ui.comp_send;
    s_focus_cnt = (int)s_comp_rows + 2;
    for (int i = 0; i < s_focus_cnt; i++) s_focus_objs[i] = focus[i];

    for (uint8_t logical = 0; logical < MJR_COUNT; logical++) {
        uint8_t slot = comp_slot_of(logical);
        if (slot >= s_comp_rows) continue;
        bool selected = ((int)slot + 1 == s_focus_idx) && !on_send;
        bool gold = selected && s_value_mode;

        /* 焦点层一/三:亮底 + 左竖条;上下金线在行外统一绘制(见下) */
        lv_obj_set_style_bg_color(s_ui.comp_row[logical], lv_color_hex(
                                      selected ? MJ_COL_CARD_HI : MJ_COL_CARD), 0);
        lv_obj_set_style_bg_opa(s_ui.comp_row[logical],
                                selected ? MJ_OPA_COVER : LV_OPA_TRANSP, 0);
        lv_obj_set_style_bg_color(s_ui.comp_bar[logical], lv_color_hex(
                                      selected ? MJ_COL_GOLD : MJ_COL_CARD), 0);

        /* 焦点层四:标题提亮(和了行圆点同步) */
        uint32_t title_col = selected ? MJ_COL_TEXT : MJ_COL_DIM;
        lv_obj_set_style_text_color(s_ui.comp_title[logical],
                                    lv_color_hex(title_col), 0);
        if (logical == MJR_WIN) {
            lv_obj_set_style_text_color(s_ui.comp_tsumo, lv_color_hex(title_col), 0);
            lv_obj_set_style_bg_color(s_ui.comp_dot, lv_color_hex(title_col), 0);
        }

        /* 值与小三角:调值态同变金并呼吸;三角仅焦点行可见(隐藏亦占位:
         * 值右缘钉死 x=200,切换不跳动) */
        char buf[24];
        comp_value_text(logical, buf, sizeof(buf));
        lv_label_set_text(s_ui.comp_value[logical], buf);
        lv_obj_set_style_text_color(s_ui.comp_value[logical],
                                    lv_color_hex(gold ? MJ_COL_GOLD : MJ_COL_TEXT), 0);
        /* 左三角贴文本左缘:文本右对齐、右缘钉死 x=200,左缘随字宽浮动;
         * 三角距文本左缘 8px(视觉稿 flex 贴排,非固定槽位——目检:固定
         * 槽位会在宽文本(荣和/自摸)时压字) */
        lv_obj_align(s_ui.comp_chev_l[logical], LV_ALIGN_TOP_LEFT,
                     MJ_VALUE_X + MJ_VALUE_W - mj_text_width_px(buf)
                         - MJ_CHEV_GAP - MJ_CHEV_W,
                     MJ_CHEV_Y);
        if (selected) {
            uint32_t chev_col = gold ? MJ_COL_GOLD : MJ_COL_DIM;
            lv_obj_set_style_line_color(s_ui.comp_chev_l[logical],
                                        lv_color_hex(chev_col), 0);
            lv_obj_set_style_line_color(s_ui.comp_chev_r[logical],
                                        lv_color_hex(chev_col), 0);
            if (!gold) { /* 退回浏览态:终止呼吸相位,恢复不透明 */
                lv_obj_set_style_opa(s_ui.comp_chev_l[logical], MJ_OPA_COVER, 0);
                lv_obj_set_style_opa(s_ui.comp_chev_r[logical], MJ_OPA_COVER, 0);
            }
            lv_obj_clear_flag(s_ui.comp_chev_l[logical], LV_OBJ_FLAG_HIDDEN);
            lv_obj_clear_flag(s_ui.comp_chev_r[logical], LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(s_ui.comp_chev_l[logical], LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(s_ui.comp_chev_r[logical], LV_OBJ_FLAG_HIDDEN);
        }
    }
    focus_apply();

    /* 焦点层二:上下 1px 金内边线。焦点在首行时上金线并入台账上边框
     * (压在边框上绘制,.ledger.f1 规则,避免双线);焦点离开即隐藏复原。 */
    uint8_t fslot = 0xFF;
    if (!on_send && s_focus_idx >= 1 && s_focus_idx <= (int)s_comp_rows) {
        fslot = (uint8_t)(s_focus_idx - 1);
    }
    if (fslot != 0xFF) {
        if (fslot == 0) {
            lv_obj_set_size(s_ui.comp_fline_top, MJ_LEDGER_W - 12, 1);
            lv_obj_align(s_ui.comp_fline_top, LV_ALIGN_TOP_LEFT, 6, -1);
        } else {
            lv_obj_set_size(s_ui.comp_fline_top, MJ_ROW_W, 1);
            lv_obj_align(s_ui.comp_fline_top, LV_ALIGN_TOP_LEFT, 0, fslot * MJ_ROW_H);
        }
        lv_obj_clear_flag(s_ui.comp_fline_top, LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_size(s_ui.comp_fline_bot, MJ_ROW_W, 1);
        lv_obj_align(s_ui.comp_fline_bot, LV_ALIGN_TOP_LEFT,
                     0, fslot * MJ_ROW_H + MJ_ROW_H - 1);
        lv_obj_clear_flag(s_ui.comp_fline_bot, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(s_ui.comp_fline_top, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_ui.comp_fline_bot, LV_OBJ_FLAG_HIDDEN);
    }

    /* 呼吸定时器随调值态启停(创建/回收均在持锁区;timers_delete_all 兜底) */
    if (s_value_mode && !s_t_breathe) {
        s_t_breathe = lv_timer_create(cb_breathe_tick, 300, NULL);
    } else if (!s_value_mode && s_t_breathe) {
        timer_kill(&s_t_breathe);
    }

    const mj_score_input_t in = {
        .han = s_han,
        .fu = s_fu,
        .win = s_win,
        .winner_parent = s_opp_parent,
        .sender_parent = s_me_parent,
    };
    int32_t pay = mj_payment(&in);
    if (s_ui.comp_pay) {
        if (pay < 0) lv_label_set_text(s_ui.comp_pay, "--"); /* 40px 字体含 '-' */
        else {
            char buf[16];
            snprintf(buf, sizeof(buf), "%ld%s", (long)pay, MJT_SCORE_UNIT);
            lv_label_set_text(s_ui.comp_pay, buf);
        }
    }
}

/* COMPUTE 选择模型复位(仅 HOME 进入时;发送取消回给分页保留原选择,R7) */
static void comp_model_reset(void)
{
    s_han = 1;
    s_fu = 30;
    s_win = MJ_WIN_RON;
    s_opp_parent = false;
    s_me_parent = false;
}

static void build_compute(void)
{
    timers_delete_all();
    show_screen(screen_new());

    s_ui.comp_back = mj_header_new(s_scr, MJT_GIVE); /* R8 统一返回 chip(焦点首位) */

    s_value_mode = false;
    s_comp_rows = (s_han >= 5) ? 4 : 5; /* 符行显隐随当前模型(取消回页保留选择) */
    s_focus_idx = 1;                    /* 焦点:0=返回 chip,1..行,末位=发送 */

    /* 台账卡:216 宽整卡,行/分隔线/合计行全部为其子对象;pad 清零,
     * 子对象按视觉稿绝对坐标布局(默认主题 pad 会整体推移)。 */
    s_ui.comp_ledger = card_new(s_scr, MJ_LEDGER_X, MJ_LEDGER_Y, MJ_LEDGER_W,
                                MJ_LEDGER_H(s_comp_rows), false, false);
    lv_obj_set_style_pad_all(s_ui.comp_ledger, 0, 0);

    /* 行间分隔线(左右内缩 14)与合计行上方贯通线:先建,焦点行亮底可压其上 */
    for (int i = 0; i < MJ_SEP_N; i++) {
        s_ui.comp_sep[i] = box_new(s_ui.comp_ledger, MJ_SEP_X, (i + 1) * MJ_ROW_H,
                                   MJ_SEP_W, 1, MJ_COL_BORDER, MJ_OPA_COVER);
    }
    s_ui.comp_sep_full = box_new(s_ui.comp_ledger, 0, s_comp_rows * MJ_ROW_H,
                                 MJ_ROW_W, 1, MJ_COL_BORDER, MJ_OPA_COVER);

    for (uint8_t logical = 0; logical < MJR_COUNT; logical++) {
        /* 行容器:透明底,选中时由 comp_refresh 点亮 CARD_HI */
        lv_obj_t *row = box_new(s_ui.comp_ledger, 0, logical * MJ_ROW_H,
                                MJ_ROW_W, MJ_ROW_H, MJ_COL_CARD, LV_OPA_TRANSP);
        s_ui.comp_row[logical] = row;

        /* 焦点左竖条 4×24(行内 (3,8) 圆角 2),非焦点行以卡底色隐身 */
        lv_obj_t *bar = box_new(row, MJ_FBAR_X, MJ_FBAR_Y, MJ_FBAR_W, MJ_FBAR_H,
                                MJ_COL_CARD, MJ_OPA_COVER);
        lv_obj_set_style_radius(bar, 2, 0);
        s_ui.comp_bar[logical] = bar;

        /* 标题 20px 弱色左 14 垂直居中;和了行拆「荣和」+4px 圆点+「自摸」 */
        if (logical == MJR_WIN) {
            s_ui.comp_title[logical] = label_new(row, MJT_RON, MJ_COL_DIM,
                                                 LV_ALIGN_LEFT_MID, MJ_TITLE_X, 0, false);
            int dot_x = MJ_TITLE_X + mj_text_width_px(MJT_RON) + MJ_DOT_GAP;
            lv_obj_t *dot = box_new(row, dot_x, (MJ_ROW_H - MJ_DOT_SIZE) / 2,
                                    MJ_DOT_SIZE, MJ_DOT_SIZE, MJ_COL_DIM, MJ_OPA_COVER);
            lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, 0);
            s_ui.comp_dot = dot;
            s_ui.comp_tsumo = label_new(row, MJT_TSUMO, MJ_COL_DIM, LV_ALIGN_LEFT_MID,
                                        dot_x + MJ_DOT_SIZE + MJ_DOT_GAP, 0, false);
        } else {
            s_ui.comp_title[logical] = label_new(row, comp_row_title(logical), MJ_COL_DIM,
                                                 LV_ALIGN_LEFT_MID, MJ_TITLE_X, 0, false);
        }

        /* 值 20px 固定宽右对齐,右缘恒在屏幕 x=200(视觉稿;切换不跳动) */
        lv_obj_t *val = label_new(row, "", MJ_COL_TEXT,
                                  LV_ALIGN_LEFT_MID, MJ_VALUE_X, 0, false);
        lv_obj_set_width(val, MJ_VALUE_W);
        lv_obj_set_style_text_align(val, LV_TEXT_ALIGN_RIGHT, 0);
        s_ui.comp_value[logical] = val;

        /* 6×10 实心小三角 ◀▶(闭合折线 3 宽圆头),仅焦点行可见 */
        s_ui.comp_chev_l[logical] = line_new(row, MJ_PTS_CHEV_L, MJ_PTS_CHEV_N,
                                             MJ_CHEV_L_X, MJ_CHEV_Y, MJ_COL_DIM, 3);
        s_ui.comp_chev_r[logical] = line_new(row, MJ_PTS_CHEV_R, MJ_PTS_CHEV_N,
                                             MJ_CHEV_R_X, MJ_CHEV_Y, MJ_COL_DIM, 3);
        lv_obj_add_flag(s_ui.comp_chev_l[logical], LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_ui.comp_chev_r[logical], LV_OBJ_FLAG_HIDDEN);
    }

    /* 焦点行上下 1px 金内线(后建覆盖行底色/分隔线;首行上金线压台账上边框) */
    s_ui.comp_fline_top = box_new(s_ui.comp_ledger, 0, 0, MJ_ROW_W, 1,
                                  MJ_COL_GOLD, MJ_OPA_COVER);
    lv_obj_add_flag(s_ui.comp_fline_top, LV_OBJ_FLAG_HIDDEN);
    s_ui.comp_fline_bot = box_new(s_ui.comp_ledger, 0, 0, MJ_ROW_W, 1,
                                  MJ_COL_GOLD, MJ_OPA_COVER);
    lv_obj_add_flag(s_ui.comp_fline_bot, LV_OBJ_FLAG_HIDDEN);

    /* 合计行(应付):20px 弱色标题 + 40px 金色「数字+分」,右缘距内容右缘 14 */
    s_ui.comp_sum = box_new(s_ui.comp_ledger, 0, s_comp_rows * MJ_ROW_H,
                            MJ_ROW_W, MJ_SUM_H, MJ_COL_CARD, LV_OPA_TRANSP);
    label_new(s_ui.comp_sum, MJT_TO_PAY, MJ_COL_DIM,
              LV_ALIGN_LEFT_MID, MJ_TITLE_X, 0, false);
    lv_obj_t *pay = label_new(s_ui.comp_sum, "", MJ_COL_GOLD,
                              LV_ALIGN_LEFT_MID, MJ_ROW_W - 14 - MJ_SUM_AMT_W, 0, true);
    lv_obj_set_width(pay, MJ_SUM_AMT_W);
    lv_obj_set_style_text_align(pay, LV_TEXT_ALIGN_RIGHT, 0);
    s_ui.comp_pay = pay;

    /* 发送钮:位置尺寸不变;深字压金底(浅字对比度不足,视觉稿修订) */
    s_ui.comp_send = card_new(s_scr, MJ_MARGIN, MJ_SEND_BTN_Y, 216, MJ_SEND_BTN_H,
                              true, true);
    lv_obj_t *send_lbl = label_new(s_ui.comp_send, MJT_TAP_SEND, MJ_COL_ON_GOLD,
                                   -1, 0, 0, false);
    lv_obj_center(send_lbl);

    comp_refresh();
    s_state = PG_COMPUTE;
}

/* 值循环:非法项跳过(符依 mj_fu_valid;20 符仅自摸、25 符仅 2..4 番) */
static void comp_step_value(uint8_t logical, int dir)
{
    switch (logical) {
    case MJR_HAN: {
        int v = (int)s_han + dir;
        if (v > 13) v = 1;
        if (v < 1) v = 13;
        s_han = (uint8_t)v;
        break;
    }
    case MJR_FU: {
        int cur = 0;
        for (size_t i = 0; i < MJ_FU_CHOICE_N; i++) {
            if (MJ_FU_CHOICES[i] == s_fu) cur = (int)i;
        }
        for (int step = 1; step <= (int)MJ_FU_CHOICE_N; step++) {
            int i = (cur + dir * step + (int)MJ_FU_CHOICE_N) % (int)MJ_FU_CHOICE_N;
            uint16_t cand = MJ_FU_CHOICES[i];
            if (mj_fu_valid(cand, s_han, s_win)) {
                s_fu = cand;
                break;
            }
        }
        break;
    }
    case MJR_WIN: s_win = (s_win == MJ_WIN_RON) ? MJ_WIN_TSUMO : MJ_WIN_RON; break;
    case MJR_OPP: s_opp_parent = !s_opp_parent; break;
    default:      s_me_parent = !s_me_parent; break;
    }
}

static void comp_enter_send(void)
{
    const mj_score_input_t in = {
        .han = s_han,
        .fu = s_fu,
        .win = s_win,
        .winner_parent = s_opp_parent,
        .sender_parent = s_me_parent,
    };
    int32_t pay = mj_payment(&in);
    if (pay <= 0) return; /* 输入恒合法,防御性兜底 */

    memset(&s_offer_frame, 0, sizeof(s_offer_frame));
    s_offer_frame.type = MJ_FRAME_OFFER;
    s_offer_frame.tid = esp_random();
    s_offer_frame.amount = pay;
    strncpy(s_offer_frame.name, s_name, MJ_NAME_MAX);
    s_offer_frame.name[MJ_NAME_MAX] = '\0';

    s_commit_seen = false;
    s_send_phase = SEND_WAIT;

    if (!bsp_lvgl_lock(MJ_UI_LOCK_MS)) return;
    build_sending();
    s_t_offer = lv_timer_create(cb_offer_tick, 200, NULL);
    /* 60s 超时:覆盖接收端"贴住1秒弹窗+人工确认"延迟(10s 实测不够,接收方晚确认会单边入账) */
    s_t_timeout = lv_timer_create(cb_send_timeout_tick, 60000, NULL);
    s_t_breathe = lv_timer_create(cb_breathe_tick, 300, NULL);
    bsp_lvgl_unlock();
}

static void comp_key(bsp_btn_t btn)
{
    /* 焦点布局(R6/R8):0=返回 chip,1..s_comp_rows=选择行,s_comp_rows+1=发送按钮 */
    bool on_send = (s_focus_idx == (int)s_comp_rows + 1);
    uint8_t logical = comp_logical_of_focus(); /* 无行时 = MJR_COUNT(仅发送钮路径用) */

    switch (btn) {
    case BSP_BTN_UP:
    case BSP_BTN_DOWN: {
        int dir = (btn == BSP_BTN_DOWN) ? 1 : -1;
        if (on_send) {
            if (dir < 0) { /* 从发送按钮向上回到最后一行 */
                s_focus_idx = (int)s_comp_rows;
                s_value_mode = false;
                if (bsp_lvgl_lock(MJ_UI_LOCK_MS)) {
                    comp_refresh();
                    bsp_lvgl_unlock();
                }
            }
        } else if (s_value_mode) {
            comp_step_value(logical, dir);
            if (logical == MJR_HAN) {
                /* 番变化可能隐藏符行:行数与焦点槽位随之调整 */
                uint8_t rows = (s_han >= 5) ? 4 : 5;
                if (rows != s_comp_rows) {
                    s_comp_rows = rows;
                    if (s_focus_idx > (int)rows) s_focus_idx = (int)rows;
                }
            }
            if (bsp_lvgl_lock(MJ_UI_LOCK_MS)) {
                comp_refresh();
                bsp_lvgl_unlock();
            }
        } else {
            /* 浏览态:返回 chip 与选择行参与循环;发送按钮仅经锁定路径进入 */
            ui_focus_move(dir, (int)s_comp_rows + 1);
            if (bsp_lvgl_lock(MJ_UI_LOCK_MS)) {
                comp_refresh();
                bsp_lvgl_unlock();
            }
        }
        break;
    }
    case BSP_BTN_OK:
        if (s_focus_idx == 0) {
            go_home(); /* R8:返回 chip → HOME(与调整页同一 build_home 路径) */
        } else if (on_send) {
            comp_enter_send();
        } else if (s_value_mode) {
            /* 锁定本行:末行锁定后焦点移交发送按钮 */
            s_value_mode = false;
            s_focus_idx = (s_focus_idx >= (int)s_comp_rows) ? (int)s_comp_rows + 1
                                                            : s_focus_idx + 1;
            if (bsp_lvgl_lock(MJ_UI_LOCK_MS)) {
                comp_refresh();
                bsp_lvgl_unlock();
            }
        } else {
            s_value_mode = true;
            if (bsp_lvgl_lock(MJ_UI_LOCK_MS)) {
                comp_refresh();
                bsp_lvgl_unlock();
            }
        }
        break;
    default:
        break;
    }
}

/* ───────────────────────── SENDING ───────────────────────── */

static void build_sending(void)
{
    timers_delete_all();
    show_screen(screen_new());

    /* 金额:数字+分,40px 金色 y=56(TOP_MID),三态共用一副骨架 */
    char buf[24];
    snprintf(buf, sizeof(buf), "%ld%s", (long)s_offer_frame.amount, MJT_SCORE_UNIT);
    s_ui.send_amount = label_new(s_scr, buf, MJ_COL_GOLD, LV_ALIGN_TOP_MID, 0, 56, true);

    /* 呼吸条:宽 8、高 16/24/32、圆角 2,组宽 56(3×8+2×16)水平居中,底对齐 y=158 */
    static const int heights[3] = { 16, 24, 32 };
    int x0 = (MJ_SCREEN_W - 56) / 2;
    for (int i = 0; i < 3; i++) {
        lv_obj_t *bar = box_new(s_scr, x0 + i * 24, 158 - heights[i],
                                8, heights[i], MJ_COL_GOLD, MJ_OPA_COVER);
        lv_obj_set_style_radius(bar, 2, 0);
        lv_obj_set_style_opa(bar, MJ_OPA_BREATHE, 0);
        s_ui.send_bar[i] = bar;
    }

    s_ui.send_wait = label_new(s_scr, MJT_WAIT_PEER, MJ_COL_TEXT,
                               LV_ALIGN_TOP_MID, 0, 204, false);
    s_ui.send_closer = label_new(s_scr, MJT_MOVE_CLOSER, MJ_COL_DIM,
                                 LV_ALIGN_TOP_MID, 0, 236, false);
    s_focus_cnt = 0;
    s_state = PG_SENDING;
}

static void sending_show_result(bool success)
{
    /* 持锁调用:拆等待期图形(呼吸条/提示行/可能残留的结果图形),再按相位重建 */
    for (int i = 0; i < 3; i++) {
        if (s_ui.send_bar[i]) {
            lv_obj_delete(s_ui.send_bar[i]);
            s_ui.send_bar[i] = NULL;
        }
    }
    for (int i = 0; i < 2; i++) {
        if (s_ui.send_mark[i]) {
            lv_obj_delete(s_ui.send_mark[i]);
            s_ui.send_mark[i] = NULL;
        }
    }
    if (s_ui.send_closer) {
        lv_obj_delete(s_ui.send_closer);
        s_ui.send_closer = NULL;
    }
    if (s_ui.send_result) {
        lv_obj_delete(s_ui.send_result);
        s_ui.send_result = NULL;
    }

    /* 中央图形区:呼吸条原位换绿勾(成功)/红叉(超时),两段 4 宽圆头线段 */
    if (success) {
        s_ui.send_mark[0] = line_new(s_scr, MJ_PTS_CHECK_A, MJ_PTS_STROKE_N,
                                     0, 0, MJ_COL_GREEN, 4);
        s_ui.send_mark[1] = line_new(s_scr, MJ_PTS_CHECK_B, MJ_PTS_STROKE_N,
                                     0, 0, MJ_COL_GREEN, 4);
    } else {
        s_ui.send_mark[0] = line_new(s_scr, MJ_PTS_CROSS_A, MJ_PTS_STROKE_N,
                                     0, 0, MJ_COL_RED, 4);
        s_ui.send_mark[1] = line_new(s_scr, MJ_PTS_CROSS_B, MJ_PTS_STROKE_N,
                                     0, 0, MJ_COL_RED, 4);
    }

    if (s_ui.send_wait) {
        lv_label_set_text(s_ui.send_wait, success ? MJT_SUCCESS : MJT_TIMEOUT);
        lv_obj_set_style_text_color(s_ui.send_wait,
                                    lv_color_hex(success ? MJ_COL_GOLD : MJ_COL_RED), 0);
    }
    /* 新分数:未扣款(超时)显示原值,成功显示扣款后新值;数字+分 40px y=236 */
    char buf[24];
    snprintf(buf, sizeof(buf), "%ld%s", (long)s_score, MJT_SCORE_UNIT);
    s_ui.send_result = label_new(s_scr, buf, MJ_COL_TEXT, LV_ALIGN_TOP_MID, 0, 236, true);
}

/* SENDING 等待期拆除(D3 单一路径:超时与手动取消共用):停 OFFER 广播/
 * 等待超时/呼吸条定时器。此后本次尝试不再有产出;迟到的 COMMITTED 由
 * handle_frame 受理条件(s_state==PG_SENDING && SEND_WAIT)天然忽略。持锁调用。 */
static void sending_abort_wait(void)
{
    timer_kill(&s_t_offer);
    timer_kill(&s_t_timeout);
    timer_kill(&s_t_breathe);
}

static void handle_send_timeout(void)
{
    if (s_state != PG_SENDING || s_send_phase != SEND_WAIT) return;
    s_send_phase = SEND_TIMEOUT;
    if (bsp_lvgl_lock(MJ_UI_LOCK_MS)) {
        sending_abort_wait(); /* 超时定时器已自毁,对 NULL 句柄安全 */
        sending_show_result(false);
        bsp_lvgl_unlock();
    }
}

static void handle_send_committed(void)
{
    s_commit_seen = true;
    s_send_phase = SEND_SUCCESS;
    s_score -= s_offer_frame.amount;
    save_or_log();
    if (bsp_lvgl_lock(MJ_UI_LOCK_MS)) {
        sending_abort_wait(); /* 成功落账同样走等待期拆除(D3 单一路径) */
        sending_show_result(true);
        s_t_return = lv_timer_create(cb_return_tick, 1500, NULL);
        bsp_lvgl_unlock();
    }
}

/* ───────────────────────── 接收入账(用户决策:贴近即给,免确认弹窗) ───────────────────────── */

static void popup_close(void)
{
    /* 持锁调用 */
    if (s_ui.popup) {
        lv_obj_delete(s_ui.popup);
        s_ui.popup = NULL;
    }
}

/* ADJUST 提醒文案(纯函数,宿主可测):± 号显式(spec R-ADJ3) */
static void adjust_delta_text(int32_t delta, char *buf, size_t cap)
{
    snprintf(buf, cap, MJT_ADJUST_NOTIFY "%+ld%s", (long)delta, MJT_SCORE_UNIT);
}

static void adjust_score_text(int32_t score, char *buf, size_t cap)
{
    snprintf(buf, cap, MJT_CUR_SCORE "%ld%s", (long)score, MJT_SCORE_UNIT);
}

/* ADJUST 提醒弹窗(R-ADJ3):模态遮罩 + 昵称/对方调整±X分/当前分数Y。
 * 纯提醒:不改本机分数、无焦点迁移;任意键由 handle_key 统一关闭。持锁调用。 */
static void popup_adjust_show(const mj_adjust_t *a)
{
    char buf[48];

    popup_close(); /* 防御:同一时刻至多一个弹窗 */

    /* 70% 黑遮罩(视觉稿 07:rgba(0,0,0,.7)) */
    lv_obj_t *mask = box_new(s_scr, 0, 0, MJ_SCREEN_W, MJ_SCREEN_H,
                             0x000000, MJ_OPA_MASK);
    s_ui.popup = mask;

    /* 卡 216×128 @(12,96) 底色亮一档(CARD_HI);三行顶部锚定 y=20/54/88,
     * 均居中 20px(pad 清零,y 值按稿直达,不依赖字行高度量) */
    lv_obj_t *card = card_new(mask, MJ_MARGIN, 96, 216, 128, false, false);
    lv_obj_set_style_pad_all(card, 0, 0);
    lv_obj_set_style_bg_color(card, lv_color_hex(MJ_COL_CARD_HI), 0);
    /* 对端昵称行:T4/D6 换 CJK 字体(弹窗中文昵称原样渲染) */
    lv_obj_t *name_lbl = label_new(card, a->name, MJ_COL_TEXT, LV_ALIGN_TOP_MID, 0, 20, false);
    lv_obj_set_style_text_font(name_lbl, &app_font_cjk_20, 0);
    adjust_delta_text(a->delta, buf, sizeof(buf));
    label_new(card, buf, MJ_COL_GOLD, LV_ALIGN_TOP_MID, 0, 54, false);
    adjust_score_text(a->score, buf, sizeof(buf));
    label_new(card, buf, MJ_COL_TEXT, LV_ALIGN_TOP_MID, 0, 88, false);
}

static void popup_accept(void)
{
    s_score += s_popup_amount;
    save_or_log();

    memset(&s_commit_frame, 0, sizeof(s_commit_frame));
    s_commit_frame.type = MJ_FRAME_COMMITTED;
    s_commit_frame.tid = s_popup_tid;
    s_commit_frame.amount = s_popup_amount;
    strncpy(s_commit_frame.name, s_name, MJ_NAME_MAX);
    s_commit_frame.name[MJ_NAME_MAX] = '\0';
    s_commit_left = 3;

    if (bsp_lvgl_lock(MJ_UI_LOCK_MS)) {
        popup_close();
        s_t_commit = lv_timer_create(cb_commit_tick, 100, NULL); /* 一次性×3 */
        ui_refresh_score();
        bsp_lvgl_unlock();
    }
}

/* ───────────────────────── ADJUST ───────────────────────── */

static void build_adjust(void)
{
    timers_delete_all();
    show_screen(screen_new());

    lv_obj_t *back = mj_header_new(s_scr, MJT_ADJUST); /* R8 统一返回 chip */

    lv_obj_t *card = card_new(s_scr, MJ_MARGIN, 46, 216, 90, false, false);
    char buf[24];
    snprintf(buf, sizeof(buf), "%ld%s", (long)s_score, MJT_SCORE_UNIT);
    s_ui.adj_score = label_new(card, buf, MJ_COL_GOLD, LV_ALIGN_CENTER, 0, 0, true);

    static const char *const signs[4] = { "+1000", "-1000", "+100", "-100" };
    lv_obj_t *focus[MJ_FOCUS_MAX];
    focus[0] = back;
    for (int i = 0; i < 4; i++) {
        int col = i % 2;
        int row = i / 2;
        lv_obj_t *btn = card_new(s_scr, MJ_MARGIN + col * 112, 150 + row * 56,
                                 104, MJ_BTN_H, false, true);
        lv_obj_t *lbl = label_new(btn, signs[i], MJ_COL_TEXT, -1, 0, 0, false);
        lv_obj_center(lbl);
        focus[i + 1] = btn;
    }
    focus_setup(focus, 5, 1);
    s_state = PG_ADJUST;
}

static void adjust_key(bsp_btn_t btn)
{
    static const int32_t k_deltas[4] = { +1000, -1000, +100, -100 };

    switch (btn) {
    case BSP_BTN_UP:
        ui_focus_move(-1, s_focus_cnt);
        break;
    case BSP_BTN_DOWN:
        ui_focus_move(1, s_focus_cnt);
        break;
    case BSP_BTN_OK:
        if (s_focus_idx == 0) {
            if (bsp_lvgl_lock(MJ_UI_LOCK_MS)) {
                build_home();
                bsp_lvgl_unlock();
            }
        } else {
            int32_t delta = k_deltas[s_focus_idx - 1];
            s_score += delta; /* 允许负分 */
            save_or_log();    /* NVS 写在锁外 */

            /* R-ADJ2:确认调整后广播提醒(新随机 tid + 本次 delta + 调整后新分
             * + 本机昵称)。非阻塞:esp_now_send 仅入队;传输层停着(如已 stop)
             * 返回错误被忽略,本地调整与持久化照常生效。 */
            mj_adjust_t adj;
            memset(&adj, 0, sizeof(adj));
            adj.tid = (uint16_t)(esp_random() & 0xFFFFu);
            adj.delta = delta;
            adj.score = s_score;
            strncpy(adj.name, s_name, MJ_NAME_MAX);
            adj.name[MJ_NAME_MAX] = '\0';
            (void)mj_transfer_send_adjust(&adj);

            if (bsp_lvgl_lock(MJ_UI_LOCK_MS)) {
                ui_refresh_score();
                if (s_ui.adj_score) { /* 闪 400ms 后由 lv_timer 复原金色 */
                    lv_obj_set_style_text_color(s_ui.adj_score,
                                                lv_color_hex(MJ_COL_TEXT), 0);
                    s_t_flash = lv_timer_create(cb_flash_tick, 400, NULL);
                }
                bsp_lvgl_unlock();
            }
        }
        break;
    default:
        break;
    }
}

/* ───────────────────────── SETTINGS(网页配网,T6) ───────────────────────── */

/* R3 持久化接缝(httpd 任务上下文):读改写保持分数不变——设置页内重置分数后
 * 手机再保存昵称,不会把分数盖回旧值。 */
static bool settings_webconf_save(const char *name)
{
    int32_t score = MJ_SCORE_INITIAL;
    char tmp[MJ_NAME_MAX_BYTES + 1];
    if (mj_store_load(&score, tmp, sizeof(tmp)) != ESP_OK) return false;
    return mj_store_save(score, name) == ESP_OK;
}

/* 屏上刷新接缝(httpd 任务上下文,契约:LVGL 锁外):只拷信箱+投递事件,
 * LVGL 一律不碰;页面任务在 MJ_EV_REFRESH 持锁消费。 */
static void settings_webconf_saved(const char *name)
{
    snprintf(s_name_incoming, sizeof(s_name_incoming), "%s", name);
    mj_page_event_t e;
    memset(&e, 0, sizeof(e));
    e.type = MJ_EV_REFRESH;
    post_event(&e);
}

static void settings_refresh_reset(void)
{
    if (s_ui.set_reset_val) {
        lv_label_set_text(s_ui.set_reset_val, MJT_RESET_TO);
        lv_obj_set_style_text_color(s_ui.set_reset_val,
                                    lv_color_hex(s_reset_confirm ? MJ_COL_RED
                                                                 : MJ_COL_TEXT), 0);
    }
}

/* 公共页头:统一返回 chip + 页标题(R8)+ 当前昵称行(网页保存后 MJ_EV_REFRESH 即时刷新) */
static lv_obj_t *settings_build_header(void)
{
    lv_obj_t *back = mj_header_new(s_scr, MJT_SCAN_TITLE);
    s_ui.set_name = label_new(s_scr, s_name, MJ_COL_TEXT,
                              LV_ALIGN_TOP_MID, 0, MJ_SET_NAME_Y, false);
    /* T4/D6:设置页昵称行同用 CJK 字体(R9 三处昵称面之一) */
    lv_obj_set_style_text_font(s_ui.set_name, &app_font_cjk_20, 0);
    return back;
}

/* 相位一:正在开启(T6 修正案 1:先画本页,再调阻塞的 mj_webconf_start) */
static void build_settings_opening(void)
{
    timers_delete_all();
    show_screen(screen_new());
    (void)settings_build_header(); /* 页头一致;开启瞬态不设焦点 */
    s_ui.set_state = label_new(s_scr, MJT_OPENING, MJ_COL_TEXT,
                               LV_ALIGN_TOP_MID, 0, 140, false);
    s_focus_cnt = 0;
    s_set_phase = SET_OPENING;
    s_reset_confirm = false;
    settings_refresh_reset();
    s_state = PG_SETTINGS;
}

/* 相位二:QR 就绪页(扫码入网 192.168.4.1;重置分数入口保留二次确认) */
static void build_settings_ready(void)
{
    timers_delete_all();
    show_screen(screen_new());
    lv_obj_t *back = settings_build_header(); /* R8 统一返回 chip(页头左上) */

    char payload[MJ_QR_BUF];
    mj_webconf_qr_payload(payload, sizeof(payload));
    lv_obj_t *qr = lv_qrcode_create(s_scr);
    lv_qrcode_set_size(qr, MJ_QR_SIZE);
    lv_qrcode_set_dark_color(qr, lv_color_hex(0x000000)); /* 扫码对比度优先 */
    lv_qrcode_set_light_color(qr, lv_color_hex(0xFFFFFF));
    lv_qrcode_set_quiet_zone(qr, true);
    lv_qrcode_set_data(qr, payload);
    lv_obj_align(qr, LV_ALIGN_TOP_MID, 0, MJ_SET_QR_Y);
    s_ui.set_qr = qr;

    s_ui.set_url = label_new(s_scr, MJT_AP_URL, MJ_COL_GOLD,
                             LV_ALIGN_TOP_MID, 0, MJ_SET_URL_Y, false);

    lv_obj_t *reset_card = card_new(s_scr, MJ_MARGIN, MJ_SET_RESET_Y, 216, 40, false, true);
    label_new(reset_card, MJT_RESET, MJ_COL_DIM, LV_ALIGN_LEFT_MID, 8, 0, false);
    /* R5/D5:值列宽按文案像素上界实测适配(重置30000),卡片内右对齐不溢出;
     * 垂直 LEFT_MID 自居中(与给分页行同一模式,脱钩字行高度量) */
    int rtw = mj_text_width_px(MJT_RESET_TO);
    lv_obj_t *val = label_new(reset_card, MJT_RESET_TO, MJ_COL_TEXT,
                              LV_ALIGN_LEFT_MID, 216 - MJ_COMP_VALUE_PAD_R - rtw, 0, false);
    lv_obj_set_width(val, rtw);
    s_ui.set_reset_val = val;

    lv_obj_t *focus[MJ_FOCUS_MAX];
    focus[0] = back;   /* 默认焦点=返回:防误触重置 */
    focus[1] = reset_card;
    focus_setup(focus, 2, 0);

    s_reset_confirm = false;
    settings_refresh_reset();
    s_set_phase = SET_READY;
    s_state = PG_SETTINGS;
}

/* 相位三:开启失败(重试 / 返回) */
static void build_settings_error(void)
{
    timers_delete_all();
    show_screen(screen_new());
    lv_obj_t *back = settings_build_header(); /* R8 统一返回 chip(页头左上) */
    s_ui.set_state = label_new(s_scr, MJT_OPEN_FAIL, MJ_COL_RED,
                               LV_ALIGN_TOP_MID, 0, 120, false);

    lv_obj_t *retry = card_new(s_scr, MJ_MARGIN, 170, 216, 40, false, true);
    lv_obj_t *rlbl = label_new(retry, MJT_RETRY, MJ_COL_TEXT, -1, 0, 0, false);
    lv_obj_center(rlbl);

    lv_obj_t *focus[MJ_FOCUS_MAX];
    focus[0] = back;
    focus[1] = retry;  /* 默认焦点=重试(主路径) */
    focus_setup(focus, 2, 1);

    s_reset_confirm = false;
    s_set_phase = SET_ERROR;
    s_state = PG_SETTINGS;
}

/* 进入设置(页面任务上下文,允许阻塞):传输停止 → 正在开启 → 配网启动
 * → 换 QR 页/失败页。按键回调只入队,本序列不占按键/LVGL 任务时间片。 */
static void settings_begin(void)
{
    /* R1:先停 ESP-NOW 传输层(webconf 契约)。stop 超时可重试:不清
     * s_transfer_started,错误页的重试会重走停止(transfer 以 s_worker
     * 幂等,重试安全)。传输层存活时起 SoftAP 是 D5 明确要避免的状态。 */
    if (s_transfer_started) {
        if (mj_transfer_stop() != ESP_OK) {
            ESP_LOGE(MJ_TAG, "传输层停止超时;可重试");
            if (bsp_lvgl_lock(MJ_UI_LOCK_MS)) {
                build_settings_error();
                bsp_lvgl_unlock();
            }
            return;
        }
        s_transfer_started = false;
    }
    if (bsp_lvgl_lock(MJ_UI_LOCK_MS)) {
        build_settings_opening();
        bsp_lvgl_unlock();
    }

    esp_err_t err = mj_webconf_start(s_name);
    if (err == ESP_OK) {
        s_webconf_active = true;
        if (bsp_lvgl_lock(MJ_UI_LOCK_MS)) {
            build_settings_ready();
            bsp_lvgl_unlock();
        }
    } else {
        ESP_LOGE(MJ_TAG, "配网开启失败: %s", esp_err_to_name(err));
        if (bsp_lvgl_lock(MJ_UI_LOCK_MS)) {
            build_settings_error();
            bsp_lvgl_unlock();
        }
    }
}

/* 退出设置(页面任务上下文):拆配网 → 恢复传输层 → 回 HOME。
 * QR 画布随屏销毁(build_home→show_screen),闪烁定时器随 timers_delete_all 回收。 */
static void settings_exit(void)
{
    if (s_webconf_active) {
        mj_webconf_stop();
        s_webconf_active = false;
    }
    esp_err_t err = mj_transfer_start(mj_transfer_cb, NULL);
    if (err == ESP_OK) {
        s_transfer_started = true;
    } else {
        ESP_LOGE(MJ_TAG, "传输层恢复失败: %s", esp_err_to_name(err));
    }
    go_home();
}

static void settings_key(bsp_btn_t btn)
{
    if (s_set_phase == SET_OPENING) return; /* 正在开启:按键暂存队列,换页后生效 */

    if (s_set_phase == SET_ERROR) {
        switch (btn) {
        case BSP_BTN_UP:
        case BSP_BTN_DOWN:
            ui_focus_move((btn == BSP_BTN_DOWN) ? 1 : -1, s_focus_cnt);
            break;
        case BSP_BTN_OK:
            if (s_focus_idx == 0) settings_exit();
            else settings_begin(); /* 重试 */
            break;
        default:
            break;
        }
        return;
    }

    /* READY:0=返回 1=重置(二次确认交互不变) */
    switch (btn) {
    case BSP_BTN_UP:
    case BSP_BTN_DOWN: {
        int dir = (btn == BSP_BTN_DOWN) ? 1 : -1;
        if (s_reset_confirm) { /* 二次确认中:UP/DOWN 取消 */
            s_reset_confirm = false;
            if (bsp_lvgl_lock(MJ_UI_LOCK_MS)) {
                timer_kill(&s_t_blink);
                settings_refresh_reset();
                focus_move_wrap(dir, s_focus_cnt);
                bsp_lvgl_unlock();
            }
        } else {
            ui_focus_move(dir, s_focus_cnt);
        }
        break;
    }
    case BSP_BTN_OK:
        if (s_reset_confirm) {
            /* 再 OK=执行重置 30000 并保存 */
            s_reset_confirm = false;
            s_score = MJ_SCORE_INITIAL;
            save_or_log();
            if (bsp_lvgl_lock(MJ_UI_LOCK_MS)) {
                timer_kill(&s_t_blink);
                settings_refresh_reset();
                bsp_lvgl_unlock();
            }
        } else if (s_focus_idx == 0) {
            settings_exit();
        } else {
            /* 选中重置:进入二次确认,值红闪 */
            s_reset_confirm = true;
            if (bsp_lvgl_lock(MJ_UI_LOCK_MS)) {
                settings_refresh_reset();
                s_t_blink = lv_timer_create(cb_blink_tick, 300, NULL);
                bsp_lvgl_unlock();
            }
        }
        break;
    default:
        break;
    }
}

/* ───────────────────────── 事件处理(页面任务上下文) ───────────────────────── */

static void go_home(void)
{
    s_send_phase = SEND_WAIT;
    s_commit_seen = false;
    s_reset_confirm = false;
    s_value_mode = false;
    if (bsp_lvgl_lock(MJ_UI_LOCK_MS)) {
        build_home();
        bsp_lvgl_unlock();
    }
}

static void handle_key(bsp_btn_t btn)
{
    /* ADJUST 提醒弹窗(R-ADJ3):模态,UP/DOWN/OK 任意键关闭;弹窗期间
     * 按键被吃掉,不进入页面状态机(不迁移焦点、不触发页面动作)。 */
    if (s_ui.popup) {
        if (bsp_lvgl_lock(MJ_UI_LOCK_MS)) {
            popup_close();
            bsp_lvgl_unlock();
        }
        return;
    }

    switch (s_state) {
    case PG_HOME:
        if (btn == BSP_BTN_UP) ui_focus_move(-1, s_focus_cnt);
        else if (btn == BSP_BTN_DOWN) ui_focus_move(1, s_focus_cnt);
        else if (btn == BSP_BTN_OK) {
            if (s_focus_idx == 0) {
                comp_model_reset(); /* HOME 进入给分:选择模型复位(取消回页不复位) */
                if (bsp_lvgl_lock(MJ_UI_LOCK_MS)) {
                    build_compute();
                    bsp_lvgl_unlock();
                }
            } else if (s_focus_idx == 1) {
                if (bsp_lvgl_lock(MJ_UI_LOCK_MS)) {
                    build_adjust();
                    bsp_lvgl_unlock();
                }
            } else if (s_focus_idx == 2) {
                settings_begin(); /* 页面任务内阻塞序列:停传输→正在开启→配网→QR/失败 */
            }
        }
        break;
    case PG_COMPUTE:
        comp_key(btn);
        break;
    case PG_SENDING:
        /* R7/D3:等待中任意键(UP/DOWN/OK)取消本次给分——与超时同一拆除路径,
         * 回给分页(选择模型保留);本机分数不变,迟到的 COMMITTED 忽略。
         * 超时结果页任意键回 HOME(既有);成功页等 1.5s 自动返回(既有)。 */
        if (s_send_phase == SEND_WAIT) {
            if (bsp_lvgl_lock(MJ_UI_LOCK_MS)) {
                sending_abort_wait();
                build_compute();
                bsp_lvgl_unlock();
            }
        } else if (s_send_phase == SEND_TIMEOUT) {
            go_home();
        }
        break;
    case PG_ADJUST:
        adjust_key(btn);
        break;
    case PG_SETTINGS:
        settings_key(btn);
        break;
    default:
        break;
    }
}

/* ADJUST 提醒(R-ADJ3):纯提醒。tid 去重同 OFFER 规则(共用同一 8 槽环);
 * 不做 RSSI 门控、不改本机分数;新 tid 弹模态弹窗,任意键关闭。 */
static void handle_adjust_notify(const mj_adjust_t *a)
{
    if (!mj_dedup_push(a->tid)) return; /* 重复提醒:静默丢弃 */

    s_adj_popup = *a; /* 拷入页面任务私有数据,渲染持锁读 */
    if (bsp_lvgl_lock(MJ_UI_LOCK_MS)) {
        popup_adjust_show(&s_adj_popup);
        bsp_lvgl_unlock();
    }
}

static void handle_frame(const mj_transfer_event_t *ev)
{
    if (ev->kind == MJ_XFER_ADJUST) {
        handle_adjust_notify(&ev->u.adjust);
        return;
    }
    const mj_frame_t *f = &ev->u.frame;

    if (f->type == MJ_FRAME_COMMITTED) {
        if (s_state == PG_SENDING && s_send_phase == SEND_WAIT &&
            !s_commit_seen && f->tid == s_offer_frame.tid) {
            handle_send_committed(); /* 本 tid 首个 COMMITTED */
        }
        return;
    }

    /* OFFER:任意页面状态可收。弹窗期间不受理且不消耗去重槽:
     * 发送端 200ms 重发 OFFER,弹窗关闭后重发仍可正常弹出。 */
    if (s_ui.popup) return;
    /* 持续性门控:同一 tid 须连续 MJ_GATE_STREAK_N 帧达标(≈贴住 1 秒)才受理。
     * 实测:1cm 持续 -13~-21;20cm 稳态 -26~-28 仅偶发单帧冲 -25,凑不齐连续。 */
    {
        bool close = mj_rssi_close_enough(ev->rssi_dbm);
        ESP_LOGI(MJ_TAG, "OFFER tid=0x%08lX rssi=%d dBm 门控=%s(阈值%d,连续%u/%d)",
                 (unsigned long)f->tid, (int)ev->rssi_dbm,
                 close ? "近" : "拒",
                 (int)MJ_RSSI_THRESHOLD_DBM,
                 close ? (unsigned)(s_gate_streak + 1) : 0u, MJ_GATE_STREAK_N);
        if (f->tid != s_gate_streak_tid) {
            s_gate_streak_tid = f->tid;
            s_gate_streak = 0;
        }
        s_gate_streak = close ? (uint8_t)(s_gate_streak + 1) : 0;
        if (s_gate_streak < MJ_GATE_STREAK_N) return;
    }
    if (!mj_dedup_push(f->tid)) return;

    s_popup_tid = f->tid;
    s_popup_amount = f->amount;
    /* 用户决策:贴近即给(免确认)——持续贴近达标即直接入账并回 COMMITTED×3 */
    popup_accept();
}

/* ───────────────────────── lv_timer 回调(LVGL 上下文) ───────────────────────── */

static void cb_offer_tick(lv_timer_t *timer)
{
    (void)timer;
    (void)mj_transfer_send(&s_offer_frame); /* 非阻塞广播;失败由超时兜底 */
}

static void cb_send_timeout_tick(lv_timer_t *timer)
{
    mj_page_event_t e;
    memset(&e, 0, sizeof(e));
    e.type = MJ_EV_SEND_TIMEOUT;
    post_event(&e);
    timer_kill(&s_t_timeout);
    (void)timer;
}

static void cb_return_tick(lv_timer_t *timer)
{
    mj_page_event_t e;
    memset(&e, 0, sizeof(e));
    e.type = MJ_EV_SEND_DONE;
    post_event(&e);
    timer_kill(&s_t_return);
    (void)timer;
}

static void cb_commit_tick(lv_timer_t *timer)
{
    (void)timer;
    if (s_commit_left > 0) {
        (void)mj_transfer_send(&s_commit_frame);
        s_commit_left--;
    }
    if (s_commit_left == 0) timer_kill(&s_t_commit);
}

static void cb_flash_tick(lv_timer_t *timer)
{
    (void)timer;
    if (s_ui.adj_score) {
        lv_obj_set_style_text_color(s_ui.adj_score, lv_color_hex(MJ_COL_GOLD), 0);
    }
    timer_kill(&s_t_flash);
}

static void cb_blink_tick(lv_timer_t *timer)
{
    (void)timer;
    s_blink_red = !s_blink_red;
    if (s_ui.set_reset_val) {
        lv_obj_set_style_text_color(s_ui.set_reset_val,
                                    lv_color_hex(s_blink_red ? MJ_COL_RED
                                                             : MJ_COL_TEXT), 0);
    }
}

static void cb_breathe_tick(lv_timer_t *timer)
{
    (void)timer;
    s_breathe_phase++;
    if (s_state == PG_COMPUTE) {
        /* 调值态:仅焦点行两个小三角呼吸(opa 两档,300ms,同相位) */
        uint8_t logical = comp_logical_of_focus();
        if (logical < MJR_COUNT && s_ui.comp_chev_l[logical] &&
            s_ui.comp_chev_r[logical]) {
            uint8_t opa = (s_breathe_phase & 1) ? MJ_OPA_BREATHE : MJ_OPA_COVER;
            lv_obj_set_style_opa(s_ui.comp_chev_l[logical], opa, 0);
            lv_obj_set_style_opa(s_ui.comp_chev_r[logical], opa, 0);
        }
    } else {
        /* SENDING:呼吸条错峰两档切换 */
        for (int i = 0; i < 3; i++) {
            if (s_ui.send_bar[i]) {
                uint8_t opa = ((s_breathe_phase + (uint8_t)i) & 1) ? MJ_OPA_BREATHE
                                                                   : MJ_OPA_COVER;
                lv_obj_set_style_opa(s_ui.send_bar[i], opa, 0);
            }
        }
    }
}

/* HOME 电量刷新:纯视觉刷新,与呼吸条同理直接在 LVGL 上下文完成,
 * 不触碰页面状态;soc 读取为 ~1ms I2C,5s 一次负载可忽略。 */
static void cb_battery_tick(lv_timer_t *timer)
{
    (void)timer;
    ui_refresh_battery();
}

/* ───────────────────────── 事件桥(mj_transfer 回调:T4 worker 上下文) ───────────────────────── */

static void mj_transfer_cb(const mj_transfer_event_t *ev, void *user)
{
    (void)user;
    /* 严禁 LVGL/阻塞:拷贝入队即刻返回 */
    mj_page_event_t e;
    memset(&e, 0, sizeof(e));
    e.type = MJ_EV_FRAME;
    e.frame = *ev;
    post_event(&e);
}

/* ───────────────────────── 页面任务 ───────────────────────── */

static void mj_page_task(void *arg)
{
    (void)arg;
    for (;;) {
        mj_page_event_t e;
        if (xQueueReceive(s_queue, &e, portMAX_DELAY) != pdTRUE) continue;
        if (e.type == MJ_EV_QUIT || !s_page_active) break;
        switch (e.type) {
        case MJ_EV_KEY:          handle_key(e.btn); break;
        case MJ_EV_FRAME:        handle_frame(&e.frame); break;
        case MJ_EV_SEND_TIMEOUT: handle_send_timeout(); break;
        case MJ_EV_SEND_DONE:
            if (s_state == PG_SENDING && s_send_phase == SEND_SUCCESS) go_home();
            break;
        case MJ_EV_REFRESH: {
            /* 网页保存昵称后的屏上刷新(R3):信箱非空即取(页面任务独占写
             * s_name;saved 回调只在 httpd 任务写信箱,无共享写者)。 */
            if (s_name_incoming[0] != '\0') {
                memcpy(s_name, s_name_incoming, sizeof(s_name));
                s_name_incoming[0] = '\0';
            }
            if (bsp_lvgl_lock(MJ_UI_LOCK_MS)) {
                ui_refresh_score();
                if (s_ui.home_name) lv_label_set_text(s_ui.home_name, s_name);
                if (s_ui.set_name) lv_label_set_text(s_ui.set_name, s_name);
                bsp_lvgl_unlock();
            }
            break;
        }
        default:
            break;
        }
    }
    xSemaphoreGive(s_page_stopped);
    for (;;) vTaskSuspend(NULL);
}

/* ───────────────────────── 生命周期入口 ───────────────────────── */

void demo_mahjong_enter(void)
{
    /* main.c 持 LVGL 锁调用:建屏(HOME) */
    styles_init();
    s_state = PG_HOME;
    s_send_phase = SEND_WAIT;
    s_commit_seen = false;
    s_reset_confirm = false;
    s_value_mode = false;
    s_set_phase = SET_OPENING;
    s_webconf_active = false;
    s_name_incoming[0] = '\0';
    s_score = MJ_SCORE_INITIAL;
    s_name[0] = '\0';
    build_home();
}

void demo_mahjong_exit(void)
{
    /* main.c 持 LVGL 锁调用;此前 stop 已停任务/定时器/传输/配网 */
    timers_delete_all();
    popup_close();
    if (s_scr) {
        lv_obj_delete(s_scr);
        s_scr = NULL;
    }
    memset(&s_ui, 0, sizeof(s_ui));
    s_focus_cnt = 0;
    s_state = PG_HOME;
    s_set_phase = SET_OPENING;
    s_webconf_active = false; /* 防御复位:正常路径 stop 已拆 */
}

esp_err_t demo_mahjong_start(void)
{
    if (s_queue || s_page_task || s_page_active) return ESP_ERR_INVALID_STATE;

    /* 网页配网接缝注册(T6):save 钩子保分数写昵称;saved 回调经信箱+
     * MJ_EV_REFRESH 在页面任务持锁刷新屏上昵称;T4/D4 层②:字形谓词以
     * app_font_cjk_20 cmap 判定,无字形 CJK 在 /save 即拒。 */
    mj_webconf_set_save_hook(settings_webconf_save);
    mj_webconf_set_on_nickname_saved(settings_webconf_saved);
    mj_webconf_set_codepoint_predicate(demo_name_glyph_ok);

    s_queue = xQueueCreate(MJ_QUEUE_DEPTH, sizeof(mj_page_event_t));
    if (!s_queue) return ESP_ERR_NO_MEM;
    s_page_stopped = xSemaphoreCreateBinary();
    if (!s_page_stopped) {
        vQueueDelete(s_queue);
        s_queue = NULL;
        return ESP_ERR_NO_MEM;
    }
    s_page_active = true;
    s_page_done = false;
    if (xTaskCreate(mj_page_task, "mj_page", MJ_PAGE_STACK, NULL,
                    MJ_PAGE_PRIO, &s_page_task) != pdPASS) {
        s_page_task = NULL;
        s_page_active = false;
        vSemaphoreDelete(s_page_stopped);
        s_page_stopped = NULL;
        vQueueDelete(s_queue);
        s_queue = NULL;
        return ESP_ERR_NO_MEM;
    }

    /* 不持锁:radio → store → transfer(顺序为页面契约) */
    esp_err_t err = demo_radio_nvs_prepare();
    if (err == ESP_OK) err = demo_radio_network_prepare();
    if (err == ESP_OK) err = mj_store_load(&s_score, s_name, sizeof(s_name));
    if (err == ESP_OK) sanitize_name(); /* 先规整再上屏,避免首入页显示翻转 */
    if (err == ESP_OK) {
        mj_page_event_t e;
        memset(&e, 0, sizeof(e));
        e.type = MJ_EV_REFRESH;
        post_event(&e);
        err = mj_transfer_start(mj_transfer_cb, NULL);
    }
    if (err != ESP_OK) {
        demo_mahjong_stop(); /* 回滚本函数已创建的资源 */
        return err;
    }
    s_transfer_started = true;
    return ESP_OK;
}

bool demo_mahjong_busy(void) { return s_webconf_active; }

esp_err_t demo_mahjong_stop(void)
{
    /* 1) 页面任务优雅退出(应答握手,参照 demo_audio) */
    if (s_page_task && !s_page_done) {
        s_page_active = false;
        mj_page_event_t e;
        memset(&e, 0, sizeof(e));
        e.type = MJ_EV_QUIT;
        post_event(&e);
        if (!s_page_stopped ||
            xSemaphoreTake(s_page_stopped, pdMS_TO_TICKS(MJ_STOP_TIMEOUT_MS)) != pdTRUE) {
            ESP_LOGE(MJ_TAG, "页面任务退出握手超时;句柄保留,可重试 stop");
            return ESP_ERR_TIMEOUT;
        }
        s_page_done = true;
    }
    if (s_page_task) {
        vTaskDelete(s_page_task);
        s_page_task = NULL;
    }
    if (s_page_stopped) {
        vSemaphoreDelete(s_page_stopped);
        s_page_stopped = NULL;
    }
    s_page_done = false;
    s_page_active = false;

    /* 2) 持短锁:停尽全部 lv_timer、关弹窗(此后无人可达 UI) */
    if (bsp_lvgl_lock(MJ_UI_LOCK_MS)) {
        timers_delete_all();
        popup_close();
        bsp_lvgl_unlock();
    }

    /* 2a) 设置配网会话若仍活跃(异常路径直达 stop):先拆 AP/httpd/DNS。
     * 内部有 DNS 任务应答等待,与步骤 3 同属慢操作,不得持 LVGL 锁。 */
    if (s_webconf_active) {
        mj_webconf_stop();
        s_webconf_active = false;
    }

    /* 3) 传输停止(内部有握手,不持 LVGL 锁)。必须先于队列删除:
     * T4 worker 回调是队列的生产者,其静默前删队列会有 use-after-free;
     * 超时重试期间队列保持存活,重发事件仍安全入队。 */
    if (s_transfer_started) {
        esp_err_t err = mj_transfer_stop();
        if (err != ESP_OK) return err; /* ESP_ERR_TIMEOUT 可重试 */
        s_transfer_started = false;
    }

    /* 4) 最后删除事件队列:key 生产者与本函数同为 input 任务天然互斥,
     * transfer 生产者已在步骤 3 应答退出,此后删除无竞态。 */
    if (s_queue) {
        vQueueDelete(s_queue);
        s_queue = NULL;
    }
    return ESP_OK;
}

void demo_mahjong_key(bsp_btn_t btn, bsp_btn_ev_t ev)
{
    /* 仅入队,处理在页面任务;长按由 main 统一拦截返回菜单 */
    if (ev != BSP_BTN_CLICK) return;
    mj_page_event_t e;
    memset(&e, 0, sizeof(e));
    e.type = MJ_EV_KEY;
    e.btn = btn;
    e.bev = ev;
    post_event(&e);
}
