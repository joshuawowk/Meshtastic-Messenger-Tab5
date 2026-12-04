/*
 * Meshtastic Messenger — physical keyboard driver glue. See keyboard.h.
 *
 * The M5Tab5Keyboard driver's poll task calls key_cb() off the LVGL task, so
 * key_cb() only translates the HID event and queues the key (keypad_feed): it never
 * touches LVGL. The LVGL keypad input device (keypad.cpp) pops that queue on the
 * LVGL task. We use POLLING (not the hardware INT) deliberately: it needs no
 * GPIO ISR and so can't perturb the esp_hosted/SDIO interrupt path that the
 * cold-boot gate guards (PRD §4). A 20 ms poll is imperceptible for typing.
 */

#include "keyboard.h"

#include "esp_log.h"

#include "lvgl_port.h"
#include "m5_tab5_keyboard.h"
#include "keypad.h"
#include "ui_shell.h"

static const char* TAG = "kbd";

static m5::M5Tab5Keyboard s_kb;

/* Driver poll-task context. Keep it short: translate and enqueue. A key code of
 * 0 is "all keys released"; keypad_feed queues it as a release. */
static void key_cb(m5_tab5_key_event_t ev, void* /*arg*/)
{
    if (ev.type != M5_TAB5_KB_MODE_HID) return;
    keypad_feed(ev.hid_modifier, ev.hid_key_code);
}

void kbd_start(void)
{
    /* Self-created master bus on I2C_NUM_1 (the keyboard's dedicated pins),
     * polling mode — independent of the board's system I2C. */
    m5_tab5_kb_err_t err =
        s_kb.begin(I2C_NUM_1, M5_TAB5_KB_DEFAULT_ADDR, M5_TAB5_KB_DEFAULT_SDA, M5_TAB5_KB_DEFAULT_SCL,
                   M5_TAB5_KB_I2C_FREQ_400K, M5_TAB5_KB_INT_MODE_POLLING);
    if (err != M5_TAB5_KB_OK) {
        ESP_LOGW(TAG, "keyboard not detected (err=%d); using on-screen input only", err);
        return;  /* non-fatal — touch OSK still works */
    }

    /* The input device and the focus group exist before the first key can arrive. */
    if (!lvgl_port_lock(1000)) {
        ESP_LOGE(TAG, "could not lock LVGL; physical keyboard disabled");
        return;
    }
    lv_indev_t* indev = keypad_create(ui_kbd_attach(), ui_kbd_filter);
    lvgl_port_unlock();
    if (!indev) return;   /* keypad_create logged why */

    s_kb.setInterruptMode(M5_TAB5_KB_INT_MODE_POLLING, 20);  /* 20 ms poll */
    s_kb.enableHIDMode(key_cb, nullptr);                     /* {modifier, USB HID usage} per event */

    uint8_t ver = 0;
    s_kb.getVersion(&ver);
    ESP_LOGI(TAG, "physical keyboard ready (FW 0x%02X)", ver);
}
