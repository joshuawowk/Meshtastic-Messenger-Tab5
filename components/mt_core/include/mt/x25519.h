/* X25519 Diffie-Hellman on Curve25519 (RFC 7748). Constant-time Montgomery ladder: no branch or
 * table index depends on the scalar. Field arithmetic uses 16 limbs of 16 bits in int64_t, so it
 * needs no 128-bit type and runs the same on RISC-V and on a PC. All byte strings are the
 * little-endian encodings of RFC 7748. */
/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define MT_X25519_KEY_LEN 32

/* The RFC 7748 function X25519(scalar, u): the scalar is clamped as the RFC says (clear the low
 * 3 bits, clear bit 255, set bit 254), the top bit of u is ignored, and u values >= 2^255-19 are
 * reduced. Writes the 32-byte result to out. `out` may alias `scalar` or `u`. No failure case;
 * the result may be all zero for a low-order u (see mt_x25519_shared()). */
void mt_x25519(uint8_t out[MT_X25519_KEY_LEN], const uint8_t scalar[MT_X25519_KEY_LEN], const uint8_t u[MT_X25519_KEY_LEN]);

/* Public key for a private key: X25519(priv, 9). Mirrors the firmware's regeneratePublicKey():
 * returns -1 (and zeroes pub) if priv is all zero or the resulting public key is a weak point,
 * else 0. Fresh private keys are 32 random bytes supplied by the caller. */
int mt_x25519_public_key(uint8_t pub[MT_X25519_KEY_LEN], const uint8_t priv[MT_X25519_KEY_LEN]);

/* Returns 1 if k is one of the five points that give a predictable shared secret (the list the
 * firmware's rweather Crypto library checks: 0, 1, the two points of order 8, and p-1; the top bit
 * of k is ignored, and the non-canonical forms are caught by mt_x25519_shared()), else 0. */
int mt_x25519_is_weak_point(const uint8_t k[MT_X25519_KEY_LEN]);

/* Shared secret X25519(priv, peer_pub) with the checks the firmware's Curve25519::dh2() makes:
 * fails if peer_pub is a weak point, if peer_pub (top bit cleared) is not below 2^255-19, or if
 * the result is a weak point (this includes the all-zero result). Returns 0 on success, -1 on
 * failure; on failure `shared` is set to all zero. The raw secret should be hashed before use
 * as a key (mt/pki.h does that). `shared` may alias either input. */
int mt_x25519_shared(uint8_t shared[MT_X25519_KEY_LEN], const uint8_t priv[MT_X25519_KEY_LEN],
                     const uint8_t peer_pub[MT_X25519_KEY_LEN]);

#ifdef __cplusplus
}
#endif
