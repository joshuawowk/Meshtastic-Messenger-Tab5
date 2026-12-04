/* Meshtastic PKI direct-message encryption ("PKC", firmware 2.5+), as implemented by firmware
 * v2.7.26 CryptoEngine::encryptCurve25519 / decryptCurve25519 (src/mesh/CryptoEngine.cpp:88-152) with
 * the CCM of src/mesh/aes-ccm.cpp.
 *
 * Key:     K = SHA-256( X25519(our_private_key, their_public_key) )   -- 32 bytes, used as an AES-256 key.
 *          The firmware refuses a peer key that is a weak point or whose shared secret is weak
 *          (Curve25519::dh2); mt_x25519_shared() does the same.
 * Nonce:   13 bytes, the first 13 bytes of the CTR counter block of mt/ctr.h built with an extra nonce:
 *            bytes 0..3  packet id, low 32 bits, little-endian
 *            bytes 4..7  extra nonce, little-endian (if it is 0 these are the packet id's high 32 bits, i.e. 0)
 *            bytes 8..11 sender node number ("from"), little-endian
 *            byte  12    0
 * Cipher:  AES-256-CCM, L = 2, 8-byte tag, no AAD (mt/ccm.h).
 * Payload on air (after the 16-byte radio header, whose channel byte is 0):
 *            [ ciphertext, n bytes ][ tag, 8 bytes ][ extra nonce, 4 bytes little-endian ]   = n + 12 bytes
 * where n is the length of the encoded Data protobuf. */
/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define MT_PKI_KEY_LEN 32         /* derived AES-256 key */
#define MT_PKI_NONCE_LEN 13       /* CCM nonce */
#define MT_PKI_TAG_LEN 8          /* CCM tag */
#define MT_PKI_EXTRA_NONCE_LEN 4  /* trailing extra nonce */
#define MT_PKI_OVERHEAD 12        /* tag + extra nonce = MESHTASTIC_PKC_OVERHEAD in the firmware */

#define MT_PKI_OK 0
#define MT_PKI_ERR_ARG (-1)   /* NULL pointer or a plaintext too long for CCM (more than 65535 bytes) */
#define MT_PKI_ERR_KEY (-2)   /* X25519 refused the peer key (weak / non-canonical point or weak result) */
#define MT_PKI_ERR_SHORT (-3) /* decrypt: input not longer than MT_PKI_OVERHEAD */
#define MT_PKI_ERR_SPACE (-4) /* output buffer too small */
#define MT_PKI_ERR_AUTH (-5)  /* decrypt: tag mismatch (wrong key, tampering, wrong id/from) */

/* Derive the 32-byte message key from our private key and the peer's public key (32 bytes each):
 * SHA-256 of the X25519 shared secret. Returns MT_PKI_OK, MT_PKI_ERR_ARG or MT_PKI_ERR_KEY (key is then
 * zeroed). The result is the same for both directions, so a node may cache one key per peer
 * (X25519 is the expensive step). Wipe `key` when done. */
int mt_pki_derive_key(uint8_t key[MT_PKI_KEY_LEN], const uint8_t priv[32], const uint8_t peer_pub[32]);

/* Build the 13-byte CCM nonce described above. `packet_id` is the 32-bit MeshPacket id widened to
 * 64 bits (the firmware's type); extra_nonce is the value sent in the trailing 4 bytes. */
void mt_pki_nonce(uint8_t nonce[MT_PKI_NONCE_LEN], uint32_t from_node, uint64_t packet_id, uint32_t extra_nonce);

/* Encrypt `plain_len` bytes with an already derived key. Writes plain_len + MT_PKI_OVERHEAD bytes to
 * `out` (ciphertext, tag, extra nonce) and stores that count in *out_len. `out` may equal `plain`
 * (in place) but must not otherwise overlap it. out_cap must be at least plain_len + 12. `extra_nonce`
 * is supplied by the caller and should be random per packet (the firmware uses random()); `from_node`
 * is the sender, i.e. our own node number. Returns MT_PKI_OK, MT_PKI_ERR_ARG or MT_PKI_ERR_SPACE;
 * nothing is written on error. This function does not enforce the radio's payload limit (255 bytes minus
 * the 16-byte header); the caller must. */
int mt_pki_encrypt_with_key(const uint8_t key[MT_PKI_KEY_LEN], uint32_t from_node, uint64_t packet_id,
                            uint32_t extra_nonce, const uint8_t *plain, size_t plain_len, uint8_t *out, size_t out_cap,
                            size_t *out_len);

/* Verify and decrypt a payload with an already derived key. `in` is the whole payload after the radio
 * header (in_len bytes); `from_node` and `packet_id` come from the header of the received packet.
 * The firmware only attempts PKI decryption when in_len > 12, and so does this function: in_len <= 12
 * gives MT_PKI_ERR_SHORT. Writes in_len - 12 bytes of plaintext to `out` and stores that count in
 * *out_len. `out` may equal `in`. out_cap must be at least in_len - 12. The tag is checked in constant
 * time; on MT_PKI_ERR_AUTH the output bytes are zeroed and *out_len is 0. Returns MT_PKI_OK, or one of
 * MT_PKI_ERR_ARG / _SHORT / _SPACE / _AUTH. */
int mt_pki_decrypt_with_key(const uint8_t key[MT_PKI_KEY_LEN], uint32_t from_node, uint64_t packet_id, const uint8_t *in,
                            size_t in_len, uint8_t *out, size_t out_cap, size_t *out_len);

/* Convenience: mt_pki_derive_key() then mt_pki_encrypt_with_key(). `our_priv` is our 32-byte private
 * key, `peer_pub` the destination's 32-byte public key (learned from its NodeInfo), `from_node` our own
 * node number. Extra error: MT_PKI_ERR_KEY. */
int mt_pki_encrypt(const uint8_t our_priv[32], const uint8_t peer_pub[32], uint32_t from_node, uint64_t packet_id,
                   uint32_t extra_nonce, const uint8_t *plain, size_t plain_len, uint8_t *out, size_t out_cap,
                   size_t *out_len);

/* Convenience: mt_pki_derive_key() then mt_pki_decrypt_with_key(). `peer_pub` is the SENDER's public key
 * (the node named in the packet's `from`), `from_node` that sender's node number. Extra error: MT_PKI_ERR_KEY. */
int mt_pki_decrypt(const uint8_t our_priv[32], const uint8_t peer_pub[32], uint32_t from_node, uint64_t packet_id,
                   const uint8_t *in, size_t in_len, uint8_t *out, size_t out_cap, size_t *out_len);

#ifdef __cplusplus
}
#endif
