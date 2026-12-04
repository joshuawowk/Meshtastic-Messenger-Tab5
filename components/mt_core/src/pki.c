/* Meshtastic PKI direct messages: X25519 + SHA-256 key, AES-256-CCM, payload layout ct | tag | extra nonce. */
/* SPDX-License-Identifier: GPL-3.0-only */
#include "mt/pki.h"

#include <string.h>

#include "mt/ccm.h"
#include "mt/ctr.h"
#include "mt/sha256.h"
#include "mt/x25519.h"

int mt_pki_derive_key(uint8_t key[MT_PKI_KEY_LEN], const uint8_t priv[32], const uint8_t peer_pub[32])
{
    uint8_t secret[32];
    if (!key || !priv || !peer_pub) return MT_PKI_ERR_ARG;
    if (mt_x25519_shared(secret, priv, peer_pub) != 0) {
        memset(key, 0, MT_PKI_KEY_LEN);
        return MT_PKI_ERR_KEY;
    }
    mt_sha256(secret, sizeof(secret), key);
    memset(secret, 0, sizeof(secret));
    return MT_PKI_OK;
}

void mt_pki_nonce(uint8_t nonce[MT_PKI_NONCE_LEN], uint32_t from_node, uint64_t packet_id, uint32_t extra_nonce)
{
    uint8_t block[MT_CTR_NONCE_LEN];
    mt_ctr_init_nonce(block, from_node, packet_id, extra_nonce);
    memcpy(nonce, block, MT_PKI_NONCE_LEN); /* byte 12 is the counter block's first counter byte: always 0 */
}

int mt_pki_encrypt_with_key(const uint8_t key[MT_PKI_KEY_LEN], uint32_t from_node, uint64_t packet_id,
                            uint32_t extra_nonce, const uint8_t *plain, size_t plain_len, uint8_t *out, size_t out_cap,
                            size_t *out_len)
{
    uint8_t nonce[MT_PKI_NONCE_LEN];
    if (!key || !out || !out_len || (plain_len > 0 && !plain)) return MT_PKI_ERR_ARG;
    if (plain_len > 0xFFFF) return MT_PKI_ERR_ARG; /* CCM with a 13-byte nonce: length field is 2 bytes */
    if (out_cap < plain_len + MT_PKI_OVERHEAD) return MT_PKI_ERR_SPACE;

    mt_pki_nonce(nonce, from_node, packet_id, extra_nonce);
    if (mt_ccm_encrypt(key, MT_PKI_KEY_LEN, nonce, MT_PKI_NONCE_LEN, NULL, 0, plain, plain_len, out, out + plain_len,
                       MT_PKI_TAG_LEN) != MT_CCM_OK)
        return MT_PKI_ERR_ARG;

    uint8_t *extra = out + plain_len + MT_PKI_TAG_LEN;
    extra[0] = (uint8_t)extra_nonce;
    extra[1] = (uint8_t)(extra_nonce >> 8);
    extra[2] = (uint8_t)(extra_nonce >> 16);
    extra[3] = (uint8_t)(extra_nonce >> 24);
    *out_len = plain_len + MT_PKI_OVERHEAD;
    return MT_PKI_OK;
}

int mt_pki_decrypt_with_key(const uint8_t key[MT_PKI_KEY_LEN], uint32_t from_node, uint64_t packet_id, const uint8_t *in,
                            size_t in_len, uint8_t *out, size_t out_cap, size_t *out_len)
{
    uint8_t nonce[MT_PKI_NONCE_LEN];
    if (!key || !in || !out_len || (!out && in_len > MT_PKI_OVERHEAD)) return MT_PKI_ERR_ARG;
    *out_len = 0;
    if (in_len <= MT_PKI_OVERHEAD) return MT_PKI_ERR_SHORT;
    const size_t n = in_len - MT_PKI_OVERHEAD;
    if (n > 0xFFFF) return MT_PKI_ERR_ARG;
    if (out_cap < n) return MT_PKI_ERR_SPACE;

    const uint8_t *tag = in + n;
    const uint8_t *extra = in + n + MT_PKI_TAG_LEN;
    const uint32_t extra_nonce =
        (uint32_t)extra[0] | ((uint32_t)extra[1] << 8) | ((uint32_t)extra[2] << 16) | ((uint32_t)extra[3] << 24);

    mt_pki_nonce(nonce, from_node, packet_id, extra_nonce);
    const int rc = mt_ccm_decrypt(key, MT_PKI_KEY_LEN, nonce, MT_PKI_NONCE_LEN, NULL, 0, in, n, tag, MT_PKI_TAG_LEN, out);
    if (rc == MT_CCM_ERR_AUTH) return MT_PKI_ERR_AUTH;
    if (rc != MT_CCM_OK) return MT_PKI_ERR_ARG;
    *out_len = n;
    return MT_PKI_OK;
}

int mt_pki_encrypt(const uint8_t our_priv[32], const uint8_t peer_pub[32], uint32_t from_node, uint64_t packet_id,
                   uint32_t extra_nonce, const uint8_t *plain, size_t plain_len, uint8_t *out, size_t out_cap,
                   size_t *out_len)
{
    uint8_t key[MT_PKI_KEY_LEN];
    int rc = mt_pki_derive_key(key, our_priv, peer_pub);
    if (rc != MT_PKI_OK) return rc;
    rc = mt_pki_encrypt_with_key(key, from_node, packet_id, extra_nonce, plain, plain_len, out, out_cap, out_len);
    memset(key, 0, sizeof(key));
    return rc;
}

int mt_pki_decrypt(const uint8_t our_priv[32], const uint8_t peer_pub[32], uint32_t from_node, uint64_t packet_id,
                   const uint8_t *in, size_t in_len, uint8_t *out, size_t out_cap, size_t *out_len)
{
    uint8_t key[MT_PKI_KEY_LEN];
    int rc = mt_pki_derive_key(key, our_priv, peer_pub);
    if (rc != MT_PKI_OK) return rc;
    rc = mt_pki_decrypt_with_key(key, from_node, packet_id, in, in_len, out, out_cap, out_len);
    memset(key, 0, sizeof(key));
    return rc;
}
