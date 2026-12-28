/*
 * Meshtastic Messenger — app shell (UI layer).
 *
 * Threading model (PRD §5): ALL LVGL object work happens on the LVGL task.
 * Later milestones' backend (BLE/protocol) will never touch LVGL directly — it
 * mutates a mutex-guarded AppState and the UI renders from an immutable
 * snapshot. This M0 shell is static chrome only: left rail (NODES / CHAT /
 * RADIO), status bar, and empty content panels. No live data, no BLE.
 */
#pragma once

#include <stdint.h>

#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Build the app shell on the active screen. Call once after app_lcd_lvgl_init()
 * succeeds. Locks LVGL internally. */
void ui_start(void);

/* Tab5 Keyboard support. Both functions run on the LVGL task (or with the LVGL
 * lock held); the keyboard driver's task never calls them.
 *
 * ui_kbd_attach(): create the focus group the keypad input device is bound to,
 * fill it with the controls of the current view, and return it. Call once, with
 * the LVGL lock held, only when a keyboard is present — without one no group
 * exists and the UI behaves exactly as for touch alone.
 *
 * ui_kbd_filter(): called by the keypad input device for each key before LVGL
 * sees it (arrows become focus moves, Esc goes back, PIN digits and the Radio
 * view's 1 / 2 keys are handled here). Returns the key to deliver, or 0 to
 * swallow it. */
lv_group_t* ui_kbd_attach(void);
uint32_t ui_kbd_filter(uint32_t key);

/* For the console, with the LVGL lock held: controls in the focus group, bubbles in the chat. */
int ui_kbd_controls(void);
uint32_t ui_chat_bubbles(void);

#ifdef __cplusplus
}
#endif
