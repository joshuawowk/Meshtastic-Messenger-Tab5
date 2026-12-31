# Vendored: Sentinel app core (MIT)

Copied from [sentinel-components](https://github.com/joshuawowk/sentinel-components) at commit
`6a4aaa5` (2026-12-02), the last commit of that repository under the MIT license; see
`../LICENSE-sentinel-components.txt`. This directory stays under the MIT license, changes included.

Changes here since the copy:

- `sapp_init()` no longer erases the NVS when it cannot be opened (`ESP_ERR_NVS_NO_FREE_PAGES`,
  `ESP_ERR_NVS_NEW_VERSION_FOUND`) unless the app runs from the factory partition, that is, was
  flashed on its own. Under a launcher the NVS is shared with the launcher and other apps, so
  the app logs an error and runs without saved settings. This follows later versions of
  sentinel-components, which never erase it.
- `sapp_return_to_launcher()` ends in `sentinel_leave()` (`sentinel_leave.c`, new, MIT): under Sentinel the app
  resets the digital core itself, so the bootloader no longer uses the reset of the whole chip, which could hang the
  Tab5. Later versions of sentinel-components do the same in code of their own; nothing is copied from them.
- The DMA bus is quiet before every restart and tested at every start (`sentinel_bus.c`, `include/sentinel_bus.h`,
  new, MIT), after `tab5_board/bus_quiet.[ch]` of sentinel-components, which the same author wrote and which is copied
  here under this directory's MIT license. `sentinel_leave.c` calls it, as does the panic handler
  (`crashlog.c`) before it resets the USB controllers, `sapp_init()` logs what it found, and `board_restart()` in
  `../tab5_board` goes through it.
- `sentinel_bus.c` clears the RTC watchdog's count on the restart path with ESP-IDF's `wdt_hal_feed()`: it is the one path
  that does not go through `wdt_hal_enable()`, which clears the count itself.
- `sapp_return_to_launcher()` calls the app's `launcher_return()` first (weak), so the console's
  `launcher` command leaves the way the app's own button does.

Copied into this app from the public app `sentinel-retro-plus`. MIT inside this GPL-3.0 app.
