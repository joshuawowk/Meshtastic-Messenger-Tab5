/* Host tests for mt/dedup.h: duplicates, expiry, capacity eviction, clock wrap, relayers, upgrade and fallback.
 * SPDX-License-Identifier: GPL-3.0-only */
#include "mt/dedup.h"
#include "test_util.h"

#define OUR_NODE 0x11223344u
#define OUR_BYTE 0x44

static mt_header_t hdr(uint32_t from, uint32_t id, uint8_t hop_limit, uint8_t next_hop, uint8_t relay)
{
    mt_header_t h;
    memset(&h, 0, sizeof h);
    h.to = MT_BROADCAST;
    h.from = from;
    h.id = id;
    h.hop_limit = hop_limit;
    h.hop_start = 3;
    h.next_hop = next_hop;
    h.relay_node = relay;
    return h;
}

static bool seen_peek(mt_dedup_t *d, uint32_t now, uint32_t from, uint32_t id)
{
    mt_header_t h = hdr(from, id, 3, 0, 0x10);
    return mt_dedup_check(d, now, &h, false, NULL);
}

static void test_basic(void)
{
    mt_dedup_entry_t st[8];
    mt_dedup_t d;
    CHECK_EQ_INT(mt_dedup_init(&d, st, 8, OUR_NODE, 0), 0);
    mt_header_t a = hdr(0x100, 7, 3, 0, 0x10);
    mt_dedup_result_t r;
    CHECK(!mt_dedup_check(&d, 1000, &a, true, &r));
    CHECK(!r.seen);
    CHECK(mt_dedup_check(&d, 1100, &a, true, &r));
    CHECK(r.seen);
    CHECK(!r.was_upgraded);
    /* key is sender + id */
    CHECK(!seen_peek(&d, 1200, 0x101, 7));
    CHECK(!seen_peek(&d, 1200, 0x100, 8));
    CHECK(seen_peek(&d, 1200, 0x100, 7));
    /* peeking does not store */
    CHECK_EQ_INT(mt_dedup_count(&d, 1200), 1);
    mt_header_t b = hdr(0x101, 7, 3, 0, 0x10);
    CHECK(!mt_dedup_check(&d, 1300, &b, false, NULL));
    CHECK(!mt_dedup_check(&d, 1300, &b, false, NULL));
    CHECK_EQ_INT(mt_dedup_count(&d, 1300), 1);
    /* id 0 and from 0 are never seen and never stored */
    mt_header_t z = hdr(0x100, 0, 3, 0, 0x10);
    CHECK(!mt_dedup_check(&d, 1400, &z, true, NULL));
    CHECK(!mt_dedup_check(&d, 1400, &z, true, NULL));
    mt_header_t f0 = hdr(0, 5, 3, 0, 0x10);
    CHECK(!mt_dedup_check(&d, 1400, &f0, true, NULL));
    CHECK(!mt_dedup_check(&d, 1400, &f0, true, NULL));
    CHECK_EQ_INT(mt_dedup_count(&d, 1400), 1);
    /* a clock reading of 0 is a valid time */
    mt_header_t c = hdr(0x200, 1, 3, 0, 0x10);
    CHECK(!mt_dedup_check(&d, 0, &c, true, NULL));
    CHECK(mt_dedup_check(&d, 0, &c, true, NULL));
    CHECK_EQ_INT(mt_dedup_count(&d, 0), 2);
    /* clear */
    mt_dedup_clear(&d);
    CHECK_EQ_INT(mt_dedup_count(&d, 0), 0);
    CHECK(!seen_peek(&d, 10, 0x100, 7));
    /* init errors */
    CHECK_EQ_INT(mt_dedup_init(&d, st, 3, OUR_NODE, 0), -1);
    CHECK_EQ_INT(mt_dedup_init(&d, NULL, 8, OUR_NODE, 0), -1);
    CHECK_EQ_INT(mt_dedup_init(NULL, st, 8, OUR_NODE, 0), -1);
    CHECK_EQ_INT(mt_dedup_init(&d, st, 4, OUR_NODE, 0), 0);
    CHECK_EQ_INT(d.our_relay, OUR_BYTE);
}

static void test_no_age_limit_like_firmware(void)
{
    mt_dedup_entry_t st[4];
    mt_dedup_t d;
    mt_dedup_init(&d, st, 4, OUR_NODE, 0);
    mt_header_t a = hdr(0x100, 7, 3, 0, 0x10);
    mt_dedup_check(&d, 1000, &a, true, NULL);
    /* firmware v2.7.26: a record only leaves when a newer packet needs the slot */
    CHECK(seen_peek(&d, 1000u + 0x7FFFFFFFu, 0x100, 7));
}

static void test_expiry(void)
{
    mt_dedup_entry_t st[4];
    mt_dedup_t d;
    mt_dedup_init(&d, st, 4, OUR_NODE, 5000);
    mt_header_t a = hdr(0x100, 7, 3, 0, 0x10);
    mt_dedup_check(&d, 1000, &a, true, NULL);
    CHECK(seen_peek(&d, 5999, 0x100, 7));
    CHECK(seen_peek(&d, 6000, 0x100, 7));  /* age exactly 5000 is still inside */
    CHECK(!seen_peek(&d, 6001, 0x100, 7)); /* age 5001 is out */
    CHECK_EQ_INT(mt_dedup_count(&d, 6000), 1);
    CHECK_EQ_INT(mt_dedup_count(&d, 6001), 0);
    /* an expired record is a first sighting again, and is reusable without evicting anything */
    CHECK(!mt_dedup_check(&d, 7000, &a, true, NULL));
    CHECK(seen_peek(&d, 7001, 0x100, 7));
    /* a refresh restarts the clock */
    CHECK(mt_dedup_check(&d, 11000, &a, true, NULL));
    CHECK(seen_peek(&d, 15999, 0x100, 7));
    CHECK(!seen_peek(&d, 16001, 0x100, 7));
    /* expired records give way before live ones are evicted */
    mt_dedup_clear(&d);
    for (uint32_t i = 1; i <= 4; i++) {
        mt_header_t h = hdr(0x100, i, 3, 0, 0x10);
        mt_dedup_check(&d, 1000 + i * 100, &h, true, NULL);
    }
    mt_header_t e = hdr(0x100, 5, 3, 0, 0x10);
    /* at t = 6350 only ids 3 and 4 (t 1300, 1400) ... ids 1,2 (1100, 1200) are expired, 3 (1300) expires at 6300 */
    CHECK(!mt_dedup_check(&d, 6250, &e, true, NULL)); /* id 5 takes an expired slot (id 1: age 5150 > 5000) */
    CHECK(seen_peek(&d, 6250, 0x100, 5));
    CHECK(seen_peek(&d, 6250, 0x100, 3));
    CHECK(seen_peek(&d, 6250, 0x100, 4));
    CHECK(!seen_peek(&d, 6250, 0x100, 1));
}

static void test_capacity_eviction(void)
{
    mt_dedup_entry_t st[4];
    mt_dedup_t d;
    mt_dedup_init(&d, st, 4, OUR_NODE, 0);
    for (uint32_t i = 1; i <= 4; i++) {
        mt_header_t h = hdr(0x100, i, 3, 0, 0x10);
        CHECK(!mt_dedup_check(&d, i * 100, &h, true, NULL));
    }
    CHECK_EQ_INT(mt_dedup_count(&d, 500), 4);
    /* fifth packet evicts the oldest (id 1, heard at 100) */
    mt_header_t h5 = hdr(0x100, 5, 3, 0, 0x10);
    CHECK(!mt_dedup_check(&d, 500, &h5, true, NULL));
    CHECK_EQ_INT(mt_dedup_count(&d, 500), 4);
    CHECK(!seen_peek(&d, 500, 0x100, 1));
    CHECK(seen_peek(&d, 500, 0x100, 2));
    CHECK(seen_peek(&d, 500, 0x100, 3));
    CHECK(seen_peek(&d, 500, 0x100, 4));
    CHECK(seen_peek(&d, 500, 0x100, 5));
    /* hearing id 2 again refreshes it, so id 3 is now the oldest */
    mt_header_t h2 = hdr(0x100, 2, 3, 0, 0x10);
    CHECK(mt_dedup_check(&d, 600, &h2, true, NULL));
    mt_header_t h6 = hdr(0x100, 6, 3, 0, 0x10);
    CHECK(!mt_dedup_check(&d, 700, &h6, true, NULL));
    CHECK(!seen_peek(&d, 700, 0x100, 3));
    CHECK(seen_peek(&d, 700, 0x100, 2));
    CHECK(seen_peek(&d, 700, 0x100, 4));
    CHECK(seen_peek(&d, 700, 0x100, 5));
    CHECK(seen_peek(&d, 700, 0x100, 6));
    /* the evicted packet is a first sighting again and now pushes out the oldest (id 4, t = 400) */
    mt_header_t h3 = hdr(0x100, 3, 3, 0, 0x10);
    CHECK(!mt_dedup_check(&d, 800, &h3, true, NULL));
    CHECK(!seen_peek(&d, 800, 0x100, 4));
    CHECK(seen_peek(&d, 800, 0x100, 5));
    /* a large run never grows past capacity and keeps the newest 4 */
    for (uint32_t i = 100; i < 200; i++) {
        mt_header_t h = hdr(0x300, i, 3, 0, 0x10);
        mt_dedup_check(&d, 1000 + i, &h, true, NULL);
    }
    CHECK_EQ_INT(mt_dedup_count(&d, 2000), 4);
    for (uint32_t i = 196; i < 200; i++) CHECK(seen_peek(&d, 2000, 0x300, i));
    CHECK(!seen_peek(&d, 2000, 0x300, 195));
}

static void test_clock_wrap(void)
{
    mt_dedup_entry_t st[4];
    mt_dedup_t d;
    mt_dedup_init(&d, st, 4, OUR_NODE, 0);
    /* A and B heard just before the 32-bit millisecond clock wraps, C and D just after */
    uint32_t t[4] = {0xFFFFFFF0u, 0xFFFFFFF8u, 0x00000010u, 0x00000020u};
    for (uint32_t i = 0; i < 4; i++) {
        mt_header_t h = hdr(0x100, i + 1, 3, 0, 0x10);
        CHECK(!mt_dedup_check(&d, t[i], &h, true, NULL));
    }
    /* E at 0x30: A (age 0x40) is the oldest, although its raw value is the largest */
    mt_header_t e = hdr(0x100, 5, 3, 0, 0x10);
    CHECK(!mt_dedup_check(&d, 0x30, &e, true, NULL));
    CHECK(!seen_peek(&d, 0x30, 0x100, 1));
    CHECK(seen_peek(&d, 0x30, 0x100, 2));
    CHECK(seen_peek(&d, 0x30, 0x100, 3));
    CHECK(seen_peek(&d, 0x30, 0x100, 4));
    /* F at 0x40 then evicts B */
    mt_header_t f = hdr(0x100, 6, 3, 0, 0x10);
    CHECK(!mt_dedup_check(&d, 0x40, &f, true, NULL));
    CHECK(!seen_peek(&d, 0x40, 0x100, 2));
    CHECK(seen_peek(&d, 0x40, 0x100, 3));

    /* age limit across the wrap: heard at 0xFFFFFFF0, limit 100 ms */
    mt_dedup_entry_t st2[4];
    mt_dedup_t d2;
    mt_dedup_init(&d2, st2, 4, OUR_NODE, 100);
    mt_header_t a = hdr(0x100, 1, 3, 0, 0x10);
    mt_dedup_check(&d2, 0xFFFFFFF0u, &a, true, NULL);
    CHECK(seen_peek(&d2, 0x00000030u, 0x100, 1));  /* age 0x40 = 64 */
    CHECK(seen_peek(&d2, 0x00000054u, 0x100, 1));  /* age 100 */
    CHECK(!seen_peek(&d2, 0x00000055u, 0x100, 1)); /* age 101 */
    /* a clock that lands exactly on 0 */
    mt_dedup_clear(&d2);
    mt_dedup_check(&d2, 0xFFFFFFFFu, &a, true, NULL);
    CHECK(seen_peek(&d2, 0u, 0x100, 1));
    CHECK(seen_peek(&d2, 99u, 0x100, 1));
    CHECK(!seen_peek(&d2, 101u, 0x100, 1));
}

static void test_hop_upgrade_and_next_hop(void)
{
    mt_dedup_entry_t st[8];
    mt_dedup_t d;
    mt_dedup_init(&d, st, 8, OUR_NODE, 0);
    mt_dedup_result_t r;
    mt_header_t first = hdr(0x100, 9, 1, OUR_BYTE, 0x10); /* first copy: 1 hop left, asks us to relay */
    CHECK(!mt_dedup_check(&d, 100, &first, true, &r));
    mt_header_t better = hdr(0x100, 9, 3, 0, 0x20); /* later copy took a shorter path */
    CHECK(mt_dedup_check(&d, 200, &better, true, &r));
    CHECK(r.seen);
    CHECK(r.was_upgraded);
    CHECK(r.we_were_next_hop); /* from the first copy */
    /* the highest hop_limit is remembered: the same 3 again is no upgrade, a 2 neither */
    CHECK(mt_dedup_check(&d, 300, &better, true, &r));
    CHECK(!r.was_upgraded);
    mt_header_t worse = hdr(0x100, 9, 2, 0, 0x30);
    CHECK(mt_dedup_check(&d, 400, &worse, true, &r));
    CHECK(!r.was_upgraded);
    CHECK(r.we_were_next_hop); /* the original request is kept */
    /* a first copy that named somebody else */
    mt_header_t other = hdr(0x100, 10, 2, 0x77, 0x10);
    CHECK(!mt_dedup_check(&d, 500, &other, true, &r));
    CHECK(mt_dedup_check(&d, 600, &other, true, &r));
    CHECK(!r.we_were_next_hop);
}

static void test_relayers_and_implicit_ack(void)
{
    mt_dedup_entry_t st[8];
    mt_dedup_t d;
    mt_dedup_init(&d, st, 8, OUR_NODE, 0);
    bool sole = true;

    /* a packet we originate (hop_limit 3) */
    mt_header_t mine = hdr(OUR_NODE, 0x500, 3, 0, 0);
    CHECK(!mt_dedup_note_sent(&d, 1000, &mine));
    CHECK(mt_dedup_was_relayer(&d, 1000, OUR_BYTE, OUR_NODE, 0x500, &sole));
    CHECK(sole);
    CHECK(!mt_dedup_heard_other_relay(&d, 1000, OUR_NODE, 0x500));
    /* a neighbour repeats it: one hop used */
    mt_header_t echo = hdr(OUR_NODE, 0x500, 2, 0, 0x42);
    mt_dedup_result_t r;
    CHECK(mt_dedup_check(&d, 1500, &echo, true, &r));
    CHECK(r.seen);
    CHECK(mt_dedup_was_relayer(&d, 1500, 0x42, OUR_NODE, 0x500, &sole));
    CHECK(!sole);
    CHECK(mt_dedup_was_relayer(&d, 1500, OUR_BYTE, OUR_NODE, 0x500, &sole));
    CHECK(mt_dedup_heard_other_relay(&d, 1500, OUR_NODE, 0x500));
    /* a copy that arrived with a hop_limit far from ours is not "heard us directly": relayer not learned */
    mt_header_t far = hdr(OUR_NODE, 0x500, 0, 0, 0x55);
    CHECK(mt_dedup_check(&d, 1600, &far, true, NULL));
    CHECK(!mt_dedup_was_relayer(&d, 1600, 0x55, OUR_NODE, 0x500, NULL));
    /* equal hop_limit also counts (the neighbour did not use a hop) */
    mt_header_t same = hdr(OUR_NODE, 0x500, 3, 0, 0x66);
    CHECK(mt_dedup_check(&d, 1700, &same, true, NULL));
    CHECK(mt_dedup_was_relayer(&d, 1700, 0x66, OUR_NODE, 0x500, NULL));
    CHECK(mt_dedup_was_relayer(&d, 1700, 0x42, OUR_NODE, 0x500, NULL)); /* still there */
    /* guards */
    CHECK(!mt_dedup_was_relayer(&d, 1700, 0, OUR_NODE, 0x500, &sole));
    CHECK(!sole);
    CHECK(!mt_dedup_was_relayer(&d, 1700, 0x42, OUR_NODE, 0x501, NULL));
    CHECK(!mt_dedup_was_relayer(&d, 1700, 0x99, OUR_NODE, 0x500, NULL));
    /* removing a relayer (our own rebroadcast was cancelled) */
    mt_dedup_remove_relayer(&d, 1800, 0x42, OUR_NODE, 0x500);
    CHECK(!mt_dedup_was_relayer(&d, 1800, 0x42, OUR_NODE, 0x500, NULL));
    CHECK(mt_dedup_was_relayer(&d, 1800, 0x66, OUR_NODE, 0x500, NULL));
    CHECK(mt_dedup_was_relayer(&d, 1800, OUR_BYTE, OUR_NODE, 0x500, NULL));
    mt_dedup_remove_relayer(&d, 1800, OUR_BYTE, OUR_NODE, 0x500);
    mt_dedup_remove_relayer(&d, 1800, 0x66, OUR_NODE, 0x500);
    CHECK(!mt_dedup_heard_other_relay(&d, 1800, OUR_NODE, 0x500));
    mt_dedup_remove_relayer(&d, 1800, 0x12, 0xDEAD, 0x500); /* unknown packet: no effect */

    /* a packet we only heard (not relayed): other copies do not teach relayers */
    mt_header_t heard = hdr(0x100, 0x600, 3, 0, 0x10);
    CHECK(!mt_dedup_check(&d, 2000, &heard, true, NULL));
    mt_header_t dup = hdr(0x100, 0x600, 2, 0, 0x20);
    CHECK(mt_dedup_check(&d, 2100, &dup, true, NULL));
    CHECK(!mt_dedup_heard_other_relay(&d, 2100, 0x100, 0x600));
    CHECK(!mt_dedup_was_relayer(&d, 2100, 0x20, 0x100, 0x600, NULL));
    /* now we relay it (note_sent with hop_limit - 1), then a neighbour repeats that */
    mt_header_t out = hdr(0x100, 0x600, 2, 0, 0);
    CHECK(mt_dedup_note_sent(&d, 2200, &out)); /* seen before */
    CHECK(mt_dedup_was_relayer(&d, 2200, OUR_BYTE, 0x100, 0x600, &sole));
    CHECK(sole);
    mt_header_t rep = hdr(0x100, 0x600, 1, 0, 0x30);
    CHECK(mt_dedup_check(&d, 2300, &rep, true, NULL));
    CHECK(mt_dedup_heard_other_relay(&d, 2300, 0x100, 0x600));
}

static void test_fallback_to_flooding(void)
{
    mt_dedup_entry_t st[8];
    mt_dedup_t d;
    mt_dedup_init(&d, st, 8, OUR_NODE, 0);
    mt_dedup_result_t r;
    /* S's packet asks node 0xAA to relay (not us); heard first via relay 0x30 */
    mt_header_t first = hdr(0x100, 0x700, 3, 0xAA, 0x30);
    CHECK(!mt_dedup_check(&d, 1000, &first, true, &r));
    /* we relay it anyway (hop_limit 2), a neighbour 0x10 repeats it, then our rebroadcast is cancelled */
    mt_header_t out = hdr(0x100, 0x700, 2, 0xAA, 0);
    mt_dedup_note_sent(&d, 1100, &out);
    mt_header_t echo = hdr(0x100, 0x700, 2, 0xAA, 0x10);
    mt_dedup_check(&d, 1200, &echo, true, &r);
    CHECK(!r.was_fallback); /* next_hop still set */
    mt_dedup_remove_relayer(&d, 1250, OUR_BYTE, 0x100, 0x700);
    /* 0x10 now sends the same packet as a flood (next_hop 0): the sender gave up on 0xAA */
    mt_header_t flood = hdr(0x100, 0x700, 2, 0, 0x10);
    CHECK(mt_dedup_check(&d, 1300, &flood, false, &r));
    CHECK(r.was_fallback);
    /* a relayer we never recorded is not a fallback */
    mt_header_t flood2 = hdr(0x100, 0x700, 2, 0, 0x99);
    CHECK(mt_dedup_check(&d, 1300, &flood2, false, &r));
    CHECK(!r.was_fallback);
    /* our own packets are never a fallback */
    mt_header_t mine = hdr(OUR_NODE, 0x701, 3, 0xAA, 0);
    mt_dedup_note_sent(&d, 1400, &mine);
    mt_header_t echo2 = hdr(OUR_NODE, 0x701, 2, 0, 0x10);
    CHECK(mt_dedup_check(&d, 1500, &echo2, true, &r));
    CHECK(!r.was_fallback);
}

int main(void)
{
    test_basic();
    test_no_age_limit_like_firmware();
    test_expiry();
    test_capacity_eviction();
    test_clock_wrap();
    test_hop_upgrade_and_next_hop();
    test_relayers_and_implicit_ack();
    test_fallback_to_flooding();
    TEST_DONE();
}
