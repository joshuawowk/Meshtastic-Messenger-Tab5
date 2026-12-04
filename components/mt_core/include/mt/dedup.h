/* Meshtastic recently-seen packet history (PacketHistory): duplicate detection keyed by (sender, id), the relayers
 * heard for each packet, hop-limit upgrades and flood-fallback detection.
 * Follows firmware v2.7.26.54e0d8d (src/mesh/PacketHistory.h/.cpp), including its eviction rule.
 *
 * Differences from the firmware, all deliberate:
 *  - storage is caller-provided, time is a caller-provided uint32 millisecond clock (wrap-safe);
 *  - an OPTIONAL age limit (max_age_ms, 0 = none). The firmware v2.7.26 has NO age limit: records leave only when a
 *    newer packet needs the slot (oldest first). Pass 0 for firmware behaviour.
 * SPDX-License-Identifier: GPL-3.0-only */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "mt/header.h"

#ifdef __cplusplus
extern "C" {
#endif

#define MT_DEDUP_RELAYERS 6u         /* NUM_RELAYERS */
#define MT_DEDUP_MIN_CAPACITY 4u     /* the firmware refuses fewer than 4 records */
/* PACKETHISTORY_MAX = max(MAX_NUM_NODES * 2, 100). MAX_NUM_NODES is 100 on generic targets (mesh-pb-constants.h:45-65;
 * 80 on nRF52, 10 on STM32WL, 100/200/250 on ESP32-S3 by flash size). 200 is what an ESP32 build uses. */
#define MT_DEDUP_FIRMWARE_CAPACITY 200u

/* One record, 20 bytes. rx_ms == 0 marks an empty record (a clock value of 0 is stored as 1). Fields are private
 * to the implementation; the type is public only so the caller can allocate an array of it. */
typedef struct {
    uint32_t sender;
    uint32_t id;
    uint32_t rx_ms;                          /* when the latest copy was heard */
    uint8_t next_hop;                        /* next_hop asked for in the first copy heard */
    uint8_t hop_bits;                        /* bits 0-2 highest hop_limit heard, bits 3-5 our own tx hop_limit */
    uint8_t relayed_by[MT_DEDUP_RELAYERS];   /* relay bytes: ours, and those who relayed our packet again; 0 = unused */
} mt_dedup_entry_t;

typedef struct {
    mt_dedup_entry_t *entries; /* caller's array, `capacity` records */
    uint32_t capacity;
    uint32_t max_age_ms;       /* 0 = no age limit (firmware) */
    uint32_t our_node;         /* our node number */
    uint8_t our_relay;         /* mt_node_relay_byte(our_node) */
} mt_dedup_t;

/* What mt_dedup_check learned about the packet it was given (all false for a first sighting). */
typedef struct {
    bool seen;             /* (sender, id) was already in the history */
    bool was_upgraded;     /* seen, and this copy has a higher hop_limit than any heard so far */
    bool was_fallback;     /* seen with a next_hop that was not us; now next_hop = 0 and its relayer had already
                              relayed it: the sender fell back to flooding */
    bool we_were_next_hop; /* seen, and the FIRST copy named our relay byte as next_hop */
} mt_dedup_result_t;

/* Set up a history in caller storage. All `capacity` records are cleared. `our_node` is our node number (the relay
 * byte is derived with mt_node_relay_byte). Returns 0, or -1 for NULL pointers or capacity < MT_DEDUP_MIN_CAPACITY. */
int mt_dedup_init(mt_dedup_t *d, mt_dedup_entry_t *storage, uint32_t capacity, uint32_t our_node, uint32_t max_age_ms);

/* Forget everything. */
void mt_dedup_clear(mt_dedup_t *d);

/* PacketHistory::wasSeenRecently for a packet heard (or about to be sent) now. The key is (h->from, h->id); the
 * caller resolves a from of 0 to our own node number first. Packets with id 0 or from 0 are never "seen" and never
 * stored. When `update` is true the history is updated: a new record is stored (evicting the oldest when full), or
 * the existing record's time, highest hop_limit and relayer list are refreshed. The relayer list only learns a
 * relayer when it was a copy of a packet we relayed (our relay byte is in the list) and its hop_limit equals what we
 * sent or one less - that is "someone repeated our transmission", the implicit-ACK evidence.
 * Returns res->seen. `res` may be NULL. now_ms is the caller's millisecond clock (wraps at 2^32; ages use unsigned
 * subtraction). */
bool mt_dedup_check(mt_dedup_t *d, uint32_t now_ms, const mt_header_t *h, bool update, mt_dedup_result_t *res);

/* Record a packet we transmit (FloodingRouter::send / NextHopRouter::send): as mt_dedup_check with update, with
 * relay_node forced to our byte, so that later copies of our own packet are recognised as duplicates. Returns
 * whether it had been seen before. */
bool mt_dedup_note_sent(mt_dedup_t *d, uint32_t now_ms, const mt_header_t *h);

/* PacketHistory::wasRelayer: true when `relayer` is in the packet's relayer list. relayer 0, an unknown packet or an
 * expired record give false. If sole is non-NULL it is set to "relayer was the only one in the list". */
bool mt_dedup_was_relayer(const mt_dedup_t *d, uint32_t now_ms, uint8_t relayer, uint32_t sender, uint32_t id, bool *sole);

/* True when the packet's relayer list holds a relay byte other than ours: somebody repeated a packet we relayed or
 * sent. For our own packet that is the implicit ACK; for one we are relaying it means a neighbour already did. */
bool mt_dedup_heard_other_relay(const mt_dedup_t *d, uint32_t now_ms, uint32_t sender, uint32_t id);

/* PacketHistory::removeRelayer: drop one relay byte from the list (the firmware calls it with our own byte when our
 * queued rebroadcast is cancelled). No effect when the packet or byte is not there. */
void mt_dedup_remove_relayer(mt_dedup_t *d, uint32_t now_ms, uint8_t relayer, uint32_t sender, uint32_t id);

/* Number of live records (non-empty, not expired). For tests and diagnostics. */
uint32_t mt_dedup_count(const mt_dedup_t *d, uint32_t now_ms);

#ifdef __cplusplus
}
#endif
