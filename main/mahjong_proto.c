/* Mahjong near-field transfer protocol implementation (task T2).
 * Pure C11: no ESP-IDF, no LVGL. See mahjong_proto.h for the wire format. */
#include "mahjong_proto.h"

#include <string.h>

#define MJ_FRAME_FIXED    12u /* magic+version+type+tid+amount+name_len */
#define MJ_FRAME_CRC_LEN  2u
#define MJ_FRAME_MAX      (MJ_FRAME_FIXED + (size_t)MJ_NAME_MAX + MJ_FRAME_CRC_LEN)
#define MJ_ADJUST_FIXED   14u /* magic+version+type+tid16+delta+score+name_len */
#define MJ_ADJUST_MAX     (MJ_ADJUST_FIXED + (size_t)MJ_NAME_MAX + MJ_FRAME_CRC_LEN)
#define MJ_DEDUP_SLOTS    8u

/* CRC16-CCITT: poly 0x1021, init 0xFFFF, MSB-first, no reflection,
 * no final XOR. "123456789" -> 0x29B1 (verified in host test). */
uint16_t mj_crc16_ccitt(const uint8_t *data, size_t len)
{
    uint16_t crc = 0xFFFFu;
    size_t i;

    if (data == NULL) {
        return crc;
    }
    for (i = 0; i < len; i++) {
        unsigned bit;
        crc ^= (uint16_t)((uint16_t)data[i] << 8);
        for (bit = 0; bit < 8u; bit++) {
            if ((crc & 0x8000u) != 0u) {
                crc = (uint16_t)((crc << 1) ^ 0x1021u);
            } else {
                crc = (uint16_t)(crc << 1);
            }
        }
    }
    return crc;
}

size_t mj_frame_encode(const mj_frame_t *f, uint8_t *buf, size_t cap)
{
    size_t name_len;
    size_t total;
    uint16_t crc;

    if (f == NULL || buf == NULL) {
        return 0;
    }
    if (f->type != MJ_FRAME_OFFER && f->type != MJ_FRAME_COMMITTED) {
        return 0;
    }
    if (f->amount <= 0) {
        return 0;
    }

    name_len = 0;
    while (name_len <= MJ_NAME_MAX && f->name[name_len] != '\0') {
        name_len++;
    }
    if (name_len > MJ_NAME_MAX) {
        return 0;
    }

    total = MJ_FRAME_FIXED + name_len + MJ_FRAME_CRC_LEN;
    if (cap < total) {
        return 0;
    }

    buf[0] = (uint8_t)MJ_PROTO_MAGIC;
    buf[1] = (uint8_t)MJ_PROTO_VERSION;
    buf[2] = (uint8_t)f->type;
    buf[3] = (uint8_t)(f->tid & 0xFFu);
    buf[4] = (uint8_t)((f->tid >> 8) & 0xFFu);
    buf[5] = (uint8_t)((f->tid >> 16) & 0xFFu);
    buf[6] = (uint8_t)((f->tid >> 24) & 0xFFu);
    buf[7] = (uint8_t)((uint32_t)f->amount & 0xFFu);
    buf[8] = (uint8_t)(((uint32_t)f->amount >> 8) & 0xFFu);
    buf[9] = (uint8_t)(((uint32_t)f->amount >> 16) & 0xFFu);
    buf[10] = (uint8_t)(((uint32_t)f->amount >> 24) & 0xFFu);
    buf[11] = (uint8_t)name_len;
    if (name_len > 0u) {
        memcpy(&buf[MJ_FRAME_FIXED], f->name, name_len);
    }

    crc = mj_crc16_ccitt(buf, MJ_FRAME_FIXED + name_len);
    buf[MJ_FRAME_FIXED + name_len] = (uint8_t)(crc & 0xFFu);
    buf[MJ_FRAME_FIXED + name_len + 1u] = (uint8_t)((crc >> 8) & 0xFFu);

    return total;
}

bool mj_frame_decode(const uint8_t *buf, size_t len, mj_frame_t *out)
{
    size_t name_len;
    size_t total;
    uint16_t crc_stored;
    uint16_t crc_calc;

    if (buf == NULL || out == NULL) {
        return false;
    }
    if (len < MJ_FRAME_FIXED + MJ_FRAME_CRC_LEN) {
        return false;
    }
    if (buf[0] != (uint8_t)MJ_PROTO_MAGIC) {
        return false;
    }
    if (buf[1] != (uint8_t)MJ_PROTO_VERSION) {
        return false;
    }
    if (buf[2] != (uint8_t)MJ_FRAME_OFFER && buf[2] != (uint8_t)MJ_FRAME_COMMITTED) {
        return false;
    }

    name_len = buf[11];
    if (name_len > (size_t)MJ_NAME_MAX) {
        return false;
    }

    total = MJ_FRAME_FIXED + name_len + MJ_FRAME_CRC_LEN;
    if (len != total) {
        return false;
    }

    crc_stored = (uint16_t)(buf[total - 2u] | ((uint16_t)buf[total - 1u] << 8));
    crc_calc = mj_crc16_ccitt(buf, total - MJ_FRAME_CRC_LEN);
    if (crc_stored != crc_calc) {
        return false;
    }

    out->type = (mj_frame_type_t)buf[2];
    out->tid = (uint32_t)buf[3] |
               ((uint32_t)buf[4] << 8) |
               ((uint32_t)buf[5] << 16) |
               ((uint32_t)buf[6] << 24);
    out->amount = (int32_t)((uint32_t)buf[7] |
                            ((uint32_t)buf[8] << 8) |
                            ((uint32_t)buf[9] << 16) |
                            ((uint32_t)buf[10] << 24));
    if (out->amount <= 0) {
        return false;
    }

    memcpy(out->name, &buf[MJ_FRAME_FIXED], name_len);
    out->name[name_len] = '\0';

    return true;
}

size_t mj_proto_encode_adjust(const mj_adjust_t *a, uint8_t *buf, size_t cap)
{
    size_t name_len;
    size_t total;
    uint16_t crc;

    if (a == NULL || buf == NULL) {
        return 0;
    }

    name_len = 0;
    while (name_len <= MJ_NAME_MAX && a->name[name_len] != '\0') {
        name_len++;
    }
    if (name_len > MJ_NAME_MAX) {
        return 0;
    }

    total = MJ_ADJUST_FIXED + name_len + MJ_FRAME_CRC_LEN;
    if (cap < total) {
        return 0;
    }

    buf[0] = (uint8_t)MJ_PROTO_MAGIC;
    buf[1] = (uint8_t)MJ_PROTO_VERSION;
    buf[2] = (uint8_t)MJ_FRAME_ADJUST;
    buf[3] = (uint8_t)(a->tid & 0xFFu);
    buf[4] = (uint8_t)((a->tid >> 8) & 0xFFu);
    buf[5] = (uint8_t)((uint32_t)a->delta & 0xFFu);
    buf[6] = (uint8_t)(((uint32_t)a->delta >> 8) & 0xFFu);
    buf[7] = (uint8_t)(((uint32_t)a->delta >> 16) & 0xFFu);
    buf[8] = (uint8_t)(((uint32_t)a->delta >> 24) & 0xFFu);
    buf[9] = (uint8_t)((uint32_t)a->score & 0xFFu);
    buf[10] = (uint8_t)(((uint32_t)a->score >> 8) & 0xFFu);
    buf[11] = (uint8_t)(((uint32_t)a->score >> 16) & 0xFFu);
    buf[12] = (uint8_t)(((uint32_t)a->score >> 24) & 0xFFu);
    buf[13] = (uint8_t)name_len;
    if (name_len > 0u) {
        memcpy(&buf[MJ_ADJUST_FIXED], a->name, name_len);
    }

    crc = mj_crc16_ccitt(buf, MJ_ADJUST_FIXED + name_len);
    buf[MJ_ADJUST_FIXED + name_len] = (uint8_t)(crc & 0xFFu);
    buf[MJ_ADJUST_FIXED + name_len + 1u] = (uint8_t)((crc >> 8) & 0xFFu);

    return total;
}

bool mj_proto_decode_adjust(const uint8_t *buf, size_t len, mj_adjust_t *out)
{
    size_t name_len;
    size_t total;
    uint16_t crc_stored;
    uint16_t crc_calc;

    if (buf == NULL || out == NULL) {
        return false;
    }
    if (len < MJ_ADJUST_FIXED + MJ_FRAME_CRC_LEN) {
        return false;
    }
    if (buf[0] != (uint8_t)MJ_PROTO_MAGIC) {
        return false;
    }
    if (buf[1] != (uint8_t)MJ_PROTO_VERSION) {
        return false;
    }
    if (buf[2] != (uint8_t)MJ_FRAME_ADJUST) {
        return false;
    }

    name_len = buf[13];
    if (name_len > (size_t)MJ_NAME_MAX) {
        return false;
    }

    total = MJ_ADJUST_FIXED + name_len + MJ_FRAME_CRC_LEN;
    if (len != total) {
        return false;
    }

    crc_stored = (uint16_t)(buf[total - 2u] | ((uint16_t)buf[total - 1u] << 8));
    crc_calc = mj_crc16_ccitt(buf, total - MJ_FRAME_CRC_LEN);
    if (crc_stored != crc_calc) {
        return false;
    }

    out->tid = (uint16_t)((uint16_t)buf[3] | ((uint16_t)buf[4] << 8));
    out->delta = (int32_t)((uint32_t)buf[5] |
                           ((uint32_t)buf[6] << 8) |
                           ((uint32_t)buf[7] << 16) |
                           ((uint32_t)buf[8] << 24));
    out->score = (int32_t)((uint32_t)buf[9] |
                           ((uint32_t)buf[10] << 8) |
                           ((uint32_t)buf[11] << 16) |
                           ((uint32_t)buf[12] << 24));

    memcpy(out->name, &buf[MJ_ADJUST_FIXED], name_len);
    out->name[name_len] = '\0';

    return true;
}

bool mj_rssi_close_enough(int8_t rssi_dbm)
{
    return rssi_dbm >= MJ_RSSI_THRESHOLD_DBM;
}

/* 8-slot u32 ring with linear search; full ring overwrites the oldest slot. */
static uint32_t mj_dedup_ring[MJ_DEDUP_SLOTS];
static size_t   mj_dedup_write;
static size_t   mj_dedup_count;

void mj_dedup_reset(void)
{
    memset(mj_dedup_ring, 0, sizeof(mj_dedup_ring));
    mj_dedup_write = 0;
    mj_dedup_count = 0;
}

bool mj_dedup_push(uint32_t tid)
{
    size_t i;

    for (i = 0; i < mj_dedup_count; i++) {
        if (mj_dedup_ring[i] == tid) {
            return false; /* duplicate */
        }
    }

    mj_dedup_ring[mj_dedup_write] = tid;
    mj_dedup_write = (mj_dedup_write + 1u) % MJ_DEDUP_SLOTS;
    if (mj_dedup_count < MJ_DEDUP_SLOTS) {
        mj_dedup_count++;
    }
    return true; /* first sighting */
}
