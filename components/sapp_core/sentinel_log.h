/*
 * Log ring and "last words" block - pure C, no ESP-IDF.
 *
 * Two users share the byte ring:
 *   - the live log: 16 KiB in PSRAM, read by the console `log` command;
 *   - the crash block: a small ring plus a header, kept in RTC_NOINIT memory so it
 *     survives a panic or watchdog reset. The block is kept valid after every
 *     append (see sn_cl_append), because on a panic there is no code that can be
 *     relied on to seal it afterwards.
 *
 * Anything else may write over RTC memory between two launcher runs (a firmware the
 * launcher started, or noise after a power loss), so a block is only trusted when
 * its magic, its header checksum and the checksum of its data all agree.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ------------------------------------------------------------- byte ring */

typedef struct {
    uint8_t *buf;
    uint32_t cap;
    uint32_t head;      /* next write position */
    uint32_t total;     /* bytes ever written, saturating */
    uint32_t sum;       /* sum of the bytes currently in buf (unused slots count as 0) */
} sn_ring_t;

/* `buf` must be zeroed if sum is to be meaningful. */
void sn_ring_init(sn_ring_t *r, uint8_t *buf, uint32_t cap);
void sn_ring_put(sn_ring_t *r, const void *data, uint32_t n);
/* Bytes currently held: min(total, cap). */
uint32_t sn_ring_len(const sn_ring_t *r);
/*
 * Copy the newest `lines` lines (all of them for UINT32_MAX) into `out` as text, NUL
 * terminated, oldest first. A first line cut off by wrap-around is dropped. When `out`
 * is too small the oldest of those lines are left out. Returns the length without the NUL.
 */
uint32_t sn_ring_tail_lines(const sn_ring_t *r, uint32_t lines, char *out, uint32_t outcap);

/* ----------------------------------------------------------- crash block */

#define SN_CL_MAGIC     0x32474C43u         /* "CLG2" little-endian: the block with an owner */
#define SN_CL_DATA      2048u               /* ring bytes in a block */
#define SN_CL_PHASE_LEN 32

typedef struct {
    uint32_t magic;
    uint32_t length;        /* bytes of log held: min(total, SN_CL_DATA) */
    uint32_t head;
    uint32_t total;
    uint32_t sum;           /* sum of data[] */
    uint32_t reason;        /* esp_reset_reason_t when kept; 0 while live */
    uint32_t owner;         /* who wrote it: sn_cl_owner() of the image's project name */
    char phase[SN_CL_PHASE_LEN];
    uint32_t check;         /* FNV-1a of every header field above */
} sn_cl_hdr_t;

typedef struct {
    sn_cl_hdr_t h;
    uint8_t data[SN_CL_DATA];
} sn_cl_block_t;

/* Empty, valid block with phase `phase` (may be NULL). */
void sn_cl_init(sn_cl_block_t *b, const char *phase);
/* Append log text. A no-op on a block that is not valid. Keeps the block valid. */
void sn_cl_append(sn_cl_block_t *b, const char *text, uint32_t n);
void sn_cl_set_phase(sn_cl_block_t *b, const char *phase);
/* Magic, header checksum, field ranges and the checksum of the data all agree. */
bool sn_cl_valid(const sn_cl_block_t *b);
/* Make the block unusable. */
void sn_cl_invalidate(sn_cl_block_t *b);
/* Log text, oldest first, as sn_ring_tail_lines. */
uint32_t sn_cl_text(const sn_cl_block_t *b, char *out, uint32_t outcap);

typedef enum {
    SN_CL_NONE = 0,     /* nothing kept */
    SN_CL_NEW,          /* `live` was copied into `kept` */
    SN_CL_OLD,          /* `kept` from an earlier run is still good */
} sn_cl_boot_t;

/*
 * Start-of-run decision. `live` is what the previous run left behind, `kept` what an
 * earlier run saved; both are untrusted. If `crashed` (the reset was a panic or
 * watchdog) and `live` is valid it is copied to `kept` with `reason`. Otherwise a
 * valid `kept` stays. Anything invalid is invalidated. `live` is reset to an empty
 * block (phase "boot") in every case.
 *
 * Only blocks of `owner` count. A firmware the launcher starts may keep the same blocks
 * in the same RTC memory (sentinel-apps does): its crash is not the launcher's.
 */
sn_cl_boot_t sn_cl_boot(sn_cl_block_t *live, sn_cl_block_t *kept, bool crashed, uint32_t reason, uint32_t owner);

/* An owner tag for sn_cl_boot(): FNV-1a of the image's project name. */
uint32_t sn_cl_owner(const char *project);

#ifdef __cplusplus
}
#endif
