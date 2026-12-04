/* Meshtastic radio plan: modem presets, the US region, the frequency slot, LoRa airtime and the slot time.
 * Behaviour follows firmware v2.7.26.54e0d8d and RadioLib 7.6.0 (the version the firmware pins).
 * SPDX-License-Identifier: GPL-3.0-only */
#include "mt/region.h"

#include <string.h>

/* MeshRadio.h:132-182 (modemPresetToParams, sub-GHz) and DisplayFormatters.cpp:3-43. */
static const mt_preset_info_t k_presets[] = {
    {MT_PRESET_LONG_FAST, 250000, 11, 5, "LongFast", "LongF"},
    {MT_PRESET_LONG_SLOW, 125000, 12, 8, "LongSlow", "LongS"},
    {MT_PRESET_MEDIUM_SLOW, 250000, 10, 5, "MediumSlow", "MedS"},
    {MT_PRESET_MEDIUM_FAST, 250000, 9, 5, "MediumFast", "MedF"},
    {MT_PRESET_SHORT_SLOW, 250000, 8, 5, "ShortSlow", "ShortS"},
    {MT_PRESET_SHORT_FAST, 250000, 7, 5, "ShortFast", "ShortF"},
    {MT_PRESET_LONG_MODERATE, 125000, 11, 8, "LongMod", "LongM"},
    {MT_PRESET_SHORT_TURBO, 500000, 7, 5, "ShortTurbo", "ShortT"},
    {MT_PRESET_LONG_TURBO, 500000, 11, 8, "LongTurbo", "LongT"},
};

/* RadioInterface.cpp:48 RDEF(US, 902.0f, 928.0f, 100, 0, 30, true, false, false) */
static const mt_region_t k_region_us = {MT_REGION_US, 902000000u, 928000000u, 0u, 100, 30, true};

const mt_preset_info_t *mt_preset_info(int preset)
{
    for (size_t i = 0; i < sizeof(k_presets) / sizeof(k_presets[0]); i++) {
        if ((int)k_presets[i].preset == preset) return &k_presets[i];
    }
    return NULL;
}

const mt_preset_info_t *mt_preset_params(int preset)
{
    const mt_preset_info_t *p = mt_preset_info(preset);
    return p ? p : &k_presets[0]; /* LONG_FAST is entry 0 */
}

const char *mt_preset_display_name(int preset, bool short_name, bool use_preset)
{
    if (!use_preset) return "Custom";
    const mt_preset_info_t *p = mt_preset_info(preset);
    if (!p) return short_name ? "Custom" : "Invalid";
    return short_name ? p->short_name : p->long_name;
}

const char *mt_preset_channel_name(int preset, const char *name)
{
    if (!name || name[0] == '\0' || strcmp(name, "Default") == 0) return mt_preset_display_name(preset, false, true);
    return name;
}

uint32_t mt_djb2(const char *str)
{
    uint32_t h = 5381u;
    if (!str) return h;
    for (; *str; str++) h = (h << 5) + h + (uint32_t)(unsigned char)*str;
    return h;
}

const mt_region_t *mt_region_us(void)
{
    return &k_region_us;
}

uint32_t mt_region_num_channels(const mt_region_t *region, uint32_t bw_hz)
{
    if (!region || bw_hz == 0 || region->freq_end_hz <= region->freq_start_hz) return 0;
    uint64_t step = (uint64_t)region->spacing_hz + bw_hz;
    return (uint32_t)((uint64_t)(region->freq_end_hz - region->freq_start_hz) / step);
}

int mt_region_slot(const mt_region_t *region, uint32_t bw_hz, const char *effective_name, uint32_t channel_num_cfg,
                   uint32_t *slot0)
{
    if (!slot0 || !effective_name) return -1;
    uint32_t n = mt_region_num_channels(region, bw_hz);
    if (n == 0) return -1;
    uint32_t base = channel_num_cfg ? channel_num_cfg - 1u : mt_djb2(effective_name);
    *slot0 = base % n;
    return 0;
}

uint32_t mt_region_slot_freq_hz(const mt_region_t *region, uint32_t bw_hz, uint32_t slot0)
{
    uint32_t n = mt_region_num_channels(region, bw_hz);
    if (n == 0 || slot0 >= n) return 0;
    return region->freq_start_hz + bw_hz / 2u + slot0 * bw_hz;
}

bool mt_lora_ldro(uint32_t bw_hz, uint8_t sf)
{
    /* 2^sf / bw_kHz >= 16  <=>  2^sf * 1000 >= 16 * bw_hz */
    if (sf > 31 || bw_hz == 0) return false;
    return ((uint64_t)1000u << sf) >= (uint64_t)16u * bw_hz;
}

uint32_t mt_lora_airtime_us(uint32_t bw_hz, uint8_t sf, uint8_t cr, uint32_t preamble_symbols, uint32_t total_len)
{
    if (bw_hz == 0 || sf < 5 || sf > 12 || cr < 5 || cr > 8 || total_len > MT_LORA_MAX_PACKET) return 0;

    /* RadioLib: symbolLength_us = (10000 << sf) / (bw_kHz * 10) = 1e6 * 2^sf / bw_hz, truncated. */
    uint64_t symbol_us = ((uint64_t)1000000u << sf) / bw_hz;

    uint32_t sf_coeff1_x4 = 17; /* 4.25 * 4 */
    int sf_coeff2 = 8;
    if (sf == 5 || sf == 6) {
        sf_coeff1_x4 = 25; /* 6.25 * 4 */
        sf_coeff2 = 0;
    }
    int sf_divisor = 4 * sf;
    if (mt_lora_ldro(bw_hz, sf)) sf_divisor = 4 * (sf - 2);

    const int bits_per_crc = 16; /* CRC on */
    const int header_symbols = 20; /* explicit header */
    int bit_count = 8 * (int)total_len + bits_per_crc - 4 * (int)sf + sf_coeff2 + header_symbols;
    if (bit_count < 0) bit_count = 0;
    uint32_t n_pre_coded = (uint32_t)((bit_count + (sf_divisor - 1)) / sf_divisor); /* ceil */

    uint64_t n_symbol_x4 = (uint64_t)(preamble_symbols + 8u) * 4u + sf_coeff1_x4 + (uint64_t)n_pre_coded * cr * 4u;
    uint64_t us = (symbol_us * n_symbol_x4) / 4u;
    return us > UINT32_MAX ? UINT32_MAX : (uint32_t)us;
}

uint32_t mt_lora_airtime_ms(uint32_t bw_hz, uint8_t sf, uint8_t cr, uint32_t total_len)
{
    return mt_lora_airtime_us(bw_hz, sf, cr, MT_LORA_PREAMBLE_SYMBOLS, total_len) / 1000u;
}

uint32_t mt_slot_time_ms(uint32_t bw_hz, uint8_t sf)
{
    if (bw_hz == 0 || sf < 5 || sf > 12) return 0;
    /* max(2.25, NUM_SYM_CAD + 0.5) = 2.5 symbols. In microseconds: 2.5 * 1e6 * 2^sf / bw_hz + 7600. */
    uint64_t sym_part_us = (5u * ((uint64_t)1000000u << sf)) / (2u * (uint64_t)bw_hz);
    return (uint32_t)((sym_part_us + 7600u) / 1000u);
}

int mt_radio_plan(const mt_region_t *region, int preset, const char *channel_name, uint32_t channel_num_cfg,
                  uint8_t coding_rate_override, int8_t tx_power_cfg, bool licensed, mt_radio_plan_t *out)
{
    if (!region || !out) return -1;
    const mt_preset_info_t *p = mt_preset_params(preset);

    uint8_t cr = p->cr;
    if (coding_rate_override >= 5 && coding_rate_override <= 8 && coding_rate_override != cr) cr = coding_rate_override;

    uint32_t n = mt_region_num_channels(region, p->bw_hz);
    if (n == 0) return -1;

    const char *name = mt_preset_channel_name(preset, channel_name);
    uint32_t slot0;
    if (mt_region_slot(region, p->bw_hz, name, channel_num_cfg, &slot0) != 0) return -1;

    /* RadioInterface.cpp:832-840 */
    int power = tx_power_cfg;
    if (power == 0 || (power > region->power_limit_dbm && !licensed)) power = region->power_limit_dbm;
    if (power == 0) power = 17;

    memset(out, 0, sizeof(*out));
    out->bw_hz = p->bw_hz;
    out->sf = p->sf;
    out->cr = cr;
    out->preamble_symbols = (uint8_t)MT_LORA_PREAMBLE_SYMBOLS;
    out->sync_word = (uint8_t)MT_LORA_SYNC_WORD;
    out->ldro = mt_lora_ldro(p->bw_hz, p->sf);
    out->num_channels = n;
    out->slot0 = slot0;
    out->channel_num = slot0 + 1u;
    out->freq_hz = mt_region_slot_freq_hz(region, p->bw_hz, slot0);
    out->slot_time_ms = mt_slot_time_ms(p->bw_hz, p->sf);
    out->tx_power_dbm = (int8_t)power;
    return 0;
}
