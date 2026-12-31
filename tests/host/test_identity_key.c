// Host test of main/local/identity_key.c over a key store that can fail.
// SPDX-License-Identifier: GPL-3.0-only
#include <stdio.h>
#include <string.h>

#include "identity_key.h"

static int failed;
#define CHECK(x) do { if (!(x)) { printf("%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #x); failed++; } } while (0)

typedef struct {
    int len; /* bytes stored, 0 = none */
    uint8_t key[32];
    bool read_fails, write_fails;
    int writes;
} store_t;

static idkey_io_t rd(void *ctx, uint8_t key[32])
{
    store_t *s = ctx;
    if (s->read_fails) return IDKEY_IO_ERROR;
    if (!s->len) return IDKEY_IO_NOT_FOUND;
    if (s->len != 32) return IDKEY_IO_DAMAGED;
    memcpy(key, s->key, 32);
    return IDKEY_IO_OK;
}
static bool wr(void *ctx, const uint8_t key[32])
{
    store_t *s = ctx;
    s->writes++;
    if (s->write_fails) return false;
    memcpy(s->key, key, 32);
    s->len = 32;
    return true;
}
static bool usable(uint8_t key[32]) { return key[0] != 0xff; }
static uint8_t next_key;
static bool make(uint8_t key[32]) { memset(key, ++next_key, 32); return true; }
static const idkey_ops_t OPS = {rd, wr, usable, make};

/* The source of randomness, faked: it records the order of the calls and whether it was left on. */
static char calls[256];
static bool source_is_on;
static uint8_t raw_byte = 0x11;
static void source_on(void *ctx) { (void)ctx; strcat(calls, "on "); source_is_on = true; }
static void wait_ms(void *ctx, unsigned ms)
{
    (void)ctx;
    snprintf(calls + strlen(calls), sizeof(calls) - strlen(calls), "wait%u ", ms);
}
static void fill(void *ctx, void *out, size_t len)
{
    (void)ctx;
    snprintf(calls + strlen(calls), sizeof(calls) - strlen(calls), "%s%u ", source_is_on ? "fill" : "fill-without-source", (unsigned)len);
    memset(out, raw_byte, len);
}
static void source_off(void *ctx) { (void)ctx; strcat(calls, "off "); source_is_on = false; }
static const idkey_rng_t RNG = {source_on, wait_ms, fill, source_off};

static bool seeded_make(uint8_t key[32]) { identity_key_seed(&RNG, NULL, "id", 2, key); return true; }

static bool zero(const uint8_t k[32])
{
    static const uint8_t z[32];
    return !memcmp(k, z, 32);
}

int main(void)
{
    uint8_t priv[32], first[32];

    store_t s = {0};
    CHECK(identity_key_load(&OPS, &s, first) == IDKEY_CREATED);
    CHECK(s.len == 32 && !memcmp(s.key, first, 32));
    CHECK(identity_key_load(&OPS, &s, priv) == IDKEY_LOADED); /* a restart: the same identity */
    CHECK(!memcmp(priv, first, 32) && s.writes == 1);

    s.read_fails = true; /* a key may be there: never written over */
    memset(priv, 7, 32);
    CHECK(identity_key_load(&OPS, &s, priv) == IDKEY_UNREADABLE);
    CHECK(zero(priv) && s.writes == 1 && !memcmp(s.key, first, 32));

    store_t full = {.write_fails = true}; /* the new key cannot be stored: no key in use */
    CHECK(identity_key_load(&OPS, &full, priv) == IDKEY_UNSAVED);
    CHECK(zero(priv));
    CHECK(identity_key_notice(IDKEY_UNSAVED) && !identity_key_usable(IDKEY_UNSAVED));
    CHECK(!strcmp(identity_key_stage(IDKEY_UNSAVED), "NO ID KEY"));

    store_t cut = {.len = 16}; /* damaged: replaced, and said */
    CHECK(identity_key_load(&OPS, &cut, priv) == IDKEY_REPLACED);
    CHECK(cut.len == 32 && identity_key_notice(IDKEY_REPLACED));
    store_t bad = {.len = 32};
    memset(bad.key, 0xff, 32);
    CHECK(identity_key_load(&OPS, &bad, priv) == IDKEY_REPLACED);
    bad.len = 32;
    memset(bad.key, 0xff, 32);
    bad.write_fails = true;
    CHECK(identity_key_load(&OPS, &bad, priv) == IDKEY_UNSAVED);

    CHECK(!identity_key_notice(IDKEY_LOADED) && !identity_key_notice(IDKEY_CREATED));
    /* An existing key stays as it is, and the source of randomness (the ADC) is not touched for it. */
    const idkey_ops_t seeded = {rd, wr, usable, seeded_make};
    store_t kept = {.len = 32};
    memset(kept.key, 0x42, 32);
    calls[0] = 0;
    CHECK(identity_key_load(&seeded, &kept, priv) == IDKEY_LOADED);
    CHECK(!memcmp(priv, kept.key, 32) && kept.key[0] == 0x42 && kept.writes == 0);
    CHECK(!calls[0]);

    /* A new key: the source is on for the draw and off afterwards. */
    store_t none = {0};
    CHECK(identity_key_load(&seeded, &none, priv) == IDKEY_CREATED);
    CHECK(!strcmp(calls, "on wait10 fill64 off ") && !source_is_on);

    /* The seed depends on the random bytes and on what else goes in. */
    uint8_t a[32], b[32], c[32];
    identity_key_seed(&RNG, NULL, "id", 2, a);
    identity_key_seed(&RNG, NULL, "ie", 2, b);
    raw_byte = 0x12;
    identity_key_seed(&RNG, NULL, "id", 2, c);
    CHECK(memcmp(a, b, 32) && memcmp(a, c, 32) && !source_is_on);

    printf("identity_key: %s\n", failed ? "FAILED" : "ok");
    return failed != 0;
}
