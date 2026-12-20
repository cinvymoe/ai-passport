#include "voice_prefix.h"

#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#define CHECK(cond)                                                           \
    do {                                                                      \
        if (!(cond)) {                                                        \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);   \
            return false;                                                     \
        }                                                                     \
    } while (0)

static bool test_default_aliases(void)
{
    CHECK(voice_prefix_match("橙小伴"));
    CHECK(voice_prefix_match("橙小伴给我讲故事"));
    CHECK(voice_prefix_match("  橙小伴 给我讲故事"));
    CHECK(voice_prefix_match("\t\n橙小伴"));
    CHECK(voice_prefix_match("，。！？、,.!? 橙小伴，你好"));
    CHECK(voice_prefix_match("《橙小伴》讲个故事"));
    CHECK(voice_prefix_match("\xEF\xBB\xBF橙小伴"));
    CHECK(voice_prefix_match("成小伴讲笑话"));
    CHECK(voice_prefix_match("程小伴，唱首歌"));
    CHECK(voice_prefix_match("陈小伴 今天天气怎么样"));
    return true;
}

static bool test_rejections(void)
{
    CHECK(!voice_prefix_match(NULL));
    CHECK(!voice_prefix_match(""));
    CHECK(!voice_prefix_match("   "));
    CHECK(!voice_prefix_match("，。！？、,.!?"));
    CHECK(!voice_prefix_match("请橙小伴给我讲故事"));
    CHECK(!voice_prefix_match("你好 橙小伴"));
    CHECK(!voice_prefix_match("橙小"));
    CHECK(!voice_prefix_match("小伴"));
    CHECK(!voice_prefix_match("橙小半"));
    CHECK(!voice_prefix_match("今天天气怎么样"));
    CHECK(!voice_prefix_match("  ，请橙小伴"));
    CHECK(!voice_prefix_match("\xFF\xFE橙小伴"));
    CHECK(!voice_prefix_match("，\xFF橙小伴"));
    return true;
}

static bool test_utf8_punctuation(void)
{
    CHECK(voice_prefix_match("\xE3\x80\x80橙小伴")); /* U+3000 ideographic space */
    CHECK(voice_prefix_match("\xE2\x80\x9C橙小伴\xE2\x80\x9D")); /* curly quotes */
    CHECK(voice_prefix_match("\xE2\x80\x94\xE2\x80\x94橙小伴")); /* em dashes */
    CHECK(voice_prefix_match("\xEF\xBC\x8C\xE3\x80\x82橙小伴")); /* ，。 */
    CHECK(!voice_prefix_match("\xE3\x80\x80\xE3\x80\x82"));
    return true;
}

static bool test_long_text(void)
{
    char buf[512];

    /* Long suffix after a valid prefix still matches. */
    memcpy(buf, "橙小伴", 9);
    memset(buf + 9, 'a', 400);
    buf[9 + 400] = '\0';
    CHECK(voice_prefix_match(buf));

    /* Long text without a prefix at the start must be rejected. */
    memset(buf, 'a', 400);
    memcpy(buf + 400, "橙小伴", 10);
    CHECK(!voice_prefix_match(buf));

    /* Many leading punctuation bytes are skipped safely. */
    memset(buf, ',', 300);
    memcpy(buf + 300, "橙小伴", 10);
    CHECK(voice_prefix_match(buf));

    /* Punctuation-only overlong text is rejected. */
    memset(buf, '!', 400);
    buf[400] = '\0';
    CHECK(!voice_prefix_match(buf));
    return true;
}

static bool test_custom_aliases(void)
{
    static const char *const aliases[] = {"小助手", "你好"};
    CHECK(voice_prefix_match_with_aliases("，小助手帮我查天气", aliases, 2));
    CHECK(voice_prefix_match_with_aliases("你好，小助手", aliases, 2));
    CHECK(!voice_prefix_match_with_aliases("橙小伴帮我", aliases, 2));
    CHECK(!voice_prefix_match_with_aliases("小助手", NULL, 2));
    CHECK(!voice_prefix_match_with_aliases("小助手", aliases, 0));

    static const char *const sparse[] = {NULL, "", "小助手"};
    CHECK(voice_prefix_match_with_aliases("，小助手", sparse, 3));
    return true;
}

typedef struct {
    const char *name;
    bool (*fn)(void);
} test_case_t;

int main(void)
{
    static const test_case_t tests[] = {
        {"default_aliases", test_default_aliases},
        {"rejections", test_rejections},
        {"utf8_punctuation", test_utf8_punctuation},
        {"long_text", test_long_text},
        {"custom_aliases", test_custom_aliases},
    };

    size_t failed = 0;
    for (size_t i = 0; i < sizeof(tests) / sizeof(tests[0]); i++) {
        if (!tests[i].fn()) {
            fprintf(stderr, "test %s FAILED\n", tests[i].name);
            failed++;
        } else {
            printf("ok %s\n", tests[i].name);
        }
    }

    if (failed != 0) {
        fprintf(stderr, "%zu test(s) failed\n", failed);
        return 1;
    }
    printf("All %zu voice_prefix tests passed\n", sizeof(tests) / sizeof(tests[0]));
    return 0;
}
