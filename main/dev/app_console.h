// The shared Sentinel console (sentinelctl.py) on USB: sapp_core's commands plus shot, tap, kbd and meshtastic.
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

/* Once, from app_main, after ui_start() and before kbd_start(). */
void app_console_start(void);

#ifdef __cplusplus
}
#endif
