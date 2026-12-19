// Host tests for the pure Wi-Fi provisioning form/validation helpers.
// No ESP-IDF or LVGL dependency.
#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include "voice_net_parse.h"

static voice_net_parse_result_t url_decode(const char *src, char *dst, size_t cap,
                                           size_t *out)
{
    return voice_net_url_decode(src, strlen(src), dst, cap, out);
}

static voice_net_parse_result_t form_parse(const char *body, voice_net_form_t *out)
{
    return voice_net_form_parse(body, strlen(body), out);
}

static void test_url_decode(void)
{
    char dst[64];
    size_t out = 0;

    assert(url_decode("My+Net%20%2B", dst, sizeof(dst), &out) == VOICE_NET_PARSE_OK);
    assert(out == 8);
    assert(strcmp(dst, "My Net +") == 0);

    assert(url_decode("%E4%B8%AD%E6%96%87", dst, sizeof(dst), &out) == VOICE_NET_PARSE_OK);
    assert(out == 6);
    assert(strcmp(dst, "\xE4\xB8\xAD\xE6\x96\x87") == 0);

    assert(url_decode("%e4%b8%ad", dst, sizeof(dst), &out) == VOICE_NET_PARSE_OK);
    assert(out == 3);
    assert(strcmp(dst, "\xE4\xB8\xAD") == 0);

    // Empty value is valid and NUL terminated.
    assert(url_decode("", dst, sizeof(dst), &out) == VOICE_NET_PARSE_OK);
    assert(out == 0);
    assert(dst[0] == '\0');
    assert(voice_net_url_decode(NULL, 0, dst, sizeof(dst), &out) == VOICE_NET_PARSE_OK);

    // %00 is kept as data; callers that need a C string reject it.
    assert(url_decode("A%00B", dst, sizeof(dst), &out) == VOICE_NET_PARSE_OK);
    assert(out == 3);
    assert(dst[0] == 'A' && dst[1] == '\0' && dst[2] == 'B' && dst[3] == '\0');

    // Malformed or truncated escapes.
    assert(url_decode("%", dst, sizeof(dst), &out) == VOICE_NET_PARSE_INVALID);
    assert(url_decode("%2", dst, sizeof(dst), &out) == VOICE_NET_PARSE_INVALID);
    assert(url_decode("%GG", dst, sizeof(dst), &out) == VOICE_NET_PARSE_INVALID);
    assert(url_decode("ab%2Gcd", dst, sizeof(dst), &out) == VOICE_NET_PARSE_INVALID);
    assert(dst[0] == '\0');

    // Exact fit and overflow (dst_cap includes the NUL).
    assert(url_decode("abcd", dst, 5, &out) == VOICE_NET_PARSE_OK);
    assert(out == 4);
    assert(strcmp(dst, "abcd") == 0);
    assert(url_decode("abcd", dst, 4, &out) == VOICE_NET_PARSE_TOO_LONG);
    assert(dst[0] == '\0');
    assert(url_decode("a", dst, 1, &out) == VOICE_NET_PARSE_TOO_LONG);
    assert(url_decode("", dst, 1, &out) == VOICE_NET_PARSE_OK);
    assert(url_decode("a", NULL, 0, &out) == VOICE_NET_PARSE_TOO_LONG);
}

static void test_form_parse(void)
{
    voice_net_form_t f;

    assert(form_parse("ssid=My+Net&password=secret123", &f) == VOICE_NET_PARSE_OK);
    assert(f.has_ssid && f.has_pass);
    assert(strcmp(f.ssid, "My Net") == 0);
    assert(strcmp(f.pass, "secret123") == 0);

    // UTF-8 SSID and percent-encoded key.
    assert(form_parse("%73sid=%E4%B8%AD%E6%96%87&password=12345678", &f) ==
           VOICE_NET_PARSE_OK);
    assert(f.has_ssid && f.has_pass);
    assert(strcmp(f.ssid, "\xE4\xB8\xAD\xE6\x96\x87") == 0);
    assert(strcmp(f.pass, "12345678") == 0);

    // Empty password (open network) is distinct from missing password.
    assert(form_parse("ssid=Home&password=", &f) == VOICE_NET_PARSE_OK);
    assert(f.has_ssid && f.has_pass);
    assert(strcmp(f.ssid, "Home") == 0);
    assert(f.pass[0] == '\0');

    assert(form_parse("ssid=Home", &f) == VOICE_NET_PARSE_OK);
    assert(f.has_ssid && !f.has_pass);
    assert(f.pass[0] == '\0');

    assert(form_parse("password=secret123", &f) == VOICE_NET_PARSE_OK);
    assert(!f.has_ssid && f.has_pass);

    // Empty body / empty segments / unknown keys are ignored.
    assert(form_parse("", &f) == VOICE_NET_PARSE_OK);
    assert(!f.has_ssid && !f.has_pass);
    assert(voice_net_form_parse(NULL, 0, &f) == VOICE_NET_PARSE_OK);
    assert(voice_net_form_parse(NULL, 1, &f) == VOICE_NET_PARSE_INVALID);
    assert(form_parse("&&ssid=Home&&password=12345678&", &f) == VOICE_NET_PARSE_OK);
    assert(f.has_ssid && f.has_pass);
    assert(form_parse("foo=bar&ssid=Home&x=1", &f) == VOICE_NET_PARSE_OK);
    assert(f.has_ssid && !f.has_pass);
    assert(strcmp(f.ssid, "Home") == 0);

    // Key without '=' is an empty value; validation rejects empty SSID later.
    assert(form_parse("ssid", &f) == VOICE_NET_PARSE_OK);
    assert(f.has_ssid);
    assert(f.ssid[0] == '\0');

    // Duplicate known keys are rejected; output is cleared.
    assert(form_parse("ssid=A&ssid=B", &f) == VOICE_NET_PARSE_INVALID);
    assert(!f.has_ssid && !f.has_pass);
    assert(form_parse("ssid=A&password=12345678&password=12345678", &f) ==
           VOICE_NET_PARSE_INVALID);
    assert(!f.has_ssid && !f.has_pass);
    // Duplicate unknown keys are still fine.
    assert(form_parse("foo=1&foo=2&ssid=A", &f) == VOICE_NET_PARSE_OK);
    assert(f.has_ssid);

    // Buffer limits: 32-byte SSID / 64-byte password fit; 33/65 are rejected.
    char body[256];
    char value[80];
    memset(value, 's', 32);
    value[32] = '\0';
    int n = snprintf(body, sizeof(body), "ssid=%s", value);
    assert(voice_net_form_parse(body, (size_t)n, &f) == VOICE_NET_PARSE_OK);
    assert(strlen(f.ssid) == 32);
    memset(value, 's', 33);
    value[33] = '\0';
    n = snprintf(body, sizeof(body), "ssid=%s", value);
    assert(voice_net_form_parse(body, (size_t)n, &f) == VOICE_NET_PARSE_TOO_LONG);
    assert(!f.has_ssid);

    memset(value, 'p', 64);
    value[64] = '\0';
    n = snprintf(body, sizeof(body), "ssid=Home&password=%s", value);
    assert(voice_net_form_parse(body, (size_t)n, &f) == VOICE_NET_PARSE_OK);
    assert(strlen(f.pass) == 64);
    memset(value, 'p', 65);
    value[65] = '\0';
    n = snprintf(body, sizeof(body), "ssid=Home&password=%s", value);
    assert(voice_net_form_parse(body, (size_t)n, &f) == VOICE_NET_PARSE_TOO_LONG);
    assert(!f.has_ssid && !f.has_pass);

    // Embedded NUL or malformed escapes in values are rejected.
    assert(form_parse("ssid=A%00B", &f) == VOICE_NET_PARSE_INVALID);
    assert(form_parse("ssid=A%ZZ", &f) == VOICE_NET_PARSE_INVALID);
    assert(form_parse("ssid=A&password=%", &f) == VOICE_NET_PARSE_INVALID);

    // Key containing an encoded NUL is not a known key; it is ignored.
    assert(form_parse("ss%00id=Home&ssid=Ok", &f) == VOICE_NET_PARSE_OK);
    assert(f.has_ssid);
    assert(strcmp(f.ssid, "Ok") == 0);

    assert(form_parse("ssid=A", NULL) == VOICE_NET_PARSE_INVALID);
}

static void test_validation(void)
{
    char ssid[40];
    char pass[80];
    char utf8[40];

    memset(ssid, 'a', sizeof(ssid));
    memset(pass, 'p', sizeof(pass));

    assert(strcmp(voice_net_validate_credentials(NULL, 0, NULL, 0), "ssid_length") == 0);
    assert(voice_net_validate_credentials("a", 1, NULL, 0) == NULL);
    assert(voice_net_validate_credentials(ssid, 32, NULL, 0) == NULL);
    assert(strcmp(voice_net_validate_credentials(ssid, 33, NULL, 0), "ssid_length") == 0);

    // UTF-8 SSID: 30 bytes ok, 33 bytes too long.
    for (size_t i = 0; i < 10; i++) {
        memcpy(utf8 + i * 3, "\xE4\xB8\xAD", 3);
    }
    utf8[30] = '\0';
    assert(strlen(utf8) == 30);
    assert(voice_net_validate_credentials(utf8, 30, NULL, 0) == NULL);
    memcpy(utf8 + 30, "\xE4\xB8\xAD", 3);
    utf8[33] = '\0';
    assert(strlen(utf8) == 33);
    assert(strcmp(voice_net_validate_credentials(utf8, 33, NULL, 0), "ssid_length") == 0);

    // Control characters in SSID.
    assert(strcmp(voice_net_validate_credentials("a\x1f" "b", 3, NULL, 0), "ssid_control") == 0);
    assert(strcmp(voice_net_validate_credentials("a\x7f" "b", 3, NULL, 0), "ssid_control") == 0);
    assert(strcmp(voice_net_validate_credentials("a\tb", 3, NULL, 0), "ssid_control") == 0);
    assert(strcmp(voice_net_validate_credentials("a\x00" "b", 3, NULL, 0), "ssid_control") == 0);

    // Password length boundaries.
    assert(voice_net_validate_credentials("Home", 4, NULL, 0) == NULL);
    assert(voice_net_validate_credentials("Home", 4, pass, 8) == NULL);
    assert(voice_net_validate_credentials("Home", 4, pass, 64) == NULL);
    assert(strcmp(voice_net_validate_credentials("Home", 4, pass, 7), "pass_length") == 0);
    assert(strcmp(voice_net_validate_credentials("Home", 4, pass, 65), "pass_length") == 0);

    // Password control characters; spaces and UTF-8 are allowed.
    assert(strcmp(voice_net_validate_credentials("Home", 4, "abc\x1f" "defgh", 9), "pass_control") == 0);
    assert(strcmp(voice_net_validate_credentials("Home", 4, "abc\x7f" "defgh", 9), "pass_control") == 0);
    assert(voice_net_validate_credentials("Home", 4, "pass word", 9) == NULL);
    assert(voice_net_validate_credentials("Home", 4, "\xE5\xAF\x86\xE7\xA0\x81\xE5\xAF\x86\xE7\xA0\x81", 12) == NULL);

    // SSID errors take precedence over password errors.
    assert(strcmp(voice_net_validate_credentials("", 0, "short", 5), "ssid_length") == 0);
}

static void test_html_escape(void)
{
    char dst[128];

    assert(voice_net_html_escape("<b>&\"'</b>", strlen("<b>&\"'</b>"), dst, sizeof(dst)));
    assert(strcmp(dst, "&lt;b&gt;&amp;&quot;&#39;&lt;/b&gt;") == 0);

    const char *utf8 = "中文网络";
    assert(voice_net_html_escape(utf8, strlen(utf8), dst, sizeof(dst)));
    assert(strcmp(dst, utf8) == 0);

    assert(voice_net_html_escape("", 0, dst, sizeof(dst)));
    assert(dst[0] == '\0');
    assert(voice_net_html_escape(NULL, 0, dst, sizeof(dst)));
    assert(dst[0] == '\0');
    assert(!voice_net_html_escape("a", 1, NULL, 0));
    assert(!voice_net_html_escape("a", 1, dst, 0));

    // Exact capacity: "<" -> "&lt;" + NUL = 5.
    assert(voice_net_html_escape("<", 1, dst, 5));
    assert(strcmp(dst, "&lt;") == 0);
    dst[0] = 'x';
    assert(!voice_net_html_escape("<", 1, dst, 4));
    assert(dst[0] == '\0');
    // "&" -> "&amp;" + NUL = 6.
    assert(voice_net_html_escape("&", 1, dst, 6));
    assert(strcmp(dst, "&amp;") == 0);
    assert(!voice_net_html_escape("&", 1, dst, 5));
    assert(dst[0] == '\0');
    // Plain byte needs 2 bytes including NUL.
    assert(voice_net_html_escape("a", 1, dst, 2));
    assert(strcmp(dst, "a") == 0);
    assert(!voice_net_html_escape("a", 1, dst, 1));
}

int main(void)
{
    test_url_decode();
    test_form_parse();
    test_validation();
    test_html_escape();
    puts("voice_net_parse tests: PASS");
    return 0;
}
