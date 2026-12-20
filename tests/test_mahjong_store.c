#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "mahjong_store.h"
#include "nvs.h"

// 注入 MAC 末两字节 0xAB 0xCD(nvs_stub_set_mac,见下)后首启默认名应为 "MJ-ABCD"
static const char *DEFAULT_NAME = "MJ-ABCD";

int main(void)
{
    // 用例 1:首次启动 → 默认 30000 + "MJ-" + stub MAC 末 2 字节 hex
    nvs_stub_reset();
    nvs_stub_set_mac(0x24, 0x6F, 0x28, 0x7A, 0xAB, 0xCD);

    int32_t score = -1;
    char name[16] = { 0 };
    assert(mj_store_load(&score, name, sizeof(name)) == ESP_OK);
    assert(score == MJ_SCORE_INITIAL);
    assert(strcmp(name, DEFAULT_NAME) == 0);

    // 首启默认值必须已写入 NVS(键 "score"/"name")
    bool found_score_key = false;
    bool found_name_key = false;
    for (int i = 0; i < NVS_STUB_MAX_ENTRIES; ++i) {
        const nvs_stub_entry_t *e = &nvs_stub_entries[i];
        if (!e->used) continue;
        if (strcmp(e->key, "score") == 0) {
            found_score_key = true;
            assert(e->is_i32 && e->i32 == MJ_SCORE_INITIAL);
        }
        if (strcmp(e->key, "name") == 0) {
            found_name_key = true;
            assert(!e->is_i32 && strcmp(e->str, DEFAULT_NAME) == 0);
        }
    }
    assert(found_score_key && found_name_key);

    // 再次 load 读的是 NVS 而非缓存:直接篡改桩中的分数后应读到新值
    for (int i = 0; i < NVS_STUB_MAX_ENTRIES; ++i) {
        if (nvs_stub_entries[i].used &&
            strcmp(nvs_stub_entries[i].key, "score") == 0) {
            nvs_stub_entries[i].i32 = 12345;
        }
    }
    assert(mj_store_load(&score, name, sizeof(name)) == ESP_OK);
    assert(score == 12345);
    assert(strcmp(name, DEFAULT_NAME) == 0);

    // 用例 2:save / load 往返(含负分)
    nvs_stub_reset();
    assert(mj_store_save(25000, "PLAYER1") == ESP_OK);
    assert(mj_store_save(-300, "P2") == ESP_OK);
    assert(mj_store_load(&score, name, sizeof(name)) == ESP_OK);
    assert(score == -300);
    assert(strcmp(name, "P2") == 0);

    // 边界:15 字节 ASCII 昵称合法(1..MJ_NAME_MAX_BYTES)
    assert(mj_store_save(1, "ABCDEFGH") == ESP_OK);
    assert(mj_store_load(&score, name, sizeof(name)) == ESP_OK);
    assert(score == 1);
    assert(strcmp(name, "ABCDEFGH") == 0);

    // 用例 2b:D4 修订版 UTF-8 规则,真实落 NVS 往返
    assert(mj_store_save(2, "Cinvy") == ESP_OK);        // 大小写混合
    assert(mj_store_load(&score, name, sizeof(name)) == ESP_OK);
    assert(score == 2);
    assert(strcmp(name, "Cinvy") == 0);
    assert(mj_store_save(3, "abc123") == ESP_OK);       // 小写 + 数字
    assert(mj_store_save(4, "A") == ESP_OK);            // 1 字符下界
    assert(mj_store_save(5, "MJ-1A2B") == ESP_OK);      // '-' 放行(默认名形态)
    assert(mj_store_load(&score, name, sizeof(name)) == ESP_OK);
    assert(score == 5);
    assert(strcmp(name, "MJ-1A2B") == 0);
    assert(mj_store_save(6, "东风一号") == ESP_OK);      // 4 汉字 = 12B
    assert(mj_store_load(&score, name, sizeof(name)) == ESP_OK);
    assert(score == 6);
    assert(strcmp(name, "东风一号") == 0);
    assert(mj_store_save(7, "五个汉字五") == ESP_OK);    // 5 汉字 = 15B 恰满
    assert(mj_store_load(&score, name, sizeof(name)) == ESP_OK);
    assert(score == 7);
    assert(strcmp(name, "五个汉字五") == 0);
    assert(mj_store_save(8, "东风ABC") == ESP_OK);       // 混合 ASCII+CJK(9B)

    // 用例 3:非法输入 → ESP_ERR_INVALID_ARG
    assert(mj_store_save(1, "六个汉字六个") == ESP_ERR_INVALID_ARG); // 6 汉字 18B > 15
    assert(mj_store_save(1, "1234567890123456") == ESP_ERR_INVALID_ARG); // 16B ASCII
    assert(mj_store_save(1, "Hi\xf0\x9f\x8e\xb2") == ESP_ERR_INVALID_ARG); // 🎲 U+1F3B2 越界
    assert(mj_store_save(1, "\xe4\xb8") == ESP_ERR_INVALID_ARG);   // 截断 UTF-8
    assert(mj_store_save(1, "\xed\xa0\x80") == ESP_ERR_INVALID_ARG); // 代理区 U+D800
    assert(mj_store_save(1, "\xc0\xaf") == ESP_ERR_INVALID_ARG);   // 超长编码 '/'
    assert(mj_store_save(1, "\xef\xbc\xa1") == ESP_ERR_INVALID_ARG); // 全角 Ａ FF21 越界
    assert(mj_store_save(1, "\xe0\x80\x80") == ESP_ERR_INVALID_ARG);   // E0 后 80..9F 超长
    assert(mj_store_save(1, "\xf0\x80\x80\x80") == ESP_ERR_INVALID_ARG); // F0 后 80..8F 超长
    assert(mj_store_save(1, "\xf4\x90\x80\x80") == ESP_ERR_INVALID_ARG); // > U+10FFFF
    assert(mj_store_save(1, "\xf5\x80\x80\x80") == ESP_ERR_INVALID_ARG); // F5-F7 非法头
    assert(mj_store_save(1, "A\x80" "B") == ESP_ERR_INVALID_ARG);      // 孤立续字节
    assert(mj_store_save(1, "Cinvy 1") == ESP_ERR_INVALID_ARG);    // 空格
    assert(mj_store_save(1, "") == ESP_ERR_INVALID_ARG);           // 空串
    assert(mj_store_save(1, NULL) == ESP_ERR_INVALID_ARG);         // NULL
    assert(mj_store_save(1, "AB!1") == ESP_ERR_INVALID_ARG);       // 符号

    // 非法 save 不得破坏已存数据(最后一次合法保存为 8/"东风ABC")
    assert(mj_store_load(&score, name, sizeof(name)) == ESP_OK);
    assert(score == 8);
    assert(strcmp(name, "东风ABC") == 0);

    // 参数守卫
    assert(mj_store_load(NULL, name, sizeof(name)) == ESP_ERR_INVALID_ARG);
    assert(mj_store_load(&score, NULL, sizeof(name)) == ESP_ERR_INVALID_ARG);
    assert(mj_store_load(&score, name, 0) == ESP_ERR_INVALID_ARG);

    printf("test_mahjong_store: all assertions passed\n");
    return 0;
}
