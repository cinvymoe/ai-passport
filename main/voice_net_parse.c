#include "voice_net_parse.h"

#include <stdint.h>
#include <string.h>

static int hex_val(char c)
{
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}

voice_net_parse_result_t voice_net_url_decode(const char *src, size_t src_len,
                                              char *dst, size_t dst_cap,
                                              size_t *out_len)
{
    if (out_len != NULL) {
        *out_len = 0;
    }
    if (dst == NULL || dst_cap == 0) {
        return VOICE_NET_PARSE_TOO_LONG;
    }
    dst[0] = '\0';
    if (src == NULL && src_len > 0) {
        return VOICE_NET_PARSE_INVALID;
    }

    size_t n = 0;
    size_t i = 0;
    while (i < src_len) {
        unsigned char c = (unsigned char)src[i];
        if (c == '+') {
            if (n + 1 >= dst_cap) {
                dst[0] = '\0';
                return VOICE_NET_PARSE_TOO_LONG;
            }
            dst[n++] = ' ';
            i++;
        } else if (c == '%') {
            if (i + 2 >= src_len) {
                dst[0] = '\0';
                return VOICE_NET_PARSE_INVALID;
            }
            int hi = hex_val(src[i + 1]);
            int lo = hex_val(src[i + 2]);
            if (hi < 0 || lo < 0) {
                dst[0] = '\0';
                return VOICE_NET_PARSE_INVALID;
            }
            if (n + 1 >= dst_cap) {
                dst[0] = '\0';
                return VOICE_NET_PARSE_TOO_LONG;
            }
            dst[n++] = (char)((hi << 4) | lo);
            i += 3;
        } else {
            if (n + 1 >= dst_cap) {
                dst[0] = '\0';
                return VOICE_NET_PARSE_TOO_LONG;
            }
            dst[n++] = (char)c;
            i++;
        }
    }
    dst[n] = '\0';
    if (out_len != NULL) {
        *out_len = n;
    }
    return VOICE_NET_PARSE_OK;
}

static void form_wipe(voice_net_form_t *out)
{
    memset(out, 0, sizeof(*out));
}

static bool form_has_embedded_nul(const char *s, size_t len)
{
    return memchr(s, '\0', len) != NULL;
}

voice_net_parse_result_t voice_net_form_parse(const char *body, size_t body_len,
                                              voice_net_form_t *out)
{
    if (out == NULL) {
        return VOICE_NET_PARSE_INVALID;
    }
    form_wipe(out);
    if (body == NULL) {
        return body_len == 0 ? VOICE_NET_PARSE_OK : VOICE_NET_PARSE_INVALID;
    }

    size_t pos = 0;
    while (pos < body_len) {
        size_t pair_end = pos;
        while (pair_end < body_len && body[pair_end] != '&') {
            pair_end++;
        }
        if (pair_end > pos) {
            size_t eq = pos;
            while (eq < pair_end && body[eq] != '=') {
                eq++;
            }
            const char *key_src = body + pos;
            size_t key_len = eq - pos;
            const char *val_src = body + pair_end;
            size_t val_len = 0;
            if (eq < pair_end) {
                val_src = body + eq + 1;
                val_len = pair_end - eq - 1;
            }

            char key[16];
            size_t key_out = 0;
            if (key_len < sizeof(key) &&
                voice_net_url_decode(key_src, key_len, key, sizeof(key), &key_out) == VOICE_NET_PARSE_OK &&
                key_out == strlen(key)) {
                bool is_ssid = strcmp(key, "ssid") == 0;
                bool is_pass = strcmp(key, "password") == 0;
                if (is_ssid || is_pass) {
                    if ((is_ssid && out->has_ssid) || (is_pass && out->has_pass)) {
                        form_wipe(out);
                        return VOICE_NET_PARSE_INVALID;
                    }
                    char *dst = is_ssid ? out->ssid : out->pass;
                    size_t dst_cap = is_ssid ? sizeof(out->ssid) : sizeof(out->pass);
                    size_t decoded_len = 0;
                    voice_net_parse_result_t r = voice_net_url_decode(val_src, val_len, dst,
                                                                       dst_cap, &decoded_len);
                    if (r != VOICE_NET_PARSE_OK) {
                        form_wipe(out);
                        return r;
                    }
                    if (form_has_embedded_nul(dst, decoded_len) || decoded_len != strlen(dst)) {
                        form_wipe(out);
                        return VOICE_NET_PARSE_INVALID;
                    }
                    if (is_ssid) {
                        out->has_ssid = true;
                    } else {
                        out->has_pass = true;
                    }
                }
            }
        }
        if (pair_end >= body_len) {
            break;
        }
        pos = pair_end + 1;
    }
    return VOICE_NET_PARSE_OK;
}

const char *voice_net_validate_credentials(const char *ssid, size_t ssid_len,
                                           const char *pass, size_t pass_len)
{
    if (ssid == NULL) {
        ssid_len = 0;
    }
    if (pass == NULL) {
        pass_len = 0;
    }
    if (ssid_len == 0 || ssid_len > VOICE_NET_SSID_MAX) {
        return "ssid_length";
    }
    for (size_t i = 0; i < ssid_len; i++) {
        unsigned char c = (unsigned char)ssid[i];
        if (c < 0x20 || c == 0x7f) {
            return "ssid_control";
        }
    }
    if (pass_len != 0 && (pass_len < VOICE_NET_PASS_MIN || pass_len > VOICE_NET_PASS_MAX)) {
        return "pass_length";
    }
    for (size_t i = 0; i < pass_len; i++) {
        unsigned char c = (unsigned char)pass[i];
        if (c < 0x20 || c == 0x7f) {
            return "pass_control";
        }
    }
    return NULL;
}

bool voice_net_html_escape(const char *src, size_t src_len,
                           char *dst, size_t dst_cap)
{
    if (dst == NULL || dst_cap == 0) {
        return false;
    }
    dst[0] = '\0';
    if (src == NULL && src_len > 0) {
        return false;
    }

    size_t n = 0;
    for (size_t i = 0; i < src_len; i++) {
        const char *rep = NULL;
        size_t rep_len = 0;
        switch (src[i]) {
        case '&':
            rep = "&amp;";
            rep_len = 5;
            break;
        case '<':
            rep = "&lt;";
            rep_len = 4;
            break;
        case '>':
            rep = "&gt;";
            rep_len = 4;
            break;
        case '"':
            rep = "&quot;";
            rep_len = 6;
            break;
        case '\'':
            rep = "&#39;";
            rep_len = 5;
            break;
        default:
            rep = NULL;
            rep_len = 1;
            break;
        }
        if (rep != NULL) {
            if (n + rep_len >= dst_cap) {
                dst[0] = '\0';
                return false;
            }
            memcpy(dst + n, rep, rep_len);
            n += rep_len;
        } else {
            if (n + 1 >= dst_cap) {
                dst[0] = '\0';
                return false;
            }
            dst[n++] = src[i];
        }
    }
    dst[n] = '\0';
    return true;
}
