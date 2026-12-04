/* Meshtastic node engine: receive, decrypt, node database, text and direct messages, ACKs, relaying, FromRadio bridge.
 * SPDX-License-Identifier: GPL-3.0-only
 *
 * Portable C11 with no operating-system or ESP-IDF headers. It depends on components/mt_core (crypto, radio plan,
 * header, dedup, flooding rules) and on the nanopb Meshtastic messages. Behavior follows Meshtastic firmware v2.7.26
 * (GPL-3.0, https://github.com/meshtastic/firmware): Router.cpp (encrypt/decrypt, PKI choice), ReliableRouter.cpp
 * (ACKs), NextHopRouter.cpp / FloodingRouter.cpp (relaying, retransmission), NodeDB.cpp (nodeinfo and key rules),
 * NodeInfoModule.cpp, RoutingModule.cpp (response hop limit).
 *
 * HOW IT IS USED
 *
 *   The engine never touches a radio, a clock or a random number generator. The caller (the app's radio task):
 *     1. creates it with mt_node_create(), calls mt_node_start();
 *     2. gives every received LoRa frame to mt_node_rx() (together with the SNR and RSSI the radio measured);
 *     3. calls mt_node_tick() now and then, and mt_node_poll_tx() to fetch frames that are due to be transmitted,
 *        and sends each one on the radio (mt_node_next_wake_ms() says how long it may sleep);
 *     4. lets the app talk to it through mt_node_send_text() or by writing ToRadio protobufs with mt_node_to_radio().
 *   Everything the app should see comes out through the to_phone callback as FromRadio protobufs, byte for byte what the
 *   firmware's phone API produces, so an existing FromRadio decoder works unchanged.
 *
 *   Time is a millisecond counter that the caller passes in (it may wrap; the engine compares with unsigned
 *   subtraction). The engine is NOT thread safe: call it from one task only. The to_phone callback runs inside the
 *   engine's calls, on the caller's task.
 *
 * WHAT IS SUPPORTED (and what is not): see the end of this file. */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "mt/channel.h"
#include "mt/dedup.h"
#include "mt/flood.h"
#include "mt/header.h"
#include "mt/region.h"

#ifdef __cplusplus
extern "C" {
#endif

#define MT_NODE_LONG_NAME_LEN 40 /* including the NUL, as the User protobuf */
#define MT_NODE_SHORT_NAME_LEN 5 /* including the NUL */
#define MT_NODE_CHANNEL_NAME_LEN 12
#define MT_NODE_TX_QUEUE 16   /* frames waiting for their transmit time (MT_MAX_TX_QUEUE) */
#define MT_NODE_PENDING_ACKS 4 /* our want_ack packets being retransmitted at one time */
#define MT_NODE_MAX_TEXT 221   /* longest text that fits in one PKI-encrypted packet (255 - 16 - 12 - 6) */

/* One entry of the node database. num == 0 means "free slot". The caller provides the array. */
typedef struct {
    uint32_t num;
    bool has_user;
    char long_name[MT_NODE_LONG_NAME_LEN];
    char short_name[MT_NODE_SHORT_NAME_LEN];
    bool has_key; /* public_key is valid (32-byte X25519 key from the node's NodeInfo) */
    uint8_t public_key[32];
    bool has_position;
    int32_t lat_i; /* 1e-7 degrees */
    int32_t lon_i;
    bool has_altitude;
    int32_t altitude_m;
    uint32_t last_heard_ms;   /* engine clock at the last packet from this node (used to pick who to evict) */
    uint32_t last_heard_unix; /* Unix seconds, 0 when the clock was not set (mt_node_set_unix_time) */
    float snr;                /* of the last packet */
    bool has_hops;
    uint8_t hops_away;
    uint32_t hw_model;
    uint32_t role;
} mt_nodedb_entry_t;

typedef struct {
    /* ---- identity ---- */
    uint8_t mac[6];                                /* the node number comes from mac[2..5], as in the firmware */
    char long_name[MT_NODE_LONG_NAME_LEN];         /* "" = "Meshtastic %04x" of the node number's low 16 bits */
    char short_name[MT_NODE_SHORT_NAME_LEN];       /* "" = "%04x" of the same */
    uint8_t private_key[32];                       /* X25519 private key, from a strong random source */
    bool has_private_key;                          /* false = no PKI: plain channel DMs, no key in NodeInfo */

    /* ---- the one channel (primary) ---- */
    int preset;                                    /* mt_preset_t, default LongFast */
    char channel_name[MT_NODE_CHANNEL_NAME_LEN];   /* "" = the preset's name ("LongFast") */
    uint8_t psk[MT_PSK_MAX];                       /* default one byte 0x01 = the well-known default key */
    size_t psk_len;                                /* 0 = no encryption */

    /* ---- behavior ---- */
    uint8_t hop_limit;                    /* hops for packets we originate, 1..7, default 3 */
    mt_role_t role;                       /* default CLIENT */
    mt_rebroadcast_mode_t rebroadcast_mode; /* default ALL; NONE or role CLIENT_MUTE turn relaying off */
    bool relay_unknown_channels;          /* relay frames whose channel hash we cannot decrypt (the firmware does). default true */
    bool accept_legacy_dm;                /* deliver channel-encrypted (non-PKI) DMs to us (firmware 2.7 drops them). default true */
    int8_t tx_power_dbm;                  /* 0 = the region's limit */
    uint32_t nodeinfo_first_ms;           /* first NodeInfo broadcast this long after mt_node_start. default 10000 */
    uint32_t nodeinfo_interval_ms;        /* then every this often. default 3 hours. 0 = never */

    /* ---- caller storage ---- */
    mt_nodedb_entry_t *db;                /* node database array (may be NULL with db_capacity 0: nobody is remembered) */
    uint32_t db_capacity;
    mt_dedup_entry_t *history;            /* packet history array, at least MT_DEDUP_MIN_CAPACITY (4); 64..200 is sensible */
    uint32_t history_capacity;

    /* ---- callbacks ---- */
    uint32_t (*random32)(void *user);     /* REQUIRED: a fresh random 32-bit value each call */
    void (*to_phone)(void *user, const uint8_t *from_radio, size_t len); /* one FromRadio protobuf per call; may be NULL */
    void *user;
} mt_node_config_t;

typedef struct mt_node mt_node_t; /* opaque; allocated by mt_node_create */

typedef enum {
    MT_RX_OK = 0,       /* a new packet that we decoded and processed (it may also have been queued for relaying) */
    MT_RX_DUPLICATE,    /* seen before: not delivered again (a queued relay may have been cancelled) */
    MT_RX_OWN_ECHO,     /* our own packet relayed back to us: counted as an implicit ACK when that applies */
    MT_RX_NO_CHANNEL,   /* the channel hash is not ours and it is not a PKI packet for us: not delivered */
    MT_RX_BAD_FRAME,    /* too short, too long or from node 0: ignored */
    MT_RX_BAD_PAYLOAD,  /* the hash matched but decryption or protobuf decoding failed: ignored, never relayed */
    MT_RX_ARG           /* NULL argument */
} mt_rx_result_t;

/* Result codes of the send functions (0 = queued). */
#define MT_NODE_OK 0
#define MT_NODE_ERR_ARG (-1)      /* NULL, empty text, bad value */
#define MT_NODE_ERR_TOO_LARGE (-2) /* the packet would not fit in 255 bytes */
#define MT_NODE_ERR_BUSY (-3)     /* transmit queue or ACK tracker full: try again later */
#define MT_NODE_ERR_CRYPTO (-4)   /* encryption failed (for example the peer's key was refused) */
#define MT_NODE_ERR_DECODE (-5)   /* mt_node_to_radio: not a valid ToRadio */

/* Fill cfg with the defaults described above (everything else zero). */
void mt_node_config_defaults(mt_node_config_t *cfg);

/* Make a 32-byte X25519 private key from 32 random bytes the caller supplies (clamps nothing: X25519 clamps itself) and
 * give back its public key. Returns 0, or -1 when the bytes are unusable (all zero, or a weak public key): ask the
 * random source again. */
int mt_node_make_keypair(const uint8_t random32_bytes[32], uint8_t priv[32], uint8_t pub[32]);

/* Create the engine. Copies cfg (the db and history arrays stay the caller's and must outlive the engine). Returns NULL
 * for a bad configuration (no random32, missing history, a preset that does not fit the US band) or no memory. */
mt_node_t *mt_node_create(const mt_node_config_t *cfg);

/* Free the engine and wipe the key material it holds. Safe on NULL. The caller's arrays are not touched. */
void mt_node_destroy(mt_node_t *n);

/* Start the clock: schedules the first NodeInfo broadcast. Call once, after creating. */
void mt_node_start(mt_node_t *n, uint32_t now_ms);

/* Tell the engine the current Unix time in seconds (for rx_time and last_heard); optional. */
void mt_node_set_unix_time(mt_node_t *n, uint32_t now_ms, uint32_t unix_s);

/* What the radio must be set to: frequency, bandwidth, spreading factor, coding rate, preamble, sync word, LDRO, TX
 * power. Valid for the life of the engine. */
const mt_radio_plan_t *mt_node_radio_plan(const mt_node_t *n);

/* Our node number, short/long name and public key (NULL when we have none). The name pointers stay valid until destroy. */
uint32_t mt_node_num(const mt_node_t *n);
const char *mt_node_long_name(const mt_node_t *n);
const char *mt_node_short_name(const mt_node_t *n);
const uint8_t *mt_node_public_key(const mt_node_t *n);

/* Number of used database entries / the entry for a node number (NULL when unknown). */
uint32_t mt_node_db_count(const mt_node_t *n);
const mt_nodedb_entry_t *mt_node_db_find(const mt_node_t *n, uint32_t num);

/* Handle one received LoRa frame (16-byte header + payload, 16..255 bytes). `snr_db` and `rssi_dbm` are what the
 * radio reported. Everything is bounds-checked; any byte string is safe to pass. Effects: node database update,
 * FromRadio output, ACK / NodeInfo reply and relaying are queued (nothing is transmitted here). */
mt_rx_result_t mt_node_rx(mt_node_t *n, uint32_t now_ms, const uint8_t *frame, size_t len, float snr_db, int rssi_dbm);

/* Housekeeping: periodic NodeInfo, retransmission of want_ack packets that were not acknowledged (and the failure
 * report when they give up). Call at least as often as mt_node_next_wake_ms() says. */
void mt_node_tick(mt_node_t *n, uint32_t now_ms);

/* If a queued frame is due at now_ms, copy it to out (cap should be 255), set *len and return 1; else return 0. Call
 * repeatedly until it returns 0. The caller transmits the frame on the radio (blocking is fine) and then calls
 * mt_node_tx_done() with the time it took. */
int mt_node_poll_tx(mt_node_t *n, uint32_t now_ms, uint8_t *out, size_t cap, size_t *len);

/* The radio finished transmitting a frame (or gave up): `airtime_ms` is how long the channel was busy. Pending
 * retransmission timers are pushed back by that much, as in the firmware. */
void mt_node_tx_done(mt_node_t *n, uint32_t airtime_ms);

/* Milliseconds from now_ms until the engine next needs a call (0 = now). UINT32_MAX = nothing scheduled. */
uint32_t mt_node_next_wake_ms(const mt_node_t *n, uint32_t now_ms);

/* Send a text message. to = MT_BROADCAST for the channel, or a node number for a direct message: encrypted with
 * the shared key (PKI) when we hold the peer's public key and our own, else with the channel key. want_ack asks the
 * destination for an ACK (the engine retransmits up to 3 times in all; the result arrives as a ROUTING_APP packet
 * in the FromRadio stream with request_id = *id_out). The text is 1..MT_NODE_MAX_TEXT bytes (not interpreted).
 * *id_out (may be NULL) receives the packet id. Returns MT_NODE_OK or a negative MT_NODE_ERR_*. */
int mt_node_send_text(mt_node_t *n, uint32_t now_ms, uint32_t to, const char *text, size_t text_len, bool want_ack,
                      uint32_t *id_out);

/* Broadcast (or unicast to `to`) our NodeInfo. want_response asks receivers to answer with theirs. */
int mt_node_send_nodeinfo(mt_node_t *n, uint32_t now_ms, uint32_t to, bool want_response);

/* The phone-API bridge, in: one ToRadio protobuf from the app.
 *   want_config_id  -> emits, in this order: MyNodeInfo; our own NodeInfo; Channel (index 0, PRIMARY); a NodeInfo for each
 *                      database entry; config_complete_id (echoing the id).
 *   packet          -> a MeshPacket with a decoded Data payload is sent (to, want_ack, id, hop_limit, portnum, payload
 *                      are honored; id 0 gets a fresh one; PKI is chosen as in mt_node_send_text for direct messages
 *                      on ports where the firmware allows it). Encrypted packets are refused.
 *   anything else   -> ignored (OK).
 * Returns MT_NODE_OK or a negative MT_NODE_ERR_*. */
int mt_node_to_radio(mt_node_t *n, uint32_t now_ms, const uint8_t *to_radio, size_t len);

/* Statistics for the diagnostics line. */
typedef struct {
    uint32_t rx_frames;      /* every frame given to mt_node_rx */
    uint32_t rx_bad;         /* BAD_FRAME + BAD_PAYLOAD */
    uint32_t rx_no_channel;
    uint32_t rx_duplicates;
    uint32_t rx_delivered;   /* packets passed to the app */
    uint32_t tx_frames;      /* frames handed out by mt_node_poll_tx */
    uint32_t relayed;        /* relays queued */
    uint32_t acks_sent;
    uint32_t retransmissions;
    uint32_t give_ups;
} mt_node_stats_t;
void mt_node_stats(const mt_node_t *n, mt_node_stats_t *out);

/* NOT IMPLEMENTED on purpose (the firmware does these; this engine does not):
 *  - secondary channels, channel changes from the app (admin messages), ADMIN_APP, traceroute, telemetry, position
 *    broadcasts of our own, neighbor info, store-and-forward, MQTT, canned messages, remote hardware, Ham mode;
 *  - next-hop routing (we always flood: next_hop is 0 on everything we send) and favorite-router rules;
 *  - channel-utilization based delays (the delays assume an idle channel) and the firmware's airtime duty limits;
 *  - persistence of the node database (the app persists only identity and settings; the database refills from the air);
 *  - the firmware's ACK-with-want_ack for text DMs (our ACKs are plain ACKs). */

#ifdef __cplusplus
}
#endif
