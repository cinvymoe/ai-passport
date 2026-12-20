#include "voice_message_core.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>

/* ------------------------------------------------------------------ */
/* Device identity and bind helpers                                   */
/* ------------------------------------------------------------------ */

bool voice_message_format_device_id(uint64_t value, char *out, size_t out_size)
{
    if (out == NULL || out_size < VOICE_MESSAGE_DEVICE_ID_LEN + 1u) {
        return false;
    }
    static const char hex[] = "0123456789abcdef";
    for (size_t i = 0; i < VOICE_MESSAGE_DEVICE_ID_LEN; i++) {
        out[VOICE_MESSAGE_DEVICE_ID_LEN - 1u - i] = hex[(value >> (i * 4u)) & 0x0Fu];
    }
    out[VOICE_MESSAGE_DEVICE_ID_LEN] = '\0';
    return true;
}

bool voice_message_valid_device_id(const char *id)
{
    if (id == NULL || strlen(id) != VOICE_MESSAGE_DEVICE_ID_LEN) {
        return false;
    }
    for (size_t i = 0; i < VOICE_MESSAGE_DEVICE_ID_LEN; i++) {
        if (!isxdigit((unsigned char)id[i])) {
            return false;
        }
    }
    return true;
}

bool voice_message_valid_bind_code(const char *code)
{
    if (code == NULL || strlen(code) != VOICE_MESSAGE_BIND_CODE_LEN) {
        return false;
    }
    for (size_t i = 0; i < VOICE_MESSAGE_BIND_CODE_LEN; i++) {
        if (!isdigit((unsigned char)code[i])) {
            return false;
        }
    }
    return true;
}

bool voice_message_format_bind_uri(const char *code, char *out, size_t out_size)
{
    if (!voice_message_valid_bind_code(code) || out == NULL || out_size == 0u) {
        return false;
    }
    int n = snprintf(out, out_size, "aipassport://bind?code=%s", code);
    return n > 0 && (size_t)n < out_size;
}

bool voice_message_format_audio_path(int32_t id, char *out, size_t out_size)
{
    if (id <= 0 || out == NULL || out_size == 0u) {
        return false;
    }
    int n = snprintf(out, out_size, "/api/audio/%ld", (long)id);
    return n > 0 && (size_t)n < out_size;
}

bool voice_message_format_read_path(int32_t id, char *out, size_t out_size)
{
    if (id <= 0 || out == NULL || out_size == 0u) {
        return false;
    }
    int n = snprintf(out, out_size, "/api/device/messages/%ld/read", (long)id);
    return n > 0 && (size_t)n < out_size;
}

/* ------------------------------------------------------------------ */
/* Minimal bounded JSON scanner                                       */
/* ------------------------------------------------------------------ */

static const char *json_skip_ws(const char *p, const char *end)
{
    while (p < end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) {
        p++;
    }
    return p;
}

static bool json_string_span(const char *p, const char *end, const char **after)
{
    if (p >= end || *p != '"') {
        return false;
    }
    p++;
    while (p < end) {
        if (*p == '\\') {
            if (p + 1 >= end) {
                return false;
            }
            p += 2;
        } else if (*p == '"') {
            *after = p + 1;
            return true;
        } else {
            p++;
        }
    }
    return false;
}

static const char *json_find_value_n(const char *json, size_t len, const char *key)
{
    const char *end = json + len;
    const char *p = json;
    const size_t klen = strlen(key);
    while (p < end) {
        if (*p == '"') {
            const char *after = NULL;
            if (!json_string_span(p, end, &after)) {
                return NULL;
            }
            const char *q = json_skip_ws(after, end);
            if (q < end && *q == ':') {
                size_t raw_len = (size_t)(after - 1 - (p + 1));
                if (raw_len == klen && memcmp(p + 1, key, klen) == 0) {
                    return json_skip_ws(q + 1, end);
                }
                p = q + 1;
                continue;
            }
            p = after;
            continue;
        }
        p++;
    }
    return NULL;
}

static int utf8_encode(uint32_t cp, char *dst, size_t cap)
{
    if (cp <= 0x7Fu) {
        if (cap < 1u) {
            return -1;
        }
        dst[0] = (char)cp;
        return 1;
    }
    if (cp <= 0x7FFu) {
        if (cap < 2u) {
            return -1;
        }
        dst[0] = (char)(0xC0u | (cp >> 6));
        dst[1] = (char)(0x80u | (cp & 0x3Fu));
        return 2;
    }
    if (cp <= 0xFFFFu) {
        if (cap < 3u) {
            return -1;
        }
        dst[0] = (char)(0xE0u | (cp >> 12));
        dst[1] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
        dst[2] = (char)(0x80u | (cp & 0x3Fu));
        return 3;
    }
    if (cap < 4u) {
        return -1;
    }
    dst[0] = (char)(0xF0u | (cp >> 18));
    dst[1] = (char)(0x80u | ((cp >> 12) & 0x3Fu));
    dst[2] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
    dst[3] = (char)(0x80u | (cp & 0x3Fu));
    return 4;
}

static bool json_hex4(const char *p, const char *end, uint32_t *out)
{
    if (end - p < 4) {
        return false;
    }
    uint32_t v = 0;
    for (int i = 0; i < 4; i++) {
        char c = p[i];
        v <<= 4;
        if (c >= '0' && c <= '9') {
            v |= (uint32_t)(c - '0');
        } else if (c >= 'a' && c <= 'f') {
            v |= (uint32_t)(c - 'a' + 10);
        } else if (c >= 'A' && c <= 'F') {
            v |= (uint32_t)(c - 'A' + 10);
        } else {
            return false;
        }
    }
    *out = v;
    return true;
}

static bool json_parse_string_n(const char *p, const char *end, char *out, size_t out_size)
{
    if (p >= end || *p != '"') {
        return false;
    }
    p++;
    size_t n = 0;
    while (p < end && *p != '"') {
        unsigned char c = (unsigned char)*p++;
        char utf8[4];
        const char *bytes = (const char *)&c;
        size_t blen = 1u;
        if (c == '\\') {
            if (p >= end) {
                return false;
            }
            char esc = *p++;
            switch (esc) {
            case '"': c = '"'; break;
            case '\\': c = '\\'; break;
            case '/': c = '/'; break;
            case 'b': c = '\b'; break;
            case 'f': c = '\f'; break;
            case 'n': c = '\n'; break;
            case 'r': c = '\r'; break;
            case 't': c = '\t'; break;
            case 'u': {
                uint32_t cp = 0;
                if (!json_hex4(p, end, &cp)) {
                    return false;
                }
                p += 4;
                if (cp >= 0xD800u && cp <= 0xDBFFu) {
                    if (end - p < 6 || p[0] != '\\' || p[1] != 'u') {
                        return false;
                    }
                    uint32_t lo = 0;
                    if (!json_hex4(p + 2, end, &lo) || lo < 0xDC00u || lo > 0xDFFFu) {
                        return false;
                    }
                    p += 6;
                    cp = 0x10000u + ((cp - 0xD800u) << 10) + (lo - 0xDC00u);
                }
                int elen = utf8_encode(cp, utf8, sizeof(utf8));
                if (elen < 0) {
                    return false;
                }
                bytes = utf8;
                blen = (size_t)elen;
                if (out != NULL) {
                    if (n + blen + 1u > out_size) {
                        return false;
                    }
                    memcpy(out + n, bytes, blen);
                }
                n += blen;
                continue;
            }
            default:
                return false;
            }
        }
        if (out != NULL) {
            if (n + 1u >= out_size) {
                return false;
            }
            out[n] = (char)c;
        }
        n++;
    }
    if (p >= end || *p != '"') {
        return false;
    }
    if (out != NULL) {
        out[n] = '\0';
    }
    return true;
}

static bool json_parse_int_n(const char *p, const char *end, int64_t *out)
{
    p = json_skip_ws(p, end);
    if (p >= end) {
        return false;
    }
    bool neg = false;
    if (*p == '-') {
        neg = true;
        p++;
    }
    if (p >= end || !isdigit((unsigned char)*p)) {
        return false;
    }
    int64_t v = 0;
    while (p < end && isdigit((unsigned char)*p)) {
        if (v > (INT64_MAX - 9) / 10) {
            return false;
        }
        v = v * 10 + (*p - '0');
        p++;
    }
    *out = neg ? -v : v;
    return true;
}

static bool json_parse_bool_n(const char *p, const char *end, bool *out)
{
    p = json_skip_ws(p, end);
    if (end - p >= 4 && memcmp(p, "true", 4) == 0) {
        *out = true;
        return true;
    }
    if (end - p >= 5 && memcmp(p, "false", 5) == 0) {
        *out = false;
        return true;
    }
    return false;
}

int voice_message_parse_register(const char *json, char *token, size_t token_size,
                                 char *device_id, size_t id_size)
{
    if (json == NULL || token == NULL || token_size == 0u) {
        return -1;
    }
    const size_t len = strlen(json);
    const char *end = json + len;
    const char *tok = json_find_value_n(json, len, "device_token");
    if (tok == NULL || !json_parse_string_n(tok, end, token, token_size) || token[0] == '\0') {
        return -1;
    }
    if (device_id != NULL && id_size > 0u) {
        const char *id = json_find_value_n(json, len, "device_id");
        if (id == NULL || !json_parse_string_n(id, end, device_id, id_size)) {
            device_id[0] = '\0';
        }
    }
    return 0;
}

int voice_message_parse_bind_code(const char *json, char *code, size_t code_size,
                                  int32_t *expires_in)
{
    if (json == NULL || code == NULL || code_size < VOICE_MESSAGE_BIND_CODE_LEN + 1u) {
        return -1;
    }
    const size_t len = strlen(json);
    const char *end = json + len;
    const char *cv = json_find_value_n(json, len, "code");
    if (cv == NULL || !json_parse_string_n(cv, end, code, code_size) ||
        !voice_message_valid_bind_code(code)) {
        return -1;
    }
    int32_t ttl = (int32_t)VOICE_MESSAGE_BIND_TTL_S;
    const char *ev = json_find_value_n(json, len, "expires_in");
    int64_t parsed = 0;
    if (ev != NULL && json_parse_int_n(ev, end, &parsed) && parsed > 0 && parsed < 86400) {
        ttl = (int32_t)parsed;
    }
    if (expires_in != NULL) {
        *expires_in = ttl;
    }
    return 0;
}

int voice_message_parse_bind_status(const char *json, bool *bound, int32_t *parent_count)
{
    if (json == NULL || bound == NULL) {
        return -1;
    }
    const size_t len = strlen(json);
    const char *end = json + len;
    const char *bv = json_find_value_n(json, len, "bound");
    if (bv == NULL || !json_parse_bool_n(bv, end, bound)) {
        return -1;
    }
    int32_t count = 0;
    const char *pv = json_find_value_n(json, len, "parent_count");
    int64_t parsed = 0;
    if (pv != NULL && json_parse_int_n(pv, end, &parsed) && parsed >= 0 && parsed < 100000) {
        count = (int32_t)parsed;
    }
    if (parent_count != NULL) {
        *parent_count = count;
    }
    return 0;
}

int voice_message_parse_upload(const char *json, int32_t *id)
{
    if (json == NULL || id == NULL) {
        return -1;
    }
    const size_t len = strlen(json);
    const char *end = json + len;
    const char *iv = json_find_value_n(json, len, "id");
    int64_t parsed = 0;
    if (iv == NULL || !json_parse_int_n(iv, end, &parsed) || parsed <= 0 || parsed > INT32_MAX) {
        return -1;
    }
    *id = (int32_t)parsed;
    return 0;
}

int voice_message_parse_unread(const char *json, voice_message_item_t *items, size_t cap,
                               size_t *count, int32_t *unread_count)
{
    if (json == NULL || items == NULL || count == NULL || unread_count == NULL) {
        return -1;
    }
    const size_t len = strlen(json);
    const char *end = json + len;
    const char *uc = json_find_value_n(json, len, "unread_count");
    int64_t unread = 0;
    if (uc == NULL || !json_parse_int_n(uc, end, &unread) || unread < 0 || unread > 1000000) {
        return -1;
    }
    const char *arr = json_find_value_n(json, len, "messages");
    if (arr == NULL || arr >= end || *arr != '[') {
        return -1;
    }
    const char *p = arr + 1;
    size_t stored = 0;
    while (p < end) {
        p = json_skip_ws(p, end);
        if (p >= end) {
            return -1;
        }
        if (*p == ']') {
            *count = stored;
            *unread_count = (int32_t)unread;
            return 0;
        }
        if (*p == ',') {
            p++;
            continue;
        }
        if (*p != '{') {
            return -1;
        }
        const char *obj = p;
        const char *q = p;
        int depth = 0;
        bool in_str = false;
        bool esc = false;
        while (q < end) {
            char c = *q++;
            if (in_str) {
                if (esc) {
                    esc = false;
                } else if (c == '\\') {
                    esc = true;
                } else if (c == '"') {
                    in_str = false;
                }
            } else if (c == '"') {
                in_str = true;
            } else if (c == '{') {
                depth++;
            } else if (c == '}') {
                depth--;
                if (depth == 0) {
                    break;
                }
            }
        }
        if (depth != 0) {
            return -1;
        }
        const size_t olen = (size_t)(q - obj);
        if (stored < cap) {
            voice_message_item_t *it = &items[stored];
            memset(it, 0, sizeof(*it));
            const char *v = json_find_value_n(obj, olen, "id");
            int64_t idv = 0;
            if (v == NULL || !json_parse_int_n(v, q, &idv) || idv <= 0 || idv > INT32_MAX) {
                return -1;
            }
            it->id = (int32_t)idv;
            v = json_find_value_n(obj, olen, "created_at");
            int64_t cav = 0;
            if (v != NULL && json_parse_int_n(v, q, &cav)) {
                it->created_at = cav;
            }
            v = json_find_value_n(obj, olen, "read");
            bool rv = false;
            if (v != NULL) {
                (void)json_parse_bool_n(v, q, &rv);
            }
            it->read = rv;
            stored++;
        }
        p = q;
    }
    return -1;
}

bool voice_message_http_body_fits(int64_t content_length, size_t buf_size)
{
    if (content_length < 0) {
        return true; /* unknown length: caller grows/probes the body */
    }
    if (buf_size == 0u) {
        return false;
    }
    return (uint64_t)content_length + 1u <= (uint64_t)buf_size;
}

bool voice_message_http_body_complete(size_t received, int64_t content_length)
{
    if (content_length < 0) {
        return true;
    }
    return (int64_t)received == content_length;
}

/* ------------------------------------------------------------------ */
/* Unread queue                                                       */
/* ------------------------------------------------------------------ */

void voice_message_queue_init(voice_message_queue_t *q)
{
    if (q != NULL) {
        memset(q, 0, sizeof(*q));
    }
}

void voice_message_queue_clear(voice_message_queue_t *q)
{
    if (q != NULL) {
        memset(q, 0, sizeof(*q));
    }
}

void voice_message_queue_clear_unread(voice_message_queue_t *q)
{
    if (q != NULL) {
        memset(q, 0, sizeof(*q));
    }
}

static void queue_sort(voice_message_item_t *items, size_t count)
{
    for (size_t i = 1; i < count; i++) {
        voice_message_item_t key = items[i];
        size_t j = i;
        while (j > 0 && items[j - 1].id > key.id) {
            items[j] = items[j - 1];
            j--;
        }
        items[j] = key;
    }
}

static bool queue_has_pending_id(const voice_message_queue_t *q, int32_t id)
{
    for (size_t i = 0; i < q->read_pending_count; i++) {
        if (q->read_pending_ids[i] == id) {
            return true;
        }
    }
    return false;
}

bool voice_message_queue_apply_unread(voice_message_queue_t *q,
                                      const voice_message_item_t *items, size_t count,
                                      int32_t unread_count)
{
    if (q == NULL) {
        return false;
    }
    voice_message_queue_t next;
    memset(&next, 0, sizeof(next));
    next.read_pending_count = q->read_pending_count;
    if (next.read_pending_count > VOICE_MESSAGE_QUEUE_CAP) {
        next.read_pending_count = VOICE_MESSAGE_QUEUE_CAP;
    }
    memcpy(next.read_pending_ids, q->read_pending_ids,
           next.read_pending_count * sizeof(next.read_pending_ids[0]));

    for (size_t i = 0; i < count && next.count < VOICE_MESSAGE_QUEUE_CAP; i++) {
        if (items[i].id <= 0 || queue_has_pending_id(&next, items[i].id)) {
            continue;
        }
        bool dup = false;
        for (size_t j = 0; j < next.count; j++) {
            if (next.items[j].id == items[i].id) {
                dup = true;
                break;
            }
        }
        if (!dup) {
            next.items[next.count++] = items[i];
        }
    }
    queue_sort(next.items, next.count);

    int32_t unread = unread_count;
    for (size_t i = 0; i < next.read_pending_count && unread > 0; i++) {
        unread--;
    }
    if (unread < (int32_t)next.count) {
        unread = (int32_t)next.count;
    }
    if (next.count == 0u && unread > 0) {
        /* The server contract returns every unread message; an empty list with
         * a positive count cannot be replayed, so do not leave the UI stuck. */
        unread = 0;
    }
    next.unread_count = unread;

    bool changed = q->count != next.count || q->unread_count != next.unread_count;
    if (!changed) {
        for (size_t i = 0; i < next.count; i++) {
            if (q->items[i].id != next.items[i].id) {
                changed = true;
                break;
            }
        }
    }
    *q = next;
    return changed;
}

const voice_message_item_t *voice_message_queue_oldest_unread(const voice_message_queue_t *q)
{
    if (q == NULL || q->count == 0u) {
        return NULL;
    }
    return &q->items[0];
}

const voice_message_item_t *voice_message_queue_latest_unread(const voice_message_queue_t *q)
{
    if (q == NULL || q->count == 0u) {
        return NULL;
    }
    return &q->items[q->count - 1u];
}

void voice_message_play_retry_reset(voice_message_play_retry_t *retry)
{
    if (retry != NULL) {
        memset(retry, 0, sizeof(*retry));
    }
}

bool voice_message_play_retry_on_failure(voice_message_play_retry_t *retry, int32_t id)
{
    if (retry == NULL || id <= 0) {
        return false;
    }
    if (retry->message_id != id) {
        retry->message_id = id;
        retry->failures = 0u;
    }
    if (retry->failures < VOICE_MESSAGE_PLAY_MAX_CONSECUTIVE_FAILURES) {
        retry->failures++;
    }
    return retry->failures < VOICE_MESSAGE_PLAY_MAX_CONSECUTIVE_FAILURES;
}

bool voice_message_queue_mark_read(voice_message_queue_t *q, int32_t id)
{
    if (q == NULL || id <= 0) {
        return false;
    }
    for (size_t i = 0; i < q->count; i++) {
        if (q->items[i].id == id) {
            for (size_t j = i + 1; j < q->count; j++) {
                q->items[j - 1] = q->items[j];
            }
            q->count--;
            if (q->unread_count > 0) {
                q->unread_count--;
            }
            if (!queue_has_pending_id(q, id) && q->read_pending_count < VOICE_MESSAGE_QUEUE_CAP) {
                q->read_pending_ids[q->read_pending_count++] = id;
            }
            return true;
        }
    }
    return false;
}

bool voice_message_queue_pending_read(const voice_message_queue_t *q, int32_t *id)
{
    if (q == NULL || id == NULL || q->read_pending_count == 0u) {
        return false;
    }
    *id = q->read_pending_ids[0];
    return true;
}

void voice_message_queue_read_confirmed(voice_message_queue_t *q, int32_t id)
{
    if (q == NULL) {
        return;
    }
    if (id <= 0) {
        q->read_pending_count = 0;
        return;
    }
    for (size_t i = 0; i < q->read_pending_count; i++) {
        if (q->read_pending_ids[i] == id) {
            for (size_t j = i + 1; j < q->read_pending_count; j++) {
                q->read_pending_ids[j - 1] = q->read_pending_ids[j];
            }
            q->read_pending_count--;
            return;
        }
    }
}

int32_t voice_message_queue_unread(const voice_message_queue_t *q)
{
    return q != NULL ? q->unread_count : 0;
}

bool voice_message_queue_has_pending_read(const voice_message_queue_t *q)
{
    return q != NULL && q->read_pending_count > 0u;
}

voice_message_rec_cmd_t voice_message_record_command_resolve(bool cmd_start, bool cmd_stop,
                                                              bool *stop_requested)
{
    bool local_stop = false;
    if (stop_requested == NULL) {
        stop_requested = &local_stop;
    }
    if (cmd_stop) {
        /* Release always wins over a start in the same batch: stop any active
         * recording, and do not begin a new one from the delayed start. */
        *stop_requested = false;
        return VOICE_MESSAGE_REC_CMD_STOP;
    }
    if (cmd_start) {
        if (*stop_requested) {
            *stop_requested = false;
            return VOICE_MESSAGE_REC_CMD_NONE;
        }
        return VOICE_MESSAGE_REC_CMD_START;
    }
    return VOICE_MESSAGE_REC_CMD_NONE;
}

/* ------------------------------------------------------------------ */
/* MP3 header parsing                                                 */
/* ------------------------------------------------------------------ */

static const uint16_t k_bitrate_mpeg1_l3[16] = {
    0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 0,
};
static const uint16_t k_bitrate_mpeg2_l3[16] = {
    0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160, 0,
};
static const uint32_t k_samplerate_mpeg1[3] = {44100u, 48000u, 32000u};
static const uint32_t k_samplerate_mpeg2[3] = {22050u, 24000u, 16000u};
static const uint32_t k_samplerate_mpeg25[3] = {11025u, 12000u, 8000u};

int voice_message_mp3_parse_header(const uint8_t *data, size_t len,
                                   voice_message_mp3_frame_t *out)
{
    if (data == NULL || out == NULL || len < 4u) {
        return 0;
    }
    if (data[0] != 0xFFu || (data[1] & 0xE0u) != 0xE0u) {
        return 0;
    }
    const uint8_t ver_bits = (uint8_t)((data[1] >> 3) & 0x03u);
    if (ver_bits == 1u) {
        return 0;
    }
    const uint8_t layer_bits = (uint8_t)((data[1] >> 1) & 0x03u);
    if (layer_bits != 1u) { /* only Layer III supported */
        return 0;
    }
    const uint8_t br_idx = (uint8_t)((data[2] >> 4) & 0x0Fu);
    if (br_idx == 0u || br_idx == 15u) {
        return 0;
    }
    const uint8_t sr_idx = (uint8_t)((data[2] >> 2) & 0x03u);
    if (sr_idx == 3u) {
        return 0;
    }
    const uint8_t pad = (uint8_t)((data[2] >> 1) & 0x01u);
    const uint8_t chan_mode = (uint8_t)((data[3] >> 6) & 0x03u);

    uint8_t version = 0;
    uint32_t sample_rate = 0;
    uint16_t bitrate_kbps = 0;
    uint16_t samples_per_frame = 0;
    uint32_t samples_per_byte = 0;
    if (ver_bits == 3u) {
        version = 1u;
        sample_rate = k_samplerate_mpeg1[sr_idx];
        bitrate_kbps = k_bitrate_mpeg1_l3[br_idx];
        samples_per_frame = 1152u;
        samples_per_byte = 144u;
    } else if (ver_bits == 2u) {
        version = 2u;
        sample_rate = k_samplerate_mpeg2[sr_idx];
        bitrate_kbps = k_bitrate_mpeg2_l3[br_idx];
        samples_per_frame = 576u;
        samples_per_byte = 72u;
    } else {
        version = 25u;
        sample_rate = k_samplerate_mpeg25[sr_idx];
        bitrate_kbps = k_bitrate_mpeg2_l3[br_idx];
        samples_per_frame = 576u;
        samples_per_byte = 72u;
    }
    if (sample_rate == 0u || bitrate_kbps == 0u) {
        return 0;
    }
    const uint32_t frame_bytes =
        (samples_per_byte * (uint32_t)bitrate_kbps * 1000u) / sample_rate + pad;
    if (frame_bytes < 4u || frame_bytes > 2881u) {
        return 0;
    }
    out->sample_rate = sample_rate;
    out->bitrate_bps = (uint32_t)bitrate_kbps * 1000u;
    out->frame_bytes = (uint16_t)frame_bytes;
    out->samples_per_frame = samples_per_frame;
    out->channels = (chan_mode == 3u) ? 1u : 2u;
    out->layer = 3u;
    out->version = version;
    return 1;
}

int voice_message_mp3_find_frame(const uint8_t *data, size_t len, size_t start,
                                 voice_message_mp3_frame_t *out)
{
    if (data == NULL || out == NULL || start >= len) {
        return -1;
    }
    for (size_t i = start; i + 4u <= len; i++) {
        if (voice_message_mp3_parse_header(data + i, len - i, out)) {
            return (int)i;
        }
    }
    return -1;
}

/* ------------------------------------------------------------------ */
/* PCM resampler                                                      */
/* ------------------------------------------------------------------ */

size_t voice_message_resample_mono16(const int16_t *in, size_t in_count, uint32_t in_rate,
                                     uint32_t out_rate, int16_t *out, size_t out_cap)
{
    if (in == NULL || out == NULL || in_rate == 0u || out_rate == 0u || in_count == 0u ||
        out_cap == 0u) {
        return 0u;
    }
    size_t out_count = (size_t)(((uint64_t)in_count * out_rate) / in_rate);
    if (out_count == 0u) {
        return 0u;
    }
    if (out_count > out_cap) {
        out_count = out_cap;
    }
    for (size_t i = 0; i < out_count; i++) {
        const uint64_t num = (uint64_t)i * in_rate;
        size_t idx = (size_t)(num / out_rate);
        const uint32_t frac = (uint32_t)(((num % out_rate) * 65536u) / out_rate);
        if (idx >= in_count) {
            idx = in_count - 1u;
        }
        const int32_t a = in[idx];
        const int32_t b = (idx + 1u < in_count) ? in[idx + 1u] : a;
        int64_t v = (int64_t)a + (((int64_t)(b - a) * (int64_t)frac) >> 16);
        if (v > 32767) {
            v = 32767;
        } else if (v < -32768) {
            v = -32768;
        }
        out[i] = (int16_t)v;
    }
    return out_count;
}

/* ------------------------------------------------------------------ */
/* Ogg/Opus muxer                                                     */
/* ------------------------------------------------------------------ */

uint32_t voice_message_ogg_crc(const uint8_t *data, size_t len)
{
    uint32_t crc = 0u;
    for (size_t i = 0; i < len; i++) {
        crc ^= (uint32_t)data[i] << 24;
        for (int bit = 0; bit < 8; bit++) {
            if ((crc & 0x80000000u) != 0u) {
                crc = (crc << 1) ^ 0x04C11DB7u;
            } else {
                crc <<= 1;
            }
        }
    }
    return crc;
}

static void put_le16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
}

static void put_le32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static void put_le64(uint8_t *p, uint64_t v)
{
    for (int i = 0; i < 8; i++) {
        p[i] = (uint8_t)((v >> (i * 8)) & 0xFFu);
    }
}

static bool ogg_write_page(voice_message_ogg_t *ogg, uint8_t header_type, uint64_t granule,
                           const uint8_t *payload, size_t payload_len, bool track_audio)
{
    if (ogg == NULL || ogg->failed) {
        return false;
    }
    uint8_t lacing[256];
    size_t segments = 0;
    size_t remaining = payload_len;
    while (remaining >= 255u) {
        lacing[segments++] = 255u;
        remaining -= 255u;
    }
    lacing[segments++] = (uint8_t)remaining;
    if (segments > 255u) {
        ogg->failed = true;
        return false;
    }
    const size_t page_len = 27u + segments + payload_len;
    if (payload_len > 0u && payload == NULL) {
        ogg->failed = true;
        return false;
    }
    if (ogg->cap - ogg->len < page_len) {
        ogg->failed = true;
        return false;
    }
    const size_t offset = ogg->len;
    uint8_t *p = ogg->buf + offset;
    p[0] = 'O';
    p[1] = 'g';
    p[2] = 'g';
    p[3] = 'S';
    p[4] = 0u;
    p[5] = header_type;
    put_le64(p + 6, granule);
    put_le32(p + 14, ogg->serial);
    put_le32(p + 18, ogg->seq);
    put_le32(p + 22, 0u);
    p[26] = (uint8_t)segments;
    memcpy(p + 27, lacing, segments);
    if (payload_len > 0u) {
        memcpy(p + 27 + segments, payload, payload_len);
    }
    const uint32_t crc = voice_message_ogg_crc(p, page_len);
    put_le32(p + 22, crc);
    ogg->len += page_len;
    ogg->seq++;
    if (track_audio) {
        ogg->last_audio_page = offset;
        ogg->last_audio_valid = true;
    }
    return true;
}

bool voice_message_ogg_init(voice_message_ogg_t *ogg, uint8_t *buf, size_t cap, uint32_t serial)
{
    if (ogg == NULL || buf == NULL || cap < 100u) {
        return false;
    }
    memset(ogg, 0, sizeof(*ogg));
    ogg->buf = buf;
    ogg->cap = cap;
    ogg->serial = serial;

    uint8_t head[19];
    memcpy(head, "OpusHead", 8);
    head[8] = 1u; /* version */
    head[9] = 1u; /* mono */
    put_le16(head + 10, (uint16_t)VOICE_MESSAGE_OGG_PRE_SKIP);
    put_le32(head + 12, 16000u);
    put_le16(head + 16, 0u);
    head[18] = 0u;
    if (!ogg_write_page(ogg, 0x02u, 0u, head, sizeof(head), false)) {
        return false;
    }

    static const char vendor[] = "ai-passport";
    uint8_t tags[8 + 4 + sizeof(vendor) - 1 + 4];
    memcpy(tags, "OpusTags", 8);
    put_le32(tags + 8, (uint32_t)(sizeof(vendor) - 1));
    memcpy(tags + 12, vendor, sizeof(vendor) - 1);
    put_le32(tags + 12 + sizeof(vendor) - 1, 0u);
    return ogg_write_page(ogg, 0x00u, 0u, tags, sizeof(tags), false);
}

bool voice_message_ogg_add_frame(voice_message_ogg_t *ogg, const uint8_t *frame, size_t len)
{
    if (ogg == NULL || frame == NULL || len == 0u || len > VOICE_MESSAGE_OPUS_FRAME_MAX ||
        ogg->failed) {
        return false;
    }
    const uint64_t granule = (uint64_t)ogg->granule + VOICE_MESSAGE_OGG_GRANULE_PER_FRAME;
    if (!ogg_write_page(ogg, 0x00u, granule, frame, len, true)) {
        return false;
    }
    ogg->granule = (uint32_t)granule;
    return true;
}

bool voice_message_ogg_finish(voice_message_ogg_t *ogg)
{
    if (ogg == NULL || ogg->failed || !ogg->last_audio_valid) {
        return false;
    }
    uint8_t *p = ogg->buf + ogg->last_audio_page;
    p[5] |= 0x04u; /* EOS */
    const size_t segments = p[26];
    size_t payload_len = 0u;
    for (size_t i = 0; i < segments; i++) {
        payload_len += p[27 + i];
    }
    const size_t page_len = 27u + segments + payload_len;
    put_le32(p + 22, 0u);
    const uint32_t crc = voice_message_ogg_crc(p, page_len);
    put_le32(p + 22, crc);
    return true;
}

size_t voice_message_ogg_size(const voice_message_ogg_t *ogg)
{
    return ogg != NULL ? ogg->len : 0u;
}

/* ------------------------------------------------------------------ */
/* Recording state machine                                            */
/* ------------------------------------------------------------------ */

void voice_message_record_init(voice_message_record_t *rec)
{
    if (rec != NULL) {
        memset(rec, 0, sizeof(*rec));
        rec->state = VOICE_MESSAGE_REC_IDLE;
    }
}

void voice_message_record_reset(voice_message_record_t *rec)
{
    voice_message_record_init(rec);
}

bool voice_message_record_start(voice_message_record_t *rec)
{
    if (rec == NULL || rec->state == VOICE_MESSAGE_REC_RECORDING ||
        rec->state == VOICE_MESSAGE_REC_UPLOADING) {
        return false;
    }
    memset(rec, 0, sizeof(*rec));
    rec->state = VOICE_MESSAGE_REC_RECORDING;
    return true;
}

bool voice_message_record_add_frame(voice_message_record_t *rec, size_t frame_len)
{
    if (rec == NULL || rec->state != VOICE_MESSAGE_REC_RECORDING || frame_len == 0u ||
        frame_len > VOICE_MESSAGE_OPUS_FRAME_MAX) {
        return false;
    }
    if (rec->frames >= VOICE_MESSAGE_RECORD_MAX_FRAMES ||
        rec->elapsed_ms + VOICE_MESSAGE_RECORD_FRAME_MS > VOICE_MESSAGE_RECORD_MAX_MS) {
        rec->auto_stopped = true;
        return false;
    }
    rec->frames++;
    rec->elapsed_ms += VOICE_MESSAGE_RECORD_FRAME_MS;
    if (rec->frames >= VOICE_MESSAGE_RECORD_MAX_FRAMES) {
        rec->auto_stopped = true;
    }
    return true;
}

bool voice_message_record_should_auto_stop(const voice_message_record_t *rec)
{
    return rec != NULL && rec->auto_stopped;
}

uint32_t voice_message_record_elapsed_ms(const voice_message_record_t *rec)
{
    return rec != NULL ? rec->elapsed_ms : 0u;
}

void voice_message_record_finish(voice_message_record_t *rec)
{
    if (rec != NULL && rec->state == VOICE_MESSAGE_REC_RECORDING) {
        rec->state = (rec->frames > 0u) ? VOICE_MESSAGE_REC_READY : VOICE_MESSAGE_REC_IDLE;
    }
}

void voice_message_record_failed(voice_message_record_t *rec)
{
    if (rec != NULL && (rec->state == VOICE_MESSAGE_REC_READY ||
                        rec->state == VOICE_MESSAGE_REC_UPLOADING ||
                        rec->state == VOICE_MESSAGE_REC_RECORDING)) {
        rec->state = VOICE_MESSAGE_REC_FAILED;
    }
}

void voice_message_record_uploading(voice_message_record_t *rec)
{
    if (rec != NULL && (rec->state == VOICE_MESSAGE_REC_READY ||
                        rec->state == VOICE_MESSAGE_REC_FAILED)) {
        rec->state = VOICE_MESSAGE_REC_UPLOADING;
    }
}
