// radio24.cpp - see radio24.h. Based on the RP2040-stage esb_bridge / esb_dongle
// drivers (same radio setup), with a 14-byte packet and TX and RX in one file,
// plus a short reply from the dongle (PC keyboard LEDs) every 100 ms.
#include "radio24.h"
#include <nrfx.h>
#include <string.h>

static uint8_t buf[RADIO_PAYLOAD];

static void hfclk_start(void) {
    NRF_CLOCK->TASKS_HFCLKSTART = 1;      // the radio needs the 32 MHz crystal
    while (!NRF_CLOCK->EVENTS_HFCLKSTARTED) {}
    NRF_CLOCK->EVENTS_HFCLKSTARTED = 0;
}

static void radio_configure(void) {
    NRF_RADIO->POWER = 1;
    NRF_RADIO->MODE = RADIO_MODE_MODE_Nrf_2Mbit << RADIO_MODE_MODE_Pos;
    NRF_RADIO->TXPOWER = RADIO_TXPOWER_TXPOWER_Pos4dBm << RADIO_TXPOWER_TXPOWER_Pos;
    NRF_RADIO->FREQUENCY = RADIO_CHANNEL;
    NRF_RADIO->BASE0 = RADIO_BASE_ADDR;
    NRF_RADIO->PREFIX0 = RADIO_PREFIX;
    NRF_RADIO->TXADDRESS = 0;
    NRF_RADIO->RXADDRESSES = 1;
    NRF_RADIO->PCNF0 = 0;                 // fixed length, no S0/S1
    NRF_RADIO->PCNF1 = (RADIO_PAYLOAD << RADIO_PCNF1_MAXLEN_Pos) |
                       (RADIO_PAYLOAD << RADIO_PCNF1_STATLEN_Pos) |
                       (3UL << RADIO_PCNF1_BALEN_Pos) |
                       (RADIO_PCNF1_ENDIAN_Little << RADIO_PCNF1_ENDIAN_Pos) |
                       (RADIO_PCNF1_WHITEEN_Enabled << RADIO_PCNF1_WHITEEN_Pos);
    NRF_RADIO->DATAWHITEIV = RADIO_CHANNEL;
    NRF_RADIO->CRCCNF = (RADIO_CRCCNF_LEN_Two << RADIO_CRCCNF_LEN_Pos) |
                        (RADIO_CRCCNF_SKIPADDR_Skip << RADIO_CRCCNF_SKIPADDR_Pos);
    NRF_RADIO->CRCPOLY = 0x11021;
    NRF_RADIO->CRCINIT = 0xFFFF;
    // Fast ramp-up (40 us instead of 130 us): quicker turnaround for replies.
    NRF_RADIO->MODECNF0 = (RADIO_MODECNF0_RU_Fast << RADIO_MODECNF0_RU_Pos) |
                          (RADIO_MODECNF0_DTX_Center << RADIO_MODECNF0_DTX_Pos);
}

static void radio_off(void) {
    NRF_RADIO->EVENTS_DISABLED = 0;
    NRF_RADIO->TASKS_DISABLE = 1;
    while (!NRF_RADIO->EVENTS_DISABLED) {}
    NRF_RADIO->EVENTS_DISABLED = 0;
}

void radio_init_tx(void) {
    hfclk_start();
    radio_configure();
    NRF_RADIO->PACKETPTR = (uint32_t)buf;
    NRF_RADIO->SHORTS = RADIO_SHORTS_READY_START_Msk;
}

// First copy ramps the radio up (~0.13 ms); further copies start straight
// from TXIDLE with no ramp. 14 bytes at 2 Mbit/s is about 0.1 ms on air.
void radio_send_n(const void *pkt, uint8_t copies) {
    if (copies == 0) return;
    memcpy(buf, pkt, RADIO_PAYLOAD);
    NRF_RADIO->EVENTS_END = 0;
    NRF_RADIO->EVENTS_DISABLED = 0;
    NRF_RADIO->TASKS_TXEN = 1;
    while (!NRF_RADIO->EVENTS_END) {}
    NRF_RADIO->EVENTS_END = 0;
    for (uint8_t i = 1; i < copies; i++) {
        NRF_RADIO->TASKS_START = 1;
        while (!NRF_RADIO->EVENTS_END) {}
        NRF_RADIO->EVENTS_END = 0;
    }
    NRF_RADIO->TASKS_DISABLE = 1;
    while (!NRF_RADIO->EVENTS_DISABLED) {}
    NRF_RADIO->EVENTS_DISABLED = 0;
}

bool radio_send_listen(const void *pkt, void *reply, uint32_t window_us, bool (*abort_fn)(void)) {
    memcpy(buf, pkt, RADIO_PAYLOAD);
    NRF_RADIO->SHORTS = RADIO_SHORTS_READY_START_Msk | RADIO_SHORTS_END_DISABLE_Msk;
    NRF_RADIO->EVENTS_END = 0;
    NRF_RADIO->EVENTS_DISABLED = 0;
    NRF_RADIO->TASKS_TXEN = 1;
    while (!NRF_RADIO->EVENTS_DISABLED) {}
    NRF_RADIO->EVENTS_DISABLED = 0;
    NRF_RADIO->EVENTS_END = 0;
    NRF_RADIO->TASKS_RXEN = 1;                 // same shorts: READY->START, END->DISABLE
    uint32_t t0 = micros();
    bool got = false;
    for (;;) {
        if (NRF_RADIO->EVENTS_END) {
            while (!NRF_RADIO->EVENTS_DISABLED) {}
            NRF_RADIO->EVENTS_DISABLED = 0;
            NRF_RADIO->EVENTS_END = 0;
            got = NRF_RADIO->CRCSTATUS == RADIO_CRCSTATUS_CRCSTATUS_CRCOk;
            if (got) memcpy(reply, buf, RADIO_PAYLOAD);
            break;
        }
        if ((micros() - t0) >= window_us || (abort_fn && abort_fn())) {
            radio_off();
            break;
        }
    }
    NRF_RADIO->SHORTS = RADIO_SHORTS_READY_START_Msk;  // back to radio_send_n's setup
    return got;
}

static void rx_start(void) {
    // READY -> START, and END -> START so the receiver re-arms by itself in
    // hardware: no gap between packets while the CPU handles USB.
    NRF_RADIO->SHORTS = RADIO_SHORTS_READY_START_Msk | RADIO_SHORTS_END_START_Msk;
    NRF_RADIO->EVENTS_READY = 0;
    NRF_RADIO->EVENTS_END = 0;
    NRF_RADIO->TASKS_RXEN = 1;
    while (!NRF_RADIO->EVENTS_READY) {}
    NRF_RADIO->EVENTS_READY = 0;
}

void radio_init_rx(void) {
    hfclk_start();
    radio_configure();
    NRF_RADIO->PACKETPTR = (uint32_t)buf;
    rx_start();
}

void radio_reply(const void *pkt) {
    radio_off();
    memcpy(buf, pkt, RADIO_PAYLOAD);
    NRF_RADIO->SHORTS = RADIO_SHORTS_READY_START_Msk | RADIO_SHORTS_END_DISABLE_Msk;
    NRF_RADIO->EVENTS_DISABLED = 0;
    NRF_RADIO->TASKS_TXEN = 1;
    while (!NRF_RADIO->EVENTS_DISABLED) {}
    NRF_RADIO->EVENTS_DISABLED = 0;
    rx_start();
}

bool radio_recv(void *pkt) {
    if (!NRF_RADIO->EVENTS_END) return false;
    NRF_RADIO->EVENTS_END = 0;
    bool ok = NRF_RADIO->CRCSTATUS == RADIO_CRCSTATUS_CRCSTATUS_CRCOk;
    if (ok) memcpy(pkt, buf, RADIO_PAYLOAD);
    return ok;
}
