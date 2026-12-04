/* Meshtastic channel keys: PSK expansion and the one-byte channel hash carried in the packet header.
 * SPDX-License-Identifier: GPL-3.0-only */
#include "mt/channel.h"

#include <string.h>

#include "mt/region.h"

/* Channels.h:144 */
const uint8_t mt_default_psk[16] = {0xd4, 0xf1, 0xbb, 0x3a, 0x20, 0x29, 0x07, 0x59,
                                    0xf0, 0xbc, 0xff, 0xab, 0xcf, 0x4e, 0x69, 0x01};

int mt_channel_expand_psk(const uint8_t *psk, size_t psk_len, uint8_t out32[MT_PSK_MAX])
{
    if (!out32 || psk_len > MT_PSK_MAX || (!psk && psk_len > 0)) return -1;
    memset(out32, 0, MT_PSK_MAX);
    if (psk_len == 0) return 0;
    if (psk_len == 1) {
        uint8_t index = psk[0];
        if (index == 0) return 0;
        memcpy(out32, mt_default_psk, sizeof mt_default_psk);
        out32[15] = (uint8_t)(out32[15] + index - 1u); /* index 1 = unchanged default */
        return 16;
    }
    memcpy(out32, psk, psk_len);
    if (psk_len <= 16) return 16; /* 2..15 padded with zeros, 16 as is */
    return 32;                    /* 17..31 padded with zeros, 32 as is */
}

uint8_t mt_channel_hash(const char *name, const uint8_t *key, size_t key_len)
{
    uint8_t h = 0;
    if (name) {
        for (const char *c = name; *c; c++) h ^= (uint8_t)*c;
    }
    if (key) {
        for (size_t i = 0; i < key_len; i++) h ^= key[i];
    }
    return h;
}

const char *mt_channel_effective_name(int preset, const char *stored_name)
{
    return mt_preset_channel_name(preset, stored_name);
}

int mt_channel_derive(mt_channel_keys_t *out, const char *stored_name, int preset, const uint8_t *psk, size_t psk_len)
{
    if (!out) return -1;
    int len = mt_channel_expand_psk(psk, psk_len, out->key);
    if (len < 0) return -1;
    out->key_len = (uint8_t)len;
    out->hash = mt_channel_hash(mt_channel_effective_name(preset, stored_name), out->key, out->key_len);
    return 0;
}
