/* Stand-in for the firmware's keyboard.h, used ONLY by harness_app.c.
 * Same functions as the real USB layer; the test supplies their bodies.
 */
#ifndef FAKE_APP_KEYBOARD_H
#define FAKE_APP_KEYBOARD_H
#include <stdint.h>
extern volatile uint32_t keyboard_epoch;
uint8_t Keyboard_IsConfigured(void);
uint8_t Keyboard_HostLeds(void);
uint8_t Keyboard_HostLedsKnown(void);
uint8_t Keyboard_SendReport(const uint8_t report[8]);
uint8_t Consumer_SendReport(uint16_t usage);
void Keyboard_Idle(void);
uint32_t Cdc_Write(const char *data, uint32_t len);
void Cdc_Task(void);
int32_t Cdc_GetChar(void);
uint8_t Cdc_TerminalOpen(void);
uint32_t Cdc_OpenCount(void);
uint32_t Cdc_Dropped(void);
#endif
