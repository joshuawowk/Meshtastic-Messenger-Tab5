/*
 * Meshtastic Messenger
 * SPDX-License-Identifier: GPL-3.0-only
 *
 * Host test of sentinel_leave.c (included): which restart takes the step, the order of its register writes, and that
 * the DMA bus is quiet before either reset.
 */
#include <setjmp.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static char s_steps[2000];
static jmp_buf s_out;
static uint32_t s_hint;
static bool s_usb_host, s_sentinel, s_factory, s_panic;

static void step(const char *op, const char *what)
{
    strcat(s_steps, s_steps[0] ? " " : "");
    strcat(s_steps, op);
    strcat(s_steps, what);
}

/* What sentinel_leave.c uses from ESP-IDF. */
#define DRAM_ATTR
#define IRAM_ATTR
#define REG_SET_BIT(reg, bit) step("+", #bit)
#define REG_CLR_BIT(reg, bit) step("-", #bit)
#define REG_GET_BIT(reg, bit) (s_usb_host && strstr(#bit, "OTG20") != NULL)
#define REG_WRITE(reg, v) step(#reg "=", #v)
#define REG_READ(reg) s_hint
typedef struct {
    int subtype;
} esp_partition_t;
enum { ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_FACTORY = 0, ESP_PARTITION_SUBTYPE_APP_OTA_0 = 16 };
static const esp_partition_t OTA_0 = {ESP_PARTITION_SUBTYPE_APP_OTA_0}, FACTORY = {ESP_PARTITION_SUBTYPE_APP_FACTORY};
static const esp_partition_t *esp_ota_get_running_partition(void) { return s_sentinel || s_factory ? &OTA_0 : &FACTORY; }
static const esp_partition_t *esp_partition_find_first(int type, int subtype, const char *label)
{
    (void)type; (void)subtype; (void)label;
    return s_sentinel ? NULL : &FACTORY;
}
static void rv_utils_intr_global_disable(void) { step("irq-off", ""); }
static void esp_rom_software_reset_system(void) { step("core-reset", ""); longjmp(s_out, 1); }
static uint32_t sentinel_bus_quiet(void) { step("bus-quiet", ""); return 0; }
static int esp_cpu_get_core_id(void) { return 1; }
static void esp_cpu_unstall(int core) { step("unstall-core", core == 0 ? "0" : "?"); }     /* or the ROM never starts */
static void esp_restart(void) __attribute__((noreturn));

#define SENTINEL_LEAVE_HOST_TEST
#include "sentinel_leave.c"

void __real_esp_restart_noos(void) { step("old-way", ""); longjmp(s_out, 1); }
static void esp_restart(void)
{
    step("handlers", "");
    if (s_panic) {
        s_hint = 0x80040004u;
    }
    __wrap_esp_restart_noos();
}

static int s_failed;
static void expect(void (*leave)(void), const char *want)
{
    s_steps[0] = 0;
    s_hint = 0;
    s_leaving = false;
    if (!setjmp(s_out)) {
        leave();
    }
    if (strcmp(s_steps, want)) {
        s_failed++;
        printf("FAIL\n want: %s\n  got: %s\n", want, s_steps);
    }
}

#define GATES "irq-off +HP_SYS_CLKRST_REG_PSRAM_SYS_CLK_EN +HP_SYS_CLKRST_REG_PSRAM_PLL_CLK_EN " \
              "+HP_SYS_CLKRST_REG_PSRAM_CORE_CLK_EN +HP_SYS_CLKRST_REG_TIMERGRP0_APB_CLK_EN " \
              "+HP_SYS_CLKRST_REG_TIMERGRP0_WDT_CLK_EN LP_SYSTEM_REG_LP_STORE15_REG=0 bus-quiet "
#define USB   "+LP_CLKRST_RST_EN_USB_OTG20 +LP_CLKRST_RST_EN_USB_OTG20_PHY -LP_CLKRST_RST_EN_USB_OTG20_PHY " \
              "-LP_CLKRST_RST_EN_USB_OTG20 -HP_SYS_CLKRST_REG_USB_OTG20_SYS_CLK_EN -LP_CLKRST_USB_OTG20_PHYREF_CLK_EN "
#define OLD   "bus-quiet old-way"
#define END   "+LP_CLKRST_RST_EN_SDMMC -LP_CLKRST_RST_EN_SDMMC unstall-core0 core-reset"

int main(void)
{
    s_factory = true;                               /* another launcher: its marker is not ours */
    expect(sentinel_leave, "handlers " OLD);
    s_factory = false;                              /* flashed on its own */
    expect(sentinel_leave, "handlers " OLD);
    s_sentinel = true;
    expect(sentinel_leave, "handlers " GATES END);  /* the marker goes before anything that could hang */
    expect(sentinel_leave_step, GATES END);
    s_usb_host = true;                              /* a USB host left running */
    expect(sentinel_leave, "handlers " GATES USB END);
    expect(esp_restart, "handlers " OLD);           /* any other restart starts the app again */
    s_panic = true;                                 /* a panic on the way out stays a crash, with a quiet bus */
    expect(sentinel_leave, "handlers " OLD);
    s_sentinel = false;                             /* and a panic without Sentinel */
    expect(esp_restart, "handlers " OLD);
    printf("sentinel_leave: %s\n", s_failed ? "FAILED" : "ok");
    return s_failed != 0;
}
