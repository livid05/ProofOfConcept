# 4 x 4 matrix keyboard (before v1)

Saved on 2026-11-20 before the v1 firmware replaced it. This is the image that typed a to o on the numpad's mechanical matrix at 8K (bench, 2026-10-22; the column 3/4 swap is handled in `matrix_config.h`, and a recheck of that fix was still pending).

To go back to it, flash `build/keypad.hex` with CubeProgrammer over USB DFU (hold BOOT, tap RST, release BOOT), then press RST. The sources here are a snapshot for reference, not a second active project. Its PC tests (`tests/host/harness_logic.c`, `harness_noneager.c`) test `key_matrix.c`, which v1 no longer uses.
