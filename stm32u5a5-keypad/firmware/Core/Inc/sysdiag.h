/* sysdiag.h - why did the board last reset, crash capture, watchdog.
 *
 * A crash (HardFault) used to leave the MCU looping forever: the keyboard and
 * the console just stopped, and from the PC that looks the same as a loose USB
 * cable. Now the fault handler stores where it happened in RAM that survives a
 * reset, resets the board, and the console shows it on the next start. A
 * watchdog does the same for a hang (code stuck in a loop).
 */
#ifndef SYSDIAG_H
#define SYSDIAG_H

#include <stdint.h>

/* Read and clear the reset flags. Call once, early in main(). */
void SysDiag_Init(void);
/* One line describing the last reset, e.g. "crash (hard fault at 0x08001234)". */
const char *SysDiag_ResetText(void);
/* Crashes and watchdog resets since the board was last powered up. */
uint32_t SysDiag_FaultCount(void);
/* Start the independent watchdog (about 1 s) and feed it. Once started it
 * cannot be stopped until the next reset; it pauses while a debugger halts.
 */
void SysDiag_WatchdogStart(void);
void SysDiag_WatchdogKick(void);

#endif
