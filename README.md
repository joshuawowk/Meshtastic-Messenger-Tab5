# Meshtastic Messenger

[Meshtastic](https://meshtastic.org) for the **M5Stack Tab5** (ESP32-P4). Browse the mesh, read node detail and
telemetry, and chat on the primary channel, either:

- as a **client of a Meshtastic radio** over Bluetooth LE (the Tab5's ESP32-C6 provides Bluetooth), or
- as a **Meshtastic node of its own** on a LoRa module fitted to the Tab5 (E22-900M22S or Core2021-HF; see
  [Local LoRa radio](#local-lora-radio)).

It installs as an app under the Sentinel launcher or bmorcelli's Launcher, or flashes on
its own. It is a free, separate add-on, licensed under the GPL-3.0. See [`PRD.md`](PRD.md) for the original spec.

In BLE mode the Tab5 is the screen and keyboard; the radio is the separate Meshtastic device. Bluetooth comes from the
onboard **ESP32-C6**, reached over **esp-hosted** (SDIO): NimBLE runs on the P4 as the host, with the controller on the C6
and HCI tunnelled over the hosted link.

![Nodes view](docs/nodes-view.png)

> The **Nodes** view — live mesh with signal, hops, and last-heard. (Design
> reference; the on-device render tracks it closely, if not pixel-for-pixel.)

## Features

- **Onboarding / device picker** — scan, pick a radio, enter its PIN, and it's
  remembered. No hardcoded address or PIN; auto-connects to the saved radio on
  boot. Supports both fixed and random PIN radios (you're prompted for the PIN
  when the radio asks for it).
- **Nodes** — live, sortable list (signal, hops, last-heard) with a detail view:
  SNR / hops / last-heard / battery, GPS position, and device metrics.
- **Chat** — send/receive broadcast text on the primary channel with an
  on-screen keyboard. A direct message sent to this node is shown too, marked "DIRECT to you". The app
  cannot send a direct message yet: everything typed in the composer goes to the whole channel.
- **Tab5 Keyboard** — the whole UI works from it: arrows / Tab (Shift+Tab back) move, Enter presses, Esc goes back,
  Ctrl+D shows the diagnostics strip, and typing fills the chat composer and the PIN.
- **Local LoRa node** — run Meshtastic on the Tab5's own LoRa module, no separate radio needed.
- **Return to Sentinel / Launcher** — a button on the RADIO tab when a launcher started the app.
- Self-healing connection (poll-driven sync with read-timeout recovery) and an
  on-screen diagnostics overlay for debugging.

## Install

Each [release](../../releases) has two images:

- `MeshtasticMessenger.bin`: the app. Install it from the Sentinel launcher's app library (copy it to the SD card) or from
  bmorcelli's Launcher. Under a launcher the app shares the launcher's settings storage and never erases it.
- `MeshtasticMessenger-merged.bin`: the app with its own bootloader and partition table, for a Tab5 that runs nothing else.
  Flash it at offset 0 (this replaces whatever the Tab5 runs):

  ```bash
  esptool.py --chip esp32p4 -p /dev/ttyACM<Tab5> write_flash 0x0 MeshtasticMessenger-merged.bin
  ```

`SHA256SUMS.txt` lists both checksums.

## Hardware setup

> **Plug the battery in first.** The Tab5 browns out (blank screen, drops off
> USB) on USB power alone — the internal battery must be connected to run or
> flash. If the screen is black after flashing, tap the power button.

The Tab5 enumerates as a USB CDC device. **Attaching serial resets the P4**, so
the on-screen diagnostics overlay (below) is the primary debugging surface, not
`idf.py monitor`.

Port assignment is **plug-order dependent**. Identify the Tab5 by its USB serial
number before flashing:

```bash
for d in /dev/ttyACM*; do
  echo "$d -> $(udevadm info -q property -n $d | grep ID_SERIAL_SHORT | cut -d= -f2)"
done
```

## Build / flash

Requires **ESP-IDF v5.4.x**. The first build downloads `esp_hosted` 2.12 (matching the C6's esp-hosted 2.12
firmware on current Tab5s), `esp_wifi_remote`, and LVGL via the component manager.

```bash
idf.py set-target esp32p4
idf.py build
idf.py -p /dev/ttyACM<Tab5> flash      # battery plugged in first!
```

To start onboarding from scratch (clears saved devices **and** BLE bonds):

```bash
idf.py -p /dev/ttyACM<Tab5> erase-flash && idf.py -p /dev/ttyACM<Tab5> flash
```

## Using it

- **First boot** (nothing saved): the status chip shows `NO DEVICE`. Go to the
  **RADIO** tab → **Scan for devices** → tap your radio → enter its PIN when the
  keypad appears (the code shown on your radio, or `123456` for a fixed-PIN unit
  with no screen) → it bonds, syncs, and is saved.
- **Later boots**: auto-connects to the saved radio (no interaction).
- **RADIO tab** is the device manager: connect/switch between saved radios or
  **Forget** one (which drops its bond).
- **Return to Sentinel / Launcher**: when a launcher started the app, the RADIO tab has a button for it; press it
  twice within 3 seconds.
- **Diagnostics overlay**: **long-press the status bar** (or Ctrl+D on the keyboard) to reveal/hide the
  bottom strip (`stage  mtu.. rd.. ni.. ... wc.. err..`). Hidden by default.

## Architecture

Strict layering (see `PRD.md` §5) — the BLE/protocol layers never touch LVGL,
and the UI reaches the backend only through narrow commands:

```
ui/      LVGL task only. Renders an immutable AppState snapshot (a 500ms pump);
         emits commands (connect, send_text, …). ui_shell + theme.
app/     AppState — single mutex-guarded source of truth (conn state, node DB,
         message log, diagnostics) + NVS settings (saved devices).
mesh/    Pure Meshtastic protocol layer (nanopb encode/decode → tagged events).
         No BLE, no LVGL, no FreeRTOS — testable off-device.
ble/     NimBLE central: scan, bond, GATT, MTU, the poll/drain sync engine with
         read-timeout recovery and a self-healing connection state machine.
board/   PPA-rotation display init (landscape 1280x720).
```

`components/m5_tab5_component` is the in-tree board support (LCD/touch/power
expanders); `components/meshtastic_protos` is the vendored nanopb + generated
Meshtastic protobufs.

## Meshtastic BLE GATT

- Service `6ba1b218-15a8-461f-9fa8-5dcae273eafd`
- **ToRadio** (write) `f75c76d2-129e-4dad-a1dd-7866124401e7` — raw `ToRadio` protobuf
- **FromRadio** (read) `2c55e69e-4993-11ed-b878-0242ac120002` — raw `FromRadio`; 0 bytes when drained
- **FromNum** (read/notify) `ed9da18c-a800-4f66-a670-aa7547e34453` — subscribed but notifications don't traverse the hosted tunnel, so sync is **poll-driven**

Over BLE each characteristic carries a **raw protobuf** (no `0x94c3` framing —
that's serial/TCP only). Handshake: connect → bond (PIN) → MTU exchange →
discover chars → subscribe FromNum → write `want_config_id` → drain FromRadio
until `config_complete_id` → steady-state poll.

## Local LoRa radio

Besides talking to a separate Meshtastic radio over BLE, the app can run a Meshtastic node on the Tab5's own LoRa module.
The node (`components/mt_node`) and the module driver (`components/mt_radio`, built on the vendored RadioLib in
`third_party/RadioLib`, MIT) run in-process on their own task, and the same chat, node list and detail screens show its traffic.

- **Hardware:** one LoRa module on the Tab5 Stamp pads: either an E22-900M22S (SX1262, 1.8 V TCXO) or a Core2021-HF (LR2021,
  crystal). The app detects which one is fitted when it starts. Pins: SCK G5, MOSI G18, MISO G19, NSS G33, interrupt G46
  (SX1262 DIO1 / LR2021 DIO11), BUSY G6, no reset line, SPI2. G5/G18/G19 are shared with the M5-Bus, so the pins are only
  touched in local mode, and are released again if no module answers.
- **Region:** North America only (US, 902-928 MHz). The primary channel is LongFast with the default key; the frequency slot,
  bandwidth, spreading factor and sync word 0x2B come from the same radio plan code as the Meshtastic firmware (v2.7.26).
  TX power is limited to 22 dBm (what the chips can do).
- **Switching:** open the RADIO tab, and in the "Connection" row choose "BLE radio" or "This Tab5's LoRa module" (touch, or on
  the keyboard press 1 / 2 or Tab to select and Enter to apply). The choice is saved and the app restarts to apply it. If no
  module is found the Radio tab says "No LoRa module found on the Stamp pads"; switch back to BLE the same way.
- **Identity:** the node number comes from the chip's MAC address (as in the firmware), names default to "Meshtastic xxxx",
  and an X25519 key pair for direct-message encryption is generated on first start and kept in NVS (namespace `mtlocal`).
  Received direct messages are decrypted with the shared-key (PKI) encryption when the peer's key is known. The node
  engine can send direct messages, but the chat screen has no way to address one: it sends channel broadcasts only.
- **Not in local mode:** channels other than LongFast, admin/config from a phone, position and telemetry broadcasts, MQTT,
  next-hop routing. The node database is rebuilt from the air after each start.

## Console

The app answers Sentinel's line console on USB-C (`sentinelctl.py`): `info`, `shot`, `tap`, `kbd`, `launcher`,
`restart`, `logs` and `meshtastic` (radio state and counts; no message texts, keys or node names). `shot` pictures
whatever is on the screen, messages included.

## License

This project is licensed under the [GNU General Public License v3.0](LICENSE).

Bundled third-party code keeps its own license:

- `components/sapp_core` — Sentinel's app core (the console), MIT (`components/LICENSE-sentinel-components.txt`,
  `components/sapp_core/VENDORED.md`)

- `components/m5_tab5_component`, `components/m5_tab5_keyboard_component` —
  M5Stack, MIT / Apache-2.0 (see SPDX headers)
- `components/meshtastic_protos/nanopb` — nanopb 0.4.9.1, unchanged, zlib license (its `LICENSE.txt`)
- `components/meshtastic_protos/proto` — generated from
  [meshtastic/protobufs](https://github.com/meshtastic/protobufs), GPL-3.0
