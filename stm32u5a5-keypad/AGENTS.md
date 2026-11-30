# Shared project instructions

- Read README.md and docs/HANDOFF.md, docs/HARDWARE.md, docs/STATUS.md before editing.
- STM32U5A5RJT6, Devboard RevK, Numpad RevE, nRF52840 for Bluetooth. Active target is STM32U5A5xx.
- Current goal (2026-11-20, Tyler): bring up the v1 numpad firmware (docs/V1.md): mechanical + TMR keys, encoder, 8K USB, nRF52840 wireless.
- Keep detailed explanatory comments. Put adjustable v1 settings in v1_config.h (USB interval and LED pin stay in board_config.h).
- Use firmware/ as the single source of truth for both assistants. Coordinate file ownership before simultaneous edits.
- Do not regenerate the archived .ioc over the active CMake project. Preserve vendor licenses and original project.
- Build with tools/build.ps1 after firmware changes. Report hardware tests as pending unless actually observed or explicitly confirmed by Tyler.
- Update docs/STATUS.md and docs/HANDOFF.md with results. Keep responses to Tyler concise.
- Do not automatically flash, change option bytes, or add RGB or other new functionality without Tyler's instruction.
