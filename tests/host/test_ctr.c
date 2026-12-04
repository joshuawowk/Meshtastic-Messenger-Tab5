/* Host tests for mt/ctr.h: SP 800-38A / RFC 3686 vectors through mt_ctr_raw, the 32-bit counter wrap,
 * and the exact nonce layout of the Meshtastic firmware (v2.7.26 CryptoEngine.cpp initNonce). */
/* SPDX-License-Identifier: GPL-3.0-only */
#include <stdint.h>
#include <string.h>

#include "mt/ctr.h"
#include "test_util.h"

static size_t hex(const char *s, uint8_t *out)
{
    size_t n = 0;
    for (; s[0] && s[1]; s += 2, n++) {
        unsigned v = 0;
        for (int i = 0; i < 2; i++) {
            char c = s[i];
            v = v * 16 + (unsigned)(c <= '9' ? c - '0' : (c | 0x20) - 'a' + 10);
        }
        out[n] = (uint8_t)v;
    }
    return n;
}

#define SP800_PT                                                                                                  \
    "6bc1bee22e409f96e93d7e117393172aae2d8a571e03ac9c9eb76fac45af8e5130c81c46a35ce411e5fbc1191a0a52eff69f2445df4f9b17" \
    "ad2b417be66c3710"

/* Run mt_ctr_raw over `pt_hex` and compare with `ct_hex`; also decrypt back and run in place. */
static void raw_vector(const char *key_hex, const char *iv_hex, const char *pt_hex, const char *ct_hex)
{
    uint8_t key[32], iv[16], pt[128], ct[128], out[128];
    size_t key_len = hex(key_hex, key);
    CHECK_EQ_INT(hex(iv_hex, iv), 16);
    size_t n = hex(pt_hex, pt);
    CHECK_EQ_INT(hex(ct_hex, ct), n);
    uint8_t iv_before[16];
    memcpy(iv_before, iv, 16);
    CHECK_EQ_INT(mt_ctr_raw(key, key_len, iv, pt, out, n), 0);
    CHECK(memcmp(out, ct, n) == 0);
    CHECK(memcmp(iv, iv_before, 16) == 0); /* iv untouched */
    CHECK_EQ_INT(mt_ctr_raw(key, key_len, iv, ct, out, n), 0);
    CHECK(memcmp(out, pt, n) == 0);
    memcpy(out, pt, n);
    CHECK_EQ_INT(mt_ctr_raw(key, key_len, iv, out, out, n), 0); /* in place */
    CHECK(memcmp(out, ct, n) == 0);
}

int main(void)
{
    /* SP 800-38A F.5.1 (CTR-AES128) and F.5.5 (CTR-AES256). The counter block starts at ...fcfdfeff, so
     * the low 32 bits go fcfdfeff, fcfdff00, fcfdff01, fcfdff02: they carry inside byte 14/13 but never past
     * byte 12, so the firmware's 32-bit big-endian counter gives the same stream as the standard's 128-bit one. */
    raw_vector("2b7e151628aed2a6abf7158809cf4f3c", "f0f1f2f3f4f5f6f7f8f9fafbfcfdfeff", SP800_PT,
               "874d6191b620e3261bef6864990db6ce9806f66b7970fdff8617187bb9fffdff5ae4df3edbd5d35e5b4f09020db03eab"
               "1e031dda2fbe03d1792170a0f3009cee");
    raw_vector("603deb1015ca71be2b73aef0857d77811f352c073b6108d72d9810a30914dff4", "f0f1f2f3f4f5f6f7f8f9fafbfcfdfeff",
               SP800_PT,
               "601ec313775789a5b7a7f504bbf3d228f443e3ca4d62b59aca84e990cacaf5c52b0930daa23de94ce87017ba2d84988d"
               "dfc9c58db67aada613c2dd08457941a6");
    /* RFC 3686 single-block vectors (the ones the firmware's own test uses); counter field starts at 1. */
    raw_vector("ae6852f8121067cc4bf7a5765577f39e", "00000030000000000000000000000001",
               "53696e676c6520626c6f636b206d7367", "e4095d4fb7a7b3792d6175a3261311b8");
    raw_vector("776beff2851db06f4c8a0542c8696f6c6a81af1eec96b4d37fc1d689e6c1c104", "00000060db5672c97aa8f0b200000001",
               "53696e676c6520626c6f636b206d7367", "145ad01dbf824ec7560863dc71e3e0c0");

    /* Counter wrap: iv ends in fffffffe, byte 11 is 0x7f. Blocks 0..4 use counters fffffffe, ffffffff, 00000000,
     * 00000001, 00000002 and byte 11 stays 0x7f (a full 128-bit increment would make it 0x80 for blocks 2..4).
     * Expected streams computed with an independent script (Python AES-ECB + a 32-bit big-endian counter). */
    {
        const char *pt = "000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f202122232425262728292a2b2c2d2e2f"
                         "303132333435363738393a3b3c3d3e3f404142434445464748494a4b4c4d4e4f";
        raw_vector("2b7e151628aed2a6abf7158809cf4f3c", "62d6b213000000002909007ffffffffe", pt,
                   "c566428b99c31cd14314930b6efb8db0cca9a7aeebf1a8620859562b61ac1bd433142789e7e12ab5e375fe707d330df4"
                   "67406cd67c49ebdde8dd0c1b0d42afd784bddb82ef376919a5d27ccc0e0b59f8");
        raw_vector("603deb1015ca71be2b73aef0857d77811f352c073b6108d72d9810a30914dff4", "62d6b213000000002909007ffffffffe",
                   pt,
                   "f4342168d363b9da21c86f13a598689876ebefd32e461974148657b29be321bdba8733f6be65416a19a92f07393543b8"
                   "11f5bbdda44af24a6103120c70812364b39581e7b9f58e8b52283e8bc3ac6a90");
    }

    /* Nonce layout. Packet id 0x13b2d662 from node 0x0929 (same numbers as the firmware's test_PKC). */
    {
        uint8_t nonce[16], expect[16];
        mt_ctr_init_nonce(nonce, 0x0929, 0x13b2d662, 0);
        hex("62d6b213000000002909000000000000", expect);
        CHECK(memcmp(nonce, expect, 16) == 0);
        /* with an extra nonce (0x2b796a03): it replaces bytes 4..7 */
        mt_ctr_init_nonce(nonce, 0x0929, 0x13b2d662, 0x2b796a03);
        hex("62d6b213036a792b2909000000000000", expect);
        CHECK(memcmp(nonce, expect, 16) == 0);
        /* a full 64-bit packet id: low half at 0..3, high half at 4..7, all little-endian; from at 8..11 */
        mt_ctr_init_nonce(nonce, 0xa1b2c3d4, 0x1122334455667788ULL, 0);
        hex("88776655443322" "11" "d4c3b2a100000000", expect);
        CHECK(memcmp(nonce, expect, 16) == 0);
        /* a non-zero extra nonce overwrites the id's high half, like the firmware's second memcpy */
        mt_ctr_init_nonce(nonce, 0xa1b2c3d4, 0x1122334455667788ULL, 0x01020304);
        hex("88776655" "04030201" "d4c3b2a100000000", expect);
        CHECK(memcmp(nonce, expect, 16) == 0);
        /* extra nonce 0 means "none": the high half of the id survives (initNonce's `if (extraNonce)`) */
        mt_ctr_init_nonce(nonce, 1, 0x0000000500000006ULL, 0);
        hex("06000000" "05000000" "01000000" "00000000", expect);
        CHECK(memcmp(nonce, expect, 16) == 0);
    }

    /* mt_ctr_crypt: channel packet with the default LongFast key (expanded "AQ==": d4f1bb3a...6901). Expected
     * bytes from the independent script described above, with the nonce layout of the firmware. */
    {
        uint8_t key[16], msg[15], ct[15], expect[15], back[15];
        hex("d4f1bb3a20290759f0bcffabcf4e6901", key);
        hex("0801120b68656c6c6f206d65736821", msg);
        CHECK_EQ_INT(mt_ctr_crypt(key, 16, 0x13b2d662, 0x0929, 0, msg, ct, 15), 0);
        hex("46f2ecdfac2adbd70cc57b57ee8c77", expect);
        CHECK(memcmp(ct, expect, 15) == 0);
        CHECK_EQ_INT(mt_ctr_crypt(key, 16, 0x13b2d662, 0x0929, 0, ct, back, 15), 0); /* decrypt == encrypt */
        CHECK(memcmp(back, msg, 15) == 0);
        CHECK_EQ_INT(mt_ctr_crypt(key, 16, 0x13b2d662, 0x0929, 0x2b796a03, msg, ct, 15), 0);
        hex("94e7e2e5c17bcd57c8b9b7dbfbfff1", expect);
        CHECK(memcmp(ct, expect, 15) == 0);
        /* a different packet id or sender gives a different stream */
        CHECK_EQ_INT(mt_ctr_crypt(key, 16, 0x13b2d663, 0x0929, 0, msg, ct, 15), 0);
        CHECK(memcmp(ct, expect, 15) != 0);
    }

    /* Argument checks. */
    {
        uint8_t key[32] = {0}, in[300] = {0}, out[300] = {0}, iv[16] = {0};
        CHECK_EQ_INT(mt_ctr_crypt(key, 24, 1, 1, 0, in, out, 10), -1);
        CHECK_EQ_INT(mt_ctr_crypt(key, 0, 1, 1, 0, in, out, 10), -1);
        CHECK_EQ_INT(mt_ctr_crypt(NULL, 16, 1, 1, 0, in, out, 10), -1);
        CHECK_EQ_INT(mt_ctr_crypt(key, 16, 1, 1, 0, in, out, MT_CTR_MAX_PACKET), 0);
        CHECK_EQ_INT(mt_ctr_crypt(key, 16, 1, 1, 0, in, out, MT_CTR_MAX_PACKET + 1), -1);
        CHECK_EQ_INT(mt_ctr_crypt(key, 32, 1, 1, 0, NULL, out, 10), -1);
        CHECK_EQ_INT(mt_ctr_crypt(key, 32, 1, 1, 0, NULL, NULL, 0), 0); /* empty is fine */
        CHECK_EQ_INT(mt_ctr_raw(key, 16, NULL, in, out, 10), -1);
        CHECK_EQ_INT(mt_ctr_raw(key, 16, iv, in, out, 0), 0);
    }
    TEST_DONE();
}
