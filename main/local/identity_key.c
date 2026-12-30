// See identity_key.h.
// SPDX-License-Identifier: GPL-3.0-only
#include "identity_key.h"

#include <stddef.h>
#include <string.h>

static idkey_result_t without_key(uint8_t priv[32], idkey_result_t why)
{
    memset(priv, 0, 32);
    return why;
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
