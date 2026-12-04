/* Host tests for mt/region.h: presets, US slot and frequency, djb2, airtime and slot time.
 * Expected values come from an independent evaluation of the Semtech time-on-air formula and of the firmware
 * formulas in floating point (not from the code under test). SPDX-License-Identifier: GPL-3.0-only */
#include "mt/region.h"
#include "test_util.h"

typedef struct {
    int preset;
    const char *name;
    uint32_t bw_hz;
    int sf, cr;
    uint32_t num_ch, hash, slot0, freq_hz, slot_ms;
    bool ldro;
    uint32_t toa_ms[5]; /* total_len 16, 32, 50, 100, 255 */
    uint32_t toa_us[5];
} expect_t;

static const uint32_t k_lens[5] = {16, 32, 50, 100, 255};

static const expect_t k_exp[] = {
    {MT_PRESET_LONG_FAST, "LongFast", 250000, 11, 5, 104, 130429955u, 19, 906875000u, 28, false,
     {354, 477, 641, 1009, 2156}, {354304, 477184, 641024, 1009664, 2156544}},
    {MT_PRESET_LONG_SLOW, "LongSlow", 125000, 12, 8, 208, 130908986u, 26, 905312500u, 89, true,
     {1974, 2760, 3547, 6168, 14295}, {1974272, 2760704, 3547136, 6168576, 14295040}},
    {MT_PRESET_LONG_MODERATE, "LongMod", 125000, 11, 8, 208, 3908476213u, 5, 902687500u, 48, true,
     {987, 1511, 2035, 3477, 7933}, {987136, 1511424, 2035712, 3477504, 7933952}},
    {MT_PRESET_LONG_TURBO, "LongTurbo", 500000, 11, 8, 52, 26541281u, 13, 908750000u, 17, false,
     {214, 312, 443, 738, 1655}, {214016, 312320, 443392, 738304, 1655808}},
    {MT_PRESET_MEDIUM_SLOW, "MediumSlow", 250000, 10, 5, 104, 1461554379u, 51, 914875000u, 17, false,
     {197, 259, 340, 545, 1180}, {197632, 259072, 340992, 545792, 1180672}},
    {MT_PRESET_MEDIUM_FAST, "MediumFast", 250000, 9, 5, 104, 1461075348u, 44, 913125000u, 12, false,
     {98, 139, 180, 293, 641}, {98816, 139776, 180736, 293376, 641536}},
    {MT_PRESET_SHORT_SLOW, "ShortSlow", 250000, 8, 5, 104, 604147930u, 74, 920625000u, 10, false,
     {54, 75, 95, 162, 361}, {54528, 75008, 95488, 162048, 361728}},
    {MT_PRESET_SHORT_FAST, "ShortFast", 250000, 7, 5, 104, 603668899u, 67, 918875000u, 8, false,
     {29, 40, 52, 91, 203}, {29824, 40064, 52864, 91264, 203904}},
    {MT_PRESET_SHORT_TURBO, "ShortTurbo", 500000, 7, 5, 52, 2758524545u, 49, 926750000u, 8, false,
     {14, 20, 26, 45, 101}, {14912, 20032, 26432, 45632, 101952}},
};

static void test_presets(void)
{
    for (size_t i = 0; i < sizeof(k_exp) / sizeof(k_exp[0]); i++) {
        const expect_t *e = &k_exp[i];
        const mt_preset_info_t *p = mt_preset_info(e->preset);
        CHECK(p != NULL);
        if (!p) continue;
        CHECK_EQ_INT(p->bw_hz, e->bw_hz);
        CHECK_EQ_INT(p->sf, e->sf);
        CHECK_EQ_INT(p->cr, e->cr);
        CHECK_EQ_STR(p->long_name, e->name);
        CHECK_EQ_STR(mt_preset_display_name(e->preset, false, true), e->name);
        CHECK_EQ_STR(mt_preset_display_name(e->preset, false, false), "Custom");
    }
    CHECK_EQ_STR(mt_preset_display_name(MT_PRESET_LONG_MODERATE, true, true), "LongM");
    CHECK_EQ_STR(mt_preset_display_name(MT_PRESET_MEDIUM_SLOW, true, true), "MedS");
    /* the enum numbers match the protobuf */
    CHECK_EQ_INT(MT_PRESET_LONG_FAST, 0);
    CHECK_EQ_INT(MT_PRESET_LONG_SLOW, 1);
    CHECK_EQ_INT(MT_PRESET_MEDIUM_SLOW, 3);
    CHECK_EQ_INT(MT_PRESET_MEDIUM_FAST, 4);
    CHECK_EQ_INT(MT_PRESET_SHORT_SLOW, 5);
    CHECK_EQ_INT(MT_PRESET_SHORT_FAST, 6);
    CHECK_EQ_INT(MT_PRESET_LONG_MODERATE, 7);
    CHECK_EQ_INT(MT_PRESET_SHORT_TURBO, 8);
    CHECK_EQ_INT(MT_PRESET_LONG_TURBO, 9);
    /* presets without parameters in v2.7.26: strict lookup fails, firmware lookup falls back to LongFast */
    CHECK(mt_preset_info(MT_PRESET_VERY_LONG_SLOW) == NULL);
    CHECK(mt_preset_info(MT_PRESET_LITE_FAST) == NULL);
    CHECK(mt_preset_info(99) == NULL);
    CHECK(mt_preset_info(-1) == NULL);
    CHECK_EQ_INT(mt_preset_params(MT_PRESET_NARROW_SLOW)->preset, MT_PRESET_LONG_FAST);
    CHECK_EQ_STR(mt_preset_display_name(MT_PRESET_VERY_LONG_SLOW, false, true), "Invalid");
    CHECK_EQ_STR(mt_preset_display_name(MT_PRESET_VERY_LONG_SLOW, true, true), "Custom");
}

static void test_djb2(void)
{
    CHECK_EQ_INT(mt_djb2(""), 5381u);
    CHECK_EQ_INT(mt_djb2(NULL), 5381u);
    CHECK_EQ_INT(mt_djb2("a"), 177670u);            /* 5381 * 33 + 97 */
    CHECK_EQ_INT(mt_djb2("hello"), 261238937u);
    CHECK_EQ_INT(mt_djb2("MyMesh"), 3291859000u);
    CHECK_EQ_INT(mt_djb2("LongFast"), 130429955u);
    /* bytes above 0x7F are unsigned: "\xC3\xA9" = 5381*33*33 + 0xC3*33 + 0xA9 */
    CHECK_EQ_INT(mt_djb2("\xC3\xA9"), 5381u * 33u * 33u + 0xC3u * 33u + 0xA9u);
    /* uint32 wrap: a long string must equal the same computation done modulo 2^32 */
    uint32_t h = 5381;
    const char *s = "this is a rather long channel name";
    for (const char *c = s; *c; c++) h = h * 33u + (unsigned char)*c;
    CHECK_EQ_INT(mt_djb2(s), h);
}

static void test_region_us(void)
{
    const mt_region_t *us = mt_region_us();
    CHECK_EQ_INT(us->code, 1);
    CHECK_EQ_INT(us->freq_start_hz, 902000000u);
    CHECK_EQ_INT(us->freq_end_hz, 928000000u);
    CHECK_EQ_INT(us->power_limit_dbm, 30);
    CHECK_EQ_INT(us->duty_cycle_pct, 100);
    CHECK_EQ_INT(us->spacing_hz, 0);

    CHECK_EQ_INT(mt_region_num_channels(us, 125000), 208);
    CHECK_EQ_INT(mt_region_num_channels(us, 250000), 104);
    CHECK_EQ_INT(mt_region_num_channels(us, 500000), 52);
    CHECK_EQ_INT(mt_region_num_channels(us, 0), 0);
    CHECK_EQ_INT(mt_region_num_channels(us, 27000000), 0);
    CHECK_EQ_INT(mt_region_num_channels(NULL, 250000), 0);

    for (size_t i = 0; i < sizeof(k_exp) / sizeof(k_exp[0]); i++) {
        const expect_t *e = &k_exp[i];
        CHECK_EQ_INT(mt_region_num_channels(us, e->bw_hz), e->num_ch);
        CHECK_EQ_INT(mt_djb2(e->name), e->hash);
        uint32_t slot = 999;
        /* empty channel name -> preset display name */
        CHECK_EQ_INT(mt_region_slot(us, e->bw_hz, mt_preset_channel_name(e->preset, ""), 0, &slot), 0);
        CHECK_EQ_INT(slot, e->slot0);
        CHECK_EQ_INT(mt_region_slot_freq_hz(us, e->bw_hz, slot), e->freq_hz);
        /* the same through the plan, with NULL and with the literal name */
        mt_radio_plan_t plan;
        CHECK_EQ_INT(mt_radio_plan(us, e->preset, NULL, 0, 0, 0, false, &plan), 0);
        CHECK_EQ_INT(plan.freq_hz, e->freq_hz);
        CHECK_EQ_INT(plan.slot0, e->slot0);
        CHECK_EQ_INT(plan.channel_num, e->slot0 + 1);
        CHECK_EQ_INT(plan.bw_hz, e->bw_hz);
        CHECK_EQ_INT(plan.sf, e->sf);
        CHECK_EQ_INT(plan.cr, e->cr);
        CHECK_EQ_INT(plan.ldro, e->ldro);
        CHECK_EQ_INT(plan.slot_time_ms, e->slot_ms);
        CHECK_EQ_INT(plan.preamble_symbols, 16);
        CHECK_EQ_INT(plan.sync_word, 0x2B);
        CHECK_EQ_INT(plan.tx_power_dbm, 30);
        CHECK_EQ_INT(mt_radio_plan(us, e->preset, e->name, 0, 0, 0, false, &plan), 0);
        CHECK_EQ_INT(plan.freq_hz, e->freq_hz);
    }

    /* the spec's headline case: LongFast, slot 19 zero-based, channel 20 one-based, 906.875 MHz */
    mt_radio_plan_t plan;
    CHECK_EQ_INT(mt_radio_plan(us, MT_PRESET_LONG_FAST, "", 0, 0, 0, false, &plan), 0);
    CHECK_EQ_INT(plan.slot0, 19);
    CHECK_EQ_INT(plan.channel_num, 20);
    CHECK_EQ_INT(plan.freq_hz, 906875000u);
    CHECK_EQ_INT(plan.num_channels, 104);
    CHECK_EQ_INT(plan.slot_time_ms, 28);

    /* a different name moves the slot: djb2("MyMesh") = 3291859000, % 104 = 40 -> 902 + 0.125 + 40 * 0.25 */
    CHECK_EQ_INT(mt_radio_plan(us, MT_PRESET_LONG_FAST, "MyMesh", 0, 0, 0, false, &plan), 0);
    CHECK_EQ_INT(plan.slot0, 3291859000u % 104u);
    CHECK_EQ_INT(plan.slot0, 40);
    CHECK_EQ_INT(plan.freq_hz, 912125000u);
    /* the legacy name "Default" is the empty name */
    CHECK_EQ_INT(mt_radio_plan(us, MT_PRESET_LONG_FAST, "Default", 0, 0, 0, false, &plan), 0);
    CHECK_EQ_INT(plan.freq_hz, 906875000u);
}

static void test_channel_num_override(void)
{
    const mt_region_t *us = mt_region_us();
    uint32_t slot;
    /* channel_num is one-based: 1 -> slot 0 -> 902.125 MHz at 250 kHz */
    CHECK_EQ_INT(mt_region_slot(us, 250000, "LongFast", 1, &slot), 0);
    CHECK_EQ_INT(slot, 0);
    CHECK_EQ_INT(mt_region_slot_freq_hz(us, 250000, slot), 902125000u);
    CHECK_EQ_INT(mt_region_slot(us, 250000, "LongFast", 20, &slot), 0);
    CHECK_EQ_INT(slot, 19);
    CHECK_EQ_INT(mt_region_slot(us, 250000, "LongFast", 104, &slot), 0);
    CHECK_EQ_INT(slot, 103);
    CHECK_EQ_INT(mt_region_slot_freq_hz(us, 250000, slot), 927875000u);
    /* above the channel count it wraps, as the firmware's modulus does */
    CHECK_EQ_INT(mt_region_slot(us, 250000, "LongFast", 105, &slot), 0);
    CHECK_EQ_INT(slot, 0);
    /* the name is ignored when channel_num is set */
    CHECK_EQ_INT(mt_region_slot(us, 250000, "anything", 20, &slot), 0);
    CHECK_EQ_INT(slot, 19);
    /* last slot's frequency and one past it */
    CHECK_EQ_INT(mt_region_slot_freq_hz(us, 250000, 104), 0);
    CHECK_EQ_INT(mt_region_slot_freq_hz(us, 125000, 207), 927937500u);
    CHECK_EQ_INT(mt_region_slot_freq_hz(us, 500000, 51), 927750000u);
    /* errors leave the output alone */
    slot = 1234;
    CHECK_EQ_INT(mt_region_slot(us, 27000000, "x", 0, &slot), -1);
    CHECK_EQ_INT(slot, 1234);
    CHECK_EQ_INT(mt_region_slot(us, 250000, NULL, 0, &slot), -1);
    CHECK_EQ_INT(mt_region_slot(us, 250000, "x", 0, NULL), -1);
    CHECK_EQ_INT(mt_region_slot(NULL, 250000, "x", 0, &slot), -1);
}

static void test_plan_options(void)
{
    const mt_region_t *us = mt_region_us();
    mt_radio_plan_t plan;
    /* coding rate override 5..8 replaces the preset's, others ignored */
    CHECK_EQ_INT(mt_radio_plan(us, MT_PRESET_LONG_FAST, NULL, 0, 8, 0, false, &plan), 0);
    CHECK_EQ_INT(plan.cr, 8);
    CHECK_EQ_INT(mt_radio_plan(us, MT_PRESET_LONG_FAST, NULL, 0, 4, 0, false, &plan), 0);
    CHECK_EQ_INT(plan.cr, 5);
    CHECK_EQ_INT(mt_radio_plan(us, MT_PRESET_LONG_FAST, NULL, 0, 9, 0, false, &plan), 0);
    CHECK_EQ_INT(plan.cr, 5);
    /* tx power: 0 -> limit, above limit -> limit unless licensed, below limit kept */
    CHECK_EQ_INT(mt_radio_plan(us, MT_PRESET_LONG_FAST, NULL, 0, 0, 22, false, &plan), 0);
    CHECK_EQ_INT(plan.tx_power_dbm, 22);
    CHECK_EQ_INT(mt_radio_plan(us, MT_PRESET_LONG_FAST, NULL, 0, 0, 40, false, &plan), 0);
    CHECK_EQ_INT(plan.tx_power_dbm, 30);
    CHECK_EQ_INT(mt_radio_plan(us, MT_PRESET_LONG_FAST, NULL, 0, 0, 40, true, &plan), 0);
    CHECK_EQ_INT(plan.tx_power_dbm, 40);
    /* unsupported presets plan as LongFast, as the firmware's default branch does */
    CHECK_EQ_INT(mt_radio_plan(us, MT_PRESET_LITE_FAST, "", 0, 0, 0, false, &plan), 0);
    CHECK_EQ_INT(plan.bw_hz, 250000);
    CHECK_EQ_INT(plan.sf, 11);
    /* ... but the hashed name is "Invalid" for them (DisplayFormatters default branch) */
    CHECK_EQ_INT(plan.slot0, mt_djb2("Invalid") % 104u);
    CHECK_EQ_INT(mt_radio_plan(NULL, 0, NULL, 0, 0, 0, false, &plan), -1);
    CHECK_EQ_INT(mt_radio_plan(us, 0, NULL, 0, 0, 0, false, NULL), -1);
}

static void test_airtime(void)
{
    for (size_t i = 0; i < sizeof(k_exp) / sizeof(k_exp[0]); i++) {
        const expect_t *e = &k_exp[i];
        CHECK_EQ_INT(mt_lora_ldro(e->bw_hz, (uint8_t)e->sf), e->ldro);
        CHECK_EQ_INT(mt_slot_time_ms(e->bw_hz, (uint8_t)e->sf), e->slot_ms);
        for (int j = 0; j < 5; j++) {
            CHECK_EQ_INT(mt_lora_airtime_us(e->bw_hz, (uint8_t)e->sf, (uint8_t)e->cr, 16, k_lens[j]), e->toa_us[j]);
            CHECK_EQ_INT(mt_lora_airtime_ms(e->bw_hz, (uint8_t)e->sf, (uint8_t)e->cr, k_lens[j]), e->toa_ms[j]);
        }
    }
    /* Hand computation, LongFast, 16-byte frame (header only): Tsym = 2048 / 250 = 8.192 ms, no LDRO.
     * bits = 8*16 - 4*11 + 28 + 16 (CRC) - 0 (explicit header) = 128; ceil(128 / 44) = 3 blocks;
     * payload symbols = 8 + 3 * 5 = 23; preamble 16 + 4.25 = 20.25; (20.25 + 23) * 8.192 = 354.304 ms. */
    CHECK_EQ_INT(mt_lora_airtime_us(250000, 11, 5, 16, 16), 354304u);
    /* LongSlow, 16 bytes: Tsym = 4096 / 125 = 32.768 ms, LDRO on so the divisor is 4 * (12 - 2) = 40;
     * bits = 128 - 48 + 28 + 16 = 124; ceil(124 / 40) = 4; payload = 8 + 4 * 8 = 40;
     * (20.25 + 40) * 32.768 = 1974.272 ms. */
    CHECK_EQ_INT(mt_lora_airtime_ms(125000, 12, 8, 16), 1974u);
    /* monotonic in length, and a longer preamble adds exactly the symbols */
    CHECK(mt_lora_airtime_us(250000, 11, 5, 16, 100) > mt_lora_airtime_us(250000, 11, 5, 16, 99));
    CHECK_EQ_INT(mt_lora_airtime_us(250000, 11, 5, 24, 16) - mt_lora_airtime_us(250000, 11, 5, 16, 16), 8u * 8192u);
    /* bad arguments */
    CHECK_EQ_INT(mt_lora_airtime_us(250000, 4, 5, 16, 16), 0);
    CHECK_EQ_INT(mt_lora_airtime_us(250000, 13, 5, 16, 16), 0);
    CHECK_EQ_INT(mt_lora_airtime_us(250000, 11, 4, 16, 16), 0);
    CHECK_EQ_INT(mt_lora_airtime_us(250000, 11, 9, 16, 16), 0);
    CHECK_EQ_INT(mt_lora_airtime_us(0, 11, 5, 16, 16), 0);
    CHECK_EQ_INT(mt_lora_airtime_us(250000, 11, 5, 16, 256), 0);
    CHECK_EQ_INT(mt_slot_time_ms(0, 11), 0);
    CHECK_EQ_INT(mt_slot_time_ms(250000, 13), 0);
    /* LDRO boundary: symbol time of exactly 16.384 ms (SF12 at 250 kHz) is on, 8.192 ms is off */
    CHECK(mt_lora_ldro(250000, 12));
    CHECK(!mt_lora_ldro(250000, 11));
    CHECK(mt_lora_ldro(125000, 11));
    CHECK(!mt_lora_ldro(125000, 10));
    CHECK(!mt_lora_ldro(500000, 12)); /* 8.192 ms */
}

int main(void)
{
    test_presets();
    test_djb2();
    test_region_us();
    test_channel_num_override();
    test_plan_options();
    test_airtime();
    TEST_DONE();
}
