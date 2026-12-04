/* Meshtastic flooding / next-hop routing decisions: whether and how to rebroadcast a received packet, what to do
 * with a duplicate, the contention-window delays, and the want_ack retransmission policy.
 * Follows firmware v2.7.26.54e0d8d: NextHopRouter.cpp:127-167 (perhapsRebroadcast), FloodingRouter.cpp:28-159,
 * NextHopRouter.cpp:37-84, Router.cpp:82-130 (shouldDecrementHopLimit), RadioInterface.cpp:559-637 (delays),
 * RadioInterface.h:95-103 (constants), NextHopRouter.cpp:249-338 + ReliableRouter.cpp:17-78 (retransmission).
 * Randomness is always a caller-supplied uint32; time is a caller-supplied millisecond clock.
 * SPDX-License-Identifier: GPL-3.0-only */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "mt/dedup.h"
#include "mt/header.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Config.DeviceConfig.Role numbers (config.proto). */
typedef enum {
    MT_ROLE_CLIENT = 0,
    MT_ROLE_CLIENT_MUTE = 1,
    MT_ROLE_ROUTER = 2,
    MT_ROLE_ROUTER_CLIENT = 3, /* deprecated */
    MT_ROLE_REPEATER = 4,
    MT_ROLE_TRACKER = 5,
    MT_ROLE_SENSOR = 6,
    MT_ROLE_TAK = 7,
    MT_ROLE_CLIENT_HIDDEN = 8,
    MT_ROLE_LOST_AND_FOUND = 9,
    MT_ROLE_TAK_TRACKER = 10,
    MT_ROLE_ROUTER_LATE = 11,
    MT_ROLE_CLIENT_BASE = 12
} mt_role_t;

/* Config.DeviceConfig.RebroadcastMode numbers. Default ALL (0). */
typedef enum {
    MT_REBROADCAST_ALL = 0,
    MT_REBROADCAST_ALL_SKIP_DECODING = 1,
    MT_REBROADCAST_LOCAL_ONLY = 2,
    MT_REBROADCAST_KNOWN_ONLY = 3,
    MT_REBROADCAST_NONE = 4,
    MT_REBROADCAST_CORE_PORTNUMS_ONLY = 5
} mt_rebroadcast_mode_t;

/* Constants from RadioInterface.h / NextHopRouter.h / MeshTypes.h. */
#define MT_CW_MIN 3u                  /* CWmin */
#define MT_CW_MAX 8u                  /* CWmax */
#define MT_SNR_MIN (-20)              /* getCWsize SNR_MIN, dB */
#define MT_SNR_MAX 10                 /* getCWsize SNR_MAX, dB */
#define MT_PROCESSING_TIME_MS 4500u   /* PROCESSING_TIME_MSEC, "empirically determined" */
#define MT_NUM_RELIABLE_RETX 3u       /* transmissions of a want_ack packet we originate (1 + 2 retries) */
#define MT_NUM_INTERMEDIATE_RETX 2u   /* transmissions by a relay that was named next hop (1 + 1 retry) */
#define MT_MAX_TX_QUEUE 16u           /* MAX_TX_QUEUE */

typedef struct {
    uint32_t our_node;
    mt_role_t role;
    mt_rebroadcast_mode_t mode; /* config.device.rebroadcast_mode */
} mt_flood_cfg_t;

/* Things only the node database knows. May be NULL (all false / 0). */
typedef struct {
    bool prev_relay_is_favourite_router; /* a favourite node with role ROUTER, ROUTER_LATE or CLIENT_BASE whose relay
                                            byte equals rx->relay_node (see Router::shouldDecrementHopLimit) */
    uint8_t known_next_hop;              /* NodeInfoLite.next_hop of the packet's destination, 0 = unknown */
} mt_flood_hint_t;

/* Firmware's FloodingRouter::isRebroadcaster(): role is not CLIENT_MUTE and mode is not NONE. The other modes
 * (ALL_SKIP_DECODING, LOCAL_ONLY, KNOWN_ONLY, CORE_PORTNUMS_ONLY) filter on the decrypted content or the node
 * database (Router.cpp:428, :767; RoutingModule.cpp:14-26); those filters are not applied here, the caller applies
 * them before calling mt_flood_decide. */
bool mt_flood_is_rebroadcaster(const mt_flood_cfg_t *cfg);

typedef enum {
    MT_FLOOD_REBROADCAST = 0,
    MT_FLOOD_SKIP_TO_US,         /* addressed to us: delivered, not relayed */
    MT_FLOOD_SKIP_FROM_US,       /* our own packet coming back */
    MT_FLOOD_SKIP_NO_HOPS,       /* hop_limit is 0 */
    MT_FLOOD_SKIP_NO_ID,         /* id 0 is not floodable */
    MT_FLOOD_SKIP_NOT_REBROADCASTER,
    MT_FLOOD_SKIP_NEXT_HOP_OTHER /* the sender asked another node to relay (next_hop set and not our byte) */
} mt_flood_verdict_t;

/* NextHopRouter::perhapsRebroadcast. `rx` is the received header (as from mt_header_unpack_rx). Returns
 * MT_FLOOD_REBROADCAST and, when `out` is non-NULL, the header to transmit:
 *   to, from, id, channel, want_ack, via_mqtt, hop_start: copied unchanged;
 *   hop_limit: rx->hop_limit - 1, except that a ROUTER / ROUTER_LATE / CLIENT_BASE keeps it when the previous relay
 *     is a favourite router (hint) and the packet is not on its first hop (hops_away != 0); the first hop always
 *     decrements;
 *   relay_node: our own relay byte;
 *   next_hop: 0 when rx->next_hop was 0 (plain flood). When rx->next_hop was our byte the firmware re-resolves it from
 *     its node database (NextHopRouter::send): hint->known_next_hop when it is non-zero and not our own byte, else 0.
 * Otherwise returns the reason and leaves *out alone. The checks run in the firmware's order. Transmission still
 * needs mt_dedup_note_sent and the delay from mt_flood_rebroadcast_delay_ms. */
mt_flood_verdict_t mt_flood_decide(const mt_flood_cfg_t *cfg, const mt_header_t *rx, const mt_flood_hint_t *hint,
                                   mt_header_t *out);

/* ---- what to do with a packet whose (sender, id) was already in the history ---- */

#define MT_DUP_STOP_RETX 0x01u        /* stop our retransmissions of (from, id): the packet came back */
#define MT_DUP_CANCEL_QUEUED 0x02u    /* remove our queued rebroadcast of it (and mt_dedup_remove_relayer our byte) */
#define MT_DUP_CLAMP_LATE 0x04u       /* move the queued rebroadcast into the late window, mt_flood_late_window_ms */
#define MT_DUP_REBROADCAST_AGAIN 0x08u /* run mt_flood_decide on it as if new (nothing of ours is queued any more) */
#define MT_DUP_REPLACE_QUEUED 0x10u   /* drop our queued copy with a lower hop_limit, then rebroadcast this better copy */
#define MT_DUP_ACK_IF_NOT_REBROADCAST 0x20u /* if that rebroadcast is refused, we are the destination and it wants an
                                               ACK: send one with hop_limit 0 */

typedef struct {
    mt_dedup_result_t dup;           /* from mt_dedup_check for this packet */
    bool in_tx_queue;                /* we still have a copy of it queued for transmission */
    bool queued_has_lower_hop_limit; /* ... and that queued copy has a lower hop_limit than rx */
    bool from_or_to_favourite;       /* from or to a favourite node (CLIENT_BASE rule) */
    bool is_lora;                    /* received over LoRa (true for everything this node hears) */
} mt_flood_dup_in_t;

/* FloodingRouter::shouldFilterReceived (broadcasts) and NextHopRouter::shouldFilterReceived (everything else, selected
 * by rx->to) after wasSeenRecently. Returns false when the packet is not a duplicate: process it normally, *actions
 * = 0. Returns true when it must not be processed again, and *actions holds the MT_DUP_* work to do. Cancel rules
 * (perhapsCancelDupe): ROUTER never cancels; ROUTER_LATE never cancels but clamps to the late window; CLIENT_BASE
 * behaves like ROUTER_LATE for a favourite's traffic and like CLIENT otherwise; every other role cancels. A packet
 * that is "repeated" (a reliable resend by the originator: hop_start > 0 and hop_start == hop_limit for broadcasts,
 * hops_away == 0 for others) is rebroadcast again instead when nothing of ours is queued. */
bool mt_flood_on_duplicate(const mt_flood_cfg_t *cfg, const mt_header_t *rx, const mt_flood_dup_in_t *in,
                           uint32_t *actions);

/* ---- delays (all in ms; `slot_ms` = mt_slot_time_ms of the active preset) ---- */

/* getCWsize(snr): Arduino map(snr, -20, 10, 3, 8) with integer arithmetic on the SNR truncated toward zero
 * (the float is converted to long before map). High SNR gives a large window. Not clamped by the firmware: for
 * SNR in the SX126x range (about -32..+32 dB) the result is 1..11. Here the SNR is first limited to -100..+100 (and NaN
 * counts as 0) and the result to 0..16 so the shifts below are defined; the firmware has undefined behaviour out
 * there. */
uint8_t mt_flood_cw_size(float snr_db);

/* getTxDelayMsec: random(0, 2^CW) * slot, CW = map(channel utilisation 0..100 %, 0, 100, 3, 8) (utilisation is
 * limited to 0..100 here). Used for packets we originate and for replies. */
uint32_t mt_flood_tx_delay_ms(uint32_t slot_ms, float channel_util_pct, uint32_t random32);

/* getTxDelayMsecWeighted: the delay before relaying a packet received at `rx_snr_db`.
 *   ROUTER (only): random(0, 2 * CW) * slot            - relays early
 *   every other role: 2 * CWmax * slot + random(0, 2^CW) * slot - waits at least 16 slots, far nodes (low SNR, small CW)
 *     go first.
 * ROUTER_LATE and CLIENT_BASE use the late formula too (shouldRebroadcastEarlyLikeRouter is ROUTER only in v2.7.26). */
uint32_t mt_flood_rebroadcast_delay_ms(mt_role_t role, uint32_t slot_ms, float rx_snr_db, uint32_t random32);

/* getTxDelayMsecWeightedWorst: 2 * CWmax * slot + 2^CW * slot, the longest the late formula can give. */
uint32_t mt_flood_worst_delay_ms(uint32_t slot_ms, float rx_snr_db);

/* The late window a queued rebroadcast is clamped to (clampToLateRebroadcastWindow): now + this. */
uint32_t mt_flood_late_window_ms(uint32_t slot_ms, float rx_snr_db);

/* getRetransmissionMsec: how long to wait for an (implicit) ACK before resending:
 *   2 * packet_airtime_ms + (2^CW + 2 * CWmax + 2^floor((CWmax + CWmin) / 2)) * slot + 4500
 * with CW from the channel utilisation as above (2^CW + 16 + 32 slots). `packet_airtime_ms` is the airtime of the
 * whole frame, header included (mt_lora_airtime_ms with the 16-byte header plus the encoded payload). */
uint32_t mt_flood_retransmission_ms(uint32_t slot_ms, uint32_t packet_airtime_ms, float channel_util_pct);

/* ---- want_ack retransmission state (PendingPacket + NextHopRouter::doRetransmissions) ---- */

typedef struct {
    bool active;
    uint8_t retx_left;     /* PendingPacket.numRetransmissions: resends still to do */
    uint32_t next_tx_ms;   /* when to look at it again */
} mt_retx_t;

typedef enum {
    MT_RETX_WAIT = 0,        /* not due yet */
    MT_RETX_RESEND,          /* transmit it again (next-hop send if next_hop is known, else flood; broadcasts flood) */
    MT_RETX_RESEND_FLOOD,    /* last retry of a non-broadcast: clear next_hop (and the stored one), transmit as flood */
    MT_RETX_GIVE_UP          /* out of retries: report MAX_RETRANSMIT, the record is finished */
} mt_retx_action_t;

/* Start tracking a packet just handed to the radio. `transmissions` is the total number of times it will be sent,
 * MT_NUM_RELIABLE_RETX (3) for a packet we originate or MT_NUM_INTERMEDIATE_RETX (2) for a relayed one (the firmware
 * stores transmissions - 1 retries). The first look is at now + wait_ms, with wait_ms from mt_flood_retransmission_ms.
 * With transmissions 3 the packet goes out at most 3 times: first send, retry at +1 wait (next hop), retry at
 * +2 waits (flood), and gives up at +3 waits. transmissions 0 is treated as 1. */
void mt_retx_start(mt_retx_t *r, uint8_t transmissions, uint32_t now_ms, uint32_t wait_ms);

/* doRetransmissions for one record. When due (wrap-safe comparison): at 0 retries left returns MT_RETX_GIVE_UP and
 * deactivates the record; otherwise returns MT_RETX_RESEND (MT_RETX_RESEND_FLOOD when this is the last retry of a
 * non-broadcast packet), uses one retry and schedules the next look at now + next_wait_ms (recompute it with
 * mt_flood_retransmission_ms, the channel load may have changed). Returns MT_RETX_WAIT when not due or inactive. */
mt_retx_action_t mt_retx_poll(mt_retx_t *r, uint32_t now_ms, bool is_broadcast, uint32_t next_wait_ms);

/* Push the next look back by `airtime_ms`: while we transmit or receive another packet we cannot hear the ACK, so the
 * firmware adds that packet's airtime to every pending record (ReliableRouter.cpp:30-34, 73-75). */
void mt_retx_defer(mt_retx_t *r, uint32_t airtime_ms);

/* stopRetransmission: an ACK (or a NAK, or the implicit ACK) arrived. */
void mt_retx_stop(mt_retx_t *r);

/* Milliseconds until the next look (0 when due or inactive); lets the caller sleep. */
uint32_t mt_retx_wait_ms(const mt_retx_t *r, uint32_t now_ms);

/* ReliableRouter::shouldFilterReceived: hearing a packet whose `from` is our own node means someone rebroadcast it
 * for us, which counts as an implicit ACK for a pending packet with that id (it still does not replace the real ACK
 * for a direct message). */
bool mt_retx_is_implicit_ack(uint32_t our_node, const mt_header_t *rx);

#ifdef __cplusplus
}
#endif
