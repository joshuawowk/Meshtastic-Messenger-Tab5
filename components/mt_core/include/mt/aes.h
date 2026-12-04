/* AES-128 / AES-256 block encryption (FIPS 197): key expansion and the forward cipher only.
 * The decryption direction is not provided; CTR and CCM modes need only encryption. */
/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define MT_AES_BLOCK_LEN 16
#define MT_AES128_KEY_LEN 16
#define MT_AES256_KEY_LEN 32

/* Expanded key. Plain data owned by the caller (stack or static); it holds key material, so
 * call mt_aes_wipe() when finished with it. Max 14 rounds + 1 = 15 round keys of 16 bytes. */
typedef struct {
    uint8_t rk[15 * MT_AES_BLOCK_LEN]; /* round keys, byte order as in FIPS 197 (word w[i] = rk[4i..4i+3]) */
    int rounds;                        /* 10 for AES-128, 14 for AES-256 */
} mt_aes_ctx_t;

/* Expand a 16-byte (AES-128) or 32-byte (AES-256) key into ctx.
 * Returns 0 on success, -1 if ctx or key is NULL or key_len is not 16 or 32 (ctx is then
 * zeroed and unusable). */
int mt_aes_set_key(mt_aes_ctx_t *ctx, const uint8_t *key, size_t key_len);

/* Encrypt one 16-byte block. `in` and `out` may be the same pointer. ctx must have been set
 * with mt_aes_set_key() successfully. The implementation uses a 256-byte S-box table, so it is
 * not hardened against cache-timing attacks by a co-resident attacker (no such attacker exists
 * on the device; keep this in mind before reusing it elsewhere). */
void mt_aes_encrypt_block(const mt_aes_ctx_t *ctx, const uint8_t in[16], uint8_t out[16]);

/* Overwrite the expanded key with zeros (not optimised away). Safe on a NULL pointer. */
void mt_aes_wipe(mt_aes_ctx_t *ctx);

#ifdef __cplusplus
}
#endif
