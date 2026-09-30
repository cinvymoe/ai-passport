/* Host test for main/mahjong_proto.{c,h} (task T2).
 *
 * Wire format (little-endian):
 *   [0]=0xA5 magic [1]=version(1) [2]=type(1=OFFER,2=COMMITTED)
 *   [3..6]=tid u32 [7..10]=amount i32(>0) [11]=name_len(0..16)
 *   [12..12+n-1]=name UTF-8 (no NUL)
 *   [len-2..len-1]=crc16_ccitt(init 0xFFFF, poly 0x1021) over all prior bytes
 */
#include <assert.h>
#include <string.h>
#include "mahjong_proto.h"

#define FRAME_OFFER_MIN 14u /* 12 header + 0 name + 2 crc */
#define FRAME_MAX       30u

static uint16_t crc_ref(const uint8_t *data, size_t len)
{
    return mj_crc16_ccitt(data, len);
}

static size_t encode_ok(const mj_frame_t *f, uint8_t *buf, size_t cap)
{
    size_t n = mj_frame_encode(f, buf, cap);
    assert(n > 0);
    return n;
}

int main(void)
{
    /* --- CRC16-CCITT (init 0xFFFF) known vector: "123456789" -> 0x29B1 --- */
    {
        const uint8_t check[9] = { '1', '2', '3', '4', '5', '6', '7', '8', '9' };
        assert(mj_crc16_ccitt(check, 9) == 0x29B1u);
        assert(mj_crc16_ccitt(check, 0) == 0xFFFFu); /* empty input = init value */
    }

    /* --- constants --- */
    assert(MJ_PROTO_MAGIC == 0xA5u);
    assert(MJ_PROTO_VERSION == 1u);
    assert(MJ_NAME_MAX == 16);
    assert((int)MJ_RSSI_THRESHOLD_DBM == -15);

    /* --- encode -> decode roundtrip: OFFER, empty name --- */
    {
        mj_frame_t f = { 0 };
        mj_frame_t d = { 0 };
        uint8_t buf[FRAME_MAX];
        size_t n;

        f.type = MJ_FRAME_OFFER;
        f.tid = 0x11223344u;
        f.amount = 7700;
        f.name[0] = '\0';

        memset(buf, 0xEE, sizeof(buf));
        n = encode_ok(&f, buf, sizeof(buf));
        assert(n == FRAME_OFFER_MIN);

        /* byte-level wire layout checks */
        assert(buf[0] == 0xA5u);
        assert(buf[1] == 1u);
        assert(buf[2] == 1u);
        assert(buf[3] == 0x44u && buf[4] == 0x33u && buf[5] == 0x22u && buf[6] == 0x11u);
        assert(buf[7] == 0x14u); /* 7700 = 0x1E14 */
        assert(buf[8] == 0x1Eu && buf[9] == 0x00u && buf[10] == 0x00u);
        assert(buf[11] == 0u);

        assert(mj_frame_decode(buf, n, &d));
        assert(d.type == MJ_FRAME_OFFER);
        assert(d.tid == 0x11223344u);
        assert(d.amount == 7700);
        assert(d.name[0] == '\0');
    }

    /* --- roundtrip: COMMITTED with a name --- */
    {
        mj_frame_t f = { 0 };
        mj_frame_t d = { 0 };
        uint8_t buf[FRAME_MAX];
        size_t n;

        f.type = MJ_FRAME_COMMITTED;
        f.tid = 0xDEADBEEFu;
        f.amount = 12000;
        strcpy(f.name, "MJ-A1B2"); /* 7 chars */

        n = encode_ok(&f, buf, sizeof(buf));
        assert(n == 12u + 7u + 2u);
        assert(buf[2] == 2u);
        assert(buf[11] == 7u);
        assert(memcmp(&buf[12], "MJ-A1B2", 7) == 0);
        /* trailing CRC bytes must be beyond the frame */
        assert(mj_crc16_ccitt(buf, n - 2) ==
               (uint16_t)(buf[n - 2] | ((uint16_t)buf[n - 1] << 8)));

        assert(mj_frame_decode(buf, n, &d));
        assert(d.type == MJ_FRAME_COMMITTED);
        assert(d.tid == 0xDEADBEEFu);
        assert(d.amount == 12000);
        assert(strcmp(d.name, "MJ-A1B2") == 0);
    }

    /* --- roundtrip: exactly 16-byte name (max frame = 30 bytes) --- */
    {
        mj_frame_t f = { 0 };
        mj_frame_t d = { 0 };
        uint8_t buf[FRAME_MAX];
        size_t n;

        f.type = MJ_FRAME_OFFER;
        f.tid = 1u;
        f.amount = 100;
        strcpy(f.name, "ABCDEFGHIJKLMNOP"); /* 16 chars */

        n = encode_ok(&f, buf, sizeof(buf));
        assert(n == FRAME_MAX);
        assert(buf[11] == 16u);

        assert(mj_frame_decode(buf, n, &d));
        assert(d.tid == 1u);
        assert(d.amount == 100);
        assert(strcmp(d.name, "ABCDEFGHIJKLMNOP") == 0);
    }

    /* --- encode: insufficient capacity returns 0 --- */
    {
        mj_frame_t f = { 0 };
        uint8_t buf[FRAME_MAX];
        size_t need;

        f.type = MJ_FRAME_OFFER;
        f.tid = 9u;
        f.amount = 300;
        f.name[0] = '\0';
        need = 12u + 0u + 2u;

        assert(mj_frame_encode(&f, buf, 0) == 0);
        assert(mj_frame_encode(&f, buf, need - 1u) == 0);
        assert(mj_frame_encode(&f, buf, need) == need);

        f.amount = 30000; /* name "" still */
        assert(mj_frame_encode(&f, buf, FRAME_MAX) == FRAME_OFFER_MIN);

        strcpy(f.name, "ABCDEFGHIJKLMNOP"); /* need = 30 */
        assert(mj_frame_encode(&f, buf, FRAME_MAX - 1u) == 0);
        assert(mj_frame_encode(&f, buf, FRAME_MAX) == FRAME_MAX);
    }

    /* --- encode: invalid fields return 0 --- */
    {
        mj_frame_t f = { 0 };
        uint8_t buf[FRAME_MAX];

        f.type = MJ_FRAME_OFFER;
        f.tid = 5u;
        f.amount = 300;

        f.amount = 0;
        assert(mj_frame_encode(&f, buf, sizeof(buf)) == 0);
        f.amount = -100;
        assert(mj_frame_encode(&f, buf, sizeof(buf)) == 0);
        f.amount = 300;

        f.type = (mj_frame_type_t)0;
        assert(mj_frame_encode(&f, buf, sizeof(buf)) == 0);
        f.type = (mj_frame_type_t)3;
        assert(mj_frame_encode(&f, buf, sizeof(buf)) == 0);
    }

    /* --- decode: bad magic / bad version / bad CRC / short frame / bad length --- */
    {
        mj_frame_t f = { 0 };
        mj_frame_t d = { 0 };
        uint8_t buf[FRAME_MAX];
        size_t n;

        f.type = MJ_FRAME_OFFER;
        f.tid = 0x55AA55AAu;
        f.amount = 1000;
        strcpy(f.name, "ABC");
        n = encode_ok(&f, buf, sizeof(buf));
        assert(n == 12u + 3u + 2u);

        /* baseline decode passes */
        assert(mj_frame_decode(buf, n, &d));

        /* bad magic */
        buf[0] ^= 0xFFu;
        assert(!mj_frame_decode(buf, n, &d));
        buf[0] = 0xA5u;

        /* bad version */
        buf[1] = 2u;
        assert(!mj_frame_decode(buf, n, &d));
        buf[1] = 1u;

        /* bad type */
        buf[2] = 0u;
        assert(!mj_frame_decode(buf, n, &d));
        buf[2] = 7u;
        assert(!mj_frame_decode(buf, n, &d));
        buf[2] = 1u;

        /* bad CRC (payload corrupted after CRC was computed) */
        buf[5] ^= 0x01u;
        assert(!mj_frame_decode(buf, n, &d));
        buf[5] ^= 0x01u;

        /* corrupted stored CRC */
        buf[n - 1] ^= 0x80u;
        assert(!mj_frame_decode(buf, n, &d));
        buf[n - 1] ^= 0x80u;
        assert(mj_frame_decode(buf, n, &d));

        /* short and over-long frames */
        assert(!mj_frame_decode(buf, n - 1u, &d));
        assert(!mj_frame_decode(buf, n + 1u, &d));
        assert(!mj_frame_decode(buf, 0u, &d));

        /* name_len larger than 16 (lying header) */
        buf[11] = 17u;
        assert(!mj_frame_decode(buf, n, &d));
        buf[11] = 3u;

        /* truncated buffer with matching smaller length: CRC must fail */
        {
            uint8_t trunc[FRAME_MAX];
            memcpy(trunc, buf, 12u); /* header only, no name/crc */
            trunc[11] = 0u;
            assert(!mj_frame_decode(trunc, 12u, &d));
        }
    }

    /* --- decode: amount <= 0 rejected (CRC made consistent first) --- */
    {
        mj_frame_t d = { 0 };
        uint8_t buf[FRAME_OFFER_MIN];
        uint16_t crc;
        int bad_amount;

        for (bad_amount = 0; bad_amount >= -2000; bad_amount -= 1000) {
            buf[0] = 0xA5u;
            buf[1] = 1u;
            buf[2] = 1u;
            buf[3] = 0x78u; /* tid arbitrary */
            buf[4] = 0x56u;
            buf[5] = 0x34u;
            buf[6] = 0x12u;
            buf[7] = (uint8_t)((uint32_t)bad_amount & 0xFFu);
            buf[8] = (uint8_t)(((uint32_t)bad_amount >> 8) & 0xFFu);
            buf[9] = (uint8_t)(((uint32_t)bad_amount >> 16) & 0xFFu);
            buf[10] = (uint8_t)(((uint32_t)bad_amount >> 24) & 0xFFu);
            buf[11] = 0u;
            crc = crc_ref(buf, 12u);
            buf[12] = (uint8_t)(crc & 0xFFu);
            buf[13] = (uint8_t)(crc >> 8);
            assert(!mj_frame_decode(buf, sizeof(buf), &d));
        }
    }

    /* --- decode: NULL arguments rejected --- */
    {
        mj_frame_t f = { 0 };
        mj_frame_t d = { 0 };
        uint8_t buf[FRAME_OFFER_MIN];

        f.type = MJ_FRAME_COMMITTED;
        f.tid = 2u;
        f.amount = 100;
        assert(mj_frame_encode(NULL, buf, sizeof(buf)) == 0);
        assert(mj_frame_encode(&f, NULL, sizeof(buf)) == 0);
        assert(mj_frame_encode(&f, buf, 2u) == 0);
        assert(!mj_frame_decode(NULL, sizeof(buf), &d));
        assert(mj_frame_encode(&f, buf, sizeof(buf)) == sizeof(buf));
        assert(!mj_frame_decode(buf, sizeof(buf), NULL));
        assert(mj_frame_decode(buf, sizeof(buf), &d));
    }

    /* --- RSSI gate: threshold is inclusive --- */
    assert(mj_rssi_close_enough(-14) == true);
    assert(mj_rssi_close_enough(-15) == true);
    assert(mj_rssi_close_enough(-16) == false);
    assert(mj_rssi_close_enough(0) == true);
    assert(mj_rssi_close_enough(-100) == false);

    /* --- dedup: first push true, immediate repeat false --- */
    mj_dedup_reset();
    assert(mj_dedup_push(0x11111111u) == true);
    assert(mj_dedup_push(0x11111111u) == false);
    assert(mj_dedup_push(0x22222222u) == true);
    assert(mj_dedup_push(0x22222222u) == false);
    assert(mj_dedup_push(0x11111111u) == false); /* still remembered */

    /* --- dedup: 8-slot ring rolls the oldest entry out --- */
    mj_dedup_reset();
    assert(mj_dedup_push(100u) == true);
    assert(mj_dedup_push(101u) == true);
    assert(mj_dedup_push(102u) == true);
    assert(mj_dedup_push(103u) == true);
    assert(mj_dedup_push(104u) == true);
    assert(mj_dedup_push(105u) == true);
    assert(mj_dedup_push(106u) == true);
    assert(mj_dedup_push(107u) == true); /* ring full: 100..107 */

    assert(mj_dedup_push(100u) == false); /* oldest still remembered */
    assert(mj_dedup_push(200u) == true);  /* evicts 100 */
    assert(mj_dedup_push(201u) == true);
    assert(mj_dedup_push(202u) == true);
    assert(mj_dedup_push(203u) == true);
    assert(mj_dedup_push(204u) == true);
    assert(mj_dedup_push(205u) == true);
    assert(mj_dedup_push(206u) == true); /* evicted 100..106 */

    assert(mj_dedup_push(107u) == false); /* still resident */
    assert(mj_dedup_push(100u) == true);  /* rolled out: first again; write evicts 107 */
    assert(mj_dedup_push(200u) == false); /* newer entries kept */
    assert(mj_dedup_push(107u) == true);  /* evicted by the 100 write */

    /* reset clears everything */
    mj_dedup_reset();
    assert(mj_dedup_push(100u) == true);
    assert(mj_dedup_push(200u) == true);

    return 0;
}
