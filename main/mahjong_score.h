#pragma once
#include <stdint.h>
#include <stdbool.h>

typedef enum { MJ_WIN_RON = 0, MJ_WIN_TSUMO = 1 } mj_win_t;

typedef struct {
    uint8_t  han;            /* 1..13;12/13 同档(役满) */
    uint16_t fu;             /* 20,25,30..110;han>=5 时忽略 */
    mj_win_t win;            /* 荣和 / 自摸 */
    bool winner_parent;      /* 赢家是亲家 */
    bool sender_parent;      /* 我方(付方)是亲家;仅自摸使用 */
} mj_score_input_t;

int32_t mj_payment(const mj_score_input_t *in);      /* 应付点数;非法返回 -1 */
bool mj_score_valid(const mj_score_input_t *in);
bool mj_fu_valid(uint16_t fu, uint8_t han, mj_win_t win); /* UI 可选性 */
