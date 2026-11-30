/* encoder.h - EC11 rotary encoder decoding (quadrature + push switch).
 * Board-independent: feed it the two signal levels and the switch level from
 * each scan. tests/host/harness_v1.c checks it with simulated turns and bounce.
 *
 * Decoding: the two signals A and B form a 2-bit state. Every legal change
 * (one bit at a time) counts +1 or -1; a change of both bits at once is
 * contact bounce or a missed sample and is ignored. A detent is reported after
 * steps_per_detent counts in the same direction (4 for an EC11), so bounce
 * that goes back and forth cancels itself out. Whenever the encoder is back in
 * its detent position (the state seen at start-up) any partial count is
 * dropped, so the report always lines up with the click you feel.
 */
#ifndef ENCODER_H
#define ENCODER_H

#include <stdint.h>

typedef struct
{
    int8_t steps_per_detent;
    uint8_t reverse;
    uint32_t sw_debounce_us;
    uint8_t state;      /* last AB state */
    uint8_t rest_state; /* AB state at a detent (taken at start-up) */
    int8_t acc;         /* counts since the last detent */
    uint8_t sw_raw, sw_down;
    uint32_t sw_changed_us;
    uint8_t started;
} enc_t;

typedef enum
{
    ENC_EV_NONE = 0,
    ENC_EV_CW,
    ENC_EV_CCW,
} enc_turn_t;

void Enc_Init(enc_t *e, int8_t steps_per_detent, uint8_t reverse, uint32_t sw_debounce_us);
/* One sample of A and B (1 = high). Returns a detent, if one completed. */
enc_turn_t Enc_Update(enc_t *e, uint8_t a, uint8_t b);
/* One sample of the switch (pressed = 1). Returns 1 on a debounced new press. */
uint8_t Enc_UpdateSwitch(enc_t *e, uint8_t pressed, uint32_t now_us);

#endif
