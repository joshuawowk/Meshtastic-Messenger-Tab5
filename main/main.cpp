/*
 * Meshtastic Messenger — boot.
 * --------------------------
 * Boot path (BLE radio): NVS + AppState → board bring-up → power the C6 (wlan_power) →
 * display + LVGL shell → esp_hosted (P4<->C6 SDIO) → NimBLE host → BLE
 * transport (scan/bond/sync to the fixed test radio).
 *
 * Ordering is load-bearing (PRD §4): board.begin() + wlan_power(true) must
 * precede esp_hosted_connect_to_slave() and the C6's BT controller, which must
 * precede nimble_port_init(). The shell
 * is built before the radio comes up so the user always sees chrome immediately.
 *
 * Cold-boot discipline (PRD §9.5): any change to this boot path / peripherals /
 * power rails is validated on a REAL cold battery boot — serial resets the P4.
 */

#include "esp_app_desc.h"
#include "esp_log.h"
#include "nvs_flash.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "m5_tab5_component.h"
#include "esp_hosted.h"
#include "nimble/nimble_port.h"

#include "lcd_tools.h"
#include "ui_shell.h"
#include "keyboard.h"
#include "launcher.h"
#include "app_state.h"
#include "settings.h"
#include "ble_transport.h"
#include "local_transport.h"
#include "sentinel_bus.h"
#include "app_console.h"

static const char* TAG = "mt-messenger";

static m5::tab5::m5tab5_component s_board;

extern "C" void app_main(void)
{
    ESP_LOGI(TAG, "Meshtastic Messenger %s", esp_app_get_description()->version);
    sentinel_bus_log();

    app_state_init();

    /* NVS: settings + the NimBLE bond store. Under a launcher (Sentinel or
     * bmorcelli/Launcher) the NVS partition is the launcher's and every app shares
     * it, so it is erased only when the app was flashed on its own. Without NVS the
     * app still runs; settings and bonds are just not kept. */
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        if (launcher_kind() == LAUNCHER_NONE) {
            ESP_ERROR_CHECK(nvs_flash_erase());
            ret = nvs_flash_init();
        } else {
            ESP_LOGE(TAG, "NVS: %s; not erasing the launcher's shared NVS", esp_err_to_name(ret));
        }
    }
    if (ret != ESP_OK) ESP_LOGE(TAG, "NVS unavailable (%s): settings will not be saved", esp_err_to_name(ret));

    settings_init();   /* load saved device(s) before the transport starts */

    /* Board bring-up, then power the C6 coprocessor BEFORE esp_hosted. */
    m5::tab5::m5tab5_component_config_t board_cfg = {};
    ESP_ERROR_CHECK(s_board.begin(board_cfg));
    ESP_LOGI(TAG, "powering C6 (wlan_power=ON)");
    ESP_ERROR_CHECK(s_board.wlan_power(true));
    vTaskDelay(pdMS_TO_TICKS(100));

    /* Display + LVGL shell first, so chrome is visible while the radio connects. */
    ESP_ERROR_CHECK(app_lcd_lvgl_init(s_board));
    ui_start();

    /* The shared Sentinel console on USB (sentinelctl.py); before the keyboard, so injected taps count as touches. */
    app_console_start();

    /* Physical Tab5 keyboard (optional accessory) — an LVGL keypad input device
     * and a focus group over the whole UI (board/keypad.cpp, ui_kbd_attach()).
     * Best-effort: absence is logged, not fatal. */
    kbd_start();

    /* Local radio: the Tab5's own LoRa module runs a Meshtastic node in-process. No C6 / BLE is needed, so skip them. */
    if (settings_get_transport() == TRANSPORT_LOCAL) {
        ESP_LOGI(TAG, "transport: local LoRa module");
        local_transport_start();
        return;
    }

    /* P4<->C6 transport (esp-hosted 2.12: the link to the C6 slave, which resets it first), the C6's BLE
     * controller, then the NimBLE host, then our BLE transport. A failure is logged and leaves the app on its
     * no-radio screens instead of aborting. */
    ESP_LOGI(TAG, "esp_hosted_connect_to_slave()");
    if (esp_hosted_connect_to_slave() != ESP_OK) {
        ESP_LOGE(TAG, "esp-hosted: no link to the C6; Bluetooth is unavailable");
        return;
    }
    esp_hosted_coprocessor_fwver_t fw = {};
    if (esp_hosted_get_coprocessor_fwversion(&fw) == ESP_OK) {
        ESP_LOGI(TAG, "C6 co-processor firmware %lu.%lu.%lu", (unsigned long)fw.major1, (unsigned long)fw.minor1,
                 (unsigned long)fw.patch1);
    } else {
        ESP_LOGW(TAG, "could not read the C6 firmware version");
    }
    if (esp_hosted_bt_controller_init() != ESP_OK) ESP_LOGW(TAG, "esp_hosted_bt_controller_init failed");
    if (esp_hosted_bt_controller_enable() != ESP_OK) ESP_LOGW(TAG, "esp_hosted_bt_controller_enable failed");

    ret = nimble_port_init();
    if (ret != ESP_OK) { ESP_LOGE(TAG, "nimble_port_init: %s", esp_err_to_name(ret)); return; }

    ble_transport_start();

    ESP_LOGI(TAG, "M1 init done; waiting for BLE sync...");
}
