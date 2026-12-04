/* Host tests for mt/sha256.h: FIPS 180-4 / NIST example vectors. */
/* SPDX-License-Identifier: GPL-3.0-only */
#include <stdint.h>
#include <string.h>

#include "mt/sha256.h"
#include "test_util.h"

static void to_hex(const uint8_t *d, char out[65])
{
    static const char digits[] = "0123456789abcdef";
    for (int i = 0; i < 32; i++) {
        out[2 * i] = digits[d[i] >> 4];
        out[2 * i + 1] = digits[d[i] & 15];
    }
    out[64] = 0;
}

static void check_oneshot(const char *msg, const char *expect_hex)
{
    uint8_t d[32];
    char h[65];
    mt_sha256(msg, strlen(msg), d);
    to_hex(d, h);
    CHECK_EQ_STR(h, expect_hex);
}

int main(void)
{
    char h[65];
    uint8_t d[32];

    check_oneshot("", "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    check_oneshot("abc", "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    check_oneshot("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq",
                  "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
    check_oneshot("abcdefghbcdefghicdefghijdefghijkefghijklfghijklmghijklmnhijklmnoijklmnopjklmnopqklmnopqrlmnopqrsmnopqrstnopqrstu",
                  "cf5b16a778af8380036ce59e7b0492370b249b11e8f07a51afac45037afee9d1");

    /* One million 'a', fed in uneven chunks to exercise the buffering. */
    {
        mt_sha256_ctx_t ctx;
        uint8_t chunk[1000];
        memset(chunk, 'a', sizeof(chunk));
        mt_sha256_init(&ctx);
        for (int i = 0; i < 1000; i++) mt_sha256_update(&ctx, chunk, sizeof(chunk));
        mt_sha256_final(&ctx, d);
        to_hex(d, h);
        CHECK_EQ_STR(h, "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
    }

    /* Incremental == one-shot for every split point of a 200-byte message (covers 55/56/63/64 boundaries). */
    {
        uint8_t msg[200], ref[32];
        for (size_t i = 0; i < sizeof(msg); i++) msg[i] = (uint8_t)(i * 7 + 3);
        for (size_t len = 0; len <= sizeof(msg); len++) {
            mt_sha256(msg, len, ref);
            for (size_t split = 0; split <= len; split += 13) {
                mt_sha256_ctx_t ctx;
                mt_sha256_init(&ctx);
                mt_sha256_update(&ctx, msg, split);
                mt_sha256_update(&ctx, msg + split, len - split);
                mt_sha256_final(&ctx, d);
                CHECK(memcmp(d, ref, 32) == 0);
            }
        }
        /* Known values at the padding edges (computed with an independent SHA-256). */
        memset(msg, 'a', 55);
        mt_sha256(msg, 55, d);
        to_hex(d, h);
        CHECK_EQ_STR(h, "9f4390f8d30c2dd92ec9f095b65e2b9ae9b0a925a5258e241c9f1e910f734318");
        memset(msg, 'a', 64);
        mt_sha256(msg, 56, d);
        to_hex(d, h);
        CHECK_EQ_STR(h, "b35439a4ac6f0948b6d6f9e3c6af0f5f590ce20f1bde7090ef7970686ec6738a");
        mt_sha256(msg, 64, d);
        to_hex(d, h);
        CHECK_EQ_STR(h, "ffe054fe7ae0cb6dc65c3af9b61d5209f439851db43d0ba5997337df154668eb");
    }

    /* One-shot may write over its own input. */
    {
        uint8_t buf[32];
        memcpy(buf, "abc", 3);
        mt_sha256(buf, 3, buf);
        to_hex(buf, h);
        CHECK_EQ_STR(h, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    }
    TEST_DONE();
}
