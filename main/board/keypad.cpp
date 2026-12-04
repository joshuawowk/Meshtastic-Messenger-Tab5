// Tab5 Keyboard -> LVGL keypad input device. See keypad.h.
// SPDX-License-Identifier: GPL-3.0-only
//
// HID mode reports each key as {modifier, USB HID usage}; a usage of 0 is "all
// keys released". Usages and the modifier layout are the USB HID ones (letters
// 0x04-0x1D, digits 0x1E-0x27, Enter 0x28, Esc 0x29, Backspace 0x2A, Tab 0x2B,
// Space 0x2C, punctuation 0x2D-0x38, Home 0x4A, PgUp 0x4B, Delete 0x4C, End 0x4D,
// PgDn 0x4E, Right 0x4F, Left 0x50, Down 0x51, Up 0x52, keypad Enter 0x58), US
// layout. A key is reported pressed until the module's release event, so LVGL's own
// keypad repeat (400 ms, then every 60 ms) handles a held key.

#include "keypad.h"

#include <stdio.h>
#include <string.h>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"

namespace {

const char* TAG = "keypad";

/* Modifier byte: HID layout with the left and right keys paired. */
constexpr uint8_t MOD_CTRL  = 0x11;
constexpr uint8_t MOD_SHIFT = 0x22;
constexpr uint8_t MOD_ALT   = 0x44;

enum : uint8_t {
    K_A = 0x04, K_D = 0x07, K_Z = 0x1D, K_1 = 0x1E, K_0 = 0x27,
    K_ENTER = 0x28, K_ESC = 0x29, K_BKSP = 0x2A, K_TAB = 0x2B, K_SPACE = 0x2C,
    K_MINUS = 0x2D, K_SLASH = 0x38, K_HOME = 0x4A, K_DEL = 0x4C, K_END = 0x4D,
    K_RIGHT = 0x4F, K_LEFT = 0x50, K_DOWN = 0x51, K_UP = 0x52, K_KP_ENTER = 0x58,
    K_MOD_FIRST = 0xE0, K_MOD_LAST = 0xE7,   /* the modifier keys themselves */
};

/* 0x2D..0x38 (- = [ ] \ non-US# ; ' ` , . /): unshifted and shifted. 0x32 is the
 * non-US "#" key, which this keyboard does not have. */
const char kSym[]  = "-=[]\\#;'`,./";
const char kSymS[] = "_+{}|~:\"~<>?";
const char kNum[]  = "1234567890";
const char kNumS[] = "!@#$%^&*()";

QueueHandle_t    s_queue   = nullptr;
lv_indev_t*      s_indev   = nullptr;
keypad_filter_fn s_filter  = nullptr;
char             s_unmapped[24] = {};

/* Queue items are LVGL keys; this one is "all keys released". */
constexpr uint32_t Q_RELEASE = 0;

constexpr uint16_t LONG_PRESS_MS   = 400;     /* held this long, LVGL starts repeating */
constexpr uint16_t REPEAT_MS       = 60;      /* LVGL's repeat period (in steps of the indev read period) */
constexpr uint32_t MAX_HOLD_MS     = 10000;   /* a press with no release for this long is released */

/* Reporting state (LVGL task only). */
uint32_t s_last_key = 0;           /* the key last reported (for its release) */
bool     s_held = false;           /* reported PRESSED, release not yet seen: LVGL repeats it */
uint32_t s_held_since = 0;         /* lv_tick_get() when it was pressed */
uint32_t s_next = 0;               /* a press to report on the read after the old key's release */
bool     s_release_next = false;   /* a one-shot key's release is due on the next read */

/* Enter and Esc act once however long they are held (a held Enter would otherwise
 * start LVGL's long-press events on the control). Everything else repeats. */
bool one_shot(uint32_t key) { return key == LV_KEY_ENTER || key == LV_KEY_ESC; }

void report_press(lv_indev_data_t* data, uint32_t key)
{
    s_last_key = key;
    data->key = key;
    data->state = LV_INDEV_STATE_PRESSED;
    if (one_shot(key)) {
        s_release_next = true;
        data->continue_reading = true;       /* read the release straight away */
    } else {
        s_held = true;
        s_held_since = lv_tick_get();
        data->continue_reading = false;      /* stays PRESSED on later reads: LVGL repeats it */
    }
}

void report_release(lv_indev_data_t* data)
{
    data->key = s_last_key;
    data->state = LV_INDEV_STATE_RELEASED;
    s_held = false;
    data->continue_reading = s_queue && uxQueueMessagesWaiting(s_queue) > 0;
}

/* LVGL read callback (LVGL task). A queued key is run through the UI filter once,
 * then reported PRESSED. It stays PRESSED on every read until the module's release
 * event is popped (or MAX_HOLD_MS passes), which is what makes LVGL repeat it. A new
 * press while one is held first releases the old one for a read. */
void read_cb(lv_indev_t*, lv_indev_data_t* data)
{
    if (s_release_next) {
        s_release_next = false;
        report_release(data);
        return;
    }
    if (s_next) {
        uint32_t k = s_next;
        s_next = 0;
        report_press(data, k);
        return;
    }

    uint32_t item = 0;
    while (s_queue && xQueueReceive(s_queue, &item, 0) == pdTRUE) {
        if (item == Q_RELEASE) {
            if (s_held) { report_release(data); return; }
            continue;
        }
        uint32_t key = s_filter ? s_filter(item) : item;   /* once per press, never per repeat */
        if (s_held) {                       /* a different key went down: let go of the old one first */
            s_next = key;
            report_release(data);
            data->continue_reading = true;
            return;
        }
        if (!key) continue;                 /* swallowed: never reported as pressed */
        report_press(data, key);
        return;
    }

    if (s_held && lv_tick_elaps(s_held_since) > MAX_HOLD_MS) {   /* a lost release must not repeat forever */
        report_release(data);
        return;
    }
    data->key = s_last_key;
    data->state = s_held ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
    data->continue_reading = false;
}

}  // namespace

uint32_t keypad_translate(uint8_t modifier, uint8_t keycode)
{
    if (keycode == 0 || (keycode >= K_MOD_FIRST && keycode <= K_MOD_LAST)) return 0;

    const bool ctrl  = (modifier & MOD_CTRL) != 0;
    const bool alt   = (modifier & MOD_ALT) != 0;
    const bool shift = (modifier & MOD_SHIFT) != 0;

    if (ctrl && !alt && keycode == K_D) return KEYPAD_KEY_DIAG;
    if (ctrl || alt) return 0;   /* other chords are not text */

    switch (keycode) {
    case K_ENTER:
    case K_KP_ENTER: return LV_KEY_ENTER;
    case K_ESC:      return LV_KEY_ESC;
    case K_BKSP:     return LV_KEY_BACKSPACE;
    case K_DEL:      return LV_KEY_DEL;
    case K_TAB:      return shift ? LV_KEY_PREV : LV_KEY_NEXT;
    case K_SPACE:    return ' ';
    case K_HOME:     return LV_KEY_HOME;
    case K_END:      return LV_KEY_END;
    case K_RIGHT:    return LV_KEY_RIGHT;
    case K_LEFT:     return LV_KEY_LEFT;
    case K_DOWN:     return LV_KEY_DOWN;
    case K_UP:       return LV_KEY_UP;
    default: break;
    }
    if (keycode >= K_A && keycode <= K_Z) return (uint32_t)(keycode - K_A) + (shift ? 'A' : 'a');
    if (keycode >= K_1 && keycode <= K_0) return (uint32_t)(shift ? kNumS : kNum)[keycode - K_1];
    if (keycode >= K_MINUS && keycode <= K_SLASH && keycode != 0x32)
        return (uint32_t)(shift ? kSymS : kSym)[keycode - K_MINUS];
    return 0;
}

void keypad_feed(uint8_t modifier, uint8_t keycode)
{
    if (keycode == 0) {                       /* all keys released */
        uint32_t rel = Q_RELEASE;
        if (s_queue) xQueueSend(s_queue, &rel, 0);
        return;
    }
    uint32_t key = keypad_translate(modifier, keycode);
    if (!key) {
        if (keycode < K_MOD_FIRST || keycode > K_MOD_LAST) {   /* a bare Shift / Ctrl press is not news */
            snprintf(s_unmapped, sizeof(s_unmapped), "0x%02x mod 0x%02x", (unsigned)keycode, (unsigned)modifier);
            ESP_LOGI(TAG, "no key for HID usage %s", s_unmapped);
        }
        return;
    }
    if (s_queue) xQueueSend(s_queue, &key, 0);
}

const char* keypad_last_unmapped(void)
{
    return s_unmapped;
}

lv_indev_t* keypad_create(lv_group_t* group, keypad_filter_fn filter)
{
    if (s_indev) return s_indev;
    s_queue = xQueueCreate(32, sizeof(uint32_t));
    if (!s_queue) {
        ESP_LOGE(TAG, "key queue alloc failed; physical keyboard disabled");
        return nullptr;
    }
    s_filter = filter;

    s_indev = lv_indev_create();
    if (!s_indev) {
        ESP_LOGE(TAG, "lv_indev_create failed");
        vQueueDelete(s_queue);
        s_queue = nullptr;
        return nullptr;
    }
    lv_indev_set_type(s_indev, LV_INDEV_TYPE_KEYPAD);
    lv_indev_set_read_cb(s_indev, read_cb);
    lv_indev_set_display(s_indev, lv_display_get_default());
    lv_indev_set_long_press_time(s_indev, LONG_PRESS_MS);
    lv_indev_set_long_press_repeat_time(s_indev, REPEAT_MS);
    lv_indev_set_group(s_indev, group);
    return s_indev;
}
