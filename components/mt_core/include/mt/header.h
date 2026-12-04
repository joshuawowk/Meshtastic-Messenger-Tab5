/* Meshtastic 16-byte on-air header: pack, unpack, node-number relay byte, hop helpers, packet id generator.
 * Follows firmware v2.7.26.54e0d8d (RadioInterface.h:20-56, RadioInterface.cpp:984-998, RadioLibInterface.cpp:566-603,
 * Router.cpp:169-189, NodeDB.h:215).
 * SPDX-License-Identifier: GPL-3.0-only */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define MT_HEADER_LEN 16u                              /* MESHTASTIC_HEADER_LENGTH */
#define MT_MAX_PACKET_LEN 255u                         /* MAX_LORA_PAYLOAD_LEN: header + payload */
#define MT_MAX_PAYLOAD_LEN (MT_MAX_PACKET_LEN - MT_HEADER_LEN) /* 239 bytes after the header */
#define MT_BROADCAST 0xFFFFFFFFu                       /* NODENUM_BROADCAST */
#define MT_HOP_MAX 7u                                  /* HOP_MAX (3 bits) */
#define MT_HOP_RELIABLE 3u                             /* HOP_RELIABLE, the default hop limit */
#define MT_NO_NEXT_HOP 0u                              /* NO_NEXT_HOP_PREFERENCE */
#define MT_NO_RELAY_NODE 0u                            /* NO_RELAY_NODE */

#define MT_FLAG_HOP_LIMIT_MASK 0x07u
#define MT_FLAG_WANT_ACK_MASK 0x08u
#define MT_FLAG_VIA_MQTT_MASK 0x10u
#define MT_FLAG_HOP_START_MASK 0xE0u
#define MT_FLAG_HOP_START_SHIFT 5u

typedef enum {
    MT_HEADER_OK = 0,
    MT_HEADER_ERR_ARG = -1,    /* NULL pointer */
    MT_HEADER_ERR_LEN = -2,    /* shorter than 16 bytes, or longer than 255 */
    MT_HEADER_ERR_SENDER = -3  /* from == 0 (mt_header_unpack_rx only) */
} mt_header_status_t;

/* The header as fields. Wire layout (all multi-byte fields little-endian):
 *   0..3 to, 4..7 from, 8..11 id, 12 flags, 13 channel hash, 14 next_hop, 15 relay_node
 * flags: bits 0-2 hop_limit, bit 3 want_ack, bit 4 via_mqtt, bits 5-7 hop_start. */
typedef struct {
    uint32_t to;        /* destination node number, MT_BROADCAST for everybody */
    uint32_t from;      /* original sender */
    uint32_t id;        /* packet id; 0 is "none" and is never deduplicated */
    uint8_t hop_limit;  /* 0..7, hops still allowed */
    uint8_t hop_start;  /* 0..7, hop_limit the originator started with (0 = old firmware / unknown) */
    bool want_ack;
    bool via_mqtt;
    uint8_t channel;    /* channel hash (mt_channel_derive); 0 marks a PKI packet */
    uint8_t next_hop;   /* last byte of the next-hop node, 0 = flood */
    uint8_t relay_node; /* last byte of the node that transmitted THIS copy, 0 = unknown */
} mt_header_t;

/* Write the 16 header bytes to out[0..15]. Like beginSending(): hop_limit above 7 is replaced by
 * MT_HOP_RELIABLE (3), and hop_start keeps only its low 3 bits ((hop_start << 5) & 0xE0). Returns MT_HEADER_OK or
 * MT_HEADER_ERR_ARG. */
int mt_header_pack(const mt_header_t *h, uint8_t out[MT_HEADER_LEN]);

/* Read a header from the first 16 bytes of a received frame of `len` bytes (header + payload). Fields are exactly
 * what is on the wire; nothing is interpreted. The payload is buf + 16, len - 16 bytes (0 is allowed). Returns
 * MT_HEADER_OK, MT_HEADER_ERR_ARG, or MT_HEADER_ERR_LEN when len < 16 or len > 255. */
int mt_header_unpack(const uint8_t *buf, size_t len, mt_header_t *h);

/* As mt_header_unpack, plus what RadioLibInterface::handleReceiveInterrupt does: a frame with from == 0 is refused
 * (MT_HEADER_ERR_SENDER), and when hop_start == 0 (firmware before 2.3) next_hop and relay_node are not valid and are
 * zeroed. */
int mt_header_unpack_rx(const uint8_t *buf, size_t len, mt_header_t *h);

/* The "last byte of a node number" used for next_hop and relay_node: node & 0xFF, but 0xFF when that is 0
 * (NodeDB::getLastByteOfNodeNum), so a real node never produces the "none" value 0. */
uint8_t mt_node_relay_byte(uint32_t node);

/* getHopsAway(): hop_start - hop_limit, or -1 when unknown (hop_start == 0, or hop_start < hop_limit). The firmware
 * also treats a decoded packet that carries the Data.bitfield as "known" even with hop_start 0; that needs the
 * decrypted payload, so it is not considered here. */
int mt_header_hops_away(const mt_header_t *h);

/* True when `to` is the broadcast address. (NODENUM_BROADCAST_NO_LORA = 1 is never sent over the air.) */
bool mt_is_broadcast(uint32_t to);

/* Packet id generator state: the rolling 10-bit counter of generatePacketId(). A zeroed struct is valid; use
 * mt_packet_id_init to start at a random counter as the firmware does at boot. */
typedef struct {
    uint32_t counter;
} mt_packet_id_state_t;

/* Seed the counter from a caller-supplied random 32-bit value (the firmware uses random(0x7fffffff)). */
void mt_packet_id_init(mt_packet_id_state_t *state, uint32_t random32);

/* The firmware's id: counter = (counter + 1) & 0x3FF; id = counter | (random32 << 10), i.e. a 10-bit rolling
 * counter in the low bits and 22 random bits above it (the low 22 bits of random32 are used). Never returns 0: if
 * the formula gives 0 the counter is advanced once more (the firmware does not guard this, 1 in 2^32). random32 must be
 * a fresh random value for every call. Returns 0 only for a NULL state. */
uint32_t mt_packet_id_next(mt_packet_id_state_t *state, uint32_t random32);

#ifdef __cplusplus
}
#endif
