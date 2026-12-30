// See identity_key.h.
// SPDX-License-Identifier: GPL-3.0-only
#include "identity_key.h"

#include <stddef.h>
#include <string.h>

#include "mt/sha256.h"

static idkey_result_t without_key(uint8_t priv[32], idkey_result_t why)
{
    memset(priv, 0, 32);
    return why;
}

void identity_key_seed(const idkey_rng_t *rng, void *ctx, const void *extra, size_t extra_len, uint8_t seed[32])
{
    /* Just after the source is switched on the converter has made only a few samples, so wait before drawing, and draw
     * more than the seed needs. */
    uint8_t raw[64];
    rng->source_on(ctx);
    rng->wait_ms(ctx, 10);
    rng->fill(ctx, raw, sizeof(raw));
    rng->source_off(ctx);

    mt_sha256_ctx_t h;
    mt_sha256_init(&h);
    mt_sha256_update(&h, raw, sizeof(raw));
    mt_sha256_update(&h, extra, extra_len);
    mt_sha256_final(&h, seed);
    memset(raw, 0, sizeof(raw));
}

idkey_result_t identity_key_load(const idkey_ops_t *ops, void *ctx, uint8_t priv[32])
{
    bool damaged = false;
    switch (ops->read(ctx, priv)) {
    case IDKEY_IO_OK:
        if (ops->usable(priv)) return IDKEY_LOADED;
        damaged = true;
        break;
    case IDKEY_IO_DAMAGED:
        damaged = true;
        break;
    case IDKEY_IO_NOT_FOUND:
        break;
    default:
        return without_key(priv, IDKEY_UNREADABLE);
    }
    if (!ops->make(priv) || !ops->write(ctx, priv)) return without_key(priv, IDKEY_UNSAVED);
    return damaged ? IDKEY_REPLACED : IDKEY_CREATED;
}

const char *identity_key_notice(idkey_result_t r)
{
    switch (r) {
    case IDKEY_REPLACED: return "The stored identity key was damaged: this node has a new one";
    case IDKEY_UNREADABLE: return "Identity key unreadable: encrypted direct messages are off";
    case IDKEY_UNSAVED: return "Identity key not saved: encrypted direct messages are off";
    default: return NULL;
    }
}

const char *identity_key_stage(idkey_result_t r)
{
    if (r == IDKEY_REPLACED) return "NEW ID KEY";
    return identity_key_usable(r) ? "READY" : "NO ID KEY";
}
