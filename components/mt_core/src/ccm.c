/* AES-CCM (SP 800-38C / RFC 3610): CBC-MAC over B0 | AAD | message, then CTR for the message and the tag. */
/* SPDX-License-Identifier: GPL-3.0-only */
#include "mt/ccm.h"

#include <string.h>

#include "mt/aes.h"

static void xor_into(uint8_t *dst, const uint8_t *src, size_t n)
{
    for (size_t i = 0; i < n; i++) dst[i] ^= src[i];
}

/* Constant-time equality of n bytes: returns 1 when equal. */
static int ct_equal(const uint8_t *a, const uint8_t *b, size_t n)
{
    uint8_t diff = 0;
    for (size_t i = 0; i < n; i++) diff |= (uint8_t)(a[i] ^ b[i]);
    return (int)(((unsigned)diff - 1u) >> 8) & 1;
}

/* CBC-MAC state: x = running MAC block, fill = bytes of the current input block already XORed in. */
typedef struct {
    const mt_aes_ctx_t *aes;
    uint8_t x[16];
    size_t fill;
} mac_t;

static void mac_feed(mac_t *m, const uint8_t *data, size_t len)
{
    while (len > 0) {
        size_t n = 16 - m->fill;
        if (n > len) n = len;
        xor_into(m->x + m->fill, data, n);
        m->fill += n;
        data += n;
        len -= n;
        if (m->fill == 16) {
            mt_aes_encrypt_block(m->aes, m->x, m->x);
            m->fill = 0;
        }
    }
}

/* Zero-pad the current partial block (the standard pads AAD and the message separately). */
static void mac_pad(mac_t *m)
{
    if (m->fill != 0) {
        mt_aes_encrypt_block(m->aes, m->x, m->x);
        m->fill = 0;
    }
}

/* Counter block A_i: flags (L-1) | nonce | i as an L-byte big-endian number. */
static void counter_block(uint8_t a[16], const uint8_t *nonce, size_t nonce_len, size_t l, uint64_t i)
{
    memset(a, 0, 16);
    a[0] = (uint8_t)(l - 1);
    memcpy(a + 1, nonce, nonce_len);
    for (size_t k = 0; k < l && k < 8; k++) a[15 - k] = (uint8_t)(i >> (8 * k));
}

/* CTR over the message with counters 1, 2, ... (in and out may be the same buffer). */
static void ctr_message(const mt_aes_ctx_t *aes, const uint8_t *nonce, size_t nonce_len, size_t l, const uint8_t *in,
                        uint8_t *out, size_t len)
{
    uint8_t a[16], s[16];
    uint64_t ctr = 1;
    for (size_t off = 0; off < len; off += 16, ctr++) {
        counter_block(a, nonce, nonce_len, l, ctr);
        mt_aes_encrypt_block(aes, a, s);
        const size_t n = len - off < 16 ? len - off : 16;
        for (size_t i = 0; i < n; i++) out[off + i] = (uint8_t)(in[off + i] ^ s[i]);
    }
    memset(s, 0, sizeof(s));
}

/* Compute the (full 16-byte) CBC-MAC value T over B0, the encoded AAD and the message. */
static void cbc_mac(const mt_aes_ctx_t *aes, const uint8_t *nonce, size_t nonce_len, size_t l, size_t tag_len,
                    const uint8_t *aad, size_t aad_len, const uint8_t *msg, size_t msg_len, uint8_t t[16])
{
    mac_t m;
    uint8_t b0[16];

    m.aes = aes;
    memset(m.x, 0, 16);
    m.fill = 0;

    /* B0 = flags | nonce | message length as an L-byte big-endian number. */
    memset(b0, 0, 16);
    b0[0] = (uint8_t)((aad_len > 0 ? 0x40 : 0) | (((tag_len - 2) / 2) << 3) | (l - 1));
    memcpy(b0 + 1, nonce, nonce_len);
    for (size_t k = 0; k < l && k < sizeof(size_t); k++) b0[15 - k] = (uint8_t)((uint64_t)msg_len >> (8 * k));
    mac_feed(&m, b0, 16);

    if (aad_len > 0) {
        uint8_t enc[6];
        size_t enc_len;
        if (aad_len < 0xFF00u) {
            enc[0] = (uint8_t)(aad_len >> 8);
            enc[1] = (uint8_t)aad_len;
            enc_len = 2;
        } else { /* 0xFF 0xFE followed by a 32-bit length */
            enc[0] = 0xFF;
            enc[1] = 0xFE;
            enc[2] = (uint8_t)((uint64_t)aad_len >> 24);
            enc[3] = (uint8_t)((uint64_t)aad_len >> 16);
            enc[4] = (uint8_t)((uint64_t)aad_len >> 8);
            enc[5] = (uint8_t)aad_len;
            enc_len = 6;
        }
        mac_feed(&m, enc, enc_len);
        mac_feed(&m, aad, aad_len);
        mac_pad(&m);
    }
    mac_feed(&m, msg, msg_len);
    mac_pad(&m);
    memcpy(t, m.x, 16);
    memset(&m, 0, sizeof(m));
}

/* Shared argument validation. Returns the L value (2..8) or 0 if the parameters are not allowed. */
static size_t check_params(const uint8_t *key, size_t key_len, const uint8_t *nonce, size_t nonce_len, const uint8_t *aad,
                           size_t aad_len, size_t msg_len, const uint8_t *tag, size_t tag_len)
{
    if (!key || (key_len != 16 && key_len != 32) || !nonce || !tag) return 0;
    if (nonce_len < MT_CCM_NONCE_MIN || nonce_len > MT_CCM_NONCE_MAX) return 0;
    if (tag_len < MT_CCM_TAG_MIN || tag_len > MT_CCM_TAG_MAX || (tag_len & 1)) return 0;
    if (aad_len > 0 && !aad) return 0;
    if ((uint64_t)aad_len > 0xFFFFFFFFull) return 0;
    const size_t l = 15 - nonce_len;
    if (l < sizeof(size_t) && ((uint64_t)msg_len >> (8 * l)) != 0) return 0;
    return l;
}

int mt_ccm_encrypt(const uint8_t *key, size_t key_len, const uint8_t *nonce, size_t nonce_len, const uint8_t *aad,
                   size_t aad_len, const uint8_t *plain, size_t plain_len, uint8_t *cipher, uint8_t *tag, size_t tag_len)
{
    if (plain_len > 0 && (!plain || !cipher)) return MT_CCM_ERR_PARAM;
    const size_t l = check_params(key, key_len, nonce, nonce_len, aad, aad_len, plain_len, tag, tag_len);
    if (l == 0) return MT_CCM_ERR_PARAM;

    mt_aes_ctx_t aes;
    uint8_t t[16], a0[16], s0[16];
    if (mt_aes_set_key(&aes, key, key_len) != 0) return MT_CCM_ERR_PARAM;

    /* MAC the plaintext first so in-place encryption works. */
    cbc_mac(&aes, nonce, nonce_len, l, tag_len, aad, aad_len, plain, plain_len, t);
    ctr_message(&aes, nonce, nonce_len, l, plain, cipher, plain_len);

    counter_block(a0, nonce, nonce_len, l, 0);
    mt_aes_encrypt_block(&aes, a0, s0);
    for (size_t i = 0; i < tag_len; i++) tag[i] = (uint8_t)(t[i] ^ s0[i]);

    mt_aes_wipe(&aes);
    memset(t, 0, sizeof(t));
    memset(s0, 0, sizeof(s0));
    return MT_CCM_OK;
}

int mt_ccm_decrypt(const uint8_t *key, size_t key_len, const uint8_t *nonce, size_t nonce_len, const uint8_t *aad,
                   size_t aad_len, const uint8_t *cipher, size_t cipher_len, const uint8_t *tag, size_t tag_len,
                   uint8_t *plain)
{
    if (cipher_len > 0 && (!cipher || !plain)) return MT_CCM_ERR_PARAM;
    const size_t l = check_params(key, key_len, nonce, nonce_len, aad, aad_len, cipher_len, tag, tag_len);
    if (l == 0) return MT_CCM_ERR_PARAM;

    mt_aes_ctx_t aes;
    uint8_t t[16], a0[16], s0[16], expect[16];
    if (mt_aes_set_key(&aes, key, key_len) != 0) return MT_CCM_ERR_PARAM;

    ctr_message(&aes, nonce, nonce_len, l, cipher, plain, cipher_len);
    cbc_mac(&aes, nonce, nonce_len, l, tag_len, aad, aad_len, plain, cipher_len, t);
    counter_block(a0, nonce, nonce_len, l, 0);
    mt_aes_encrypt_block(&aes, a0, s0);
    for (size_t i = 0; i < tag_len; i++) expect[i] = (uint8_t)(t[i] ^ s0[i]);

    const int ok = ct_equal(expect, tag, tag_len);
    if (!ok && cipher_len > 0) memset(plain, 0, cipher_len);

    mt_aes_wipe(&aes);
    memset(t, 0, sizeof(t));
    memset(s0, 0, sizeof(s0));
    memset(expect, 0, sizeof(expect));
    return ok ? MT_CCM_OK : MT_CCM_ERR_AUTH;
}
