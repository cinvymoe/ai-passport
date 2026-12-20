#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Pure C parent-message protocol, queue, recording and container helpers.
 * No ESP-IDF, FreeRTOS or LVGL dependencies so host tests can link this file. */

#define VOICE_MESSAGE_DEVICE_ID_LEN 12u
#define VOICE_MESSAGE_BIND_CODE_LEN 6u
#define VOICE_MESSAGE_BIND_TTL_S 600u
#define VOICE_MESSAGE_QR_URI_MAX 48u
#define VOICE_MESSAGE_URL_MAX 64u
#define VOICE_MESSAGE_QUEUE_CAP 32u

#define VOICE_MESSAGE_RECORD_FRAME_MS 60u
#define VOICE_MESSAGE_RECORD_MAX_MS 15000u
#define VOICE_MESSAGE_RECORD_MAX_FRAMES 250u
#define VOICE_MESSAGE_OGG_MAX_BYTES 40960u
#define VOICE_MESSAGE_OPUS_FRAME_MAX 1275u
#define VOICE_MESSAGE_OGG_GRANULE_PER_FRAME 2880u /* 60 ms at 48 kHz (Ogg Opus granule rate) */
#define VOICE_MESSAGE_OGG_PRE_SKIP 312u

typedef struct {
    int32_t id;
    int64_t created_at;
    bool read;
} voice_message_item_t;

typedef struct {
    voice_message_item_t items[VOICE_MESSAGE_QUEUE_CAP];
    size_t count;
    int32_t unread_count;
    int32_t read_pending_ids[VOICE_MESSAGE_QUEUE_CAP];
    size_t read_pending_count;
} voice_message_queue_t;

/* ---- device identity / bind ---- */
bool voice_message_format_device_id(uint64_t value, char *out, size_t out_size);
bool voice_message_valid_device_id(const char *id);
bool voice_message_valid_bind_code(const char *code);
bool voice_message_format_bind_uri(const char *code, char *out, size_t out_size);
bool voice_message_format_audio_path(int32_t id, char *out, size_t out_size);
bool voice_message_format_read_path(int32_t id, char *out, size_t out_size);

/* ---- JSON response parsing (server responses are compact UTF-8 JSON) ---- */
int voice_message_parse_register(const char *json, char *token, size_t token_size,
                                 char *device_id, size_t id_size);
int voice_message_parse_bind_code(const char *json, char *code, size_t code_size,
                                  int32_t *expires_in);
int voice_message_parse_bind_status(const char *json, bool *bound, int32_t *parent_count);
int voice_message_parse_unread(const char *json, voice_message_item_t *items, size_t cap,
                               size_t *count, int32_t *unread_count);
int voice_message_parse_upload(const char *json, int32_t *id);

/* ---- HTTP response sizing helpers (host-testable) ---- */
bool voice_message_http_body_fits(int64_t content_length, size_t buf_size);
bool voice_message_http_body_complete(size_t received, int64_t content_length);

/* ---- unread queue (ascending id order) ---- */
void voice_message_queue_init(voice_message_queue_t *q);
void voice_message_queue_clear(voice_message_queue_t *q);
bool voice_message_queue_apply_unread(voice_message_queue_t *q,
                                      const voice_message_item_t *items, size_t count,
                                      int32_t unread_count);
const voice_message_item_t *voice_message_queue_oldest_unread(const voice_message_queue_t *q);
const voice_message_item_t *voice_message_queue_latest_unread(const voice_message_queue_t *q);
bool voice_message_queue_mark_read(voice_message_queue_t *q, int32_t id);
bool voice_message_queue_pending_read(const voice_message_queue_t *q, int32_t *id);
void voice_message_queue_read_confirmed(voice_message_queue_t *q, int32_t id);
void voice_message_queue_clear_unread(voice_message_queue_t *q);
int32_t voice_message_queue_unread(const voice_message_queue_t *q);
bool voice_message_queue_has_pending_read(const voice_message_queue_t *q);

/* ---- automatic playback retry after failures ---- */
#define VOICE_MESSAGE_PLAY_MAX_CONSECUTIVE_FAILURES 2u

typedef struct {
    int32_t message_id;
    uint32_t failures;
} voice_message_play_retry_t;

void voice_message_play_retry_reset(voice_message_play_retry_t *retry);
bool voice_message_play_retry_on_failure(voice_message_play_retry_t *retry, int32_t id);

/* ---- recording command ordering (OK release vs delayed start) ---- */
typedef enum {
    VOICE_MESSAGE_REC_CMD_NONE = 0,
    VOICE_MESSAGE_REC_CMD_START,
    VOICE_MESSAGE_REC_CMD_STOP,
} voice_message_rec_cmd_t;

voice_message_rec_cmd_t voice_message_record_command_resolve(bool cmd_start, bool cmd_stop,
                                                              bool *stop_requested);

/* ---- MP3 frame parsing (server TTS is audio/mpeg) ---- */
typedef struct {
    uint32_t sample_rate;
    uint32_t bitrate_bps;
    uint16_t frame_bytes;
    uint16_t samples_per_frame;
    uint8_t channels;
    uint8_t layer;
    uint8_t version; /* 1 = MPEG1, 2 = MPEG2, 25 = MPEG2.5 */
} voice_message_mp3_frame_t;

int voice_message_mp3_parse_header(const uint8_t *data, size_t len,
                                   voice_message_mp3_frame_t *out);
int voice_message_mp3_find_frame(const uint8_t *data, size_t len, size_t start,
                                 voice_message_mp3_frame_t *out);

/* ---- PCM mono 16-bit linear resampler ---- */
size_t voice_message_resample_mono16(const int16_t *in, size_t in_count, uint32_t in_rate,
                                     uint32_t out_rate, int16_t *out, size_t out_cap);

/* ---- Ogg/Opus muxer (one Opus frame per page) ---- */
typedef struct {
    uint8_t *buf;
    size_t cap;
    size_t len;
    uint32_t serial;
    uint32_t seq;
    uint32_t granule;
    size_t last_audio_page;
    bool last_audio_valid;
    bool failed;
} voice_message_ogg_t;

uint32_t voice_message_ogg_crc(const uint8_t *data, size_t len);
bool voice_message_ogg_init(voice_message_ogg_t *ogg, uint8_t *buf, size_t cap, uint32_t serial);
bool voice_message_ogg_add_frame(voice_message_ogg_t *ogg, const uint8_t *frame, size_t len);
bool voice_message_ogg_finish(voice_message_ogg_t *ogg);
size_t voice_message_ogg_size(const voice_message_ogg_t *ogg);

/* ---- recording state machine (15 s cap, 60 ms Opus frames) ---- */
typedef enum {
    VOICE_MESSAGE_REC_IDLE = 0,
    VOICE_MESSAGE_REC_RECORDING,
    VOICE_MESSAGE_REC_READY,
    VOICE_MESSAGE_REC_UPLOADING,
    VOICE_MESSAGE_REC_FAILED,
} voice_message_rec_state_t;

typedef struct {
    voice_message_rec_state_t state;
    uint32_t frames;
    uint32_t elapsed_ms;
    bool auto_stopped;
} voice_message_record_t;

void voice_message_record_init(voice_message_record_t *rec);
bool voice_message_record_start(voice_message_record_t *rec);
bool voice_message_record_add_frame(voice_message_record_t *rec, size_t frame_len);
bool voice_message_record_should_auto_stop(const voice_message_record_t *rec);
uint32_t voice_message_record_elapsed_ms(const voice_message_record_t *rec);
void voice_message_record_finish(voice_message_record_t *rec);
void voice_message_record_failed(voice_message_record_t *rec);
void voice_message_record_uploading(voice_message_record_t *rec);
void voice_message_record_reset(voice_message_record_t *rec);
