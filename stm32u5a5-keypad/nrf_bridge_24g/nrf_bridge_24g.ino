// nrf_bridge_24g.ino - FAST wireless for the v1 numpad: 2.4 GHz to a USB dongle.
//
// Runs on the TENSTAR Pro Micro nRF52840 (board: Adafruit Feather nRF52840
// Express), wired to the STM32 exactly like the Bluetooth bridge:
//   STM32 PA2 -> pad 024 (P0.24, Serial1 RX)
//   STM32 PA3 <- pad 006 (P0.06, Serial1 TX)      GND -- GND
// With the PA3 wire the link is two-way: this board tells the STM32 whether
// the dongle answers and the PC's Num Lock state (asked over the radio every
// 100 ms). Without it everything else still works one-way.
// The dongle (../nrf_dongle_24g, Adafruit nRF52840 USB Key) plugs into the PC.
//
// Latency: UART frame (0.12 ms at 1 Mbaud) -> radio burst of 3 copies
// (about 0.45 ms) -> dongle -> USB full speed, polled every 1 ms. Roughly 1 to
// 2 ms from the STM32 deciding a key is down to the PC seeing it, against at
// least 7.5 ms (the Bluetooth minimum) for the Bluetooth bridge.
//
// Built with the real Adafruit nRF52 core 1.7.0. Keep link_proto.* identical to ../firmware/Core and
// radio24.* identical to ../nrf_dongle_24g.
#include <Adafruit_TinyUSB.h>  // the core expects it; also gives the debug Serial
#include "link_proto.h"
#include "radio24.h"

#define LINK_BAUD 1000000UL
#define HEARTBEAT_MS 20UL      // resend the current state this often
#define STM32_SILENT_MS 300UL  // no frame from the STM32 this long: release all
#define COPIES 3               // copies per change (a lost copy costs nothing)
#define ASK_MS 100UL           // ask the dongle for the PC's LEDs this often
#define LISTEN_US 1500UL       // how long to wait for its answer
#define DONGLE_LOST_MS 500UL   // no answer this long: dongle gone
#define STATUS_MS 250UL        // tell the STM32 the link state this often
#define TX_PIN_D 11            // Arduino pin 11 of the Feather definition = P0.06 = pad 006

static link_rx_t rx;
static radio_pkt_t pkt;
static uint32_t last_frame_ms, last_tx_ms;
static bool released;
static uint32_t stat_bytes, stat_frames, stat_tx, last_stat_ms;
static uint8_t raw[24];
static uint16_t last_up;  // STM32 uptime from its last hello
static bool hello_seen;
static uint32_t last_ask_ms, last_reply_ms, last_status_ms, stat_replies;
static uint8_t pc_leds, pc_leds_known, dongle_mounted;
static uint8_t sent_leds = 0xFF;
static uint8_t dongle_reports, dongle_b0, dongle_id, dongle_len, reports_seen;
static bool reports_seen_valid, was_up, leds_said_valid;
static uint8_t leds_said;
static uint32_t last_log_ms, log_asks, log_answers;

// Text for the STM32's console (LINK_T_LOG frames over pad 006 -> PA3), so
// this board's state can be read with only the numpad's USB cable. A line
// starting with '~' is periodic status, shown only after 'n' in the console.
static void LinkWrite(uint8_t type, const uint8_t *payload, uint8_t len);
static void Log(const char *line) {
    size_t n = strlen(line);
    while (n) {
        uint8_t k = n > LINK_MAX_PAYLOAD ? LINK_MAX_PAYLOAD : (uint8_t)n;
        LinkWrite(LINK_T_LOG, (const uint8_t *)line, k);
        line += k;
        n -= k;
    }
    const uint8_t nl = '\n';
    LinkWrite(LINK_T_LOG, &nl, 1);
}

// The Pro Micro / nice!nano blue LED is P0.15 (the Feather board definition's
// LED pins are not on this board), driven directly. It toggles on every frame
// from the STM32, so a lit or flickering LED means the wire is working.
#define BOARD_LED_P0 15
static inline void LedInit(void) { NRF_P0->DIRSET = 1UL << BOARD_LED_P0; NRF_P0->OUTCLR = 1UL << BOARD_LED_P0; }
static inline void LedToggle(void) { NRF_P0->OUT ^= 1UL << BOARD_LED_P0; }

static bool KeyFrameWaiting(void) { return Serial1.available() > 0; }

static void LinkWrite(uint8_t type, const uint8_t *payload, uint8_t len) {
    uint8_t f[LINK_MAX_FRAME];
    uint32_t n = Link_Encode(type, payload, len, f);
    if (n) Serial1.write(f, n);
}

static bool DongleUp(uint32_t now) {
    return last_reply_ms && (now - last_reply_ms) < DONGLE_LOST_MS && dongle_mounted;
}

// Heartbeat that also asks the dongle for the PC's LEDs. Gives up early if a
// frame from the STM32 starts arriving, so a key press never waits on it.
static void SendAndAsk(uint32_t now) {
    radio_pkt_t reply;
    pkt.flags = PKT_FLAG_ALIVE | PKT_FLAG_REPLY;
    bool got = radio_send_listen(&pkt, &reply, LISTEN_US, KeyFrameWaiting);
    last_tx_ms = now;
    last_ask_ms = now;
    stat_tx++;
    log_asks++;
    if (got && reply.magic == PKT_REPLY_MAGIC && reply.version == 1) {
        last_reply_ms = millis();
        pc_leds = reply.kbd[0];
        pc_leds_known = reply.kbd[1] & 1;
        dongle_mounted = reply.flags & 1;
        dongle_reports = reply.kbd[2];
        dongle_b0 = reply.kbd[3];
        dongle_id = reply.kbd[4];
        dongle_len = reply.kbd[5];
        stat_replies++;
        log_answers++;
    }
}

// Events and status lines for the STM32's console.
static void LogService(uint32_t now, bool up) {
    char t[80];
    if (up != was_up) {
        was_up = up;
        Log(up ? "dongle answering" : "dongle NOT answering (unplugged, out of range, or PC asleep)");
    }
    if (up && (!reports_seen_valid || dongle_reports != reports_seen)) {
        if (reports_seen_valid) {
            snprintf(t, sizeof t, "dongle got a report from the PC: id %u len %u first byte 0x%02X",
                     dongle_id, dongle_len, dongle_b0);
            Log(t);
        }
        reports_seen = dongle_reports;
        reports_seen_valid = true;
    }
    if (up && pc_leds_known && (!leds_said_valid || ((pc_leds ^ leds_said) & 1))) {
        leds_said = pc_leds;
        leds_said_valid = true;
        Log((pc_leds & 1) ? "PC Num Lock on" : "PC Num Lock off");
    }
    if (now - last_log_ms >= 2000UL) {
        last_log_ms = now;
        snprintf(t, sizeof t, "~dongle answered %lu/%lu | Num Lock %s | PC reports %u",
                 (unsigned long)log_answers, (unsigned long)log_asks,
                 !pc_leds_known ? "unknown" : ((pc_leds & 1) ? "on" : "off"), dongle_reports);
        Log(t);
        log_answers = log_asks = 0;
    }
}

// Link state and Num Lock to the STM32 (over pad 006 -> PA3).
static void TellStm32(uint32_t now) {
    bool up = DongleUp(now);
    LogService(now, up);
    if (now - last_status_ms >= STATUS_MS) {
        last_status_ms = now;
        uint8_t st = up ? LINK_STATUS_CONNECTED : 0;
        LinkWrite(LINK_T_STATUS, &st, 1);
        if (up && pc_leds_known) {
            LinkWrite(LINK_T_LEDS, &pc_leds, 1);
            sent_leds = pc_leds;
        }
    } else if (up && pc_leds_known && pc_leds != sent_leds) {
        LinkWrite(LINK_T_LEDS, &pc_leds, 1);  // Num Lock changed: say so now
        sent_leds = pc_leds;
    }
}

static void Send(uint8_t copies) {
    pkt.flags = PKT_FLAG_ALIVE;
    radio_send_n(&pkt, copies);
    last_tx_ms = millis();
    stat_tx++;
}

// P0.13 switches this board's VCC pad (a P-channel switch from the 3.3 V
// rail; low turns VCC off). Drive it high first thing: when the board is
// powered THROUGH the VCC pad from the STM32's +3V3, an open switch leaves
// only its body diode (about 0.6 V lost), and when the board powers something
// FROM VCC, the switch has to be on anyway.
#define VCC_SWITCH_P0 13

void setup() {
    NRF_P0->DIRSET = 1UL << VCC_SWITCH_P0;
    NRF_P0->OUTSET = 1UL << VCC_SWITCH_P0;
    Serial.begin(115200);  // debug on this board's own USB port
    Serial1.setPins(PIN_SERIAL1_RX, TX_PIN_D);  // TX moved to pad 006 (P0.25 is not broken out)
    Serial1.begin(LINK_BAUD);
    Link_RxInit(&rx);
    memset(&pkt, 0, sizeof pkt);
    pkt.magic = PKT_MAGIC;
    pkt.version = 1;
    radio_init_tx();
    LedInit();
}

// Once a second: proof the sketch is alive, and what is arriving on pad 024.
static void Status(uint32_t now) {
    if (now - last_stat_ms < 1000UL) return;
    last_stat_ms = now;
    Serial.print("nrf_bridge_24g alive | bytes from STM32: ");
    Serial.print(stat_bytes);
    Serial.print(" | good frames: ");
    Serial.print(stat_frames);
    Serial.print(" | radio packets: ");
    Serial.print(stat_tx);
    Serial.print(" | dongle answers: ");
    Serial.print(stat_replies);
    if (DongleUp(now)) {
        Serial.print(" | PC Num Lock ");
        Serial.print(pc_leds_known ? ((pc_leds & 1) ? "on" : "off") : "unknown");
    } else {
        Serial.print(" | dongle not answering");
    }
    Serial.println();
    if (stat_bytes) {
        Serial.print("  raw:");
        uint32_t n = stat_bytes < sizeof raw ? stat_bytes : sizeof raw;
        for (uint32_t i = 0; i < n; i++) { Serial.print(raw[i] < 16 ? " 0" : " "); Serial.print(raw[i], HEX); }
        Serial.println();
    }
    if (stat_bytes == 0) Serial.println("  nothing on pad 024: check PA2 -> 024, GND -> GND, and that the STM32 is NOT on the PC's USB");
    else if (stat_frames == 0) Serial.println("  bytes arrive but no valid frames: wrong baud or noise on the wire");
    stat_bytes = stat_frames = stat_tx = stat_replies = 0;
}


void loop() {
    uint32_t now = millis();
    while (Serial1.available()) {
        uint8_t b = (uint8_t)Serial1.read();
        if (stat_bytes < sizeof raw) raw[stat_bytes] = b;
        stat_bytes++;
        if (!Link_RxFeed(&rx, b)) continue;
        stat_frames++;
        LedToggle();
        last_frame_ms = now;
        released = false;
        if (rx.type == LINK_T_KBD && rx.len == 8) {
            if (memcmp(pkt.kbd, rx.payload, 8) != 0) {
                memcpy(pkt.kbd, rx.payload, 8);
                Send(COPIES);  // send at once: this is the latency that matters
                Serial.print("keys:");
                for (int i = 2; i < 8; i++) if (pkt.kbd[i]) { Serial.print(" 0x"); Serial.print(pkt.kbd[i], HEX); }
                Serial.println();
            }
        } else if (rx.type == LINK_T_HELLO && rx.len >= 5) {
            uint16_t up = (uint16_t)(rx.payload[3] | (rx.payload[4] << 8));
            if (up < last_up) {  // uptime went backwards: the STM32 restarted
                Log("saw the STM32 restart");
                Serial.print("STM32 RESTARTED (was up ");
                Serial.print(last_up);
                Serial.println(" s)");
            }
            if (up < last_up || !hello_seen) {
                Serial.print("STM32 v");
                Serial.print(rx.payload[0]); Serial.print('.'); Serial.print(rx.payload[1]);
                Serial.print(" | crashes since power-up: "); Serial.print(rx.payload[2]);
                Serial.print(" | last reset: ");
                for (uint8_t i = 5; i < rx.len; i++) Serial.write(rx.payload[i]);
                Serial.println();
            }
            hello_seen = true;
            last_up = up;
        } else if (rx.type == LINK_T_CONSUMER && rx.len == 2) {
            uint16_t usage = (uint16_t)(rx.payload[0] | (rx.payload[1] << 8));
            if (usage) {  // releases are done by the dongle as part of each tap
                pkt.cons_seq++;
                pkt.cons_lo = rx.payload[0];
                pkt.cons_hi = rx.payload[1];
                Send(COPIES);
                Serial.print("consumer 0x");
                Serial.println(usage, HEX);
            }
        }
    }
    // STM32 gone (unplugged, reset, or typing over its own USB): release all.
    if (!released && now - last_frame_ms > STM32_SILENT_MS) {
        released = true;
        memset(pkt.kbd, 0, sizeof pkt.kbd);
        Send(COPIES);
        Serial.println("no frames from the STM32: all keys released");
    }
    if (now - last_tx_ms >= HEARTBEAT_MS) {
        if (now - last_ask_ms >= ASK_MS) SendAndAsk(now);
        else Send(1);
    }
    TellStm32(millis());
    Status(now);
}
