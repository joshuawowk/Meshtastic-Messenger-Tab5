// Tab5 Keyboard -> LVGL keypad input device.
// SPDX-License-Identifier: GPL-3.0-only
//
// The keyboard module runs in HID mode: each event is {modifier, USB HID usage}.
// The driver's poll task translates it (keypad_feed) and posts an LVGL key code
// to a FreeRTOS queue; it never touches LVGL. An LVGL keypad indev
// (keypad_create) pops that queue from its read callback on the LVGL task, so
// the UI sees the same press / release stream a hardware keypad would give it. A key
// stays pressed until the module's release event, so LVGL's own keypad repeat
// (400 ms, then every 60 ms) repeats Backspace, arrows, Tab and typed characters.
#pragma once

#include <stdint.h>

#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

/* A key that is not an LVGL key: Ctrl+D, the diagnostics-strip shortcut. It only
 * ever reaches the UI's keypad_filter_fn; it is never delivered to a widget. */
#define KEYPAD_KEY_DIAG 0x40000001u

/* Turn one HID event into an LVGL key code (LV_KEY_*, an ASCII code
 * 0x20..0x7e, or KEYPAD_KEY_DIAG). `modifier` is the module's byte (HID layout,
 * left and right keys paired: Ctrl 0x11, Shift 0x22, Alt 0x44, tested with &);
 * `keycode` is the USB HID usage. Returns 0 for no key: a release (keycode 0), a
 * bare modifier key, an unmapped usage, or a Ctrl / Alt chord other than Ctrl+D.
 * Pure: touches no LVGL and no FreeRTOS state. */
uint32_t keypad_translate(uint8_t modifier, uint8_t keycode);

/* Translate an event and queue the key; keycode 0 ("all keys released") queues a
 * release, which ends the key the indev is holding. Any task; never blocks and never calls
 * LVGL. Drops the key when the queue is full or keypad_create() has not run. */
void keypad_feed(uint8_t modifier, uint8_t keycode);

/* The last event keypad_translate() had no mapping for, as "0x46 mod 0x00"
 * (empty if none), for the on-screen diagnostics strip. Written on the driver task, read on the LVGL task. */
const char* keypad_last_unmapped(void);

/* Called on the LVGL task for every queued key before it reaches LVGL. Returns
 * the key to deliver, or 0 to swallow it (the UI handled it, or it means nothing
 * here). */
typedef uint32_t (*keypad_filter_fn)(uint32_t key);

/* Create the queue and the LVGL keypad indev, bound to `group`. Call with the
 * LVGL lock held. Returns NULL if it could not be created. */
lv_indev_t* keypad_create(lv_group_t* group, keypad_filter_fn filter);

#ifdef __cplusplus
}
#endif
