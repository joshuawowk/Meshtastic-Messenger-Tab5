/* Meshtastic channel keys: PSK expansion and the one-byte channel hash carried in the packet header.
 * Follows firmware v2.7.26.54e0d8d (Channels.cpp:27-52, 208-256, 358-374; Channels.h:144).
 * SPDX-License-Identifier: GPL-3.0-only */
#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define MT_PSK_MAX 32u /* ChannelSettings.psk is at most 32 bytes */

/* The default key, the one the single-byte PSK "AQ==" (index 1) stands for. Const table. */
extern const uint8_t mt_default_psk[16];

/* Expand a ChannelSettings.psk into the key actually used (Channels::getKey):
 *   0 bytes            -> key length 0, no encryption (a SECONDARY channel with an empty PSK uses the primary's key:
 *                         the caller passes the primary's psk in that case)
 *   1 byte, value 0    -> key length 0, no encryption
 *   1 byte, value N>=1 -> the default key with its last byte increased by N-1 (uint8 wrap-around); N = 1 is unchanged
 *   2..15 bytes        -> the bytes zero-padded to 16 (AES-128)
 *   16 bytes           -> as is (AES-128)
 *   17..31 bytes       -> the bytes zero-padded to 32 (AES-256)
 *   32 bytes           -> as is (AES-256)
 * out32 is always fully written (unused bytes are zero). Returns the key length 0, 16 or 32, or -1 for a NULL out32,
 * a NULL psk with psk_len > 0, or psk_len > 32. */
int mt_channel_expand_psk(const uint8_t *psk, size_t psk_len, uint8_t out32[MT_PSK_MAX]);

/* The one-byte hash of a channel as put in the header (Channels::generateHash): the XOR of every byte of `name`
 * followed by the XOR of every byte of the EXPANDED key (key_len 0, 16 or 32). `name` is the effective name (see
 * mt_channel_effective_name). Not related to the djb2 slot hash of region.h. A channel whose hash is 0 collides with
 * the PKI marker. NULL name counts as empty, NULL key with key_len 0 is allowed. */
uint8_t mt_channel_hash(const char *name, const uint8_t *key, size_t key_len);

/* The name the firmware hashes: the stored name, or the modem preset's long display name when the stored name is
 * empty (Channels::getName with use_preset). Same as mt_preset_channel_name in region.h. */
const char *mt_channel_effective_name(int preset, const char *stored_name);

/* Everything derived from one channel's settings. */
typedef struct {
    uint8_t key[MT_PSK_MAX]; /* expanded key, zero-filled beyond key_len */
    uint8_t key_len;         /* 0 (no encryption), 16 or 32 */
    uint8_t hash;            /* header channel byte */
} mt_channel_keys_t;

/* Expand `psk` and compute the channel hash for a channel whose stored name is `stored_name` under modem preset
 * `preset`. Returns 0 and fills *out, or -1 (NULL out or psk_len > 32; *out is then unspecified). */
int mt_channel_derive(mt_channel_keys_t *out, const char *stored_name, int preset, const uint8_t *psk, size_t psk_len);

#ifdef __cplusplus
}
#endif
