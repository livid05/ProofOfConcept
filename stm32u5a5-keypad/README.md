# Keypad U5A5 — v1 numpad firmware (8K, mechanical + TMR, encoder, wireless)

Open `Keypad-U5A5.code-workspace` in VS Code.

**Target:** STM32U5A5RJT6, Devboard RevK + Numpad RevE, plus an nRF52840 board for Bluetooth. **What v1 does:** scans the mechanical matrix and all 16 TMR inputs every 125 us, lets each key be mechanical, magnetic or either, calibrates magnetic keys by itself, adds the encoder (volume, mute), and sends reports over 8K USB or, without a PC cable, through the nRF52840 over Bluetooth LE or the faster 2.4 GHz link to a USB dongle. Full description, new wiring and the bring-up checklist: [docs/V1.md](docs/V1.md).

**Status (2026-11-30): running on the hardware.** 8K USB holds (scan 89 to 98 us of 125 us); encoder, mechanical and TMR keys, USB console, crash log and watchdog work; 2.4 GHz wireless works end to end with a two-way link (dongle status and the PC's lock LEDs come back). Day-to-day status: `docs/HANDOFF.md` and `docs/STATE.md`. The previous 4 x 4 matrix keyboard (bench-tested on 2026-10-22) is in `archive/matrix-4x4-keyboard/` with its binary, so you can always go back.

## First test

1. Keep the matrix and TMR wiring from the bench. For the encoder add ENC_CLK → PA0, ENC_DT → PA1, ENC_SW → PA4 (details in docs/V1.md).
2. VS Code → Terminal → Run Build Task (`Ctrl+Shift+B`).
3. Hold BOOT, tap RST, release BOOT, then click **Build + Flash USB**. Press RST afterwards and **keep your hands off the keys for a second**: it measures every key's rest voltage at start-up.
4. In Notepad, press each key. Expected: `7 8 9 - / 4 5 6 + / 1 2 3 Enter / 0 . Backspace`. Turn the encoder for volume.
5. PC tests without the board: `tools/test-host.ps1` (Windows, Visual Studio 2022) or `tools/test-host-v1.sh` (WSL/Linux/macOS).

## Where things live

| Folder/file | Purpose |
|---|---|
| `firmware/Core/Inc/v1_config.h` | **Every v1 setting:** keymap, key sources, TMR wiring table and thresholds, travel curve, encoder, wireless, idle |
| `firmware/Core/Inc/board_config.h` | USB interval and LED pin |
| `firmware/Core/Inc/matrix_config.h` | Matrix pins and row-settle time (its keymap is no longer used; see v1_config.h) |
| `firmware/Core/Src/main.c` | Clock and board initialization |
| `firmware/Core/Src/app.c` | The v1 application: scan, routing to USB or Bluetooth, LED, idle, button |
| `firmware/Core/Src/key_engine.c` | When each key is down (mechanical, magnetic, calibration, rapid trigger) |
| `firmware/Core/Src/encoder.c`, `hid_report.c`, `link_proto.c` | Encoder decoding, report building, wireless framing |
| `firmware/Core/Src/tmr_hw.c`, `link_uart.c` | TMR mux and ADC; UART to the nRF52840 |
| `firmware/Core/Src/matrix_hw.c` | Row/column GPIO scan (only file that touches the matrix pins) |
| `firmware/Core/Src/usb_keyboard.c` | Boot keyboard + consumer control descriptors and HID requests |
| `firmware/Core/Src/usb_port.c` | STM32 USB PHY and HAL glue |
| `firmware/Drivers`, `firmware/USB` | Vendored ST dependencies; no download needed to build |
| `nrf_bridge/` | Arduino sketch for the nRF52840 Bluetooth LE bridge |
| `nrf_bridge_24g/`, `nrf_dongle_24g/` | 2.4 GHz bridge (numpad nRF52840) and USB dongle sketches, with built UF2 files |
| `tools/`, `.vscode/` | Build/flash tasks and optional debugger configuration |
| `build/` | Generated `keypad.elf`, `keypad.bin`, `keypad.hex`, map and compile commands |
| `docs/` | Wiring, architecture, test status and handoff notes |
| `archive/verified-bringup/` | Prior LED/switch test header and original CubeMX configuration |

Detailed comments explain the custom firmware. Start with `board_config.h`, then `key_switch.c`.
Read `docs/BUILD_FLASH.md` for DFU flashing or troubleshooting.

The active firmware uses CMake. The archived `.ioc` describes the old bring-up project; **do not regenerate it over this application**. The original project under `11 Capstone STM32U595` remains available separately.

## 8K settings and check

`board_config.h` contains USB_HS_BINTERVAL=1, KEY_SCAN_PERIOD_US=125 and KEY_EAGER_PRESS=1. Press is accepted on first closure; release needs 10 ms continuously open. Set eager mode to 0 for conservative symmetric filtering if noise causes false presses.

After flashing, unplug/reconnect USB and check USBView: **Device Bus Speed: High**, endpoint **bInterval: 0x01**. This verifies the advertised interval, not measured end-to-end latency. Test taps, hold/release and reconnect again. Known working 1K image: archive/verified-usb-1k/build/keypad.hex.

Optional logic test: tools/test-host.ps1. Timing details: docs/ARCHITECTURE.md. TIM2 is now reserved for the microsecond scan clock.
