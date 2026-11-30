# nRF52840 Bluetooth bridge for the v1 numpad

The STM32 cannot do Bluetooth, so the TENSTAR Pro Micro nRF52840 from the RP2040 stage does it. The STM32 sends its whole keyboard state over a 1 Mbaud UART wire; this sketch sends it to the PC as a Bluetooth LE keyboard (with volume and mute).

## Wiring: two wires

| STM32 devboard | nRF52840 Pro Micro | Note |
|---|---|---|
| **PA2** (right side header, just below +3V3) | pad **024** (P0.24, the vendor's "D5") | the same pad the RP2040 bridge used |
| **GND** | any **GND** pad | shared ground |

That is all. The link is one-way: the board does not break out P0.25 (Serial1's transmit pin), so the STM32 cannot hear back. It does not need to: with no PC on its USB port it just sends every report to the nRF (`V1_LINK_ONE_WAY`). Because it cannot learn the PC's Num Lock state, keypad digits are sent as the top-row digits over Bluetooth (`V1_LINK_PLAIN_DIGITS`), so they type numbers whatever Num Lock is set to.

Power: each board from its own USB-C cable. Do not join the nRF's VCC or RAW pads to the devboard's 3V3; two supplies tied together can fight.

## Flash the sketch

1. Arduino IDE, Boards Manager: install **Adafruit nRF52** (the same package the RP2040-stage `ble_bridge` used).
2. Board: **Adafruit Feather nRF52840 Express**. Port: the Pro Micro's COM port. If it does not show up, double-tap its RST pad to enter the bootloader.
3. Open `nrf_bridge.ino` (keep `link_proto.h` / `link_proto.c` in the same folder; they are copies of the firmware's files and must stay identical). Upload.
4. Open the Serial Monitor at 115200: it prints "Bluetooth host connected", every key report it forwards, and a warning if nothing arrives from the STM32 for 2 s.

## Test

1. Plug the **nRF** into the PC (power + debug monitor). Plug the **STM32** into a phone charger or power bank, not the PC: with a PC on its USB port it types over USB instead.
2. On the PC: Bluetooth settings, add device, **Keypad U5A5**.
3. Press keys: the Serial Monitor shows `keys: 0x24` and so on, and the PC types. Turn the encoder: `consumer 0xE9` and the volume changes.
4. Status LED on the devboard: a short flash every 2 s means it is sending over the wireless link.

## Status

Protocol tested on a PC (same framing file as the firmware, checked by `tests/host/harness_app.c`). The sketch was only syntax-checked against a stand-in for the Adafruit library; it has not been compiled with the real core or run yet.
