/* Mahjong near-field transfer protocol (task T2).
 *
 * Pure C11 module: no ESP-IDF, no LVGL. Host-compilable.
 *
 * Wire format (little-endian), OFFER/COMMITTED, max frame 30 bytes:
 *   [0]      0xA5 magic
 *   [1]      version (1)
 *   [2]      type (1 = OFFER, 2 = COMMITTED)
 *   [3..6]   tid, u32 LE (sender random)
 *   [7..10]  amount, i32 LE, always > 0
 *   [11]     name_len, 0..16
 *   [12..12+n-1] name, UTF-8, no NUL terminator
 *   [len-2..len-1] CRC16-CCITT (init 0xFFFF, poly 0x1021)
 *                  over every preceding byte, stored LE
 *
 * ADJUST frames (type 3) use a dedicated layout, max frame 32 bytes:
 *   [0]      0xA5 magic
 *   [1]      version (1)
 *   [2]      type (3)
 *   [3..4]   tid, u16 LE (sender random)
 *   [5..8]   delta, i32 LE, signed, any value
 *   [9..12]  score, i32 LE, signed, any value
 *   [13]     name_len, 0..16
 *   [14..14+n-1] name, UTF-8, no NUL terminator
 *   [len-2..len-1] CRC16-CCITT as above
 */
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#define MJ_PROTO_MAGIC          0xA5u
#define MJ_PROTO_VERSION        1u
#define MJ_NAME_MAX             16
#define MJ_RSSI_THRESHOLD_DBM   (-15)   /* 双机实测+用户标定:1cm 持续 -13 过;20cm 稳态 -25~-30 拒;配合连续 5 帧过滤 */

typedef enum { MJ_FRAME_OFFER = 1, MJ_FRAME_COMMITTED = 2, MJ_FRAME_ADJUST = 3 } mj_frame_type_t;

typedef struct {
    mj_frame_type_t type;
    uint32_t tid;                   /* sender random */
    int32_t  amount;                /* always > 0 */
    char     name[MJ_NAME_MAX + 1]; /* NUL terminated */
} mj_frame_t;

/* Score-adjustment reminder frame (design D2): informational, carries the
 * signed delta and the sender's resulting score. Unlike mj_frame_t the tid
 * is 16-bit and both delta and score may be negative. */
typedef struct {
    uint16_t tid;                   /* sender random, 16-bit */
    int32_t  delta;                 /* signed adjustment amount, any value */
    int32_t  score;                 /* sender's resulting score, any value */
    char     name[MJ_NAME_MAX + 1]; /* NUL terminated */
} mj_adjust_t;

/* Serialize f into buf. Returns total frame size, or 0 on failure
 * (NULL args, invalid type, amount <= 0, or insufficient capacity). */
size_t    mj_frame_encode(const mj_frame_t *f, uint8_t *buf, size_t cap);

/* Parse and validate a frame. Rejects bad magic/version/type, short or
 * over-long buffers, lying name_len, CRC mismatch, and amount <= 0.
 * On success *out is fully populated with a NUL-terminated name. */
bool      mj_frame_decode(const uint8_t *buf, size_t len, mj_frame_t *out);

/* Serialize a into buf using the ADJUST layout. Returns total frame size,
 * or 0 on failure (NULL args, name longer than 16 bytes, or insufficient
 * capacity). delta and score carry any i32 value. */
size_t    mj_proto_encode_adjust(const mj_adjust_t *a, uint8_t *buf, size_t cap);

/* Parse and validate an ADJUST frame. Rejects bad magic/version/type
 * (including OFFER/COMMITTED frames), short or over-long buffers, lying
 * name_len, and CRC mismatch. On success *out is fully populated with a
 * NUL-terminated name. */
bool      mj_proto_decode_adjust(const uint8_t *buf, size_t len, mj_adjust_t *out);

/* CRC16-CCITT, init 0xFFFF, poly 0x1021, no reflection, no final XOR.
 * Known vector: "123456789" -> 0x29B1. */
uint16_t  mj_crc16_ccitt(const uint8_t *data, size_t len);

/* true when rssi_dbm >= MJ_RSSI_THRESHOLD_DBM (threshold inclusive). */
bool      mj_rssi_close_enough(int8_t rssi_dbm);

/* 8-slot tid de-duplication ring. NOT thread-safe: single-task context
 * only; the caller must serialize both functions below. */
void      mj_dedup_reset(void);

/* Record tid in the 8-slot u32 ring. true = first sighting,
 * false = duplicate (tid already in the ring). */
bool      mj_dedup_push(uint32_t tid);
