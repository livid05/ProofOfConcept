# STATE: Keypad U5A5 log

One dated line per finished item, newest at the bottom. Details are in the dated `STATUS-*.md` files and the git log.

- 2026-10-20: USB DFU flashing workflow (tools/flash-usb.ps1, Build + Flash USB buttons).
- 2026-10-20: Single key MX2 typed over USB at 1K; HS bInterval changed to 1 for 8K, TIM2 microsecond clock, eager press with 10 ms release filter.
- 2026-10-22: 4x4 matrix integrated (key_matrix.c, matrix_hw.c); columns 3 and 4 swapped in software (PB4, PB5, PB7, PB6).
- 2026-10-22: 8K measured on hardware: 7999 reports per second.
- 2026-11-18: TMR diagnostic and fast-scan test images; 14 of 15 TMR keys passed, K4 parked; numpad sensors moved to the mux header 3V3/GND.
- 2026-11 (before the 20th, exact date not recorded): Pushed branch stm32u5a5-keypad and opened PR #1 on livid05/ProofOfConcept (noreply email); rebuilt the README landing page.
- 2026-11-20: Started v1 numpad firmware (encoder, 8K USB, nRF link, mechanical and TMR keys, ADC table); all host tests pass.
- 2026-11-26: Encoder working on hardware; USB serial console added (h k t s r z f m p); wiring learn mode.
- 2026-11-26: Scan sped up to 89 to 95 us (ICACHE, -O2, 12-cycle ADC); 8K holds on hardware.
- 2026-11-26: Crash log and 1 s watchdog (sysdiag); reset cause in `s`.
- 2026-11-26: 3D prints modeled: switch plate, jumper retainers, encoder knobs, travel gauges, tray.
- 2026-11-26: Found the grounded sensor wire and the spare mux input (15 of 16 inputs have sensors).
- 2026-11-26: Wrote the one-way wireless setup and the 2.4 GHz bridge and dongle sketches.
- 2026-11-30: Flashed the dongle and the numpad nRF from Claude; both sketches built with the real Adafruit core.
- 2026-11-30: 2.4 GHz wireless typing verified from the PC.
- 2026-11-30: Console `w` (keys over the link while on USB) and hello frame with uptime, crashes and reset reason.
- 2026-11-30: Found the root cause of the dropouts: a bad GND jumper, not the brick or power bank.
- 2026-11-30: nRF powered from devboard +3V3 on VCC (P0.13 switch driven high); wireless verified on a USB-C wall brick, one supply.
- 2026-11-30: Two-way link verified: nRF TX on pad 006 to PA3, dongle reports the PC's lock LEDs, keypad keys as real keypad codes.
- 2026-11-30: nRF and dongle state in the STM32 console (`nRF:` lines, `n` status).
- 2026-11-30: Set up HANDOFF.md and STATE.md workflow (same system as the travel project).
