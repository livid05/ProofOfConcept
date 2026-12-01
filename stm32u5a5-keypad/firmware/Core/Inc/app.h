/* app.h - the v1 numpad application (app.c): scanning, outputs, power. */
#ifndef APP_H
#define APP_H

#include <stdint.h>

/* Call once after the clocks, KeyClock and USB are started. Runs the TMR
 * power-up self-test and takes every key's rest voltage (about 0.2 s), so
 * keep hands off the keys while plugging in.
 */
void App_Init(void);
/* Call forever from main(). Never blocks for long. */
void App_Task(void);

/* ---- Debug counters (watch them in a debugger) ---- */
extern volatile uint32_t app_scan_count;   /* scans done */
extern volatile uint32_t app_scan_late;    /* scan periods missed (ran late) */
extern volatile uint32_t app_scan_last_us; /* duration of the latest scan */
extern volatile uint32_t app_scan_max_us;  /* longest scan since start */
extern volatile uint32_t app_tmr_scan_cycles; /* CPU cycles of the latest TMR scan */
extern volatile uint32_t app_matrix_us, app_logic_us; /* parts of the latest scan */
extern volatile uint32_t app_tmr_init_error;  /* 0 = TMR ok, else TmrHw_Init step */
extern volatile uint32_t app_vdda_mv;
extern volatile uint16_t app_tmr_usable_mask; /* bit c = mux channel c passed the self-test */
extern volatile uint16_t app_keys_down_mask;  /* bit k = key K(k+1) down */
extern volatile uint32_t app_rollover_dropped, app_usb_queue_overflow;
extern volatile uint8_t app_route;      /* 0 none, 1 USB, 2 wireless */
extern volatile uint8_t app_link_up;    /* nRF answering */
extern volatile uint8_t app_ble_connected;
extern volatile uint8_t app_idle;       /* 1 = slow scan + sleep */

#endif
