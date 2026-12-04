/* Host tests for components/mt_node: simulated nodes on a shared in-memory "air".
 * SPDX-License-Identifier: GPL-3.0-only */
#include <stdint.h>
#include <string.h>

#include "mt/channel.h"
#include "mt/ctr.h"
#include "mt/header.h"
#include "mt_node.h"
#include "meshtastic/mesh.pb.h"
#include "meshtastic/portnums.pb.h"
#include "pb_decode.h"
#include "pb_encode.h"
#include "test_util.h"

#define MAXN 4
#define MAXPB 64

typedef struct {
    mt_node_t *n;
    mt_nodedb_entry_t db[16];
    mt_dedup_entry_t hist[64];
    uint32_t rng;
    uint8_t pb[MAXPB][600];
    size_t pbl[MAXPB];
    int npb;
    uint8_t priv[32], pub[32];
} sim_node_t;

static sim_node_t g_nodes[MAXN];
static bool g_link[MAXN][MAXN]; /* g_link[i][j]: j hears i */
static uint32_t g_now;
static int g_sent_frames;
static uint8_t g_last_frame[MAXN][255];
static size_t g_last_len[MAXN];
static int g_tx_count[MAXN];

static uint32_t sim_rand(void *u)
{
    sim_node_t *s = u;
    s->rng ^= s->rng << 13;
    s->rng ^= s->rng >> 17;
    s->rng ^= s->rng << 5;
    return s->rng;
}

static void sim_phone(void *u, const uint8_t *b, size_t l)
{
    sim_node_t *s = u;
    CHECK(l <= sizeof(s->pb[0]));
    if (s->npb < MAXPB && l <= sizeof(s->pb[0])) {
        memcpy(s->pb[s->npb], b, l);
        s->pbl[s->npb++] = l;
    }
}

static mt_node_config_t base_cfg(int idx)
{
    sim_node_t *s = &g_nodes[idx];
    mt_node_config_t c;
    mt_node_config_defaults(&c);
    c.mac[2] = 0xAA;
    c.mac[3] = 0xBB;
    c.mac[4] = 0x10;
    c.mac[5] = (uint8_t)(idx + 1);
    c.db = s->db;
    c.db_capacity = 16;
    c.history = s->hist;
    c.history_capacity = 64;
    c.random32 = sim_rand;
    c.to_phone = sim_phone;
    c.user = s;
    c.nodeinfo_first_ms = 100;
    c.nodeinfo_interval_ms = 0;
    c.has_private_key = true;
    uint8_t seed[32];
    for (int i = 0; i < 32; i++) seed[i] = (uint8_t)(i * 7 + idx * 31 + 3);
    CHECK_EQ_INT(mt_node_make_keypair(seed, s->priv, s->pub), 0);
    memcpy(c.private_key, s->priv, 32);
    return c;
}

static void sim_make(int idx, const mt_node_config_t *c)
{
    sim_node_t *s = &g_nodes[idx];
    s->rng = 0x1234567u + (uint32_t)idx * 7919u;
    s->npb = 0;
    memset(s->db, 0, sizeof(s->db));
    s->n = mt_node_create(c);
    CHECK(s->n != NULL);
}

static void sim_reset(int count, bool full_mesh)
{
    for (int i = 0; i < MAXN; i++) {
        if (g_nodes[i].n) mt_node_destroy(g_nodes[i].n);
        g_nodes[i].n = NULL;
        g_tx_count[i] = 0;
        for (int j = 0; j < MAXN; j++) g_link[i][j] = full_mesh && i != j && i < count && j < count;
    }
    g_now = 1000;
    g_sent_frames = 0;
}

static void sim_start_all(int count)
{
    for (int i = 0; i < count; i++) mt_node_start(g_nodes[i].n, g_now);
}

/* Advance simulated time by `ms` in 5 ms steps; every transmitted frame reaches the nodes that can hear its sender. */
static void sim_run(int count, uint32_t ms)
{
    for (uint32_t t = 0; t < ms; t += 5) {
        g_now += 5;
        for (int i = 0; i < count; i++) {
            mt_node_tick(g_nodes[i].n, g_now);
            uint8_t f[255];
            size_t l;
            while (mt_node_poll_tx(g_nodes[i].n, g_now, f, sizeof(f), &l)) {
                g_sent_frames++;
                g_tx_count[i]++;
                memcpy(g_last_frame[i], f, l);
                g_last_len[i] = l;
                mt_node_tx_done(g_nodes[i].n, 100);
                for (int j = 0; j < count; j++)
                    if (g_link[i][j]) (void)mt_node_rx(g_nodes[j].n, g_now, f, l, 5.0f, -70);
            }
        }
    }
}

/* Decode the k-th FromRadio the node's phone callback got. */
static bool get_fr(int idx, int k, meshtastic_FromRadio *fr)
{
    if (k >= g_nodes[idx].npb) return false;
    memset(fr, 0, sizeof(*fr));
    pb_istream_t is = pb_istream_from_buffer(g_nodes[idx].pb[k], g_nodes[idx].pbl[k]);
    return pb_decode(&is, meshtastic_FromRadio_fields, fr);
}

/* Count decoded packets with the given port (and text, if non-NULL) the node delivered. */
static int count_packets(int idx, int port, const char *text)
{
    int c = 0;
    static meshtastic_FromRadio fr;
    for (int k = 0; k < g_nodes[idx].npb; k++) {
        if (!get_fr(idx, k, &fr)) { CHECK(0); continue; }
        if (fr.which_payload_variant != meshtastic_FromRadio_packet_tag) continue;
        if (fr.packet.which_payload_variant != meshtastic_MeshPacket_decoded_tag) continue;
        if ((int)fr.packet.decoded.portnum != port) continue;
        if (text && (fr.packet.decoded.payload.size != strlen(text) || memcmp(fr.packet.decoded.payload.bytes, text, strlen(text)))) continue;
        c++;
    }
    return c;
}

static int find_routing_ack(int idx, uint32_t req_id, int err)
{
    int c = 0;
    static meshtastic_FromRadio fr;
    for (int k = 0; k < g_nodes[idx].npb; k++) {
        if (!get_fr(idx, k, &fr) || fr.which_payload_variant != meshtastic_FromRadio_packet_tag) continue;
        const meshtastic_Data *d = &fr.packet.decoded;
        if (d->portnum != meshtastic_PortNum_ROUTING_APP || d->request_id != req_id) continue;
        meshtastic_Routing r = meshtastic_Routing_init_zero;
        pb_istream_t is = pb_istream_from_buffer(d->payload.bytes, d->payload.size);
        if (pb_decode(&is, meshtastic_Routing_fields, &r) && r.error_reason == (meshtastic_Routing_Error)err) c++;
    }
    return c;
}

static const char *TXT = "hello mesh";

static void test_broadcast_and_nodeinfo(void)
{
    sim_reset(2, true);
    mt_node_config_t c0 = base_cfg(0), c1 = base_cfg(1);
    strcpy(c0.long_name, "Alpha Node");
    strcpy(c0.short_name, "ALFA");
    sim_make(0, &c0);
    sim_make(1, &c1);
    CHECK(mt_node_num(g_nodes[0].n) == 0xAABB1001u);
    CHECK_EQ_STR(mt_node_long_name(g_nodes[1].n), "Meshtastic 1002");
    CHECK_EQ_STR(mt_node_short_name(g_nodes[1].n), "1002");
    sim_start_all(2);
    sim_run(2, 3000); /* both broadcast NodeInfo (the first with want_response, so they answer each other) */

    const mt_nodedb_entry_t *e = mt_node_db_find(g_nodes[1].n, mt_node_num(g_nodes[0].n));
    CHECK(e != NULL);
    if (e) {
        CHECK(e->has_user);
        CHECK_EQ_STR(e->long_name, "Alpha Node");
        CHECK_EQ_STR(e->short_name, "ALFA");
        CHECK(e->has_key);
        CHECK(memcmp(e->public_key, g_nodes[0].pub, 32) == 0);
        CHECK(e->has_hops && e->hops_away == 0);
        CHECK(e->snr > 4.9f && e->snr < 5.1f);
    }
    CHECK(mt_node_db_find(g_nodes[0].n, mt_node_num(g_nodes[1].n)) != NULL);

    uint32_t id = 0;
    CHECK_EQ_INT(mt_node_send_text(g_nodes[0].n, g_now, MT_BROADCAST, TXT, strlen(TXT), false, &id), MT_NODE_OK);
    CHECK(id != 0);
    sim_run(2, 3000);
    CHECK_EQ_INT(count_packets(1, meshtastic_PortNum_TEXT_MESSAGE_APP, TXT), 1);
    CHECK_EQ_INT(count_packets(0, meshtastic_PortNum_TEXT_MESSAGE_APP, TXT), 0); /* the sender does not get its own text back */
    static meshtastic_FromRadio fr;
    for (int k = 0; k < g_nodes[1].npb; k++) {
        CHECK(get_fr(1, k, &fr));
        if (fr.which_payload_variant == meshtastic_FromRadio_packet_tag && fr.packet.decoded.portnum == meshtastic_PortNum_TEXT_MESSAGE_APP) {
            CHECK_EQ_INT(fr.packet.from, mt_node_num(g_nodes[0].n));
            CHECK(fr.packet.to == MT_BROADCAST);
            CHECK_EQ_INT(fr.packet.id, id);
            CHECK_EQ_INT(fr.packet.hop_start, 3);
            CHECK(fr.packet.rx_snr > 4.9f);
            CHECK_EQ_INT(fr.packet.rx_rssi, -70);
        }
    }
}

static void test_pki_dm_with_ack(void)
{
    sim_reset(2, true);
    mt_node_config_t c0 = base_cfg(0), c1 = base_cfg(1);
    sim_make(0, &c0);
    sim_make(1, &c1);
    sim_start_all(2);
    sim_run(2, 3000);
    uint32_t b = mt_node_num(g_nodes[1].n), a = mt_node_num(g_nodes[0].n);
    uint32_t id = 0;
    CHECK_EQ_INT(mt_node_send_text(g_nodes[0].n, g_now, b, "secret dm", 9, true, &id), MT_NODE_OK);
    sim_run(2, 400);
    /* The frame on the air was PKI: channel byte 0, and the plain text is not in it. */
    CHECK_EQ_INT(g_last_frame[0][13], 0);
    CHECK(memmem(g_last_frame[0], g_last_len[0], "secret dm", 9) == NULL);
    sim_run(2, 40000);
    CHECK_EQ_INT(count_packets(1, meshtastic_PortNum_TEXT_MESSAGE_APP, "secret dm"), 1);
    static meshtastic_FromRadio fr;
    for (int k = 0; k < g_nodes[1].npb; k++) {
        CHECK(get_fr(1, k, &fr));
        if (fr.which_payload_variant == meshtastic_FromRadio_packet_tag && fr.packet.decoded.portnum == meshtastic_PortNum_TEXT_MESSAGE_APP)
            CHECK(fr.packet.pki_encrypted && fr.packet.to == b && fr.packet.want_ack);
    }
    /* ACK came back and stopped the retransmissions. */
    CHECK_EQ_INT(find_routing_ack(0, id, meshtastic_Routing_Error_NONE), 1);
    mt_node_stats_t st;
    mt_node_stats(g_nodes[0].n, &st);
    CHECK_EQ_INT(st.retransmissions, 0);
    CHECK_EQ_INT(st.give_ups, 0);
    mt_node_stats(g_nodes[1].n, &st);
    CHECK(st.acks_sent >= 1);
    CHECK(a != 0);
}

static void test_legacy_dm_without_key(void)
{
    sim_reset(2, true);
    mt_node_config_t c0 = base_cfg(0), c1 = base_cfg(1);
    c0.has_private_key = false; /* no PKI on A: DM goes out with the channel key */
    sim_make(0, &c0);
    sim_make(1, &c1);
    CHECK(mt_node_public_key(g_nodes[0].n) == NULL);
    CHECK(mt_node_public_key(g_nodes[1].n) != NULL);
    uint32_t b = mt_node_num(g_nodes[1].n);
    CHECK_EQ_INT(mt_node_send_text(g_nodes[0].n, g_now, b, "legacy", 6, false, NULL), MT_NODE_OK);
    sim_run(2, 3000);
    CHECK_EQ_INT(g_last_frame[0][13], g_nodes[0].n ? mt_channel_hash("LongFast", mt_default_psk, 16) : 0);
    CHECK_EQ_INT(count_packets(1, meshtastic_PortNum_TEXT_MESSAGE_APP, "legacy"), 1);
}

static void test_line_rebroadcast_and_dedup(void)
{
    sim_reset(3, false);
    mt_node_config_t c[3] = {base_cfg(0), base_cfg(1), base_cfg(2)};
    for (int i = 0; i < 3; i++) {
        c[i].nodeinfo_first_ms = 0;
        c[i].nodeinfo_interval_ms = 0;
        sim_make(i, &c[i]); /* never started: no NodeInfo traffic */
    }
    g_link[0][1] = g_link[1][0] = g_link[1][2] = g_link[2][1] = true; /* A-B-C; A and C cannot hear each other */
    CHECK_EQ_INT(mt_node_send_text(g_nodes[0].n, g_now, MT_BROADCAST, TXT, strlen(TXT), true, NULL), MT_NODE_OK);
    sim_run(3, 20000);
    CHECK_EQ_INT(count_packets(1, meshtastic_PortNum_TEXT_MESSAGE_APP, TXT), 1);
    CHECK_EQ_INT(count_packets(2, meshtastic_PortNum_TEXT_MESSAGE_APP, TXT), 1);
    /* C heard it with 2 hops left of 3 and knows the sender is 1 hop away. */
    const mt_nodedb_entry_t *e = mt_node_db_find(g_nodes[2].n, mt_node_num(g_nodes[0].n));
    CHECK(e && e->has_hops && e->hops_away == 1);
    /* A: the relay from B counts as the implicit ACK, so it never retransmitted; B relayed exactly once. */
    mt_node_stats_t st;
    mt_node_stats(g_nodes[0].n, &st);
    CHECK_EQ_INT(st.retransmissions, 0);
    CHECK_EQ_INT(st.give_ups, 0);
    CHECK_EQ_INT(g_tx_count[0], 1);
    CHECK_EQ_INT(g_tx_count[1], 1);
    /* C relays too (hop_limit 2 -> 1): B hears that copy as a duplicate and does not deliver it again. */
    CHECK_EQ_INT(g_tx_count[2], 1);
    CHECK_EQ_INT(count_packets(1, meshtastic_PortNum_TEXT_MESSAGE_APP, TXT), 1);
    /* The same frame injected again is a duplicate. */
    CHECK_EQ_INT(mt_node_rx(g_nodes[2].n, g_now, g_last_frame[1], g_last_len[1], 3.0f, -80), MT_RX_DUPLICATE);
    CHECK_EQ_INT(count_packets(2, meshtastic_PortNum_TEXT_MESSAGE_APP, TXT), 1);
}

static void test_hop_limit_exhausted(void)
{
    sim_reset(3, false);
    mt_node_config_t c[3] = {base_cfg(0), base_cfg(1), base_cfg(2)};
    for (int i = 0; i < 3; i++) sim_make(i, &c[i]);
    g_link[0][1] = g_link[1][2] = true;
    meshtastic_ToRadio tr = meshtastic_ToRadio_init_zero;
    tr.which_payload_variant = meshtastic_ToRadio_packet_tag;
    tr.packet.to = MT_BROADCAST;
    tr.packet.hop_limit = 1;
    tr.packet.which_payload_variant = meshtastic_MeshPacket_decoded_tag;
    tr.packet.decoded.portnum = meshtastic_PortNum_TEXT_MESSAGE_APP;
    memcpy(tr.packet.decoded.payload.bytes, "one hop", 7);
    tr.packet.decoded.payload.size = 7;
    uint8_t buf[300];
    pb_ostream_t os = pb_ostream_from_buffer(buf, sizeof(buf));
    CHECK(pb_encode(&os, meshtastic_ToRadio_fields, &tr));
    CHECK_EQ_INT(mt_node_to_radio(g_nodes[0].n, g_now, buf, os.bytes_written), MT_NODE_OK);
    sim_run(3, 15000);
    CHECK_EQ_INT(count_packets(1, meshtastic_PortNum_TEXT_MESSAGE_APP, "one hop"), 1);
    /* B relays it with hop_limit 0: C still hears and delivers it, but C does not relay it again. */
    CHECK_EQ_INT(count_packets(2, meshtastic_PortNum_TEXT_MESSAGE_APP, "one hop"), 1);
    CHECK_EQ_INT(g_tx_count[1], 1);
    CHECK_EQ_INT(g_tx_count[2], 0);
}

static void make_channel_frame(const mt_node_t *to_node, uint32_t from, uint32_t id, uint8_t hash, const uint8_t *plain,
                               size_t plen, uint8_t *frame, size_t *flen)
{
    (void)to_node;
    mt_header_t h = {0};
    h.to = MT_BROADCAST;
    h.from = from;
    h.id = id;
    h.hop_limit = 3;
    h.hop_start = 3;
    h.channel = hash;
    h.relay_node = (uint8_t)from;
    CHECK_EQ_INT(mt_header_pack(&h, frame), MT_HEADER_OK);
    CHECK_EQ_INT(mt_ctr_crypt(mt_default_psk, 16, id, from, 0, plain, frame + 16, plen), 0);
    *flen = 16 + plen;
}

static void test_bad_input(void)
{
    sim_reset(1, true);
    mt_node_config_t c = base_cfg(0);
    sim_make(0, &c);
    mt_node_t *n = g_nodes[0].n;
    uint8_t good_plain[] = {0x08, 0x01, 0x12, 0x02, 'h', 'i'}; /* Data{portnum 1, payload "hi"} */
    uint8_t f[255];
    size_t fl;
    uint8_t hash = mt_channel_hash("LongFast", mt_default_psk, 16);

    make_channel_frame(n, 0x1111, 0x500, hash, good_plain, sizeof(good_plain), f, &fl);
    CHECK_EQ_INT(mt_node_rx(n, g_now, f, fl, 1.0f, -90), MT_RX_OK);
    CHECK_EQ_INT(count_packets(0, meshtastic_PortNum_TEXT_MESSAGE_APP, "hi"), 1);

    /* wrong channel hash: not delivered, node db not touched */
    make_channel_frame(n, 0x2222, 0x501, (uint8_t)(hash ^ 0x5a), good_plain, sizeof(good_plain), f, &fl);
    CHECK_EQ_INT(mt_node_rx(n, g_now, f, fl, 1.0f, -90), MT_RX_NO_CHANNEL);
    CHECK_EQ_INT(count_packets(0, meshtastic_PortNum_TEXT_MESSAGE_APP, "hi"), 1);
    CHECK(mt_node_db_find(n, 0x2222) == NULL);

    /* too short / too long / from 0 */
    for (size_t l = 0; l < 16; l++) CHECK_EQ_INT(mt_node_rx(n, g_now, f, l, 0, 0), MT_RX_BAD_FRAME);
    uint8_t big[300] = {0};
    CHECK_EQ_INT(mt_node_rx(n, g_now, big, 256, 0, 0), MT_RX_BAD_FRAME);
    CHECK_EQ_INT(mt_node_rx(n, g_now, big, 300, 0, 0), MT_RX_BAD_FRAME);
    CHECK_EQ_INT(mt_node_rx(n, g_now, big, 40, 0, 0), MT_RX_BAD_FRAME); /* from == 0 */
    CHECK_EQ_INT(mt_node_rx(n, g_now, NULL, 40, 0, 0), MT_RX_ARG);
    CHECK_EQ_INT(mt_node_rx(NULL, g_now, f, 40, 0, 0), MT_RX_ARG);

    /* right hash but the plaintext is not a protobuf / has portnum 0 / is empty */
    uint8_t junk[] = {0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff};
    make_channel_frame(n, 0x3333, 0x502, hash, junk, sizeof(junk), f, &fl);
    CHECK_EQ_INT(mt_node_rx(n, g_now, f, fl, 1.0f, -90), MT_RX_BAD_PAYLOAD);
    uint8_t port0[] = {0x12, 0x02, 'h', 'i'};
    make_channel_frame(n, 0x3334, 0x503, hash, port0, sizeof(port0), f, &fl);
    CHECK_EQ_INT(mt_node_rx(n, g_now, f, fl, 1.0f, -90), MT_RX_BAD_PAYLOAD);
    uint8_t trunc[] = {0x08, 0x01, 0x12, 0x09, 'h'}; /* length says 9, one byte follows */
    make_channel_frame(n, 0x3335, 0x504, hash, trunc, sizeof(trunc), f, &fl);
    CHECK_EQ_INT(mt_node_rx(n, g_now, f, fl, 1.0f, -90), MT_RX_BAD_PAYLOAD);
    CHECK_EQ_INT(count_packets(0, meshtastic_PortNum_TEXT_MESSAGE_APP, NULL), 1);
    /* Only two relays exist: the good frame and the frame on another channel (relayed blind, as the firmware does).
     * The three frames with the right hash but broken contents were never relayed. */
    sim_run(1, 20000);
    CHECK_EQ_INT(g_tx_count[0], 2);

    /* a NodeInfo whose payload is garbage does not create a user */
    uint8_t ni[] = {0x08, 0x04, 0x12, 0x03, 0xff, 0xff, 0xff};
    make_channel_frame(n, 0x4444, 0x505, hash, ni, sizeof(ni), f, &fl);
    CHECK_EQ_INT(mt_node_rx(n, g_now, f, fl, 1.0f, -90), MT_RX_OK);
    const mt_nodedb_entry_t *e = mt_node_db_find(n, 0x4444);
    CHECK(e && !e->has_user);

    /* ToRadio garbage */
    uint8_t bad_tr[] = {0xff, 0xff, 0xff};
    CHECK_EQ_INT(mt_node_to_radio(n, g_now, bad_tr, sizeof(bad_tr)), MT_NODE_ERR_DECODE);
    CHECK_EQ_INT(mt_node_send_text(n, g_now, MT_BROADCAST, "", 0, false, NULL), MT_NODE_ERR_ARG);
    static char longtxt[300];
    memset(longtxt, 'x', sizeof(longtxt));
    CHECK_EQ_INT(mt_node_send_text(n, g_now, MT_BROADCAST, longtxt, 300, false, NULL), MT_NODE_ERR_TOO_LARGE);
    CHECK_EQ_INT(mt_node_send_text(n, g_now, MT_BROADCAST, longtxt, MT_NODE_MAX_TEXT, false, NULL), MT_NODE_OK);
}

static void test_no_relay_of_unknown_channel_when_disabled(void)
{
    sim_reset(1, true);
    mt_node_config_t c = base_cfg(0);
    c.relay_unknown_channels = false;
    sim_make(0, &c);
    uint8_t plain[] = {0x08, 0x01, 0x12, 0x02, 'h', 'i'};
    uint8_t f[255];
    size_t fl;
    make_channel_frame(g_nodes[0].n, 0x2222, 0x600, 0x77, plain, sizeof(plain), f, &fl);
    CHECK_EQ_INT(mt_node_rx(g_nodes[0].n, g_now, f, fl, 1.0f, -90), MT_RX_NO_CHANNEL);
    sim_run(1, 20000);
    CHECK_EQ_INT(g_tx_count[0], 0);
    /* with relaying on (the default) a frame we cannot read is passed on */
    sim_reset(1, true);
    c = base_cfg(0);
    sim_make(0, &c);
    make_channel_frame(g_nodes[0].n, 0x2222, 0x601, 0x77, plain, sizeof(plain), f, &fl);
    CHECK_EQ_INT(mt_node_rx(g_nodes[0].n, g_now, f, fl, 1.0f, -90), MT_RX_NO_CHANNEL);
    sim_run(1, 20000);
    CHECK_EQ_INT(g_tx_count[0], 1);
    CHECK_EQ_INT(g_last_frame[0][12] & 7, 2); /* hop_limit 3 -> 2 */
    CHECK_EQ_INT(count_packets(0, meshtastic_PortNum_TEXT_MESSAGE_APP, NULL), 0);
}

static void test_fromradio_sequence(void)
{
    sim_reset(2, true);
    mt_node_config_t c0 = base_cfg(0), c1 = base_cfg(1);
    strcpy(c0.long_name, "Alpha Node");
    sim_make(0, &c0);
    sim_make(1, &c1);
    sim_start_all(2);
    sim_run(2, 3000);
    g_nodes[0].npb = 0;

    meshtastic_ToRadio tr = meshtastic_ToRadio_init_zero;
    tr.which_payload_variant = meshtastic_ToRadio_want_config_id_tag;
    tr.want_config_id = 0xABCDu;
    uint8_t buf[64];
    pb_ostream_t os = pb_ostream_from_buffer(buf, sizeof(buf));
    CHECK(pb_encode(&os, meshtastic_ToRadio_fields, &tr));
    CHECK_EQ_INT(mt_node_to_radio(g_nodes[0].n, g_now, buf, os.bytes_written), MT_NODE_OK);

    static meshtastic_FromRadio fr;
    CHECK_EQ_INT(g_nodes[0].npb, 5); /* MyNodeInfo, own NodeInfo, Channel, one peer NodeInfo, config_complete */
    CHECK(get_fr(0, 0, &fr));
    CHECK_EQ_INT(fr.which_payload_variant, meshtastic_FromRadio_my_info_tag);
    CHECK_EQ_INT(fr.my_info.my_node_num, mt_node_num(g_nodes[0].n));
    CHECK_EQ_INT(fr.my_info.nodedb_count, 2);
    CHECK(get_fr(0, 1, &fr));
    CHECK_EQ_INT(fr.which_payload_variant, meshtastic_FromRadio_node_info_tag);
    CHECK_EQ_INT(fr.node_info.num, mt_node_num(g_nodes[0].n));
    CHECK_EQ_STR(fr.node_info.user.long_name, "Alpha Node");
    CHECK_EQ_STR(fr.node_info.user.id, "!aabb1001");
    CHECK_EQ_INT(fr.node_info.user.public_key.size, 32);
    CHECK(memcmp(fr.node_info.user.public_key.bytes, g_nodes[0].pub, 32) == 0);
    CHECK(get_fr(0, 2, &fr));
    CHECK_EQ_INT(fr.which_payload_variant, meshtastic_FromRadio_channel_tag);
    CHECK_EQ_INT(fr.channel.index, 0);
    CHECK_EQ_INT(fr.channel.role, meshtastic_Channel_Role_PRIMARY);
    CHECK_EQ_INT(fr.channel.settings.psk.size, 1);
    CHECK_EQ_INT(fr.channel.settings.psk.bytes[0], 1);
    CHECK(get_fr(0, 3, &fr));
    CHECK_EQ_INT(fr.which_payload_variant, meshtastic_FromRadio_node_info_tag);
    CHECK_EQ_INT(fr.node_info.num, mt_node_num(g_nodes[1].n));
    CHECK(fr.node_info.has_hops_away && fr.node_info.hops_away == 0);
    CHECK(get_fr(0, 4, &fr));
    CHECK_EQ_INT(fr.which_payload_variant, meshtastic_FromRadio_config_complete_id_tag);
    CHECK_EQ_INT(fr.config_complete_id, 0xABCD);
    /* ids count up */
    uint32_t prev = 0;
    for (int k = 0; k < 5; k++) {
        CHECK(get_fr(0, k, &fr));
        CHECK(fr.id > prev);
        prev = fr.id;
    }
}

static void test_retransmit_and_give_up(void)
{
    sim_reset(2, false); /* nobody hears anybody */
    mt_node_config_t c0 = base_cfg(0), c1 = base_cfg(1);
    sim_make(0, &c0);
    sim_make(1, &c1);
    /* teach A a (fake) key for a node so it sends PKI */
    uint32_t id = 0;
    CHECK_EQ_INT(mt_node_send_text(g_nodes[0].n, g_now, 0x77000001u, "anyone?", 7, true, &id), MT_NODE_OK);
    sim_run(2, 120000);
    mt_node_stats_t st;
    mt_node_stats(g_nodes[0].n, &st);
    CHECK_EQ_INT(g_tx_count[0], 3); /* MT_NUM_RELIABLE_RETX transmissions in all */
    CHECK_EQ_INT(st.retransmissions, 2);
    CHECK_EQ_INT(st.give_ups, 1);
    CHECK_EQ_INT(find_routing_ack(0, id, meshtastic_Routing_Error_MAX_RETRANSMIT), 1);
    CHECK(mt_node_next_wake_ms(g_nodes[0].n, g_now) == UINT32_MAX);
}

static void test_firmware_pki_packet(void)
{
    /* The on-air payload of the firmware's own PKC test (also used by test_pki): sender 0x0929, id 0x13b2d662. */
    static const uint8_t priv[32] = {0xa0, 0x03, 0x30, 0x63, 0x3e, 0x63, 0x52, 0x2f, 0x8a, 0x4d, 0x81, 0xec, 0x6d, 0x9d, 0x1e, 0x66,
                                     0x17, 0xf6, 0xc8, 0xff, 0xd3, 0xa4, 0xc6, 0x98, 0x22, 0x95, 0x37, 0xd4, 0x4e, 0x52, 0x22, 0x77};
    static const uint8_t peer[32] = {0xdb, 0x18, 0xfc, 0x50, 0xee, 0xa4, 0x7f, 0x00, 0x25, 0x1c, 0xb7, 0x84, 0x81, 0x9a, 0x3c, 0xf5,
                                     0xfc, 0x36, 0x18, 0x82, 0x59, 0x7f, 0x58, 0x9f, 0x0d, 0x7f, 0xf8, 0x20, 0xe8, 0x06, 0x44, 0x57};
    static const uint8_t payload[22] = {0x40, 0xdf, 0x24, 0xab, 0xfc, 0xc3, 0x0a, 0x17, 0xa3, 0xd9, 0x04,
                                        0x67, 0x26, 0x09, 0x9e, 0x79, 0x6a, 0x1c, 0x03, 0x6a, 0x79, 0x2b};
    sim_reset(1, true);
    mt_node_config_t c = base_cfg(0);
    memcpy(c.private_key, priv, 32);
    sim_make(0, &c);
    uint32_t me = mt_node_num(g_nodes[0].n);
    /* Without the sender's key the PKI packet cannot be read. */
    mt_header_t h = {0};
    h.to = me;
    h.from = 0x0929;
    h.id = 0x13b2d662;
    h.hop_limit = 3;
    h.hop_start = 3;
    h.channel = 0;
    h.relay_node = 0x29;
    uint8_t f[64];
    CHECK_EQ_INT(mt_header_pack(&h, f), MT_HEADER_OK);
    memcpy(f + 16, payload, 22);
    CHECK_EQ_INT(mt_node_rx(g_nodes[0].n, g_now, f, 38, 2.0f, -60), MT_RX_NO_CHANNEL);
    CHECK_EQ_INT(count_packets(0, meshtastic_PortNum_TEXT_MESSAGE_APP, NULL), 0);
    /* With the key (as if learned from its NodeInfo) it decrypts to the text "test". */
    sim_reset(1, true);
    c = base_cfg(0);
    memcpy(c.private_key, priv, 32);
    c.db[0].num = 0x0929;
    c.db[0].has_key = true;
    memcpy(c.db[0].public_key, peer, 32);
    c.db[0].last_heard_ms = 1;
    sim_make(0, &c);
    memset(g_nodes[0].db, 0, sizeof(g_nodes[0].db)); /* sim_make clears the db: put the entry back */
    g_nodes[0].db[0] = c.db[0];
    g_nodes[0].db[0].num = 0x0929;
    g_nodes[0].db[0].has_key = true;
    memcpy(g_nodes[0].db[0].public_key, peer, 32);
    g_nodes[0].db[0].last_heard_ms = 1;
    h.to = mt_node_num(g_nodes[0].n);
    CHECK_EQ_INT(mt_header_pack(&h, f), MT_HEADER_OK);
    memcpy(f + 16, payload, 22);
    CHECK_EQ_INT(mt_node_rx(g_nodes[0].n, g_now, f, 38, 2.0f, -60), MT_RX_OK);
    CHECK_EQ_INT(count_packets(0, meshtastic_PortNum_TEXT_MESSAGE_APP, "test"), 1);
    /* A flipped ciphertext byte fails the CCM tag. */
    f[20] ^= 1;
    h.id = 0x13b2d662;
    uint8_t f2[64];
    memcpy(f2, f, 38);
    f2[8] ^= 0x01; /* a different packet id: not a duplicate, and the tag cannot verify */
    CHECK_EQ_INT(mt_node_rx(g_nodes[0].n, g_now, f2, 38, 2.0f, -60), MT_RX_NO_CHANNEL);
    CHECK_EQ_INT(count_packets(0, meshtastic_PortNum_TEXT_MESSAGE_APP, NULL), 1);
}

static void test_key_mismatch_nodeinfo_dropped(void)
{
    sim_reset(2, true);
    mt_node_config_t c0 = base_cfg(0), c1 = base_cfg(1);
    sim_make(0, &c0);
    sim_make(1, &c1);
    sim_start_all(2);
    sim_run(2, 3000);
    uint32_t a = mt_node_num(g_nodes[0].n);
    /* an impostor NodeInfo for A with another key: B keeps A's real key and name */
    meshtastic_User u = meshtastic_User_init_zero;
    strcpy(u.long_name, "Evil");
    strcpy(u.short_name, "EVIL");
    u.public_key.size = 32;
    memset(u.public_key.bytes, 0x42, 32);
    meshtastic_Data d = meshtastic_Data_init_zero;
    d.portnum = meshtastic_PortNum_NODEINFO_APP;
    pb_ostream_t os = pb_ostream_from_buffer(d.payload.bytes, sizeof(d.payload.bytes));
    CHECK(pb_encode(&os, meshtastic_User_fields, &u));
    d.payload.size = (pb_size_t)os.bytes_written;
    uint8_t plain[255];
    pb_ostream_t os2 = pb_ostream_from_buffer(plain, sizeof(plain));
    CHECK(pb_encode(&os2, meshtastic_Data_fields, &d));
    uint8_t f[255];
    size_t fl;
    make_channel_frame(g_nodes[1].n, a, 0x999, mt_channel_hash("LongFast", mt_default_psk, 16), plain, os2.bytes_written, f, &fl);
    CHECK_EQ_INT(mt_node_rx(g_nodes[1].n, g_now, f, fl, 1.0f, -90), MT_RX_OK);
    const mt_nodedb_entry_t *e = mt_node_db_find(g_nodes[1].n, a);
    CHECK(e && memcmp(e->public_key, g_nodes[0].pub, 32) == 0);
    CHECK(e && strcmp(e->long_name, "Evil") != 0);
}

int main(void)
{
    test_broadcast_and_nodeinfo();
    test_pki_dm_with_ack();
    test_legacy_dm_without_key();
    test_line_rebroadcast_and_dedup();
    test_hop_limit_exhausted();
    test_bad_input();
    test_no_relay_of_unknown_channel_when_disabled();
    test_fromradio_sequence();
    test_retransmit_and_give_up();
    test_firmware_pki_packet();
    test_key_mismatch_nodeinfo_dropped();
    for (int i = 0; i < MAXN; i++) mt_node_destroy(g_nodes[i].n);
    TEST_DONE();
}
