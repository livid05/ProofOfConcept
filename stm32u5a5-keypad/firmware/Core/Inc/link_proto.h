/* link_proto.h - frames between the STM32 and the nRF52840 radio board.
 * Board-independent; the same file is copied into ../nrf_bridge/ so both
 * sides always agree. Tested on a PC by tests/host/harness_v1.c.
 *
 * Frame: 0xA5, type, length, payload (0..16 bytes), CRC-8.
 *   CRC-8: polynomial 0x07, start value 0, over type, length and payload.
 *   A receiver that sees a bad CRC or a bad length drops the frame and looks
 *   for the next 0xA5, so a lost or corrupted byte costs one frame, not the link.
 *
 * Every keyboard frame carries the WHOLE current report (not "key down" or
 * "key up" events). A lost frame is therefore healed by the next one, and the
 * STM32 repeats the current report with every heartbeat, so a key can never
 * stay stuck on the PC because one frame went missing.
 *
 * STM32 -> nRF
 *   0x01 KBD       8 bytes: boot keyboard report (modifiers, 0, six keys)
 *   0x02 CONSUMER  2 bytes: consumer usage, low byte first (0 = released)
 *   0x03 HELLO     2 bytes: firmware version major, minor. Sent as a heartbeat.
 * nRF -> STM32
 *   0x81 STATUS    1 byte: bit 0 = a host is connected over BLE,
 *                          bit 1 = advertising (waiting for a host)
 *   0x82 LEDS      1 byte: host keyboard LEDs over BLE (bit 0 = Num Lock)
 */
#ifndef LINK_PROTO_H
#define LINK_PROTO_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LINK_SOF 0xA5U
#define LINK_MAX_PAYLOAD 16U
#define LINK_MAX_FRAME (LINK_MAX_PAYLOAD + 4U)

#define LINK_T_KBD 0x01U
#define LINK_T_CONSUMER 0x02U
#define LINK_T_HELLO 0x03U
#define LINK_T_STATUS 0x81U
#define LINK_T_LEDS 0x82U
#define LINK_T_LOG 0x83U /* nRF -> STM32: a piece of a text line for the console, '\n' ends it */

#define LINK_STATUS_CONNECTED 0x01U
#define LINK_STATUS_ADVERTISING 0x02U

uint8_t Link_Crc8(const uint8_t *data, uint32_t len);

/* Writes one frame into out (at least LINK_MAX_FRAME bytes). Returns its
 * length, or 0 if len is too long.
 */
uint32_t Link_Encode(uint8_t type, const uint8_t *payload, uint8_t len, uint8_t *out);

typedef struct
{
    uint8_t state; /* 0 wait SOF, 1 type, 2 length, 3 payload, 4 CRC */
    uint8_t type, len, pos;
    uint8_t payload[LINK_MAX_PAYLOAD];
    uint32_t frames_ok, frames_bad;
} link_rx_t;

void Link_RxInit(link_rx_t *r);
/* Feed one received byte. Returns 1 when a complete, valid frame is in
 * r->type / r->len / r->payload (valid until the next call).
 */
uint8_t Link_RxFeed(link_rx_t *r, uint8_t byte);

#ifdef __cplusplus
}
#endif

#endif
