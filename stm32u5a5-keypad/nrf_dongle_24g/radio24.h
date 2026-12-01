// radio24.h - bare-metal 2.4 GHz link (Nordic proprietary 2 Mbit/s) between the
// numpad's nRF52840 bridge and the USB dongle. The same file is in both sketch
// folders; keep them identical.
//
// Every packet carries the WHOLE keyboard state plus a counter of encoder
// "taps", never single key events, so a lost packet is healed by the next one
// and nothing can stay stuck. The bridge sends each change three times in a
// row (about 0.5 ms in total) and repeats the current state every 20 ms.
#pragma once
#include <Arduino.h>

#define RADIO_CHANNEL   80            // 2480 MHz, above Wi-Fi channel 13
#define RADIO_BASE_ADDR 0x5A5EB0A7UL  // v1 address (the RP2040-stage link used another one)
#define RADIO_PREFIX    0xC5
#define RADIO_PAYLOAD   14

// Packet layout
#define PKT_MAGIC 0xA7
typedef struct __attribute__((packed)) {
    uint8_t magic;        // PKT_MAGIC
    uint8_t version;      // 1
    uint8_t kbd[8];       // boot keyboard report: modifiers, 0, six keys
    uint8_t cons_seq;     // increments once per encoder step / click
    uint8_t cons_lo;      // usage of the latest tap (0x00E9 volume up ...)
    uint8_t cons_hi;
    uint8_t flags;        // bit 0: keyboard still alive (heartbeat)
} radio_pkt_t;
static_assert(sizeof(radio_pkt_t) == RADIO_PAYLOAD, "packet size");

// Reply packet (dongle -> bridge), same size: magic PKT_REPLY_MAGIC,
// kbd[0] = the PC's keyboard LEDs (bit 0 Num Lock), kbd[1] bit 0 = LEDs known,
// flags bit 0 = the dongle is mounted on a PC.
#define PKT_REPLY_MAGIC 0xA8
#define PKT_FLAG_ALIVE 0x01
#define PKT_FLAG_REPLY 0x02   // bridge -> dongle: answer this one

void radio_init_tx(void);
// Bridge: send one copy, then listen up to window_us for the dongle's reply.
// Stops listening early when abort() returns true (a key frame is waiting).
bool radio_send_listen(const void *pkt, void *reply, uint32_t window_us, bool (*abort_fn)(void));
// Dongle: stop receiving, send one reply packet, and go back to receiving.
void radio_reply(const void *pkt);
void radio_send_n(const void *pkt, uint8_t copies);  // blocking, ~0.2 ms + 0.12 ms per copy
void radio_init_rx(void);
bool radio_recv(void *pkt);                          // true when a packet with a good CRC arrived
