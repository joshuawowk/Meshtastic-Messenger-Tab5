# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

## What this is

**Meshtastic Messenger** for the M5Stack Tab5 (ESP32-P4): a Meshtastic client of a separate radio over BLE (the
onboard ESP32-C6 is the BLE controller, over esp-hosted/SDIO), or a Meshtastic node of its own on a LoRa module on the
Tab5 Stamp pads (`components/mt_node`, `components/mt_radio`, `components/mt_core`; E22-900M22S or Core2021-HF,
detected at start). GPL-3.0, public repo. It runs under the Sentinel launcher or bmorcelli's Launcher, or flashed on
its own (`main/board/launcher.*` tells them apart).

**`PRD.md` is the original spec.** It carries the layered architecture, the UI design system, the Meshtastic GATT
contract, and a table of hardware facts that cost real time to learn and must **not be re-derived**.

## Build / flash

- **Target `esp32p4`**, SPIRAM on, custom `partitions.csv` (6M factory app). ESP-IDF **v5.4.4** (CI and releases).
- **Pinned deps** (`main/idf_component.yml`, `dependencies.lock`): `espressif/esp_hosted: 2.12.13` +
  `espressif/esp_wifi_remote: 1.6.5`. The host must match the C6's esp-hosted **slave, 2.12.x** on current Tab5s
  (2.12.16 under Sentinel; never reflash the C6). Host 1.4.0 (PRD's pin) brought SDIO up but the C6 never answered
  HCI reset (2026-12-04). 2.12 needs `SDIO_OPTIMIZATION_RX_STREAMING_MODE`, `MEMPOOL_PREFER_SPIRAM`,
  `CACHE_L2_CACHE_LINE_64B` and `SPIRAM_MALLOC_ALWAYSINTERNAL=4096` (sdkconfig.defaults says why).
- **NimBLE as host, controller REMOTE on the C6** (`sdkconfig.defaults`). `CONFIG_FREERTOS_HZ=1000` (RadioLib's ESP-IDF
  HAL refuses less).
- Set `IDF_COMPONENT_CHECK_NEW_VERSION=0`: the component manager's new-version check solves against the live registry,
  whose newer esp_hosted rules this manager cannot parse.

```bash
idf.py set-target esp32p4
IDF_COMPONENT_CHECK_NEW_VERSION=0 idf.py build
idf.py -p /dev/ttyACM<Tab5> flash monitor   # plug the Tab5 battery in FIRST
```

Host tests (`mt_core`, ASan + UBSan): `cmake -S tests/host -B build-host && cmake --build build-host && ctest --test-dir build-host`.

**Releases:** push a `v*` tag (or run `.github/workflows/release.yml` by hand with the tag). It builds on ubuntu-latest,
checks that the image version equals the tag, and publishes `MeshtasticMessenger.bin` (app, for launchers),
`MeshtasticMessenger-merged.bin` (flash at 0x0) and `SHA256SUMS.txt`, with notes from `docs/releases/<tag>.md` on main.
This repo is public: never point it at self-hosted runners.

**Under a launcher** the NVS partition is the launcher's and every app shares it: never erase it (`main.cpp` erases
only when flashed on its own). "Return to Sentinel / Launcher" blanks otadata and restarts; under Sentinel
the restart ends in a core reset of the app's own (`components/sapp_core/sentinel_leave.c`, sentinel-bootloader issue 194).

### Commit before every build

**Always `git commit` before running a build.** The only real test is an on-hardware cold boot (serial resets the P4,
USB browns out, and a bad board / boot-path change can hard-hang the device), so every build must be a `git revert`
away.

### Tab5 Keyboard

The keyboard runs in HID mode (`main/board/keyboard.cpp`, `keypad.cpp`): USB HID usages become LVGL keys, and an LVGL
keypad input device with a focus group covers every screen (`kb_*` in `main/ui/ui_shell.cpp`). The driver's poll task
only queues keys; all LVGL work runs on the LVGL task.

## Hardware facts that will burn time if ignored

These are load-bearing constraints, not tips (full table: PRD §4):

- **Battery must be plugged in to run/flash.** USB alone browns out the Tab5
  (blank screen, drops off USB).
- **Attaching serial (`/dev/ttyACM*`) resets the P4.** You cannot rely on live
  serial debugging in steady state — on-screen diagnostics (PRD §FR-5.1) are the
  primary observability surface. Port is plug-order dependent (ACM0 vs ACM1).
- **Cold boot from battery ≠ warm serial-reset boot.** A past regression
  (I²C keyboard) cold-boot-failed while warm dev boots hid it. Any change to board
  bring-up / power / boot path **must be validated on a real cold battery boot**.
  This is the M0 gate (20/20 cold boots) and is non-negotiable.
- **BLE sync is poll-driven, NOT notification-driven.** FromNum GATT notifications
  *never traverse* the esp-hosted tunnel. A ~600 ms periodic poll of FromRadio is
  the sync engine. Subscribe to FromNum anyway, but never depend on it.
- **FromRadio read completion callbacks occasionally never fire** over SDIO. Every
  read needs a **timeout (~1.5 s) → abandon → re-issue** recovery, or a naive
  single-in-flight guard wedges forever. Mandatory from day one.
- **Display is 1280×720 landscape via PPA hardware rotation** in display init.
  Runtime LVGL rotation corrupts the render — do not use it.
- Request **MTU 512** (negotiates to 255) and gate first reads on MTU. Don't
  `read_long` (Meshtastic pops a fresh packet per read). `want_config_id` and any
  retried ToRadio write must carry an **incrementing** id (the radio dedupes).

## Architecture (enforce, don't drift)

The one rule above all (PRD §5): **the BLE/protocol layer never touches LVGL, and
the UI never makes BLE calls except through a narrow command interface.** Four
layers, top to bottom:

1. **UI** (LVGL task only) — renders from an immutable `AppState` snapshot, emits
   Commands.
2. **AppState / Controller** — single source of truth behind one mutex; owns the
   one connection state machine.
3. **Meshtastic protocol layer** — pure nanopb encode/decode on byte buffers;
   **no BLE, no LVGL, no FreeRTOS** in its core, so it is unit-testable off-device.
4. **BLE transport** — NimBLE central: scan, bond, GATT, MTU, the poll/drain
   engine, read-timeout recovery, self-healing reconnect.

Thread boundaries are explicit: BLE→UI via snapshot, UI→BLE via a command queue,
nothing else. Keep the connection state machine in **one place**, not spread
across files (v1's main pain).

## Reference material (siblings under `../`)

- `Tab5-Meshtastic/` — working v1. `STATUS.md` (sync internals appendix),
  `README.md` (GATT + setup), `main/{main.cpp,ui.cpp,lcd_tools.cpp}` (proven
  backend, UI, PPA display init). `main.cpp` ~142–157 / ~499–561 is the
  poll/drain recovery contract to re-implement.
- `M5Tab5-UserDemo/` — known-good esp-hosted/SDIO + BSP baseline (has its own
  CLAUDE.md).
- `firmware/` — upstream Meshtastic firmware (server-side BLE reference:
  `src/nimble/NimbleBluetooth.cpp`, `src/mesh/PhoneAPI.{h,cpp}`).

### Test radio
M5Stack **Unit C6L**, BLE name `Meshtastic_0be4`, addr `XX:XX:XX:XX:XX:XX`,
FIXED_PIN `123456`. Its USB serial works (`meshtastic --port <dev> --info`) for
cross-checking what the radio reports against what the Tab5 renders.
