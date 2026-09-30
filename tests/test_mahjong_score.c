/* Host test for the mahjong scoring engine (change mahjong-scorer, task T1).
 *
 * Pure C11, no ESP-IDF/LVGL. Table-driven: every vector from
 * changes/mahjong-scorer/tasks.md (T1) plus illegal-combination and
 * extra boundary cases.
 *
 * Build & run:
 *   cc -std=c11 -Wall -Wextra -Werror -Imain \
 *       tests/test_mahjong_score.c main/mahjong_score.c -o test_mahjong_score
 *   ./test_mahjong_score
 */
#include <stdio.h>

#include "mahjong_score.h"

typedef struct {
    const char *name;
    uint8_t     han;
    uint16_t    fu;
    mj_win_t    win;
    bool        winner_parent;
    bool        sender_parent;
    int32_t     expect; /* 应付点数;-1 表示非法组合(mj_payment 与 mj_score_valid 同时断言) */
} pay_vector_t;

static const pay_vector_t PAY_VECTORS[] = {
    /* ---- tasks.md T1 向量表(25 行) ---- */
    {"1han 30fu ron child",            1,  30, MJ_WIN_RON,   false, false,  1000},
    {"1han 30fu ron dealer",           1,  30, MJ_WIN_RON,   true,  false,  1500},
    {"1han 30fu tsumo child/child",    1,  30, MJ_WIN_TSUMO, false, false,   300},
    {"1han 30fu tsumo child/dealer",   1,  30, MJ_WIN_TSUMO, false, true,    500},
    {"2han 25fu ron child",            2,  25, MJ_WIN_RON,   false, false,  1600},
    {"2han 70fu ron child",            2,  70, MJ_WIN_RON,   false, false,  4500},
    {"3han 30fu tsumo dealer-winner",  3,  30, MJ_WIN_TSUMO, true,  false,  2000},
    {"3han 70fu ron child (mangan)",   3,  70, MJ_WIN_RON,   false, false,  8000},
    {"4han 30fu ron child",            4,  30, MJ_WIN_RON,   false, false,  7700},
    {"4han 30fu ron dealer",           4,  30, MJ_WIN_RON,   true,  false, 11600},
    {"4han 30fu tsumo dealer-winner",  4,  30, MJ_WIN_TSUMO, true,  false,  3900},
    {"4han 40fu ron child (mangan)",   4,  40, MJ_WIN_RON,   false, false,  8000},
    {"2han 20fu tsumo child/child",    2,  20, MJ_WIN_TSUMO, false, false,   400},
    {"5han tier ron child (fu ign.)",  5,  25, MJ_WIN_RON,   false, false,  8000},
    {"5han tier ron dealer",           5,  25, MJ_WIN_RON,   true,  false, 12000},
    {"5han tier tsumo dealer-winner",  5,  25, MJ_WIN_TSUMO, true,  false,  4000},
    {"5han tier tsumo me-dealer",      5,  25, MJ_WIN_TSUMO, false, true,   4000},
    {"5han tier tsumo child/child",    5,  25, MJ_WIN_TSUMO, false, false,  2000},
    {"6han tier ron child",            6,  30, MJ_WIN_RON,   false, false, 12000},
    {"6han tier tsumo child/child",    6,  30, MJ_WIN_TSUMO, false, false,  3000},
    {"6han tier tsumo dealer-winner",  6,  30, MJ_WIN_TSUMO, true,  false,  6000},
    {"8han tier ron dealer",           8,  30, MJ_WIN_RON,   true,  false, 24000},
    {"11han tier ron child",          11,  30, MJ_WIN_RON,   false, false, 18000},
    {"13han tier ron dealer",         13,   0, MJ_WIN_RON,   true,  false, 48000},
    {"1han 20fu ron -> illegal",       1,  20, MJ_WIN_RON,   false, false,    -1},
    /* ---- 追加用例 ---- */
    {"3han 25fu ron child",            3,  25, MJ_WIN_RON,   false, false,  3200},
    {"2han 110fu ron child",           2, 110, MJ_WIN_RON,   false, false,  7100},
    /* ---- 补充边界:han 12 与 13 同档 ---- */
    {"12han tier ron child (=13han)", 12,   0, MJ_WIN_RON,   false, false, 32000},
    /* ---- 补充非法组合 ---- */
    {"han 0 illegal",                  0,  30, MJ_WIN_RON,   false, false,    -1},
    {"han 14 illegal",                14,  30, MJ_WIN_RON,   false, false,    -1},
    {"fu 15 illegal",                  2,  15, MJ_WIN_RON,   false, false,    -1},
    {"fu 35 illegal",                  2,  35, MJ_WIN_RON,   false, false,    -1},
    {"fu 115 illegal",                 2, 115, MJ_WIN_RON,   false, false,    -1},
    {"25fu han 5 ron -> fu ignored",   5,  25, MJ_WIN_RON,   false, false,  8000},
    {"25fu han 1 illegal",             1,  25, MJ_WIN_RON,   false, false,    -1},
};

typedef struct {
    uint16_t fu;
    uint8_t  han;
    mj_win_t win;
    bool     expect;
} fu_vector_t;

static const fu_vector_t FU_VECTORS[] = {
    { 20,  1, MJ_WIN_TSUMO, true},
    { 20,  1, MJ_WIN_RON,   false}, /* 20 符仅自摸 */
    { 20,  4, MJ_WIN_TSUMO, true},
    { 20,  2, MJ_WIN_RON,   false},
    { 25,  1, MJ_WIN_RON,   false}, /* 25 符仅 2..4 番 */
    { 25,  2, MJ_WIN_RON,   true},
    { 25,  2, MJ_WIN_TSUMO, true},
    { 25,  4, MJ_WIN_RON,   true},
    { 25,  5, MJ_WIN_RON,   false}, /* han>=5 符行隐藏 */
    { 30,  1, MJ_WIN_RON,   true},
    { 30,  4, MJ_WIN_TSUMO, true},
    {110,  4, MJ_WIN_RON,   true},
    {110,  5, MJ_WIN_RON,   false},
    {120,  3, MJ_WIN_RON,   false}, /* 超 110 */
    { 35,  2, MJ_WIN_RON,   false}, /* 非 10 的倍数 */
    { 15,  2, MJ_WIN_TSUMO, false},
    {  0,  2, MJ_WIN_RON,   false},
    { 30,  0, MJ_WIN_RON,   false}, /* 番超界 */
    { 30, 14, MJ_WIN_RON,   false},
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

static void run_payment_vectors(void)
{
    for (size_t i = 0; i < sizeof(PAY_VECTORS) / sizeof(PAY_VECTORS[0]); i++) {
        const pay_vector_t *v = &PAY_VECTORS[i];
        mj_score_input_t in = {
            .han           = v->han,
            .fu            = v->fu,
            .win           = v->win,
            .winner_parent = v->winner_parent,
            .sender_parent = v->sender_parent,
        };
        int32_t got = mj_payment(&in);
        char msg[128];
        snprintf(msg, sizeof(msg), "%s: expect=%ld got=%ld",
                 v->name, (long)v->expect, (long)got);
        check(got == v->expect, msg);

        bool want_valid = (v->expect >= 0);
        snprintf(msg, sizeof(msg), "%s: mj_score_valid expect=%d", v->name,
                 want_valid ? 1 : 0);
        check(mj_score_valid(&in) == want_valid, msg);
    }
}

static void run_fu_vectors(void)
{
    for (size_t i = 0; i < sizeof(FU_VECTORS) / sizeof(FU_VECTORS[0]); i++) {
        const fu_vector_t *v = &FU_VECTORS[i];
        bool got = mj_fu_valid(v->fu, v->han, v->win);
        char msg[96];
        snprintf(msg, sizeof(msg), "fu_valid(fu=%u han=%u win=%d) expect=%d got=%d",
                 (unsigned)v->fu, (unsigned)v->han, (int)v->win,
                 v->expect ? 1 : 0, got ? 1 : 0);
        check(got == v->expect, msg);
    }
}

static void run_edge_cases(void)
{
    /* NULL 输入 */
    check(mj_payment(NULL) == -1, "mj_payment(NULL) == -1");
    check(!mj_score_valid(NULL), "mj_score_valid(NULL) == false");

    /* 非法 win 枚举值(防御性) */
    mj_score_input_t bad = {
        .han = 3, .fu = 30, .win = (mj_win_t)7,
        .winner_parent = false, .sender_parent = false,
    };
    check(mj_payment(&bad) == -1, "invalid win enum -> -1");
    check(!mj_score_valid(&bad), "invalid win enum -> !valid");

    /* han>=5 完全忽略 fu(含 fu=0):13 番亲荣和 = 48000 */
    mj_score_input_t ig = {
        .han = 13, .fu = 0, .win = MJ_WIN_RON,
        .winner_parent = true, .sender_parent = false,
    };
    check(mj_payment(&ig) == 48000, "han=13 fu=0 ignored -> 48000");
    check(mj_score_valid(&ig), "han=13 fu=0 ignored -> valid");
}

int main(void)
{
    run_payment_vectors();
    run_fu_vectors();
    run_edge_cases();

    printf("%d checks, %d failures\n", g_checks, g_failures);
    if (g_failures == 0) {
        printf("mahjong_score: ALL TESTS PASSED\n");
        return 0;
    }
    printf("mahjong_score: TESTS FAILED\n");
    return 1;
}
