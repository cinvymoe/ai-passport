#include "voice_message_core.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(cond)                                                           \
    do {                                                                      \
        if (!(cond)) {                                                        \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);   \
            return false;                                                     \
        }                                                                     \
    } while (0)

static bool test_device_and_bind_helpers(void)
{
    char id[16];
    CHECK(voice_message_format_device_id(0x0000a1b2c3d4e5f6ull, id, sizeof(id)));
    CHECK(strcmp(id, "a1b2c3d4e5f6") == 0);
    CHECK(voice_message_valid_device_id(id));
    CHECK(!voice_message_valid_device_id("a1b2c3d4e5f"));
    CHECK(!voice_message_valid_device_id("a1b2c3d4e5fg"));
    CHECK(voice_message_valid_bind_code("482913"));
    CHECK(!voice_message_valid_bind_code("48291"));
    CHECK(!voice_message_valid_bind_code("48291a"));

    char uri[VOICE_MESSAGE_QR_URI_MAX];
    CHECK(voice_message_format_bind_uri("482913", uri, sizeof(uri)));
    CHECK(strcmp(uri, "aipassport://bind?code=482913") == 0);
    CHECK(!voice_message_format_bind_uri("48291a", uri, sizeof(uri)));

    char path[VOICE_MESSAGE_URL_MAX];
    CHECK(voice_message_format_audio_path(42, path, sizeof(path)));
    CHECK(strcmp(path, "/api/audio/42") == 0);
    CHECK(voice_message_format_read_path(42, path, sizeof(path)));
    CHECK(strcmp(path, "/api/device/messages/42/read") == 0);
    CHECK(!voice_message_format_audio_path(0, path, sizeof(path)));
    return true;
}

static bool test_parse_register_bind(void)
{
    char token[48];
    char id[16];
    CHECK(voice_message_parse_register(
              "{\"device_id\":\"a1b2c3d4e5f6\",\"device_token\":\"tok_abc123\"}", token,
              sizeof(token), id, sizeof(id)) == 0);
    CHECK(strcmp(token, "tok_abc123") == 0);
    CHECK(strcmp(id, "a1b2c3d4e5f6") == 0);
    CHECK(voice_message_parse_register("{\"error\":\"bad\"}", token, sizeof(token), id,
                                       sizeof(id)) != 0);
    CHECK(voice_message_parse_register("{\"device_token\":\"\"}", token, sizeof(token), id,
                                       sizeof(id)) != 0);
    CHECK(voice_message_parse_register("{bad json", token, sizeof(token), id, sizeof(id)) != 0);

    char code[8];
    int32_t ttl = 0;
    CHECK(voice_message_parse_bind_code("{\"code\":\"482913\",\"expires_in\":600}", code,
                                        sizeof(code), &ttl) == 0);
    CHECK(strcmp(code, "482913") == 0);
    CHECK(ttl == 600);
    CHECK(voice_message_parse_bind_code("{\"code\":\"482913\"}", code, sizeof(code), &ttl) == 0);
    CHECK(ttl == 600);
    CHECK(voice_message_parse_bind_code("{\"code\":\"12345\",\"expires_in\":600}", code,
                                        sizeof(code), &ttl) != 0);

    bool bound = true;
    int32_t parents = 0;
    CHECK(voice_message_parse_bind_status("{\"bound\":false,\"parent_count\":0}", &bound,
                                          &parents) == 0);
    CHECK(!bound && parents == 0);
    CHECK(voice_message_parse_bind_status("{\"bound\":true,\"parent_count\":2}", &bound,
                                          &parents) == 0);
    CHECK(bound && parents == 2);
    CHECK(voice_message_parse_bind_status("{\"bound\":true}", &bound, &parents) == 0);
    CHECK(bound && parents == 0);
    CHECK(voice_message_parse_bind_status("{\"parent_count\":2}", &bound, &parents) != 0);

    int32_t upload_id = 0;
    CHECK(voice_message_parse_upload("{\"id\":34,\"created_at\":1700000000}", &upload_id) == 0);
    CHECK(upload_id == 34);
    CHECK(voice_message_parse_upload("{\"error\":\"nope\"}", &upload_id) != 0);
    return true;
}

static bool test_parse_unread_and_queue(void)
{
    const char *json =
        "{\"unread_count\":3,\"messages\":["
        "{\"id\":12,\"from\":\"parent\",\"text\":\"hello \\\"world\\\" {x}\","
        "\"audio_url\":\"/api/audio/12\",\"created_at\":1700000002,\"read\":false},"
        "{\"id\":7,\"from\":\"parent\",\"text\":\"\\u4f60\\u597d\","
        "\"audio_url\":\"/api/audio/7\",\"created_at\":1700000001,\"read\":false},"
        "{\"id\":9,\"from\":\"parent\",\"text\":\"third\","
        "\"audio_url\":\"/api/audio/9\",\"created_at\":1700000003,\"read\":false}]}";
    voice_message_item_t items[VOICE_MESSAGE_QUEUE_CAP];
    size_t count = 0;
    int32_t unread = 0;
    CHECK(voice_message_parse_unread(json, items, 8, &count, &unread) == 0);
    CHECK(count == 3 && unread == 3);
    CHECK(items[0].id == 12 && items[1].id == 7 && items[2].id == 9);
    CHECK(items[0].created_at == 1700000002);
    CHECK(!items[0].read);

    voice_message_queue_t q;
    voice_message_queue_init(&q);
    CHECK(voice_message_queue_apply_unread(&q, items, count, unread));
    CHECK(q.count == 3 && q.unread_count == 3);
    CHECK(q.items[0].id == 7 && q.items[1].id == 9 && q.items[2].id == 12);
    CHECK(voice_message_queue_oldest_unread(&q)->id == 7);
    CHECK(voice_message_queue_latest_unread(&q)->id == 12);

    /* Re-applying the same list reports no change. */
    CHECK(!voice_message_queue_apply_unread(&q, items, count, unread));

    /* Mark read removes the item and keeps a pending id until confirmed. */
    CHECK(voice_message_queue_mark_read(&q, 7));
    CHECK(q.count == 2 && q.unread_count == 2);
    CHECK(voice_message_queue_has_pending_read(&q));
    CHECK(voice_message_queue_oldest_unread(&q)->id == 9);

    /* A poll that still reports id 7 as unread must not re-queue it. */
    CHECK(!voice_message_queue_apply_unread(&q, items, count, unread));
    CHECK(q.count == 2 && q.unread_count == 2);
    CHECK(q.items[0].id == 9 && q.items[1].id == 12);
    voice_message_queue_read_confirmed(&q, 7);
    CHECK(!voice_message_queue_has_pending_read(&q));

    /* Server now reports only 9 and 12 unread. */
    voice_message_item_t two[2] = {items[2], items[0]};
    CHECK(!voice_message_queue_apply_unread(&q, two, 2, 2));
    CHECK(q.count == 2 && q.unread_count == 2);

    /* Upload success clears every unread message. */
    voice_message_queue_clear_unread(&q);
    CHECK(q.count == 0 && q.unread_count == 0);
    CHECK(voice_message_queue_oldest_unread(&q) == NULL);
    CHECK(voice_message_queue_latest_unread(&q) == NULL);

    /* Queue capacity is bounded but unread count follows the server. */
    voice_message_item_t many[40];
    for (int i = 0; i < 40; i++) {
        memset(&many[i], 0, sizeof(many[i]));
        many[i].id = 61 + i;
    }
    CHECK(voice_message_queue_apply_unread(&q, many, 40, 40));
    CHECK(q.count == VOICE_MESSAGE_QUEUE_CAP);
    CHECK(q.unread_count == 40);
    CHECK(q.items[0].id == 61 && q.items[VOICE_MESSAGE_QUEUE_CAP - 1].id == 92);

    /* Malformed payloads are rejected. */
    CHECK(voice_message_parse_unread("{\"unread_count\":1}", items, 8, &count, &unread) != 0);
    CHECK(voice_message_parse_unread("{\"messages\":[]}", items, 8, &count, &unread) != 0);
    CHECK(voice_message_parse_unread("{\"unread_count\":1,\"messages\":[{\"x\":1}]}", items, 8,
                                     &count, &unread) != 0);
    return true;
}

static bool test_http_body_helpers(void)
{
    CHECK(voice_message_http_body_fits(6143, 6144));
    CHECK(!voice_message_http_body_fits(6144, 6144));
    CHECK(voice_message_http_body_fits(9000, 65536));
    CHECK(!voice_message_http_body_fits(70000, 65536));
    CHECK(voice_message_http_body_fits(-1, 2048));
    CHECK(!voice_message_http_body_fits(0, 0));

    CHECK(voice_message_http_body_complete(9000, 9000));
    CHECK(!voice_message_http_body_complete(6144, 9000));
    CHECK(voice_message_http_body_complete(100, -1));
    return true;
}

static size_t build_large_unread_json(char *buf, size_t cap, size_t messages)
{
    size_t len = (size_t)snprintf(buf, cap, "{\"unread_count\":%zu,\"messages\":[", messages);
    for (size_t i = 0; i < messages; i++) {
        if (len >= cap) {
            return 0;
        }
        len += (size_t)snprintf(buf + len, cap - len,
                                "%s{\"id\":%zu,\"from\":\"parent\",\"text\":\"",
                                i == 0 ? "" : ",", i + 1u);
        for (size_t j = 0; j < 500; j++) {
            if (len + 3 >= cap) {
                return 0;
            }
            memcpy(buf + len, "\xE7\x95\x99", 3); /* 留 */
            len += 3;
        }
        len += (size_t)snprintf(buf + len, cap - len,
                                "\",\"audio_url\":\"/api/audio/%zu\","
                                "\"created_at\":17000000%02zu,\"read\":false}",
                                i + 1u, i);
    }
    if (len + 3 >= cap) {
        return 0;
    }
    memcpy(buf + len, "]}", 3);
    len += 2;
    return len;
}

static bool test_large_unread_json(void)
{
    char *json = malloc(16384);
    CHECK(json != NULL);
    size_t len = build_large_unread_json(json, 16384, 6);
    CHECK(len > 6144 && len < 16384);

    voice_message_item_t items[VOICE_MESSAGE_QUEUE_CAP];
    size_t count = 0;
    int32_t unread = 0;
    CHECK(voice_message_parse_unread(json, items, 8, &count, &unread) == 0);
    CHECK(count == 6 && unread == 6);

    voice_message_queue_t q;
    voice_message_queue_init(&q);
    CHECK(voice_message_queue_apply_unread(&q, items, count, unread));
    CHECK(q.count == 6 && q.unread_count == 6);
    CHECK(q.items[0].id == 1 && q.items[5].id == 6);

    /* A truncated body (as a fixed 6144 B buffer would produce) must fail. */
    json[len - 2] = '\0';
    CHECK(voice_message_parse_unread(json, items, 8, &count, &unread) != 0);
    free(json);

    char *big = malloc(65536);
    CHECK(big != NULL);
    len = build_large_unread_json(big, 65536, VOICE_MESSAGE_QUEUE_CAP);
    CHECK(len > 45000 && len < 65536);
    CHECK(voice_message_parse_unread(big, items, VOICE_MESSAGE_QUEUE_CAP, &count, &unread) == 0);
    CHECK(count == VOICE_MESSAGE_QUEUE_CAP && unread == (int32_t)VOICE_MESSAGE_QUEUE_CAP);
    CHECK(voice_message_queue_apply_unread(&q, items, count, unread));
    CHECK(q.count == VOICE_MESSAGE_QUEUE_CAP && q.unread_count == 32);
    free(big);
    return true;
}

static bool test_queue_multi_pending_and_fallback(void)
{
    voice_message_item_t items[3];
    for (int i = 0; i < 3; i++) {
        memset(&items[i], 0, sizeof(items[i]));
        items[i].id = 7 + i;
    }
    voice_message_queue_t q;
    voice_message_queue_init(&q);
    CHECK(voice_message_queue_apply_unread(&q, items, 3, 3));

    /* Two played messages waiting for POST /read must both stay pending. */
    CHECK(voice_message_queue_mark_read(&q, 7));
    CHECK(voice_message_queue_mark_read(&q, 8));
    CHECK(q.count == 1 && q.unread_count == 1);
    int32_t id = 0;
    CHECK(voice_message_queue_pending_read(&q, &id) && id == 7);

    /* A stale poll still listing 7 and 8 must not re-queue either message. */
    CHECK(!voice_message_queue_apply_unread(&q, items, 3, 3));
    CHECK(q.count == 1 && q.items[0].id == 9 && q.unread_count == 1);

    voice_message_queue_read_confirmed(&q, 7);
    CHECK(voice_message_queue_pending_read(&q, &id) && id == 8);
    voice_message_queue_read_confirmed(&q, 8);
    CHECK(!voice_message_queue_has_pending_read(&q));
    CHECK(!voice_message_queue_pending_read(&q, &id));

    /* unread_count > 0 with an empty messages array falls back to zero. */
    voice_message_queue_t empty;
    voice_message_queue_init(&empty);
    (void)voice_message_queue_apply_unread(&empty, items, 0, 5);
    CHECK(empty.count == 0 && empty.unread_count == 0);
    return true;
}

static bool test_record_command_ordering(void)
{
    bool stop = false;
    CHECK(voice_message_record_command_resolve(false, false, &stop) ==
          VOICE_MESSAGE_REC_CMD_NONE);
    CHECK(!stop);
    CHECK(voice_message_record_command_resolve(true, false, &stop) ==
          VOICE_MESSAGE_REC_CMD_START);
    CHECK(voice_message_record_command_resolve(false, true, &stop) ==
          VOICE_MESSAGE_REC_CMD_STOP);
    CHECK(voice_message_record_command_resolve(true, false, &stop) ==
          VOICE_MESSAGE_REC_CMD_START);

    /* Release arriving while the worker was busy: STOP + delayed START in the
     * same batch must stop any active recording and never start a new one. */
    stop = true;
    CHECK(voice_message_record_command_resolve(true, true, &stop) ==
          VOICE_MESSAGE_REC_CMD_STOP);
    CHECK(!stop);

    /* A latched release also cancels a START command processed alone. */
    stop = true;
    CHECK(voice_message_record_command_resolve(true, false, &stop) ==
          VOICE_MESSAGE_REC_CMD_NONE);
    CHECK(!stop);
    CHECK(voice_message_record_command_resolve(true, false, &stop) ==
          VOICE_MESSAGE_REC_CMD_START);

    /* STOP then a later START (new long press) is allowed. */
    CHECK(voice_message_record_command_resolve(false, true, &stop) ==
          VOICE_MESSAGE_REC_CMD_STOP);
    CHECK(voice_message_record_command_resolve(true, false, &stop) ==
          VOICE_MESSAGE_REC_CMD_START);
    return true;
}

static bool test_mp3_header_parser(void)
{
    voice_message_mp3_frame_t frame;
    const uint8_t mpeg2_mono[4] = {0xFF, 0xF3, 0x64, 0xC0};
    CHECK(voice_message_mp3_parse_header(mpeg2_mono, sizeof(mpeg2_mono), &frame) == 1);
    CHECK(frame.version == 2);
    CHECK(frame.sample_rate == 24000);
    CHECK(frame.bitrate_bps == 48000);
    CHECK(frame.frame_bytes == 144);
    CHECK(frame.samples_per_frame == 576);
    CHECK(frame.channels == 1);
    CHECK(frame.layer == 3);

    const uint8_t mpeg1_stereo[4] = {0xFF, 0xFB, 0x90, 0x00};
    CHECK(voice_message_mp3_parse_header(mpeg1_stereo, sizeof(mpeg1_stereo), &frame) == 1);
    CHECK(frame.version == 1);
    CHECK(frame.sample_rate == 44100);
    CHECK(frame.bitrate_bps == 128000);
    CHECK(frame.frame_bytes == 417);
    CHECK(frame.samples_per_frame == 1152);
    CHECK(frame.channels == 2);

    const uint8_t padding[4] = {0xFF, 0xF3, 0x66, 0xC0};
    CHECK(voice_message_mp3_parse_header(padding, sizeof(padding), &frame) == 1);
    CHECK(frame.frame_bytes == 145);

    const uint8_t bad_sync[4] = {0x00, 0xF3, 0x64, 0xC0};
    CHECK(voice_message_mp3_parse_header(bad_sync, sizeof(bad_sync), &frame) == 0);
    const uint8_t bad_reserved[4] = {0xFF, 0xFF, 0xFF, 0xFF};
    CHECK(voice_message_mp3_parse_header(bad_reserved, sizeof(bad_reserved), &frame) == 0);
    const uint8_t bad_layer[4] = {0xFF, 0xF1, 0x64, 0xC0};
    CHECK(voice_message_mp3_parse_header(bad_layer, sizeof(bad_layer), &frame) == 0);
    const uint8_t bad_rate[4] = {0xFF, 0xF3, 0x0C, 0xC0};
    CHECK(voice_message_mp3_parse_header(bad_rate, sizeof(bad_rate), &frame) == 0);
    CHECK(voice_message_mp3_parse_header(mpeg2_mono, 3, &frame) == 0);

    uint8_t stream[16];
    memset(stream, 0xAA, sizeof(stream));
    memcpy(stream + 5, mpeg2_mono, sizeof(mpeg2_mono));
    CHECK(voice_message_mp3_find_frame(stream, sizeof(stream), 0, &frame) == 5);
    CHECK(voice_message_mp3_find_frame(stream, sizeof(stream), 6, &frame) == -1);
    return true;
}

static bool test_resampler(void)
{
    const int16_t in24[6] = {0, 3000, 6000, 9000, 12000, 15000};
    int16_t out[16];
    size_t n = voice_message_resample_mono16(in24, 6, 24000, 16000, out, 16);
    CHECK(n == 4);
    CHECK(out[0] == 0);
    CHECK(out[1] == 4500);
    CHECK(out[2] == 9000);
    CHECK(out[3] == 13500);

    const int16_t constant[4] = {1234, 1234, 1234, 1234};
    n = voice_message_resample_mono16(constant, 4, 16000, 24000, out, 16);
    CHECK(n == 6);
    for (size_t i = 0; i < n; i++) {
        CHECK(out[i] == 1234);
    }

    n = voice_message_resample_mono16(in24, 6, 24000, 16000, out, 2);
    CHECK(n == 2);
    n = voice_message_resample_mono16(in24, 6, 24000, 16000, out, 0);
    CHECK(n == 0);
    n = voice_message_resample_mono16(NULL, 6, 24000, 16000, out, 16);
    CHECK(n == 0);
    return true;
}

static bool find_bytes(const uint8_t *buf, size_t len, const char *needle)
{
    const size_t nlen = strlen(needle);
    if (nlen > len) {
        return false;
    }
    for (size_t i = 0; i + nlen <= len; i++) {
        if (memcmp(buf + i, needle, nlen) == 0) {
            return true;
        }
    }
    return false;
}

static bool test_ogg_muxer(void)
{
    CHECK(voice_message_ogg_crc((const uint8_t *)"123456789", 9) == 0x89A1897Fu);
    const uint8_t prefix[10] = {'O', 'p', 'u', 's', 'H', 'e', 'a', 'd', 1, 1};
    CHECK(voice_message_ogg_crc(prefix, sizeof(prefix)) == 0x64E97436u);

    uint8_t buf[4096];
    voice_message_ogg_t ogg;
    CHECK(voice_message_ogg_init(&ogg, buf, sizeof(buf), 0x12345678u));
    CHECK(ogg.len > 0u);
    CHECK(memcmp(buf, "OggS", 4) == 0);
    CHECK(buf[5] == 0x02u); /* BOS */
    CHECK(ogg.seq == 2u);
    CHECK(voice_message_ogg_size(&ogg) == ogg.len);
    CHECK(find_bytes(buf, ogg.len, "OpusHead"));
    CHECK(find_bytes(buf, ogg.len, "OpusTags"));
    CHECK(find_bytes(buf, ogg.len, "ai-passport"));

    const uint8_t f1[3] = {1, 2, 3};
    const uint8_t f2[4] = {4, 5, 6, 7};
    CHECK(voice_message_ogg_add_frame(&ogg, f1, sizeof(f1)));
    CHECK(voice_message_ogg_add_frame(&ogg, f2, sizeof(f2)));
    CHECK(ogg.seq == 4u);
    const size_t before_finish = ogg.len;
    CHECK(voice_message_ogg_finish(&ogg));
    CHECK(ogg.len == before_finish);

    const size_t last = ogg.last_audio_page;
    CHECK(buf[last] == 'O' && buf[last + 1] == 'g' && buf[last + 2] == 'g' &&
          buf[last + 3] == 'S');
    CHECK((buf[last + 5] & 0x04u) != 0u); /* EOS */
    /* Granule of the last page is 2 * 2880 in 48 kHz units. */
    uint64_t granule = 0;
    for (int i = 0; i < 8; i++) {
        granule |= (uint64_t)buf[last + 6 + i] << (i * 8);
    }
    CHECK(granule == 5760u);
    /* Embedded CRC verifies to zero when recalculated with the field zeroed. */
    size_t payload_len = 0u;
    for (size_t i = 0; i < buf[last + 26]; i++) {
        payload_len += buf[last + 27u + i];
    }
    const size_t page_len = 27u + buf[last + 26] + payload_len;
    uint8_t copy[64];
    CHECK(page_len <= sizeof(copy));
    memcpy(copy, buf + last, page_len);
    memset(copy + 22, 0, 4);
    const uint32_t stored_crc = (uint32_t)buf[last + 22] | ((uint32_t)buf[last + 23] << 8) |
                                ((uint32_t)buf[last + 24] << 16) |
                                ((uint32_t)buf[last + 25] << 24);
    CHECK(voice_message_ogg_crc(copy, page_len) == stored_crc);

    /* Invalid frames and small buffers fail cleanly. */
    CHECK(!voice_message_ogg_add_frame(&ogg, f1, 0));
    uint8_t big[VOICE_MESSAGE_OPUS_FRAME_MAX + 1];
    memset(big, 0, sizeof(big));
    CHECK(!voice_message_ogg_add_frame(&ogg, big, sizeof(big)));

    uint8_t small_buf[120];
    voice_message_ogg_t small;
    CHECK(voice_message_ogg_init(&small, small_buf, sizeof(small_buf), 1u));
    CHECK(!voice_message_ogg_add_frame(&small, big, 200));
    CHECK(!voice_message_ogg_finish(&small));

    voice_message_ogg_t empty;
    uint8_t empty_buf[256];
    CHECK(voice_message_ogg_init(&empty, empty_buf, sizeof(empty_buf), 1u));
    CHECK(!voice_message_ogg_finish(&empty));
    return true;
}

static bool test_recording_state(void)
{
    voice_message_record_t rec;
    voice_message_record_init(&rec);
    CHECK(rec.state == VOICE_MESSAGE_REC_IDLE);
    CHECK(voice_message_record_start(&rec));
    CHECK(rec.state == VOICE_MESSAGE_REC_RECORDING);
    CHECK(!voice_message_record_start(&rec));
    CHECK(voice_message_record_add_frame(&rec, 120));
    CHECK(voice_message_record_elapsed_ms(&rec) == 60);
    CHECK(!voice_message_record_should_auto_stop(&rec));
    CHECK(!voice_message_record_add_frame(&rec, 0));
    CHECK(!voice_message_record_add_frame(&rec, VOICE_MESSAGE_OPUS_FRAME_MAX + 1));

    for (uint32_t i = 1; i < VOICE_MESSAGE_RECORD_MAX_FRAMES; i++) {
        CHECK(voice_message_record_add_frame(&rec, 120));
    }
    CHECK(rec.frames == VOICE_MESSAGE_RECORD_MAX_FRAMES);
    CHECK(voice_message_record_elapsed_ms(&rec) == 15000u);
    CHECK(voice_message_record_should_auto_stop(&rec));
    CHECK(!voice_message_record_add_frame(&rec, 120));

    voice_message_record_finish(&rec);
    CHECK(rec.state == VOICE_MESSAGE_REC_READY);
    voice_message_record_uploading(&rec);
    CHECK(rec.state == VOICE_MESSAGE_REC_UPLOADING);
    voice_message_record_failed(&rec);
    CHECK(rec.state == VOICE_MESSAGE_REC_FAILED);
    CHECK(voice_message_record_start(&rec));
    CHECK(rec.state == VOICE_MESSAGE_REC_RECORDING && rec.frames == 0 && rec.elapsed_ms == 0);

    voice_message_record_finish(&rec);
    CHECK(rec.state == VOICE_MESSAGE_REC_IDLE);
    voice_message_record_reset(&rec);
    CHECK(rec.state == VOICE_MESSAGE_REC_IDLE && !rec.auto_stopped);
    return true;
}

static bool test_play_retry_state(void)
{
    voice_message_play_retry_t retry;
    voice_message_play_retry_reset(&retry);
    CHECK(retry.message_id == 0 && retry.failures == 0u);
    CHECK(!voice_message_play_retry_on_failure(NULL, 9));
    CHECK(!voice_message_play_retry_on_failure(&retry, 0));

    /* The first failure schedules one automatic retry; a second consecutive
     * failure stops automatic retries until the user replays or state changes. */
    CHECK(voice_message_play_retry_on_failure(&retry, 9));
    CHECK(retry.message_id == 9 && retry.failures == 1u);
    CHECK(!voice_message_play_retry_on_failure(&retry, 9));
    CHECK(retry.message_id == 9 && retry.failures == 2u);
    CHECK(!voice_message_play_retry_on_failure(&retry, 9));
    CHECK(retry.failures == VOICE_MESSAGE_PLAY_MAX_CONSECUTIVE_FAILURES);

    /* A different message starts with its own automatic retry budget. */
    CHECK(voice_message_play_retry_on_failure(&retry, 10));
    CHECK(retry.message_id == 10 && retry.failures == 1u);

    /* Reset (success or user replay) restores the retry budget. */
    voice_message_play_retry_reset(&retry);
    CHECK(retry.message_id == 0 && retry.failures == 0u);
    CHECK(voice_message_play_retry_on_failure(&retry, 9));
    CHECK(retry.failures == 1u);
    return true;
}

typedef bool (*test_fn_t)(void);

int main(void)
{
    static const struct {
        const char *name;
        test_fn_t fn;
    } tests[] = {
        {"device_and_bind_helpers", test_device_and_bind_helpers},
        {"parse_register_bind", test_parse_register_bind},
        {"parse_unread_and_queue", test_parse_unread_and_queue},
        {"http_body_helpers", test_http_body_helpers},
        {"large_unread_json", test_large_unread_json},
        {"queue_multi_pending_and_fallback", test_queue_multi_pending_and_fallback},
        {"record_command_ordering", test_record_command_ordering},
        {"mp3_header_parser", test_mp3_header_parser},
        {"resampler", test_resampler},
        {"ogg_muxer", test_ogg_muxer},
        {"recording_state", test_recording_state},
        {"play_retry_state", test_play_retry_state},
    };
    size_t passed = 0;
    for (size_t i = 0; i < sizeof(tests) / sizeof(tests[0]); i++) {
        if (!tests[i].fn()) {
            fprintf(stderr, "test_voice_message_core: %s FAILED\n", tests[i].name);
            return 1;
        }
        passed++;
    }
    printf("test_voice_message_core: %zu tests passed\n", passed);
    return 0;
}
