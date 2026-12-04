/* Host tests for mt/ccm.h: RFC 3610 packet vectors #1-#3, other parameter sets (checked against an
 * independent implementation), tamper detection and argument validation. */
/* SPDX-License-Identifier: GPL-3.0-only */
#include <stdint.h>
#include <string.h>

#include "mt/ccm.h"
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

static void bytes_seq(uint8_t *p, size_t n, unsigned mul, unsigned add)
{
    for (size_t i = 0; i < n; i++) p[i] = (uint8_t)(i * mul + add);
}

/* One full check: encrypt gives ct/tag, decrypt returns the plaintext, in-place variants agree. */
static void check_ccm(const uint8_t *key, size_t key_len, const uint8_t *nonce, size_t nonce_len, const uint8_t *aad,
                      size_t aad_len, const uint8_t *pt, size_t pt_len, const char *ct_hex, const char *tag_hex,
                      size_t tag_len)
{
    uint8_t ct[512], expect_ct[512], tag[16], expect_tag[16], back[512];
    CHECK_EQ_INT(hex(ct_hex, expect_ct), pt_len);
    CHECK_EQ_INT(hex(tag_hex, expect_tag), tag_len);

    CHECK_EQ_INT(mt_ccm_encrypt(key, key_len, nonce, nonce_len, aad, aad_len, pt, pt_len, ct, tag, tag_len), MT_CCM_OK);
    CHECK(memcmp(ct, expect_ct, pt_len) == 0);
    CHECK(memcmp(tag, expect_tag, tag_len) == 0);

    CHECK_EQ_INT(mt_ccm_decrypt(key, key_len, nonce, nonce_len, aad, aad_len, ct, pt_len, tag, tag_len, back), MT_CCM_OK);
    CHECK(pt_len == 0 || memcmp(back, pt, pt_len) == 0);

    /* in place, both directions */
    uint8_t buf[512], tag2[16];
    if (pt_len) memcpy(buf, pt, pt_len);
    CHECK_EQ_INT(mt_ccm_encrypt(key, key_len, nonce, nonce_len, aad, aad_len, buf, pt_len, buf, tag2, tag_len), MT_CCM_OK);
    CHECK(memcmp(buf, expect_ct, pt_len) == 0);
    CHECK(memcmp(tag2, expect_tag, tag_len) == 0);
    CHECK_EQ_INT(mt_ccm_decrypt(key, key_len, nonce, nonce_len, aad, aad_len, buf, pt_len, tag2, tag_len, buf), MT_CCM_OK);
    CHECK(pt_len == 0 || memcmp(buf, pt, pt_len) == 0);
}

int main(void)
{
    /* RFC 3610 section 8 packet vectors #1-#3: AES-128, 13-byte nonce, 8-byte tag, 8 bytes of AAD. */
    {
        uint8_t key[16], nonce[13], aad[8], pt[32];
        bytes_seq(key, 16, 1, 0xc0);
        bytes_seq(aad, 8, 1, 0);
        hex("00000003020100a0a1a2a3a4a5", nonce);
        bytes_seq(pt, 23, 1, 8);
        check_ccm(key, 16, nonce, 13, aad, 8, pt, 23, "588c979a61c663d2f066d0c2c0f989806d5f6b61dac384",
                  "17e8d12cfdf926e0", 8);
        hex("00000004030201a0a1a2a3a4a5", nonce);
        bytes_seq(pt, 24, 1, 8);
        check_ccm(key, 16, nonce, 13, aad, 8, pt, 24, "72c91a36e135f8cf291ca894085c87e3cc15c439c9e43a3b",
                  "a091d56e10400916", 8);
        hex("00000005040302a0a1a2a3a4a5", nonce);
        bytes_seq(pt, 25, 1, 8);
        check_ccm(key, 16, nonce, 13, aad, 8, pt, 25, "51b1e5f44a197d1da46b0f8e2d282ae871e838bb64da859657",
                  "4adaa76fbd9fb0c5", 8);
    }

    /* The Meshtastic parameter set: AES-256, 13-byte nonce, 8-byte tag, no AAD (expected values computed
     * with an independent CCM implementation, Python "cryptography" AESCCM). */
    {
        uint8_t key[32], nonce[13], pt[37];
        bytes_seq(key, 32, 1, 0);
        bytes_seq(nonce, 13, 1, 0);
        bytes_seq(pt, 37, 1, 100);
        check_ccm(key, 32, nonce, 13, NULL, 0, pt, 37, "7862cd0164c110e3adbdb85f6aab679bcb8a624eea9e17c892079e10219d2bd3eb39e6f365",
                  "3d6d825e661431e9", 8);
    }

    /* Other legal parameters: 7-byte nonce (L = 8), 16-byte tag, 300 bytes of AAD (2-byte length form). */
    {
        uint8_t key[16], nonce[7], aad[300], pt[70];
        bytes_seq(key, 16, 1, 0);
        bytes_seq(nonce, 7, 1, 0);
        bytes_seq(aad, 300, 3, 0);
        bytes_seq(pt, 70, 5, 0);
        check_ccm(key, 16, nonce, 7, aad, 300, pt, 70,
                  "5711b9e3299f1f2c84219dd2a8a741f48f6541c00bfa2b41f9ef3e7b9e39161146a460fdfd08bbb15f672727679cac1dd5d15d"
                  "0db7ad8704a31a37d2e50d88eb5eb1b749c08d",
                  "05897e7a8d13805303b9a0c631fed812", 16);
    }
    /* 10-byte nonce, 4-byte tag, empty message with AAD (authentication only). */
    {
        uint8_t key[16], nonce[10], aad[20];
        bytes_seq(key, 16, 1, 0);
        bytes_seq(nonce, 10, 1, 0);
        bytes_seq(aad, 20, 1, 0);
        check_ccm(key, 16, nonce, 10, aad, 20, NULL, 0, "", "a3685780", 4);
    }
    /* AAD of 0xFF00 bytes uses the 0xFF 0xFE + 32-bit length form. */
    {
        static uint8_t aad[0xFF00];
        uint8_t key[16], nonce[13], pt[20];
        bytes_seq(key, 16, 1, 0);
        bytes_seq(nonce, 13, 1, 0);
        bytes_seq(pt, 20, 1, 0);
        for (size_t i = 0; i < sizeof(aad); i++) aad[i] = (uint8_t)(i * 7 + 1);
        check_ccm(key, 16, nonce, 13, aad, sizeof(aad), pt, 20, "1635b68b570cfc85529e39ac913910d7f3111631",
                  "e0dcd08f9beb03938d507f82", 12);
    }

    /* Tamper tests on the Meshtastic parameter set. */
    {
        uint8_t key[32], nonce[13], pt[40], ct[40], tag[8], out[40], aad[4] = {1, 2, 3, 4};
        bytes_seq(key, 32, 7, 1);
        bytes_seq(nonce, 13, 3, 2);
        bytes_seq(pt, 40, 1, 0);
        CHECK_EQ_INT(mt_ccm_encrypt(key, 32, nonce, 13, NULL, 0, pt, 40, ct, tag, 8), MT_CCM_OK);

        /* flip each ciphertext bit-position byte, each tag byte, the nonce, the key, the AAD */
        for (size_t i = 0; i < 40; i++) {
            uint8_t bad[40];
            memcpy(bad, ct, 40);
            bad[i] ^= 0x01;
            memset(out, 0xaa, sizeof(out));
            CHECK_EQ_INT(mt_ccm_decrypt(key, 32, nonce, 13, NULL, 0, bad, 40, tag, 8, out), MT_CCM_ERR_AUTH);
            for (size_t j = 0; j < 40; j++) CHECK_EQ_INT(out[j], 0); /* no plaintext released */
        }
        for (size_t i = 0; i < 8; i++) {
            uint8_t bad[8];
            memcpy(bad, tag, 8);
            bad[i] ^= 0x80;
            CHECK_EQ_INT(mt_ccm_decrypt(key, 32, nonce, 13, NULL, 0, ct, 40, bad, 8, out), MT_CCM_ERR_AUTH);
        }
        {
            uint8_t n2[13], k2[32];
            memcpy(n2, nonce, 13);
            n2[12] ^= 1;
            CHECK_EQ_INT(mt_ccm_decrypt(key, 32, n2, 13, NULL, 0, ct, 40, tag, 8, out), MT_CCM_ERR_AUTH);
            memcpy(k2, key, 32);
            k2[31] ^= 1;
            CHECK_EQ_INT(mt_ccm_decrypt(k2, 32, nonce, 13, NULL, 0, ct, 40, tag, 8, out), MT_CCM_ERR_AUTH);
        }
        /* truncated ciphertext and a tag-length mismatch */
        CHECK_EQ_INT(mt_ccm_decrypt(key, 32, nonce, 13, NULL, 0, ct, 39, tag, 8, out), MT_CCM_ERR_AUTH);
        CHECK_EQ_INT(mt_ccm_decrypt(key, 32, nonce, 13, NULL, 0, ct, 40, tag, 6, out), MT_CCM_ERR_AUTH);
        /* AAD is authenticated: encrypt with it, fail without it or with a changed byte */
        CHECK_EQ_INT(mt_ccm_encrypt(key, 32, nonce, 13, aad, 4, pt, 40, ct, tag, 8), MT_CCM_OK);
        CHECK_EQ_INT(mt_ccm_decrypt(key, 32, nonce, 13, aad, 4, ct, 40, tag, 8, out), MT_CCM_OK);
        CHECK(memcmp(out, pt, 40) == 0);
        CHECK_EQ_INT(mt_ccm_decrypt(key, 32, nonce, 13, NULL, 0, ct, 40, tag, 8, out), MT_CCM_ERR_AUTH);
        aad[3] ^= 1;
        CHECK_EQ_INT(mt_ccm_decrypt(key, 32, nonce, 13, aad, 4, ct, 40, tag, 8, out), MT_CCM_ERR_AUTH);
    }

    /* Argument validation: nothing is written on a parameter error. */
    {
        uint8_t key[32] = {0}, nonce[16] = {0}, pt[8] = {0}, ct[8], tag[16];
        memset(ct, 0x5a, sizeof(ct));
        CHECK_EQ_INT(mt_ccm_encrypt(key, 24, nonce, 13, NULL, 0, pt, 8, ct, tag, 8), MT_CCM_ERR_PARAM);
        CHECK_EQ_INT(mt_ccm_encrypt(key, 16, nonce, 6, NULL, 0, pt, 8, ct, tag, 8), MT_CCM_ERR_PARAM);
        CHECK_EQ_INT(mt_ccm_encrypt(key, 16, nonce, 14, NULL, 0, pt, 8, ct, tag, 8), MT_CCM_ERR_PARAM);
        CHECK_EQ_INT(mt_ccm_encrypt(key, 16, nonce, 13, NULL, 0, pt, 8, ct, tag, 7), MT_CCM_ERR_PARAM);
        CHECK_EQ_INT(mt_ccm_encrypt(key, 16, nonce, 13, NULL, 0, pt, 8, ct, tag, 2), MT_CCM_ERR_PARAM);
        CHECK_EQ_INT(mt_ccm_encrypt(key, 16, nonce, 13, NULL, 0, pt, 8, ct, tag, 18), MT_CCM_ERR_PARAM);
        CHECK_EQ_INT(mt_ccm_encrypt(key, 16, nonce, 13, NULL, 4, pt, 8, ct, tag, 8), MT_CCM_ERR_PARAM);
        CHECK_EQ_INT(mt_ccm_encrypt(NULL, 16, nonce, 13, NULL, 0, pt, 8, ct, tag, 8), MT_CCM_ERR_PARAM);
        CHECK_EQ_INT(mt_ccm_encrypt(key, 16, NULL, 13, NULL, 0, pt, 8, ct, tag, 8), MT_CCM_ERR_PARAM);
        CHECK_EQ_INT(mt_ccm_encrypt(key, 16, nonce, 13, NULL, 0, NULL, 8, ct, tag, 8), MT_CCM_ERR_PARAM);
        CHECK_EQ_INT(mt_ccm_encrypt(key, 16, nonce, 13, NULL, 0, pt, 8, ct, NULL, 8), MT_CCM_ERR_PARAM);
        CHECK_EQ_INT(mt_ccm_decrypt(key, 16, nonce, 13, NULL, 0, ct, 8, tag, 7, pt), MT_CCM_ERR_PARAM);
        for (int i = 0; i < 8; i++) CHECK_EQ_INT(ct[i], 0x5a);
        /* message length limit: L = 2 allows up to 65535 bytes, 65536 is refused (size_t is 64-bit here) */
        {
            static uint8_t big[65536], bigout[65536];
            CHECK_EQ_INT(mt_ccm_encrypt(key, 16, nonce, 13, NULL, 0, big, 65535, bigout, tag, 8), MT_CCM_OK);
            CHECK_EQ_INT(mt_ccm_encrypt(key, 16, nonce, 13, NULL, 0, big, 65536, bigout, tag, 8), MT_CCM_ERR_PARAM);
            CHECK_EQ_INT(mt_ccm_encrypt(key, 16, nonce, 12, NULL, 0, big, 65536, bigout, tag, 8), MT_CCM_OK); /* L = 3 */
        }
    }
    TEST_DONE();
}
