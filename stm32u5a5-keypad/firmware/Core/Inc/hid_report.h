/* hid_report.h - building the keyboard and consumer-control reports.
 * Board-independent (tested on a PC by tests/host/harness_v1.c).
 *
 * Keyboard report: 8 bytes, the USB boot-keyboard layout, used both for USB
 * and for the wireless link: byte 0 modifier bits, byte 1 reserved,
 * bytes 2..7 up to six keys in the order they were pressed.
 * Consumer report: one 16-bit usage (0 = nothing pressed), e.g. 0x00E9 Volume Up.
 */
#ifndef HID_REPORT_H
#define HID_REPORT_H

#include <stdint.h>

#define HID_KBD_REPORT_LEN 8U
#define HID_KBD_KEYS 6U
#define HID_NUMLOCK_USAGE 0x53U
#define HID_LED_NUMLOCK 0x01U

/* Apply one press or release. Returns 0 if a press was dropped because six
 * keys are already held, otherwise 1.
 */
uint8_t Hid_KbdApply(uint8_t report[HID_KBD_REPORT_LEN], uint8_t usage, uint8_t pressed);
void Hid_KbdClear(uint8_t report[HID_KBD_REPORT_LEN]);
uint8_t Hid_KbdSame(const uint8_t a[HID_KBD_REPORT_LEN], const uint8_t b[HID_KBD_REPORT_LEN]);

/* A short queue of consumer-control "taps" (press, then release). The encoder
 * can turn faster than reports go out; each detent is kept as its own tap.
 */
#define HID_CQ_SIZE 32U
typedef struct
{
    uint16_t q[HID_CQ_SIZE];
    uint8_t head, tail;
    uint32_t dropped;
} hid_cq_t;

void Hid_CqInit(hid_cq_t *c);
/* Queue usage-then-0. Returns 0 (and counts a drop) if there is no room. */
uint8_t Hid_CqTap(hid_cq_t *c, uint16_t usage);
/* 1 and *usage = next report if one is waiting. Hid_CqPop removes it. */
uint8_t Hid_CqPeek(const hid_cq_t *c, uint16_t *usage);
void Hid_CqPop(hid_cq_t *c);

#endif
