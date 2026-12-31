#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_partition.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "nvs_flash.h"
#include "soc/hp_sys_clkrst_struct.h"
#include "soc/lp_clkrst_struct.h"
#include "soc/lp_system_struct.h"
#include "soc/usb_serial_jtag_struct.h"
#include "sapp.h"
#include "sapp_console.h"
#include "sapp_log.h"
#include "sapp_settings.h"
#include "sentinel_leave.h"
#include "sentinel_bus.h"

static const char *TAG = "sapp";

static const sapp_info_t *s_info;

#define MAX_EXIT_FNS 8
static sapp_exit_fn_t s_exit_fns[MAX_EXIT_FNS];
static int s_nexit;

/*
 * Both USB controllers to their reset state with their clocks off, and USB-C back to the
 * console. A session that crashed or restarted may have left one running - a TinyUSB
 * device on OTG FS, a USB host on the HS controller with its DMA - and their resets live in
 * LP_AON_CLKRST, which a software reset leaves alone. Register writes only: also called
 * from the panic handler (crashlog.c).
 */
void sapp_usb_hw_reset(void)
{
    if (HP_SYS_CLKRST.soc_clk_ctrl1.reg_usb_otg11_sys_clk_en) {
        LP_AON_CLKRST.hp_usb_clkrst_ctrl1.rst_en_usb_otg11 = 1;
        LP_AON_CLKRST.hp_usb_clkrst_ctrl1.rst_en_usb_otg11 = 0;
        HP_SYS_CLKRST.soc_clk_ctrl1.reg_usb_otg11_sys_clk_en = 0;
        LP_AON_CLKRST.hp_usb_clkrst_ctrl0.usb_otg11_48m_clk_en = 0;
    }
    if (HP_SYS_CLKRST.soc_clk_ctrl1.reg_usb_otg20_sys_clk_en) {
        LP_AON_CLKRST.hp_usb_clkrst_ctrl1.rst_en_usb_otg20 = 1;
        LP_AON_CLKRST.hp_usb_clkrst_ctrl1.rst_en_usb_otg20_phy = 1;
        LP_AON_CLKRST.hp_usb_clkrst_ctrl1.rst_en_usb_otg20_phy = 0;
        LP_AON_CLKRST.hp_usb_clkrst_ctrl1.rst_en_usb_otg20 = 0;
        HP_SYS_CLKRST.soc_clk_ctrl1.reg_usb_otg20_sys_clk_en = 0;
        LP_AON_CLKRST.hp_usb_clkrst_ctrl1.usb_otg20_phyref_clk_en = 0;
    }
    if (LP_SYS.usb_ctrl.sw_hw_usb_phy_sel || LP_SYS.usb_ctrl.sw_usb_phy_sel) {
        LP_SYS.usb_ctrl.sw_usb_phy_sel = 0;
        LP_SYS.usb_ctrl.sw_hw_usb_phy_sel = 0;
        USB_SERIAL_JTAG.conf0.usb_pad_enable = 1;
    }
}

/* Before app_main: nothing a previous session left running may run into this one. */
__attribute__((constructor(101))) static void sapp_early_usb_reset(void)
{
    sapp_usb_hw_reset();
}

const sapp_info_t *sapp_info(void)
{
    return s_info;
}

void sapp_on_exit(sapp_exit_fn_t fn)
{
    if (s_nexit < MAX_EXIT_FNS) {
        s_exit_fns[s_nexit++] = fn;
    }
}

/*
 * Both bits 0 (the power-on value): USB-Serial-JTAG on PHY 0 (USB-C), OTG FS on PHY 1.
 * sw_hw_usb_phy_sel = 1 hands the choice to sw_usb_phy_sel; sw_usb_phy_sel = 1 swaps them.
 * ESP-IDF v5.4.1's usb_*_ll_phy_select() fall through their `case 0`, so write the bits.
 */
void sapp_usb_c_to_console(void)
{
    LP_SYS.usb_ctrl.sw_usb_phy_sel = 0;
    LP_SYS.usb_ctrl.sw_hw_usb_phy_sel = 0;
    USB_SERIAL_JTAG.conf0.usb_pad_enable = 1;
}

void sapp_usb_c_to_otg(void)
{
    /* USB-Serial-JTAG ends up on PHY 1, whose pads double as I2S pins on the Tab5: keep
     * its pull-ups and drivers off them. */
    USB_SERIAL_JTAG.conf0.usb_pad_enable = 0;
    LP_SYS.usb_ctrl.sw_hw_usb_phy_sel = 1;
    LP_SYS.usb_ctrl.sw_usb_phy_sel = 1;
}

bool sapp_usb_c_is_otg(void)
{
    return LP_SYS.usb_ctrl.sw_hw_usb_phy_sel && LP_SYS.usb_ctrl.sw_usb_phy_sel;
}

bool sapp_under_sentinel(void)
{
    const esp_partition_t *run = esp_ota_get_running_partition();
    const esp_partition_t *fac = esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_FACTORY, NULL);
    return run && run->subtype == ESP_PARTITION_SUBTYPE_APP_OTA_0 && !fac;
}

static void run_exit_fns(void)
{
    for (int i = s_nexit - 1; i >= 0; i--) {
        s_exit_fns[i]();
    }
    s_nexit = 0;
    sapp_usb_c_to_console();
}

void sapp_restart(void)
{
    ESP_LOGW(TAG, "restarting");
    run_exit_fns();
    vTaskDelay(pdMS_TO_TICKS(50));
    esp_restart();
}

/* The app's own way out (main/board/launcher.cpp), so the console leaves the way the screen does. It returns only
 * when there is no launcher. */
void launcher_return(void) __attribute__((weak));

void sapp_return_to_launcher(void)
{
    ESP_LOGW(TAG, "returning to the launcher");
    run_exit_fns();
    if (launcher_return) {
        launcher_return();
    }
    /* A blank otadata makes Sentinel's bootloader start its launcher. */
    const esp_partition_t *otadata =
        esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_OTA, NULL);
    if (otadata) {
        esp_partition_erase_range(otadata, 0, otadata->size);
    }
    vTaskDelay(pdMS_TO_TICKS(50));
    sentinel_leave();
}

/* Any esp_restart() not made through the functions above. A panic skips shutdown handlers;
 * then the next boot fixes the mapping in sapp_init(), and Sentinel's launcher does the same
 * when it starts. */
static void on_shutdown(void)
{
    sapp_usb_c_to_console();
}

const char *sapp_reset_reason_str(void)
{
    switch (esp_reset_reason()) {
    case ESP_RST_POWERON: return "power-on";
    case ESP_RST_EXT: return "external";
    case ESP_RST_SW: return "software";
    case ESP_RST_PANIC: return "panic";
    case ESP_RST_INT_WDT: return "interrupt watchdog";
    case ESP_RST_TASK_WDT: return "task watchdog";
    case ESP_RST_WDT: return "watchdog";
    case ESP_RST_DEEPSLEEP: return "deep sleep";
    case ESP_RST_BROWNOUT: return "brown-out";
    case ESP_RST_SDIO: return "sdio";
    case ESP_RST_USB: return "usb";
    case ESP_RST_JTAG: return "jtag";
    case ESP_RST_EFUSE: return "efuse";
    case ESP_RST_PWR_GLITCH: return "power glitch";
    case ESP_RST_CPU_LOCKUP: return "cpu lockup";
    default: return "unknown";
    }
}

void cmds_core_register(void);
void crashlog_persist(void);

esp_err_t sapp_init(const sapp_info_t *info)
{
    s_info = info;
    if (LP_SYS.usb_ctrl.sw_hw_usb_phy_sel || LP_SYS.usb_ctrl.sw_usb_phy_sel) {
        sapp_usb_c_to_console();
    }
    logring_init();
    sentinel_bus_log();
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        /* Under a launcher this NVS is shared with the launcher and every app (Wi-Fi passwords,
         * keys): erase it only when the app runs from the factory partition, flashed on its own.
         * Otherwise log and run without saved settings. */
        const esp_partition_t *run = esp_ota_get_running_partition();
        if (run && run->subtype == ESP_PARTITION_SUBTYPE_APP_FACTORY) {
            ESP_LOGW(TAG, "NVS unreadable (%s); erasing it (flashed on its own)", esp_err_to_name(err));
            err = nvs_flash_erase();
            if (err == ESP_OK) {
                err = nvs_flash_init();
            }
        } else {
            ESP_LOGE(TAG, "NVS unreadable (%s); not erasing the shared NVS", esp_err_to_name(err));
        }
    }
    if (err == ESP_OK) {
        err = cfg_init();
        crashlog_persist();
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "settings unavailable: %s", esp_err_to_name(err));
    }
    esp_register_shutdown_handler(on_shutdown);
    cmds_core_register();
    console_start();
    const esp_app_desc_t *d = esp_app_get_description();
    ESP_LOGI(TAG, "%s %s (%s) starting: reset %s, %s", info->name, d->version, d->project_name,
             sapp_reset_reason_str(), sapp_under_sentinel() ? "under Sentinel" : "standalone");
    return err;
}
