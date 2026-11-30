<div align="center">

# Per-Key Precision

### A fast, low-power TMR analog keyboard on the STM32U5A5

From an RP2040 QMK macro pad to a from-scratch firmware, with every board, measurement and mistake written down.

![MCU](https://img.shields.io/badge/MCU-STM32U5A5RJT6-03234B)
![USB](https://img.shields.io/badge/USB%20report%20rate-7999%2Fs%20measured-brightgreen)
![Keys](https://img.shields.io/badge/numpad%20keys-14%20of%2015%20pass-yellow)
![Wireless](https://img.shields.io/badge/2.4%20GHz%20wireless-two--way%20link%20working-brightgreen)
![Sensors](https://img.shields.io/badge/sensors-TMR2615D-blue)
![EDA](https://img.shields.io/badge/EDA-KiCad%209-314CB0)
![License](https://img.shields.io/badge/code-MIT-lightgrey)

<img src="hardware/images/panel/RENDER_top.png" alt="Top render of the dev board and numpad panel" width="560">

[Quick start](#quick-start) | [Results](#results-so-far) | [The boards](#the-boards) | [Docs](#find-what-you-need) | [Roadmap](#whats-next) | [License](#license)

</div>

---

## What this is

A capstone project to build a keyboard that senses how far each key is pressed, using TMR (tunnel magnetoresistance) sensors, and reports it to a PC over USB at 8 kHz. The firmware is written from scratch for an STM32U5A5, replacing an earlier QMK proof of concept on an RP2040. The goals are speed, a reliable connection, low power draw and a robust feature set.

This repository holds everything: the firmware, the KiCad hardware for every board revision, the bench results, the research, the presentations, and the reasoning behind each decision.

## How it works

```mermaid
flowchart LR
    A[15 TMR2615D sensors] --> B[CD74HC4067 analog mux]
    B --> C[RC filter 100 ohm + 4.7 nF]
    C --> D[STM32U5A5 ADC1 on PC4]
    D --> E[Press logic and rapid trigger]
    E --> F[USB HID, 8 kHz]
    F --> G[PC]
    E --> H[UART 1 Mbaud]
    H --> I[nRF52840 bridge]
    I -- 2.4 GHz, two-way --> J[nRF52840 USB dongle]
    J --> G
```

Each sensor outputs a voltage that moves as a magnet gets closer. One 16-way mux feeds a single ADC pin, so the firmware scans the keys one after another. At 8 kHz a full scan has to finish in 125 microseconds. The first blocking scan took 730 microseconds for 16 inputs; the v1 firmware now finishes the mechanical matrix, all 16 TMR inputs and the encoder in 89 to 98 microseconds, so 8 kHz holds on the board.

Without a PC cable the numpad goes wireless. The STM32 sends whole key reports over a 1 Mbaud UART to an nRF52840 board, which forwards them on Nordic's 2.4 GHz proprietary radio to an nRF52840 USB dongle plugged into the PC. The link runs both ways: the dongle reports that it is answering and passes back the PC's Num Lock and Caps Lock state, and the STM32's USB console shows the nRF and dongle status live. [How the sensing works](docs/03-tmr-sensing-guide.md) explains the details in plain language.

## Results so far

| What | Result | Status |
|---|---|---|
| USB report rate | 7999 reports per second, 0 dropped in 10 seconds | Measured on a PC |
| TMR numpad self-test | 14 of 15 keys pass | Observed on the bench; key K4 is open and parked |
| Blocking scan time (first version) | 730 microseconds for 16 inputs | Measured; too slow for 8 kHz |
| v1 firmware scan time | 89 to 98 microseconds of the 125 microsecond budget | Measured on the board; 8 kHz holds |
| v1 firmware: mechanical and TMR keys, encoder, USB console, crash log and watchdog | Working | Observed on the bench |
| 2.4 GHz wireless, numpad to USB dongle | Typing works end to end from a USB-C wall brick, both boards on one supply | Observed on the bench |
| Two-way wireless link | Dongle answers, PC lock LEDs come back, keypad codes and auto Num Lock work | Observed on the bench |
| Wireless latency | Not measured yet | Gap left for the report |
| Full tri-mode keyboard (TriMode60) | Designed through Rev E | Design only, not built |

Things marked as not yet run have not been observed on hardware. The docs keep that difference on purpose. The [bench write-up](docs/04-bench-bringup-2026-11-18.md) has the numbers and how each problem was found.

## The boards

| Board | Purpose | Layers | Status |
|---|---|---|---|
| [Dev board Rev K](hardware/devboard-u5a5/RevK/) | STM32U5A5 development board with USB-C, SWD, a 16-channel mux and a sensor header | 4 | Built and in use |
| [Numpad TMR1 Rev E](hardware/numpad-tmr/RevE/) | 15 TMR sensors in a numpad layout, wired to the dev board | 2 | Built, 14 of 15 keys pass |
| [TriMode60 Rev E](hardware/trimode60/RevE/) | 61 sensors, USB, Bluetooth LE and 2.4 GHz radio in one board | 4 | Designed, not built |

<p align="center">
  <img src="hardware/images/trimode60/TriMode60_top_3d.png" alt="TriMode60 top view" width="49%">
  <img src="hardware/images/trimode60/TriMode60_bottom_3d.png" alt="TriMode60 bottom view" width="49%">
</p>

Every revision of every board has notes on what changed and why, with before and after pictures, in [Hardware evolution](docs/02-hardware-evolution.md).

## Quick start

You need a Windows PC with STM32CubeIDE installed (the scripts use the compiler and tools that come with it), VS Code, and the dev board plus numpad.

**1. Build the firmware**

```powershell
cd stm32u5a5-keypad
.\tools\build.ps1
```

**2. Flash over USB**

Connect the dev board with a data cable, hold BOOT, tap RST, release BOOT, then:

```powershell
.\tools\flash-usb.ps1
```

Press RST afterwards. Prebuilt images are in [`binaries/`](binaries/) if you only want to flash; `binaries/keyboard-current/` has the v1 STM32 image and the two 2.4 GHz UF2 files.

**Wireless (optional).** Flash `nrf_bridge_24g.uf2` to the numpad's nRF52840 (double-tap RST, copy the file to the drive) and `nrf_dongle_24g.uf2` to the USB dongle (hold its button while plugging in). Wiring and power rules are in [`stm32u5a5-keypad/docs/HANDOFF.md`](stm32u5a5-keypad/docs/HANDOFF.md).

**3. Run the PC tests (no board needed)**

```powershell
.\tools\test-host.ps1
```

On Linux, WSL or macOS the same tests run with `tools/test-host-v1.sh`.

**4. Open the USB console**

```powershell
.\tools\keypad-console.ps1
```

Keys: `h` help, `k` key table, `t` sensor self-test, `s` status and reset cause, `r` live raw readings, `z` re-zero (hands off), `f` forget learned travel, `m` learn sensor wiring, `p` ADC speed and noise sweep, `w` send keys over the wireless link while on USB, `n` nRF and dongle status every 2 seconds. Full steps, ports and troubleshooting are in the [Build, flash and test guide](docs/05-build-flash-test-guide.md).

## Find what you need

| I want to... | Read |
|---|---|
| Understand the whole story | [Project story](docs/01-project-story.md) |
| See how the boards changed | [Hardware evolution](docs/02-hardware-evolution.md) |
| Learn how the sensors and ADC work | [TMR sensing guide](docs/03-tmr-sensing-guide.md) |
| See what was measured and what broke | [Bench bring-up](docs/04-bench-bringup-2026-11-18.md) |
| Build, flash and test | [Build, flash and test guide](docs/05-build-flash-test-guide.md) |
| Compare with other 8K TMR keyboards | [8 kHz scanning and market research](docs/06-8k-scanning-and-market-research.md) |
| Know what comes next | [Roadmap](docs/07-roadmap.md) |
| Avoid my mistakes | [Lessons learned](docs/08-lessons-learned.md) |
| Open or order the KiCad boards | [KiCad guide](docs/09-kicad-guide.md) |
| Find a presentation or report | [Presentations and reports](docs/10-presentations-and-reports.md) |
| See how it started on the RP2040 | [RP2040 proof of concept](docs/rp2040-proof-of-concept.md) |

## What is in the repository

| Folder | Contents |
|---|---|
| [`stm32u5a5-keypad/`](stm32u5a5-keypad/) | The v1 firmware, PC tests, build tools, the 2.4 GHz bridge and dongle sketches (`nrf_bridge_24g/`, `nrf_dongle_24g/`) and the diagnostic test images. Its `docs/HANDOFF.md` and `docs/STATE.md` are the day-to-day status |
| [`hardware/`](hardware/) | KiCad projects, production files and revision notes for all three boards |
| [`docs/`](docs/) | The guides listed above |
| [`reports/`](reports/) | Presentations, the Rev H overview, instructor feedback and the capstone deck source |
| [`binaries/`](binaries/) | Prebuilt `.bin` and `.hex` images of each verified step |
| [`cubemx/`](cubemx/) | STM32CubeMX configuration files |
| [`rp2040-reference/`](rp2040-reference/) | Material from the RP2040 stage |
| Repo root, [`ble_bridge/`](ble_bridge/), [`esb_bridge/`](esb_bridge/), [`esb_dongle/`](esb_dongle/), [`schematics/`](schematics/) | The original RP2040 QMK keypad, its wireless bridges and early schematics |

## What's next

1. A Windows configuration app (Tauri) that talks to the numpad over a vendor HID interface: live view, remapping, TMR tuning and calibration, profiles.
2. Battery power: measure current draw, size a LiPo for the nRF52840, lower the scan rate and clock while wireless.
3. Sensor mapping for the remaining keys, saving calibration to flash, and latency numbers for USB and 2.4 GHz.
4. Per-key RGB on the numpad's SK6812MINI-E footprints.
5. Build TriMode60 and bring up its radio.

The full ordered list, with reasons, is in the [Roadmap](docs/07-roadmap.md).

## License

Code and hardware designs are MIT, documentation and images are CC BY 4.0, and the reports in `reports/` are all rights reserved. ST and Arm code keeps its own licenses, and the QMK-based RP2040 files are GPL-2.0-or-later. The USB ID 0483:5710 used for bench work is ST's demonstration ID and must be replaced before any product is shared or sold. The exact terms are in [`LICENSE`](LICENSE).

<div align="center">

Made by Tyler Judkins, computer engineering technology, Central Connecticut State University

</div>
