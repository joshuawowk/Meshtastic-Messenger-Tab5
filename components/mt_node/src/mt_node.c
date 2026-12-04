/* Meshtastic node engine implementation (see include/mt_node.h for the contract).
 * SPDX-License-Identifier: GPL-3.0-only
 *
 * Ported in behavior from Meshtastic firmware v2.7.26 (GPL-3.0): Router.cpp perhapsDecode()/send(), ReliableRouter.cpp
 * sniffReceived(), NextHopRouter/FloodingRouter, NodeDB::updateUser(), NodeInfoModule, RoutingModule::getHopLimitForResponse(). */
#include "mt_node.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mt/channel.h"
#include "mt/ctr.h"
#include "mt/pki.h"
#include "mt/x25519.h"

#include "meshtastic/mesh.pb.h"
#include "meshtastic/portnums.pb.h"
#include "pb_decode.h"
#include "pb_encode.h"

#define FRAME_MAX 255u
#define PAYLOAD_MAX (FRAME_MAX - MT_HEADER_LEN)
#define DATA_PAYLOAD_MAX sizeof(((meshtastic_Data *)0)->payload.bytes)
#define PORT_TRACEROUTE 70

typedef struct {
    bool used;
    uint8_t frame[FRAME_MAX];
    uint16_t len;
    uint32_t due_ms;
    uint32_t from;
    uint32_t id;
    bool is_relay;
    uint8_t hop_limit; /* of the queued frame, for the "better copy" rule */
} txq_t;

typedef struct {
    bool active;
    uint32_t id;
    uint32_t to;
    uint8_t frame[FRAME_MAX];
    uint16_t len;
    mt_retx_t r;
} pending_t;

struct mt_node {
    mt_node_config_t cfg;
    uint32_t num;
    char long_name[MT_NODE_LONG_NAME_LEN];
    char short_name[MT_NODE_SHORT_NAME_LEN];
    uint8_t priv[32];
    uint8_t pub[32];
    bool has_key;
    mt_channel_keys_t ch;
    mt_radio_plan_t plan;
    mt_dedup_t dedup;
    mt_packet_id_state_t idst;
    mt_flood_cfg_t fcfg;
    txq_t q[MT_NODE_TX_QUEUE];
    pending_t pend[MT_NODE_PENDING_ACKS];
    bool ni_armed;
    bool ni_sent_once;
    uint32_t ni_due_ms;
    bool unix_known;
    uint32_t unix_base_s;
    uint32_t unix_base_ms;
    uint32_t from_radio_id;
    mt_node_stats_t stats;
    /* scratch (kept off the task stack) */
    meshtastic_FromRadio fr;
    meshtastic_ToRadio tr;
    uint8_t pbbuf[meshtastic_FromRadio_size + 16];
};

/* ------------------------------------------------------------------ helpers */

static bool time_reached(uint32_t now, uint32_t t) { return (int32_t)(now - t) >= 0; }
static uint32_t rnd(mt_node_t *n) { return n->cfg.random32(n->cfg.user); }

static void copy_str(char *dst, size_t cap, const char *src)
{
    size_t i = 0;
    if (src)
        for (; i + 1 < cap && src[i]; i++) dst[i] = src[i];
    dst[i] = 0;
}

static int pb_enc(const pb_msgdesc_t *d, const void *msg, uint8_t *buf, size_t cap)
{
    pb_ostream_t os = pb_ostream_from_buffer(buf, cap);
    if (!pb_encode(&os, d, msg)) return -1;
    return (int)os.bytes_written;
}

static bool pb_dec(const pb_msgdesc_t *d, void *msg, const uint8_t *buf, size_t len)
{
    pb_istream_t is = pb_istream_from_buffer(buf, len);
    return pb_decode(&is, d, msg);
}

static uint32_t unix_now(const mt_node_t *n, uint32_t now_ms)
{
    if (!n->unix_known) return 0;
    return n->unix_base_s + (now_ms - n->unix_base_ms) / 1000u;
}

static mt_nodedb_entry_t *db_find(const mt_node_t *n, uint32_t num)
{
    if (!n->cfg.db || num == 0) return NULL;
    for (uint32_t i = 0; i < n->cfg.db_capacity; i++)
        if (n->cfg.db[i].num == num) return &n->cfg.db[i];
    return NULL;
}

/* Find or create. When full, the entry heard longest ago is replaced. */
static mt_nodedb_entry_t *db_touch(mt_node_t *n, uint32_t num)
{
    mt_nodedb_entry_t *e = db_find(n, num);
    if (e || !n->cfg.db || n->cfg.db_capacity == 0 || num == 0 || num == MT_BROADCAST || num == n->num) return e;
    mt_nodedb_entry_t *victim = NULL;
    for (uint32_t i = 0; i < n->cfg.db_capacity; i++) {
        mt_nodedb_entry_t *c = &n->cfg.db[i];
        if (c->num == 0) { victim = c; break; }
        if (!victim || (int32_t)(victim->last_heard_ms - c->last_heard_ms) > 0) victim = c;
    }
    memset(victim, 0, sizeof(*victim));
    victim->num = num;
    return victim;
}

/* ------------------------------------------------------------ phone output */

static void emit(mt_node_t *n)
{
    if (!n->cfg.to_phone) return;
    n->fr.id = ++n->from_radio_id;
    int len = pb_enc(meshtastic_FromRadio_fields, &n->fr, n->pbbuf, sizeof(n->pbbuf));
    if (len > 0) n->cfg.to_phone(n->cfg.user, n->pbbuf, (size_t)len);
}

static void fill_user_self(const mt_node_t *n, meshtastic_User *u)
{
    memset(u, 0, sizeof(*u));
    snprintf(u->id, sizeof(u->id), "!%08x", (unsigned)n->num);
    copy_str(u->long_name, sizeof(u->long_name), n->long_name);
    copy_str(u->short_name, sizeof(u->short_name), n->short_name);
    memcpy(u->macaddr, n->cfg.mac, 6);
    u->hw_model = meshtastic_HardwareModel_PRIVATE_HW;
    u->role = (meshtastic_Config_DeviceConfig_Role)n->cfg.role;
    if (n->has_key) {
        u->public_key.size = 32;
        memcpy(u->public_key.bytes, n->pub, 32);
    }
}

static void emit_my_info(mt_node_t *n)
{
    memset(&n->fr, 0, sizeof(n->fr));
    n->fr.which_payload_variant = meshtastic_FromRadio_my_info_tag;
    n->fr.my_info.my_node_num = n->num;
    n->fr.my_info.min_app_version = 30200;
    copy_str(n->fr.my_info.pio_env, sizeof(n->fr.my_info.pio_env), "tab5-local-lora");
    uint32_t cnt = 0;
    for (uint32_t i = 0; n->cfg.db && i < n->cfg.db_capacity; i++) cnt += n->cfg.db[i].num != 0;
    n->fr.my_info.nodedb_count = (uint16_t)(cnt + 1);
    emit(n);
}

static void emit_self_nodeinfo(mt_node_t *n, uint32_t now_ms)
{
    memset(&n->fr, 0, sizeof(n->fr));
    n->fr.which_payload_variant = meshtastic_FromRadio_node_info_tag;
    n->fr.node_info.num = n->num;
    n->fr.node_info.has_user = true;
    fill_user_self(n, &n->fr.node_info.user);
    n->fr.node_info.last_heard = unix_now(n, now_ms);
    emit(n);
}

static void emit_entry_nodeinfo(mt_node_t *n, const mt_nodedb_entry_t *e)
{
    memset(&n->fr, 0, sizeof(n->fr));
    n->fr.which_payload_variant = meshtastic_FromRadio_node_info_tag;
    meshtastic_NodeInfo *ni = &n->fr.node_info;
    ni->num = e->num;
    ni->snr = e->snr;
    ni->last_heard = e->last_heard_unix;
    if (e->has_user) {
        ni->has_user = true;
        snprintf(ni->user.id, sizeof(ni->user.id), "!%08x", (unsigned)e->num);
        copy_str(ni->user.long_name, sizeof(ni->user.long_name), e->long_name);
        copy_str(ni->user.short_name, sizeof(ni->user.short_name), e->short_name);
        ni->user.hw_model = (meshtastic_HardwareModel)e->hw_model;
        ni->user.role = (meshtastic_Config_DeviceConfig_Role)e->role;
        if (e->has_key) {
            ni->user.public_key.size = 32;
            memcpy(ni->user.public_key.bytes, e->public_key, 32);
        }
    }
    if (e->has_position) {
        ni->has_position = true;
        ni->position.has_latitude_i = ni->position.has_longitude_i = true;
        ni->position.latitude_i = e->lat_i;
        ni->position.longitude_i = e->lon_i;
        if (e->has_altitude) {
            ni->position.has_altitude = true;
            ni->position.altitude = e->altitude_m;
        }
    }
    if (e->has_hops) {
        ni->has_hops_away = true;
        ni->hops_away = e->hops_away;
    }
    emit(n);
}

static void emit_channel(mt_node_t *n)
{
    memset(&n->fr, 0, sizeof(n->fr));
    n->fr.which_payload_variant = meshtastic_FromRadio_channel_tag;
    meshtastic_Channel *c = &n->fr.channel;
    c->index = 0;
    c->role = meshtastic_Channel_Role_PRIMARY;
    c->has_settings = true;
    size_t pl = n->cfg.psk_len > sizeof(c->settings.psk.bytes) ? sizeof(c->settings.psk.bytes) : n->cfg.psk_len;
    c->settings.psk.size = (pb_size_t)pl;
    memcpy(c->settings.psk.bytes, n->cfg.psk, pl);
    copy_str(c->settings.name, sizeof(c->settings.name), n->cfg.channel_name);
    emit(n);
}

static void emit_config_complete(mt_node_t *n, uint32_t id)
{
    memset(&n->fr, 0, sizeof(n->fr));
    n->fr.which_payload_variant = meshtastic_FromRadio_config_complete_id_tag;
    n->fr.config_complete_id = id;
    emit(n);
}

static void emit_packet(mt_node_t *n, uint32_t now_ms, const mt_header_t *h, const meshtastic_Data *d, float snr, int rssi,
                        bool pki)
{
    memset(&n->fr, 0, sizeof(n->fr));
    n->fr.which_payload_variant = meshtastic_FromRadio_packet_tag;
    meshtastic_MeshPacket *p = &n->fr.packet;
    p->from = h->from;
    p->to = h->to;
    p->channel = 0;
    p->id = h->id;
    p->rx_time = unix_now(n, now_ms);
    p->rx_snr = snr;
    p->rx_rssi = rssi;
    p->hop_limit = h->hop_limit;
    p->hop_start = h->hop_start;
    p->want_ack = h->want_ack;
    p->pki_encrypted = pki;
    p->relay_node = h->relay_node;
    p->next_hop = h->next_hop;
    p->which_payload_variant = meshtastic_MeshPacket_decoded_tag;
    p->decoded = *d;
    emit(n);
    n->stats.rx_delivered++;
}

static void emit_config_dump(mt_node_t *n, uint32_t now_ms, uint32_t config_id)
{
    emit_my_info(n);
    emit_self_nodeinfo(n, now_ms);
    emit_channel(n);
    for (uint32_t i = 0; n->cfg.db && i < n->cfg.db_capacity; i++)
        if (n->cfg.db[i].num != 0) emit_entry_nodeinfo(n, &n->cfg.db[i]);
    emit_config_complete(n, config_id);
}

/* ------------------------------------------------------------- tx queue */

static txq_t *q_find(mt_node_t *n, uint32_t from, uint32_t id)
{
    for (int i = 0; i < MT_NODE_TX_QUEUE; i++)
        if (n->q[i].used && n->q[i].from == from && n->q[i].id == id) return &n->q[i];
    return NULL;
}

static int q_add(mt_node_t *n, const uint8_t *frame, size_t len, uint32_t due_ms, uint32_t from, uint32_t id, bool relay,
                 uint8_t hop_limit)
{
    if (len < MT_HEADER_LEN || len > FRAME_MAX) return MT_NODE_ERR_TOO_LARGE;
    for (int i = 0; i < MT_NODE_TX_QUEUE; i++) {
        if (n->q[i].used) continue;
        txq_t *e = &n->q[i];
        memcpy(e->frame, frame, len);
        e->len = (uint16_t)len;
        e->due_ms = due_ms;
        e->from = from;
        e->id = id;
        e->is_relay = relay;
        e->hop_limit = hop_limit;
        e->used = true;
        return MT_NODE_OK;
    }
    return MT_NODE_ERR_BUSY;
}

static uint32_t airtime_ms(const mt_node_t *n, size_t len)
{
    return mt_lora_airtime_ms(n->plan.bw_hz, n->plan.sf, n->plan.cr, (uint32_t)len);
}

static uint32_t retx_wait(const mt_node_t *n, size_t len)
{
    return mt_flood_retransmission_ms(n->plan.slot_time_ms, airtime_ms(n, len), 0.0f);
}

/* ------------------------------------------------------------ sending */

static uint8_t default_hops(const mt_node_t *n) { return n->cfg.hop_limit ? n->cfg.hop_limit : MT_HOP_RELIABLE; }

/* Build, encrypt and queue one packet we originate. `d` is the Data to carry. */
static int send_data(mt_node_t *n, uint32_t now_ms, uint32_t to, const meshtastic_Data *d, bool want_ack, uint32_t id,
                     uint8_t hop_limit, uint32_t *id_out)
{
    uint8_t plain[PAYLOAD_MAX];
    uint8_t body[PAYLOAD_MAX];
    int plen = pb_enc(meshtastic_Data_fields, d, plain, sizeof(plain));
    if (plen <= 0) return MT_NODE_ERR_TOO_LARGE;

    bool bcast = mt_is_broadcast(to);
    const mt_nodedb_entry_t *peer = bcast ? NULL : db_find(n, to);
    bool pki = !bcast && n->has_key && to != n->num && peer && peer->has_key && d->portnum != meshtastic_PortNum_NODEINFO_APP &&
               d->portnum != meshtastic_PortNum_ROUTING_APP && d->portnum != meshtastic_PortNum_POSITION_APP &&
               d->portnum != PORT_TRACEROUTE;
    if (id == 0) id = mt_packet_id_next(&n->idst, rnd(n));

    size_t blen;
    uint8_t chan_byte;
    if (pki) {
        size_t olen = 0;
        if ((size_t)plen + MT_PKI_OVERHEAD > sizeof(body)) return MT_NODE_ERR_TOO_LARGE;
        if (mt_pki_encrypt(n->priv, peer->public_key, n->num, id, rnd(n), plain, (size_t)plen, body, sizeof(body), &olen) !=
            MT_PKI_OK)
            return MT_NODE_ERR_CRYPTO;
        blen = olen;
        chan_byte = 0;
    } else {
        if (n->ch.key_len == 0) {
            memcpy(body, plain, (size_t)plen);
        } else if (mt_ctr_crypt(n->ch.key, n->ch.key_len, id, n->num, 0, plain, body, (size_t)plen) != 0) {
            return MT_NODE_ERR_CRYPTO;
        }
        blen = (size_t)plen;
        chan_byte = n->ch.hash;
    }

    mt_header_t h = {0};
    h.to = to;
    h.from = n->num;
    h.id = id;
    h.hop_limit = hop_limit;
    h.hop_start = hop_limit;
    h.want_ack = want_ack;
    h.channel = chan_byte;
    h.next_hop = MT_NO_NEXT_HOP;
    h.relay_node = mt_node_relay_byte(n->num);

    uint8_t frame[FRAME_MAX];
    if (mt_header_pack(&h, frame) != MT_HEADER_OK) return MT_NODE_ERR_ARG;
    memcpy(frame + MT_HEADER_LEN, body, blen);
    size_t flen = MT_HEADER_LEN + blen;

    int slot = -1;
    if (want_ack) { /* direct messages wait for a real ACK; broadcasts stop when a relay is heard (implicit ACK) */
        for (int i = 0; i < MT_NODE_PENDING_ACKS; i++)
            if (!n->pend[i].active) { slot = i; break; }
        if (slot < 0) return MT_NODE_ERR_BUSY;
    }
    int rc = q_add(n, frame, flen, now_ms + mt_flood_tx_delay_ms(n->plan.slot_time_ms, 0.0f, rnd(n)), n->num, id, false,
                   hop_limit);
    if (rc != MT_NODE_OK) return rc;
    (void)mt_dedup_note_sent(&n->dedup, now_ms, &h);
    if (slot >= 0) {
        pending_t *p = &n->pend[slot];
        p->active = true;
        p->id = id;
        p->to = to;
        memcpy(p->frame, frame, flen);
        p->len = (uint16_t)flen;
        mt_retx_start(&p->r, MT_NUM_RELIABLE_RETX, now_ms, retx_wait(n, flen));
    }
    if (id_out) *id_out = id;
    return MT_NODE_OK;
}

static int send_ack(mt_node_t *n, uint32_t now_ms, uint32_t to, uint32_t req_id, meshtastic_Routing_Error err, uint8_t hops)
{
    meshtastic_Routing r = meshtastic_Routing_init_zero;
    r.which_variant = meshtastic_Routing_error_reason_tag;
    r.error_reason = err;
    meshtastic_Data d = meshtastic_Data_init_zero;
    d.portnum = meshtastic_PortNum_ROUTING_APP;
    d.request_id = req_id;
    int l = pb_enc(meshtastic_Routing_fields, &r, d.payload.bytes, sizeof(d.payload.bytes));
    if (l < 0) return MT_NODE_ERR_ARG;
    d.payload.size = (pb_size_t)l;
    n->stats.acks_sent++;
    return send_data(n, now_ms, to, &d, false, 0, hops, NULL);
}

/* RoutingModule::getHopLimitForResponse() with our configured hop limit. */
static uint8_t response_hops(const mt_node_t *n, const mt_header_t *h)
{
    int used = mt_header_hops_away(h);
    uint8_t cfgh = default_hops(n);
    if (used >= 0) {
        if (used > (int)cfgh) return (uint8_t)used;
        if (h->hop_start == 0) return 0;
        if (used + 2 < (int)cfgh) return (uint8_t)(used + 2);
    }
    return cfgh;
}

int mt_node_send_nodeinfo(mt_node_t *n, uint32_t now_ms, uint32_t to, bool want_response)
{
    if (!n) return MT_NODE_ERR_ARG;
    meshtastic_User u;
    fill_user_self(n, &u);
    meshtastic_Data d = meshtastic_Data_init_zero;
    d.portnum = meshtastic_PortNum_NODEINFO_APP;
    d.want_response = want_response;
    int l = pb_enc(meshtastic_User_fields, &u, d.payload.bytes, sizeof(d.payload.bytes));
    if (l < 0) return MT_NODE_ERR_ARG;
    d.payload.size = (pb_size_t)l;
    return send_data(n, now_ms, to, &d, false, 0, default_hops(n), NULL);
}

int mt_node_send_text(mt_node_t *n, uint32_t now_ms, uint32_t to, const char *text, size_t text_len, bool want_ack,
                      uint32_t *id_out)
{
    if (!n || !text || text_len == 0 || to == 0) return MT_NODE_ERR_ARG;
    if (text_len > MT_NODE_MAX_TEXT || text_len > DATA_PAYLOAD_MAX) return MT_NODE_ERR_TOO_LARGE;
    meshtastic_Data d = meshtastic_Data_init_zero;
    d.portnum = meshtastic_PortNum_TEXT_MESSAGE_APP;
    memcpy(d.payload.bytes, text, text_len);
    d.payload.size = (pb_size_t)text_len;
    return send_data(n, now_ms, to, &d, want_ack, 0, default_hops(n), id_out);
}

int mt_node_to_radio(mt_node_t *n, uint32_t now_ms, const uint8_t *buf, size_t len)
{
    if (!n || !buf) return MT_NODE_ERR_ARG;
    memset(&n->tr, 0, sizeof(n->tr));
    if (!pb_dec(meshtastic_ToRadio_fields, &n->tr, buf, len)) return MT_NODE_ERR_DECODE;
    if (n->tr.which_payload_variant == meshtastic_ToRadio_want_config_id_tag) {
        emit_config_dump(n, now_ms, n->tr.want_config_id);
        return MT_NODE_OK;
    }
    if (n->tr.which_payload_variant == meshtastic_ToRadio_packet_tag) {
        const meshtastic_MeshPacket *p = &n->tr.packet;
        if (p->which_payload_variant != meshtastic_MeshPacket_decoded_tag) return MT_NODE_ERR_ARG;
        if (p->decoded.portnum == meshtastic_PortNum_UNKNOWN_APP || p->to == 0) return MT_NODE_ERR_ARG;
        uint8_t hops = p->hop_limit ? (p->hop_limit > MT_HOP_MAX ? MT_HOP_MAX : p->hop_limit) : default_hops(n);
        return send_data(n, now_ms, p->to, &p->decoded, p->want_ack, p->id, hops, NULL);
    }
    return MT_NODE_OK;
}

/* ------------------------------------------------------------ node db learning */

static bool key_is_acceptable(const mt_node_t *n, const uint8_t *k)
{
    if (mt_x25519_is_weak_point(k)) return false;
    if (n->has_key && memcmp(k, n->pub, 32) == 0) return false; /* someone advertising our own key */
    return true;
}

/* NodeDB::updateUser(): a stored key is never replaced; a NodeInfo whose key differs is dropped. Returns true if applied. */
static bool learn_user(mt_node_t *n, mt_nodedb_entry_t *e, const meshtastic_User *u)
{
    if (u->long_name[0] == 0 && u->short_name[0] == 0) return false;
    bool new_key = u->public_key.size == 32;
    if (u->public_key.size != 0 && u->public_key.size != 32) return false;
    if (e->has_key) {
        if (!new_key || memcmp(u->public_key.bytes, e->public_key, 32) != 0) return false;
    } else if (new_key) {
        if (!key_is_acceptable(n, u->public_key.bytes)) return false;
        e->has_key = true;
        memcpy(e->public_key, u->public_key.bytes, 32);
    }
    e->has_user = true;
    copy_str(e->long_name, sizeof(e->long_name), u->long_name);
    copy_str(e->short_name, sizeof(e->short_name), u->short_name);
    e->hw_model = (uint32_t)u->hw_model;
    e->role = (uint32_t)u->role;
    return true;
}

static void learn_position(mt_nodedb_entry_t *e, const meshtastic_Position *p)
{
    if (!p->has_latitude_i || !p->has_longitude_i) return;
    if (p->latitude_i < -900000000 || p->latitude_i > 900000000 || p->longitude_i < -1800000000 ||
        p->longitude_i > 1800000000)
        return;
    e->has_position = true;
    e->lat_i = p->latitude_i;
    e->lon_i = p->longitude_i;
    e->has_altitude = p->has_altitude;
    e->altitude_m = p->has_altitude ? p->altitude : 0;
}

/* ---------------------------------------------------------------- receive */

typedef enum { DEC_OK, DEC_NO_CHANNEL, DEC_BAD, DEC_UNKNOWN_PUBKEY } dec_result_t;

static dec_result_t decode_payload(mt_node_t *n, const mt_header_t *h, const uint8_t *pl, size_t plen, meshtastic_Data *d,
                                   bool *pki)
{
    uint8_t buf[PAYLOAD_MAX];
    *pki = false;
    bool pki_candidate = h->channel == 0 && h->to == n->num && !mt_is_broadcast(h->to) && plen > MT_PKI_OVERHEAD;
    if (pki_candidate) {
        const mt_nodedb_entry_t *peer = db_find(n, h->from);
        if (peer && peer->has_key && n->has_key) {
            size_t olen = 0;
            if (mt_pki_decrypt(n->priv, peer->public_key, h->from, h->id, pl, plen, buf, sizeof(buf), &olen) == MT_PKI_OK) {
                memset(d, 0, sizeof(*d));
                if (pb_dec(meshtastic_Data_fields, d, buf, olen) && d->portnum != meshtastic_PortNum_UNKNOWN_APP) {
                    *pki = true;
                    return DEC_OK;
                }
                return DEC_BAD;
            }
        } else if (n->ch.hash != 0) {
            return DEC_UNKNOWN_PUBKEY;
        }
    }
    if (h->channel != n->ch.hash) return DEC_NO_CHANNEL;
    if (plen > PAYLOAD_MAX) return DEC_BAD;
    if (n->ch.key_len == 0) memcpy(buf, pl, plen);
    else if (mt_ctr_crypt(n->ch.key, n->ch.key_len, h->id, h->from, 0, pl, buf, plen) != 0) return DEC_BAD;
    memset(d, 0, sizeof(*d));
    if (!pb_dec(meshtastic_Data_fields, d, buf, plen) || d->portnum == meshtastic_PortNum_UNKNOWN_APP) return DEC_BAD;
    if (h->to == n->num && d->portnum == meshtastic_PortNum_TEXT_MESSAGE_APP && !n->cfg.accept_legacy_dm) return DEC_BAD;
    return DEC_OK;
}

static void maybe_relay(mt_node_t *n, uint32_t now_ms, const mt_header_t *h, const uint8_t *frame, size_t len, float snr,
                        bool replace)
{
    mt_header_t out;
    mt_flood_hint_t hint = {false, 0};
    if (mt_flood_decide(&n->fcfg, h, &hint, &out) != MT_FLOOD_REBROADCAST) return;
    if (replace) {
        txq_t *old = q_find(n, h->from, h->id);
        if (old) old->used = false;
    }
    uint8_t copy[FRAME_MAX];
    if (mt_header_pack(&out, copy) != MT_HEADER_OK) return;
    memcpy(copy + MT_HEADER_LEN, frame + MT_HEADER_LEN, len - MT_HEADER_LEN);
    uint32_t due = now_ms + mt_flood_rebroadcast_delay_ms(n->cfg.role, n->plan.slot_time_ms, snr, rnd(n));
    if (q_add(n, copy, len, due, h->from, h->id, true, out.hop_limit) == MT_NODE_OK) {
        (void)mt_dedup_note_sent(&n->dedup, now_ms, &out);
        n->stats.relayed++;
    }
}

static void stop_pending(mt_node_t *n, uint32_t id)
{
    for (int i = 0; i < MT_NODE_PENDING_ACKS; i++)
        if (n->pend[i].active && n->pend[i].id == id) {
            mt_retx_stop(&n->pend[i].r);
            n->pend[i].active = false;
        }
}

mt_rx_result_t mt_node_rx(mt_node_t *n, uint32_t now_ms, const uint8_t *frame, size_t len, float snr_db, int rssi_dbm)
{
    if (!n || !frame) return MT_RX_ARG;
    n->stats.rx_frames++;
    mt_header_t h;
    if (mt_header_unpack_rx(frame, len, &h) != MT_HEADER_OK) {
        n->stats.rx_bad++;
        return MT_RX_BAD_FRAME;
    }
    const uint8_t *pl = frame + MT_HEADER_LEN;
    size_t plen = len - MT_HEADER_LEN;

    /* Our own packet coming back from a relay. */
    if (h.from == n->num) {
        mt_dedup_result_t dr;
        (void)mt_dedup_check(&n->dedup, now_ms, &h, true, &dr);
        if (mt_retx_is_implicit_ack(n->num, &h)) {
            for (int i = 0; i < MT_NODE_PENDING_ACKS; i++)
                if (n->pend[i].active && n->pend[i].id == h.id && mt_is_broadcast(n->pend[i].to)) stop_pending(n, h.id);
        }
        return MT_RX_OWN_ECHO;
    }

    mt_dedup_result_t dr;
    bool seen = mt_dedup_check(&n->dedup, now_ms, &h, true, &dr);
    if (seen) {
        n->stats.rx_duplicates++;
        mt_flood_dup_in_t in = {0};
        in.dup = dr;
        txq_t *queued = q_find(n, h.from, h.id);
        in.in_tx_queue = queued != NULL;
        in.queued_has_lower_hop_limit = queued && queued->hop_limit < h.hop_limit;
        in.is_lora = true;
        uint32_t actions = 0;
        if (mt_flood_on_duplicate(&n->fcfg, &h, &in, &actions)) {
            if ((actions & MT_DUP_CANCEL_QUEUED) && queued) {
                queued->used = false;
                mt_dedup_remove_relayer(&n->dedup, now_ms, mt_node_relay_byte(n->num), h.from, h.id);
            }
            if ((actions & MT_DUP_CLAMP_LATE) && queued) {
                uint32_t lim = now_ms + mt_flood_late_window_ms(n->plan.slot_time_ms, snr_db);
                if ((int32_t)(queued->due_ms - lim) > 0) queued->due_ms = lim;
            }
            if (actions & (MT_DUP_REBROADCAST_AGAIN | MT_DUP_REPLACE_QUEUED))
                maybe_relay(n, now_ms, &h, frame, len, snr_db, (actions & MT_DUP_REPLACE_QUEUED) != 0);
        }
        /* The sender may have missed our ACK: answer a repeated want_ack packet for us again with a 0-hop ACK. */
        if (h.to == n->num && h.want_ack) {
            meshtastic_Data d;
            bool pki;
            if (decode_payload(n, &h, pl, plen, &d, &pki) == DEC_OK && d.request_id == 0 && d.reply_id == 0)
                (void)send_ack(n, now_ms, h.from, h.id, meshtastic_Routing_Error_NONE, 0);
        }
        return MT_RX_DUPLICATE;
    }

    meshtastic_Data d;
    bool pki = false;
    dec_result_t dec = decode_payload(n, &h, pl, plen, &d, &pki);
    if (dec == DEC_BAD) {
        n->stats.rx_bad++;
        return MT_RX_BAD_PAYLOAD;
    }
    if (dec == DEC_UNKNOWN_PUBKEY) {
        /* A PKI packet for us from a node whose key we do not have: tell it, and send our NodeInfo (ReliableRouter). */
        if (h.want_ack) (void)send_ack(n, now_ms, h.from, h.id, meshtastic_Routing_Error_PKI_UNKNOWN_PUBKEY, response_hops(n, &h));
        if (n->has_key) (void)mt_node_send_nodeinfo(n, now_ms, h.from, false);
        n->stats.rx_no_channel++;
        return MT_RX_NO_CHANNEL;
    }
    if (dec == DEC_NO_CHANNEL) {
        n->stats.rx_no_channel++;
        if (n->cfg.relay_unknown_channels) maybe_relay(n, now_ms, &h, frame, len, snr_db, false);
        return MT_RX_NO_CHANNEL;
    }

    /* Decoded. Remember the sender. */
    mt_nodedb_entry_t *e = db_touch(n, h.from);
    bool changed_info = false;
    if (e) {
        bool is_new = e->last_heard_ms == 0 && !e->has_user;
        e->last_heard_ms = now_ms ? now_ms : 1;
        e->last_heard_unix = unix_now(n, now_ms);
        e->snr = snr_db;
        int hops = mt_header_hops_away(&h);
        if (hops >= 0) {
            e->has_hops = true;
            e->hops_away = (uint8_t)hops;
        }
        changed_info = is_new;
    }

    if (e && d.portnum == meshtastic_PortNum_NODEINFO_APP) {
        meshtastic_User u;
        memset(&u, 0, sizeof(u));
        if (pb_dec(meshtastic_User_fields, &u, d.payload.bytes, d.payload.size) && learn_user(n, e, &u)) changed_info = true;
        if (d.want_response && n->has_key) (void)mt_node_send_nodeinfo(n, now_ms, h.from, false);
    } else if (e && d.portnum == meshtastic_PortNum_POSITION_APP) {
        meshtastic_Position p;
        memset(&p, 0, sizeof(p));
        if (pb_dec(meshtastic_Position_fields, &p, d.payload.bytes, d.payload.size)) {
            learn_position(e, &p);
            changed_info = true;
        }
    } else if (d.portnum == meshtastic_PortNum_ROUTING_APP && h.to == n->num) {
        meshtastic_Routing r;
        memset(&r, 0, sizeof(r));
        if (d.request_id && pb_dec(meshtastic_Routing_fields, &r, d.payload.bytes, d.payload.size)) stop_pending(n, d.request_id);
    }

    if (changed_info && e) emit_entry_nodeinfo(n, e);
    if (h.to == n->num || mt_is_broadcast(h.to)) emit_packet(n, now_ms, &h, &d, snr_db, rssi_dbm, pki);

    /* ACK a want_ack packet for us (ReliableRouter::sniffReceived). */
    if (h.to == n->num && h.want_ack && d.request_id == 0 && d.reply_id == 0)
        (void)send_ack(n, now_ms, h.from, h.id, meshtastic_Routing_Error_NONE, response_hops(n, &h));

    maybe_relay(n, now_ms, &h, frame, len, snr_db, false);
    return MT_RX_OK;
}

/* ------------------------------------------------------------------ timing */

void mt_node_tick(mt_node_t *n, uint32_t now_ms)
{
    if (!n) return;
    if (n->ni_armed && time_reached(now_ms, n->ni_due_ms)) {
        (void)mt_node_send_nodeinfo(n, now_ms, MT_BROADCAST, !n->ni_sent_once);
        n->ni_sent_once = true;
        if (n->cfg.nodeinfo_interval_ms) n->ni_due_ms = now_ms + n->cfg.nodeinfo_interval_ms;
        else n->ni_armed = false;
    }
    for (int i = 0; i < MT_NODE_PENDING_ACKS; i++) {
        pending_t *p = &n->pend[i];
        if (!p->active) continue;
        bool bcast = mt_is_broadcast(p->to);
        mt_retx_action_t a = mt_retx_poll(&p->r, now_ms, bcast, retx_wait(n, p->len));
        if (a == MT_RETX_RESEND || a == MT_RETX_RESEND_FLOOD) {
            mt_header_t h;
            if (mt_header_unpack(p->frame, p->len, &h) == MT_HEADER_OK &&
                q_add(n, p->frame, p->len, now_ms + mt_flood_tx_delay_ms(n->plan.slot_time_ms, 0.0f, rnd(n)), h.from, h.id, false,
                      h.hop_limit) == MT_NODE_OK)
                n->stats.retransmissions++;
        } else if (a == MT_RETX_GIVE_UP) {
            p->active = false;
            n->stats.give_ups++;
            /* Report it like the firmware: a Routing error addressed to us from the destination, request_id = our id. */
            mt_header_t h = {0};
            h.from = p->to;
            h.to = n->num;
            h.id = 0;
            meshtastic_Data d = meshtastic_Data_init_zero;
            d.portnum = meshtastic_PortNum_ROUTING_APP;
            d.request_id = p->id;
            meshtastic_Routing r = meshtastic_Routing_init_zero;
            r.which_variant = meshtastic_Routing_error_reason_tag;
            r.error_reason = meshtastic_Routing_Error_MAX_RETRANSMIT;
            int l = pb_enc(meshtastic_Routing_fields, &r, d.payload.bytes, sizeof(d.payload.bytes));
            if (l > 0) {
                d.payload.size = (pb_size_t)l;
                emit_packet(n, now_ms, &h, &d, 0.0f, 0, false);
            }
        }
    }
}

int mt_node_poll_tx(mt_node_t *n, uint32_t now_ms, uint8_t *out, size_t cap, size_t *len)
{
    if (!n || !out || !len) return 0;
    txq_t *best = NULL;
    for (int i = 0; i < MT_NODE_TX_QUEUE; i++) {
        txq_t *e = &n->q[i];
        if (!e->used || !time_reached(now_ms, e->due_ms)) continue;
        if (!best || (int32_t)(best->due_ms - e->due_ms) > 0) best = e;
    }
    if (!best || cap < best->len) return 0;
    memcpy(out, best->frame, best->len);
    *len = best->len;
    best->used = false;
    n->stats.tx_frames++;
    return 1;
}

void mt_node_tx_done(mt_node_t *n, uint32_t airtime_ms_busy)
{
    if (!n) return;
    for (int i = 0; i < MT_NODE_PENDING_ACKS; i++)
        if (n->pend[i].active) mt_retx_defer(&n->pend[i].r, airtime_ms_busy);
}

uint32_t mt_node_next_wake_ms(const mt_node_t *n, uint32_t now_ms)
{
    uint32_t best = UINT32_MAX;
    if (!n) return best;
#define CONSIDER(t) do { uint32_t w = time_reached(now_ms, (t)) ? 0u : (uint32_t)((t) - now_ms); if (w < best) best = w; } while (0)
    for (int i = 0; i < MT_NODE_TX_QUEUE; i++)
        if (n->q[i].used) CONSIDER(n->q[i].due_ms);
    if (n->ni_armed) CONSIDER(n->ni_due_ms);
#undef CONSIDER
    for (int i = 0; i < MT_NODE_PENDING_ACKS; i++)
        if (n->pend[i].active) {
            uint32_t w = mt_retx_wait_ms(&n->pend[i].r, now_ms);
            if (w < best) best = w;
        }
    return best;
}

/* ------------------------------------------------------------ lifecycle */

void mt_node_config_defaults(mt_node_config_t *cfg)
{
    memset(cfg, 0, sizeof(*cfg));
    cfg->preset = MT_PRESET_LONG_FAST;
    cfg->psk[0] = 1;
    cfg->psk_len = 1;
    cfg->hop_limit = MT_HOP_RELIABLE;
    cfg->role = MT_ROLE_CLIENT;
    cfg->rebroadcast_mode = MT_REBROADCAST_ALL;
    cfg->relay_unknown_channels = true;
    cfg->accept_legacy_dm = true;
    cfg->nodeinfo_first_ms = 10000;
    cfg->nodeinfo_interval_ms = 3u * 60u * 60u * 1000u;
}

int mt_node_make_keypair(const uint8_t r[32], uint8_t priv[32], uint8_t pub[32])
{
    uint8_t p[32];
    memcpy(p, r, 32);
    if (mt_x25519_public_key(pub, p) != 0) {
        memset(p, 0, 32);
        return -1;
    }
    memcpy(priv, p, 32);
    memset(p, 0, 32);
    return 0;
}

mt_node_t *mt_node_create(const mt_node_config_t *cfg)
{
    if (!cfg || !cfg->random32 || !cfg->history || cfg->history_capacity < MT_DEDUP_MIN_CAPACITY) return NULL;
    if (cfg->db_capacity && !cfg->db) return NULL;
    if (cfg->psk_len > MT_PSK_MAX) return NULL;
    mt_node_t *n = calloc(1, sizeof(*n));
    if (!n) return NULL;
    n->cfg = *cfg;
    if (n->cfg.hop_limit == 0 || n->cfg.hop_limit > MT_HOP_MAX) n->cfg.hop_limit = MT_HOP_RELIABLE;
    n->cfg.channel_name[MT_NODE_CHANNEL_NAME_LEN - 1] = 0;
    n->cfg.long_name[MT_NODE_LONG_NAME_LEN - 1] = 0;
    n->cfg.short_name[MT_NODE_SHORT_NAME_LEN - 1] = 0;
    memset(n->cfg.private_key, 0, sizeof(n->cfg.private_key)); /* the working copy is n->priv */

    n->num = ((uint32_t)cfg->mac[2] << 24) | ((uint32_t)cfg->mac[3] << 16) | ((uint32_t)cfg->mac[4] << 8) | cfg->mac[5];
    if (n->num < 4 || n->num == MT_BROADCAST) n->num = 4u + (rnd(n) & 0x7fffffffu);

    if (n->cfg.long_name[0]) copy_str(n->long_name, sizeof(n->long_name), n->cfg.long_name);
    else snprintf(n->long_name, sizeof(n->long_name), "Meshtastic %04x", (unsigned)(n->num & 0xffffu));
    if (n->cfg.short_name[0]) copy_str(n->short_name, sizeof(n->short_name), n->cfg.short_name);
    else snprintf(n->short_name, sizeof(n->short_name), "%04x", (unsigned)(n->num & 0xffffu));

    if (cfg->has_private_key) {
        memcpy(n->priv, cfg->private_key, 32);
        if (mt_x25519_public_key(n->pub, n->priv) == 0) n->has_key = true;
        else memset(n->priv, 0, 32);
    }

    if (mt_channel_derive(&n->ch, n->cfg.channel_name, n->cfg.preset, n->cfg.psk, n->cfg.psk_len) != 0 ||
        mt_radio_plan(mt_region_us(), n->cfg.preset, n->cfg.channel_name, 0, 0, n->cfg.tx_power_dbm, false, &n->plan) != 0 ||
        mt_dedup_init(&n->dedup, n->cfg.history, n->cfg.history_capacity, n->num, 0) != 0) {
        free(n);
        return NULL;
    }
    n->fcfg.our_node = n->num;
    n->fcfg.role = n->cfg.role;
    n->fcfg.mode = n->cfg.rebroadcast_mode;
    mt_packet_id_init(&n->idst, rnd(n));
    return n;
}

void mt_node_destroy(mt_node_t *n)
{
    if (!n) return;
    memset(n->priv, 0, sizeof(n->priv));
    memset(&n->ch, 0, sizeof(n->ch));
    free(n);
}

void mt_node_start(mt_node_t *n, uint32_t now_ms)
{
    if (!n) return;
    n->ni_armed = true;
    n->ni_sent_once = false;
    n->ni_due_ms = now_ms + n->cfg.nodeinfo_first_ms;
}

void mt_node_set_unix_time(mt_node_t *n, uint32_t now_ms, uint32_t unix_s)
{
    if (!n) return;
    n->unix_known = true;
    n->unix_base_s = unix_s;
    n->unix_base_ms = now_ms;
}

const mt_radio_plan_t *mt_node_radio_plan(const mt_node_t *n) { return n ? &n->plan : NULL; }
uint32_t mt_node_num(const mt_node_t *n) { return n ? n->num : 0; }
const char *mt_node_long_name(const mt_node_t *n) { return n ? n->long_name : ""; }
const char *mt_node_short_name(const mt_node_t *n) { return n ? n->short_name : ""; }
const uint8_t *mt_node_public_key(const mt_node_t *n) { return (n && n->has_key) ? n->pub : NULL; }

uint32_t mt_node_db_count(const mt_node_t *n)
{
    uint32_t c = 0;
    if (!n || !n->cfg.db) return 0;
    for (uint32_t i = 0; i < n->cfg.db_capacity; i++) c += n->cfg.db[i].num != 0;
    return c;
}

const mt_nodedb_entry_t *mt_node_db_find(const mt_node_t *n, uint32_t num) { return n ? db_find(n, num) : NULL; }

void mt_node_stats(const mt_node_t *n, mt_node_stats_t *out)
{
    if (n && out) *out = n->stats;
}
