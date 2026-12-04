/*
 * Meshtastic Messenger — which launcher started the app, and how to go back to it.
 * SPDX-License-Identifier: GPL-3.0-only
 *
 * The app runs three ways:
 *  - flashed on its own at 0x0 with this repo's partition table: it runs from the
 *    factory partition and owns the whole flash;
 *  - under Sentinel Bootloader: it runs as ota_0 in a table with no factory row;
 *  - under bmorcelli/Launcher: it runs from an ota slot and the Launcher is the
 *    factory app.
 * Under a launcher the NVS partition is the launcher's and is shared by every app,
 * so the app must never erase it.
 */
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    LAUNCHER_NONE = 0,   /* flashed on its own */
    LAUNCHER_SENTINEL,   /* Sentinel Bootloader */
    LAUNCHER_OTHER,      /* bmorcelli/Launcher or another launcher with a factory app */
} launcher_kind_t;

/* Worked out once from the partition table, then cached. */
launcher_kind_t launcher_kind(void);

/* "Sentinel" or "Launcher"; NULL when flashed on its own. */
const char* launcher_name(void);

/* Blank otadata so the next boot starts the launcher, then restart. Both launchers
 * fall back to themselves when otadata is blank. Does nothing when flashed on its own. */
void launcher_return(void);

#ifdef __cplusplus
}
#endif
