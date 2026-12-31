/* Log ring and crash block. See sentinel_log.h. */
#include <stddef.h>
#include <string.h>
#include "sentinel_log.h"

/* ------------------------------------------------------------- byte ring */

void sn_ring_init(sn_ring_t *r, uint8_t *buf, uint32_t cap)
{
    r->buf = buf;
    r->cap = cap;
    r->head = 0;
    r->total = 0;
    r->sum = 0;
}

static void put_total(sn_ring_t *r, uint32_t n)
{
    r->total = (r->total > UINT32_MAX - n) ? UINT32_MAX : r->total + n;
}

void sn_ring_put(sn_ring_t *r, const void *data, uint32_t n)
{
    const uint8_t *p = data;
    if (!r->cap || !n) {
        return;
    }
    if (n > r->cap) {                   /* only the newest cap bytes can survive */
        put_total(r, n - r->cap);
        p += n - r->cap;
        n = r->cap;
    }
    put_total(r, n);
    for (uint32_t i = 0; i < n; i++) {
        r->sum -= r->buf[r->head];
        r->buf[r->head] = p[i];
        r->sum += p[i];
        if (++r->head == r->cap) {
            r->head = 0;
        }
    }
}

uint32_t sn_ring_len(const sn_ring_t *r)
{
    return r->total < r->cap ? r->total : r->cap;
}

/* The i-th oldest byte held. */
static uint8_t ring_at(const sn_ring_t *r, uint32_t oldest, uint32_t i)
{
    uint32_t pos = oldest + i;
    if (pos >= r->cap) {
        pos -= r->cap;
    }
    return r->buf[pos];
}

uint32_t sn_ring_tail_lines(const sn_ring_t *r, uint32_t lines, char *out, uint32_t outcap)
{
    if (!outcap) {
        return 0;
    }
    out[0] = 0;
    if (!r->cap || r->head >= r->cap) {
        return 0;
    }
    uint32_t len = sn_ring_len(r);
    bool wrapped = r->total > r->cap;
    uint32_t oldest = wrapped ? r->head : 0;
    if (!len || !lines) {
        return 0;
    }

    /* Walk back from the end, not counting the terminator of the last line. */
    uint32_t i = len, start = 0, seen = 0;
    bool found = false;
    if (ring_at(r, oldest, i - 1) == '\n') {
        i--;
    }
    while (i > 0) {
        i--;
        if (ring_at(r, oldest, i) == '\n' && ++seen == lines) {
            start = i + 1;
            found = true;
            break;
        }
    }
    if (!found && wrapped) {            /* the oldest line lost its beginning */
        uint32_t f = 0;
        while (f < len && ring_at(r, oldest, f) != '\n') {
            f++;
        }
        if (f == len) {
            return 0;
        }
        start = f + 1;
    }

    /* Leave out the oldest lines until the rest fits. */
    if (len - start > outcap - 1) {
        uint32_t s = len - (outcap - 1);
        uint32_t b = s;
        while (b < len && b > start && ring_at(r, oldest, b - 1) != '\n') {
            b++;
        }
        start = b < len ? b : s;        /* no line boundary left: a cut line beats nothing */
    }

    uint32_t n = len - start;
    for (uint32_t k = 0; k < n; k++) {
        out[k] = (char)ring_at(r, oldest, start + k);
    }
    out[n] = 0;
    return n;
}

/* ----------------------------------------------------------- crash block */

_Static_assert(offsetof(sn_cl_hdr_t, check) == 60, "sn_cl_hdr_t must have no padding before check");

static uint32_t hdr_check(const sn_cl_hdr_t *h)
{
    const uint8_t *p = (const uint8_t *)h;
    uint32_t x = 2166136261u;
    for (size_t i = 0; i < offsetof(sn_cl_hdr_t, check); i++) {
        x = (x ^ p[i]) * 16777619u;
    }
    return x;
}

static void seal(sn_cl_block_t *b)
{
    b->h.length = b->h.total < SN_CL_DATA ? b->h.total : SN_CL_DATA;
    b->h.check = hdr_check(&b->h);
}

static void copy_phase(sn_cl_block_t *b, const char *phase)
{
    memset(b->h.phase, 0, sizeof(b->h.phase));
    if (phase) {
        strncpy(b->h.phase, phase, sizeof(b->h.phase) - 1);
    }
}

void sn_cl_init(sn_cl_block_t *b, const char *phase)
{
    memset(b, 0, sizeof(*b));
    b->h.magic = SN_CL_MAGIC;
    copy_phase(b, phase);
    seal(b);
}

void sn_cl_append(sn_cl_block_t *b, const char *text, uint32_t n)
{
    if (b->h.magic != SN_CL_MAGIC || b->h.head >= SN_CL_DATA) {
        return;
    }
    sn_ring_t r = {b->data, SN_CL_DATA, b->h.head, b->h.total, b->h.sum};
    sn_ring_put(&r, text, n);
    b->h.head = r.head;
    b->h.total = r.total;
    b->h.sum = r.sum;
    seal(b);
}

void sn_cl_set_phase(sn_cl_block_t *b, const char *phase)
{
    if (b->h.magic != SN_CL_MAGIC) {
        return;
    }
    copy_phase(b, phase);
    seal(b);
}

bool sn_cl_valid(const sn_cl_block_t *b)
{
    const sn_cl_hdr_t *h = &b->h;
    if (h->magic != SN_CL_MAGIC || h->head >= SN_CL_DATA || h->phase[SN_CL_PHASE_LEN - 1] != 0) {
        return false;
    }
    if (h->length != (h->total < SN_CL_DATA ? h->total : SN_CL_DATA) || h->check != hdr_check(h)) {
        return false;
    }
    uint32_t sum = 0;
    for (uint32_t i = 0; i < SN_CL_DATA; i++) {
        sum += b->data[i];
    }
    return sum == h->sum;
}

void sn_cl_invalidate(sn_cl_block_t *b)
{
    memset(b, 0, sizeof(*b));
}

uint32_t sn_cl_text(const sn_cl_block_t *b, char *out, uint32_t outcap)
{
    if (b->h.magic != SN_CL_MAGIC || b->h.head >= SN_CL_DATA) {
        if (outcap) {
            out[0] = 0;
        }
        return 0;
    }
    sn_ring_t r = {(uint8_t *)(uintptr_t)b->data, SN_CL_DATA, b->h.head, b->h.total, b->h.sum};
    return sn_ring_tail_lines(&r, UINT32_MAX, out, outcap);
}

uint32_t sn_cl_owner(const char *project)
{
    uint32_t x = 2166136261u;
    for (const char *p = project ? project : ""; *p; p++) {
        x = (x ^ (uint8_t)*p) * 16777619u;
    }
    return x;
}

sn_cl_boot_t sn_cl_boot(sn_cl_block_t *live, sn_cl_block_t *kept, bool crashed, uint32_t reason, uint32_t owner)
{
    sn_cl_boot_t r;
    if (crashed && sn_cl_valid(live) && live->h.owner == owner) {
        memcpy(kept, live, sizeof(*kept));
        kept->h.reason = reason;
        seal(kept);
        r = SN_CL_NEW;
    } else if (sn_cl_valid(kept) && kept->h.owner == owner) {
        r = SN_CL_OLD;
    } else {
        sn_cl_invalidate(kept);
        r = SN_CL_NONE;
    }
    sn_cl_init(live, "boot");
    live->h.owner = owner;
    seal(live);
    return r;
}
