/* key_engine.c - when is each key down? See key_engine.h. Board-independent. */
#include "key_engine.h"

#include <string.h>

/* Smallest gap kept between the actuation and release points, in mV. The bench
 * noise of the TMR inputs was about 2 mV peak to peak, so 20 mV is ten times that.
 */
#define KE_MIN_HYSTERESIS_MV 20

static int32_t abs32(int32_t v)
{
    return v < 0 ? -v : v;
}

void KE_Init(ke_t *e, const ke_params_t *p, uint32_t n, const uint8_t *source,
             const uint8_t *rapid)
{
    memset(e, 0, sizeof *e);
    e->p = *p;
    if (e->p.drift_div < 1)
        e->p.drift_div = 1;
    e->n = n > KE_MAX_KEYS ? KE_MAX_KEYS : n;
    for (uint32_t i = 0; i < e->n; i++)
    {
        e->k[i].source = source ? source[i] : KE_SRC_AUTO;
        e->k[i].rapid = rapid ? rapid[i] : 0U;
        e->k[i].act_mv = p->press_mv;
        e->k[i].rel_mv = p->release_mv;
    }
}

void KE_ResolveAuto(ke_t *e, uint32_t key, uint8_t sensor_usable)
{
    if (key >= e->n)
        return;
    ke_key_t *k = &e->k[key];
    if (k->source == KE_SRC_AUTO)
        k->source = sensor_usable ? KE_SRC_EITHER : KE_SRC_MATRIX;
    else if (!sensor_usable && (k->source == KE_SRC_TMR || k->source == KE_SRC_EITHER))
        k->source = KE_SRC_MATRIX;
}

void KE_SetRest(ke_t *e, uint32_t key, int32_t rest_uv)
{
    if (key >= e->n)
        return;
    ke_key_t *k = &e->k[key];
    k->rest_uv = rest_uv;
    k->drift_acc = 0;
    k->tmr_valid = 1;
    k->tmr_down = 0;
    k->rt_armed = 0;
    k->dist_mv = 0;
    k->peak_mv = 0;
    k->valley_mv = 0;
    k->travel_permille = 0;
}

void KE_ForgetTravel(ke_t *e)
{
    for (uint32_t i = 0; i < e->n; i++)
    {
        e->k[i].calibrated = 0;
        e->k[i].full_mv = 0;
        e->k[i].act_mv = e->p.press_mv;
        e->k[i].rel_mv = e->p.release_mv;
    }
}

uint16_t KE_Curve(const int16_t curve[KE_CURVE_POINTS], int32_t signal_permille)
{
    if (signal_permille <= 0)
        return (uint16_t)(curve[0] < 0 ? 0 : curve[0]);
    if (signal_permille >= 1000)
        return (uint16_t)curve[KE_CURVE_POINTS - 1U];
    const int32_t step = 1000 / (int32_t)(KE_CURVE_POINTS - 1U); /* 125 */
    int32_t i = signal_permille / step;
    int32_t frac = signal_permille - i * step;
    int32_t a = curve[i], b = curve[i + 1];
    return (uint16_t)(a + (b - a) * frac / step);
}

/* Inverse of KE_Curve: the signal (per mille of full swing) at which the curve
 * reaches travel_permille. The curve must rise; flat parts return their start.
 */
static int32_t CurveInverse(const int16_t curve[KE_CURVE_POINTS], int32_t travel_permille)
{
    const int32_t step = 1000 / (int32_t)(KE_CURVE_POINTS - 1U);
    if (travel_permille <= curve[0])
        return 0;
    for (uint32_t i = 0; i + 1U < KE_CURVE_POINTS; i++)
    {
        int32_t a = curve[i], b = curve[i + 1U];
        if (travel_permille <= b)
        {
            if (b == a)
                return (int32_t)i * step;
            return (int32_t)i * step + (travel_permille - a) * step / (b - a);
        }
    }
    return 1000;
}

/* Recompute a calibrated key's actuation and release points (mV). */
static void UpdateThresholds(const ke_params_t *p, ke_key_t *k)
{
    if (!k->calibrated)
    {
        k->act_mv = p->press_mv;
        k->rel_mv = p->release_mv;
        return;
    }
    /* Both points come from the travel curve. If the actuation point had to be
     * raised to min_actuation_mv, the release point moves up with it so the
     * hysteresis keeps its size (at least KE_MIN_HYSTERESIS_MV).
     */
    int32_t act_curve = k->full_mv * CurveInverse(p->curve, p->actuation_permille) / 1000;
    int32_t rel_travel = p->actuation_permille - p->hysteresis_permille;
    int32_t rel_curve =
        rel_travel > 0 ? k->full_mv * CurveInverse(p->curve, rel_travel) / 1000 : 0;
    int32_t hyst = act_curve - rel_curve;
    if (hyst < KE_MIN_HYSTERESIS_MV)
        hyst = KE_MIN_HYSTERESIS_MV;
    int32_t act = act_curve < p->min_actuation_mv ? p->min_actuation_mv : act_curve;
    int32_t rel = act - hyst;
    if (rel < 0)
        rel = 0;
    k->act_mv = act;
    k->rel_mv = rel;
}

void KE_UpdateMatrix(ke_t *e, uint32_t key, uint8_t closed, uint32_t now_us)
{
    if (key >= e->n)
        return;
    ke_key_t *k = &e->k[key];
    closed = closed ? 1U : 0U;
    if (closed != k->mech_raw)
    {
        /* Every bounce restarts the clock, so a release is only accepted after
         * the contact stays open for the whole debounce time.
         */
        k->mech_raw = closed;
        k->mech_changed_us = now_us;
    }
    if (k->mech_raw != k->mech_down)
    {
        if ((e->p.eager_press && k->mech_raw) ||
            (uint32_t)(now_us - k->mech_changed_us) >= e->p.debounce_us)
            k->mech_down = k->mech_raw;
    }
}

void KE_UpdateTmr(ke_t *e, uint32_t key, int32_t uv)
{
    if (key >= e->n)
        return;
    const ke_params_t *p = &e->p;
    ke_key_t *k = &e->k[key];
    if (!k->tmr_valid)
        return;

    int32_t diff_uv = uv - k->rest_uv;
    int32_t dist = (abs32(diff_uv) + 500) / 1000; /* rounded to the nearest mV */
    k->dist_mv = dist;

    /* Slow drift tracking: only while the key is fully up and near rest. The
     * remainder is kept so drift smaller than drift_div microvolts still counts.
     */
    if (!k->tmr_down && !k->rt_armed && dist <= p->drift_window_mv)
    {
        k->drift_acc += diff_uv;
        int32_t move = k->drift_acc / p->drift_div;
        if (move != 0)
        {
            k->rest_uv += move;
            k->drift_acc -= move * p->drift_div;
        }
    }

    /* Learn the full travel from real presses. */
    if (dist >= p->learn_min_mv && dist <= p->learn_max_mv && dist > k->full_mv)
    {
        k->full_mv = dist;
        k->calibrated = 1;
        UpdateThresholds(p, k);
    }
    if (k->calibrated && k->full_mv > 0)
    {
        int32_t sig = dist * 1000 / k->full_mv;
        k->travel_permille = KE_Curve(p->curve, sig > 1000 ? 1000 : sig);
    }
    else
    {
        k->travel_permille = 0;
    }

    if (!k->rapid)
    {
        if (!k->tmr_down && dist >= k->act_mv)
            k->tmr_down = 1;
        else if (k->tmr_down && dist < k->rel_mv)
            k->tmr_down = 0;
        return;
    }

    /* Rapid trigger. */
    if (k->tmr_down)
    {
        if (dist > k->peak_mv)
            k->peak_mv = dist;
        if (dist <= k->peak_mv - p->rt_release_mv || dist < k->rel_mv)
        {
            k->tmr_down = 0;
            k->rt_armed = dist >= p->rt_rest_mv;
            k->valley_mv = dist;
        }
    }
    else if (k->rt_armed)
    {
        if (dist < p->rt_rest_mv)
        {
            k->rt_armed = 0; /* fully back: the normal actuation point applies */
        }
        else
        {
            if (dist < k->valley_mv)
                k->valley_mv = dist;
            if (dist >= k->valley_mv + p->rt_press_mv)
            {
                k->tmr_down = 1;
                k->peak_mv = dist;
            }
        }
    }
    else if (dist >= k->act_mv)
    {
        k->tmr_down = 1;
        k->peak_mv = dist;
    }
}

uint8_t KE_Resolve(ke_t *e, uint32_t key)
{
    if (key >= e->n)
        return 0;
    ke_key_t *k = &e->k[key];
    uint8_t tmr = k->tmr_valid && k->tmr_down;
    uint8_t down;
    switch (k->source)
    {
    case KE_SRC_MATRIX:
        down = k->mech_down;
        break;
    case KE_SRC_TMR:
        down = tmr;
        break;
    case KE_SRC_EITHER:
    case KE_SRC_AUTO: /* not resolved yet: accept either */
        down = (uint8_t)(k->mech_down || tmr);
        break;
    default:
        down = 0;
        break;
    }
    uint8_t changed = down != k->down;
    k->down = down;
    return changed;
}
