/* Meshtastic 16-byte on-air header: pack, unpack, node-number relay byte, hop helpers, packet id generator.
 * SPDX-License-Identifier: GPL-3.0-only */
#include "mt/header.h"

static void put_le32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

static uint32_t get_le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

int mt_header_pack(const mt_header_t *h, uint8_t out[MT_HEADER_LEN])
{
    if (!h || !out) return MT_HEADER_ERR_ARG;
    uint8_t hop_limit = h->hop_limit > MT_HOP_MAX ? (uint8_t)MT_HOP_RELIABLE : h->hop_limit;
    uint8_t flags = (uint8_t)(hop_limit | (h->want_ack ? MT_FLAG_WANT_ACK_MASK : 0u) |
                              (h->via_mqtt ? MT_FLAG_VIA_MQTT_MASK : 0u));
    flags |= (uint8_t)((h->hop_start << MT_FLAG_HOP_START_SHIFT) & MT_FLAG_HOP_START_MASK);
    put_le32(out + 0, h->to);
    put_le32(out + 4, h->from);
    put_le32(out + 8, h->id);
    out[12] = flags;
    out[13] = h->channel;
    out[14] = h->next_hop;
    out[15] = h->relay_node;
    return MT_HEADER_OK;
}

int mt_header_unpack(const uint8_t *buf, size_t len, mt_header_t *h)
{
    if (!buf || !h) return MT_HEADER_ERR_ARG;
    if (len < MT_HEADER_LEN || len > MT_MAX_PACKET_LEN) return MT_HEADER_ERR_LEN;
    h->to = get_le32(buf + 0);
    h->from = get_le32(buf + 4);
    h->id = get_le32(buf + 8);
    uint8_t flags = buf[12];
    h->hop_limit = flags & MT_FLAG_HOP_LIMIT_MASK;
    h->want_ack = (flags & MT_FLAG_WANT_ACK_MASK) != 0;
    h->via_mqtt = (flags & MT_FLAG_VIA_MQTT_MASK) != 0;
    h->hop_start = (uint8_t)((flags & MT_FLAG_HOP_START_MASK) >> MT_FLAG_HOP_START_SHIFT);
    h->channel = buf[13];
    h->next_hop = buf[14];
    h->relay_node = buf[15];
    return MT_HEADER_OK;
}

int mt_header_unpack_rx(const uint8_t *buf, size_t len, mt_header_t *h)
{
    int rc = mt_header_unpack(buf, len, h);
    if (rc != MT_HEADER_OK) return rc;
    if (h->from == 0) return MT_HEADER_ERR_SENDER;
    if (h->hop_start == 0) {
        h->next_hop = MT_NO_NEXT_HOP;
        h->relay_node = MT_NO_RELAY_NODE;
    }
    return MT_HEADER_OK;
}

uint8_t mt_node_relay_byte(uint32_t node)
{
    uint8_t b = (uint8_t)(node & 0xFFu);
    return b ? b : 0xFFu;
}

int mt_header_hops_away(const mt_header_t *h)
{
    if (!h || h->hop_start == 0 || h->hop_start < h->hop_limit) return -1;
    return (int)h->hop_start - (int)h->hop_limit;
}

bool mt_is_broadcast(uint32_t to)
{
    return to == MT_BROADCAST;
}

void mt_packet_id_init(mt_packet_id_state_t *state, uint32_t random32)
{
    if (!state) return;
    state->counter = random32 & 0x7FFFFFFFu;
}

uint32_t mt_packet_id_next(mt_packet_id_state_t *state, uint32_t random32)
{
    if (!state) return 0;
    uint32_t id;
    do {
        state->counter = (state->counter + 1u) & 0x3FFu;
        id = state->counter | (random32 << 10);
    } while (id == 0);
    return id;
}
