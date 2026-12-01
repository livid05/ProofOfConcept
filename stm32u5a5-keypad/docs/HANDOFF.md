# HANDOFF: Keypad U5A5 capstone

Read this first in every chat. The project doc `claude/HANDOFF.md` is a copy. Only read the last ~30 lines of `docs/STATE.md` if more detail is needed. Don't dig through old chats or whole folders. The previous shared Codex/Claude log that lived in this file is kept at `_review/pre-handoff-sync-2026-11-30/HANDOFF.md`.

Main folder: `C:\Users\tyler\Files\10 Projects\11 Capstone STM32U595\11.2 Firmware\Keypad U5A5`. Connect the parent `11 Capstone STM32U595` to Claude chats (it also holds `11.1 Hardware (KiCad)`).

## Standing rules
- Codex also works in this project, through the same workspace file. One assistant edits a given file at a time; read the current file before patching the other's work; never make assistant-specific copies of the firmware. Separate compiling from verifying on hardware when recording results.
- Files on the PC are the source of truth, not chat history. Save work as files as you go. Any new standing rule from Tyler goes into this file right away.
- Wrap up (when Tyler says "wrap up" or a unit of work is done): rewrite Current state and Next steps below, add one dated line per finished item to `docs/STATE.md`, refresh `claude/HANDOFF.md` in the claude.ai Project, commit locally.
- Never push, publish or send anything without showing the complete thing and getting an explicit yes. Git pushes only on "push". Commits use livid05@users.noreply.github.com.
- Never delete files. Move them to `_review` (before overwriting a PC file, copy the old one to `_review\pre-<change>-<YYYY-MM-DD>\`). If a PC file differs from the last committed version, Tyler changed it: merge, don't overwrite.
- Never invent data for schoolwork or the report; leave a marked gap.
- Before handing over firmware: `tools/test-host-v1.sh` passes and every changed image builds (STM32 cross-compile, nRF sketches with the real Adafruit core).
- Name pins and pads exactly as printed (pad 024, J3 pin 2, PA3), with side and position from the USB end. Look at Tyler's photos before answering about wiring.
- Power: never two supplies on one rail. With devboard +3V3 on the nRF's VCC, the nRF's USB stays unplugged. When readings float or data is garbled, check GND first.
- Keep usage low: one chat per unit of work, one combined preview image instead of many, reuse saved scripts instead of pasting long code. No subagents unless asked. Free tools first, never more than $20 a month without asking.

## Current state (2026-11-30)
- v1 firmware on the STM32U5A5 devboard RevK + Numpad RevE: 8K USB holds (scan 89 to 98 us of 125 us), encoder, mechanical and TMR keys, console, crash log and watchdog.
- 2.4 GHz wireless works end to end from a USB-C wall brick with both boards on one supply. Two-way link works: the nRF reports "dongle answering" and the PC's lock LEDs; keypad keys go out as real keypad codes; Num Lock is turned on once at connect.
- nRF and dongle state show in the STM32 console as `nRF: ...` lines. Console: h k t s r z f m p, plus `w` (keys over the link while on USB) and `n` (nRF status every 2 s).
- Per-key LEDs fitted on Numpad RevE (Tyler, 2026-11-30): LED1 to LED15 footprints are SK6812MINI-E on +5V, data in on J1 pin 24 (LED_IN). Not wired to the devboard and no firmware driver yet.
- UI app started 2026-11-30: Tauri 2 Windows app with a Svelte UI in `app/`, talking to the numpad over a new vendor HID interface. Plan in `docs/UI-APP-PLAN.md`, message set in `docs/ui-protocol.md` (draft for review). The app runs against a built-in simulated numpad; nothing on the firmware side yet.
- Git: this folder has no `.git`. The `v1-firmware` branch and its local commits from earlier chats were not found in the connected folders. Pushed branch on GitHub: `stm32u5a5-keypad` (PR #1 on livid05/ProofOfConcept).
- `docs/STATUS.md` is read-only on the PC (dated `STATUS-*.md` files are used instead). `docs/HANDOFF.md` was read-only too until 2026-11-30, when the flag was cleared so this file could be updated.

## Next steps
1. Tyler reviews `docs/ui-protocol.md` and the app preview.
2. Windows toolchain for the app: Rust (rustup, stable-msvc) and Node.js LTS. Visual Studio 2022 C++ is already installed (`tools/test-host.ps1` passes).
3. Firmware for the app: vendor HID interface 4 (EP 0x85 IN, 0x05 OUT, 64 bytes, 1 ms), command handler and live stream outside the scan, per-key actuation/release/rapid trigger, one settings struct; then save to flash.
4. LEDs: pick a devboard pin with timer or SPI DMA for J1 pin 24, 5 V on J1 pin 26, and a 5 V level shifter (or a tested 3.3 V drive); then a driver and the app's Lighting page on real hardware.
5. Battery: measure devboard current (meter in series with the +3V3 wire), size a 3.7 V LiPo for nRF B+/B-, check the AMS1117 with its output backfed, lower scan rate and clock while on wireless.
6. Later: sensor mapping for K3, K4, K6, K11, K14 (printed plate, then `m`); latency numbers for the report; decide where the git history lives.

## Reference
**Boards.** Devboard RevK: STM32U5A5RJT6, AMS1117-3.3, USB-C with 5.1k CC pull-downs (R1, R2), F1 500 mA polyfuse, USBLC6 on VBUS (so never more than 5 V there). Numpad RevE: 4x4 grid at 19.05 mm, K1 top left to K15, EC11 encoder in the bottom right spot; MX hot-swap + TMR2615D per key; J1 is a 1x31 header. nRF: TENSTAR / SuperMini nRF52840, nice!nano bootloader, built as "Adafruit Feather nRF52840 Express". Dongle: Adafruit nRF52840 USB Key, Raytac MDBT50Q-RX bootloader, built as "Raytac nRF52840 Dongle".

**Wiring, devboard to nRF.** +3V3 to VCC (right side, 5th pad from the USB end; switched by P0.13, driven high at boot). PA2 to 024 (left side, 9th pad, P0.24, nRF RX). PA3 (J3 pin 2, or J5 pin 4) to 006 (left side, 2nd pad, P0.06, nRF TX). GND to GND. J5 (JST-SH) carries GND, +3V3, PA2, PA3. B+ does not run the nRF from 3.3 V; it is for a LiPo. No 9 V anywhere.

**USB today.** ST demo VID 0483 / PID 5710, bcdDevice 2.01. Interface 0 boot keyboard EP 0x81 (8K), interface 1 consumer EP 0x82 (1 ms), interfaces 2 and 3 CDC console (EP 0x83 notify, 0x04 OUT, 0x84 IN). TX FIFOs set in `usb_port.c`.

**Protocols.** UART 1 Mbaud, frames 0xA5 type len payload CRC-8 (`link_proto.h`, same in firmware and `nrf_bridge_24g`). Types: KBD, CONSUMER, HELLO (version, crashes, uptime, reset text), STATUS (dongle answering), LEDS, LOG. Radio: Nordic proprietary 2 Mbit/s, channel 80, 14-byte whole-state packets (`radio24.*`, same in bridge and dongle), 3 copies per change, 20 ms heartbeat, reply request every 100 ms, dongle releases keys after 100 ms of silence.

**Procedures.**
- Flash a UF2 board: read `INFO_UF2.TXT` on the drive (Raytac = dongle, nice!nano = numpad nRF), copy the UF2 to the drive root; the drive vanishing means it flashed. Dongle bootloader: hold its button while plugging in. nRF: double-tap RST.
- Build nRF sketches (container): arduino-cli, core adafruit:nrf52 1.7.0, `adafruit-nrfutil`, boards `feather52840` / `mdbt50qrx`, then `uf2conv.py -c -f 0xADA52840`.
- Build STM32 (container): CMake with arm-none-eabi-gcc, link via `CMakeFiles/keypad.dir/link.txt`. Tyler flashes with Build + Flash USB in the Desktop VS Code workspace.
- Healthy wireless idle: 128 bytes and 8 frames a second from the STM32; dongle answers 7 to 10 of 10 a second.
- UI app: `app/` (see `app/README.md`). Browser preview with the simulator: `npm run dev`. Windows app: `npm run tauri dev`, installer: `npm run tauri build`.

**Decisions.** Keep the U5A5 for the capstone (built-in high-speed USB PHY). Future single chip: nRF54LM20A. "32K" boards advertise scan rate; USB HID polling tops out at 8K. UI app: Tauri 2 + Svelte for Windows, vendor HID interface, config over USB only in its first version; first version covers live view + diagnostics, remapping, TMR tuning + calibration, profiles + settings, and lighting.
