/* Tab5 on-board LoRa module driver (C API): probe, configure from an mt_core radio plan, receive, transmit.
 * SPDX-License-Identifier: GPL-3.0-only
 *
 * Exactly one module is fitted on the Tab5's Stamp pads: a Core2021-HF (LR2021) or an E22-900M22S (SX1262). mt_radio_open()
 * finds out which. Drives them through RadioLib (MIT, third_party/RadioLib) on SPI2 with the pins below. There is no
 * RESET line. North America (US 902-928 MHz) only: the plan comes from mt_core. */
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "mt/region.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    MT_RADIO_NONE = 0,
    MT_RADIO_SX1262 = 1, /* E22-900M22S, 1.8 V TCXO on DIO3 (retried without TCXO if it does not start) */
    MT_RADIO_LR2021 = 2  /* Core2021-HF, crystal (retried with a 1.6 V TCXO if it does not start) */
} mt_radio_chip_t;

/* Error codes (negative). RadioLib's own code is available from mt_radio_last_error(). */
#define MT_RADIO_OK 0
#define MT_RADIO_ERR_ARG (-1)
#define MT_RADIO_ERR_NOT_FOUND (-2) /* no module answered on the pins */
#define MT_RADIO_ERR_INIT (-3)      /* a module answered but would not start */
#define MT_RADIO_ERR_CONFIG (-4)
#define MT_RADIO_ERR_TX (-5)        /* transmit failed */
#define MT_RADIO_ERR_TIMEOUT (-6)   /* the TX-done interrupt did not come in time */
#define MT_RADIO_ERR_RX (-7)        /* bad receive (length 0 or over 255, read error) */

typedef struct {
    int sck, miso, mosi, nss; /* SPI pins */
    int irq;                  /* SX1262 DIO1 / LR2021 DIO11 */
    int busy;
    int spi_host;             /* spi_host_device_t value (SPI2_HOST) */
    uint32_t spi_hz;
} mt_radio_pins_t;

typedef struct mt_radio mt_radio_t;

/* G5 SCK, G19 MISO, G18 MOSI, G33 NSS, G46 interrupt, G6 BUSY, SPI2 host, 8 MHz. */
void mt_radio_default_pins(mt_radio_pins_t *pins);

/* Probe and initialize the module (call from the task that will run the radio loop: that task is the one woken by the
 * radio interrupt). Tries the SX1262 first (RadioLib reads the SX126x version string register and fails with "chip not
 * found" when it is something else), then the LR2021 (GetVersion command). Starts with the US LongFast default plan so
 * the module is in a known state. Returns NULL and sets *err (MT_RADIO_ERR_NOT_FOUND or _INIT) when it fails;
 * every pin it touched is released again. Installs the GPIO ISR service with flags 0 first. */
mt_radio_t *mt_radio_open(const mt_radio_pins_t *pins, int *err);

/* Put the module to sleep, free the driver and release the pins. Safe on NULL. */
void mt_radio_close(mt_radio_t *r);

mt_radio_chip_t mt_radio_chip(const mt_radio_t *r);
const char *mt_radio_chip_name(mt_radio_chip_t chip); /* "none", "SX1262 (E22-900M22S)", "LR2021 (Core2021-HF)" */
int mt_radio_last_error(const mt_radio_t *r);          /* last RadioLib status code, for diagnostics */

/* Apply a plan: frequency, bandwidth, SF, CR, preamble, sync word 0x2B, CRC on, explicit header, LDRO (the chip's
 * automatic rule is the same as the plan's), TX power = the plan's, limited to what the chip can do (22 dBm). Leaves
 * the module in standby. */
int mt_radio_configure(mt_radio_t *r, const mt_radio_plan_t *plan);

/* Enter continuous receive. The interrupt wakes the task that opened the radio. */
int mt_radio_start_receive(mt_radio_t *r);

/* Sleep until a frame may have arrived or `timeout_ms` passed (the interrupt wakes it early). Returns 1 if the interrupt
 * fired, 0 on timeout. Call from the task that opened the radio. */
int mt_radio_wait(mt_radio_t *r, uint32_t timeout_ms);

/* If a frame has arrived: copy it (up to cap bytes, at most 255) to buf, store its length, SNR (dB) and RSSI (dBm), restart
 * receive, and return 1. Returns 0 when nothing is waiting (or the frame failed its CRC: counted in
 * mt_radio_crc_errors), negative on a read error. */
int mt_radio_read_frame(mt_radio_t *r, uint8_t *buf, size_t cap, size_t *len, float *snr_db, int *rssi_dbm);

/* Transmit one frame (1..255 bytes) and wait for "TX done" (at most timeout_ms), then go back to receive. Blocking. */
int mt_radio_transmit(mt_radio_t *r, const uint8_t *data, size_t len, uint32_t timeout_ms);

/* Channel activity detection: 1 if a LoRa signal is being received right now, 0 if the channel is free, negative on error.
 * Takes a few milliseconds; returns to receive afterward. */
int mt_radio_channel_busy(mt_radio_t *r);

uint32_t mt_radio_crc_errors(const mt_radio_t *r);

#ifdef __cplusplus
}
#endif
