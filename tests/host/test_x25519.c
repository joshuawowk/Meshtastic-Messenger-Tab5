/* Host tests for mt/x25519.h: RFC 7748 sections 5.2 and 6.1, the iterated test (1 and 1000 rounds),
 * the Wycheproof vectors the Meshtastic firmware tests with, and the weak-point checks. */
/* SPDX-License-Identifier: GPL-3.0-only */
#include <stdint.h>
#include <string.h>

#include "mt/x25519.h"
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

static void check_mul(const char *scalar_hex, const char *u_hex, const char *out_hex)
{
    uint8_t s[32], u[32], expect[32], out[32];
    hex(scalar_hex, s);
    hex(u_hex, u);
    hex(out_hex, expect);
    mt_x25519(out, s, u);
    CHECK(memcmp(out, expect, 32) == 0);
}

int main(void)
{
    /* RFC 7748 section 5.2. */
    check_mul("a546e36bf0527c9d3b16154b82465edd62144c0ac1fc5a18506a2244ba449ac4",
              "e6db6867583030db3594c1a424b15f7c726624ec26b3353b10a903a6d0ab1c4c",
              "c3da55379de9c6908e94ea4df28d084f32eccf03491c71f754b4075577a28552");
    check_mul("4b66e9d4d1b4673c5ad22691957d6af5c11b6421e0ea01d42ca4169e7918ba0d",
              "e5210f12786811d3f4b7959d0538ae2c31dbe7106fc03c3efc4cd549c715a493",
              "95cbde9476e8907d7aade45cb4b873f88b595a68799fa152e6f8f7647aac7957");

    /* RFC 7748 section 5.2 iterated test: k = u = 9, then repeat (k, u) = (X25519(k, u), k). */
    {
        uint8_t k[32] = {9}, u[32] = {9}, next[32], expect[32];
        for (int i = 1; i <= 1000; i++) {
            mt_x25519(next, k, u);
            memcpy(u, k, 32);
            memcpy(k, next, 32);
            if (i == 1) {
                hex("422c8e7a6227d7bca1350b3e2bb7279f7897b87bb6854b783c60e80311ae3079", expect);
                CHECK(memcmp(k, expect, 32) == 0);
            }
        }
        hex("684cf59ba83309552800ef566f2f4d3c1c3887c49360e3875f2eb94d99532c51", expect);
        CHECK(memcmp(k, expect, 32) == 0);
    }

    /* RFC 7748 section 6.1: Alice and Bob. */
    {
        uint8_t a_priv[32], a_pub[32], b_priv[32], b_pub[32], expect[32], out[32], s1[32], s2[32];
        hex("77076d0a7318a57d3c16c17251b26645df4c2f87ebc0992ab177fba51db92c2a", a_priv);
        hex("5dab087e624a8a4b79e17f8b83800ee66f3bb1292618b6fd1c2f8b27ff88e0eb", b_priv);
        CHECK_EQ_INT(mt_x25519_public_key(a_pub, a_priv), 0);
        CHECK_EQ_INT(mt_x25519_public_key(b_pub, b_priv), 0);
        hex("8520f0098930a754748b7ddcb43ef75a0dbf3a0d26381af4eba4a98eaa9b4e6a", expect);
        CHECK(memcmp(a_pub, expect, 32) == 0);
        hex("de9edb7d7b7dc1b4d35b61c2ece435373f8343c85b78674dadfc7e146f882b4f", expect);
        CHECK(memcmp(b_pub, expect, 32) == 0);
        CHECK_EQ_INT(mt_x25519_shared(s1, a_priv, b_pub), 0);
        CHECK_EQ_INT(mt_x25519_shared(s2, b_priv, a_pub), 0);
        hex("4a5d9d5ba4ce2de1728e3bf480350f25e07e21c947d19e3376f09b3c1e161742", expect);
        CHECK(memcmp(s1, expect, 32) == 0);
        CHECK(memcmp(s2, expect, 32) == 0);
        /* aliasing: shared over the peer key, and mt_x25519 over its scalar */
        memcpy(out, b_pub, 32);
        CHECK_EQ_INT(mt_x25519_shared(out, a_priv, out), 0);
        CHECK(memcmp(out, expect, 32) == 0);
    }

    /* Wycheproof x25519 vectors from the firmware's test_DH25519 (raw shared secrets). */
    {
        uint8_t priv[32], pub[32], expect[32], out[32];
        hex("c8a9d5a91091ad851c668b0736c1c9a02936c0d3ad62670858088047ba057475", priv);
        hex("504a36999f489cd2fdbc08baff3d88fa00569ba986cba22548ffde80f9806829", pub);
        hex("436a2c040cf45fea9b29a0cb81b1f41458f863d0d61b453d0a982720d6d61320", expect);
        CHECK_EQ_INT(mt_x25519_shared(out, priv, pub), 0);
        CHECK(memcmp(out, expect, 32) == 0);
        hex("d85d8c061a50804ac488ad774ac716c3f5ba714b2712e048491379a500211958", priv);
        hex("63aa40c6e38346c5caf23a6df0a5e6c80889a08647e551b3563449befcfc9733", pub);
        hex("279df67a7c4611db4708a0e8282b195e5ac0ed6f4b2f292c6fbd0acac30d1332", expect);
        CHECK_EQ_INT(mt_x25519_shared(out, priv, pub), 0);
        CHECK(memcmp(out, expect, 32) == 0);
        /* p-1 as the peer key is a weak point: refused, and the output is zeroed */
        hex("18630f93598637c35da623a74559cf944374a559114c7937811041fc8605564a", priv);
        hex("ecffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff7f", pub);
        memset(out, 0xaa, 32);
        CHECK_EQ_INT(mt_x25519_shared(out, priv, pub), -1);
        for (int i = 0; i < 32; i++) CHECK_EQ_INT(out[i], 0);
    }

    /* Weak and non-canonical peer keys. */
    {
        uint8_t priv[32], pub[32], out[32];
        hex("77076d0a7318a57d3c16c17251b26645df4c2f87ebc0992ab177fba51db92c2a", priv);
        memset(pub, 0, 32); /* 0 */
        CHECK_EQ_INT(mt_x25519_is_weak_point(pub), 1);
        CHECK_EQ_INT(mt_x25519_shared(out, priv, pub), -1);
        memset(pub, 0, 32);
        pub[0] = 1; /* 1 */
        CHECK_EQ_INT(mt_x25519_is_weak_point(pub), 1);
        CHECK_EQ_INT(mt_x25519_shared(out, priv, pub), -1);
        pub[31] = 0x80; /* the top bit is ignored */
        CHECK_EQ_INT(mt_x25519_is_weak_point(pub), 1);
        hex("e0eb7a7c3b41b8ae1656e3faf19fc46ada098deb9c32b1fd866205165f49b800", pub); /* order 8 */
        CHECK_EQ_INT(mt_x25519_is_weak_point(pub), 1);
        CHECK_EQ_INT(mt_x25519_shared(out, priv, pub), -1);
        hex("5f9c95bca3508c24b1d0b1559c83ef5b04445cc4581c8e86d8224eddd09f1157", pub); /* order 8 */
        CHECK_EQ_INT(mt_x25519_is_weak_point(pub), 1);
        CHECK_EQ_INT(mt_x25519_shared(out, priv, pub), -1);
        /* p itself and p+1 (non-canonical forms of 0 and 1) are rejected as not canonical */
        hex("edffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff7f", pub);
        CHECK_EQ_INT(mt_x25519_is_weak_point(pub), 0);
        CHECK_EQ_INT(mt_x25519_shared(out, priv, pub), -1);
        hex("eeffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff7f", pub);
        CHECK_EQ_INT(mt_x25519_shared(out, priv, pub), -1);
        /* a normal key is not weak */
        hex("de9edb7d7b7dc1b4d35b61c2ece435373f8343c85b78674dadfc7e146f882b4f", pub);
        CHECK_EQ_INT(mt_x25519_is_weak_point(pub), 0);
        CHECK_EQ_INT(mt_x25519_shared(out, priv, pub), 0);
    }

    /* Public key from private key: all-zero private key refused (firmware: "blank private key"). */
    {
        uint8_t priv[32] = {0}, pub[32];
        memset(pub, 0x55, 32);
        CHECK_EQ_INT(mt_x25519_public_key(pub, priv), -1);
        for (int i = 0; i < 32; i++) CHECK_EQ_INT(pub[i], 0);
    }

    /* Clamping: bits that the RFC clears or sets in the scalar do not change the result. */
    {
        uint8_t s1[32], s2[32], u[32], r1[32], r2[32];
        hex("a546e36bf0527c9d3b16154b82465edd62144c0ac1fc5a18506a2244ba449ac4", s1);
        hex("e6db6867583030db3594c1a424b15f7c726624ec26b3353b10a903a6d0ab1c4c", u);
        memcpy(s2, s1, 32);
        s2[0] ^= 0x07;  /* low three bits */
        s2[31] &= 0x3f; /* bits 255 and 254 (clamping clears the first and sets the second) */
        mt_x25519(r1, s1, u);
        mt_x25519(r2, s2, u);
        CHECK(memcmp(r1, r2, 32) == 0);
        /* the top bit of u is ignored */
        u[31] ^= 0x80;
        mt_x25519(r2, s1, u);
        CHECK(memcmp(r1, r2, 32) == 0);
    }
    TEST_DONE();
}
