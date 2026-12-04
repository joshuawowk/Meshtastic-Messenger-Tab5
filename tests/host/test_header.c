/* Host tests for mt/header.h: exact byte vectors, bad lengths, relay byte, hops, packet ids.
 * SPDX-License-Identifier: GPL-3.0-only */
#include "mt/header.h"
#include "test_util.h"

static void test_pack_vectors(void)
{
    /* vector 1: broadcast-style, hop 3 of 3, want_ack, no mqtt */
    mt_header_t h = {.to = MT_BROADCAST, .from = 0x12345678u, .id = 0xAABBCCDDu, .hop_limit = 3, .hop_start = 3,
                     .want_ack = true, .via_mqtt = false, .channel = 0x08, .next_hop = 0x00, .relay_node = 0x78};
    /* flags = 3 | 0x08 | (3 << 5 = 0x60) = 0x6B */
    const uint8_t v1[16] = {0xFF, 0xFF, 0xFF, 0xFF, 0x78, 0x56, 0x34, 0x12, 0xDD, 0xCC, 0xBB, 0xAA, 0x6B, 0x08, 0x00, 0x78};
    uint8_t out[16];
    memset(out, 0xEE, sizeof out);
    CHECK_EQ_INT(mt_header_pack(&h, out), MT_HEADER_OK);
    CHECK(memcmp(out, v1, 16) == 0);

    mt_header_t r;
    CHECK_EQ_INT(mt_header_unpack(v1, 16, &r), MT_HEADER_OK);
    CHECK_EQ_INT(r.to, 0xFFFFFFFFu);
    CHECK_EQ_INT(r.from, 0x12345678u);
    CHECK_EQ_INT(r.id, 0xAABBCCDDu);
    CHECK_EQ_INT(r.hop_limit, 3);
    CHECK_EQ_INT(r.hop_start, 3);
    CHECK(r.want_ack);
    CHECK(!r.via_mqtt);
    CHECK_EQ_INT(r.channel, 0x08);
    CHECK_EQ_INT(r.next_hop, 0);
    CHECK_EQ_INT(r.relay_node, 0x78);

    /* vector 2: direct message, hop_limit 0 of 7, via_mqtt, next_hop set: flags = 0x10 | 0xE0 = 0xF0 */
    mt_header_t h2 = {.to = 0x01020304u, .from = 0xA1B2C3D4u, .id = 1, .hop_limit = 0, .hop_start = 7, .want_ack = false,
                      .via_mqtt = true, .channel = 0, .next_hop = 0x04, .relay_node = 0xD4};
    const uint8_t v2[16] = {0x04, 0x03, 0x02, 0x01, 0xD4, 0xC3, 0xB2, 0xA1, 0x01, 0x00, 0x00, 0x00, 0xF0, 0x00, 0x04, 0xD4};
    CHECK_EQ_INT(mt_header_pack(&h2, out), MT_HEADER_OK);
    CHECK(memcmp(out, v2, 16) == 0);
    CHECK_EQ_INT(mt_header_unpack(v2, 16, &r), MT_HEADER_OK);
    CHECK_EQ_INT(r.hop_limit, 0);
    CHECK_EQ_INT(r.hop_start, 7);
    CHECK(!r.want_ack);
    CHECK(r.via_mqtt);
    CHECK_EQ_INT(r.next_hop, 0x04);
    CHECK_EQ_INT(r.relay_node, 0xD4);
    CHECK_EQ_INT(r.id, 1);

    /* vector 3: every flag bit alone */
    mt_header_t h3 = {.to = 1, .from = 2, .id = 3, .hop_limit = 7};
    CHECK_EQ_INT(mt_header_pack(&h3, out), MT_HEADER_OK);
    CHECK_EQ_INT(out[12], 0x07);
    h3.hop_limit = 0;
    h3.want_ack = true;
    mt_header_pack(&h3, out);
    CHECK_EQ_INT(out[12], 0x08);
    h3.want_ack = false;
    h3.via_mqtt = true;
    mt_header_pack(&h3, out);
    CHECK_EQ_INT(out[12], 0x10);
    h3.via_mqtt = false;
    h3.hop_start = 1;
    mt_header_pack(&h3, out);
    CHECK_EQ_INT(out[12], 0x20);
    h3.hop_start = 7;
    mt_header_pack(&h3, out);
    CHECK_EQ_INT(out[12], 0xE0);
    CHECK_EQ_INT(out[0], 1);
    CHECK_EQ_INT(out[1], 0);
    CHECK_EQ_INT(out[4], 2);
    CHECK_EQ_INT(out[8], 3);
}

static void test_pack_firmware_quirks(void)
{
    uint8_t out[16];
    mt_header_t h = {.to = 1, .from = 2, .id = 3, .hop_limit = 9, .hop_start = 8 + 5};
    /* hop_limit above 7 becomes 3 (beginSending); hop_start keeps its low 3 bits (13 & 7 = 5) */
    CHECK_EQ_INT(mt_header_pack(&h, out), MT_HEADER_OK);
    CHECK_EQ_INT(out[12], 3 | (5 << 5));
    CHECK_EQ_INT(mt_header_pack(NULL, out), MT_HEADER_ERR_ARG);
    CHECK_EQ_INT(mt_header_pack(&h, NULL), MT_HEADER_ERR_ARG);
}

static void test_roundtrip(void)
{
    for (uint32_t i = 0; i < 4096; i++) {
        mt_header_t h = {.to = i * 2654435761u, .from = i * 40503u + 1, .id = ~i, .hop_limit = (uint8_t)(i & 7),
                         .hop_start = (uint8_t)((i >> 3) & 7), .want_ack = (i >> 6) & 1, .via_mqtt = (i >> 7) & 1,
                         .channel = (uint8_t)(i >> 2), .next_hop = (uint8_t)(i >> 4), .relay_node = (uint8_t)(i >> 1)};
        uint8_t buf[16 + 8];
        memset(buf + 16, 0xAA, 8);
        mt_header_t r;
        CHECK_EQ_INT(mt_header_pack(&h, buf), MT_HEADER_OK);
        CHECK_EQ_INT(mt_header_unpack(buf, sizeof buf, &r), MT_HEADER_OK);
        CHECK(h.to == r.to && h.from == r.from && h.id == r.id && h.hop_limit == r.hop_limit &&
              h.hop_start == r.hop_start && h.want_ack == r.want_ack && h.via_mqtt == r.via_mqtt &&
              h.channel == r.channel && h.next_hop == r.next_hop && h.relay_node == r.relay_node);
    }
}

static void test_bad_lengths(void)
{
    uint8_t buf[300] = {0};
    buf[4] = 1; /* from != 0 */
    mt_header_t h;
    CHECK_EQ_INT(mt_header_unpack(buf, 0, &h), MT_HEADER_ERR_LEN);
    CHECK_EQ_INT(mt_header_unpack(buf, 15, &h), MT_HEADER_ERR_LEN);
    CHECK_EQ_INT(mt_header_unpack(buf, 16, &h), MT_HEADER_OK); /* header only, empty payload */
    CHECK_EQ_INT(mt_header_unpack(buf, 255, &h), MT_HEADER_OK);
    CHECK_EQ_INT(mt_header_unpack(buf, 256, &h), MT_HEADER_ERR_LEN);
    CHECK_EQ_INT(mt_header_unpack(buf, 300, &h), MT_HEADER_ERR_LEN);
    CHECK_EQ_INT(mt_header_unpack(NULL, 16, &h), MT_HEADER_ERR_ARG);
    CHECK_EQ_INT(mt_header_unpack(buf, 16, NULL), MT_HEADER_ERR_ARG);
    CHECK_EQ_INT(MT_MAX_PAYLOAD_LEN, 239);
    CHECK_EQ_INT(MT_HEADER_LEN, 16);
    CHECK_EQ_INT(MT_BROADCAST, 0xFFFFFFFFu);
}

static void test_unpack_rx(void)
{
    uint8_t buf[16] = {0x10, 0, 0, 0, 0x20, 0, 0, 0, 0x30, 0, 0, 0, 0x03, 0x08, 0x44, 0x55};
    mt_header_t h;
    /* hop_start == 0 (flags 0x03): next_hop and relay_node are not valid and are zeroed */
    CHECK_EQ_INT(mt_header_unpack_rx(buf, 16, &h), MT_HEADER_OK);
    CHECK_EQ_INT(h.next_hop, 0);
    CHECK_EQ_INT(h.relay_node, 0);
    CHECK_EQ_INT(h.hop_limit, 3);
    /* raw unpack keeps them */
    CHECK_EQ_INT(mt_header_unpack(buf, 16, &h), MT_HEADER_OK);
    CHECK_EQ_INT(h.next_hop, 0x44);
    CHECK_EQ_INT(h.relay_node, 0x55);
    /* hop_start != 0 keeps them */
    buf[12] = 0x63;
    CHECK_EQ_INT(mt_header_unpack_rx(buf, 16, &h), MT_HEADER_OK);
    CHECK_EQ_INT(h.next_hop, 0x44);
    CHECK_EQ_INT(h.relay_node, 0x55);
    /* from == 0 is refused */
    memset(buf + 4, 0, 4);
    CHECK_EQ_INT(mt_header_unpack_rx(buf, 16, &h), MT_HEADER_ERR_SENDER);
    CHECK_EQ_INT(mt_header_unpack_rx(buf, 15, &h), MT_HEADER_ERR_LEN);
}

static void test_helpers(void)
{
    CHECK_EQ_INT(mt_node_relay_byte(0x12345678u), 0x78);
    CHECK_EQ_INT(mt_node_relay_byte(0x12345600u), 0xFF); /* 0 is "none", so a real node maps to 0xFF */
    CHECK_EQ_INT(mt_node_relay_byte(0xFFFFFFFFu), 0xFF);
    CHECK_EQ_INT(mt_node_relay_byte(0x01), 0x01);
    mt_header_t h = {.hop_limit = 1, .hop_start = 3};
    CHECK_EQ_INT(mt_header_hops_away(&h), 2);
    h.hop_limit = 3;
    CHECK_EQ_INT(mt_header_hops_away(&h), 0);
    h.hop_start = 0; /* unknown */
    CHECK_EQ_INT(mt_header_hops_away(&h), -1);
    h.hop_start = 2; /* hop_start < hop_limit: invalid */
    CHECK_EQ_INT(mt_header_hops_away(&h), -1);
    CHECK_EQ_INT(mt_header_hops_away(NULL), -1);
    CHECK(mt_is_broadcast(MT_BROADCAST));
    CHECK(!mt_is_broadcast(0));
    CHECK(!mt_is_broadcast(1));
}

static void test_packet_id(void)
{
    mt_packet_id_state_t s;
    mt_packet_id_init(&s, 0xFFFFFFFFu);
    CHECK_EQ_INT(s.counter, 0x7FFFFFFFu);
    /* counter 0x7FFFFFFF + 1 = 0x80000000, masked to 10 bits = 0 */
    CHECK_EQ_INT(mt_packet_id_next(&s, 0x12345u), 0x12345u << 10);
    /* then 1, 2, ... in the low 10 bits, random bits above */
    CHECK_EQ_INT(mt_packet_id_next(&s, 0x3FFFFFu), 0xFFFFFC00u | 1u);
    CHECK_EQ_INT(mt_packet_id_next(&s, 0), 2u);
    /* bits 22..31 of random32 do not reach the id */
    CHECK_EQ_INT(mt_packet_id_next(&s, 0xFFC00000u | 7u), (7u << 10) | 3u);
    /* wrap of the 10-bit counter: from 0x3FF the next counter value is 0 */
    s.counter = 0x3FF;
    CHECK_EQ_INT(mt_packet_id_next(&s, 5), 5u << 10);
    /* an all-zero result is never returned: counter 0x3FF, random 0 -> would be 0, so the counter moves on to 1 */
    s.counter = 0x3FF;
    CHECK_EQ_INT(mt_packet_id_next(&s, 0), 1u);
    /* zeroed state is valid */
    mt_packet_id_state_t z = {0};
    CHECK_EQ_INT(mt_packet_id_next(&z, 0), 1u);
    CHECK_EQ_INT(mt_packet_id_next(NULL, 1), 0);
    /* a run of ids from one state: low bits count up modulo 1024, ids unique for varied randoms */
    mt_packet_id_init(&s, 1000);
    uint32_t prev_low = 1000 & 0x3FF;
    for (int i = 0; i < 3000; i++) {
        uint32_t id = mt_packet_id_next(&s, 0xA5A5A5u + (uint32_t)i * 7919u);
        CHECK(id != 0);
        CHECK_EQ_INT(id & 0x3FF, (prev_low + 1) & 0x3FF);
        prev_low = id & 0x3FF;
    }
}

int main(void)
{
    test_pack_vectors();
    test_pack_firmware_quirks();
    test_roundtrip();
    test_bad_lengths();
    test_unpack_rx();
    test_helpers();
    test_packet_id();
    TEST_DONE();
}
