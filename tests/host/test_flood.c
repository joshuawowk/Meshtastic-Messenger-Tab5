/* Host tests for mt/flood.h: rebroadcast decision table, duplicate handling, delay bounds, retransmission policy.
 * Expected delays are worked out by hand from the firmware formulas at LongFast (slot time 28 ms).
 * SPDX-License-Identifier: GPL-3.0-only */
#include "mt/flood.h"
#include "test_util.h"

#define OUR_NODE 0x11223344u
#define OUR_BYTE 0x44
#define SLOT 28u /* LongFast: mt_slot_time_ms(250000, 11) */

static mt_header_t rxh(uint32_t to, uint32_t from, uint32_t id, uint8_t hop_limit, uint8_t hop_start, uint8_t next_hop,
                       uint8_t relay)
{
    mt_header_t h;
    memset(&h, 0, sizeof h);
    h.to = to;
    h.from = from;
    h.id = id;
    h.hop_limit = hop_limit;
    h.hop_start = hop_start;
    h.next_hop = next_hop;
    h.relay_node = relay;
    h.channel = 0x08;
    h.want_ack = true;
    return h;
}

static mt_flood_cfg_t cfg(mt_role_t role, mt_rebroadcast_mode_t mode)
{
    mt_flood_cfg_t c = {OUR_NODE, role, mode};
    return c;
}

static void test_decision_table(void)
{
    mt_flood_cfg_t client = cfg(MT_ROLE_CLIENT, MT_REBROADCAST_ALL);
    mt_header_t out;
    mt_header_t bc = rxh(MT_BROADCAST, 0x100, 7, 2, 3, 0, 0x10);

    /* plain broadcast: hop_limit - 1, relay = us, everything else unchanged */
    memset(&out, 0xAA, sizeof out);
    CHECK_EQ_INT(mt_flood_decide(&client, &bc, NULL, &out), MT_FLOOD_REBROADCAST);
    CHECK_EQ_INT(out.hop_limit, 1);
    CHECK_EQ_INT(out.hop_start, 3);
    CHECK_EQ_INT(out.relay_node, OUR_BYTE);
    CHECK_EQ_INT(out.next_hop, 0);
    CHECK_EQ_INT(out.to, MT_BROADCAST);
    CHECK_EQ_INT(out.from, 0x100);
    CHECK_EQ_INT(out.id, 7);
    CHECK_EQ_INT(out.channel, 0x08);
    CHECK(out.want_ack);
    /* out may be NULL */
    CHECK_EQ_INT(mt_flood_decide(&client, &bc, NULL, NULL), MT_FLOOD_REBROADCAST);
    /* hop_limit 7 (max) and 1 */
    mt_header_t h7 = rxh(MT_BROADCAST, 0x100, 7, 7, 7, 0, 0x10);
    CHECK_EQ_INT(mt_flood_decide(&client, &h7, NULL, &out), MT_FLOOD_REBROADCAST);
    CHECK_EQ_INT(out.hop_limit, 6);
    mt_header_t h1 = rxh(MT_BROADCAST, 0x100, 7, 1, 3, 0, 0x10);
    CHECK_EQ_INT(mt_flood_decide(&client, &h1, NULL, &out), MT_FLOOD_REBROADCAST);
    CHECK_EQ_INT(out.hop_limit, 0);

    /* skips */
    mt_header_t to_us = rxh(OUR_NODE, 0x100, 7, 2, 3, 0, 0x10);
    CHECK_EQ_INT(mt_flood_decide(&client, &to_us, NULL, &out), MT_FLOOD_SKIP_TO_US);
    mt_header_t from_us = rxh(MT_BROADCAST, OUR_NODE, 7, 2, 3, 0, 0x10);
    CHECK_EQ_INT(mt_flood_decide(&client, &from_us, NULL, &out), MT_FLOOD_SKIP_FROM_US);
    mt_header_t no_hops = rxh(MT_BROADCAST, 0x100, 7, 0, 3, 0, 0x10);
    CHECK_EQ_INT(mt_flood_decide(&client, &no_hops, NULL, &out), MT_FLOOD_SKIP_NO_HOPS);
    mt_header_t no_id = rxh(MT_BROADCAST, 0x100, 0, 2, 3, 0, 0x10);
    CHECK_EQ_INT(mt_flood_decide(&client, &no_id, NULL, &out), MT_FLOOD_SKIP_NO_ID);
    /* a DM to someone else is relayed (to is neither us nor broadcast) */
    mt_header_t dm = rxh(0x200, 0x100, 8, 2, 3, 0, 0x10);
    CHECK_EQ_INT(mt_flood_decide(&client, &dm, NULL, &out), MT_FLOOD_REBROADCAST);
    CHECK_EQ_INT(out.next_hop, 0);

    /* next_hop addressing */
    mt_header_t nh_us = rxh(0x200, 0x100, 9, 2, 3, OUR_BYTE, 0x10);
    CHECK_EQ_INT(mt_flood_decide(&client, &nh_us, NULL, &out), MT_FLOOD_REBROADCAST);
    CHECK_EQ_INT(out.next_hop, 0);       /* we know nothing about the destination: flood */
    CHECK_EQ_INT(out.relay_node, OUR_BYTE);
    mt_flood_hint_t hint = {false, 0x77};
    CHECK_EQ_INT(mt_flood_decide(&client, &nh_us, &hint, &out), MT_FLOOD_REBROADCAST);
    CHECK_EQ_INT(out.next_hop, 0x77);    /* re-resolved from our node database */
    hint.known_next_hop = OUR_BYTE;      /* never name ourselves */
    CHECK_EQ_INT(mt_flood_decide(&client, &nh_us, &hint, &out), MT_FLOOD_REBROADCAST);
    CHECK_EQ_INT(out.next_hop, 0);
    /* a flood (next_hop 0) stays a flood even if the database knows a next hop */
    hint.known_next_hop = 0x77;
    CHECK_EQ_INT(mt_flood_decide(&client, &dm, &hint, &out), MT_FLOOD_REBROADCAST);
    CHECK_EQ_INT(out.next_hop, 0);
    /* asked of somebody else */
    mt_header_t nh_other = rxh(0x200, 0x100, 9, 2, 3, 0x55, 0x10);
    CHECK_EQ_INT(mt_flood_decide(&client, &nh_other, NULL, &out), MT_FLOOD_SKIP_NEXT_HOP_OTHER);
}

static void test_roles_and_modes(void)
{
    mt_header_t out;
    mt_header_t bc = rxh(MT_BROADCAST, 0x100, 7, 2, 3, 0, 0x10);
    static const struct { mt_role_t role; bool relays; } roles[] = {
        {MT_ROLE_CLIENT, true},   {MT_ROLE_CLIENT_MUTE, false}, {MT_ROLE_ROUTER, true},    {MT_ROLE_ROUTER_CLIENT, true},
        {MT_ROLE_REPEATER, true}, {MT_ROLE_TRACKER, true},      {MT_ROLE_SENSOR, true},    {MT_ROLE_TAK, true},
        {MT_ROLE_CLIENT_HIDDEN, true}, {MT_ROLE_LOST_AND_FOUND, true}, {MT_ROLE_TAK_TRACKER, true},
        {MT_ROLE_ROUTER_LATE, true}, {MT_ROLE_CLIENT_BASE, true}};
    for (size_t i = 0; i < sizeof roles / sizeof roles[0]; i++) {
        mt_flood_cfg_t c = cfg(roles[i].role, MT_REBROADCAST_ALL);
        CHECK_EQ_INT(mt_flood_is_rebroadcaster(&c), roles[i].relays);
        CHECK_EQ_INT(mt_flood_decide(&c, &bc, NULL, &out), roles[i].relays ? MT_FLOOD_REBROADCAST : MT_FLOOD_SKIP_NOT_REBROADCASTER);
    }
    /* mode NONE stops every role; the other modes are not filtered at this layer */
    for (size_t i = 0; i < sizeof roles / sizeof roles[0]; i++) {
        mt_flood_cfg_t c = cfg(roles[i].role, MT_REBROADCAST_NONE);
        CHECK_EQ_INT(mt_flood_decide(&c, &bc, NULL, &out), MT_FLOOD_SKIP_NOT_REBROADCASTER);
    }
    for (int m = 0; m <= 5; m++) {
        if (m == MT_REBROADCAST_NONE) continue;
        mt_flood_cfg_t c = cfg(MT_ROLE_CLIENT, (mt_rebroadcast_mode_t)m);
        CHECK_EQ_INT(mt_flood_decide(&c, &bc, NULL, &out), MT_FLOOD_REBROADCAST);
    }
    /* enum numbers */
    CHECK_EQ_INT(MT_ROLE_CLIENT_MUTE, 1);
    CHECK_EQ_INT(MT_ROLE_ROUTER, 2);
    CHECK_EQ_INT(MT_ROLE_REPEATER, 4);
    CHECK_EQ_INT(MT_ROLE_TRACKER, 5);
    CHECK_EQ_INT(MT_ROLE_SENSOR, 6);
    CHECK_EQ_INT(MT_ROLE_ROUTER_LATE, 11);
    CHECK_EQ_INT(MT_ROLE_CLIENT_BASE, 12);
    CHECK_EQ_INT(MT_REBROADCAST_NONE, 4);
    /* the check order of the firmware: to-us wins over everything else */
    mt_flood_cfg_t mute = cfg(MT_ROLE_CLIENT_MUTE, MT_REBROADCAST_ALL);
    mt_header_t to_us = rxh(OUR_NODE, 0x100, 7, 0, 3, 0x55, 0x10);
    CHECK_EQ_INT(mt_flood_decide(&mute, &to_us, NULL, &out), MT_FLOOD_SKIP_TO_US);
}

static void test_hop_decrement_for_favourite_routers(void)
{
    mt_header_t out;
    mt_flood_hint_t fav = {true, 0};
    /* 1 hop already used (hop_start 3, hop_limit 2): a router relaying a favourite router's packet keeps hop_limit */
    mt_header_t second = rxh(MT_BROADCAST, 0x100, 7, 2, 3, 0, 0x10);
    static const mt_role_t routers[] = {MT_ROLE_ROUTER, MT_ROLE_ROUTER_LATE, MT_ROLE_CLIENT_BASE};
    for (size_t i = 0; i < 3; i++) {
        mt_flood_cfg_t c = cfg(routers[i], MT_REBROADCAST_ALL);
        CHECK_EQ_INT(mt_flood_decide(&c, &second, &fav, &out), MT_FLOOD_REBROADCAST);
        CHECK_EQ_INT(out.hop_limit, 2);
        CHECK_EQ_INT(out.relay_node, OUR_BYTE);
        CHECK_EQ_INT(mt_flood_decide(&c, &second, NULL, &out), MT_FLOOD_REBROADCAST);
        CHECK_EQ_INT(out.hop_limit, 1);
    }
    /* the first hop (hop_start == hop_limit) always decrements */
    mt_header_t first = rxh(MT_BROADCAST, 0x100, 7, 3, 3, 0, 0x10);
    mt_flood_cfg_t router = cfg(MT_ROLE_ROUTER, MT_REBROADCAST_ALL);
    CHECK_EQ_INT(mt_flood_decide(&router, &first, &fav, &out), MT_FLOOD_REBROADCAST);
    CHECK_EQ_INT(out.hop_limit, 2);
    /* a client always decrements */
    mt_flood_cfg_t client = cfg(MT_ROLE_CLIENT, MT_REBROADCAST_ALL);
    CHECK_EQ_INT(mt_flood_decide(&client, &second, &fav, &out), MT_FLOOD_REBROADCAST);
    CHECK_EQ_INT(out.hop_limit, 1);
    /* an unknown hop count (hop_start 0) is not "first hop": the router rule applies */
    mt_header_t legacy = rxh(MT_BROADCAST, 0x100, 7, 2, 0, 0, 0);
    CHECK_EQ_INT(mt_flood_decide(&router, &legacy, &fav, &out), MT_FLOOD_REBROADCAST);
    CHECK_EQ_INT(out.hop_limit, 2);
}

static void test_cw_size(void)
{
    /* Arduino map(snr, -20, 10, 3, 8), integer arithmetic, SNR truncated toward zero */
    CHECK_EQ_INT(mt_flood_cw_size(-20.0f), 3);
    CHECK_EQ_INT(mt_flood_cw_size(0.0f), 6);
    CHECK_EQ_INT(mt_flood_cw_size(10.0f), 8);
    CHECK_EQ_INT(mt_flood_cw_size(-10.0f), 4);   /* 10*5/30 = 1 -> 4 */
    CHECK_EQ_INT(mt_flood_cw_size(5.0f), 7);     /* 25*5/30 = 4 -> 7 */
    CHECK_EQ_INT(mt_flood_cw_size(9.9f), 7);     /* truncated to 9: 29*5/30 = 4 -> 7 */
    CHECK_EQ_INT(mt_flood_cw_size(-0.5f), 6);    /* truncated to 0 */
    CHECK_EQ_INT(mt_flood_cw_size(-25.0f), 3);   /* -25/30 truncates to 0 */
    CHECK_EQ_INT(mt_flood_cw_size(-32.0f), 1);   /* -12*5/30 = -2 -> 1 */
    CHECK_EQ_INT(mt_flood_cw_size(15.0f), 8);    /* 35*5/30 = 5 -> 8 */
    CHECK_EQ_INT(mt_flood_cw_size(31.0f), 11);   /* 51*5/30 = 8 -> 11: the firmware does not clamp */
    CHECK(mt_flood_cw_size(1e30f) <= 16);        /* out-of-range input is bounded here */
    CHECK(mt_flood_cw_size(-1e30f) <= 16);
    CHECK_EQ_INT(mt_flood_cw_size(0.0f / 0.0f * 0.0f), 6); /* NaN counts as 0 dB */
    /* monotonic */
    uint8_t prev = 0;
    for (int s = -32; s <= 31; s++) {
        uint8_t cw = mt_flood_cw_size((float)s);
        CHECK(cw >= prev);
        prev = cw;
    }
}

static void test_rebroadcast_delays(void)
{
    /* Client at LongFast. SNR -20: CW 3 -> 448 + (0..7) * 28 = 448..644 ms.
     * SNR 0: CW 6 -> 448 + (0..63) * 28 = 448..2212.  SNR +10: CW 8 -> 448 + (0..255) * 28 = 448..7588. */
    static const struct { float snr; uint32_t lo, hi; uint32_t worst; } t[] = {
        {-20.0f, 448, 644, 672}, {0.0f, 448, 2212, 2240}, {10.0f, 448, 7588, 7616}};
    for (int i = 0; i < 3; i++) {
        uint32_t lo = 0xFFFFFFFFu, hi = 0;
        for (uint32_t r = 0; r < 4096; r++) {
            uint32_t d = mt_flood_rebroadcast_delay_ms(MT_ROLE_CLIENT, SLOT, t[i].snr, r);
            if (d < lo) lo = d;
            if (d > hi) hi = d;
            CHECK((d - 448) % SLOT == 0);
        }
        CHECK_EQ_INT(lo, t[i].lo);
        CHECK_EQ_INT(hi, t[i].hi);
        CHECK_EQ_INT(mt_flood_worst_delay_ms(SLOT, t[i].snr), t[i].worst);
        CHECK_EQ_INT(mt_flood_late_window_ms(SLOT, t[i].snr), t[i].worst);
    }
    /* exact values from a given random number: 2 * 8 * 28 = 448, + (r % 2^CW) * 28 */
    CHECK_EQ_INT(mt_flood_rebroadcast_delay_ms(MT_ROLE_CLIENT, SLOT, -20.0f, 0), 448);
    CHECK_EQ_INT(mt_flood_rebroadcast_delay_ms(MT_ROLE_CLIENT, SLOT, -20.0f, 5), 448 + 5 * 28);
    CHECK_EQ_INT(mt_flood_rebroadcast_delay_ms(MT_ROLE_CLIENT, SLOT, -20.0f, 13), 448 + 5 * 28); /* 13 % 8 = 5 */
    CHECK_EQ_INT(mt_flood_rebroadcast_delay_ms(MT_ROLE_CLIENT, SLOT, 0.0f, 100), 448 + 36 * 28);   /* 100 % 64 */
    CHECK_EQ_INT(mt_flood_rebroadcast_delay_ms(MT_ROLE_CLIENT, SLOT, 10.0f, 1000), 448 + 232 * 28); /* 1000 % 256 */
    /* far nodes (low SNR) have the smaller window, so they relay first on average */
    CHECK(mt_flood_worst_delay_ms(SLOT, -20.0f) < mt_flood_worst_delay_ms(SLOT, 10.0f));

    /* Router: random(0, 2 * CW) * slot, no 16-slot offset: SNR -20 -> 0..5 slots, 0 -> 0..11, +10 -> 0..15 */
    static const struct { float snr; uint32_t max_slots; } rt[] = {{-20.0f, 5}, {0.0f, 11}, {10.0f, 15}};
    for (int i = 0; i < 3; i++) {
        uint32_t hi = 0, lo = 0xFFFFFFFFu;
        for (uint32_t r = 0; r < 1000; r++) {
            uint32_t d = mt_flood_rebroadcast_delay_ms(MT_ROLE_ROUTER, SLOT, rt[i].snr, r);
            if (d > hi) hi = d;
            if (d < lo) lo = d;
        }
        CHECK_EQ_INT(lo, 0);
        CHECK_EQ_INT(hi, rt[i].max_slots * SLOT);
    }
    CHECK_EQ_INT(mt_flood_rebroadcast_delay_ms(MT_ROLE_ROUTER, SLOT, 0.0f, 7), 7 * 28);
    CHECK_EQ_INT(mt_flood_rebroadcast_delay_ms(MT_ROLE_ROUTER, SLOT, 0.0f, 13), 1 * 28); /* 13 % 12 */
    /* router vs client: the router's longest delay is shorter than the client's shortest */
    CHECK(mt_flood_rebroadcast_delay_ms(MT_ROLE_ROUTER, SLOT, 10.0f, 15) < mt_flood_rebroadcast_delay_ms(MT_ROLE_CLIENT, SLOT, -20.0f, 0));
    /* every other role uses the client formula (ROUTER_LATE and CLIENT_BASE are not "early" in v2.7.26) */
    static const mt_role_t late[] = {MT_ROLE_ROUTER_LATE, MT_ROLE_CLIENT_BASE, MT_ROLE_REPEATER, MT_ROLE_CLIENT_MUTE,
                                     MT_ROLE_TRACKER, MT_ROLE_SENSOR};
    for (size_t i = 0; i < sizeof late / sizeof late[0]; i++)
        CHECK_EQ_INT(mt_flood_rebroadcast_delay_ms(late[i], SLOT, 0.0f, 9), 448 + 9 * 28);
    /* a slot time of another preset scales linearly: LongSlow 89 ms */
    CHECK_EQ_INT(mt_flood_rebroadcast_delay_ms(MT_ROLE_CLIENT, 89, 0.0f, 0), 16 * 89);
}

static void test_own_tx_delay(void)
{
    /* CW = map(util, 0, 100, 3, 8): util 0 -> 3, 25 -> 4 (125/100 = 1), 50 -> 5, 75 -> 6 (375/100 = 3), 100 -> 8 */
    static const struct { float util; uint32_t slots; } t[] = {{0.0f, 8}, {25.0f, 16}, {50.0f, 32}, {75.0f, 64}, {100.0f, 256}};
    for (int i = 0; i < 5; i++) {
        uint32_t hi = 0, lo = 0xFFFFFFFFu;
        for (uint32_t r = 0; r < 2048; r++) {
            uint32_t d = mt_flood_tx_delay_ms(SLOT, t[i].util, r);
            if (d > hi) hi = d;
            if (d < lo) lo = d;
        }
        CHECK_EQ_INT(lo, 0);
        CHECK_EQ_INT(hi, (t[i].slots - 1) * SLOT);
    }
    CHECK_EQ_INT(mt_flood_tx_delay_ms(SLOT, 0.0f, 10), 2 * 28); /* 10 % 8 */
    CHECK_EQ_INT(mt_flood_tx_delay_ms(SLOT, 12.5f, 9), 1 * 28); /* 12 -> 60/100 = 0 -> CW 3: 9 % 8 */
    /* utilisation outside 0..100 is limited */
    CHECK_EQ_INT(mt_flood_tx_delay_ms(SLOT, 250.0f, 255), 255 * 28);
    CHECK_EQ_INT(mt_flood_tx_delay_ms(SLOT, -5.0f, 9), 1 * 28);
}

static void test_retransmission_time(void)
{
    /* airtime of a 32-byte frame at LongFast is 477 ms.
     * util 0:   2 * 477 + (2^3 + 16 + 32) * 28 + 4500 = 954 + 1568 + 4500 = 7022
     * util 100: 2 * 477 + (2^8 + 16 + 32) * 28 + 4500 = 954 + 8512 + 4500 = 13966 */
    CHECK_EQ_INT(mt_flood_retransmission_ms(SLOT, 477, 0.0f), 7022);
    CHECK_EQ_INT(mt_flood_retransmission_ms(SLOT, 477, 100.0f), 13966);
    CHECK_EQ_INT(mt_flood_retransmission_ms(SLOT, 477, 50.0f), 954 + (32 + 48) * 28 + 4500);
    CHECK_EQ_INT(MT_PROCESSING_TIME_MS, 4500);
    CHECK_EQ_INT(MT_NUM_RELIABLE_RETX, 3);
    CHECK_EQ_INT(MT_NUM_INTERMEDIATE_RETX, 2);
    CHECK_EQ_INT(MT_CW_MIN, 3);
    CHECK_EQ_INT(MT_CW_MAX, 8);
}

static void test_retx_policy(void)
{
    mt_retx_t r;
    /* a DM we originate: sent once now (t = 1000), then up to two resends, the last as a flood, then give up */
    mt_retx_start(&r, MT_NUM_RELIABLE_RETX, 1000, 7000);
    CHECK_EQ_INT(r.retx_left, 2);
    CHECK_EQ_INT(mt_retx_wait_ms(&r, 1000), 7000);
    CHECK_EQ_INT(mt_retx_poll(&r, 7999, false, 7000), MT_RETX_WAIT);
    CHECK_EQ_INT(mt_retx_poll(&r, 8000, false, 7100), MT_RETX_RESEND);      /* transmission 2 */
    CHECK_EQ_INT(mt_retx_wait_ms(&r, 8000), 7100);
    CHECK_EQ_INT(mt_retx_poll(&r, 15099, false, 7000), MT_RETX_WAIT);
    CHECK_EQ_INT(mt_retx_poll(&r, 15100, false, 7200), MT_RETX_RESEND_FLOOD); /* transmission 3, fallback to flooding */
    CHECK_EQ_INT(mt_retx_poll(&r, 22299, false, 7000), MT_RETX_WAIT);
    CHECK_EQ_INT(mt_retx_poll(&r, 22300, false, 7000), MT_RETX_GIVE_UP);
    CHECK(!r.active);
    CHECK_EQ_INT(mt_retx_poll(&r, 99999, false, 7000), MT_RETX_WAIT);

    /* a broadcast never uses the flood-fallback code: all resends are plain */
    mt_retx_start(&r, MT_NUM_RELIABLE_RETX, 0, 100);
    CHECK_EQ_INT(mt_retx_poll(&r, 100, true, 100), MT_RETX_RESEND);
    CHECK_EQ_INT(mt_retx_poll(&r, 200, true, 100), MT_RETX_RESEND);
    CHECK_EQ_INT(mt_retx_poll(&r, 300, true, 100), MT_RETX_GIVE_UP);

    /* count the transmissions over a whole run: 1 + 2 */
    mt_retx_start(&r, MT_NUM_RELIABLE_RETX, 0, 10);
    int sends = 1;
    for (uint32_t t = 0; t < 1000 && r.active; t++) {
        mt_retx_action_t a = mt_retx_poll(&r, t, false, 10);
        if (a == MT_RETX_RESEND || a == MT_RETX_RESEND_FLOOD) sends++;
    }
    CHECK_EQ_INT(sends, 3);

    /* an intermediate relay: 2 transmissions, the single resend is the flood fallback */
    mt_retx_start(&r, MT_NUM_INTERMEDIATE_RETX, 0, 50);
    CHECK_EQ_INT(r.retx_left, 1);
    CHECK_EQ_INT(mt_retx_poll(&r, 50, false, 50), MT_RETX_RESEND_FLOOD);
    CHECK_EQ_INT(mt_retx_poll(&r, 100, false, 50), MT_RETX_GIVE_UP);
    /* 0 transmissions behaves as 1 */
    mt_retx_start(&r, 0, 0, 50);
    CHECK_EQ_INT(mt_retx_poll(&r, 50, false, 50), MT_RETX_GIVE_UP);

    /* an ACK stops it */
    mt_retx_start(&r, MT_NUM_RELIABLE_RETX, 0, 100);
    mt_retx_stop(&r);
    CHECK_EQ_INT(mt_retx_poll(&r, 1000, false, 100), MT_RETX_WAIT);
    CHECK_EQ_INT(mt_retx_wait_ms(&r, 1000), 0);

    /* deferral: another packet's airtime pushes the look back */
    mt_retx_start(&r, MT_NUM_RELIABLE_RETX, 0, 1000);
    mt_retx_defer(&r, 477);
    CHECK_EQ_INT(mt_retx_poll(&r, 1000, false, 1000), MT_RETX_WAIT);
    CHECK_EQ_INT(mt_retx_poll(&r, 1477, false, 1000), MT_RETX_RESEND);

    /* wrap of the millisecond clock: started 100 ms before the wrap, wait 300 */
    mt_retx_start(&r, MT_NUM_RELIABLE_RETX, 0xFFFFFF9Cu, 300);
    CHECK_EQ_INT(r.next_tx_ms, 200);
    CHECK_EQ_INT(mt_retx_wait_ms(&r, 0xFFFFFF9Cu), 300);
    CHECK_EQ_INT(mt_retx_poll(&r, 0xFFFFFFFFu, false, 300), MT_RETX_WAIT);
    CHECK_EQ_INT(mt_retx_poll(&r, 199, false, 300), MT_RETX_WAIT);
    CHECK_EQ_INT(mt_retx_poll(&r, 200, false, 300), MT_RETX_RESEND);

    /* implicit ACK: hearing our own packet come back */
    mt_header_t mine = rxh(0x200, OUR_NODE, 5, 2, 3, 0, 0x10);
    mt_header_t theirs = rxh(0x200, 0x100, 5, 2, 3, 0, 0x10);
    CHECK(mt_retx_is_implicit_ack(OUR_NODE, &mine));
    CHECK(!mt_retx_is_implicit_ack(OUR_NODE, &theirs));
    CHECK(!mt_retx_is_implicit_ack(OUR_NODE, NULL));
}

static mt_flood_dup_in_t dupin(bool seen, bool in_queue)
{
    mt_flood_dup_in_t in;
    memset(&in, 0, sizeof in);
    in.dup.seen = seen;
    in.in_tx_queue = in_queue;
    in.is_lora = true;
    return in;
}

static void test_duplicates(void)
{
    uint32_t act;
    mt_header_t bc = rxh(MT_BROADCAST, 0x100, 7, 2, 3, 0, 0x10); /* relayed copy of a broadcast */
    mt_header_t bc_rep = rxh(MT_BROADCAST, 0x100, 7, 3, 3, 0, 0x10); /* hop_start == hop_limit: originator resending */
    mt_flood_cfg_t client = cfg(MT_ROLE_CLIENT, MT_REBROADCAST_ALL);

    /* not a duplicate */
    mt_flood_dup_in_t in = dupin(false, false);
    CHECK(!mt_flood_on_duplicate(&client, &bc, &in, &act));
    CHECK_EQ_INT(act, 0);

    /* broadcast duplicate: client cancels its queued rebroadcast */
    in = dupin(true, true);
    CHECK(mt_flood_on_duplicate(&client, &bc, &in, &act));
    CHECK_EQ_INT(act, MT_DUP_CANCEL_QUEUED);
    /* not from LoRa (e.g. an MQTT copy): no cancel */
    in.is_lora = false;
    CHECK(mt_flood_on_duplicate(&client, &bc, &in, &act));
    CHECK_EQ_INT(act, 0);
    /* roles */
    in = dupin(true, true);
    mt_flood_cfg_t router = cfg(MT_ROLE_ROUTER, MT_REBROADCAST_ALL);
    CHECK(mt_flood_on_duplicate(&router, &bc, &in, &act));
    CHECK_EQ_INT(act, 0); /* ROUTER never cancels */
    mt_flood_cfg_t late = cfg(MT_ROLE_ROUTER_LATE, MT_REBROADCAST_ALL);
    CHECK(mt_flood_on_duplicate(&late, &bc, &in, &act));
    CHECK_EQ_INT(act, MT_DUP_CLAMP_LATE); /* never cancels, moves to the late window */
    mt_flood_cfg_t base = cfg(MT_ROLE_CLIENT_BASE, MT_REBROADCAST_ALL);
    CHECK(mt_flood_on_duplicate(&base, &bc, &in, &act));
    CHECK_EQ_INT(act, MT_DUP_CANCEL_QUEUED);
    in.from_or_to_favourite = true;
    CHECK(mt_flood_on_duplicate(&base, &bc, &in, &act));
    CHECK_EQ_INT(act, MT_DUP_CLAMP_LATE);
    mt_flood_cfg_t repeater = cfg(MT_ROLE_REPEATER, MT_REBROADCAST_ALL);
    in = dupin(true, true);
    CHECK(mt_flood_on_duplicate(&repeater, &bc, &in, &act));
    CHECK_EQ_INT(act, MT_DUP_CANCEL_QUEUED);

    /* repeated reliable broadcast: relay it again when nothing of ours is queued, else leave the queue alone */
    in = dupin(true, false);
    CHECK(mt_flood_on_duplicate(&client, &bc_rep, &in, &act));
    CHECK_EQ_INT(act, MT_DUP_REBROADCAST_AGAIN);
    in = dupin(true, true);
    CHECK(mt_flood_on_duplicate(&client, &bc_rep, &in, &act));
    CHECK_EQ_INT(act, 0);
    /* hop_start 0 is never "repeated" */
    mt_header_t legacy = rxh(MT_BROADCAST, 0x100, 7, 0, 0, 0, 0);
    in = dupin(true, false);
    CHECK(mt_flood_on_duplicate(&client, &legacy, &in, &act));
    CHECK_EQ_INT(act, MT_DUP_CANCEL_QUEUED);

    /* upgrade: a better copy replaces the queued one, even though it is "seen" */
    in = dupin(true, true);
    in.dup.was_upgraded = true;
    in.queued_has_lower_hop_limit = true;
    CHECK(mt_flood_on_duplicate(&client, &bc, &in, &act));
    CHECK_EQ_INT(act, MT_DUP_REPLACE_QUEUED | MT_DUP_REBROADCAST_AGAIN);
    mt_flood_cfg_t mute = cfg(MT_ROLE_CLIENT_MUTE, MT_REBROADCAST_ALL);
    CHECK(mt_flood_on_duplicate(&mute, &bc, &in, &act));
    CHECK_EQ_INT(act, MT_DUP_CANCEL_QUEUED); /* not a rebroadcaster: ordinary duplicate handling */
    in.queued_has_lower_hop_limit = false;
    CHECK(mt_flood_on_duplicate(&client, &bc, &in, &act));
    CHECK_EQ_INT(act, MT_DUP_CANCEL_QUEUED);

    /* direct message path (NextHopRouter): the packet coming back stops our retransmission */
    mt_header_t dm = rxh(0x200, 0x100, 8, 1, 3, 0, 0x10); /* 2 hops used */
    in = dupin(true, true);
    CHECK(mt_flood_on_duplicate(&client, &dm, &in, &act));
    CHECK_EQ_INT(act, MT_DUP_STOP_RETX | MT_DUP_CANCEL_QUEUED);
    /* but not cancelled when we were the named next hop */
    in.dup.we_were_next_hop = true;
    CHECK(mt_flood_on_duplicate(&client, &dm, &in, &act));
    CHECK_EQ_INT(act, MT_DUP_STOP_RETX);
    /* direct from the originator again (hops_away 0), nothing queued: relay again; ACK again if it is for us */
    mt_header_t dm0 = rxh(0x200, 0x100, 8, 3, 3, 0, 0x10);
    in = dupin(true, false);
    CHECK(mt_flood_on_duplicate(&client, &dm0, &in, &act));
    CHECK_EQ_INT(act, MT_DUP_STOP_RETX | MT_DUP_REBROADCAST_AGAIN | 0);
    mt_header_t dm0_us = rxh(OUR_NODE, 0x100, 8, 3, 3, 0, 0x10);
    CHECK(mt_flood_on_duplicate(&client, &dm0_us, &in, &act));
    CHECK_EQ_INT(act, MT_DUP_STOP_RETX | MT_DUP_REBROADCAST_AGAIN | MT_DUP_ACK_IF_NOT_REBROADCAST);
    dm0_us.want_ack = false;
    CHECK(mt_flood_on_duplicate(&client, &dm0_us, &in, &act));
    CHECK_EQ_INT(act, MT_DUP_STOP_RETX | MT_DUP_REBROADCAST_AGAIN);
    /* hops_away 0 with our copy still queued: nothing more */
    in = dupin(true, true);
    CHECK(mt_flood_on_duplicate(&client, &dm0, &in, &act));
    CHECK_EQ_INT(act, MT_DUP_STOP_RETX);
    /* fallback to flooding: relay again when not queued */
    in = dupin(true, false);
    in.dup.was_fallback = true;
    CHECK(mt_flood_on_duplicate(&client, &dm, &in, &act));
    CHECK_EQ_INT(act, MT_DUP_STOP_RETX | MT_DUP_REBROADCAST_AGAIN);
    in.in_tx_queue = true;
    CHECK(mt_flood_on_duplicate(&client, &dm, &in, &act));
    CHECK_EQ_INT(act, MT_DUP_STOP_RETX);
    /* a router handling a DM duplicate never cancels */
    in = dupin(true, true);
    CHECK(mt_flood_on_duplicate(&router, &dm, &in, &act));
    CHECK_EQ_INT(act, MT_DUP_STOP_RETX);
    /* bad arguments */
    CHECK(!mt_flood_on_duplicate(NULL, &dm, &in, &act));
    CHECK(!mt_flood_on_duplicate(&client, &dm, &in, NULL));
}

static void test_end_to_end_with_history(void)
{
    /* a relay hears a broadcast, relays it, hears a neighbour repeat it, and the history says so */
    mt_dedup_entry_t st[8];
    mt_dedup_t d;
    mt_dedup_init(&d, st, 8, OUR_NODE, 0);
    mt_flood_cfg_t client = cfg(MT_ROLE_CLIENT, MT_REBROADCAST_ALL);
    mt_header_t first = rxh(MT_BROADCAST, 0x100, 42, 3, 3, 0, 0x10);
    mt_dedup_result_t res;
    CHECK(!mt_dedup_check(&d, 1000, &first, true, &res));
    mt_header_t out;
    CHECK_EQ_INT(mt_flood_decide(&client, &first, NULL, &out), MT_FLOOD_REBROADCAST);
    CHECK_EQ_INT(out.hop_limit, 2);
    /* a second copy arrives (from relay 0x20) before our delay ends: cancel */
    mt_header_t second = rxh(MT_BROADCAST, 0x100, 42, 2, 3, 0, 0x20);
    CHECK(mt_dedup_check(&d, 1200, &second, true, &res));
    mt_flood_dup_in_t in = dupin(true, true);
    in.dup = res;
    uint32_t act;
    CHECK(mt_flood_on_duplicate(&client, &second, &in, &act));
    CHECK_EQ_INT(act, MT_DUP_CANCEL_QUEUED);
}

int main(void)
{
    test_decision_table();
    test_roles_and_modes();
    test_hop_decrement_for_favourite_routers();
    test_cw_size();
    test_rebroadcast_delays();
    test_own_tx_delay();
    test_retransmission_time();
    test_retx_policy();
    test_duplicates();
    test_end_to_end_with_history();
    TEST_DONE();
}
