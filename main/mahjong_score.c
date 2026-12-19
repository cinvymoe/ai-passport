/* Mahjong point engine (Japanese riichi scoring), task T1 of change
 * mahjong-scorer. Pure C11: only <stdint.h>/<stdbool.h> plus <stddef.h>;
 * no ESP-IDF or LVGL dependencies, host-testable.
 *
 * Rules (authoritative: changes/mahjong-scorer/tasks.md T1):
 *   base points  b = min(fu << (han + 2), 2000)   [64-bit safe]
 *   han >= 5: fixed tiers instead of b:
 *       child ron total  {5:8000, 6-7:12000, 8-9:16000, 10-11:18000, >=12:32000}
 *       dealer ron total {12000, 18000, 24000, 27000, 48000}
 *   ron   (han<5): dealer wins ? ceil100(b*6) : ceil100(b*4)
 *   tsumo (han<5): dealer wins ? ceil100(b*2)
 *                  : me dealer  ? ceil100(b*2) : ceil100(b)
 *   tsumo (han>=5): winner dealer ? ceil100(total/3)
 *                    : me dealer ? ceil100(total/2) : ceil100(total/4)
 *   ceil100(x) = ((x + 99) / 100) * 100
 */
#include "mahjong_score.h"

#include <stddef.h>

#define MJ_BASE_CAP 2000u

/* han>=5 tier totals, indexed by tier_index(): 5, 6-7, 8-9, 10-11, 12-13. */
static const int32_t MJ_TIER_CHILD[5]  = { 8000, 12000, 16000, 18000, 32000 };
static const int32_t MJ_TIER_DEALER[5] = { 12000, 18000, 24000, 27000, 48000 };

static uint64_t mj_ceil100(uint64_t x)
{
    return ((x + 99u) / 100u) * 100u;
}

static int mj_tier_index(uint8_t han)
{
    if (han <= 5u) {
        return 0; /* 5 */
    }
    if (han <= 7u) {
        return 1; /* 6-7 */
    }
    if (han <= 9u) {
        return 2; /* 8-9 */
    }
    if (han <= 11u) {
        return 3; /* 10-11 */
    }
    return 4; /* 12-13(12/13 同档,役满) */
}

static bool mj_win_valid(mj_win_t win)
{
    return win == MJ_WIN_RON || win == MJ_WIN_TSUMO;
}

bool mj_fu_valid(uint16_t fu, uint8_t han, mj_win_t win)
{
    if (han < 1u || han > 13u) {
        return false;
    }
    if (!mj_win_valid(win)) {
        return false;
    }
    if (han >= 5u) {
        return false; /* han>=5 时符整行隐藏,不可选 */
    }
    if (fu == 20u) {
        return win == MJ_WIN_TSUMO; /* 20 符仅自摸 */
    }
    if (fu == 25u) {
        return han >= 2u; /* 25 符仅 2..4 番 */
    }
    return fu >= 30u && fu <= 110u && (fu % 10u) == 0u;
}

bool mj_score_valid(const mj_score_input_t *in)
{
    if (in == NULL) {
        return false;
    }
    if (in->han < 1u || in->han > 13u) {
        return false;
    }
    if (!mj_win_valid(in->win)) {
        return false;
    }
    /* han>=5 时忽略 fu,不做符检查 */
    if (in->han < 5u && !mj_fu_valid(in->fu, in->han, in->win)) {
        return false;
    }
    return true;
}

int32_t mj_payment(const mj_score_input_t *in)
{
    if (!mj_score_valid(in)) {
        return -1;
    }

    if (in->han >= 5u) {
        int32_t total = in->winner_parent ? MJ_TIER_DEALER[mj_tier_index(in->han)]
                                          : MJ_TIER_CHILD[mj_tier_index(in->han)];
        if (in->win == MJ_WIN_RON) {
            return total;
        }
        if (in->winner_parent) {
            return (int32_t)mj_ceil100((uint64_t)total / 3u);
        }
        if (in->sender_parent) {
            return (int32_t)mj_ceil100((uint64_t)total / 2u);
        }
        return (int32_t)mj_ceil100((uint64_t)total / 4u);
    }

    /* 64 位防溢出:fu 最大 110,移位最多 15 位 */
    uint64_t b = (uint64_t)in->fu << (in->han + 2u);
    if (b > MJ_BASE_CAP) {
        b = MJ_BASE_CAP;
    }

    if (in->win == MJ_WIN_RON) {
        uint64_t total = b * (in->winner_parent ? 6u : 4u);
        return (int32_t)mj_ceil100(total);
    }
    if (in->winner_parent || in->sender_parent) {
        return (int32_t)mj_ceil100(b * 2u);
    }
    return (int32_t)mj_ceil100(b);
}
