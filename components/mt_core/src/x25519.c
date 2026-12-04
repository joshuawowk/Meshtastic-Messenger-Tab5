/* X25519 (RFC 7748): constant-time Montgomery ladder over GF(2^255-19), 16 x 16-bit limbs in int64_t. */
/* SPDX-License-Identifier: GPL-3.0-only */
#include "mt/x25519.h"

#include <string.h>

/* A field element is sum(limb[i] * 2^(16*i)) mod p, p = 2^255 - 19. Since 2^256 = 38 (mod p), a carry
 * out of limb 15 re-enters limb 0 multiplied by 38. Limbs may be negative or a little over 16 bits
 * between operations; gf_mul() and gf_carry() bring them back. Inputs to gf_mul() must have
 * |limb| < 2^18, which holds for a sum or difference of two carried values. */
typedef int64_t gf[16];

static void wipe(void *p, size_t n)
{
    volatile uint8_t *v = (volatile uint8_t *)p;
    while (n--) *v++ = 0;
}

static void gf_copy(gf o, const gf a) { memcpy(o, a, sizeof(gf)); }

static void gf_set_small(gf o, int64_t v)
{
    memset(o, 0, sizeof(gf));
    o[0] = v;
}

/* One pass of carry propagation from limb 0 to limb 15 (arithmetic right shift: floor division). */
static void gf_carry_pass(gf o)
{
    for (int i = 0; i < 16; i++) {
        const int64_t c = o[i] >> 16;
        o[i] -= c * 65536;
        if (i < 15)
            o[i + 1] += c;
        else
            o[0] += 38 * c;
    }
}

static void gf_carry(gf o)
{
    gf_carry_pass(o);
    gf_carry_pass(o);
}

static void gf_add(gf o, const gf a, const gf b)
{
    for (int i = 0; i < 16; i++) o[i] = a[i] + b[i];
}

static void gf_sub(gf o, const gf a, const gf b)
{
    for (int i = 0; i < 16; i++) o[i] = a[i] - b[i];
}

static void gf_mul(gf o, const gf a, const gf b)
{
    int64_t t[31];
    memset(t, 0, sizeof(t));
    for (int i = 0; i < 16; i++)
        for (int j = 0; j < 16; j++) t[i + j] += a[i] * b[j];
    for (int i = 0; i < 15; i++) t[i] += 38 * t[i + 16];
    memcpy(o, t, sizeof(gf));
    gf_carry(o);
}

static void gf_sqr(gf o, const gf a) { gf_mul(o, a, a); }

/* o = a * k for a small constant k (< 2^20). */
static void gf_mul_small(gf o, const gf a, int64_t k)
{
    for (int i = 0; i < 16; i++) o[i] = a[i] * k;
    gf_carry(o);
}

/* Swap p and q when bit is 1, leave them when it is 0, without branching. */
static void gf_cswap(gf p, gf q, int64_t bit)
{
    const int64_t mask = -bit;
    for (int i = 0; i < 16; i++) {
        const int64_t t = mask & (p[i] ^ q[i]);
        p[i] ^= t;
        q[i] ^= t;
    }
}

/* o = a^(p-2) = a^-1 (and 0 for a = 0). p-2 = 2^255-21: bits 254..0 are all ones except bits 4 and 2. */
static void gf_invert(gf o, const gf a)
{
    gf c;
    gf_copy(c, a);
    for (int bit = 253; bit >= 0; bit--) {
        gf_sqr(c, c);
        if (bit != 2 && bit != 4) gf_mul(c, c, a);
    }
    gf_copy(o, c);
}

static void gf_unpack(gf o, const uint8_t in[32])
{
    for (int i = 0; i < 16; i++) o[i] = (int64_t)in[2 * i] | ((int64_t)in[2 * i + 1] << 8);
    o[15] &= 0x7fff; /* RFC 7748: ignore the top bit */
}

/* Fully reduce modulo p and write 32 little-endian bytes. */
static void gf_pack(uint8_t out[32], const gf a)
{
    gf t, m;
    gf_copy(t, a);
    gf_carry_pass(t);
    gf_carry_pass(t);
    gf_carry_pass(t); /* limbs now all in 0..65535 */
    for (int pass = 0; pass < 2; pass++) {
        /* m = t - p; if that did not borrow (t >= p) take it. At most two subtractions are needed. */
        m[0] = t[0] - 0xffed;
        for (int i = 1; i < 15; i++) {
            m[i] = t[i] - 0xffff - ((m[i - 1] >> 16) & 1);
            m[i - 1] &= 0xffff;
        }
        m[15] = t[15] - 0x7fff - ((m[14] >> 16) & 1);
        const int64_t borrow = (m[15] >> 16) & 1;
        m[14] &= 0xffff;
        gf_cswap(t, m, 1 - borrow);
    }
    for (int i = 0; i < 16; i++) {
        out[2 * i] = (uint8_t)(t[i] & 0xff);
        out[2 * i + 1] = (uint8_t)((t[i] >> 8) & 0xff);
    }
}

void mt_x25519(uint8_t out[32], const uint8_t scalar[32], const uint8_t u[32])
{
    uint8_t k[32];
    memcpy(k, scalar, 32);
    k[0] &= 248;
    k[31] &= 127;
    k[31] |= 64;

    gf x1, x2, z2, x3, z3, a, aa, b, bb, e, c, d, da, cb, tmp;
    gf_unpack(x1, u);
    gf_set_small(x2, 1);
    gf_set_small(z2, 0);
    gf_copy(x3, x1);
    gf_set_small(z3, 1);

    int64_t swap = 0;
    for (int t = 254; t >= 0; t--) {
        const int64_t bit = (k[t >> 3] >> (t & 7)) & 1;
        swap ^= bit;
        gf_cswap(x2, x3, swap);
        gf_cswap(z2, z3, swap);
        swap = bit;

        gf_add(a, x2, z2);
        gf_sqr(aa, a);
        gf_sub(b, x2, z2);
        gf_sqr(bb, b);
        gf_sub(e, aa, bb);
        gf_add(c, x3, z3);
        gf_sub(d, x3, z3);
        gf_mul(da, d, a);
        gf_mul(cb, c, b);
        gf_add(tmp, da, cb);
        gf_sqr(x3, tmp);
        gf_sub(tmp, da, cb);
        gf_sqr(tmp, tmp);
        gf_mul(z3, x1, tmp);
        gf_mul(x2, aa, bb);
        gf_mul_small(tmp, e, 121665);
        gf_add(tmp, tmp, aa);
        gf_mul(z2, e, tmp);
    }
    gf_cswap(x2, x3, swap);
    gf_cswap(z2, z3, swap);

    gf_invert(z2, z2);
    gf_mul(x2, x2, z2);
    gf_pack(out, x2);

    /* Wipe everything that depends on the scalar. */
    wipe(k, sizeof(k));
    wipe(x2, sizeof(gf));
    wipe(z2, sizeof(gf));
    wipe(x3, sizeof(gf));
    wipe(z3, sizeof(gf));
    wipe(a, sizeof(gf));
    wipe(aa, sizeof(gf));
    wipe(b, sizeof(gf));
    wipe(bb, sizeof(gf));
    wipe(e, sizeof(gf));
    wipe(c, sizeof(gf));
    wipe(d, sizeof(gf));
    wipe(da, sizeof(gf));
    wipe(cb, sizeof(gf));
    wipe(tmp, sizeof(gf));
}

static const uint8_t k_basepoint[32] = {9};

/* Weak points (all little-endian): 0, 1, two points of order 8, and p - 1. Compared ignoring the
 * top bit of byte 31. */
static const uint8_t k_weak[5][32] = {
    {0},
    {1},
    {0xe0, 0xeb, 0x7a, 0x7c, 0x3b, 0x41, 0xb8, 0xae, 0x16, 0x56, 0xe3, 0xfa, 0xf1, 0x9f, 0xc4, 0x6a,
     0xda, 0x09, 0x8d, 0xeb, 0x9c, 0x32, 0xb1, 0xfd, 0x86, 0x62, 0x05, 0x16, 0x5f, 0x49, 0xb8, 0x00},
    {0x5f, 0x9c, 0x95, 0xbc, 0xa3, 0x50, 0x8c, 0x24, 0xb1, 0xd0, 0xb1, 0x55, 0x9c, 0x83, 0xef, 0x5b,
     0x04, 0x44, 0x5c, 0xc4, 0x58, 0x1c, 0x8e, 0x86, 0xd8, 0x22, 0x4e, 0xdd, 0xd0, 0x9f, 0x11, 0x57},
    {0xec, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
     0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0x7f},
};

int mt_x25519_is_weak_point(const uint8_t k[32])
{
    unsigned found = 0;
    for (int p = 0; p < 5; p++) {
        unsigned diff = (unsigned)((k_weak[p][31] ^ k[31]) & 0x7f);
        for (int i = 0; i < 31; i++) diff |= (unsigned)(k_weak[p][i] ^ k[i]);
        found |= (0u - (diff != 0)) + 1u; /* 1 when diff == 0 */
    }
    return (int)(found & 1u);
}

int mt_x25519_public_key(uint8_t pub[32], const uint8_t priv[32])
{
    uint8_t any = 0;
    for (int i = 0; i < 32; i++) any |= priv[i];
    mt_x25519(pub, priv, k_basepoint);
    if (any == 0 || mt_x25519_is_weak_point(pub)) {
        memset(pub, 0, 32);
        return -1;
    }
    return 0;
}

/* True if the 255-bit value (top bit of byte 31 ignored) is >= 2^255 - 19, i.e. not a canonical field
 * element. Only ever applied to a public value, so it need not be constant-time. */
static int not_canonical(const uint8_t k[32])
{
    if ((k[31] & 0x7f) != 0x7f) return 0;
    for (int i = 30; i >= 1; i--)
        if (k[i] != 0xff) return 0;
    return k[0] >= 0xed;
}

int mt_x25519_shared(uint8_t shared[32], const uint8_t priv[32], const uint8_t peer_pub[32])
{
    uint8_t peer[32], out[32];
    memcpy(peer, peer_pub, 32); /* copy first: shared may alias an input */
    int bad = mt_x25519_is_weak_point(peer);
    bad |= not_canonical(peer);
    mt_x25519(out, priv, peer);
    bad |= mt_x25519_is_weak_point(out);
    if (bad)
        memset(shared, 0, 32);
    else
        memcpy(shared, out, 32);
    wipe(out, sizeof(out));
    return bad ? -1 : 0;
}
