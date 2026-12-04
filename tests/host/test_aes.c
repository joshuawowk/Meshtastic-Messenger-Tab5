/* Host tests for mt/aes.h: FIPS 197 vectors. */
/* SPDX-License-Identifier: GPL-3.0-only */
#include <stdint.h>
#include <string.h>

#include "mt/aes.h"
#include "test_util.h"

static void hex(const char *s, uint8_t *out)
{
    for (; s[0] && s[1]; s += 2, out++) {
        unsigned v = 0;
        for (int i = 0; i < 2; i++) {
            char c = s[i];
            v = v * 16 + (unsigned)(c <= '9' ? c - '0' : (c | 0x20) - 'a' + 10);
        }
        *out = (uint8_t)v;
    }
}

static void check_vector(const char *key_hex, size_t key_len, const char *pt_hex, const char *ct_hex)
{
    uint8_t key[32], pt[16], expect[16], out[16];
    mt_aes_ctx_t ctx;
    hex(key_hex, key);
    hex(pt_hex, pt);
    hex(ct_hex, expect);
    CHECK_EQ_INT(mt_aes_set_key(&ctx, key, key_len), 0);
    mt_aes_encrypt_block(&ctx, pt, out);
    CHECK(memcmp(out, expect, 16) == 0);
    /* in-place */
    uint8_t buf[16];
    memcpy(buf, pt, 16);
    mt_aes_encrypt_block(&ctx, buf, buf);
    CHECK(memcmp(buf, expect, 16) == 0);
    mt_aes_wipe(&ctx);
}

int main(void)
{
    /* FIPS 197 appendix C.1 (AES-128) and C.3 (AES-256). */
    check_vector("000102030405060708090a0b0c0d0e0f", 16, "00112233445566778899aabbccddeeff",
                 "69c4e0d86a7b0430d8cdb78070b4c55a");
    check_vector("000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f", 32,
                 "00112233445566778899aabbccddeeff", "8ea2b7ca516745bfeafc49904b496089");
    /* FIPS 197 appendix B worked example. */
    check_vector("2b7e151628aed2a6abf7158809cf4f3c", 16, "3243f6a8885a308d313198a2e0370734",
                 "3925841d02dc09fbdc118597196a0b32");
    /* SP 800-38A F.1.5 / F.1.6 ECB-AES256 blocks 1 and 2 (the vectors the firmware test uses too). */
    check_vector("603deb1015ca71be2b73aef0857d77811f352c073b6108d72d9810a30914dff4", 32,
                 "6bc1bee22e409f96e93d7e117393172a", "f3eed1bdb5d2a03c064b5a7e3db181f8");
    check_vector("603deb1015ca71be2b73aef0857d77811f352c073b6108d72d9810a30914dff4", 32,
                 "ae2d8a571e03ac9c9eb76fac45af8e51", "591ccb10d410ed26dc5ba74a31362870");

    /* Key schedule: last round-key word of FIPS 197 appendix A.1 (w43 = b6630ca6) and A.3 (w59 = 706c631e). */
    {
        uint8_t key[32];
        mt_aes_ctx_t ctx;
        hex("2b7e151628aed2a6abf7158809cf4f3c", key);
        CHECK_EQ_INT(mt_aes_set_key(&ctx, key, 16), 0);
        CHECK_EQ_INT(ctx.rounds, 10);
        uint8_t w43[4];
        hex("b6630ca6", w43);
        CHECK(memcmp(&ctx.rk[4 * 43], w43, 4) == 0);
        hex("603deb1015ca71be2b73aef0857d77811f352c073b6108d72d9810a30914dff4", key);
        CHECK_EQ_INT(mt_aes_set_key(&ctx, key, 32), 0);
        CHECK_EQ_INT(ctx.rounds, 14);
        uint8_t w59[4];
        hex("706c631e", w59);
        CHECK(memcmp(&ctx.rk[4 * 59], w59, 4) == 0);
    }

    /* Bad arguments. */
    {
        uint8_t key[32] = {0};
        mt_aes_ctx_t ctx;
        CHECK_EQ_INT(mt_aes_set_key(&ctx, key, 0), -1);
        CHECK_EQ_INT(mt_aes_set_key(&ctx, key, 24), -1);
        CHECK_EQ_INT(mt_aes_set_key(&ctx, key, 15), -1);
        CHECK_EQ_INT(mt_aes_set_key(&ctx, key, 33), -1);
        CHECK_EQ_INT(mt_aes_set_key(&ctx, NULL, 16), -1);
        CHECK_EQ_INT(mt_aes_set_key(NULL, key, 16), -1);
        mt_aes_wipe(NULL);
    }
    TEST_DONE();
}
