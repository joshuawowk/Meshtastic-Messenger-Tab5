/*
 * Sentinel app core: the lifecycle every app in this repository shares.
 *
 * An app runs under Sentinel Bootloader as a "view": its image is ota_0, it has its own NVS,
 * and a reset or power cycle returns to the launcher. See docs/app-guidelines.md.
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    const char *name;   /* shown to people: "Sentinel KVM" */
    const char *id;     /* short, lower case, no spaces: "kvm" (hostname, NVS) */
} sapp_info_t;

/*
 * First call in app_main(). Gives USB-C back to the USB-Serial-JTAG console if a previous
 * run left the PHYs remapped, initialises NVS and the settings store, hooks the log into
 * the ring buffer and starts the console on USB-Serial-JTAG.
 */
esp_err_t sapp_init(const sapp_info_t *info);
const sapp_info_t *sapp_info(void);

/* True when started by Sentinel Bootloader: an ota_0 image and no factory partition. */
bool sapp_under_sentinel(void);

/* Functions run, newest first, before the app restarts or returns to the launcher. */
typedef void (*sapp_exit_fn_t)(void);
void sapp_on_exit(sapp_exit_fn_t fn);

/* Erase otadata and restart: Sentinel starts its launcher. Standalone it just restarts. */
void sapp_return_to_launcher(void) __attribute__((noreturn));
/* Restart this app (under Sentinel the launch stays armed). */
void sapp_restart(void) __attribute__((noreturn));

/*
 * The USB-C connector is wired to the P4's internal full-speed PHY 0. By default that PHY
 * belongs to USB-Serial-JTAG (console, esptool, reset). The USB OTG FS controller can be
 * moved onto it to make the Tab5 a USB device on USB-C; the console then moves to PHY 1,
 * whose pads (GPIO 26/27) are not connected to any connector. The mapping lives in LP_SYS
 * and survives every reset except a power cycle.
 */
void sapp_usb_c_to_console(void);
void sapp_usb_c_to_otg(void);
bool sapp_usb_c_is_otg(void);
/* Reset both USB controllers (if clocked) and give USB-C back to the console. Register
 * writes only; safe in a panic handler. Runs at start-up before app_main. */
void sapp_usb_hw_reset(void);

/* esp_reset_reason() of this boot, as text. */
const char *sapp_reset_reason_str(void);

#ifdef __cplusplus
}
#endif
