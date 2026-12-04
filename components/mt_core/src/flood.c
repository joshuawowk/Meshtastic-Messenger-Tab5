/* Meshtastic flooding / next-hop routing decisions, contention-window delays and want_ack retransmission policy.
 * SPDX-License-Identifier: GPL-3.0-only */
#include "mt/flood.h"

#include <math.h>

#define CW_SHIFT_LIMIT 16u /* keeps 2^CW * slot far below 2^32; firmware values never exceed 11 */

/* Arduino map() on integers. */
static int32_t map_long(int32_t x, int32_t in_min, int32_t in_max, int32_t out_min, int32_t out_max)
{
    int32_t run = in_max - in_min;
    if (run == 0) return -1;
    return ((x - in_min) * (out_max - out_min)) / run + out_min;
}

static uint8_t clamp_cw(int32_t cw)
{
    if (cw < 0) return 0;
    if (cw > (int32_t)CW_SHIFT_LIMIT) return (uint8_t)CW_SHIFT_LIMIT;
    return (uint8_t)cw;
}

static int32_t float_to_long(float v, int32_t lo, int32_t hi)
{
    if (v != v) return 0; /* NaN */
    if (v < (float)lo) return lo;
    if (v > (float)hi) return hi;
    return (int32_t)v; /* truncates toward zero, like the implicit float -> long conversion */
}

/* Arduino random(0, n) on a supplied random number: 0 when n == 0. */
static uint32_t random_below(uint32_t random32, uint32_t n)
{
    return n == 0 ? 0 : random32 % n;
}

static uint32_t cw_from_util(float util_pct)
{
    return clamp_cw(map_long(float_to_long(util_pct, 0, 100), 0, 100, (int32_t)MT_CW_MIN, (int32_t)MT_CW_MAX));
}

bool mt_flood_is_rebroadcaster(const mt_flood_cfg_t *cfg)
{
    return cfg && cfg->role != MT_ROLE_CLIENT_MUTE && cfg->mode != MT_REBROADCAST_NONE;
}

static bool role_is_router_like(mt_role_t role)
{
    return role == MT_ROLE_ROUTER || role == MT_ROLE_ROUTER_LATE || role == MT_ROLE_CLIENT_BASE;
}

mt_flood_verdict_t mt_flood_decide(const mt_flood_cfg_t *cfg, const mt_header_t *rx, const mt_flood_hint_t *hint,
                                   mt_header_t *out)
{
    if (!cfg || !rx) return MT_FLOOD_SKIP_NOT_REBROADCASTER;
    const uint8_t our = mt_node_relay_byte(cfg->our_node);

    if (rx->to == cfg->our_node) return MT_FLOOD_SKIP_TO_US;
    if (rx->from == cfg->our_node) return MT_FLOOD_SKIP_FROM_US;
    if (rx->hop_limit == 0) return MT_FLOOD_SKIP_NO_HOPS;
    if (rx->id == 0) return MT_FLOOD_SKIP_NO_ID;
    if (!mt_flood_is_rebroadcaster(cfg)) return MT_FLOOD_SKIP_NOT_REBROADCASTER;
    if (rx->next_hop != MT_NO_NEXT_HOP && rx->next_hop != our) return MT_FLOOD_SKIP_NEXT_HOP_OTHER;

    if (out) {
        *out = *rx;
        /* Router::shouldDecrementHopLimit */
        bool decrement = true;
        if (mt_header_hops_away(rx) != 0 && role_is_router_like(cfg->role) && hint &&
            hint->prev_relay_is_favourite_router) {
            decrement = false;
        }
        if (decrement) out->hop_limit = (uint8_t)(rx->hop_limit - 1u);
        out->relay_node = our;
        if (rx->next_hop == MT_NO_NEXT_HOP) {
            out->next_hop = MT_NO_NEXT_HOP; /* FloodingRouter::send */
        } else {
            /* NextHopRouter::send -> getNextHop(to, relay_node = us) */
            uint8_t known = hint ? hint->known_next_hop : 0;
            out->next_hop = (known != 0 && known != our) ? known : (uint8_t)MT_NO_NEXT_HOP;
        }
    }
    return MT_FLOOD_REBROADCAST;
}

/* perhapsCancelDupe */
static uint32_t cancel_policy(const mt_flood_cfg_t *cfg, const mt_flood_dup_in_t *in)
{
    uint32_t a = 0;
    bool allows_cancel;
    if (cfg->role == MT_ROLE_ROUTER || cfg->role == MT_ROLE_ROUTER_LATE)
        allows_cancel = false;
    else if (cfg->role == MT_ROLE_CLIENT_BASE)
        allows_cancel = !in->from_or_to_favourite;
    else
        allows_cancel = true;
    if (in->is_lora && allows_cancel) a |= MT_DUP_CANCEL_QUEUED;
    if (cfg->role == MT_ROLE_ROUTER_LATE || (cfg->role == MT_ROLE_CLIENT_BASE && in->from_or_to_favourite))
        a |= MT_DUP_CLAMP_LATE;
    return a;
}

bool mt_flood_on_duplicate(const mt_flood_cfg_t *cfg, const mt_header_t *rx, const mt_flood_dup_in_t *in,
                           uint32_t *actions)
{
    if (actions) *actions = 0;
    if (!cfg || !rx || !in || !actions) return false;

    /* perhapsHandleUpgradedPacket */
    if (in->dup.was_upgraded && mt_flood_is_rebroadcaster(cfg) && rx->hop_limit > 0 && in->queued_has_lower_hop_limit) {
        *actions = MT_DUP_REPLACE_QUEUED | MT_DUP_REBROADCAST_AGAIN;
        return true;
    }
    if (!in->dup.seen) return false;

    if (mt_is_broadcast(rx->to)) {
        /* FloodingRouter::shouldFilterReceived */
        bool repeated = rx->hop_start > 0 && rx->hop_start == rx->hop_limit;
        if (repeated) {
            if (!in->in_tx_queue) *actions |= MT_DUP_REBROADCAST_AGAIN;
        } else {
            *actions |= cancel_policy(cfg, in);
        }
        return true;
    }

    /* NextHopRouter::shouldFilterReceived */
    if (in->is_lora) *actions |= MT_DUP_STOP_RETX;
    if (in->dup.was_fallback) {
        if (!in->in_tx_queue) *actions |= MT_DUP_REBROADCAST_AGAIN;
    } else if (mt_header_hops_away(rx) == 0) {
        if (!in->in_tx_queue) {
            *actions |= MT_DUP_REBROADCAST_AGAIN;
            if (rx->to == cfg->our_node && rx->want_ack) *actions |= MT_DUP_ACK_IF_NOT_REBROADCAST;
        }
    } else if (!in->dup.we_were_next_hop) {
        *actions |= cancel_policy(cfg, in);
    }
    return true;
}

uint8_t mt_flood_cw_size(float snr_db)
{
    int32_t snr = float_to_long(snr_db, -100, 100);
    return clamp_cw(map_long(snr, MT_SNR_MIN, MT_SNR_MAX, (int32_t)MT_CW_MIN, (int32_t)MT_CW_MAX));
}

uint32_t mt_flood_tx_delay_ms(uint32_t slot_ms, float channel_util_pct, uint32_t random32)
{
    uint32_t cw = cw_from_util(channel_util_pct);
    return random_below(random32, 1u << cw) * slot_ms;
}

uint32_t mt_flood_rebroadcast_delay_ms(mt_role_t role, uint32_t slot_ms, float rx_snr_db, uint32_t random32)
{
    uint32_t cw = mt_flood_cw_size(rx_snr_db);
    if (role == MT_ROLE_ROUTER) return random_below(random32, 2u * cw) * slot_ms;
    return 2u * MT_CW_MAX * slot_ms + random_below(random32, 1u << cw) * slot_ms;
}

uint32_t mt_flood_worst_delay_ms(uint32_t slot_ms, float rx_snr_db)
{
    uint32_t cw = mt_flood_cw_size(rx_snr_db);
    return 2u * MT_CW_MAX * slot_ms + (1u << cw) * slot_ms;
}

uint32_t mt_flood_late_window_ms(uint32_t slot_ms, float rx_snr_db)
{
    return mt_flood_worst_delay_ms(slot_ms, rx_snr_db);
}

uint32_t mt_flood_retransmission_ms(uint32_t slot_ms, uint32_t packet_airtime_ms, float channel_util_pct)
{
    uint32_t cw = cw_from_util(channel_util_pct);
    uint32_t mid = (MT_CW_MAX + MT_CW_MIN) / 2u; /* int((CWmax + CWmin) / 2) = 5 */
    return 2u * packet_airtime_ms + ((1u << cw) + 2u * MT_CW_MAX + (1u << mid)) * slot_ms + MT_PROCESSING_TIME_MS;
}

void mt_retx_start(mt_retx_t *r, uint8_t transmissions, uint32_t now_ms, uint32_t wait_ms)
{
    if (!r) return;
    if (transmissions == 0) transmissions = 1;
    r->active = true;
    r->retx_left = (uint8_t)(transmissions - 1u);
    r->next_tx_ms = now_ms + wait_ms;
}

static bool retx_due(const mt_retx_t *r, uint32_t now_ms)
{
    return (int32_t)(now_ms - r->next_tx_ms) >= 0;
}

mt_retx_action_t mt_retx_poll(mt_retx_t *r, uint32_t now_ms, bool is_broadcast, uint32_t next_wait_ms)
{
    if (!r || !r->active || !retx_due(r, now_ms)) return MT_RETX_WAIT;
    if (r->retx_left == 0) {
        r->active = false;
        return MT_RETX_GIVE_UP;
    }
    mt_retx_action_t a = MT_RETX_RESEND;
    if (!is_broadcast && r->retx_left == 1) a = MT_RETX_RESEND_FLOOD;
    r->retx_left--;
    r->next_tx_ms = now_ms + next_wait_ms;
    return a;
}

void mt_retx_defer(mt_retx_t *r, uint32_t airtime_ms)
{
    if (r && r->active) r->next_tx_ms += airtime_ms;
}

void mt_retx_stop(mt_retx_t *r)
{
    if (r) r->active = false;
}

uint32_t mt_retx_wait_ms(const mt_retx_t *r, uint32_t now_ms)
{
    if (!r || !r->active || retx_due(r, now_ms)) return 0;
    return r->next_tx_ms - now_ms;
}

bool mt_retx_is_implicit_ack(uint32_t our_node, const mt_header_t *rx)
{
    return rx && rx->from == our_node;
}
