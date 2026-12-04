/*
 * Meshtastic Messenger — physical keyboard input (M5Stack Tab5 Keyboard, A164).
 *
 * The 70-key STM32 keyboard module hangs off its own I2C bus (addr 0x6D,
 * SDA=0 / SCL=1) — independent of the board's system I2C. We run it in HID mode
 * (each event is {modifier, USB HID usage}; usage 0 = released) and poll it from
 * the driver's own task. Each event is translated to an LVGL key and queued
 * (keypad.h); an LVGL keypad input device delivers the keys to the UI, which
 * keeps one focus group over the controls of the current view
 * (ui_kbd_attach() / ui_kbd_filter() in ui_shell.h).
 *
 * Init is best-effort: if the keyboard isn't attached, kbd_start() logs and
 * returns — no input device or focus group is created, and touch input is
 * unchanged.
 */
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

/* Bring up the physical keyboard and its LVGL input device. Call once after the
 * UI shell exists (ui_start()). Takes the LVGL lock itself. Non-fatal if no
 * keyboard is present. */
void kbd_start(void);

#ifdef __cplusplus
}
#endif
