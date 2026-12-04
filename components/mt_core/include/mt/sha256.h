/* SHA-256 (FIPS 180-4): incremental and one-shot. */
/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define MT_SHA256_DIGEST_LEN 32
#define MT_SHA256_BLOCK_LEN 64

/* Hashing state. Plain data owned by the caller; no allocation anywhere. */
typedef struct {
    uint32_t h[8];                   /* chaining value */
    uint8_t buf[MT_SHA256_BLOCK_LEN]; /* partial block */
    uint64_t total_len;              /* bytes absorbed so far */
    size_t buf_len;                  /* bytes currently in buf (0..63) */
} mt_sha256_ctx_t;

/* Start a new hash. */
void mt_sha256_init(mt_sha256_ctx_t *ctx);

/* Absorb `len` bytes. `data` may be NULL only when len is 0. */
void mt_sha256_update(mt_sha256_ctx_t *ctx, const void *data, size_t len);

/* Finish and write the 32-byte digest (big-endian words, as FIPS 180-4 prints it). The context
 * is wiped afterwards; call mt_sha256_init() before reusing it. */
void mt_sha256_final(mt_sha256_ctx_t *ctx, uint8_t out[MT_SHA256_DIGEST_LEN]);

/* One-shot: digest of data[0..len). `out` may alias `data`. */
void mt_sha256(const void *data, size_t len, uint8_t out[MT_SHA256_DIGEST_LEN]);

#ifdef __cplusplus
}
#endif
