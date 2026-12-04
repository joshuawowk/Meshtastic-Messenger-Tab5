/* AES-CCM authenticated encryption (NIST SP 800-38C / RFC 3610) over AES-128 or AES-256.
 * Written for any parameters the standard allows: nonce 7..13 bytes (so L = 15 - nonce_len is
 * 2..8), tag 4..16 bytes and even, optional additional authenticated data (AAD). Meshtastic's PKI
 * direct messages use AES-256, a 13-byte nonce (L = 2), an 8-byte tag and no AAD (mt/pki.h).
 *
 * Output layout: the ciphertext has exactly the plaintext's length; the tag is returned in a
 * separate buffer (the caller decides where it goes on the wire). */
/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define MT_CCM_OK 0
#define MT_CCM_ERR_PARAM (-1) /* bad key/nonce/tag length, NULL pointer, or message too long for L */
#define MT_CCM_ERR_AUTH (-2)  /* decrypt: the tag did not verify; the output buffer has been zeroed */

#define MT_CCM_NONCE_MIN 7
#define MT_CCM_NONCE_MAX 13
#define MT_CCM_TAG_MIN 4
#define MT_CCM_TAG_MAX 16

/* Encrypt plain[0..plain_len) into cipher[0..plain_len) and write tag[0..tag_len).
 *  key/key_len   16 or 32 bytes.
 *  nonce         nonce_len bytes, 7..13; must never repeat under one key.
 *  aad           aad_len bytes of data to authenticate but not encrypt; NULL allowed when aad_len is 0.
 *                aad_len up to 0xFFFFFFFF is supported.
 *  plain/cipher  may be the same buffer (in-place) but must not partially overlap; NULL allowed when
 *                plain_len is 0. plain_len must be < 2^(8*L) (65536 for a 13-byte nonce).
 *  tag_len       even, 4..16.
 * Returns MT_CCM_OK or MT_CCM_ERR_PARAM (nothing is written on error). */
int mt_ccm_encrypt(const uint8_t *key, size_t key_len, const uint8_t *nonce, size_t nonce_len, const uint8_t *aad,
                   size_t aad_len, const uint8_t *plain, size_t plain_len, uint8_t *cipher, uint8_t *tag, size_t tag_len);

/* Verify and decrypt. Parameters mirror mt_ccm_encrypt(); `tag` is the received tag of tag_len bytes.
 * The tag is compared in constant time. On MT_CCM_OK, plain[0..cipher_len) holds the plaintext. On
 * MT_CCM_ERR_AUTH no plaintext is released: plain[0..cipher_len) is zeroed. cipher and plain may be
 * the same buffer. Returns MT_CCM_OK, MT_CCM_ERR_PARAM or MT_CCM_ERR_AUTH. */
int mt_ccm_decrypt(const uint8_t *key, size_t key_len, const uint8_t *nonce, size_t nonce_len, const uint8_t *aad,
                   size_t aad_len, const uint8_t *cipher, size_t cipher_len, const uint8_t *tag, size_t tag_len,
                   uint8_t *plain);

#ifdef __cplusplus
}
#endif
