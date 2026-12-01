/* v1_config.h - every setting of the v1 numpad firmware in one place.
 *
 * Hardware: Devboard RevK (STM32U5A5RJT6) + Numpad RevE (15 keys + EC11 encoder)
 * + an nRF52840 board running ../nrf_bridge/nrf_bridge.ino for wireless.
 *
 * What v1 does:
 *   - Scans the mechanical 4 x 4 matrix and all 16 TMR inputs every 125 us.
 *   - Each key can be mechanical, magnetic (TMR), or either. AUTO decides at
 *     power-up from the TMR self-test, so a mix of switch types just works.
 *   - Magnetic keys calibrate themselves (rest at power-up, full travel learned
 *     from real presses), with adjustable actuation and optional rapid trigger.
 *   - Rotary encoder: volume up/down, click = mute (USB consumer control).
 *   - USB High Speed at 8K when a PC is connected; otherwise reports go over
 *     UART to the nRF52840, which sends them over Bluetooth LE.
 *   - Drops to a 1 kHz scan with sleep between scans after a few idle seconds.
 *
 * Nothing in this file has been measured on the v1 image yet. Values come from
 * the 2026-11-18 bench session with the TMR test image and from the KiCad files.
 */
#ifndef V1_CONFIG_H
#define V1_CONFIG_H

#include <stdint.h>

/* ---- Firmware identity ----------------------------------------------------- */
#define V1_VERSION_MAJOR 1U
#define V1_VERSION_MINOR 0U
#define V1_USB_PRODUCT "Keypad U5A5 v1"

/* ---- Feature switches (1 = on) -------------------------------------------- */
#define V1_ENABLE_MATRIX 1U   /* mechanical 4 x 4 matrix */
#define V1_ENABLE_TMR 1U      /* magnetic sensors through the mux and ADC */
#define V1_ENABLE_ENCODER 1U  /* EC11 rotary encoder */
#define V1_ENABLE_WIRELESS 1U /* UART link to the nRF52840 */
#define V1_ENABLE_IDLE 1U     /* slow scan + sleep while nothing happens */
#define V1_AUTO_NUMLOCK 1U    /* turn host Num Lock on once, so keypad digits type digits */

/* ---- Scan timing ------------------------------------------------------------
 * One full scan (matrix + 16 TMR inputs + encoder) every V1_SCAN_PERIOD_US.
 * 125 us = one USB High Speed microframe = 8K. The firmware counts scans that
 * ran late in app_scan_late, and the longest scan in app_scan_max_us, so this
 * can be checked with a debugger before it is trusted.
 */
#define V1_SCAN_PERIOD_US 125U
/* After this long with no key, encoder or link activity, scan every
 * V1_IDLE_SCAN_US and sleep (WFI) between scans. The first press after idle
 * can be up to V1_IDLE_SCAN_US late; every following event is back at 8K.
 */
#define V1_IDLE_AFTER_MS 5000U
#define V1_IDLE_SCAN_US 1000U

/* ---- Keys -------------------------------------------------------------------
 * Keys are numbered K1..K15 in reading order: K1-K4 top row, K5-K8, K9-K12,
 * K13-K15 bottom row (the bottom-right position is the encoder).
 * Matrix position of key Kn: row (n-1)/4, column (n-1)%4, so the matrix wiring
 * in matrix_config.h is unchanged from the 4 x 4 keyboard.
 */
#define V1_KEYS 15U

/* HID usage of each key, K1..K15. These are keypad usages, so Num Lock must be
 * on in the host (V1_AUTO_NUMLOCK does that once per connection).
 *   K1 KP7   K2 KP8   K3 KP9   K4 KP-
 *   K5 KP4   K6 KP5   K7 KP6   K8 KP+
 *   K9 KP1   K10 KP2  K11 KP3  K12 KP Enter
 *   K13 KP0  K14 KP.  K15 Backspace
 * Modifiers 0xE0-0xE7 are allowed and set modifier bits.
 */
#define V1_KEYMAP {0x5F, 0x60, 0x61, 0x56, 0x5C, 0x5D, 0x5E, 0x57, \
                   0x59, 0x5A, 0x5B, 0x58, 0x62, 0x63, 0x2A}

/* Where each key's signal comes from:
 *   V1_SRC_AUTO    TMR channel passes the power-up self-test -> EITHER, else MATRIX
 *   V1_SRC_MATRIX  mechanical switch only
 *   V1_SRC_TMR     magnetic sensor only
 *   V1_SRC_EITHER  down when the switch contact OR the sensor says down
 *   V1_SRC_NONE    key disabled
 * EITHER is the safe hybrid: a mechanical switch has no magnet, so its sensor
 * never moves, and a magnetic switch has no contact, so its matrix bit never
 * closes.
 */
#define V1_SRC_NONE 0U
#define V1_SRC_MATRIX 1U
#define V1_SRC_TMR 2U
#define V1_SRC_EITHER 3U
#define V1_SRC_AUTO 4U
#define V1_KEY_SOURCE {V1_SRC_AUTO, V1_SRC_AUTO, V1_SRC_AUTO, V1_SRC_AUTO, V1_SRC_AUTO, \
                       V1_SRC_AUTO, V1_SRC_AUTO, V1_SRC_AUTO, V1_SRC_AUTO, V1_SRC_AUTO, \
                       V1_SRC_AUTO, V1_SRC_AUTO, V1_SRC_AUTO, V1_SRC_AUTO, V1_SRC_AUTO}

/* Rapid trigger per key (1 = on). Off by default: a numpad is mostly typed on.
 * Turn it on for keys used in games.
 */
#define V1_KEY_RAPID {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0}

/* ---- TMR wiring: the ADC table --------------------------------------------
 * Which key (1..15, 0 = nothing) is on each mux input. Entry c is the hole
 * printed "c+1" on the devboard's J8 adapter.
 *
 * Learned on the board on 2026-11-26 with the console's 'm' command. The
 * five magnetic keys (K7 hole 13, K10 hole 5, K12 hole 9, K13 hole 10, K15
 * hole 1) were matched from real presses. Entries for mechanical keys are
 * guesses kept from the older table and only matter once a magnetic switch
 * goes there: put one in, run 'm' again (keys you skip keep their entry),
 * and paste the new line here.
 */
#define V1_KEY_OF_CHANNEL {15, 0, 0, 4, 10, 8, 2, 0, 12, 13, 0, 9, 7, 5, 0, 1}

/* ---- TMR sampling ------------------------------------------------------------
 * Register-level fast scan from the tmr_fast image. 12 ADC cycles (0.75 us) of
 * sampling, one conversion per input.
 * Measured on the board 2026-11-26 with the console's 'p' (16 inputs, hands
 * off, worst input peak-to-peak noise):
 *     5 cycles 37 us 2.6 mV | 12 cycles 44 us 2.4 mV | 20 cycles 52 us 2.4 mV
 *    68 cycles 100 us 2.2 mV; the low-frequency trigger made no difference.
 * Whole scan at 12 cycles: 89-95 us (matrix 25-31, TMR 44, logic 20) of the
 * 125 us budget, so 8K holds with about 30 us to spare. 5 cycles would save
 * 7 us for no real noise cost if the budget ever gets tight.
 */
#define V1_TMR_SAMPLING LL_ADC_SAMPLINGTIME_12CYCLES
#define V1_TMR_SAMPLES 1U
#define V1_TMR_PREWAIT_CYCLES 0U
/* Fast scans averaged to take each key's rest voltage at power-up. */
#define V1_TMR_REST_SCANS 256U

/* ---- TMR press settings (millivolts from rest, either direction) ----------
 * Before a key has been pressed all the way once, it uses fixed thresholds.
 * After a full press of at least V1_TMR_LEARN_MIN_MV, the key is "calibrated"
 * and its actuation point is a fraction of its own measured travel.
 */
#define V1_TMR_PRESS_MV 150          /* uncalibrated: down at 150 mV */
#define V1_TMR_RELEASE_MV 100        /* uncalibrated: up again under 100 mV */
#define V1_TMR_LEARN_MIN_MV 300      /* smallest swing accepted as a full press */
#define V1_TMR_LEARN_MAX_MV 1500     /* larger swings are treated as a glitch */
#define V1_TMR_ACTUATION_PERMILLE 400 /* calibrated: down at 40 % of travel */
#define V1_TMR_HYSTERESIS_PERMILLE 100 /* calibrated: up 10 % of travel above that */
#define V1_TMR_MIN_ACTUATION_MV 80   /* never actuate closer to rest than this */
/* Rapid trigger: up after backing off V1_TMR_RT_RELEASE_MV from the deepest
 * point, down again after V1_TMR_RT_PRESS_MV more travel. Fully released
 * below V1_TMR_RT_REST_MV. The bench noise was about 2 mV peak to peak.
 */
#define V1_TMR_RT_PRESS_MV 60
#define V1_TMR_RT_RELEASE_MV 60
#define V1_TMR_RT_REST_MV 40
/* Rest follows slow drift (temperature) while the key is up and within this
 * window, with a time constant of about V1_TMR_DRIFT_DIV scans.
 */
#define V1_TMR_DRIFT_WINDOW_MV 30
#define V1_TMR_DRIFT_DIV 8192

/* Travel curve: the sensor voltage is not exactly linear in key travel. Entry i
 * is the travel (per mille of full) at a signal of i/8 of the key's full swing.
 * The default is a straight line. Measure a key with a ruler or depth gauge
 * and fill this in to make the actuation percentage physically accurate.
 * Values must rise from 0 to 1000.
 */
#define V1_TMR_CURVE {0, 125, 250, 375, 500, 625, 750, 875, 1000}

/* ---- Mechanical switches --------------------------------------------------- */
#define V1_MATRIX_EAGER_PRESS 1U  /* first closed sample = press */
#define V1_MATRIX_DEBOUNCE_US 10000U /* release needs 10 ms open */

/* ---- Encoder (Numpad J1 21/22/23 -> devboard pins) --------------------------
 * The numpad has 10 k pull-ups to 3.3 V and the encoder common goes to GND.
 * NEW WIRING for v1 (not on the bench yet):
 *   ENC_CLK (J1 21) -> PA0  (J2 pin 4)
 *   ENC_DT  (J1 22) -> PA1  (J2 pin 3)
 *   ENC_SW  (J1 23) -> PA4  (J3 pin 3)
 * EC11 encoders give four state changes per detent. Swap V1_ENC_REVERSE if
 * turning clockwise lowers the volume.
 */
#define V1_ENC_A_PORT GPIOA
#define V1_ENC_A_PIN GPIO_PIN_0
#define V1_ENC_B_PORT GPIOA
#define V1_ENC_B_PIN GPIO_PIN_1
#define V1_ENC_SW_PORT GPIOA
#define V1_ENC_SW_PIN GPIO_PIN_4
#define V1_ENC_STEPS_PER_DETENT 4
#define V1_ENC_REVERSE 0U
#define V1_ENC_SW_DEBOUNCE_US 5000U
/* Consumer-control usages (HID usage page 0x0C). */
#define V1_ENC_CW_USAGE 0x00E9U    /* Volume Up */
#define V1_ENC_CCW_USAGE 0x00EAU   /* Volume Down */
#define V1_ENC_CLICK_USAGE 0x00E2U /* Mute */

/* ---- Wireless link to the nRF52840 ----------------------------------------
 * USART2, 1 Mbaud, 8N1, plus GND:
 *   PA2 = TX -> nRF pad 024 (P0.24, Serial1 RX)
 *   PA3 = RX <- nRF pad 006 (P0.06, Serial1 TX; P0.25 is not broken out on
 *              the Pro Micro / SuperMini board, so the sketch moves TX here)
 * Devboard J5 (JST-SH) carries GND, +3V3, PA2 and PA3.
 *
 * Two-way (PA3 wired): the nRF reports every 250 ms whether its dongle
 * answers and the PC's Num Lock. Reports then go over the link only while the
 * dongle answers, and Num Lock follows the PC's LED.
 * V1_LINK_ONE_WAY 1: if the nRF never says anything (PA3 not wired), send over
 * the link anyway whenever no PC has configured the USB port.
 */
#define V1_LINK_ONE_WAY 1U
/* Without the host's Num Lock state (one-way mode), keypad digits would turn
 * into arrows and Home/End on a host with Num Lock off. 1 = over the link,
 * send the top-row digits and '.' instead of keypad 0-9 and keypad '.'
 * whenever the host's LED state is unknown. Keypad - + Enter are unaffected
 * by Num Lock and stay as they are.
 */
#define V1_LINK_PLAIN_DIGITS 1U
#define V1_LINK_BAUD 1000000U
#define V1_LINK_HEARTBEAT_MS 250U  /* also resends the current key state */
#define V1_LINK_TIMEOUT_MS 1000U   /* no status from the nRF this long = link down */

/* ---- User button SW3 (PC13) --------------------------------------------------
 * Short press: re-zero every magnetic key (keep hands off the keys).
 * Hold V1_BUTTON_LONG_MS: also forget the learned travel of every key.
 */
#define V1_BUTTON_PORT GPIOC
#define V1_BUTTON_PIN GPIO_PIN_13
#define V1_BUTTON_LONG_MS 3000U

#endif
