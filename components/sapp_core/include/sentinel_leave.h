/*
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Joshua Wowk
 *
 * The last step of the way back to Sentinel's launcher (sentinel_leave.c).
 */
#pragma once
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Sentinel started this app: it runs as ota_0 of a table without a factory app. */
bool sentinel_started_app(void);

/*
 * After otadata is erased, in place of esp_restart(): the same restart, shutdown handlers included, but under
 * Sentinel it ends in sentinel_leave_step(). Without Sentinel it is esp_restart(). A panic on the way still
 * counts as a crash of the app. Needs the linker option -Wl,--wrap=esp_restart_noos.
 */
void sentinel_leave(void) __attribute__((noreturn));

/* The step alone, at once and without shutdown handlers. Only when sentinel_started_app(). */
void sentinel_leave_step(void) __attribute__((noreturn));

#ifdef __cplusplus
}
#endif
