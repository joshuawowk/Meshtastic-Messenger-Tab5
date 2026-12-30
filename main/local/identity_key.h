// The local node's private key: load it, or make one, without ever changing identity silently.
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    IDKEY_IO_OK = 0,
    IDKEY_IO_NOT_FOUND,  /* nothing stored: a first run */
    IDKEY_IO_DAMAGED,    /* something is stored that is not a 32-byte key */
    IDKEY_IO_ERROR       /* the store could not be opened or read: a key may be there */
} idkey_io_t;

typedef struct {
    idkey_io_t (*read)(void *ctx, uint8_t key[32]);
    bool (*write)(void *ctx, const uint8_t key[32]); /* true only when stored for good */
    bool (*usable)(uint8_t key[32]);                 /* derives the key pair; may adjust the key */
    bool (*make)(uint8_t key[32]);                   /* a new key from the hardware random generator */
} idkey_ops_t;

typedef enum {
    IDKEY_LOADED = 0,
    IDKEY_CREATED,    /* first run: made and stored */
    IDKEY_REPLACED,   /* the stored key was damaged: a new one made and stored */
    IDKEY_UNREADABLE, /* no key in use, and nothing written */
    IDKEY_UNSAVED     /* no key in use: a new one could not be stored */
} idkey_result_t;

/* A draw of random bytes with the hardware's source of randomness switched on around it. On the ESP32-P4 that
 * source is the SAR ADC (ESP-IDF, "Random Number Generation"), so the ADC is in use between `source_on` and `source_off`. */
typedef struct {
    void (*source_on)(void *ctx);
    void (*wait_ms)(void *ctx, unsigned ms); /* at least this long */
    void (*fill)(void *ctx, void *out, size_t len);
    void (*source_off)(void *ctx);
} idkey_rng_t;

/* 32 bytes to make a new key from: SHA-256 over 64 random bytes and `extra` (what else this Tab5 knows: its chip
 * id, the time). Hashed together, `extra` can only add to what the random bytes give. */
void identity_key_seed(const idkey_rng_t *rng, void *ctx, const void *extra, size_t extra_len, uint8_t seed[32]);

/* Fills `priv` for LOADED, CREATED and REPLACED; otherwise zeroes it and the node runs without a key
 * (no encrypted direct messages, no public key announced) rather than under an identity it would lose. */
idkey_result_t identity_key_load(const idkey_ops_t *ops, void *ctx, uint8_t priv[32]);
static inline bool identity_key_usable(idkey_result_t r) { return r <= IDKEY_REPLACED; }
/* A sentence for the Radio screen, or NULL when there is nothing to tell. */
const char *identity_key_notice(idkey_result_t r);
/* The status chip's word, on every screen. */
const char *identity_key_stage(idkey_result_t r);

#ifdef __cplusplus
}
#endif
