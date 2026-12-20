#include "voice_ui.h"

#include <stdio.h>
#include <string.h>

#include "bsp_display.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "lvgl.h"

LV_FONT_DECLARE(voice_font_14);
LV_FONT_DECLARE(voice_font_16);
LV_FONT_DECLARE(voice_font_20);
LV_FONT_DECLARE(voice_font_28);

static const char *TAG = "voice_ui";

/*
 * Central inventory of every fixed on-screen string.
 * tools/gen_voice_fonts.sh extracts this block to build the font subset and
 * tools/check_voice_glyphs.py + the runtime check in voice_ui_init() verify
 * that every code point has a real glyph in all four generated fonts.
 */
// >>> VOICE_UI_TEXT_BEGIN
#define VOICE_TXT_APP_NAME          "橙小伴"
#define VOICE_TXT_APP_CAPTION       "AI PASSPORT"
#define VOICE_TXT_STATUS_BOOT       "正在启动…"
#define VOICE_TXT_STATUS_CONNECTING "正在连接…"
#define VOICE_TXT_STATUS_PROV       "等待配网"
#define VOICE_TXT_STATUS_ACTIVATE   "等待激活"
#define VOICE_TXT_STATUS_IDLE       "待机中"
#define VOICE_TXT_STATUS_LISTEN     "聆听中"
#define VOICE_TXT_STATUS_THINK      "思考中"
#define VOICE_TXT_STATUS_SPEAK      "正在回答"
#define VOICE_TXT_STATUS_ERROR      "发生错误"
#define VOICE_TXT_WAIT              "请稍候…"
#define VOICE_TXT_PROV_TITLE        "配网"
#define VOICE_TXT_PROV_HINT         "手机连接热点后选择 Wi-Fi"
#define VOICE_TXT_PROV_FAILED       "连接失败，请重新选择 Wi-Fi"
#define VOICE_TXT_PROV_SSID         "热点名称"
#define VOICE_TXT_PROV_PASS         "热点密码"
#define VOICE_TXT_PROV_URL          "配网网址"
#define VOICE_TXT_ACT_CAPTION       "激活码"
#define VOICE_TXT_ACT_REMAIN_PREFIX "剩余"
#define VOICE_TXT_ACT_REMAIN_SUFFIX "秒"
#define VOICE_TXT_ACT_WAIT          "等待激活完成…"
#define VOICE_TXT_IDLE_TITLE        "待机"
#define VOICE_TXT_IDLE_HINT         "按 OK 开始说话"
#define VOICE_TXT_LISTEN_TITLE      "聆听中"
#define VOICE_TXT_LISTEN_HINT       "按 OK 发送 · 音量键取消"
#define VOICE_TXT_CANCEL_TAB        "取消"
#define VOICE_TXT_CANCEL_TAB_KEY    "音量键"
#define VOICE_TXT_THINK_TITLE       "思考中…"
#define VOICE_TXT_SPEAK_TITLE       "正在回答…"
#define VOICE_TXT_SPEAK_HINT        "播放中"
#define VOICE_TXT_ERROR_TITLE       "出错了"
#define VOICE_TXT_ERROR_HINT        "按 OK 重试"
#define VOICE_TXT_ERROR_UNKNOWN     "未知错误"
#define VOICE_TXT_VOLUME            "音量"
#define VOICE_TXT_EMPTY_DASH        "-"
#define VOICE_TXT_ACT_EMPTY         "------"
#define VOICE_TXT_STATUS_BIND       "等待绑定"
#define VOICE_TXT_STATUS_BOUND      "已绑定"
#define VOICE_TXT_STATUS_UNREAD     "有留言"
#define VOICE_TXT_STATUS_RECORD     "正在录音"
#define VOICE_TXT_STATUS_PLAY       "正在播放"
#define VOICE_TXT_STATUS_SEND       "正在发送"
#define VOICE_TXT_STATUS_MSG_ERROR  "发送失败"
#define VOICE_TXT_BIND_CAPTION      "用家长端扫码绑定"
#define VOICE_TXT_BIND_HINT         "等待家长绑定…"
#define VOICE_TXT_BOUND_TITLE       "已绑定"
#define VOICE_TXT_BOUND_HINT        "家长可以发送留言了"
#define VOICE_TXT_PARENT_COUNT_UNIT "位家长"
#define VOICE_TXT_UNREAD_TITLE      "有留言"
#define VOICE_TXT_UNREAD_COUNT_UNIT "条未读"
#define VOICE_TXT_UNREAD_HINT       "按 OK 重听，长按 OK 回复"
#define VOICE_TXT_RECORD_TITLE      "正在录音…"
#define VOICE_TXT_RECORD_HINT       "松开 OK 发送，最长 15 秒"
#define VOICE_TXT_PLAY_TITLE        "正在播放留言"
#define VOICE_TXT_PLAY_HINT         "按 OK 重听"
#define VOICE_TXT_SEND_TITLE        "正在发送…"
#define VOICE_TXT_MSG_ERROR_TITLE   "发送失败"
#define VOICE_TXT_MSG_ERROR_HINT    "按 OK 重试，长按重新录音"
#define VOICE_TXT_MSG_ERROR_UNKNOWN "操作失败"
#define VOICE_TXT_ERR_UPLOAD        "发送失败，按 OK 重试"
#define VOICE_TXT_ERR_RECORD_START  "无法开始录音"
#define VOICE_TXT_ERR_RECORD_FAIL   "录音失败，请重试"
#define VOICE_TXT_ERR_AUDIO_NOT_READY "音频未就绪"
#define VOICE_TXT_ERR_TTS_NOT_READY "语音暂未就绪"
// <<< VOICE_UI_TEXT_END

static const char *const s_fixed_texts[] = {
    VOICE_TXT_APP_NAME,
    VOICE_TXT_APP_CAPTION,
    VOICE_TXT_STATUS_BOOT,
    VOICE_TXT_STATUS_CONNECTING,
    VOICE_TXT_STATUS_PROV,
    VOICE_TXT_STATUS_ACTIVATE,
    VOICE_TXT_STATUS_IDLE,
    VOICE_TXT_STATUS_LISTEN,
    VOICE_TXT_STATUS_THINK,
    VOICE_TXT_STATUS_SPEAK,
    VOICE_TXT_STATUS_ERROR,
    VOICE_TXT_WAIT,
    VOICE_TXT_PROV_TITLE,
    VOICE_TXT_PROV_HINT,
    VOICE_TXT_PROV_FAILED,
    VOICE_TXT_PROV_SSID,
    VOICE_TXT_PROV_PASS,
    VOICE_TXT_PROV_URL,
    VOICE_TXT_ACT_CAPTION,
    VOICE_TXT_ACT_REMAIN_PREFIX,
    VOICE_TXT_ACT_REMAIN_SUFFIX,
    VOICE_TXT_ACT_WAIT,
    VOICE_TXT_IDLE_TITLE,
    VOICE_TXT_IDLE_HINT,
    VOICE_TXT_LISTEN_TITLE,
    VOICE_TXT_LISTEN_HINT,
    VOICE_TXT_CANCEL_TAB,
    VOICE_TXT_CANCEL_TAB_KEY,
    VOICE_TXT_THINK_TITLE,
    VOICE_TXT_SPEAK_TITLE,
    VOICE_TXT_SPEAK_HINT,
    VOICE_TXT_ERROR_TITLE,
    VOICE_TXT_ERROR_HINT,
    VOICE_TXT_ERROR_UNKNOWN,
    VOICE_TXT_VOLUME,
    VOICE_TXT_EMPTY_DASH,
    VOICE_TXT_ACT_EMPTY,
    VOICE_TXT_STATUS_BIND,
    VOICE_TXT_STATUS_BOUND,
    VOICE_TXT_STATUS_UNREAD,
    VOICE_TXT_STATUS_RECORD,
    VOICE_TXT_STATUS_PLAY,
    VOICE_TXT_STATUS_SEND,
    VOICE_TXT_STATUS_MSG_ERROR,
    VOICE_TXT_BIND_CAPTION,
    VOICE_TXT_BIND_HINT,
    VOICE_TXT_BOUND_TITLE,
    VOICE_TXT_BOUND_HINT,
    VOICE_TXT_PARENT_COUNT_UNIT,
    VOICE_TXT_UNREAD_TITLE,
    VOICE_TXT_UNREAD_COUNT_UNIT,
    VOICE_TXT_UNREAD_HINT,
    VOICE_TXT_RECORD_TITLE,
    VOICE_TXT_RECORD_HINT,
    VOICE_TXT_PLAY_TITLE,
    VOICE_TXT_PLAY_HINT,
    VOICE_TXT_SEND_TITLE,
    VOICE_TXT_MSG_ERROR_TITLE,
    VOICE_TXT_MSG_ERROR_HINT,
    VOICE_TXT_MSG_ERROR_UNKNOWN,
    VOICE_TXT_ERR_UPLOAD,
    VOICE_TXT_ERR_RECORD_START,
    VOICE_TXT_ERR_RECORD_FAIL,
    VOICE_TXT_ERR_AUDIO_NOT_READY,
    VOICE_TXT_ERR_TTS_NOT_READY,
};

/* Original palette: deep navy canvas, cyan voice accent, amber attention. */
enum {
    UI_COLOR_BG = 0x0B1220,
    UI_COLOR_CARD = 0x141E33,
    UI_COLOR_CARD_EDGE = 0x24314A,
    UI_COLOR_TEXT = 0xF2F6FC,
    UI_COLOR_MUTED = 0x8FA3BF,
    UI_COLOR_CYAN = 0x3DD6D0,
    UI_COLOR_AMBER = 0xFFB454,
    UI_COLOR_GREEN = 0x5BE49B,
    UI_COLOR_RED = 0xFF6B6B,
    UI_COLOR_TRACK = 0x1B2940,
    UI_COLOR_BATT_UNKNOWN = 0x3A4A66,
};

#define UI_CONTENT_X 20
#define UI_CONTENT_Y 62
#define UI_CONTENT_W 200
#define UI_CONTENT_H 212

#define UI_VOLUME_TRACK_W 132
#define UI_VOLUME_TRACK_X 58
#define UI_BATTERY_FILL_MAX_W 16
#define UI_ANIM_PERIOD_MS 200

static lv_obj_t *s_root;
static lv_obj_t *s_status_dot;
static lv_obj_t *s_status_label;
static lv_obj_t *s_batt_pct;
static lv_obj_t *s_batt_body;
static lv_obj_t *s_batt_nub;
static lv_obj_t *s_batt_fill;
static lv_obj_t *s_vol_fill;
static lv_obj_t *s_vol_value;

static lv_obj_t *s_page_boot;
static lv_obj_t *s_page_prov;
static lv_obj_t *s_page_act;
static lv_obj_t *s_page_idle;
static lv_obj_t *s_page_listen;
static lv_obj_t *s_page_think;
static lv_obj_t *s_page_speak;
static lv_obj_t *s_page_error;
static lv_obj_t *s_listen_cancel_tab;
static lv_obj_t *s_page_bind;
static lv_obj_t *s_page_bound;
static lv_obj_t *s_page_unread;
static lv_obj_t *s_page_recording;
static lv_obj_t *s_page_playing;
static lv_obj_t *s_page_sending;
static lv_obj_t *s_page_msg_error;

static lv_obj_t *s_boot_bar;
static lv_obj_t *s_boot_status;
static lv_obj_t *s_boot_detail;
static lv_obj_t *s_prov_hint;
static lv_obj_t *s_prov_ssid;
static lv_obj_t *s_prov_pass_caption;
static lv_obj_t *s_prov_pass;
static lv_obj_t *s_prov_url_caption;
static lv_obj_t *s_prov_url;
static lv_obj_t *s_act_hint;
static lv_obj_t *s_act_code;
static lv_obj_t *s_act_countdown;
static lv_obj_t *s_idle_detail;
static lv_obj_t *s_listen_ring;
static lv_obj_t *s_think_dots[3];
static lv_obj_t *s_speak_ring;
static lv_obj_t *s_error_detail;
static lv_obj_t *s_bind_qr;
static lv_obj_t *s_bind_code;
static lv_obj_t *s_bound_detail;
static lv_obj_t *s_unread_detail;
static lv_obj_t *s_recording_ring;
static lv_obj_t *s_playing_ring;
static lv_obj_t *s_sending_ring;
static lv_obj_t *s_msg_error_detail;

static lv_timer_t *s_anim_timer;
static bool s_anim_running;
static uint32_t s_anim_phase;
static bool s_initialized;
static voice_ui_screen_t s_current_screen;
static voice_ui_screen_t s_regular_page_screen;
static voice_ui_screen_t s_message_page_screen;
static uint32_t s_fixed_ui_heap_used;
static uint32_t s_active_page_heap_used;
static bool s_idle_heap_logged;
static int s_shown_battery = -2;
static int s_shown_volume = -1;
static int s_shown_wifi = -1;
static int s_prov_pass_shown = -1;
static char s_shown_qr_uri[48];

static bool font_has_glyph(const lv_font_t *font, uint32_t codepoint)
{
    if (font == NULL) return false;
    lv_font_glyph_dsc_t dsc;
    memset(&dsc, 0, sizeof(dsc));
    return lv_font_get_glyph_dsc(font, &dsc, codepoint, 0) && !dsc.is_placeholder;
}

/* Decode one UTF-8 code point from a NUL-terminated byte string. */
static uint32_t decode_utf8(const unsigned char *s, size_t *consumed)
{
    const unsigned char c = s[0];
    if (c < 0x80) {
        *consumed = 1;
        return c;
    }
    if ((c & 0xE0) == 0xC0 && (s[1] & 0xC0) == 0x80) {
        const uint32_t cp = ((uint32_t)(c & 0x1F) << 6) | (uint32_t)(s[1] & 0x3F);
        if (cp >= 0x80) {
            *consumed = 2;
            return cp;
        }
    } else if ((c & 0xF0) == 0xE0 && (s[1] & 0xC0) == 0x80 && (s[2] & 0xC0) == 0x80) {
        const uint32_t cp = ((uint32_t)(c & 0x0F) << 12) |
                            ((uint32_t)(s[1] & 0x3F) << 6) |
                            (uint32_t)(s[2] & 0x3F);
        if (cp >= 0x800 && !(cp >= 0xD800 && cp <= 0xDFFF)) {
            *consumed = 3;
            return cp;
        }
    } else if ((c & 0xF8) == 0xF0 && (s[1] & 0xC0) == 0x80 &&
               (s[2] & 0xC0) == 0x80 && (s[3] & 0xC0) == 0x80) {
        const uint32_t cp = ((uint32_t)(c & 0x07) << 18) |
                            ((uint32_t)(s[1] & 0x3F) << 12) |
                            ((uint32_t)(s[2] & 0x3F) << 6) |
                            (uint32_t)(s[3] & 0x3F);
        if (cp >= 0x10000 && cp <= 0x10FFFF) {
            *consumed = 4;
            return cp;
        }
    }
    *consumed = 1;
    return 0xFFFDu;
}

/*
 * Unsupported-character policy: every dynamic model string is scanned against
 * the font that renders it; any code point without a real glyph (or malformed
 * UTF-8) becomes '?'. Fixed copy is verified separately in voice_ui_init().
 */
static void sanitize_text(const lv_font_t *font, const char *src, char *dst, size_t dst_size)
{
    size_t out = 0;
    const unsigned char *p = (const unsigned char *)src;
    if (dst_size == 0) return;
    while (*p != '\0' && out + 1 < dst_size) {
        size_t len = 1;
        const uint32_t cp = decode_utf8(p, &len);
        if (cp == 0xFFFDu || !font_has_glyph(font, cp)) {
            dst[out++] = '?';
            p += len;
        } else if (out + len < dst_size) {
            memcpy(dst + out, p, len);
            out += len;
            p += len;
        } else {
            break;
        }
    }
    dst[out] = '\0';
}

static size_t bounded_len(const char *src, size_t max_len)
{
    size_t len = 0;
    while (len < max_len && src[len] != '\0') len++;
    return len;
}

/* Copy a fixed-size model field defensively, always NUL-terminating dst. */
static size_t copy_field(char *dst, size_t dst_size, const char *src, size_t src_size)
{
    size_t len = bounded_len(src, src_size);
    if (len >= dst_size) len = dst_size - 1;
    memcpy(dst, src, len);
    dst[len] = '\0';
    return len;
}

static bool check_fixed_glyphs(void)
{
    static const lv_font_t *const fonts[] = {
        &voice_font_14, &voice_font_16, &voice_font_20, &voice_font_28,
    };
    static const char *const names[] = {
        "voice_font_14", "voice_font_16", "voice_font_20", "voice_font_28",
    };
    bool all_ok = true;
    for (size_t fi = 0; fi < sizeof(fonts) / sizeof(fonts[0]); fi++) {
        const lv_font_t *font = fonts[fi];
        int missing = 0;
        for (uint32_t cp = 0x20; cp <= 0x7E; cp++) {
            if (!font_has_glyph(font, cp)) {
                if (missing < 8) {
                    ESP_LOGE(TAG, "%s missing ASCII U+%04lX", names[fi], (unsigned long)cp);
                }
                missing++;
            }
        }
        for (size_t i = 0; i < sizeof(s_fixed_texts) / sizeof(s_fixed_texts[0]); i++) {
            const unsigned char *p = (const unsigned char *)s_fixed_texts[i];
            while (*p != '\0') {
                size_t len = 1;
                const uint32_t cp = decode_utf8(p, &len);
                if (cp >= 0x80 && !font_has_glyph(font, cp)) {
                    if (missing < 8) {
                        ESP_LOGE(TAG, "%s missing fixed glyph U+%04lX", names[fi], (unsigned long)cp);
                    }
                    missing++;
                }
                p += len;
            }
        }
        if (missing == 0) {
            ESP_LOGI(TAG, "glyph check %s: PASS", names[fi]);
        } else {
            ESP_LOGE(TAG, "glyph check %s: FAIL (%d missing)", names[fi], missing);
            all_ok = false;
        }
    }
    return all_ok;
}

static lv_obj_t *create_box(lv_obj_t *parent, int x, int y, int w, int h,
                            uint32_t color, lv_opa_t opa, int radius)
{
    lv_obj_t *obj = lv_obj_create(parent);
    if (obj == NULL) return NULL;
    lv_obj_remove_style_all(obj);
    lv_obj_remove_flag(obj, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(obj, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_pos(obj, x, y);
    lv_obj_set_size(obj, w, h);
    lv_obj_set_style_bg_color(obj, lv_color_hex(color), 0);
    lv_obj_set_style_bg_opa(obj, opa, 0);
    lv_obj_set_style_border_width(obj, 0, 0);
    lv_obj_set_style_pad_all(obj, 0, 0);
    lv_obj_set_style_radius(obj, radius, 0);
    return obj;
}

static lv_obj_t *create_ring(lv_obj_t *parent, int x, int y, int w, int h,
                             uint32_t color, int width)
{
    lv_obj_t *ring = create_box(parent, x, y, w, h, UI_COLOR_BG, LV_OPA_TRANSP, LV_RADIUS_CIRCLE);
    if (ring == NULL) return NULL;
    lv_obj_set_style_border_width(ring, width, 0);
    lv_obj_set_style_border_color(ring, lv_color_hex(color), 0);
    return ring;
}

static lv_obj_t *create_label(lv_obj_t *parent, const lv_font_t *font, uint32_t color,
                              int x, int y, int w, int h, lv_text_align_t align,
                              lv_label_long_mode_t mode)
{
    lv_obj_t *label = lv_label_create(parent);
    if (label == NULL) return NULL;
    lv_obj_remove_style_all(label);
    lv_obj_remove_flag(label, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(label, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_pos(label, x, y);
    lv_obj_set_size(label, w, h);
    lv_label_set_long_mode(label, mode);
    lv_obj_set_style_text_font(label, font, 0);
    lv_obj_set_style_text_color(label, lv_color_hex(color), 0);
    lv_obj_set_style_text_opa(label, LV_OPA_COVER, 0);
    lv_obj_set_style_text_align(label, align, 0);
    lv_obj_set_style_bg_opa(label, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(label, 0, 0);
    lv_obj_set_style_pad_all(label, 0, 0);
    lv_label_set_text(label, "");
    return label;
}

static void set_text(lv_obj_t *label, const char *text)
{
    if (label == NULL || text == NULL) return;
    const char *current = lv_label_get_text(label);
    if (current != NULL && strcmp(current, text) == 0) return;
    lv_label_set_text(label, text);
}

static void set_hidden(lv_obj_t *obj, bool hidden)
{
    if (obj == NULL) return;
    if (hidden) {
        if (!lv_obj_has_flag(obj, LV_OBJ_FLAG_HIDDEN)) {
            lv_obj_add_flag(obj, LV_OBJ_FLAG_HIDDEN);
        }
    } else if (lv_obj_has_flag(obj, LV_OBJ_FLAG_HIDDEN)) {
        lv_obj_remove_flag(obj, LV_OBJ_FLAG_HIDDEN);
    }
}

static lv_obj_t *create_page(void)
{
    lv_obj_t *page = create_box(s_root, UI_CONTENT_X, UI_CONTENT_Y, UI_CONTENT_W,
                                UI_CONTENT_H, UI_COLOR_BG, LV_OPA_TRANSP, 0);
    if (page != NULL) set_hidden(page, true);
    return page;
}

static const char *default_status(voice_ui_screen_t screen)
{
    switch (screen) {
    case VOICE_UI_SCREEN_BOOT: return VOICE_TXT_STATUS_BOOT;
    case VOICE_UI_SCREEN_PROVISIONING: return VOICE_TXT_STATUS_PROV;
    case VOICE_UI_SCREEN_CONNECTING: return VOICE_TXT_STATUS_CONNECTING;
    case VOICE_UI_SCREEN_ACTIVATING: return VOICE_TXT_STATUS_ACTIVATE;
    case VOICE_UI_SCREEN_IDLE: return VOICE_TXT_STATUS_IDLE;
    case VOICE_UI_SCREEN_LISTENING: return VOICE_TXT_STATUS_LISTEN;
    case VOICE_UI_SCREEN_THINKING: return VOICE_TXT_STATUS_THINK;
    case VOICE_UI_SCREEN_SPEAKING: return VOICE_TXT_STATUS_SPEAK;
    case VOICE_UI_SCREEN_ERROR: return VOICE_TXT_STATUS_ERROR;
    case VOICE_UI_SCREEN_BIND: return VOICE_TXT_STATUS_BIND;
    case VOICE_UI_SCREEN_BOUND: return VOICE_TXT_STATUS_BOUND;
    case VOICE_UI_SCREEN_UNREAD: return VOICE_TXT_STATUS_UNREAD;
    case VOICE_UI_SCREEN_RECORDING: return VOICE_TXT_STATUS_RECORD;
    case VOICE_UI_SCREEN_PLAYING: return VOICE_TXT_STATUS_PLAY;
    case VOICE_UI_SCREEN_SENDING: return VOICE_TXT_STATUS_SEND;
    case VOICE_UI_SCREEN_MSG_ERROR: return VOICE_TXT_STATUS_MSG_ERROR;
    default: return VOICE_TXT_STATUS_BOOT;
    }
}

static lv_obj_t *page_for_screen(voice_ui_screen_t screen)
{
    switch (screen) {
    case VOICE_UI_SCREEN_BOOT:
    case VOICE_UI_SCREEN_CONNECTING: return s_page_boot;
    case VOICE_UI_SCREEN_PROVISIONING: return s_page_prov;
    case VOICE_UI_SCREEN_ACTIVATING: return s_page_act;
    case VOICE_UI_SCREEN_IDLE: return s_page_idle;
    case VOICE_UI_SCREEN_LISTENING: return s_page_listen;
    case VOICE_UI_SCREEN_THINKING: return s_page_think;
    case VOICE_UI_SCREEN_SPEAKING: return s_page_speak;
    case VOICE_UI_SCREEN_ERROR: return s_page_error;
    case VOICE_UI_SCREEN_BIND: return s_page_bind;
    case VOICE_UI_SCREEN_BOUND: return s_page_bound;
    case VOICE_UI_SCREEN_UNREAD: return s_page_unread;
    case VOICE_UI_SCREEN_RECORDING: return s_page_recording;
    case VOICE_UI_SCREEN_PLAYING: return s_page_playing;
    case VOICE_UI_SCREEN_SENDING: return s_page_sending;
    case VOICE_UI_SCREEN_MSG_ERROR: return s_page_msg_error;
    default: return s_page_boot;
    }
}

static bool screen_is_animated(voice_ui_screen_t screen)
{
    return screen == VOICE_UI_SCREEN_BOOT ||
           screen == VOICE_UI_SCREEN_CONNECTING ||
           screen == VOICE_UI_SCREEN_LISTENING ||
           screen == VOICE_UI_SCREEN_THINKING ||
           screen == VOICE_UI_SCREEN_SPEAKING ||
           screen == VOICE_UI_SCREEN_RECORDING ||
           screen == VOICE_UI_SCREEN_PLAYING ||
           screen == VOICE_UI_SCREEN_SENDING;
}

static bool screen_is_message(voice_ui_screen_t screen)
{
    switch (screen) {
    case VOICE_UI_SCREEN_BIND:
    case VOICE_UI_SCREEN_BOUND:
    case VOICE_UI_SCREEN_UNREAD:
    case VOICE_UI_SCREEN_RECORDING:
    case VOICE_UI_SCREEN_PLAYING:
    case VOICE_UI_SCREEN_SENDING:
    case VOICE_UI_SCREEN_MSG_ERROR:
        return true;
    default:
        return false;
    }
}

static const char *message_screen_name(voice_ui_screen_t screen)
{
    switch (screen) {
    case VOICE_UI_SCREEN_BIND: return "bind";
    case VOICE_UI_SCREEN_BOUND: return "bound";
    case VOICE_UI_SCREEN_UNREAD: return "unread";
    case VOICE_UI_SCREEN_RECORDING: return "recording";
    case VOICE_UI_SCREEN_PLAYING: return "playing";
    case VOICE_UI_SCREEN_SENDING: return "sending";
    case VOICE_UI_SCREEN_MSG_ERROR: return "msg_error";
    default: return "unknown";
    }
}

static bool screen_is_boot(voice_ui_screen_t screen)
{
    return screen == VOICE_UI_SCREEN_BOOT || screen == VOICE_UI_SCREEN_CONNECTING;
}

static const char *regular_screen_name(voice_ui_screen_t screen)
{
    switch (screen) {
    case VOICE_UI_SCREEN_BOOT:
    case VOICE_UI_SCREEN_CONNECTING: return "boot";
    case VOICE_UI_SCREEN_PROVISIONING: return "provisioning";
    case VOICE_UI_SCREEN_ACTIVATING: return "activating";
    case VOICE_UI_SCREEN_IDLE: return "idle";
    case VOICE_UI_SCREEN_LISTENING: return "listening";
    case VOICE_UI_SCREEN_THINKING: return "thinking";
    case VOICE_UI_SCREEN_SPEAKING: return "speaking";
    case VOICE_UI_SCREEN_ERROR: return "error";
    default: return "unknown";
    }
}

static void clear_ui_pointers(void)
{
    s_root = NULL;
    s_status_dot = NULL;
    s_status_label = NULL;
    s_batt_pct = NULL;
    s_batt_body = NULL;
    s_batt_nub = NULL;
    s_batt_fill = NULL;
    s_vol_fill = NULL;
    s_vol_value = NULL;
    s_page_boot = NULL;
    s_page_prov = NULL;
    s_page_act = NULL;
    s_page_idle = NULL;
    s_page_listen = NULL;
    s_page_think = NULL;
    s_page_speak = NULL;
    s_page_error = NULL;
    s_listen_cancel_tab = NULL;
    s_page_bind = NULL;
    s_page_bound = NULL;
    s_page_unread = NULL;
    s_page_recording = NULL;
    s_page_playing = NULL;
    s_page_sending = NULL;
    s_page_msg_error = NULL;
    s_boot_bar = NULL;
    s_boot_status = NULL;
    s_boot_detail = NULL;
    s_prov_hint = NULL;
    s_prov_ssid = NULL;
    s_prov_pass_caption = NULL;
    s_prov_pass = NULL;
    s_prov_url_caption = NULL;
    s_prov_url = NULL;
    s_act_hint = NULL;
    s_act_code = NULL;
    s_act_countdown = NULL;
    s_idle_detail = NULL;
    s_listen_ring = NULL;
    s_think_dots[0] = NULL;
    s_think_dots[1] = NULL;
    s_think_dots[2] = NULL;
    s_speak_ring = NULL;
    s_error_detail = NULL;
    s_bind_qr = NULL;
    s_bind_code = NULL;
    s_bound_detail = NULL;
    s_unread_detail = NULL;
    s_recording_ring = NULL;
    s_playing_ring = NULL;
    s_sending_ring = NULL;
    s_msg_error_detail = NULL;
    s_shown_qr_uri[0] = '\0';
    s_message_page_screen = (voice_ui_screen_t)-1;
    s_regular_page_screen = (voice_ui_screen_t)-1;
    s_fixed_ui_heap_used = 0;
    s_active_page_heap_used = 0;
    s_idle_heap_logged = false;
    s_anim_timer = NULL;
}

static void ui_anim_timer_cb(lv_timer_t *timer)
{
    (void)timer;
    s_anim_phase++;
    switch (s_current_screen) {
    case VOICE_UI_SCREEN_BOOT:
    case VOICE_UI_SCREEN_CONNECTING:
        if (s_boot_bar != NULL) {
            lv_bar_set_value(s_boot_bar, (int32_t)((s_anim_phase * 6u) % 100u), LV_ANIM_OFF);
        }
        break;
    case VOICE_UI_SCREEN_LISTENING:
        if (s_listen_ring != NULL) {
            lv_obj_set_style_border_opa(s_listen_ring,
                (s_anim_phase & 1u) ? LV_OPA_COVER : LV_OPA_60, 0);
        }
        break;
    case VOICE_UI_SCREEN_SPEAKING:
        if (s_speak_ring != NULL) {
            lv_obj_set_style_border_opa(s_speak_ring,
                (s_anim_phase & 1u) ? LV_OPA_COVER : LV_OPA_60, 0);
        }
        break;
    case VOICE_UI_SCREEN_RECORDING:
        if (s_recording_ring != NULL) {
            lv_obj_set_style_border_opa(s_recording_ring,
                (s_anim_phase & 1u) ? LV_OPA_COVER : LV_OPA_60, 0);
        }
        break;
    case VOICE_UI_SCREEN_PLAYING:
        if (s_playing_ring != NULL) {
            lv_obj_set_style_border_opa(s_playing_ring,
                (s_anim_phase & 1u) ? LV_OPA_COVER : LV_OPA_60, 0);
        }
        break;
    case VOICE_UI_SCREEN_SENDING:
        if (s_sending_ring != NULL) {
            lv_obj_set_style_border_opa(s_sending_ring,
                (s_anim_phase & 1u) ? LV_OPA_COVER : LV_OPA_60, 0);
        }
        break;
    case VOICE_UI_SCREEN_THINKING: {
        const uint32_t active = s_anim_phase % 3u;
        for (uint32_t i = 0; i < 3; i++) {
            if (s_think_dots[i] != NULL) {
                lv_obj_set_style_bg_color(s_think_dots[i],
                    lv_color_hex(i == active ? UI_COLOR_CYAN : UI_COLOR_TRACK), 0);
            }
        }
        break;
    }
    default:
        break;
    }
}

static void set_animation(bool enabled)
{
    if (s_anim_timer == NULL || s_anim_running == enabled) return;
    if (enabled) {
        lv_timer_resume(s_anim_timer);
    } else {
        lv_timer_pause(s_anim_timer);
    }
    s_anim_running = enabled;
}

static void update_wifi_dot(bool connected)
{
    const int value = connected ? 1 : 0;
    if (value == s_shown_wifi || s_status_dot == NULL) return;
    s_shown_wifi = value;
    lv_obj_set_style_bg_color(s_status_dot,
        lv_color_hex(connected ? UI_COLOR_GREEN : UI_COLOR_MUTED), 0);
}

static void update_battery(int battery_soc)
{
    int normalized;
    if (battery_soc < 0) normalized = -1;
    else if (battery_soc > 100) normalized = 100;
    else normalized = battery_soc;

    if (normalized == s_shown_battery) return;
    if (s_batt_pct == NULL || s_batt_body == NULL || s_batt_nub == NULL || s_batt_fill == NULL) return;
    s_shown_battery = normalized;

    if (normalized < 0) {
        set_hidden(s_batt_pct, true);
        set_hidden(s_batt_fill, true);
        lv_obj_set_style_border_color(s_batt_body, lv_color_hex(UI_COLOR_BATT_UNKNOWN), 0);
        lv_obj_set_style_bg_color(s_batt_nub, lv_color_hex(UI_COLOR_BATT_UNKNOWN), 0);
        return;
    }

    char pct[8];
    snprintf(pct, sizeof(pct), "%d%%", normalized);
    set_text(s_batt_pct, pct);
    set_hidden(s_batt_pct, false);
    lv_obj_set_style_border_color(s_batt_body, lv_color_hex(UI_COLOR_TEXT), 0);
    lv_obj_set_style_bg_color(s_batt_nub, lv_color_hex(UI_COLOR_TEXT), 0);

    if (normalized == 0) {
        set_hidden(s_batt_fill, true);
        return;
    }
    int fill_w = (normalized * UI_BATTERY_FILL_MAX_W + 99) / 100;
    if (fill_w < 1) fill_w = 1;
    if (fill_w > UI_BATTERY_FILL_MAX_W) fill_w = UI_BATTERY_FILL_MAX_W;
    lv_obj_set_width(s_batt_fill, fill_w);
    const uint32_t fill_color = normalized >= 50 ? UI_COLOR_GREEN
                              : (normalized >= 20 ? UI_COLOR_AMBER : UI_COLOR_RED);
    lv_obj_set_style_bg_color(s_batt_fill, lv_color_hex(fill_color), 0);
    set_hidden(s_batt_fill, false);
}

static void update_volume(uint8_t volume)
{
    const int value = volume > 100 ? 100 : (int)volume;
    if (value == s_shown_volume) return;
    if (s_vol_fill == NULL || s_vol_value == NULL) return;
    s_shown_volume = value;

    lv_obj_set_width(s_vol_fill, (value * UI_VOLUME_TRACK_W) / 100);
    set_hidden(s_vol_fill, value == 0);

    char text[8];
    snprintf(text, sizeof(text), "%u", (unsigned)value);
    set_text(s_vol_value, text);
}

static void create_header(void)
{
    lv_obj_t *title = create_label(s_root, &voice_font_20, UI_COLOR_TEXT, 20, 8, 126, 24,
                                   LV_TEXT_ALIGN_LEFT, LV_LABEL_LONG_MODE_DOTS);
    if (title != NULL) lv_label_set_text(title, VOICE_TXT_APP_NAME);

    s_status_dot = create_box(s_root, 20, 42, 6, 6, UI_COLOR_MUTED, LV_OPA_COVER, LV_RADIUS_CIRCLE);
    s_status_label = create_label(s_root, &voice_font_14, UI_COLOR_MUTED, 30, 37, 190, 17,
                                  LV_TEXT_ALIGN_LEFT, LV_LABEL_LONG_MODE_DOTS);

    lv_obj_t *divider = create_box(s_root, 20, 58, 200, 1, UI_COLOR_CARD_EDGE, LV_OPA_COVER, 0);
    (void)divider;

    s_batt_pct = create_label(s_root, &voice_font_14, UI_COLOR_TEXT, 150, 11, 42, 17,
                              LV_TEXT_ALIGN_RIGHT, LV_LABEL_LONG_MODE_DOTS);
    set_hidden(s_batt_pct, true);

    s_batt_body = create_box(s_root, 198, 17, 22, 11, UI_COLOR_BG, LV_OPA_TRANSP, 3);
    if (s_batt_body != NULL) {
        lv_obj_set_style_border_width(s_batt_body, 2, 0);
        lv_obj_set_style_border_color(s_batt_body, lv_color_hex(UI_COLOR_BATT_UNKNOWN), 0);
    }
    s_batt_nub = create_box(s_root, 220, 20, 3, 5, UI_COLOR_BATT_UNKNOWN, LV_OPA_COVER, 1);
    s_batt_fill = create_box(s_root, 201, 20, UI_BATTERY_FILL_MAX_W, 5, UI_COLOR_GREEN, LV_OPA_COVER, 1);
    set_hidden(s_batt_fill, true);
}

static void create_volume_bar(void)
{
    lv_obj_t *label = create_label(s_root, &voice_font_14, UI_COLOR_MUTED, 20, 282, 36, 17,
                                   LV_TEXT_ALIGN_LEFT, LV_LABEL_LONG_MODE_DOTS);
    if (label != NULL) lv_label_set_text(label, VOICE_TXT_VOLUME);

    lv_obj_t *track = create_box(s_root, UI_VOLUME_TRACK_X, 287, UI_VOLUME_TRACK_W, 8,
                                 UI_COLOR_TRACK, LV_OPA_COVER, 4);
    (void)track;
    s_vol_fill = create_box(s_root, UI_VOLUME_TRACK_X, 287, UI_VOLUME_TRACK_W, 8,
                            UI_COLOR_CYAN, LV_OPA_COVER, 4);
    set_hidden(s_vol_fill, true);
    s_vol_value = create_label(s_root, &voice_font_14, UI_COLOR_TEXT, 194, 282, 26, 17,
                               LV_TEXT_ALIGN_RIGHT, LV_LABEL_LONG_MODE_DOTS);
    set_text(s_vol_value, "0");
}

static void create_boot_page(void)
{
    s_page_boot = create_page();
    if (s_page_boot == NULL) return;

    lv_obj_t *ring = create_ring(s_page_boot, 60, 2, 80, 80, UI_COLOR_CYAN, 3);
    (void)ring;
    lv_obj_t *bar0 = create_box(s_page_boot, 82, 33, 8, 18, UI_COLOR_CYAN, LV_OPA_COVER, 4);
    lv_obj_t *bar1 = create_box(s_page_boot, 96, 24, 8, 36, UI_COLOR_CYAN, LV_OPA_COVER, 4);
    lv_obj_t *bar2 = create_box(s_page_boot, 110, 30, 8, 24, UI_COLOR_CYAN, LV_OPA_COVER, 4);
    (void)bar0;
    (void)bar1;
    (void)bar2;

    lv_obj_t *name = create_label(s_page_boot, &voice_font_28, UI_COLOR_TEXT, 0, 86, 200, 34,
                                  LV_TEXT_ALIGN_CENTER, LV_LABEL_LONG_MODE_DOTS);
    if (name != NULL) lv_label_set_text(name, VOICE_TXT_APP_NAME);
    lv_obj_t *caption = create_label(s_page_boot, &voice_font_14, UI_COLOR_MUTED, 0, 122, 200, 17,
                                     LV_TEXT_ALIGN_CENTER, LV_LABEL_LONG_MODE_DOTS);
    if (caption != NULL) {
        lv_obj_set_style_text_letter_space(caption, 2, 0);
        lv_label_set_text(caption, VOICE_TXT_APP_CAPTION);
    }

    s_boot_bar = lv_bar_create(s_page_boot);
    if (s_boot_bar != NULL) {
        lv_obj_remove_style_all(s_boot_bar);
        lv_obj_remove_flag(s_boot_bar, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_remove_flag(s_boot_bar, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_pos(s_boot_bar, 30, 150);
        lv_obj_set_size(s_boot_bar, 140, 6);
        lv_bar_set_range(s_boot_bar, 0, 100);
        lv_bar_set_value(s_boot_bar, 0, LV_ANIM_OFF);
        lv_obj_set_style_bg_color(s_boot_bar, lv_color_hex(UI_COLOR_TRACK), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(s_boot_bar, LV_OPA_COVER, LV_PART_MAIN);
        lv_obj_set_style_radius(s_boot_bar, 3, LV_PART_MAIN);
        lv_obj_set_style_bg_color(s_boot_bar, lv_color_hex(UI_COLOR_CYAN), LV_PART_INDICATOR);
        lv_obj_set_style_bg_opa(s_boot_bar, LV_OPA_COVER, LV_PART_INDICATOR);
        lv_obj_set_style_radius(s_boot_bar, 3, LV_PART_INDICATOR);
    }

    s_boot_status = create_label(s_page_boot, &voice_font_16, UI_COLOR_CYAN, 0, 164, 200, 20,
                                 LV_TEXT_ALIGN_CENTER, LV_LABEL_LONG_MODE_DOTS);
    s_boot_detail = create_label(s_page_boot, &voice_font_14, UI_COLOR_MUTED, 0, 186, 200, 17,
                                 LV_TEXT_ALIGN_CENTER, LV_LABEL_LONG_MODE_DOTS);
}

static void create_provisioning_page(void)
{
    s_page_prov = create_page();
    if (s_page_prov == NULL) return;

    lv_obj_t *title = create_label(s_page_prov, &voice_font_28, UI_COLOR_TEXT, 0, 0, 200, 34,
                                   LV_TEXT_ALIGN_CENTER, LV_LABEL_LONG_MODE_DOTS);
    if (title != NULL) lv_label_set_text(title, VOICE_TXT_PROV_TITLE);
    s_prov_hint = create_label(s_page_prov, &voice_font_14, UI_COLOR_MUTED, 0, 34, 200, 34,
                               LV_TEXT_ALIGN_CENTER, LV_LABEL_LONG_MODE_DOTS);
    if (s_prov_hint != NULL) lv_label_set_text(s_prov_hint, VOICE_TXT_PROV_HINT);

    lv_obj_t *card = create_box(s_page_prov, 0, 70, 200, 138, UI_COLOR_CARD, LV_OPA_COVER, 12);
    if (card == NULL) return;
    lv_obj_set_style_border_width(card, 1, 0);
    lv_obj_set_style_border_color(card, lv_color_hex(UI_COLOR_CARD_EDGE), 0);

    lv_obj_t *ssid_cap = create_label(card, &voice_font_14, UI_COLOR_MUTED, 8, 4, 184, 17,
                                      LV_TEXT_ALIGN_LEFT, LV_LABEL_LONG_MODE_DOTS);
    if (ssid_cap != NULL) lv_label_set_text(ssid_cap, VOICE_TXT_PROV_SSID);
    s_prov_ssid = create_label(card, &voice_font_16, UI_COLOR_TEXT, 8, 20, 184, 40,
                               LV_TEXT_ALIGN_LEFT, LV_LABEL_LONG_MODE_DOTS);
    s_prov_pass_caption = create_label(card, &voice_font_14, UI_COLOR_MUTED, 8, 60, 184, 17,
                                       LV_TEXT_ALIGN_LEFT, LV_LABEL_LONG_MODE_DOTS);
    if (s_prov_pass_caption != NULL) lv_label_set_text(s_prov_pass_caption, VOICE_TXT_PROV_PASS);
    s_prov_pass = create_label(card, &voice_font_16, UI_COLOR_TEXT, 8, 76, 184, 20,
                               LV_TEXT_ALIGN_LEFT, LV_LABEL_LONG_MODE_DOTS);
    s_prov_url_caption = create_label(card, &voice_font_14, UI_COLOR_MUTED, 8, 96, 184, 17,
                                      LV_TEXT_ALIGN_LEFT, LV_LABEL_LONG_MODE_DOTS);
    if (s_prov_url_caption != NULL) lv_label_set_text(s_prov_url_caption, VOICE_TXT_PROV_URL);
    s_prov_url = create_label(card, &voice_font_16, UI_COLOR_TEXT, 8, 112, 184, 20,
                              LV_TEXT_ALIGN_LEFT, LV_LABEL_LONG_MODE_DOTS);
}

static void create_activating_page(void)
{
    s_page_act = create_page();
    if (s_page_act == NULL) return;

    s_act_hint = create_label(s_page_act, &voice_font_16, UI_COLOR_AMBER, 0, 4, 200, 40,
                              LV_TEXT_ALIGN_CENTER, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_t *card = create_box(s_page_act, 10, 52, 180, 74, UI_COLOR_CARD, LV_OPA_COVER, 12);
    if (card != NULL) {
        lv_obj_set_style_border_width(card, 2, 0);
        lv_obj_set_style_border_color(card, lv_color_hex(UI_COLOR_AMBER), 0);
    }
    lv_obj_t *caption = create_label(card, &voice_font_14, UI_COLOR_MUTED, 8, 6, 164, 17,
                                     LV_TEXT_ALIGN_CENTER, LV_LABEL_LONG_MODE_DOTS);
    if (caption != NULL) lv_label_set_text(caption, VOICE_TXT_ACT_CAPTION);
    s_act_code = create_label(card, &voice_font_28, UI_COLOR_TEXT, 8, 26, 164, 34,
                              LV_TEXT_ALIGN_CENTER, LV_LABEL_LONG_MODE_DOTS);
    s_act_countdown = create_label(s_page_act, &voice_font_16, UI_COLOR_CYAN, 0, 134, 200, 20,
                                   LV_TEXT_ALIGN_CENTER, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_t *wait = create_label(s_page_act, &voice_font_14, UI_COLOR_MUTED, 0, 160, 200, 17,
                                  LV_TEXT_ALIGN_CENTER, LV_LABEL_LONG_MODE_DOTS);
    if (wait != NULL) lv_label_set_text(wait, VOICE_TXT_ACT_WAIT);
}

static void create_idle_page(void)
{
    s_page_idle = create_page();
    if (s_page_idle == NULL) return;

    lv_obj_t *ring = create_ring(s_page_idle, 54, 8, 92, 92, UI_COLOR_CYAN, 3);
    (void)ring;
    /* Geometric microphone: capsule, inner slot, stem, base. */
    lv_obj_t *capsule = create_box(s_page_idle, 90, 30, 20, 34, UI_COLOR_CYAN, LV_OPA_COVER, 10);
    lv_obj_t *slot = create_box(s_page_idle, 96, 35, 4, 14, UI_COLOR_BG, LV_OPA_COVER, 2);
    lv_obj_t *stem = create_box(s_page_idle, 98, 66, 4, 12, UI_COLOR_CYAN, LV_OPA_COVER, 2);
    lv_obj_t *base = create_box(s_page_idle, 88, 78, 24, 4, UI_COLOR_CYAN, LV_OPA_COVER, 2);
    (void)capsule;
    (void)slot;
    (void)stem;
    (void)base;

    lv_obj_t *title = create_label(s_page_idle, &voice_font_28, UI_COLOR_TEXT, 0, 112, 200, 34,
                                   LV_TEXT_ALIGN_CENTER, LV_LABEL_LONG_MODE_DOTS);
    if (title != NULL) lv_label_set_text(title, VOICE_TXT_IDLE_TITLE);
    lv_obj_t *hint = create_label(s_page_idle, &voice_font_16, UI_COLOR_MUTED, 0, 152, 200, 20,
                                  LV_TEXT_ALIGN_CENTER, LV_LABEL_LONG_MODE_DOTS);
    if (hint != NULL) lv_label_set_text(hint, VOICE_TXT_IDLE_HINT);
    s_idle_detail = create_label(s_page_idle, &voice_font_14, UI_COLOR_MUTED, 0, 180, 200, 17,
                                 LV_TEXT_ALIGN_CENTER, LV_LABEL_LONG_MODE_DOTS);
    set_hidden(s_idle_detail, true);
}

static void create_voice_page(lv_obj_t **page_out, lv_obj_t **ring_out, uint32_t color,
                              const char *title_text, uint32_t title_color,
                              const char *hint_text, uint32_t hint_color,
                              const lv_font_t *hint_font)
{
    lv_obj_t *page = create_page();
    *page_out = page;
    if (page == NULL) return;

    *ring_out = create_ring(page, 50, 12, 100, 100, color, 4);
    static const int heights[5] = {18, 34, 48, 34, 18};
    for (int i = 0; i < 5; i++) {
        const int x = 72 + i * 12;
        const int y = 62 - heights[i] / 2;
        lv_obj_t *bar = create_box(page, x, y, 8, heights[i], color, LV_OPA_COVER, 4);
        (void)bar;
    }
    lv_obj_t *title = create_label(page, &voice_font_28, title_color, 0, 122, 200, 34,
                                   LV_TEXT_ALIGN_CENTER, LV_LABEL_LONG_MODE_DOTS);
    if (title != NULL) lv_label_set_text(title, title_text);
    lv_obj_t *hint = create_label(page, hint_font, hint_color, 0, 162, 200, 20,
                                  LV_TEXT_ALIGN_CENTER, LV_LABEL_LONG_MODE_DOTS);
    if (hint != NULL) lv_label_set_text(hint, hint_text);
}

static void create_thinking_page(void)
{
    s_page_think = create_page();
    if (s_page_think == NULL) return;

    for (int i = 0; i < 3; i++) {
        s_think_dots[i] = create_box(s_page_think, 67 + i * 26, 64, 14, 14,
                                     i == 0 ? UI_COLOR_CYAN : UI_COLOR_TRACK,
                                     LV_OPA_COVER, LV_RADIUS_CIRCLE);
    }
    lv_obj_t *title = create_label(s_page_think, &voice_font_28, UI_COLOR_CYAN, 0, 100, 200, 34,
                                   LV_TEXT_ALIGN_CENTER, LV_LABEL_LONG_MODE_DOTS);
    if (title != NULL) lv_label_set_text(title, VOICE_TXT_THINK_TITLE);
    lv_obj_t *hint = create_label(s_page_think, &voice_font_14, UI_COLOR_MUTED, 0, 146, 200, 17,
                                  LV_TEXT_ALIGN_CENTER, LV_LABEL_LONG_MODE_DOTS);
    if (hint != NULL) lv_label_set_text(hint, VOICE_TXT_WAIT);
}

static void create_error_page(void)
{
    s_page_error = create_page();
    if (s_page_error == NULL) return;

    lv_obj_t *ring = create_ring(s_page_error, 66, 2, 68, 68, UI_COLOR_RED, 4);
    (void)ring;
    lv_obj_t *mark = create_label(s_page_error, &voice_font_28, UI_COLOR_RED, 66, 19, 68, 34,
                                  LV_TEXT_ALIGN_CENTER, LV_LABEL_LONG_MODE_DOTS);
    if (mark != NULL) lv_label_set_text(mark, "!");
    lv_obj_t *title = create_label(s_page_error, &voice_font_28, UI_COLOR_TEXT, 0, 76, 200, 34,
                                   LV_TEXT_ALIGN_CENTER, LV_LABEL_LONG_MODE_DOTS);
    if (title != NULL) lv_label_set_text(title, VOICE_TXT_ERROR_TITLE);
    s_error_detail = create_label(s_page_error, &voice_font_16, UI_COLOR_TEXT, 0, 116, 200, 60,
                                  LV_TEXT_ALIGN_CENTER, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_t *hint = create_label(s_page_error, &voice_font_16, UI_COLOR_AMBER, 0, 186, 200, 20,
                                  LV_TEXT_ALIGN_CENTER, LV_LABEL_LONG_MODE_DOTS);
    if (hint != NULL) lv_label_set_text(hint, VOICE_TXT_ERROR_HINT);
}

/*
 * Side tab aligned with the physical UP/DOWN volume rocker on the right edge
 * of the portrait screen.  Amber fill with a dark label keeps it readable at a
 * glance without covering the listening ring, title, or bottom hint.
 */
static void create_listen_cancel_tab(void)
{
    lv_obj_t *tab = create_box(s_root, 190, 142, 50, 78, UI_COLOR_AMBER,
                               LV_OPA_COVER, 14);
    if (tab == NULL) return;
    s_listen_cancel_tab = tab;

    /* Square off the right side so the tab sits flush against the screen edge. */
    lv_obj_t *flush = create_box(tab, 30, 0, 20, 78, UI_COLOR_AMBER, LV_OPA_COVER, 0);
    (void)flush;

    lv_obj_t *title = create_label(tab, &voice_font_20, UI_COLOR_BG, 0, 13, 50, 24,
                                   LV_TEXT_ALIGN_CENTER, LV_LABEL_LONG_MODE_DOTS);
    if (title != NULL) lv_label_set_text(title, VOICE_TXT_CANCEL_TAB);
    lv_obj_t *key = create_label(tab, &voice_font_14, UI_COLOR_BG, 0, 40, 50, 17,
                                 LV_TEXT_ALIGN_CENTER, LV_LABEL_LONG_MODE_DOTS);
    if (key != NULL) lv_label_set_text(key, VOICE_TXT_CANCEL_TAB_KEY);
    set_hidden(tab, true);
}

static void create_bind_page(void)
{
    s_page_bind = create_page();
    if (s_page_bind == NULL) return;

    lv_obj_t *caption = create_label(s_page_bind, &voice_font_14, UI_COLOR_MUTED, 0, 0, 200, 17,
                                     LV_TEXT_ALIGN_CENTER, LV_LABEL_LONG_MODE_DOTS);
    if (caption != NULL) lv_label_set_text(caption, VOICE_TXT_BIND_CAPTION);
    s_bind_qr = lv_qrcode_create(s_page_bind);
    if (s_bind_qr != NULL) {
        lv_obj_set_pos(s_bind_qr, 34, 20);
        lv_qrcode_set_size(s_bind_qr, 132);
        lv_qrcode_set_dark_color(s_bind_qr, lv_color_hex(0x000000));
        lv_qrcode_set_light_color(s_bind_qr, lv_color_hex(0xFFFFFF));
        lv_qrcode_set_quiet_zone(s_bind_qr, true);
        lv_obj_remove_flag(s_bind_qr, LV_OBJ_FLAG_CLICKABLE);
    }
    s_bind_code = create_label(s_page_bind, &voice_font_28, UI_COLOR_TEXT, 0, 154, 200, 34,
                               LV_TEXT_ALIGN_CENTER, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_t *hint = create_label(s_page_bind, &voice_font_14, UI_COLOR_MUTED, 0, 190, 200, 17,
                                  LV_TEXT_ALIGN_CENTER, LV_LABEL_LONG_MODE_DOTS);
    if (hint != NULL) lv_label_set_text(hint, VOICE_TXT_BIND_HINT);
}

static void create_bound_page(void)
{
    s_page_bound = create_page();
    if (s_page_bound == NULL) return;

    lv_obj_t *ring = create_ring(s_page_bound, 66, 2, 68, 68, UI_COLOR_GREEN, 4);
    (void)ring;
    lv_obj_t *title = create_label(s_page_bound, &voice_font_28, UI_COLOR_TEXT, 0, 76, 200, 34,
                                   LV_TEXT_ALIGN_CENTER, LV_LABEL_LONG_MODE_DOTS);
    if (title != NULL) lv_label_set_text(title, VOICE_TXT_BOUND_TITLE);
    s_bound_detail = create_label(s_page_bound, &voice_font_16, UI_COLOR_CYAN, 0, 120, 200, 20,
                                  LV_TEXT_ALIGN_CENTER, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_t *hint = create_label(s_page_bound, &voice_font_16, UI_COLOR_MUTED, 0, 176, 200, 20,
                                  LV_TEXT_ALIGN_CENTER, LV_LABEL_LONG_MODE_DOTS);
    if (hint != NULL) lv_label_set_text(hint, VOICE_TXT_BOUND_HINT);
}

static void create_unread_page(void)
{
    s_page_unread = create_page();
    if (s_page_unread == NULL) return;

    lv_obj_t *ring = create_ring(s_page_unread, 60, 4, 80, 80, UI_COLOR_AMBER, 4);
    (void)ring;
    lv_obj_t *title = create_label(s_page_unread, &voice_font_28, UI_COLOR_TEXT, 0, 92, 200, 34,
                                   LV_TEXT_ALIGN_CENTER, LV_LABEL_LONG_MODE_DOTS);
    if (title != NULL) lv_label_set_text(title, VOICE_TXT_UNREAD_TITLE);
    s_unread_detail = create_label(s_page_unread, &voice_font_20, UI_COLOR_CYAN, 0, 132, 200, 28,
                                   LV_TEXT_ALIGN_CENTER, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_t *hint = create_label(s_page_unread, &voice_font_14, UI_COLOR_MUTED, 0, 174, 200, 17,
                                  LV_TEXT_ALIGN_CENTER, LV_LABEL_LONG_MODE_DOTS);
    if (hint != NULL) lv_label_set_text(hint, VOICE_TXT_UNREAD_HINT);
}

static void create_msg_error_page(void)
{
    s_page_msg_error = create_page();
    if (s_page_msg_error == NULL) return;

    lv_obj_t *ring = create_ring(s_page_msg_error, 66, 2, 68, 68, UI_COLOR_RED, 4);
    (void)ring;
    lv_obj_t *mark = create_label(s_page_msg_error, &voice_font_28, UI_COLOR_RED, 66, 19, 68, 34,
                                  LV_TEXT_ALIGN_CENTER, LV_LABEL_LONG_MODE_DOTS);
    if (mark != NULL) lv_label_set_text(mark, "!");
    lv_obj_t *title = create_label(s_page_msg_error, &voice_font_28, UI_COLOR_TEXT, 0, 76, 200, 34,
                                   LV_TEXT_ALIGN_CENTER, LV_LABEL_LONG_MODE_DOTS);
    if (title != NULL) lv_label_set_text(title, VOICE_TXT_MSG_ERROR_TITLE);
    s_msg_error_detail = create_label(s_page_msg_error, &voice_font_16, UI_COLOR_TEXT,
                                      0, 116, 200, 50, LV_TEXT_ALIGN_CENTER,
                                      LV_LABEL_LONG_MODE_DOTS);
    lv_obj_t *hint = create_label(s_page_msg_error, &voice_font_16, UI_COLOR_AMBER, 0, 186, 200, 20,
                                  LV_TEXT_ALIGN_CENTER, LV_LABEL_LONG_MODE_DOTS);
    if (hint != NULL) lv_label_set_text(hint, VOICE_TXT_MSG_ERROR_HINT);
}

static void destroy_message_pages_locked(void)
{
    const voice_ui_screen_t created_screen = s_message_page_screen;
    bool existed = false;

    if (s_page_bind != NULL) {
        lv_obj_delete(s_page_bind);
        s_page_bind = NULL;
        existed = true;
    }
    if (s_page_bound != NULL) {
        lv_obj_delete(s_page_bound);
        s_page_bound = NULL;
        existed = true;
    }
    if (s_page_unread != NULL) {
        lv_obj_delete(s_page_unread);
        s_page_unread = NULL;
        existed = true;
    }
    if (s_page_recording != NULL) {
        lv_obj_delete(s_page_recording);
        s_page_recording = NULL;
        existed = true;
    }
    if (s_page_playing != NULL) {
        lv_obj_delete(s_page_playing);
        s_page_playing = NULL;
        existed = true;
    }
    if (s_page_sending != NULL) {
        lv_obj_delete(s_page_sending);
        s_page_sending = NULL;
        existed = true;
    }
    if (s_page_msg_error != NULL) {
        lv_obj_delete(s_page_msg_error);
        s_page_msg_error = NULL;
        existed = true;
    }

    s_bind_qr = NULL;
    s_bind_code = NULL;
    s_bound_detail = NULL;
    s_unread_detail = NULL;
    s_recording_ring = NULL;
    s_playing_ring = NULL;
    s_sending_ring = NULL;
    s_msg_error_detail = NULL;
    s_shown_qr_uri[0] = '\0';
    s_message_page_screen = (voice_ui_screen_t)-1;

    if (existed) {
        ESP_LOGI(TAG, "message page destroyed: %s free=%lu min=%lu largest=%lu",
                 message_screen_name(created_screen),
                 (unsigned long)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
                 (unsigned long)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
                 (unsigned long)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
    }
}

static bool create_message_page_locked(voice_ui_screen_t screen)
{
    const char *name = message_screen_name(screen);
    bool ok = false;

    s_message_page_screen = screen;
    switch (screen) {
    case VOICE_UI_SCREEN_BIND:
        create_bind_page();
        ok = s_page_bind != NULL && s_bind_qr != NULL && s_bind_code != NULL;
        break;
    case VOICE_UI_SCREEN_BOUND:
        create_bound_page();
        ok = s_page_bound != NULL && s_bound_detail != NULL;
        break;
    case VOICE_UI_SCREEN_UNREAD:
        create_unread_page();
        ok = s_page_unread != NULL && s_unread_detail != NULL;
        break;
    case VOICE_UI_SCREEN_RECORDING:
        create_voice_page(&s_page_recording, &s_recording_ring, UI_COLOR_RED,
                          VOICE_TXT_RECORD_TITLE, UI_COLOR_TEXT,
                          VOICE_TXT_RECORD_HINT, UI_COLOR_MUTED, &voice_font_16);
        ok = s_page_recording != NULL && s_recording_ring != NULL;
        break;
    case VOICE_UI_SCREEN_PLAYING:
        create_voice_page(&s_page_playing, &s_playing_ring, UI_COLOR_CYAN,
                          VOICE_TXT_PLAY_TITLE, UI_COLOR_CYAN,
                          VOICE_TXT_PLAY_HINT, UI_COLOR_MUTED, &voice_font_16);
        ok = s_page_playing != NULL && s_playing_ring != NULL;
        break;
    case VOICE_UI_SCREEN_SENDING:
        create_voice_page(&s_page_sending, &s_sending_ring, UI_COLOR_AMBER,
                          VOICE_TXT_SEND_TITLE, UI_COLOR_AMBER,
                          VOICE_TXT_WAIT, UI_COLOR_MUTED, &voice_font_16);
        ok = s_page_sending != NULL && s_sending_ring != NULL;
        break;
    case VOICE_UI_SCREEN_MSG_ERROR:
        create_msg_error_page();
        ok = s_page_msg_error != NULL && s_msg_error_detail != NULL;
        break;
    default:
        return false;
    }

    if (!ok) {
        ESP_LOGW(TAG, "message page allocation failed: %s", name);
        destroy_message_pages_locked();
        return false;
    }
    ESP_LOGI(TAG, "message page created: %s free=%lu min=%lu largest=%lu", name,
             (unsigned long)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
             (unsigned long)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
             (unsigned long)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
    return true;
}

static void destroy_regular_pages_locked(void)
{
    const voice_ui_screen_t created_screen = s_regular_page_screen;
    bool existed = false;

    if (s_listen_cancel_tab != NULL) {
        lv_obj_delete(s_listen_cancel_tab);
        s_listen_cancel_tab = NULL;
        existed = true;
    }
    if (s_page_boot != NULL) {
        lv_obj_delete(s_page_boot);
        s_page_boot = NULL;
        existed = true;
    }
    if (s_page_prov != NULL) {
        lv_obj_delete(s_page_prov);
        s_page_prov = NULL;
        existed = true;
    }
    if (s_page_act != NULL) {
        lv_obj_delete(s_page_act);
        s_page_act = NULL;
        existed = true;
    }
    if (s_page_idle != NULL) {
        lv_obj_delete(s_page_idle);
        s_page_idle = NULL;
        existed = true;
    }
    if (s_page_listen != NULL) {
        lv_obj_delete(s_page_listen);
        s_page_listen = NULL;
        existed = true;
    }
    if (s_page_think != NULL) {
        lv_obj_delete(s_page_think);
        s_page_think = NULL;
        existed = true;
    }
    if (s_page_speak != NULL) {
        lv_obj_delete(s_page_speak);
        s_page_speak = NULL;
        existed = true;
    }
    if (s_page_error != NULL) {
        lv_obj_delete(s_page_error);
        s_page_error = NULL;
        existed = true;
    }

    s_boot_bar = NULL;
    s_boot_status = NULL;
    s_boot_detail = NULL;
    s_prov_hint = NULL;
    s_prov_ssid = NULL;
    s_prov_pass_caption = NULL;
    s_prov_pass = NULL;
    s_prov_url_caption = NULL;
    s_prov_url = NULL;
    s_act_hint = NULL;
    s_act_code = NULL;
    s_act_countdown = NULL;
    s_idle_detail = NULL;
    s_listen_ring = NULL;
    s_think_dots[0] = NULL;
    s_think_dots[1] = NULL;
    s_think_dots[2] = NULL;
    s_speak_ring = NULL;
    s_error_detail = NULL;
    s_regular_page_screen = (voice_ui_screen_t)-1;
    s_active_page_heap_used = 0;

    if (existed) {
        ESP_LOGI(TAG, "state page destroyed: %s free=%lu min=%lu largest=%lu",
                 regular_screen_name(created_screen),
                 (unsigned long)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
                 (unsigned long)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
                 (unsigned long)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
    }
}

static bool regular_page_matches(voice_ui_screen_t screen)
{
    if (s_regular_page_screen == screen) {
        return page_for_screen(screen) != NULL;
    }
    return screen_is_boot(screen) && screen_is_boot(s_regular_page_screen) &&
           s_page_boot != NULL;
}

static bool regular_page_complete(voice_ui_screen_t screen)
{
    switch (screen) {
    case VOICE_UI_SCREEN_BOOT:
    case VOICE_UI_SCREEN_CONNECTING:
        return s_page_boot != NULL && s_boot_bar != NULL &&
               s_boot_status != NULL && s_boot_detail != NULL;
    case VOICE_UI_SCREEN_PROVISIONING:
        return s_page_prov != NULL && s_prov_hint != NULL && s_prov_ssid != NULL &&
               s_prov_pass_caption != NULL && s_prov_pass != NULL &&
               s_prov_url_caption != NULL && s_prov_url != NULL;
    case VOICE_UI_SCREEN_ACTIVATING:
        return s_page_act != NULL && s_act_hint != NULL && s_act_code != NULL &&
               s_act_countdown != NULL;
    case VOICE_UI_SCREEN_IDLE:
        return s_page_idle != NULL && s_idle_detail != NULL;
    case VOICE_UI_SCREEN_LISTENING:
        return s_page_listen != NULL && s_listen_ring != NULL &&
               s_listen_cancel_tab != NULL;
    case VOICE_UI_SCREEN_THINKING:
        return s_page_think != NULL && s_think_dots[0] != NULL &&
               s_think_dots[1] != NULL && s_think_dots[2] != NULL;
    case VOICE_UI_SCREEN_SPEAKING:
        return s_page_speak != NULL && s_speak_ring != NULL;
    case VOICE_UI_SCREEN_ERROR:
        return s_page_error != NULL && s_error_detail != NULL;
    default:
        return false;
    }
}

static void create_regular_page(voice_ui_screen_t screen)
{
    switch (screen) {
    case VOICE_UI_SCREEN_BOOT:
    case VOICE_UI_SCREEN_CONNECTING:
        create_boot_page();
        break;
    case VOICE_UI_SCREEN_PROVISIONING:
        create_provisioning_page();
        break;
    case VOICE_UI_SCREEN_ACTIVATING:
        create_activating_page();
        break;
    case VOICE_UI_SCREEN_IDLE:
        create_idle_page();
        break;
    case VOICE_UI_SCREEN_LISTENING:
        create_voice_page(&s_page_listen, &s_listen_ring, UI_COLOR_AMBER,
                          VOICE_TXT_LISTEN_TITLE, UI_COLOR_AMBER,
                          VOICE_TXT_LISTEN_HINT, UI_COLOR_TEXT, &voice_font_16);
        create_listen_cancel_tab();
        break;
    case VOICE_UI_SCREEN_THINKING:
        create_thinking_page();
        break;
    case VOICE_UI_SCREEN_SPEAKING:
        create_voice_page(&s_page_speak, &s_speak_ring, UI_COLOR_CYAN,
                          VOICE_TXT_SPEAK_TITLE, UI_COLOR_CYAN,
                          VOICE_TXT_SPEAK_HINT, UI_COLOR_MUTED, &voice_font_16);
        break;
    case VOICE_UI_SCREEN_ERROR:
        create_error_page();
        break;
    default:
        break;
    }
}

static bool prepare_regular_page_locked(voice_ui_screen_t screen)
{
    if (regular_page_matches(screen)) {
        return true;
    }
    destroy_regular_pages_locked();
    s_regular_page_screen = screen;
    const uint32_t heap_before = esp_get_free_heap_size();
    create_regular_page(screen);
    if (!regular_page_complete(screen)) {
        ESP_LOGW(TAG, "state page allocation failed: %s", regular_screen_name(screen));
        destroy_regular_pages_locked();
        return false;
    }
    lv_obj_t *page = page_for_screen(screen);
    const uint32_t heap_after = esp_get_free_heap_size();
    const int32_t heap_delta = (int32_t)heap_before - (int32_t)heap_after;
    s_active_page_heap_used = heap_delta > 0 ? (uint32_t)heap_delta : 0u;
    set_hidden(page, false);
    ESP_LOGI(TAG,
             "state page created: %s heap_delta=%ld free_before=%lu free_after=%lu min=%lu largest=%lu",
             regular_screen_name(screen),
             (long)heap_delta,
             (unsigned long)heap_before,
             (unsigned long)heap_after,
             (unsigned long)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
             (unsigned long)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
    return true;
}

static esp_err_t create_ui_locked(void)
{
    const uint32_t fixed_heap_before = esp_get_free_heap_size();
    lv_obj_t *root = lv_screen_active();
    if (root == NULL) return ESP_ERR_INVALID_STATE;

    clear_ui_pointers();
    lv_obj_clean(root);
    lv_obj_remove_style_all(root);
    lv_obj_remove_flag(root, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_color(root, lv_color_hex(UI_COLOR_BG), 0);
    lv_obj_set_style_bg_opa(root, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(root, 0, 0);
    lv_obj_set_style_pad_all(root, 0, 0);
    lv_obj_set_style_radius(root, 0, 0);
    s_root = root;

    create_header();
    create_volume_bar();

    if (s_status_label == NULL || s_status_dot == NULL ||
        s_batt_pct == NULL || s_batt_body == NULL || s_batt_nub == NULL || s_batt_fill == NULL ||
        s_vol_fill == NULL || s_vol_value == NULL) {
        ESP_LOGE(TAG, "UI object allocation failed");
        lv_obj_clean(root);
        clear_ui_pointers();
        return ESP_ERR_NO_MEM;
    }

    s_anim_timer = lv_timer_create(ui_anim_timer_cb, UI_ANIM_PERIOD_MS, NULL);
    if (s_anim_timer == NULL) {
        ESP_LOGE(TAG, "UI timer allocation failed");
        lv_obj_clean(root);
        clear_ui_pointers();
        return ESP_ERR_NO_MEM;
    }
    lv_timer_pause(s_anim_timer);
    s_anim_running = false;
    s_anim_phase = 0;
    s_current_screen = (voice_ui_screen_t)-1;
    s_regular_page_screen = (voice_ui_screen_t)-1;
    s_message_page_screen = (voice_ui_screen_t)-1;
    const uint32_t fixed_heap_after = esp_get_free_heap_size();
    s_fixed_ui_heap_used = fixed_heap_before > fixed_heap_after
                               ? fixed_heap_before - fixed_heap_after
                               : 0;
    s_active_page_heap_used = 0;
    s_idle_heap_logged = false;
    s_shown_battery = -2;
    s_shown_volume = -1;
    s_shown_wifi = -1;
    s_prov_pass_shown = -1;
    s_shown_qr_uri[0] = '\0';
    return ESP_OK;
}

static void apply_model_locked(const voice_ui_model_t *model)
{
    voice_ui_screen_t screen = model->screen;
    const int screen_id = (int)model->screen;
    if (screen_id < (int)VOICE_UI_SCREEN_BOOT || screen_id > (int)VOICE_UI_SCREEN_MSG_ERROR) {
        screen = VOICE_UI_SCREEN_BOOT;
    }

    char raw[97];
    char clean[104];

    if (screen != s_current_screen) {
        if (screen_is_message(screen)) {
            destroy_regular_pages_locked();
            destroy_message_pages_locked();
            if (!create_message_page_locked(screen)) {
                ESP_LOGW(TAG, "message page unavailable: %s; using idle",
                         message_screen_name(screen));
                screen = VOICE_UI_SCREEN_IDLE;
                destroy_message_pages_locked();
                if (!prepare_regular_page_locked(screen)) {
                    screen = VOICE_UI_SCREEN_BOOT;
                    (void)prepare_regular_page_locked(screen);
                }
            }
        } else {
            destroy_message_pages_locked();
            if (!prepare_regular_page_locked(screen)) {
                ESP_LOGW(TAG, "state page unavailable: %s; using idle",
                         regular_screen_name(screen));
                screen = VOICE_UI_SCREEN_IDLE;
                if (!prepare_regular_page_locked(screen)) {
                    screen = VOICE_UI_SCREEN_BOOT;
                    (void)prepare_regular_page_locked(screen);
                }
            }
        }
        s_current_screen = screen;
        s_anim_phase = 0;
        if (s_boot_bar != NULL) lv_bar_set_value(s_boot_bar, 0, LV_ANIM_OFF);
        if (s_listen_ring != NULL) lv_obj_set_style_border_opa(s_listen_ring, LV_OPA_COVER, 0);
        if (s_speak_ring != NULL) lv_obj_set_style_border_opa(s_speak_ring, LV_OPA_COVER, 0);
        if (s_recording_ring != NULL) lv_obj_set_style_border_opa(s_recording_ring, LV_OPA_COVER, 0);
        if (s_playing_ring != NULL) lv_obj_set_style_border_opa(s_playing_ring, LV_OPA_COVER, 0);
        if (s_sending_ring != NULL) lv_obj_set_style_border_opa(s_sending_ring, LV_OPA_COVER, 0);
        for (int i = 0; i < 3; i++) {
            if (s_think_dots[i] != NULL) {
                lv_obj_set_style_bg_color(s_think_dots[i],
                    lv_color_hex(i == 0 ? UI_COLOR_CYAN : UI_COLOR_TRACK), 0);
            }
        }
    }
    lv_obj_t *active_page = page_for_screen(screen);
    const bool page_ready = active_page != NULL;
    if (s_listen_cancel_tab != NULL) {
        set_hidden(s_listen_cancel_tab, screen != VOICE_UI_SCREEN_LISTENING);
    }

    copy_field(raw, sizeof(raw), model->status, sizeof(model->status));
    sanitize_text(&voice_font_14, raw, clean, sizeof(clean));
    set_text(s_status_label, clean[0] != '\0' ? clean : default_status(screen));
    update_wifi_dot(model->wifi_connected);
    update_battery(model->battery_soc);
    update_volume(model->volume);
    set_animation(page_ready && screen_is_animated(screen));

    if (page_ready && screen == VOICE_UI_SCREEN_IDLE && !s_idle_heap_logged) {
        s_idle_heap_logged = true;
        ESP_LOGI(TAG, "voice UI idle: heap used %lu (fixed %lu, page %lu), free=%lu min=%lu largest=%lu",
                 (unsigned long)(s_fixed_ui_heap_used + s_active_page_heap_used),
                 (unsigned long)s_fixed_ui_heap_used,
                 (unsigned long)s_active_page_heap_used,
                 (unsigned long)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
                 (unsigned long)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
                 (unsigned long)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
    }

    if (page_ready) switch (screen) {
    case VOICE_UI_SCREEN_BOOT:
    case VOICE_UI_SCREEN_CONNECTING:
        copy_field(raw, sizeof(raw), model->status, sizeof(model->status));
        sanitize_text(&voice_font_16, raw, clean, sizeof(clean));
        set_text(s_boot_status, clean[0] != '\0' ? clean : default_status(screen));
        copy_field(raw, sizeof(raw), model->detail, sizeof(model->detail));
        sanitize_text(&voice_font_14, raw, clean, sizeof(clean));
        set_text(s_boot_detail, clean[0] != '\0' ? clean : VOICE_TXT_WAIT);
        break;
    case VOICE_UI_SCREEN_PROVISIONING: {
        set_text(s_prov_hint, model->wifi_connect_failed ? VOICE_TXT_PROV_FAILED
                                                         : VOICE_TXT_PROV_HINT);
        if (s_prov_hint != NULL) {
            lv_obj_set_style_text_color(s_prov_hint,
                lv_color_hex(model->wifi_connect_failed ? UI_COLOR_RED : UI_COLOR_MUTED), 0);
        }

        copy_field(raw, sizeof(raw), model->ap_ssid, sizeof(model->ap_ssid));
        sanitize_text(&voice_font_16, raw, clean, sizeof(clean));
        set_text(s_prov_ssid, clean[0] != '\0' ? clean : VOICE_TXT_EMPTY_DASH);

        const bool has_pass = bounded_len(model->ap_password, sizeof(model->ap_password)) > 0;
        if ((int)has_pass != s_prov_pass_shown) {
            s_prov_pass_shown = has_pass ? 1 : 0;
            set_hidden(s_prov_pass_caption, !has_pass);
            set_hidden(s_prov_pass, !has_pass);
            lv_obj_set_pos(s_prov_url_caption, 8, has_pass ? 96 : 60);
            lv_obj_set_pos(s_prov_url, 8, has_pass ? 112 : 76);
        }
        if (has_pass) {
            copy_field(raw, sizeof(raw), model->ap_password, sizeof(model->ap_password));
            sanitize_text(&voice_font_16, raw, clean, sizeof(clean));
            set_text(s_prov_pass, clean);
        }

        copy_field(raw, sizeof(raw), model->ap_url, sizeof(model->ap_url));
        sanitize_text(&voice_font_16, raw, clean, sizeof(clean));
        set_text(s_prov_url, clean[0] != '\0' ? clean : VOICE_TXT_EMPTY_DASH);
        break;
    }
    case VOICE_UI_SCREEN_ACTIVATING: {
        copy_field(raw, sizeof(raw), model->activation_hint, sizeof(model->activation_hint));
        sanitize_text(&voice_font_16, raw, clean, sizeof(clean));
        set_text(s_act_hint, clean);
        set_hidden(s_act_hint, clean[0] == '\0');

        const bool short_code = bounded_len(model->activation_code, sizeof(model->activation_code)) <= 8;
        const lv_font_t *code_font = short_code ? &voice_font_28 : &voice_font_20;
        lv_obj_set_style_text_font(s_act_code, code_font, 0);
        copy_field(raw, sizeof(raw), model->activation_code, sizeof(model->activation_code));
        sanitize_text(code_font, raw, clean, sizeof(clean));
        set_text(s_act_code, clean[0] != '\0' ? clean : VOICE_TXT_ACT_EMPTY);

        if (model->activation_remaining_s > 0) {
            char countdown[48];
            snprintf(countdown, sizeof(countdown), "%s %lu %s",
                     VOICE_TXT_ACT_REMAIN_PREFIX,
                     (unsigned long)model->activation_remaining_s,
                     VOICE_TXT_ACT_REMAIN_SUFFIX);
            set_text(s_act_countdown, countdown);
            set_hidden(s_act_countdown, false);
        } else {
            set_hidden(s_act_countdown, true);
        }
        break;
    }
    case VOICE_UI_SCREEN_IDLE:
        copy_field(raw, sizeof(raw), model->detail, sizeof(model->detail));
        sanitize_text(&voice_font_14, raw, clean, sizeof(clean));
        set_text(s_idle_detail, clean);
        set_hidden(s_idle_detail, clean[0] == '\0');
        break;
    case VOICE_UI_SCREEN_LISTENING:
    case VOICE_UI_SCREEN_THINKING:
    case VOICE_UI_SCREEN_SPEAKING:
        break;
    case VOICE_UI_SCREEN_ERROR:
        copy_field(raw, sizeof(raw), model->detail, sizeof(model->detail));
        sanitize_text(&voice_font_16, raw, clean, sizeof(clean));
        set_text(s_error_detail, clean[0] != '\0' ? clean : VOICE_TXT_ERROR_UNKNOWN);
        break;
    case VOICE_UI_SCREEN_BIND: {
        copy_field(raw, sizeof(raw), model->bind_code, sizeof(model->bind_code));
        sanitize_text(&voice_font_28, raw, clean, sizeof(clean));
        set_text(s_bind_code, clean[0] != '\0' ? clean : VOICE_TXT_ACT_EMPTY);
        if (model->qr_uri[0] != '\0' && strcmp(s_shown_qr_uri, model->qr_uri) != 0) {
            (void)lv_qrcode_update(s_bind_qr, model->qr_uri, (uint32_t)strlen(model->qr_uri));
            strlcpy(s_shown_qr_uri, model->qr_uri, sizeof(s_shown_qr_uri));
        }
        break;
    }
    case VOICE_UI_SCREEN_BOUND: {
        char line[32];
        snprintf(line, sizeof(line), "%ld %s", (long)model->parent_count,
                 VOICE_TXT_PARENT_COUNT_UNIT);
        set_text(s_bound_detail, line);
        break;
    }
    case VOICE_UI_SCREEN_UNREAD: {
        char line[32];
        snprintf(line, sizeof(line), "%ld %s", (long)model->unread_count,
                 VOICE_TXT_UNREAD_COUNT_UNIT);
        set_text(s_unread_detail, line);
        break;
    }
    case VOICE_UI_SCREEN_RECORDING:
    case VOICE_UI_SCREEN_PLAYING:
    case VOICE_UI_SCREEN_SENDING:
        break;
    case VOICE_UI_SCREEN_MSG_ERROR:
        copy_field(raw, sizeof(raw), model->detail, sizeof(model->detail));
        sanitize_text(&voice_font_16, raw, clean, sizeof(clean));
        set_text(s_msg_error_detail, clean[0] != '\0' ? clean : VOICE_TXT_MSG_ERROR_UNKNOWN);
        break;
    default:
        break;
    }
}

esp_err_t voice_ui_init(void)
{
    if (s_initialized) return ESP_OK;
    const uint32_t heap_before = esp_get_free_heap_size();
    if (!bsp_lvgl_lock(pdMS_TO_TICKS(200))) {
        ESP_LOGE(TAG, "LVGL lock timeout during init");
        return ESP_ERR_TIMEOUT;
    }
    if (s_initialized) {
        bsp_lvgl_unlock();
        return ESP_OK;
    }
    const esp_err_t err = create_ui_locked();
    if (err == ESP_OK) {
        const bool glyph_ok = check_fixed_glyphs();
        voice_ui_model_t boot = {0};
        boot.screen = VOICE_UI_SCREEN_BOOT;
        boot.battery_soc = -1;
        boot.volume = 0;
        apply_model_locked(&boot);
        s_initialized = true;
        const uint32_t heap_after = esp_get_free_heap_size();
        ESP_LOGI(TAG, "voice UI ready: fixed glyphs %s, heap used %lu, free %lu min %lu largest %lu",
                 glyph_ok ? "PASS" : "FAIL",
                 (unsigned long)(heap_before > heap_after ? heap_before - heap_after : 0),
                 (unsigned long)heap_after,
                 (unsigned long)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
                 (unsigned long)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
    }
    bsp_lvgl_unlock();
    return err;
}

void voice_ui_release_page(void)
{
    if (!s_initialized) return;
    if (!bsp_lvgl_lock(pdMS_TO_TICKS(200))) {
        ESP_LOGW(TAG, "LVGL lock timeout; page release skipped");
        return;
    }
    if (s_initialized) {
        set_animation(false);
        destroy_message_pages_locked();
        destroy_regular_pages_locked();
        s_current_screen = (voice_ui_screen_t)-1;
    }
    bsp_lvgl_unlock();
}

void voice_ui_apply(const voice_ui_model_t *model)
{
    if (model == NULL || !s_initialized) return;
    if (!bsp_lvgl_lock(pdMS_TO_TICKS(200))) {
        static TickType_t last_warn_tick;
        static bool warned;
        TickType_t now = xTaskGetTickCount();
        if (!warned || (now - last_warn_tick) >= pdMS_TO_TICKS(1000)) {
            warned = true;
            last_warn_tick = now;
            ESP_LOGW(TAG, "LVGL lock timeout; UI update skipped");
        }
        return;
    }
    if (s_initialized) {
        apply_model_locked(model);
    }
    bsp_lvgl_unlock();
}
