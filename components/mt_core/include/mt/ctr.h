/* AES-CTR exactly as the Meshtastic firmware applies it to channel-encrypted packets
 * (firmware v2.7.26: src/mesh/CryptoEngine.cpp initNonce():263-272, encryptAESCtr():242-258).
 *
 * Counter block, 16 bytes (all multi-byte fields little-endian), as built by mt_ctr_init_nonce():
 *   bytes  0..3   packet id, low 32 bits
 *   bytes  4..7   high 32 bits of the 64-bit packet id (always 0 for real packets) -- OR, if
 *                 `extra_nonce` is non-zero, the extra nonce (PKI direct messages only)
 *   bytes  8..11  `from` node number
 *   bytes 12..15  block counter, starts at 0
 *
 * Counter increment (rweather Crypto CTR with setCounterSize(4)): the keystream block for
 * counter value n is AES(key, block with bytes 12..15 = n as a BIG-endian 32-bit number, i.e.
 * byte 15 is the least significant). The first block uses counter 0. Only these last four
 * bytes count; they wrap from 0xFFFFFFFF to 0 without carrying into byte 11. (Note the byte
 * order of the counter differs from the little-endian ids in bytes 0..11.)
 *
 * Encryption and decryption are the same operation. */
/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define MT_CTR_NONCE_LEN 16
/* The firmware refuses (logs and leaves the data unencrypted) payloads longer than this
 * (MAX_BLOCKSIZE in CryptoEngine.h). mt_ctr_crypt() returns an error instead. */
#define MT_CTR_MAX_PACKET 256

/* Fill nonce[16] the way the firmware's initNonce(fromNode, packetId, extraNonce) does:
 * all zero, then packet_id as 8 little-endian bytes at offset 0, from_node as 4 LE bytes at
 * offset 8, then, only if extra_nonce != 0, extra_nonce as 4 LE bytes at offset 4 (replacing
 * the packet id's upper half). Bytes 12..15 stay 0. For a normal packet pass the 32-bit
 * MeshPacket id widened to 64 bits and extra_nonce 0. The PKI layer (mt/pki.h) uses the
 * first 13 bytes of the same layout as the CCM nonce. */
void mt_ctr_init_nonce(uint8_t nonce[MT_CTR_NONCE_LEN], uint32_t from_node, uint64_t packet_id, uint32_t extra_nonce);

/* Low-level CTR: XOR `len` bytes of keystream into `in`, writing `out` (the two may be the
 * same buffer; partial overlap is not allowed). The keystream is AES(key, iv + n) for
 * n = 0, 1, 2, ... where the increment follows the convention above: only iv[12..15] change,
 * as a big-endian 32-bit counter that wraps without carrying further. `iv` is not modified.
 * key_len must be 16 or 32. Returns 0, or -1 for a bad key length or NULL pointer (when len
 * is non-zero); `out` is untouched on error. len is not limited, but a message of 2^32 blocks
 * or more would reuse keystream. */
int mt_ctr_raw(const uint8_t *key, size_t key_len, const uint8_t iv[MT_CTR_NONCE_LEN], const uint8_t *in, uint8_t *out,
               size_t len);

/* Encrypt or decrypt a Meshtastic channel payload: builds the nonce with mt_ctr_init_nonce()
 * and calls mt_ctr_raw(). key_len must be 16 (AES-128) or 32 (AES-256); expand short channel
 * keys first. len must be <= MT_CTR_MAX_PACKET. Returns 0 on success, -1 on a bad argument. */
int mt_ctr_crypt(const uint8_t *key, size_t key_len, uint64_t packet_id, uint32_t from_node, uint32_t extra_nonce,
                 const uint8_t *in, uint8_t *out, size_t len);

#ifdef __cplusplus
}
#endif
