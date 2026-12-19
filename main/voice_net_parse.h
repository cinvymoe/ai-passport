#pragma once

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define VOICE_NET_SSID_MAX 32
#define VOICE_NET_PASS_MAX 64
#define VOICE_NET_PASS_MIN 8

typedef enum {
    VOICE_NET_PARSE_OK = 0,
    VOICE_NET_PARSE_INVALID,
    VOICE_NET_PARSE_TOO_LONG,
} voice_net_parse_result_t;

typedef struct {
    char ssid[VOICE_NET_SSID_MAX + 1];
    char pass[VOICE_NET_PASS_MAX + 1];
    bool has_ssid;
    bool has_pass;
} voice_net_form_t;

/*
 * Decode an application/x-www-form-urlencoded value.
 * '+' becomes a space and %XX is decoded as one byte. A decoded NUL byte is
 * kept as data; callers that need a C string must reject embedded NULs.
 * dst is always NUL terminated on success and dst_cap includes that NUL.
 * Returns VOICE_NET_PARSE_INVALID for malformed/truncated %XX and
 * VOICE_NET_PARSE_TOO_LONG when the decoded value does not fit in dst_cap.
 */
voice_net_parse_result_t voice_net_url_decode(const char *src, size_t src_len,
                                              char *dst, size_t dst_cap,
                                              size_t *out_len);

/*
 * Parse a form body into fixed-size credential buffers.
 * Unknown keys and empty pairs are ignored. Duplicate "ssid" or "password"
 * keys are rejected as INVALID. Missing keys leave has_ssid/has_pass false.
 * Values longer than the credential buffers, or values containing a decoded
 * NUL byte, are rejected. On any error the output is zeroed.
 */
voice_net_parse_result_t voice_net_form_parse(const char *body, size_t body_len,
                                              voice_net_form_t *out);

/*
 * Validate credential lengths and characters.
 * SSID: 1..32 bytes. Password: empty (open network) or 8..64 bytes.
 * C0 control characters (0x00..0x1F) and DEL (0x7F) are rejected; UTF-8
 * bytes >= 0x80 are accepted as-is.
 * Returns NULL when valid, otherwise a short ASCII reason:
 * "ssid_length", "ssid_control", "pass_length", "pass_control".
 */
const char *voice_net_validate_credentials(const char *ssid, size_t ssid_len,
                                           const char *pass, size_t pass_len);

/*
 * Escape &, <, >, " and ' for HTML text/attribute output.
 * Returns false when dst_cap is too small (dst is then left NUL terminated
 * at index 0). On success dst is NUL terminated.
 */
bool voice_net_html_escape(const char *src, size_t src_len,
                           char *dst, size_t dst_cap);

#ifdef __cplusplus
}
#endif
