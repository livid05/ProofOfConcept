/* key_engine.h - decides when each key is down, from its mechanical contact,
 * its magnetic sensor, or both.
 *
 * Board-independent: no HAL, no registers. tests/host/harness_v1.c runs it on a
 * PC with made-up switch contacts and sensor voltages.
 *
 * Per key:
 *   Mechanical: eager press (first closed sample), release after the contact
 *     has been open for debounce_us.
 *   Magnetic: the distance from rest is |reading - rest| in either direction
 *     (magnet polarity decides the sign). Until the key has been pressed fully
 *     once it uses fixed millivolt thresholds; after that its actuation point
 *     is a fraction of its own learned travel, read through the travel curve.
 *     Optional rapid trigger works on top of that.
 *   The key is down when its allowed sources say so (see KE_SRC_*).
 */
#ifndef KEY_ENGINE_H
#define KEY_ENGINE_H

#include <stdint.h>

#define KE_MAX_KEYS 16U
#define KE_CURVE_POINTS 9U

/* Signal sources a key may use. Same numbers as V1_SRC_* in v1_config.h. */
#define KE_SRC_NONE 0U
#define KE_SRC_MATRIX 1U
#define KE_SRC_TMR 2U
#define KE_SRC_EITHER 3U
#define KE_SRC_AUTO 4U

typedef struct
{
    /* Magnetic, before calibration (mV from rest). */
    int32_t press_mv;
    int32_t release_mv;
    /* Learning a full press. */
    int32_t learn_min_mv;
    int32_t learn_max_mv;
    /* Magnetic, after calibration (per mille of learned travel). */
    int32_t actuation_permille;
    int32_t hysteresis_permille;
    int32_t min_actuation_mv;
    /* Rapid trigger (mV). */
    int32_t rt_press_mv;
    int32_t rt_release_mv;
    int32_t rt_rest_mv;
    /* Drift tracking. */
    int32_t drift_window_mv;
    int32_t drift_div;
    /* Mechanical. */
    uint8_t eager_press;
    uint32_t debounce_us;
    /* Travel curve: travel (per mille) at signal i/8 of full swing. */
    int16_t curve[KE_CURVE_POINTS];
} ke_params_t;

typedef struct
{
    /* Configuration */
    uint8_t source; /* KE_SRC_*; AUTO is resolved by KE_ResolveAuto */
    uint8_t rapid;
    /* Mechanical state */
    uint8_t mech_raw;
    uint8_t mech_down;
    uint32_t mech_changed_us;
    /* Magnetic state */
    uint8_t tmr_valid;  /* rest has been taken */
    uint8_t tmr_down;
    uint8_t calibrated; /* full travel learned */
    uint8_t rt_armed;   /* rapid trigger: released but not back at rest */
    int32_t rest_uv;
    int32_t drift_acc;  /* drift tracking remainder, microvolts * drift_div */
    int32_t dist_mv;    /* latest |reading - rest| */
    int32_t act_mv;     /* current actuation point */
    int32_t rel_mv;     /* current release point */
    int32_t full_mv;    /* deepest accepted press seen */
    int32_t peak_mv;    /* rapid trigger: deepest point of this press */
    int32_t valley_mv;  /* rapid trigger: shallowest point since the release */
    uint16_t travel_permille;
    /* Output */
    uint8_t down;
} ke_key_t;

typedef struct
{
    ke_params_t p;
    uint32_t n;
    ke_key_t k[KE_MAX_KEYS];
} ke_t;

/* Set up n keys. source[] and rapid[] may be NULL (all AUTO / all off). */
void KE_Init(ke_t *e, const ke_params_t *p, uint32_t n, const uint8_t *source,
             const uint8_t *rapid);

/* Turn an AUTO key into EITHER (sensor usable) or MATRIX (not usable).
 * Non-AUTO keys are left alone, except that TMR or EITHER keys whose sensor is
 * unusable fall back to MATRIX so the key is never silently dead.
 */
void KE_ResolveAuto(ke_t *e, uint32_t key, uint8_t sensor_usable);

/* Set a key's resting voltage (microvolts). Also used to re-zero. */
void KE_SetRest(ke_t *e, uint32_t key, int32_t rest_uv);
/* Forget the learned travel of every key. */
void KE_ForgetTravel(ke_t *e);

/* Feed one mechanical sample (closed = contact made) taken at now_us. */
void KE_UpdateMatrix(ke_t *e, uint32_t key, uint8_t closed, uint32_t now_us);
/* Feed one sensor reading in microvolts. */
void KE_UpdateTmr(ke_t *e, uint32_t key, int32_t uv);

/* Combine the sources into the key's final state. Call after the updates of a
 * scan. Returns 1 if the key's down state changed.
 */
uint8_t KE_Resolve(ke_t *e, uint32_t key);

/* Travel through the curve: signal (per mille of full swing) -> travel (per mille). */
uint16_t KE_Curve(const int16_t curve[KE_CURVE_POINTS], int32_t signal_permille);

#endif
