/* tmr_config.h - TMR hardware and self-test settings used by tmr_hw.c and
 * tmr_analysis.c in the v1 keyboard build. Press settings live in v1_config.h.
 *
 * The TMR test images in future_work/ keep their own copy of this file (found
 * first on their include path), so changing values here does not change them.
 *
 * Signal path (Devboard RevK + Numpad RevE):
 *   numpad sensor -> numpad J1 -> jumper wire -> devboard J8 hole "n" ->
 *   100 R + 4.7 nF RC -> CD74HC4067 input n-1 -> mux COM -> PC4 = ADC1_IN13.
 * Mux select: S0 = PA7, S1 = PB0, S2 = PB1, S3 = PB2. Mux enable is tied to GND.
 */
#ifndef TMR_CONFIG_H
#define TMR_CONFIG_H

/* ---- Mux and ADC pins (RevK netlist) ---- */
#define TMR_MUX_S0_PORT GPIOA
#define TMR_MUX_S0_PIN GPIO_PIN_7
#define TMR_MUX_S1_PORT GPIOB
#define TMR_MUX_S1_PIN GPIO_PIN_0
#define TMR_MUX_S2_PORT GPIOB
#define TMR_MUX_S2_PIN GPIO_PIN_1
#define TMR_MUX_S3_PORT GPIOB
#define TMR_MUX_S3_PIN GPIO_PIN_2
#define TMR_SIG_PORT GPIOC
#define TMR_SIG_PIN GPIO_PIN_4
#define TMR_SIG_PIN_NUMBER 4U
#define TMR_ADC_CHANNEL ADC_CHANNEL_13

/* SW3 (PC13 to GND); tmr_hw.c sets its pull-up. v1 uses it to re-zero. */
#define TMR_BUTTON_PORT GPIOC
#define TMR_BUTTON_PIN GPIO_PIN_13

#define TMR_CHANNELS 16U

/* ---- Timing used by the power-up self-test (blocking reads) ---- */
#define TMR_MUX_SETTLE_US 10U
#define TMR_PULL_SETTLE_US 3000U
/* Low-frequency trigger mode: safe for any gap between conversions (the idle
 * scan leaves about 1 ms between them).
 */
#define TMR_ADC_TRIGGER_LOW 1

/* ---- Self-test limits, per mille of the measured VDDA (from the test image) ---- */
#define TMR_OPEN_HIGH_PERMILLE 800
#define TMR_OPEN_LOW_PERMILLE 200
#define TMR_DRIVEN_SPAN_PERMILLE 100
#define TMR_NOPOWER_LOW_PERMILLE 100
#define TMR_NOPOWER_HIGH_PERMILLE 700
#define TMR_STUCK_LOW_PERMILLE 50
#define TMR_STUCK_HIGH_PERMILLE 950
#define TMR_REST_MIN_PERMILLE 250
#define TMR_REST_MAX_PERMILLE 750

/* Used only by tmr_analysis.c's test-image press tracker, which v1 does not
 * call (key_engine.c does the pressing); needed for it to compile.
 */
#define TMR_DRIFT_WINDOW_MV 30
#define TMR_DRIFT_DIV 1024

#endif
