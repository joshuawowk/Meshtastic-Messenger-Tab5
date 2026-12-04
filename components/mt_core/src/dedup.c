/* Meshtastic recently-seen packet history (PacketHistory). SPDX-License-Identifier: GPL-3.0-only */
#include "mt/dedup.h"

#include <string.h>

#define HOP_HIGHEST_MASK 0x07u /* HOP_LIMIT_HIGHEST_MASK */
#define HOP_OUR_TX_MASK 0x38u  /* HOP_LIMIT_OUR_TX_MASK */
#define HOP_OUR_TX_SHIFT 3u

static unsigned highest_hop(const mt_dedup_entry_t *e)
{
    return e->hop_bits & HOP_HIGHEST_MASK;
}

static void set_highest_hop(mt_dedup_entry_t *e, unsigned v)
{
    e->hop_bits = (uint8_t)((e->hop_bits & ~HOP_HIGHEST_MASK) | (v & HOP_HIGHEST_MASK));
}

static unsigned our_tx_hop(const mt_dedup_entry_t *e)
{
    return (e->hop_bits & HOP_OUR_TX_MASK) >> HOP_OUR_TX_SHIFT;
}

static void set_our_tx_hop(mt_dedup_entry_t *e, unsigned v)
{
    e->hop_bits = (uint8_t)((e->hop_bits & ~HOP_OUR_TX_MASK) | ((v << HOP_OUR_TX_SHIFT) & HOP_OUR_TX_MASK));
}

static bool is_empty(const mt_dedup_entry_t *e)
{
    return e->rx_ms == 0;
}

static bool is_expired(const mt_dedup_t *d, const mt_dedup_entry_t *e, uint32_t now)
{
    return d->max_age_ms != 0 && (uint32_t)(now - e->rx_ms) > d->max_age_ms;
}

static bool is_live(const mt_dedup_t *d, const mt_dedup_entry_t *e, uint32_t now)
{
    return !is_empty(e) && !is_expired(d, e, now);
}

/* PacketHistory::find. Returns the first live record for (sender, id). */
static mt_dedup_entry_t *find(const mt_dedup_t *d, uint32_t now, uint32_t sender, uint32_t id)
{
    if (sender == 0 || id == 0) return NULL;
    for (uint32_t i = 0; i < d->capacity; i++) {
        mt_dedup_entry_t *e = &d->entries[i];
        if (is_live(d, e, now) && e->id == id && e->sender == sender) return e;
    }
    return NULL;
}

/* PacketHistory::wasRelayer(relayer, record). As in the firmware there is no relayer == 0 guard here, so 0 matches an
 * unused slot; the public wrapper guards it, the fallback test below depends on the unguarded form. */
static bool entry_was_relayer(uint8_t relayer, const mt_dedup_entry_t *e, bool *sole)
{
    bool found = false, other = false;
    for (unsigned i = 0; i < MT_DEDUP_RELAYERS; i++) {
        if (e->relayed_by[i] == relayer)
            found = true;
        else if (e->relayed_by[i] != 0)
            other = true;
    }
    if (sole) *sole = found && !other;
    return found;
}

/* PacketHistory::insert: replace the record with the same key; else use the first free (empty or expired) slot;
 * else evict the record that has waited longest. */
static void insert(mt_dedup_t *d, uint32_t now, const mt_dedup_entry_t *r)
{
    mt_dedup_entry_t *target = find(d, now, r->sender, r->id);
    if (!target) {
        for (uint32_t i = 0; i < d->capacity; i++) {
            if (!is_live(d, &d->entries[i], now)) {
                target = &d->entries[i];
                break;
            }
        }
    }
    if (!target) {
        uint32_t oldest_age = 0;
        for (uint32_t i = 0; i < d->capacity; i++) {
            uint32_t age = (uint32_t)(now - d->entries[i].rx_ms); /* wrap-safe */
            if (age > oldest_age) {
                oldest_age = age;
                target = &d->entries[i];
            }
        }
        /* the firmware drops the packet when every record has age 0 (all heard this very millisecond); evicting
         * the first one instead keeps the newest packet. */
        if (!target) target = &d->entries[0];
    }
    *target = *r;
}

int mt_dedup_init(mt_dedup_t *d, mt_dedup_entry_t *storage, uint32_t capacity, uint32_t our_node, uint32_t max_age_ms)
{
    if (!d || !storage || capacity < MT_DEDUP_MIN_CAPACITY) return -1;
    d->entries = storage;
    d->capacity = capacity;
    d->max_age_ms = max_age_ms;
    d->our_node = our_node;
    d->our_relay = mt_node_relay_byte(our_node);
    memset(storage, 0, sizeof(*storage) * capacity);
    return 0;
}

void mt_dedup_clear(mt_dedup_t *d)
{
    if (d && d->entries) memset(d->entries, 0, sizeof(*d->entries) * d->capacity);
}

bool mt_dedup_check(mt_dedup_t *d, uint32_t now_ms, const mt_header_t *h, bool update, mt_dedup_result_t *res)
{
    mt_dedup_result_t local;
    if (!res) res = &local;
    memset(res, 0, sizeof(*res));
    if (!d || !d->entries || !h) return false;
    if (h->id == 0 || h->from == 0) return false; /* not a floodable packet */

    const uint8_t our = d->our_relay;
    mt_dedup_entry_t r;
    memset(&r, 0, sizeof r);
    r.id = h->id;
    r.sender = h->from;
    r.next_hop = h->next_hop;
    set_highest_hop(&r, h->hop_limit);
    bool we_will_relay = false;
    if (h->relay_node == our) {
        we_will_relay = true;
        set_our_tx_hop(&r, h->hop_limit);
        r.relayed_by[0] = h->relay_node;
    }
    r.rx_ms = now_ms ? now_ms : 1u; /* 0 marks an empty record */

    mt_dedup_entry_t *found = find(d, now_ms, r.sender, r.id);
    res->seen = found != NULL;

    if (found) {
        res->was_upgraded = highest_hop(found) < h->hop_limit;
        if (found->sender != d->our_node && found->next_hop != MT_NO_NEXT_HOP && found->next_hop != our &&
            h->next_hop == MT_NO_NEXT_HOP && entry_was_relayer(h->relay_node, found, NULL) &&
            !entry_was_relayer(our, found, NULL) && !entry_was_relayer(found->next_hop, found, NULL)) {
            res->was_fallback = true;
        }
        res->we_were_next_hop = found->next_hop == our;
    }

    if (update) {
        if (found) {
            unsigned start = we_will_relay ? 1u : 0u;
            if (!we_will_relay) {
                bool we_were_relayer = entry_was_relayer(our, found, NULL);
                int our_tx = (int)our_tx_hop(found);
                /* only learn the relayer if it heard us directly (hop_limit one lower than we sent, or equal) */
                if (we_were_relayer && ((int)h->hop_limit == our_tx || (int)h->hop_limit == our_tx - 1)) {
                    r.relayed_by[0] = h->relay_node;
                    start = 1;
                }
                set_our_tx_hop(&r, (unsigned)our_tx); /* keep the original */
            }
            /* keep the highest hop_limit ever seen so an upgrade is not lost */
            if (highest_hop(found) > highest_hop(&r)) set_highest_hop(&r, highest_hop(found));
            /* carry over the old relayers, without duplicates */
            for (unsigned i = 0; i < MT_DEDUP_RELAYERS - start; i++) {
                if (found->relayed_by[i] == 0) continue;
                bool exists = false;
                for (unsigned j = 0; j < MT_DEDUP_RELAYERS; j++) {
                    if (r.relayed_by[j] == found->relayed_by[i]) {
                        exists = true;
                        break;
                    }
                }
                if (!exists) r.relayed_by[i + start] = found->relayed_by[i];
            }
            r.next_hop = found->next_hop; /* keep the original request */
        }
        insert(d, now_ms, &r);
    }
    return res->seen;
}

bool mt_dedup_note_sent(mt_dedup_t *d, uint32_t now_ms, const mt_header_t *h)
{
    if (!d || !h) return false;
    mt_header_t copy = *h;
    copy.relay_node = d->our_relay;
    return mt_dedup_check(d, now_ms, &copy, true, NULL);
}

bool mt_dedup_was_relayer(const mt_dedup_t *d, uint32_t now_ms, uint8_t relayer, uint32_t sender, uint32_t id, bool *sole)
{
    if (sole) *sole = false;
    if (!d || !d->entries || relayer == 0) return false;
    const mt_dedup_entry_t *e = find(d, now_ms, sender, id);
    if (!e) return false;
    return entry_was_relayer(relayer, e, sole);
}

bool mt_dedup_heard_other_relay(const mt_dedup_t *d, uint32_t now_ms, uint32_t sender, uint32_t id)
{
    if (!d || !d->entries) return false;
    const mt_dedup_entry_t *e = find(d, now_ms, sender, id);
    if (!e) return false;
    for (unsigned i = 0; i < MT_DEDUP_RELAYERS; i++) {
        if (e->relayed_by[i] != 0 && e->relayed_by[i] != d->our_relay) return true;
    }
    return false;
}

void mt_dedup_remove_relayer(mt_dedup_t *d, uint32_t now_ms, uint8_t relayer, uint32_t sender, uint32_t id)
{
    if (!d || !d->entries) return;
    mt_dedup_entry_t *e = find(d, now_ms, sender, id);
    if (!e) return;
    unsigned j = 0;
    for (unsigned i = 0; i < MT_DEDUP_RELAYERS; i++) {
        if (e->relayed_by[i] != relayer) {
            e->relayed_by[j++] = e->relayed_by[i];
        } else {
            e->relayed_by[i] = 0;
        }
    }
    for (; j < MT_DEDUP_RELAYERS; j++) e->relayed_by[j] = 0;
}

uint32_t mt_dedup_count(const mt_dedup_t *d, uint32_t now_ms)
{
    if (!d || !d->entries) return 0;
    uint32_t n = 0;
    for (uint32_t i = 0; i < d->capacity; i++) {
        if (is_live(d, &d->entries[i], now_ms)) n++;
    }
    return n;
}
