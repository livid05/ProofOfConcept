/* keyboard.h - USB HID interface of the v1 firmware (usb_keyboard.c). */
#ifndef KEYBOARD_H
#define KEYBOARD_H
#include "usbd_core.h"
extern USBD_HandleTypeDef usb_device;
extern USBD_ClassTypeDef keyboard_class;
extern USBD_DescriptorsTypeDef keyboard_descriptors;
extern volatile uint8_t keyboard_busy, consumer_busy;
/* Increments on every new USB configuration (connect, reset, re-plug). */
extern volatile uint32_t keyboard_epoch;
/* 1 while the host has configured the device (not while suspended). */
uint8_t Keyboard_IsConfigured(void);
/* Host keyboard LEDs from SET_REPORT: bit 0 Num Lock, 1 Caps Lock, 2 Scroll Lock. */
uint8_t Keyboard_HostLeds(void);
/* 1 once the host has sent the LED state (macOS, for example, may never do so). */
uint8_t Keyboard_HostLedsKnown(void);
/* Full 8-byte boot keyboard report on endpoint 0x81. 1 = accepted, 0 = busy. */
uint8_t Keyboard_SendReport(const uint8_t report[8]);
/* Consumer usage (0 = released) on endpoint 0x82. 1 = accepted, 0 = busy. */
uint8_t Consumer_SendReport(uint16_t usage);
/* Console (CDC serial port). Cdc_Write queues text only while a terminal has
 * the port open and returns how many bytes fitted; Cdc_Task sends it (call
 * with interrupts masked, like the report functions).
 */
uint32_t Cdc_Write(const char *data, uint32_t len);
void Cdc_Task(void);
int32_t Cdc_GetChar(void);
uint8_t Cdc_TerminalOpen(void);
uint32_t Cdc_OpenCount(void);
uint32_t Cdc_Dropped(void);
/* Repeats the last keyboard report if the host asked for it with SET_IDLE. */
void Keyboard_Idle(void);
#endif
