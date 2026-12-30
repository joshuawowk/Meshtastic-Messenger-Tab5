/*
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Joshua Wowk
 *
 * The last step of the way back to Sentinel's launcher.
 *
 * Sentinel's bootloader (up to feature level 3) answers the end of an app with a reset of the whole chip,
 * low-power domain included, and that one can hang the Tab5 until it is turned off and on. It does so only while the
 * launch marker is set (LP_STORE15). So the app clears the marker and does what that reset is for itself:
 *   - it opens the clock gates of the PSRAM controller, which an app built without PSRAM closes, no core reset
 *     opens again and the launcher needs, and those of main watchdog 0, which guards the ROM's start,
 *   - it stops the DMA of the SD card host, the AHB DMA, the USB controllers and the Ethernet MAC, waits for its end
 *     and resets them (sentinel_bus.c): a reset in the middle of a transfer can leave their bus dead for all that
 *     follows,
 *   - it resets the USB controllers and the SD card host. Their resets live in the low-power domain, so a core
 *     reset leaves their DMA running, and it could write into the launcher as it starts,
 *   - it resets the digital core, as the launcher does to start an app.
 * Whatever hangs after the marker is cleared, the next boot is the launcher. Registers only, in IRAM: the flash
 * cache may be off. sentinel_bus_quiet() stalls the other core, so that it starts no transfer; the stall is lifted
 * just before the core reset, because it is a register of the low-power domain, which outlives that reset, and the
 * ROM needs core 0. The restart that goes the old way, a panic's too, gets a quiet bus as well. Should the core
 * reset not come, the RTC watchdog, which sentinel_bus_quiet() arms in place of the others, resets the digital
 * core after a second and the whole chip after another one: the launcher starts.
 *
 * The same file is in every Tab5 app that leaves in code of its own; sentinel-components' sapp_core has the
 * step for the others. Keep the copies alike.
 */
#include "sentinel_leave.h"

#include <stdint.h>

#ifndef SENTINEL_LEAVE_HOST_TEST
#include "esp_attr.h"
#include "esp_cpu.h"
#include "esp_ota_ops.h"
#include "esp_partition.h"
#include "esp_rom_sys.h"
#include "esp_system.h"
#include "riscv/rv_utils.h"
#include "soc/hp_sys_clkrst_reg.h"
#include "soc/lp_clkrst_reg.h"
#include "soc/lp_system_reg.h"
#include "soc/soc.h"
#include "sentinel_bus.h"
#endif

static DRAM_ATTR bool s_leaving;

bool sentinel_started_app(void)
{
    const esp_partition_t *run = esp_ota_get_running_partition();
    return run && run->subtype == ESP_PARTITION_SUBTYPE_APP_OTA_0 &&
           !esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_FACTORY, NULL);
}

void IRAM_ATTR sentinel_leave_step(void)
{
    rv_utils_intr_global_disable();
    REG_SET_BIT(HP_SYS_CLKRST_SOC_CLK_CTRL0_REG, HP_SYS_CLKRST_REG_PSRAM_SYS_CLK_EN);
    REG_SET_BIT(HP_SYS_CLKRST_PERI_CLK_CTRL00_REG, HP_SYS_CLKRST_REG_PSRAM_PLL_CLK_EN);
    REG_SET_BIT(HP_SYS_CLKRST_PERI_CLK_CTRL00_REG, HP_SYS_CLKRST_REG_PSRAM_CORE_CLK_EN);
    REG_SET_BIT(HP_SYS_CLKRST_SOC_CLK_CTRL2_REG, HP_SYS_CLKRST_REG_TIMERGRP0_APB_CLK_EN);
    REG_SET_BIT(HP_SYS_CLKRST_PERI_CLK_CTRL20_REG, HP_SYS_CLKRST_REG_TIMERGRP0_WDT_CLK_EN);
    REG_WRITE(LP_SYSTEM_REG_LP_STORE15_REG, 0);
    sentinel_bus_quiet();
    if (REG_GET_BIT(HP_SYS_CLKRST_SOC_CLK_CTRL1_REG, HP_SYS_CLKRST_REG_USB_OTG11_SYS_CLK_EN)) {
        REG_SET_BIT(LP_CLKRST_HP_USB_CLKRST_CTRL1_REG, LP_CLKRST_RST_EN_USB_OTG11);
        REG_CLR_BIT(LP_CLKRST_HP_USB_CLKRST_CTRL1_REG, LP_CLKRST_RST_EN_USB_OTG11);
        REG_CLR_BIT(HP_SYS_CLKRST_SOC_CLK_CTRL1_REG, HP_SYS_CLKRST_REG_USB_OTG11_SYS_CLK_EN);
        REG_CLR_BIT(LP_CLKRST_HP_USB_CLKRST_CTRL0_REG, LP_CLKRST_USB_OTG11_48M_CLK_EN);
    }
    if (REG_GET_BIT(HP_SYS_CLKRST_SOC_CLK_CTRL1_REG, HP_SYS_CLKRST_REG_USB_OTG20_SYS_CLK_EN)) {
        REG_SET_BIT(LP_CLKRST_HP_USB_CLKRST_CTRL1_REG, LP_CLKRST_RST_EN_USB_OTG20);
        REG_SET_BIT(LP_CLKRST_HP_USB_CLKRST_CTRL1_REG, LP_CLKRST_RST_EN_USB_OTG20_PHY);
        REG_CLR_BIT(LP_CLKRST_HP_USB_CLKRST_CTRL1_REG, LP_CLKRST_RST_EN_USB_OTG20_PHY);
        REG_CLR_BIT(LP_CLKRST_HP_USB_CLKRST_CTRL1_REG, LP_CLKRST_RST_EN_USB_OTG20);
        REG_CLR_BIT(HP_SYS_CLKRST_SOC_CLK_CTRL1_REG, HP_SYS_CLKRST_REG_USB_OTG20_SYS_CLK_EN);
        REG_CLR_BIT(LP_CLKRST_HP_USB_CLKRST_CTRL1_REG, LP_CLKRST_USB_OTG20_PHYREF_CLK_EN);
    }
    REG_SET_BIT(LP_CLKRST_HP_SDMMC_EMAC_RST_CTRL_REG, LP_CLKRST_RST_EN_SDMMC);
    REG_CLR_BIT(LP_CLKRST_HP_SDMMC_EMAC_RST_CTRL_REG, LP_CLKRST_RST_EN_SDMMC);
    esp_cpu_unstall(!esp_cpu_get_core_id());
    esp_rom_software_reset_system();
    while (1) {
    }
}

/* esp_restart() ends here, after the shutdown handlers; so does a panic, which goes the usual way: ESP-IDF has
 * then left its reset hint (bit 31 of LP_STORE6), and the marker stays for the bootloader to count the crash. */
void __real_esp_restart_noos(void) __attribute__((noreturn));
void __wrap_esp_restart_noos(void) __attribute__((noreturn));

void IRAM_ATTR __wrap_esp_restart_noos(void)
{
    if (!s_leaving || (REG_READ(LP_SYSTEM_REG_LP_STORE6_REG) & 0x80000000u)) {
        sentinel_bus_quiet();
        __real_esp_restart_noos();
    }
    sentinel_leave_step();
}

void sentinel_leave(void)
{
    s_leaving = sentinel_started_app();
    esp_restart();
}
