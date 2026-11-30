# Keypad U5A5 config protocol (draft v1, 2026-11-30)

Status: draft for Tyler's review. Nothing here is in the firmware yet. The app's simulator (`app/src/lib/sim.ts`) and the Rust codec (`app/src-tauri/src/protocol.rs`) implement this exact layout, so the firmware only has to match this file.

## USB interface

- Interface 4, HID, no subclass, no protocol, string "Keypad U5A5 config".
- Report descriptor: Usage Page 0xFFA5 (vendor), Usage 0x01, Collection (Application); Usage 0x02, 64 x 8-bit Input; Usage 0x03, 64 x 8-bit Output. No report IDs, so every report is exactly 64 bytes. (0xFF60 is avoided on purpose so VIA and Vial do not try to talk to the board.)
- Endpoints: 0x85 interrupt IN and 0x05 interrupt OUT, 64 bytes, bInterval 4 at High Speed (8 microframes = 1 ms), 1 at Full Speed.
- TX FIFO 5: 0x20 words in `usb_port.c`. Today RX 0x200 + TX0..4 (0x40, 0x40, 0x40, 0x10, 0x80) = 848 words; with 0x20 more it is 880. Check against the OTG_HS FIFO size in RM0456 before building.
- Configuration grows by 32 bytes (interface 9, HID 9, two endpoints 7 + 7): `CFG_LEN` 125 -> 157. bcdDevice 2.01 -> 2.02 so Windows reads the new layout. The CDC COM port number may change once.
- Windows opens vendor-page HID collections without a driver and lets several programs share them, so the app, VS Code and the console tool can all be open together.

## Report layout (both directions)

| Byte | Field | Notes |
|---|---|---|
| 0 | cmd | Request id from the host. Device-initiated reports set bit 7 (0x80 or more). |
| 1 | seq | Chosen by the host, echoed in the reply. 0 in device-initiated reports. |
| 2 | status | 0 in requests. In replies: 0 OK, 1 unknown command, 2 bad argument, 3 busy (key down, save running), 4 not supported, 5 flash error. |
| 3 | len | Payload length, 0 to 60. |
| 4..63 | payload | Little-endian. Unused bytes are 0. |

One request in flight at a time from the app. The device answers within 10 ms or the app retries once with the same seq.

## Timing rules (8K must hold)

- The handler runs in the idle part of each 125 us period, after `Scan()`, never inside it. At most one OUT report is parsed per period. Replies go into a 4-deep IN queue sent from `Keyboard_DataIn`.
- GET commands only copy from RAM. SET commands change RAM and mark the settings dirty; nothing touches flash until SAVE.
- Live stream reports are built at most at the requested rate (10 to 100 Hz) from values the scan already computed.
- Pass/fail: with the app open and the stream at 100 Hz, `s` still shows scan max under 125 us and 0 periods missed.

## Commands

### 0x01 GET_INFO
Reply: u8 protocol (1), u8 fw_major, u8 fw_minor, u8 keys (15), u8 layers (4), u8 features, u16 settings_size, char build[12], char product[24].
features: bit0 matrix, bit1 TMR, bit2 encoder, bit3 wireless, bit4 LEDs, bit5 flash save.

### 0x02 GET_STATUS
Reply: u8 route (0 none, 1 USB, 2 Bluetooth, 3 2.4 GHz), u8 link_up, u8 host_answering, u8 host_leds (bit0 Num, bit1 Caps, bit2 Scroll), u8 leds_known, u8 idle, u8 dirty, u8 usb_high_speed, u16 scan_last_us, u16 scan_max_us, u16 scan_period_us, u32 scan_count, u32 scan_late, u32 uptime_s, u16 fault_count, u16 tmr_usable_mask, u16 keys_down_mask, u16 vdda_mv, char reset_text[16].
scan_max_us is the worst case since the last GET_STATUS (same as `s`).

### 0x03 STREAM_CTRL
Request: u8 enable, u8 rate_hz (10 to 100).

### 0x83 STREAM (device to host)
u32 t_ms, u16 down_mask, u16 mech_mask, u16 tmr_mask, u16 travel_permille[15], i8 enc_delta (detents since last frame), u8 enc_sw, u8 host_leds. 43 bytes.

### 0x10 GET_KEYMAP / 0x11 SET_ACTION
GET request: u8 layer. Reply: u16 action[18] (keys K1 to K15, then encoder CW, CCW, click).
SET request: u8 layer, u8 slot (0 to 17), u16 action.

Action codes:
| Range | Meaning |
|---|---|
| 0x0000 | nothing |
| 0x0001 | transparent (use the layer below) |
| 0x0004 to 0x00E7 | keyboard usage (page 0x07), modifiers 0xE0 to 0xE7 included |
| 0x1000 + usage | consumer usage, 12 bits (0x10E9 volume up, 0x10EA volume down, 0x10E2 mute, 0x10CD play/pause) |
| 0x2000 + n | layer n while held |
| 0x2100 + n | toggle layer n |
| 0x3001 | re-zero magnetic keys (same as `z`, hands off) |
| 0x3002 | forget learned travel (same as `f`) |
| 0x3003 | next lighting effect |
| 0x3004 / 0x3005 | lighting brighter / dimmer |

### 0x20 GET_KEYCFG / 0x21 SET_KEYCFG
GET request: u8 key (0 to 14). Reply: u8 key, u8 source (0 none, 1 matrix, 2 TMR, 3 either, 4 auto), u8 resolved, u8 rapid, u16 actuation_permille, u16 release_permille, u16 rt_press_mv, u16 rt_release_mv, u8 calibrated, u8 tmr_valid, u16 full_mv, i32 rest_uv.
SET request: u8 key, u8 source, u8 rapid, u16 actuation_permille, u16 release_permille, u16 rt_press_mv, u16 rt_release_mv. The device clamps to the limits below and the reply carries the stored values.
Limits: actuation 50 to 950, release at least 20 below actuation, never closer to rest than `V1_TMR_MIN_ACTUATION_MV`; rapid trigger 20 to 400 mV.
Firmware change: actuation, release and rapid trigger become per key in `ke_key_t` (today they are global in `ke_params_t`, rapid is the only per-key flag).

### 0x30 CAL
Request: u8 op, then op data.
| op | Action | Reply |
|---|---|---|
| 0 | re-zero all magnetic keys (hands off), like `z` | after the 256 scans |
| 1 | forget learned travel, like `f` | at once |
| 2 | start wiring learn, like `m` | at once; then 0x85 events |
| 3 | stop wiring learn | at once |
| 4 | get channel map | u8 key_of_channel[16] |
| 5 | set channel map (u8 key_of_channel[16]) | stored map |
| 6 | sensor self-test, like `t` | u16 usable_mask, u16 rest_mv[16] |

### 0x85 CAL_EVENT (device to host, during wiring learn)
u8 channel, u16 swing_mv. The app highlights key Kn, waits for the event, records the channel, then moves to the next key and finally sends op 5.

### 0x40 GET_SETTING / 0x41 SET_SETTING
Request: u8 id (and i32 value for SET). Reply: u8 id, i32 value, i32 min, i32 max.
| id | Setting | Default | Applies |
|---|---|---|---|
| 1 | auto Num Lock on connect | 1 | next connect |
| 2 | encoder reverse | 0 | now |
| 3 | idle after (ms) | 5000 | now |
| 4 | USB report rate (Hz: 8000, 4000, 2000, 1000) | 8000 | after replug (bInterval is read at enumeration) |
| 5 | scan period on wireless (us) | 125 | now |
| 6 | matrix release debounce (us) | 10000 | now |
| 7 | matrix eager press | 1 | now |
| 8 | default actuation (permille) | 400 | keys without their own value |
| 9 | default hysteresis (permille) | 100 | same |
| 20 | lighting effect (0 off, 1 per-key, 2 solid, 3 breathing, 4 reactive, 5 travel, 6 wave) | 1 | now |
| 21 | lighting brightness (0 to 255) | 64 | now |
| 22 | lighting speed (0 to 255) | 128 | now |
| 23 | solid / accent color (0xRRGGBB) | 0x7FD3FF | now |

### 0x48 GET_LEDS / 0x49 SET_LEDS
GET reply: u8 rgb[15][3]. SET request: u8 first, u8 count, then count x 3 bytes. The device caps total brightness: full white on all 15 SK6812MINI-E plus the rest of the board can exceed the devboard's 500 mA polyfuse (F1). Measure the real current before raising the cap.

### 0x50 SAVE, 0x51 DEFAULTS, 0x52 REVERT
SAVE writes the settings block to flash: status 3 (busy) if a key is down. DEFAULTS loads defaults into RAM (SAVE to keep). REVERT reloads the saved block.

### 0x60 GET_DIAG
Reply: u16 fault_count, char reset_text[24], u32 usb_queue_overflow, u32 rollover_dropped, u32 cdc_dropped.

### 0x70 REBOOT
Request: u8 mode (0 normal). Mode 1 (into the ST USB bootloader, so Build + Flash needs no BOOT button) is reserved until it is tested on the board.

## Settings block in flash

Two 8 KB slots at the end of bank 2 (0x083FC000 and 0x083FE000; the U5A5RJ has 4 MB in two 2 MB banks), so code in bank 1 keeps running while a page erases. Each slot: u32 magic "KPS1", u16 version, u16 size, u32 generation, the settings, u32 CRC-32. The valid slot with the higher generation wins; if neither is valid, defaults from `v1_config.h`. Stored: keymap (4 layers x 18), per-key source, rapid, actuation, release, rapid-trigger thresholds, learned full travel (so no re-press after power-up), channel map, the settings above, LED colors. Rest voltage is still measured at every power-up (it drifts with temperature).

## Not in v1 of the protocol
Config over 2.4 GHz or Bluetooth (the dongle would have to relay), firmware update from the app, macros.
