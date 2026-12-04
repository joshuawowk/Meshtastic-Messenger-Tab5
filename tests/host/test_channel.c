/* Host tests for mt/channel.h: PSK expansion and the channel hash byte. SPDX-License-Identifier: GPL-3.0-only */
#include "mt/channel.h"
#include "mt/region.h"
#include "test_util.h"

static void test_expand(void)
{
    uint8_t k[32];
    /* no encryption */
    memset(k, 0x55, 32);
    CHECK_EQ_INT(mt_channel_expand_psk(NULL, 0, k), 0);
    for (int i = 0; i < 32; i++) CHECK_EQ_INT(k[i], 0);
    const uint8_t idx0[1] = {0};
    CHECK_EQ_INT(mt_channel_expand_psk(idx0, 1, k), 0);

    /* index 1 = default key unchanged */
    const uint8_t idx1[1] = {1};
    CHECK_EQ_INT(mt_channel_expand_psk(idx1, 1, k), 16);
    CHECK(memcmp(k, mt_default_psk, 16) == 0);
    CHECK_EQ_INT(k[15], 0x01);
    for (int i = 16; i < 32; i++) CHECK_EQ_INT(k[i], 0);
    /* default key bytes as in the protocol notes */
    const uint8_t dk[16] = {0xd4, 0xf1, 0xbb, 0x3a, 0x20, 0x29, 0x07, 0x59, 0xf0, 0xbc, 0xff, 0xab, 0xcf, 0x4e, 0x69, 0x01};
    CHECK(memcmp(mt_default_psk, dk, 16) == 0);

    /* index N: last byte + N - 1 */
    const uint8_t idx2[1] = {2}, idx10[1] = {10}, idx255[1] = {255}, idx0xFF_wrap[1] = {0x91};
    CHECK_EQ_INT(mt_channel_expand_psk(idx2, 1, k), 16);
    CHECK_EQ_INT(k[15], 0x02);
    CHECK(memcmp(k, mt_default_psk, 15) == 0);
    CHECK_EQ_INT(mt_channel_expand_psk(idx10, 1, k), 16);
    CHECK_EQ_INT(k[15], 0x0A);
    CHECK_EQ_INT(mt_channel_expand_psk(idx255, 1, k), 16);
    CHECK_EQ_INT(k[15], 0x01 + 254); /* 0xFF */
    CHECK_EQ_INT(mt_channel_expand_psk(idx0xFF_wrap, 1, k), 16);
    CHECK_EQ_INT(k[15], (0x01 + 0x90) & 0xFF); /* 0x91 */

    /* short keys zero-pad to 16 */
    const uint8_t s5[5] = {1, 2, 3, 4, 5};
    CHECK_EQ_INT(mt_channel_expand_psk(s5, 5, k), 16);
    CHECK(memcmp(k, s5, 5) == 0);
    for (int i = 5; i < 32; i++) CHECK_EQ_INT(k[i], 0);
    const uint8_t s2[2] = {9, 8};
    CHECK_EQ_INT(mt_channel_expand_psk(s2, 2, k), 16);
    uint8_t s15[15];
    memset(s15, 0xAB, 15);
    CHECK_EQ_INT(mt_channel_expand_psk(s15, 15, k), 16);
    CHECK_EQ_INT(k[14], 0xAB);
    CHECK_EQ_INT(k[15], 0);

    /* 16 as is */
    uint8_t s16[16], s17[17], s31[31], s32[32], s33[33];
    for (int i = 0; i < 33; i++) {
        if (i < 16) s16[i] = (uint8_t)(i + 1);
        if (i < 17) s17[i] = (uint8_t)(i + 1);
        if (i < 31) s31[i] = (uint8_t)(i + 1);
        if (i < 32) s32[i] = (uint8_t)(i + 1);
        s33[i] = (uint8_t)(i + 1);
    }
    CHECK_EQ_INT(mt_channel_expand_psk(s16, 16, k), 16);
    CHECK(memcmp(k, s16, 16) == 0);
    for (int i = 16; i < 32; i++) CHECK_EQ_INT(k[i], 0);
    /* 17..31 zero-pad to 32 */
    CHECK_EQ_INT(mt_channel_expand_psk(s17, 17, k), 32);
    CHECK(memcmp(k, s17, 17) == 0);
    for (int i = 17; i < 32; i++) CHECK_EQ_INT(k[i], 0);
    CHECK_EQ_INT(mt_channel_expand_psk(s31, 31, k), 32);
    CHECK_EQ_INT(k[30], 31);
    CHECK_EQ_INT(k[31], 0);
    /* 32 as is */
    CHECK_EQ_INT(mt_channel_expand_psk(s32, 32, k), 32);
    CHECK(memcmp(k, s32, 32) == 0);
    /* errors */
    CHECK_EQ_INT(mt_channel_expand_psk(s33, 33, k), -1);
    CHECK_EQ_INT(mt_channel_expand_psk(NULL, 4, k), -1);
    CHECK_EQ_INT(mt_channel_expand_psk(s5, 5, NULL), -1);
}

static void test_hash(void)
{
    /* XOR("LongFast") = 0x0A and XOR(default key) = 0x02 (computed independently), so the hash is 0x08 */
    uint8_t k[32];
    const uint8_t idx1[1] = {1};
    CHECK_EQ_INT(mt_channel_expand_psk(idx1, 1, k), 16);
    CHECK_EQ_INT(mt_channel_hash("LongFast", k, 16), 0x0A ^ 0x02);
    CHECK_EQ_INT(mt_channel_hash("LongFast", k, 16), 0x08);
    CHECK_EQ_INT(mt_channel_hash("LongFast", NULL, 0), 0x0A);
    CHECK_EQ_INT(mt_channel_hash("", k, 16), 0x02);
    CHECK_EQ_INT(mt_channel_hash(NULL, k, 16), 0x02);
    CHECK_EQ_INT(mt_channel_hash("", NULL, 0), 0);

    /* default channel through the whole derivation: empty stored name under LongFast, psk byte 1 */
    mt_channel_keys_t c;
    CHECK_EQ_INT(mt_channel_derive(&c, "", MT_PRESET_LONG_FAST, idx1, 1), 0);
    CHECK_EQ_INT(c.hash, 0x08);
    CHECK_EQ_INT(c.key_len, 16);
    CHECK(memcmp(c.key, mt_default_psk, 16) == 0);
    CHECK_EQ_INT(mt_channel_derive(&c, NULL, MT_PRESET_LONG_FAST, idx1, 1), 0);
    CHECK_EQ_INT(c.hash, 0x08);
    /* the same channel written out */
    CHECK_EQ_INT(mt_channel_derive(&c, "LongFast", MT_PRESET_LONG_FAST, idx1, 1), 0);
    CHECK_EQ_INT(c.hash, 0x08);

    /* other presets with the default key: hash of each display name ^ 0x02 (XOR of the name bytes computed here
     * by an independent loop over the literal) */
    static const struct { int preset; const char *name; } names[] = {
        {MT_PRESET_LONG_SLOW, "LongSlow"}, {MT_PRESET_LONG_MODERATE, "LongMod"}, {MT_PRESET_MEDIUM_FAST, "MediumFast"},
        {MT_PRESET_SHORT_TURBO, "ShortTurbo"}};
    for (size_t i = 0; i < sizeof names / sizeof names[0]; i++) {
        uint8_t x = 0;
        for (const char *p = names[i].name; *p; p++) x ^= (uint8_t)*p;
        CHECK_EQ_INT(mt_channel_derive(&c, "", names[i].preset, idx1, 1), 0);
        CHECK_EQ_INT(c.hash, x ^ 0x02);
    }
    /* "LongMod" by hand: 4C 6F 6E 67 4D 6F 64 -> 4C^6F = 23, ^6E = 4D, ^67 = 2A, ^4D = 67, ^6F = 08, ^64 = 6C; ^02 = 6E */
    CHECK_EQ_INT(mt_channel_derive(&c, "", MT_PRESET_LONG_MODERATE, idx1, 1), 0);
    CHECK_EQ_INT(c.hash, 0x6E);

    /* a custom name and a custom 32-byte key: name "Mesh" = 4D 65 73 68 -> 4D^65 = 28, ^73 = 5B, ^68 = 33 */
    uint8_t key32[32];
    for (int i = 0; i < 32; i++) key32[i] = (uint8_t)(i * 3 + 1);
    uint8_t xk = 0;
    for (int i = 0; i < 32; i++) xk ^= key32[i];
    CHECK_EQ_INT(mt_channel_derive(&c, "Mesh", MT_PRESET_LONG_FAST, key32, 32), 0);
    CHECK_EQ_INT(c.key_len, 32);
    CHECK_EQ_INT(c.hash, 0x33 ^ xk);
    CHECK_EQ_INT(xk, 0x40); /* 1,4,7,...,94 XORed, value from an independent script */
    CHECK_EQ_INT(c.hash, 0x73);
    /* the stored name wins over the preset */
    CHECK_EQ_INT(mt_channel_derive(&c, "Mesh", MT_PRESET_SHORT_FAST, key32, 32), 0);
    CHECK_EQ_INT(c.hash, 0x73);

    /* short key: the padding zeros do not change the XOR, the length used is 16 */
    const uint8_t s3[3] = {0x11, 0x22, 0x44};
    CHECK_EQ_INT(mt_channel_derive(&c, "Mesh", MT_PRESET_LONG_FAST, s3, 3), 0);
    CHECK_EQ_INT(c.key_len, 16);
    CHECK_EQ_INT(c.hash, 0x33 ^ 0x11 ^ 0x22 ^ 0x44);
    /* no encryption: name only */
    CHECK_EQ_INT(mt_channel_derive(&c, "Mesh", MT_PRESET_LONG_FAST, NULL, 0), 0);
    CHECK_EQ_INT(c.key_len, 0);
    CHECK_EQ_INT(c.hash, 0x33);
    /* the legacy name "Default" is the empty name */
    CHECK_EQ_INT(mt_channel_derive(&c, "Default", MT_PRESET_LONG_FAST, idx1, 1), 0);
    CHECK_EQ_INT(c.hash, 0x08);
    /* errors */
    uint8_t big[33] = {0};
    CHECK_EQ_INT(mt_channel_derive(&c, "x", MT_PRESET_LONG_FAST, big, 33), -1);
    CHECK_EQ_INT(mt_channel_derive(NULL, "x", MT_PRESET_LONG_FAST, big, 1), -1);
}

int main(void)
{
    test_expand();
    test_hash();
    TEST_DONE();
}
