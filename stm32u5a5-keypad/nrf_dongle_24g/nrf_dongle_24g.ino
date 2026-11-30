// nrf_dongle_24g.ino - USB dongle for the v1 numpad's fast 2.4 GHz link.
//
// Runs on the Adafruit nRF52840 USB Key (board: "Raytac nRF52840 Dongle", as
// in the RP2040 stage). Plug it into the PC; no wiring. It receives the
// numpad's whole keyboard state over 2.4 GHz and is a USB keyboard + consumer
// control (volume, mute), polled every 1 ms (USB full speed, the nRF52840's
// limit).
//
// Safety: no packet for 100 ms (the bridge repeats every 20 ms) releases every
// key, so a lost link can never leave a key held.
//
// Every 100 ms the bridge asks for a reply; the dongle answers with the PC's
// keyboard LEDs (Num Lock) so the numpad can follow the real Num Lock state.
//
// Built with the Adafruit nRF52 core 1.7.0. Keep radio24.* identical to
// ../nrf_bridge_24g.
#include <Adafruit_TinyUSB.h>
#include "radio24.h"

static uint8_t const desc_hid_report[] = {
    TUD_HID_REPORT_DESC_KEYBOARD(HID_REPORT_ID(1)),
    TUD_HID_REPORT_DESC_CONSUMER(HID_REPORT_ID(2)),
};
Adafruit_USBD_HID usb_hid(desc_hid_report, sizeof(desc_hid_report), HID_ITF_PROTOCOL_NONE, 1, false);  // 1 ms polling; NONE as in the proven RP2040-stage dongle

#define LINK_LOST_MS 100UL

static uint8_t want[8], sent[8];   // keyboard report wanted / last sent to the PC
static uint8_t cons_seq_seen;
static bool cons_seen_any;
static uint16_t cons_usage;
static uint8_t taps_pending;       // encoder taps still to send
static bool tap_pressed;           // middle of a tap: press sent, release next
static uint32_t last_rx_ms;
static volatile uint8_t host_leds;   // from the PC's LED output report
static volatile bool host_leds_known;
// Debug on the dongle's own USB serial port (it is already on the PC): every
// LED report the PC sends is recorded here and printed from loop(), never from
// the USB callback itself.
static volatile uint8_t dbg_id, dbg_type, dbg_len, dbg_b0, dbg_b1;
static volatile uint32_t dbg_reports;
static uint32_t dbg_printed, last_dbg_ms, replies_sent;

// The PC sends the keyboard LEDs (Num, Caps, Scroll Lock) as an output report.
static uint16_t get_report_cb(uint8_t id, hid_report_type_t type, uint8_t *buf, uint16_t len) {
    (void)id; (void)type; (void)buf; (void)len;
    return 0;
}
static void set_report_cb(uint8_t id, hid_report_type_t type, uint8_t const *buf, uint16_t len) {
    dbg_id = id; dbg_type = (uint8_t)type; dbg_len = (uint8_t)len;
    dbg_b0 = len > 0 ? buf[0] : 0; dbg_b1 = len > 1 ? buf[1] : 0;
    dbg_reports++;
    if (type != HID_REPORT_TYPE_OUTPUT || len == 0) return;
    if (id == 1) { host_leds = buf[0]; host_leds_known = true; }
    else if (id == 0 && len >= 2 && buf[0] == 1) { host_leds = buf[1]; host_leds_known = true; }
}

void setup() {
    usb_hid.setReportCallback(get_report_cb, set_report_cb);
    usb_hid.begin();
    Serial.begin(115200);
    while (!TinyUSBDevice.mounted()) delay(1);
    radio_init_rx();
}

static void ServiceUsb(void) {
    if (!usb_hid.ready()) return;
    // Keyboard first: it is the latency-critical report.
    if (memcmp(want, sent, 8) != 0) {
        if (usb_hid.keyboardReport(1, want[0], &want[2])) memcpy(sent, want, 8);
        return;
    }
    if (tap_pressed) {
        if (usb_hid.sendReport16(2, 0)) tap_pressed = false;
    } else if (taps_pending) {
        if (usb_hid.sendReport16(2, cons_usage)) {
            taps_pending--;
            tap_pressed = true;
        }
    }
}

void loop() {
    radio_pkt_t p;
    // Drain every packet that arrived since the last pass.
    while (radio_recv(&p)) {
        if (p.magic != PKT_MAGIC || p.version != 1) continue;
        last_rx_ms = millis();
        if (p.flags & PKT_FLAG_REPLY) {
            radio_pkt_t r;
            memset(&r, 0, sizeof r);
            r.magic = PKT_REPLY_MAGIC;
            r.version = 1;
            r.kbd[0] = host_leds;
            r.kbd[1] = host_leds_known ? 1 : 0;
            r.kbd[2] = (uint8_t)dbg_reports;   // reports from the PC so far (for the numpad's console)
            r.kbd[3] = dbg_b0;
            r.kbd[4] = dbg_id;
            r.kbd[5] = dbg_len;
            r.flags = TinyUSBDevice.mounted() && !TinyUSBDevice.suspended() ? 1 : 0;
            radio_reply(&r);
            replies_sent++;
        }
        memcpy(want, p.kbd, 8);
        if (!cons_seen_any) {
            cons_seen_any = true;           // first packet: do not replay old taps
            cons_seq_seen = p.cons_seq;
        } else if (p.cons_seq != cons_seq_seen) {
            uint8_t n = (uint8_t)(p.cons_seq - cons_seq_seen);
            cons_seq_seen = p.cons_seq;
            cons_usage = (uint16_t)(p.cons_lo | (p.cons_hi << 8));
            if (n > 8) n = 8;               // a long gap: do not spin the volume wildly
            if (taps_pending + n <= 255) taps_pending += n;
        }
    }
    if (millis() - last_rx_ms > LINK_LOST_MS) {
        memset(want, 0, sizeof want);
        cons_seen_any = false;
    }
    ServiceUsb();
    if (dbg_reports != dbg_printed) {
        dbg_printed = dbg_reports;
        Serial.print("PC sent a report: id ");
        Serial.print(dbg_id);
        Serial.print(" type ");
        Serial.print(dbg_type);
        Serial.print(" len ");
        Serial.print(dbg_len);
        Serial.print(" bytes 0x");
        Serial.print(dbg_b0, HEX);
        Serial.print(" 0x");
        Serial.print(dbg_b1, HEX);
        Serial.print(" -> Num Lock ");
        Serial.println((host_leds & 1) ? "on" : "off");
    }
    if (millis() - last_dbg_ms >= 1000) {
        last_dbg_ms = millis();
        Serial.print("nrf_dongle_24g alive | replies sent: ");
        Serial.print(replies_sent);
        Serial.print(" | PC LEDs ");
        Serial.print(host_leds_known ? "known" : "unknown");
        Serial.print(" | Num Lock ");
        Serial.println((host_leds & 1) ? "on" : "off");
        replies_sent = 0;
    }
}
