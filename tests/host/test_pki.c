/* Host tests for mt/pki.h. Vectors:
 *  - the packet from the Meshtastic firmware's own test_PKC (test/test_crypto/test_main.cpp, v2.7.26): a real
 *    PKI payload with its nonce, shared-key prefix and plaintext;
 *  - a vector computed from the components with an independent implementation (Python "cryptography":
 *    X25519, SHA-256, AES-CCM) for the RFC 7748 Alice/Bob keys;
 *  - round trips, tampering, short input, layout sizes. */
/* SPDX-License-Identifier: GPL-3.0-only */
#include <stdint.h>
#include <string.h>

#include "mt/pki.h"
#include "mt/sha256.h"
#include "mt/x25519.h"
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

int main(void)
{
    /* Layout constants. */
    CHECK_EQ_INT(MT_PKI_OVERHEAD, MT_PKI_TAG_LEN + MT_PKI_EXTRA_NONCE_LEN);
    CHECK_EQ_INT(MT_PKI_OVERHEAD, 12);
    CHECK_EQ_INT(MT_PKI_TAG_LEN, 8);
    CHECK_EQ_INT(MT_PKI_NONCE_LEN, 13);

    /* Nonce: packet id 0x13b2d662, from 0x0929, extra nonce 0x2b796a03 (the firmware test's expected nonce). */
    {
        uint8_t nonce[13], expect[13];
        mt_pki_nonce(nonce, 0x0929, 0x13b2d662, 0x2b796a03);
        hex("62d6b213036a792b2909000000", expect);
        CHECK(memcmp(nonce, expect, 13) == 0);
        mt_pki_nonce(nonce, 0xdeadbeef, 0x7a3c19f2, 0x01020304);
        hex("f2193c7a04030201efbeadde00", expect);
        CHECK(memcmp(nonce, expect, 13) == 0);
        mt_pki_nonce(nonce, 0xdeadbeef, 0x7a3c19f2, 0); /* no extra nonce: bytes 4..7 are the id's (zero) high half */
        hex("f2193c7a00000000efbeadde00", expect);
        CHECK(memcmp(nonce, expect, 13) == 0);
    }

    /* The firmware's test packet. Radio bytes: 16-byte header then 22 payload bytes. */
    {
        uint8_t priv[32], peer[32], key[32], payload[22], plain[32], expect[32], key_prefix[8];
        size_t out_len = 99;
        hex("a00330633e63522f8a4d81ec6d9d1e6617f6c8ffd3a4c698229537d44e522277", priv);
        hex("db18fc50eea47f00251cb784819a3cf5fc361882597f589f0d7ff820e8064457", peer);
        CHECK_EQ_INT(hex("40df24abfcc30a17a3d9046726099e796a1c036a792b", payload), 22);

        CHECK_EQ_INT(mt_pki_derive_key(key, priv, peer), MT_PKI_OK);
        hex("777b1545c9d6f9a2", key_prefix); /* the firmware test checks the first 8 key bytes */
        CHECK(memcmp(key, key_prefix, 8) == 0);
        hex("777b1545c9d6f9a258ee0fd71153c78a50c6bb56c1f4fff2ea0ef28094de0186", expect);
        CHECK(memcmp(key, expect, 32) == 0);

        CHECK_EQ_INT(mt_pki_decrypt(priv, peer, 0x0929, 0x13b2d662, payload, sizeof(payload), plain, sizeof(plain), &out_len),
                     MT_PKI_OK);
        CHECK_EQ_INT(out_len, 10);
        hex("08011204746573744800", expect);
        CHECK(memcmp(plain, expect, 10) == 0);

        /* Encrypting the same plaintext with the same id/from/extra nonce reproduces the on-air payload. */
        uint8_t out[32];
        CHECK_EQ_INT(mt_pki_encrypt_with_key(key, 0x0929, 0x13b2d662, 0x2b796a03, expect, 10, out, sizeof(out), &out_len),
                     MT_PKI_OK);
        CHECK_EQ_INT(out_len, 22);
        CHECK(memcmp(out, payload, 22) == 0);

        /* Wrong packet id, wrong sender, wrong extra nonce byte: authentication fails. */
        CHECK_EQ_INT(mt_pki_decrypt(priv, peer, 0x0929, 0x13b2d663, payload, 22, plain, sizeof(plain), &out_len), MT_PKI_ERR_AUTH);
        CHECK_EQ_INT(mt_pki_decrypt(priv, peer, 0x092a, 0x13b2d662, payload, 22, plain, sizeof(plain), &out_len), MT_PKI_ERR_AUTH);
    }

    /* The firmware's third Wycheproof vector: SHA-256 of the raw secret is the key the firmware tests for. */
    {
        uint8_t priv[32], pub[32], secret[32], digest[32], expect[32], key[32];
        hex("10300724f3bea134eb1575245ef26ff9b8ccd59849cd98ce1a59002fe1d5986c", priv);
        hex("f7e13a1a067d2f4e1061bf9936fde5be6b0c2494a8f809cbac7f290ef719e91c", pub);
        CHECK_EQ_INT(mt_x25519_shared(secret, priv, pub), 0);
        mt_sha256(secret, 32, digest);
        hex("24becd5dfed9e9289ba2e15b82b0d54f8e9aacb72f5e4248c58d8d74b451ce76", expect);
        CHECK(memcmp(digest, expect, 32) == 0);
        CHECK_EQ_INT(mt_pki_derive_key(key, priv, pub), MT_PKI_OK);
        CHECK(memcmp(key, expect, 32) == 0);
    }

    /* Fixed vector from components (RFC 7748 Alice and Bob keys). */
    {
        uint8_t a_priv[32], b_priv[32], a_pub[32], b_pub[32], key_ab[32], key_ba[32], expect[64], out[64];
        uint8_t plain[16];
        size_t out_len = 0;
        hex("77076d0a7318a57d3c16c17251b26645df4c2f87ebc0992ab177fba51db92c2a", a_priv);
        hex("5dab087e624a8a4b79e17f8b83800ee66f3bb1292618b6fd1c2f8b27ff88e0eb", b_priv);
        CHECK_EQ_INT(mt_x25519_public_key(a_pub, a_priv), 0);
        CHECK_EQ_INT(mt_x25519_public_key(b_pub, b_priv), 0);
        CHECK_EQ_INT(mt_pki_derive_key(key_ab, a_priv, b_pub), MT_PKI_OK);
        CHECK_EQ_INT(mt_pki_derive_key(key_ba, b_priv, a_pub), MT_PKI_OK);
        hex("dead45a1d43d6902aa9240b43c0d75a0b5fc750660590d6d45461cbfc4010684", expect);
        CHECK(memcmp(key_ab, expect, 32) == 0);
        CHECK(memcmp(key_ba, expect, 32) == 0);

        const size_t plain_len = hex("0801120b68656c6c6f206d65736821", plain);
        CHECK_EQ_INT(plain_len, 15);
        /* Alice -> Bob: id 0x7a3c19f2, from 0xdeadbeef, extra nonce 0x01020304. */
        CHECK_EQ_INT(mt_pki_encrypt(a_priv, b_pub, 0xdeadbeef, 0x7a3c19f2, 0x01020304, plain, plain_len, out, sizeof(out),
                                    &out_len),
                     MT_PKI_OK);
        CHECK_EQ_INT(out_len, 27); /* 15 + 8 + 4 */
        hex("ff7d2658a1e1e2ddc10cf184d88eac" "f48ba7992a5a02d4" "04030201", expect);
        CHECK(memcmp(out, expect, 27) == 0);
        /* the layout, byte by byte */
        CHECK(memcmp(out + 15, expect + 15, 8) == 0);  /* tag */
        CHECK_EQ_INT(out[23], 0x04);                   /* extra nonce, little-endian */
        CHECK_EQ_INT(out[26], 0x01);

        /* Bob decrypts it with Alice's public key. */
        uint8_t back[64];
        CHECK_EQ_INT(mt_pki_decrypt(b_priv, a_pub, 0xdeadbeef, 0x7a3c19f2, out, out_len, back, sizeof(back), &out_len), MT_PKI_OK);
        CHECK_EQ_INT(out_len, 15);
        CHECK(memcmp(back, plain, 15) == 0);

        /* extra nonce 0 is legal and gives a different, equally valid payload. */
        CHECK_EQ_INT(mt_pki_encrypt(a_priv, b_pub, 0xdeadbeef, 0x7a3c19f2, 0, plain, plain_len, out, sizeof(out), &out_len),
                     MT_PKI_OK);
        hex("b26c9fc85f524c76d9e28cf0bb9968" "f292700fe0a58f87" "00000000", expect);
        CHECK(memcmp(out, expect, 27) == 0);
        CHECK_EQ_INT(mt_pki_decrypt(b_priv, a_pub, 0xdeadbeef, 0x7a3c19f2, out, 27, back, sizeof(back), &out_len), MT_PKI_OK);
        CHECK(memcmp(back, plain, 15) == 0);
    }

    /* Round trips between two generated key pairs, every length 1..120, in place and not. */
    {
        uint8_t a_priv[32], b_priv[32], a_pub[32], b_pub[32];
        for (int i = 0; i < 32; i++) {
            a_priv[i] = (uint8_t)(i * 11 + 3);
            b_priv[i] = (uint8_t)(i * 17 + 5);
        }
        CHECK_EQ_INT(mt_x25519_public_key(a_pub, a_priv), 0);
        CHECK_EQ_INT(mt_x25519_public_key(b_pub, b_priv), 0);
        uint8_t key[32];
        CHECK_EQ_INT(mt_pki_derive_key(key, a_priv, b_pub), MT_PKI_OK);
        for (size_t len = 1; len <= 120; len++) {
            uint8_t plain[128], wire[160], back[128], buf[160];
            size_t wl = 0, bl = 0;
            for (size_t i = 0; i < len; i++) plain[i] = (uint8_t)(i * 31 + len);
            CHECK_EQ_INT(mt_pki_encrypt(a_priv, b_pub, 0x1234, 0xabcdef01u + (uint32_t)len, 0x55aa55aau ^ (uint32_t)len, plain,
                                        len, wire, sizeof(wire), &wl),
                         MT_PKI_OK);
            CHECK_EQ_INT(wl, len + 12);
            CHECK_EQ_INT(mt_pki_decrypt(b_priv, a_pub, 0x1234, 0xabcdef01u + (uint32_t)len, wire, wl, back, sizeof(back), &bl),
                         MT_PKI_OK);
            CHECK_EQ_INT(bl, len);
            CHECK(memcmp(back, plain, len) == 0);
            /* in place, same bytes on the wire */
            memcpy(buf, plain, len);
            CHECK_EQ_INT(mt_pki_encrypt_with_key(key, 0x1234, 0xabcdef01u + (uint32_t)len, 0x55aa55aau ^ (uint32_t)len, buf,
                                                 len, buf, sizeof(buf), &wl),
                         MT_PKI_OK);
            CHECK_EQ_INT(wl, len + 12);
            CHECK(memcmp(buf, wire, wl) == 0);
            CHECK_EQ_INT(mt_pki_decrypt_with_key(key, 0x1234, 0xabcdef01u + (uint32_t)len, buf, wl, buf, sizeof(buf), &bl),
                         MT_PKI_OK);
            CHECK_EQ_INT(bl, len);
            CHECK(memcmp(buf, plain, len) == 0);
        }

        /* Tampering: any single flipped byte of the payload (ciphertext, tag or extra nonce) is rejected. */
        {
            uint8_t plain[40], wire[64], bad[64], back[64];
            size_t wl = 0, bl = 0;
            for (int i = 0; i < 40; i++) plain[i] = (uint8_t)(i + 1);
            CHECK_EQ_INT(mt_pki_encrypt(a_priv, b_pub, 7, 8, 9, plain, 40, wire, sizeof(wire), &wl), MT_PKI_OK);
            CHECK_EQ_INT(wl, 52);
            for (size_t i = 0; i < wl; i++) {
                memcpy(bad, wire, wl);
                bad[i] ^= 0x01;
                memset(back, 0x77, sizeof(back));
                bl = 123;
                CHECK_EQ_INT(mt_pki_decrypt(b_priv, a_pub, 7, 8, bad, wl, back, sizeof(back), &bl), MT_PKI_ERR_AUTH);
                CHECK_EQ_INT(bl, 0);
                for (size_t j = 0; j < 40; j++) CHECK_EQ_INT(back[j], 0); /* no plaintext released */
            }
            /* wrong key material: a third party's public key, or our own key pair swapped in */
            uint8_t c_priv[32], c_pub[32];
            for (int i = 0; i < 32; i++) c_priv[i] = (uint8_t)(i * 5 + 9);
            CHECK_EQ_INT(mt_x25519_public_key(c_pub, c_priv), 0);
            CHECK_EQ_INT(mt_pki_decrypt(b_priv, c_pub, 7, 8, wire, wl, back, sizeof(back), &bl), MT_PKI_ERR_AUTH);
            CHECK_EQ_INT(mt_pki_decrypt(c_priv, a_pub, 7, 8, wire, wl, back, sizeof(back), &bl), MT_PKI_ERR_AUTH);
            /* different packet id / from */
            CHECK_EQ_INT(mt_pki_decrypt(b_priv, a_pub, 7, 9, wire, wl, back, sizeof(back), &bl), MT_PKI_ERR_AUTH);
            CHECK_EQ_INT(mt_pki_decrypt(b_priv, a_pub, 6, 8, wire, wl, back, sizeof(back), &bl), MT_PKI_ERR_AUTH);
            /* a truncated payload (one byte lost from the end) fails too */
            CHECK_EQ_INT(mt_pki_decrypt(b_priv, a_pub, 7, 8, wire, wl - 1, back, sizeof(back), &bl), MT_PKI_ERR_AUTH);
            /* the original still decrypts */
            CHECK_EQ_INT(mt_pki_decrypt(b_priv, a_pub, 7, 8, wire, wl, back, sizeof(back), &bl), MT_PKI_OK);
            CHECK(bl == 40 && memcmp(back, plain, 40) == 0);
        }

        /* Short input: 12 bytes or fewer is rejected before any crypto, as in the firmware (rawSize > 12). */
        {
            uint8_t in[16] = {0}, back[16];
            size_t bl = 5;
            for (size_t len = 0; len <= 12; len++) {
                bl = 5;
                CHECK_EQ_INT(mt_pki_decrypt(b_priv, a_pub, 1, 2, in, len, back, sizeof(back), &bl), MT_PKI_ERR_SHORT);
                CHECK_EQ_INT(bl, 0);
            }
            CHECK_EQ_INT(mt_pki_decrypt(b_priv, a_pub, 1, 2, in, 13, back, sizeof(back), &bl), MT_PKI_ERR_AUTH);
            CHECK_EQ_INT(mt_pki_decrypt_with_key(key, 1, 2, in, 12, back, sizeof(back), &bl), MT_PKI_ERR_SHORT);
        }

        /* Buffer sizes and arguments. */
        {
            uint8_t plain[10] = {1}, out[22], back[10];
            size_t ol = 0;
            CHECK_EQ_INT(mt_pki_encrypt(a_priv, b_pub, 1, 2, 3, plain, 10, out, 21, &ol), MT_PKI_ERR_SPACE);
            CHECK_EQ_INT(mt_pki_encrypt(a_priv, b_pub, 1, 2, 3, plain, 10, out, 22, &ol), MT_PKI_OK);
            CHECK_EQ_INT(mt_pki_decrypt(b_priv, a_pub, 1, 2, out, 22, back, 9, &ol), MT_PKI_ERR_SPACE);
            CHECK_EQ_INT(mt_pki_decrypt(b_priv, a_pub, 1, 2, out, 22, back, 10, &ol), MT_PKI_OK);
            CHECK_EQ_INT(mt_pki_encrypt(NULL, b_pub, 1, 2, 3, plain, 10, out, 22, &ol), MT_PKI_ERR_ARG);
            CHECK_EQ_INT(mt_pki_encrypt(a_priv, NULL, 1, 2, 3, plain, 10, out, 22, &ol), MT_PKI_ERR_ARG);
            CHECK_EQ_INT(mt_pki_encrypt(a_priv, b_pub, 1, 2, 3, plain, 10, out, 22, NULL), MT_PKI_ERR_ARG);
            CHECK_EQ_INT(mt_pki_encrypt(a_priv, b_pub, 1, 2, 3, NULL, 10, out, 22, &ol), MT_PKI_ERR_ARG);
            /* an empty plaintext still produces tag + extra nonce */
            CHECK_EQ_INT(mt_pki_encrypt(a_priv, b_pub, 1, 2, 3, NULL, 0, out, 22, &ol), MT_PKI_OK);
            CHECK_EQ_INT(ol, 12);
        }

        /* A weak peer key is refused for both directions. */
        {
            uint8_t zero[32] = {0}, out[32], back[32], key2[32];
            size_t ol = 0;
            memset(key2, 0x11, 32);
            CHECK_EQ_INT(mt_pki_derive_key(key2, a_priv, zero), MT_PKI_ERR_KEY);
            for (int i = 0; i < 32; i++) CHECK_EQ_INT(key2[i], 0);
            CHECK_EQ_INT(mt_pki_encrypt(a_priv, zero, 1, 2, 3, zero, 4, out, sizeof(out), &ol), MT_PKI_ERR_KEY);
            CHECK_EQ_INT(mt_pki_decrypt(a_priv, zero, 1, 2, out, 20, back, sizeof(back), &ol), MT_PKI_ERR_KEY);
        }
    }
    TEST_DONE();
}
