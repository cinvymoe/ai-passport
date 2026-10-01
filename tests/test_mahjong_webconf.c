// tests/test_mahjong_webconf.c —— T5:webconf 模块纯逻辑宿主测试。
// 仓库惯例(仿 test_demo_mahjong_runtime.c):单 TU 并入 main/mahjong_webconf.c,
// demo_stubs 提供 esp_err/esp_random;ESP-IDF 网络段经 __has_include 在宿主上剔除,
// 因此本测试只覆盖纯函数(密码生成/QR 载荷/昵称校验/表单解析),零 ESP-IDF 依赖。
// 测试内静态名一律用 mjwc_ 前缀,避免与被并入 TU 的符号冲突。
#include "../main/mahjong_webconf.c"

#include <assert.h>
#include <stdio.h>
#include <string.h>

// 密码字符集:[A-HJ-NP-Z2-9](去 0/O/1/I),与实现中的 k_password_charset 对齐。
static bool mjwc_pw_char_ok(char c)
{
    return (c >= 'A' && c <= 'H') || (c >= 'J' && c <= 'N') ||
           (c >= 'P' && c <= 'Z') || (c >= '2' && c <= '9');
}

static bool mjwc_password_wellformed(const char *pw)
{
    if (strlen(pw) != MJ_WEBCONF_PASSWORD_LEN) return false;
    for (size_t i = 0; i < MJ_WEBCONF_PASSWORD_LEN; ++i) {
        if (!mjwc_pw_char_ok(pw[i])) return false;
    }
    return true;
}

int main(void)
{
    /* ── 昵称校验:与 mahjong_store.c [A-Za-z0-9]{1,8} 同源(向量一致) ── */
    assert(mj_webconf_nickname_valid("LUCKY7"));
    assert(mj_webconf_nickname_valid("Cinvy"));    // 大小写混合(R3 放宽)
    assert(mj_webconf_nickname_valid("abc123"));   // 小写 + 数字
    assert(mj_webconf_nickname_valid("A"));        // 1 字符下界
    assert(mj_webconf_nickname_valid("12345678")); // 8 字符上界
    assert(!mj_webconf_nickname_valid("123456789")); // 9 字符
    assert(!mj_webconf_nickname_valid("Cinvy 1"));   // 空格
    assert(!mj_webconf_nickname_valid(""));        // 空
    assert(!mj_webconf_nickname_valid("AB-1"));    // 连字符
    assert(!mj_webconf_nickname_valid("AB!1"));    // 符号
    assert(!mj_webconf_nickname_valid(NULL));

    /* ── 会话外状态:无密码、QR 载荷为空、安全 no-op ── */
    assert(mj_webconf_ap_password()[0] == '\0');
    char qr[64];
    mj_webconf_qr_payload(qr, sizeof(qr));
    assert(qr[0] == '\0');
    mj_webconf_qr_payload(NULL, sizeof(qr)); // 不崩即可
    mj_webconf_qr_payload(qr, 0);

    /* ── 会话 1:密码长度/字符集 + QR 载荷精确格式 ── */
    webconf_session_begin("MJ-12AB");
    const char *pw1 = mj_webconf_ap_password();
    assert(mjwc_password_wellformed(pw1));
    mj_webconf_qr_payload(qr, sizeof(qr));
    char expect[64];
    snprintf(expect, sizeof(expect), "WIFI:T:WPA;S:MJ-12AB;P:%s;;", pw1);
    assert(strcmp(qr, expect) == 0);

    // QR 缓冲过小:安全截断且 NUL 结尾
    char small[8];
    mj_webconf_qr_payload(small, sizeof(small));
    assert(strlen(small) == sizeof(small) - 1);
    assert(strncmp(small, "WIFI:T:", 7) == 0);

    /* ── 会话 2:每会话新密码(SSPI 不同即拒绝旧密码长期占用),SSID 换新 ── */
    char pw1_copy[MJ_WEBCONF_PASSWORD_LEN + 1];
    memcpy(pw1_copy, pw1, sizeof(pw1_copy));
    webconf_session_begin("PLAYER1");
    assert(strcmp(mj_webconf_ap_password(), pw1_copy) != 0);
    assert(mjwc_password_wellformed(mj_webconf_ap_password()));
    mj_webconf_qr_payload(qr, sizeof(qr));
    snprintf(expect, sizeof(expect), "WIFI:T:WPA;S:PLAYER1;P:%s;;",
             mj_webconf_ap_password());
    assert(strcmp(qr, expect) == 0);

    /* ── 密码分布:多会话应出现多个不同值(宿主桩为确定性 PRNG,
     *    真机为 HWRNG;此处防"常量密码"回归) ── */
    unsigned distinct = 0;
    char seen[16][MJ_WEBCONF_PASSWORD_LEN + 1];
    for (int i = 0; i < 32; ++i) {
        webconf_session_begin("MJ-XXXX");
        const char *pw = mj_webconf_ap_password();
        assert(mjwc_password_wellformed(pw));
        bool dup = false;
        for (unsigned k = 0; k < distinct; ++k) {
            if (strcmp(seen[k], pw) == 0) { dup = true; break; }
        }
        if (!dup && distinct < 16) {
            memcpy(seen[distinct], pw, MJ_WEBCONF_PASSWORD_LEN + 1);
            ++distinct;
        }
    }
    assert(distinct >= 2);

    /* ── 会话结束:凭据清零 hygiene(QR 载荷回空) ── */
    webconf_session_end();
    assert(mj_webconf_ap_password()[0] == '\0');
    mj_webconf_qr_payload(qr, sizeof(qr));
    assert(qr[0] == '\0');

    /* ── POST /save 表单解析(pure) ── */
    char name[16];
    assert(webconf_extract_name("name=LUCKY7", name, sizeof(name)));
    assert(strcmp(name, "LUCKY7") == 0);
    assert(webconf_extract_name("name=LUCKY7&extra=1", name, sizeof(name)));
    assert(strcmp(name, "LUCKY7") == 0);
    assert(!webconf_extract_name("nm=LUCKY7", name, sizeof(name)));      // 无 name=
    assert(webconf_extract_name("name=", name, sizeof(name)));           // 空值交由校验拒
    assert(strcmp(name, "") == 0);
    assert(!webconf_extract_name("name=ABCDEFGHIJKLMNOP", name, sizeof(name))); // 超长不溢出
    assert(webconf_extract_name("name=%41BC", name, sizeof(name)));      // 原样取出
    assert(!mj_webconf_nickname_valid(name));                            // 百分号编码被拒

    printf("test_mahjong_webconf: all assertions passed\n");
    return 0;
}
