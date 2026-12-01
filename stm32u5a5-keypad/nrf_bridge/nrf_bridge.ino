// nrf_bridge.ino - Bluetooth LE side of the v1 numpad (for the fastest link,
// see ../nrf_bridge_24g: 2.4 GHz to a USB dongle, about 1-2 ms instead of 7.5+).
//
// Runs on the nRF52840 Pro Micro board from the RP2040 stage, with the Adafruit
// nRF52 Arduino core and the "Adafruit Feather nRF52840 Express" board
// definition (the same setup as ../../ble_bridge). It receives whole keyboard
// reports from the STM32 over UART and sends them to the PC as a BLE HID
// keyboard with consumer control (volume, mute).
//
// Wiring (3.3 V logic on both boards, so no level shifter), TWO wires:
//   STM32 PA2 (USART2 TX)  ->  nRF pad "024" = P0.24 (Serial1 RX on the Feather
//                              definition; the pin the RP2040 bridge used)
//   GND                    --  any nRF GND pad
// One-way: Serial1 TX on the Feather definition is P0.25, which this Pro Micro
// board does not break out, so the STATUS/LEDS frames below go nowhere and the
// STM32 runs in one-way mode (V1_LINK_ONE_WAY). They are kept so a board with
// P0.25 broken out works two-way with no code change.
//
// Debug: open the Arduino Serial Monitor (115200) on this board's own USB port
// to see Bluetooth connects and every key report it forwards.
//
// Protocol: link_proto.h (copied from ../firmware/Core, keep both the same).
//   STM32 -> nRF: KBD (8-byte report), CONSUMER (16-bit usage), HELLO (heartbeat)
//   nRF -> STM32: STATUS every 100 ms (BLE host connected / advertising),
//                 LEDS when the host changes Num/Caps Lock
// Safety: if the STM32 goes quiet for 2 s (unplugged, reset), every key is
// released on the PC so nothing stays held.
//
// Not compiled or run yet for v1: the board's Arduino core is not installed
// where this was written. See ../docs/STATUS.md.

#include <bluefruit.h>
#include "link_proto.h"

#define LINK_BAUD 1000000UL     // must match V1_LINK_BAUD in v1_config.h
#define STATUS_PERIOD_MS 100UL
#define STM32_SILENT_MS 2000UL

BLEDis bledis;
BLEHidAdafruit blehid;

static link_rx_t rx;
static uint8_t last_kbd[8];         // what the STM32 last asked for
static uint8_t sent_kbd[8];         // what the BLE host last received
static uint16_t sent_consumer;
static volatile uint8_t host_leds;
static volatile bool leds_changed;
static volatile bool was_connected;
static uint32_t last_status_ms, last_hello_ms;

static void SendFrame(uint8_t type, const uint8_t *payload, uint8_t len) {
    uint8_t f[LINK_MAX_FRAME];
    uint32_t n = Link_Encode(type, payload, len, f);
    if (n) Serial1.write(f, n);
}

// BLE host wrote the keyboard LEDs (Num Lock = bit 0).
static void LedCallback(uint16_t conn_handle, uint8_t leds) {
    (void)conn_handle;
    host_leds = leds;
    leds_changed = true;
}

static void SendKbdIfChanged(void) {
    if (!Bluefruit.connected()) return;
    if (memcmp(last_kbd, sent_kbd, 8) == 0) return;
    if (blehid.keyboardReport(last_kbd[0], &last_kbd[2])) memcpy(sent_kbd, last_kbd, 8);
}

static void ConnectCallback(uint16_t conn_handle) {
    (void)conn_handle;
    memset(sent_kbd, 0xFF, sizeof sent_kbd);  // force the current state out
}

static void startAdv(void) {
    Bluefruit.Advertising.addFlags(BLE_GAP_ADV_FLAGS_LE_ONLY_GENERAL_DISC_MODE);
    Bluefruit.Advertising.addTxPower();
    Bluefruit.Advertising.addAppearance(BLE_APPEARANCE_HID_KEYBOARD);
    Bluefruit.Advertising.addService(blehid);
    Bluefruit.Advertising.addName();
    Bluefruit.Advertising.restartOnDisconnect(true);
    Bluefruit.Advertising.setInterval(32, 244);  // fast, then slow (units of 0.625 ms)
    Bluefruit.Advertising.setFastTimeout(30);
    Bluefruit.Advertising.start(0);
}

static void PrintReport(const uint8_t *r) {
    Serial.print("keys:");
    bool any = false;
    for (int i = 2; i < 8; i++) {
        if (r[i]) { Serial.print(" 0x"); Serial.print(r[i], HEX); any = true; }
    }
    if (r[0]) { Serial.print(" mods 0x"); Serial.print(r[0], HEX); any = true; }
    Serial.println(any ? "" : " (none)");
}

void setup() {
    Serial.begin(115200);  // debug on this board's own USB port
    Serial1.begin(LINK_BAUD);
    Link_RxInit(&rx);

    // Largest connection event and buffers: lets several reports go out in one
    // connection interval instead of waiting for the next one.
    Bluefruit.configPrphBandwidth(BANDWIDTH_MAX);
    Bluefruit.begin();
    Bluefruit.setTxPower(4);
    Bluefruit.setName("Keypad U5A5");
    // Ask for the fastest interval Bluetooth allows, 7.5 ms (units of 1.25 ms),
    // as both minimum and maximum. The PC decides in the end; Windows usually
    // grants 7.5 to 15 ms. For faster than that, use ../nrf_bridge_24g with the
    // USB dongle.
    Bluefruit.Periph.setConnInterval(6, 6);
    Bluefruit.Periph.setConnectCallback(ConnectCallback);

    bledis.setManufacturer("Tyler Judkins");
    bledis.setModel("Keypad U5A5 v1");
    bledis.begin();

    blehid.begin();
    blehid.setKeyboardLedCallback(LedCallback);

    startAdv();
}

void loop() {
    uint32_t now = millis();

    while (Serial1.available()) {
        if (!Link_RxFeed(&rx, (uint8_t)Serial1.read())) continue;
        last_hello_ms = now;  // any valid frame means the STM32 is alive
        if (rx.type == LINK_T_KBD && rx.len == 8) {
            if (memcmp(last_kbd, rx.payload, 8) != 0) {
                memcpy(last_kbd, rx.payload, 8);
                PrintReport(last_kbd);
            }
            SendKbdIfChanged();
        } else if (rx.type == LINK_T_CONSUMER && rx.len == 2) {
            uint16_t usage = (uint16_t)(rx.payload[0] | (rx.payload[1] << 8));
            if (usage) { Serial.print("consumer 0x"); Serial.println(usage, HEX); }
            if (Bluefruit.connected() && usage != sent_consumer) {
                bool ok = usage ? blehid.consumerReport(usage) : blehid.consumerKeyRelease();
                if (ok) sent_consumer = usage;
            }
        }
    }

    // A report the BLE stack refused (busy) is retried here.
    SendKbdIfChanged();

    // The STM32 went quiet: release everything on the host.
    static bool silent_reported;
    bool silent = now - last_hello_ms > STM32_SILENT_MS;
    if (silent != silent_reported) {
        silent_reported = silent;
        Serial.println(silent ? "no frames from the STM32 for 2 s (wire? STM32 on a PC's USB?): all keys released"
                              : "STM32 frames arriving");
    }
    if (silent) {
        memset(last_kbd, 0, sizeof last_kbd);
        SendKbdIfChanged();
        if (sent_consumer && Bluefruit.connected() && blehid.consumerKeyRelease()) sent_consumer = 0;
    }

    if (now - last_status_ms >= STATUS_PERIOD_MS) {
        last_status_ms = now;
        bool connected = Bluefruit.connected();
        uint8_t status = (connected ? LINK_STATUS_CONNECTED : 0) |
                         (Bluefruit.Advertising.isRunning() ? LINK_STATUS_ADVERTISING : 0);
        SendFrame(LINK_T_STATUS, &status, 1);
        if (connected && !was_connected) leds_changed = true;
        if (connected != was_connected)
            Serial.println(connected ? "Bluetooth host connected" : "Bluetooth host disconnected");
        was_connected = connected;
    }

    if (leds_changed) {
        leds_changed = false;
        uint8_t l = host_leds;
        SendFrame(LINK_T_LEDS, &l, 1);
    }
}
