/*
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Joshua Wowk
 *
 * The ESP32-P4's AHB bus: quiet before every reset, tested at every start.
 *
 * The SD host (the card, and the ESP32-C6 with Wi-Fi), the AHB DMA (I2S, UART and copies), both USB controllers and the
 * Ethernet MAC move their data over one bus. A software reset while one of them is in the middle of a transfer can
 * leave that bus dead: from then on no transfer of any of them ends, in this app and in all that start after it. The
 * registers and the display go on working, so the card and Wi-Fi answer commands and then time out. With the AHB DMA
 * copying to or from PSRAM, one esp_restart() was enough (measured on a Tab5, ESP32-P4 v1.3). No reset of a block, of the
 * CPUs or of the digital core brought the bus back; switching the digital core's power off does, as a deep sleep does.
 *
 *   - Before a reset (sentinel_bus_quiet(), called by sentinel_leave.c for every way out, esp_restart() and a panic
 *     included): stop each of these DMA engines, wait until it is off the bus, then reset its block.
 *   - At the start, before anything uses the bus: copy 64 bytes. It takes microseconds. If the copy does not end, the
 *     reset before was not ours to prepare (a watchdog, an app without this): sleep for a hundredth of a second, once.
 *     Unlike a reset of the whole chip, that keeps Sentinel's launch marker, so the same app starts again.
 *
 * The same pair of files is in every Tab5 app that leaves in code of its own. It follows sentinel-components'
 * tab5_board/bus_quiet.[ch], function by function. Keep the copies alike. Needs the linker options
 * -u sentinel_bus_quiet (nothing else needs to refer to the constructor) and -Wl,--wrap=esp_reset_reason.
 */
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_attr.h"
#include "esp_cache.h"
#include "esp_cpu.h"
#include "esp_idf_version.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include "esp_sleep.h"
#include "esp_system.h"
#include "hal/ahb_dma_ll.h"
#include "hal/gdma_types.h"
#include "hal/misc.h"
#include "hal/wdt_hal.h"
#include "riscv/csr.h"
#include "riscv/rv_utils.h"
#include "soc/ahb_dma_reg.h"
#include "soc/hp_sys_clkrst_struct.h"
#include "soc/lp_clkrst_struct.h"
#include "soc/lp_wdt_reg.h"
#include "soc/pmu_struct.h"
#include "soc/reset_reasons.h"
#include "soc/sdmmc_reg.h"
#include "soc/soc.h"
#include "soc/timer_group_struct.h"
#include "sentinel_bus.h"

static const char *TAG = "bus";

/* An app that links a tab5_board with bus_quiet.c (sentinel-components after v0.33.0) has all of this there: then
 * these functions step back, so that the bus is tested once and only one of the two answers esp_reset_reason(). */
uint32_t board_bus_quiet(void) __attribute__((weak));

/* An app that logs errors only (Arduino's libraries) would have a warning compiled out. */
#if CONFIG_LOG_MAXIMUM_LEVEL < 2
#define BUS_HEALED_LOG ESP_LOGE
#else
#define BUS_HEALED_LOG ESP_LOGW
#endif

/* ------------------------------------------- before a reset
 * Registers only, in IRAM: the flash cache may be off. No function of the LL headers here: the compiler may leave a
 * copy of one in flash. */

#define CH(reg0, ch) ((reg0) + (ch) * 0xC0)     /* the three channels' registers */
#define DWC_GAHBCFG  0x08
#define DWC_GRSTCTL  0x10
#define EMAC_STATUS  (DR_REG_EMAC_BASE + 0x1014)
#define EMAC_OPMODE  (DR_REG_EMAC_BASE + 0x1018)

static IRAM_ATTR bool gdma_on(void) { return HP_SYS_CLKRST.soc_clk_ctrl1.reg_ahb_pdma_sys_clk_en; }
static IRAM_ATTR void gdma_stop(void)
{
    for (int ch = 0; ch < 3; ch++) {
        REG_SET_BIT(CH(AHB_DMA_OUT_LINK_CH0_REG, ch), AHB_DMA_OUTLINK_STOP_CH0);
        REG_SET_BIT(CH(AHB_DMA_IN_LINK_CH0_REG, ch), AHB_DMA_INLINK_STOP_CH0);
    }
}
static IRAM_ATTR bool gdma_idle(void)
{
    for (int ch = 0; ch < 3; ch++) {
        if (!(REG_READ(CH(AHB_DMA_OUT_LINK_CH0_REG, ch)) & AHB_DMA_OUTLINK_PARK_CH0) ||
            !(REG_READ(CH(AHB_DMA_IN_LINK_CH0_REG, ch)) & AHB_DMA_INLINK_PARK_CH0)) {
            return false;
        }
    }
    return true;
}
static IRAM_ATTR void gdma_reset(void)
{
    HP_SYS_CLKRST.hp_rst_en1.reg_rst_en_ahb_pdma = 1;
    HP_SYS_CLKRST.hp_rst_en1.reg_rst_en_ahb_pdma = 0;
}

static IRAM_ATTR bool sd_on(void) { return HP_SYS_CLKRST.soc_clk_ctrl1.reg_sdmmc_sys_clk_en; }
static IRAM_ATTR void sd_stop(void)
{
    REG_CLR_BIT(SDHOST_CTRL_REG, BIT(25) | BIT(5));     /* its FIFO asks the DMA for nothing more */
    REG_CLR_BIT(SDHOST_BMOD_REG, SDHOST_BMOD_DE);
}
static IRAM_ATTR bool sd_idle(void)
{
    uint32_t fsm = REG_READ(SDHOST_IDSTS_REG) >> 13 & 0xF;
    return fsm <= 1 || fsm == 4 || fsm == 5;            /* idle, suspended, or waiting for the FIFO to ask */
}
static IRAM_ATTR void sd_reset(void)
{
    LP_AON_CLKRST.hp_sdmmc_emac_rst_ctrl.rst_en_sdmmc = 1;
    LP_AON_CLKRST.hp_sdmmc_emac_rst_ctrl.rst_en_sdmmc = 0;
}

static IRAM_ATTR bool usb_hs_on(void) { return HP_SYS_CLKRST.soc_clk_ctrl1.reg_usb_otg20_sys_clk_en; }
static IRAM_ATTR void usb_hs_stop(void) { REG_CLR_BIT(DR_REG_USB2_BASE + DWC_GAHBCFG, BIT(5) | BIT(0)); }  /* DMA, interrupts */
static IRAM_ATTR bool usb_hs_idle(void) { return REG_READ(DR_REG_USB2_BASE + DWC_GRSTCTL) >> 31; }
static IRAM_ATTR void usb_hs_reset(void)
{
    LP_AON_CLKRST.hp_usb_clkrst_ctrl1.rst_en_usb_otg20 = 1;
    LP_AON_CLKRST.hp_usb_clkrst_ctrl1.rst_en_usb_otg20 = 0;
}

static IRAM_ATTR bool usb_fs_on(void) { return HP_SYS_CLKRST.soc_clk_ctrl1.reg_usb_otg11_sys_clk_en; }
static IRAM_ATTR void usb_fs_stop(void) { REG_CLR_BIT(DR_REG_USB11_BASE + DWC_GAHBCFG, BIT(5) | BIT(0)); }
static IRAM_ATTR bool usb_fs_idle(void) { return REG_READ(DR_REG_USB11_BASE + DWC_GRSTCTL) >> 31; }
static IRAM_ATTR void usb_fs_reset(void)
{
    LP_AON_CLKRST.hp_usb_clkrst_ctrl1.rst_en_usb_otg11 = 1;
    LP_AON_CLKRST.hp_usb_clkrst_ctrl1.rst_en_usb_otg11 = 0;
}

static IRAM_ATTR bool emac_on(void) { return HP_SYS_CLKRST.soc_clk_ctrl1.reg_emac_sys_clk_en; }
static IRAM_ATTR void emac_stop(void) { REG_CLR_BIT(EMAC_OPMODE, BIT(13) | BIT(1)); }     /* start/stop transmit, receive */
static IRAM_ATTR bool emac_idle(void) { return !(REG_READ(EMAC_STATUS) >> 17 & 0x3F); }    /* both "stopped" */
static IRAM_ATTR void emac_reset(void)
{
    LP_AON_CLKRST.hp_sdmmc_emac_rst_ctrl.rst_en_emac = 1;
    LP_AON_CLKRST.hp_sdmmc_emac_rst_ctrl.rst_en_emac = 0;
}

static DRAM_ATTR const bus_master_t s_masters[] = {
    {usb_hs_on, usb_hs_stop, usb_hs_idle, usb_hs_reset},
    {usb_fs_on, usb_fs_stop, usb_fs_idle, usb_fs_reset},
#define USB_MASTERS 2
    {gdma_on, gdma_stop, gdma_idle, gdma_reset},
    {sd_on, sd_stop, sd_idle, sd_reset},
    {emac_on, emac_stop, emac_idle, emac_reset},
};

#ifdef CONFIG_ESP_SYSTEM_PANIC_REBOOT_DELAY_SECONDS
#define PANIC_SECONDS (CONFIG_ESP_SYSTEM_PANIC_REBOOT_DELAY_SECONDS + 10)      /* as ESP-IDF 6.1 */
#else
#define PANIC_SECONDS 10
#endif
#define RWDT_SECOND SOC_CLK_RC_SLOW_FREQ_APPROX     /* its clock is a little slower than that */

typedef enum {
    RWDT_RESTART,
    RWDT_SLEEP,
    RWDT_PANIC,
} rwdt_use_t;

/*
 * The RTC watchdog. For a restart: a core reset after a second, and after another one a reset of the whole chip. As in
 * ESP-IDF's own restart it runs by its flash-boot bit alone, which every ESP-IDF bootloader clears first of all, also one built
 * without a watchdog of its own (CONFIG_BOOTLOADER_WDT_ENABLE). ESP-IDF's functions for it are in IRAM or ROM.
 */
static IRAM_ATTR void rwdt_arm(rwdt_use_t use)
{
    wdt_hal_context_t w;
    wdt_hal_init(&w, WDT_RWDT, 0, false);
    wdt_hal_write_protect_disable(&w);
    wdt_hal_set_flashboot_en(&w, use == RWDT_RESTART);
    if (use == RWDT_PANIC) {
        wdt_hal_config_stage(&w, WDT_STAGE0, PANIC_SECONDS * RWDT_SECOND, WDT_STAGE_ACTION_RESET_RTC);
    } else {
        wdt_hal_config_stage(&w, WDT_STAGE0, RWDT_SECOND, WDT_STAGE_ACTION_RESET_SYSTEM);
        wdt_hal_config_stage(&w, WDT_STAGE1, RWDT_SECOND, WDT_STAGE_ACTION_RESET_RTC);
    }
    if (use == RWDT_SLEEP) {
        REG_CLR_BIT(LP_WDT_CONFIG0_REG, LP_WDT_WDT_PAUSE_IN_SLP);
    }
    if (use == RWDT_RESTART) {
        /* This path starts the watchdog through flash-boot mode, not through wdt_hal_enable(), which would clear the
         * count first. Clear it here, or the first stage ends early by whatever the count already holds. */
        wdt_hal_feed(&w);
    } else {
        wdt_hal_enable(&w);
    }
    wdt_hal_write_protect_enable(&w);
}

static IRAM_ATTR void mwdt_off(wdt_inst_t inst, timg_dev_t *dev)
{
    wdt_hal_context_t w = {.inst = inst, .mwdt_dev = dev};
    wdt_hal_write_protect_disable(&w);
    wdt_hal_disable(&w);
    wdt_hal_write_protect_enable(&w);
}

/*
 * The other core may be about to start the next transfer, so it is stalled first. The stall is a register of the low-power
 * domain: a reset of the digital core leaves it, and a stalled core 0 never starts again. So nothing but the RTC watchdog
 * may end a hang from here on, as in ESP-IDF's own restart and panic: the timer groups' watchdogs, which reset
 * the digital core only, are off. The RTC watchdog's first stage is such a reset too; its second, a second later, resets the
 * low-power domain with the stall in it, and the launch marker, so that start is the launcher's.
 *
 * It goes on through the reset that follows and guards the ROM and the first steps of the bootloader, which take
 * a few hundredths of a second, until the bootloader's bootloader_init() turns it off. Should the ROM hang, the first stage
 * starts it again: that is a watchdog's reset, which Sentinel's bootloader counts as a crash of an app that restarted
 * itself, and nothing at all on the way to the launcher.
 */
uint32_t IRAM_ATTR sentinel_bus_quiet(void)
{
    if (board_bus_quiet) {
        return board_bus_quiet();
    }
    static DRAM_ATTR uint32_t s_owner;          /* the core that came first, + 1 */
    /* Only now is this task sure to stay on its core. The register itself: esp_cpu_get_core_id() is declared pure, so
     * the compiler might read it earlier. */
    rv_utils_intr_global_disable();
    uint32_t me = RV_READ_CSR(mhartid) + 1, first = 0;
    if (__atomic_load_n(&s_owner, __ATOMIC_SEQ_CST) == me) {
        return 0;               /* done: a panic comes here twice, and one in this function comes back */
    }
    rwdt_arm(RWDT_RESTART);     /* before the ownership: from there on the other core may stall this one at any point */
    if (!__atomic_compare_exchange_n(&s_owner, &first, me, false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST)) {
        /* Both cores restart. The other one does it, and stalls this one here within microseconds. If it does not, a panic
         * on this core stalled it before it came that far: then this core goes on in its place. */
        esp_rom_delay_us(10000);
        __atomic_store_n(&s_owner, me, __ATOMIC_SEQ_CST);
    }
    mwdt_off(WDT_MWDT0, &TIMERG0);
    mwdt_off(WDT_MWDT1, &TIMERG1);
    /* Not esp_cpu_stall(): ESP-IDF 5 waits in it for a status bit that never comes when the core was idle (WFI). */
    if (me == 1) {
        HAL_FORCE_MODIFY_U32_REG_FIELD(PMU.cpu_sw_stall, hpcore1_stall_code, 0x86);
    } else {
        HAL_FORCE_MODIFY_U32_REG_FIELD(PMU.cpu_sw_stall, hpcore0_stall_code, 0x86);
    }
    esp_rom_delay_us(2);
    rwdt_arm(RWDT_RESTART);     /* again: the other core may have been stalled while it set it */
    return bus_quiet_run(s_masters, sizeof(s_masters) / sizeof(s_masters[0]));
}

/* In a panic ESP-IDF's handler still prints and writes the core dump, for which a second is too short. ESP-IDF 6.1 set its ten
 * seconds before this and only feeds the watchdog afterwards; 5.4.1 takes one that runs as its own. */
void IRAM_ATTR sentinel_bus_quiet_panic(void)
{
    sentinel_bus_quiet();
    rwdt_arm(RWDT_PANIC);
}

void IRAM_ATTR sentinel_bus_core_reset(void)
{
    sentinel_bus_quiet();
    /* The stall outlives the reset, and the ROM needs core 0. */
    esp_cpu_unstall(!RV_READ_CSR(mhartid));
    esp_rom_software_reset_system();
    while (1) {
    }
}

/* ------------------------------------------- at the start */

static RTC_NOINIT_ATTR bus_heal_t s_heal;
static bus_start_t s_start;
static uint32_t s_why;

#define UNCACHED 0x40000000u     /* ESP-IDF 5.4.1 has no public name for it */

/* One copy of 64 bytes within the internal RAM by the AHB DMA. All through the RAM's uncached address. */
static bool copy_ends(void)
{
    static struct {
        uint32_t out[4], in[4], from[16], to[16];
    } __attribute__((aligned(128))) s_buf;
    volatile __typeof__(s_buf) *m = (volatile __typeof__(s_buf) *)((uintptr_t)&s_buf + UNCACHED);
    esp_cache_msync(&s_buf, sizeof(s_buf), ESP_CACHE_MSYNC_FLAG_DIR_C2M | ESP_CACHE_MSYNC_FLAG_INVALIDATE);
    for (int i = 0; i < 16; i++) {
        m->from[i] = 0x5A17C3E9u * (i + 1);
        m->to[i] = 0;
    }
    m->out[0] = 0xC0000000u | 64 << 12 | 64;    /* the DMA's; the last */
    m->out[1] = (uint32_t)s_buf.from;
    m->out[2] = 0;
    m->in[0] = 0x80000000u | 64;
    m->in[1] = (uint32_t)s_buf.to;
    m->in[2] = 0;
    uint32_t gate = HP_SYS_CLKRST.soc_clk_ctrl1.reg_ahb_pdma_sys_clk_en;
    HP_SYS_CLKRST.soc_clk_ctrl1.reg_ahb_pdma_sys_clk_en = 1;
    gdma_reset();
    ahb_dma_dev_t *d = &AHB_DMA;
    ahb_dma_ll_force_enable_reg_clock(d, true);
    ahb_dma_ll_set_default_memory_range(d);
    ahb_dma_ll_rx_reset_channel(d, 0);
    ahb_dma_ll_tx_reset_channel(d, 0);
#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(6, 0, 0)
    ahb_dma_ll_rx_connect_to_mem(d, 0, 1);
    ahb_dma_ll_tx_connect_to_mem(d, 0, 1);
#else
    ahb_dma_ll_rx_connect_to_periph(d, 0, GDMA_TRIG_PERIPH_M2M, 1);
    ahb_dma_ll_tx_connect_to_periph(d, 0, GDMA_TRIG_PERIPH_M2M, 1);
#endif
    ahb_dma_ll_rx_set_desc_addr(d, 0, (uint32_t)s_buf.in);
    ahb_dma_ll_tx_set_desc_addr(d, 0, (uint32_t)s_buf.out);
    ahb_dma_ll_rx_start(d, 0);
    ahb_dma_ll_tx_start(d, 0);
    for (int us = 0; us < 1000 && m->in[0] >> 31; us++) {
        esp_rom_delay_us(1);
    }
    bool ok = !(m->in[0] >> 31);
    for (int i = 0; i < 16; i++) {
        ok = ok && m->to[i] == 0x5A17C3E9u * (i + 1);
    }
    gdma_reset();
    HP_SYS_CLKRST.soc_clk_ctrl1.reg_ahb_pdma_sys_clk_en = gate;
    return ok;
}

esp_reset_reason_t __real_esp_reset_reason(void);

/*
 * Long enough that the alarm cannot pass before the chip sleeps (ESP-IDF takes 0.7 ms off). Measured with 1 ms to 1 s: the
 * timer wakes the chip every time and the launch marker is kept. Built with ESP-IDF 5.4.1 the app is back 0.36 s after that,
 * with the reset reason of a deep sleep; with 6.1 after 1.01 s and with the main watchdog's, so the first start after
 * the sleep seems to stall until a watchdog starts it again. Sentinel's bootloader counts that one as a crash.
 */
#define SLEEP_US 10000

/* The first task to run, and none of lower priority runs on this core before it sleeps: the start after it is then this
 * app's first, crash record and all. ESP-IDF's deep sleep needs the scheduler, and the other core's too. */
static void sleep_task(void *arg)
{
    (void)arg;
    bus_heal_why(&s_heal, __real_esp_reset_reason());
    esp_rom_delay_us(2000);
    rwdt_arm(RWDT_SLEEP);             /* ESP-IDF 5 sleeps without one: a sleep that does not end would leave the Tab5 dark */
    esp_sleep_enable_timer_wakeup(SLEEP_US);
    esp_deep_sleep_start();
}

/*
 * Before the scheduler and so before any driver moves data. A USB controller that the session before left running is
 * stopped first: ESP-IDF 5 calls constructors in link order, whatever their priority, so sapp_core's, which resets these
 * controllers, may come before or after this one. The SD host and the AHB DMA are left alone but for the copy.
 */
__attribute__((constructor(102))) static void bus_test(void)
{
    if (board_bus_quiet) {
        return;
    }
    bus_quiet_run(s_masters, USB_MASTERS);
    soc_reset_reason_t rom = esp_rom_get_reset_reason(0);
    bool after = rom != RESET_REASON_CHIP_POWER_ON && rom != RESET_REASON_CORE_SW && rom != RESET_REASON_CPU0_SW;
    s_start = bus_heal_step(&s_heal, copy_ends() || copy_ends(), after, &s_why);
    if (s_start == BUS_RESET) {
        ESP_EARLY_LOGW(TAG, "no DMA transfer to the SD host or USB ends: restarting the chip");
        xTaskCreatePinnedToCore(sleep_task, "bus_reset", 4096, NULL, configMAX_PRIORITIES - 1, NULL, 0);
    }
}

/* This sleep is no news to the app or the launcher, which take a watchdog's for a crash: the reason of the start
 * before it stands. */
esp_reset_reason_t __wrap_esp_reset_reason(void) __attribute__((weak));
esp_reset_reason_t __wrap_esp_reset_reason(void)
{
    return s_start == BUS_HEALED || s_start == BUS_STUCK ? (esp_reset_reason_t)s_why : __real_esp_reset_reason();
}

void sentinel_bus_log(void)
{
    if (s_start == BUS_HEALED) {
        BUS_HEALED_LOG(TAG, "the chip's DMA bus was dead at the start; a restart of the whole chip cleared it");
    } else if (s_start == BUS_STUCK) {
        ESP_LOGE(TAG, "the chip's DMA bus is dead, and a restart did not clear it: no SD card, Wi-Fi or USB. Switch the power off and on");
    }
}
