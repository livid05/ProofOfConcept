# Keypad UI app: plan (2026-11-30)

Message set: `docs/ui-protocol.md`. App code: `app/`.

## Decisions (Tyler, 2026-11-30)
- Windows desktop app built with Tauri 2: Rust backend, Svelte + TypeScript UI, installer from `npm run tauri build`.
- Transport: a new vendor HID interface on the numpad (interface 4, 64-byte reports, 1 ms), beside the keyboard, consumer and CDC console interfaces. Config over USB only in this version.
- First version covers live view + diagnostics, remapping, TMR tuning + calibration, profiles + settings, and lighting (Tyler fitted the per-key LEDs: SK6812MINI-E, LED1 to LED15 on RevE).

## Facts from the project files
- Layout (RevE PCB): 4x4 grid at 19.05 mm, all 1U. Row 1 K1 to K4, row 2 K5 to K8, row 3 K9 to K12, row 4 K13 to K15 with the EC11 encoder in the bottom right spot. Default keymap KP7 KP8 KP9 KP- / KP4 KP5 KP6 KP+ / KP1 KP2 KP3 Enter / KP0 KP. Bksp; encoder volume, click mute (`v1_config.h`).
- Every key has an MX hot-swap socket and a TMR2615D; per-key source is matrix, TMR, either or auto.
- Key engine today: actuation 40 % of learned travel, hysteresis 10 %, rapid trigger 60/60/40 mV, all global; only source and rapid are per key. Learned travel is lost at power-off.
- USB: custom composite class on the ST USB device core, ST demo VID 0483 / PID 5710, bcdDevice 2.01. Endpoints in use 0x81, 0x82, 0x83, 0x84, 0x04.
- Flash: 4 MB in two banks (linker script).
- LEDs: SK6812MINI-E on +5V, data on J1 pin 24 (LED_IN), chain out on J1 pin 31. Not wired to the devboard, no driver. 5 V LEDs read data above about 0.7 x VDD, which 3.3 V logic does not reach, hence the level shifter note in V1.md.
- Windows toolchain: Visual Studio 2022 with the C++ workload is installed (`tools/test-host.ps1` passes). No Rust (no `.cargo` or `.rustup` in the user folder). Node.js not checked.

## Pages
- **Live**: the RevE layout; keys light on press, TMR keys show a travel bar with actuation and release lines; encoder turns and click; host lock LEDs; route (USB, 2.4 GHz, Bluetooth).
- **Keymap**: 4 layers; click a key or an encoder slot, pick an action from a searchable list (keypad, letters and numbers, F keys, navigation, modifiers, media, layers, device functions).
- **Tuning**: per key or a selected group: source, actuation and release points, rapid trigger and its thresholds, with a live travel trace.
- **Calibration**: re-zero (hands off), forget travel, sensor self-test table, guided wiring learn (highlight Kn, press it, next) for K3, K4, K6, K11, K14 and the rest.
- **Lighting**: effect, brightness, speed, accent color, per-key colors by click or paint.
- **Device**: firmware and protocol version, uptime, scan last and worst against 125 us, missed periods, faults and reset reason, nRF and dongle state, settings (auto Num Lock, encoder reverse, idle, report rate, debounce).
- **Profiles**: save to board, revert, defaults, export and import JSON, a "dirty" marker when the board has unsaved changes.
- Travel shows as percent, with mm marked "estimated" until a measured travel curve exists. Report numbers come only from measurements.

## Architecture
- `app/src-tauri/src/protocol.rs`: report encode and decode, unit-tested. `hid.rs`: hidapi, finds VID 0483 / PID 5710 with usage page 0xFFA5, reader thread, events to the UI. Commands: list devices, connect, request, disconnect.
- `app/src/lib/sim.ts`: simulated numpad that answers the same commands with the same byte layout (fake key presses, travel, encoder, status). Used whenever no board is found and for the browser preview.
- `app/src/lib/device.ts`: one transport interface with two backends (Tauri HID, simulator); Svelte stores for info, status, keymap, key configs, settings, LEDs, live frame.

## Phases and acceptance
1. Protocol spec (`docs/ui-protocol.md`), Tyler reviews.
2. App shell + simulator, every page working; browser preview; one combined preview image.
3. Firmware: interface 4, handler, stream, per-key params, settings struct in RAM. `tools/test-host-v1.sh` passes, STM32 image builds, Tyler flashes. Pass: Windows shows keyboard + consumer + COM port + the config device; with the stream at 100 Hz `s` shows scan max under 125 us and 0 missed.
4. App on the real board: live, device, keymap, tuning (RAM only).
5. Flash save, calibration wizard (mapping needs the printed plate), profiles.
6. LEDs: wiring (devboard pin with timer or SPI DMA to J1 pin 24, 5 V to J1 pin 26, level shifter), driver, Lighting page on hardware.
7. Installer build; VS Code tasks App: Dev and App: Build.

## Risks
- 8K headroom is 27 to 36 us. Handler and stream stay out of the scan path; scan max with the stream on is pass/fail.
- A flash save can stall for an erase; it uses bank 2 and only runs on request with no key down.
- LED current on USB power: brightness capped until measured.
- The descriptor change can move the CDC COM port number once.
- Codex rule: `app/` is new; firmware USB files edited by one assistant at a time.
