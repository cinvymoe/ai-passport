#pragma once

// Host-only LVGL incrementals + app font symbols for the mahjong page runtime
// test (T6b). demo_test_stubs.h already *declares* the core widget API; this
// header supplies the definitions demo_mahjong.c needs that no test TU
// implements yet, plus the style/focus surface the page added.
//
// Definitions are weak (same pattern as tests/demo_stubs/nvs.h) so a test TU
// may override individual ones. Include from at most one TU per test binary.

#include "demo_test_stubs.h"

/* ---- app fonts: real definitions live in assets/fonts on device ---- */
const lv_font_t app_font_20 __attribute__((weak)) = { 0 };
const lv_font_t app_font_40 __attribute__((weak)) = { 0 };
const lv_font_t app_font_cjk_20 __attribute__((weak)) = { 0 };

/* ---- T4/D4:glyph cmap 查询(真实 LVGL 签名;宿主默认无任何字形,
 * ---- 测试 TU 可经宏改名强定义接管为可控字形集) ---- */
typedef struct { int unused; } lv_font_glyph_dsc_t;
__attribute__((weak)) bool lv_font_get_glyph_dsc(const lv_font_t *font,
                                                 lv_font_glyph_dsc_t *dsc_out,
                                                 uint32_t letter,
                                                 uint32_t next_letter)
{
    (void)font; (void)dsc_out; (void)letter; (void)next_letter;
    return false;
}

/* ---- selectors / states / style props not covered by demo_test_stubs.h ---- */
#define LV_ALIGN_CENTER 3
#define LV_ALIGN_LEFT_MID 7
#define LV_TEXT_ALIGN_RIGHT 1
#define LV_STATE_FOCUSED 0x0008
#define LV_STYLE_BG_COLOR 1
#define LV_STYLE_BORDER_COLOR 2
#define LV_OBJ_FLAG_SCROLLABLE (1u << 0)

/* Real LVGL clears object flags; the host records nothing for flags. */
__attribute__((weak)) void lv_obj_clear_flag(lv_obj_t *obj, unsigned flag)
{
    (void)obj; (void)flag;
}

/* ---- style objects: parsed but otherwise ignored on the host ---- */
typedef unsigned short lv_style_prop_t;
typedef struct { int unused; } lv_style_t;
typedef struct { int unused; } lv_style_transition_dsc_t;

/* Real LVGL passes an animation path callback; the host has no animations. */
#define lv_anim_path_linear ((const void *)0)

__attribute__((weak)) void lv_style_init(lv_style_t *style) { (void)style; }
__attribute__((weak)) void lv_style_set_bg_color(lv_style_t *style, uint32_t color)
{
    (void)style; (void)color;
}
__attribute__((weak)) void lv_style_set_bg_opa(lv_style_t *style, int opa)
{
    (void)style; (void)opa;
}
__attribute__((weak)) void lv_style_set_border_color(lv_style_t *style, uint32_t color)
{
    (void)style; (void)color;
}
__attribute__((weak)) void lv_style_set_border_width(lv_style_t *style, int width)
{
    (void)style; (void)width;
}
__attribute__((weak)) void lv_style_set_radius(lv_style_t *style, int radius)
{
    (void)style; (void)radius;
}
__attribute__((weak)) void lv_style_set_text_color(lv_style_t *style, uint32_t color)
{
    (void)style; (void)color;
}
__attribute__((weak)) void lv_style_set_text_font(lv_style_t *style, const lv_font_t *font)
{
    (void)style; (void)font;
}
__attribute__((weak)) void lv_style_set_transition(lv_style_t *style,
    const lv_style_transition_dsc_t *dsc)
{
    (void)style; (void)dsc;
}
__attribute__((weak)) void lv_style_transition_dsc_init(lv_style_transition_dsc_t *dsc,
    const lv_style_prop_t *props, const void *path_cb, unsigned time,
    unsigned delay, void *user_data)
{
    (void)dsc; (void)props; (void)path_cb; (void)time; (void)delay; (void)user_data;
}

/* ---- object-level focus / style additions: no-ops ---- */
__attribute__((weak)) void lv_obj_add_state(lv_obj_t *object, int state)
{
    (void)object; (void)state;
}
__attribute__((weak)) void lv_obj_remove_state(lv_obj_t *object, int state)
{
    (void)object; (void)state;
}
__attribute__((weak)) void lv_obj_add_style(lv_obj_t *object, const lv_style_t *style,
                                            int selector)
{
    (void)object; (void)style; (void)selector;
}
__attribute__((weak)) void lv_obj_set_style_border_color(lv_obj_t *object, uint32_t color,
                                                         int selector)
{
    (void)object; (void)color; (void)selector;
}
__attribute__((weak)) void lv_obj_set_style_bg_opa(lv_obj_t *object, int opa, int selector)
{
    (void)object; (void)opa; (void)selector;
}
__attribute__((weak)) void lv_obj_set_style_opa(lv_obj_t *object, int opa, int selector)
{
    (void)object; (void)opa; (void)selector;
}

/* ---- core widget API: demo_test_stubs.h declares these, but no test runtime
 * ---- defines them yet (audio/wifi tests never build UI). Provide inert
 * ---- implementations; every object maps to one sentinel so NULL checks in
 * ---- the page code behave like live handles. ---- */
static lv_obj_t test_lv_sentinel_object;
static lv_timer_t test_lv_sentinel_timer;

__attribute__((weak)) uint32_t lv_color_hex(uint32_t color) { return color; }
__attribute__((weak)) lv_obj_t *lv_obj_create(lv_obj_t *parent)
{
    (void)parent;
    return &test_lv_sentinel_object;
}
__attribute__((weak)) lv_obj_t *lv_label_create(lv_obj_t *parent)
{
    (void)parent;
    return &test_lv_sentinel_object;
}
__attribute__((weak)) void lv_obj_set_size(lv_obj_t *object, int width, int height)
{
    (void)object; (void)width; (void)height;
}
__attribute__((weak)) void lv_obj_set_width(lv_obj_t *object, int width)
{
    (void)object; (void)width;
}
__attribute__((weak)) void lv_obj_set_style_radius(lv_obj_t *object, int radius, int selector)
{
    (void)object; (void)radius; (void)selector;
}
__attribute__((weak)) void lv_obj_set_style_bg_color(lv_obj_t *object, uint32_t color,
                                                     int selector)
{
    (void)object; (void)color; (void)selector;
}
__attribute__((weak)) void lv_obj_set_style_border_width(lv_obj_t *object, int width,
                                                         int selector)
{
    (void)object; (void)width; (void)selector;
}
__attribute__((weak)) void lv_obj_set_style_text_color(lv_obj_t *object, uint32_t color,
                                                       int selector)
{
    (void)object; (void)color; (void)selector;
}
__attribute__((weak)) void lv_obj_set_style_text_align(lv_obj_t *object, int align,
                                                       int selector)
{
    (void)object; (void)align; (void)selector;
}
__attribute__((weak)) void lv_obj_set_style_text_font(lv_obj_t *object,
                                                      const lv_font_t *font, int selector)
{
    (void)object; (void)font; (void)selector;
}
__attribute__((weak)) void lv_obj_center(lv_obj_t *object) { (void)object; }
__attribute__((weak)) void lv_obj_align(lv_obj_t *object, int align, int x, int y)
{
    (void)object; (void)align; (void)x; (void)y;
}
__attribute__((weak)) void lv_obj_delete(lv_obj_t *object) { (void)object; }
__attribute__((weak)) void lv_screen_load(lv_obj_t *screen) { (void)screen; }
__attribute__((weak)) lv_timer_t *lv_timer_create(void (*callback)(lv_timer_t *),
                                                  unsigned period, void *data)
{
    (void)callback; (void)period; (void)data;
    return &test_lv_sentinel_timer;
}
__attribute__((weak)) void lv_timer_delete(lv_timer_t *timer) { (void)timer; }

/* ---- 视觉稿 2026-10(给分流程)新增图元面:lv_line 线段、裸容器 pad 清零、
 * ---- 行隐藏 flag。宿主一律惰性记录,不参与断言。 ---- */
#define LV_OBJ_FLAG_HIDDEN (1u << 0)   /* 与本仓 LVGL 9.5 位定义一致 */
#define LV_OPA_TRANSP 0

typedef struct { int32_t x; int32_t y; } lv_point_precise_t;

__attribute__((weak)) lv_obj_t *lv_line_create(lv_obj_t *parent)
{
    (void)parent;
    return &test_lv_sentinel_object;
}
__attribute__((weak)) void lv_line_set_points(lv_obj_t *obj,
                                              const lv_point_precise_t points[],
                                              uint32_t num)
{
    (void)obj; (void)points; (void)num;
}
__attribute__((weak)) void lv_obj_set_style_line_color(lv_obj_t *object, uint32_t color,
                                                       int selector)
{
    (void)object; (void)color; (void)selector;
}
__attribute__((weak)) void lv_obj_set_style_line_width(lv_obj_t *object, int width,
                                                       int selector)
{
    (void)object; (void)width; (void)selector;
}
__attribute__((weak)) void lv_obj_set_style_line_rounded(lv_obj_t *object, int rounded,
                                                         int selector)
{
    (void)object; (void)rounded; (void)selector;
}
__attribute__((weak)) void lv_obj_set_style_pad_all(lv_obj_t *object, int pad,
                                                    int selector)
{
    (void)object; (void)pad; (void)selector;
}
__attribute__((weak)) void lv_obj_add_flag(lv_obj_t *obj, unsigned flag)
{
    (void)obj; (void)flag;
}
