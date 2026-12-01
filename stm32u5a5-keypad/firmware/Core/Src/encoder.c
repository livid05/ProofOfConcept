/* encoder.c - EC11 quadrature decoding. See encoder.h. Board-independent. */
#include "encoder.h"

#include <string.h>

/* Index = previous state * 4 + new state, state = A * 2 + B.
 * Forward sequence 00 -> 01 -> 11 -> 10 -> 00 counts +1 per step.
 * 0 = no change or an illegal two-bit jump.
 */
static const int8_t quad_table[16] = {0, 1, -1, 0, -1, 0, 0, 1, 1, 0, 0, -1, 0, -1, 1, 0};

void Enc_Init(enc_t *e, int8_t steps_per_detent, uint8_t reverse, uint32_t sw_debounce_us)
{
    memset(e, 0, sizeof *e);
    e->steps_per_detent = steps_per_detent < 1 ? 1 : steps_per_detent;
    e->reverse = reverse;
    e->sw_debounce_us = sw_debounce_us;
}

enc_turn_t Enc_Update(enc_t *e, uint8_t a, uint8_t b)
{
    uint8_t s = (uint8_t)(((a ? 1U : 0U) << 1) | (b ? 1U : 0U));
    if (!e->started)
    {
        e->started = 1;
        e->state = s;
        e->rest_state = s;
        return ENC_EV_NONE;
    }
    int8_t d = quad_table[e->state * 4U + s];
    e->state = s;
    if (d == 0)
        return ENC_EV_NONE;
    e->acc = (int8_t)(e->acc + d);
    if (e->acc >= e->steps_per_detent)
    {
        e->acc = 0;
        return e->reverse ? ENC_EV_CCW : ENC_EV_CW;
    }
    if (e->acc <= -e->steps_per_detent)
    {
        e->acc = 0;
        return e->reverse ? ENC_EV_CW : ENC_EV_CCW;
    }
    if (s == e->rest_state)
        e->acc = 0; /* back in a detent without a full click: bounce, drop it */
    return ENC_EV_NONE;
}

uint8_t Enc_UpdateSwitch(enc_t *e, uint8_t pressed, uint32_t now_us)
{
    pressed = pressed ? 1U : 0U;
    if (pressed != e->sw_raw)
    {
        e->sw_raw = pressed;
        e->sw_changed_us = now_us;
    }
    if (e->sw_raw != e->sw_down && (uint32_t)(now_us - e->sw_changed_us) >= e->sw_debounce_us)
    {
        e->sw_down = e->sw_raw;
        return e->sw_down;
    }
    return 0;
}
