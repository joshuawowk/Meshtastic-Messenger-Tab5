/* Meshtastic radio plan: modem presets, the US region, the frequency slot, LoRa airtime and the slot time.
 * Follows firmware v2.7.26.54e0d8d (src/mesh/RadioInterface.cpp, MeshRadio.h, DisplayFormatters.cpp).
 * SPDX-License-Identifier: GPL-3.0-only */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Config.LoRaConfig.ModemPreset numbers (protobufs config.proto). In firmware v2.7.26 only the nine presets
 * below LONG_FAST..LONG_TURBO (except VERY_LONG_SLOW) have PHY parameters: modemPresetToParams() sends every other
 * number (VERY_LONG_SLOW, LITE_*, NARROW_*) to the LONG_FAST parameters, and DisplayFormatters names them "Invalid". */
typedef enum {
    MT_PRESET_LONG_FAST = 0,
    MT_PRESET_LONG_SLOW = 1,
    MT_PRESET_VERY_LONG_SLOW = 2, /* deprecated, no parameters in v2.7.26 */
    MT_PRESET_MEDIUM_SLOW = 3,
    MT_PRESET_MEDIUM_FAST = 4,
    MT_PRESET_SHORT_SLOW = 5,
    MT_PRESET_SHORT_FAST = 6,
    MT_PRESET_LONG_MODERATE = 7,
    MT_PRESET_SHORT_TURBO = 8,
    MT_PRESET_LONG_TURBO = 9,
    MT_PRESET_LITE_FAST = 10,   /* no parameters in v2.7.26 */
    MT_PRESET_LITE_SLOW = 11,   /* no parameters in v2.7.26 */
    MT_PRESET_NARROW_FAST = 12, /* no parameters in v2.7.26 */
    MT_PRESET_NARROW_SLOW = 13  /* no parameters in v2.7.26 */
} mt_preset_t;

/* PHY constants (RadioInterface.h:95-103, RadioLibInterface.h:84). */
#define MT_LORA_PREAMBLE_SYMBOLS 16u /* preambleLength */
#define MT_LORA_SYNC_WORD 0x2Bu      /* RadioLib 1-byte sync word */
#define MT_LORA_MAX_PACKET 255u      /* MAX_LORA_PAYLOAD_LEN, header included */
#define MT_NUM_SYM_CAD 2u            /* NUM_SYM_CAD, used by the slot time */

/* One modem preset (sub-GHz column of modemPresetToParams). cr is the coding-rate denominator: 5 = 4/5, 8 = 4/8. */
typedef struct {
    mt_preset_t preset;
    uint32_t bw_hz; /* 125000, 250000 or 500000 */
    uint8_t sf;
    uint8_t cr;
    const char *long_name;  /* the string hashed into the slot when the channel name is empty */
    const char *short_name; /* DisplayFormatters short form */
} mt_preset_info_t;

/* The preset table entry for a preset number, or NULL when v2.7.26 has no parameters for it. The pointer is to a
 * const table (never freed). */
const mt_preset_info_t *mt_preset_info(int preset);

/* What the firmware uses for any preset number: the table entry, or the LONG_FAST entry for numbers without
 * parameters (the default branch of modemPresetToParams). Never NULL. */
const mt_preset_info_t *mt_preset_params(int preset);

/* DisplayFormatters::getModemPresetDisplayName. use_preset false returns "Custom". Numbers without parameters
 * return "Invalid" (long) or "Custom" (short), as the firmware does. Static strings, never NULL. */
const char *mt_preset_display_name(int preset, bool short_name, bool use_preset);

/* The name the firmware hashes for a channel: `name` itself when it is non-empty, otherwise the preset's long display
 * name (Channels::getName). The legacy name "Default" counts as empty (Channels::fixupChannel). NULL counts as empty.
 * Returns a pointer to `name` or to a static string; the caller owns nothing. */
const char *mt_preset_channel_name(int preset, const char *name);

/* djb2 exactly as RadioInterface.cpp hash(): h = 5381, then h = h * 33 + (unsigned char)c for every byte up to the
 * NUL, in uint32 arithmetic with wrap-around. NULL returns 5381. This is NOT the channel XOR hash of channel.h. */
uint32_t mt_djb2(const char *str);

/* A regulatory region. Frequencies are integer Hz; the firmware keeps MHz floats. */
typedef struct {
    int code;                /* Config.LoRaConfig.RegionCode */
    uint32_t freq_start_hz;
    uint32_t freq_end_hz;
    uint32_t spacing_hz;     /* gap added to the bandwidth when counting channels (0 for US) */
    uint8_t duty_cycle_pct;  /* 100 = no limit */
    uint8_t power_limit_dbm;
    bool audio_permitted;
} mt_region_t;

#define MT_REGION_US 1 /* RegionCode_US */

/* The US region: 902.0-928.0 MHz, 30 dBm, no duty-cycle limit. Static const object. */
const mt_region_t *mt_region_us(void);

/* Number of channels for a bandwidth: floor((end - start) / (spacing + bw)). 0 when the bandwidth does not fit
 * (or a pointer is NULL / bw_hz is 0). The firmware does this in float32 MHz; every bandwidth in the preset table
 * (125/250/500 kHz) is exact there, so the integer result is identical. */
uint32_t mt_region_num_channels(const mt_region_t *region, uint32_t bw_hz);

/* Zero-based slot of a channel: (channel_num_cfg ? channel_num_cfg - 1 : djb2(effective_name)) % num_channels.
 * channel_num_cfg is Config.LoRaConfig.channel_num, which is ONE-based (0 = derive from the name); a value above
 * num_channels wraps around, as in the firmware. effective_name is the already substituted name
 * (mt_preset_channel_name). Returns 0 and sets *slot0, or -1 (and leaves *slot0) when num_channels is 0 or a pointer
 * is NULL. */
int mt_region_slot(const mt_region_t *region, uint32_t bw_hz, const char *effective_name, uint32_t channel_num_cfg,
                   uint32_t *slot0);

/* Centre frequency of a zero-based slot in Hz: freq_start + bw/2 + slot * bw (the firmware's
 * freqStart + bw/2000 + slot * bw/1000 MHz). Rounding: none needed, the sum is exact in integers. The firmware's
 * float32 MHz value for every 125/250/500 kHz slot of the US band is also exact (multiples of 1/16 MHz), so no
 * drift exists to be rounded away. Returns 0 when slot >= num_channels or the region/bandwidth is invalid. The
 * configured override_frequency and frequency_offset are not applied (the caller adds them). */
uint32_t mt_region_slot_freq_hz(const mt_region_t *region, uint32_t bw_hz, uint32_t slot0);

/* Everything the radio driver needs, derived from region + preset + primary channel name + config. */
typedef struct {
    uint32_t bw_hz;
    uint8_t sf;
    uint8_t cr;               /* denominator 5..8 */
    uint8_t preamble_symbols; /* 16 */
    uint8_t sync_word;        /* 0x2B */
    bool ldro;                /* low-data-rate optimise, see mt_lora_ldro() */
    uint32_t num_channels;
    uint32_t slot0;           /* zero-based */
    uint32_t channel_num;     /* slot0 + 1, the number the firmware logs and the config uses */
    uint32_t freq_hz;
    uint32_t slot_time_ms;    /* mt_slot_time_ms() */
    int8_t tx_power_dbm;      /* before the board's PA-gain / chip clamp (RadioInterface::limitPower) */
} mt_radio_plan_t;

/* applyModemConfig() for a preset (use_preset = true) on a sub-GHz region. `channel_name` is the primary channel's
 * stored name (NULL or "" = use the preset's display name). `coding_rate_override` is Config.LoRaConfig.coding_rate:
 * 5..8 that differs from the preset's replaces it, anything else is ignored. `tx_power_cfg` is config.lora.tx_power
 * (dBm; 0 = region maximum): the result is the region's power limit when the request is 0 or above the limit (unless
 * `licensed`), and 17 when that is still 0.
 * Returns 0 and fills *out, or -1 (NULL arguments, or the preset's bandwidth does not fit the region: the firmware
 * would fall back to LONG_FAST, the caller must pick another preset). */
int mt_radio_plan(const mt_region_t *region, int preset, const char *channel_name, uint32_t channel_num_cfg,
                  uint8_t coding_rate_override, int8_t tx_power_cfg, bool licensed, mt_radio_plan_t *out);

/* RadioLib's automatic low-data-rate optimise decision: on when 2^sf / bw_kHz >= 16 (symbol time of 16 ms or more),
 * i.e. SF11 at 125 kHz, SF12 at 125 and 250 kHz. SX126x_commands.cpp setModulationParams (RadioLib 7.6.0). */
bool mt_lora_ldro(uint32_t bw_hz, uint8_t sf);

/* Time on air in microseconds as RadioLib 7.6.0 SX126x::calculateTimeOnAir computes it (the Meshtastic firmware's
 * getPacketTime(total_len) = this / 1000): explicit header, CRC on, automatic LDRO, `preamble_symbols` preamble.
 * total_len is the whole LoRa payload including the 16-byte Meshtastic header (at most 255). All integer maths,
 * truncating exactly where RadioLib does. Returns 0 for sf outside 5..12, cr outside 5..8, bw_hz 0 or total_len
 * above 255. */
uint32_t mt_lora_airtime_us(uint32_t bw_hz, uint8_t sf, uint8_t cr, uint32_t preamble_symbols, uint32_t total_len);

/* getPacketTime(total_len) in whole milliseconds (microseconds / 1000, truncated), preamble 16. */
uint32_t mt_lora_airtime_ms(uint32_t bw_hz, uint8_t sf, uint8_t cr, uint32_t total_len);

/* Slot time of the contention window (RadioInterface::computeSlotTimeMsec, sub-GHz branch):
 * trunc(max(2.25, NUM_SYM_CAD + 0.5) * (2^sf / bw_kHz) + (0.2 + 0.4 + 7)) ms. LongFast is 28 (28.08). The firmware
 * evaluates this in float; the integer evaluation here differs only if the exact value sits on a whole millisecond,
 * which none of the preset table does. Returns 0 for sf outside 5..12 or bw_hz 0. */
uint32_t mt_slot_time_ms(uint32_t bw_hz, uint8_t sf);

#ifdef __cplusplus
}
#endif
