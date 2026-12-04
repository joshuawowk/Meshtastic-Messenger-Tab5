/* AES-CTR as the Meshtastic firmware uses it: nonce layout and 32-bit big-endian block counter. */
/* SPDX-License-Identifier: GPL-3.0-only */
#include "mt/ctr.h"

#include <string.h>

#include "mt/aes.h"

static void put_le32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

void mt_ctr_init_nonce(uint8_t nonce[MT_CTR_NONCE_LEN], uint32_t from_node, uint64_t packet_id, uint32_t extra_nonce)
{
    memset(nonce, 0, MT_CTR_NONCE_LEN);
    put_le32(nonce, (uint32_t)packet_id);
    put_le32(nonce + 4, (uint32_t)(packet_id >> 32));
    put_le32(nonce + 8, from_node);
    if (extra_nonce != 0) put_le32(nonce + 4, extra_nonce);
}

int mt_ctr_raw(const uint8_t *key, size_t key_len, const uint8_t iv[MT_CTR_NONCE_LEN], const uint8_t *in, uint8_t *out,
               size_t len)
{
    mt_aes_ctx_t aes;
    uint8_t counter[16], ks[16];

    if (!iv || (len > 0 && (!in || !out))) return -1;
    if (mt_aes_set_key(&aes, key, key_len) != 0) return -1;
    memcpy(counter, iv, 16);

    for (size_t off = 0; off < len; off += 16) {
        mt_aes_encrypt_block(&aes, counter, ks);
        const size_t n = len - off < 16 ? len - off : 16;
        for (size_t i = 0; i < n; i++) out[off + i] = (uint8_t)(in[off + i] ^ ks[i]);
        /* Increment bytes 12..15 as a big-endian 32-bit number; no carry out of byte 12. */
        for (int i = 15; i >= 12; i--) {
            if (++counter[i] != 0) break;
        }
    }
    mt_aes_wipe(&aes);
    memset(ks, 0, sizeof(ks));
    return 0;
}

int mt_ctr_crypt(const uint8_t *key, size_t key_len, uint64_t packet_id, uint32_t from_node, uint32_t extra_nonce,
                 const uint8_t *in, uint8_t *out, size_t len)
{
    uint8_t nonce[MT_CTR_NONCE_LEN];
    if (len > MT_CTR_MAX_PACKET) return -1;
    mt_ctr_init_nonce(nonce, from_node, packet_id, extra_nonce);
    return mt_ctr_raw(key, key_len, nonce, in, out, len);
}
