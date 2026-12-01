# Fast wireless: 2.4 GHz bridge + USB dongle

The fastest wireless option for the v1 numpad. Bluetooth cannot report more often than every 7.5 ms (the Bluetooth spec's minimum connection interval; Windows often gives 15 ms). This link skips Bluetooth: the numpad's nRF52840 sends each key change straight to a USB dongle over Nordic's 2.4 GHz radio.

| | Bluetooth (`nrf_bridge`) | 2.4 GHz (`nrf_bridge_24g` + `nrf_dongle_24g`) |
|---|---|---|
| Key to PC | 7.5 to 15 ms+ | about 1 to 2 ms |
| Report rate | 67 to 133 Hz | 1000 Hz (USB full speed, the nRF52840's limit) |
| Needs | nothing on the PC | the USB dongle in a PC port |

How it stays reliable: every radio packet carries the whole keyboard state, not single key events. Each change goes out three times in a row (about 0.45 ms in total), and the current state repeats every 20 ms, so a lost packet is healed within 20 ms. The dongle releases every key if it hears nothing for 100 ms, so a key can never stay stuck.

## Parts

- **Bridge:** the TENSTAR Pro Micro nRF52840 wired to the STM32, the same two wires as the Bluetooth bridge: STM32 **PA2** to pad **024**, and **GND** to **GND**.
- **Dongle:** the Adafruit nRF52840 USB Key from the RP2040 stage, plugged into the PC.

## Flash

1. Arduino IDE with the **Adafruit nRF52** boards package (as before).
2. Bridge: board **Adafruit Feather nRF52840 Express**, open `nrf_bridge_24g/nrf_bridge_24g.ino`, upload. If the port does not appear, double-tap the board's RST.
3. Dongle: board **Raytac nRF52840 Dongle** (as in the RP2040 stage), open `nrf_dongle_24g/nrf_dongle_24g.ino`, upload. To enter its bootloader, hold its button while plugging it in.

`radio24.h` / `radio24.cpp` must be identical in both folders; `link_proto.*` must match `../firmware/Core`. The radio address is new, so the old RP2040-stage dongle firmware will not pick these packets up by accident.

## Test

1. Dongle in the PC. Bridge powered by its own USB-C cable (into the PC gives you its debug monitor at 115200). STM32 on a phone charger or power bank: with a PC on its USB port it types over USB instead.
2. Press keys in Notepad. The bridge's Serial Monitor prints `keys: 0x24` and so on.
3. Turn the encoder: the volume steps.

## Status

Written and syntax-checked with the ARM compiler against stand-ins for the Adafruit and Nordic headers. Not compiled with the real core or run yet. The radio setup is the one the RP2040-stage `esb_bridge` / `esb_dongle` used, with a bigger packet, data whitening, and a receiver that re-arms in hardware between packets.
